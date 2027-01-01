// SPDX-License-Identifier: MIT
// DOCX 导出实现。部件顺序：基础件（ZIP/XML/配色）→ OMML 公式 → Mermaid SVG
// → 块遍历 → 包装配。
#include "DocxExport.h"

#include <windows.h>

#include "AppState.h"
#include "Highlight.h"
#include "Inline.h"
#include "Mermaid.h"
#include "Model.h"
#include "Table.h"
#include "Theme.h"
#include "Widget.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace jrim {
namespace {

// ---------------------------------------------------------------------------
// ZIP 容器（全部 store 不压缩）：docx 是 OPC 包但不要求压缩，自写 CRC32 +
// 本地头 + 中央目录约 150 行，保持单 exe 零依赖基线。
// ---------------------------------------------------------------------------

uint32_t Crc32Of(const std::string& data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char byte : data) crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

class ZipWriter {
public:
    void Add(const std::string& name, const std::string& data) {
        Entry entry{name, Crc32Of(data), static_cast<uint32_t>(data.size()),
                    static_cast<uint32_t>(out_.size())};
        U32(0x04034B50u);
        U16(20);     // version needed
        U16(0);      // flags
        U16(0);      // method: store
        U16(0x6000); // 固定时间戳（12:00），导出产物可复现
        U16(0x5D16); // 2026-08-22
        U32(entry.crc);
        U32(entry.size);
        U32(entry.size);
        U16(static_cast<uint16_t>(name.size()));
        U16(0);
        out_ += name;
        out_ += data;
        entries_.push_back(std::move(entry));
    }

    std::string Finish() {
        const uint32_t directoryStart = static_cast<uint32_t>(out_.size());
        for (const Entry& entry : entries_) {
            U32(0x02014B50u);
            U16(20);
            U16(20);
            U16(0);
            U16(0);
            U16(0x6000);
            U16(0x5D16);
            U32(entry.crc);
            U32(entry.size);
            U32(entry.size);
            U16(static_cast<uint16_t>(entry.name.size()));
            U16(0);
            U16(0);
            U16(0);
            U16(0);
            U32(0);
            U32(entry.offset);
            out_ += entry.name;
        }
        const uint32_t directorySize = static_cast<uint32_t>(out_.size()) - directoryStart;
        U32(0x06054B50u);
        U16(0);
        U16(0);
        U16(static_cast<uint16_t>(entries_.size()));
        U16(static_cast<uint16_t>(entries_.size()));
        U32(directorySize);
        U32(directoryStart);
        U16(0);
        return std::move(out_);
    }

private:
    struct Entry {
        std::string name;
        uint32_t crc = 0, size = 0, offset = 0;
    };
    void U16(uint16_t v) {
        out_.push_back(static_cast<char>(v & 0xFF));
        out_.push_back(static_cast<char>((v >> 8) & 0xFF));
    }
    void U32(uint32_t v) {
        for (int i = 0; i < 4; ++i) out_.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
    std::string out_;
    std::vector<Entry> entries_;
};

// ---------------------------------------------------------------------------
// XML / 颜色小工具
// ---------------------------------------------------------------------------

// wstring -> UTF-8 XML 文本：转义实体并丢弃 XML 1.0 非法控制字符。
std::string XmlText(const std::wstring& text) {
    std::string utf8 = wui::WideToUtf8(text);
    std::string out;
    out.reserve(utf8.size());
    for (char c : utf8) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default:
                if (static_cast<unsigned char>(c) >= 0x20 || c == '\t') out += c;
        }
    }
    return out;
}

std::string XmlAttr(const std::string& s) { return XmlText(wui::Utf8ToWide(s)); }

std::string Hex6(float r, float g, float b) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02X%02X%02X",
                  static_cast<int>(std::lround(std::clamp(r, 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f)),
                  static_cast<int>(std::lround(std::clamp(b, 0.0f, 1.0f) * 255.0f)));
    return buf;
}

std::string HexOf(const wui::Color& c) { return Hex6(c.r, c.g, c.b); }

// 在主题背景上做 alpha 合成后取色：Word 颜色没有透明度。
std::string HexOver(const wui::Color& c, const wui::Color& background) {
    return Hex6(c.r * c.a + background.r * (1.0f - c.a),
                c.g * c.a + background.g * (1.0f - c.a),
                c.b * c.a + background.b * (1.0f - c.a));
}

// OOXML 长度单位：EMU = 1/914400 英寸；96 DPI 下 1px = 9525 EMU。
constexpr long long kEmuPerPixel = 9525;
// A4 双 2cm 页边距下的正文宽度（9638 twips ≈ 6100000 EMU），图片不得超过。
constexpr long long kMaxImageEmu = 6100000;

void FitEmu(float widthPx, float heightPx, long long& cx, long long& cy) {
    cx = static_cast<long long>(std::lround(widthPx * kEmuPerPixel));
    cy = static_cast<long long>(std::lround(heightPx * kEmuPerPixel));
    if (cx > kMaxImageEmu) {
        cy = static_cast<long long>(static_cast<double>(cy) * kMaxImageEmu / cx);
        cx = kMaxImageEmu;
    }
    if (cy < 1) cy = 1;
    if (cx < 1) cx = 1;
}

// PNG / GIF / JPEG 的像素尺寸（直接读文件头，不解码）。
bool ImageDimensions(const std::string& data, int& width, int& height) {
    const auto* b = reinterpret_cast<const unsigned char*>(data.data());
    const size_t n = data.size();
    if (n > 24 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') {
        width = (b[16] << 24) | (b[17] << 16) | (b[18] << 8) | b[19];
        height = (b[20] << 24) | (b[21] << 16) | (b[22] << 8) | b[23];
        return width > 0 && height > 0;
    }
    if (n > 10 && b[0] == 'G' && b[1] == 'I' && b[2] == 'F') {
        width = b[6] | (b[7] << 8);
        height = b[8] | (b[9] << 8);
        return width > 0 && height > 0;
    }
    if (n > 4 && b[0] == 0xFF && b[1] == 0xD8) { // JPEG SOF0..SOF15 扫描
        size_t i = 2;
        while (i + 9 < n) {
            if (b[i] != 0xFF) break;
            const unsigned char marker = b[i + 1];
            const size_t length = (b[i + 2] << 8) | b[i + 3];
            if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 &&
                marker != 0xC8 && marker != 0xCC) {
                height = (b[i + 5] << 8) | b[i + 6];
                width = (b[i + 7] << 8) | b[i + 8];
                return width > 0 && height > 0;
            }
            i += 2 + length;
        }
    }
    return false;
}

// 1x1 透明 PNG（Base64）：SVG 嵌入的外层 a:blip 需要一个图片部件作结构
// 必需件，真正显示的矢量内容由 svgBlip 扩展引用的 SVG 提供（Word 2016+）。
constexpr char kPlaceholderPngBase64[] =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA"
    "60e6kgAAAABJRU5ErkJggg==";

