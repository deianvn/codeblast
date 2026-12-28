#pragma once

#include "ArchitectureModel.hpp"
#include "PluginManager.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace codeblast {

struct FixTarget {
    std::filesystem::path filePath;
    std::size_t oneBasedLine { 1 };
    std::size_t oneBasedCol { 1 };
    std::string ruleId;
    std::string severityLabel; // "ERROR" / "WARNING" / "INFO"
    std::string symbolName;
    std::string problemSummary;
    std::string fixHint;
};

class FixPromptBuilder {
public:
    static constexpr const char* kDefaultPrefix =
        "As a senior software developer, fix the following issue cleanly, preserve existing behavior, and make no mistakes.";

    // Builds an AI-ready fix prompt from a code diagnostic + surrounding file lines.
    static std::string buildCodeFixPrompt(
        const std::string& promptPrefix,
        const FixTarget& target,
        const std::vector<std::string>& fileLines,
        std::size_t contextRadius = 6
    );

    // Converts a PluginDiagnostic directly into a FixTarget.
    static FixTarget fromPluginDiagnostic(const PluginDiagnostic& diag);

    // Builds a FixTarget from an Architecture component (e.g. split candidate / cycle).
    static FixTarget fromArchComponent(const ArchComponent& comp);

    // Builds a FixTarget from an Architecture function (e.g. >100 lines / deep nesting).
    static FixTarget fromArchFunction(const ArchComponent& comp, const ArchFunction& fn);
};

} // namespace codeblast
