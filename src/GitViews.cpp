#include "GitViews.hpp"

#include "kitui/TextRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace codeblast {
namespace {

bool g_diffSyntaxHighlightEnabled = true;

kit2d::Color diffSyntaxTokenColor(kitui::TokenKind kind, const kitui::Theme& theme) noexcept {
    switch (kind) {
        case kitui::TokenKind::Keyword:      return theme.syntax.keyword;
        case kitui::TokenKind::Type:         return theme.syntax.type;
        case kitui::TokenKind::String:       return theme.syntax.stringLit;
        case kitui::TokenKind::Comment:      return theme.syntax.comment;
        case kitui::TokenKind::Number:       return theme.syntax.number;
        case kitui::TokenKind::Preprocessor: return theme.syntax.preprocessor;
        case kitui::TokenKind::Function:     return theme.syntax.function;
        case kitui::TokenKind::Plain:        return theme.syntax.plain;
    }
    return theme.syntax.plain;
}

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

bool isLightTheme(const kitui::Theme& theme) {
    return (static_cast<int>(theme.background.r) +
            static_cast<int>(theme.background.g) +
            static_cast<int>(theme.background.b)) > 384;
}

// Parse "@@ -oldStart[,oldCount] +newStart[,newCount] @@..."
bool parseHunkHeader(std::string_view line, int& oldStart, int& newStart) {
    const auto minusPos = line.find('-');
    const auto plusPos = line.find('+', minusPos == std::string_view::npos ? 0 : minusPos);
    if (minusPos == std::string_view::npos || plusPos == std::string_view::npos) {
        return false;
    }
    auto parseInt = [](std::string_view sv, std::size_t pos) -> int {
        int val = 0;
        bool any = false;
        while (pos < sv.size() && sv[pos] >= '0' && sv[pos] <= '9') {
            val = val * 10 + (sv[pos] - '0');
            any = true;
            ++pos;
        }
        return any ? val : 1;
    };
    oldStart = parseInt(line, minusPos + 1);
    newStart = parseInt(line, plusPos + 1);
    return true;
}

std::string expandTabs(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (char ch : in) {
        if (ch == '\t') {
            out.append("    ");
        } else if (ch != '\r') {
            out.push_back(ch);
        }
    }
    return out;
}

// Low-signal boilerplate/blank lines advance 4x faster during animated reveal
// so screen time focuses on real declarations and logic blocks.
float lineRevealWeight(std::string_view text) noexcept {
    std::size_t s = 0;
    while (s < text.size() && (text[s] == ' ' || text[s] == '\t')) ++s;
    std::size_t e = text.size();
    while (e > s && (text[e - 1] == ' ' || text[e - 1] == '\t')) --e;
    const std::string_view t = text.substr(s, e - s);
    if (t.empty()) return 0.20f;
    if (t == "{" || t == "}" || t == "};" || t == ");" || t == "}," || t == "public:" || t == "private:" || t == "protected:") {
        return 0.25f;
    }
    if (t.rfind("#include", 0) == 0 || t.rfind("#pragma", 0) == 0 ||
        t.rfind("import ", 0) == 0 || t.rfind("using ", 0) == 0 ||
        t.rfind("//", 0) == 0 || t.rfind("/*", 0) == 0 || t.rfind("*", 0) == 0) {
        return 0.35f;
    }
    return 1.0f;
}

} // namespace

// ============================================================================
// CodeDiffView
// ============================================================================

void CodeDiffView::setGlobalSyntaxHighlightEnabled(bool enabled) noexcept {
    g_diffSyntaxHighlightEnabled = enabled;
}

bool CodeDiffView::globalSyntaxHighlightEnabled() noexcept {
    return g_diffSyntaxHighlightEnabled;
}

