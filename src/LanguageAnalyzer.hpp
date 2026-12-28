#pragma once

#include "ArchitectureModel.hpp"
#include "CompletionEngine.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codeblast {

// Pluggable language backend for architecture analysis, outline extraction,
// language-specific completions, and git-diff import/dependency detection.
// Adding a new language (e.g., Rust, Go, Swift, TypeScript) only requires implementing
// this interface and registering it with `LanguageAnalyzerRegistry::instance()`.
class LanguageAnalyzer {
public:
    virtual ~LanguageAnalyzer() = default;

    // Matches `kitui::LanguageSpec::id` (e.g. "cpp", "kotlin", "java", "python").
    virtual std::string languageId() const = 0;

    // Returns true if this analyzer handles `filePath` (by extension or filename).
    virtual bool supportsFile(const std::filesystem::path& filePath) const = 0;

    // Extracts components, functions (with LOC/branches/nesting/health), and imports from source text.
    virtual void analyzeFile(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchComponent>& componentsOut
    ) const = 0;

    // Extracts structured outline symbols for the right-side Outline panel.
    virtual std::vector<OutlineSymbol> extractOutline(const std::vector<std::string>& lines) const = 0;

    // Returns language built-in keyword/type/snippet completions.
    virtual std::vector<kitui::CompletionItem> builtinCompletions() const = 0;

    // Extracts a dependency target name from an added git diff line (e.g. "+#include ..." or "+import ...").
    virtual std::optional<std::string> parseAddedImport(std::string_view diffPlusLine) const = 0;
};

// Central registry of pluggable LanguageAnalyzers.
class LanguageAnalyzerRegistry {
public:
    static LanguageAnalyzerRegistry& instance();

    void registerAnalyzer(std::shared_ptr<LanguageAnalyzer> analyzer);

    const LanguageAnalyzer* findForFile(const std::filesystem::path& filePath) const noexcept;
    const LanguageAnalyzer* findByLanguageId(std::string_view langId) const noexcept;
    bool supportsAnyFile(const std::filesystem::path& filePath) const noexcept;

private:
    LanguageAnalyzerRegistry();
    void registerBuiltins();

    std::vector<std::shared_ptr<LanguageAnalyzer>> analyzers_;
};

} // namespace codeblast
