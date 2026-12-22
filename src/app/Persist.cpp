// SPDX-License-Identifier: MIT
#include "Persist.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cwctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <shlobj.h>

namespace jrim {
namespace {

std::wstring ProfileDir() {
    wchar_t* path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &path)) && path) {
        const std::wstring result(path);
        CoTaskMemFree(path);
        return result;
    }
    wchar_t env[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"USERPROFILE", env, MAX_PATH) > 0) return env;
    return L"C:\\Users\\Mason";
}

bool ReadFile(const std::wstring& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

void WriteFileAtomic(const std::wstring& path, const std::string& data) {
    std::error_code ec;
    const std::filesystem::path file(path);
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::wstring tmp = path + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(file, ec);
        std::filesystem::rename(tmp, file, ec);
    }
}

void AppendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

struct JsonParser {
    const std::string& s;
    size_t i = 0;

    void Space() {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    }
    bool Eat(char c) {
        Space();
        if (i < s.size() && s[i] == c) { ++i; return true; }
        return false;
    }
    unsigned Hex4() {
        unsigned v = 0;
        for (int k = 0; k < 4 && i < s.size(); ++k) {
            const char c = s[i++];
            v <<= 4;
            v += static_cast<unsigned>(std::isdigit(static_cast<unsigned char>(c))
                ? c - '0' : (std::tolower(static_cast<unsigned char>(c)) - 'a' + 10));
        }
        return v;
    }
    std::string String() {
        std::string out;
        if (!Eat('"')) return out;
        while (i < s.size()) {
            const char c = s[i++];
            if (c == '"') break;
            if (c != '\\') { out += c; continue; }
            if (i >= s.size()) break;
            const char e = s[i++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    const unsigned cp = Hex4();
                    if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() &&
                        s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        const unsigned low = Hex4();
                        if (low >= 0xDC00 && low < 0xE000)
                            AppendUtf8(out, 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00));
                    } else {
                        AppendUtf8(out, cp);
                    }
                    break;
                }
                default: out += e; break;
            }
        }
        return out;
    }
    JsonValue Value() {
        Space();
        JsonValue v;
        if (i >= s.size()) return v;
        if (s[i] == '"') {
            v.kind = JsonValue::Kind::String;
            v.text = String();
        } else if (Eat('{')) {
            v.kind = JsonValue::Kind::Object;
            Space();
            if (Eat('}')) return v;
            while (i < s.size()) {
                const std::string key = String();
                Eat(':');
                v.object.emplace_back(key, Value());
                if (Eat('}')) break;
                if (!Eat(',')) break;
            }
        } else if (Eat('[')) {
            v.kind = JsonValue::Kind::Array;
            Space();
            if (Eat(']')) return v;
            while (i < s.size()) {
                v.array.push_back(Value());
                if (Eat(']')) break;
                if (!Eat(',')) break;
            }
        } else if (s.compare(i, 4, "true") == 0) {
            i += 4; v.kind = JsonValue::Kind::Bool; v.boolean = true;
        } else if (s.compare(i, 5, "false") == 0) {
            i += 5; v.kind = JsonValue::Kind::Bool; v.boolean = false;
        } else if (s.compare(i, 4, "null") == 0) {
            i += 4;
        } else {
            const size_t start = i;
            while (i < s.size() &&
                   (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '-' ||
                    s[i] == '+' || s[i] == '.' || s[i] == 'e' || s[i] == 'E')) ++i;
            if (i > start) {
                v.kind = JsonValue::Kind::Number;
                v.number = std::strtod(s.substr(start, i - start).c_str(), nullptr);
            }
        }
        return v;
    }
};

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string WideUtf8(const std::wstring& text) { return wui::WideToUtf8(text); }
std::wstring Utf8Wide(const std::string& text) { return wui::Utf8ToWide(text); }

} // namespace