std::string DecodeBase64(const char* input) {
    static const char* alphabet =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    auto value = [](char c) -> int {
        const char* at = std::strchr(alphabet, c);
        return at ? static_cast<int>(at - alphabet) : -1;
    };
    std::string out;
    int buffer = 0, bits = 0;
    for (const char* p = input; *p; ++p) {
        if (*p == '=' || *p == '\n' || *p == '\r') break;
        const int v = value(*p);
        if (v < 0) return out;
        buffer = (buffer << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

std::string ReadFileBytes(const std::wstring& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        ok = false;
        return {};
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string data = ss.str();
    ok = !data.empty() && data.size() <= 20u * 1024 * 1024;
    return data;
}

// ---------------------------------------------------------------------------
// 导出配色：跟随当前主题；深色主题强制白底可读色（纸面不存在深色页面）。
// ---------------------------------------------------------------------------

struct DocxInk {
    std::string text, muted, border, codeBg, link, quoteBorder, highlightBg;
    std::string tableHeaderBg, rule;

    static DocxInk Make(Theme theme) {
        const Theme base = ThemeIsDark(theme) ? Theme::GoldPrint : theme;
        const wui::ThemePalette palette = MakeThemePalette(base);
        const auto at = [&](wui::Token token) {
            return wui::ResolveColor(wui::Color{0, 0, 0, 1.0f, token}, palette);
        };
        const wui::Color bg = at(wui::Token::AppBackground);
        const wui::Color text = at(wui::Token::TextPrimary);
        DocxInk ink;
        ink.text = HexOf(text);
        // 次要文字按 65% 不透明度合成到纸面
        wui::Color muted = text;
        muted.a = 0.65f;
        ink.muted = HexOver(muted, bg);
        wui::Color border = text;
        border.a = 0.25f;
        ink.border = HexOver(border, bg);
        ink.codeBg = HexOf(at(wui::Token::ControlFill));
        ink.link = HexOf(at(wui::Token::Accent));
        ink.quoteBorder = HexOf(at(wui::Token::CardBorder));
        ink.highlightBg = HexOver(at(wui::Token::Selection), bg);
        ink.tableHeaderBg = HexOf(at(wui::Token::ControlFill));
        ink.rule = ink.border;
        return ink;
    }
};

// 代码着色 token 的纸面色（与具体主题无关，保证纸面可读）。
std::string TokColor(TokKind kind) {
    switch (kind) {
        case TokKind::Keyword:  return "B35000"; // 琥珀
        case TokKind::Type:     return "1C7A5C"; // 深绿
        case TokKind::Number:   return "A34700"; // 赭
        case TokKind::String:   return "A3203A"; // 酒红
        case TokKind::Comment:  return "6B7280"; // 灰
        case TokKind::Function: return "5B4FC0"; // 紫
        case TokKind::Preproc:  return "2760A8"; // 蓝
        case TokKind::Plain:    return "";
    }
    return "";
}

// ---------------------------------------------------------------------------
// OMML：LaTeX -> Word 原生公式。覆盖常用子集，失败时调用方降级为等宽文本。
// ---------------------------------------------------------------------------

const std::unordered_map<std::wstring, std::wstring>& SymbolTable() {
    static const std::unordered_map<std::wstring, std::wstring> table = {
        // 希腊字母
        {L"alpha", L"α"}, {L"beta", L"β"}, {L"gamma", L"γ"}, {L"delta", L"δ"},
        {L"epsilon", L"ϵ"}, {L"varepsilon", L"ε"}, {L"zeta", L"ζ"}, {L"eta", L"η"},
        {L"theta", L"θ"}, {L"vartheta", L"ϑ"}, {L"iota", L"ι"}, {L"kappa", L"κ"},
        {L"lambda", L"λ"}, {L"mu", L"μ"}, {L"nu", L"ν"}, {L"xi", L"ξ"},
        {L"omicron", L"ο"}, {L"pi", L"π"}, {L"varpi", L"ϖ"}, {L"rho", L"ρ"},
        {L"sigma", L"σ"}, {L"varsigma", L"ς"}, {L"tau", L"τ"}, {L"upsilon", L"υ"},
        {L"phi", L"ϕ"}, {L"varphi", L"φ"}, {L"chi", L"χ"}, {L"psi", L"ψ"},
        {L"omega", L"ω"},
        {L"Gamma", L"Γ"}, {L"Delta", L"Δ"}, {L"Theta", L"Θ"}, {L"Lambda", L"Λ"},
        {L"Xi", L"Ξ"}, {L"Pi", L"Π"}, {L"Sigma", L"Σ"}, {L"Upsilon", L"Υ"},
        {L"Phi", L"Φ"}, {L"Psi", L"Ψ"}, {L"Omega", L"Ω"},
        // 二元运算
        {L"times", L"×"}, {L"div", L"÷"}, {L"pm", L"±"}, {L"mp", L"∓"},
        {L"cdot", L"⋅"}, {L"ast", L"∗"}, {L"star", L"⋆"}, {L"circ", L"∘"},
        {L"bullet", L"•"}, {L"oplus", L"⊕"}, {L"ominus", L"⊖"},
        {L"otimes", L"⊗"}, {L"oslash", L"⊘"}, {L"odot", L"⊙"},
        {L"dagger", L"†"}, {L"ddagger", L"‡"}, {L"amalg", L"⨿"},
        // 关系
        {L"leq", L"≤"}, {L"le", L"≤"}, {L"geq", L"≥"}, {L"ge", L"≥"},
        {L"neq", L"≠"}, {L"ne", L"≠"}, {L"equiv", L"≡"}, {L"approx", L"≈"},
        {L"cong", L"≅"}, {L"sim", L"∼"}, {L"simeq", L"≃"}, {L"propto", L"∝"},
        {L"ll", L"≪"}, {L"gg", L"≫"}, {L"prec", L"≺"}, {L"succ", L"≻"},
        {L"in", L"∈"}, {L"notin", L"∉"}, {L"ni", L"∋"},
        {L"subset", L"⊂"}, {L"supset", L"⊃"}, {L"subseteq", L"⊆"},
        {L"supseteq", L"⊇"}, {L"subsetneq", L"⊊"}, {L"supsetneq", L"⊋"},
        // 箭头
        {L"rightarrow", L"→"}, {L"to", L"→"}, {L"leftarrow", L"←"},
        {L"leftrightarrow", L"↔"}, {L"Rightarrow", L"⇒"}, {L"implies", L"⇒"},
        {L"Leftarrow", L"⇐"}, {L"iff", L"⇔"}, {L"Leftrightarrow", L"⇔"},
        {L"mapsto", L"↦"}, {L"uparrow", L"↑"}, {L"downarrow", L"↓"},
        {L"nearrow", L"↗"}, {L"searrow", L"↘"}, {L"swarrow", L"↙"}, {L"nwarrow", L"↖"},
        {L"rightleftharpoons", L"⇌"},
        // 逻辑
        {L"forall", L"∀"}, {L"exists", L"∃"}, {L"nexists", L"∄"}, {L"neg", L"¬"},
        {L"lnot", L"¬"}, {L"land", L"∧"}, {L"wedge", L"∧"}, {L"lor", L"∨"},
        {L"vee", L"∨"}, {L"therefore", L"∴"}, {L"because", L"∵"},
        // 杂项
        {L"infty", L"∞"}, {L"partial", L"∂"}, {L"nabla", L"∇"}, {L"hbar", L"ℏ"},
        {L"ell", L"ℓ"}, {L"aleph", L"ℵ"}, {L"emptyset", L"∅"},
        {L"varnothing", L"∅"}, {L"angle", L"∠"}, {L"perp", L"⊥"},
        {L"parallel", L"∥"}, {L"prime", L"′"}, {L"degree", L"°"},
        {L"ldots", L"…"}, {L"cdots", L"⋯"}, {L"vdots", L"⋮"}, {L"ddots", L"⋱"},
        {L"dots", L"…"}, {L"dotsb", L"⋯"}, {L"dotsi", L"⋯"},
        {L"langle", L"⟨"}, {L"rangle", L"⟩"}, {L"lVert", L"‖"}, {L"rVert", L"‖"},
        {L"lceil", L"⌈"}, {L"rceil", L"⌉"}, {L"lfloor", L"⌊"}, {L"rfloor", L"⌋"},
        {L"Re", L"ℜ"}, {L"Im", L"ℑ"}, {L"wp", L"℘"}, {L"Finv", L"Ⅎ"},
        {L"backslash", L"∖"}, {L"surd", L"√"},
        {L"bigcup", L"⋃"}, {L"bigcap", L"⋂"}, {L"bigvee", L"⋁"}, {L"bigwedge", L"⋀"},
        {L"bigoplus", L"⨁"}, {L"bigotimes", L"⨂"},
    };
    return table;
}

// 直立函数名（OMML 里用正体 run）。
const std::unordered_map<std::wstring, std::wstring>& FunctionNames() {
    static const std::unordered_map<std::wstring, std::wstring> table = {
        {L"sin", L"sin"}, {L"cos", L"cos"}, {L"tan", L"tan"}, {L"cot", L"cot"},
        {L"sec", L"sec"}, {L"csc", L"csc"}, {L"log", L"log"}, {L"ln", L"ln"},
        {L"lg", L"lg"}, {L"exp", L"exp"}, {L"lim", L"lim"}, {L"sup", L"sup"},
        {L"inf", L"inf"}, {L"max", L"max"}, {L"min", L"min"}, {L"det", L"det"},
        {L"arg", L"arg"}, {L"deg", L"deg"}, {L"gcd", L"gcd"}, {L"hom", L"hom"},
        {L"ker", L"ker"}, {L"dim", L"dim"}, {L"Pr", L"Pr"},
    };
    return table;
}

struct OmmlParser {
    const std::wstring& s;
    size_t i = 0;
    bool ok = true;

    explicit OmmlParser(const std::wstring& latex) : s(latex) {}

    void SkipSpace() {
        while (i < s.size() && (s[i] == L' ' || s[i] == L'\t' || s[i] == L'\n' || s[i] == L'\r')) ++i;
    }

    static std::string Run(const std::wstring& text, const char* sty = nullptr) {
        if (text.empty()) return {};
        std::string xml = "<m:r>";
        if (sty) xml += std::string("<m:rPr><m:sty m:val=\"") + sty + "\"/></m:rPr>";
        xml += "<m:t xml:space=\"preserve\">" + XmlText(text) + "</m:t></m:r>";
        return xml;
    }

    // 剥离无渲染语义的修饰命令，返回 true 表示已消费。
    bool EatModifier(const wchar_t* cmd) {
        const size_t len = std::wcslen(cmd);
        if (s.compare(i, len, cmd) == 0) {
            i += len;
            return true;
        }
        return false;
    }

    // 读一个「参数」：{组} 或单个命令或单字符，返回其 OMML。
    std::string ParseArg() {
        SkipSpace();
        if (i < s.size() && s[i] == L'{') {
            ++i;
            std::string inner = ParseSequence(L'}');
            if (i < s.size() && s[i] == L'}') ++i;
            return inner;
        }
        return ParseAtom();
    }

    // 读裸参数（不产生 OMML 包装，供 m:deg 等使用）。
    std::string ParseAtom() {
        SkipSpace();
        if (i >= s.size()) return {};
        const wchar_t c = s[i];
        if (c == L'{') {
            ++i;
            std::string inner = ParseSequence(L'}');
            if (i < s.size() && s[i] == L'}') ++i;
            return inner;
        }
        if (c == L'\\') return ParseCommand();
        // 单字符（含 Unicode 直接量）
        ++i;
        return Run(std::wstring(1, c));
    }

    // 组装上下标链。base 为空时调用方已处理。
    std::string ScriptElement(const std::string& base, const std::string& sub,
                              const std::string& sup) {
        if (!sub.empty() && !sup.empty()) {
            return "<m:sSubSup><m:e>" + base + "</m:e><m:sub>" + sub +
                   "</m:sub><m:sup>" + sup + "</m:sup></m:sSubSup>";
        }
        if (!sub.empty()) {
            return "<m:sSub><m:e>" + base + "</m:e><m:sub>" + sub + "</m:sub></m:sSub>";
        }
        return "<m:sSup><m:e>" + base + "</m:e><m:sup>" + sup + "</m:sup></m:sSup>";
    }

    // 原子 + 后缀脚本（^ _ 任意顺序）。
    std::string ParseUnit() {
        SkipSpace();
        std::string base = ParseAtom();
        if (!ok || base.empty()) return base;
        std::string sub, sup;
        bool chained = false;
        for (;;) {
            SkipSpace();
            if (i < s.size() && s[i] == L'^' && sup.empty()) {
                ++i;
                sup = ParseArg();
                chained = true;
            } else if (i < s.size() && s[i] == L'_' && sub.empty()) {
                ++i;
                sub = ParseArg();
                chained = true;
            } else {
                break;
            }
            if (!ok) break;
        }
        return chained ? ScriptElement(base, sub, sup) : base;
    }

    // 解析序列直到遇到 `until`（'}' 或 L'\0'）或序列终止符。
    std::string ParseSequence(wchar_t until) {
        std::string out;
        std::wstring pending; // 合并连续普通字符为一个 run
        auto flush = [&]() {
            if (!pending.empty()) {
                out += Run(pending);
                pending.clear();
            }
        };
        while (i < s.size() && ok) {
            const wchar_t c = s[i];
            if (until != L'\0' && c == until) break;
            if (c == L'}') break; // 多余的闭括号：容忍，交由上层消费
            if (c == L'^' || c == L'_') {
                std::string base;
                if (!pending.empty()) {
                    // 取最后一个码点作脚本基座（LaTeX 语义）。
                    // 注意：这里不能先 flush()——pending 里的尾字符是底数，
                    // 提取后剩余部分才 flush 并入 out。
                    base = Run(std::wstring(1, pending.back()));
                    pending.pop_back();
                    flush();
                }
                std::string sub, sup;
                bool chained = false;
                while (i < s.size() && ok) {
                    if (s[i] == L'^' && sup.empty()) {
                        ++i;
                        sup = ParseArg();
                        chained = true;
                    } else if (s[i] == L'_' && sub.empty()) {
                        ++i;
                        sub = ParseArg();
                        chained = true;
                    } else {
                        break;
                    }
                }
                if (!chained) {
                    out += base; // 理论不可达（无 sub/sup 时不会进入此分支语义），兜底
                } else if (base.empty()) {
                    // `^` 前无内容（如 {...}^2 后）：底数空会让 Word 渲染占位框，
                    // 直接把脚本内容作为普通 run 输出。
                    out += sup;
                    out += sub;
                } else {
                    out += ScriptElement(base, sub, sup);
                }
                continue;
            }
            if (c == L'\\') {
                // 修饰命令不产生内容，直接消费
                static const wchar_t* kModifiers[] = {L"displaystyle", L"limits", L"nolimits"};
                bool modifier = false;
                for (const wchar_t* cmd : kModifiers) {
                    const size_t len = std::wcslen(cmd);
                    if (s.compare(i + 1, len, cmd) == 0) {
                        i += 1 + len;
                        modifier = true;
                        break;
                    }
                }
                if (modifier) continue;
                flush();
                out += ParseCommand();
                continue;
            }
            if (c == L'&') {
                // 序列层不允许裸 &（矩阵由 ParseCommand 消费）
                ok = false;
                break;
            }
            if (c == L'{') {
                flush();
                ++i;
                out += ParseSequence(L'}');
                if (i < s.size() && s[i] == L'}') ++i;
                continue;
            }
            // 普通字符：累积（空格收敛为单个空格，LaTeX 忽略多空格）
            if (c == L' ') {
                if (pending.empty() || pending.back() != L' ') pending.push_back(L' ');
                ++i;
                continue;
            }
            pending.push_back(c);
            ++i;
        }
        flush();
        return out;
    }

    // \begin{env}...\end{env} -> m:m（可选定界符包裹）
    std::string ParseMatrix() {
        SkipSpace();
        ++i; // 跳过 '{'
        const size_t nameBegin = i;
        while (i < s.size() && s[i] != L'}') ++i;
        const std::wstring env = s.substr(nameBegin, i - nameBegin);
        if (i < s.size()) ++i;

        static const std::unordered_map<std::wstring, std::pair<std::wstring, std::wstring>>
            delims = {{L"pmatrix", {L"(", L")"}}, {L"bmatrix", {L"[", L"]"}},
                      {L"Bmatrix", {L"{", L"}"}}, {L"vmatrix", {L"|", L"|"}},
                      {L"Vmatrix", {L"‖", L"‖"}}, {L"cases", {L"{", L""}}};
        std::wstring begChr, endChr;
        if (const auto found = delims.find(env); found != delims.end()) {
            begChr = found->second.first;
            endChr = found->second.second;
        } else if (env != L"matrix" && env != L"align" && env != L"aligned" &&
                   env != L"array" && env != L"gather" && env != L"gathered") {
            ok = false;
            return {};
        }

        std::vector<std::vector<std::string>> rows(1);
        std::vector<std::string>* row = &rows.back();
        std::string cell;
        auto flushCell = [&]() {
            if (!cell.empty()) row->push_back(cell);
            cell.clear();
        };
        while (i < s.size() && ok) {
            if (s.compare(i, 5, L"\\end{") == 0) break;
            if (s.compare(i, 2, L"\\\\") == 0) {
                i += 2;
                flushCell();
                rows.emplace_back();
                row = &rows.back();
                continue;
            }
            if (s[i] == L'&') {
                ++i;
                flushCell();
                continue;
            }
            cell += ParseUnit();
            if (cell.empty() && !ok) break;
        }
        // 消费 \end{env}
        if (s.compare(i, 5, L"\\end{") == 0) {
            i += 5;
            while (i < s.size() && s[i] != L'}') ++i;
            if (i < s.size()) ++i;
        } else {
            ok = false;
            return {};
        }
        // 去掉可能为空的尾行/尾单元格
        for (auto& r : rows) while (!r.empty() && r.back().empty()) r.pop_back();
        while (!rows.empty() && rows.back().empty()) rows.pop_back();
        if (rows.empty()) {
            ok = false;
            return {};
        }

        std::string body = "<m:m>";
        for (const auto& r : rows) {
            body += "<m:mr>";
            for (const std::string& c : r) body += "<m:e>" + c + "</m:e>";
            body += "</m:mr>";
        }
        body += "</m:m>";
        if (!begChr.empty() || !endChr.empty()) {
            body = "<m:d><m:dPr><m:begChr m:val=\"" + XmlText(begChr) +
                   "\"/><m:endChr m:val=\"" + XmlText(endChr) + "\"/></m:dPr><m:e>" +
                   body + "</m:e></m:d>";
        }
        return body;
    }

    // n 段花括号参数。
    std::string BraceArg() {
        SkipSpace();
        if (i < s.size() && s[i] == L'{') {
            ++i;
            const std::string inner = ParseSequence(L'}');
            if (i < s.size() && s[i] == L'}') ++i;
            return inner;
        }
        return ParseAtom();
    }

    std::string ParseCommand() {
        ++i; // 跳过 '\'
        const size_t nameBegin = i;
        while (i < s.size() && (iswalnum(s[i]) || s[i] == L'*')) ++i;
        const std::wstring name = s.substr(nameBegin, i - nameBegin);
        if (name.empty()) {
            // \, \; 等单符号命令
            if (i < s.size()) ++i;
            return {}; // 间距命令：薄空格省略
        }

        if (name == L"frac" || name == L"dfrac" || name == L"tfrac") {
            const std::string num = BraceArg();
            const std::string den = BraceArg();
            return "<m:f><m:num>" + num + "</m:num><m:den>" + den + "</m:den></m:f>";
        }
        if (name == L"sqrt") {
            std::string deg;
            SkipSpace();
            if (i < s.size() && s[i] == L'[') {
                ++i;
                deg = ParseSequence(L']');
                if (i < s.size() && s[i] == L']') ++i;
            }
            const std::string body = BraceArg();
            if (deg.empty()) {
                return "<m:rad><m:radPr><m:degHide m:val=\"1\"/></m:radPr><m:deg/>"
                       "<m:e>" + body + "</m:e></m:rad>";
            }
            return "<m:rad><m:deg>" + deg + "</m:deg><m:e>" + body + "</m:e></m:rad>";
        }
        if (name == L"overline" || name == L"underline") {
            const std::string body = BraceArg();
            const char* pos = name == L"overline" ? "t" : "b";
            return std::string("<m:bar><m:barPr><m:pos m:val=\"") + pos +
                   "\"/></m:barPr><m:e>" + body + "</m:e></m:bar>";
        }
        if (name == L"hat" || name == L"vec" || name == L"dot" || name == L"ddot" ||
            name == L"tilde") {
            const std::wstring chr = name == L"hat"   ? L"\u0302"
                                     : name == L"vec" ? L"\u20D7"
                                     : name == L"dot" ? L"\u0307"
                                     : name == L"ddot" ? L"\u0308"
                                                       : L"\u0303";
            const std::string body = BraceArg();
            return "<m:acc><m:accPr><m:chr m:val=\"" + XmlText(chr) +
                   "\"/></m:accPr><m:e>" + body + "</m:e></m:acc>";
        }
        if (name == L"mathbf" || name == L"bm" || name == L"boldsymbol") {
            return Run(BraceArgText(), "b");
        }
        if (name == L"mathit") return Run(BraceArgText(), "i");
        if (name == L"mathrm" || name == L"text" || name == L"textrm" ||
            name == L"operatorname" || name == L"mbox") {
            return Run(BraceArgText(), "p");
        }
        if (name == L"begin") return ParseMatrix();
        if (name == L"left") return ParseDelimiterPair();
        if (name == L"quad") return Run(L"\u2003");
        if (name == L"qquad") return Run(L"\u2003\u2003");
        if (name == L"enspace" || name == L"thinspace" || name == L"hspace" ||
            name == L"mspace") {
            return Run(L"\u2009");
        }
        if (name == L"sum" || name == L"prod" || name == L"coprod" || name == L"int" ||
            name == L"oint" || name == L"iint" || name == L"iiint" || name == L"ointctrclockwise") {
            return ParseNary(name);
        }
        if (name == L"backslash") return Run(L"∖");

        if (const auto found = SymbolTable().find(name); found != SymbolTable().end()) {
            return Run(found->second);
        }
        if (const auto found = FunctionNames().find(name); found != FunctionNames().end()) {
            return Run(found->second, "p");
        }
        // 未知命令：整体降级
        ok = false;
        return {};
    }

    std::wstring BraceArgText() {
        SkipSpace();
        if (i < s.size() && s[i] == L'{') {
            ++i;
            const size_t begin = i;
            while (i < s.size() && s[i] != L'}') ++i;
            const std::wstring text = s.substr(begin, i - begin);
            if (i < s.size()) ++i;
            return text;
        }
        if (i < s.size()) return std::wstring(1, s[i++]);
        return {};
    }

    // \left<delim> ... \right<delim> -> m:d
    std::string ParseDelimiterPair() {
        SkipSpace();
        const auto delim = [&]() -> std::wstring {
            SkipSpace();
            if (i >= s.size()) return L"";
            if (s[i] == L'\\') {
                ++i;
                const size_t begin = i;
                while (i < s.size() && (iswalnum(s[i]))) ++i;
                const std::wstring name = s.substr(begin, i - begin);
                if (name == L"lbrace") return L"{";
                if (name == L"rbrace") return L"}";
                if (name == L"langle") return L"⟨";
                if (name == L"rangle") return L"⟩";
                if (name == L"lVert" || name == L"rVert") return L"‖";
                if (name == L"lceil") return L"⌈";
                if (name == L"rceil") return L"⌉";
                if (name == L"lfloor") return L"⌊";
                if (name == L"rfloor") return L"⌋";
                if (name == L"vert") return L"|";
                return L"";
            }
            if (s[i] == L'.') {
                ++i;
                return L"";
            }
            return std::wstring(1, s[i++]);
        };
        const std::wstring beg = delim();
        // 内层序列：遇 \right 停
        std::string inner;
        while (i < s.size() && ok && s.compare(i, 6, L"\\right") != 0) {
            inner += ParseUnit();
        }
        if (s.compare(i, 6, L"\\right") != 0) {
            ok = false;
            return {};
        }
        i += 6;
        const std::wstring end = delim();
        std::string dPr;
        if (beg.empty() && end.empty()) {
            dPr = "<m:dPr/>";
        } else {
            dPr = "<m:dPr><m:begChr m:val=\"" + XmlText(beg) + "\"/><m:endChr m:val=\"" +
                  XmlText(end) + "\"/></m:dPr>";
        }
        return "<m:d>" + dPr + "<m:e>" + inner + "</m:e></m:d>";
    }

    std::string ParseNary(const std::wstring& name) {
        const char* chr = name == L"sum"    ? "∑"
                          : name == L"prod" ? "∏"
                          : name == L"coprod" ? "∐"
                          : name == L"int"  ? "∫"
                          : name == L"oint" ? "∮"
                          : name == L"iint" ? "∬"
                          : name == L"iiint" ? "∭"
                                             : "∮";
        std::string sub, sup;
        bool hasSub = false, hasSup = false;
        for (;;) {
            SkipSpace();
            if (i < s.size() && s[i] == L'_' && !hasSub) {
                ++i;
                sub = ParseArg();
                hasSub = true;
            } else if (i < s.size() && s[i] == L'^' && !hasSup) {
                ++i;
                sup = ParseArg();
                hasSup = true;
            } else {
                break;
            }
        }
        if (!hasSub && !hasSup) {
            return std::string("<m:r><m:t xml:space=\"preserve\">") + chr + "</m:t></m:r>";
        }
        std::string pr = "<m:naryPr><m:chr m:val=\"" + std::string(chr) + "\"/>";
        if (!hasSub) pr += "<m:subHide m:val=\"1\"/>";
        if (!hasSup) pr += "<m:supHide m:val=\"1\"/>";
        pr += "</m:naryPr>";
        // 被作用项（summand/integrand）：LaTeX 语义里跟在 nary 后面的一个操作数
        // （含其自身的脚本）放进 m:e；无操作数时用空格占位，避免 Word 渲染占位框。
        std::string operand = ParseUnit();
        if (!ok) ok = true; // 操作数解析失败不拖垮整条公式
        if (operand.empty()) operand = "<m:r><m:t xml:space=\"preserve\"> </m:t></m:r>";
        return "<m:nary>" + pr + "<m:sub>" + sub + "</m:sub><m:sup>" + sup +
               "</m:sup><m:e>" + operand + "</m:e></m:nary>";
    }
};

// LaTeX -> OMML 内容（不含 m:oMath 外壳）。失败返回 false。
bool LatexToOmml(const std::wstring& latex, std::string& out) {
    if (latex.empty()) return false;
    OmmlParser parser(latex);
    out = parser.ParseSequence(L'\0');
    return parser.ok && !out.empty();
}

// ---------------------------------------------------------------------------
// Mermaid -> SVG：把 LayoutMermaid 的布局坐标按 DiagramDesignLightStyle
// 序列化为矢量图。几何与 Mermaid.cpp 的 PaintMermaid 保持一致（省略阴影与
// 高光层）；文字用 <text> 原生元素，Word 渲染 SVG 时按系统字体绘制。
// ---------------------------------------------------------------------------

std::string SvgColor(const wui::Color& c) { return "#" + HexOf(c); }

std::string SvgF(float v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

// SVG <text>：D2D 的矩形内居中用 y 中心 + fontSize*0.35 近似基线。
std::string SvgText(const std::wstring& text, const wui::Rect& r, const char* fill,
                    float fontSize, int weight, const char* anchor) {
    const float cx = r.x + r.w * 0.5f;
    const float cy = r.y + r.h * 0.5f + fontSize * 0.35f;
    const float x = std::strcmp(anchor, "middle") == 0 ? cx : r.x + 2.0f;
    return "<text x=\"" + SvgF(x) + "\" y=\"" + SvgF(cy) +
           "\" font-family=\"Segoe UI, Microsoft YaHei UI, sans-serif\" font-size=\"" +
           SvgF(fontSize) + "\" font-weight=\"" + std::to_string(weight) +
           "\" fill=\"" + fill + "\" text-anchor=\"" + anchor + "\">" +
           XmlText(text) + "</text>";
}

std::string SvgCard(const wui::Rect& r, float radius, const char* fill, const char* border) {
    return "<rect x=\"" + SvgF(r.x) + "\" y=\"" + SvgF(r.y) + "\" width=\"" + SvgF(r.w) +
           "\" height=\"" + SvgF(r.h) + "\" rx=\"" + SvgF(radius) + "\" fill=\"" + fill +
           "\" stroke=\"" + border + "\" stroke-width=\"1\"/>";
}

std::string SvgArrowHead(float tipX, float tipY, float dx, float dy, const char* color) {
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 0.001f) return {};
    const float ux = dx / len, uy = dy / len;
    const float px = -uy * 4.0f, py = ux * 4.0f;
    const float backX = tipX - ux * 8.0f, backY = tipY - uy * 8.0f;
    return "<path d=\"M " + SvgF(tipX) + " " + SvgF(tipY) + " L " +
           SvgF(backX + px) + " " + SvgF(backY + py) + " L " +
           SvgF(backX - px) + " " + SvgF(backY - py) + " Z\" fill=\"none\" stroke=\"" +
           color + "\" stroke-width=\"1.2\"/>";
}

std::string SvgPolyline(const std::vector<wui::Point>& pts, const char* color, float width,
                        const char* dash = nullptr) {
    std::string points;
    for (const wui::Point& p : pts) {
        points += SvgF(p.x) + " " + SvgF(p.y) + " ";
    }
    std::string xml = "<polyline points=\"" + points + "\" fill=\"none\" stroke=\"" +
                      color + "\" stroke-width=\"" + SvgF(width) + "\"";
    if (dash) xml += std::string(" stroke-dasharray=\"") + dash + "\"";
    return xml + "/>";
}

// 儒略日数 -> 年月日（Howard Hinnant 算法，与 Mermaid.cpp 同源）。
void CivilFromDays(int z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
}

std::string MermaidToSvg(const MermaidGraph& graph) {
    if (!graph.valid) return {};
    const MermaidStyle style = DiagramDesignLightStyle();
    const std::string ink = SvgColor(style.ink);
    const std::string muted = SvgColor(style.muted);
    const std::string rule = SvgColor(style.rule);
    const std::string accent = SvgColor(style.accent);
    const std::string accentTint = SvgColor(style.accentTint);
    const std::string nodeFill = SvgColor(style.nodeFill);
    const std::string terminalFill = SvgColor(style.terminalFill);
    const std::string cardBorder = SvgColor(style.cardBorder);
    const std::string paper = SvgColor(style.paper);

    const float ox = 10.0f, oy = 10.0f;
    const float totalW = std::max(1.0f, graph.width) + 20.0f;
    const float totalH = std::max(1.0f, graph.height) + 20.0f;
    std::string body;

    if (graph.kind == MermaidKind::Flowchart) {
        size_t focalEdge = static_cast<size_t>(-1);
        for (size_t i = 0; i < graph.nodes.size() && focalEdge == static_cast<size_t>(-1); ++i) {
            if (graph.nodes[i].shape != MermaidShape::Diamond) continue;
            for (size_t e = 0; e < graph.edges.size(); ++e) {
                if (graph.edges[e].from == i) {
                    focalEdge = e;
                    break;
                }
            }
        }
        size_t focalNode = static_cast<size_t>(-1);
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            if (graph.nodes[i].shape == MermaidShape::Oval) focalNode = i;
        }
        for (size_t ei = 0; ei < graph.edges.size(); ++ei) {
            const MermaidEdge& edge = graph.edges[ei];
            if (edge.from >= graph.nodes.size() || edge.to >= graph.nodes.size()) continue;
            const MermaidNode& from = graph.nodes[edge.from];
            const MermaidNode& to = graph.nodes[edge.to];
            const bool focal = ei == focalEdge;
            const char* color = focal ? accent.c_str() : muted.c_str();
            wui::Point a, b, mid1, mid2;
            if (graph.horizontal) {
                a = {ox + from.x + from.w, oy + from.y + from.h * 0.5f};
                b = {ox + to.x, oy + to.y + to.h * 0.5f};
                const float mx = (a.x + b.x) * 0.5f;
                mid1 = {mx, a.y};
                mid2 = {mx, b.y};
            } else {
                a = {ox + from.x + from.w * 0.5f, oy + from.y + from.h};
                b = {ox + to.x + to.w * 0.5f, oy + to.y};
                const float my = (a.y + b.y) * 0.5f;
                mid1 = {a.x, my};
                mid2 = {b.x, my};
            }
            body += SvgPolyline({a, mid1, mid2, b}, color, focal ? 1.4f : 1.2f);
            if (edge.arrow) body += SvgArrowHead(b.x, b.y, graph.horizontal ? 1.0f : 0.0f,
                                                 graph.horizontal ? 0.0f : 1.0f, color);
            if (!edge.label.empty()) {
                const float lx = graph.horizontal ? mid1.x : (mid1.x + mid2.x) * 0.5f;
                const float ly = graph.horizontal ? (mid1.y + mid2.y) * 0.5f : mid1.y;
                body += "<rect x=\"" + SvgF(lx - 32.0f) + "\" y=\"" + SvgF(ly - 9.0f) +
                        "\" width=\"64\" height=\"18\" fill=\"" + paper + "\"/>";
                body += SvgText(edge.label, wui::Rect{lx - 32.0f, ly - 9.0f, 64.0f, 18.0f},
                                focal ? accent.c_str() : muted.c_str(), 10.0f,
                                wui::WeightNormal, "middle");
            }
        }
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            const MermaidNode& node = graph.nodes[i];
            const wui::Rect r{ox + node.x, oy + node.y, node.w, node.h};
            const bool focal = i == focalNode;
            const char* fill = focal ? accentTint.c_str()
                                     : node.shape == MermaidShape::Oval ? terminalFill.c_str()
                                                                        : nodeFill.c_str();
            const char* border = focal ? accent.c_str() : cardBorder.c_str();
            if (node.shape == MermaidShape::Diamond) {
                body += "<polygon points=\"" + SvgF(r.x + r.w * 0.5f) + " " + SvgF(r.y) + " " +
                        SvgF(r.x + r.w) + " " + SvgF(r.y + r.h * 0.5f) + " " +
                        SvgF(r.x + r.w * 0.5f) + " " + SvgF(r.y + r.h) + " " + SvgF(r.x) + " " +
                        SvgF(r.y + r.h * 0.5f) + "\" fill=\"" + fill + "\" stroke=\"" +
                        border + "\" stroke-width=\"1\"/>";
            } else {
                body += SvgCard(r, node.shape == MermaidShape::Oval ? r.h * 0.42f : 10.0f,
                                fill, border);
            }
            body += SvgText(node.label, r, ink.c_str(), 12.0f, wui::WeightSemiBold, "middle");
        }
    } else if (graph.kind == MermaidKind::Sequence) {
        const float headerY = 14.0f, actorH = 34.0f;
        const float lifelineBottom = graph.height - 14.0f;
        for (const auto& actor : graph.actors) {
            const float x = ox + actor.x;
            body += "<line x1=\"" + SvgF(x) + "\" y1=\"" + SvgF(oy + headerY + actorH) +
                    "\" x2=\"" + SvgF(x) + "\" y2=\"" + SvgF(oy + lifelineBottom) +
                    "\" stroke=\"" + rule + "\" stroke-width=\"1.1\" stroke-dasharray=\"4 4\"/>";
        }
        for (const auto& actor : graph.actors) {
            const wui::Rect r{ox + actor.x - actor.w * 0.5f, oy + headerY, actor.w, actorH};
            body += SvgCard(r, 8.0f, nodeFill.c_str(), cardBorder.c_str());
            body += SvgText(actor.label, r, ink.c_str(), 12.0f, wui::WeightSemiBold, "middle");
        }
        for (const auto& msg : graph.messages) {
            if (msg.from >= graph.actors.size() || msg.to >= graph.actors.size()) continue;
            const float x1 = ox + graph.actors[msg.from].x;
            const float x2 = ox + graph.actors[msg.to].x;
            const float y = oy + msg.y;
            const float labelW = std::max(48.0f, msg.labelW + 12.0f);
            if (msg.from == msg.to) {
                const float reach = 26.0f, down = 20.0f;
                body += SvgPolyline({{x1, y}, {x1 + reach, y}, {x1 + reach, y + down},
                                     {x1 + 2.0f, y + down}},
                                    muted.c_str(), 1.3f, msg.dashed ? "5 4" : nullptr);
                if (msg.arrow) body += SvgArrowHead(x1 + 2.0f, y + down, -1.0f, 0.0f, muted.c_str());
                if (!msg.label.empty()) {
                    body += SvgText(msg.label, wui::Rect{x1 + reach + 8.0f, y + 4.0f, labelW, 18.0f},
                                    ink.c_str(), 11.0f, wui::WeightNormal, "start");
                }
            } else {
                body += SvgPolyline({{x1, y}, {x2, y}}, muted.c_str(), 1.3f,
                                    msg.dashed ? "6 4" : nullptr);
                if (msg.arrow) body += SvgArrowHead(x2, y, x2 > x1 ? 1.0f : -1.0f, 0.0f, muted.c_str());
                if (!msg.label.empty()) {
                    const float mid = (x1 + x2) * 0.5f;
                    body += SvgText(msg.label, wui::Rect{mid - labelW * 0.5f, y - 24.0f, labelW, 18.0f},
                                    ink.c_str(), 11.0f, wui::WeightNormal, "middle");
                }
            }
        }
    } else if (graph.kind == MermaidKind::Mindmap) {
        const auto& nodes = graph.mindNodes;
        for (size_t i = 0; i < nodes.size(); ++i) {
            const auto& node = nodes[i];
            if (node.parent >= nodes.size()) continue;
            const auto& parent = nodes[node.parent];
            const wui::Point p0{ox + parent.x + parent.w, oy + parent.y + parent.h * 0.5f};
            const wui::Point p3{ox + node.x, oy + node.y + node.h * 0.5f};
            const float dx = std::max(12.0f, (p3.x - p0.x) * 0.5f);
            body += "<path d=\"M " + SvgF(p0.x) + " " + SvgF(p0.y) + " C " +
                    SvgF(p0.x + dx) + " " + SvgF(p0.y) + " " + SvgF(p3.x - dx) + " " +
                    SvgF(p3.y) + " " + SvgF(p3.x) + " " + SvgF(p3.y) +
                    "\" fill=\"none\" stroke=\"" + rule + "\" stroke-width=\"1.4\"/>";
        }
        for (const auto& node : nodes) {
            const wui::Rect r{ox + node.x, oy + node.y, node.w, node.h};
            if (node.depth == 0) {
                body += SvgCard(r, r.h * 0.5f, accentTint.c_str(), accent.c_str());
                body += SvgText(node.label, r, ink.c_str(), 13.0f, wui::WeightSemiBold, "middle");
            } else if (node.depth == 1) {
                body += SvgCard(r, 10.0f, nodeFill.c_str(), cardBorder.c_str());
                body += SvgText(node.label, r, ink.c_str(), 12.0f, wui::WeightSemiBold, "middle");
            } else {
                body += SvgCard(r, 8.0f, terminalFill.c_str(), cardBorder.c_str());
                body += SvgText(node.label, r, ink.c_str(), 12.0f, wui::WeightNormal, "middle");
            }
        }
    } else if (graph.kind == MermaidKind::Gantt) {
        const float labelW = graph.ganttLabelW;
        const float dayW = graph.ganttDayW;
        const float totalWg = labelW + dayW * static_cast<float>(graph.ganttDays);
        const float timelineX = ox + labelW;
        constexpr float kHeaderH = 26.0f;
        if (!graph.title.empty()) {
            body += SvgText(graph.title, wui::Rect{ox, oy, totalWg, 24.0f}, ink.c_str(), 14.0f,
                            wui::WeightSemiBold, "start");
        }
        const float headerY = oy + graph.ganttHeaderY;
        body += SvgCard(wui::Rect{ox, headerY, totalWg, kHeaderH}, 6.0f,
                        terminalFill.c_str(), cardBorder.c_str());
        body += SvgText(L"任务", wui::Rect{ox + 8.0f, headerY, labelW - 12.0f, kHeaderH},
                        muted.c_str(), 10.5f, wui::WeightSemiBold, "start");
        int tickStep = 1;
        while (tickStep < (1 << 20) && tickStep * dayW < 44.0f) tickStep *= 2;
        for (int d = 0; d < graph.ganttDays; d += tickStep) {
            int year = 0;
            unsigned month = 0, day = 0;
            CivilFromDays(graph.ganttStartDate + d, year, month, day);
            const std::wstring text = std::to_wstring(month) + L"-" +
                (day < 10u ? L"0" : L"") + std::to_wstring(day);
            body += SvgText(text, wui::Rect{timelineX + d * dayW, headerY, dayW, kHeaderH},
                            muted.c_str(), 10.5f, wui::WeightNormal, "middle");
        }
        for (const auto& row : graph.ganttRows) {
            const wui::Rect rr{ox, oy + row.y, totalWg, row.h};
            if (row.section) {
                body += "<rect x=\"" + SvgF(rr.x) + "\" y=\"" + SvgF(rr.y) + "\" width=\"" +
                        SvgF(rr.w) + "\" height=\"" + SvgF(rr.h) + "\" fill=\"" +
                        terminalFill + "\"/>";
                if (!row.label.empty()) {
                    body += SvgText(row.label,
                                    wui::Rect{ox + 8.0f, oy + row.y, labelW - 12.0f, row.h},
                                    accent.c_str(), 11.0f, wui::WeightSemiBold, "start");
                }
            } else {
                body += "<line x1=\"" + SvgF(ox) + "\" y1=\"" + SvgF(oy + row.y + row.h) +
                        "\" x2=\"" + SvgF(ox + totalWg) + "\" y2=\"" +
                        SvgF(oy + row.y + row.h) + "\" stroke=\"" + rule +
                        "\" stroke-width=\"0.8\"/>";
                if (row.task < graph.ganttTasks.size()) {
                    const auto& task = graph.ganttTasks[row.task];
                    body += SvgText(task.name,
                                    wui::Rect{ox + 16.0f, oy + row.y, labelW - 20.0f, row.h},
                                    ink.c_str(), 11.5f, wui::WeightNormal, "start");
                }
            }
        }
        const float gridTop = headerY + kHeaderH;
        const float gridBottom = oy + graph.height - 16.0f;
        for (int d = 0; d <= graph.ganttDays; d += tickStep) {
            const float x = timelineX + d * dayW;
            body += "<line x1=\"" + SvgF(x) + "\" y1=\"" + SvgF(gridTop) + "\" x2=\"" +
                    SvgF(x) + "\" y2=\"" + SvgF(gridBottom) + "\" stroke=\"" + rule +
                    "\" stroke-width=\"1\"/>";
        }
        for (const auto& task : graph.ganttTasks) {
            if (task.milestone) {
                const float cx = timelineX + (task.startDay + 0.5f) * dayW;
                const float cy = oy + task.y + task.h * 0.5f;
                const float r = 6.0f;
                body += "<path d=\"M " + SvgF(cx) + " " + SvgF(cy - r) + " L " +
                        SvgF(cx + r) + " " + SvgF(cy) + " L " + SvgF(cx) + " " +
                        SvgF(cy + r) + " L " + SvgF(cx - r) + " " + SvgF(cy) +
                        " Z\" fill=\"none\" stroke=\"" + accent + "\" stroke-width=\"1.5\"/>";
                continue;
            }
            const float x = timelineX + task.startDay * dayW + 2.0f;
            const float w = std::max(6.0f, task.durationDays * dayW - 4.0f);
            const float y = oy + task.y + 6.0f;
            const float h = task.h - 12.0f;
            body += SvgCard(wui::Rect{x, y, w, h}, 5.0f, accent.c_str(), accent.c_str());
            if (w >= 44.0f && task.durationDays > 0) {
                body += SvgText(std::to_wstring(task.durationDays) + L"d",
                                wui::Rect{x, y, w, h}, paper.c_str(), 10.0f,
                                wui::WeightSemiBold, "middle");
            }
        }
    }

    if (body.empty()) return {};
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + SvgF(totalW) +
           "\" height=\"" + SvgF(totalH) + "\" viewBox=\"0 0 " + SvgF(totalW) + " " +
           SvgF(totalH) + "\"><rect width=\"100%\" height=\"100%\" fill=\"" + paper +
           "\"/>" + body + "</svg>";
}

// ---------------------------------------------------------------------------
// 块遍历：Block/InlineSpan -> WordprocessingML
// ---------------------------------------------------------------------------

constexpr int kBodyHalfPoints = 24;  // 16 DIP 正文 = 12 pt
constexpr int kMonoHalfPoints = 22;  // 15 DIP 等宽 ≈ 11 pt
int HeadingHalfPoints(int level) {
    // 与 Widgets.cpp 的 kHeadingSizes（16/32/24/20/16/14/13.6 px）对齐
    static constexpr int kSizes[6] = {48, 36, 30, 24, 21, 20};
    return kSizes[std::clamp(level, 1, 6) - 1];
}

constexpr const char* kBodyFont = "Microsoft YaHei UI";
constexpr const char* kMonoFont = "Consolas";

std::string RFonts(const char* face, const char* eastAsia = kBodyFont) {
    return std::string("<w:rFonts w:ascii=\"") + face + "\" w:hAnsi=\"" + face +
           "\" w:eastAsia=\"" + eastAsia + "\" w:cs=\"" + face + "\"/>";
}

struct DocxRun {
    bool bold = false;
    bool italic = false;
    bool strike = false;
    bool code = false;
    bool highlight = false;
    bool muted = false;      // 引用/次要文字
    std::string colorOverride; // 非空时覆盖文字色（链接、代码 token）
    bool underline = false;
};

std::string RunPropsXml(const DocxInk& ink, const DocxRun& props) {
    std::string xml;
    if (props.code) xml += RFonts(kMonoFont);
    if (props.bold) xml += "<w:b/>";
    if (props.italic) xml += "<w:i/>";
    if (props.strike) xml += "<w:strike/>";
    if (!props.colorOverride.empty()) xml += "<w:color w:val=\"" + props.colorOverride + "\"/>";
    else if (props.muted) xml += "<w:color w:val=\"" + ink.muted + "\"/>";
    if (props.code) xml += "<w:sz w:val=\"" + std::to_string(kMonoHalfPoints) +
                           "\"/><w:szCs w:val=\"" + std::to_string(kMonoHalfPoints) + "\"/>";
    if (props.underline) xml += "<w:u w:val=\"single\"/>";
    if (props.highlight) {
        xml += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + ink.highlightBg + "\"/>";
    } else if (props.code) {
        xml += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + ink.codeBg + "\"/>";
    }
    return xml.empty() ? "" : "<w:rPr>" + xml + "</w:rPr>";
}

std::string TextRun(const DocxInk& ink, const std::wstring& text, const DocxRun& props) {
    if (text.empty()) return {};
    return "<w:r>" + RunPropsXml(ink, props) +
           "<w:t xml:space=\"preserve\">" + XmlText(text) + "</w:t></w:r>";
}

struct DocxCtx {
    const AppState& state;
    const DocxInk ink;
    std::string body;
    std::vector<std::pair<std::string, std::string>> media; // name, bytes
    std::vector<std::string> imageRels;
    std::vector<std::string> linkRels;
    std::unordered_map<std::string, int> linkRelCache;
    int nextRelId = 5; // 1 styles / 2 numbering / 3 settings / 4 footnotes
    int nextPictureId = 1;
    int nextOrderedNumId = 1; // 有序列表实例编号，首条 ++ 后为 2（1 = 项目符号）
    std::vector<int> orderedStarts;
    std::unordered_map<std::string, size_t> footnoteNumbers; // label -> 1-based
    std::vector<std::pair<std::string, std::string>> footnoteBodies; // label, text
    std::string footnoteXml;
    bool anyFootnote = false;
    bool hasLists = false;

    explicit DocxCtx(const AppState& app)
        : state(app), ink(DocxInk::Make(app.theme)) {}

    int AddImageRel(const std::string& name) {
        const int rel = nextRelId++;
        imageRels.push_back("<Relationship Id=\"rId" + std::to_string(rel) +
                            "\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
                            "2006/relationships/image\" Target=\"media/" + name + "\"/>");
        return rel;
    }

    int AddLinkRel(const std::string& url) {
        if (const auto found = linkRelCache.find(url); found != linkRelCache.end()) {
            return found->second;
        }
        const int rel = nextRelId++;
        linkRelCache[url] = rel;
        linkRels.push_back("<Relationship Id=\"rId" + std::to_string(rel) +
                           "\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
                           "2006/relationships/hyperlink\" Target=\"" + XmlAttr(url) +
                           "\" TargetMode=\"External\"/>");
        return rel;
    }
};

std::string DrawingXml(int pictureId, int relId, long long cx, long long cy,
                       const std::string& blipInner = {}) {
    const std::string n = std::to_string(pictureId);
    const std::string blip = "<a:blip r:embed=\"rId" + std::to_string(relId) + "\">" +
                             blipInner + "</a:blip>";
    return "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
           "<wp:extent cx=\"" + std::to_string(cx) + "\" cy=\"" + std::to_string(cy) +
           "\"/><wp:docPr id=\"" + n + "\" name=\"Picture " + n +
           "\"/><wp:cNvGraphicFramePr/>"
           "<a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"
           "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
           "<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
           "<pic:nvPicPr><pic:cNvPr id=\"" + n + "\" name=\"Picture " + n +
           "\"/><pic:cNvPicPr/></pic:nvPicPr>"
           "<pic:blipFill>" + blip + "<a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
           "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"" + std::to_string(cx) +
           "\" cy=\"" + std::to_string(cy) + "\"/></a:xfrm>"
           "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr>"
           "</pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing>";
}

// SVG 嵌入：外层 blip 挂 1px 占位 PNG（OOXML 结构必需件），真正的矢量内容
// 由 svgBlip 扩展引用（Word 2016+ 原生渲染）。
std::string SvgDrawingXml(int pictureId, int pngRel, int svgRel, long long cx, long long cy) {
    const std::string blipInner =
        "<a:extLst><a:ext uri=\"{96DAC541-7B7A-43D3-8B79-37D633B846F1}\">"
        "<asvg:svgBlip xmlns:asvg=\"http://schemas.microsoft.com/office/drawing/2016/SVG/main\""
        " r:embed=\"rId" + std::to_string(svgRel) + "\"/></a:ext></a:extLst>";
    return DrawingXml(pictureId, pngRel, cx, cy, blipInner);
}

// 图片的 src/宽度属性来自原始标记（rawBegin..rawEnd 指回行内输入）。
std::string HtmlAttrValue(const std::string& markup, const char* attr) {
    const std::string needle = std::string(attr) + "=";
    size_t at = markup.find(needle);
    while (at != std::string::npos &&
           at > 0 && (std::isalnum(static_cast<unsigned char>(markup[at - 1])))) {
        at = markup.find(needle, at + 1);
    }
    if (at == std::string::npos) return {};
    size_t i = at + needle.size();
    if (i >= markup.size()) return {};
    const char quote = markup[i] == '"' || markup[i] == '\'' ? markup[i++] : 0;
    const size_t begin = i;
    while (i < markup.size() &&
           (quote ? markup[i] != quote : !std::isspace(static_cast<unsigned char>(markup[i])))) {
        ++i;
    }
    return markup.substr(begin, i - begin);
}

// 行内内容 -> runs。`source` 是传给 ParseInline 的同一份 UTF-8 输入，
// 用于从 rawBegin/rawEnd 取回图片标记。
void WalkInline(DocxCtx& ctx, const std::string& source, const std::vector<InlineSpan>& spans,
                DocxRun props, std::string& out, bool inFootnote) {
    for (const InlineSpan& span : spans) {
        if (span.flags & 128u) { // 行内公式 -> OMML
            std::string omml;
            std::wstring latex;
            if (span.rawBegin != static_cast<size_t>(-1) &&
                span.rawEnd > span.rawBegin && span.rawBegin < source.size()) {
                const size_t end = std::min(span.rawEnd, source.size());
                latex = wui::Utf8ToWide(source.substr(span.rawBegin, end - span.rawBegin));
                // 剥 $ 定界符
                const size_t b = latex.front() == L'$' ? 1 : 0;
                size_t e = latex.size();
                while (e > b && latex[e - 1] == L'$') --e;
                latex = latex.substr(b, e - b);
            } else {
                latex = span.text;
            }
            if (LatexToOmml(latex, omml)) {
                out += "<m:oMath>" + omml + "</m:oMath>";
            } else {
                DocxRun code = props;
                code.code = true;
                out += TextRun(ctx.ink, latex, code);
            }
            continue;
        }
        if (span.flags & 64u) { // 脚注引用
            if (!inFootnote) {
                int number = 0;
                const std::wstring digits = span.text.size() > 2 ? span.text.substr(1, span.text.size() - 2) : L"";
                try {
                    number = std::stoi(digits);
                } catch (...) {
                    number = 0;
                }
                if (number > 0) {
                    out += "<w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>"
                           "<w:footnoteReference w:id=\"" + std::to_string(number) + "\"/></w:r>";
                    continue;
                }
            }
            DocxRun sup = props;
            sup.italic = true;
            out += TextRun(ctx.ink, span.text, sup);
            continue;
        }
        // 图片徽章：kLink + "[图] " 前缀
        const bool imageBadge =
            (span.flags & 16u) && span.rawBegin != static_cast<size_t>(-1) &&
            span.rawEnd > span.rawBegin && span.text.rfind(L"[图] ", 0) == 0;
        if (imageBadge && !inFootnote) {
            const size_t end = std::min(span.rawEnd, source.size());
            const std::string markup = source.substr(span.rawBegin, end - span.rawBegin);
            const std::string src = span.dest;
            const bool remote =
                src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0;
            std::wstring alt = span.text.substr(4);
            if (!remote && !src.empty()) {
                std::filesystem::path path = wui::Utf8ToWide(src);
                if (path.is_relative() && !ctx.state.filePath.empty()) {
                    path = std::filesystem::path(ctx.state.filePath).parent_path() / path;
                }
                bool ok = false;
                const std::string bytes = ReadFileBytes(path.wstring(), ok);
                int width = 0, height = 0;
                if (ok && ImageDimensions(bytes, width, height)) {
                    std::string extension = path.extension().string();
                    std::transform(extension.begin(), extension.end(), extension.begin(),
                                   [](char c) { return static_cast<char>(std::tolower(c)); });
                    if (extension == ".jpg") extension = ".jpeg";
                    const std::string name = "image" + std::to_string(ctx.media.size() + 1) +
                                             extension;
                    ctx.media.push_back({name, bytes});
                    const int rel = ctx.AddImageRel(name);
                    long long cx, cy;
                    FitEmu(static_cast<float>(width), static_cast<float>(height), cx, cy);
                    const std::string attrW = HtmlAttrValue(markup, "width");
                    if (!attrW.empty()) {
                        try {
                            const float targetW = static_cast<float>(std::stoi(attrW));
                            if (targetW > 0) {
                                cy = static_cast<long long>(static_cast<double>(cy) * targetW *
                                                            kEmuPerPixel / cx);
                                cx = static_cast<long long>(targetW * kEmuPerPixel);
                            }
                        } catch (...) {
                        }
                    }
                    if (cx > kMaxImageEmu) {
                        cy = static_cast<long long>(static_cast<double>(cy) * kMaxImageEmu / cx);
                        cx = kMaxImageEmu;
                    }
                    out += "<w:r>" + DrawingXml(ctx.nextPictureId++, rel, cx, cy) + "</w:r>";
                    continue;
                }
            }
            DocxRun altProps = props;
            altProps.italic = true;
            altProps.muted = true;
            out += TextRun(ctx.ink, alt.empty() ? wui::Utf8ToWide(src) : alt, altProps);
            continue;
        }
        if (span.flags & 16u) { // 链接
            std::string dest = span.dest;
            if (dest.empty() &&
                (span.text.rfind(L"http://", 0) == 0 || span.text.rfind(L"https://", 0) == 0)) {
                dest = wui::WideToUtf8(span.text);
            }
            DocxRun linkProps = props;
            linkProps.colorOverride = ctx.ink.link;
            linkProps.underline = true;
            if (!dest.empty() && !inFootnote) {
                const int rel = ctx.AddLinkRel(dest);
                out += "<w:hyperlink r:id=\"rId" + std::to_string(rel) + "\" w:history=\"1\">" +
                       TextRun(ctx.ink, span.text, linkProps) + "</w:hyperlink>";
            } else {
                out += TextRun(ctx.ink, span.text, linkProps);
            }
            continue;
        }
        DocxRun run = props;
        run.bold = run.bold || (span.flags & 1u) != 0;
        run.italic = run.italic || (span.flags & 2u) != 0;
        run.strike = run.strike || (span.flags & 4u) != 0;
        run.code = run.code || (span.flags & 8u) != 0;
        run.highlight = run.highlight || (span.flags & 32u) != 0;
        out += TextRun(ctx.ink, span.text, run);
    }
}

// 收集 [^label] 引用（与预览 EnsureFootnoteCache 的编号次序一致：按文档出现序）。
void CollectFootnoteRefs(const std::string& text, std::vector<std::string>& out) {
    for (size_t i = text.find("[^"); i != std::string::npos; i = text.find("[^", i + 2)) {
        const size_t close = text.find(']', i + 2);
        if (close == std::string::npos || close == i + 2) continue;
        bool space = false;
        for (size_t k = i + 2; k < close; ++k) {
            if (std::isspace(static_cast<unsigned char>(text[k]))) space = true;
        }
        if (space) continue;
        out.push_back(text.substr(i + 2, close - i - 2));
        i = close - 1;
    }
}

// 数学块 / Mermaid 块的源码行（剥 $$ 定界行）。
std::vector<std::string> VerbatimLines(const AppState& state, const Block& block,
                                       bool stripDollars) {
    std::vector<std::string> lines;
    for (size_t line = block.lineBegin; line < block.lineEnd && line < state.buffer.LineCount();
         ++line) {
        std::string text = state.buffer.Line(line);
        if (line == block.lineBegin) {
            const size_t ls = state.buffer.LineStart(line);
            const size_t cut = std::min(block.contentStart - ls, text.size());
            text.erase(0, cut);
        }
        lines.push_back(std::move(text));
    }
    if (stripDollars && !lines.empty()) {
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
        };
        std::string& first = lines.front();
        trim(first);
        if (first == "$$") lines.erase(lines.begin());
        if (!lines.empty()) {
            std::string& last = lines.back();
            trim(last);
            if (last.size() >= 2 && last.compare(last.size() - 2, 2, "$$") == 0) {
                last.resize(last.size() - 2);
                trim(last);
                if (last.empty()) lines.pop_back();
            }
        }
    }
    return lines;
}