void CodeDiffView::setDiff(std::string title, std::string subtitle, std::string_view unifiedDiff) {
    title_ = std::move(title);
    subtitle_ = std::move(subtitle);
    lines_.clear();
    addedCount_ = 0;
    removedCount_ = 0;
    scrollY_.jumpTo(0.0f);

    auto& langReg = kitui::LanguageRegistry::instance();
    languageId_ = langReg.detectForPath(std::filesystem::path(title_)).id;
    std::string curLangId = languageId_;

    int oldLine = 0;
    int newLine = 0;
    bool inHunk = false;

    std::size_t start = 0;
    while (start <= unifiedDiff.size()) {
        const auto nl = unifiedDiff.find('\n', start);
        const std::size_t end = (nl == std::string_view::npos) ? unifiedDiff.size() : nl;
        std::string_view raw = unifiedDiff.substr(start, end - start);
        if (!raw.empty() && raw.back() == '\r') {
            raw.remove_suffix(1);
        }

        const bool isLastEmpty = (nl == std::string_view::npos && raw.empty());
        if (!isLastEmpty) {
            if (raw.rfind("diff --git ", 0) == 0) {
                inHunk = false;
                // Extract clean file path from "diff --git a/foo b/foo"
                std::string header(raw.substr(11));
                const auto bPos = header.find(" b/");
                if (bPos != std::string::npos) {
                    header = header.substr(bPos + 3);
                }
                curLangId = langReg.detectForPath(std::filesystem::path(header)).id;
                if (languageId_ == "text" && curLangId != "text") {
                    languageId_ = curLangId;
                }
                lines_.push_back({ DiffLineKind::FileHeader, 0, 0, std::move(header), {} });
            } else if (raw.rfind("index ", 0) == 0 ||
                       raw.rfind("--- ", 0) == 0 ||
                       raw.rfind("+++ ", 0) == 0 ||
                       raw.rfind("new file mode", 0) == 0 ||
                       raw.rfind("deleted file mode", 0) == 0 ||
                       raw.rfind("old mode", 0) == 0 ||
                       raw.rfind("new mode", 0) == 0 ||
                       raw.rfind("similarity index", 0) == 0 ||
                       raw.rfind("rename from", 0) == 0 ||
                       raw.rfind("rename to", 0) == 0) {
                // Keep rename/new/deleted markers as info; skip noisy index/---/+++ lines
                if (raw.rfind("new file mode", 0) == 0 ||
                    raw.rfind("deleted file mode", 0) == 0 ||
                    raw.rfind("rename ", 0) == 0) {
                    lines_.push_back({ DiffLineKind::Info, 0, 0, std::string(raw), {} });
                }
            } else if (raw.rfind("@@ ", 0) == 0) {
                parseHunkHeader(raw, oldLine, newLine);
                inHunk = true;
                lines_.push_back({ DiffLineKind::HunkHeader, 0, 0, std::string(raw), {} });
            } else if (inHunk && !raw.empty() && raw[0] == '+') {
                std::string txt = expandTabs(raw.substr(1));
                auto spans = (lines_.size() < 4000 && curLangId != "text")
                    ? langReg.tokenizeLine(curLangId, txt)
                    : std::vector<kitui::SyntaxSpan> {};
                lines_.push_back({ DiffLineKind::Added, 0, newLine++, std::move(txt), std::move(spans) });
                ++addedCount_;
            } else if (inHunk && !raw.empty() && raw[0] == '-') {
                std::string txt = expandTabs(raw.substr(1));
                auto spans = (lines_.size() < 4000 && curLangId != "text")
                    ? langReg.tokenizeLine(curLangId, txt)
                    : std::vector<kitui::SyntaxSpan> {};
                lines_.push_back({ DiffLineKind::Removed, oldLine++, 0, std::move(txt), std::move(spans) });
                ++removedCount_;
            } else if (inHunk && !raw.empty() && raw[0] == ' ') {
                std::string txt = expandTabs(raw.substr(1));
                auto spans = (lines_.size() < 4000 && curLangId != "text")
                    ? langReg.tokenizeLine(curLangId, txt)
                    : std::vector<kitui::SyntaxSpan> {};
                lines_.push_back({ DiffLineKind::Context, oldLine++, newLine++, std::move(txt), std::move(spans) });
            } else if (inHunk && raw.rfind("\\ No newline", 0) == 0) {
                lines_.push_back({ DiffLineKind::Info, 0, 0, std::string(raw), {} });
            } else if (!raw.empty()) {
                lines_.push_back({ DiffLineKind::Info, 0, 0, expandTabs(raw), {} });
            }
        }

        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }

    if (lines_.empty()) {
        lines_.push_back({ DiffLineKind::Info, 0, 0, "No differences found (working tree clean).", {} });
    }

    // Build contiguous change groups & weighted reveal/delete cost for animated diff playback
    changeGroups_.clear();
    totalWeightedAdded_ = 0.0f;
    totalWeightedRemoved_ = 0.0f;
    bool hasContext = false;
    std::size_t i = 0;
    while (i < lines_.size()) {
        if (lines_[i].kind == DiffLineKind::Context) {
            hasContext = true;
            ++i;
            continue;
        }
        if (lines_[i].kind == DiffLineKind::Removed || lines_[i].kind == DiffLineKind::Added) {
            DiffChangeGroup grp;
            grp.startIdx = i;
            while (i < lines_.size() &&
                   (lines_[i].kind == DiffLineKind::Removed || lines_[i].kind == DiffLineKind::Added)) {
                if (lines_[i].kind == DiffLineKind::Removed) {
                    ++grp.removedCount;
                    const float w = lineRevealWeight(lines_[i].text);
                    grp.weightedRemoved += w;
                    totalWeightedRemoved_ += w;
                } else {
                    ++grp.addedCount;
                    const float w = lineRevealWeight(lines_[i].text);
                    grp.weightedAdded += w;
                    totalWeightedAdded_ += w;
                }
                ++i;
            }
            grp.endIdx = i;
            changeGroups_.push_back(grp);
        } else {
            ++i;
        }
    }
    isNewFileDiff_ = (addedCount_ > 0 && removedCount_ == 0 && !hasContext);
    isDeletedFileDiff_ = (removedCount_ > 0 && addedCount_ == 0 && !hasContext);
}

float CodeDiffView::effectiveLpsForFile(float baseLps) const noexcept {
    // Keep baseLps (e.g. 5 l/s) as readable floor for small files, then ramp dynamically
    // so large 300-1000 line files finish within ~7.5s instead of building up backlog lag.
    const float floorLps = std::max(0.5f, baseLps);
    const float budgetSec = 7.5f;
    const float workUnits = std::max(1.0f, totalWeightedAdded_ + totalWeightedRemoved_ * 0.7f);
    return std::max(floorLps, workUnits / budgetSec);
}

void CodeDiffView::setMovieAnimation(bool active, float elapsedSec, float linesPerSec) noexcept {
    movieAnimActive_ = active;
    movieAnimElapsed_ = std::max(0.0f, elapsedSec);
    movieAnimLps_ = std::max(0.5f, linesPerSec);
}

float CodeDiffView::estimateMovieDuration(float linesPerSec, float minFileSec) const noexcept {
    const float lps = effectiveLpsForFile(linesPerSec);
    const float minSec = std::max(0.5f, minFileSec);
    if (isNewFileDiff_) {
        return std::max(minSec, totalWeightedAdded_ / lps + 0.55f);
    }
    if (isDeletedFileDiff_) {
        const float delLps = lps * 1.45f;
        return std::clamp(std::max(minSec, 0.35f + totalWeightedRemoved_ / delLps + 0.45f), minSec, 7.5f);
    }
    if (!changeGroups_.empty()) {
        float total = 0.0f;
        for (const auto& g : changeGroups_) {
            const float oldGlance = (g.removedCount > 0) ? 0.28f : 0.0f;
            const float delDur = (g.removedCount > 0)
                ? std::clamp(std::max(0.28f, g.weightedRemoved) / (lps * 1.35f), 0.30f, 2.20f)
                : 0.0f;
            const float swapNew = (g.addedCount > 0)
                ? (std::max(0.35f, g.weightedAdded) / lps)
                : 0.20f;
            total += oldGlance + delDur + swapNew + 0.18f;
        }
        return std::clamp(std::max(minSec, total + 0.40f), minSec, 9.5f);
    }
    return minSec;
}

bool CodeDiffView::consumeUserScrolled() noexcept {
    const bool v = userScrolled_;
    userScrolled_ = false;
    return v;
}

void CodeDiffView::jumpToNextHunk() noexcept {
    if (changeGroups_.empty() || bodyRect_.h <= 0.0f) return;
    const float rowH = std::max(18.0f, lastRowH_);
    const float contentH = static_cast<float>(lines_.size()) * rowH + 24.0f;
    const float maxScroll = std::max(0.0f, contentH - bodyRect_.h);
    const std::size_t curTopLine = static_cast<std::size_t>(std::max(0.0f, (scrollY_.offset() + bodyRect_.h * 0.25f) / rowH));
    for (const auto& g : changeGroups_) {
        if (g.startIdx > curTopLine + 1) {
            const float target = std::clamp(static_cast<float>(g.startIdx) * rowH - bodyRect_.h * 0.25f, 0.0f, maxScroll);
            scrollY_.jumpTo(target, maxScroll);
            return;
        }
    }
    // Wrap to first hunk
    const float target = std::clamp(static_cast<float>(changeGroups_.front().startIdx) * rowH - bodyRect_.h * 0.25f, 0.0f, maxScroll);
    scrollY_.jumpTo(target, maxScroll);
}

