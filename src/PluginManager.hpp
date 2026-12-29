#pragma once

#include "codeblast/PluginApi.h"
#include "ArchitectureModel.hpp"
#include "kitui/CodeEditor.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace codeblast {

struct PluginDiagnostic {
    std::string filePath;
    std::size_t oneBasedLine { 1 };
    std::size_t oneBasedCol { 1 };
    kitui::DiagnosticSeverity severity { kitui::DiagnosticSeverity::Warning };
    std::string ruleId;
    std::string symbolName;
    std::string message;
    std::string fixHint;
    std::string pluginName;
};

struct PluginFileTemplate {
    std::string languageId;
    std::string id;
    std::string label;
    std::string defaultExt;
};

struct LoadedPlugin {
    std::filesystem::path libraryPath;
    void* nativeHandle { nullptr };
    const CodeBlastPluginDescriptor* descriptor { nullptr };
    std::vector<std::string> extensions;
};

// Dynamically loads `.dylib` / `.so` / `.dll` plugins implementing `PluginApi.h`
// and bridges them into `kitui::CodeEditor` (styling, double-click selection, completions)
// and `ArchitectureModel` (external/infra architecture discovery like Kubernetes).
class PluginManager {
public:
    PluginManager() = default;
    ~PluginManager();

    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;

    // Loads all shared-library plugins found inside `pluginsDir`. Returns count loaded.
    std::size_t loadFromDirectory(const std::filesystem::path& pluginsDir);
    bool loadPluginFile(const std::filesystem::path& libraryPath);
    void unloadAll();

    const std::vector<LoadedPlugin>& plugins() const noexcept { return plugins_; }

    // Finds a loaded Language Plugin matching `languageId` or `filePath`.
    const CodeBlastLanguagePlugin* findLanguagePluginById(std::string_view languageId) const noexcept;
    const CodeBlastLanguagePlugin* findLanguagePluginForFile(const std::filesystem::path& path) const noexcept;

    // Invokes a language plugin's highlighter, mapping semantic token roles to the active theme palette.
    std::vector<kitui::TextStyleSpan> highlightLine(
        const CodeBlastLanguagePlugin& plugin,
        std::string_view line,
        const kitui::SyntaxPalette& palette = {}
    ) const;

    // Buffer-aware semantic highlighter: gives the plugin full file context to recognize declared types & block comments.
    std::vector<kitui::TextStyleSpan> highlightLineInContext(
        const CodeBlastLanguagePlugin& plugin,
        const std::vector<std::string>& lines,
        std::size_t lineIndex,
        const kitui::SyntaxPalette& palette = {}
    ) const;

    // Invokes a language plugin's smart double-click selector.
    std::optional<std::pair<kitui::TextPos, kitui::TextPos>> selectOnDoubleClick(
        const CodeBlastLanguagePlugin& plugin,
        const std::vector<std::string>& lines,
        kitui::TextPos clickedPos
    ) const;

    // Invokes a language plugin's completion provider (context-aware when supported).
    std::vector<kitui::CompletionItem> completionsFor(
        const CodeBlastLanguagePlugin& plugin,
        std::string_view prefix
    ) const;

    std::vector<kitui::CompletionItem> completionsForContext(
        const CodeBlastLanguagePlugin& plugin,
        const std::vector<std::string>& lines,
        kitui::TextPos cursor,
        std::string_view prefix
    ) const;

    // Runs all loaded Architecture Discovery plugins (e.g. Kubernetes) on `workspaceRoot`
    // and merges discovered nodes & edges into `graph`.
    void runArchitecturePlugins(
        const std::filesystem::path& workspaceRoot,
        ArchitectureGraph& graph
    ) const;

    // Runs all loaded Diagnostics / Fix Analyzer plugins on a source file.
    std::vector<PluginDiagnostic> runDiagnosticsPlugins(
        const std::filesystem::path& filePath,
        const std::vector<std::string>& lines
    ) const;

    // Returns all dynamically loaded AI Agent integration plugins (e.g. Antigravity, Codex).
    std::vector<const CodeBlastAiAgentPlugin*> aiAgentPlugins() const;
    const CodeBlastAiAgentPlugin* findAiAgentPluginById(std::string_view agentId) const noexcept;

    // Returns plugin-provided file creation templates prioritized for languages detected in `dir`.
    std::vector<PluginFileTemplate> fileTemplatesForDirectory(const std::filesystem::path& dir) const;
    std::optional<std::filesystem::path> generateFileFromTemplate(
        std::string_view templateId,
        std::string_view symbolName,
        const std::filesystem::path& targetDir
    ) const;

private:
    std::vector<LoadedPlugin> plugins_;
};

} // namespace codeblast
