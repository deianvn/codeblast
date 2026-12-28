#include "CompletionEngine.hpp"

#include "LanguageAnalyzer.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace codeblast {
namespace {

bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

bool isIdentStart(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) != 0 || c == '_';
}

std::string toLowerStr(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Returns match score (higher = better), or 0 if no match.
int matchScore(std::string_view candidate, std::string_view prefix) {
    if (prefix.empty()) return 10;
    const std::string candLow = toLowerStr(candidate);
    const std::string prefLow = toLowerStr(prefix);

    if (candidate == prefix) return 1000;
    if (candidate.rfind(prefix, 0) == 0) return 500 - static_cast<int>(candidate.size());
    if (candLow.rfind(prefLow, 0) == 0) return 400 - static_cast<int>(candidate.size());

    // Substring match
    if (candLow.find(prefLow) != std::string::npos) {
        return 250 - static_cast<int>(candidate.size());
    }

    // Subsequence fuzzy match
    std::size_t pi = 0;
    for (const char c : candLow) {
        if (pi < prefLow.size() && c == prefLow[pi]) ++pi;
    }
    if (pi == prefLow.size()) {
        return 100 - static_cast<int>(candidate.size());
    }
    return 0;
}

std::string trimLeft(std::string_view sv) {
    std::size_t i = 0;
    while (i < sv.size() && (sv[i] == ' ' || sv[i] == '\t')) ++i;
    return std::string(sv.substr(i));
}

} // namespace

std::vector<std::string> CompletionEngine::extractIdentifiers(const std::vector<std::string>& lines) {
    std::unordered_set<std::string> seen;
    std::vector<std::string> out;
    for (const auto& line : lines) {
        std::size_t i = 0;
        const std::size_t n = line.size();
        while (i < n) {
            if (isIdentStart(line[i])) {
                const std::size_t start = i++;
                while (i < n && isIdentChar(line[i])) ++i;
                const std::size_t len = i - start;
                if (len >= 3 && len <= 64) {
                    std::string word = line.substr(start, len);
                    if (seen.insert(word).second) {
                        out.push_back(std::move(word));
                    }
                }
            } else {
                ++i;
            }
        }
    }
    return out;
}

std::vector<kitui::CompletionItem> CompletionEngine::complete(
    kitui::CodeLanguage language,
    const std::vector<std::string>& activeLines,
    kitui::TextPos cursor,
    std::string_view prefix,
    const std::vector<std::string>& workspaceSymbols
) const {
    std::string_view langId = "text";
    if (language == kitui::CodeLanguage::Cpp) langId = "cpp";
    else if (language == kitui::CodeLanguage::CMake) langId = "cmake";
    else if (language == kitui::CodeLanguage::Json) langId = "json";
    else if (language == kitui::CodeLanguage::Markdown) langId = "markdown";
    return completeForLanguageId(langId, activeLines, cursor, prefix, workspaceSymbols);
}

std::vector<kitui::CompletionItem> CompletionEngine::completeForLanguageId(
    std::string_view languageId,
    const std::vector<std::string>& activeLines,
    kitui::TextPos,
    std::string_view prefix,
    const std::vector<std::string>& workspaceSymbols
) const {
    struct Scored {
        int score;
        kitui::CompletionItem item;
    };
    std::vector<Scored> candidates;
    std::unordered_set<std::string> dedup;

    auto consider = [&](kitui::CompletionItem item, int bonus = 0) {
        if (!dedup.insert(item.label).second) return;
        const int s = matchScore(item.label, prefix);
        if (s > 0) {
            candidates.push_back({ s + bonus, std::move(item) });
        }
    };

    if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findByLanguageId(languageId)) {
        for (const auto& item : analyzer->builtinCompletions()) {
            consider(item, 15);
        }
    } else if (languageId == "cmake") {
        static const std::vector<kitui::CompletionItem> kCMakeBuiltins {
            { "cmake_minimum_required", "cmake_minimum_required(VERSION 3.24)", "CMake", "KW" },
            { "project", "project(name LANGUAGES CXX)", "CMake", "KW" },
            { "add_executable", "add_executable(target src/main.cpp)", "CMake", "FN" },
            { "add_library", "add_library(target STATIC )", "CMake", "FN" },
            { "target_link_libraries", "target_link_libraries(target PRIVATE )", "CMake", "FN" },
            { "target_include_directories", "target_include_directories(target PUBLIC )", "CMake", "FN" },
            { "find_package", "find_package(Pkg CONFIG REQUIRED)", "CMake", "FN" },
        };
        for (const auto& item : kCMakeBuiltins) consider(item, 15);
    }

    // Live identifiers from active buffer (high priority)
    for (const auto& id : extractIdentifiers(activeLines)) {
        if (id == prefix) continue;
        consider({ id, id, "buffer", "SYM" }, 25);
    }
    // Cross-file workspace identifiers
    for (const auto& id : workspaceSymbols) {
        if (id == prefix) continue;
        consider({ id, id, "workspace", "SYM" }, 5);
    }

    std::sort(candidates.begin(), candidates.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.item.label < b.item.label;
    });

    std::vector<kitui::CompletionItem> out;
    const std::size_t limit = std::min<std::size_t>(candidates.size(), 14);
    out.reserve(limit);
    for (std::size_t i = 0; i < limit; ++i) {
        out.push_back(std::move(candidates[i].item));
    }
    return out;
}

