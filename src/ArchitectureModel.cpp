#include "ArchitectureModel.hpp"

#include "LanguageAnalyzer.hpp"
#include "ProjectModel.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace codeblast {
namespace {

bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

bool isSkipDir(const std::string& name) noexcept {
    if (name.empty() || name[0] == '.') return true; // skips .git, .deps, .cxx, .gradle, .idea, .vscode, .cache
    return name == "build" || name == "third_party" || name == "deps" || name == "_deps" ||
           name == "external" || name == "vendor" || name == "node_modules" || name == "dist" ||
           name == "Pods" || name.rfind("build-", 0) == 0 || name.rfind("cmake-build-", 0) == 0;
}

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::vector<std::string> splitLines(std::string_view content) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= content.size()) {
        const auto nl = content.find('\n', start);
        if (nl == std::string_view::npos) {
            std::string s(content.substr(start));
            if (!s.empty() && s.back() == '\r') s.pop_back();
            lines.push_back(std::move(s));
            break;
        }
        std::string s(content.substr(start, nl - start));
        if (!s.empty() && s.back() == '\r') s.pop_back();
        lines.push_back(std::move(s));
        start = nl + 1;
    }
    return lines;
}

std::size_t countWordOccurrences(std::string_view line, std::string_view word) {
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = line.find(word, pos)) != std::string_view::npos) {
        const bool leftOk = (pos == 0) || !isIdentChar(line[pos - 1]);
        const bool rightOk = (pos + word.size() >= line.size()) || !isIdentChar(line[pos + word.size()]);
        if (leftOk && rightOk) ++count;
        pos += word.size();
    }
    return count;
}

HealthLevel classifyFunctionHealth(std::size_t lineCount, std::size_t maxNesting) noexcept {
    if (lineCount >= 100 || maxNesting >= 6) return HealthLevel::SplitCandidate;
    if (lineCount >= 60 || maxNesting >= 4) return HealthLevel::Warning;
    return HealthLevel::Healthy;
}

std::string runShellCapture(const std::string& cmd) {
    FILE* pipe = ::popen(cmd.c_str(), "r");
    if (!pipe) return {};
    std::string out;
    char buf[1024];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        out.append(buf);
    }
    ::pclose(pipe);
    return out;
}

std::string normalizeGitUrl(std::string url) {
    if (url.rfind("git@github.com:", 0) == 0) {
        url = "https://github.com/" + url.substr(15);
    }
    if (url.size() > 4 && url.substr(url.size() - 4) == ".git") {
        url.resize(url.size() - 4);
    }
    return url;
}

struct GitDiffInfo {
    std::unordered_map<std::string, DiffStatus> fileStatus;
    std::vector<std::string> deletedFiles;
    std::unordered_map<std::string, std::unordered_set<std::size_t>> touchedLines;
    std::unordered_map<std::string, std::unordered_set<std::string>> addedIncludes;
    std::unordered_map<std::string, std::unordered_set<std::string>> removedIncludes;
};

GitDiffInfo collectGitDiff(const std::filesystem::path& root) {
    GitDiffInfo info;
    const std::string rootQ = "\"" + root.string() + "\"";

    const std::string statusOut = runShellCapture("git -C " + rootQ + " status --porcelain 2>/dev/null");
    if (statusOut.empty()) return info;

    for (const auto& line : splitLines(statusOut)) {
        if (line.size() < 4) continue;
        const char x = line[0];
        const char y = line[1];
        std::string rel = trim(line.substr(3));
        if (const auto arrow = rel.find(" -> "); arrow != std::string::npos) {
            rel = rel.substr(arrow + 4);
        }
        if (x == 'D' || y == 'D') {
            info.fileStatus[rel] = DiffStatus::Removed;
            info.deletedFiles.push_back(rel);
        } else if (x == '?' || x == 'A' || y == 'A') {
            info.fileStatus[rel] = DiffStatus::Added;
        } else {
            info.fileStatus[rel] = DiffStatus::Modified;
        }
    }

    const std::string diffOut = runShellCapture("git -C " + rootQ + " diff --unified=0 HEAD 2>/dev/null");
    std::string currentRel;
    for (const auto& line : splitLines(diffOut)) {
        if (line.rfind("+++ b/", 0) == 0) {
            currentRel = line.substr(6);
            continue;
        }
        if (line.rfind("--- a/", 0) == 0 && currentRel.empty()) {
            currentRel = line.substr(6);
            continue;
        }
        if (currentRel.empty()) continue;
        if (line.rfind("@@ ", 0) == 0) {
            const auto plus = line.find('+');
            if (plus != std::string::npos) {
                std::size_t startLine = 0;
                std::size_t count = 1;
                const auto space = line.find(' ', plus + 1);
                const std::string rangeStr = line.substr(plus + 1, space == std::string::npos ? std::string::npos : space - plus - 1);
                const auto comma = rangeStr.find(',');
                if (comma == std::string::npos) {
                    startLine = static_cast<std::size_t>(std::atoi(rangeStr.c_str()));
                } else {
                    startLine = static_cast<std::size_t>(std::atoi(rangeStr.substr(0, comma).c_str()));
                    count = static_cast<std::size_t>(std::atoi(rangeStr.substr(comma + 1).c_str()));
                }
                for (std::size_t k = 0; k < std::max<std::size_t>(1, count); ++k) {
                    info.touchedLines[currentRel].insert(startLine + k);
                }
            }
        } else if (!line.empty() && line[0] == '+') {
            if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findForFile(currentRel)) {
                if (const auto imp = analyzer->parseAddedImport(line)) {
                    info.addedIncludes[currentRel].insert(*imp);
                }
            }
        } else if (!line.empty() && line[0] == '-' && line.rfind("---", 0) != 0) {
            if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findForFile(currentRel)) {
                std::string asPlus = "+" + line.substr(1);
                if (const auto imp = analyzer->parseAddedImport(asPlus)) {
                    info.removedIncludes[currentRel].insert(*imp);
                }
            }
        }
    }
    return info;
}

} // namespace

