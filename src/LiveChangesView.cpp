#include "LiveChangesView.hpp"

#include "kitui/IconAtlas.hpp"
#include "kitui/TextRenderer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace codeblast {
namespace {

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

std::string shellQuote(const std::string& raw) {
    std::string out = "'";
    for (char c : raw) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}

std::string runCommandCapture(const std::string& cmd) {
    std::string out;
#if !defined(_WIN32)
    if (FILE* pipe = ::popen(cmd.c_str(), "r")) {
        char buf[2048];
        while (const std::size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
            out.append(buf, n);
            if (out.size() > 512 * 1024) break;
        }
        ::pclose(pipe);
    }
#else
    (void)cmd;
#endif
    return out;
}

bool isSkippedSessionDir(const std::string& name) noexcept {
    return name.empty() || name[0] == '.' ||
           name == "build" || name == "node_modules" || name == "dist" || name == "out" ||
           name == "target" || name == "__pycache__" || name == "deps" || name == "_deps" ||
           name == "DerivedData" || name == "Pods" || name == ".gradle" ||
           name.rfind("cmake-build-", 0) == 0 || name.rfind("build-", 0) == 0;
}

bool isArtifactOrTempFile(const std::filesystem::path& p) {
    const std::string fn = p.filename().string();
    if (fn.empty() || fn == ".DS_Store" || fn == "Thumbs.db" ||
        fn == "package-lock.json" || fn == "yarn.lock" || fn == "pnpm-lock.yaml" ||
        fn == "Cargo.lock" || fn == "Podfile.lock" ||
        fn.back() == '~' || fn.rfind(".#", 0) == 0) {
        return true;
    }
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".swp" || ext == ".swo" || ext == ".tmp" || ext == ".bak" || ext == ".orig" ||
           ext == ".o" || ext == ".obj" || ext == ".a" || ext == ".lib" || ext == ".so" ||
           ext == ".dylib" || ext == ".dll" || ext == ".exe" || ext == ".pyc" || ext == ".pyo" ||
           ext == ".class" || ext == ".d" || ext == ".dia" || ext == ".log" || ext == ".map";
}

bool isLikelyBinaryExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" || ext == ".ico" ||
           ext == ".icns" || ext == ".pdf" || ext == ".zip" || ext == ".gz" || ext == ".tar" ||
           ext == ".xz" || ext == ".7z" || ext == ".car" ||
           ext == ".so" || ext == ".dylib" || ext == ".dll" || ext == ".a" || ext == ".o" ||
           ext == ".exe" || ext == ".bin" || ext == ".mp4" || ext == ".mp3" || ext == ".wav" ||
           ext == ".ttf" || ext == ".otf" || ext == ".woff" || ext == ".woff2";
}

struct ReadFileResult {
    std::string text;
    bool isBinary { false };
    bool isMinified { false };
    bool isOversized { false };
    bool hasCrlf { false };
    std::uintmax_t byteSize { 0 };
};

ReadFileResult readTextFileGuarded(const std::filesystem::path& path, int maxLines = 600) {
    ReadFileResult res;
    std::error_code ec;
    res.byteSize = std::filesystem::file_size(path, ec);
    if (ec) return res;
    if (isLikelyBinaryExtension(path)) {
        res.isBinary = true;
        return res;
    }
    if (res.byteSize > 384 * 1024) {
        res.isOversized = true;
        return res;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) return res;

    // Peek first 4KB to guard against binary NUL bytes
    char probe[4096];
    f.read(probe, sizeof(probe));
    const auto got = f.gcount();
    for (std::streamsize i = 0; i < got; ++i) {
        if (probe[i] == '\0') {
            res.isBinary = true;
            return res;
        }
    }
    f.clear();
    f.seekg(0);

    std::ostringstream ss;
    std::string line;
    int count = 0;
    while (std::getline(f, line) && ++count <= maxLines) {
        if (!line.empty() && line.back() == '\r') {
            res.hasCrlf = true;
            line.pop_back();
        }
        if (line.size() > 1500) {
            res.isMinified = true;
            return res;
        }
        ss << line << "\n";
    }
    res.text = ss.str();
    return res;
}

std::string stripWhitespace(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c != ' ' && c != '\t' && c != '\r') out.push_back(c);
    }
    return out;
}

std::pair<std::size_t, std::size_t> countDiffDelta(std::string_view unifiedDiff) {
    std::size_t added = 0;
    std::size_t removed = 0;
    bool inHunk = false;
    std::size_t pos = 0;
    while (pos < unifiedDiff.size()) {
        const auto nl = unifiedDiff.find('\n', pos);
        const std::string_view line = (nl == std::string_view::npos)
            ? unifiedDiff.substr(pos)
            : unifiedDiff.substr(pos, nl - pos);
        if (line.rfind("@@ ", 0) == 0) inHunk = true;
        else if (inHunk && !line.empty()) {
            if (line[0] == '+') ++added;
            else if (line[0] == '-') ++removed;
        }
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return { added, removed };
}

std::string formatSyntheticDiff(
    const std::string& displayPath,
    const std::string& oldText,
    const std::string& newText,
    bool ignoreWhitespace = false,
    bool oldHadCrlf = false,
    bool newHasCrlf = false
) {
    if (oldText.empty() && !newText.empty()) {
        std::ostringstream ss;
        ss << "--- /dev/null\n";
        ss << "+++ b/" << displayPath << "\n";
        ss << "@@ -0,0 +1 @@\n";
        std::istringstream in(newText);
        std::string line;
        int count = 0;
        while (std::getline(in, line) && ++count <= 600) {
            ss << "+" << line << "\n";
        }
        if (count > 600) ss << "+... (truncated)\n";
        return ss.str();
    }
    if (!oldText.empty() && newText.empty()) {
        std::ostringstream ss;
        ss << "--- a/" << displayPath << "\n";
        ss << "+++ /dev/null\n";
        ss << "@@ -1 +0,0 @@\n";
        std::istringstream in(oldText);
        std::string line;
        int count = 0;
        while (std::getline(in, line) && ++count <= 600) {
            ss << "-" << line << "\n";
        }
        return ss.str();
    }

    if (oldText == newText) {
        if (oldHadCrlf != newHasCrlf) {
            return "Line endings changed only (" +
                std::string(oldHadCrlf ? "CRLF -> LF" : "LF -> CRLF") +
                "). No code changes.\n";
        }
        return {};
    }

    auto splitLines = [](const std::string& s) {
        std::vector<std::string> out;
        std::istringstream in(s);
        std::string l;
        while (std::getline(in, l)) out.push_back(std::move(l));
        return out;
    };
    const auto a = splitLines(oldText);
    const auto b = splitLines(newText);

    auto linesEqual = [ignoreWhitespace](const std::string& x, const std::string& y) {
        if (!ignoreWhitespace) return x == y;
        return stripWhitespace(x) == stripWhitespace(y);
    };

    std::size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && linesEqual(a[prefix], b[prefix])) ++prefix;
    std::size_t suffix = 0;
    while (suffix < (a.size() - prefix) && suffix < (b.size() - prefix) &&
           linesEqual(a[a.size() - 1 - suffix], b[b.size() - 1 - suffix])) {
        ++suffix;
    }

    std::ostringstream ss;
    ss << "--- a/" << displayPath << "\n";
    ss << "+++ b/" << displayPath << "\n";
    if (prefix == a.size() && prefix == b.size()) {
        return ignoreWhitespace ? "Whitespace-only changes (hidden by Ign WS).\n" : std::string {};
    }

    const std::size_t ctxStart = (prefix > 3) ? (prefix - 3) : 0;
    const std::size_t aEnd = a.size() - suffix;
    const std::size_t bEnd = b.size() - suffix;
    const std::size_t ctxEndA = std::min(a.size(), aEnd + 3);
    const std::size_t ctxEndB = std::min(b.size(), bEnd + 3);

    ss << "@@ -" << (ctxStart + 1) << "," << (ctxEndA - ctxStart)
       << " +" << (ctxStart + 1) << "," << (ctxEndB - ctxStart) << " @@\n";
    for (std::size_t i = ctxStart; i < prefix; ++i) ss << " " << a[i] << "\n";
    for (std::size_t i = prefix; i < aEnd; ++i) ss << "-" << a[i] << "\n";
    for (std::size_t i = prefix; i < bEnd; ++i) ss << "+" << b[i] << "\n";
    for (std::size_t i = bEnd; i < ctxEndB; ++i) ss << " " << b[i] << "\n";
    return ss.str();
}

std::vector<LiveChangedFile> collectGitChangedFiles(
    const std::filesystem::path& workspaceRoot,
    bool sourceOnly
) {
    std::vector<LiveChangedFile> out;
    if (workspaceRoot.empty()) return out;

    std::error_code ec;
    std::vector<std::filesystem::path> repos;
    if (std::filesystem::exists(workspaceRoot / ".git", ec)) {
        repos.push_back(workspaceRoot);
    } else if (std::filesystem::is_directory(workspaceRoot, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(workspaceRoot, ec)) {
            if (entry.is_symlink(ec) || !entry.is_directory(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (name.empty() || name[0] == '.') continue;
            if (std::filesystem::exists(entry.path() / ".git", ec)) {
                repos.push_back(entry.path());
            }
        }
        std::sort(repos.begin(), repos.end());
    }

    for (const auto& repo : repos) {
        // Grab quick numstat for +N / -M badges in one fast git call
        std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> numstats;
        const std::string statOut = runCommandCapture(
            "git -C " + shellQuote(repo.string()) + " diff HEAD --numstat 2>/dev/null"
        );
        std::size_t spos = 0;
        while (spos < statOut.size()) {
            const auto nl = statOut.find('\n', spos);
            const std::string sline = (nl == std::string::npos) ? statOut.substr(spos) : statOut.substr(spos, nl - spos);
            spos = (nl == std::string::npos) ? statOut.size() : (nl + 1);
            const auto t1 = sline.find('\t');
            const auto t2 = (t1 == std::string::npos) ? std::string::npos : sline.find('\t', t1 + 1);
            if (t1 != std::string::npos && t2 != std::string::npos) {
                const std::string aStr = sline.substr(0, t1);
                const std::string rStr = sline.substr(t1 + 1, t2 - t1 - 1);
                const std::string pStr = sline.substr(t2 + 1);
                if (aStr != "-" && rStr != "-") {
                    try {
                        numstats[pStr] = { std::stoull(aStr), std::stoull(rStr) };
                    } catch (...) {}
                }
            }
        }

        const std::string statusOut = runCommandCapture(
            "git -C " + shellQuote(repo.string()) + " status --porcelain -uall 2>/dev/null"
        );
        std::size_t pos = 0;
        while (pos < statusOut.size()) {
            const auto nl = statusOut.find('\n', pos);
            const std::string line = (nl == std::string::npos)
                ? statusOut.substr(pos)
                : statusOut.substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? statusOut.size() : (nl + 1);
            if (line.size() < 4) continue;

            const char x = line[0];
            const char y = line[1];
            std::string rel = line.substr(3);
            if (!rel.empty() && rel.back() == '\r') rel.pop_back();
            if (const auto arrow = rel.find(" -> "); arrow != std::string::npos) {
                rel = rel.substr(arrow + 4);
            }
            if (rel.size() >= 2 && rel.front() == '"' && rel.back() == '"') {
                rel = rel.substr(1, rel.size() - 2);
            }
            if (rel.empty()) continue;

            const std::filesystem::path full = repo / rel;
            if (sourceOnly && isArtifactOrTempFile(full)) continue;

            std::string tag = "M";
            if (x == '?' && y == '?') tag = "?";
            else if (x == 'A' || y == 'A') tag = "A";
            else if (x == 'D' || y == 'D') tag = "D";
            else if (x == 'R' || y == 'R') tag = "R";

            const auto relWs = std::filesystem::relative(full, workspaceRoot, ec);
            const std::string display = (!ec && !relWs.empty()) ? relWs.generic_string() : rel;
            std::error_code tec;
            const auto mt = std::filesystem::last_write_time(full, tec);
            std::size_t addC = 0, remC = 0;
            if (const auto it = numstats.find(rel); it != numstats.end()) {
                addC = it->second.first;
                remC = it->second.second;
            }
            out.push_back(LiveChangedFile {
                std::move(tag),
                std::move(display),
                repo,
                std::move(rel),
                full,
                tec ? std::filesystem::file_time_type::min() : mt,
                0, addC, remC, false
            });
        }
    }

    std::sort(out.begin(), out.end(), [](const LiveChangedFile& a, const LiveChangedFile& b) {
        if (a.mtime != b.mtime) return a.mtime > b.mtime;
        return a.displayPath < b.displayPath;
    });
    return out;
}

std::string buildGitFileDiff(const LiveChangedFile& file, bool ignoreWhitespace) {
    if (file.statusTag == "?") {
        const auto rd = readTextFileGuarded(file.fullPath);
        if (rd.isBinary) return "Binary file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
        if (rd.isOversized) return "Large file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
        if (rd.isMinified) return "Minified / single-line file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
        return formatSyntheticDiff(file.displayPath, {}, rd.text, ignoreWhitespace);
    }

    const std::string wsFlag = ignoreWhitespace ? " -w" : "";
    std::string diff = runCommandCapture(
        "git -C " + shellQuote(file.repoRoot.string()) +
        " diff" + wsFlag + " HEAD -- " + shellQuote(file.repoRelPath) + " 2>/dev/null"
    );
    if (diff.empty()) {
        diff = runCommandCapture(
            "git -C " + shellQuote(file.repoRoot.string()) +
            " diff" + wsFlag + " -- " + shellQuote(file.repoRelPath) + " 2>/dev/null"
        );
    }
    if (diff.empty()) {
        diff = runCommandCapture(
            "git -C " + shellQuote(file.repoRoot.string()) +
            " diff" + wsFlag + " --cached -- " + shellQuote(file.repoRelPath) + " 2>/dev/null"
        );
    }
    return diff;
}

} // namespace

LiveChangesView::LiveChangesView(std::filesystem::path workspaceRoot)
    : workspaceRoot_(std::move(workspaceRoot)) {
    if (!workspaceRoot_.empty()) {
        loadSavedSessionsFromDisk();
        captureSessionBaselineAsync();
    }
}

LiveChangesView::~LiveChangesView() {
    jobs_.cancelAll();
}

void LiveChangesView::setWorkspaceRoot(const std::filesystem::path& root) {
    workspaceRoot_ = root;
    changedFiles_.clear();
    savedSessions_.clear();
    viewingArchivedIdx_.reset();
    gitRevisions_.clear();
    viewingGitRevIdx_.reset();
    activeGitRevisionSession_.reset();
    historyMenuOpen_ = false;
    deferredSortedFiles_.clear();
    hasDeferredOrder_ = false;
    selectedFileKey_.clear();
    lastRenderedDiffKey_.clear();
    lastRenderedDiffContent_.clear();
    stopMoviePlayback();
    seenChangeMtimes_.clear();
    obsSeqByPath_.clear();
    reviewedFiles_.clear();
    followPaused_ = false;
    pausedUpdateCount_ = 0;
    initialLivePollDone_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sessionBaseline_.clear();
        sessionBaselineReady_ = false;
    }
    if (!workspaceRoot_.empty()) {
        loadSavedSessionsFromDisk();
        captureSessionBaselineAsync();
    }
}

