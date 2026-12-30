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

// Semantic CodeBlast syntax span builders (tokenKind maps to active Theme::syntax;
// RGBA values provide sensible dark-theme defaults for backwards compatibility).
struct Palette {
    static constexpr CodeBlastStyleSpan make(
        size_t start, size_t len, uint8_t r, uint8_t g, uint8_t b,
        CodeBlastTokenKind kind, uint8_t ul = 0
    ) {
        return { start, len, r, g, b, 255, ul, static_cast<uint8_t>(kind) };
    }
    static constexpr CodeBlastStyleSpan keyword(size_t s, size_t l)      { return make(s, l, 198, 120, 221, CODEBLAST_TOKEN_KEYWORD); }
    static constexpr CodeBlastStyleSpan type(size_t s, size_t l)         { return make(s, l, 78,  201, 176, CODEBLAST_TOKEN_TYPE); }
    static constexpr CodeBlastStyleSpan stringLit(size_t s, size_t l)    { return make(s, l, 152, 195, 121, CODEBLAST_TOKEN_STRING); }
    static constexpr CodeBlastStyleSpan comment(size_t s, size_t l)      { return make(s, l, 100, 116, 139, CODEBLAST_TOKEN_COMMENT); }
    static constexpr CodeBlastStyleSpan number(size_t s, size_t l)       { return make(s, l, 229, 192, 123, CODEBLAST_TOKEN_NUMBER); }
    static constexpr CodeBlastStyleSpan preprocessor(size_t s, size_t l) { return make(s, l, 244, 114, 182, CODEBLAST_TOKEN_PREPROCESSOR); }
    static constexpr CodeBlastStyleSpan function(size_t s, size_t l)     { return make(s, l, 97,  175, 239, CODEBLAST_TOKEN_FUNCTION); }
    static constexpr CodeBlastStyleSpan namespaceSym(size_t s, size_t l) { return make(s, l, 209, 154, 102, CODEBLAST_TOKEN_NAMESPACE); }
    static constexpr CodeBlastStyleSpan property(size_t s, size_t l)     { return make(s, l, 125, 211, 252, CODEBLAST_TOKEN_PROPERTY); }
    static constexpr CodeBlastStyleSpan constant(size_t s, size_t l)     { return make(s, l, 245, 158, 11,  CODEBLAST_TOKEN_CONSTANT); }
    static constexpr CodeBlastStyleSpan operatorTok(size_t s, size_t l)   { return make(s, l, 148, 163, 184, CODEBLAST_TOKEN_OPERATOR); }
    static constexpr CodeBlastStyleSpan includeHeader(size_t s, size_t l) { return make(s, l, 125, 211, 252, CODEBLAST_TOKEN_INCLUDE_HEADER); }
    static constexpr CodeBlastStyleSpan plain(size_t s, size_t l)         { return make(s, l, 230, 237, 247, CODEBLAST_TOKEN_PLAIN); }
};

enum class SemanticLangFamily : uint8_t {
    Cpp = 0,
    Java,
    Kotlin,
    Python
};

inline bool isAllCapsConstant(std::string_view w) noexcept {
    if (w.size() < 2) return false;
    bool hasAlpha = false;
    for (char c : w) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalpha(u)) {
            if (!std::isupper(u)) return false;
            hasAlpha = true;
        } else if (!std::isdigit(u) && c != '_') {
            return false;
        }
    }
    return hasAlpha;
}

inline bool isKPrefixedConstant(std::string_view w) noexcept {
    return w.size() >= 3 && w[0] == 'k' && std::isupper(static_cast<unsigned char>(w[1])) != 0;
}

inline bool isPascalCaseType(std::string_view w) noexcept {
    if (w.size() < 2) return false;
    if (!std::isupper(static_cast<unsigned char>(w[0]))) return false;
    bool hasLower = false;
    for (size_t i = 1; i < w.size(); ++i) {
        if (std::islower(static_cast<unsigned char>(w[i]))) {
            hasLower = true;
            break;
        }
    }
    return hasLower;
}