void CodeDiffView::jumpToPrevHunk() noexcept {
    if (changeGroups_.empty() || bodyRect_.h <= 0.0f) return;
    const float rowH = std::max(18.0f, lastRowH_);
    const float contentH = static_cast<float>(lines_.size()) * rowH + 24.0f;
    const float maxScroll = std::max(0.0f, contentH - bodyRect_.h);
    const std::size_t curTopLine = static_cast<std::size_t>(std::max(0.0f, (scrollY_.offset() + bodyRect_.h * 0.25f) / rowH));
    for (auto it = changeGroups_.rbegin(); it != changeGroups_.rend(); ++it) {
        if (it->startIdx + 1 < curTopLine) {
            const float target = std::clamp(static_cast<float>(it->startIdx) * rowH - bodyRect_.h * 0.25f, 0.0f, maxScroll);
            scrollY_.jumpTo(target, maxScroll);
            return;
        }
    }
    const float target = std::clamp(static_cast<float>(changeGroups_.back().startIdx) * rowH - bodyRect_.h * 0.25f, 0.0f, maxScroll);
    scrollY_.jumpTo(target, maxScroll);
}

void CodeDiffView::handleFrame(kitui::RectF area, const kit2d::EventFrame& frame) {
    const float headerH = 28.0f;
    bodyRect_ = { area.x, area.y + headerH, area.w, std::max(0.0f, area.h - headerH) };

    auto& tr = kitui::TextRenderer::instance();
    const float rowH = std::max(18.0f, std::round(tr.lineHeight(tr.codeFontPx()) * 1.15f));
    lastRowH_ = rowH;
    const float contentH = static_cast<float>(lines_.size()) * rowH + 24.0f;
    const float maxScroll = std::max(0.0f, contentH - bodyRect_.h);

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (ptr->leftClick && syntaxToggleRect_.w > 0.0f && syntaxToggleRect_.contains(ptr->x, ptr->y)) {
                g_diffSyntaxHighlightEnabled = !g_diffSyntaxHighlightEnabled;
                continue;
            }
            if ((ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) && bodyRect_.contains(ptr->x, ptr->y)) {
                scrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, rowH * 1.5f);
                userScrolled_ = true;
            }
        }
    }

    scrollY_.step(maxScroll);
}

