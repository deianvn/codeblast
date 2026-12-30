#include "ProjectModel.hpp"

#include "kitui/LanguageRegistry.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace codeblast {
namespace {

bool shouldSkipEntry(const std::string& name) noexcept {
    if (name.empty() || name[0] == '.') return true;
    return name == "build" || name == "node_modules" || name == "deps" || name == "_deps" ||
           name.rfind("build-", 0) == 0 || name.rfind("cmake-build-", 0) == 0;
}

std::string runGitCapture(const std::string& cmd) {
    std::string out;
    if (FILE* pipe = ::popen(cmd.c_str(), "r")) {
        char buf[1024];
        while (const std::size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
            out.append(buf, n);
        }
        ::pclose(pipe);
    }
    return out;
}

std::string normalizePathKey(const std::filesystem::path& p) {
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(p, ec);
    return (ec ? p.lexically_normal() : canon).string();
}

} // namespace

void ProjectModel::setRoot(const std::filesystem::path& rootDir, bool refreshGit) {
    std::error_code ec;
    root_ = std::filesystem::weakly_canonical(rootDir, ec);
    if (ec) root_ = rootDir;
    expandedDirs_.clear();
    expandedDirs_.insert(root_.string());
    gitSnapshot_ = {};
    if (refreshGit) {
        refreshGitStatus();
    }
}

void ProjectModel::scanGitRepo(
    const std::filesystem::path& repoRoot,
    const std::filesystem::path& workspaceRoot,
    ProjectGitSnapshot& out
) {
    const std::string repoKey = normalizePathKey(repoRoot);
    const std::string wsKey = normalizePathKey(workspaceRoot);
    const std::string qRepo = "\"" + repoRoot.string() + "\"";

    // 1. Uncommitted changes (staged, unstaged, untracked)
    const std::string statusOut = runGitCapture("git -C " + qRepo + " status --porcelain -uall 2>/dev/null");
    std::size_t start = 0;
    while (start < statusOut.size()) {
        const auto nl = statusOut.find('\n', start);
        const std::size_t end = (nl == std::string::npos) ? statusOut.size() : nl;
        std::string line = statusOut.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (line.size() >= 4) {
            const char x = line[0];
            const char y = line[1];
            std::string rel = line.substr(3);
            if (const auto arrow = rel.find(" -> "); arrow != std::string::npos) {
                rel = rel.substr(arrow + 4);
            }
            if (rel.size() >= 2 && rel.front() == '"' && rel.back() == '"') {
                rel = rel.substr(1, rel.size() - 2);
            }

            char code = 'M';
            if (x == '?' && y == '?') code = '?';
            else if (x == 'A' || y == 'A') code = 'A';
            else if (x == 'D' || y == 'D') code = 'D';
            else code = 'M';

            const std::filesystem::path fullPath = repoRoot / rel;
            const std::string fullKey = normalizePathKey(fullPath);
            out.fileStatus[fullKey] = code;

            // Mark ancestor folders up to repoRoot (and workspaceRoot) as containing uncommitted changes
            std::filesystem::path cur = fullPath.parent_path();
            int guard = 0;
            while (!cur.empty() && guard++ < 64) {
                const std::string dirKey = normalizePathKey(cur);
                out.dirtyDirs.insert(dirKey);
                if (dirKey == repoKey || dirKey == wsKey) break;
                const auto parent = cur.parent_path();
                if (parent == cur) break;
                cur = parent;
            }
        }

        if (nl == std::string::npos) break;
        start = nl + 1;
    }

    // 2. Unpushed commits (ahead of upstream tracking branch, or local commits not on any remote)
    auto parseCount = [](const std::string& s) -> int {
        std::string trimmed;
        for (char c : s) {
            if (c >= '0' && c <= '9') trimmed.push_back(c);
            else if (!trimmed.empty()) break;
        }
        return trimmed.empty() ? -1 : std::atoi(trimmed.c_str());
    };

    int unpushed = parseCount(runGitCapture("git -C " + qRepo + " rev-list --count @{u}..HEAD 2>/dev/null"));
    if (unpushed < 0) {
        unpushed = parseCount(runGitCapture("git -C " + qRepo + " rev-list --count --branches --not --remotes 2>/dev/null"));
    }
    if (unpushed > 0) {
        out.repoUnpushedCounts[repoKey] = unpushed;
    }
}