void LiveChangesView::ensureBaselineCaptured() {
    bool ready = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready = sessionBaselineReady_;
    }
    if (!ready) {
        captureSessionBaselineAsync();
    } else {
        triggerPoll();
    }
}

void LiveChangesView::pollNow() {
    triggerPoll();
}

const std::vector<LiveChangedFile>& LiveChangesView::displayedFiles() const noexcept {
    if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
        return activeGitRevisionSession_->files;
    }
    if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
        return savedSessions_[*viewingArchivedIdx_].files;
    }
    return changedFiles_;
}

void LiveChangesView::refreshGitRevisionsAsync() {
    const auto wsRoot = workspaceRoot_;
    if (wsRoot.empty()) return;
    jobs_.launch(
        "live_changes/git_revisions",
        kitstate::LaunchStrategy::Latest,
        [this, wsRoot](std::stop_token) {
            std::vector<GitRevisionEntry> out;
            std::error_code ec;
            std::filesystem::path repo;
            if (std::filesystem::exists(wsRoot / ".git", ec)) {
                repo = wsRoot;
            } else if (std::filesystem::is_directory(wsRoot, ec)) {
                for (const auto& entry : std::filesystem::directory_iterator(wsRoot, ec)) {
                    if (!entry.is_symlink(ec) && entry.is_directory(ec) &&
                        std::filesystem::exists(entry.path() / ".git", ec)) {
                        repo = entry.path();
                        break;
                    }
                }
            }
            if (!repo.empty()) {
                const std::string logOut = runCommandCapture(
                    "git -C " + shellQuote(repo.string()) +
                    " log -n 25 --pretty=format:%h%x1f%s%x1f%cr 2>/dev/null"
                );
                std::size_t pos = 0;
                while (pos < logOut.size()) {
                    const auto nl = logOut.find('\n', pos);
                    std::string line = (nl == std::string::npos) ? logOut.substr(pos) : logOut.substr(pos, nl - pos);
                    pos = (nl == std::string::npos) ? logOut.size() : (nl + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    const auto f1 = line.find('\x1f');
                    const auto f2 = (f1 == std::string::npos) ? std::string::npos : line.find('\x1f', f1 + 1);
                    if (f1 != std::string::npos && f2 != std::string::npos) {
                        GitRevisionEntry r;
                        r.shortHash = line.substr(0, f1);
                        r.subject = line.substr(f1 + 1, f2 - f1 - 1);
                        r.relTime = line.substr(f2 + 1);
                        r.repoRoot = repo;
                        if (!r.shortHash.empty()) out.push_back(std::move(r));
                    }
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            pendingGitRevisions_ = std::move(out);
        }
    );
}

void LiveChangesView::loadGitRevisionAsync(const GitRevisionEntry& rev) {
    const auto wsRoot = workspaceRoot_;
    const bool ignWs = ignoreWhitespace_;
    jobs_.launch(
        "live_changes/git_rev_detail",
        kitstate::LaunchStrategy::Latest,
        [this, wsRoot, rev, ignWs](std::stop_token st) {
            SavedLiveSession sess;
            sess.id = rev.shortHash;
            sess.agentName = "Git";
            sess.label = rev.shortHash + " · " + rev.subject;

            // 1. Collect per-file status tags & numstat for this commit
            std::unordered_map<std::string, std::string> statusByPath;
            const std::string nsOut = runCommandCapture(
                "git -C " + shellQuote(rev.repoRoot.string()) +
                " show -m --first-parent --no-renames --name-status --format= " + shellQuote(rev.shortHash) + " 2>/dev/null"
            );
            std::size_t pos = 0;
            while (pos < nsOut.size()) {
                const auto nl = nsOut.find('\n', pos);
                std::string line = (nl == std::string::npos) ? nsOut.substr(pos) : nsOut.substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? nsOut.size() : (nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto tab = line.find('\t');
                if (tab == std::string::npos || tab == 0) continue;
                std::string tag(1, line[0]);
                std::string rel = line.substr(tab + 1);
                if (const auto tab2 = rel.find('\t'); tab2 != std::string::npos) {
                    rel = rel.substr(tab2 + 1); // rename target
                }
                statusByPath[rel] = tag;
            }

            const std::string statOut = runCommandCapture(
                "git -C " + shellQuote(rev.repoRoot.string()) +
                " show -m --first-parent --no-renames --numstat --format= " + shellQuote(rev.shortHash) + " 2>/dev/null"
            );
            std::error_code ec;
            pos = 0;
            while (pos < statOut.size() && !st.stop_requested()) {
                const auto nl = statOut.find('\n', pos);
                std::string line = (nl == std::string::npos) ? statOut.substr(pos) : statOut.substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? statOut.size() : (nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto t1 = line.find('\t');
                const auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
                if (t1 == std::string::npos || t2 == std::string::npos) continue;
                const std::string aStr = line.substr(0, t1);
                const std::string rStr = line.substr(t1 + 1, t2 - t1 - 1);
                const std::string rel = line.substr(t2 + 1);
                if (rel.empty()) continue;

                std::size_t addC = 0, remC = 0;
                if (aStr != "-") { try { addC = std::stoull(aStr); } catch (...) {} }
                if (rStr != "-") { try { remC = std::stoull(rStr); } catch (...) {} }

                const auto full = rev.repoRoot / rel;
                const auto relWs = std::filesystem::relative(full, wsRoot, ec);
                const std::string display = (!ec && !relWs.empty()) ? relWs.generic_string() : rel;
                const std::string tag = statusByPath.count(rel) ? statusByPath[rel] : "M";

                LiveChangedFile f;
                f.statusTag = tag;
                f.displayPath = display;
                f.repoRoot = rev.repoRoot;
                f.repoRelPath = rel;
                f.fullPath = full;
                f.addedLines = addC;
                f.removedLines = remC;
                sess.totalAdded += addC;
                sess.totalRemoved += remC;

                if (sess.files.size() < 40) {
                    const std::string wsFlag = ignWs ? " -w" : "";
                    std::string diffTxt = runCommandCapture(
                        "git -C " + shellQuote(rev.repoRoot.string()) +
                        " show -m --first-parent --no-renames" + wsFlag + " --format= " + shellQuote(rev.shortHash) +
                        " -- " + shellQuote(rel) + " 2>/dev/null"
                    );
                    if (aStr == "-" && rStr == "-") {
                        diffTxt = "Binary file changed in " + rev.shortHash + " — preview skipped.\n";
                    }
                    sess.diffsByPath[display] = std::move(diffTxt);
                }
                sess.files.push_back(std::move(f));
            }

            std::lock_guard<std::mutex> lock(mutex_);
            pendingGitRevisionSession_ = std::move(sess);
        }
    );
}

void LiveChangesView::selectGitRevision(std::optional<std::size_t> idx) {
    historyMenuOpen_ = false;
    stopMoviePlayback();
    if (!idx.has_value() || *idx >= gitRevisions_.size()) {
        viewingGitRevIdx_.reset();
        activeGitRevisionSession_.reset();
        lastRenderedDiffKey_.clear();
        lastRenderedDiffContent_.clear();
        if (!changedFiles_.empty()) {
            selectedFileKey_ = changedFiles_.front().displayPath;
        } else {
            selectedFileKey_.clear();
            emitLivePreview("__empty__", "Live Diff", "Working tree is clean", "", false);
        }
        triggerPoll();
        return;
    }

    viewingGitRevIdx_ = *idx;
    activeGitRevisionSession_.reset();
    filesScrollY_.jumpTo(0.0f);
    transientNotice_ = "Loading " + gitRevisions_[*idx].shortHash + "...";
    transientNoticeTime_ = std::chrono::steady_clock::now();
    loadGitRevisionAsync(gitRevisions_[*idx]);
}

void LiveChangesView::saveSessionToDisk(const SavedLiveSession& session) const {
    if (workspaceRoot_.empty() || session.id.empty()) return;
    if (const char* drv = std::getenv("SDL_VIDEODRIVER"); drv && std::strcmp(drv, "dummy") == 0) {
        return;
    }
    std::error_code ec;
    const auto histDir = workspaceRoot_ / ".codeblast" / "history";
    std::filesystem::create_directories(histDir, ec);
    if (ec) return;

    const auto filePath = histDir / (session.id + ".cbhist");
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out) return;

    auto cleanLine = [](std::string s) {
        std::replace(s.begin(), s.end(), '\n', ' ');
        std::replace(s.begin(), s.end(), '\r', ' ');
        return s;
    };

    out << "CBHIST 1\n";
    out << "LABEL " << cleanLine(session.label) << "\n";
    out << "AGENT " << cleanLine(session.agentName) << "\n";
    out << "TOTAL " << session.totalAdded << " " << session.totalRemoved << "\n";
    for (const auto& f : session.files) {
        const auto dit = session.diffsByPath.find(f.displayPath);
        const std::string diffTxt = (dit != session.diffsByPath.end()) ? dit->second : std::string {};
        out << "FILE " << f.statusTag << " " << f.addedLines << " " << f.removedLines << " "
            << diffTxt.size() << " " << cleanLine(f.displayPath) << "\n";
        if (!diffTxt.empty()) {
            out.write(diffTxt.data(), static_cast<std::streamsize>(diffTxt.size()));
            out << "\n";
        }
    }
}

void LiveChangesView::loadSavedSessionsFromDisk() {
    savedSessions_.clear();
    if (workspaceRoot_.empty()) return;
    if (const char* drv = std::getenv("SDL_VIDEODRIVER"); drv && std::strcmp(drv, "dummy") == 0) {
        return;
    }
    std::error_code ec;
    const auto histDir = workspaceRoot_ / ".codeblast" / "history";
    if (!std::filesystem::is_directory(histDir, ec)) return;

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(histDir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".cbhist") {
            files.push_back(entry.path());
        }
    }
    // Filenames contain zero-padded timestamp -> reverse lexicographical = newest first
    std::sort(files.begin(), files.end(), std::greater<std::filesystem::path>());
    if (files.size() > 30) files.resize(30);

    for (const auto& p : files) {
        std::ifstream in(p, std::ios::binary);
        if (!in) continue;
        std::string hdr;
        if (!std::getline(in, hdr) || hdr.rfind("CBHIST ", 0) != 0) continue;

        SavedLiveSession s;
        s.id = p.stem().string();
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("LABEL ", 0) == 0) {
                s.label = line.substr(6);
            } else if (line.rfind("AGENT ", 0) == 0) {
                s.agentName = line.substr(6);
            } else if (line.rfind("TOTAL ", 0) == 0) {
                std::istringstream iss(line.substr(6));
                iss >> s.totalAdded >> s.totalRemoved;
            } else if (line.rfind("FILE ", 0) == 0) {
                std::istringstream iss(line.substr(5));
                std::string tag;
                std::size_t addC = 0, remC = 0, diffBytes = 0;
                iss >> tag >> addC >> remC >> diffBytes;
                std::string relPath;
                std::getline(iss, relPath);
                if (!relPath.empty() && relPath.front() == ' ') relPath.erase(relPath.begin());
                if (relPath.empty()) continue;

                std::string diffTxt;
                if (diffBytes > 0 && diffBytes <= 2 * 1024 * 1024) {
                    diffTxt.resize(diffBytes);
                    in.read(diffTxt.data(), static_cast<std::streamsize>(diffBytes));
                    // Consume trailing newline
                    if (in.peek() == '\n') in.get();
                }

                LiveChangedFile f;
                f.statusTag = std::move(tag);
                f.displayPath = relPath;
                f.repoRelPath = relPath;
                f.fullPath = workspaceRoot_ / relPath;
                f.addedLines = addC;
                f.removedLines = remC;
                s.files.push_back(std::move(f));
                s.diffsByPath[relPath] = std::move(diffTxt);
            }
        }
        if (!s.files.empty()) {
            if (s.label.empty()) s.label = s.id;
            savedSessions_.push_back(std::move(s));
        }
    }
    sessionCounter_ = savedSessions_.size() + 1;
}

void LiveChangesView::clearSavedHistory() {
    savedSessions_.clear();
    historyMenuOpen_ = false;
    sessionCounter_ = 1;
    if (viewingArchivedIdx_.has_value()) {
        selectArchivedSession(std::nullopt);
    }
    if (!workspaceRoot_.empty()) {
        if (const char* drv = std::getenv("SDL_VIDEODRIVER"); !drv || std::strcmp(drv, "dummy") != 0) {
            std::error_code ec;
            const auto histDir = workspaceRoot_ / ".codeblast" / "history";
            if (std::filesystem::is_directory(histDir, ec)) {
                for (const auto& entry : std::filesystem::directory_iterator(histDir, ec)) {
                    if (entry.is_regular_file(ec) && entry.path().extension() == ".cbhist") {
                        std::filesystem::remove(entry.path(), ec);
                    }
                }
            }
        }
    }
    transientNotice_ = "Cleared history";
    transientNoticeTime_ = std::chrono::steady_clock::now();
}

void LiveChangesView::archiveCurrentSessionIfNonEmpty(const std::string& fallbackAgent) {
    if (mode_ != Mode::Session || changedFiles_.empty()) return;

    SavedLiveSession arch;
    arch.agentName = currentSessionAgent_.empty() ? fallbackAgent : currentSessionAgent_;
    const std::time_t nowT = std::time(nullptr);
    char timeBuf[16] {};
    char idStamp[32] {};
    if (const std::tm* lt = std::localtime(&nowT)) {
        std::strftime(timeBuf, sizeof(timeBuf), "%H:%M", lt);
        std::strftime(idStamp, sizeof(idStamp), "%Y%m%d_%H%M%S", lt);
    }
    const std::size_t num = sessionCounter_++;
    arch.id = std::string("session_") + (idStamp[0] ? idStamp : "00000000_000000") + "_" + std::to_string(num);
    arch.label = "#" + std::to_string(num) + " · " + arch.agentName +
        (timeBuf[0] ? (std::string(" · ") + timeBuf) : std::string {});
    arch.files = changedFiles_;

    std::unordered_map<std::string, SessionBaselineEntry> baseCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        baseCopy = sessionBaseline_;
    }

    const std::size_t cap = std::min<std::size_t>(arch.files.size(), 40);
    for (std::size_t i = 0; i < cap; ++i) {
        const auto& f = arch.files[i];
        arch.totalAdded += f.addedLines;
        arch.totalRemoved += f.removedLines;
        if (f.displayPath == lastRenderedDiffKey_ && !lastRenderedDiffContent_.empty()) {
            arch.diffsByPath[f.displayPath] = lastRenderedDiffContent_;
            continue;
        }
        const auto bit = baseCopy.find(f.displayPath);
        const std::string oldTxt = (bit != baseCopy.end() && bit->second.contentLoaded)
            ? bit->second.content : std::string {};
        if (f.statusTag == "D") {
            arch.diffsByPath[f.displayPath] = formatSyntheticDiff(f.displayPath, oldTxt, {}, ignoreWhitespace_);
        } else {
            const auto rd = readTextFileGuarded(f.fullPath);
            if (rd.isBinary) {
                arch.diffsByPath[f.displayPath] = "Binary file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
            } else if (rd.isOversized) {
                arch.diffsByPath[f.displayPath] = "Large file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
            } else if (rd.isMinified) {
                arch.diffsByPath[f.displayPath] = "Minified file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
            } else {
                arch.diffsByPath[f.displayPath] = formatSyntheticDiff(f.displayPath, oldTxt, rd.text, ignoreWhitespace_, false, rd.hasCrlf);
            }
        }
    }

    saveSessionToDisk(arch);
    savedSessions_.insert(savedSessions_.begin(), std::move(arch));
    if (savedSessions_.size() > 30) {
        savedSessions_.resize(30);
    }
    if (viewingArchivedIdx_.has_value()) {
        *viewingArchivedIdx_ += 1;
        if (*viewingArchivedIdx_ >= savedSessions_.size()) {
            viewingArchivedIdx_.reset();
        }
    }
}