std::string CodeParagraph(DocxCtx& ctx, const std::vector<std::string>& lines,
                          const std::string& language) {
    const Lang lang = LangFromString(language);
    bool inBlockComment = false;
    std::string xml = "<w:p><w:pPr><w:pStyle w:val=\"CodeBlock\"/></w:pPr>";
    bool first = true;
    for (const std::string& lineUtf8 : lines) {
        if (!first) xml += "<w:r><w:br/></w:r>";
        first = false;
        const std::wstring line = wui::Utf8ToWide(lineUtf8);
        const std::vector<Tok> toks = HighlightLine(line, lang, inBlockComment);
        // HighlightLine 只产出"高亮片段"（标识符/数字/字符串/注释等），
        // 片段之间的空格与标点不在 token 里，需按游标补齐，否则会整体丢失。
        const DocxRun gapProps = [] {
            DocxRun p;
            p.code = true;
            return p;
        }();
        size_t cursor = 0;
        bool empty = true;
        for (const Tok& tok : toks) {
            if (tok.start > cursor) {
                const std::wstring gap = line.substr(cursor, tok.start - cursor);
                if (gap.find_first_not_of(L" \t") != std::wstring::npos) empty = false;
                xml += TextRun(ctx.ink, gap, gapProps);
            }
            const std::wstring piece = line.substr(tok.start, tok.len);
            if (piece.find_first_not_of(L" \t") != std::wstring::npos) empty = false;
            DocxRun props;
            props.code = true;
            props.colorOverride = TokColor(tok.kind);
            xml += TextRun(ctx.ink, piece, props);
            cursor = tok.start + tok.len;
        }
        if (cursor < line.size()) {
            const std::wstring tail = line.substr(cursor);
            if (tail.find_first_not_of(L" \t") != std::wstring::npos) empty = false;
            xml += TextRun(ctx.ink, tail, gapProps);
        }
        if (empty) xml += "<w:r><w:t xml:space=\"preserve\"> </w:t></w:r>";
    }
    xml += "</w:p>";
    return xml;
}