void CodeDiffView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect(area));

    auto& tr = kitui::TextRenderer::instance();
    const float smallPx = tr.smallFontPx();
    const float smallLineH = tr.lineHeight(smallPx);
    const float codePx = tr.codeFontPx();
    const float codeLineH = tr.lineHeight(codePx);
    const float rowH = std::max(18.0f, std::round(codeLineH * 1.15f));
    const bool light = isLightTheme(theme);

    // 1. Compact info strip sharing the exact code-view background (theme.background)
    const float headerH = 24.0f;
    const kitui::RectF headerBar { area.x, area.y, area.w, headerH };
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect(headerBar));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ headerBar.x, headerBar.bottom() - 1.0f, headerBar.w, 1.0f }));

    const std::string addLbl = "+" + std::to_string(addedCount_);
    const std::string delLbl = "-" + std::to_string(removedCount_);
    const float addW = std::max(28.0f, tr.measureWidth(addLbl, smallPx) + 12.0f);
    const float delW = std::max(28.0f, tr.measureWidth(delLbl, smallPx) + 12.0f);
    const kitui::RectF delPill { area.right() - delW - 8.0f, area.y + 3.0f, delW, 18.0f };
    const kitui::RectF addPill { delPill.x - addW - 5.0f, area.y + 3.0f, addW, 18.0f };

    const kit2d::Color addBg = light ? kit2d::Color { 220, 252, 231, 255 } : kit2d::Color { 20, 74, 44, 220 };
    const kit2d::Color addFg = light ? kit2d::Color { 21, 128, 61, 255 } : kit2d::Color { 134, 239, 172, 255 };
    const kit2d::Color delBg = light ? kit2d::Color { 254, 226, 226, 255 } : kit2d::Color { 92, 26, 32, 220 };
    const kit2d::Color delFg = light ? kit2d::Color { 185, 28, 28, 255 } : kit2d::Color { 252, 165, 165, 255 };

    syntaxToggleRect_ = {};
    float rightEdge = addPill.x;
    if (addPill.x > area.x + 100.0f) {
        setColor(g, addBg);
        g.fillRect(kitui::draw::toIntRect(addPill));
        tr.drawTextFitted(g, addLbl, addPill.x + 7.0f, addPill.y + (addPill.h - smallLineH) * 0.5f, addPill.w - 10.0f, smallPx, addFg);

        setColor(g, delBg);
        g.fillRect(kitui::draw::toIntRect(delPill));
        tr.drawTextFitted(g, delLbl, delPill.x + 7.0f, delPill.y + (delPill.h - smallLineH) * 0.5f, delPill.w - 10.0f, smallPx, delFg);

        // Syntax highlighting toggle pill
        const bool synOn = g_diffSyntaxHighlightEnabled;
        const std::string synLbl = synOn ? "Syntax: On" : "Syntax: Off";
        const float synW = std::max(64.0f, tr.measureWidth(synLbl, smallPx) + 12.0f);
        const kitui::RectF synPill { addPill.x - synW - 6.0f, area.y + 3.0f, synW, 18.0f };
        if (synPill.x > area.x + 120.0f) {
            syntaxToggleRect_ = synPill;
            setColor(g, synOn ? kit2d::Color { theme.accent.r, theme.accent.g, theme.accent.b, 36 } : theme.surface);
            g.fillRect(kitui::draw::toIntRect(synPill));
            setColor(g, synOn ? theme.accent : theme.border);
            g.drawRect(kitui::draw::toIntRect(synPill));
            tr.drawTextFitted(
                g, synLbl,
                synPill.x + 6.0f, synPill.y + (synPill.h - smallLineH) * 0.5f,
                synPill.w - 10.0f, smallPx,
                synOn ? theme.accent : theme.textSecondary
            );
            rightEdge = synPill.x;
        }

        if (movieAnimActive_) {
            const std::string repLbl = isNewFileDiff_
                ? "REVEALING"
                : (isDeletedFileDiff_ ? "DELETING" : "REPLAYING");
            const kit2d::Color badgeCol = isDeletedFileDiff_ ? delFg : theme.accent;
            const float repW = std::max(64.0f, tr.measureWidth(repLbl, smallPx) + 12.0f);
            const kitui::RectF repPill { rightEdge - repW - 5.0f, area.y + 3.0f, repW, 18.0f };
            if (repPill.x > area.x + 120.0f) {
                setColor(g, { badgeCol.r, badgeCol.g, badgeCol.b, 42 });
                g.fillRect(kitui::draw::toIntRect(repPill));
                setColor(g, badgeCol);
                g.drawRect(kitui::draw::toIntRect(repPill));
                tr.drawTextFitted(g, repLbl, repPill.x + 7.0f, repPill.y + (repPill.h - smallLineH) * 0.5f, repPill.w - 10.0f, smallPx, badgeCol);
                rightEdge = repPill.x;
            }
        }
    }

    const std::string headerText = subtitle_.empty() ? title_ : (title_ + "   |   " + subtitle_);
    const float titleMaxW = std::max(60.0f, rightEdge - area.x - 20.0f);
    tr.drawTextFitted(
        g, headerText, area.x + 12.0f, area.y + (headerH - smallLineH) * 0.5f,
        titleMaxW, smallPx, theme.textSecondary
    );

    // 2. Dual-gutter scrollable diff body
    const float bodyTop = headerBar.bottom();
    bodyRect_ = { area.x, bodyTop, area.w, std::max(0.0f, area.bottom() - bodyTop) };
    const float gutter1W = 46.0f;
    const float gutter2W = 46.0f;
    const float signW = 20.0f;
    const float gutterTotalW = gutter1W + gutter2W;
    const float codeX = bodyRect_.x + gutterTotalW + signW + 6.0f;
    const float codeW = std::max(40.0f, bodyRect_.w - gutterTotalW - signW - 18.0f);

    const kit2d::Rect clip = kitui::draw::toIntRect(bodyRect_);
    g.setClipRect(&clip);

    // Gutter background column matches code view background for a clean unified look
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, bodyRect_.y, gutterTotalW, bodyRect_.h }));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x + gutter1W, bodyRect_.y, 1.0f, bodyRect_.h }));
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x + gutterTotalW, bodyRect_.y, 1.0f, bodyRect_.h }));

    const kit2d::Color rowAddBg = light ? kit2d::Color { 228, 252, 236, 255 } : kit2d::Color { 19, 58, 38, 195 };
    const kit2d::Color rowAddPulseBg = light ? kit2d::Color { 187, 247, 208, 255 } : kit2d::Color { 34, 112, 68, 235 };
    const kit2d::Color gutterAddBg = light ? kit2d::Color { 202, 245, 217, 255 } : kit2d::Color { 24, 78, 48, 220 };
    const kit2d::Color rowDelBg = light ? kit2d::Color { 254, 232, 232, 255 } : kit2d::Color { 78, 24, 30, 195 };
    const kit2d::Color gutterDelBg = light ? kit2d::Color { 252, 206, 206, 255 } : kit2d::Color { 104, 30, 38, 220 };
    const kit2d::Color hunkBg = light ? kit2d::Color { 224, 242, 254, 255 } : kit2d::Color { 22, 44, 72, 210 };

    // Build visible line indices (normal full diff OR animated movie playback)
    struct RenderRow {
        std::size_t lineIdx { 0 };
        bool pulse { false };
        float heightScale { 1.0f };    // 1.0 = full rowH, shrinks smoothly to 0.0 as line is deleted
        float strikeProgress { 0.0f }; // 0.0 = none, 0..1 = animated red strike-through sweep
        float fade { 1.0f };           // opacity multiplier during collapse
    };
    auto smoothstep01 = [](float t) noexcept {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    std::vector<RenderRow> rows;
    std::optional<std::size_t> focusDisplayRow;

    if (!movieAnimActive_) {
        rows.reserve(lines_.size());
        for (std::size_t i = 0; i < lines_.size(); ++i) rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
    } else if (isNewFileDiff_) {
        // New file: reveal line by line using dynamic speed cap + boilerplate fast-forward
        const float effLps = effectiveLpsForFile(movieAnimLps_);
        const float weightBudget = std::max(1.0f, movieAnimElapsed_ * effLps + 0.5f);
        float weightUsed = 0.0f;
        rows.reserve(lines_.size());
        for (std::size_t i = 0; i < lines_.size(); ++i) {
            if (lines_[i].kind == DiffLineKind::Added) {
                const float w = lineRevealWeight(lines_[i].text);
                if (weightUsed >= weightBudget && !rows.empty()) break;
                weightUsed += w;
                const bool isEdge = (weightUsed >= weightBudget && weightBudget < totalWeightedAdded_);
                rows.push_back({ i, isEdge, 1.0f, 0.0f, 1.0f });
                focusDisplayRow = rows.size() - 1;
            } else {
                rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
            }
        }
    } else if (isDeletedFileDiff_) {
        // Deleted file: briefly show the file, then sweep a red strike-through & collapse lines away
        const float effLps = effectiveLpsForFile(movieAnimLps_) * 1.45f;
        const float delElapsed = std::max(0.0f, movieAnimElapsed_ - 0.35f);
        const float delBudget = delElapsed * effLps;
        float weightBefore = 0.0f;
        std::optional<std::size_t> firstRemainingDelRow;
        rows.reserve(lines_.size());
        for (std::size_t i = 0; i < lines_.size(); ++i) {
            if (lines_[i].kind == DiffLineKind::Removed) {
                const float w = std::max(0.15f, lineRevealWeight(lines_[i].text));
                if (delBudget >= weightBefore + w) {
                    // Already collapsed away
                    weightBefore += w;
                    continue;
                }
                if (delBudget <= weightBefore) {
                    if (!firstRemainingDelRow.has_value()) firstRemainingDelRow = rows.size();
                    rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
                } else {
                    const float u = std::clamp((delBudget - weightBefore) / w, 0.0f, 1.0f);
                    const float strike = std::clamp(u / 0.45f, 0.0f, 1.0f);
                    const float collapseU = std::clamp((u - 0.45f) / 0.55f, 0.0f, 1.0f);
                    const float hScale = 1.0f - smoothstep01(collapseU);
                    const float fade = (u < 0.45f) ? (1.0f - 0.25f * strike) : (0.75f * hScale);
                    if (hScale > 0.04f) {
                        if (!firstRemainingDelRow.has_value()) firstRemainingDelRow = rows.size();
                        rows.push_back({ i, true, hScale, strike, fade });
                        if (!focusDisplayRow.has_value()) focusDisplayRow = rows.size() - 1;
                    }
                }
                weightBefore += w;
            } else {
                rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
            }
        }
        if (!focusDisplayRow.has_value()) {
            if (firstRemainingDelRow.has_value()) focusDisplayRow = *firstRemainingDelRow;
            else if (!rows.empty()) focusDisplayRow = rows.size() - 1;
        }
    } else if (!changeGroups_.empty()) {
        // Modified file: scroll to each change group -> glance old -> strike & collapse deleted lines -> stream new lines
        const float lps = effectiveLpsForFile(movieAnimLps_);
        std::size_t grpCursor = 0;
        float grpTimeOffset = 0.0f;
        rows.reserve(lines_.size());

        std::size_t i = 0;
        while (i < lines_.size()) {
            if (grpCursor < changeGroups_.size() && i == changeGroups_[grpCursor].startIdx) {
                const auto& grp = changeGroups_[grpCursor];
                const float oldGlance = (grp.removedCount > 0) ? 0.28f : 0.0f;
                const float delDur = (grp.removedCount > 0)
                    ? std::clamp(std::max(0.28f, grp.weightedRemoved) / (lps * 1.35f), 0.30f, 2.20f)
                    : 0.0f;
                const float swapNew = (grp.addedCount > 0)
                    ? (std::max(0.35f, grp.weightedAdded) / lps)
                    : 0.20f;
                const float grpDur = oldGlance + delDur + swapNew + 0.18f;

                if (movieAnimElapsed_ < grpTimeOffset) {
                    // Upcoming group: still showing old code (Removed lines)
                    for (std::size_t j = grp.startIdx; j < grp.endIdx; ++j) {
                        if (lines_[j].kind == DiffLineKind::Removed) rows.push_back({ j, false, 1.0f, 0.0f, 1.0f });
                    }
                } else if (movieAnimElapsed_ >= grpTimeOffset + grpDur) {
                    // Completed group: already swapped to new code (Added lines)
                    for (std::size_t j = grp.startIdx; j < grp.endIdx; ++j) {
                        if (lines_[j].kind == DiffLineKind::Added) rows.push_back({ j, false, 1.0f, 0.0f, 1.0f });
                    }
                } else {
                    const float localT = movieAnimElapsed_ - grpTimeOffset;
                    if (localT < oldGlance) {
                        // Phase 1: Highlight old lines before deleting
                        for (std::size_t j = grp.startIdx; j < grp.endIdx; ++j) {
                            if (lines_[j].kind == DiffLineKind::Removed) {
                                rows.push_back({ j, true, 1.0f, 0.0f, 1.0f });
                                if (!focusDisplayRow.has_value()) focusDisplayRow = rows.size() - 1;
                            }
                        }
                    } else if (localT < oldGlance + delDur && grp.removedCount > 0) {
                        // Phase 2: Animate deletion — strike-through left-to-right & smooth height collapse
                        const std::size_t groupStartDisplayRow = rows.size();
                        const float delT = localT - oldGlance;
                        const float totalW = std::max(0.25f, grp.weightedRemoved);
                        const float delBudget = (delT / std::max(0.05f, delDur)) * totalW;
                        float weightBefore = 0.0f;
                        for (std::size_t j = grp.startIdx; j < grp.endIdx; ++j) {
                            if (lines_[j].kind != DiffLineKind::Removed) continue;
                            const float w = lineRevealWeight(lines_[j].text);
                            if (delBudget >= weightBefore + w) {
                                weightBefore += w;
                                continue;
                            }
                            if (delBudget <= weightBefore) {
                                rows.push_back({ j, false, 1.0f, 0.0f, 1.0f });
                            } else {
                                const float u = std::clamp((delBudget - weightBefore) / std::max(0.05f, w), 0.0f, 1.0f);
                                const float strike = std::clamp(u / 0.45f, 0.0f, 1.0f);
                                const float collapseU = std::clamp((u - 0.45f) / 0.55f, 0.0f, 1.0f);
                                const float hScale = 1.0f - smoothstep01(collapseU);
                                const float fade = (u < 0.45f) ? (1.0f - 0.25f * strike) : (0.75f * hScale);
                                if (hScale > 0.04f) {
                                    rows.push_back({ j, true, hScale, strike, fade });
                                    if (!focusDisplayRow.has_value()) focusDisplayRow = rows.size() - 1;
                                }
                            }
                            weightBefore += w;
                        }
                        if (!focusDisplayRow.has_value() && !rows.empty()) {
                            focusDisplayRow = std::min(groupStartDisplayRow, rows.size() - 1);
                        }
                    } else {
                        // Phase 3: Stream new replacement lines in line-by-line
                        const float swapT = localT - oldGlance - delDur;
                        const float weightBudget = std::max(0.5f, swapT * lps + 0.5f);
                        float weightUsed = 0.0f;
                        for (std::size_t j = grp.startIdx; j < grp.endIdx; ++j) {
                            if (lines_[j].kind == DiffLineKind::Added) {
                                if (weightUsed >= weightBudget && weightUsed > 0.0f) break;
                                weightUsed += lineRevealWeight(lines_[j].text);
                                const bool isEdge = (weightUsed >= weightBudget && weightBudget < grp.weightedAdded);
                                rows.push_back({ j, isEdge, 1.0f, 0.0f, 1.0f });
                                focusDisplayRow = rows.size() - 1;
                            }
                        }
                        if (grp.addedCount == 0 && !rows.empty()) {
                            focusDisplayRow = rows.size() - 1;
                        }
                    }
                }
                grpTimeOffset += grpDur;
                i = grp.endIdx;
                ++grpCursor;
            } else {
                rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
                ++i;
            }
        }
    } else {
        rows.reserve(lines_.size());
        for (std::size_t i = 0; i < lines_.size(); ++i) rows.push_back({ i, false, 1.0f, 0.0f, 1.0f });
    }

    // Compute variable-height row Y offsets (supports smooth height collapse on deleted lines)
    float totalRowsH = 0.0f;
    float focusRowY = 0.0f;
    for (std::size_t ri = 0; ri < rows.size(); ++ri) {
        if (focusDisplayRow.has_value() && ri == *focusDisplayRow) {
            focusRowY = totalRowsH;
        }
        totalRowsH += rowH * rows[ri].heightScale;
    }
    const float contentH = totalRowsH + 24.0f;
    const float maxScroll = std::max(0.0f, contentH - bodyRect_.h);

    // Smooth auto-scroll during movie playback so active delete / swap / reveal stays centered
    if (movieAnimActive_ && focusDisplayRow.has_value() && bodyRect_.h > rowH * 2.0f) {
        const float anchorRatio = isNewFileDiff_ ? 0.72f : 0.42f;
        const float targetScroll = std::clamp(focusRowY - bodyRect_.h * anchorRatio, 0.0f, maxScroll);
        const float cur = scrollY_.offset();
        const float next = cur + (targetScroll - cur) * 0.16f;
        scrollY_.jumpTo(std::fabs(targetScroll - next) < 0.5f ? targetScroll : next, maxScroll);
    }

    auto scaleAlpha = [](kit2d::Color c, float factor) noexcept -> kit2d::Color {
        c.a = static_cast<std::uint8_t>(std::clamp(std::lround(static_cast<float>(c.a) * factor), 0L, 255L));
        return c;
    };

    const float scrollOff = scrollY_.offset();
    float curY = bodyRect_.y + 4.0f - scrollOff;
    for (std::size_t ri = 0; ri < rows.size(); ++ri) {
        const auto& rr = rows[ri];
        const float curRowH = rowH * rr.heightScale;
        const float y = curY;
        curY += curRowH;
        if (y + curRowH < bodyRect_.y) continue;
        if (y > bodyRect_.bottom()) break;

        const auto& dl = lines_[rr.lineIdx];
        const kitui::RectF rowRect { bodyRect_.x, y, bodyRect_.w, curRowH };
        const float textY = y + (curRowH - codeLineH) * 0.5f;
        const float smallY = y + (curRowH - smallLineH) * 0.5f;

        // Clip collapsing rows to their shrinking height intersected with bodyRect_
        const bool isCollapsing = (rr.heightScale < 0.999f);
        if (isCollapsing) {
            const float cTop = std::max(bodyRect_.y, y);
            const float cBot = std::min(bodyRect_.bottom(), y + curRowH);
            if (cBot <= cTop) continue;
            const kit2d::Rect rowClip = kitui::draw::toIntRect({ bodyRect_.x, cTop, bodyRect_.w, cBot - cTop });
            g.setClipRect(&rowClip);
        }

        if (dl.kind == DiffLineKind::FileHeader) {
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, theme.border);
            g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.y, rowRect.w, 1.0f }));
            g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.bottom() - 1.0f, rowRect.w, 1.0f }));
            tr.drawTextFitted(g, dl.text, bodyRect_.x + 12.0f, smallY, bodyRect_.w - 24.0f, smallPx, theme.accent);
            if (isCollapsing) g.setClipRect(&clip);
            continue;
        }

        if (dl.kind == DiffLineKind::HunkHeader) {
            setColor(g, hunkBg);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            tr.drawTextFitted(g, dl.text, bodyRect_.x + gutterTotalW + 10.0f, smallY, bodyRect_.w - gutterTotalW - 20.0f, smallPx, theme.accent);
            if (isCollapsing) g.setClipRect(&clip);
            continue;
        }

        if (dl.kind == DiffLineKind::Info) {
            tr.drawTextFitted(g, dl.text, bodyRect_.x + gutterTotalW + 10.0f, smallY, bodyRect_.w - gutterTotalW - 20.0f, smallPx, theme.textSecondary);
            if (isCollapsing) g.setClipRect(&clip);
            continue;
        }

        if (dl.kind == DiffLineKind::Added) {
            if (isNewFileDiff_) {
                // Brand-new files: crisp green gutter bar without heavy green wash across every line
                if (rr.pulse) {
                    setColor(g, rowAddBg);
                    g.fillRect(kitui::draw::toIntRect(rowRect));
                }
                setColor(g, addFg);
                g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, 3.0f, curRowH }));
            } else {
                setColor(g, rr.pulse ? rowAddPulseBg : rowAddBg);
                g.fillRect(kitui::draw::toIntRect(rowRect));
                setColor(g, gutterAddBg);
                g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, gutterTotalW, curRowH }));
                if (rr.pulse) {
                    setColor(g, theme.accent);
                    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, 3.0f, curRowH }));
                }
            }
        } else if (dl.kind == DiffLineKind::Removed) {
            const kit2d::Color delPulseBg = light ? kit2d::Color { 254, 202, 202, 255 } : kit2d::Color { 122, 32, 40, 230 };
            setColor(g, scaleAlpha(rr.pulse ? delPulseBg : rowDelBg, rr.fade));
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, scaleAlpha(gutterDelBg, rr.fade));
            g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, gutterTotalW, curRowH }));
            if (rr.pulse) {
                setColor(g, scaleAlpha(delFg, rr.fade));
                g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, 3.0f, curRowH }));
            }
        }

        // Dual line numbers
        if (dl.oldLine > 0) {
            const std::string ln = std::to_string(dl.oldLine);
            const float w = tr.measureWidth(ln, smallPx);
            tr.drawTextFitted(g, ln, bodyRect_.x + gutter1W - w - 6.0f, smallY, gutter1W - 8.0f, smallPx, scaleAlpha(theme.textDisabled, rr.fade));
        }
        if (dl.newLine > 0) {
            const std::string ln = std::to_string(dl.newLine);
            const float w = tr.measureWidth(ln, smallPx);
            tr.drawTextFitted(g, ln, bodyRect_.x + gutterTotalW - w - 6.0f, smallY, gutter2W - 8.0f, smallPx, scaleAlpha(theme.textDisabled, rr.fade));
        }

        // Sign column (+ / -)
        if (dl.kind == DiffLineKind::Added) {
            tr.drawTextFitted(g, "+", bodyRect_.x + gutterTotalW + 6.0f, textY, signW, codePx, addFg);
        } else if (dl.kind == DiffLineKind::Removed) {
            tr.drawTextFitted(g, "-", bodyRect_.x + gutterTotalW + 6.0f, textY, signW, codePx, scaleAlpha(delFg, rr.fade));
        }

        // Code line (optional precomputed per-language syntax highlighting)
        if (g_diffSyntaxHighlightEnabled && !dl.spans.empty()) {
            const float maxX = codeX + codeW;
            float curX = codeX;
            const std::string_view sv(dl.text);
            for (const auto& sp : dl.spans) {
                if (sp.startCol >= sv.size() || curX >= maxX) break;
                const std::size_t len = std::min(sp.length, sv.size() - sp.startCol);
                if (len == 0) continue;
                const std::string_view tok = sv.substr(sp.startCol, len);
                const float tokW = tr.measureWidth(tok, codePx);
                const kit2d::Color tokCol = scaleAlpha(diffSyntaxTokenColor(sp.kind, theme), rr.fade);
                if (curX + tokW <= maxX) {
                    tr.drawText(g, tok, curX, textY, codePx, tokCol);
                } else {
                    tr.drawTextFitted(g, tok, curX, textY, maxX - curX, codePx, tokCol);
                    break;
                }
                curX += tokW;
            }
        } else {
            const kit2d::Color codeColor = (dl.kind == DiffLineKind::Added && !isNewFileDiff_)
                ? (light ? kit2d::Color { 15, 68, 35, 255 } : kit2d::Color { 220, 252, 231, 255 })
                : (dl.kind == DiffLineKind::Removed)
                    ? scaleAlpha(light ? kit2d::Color { 127, 29, 29, 255 } : kit2d::Color { 254, 215, 215, 255 }, rr.fade)
                    : theme.textPrimary;
            tr.drawTextFitted(g, dl.text, codeX, textY, codeW, codePx, codeColor);
        }

        // Animated red strike-through sweep across the code text as a line is deleted
        if (rr.strikeProgress > 0.01f && !dl.text.empty()) {
            const float textW = std::min(codeW, std::max(24.0f, tr.measureWidth(dl.text, codePx)));
            const float strikeW = textW * std::clamp(rr.strikeProgress, 0.0f, 1.0f);
            const float strikeY = std::floor(y + curRowH * 0.5f);
            setColor(g, scaleAlpha(delFg, std::min(1.0f, rr.fade + 0.25f)));
            g.fillRect(kitui::draw::toIntRect({ codeX, strikeY, strikeW, 2.0f }));
        }

        if (isCollapsing) g.setClipRect(&clip);
    }

    // Subtle vertical scrollbar thumb
    if (contentH > bodyRect_.h && bodyRect_.h > 20.0f) {
        const float thumbH = std::max(24.0f, (bodyRect_.h / contentH) * bodyRect_.h);
        const float ratio = maxScroll > 0.0f ? std::clamp(scrollOff / maxScroll, 0.0f, 1.0f) : 0.0f;
        const float thumbY = bodyRect_.y + ratio * (bodyRect_.h - thumbH);
        setColor(g, theme.border);
        g.fillRect(kitui::draw::toIntRect({ bodyRect_.right() - 7.0f, thumbY, 5.0f, thumbH }));
    }

    g.setClipRect(nullptr);

    // Outer frame border matching Code view
    const float frameTop = headerBar.bottom() - 1.0f;
    const float frameH = std::max(0.0f, area.bottom() - frameTop);
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ area.x, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ area.right() - 1.0f, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ area.x, area.bottom() - 1.0f, area.w, 1.0f }));
}

