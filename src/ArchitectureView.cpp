#include "ArchitectureView.hpp"

#include "kitui/IconAtlas.hpp"
#include "kitui/TextRenderer.hpp"
#include "kitui/Widgets.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace codeblast {
namespace {

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

kit2d::Color diffColor(DiffStatus status, const kitui::Theme& theme) noexcept {
    switch (status) {
    case DiffStatus::Added:    return { 74, 222, 128, 255 };
    case DiffStatus::Modified: return { 251, 191, 36, 255 };
    case DiffStatus::Removed:  return { 239, 68, 68, 255 };
    case DiffStatus::Unchanged: return theme.border;
    }
    return theme.border;
}

kit2d::Color healthColor(HealthLevel level) noexcept {
    switch (level) {
    case HealthLevel::SplitCandidate: return { 239, 68, 68, 255 };
    case HealthLevel::Warning:        return { 251, 191, 36, 255 };
    case HealthLevel::Healthy:        return { 52, 211, 153, 255 };
    }
    return { 52, 211, 153, 255 };
}

void drawCleanEdge(kit2d::Graphics& g, int x1, int y1, int x2, int y2, kit2d::Color c, bool bold) {
    setColor(g, c);
    // Crisp orthogonal L/Z-routing for cleaner readability than chaotic diagonals
    const int midX = (x1 + x2) / 2;
    g.drawLine(x1, y1, midX, y1);
    g.drawLine(midX, y1, midX, y2);
    g.drawLine(midX, y2, x2, y2);
    if (bold) {
        g.drawLine(x1, y1 + 1, midX, y1 + 1);
        g.drawLine(midX + 1, y1, midX + 1, y2);
        g.drawLine(midX, y2 + 1, x2, y2 + 1);
    }
    // Small directional chevron at (x2, y2)
    const int dir = (x2 >= midX) ? -1 : 1;
    g.drawLine(x2, y2, x2 + dir * 6, y2 - 4);
    g.drawLine(x2, y2, x2 + dir * 6, y2 + 4);
}

} // namespace

void ArchitectureView::setGraph(ArchitectureGraph graph) {
    graph_ = std::move(graph);
    depDialogId_.clear();
    if (zoomLevel_ == ArchZoomLevel::ComponentZoom && !graph_.findComponent(focusedComponentId_)) {
        zoomOutToSystem();
    } else if (zoomLevel_ == ArchZoomLevel::Classes && !focusedModuleId_.empty() && !graph_.findModule(focusedModuleId_)) {
        zoomOutToSystem();
    }
}

void ArchitectureView::drillIntoApp() {
    depDialogId_.clear();
    scrollY_.jumpTo(0.0f);
    if (graph_.modules.size() > 1) {
        zoomLevel_ = ArchZoomLevel::Modules;
        focusedModuleId_.clear();
    } else {
        zoomLevel_ = ArchZoomLevel::Classes;
        focusedModuleId_ = graph_.modules.empty() ? "" : graph_.modules.front().id;
    }
    selectedClassId_.clear();
}

void ArchitectureView::zoomIntoModule(const std::string& moduleId) {
    if (graph_.findModule(moduleId)) {
        focusedModuleId_ = moduleId;
        zoomLevel_ = ArchZoomLevel::Classes;
        selectedClassId_.clear();
        scrollY_.jumpTo(0.0f);
    }
}

void ArchitectureView::zoomIntoComponent(const std::string& componentId) {
    if (const auto* c = graph_.findComponent(componentId)) {
        if (focusedModuleId_.empty()) focusedModuleId_ = c->moduleId;
        focusedComponentId_ = componentId;
        zoomLevel_ = ArchZoomLevel::ComponentZoom;
        scrollY_.jumpTo(0.0f);
    }
}

bool ArchitectureView::focusFile(const std::filesystem::path& filePath) {
    const std::string targetStem = filePath.stem().string();
    const std::string targetName = filePath.filename().string();
    for (const auto& c : graph_.components) {
        if (c.primaryFile == filePath || c.primaryFile.filename().string() == targetName) {
            focusedModuleId_ = c.moduleId;
            zoomIntoComponent(c.id);
            return true;
        }
        for (const auto& fn : c.functions) {
            if (fn.filePath == filePath || fn.filePath.filename().string() == targetName) {
                focusedModuleId_ = c.moduleId;
                zoomIntoComponent(c.id);
                return true;
            }
        }
    }
    for (const auto& c : graph_.components) {
        if (!targetStem.empty() && (c.name == targetStem || c.primaryFile.stem().string() == targetStem)) {
            focusedModuleId_ = c.moduleId;
            zoomIntoComponent(c.id);
            return true;
        }
    }
    return false;
}

void ArchitectureView::zoomOutOneLevel() noexcept {
    scrollY_.jumpTo(0.0f);
    if (zoomLevel_ == ArchZoomLevel::ComponentZoom) {
        focusedComponentId_.clear();
        zoomLevel_ = ArchZoomLevel::Classes;
    } else if (zoomLevel_ == ArchZoomLevel::Classes) {
        selectedClassId_.clear();
        if (graph_.modules.size() > 1) {
            focusedModuleId_.clear();
            zoomLevel_ = ArchZoomLevel::Modules;
        } else {
            focusedModuleId_.clear();
            zoomLevel_ = ArchZoomLevel::AppOverview;
        }
    } else if (zoomLevel_ == ArchZoomLevel::Modules) {
        focusedModuleId_.clear();
        zoomLevel_ = ArchZoomLevel::AppOverview;
    }
}

void ArchitectureView::zoomOutToSystem() noexcept {
    zoomLevel_ = ArchZoomLevel::AppOverview;
    focusedModuleId_.clear();
    selectedClassId_.clear();
    focusedComponentId_.clear();
    depDialogId_.clear();
    scrollY_.jumpTo(0.0f);
}

std::vector<const ArchComponent*> ArchitectureView::filteredComponentsInScope() const {
    std::vector<const ArchComponent*> out;
    for (const auto& c : graph_.components) {
        if (!focusedModuleId_.empty() && c.moduleId != focusedModuleId_) continue;
        if (filterMode_ == ArchFilterMode::DiffOnly && c.diffStatus == DiffStatus::Unchanged) continue;
        if (filterMode_ == ArchFilterMode::HotspotsOnly &&
            c.splitCandidateCount == 0 && !c.inCycle && c.maxFunctionLines < 60) {
            continue;
        }
        out.push_back(&c);
    }
    return out;
}