void LiveChangesView::emitLivePreview(
    const std::string& fileKey,
    const std::string& title,
    const std::string& subtitle,
    const std::string& diffContent,
    bool activateTab
) {
    lastRenderedDiffKey_ = fileKey;
    lastRenderedDiffContent_ = diffContent;
    if (listOnlyMode_) {
        if (onLivePreview_) {
            onLivePreview_(fileKey, title, subtitle, diffContent, activateTab);
        }
    } else {
        diffView_.setDiff(title, subtitle, diffContent);
    }
}

void LiveChangesView::selectArchivedSession(std::optional<std::size_t> idx) {
    historyMenuOpen_ = false;
    stopMoviePlayback();
    if (!idx.has_value() || *idx >= savedSessions_.size()) {
        viewingArchivedIdx_.reset();
        lastRenderedDiffKey_.clear();
        lastRenderedDiffContent_.clear();
        if (!changedFiles_.empty()) {
            selectedFileKey_ = changedFiles_.front().displayPath;
        } else {
            selectedFileKey_.clear();
            emitLivePreview("__empty__", "Live Diff", "Working tree is clean", "", false);
        }
        triggerPoll();
        return;
    }

    viewingArchivedIdx_ = *idx;
    const auto& s = savedSessions_[*idx];
    filesScrollY_.jumpTo(0.0f);
    if (!s.files.empty()) {
        selectedFileKey_ = s.files.front().displayPath;
        const auto dit = s.diffsByPath.find(selectedFileKey_);
        const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
        emitLivePreview(selectedFileKey_, selectedFileKey_, "Archived: " + s.label, diffTxt, true);
    } else {
        selectedFileKey_.clear();
        emitLivePreview("__empty__", s.label, "No recorded files", "", false);
    }
}

void LiveChangesView::beginNewAiTurn(const std::string& agentName) {
    if (mode_ != Mode::Session) return;
    const bool hadChanges = !changedFiles_.empty();
    if (hadChanges) {
        archiveCurrentSessionIfNonEmpty(agentName);
    }
    currentSessionAgent_ = agentName.empty() ? "AI" : agentName;
    if (hadChanges) {
        if (!viewingArchivedIdx_.has_value()) {
            stopMoviePlayback();
            lastRenderedDiffKey_.clear();
            lastRenderedDiffContent_.clear();
            selectedFileKey_.clear();
            diffView_.setDiff("Live Diff", "Watching " + currentSessionAgent_ + "...", "");
        }
        changedFiles_.clear();
        deferredSortedFiles_.clear();
        hasDeferredOrder_ = false;
        seenChangeMtimes_.clear();
        obsSeqByPath_.clear();
        reviewedFiles_.clear();
        followPaused_ = false;
        pausedUpdateCount_ = 0;
        initialLivePollDone_ = false;
        transientNotice_ = "Archived previous · Watching " + currentSessionAgent_;
        transientNoticeTime_ = std::chrono::steady_clock::now();
        captureSessionBaselineAsync();
    }
}

void LiveChangesView::onAiTurnFinished(const std::string& agentName) {
    (void)agentName;
    triggerPoll();
}

void LiveChangesView::setMovieConfig(float linesPerSec, float minFileSec, bool animateEdits) noexcept {
    movieLinesPerSec_ = std::clamp(linesPerSec, 1.0f, 30.0f);
    movieMinFileSec_ = std::clamp(minFileSec, 0.5f, 10.0f);
    movieAnimateEdits_ = animateEdits;
    if (!movieAnimateEdits_) {
        diffView_.setMovieAnimation(false, 0.0f, movieLinesPerSec_);
    }
}

void LiveChangesView::captureSessionBaselineAsync() {
    const auto wsRoot = workspaceRoot_;
    if (wsRoot.empty()) return;
    jobs_.launch(
        "live_changes/session_baseline",
        kitstate::LaunchStrategy::Latest,
        [this, wsRoot](std::stop_token st) {
            std::unordered_map<std::string, SessionBaselineEntry> snap;
            std::error_code ec;
            if (std::filesystem::is_directory(wsRoot, ec)) {
                std::filesystem::recursive_directory_iterator it(
                    wsRoot, std::filesystem::directory_options::skip_permission_denied, ec
                );
                std::filesystem::recursive_directory_iterator end;
                std::size_t scanned = 0;
                for (; !ec && it != end && scanned < 2500 && !st.stop_requested(); it.increment(ec)) {
                    // Guard against symlink loops
                    if (it->is_symlink(ec)) {
                        it.disable_recursion_pending();
                        continue;
                    }
                    if (it->is_directory(ec)) {
                        if (isSkippedSessionDir(it->path().filename().string())) {
                            it.disable_recursion_pending();
                        }
                        continue;
                    }
                    if (!it->is_regular_file(ec)) continue;
                    const auto relWs = std::filesystem::relative(it->path(), wsRoot, ec);
                    if (ec || relWs.empty()) continue;
                    const auto mt = it->last_write_time(ec);
                    const auto sz = it->file_size(ec);
                    if (ec) continue;
                    ++scanned;

                    SessionBaselineEntry entry;
                    entry.mtime = mt;
                    entry.size = sz;
                    if (!isLikelyBinaryExtension(it->path()) && sz <= 256 * 1024 && scanned <= 600) {
                        const auto rd = readTextFileGuarded(it->path());
                        if (!rd.isBinary && !rd.isMinified && !rd.isOversized) {
                            entry.content = rd.text;
                            entry.contentLoaded = true;
                        }
                    }
                    snap.emplace(relWs.generic_string(), std::move(entry));
                }
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                sessionBaseline_ = std::move(snap);
                sessionBaselineReady_ = true;
            }
            triggerPoll();
        }
    );
}

void LiveChangesView::triggerPoll() {
    lastPollTime_ = std::chrono::steady_clock::now();
    const auto wsRoot = workspaceRoot_;
    const std::string wantKey = selectedFileKey_;
    const Mode mode = mode_;
    const bool pinSelected = !autoSelectLatest_ || followPaused_ || moviePlaying_;
    const bool srcOnly = sourceOnlyFilter_;
    const bool ignWs = ignoreWhitespace_;
    jobs_.launch(
        "live_changes/poll",
        kitstate::LaunchStrategy::Latest,
        [this, wsRoot, wantKey, mode, pinSelected, srcOnly, ignWs](std::stop_token st) {
            PendingSnapshot snap;
            if (mode == Mode::Git) {
                snap.files = collectGitChangedFiles(wsRoot, srcOnly);
                if (!snap.files.empty()) {
                    const LiveChangedFile* chosen = &snap.files.front();
                    if (pinSelected && !wantKey.empty()) {
                        for (const auto& f : snap.files) {
                            if (f.displayPath == wantKey) { chosen = &f; break; }
                        }
                    }
                    snap.diffFileKey = chosen->displayPath;
                    snap.diffTitle = chosen->displayPath;
                    snap.diffSubtitle = "Baseline: Git HEAD (" + chosen->statusTag + ")";
                    snap.diffContent = buildGitFileDiff(*chosen, ignWs);
                }
            } else {
                std::unordered_map<std::string, SessionBaselineEntry> baseCopy;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    baseCopy = sessionBaseline_;
                }

                struct TimedChange {
                    std::filesystem::file_time_type mtime;
                    LiveChangedFile entry;
                };
                std::vector<TimedChange> changes;
                std::unordered_set<std::string> seenKeys;
                std::error_code ec;
                if (std::filesystem::is_directory(wsRoot, ec)) {
                    std::filesystem::recursive_directory_iterator it(
                        wsRoot, std::filesystem::directory_options::skip_permission_denied, ec
                    );
                    std::filesystem::recursive_directory_iterator end;
                    std::size_t scanned = 0;
                    for (; !ec && it != end && scanned < 2500 && !st.stop_requested(); it.increment(ec)) {
                        if (it->is_symlink(ec)) {
                            it.disable_recursion_pending();
                            continue;
                        }
                        if (it->is_directory(ec)) {
                            if (isSkippedSessionDir(it->path().filename().string())) {
                                it.disable_recursion_pending();
                            }
                            continue;
                        }
                        if (!it->is_regular_file(ec)) continue;
                        if (srcOnly && isArtifactOrTempFile(it->path())) continue;
                        const auto relWs = std::filesystem::relative(it->path(), wsRoot, ec);
                        if (ec || relWs.empty()) continue;
                        const std::string key = relWs.generic_string();
                        seenKeys.insert(key);
                        ++scanned;

                        const auto mt = it->last_write_time(ec);
                        const auto sz = it->file_size(ec);
                        if (ec) continue;

                        const auto bit = baseCopy.find(key);
                        if (bit == baseCopy.end()) {
                            changes.push_back({ mt, LiveChangedFile { "A", key, {}, key, it->path(), mt, 0, 0, 0, false } });
                        } else if (bit->second.mtime != mt || bit->second.size != sz) {
                            // Torn-read guard: skip transient 0-byte truncation of a previously non-empty file
                            if (sz == 0 && bit->second.size > 0) continue;
                            changes.push_back({ mt, LiveChangedFile { "M", key, {}, key, it->path(), mt, 0, 0, 0, false } });
                        }
                    }
                }
                for (const auto& [key, entry] : baseCopy) {
                    if (seenKeys.count(key) == 0) {
                        if (srcOnly && isArtifactOrTempFile(wsRoot / key)) continue;
                        changes.push_back({ entry.mtime, LiveChangedFile { "D", key, {}, key, wsRoot / key, entry.mtime, 0, 0, 0, false } });
                    }
                }

                std::sort(changes.begin(), changes.end(), [](const TimedChange& a, const TimedChange& b) {
                    if (a.mtime != b.mtime) return a.mtime > b.mtime;
                    return a.entry.displayPath < b.entry.displayPath;
                });

                // Compute compact +N/-M stats for up to the top 40 changed files
                snap.files.reserve(changes.size());
                for (std::size_t idx = 0; idx < changes.size(); ++idx) {
                    auto f = std::move(changes[idx].entry);
                    if (idx < 40) {
                        const auto bit = baseCopy.find(f.displayPath);
                        const std::string oldTxt = (bit != baseCopy.end() && bit->second.contentLoaded)
                            ? bit->second.content : std::string {};
                        if (f.statusTag == "D") {
                            f.removedLines = static_cast<std::size_t>(std::count(oldTxt.begin(), oldTxt.end(), '\n'));
                        } else {
                            const auto rd = readTextFileGuarded(f.fullPath);
                            if (!rd.isBinary && !rd.isMinified && !rd.isOversized) {
                                const auto d = formatSyntheticDiff(f.displayPath, oldTxt, rd.text, ignWs);
                                const auto [aC, rC] = countDiffDelta(d);
                                f.addedLines = aC;
                                f.removedLines = rC;
                            }
                        }
                    }
                    snap.files.push_back(std::move(f));
                }

                if (!snap.files.empty()) {
                    const LiveChangedFile* chosen = &snap.files.front();
                    if (pinSelected && !wantKey.empty()) {
                        for (const auto& f : snap.files) {
                            if (f.displayPath == wantKey) { chosen = &f; break; }
                        }
                    }
                    snap.diffFileKey = chosen->displayPath;
                    snap.diffTitle = chosen->displayPath;
                    snap.diffSubtitle = "Baseline: Session (" + chosen->statusTag + ")";
                    const auto bit = baseCopy.find(chosen->displayPath);
                    const std::string oldTxt = (bit != baseCopy.end() && bit->second.contentLoaded)
                        ? bit->second.content : std::string {};
                    if (chosen->statusTag == "D") {
                        snap.diffContent = formatSyntheticDiff(chosen->displayPath, oldTxt, {}, ignWs);
                    } else {
                        const auto rd = readTextFileGuarded(chosen->fullPath);
                        if (rd.isBinary) {
                            snap.diffContent = "Binary file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
                        } else if (rd.isOversized) {
                            snap.diffContent = "Large file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped to keep UI fast.\n";
                        } else if (rd.isMinified) {
                            snap.diffContent = "Minified / single-line file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n";
                        } else {
                            snap.diffContent = formatSyntheticDiff(chosen->displayPath, oldTxt, rd.text, ignWs, false, rd.hasCrlf);
                        }
                    }
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            pending_ = std::move(snap);
        }
    );
}

void LiveChangesView::applyPendingSnapshot() {
    std::optional<PendingSnapshot> snap;
    std::optional<std::vector<GitRevisionEntry>> gitRevs;
    std::optional<SavedLiveSession> gitRevSess;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.has_value()) {
            snap = std::move(pending_);
            pending_.reset();
        }
        if (pendingGitRevisions_.has_value()) {
            gitRevs = std::move(pendingGitRevisions_);
            pendingGitRevisions_.reset();
        }
        if (pendingGitRevisionSession_.has_value()) {
            gitRevSess = std::move(pendingGitRevisionSession_);
            pendingGitRevisionSession_.reset();
        }
    }
    if (gitRevs.has_value()) {
        gitRevisions_ = std::move(*gitRevs);
    }
    if (gitRevSess.has_value() && mode_ == Mode::Git && viewingGitRevIdx_.has_value()) {
        activeGitRevisionSession_ = std::move(*gitRevSess);
        transientNotice_.clear();
        if (!activeGitRevisionSession_->files.empty()) {
            selectedFileKey_ = activeGitRevisionSession_->files.front().displayPath;
            const auto dit = activeGitRevisionSession_->diffsByPath.find(selectedFileKey_);
            const std::string diffTxt = (dit != activeGitRevisionSession_->diffsByPath.end()) ? dit->second : std::string {};
            emitLivePreview(selectedFileKey_, selectedFileKey_, "Revision " + activeGitRevisionSession_->label, diffTxt, true);
        } else {
            selectedFileKey_.clear();
            emitLivePreview("__empty__", activeGitRevisionSession_->label, "No file changes in revision", "", false);
        }
    }
    if (!snap.has_value()) return;

    const bool viewingSnapshot = viewingArchivedIdx_.has_value() || viewingGitRevIdx_.has_value();
    auto incomingFiles = std::move(snap->files);
    if (incomingFiles.empty()) {
        changedFiles_.clear();
        deferredSortedFiles_.clear();
        hasDeferredOrder_ = false;
        seenChangeMtimes_.clear();
        obsSeqByPath_.clear();
        reviewedFiles_.clear();
        initialLivePollDone_ = true;
        if (!viewingSnapshot) {
            selectedFileKey_.clear();
            stopMoviePlayback();
            if (lastRenderedDiffKey_ != "__empty__") {
                lastRenderedDiffKey_ = "__empty__";
                lastRenderedDiffContent_.clear();
                diffView_.setDiff("Live Diff", "Working tree is clean", "");
            }
        }
        return;
    }

    // Assign monotonic observation sequence numbers & detect freshly changed files
    std::vector<LiveChangedFile> freshChanges;
    if (!initialLivePollDone_) {
        for (auto& f : incomingFiles) {
            seenChangeMtimes_[f.displayPath] = f.mtime;
            obsSeqByPath_[f.displayPath] = nextObsSeq_++;
            f.obsSeq = obsSeqByPath_[f.displayPath];
        }
        initialLivePollDone_ = true;
    } else {
        for (auto& f : incomingFiles) {
            const auto it = seenChangeMtimes_.find(f.displayPath);
            if (it == seenChangeMtimes_.end() || f.mtime > it->second) {
                seenChangeMtimes_[f.displayPath] = f.mtime;
                obsSeqByPath_[f.displayPath] = nextObsSeq_++;
                reviewedFiles_.erase(f.displayPath); // Clear reviewed mark when modified again!
                f.obsSeq = obsSeqByPath_[f.displayPath];
                freshChanges.push_back(f);
            } else {
                f.obsSeq = obsSeqByPath_[f.displayPath];
            }
        }
    }

    // Deterministic sort: mtime descending, then monotonic observation sequence descending
    std::sort(incomingFiles.begin(), incomingFiles.end(), [](const LiveChangedFile& a, const LiveChangedFile& b) {
        if (a.mtime != b.mtime) return a.mtime > b.mtime;
        if (a.obsSeq != b.obsSeq) return a.obsSeq > b.obsSeq;
        return a.displayPath < b.displayPath;
    });

    // Freeze row reordering while cursor hovers over the list so rows never jump under your mouse!
    if (listHovered_ && !changedFiles_.empty()) {
        std::unordered_map<std::string, LiveChangedFile> byPath;
        byPath.reserve(incomingFiles.size());
        for (const auto& f : incomingFiles) byPath[f.displayPath] = f;
        for (auto& cur : changedFiles_) {
            if (const auto it = byPath.find(cur.displayPath); it != byPath.end()) {
                const bool changed = (it->second.mtime != cur.mtime || it->second.addedLines != cur.addedLines || it->second.removedLines != cur.removedLines);
                cur.statusTag = it->second.statusTag;
                cur.mtime = it->second.mtime;
                cur.obsSeq = it->second.obsSeq;
                cur.addedLines = it->second.addedLines;
                cur.removedLines = it->second.removedLines;
                if (changed) cur.updatedWhileFrozen = true;
            }
        }
        deferredSortedFiles_ = std::move(incomingFiles);
        hasDeferredOrder_ = true;
    } else {
        changedFiles_ = std::move(incomingFiles);
        deferredSortedFiles_.clear();
        hasDeferredOrder_ = false;
    }

    if (!viewingSnapshot && !freshChanges.empty()) {
        if (followPaused_ || !autoSelectLatest_) {
            pausedUpdateCount_ += freshChanges.size();
        } else if (!movieIsReplay_) {
            std::sort(freshChanges.begin(), freshChanges.end(), [](const LiveChangedFile& a, const LiveChangedFile& b) {
                if (a.mtime != b.mtime) return a.mtime < b.mtime;
                return a.obsSeq < b.obsSeq;
            });
            std::size_t enqueued = 0;
            for (const auto& f : freshChanges) {
                const bool alreadyPending = moviePlaying_ &&
                    std::find(moviePlaylist_.begin() + static_cast<std::ptrdiff_t>(moviePlaylistIdx_),
                              moviePlaylist_.end(), f.displayPath) != moviePlaylist_.end();
                if (!alreadyPending) {
                    moviePlaylist_.push_back(f.displayPath);
                    ++enqueued;
                }
            }
            if (enqueued > 0 && !moviePlaying_) {
                moviePlaying_ = true;
                movieIsReplay_ = false;
                showMoviePlaylistIndex(0);
                return;
            }
        }
    }

    if (!viewingArchivedIdx_.has_value() && !viewingGitRevIdx_.has_value() && (!moviePlaying_ || snap->diffFileKey == selectedFileKey_)) {
        const bool fileChanged = (snap->diffFileKey != lastRenderedDiffKey_);
        selectedFileKey_ = snap->diffFileKey;
        if (fileChanged || snap->diffContent != lastRenderedDiffContent_) {
            emitLivePreview(snap->diffFileKey, snap->diffTitle, snap->diffSubtitle, snap->diffContent, moviePlaying_);
            if (moviePlaying_ && fileChanged) {
                movieSlideStart_ = std::chrono::steady_clock::now();
                movieProgress_ = 0.0f;
            }
        }
    }
}