// Fast buffer-level pass: extracts declared user types (classes, structs, enums, interfaces,
// records, typedefs, using/typealias aliases, template type params, and imported type names)
// plus computes whether `targetLine` starts inside a multi-line /* ... */ block comment.
inline bool analyzeBufferSemantics(
    const char* const* lines,
    size_t lineCount,
    size_t targetLine,
    SemanticLangFamily family,
    std::unordered_set<std::string>& outDeclaredTypes
) {
    bool inBlockComment = false;
    bool startsInBlockComment = false;
    const bool supportsBlock = (family != SemanticLangFamily::Python);

    auto readIdentAt = [](std::string_view s, size_t pos, size_t& outEnd) -> std::string_view {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
        if (pos >= s.size() || !isIdentStart(s[pos])) { outEnd = pos; return {}; }
        const size_t start = pos++;
        while (pos < s.size() && isIdentChar(s[pos])) ++pos;
        outEnd = pos;
        return s.substr(start, pos - start);
    };

    for (size_t ln = 0; ln < lineCount; ++ln) {
        if (ln == targetLine) startsInBlockComment = inBlockComment;
        if (!lines[ln]) continue;
        const std::string_view s(lines[ln]);
        const size_t n = s.size();

        // Track /* ... */ block comments up to targetLine
        if (supportsBlock && ln < targetLine) {
            for (size_t i = 0; i < n; ++i) {
                if (inBlockComment) {
                    if (i + 1 < n && s[i] == '*' && s[i + 1] == '/') { inBlockComment = false; ++i; }
                } else {
                    if (s[i] == '"' || s[i] == '\'') {
                        const char q = s[i++];
                        while (i < n) {
                            if (s[i] == '\\' && i + 1 < n) { i += 2; continue; }
                            if (s[i] == q) break;
                            ++i;
                        }
                    } else if (i + 1 < n && s[i] == '/' && s[i + 1] == '/') {
                        break;
                    } else if (i + 1 < n && s[i] == '/' && s[i + 1] == '*') {
                        inBlockComment = true;
                        ++i;
                    }
                }
            }
        }

        // Extract declared type identifiers from this line
        size_t i = 0;
        while (i < n) {
            if (family != SemanticLangFamily::Python && i + 1 < n && s[i] == '/' && s[i + 1] == '/') break;
            if (family == SemanticLangFamily::Python && s[i] == '#') break;
            if (s[i] == '"' || s[i] == '\'') {
                const char q = s[i++];
                while (i < n) {
                    if (s[i] == '\\' && i + 1 < n) { i += 2; continue; }
                    if (s[i++] == q) break;
                }
                continue;
            }
            if (!isIdentStart(s[i])) { ++i; continue; }
            const size_t start = i++;
            while (i < n && isIdentChar(s[i])) ++i;
            const std::string_view w = s.substr(start, i - start);

            if (w == "class" || w == "struct" || w == "interface" || w == "union" || w == "record" ||
                (family == SemanticLangFamily::Kotlin && w == "object")) {
                size_t nextEnd = i;
                std::string_view name = readIdentAt(s, i, nextEnd);
                // Handle C++ macro export attributes like `class EXPORT_API MyClass`
                if (name == "final" || name == "class" || name == "struct" || isAllCapsConstant(name)) {
                    const std::string_view second = readIdentAt(s, nextEnd, nextEnd);
                    if (!second.empty() && second != ":" && second != "{") name = second;
                }
                if (!name.empty() && name != "class" && name != "struct" && name != "override") {
                    outDeclaredTypes.emplace(name);
                }
            } else if (w == "enum") {
                size_t nextEnd = i;
                std::string_view name = readIdentAt(s, i, nextEnd);
                if (name == "class" || name == "struct") {
                    name = readIdentAt(s, nextEnd, nextEnd);
                }
                if (!name.empty()) outDeclaredTypes.emplace(name);
            } else if ((family == SemanticLangFamily::Cpp && w == "using") ||
                       (family == SemanticLangFamily::Kotlin && w == "typealias")) {
                size_t nextEnd = i;
                const std::string_view name = readIdentAt(s, i, nextEnd);
                size_t eqPos = nextEnd;
                while (eqPos < n && (s[eqPos] == ' ' || s[eqPos] == '\t')) ++eqPos;
                if (!name.empty() && eqPos < n && s[eqPos] == '=') {
                    outDeclaredTypes.emplace(name);
                }
            } else if (family == SemanticLangFamily::Cpp && w == "typename") {
                size_t nextEnd = i;
                const std::string_view name = readIdentAt(s, i, nextEnd);
                if (!name.empty()) outDeclaredTypes.emplace(name);
            } else if (family == SemanticLangFamily::Cpp && w == "typedef") {
                // Last identifier before ';' is the typedef alias name
                const size_t semi = s.find(';', i);
                if (semi != std::string_view::npos && semi > i) {
                    size_t endPos = semi;
                    while (endPos > i && (s[endPos - 1] == ' ' || s[endPos - 1] == '\t')) --endPos;
                    size_t nameStart = endPos;
                    while (nameStart > i && isIdentChar(s[nameStart - 1])) --nameStart;
                    if (nameStart < endPos && isIdentStart(s[nameStart])) {
                        outDeclaredTypes.emplace(s.substr(nameStart, endPos - nameStart));
                    }
                }
            } else if ((family == SemanticLangFamily::Java || family == SemanticLangFamily::Kotlin) && w == "import") {
                // Extract trailing PascalCase type name from `import a.b.MyType;`
                size_t endPos = n;
                while (endPos > i && (s[endPos - 1] == ' ' || s[endPos - 1] == '\t' || s[endPos - 1] == ';')) --endPos;
                size_t nameStart = endPos;
                while (nameStart > i && isIdentChar(s[nameStart - 1])) --nameStart;
                if (nameStart < endPos) {
                    const std::string_view imp = s.substr(nameStart, endPos - nameStart);
                    if (isPascalCaseType(imp)) outDeclaredTypes.emplace(imp);
                }
            }
        }
    }
    return startsInBlockComment;
}

