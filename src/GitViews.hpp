#pragma once

#include "kitui/SmoothScroll.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Widgets.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace codeblast {

enum class DiffLineKind : std::uint8_t {
    FileHeader = 0,
    HunkHeader,
    Context,
    Added,
    Removed,
    Info
};

struct DiffLine {
    DiffLineKind kind { DiffLineKind::Context };
    int oldLine { 0 };
    int newLine { 0 };
    std::string text;
};

// Interactive unified code diff viewer with dual line-number gutters,
// syntax/change color coding, smooth scrolling, and a header bar.
class CodeDiffView {
public:
    void setDiff(std::string title, std::string subtitle, std::string_view unifiedDiff);
    void setMovieAnimation(bool active, float elapsedSec, float linesPerSec) noexcept;
    float estimateMovieDuration(float linesPerSec, float minFileSec) const noexcept;
    bool isNewFileDiff() const noexcept { return isNewFileDiff_; }
    bool consumeUserScrolled() noexcept;
    void jumpToNextHunk() noexcept;
    void jumpToPrevHunk() noexcept;

    void handleFrame(kitui::RectF area, const kit2d::EventFrame& frame);
    void render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);

    const std::string& title() const noexcept { return title_; }
    const std::string& subtitle() const noexcept { return subtitle_; }
    const std::vector<DiffLine>& lines() const noexcept { return lines_; }
    std::size_t addedCount() const noexcept { return addedCount_; }
    std::size_t removedCount() const noexcept { return removedCount_; }

private:
    struct DiffChangeGroup {
        std::size_t startIdx { 0 };
        std::size_t endIdx { 0 };
        std::size_t removedCount { 0 };
        std::size_t addedCount { 0 };
        float weightedAdded { 0.0f };
    };

    float effectiveLpsForFile(float baseLps) const noexcept;

    std::string title_ { "Diff" };
    std::string subtitle_;
    std::vector<DiffLine> lines_;
    std::vector<DiffChangeGroup> changeGroups_;
    float totalWeightedAdded_ { 0.0f };
    bool isNewFileDiff_ { false };
    std::size_t addedCount_ { 0 };
    std::size_t removedCount_ { 0 };

    bool movieAnimActive_ { false };
    float movieAnimElapsed_ { 0.0f };
    float movieAnimLps_ { 5.0f };
    bool userScrolled_ { false };
    float lastRowH_ { 19.0f };

    kitui::SmoothScroll scrollY_;
    kitui::RectF bodyRect_ {};
};

struct GitCommitEntry {
    std::string hash;
    std::string date;
    std::string author;
    std::string subject;
};

// Scrollable Git commit history list with hover highlight, selection, and click-to-diff.
class GitHistoryView {
public:
    void setHistory(
        std::filesystem::path targetPath,
        std::filesystem::path repoDir,
        std::string_view formattedLog
    );

    // Returns the clicked commit when the user clicks a row to inspect its diff.
    std::optional<GitCommitEntry> handleFrame(kitui::RectF area, const kit2d::EventFrame& frame);
    void render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);

    const std::filesystem::path& targetPath() const noexcept { return targetPath_; }
    const std::filesystem::path& repoDir() const noexcept { return repoDir_; }
    const std::vector<GitCommitEntry>& commits() const noexcept { return commits_; }
    std::optional<std::size_t> selectedIndex() const noexcept { return selectedIndex_; }

private:
    std::filesystem::path targetPath_;
    std::filesystem::path repoDir_;
    std::vector<GitCommitEntry> commits_;
    std::string emptyMessage_ { "No git history loaded. Right-click a file or folder -> Git -> History (Log)." };
    std::optional<std::size_t> hoveredIndex_;
    std::optional<std::size_t> selectedIndex_;

    kitui::SmoothScroll scrollY_;
    kitui::RectF listRect_ {};
    static constexpr float kHeaderH = 26.0f;
    static constexpr float kRowH = 28.0f;
};

} // namespace codeblast