const ArchComponent* ArchitectureGraph::findComponent(std::string_view id) const noexcept {
    for (const auto& c : components) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

const ArchModule* ArchitectureGraph::findModule(std::string_view id) const noexcept {
    for (const auto& m : modules) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

const ArchDependency* ArchitectureGraph::findDependency(std::string_view id) const noexcept {
    for (const auto& d : dependencies) {
        if (d.id == id) return &d;
    }
    return nullptr;
}

void ArchitectureAnalyzer::parseBuildDependencies(
    const std::filesystem::path& workspaceRoot,
    ArchitectureGraph& graph
) {
    graph.dependencies.clear();
    graph.appName = workspaceRoot.filename().string();
    std::unordered_map<std::string, std::size_t> depIdxByLowerName;

    auto addOrMergeDep = [&](ArchDependency dep) {
        std::string low = dep.name;
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.empty() || low == "threads" || low == "pkgconfig") return;

        if (const auto it = depIdxByLowerName.find(low); it != depIdxByLowerName.end()) {
            auto& existing = graph.dependencies[it->second];
            if (existing.version.empty() && !dep.version.empty()) existing.version = dep.version;
            if (existing.repoUrl.empty() && !dep.repoUrl.empty()) existing.repoUrl = dep.repoUrl;
            if (existing.details.empty() && !dep.details.empty()) existing.details = dep.details;
            return;
        }
        dep.id = "dep:" + low;
        depIdxByLowerName[low] = graph.dependencies.size();
        graph.dependencies.push_back(std::move(dep));
    };

    // 1. Git submodules (.gitmodules) -> often carry exact GitHub URLs!
    if (const auto gm = ProjectModel::readTextFile(workspaceRoot / ".gitmodules")) {
        std::string curName, curPath, curUrl;
        auto flush = [&]() {
            if (!curName.empty() || !curPath.empty()) {
                std::string name = std::filesystem::path(curPath.empty() ? curName : curPath).filename().string();
                addOrMergeDep({ "", name, "", "Git Submodule", "Submodule", normalizeGitUrl(curUrl), "path: " + curPath });
            }
            curName.clear(); curPath.clear(); curUrl.clear();
        };
        for (const auto& raw : splitLines(*gm)) {
            const std::string t = trim(raw);
            if (t.rfind("[submodule", 0) == 0) {
                flush();
                const auto q1 = t.find('"');
                const auto q2 = t.rfind('"');
                if (q1 != std::string::npos && q2 > q1) curName = t.substr(q1 + 1, q2 - q1 - 1);
            } else if (t.rfind("path", 0) == 0) {
                if (const auto eq = t.find('='); eq != std::string::npos) curPath = trim(t.substr(eq + 1));
            } else if (t.rfind("url", 0) == 0) {
                if (const auto eq = t.find('='); eq != std::string::npos) curUrl = trim(t.substr(eq + 1));
            }
        }
        flush();
    }

    // 2. CMakeLists.txt (project, find_package, FetchContent_Declare, sibling add_subdirectory)
    if (const auto cm = ProjectModel::readTextFile(workspaceRoot / "CMakeLists.txt")) {
        graph.buildSystem = "CMake";
        std::string text = *cm;
        // Strip comments
        std::string cleaned;
        bool inComment = false;
        for (const char c : text) {
            if (c == '#') inComment = true;
            if (c == '\n') inComment = false;
            if (!inComment) cleaned.push_back(c);
        }

        std::size_t pos = 0;
        while (pos < cleaned.size()) {
            const auto lp = cleaned.find('(', pos);
            if (lp == std::string::npos) break;
            const auto rp = cleaned.find(')', lp + 1);
            if (rp == std::string::npos) break;

            std::size_t endCmd = lp;
            while (endCmd > pos && std::isspace(static_cast<unsigned char>(cleaned[endCmd - 1]))) --endCmd;
            std::size_t startCmd = endCmd;
            while (startCmd > pos && (isIdentChar(cleaned[startCmd - 1]) || cleaned[startCmd - 1] == '_')) --startCmd;
            std::string cmd = cleaned.substr(startCmd, endCmd - startCmd);
            for (char& c : cmd) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

            const std::string inner = cleaned.substr(lp + 1, rp - lp - 1);
            std::istringstream iss(inner);
            std::vector<std::string> args;
            std::string tok;
            while (iss >> tok) {
                if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
                    tok = tok.substr(1, tok.size() - 2);
                }
                args.push_back(tok);
            }

            if (cmd == "project" && !args.empty() && args[0][0] != '$') {
                graph.appName = args[0];
            } else if (cmd == "find_package" && !args.empty() && args[0][0] != '$') {
                std::string ver;
                if (args.size() >= 2 && std::isdigit(static_cast<unsigned char>(args[1][0]))) ver = args[1];
                addOrMergeDep({ "", args[0], ver, "CMake", "find_package", "", "CMake package dependency" });
            } else if (cmd == "fetchcontent_declare" && !args.empty()) {
                std::string repo, tag;
                for (std::size_t i = 1; i + 1 < args.size(); ++i) {
                    if (args[i] == "GIT_REPOSITORY") repo = normalizeGitUrl(args[i + 1]);
                    else if (args[i] == "GIT_TAG") tag = args[i + 1];
                }
                addOrMergeDep({ "", args[0], tag, "CMake", "FetchContent", repo, "Fetched via CMake FetchContent" });
            } else if (cmd == "add_subdirectory" && !args.empty()) {
                const std::string& p = args[0];
                if (p.find("..") != std::string::npos || p.find("third_party") != std::string::npos) {
                    std::string name = std::filesystem::path(p).filename().string();
                    if (name.find('$') == std::string::npos && !name.empty()) {
                        addOrMergeDep({ "", name, "", "CMake", "add_subdirectory", "", "Local checkout: " + p });
                    }
                }
            } else if (cmd == "target_link_libraries" && args.size() >= 2) {
                for (std::size_t i = 1; i < args.size(); ++i) {
                    const std::string& tokArg = args[i];
                    const auto colons = tokArg.find("::");
                    if (colons != std::string::npos && colons > 0) {
                        std::string pkg = tokArg.substr(0, colons);
                        if (pkg == "Threads") continue;
                        addOrMergeDep({ "", pkg, "", "CMake", "target_link_libraries", "", "Linked target: " + tokArg });
                    }
                }
            } else if (cmd == "kit2d_add_application_runtime") {
                addOrMergeDep({ "", "kit2d", "", "CMake", "Kit2DApplication", "", "Kit2D runtime & rendering core" });
            }
            pos = rp + 1;
        }

        // Enrich local sibling checkouts (e.g. ../kit2d, ../kitfs) with their GitHub URL & latest tag
        const auto parentDir = workspaceRoot.parent_path();
        if (!parentDir.empty()) {
            for (auto& dep : graph.dependencies) {
                std::string low = dep.name;
                for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                const auto sibling = parentDir / low;
                std::error_code ec;
                if (std::filesystem::is_directory(sibling / ".git", ec)) {
                    if (dep.repoUrl.empty()) {
                        const std::string remote = trim(runShellCapture("git -C \"" + sibling.string() + "\" remote get-url origin 2>/dev/null"));
                        if (!remote.empty()) dep.repoUrl = normalizeGitUrl(remote);
                    }
                    if (dep.version.empty()) {
                        const std::string tag = trim(runShellCapture("git -C \"" + sibling.string() + "\" describe --tags --abbrev=0 2>/dev/null"));
                        if (!tag.empty()) dep.version = tag;
                    }
                }
            }
        }
    }

    // 3. Gradle (build.gradle.kts / build.gradle / app/build.gradle.kts)
    for (const auto& rel : { "build.gradle.kts", "build.gradle", "app/build.gradle.kts", "app/build.gradle" }) {
        if (const auto gr = ProjectModel::readTextFile(workspaceRoot / rel)) {
            if (graph.buildSystem == "Project") graph.buildSystem = "Gradle";
            for (const auto& raw : splitLines(*gr)) {
                const std::string t = trim(raw);
                if (t.find("implementation(") != std::string::npos || t.find("api(") != std::string::npos) {
                    const auto q1 = t.find('"');
                    const auto q2 = t.rfind('"');
                    if (q1 != std::string::npos && q2 > q1 + 1) {
                        const std::string coord = t.substr(q1 + 1, q2 - q1 - 1);
                        const auto c1 = coord.find(':');
                        const auto c2 = coord.rfind(':');
                        if (c1 != std::string::npos) {
                            std::string artifact = (c2 > c1) ? coord.substr(c1 + 1, c2 - c1 - 1) : coord.substr(c1 + 1);
                            std::string ver = (c2 > c1) ? coord.substr(c2 + 1) : "";
                            addOrMergeDep({ "", artifact, ver, "Gradle", "Gradle", "", coord });
                        }
                    }
                }
            }
        }
    }

    // 4. Cargo.toml (Rust)
    if (const auto cargo = ProjectModel::readTextFile(workspaceRoot / "Cargo.toml")) {
        graph.buildSystem = "Cargo";
        bool inDeps = false;
        for (const auto& raw : splitLines(*cargo)) {
            const std::string t = trim(raw);
            if (t == "[dependencies]") { inDeps = true; continue; }
            if (!t.empty() && t[0] == '[') { inDeps = false; continue; }
            if (inDeps) {
                if (const auto eq = t.find('='); eq != std::string::npos) {
                    std::string name = trim(t.substr(0, eq));
                    std::string val = trim(t.substr(eq + 1));
                    addOrMergeDep({ "", name, val, "Cargo", "crates.io", "https://crates.io/crates/" + name, "Cargo dependency" });
                }
            }
        }
    }
}