std::string TableCellPara(DocxCtx& ctx, const std::wstring& text, int align, bool header) {
    std::string pPr;
    if (align > 0) pPr = "<w:pPr><w:jc w:val=\"right\"/></w:pPr>";
    else if (align == 0) pPr = "<w:pPr><w:jc w:val=\"center\"/></w:pPr>";
    std::string runs;
    const std::string utf8 = wui::WideToUtf8(text);
    InlineRefs refs;
    const std::vector<InlineSpan> spans = ParseInline(utf8, &refs);
    DocxRun props;
    props.bold = header;
    WalkInline(ctx, utf8, spans, props, runs, false);
    return "<w:p>" + pPr + (runs.empty() ? "" : runs) + "</w:p>";
}

std::string TableXml(DocxCtx& ctx, const Block& block) {
    const size_t size = ctx.state.buffer.Size();
    const size_t begin = std::min(block.start, size);
    const size_t end = std::min(block.end, size);
    if (end <= begin) return {};
    const TableData table = ParseTable(ctx.state.buffer.Slice(begin, end - begin));
    const size_t columns = table.header.size();
    if (columns == 0) return {};

    // 按各列最大显示宽度分配列宽（CJK 记 2），总宽贴近 A4 正文。
    auto displayWidth = [](const std::wstring& s) {
        float w = 0;
        for (wchar_t c : s) w += c >= 0x2E80 ? 2.0f : 1.0f;
        return std::max(4.0f, w);
    };
    std::vector<float> widths(columns, 4.0f);
    auto widen = [&](const std::vector<std::wstring>& cells) {
        for (size_t c = 0; c < columns && c < cells.size(); ++c) {
            widths[c] = std::max(widths[c], displayWidth(cells[c]));
        }
    };
    widen(table.header);
    for (const auto& row : table.rows) widen(row);
    float sum = 0;
    for (float w : widths) sum += w;
    constexpr int kTotalTwips = 9638; // A4 双 2cm 页边距正文宽
    std::vector<int> grid(columns);
    for (size_t c = 0; c < columns; ++c) {
        grid[c] = std::max(500, static_cast<int>(widths[c] / sum * kTotalTwips));
    }

    const std::string borders =
        "<w:tblBorders>"
        "<w:top w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "<w:left w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "<w:bottom w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "<w:right w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "<w:insideH w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "<w:insideV w:val=\"single\" w:sz=\"4\" w:color=\"" + ctx.ink.border + "\"/>"
        "</w:tblBorders>";
    std::string xml = "<w:tbl><w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>" + borders +
                      "</w:tblPr><w:tblGrid>";
    for (int w : grid) xml += "<w:gridCol w:w=\"" + std::to_string(w) + "\"/>";
    xml += "</w:tblGrid>";

    auto emitRow = [&](const std::vector<std::wstring>& cells, bool header) {
        xml += "<w:tr>";
        if (header) xml += "<w:trPr><w:tblHeader/></w:trPr>";
        for (size_t c = 0; c < columns; ++c) {
            const int align = c < table.align.size() ? table.align[c] : -1;
            xml += "<w:tc><w:tcPr><w:tcW w:w=\"" + std::to_string(grid[c]) +
                   "\" w:type=\"dxa\"/>";
            if (header) {
                xml += "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" +
                       ctx.ink.tableHeaderBg + "\"/>";
            }
            xml += "</w:tcPr>" +
                   TableCellPara(ctx, c < cells.size() ? cells[c] : L"", align, header) +
                   "</w:tc>";
        }
        xml += "</w:tr>";
    };
    emitRow(table.header, true);
    for (const auto& row : table.rows) emitRow(row, false);
    xml += "</w:tbl><w:p/>";
    return xml;
}

