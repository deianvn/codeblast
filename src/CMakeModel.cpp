#include "CMakeModel.hpp"

#include "ProjectModel.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace codeblast {
namespace {

bool isCMakeIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '-' || c == '.';
}

std::vector<std::string> splitArgs(std::string_view inner) {
    std::vector<std::string> args;
    std::size_t i = 0;
    const std::size_t n = inner.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
        if (i >= n) break;
        if (inner[i] == '"') {
            ++i;
            const std::size_t start = i;
            while (i < n && inner[i] != '"') ++i;
            args.emplace_back(inner.substr(start, i - start));
            if (i < n) ++i;
        } else {
            const std::size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(inner[i]))) ++i;
            args.emplace_back(inner.substr(start, i - start));
        }
    }
    return args;
}

bool isValidTargetName(std::string_view name) noexcept {
    if (name.empty() || name[0] == '$' || name[0] == '-') return false;
    for (const char c : name) {
        if (!isCMakeIdentChar(c)) return false;
    }
    return true;
}

} // namespace

void CMakeModel::reload(const std::filesystem::path& workspaceRoot) {
    root_ = workspaceRoot;
    hasCMake_ = false;
    projectName_ = workspaceRoot.filename().string();
    executables_.clear();
    libraries_.clear();
    tests_.clear();
    tasks_.clear();

    const auto cmakeFile = root_ / "CMakeLists.txt";
    const auto text = ProjectModel::readTextFile(cmakeFile);
    if (text.has_value()) {
        hasCMake_ = true;
        parseCMakeText(*text);
    }
    rebuildTasks();
}

void CMakeModel::parseCMakeText(std::string_view content) {
    std::unordered_set<std::string> seenExe;
    std::unordered_set<std::string> seenLib;
    std::unordered_set<std::string> seenTest;

    // Strip line comments and scan command(args...) invocations.
    std::string cleaned;
    cleaned.reserve(content.size());
    bool inComment = false;
    for (const char c : content) {
        if (c == '#') inComment = true;
        if (c == '\n') inComment = false;
        if (!inComment) cleaned.push_back(c);
    }

    std::size_t pos = 0;
    while (pos < cleaned.size()) {
        const auto lparen = cleaned.find('(', pos);
        if (lparen == std::string::npos) break;
        const auto rparen = cleaned.find(')', lparen + 1);
        if (rparen == std::string::npos) break;

        // Extract command name immediately before '('
        std::size_t endCmd = lparen;
        while (endCmd > pos && std::isspace(static_cast<unsigned char>(cleaned[endCmd - 1]))) --endCmd;
        std::size_t startCmd = endCmd;
        while (startCmd > pos && isCMakeIdentChar(cleaned[startCmd - 1])) --startCmd;
        std::string cmd = cleaned.substr(startCmd, endCmd - startCmd);
        for (char& c : cmd) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        const auto args = splitArgs(std::string_view(cleaned).substr(lparen + 1, rparen - lparen - 1));
        if (!args.empty()) {
            if (cmd == "project" && isValidTargetName(args[0])) {
                projectName_ = args[0];
            } else if (cmd == "add_executable" && isValidTargetName(args[0])) {
                if (seenExe.insert(args[0]).second) {
                    executables_.push_back({ args[0], true });
                }
            } else if (cmd == "add_library" && isValidTargetName(args[0])) {
                // Skip ALIAS targets
                const bool isAlias = args.size() >= 2 && args[1] == "ALIAS";
                if (!isAlias && seenLib.insert(args[0]).second) {
                    libraries_.push_back({ args[0], false });
                }
            } else if (cmd == "add_test") {
                std::string testName;
                if (args.size() >= 2 && args[0] == "NAME") testName = args[1];
                else testName = args[0];
                if (isValidTargetName(testName) && seenTest.insert(testName).second) {
                    tests_.push_back(std::move(testName));
                }
            } else if (cmd.size() > 9 && cmd.rfind("_add_test") == cmd.size() - 9 && isValidTargetName(args[0])) {
                // Helper macros like kitstate_add_test(target source)
                if (seenTest.insert(args[0]).second) {
                    tests_.push_back(args[0]);
                }
                if (seenExe.insert(args[0]).second) {
                    executables_.push_back({ args[0], true });
                }
            }
        }
        pos = rparen + 1;
    }

    if (!executables_.empty() || !libraries_.empty() || !tests_.empty()) {
        hasCMake_ = true;
    }
    rebuildTasks();
}

