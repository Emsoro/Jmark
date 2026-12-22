// SPDX-License-Identifier: MIT
#include "Highlight.h"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <iterator>
#include <wctype.h>

namespace jrim {
namespace {

bool IsWord(wchar_t c) { return ::iswalnum(c) || c == L'_'; }

bool InSet(const std::wstring& word, const wchar_t* const* set, size_t count) {
    for (size_t i = 0; i < count; ++i) if (word == set[i]) return true;
    return false;
}

const wchar_t* kCppKeywords[] = {
    L"auto", L"break", L"case", L"class", L"const", L"constexpr", L"continue", L"default",
    L"delete", L"do", L"else", L"enum", L"explicit", L"export", L"extern", L"false", L"for",
    L"friend", L"goto", L"if", L"inline", L"mutable", L"namespace", L"new", L"noexcept",
    L"nullptr", L"operator", L"private", L"protected", L"public", L"return", L"sizeof",
    L"static", L"struct", L"switch", L"template", L"this", L"throw", L"true", L"try",
    L"typedef", L"typename", L"union", L"using", L"virtual", L"void", L"volatile", L"while",
};
const wchar_t* kCppTypes[] = {
    L"bool", L"char", L"double", L"float", L"int", L"long", L"short", L"unsigned", L"signed",
    L"string", L"wstring", L"vector", L"map", L"unique_ptr", L"shared_ptr", L"size_t",
};
const wchar_t* kPyKeywords[] = {
    L"and", L"as", L"assert", L"async", L"await", L"break", L"class", L"continue", L"def",
    L"del", L"elif", L"else", L"except", L"finally", L"for", L"from", L"global", L"if",
    L"import", L"in", L"is", L"lambda", L"nonlocal", L"not", L"or", L"pass", L"raise",
    L"return", L"try", L"while", L"with", L"yield", L"True", L"False", L"None",
};
const wchar_t* kJsKeywords[] = {
    L"async", L"await", L"break", L"case", L"catch", L"class", L"const", L"continue",
    L"default", L"delete", L"do", L"else", L"export", L"extends", L"false", L"finally",
    L"for", L"function", L"if", L"import", L"in", L"instanceof", L"let", L"new", L"null",
    L"return", L"static", L"super", L"switch", L"this", L"throw", L"true", L"try", L"typeof",
    L"undefined", L"var", L"void", L"while", L"yield",
};
const wchar_t* kRustKeywords[] = {
    L"as", L"async", L"await", L"break", L"const", L"continue", L"crate", L"dyn", L"else",
    L"enum", L"extern", L"false", L"fn", L"for", L"if", L"impl", L"in", L"let", L"loop",
    L"match", L"mod", L"move", L"mut", L"pub", L"ref", L"return", L"self", L"Self", L"static",
    L"struct", L"super", L"trait", L"true", L"type", L"unsafe", L"use", L"where", L"while",
};
const wchar_t* kSqlKeywords[] = {
    L"SELECT", L"FROM", L"WHERE", L"INSERT", L"INTO", L"VALUES", L"UPDATE", L"SET", L"DELETE",
    L"CREATE", L"TABLE", L"DROP", L"ALTER", L"JOIN", L"ON", L"GROUP", L"BY", L"ORDER",
    L"LIMIT", L"AS", L"AND", L"OR", L"NOT", L"NULL", L"TRUE", L"FALSE", L"PRIMARY", L"KEY",
};

} // namespace

Lang LangFromString(const std::string& info) {
    std::string s = info;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    if (s == "cpp" || s == "c++" || s == "c" || s == "h" || s == "hpp") return Lang::Cpp;
    if (s == "rust" || s == "rs") return Lang::Rust;
    if (s == "python" || s == "py") return Lang::Python;
    if (s == "js" || s == "javascript" || s == "ts" || s == "typescript") return Lang::JavaScript;
    if (s == "json" || s == "echarts") return Lang::Json;
    if (s == "sql") return Lang::Sql;
    if (s == "go") return Lang::Go;
    if (s == "java") return Lang::Java;
    return Lang::None;
}

std::vector<Tok> HighlightLine(const std::wstring& line, Lang lang, bool& inBlockComment) {
    std::vector<Tok> out;
    const size_t n = line.size();
    size_t i = 0;
    auto push = [&](size_t a, size_t b, TokKind k) {
        if (b > a) out.push_back({a, b - a, k});
    };

    while (i < n) {
        if (inBlockComment) {
            const size_t end = line.find(L"*/", i);
            if (end == std::wstring::npos) { push(i, n, TokKind::Comment); break; }
            push(i, end + 2, TokKind::Comment);
            i = end + 2;
            inBlockComment = false;
            continue;
        }
        const wchar_t c = line[i];
        if (c == L'/' && i + 1 < n && line[i + 1] == L'/') { push(i, n, TokKind::Comment); break; }
        if (c == L'#' && (lang == Lang::Python || lang == Lang::Rust)) { push(i, n, TokKind::Preproc); break; }
        if (c == L'/' && i + 1 < n && line[i + 1] == L'*') {
            const size_t end = line.find(L"*/", i + 2);
            if (end == std::wstring::npos) { push(i, n, TokKind::Comment); inBlockComment = true; break; }
            push(i, end + 2, TokKind::Comment);
            i = end + 2;
            continue;
        }
        if (c == L'"' || c == L'\'' || c == L'`') {
            const wchar_t quote = c;
            size_t j = i + 1;
            while (j < n) {
                if (line[j] == L'\\') { j += 2; continue; }
                if (line[j] == quote) { ++j; break; }
                ++j;
            }
            push(i, std::min(j, n), TokKind::String);
            i = std::min(j, n);
            continue;
        }
        if (::iswdigit(c) || (c == L'.' && i + 1 < n && ::iswdigit(line[i + 1]))) {
            size_t j = i;
            while (j < n && (::iswalnum(line[j]) || line[j] == L'.' ||
                             ((line[j] == L'+' || line[j] == L'-') &&
                              (line[j - 1] == L'e' || line[j - 1] == L'E')))) ++j;
            push(i, j, TokKind::Number);
            i = j;
            continue;
        }
        if (IsWord(c)) {
            size_t j = i;
            while (j < n && IsWord(line[j])) ++j;
            const std::wstring word = line.substr(i, j - i);
            TokKind kind = TokKind::Plain;
            if (lang == Lang::Cpp || lang == Lang::Java || lang == Lang::Go) {
                if (InSet(word, kCppKeywords, std::size(kCppKeywords))) kind = TokKind::Keyword;
                else if (InSet(word, kCppTypes, std::size(kCppTypes))) kind = TokKind::Type;
            } else if (lang == Lang::Python) {
                if (InSet(word, kPyKeywords, std::size(kPyKeywords))) kind = TokKind::Keyword;
            } else if (lang == Lang::JavaScript) {
                if (InSet(word, kJsKeywords, std::size(kJsKeywords))) kind = TokKind::Keyword;
            } else if (lang == Lang::Rust) {
                if (InSet(word, kRustKeywords, std::size(kRustKeywords))) kind = TokKind::Keyword;
            } else if (lang == Lang::Sql) {
                if (InSet(word, kSqlKeywords, std::size(kSqlKeywords))) kind = TokKind::Keyword;
            } else if (lang == Lang::Json) {
                if (word == L"true" || word == L"false" || word == L"null") kind = TokKind::Keyword;
            }
            if (kind == TokKind::Plain && j < n && line[j] == L'(') kind = TokKind::Function;
            push(i, j, kind);
            i = j;
            continue;
        }
        ++i;
    }
    return out;
}

} // namespace jrim

