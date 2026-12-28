#pragma once

#include "kitui/CodeEditor.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codeblast {

struct OutlineSymbol {
    std::string name;
    std::string kindBadge; // "CLS", "STR", "FN", "NS", "INC"
    std::size_t oneBasedLine { 1 };
};

struct ParsedDiagnostic {
    std::string filePath;
    std::size_t oneBasedLine { 1 };
    std::size_t oneBasedCol { 1 };
    kitui::DiagnosticSeverity severity { kitui::DiagnosticSeverity::Error };
    std::string message;
};

// Provides ranked autocomplete suggestions combining language keywords, STL snippets,
// and live symbols scanned from the active buffer and open workspace buffers.
class CompletionEngine {
public:
    std::vector<kitui::CompletionItem> complete(
        kitui::CodeLanguage language,
        const std::vector<std::string>& activeLines,
        kitui::TextPos cursor,
        std::string_view prefix,
        const std::vector<std::string>& workspaceSymbols = {}
    ) const;

    std::vector<kitui::CompletionItem> completeForLanguageId(
        std::string_view languageId,
        const std::vector<std::string>& activeLines,
        kitui::TextPos cursor,
        std::string_view prefix,
        const std::vector<std::string>& workspaceSymbols = {}
    ) const;

    // Extracts identifiers/types/functions from buffer lines for cross-file completion.
    static std::vector<std::string> extractIdentifiers(const std::vector<std::string>& lines);

    // Extracts structured outline symbols (classes, structs, functions, namespaces, includes).
    static std::vector<OutlineSymbol> extractOutline(
        const std::vector<std::string>& lines,
        kitui::CodeLanguage language
    );

    // Parses Clang/GCC compiler diagnostic lines ("path:line:col: error: message").
    static std::optional<ParsedDiagnostic> parseCompilerDiagnostic(std::string_view line);
};

} // namespace codeblast
