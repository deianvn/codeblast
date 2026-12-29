#include "GitViews.hpp"

#include "kitui/TextRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace codeblast {
namespace {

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

} // namespace

// ============================================================================
// CodeDiffView
// ============================================================================

void CodeDiffView::setDiff(std::string title, std::string subtitle, std::string_view unifiedDiff) {
    title_ = std::move(title);
    subtitle_ = std::move(subtitle);
    lines_.clear();
    addedCount_ = 0;
    removedCount_ = 0;
    scrollY_.jumpTo(0.0f);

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
                lines_.push_back({ DiffLineKind::FileHeader, 0, 0, std::move(header) });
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
                    lines_.push_back({ DiffLineKind::Info, 0, 0, std::string(raw) });
                }
            } else if (raw.rfind("@@ ", 0) == 0) {
                parseHunkHeader(raw, oldLine, newLine);
                inHunk = true;
                lines_.push_back({ DiffLineKind::HunkHeader, 0, 0, std::string(raw) });
            } else if (inHunk && !raw.empty() && raw[0] == '+') {
                lines_.push_back({ DiffLineKind::Added, 0, newLine++, expandTabs(raw.substr(1)) });
                ++addedCount_;
            } else if (inHunk && !raw.empty() && raw[0] == '-') {
                lines_.push_back({ DiffLineKind::Removed, oldLine++, 0, expandTabs(raw.substr(1)) });
                ++removedCount_;
            } else if (inHunk && !raw.empty() && raw[0] == ' ') {
                lines_.push_back({ DiffLineKind::Context, oldLine++, newLine++, expandTabs(raw.substr(1)) });
            } else if (inHunk && raw.rfind("\\ No newline", 0) == 0) {
                lines_.push_back({ DiffLineKind::Info, 0, 0, std::string(raw) });
            } else if (!raw.empty()) {
                lines_.push_back({ DiffLineKind::Info, 0, 0, expandTabs(raw) });
            }
        }

        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }

    if (lines_.empty()) {
        lines_.push_back({ DiffLineKind::Info, 0, 0, "No differences found (working tree clean)." });
    }
}

