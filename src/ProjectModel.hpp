#pragma once

#include "kitui/CodeEditor.hpp"
#include "kitui/TreeView.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace codeblast {

class ProjectModel {
public:
    ProjectModel() = default;

    void setRoot(const std::filesystem::path& rootDir);
    const std::filesystem::path& root() const noexcept { return root_; }

    void toggleExpanded(const std::string& dirPath);
    bool isExpanded(const std::string& dirPath) const;

    void setFlattenPackages(bool enabled) noexcept { flattenPackages_ = enabled; }
    bool flattenPackages() const noexcept { return flattenPackages_; }

    // Builds the flattened visible TreeView nodes for the project directory.
    std::vector<kitui::TreeNode> buildTreeNodes(int maxDepth = 64) const;

    static kitui::CodeLanguage detectLanguage(const std::filesystem::path& path) noexcept;
    static std::string badgeForPath(const std::filesystem::path& path, bool isDir);

    static std::optional<std::string> readTextFile(const std::filesystem::path& path);
    static bool writeTextFile(const std::filesystem::path& path, const std::string& content);

private:
    void appendDirNodes(
        const std::filesystem::path& dir,
        int depth,
        int maxDepth,
        std::vector<kitui::TreeNode>& out
    ) const;

    std::filesystem::path root_;
    std::unordered_set<std::string> expandedDirs_;
    bool flattenPackages_ { true };
};

} // namespace codeblast
