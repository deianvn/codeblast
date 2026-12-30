#pragma once

#include "GitViews.hpp"
#include "kitstate/JobLauncher.hpp"
#include "kitui/SmoothScroll.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Tooltip.hpp"
#include "kitui/Types.hpp"
#include "kitui/Widgets.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace codeblast {

struct LiveChangedFile {
    std::string statusTag; // "M", "A", "D", "?", "R"
    std::string displayPath;
    std::filesystem::path repoRoot;
    std::string repoRelPath;
    std::filesystem::path fullPath;
    std::filesystem::file_time_type mtime {};
    std::uint64_t obsSeq { 0 };
    std::size_t addedLines { 0 };
    std::size_t removedLines { 0 };
    bool updatedWhileFrozen { false };
};

struct GitRevisionEntry {
    std::string shortHash;
    std::string subject;
    std::string relTime;
    std::filesystem::path repoRoot;
};

struct SavedLiveSession {
    std::string id; // filename stem inside <workspace>/.codeblast/history/
    std::string label;
    std::string agentName;
    std::size_t totalAdded { 0 };
    std::size_t totalRemoved { 0 };
    std::vector<LiveChangedFile> files;
    std::unordered_map<std::string, std::string> diffsByPath;
};

// Full-screen Live Changes + Live Diff + Movie/Replay inspector.
class LiveChangesView {
public:
    enum class Layout : std::uint8_t {
        Stacked = 0,
        SideBySide
    };

    using OpenFileCallback = std::function<void(const std::filesystem::path&)>;
    using OpenDiffCallback = std::function<void(const std::string& fileKey, const std::string& title, const std::string& subtitle, const std::string& unifiedDiff)>;
    using LivePreviewCallback = std::function<void(const std::string& fileKey, const std::string& title, const std::string& subtitle, const std::string& unifiedDiff, bool activateTab)>;

    explicit LiveChangesView(std::filesystem::path workspaceRoot = {});
    ~LiveChangesView();

    LiveChangesView(const LiveChangesView&) = delete;
    LiveChangesView& operator=(const LiveChangesView&) = delete;

    void setWorkspaceRoot(const std::filesystem::path& root);
    void ensureBaselineCaptured();
    void pollNow();

    // When true, LiveChangesView renders only the changed-files list & compact controls
    // (designed for the docked Left panel) and routes live diff previews to the reusable editor tab.
    void setListOnlyMode(bool listOnly) noexcept { listOnlyMode_ = listOnly; }
    bool isListOnlyMode() const noexcept { return listOnlyMode_; }
    void setExternalDiffView(CodeDiffView* view) noexcept { externalDiffView_ = view; }

    // Called when an AI agent starts a new turn: archives current non-empty session for rewatch
    // and automatically resets the Session baseline for the new turn.
    void beginNewAiTurn(const std::string& agentName);
    void onAiTurnFinished(const std::string& agentName);
    std::size_t savedSessionCount() const noexcept { return savedSessions_.size(); }

    void setOnOpenFile(OpenFileCallback cb) { onOpenFile_ = std::move(cb); }
    void setOnOpenDiff(OpenDiffCallback cb) { onOpenDiff_ = std::move(cb); }
    void setOnLivePreview(LivePreviewCallback cb) { onLivePreview_ = std::move(cb); }

    void setMovieConfig(float linesPerSec, float minFileSec, bool animateEdits) noexcept;
    float movieLinesPerSec() const noexcept { return movieLinesPerSec_; }
    float movieMinFileSec() const noexcept { return movieMinFileSec_; }
    bool movieAnimateEdits() const noexcept { return movieAnimateEdits_; }

    std::size_t changedFileCount() const noexcept { return changedFiles_.size(); }
    bool isMoviePlaying() const noexcept { return moviePlaying_; }
    kit2d::SystemCursor desiredCursor() const noexcept;

    bool handleFrame(kitui::RectF area, const kit2d::EventFrame& frame, Layout layout, bool hasFocus);
    void render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area, Layout layout, bool hasFocus);

