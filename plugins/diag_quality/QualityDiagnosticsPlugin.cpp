#include "codeblast/PluginApi.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

bool containsWord(std::string_view line, std::string_view word, std::size_t* colOut = nullptr) noexcept {
    std::size_t pos = 0;
    while ((pos = line.find(word, pos)) != std::string_view::npos) {
        const bool lOk = (pos == 0) || !isIdentChar(line[pos - 1]);
        const bool rOk = (pos + word.size() >= line.size()) || !isIdentChar(line[pos + word.size()]);
        if (lOk && rOk) {
            if (colOut) *colOut = pos + 1;
            return true;
        }
        pos += word.size();
    }
    return false;
}

bool isHeaderFile(std::string_view pathStr) {
    const std::string ext = std::filesystem::path(pathStr).extension().string();
    return ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".hxx";
}

bool isCppFile(std::string_view pathStr) {
    const std::string ext = std::filesystem::path(pathStr).extension().string();
    return ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c" || isHeaderFile(pathStr);
}

// Extracts a likely function name from a brace-opening header line like `void Foo::bar(int x) {`
std::string extractFunctionName(std::string_view trimmed) {
    if (trimmed.empty()) return {};
    if (trimmed.rfind("if", 0) == 0 || trimmed.rfind("for", 0) == 0 ||
        trimmed.rfind("while", 0) == 0 || trimmed.rfind("switch", 0) == 0 ||
        trimmed.rfind("catch", 0) == 0 || trimmed.rfind("else", 0) == 0 ||
        trimmed.rfind("class ", 0) == 0 || trimmed.rfind("struct ", 0) == 0 ||
        trimmed.rfind("namespace ", 0) == 0 || trimmed.rfind("enum ", 0) == 0) {
        return {};
    }
    const auto lp = trimmed.find('(');
    if (lp == std::string_view::npos || lp == 0) return {};
    std::size_t end = lp;
    while (end > 0 && std::isspace(static_cast<unsigned char>(trimmed[end - 1]))) --end;
    std::size_t start = end;
    while (start > 0 && (isIdentChar(trimmed[start - 1]) || trimmed[start - 1] == ':' || trimmed[start - 1] == '~')) {
        --start;
    }
    if (end <= start) return {};
    return std::string(trimmed.substr(start, end - start));
}

void emitDiag(
    CodeBlastEmitDiagnosticFn emit,
    void* userData,
    const char* filePath,
    std::size_t oneBasedLine,
    std::size_t oneBasedCol,
    std::uint8_t severity,
    const char* ruleId,
    const std::string& symbolName,
    const std::string& message,
    const std::string& fixHint
) {
    CodeBlastDiagnostic d {};
    d.filePath = filePath;
    d.oneBasedLine = oneBasedLine;
    d.oneBasedCol = oneBasedCol;
    d.severity = severity;
    d.ruleId = ruleId;
    d.symbolName = symbolName.c_str();
    d.message = message.c_str();
    d.fixHint = fixHint.c_str();
    emit(&d, userData);
}

