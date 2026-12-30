#pragma once

#include "kitui/CodeEditor.hpp"
#include "kitui/TreeView.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace codeblast {

struct ProjectGitSnapshot {
    std::unordered_map<std::string, char> fileStatus;
    std::unordered_set<std::string> dirtyDirs;
    std::unordered_map<std::string, int> repoUnpushedCounts;
};

class ProjectModel {
public:
    ProjectModel() = default;

    void setRoot(const std::filesystem::path& rootDir, bool refreshGit = true);
    const std::filesystem::path& root() const noexcept { return root_; }

    void toggleExpanded(const std::string& dirPath);
    bool isExpanded(const std::string& dirPath) const;
    std::string revealFilePath(const std::filesystem::path& filePath);

    void setFlattenPackages(bool enabled) noexcept { flattenPackages_ = enabled; }
    bool flattenPackages() const noexcept { return flattenPackages_; }

    // Computes uncommitted file status and unpushed commit counts for git repos in `rootDir`.
    // Thread-safe static helper suitable for background threads.
    static ProjectGitSnapshot computeGitSnapshot(const std::filesystem::path& rootDir);
    void applyGitSnapshot(ProjectGitSnapshot snapshot);
    void refreshGitStatus();
    char gitFileStatus(const std::filesystem::path& path) const;
    bool dirHasUncommittedChanges(const std::filesystem::path& dir) const;
    int repoUnpushedCount(const std::filesystem::path& repoRoot) const;

    // Builds the flattened visible TreeView nodes for the project directory.
    std::vector<kitui::TreeNode> buildTreeNodes(int maxDepth = 64) const;

    static kitui::CodeLanguage detectLanguage(const std::filesystem::path& path) noexcept;
    static std::string badgeForPath(const std::filesystem::path& path, bool isDir);

    static std::optional<std::string> readTextFile(const std::filesystem::path& path);
    static bool writeTextFile(const std::filesystem::path& path, const std::string& content);

private:
    static void scanGitRepo(
        const std::filesystem::path& repoRoot,
        const std::filesystem::path& workspaceRoot,
        ProjectGitSnapshot& out
    );
    void applyGitDecoration(kitui::TreeNode& node, const std::filesystem::path& nodePath) const;
    void appendDirNodes(
        const std::filesystem::path& dir,
        int depth,
        int maxDepth,
        std::vector<kitui::TreeNode>& out
    ) const;

    std::filesystem::path root_;
    std::unordered_set<std::string> expandedDirs_;
    bool flattenPackages_ { true };
    ProjectGitSnapshot gitSnapshot_;
};

} // namespace codeblast