void ArchitectureAnalyzer::detectExternalSystems(
    const std::filesystem::path& filePath,
    std::string_view content,
    std::vector<ArchExternalSystem>& out
) {
    auto addUnique = [&](std::string name, std::string category) {
        for (const auto& e : out) {
            if (e.name == name) return;
        }
        out.push_back({ std::move(name), std::move(category), filePath.filename().string() });
    };

    if (content.find("libsmb2") != std::string_view::npos || content.find("smb2_") != std::string_view::npos ||
        content.find("smb://") != std::string_view::npos) {
        addUnique("SMB / CIFS", "Storage");
    }
    if (content.find("curl/curl.h") != std::string_view::npos || content.find("webdav") != std::string_view::npos ||
        content.find("WebDav") != std::string_view::npos || content.find("PROPFIND") != std::string_view::npos) {
        addUnique("WebDAV / HTTP", "Protocol");
    }
    if (content.find("SOCK_STREAM") != std::string_view::npos || content.find("AF_INET") != std::string_view::npos) {
        addUnique("TCP / IP", "Network");
    }
    if (content.find("224.0.0.251") != std::string_view::npos || content.find("NsdManager") != std::string_view::npos ||
        content.find("NWBrowser") != std::string_view::npos) {
        addUnique("mDNS / LAN", "Network");
    }
    if (content.find("libvlc") != std::string_view::npos || content.find("vlc/vlc.h") != std::string_view::npos) {
        addUnique("VLC Media Engine", "Media");
    }
    if (content.find("kafka") != std::string_view::npos || content.find("RdKafka") != std::string_view::npos) {
        addUnique("Kafka", "Messaging");
    }
    if (content.find("grpc") != std::string_view::npos || content.find("protobuf") != std::string_view::npos) {
        addUnique("gRPC / Protobuf", "Protocol");
    }
    if (content.find("sqlite3") != std::string_view::npos || content.find("libpq") != std::string_view::npos ||
        content.find("SELECT ") != std::string_view::npos) {
        addUnique("SQL Database", "Storage");
    }
    if (content.find("retrofit") != std::string_view::npos || content.find("okhttp") != std::string_view::npos ||
        content.find("/api/") != std::string_view::npos) {
        addUnique("REST API", "Protocol");
    }
    if (content.find("forkpty") != std::string_view::npos || content.find("openpty") != std::string_view::npos) {
        addUnique("POSIX PTY Shell", "OS / IPC");
    }
    if (content.find("UsbManager") != std::string_view::npos || content.find("libusb") != std::string_view::npos) {
        addUnique("USB / HID", "Hardware");
    }
}