std::optional<ArchAction> ArchitectureView::handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame) {
    scrollY_.step(maxScrollY_);

    for (const auto& ctrlEv : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ctrlEv)) {
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                if (!depDialogId_.empty()) { closeDependencyDialog(); return std::nullopt; }
                if (zoomLevel_ != ArchZoomLevel::AppOverview) { zoomOutOneLevel(); return std::nullopt; }
                if (canReturnToWorkspace_) {
                    return ArchAction { ArchAction::Kind::ReturnToWorkspace, {}, 1, {}, std::nullopt, 0.0f, 0.0f };
                }
            }
            if (k->key == kit2d::Key::Down) { scrollY_.nudge(40.0f, maxScrollY_); return std::nullopt; }
            if (k->key == kit2d::Key::Up) { scrollY_.nudge(-40.0f, maxScrollY_); return std::nullopt; }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;
        mouseX_ = ptr->x;
        mouseY_ = ptr->y;
        if (!viewport.contains(ptr->x, ptr->y)) continue;

        if (!depDialogId_.empty()) {
            if (ptr->leftClick) {
                if (depDialogCloseRect_.contains(ptr->x, ptr->y) || !depDialogRect_.contains(ptr->x, ptr->y)) {
                    closeDependencyDialog();
                }
            }
            return std::nullopt;
        }

        if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
            scrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 22.0f);
            return std::nullopt;
        }

        // Right-click -> request Fix Prompt context menu on components, functions, or insights
        if (ptr->rightClick) {
            for (const auto& ir : insightRects_) {
                if (ir.rect.contains(ptr->x, ptr->y)) {
                    return ArchAction {
                        ArchAction::Kind::RequestFixPrompt,
                        ir.insight.filePath,
                        ir.insight.line,
                        ir.insight.componentId,
                        std::nullopt,
                        ptr->x, ptr->y
                    };
                }
            }
            if (zoomLevel_ == ArchZoomLevel::Classes) {
                for (const auto& cr : cardRects_) {
                    if (cr.rect.contains(ptr->x, ptr->y)) {
                        return ArchAction {
                            ArchAction::Kind::RequestFixPrompt,
                            {}, 1, cr.id, std::nullopt, ptr->x, ptr->y
                        };
                    }
                }
            } else if (zoomLevel_ == ArchZoomLevel::ComponentZoom) {
                for (const auto& fr : funcRects_) {
                    if (fr.rect.contains(ptr->x, ptr->y)) {
                        return ArchAction {
                            ArchAction::Kind::RequestFixPrompt,
                            fr.filePath, fr.line, focusedComponentId_, fr.funcIndex, ptr->x, ptr->y
                        };
                    }
                }
            }
            return std::nullopt;
        }

        if (!ptr->leftClick) continue;

        // Top bar controls
        if ((zoomLevel_ != ArchZoomLevel::AppOverview || canReturnToWorkspace_) && backBtnRect_.contains(ptr->x, ptr->y)) {
            if (zoomLevel_ != ArchZoomLevel::AppOverview) {
                zoomOutOneLevel();
                return std::nullopt;
            }
            return ArchAction { ArchAction::Kind::ReturnToWorkspace, {}, 1, {}, std::nullopt, 0.0f, 0.0f };
        }
        if (filterAllRect_.contains(ptr->x, ptr->y)) { setFilterMode(ArchFilterMode::All); return std::nullopt; }
        if (filterDiffRect_.contains(ptr->x, ptr->y)) { setFilterMode(ArchFilterMode::DiffOnly); return std::nullopt; }
        if (filterHotRect_.contains(ptr->x, ptr->y)) { setFilterMode(ArchFilterMode::HotspotsOnly); return std::nullopt; }
        if (refreshBtnRect_.contains(ptr->x, ptr->y)) {
            return ArchAction { ArchAction::Kind::RefreshRequested, {}, 1, {}, std::nullopt, 0.0f, 0.0f };
        }

        // Insights strip click -> jump straight to offending function or class
        for (const auto& ir : insightRects_) {
            if (ir.rect.contains(ptr->x, ptr->y)) {
                if (!ir.insight.filePath.empty()) {
                    return ArchAction { ArchAction::Kind::OpenFunctionCode, ir.insight.filePath, ir.insight.line, {}, std::nullopt, 0.0f, 0.0f };
                }
                if (!ir.insight.componentId.empty()) {
                    zoomIntoComponent(ir.insight.componentId);
                    return std::nullopt;
                }
            }
        }

        // Level 0: Multi-Project Workspace OR Single App Overview
        if (zoomLevel_ == ArchZoomLevel::AppOverview) {
            if (graph_.isMultiProject) {
                for (const auto& pr : projectCardRects_) {
                    if (pr.rect.contains(ptr->x, ptr->y)) {
                        for (const auto& proj : graph_.projects) {
                            if (proj.id == pr.id) {
                                return ArchAction { ArchAction::Kind::OpenSubProject, proj.rootPath, 1, proj.id, std::nullopt, 0.0f, 0.0f };
                            }
                        }
                    }
                }
                return std::nullopt;
            }
            if (appCardRect_.contains(ptr->x, ptr->y)) {
                drillIntoApp();
                return std::nullopt;
            }
            for (const auto& dr : depCardRects_) {
                if (dr.rect.contains(ptr->x, ptr->y)) {
                    openDependencyDialog(dr.id);
                    return std::nullopt;
                }
            }
        } else if (zoomLevel_ == ArchZoomLevel::Modules) {
            for (const auto& mr : moduleCardRects_) {
                if (mr.rect.contains(ptr->x, ptr->y)) {
                    zoomIntoModule(mr.id);
                    return std::nullopt;
                }
            }
        } else if (zoomLevel_ == ArchZoomLevel::Classes) {
            for (const auto& cr : cardRects_) {
                if (cr.rect.contains(ptr->x, ptr->y)) {
                    if (selectedClassId_ == cr.id) {
                        // Second click on selected class zooms into its functions
                        zoomIntoComponent(cr.id);
                    } else {
                        // First click selects the class to spotlight ONLY its connections cleanly
                        selectedClassId_ = cr.id;
                    }
                    return std::nullopt;
                }
            }
            selectedClassId_.clear();
        } else if (zoomLevel_ == ArchZoomLevel::ComponentZoom) {
            for (const auto& fr : funcRects_) {
                if (fr.rect.contains(ptr->x, ptr->y)) {
                    return ArchAction { ArchAction::Kind::OpenFunctionCode, fr.filePath, fr.line, {}, std::nullopt, 0.0f, 0.0f };
                }
            }
            for (const auto& nr : neighborRects_) {
                if (nr.rect.contains(ptr->x, ptr->y)) {
                    zoomIntoComponent(nr.id);
                    return std::nullopt;
                }
            }
        }
    }
    return std::nullopt;
}

