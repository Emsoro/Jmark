// Jmark —— 基于 Vditor 的 Markdown 编辑器
//
// 职责划分（与 StepDraw 一致）：文档内容与渲染都在前端（Vditor 负责 Markdown 解析、
// 所见即所得编辑、大纲、主题切换）；
// C++ 提供系统能力：原生文件对话框、文本编解码与原子写入、文件变更检测、
// 本地图片读取（转 data URL）、导出文件落盘、窗口控制、标题与未保存标记。
#include "tauricpp/app.hpp"
#include "tauricpp/dialog.hpp"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#ifndef JMARK_VERSION
#define JMARK_VERSION "1.0.3"
#endif
#ifndef JMARK_VDITOR_VERSION
#define JMARK_VDITOR_VERSION "4.0.1"
#endif

using nlohmann::json;

namespace {

// ---------------------------------------------------------------------------
// 字符串与路径工具
// ---------------------------------------------------------------------------
std::wstring ToWide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), n);
    return out;
}

std::string ToUtf8(const std::wstring& wide) {
    if (wide.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::string BaseName(const std::string& path) {
    const size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string DirName(const std::string& path) {
    const size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? std::string() : path.substr(0, p);
}

std::string LowerExt(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    return ext;
}

// ---------------------------------------------------------------------------
// 文件读写
// ---------------------------------------------------------------------------
bool ReadAllBytes(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) {
        CloseHandle(h);
        return false;
    }
    if (size.QuadPart > 64LL * 1024 * 1024) {  // 64MB 上限，避免误开巨型文件
        CloseHandle(h);
        return false;
    }
    out.assign(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    if (!out.empty()) {
        if (!ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read, nullptr)) {
            CloseHandle(h);
            return false;
        }
    }
    out.resize(read);
    CloseHandle(h);
    return true;
}

bool IsValidUtf8(const std::string& s) {
    if (s.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                               static_cast<int>(s.size()), nullptr, 0) > 0;
}

std::string WideToUtf8Text(const std::wstring& w) { return ToUtf8(w); }

std::string AnsiToUtf8(const std::string& bytes) {
    if (bytes.empty()) return {};
    int n = MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (n <= 0) return bytes;
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_ACP, 0, bytes.data(), static_cast<int>(bytes.size()), w.data(), n);
    return WideToUtf8Text(w);
}

std::string Utf16ToUtf8(const std::string& bytes, bool little_endian) {
    if (bytes.size() < 2) return {};
    std::wstring w;
    w.reserve(bytes.size() / 2);
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
        unsigned char lo = static_cast<unsigned char>(bytes[i]);
        unsigned char hi = static_cast<unsigned char>(bytes[i + 1]);
        wchar_t ch = little_endian ? static_cast<wchar_t>(lo | (hi << 8))
                                   : static_cast<wchar_t>((lo << 8) | hi);
        w.push_back(ch);
    }
    return WideToUtf8Text(w);
}

/// 探测编码并解码为 UTF-8 文本；had_bom 表示原文件带 UTF-8 BOM，保存时原样保留
std::string DecodeText(const std::string& bytes, bool& had_bom) {
    had_bom = false;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        had_bom = true;
        return bytes.substr(3);
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        return Utf16ToUtf8(bytes.substr(2), true);
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
        static_cast<unsigned char>(bytes[1]) == 0xFF) {
        return Utf16ToUtf8(bytes.substr(2), false);
    }
    if (IsValidUtf8(bytes)) return bytes;
    // 非法 UTF-8：按系统 ANSI(GBK) 解码，保证中文老文件可正常打开
    return AnsiToUtf8(bytes);
}

/// 统一换行符为 \n；返回是否原本是 CRLF
bool NormalizeEol(std::string& text) {
    bool crlf = text.find("\r\n") != std::string::npos;
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') continue;  // CRLF 的 CR 丢弃
            out.push_back('\n');                                       // 孤立 CR 视为换行
        } else {
            out.push_back(text[i]);
        }
    }
    text.swap(out);
    return crlf;
}