ProjectGitSnapshot ProjectModel::computeGitSnapshot(const std::filesystem::path& rootDir) {
    ProjectGitSnapshot snap;
    if (rootDir.empty()) return snap;

    std::error_code ec;
    if (!std::filesystem::exists(rootDir, ec)) return snap;

    std::unordered_set<std::string> scannedRepos;
    auto tryScan = [&](const std::filesystem::path& candidate) {
        const std::string key = normalizePathKey(candidate);
        if (scannedRepos.insert(key).second) {
            scanGitRepo(candidate, rootDir, snap);
        }
    };

    if (std::filesystem::exists(rootDir / ".git", ec)) {
        tryScan(rootDir);
    } else {
        std::string top = runGitCapture("git -C \"" + rootDir.string() + "\" rev-parse --show-toplevel 2>/dev/null");
        while (!top.empty() && (top.back() == '\n' || top.back() == '\r')) top.pop_back();
        if (!top.empty()) {
            tryScan(std::filesystem::path(top));
        }
        for (const auto& entry : std::filesystem::directory_iterator(rootDir, ec)) {
            if (ec) break;
            std::error_code dirEc;
            if (!entry.is_directory(dirEc)) continue;
            if (shouldSkipEntry(entry.path().filename().string())) continue;
            if (std::filesystem::exists(entry.path() / ".git", dirEc)) {
                tryScan(entry.path());
            }
        }
    }
    return snap;
}

void ProjectModel::applyGitSnapshot(ProjectGitSnapshot snapshot) {
    gitSnapshot_ = std::move(snapshot);
}

void ProjectModel::refreshGitStatus() {
    gitSnapshot_ = computeGitSnapshot(root_);
}

char ProjectModel::gitFileStatus(const std::filesystem::path& path) const {
    const auto it = gitSnapshot_.fileStatus.find(normalizePathKey(path));
    return (it != gitSnapshot_.fileStatus.end()) ? it->second : '\0';
}

bool ProjectModel::dirHasUncommittedChanges(const std::filesystem::path& dir) const {
    return gitSnapshot_.dirtyDirs.count(normalizePathKey(dir)) > 0;
}

int ProjectModel::repoUnpushedCount(const std::filesystem::path& repoRoot) const {
    const auto it = gitSnapshot_.repoUnpushedCounts.find(normalizePathKey(repoRoot));
    return (it != gitSnapshot_.repoUnpushedCounts.end()) ? it->second : 0;
}

void ProjectModel::applyGitDecoration(kitui::TreeNode& node, const std::filesystem::path& nodePath) const {
    constexpr kit2d::Color kColorModified { 245, 194, 107, 255 }; // warm amber
    constexpr kit2d::Color kColorAdded    { 115, 218, 145, 255 }; // crisp green
    constexpr kit2d::Color kColorDeleted  { 248, 113, 113, 255 }; // soft red
    constexpr kit2d::Color kColorUnpushed { 251, 146, 60,  255 }; // bright orange

    if (node.isFolder) {
        const int unpushed = repoUnpushedCount(nodePath);
        if (unpushed > 0) {
            node.statusTag = "unpushed (" + std::to_string(unpushed) + ")";
            node.statusColor = kColorUnpushed;
            node.tintLabel = false;
        } else if (dirHasUncommittedChanges(nodePath)) {
            node.statusTag = "*";
            node.statusColor = kColorModified;
            node.tintLabel = false;
        }
        return;
    }

    const char st = gitFileStatus(nodePath);
    if (st == '\0') return;
    node.statusTag = std::string(1, st);
    node.tintLabel = true;
    if (st == 'A' || st == '?') {
        node.statusColor = kColorAdded;
    } else if (st == 'D') {
        node.statusColor = kColorDeleted;
    } else {
        node.statusColor = kColorModified;
    }
}

void ProjectModel::toggleExpanded(const std::string& dirPath) {
    if (expandedDirs_.count(dirPath)) {
        expandedDirs_.erase(dirPath);
    } else {
        expandedDirs_.insert(dirPath);
    }
}

bool ProjectModel::isExpanded(const std::string& dirPath) const {
    return expandedDirs_.count(dirPath) > 0;
}