// ============================================================================
// GitHistoryView
// ============================================================================

void GitHistoryView::setHistory(
    std::filesystem::path targetPath,
    std::filesystem::path repoDir,
    std::string_view formattedLog
) {
    targetPath_ = std::move(targetPath);
    repoDir_ = std::move(repoDir);
    commits_.clear();
    hoveredIndex_.reset();
    selectedIndex_.reset();
    scrollY_.jumpTo(0.0f);

    std::size_t start = 0;
    while (start < formattedLog.size()) {
        const auto nl = formattedLog.find('\n', start);
        const std::size_t end = (nl == std::string_view::npos) ? formattedLog.size() : nl;
        std::string_view line = formattedLog.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        if (!line.empty()) {
            const auto p1 = line.find('\x1f');
            const auto p2 = (p1 == std::string_view::npos) ? std::string_view::npos : line.find('\x1f', p1 + 1);
            const auto p3 = (p2 == std::string_view::npos) ? std::string_view::npos : line.find('\x1f', p2 + 1);
            if (p1 != std::string_view::npos && p2 != std::string_view::npos && p3 != std::string_view::npos) {
                GitCommitEntry entry;
                entry.hash = std::string(line.substr(0, p1));
                entry.date = std::string(line.substr(p1 + 1, p2 - p1 - 1));
                entry.author = std::string(line.substr(p2 + 1, p3 - p2 - 1));
                entry.subject = std::string(line.substr(p3 + 1));
                commits_.push_back(std::move(entry));
            }
        }

        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }

    if (commits_.empty()) {
        const std::string trimmed(formattedLog);
        if (!trimmed.empty() && trimmed.find('\x1f') == std::string::npos) {
            emptyMessage_ = trimmed;
        } else {
            emptyMessage_ = "No commits found for " + targetPath_.filename().string() + ".";
        }
    }
}