void CodeDiffView::handleFrame(kitui::RectF area, const kit2d::EventFrame& frame) {
    const float headerH = 28.0f;
    bodyRect_ = { area.x, area.y + headerH, area.w, std::max(0.0f, area.h - headerH) };

    auto& tr = kitui::TextRenderer::instance();
    const float rowH = std::max(18.0f, std::round(tr.lineHeight(tr.codeFontPx()) * 1.15f));
    const float contentH = static_cast<float>(lines_.size()) * rowH + 24.0f;
    const float maxScroll = std::max(0.0f, contentH - bodyRect_.h);

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if ((ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) && bodyRect_.contains(ptr->x, ptr->y)) {
                scrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, rowH * 1.5f);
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

    // 1. Compact info bar below the editor tab bar (title/subtitle + +N / -M stats pills)
    const float headerH = 28.0f;
    const kitui::RectF headerBar { area.x, area.y, area.w, headerH };
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(headerBar));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ headerBar.x, headerBar.bottom() - 1.0f, headerBar.w, 1.0f }));

    const std::string addLbl = "+" + std::to_string(addedCount_);
    const std::string delLbl = "-" + std::to_string(removedCount_);
    const float addW = std::max(32.0f, tr.measureWidth(addLbl, smallPx) + 14.0f);
    const float delW = std::max(32.0f, tr.measureWidth(delLbl, smallPx) + 14.0f);
    const kitui::RectF delPill { area.right() - delW - 10.0f, area.y + 3.0f, delW, 22.0f };
    const kitui::RectF addPill { delPill.x - addW - 6.0f, area.y + 3.0f, addW, 22.0f };

    const kit2d::Color addBg = light ? kit2d::Color { 220, 252, 231, 255 } : kit2d::Color { 20, 74, 44, 220 };
    const kit2d::Color addFg = light ? kit2d::Color { 21, 128, 61, 255 } : kit2d::Color { 134, 239, 172, 255 };
    const kit2d::Color delBg = light ? kit2d::Color { 254, 226, 226, 255 } : kit2d::Color { 92, 26, 32, 220 };
    const kit2d::Color delFg = light ? kit2d::Color { 185, 28, 28, 255 } : kit2d::Color { 252, 165, 165, 255 };

    if (addPill.x > area.x + 100.0f) {
        setColor(g, addBg);
        g.fillRect(kitui::draw::toIntRect(addPill));
        tr.drawTextFitted(g, addLbl, addPill.x + 7.0f, addPill.y + (addPill.h - smallLineH) * 0.5f, addPill.w - 10.0f, smallPx, addFg);

        setColor(g, delBg);
        g.fillRect(kitui::draw::toIntRect(delPill));
        tr.drawTextFitted(g, delLbl, delPill.x + 7.0f, delPill.y + (delPill.h - smallLineH) * 0.5f, delPill.w - 10.0f, smallPx, delFg);
    }

    const std::string headerText = subtitle_.empty() ? title_ : (title_ + "   |   " + subtitle_);
    const float titleMaxW = std::max(60.0f, addPill.x - area.x - 20.0f);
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

    // Gutter background column
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, bodyRect_.y, gutterTotalW, bodyRect_.h }));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x + gutter1W, bodyRect_.y, 1.0f, bodyRect_.h }));
    g.fillRect(kitui::draw::toIntRect({ bodyRect_.x + gutterTotalW, bodyRect_.y, 1.0f, bodyRect_.h }));

    const kit2d::Color rowAddBg = light ? kit2d::Color { 228, 252, 236, 255 } : kit2d::Color { 19, 58, 38, 195 };
    const kit2d::Color gutterAddBg = light ? kit2d::Color { 202, 245, 217, 255 } : kit2d::Color { 24, 78, 48, 220 };
    const kit2d::Color rowDelBg = light ? kit2d::Color { 254, 232, 232, 255 } : kit2d::Color { 78, 24, 30, 195 };
    const kit2d::Color gutterDelBg = light ? kit2d::Color { 252, 206, 206, 255 } : kit2d::Color { 104, 30, 38, 220 };
    const kit2d::Color hunkBg = light ? kit2d::Color { 224, 242, 254, 255 } : kit2d::Color { 22, 44, 72, 210 };

    const float scrollOff = scrollY_.offset();
    const std::size_t firstRow = scrollOff > 0.0f ? static_cast<std::size_t>(scrollOff / rowH) : 0;
    const std::size_t maxVisible = static_cast<std::size_t>(bodyRect_.h / rowH) + 3;
    const std::size_t endRow = std::min(lines_.size(), firstRow + maxVisible);

    for (std::size_t i = firstRow; i < endRow; ++i) {
        const auto& dl = lines_[i];
        const float y = bodyRect_.y + 4.0f + static_cast<float>(i) * rowH - scrollOff;
        if (y + rowH < bodyRect_.y || y > bodyRect_.bottom()) continue;

        const kitui::RectF rowRect { bodyRect_.x, y, bodyRect_.w, rowH };
        const float textY = y + (rowH - codeLineH) * 0.5f;
        const float smallY = y + (rowH - smallLineH) * 0.5f;

        if (dl.kind == DiffLineKind::FileHeader) {
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, theme.border);
            g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.y, rowRect.w, 1.0f }));
            g.fillRect(kitui::draw::toIntRect({ rowRect.x, rowRect.bottom() - 1.0f, rowRect.w, 1.0f }));
            tr.drawTextFitted(g, dl.text, bodyRect_.x + 12.0f, smallY, bodyRect_.w - 24.0f, smallPx, theme.accent);
            continue;
        }

        if (dl.kind == DiffLineKind::HunkHeader) {
            setColor(g, hunkBg);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            tr.drawTextFitted(g, dl.text, bodyRect_.x + gutterTotalW + 10.0f, smallY, bodyRect_.w - gutterTotalW - 20.0f, smallPx, theme.accent);
            continue;
        }

        if (dl.kind == DiffLineKind::Info) {
            tr.drawTextFitted(g, dl.text, bodyRect_.x + gutterTotalW + 10.0f, smallY, bodyRect_.w - gutterTotalW - 20.0f, smallPx, theme.textSecondary);
            continue;
        }

        if (dl.kind == DiffLineKind::Added) {
            setColor(g, rowAddBg);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, gutterAddBg);
            g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, gutterTotalW, rowH }));
        } else if (dl.kind == DiffLineKind::Removed) {
            setColor(g, rowDelBg);
            g.fillRect(kitui::draw::toIntRect(rowRect));
            setColor(g, gutterDelBg);
            g.fillRect(kitui::draw::toIntRect({ bodyRect_.x, y, gutterTotalW, rowH }));
        }

        // Dual line numbers
        if (dl.oldLine > 0) {
            const std::string ln = std::to_string(dl.oldLine);
            const float w = tr.measureWidth(ln, smallPx);
            tr.drawTextFitted(g, ln, bodyRect_.x + gutter1W - w - 6.0f, smallY, gutter1W - 8.0f, smallPx, theme.textDisabled);
        }
        if (dl.newLine > 0) {
            const std::string ln = std::to_string(dl.newLine);
            const float w = tr.measureWidth(ln, smallPx);
            tr.drawTextFitted(g, ln, bodyRect_.x + gutterTotalW - w - 6.0f, smallY, gutter2W - 8.0f, smallPx, theme.textDisabled);
        }

        // Sign column (+ / -)
        if (dl.kind == DiffLineKind::Added) {
            tr.drawTextFitted(g, "+", bodyRect_.x + gutterTotalW + 6.0f, textY, signW, codePx, addFg);
        } else if (dl.kind == DiffLineKind::Removed) {
            tr.drawTextFitted(g, "-", bodyRect_.x + gutterTotalW + 6.0f, textY, signW, codePx, delFg);
        }

        // Code line
        const kit2d::Color codeColor = (dl.kind == DiffLineKind::Added)
            ? (light ? kit2d::Color { 15, 68, 35, 255 } : kit2d::Color { 220, 252, 231, 255 })
            : (dl.kind == DiffLineKind::Removed)
                ? (light ? kit2d::Color { 127, 29, 29, 255 } : kit2d::Color { 254, 215, 215, 255 })
                : theme.textPrimary;
        tr.drawTextFitted(g, dl.text, codeX, textY, codeW, codePx, codeColor);
    }

    // Subtle vertical scrollbar thumb
    const float contentH = static_cast<float>(lines_.size()) * rowH + 24.0f;
    if (contentH > bodyRect_.h && bodyRect_.h > 20.0f) {
        const float maxScroll = contentH - bodyRect_.h;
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