std::string ProjectModel::revealFilePath(const std::filesystem::path& filePath) {
    if (filePath.empty() || root_.empty()) return {};
    std::error_code ec;
    const std::filesystem::path target = std::filesystem::weakly_canonical(filePath, ec);
    const std::filesystem::path resolved = ec ? filePath.lexically_normal() : target;
    const std::string rootStr = root_.string();
    const std::string resolvedStr = resolved.string();
    if (resolvedStr.size() < rootStr.size() || resolvedStr.compare(0, rootStr.size(), rootStr) != 0) {
        return {};
    }
    std::filesystem::path cur = resolved.parent_path();
    int guard = 0;
    while (!cur.empty() && guard++ < 64) {
        const std::string curStr = cur.string();
        expandedDirs_.insert(curStr);
        if (curStr == rootStr) break;
        const auto parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    expandedDirs_.insert(rootStr);
    return resolvedStr;
}

std::vector<kitui::TreeNode> ProjectModel::buildTreeNodes(int maxDepth) const {
    std::vector<kitui::TreeNode> out;
    if (root_.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::exists(root_, ec)) return out;

    // Always display the workspace root folder at depth 0 (auto-expanded by default)
    // as the parent of all project files & subfolders.
    const std::string full = root_.string();
    const bool expanded = isExpanded(full);
    std::string rootLabel = root_.filename().string();
    if (rootLabel.empty()) rootLabel = full;
    kitui::TreeNode rootNode {
        full,
        std::move(rootLabel),
        "DIR",
        0,
        true,
        expanded
    };
    applyGitDecoration(rootNode, root_);
    out.push_back(std::move(rootNode));
    if (expanded) {
        appendDirNodes(root_, 1, maxDepth, out);
    }
    return out;
}

void ProjectModel::appendDirNodes(
    const std::filesystem::path& dir,
    int depth,
    int maxDepth,
    std::vector<kitui::TreeNode>& out
) const {
    if (depth > maxDepth) return;
    std::error_code ec;
    std::vector<std::filesystem::directory_entry> entries;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (ec) break;
        const std::string name = entry.path().filename().string();
        if (shouldSkipEntry(name)) continue;
        entries.push_back(entry);
    }

    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        std::error_code e1, e2;
        const bool da = a.is_directory(e1);
        const bool db = b.is_directory(e2);
        if (da != db) return da > db;
        return a.path().filename().string() < b.path().filename().string();
    });

    for (const auto& entry : entries) {
        std::error_code e;
        const bool isDir = entry.is_directory(e);
        std::filesystem::path nodePath = entry.path();
        std::string label = nodePath.filename().string();

        // Compact single-child middle directories (IntelliJ-style Flatten/Compact Middle Packages)
        if (isDir && flattenPackages_) {
            int chainSteps = 0;
            while (depth + chainSteps < maxDepth) {
                std::error_code childEc;
                std::filesystem::path onlyChild;
                bool onlyChildIsDir = false;
                int visibleCount = 0;
                for (const auto& sub : std::filesystem::directory_iterator(nodePath, childEc)) {
                    if (childEc) { visibleCount = 0; break; }
                    const std::string subName = sub.path().filename().string();
                    if (shouldSkipEntry(subName)) continue;
                    ++visibleCount;
                    if (visibleCount > 1) break;
                    std::error_code subDirEc;
                    onlyChildIsDir = sub.is_directory(subDirEc);
                    if (!onlyChildIsDir) break;
                    onlyChild = sub.path();
                }
                if (visibleCount == 1 && onlyChildIsDir) {
                    nodePath = onlyChild;
                    label += "/" + nodePath.filename().string();
                    ++chainSteps;
                } else {
                    break;
                }
            }
        }

        const std::string full = nodePath.string();
        const bool expanded = isDir && isExpanded(full);

        kitui::TreeNode node {
            full,
            label,
            badgeForPath(nodePath, isDir),
            depth,
            isDir,
            expanded
        };
        applyGitDecoration(node, nodePath);
        out.push_back(std::move(node));

        if (expanded) {
            appendDirNodes(nodePath, depth + 1, maxDepth, out);
        }
    }
}

kitui::CodeLanguage ProjectModel::detectLanguage(const std::filesystem::path& path) noexcept {
    const std::string filename = path.filename().string();
    if (filename == "CMakeLists.txt") return kitui::CodeLanguage::CMake;
    const std::string ext = path.extension().string();
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c" ||
        ext == ".hpp" || ext == ".h" || ext == ".hh" || ext == ".hxx") {
        return kitui::CodeLanguage::Cpp;
    }
    if (ext == ".cmake") return kitui::CodeLanguage::CMake;
    if (ext == ".json") return kitui::CodeLanguage::Json;
    if (ext == ".md" || ext == ".markdown") return kitui::CodeLanguage::Markdown;
    return kitui::CodeLanguage::PlainText;
}

std::string ProjectModel::badgeForPath(const std::filesystem::path& path, bool isDir) {
    if (isDir) return "DIR";
    return kitui::LanguageRegistry::instance().detectForPath(path).fileBadge;
}

std::optional<std::string> ProjectModel::readTextFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return std::nullopt;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

bool ProjectModel::writeTextFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    return ofs.good();
}

} // namespace codeblast
