#pragma once

#include "codeblast/PluginApi.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>

namespace codeblast::plugin_util {

inline bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

inline bool isIdentStart(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) != 0 || c == '_';
}

// Standard CodeBlast syntax palette
struct Palette {
    static constexpr CodeBlastStyleSpan make(size_t start, size_t len, uint8_t r, uint8_t g, uint8_t b, uint8_t ul = 0) {
        return { start, len, r, g, b, 255, ul };
    }
    static constexpr CodeBlastStyleSpan keyword(size_t s, size_t l)      { return make(s, l, 192, 132, 252); }
    static constexpr CodeBlastStyleSpan type(size_t s, size_t l)         { return make(s, l, 56, 189, 248); }
    static constexpr CodeBlastStyleSpan stringLit(size_t s, size_t l)    { return make(s, l, 134, 239, 172); }
    static constexpr CodeBlastStyleSpan comment(size_t s, size_t l)      { return make(s, l, 100, 116, 139); }
    static constexpr CodeBlastStyleSpan number(size_t s, size_t l)       { return make(s, l, 251, 191, 36); }
    static constexpr CodeBlastStyleSpan preprocessor(size_t s, size_t l) { return make(s, l, 244, 114, 182); }
    static constexpr CodeBlastStyleSpan function(size_t s, size_t l)     { return make(s, l, 96, 165, 250); }
    static constexpr CodeBlastStyleSpan plain(size_t s, size_t l)        { return make(s, l, 241, 245, 249); }
};

inline void highlightRuleDriven(
    std::string_view line,
    std::string_view commentPrefix,
    char preprocPrefix,
    const std::unordered_set<std::string_view>& keywords,
    const std::unordered_set<std::string_view>& types,
    CodeBlastEmitStyleFn emit,
    void* userData
) {
    if (line.empty() || !emit) return;
    const size_t n = line.size();
    size_t first = 0;
    while (first < n && (line[first] == ' ' || line[first] == '\t')) ++first;
    if (preprocPrefix != 0 && first < n && line[first] == preprocPrefix) {
        const auto sp = Palette::preprocessor(0, n);
        emit(&sp, userData);
        return;
    }

    size_t i = 0;
    while (i < n) {
        if (!commentPrefix.empty() && i + commentPrefix.size() <= n &&
            line.substr(i, commentPrefix.size()) == commentPrefix) {
            const auto sp = Palette::comment(i, n - i);
            emit(&sp, userData);
            break;
        }
        if (line[i] == '"' || line[i] == '\'') {
            const char q = line[i];
            const size_t start = i++;
            while (i < n) {
                if (line[i] == '\\' && i + 1 < n) { i += 2; continue; }
                if (line[i++] == q) break;
            }
            const auto sp = Palette::stringLit(start, i - start);
            emit(&sp, userData);
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(line[i]))) {
            const size_t start = i++;
            while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '.' || line[i] == '_')) ++i;
            const auto sp = Palette::number(start, i - start);
            emit(&sp, userData);
            continue;
        }
        if (isIdentStart(line[i])) {
            const size_t start = i++;
            while (i < n && isIdentChar(line[i])) ++i;
            const std::string_view word = line.substr(start, i - start);
            CodeBlastStyleSpan sp = Palette::plain(start, i - start);
            if (keywords.count(word)) sp = Palette::keyword(start, i - start);
            else if (types.count(word)) sp = Palette::type(start, i - start);
            else if (i < n && line[i] == '(') sp = Palette::function(start, i - start);
            emit(&sp, userData);
            continue;
        }
        const size_t start = i++;
        while (i < n && !isIdentStart(line[i]) && !std::isdigit(static_cast<unsigned char>(line[i])) &&
               line[i] != '"' && line[i] != '\'' && line[i] != '/' && line[i] != '#') {
            ++i;
        }
        const auto sp = Palette::plain(start, i - start);
        emit(&sp, userData);
    }
}

