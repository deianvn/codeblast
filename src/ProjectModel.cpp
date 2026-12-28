#include "ProjectModel.hpp"

#include "kitui/LanguageRegistry.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace codeblast {
namespace {

bool shouldSkipEntry(const std::string& name) noexcept {
    if (name.empty() || name[0] == '.') return true;
    return name == "build" || name == "node_modules" || name == "deps" || name == "_deps" ||
           name.rfind("build-", 0) == 0 || name.rfind("cmake-build-", 0) == 0;
}

} // namespace

void ProjectModel::setRoot(const std::filesystem::path& rootDir) {
    std::error_code ec;
    root_ = std::filesystem::weakly_canonical(rootDir, ec);
    if (ec) root_ = rootDir;
    expandedDirs_.clear();
    expandedDirs_.insert(root_.string());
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

std::vector<kitui::TreeNode> ProjectModel::buildTreeNodes(int maxDepth) const {
    std::vector<kitui::TreeNode> out;
    if (root_.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::exists(root_, ec)) return out;
    appendDirNodes(root_, 0, maxDepth, out);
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

        out.push_back({
            full,
            label,
            badgeForPath(nodePath, isDir),
            depth,
            isDir,
            expanded
        });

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