void CMakeModel::rebuildTasks() {
    tasks_.clear();
    const std::string rootQ = "\"" + root_.string() + "\"";
    const std::string buildQ = "\"" + (root_ / "build").string() + "\"";

    auto add = [&](CMakeTask t) {
        tasks_[t.id] = std::move(t);
    };

    add({ "cmake/task/reload", "Reload CMake Project", "", false });
    add({ "cmake/task/cfg_debug", "Configure (Debug)",
          "cmake -S " + rootQ + " -B " + buildQ + " -DCMAKE_BUILD_TYPE=Debug 2>&1", false });
    add({ "cmake/task/cfg_release", "Configure (Release)",
          "cmake -S " + rootQ + " -B " + buildQ + " -DCMAKE_BUILD_TYPE=Release 2>&1", false });
    add({ "cmake/task/build_all", "Build All",
          "cmake --build " + buildQ + " -j 2>&1", false });
    add({ "cmake/task/ctest_all", "Run All Tests (CTest)",
          "ctest --test-dir " + buildQ + " --output-on-failure 2>&1", false });
    add({ "cmake/task/clean", "Clean",
          "cmake --build " + buildQ + " --target clean 2>&1", false });

    for (const auto& exe : executables_) {
        add({ "cmake/exe/build:" + exe.name, "Build " + exe.name,
              "cmake --build " + buildQ + " --target " + exe.name + " -j 2>&1", false });
        add({ "cmake/exe/run:" + exe.name, "Run " + exe.name,
              "cmake --build " + buildQ + " --target " + exe.name + " -j && " +
              "\"" + (root_ / "build" / exe.name).string() + "\"\n", true });
    }
    for (const auto& lib : libraries_) {
        add({ "cmake/lib/build:" + lib.name, "Build " + lib.name,
              "cmake --build " + buildQ + " --target " + lib.name + " -j 2>&1", false });
    }
    for (const auto& tst : tests_) {
        add({ "cmake/test/run:" + tst, "Run " + tst,
              "ctest --test-dir " + buildQ + " -R \"^" + tst + "$\" --output-on-failure 2>&1", false });
    }
}

void CMakeModel::toggleGroup(const std::string& groupId) {
    if (expandedGroups_.count(groupId)) expandedGroups_.erase(groupId);
    else expandedGroups_.insert(groupId);
}

std::optional<CMakeTask> CMakeModel::findTask(const std::string& taskId) const {
    const auto it = tasks_.find(taskId);
    if (it == tasks_.end()) return std::nullopt;
    return it->second;
}

std::vector<kitui::TreeNode> CMakeModel::buildTreeNodes() const {
    std::vector<kitui::TreeNode> out;

    // Reload action always at top
    out.push_back({ "cmake/task/reload", "Reload (" + projectName_ + ")", "REL", 0, false, false });

    // 1. Lifecycle group (Gradle-style)
    const bool lifeOpen = expandedGroups_.count("cmake/group/lifecycle") > 0;
    out.push_back({ "cmake/group/lifecycle", "Lifecycle", "DIR", 0, true, lifeOpen });
    if (lifeOpen) {
        out.push_back({ "cmake/task/cfg_debug", "Configure (Debug)", "CFG", 1, false, false });
        out.push_back({ "cmake/task/cfg_release", "Configure (Release)", "CFG", 1, false, false });
        out.push_back({ "cmake/task/build_all", "Build All", "BLD", 1, false, false });
        out.push_back({ "cmake/task/ctest_all", "Run All Tests (CTest)", "TST", 1, false, false });
        out.push_back({ "cmake/task/clean", "Clean", "CLN", 1, false, false });
    }

    // 2. Executables group
    if (!executables_.empty()) {
        const bool exeOpen = expandedGroups_.count("cmake/group/executables") > 0;
        out.push_back({ "cmake/group/executables", "Executables (" + std::to_string(executables_.size()) + ")", "DIR", 0, true, exeOpen });
        if (exeOpen) {
            for (const auto& exe : executables_) {
                const std::string gid = "cmake/target/" + exe.name;
                const bool tOpen = expandedGroups_.count(gid) > 0;
                out.push_back({ gid, exe.name, "EXE", 1, true, tOpen });
                if (tOpen) {
                    out.push_back({ "cmake/exe/build:" + exe.name, "Build", "BLD", 2, false, false });
                    out.push_back({ "cmake/exe/run:" + exe.name, "Run in Terminal", "RUN", 2, false, false });
                }
            }
        }
    }

    // 3. Libraries group
    if (!libraries_.empty()) {
        const bool libOpen = expandedGroups_.count("cmake/group/libraries") > 0;
        out.push_back({ "cmake/group/libraries", "Libraries (" + std::to_string(libraries_.size()) + ")", "DIR", 0, true, libOpen });
        if (libOpen) {
            for (const auto& lib : libraries_) {
                out.push_back({ "cmake/lib/build:" + lib.name, lib.name, "LIB", 1, false, false });
            }
        }
    }

    // 4. Tests group
    if (!tests_.empty()) {
        const bool tstOpen = expandedGroups_.count("cmake/group/tests") > 0;
        out.push_back({ "cmake/group/tests", "Tests (" + std::to_string(tests_.size()) + ")", "DIR", 0, true, tstOpen });
        if (tstOpen) {
            for (const auto& tst : tests_) {
                out.push_back({ "cmake/test/run:" + tst, tst, "TST", 1, false, false });
            }
        }
    }

    return out;
}

} // namespace codeblast