void diagAnalyzeFile(
    const char* filePath,
    const char* const* lines,
    size_t lineCount,
    CodeBlastEmitDiagnosticFn emit,
    void* userData
) {
    if (!emit || !lines || lineCount == 0) return;
    const std::string_view pathSv = filePath ? std::string_view(filePath) : std::string_view {};
    const bool header = isHeaderFile(pathSv);
    const bool cpp = isCppFile(pathSv);

    // Track brace-delimited functions for length and nesting checks
    bool inFunc = false;
    std::string funcName;
    std::size_t funcStartLine = 0;
    int funcBraceDepth = 0;
    int maxNestingInFunc = 0;
    std::size_t deepestLineInFunc = 0;

    for (std::size_t i = 0; i < lineCount; ++i) {
        const std::string_view raw = lines[i] ? std::string_view(lines[i]) : std::string_view {};
        const std::string t = trim(raw);
        const std::size_t ln = i + 1;

        // 1. Long line (> 140 chars)
        if (raw.size() > 140) {
            emitDiag(
                emit, userData, filePath, ln, 141, 1, "CB-LONG-LINE", funcName,
                "Line exceeds 140 characters (" + std::to_string(raw.size()) + " chars).",
                "Wrap or break this line into smaller expressions or helper variables for readability."
            );
        }

        // 2. TODO / FIXME / HACK markers
        for (const char* marker : { "FIXME", "TODO", "HACK" }) {
            const auto pos = raw.find(marker);
            if (pos != std::string_view::npos) {
                const bool isFixme = (std::string_view(marker) == "FIXME" || std::string_view(marker) == "HACK");
                emitDiag(
                    emit, userData, filePath, ln, pos + 1, isFixme ? 1 : 0, "CB-TODO", funcName,
                    std::string("Unresolved ") + marker + " marker: " + t,
                    "Resolve this marker cleanly and remove the temporary comment once fixed."
                );
                break;
            }
        }

        // Skip comment-only lines for code checks
        const bool isCommentOnly = (t.rfind("//", 0) == 0 || t.rfind("/*", 0) == 0 || t.rfind('*', 0) == 0 || t.rfind('#', 0) == 0);
        if (!isCommentOnly) {
            // 3. `using namespace` in header files
            if (header && t.rfind("using namespace ", 0) == 0) {
                emitDiag(
                    emit, userData, filePath, ln, 1, 2, "CB-HDR-USING-NS", funcName,
                    "`using namespace` in header file pollutes the global namespace of all includers.",
                    "Remove `using namespace` from the header and qualify symbols explicitly or move it inside a `.cpp` file."
                );
            }

            // 4. Raw owning `new` / `delete` in C++
            std::size_t newCol = 1;
            if (cpp && (containsWord(t, "new", &newCol) || containsWord(t, "delete", &newCol))) {
                if (t.find("placement") == std::string::npos && t.find("operator new") == std::string::npos) {
                    emitDiag(
                        emit, userData, filePath, ln, newCol, 1, "CB-RAW-NEW", funcName,
                        "Raw `new`/`delete` detected — potential memory leak or ownership hazard.",
                        "Replace manual heap allocation with `std::make_unique` / `std::make_shared` or value semantics (RAII)."
                    );
                }
            }

            // 5. Empty catch block
            if (t.find("catch") != std::string::npos && t.find("{}") != std::string::npos) {
                emitDiag(
                    emit, userData, filePath, ln, 1, 1, "CB-EMPTY-CATCH", funcName,
                    "Empty `catch` block silently swallows exceptions.",
                    "Log, handle, or rethrow the exception explicitly rather than ignoring it silently."
                );
            }
        }

        // 6. Function length & deep nesting tracker
        int opens = 0;
        int closes = 0;
        bool inStr = false;
        for (std::size_t k = 0; k < raw.size(); ++k) {
            if (raw[k] == '"' && (k == 0 || raw[k - 1] != '\\')) inStr = !inStr;
            if (inStr) continue;
            if (raw[k] == '/' && k + 1 < raw.size() && raw[k + 1] == '/') break;
            if (raw[k] == '{') ++opens;
            else if (raw[k] == '}') ++closes;
        }

        if (!inFunc && opens > 0 && !isCommentOnly) {
            const std::string candidate = extractFunctionName(t);
            if (!candidate.empty()) {
                inFunc = true;
                funcName = candidate;
                funcStartLine = ln;
                funcBraceDepth = opens - closes;
                maxNestingInFunc = std::max(0, funcBraceDepth - 1);
                deepestLineInFunc = ln;
                if (funcBraceDepth <= 0) {
                    inFunc = false;
                    funcName.clear();
                }
                continue;
            }
        }

        if (inFunc) {
            funcBraceDepth += opens;
            if (funcBraceDepth - 1 > maxNestingInFunc) {
                maxNestingInFunc = funcBraceDepth - 1;
                deepestLineInFunc = ln;
            }
            funcBraceDepth -= closes;

            if (funcBraceDepth <= 0) {
                const std::size_t fnLen = (ln >= funcStartLine) ? (ln - funcStartLine + 1) : 1;
                if (fnLen >= 80) {
                    const std::uint8_t sev = (fnLen >= 120) ? 2 : 1;
                    emitDiag(
                        emit, userData, filePath, funcStartLine, 1, sev, "CB-LONG-FN", funcName,
                        "Function `" + funcName + "` is too long (" + std::to_string(fnLen) + " lines).",
                        "Split `" + funcName + "` into smaller, cohesive helper functions with clear single responsibilities."
                    );
                }
                if (maxNestingInFunc >= 5) {
                    emitDiag(
                        emit, userData, filePath, deepestLineInFunc, 1, 1, "CB-DEEP-NEST", funcName,
                        "Deep control-flow nesting (depth " + std::to_string(maxNestingInFunc) + ") inside `" + funcName + "`.",
                        "Flatten nesting using early returns, guard clauses, or extracted helper functions."
                    );
                }
                inFunc = false;
                funcName.clear();
                funcBraceDepth = 0;
                maxNestingInFunc = 0;
            }
        }
    }
}

const CodeBlastDiagnosticsPlugin kQualityDiagPlugin = {
    "diag_quality",
    "Code Quality & Fix Analyzer",
    diagAnalyzeFile
};

const CodeBlastPluginDescriptor kDescriptor = {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "codeblast_diag_quality",
    "1.0.0",
    nullptr,
    nullptr,
    &kQualityDiagPlugin,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