void ArchitectureView::renderTopBar(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF bar) {
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(bar));
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ bar.x, bar.bottom() - 1.0f, bar.w, 1.0f }));

    float x = bar.x + 14.0f;
    const float y = bar.y + 5.0f;
    const float bh = bar.h - 10.0f;

    if (zoomLevel_ != ArchZoomLevel::AppOverview || canReturnToWorkspace_) {
        backBtnRect_ = { x, y, 86.0f, bh };
        kitui::draw::drawButton(g, theme, backBtnRect_, "< Back", kitui::ButtonVariant::Secondary, false, true);
        x += 94.0f;
    } else {
        backBtnRect_ = {};
    }

    float rx = bar.right() - 10.0f - topBarRightInset_;
    auto placeRight = [&](float w) -> kitui::RectF {
        rx -= w;
        kitui::RectF r { rx, y, w, bh };
        rx -= 6.0f;
        return r;
    };

    auto drawArchIconBtn = [&](kitui::RectF r, kitui::IconId icon, bool active, bool dangerStyle) {
        const bool hovered = r.contains(mouseX_, mouseY_);
        const kit2d::Color fill = active
            ? (dangerStyle ? kit2d::Color { theme.danger.r, theme.danger.g, theme.danger.b, 55 } : theme.surfaceSelected)
            : (hovered ? theme.surfaceElevated : theme.badgeBg);
        setColor(g, fill);
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme, r);
        setColor(g, active ? (dangerStyle ? theme.danger : theme.focusRing) : (hovered ? theme.focusRing : theme.border));
        g.drawRect(kitui::draw::toIntRect(r));
        const float icoSz = 16.0f;
        const kit2d::Color icoCol = active
            ? (dangerStyle ? theme.danger : theme.accent)
            : (dangerStyle ? kit2d::Color { theme.danger.r, theme.danger.g, theme.danger.b, 210 } : theme.textPrimary);
        kitui::IconAtlas::instance().draw(
            g, icon,
            r.x + (r.w - icoSz) * 0.5f,
            r.y + (r.h - icoSz) * 0.5f,
            icoSz, icoCol
        );
    };

    refreshBtnRect_ = placeRight(30.0f);
    filterHotRect_  = placeRight(30.0f);
    filterDiffRect_ = placeRight(30.0f);
    filterAllRect_  = placeRight(30.0f);

    drawArchIconBtn(refreshBtnRect_, kitui::IconId::ToolbarRefresh, false, false);
    drawArchIconBtn(filterHotRect_,  kitui::IconId::ToolbarHotspots, filterMode_ == ArchFilterMode::HotspotsOnly, true);
    drawArchIconBtn(filterDiffRect_, kitui::IconId::ToolbarDiff,     filterMode_ == ArchFilterMode::DiffOnly, false);
    drawArchIconBtn(filterAllRect_,  kitui::IconId::ToolbarAll,      filterMode_ == ArchFilterMode::All, false);

    std::string breadcrumb = graph_.appName.empty() ? "Workspace" : graph_.appName;
    if (zoomLevel_ == ArchZoomLevel::AppOverview) {
        if (graph_.isMultiProject) {
            breadcrumb += "  (" + std::to_string(graph_.projects.size()) + " projects  |  " +
                          std::to_string(graph_.projectEdges.size()) + " links)";
        } else {
            breadcrumb += "  (" + graph_.buildSystem + "  |  " + std::to_string(graph_.dependencies.size()) +
                          " deps  |  " + std::to_string(graph_.externalSystems.size()) + " external)";
        }
    } else if (zoomLevel_ == ArchZoomLevel::Modules) {
        breadcrumb += "  >  Modules (" + std::to_string(graph_.modules.size()) + ")";
    } else if (zoomLevel_ == ArchZoomLevel::Classes) {
        const auto* mod = graph_.findModule(focusedModuleId_);
        breadcrumb += "  >  " + (mod ? mod->name : std::string("Classes")) + "  (click once to trace, twice to zoom)";
    } else if (zoomLevel_ == ArchZoomLevel::ComponentZoom) {
        const auto* comp = graph_.findComponent(focusedComponentId_);
        breadcrumb += "  >  " + (comp ? comp->name : focusedComponentId_) + "  (Functions)";
    }
    auto& tr = kitui::TextRenderer::instance();
    const float crumbPx = tr.uiFontPx();
    const float maxCrumbW = std::max(40.0f, rx - x - 10.0f);
    tr.drawTextFitted(g, breadcrumb, x, bar.y + (bar.h - tr.lineHeight(crumbPx)) * 0.5f, maxCrumbW, crumbPx, theme.textPrimary);
}