void LiveChangesView::openDiffForFile(const LiveChangedFile& f) {
    if (!onOpenDiff_) return;
    std::string diffTxt;
    std::string subtitle;
    if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
        const auto& s = *activeGitRevisionSession_;
        if (const auto dit = s.diffsByPath.find(f.displayPath); dit != s.diffsByPath.end()) {
            diffTxt = dit->second;
        }
        subtitle = "Revision " + s.label;
    } else if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
        const auto& s = savedSessions_[*viewingArchivedIdx_];
        if (const auto dit = s.diffsByPath.find(f.displayPath); dit != s.diffsByPath.end()) {
            diffTxt = dit->second;
        }
        subtitle = "Archived: " + s.label;
    } else if (f.displayPath == lastRenderedDiffKey_ && !lastRenderedDiffContent_.empty()) {
        diffTxt = lastRenderedDiffContent_;
        subtitle = (mode_ == Mode::Git)
            ? ("Git diff HEAD (" + f.statusTag + ")")
            : ("Session live diff (" + f.statusTag + ")");
    } else if (mode_ == Mode::Git) {
        diffTxt = buildGitFileDiff(f, ignoreWhitespace_);
        subtitle = "Git diff HEAD (" + f.statusTag + ")";
    } else {
        std::string oldTxt;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto bit = sessionBaseline_.find(f.displayPath);
            if (bit != sessionBaseline_.end() && bit->second.contentLoaded) {
                oldTxt = bit->second.content;
            }
        }
        const auto rd = (f.statusTag == "D") ? ReadFileResult {} : readTextFileGuarded(f.fullPath);
        diffTxt = formatSyntheticDiff(f.displayPath, oldTxt, rd.text, ignoreWhitespace_);
        subtitle = "Session live diff (" + f.statusTag + ")";
    }
    onOpenDiff_(f.displayPath, f.displayPath, subtitle, diffTxt);
}

void LiveChangesView::revertSelectedFile() {
    if (selectedFileKey_.empty()) return;
    const LiveChangedFile* target = nullptr;
    for (const auto& f : changedFiles_) {
        if (f.displayPath == selectedFileKey_) { target = &f; break; }
    }
    if (!target) return;

    std::error_code ec;
    if (mode_ == Mode::Git) {
        if (target->statusTag == "?") {
            std::filesystem::remove(target->fullPath, ec);
        } else {
            (void)runCommandCapture(
                "git -C " + shellQuote(target->repoRoot.string()) +
                " checkout HEAD -- " + shellQuote(target->repoRelPath) + " 2>/dev/null"
            );
        }
    } else {
        std::optional<SessionBaselineEntry> base;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = sessionBaseline_.find(target->displayPath);
            if (it != sessionBaseline_.end()) base = it->second;
        }
        if (!base.has_value()) {
            // File was newly created during this session -> remove it
            std::filesystem::remove(target->fullPath, ec);
        } else if (base->contentLoaded) {
            if (target->fullPath.has_parent_path()) {
                std::filesystem::create_directories(target->fullPath.parent_path(), ec);
            }
            std::ofstream out(target->fullPath, std::ios::binary | std::ios::trunc);
            out << base->content;
            out.close();
            std::filesystem::last_write_time(target->fullPath, base->mtime, ec);
        }
    }
    revertConfirmKey_.clear();
    transientNotice_ = "Reverted " + std::filesystem::path(selectedFileKey_).filename().string();
    transientNoticeTime_ = std::chrono::steady_clock::now();
    lastRenderedDiffKey_.clear();
    lastRenderedDiffContent_.clear();
    triggerPoll();
}

void LiveChangesView::copySelectedPathToClipboard() {
    if (selectedFileKey_.empty()) return;
#if defined(__APPLE__)
    if (FILE* pipe = ::popen("pbcopy", "w")) {
        std::fwrite(selectedFileKey_.data(), 1, selectedFileKey_.size(), pipe);
        ::pclose(pipe);
    }
#endif
    transientNotice_ = "Copied path";
    transientNoticeTime_ = std::chrono::steady_clock::now();
}

float LiveChangesView::activeLinesPerSec() const noexcept {
    switch (moviePacingIndex_) {
        case 0: return movieLinesPerSec_;
        case 1: return 3.0f;
        case 2: return 8.0f;
        case 3: return 12.0f;
        default: return movieLinesPerSec_;
    }
}

float LiveChangesView::currentMovieSlideDurationSec() const noexcept {
    switch (moviePacingIndex_) {
        case 0:
        case 1:
        case 2:
        case 3:
            return activeDiffView().estimateMovieDuration(activeLinesPerSec(), movieMinFileSec_);
        case 4: return std::max(movieMinFileSec_, 3.0f);
        case 5: return std::max(movieMinFileSec_, 5.0f);
        case 6: return 0.0f; // Manual
        default: return activeDiffView().estimateMovieDuration(movieLinesPerSec_, movieMinFileSec_);
    }
}

std::string LiveChangesView::movieDurationLabel() const {
    auto fmtLps = [](float v) {
        return std::to_string(static_cast<int>(std::lround(v))) + " l/s";
    };
    switch (moviePacingIndex_) {
        case 0: return fmtLps(movieLinesPerSec_);
        case 1: return "3 l/s";
        case 2: return "8 l/s";
        case 3: return "12 l/s";
        case 4: return "3s";
        case 5: return "5s";
        case 6: return "Manual";
        default: return fmtLps(movieLinesPerSec_);
    }
}

void LiveChangesView::stopMoviePlayback() {
    moviePlaying_ = false;
    movieIsReplay_ = false;
    moviePlaylist_.clear();
    moviePlaylistIdx_ = 0;
    movieProgress_ = 0.0f;
    activeDiffView().setMovieAnimation(false, 0.0f, activeLinesPerSec());
}

void LiveChangesView::startSessionReplay() {
    const auto& files = displayedFiles();
    if (files.empty()) return;
    followPaused_ = false;
    pausedUpdateCount_ = 0;
    moviePlaylist_.clear();
    for (auto it = files.rbegin(); it != files.rend(); ++it) {
        moviePlaylist_.push_back(it->displayPath);
    }
    moviePlaying_ = true;
    movieIsReplay_ = true;
    showMoviePlaylistIndex(0);
}

void LiveChangesView::showMoviePlaylistIndex(std::size_t idx) {
    if (idx >= moviePlaylist_.size()) {
        stopMoviePlayback();
        return;
    }
    moviePlaylistIdx_ = idx;
    const std::string& key = moviePlaylist_[idx];
    const auto& files = displayedFiles();
    std::optional<std::size_t> foundIdx;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i].displayPath == key) {
            foundIdx = i;
            break;
        }
    }
    if (!foundIdx.has_value()) {
        if (idx + 1 < moviePlaylist_.size()) {
            showMoviePlaylistIndex(idx + 1);
        } else {
            stopMoviePlayback();
        }
        return;
    }

    selectedFileKey_ = key;
    movieSlideStart_ = std::chrono::steady_clock::now();
    movieProgress_ = 0.0f;

    const float rowH = 26.0f;
    const float maxListScroll = std::max(0.0f, static_cast<float>(files.size()) * rowH - listRect_.h + 8.0f);
    const float rowTop = static_cast<float>(*foundIdx) * rowH;
    const float rowBot = rowTop + rowH + 8.0f;
    const float curScroll = filesScrollY_.offset();
    if (listRect_.h > 0.0f) {
        if (rowTop < curScroll) filesScrollY_.jumpTo(rowTop, maxListScroll);
        else if (rowBot > curScroll + listRect_.h) filesScrollY_.jumpTo(rowBot - listRect_.h, maxListScroll);
    }

    if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
        const auto& s = *activeGitRevisionSession_;
        const auto dit = s.diffsByPath.find(key);
        const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
        emitLivePreview(key, key, "Revision " + s.label, diffTxt, true);
    } else if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
        const auto& s = savedSessions_[*viewingArchivedIdx_];
        const auto dit = s.diffsByPath.find(key);
        const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
        emitLivePreview(key, key, "Archived: " + s.label, diffTxt, true);
    } else {
        triggerPoll();
    }
}

void LiveChangesView::advanceMovieSlide() {
    if (moviePlaylistIdx_ + 1 < moviePlaylist_.size()) {
        showMoviePlaylistIndex(moviePlaylistIdx_ + 1);
    } else {
        stopMoviePlayback();
    }
}