// 一行/一块的行内内容；quoteProps 供引用块统一套灰色。
std::string ParagraphRuns(DocxCtx& ctx, const Block& block, DocxRun props) {
    const size_t size = ctx.state.buffer.Size();
    const size_t begin = std::min(block.contentStart, size);
    const size_t end = std::min(block.end, size);
    if (end <= begin) return {};
    const std::string text = ctx.state.buffer.Slice(begin, end - begin);
    InlineRefs refs;
    refs.footnotes = ctx.footnoteNumbers;
    refs.links = ctx.state.doc.linkDefs;
    const std::vector<InlineSpan> spans = ParseInline(text, &refs);
    std::string out;
    WalkInline(ctx, text, spans, props, out, false);
    return out;
}

// 标题正文：剥 ATX 收尾的 " ###"。
std::string HeadingText(const AppState& state, const Block& block) {
    const size_t size = state.buffer.Size();
    const size_t begin = std::min(block.contentStart, size);
    const size_t end = std::min(block.end, size);
    std::string text = end > begin ? state.buffer.Slice(begin, end - begin) : std::string();
    size_t cut = text.size();
    while (cut > 0 && (text[cut - 1] == ' ' || text[cut - 1] == '\t')) --cut;
    size_t hashes = cut;
    while (hashes > 0 && text[hashes - 1] == '#') --hashes;
    if (hashes > 0 && cut > hashes && (cut - hashes) <= 4 && text[hashes - 1] == ' ') {
        cut = hashes;
        while (cut > 0 && (text[cut - 1] == ' ' || text[cut - 1] == '\t')) --cut;
    }
    return text.substr(0, cut);
}