void ArchitectureAnalyzer::analyzeSourceText(
    const std::filesystem::path& filePath,
    std::string_view content,
    std::vector<ArchComponent>& componentsOut
) {
    const auto lines = splitLines(content);
    std::vector<std::string> fileIncludes;
    std::string primaryOwnerName = filePath.stem().string();

    auto findOrCreateComponent = [&](const std::string& name, const std::string& badge) -> ArchComponent& {
        const std::string key = "comp:" + name;
        for (auto& c : componentsOut) {
            if (c.id == key) {
                if (c.kindBadge == "MOD" && badge != "MOD") c.kindBadge = badge;
                return c;
            }
        }
        ArchComponent comp;
        comp.id = key;
        comp.name = name;
        comp.kindBadge = badge;
        comp.primaryFile = filePath;
        componentsOut.push_back(std::move(comp));
        return componentsOut.back();
    };

    // Pass 1: collect #includes and class/struct declarations
    std::string activeClass;
    int braceDepth = 0;
    int classBraceDepth = -1;

    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        if (t.rfind("#include", 0) == 0) {
            const auto q1 = t.find_first_of("\"<");
            const auto q2 = t.find_last_of("\">");
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1) {
                fileIncludes.push_back(std::filesystem::path(t.substr(q1 + 1, q2 - q1 - 1)).stem().string());
            }
            continue;
        }
        if (t.empty() || t.rfind("//", 0) == 0) continue;

        auto detectTypeDecl = [&](std::string_view kw, const std::string& badge) {
            if (t.rfind(kw, 0) != 0 || t.back() == ';') return;
            std::size_t p = kw.size();
            while (p < t.size() && t[p] == ' ') ++p;
            const std::size_t start = p;
            while (p < t.size() && isIdentChar(t[p])) ++p;
            if (p > start) {
                const std::string name = t.substr(start, p - start);
                auto& comp = findOrCreateComponent(name, badge);
                if (comp.primaryFile.empty()) comp.primaryFile = filePath;
                if (primaryOwnerName == filePath.stem().string()) primaryOwnerName = name;
                activeClass = name;
                classBraceDepth = braceDepth;
            }
        };
        detectTypeDecl("class ", "CLS");
        detectTypeDecl("struct ", "STR");

        for (const char c : t) {
            if (c == '{') ++braceDepth;
            else if (c == '}') {
                --braceDepth;
                if (classBraceDepth >= 0 && braceDepth <= classBraceDepth) {
                    activeClass.clear();
                    classBraceDepth = -1;
                }
            }
        }
    }

    // Pass 2: extract function definitions & measure LOC, branches, nesting
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trim(lines[i]);
        if (t.empty() || t.rfind("//", 0) == 0 || t.rfind("#", 0) == 0) continue;

        const auto lparen = t.find('(');
        if (lparen == std::string::npos || lparen == 0) continue;
        if (t.rfind("if", 0) == 0 || t.rfind("for", 0) == 0 || t.rfind("while", 0) == 0 ||
            t.rfind("switch", 0) == 0 || t.rfind("catch", 0) == 0 || t.rfind("return", 0) == 0 ||
            t.rfind("else", 0) == 0) {
            continue;
        }

        std::size_t bodyStartLine = i;
        bool foundBrace = (t.find('{') != std::string::npos);
        if (!foundBrace && t.find(';') == std::string::npos) {
            for (std::size_t look = 1; look <= 4 && (i + look) < lines.size(); ++look) {
                const std::string lt = trim(lines[i + look]);
                if (lt.find(';') != std::string::npos && lt.find('{') == std::string::npos) break;
                if (lt.find('{') != std::string::npos) {
                    foundBrace = true;
                    bodyStartLine = i + look;
                    break;
                }
            }
        }
        if (!foundBrace) continue;

        std::size_t endName = lparen;
        while (endName > 0 && t[endName - 1] == ' ') --endName;
        std::size_t startName = endName;
        while (startName > 0 && (isIdentChar(t[startName - 1]) || t[startName - 1] == ':' || t[startName - 1] == '~')) {
            --startName;
        }
        if (endName <= startName) continue;
        const std::string fullName = t.substr(startName, endName - startName);
        if (fullName == "if" || fullName == "for" || fullName == "while" || fullName == "switch") continue;

        int depth = 0;
        std::size_t maxNest = 0;
        std::size_t branches = 0;
        std::size_t endLineIdx = bodyStartLine;
        bool entered = false;

        for (std::size_t j = bodyStartLine; j < lines.size(); ++j) {
            const std::string_view cur = lines[j];
            bool inStr = false;
            for (std::size_t k = 0; k < cur.size(); ++k) {
                if (cur[k] == '"' && (k == 0 || cur[k - 1] != '\\')) inStr = !inStr;
                if (inStr) continue;
                if (cur[k] == '/' && k + 1 < cur.size() && cur[k + 1] == '/') break;
                if (cur[k] == '{') {
                    ++depth;
                    entered = true;
                    if (depth > 1) maxNest = std::max<std::size_t>(maxNest, static_cast<std::size_t>(depth - 1));
                } else if (cur[k] == '}') {
                    --depth;
                }
            }
            branches += countWordOccurrences(cur, "if") +
                        countWordOccurrences(cur, "for") +
                        countWordOccurrences(cur, "while") +
                        countWordOccurrences(cur, "case") +
                        countWordOccurrences(cur, "catch");
            endLineIdx = j;
            if (entered && depth <= 0) break;
        }

        std::string owner = primaryOwnerName;
        std::string funcName = fullName;
        if (const auto scope = fullName.rfind("::"); scope != std::string::npos) {
            owner = fullName.substr(0, scope);
            if (const auto nested = owner.rfind("::"); nested != std::string::npos) {
                owner = owner.substr(nested + 2);
            }
            funcName = fullName.substr(scope + 2);
        }

        auto& comp = findOrCreateComponent(owner, (owner == filePath.stem().string()) ? "MOD" : "CLS");
        ArchFunction fn;
        fn.name = funcName;
        fn.filePath = filePath;
        fn.startLine = i + 1;
        fn.endLine = endLineIdx + 1;
        fn.lineCount = (fn.endLine >= fn.startLine) ? (fn.endLine - fn.startLine + 1) : 1;
        fn.branchCount = branches;
        fn.maxNesting = maxNest;
        fn.health = classifyFunctionHealth(fn.lineCount, fn.maxNesting);
        comp.functions.push_back(std::move(fn));

        i = endLineIdx;
    }

    auto& ownerComp = findOrCreateComponent(primaryOwnerName, "MOD");
    ownerComp.totalLines += lines.size();
    for (const auto& inc : fileIncludes) {
        if (std::find(ownerComp.includes.begin(), ownerComp.includes.end(), inc) == ownerComp.includes.end()) {
            ownerComp.includes.push_back(inc);
        }
    }
}