void LiveChangesView::stepPrevMovieSlide() {
    if (moviePlaylist_.empty()) return;
    if (moviePlaylistIdx_ > 0) {
        showMoviePlaylistIndex(moviePlaylistIdx_ - 1);
    } else {
        showMoviePlaylistIndex(0);
    }
}

kit2d::SystemCursor LiveChangesView::desiredCursor() const noexcept {
    if (!showDiff_) return kit2d::SystemCursor::Default;
    if (draggingSplit_ || hoverSplit_) {
        return (lastLayout_ == Layout::SideBySide)
            ? kit2d::SystemCursor::ResizeHorizontal
            : kit2d::SystemCursor::ResizeVertical;
    }
    return kit2d::SystemCursor::Default;
}

bool LiveChangesView::handleFrame(kitui::RectF area, const kit2d::EventFrame& frame, Layout layout, bool hasFocus) {
    lastLayout_ = layout;
    tooltip_.beginFrame();
    applyPendingSnapshot();
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPollTime_).count() >= 1500) {
        triggerPoll();
    }

    // Expire 2-click Revert confirmation after 3s
    if (!revertConfirmKey_.empty() &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - revertConfirmTime_).count() > 3000) {
        revertConfirmKey_.clear();
    }
    if (!transientNotice_.empty() &&
        std::chrono::duration_cast<std::chrono::milliseconds>(now - transientNoticeTime_).count() > 2200) {
        transientNotice_.clear();
    }

    // Tick 60fps Live Movie / Session Replay timer & diff swap/reveal animation
    if (moviePlaying_) {
        const float elapsed = std::chrono::duration<float>(now - movieSlideStart_).count();
        const float lps = activeLinesPerSec();
        activeDiffView().setMovieAnimation(movieAnimateEdits_, elapsed, lps);
        if (isManualMoviePacing()) {
            movieProgress_ = 0.0f;
        } else {
            const float dur = std::max(0.25f, currentMovieSlideDurationSec());
            movieProgress_ = std::clamp(elapsed / dur, 0.0f, 1.0f);
            if (elapsed >= dur) {
                advanceMovieSlide();
            }
        }
    } else {
        activeDiffView().setMovieAnimation(false, 0.0f, activeLinesPerSec());
    }

    const bool compactTwoRow = listOnlyMode_ || (area.w < 460.0f);
    const float topChromeH = compactTwoRow ? 50.0f : 28.0f;
    const bool renderEmbeddedDiff = !listOnlyMode_ && showDiff_;
    auto recomputeLayout = [&]() {
        const float bodyY = area.y + topChromeH;
        const float bodyH = std::max(60.0f, area.h - topChromeH);
        if (!renderEmbeddedDiff) {
            listRect_ = { area.x, bodyY, area.w, bodyH };
            splitRect_ = {};
            diffRect_ = {};
            return;
        }
        if (layout == Layout::SideBySide) {
            const float listW = std::clamp(
                std::floor(area.w * std::clamp(sideBySideListRatio_, 0.18f, 0.58f)),
                200.0f, std::max(200.0f, area.w - 240.0f)
            );
            listRect_ = { area.x, bodyY, listW, bodyH };
            splitRect_ = { listRect_.right() - 4.0f, bodyY, 9.0f, bodyH };
            diffRect_ = { listRect_.right() + 1.0f, bodyY, std::max(120.0f, area.right() - listRect_.right() - 1.0f), bodyH };
        } else {
            const float listH = std::clamp(
                std::floor(bodyH * std::clamp(stackedListRatio_, 0.16f, 0.80f)),
                56.0f, std::max(56.0f, bodyH - 72.0f)
            );
            listRect_ = { area.x, bodyY, area.w, listH };
            splitRect_ = { area.x, listRect_.bottom() - 4.0f, area.w, 9.0f };
            diffRect_ = { area.x, listRect_.bottom() + 1.0f, area.w, std::max(60.0f, area.bottom() - listRect_.bottom() - 1.0f) };
        }
    };
    recomputeLayout();

    const float rowH = 26.0f;
    const float maxListScroll = std::max(0.0f, static_cast<float>(displayedFiles().size()) * rowH - listRect_.h + 8.0f);
    filesScrollY_.step(maxListScroll);

    auto previewSelectedDisplayedFile = [&](bool activateTab) {
        const auto& files = displayedFiles();
        const LiveChangedFile* chosen = nullptr;
        for (const auto& f : files) {
            if (f.displayPath == selectedFileKey_) { chosen = &f; break; }
        }
        if (!chosen) return;
        if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
            const auto& s = *activeGitRevisionSession_;
            const auto dit = s.diffsByPath.find(selectedFileKey_);
            const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
            emitLivePreview(selectedFileKey_, selectedFileKey_, "Revision " + s.label, diffTxt, activateTab);
        } else if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
            const auto& s = savedSessions_[*viewingArchivedIdx_];
            const auto dit = s.diffsByPath.find(selectedFileKey_);
            const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
            emitLivePreview(selectedFileKey_, selectedFileKey_, "Archived: " + s.label, diffTxt, activateTab);
        } else if (listOnlyMode_) {
            std::string diffTxt;
            if (chosen->displayPath == lastRenderedDiffKey_ && !lastRenderedDiffContent_.empty()) {
                diffTxt = lastRenderedDiffContent_;
            } else if (mode_ == Mode::Git) {
                diffTxt = buildGitFileDiff(*chosen, ignoreWhitespace_);
            } else {
                std::string oldTxt;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    const auto bit = sessionBaseline_.find(chosen->displayPath);
                    if (bit != sessionBaseline_.end() && bit->second.contentLoaded) {
                        oldTxt = bit->second.content;
                    }
                }
                const auto rd = (chosen->statusTag == "D") ? ReadFileResult {} : readTextFileGuarded(chosen->fullPath);
                diffTxt = rd.isBinary ? ("Binary file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                    : rd.isOversized ? ("Large file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                    : rd.isMinified ? ("Minified file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                    : formatSyntheticDiff(chosen->displayPath, oldTxt, rd.text, ignoreWhitespace_, false, rd.hasCrlf);
            }
            const std::string sub = (mode_ == Mode::Git)
                ? ("Baseline: Git HEAD (" + chosen->statusTag + ")")
                : ("Baseline: Session (" + chosen->statusTag + ")");
            emitLivePreview(chosen->displayPath, chosen->displayPath, sub, diffTxt, activateTab);
        } else {
            triggerPoll();
        }
    };

    bool consumed = false;
    hoveredFileIdx_.reset();
    bool sawPointer = false;
    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;
        sawPointer = true;
        lastMouseX_ = ptr->x;
        lastMouseY_ = ptr->y;

        const bool justPressed = ptr->leftDown && !prevLeftDown_;
        prevLeftDown_ = ptr->leftDown;

        const bool nowHoverList = listRect_.contains(ptr->x, ptr->y);
        if (listHovered_ && !nowHoverList && hasDeferredOrder_) {
            // Pointer left the list: apply deferred sorted order cleanly
            changedFiles_ = std::move(deferredSortedFiles_);
            deferredSortedFiles_.clear();
            hasDeferredOrder_ = false;
        }
        listHovered_ = nowHoverList;

        hoverSplit_ = showDiff_ && splitRect_.contains(ptr->x, ptr->y);
        if (justPressed && hoverSplit_) {
            draggingSplit_ = true;
            consumed = true;
            continue;
        }
        if (!ptr->leftDown) {
            draggingSplit_ = false;
        }
        if (draggingSplit_ && showDiff_) {
            if (layout == Layout::SideBySide) {
                sideBySideListRatio_ = std::clamp((ptr->x - area.x) / std::max(1.0f, area.w), 0.18f, 0.58f);
            } else {
                const float bodyH = std::max(1.0f, area.h - topChromeH);
                stackedListRatio_ = std::clamp((ptr->y - (area.y + topChromeH)) / bodyH, 0.16f, 0.80f);
            }
            recomputeLayout();
            consumed = true;
            continue;
        }

        if (nowHoverList) {
            if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
                filesScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, rowH);
                consumed = true;
            }
            const float relY = (ptr->y - listRect_.y - 4.0f) + filesScrollY_.offset();
            if (relY >= 0.0f) {
                const auto idx = static_cast<std::size_t>(std::floor(relY / rowH));
                if (idx < displayedFiles().size()) hoveredFileIdx_ = idx;
            }
        }

        if (ptr->rightClick && speedBtnRect_.contains(ptr->x, ptr->y)) {
            moviePacingIndex_ = (moviePacingIndex_ + 6) % 7;
            movieSlideStart_ = now;
            consumed = true;
            continue;
        }
        if (!ptr->leftClick) continue;
        tooltip_.dismiss();

        // History / Revisions picker dropdown captures clicks while open
        if (historyMenuOpen_) {
            if (historyBtnRect_.contains(ptr->x, ptr->y)) {
                historyMenuOpen_ = false;
                consumed = true;
                continue;
            }
            if (mode_ == Mode::Session && historyClearRowRect_.w > 0.0f && historyClearRowRect_.contains(ptr->x, ptr->y)) {
                clearSavedHistory();
                consumed = true;
                continue;
            }
            bool picked = false;
            for (std::size_t r = 0; r < historyRowRects_.size(); ++r) {
                if (historyRowRects_[r].contains(ptr->x, ptr->y)) {
                    if (mode_ == Mode::Git) {
                        if (r == 0) selectGitRevision(std::nullopt);
                        else selectGitRevision(r - 1);
                    } else {
                        if (r == 0) selectArchivedSession(std::nullopt);
                        else selectArchivedSession(r - 1);
                    }
                    picked = true;
                    break;
                }
            }
            historyMenuOpen_ = false;
            if (picked || historyMenuRect_.contains(ptr->x, ptr->y)) {
                consumed = true;
                continue;
            }
        }
        if (historyBtnRect_.w > 0.0f && historyBtnRect_.contains(ptr->x, ptr->y)) {
            historyMenuOpen_ = !historyMenuOpen_;
            if (historyMenuOpen_ && mode_ == Mode::Git) {
                refreshGitRevisionsAsync();
            }
            consumed = true;
            continue;
        }

        if (resumeFollowBtnRect_.contains(ptr->x, ptr->y)) {
            followPaused_ = false;
            autoSelectLatest_ = true;
            pausedUpdateCount_ = 0;
            triggerPoll();
            consumed = true;
            continue;
        }
        if (skipBtnRect_.contains(ptr->x, ptr->y) && moviePlaying_) {
            stopMoviePlayback();
            consumed = true;
            continue;
        }
        if (replayBtnRect_.contains(ptr->x, ptr->y)) {
            if (moviePlaying_) stopMoviePlayback();
            else startSessionReplay();
            consumed = true;
            continue;
        }
        if (speedBtnRect_.contains(ptr->x, ptr->y)) {
            moviePacingIndex_ = (moviePacingIndex_ + 1) % 7;
            movieSlideStart_ = now;
            consumed = true;
            continue;
        }
        if (nextBtnRect_.contains(ptr->x, ptr->y) && !displayedFiles().empty()) {
            if (moviePlaying_) {
                advanceMovieSlide();
            } else {
                const auto& files = displayedFiles();
                std::size_t idx = 0;
                for (std::size_t i = 0; i < files.size(); ++i) {
                    if (files[i].displayPath == selectedFileKey_) { idx = i; break; }
                }
                const std::size_t next = (idx > 0) ? (idx - 1) : 0;
                if (next > 0) autoSelectLatest_ = false;
                selectedFileKey_ = files[next].displayPath;
                previewSelectedDisplayedFile(true);
            }
            consumed = true;
            continue;
        }
        if (prevBtnRect_.contains(ptr->x, ptr->y) && !displayedFiles().empty()) {
            if (moviePlaying_) {
                stepPrevMovieSlide();
            } else {
                const auto& files = displayedFiles();
                std::size_t idx = 0;
                for (std::size_t i = 0; i < files.size(); ++i) {
                    if (files[i].displayPath == selectedFileKey_) { idx = i; break; }
                }
                const std::size_t prev = std::min(files.size() - 1, idx + 1);
                if (prev > 0) autoSelectLatest_ = false;
                selectedFileKey_ = files[prev].displayPath;
                previewSelectedDisplayedFile(true);
            }
            consumed = true;
            continue;
        }
        if (filterBtnRect_.contains(ptr->x, ptr->y)) {
            sourceOnlyFilter_ = !sourceOnlyFilter_;
            triggerPoll();
            consumed = true;
            continue;
        }
        if (wsBtnRect_.contains(ptr->x, ptr->y)) {
            ignoreWhitespace_ = !ignoreWhitespace_;
            lastRenderedDiffContent_.clear();
            triggerPoll();
            consumed = true;
            continue;
        }
        if (copyBtnRect_.contains(ptr->x, ptr->y)) {
            copySelectedPathToClipboard();
            consumed = true;
            continue;
        }
        if (revertBtnRect_.contains(ptr->x, ptr->y) && !selectedFileKey_.empty()) {
            if (revertConfirmKey_ == selectedFileKey_) {
                revertSelectedFile();
            } else {
                revertConfirmKey_ = selectedFileKey_;
                revertConfirmTime_ = now;
            }
            consumed = true;
            continue;
        }
        if (autoBtnRect_.contains(ptr->x, ptr->y)) {
            autoSelectLatest_ = !autoSelectLatest_;
            if (autoSelectLatest_) {
                followPaused_ = false;
                pausedUpdateCount_ = 0;
                triggerPoll();
            } else if (!movieIsReplay_) {
                stopMoviePlayback();
            }
            consumed = true;
            continue;
        }
        if (diffToggleBtnRect_.contains(ptr->x, ptr->y)) {
            showDiff_ = !showDiff_;
            recomputeLayout();
            consumed = true;
            continue;
        }
        if (modeBtnRect_.contains(ptr->x, ptr->y)) {
            mode_ = (mode_ == Mode::Session) ? Mode::Git : Mode::Session;
            historyMenuOpen_ = false;
            viewingArchivedIdx_.reset();
            viewingGitRevIdx_.reset();
            activeGitRevisionSession_.reset();
            stopMoviePlayback();
            seenChangeMtimes_.clear();
            obsSeqByPath_.clear();
            reviewedFiles_.clear();
            followPaused_ = false;
            pausedUpdateCount_ = 0;
            initialLivePollDone_ = false;
            lastRenderedDiffKey_.clear();
            lastRenderedDiffContent_.clear();
            if (mode_ == Mode::Git) {
                refreshGitRevisionsAsync();
            }
            triggerPoll();
            consumed = true;
            continue;
        }
        if (resetBtnRect_.contains(ptr->x, ptr->y) && mode_ == Mode::Session) {
            archiveCurrentSessionIfNonEmpty("Manual");
            viewingArchivedIdx_.reset();
            stopMoviePlayback();
            seenChangeMtimes_.clear();
            obsSeqByPath_.clear();
            reviewedFiles_.clear();
            followPaused_ = false;
            pausedUpdateCount_ = 0;
            initialLivePollDone_ = false;
            lastRenderedDiffKey_.clear();
            lastRenderedDiffContent_.clear();
            captureSessionBaselineAsync();
            consumed = true;
            continue;
        }
        if (refreshBtnRect_.contains(ptr->x, ptr->y)) {
            triggerPoll();
            consumed = true;
            continue;
        }
        if (openFileBtnRect_.contains(ptr->x, ptr->y) && onOpenFile_) {
            for (const auto& f : displayedFiles()) {
                if (f.displayPath == selectedFileKey_) {
                    onOpenFile_(f.fullPath);
                    consumed = true;
                    break;
                }
            }
            continue;
        }
        if (nowHoverList && hoveredFileIdx_.has_value()) {
            const auto& activeFiles = displayedFiles();
            if (*hoveredFileIdx_ >= activeFiles.size()) continue;
            const auto& f = activeFiles[*hoveredFileIdx_];
            // Clicking the left 22px gutter toggles Reviewed ✓ mark
            if (ptr->x <= listRect_.x + 22.0f) {
                if (reviewedFiles_.count(f.displayPath)) reviewedFiles_.erase(f.displayPath);
                else reviewedFiles_.insert(f.displayPath);
                consumed = true;
                continue;
            }
            const bool isDoubleClick =
                (lastClickedFileKey_ == f.displayPath) &&
                (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFileClickTime_).count() <= 400);
            if (isDoubleClick && onOpenDiff_) {
                openDiffForFile(f);
                lastClickedFileKey_.clear();
                consumed = true;
                continue;
            }
            lastClickedFileKey_ = f.displayPath;
            lastFileClickTime_ = now;
            stopMoviePlayback();
            if (*hoveredFileIdx_ > 0) {
                followPaused_ = true;
            }
            if (selectedFileKey_ != f.displayPath || listOnlyMode_) {
                selectedFileKey_ = f.displayPath;
                if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
                    const auto& s = *activeGitRevisionSession_;
                    const auto dit = s.diffsByPath.find(selectedFileKey_);
                    const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
                    emitLivePreview(selectedFileKey_, selectedFileKey_, "Revision " + s.label, diffTxt, true);
                } else if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
                    const auto& s = savedSessions_[*viewingArchivedIdx_];
                    const auto dit = s.diffsByPath.find(selectedFileKey_);
                    const std::string diffTxt = (dit != s.diffsByPath.end()) ? dit->second : std::string {};
                    emitLivePreview(selectedFileKey_, selectedFileKey_, "Archived: " + s.label, diffTxt, true);
                } else if (listOnlyMode_) {
                    // Immediately update/activate the single reusable Live Diff tab on click
                    std::string diffTxt;
                    if (f.displayPath == lastRenderedDiffKey_ && !lastRenderedDiffContent_.empty()) {
                        diffTxt = lastRenderedDiffContent_;
                    } else if (mode_ == Mode::Git) {
                        diffTxt = buildGitFileDiff(f, ignoreWhitespace_);
                    } else {
                        std::string oldTxt;
                        {
                            std::lock_guard<std::mutex> lock(mutex_);
                            const auto bit = sessionBaseline_.find(f.displayPath);
                            if (bit != sessionBaseline_.end() && bit->second.contentLoaded) {
                                oldTxt = bit->second.content;
                            }
                        }
                        const auto rd = (f.statusTag == "D") ? ReadFileResult {} : readTextFileGuarded(f.fullPath);
                        diffTxt = rd.isBinary ? ("Binary file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                            : rd.isOversized ? ("Large file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                            : rd.isMinified ? ("Minified file (" + std::to_string(rd.byteSize / 1024) + " KB) — preview skipped.\n")
                            : formatSyntheticDiff(f.displayPath, oldTxt, rd.text, ignoreWhitespace_, false, rd.hasCrlf);
                    }
                    const std::string sub = (mode_ == Mode::Git)
                        ? ("Baseline: Git HEAD (" + f.statusTag + ")")
                        : ("Baseline: Session (" + f.statusTag + ")");
                    emitLivePreview(f.displayPath, f.displayPath, sub, diffTxt, true);
                } else {
                    triggerPoll();
                }
            }
            consumed = true;
            continue;
        }
    }
    (void)sawPointer;

    // Keyboard triage navigation when focused
    const auto& kbFiles = displayedFiles();
    if (hasFocus && !kbFiles.empty()) {
        std::optional<std::size_t> curOpt;
        for (std::size_t i = 0; i < kbFiles.size(); ++i) {
            if (kbFiles[i].displayPath == selectedFileKey_) {
                curOpt = i;
                break;
            }
        }
        const std::size_t pageRows = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::max(1.0f, std::floor(listRect_.h / rowH))) - 1
        );
        auto selectIdx = [&](std::size_t idx) {
            idx = std::min(idx, kbFiles.size() - 1);
            stopMoviePlayback();
            if (idx > 0) followPaused_ = true;
            const auto& f = kbFiles[idx];
            const float rowTop = static_cast<float>(idx) * rowH;
            const float rowBot = rowTop + rowH + 8.0f;
            const float curScroll = filesScrollY_.offset();
            if (rowTop < curScroll) filesScrollY_.jumpTo(rowTop, maxListScroll);
            else if (rowBot > curScroll + listRect_.h) filesScrollY_.jumpTo(rowBot - listRect_.h, maxListScroll);
            if (selectedFileKey_ != f.displayPath || listOnlyMode_) {
                selectedFileKey_ = f.displayPath;
                previewSelectedDisplayedFile(true);
            }
        };

        for (const auto& ev : frame.controls) {
            const auto* k = std::get_if<kit2d::KeyEvent>(&ev);
            if (!k || !k->pressed) continue;
            const std::size_t curIdx = curOpt.value_or(0);
            if (k->key == kit2d::Key::Down || k->key == kit2d::Key::J) {
                selectIdx(curOpt.has_value() ? std::min(kbFiles.size() - 1, curIdx + 1) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::Up || k->key == kit2d::Key::K) {
                selectIdx(curOpt.has_value() ? (curIdx > 0 ? curIdx - 1 : 0) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::PageDown) {
                selectIdx(std::min(kbFiles.size() - 1, curIdx + pageRows));
                consumed = true;
            } else if (k->key == kit2d::Key::PageUp) {
                selectIdx((curIdx > pageRows) ? (curIdx - pageRows) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::Home) {
                selectIdx(0);
                consumed = true;
            } else if (k->key == kit2d::Key::End) {
                selectIdx(kbFiles.size() - 1);
                consumed = true;
            } else if (k->key == kit2d::Key::N) {
                stopMoviePlayback();
                activeDiffView().jumpToNextHunk();
                consumed = true;
            } else if (k->key == kit2d::Key::P) {
                stopMoviePlayback();
                activeDiffView().jumpToPrevHunk();
                consumed = true;
            } else if (k->key == kit2d::Key::S) {
                if (moviePlaying_) {
                    stopMoviePlayback();
                    consumed = true;
                }
            } else if (k->key == kit2d::Key::R) {
                const auto& key = kbFiles[curIdx].displayPath;
                if (reviewedFiles_.count(key)) reviewedFiles_.erase(key);
                else reviewedFiles_.insert(key);
                consumed = true;
            } else if (k->key == kit2d::Key::F) {
                if (followPaused_ || !autoSelectLatest_) {
                    followPaused_ = false;
                    autoSelectLatest_ = true;
                    pausedUpdateCount_ = 0;
                    triggerPoll();
                } else {
                    followPaused_ = true;
                    stopMoviePlayback();
                }
                consumed = true;
            } else if (k->key == kit2d::Key::C) {
                copySelectedPathToClipboard();
                consumed = true;
            } else if (k->key == kit2d::Key::Right || k->key == kit2d::Key::Space) {
                if (moviePlaying_) {
                    advanceMovieSlide();
                    consumed = true;
                }
            } else if (k->key == kit2d::Key::Left) {
                if (moviePlaying_) {
                    stepPrevMovieSlide();
                    consumed = true;
                }
            } else if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                openDiffForFile(kbFiles[curIdx]);
                consumed = true;
            }
        }
    }

    if (renderEmbeddedDiff && diffRect_.h > 20.0f && diffRect_.w > 20.0f && !draggingSplit_) {
        diffView_.handleFrame(diffRect_, frame);
        // Never fight manual scrolling: pause auto-follow when user scrolls the diff!
        if (diffView_.consumeUserScrolled()) {
            if (moviePlaying_) stopMoviePlayback();
            followPaused_ = true;
        }
    } else if (listOnlyMode_ && externalDiffView_) {
        if (externalDiffView_->consumeUserScrolled()) {
            if (moviePlaying_) stopMoviePlayback();
            followPaused_ = true;
        }
    }

    // Hover tooltips for all Live Changes action icons
    if (!draggingSplit_) {
        auto tip = [&](kitui::RectF r, const char* id, std::string title, std::string body, std::string footer = {}) {
            if (r.w > 0.0f && r.h > 0.0f && r.contains(lastMouseX_, lastMouseY_)) {
                tooltip_.request(id, r, lastMouseX_, lastMouseY_, { std::move(title), std::move(body), std::move(footer), std::nullopt });
                return true;
            }
            return false;
        };
        if (!tip(refreshBtnRect_, "lc/refresh", "Refresh", "Rescan workspace for file changes now."))
        if (!tip(openFileBtnRect_, "lc/open", "Open in Editor", "Open the selected file in a code editor tab."))
        if (!tip(revertBtnRect_, "lc/revert",
                 (revertConfirmKey_ == selectedFileKey_ && !selectedFileKey_.empty()) ? "Confirm Revert" : "Revert File",
                 (revertConfirmKey_ == selectedFileKey_ && !selectedFileKey_.empty())
                     ? "Click again to discard changes and restore baseline."
                     : "Restore the selected file to its baseline snapshot (2-click safe)."))
        if (!tip(copyBtnRect_, "lc/copy", "Copy Relative Path", "Copy the selected file's workspace-relative path.", "Shortcut: C"))
        if (!tip(diffToggleBtnRect_, "lc/diff", showDiff_ ? "Hide Diff Pane" : "Show Diff Pane", "Toggle the live inline diff preview pane."))
        if (!tip(wsBtnRect_, "lc/ws", ignoreWhitespace_ ? "Ignore Whitespace: On" : "Ignore Whitespace: Off", "Hide indentation and space-only changes in diffs."))
        if (!tip(filterBtnRect_, "lc/filter", sourceOnlyFilter_ ? "Filter: Source Only" : "Filter: All Files", "Hide build artifacts, lockfiles, and temporary swap files."))
        if (!tip(autoBtnRect_, "lc/follow", (autoSelectLatest_ && !followPaused_) ? "Auto-Follow: On" : "Auto-Follow: Paused", "Automatically follow newly edited files as the agent works.", "Shortcut: F"))
        if (!tip(resetBtnRect_, "lc/reset", "Reset Session Baseline", "Snapshot current workspace state as the new Session baseline."))
        if (!tip(modeBtnRect_, "lc/mode",
                 mode_ == Mode::Session ? "Baseline: Session" : "Baseline: Git HEAD",
                 "Click to switch between Session snapshot and Git HEAD diff baseline."))
        if (!tip(historyBtnRect_, "lc/history",
                 "Session History (" + std::to_string(savedSessions_.size()) + ")",
                 "Rewatch archived AI turns saved in .codeblast/history, or clear saved history."))
        if (!tip(replayBtnRect_, "lc/replay", moviePlaying_ ? "Stop Playback" : "Replay Session Movie",
                 moviePlaying_ ? "Stop live movie / session replay." : "Replay all changed files chronologically like a movie."))
        if (!tip(skipBtnRect_, "lc/skip", "Skip Animation", "Immediately reveal the full diff without waiting.", "Shortcut: S"))
        if (!tip(speedBtnRect_, "lc/speed", "Playback Speed: " + movieDurationLabel(), "Left-click: next speed preset. Right-click: previous preset."))
        if (!tip(prevBtnRect_, "lc/prev", "Previous File", "Jump to the previous changed file.", "Shortcut: Up / K"))
        (void)tip(nextBtnRect_, "lc/next", "Next File", "Jump to the next changed file.", "Shortcut: Down / J");
    }

    return consumed;
}

