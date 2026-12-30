#pragma once

#include "ArchitectureModel.hpp"

#include "kitui/SmoothScroll.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Types.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace codeblast {

enum class ArchZoomLevel : std::uint8_t {
    AppOverview = 0, // Level 0: Big App card + Dependencies + External Systems
    Modules,         // Level 1: Directory/Package Modules + Local Utils
    Classes,         // Level 2: Classes inside selected Module (decluttered connections)
    ComponentZoom,   // Level 3: Zoomed into one class -> Functions + Connections
};

enum class ArchFilterMode : std::uint8_t {
    All = 0,
    DiffOnly,
    HotspotsOnly,
};

struct ArchAction {
    enum class Kind { None, OpenFunctionCode, RefreshRequested, RequestFixPrompt, OpenSubProject, ReturnToWorkspace };
    Kind kind { Kind::None };
    std::filesystem::path filePath;
    std::size_t oneBasedLine { 1 };
    std::string componentId;
    std::optional<std::size_t> functionIndex;
    float pointerX { 0.0f };
    float pointerY { 0.0f };
};

// Interactive 4-level semantic-zoom Architecture View (App/Deps -> Modules -> Classes -> Functions -> Code).
class ArchitectureView {
public:
    ArchitectureView() = default;

    void setGraph(ArchitectureGraph graph);
    const ArchitectureGraph& graph() const noexcept { return graph_; }

    ArchZoomLevel zoomLevel() const noexcept { return zoomLevel_; }
    const std::string& focusedModuleId() const noexcept { return focusedModuleId_; }
    const std::string& focusedComponentId() const noexcept { return focusedComponentId_; }
    const std::string& activeDependencyDialogId() const noexcept { return depDialogId_; }
    ArchFilterMode filterMode() const noexcept { return filterMode_; }

    void setFilterMode(ArchFilterMode mode) noexcept { filterMode_ = mode; scrollY_.jumpTo(0.0f); }
    void drillIntoApp();
    void zoomIntoModule(const std::string& moduleId);
    void zoomIntoComponent(const std::string& componentId);
    bool focusFile(const std::filesystem::path& filePath);
    void zoomOutOneLevel() noexcept;
    void zoomOutToSystem() noexcept;
    void openDependencyDialog(const std::string& depId) { depDialogId_ = depId; }
    void closeDependencyDialog() noexcept { depDialogId_.clear(); }
    void setCanReturnToWorkspace(bool canReturn) noexcept { canReturnToWorkspace_ = canReturn; }
    bool canReturnToWorkspace() const noexcept { return canReturnToWorkspace_; }
    void setTopBarRightInset(float px) noexcept { topBarRightInset_ = px < 0.0f ? 0.0f : px; }
    kitui::RectF filterAllRect() const noexcept { return filterAllRect_; }
    kitui::RectF filterDiffRect() const noexcept { return filterDiffRect_; }
    kitui::RectF filterHotRect() const noexcept { return filterHotRect_; }
    kitui::RectF refreshBtnRect() const noexcept { return refreshBtnRect_; }

    std::optional<ArchAction> handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame);
    void render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport);

private:
    struct CardRect {
        std::string id;
        kitui::RectF rect {};
    };
    struct FuncRect {
        std::filesystem::path filePath;
        std::size_t line { 1 };
        std::size_t funcIndex { 0 };
        kitui::RectF rect {};
    };
    struct InsightRect {
        ArchInsight insight;
        kitui::RectF rect {};
    };

    std::vector<const ArchComponent*> filteredComponentsInScope() const;
    void renderTopBar(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF bar);
    void renderWorkspaceOverview(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);
    void renderAppOverview(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);
    void renderModulesView(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);
    void renderClassesView(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);
    void renderComponentZoom(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF area);
    void renderInsightsStrip(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF strip);
    void renderDependencyDialog(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport);

    ArchitectureGraph graph_;
    ArchZoomLevel zoomLevel_ { ArchZoomLevel::AppOverview };
    ArchFilterMode filterMode_ { ArchFilterMode::All };
    std::string focusedModuleId_;
    std::string selectedClassId_; // Highlighted class in Level 2 to declutter edges
    std::string focusedComponentId_;
    std::string depDialogId_;
    bool canReturnToWorkspace_ { false };
    float topBarRightInset_ { 0.0f };

    kitui::SmoothScroll scrollY_;
    float maxScrollY_ { 0.0f };
    float mouseX_ { -1000.0f };
    float mouseY_ { -1000.0f };

    // Hit-test geometry
    kitui::RectF backBtnRect_ {};
    kitui::RectF filterAllRect_ {};
    kitui::RectF filterDiffRect_ {};
    kitui::RectF filterHotRect_ {};
    kitui::RectF refreshBtnRect_ {};

    kitui::RectF appCardRect_ {};
    kitui::RectF depDialogRect_ {};
    kitui::RectF depDialogCloseRect_ {};
    std::vector<CardRect> projectCardRects_;
    std::vector<CardRect> depCardRects_;
    std::vector<CardRect> moduleCardRects_;
    std::vector<CardRect> cardRects_;
    std::vector<FuncRect> funcRects_;
    std::vector<CardRect> neighborRects_;
    std::vector<InsightRect> insightRects_;
};

} // namespace codeblast