void ArchitectureView::renderWorkspaceOverview(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    projectCardRects_.clear();
    depCardRects_.clear();
    appCardRect_ = {};
    const kit2d::Rect clip = kitui::draw::toIntRect(area);
    g.setClipRect(&clip);

    const float cardW = 244.0f;
    const float cardH = 108.0f;
    const float gapX = 44.0f;
    const float gapY = 34.0f;
    const std::size_t cols = std::max<std::size_t>(1, static_cast<std::size_t>((area.w - 32.0f + gapX) / (cardW + gapX)));
    const std::size_t rows = (graph_.projects.size() + cols - 1) / cols;
    maxScrollY_ = std::max(0.0f, 36.0f + static_cast<float>(rows) * (cardH + gapY) - area.h);
    const float curScrollY = std::clamp(scrollY_.offset(), 0.0f, maxScrollY_);

    std::unordered_map<std::string, kitui::RectF> posMap;
    const float gridW = static_cast<float>(std::min(cols, graph_.projects.size())) * cardW +
                        static_cast<float>(std::max<std::size_t>(1, std::min(cols, graph_.projects.size())) - 1) * gapX;
    const float startX = area.x + std::max(20.0f, (area.w - gridW) * 0.5f);

    for (std::size_t i = 0; i < graph_.projects.size(); ++i) {
        const std::size_t col = i % cols;
        const std::size_t row = i / cols;
        const kitui::RectF r {
            startX + static_cast<float>(col) * (cardW + gapX),
            area.y + 24.0f + static_cast<float>(row) * (cardH + gapY) - curScrollY,
            cardW,
            cardH
        };
        posMap[graph_.projects[i].id] = r;
        projectCardRects_.push_back({ graph_.projects[i].id, r });
    }

    // Draw inter-project dependency edges behind cards
    for (const auto& edge : graph_.projectEdges) {
        const auto fromIt = posMap.find(edge.fromProjectId);
        const auto toIt = posMap.find(edge.toProjectId);
        if (fromIt == posMap.end() || toIt == posMap.end()) continue;
        const auto& a = fromIt->second;
        const auto& b = toIt->second;
        const bool toRight = b.centerX() >= a.centerX();
        const int x1 = toRight ? static_cast<int>(a.right()) : static_cast<int>(a.x);
        const int y1 = static_cast<int>(a.centerY());
        const int x2 = toRight ? static_cast<int>(b.x) : static_cast<int>(b.right());
        const int y2 = static_cast<int>(b.centerY());
        drawCleanEdge(g, x1, y1, x2, y2, theme.accent, false);
    }

    // Draw each project card
    for (const auto& proj : graph_.projects) {
        const auto it = posMap.find(proj.id);
        if (it == posMap.end()) continue;
        const auto& r = it->second;
        if (r.bottom() < area.y - 20.0f || r.y > area.bottom() + 20.0f) continue;

        setColor(g, theme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme, r);
        g.setClipRect(&clip);
        setColor(g, theme.focusRing);
        g.drawRect(kitui::draw::toIntRect(r));

        // Build-system badge on top right
        const float badgeW = std::min(76.0f, static_cast<float>(proj.buildSystem.size()) * 7.0f + 14.0f);
        const kitui::RectF badge { r.right() - badgeW - 10.0f, r.y + 10.0f, badgeW, 20.0f };
        setColor(g, theme.surfaceSelected);
        g.fillRect(kitui::draw::toIntRect(badge));
        setColor(g, theme.border);
        g.drawRect(kitui::draw::toIntRect(badge));
        kitui::draw::drawTextFitted(
            g, proj.buildSystem,
            static_cast<int>(badge.x) + 6, static_cast<int>(badge.y) + 4,
            static_cast<int>(badge.w) - 10, 1, theme.accent
        );

        // Project name
        kitui::draw::drawTextFitted(
            g, proj.name,
            static_cast<int>(r.x) + 12, static_cast<int>(r.y) + 12,
            static_cast<int>(r.w - badgeW) - 28, 2, theme.textPrimary
        );

        // Stats
        const std::string stats = std::to_string(proj.fileCount) + " source files  •  " +
                                  std::to_string(proj.depCount) + " deps";
        kitui::draw::drawTextFitted(
            g, stats,
            static_cast<int>(r.x) + 12, static_cast<int>(r.y) + 46,
            static_cast<int>(r.w) - 24, 1, theme.textSecondary
        );

        kitui::draw::drawTextFitted(
            g, "Click to inspect architecture  >",
            static_cast<int>(r.x) + 12, static_cast<int>(r.bottom()) - 24,
            static_cast<int>(r.w) - 24, 1, theme.accent
        );
    }

    g.setClipRect(nullptr);
}

void ArchitectureView::renderAppOverview(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    if (graph_.isMultiProject) {
        renderWorkspaceOverview(g, theme, area);
        return;
    }
    projectCardRects_.clear();
    depCardRects_.clear();
    const kit2d::Rect clip = kitui::draw::toIntRect(area);
    g.setClipRect(&clip);

    const float extStripH = graph_.externalSystems.empty() ? 0.0f : 72.0f;
    const kitui::RectF mainArea { area.x, area.y, area.w, std::max(140.0f, area.h - extStripH) };
    maxScrollY_ = 0.0f;

    // 1. Center Big App Card
    const float appW = std::min(300.0f, mainArea.w * 0.36f);
    const float appH = 132.0f;
    appCardRect_ = {
        mainArea.x + (mainArea.w - appW) * 0.5f,
        mainArea.y + (mainArea.h - appH) * 0.5f,
        appW,
        appH
    };

    // 2. Arrange Library Dependencies cleanly on Left & Right columns surrounding the App Card
    const std::size_t nDeps = graph_.dependencies.size();
    const std::size_t leftCount = (nDeps + 1) / 2;
    const std::size_t rightCount = nDeps - leftCount;
    const float depW = std::min(196.0f, std::max(130.0f, (appCardRect_.x - mainArea.x) - 48.0f));
    const float depH = 54.0f;
    const float depGap = 14.0f;

    auto layoutDepColumn = [&](std::size_t startIdx, std::size_t count, float colX, bool isLeft) {
        if (count == 0) return;
        const float colTotalH = static_cast<float>(count) * depH + static_cast<float>(count - 1) * depGap;
        float cy = mainArea.y + std::max(16.0f, (mainArea.h - colTotalH) * 0.5f);
        for (std::size_t i = 0; i < count; ++i) {
            const auto& dep = graph_.dependencies[startIdx + i];
            const kitui::RectF r { colX, cy, depW, depH };
            depCardRects_.push_back({ dep.id, r });

            // Clean orthogonal line from App Card -> Dependency
            const int x1 = isLeft ? static_cast<int>(appCardRect_.x) : static_cast<int>(appCardRect_.right());
            const int y1 = static_cast<int>(appCardRect_.centerY());
            const int x2 = isLeft ? static_cast<int>(r.right()) : static_cast<int>(r.x);
            const int y2 = static_cast<int>(r.centerY());
            drawCleanEdge(g, x1, y1, x2, y2, theme.accent, false);

            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(r));
            kitui::draw::drawRipple(g, theme, r);
            g.setClipRect(&clip);
            setColor(g, theme.border);
            g.drawRect(kitui::draw::toIntRect(r));

            const std::string title = dep.version.empty() ? dep.name : (dep.name + "  " + dep.version);
            kitui::draw::drawTextFitted(g, title, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 9, static_cast<int>(r.w) - 20, 1, theme.textPrimary);
            const std::string sub = dep.sourceKind + (dep.repoUrl.empty() ? "" : "  • GitHub");
            kitui::draw::drawTextFitted(g, sub, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 29, static_cast<int>(r.w) - 20, 1, theme.textSecondary);
            cy += depH + depGap;
        }
    };

    layoutDepColumn(0, leftCount, mainArea.x + 20.0f, true);
    layoutDepColumn(leftCount, rightCount, mainArea.right() - depW - 20.0f, false);

    // 3. Draw Big Center App Card on top
    setColor(g, theme.surfaceSelected);
    g.fillRect(kitui::draw::toIntRect(appCardRect_));
    kitui::draw::drawRipple(g, theme, appCardRect_);
    g.setClipRect(&clip);
    setColor(g, theme.focusRing);
    g.drawRect(kitui::draw::toIntRect(appCardRect_));
    g.drawRect(kitui::draw::toIntRect({ appCardRect_.x + 1.0f, appCardRect_.y + 1.0f, appCardRect_.w - 2.0f, appCardRect_.h - 2.0f }));

    kitui::draw::drawTextFitted(
        g, graph_.appName.empty() ? "Application" : graph_.appName,
        static_cast<int>(appCardRect_.x) + 16, static_cast<int>(appCardRect_.y) + 16,
        static_cast<int>(appCardRect_.w) - 32, 2, theme.textPrimary
    );
    const std::string appStats =
        graph_.buildSystem + "  •  " + std::to_string(graph_.modules.size()) + " modules  •  " +
        std::to_string(graph_.components.size()) + " classes";
    kitui::draw::drawTextFitted(
        g, appStats,
        static_cast<int>(appCardRect_.x) + 16, static_cast<int>(appCardRect_.y) + 46,
        static_cast<int>(appCardRect_.w) - 32, 1, theme.textSecondary
    );
    const std::string healthLine =
        graph_.splitCandidates > 0
            ? (std::to_string(graph_.splitCandidates) + " split candidates  |  " + std::to_string(graph_.cycleEdges) + " cycles")
            : "Architecture healthy";
    kitui::draw::drawTextFitted(
        g, healthLine,
        static_cast<int>(appCardRect_.x) + 16, static_cast<int>(appCardRect_.y) + 70,
        static_cast<int>(appCardRect_.w) - 32, 1,
        graph_.splitCandidates > 0 ? theme.danger : healthColor(HealthLevel::Healthy)
    );
    kitui::draw::drawTextFitted(
        g, "Click to zoom into Modules / Classes  >",
        static_cast<int>(appCardRect_.x) + 16, static_cast<int>(appCardRect_.bottom()) - 26,
        static_cast<int>(appCardRect_.w) - 32, 1, theme.accent
    );

    // 4. External Systems / Protocols Strip (SMB, WebDAV, TCP/IP, Kafka, REST, VLC, PTY, etc.)
    if (!graph_.externalSystems.empty()) {
        const kitui::RectF extRect { area.x + 12.0f, mainArea.bottom() + 4.0f, area.w - 24.0f, extStripH - 10.0f };
        setColor(g, theme.surface);
        g.fillRect(kitui::draw::toIntRect(extRect));
        setColor(g, theme.border);
        g.drawRect(kitui::draw::toIntRect(extRect));

        kitui::draw::drawTextFitted(
            g, "External Systems & Protocols:",
            static_cast<int>(extRect.x) + 10, static_cast<int>(extRect.y) + 6,
            240, 1, theme.accent
        );

        float ex = extRect.x + 10.0f;
        const float ey = extRect.y + 26.0f;
        for (const auto& ext : graph_.externalSystems) {
            const float chipW = 154.0f;
            if (ex + chipW > extRect.right() - 8.0f) break;
            const kitui::RectF chip { ex, ey, chipW, 28.0f };
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(chip));
            setColor(g, theme.border);
            g.drawRect(kitui::draw::toIntRect(chip));
            kitui::draw::drawTextFitted(
                g, ext.name + " (" + ext.category + ")",
                static_cast<int>(chip.x) + 8, static_cast<int>(chip.y) + 7,
                static_cast<int>(chip.w) - 14, 1, theme.textPrimary
            );
            ex += chipW + 8.0f;
        }
    }

    g.setClipRect(nullptr);
}