void ArchitectureAnalyzer::buildModules(ArchitectureGraph& graph) {
    graph.modules.clear();
    graph.moduleEdges.clear();

    std::unordered_map<std::string, std::size_t> modMap;
    auto getOrCreateMod = [&](const std::string& id, const std::string& name, bool isUtils) -> ArchModule& {
        if (const auto it = modMap.find(id); it != modMap.end()) {
            return graph.modules[it->second];
        }
        ArchModule m;
        m.id = id;
        m.name = name;
        m.isUtilsGroup = isUtils;
        modMap[id] = graph.modules.size();
        graph.modules.push_back(std::move(m));
        return graph.modules.back();
    };

    for (auto& comp : graph.components) {
        // Free-function files (kindBadge == "MOD") are grouped cleanly into "Local Utils"
        if (comp.kindBadge == "MOD") {
            comp.moduleId = "mod:local_utils";
            auto& m = getOrCreateMod("mod:local_utils", "Local Utils", true);
            m.componentIds.push_back(comp.id);
            m.totalLines += comp.totalLines;
            m.totalFunctions += comp.functions.size();
            m.splitCandidates += comp.splitCandidateCount;
            if (comp.diffStatus != DiffStatus::Unchanged && m.diffStatus == DiffStatus::Unchanged) {
                m.diffStatus = comp.diffStatus;
            }
            continue;
        }

        // Derive module from relative parent directory (e.g. "src/player" -> "player", "tests" -> "tests")
        std::string modName = "core";
        if (!comp.primaryFile.empty() && !graph.workspaceRoot.empty()) {
            std::error_code ec;
            const auto rel = std::filesystem::relative(comp.primaryFile, graph.workspaceRoot, ec);
            if (!ec && rel.has_parent_path()) {
                const auto parent = rel.parent_path();
                const std::string leaf = parent.filename().string();
                if (!leaf.empty() && leaf != "." && leaf != "src" && leaf != "include") {
                    modName = leaf;
                } else {
                    modName = "core";
                }
            }
        }
        const std::string modId = "mod:" + modName;
        comp.moduleId = modId;
        auto& m = getOrCreateMod(modId, modName, false);
        m.componentIds.push_back(comp.id);
        m.totalLines += comp.totalLines;
        m.totalFunctions += comp.functions.size();
        m.splitCandidates += comp.splitCandidateCount;
        if (comp.diffStatus != DiffStatus::Unchanged && m.diffStatus == DiffStatus::Unchanged) {
            m.diffStatus = comp.diffStatus;
        }
    }

    // Aggregate component edges into clean module-to-module edges
    std::unordered_map<std::string, std::size_t> edgeMap;
    for (const auto& e : graph.edges) {
        const auto* a = graph.findComponent(e.fromId);
        const auto* b = graph.findComponent(e.toId);
        if (!a || !b || a->moduleId.empty() || b->moduleId.empty() || a->moduleId == b->moduleId) continue;
        const std::string key = a->moduleId + "->" + b->moduleId;
        if (const auto it = edgeMap.find(key); it != edgeMap.end()) {
            auto& me = graph.moduleEdges[it->second];
            ++me.weight;
            if (e.isCyclic) me.isCyclic = true;
            if (e.diffStatus == DiffStatus::Added || e.diffStatus == DiffStatus::Removed) {
                me.diffStatus = e.diffStatus;
            }
        } else {
            edgeMap[key] = graph.moduleEdges.size();
            graph.moduleEdges.push_back({ a->moduleId, b->moduleId, 1, e.isCyclic, e.diffStatus });
        }
    }

    // Sort modules: regular modules alphabetically, Local Utils last
    std::sort(graph.modules.begin(), graph.modules.end(), [](const ArchModule& a, const ArchModule& b) {
        if (a.isUtilsGroup != b.isUtilsGroup) return !a.isUtilsGroup;
        return a.name < b.name;
    });
}