// Smart double-click selection shared by brace-based language plugins:
// 1) String literal (double-click right after opening quote or right before closing quote)
// 2) Balanced bracket/brace block ({}, (), [])
// 3) Full identifier / function name
inline int smartDoubleClickBraceLanguage(
    const char* const* lines,
    size_t lineCount,
    size_t clickLine,
    size_t clickCol,
    CodeBlastRange* outRange
) {
    if (!lines || !outRange || clickLine >= lineCount) return 0;
    const std::string_view line(lines[clickLine]);
    if (line.empty()) return 0;

    // 1. String literal check
    {
        bool inStr = false;
        char q = 0;
        size_t openCol = 0;
        for (size_t c = 0; c < line.size(); ++c) {
            const char cur = line[c];
            if ((cur == '"' || cur == '\'') && (c == 0 || line[c - 1] != '\\')) {
                if (!inStr) { inStr = true; q = cur; openCol = c; }
                else if (cur == q) {
                    inStr = false;
                    if (clickCol == openCol || clickCol == openCol + 1 || clickCol == c || clickCol == c + 1) {
                        *outRange = (openCol + 1 < c)
                            ? CodeBlastRange { clickLine, openCol + 1, clickLine, c }
                            : CodeBlastRange { clickLine, openCol, clickLine, c + 1 };
                        return 1;
                    }
                }
            }
        }
    }

    // 2. Opening bracket block check ('{', '(', '[')
    auto closeFor = [](char c) -> char {
        if (c == '{') return '}';
        if (c == '(') return ')';
        if (c == '[') return ']';
        return 0;
    };
    size_t openCol = std::string_view::npos;
    if (clickCol > 0 && closeFor(line[clickCol - 1]) != 0) openCol = clickCol - 1;
    else if (clickCol < line.size() && closeFor(line[clickCol]) != 0) openCol = clickCol;

    if (openCol != std::string_view::npos) {
        const char openCh = line[openCol];
        const char closeCh = closeFor(openCh);
        int depth = 0;
        for (size_t ln = clickLine; ln < lineCount; ++ln) {
            const std::string_view curLine(lines[ln]);
            for (size_t c = (ln == clickLine ? openCol : 0); c < curLine.size(); ++c) {
                if (curLine[c] == openCh) ++depth;
                else if (curLine[c] == closeCh && --depth == 0) {
                    *outRange = { clickLine, openCol + 1, ln, c };
                    return 1;
                }
            }
        }
    }

    // 3. Identifier / function name
    size_t idx = std::min(clickCol, line.size() - 1);
    if (!isIdentChar(line[idx]) && clickCol > 0 && isIdentChar(line[clickCol - 1])) idx = clickCol - 1;
    if (!isIdentChar(line[idx])) return 0;
    size_t s = idx;
    while (s > 0 && isIdentChar(line[s - 1])) --s;
    size_t e = idx + 1;
    while (e < line.size() && isIdentChar(line[e])) ++e;
    *outRange = { clickLine, s, clickLine, e };
    return 1;
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline bool completionMatchesPrefix(std::string_view candidate, std::string_view prefix) {
    if (prefix.empty()) return true;
    const std::string candLow = toLowerAscii(candidate);
    const std::string prefLow = toLowerAscii(prefix);
    if (candLow.find(prefLow) != std::string::npos) return true;
    std::size_t pi = 0;
    for (const char c : candLow) {
        if (pi < prefLow.size() && c == prefLow[pi]) ++pi;
    }
    return pi == prefLow.size();
}

enum class LocalSyntaxStyle {
    CppLike,
    Kotlin,
    Python,
};

// Extracts local functions (highest priority), local types, and local variables from the
// active buffer, then emits language built-ins at lower priority.
inline void completeWithLocalPriority(
    const char* const* lines,
    size_t lineCount,
    size_t /*cursorLine*/,
    size_t /*cursorCol*/,
    const char* prefix,
    LocalSyntaxStyle style,
    const std::unordered_set<std::string_view>& keywords,
    const CodeBlastCompletion* builtins,
    size_t builtinCount,
    CodeBlastEmitCompletionFn emit,
    void* userData
) {
    if (!emit) return;
    const std::string_view pref(prefix ? prefix : "");
    std::unordered_set<std::string> emitted;

    auto emitOwned = [&](const std::string& label, const std::string& insertText,
                         const char* detail, const char* badge, int32_t priority) {
        if (label.empty() || label == pref) return;
        if (!completionMatchesPrefix(label, pref)) return;
        if (!emitted.insert(label).second) return;
        const CodeBlastCompletion item {
            label.c_str(),
            insertText.c_str(),
            detail,
            badge,
            priority
        };
        emit(&item, userData);
    };

    static const std::unordered_set<std::string_view> kControlKeywords {
        "if", "else", "for", "while", "switch", "catch", "return", "sizeof", "alignof",
        "decltype", "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast",
        "when", "def", "fun", "class", "struct", "enum", "interface", "object", "async",
        "await", "import", "from", "lambda", "assert", "print"
    };

    // Pass 1: Local functions (ALWAYS highest priority = CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION)
    if (lines) {
        for (size_t li = 0; li < lineCount; ++li) {
            if (!lines[li]) continue;
            const std::string_view line(lines[li]);
            size_t first = 0;
            while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
            const std::string_view trimmed = line.substr(first);
            if (trimmed.empty() || trimmed.rfind("//", 0) == 0 || trimmed[0] == '#') continue;

            if (style == LocalSyntaxStyle::Python) {
                size_t pos = std::string_view::npos;
                if (trimmed.rfind("def ", 0) == 0) pos = 4;
                else if (trimmed.rfind("async def ", 0) == 0) pos = 10;
                if (pos != std::string_view::npos) {
                    while (pos < trimmed.size() && trimmed[pos] == ' ') ++pos;
                    const size_t start = pos;
                    while (pos < trimmed.size() && isIdentChar(trimmed[pos])) ++pos;
                    if (pos > start) {
                        const std::string name(trimmed.substr(start, pos - start));
                        emitOwned(name, name + "()", "local def", "FN", CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION);
                    }
                }
            } else if (style == LocalSyntaxStyle::Kotlin) {
                const size_t funPos = trimmed.find("fun ");
                if (funPos != std::string_view::npos &&
                    (funPos == 0 || trimmed[funPos - 1] == ' ' || trimmed[funPos - 1] == '\t')) {
                    size_t pos = funPos + 4;
                    while (pos < trimmed.size() && trimmed[pos] == ' ') ++pos;
                    if (pos < trimmed.size() && trimmed[pos] == '<') {
                        const size_t closeGt = trimmed.find('>', pos);
                        if (closeGt != std::string_view::npos) pos = closeGt + 1;
                        while (pos < trimmed.size() && trimmed[pos] == ' ') ++pos;
                    }
                    const size_t start = pos;
                    while (pos < trimmed.size() && (isIdentChar(trimmed[pos]) || trimmed[pos] == '.')) ++pos;
                    if (pos > start) {
                        std::string_view full = trimmed.substr(start, pos - start);
                        const size_t dot = full.rfind('.');
                        if (dot != std::string_view::npos) full = full.substr(dot + 1);
                        if (!full.empty()) {
                            const std::string name(full);
                            emitOwned(name, name + "()", "local fun", "FN", CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION);
                        }
                    }
                }
            } else {
                // C/C++: look for function declarations/definitions: `[ret] [Class::]name(...)`
                const size_t paren = trimmed.find('(');
                if (paren != std::string_view::npos && paren > 0 && trimmed.find('=') > paren) {
                    // Reject call statements ending with `;` unless it looks like a prototype (has a return type before name)
                    size_t end = paren;
                    while (end > 0 && (trimmed[end - 1] == ' ' || trimmed[end - 1] == '\t')) --end;
                    size_t start = end;
                    while (start > 0 && isIdentChar(trimmed[start - 1])) --start;
                    if (end > start) {
                        const std::string_view fnName = trimmed.substr(start, end - start);
                        // Ensure there's a return type or `Class::` before the function name, and not a control keyword
                        bool hasPrefixToken = false;
                        if (start >= 2 && trimmed[start - 1] == ':' && trimmed[start - 2] == ':') {
                            hasPrefixToken = true;
                        } else {
                            size_t prev = start;
                            while (prev > 0 && (trimmed[prev - 1] == ' ' || trimmed[prev - 1] == '\t' ||
                                                trimmed[prev - 1] == '*' || trimmed[prev - 1] == '&')) {
                                --prev;
                            }
                            if (prev > 0 && (isIdentChar(trimmed[prev - 1]) || trimmed[prev - 1] == '>')) {
                                hasPrefixToken = true;
                            }
                        }
                        if (hasPrefixToken && !kControlKeywords.count(fnName) && !keywords.count(fnName)) {
                            // Also require `{` or `)` followed by const/noexcept/override/; to filter out expressions
                            const size_t closeParen = trimmed.find(')', paren);
                            if (closeParen != std::string_view::npos) {
                                const std::string name(fnName);
                                emitOwned(name, name + "()", "local fn", "FN", CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION);
                            }
                        }
                    }
                }
            }
        }
    }

    // Pass 2: Local classes / structs / interfaces / enums
    if (lines) {
        static constexpr std::string_view kTypeDecls[] = {
            "class ", "struct ", "enum class ", "enum ", "interface ", "object ", "data class ", "sealed interface "
        };
        for (size_t li = 0; li < lineCount; ++li) {
            if (!lines[li]) continue;
            const std::string_view line(lines[li]);
            size_t first = 0;
            while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
            const std::string_view trimmed = line.substr(first);
            for (const auto kw : kTypeDecls) {
                if (trimmed.rfind(kw, 0) == 0) {
                    size_t pos = kw.size();
                    while (pos < trimmed.size() && trimmed[pos] == ' ') ++pos;
                    const size_t start = pos;
                    while (pos < trimmed.size() && isIdentChar(trimmed[pos])) ++pos;
                    if (pos > start) {
                        const std::string name(trimmed.substr(start, pos - start));
                        emitOwned(name, name, "local type", "CLS", CODEBLAST_COMPLETION_PRIORITY_LOCAL_SYMBOL);
                    }
                    break;
                }
            }
        }
    }

    // Pass 3: Local identifiers / variables in the active buffer
    if (lines) {
        for (size_t li = 0; li < lineCount; ++li) {
            if (!lines[li]) continue;
            const std::string_view line(lines[li]);
            size_t i = 0;
            while (i < line.size()) {
                if (isIdentStart(line[i])) {
                    const size_t start = i++;
                    while (i < line.size() && isIdentChar(line[i])) ++i;
                    const size_t len = i - start;
                    if (len >= 3 && len <= 64) {
                        const std::string_view word = line.substr(start, len);
                        if (!keywords.count(word)) {
                            const std::string name(word);
                            emitOwned(name, name, "local", "VAR", CODEBLAST_COMPLETION_PRIORITY_LOCAL_SYMBOL - 100);
                        }
                    }
                } else {
                    ++i;
                }
            }
        }
    }

    // Pass 4: Language built-ins / stdlib / keywords (lower priority than local symbols)
    if (builtins) {
        for (size_t i = 0; i < builtinCount; ++i) {
            const auto& b = builtins[i];
            if (!b.label) continue;
            if (!completionMatchesPrefix(b.label, pref)) continue;
            if (!emitted.insert(b.label).second) continue;
            emit(&b, userData);
        }
    }
}

} // namespace codeblast::plugin_util