std::wstring JmarkDir() {
    static const std::wstring dir = ProfileDir() + L"\\.jmark";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

const JsonValue* JsonValue::Find(const std::string& key) const {
    if (kind != Kind::Object) return nullptr;
    for (const auto& pair : object) if (pair.first == key) return &pair.second;
    return nullptr;
}

std::string JsonValue::StringOr(const std::string& key, const std::string& fallback) const {
    const JsonValue* value = Find(key);
    return value && value->kind == Kind::String ? value->text : fallback;
}

double JsonValue::NumberOr(const std::string& key, double fallback) const {
    const JsonValue* value = Find(key);
    return value && value->kind == Kind::Number ? value->number : fallback;
}

bool JsonValue::BoolOr(const std::string& key, bool fallback) const {
    const JsonValue* value = Find(key);
    return value && value->kind == Kind::Bool ? value->boolean : fallback;
}

std::string QuoteJson(const std::string& value) {
    std::string out = "\"";
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0xF];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

JsonValue ParseJson(const std::string& text) {
    JsonParser parser{text};
    return parser.Value();
}

PersistSettings DeserializeSettings(const std::string& text) {
    PersistSettings result;
    const JsonValue root = ParseJson(text);
    const int mode = static_cast<int>(root.NumberOr("mode", 1));
    if (mode >= 0 && mode <= 2) result.mode = static_cast<Mode>(mode);
    const int theme = static_cast<int>(root.NumberOr("theme", static_cast<int>(kDefaultTheme)));
    if (theme >= 0 && theme <= 6) result.theme = static_cast<Theme>(theme);
    const double ratio = root.NumberOr("splitRatio", 0.52);
    if (ratio >= 0.15 && ratio <= 0.85) result.splitRatio = static_cast<float>(ratio);
    const double zoom = root.NumberOr("fontScale", 1.0);
    result.fontScale = static_cast<float>(std::clamp(zoom,
        static_cast<double>(AppState::kMinFontScale),
        static_cast<double>(AppState::kMaxFontScale)));
    result.activeTab = static_cast<size_t>(std::max(0.0, root.NumberOr("activeTab", 0)));
    result.sidebarOpen = root.BoolOr("sidebarOpen", false);
    result.sidebarPage = static_cast<int>(std::clamp(root.NumberOr("sidebarPage", 0),
                                                     0.0, 1.0));
    if (const JsonValue* dir = root.Find("sidebarRoot")) {
        if (dir->kind == JsonValue::Kind::String) result.sidebarRoot = Utf8Wide(dir->text);
    }
    result.menuExpanded = root.BoolOr("menuExpanded", true);
    result.statusMetricsVisible = root.BoolOr("statusMetricsVisible", true);
    result.winX = static_cast<int>(root.NumberOr("winX", 0));
    result.winY = static_cast<int>(root.NumberOr("winY", 0));
    result.winW = static_cast<int>(root.NumberOr("winW", 0));
    result.winH = static_cast<int>(root.NumberOr("winH", 0));
    result.maximized = root.BoolOr("maximized", false);
    if (const JsonValue* paths = root.Find("tabPaths")) {
        for (const auto& item : paths->array) {
            if (item.kind == JsonValue::Kind::String) {
                result.tabPaths.push_back(Utf8Wide(item.text));
            }
        }
    }
    if (const JsonValue* modes = root.Find("tabModes")) {
        for (const auto& item : modes->array) {
            if (item.kind != JsonValue::Kind::Number) continue;
            const int value = static_cast<int>(item.number);
            result.tabModes.push_back(value >= 0 && value <= 2
                                          ? static_cast<Mode>(value) : Mode::Split);
        }
    }
    return result;
}

PersistSettings LoadSettings() {
    PersistSettings result;
    std::string text;
    if (!ReadFile(JmarkDir() + L"\\settings.json", text)) return result;
    return DeserializeSettings(text);
}

std::string SerializeSettings(const PersistSettings& settings) {
    std::string json = "{\n  \"theme\": " + std::to_string(static_cast<int>(settings.theme)) +
        ",\n  \"mode\": " + std::to_string(static_cast<int>(settings.mode)) +
        ",\n  \"splitRatio\": " + std::to_string(settings.splitRatio) +
        ",\n  \"fontScale\": " + std::to_string(settings.fontScale) +
        ",\n  \"activeTab\": " + std::to_string(settings.activeTab) +
        ",\n  \"sidebarOpen\": " + (settings.sidebarOpen ? "true" : "false") +
        ",\n  \"sidebarPage\": " + std::to_string(settings.sidebarPage) +
        ",\n  \"sidebarRoot\": " + QuoteJson(WideUtf8(settings.sidebarRoot)) +
        ",\n  \"menuExpanded\": " + (settings.menuExpanded ? "true" : "false") +
        ",\n  \"statusMetricsVisible\": " + (settings.statusMetricsVisible ? "true" : "false") +
        ",\n  \"winX\": " + std::to_string(settings.winX) +
        ",\n  \"winY\": " + std::to_string(settings.winY) +
        ",\n  \"winW\": " + std::to_string(settings.winW) +
        ",\n  \"winH\": " + std::to_string(settings.winH) +
        ",\n  \"maximized\": " + (settings.maximized ? "true" : "false") +
        ",\n  \"tabPaths\": [";
    for (size_t i = 0; i < settings.tabPaths.size(); ++i) {
        if (i) json += ", ";
        json += QuoteJson(WideUtf8(settings.tabPaths[i]));
    }
    json += "],\n  \"tabModes\": [";
    for (size_t i = 0; i < settings.tabModes.size(); ++i) {
        if (i) json += ", ";
        json += std::to_string(static_cast<int>(settings.tabModes[i]));
    }
    json += "]\n}\n";
    return json;
}

void SaveSettings(const PersistSettings& settings) {
    WriteFileAtomic(JmarkDir() + L"\\settings.json", SerializeSettings(settings));
}

std::vector<RecentEntry> LoadRecent() {
    std::vector<RecentEntry> result;
    std::string text;
    if (!ReadFile(JmarkDir() + L"\\recent.json", text)) return result;
    const JsonValue root = ParseJson(text);
    const JsonValue* list = root.Find("list");
    if (!list || list->kind != JsonValue::Kind::Array) return result;
    for (const auto& item : list->array) {
        RecentEntry entry;
        entry.path = Utf8Wide(item.StringOr("path"));
        entry.name = Utf8Wide(item.StringOr("name"));
        entry.at = static_cast<long long>(item.NumberOr("at", 0));
        if (!entry.path.empty()) result.push_back(std::move(entry));
    }
    return result;
}

void SaveRecent(const std::vector<RecentEntry>& recent) {
    std::string json = "{\n  \"list\": [\n";
    for (size_t i = 0; i < recent.size(); ++i) {
        json += "    {\"path\": " + QuoteJson(WideUtf8(recent[i].path)) +
            ", \"name\": " + QuoteJson(WideUtf8(recent[i].name)) +
            ", \"at\": " + std::to_string(recent[i].at) + "}";
        json += (i + 1 < recent.size()) ? ",\n" : "\n";
    }
    json += "  ]\n}\n";
    WriteFileAtomic(JmarkDir() + L"\\recent.json", json);
}

void PushRecent(std::vector<RecentEntry>& recent, const std::wstring& path,
                const std::wstring& name, size_t limit) {
    if (path.empty()) return;
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), std::towlower);
    auto it = std::remove_if(recent.begin(), recent.end(), [&](const RecentEntry& entry) {
        std::wstring existing = entry.path;
        std::transform(existing.begin(), existing.end(), existing.begin(), std::towlower);
        return existing == lower;
    });
    recent.erase(it, recent.end());
    recent.insert(recent.begin(), RecentEntry{path, name, NowMs()});
    if (recent.size() > limit) recent.resize(limit);
}