std::optional<GitCommitEntry> GitHistoryView::handleFrame(kitui::RectF area, const kit2d::EventFrame& frame) {
    listRect_ = { area.x, area.y + kHeaderH, area.w, std::max(0.0f, area.h - kHeaderH) };
    const float contentH = static_cast<float>(commits_.size()) * kRowH + 8.0f;
    const float maxScroll = std::max(0.0f, contentH - listRect_.h);

    std::optional<GitCommitEntry> clicked;
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (listRect_.contains(ptr->x, ptr->y)) {
                if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
                    scrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, kRowH);
                }
                const float relY = (ptr->y - listRect_.y) + scrollY_.offset();
                if (relY >= 0.0f) {
                    const auto idx = static_cast<std::size_t>(relY / kRowH);
                    if (idx < commits_.size()) {
                        hoveredIndex_ = idx;
                        if (ptr->leftClick) {
                            selectedIndex_ = idx;
                            clicked = commits_[idx];
                        }
                    } else {
                        hoveredIndex_.reset();
                    }
                } else {
                    hoveredIndex_.reset();
                }
            } else {
                hoveredIndex_.reset();
            }
        }
    }

    if (!clicked.has_value() && !commits_.empty()) {
        const std::size_t pageRows = std::max<std::size_t>(
            1, static_cast<std::size_t>(std::max(1.0f, std::floor(listRect_.h / kRowH))) - 1
        );
        auto ensureRowVisible = [&](std::size_t idx) {
            const float rowTop = static_cast<float>(idx) * kRowH;
            const float rowBot = rowTop + kRowH + 8.0f;
            const float cur = scrollY_.offset();
            if (rowTop < cur) scrollY_.jumpTo(rowTop, maxScroll);
            else if (rowBot > cur + listRect_.h) scrollY_.jumpTo(rowBot - listRect_.h, maxScroll);
        };
        for (const auto& ev : frame.controls) {
            const auto* k = std::get_if<kit2d::KeyEvent>(&ev);
            if (!k || !k->pressed) continue;
            const std::size_t curIdx = selectedIndex_.value_or(0);
            if (k->key == kit2d::Key::Down) {
                const std::size_t next = selectedIndex_.has_value() ? std::min(commits_.size() - 1, curIdx + 1) : 0;
                selectedIndex_ = next;
                ensureRowVisible(next);
            } else if (k->key == kit2d::Key::Up) {
                const std::size_t prev = selectedIndex_.has_value() ? (curIdx > 0 ? curIdx - 1 : 0) : 0;
                selectedIndex_ = prev;
                ensureRowVisible(prev);
            } else if (k->key == kit2d::Key::PageDown) {
                const std::size_t next = std::min(commits_.size() - 1, curIdx + pageRows);
                selectedIndex_ = next;
                ensureRowVisible(next);
            } else if (k->key == kit2d::Key::PageUp) {
                const std::size_t prev = (curIdx > pageRows) ? (curIdx - pageRows) : 0;
                selectedIndex_ = prev;
                ensureRowVisible(prev);
            } else if (k->key == kit2d::Key::Home) {
                selectedIndex_ = 0;
                ensureRowVisible(0);
            } else if (k->key == kit2d::Key::End) {
                selectedIndex_ = commits_.size() - 1;
                ensureRowVisible(*selectedIndex_);
            } else if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                const std::size_t idx = selectedIndex_.value_or(0);
                selectedIndex_ = idx;
                ensureRowVisible(idx);
                clicked = commits_[idx];
            }
        }
    }

    scrollY_.step(maxScroll);
    return clicked;
}