void ArchitectureAnalyzer::buildDependenciesAndInsights(ArchitectureGraph& graph) {
    graph.edges.clear();
    graph.insights.clear();
    graph.changedComponents = 0;
    graph.newEdges = 0;
    graph.splitCandidates = 0;
    graph.cycleEdges = 0;

    std::unordered_map<std::string, std::string> nameToId;
    for (const auto& c : graph.components) {
        nameToId[c.name] = c.id;
        if (!c.primaryFile.empty()) {
            nameToId[c.primaryFile.stem().string()] = c.id;
        }
    }

    std::unordered_set<std::string> seenEdges;
    for (const auto& c : graph.components) {
        for (const auto& inc : c.includes) {
            const auto it = nameToId.find(inc);
            if (it == nameToId.end() || it->second == c.id) continue;
            const std::string key = c.id + "->" + it->second;
            if (seenEdges.insert(key).second) {
                graph.edges.push_back({ c.id, it->second, "#include " + inc, false, DiffStatus::Unchanged });
            }
        }
    }

    // DFS 3-color cycle detection
    std::unordered_map<std::string, std::vector<std::size_t>> adj;
    for (std::size_t i = 0; i < graph.edges.size(); ++i) {
        adj[graph.edges[i].fromId].push_back(i);
    }
    std::unordered_map<std::string, int> color;
    std::unordered_set<std::string> cyclicNodes;

    auto dfs = [&](auto&& self, const std::string& u) -> void {
        color[u] = 1;
        for (const std::size_t ei : adj[u]) {
            auto& edge = graph.edges[ei];
            const int c = color[edge.toId];
            if (c == 1) {
                edge.isCyclic = true;
                cyclicNodes.insert(edge.fromId);
                cyclicNodes.insert(edge.toId);
            } else if (c == 0) {
                self(self, edge.toId);
            }
        }
        color[u] = 2;
    };
    for (const auto& comp : graph.components) {
        if (color[comp.id] == 0) dfs(dfs, comp.id);
    }

    for (auto& comp : graph.components) {
        comp.inCycle = cyclicNodes.count(comp.id) > 0;
        comp.maxFunctionLines = 0;
        comp.splitCandidateCount = 0;
        if (comp.diffStatus != DiffStatus::Unchanged) ++graph.changedComponents;

        for (const auto& fn : comp.functions) {
            comp.maxFunctionLines = std::max(comp.maxFunctionLines, fn.lineCount);
            if (fn.health == HealthLevel::SplitCandidate) {
                ++comp.splitCandidateCount;
                ++graph.splitCandidates;
                graph.insights.push_back({
                    HealthLevel::SplitCandidate,
                    "SPLIT",
                    comp.name + "::" + fn.name + "() is " + std::to_string(fn.lineCount) +
                        " lines (nesting " + std::to_string(fn.maxNesting) + ") - split recommended",
                    comp.id,
                    fn.filePath,
                    fn.startLine
                });
            } else if (fn.health == HealthLevel::Warning) {
                graph.insights.push_back({
                    HealthLevel::Warning,
                    "LONG",
                    comp.name + "::" + fn.name + "() is " + std::to_string(fn.lineCount) +
                        " lines (branches: " + std::to_string(fn.branchCount) + ")",
                    comp.id,
                    fn.filePath,
                    fn.startLine
                });
            }
        }
    }

    for (const auto& edge : graph.edges) {
        if (edge.isCyclic) {
            ++graph.cycleEdges;
            graph.insights.push_back({
                HealthLevel::SplitCandidate,
                "CYCLE",
                "Circular dependency: " + edge.fromId.substr(5) + " -> " + edge.toId.substr(5),
                edge.fromId,
                {},
                1
            });
        }
        if (edge.diffStatus == DiffStatus::Added) {
            ++graph.newEdges;
            graph.insights.push_back({
                HealthLevel::Warning,
                "NEW EDGE",
                "New dependency added in diff: " + edge.fromId.substr(5) + " -> " + edge.toId.substr(5),
                edge.fromId,
                {},
                1
            });
        }
    }

    std::sort(graph.insights.begin(), graph.insights.end(), [](const ArchInsight& a, const ArchInsight& b) {
        return static_cast<int>(a.severity) > static_cast<int>(b.severity);
    });

    buildModules(graph);
}

