// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace jrim {

enum class TokKind : unsigned char { Plain, Keyword, Type, Number, String, Comment, Function, Preproc };

struct Tok {
    size_t start = 0;
    size_t len = 0;
    TokKind kind = TokKind::Plain;
};

enum class Lang : unsigned char { None, Cpp, Rust, Python, JavaScript, Json, Sql, Go, Java };

Lang LangFromString(const std::string& info);

// Lexes one line. `inBlockComment` carries /* ... */ state between lines.
std::vector<Tok> HighlightLine(const std::wstring& line, Lang lang, bool& inBlockComment);

} // namespace jrim
