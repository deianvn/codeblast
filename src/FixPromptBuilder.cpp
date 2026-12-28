#include "FixPromptBuilder.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace codeblast {

FixTarget FixPromptBuilder::fromPluginDiagnostic(const PluginDiagnostic& diag) {
    FixTarget t;
    t.filePath = diag.filePath;
    t.oneBasedLine = diag.oneBasedLine;
    t.oneBasedCol = diag.oneBasedCol;
    t.ruleId = diag.ruleId;
    t.severityLabel = (diag.severity == kitui::DiagnosticSeverity::Error) ? "ERROR" : "WARNING";
    t.symbolName = diag.symbolName;
    t.problemSummary = diag.message;
    t.fixHint = diag.fixHint;
    return t;
}

FixTarget FixPromptBuilder::fromArchComponent(const ArchComponent& comp) {
    FixTarget t;
    t.filePath = comp.primaryFile;
    t.oneBasedLine = 1;
    t.oneBasedCol = 1;
    t.symbolName = comp.name;

    if (comp.inCycle) {
        t.ruleId = "ARCH-CYCLE";
        t.severityLabel = "ERROR";
        t.problemSummary = "Component `" + comp.name + "` is part of a circular dependency cycle.";
        t.fixHint = "Break the circular dependency by introducing an interface/abstraction or extracting shared types into a lower-level module.";
    } else if (comp.splitCandidateCount > 0) {
        t.ruleId = "ARCH-SPLIT";
        t.severityLabel = "WARNING";
        t.problemSummary = "Component `" + comp.name + "` has " + std::to_string(comp.splitCandidateCount) +
                           " oversized/complex split-candidate function(s) (" + std::to_string(comp.totalLines) + " lines total).";
        t.fixHint = "Refactor oversized functions into smaller, cohesive helpers or separate responsibilities into focused classes.";
    } else {
        t.ruleId = "ARCH-REVIEW";
        t.severityLabel = "INFO";
        t.problemSummary = "Review and improve component `" + comp.name + "` (" +
                           std::to_string(comp.functions.size()) + " functions, " +
                           std::to_string(comp.totalLines) + " lines).";
        t.fixHint = "Check cohesion, naming, edge cases, and coupling with neighboring modules.";
    }
    return t;
}

FixTarget FixPromptBuilder::fromArchFunction(const ArchComponent& comp, const ArchFunction& fn) {
    FixTarget t;
    t.filePath = fn.filePath.empty() ? comp.primaryFile : fn.filePath;
    t.oneBasedLine = std::max<std::size_t>(1, fn.startLine);
    t.oneBasedCol = 1;
    t.symbolName = comp.name + "::" + fn.name;

    if (fn.health == HealthLevel::SplitCandidate) {
        t.ruleId = "CB-LONG-FN";
        t.severityLabel = "ERROR";
        t.problemSummary = "Function `" + t.symbolName + "` is a split candidate (" +
                           std::to_string(fn.lineCount) + " lines, nesting depth " +
                           std::to_string(fn.maxNesting) + ", " +
                           std::to_string(fn.branchCount) + " branches).";
        t.fixHint = "Split `" + fn.name + "` into smaller, well-named helper functions and flatten nested branches using early returns.";
    } else if (fn.health == HealthLevel::Warning) {
        t.ruleId = "CB-COMPLEX-FN";
        t.severityLabel = "WARNING";
        t.problemSummary = "Function `" + t.symbolName + "` is growing complex (" +
                           std::to_string(fn.lineCount) + " lines, nesting depth " +
                           std::to_string(fn.maxNesting) + ").";
        t.fixHint = "Simplify control flow and extract reusable logic before it becomes a split candidate.";
    } else {
        t.ruleId = "CB-REVIEW-FN";
        t.severityLabel = "INFO";
        t.problemSummary = "Review function `" + t.symbolName + "` (" + std::to_string(fn.lineCount) + " lines).";
        t.fixHint = "Verify edge cases, readability, and error handling.";
    }
    return t;
}

std::string FixPromptBuilder::buildCodeFixPrompt(
    const std::string& promptPrefix,
    const FixTarget& target,
    const std::vector<std::string>& fileLines,
    std::size_t contextRadius
) {
    std::ostringstream out;
    const std::string prefix = promptPrefix.empty() ? std::string(kDefaultPrefix) : promptPrefix;
    out << prefix << "\n\n";

    out << "Problem: [" << (target.ruleId.empty() ? "ISSUE" : target.ruleId) << "] "
        << "(" << (target.severityLabel.empty() ? "WARNING" : target.severityLabel) << ") "
        << target.problemSummary << "\n";

    out << "Location: " << (target.filePath.empty() ? "<unsaved buffer>" : target.filePath.string())
        << ":" << target.oneBasedLine;
    if (target.oneBasedCol > 1) out << ":" << target.oneBasedCol;
    if (!target.symbolName.empty()) out << "  (in `" << target.symbolName << "`)";
    out << "\n";

    if (!target.fixHint.empty()) {
        out << "Suggested Fix Direction: " << target.fixHint << "\n";
    }

    if (!fileLines.empty()) {
        const std::size_t idx = (target.oneBasedLine > 0)
            ? std::min(target.oneBasedLine - 1, fileLines.size() - 1)
            : 0;
        const std::size_t start = (idx > contextRadius) ? (idx - contextRadius) : 0;
        const std::size_t end = std::min(fileLines.size() - 1, idx + contextRadius);

        out << "\nRelevant Code Context:\n```cpp\n";
        for (std::size_t i = start; i <= end; ++i) {
            const char* marker = (i == idx) ? ">>>" : "   ";
            out << marker << " " << std::setw(4) << (i + 1) << " | " << fileLines[i] << "\n";
        }
        out << "```\n";
    }

    return out.str();
}

} // namespace codeblast
