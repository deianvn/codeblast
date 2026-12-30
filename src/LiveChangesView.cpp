#include "LiveChangesView.hpp"

#include "kitui/IconAtlas.hpp"
#include "kitui/TextRenderer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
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
        captureSessionBaselineAsync();
    }
}

LiveChangesView::~LiveChangesView() {
    jobs_.cancelAll();
}

void LiveChangesView::setWorkspaceRoot(const std::filesystem::path& root) {
    workspaceRoot_ = root;
    changedFiles_.clear();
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
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_.has_value()) {
            snap = std::move(pending_);
            pending_.reset();
        }
    }
    if (!snap.has_value()) return;

    auto incomingFiles = std::move(snap->files);
    if (incomingFiles.empty()) {
        changedFiles_.clear();
        deferredSortedFiles_.clear();
        hasDeferredOrder_ = false;
        selectedFileKey_.clear();
        stopMoviePlayback();
        seenChangeMtimes_.clear();
        obsSeqByPath_.clear();
        reviewedFiles_.clear();
        initialLivePollDone_ = true;
        if (lastRenderedDiffKey_ != "__empty__") {
            lastRenderedDiffKey_ = "__empty__";
            lastRenderedDiffContent_.clear();
            diffView_.setDiff("Live Diff", "Working tree is clean", "");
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

    if (!freshChanges.empty()) {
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

    if (!moviePlaying_ || snap->diffFileKey == selectedFileKey_) {
        const bool fileChanged = (snap->diffFileKey != lastRenderedDiffKey_);
        selectedFileKey_ = snap->diffFileKey;
        if (fileChanged || snap->diffContent != lastRenderedDiffContent_) {
            lastRenderedDiffKey_ = snap->diffFileKey;
            lastRenderedDiffContent_ = snap->diffContent;
            diffView_.setDiff(snap->diffTitle, snap->diffSubtitle, snap->diffContent);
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
        diffTxt = formatSyntheticDiff(f.displayPath, oldTxt, rd.text, ignoreWhitespace_);
    }
    const std::string subtitle = (mode_ == Mode::Git)
        ? ("Git diff HEAD (" + f.statusTag + ")")
        : ("Session live diff (" + f.statusTag + ")");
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
            return diffView_.estimateMovieDuration(activeLinesPerSec(), movieMinFileSec_);
        case 4: return std::max(movieMinFileSec_, 3.0f);
        case 5: return std::max(movieMinFileSec_, 5.0f);
        case 6: return 0.0f; // Manual
        default: return diffView_.estimateMovieDuration(movieLinesPerSec_, movieMinFileSec_);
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
    diffView_.setMovieAnimation(false, 0.0f, activeLinesPerSec());
}

void LiveChangesView::startSessionReplay() {
    if (changedFiles_.empty()) return;
    followPaused_ = false;
    pausedUpdateCount_ = 0;
    moviePlaylist_.clear();
    for (auto it = changedFiles_.rbegin(); it != changedFiles_.rend(); ++it) {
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
    std::optional<std::size_t> foundIdx;
    for (std::size_t i = 0; i < changedFiles_.size(); ++i) {
        if (changedFiles_[i].displayPath == key) {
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
    const float maxListScroll = std::max(0.0f, static_cast<float>(changedFiles_.size()) * rowH - listRect_.h + 8.0f);
    const float rowTop = static_cast<float>(*foundIdx) * rowH;
    const float rowBot = rowTop + rowH + 8.0f;
    const float curScroll = filesScrollY_.offset();
    if (listRect_.h > 0.0f) {
        if (rowTop < curScroll) filesScrollY_.jumpTo(rowTop, maxListScroll);
        else if (rowBot > curScroll + listRect_.h) filesScrollY_.jumpTo(rowBot - listRect_.h, maxListScroll);
    }

    triggerPoll();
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
        diffView_.setMovieAnimation(movieAnimateEdits_, elapsed, lps);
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
        diffView_.setMovieAnimation(false, 0.0f, activeLinesPerSec());
    }

    const float hdrH = 26.0f;
    const float movieBarH = 24.0f;
    const float topChromeH = hdrH + movieBarH;
    auto recomputeLayout = [&]() {
        const float bodyY = area.y + topChromeH;
        const float bodyH = std::max(60.0f, area.h - topChromeH);
        if (!showDiff_) {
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
    const float maxListScroll = std::max(0.0f, static_cast<float>(changedFiles_.size()) * rowH - listRect_.h + 8.0f);
    filesScrollY_.step(maxListScroll);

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
                if (idx < changedFiles_.size()) hoveredFileIdx_ = idx;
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
        if (nextBtnRect_.contains(ptr->x, ptr->y) && !changedFiles_.empty()) {
            if (moviePlaying_) {
                advanceMovieSlide();
            } else {
                std::size_t idx = 0;
                for (std::size_t i = 0; i < changedFiles_.size(); ++i) {
                    if (changedFiles_[i].displayPath == selectedFileKey_) { idx = i; break; }
                }
                const std::size_t next = (idx > 0) ? (idx - 1) : 0;
                if (next > 0) autoSelectLatest_ = false;
                selectedFileKey_ = changedFiles_[next].displayPath;
                triggerPoll();
            }
            consumed = true;
            continue;
        }
        if (prevBtnRect_.contains(ptr->x, ptr->y) && !changedFiles_.empty()) {
            if (moviePlaying_) {
                stepPrevMovieSlide();
            } else {
                std::size_t idx = 0;
                for (std::size_t i = 0; i < changedFiles_.size(); ++i) {
                    if (changedFiles_[i].displayPath == selectedFileKey_) { idx = i; break; }
                }
                const std::size_t prev = std::min(changedFiles_.size() - 1, idx + 1);
                if (prev > 0) autoSelectLatest_ = false;
                selectedFileKey_ = changedFiles_[prev].displayPath;
                triggerPoll();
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
            stopMoviePlayback();
            seenChangeMtimes_.clear();
            obsSeqByPath_.clear();
            reviewedFiles_.clear();
            followPaused_ = false;
            pausedUpdateCount_ = 0;
            initialLivePollDone_ = false;
            lastRenderedDiffKey_.clear();
            lastRenderedDiffContent_.clear();
            triggerPoll();
            consumed = true;
            continue;
        }
        if (resetBtnRect_.contains(ptr->x, ptr->y) && mode_ == Mode::Session) {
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
            for (const auto& f : changedFiles_) {
                if (f.displayPath == selectedFileKey_) {
                    onOpenFile_(f.fullPath);
                    consumed = true;
                    break;
                }
            }
            continue;
        }
        if (nowHoverList && hoveredFileIdx_.has_value()) {
            const auto& f = changedFiles_[*hoveredFileIdx_];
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
            if (selectedFileKey_ != f.displayPath) {
                selectedFileKey_ = f.displayPath;
                triggerPoll();
            }
            consumed = true;
            continue;
        }
    }
    (void)sawPointer;

    // Keyboard triage navigation when focused
    if (hasFocus && !changedFiles_.empty()) {
        std::optional<std::size_t> curOpt;
        for (std::size_t i = 0; i < changedFiles_.size(); ++i) {
            if (changedFiles_[i].displayPath == selectedFileKey_) {
                curOpt = i;
                break;
            }
        }
        const std::size_t pageRows = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::max(1.0f, std::floor(listRect_.h / rowH))) - 1
        );
        auto selectIdx = [&](std::size_t idx) {
            idx = std::min(idx, changedFiles_.size() - 1);
            stopMoviePlayback();
            if (idx > 0) followPaused_ = true;
            const auto& f = changedFiles_[idx];
            const float rowTop = static_cast<float>(idx) * rowH;
            const float rowBot = rowTop + rowH + 8.0f;
            const float curScroll = filesScrollY_.offset();
            if (rowTop < curScroll) filesScrollY_.jumpTo(rowTop, maxListScroll);
            else if (rowBot > curScroll + listRect_.h) filesScrollY_.jumpTo(rowBot - listRect_.h, maxListScroll);
            if (selectedFileKey_ != f.displayPath) {
                selectedFileKey_ = f.displayPath;
                triggerPoll();
            }
        };

        for (const auto& ev : frame.controls) {
            const auto* k = std::get_if<kit2d::KeyEvent>(&ev);
            if (!k || !k->pressed) continue;
            const std::size_t curIdx = curOpt.value_or(0);
            if (k->key == kit2d::Key::Down || k->key == kit2d::Key::J) {
                selectIdx(curOpt.has_value() ? std::min(changedFiles_.size() - 1, curIdx + 1) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::Up || k->key == kit2d::Key::K) {
                selectIdx(curOpt.has_value() ? (curIdx > 0 ? curIdx - 1 : 0) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::PageDown) {
                selectIdx(std::min(changedFiles_.size() - 1, curIdx + pageRows));
                consumed = true;
            } else if (k->key == kit2d::Key::PageUp) {
                selectIdx((curIdx > pageRows) ? (curIdx - pageRows) : 0);
                consumed = true;
            } else if (k->key == kit2d::Key::Home) {
                selectIdx(0);
                consumed = true;
            } else if (k->key == kit2d::Key::End) {
                selectIdx(changedFiles_.size() - 1);
                consumed = true;
            } else if (k->key == kit2d::Key::N) {
                stopMoviePlayback();
                diffView_.jumpToNextHunk();
                consumed = true;
            } else if (k->key == kit2d::Key::P) {
                stopMoviePlayback();
                diffView_.jumpToPrevHunk();
                consumed = true;
            } else if (k->key == kit2d::Key::S) {
                if (moviePlaying_) {
                    stopMoviePlayback();
                    consumed = true;
                }
            } else if (k->key == kit2d::Key::R) {
                const auto& key = changedFiles_[curIdx].displayPath;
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
                openDiffForFile(changedFiles_[curIdx]);
                consumed = true;
            }
        }
    }

    if (showDiff_ && diffRect_.h > 20.0f && diffRect_.w > 20.0f && !draggingSplit_) {
        diffView_.handleFrame(diffRect_, frame);
        // Never fight manual scrolling: pause auto-follow when user scrolls the diff!
        if (diffView_.consumeUserScrolled()) {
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

    // Row 1: Header Bar
    const float hdrH = 26.0f;
    const kitui::RectF hdrRect { area.x, area.y, area.w, hdrH };
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(hdrRect));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ hdrRect.x, hdrRect.bottom() - 1.0f, hdrRect.w, 1.0f }));

    auto drawIconBtn = [&](kitui::RectF r, kitui::IconId icon, bool highlighted, kit2d::Color iconCol, bool enabled = true) {
        const bool hovered = enabled && r.contains(lastMouseX_, lastMouseY_);
        setColor(g, highlighted ? theme.surfaceSelected : (hovered ? theme.surfaceElevated : theme.badgeBg));
        g.fillRect(kitui::draw::toIntRect(r));
        setColor(g, (highlighted || hovered) ? theme.focusRing : theme.border);
        g.drawRect(kitui::draw::toIntRect(r));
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
        setColor(g, highlighted ? theme.surfaceSelected : (hovered ? theme.surfaceElevated : theme.badgeBg));
        g.fillRect(kitui::draw::toIntRect(r));
        setColor(g, (highlighted || hovered) ? theme.focusRing : theme.border);
        g.drawRect(kitui::draw::toIntRect(r));
        const float icoSz = 13.0f;
        kitui::IconAtlas::instance().draw(
            g, icon,
            r.x + 5.0f,
            r.y + (r.h - icoSz) * 0.5f,
            icoSz, enabled ? iconCol : theme.textDisabled
        );
        tr.drawTextFitted(
            g, label,
            r.x + 5.0f + icoSz + 4.0f,
            r.y + (r.h - uiLH) * 0.5f,
            std::max(0.0f, r.w - (5.0f + icoSz + 8.0f)),
            uiPx, enabled ? textCol : theme.textDisabled
        );
    };

    refreshBtnRect_ = { hdrRect.right() - 25.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
    drawIconBtn(refreshBtnRect_, kitui::IconId::ToolbarRefresh, false, theme.accent);

    float bx = refreshBtnRect_.x - 4.0f;
    if (!selectedFileKey_.empty() && onOpenFile_) {
        openFileBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
        drawIconBtn(openFileBtnRect_, kitui::IconId::ActionOpenFile, false, theme.accent);
        bx = openFileBtnRect_.x - 4.0f;
    } else {
        openFileBtnRect_ = {};
    }

    if (!selectedFileKey_.empty()) {
        const bool confirmingRevert = (revertConfirmKey_ == selectedFileKey_);
        if (confirmingRevert) {
            revertBtnRect_ = { bx - 72.0f, hdrRect.y + 3.0f, 72.0f, 20.0f };
            drawIconChip(revertBtnRect_, kitui::IconId::ActionRevert, "Confirm?", true, theme.danger, theme.danger);
        } else {
            revertBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
            drawIconBtn(revertBtnRect_, kitui::IconId::ActionRevert, false, theme.danger);
        }
        bx = revertBtnRect_.x - 4.0f;

        copyBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
        drawIconBtn(copyBtnRect_, kitui::IconId::ActionCopy, false, theme.textPrimary);
        bx = copyBtnRect_.x - 4.0f;
    } else {
        revertBtnRect_ = {};
        copyBtnRect_ = {};
    }

    diffToggleBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
    drawIconBtn(
        diffToggleBtnRect_, kitui::IconId::ToolbarDiff, showDiff_,
        showDiff_ ? kit2d::Color { 251, 191, 36, 255 } : theme.textSecondary
    );
    bx = diffToggleBtnRect_.x - 4.0f;

    wsBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
    drawIconBtn(
        wsBtnRect_, kitui::IconId::ActionWhitespace, ignoreWhitespace_,
        ignoreWhitespace_ ? theme.accent : theme.textSecondary
    );
    bx = wsBtnRect_.x - 4.0f;

    filterBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
    drawIconBtn(
        filterBtnRect_, kitui::IconId::ActionFilter, sourceOnlyFilter_,
        sourceOnlyFilter_ ? theme.accent : theme.textSecondary
    );
    bx = filterBtnRect_.x - 4.0f;

    const bool followActive = autoSelectLatest_ && !followPaused_;
    autoBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
    drawIconBtn(
        autoBtnRect_, kitui::IconId::ActionFollow, followActive,
        followActive ? kit2d::Color { 74, 222, 128, 255 } : theme.textSecondary
    );
    bx = autoBtnRect_.x - 4.0f;

    if (mode_ == Mode::Session) {
        resetBtnRect_ = { bx - 22.0f, hdrRect.y + 3.0f, 22.0f, 20.0f };
        drawIconBtn(resetBtnRect_, kitui::IconId::ActionReset, false, { 251, 191, 36, 255 });
        bx = resetBtnRect_.x - 4.0f;
    } else {
        resetBtnRect_ = {};
    }

    const bool isSessionMode = (mode_ == Mode::Session);
    modeBtnRect_ = { bx - 68.0f, hdrRect.y + 3.0f, 68.0f, 20.0f };
    drawIconChip(
        modeBtnRect_,
        isSessionMode ? kitui::IconId::ActionSession : kitui::IconId::ActionGitBranch,
        isSessionMode ? "Session" : "Git",
        true,
        isSessionMode ? theme.accent : kit2d::Color { 192, 132, 252, 255 },
        theme.textPrimary
    );

    // Total session churn summary in header title
    std::size_t totalAdd = 0, totalRem = 0;
    for (const auto& f : changedFiles_) {
        totalAdd += f.addedLines;
        totalRem += f.removedLines;
    }
    const float titleMaxW = std::max(0.0f, modeBtnRect_.x - hdrRect.x - 14.0f);
    if (titleMaxW >= 24.0f) {
        std::string hdrTitle = "Changes (" + std::to_string(changedFiles_.size()) + ")";
        if (totalAdd > 0 || totalRem > 0) {
            hdrTitle += "   +" + std::to_string(totalAdd) + " -" + std::to_string(totalRem);
        }
        if (!transientNotice_.empty()) {
            hdrTitle += "   |   " + transientNotice_;
        }
        tr.drawTextFitted(g, hdrTitle, hdrRect.x + 8.0f, hdrRect.y + (hdrH - uiLH) * 0.5f, titleMaxW, uiPx, theme.textPrimary);
    }

    // Row 2: Movie / Replay Control Bar
    const float movieBarH = 24.0f;
    const float topChromeH = hdrH + movieBarH;
    const kitui::RectF movieRect { area.x, hdrRect.bottom(), area.w, movieBarH };
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(movieRect));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ movieRect.x, movieRect.bottom() - 1.0f, movieRect.w, 1.0f }));

    const float mBtnY = movieRect.y + 2.0f;
    const float mBtnH = 19.0f;
    const bool hasFiles = !changedFiles_.empty();
    replayBtnRect_ = { movieRect.x + 6.0f, mBtnY, 24.0f, mBtnH };
    drawIconBtn(
        replayBtnRect_,
        moviePlaying_ ? kitui::IconId::ActionStop : kitui::IconId::ActionPlay,
        moviePlaying_,
        moviePlaying_ ? theme.danger : kit2d::Color { 74, 222, 128, 255 },
        hasFiles
    );

    float mx = replayBtnRect_.right() + 4.0f;
    if (moviePlaying_) {
        skipBtnRect_ = { mx, mBtnY, 24.0f, mBtnH };
        drawIconBtn(skipBtnRect_, kitui::IconId::ActionSkip, false, { 251, 191, 36, 255 }, true);
        mx = skipBtnRect_.right() + 4.0f;
    } else {
        skipBtnRect_ = {};
    }

    speedBtnRect_ = { mx, mBtnY, 68.0f, mBtnH };
    drawIconChip(
        speedBtnRect_,
        kitui::IconId::ActionSpeed,
        movieDurationLabel(),
        (moviePacingIndex_ <= 3 || moviePacingIndex_ == 6),
        theme.accent,
        theme.textPrimary,
        true
    );

    prevBtnRect_ = { speedBtnRect_.right() + 4.0f, mBtnY, 22.0f, mBtnH };
    drawIconBtn(prevBtnRect_, kitui::IconId::ActionPrev, false, theme.textPrimary, hasFiles);

    nextBtnRect_ = { prevBtnRect_.right() + 2.0f, mBtnY, 22.0f, mBtnH };
    drawIconBtn(nextBtnRect_, kitui::IconId::ActionNext, false, theme.textPrimary, hasFiles);

    float statusX = nextBtnRect_.right() + 8.0f;
    if (followPaused_ && pausedUpdateCount_ > 0) {
        const std::string pillTxt = "Follow paused (" + std::to_string(pausedUpdateCount_) + " new) — Resume";
        const float pillW = std::min(220.0f, tr.measureWidth(pillTxt, uiPx) + 16.0f);
        resumeFollowBtnRect_ = { statusX, mBtnY, pillW, mBtnH };
        setColor(g, { 251, 191, 36, 36 });
        g.fillRect(kitui::draw::toIntRect(resumeFollowBtnRect_));
        setColor(g, { 251, 191, 36, 200 });
        g.drawRect(kitui::draw::toIntRect(resumeFollowBtnRect_));
        tr.drawTextFitted(
            g, pillTxt, resumeFollowBtnRect_.x + 7.0f,
            resumeFollowBtnRect_.y + (mBtnH - uiLH) * 0.5f,
            pillW - 12.0f, uiPx, { 251, 191, 36, 255 }
        );
        statusX = resumeFollowBtnRect_.right() + 10.0f;
    } else {
        resumeFollowBtnRect_ = {};
    }

    const float statusW = std::max(0.0f, movieRect.right() - statusX - 8.0f);
    if (statusW >= 24.0f) {
        std::string movieStatus;
        kit2d::Color statusCol = theme.textDisabled;
        if (moviePlaying_) {
            const std::size_t stepNum = moviePlaylistIdx_ + 1;
            const std::size_t totalSteps = std::max<std::size_t>(1, moviePlaylist_.size());
            movieStatus = (movieIsReplay_ ? "Replay " : "Live ") +
                std::to_string(stepNum) + "/" + std::to_string(totalSteps) +
                (isManualMoviePacing() ? " (Manual)" : "  |  S: Skip  N/P: Hunk  R: Reviewed");
            statusCol = theme.accent;
        } else if (!changedFiles_.empty()) {
            movieStatus = "J/K: Files  N/P: Hunks  R: Reviewed  F: Follow  Enter: Diff Tab";
            statusCol = theme.textSecondary;
        } else {
            movieStatus = "Movie: waiting for edits";
        }
        tr.drawTextFitted(g, movieStatus, statusX, movieRect.y + (movieBarH - uiLH) * 0.5f, statusW, uiPx, statusCol);
    }

    if (moviePlaying_ && movieProgress_ > 0.0f) {
        const float progW = std::max(2.0f, movieRect.w * movieProgress_);
        setColor(g, theme.accent);
        g.fillRect(kitui::draw::toIntRect({ movieRect.x, movieRect.bottom() - 2.0f, progW, 2.0f }));
    }

    // Body layout (Stacked vs SideBySide)
    const float bodyY = area.y + topChromeH;
    const float bodyH = std::max(60.0f, area.h - topChromeH);
    if (!showDiff_) {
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
    if (changedFiles_.empty()) {
        tr.drawTextFitted(
            g, "No changes yet. Edits appear here live.",
            listRect_.x + 10.0f, listRect_.y + 12.0f,
            listRect_.w - 20.0f, uiPx, theme.textDisabled
        );
    } else {
        const float rowH = 26.0f;
        for (std::size_t i = 0; i < changedFiles_.size(); ++i) {
            const float ry = listRect_.y + 4.0f + static_cast<float>(i) * rowH - filesScrollY_.offset();
            if (ry + rowH < listRect_.y || ry > listRect_.bottom()) continue;

            const auto& f = changedFiles_[i];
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

            const kit2d::Color nameCol = reviewed
                ? theme.textDisabled
                : (sel ? theme.textPrimary : theme.textSecondary);
            tr.drawTextFitted(
                g, f.displayPath, rowRect.x + 36.0f, ry + (rowH - uiLH) * 0.5f,
                std::max(24.0f, rowRect.w - 38.0f - rightReserve), uiPx, nameCol
            );
        }
    }

    // Splitter + Live Diff Viewer
    g.setClipRect(&areaClip);
    if (showDiff_) {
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
    tooltip_.render(g, theme, area);
    g.setClipRect(nullptr);
}

} // namespace codeblast