namespace {

std::string toLowerCopy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string detectProjectManifestKind(const std::filesystem::path& dir) {
    std::error_code ec;
    if (std::filesystem::exists(dir / "CMakeLists.txt", ec)) return "CMake";
    if (std::filesystem::exists(dir / "Cargo.toml", ec)) return "Cargo";
    if (std::filesystem::exists(dir / "pom.xml", ec)) return "Maven";
    if (std::filesystem::exists(dir / "build.gradle", ec) || std::filesystem::exists(dir / "build.gradle.kts", ec)) return "Gradle";
    if (std::filesystem::exists(dir / "package.json", ec)) return "Node";
    if (std::filesystem::exists(dir / "pyproject.toml", ec)) return "Python";
    if (std::filesystem::exists(dir / "go.mod", ec)) return "Go";
    return {};
}

bool tryBuildMultiProjectWorkspace(const std::filesystem::path& workspaceRoot, ArchitectureGraph& graph) {
    std::error_code ec;
    if (!std::filesystem::is_directory(workspaceRoot, ec)) return false;
    // If the root directory itself is a single project, do not split into sub-projects.
    if (!detectProjectManifestKind(workspaceRoot).empty()) return false;

    std::vector<std::filesystem::path> childProjects;
    for (const auto& entry : std::filesystem::directory_iterator(workspaceRoot, std::filesystem::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::string name = entry.path().filename().string();
        if (isSkipDir(name)) continue;
        if (!detectProjectManifestKind(entry.path()).empty()) {
            childProjects.push_back(entry.path());
        }
    }
    if (childProjects.size() < 2) return false;

    std::sort(childProjects.begin(), childProjects.end(), [](const auto& a, const auto& b) {
        return a.filename().string() < b.filename().string();
    });

    graph.isMultiProject = true;
    graph.appName = workspaceRoot.filename().string();
    if (graph.appName.empty()) graph.appName = "Workspace";
    graph.buildSystem = "Multi-Project Workspace";
    graph.totalFiles = 0;

    std::unordered_map<std::string, std::string> lookupToProjId;
    for (const auto& childDir : childProjects) {
        ArchitectureGraph subMeta;
        subMeta.workspaceRoot = childDir;
        ArchitectureAnalyzer::parseBuildDependencies(childDir, subMeta);

        ArchProject proj;
        const std::string dirName = childDir.filename().string();
        proj.id = "proj:" + dirName;
        proj.name = subMeta.appName.empty() ? dirName : subMeta.appName;
        proj.rootPath = childDir;
        proj.buildSystem = subMeta.buildSystem.empty() || subMeta.buildSystem == "Project"
            ? detectProjectManifestKind(childDir)
            : subMeta.buildSystem;
        proj.depCount = subMeta.dependencies.size();
        for (const auto& d : subMeta.dependencies) {
            proj.depNames.push_back(d.name);
        }

        // Lightweight source file count (skipping build/vendor dirs)
        std::size_t files = 0;
        std::error_code walkEc;
        std::filesystem::recursive_directory_iterator it(
            childDir, std::filesystem::directory_options::skip_permission_denied, walkEc);
        for (; !walkEc && it != std::filesystem::recursive_directory_iterator(); it.increment(walkEc)) {
            if (it->is_directory(walkEc)) {
                if (isSkipDir(it->path().filename().string())) it.disable_recursion_pending();
                continue;
            }
            if (LanguageAnalyzerRegistry::instance().supportsAnyFile(it->path())) ++files;
        }
        proj.fileCount = files;
        graph.totalFiles += files;

        lookupToProjId[toLowerCopy(dirName)] = proj.id;
        lookupToProjId[toLowerCopy(proj.name)] = proj.id;
        graph.projects.push_back(std::move(proj));
    }

    // Link sibling projects that depend on each other (via build deps or CMakeLists.txt references)
    for (const auto& proj : graph.projects) {
        std::unordered_set<std::string> linked;
        for (const auto& depName : proj.depNames) {
            const auto it = lookupToProjId.find(toLowerCopy(depName));
            if (it != lookupToProjId.end() && it->second != proj.id && linked.insert(it->second).second) {
                graph.projectEdges.push_back({ proj.id, it->second, depName });
            }
        }
        // Also scan top-level CMakeLists.txt for sibling references like "../kit2d", "kitfs", etc.
        if (const auto cmakeTxt = ProjectModel::readTextFile(proj.rootPath / "CMakeLists.txt")) {
            const std::string lowerTxt = toLowerCopy(*cmakeTxt);
            for (const auto& other : graph.projects) {
                if (other.id == proj.id || linked.count(other.id)) continue;
                const std::string otherKey = toLowerCopy(other.rootPath.filename().string());
                if (otherKey.size() < 3) continue;
                if (lowerTxt.find("/" + otherKey) != std::string::npos ||
                    lowerTxt.find("(" + otherKey) != std::string::npos ||
                    lowerTxt.find(" " + otherKey + " ") != std::string::npos ||
                    lowerTxt.find(" " + otherKey + ")") != std::string::npos ||
                    lowerTxt.find(" " + otherKey + "\n") != std::string::npos) {
                    linked.insert(other.id);
                    graph.projectEdges.push_back({ proj.id, other.id, "CMake" });
                }
            }
        }
    }

    return true;
}

} // namespace

ArchitectureGraph ArchitectureAnalyzer::analyzeWorkspace(
    const std::filesystem::path& workspaceRoot,
    bool includeGitDiff
) {
    ArchitectureGraph graph;
    graph.workspaceRoot = workspaceRoot;

    std::error_code ec;
    if (!std::filesystem::exists(workspaceRoot, ec)) return graph;

    // Multi-project folder (e.g. ~/Projects/misc containing kit2d, kitfs, movieblast, codeblast, ...):
    // show each separate project as its own box with inter-project dependency links.
    if (tryBuildMultiProjectWorkspace(workspaceRoot, graph)) {
        return graph;
    }

    parseBuildDependencies(workspaceRoot, graph);

    std::vector<std::filesystem::path> files;
    std::filesystem::recursive_directory_iterator it(workspaceRoot, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (it->is_directory(ec)) {
            if (isSkipDir(name)) it.disable_recursion_pending();
            continue;
        }
        if (LanguageAnalyzerRegistry::instance().supportsAnyFile(it->path())) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    graph.totalFiles = files.size();

    for (const auto& f : files) {
        if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findForFile(f)) {
            if (const auto text = ProjectModel::readTextFile(f)) {
                analyzer->analyzeFile(f, *text, graph.components);
                detectExternalSystems(f, *text, graph.externalSystems);
            }
        }
    }

    std::sort(graph.components.begin(), graph.components.end(), [](const ArchComponent& a, const ArchComponent& b) {
        return a.name < b.name;
    });

    buildDependenciesAndInsights(graph);

    // Overlay Git architectural diff (Added, Modified, and Removed modules & edges)
    if (includeGitDiff) {
        const auto diff = collectGitDiff(workspaceRoot);

        // 1. Reconstruct removed components from `git show HEAD:<deletedFile>` so they appear in Diff View!
        const std::string rootQ = "\"" + workspaceRoot.string() + "\"";
        for (const auto& relDel : diff.deletedFiles) {
            const auto* analyzer = LanguageAnalyzerRegistry::instance().findForFile(relDel);
            if (!analyzer) continue;
            const std::string oldContent = runShellCapture("git -C " + rootQ + " show \"HEAD:" + relDel + "\" 2>/dev/null");
            if (oldContent.empty()) continue;

            std::vector<ArchComponent> removedComps;
            analyzer->analyzeFile(workspaceRoot / relDel, oldContent, removedComps);
            for (auto& rc : removedComps) {
                rc.diffStatus = DiffStatus::Removed;
                for (auto& fn : rc.functions) fn.diffStatus = DiffStatus::Removed;
                if (!graph.findComponent(rc.id)) {
                    graph.components.push_back(std::move(rc));
                }
            }
        }

        if (!diff.fileStatus.empty()) {
            for (auto& comp : graph.components) {
                if (comp.diffStatus == DiffStatus::Removed) continue;
                for (auto& fn : comp.functions) {
                    std::error_code relEc;
                    const std::string rel = std::filesystem::relative(fn.filePath, workspaceRoot, relEc).string();
                    if (const auto fsIt = diff.fileStatus.find(rel); fsIt != diff.fileStatus.end()) {
                        if (fsIt->second == DiffStatus::Added) {
                            fn.diffStatus = DiffStatus::Added;
                            comp.diffStatus = DiffStatus::Added;
                        } else if (const auto tlIt = diff.touchedLines.find(rel); tlIt != diff.touchedLines.end()) {
                            for (std::size_t ln = fn.startLine; ln <= fn.endLine; ++ln) {
                                if (tlIt->second.count(ln)) {
                                    fn.diffStatus = DiffStatus::Modified;
                                    if (comp.diffStatus == DiffStatus::Unchanged) comp.diffStatus = DiffStatus::Modified;
                                    break;
                                }
                            }
                        }
                    }
                }
                if (!comp.primaryFile.empty()) {
                    std::error_code relEc;
                    const std::string rel = std::filesystem::relative(comp.primaryFile, workspaceRoot, relEc).string();
                    if (const auto fsIt = diff.fileStatus.find(rel); fsIt != diff.fileStatus.end() && comp.diffStatus == DiffStatus::Unchanged) {
                        comp.diffStatus = fsIt->second;
                    }
                }
            }

            // Build name -> componentId lookup (including reconstructed removed components)
            std::unordered_map<std::string, std::string> nameToId;
            for (const auto& c : graph.components) {
                nameToId[c.name] = c.id;
                if (!c.primaryFile.empty()) nameToId[c.primaryFile.stem().string()] = c.id;
            }

            // Mark newly added edges from +#include / +import lines
            for (auto& edge : graph.edges) {
                const auto* fromComp = graph.findComponent(edge.fromId);
                const auto* toComp = graph.findComponent(edge.toId);
                if (!fromComp || !toComp || fromComp->primaryFile.empty()) continue;
                std::error_code relEc;
                const std::string rel = std::filesystem::relative(fromComp->primaryFile, workspaceRoot, relEc).string();
                if (const auto incIt = diff.addedIncludes.find(rel); incIt != diff.addedIncludes.end()) {
                    if (incIt->second.count(toComp->name) ||
                        (!toComp->primaryFile.empty() && incIt->second.count(toComp->primaryFile.stem().string()))) {
                        edge.diffStatus = DiffStatus::Added;
                    }
                }
            }

            // Add removed edges from -#include / -import lines (showing broken/replaced connections!)
            for (const auto& comp : graph.components) {
                if (comp.primaryFile.empty()) continue;
                std::error_code relEc;
                const std::string rel = std::filesystem::relative(comp.primaryFile, workspaceRoot, relEc).string();
                if (const auto remIt = diff.removedIncludes.find(rel); remIt != diff.removedIncludes.end()) {
                    for (const auto& remImp : remIt->second) {
                        if (const auto tgtIt = nameToId.find(remImp); tgtIt != nameToId.end() && tgtIt->second != comp.id) {
                            graph.edges.push_back({ comp.id, tgtIt->second, "removed " + remImp, false, DiffStatus::Removed });
                        }
                    }
                }
            }

            graph.changedComponents = 0;
            graph.removedComponents = 0;
            graph.newEdges = 0;
            graph.removedEdges = 0;
            for (const auto& c : graph.components) {
                if (c.diffStatus == DiffStatus::Removed) {
                    ++graph.removedComponents;
                    graph.insights.insert(graph.insights.begin(), {
                        HealthLevel::SplitCandidate,
                        "REMOVED",
                        "Removed component: " + c.name,
                        c.id, {}, 1
                    });
                } else if (c.diffStatus != DiffStatus::Unchanged) {
                    ++graph.changedComponents;
                }
            }
            for (const auto& e : graph.edges) {
                if (e.diffStatus == DiffStatus::Added) {
                    ++graph.newEdges;
                    graph.insights.insert(graph.insights.begin(), {
                        HealthLevel::Warning,
                        "NEW EDGE",
                        "New dependency added: " + e.fromId.substr(5) + " -> " + e.toId.substr(5),
                        e.fromId, {}, 1
                    });
                } else if (e.diffStatus == DiffStatus::Removed) {
                    ++graph.removedEdges;
                    graph.insights.insert(graph.insights.begin(), {
                        HealthLevel::SplitCandidate,
                        "REM EDGE",
                        "Removed dependency: " + e.fromId.substr(5) + " -X-> " + e.toId.substr(5),
                        e.fromId, {}, 1
                    });
                }
            }
            buildModules(graph);
        }
    }

    return graph;
}

} // namespace codeblast