void GitHistoryView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect(area));

    auto& tr = kitui::TextRenderer::instance();
    const float smallPx = tr.smallFontPx();
    const float smallLineH = tr.lineHeight(smallPx);

    // Header strip
    const kitui::RectF hdr { area.x, area.y, area.w, kHeaderH };
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(hdr));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ hdr.x, hdr.bottom() - 1.0f, hdr.w, 1.0f }));

    std::string hdrText = targetPath_.empty()
        ? "Git History"
        : ("History: " + targetPath_.filename().string() + " (" + std::to_string(commits_.size()) + " commits)  |  Click a commit to view diff");
    tr.drawTextFitted(g, hdrText, hdr.x + 10.0f, hdr.y + (kHeaderH - smallLineH) * 0.5f, hdr.w - 20.0f, smallPx, theme.textSecondary);

    listRect_ = { area.x, hdr.bottom(), area.w, std::max(0.0f, area.bottom() - hdr.bottom()) };
    const kit2d::Rect clip = kitui::draw::toIntRect(listRect_);
    g.setClipRect(&clip);

    if (commits_.empty()) {
        tr.drawTextFitted(g, emptyMessage_, listRect_.x + 12.0f, listRect_.y + 12.0f, listRect_.w - 24.0f, smallPx, theme.textSecondary);
        g.setClipRect(nullptr);
        return;
    }

    const float scrollOff = scrollY_.offset();
    const float hashColW = 74.0f;
    const float dateColW = 88.0f;
    const float authorColW = std::min(140.0f, std::max(80.0f, listRect_.w * 0.18f));
    const float subjectX = listRect_.x + 12.0f + hashColW + dateColW + authorColW + 14.0f;
    const float subjectW = std::max(60.0f, listRect_.right() - subjectX - 16.0f);

    for (std::size_t i = 0; i < commits_.size(); ++i) {
        const float y = listRect_.y + static_cast<float>(i) * kRowH - scrollOff;
        if (y + kRowH < listRect_.y || y > listRect_.bottom()) continue;

        const kitui::RectF rowRect { listRect_.x, y, listRect_.w, kRowH };
        const bool selected = selectedIndex_.has_value() && *selectedIndex_ == i;
        const bool hovered = hoveredIndex_.has_value() && *hoveredIndex_ == i;

        if (selected) {
            setColor(g, theme.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, theme.accent);
            g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.y, 3.0f, rowRect.h }));
        } else if (hovered) {
            setColor(g, { theme.surfaceSelected.r, theme.surfaceSelected.g, theme.surfaceSelected.b, 120 });
            g.fillRect(kitui::draw::toIntRect(rowRect));
        }
        kitui::draw::drawRipple(g, theme, rowRect);

        const auto& c = commits_[i];
        const float textY = y + (kRowH - smallLineH) * 0.5f;

        // Commit hash pill
        const kitui::RectF pill { listRect_.x + 10.0f, y + 4.0f, hashColW - 8.0f, kRowH - 8.0f };
        setColor(g, theme.badgeBg);
        g.fillRect(kitui::draw::toIntRect(pill));
        tr.drawTextFitted(g, c.hash, pill.x + 6.0f, textY, pill.w - 10.0f, smallPx, theme.accent);

        // Date
        tr.drawTextFitted(g, c.date, listRect_.x + 12.0f + hashColW, textY, dateColW - 6.0f, smallPx, theme.textDisabled);

        // Author
        tr.drawTextFitted(g, c.author, listRect_.x + 12.0f + hashColW + dateColW, textY, authorColW - 8.0f, smallPx, theme.textSecondary);

        // Subject
        tr.drawTextFitted(g, c.subject, subjectX, textY, subjectW, smallPx, theme.textPrimary);

        // Subtle row separator
        setColor(g, { theme.border.r, theme.border.g, theme.border.b, 80 });
        g.fillRect(kitui::draw::toIntRect({ rowRect.x + 10.0f, rowRect.bottom() - 1.0f, rowRect.w - 20.0f, 1.0f }));
    }

    // Subtle scrollbar thumb
    const float contentH = static_cast<float>(commits_.size()) * kRowH + 8.0f;
    if (contentH > listRect_.h && listRect_.h > 20.0f) {
        const float maxScroll = contentH - listRect_.h;
        const float thumbH = std::max(24.0f, (listRect_.h / contentH) * listRect_.h);
        const float ratio = maxScroll > 0.0f ? std::clamp(scrollOff / maxScroll, 0.0f, 1.0f) : 0.0f;
        const float thumbY = listRect_.y + ratio * (listRect_.h - thumbH);
        setColor(g, theme.border);
        g.fillRect(kitui::draw::toIntRect({ listRect_.right() - 7.0f, thumbY, 5.0f, thumbH }));
    }

    g.setClipRect(nullptr);
}

} // namespace codeblast