private:
    enum class Mode : std::uint8_t { Session = 0, Git };

    struct SessionBaselineEntry {
        std::filesystem::file_time_type mtime {};
        std::uintmax_t size { 0 };
        std::string content;
        bool contentLoaded { false };
    };

    struct PendingSnapshot {
        std::vector<LiveChangedFile> files;
        std::string diffFileKey;
        std::string diffTitle;
        std::string diffSubtitle;
        std::string diffContent;
    };

    void captureSessionBaselineAsync();
    void archiveCurrentSessionIfNonEmpty(const std::string& fallbackAgent);
    void loadSavedSessionsFromDisk();
    void saveSessionToDisk(const SavedLiveSession& session) const;
    void clearSavedHistory();
    void selectArchivedSession(std::optional<std::size_t> idx);
    void refreshGitRevisionsAsync();
    void loadGitRevisionAsync(const GitRevisionEntry& rev);
    void selectGitRevision(std::optional<std::size_t> idx);
    void triggerPoll();
    void applyPendingSnapshot();
    void openDiffForFile(const LiveChangedFile& f);
    void emitLivePreview(const std::string& fileKey, const std::string& title, const std::string& subtitle, const std::string& diffContent, bool activateTab);
    CodeDiffView& activeDiffView() noexcept { return (listOnlyMode_ && externalDiffView_) ? *externalDiffView_ : diffView_; }
    const CodeDiffView& activeDiffView() const noexcept { return (listOnlyMode_ && externalDiffView_) ? *externalDiffView_ : diffView_; }
    void revertSelectedFile();
    void copySelectedPathToClipboard();
    const std::vector<LiveChangedFile>& displayedFiles() const noexcept;

    void startSessionReplay();
    void stopMoviePlayback();
    void showMoviePlaylistIndex(std::size_t idx);
    void advanceMovieSlide();
    void stepPrevMovieSlide();
    bool isManualMoviePacing() const noexcept { return moviePacingIndex_ == 6; }
    float activeLinesPerSec() const noexcept;
    float currentMovieSlideDurationSec() const noexcept;
    std::string movieDurationLabel() const;

    std::filesystem::path workspaceRoot_;
    OpenFileCallback onOpenFile_;
    OpenDiffCallback onOpenDiff_;
    LivePreviewCallback onLivePreview_;
    bool listOnlyMode_ { false };
    CodeDiffView* externalDiffView_ { nullptr };

    Mode mode_ { Mode::Session };
    bool autoSelectLatest_ { true };
    bool showDiff_ { true };
    bool sourceOnlyFilter_ { true };
    bool ignoreWhitespace_ { false };
    bool followPaused_ { false };
    std::size_t pausedUpdateCount_ { 0 };
    bool listHovered_ { false };
    std::vector<LiveChangedFile> deferredSortedFiles_;
    bool hasDeferredOrder_ { false };

    // 2-click safe Revert confirmation
    std::string revertConfirmKey_;
    std::chrono::steady_clock::time_point revertConfirmTime_ {};
    std::string transientNotice_;
    std::chrono::steady_clock::time_point transientNoticeTime_ {};

    // Split ratios for both layouts
    float stackedListRatio_ { 0.36f };
    float sideBySideListRatio_ { 0.30f };
    bool draggingSplit_ { false };
    bool hoverSplit_ { false };
    bool prevLeftDown_ { false };
    Layout lastLayout_ { Layout::SideBySide };

    std::string lastClickedFileKey_;
    std::chrono::steady_clock::time_point lastFileClickTime_ {};

    // Movie / Replay playback state
    // Pacing index: 0=Configured l/s (default 5 l/s), 1=3 l/s, 2=8 l/s, 3=12 l/s, 4=3s, 5=5s, 6=Manual
    float movieLinesPerSec_ { 5.0f };
    float movieMinFileSec_ { 2.0f };
    bool movieAnimateEdits_ { true };
    int moviePacingIndex_ { 0 };
    bool moviePlaying_ { false };
    bool movieIsReplay_ { false };
    bool initialLivePollDone_ { false };
    std::size_t moviePlaylistIdx_ { 0 };
    float movieProgress_ { 0.0f };
    std::chrono::steady_clock::time_point movieSlideStart_ {};
    std::vector<std::string> moviePlaylist_;
    std::unordered_map<std::string, std::filesystem::file_time_type> seenChangeMtimes_;
    std::unordered_map<std::string, std::uint64_t> obsSeqByPath_;
    std::uint64_t nextObsSeq_ { 1 };
    std::unordered_set<std::string> reviewedFiles_;

    kitstate::JobLauncher jobs_;
    std::mutex mutex_;
    std::optional<PendingSnapshot> pending_;
    std::chrono::steady_clock::time_point lastPollTime_ {};

    std::vector<LiveChangedFile> changedFiles_;
    std::vector<SavedLiveSession> savedSessions_;
    std::optional<std::size_t> viewingArchivedIdx_;
    std::vector<GitRevisionEntry> gitRevisions_;
    std::optional<std::size_t> viewingGitRevIdx_;
    std::optional<SavedLiveSession> activeGitRevisionSession_;
    std::optional<std::vector<GitRevisionEntry>> pendingGitRevisions_;
    std::optional<SavedLiveSession> pendingGitRevisionSession_;
    std::string currentSessionAgent_ { "Session" };
    std::size_t sessionCounter_ { 1 };
    bool historyMenuOpen_ { false };
    kitui::RectF historyBtnRect_ {};
    kitui::RectF historyMenuRect_ {};
    kitui::RectF historyClearRowRect_ {};
    std::vector<kitui::RectF> historyRowRects_;
    std::string selectedFileKey_;
    std::string lastRenderedDiffKey_;
    std::string lastRenderedDiffContent_;
    std::unordered_map<std::string, SessionBaselineEntry> sessionBaseline_;
    bool sessionBaselineReady_ { false };
    std::optional<std::size_t> hoveredFileIdx_;
    kitui::SmoothScroll filesScrollY_;
    CodeDiffView diffView_;
    kitui::TooltipController tooltip_;

    // Cached interactive rects
    kitui::RectF modeBtnRect_ {};
    kitui::RectF resetBtnRect_ {};
    kitui::RectF filterBtnRect_ {};
    kitui::RectF wsBtnRect_ {};
    kitui::RectF autoBtnRect_ {};
    kitui::RectF diffToggleBtnRect_ {};
    kitui::RectF copyBtnRect_ {};
    kitui::RectF revertBtnRect_ {};
    kitui::RectF openFileBtnRect_ {};
    kitui::RectF refreshBtnRect_ {};
    kitui::RectF replayBtnRect_ {};
    kitui::RectF skipBtnRect_ {};
    kitui::RectF speedBtnRect_ {};
    kitui::RectF prevBtnRect_ {};
    kitui::RectF nextBtnRect_ {};
    kitui::RectF resumeFollowBtnRect_ {};
    kitui::RectF splitRect_ {};
    kitui::RectF listRect_ {};
    kitui::RectF diffRect_ {};
    float lastMouseX_ { -1000.0f };
    float lastMouseY_ { -1000.0f };
};

} // namespace codeblast
