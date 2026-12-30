#pragma once

#include "AiAgentView.hpp"
#include "ArchitectureModel.hpp"
#include "ArchitectureView.hpp"
#include "CMakeModel.hpp"
#include "CompletionEngine.hpp"
#include "FixPromptBuilder.hpp"
#include "GitViews.hpp"
#include "LiveChangesView.hpp"
#include "NativeMenuBar.hpp"
#include "PluginManager.hpp"
#include "ProjectModel.hpp"
#include "RemoteHostBridge.hpp"
#include "ThemeEditorView.hpp"

#include "kitstate/JobLauncher.hpp"
#include "kitui/CodeEditor.hpp"
#include "kitui/DockLayout.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Tooltip.hpp"
#include "kitui/TreeView.hpp"
#include "kitui/Widgets.hpp"

#include <kitterm/ui/TerminalView.hpp>

#include <kitfs/FileSystem.hpp>
#include <kitfs/ui/BrowserView.hpp>
#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>
#include <kit2d/sprite/SpriteBatch.hpp>

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace codeblast {

enum class TabKind : std::uint8_t {
    Code = 0,
    Diff,
    GitHistory,
    ThemeEditor,
    LiveChanges
};

struct EditorTab {
    std::string id;
    std::string title;
    TabKind kind { TabKind::Code };
    std::filesystem::path filePath; // empty for unsaved scratch tabs
    kitui::CodeEditor editor;
    std::unique_ptr<CodeDiffView> diffView;
    std::unique_ptr<GitHistoryView> historyView;
    std::unique_ptr<ThemeEditorView> themeEditor;
};

struct TerminalTab {
    std::string id;
    std::string title;
    kitterm::ui::TerminalView view;
};

enum class MainViewMode : std::uint8_t {
    Architecture = 0, // Primary view: semantic-zoom Architecture & Diff map
    Code,             // Code editor view (zooming into any function opens here)
};

struct AppearanceSettings {
    kitui::ThemePreset themePreset { kitui::ThemePreset::Dark };
    std::string customThemeFile {};
    float codeFontPx { 13.0f };
    float uiFontPx { 12.0f };
    float lineHeightMultiplier { 1.20f };
    std::string fixPromptPrefix { FixPromptBuilder::kDefaultPrefix };
    float leftPanelWidth { 360.0f };
    float rightPanelWidth { 380.0f };
    float bottomPanelHeight { 340.0f };
    bool leftPanelOpen { true };
    bool flattenPackages { false };
    std::vector<std::string> hiddenViews {};
    float movieLinesPerSec { 5.0f };
    float movieMinFileSec { 2.0f };
    bool movieAnimateEdits { true };
};

// AI-first IDE workspace powered by kitstate + kitui + kit2d.
class IdeApp {
public:
    explicit IdeApp(const std::filesystem::path& workspaceRoot);
    ~IdeApp();

    bool openWorkspace(const std::filesystem::path& workspaceRoot);
    bool openFile(const std::filesystem::path& path);
    void openFunctionInCode(const std::filesystem::path& path, std::size_t oneBasedLine);
    void newScratchTab();
    bool saveActiveTab();
    void closeTab(std::size_t index);
    void closeOtherTabs(std::size_t keepIndex);
    void closeTabsToLeft(std::size_t index);
    void closeTabsToRight(std::size_t index);
    void closeAllTabs();
    void triggerBuild();
    void runCMakeTask(const std::string& taskId);
    void refreshArchitecture(bool async = true);
    void refreshArchitectureForRoot(const std::filesystem::path& root, bool async = true);

    void setMainViewMode(MainViewMode mode) noexcept { mainViewMode_ = mode; }
    MainViewMode mainViewMode() const noexcept { return mainViewMode_; }

    // Session persistence (last opened workspace + per-workspace open tabs, cursors, view mode)
    static std::optional<std::filesystem::path> loadLastWorkspacePath();
    bool saveSession(const std::filesystem::path& path) const;
    bool loadSession(const std::filesystem::path& path);
    void saveCurrentWorkspaceSession() const;
    void restoreCurrentWorkspaceSession();

    void handleFrame(const kit2d::EventFrame& frame, int logicalW, int logicalH);
    void render(kit2d::Graphics& g, int logicalW, int logicalH);
    kit2d::SystemCursor desiredCursor() const noexcept {
        if (openModalOpen_ || settingsModalOpen_ || fixPromptModalOpen_ || remoteModalOpen_ || aiStatusModalOpen_ || contextMenuOpen_ || fileContextMenuOpen_ || tabContextMenuOpen_ || createModalOpen_ || viewsModalOpen_ || !openMenuId_.empty()) {
            return kit2d::SystemCursor::Default;
        }
        if (liveChanges_ && mainViewMode_ == MainViewMode::Code && activeTabIndex_ < tabs_.size()) {
            const auto& tab = tabs_[activeTabIndex_];
            if (tab && tab->kind == TabKind::LiveChanges) {
                if (const auto c = liveChanges_->desiredCursor(); c != kit2d::SystemCursor::Default) {
                    return c;
                }
            }
        }
        return dock_.desiredCursor();
    }

    bool isOpenProjectModalOpen() const noexcept { return openModalOpen_; }
    void openProjectModal();
    void closeProjectModal();

    bool isSettingsModalOpen() const noexcept { return settingsModalOpen_; }
    void openSettingsModal();
    void closeSettingsModal();
    const std::string& openMenuId() const noexcept { return openMenuId_; }
    bool executeMenuAction(const std::string& actionId);
    bool isRemoteModalOpen() const noexcept { return remoteModalOpen_; }
    void openRemoteModal();
    void closeRemoteModal();
    bool isAiStatusModalOpen() const noexcept { return aiStatusModalOpen_; }
    void openAiStatusModal(const std::string& agentId);
    void closeAiStatusModal();
    RemoteHostBridge& remoteBridge() noexcept { return remoteBridge_; }
    void syncRemoteSnapshot();
    void processRemoteActions();
    bool isFixPromptModalOpen() const noexcept { return fixPromptModalOpen_; }
    const std::string& activeFixPrompt() const noexcept { return activeFixPrompt_; }
    void openFixPromptForTarget(const FixTarget& target, const std::vector<std::string>& fileLines);
    void closeFixPromptModal();
    const std::vector<PluginDiagnostic>& activePluginDiagnostics() const noexcept { return activePluginDiagnostics_; }
    const std::vector<std::unique_ptr<AiAgentView>>& aiAgentViews() const noexcept { return aiAgentViews_; }
    AiAgentView* findAiAgentView(std::string_view agentId) noexcept;
    bool sendPromptToAiAgent(std::string_view agentId, const std::string& prompt);
    const AppearanceSettings& appearanceSettings() const noexcept { return appearance_; }
    void applyAppearanceSettings(const AppearanceSettings& settings, bool persist = true);
    bool saveAppearanceSettings(const std::filesystem::path& path) const;
    bool loadAppearanceSettings(const std::filesystem::path& path);
    const kitui::Theme& theme() const noexcept { return theme_; }

    kitui::DockLayout& dock() noexcept { return dock_; }
    kitterm::ui::TerminalView& terminal() noexcept;
    std::size_t newTerminalTab(const std::string& customTitle = "");
    void closeTerminalTab(std::size_t index);
    std::size_t terminalTabCount() const noexcept { return terminalTabs_.size(); }
    std::size_t activeTerminalIndex() const noexcept { return activeTerminalIndex_; }
    void setActiveTerminalIndex(std::size_t index) noexcept;
    const CMakeModel& cmakeModel() const noexcept { return cmake_; }
    const PluginManager& pluginManager() const noexcept { return plugins_; }
    ArchitectureView& architectureView() noexcept { return archView_; }
    bool isTerminalFocused() const noexcept { return terminalFocused_; }
    void setTerminalFocused(bool focused) noexcept { terminalFocused_ = focused; }
    const std::vector<std::unique_ptr<EditorTab>>& tabs() const noexcept { return tabs_; }
    EditorTab* activeTab() noexcept;
    const std::string& statusMessage() const noexcept { return statusMessage_; }

private:
    struct ToolbarBtn {
        std::string id;
        std::string label;
        kitui::ButtonVariant variant { kitui::ButtonVariant::Secondary };
        kitui::RectF bounds {};
    };

    void wireEditorCompletion(kitui::CodeEditor& editor);
    void refreshActiveTabDiagnostics();
    void refreshProjectTree(bool refreshGit = true);
    void refreshGitStatusAsync();
    void refreshOutlineTree();
    void refreshHeaderIndexAsync();
    void refreshCMakeTree();
    void runBuildCommand(const std::string& label, const std::string& command);
    void renderTopBar(kit2d::Graphics& g, kitui::RectF bar);
    void renderMenuDropdown(kit2d::Graphics& g, int logicalW, int logicalH);
    void renderTabOverflowMenu(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleMenuBarFrame(kit2d::EventFrame const& frame, kitui::RectF menuBar);
    void renderCenterWorkspace(kit2d::Graphics& g, kitui::RectF area);
    void renderPanelContent(kit2d::Graphics& g, const std::string& panelId, kitui::RectF content);
    void layoutOpenProjectModal(int logicalW, int logicalH);
    void syncKitfsTheme();
    void renderOpenProjectModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleOpenProjectModal(const kit2d::EventFrame& frame, int logicalW, int logicalH);
    void renderSettingsModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleSettingsModal(const kit2d::EventFrame& frame);
    void renderContextMenu(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleContextMenu(const kit2d::EventFrame& frame);
    void openFileContextMenu(float x, float y, const std::filesystem::path& targetPath);
    void renderFileContextMenu(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleFileContextMenu(const kit2d::EventFrame& frame);
    void openTabContextMenu(float x, float y, std::size_t tabIndex);
    void renderTabContextMenu(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleTabContextMenu(const kit2d::EventFrame& frame);
    void openCreateModal(const std::string& kindId, const std::string& titleLabel);
    void renderCreateModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleCreateModal(const kit2d::EventFrame& frame);
    void openViewsModal();
    void syncHiddenViewsToSettings();
    void renderViewsModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleViewsModal(const kit2d::EventFrame& frame);
    void runGitActionForPath(const std::string& gitAction, const std::filesystem::path& targetPath);
    void openDiffTab(const std::string& tabId, const std::string& tabTitle, const std::string& headerTitle, const std::string& subtitle, std::string_view unifiedDiff);
    void updateLiveDiffTab(const std::string& fileKey, const std::string& headerTitle, const std::string& subtitle, const std::string& unifiedDiff, bool activateTab);
    void openLiveChangesTab();
    void openGitHistoryTab(const std::filesystem::path& targetPath, const std::filesystem::path& repoDir, std::string_view formattedLog);
    void openCommitDiff(const GitHistoryView& history, const GitCommitEntry& commit);
    void openThemeEditorTab();
    void applyCustomTheme(const CustomThemeDocument& doc);
    void renderFixPromptModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleFixPromptModal(const kit2d::EventFrame& frame);
    void renderRemoteModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleRemoteModal(const kit2d::EventFrame& frame);
    void renderAiStatusModal(kit2d::Graphics& g, int logicalW, int logicalH);
    bool handleAiStatusModal(const kit2d::EventFrame& frame);
    void openContextMenuForFix(float x, float y, const FixTarget& target, std::vector<std::string> fileLines);
    std::filesystem::path defaultAppearanceConfigPath() const;

    bool handleTopBarClick(float x, float y);
    bool handlePanelFrame(const std::string& panelId, kitui::RectF content, const kit2d::EventFrame& frame);

    kitui::Theme theme_;
    std::optional<CustomThemeDocument> activeCustomTheme_;
    AppearanceSettings appearance_;
    kitui::DockLayout dock_;
    ProjectModel project_;
    CMakeModel cmake_;
    CompletionEngine completion_;
    PluginManager plugins_;
    ArchitectureView archView_;
    MainViewMode mainViewMode_ { MainViewMode::Architecture };
    std::mutex pendingArchMutex_;
    std::optional<ArchitectureGraph> pendingArchGraph_;
    std::mutex pendingGitMutex_;
    std::optional<ProjectGitSnapshot> pendingGitSnapshot_;
    std::mutex headerIndexMutex_;
    std::vector<HeaderSymbolEntry> headerIndex_;
    std::optional<ArchitectureGraph> parentWorkspaceGraph_;
    std::filesystem::path activeArchRoot_;

    kitui::TreeView projectTree_;
    kitui::RectF projectFlattenBtnRect_ {};
    kitui::TreeView outlineTree_;
    kitui::TreeView cmakeTree_;
    std::vector<std::unique_ptr<TerminalTab>> terminalTabs_;
    std::size_t activeTerminalIndex_ { 0 };
    int terminalCounter_ { 1 };
    std::vector<kitui::RectF> termTabRects_;
    std::vector<kitui::RectF> termTabCloseRects_;
    kitui::RectF termNewBtnRect_ {};
    bool terminalFocused_ { true }; // AI-first: AI Terminal ready for input by default
    bool projectTreeFocused_ { false };
    bool livePanelFocused_ { false };
    std::vector<std::unique_ptr<AiAgentView>> aiAgentViews_;
    std::shared_ptr<LiveChangesView> liveChanges_;
    std::string focusedAiPanelId_;
    std::vector<OutlineSymbol> currentOutline_;

    std::vector<std::unique_ptr<EditorTab>> tabs_;
    std::size_t activeTabIndex_ { 0 };
    int scratchCounter_ { 1 };

    std::vector<ToolbarBtn> toolbarButtons_;
    struct MenuItemDef {
        std::string id;
        std::string label;
        std::string shortcut;
        bool separator { false };
        std::vector<MenuItemDef> submenu {};
    };
    struct TopMenuDef {
        std::string id;
        std::string label;
        kitui::RectF bounds {};
        std::vector<MenuItemDef> items;
    };
    std::vector<TopMenuDef> menus_;
    NativeMenuBar nativeMenuBar_;
    bool usingNativeMenuBar_ { false };
    bool nativeMenuAttempted_ { false };
    void syncNativeMenuBarIfAvailable();
    std::string openMenuId_;
    kitui::RectF openMenuDropdownRect_ {};
    std::string hoveredMenuItemId_;
    std::string openSubmenuId_;
    kitui::RectF openSubmenuRect_ {};
    std::string hoveredSubmenuItemId_;
    std::vector<kitui::RectF> tabRects_;
    std::vector<kitui::RectF> tabCloseRects_;
    kitui::RectF tabStripRect_ {};
    kitui::RectF tabOverflowBtnRect_ {};
    kitui::RectF tabOverflowMenuRect_ {};
    std::vector<std::size_t> hiddenTabIndices_;
    std::vector<kitui::RectF> tabOverflowRowRects_;
    float tabScrollX_ { 0.0f };
    float tabMaxScrollX_ { 0.0f };
    bool tabOverflowMenuOpen_ { false };
    std::size_t lastVisibleTabIndex_ { static_cast<std::size_t>(-1) };
    std::size_t lastClickedTabIndex_ { static_cast<std::size_t>(-1) };
    std::chrono::steady_clock::time_point lastTabClickTime_ {};
    kitui::RectF editorRect_ {};

    // Find bar state
    bool findBarOpen_ { false };
    kitui::TextInputState findInput_;
    kitui::RectF findBarRect_ {};

    // Open Project modal state (powered by KitFS::ui in Phone layout, folders-only mode)
    bool openModalOpen_ { false };
    std::unique_ptr<kitfs::FileSystem> kitfsFs_;
    std::unique_ptr<kitfs::ui::BrowserView> kitfsBrowser_;
    std::unique_ptr<kit2d::SpriteBatch> kitfsBatch_;
    bool kitfsPrepared_ { false };
    kitui::RectF openModalRect_ {};
    kitui::RectF openBrowserRect_ {};
    kitui::RectF openConfirmBtnRect_ {};
    kitui::RectF openCancelBtnRect_ {};

    // Settings modal state (categorized: Appearance, Live Movie, Hotkeys)
    enum class SettingsCategory : std::uint8_t { Appearance = 0, LiveMovie, Hotkeys };
    struct SettingsActionRect {
        std::string id;
        kitui::RectF rect {};
    };
    bool settingsModalOpen_ { false };
    SettingsCategory settingsCategory_ { SettingsCategory::Appearance };
    kitui::RectF settingsModalRect_ {};
    kitui::RectF settingsResetBtnRect_ {};
    kitui::RectF settingsCloseBtnRect_ {};
    kitui::RectF settingsPrefixRect_ {};
    kitui::TextInputState settingsPrefixInput_;
    std::vector<SettingsActionRect> settingsCategoryRects_;
    std::vector<SettingsActionRect> settingsActionRects_;
    kitui::SmoothScroll settingsHotkeysScrollY_;
    kitui::RectF liveChangesBtnRect_ {};
    kitui::RectF statusRemoteBtnRect_ {};
    kitui::RectF viewToggleBtnRect_ {};
    std::vector<SettingsActionRect> openMenuItemRects_;
    std::vector<SettingsActionRect> openSubmenuItemRects_;
    kitui::CodeEditor previewEditor_;
    kitui::TooltipController tooltip_;

    // Right-click Context Menu & Fix Prompt Modal state
    bool contextMenuOpen_ { false };
    float contextMenuX_ { 0.0f };
    float contextMenuY_ { 0.0f };
    kitui::RectF contextMenuRect_ {};
    std::vector<SettingsActionRect> contextMenuItems_;
    FixTarget pendingFixTarget_;
    std::vector<std::string> pendingFixFileLines_;

    // Files View Right-Click Context Menu (with cascading New > and Git > submenus) & Create Modal
    bool fileContextMenuOpen_ { false };
    float fileContextMenuX_ { 0.0f };
    float fileContextMenuY_ { 0.0f };

    // Editor Tab Bar Right-Click Context Menu
    bool tabContextMenuOpen_ { false };
    float tabContextMenuX_ { 0.0f };
    float tabContextMenuY_ { 0.0f };
    std::size_t tabContextTargetIdx_ { 0 };
    kitui::RectF tabContextMenuRect_ {};
    std::vector<SettingsActionRect> tabContextItemRects_;
    std::string tabContextHoveredId_;
    std::filesystem::path fileCtxTargetPath_;
    std::filesystem::path fileCtxTargetDir_;
    std::vector<PluginFileTemplate> fileCtxTemplates_;
    std::string fileCtxHoveredId_;
    std::string fileCtxOpenSub_;
    std::string fileCtxHoveredSubId_;
    kitui::RectF fileCtxMenuRect_ {};
    kitui::RectF fileCtxSubRect_ {};
    std::vector<SettingsActionRect> fileCtxItemRects_;
    std::vector<SettingsActionRect> fileCtxSubItemRects_;

    bool createModalOpen_ { false };
    // Searchable Views Manager modal (show/hide Left/Bottom/Right rail views)
    bool viewsModalOpen_ { false };
    kitui::TextInputState viewsSearchInput_;
    std::size_t viewsSelectedIdx_ { 0 };
    kitui::RectF viewsModalRect_ {};
    kitui::RectF viewsSearchRect_ {};
    kitui::RectF viewsShowAllBtnRect_ {};
    kitui::RectF viewsCloseBtnRect_ {};
    std::vector<std::pair<std::string, kitui::RectF>> viewsRowRects_;
    std::string createModalKindId_;
    std::string createModalTitle_;
    kitui::TextInputState createModalInput_;
    kitui::RectF createModalRect_ {};
    kitui::RectF createModalInputRect_ {};
    kitui::RectF createModalOkRect_ {};
    kitui::RectF createModalCancelRect_ {};

    bool fixPromptModalOpen_ { false };
    bool fixPromptSendMenuOpen_ { false };
    std::string fixPromptHoveredAgentId_;
    std::string activeFixPrompt_;
    kitui::CodeEditor fixPromptViewer_;
    kitui::RectF fixPromptModalRect_ {};
    kitui::RectF fixPromptCopyBtnRect_ {};
    kitui::RectF fixPromptSendAiBtnRect_ {};
    kitui::RectF fixPromptSendMenuRect_ {};
    kitui::RectF fixPromptEditPrefixBtnRect_ {};
    kitui::RectF fixPromptCloseBtnRect_ {};
    std::vector<SettingsActionRect> fixPromptAgentBtnRects_;

    std::vector<PluginDiagnostic> activePluginDiagnostics_;

    // KitRemote Phone Bridge & Pairing Modal
    RemoteHostBridge remoteBridge_;
    std::string remoteSelectedAgentId_ { "ai_antigravity" };
    std::string remoteInspectedFile_;
    std::vector<std::string> remoteInspectedLines_;
    bool remoteModalOpen_ { false };
    kitui::RectF remoteModalRect_ {};
    kitui::RectF remoteToggleBtnRect_ {};
    kitui::RectF remoteNewPinBtnRect_ {};
    kitui::RectF remoteCopyUriBtnRect_ {};
    kitui::RectF remoteCloseBtnRect_ {};

    // AI Tool Status & Usage Modal (Tools > Antigravity > Status / Codex > Status)
    bool aiStatusModalOpen_ { false };
    std::string aiStatusAgentId_;
    kitui::RectF aiStatusModalRect_ {};
    kitui::RectF aiStatusRefreshBtnRect_ {};
    kitui::RectF aiStatusOpenTermBtnRect_ {};
    kitui::RectF aiStatusInstallBtnRect_ {};
    kitui::RectF aiStatusCloseBtnRect_ {};

    // Async Build / Problems output (via kitstate::JobLauncher)
    kitstate::JobLauncher buildJobs_;
    mutable std::mutex outputMutex_;
    std::vector<std::string> outputLines_;
    std::vector<ParsedDiagnostic> diagnostics_;
    bool buildRunning_ { false };
    kitui::SmoothScroll outputScrollY_;

    std::string statusMessage_ { "Ready  |  Ctrl+Space: Autocomplete" };
    float lastMouseX_ { -1.0f };
    float lastMouseY_ { -1.0f };
    bool ctrlHeld_ { false };
    bool superHeld_ { false };
};

} // namespace codeblast