void WalkBlocks(DocxCtx& ctx) {
    const std::vector<Block>& blocks = ctx.state.doc.blocks;
    const AppState& state = ctx.state;
    for (size_t idx = 0; idx < blocks.size(); ++idx) {
        const Block& block = blocks[idx];
        // 上一块是列表项时，同层级连续列表沿用同一 numId。
        const Block* previous = idx > 0 ? &blocks[idx - 1] : nullptr;
        const bool listContinues =
            previous &&
            ((block.kind == BlockKind::Bullet && previous->kind == BlockKind::Bullet) ||
             (block.kind == BlockKind::Ordered && previous->kind == BlockKind::Ordered &&
              previous->ordinal < block.ordinal));

        switch (block.kind) {
            case BlockKind::Heading: {
                const int level = std::clamp(block.level, 1, 6);
                InlineRefs refs;
                refs.links = state.doc.linkDefs;
                refs.footnotes = ctx.footnoteNumbers;
                const std::string source = HeadingText(state, block);
                std::string runs;
                WalkInline(ctx, source, ParseInline(source, &refs), DocxRun{}, runs, false);
                ctx.body += "<w:p><w:pPr><w:pStyle w:val=\"Heading" +
                            std::to_string(level) + "\"/></w:pPr>" + runs + "</w:p>";
                break;
            }
            case BlockKind::Paragraph: {
                const DocxRun props;
                std::string runs = ParagraphRuns(ctx, block, props);
                // 软换行的后续 Paragraph 块并入同一段（<w:br/> 分隔）。
                size_t lineEnd = block.lineEnd;
                while (idx + 1 < blocks.size()) {
                    const Block& next = blocks[idx + 1];
                    if (next.kind != BlockKind::Paragraph || next.lineBegin != lineEnd) break;
                    ++idx;
                    lineEnd = next.lineEnd;
                    runs += "<w:r><w:br/></w:r>" + ParagraphRuns(ctx, next, props);
                }
                ctx.body += "<w:p>" + runs + "</w:p>";
                break;
            }
            case BlockKind::Bullet:
            case BlockKind::Ordered:
            case BlockKind::Task: {
                ctx.hasLists = true;
                const int level = std::clamp(block.level, 0, 8);
                std::string pPr = "<w:pPr>";
                if (block.kind == BlockKind::Task) {
                    pPr += "<w:ind w:left=\"" +
                           std::to_string(720 + level * 360) + "\"/>";
                } else {
                    int numId = 1;
                    if (block.kind == BlockKind::Ordered) {
                        // 与上一个有序项不同属一条列表（层级变化或序号回退）时开新编号实例
                        const bool continues =
                            listContinues && previous->level == block.level &&
                            previous->ordinal < block.ordinal;
                        if (!continues) {
                            ctx.orderedStarts.push_back(std::max(1, block.ordinal));
                            ++ctx.nextOrderedNumId;
                        }
                        numId = ctx.nextOrderedNumId;
                    }
                    pPr += "<w:numPr><w:ilvl w:val=\"" + std::to_string(level) +
                           "\"/><w:numId w:val=\"" + std::to_string(numId) +
                           "\"/></w:numPr>";
                }
                pPr += "</w:pPr>";
                std::string runs;
                DocxRun bodyProps;
                if (block.kind == BlockKind::Task) {
                    runs += TextRun(ctx.ink, block.taskDone ? L"☑ " : L"☐ ", DocxRun{});
                    if (block.taskDone) {
                        bodyProps.strike = true;
                        bodyProps.muted = true;
                    }
                }
                runs += ParagraphRuns(ctx, block, bodyProps);
                ctx.body += "<w:p>" + pPr + runs + "</w:p>";
                break;
            }
            case BlockKind::Quote: {
                const int level = std::clamp(block.level, 1, 6);
                DocxRun props;
                props.muted = true;
                const std::string runs = ParagraphRuns(ctx, block, props);
                ctx.body += "<w:p><w:pPr><w:pBdr><w:left w:val=\"single\" w:sz=\"24\" "
                            "w:space=\"12\" w:color=\"" + ctx.ink.quoteBorder +
                            "\"/></w:pBdr><w:ind w:left=\"" +
                            std::to_string(360 * level) + "\"/></w:pPr>" + runs + "</w:p>";
                break;
            }
            case BlockKind::Code: {
                if (block.language == "mermaid") {
                    std::string source;
                    for (const std::string& line : VerbatimLines(state, block, false)) {
                        source += line + '\n';
                    }
                    MermaidGraph graph = ParseMermaid(source);
                    if (graph.valid) {
                        const auto measure = [](const std::wstring& text, float fontSize) {
                            if (auto* svc = wui::TextSystem::Get()) {
                                return svc->Measure(text, fontSize, wui::WeightNormal).w;
                            }
                            return fontSize * 0.55f * static_cast<float>(text.size());
                        };
                        LayoutMermaid(graph, 640.0f, measure);
                        const std::string svg = MermaidToSvg(graph);
                        if (!svg.empty()) {
                            const std::string svgName =
                                "image" + std::to_string(ctx.media.size() + 1) + ".svg";
                            const std::string pngName =
                                "image" + std::to_string(ctx.media.size() + 2) + ".png";
                            ctx.media.push_back({svgName, svg});
                            ctx.media.push_back({pngName, DecodeBase64(kPlaceholderPngBase64)});
                            const int svgRel = ctx.AddImageRel(svgName);
                            const int pngRel = ctx.AddImageRel(pngName);
                            long long cx, cy;
                            FitEmu(graph.width + 20.0f, graph.height + 20.0f, cx, cy);
                            ctx.body += "<w:p><w:pPr><w:jc w:val=\"center\"/></w:pPr><w:r>" +
                                        SvgDrawingXml(ctx.nextPictureId++, pngRel, svgRel, cx,
                                                      cy) + "</w:r></w:p>";
                            break;
                        }
                    }
                    // 解析失败：按普通代码块输出源码
                }
                const bool fenced = block.fenced;
                size_t first = block.lineBegin + (fenced ? 1 : 0);
                size_t last = block.lineEnd;
                if (fenced && last > first && last <= state.buffer.LineCount()) {
                    const std::string fence = state.buffer.Line(last - 1);
                    if (fence.find("```") == 0 || fence.find("~~~") == 0) --last;
                }
                std::vector<std::string> lines;
                for (size_t line = first; line < last && line < state.buffer.LineCount(); ++line) {
                    lines.push_back(state.buffer.Line(line));
                }
                ctx.body += CodeParagraph(ctx, lines, block.language);
                break;
            }
            case BlockKind::Table: {
                ctx.body += TableXml(ctx, block);
                break;
            }
            case BlockKind::Math: {
                std::string latex;
                for (const std::string& line : VerbatimLines(state, block, true)) {
                    if (!latex.empty()) latex += ' ';
                    latex += line;
                }
                std::string omml;
                if (LatexToOmml(wui::Utf8ToWide(latex), omml)) {
                    ctx.body += "<w:p><m:oMathPara><m:oMathParaPr><m:jc m:val=\"center\"/>"
                                "</m:oMathParaPr><m:oMath>" + omml + "</m:oMath></m:oMathPara></w:p>";
                } else {
                    ctx.body += CodeParagraph(ctx, {latex}, "");
                }
                break;
            }
            case BlockKind::HorizontalRule: {
                ctx.body += "<w:p><w:pPr><w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" "
                            "w:space=\"1\" w:color=\"" + ctx.ink.rule +
                            "\"/></w:pBdr></w:pPr></w:p>";
                break;
            }
            case BlockKind::Footnote: {
                const size_t size = state.buffer.Size();
                const size_t begin = std::min(block.contentStart, size);
                const size_t end = std::min(block.end, size);
                ctx.footnoteBodies.push_back(
                    {block.label, end > begin ? state.buffer.Slice(begin, end - begin)
                                              : std::string()});
                break;
            }
            case BlockKind::DetailsSummary: {
                DocxRun props;
                props.bold = true;
                const std::string runs = ParagraphRuns(ctx, block, props);
                ctx.body += "<w:p>" + runs + "</w:p>";
                break;
            }
            case BlockKind::LinkDef:
            case BlockKind::DetailsTag:
                break;
        }
    }

    // 脚注定义 -> footnotes.xml（按 label -> 编号映射）
    if (!ctx.footnoteBodies.empty() && !ctx.footnoteNumbers.empty()) {
        // 排序：编号顺序
        std::stable_sort(ctx.footnoteBodies.begin(), ctx.footnoteBodies.end(),
                         [&](const auto& a, const auto& b) {
                             const auto ia = ctx.footnoteNumbers.find(a.first);
                             const auto ib = ctx.footnoteNumbers.find(b.first);
                             return (ia == ctx.footnoteNumbers.end() ? 9999 : ia->second) <
                                    (ib == ctx.footnoteNumbers.end() ? 9999 : ib->second);
                         });
        for (const auto& [label, text] : ctx.footnoteBodies) {
            const auto found = ctx.footnoteNumbers.find(label);
            if (found == ctx.footnoteNumbers.end()) continue;
            ctx.anyFootnote = true;
            InlineRefs refs;
            refs.links = state.doc.linkDefs;
            std::string runs;
            WalkInline(ctx, text, ParseInline(text, &refs), DocxRun{}, runs, true);
            ctx.footnoteXml += "<w:footnote w:id=\"" + std::to_string(found->second) +
                               "\"><w:p><w:r><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr>"
                               "<w:footnoteRef/></w:r><w:r><w:t xml:space=\"preserve\"> </w:t>"
                               "</w:r>" + runs + "</w:p></w:footnote>";
        }
    }
}