std::vector<OutlineSymbol> CompletionEngine::extractOutline(
    const std::vector<std::string>& lines,
    kitui::CodeLanguage language
) {
    std::vector<OutlineSymbol> out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trimLeft(lines[i]);
        if (t.empty() || t.rfind("//", 0) == 0) continue;

        if (language == kitui::CodeLanguage::Cpp) {
            if (t.rfind("#include", 0) == 0) {
                out.push_back({ t.substr(8), "INC", i + 1 });
                continue;
            }
            auto extractAfterKeyword = [&](std::string_view kw, std::string badge) -> bool {
                if (t.rfind(kw, 0) != 0) return false;
                std::size_t p = kw.size();
                while (p < t.size() && t[p] == ' ') ++p;
                const std::size_t start = p;
                while (p < t.size() && (isIdentChar(t[p]) || t[p] == ':')) ++p;
                if (p > start) {
                    out.push_back({ t.substr(start, p - start), std::move(badge), i + 1 });
                    return true;
                }
                return false;
            };
            if (extractAfterKeyword("namespace ", "NS")) continue;
            if (extractAfterKeyword("class ", "CLS")) continue;
            if (extractAfterKeyword("struct ", "STR")) continue;
            if (extractAfterKeyword("enum class ", "ENM")) continue;

            // Heuristic function definition: contains '(' and '{' or ends with ')' and not control flow
            const auto lparen = t.find('(');
            if (lparen != std::string::npos && lparen > 1 &&
                t.rfind("if", 0) != 0 && t.rfind("for", 0) != 0 &&
                t.rfind("while", 0) != 0 && t.rfind("switch", 0) != 0 &&
                t.rfind("return", 0) != 0 &&
                (t.find('{') != std::string::npos || t.back() == ')')) {
                std::size_t endName = lparen;
                while (endName > 0 && t[endName - 1] == ' ') --endName;
                std::size_t startName = endName;
                while (startName > 0 && (isIdentChar(t[startName - 1]) || t[startName - 1] == ':' || t[startName - 1] == '~')) {
                    --startName;
                }
                if (endName > startName) {
                    out.push_back({ t.substr(startName, endName - startName) + "()", "FN", i + 1 });
                }
            }
        } else if (language == kitui::CodeLanguage::Markdown) {
            if (t.rfind("#", 0) == 0) {
                out.push_back({ t, "HD", i + 1 });
            }
        }
    }
    return out;
}

std::optional<ParsedDiagnostic> CompletionEngine::parseCompilerDiagnostic(std::string_view line) {
    // Matches: <file>:<line>:<col>: error|warning: <message>
    const auto errPos = line.find(": error:");
    const auto warnPos = line.find(": warning:");
    std::size_t sevPos = std::string_view::npos;
    kitui::DiagnosticSeverity sev = kitui::DiagnosticSeverity::Error;
    std::size_t msgOffset = 0;

    if (errPos != std::string_view::npos) {
        sevPos = errPos;
        sev = kitui::DiagnosticSeverity::Error;
        msgOffset = 8;
    } else if (warnPos != std::string_view::npos) {
        sevPos = warnPos;
        sev = kitui::DiagnosticSeverity::Warning;
        msgOffset = 10;
    } else {
        return std::nullopt;
    }

    const std::string_view loc = line.substr(0, sevPos);
    const auto c2 = loc.rfind(':');
    if (c2 == std::string_view::npos || c2 == 0) return std::nullopt;
    const auto c1 = loc.rfind(':', c2 - 1);
    if (c1 == std::string_view::npos || c1 == 0) return std::nullopt;

    auto parseNum = [](std::string_view sv) -> std::optional<std::size_t> {
        if (sv.empty()) return std::nullopt;
        std::size_t val = 0;
        for (const char c : sv) {
            if (c < '0' || c > '9') return std::nullopt;
            val = val * 10 + static_cast<std::size_t>(c - '0');
        }
        return val;
    };

    const auto ln = parseNum(loc.substr(c1 + 1, c2 - c1 - 1));
    const auto col = parseNum(loc.substr(c2 + 1));
    if (!ln || !col) return std::nullopt;

    ParsedDiagnostic out;
    out.filePath = std::string(loc.substr(0, c1));
    out.oneBasedLine = *ln;
    out.oneBasedCol = *col;
    out.severity = sev;
    out.message = trimLeft(line.substr(sevPos + msgOffset));
    return out;
}

} // namespace codeblast