void ArchitectureView::renderModulesView(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    moduleCardRects_.clear();
    const kit2d::Rect clip = kitui::draw::toIntRect(area);
    g.setClipRect(&clip);

    const float cardW = 220.0f;
    const float cardH = 92.0f;
    const float gapX = 36.0f;
    const float gapY = 30.0f;
    const std::size_t cols = std::max<std::size_t>(1, static_cast<std::size_t>((area.w - 24.0f + gapX) / (cardW + gapX)));
    const std::size_t rows = (graph_.modules.size() + cols - 1) / cols;
    maxScrollY_ = std::max(0.0f, 32.0f + static_cast<float>(rows) * (cardH + gapY) - area.h);
    const float curScrollY = std::clamp(scrollY_.offset(), 0.0f, maxScrollY_);

    std::unordered_map<std::string, kitui::RectF> posMap;
    for (std::size_t i = 0; i < graph_.modules.size(); ++i) {
        const std::size_t r = i / cols;
        const std::size_t c = i % cols;
        const kitui::RectF rect {
            area.x + 18.0f + static_cast<float>(c) * (cardW + gapX),
            area.y + 18.0f + static_cast<float>(r) * (cardH + gapY) - curScrollY,
            cardW, cardH
        };
        moduleCardRects_.push_back({ graph_.modules[i].id, rect });
        posMap[graph_.modules[i].id] = rect;
    }

    // Aggregated module-to-module edges (clean orthogonal routing)
    for (const auto& me : graph_.moduleEdges) {
        const auto itA = posMap.find(me.fromModId);
        const auto itB = posMap.find(me.toModId);
        if (itA == posMap.end() || itB == posMap.end()) continue;
        kit2d::Color ec { 71, 85, 105, 255 };
        bool bold = false;
        if (me.isCyclic || me.diffStatus == DiffStatus::Removed) { ec = theme.danger; bold = true; }
        else if (me.diffStatus == DiffStatus::Added) { ec = { 74, 222, 128, 255 }; bold = true; }
        drawCleanEdge(g,
            static_cast<int>(itA->second.centerX()), static_cast<int>(itA->second.centerY()),
            static_cast<int>(itB->second.centerX()), static_cast<int>(itB->second.centerY()),
            ec, bold);
    }

    for (std::size_t i = 0; i < graph_.modules.size(); ++i) {
        const auto& mod = graph_.modules[i];
        const auto& r = moduleCardRects_[i].rect;
        if (r.bottom() < area.y || r.y > area.bottom()) continue;

        setColor(g, mod.isUtilsGroup ? theme.surface : theme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme, r);
        g.setClipRect(&clip);
        setColor(g, mod.splitCandidates > 0 ? theme.danger : diffColor(mod.diffStatus, theme));
        g.drawRect(kitui::draw::toIntRect(r));

        const kitui::IconId modIcon = mod.isUtilsGroup ? kitui::IconId::SymbolUtils : kitui::IconId::SymbolModule;
        kitui::IconAtlas::instance().draw(
            g, modIcon, r.x + 10.0f, r.y + 10.0f, 18.0f,
            kitui::IconAtlas::defaultColor(modIcon, theme)
        );
        kitui::draw::drawTextFitted(g, mod.name, static_cast<int>(r.x) + 34, static_cast<int>(r.y) + 11, static_cast<int>(r.w) - 44, 2, theme.textPrimary);

        const std::string stats = std::to_string(mod.componentIds.size()) + " classes  •  " +
                                  std::to_string(mod.totalFunctions) + " fns  •  " + std::to_string(mod.totalLines) + "L";
        kitui::draw::drawTextFitted(g, stats, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 40, static_cast<int>(r.w) - 20, 1, theme.textSecondary);

        const std::string footer = mod.splitCandidates > 0
            ? (std::to_string(mod.splitCandidates) + " split candidates  •  Click to open >")
            : "Click to open classes >";
        kitui::draw::drawTextFitted(g, footer, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 64, static_cast<int>(r.w) - 20, 1,
            mod.splitCandidates > 0 ? theme.danger : theme.accent);
    }

    g.setClipRect(nullptr);
}