// ---------------------------------------------------------------------------
// 包装配
// ---------------------------------------------------------------------------

std::string StylesXml(const DocxInk& ink) {
    const std::string bodyRun =
        RFonts(kBodyFont) + "<w:color w:val=\"" + ink.text + "\"/>" +
        "<w:sz w:val=\"" + std::to_string(kBodyHalfPoints) + "\"/><w:szCs w:val=\"" +
        std::to_string(kBodyHalfPoints) + "\"/>";
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:docDefaults><w:rPrDefault><w:rPr>" + bodyRun +
        "</w:rPr></w:rPrDefault><w:pPrDefault><w:pPr>"
        "<w:spacing w:after=\"160\" w:line=\"312\" w:lineRule=\"auto\"/>"
        "</w:pPr></w:pPrDefault></w:docDefaults>"
        "<w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\">"
        "<w:name w:val=\"Normal\"/><w:rPr>" + bodyRun + "</w:rPr></w:style>";
    for (int level = 1; level <= 6; ++level) {
        const std::string n = std::to_string(level);
        const std::string size = std::to_string(HeadingHalfPoints(level));
        xml += "<w:style w:type=\"paragraph\" w:styleId=\"Heading" + n +
               "\"><w:name w:val=\"heading " + n + "\"/><w:basedOn w:val=\"Normal\"/>"
               "<w:pPr><w:keepNext/><w:spacing w:before=\"280\" w:after=\"120\"/>";
        // 与预览一致：h1/h2 下有分隔线
        if (level <= 2) {
            xml += "<w:pBdr><w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"4\" w:color=\"" +
                   ink.border + "\"/></w:pBdr>";
        }
        xml += "<w:outlineLvl w:val=\"" + std::to_string(level - 1) +
               "\"/></w:pPr><w:rPr><w:b/><w:color w:val=\"" + ink.text +
               "\"/><w:sz w:val=\"" + size + "\"/><w:szCs w:val=\"" + size +
               "\"/></w:rPr></w:style>";
    }
    xml += "<w:style w:type=\"paragraph\" w:styleId=\"CodeBlock\">"
           "<w:name w:val=\"Code Block\"/><w:basedOn w:val=\"Normal\"/>"
           "<w:pPr><w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"" + ink.codeBg +
           "\"/><w:spacing w:after=\"160\"/></w:pPr>"
           "<w:rPr>" + RFonts(kMonoFont) +
           "<w:sz w:val=\"" + std::to_string(kMonoHalfPoints) + "\"/><w:szCs w:val=\"" +
           std::to_string(kMonoHalfPoints) + "\"/></w:rPr></w:style>"
           "<w:style w:type=\"character\" w:styleId=\"Hyperlink\">"
           "<w:name w:val=\"Hyperlink\"/><w:rPr><w:color w:val=\"" + ink.link +
           "\"/><w:u w:val=\"single\"/></w:rPr></w:style>"
           "</w:styles>";
    return xml;
}