bool LoadDraft(DraftState& draft) {
    std::string text;
    if (!ReadFile(JmarkDir() + L"\\draft.json", text)) return false;
    const JsonValue root = ParseJson(text);
    draft.path = Utf8Wide(root.StringOr("path"));
    draft.name = Utf8Wide(root.StringOr("name"));
    draft.content = root.StringOr("content");
    draft.dirty = root.BoolOr("dirty", true);
    draft.mtime = static_cast<long long>(root.NumberOr("mtime", 0));
    draft.at = static_cast<long long>(root.NumberOr("at", 0));
    return !draft.content.empty();
}

void SaveDraft(const DraftState& draft) {
    DraftState copy = draft;
    copy.at = NowMs();
    const std::string json = "{\n  \"path\": " + QuoteJson(WideUtf8(copy.path)) +
        ",\n  \"name\": " + QuoteJson(WideUtf8(copy.name)) +
        ",\n  \"content\": " + QuoteJson(copy.content) +
        ",\n  \"dirty\": " + (copy.dirty ? "true" : "false") +
        ",\n  \"mtime\": " + std::to_string(copy.mtime) +
        ",\n  \"at\": " + std::to_string(copy.at) + "\n}\n";
    WriteFileAtomic(JmarkDir() + L"\\draft.json", json);
}

void ClearDraft() {
    std::error_code ec;
    std::filesystem::remove(JmarkDir() + L"\\draft.json", ec);
}

} // namespace jrim