void ArchitectureView::renderClassesView(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    cardRects_.clear();
    const kit2d::Rect clip = kitui::draw::toIntRect(area);
    g.setClipRect(&clip);

    const auto comps = filteredComponentsInScope();
    if (comps.empty()) {
        kitui::draw::drawTextFitted(
            g,
            filterMode_ == ArchFilterMode::DiffOnly
                ? "No changed classes in current git diff."
                : "No classes match current filter.",
            static_cast<int>(area.x) + 24, static_cast<int>(area.y) + 28,
            static_cast<int>(area.w) - 48, 2, theme.textSecondary
        );
        g.setClipRect(nullptr);
        return;
    }

    const float cardW = 210.0f;
    const float cardH = 88.0f;
    const float gapX = 32.0f;
    const float gapY = 28.0f;
    const std::size_t cols = std::max<std::size_t>(1, static_cast<std::size_t>((area.w - 24.0f + gapX) / (cardW + gapX)));
    const std::size_t totalRows = (comps.size() + cols - 1) / cols;
    maxScrollY_ = std::max(0.0f, 32.0f + static_cast<float>(totalRows) * (cardH + gapY) - area.h);
    const float curScrollY = std::clamp(scrollY_.offset(), 0.0f, maxScrollY_);

    std::unordered_map<std::string, kitui::RectF> posMap;
    for (std::size_t i = 0; i < comps.size(); ++i) {
        const std::size_t r = i / cols;
        const std::size_t c = i % cols;
        const kitui::RectF rect {
            area.x + 16.0f + static_cast<float>(c) * (cardW + gapX),
            area.y + 16.0f + static_cast<float>(r) * (cardH + gapY) - curScrollY,
            cardW, cardH
        };
        cardRects_.push_back({ comps[i]->id, rect });
        posMap[comps[i]->id] = rect;
    }

    // Decluttered edges: ONLY draw edges touching the selected class, plus red CYCLE / green +NEW edges!
    for (const auto& edge : graph_.edges) {
        const auto itA = posMap.find(edge.fromId);
        const auto itB = posMap.find(edge.toId);
        if (itA == posMap.end() || itB == posMap.end()) continue;

        const bool touchesSelected = !selectedClassId_.empty() &&
            (edge.fromId == selectedClassId_ || edge.toId == selectedClassId_);
        if (!touchesSelected && !edge.isCyclic &&
            edge.diffStatus != DiffStatus::Added && edge.diffStatus != DiffStatus::Removed) {
            continue; // Hide background spaghetti until a class is selected!
        }

        kit2d::Color ec = theme.accent;
        bool bold = touchesSelected;
        if (edge.isCyclic || edge.diffStatus == DiffStatus::Removed) { ec = theme.danger; bold = true; }
        else if (edge.diffStatus == DiffStatus::Added) { ec = { 74, 222, 128, 255 }; bold = true; }
        drawCleanEdge(g,
            static_cast<int>(itA->second.centerX()), static_cast<int>(itA->second.centerY()),
            static_cast<int>(itB->second.centerX()), static_cast<int>(itB->second.centerY()),
            ec, bold);
    }

    for (std::size_t i = 0; i < comps.size(); ++i) {
        const auto& comp = *comps[i];
        const auto& r = cardRects_[i].rect;
        if (r.bottom() < area.y || r.y > area.bottom()) continue;

        const bool isSelected = (comp.id == selectedClassId_);
        setColor(g, isSelected ? theme.surfaceSelected : theme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme, r);
        g.setClipRect(&clip);

        kit2d::Color borderCol = isSelected ? theme.focusRing : diffColor(comp.diffStatus, theme);
        if (comp.inCycle || comp.splitCandidateCount > 0) borderCol = theme.danger;
        setColor(g, borderCol);
        g.drawRect(kitui::draw::toIntRect(r));
        if (isSelected || comp.splitCandidateCount > 0 || comp.inCycle) {
            g.drawRect(kitui::draw::toIntRect({ r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, r.h - 2.0f }));
        }

        const kitui::IconId clsIcon = kitui::IconAtlas::iconForBadge(comp.kindBadge);
        kitui::IconAtlas::instance().draw(
            g, clsIcon, r.x + 8.0f, r.y + 8.0f, 16.0f,
            kitui::IconAtlas::defaultColor(clsIcon, theme)
        );
        kitui::draw::drawTextFitted(g, comp.name, static_cast<int>(r.x) + 30, static_cast<int>(r.y) + 10, static_cast<int>(r.w) - 72, 1, theme.textPrimary);

        if (comp.diffStatus != DiffStatus::Unchanged) {
            const std::string tag = (comp.diffStatus == DiffStatus::Added) ? "+NEW"
                                  : (comp.diffStatus == DiffStatus::Removed) ? "-DEL" : "~MOD";
            kitui::draw::drawTextFitted(g, tag, static_cast<int>(r.right()) - 38, static_cast<int>(r.y) + 10, 34, 1, diffColor(comp.diffStatus, theme));
        }

        const std::string meta = std::to_string(comp.functions.size()) + " fns  •  " + std::to_string(comp.totalLines) + "L";
        kitui::draw::drawTextFitted(g, meta, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 34, static_cast<int>(r.w) - 20, 1, theme.textSecondary);

        std::string healthTxt = isSelected ? "Click again to zoom in >" : "Healthy";
        kit2d::Color hc = isSelected ? theme.accent : healthColor(HealthLevel::Healthy);
        if (comp.inCycle) { healthTxt = "CYCLE DETECTED!"; hc = theme.danger; }
        else if (comp.splitCandidateCount > 0) { healthTxt = "SPLIT! max " + std::to_string(comp.maxFunctionLines) + "L"; hc = theme.danger; }
        else if (comp.maxFunctionLines >= 60) { healthTxt = "Long fn: " + std::to_string(comp.maxFunctionLines) + "L"; hc = healthColor(HealthLevel::Warning); }
        kitui::draw::drawTextFitted(g, healthTxt, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 54, static_cast<int>(r.w) - 20, 1, hc);

        setColor(g, hc);
        g.fillRect(kitui::draw::toIntRect({ r.x + 2.0f, r.bottom() - 4.0f, r.w - 4.0f, 3.0f }));
    }

    if (maxScrollY_ > 0.0f) {
        const float trackH = std::max(20.0f, area.h - 16.0f);
        const float thumbH = std::clamp((area.h / (area.h + maxScrollY_)) * trackH, 24.0f, trackH);
        const float thumbY = area.y + 8.0f + (curScrollY / maxScrollY_) * (trackH - thumbH);
        setColor(g, theme.border);
        g.fillRect(kitui::draw::toIntRect({ area.right() - 8.0f, area.y + 8.0f, 5.0f, trackH }));
        setColor(g, theme.accent);
        g.fillRect(kitui::draw::toIntRect({ area.right() - 8.0f, thumbY, 5.0f, thumbH }));
    }

    g.setClipRect(nullptr);
}