std::string ApplyEol(const std::string& text, bool crlf) {
    if (!crlf) return text;
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (char c : text) {
        if (c == '\n') out += "\r\n";
        else out.push_back(c);
    }
    return out;
}

/// 原子写入：先写同目录临时文件，再替换目标，避免崩溃/断电导致文件被截断
bool WriteAllBytesAtomic(const std::wstring& path, const std::string& data) {
    std::wstring tmp = path + L".jmark-tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;

    DWORD written = 0;
    bool ok = data.empty() ||
              (WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
               written == data.size());
    if (ok) FlushFileBuffers(h);
    CloseHandle(h);

    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

uint64_t FileMtimeMs(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    ULARGE_INTEGER li;
    li.LowPart = data.ftLastWriteTime.dwLowDateTime;
    li.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return li.QuadPart / 10000ULL;  // 100ns → ms
}

uint64_t FileSizeBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    ULARGE_INTEGER li;
    li.LowPart = data.nFileSizeLow;
    li.HighPart = data.nFileSizeHigh;
    return li.QuadPart;
}

// ---------------------------------------------------------------------------
// Base64（本地图片 → data URL）
// ---------------------------------------------------------------------------
std::string Base64Encode(const std::string& bytes) {
    static const char* kTable =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const unsigned int v = (static_cast<unsigned char>(bytes[i]) << 16) |
                               (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                               static_cast<unsigned char>(bytes[i + 2]);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(kTable[(v >> 6) & 0x3F]);
        out.push_back(kTable[v & 0x3F]);
    }
    if (i < bytes.size()) {
        const unsigned int b0 = static_cast<unsigned char>(bytes[i]);
        const unsigned int b1 = (i + 1 < bytes.size()) ? static_cast<unsigned char>(bytes[i + 1]) : 0;
        const unsigned int v = (b0 << 16) | (b1 << 8);
        out.push_back(kTable[(v >> 18) & 0x3F]);
        out.push_back(kTable[(v >> 12) & 0x3F]);
        out.push_back(i + 1 < bytes.size() ? kTable[(v >> 6) & 0x3F] : '=');
        out.push_back('=');
    }
    return out;
}

std::string ImageMime(const std::string& path) {
    const std::string ext = LowerExt(path);
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg" || ext == "jfif") return "image/jpeg";
    if (ext == "gif") return "image/gif";
    if (ext == "webp") return "image/webp";
    if (ext == "bmp") return "image/bmp";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "ico") return "image/x-icon";
    if (ext == "avif") return "image/avif";
    return "";
}

// ---------------------------------------------------------------------------
// 对话框过滤器
// ---------------------------------------------------------------------------
const std::vector<tauricpp::Dialog::FileFilter>& MarkdownFilters() {
    static const std::vector<tauricpp::Dialog::FileFilter> kFilters = {
        {"Markdown 文档", "*.md;*.markdown;*.mdown;*.mkd;*.mdx"},
        {"纯文本", "*.txt"},
        {"所有文件", "*.*"},
    };
    return kFilters;
}

std::vector<tauricpp::Dialog::FileFilter> ParseFilters(const json& args, bool for_image) {
    std::vector<tauricpp::Dialog::FileFilter> filters;
    if (args.contains("filters") && args["filters"].is_array()) {
        for (const auto& f : args["filters"]) {
            if (f.is_object()) {
                filters.push_back({f.value("name", std::string("文件")),
                                   f.value("pattern", std::string("*.*"))});
            }
        }
    }
    if (filters.empty()) {
        if (for_image) {
            filters.push_back({"图片", "*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.svg"});
            filters.push_back({"所有文件", "*.*"});
        } else {
            filters = MarkdownFilters();
        }
    }
    return filters;
}

// ---------------------------------------------------------------------------
// 窗口最大化 / 还原
//
// 无边框窗口是 WS_POPUP + WS_THICKFRAME：调用 SW_RESTORE 还原时，系统按
// “工作区”推断尺寸与位置，实测高宽会有偏差（1640 → 1584），双击标题栏来回
// 切换几次窗口就会一点点“缩水”。这里自己保存最大化前的矩形，还原时精确恢复。
// ---------------------------------------------------------------------------