std::string NumberingXml(const DocxCtx& ctx) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:abstractNum w:abstractNumId=\"0\">";
    const wchar_t* bullets[3] = {L"•", L"◦", L"▪"};
    for (int level = 0; level < 9; ++level) {
        xml += "<w:lvl w:ilvl=\"" + std::to_string(level) +
               "\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"" +
               XmlText(bullets[level % 3]) + "\"/><w:lvlJc w:val=\"left\"/>"
               "<w:pPr><w:ind w:left=\"" + std::to_string(360 + level * 360) +
               "\" w:hanging=\"360\"/></w:pPr></w:lvl>";
    }
    xml += "</w:abstractNum><w:abstractNum w:abstractNumId=\"1\">";
    for (int level = 0; level < 9; ++level) {
        xml += "<w:lvl w:ilvl=\"" + std::to_string(level) +
               "\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/><w:lvlText w:val=\"%" +
               std::to_string(level + 1) + ".\"/><w:lvlJc w:val=\"left\"/>"
               "<w:pPr><w:ind w:left=\"" + std::to_string(360 + level * 360) +
               "\" w:hanging=\"360\"/></w:pPr></w:lvl>";
    }
    xml += "</w:abstractNum><w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num>";
    for (size_t i = 0; i < ctx.orderedStarts.size(); ++i) {
        xml += "<w:num w:numId=\"" + std::to_string(i + 2) +
               "\"><w:abstractNumId w:val=\"1\"/>"
               "<w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"" +
               std::to_string(ctx.orderedStarts[i]) + "\"/></w:lvlOverride></w:num>";
    }
    xml += "</w:numbering>";
    return xml;
}

} // namespace

bool ExportDocxFile(const std::shared_ptr<AppState>& state, const std::wstring& filePath,
                    const DocxExportOptions& /*options*/, std::wstring* errorOut) {
    if (errorOut) errorOut->clear();
    if (!state) {
        if (errorOut) *errorOut = L"当前没有可导出的文档状态。";
        return false;
    }
    if (filePath.empty()) {
        if (errorOut) *errorOut = L"未指定 Word 保存路径。";
        return false;
    }
    std::wstring outPath = filePath;
    if (std::filesystem::path(outPath).extension() != L".docx") outPath += L".docx";
    {
        const auto same = [&](const std::wstring& a, const std::wstring& b) {
            std::error_code ec;
            const auto pa = std::filesystem::absolute(std::filesystem::path(a), ec).lexically_normal();
            const auto pb = std::filesystem::absolute(std::filesystem::path(b), ec).lexically_normal();
            return !ec && pa == pb;
        };
        if (!state->filePath.empty() && same(outPath, state->filePath)) {
            if (errorOut) *errorOut = L"导出路径与当前 Markdown 源文件相同，请另选一个文件名。";
            return false;
        }
    }

    // 确保流式解析已完成，导出的才是全文。
    for (int i = 0; i < 500 && state->parser && !state->parser->Done(); ++i) {
        state->ParseBudget(size_t{1} << 20, 100.0);
    }

    DocxCtx ctx(*state);

    // 脚注编号：按文档出现顺序（引用先于定义，与预览一致）。
    {
        std::vector<std::string> labels;
        const size_t size = state->buffer.Size();
        for (const Block& block : state->doc.blocks) {
            if (block.kind == BlockKind::Footnote) {
                labels.push_back(block.label);
            } else if (block.kind != BlockKind::Code &&
                       block.kind != BlockKind::Math &&
                       block.kind != BlockKind::LinkDef) {
                const size_t begin = std::min(block.contentStart, size);
                const size_t end = std::min(block.end, size);
                if (end > begin) CollectFootnoteRefs(state->buffer.Slice(begin, end - begin), labels);
            }
        }
        size_t number = 1;
        for (const std::string& label : labels) {
            if (ctx.footnoteNumbers.emplace(label, number).second) ++number;
        }
    }

    WalkBlocks(ctx);

    std::string document =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<w:document "
        "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
        "xmlns:m=\"http://schemas.openxmlformats.org/officeDocument/2006/math\" "
        "xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\">"
        "<w:body>" + ctx.body +
        "<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/>"
        "<w:pgMar w:top=\"1134\" w:right=\"1134\" w:bottom=\"1134\" w:left=\"1134\" "
        "w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr></w:body></w:document>";

    std::string contentTypes =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
        "relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Default Extension=\"png\" ContentType=\"image/png\"/>"
        "<Default Extension=\"jpeg\" ContentType=\"image/jpeg\"/>"
        "<Default Extension=\"gif\" ContentType=\"image/gif\"/>"
        "<Default Extension=\"svg\" ContentType=\"image/svg+xml\"/>"
        "<Override PartName=\"/word/document.xml\" ContentType=\"application/vnd."
        "openxmlformats-officedocument.wordprocessingml.document.main+xml\"/>"
        "<Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd."
        "openxmlformats-officedocument.wordprocessingml.styles+xml\"/>"
        "<Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd."
        "openxmlformats-officedocument.wordprocessingml.numbering+xml\"/>"
        "<Override PartName=\"/word/settings.xml\" ContentType=\"application/vnd."
        "openxmlformats-officedocument.wordprocessingml.settings+xml\"/>";
    if (ctx.anyFootnote) {
        contentTypes += "<Override PartName=\"/word/footnotes.xml\" ContentType=\"application/"
                        "vnd.openxmlformats-officedocument.wordprocessingml.footnotes+xml\"/>";
    }
    contentTypes += "</Types>";

    const std::string rootRels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
        "2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>";

    std::string documentRels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
        "2006/relationships/styles\" Target=\"styles.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
        "2006/relationships/numbering\" Target=\"numbering.xml\"/>"
        "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
        "2006/relationships/settings\" Target=\"settings.xml\"/>";
    if (ctx.anyFootnote) {
        documentRels += "<Relationship Id=\"rId4\" Type=\"http://schemas.openxmlformats.org/"
                        "officeDocument/2006/relationships/footnotes\" Target=\"footnotes.xml\"/>";
    }
    for (const std::string& rel : ctx.imageRels) documentRels += rel;
    for (const std::string& rel : ctx.linkRels) documentRels += rel;
    documentRels += "</Relationships>";

    const std::string settings =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<w:settings xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:compat><w:compatSetting w:name=\"compatibilityMode\" "
        "w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat>"
        "</w:settings>";

    const std::string footnotesXml =
        ctx.anyFootnote
            ? std::string("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>")
                  + "<w:footnotes xmlns:w=\"http://schemas.openxmlformats.org/"
                    "wordprocessingml/2006/main\">"
                    "<w:footnote w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/>"
                    "</w:r></w:p></w:footnote>"
                    "<w:footnote w:type=\"continuationSeparator\" w:id=\"0\"><w:p><w:r>"
                    "<w:continuationSeparator/></w:r></w:p></w:footnote>" +
                    ctx.footnoteXml + "</w:footnotes>"
            : std::string();

    ZipWriter zip;
    zip.Add("[Content_Types].xml", contentTypes);
    zip.Add("_rels/.rels", rootRels);
    zip.Add("word/document.xml", document);
    if (ctx.anyFootnote) zip.Add("word/footnotes.xml", footnotesXml);
    zip.Add("word/_rels/document.xml.rels", documentRels);
    zip.Add("word/styles.xml", StylesXml(ctx.ink));
    zip.Add("word/numbering.xml", NumberingXml(ctx));
    zip.Add("word/settings.xml", settings);
    for (const auto& [name, bytes] : ctx.media) zip.Add("word/media/" + name, bytes);
    const std::string package = zip.Finish();

    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (errorOut) *errorOut = L"无法创建输出文件（文件可能被占用或无写入权限）。";
        return false;
    }
    out.write(package.data(), static_cast<std::streamsize>(package.size()));
    out.close();
    if (!out.good()) {
        DeleteFileW(outPath.c_str());
        if (errorOut) *errorOut = L"写入 Word 文件失败（磁盘空间或权限问题）。";
        return false;
    }
    return true;
}

} // namespace jrim