void ArchitectureView::renderComponentZoom(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area) {
    funcRects_.clear();
    neighborRects_.clear();

    const auto* comp = graph_.findComponent(focusedComponentId_);
    if (!comp) return;

    const kit2d::Rect clip = kitui::draw::toIntRect(area);
    g.setClipRect(&clip);

    const float connW = std::min(260.0f, area.w * 0.32f);
    const kitui::RectF fnArea { area.x + 12.0f, area.y + 10.0f, std::max(160.0f, area.w - connW - 28.0f), area.h - 20.0f };
    const kitui::RectF connArea { fnArea.right() + 12.0f, area.y + 10.0f, connW, area.h - 20.0f };

    kitui::draw::drawTextFitted(
        g, "Functions (click any function to open code):",
        static_cast<int>(fnArea.x), static_cast<int>(fnArea.y), static_cast<int>(fnArea.w), 1, theme.accent
    );

    const float rowH = 54.0f;
    const float fnContentH = 32.0f + static_cast<float>(comp->functions.size()) * (rowH + 8.0f);
    maxScrollY_ = std::max(0.0f, fnContentH - fnArea.h);
    const float curScrollY = std::clamp(scrollY_.offset(), 0.0f, maxScrollY_);
    float fy = fnArea.y + 22.0f - curScrollY;

    for (std::size_t fnIdx = 0; fnIdx < comp->functions.size(); ++fnIdx) {
        const auto& fn = comp->functions[fnIdx];
        const kitui::RectF r { fnArea.x, fy, fnArea.w, rowH };
        funcRects_.push_back({ fn.filePath, fn.startLine, fnIdx, r });
        fy += rowH + 8.0f;
        if (r.bottom() < fnArea.y + 18.0f || r.y > fnArea.bottom()) continue;

        setColor(g, theme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme, r);
        g.setClipRect(&clip);
        const kit2d::Color hc = healthColor(fn.health);
        setColor(g, fn.health == HealthLevel::SplitCandidate ? theme.danger : theme.border);
        g.drawRect(kitui::draw::toIntRect(r));

        const std::string title = fn.name + "()   :" + std::to_string(fn.startLine) + "-" + std::to_string(fn.endLine);
        kitui::draw::drawTextFitted(g, title, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 8, static_cast<int>(r.w) - 140, 1, theme.textPrimary);

        std::string badge = std::to_string(fn.lineCount) + "L";
        if (fn.health == HealthLevel::SplitCandidate) badge += " SPLIT!";
        else if (fn.diffStatus == DiffStatus::Added) badge += " +NEW";
        else if (fn.diffStatus == DiffStatus::Modified) badge += " ~MOD";
        kitui::draw::drawTextFitted(g, badge, static_cast<int>(r.right()) - 120, static_cast<int>(r.y) + 8, 112, 1, hc);

        const std::string metrics = "branches: " + std::to_string(fn.branchCount) + "  •  max nesting: " + std::to_string(fn.maxNesting);
        kitui::draw::drawTextFitted(g, metrics, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 25, static_cast<int>(r.w) - 20, 1, theme.textSecondary);

        const float frac = std::clamp(static_cast<float>(fn.lineCount) / 120.0f, 0.05f, 1.0f);
        const kitui::RectF track { r.x + 10.0f, r.bottom() - 10.0f, r.w - 20.0f, 5.0f };
        setColor(g, theme.background);
        g.fillRect(kitui::draw::toIntRect(track));
        setColor(g, hc);
        g.fillRect(kitui::draw::toIntRect({ track.x, track.y, track.w * frac, track.h }));
    }

    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(connArea));
    setColor(g, theme.border);
    g.drawRect(kitui::draw::toIntRect(connArea));

    float cy = connArea.y + 10.0f;
    kitui::draw::drawTextFitted(g, "Depends On (Outgoing):", static_cast<int>(connArea.x) + 10, static_cast<int>(cy), static_cast<int>(connArea.w) - 20, 1, theme.accent);
    cy += 20.0f;

    auto drawEdgeList = [&](bool outgoing) {
        int count = 0;
        for (const auto& e : graph_.edges) {
            const bool match = outgoing ? (e.fromId == comp->id) : (e.toId == comp->id);
            if (!match) continue;
            ++count;
            const std::string neighborId = outgoing ? e.toId : e.fromId;
            const auto* neighbor = graph_.findComponent(neighborId);
            const kitui::RectF nr { connArea.x + 8.0f, cy, connArea.w - 16.0f, 26.0f };
            neighborRects_.push_back({ neighborId, nr });
            setColor(g, theme.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(nr));
            kitui::draw::drawRipple(g, theme, nr);
            g.setClipRect(&clip);
            setColor(g, e.isCyclic ? theme.danger : (e.diffStatus == DiffStatus::Added ? kit2d::Color { 74, 222, 128, 255 } : theme.border));
            g.drawRect(kitui::draw::toIntRect(nr));
            std::string label = (outgoing ? "-> " : "<- ") + (neighbor ? neighbor->name : neighborId);
            if (e.isCyclic) label += " [CYCLE]";
            else if (e.diffStatus == DiffStatus::Added) label += " [+NEW]";
            kitui::draw::drawTextFitted(g, label, static_cast<int>(nr.x) + 8, static_cast<int>(nr.y) + 7, static_cast<int>(nr.w) - 14, 1, theme.textPrimary);
            cy += 30.0f;
        }
        if (count == 0) {
            kitui::draw::drawTextFitted(g, "(none)", static_cast<int>(connArea.x) + 12, static_cast<int>(cy), 100, 1, theme.textDisabled);
            cy += 22.0f;
        }
    };

    drawEdgeList(true);
    cy += 10.0f;
    kitui::draw::drawTextFitted(g, "Used By (Incoming):", static_cast<int>(connArea.x) + 10, static_cast<int>(cy), static_cast<int>(connArea.w) - 20, 1, theme.accent);
    cy += 20.0f;
    drawEdgeList(false);

    g.setClipRect(nullptr);
}

