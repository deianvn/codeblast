#pragma once

#include "kitui/TreeView.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace codeblast {

struct CMakeTask {
    std::string id;
    std::string label;
    std::string command;
    bool runInTerminal { false }; // true for interactive executables
};

struct CMakeTargetInfo {
    std::string name;
    bool isExecutable { false };
};

// Parses workspace CMakeLists.txt files and builds a Gradle-style hierarchical task/target tree
// (Lifecycle, Executables, Libraries, Tests) with runnable CMake/CTest commands.
class CMakeModel {
public:
    CMakeModel() = default;

    void reload(const std::filesystem::path& workspaceRoot);
    bool hasCMakeProject() const noexcept { return hasCMake_; }
    const std::string& projectName() const noexcept { return projectName_; }

    const std::vector<CMakeTargetInfo>& executables() const noexcept { return executables_; }
    const std::vector<CMakeTargetInfo>& libraries() const noexcept { return libraries_; }
    const std::vector<std::string>& tests() const noexcept { return tests_; }

    void toggleGroup(const std::string& groupId);
    std::vector<kitui::TreeNode> buildTreeNodes() const;
    std::optional<CMakeTask> findTask(const std::string& taskId) const;

    // Pure text parser (exposed for unit tests).
    void parseCMakeText(std::string_view content);

private:
    void rebuildTasks();

    std::filesystem::path root_;
    bool hasCMake_ { false };
    std::string projectName_ { "CMake Project" };

    std::vector<CMakeTargetInfo> executables_;
    std::vector<CMakeTargetInfo> libraries_;
    std::vector<std::string> tests_;

    std::unordered_set<std::string> expandedGroups_ {
        "cmake/group/lifecycle",
        "cmake/group/executables",
        "cmake/group/libraries",
        "cmake/group/tests",
    };
    std::unordered_map<std::string, CMakeTask> tasks_;
};

} // namespace codeblast