// 未保存标记：原生关闭（Alt+F4 / 任务栏菜单）时由 C++ 再确认一次。
// 放文件级，OnClose 回调与 set_dirty 命令都要访问。
std::atomic<bool> g_dirty{false};

struct WindowState {
    static RECT& NormalRect() {
        static RECT rect{0, 0, 0, 0};
        return rect;
    }
    static bool& HasNormalRect() {
        static bool has = false;
        return has;
    }

    /// 记录当前（未最大化）窗口矩形作为还原基准
    static void Capture(const tauricpp::Window& window) {
        HWND hwnd = window.GetHwnd();
        if (hwnd && !IsZoomed(hwnd)) {
            GetWindowRect(hwnd, &NormalRect());
            HasNormalRect() = true;
        }
    }

    static void Maximize(tauricpp::Window& window) {
        Capture(window);
        window.Maximize();
    }

    static void Restore(tauricpp::Window& window) {
        HWND hwnd = window.GetHwnd();
        window.Restore();
        if (hwnd && HasNormalRect()) {
            const RECT& r = NormalRect();
            SetWindowPos(hwnd, nullptr, r.left, r.top,
                         r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    static void Toggle(tauricpp::Window& window) {
        if (window.IsMaximized()) Restore(window);
        else Maximize(window);
    }
};

// ---------------------------------------------------------------------------
// 窗口图标
//
// CMake 把 app.ico 以资源 ID 1 编进 exe，那只是“文件图标”（资源管理器里显示的）。
// 窗口 / 任务栏 / Alt-Tab 用的是窗口图标，必须显式 WM_SETICON，否则显示系统默认图标。
// 按系统实际尺寸分别加载，避免把 256×256 硬缩到 16px 导致发虚。
// ---------------------------------------------------------------------------
void ApplyWindowIcon(HWND hwnd) {
    if (!hwnd) return;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    const int bigSize = GetSystemMetrics(SM_CXICON);
    const int smallSize = GetSystemMetrics(SM_CXSMICON);

    auto loadIcon = [inst](int size) -> HICON {
        return static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                             size, size, LR_DEFAULTCOLOR | LR_SHARED));
    };

    // 注意：不要用 big/small 当变量名 —— rpcndr.h 把 small 定义成 char 宏，
    // 写成 `HICON small = ...` 会被展开成 `HICON char = ...` 而编译失败。
    HICON hBig = loadIcon(bigSize);
    if (hBig) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
    }
    HICON hSmall = loadIcon(smallSize);
    if (hSmall) {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
    }
}

}  // namespace