void ArchitectureView::renderInsightsStrip(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF strip) {
    insightRects_.clear();
    setColor(g, theme.surface);
    g.fillRect(kitui::draw::toIntRect(strip));
    setColor(g, theme.border);
    g.drawRect(kitui::draw::toIntRect(strip));

    kitui::draw::drawTextFitted(
        g, "Senior Dev Insights (" + std::to_string(graph_.insights.size()) + ")  -  click to inspect:",
        static_cast<int>(strip.x) + 10, static_cast<int>(strip.y) + 6,
        static_cast<int>(strip.w) - 20, 1, theme.accent
    );

    float iy = strip.y + 22.0f;
    const std::size_t maxRows = std::min<std::size_t>(graph_.insights.size(), 3);
    for (std::size_t i = 0; i < maxRows; ++i) {
        const auto& ins = graph_.insights[i];
        const kitui::RectF r { strip.x + 8.0f, iy, strip.w - 16.0f, 18.0f };
        insightRects_.push_back({ ins, r });
        kitui::draw::drawTextFitted(g, "[" + ins.tag + "] " + ins.message, static_cast<int>(r.x) + 4, static_cast<int>(r.y) + 3, static_cast<int>(r.w) - 8, 1, healthColor(ins.severity));
        iy += 20.0f;
    }
    if (graph_.insights.empty()) {
        kitui::draw::drawTextFitted(g, "Architecture looks clean! No split candidates or circular dependencies detected.",
            static_cast<int>(strip.x) + 12, static_cast<int>(iy) + 3, static_cast<int>(strip.w) - 24, 1, healthColor(HealthLevel::Healthy));
    }
}

void ArchitectureView::renderDependencyDialog(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport) {
    if (depDialogId_.empty()) return;
    const auto* dep = graph_.findDependency(depDialogId_);
    if (!dep) return;

    setColor(g, theme.scrim);
    g.fillRect(kitui::draw::toIntRect(viewport));

    const float dw = std::min(460.0f, viewport.w - 40.0f);
    const float dh = 220.0f;
    depDialogRect_ = {
        viewport.x + (viewport.w - dw) * 0.5f,
        viewport.y + (viewport.h - dh) * 0.5f,
        dw, dh
    };

    setColor(g, theme.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(depDialogRect_));
    setColor(g, theme.focusRing);
    g.drawRect(kitui::draw::toIntRect(depDialogRect_));

    int y = static_cast<int>(depDialogRect_.y) + 16;
    const int x = static_cast<int>(depDialogRect_.x) + 18;
    const int maxW = static_cast<int>(dw) - 36;

    kitui::draw::drawTextFitted(g, dep->name, x, y, maxW, 2, theme.textPrimary);
    y += 30;
    kitui::draw::drawTextFitted(g, "Version / Tag:  " + (dep->version.empty() ? std::string("unpinned / local") : dep->version), x, y, maxW, 1, theme.textSecondary);
    y += 22;
    kitui::draw::drawTextFitted(g, "Build System:   " + dep->buildSystem + " (" + dep->sourceKind + ")", x, y, maxW, 1, theme.textSecondary);
    y += 22;
    kitui::draw::drawTextFitted(g, "Repository:     " + (dep->repoUrl.empty() ? std::string("Local / system package") : dep->repoUrl), x, y, maxW, 1, dep->repoUrl.empty() ? theme.textSecondary : theme.accent);
    y += 22;
    if (!dep->details.empty()) {
        kitui::draw::drawTextFitted(g, "Details:        " + dep->details, x, y, maxW, 1, theme.textSecondary);
    }

    depDialogCloseRect_ = { depDialogRect_.right() - 96.0f, depDialogRect_.bottom() - 44.0f, 80.0f, 30.0f };
    kitui::draw::drawButton(g, theme, depDialogCloseRect_, "Close", kitui::ButtonVariant::Primary, false, true);
}

void ArchitectureView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport) {
    setColor(g, theme.background);
    g.fillRect(kitui::draw::toIntRect(viewport));

    const float topBarH = 34.0f;
    const float insightsH = 86.0f;
    const kitui::RectF topBar { viewport.x, viewport.y, viewport.w, topBarH };
    const kitui::RectF insightsRect { viewport.x, viewport.bottom() - insightsH, viewport.w, insightsH };
    const kitui::RectF canvasRect { viewport.x, topBar.bottom(), viewport.w, std::max(0.0f, insightsRect.y - topBar.bottom()) };

    renderTopBar(g, theme, topBar);
    switch (zoomLevel_) {
    case ArchZoomLevel::AppOverview:
        renderAppOverview(g, theme, canvasRect);
        break;
    case ArchZoomLevel::Modules:
        renderModulesView(g, theme, canvasRect);
        break;
    case ArchZoomLevel::Classes:
        renderClassesView(g, theme, canvasRect);
        break;
    case ArchZoomLevel::ComponentZoom:
        renderComponentZoom(g, theme, canvasRect);
        break;
    }
    renderInsightsStrip(g, theme, insightsRect);

    // Frame the dark workspace canvas cleanly on right and bottom starting at topBar.bottom() - 1
    // (the left edge connects seamlessly into the docked Left panel splitter).
    const float frameTop = topBar.bottom() - 1.0f;
    const float frameH = std::max(0.0f, viewport.bottom() - frameTop);
    setColor(g, theme.border);
    g.fillRect(kitui::draw::toIntRect({ viewport.right() - 1.0f, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ viewport.x, viewport.bottom() - 1.0f, viewport.w, 1.0f }));

    renderDependencyDialog(g, theme, viewport);
}

} // namespace codeblast