inline void highlightSemanticLine(
    const char* const* lines,
    size_t lineCount,
    size_t lineIndex,
    SemanticLangFamily family,
    std::string_view commentPrefix,
    char preprocPrefix,
    const std::unordered_set<std::string_view>& keywords,
    const std::unordered_set<std::string_view>& builtinTypes,
    CodeBlastEmitStyleFn emit,
    void* userData
) {
    if (!lines || lineIndex >= lineCount || !lines[lineIndex] || !emit) return;
    const std::string_view line(lines[lineIndex]);
    if (line.empty()) return;

    std::unordered_set<std::string> declaredTypes;
    bool inBlockComment = analyzeBufferSemantics(lines, lineCount, lineIndex, family, declaredTypes);

    const size_t n = line.size();
    const bool supportsBlock = (family != SemanticLangFamily::Python);
    const bool hasScopeOp = (family == SemanticLangFamily::Cpp);

    auto isKnownType = [&](std::string_view w) -> bool {
        if (builtinTypes.count(w)) return true;
        if (declaredTypes.count(std::string(w))) return true;
        if (isPascalCaseType(w)) return true;
        return false;
    };

    // C++ preprocessor lines (#include, #pragma, #define, #ifdef, ...)
    // Separate the directive (#include) from the included header (<...> / "...") and trailing comments.
    if (!inBlockComment && family == SemanticLangFamily::Cpp && preprocPrefix != 0) {
        size_t first = 0;
        while (first < n && (line[first] == ' ' || line[first] == '\t')) ++first;
        if (first < n && line[first] == preprocPrefix) {
            if (first > 0) {
                const auto ws = Palette::plain(0, first);
                emit(&ws, userData);
            }
            size_t dirEnd = first + 1;
            while (dirEnd < n && (line[dirEnd] == ' ' || line[dirEnd] == '\t')) ++dirEnd;
            const size_t nameStart = dirEnd;
            while (dirEnd < n && isIdentChar(line[dirEnd])) ++dirEnd;
            const std::string_view dirName = line.substr(nameStart, dirEnd - nameStart);

            const auto dirSp = Palette::preprocessor(first, dirEnd - first);
            emit(&dirSp, userData);

            size_t p = dirEnd;
            if (dirName == "include" || dirName == "import") {
                while (p < n && (line[p] == ' ' || line[p] == '\t')) ++p;
                if (p > dirEnd) {
                    const auto ws = Palette::plain(dirEnd, p - dirEnd);
                    emit(&ws, userData);
                }
                if (p < n && (line[p] == '<' || line[p] == '"')) {
                    const char closeCh = (line[p] == '<') ? '>' : '"';
                    const size_t hdrStart = p++;
                    while (p < n && line[p] != closeCh) ++p;
                    if (p < n && line[p] == closeCh) ++p;
                    const auto hdrSp = Palette::includeHeader(hdrStart, p - hdrStart);
                    emit(&hdrSp, userData);
                }
                if (p < n) {
                    const size_t cmtPos = line.find("//", p);
                    if (cmtPos != std::string_view::npos) {
                        if (cmtPos > p) {
                            const auto rest = Palette::plain(p, cmtPos - p);
                            emit(&rest, userData);
                        }
                        const auto cmt = Palette::comment(cmtPos, n - cmtPos);
                        emit(&cmt, userData);
                    } else {
                        const auto rest = Palette::plain(p, n - p);
                        emit(&rest, userData);
                    }
                }
                return;
            }

            // Other preprocessor directives (#pragma, #define, #if, etc.): highlight rest cleanly
            if (p < n) {
                const size_t cmtPos = line.find("//", p);
                const size_t codeEnd = (cmtPos != std::string_view::npos) ? cmtPos : n;
                size_t k = p;
                while (k < codeEnd) {
                    if (line[k] == '"' || line[k] == '\'') {
                        const char q = line[k];
                        const size_t s0 = k++;
                        while (k < codeEnd) {
                            if (line[k] == '\\' && k + 1 < codeEnd) { k += 2; continue; }
                            if (line[k++] == q) break;
                        }
                        const auto sp = Palette::stringLit(s0, k - s0);
                        emit(&sp, userData);
                    } else if (std::isdigit(static_cast<unsigned char>(line[k]))) {
                        const size_t s0 = k++;
                        while (k < codeEnd && (std::isalnum(static_cast<unsigned char>(line[k])) || line[k] == '.' || line[k] == '_')) ++k;
                        const auto sp = Palette::number(s0, k - s0);
                        emit(&sp, userData);
                    } else if (isIdentStart(line[k])) {
                        const size_t s0 = k++;
                        while (k < codeEnd && isIdentChar(line[k])) ++k;
                        const std::string_view w = line.substr(s0, k - s0);
                        const auto sp = isAllCapsConstant(w) ? Palette::constant(s0, k - s0) : Palette::plain(s0, k - s0);
                        emit(&sp, userData);
                    } else {
                        const size_t s0 = k++;
                        while (k < codeEnd && !isIdentStart(line[k]) && !std::isdigit(static_cast<unsigned char>(line[k])) &&
                               line[k] != '"' && line[k] != '\'') {
                            ++k;
                        }
                        const auto sp = Palette::operatorTok(s0, k - s0);
                        emit(&sp, userData);
                    }
                }
                if (cmtPos != std::string_view::npos) {
                    const auto cmt = Palette::comment(cmtPos, n - cmtPos);
                    emit(&cmt, userData);
                }
            }
            return;
        }
    }

    size_t i = 0;
    while (i < n) {
        // Multi-line /* ... */ block comment continuation
        if (supportsBlock && inBlockComment) {
            const size_t start = i;
            const size_t closePos = line.find("*/", i);
            if (closePos == std::string_view::npos) {
                const auto sp = Palette::comment(start, n - start);
                emit(&sp, userData);
                break;
            }
            i = closePos + 2;
            inBlockComment = false;
            const auto sp = Palette::comment(start, i - start);
            emit(&sp, userData);
            continue;
        }

        // Start of /* ... */ block comment
        if (supportsBlock && i + 1 < n && line[i] == '/' && line[i + 1] == '*') {
            const size_t start = i;
            const size_t closePos = line.find("*/", i + 2);
            if (closePos == std::string_view::npos) {
                const auto sp = Palette::comment(start, n - start);
                emit(&sp, userData);
                break;
            }
            i = closePos + 2;
            const auto sp = Palette::comment(start, i - start);
            emit(&sp, userData);
            continue;
        }

        // Single-line comment (// or #)
        if (!commentPrefix.empty() && i + commentPrefix.size() <= n &&
            line.substr(i, commentPrefix.size()) == commentPrefix) {
            const auto sp = Palette::comment(i, n - i);
            emit(&sp, userData);
            break;
        }

        // Java / Kotlin / Python annotations & decorators (@Override, @Composable, @dataclass)
        if (family != SemanticLangFamily::Cpp && line[i] == '@' && i + 1 < n && isIdentStart(line[i + 1])) {
            const size_t start = i++;
            while (i < n && (isIdentChar(line[i]) || line[i] == '.')) ++i;
            const auto sp = Palette::preprocessor(start, i - start);
            emit(&sp, userData);
            continue;
        }

        // String / character literals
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

        // Numeric literals
        if (std::isdigit(static_cast<unsigned char>(line[i]))) {
            const size_t start = i++;
            while (i < n && (std::isalnum(static_cast<unsigned char>(line[i])) || line[i] == '.' || line[i] == '_')) ++i;
            const auto sp = Palette::number(start, i - start);
            emit(&sp, userData);
            continue;
        }

        // Identifiers & qualified chains (e.g. std::cout, std::string, demo::Greeter, System.out)
        if (isIdentStart(line[i])) {
            const size_t start = i;
            // Check if preceded by '.' or '->' (member access)
            bool afterMemberOp = false;
            if (start >= 1 && line[start - 1] == '.') {
                afterMemberOp = true;
            } else if (start >= 2 && line[start - 2] == '-' && line[start - 1] == '>') {
                afterMemberOp = true;
            }

            while (i < n && isIdentChar(line[i])) ++i;
            const std::string_view firstWord = line.substr(start, i - start);

            // C++ qualified chain: `ns::sym` or `a::b::c` colored as ONE unified span!
            if (hasScopeOp && !keywords.count(firstWord) && i + 2 < n && line[i] == ':' && line[i + 1] == ':' && isIdentStart(line[i + 2])) {
                size_t chainEnd = i;
                std::string_view leaf = firstWord;
                while (chainEnd + 2 < n && line[chainEnd] == ':' && line[chainEnd + 1] == ':' && isIdentStart(line[chainEnd + 2])) {
                    chainEnd += 2;
                    const size_t segStart = chainEnd;
                    while (chainEnd < n && isIdentChar(line[chainEnd])) ++chainEnd;
                    leaf = line.substr(segStart, chainEnd - segStart);
                }
                i = chainEnd;
                size_t look = i;
                while (look < n && (line[look] == ' ' || line[look] == '\t')) ++look;
                const bool followedByParen = (look < n && line[look] == '(');
                const bool followedByTemplate = (look < n && line[look] == '<' &&
                    !(look + 1 < n && (line[look + 1] == '<' || line[look + 1] == '=')));

                CodeBlastStyleSpan sp = Palette::namespaceSym(start, i - start);
                if (isKnownType(leaf) || (followedByTemplate && !followedByParen)) {
                    sp = Palette::type(start, i - start);
                } else if (followedByParen) {
                    sp = Palette::function(start, i - start);
                } else if (isAllCapsConstant(leaf) || isKPrefixedConstant(leaf)) {
                    sp = Palette::constant(start, i - start);
                }
                emit(&sp, userData);
                continue;
            }

            // Java/Kotlin `System.out` / `System.err` / `System.in` as ONE unified span
            if ((family == SemanticLangFamily::Java || family == SemanticLangFamily::Kotlin) &&
                firstWord == "System" && i + 1 < n && line[i] == '.' && isIdentStart(line[i + 1])) {
                size_t segEnd = i + 1;
                while (segEnd < n && isIdentChar(line[segEnd])) ++segEnd;
                const std::string_view member = line.substr(i + 1, segEnd - (i + 1));
                if (member == "out" || member == "err" || member == "in") {
                    i = segEnd;
                    const auto sp = Palette::namespaceSym(start, i - start);
                    emit(&sp, userData);
                    continue;
                }
            }

            // Standard single-identifier semantic classification
            size_t look = i;
            while (look < n && (line[look] == ' ' || line[look] == '\t')) ++look;
            const bool followedByParen = (look < n && line[look] == '(');

            CodeBlastStyleSpan sp = Palette::plain(start, i - start);
            if (keywords.count(firstWord)) {
                sp = Palette::keyword(start, i - start);
            } else if (builtinTypes.count(firstWord) || declaredTypes.count(std::string(firstWord))) {
                sp = Palette::type(start, i - start);
            } else if (isAllCapsConstant(firstWord) || isKPrefixedConstant(firstWord)) {
                sp = Palette::constant(start, i - start);
            } else if (isPascalCaseType(firstWord)) {
                sp = Palette::type(start, i - start);
            } else if (followedByParen) {
                sp = Palette::function(start, i - start);
            } else if (afterMemberOp) {
                sp = Palette::property(start, i - start);
            } else if (family == SemanticLangFamily::Cpp &&
                       ((firstWord.size() >= 2 && firstWord.back() == '_') ||
                        (firstWord.size() >= 3 && firstWord[0] == 'm' && firstWord[1] == '_'))) {
                sp = Palette::property(start, i - start);
            }
            emit(&sp, userData);
            continue;
        }

        // Whitespace
        if (line[i] == ' ' || line[i] == '\t') {
            const size_t start = i++;
            while (i < n && (line[i] == ' ' || line[i] == '\t')) ++i;
            const auto sp = Palette::plain(start, i - start);
            emit(&sp, userData);
            continue;
        }

        // Operators & punctuation
        const size_t start = i++;
        while (i < n && !isIdentStart(line[i]) && !std::isdigit(static_cast<unsigned char>(line[i])) &&
               line[i] != '"' && line[i] != '\'' && line[i] != '/' && line[i] != '#' &&
               line[i] != '@' && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        const auto sp = Palette::operatorTok(start, i - start);
        emit(&sp, userData);
    }
}

// Single-line wrapper (delegates to semantic highlighter with a 1-line buffer)
inline void highlightRuleDriven(
    std::string_view line,
    std::string_view commentPrefix,
    char preprocPrefix,
    const std::unordered_set<std::string_view>& keywords,
    const std::unordered_set<std::string_view>& types,
    CodeBlastEmitStyleFn emit,
    void* userData,
    SemanticLangFamily family = SemanticLangFamily::Cpp
) {
    if (line.empty() || !emit) return;
    std::string owned(line);
    const char* ptr = owned.c_str();
    highlightSemanticLine(&ptr, 1, 0, family, commentPrefix, preprocPrefix, keywords, types, emit, userData);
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