void LiveChangesView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area, Layout layout, bool hasFocus) {
    if (area.w <= 0.0f || area.h <= 0.0f) return;
    lastLayout_ = layout;

    const kit2d::Rect areaClip = kitui::draw::toIntRect(area);
    g.setClipRect(&areaClip);
    setColor(g, theme.background);
    g.fillRect(areaClip);

    auto& tr = kitui::TextRenderer::instance();
    const float uiPx = tr.smallFontPx();
    const float uiLH = tr.lineHeight(uiPx);

    // Compact toolbar sharing the exact code-view background (theme.background).
    // Uses 2 neat rows when docked in the narrow Left panel (listOnlyMode_ / < 460px), or 1 row when wide.
    const bool compactTwoRow = listOnlyMode_ || (area.w < 460.0f);
    const float row1H = 26.0f;
    const float row2H = compactTwoRow ? 24.0f : 0.0f;
    const float topChromeH = compactTwoRow ? (row1H + row2H) : 28.0f;
    const kitui::RectF hdrRect { area.x, area.y, area.w, topChromeH };
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect(hdrRect));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ hdrRect.x, hdrRect.bottom() - 1.0f, hdrRect.w, 1.0f }));
    if (compactTwoRow) {
        setColor(g, { theme.border.r, theme.border.g, theme.border.b, 110 });
        g.fillRect(kitui::draw::toIntRect({ hdrRect.x, hdrRect.y + row1H - 1.0f, hdrRect.w, 1.0f }));
    }

    // Flat ghost icon buttons: clean at rest, subtle pill fill only when active or hovered
    auto drawIconBtn = [&](kitui::RectF r, kitui::IconId icon, bool highlighted, kit2d::Color iconCol, bool enabled = true) {
        const bool hovered = enabled && r.contains(lastMouseX_, lastMouseY_);
        if (highlighted || hovered) {
            setColor(g, highlighted ? theme.surfaceSelected : theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        const float icoSz = 14.0f;
        const kit2d::Color col = enabled ? iconCol : theme.textDisabled;
        kitui::IconAtlas::instance().draw(
            g, icon,
            r.x + (r.w - icoSz) * 0.5f,
            r.y + (r.h - icoSz) * 0.5f,
            icoSz, col
        );
    };

    auto drawIconChip = [&](kitui::RectF r, kitui::IconId icon, const std::string& label, bool highlighted, kit2d::Color iconCol, kit2d::Color textCol, bool enabled = true) {
        const bool hovered = enabled && r.contains(lastMouseX_, lastMouseY_);
        if (highlighted || hovered) {
            setColor(g, highlighted ? theme.surfaceSelected : theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        const float icoSz = 13.0f;
        kitui::IconAtlas::instance().draw(
            g, icon,
            r.x + 4.0f,
            r.y + (r.h - icoSz) * 0.5f,
            icoSz, enabled ? iconCol : theme.textDisabled
        );
        tr.drawTextFitted(
            g, label,
            r.x + 4.0f + icoSz + 4.0f,
            r.y + (r.h - uiLH) * 0.5f,
            std::max(0.0f, r.w - (4.0f + icoSz + 7.0f)),
            uiPx, enabled ? textCol : theme.textDisabled
        );
    };

    const float btnY = hdrRect.y + (compactTwoRow ? 3.0f : 4.0f);
    const float btnH = 20.0f;
    const float actionY = compactTwoRow ? (hdrRect.y + row1H + 2.0f) : btnY;

    // Right side of action row: compact file & filter action icons
    refreshBtnRect_ = { hdrRect.right() - 26.0f, actionY, 22.0f, btnH };
    drawIconBtn(refreshBtnRect_, kitui::IconId::ToolbarRefresh, false, theme.accent);

    float bx = refreshBtnRect_.x - 2.0f;
    if (!selectedFileKey_.empty() && onOpenFile_) {
        openFileBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
        drawIconBtn(openFileBtnRect_, kitui::IconId::ActionOpenFile, false, theme.accent);
        bx = openFileBtnRect_.x - 2.0f;
    } else {
        openFileBtnRect_ = {};
    }

    if (!selectedFileKey_.empty()) {
        const bool confirmingRevert = (revertConfirmKey_ == selectedFileKey_);
        if (confirmingRevert) {
            const float revW = std::max(72.0f, tr.measureWidth("Confirm?", uiPx) + 28.0f);
            revertBtnRect_ = { bx - revW, actionY, revW, btnH };
            drawIconChip(revertBtnRect_, kitui::IconId::ActionRevert, "Confirm?", true, theme.danger, theme.danger);
        } else {
            revertBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
            drawIconBtn(revertBtnRect_, kitui::IconId::ActionRevert, false, theme.danger);
        }
        bx = revertBtnRect_.x - 2.0f;

        copyBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
        drawIconBtn(copyBtnRect_, kitui::IconId::ActionCopy, false, theme.textSecondary);
        bx = copyBtnRect_.x - 2.0f;
    } else {
        revertBtnRect_ = {};
        copyBtnRect_ = {};
    }

    if (!listOnlyMode_) {
        diffToggleBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
        drawIconBtn(
            diffToggleBtnRect_, kitui::IconId::ToolbarDiff, showDiff_,
            showDiff_ ? kit2d::Color { 251, 191, 36, 255 } : theme.textSecondary
        );
        bx = diffToggleBtnRect_.x - 2.0f;
    } else {
        diffToggleBtnRect_ = {};
    }

    wsBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
    drawIconBtn(
        wsBtnRect_, kitui::IconId::ActionWhitespace, ignoreWhitespace_,
        ignoreWhitespace_ ? theme.accent : theme.textSecondary
    );
    bx = wsBtnRect_.x - 2.0f;

    filterBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
    drawIconBtn(
        filterBtnRect_, kitui::IconId::ActionFilter, sourceOnlyFilter_,
        sourceOnlyFilter_ ? theme.accent : theme.textSecondary
    );
    bx = filterBtnRect_.x - 2.0f;

    const bool followActive = autoSelectLatest_ && !followPaused_;
    autoBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
    drawIconBtn(
        autoBtnRect_, kitui::IconId::ActionFollow, followActive,
        followActive ? kit2d::Color { 74, 222, 128, 255 } : theme.textSecondary
    );
    bx = autoBtnRect_.x - 2.0f;

    if (mode_ == Mode::Session) {
        resetBtnRect_ = { bx - 22.0f, actionY, 22.0f, btnH };
        drawIconBtn(resetBtnRect_, kitui::IconId::ActionReset, false, { 251, 191, 36, 255 });
        bx = resetBtnRect_.x - 2.0f;
    } else {
        resetBtnRect_ = {};
    }
    const float row2IconsLeftX = bx;

    // Session/Git chip & History chip sit on Row 1 right (so Row 2 stays clean for churn + icons)
    float r1RightX = compactTwoRow ? (hdrRect.right() - 4.0f) : bx;
    const bool isSessionMode = (mode_ == Mode::Session);
    const std::string modeLbl = isSessionMode ? "Session" : "Git HEAD";
    const float modeW = std::max(74.0f, tr.measureWidth(modeLbl, uiPx) + 28.0f);
    modeBtnRect_ = { r1RightX - modeW, btnY, modeW, btnH };
    drawIconChip(
        modeBtnRect_,
        isSessionMode ? kitui::IconId::ActionSession : kitui::IconId::ActionGitBranch,
        modeLbl,
        false,
        isSessionMode ? theme.accent : kit2d::Color { 192, 132, 252, 255 },
        theme.textPrimary
    );
    r1RightX = modeBtnRect_.x - 4.0f;

    // History (Session mode) / Revisions (Git mode) picker — always visible in Live view
    {
        const bool inPastView = (mode_ == Mode::Git) ? viewingGitRevIdx_.has_value() : viewingArchivedIdx_.has_value();
        std::string histLbl;
        if (mode_ == Mode::Git) {
            histLbl = (viewingGitRevIdx_.has_value() && *viewingGitRevIdx_ < gitRevisions_.size())
                ? gitRevisions_[*viewingGitRevIdx_].shortHash
                : "Revisions";
        } else {
            histLbl = viewingArchivedIdx_.has_value()
                ? ("Past #" + std::to_string(*viewingArchivedIdx_ + 1))
                : (savedSessions_.empty() ? "History" : ("History (" + std::to_string(savedSessions_.size()) + ")"));
        }
        const float histW = std::max(68.0f, tr.measureWidth(histLbl, uiPx) + 26.0f);
        historyBtnRect_ = { r1RightX - histW, btnY, histW, btnH };
        drawIconChip(
            historyBtnRect_,
            kitui::IconId::ChevronDown,
            histLbl,
            historyMenuOpen_ || inPastView,
            inPastView ? kit2d::Color { 251, 191, 36, 255 } : theme.accent,
            inPastView ? kit2d::Color { 251, 191, 36, 255 } : theme.textPrimary
        );
        r1RightX = historyBtnRect_.x - 4.0f;
    }

    // Left side: playback controls + compact status/churn summary
    const auto& activeFiles = displayedFiles();
    const bool hasFiles = !activeFiles.empty();
    replayBtnRect_ = { hdrRect.x + 6.0f, btnY, 22.0f, btnH };
    drawIconBtn(
        replayBtnRect_,
        moviePlaying_ ? kitui::IconId::ActionStop : kitui::IconId::ActionPlay,
        moviePlaying_,
        moviePlaying_ ? theme.danger : kit2d::Color { 74, 222, 128, 255 },
        hasFiles
    );

    float mx = replayBtnRect_.right() + 2.0f;
    if (moviePlaying_) {
        skipBtnRect_ = { mx, btnY, 22.0f, btnH };
        drawIconBtn(skipBtnRect_, kitui::IconId::ActionSkip, false, { 251, 191, 36, 255 }, true);
        mx = skipBtnRect_.right() + 2.0f;
    } else {
        skipBtnRect_ = {};
    }

    const std::string speedLbl = movieDurationLabel();
    const float speedW = std::max(60.0f, tr.measureWidth(speedLbl, uiPx) + 28.0f);
    speedBtnRect_ = { mx, btnY, speedW, btnH };
    drawIconChip(
        speedBtnRect_,
        kitui::IconId::ActionSpeed,
        speedLbl,
        false,
        theme.accent,
        theme.textSecondary,
        true
    );

    prevBtnRect_ = { speedBtnRect_.right() + 2.0f, btnY, 20.0f, btnH };
    drawIconBtn(prevBtnRect_, kitui::IconId::ActionPrev, false, theme.textSecondary, hasFiles);

    nextBtnRect_ = { prevBtnRect_.right() + 1.0f, btnY, 20.0f, btnH };
    drawIconBtn(nextBtnRect_, kitui::IconId::ActionNext, false, theme.textSecondary, hasFiles);

    float statusX = compactTwoRow ? (hdrRect.x + 8.0f) : (nextBtnRect_.right() + 8.0f);
    const float statusY = compactTwoRow ? (hdrRect.y + row1H) : hdrRect.y;
    const float statusRowH = compactTwoRow ? row2H : topChromeH;
    const float rightLimitX = compactTwoRow ? row2IconsLeftX : r1RightX;
    if (followPaused_ && pausedUpdateCount_ > 0) {
        const std::string pillTxt = "Paused (" + std::to_string(pausedUpdateCount_) + ") — Resume";
        const float maxPillW = std::max(0.0f, rightLimitX - statusX - 6.0f);
        const float pillW = std::min(maxPillW, tr.measureWidth(pillTxt, uiPx) + 12.0f);
        if (pillW >= 40.0f) {
            resumeFollowBtnRect_ = { statusX, statusY + 2.0f, pillW, btnH };
            setColor(g, { 251, 191, 36, 30 });
            g.fillRect(kitui::draw::toIntRect(resumeFollowBtnRect_));
            setColor(g, { 251, 191, 36, 170 });
            g.drawRect(kitui::draw::toIntRect(resumeFollowBtnRect_));
            tr.drawTextFitted(
                g, pillTxt, resumeFollowBtnRect_.x + 6.0f,
                resumeFollowBtnRect_.y + (btnH - uiLH) * 0.5f,
                pillW - 10.0f, uiPx, { 251, 191, 36, 255 }
            );
            statusX = resumeFollowBtnRect_.right() + 8.0f;
        } else {
            resumeFollowBtnRect_ = {};
        }
    } else {
        resumeFollowBtnRect_ = {};
    }

    std::size_t totalAdd = 0, totalRem = 0;
    for (const auto& f : activeFiles) {
        totalAdd += f.addedLines;
        totalRem += f.removedLines;
    }
    const float statusW = std::max(0.0f, rightLimitX - statusX - 6.0f);
    if (statusW >= 24.0f) {
        std::string info;
        kit2d::Color infoCol = theme.textSecondary;
        if (!transientNotice_.empty()) {
            info = transientNotice_;
            infoCol = theme.accent;
        } else if (moviePlaying_) {
            const std::size_t stepNum = moviePlaylistIdx_ + 1;
            const std::size_t totalSteps = std::max<std::size_t>(1, moviePlaylist_.size());
            info = (movieIsReplay_ ? "Replay " : "Live ") +
                std::to_string(stepNum) + "/" + std::to_string(totalSteps);
            infoCol = theme.accent;
        } else if (mode_ == Mode::Git && viewingGitRevIdx_.has_value() && activeGitRevisionSession_.has_value()) {
            info = activeGitRevisionSession_->label + " · " + std::to_string(activeFiles.size()) + "f";
            infoCol = { 251, 191, 36, 255 };
        } else if (mode_ == Mode::Session && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ < savedSessions_.size()) {
            info = savedSessions_[*viewingArchivedIdx_].label + " · " + std::to_string(activeFiles.size()) + "f";
            infoCol = { 251, 191, 36, 255 };
        } else {
            info = std::to_string(activeFiles.size()) + " files";
            if (totalAdd > 0 || totalRem > 0) {
                info += "  +" + std::to_string(totalAdd) + " -" + std::to_string(totalRem);
            }
        }
        tr.drawTextFitted(g, info, statusX, statusY + (statusRowH - uiLH) * 0.5f, statusW, uiPx, infoCol);
    }

    if (moviePlaying_ && movieProgress_ > 0.0f) {
        const float progW = std::max(2.0f, hdrRect.w * movieProgress_);
        setColor(g, theme.accent);
        g.fillRect(kitui::draw::toIntRect({ hdrRect.x, hdrRect.bottom() - 2.0f, progW, 2.0f }));
    }

    // Body layout (list-only when docked on Left, or Stacked/SideBySide when embedded diff is enabled)
    const bool renderEmbeddedDiff = !listOnlyMode_ && showDiff_;
    const float bodyY = area.y + topChromeH;
    const float bodyH = std::max(60.0f, area.h - topChromeH);
    if (!renderEmbeddedDiff) {
        listRect_ = { area.x, bodyY, area.w, bodyH };
        diffRect_ = {};
    } else if (layout == Layout::SideBySide) {
        const float listW = std::clamp(
            std::floor(area.w * std::clamp(sideBySideListRatio_, 0.18f, 0.58f)),
            200.0f, std::max(200.0f, area.w - 240.0f)
        );
        listRect_ = { area.x, bodyY, listW, bodyH };
        diffRect_ = { listRect_.right() + 1.0f, bodyY, std::max(120.0f, area.right() - listRect_.right() - 1.0f), bodyH };
    } else {
        const float listH = std::clamp(
            std::floor(bodyH * std::clamp(stackedListRatio_, 0.16f, 0.80f)),
            56.0f, std::max(56.0f, bodyH - 72.0f)
        );
        listRect_ = { area.x, bodyY, area.w, listH };
        diffRect_ = { area.x, listRect_.bottom() + 1.0f, area.w, std::max(60.0f, area.bottom() - listRect_.bottom() - 1.0f) };
    }

    // Changed Files List
    const kit2d::Rect listClip = kitui::draw::toIntRect(listRect_);
    g.setClipRect(&listClip);
    if (activeFiles.empty()) {
        tr.drawTextFitted(
            g, "No changes yet. Edits appear here live.",
            listRect_.x + 10.0f, listRect_.y + 12.0f,
            listRect_.w - 20.0f, uiPx, theme.textDisabled
        );
    } else {
        const float rowH = 26.0f;
        for (std::size_t i = 0; i < activeFiles.size(); ++i) {
            const float ry = listRect_.y + 4.0f + static_cast<float>(i) * rowH - filesScrollY_.offset();
            if (ry + rowH < listRect_.y || ry > listRect_.bottom()) continue;

            const auto& f = activeFiles[i];
            const bool sel = (f.displayPath == selectedFileKey_);
            const bool hov = (hoveredFileIdx_.has_value() && *hoveredFileIdx_ == i);
            const bool reviewed = (reviewedFiles_.count(f.displayPath) > 0);
            const kitui::RectF rowRect { listRect_.x + 2.0f, ry, listRect_.w - 4.0f, rowH };
            if (sel) {
                setColor(g, theme.surfaceSelected);
                g.fillRect(kitui::draw::toIntRect(rowRect));
                if (hasFocus) {
                    setColor(g, theme.focusRing);
                    g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.y, 3.0f, rowRect.h }));
                }
            } else if (hov) {
                setColor(g, { theme.surfaceSelected.r, theme.surfaceSelected.g, theme.surfaceSelected.b, 110 });
                g.fillRect(kitui::draw::toIntRect(rowRect));
            }

            // Left gutter: Reviewed checkmark icon OR quiet amber dot if updated while list frozen
            if (reviewed) {
                kitui::IconAtlas::instance().draw(
                    g, kitui::IconId::ActionCheck,
                    rowRect.x + 4.0f, ry + (rowH - 12.0f) * 0.5f, 12.0f,
                    { 74, 222, 128, 255 }
                );
            } else if (f.updatedWhileFrozen) {
                setColor(g, { 251, 191, 36, 255 });
                g.fillRect(kitui::draw::toIntRect({ rowRect.x + 8.0f, ry + (rowH - 5.0f) * 0.5f, 5.0f, 5.0f }));
            }

            kit2d::Color tagCol { 251, 191, 36, 255 };
            if (f.statusTag == "A" || f.statusTag == "?") tagCol = { 74, 222, 128, 255 };
            else if (f.statusTag == "D") tagCol = theme.danger;

            tr.drawTextFitted(g, f.statusTag, rowRect.x + 20.0f, ry + (rowH - uiLH) * 0.5f, 14.0f, uiPx, tagCol);

            // Right-side proportional diffstat bar + +N/-M counts
            float rightReserve = 8.0f;
            const std::size_t churn = f.addedLines + f.removedLines;
            if (churn > 0 && rowRect.w >= 180.0f) {
                // 5-segment proportional green/red bar (git diff --stat style)
                const float barW = 28.0f;
                const float barX = rowRect.right() - barW - 6.0f;
                const float barY = ry + (rowH - 5.0f) * 0.5f;
                const int totalSegs = 5;
                const int addSegs = static_cast<int>(std::lround((static_cast<float>(f.addedLines) / static_cast<float>(churn)) * totalSegs));
                for (int s = 0; s < totalSegs; ++s) {
                    setColor(g, s < addSegs ? kit2d::Color { 74, 222, 128, 220 } : kit2d::Color { 248, 113, 113, 220 });
                    g.fillRect(kitui::draw::toIntRect({ barX + static_cast<float>(s) * 5.5f, barY, 4.5f, 5.0f }));
                }
                const std::string statTxt = "+" + std::to_string(f.addedLines) + " -" + std::to_string(f.removedLines);
                const float statW = tr.measureWidth(statTxt, uiPx);
                tr.drawTextFitted(g, statTxt, barX - statW - 6.0f, ry + (rowH - uiLH) * 0.5f, statW + 2.0f, uiPx, theme.textDisabled);
                rightReserve = barW + statW + 18.0f;
            }

            const std::size_t slashPos = f.displayPath.find_last_of("/\\");
            const std::string fileName = (slashPos == std::string::npos)
                ? f.displayPath
                : f.displayPath.substr(slashPos + 1);
            const std::string dirPath = (slashPos == std::string::npos)
                ? std::string {}
                : f.displayPath.substr(0, slashPos);

            // Crisp semantic file icon right next to the status tag
            const auto fileIco = kitui::IconAtlas::iconForFileName(fileName);
            kitui::IconAtlas::instance().draw(
                g, fileIco,
                rowRect.x + 34.0f, ry + (rowH - 13.0f) * 0.5f, 13.0f,
                reviewed ? theme.textDisabled : kitui::IconAtlas::defaultColor(fileIco, theme)
            );

            const float textStartX = rowRect.x + 51.0f;
            const float availTextW = std::max(24.0f, rowRect.right() - rightReserve - textStartX);
            const float namePx = uiPx;
            const float nameLH = tr.lineHeight(namePx);
            const kit2d::Color nameCol = reviewed ? theme.textDisabled : theme.textPrimary;

            const float fullNameW = tr.measureWidth(fileName, namePx);
            const float drawNameW = std::min(fullNameW + 2.0f, availTextW);
            tr.drawTextFitted(
                g, fileName, textStartX, ry + (rowH - nameLH) * 0.5f,
                drawNameW, namePx, nameCol
            );

            // Smaller muted directory path, truncated from the left with "..." so the nearest folder stays visible
            const float pathStartX = textStartX + drawNameW + 7.0f;
            const float availPathW = (rowRect.right() - rightReserve) - pathStartX;
            if (!dirPath.empty() && availPathW >= 24.0f) {
                const float pathPx = std::max(9.0f, uiPx - 2.0f);
                const float pathLH = tr.lineHeight(pathPx);
                std::string shownPath = dirPath;
                if (tr.measureWidth(shownPath, pathPx) > availPathW) {
                    const float ellW = tr.measureWidth("...", pathPx);
                    const float suffixBudget = std::max(0.0f, availPathW - ellW);
                    std::size_t lo = 0;
                    std::size_t hi = dirPath.size();
                    while (lo < hi) {
                        const std::size_t mid = lo + (hi - lo) / 2;
                        if (tr.measureWidth(std::string_view(dirPath).substr(mid), pathPx) <= suffixBudget) {
                            hi = mid;
                        } else {
                            lo = mid + 1;
                        }
                    }
                    std::size_t cut = lo;
                    // Prefer starting cleanly at a path separator if one is just ahead
                    if (cut < dirPath.size()) {
                        const auto nextSlash = dirPath.find('/', cut);
                        if (nextSlash != std::string::npos && (nextSlash - cut) <= 3 && nextSlash + 1 < dirPath.size()) {
                            cut = nextSlash;
                        }
                    }
                    shownPath = (cut < dirPath.size()) ? ("..." + dirPath.substr(cut)) : "...";
                }
                tr.drawTextFitted(
                    g, shownPath, pathStartX, ry + (rowH - pathLH) * 0.5f + 0.5f,
                    availPathW, pathPx, theme.textDisabled
                );
            }
        }
    }

    // Splitter + Live Diff Viewer (only when embedded diff is enabled)
    g.setClipRect(&areaClip);
    if (renderEmbeddedDiff) {
        if (layout == Layout::SideBySide) {
            if (hoverSplit_ || draggingSplit_) {
                setColor(g, theme.focusRing);
                g.fillRect(kitui::draw::toIntRect({ listRect_.right() - 1.0f, bodyY, 2.0f, bodyH }));
            } else {
                setColor(g, theme.border);
                g.fillRect(kitui::draw::toIntRect({ listRect_.right(), bodyY, 1.0f, bodyH }));
            }
        } else {
            if (hoverSplit_ || draggingSplit_) {
                setColor(g, theme.focusRing);
                g.fillRect(kitui::draw::toIntRect({ area.x, listRect_.bottom() - 1.0f, area.w, 2.0f }));
            } else {
                setColor(g, theme.border);
                g.fillRect(kitui::draw::toIntRect({ area.x, listRect_.bottom(), area.w, 1.0f }));
            }
        }
        diffView_.render(g, theme, diffRect_);
    }

    g.setClipRect(&areaClip);
    // Floating History (Session mode) / Revisions (Git mode) dropdown
    historyRowRects_.clear();
    historyMenuRect_ = {};
    historyClearRowRect_ = {};
    if (historyMenuOpen_ && historyBtnRect_.w > 0.0f) {
        const float rowH = 26.0f;
        const float mw = std::min(300.0f, std::max(180.0f, area.w - 12.0f));
        if (mode_ == Mode::Git) {
            const std::size_t shownRevs = std::min<std::size_t>(gitRevisions_.size(), 14);
            const float extraH = (shownRevs == 0) ? rowH : 0.0f;
            const float mh = static_cast<float>(1 + shownRevs) * rowH + extraH + 8.0f;
            const float mx = std::clamp(historyBtnRect_.right() - mw, area.x + 6.0f, std::max(area.x + 6.0f, area.right() - mw - 6.0f));
            const float my = historyBtnRect_.bottom() + 4.0f;
            historyMenuRect_ = { mx, my, mw, mh };

            kitui::draw::drawElevation(g, theme, historyMenuRect_, 8.0f, kitui::ElevationEdge::All);
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(historyMenuRect_));
            setColor(g, theme.focusRing);
            g.drawRect(kitui::draw::toIntRect(historyMenuRect_));

            for (std::size_t r = 0; r < 1 + shownRevs; ++r) {
                const kitui::RectF rowR { mx + 4.0f, my + 4.0f + static_cast<float>(r) * rowH, mw - 8.0f, rowH - 2.0f };
                historyRowRects_.push_back(rowR);
                const bool selected = (r == 0 && !viewingGitRevIdx_.has_value()) ||
                    (r > 0 && viewingGitRevIdx_.has_value() && *viewingGitRevIdx_ == (r - 1));
                const bool hov = rowR.contains(lastMouseX_, lastMouseY_);
                if (hov || selected) {
                    setColor(g, hov ? theme.surfaceSelected : theme.surface);
                    g.fillRect(kitui::draw::toIntRect(rowR));
                }
                if (selected) {
                    setColor(g, r == 0 ? kit2d::Color { 74, 222, 128, 255 } : kit2d::Color { 251, 191, 36, 255 });
                    g.fillRect(kitui::draw::toIntRect({ rowR.x, rowR.y + 3.0f, 3.0f, rowR.h - 6.0f }));
                }
                if (r == 0) {
                    const std::string liveTxt = "Working Tree (HEAD)  ·  " + std::to_string(changedFiles_.size()) + " files";
                    tr.drawTextFitted(g, liveTxt, rowR.x + 10.0f, rowR.y + (rowR.h - uiLH) * 0.5f, rowR.w - 16.0f, uiPx, { 74, 222, 128, 255 });
                } else {
                    const auto& rev = gitRevisions_[r - 1];
                    const std::string rowTxt = rev.shortHash + "  " + rev.subject + "  (" + rev.relTime + ")";
                    tr.drawTextFitted(g, rowTxt, rowR.x + 10.0f, rowR.y + (rowR.h - uiLH) * 0.5f, rowR.w - 16.0f, uiPx,
                        selected ? theme.textPrimary : theme.textSecondary);
                }
            }
            if (shownRevs == 0) {
                const float emptyY = my + 4.0f + rowH;
                tr.drawTextFitted(g, "No Git commits found", mx + 12.0f, emptyY + (rowH - uiLH) * 0.5f, mw - 24.0f, uiPx, theme.textDisabled);
            }
        } else {
            const std::size_t shownSaved = std::min<std::size_t>(savedSessions_.size(), 12);
            const bool hasSaved = (shownSaved > 0);
            const float extraH = hasSaved ? (rowH + 6.0f) : rowH;
            const float mh = static_cast<float>(1 + shownSaved) * rowH + extraH + 8.0f;
            const float mx = std::clamp(historyBtnRect_.right() - mw, area.x + 6.0f, std::max(area.x + 6.0f, area.right() - mw - 6.0f));
            const float my = historyBtnRect_.bottom() + 4.0f;
            historyMenuRect_ = { mx, my, mw, mh };

            kitui::draw::drawElevation(g, theme, historyMenuRect_, 8.0f, kitui::ElevationEdge::All);
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(historyMenuRect_));
            setColor(g, theme.focusRing);
            g.drawRect(kitui::draw::toIntRect(historyMenuRect_));

            for (std::size_t r = 0; r < 1 + shownSaved; ++r) {
                const kitui::RectF rowR { mx + 4.0f, my + 4.0f + static_cast<float>(r) * rowH, mw - 8.0f, rowH - 2.0f };
                historyRowRects_.push_back(rowR);
                const bool selected = (r == 0 && !viewingArchivedIdx_.has_value()) ||
                    (r > 0 && viewingArchivedIdx_.has_value() && *viewingArchivedIdx_ == (r - 1));
                const bool hov = rowR.contains(lastMouseX_, lastMouseY_);
                if (hov || selected) {
                    setColor(g, hov ? theme.surfaceSelected : theme.surface);
                    g.fillRect(kitui::draw::toIntRect(rowR));
                }
                if (selected) {
                    setColor(g, r == 0 ? kit2d::Color { 74, 222, 128, 255 } : kit2d::Color { 251, 191, 36, 255 });
                    g.fillRect(kitui::draw::toIntRect({ rowR.x, rowR.y + 3.0f, 3.0f, rowR.h - 6.0f }));
                }
                if (r == 0) {
                    const std::string liveTxt = "Live (Current)  ·  " + std::to_string(changedFiles_.size()) + " files";
                    tr.drawTextFitted(g, liveTxt, rowR.x + 10.0f, rowR.y + (rowR.h - uiLH) * 0.5f, rowR.w - 16.0f, uiPx, { 74, 222, 128, 255 });
                } else {
                    const auto& s = savedSessions_[r - 1];
                    const std::string rowTxt = s.label + "  (" + std::to_string(s.files.size()) + "f  +" +
                        std::to_string(s.totalAdded) + " -" + std::to_string(s.totalRemoved) + ")";
                    tr.drawTextFitted(g, rowTxt, rowR.x + 10.0f, rowR.y + (rowR.h - uiLH) * 0.5f, rowR.w - 16.0f, uiPx,
                        selected ? theme.textPrimary : theme.textSecondary);
                }
            }

            const float footerTop = my + 4.0f + static_cast<float>(1 + shownSaved) * rowH;
            if (hasSaved) {
                setColor(g, theme.border);
                g.fillRect(kitui::draw::toIntRect({ mx + 6.0f, footerTop + 2.0f, mw - 12.0f, 1.0f }));
                historyClearRowRect_ = { mx + 4.0f, footerTop + 6.0f, mw - 8.0f, rowH - 2.0f };
                if (historyClearRowRect_.contains(lastMouseX_, lastMouseY_)) {
                    setColor(g, { theme.danger.r, theme.danger.g, theme.danger.b, 38 });
                    g.fillRect(kitui::draw::toIntRect(historyClearRowRect_));
                }
                tr.drawTextFitted(
                    g, "Clear History",
                    historyClearRowRect_.x + 10.0f,
                    historyClearRowRect_.y + (historyClearRowRect_.h - uiLH) * 0.5f,
                    historyClearRowRect_.w - 16.0f, uiPx, theme.danger
                );
            } else {
                tr.drawTextFitted(
                    g, "No saved sessions yet (.codeblast/history)",
                    mx + 12.0f, footerTop + (rowH - uiLH) * 0.5f,
                    mw - 24.0f, uiPx, theme.textDisabled
                );
            }
        }
    }

    tooltip_.render(g, theme, area);
    g.setClipRect(nullptr);
}

} // namespace codeblast