// ===========================================================================
// 入口
// ===========================================================================
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    // ---- 解析命令行：支持 "Jmark.exe 某个.md" 直接打开 ----
    std::string startup_path;
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            for (int i = 1; i < argc; ++i) {
                std::wstring arg = argv[i];
                if (arg.empty() || arg[0] == L'-') continue;
                startup_path = ToUtf8(arg);
                break;
            }
            LocalFree(argv);
        }
    }

    tauricpp::App::Config config;
    config.window_config.title = "Jmark";
    config.window_config.width = 1180;
    config.window_config.height = 820;
    config.window_config.center = true;
    config.window_config.resizable = true;
    config.window_config.decorations = false;          // 无边框：前端自绘标题栏
    config.window_config.devtools = true;              // F12 调试
    config.window_config.bg_color = RGB(250, 250, 252);  // 与前端浅色主题同色，消除白屏

    tauricpp::App app(config);
    auto& bridge = app.GetBridge();

    // ---- 应用信息 ----
    bridge.RegisterCommand("app_info", [startup_path](const json&) -> json {
        return json{
            {"ok", true},
            {"version", JMARK_VERSION},
            {"vditor", JMARK_VDITOR_VERSION},
            {"framework", "TauriCPP"},
            {"startup_path", startup_path},
        };
    });

    // ---- 打开文件（原生对话框） ----
    bridge.RegisterCommand("open_file", [&app](const json&) -> json {
        tauricpp::Dialog::OpenOptions opts;
        opts.title = "打开 Markdown 文件";
        opts.filters = MarkdownFilters();
        auto paths = tauricpp::Dialog::OpenFile(app.GetWindow().GetHwnd(), opts);
        if (paths.empty()) return json{{"ok", false}, {"reason", "cancel"}};

        const std::string& path = paths[0];
        std::string bytes;
        if (!ReadAllBytes(ToWide(path), bytes)) {
            return json{{"ok", false}, {"reason", "read_failed"}, {"path", path}};
        }
        bool bom = false;
        std::string text = DecodeText(bytes, bom);
        const bool crlf = NormalizeEol(text);
        return json{
            {"ok", true},
            {"path", path},
            {"name", BaseName(path)},
            {"content", text},
            {"eol", crlf ? "crlf" : "lf"},
            {"bom", bom},
            {"mtime", FileMtimeMs(ToWide(path))},
            {"size", bytes.size()},
        };
    });

    // ---- 按已知路径打开（拖拽进入、最近文件） ----
    bridge.RegisterCommand("open_path", [](const json& args) -> json {
        const std::string path = args.value("path", "");
        if (path.empty()) return json{{"ok", false}, {"reason", "empty_path"}};

        std::string bytes;
        if (!ReadAllBytes(ToWide(path), bytes)) {
            return json{{"ok", false}, {"reason", "read_failed"}, {"path", path}};
        }
        bool bom = false;
        std::string text = DecodeText(bytes, bom);
        const bool crlf = NormalizeEol(text);
        return json{
            {"ok", true},
            {"path", path},
            {"name", BaseName(path)},
            {"content", text},
            {"eol", crlf ? "crlf" : "lf"},
            {"bom", bom},
            {"mtime", FileMtimeMs(ToWide(path))},
            {"size", bytes.size()},
        };
    });

    // ---- 保存（已知路径，原子写入） ----
    bridge.RegisterCommand("save_file", [](const json& args) -> json {
        const std::string path = args.value("path", "");
        if (path.empty()) return json{{"ok", false}, {"reason", "empty_path"}};

        std::string data = args.value("content", "");
        const bool crlf = args.value("eol", std::string("lf")) == "crlf";
        const bool bom = args.value("bom", false);
        data = ApplyEol(data, crlf);
        if (bom) data.insert(0, "\xEF\xBB\xBF");

        if (!WriteAllBytesAtomic(ToWide(path), data)) {
            return json{{"ok", false}, {"reason", "write_failed"}, {"path", path}};
        }
        return json{
            {"ok", true},
            {"path", path},
            {"mtime", FileMtimeMs(ToWide(path))},
            {"size", data.size()},
        };
    });

    // ---- 另存为（原生对话框 + 写入） ----
    bridge.RegisterCommand("save_file_as", [&app](const json& args) -> json {
        tauricpp::Dialog::SaveOptions opts;
        opts.title = "保存 Markdown 文件";
        opts.default_filename = args.value("default_name", std::string("未命名.md"));
        opts.default_path = args.value("default_dir", std::string(""));
        opts.filters = MarkdownFilters();

        auto path = tauricpp::Dialog::SaveFile(app.GetWindow().GetHwnd(), opts);
        if (!path) return json{{"ok", false}, {"reason", "cancel"}};

        std::string data = args.value("content", "");
        data = ApplyEol(data, args.value("eol", std::string("lf")) == "crlf");
        if (args.value("bom", false)) data.insert(0, "\xEF\xBB\xBF");

        if (!WriteAllBytesAtomic(ToWide(*path), data)) {
            return json{{"ok", false}, {"reason", "write_failed"}, {"path", *path}};
        }
        return json{
            {"ok", true},
            {"path", *path},
            {"name", BaseName(*path)},
            {"mtime", FileMtimeMs(ToWide(*path))},
            {"size", data.size()},
        };
    });

    // ---- 文件状态（外部修改检测） ----
    bridge.RegisterCommand("file_stat", [](const json& args) -> json {
        const std::string path = args.value("path", "");
        if (path.empty()) return json{{"ok", false}, {"reason", "empty_path"}};
        const std::wstring wpath = ToWide(path);
        const uint64_t mtime = FileMtimeMs(wpath);
        if (mtime == 0) return json{{"ok", false}, {"reason", "missing"}, {"path", path}};
        return json{{"ok", true}, {"path", path}, {"mtime", mtime}, {"size", FileSizeBytes(wpath)}};
    });

    // ---- 读取本地图片 → base64（插入文档时转成 data URL） ----
    bridge.RegisterCommand("read_image", [](const json& args) -> json {
        const std::string path = args.value("path", "");
        if (path.empty()) return json{{"ok", false}, {"reason", "empty_path"}};

        const std::string mime = ImageMime(path);
        if (mime.empty()) return json{{"ok", false}, {"reason", "unsupported"}, {"path", path}};

        const uint64_t size = FileSizeBytes(ToWide(path));
        if (size == 0) return json{{"ok", false}, {"reason", "missing"}, {"path", path}};
        if (size > 24ULL * 1024 * 1024) return json{{"ok", false}, {"reason", "too_large"}};

        std::string bytes;
        if (!ReadAllBytes(ToWide(path), bytes)) {
            return json{{"ok", false}, {"reason", "read_failed"}, {"path", path}};
        }
        return json{
            {"ok", true},
            {"path", path},
            {"name", BaseName(path)},
            {"mime", mime},
            {"base64", Base64Encode(bytes)},
            {"size", bytes.size()},
        };
    });

    // ---- 选择本地图片并返回 base64 ----
    bridge.RegisterCommand("pick_image", [&app](const json&) -> json {
        tauricpp::Dialog::OpenOptions opts;
        opts.title = "插入图片";
        opts.filters = {{"图片", "*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.svg;*.ico"},
                        {"所有文件", "*.*"}};
        auto paths = tauricpp::Dialog::OpenFile(app.GetWindow().GetHwnd(), opts);
        if (paths.empty()) return json{{"ok", false}, {"reason", "cancel"}};

        const std::string& path = paths[0];
        const std::string mime = ImageMime(path);
        if (mime.empty()) return json{{"ok", false}, {"reason", "unsupported"}, {"path", path}};

        std::string bytes;
        if (!ReadAllBytes(ToWide(path), bytes)) {
            return json{{"ok", false}, {"reason", "read_failed"}, {"path", path}};
        }
        if (bytes.size() > 24ULL * 1024 * 1024) return json{{"ok", false}, {"reason", "too_large"}};

        return json{
            {"ok", true},
            {"path", path},
            {"name", BaseName(path)},
            {"mime", mime},
            {"base64", Base64Encode(bytes)},
            {"size", bytes.size()},
        };
    });

    // ---- 导出任意文本文件（HTML / SVG 等，由前端生成内容） ----
    bridge.RegisterCommand("save_export", [&app](const json& args) -> json {
        tauricpp::Dialog::SaveOptions opts;
        opts.title = args.value("title", std::string("导出文件"));
        opts.default_filename = args.value("default_name", std::string("导出.html"));
        opts.default_path = args.value("default_dir", std::string(""));
        opts.filters = ParseFilters(args, false);

        auto path = tauricpp::Dialog::SaveFile(app.GetWindow().GetHwnd(), opts);
        if (!path) return json{{"ok", false}, {"reason", "cancel"}};

        std::string data = args.value("content", "");
        if (!WriteAllBytesAtomic(ToWide(*path), data)) {
            return json{{"ok", false}, {"reason", "write_failed"}, {"path", *path}};
        }
        return json{{"ok", true}, {"path", *path}, {"name", BaseName(*path)}, {"size", data.size()}};
    });

    // ---- 窗口控制（无边框自绘标题栏） ----
    bridge.RegisterCommand("window_start_drag", [&app](const json&) -> json {
        app.GetWindow().StartDrag();
        return json{{"success", true}};
    });

    bridge.RegisterCommand("window_minimize", [&app](const json&) -> json {
        app.GetWindow().Minimize();
        return json{{"success", true}};
    });

    bridge.RegisterCommand("window_toggle_maximize", [&app](const json&) -> json {
        // 以窗口真实状态为准，避免与前端状态缓存不一致
        const bool maximized = app.GetWindow().IsMaximized();
        WindowState::Toggle(app.GetWindow());
        return json{{"maximized", !maximized},
                    {"zoomed", app.GetWindow().IsMaximized()}};
    });

    bridge.RegisterCommand("window_is_maximized", [&app](const json&) -> json {
        return json{{"maximized", app.GetWindow().IsMaximized()}};
    });

    bridge.RegisterCommand("window_close", [&app](const json&) -> json {
        app.GetWindow().Close();
        return json{{"success", true}};
    });

    // ---- 标题与未保存标记 ----
    bridge.RegisterCommand("set_title", [&app](const json& args) -> json {
        app.GetWindow().SetTitle(args.value("title", std::string("Jmark")));
        return json{{"success", true}};
    });

    bridge.RegisterCommand("set_dirty", [](const json& args) -> json {
        g_dirty = args.value("dirty", false);
        return json{{"success", true}};
    });

    // ---- 系统能力 ----
    bridge.RegisterCommand("open_url", [](const json& args) -> json {
        const std::string url = args.value("url", "");
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0 &&
            url.rfind("mailto:", 0) != 0) {
            return json{{"ok", false}, {"reason", "bad_url"}};
        }
        const INT_PTR rc = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        return json{{"ok", rc > 32}};
    });

    bridge.RegisterCommand("reveal_in_explorer", [](const json& args) -> json {
        const std::string path = args.value("path", "");
        if (path.empty()) return json{{"ok", false}, {"reason", "empty_path"}};
        std::wstring params = L"/select,\"" + ToWide(path) + L"\"";
        const INT_PTR rc = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL));
        return json{{"ok", rc > 32}};
    });

    bridge.RegisterCommand("clipboard_write", [](const json& args) -> json {
        const std::string text = args.value("text", "");
        const std::wstring wtext = ToWide(text);
        if (!OpenClipboard(nullptr)) return json{{"ok", false}};
        EmptyClipboard();
        const size_t bytes = (wtext.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        bool ok = false;
        if (mem) {
            void* dst = GlobalLock(mem);
            if (dst) {
                memcpy(dst, wtext.c_str(), bytes);
                GlobalUnlock(mem);
                ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
                if (!ok) GlobalFree(mem);
            } else {
                GlobalFree(mem);
            }
        }
        CloseClipboard();
        return json{{"ok", ok}};
    });

    // ---- 前端错误日志（便于排障） ----
    bridge.RegisterCommand("log_error", [](const json& args) -> json {
        wchar_t temp[MAX_PATH];
        GetTempPathW(MAX_PATH, temp);
        const std::wstring file = std::wstring(temp) + L"jmark_error.log";
        HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            const std::string line = args.value("message", std::string()) + "\r\n";
            DWORD written = 0;
            WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
            CloseHandle(h);
        }
        return json{{"success", true}};
    });

    // 原生关闭：有未保存修改时确认（Alt+F4 / 任务栏关闭走这里；自绘标题栏的
    // 关闭按钮由前端先确认、再把 dirty 置回 false 后关闭）
    app.OnSetup([](tauricpp::App& a) {
        tauricpp::Window& win = a.GetWindow();
        ApplyWindowIcon(win.GetHwnd());

        // 原生关闭确认（Alt+F4 / 任务栏关闭）。用 [&win] 捕获窗口引用即可，
        // 不需要 App 指针，避免嵌套 lambda 里再引用外层形参带来的解析问题。
        win.OnClose([&win]() -> bool {
            if (!g_dirty.load()) return true;
            const bool leave = tauricpp::Dialog::AskConfirm(
                win.GetHwnd(), "退出 Jmark",
                "当前文档有未保存的修改。\n\n确定要退出并丢弃这些修改吗？");
            if (leave) g_dirty.store(false);
            return leave;
        });

        // 用户拖拽缩放窗口后，把新尺寸记成“还原基准”，
        // 这样之后再双击标题栏最大化/还原，回到的是用户刚调整过的尺寸。
        win.OnResize([&win](int, int) {
            if (!win.IsMaximized() && !win.IsMinimized()) {
                WindowState::Capture(win);
            }
        });
    });

    return app.Run();
}
