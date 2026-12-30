#include "IdeApp.hpp"

#include "LanguageAnalyzer.hpp"

#include "kitui/IconAtlas.hpp"
#include "kitui/LanguageRegistry.hpp"
#include "kitui/TextRenderer.hpp"
#include <kit2d/core/BitmapFont.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace codeblast {
namespace {

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

void drawFilledCircle(kit2d::Graphics& g, float cx, float cy, float radius, kit2d::Color color) {
    if (radius <= 0.5f || color.a == 0) return;
    setColor(g, color);
    const int rInt = static_cast<int>(std::ceil(radius));
    for (int dy = -rInt; dy <= rInt; ++dy) {
        const float fy = static_cast<float>(dy);
        const float sq = radius * radius - fy * fy;
        if (sq <= 0.0f) continue;
        const float halfW = std::sqrt(sq);
        const int x0 = static_cast<int>(std::round(cx - halfW));
        const int x1 = static_cast<int>(std::round(cx + halfW));
        const int w = x1 - x0;
        if (w > 0) {
            g.fillRect({ x0, static_cast<int>(std::round(cy + fy)), w, 1 });
        }
    }
}

void drawTabCloseButton(
    kit2d::Graphics& g,
    const kitui::Theme& theme,
    kitui::RectF closeR,
    bool hovered,
    bool tabActive
) {
    auto& tr = kitui::TextRenderer::instance();
    const float fontPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(fontPx);
    if (hovered) {
        const kit2d::Color circleCol = theme.isLight
            ? kit2d::Color { 15, 23, 42, 34 }
            : kit2d::Color { 148, 163, 184, 56 };
        const float radius = std::min(closeR.w, closeR.h) * 0.48f;
        drawFilledCircle(g, closeR.centerX(), closeR.centerY(), radius, circleCol);
    }
    const float xw = tr.measureWidth("x", fontPx);
    const float xx = closeR.x + (closeR.w - xw) * 0.5f;
    const float xy = closeR.y + (closeR.h - lineH) * 0.5f;
    const kit2d::Color xCol = hovered
        ? theme.textPrimary
        : (tabActive ? theme.textSecondary : theme.textDisabled);
    tr.drawTextFitted(g, "x", xx, xy, closeR.w, fontPx, xCol);
}

void copyTextToClipboard(const std::string& text) {
#if defined(__APPLE__)
    if (FILE* p = ::popen("pbcopy", "w")) {
        std::fwrite(text.data(), 1, text.size(), p);
        ::pclose(p);
    }
#else
    (void)text;
#endif
}

std::string readTextFromClipboard() {
#if defined(__APPLE__)
    if (FILE* p = ::popen("pbpaste", "r")) {
        std::string out;
        char buf[512];
        while (const std::size_t n = std::fread(buf, 1, sizeof(buf), p)) {
            out.append(buf, n);
        }
        ::pclose(p);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        return out;
    }
#endif
    return {};
}

std::vector<std::string> splitLinesSimple(std::string_view content) {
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

} // namespace

IdeApp::IdeApp(const std::filesystem::path& workspaceRoot)
    : theme_(kitui::Theme::forFormFactor(kitui::DeviceFormFactor::Desktop)) {
    // Register AI-first attachable tool windows across Left, Bottom, and Right.
    dock_.registerPanel({ "panel/project", "Files", "FIL", kitui::DockSide::Left });
    dock_.registerPanel({ "panel/live_changes", "Live", "LIV", kitui::DockSide::Left });
    dock_.registerPanel({ "panel/terminal", "Terminal", "TRM", kitui::DockSide::Bottom, /*customHeaderTitle=*/true });
    dock_.registerPanel({ "panel/output", "Build & Problems", "OUT", kitui::DockSide::Bottom });
    dock_.registerPanel({ "panel/cmake", "CMake", "CMK", kitui::DockSide::Right });
    dock_.registerPanel({ "panel/outline", "Outline", "SYM", kitui::DockSide::Right });
    dock_.setTopBarHeight(26.0f);  // 26px in-window menu bar (0px on macOS when native menu bar is active)
    dock_.setStatusBarHeight(0.0f); // No bottom status bar; full height for workspace and bottom rail
    dock_.setPanelHeaderHeight(34.0f); // Match 34px Architecture/Code top bar for seamless horizontal alignment
    dock_.setSideHeaderInset(33.0f); // Start below the 34px workspace tab/top bar
    dock_.setOverlayPanelMargin(14.0f); // Floating top/bottom margin on side panels & left/right margin on bottom panels
    dock_.setPanelElevation(0.0f); // No drop shadow behind floating panels
    dock_.setOverlayMode(true);    // Bottom & Right panels remain temporary overlays over Code/Arch
    dock_.setSideOverlay(kitui::DockSide::Left, false); // Left panel is docked side-by-side
    dock_.setLeftWidth(appearance_.leftPanelWidth);
    dock_.setRightWidth(appearance_.rightPanelWidth);
    dock_.setBottomHeight(appearance_.bottomPanelHeight);
    dock_.closeOverlayPanels();    // Keep Left docked panel open; start with Bottom/Right overlays closed
    archView_.setTopBarRightInset(76.0f); // Reserve top-right slot for Remote + Arch/Code icon buttons
    terminalFocused_ = false;

    toolbarButtons_.clear();

    menus_ = {
        { "menu/file", "File", {}, {
            { "act/open", "Open Project...", "", false, {} },
            { "act/new_tab", "New Scratch Tab", "", false, {} },
            { "act/save", "Save", "Ctrl+S", false, {} },
            { "act/close_tab", "Close Active Tab", "", false, {} },
            { "", "", "", true, {} },
            { "act/settings", "Settings...", "Ctrl+,", false, {} },
            { "act/open_settings_file", "Open Settings File", "", false, {} },
        }},
        { "menu/edit", "Edit", {}, {
            { "act/find", "Find in File...", "Ctrl+F", false, {} },
            { "", "", "", true },
            { "act/font_inc", "Increase Code Font", "Ctrl++", false },
            { "act/font_dec", "Decrease Code Font", "Ctrl+-", false },
            { "act/font_reset", "Reset Code Font", "Ctrl+0", false },
        }},
        { "menu/view", "View", {}, {
            { "act/view_arch", "Architecture View", "", false },
            { "act/view_code", "Code View", "", false },
            { "", "", "", true },
            { "act/views_modal", "Views...", "", false },
            { "", "", "", true },
            { "act/toggle_project", "Toggle Files Panel", "", false },
            { "act/toggle_terminal", "Toggle Terminal", "", false },
            { "act/toggle_cmake", "Toggle CMake Panel", "", false },
            { "act/toggle_outline", "Toggle Outline Panel", "", false },
            { "act/toggle_output", "Toggle Build & Problems", "", false },
            { "", "", "", true },
            { "act/theme_dark", "Theme: Dark", "", false },
            { "act/theme_light", "Theme: White (Light)", "", false },
            { "act/theme_carbon", "Theme: Carbon", "", false },
            { "", "", "", true },
            { "act/theme_editor", "Theme Editor...", "", false },
        }},
        { "menu/build", "Build", {}, {
            { "act/build", "Build Project", "", false },
            { "act/cmake_reload", "Reload CMake", "", false },
            { "act/arch_refresh", "Refresh Architecture & Diff", "", false },
        }},
        { "menu/tools", "Tools", {}, {
            { "act/new_terminal", "New Terminal Tab", "", false },
            { "", "", "", true },
            { "act/open_remote", "Phone Companion Remote...", "", false },
            { "act/settings", "Appearance Settings...", "Ctrl+,", false },
        }},
    };

    // Load persisted public settings (~/.config/codeblast/settings.cfg, with legacy appearance.cfg migration)
    if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(cfgPath, ec)) {
            loadAppearanceSettings(cfgPath);
        } else {
            const auto legacyPath = cfgPath.parent_path() / "appearance.cfg";
            if (std::filesystem::is_regular_file(legacyPath, ec)) {
                loadAppearanceSettings(legacyPath);
                saveAppearanceSettings(cfgPath);
            } else {
                saveAppearanceSettings(cfgPath);
            }
        }
    }
    applyAppearanceSettings(appearance_, /*persist=*/false);

    project_.setRoot(workspaceRoot, /*refreshGit=*/false);
    if (usingNativeMenuBar_) {
        const std::string name = project_.root().filename().string();
        NativeMenuBar::setWindowTitle(name.empty() ? "CodeBlast" : ("CodeBlast - " + name));
    }
    // Dynamically load all .dylib / .so / .dll language, architecture, diagnostics & AI agent plugins
#ifdef CODEBLAST_DEFAULT_PLUGINS_DIR
    plugins_.loadFromDirectory(CODEBLAST_DEFAULT_PLUGINS_DIR);
#endif
    // Left-docked Live Changes panel (list-only) synced to a single reusable Live Diff tab
    liveChanges_ = std::make_shared<LiveChangesView>(project_.root());
    liveChanges_->setListOnlyMode(true);
    liveChanges_->setOnOpenFile([this](const std::filesystem::path& filePath) {
        if (openFile(filePath)) {
            mainViewMode_ = MainViewMode::Code;
            terminalFocused_ = false;
            focusedAiPanelId_.clear();
            livePanelFocused_ = false;
        }
    });
    liveChanges_->setOnLivePreview([this](const std::string& fileKey, const std::string& title, const std::string& subtitle, const std::string& unifiedDiff, bool activateTab) {
        updateLiveDiffTab(fileKey, title, subtitle, unifiedDiff, activateTab);
    });
    liveChanges_->setOnOpenDiff([this](const std::string& fileKey, const std::string& title, const std::string& subtitle, const std::string& unifiedDiff) {
        const std::string shortName = std::filesystem::path(title).filename().string();
        openDiffTab("livediff:" + fileKey, "Diff: " + shortName, title, subtitle, unifiedDiff);
        terminalFocused_ = false;
        focusedAiPanelId_.clear();
    });
    liveChanges_->setMovieConfig(
        appearance_.movieLinesPerSec,
        appearance_.movieMinFileSec,
        appearance_.movieAnimateEdits
    );

    // Auto-register a dockable AI Agent View for every loaded AI Agent plugin (Antigravity, Codex, etc.)
    std::size_t toolInsertIdx = 0;
    for (const auto* agentPlugin : plugins_.aiAgentPlugins()) {
        if (!agentPlugin) continue;
        auto view = std::make_unique<AiAgentView>(*agentPlugin, project_.root());
        dock_.registerPanel({ view->panelId(), view->displayName(), view->badge(), kitui::DockSide::Bottom, /*customHeaderTitle=*/true });
        // Group all actions for each AI tool under a single submenu in Tools (e.g. Antigravity >, Codex >)
        for (auto& m : menus_) {
            if (m.id == "menu/tools") {
                MenuItemDef toolGroup;
                toolGroup.id = "sub/tool/" + view->agentId();
                toolGroup.label = view->displayName();
                toolGroup.shortcut = ">";
                toolGroup.submenu.push_back({ "act/ai_agent/" + view->agentId(), "Open Terminal", "", false, {} });
                toolGroup.submenu.push_back({ "act/agent_status/" + view->agentId(), "Status", "", false, {} });
                toolGroup.submenu.push_back({ "act/restart_agent/" + view->agentId(), "Restart Terminal", "", false, {} });
                toolGroup.submenu.push_back({ "act/refresh_agent/" + view->agentId(), "Refresh Status & Usage", "", false, {} });
                if (view->canAutoInstall()) {
                    toolGroup.submenu.push_back({ "", "", "", true, {} });
                    toolGroup.submenu.push_back({ "act/install_agent/" + view->agentId(), "Install " + view->displayName() + " CLI", "", false, {} });
                }
                m.items.insert(m.items.begin() + static_cast<std::ptrdiff_t>(toolInsertIdx++), std::move(toolGroup));
                break;
            }
        }
        view->setOnTurnStarted([this](const std::string& agentName) {
            if (liveChanges_) liveChanges_->beginNewAiTurn(agentName);
        });
        view->setOnTurnFinished([this](const std::string& agentName) {
            if (liveChanges_) liveChanges_->onAiTurnFinished(agentName);
        });
        aiAgentViews_.push_back(std::move(view));
    }
    // Apply any persisted hidden_views (including AI agent panels registered above)
    for (const auto& pid : appearance_.hiddenViews) {
        dock_.setPanelHidden(pid, true);
    }
    (void)dock_.consumeVisibilityChanged();
    if (toolInsertIdx > 0) {
        for (auto& m : menus_) {
            if (m.id == "menu/tools") {
                m.items.insert(m.items.begin() + static_cast<std::ptrdiff_t>(toolInsertIdx), { "", "", "", true, {} });
                break;
            }
        }
    }
    refreshProjectTree();
    cmake_.reload(project_.root());
    refreshCMakeTree();
    refreshArchitecture(/*async=*/false);
    refreshHeaderIndexAsync();
    newTerminalTab("Terminal 1");
    statusMessage_ = "AI-First Architecture Mode  |  " + std::to_string(plugins_.plugins().size()) +
                     " plugins loaded  |  Click Open to switch projects";

    {
        std::lock_guard<std::mutex> lock(outputMutex_);
        outputLines_.push_back("CodeBlast IDE initialized at: " + project_.root().string());
        outputLines_.push_back("Tip: Click [L>B] / [B>R] / [R>L] in any panel header to re-dock it.");
        outputLines_.push_back("Tip: Type in the editor or press Ctrl+Space for live autocomplete.");
    }

    // Initialize live preview snippet editor for Appearance Settings
    previewEditor_.setLanguage(kitui::CodeLanguage::Cpp);
    wireEditorCompletion(previewEditor_);
    previewEditor_.setText(
        "// Live Appearance Preview\n"
        "#include <string>\n\n"
        "struct ThemePreview {\n"
        "    std::string name = \"CodeBlast\";\n"
        "    int fontSize = 13;\n"
        "    double lineHeight = 1.20;\n"
        "    void apply(bool lightMode) const {\n"
        "        if (lightMode) { /* crisp white view */ }\n"
        "    }\n"
        "};\n"
    );
    previewEditor_.setCursor({ 4, 4 });
    previewEditor_.markSaved();

    refreshOutlineTree();
    refreshActiveTabDiagnostics();
    syncRemoteSnapshot();
}

IdeApp::~IdeApp() {
    saveCurrentWorkspaceSession();
    remoteBridge_.stop();
    for (auto& tt : terminalTabs_) {
        tt->view.stop();
    }
    buildJobs_.cancelAll();
}

kitterm::ui::TerminalView& IdeApp::terminal() noexcept {
    if (terminalTabs_.empty()) {
        newTerminalTab("Terminal 1");
    }
    if (activeTerminalIndex_ >= terminalTabs_.size()) {
        activeTerminalIndex_ = terminalTabs_.size() - 1;
    }
    return terminalTabs_[activeTerminalIndex_]->view;
}

std::size_t IdeApp::newTerminalTab(const std::string& customTitle) {
    auto tab = std::make_unique<TerminalTab>();
    const int num = terminalCounter_++;
    tab->id = "term:" + std::to_string(num);
    tab->title = customTitle.empty() ? ("Terminal " + std::to_string(num)) : customTitle;
    tab->view.start(project_.root().string());
    terminalTabs_.push_back(std::move(tab));
    activeTerminalIndex_ = terminalTabs_.size() - 1;
    return activeTerminalIndex_;
}

void IdeApp::closeTerminalTab(std::size_t index) {
    if (index >= terminalTabs_.size()) return;
    terminalTabs_[index]->view.stop();
    terminalTabs_.erase(terminalTabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (terminalTabs_.empty()) {
        newTerminalTab();
    } else if (activeTerminalIndex_ >= terminalTabs_.size()) {
        activeTerminalIndex_ = terminalTabs_.size() - 1;
    }
}

void IdeApp::setActiveTerminalIndex(std::size_t index) noexcept {
    if (index < terminalTabs_.size()) {
        activeTerminalIndex_ = index;
    }
}

void IdeApp::wireEditorCompletion(kitui::CodeEditor& editor) {
    // 1. Plugin-driven buffer-aware semantic syntax styling mapped to the active theme palette (with per-language overrides)
    editor.setStyleProvider([this, &editor](std::size_t lineIdx, std::string_view line) {
        if (const auto* langPlugin = plugins_.findLanguagePluginById(editor.languageId())) {
            const kitui::SyntaxPalette& pal = activeCustomTheme_.has_value()
                ? activeCustomTheme_->paletteForLanguage(editor.languageId())
                : theme_.syntax;
            if (lineIdx < editor.lines().size()) {
                return plugins_.highlightLineInContext(*langPlugin, editor.lines(), lineIdx, pal);
            }
            return plugins_.highlightLine(*langPlugin, line, pal);
        }
        return std::vector<kitui::TextStyleSpan> {};
    });

    // 2. Plugin-driven smart double-click selection (word, balanced block, string literal)
    editor.setDoubleClickHandler([this, &editor](const std::vector<std::string>& lines, kitui::TextPos clickedPos) {
        if (const auto* langPlugin = plugins_.findLanguagePluginById(editor.languageId())) {
            return plugins_.selectOnDoubleClick(*langPlugin, lines, clickedPos);
        }
        return std::optional<std::pair<kitui::TextPos, kitui::TextPos>> {};
    });

    // 3. Plugin-driven autocomplete with strict priority ranking + user-selectable auto-include choices
    editor.setCompletionProvider([this, &editor](
        const std::vector<std::string>& lines,
        kitui::TextPos cursor,
        std::string_view prefix
    ) {
        std::vector<kitui::CompletionItem> merged;
        auto mergeItem = [&](kitui::CompletionItem item) {
            // Allow multiple items with the same symbol name if they come from different headers,
            // so the user can choose which concrete header to include (Java-style).
            if (!item.autoInclude.empty()) {
                // Replace any plain headerless duplicate of the same label
                auto plainIt = std::find_if(merged.begin(), merged.end(),
                    [&](const kitui::CompletionItem& ex) {
                        return ex.label == item.label && ex.autoInclude.empty();
                    });
                if (plainIt != merged.end()) {
                    if (plainIt->priority > item.priority) {
                        item.priority = plainIt->priority;
                    }
                    *plainIt = std::move(item);
                    return;
                }
                auto dupIt = std::find_if(merged.begin(), merged.end(),
                    [&](const kitui::CompletionItem& ex) {
                        return ex.label == item.label && ex.autoInclude == item.autoInclude;
                    });
                if (dupIt == merged.end()) {
                    merged.push_back(std::move(item));
                } else if (item.priority > dupIt->priority) {
                    *dupIt = std::move(item);
                }
                return;
            }
            auto it = std::find_if(merged.begin(), merged.end(),
                [&](const kitui::CompletionItem& existing) { return existing.label == item.label; });
            if (it == merged.end()) {
                merged.push_back(std::move(item));
            } else if (it->autoInclude.empty() && item.priority > it->priority) {
                *it = std::move(item);
            }
        };

        // 3a. Language plugin completions (local functions = 1000, local types = 750, locals = 650, APIs = 150, keywords = 50)
        if (const auto* langPlugin = plugins_.findLanguagePluginById(editor.languageId())) {
            for (auto& pi : plugins_.completionsForContext(*langPlugin, lines, cursor, prefix)) {
                mergeItem(std::move(pi));
            }
        }

        // 3b. C/C++ Core STL & Project/External Library Header auto-include choices
        if (editor.languageId() == "cpp") {
            std::filesystem::path activePath;
            for (const auto& t : tabs_) {
                if (&t->editor == &editor) {
                    activePath = t->filePath;
                    break;
                }
            }
            std::vector<HeaderSymbolEntry> headerSnapshot;
            {
                std::lock_guard<std::mutex> lock(headerIndexMutex_);
                headerSnapshot = headerIndex_;
            }
            for (auto& hi : CompletionEngine::completeWithHeaders(prefix, lines, activePath, headerSnapshot)) {
                mergeItem(std::move(hi));
            }
        }

        // 3c. Cross-file workspace identifiers + built-in fallback (lower priority than local functions)
        std::vector<std::string> workspaceSyms;
        for (const auto& t : tabs_) {
            if (&t->editor == &editor) continue;
            auto ids = CompletionEngine::extractIdentifiers(t->editor.lines());
            workspaceSyms.insert(workspaceSyms.end(), ids.begin(), ids.end());
        }
        for (auto& item : completion_.completeForLanguageId(editor.languageId(), lines, cursor, prefix, workspaceSyms)) {
            if (item.priority == 0) {
                if (item.detail == "buffer") item.priority = CODEBLAST_COMPLETION_PRIORITY_LOCAL_SYMBOL - 150;
                else if (item.detail == "workspace") item.priority = CODEBLAST_COMPLETION_PRIORITY_WORKSPACE_SYM;
                else item.priority = CODEBLAST_COMPLETION_PRIORITY_KEYWORD;
            }
            mergeItem(std::move(item));
        }

        // 3d. Rank strictly by priority tier first (local functions always on top), then prefix match quality
        auto toLow = [](std::string_view sv) {
            std::string s;
            s.reserve(sv.size());
            for (char c : sv) s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            return s;
        };
        const std::string prefLow = toLow(prefix);
        auto matchRank = [&](std::string_view label) -> int {
            if (prefix.empty()) return 10;
            if (label == prefix) return 400;
            if (label.rfind(prefix, 0) == 0) return 300;
            const std::string low = toLow(label);
            if (low.rfind(prefLow, 0) == 0) return 200;
            if (low.find(prefLow) != std::string::npos) return 100;
            return 50;
        };

        std::stable_sort(merged.begin(), merged.end(), [&](const kitui::CompletionItem& a, const kitui::CompletionItem& b) {
            if (a.priority != b.priority) return a.priority > b.priority;
            const int ra = matchRank(a.label);
            const int rb = matchRank(b.label);
            if (ra != rb) return ra > rb;
            return a.label < b.label;
        });

        if (merged.size() > 16) merged.resize(16);
        return merged;
    });
}

void IdeApp::refreshActiveTabDiagnostics() {
    activePluginDiagnostics_.clear();
    auto* tab = activeTab();
    if (!tab || tab->kind != TabKind::Code) return;
    const std::filesystem::path p = tab->filePath.empty() ? std::filesystem::path(tab->title) : tab->filePath;
    activePluginDiagnostics_ = plugins_.runDiagnosticsPlugins(p, tab->editor.lines());
}

void IdeApp::refreshGitStatusAsync() {
    const auto root = project_.root();
    if (root.empty()) return;
    buildJobs_.launch(
        "ide/git_status",
        kitstate::LaunchStrategy::Latest,
        [this, root](std::stop_token) {
            auto snap = ProjectModel::computeGitSnapshot(root);
            std::lock_guard<std::mutex> lock(pendingGitMutex_);
            pendingGitSnapshot_ = std::move(snap);
        }
    );
}

void IdeApp::refreshProjectTree(bool refreshGit) {
    projectTree_.setNodes(project_.buildTreeNodes());
    if (refreshGit) {
        refreshGitStatusAsync();
    }
}

void IdeApp::refreshCMakeTree() {
    cmakeTree_.setNodes(cmake_.buildTreeNodes());
}

void IdeApp::refreshArchitecture(bool async) {
    const auto root = activeArchRoot_.empty() ? project_.root() : activeArchRoot_;
    refreshArchitectureForRoot(root, async);
}

void IdeApp::refreshArchitectureForRoot(const std::filesystem::path& root, bool async) {
    if (!async) {
        auto graph = ArchitectureAnalyzer::analyzeWorkspace(root, /*includeGitDiff=*/true);
        plugins_.runArchitecturePlugins(root, graph);
        archView_.setGraph(std::move(graph));
        return;
    }
    statusMessage_ = "Analyzing architecture & git diff...";
    buildJobs_.launch(
        "ide/arch",
        kitstate::LaunchStrategy::Latest,
        [this, root](std::stop_token) {
            auto graph = ArchitectureAnalyzer::analyzeWorkspace(root, /*includeGitDiff=*/true);
            plugins_.runArchitecturePlugins(root, graph);
            std::lock_guard<std::mutex> lock(pendingArchMutex_);
            pendingArchGraph_ = std::move(graph);
        }
    );
}

void IdeApp::openFunctionInCode(const std::filesystem::path& path, std::size_t oneBasedLine) {
    if (openFile(path)) {
        mainViewMode_ = MainViewMode::Code;
        terminalFocused_ = false;
        if (auto* tab = activeTab()) {
            tab->editor.goToLine(oneBasedLine);
        }
        statusMessage_ = "Code View: " + path.filename().string() + ":" + std::to_string(oneBasedLine) + "  (click Arch to return)";
    }
}

void IdeApp::refreshHeaderIndexAsync() {
    const auto root = project_.root();
    if (root.empty()) return;
    buildJobs_.launch(
        "ide/header_index",
        kitstate::LaunchStrategy::Latest,
        [this, root](std::stop_token) {
            auto indexed = CompletionEngine::indexProjectHeaders(root);
            std::lock_guard<std::mutex> lock(headerIndexMutex_);
            headerIndex_ = std::move(indexed);
        }
    );
}

void IdeApp::refreshOutlineTree() {
    auto* tab = activeTab();
    if (!tab || tab->kind != TabKind::Code) {
        currentOutline_.clear();
        outlineTree_.setNodes({});
        return;
    }
    if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findByLanguageId(tab->editor.languageId())) {
        currentOutline_ = analyzer->extractOutline(tab->editor.lines());
    } else {
        currentOutline_ = CompletionEngine::extractOutline(tab->editor.lines(), tab->editor.language());
    }
    std::vector<kitui::TreeNode> nodes;
    nodes.reserve(currentOutline_.size());
    for (std::size_t i = 0; i < currentOutline_.size(); ++i) {
        const auto& sym = currentOutline_[i];
        nodes.push_back({
            std::to_string(i),
            sym.name + "  :" + std::to_string(sym.oneBasedLine),
            sym.kindBadge,
            0,
            false,
            false
        });
    }
    outlineTree_.setNodes(std::move(nodes));
}

EditorTab* IdeApp::activeTab() noexcept {
    if (tabs_.empty()) return nullptr;
    if (activeTabIndex_ >= tabs_.size()) activeTabIndex_ = tabs_.size() - 1;
    return tabs_[activeTabIndex_].get();
}

bool IdeApp::openFile(const std::filesystem::path& path) {
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->kind == TabKind::Code && !tabs_[i]->filePath.empty() && tabs_[i]->filePath == path) {
            activeTabIndex_ = i;
            refreshOutlineTree();
            return true;
        }
    }
    const auto content = ProjectModel::readTextFile(path);
    if (!content.has_value()) {
        statusMessage_ = "Failed to open " + path.filename().string();
        return false;
    }

    auto tab = std::make_unique<EditorTab>();
    tab->id = path.string();
    tab->title = path.filename().string();
    tab->filePath = path;
    tab->editor.setLanguageId(kitui::LanguageRegistry::instance().detectForPath(path).id);
    tab->editor.setText(*content);
    wireEditorCompletion(tab->editor);

    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    projectTree_.setSelectedId(path.string());
    statusMessage_ = "Opened " + path.filename().string();
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
    return true;
}

void IdeApp::newScratchTab() {
    auto tab = std::make_unique<EditorTab>();
    tab->id = "scratch:" + std::to_string(scratchCounter_);
    tab->title = "untitled_" + std::to_string(scratchCounter_++) + ".cpp";
    tab->editor.setLanguage(kitui::CodeLanguage::Cpp);
    wireEditorCompletion(tab->editor);
    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

bool IdeApp::saveActiveTab() {
    auto* tab = activeTab();
    if (!tab || tab->kind != TabKind::Code) return false;
    if (tab->filePath.empty()) {
        tab->filePath = project_.root() / tab->title;
    }
    if (!ProjectModel::writeTextFile(tab->filePath, tab->editor.text())) {
        statusMessage_ = "Save failed: " + tab->filePath.string();
        return false;
    }
    tab->editor.markSaved();
    statusMessage_ = "Saved " + tab->filePath.filename().string();
    if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
        std::error_code ec;
        if (std::filesystem::equivalent(tab->filePath, cfgPath, ec)) {
            loadAppearanceSettings(cfgPath);
            statusMessage_ = "Reloaded settings from " + cfgPath.filename().string();
        }
    }
    refreshProjectTree();
    refreshArchitecture(/*async=*/true);
    return true;
}

void IdeApp::closeTab(std::size_t index) {
    if (index >= tabs_.size()) return;
    if (tabs_[index]->id == "tab/live_diff" && liveChanges_) {
        liveChanges_->setExternalDiffView(nullptr);
    }
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (tabs_.empty()) {
        activeTabIndex_ = 0;
    } else if (activeTabIndex_ >= tabs_.size()) {
        activeTabIndex_ = tabs_.size() - 1;
    }
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

void IdeApp::closeOtherTabs(std::size_t keepIndex) {
    if (keepIndex >= tabs_.size() || tabs_.size() <= 1) return;
    auto kept = std::move(tabs_[keepIndex]);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (i != keepIndex && tabs_[i] && tabs_[i]->id == "tab/live_diff" && liveChanges_) {
            liveChanges_->setExternalDiffView(nullptr);
        }
    }
    tabs_.clear();
    tabs_.push_back(std::move(kept));
    activeTabIndex_ = 0;
    tabScrollX_ = 0.0f;
    lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

void IdeApp::closeTabsToLeft(std::size_t index) {
    if (index == 0 || index >= tabs_.size()) return;
    for (std::size_t i = 0; i < index; ++i) {
        if (tabs_[i] && tabs_[i]->id == "tab/live_diff" && liveChanges_) {
            liveChanges_->setExternalDiffView(nullptr);
        }
    }
    tabs_.erase(tabs_.begin(), tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (activeTabIndex_ >= index) {
        activeTabIndex_ -= index;
    } else {
        activeTabIndex_ = 0;
    }
    if (activeTabIndex_ >= tabs_.size()) {
        activeTabIndex_ = tabs_.empty() ? 0 : (tabs_.size() - 1);
    }
    lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

void IdeApp::closeTabsToRight(std::size_t index) {
    if (index + 1 >= tabs_.size()) return;
    for (std::size_t i = index + 1; i < tabs_.size(); ++i) {
        if (tabs_[i] && tabs_[i]->id == "tab/live_diff" && liveChanges_) {
            liveChanges_->setExternalDiffView(nullptr);
        }
    }
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index + 1), tabs_.end());
    if (activeTabIndex_ >= tabs_.size()) {
        activeTabIndex_ = tabs_.empty() ? 0 : (tabs_.size() - 1);
    }
    lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

void IdeApp::closeAllTabs() {
    if (tabs_.empty()) return;
    if (liveChanges_) {
        liveChanges_->setExternalDiffView(nullptr);
    }
    tabs_.clear();
    activeTabIndex_ = 0;
    tabScrollX_ = 0.0f;
    lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
}

void IdeApp::openTabContextMenu(float x, float y, std::size_t tabIndex) {
    if (tabIndex >= tabs_.size()) return;
    openMenuId_.clear();
    tabOverflowMenuOpen_ = false;
    contextMenuOpen_ = false;
    fileContextMenuOpen_ = false;
    tabContextMenuOpen_ = true;
    tabContextMenuX_ = x;
    tabContextMenuY_ = y;
    tabContextTargetIdx_ = tabIndex;
    tabContextHoveredId_.clear();
    tabContextItemRects_.clear();
}

bool IdeApp::handleTabContextMenu(const kit2d::EventFrame& frame) {
    if (!tabContextMenuOpen_) return false;
    if (tabContextTargetIdx_ >= tabs_.size()) {
        tabContextMenuOpen_ = false;
        return false;
    }

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                tabContextMenuOpen_ = false;
                return true;
            }
        }
    }

    const bool hasOthers = tabs_.size() > 1;
    const bool hasLeft = tabContextTargetIdx_ > 0;
    const bool hasRight = (tabContextTargetIdx_ + 1) < tabs_.size();

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;

        tabContextHoveredId_.clear();
        for (const auto& ir : tabContextItemRects_) {
            if (ir.rect.contains(ptr->x, ptr->y)) {
                tabContextHoveredId_ = ir.id;
                break;
            }
        }

        if (ptr->leftClick || ptr->rightClick) {
            if (ptr->leftClick) {
                for (const auto& ir : tabContextItemRects_) {
                    if (!ir.rect.contains(ptr->x, ptr->y)) continue;
                    const std::size_t idx = tabContextTargetIdx_;
                    if (ir.id == "tctx/close") {
                        tabContextMenuOpen_ = false;
                        closeTab(idx);
                        return true;
                    }
                    if (ir.id == "tctx/close_others") {
                        if (!hasOthers) return true;
                        tabContextMenuOpen_ = false;
                        closeOtherTabs(idx);
                        return true;
                    }
                    if (ir.id == "tctx/close_left") {
                        if (!hasLeft) return true;
                        tabContextMenuOpen_ = false;
                        closeTabsToLeft(idx);
                        return true;
                    }
                    if (ir.id == "tctx/close_right") {
                        if (!hasRight) return true;
                        tabContextMenuOpen_ = false;
                        closeTabsToRight(idx);
                        return true;
                    }
                    if (ir.id == "tctx/close_all") {
                        tabContextMenuOpen_ = false;
                        closeAllTabs();
                        return true;
                    }
                }
            }
            tabContextMenuOpen_ = false;
            return true;
        }
    }
    return true;
}

void IdeApp::renderTabContextMenu(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!tabContextMenuOpen_ || tabContextTargetIdx_ >= tabs_.size()) return;
    tabContextItemRects_.clear();

    const bool hasOthers = tabs_.size() > 1;
    const bool hasLeft = tabContextTargetIdx_ > 0;
    const bool hasRight = (tabContextTargetIdx_ + 1) < tabs_.size();

    struct Row { std::string id; std::string label; bool enabled { true }; bool sep { false }; };
    const std::vector<Row> rows = {
        { "tctx/close",        "Close Tab",           true,      false },
        { "tctx/close_others", "Close All But This",  hasOthers, false },
        { "tctx/close_left",   "Close to the Left",   hasLeft,   false },
        { "tctx/close_right",  "Close to the Right",  hasRight,  false },
        { "",                  "",                    false,     true  },
        { "tctx/close_all",    "Close All Tabs",      true,      false },
    };

    const float menuW = 190.0f;
    const float rowH = 26.0f;
    const float sepH = 9.0f;
    float menuH = 10.0f;
    for (const auto& r : rows) menuH += r.sep ? sepH : rowH;

    const float mx = std::clamp(tabContextMenuX_, 8.0f, std::max(8.0f, static_cast<float>(logicalW) - menuW - 8.0f));
    const float my = std::clamp(tabContextMenuY_, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - menuH - 8.0f));
    tabContextMenuRect_ = { mx, my, menuW, menuH };

    kitui::draw::drawElevation(g, theme_, tabContextMenuRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(tabContextMenuRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(tabContextMenuRect_));

    auto& tr = kitui::TextRenderer::instance();
    const float fontPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(fontPx);

    float ry = my + 5.0f;
    for (const auto& row : rows) {
        if (row.sep) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ mx + 8.0f, ry + 4.0f, menuW - 16.0f, 1.0f }));
            ry += sepH;
            continue;
        }
        const kitui::RectF r { mx + 4.0f, ry, menuW - 8.0f, rowH - 2.0f };
        tabContextItemRects_.push_back({ row.id, r });
        if (row.enabled && tabContextHoveredId_ == row.id) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        tr.drawTextFitted(
            g, row.label,
            r.x + 10.0f, r.y + (r.h - lineH) * 0.5f,
            r.w - 16.0f, fontPx,
            row.enabled ? theme_.textPrimary : theme_.textDisabled
        );
        ry += rowH;
    }
}

void IdeApp::runBuildCommand(const std::string& label, const std::string& cmd) {
    {
        std::lock_guard<std::mutex> lock(outputMutex_);
        outputLines_.clear();
        diagnostics_.clear();
        outputLines_.push_back("[" + label + "] $ " + cmd);
        buildRunning_ = true;
    }
    outputScrollY_.jumpTo(0.0f);
    dock_.openPanel("panel/output");
    terminalFocused_ = false;
    statusMessage_ = "Running " + label + "...";

    buildJobs_.launch(
        "ide/build",
        kitstate::LaunchStrategy::Latest,
        [this, label, cmd](std::stop_token stop) {
            FILE* pipe = ::popen(cmd.c_str(), "r");
            if (!pipe) {
                std::lock_guard<std::mutex> lock(outputMutex_);
                outputLines_.push_back("Failed to spawn process.");
                buildRunning_ = false;
                return;
            }
            char lineBuf[1024];
            while (!stop.stop_requested() && std::fgets(lineBuf, sizeof(lineBuf), pipe) != nullptr) {
                std::string line(lineBuf);
                while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
                    line.pop_back();
                }
                const auto diag = CompletionEngine::parseCompilerDiagnostic(line);
                std::lock_guard<std::mutex> lock(outputMutex_);
                outputLines_.push_back(std::move(line));
                if (diag.has_value()) diagnostics_.push_back(*diag);
            }
            const int rc = ::pclose(pipe);
            std::lock_guard<std::mutex> lock(outputMutex_);
            outputLines_.push_back(rc == 0 ? (label + " succeeded (exit 0).") : (label + " finished with exit code " + std::to_string(rc)));
            buildRunning_ = false;
        }
    );
}

void IdeApp::triggerBuild() {
    const auto rootStr = project_.root().string();
    const bool hasBuildDir = std::filesystem::exists(project_.root() / "build");
    const std::string cmd = hasBuildDir
        ? ("cmake --build \"" + rootStr + "/build\" -j 2>&1")
        : ("cmake -S \"" + rootStr + "\" -B \"" + rootStr + "/build\" 2>&1 && cmake --build \"" + rootStr + "/build\" -j 2>&1");
    runBuildCommand("Build All", cmd);
}

void IdeApp::runCMakeTask(const std::string& taskId) {
    if (taskId == "cmake/task/reload") {
        cmake_.reload(project_.root());
        refreshCMakeTree();
        statusMessage_ = "Reloaded CMake project (" + cmake_.projectName() + ")";
        return;
    }
    const auto task = cmake_.findTask(taskId);
    if (!task.has_value()) return;

    if (task->runInTerminal) {
        dock_.openPanel("panel/terminal");
        terminalFocused_ = true;
        terminal().writeInput(task->command);
        statusMessage_ = "Running " + task->label + " in Terminal";
    } else {
        runBuildCommand(task->label, task->command);
    }
}

bool IdeApp::openWorkspace(const std::filesystem::path& workspaceRoot) {
    std::error_code ec;
    if (workspaceRoot.empty() || !std::filesystem::is_directory(workspaceRoot, ec)) {
        statusMessage_ = "Not a valid directory: " + workspaceRoot.string();
        return false;
    }

    // Save outgoing workspace session before switching projects
    saveCurrentWorkspaceSession();

    closeProjectModal();
    buildJobs_.cancelAll();
    tabs_.clear();
    activeTabIndex_ = 0;
    findBarOpen_ = false;
    findInput_.cancelEditing();

    {
        std::lock_guard<std::mutex> lock(outputMutex_);
        outputLines_.clear();
        diagnostics_.clear();
        outputLines_.push_back("Opened workspace: " + workspaceRoot.string());
    }

    project_.setRoot(workspaceRoot, /*refreshGit=*/false);
    if (usingNativeMenuBar_) {
        const std::string name = project_.root().filename().string();
        NativeMenuBar::setWindowTitle(name.empty() ? "CodeBlast" : ("CodeBlast - " + name));
    }
    refreshProjectTree(/*refreshGit=*/true);
    cmake_.reload(project_.root());
    refreshCMakeTree();
    refreshOutlineTree();
    parentWorkspaceGraph_.reset();
    activeArchRoot_.clear();
    archView_.setCanReturnToWorkspace(false);
    archView_.zoomOutToSystem();
    refreshArchitecture(/*async=*/true);
    refreshHeaderIndexAsync();

    for (auto& tt : terminalTabs_) {
        tt->view.stop();
        tt->view.start(project_.root().string());
    }
    if (terminalTabs_.empty()) {
        newTerminalTab("Terminal 1");
    }
    if (liveChanges_) {
        liveChanges_->setWorkspaceRoot(project_.root());
    }
    for (auto& av : aiAgentViews_) {
        av->setWorkspaceRoot(project_.root());
    }
    mainViewMode_ = MainViewMode::Architecture;
    terminalFocused_ = false;
    restoreCurrentWorkspaceSession();
    saveCurrentWorkspaceSession();
    closeProjectModal();
    statusMessage_ = "Opened project: " + project_.root().filename().string() + "  (analyzing architecture...)";
    return true;
}

void IdeApp::syncKitfsTheme() {
    if (!kitfsBrowser_) return;
    auto& kt = kitfsBrowser_->theme();
    kt.background         = theme_.background;
    kt.headerBg           = theme_.surfaceElevated;
    kt.panelBg            = theme_.surface;
    kt.panelBorder        = theme_.border;
    kt.panelBorderFocused = theme_.panelBorder;
    kt.rowIdle            = theme_.background;
    kt.rowAlt             = theme_.surface;
    kt.rowFocused         = theme_.surfaceSelected;
    kt.rowSelected        = theme_.surfaceSelected;
    kt.rowSelectedFocused = theme_.surfaceSelected;
    kt.actionIdle         = theme_.badgeBg;
    kt.actionFocused      = theme_.surfaceSelected;
    kt.actionActive       = theme_.accent;
    kt.actionDisabled     = theme_.surface;
    kt.accent             = theme_.accent;
    kt.textPrimary        = theme_.textPrimary;
    kt.textSecondary      = theme_.textSecondary;
    kt.textMuted          = theme_.textDisabled;
    kt.textDisabled       = theme_.textDisabled;
    kt.modalScrim         = theme_.scrim;
    kt.modalBg            = theme_.surfaceElevated;
    kt.inputBg            = theme_.background;
    kt.headerHeight       = 64.0f;
    kt.footerHeight       = 40.0f;
    kt.rowHeight          = 40.0f;
    kt.padding            = 12.0f;
}

void IdeApp::openProjectModal() {
    openModalOpen_ = true;
    terminalFocused_ = false;
    focusedAiPanelId_.clear();

    if (!kitfsFs_) {
        kitfsFs_ = std::make_unique<kitfs::FileSystem>();
        if (const char* home = std::getenv("HOME"); home && *home) {
            kitfs::MountConfig m;
            m.id = "home";
            m.label = "Home";
            m.rootUri = kitfs::Uri::fromLocalPath(home).toString(false);
            kitfsFs_->addMount(std::move(m));
        }
        {
            kitfs::MountConfig m;
            m.id = "root";
            m.label = "Filesystem";
            m.rootUri = kitfs::Uri::fromLocalPath("/").toString(false);
            kitfsFs_->addMount(std::move(m));
        }
    }
    if (!kitfsBrowser_) {
        kitfs::ui::BrowserConfig cfg;
        cfg.content = kitfs::ui::BrowserOptions::foldersOnly(
            kitfs::ui::Actions::CREATE_FOLDER | kitfs::ui::Actions::FAVOURITES
        );
        cfg.layout = kitfs::ui::LayoutMode::Phone;
        cfg.mode = kitfs::ui::BrowserMode::SelectDirectory;
        cfg.flags = kitfs::ui::Flags::LOOK_MODERN | kitfs::ui::Flags::START_AT_HOME | kitfs::ui::Flags::SMOOTH_SCROLL;
        cfg.title = "Open Project Folder";
        cfg.desktopMouse = true;
        cfg.autoDiscovery = false;
        cfg.asyncOperations = false;
        cfg.callbacks.onSelectDirectory = [this](kitfs::Resource res) {
            if (const auto localPath = res.uri().toLocalPath(); localPath && !localPath->empty()) {
                openWorkspace(*localPath);
            }
        };
        cfg.callbacks.onRequestClose = [this]() {
            closeProjectModal();
        };
        kitfsBrowser_ = std::make_unique<kitfs::ui::BrowserView>(*kitfsFs_, std::move(cfg));
        kitfsBrowser_->controller().setSelectDirectoryLabel("Open This Folder");
        kitfsPrepared_ = false;
    }

    syncKitfsTheme();
    if (const char* home = std::getenv("HOME"); home && *home) {
        kitfsBrowser_->controller().openUri(kitfs::Uri::fromLocalPath(home));
    }
}

void IdeApp::closeProjectModal() {
    openModalOpen_ = false;
}

void IdeApp::layoutOpenProjectModal(int logicalW, int logicalH) {
    // Compact Phone-layout modal proportions for clean folder browsing on desktop
    const float dlgW = std::min(560.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = std::min(680.0f, static_cast<float>(logicalH) - 48.0f);
    openModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW,
        dlgH
    };
    const float footerH = 54.0f;
    openBrowserRect_ = {
        openModalRect_.x + 1.0f,
        openModalRect_.y + 1.0f,
        std::max(0.0f, openModalRect_.w - 2.0f),
        std::max(0.0f, openModalRect_.h - footerH - 2.0f)
    };
    const float btnY = openModalRect_.bottom() - 44.0f;
    openCancelBtnRect_ = { openModalRect_.right() - 108.0f, btnY, 92.0f, 34.0f };
    openConfirmBtnRect_ = { openCancelBtnRect_.x - 138.0f, btnY, 128.0f, 34.0f };
}

bool IdeApp::handleOpenProjectModal(const kit2d::EventFrame& frame, int logicalW, int logicalH) {
    if (!openModalOpen_) return false;
    layoutOpenProjectModal(logicalW, logicalH);

    // Handle Escape to close modal (unless KitFS has an inner popup like New Folder open)
    const bool kitfsHasOverlay = kitfsBrowser_ && kitfsBrowser_->controller().hasOverlay();
    if (!kitfsHasOverlay) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (k->pressed && k->key == kit2d::Key::Escape) {
                    closeProjectModal();
                    return true;
                }
            }
        }
    }

    // Handle modal footer buttons (Open Folder / Cancel) and click-outside dismiss
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (!openModalRect_.contains(ptr->x, ptr->y) || openCancelBtnRect_.contains(ptr->x, ptr->y)) {
                closeProjectModal();
                return true;
            }
            if (openConfirmBtnRect_.contains(ptr->x, ptr->y)) {
                if (kitfsBrowser_ && !kitfsBrowser_->controller().isAtSourcesRoot()) {
                    if (const auto chosen = kitfsBrowser_->controller().currentDirectory().toLocalPath();
                        chosen && !chosen->empty()) {
                        openWorkspace(*chosen);
                        return true;
                    }
                }
                return true;
            }
        }
    }

    // Forward input to embedded KitFS Phone-layout folder browser
    if (kitfsBrowser_) {
        kitfsBrowser_->update(frame, 1.0f / 60.0f);
    }
    return true; // Modal traps all input while open
}

void IdeApp::renderOpenProjectModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!openModalOpen_) return;
    layoutOpenProjectModal(logicalW, logicalH);

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(openModalRect_));

    if (kitfsBrowser_) {
        if (!kitfsPrepared_) {
            kitfsBrowser_->prepare();
            kitfsPrepared_ = true;
        }
        if (!kitfsBatch_) {
            kitfsBatch_ = std::make_unique<kit2d::SpriteBatch>(2048);
        }
        const kit2d::Rect browserBounds = kitui::draw::toIntRect(openBrowserRect_);
        g.setClipRect(&browserBounds);
        kitfsBatch_->begin(g);
        kitfsBrowser_->render(*kitfsBatch_, browserBounds);
        kitfsBatch_->end();
        g.setClipRect(nullptr);
    }

    // Footer bar with current folder status + Open / Cancel buttons
    const kitui::RectF footerRect {
        openModalRect_.x + 1.0f,
        openBrowserRect_.bottom(),
        std::max(0.0f, openModalRect_.w - 2.0f),
        std::max(0.0f, openModalRect_.bottom() - openBrowserRect_.bottom() - 1.0f)
    };
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(footerRect));
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ footerRect.x, footerRect.y, footerRect.w, 1.0f }));

    const auto curLocal = (kitfsBrowser_ && !kitfsBrowser_->controller().isAtSourcesRoot())
        ? kitfsBrowser_->controller().currentDirectory().toLocalPath()
        : std::nullopt;
    const bool canOpenCurrent = curLocal.has_value() && !curLocal->empty();
    if (canOpenCurrent) {
        auto& tr = kitui::TextRenderer::instance();
        const float fontPx = tr.smallFontPx();
        const std::string curName = curLocal->filename().string();
        const std::string lbl = curName.empty() ? curLocal->string() : curName;
        tr.drawTextFitted(
            g, lbl,
            footerRect.x + 14.0f,
            footerRect.y + (footerRect.h - tr.lineHeight(fontPx)) * 0.5f,
            std::max(40.0f, openConfirmBtnRect_.x - footerRect.x - 24.0f),
            fontPx,
            theme_.textSecondary
        );
    }

    kitui::draw::drawButton(g, theme_, openConfirmBtnRect_, "Open Folder", kitui::ButtonVariant::Primary, false, canOpenCurrent);
    kitui::draw::drawButton(g, theme_, openCancelBtnRect_, "Cancel", kitui::ButtonVariant::Secondary, false, true);

    setColor(g, theme_.panelBorder);
    g.drawRect(kitui::draw::toIntRect(openModalRect_));
}

std::filesystem::path IdeApp::defaultAppearanceConfigPath() const {
    if (const char* drv = std::getenv("SDL_VIDEODRIVER"); drv && std::strcmp(drv, "dummy") == 0) {
        return {};
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "codeblast" / "settings.cfg";
    }
    return {};
}

namespace {

bool isHeadlessTestSession() noexcept {
    const char* drv = std::getenv("SDL_VIDEODRIVER");
    return drv && std::strcmp(drv, "dummy") == 0;
}

std::filesystem::path configRootDir() {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "codeblast";
    }
    return {};
}

std::string workspaceHashHex(const std::filesystem::path& root) {
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(root, ec);
    const std::string key = (ec ? root.lexically_normal() : canon).string();
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setw(16) << std::setfill('0') << h;
    return oss.str();
}

} // namespace

std::optional<std::filesystem::path> IdeApp::loadLastWorkspacePath() {
    if (isHeadlessTestSession()) return std::nullopt;
    const auto dir = configRootDir();
    if (dir.empty()) return std::nullopt;
    std::ifstream in(dir / "last_workspace.cfg");
    if (!in) return std::nullopt;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("workspace=", 0) == 0) {
            const std::filesystem::path p(line.substr(10));
            std::error_code ec;
            if (!p.empty() && std::filesystem::is_directory(p, ec)) {
                return p;
            }
        }
    }
    return std::nullopt;
}

bool IdeApp::saveSession(const std::filesystem::path& path) const {
    if (path.empty()) return false;
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;

    out << "workspace=" << project_.root().string() << "\n";
    out << "view_mode=" << (mainViewMode_ == MainViewMode::Code ? "code" : "arch") << "\n";
    out << "flatten=" << (project_.flattenPackages() ? "1" : "0") << "\n";

    std::size_t savedActiveIdx = 0;
    std::size_t savedCount = 0;
    std::vector<std::string> tabLines;
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        if (!t || t->kind != TabKind::Code || t->filePath.empty()) continue;
        if (i == activeTabIndex_) savedActiveIdx = savedCount;
        const auto pos = t->editor.cursor();
        tabLines.push_back(
            "tab=" + std::to_string(pos.line) + "|" + std::to_string(pos.col) + "|" + t->filePath.string()
        );
        ++savedCount;
    }
    out << "active_tab=" << savedActiveIdx << "\n";
    for (const auto& tl : tabLines) {
        out << tl << "\n";
    }
    return out.good();
}

bool IdeApp::loadSession(const std::filesystem::path& path) {
    if (path.empty()) return false;
    std::ifstream in(path);
    if (!in) return false;

    struct SavedTab {
        std::filesystem::path filePath;
        std::size_t line { 0 };
        std::size_t col { 0 };
    };
    std::vector<SavedTab> savedTabs;
    std::size_t savedActiveIdx = 0;
    std::optional<MainViewMode> savedMode;
    std::optional<bool> savedFlatten;

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        if (key == "view_mode") {
            if (val == "code") savedMode = MainViewMode::Code;
            else if (val == "arch") savedMode = MainViewMode::Architecture;
        } else if (key == "flatten") {
            savedFlatten = (val == "1" || val == "true");
        } else if (key == "active_tab") {
            try { savedActiveIdx = static_cast<std::size_t>(std::stoull(val)); } catch (...) {}
        } else if (key == "tab") {
            const auto p1 = val.find('|');
            const auto p2 = (p1 != std::string::npos) ? val.find('|', p1 + 1) : std::string::npos;
            if (p1 != std::string::npos && p2 != std::string::npos) {
                SavedTab st;
                try {
                    st.line = static_cast<std::size_t>(std::stoull(val.substr(0, p1)));
                    st.col = static_cast<std::size_t>(std::stoull(val.substr(p1 + 1, p2 - p1 - 1)));
                } catch (...) {}
                st.filePath = std::filesystem::path(val.substr(p2 + 1));
                savedTabs.push_back(std::move(st));
            }
        }
    }

    if (savedFlatten.has_value()) {
        project_.setFlattenPackages(*savedFlatten);
        refreshProjectTree(/*refreshGit=*/false);
    }

    std::error_code ec;
    for (const auto& st : savedTabs) {
        if (st.filePath.empty() || !std::filesystem::is_regular_file(st.filePath, ec)) continue;
        if (openFile(st.filePath)) {
            if (auto* tab = activeTab()) {
                tab->editor.goToLine(st.line + 1);
                tab->editor.setCursor({ st.line, st.col });
            }
        }
    }

    if (!tabs_.empty()) {
        activeTabIndex_ = std::min(savedActiveIdx, tabs_.size() - 1);
        refreshOutlineTree();
        refreshActiveTabDiagnostics();
    }

    if (savedMode.has_value()) {
        if (*savedMode == MainViewMode::Code && !tabs_.empty()) {
            mainViewMode_ = MainViewMode::Code;
        } else if (*savedMode == MainViewMode::Architecture) {
            mainViewMode_ = MainViewMode::Architecture;
        }
    }
    return true;
}

void IdeApp::saveCurrentWorkspaceSession() const {
    if (isHeadlessTestSession()) return;
    const auto dir = configRootDir();
    if (dir.empty() || project_.root().empty()) return;

    std::error_code ec;
    std::filesystem::create_directories(dir / "sessions", ec);
    {
        std::ofstream lastOut(dir / "last_workspace.cfg", std::ios::trunc);
        if (lastOut) {
            lastOut << "workspace=" << project_.root().string() << "\n";
        }
    }
    saveSession(dir / "sessions" / (workspaceHashHex(project_.root()) + ".cfg"));
}

void IdeApp::restoreCurrentWorkspaceSession() {
    if (isHeadlessTestSession()) return;
    const auto dir = configRootDir();
    if (dir.empty() || project_.root().empty()) return;
    loadSession(dir / "sessions" / (workspaceHashHex(project_.root()) + ".cfg"));
}

void IdeApp::openSettingsModal() {
    openModalOpen_ = false;
    contextMenuOpen_ = false;
    fixPromptModalOpen_ = false;
    settingsModalOpen_ = true;
    terminalFocused_ = false;
    settingsPrefixInput_.cancelEditing();
}

void IdeApp::closeSettingsModal() {
    if (settingsPrefixInput_.isEditing()) {
        AppearanceSettings next = appearance_;
        next.fixPromptPrefix = settingsPrefixInput_.text();
        settingsPrefixInput_.cancelEditing();
        applyAppearanceSettings(next, /*persist=*/true);
    }
    settingsModalOpen_ = false;
}

void IdeApp::applyAppearanceSettings(const AppearanceSettings& settings, bool persist) {
    appearance_.themePreset = settings.themePreset;
    appearance_.customThemeFile = settings.customThemeFile;
    appearance_.codeFontPx = std::clamp(std::round(settings.codeFontPx), 10.0f, 24.0f);
    appearance_.uiFontPx = std::clamp(std::round(settings.uiFontPx), 10.0f, 18.0f);
    appearance_.lineHeightMultiplier = std::clamp(std::round(settings.lineHeightMultiplier * 20.0f) / 20.0f, 1.00f, 2.00f);
    appearance_.fixPromptPrefix = settings.fixPromptPrefix.empty()
        ? std::string(FixPromptBuilder::kDefaultPrefix)
        : settings.fixPromptPrefix;
    appearance_.leftPanelWidth = std::clamp(settings.leftPanelWidth, 180.0f, 1100.0f);
    appearance_.rightPanelWidth = std::clamp(settings.rightPanelWidth, 180.0f, 1100.0f);
    appearance_.bottomPanelHeight = std::clamp(settings.bottomPanelHeight, 130.0f, 760.0f);
    appearance_.leftPanelOpen = settings.leftPanelOpen;
    appearance_.flattenPackages = settings.flattenPackages;
    appearance_.hiddenViews = settings.hiddenViews;
    appearance_.movieLinesPerSec = std::clamp(std::round(settings.movieLinesPerSec), 1.0f, 30.0f);
    appearance_.movieMinFileSec = std::clamp(std::round(settings.movieMinFileSec * 2.0f) / 2.0f, 0.5f, 10.0f);
    appearance_.movieAnimateEdits = settings.movieAnimateEdits;

    if (liveChanges_) {
        liveChanges_->setMovieConfig(
            appearance_.movieLinesPerSec,
            appearance_.movieMinFileSec,
            appearance_.movieAnimateEdits
        );
    }

    dock_.setLeftWidth(appearance_.leftPanelWidth);
    dock_.setRightWidth(appearance_.rightPanelWidth);
    dock_.setBottomHeight(appearance_.bottomPanelHeight);
    if (appearance_.leftPanelOpen) {
        if (!dock_.isSideOpen(kitui::DockSide::Left)) dock_.openPanel("panel/project");
    } else {
        dock_.closeSide(kitui::DockSide::Left);
    }
    project_.setFlattenPackages(appearance_.flattenPackages);
    for (const auto& p : dock_.panels()) {
        const bool shouldHide = std::find(appearance_.hiddenViews.begin(), appearance_.hiddenViews.end(), p.id) != appearance_.hiddenViews.end();
        dock_.setPanelHidden(p.id, shouldHide);
    }
    (void)dock_.consumeVisibilityChanged();

    bool appliedCustom = false;
    if (!appearance_.customThemeFile.empty()) {
        if (const auto loadedDoc = CustomThemeDocument::loadFromFile(appearance_.customThemeFile)) {
            activeCustomTheme_ = *loadedDoc;
            theme_ = loadedDoc->ideTheme;
            theme_.isLight = loadedDoc->isLight;
            theme_.syntax = loadedDoc->paletteForLanguage("cpp");
            appliedCustom = true;
        } else {
            appearance_.customThemeFile.clear();
        }
    }
    if (!appliedCustom) {
        activeCustomTheme_.reset();
        theme_ = kitui::Theme::forPreset(appearance_.themePreset, kitui::DeviceFormFactor::Desktop);
    }
    syncKitfsTheme();

    auto& tr = kitui::TextRenderer::instance();
    tr.setBaseCodeFontPx(appearance_.codeFontPx);
    tr.setBaseUiFontPx(appearance_.uiFontPx);
    tr.setLineHeightMultiplier(appearance_.lineHeightMultiplier);

    // Keep live snippet preview text synchronized with active appearance values
    {
        std::ostringstream snip;
        snip << "// Live Appearance Preview\n"
             << "#include <string>\n\n"
             << "struct ThemePreview {\n"
             << "    std::string theme = \"" << kitui::Theme::presetName(appearance_.themePreset) << "\";\n"
             << "    int codeFontPx = " << static_cast<int>(std::lround(appearance_.codeFontPx)) << ";\n"
             << "    double lineHeight = " << std::fixed << std::setprecision(2) << appearance_.lineHeightMultiplier << ";\n"
             << "    void apply(bool lightMode) const {\n"
             << "        if (lightMode) { /* crisp white view */ }\n"
             << "    }\n"
             << "};\n";
        previewEditor_.setText(snip.str());
        previewEditor_.setCursor({ 4, 4 });
        previewEditor_.markSaved();
    }

    if (persist) {
        if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
            saveAppearanceSettings(cfgPath);
        }
    }
}

bool IdeApp::saveAppearanceSettings(const std::filesystem::path& path) const {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;
    out << "# CodeBlast Settings\n";
    out << "# Edit this file directly or via File -> Settings...\n\n";
    out << "# Theme (built-in preset: dark, light, midnight, paper_light, carbon)\n";
    out << "theme=" << kitui::Theme::presetKey(appearance_.themePreset) << "\n";
    out << "custom_theme_file=" << appearance_.customThemeFile << "\n\n";
    out << "# Typography\n";
    out << "code_font_px=" << static_cast<int>(std::lround(appearance_.codeFontPx)) << "\n";
    out << "ui_font_px=" << static_cast<int>(std::lround(appearance_.uiFontPx)) << "\n";
    out << std::fixed << std::setprecision(2) << "line_height=" << appearance_.lineHeightMultiplier << "\n\n";
    out << "# AI Fix Prompt\n";
    std::string cleanPrefix = appearance_.fixPromptPrefix;
    std::replace(cleanPrefix.begin(), cleanPrefix.end(), '\n', ' ');
    std::replace(cleanPrefix.begin(), cleanPrefix.end(), '\r', ' ');
    out << "fix_prompt_prefix=" << cleanPrefix << "\n\n";
    out << "# Layout & Panels\n";
    out << "dock_left_w=" << static_cast<int>(std::lround(appearance_.leftPanelWidth)) << "\n";
    out << "dock_right_w=" << static_cast<int>(std::lround(appearance_.rightPanelWidth)) << "\n";
    out << "dock_bottom_h=" << static_cast<int>(std::lround(appearance_.bottomPanelHeight)) << "\n";
    out << "dock_left_open=" << (appearance_.leftPanelOpen ? "1" : "0") << "\n";
    out << "flatten_packages=" << (appearance_.flattenPackages ? "1" : "0") << "\n";
    out << "hidden_views=";
    for (std::size_t i = 0; i < appearance_.hiddenViews.size(); ++i) {
        if (i > 0) out << ",";
        out << appearance_.hiddenViews[i];
    }
    out << "\n\n";
    out << "# Live Changes Movie / Replay\n";
    out << "movie_lines_per_sec=" << static_cast<int>(std::lround(appearance_.movieLinesPerSec)) << "\n";
    out << std::fixed << std::setprecision(1) << "movie_min_file_sec=" << appearance_.movieMinFileSec << "\n";
    out << "movie_animate_edits=" << (appearance_.movieAnimateEdits ? "1" : "0") << "\n";
    return out.good();
}

bool IdeApp::loadAppearanceSettings(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return false;
    AppearanceSettings loaded = appearance_;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        if (key == "theme") {
            if (const auto p = kitui::Theme::presetFromKey(val)) {
                loaded.themePreset = *p;
            }
        } else if (key == "custom_theme_file") {
            loaded.customThemeFile = val;
        } else if (key == "code_font_px") {
            try { loaded.codeFontPx = std::stof(val); } catch (...) {}
        } else if (key == "ui_font_px") {
            try { loaded.uiFontPx = std::stof(val); } catch (...) {}
        } else if (key == "line_height") {
            try { loaded.lineHeightMultiplier = std::stof(val); } catch (...) {}
        } else if (key == "fix_prompt_prefix") {
            if (!val.empty()) loaded.fixPromptPrefix = val;
        } else if (key == "dock_left_w") {
            try { loaded.leftPanelWidth = std::stof(val); } catch (...) {}
        } else if (key == "dock_right_w") {
            try { loaded.rightPanelWidth = std::stof(val); } catch (...) {}
        } else if (key == "dock_bottom_h") {
            try { loaded.bottomPanelHeight = std::stof(val); } catch (...) {}
        } else if (key == "dock_left_open") {
            loaded.leftPanelOpen = (val != "0" && val != "false");
        } else if (key == "flatten_packages") {
            loaded.flattenPackages = (val == "1" || val == "true");
        } else if (key == "hidden_views") {
            loaded.hiddenViews.clear();
            std::size_t p = 0;
            while (p < val.size()) {
                const auto c = val.find(',', p);
                const std::string item = (c == std::string::npos) ? val.substr(p) : val.substr(p, c - p);
                if (!item.empty()) loaded.hiddenViews.push_back(item);
                if (c == std::string::npos) break;
                p = c + 1;
            }
        } else if (key == "movie_lines_per_sec") {
            try { loaded.movieLinesPerSec = std::stof(val); } catch (...) {}
        } else if (key == "movie_min_file_sec") {
            try { loaded.movieMinFileSec = std::stof(val); } catch (...) {}
        } else if (key == "movie_animate_edits") {
            loaded.movieAnimateEdits = (val != "0" && val != "false");
        }
    }
    applyAppearanceSettings(loaded, /*persist=*/false);
    return true;
}

bool IdeApp::handleSettingsModal(const kit2d::EventFrame& frame) {
    if (!settingsModalOpen_) return false;

    const float hotkeysMaxScroll = 520.0f;
    settingsHotkeysScrollY_.step(hotkeysMaxScroll);

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->key == kit2d::Key::ControlLeft || k->key == kit2d::Key::ControlRight) {
                ctrlHeld_ = k->pressed;
                continue;
            }
            if (k->key == kit2d::Key::SuperLeft || k->key == kit2d::Key::SuperRight) {
                superHeld_ = k->pressed;
                continue;
            }
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                closeSettingsModal();
                return true;
            }
            if (settingsCategory_ == SettingsCategory::Appearance && settingsPrefixInput_.isEditing()) {
                if ((ctrlHeld_ || superHeld_) && (k->key == kit2d::Key::V || k->text == 'v' || k->text == 'V')) {
                    for (char c : readTextFromClipboard()) {
                        if (c >= 32 && c <= 126) settingsPrefixInput_.insertChar(c);
                    }
                    return true;
                }
                if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                    AppearanceSettings next = appearance_;
                    next.fixPromptPrefix = settingsPrefixInput_.text();
                    settingsPrefixInput_.cancelEditing();
                    applyAppearanceSettings(next, /*persist=*/true);
                    statusMessage_ = "Updated AI Fix Prompt prefix";
                    return true;
                }
                if (k->key == kit2d::Key::Backspace) { settingsPrefixInput_.backspace(); return true; }
                if (k->text >= 32 && k->text <= 126) { settingsPrefixInput_.insertChar(k->text); return true; }
            }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (settingsCategory_ == SettingsCategory::Hotkeys && settingsModalRect_.contains(ptr->x, ptr->y)) {
                if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
                    settingsHotkeysScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 26.0f);
                }
            }
            if (!ptr->leftClick) continue;

            // Category sidebar clicks
            for (const auto& cat : settingsCategoryRects_) {
                if (!cat.rect.contains(ptr->x, ptr->y)) continue;
                if (settingsPrefixInput_.isEditing()) {
                    AppearanceSettings next = appearance_;
                    next.fixPromptPrefix = settingsPrefixInput_.text();
                    settingsPrefixInput_.cancelEditing();
                    applyAppearanceSettings(next, /*persist=*/true);
                }
                if (cat.id == "cat/appearance") {
                    settingsCategory_ = SettingsCategory::Appearance;
                } else if (cat.id == "cat/live_movie") {
                    settingsCategory_ = SettingsCategory::LiveMovie;
                } else if (cat.id == "cat/hotkeys") {
                    settingsCategory_ = SettingsCategory::Hotkeys;
                    settingsHotkeysScrollY_.jumpTo(0.0f);
                }
                return true;
            }

            if (settingsCategory_ == SettingsCategory::Appearance && settingsPrefixRect_.contains(ptr->x, ptr->y)) {
                if (!settingsPrefixInput_.isEditing()) {
                    settingsPrefixInput_.beginEditing("prefix", appearance_.fixPromptPrefix);
                }
                return true;
            } else if (settingsPrefixInput_.isEditing()) {
                AppearanceSettings next = appearance_;
                next.fixPromptPrefix = settingsPrefixInput_.text();
                settingsPrefixInput_.cancelEditing();
                applyAppearanceSettings(next, /*persist=*/true);
            }

            if (settingsCloseBtnRect_.contains(ptr->x, ptr->y) || !settingsModalRect_.contains(ptr->x, ptr->y)) {
                closeSettingsModal();
                return true;
            }
            if (settingsCategory_ == SettingsCategory::Appearance && settingsResetBtnRect_.contains(ptr->x, ptr->y)) {
                kitui::TextRenderer::instance().resetZoom();
                settingsPrefixInput_.cancelEditing();
                applyAppearanceSettings(AppearanceSettings {}, /*persist=*/true);
                statusMessage_ = "Appearance reset to defaults";
                return true;
            }
            if (settingsCategory_ == SettingsCategory::LiveMovie && settingsResetBtnRect_.contains(ptr->x, ptr->y)) {
                AppearanceSettings next = appearance_;
                next.movieLinesPerSec = 5.0f;
                next.movieMinFileSec = 2.0f;
                next.movieAnimateEdits = true;
                applyAppearanceSettings(next, /*persist=*/true);
                statusMessage_ = "Live Movie settings reset to defaults (5 lines/sec, min 2.0s)";
                return true;
            }
            if (settingsCategory_ == SettingsCategory::LiveMovie) {
                for (const auto& act : settingsActionRects_) {
                    if (!act.rect.contains(ptr->x, ptr->y)) continue;
                    AppearanceSettings next = appearance_;
                    if (act.id == "movie/lps_dec") next.movieLinesPerSec -= 1.0f;
                    else if (act.id == "movie/lps_inc") next.movieLinesPerSec += 1.0f;
                    else if (act.id == "movie/lps_3") next.movieLinesPerSec = 3.0f;
                    else if (act.id == "movie/lps_5") next.movieLinesPerSec = 5.0f;
                    else if (act.id == "movie/lps_8") next.movieLinesPerSec = 8.0f;
                    else if (act.id == "movie/lps_12") next.movieLinesPerSec = 12.0f;
                    else if (act.id == "movie/lps_20") next.movieLinesPerSec = 20.0f;
                    else if (act.id == "movie/min_dec") next.movieMinFileSec -= 0.5f;
                    else if (act.id == "movie/min_inc") next.movieMinFileSec += 0.5f;
                    else if (act.id == "movie/min_1") next.movieMinFileSec = 1.0f;
                    else if (act.id == "movie/min_2") next.movieMinFileSec = 2.0f;
                    else if (act.id == "movie/min_3") next.movieMinFileSec = 3.0f;
                    else if (act.id == "movie/min_5") next.movieMinFileSec = 5.0f;
                    else if (act.id == "movie/anim_toggle") next.movieAnimateEdits = !next.movieAnimateEdits;

                    applyAppearanceSettings(next, /*persist=*/true);
                    std::ostringstream oss;
                    oss << "Live Movie: " << static_cast<int>(std::lround(appearance_.movieLinesPerSec))
                        << " lines/sec  |  Min " << std::fixed << std::setprecision(1) << appearance_.movieMinFileSec
                        << "s/file  |  Animate " << (appearance_.movieAnimateEdits ? "ON" : "OFF");
                    statusMessage_ = oss.str();
                    return true;
                }
            }
            if (settingsCategory_ == SettingsCategory::Appearance) {
                for (const auto& act : settingsActionRects_) {
                    if (!act.rect.contains(ptr->x, ptr->y)) continue;
                    AppearanceSettings next = appearance_;
                    if (act.id == "theme/dark") { next.themePreset = kitui::ThemePreset::Dark; next.customThemeFile.clear(); }
                    else if (act.id == "theme/light") { next.themePreset = kitui::ThemePreset::Light; next.customThemeFile.clear(); }
                    else if (act.id == "theme/midnight") { next.themePreset = kitui::ThemePreset::Midnight; next.customThemeFile.clear(); }
                    else if (act.id == "theme/paper_light") { next.themePreset = kitui::ThemePreset::PaperLight; next.customThemeFile.clear(); }
                    else if (act.id == "theme/carbon") { next.themePreset = kitui::ThemePreset::Carbon; next.customThemeFile.clear(); }
                    else if (act.id == "theme/open_editor") {
                        closeSettingsModal();
                        openThemeEditorTab();
                        return true;
                    }
                    else if (act.id == "code_font/dec") next.codeFontPx -= 1.0f;
                    else if (act.id == "code_font/inc") next.codeFontPx += 1.0f;
                    else if (act.id == "code_font/12") next.codeFontPx = 12.0f;
                    else if (act.id == "code_font/14") next.codeFontPx = 14.0f;
                    else if (act.id == "code_font/16") next.codeFontPx = 16.0f;
                    else if (act.id == "code_font/18") next.codeFontPx = 18.0f;
                    else if (act.id == "ui_font/dec") next.uiFontPx -= 1.0f;
                    else if (act.id == "ui_font/inc") next.uiFontPx += 1.0f;
                    else if (act.id == "ui_font/11") next.uiFontPx = 11.0f;
                    else if (act.id == "ui_font/12") next.uiFontPx = 12.0f;
                    else if (act.id == "ui_font/14") next.uiFontPx = 14.0f;
                    else if (act.id == "lh/dec") next.lineHeightMultiplier -= 0.05f;
                    else if (act.id == "lh/inc") next.lineHeightMultiplier += 0.05f;
                    else if (act.id == "lh/1.0") next.lineHeightMultiplier = 1.00f;
                    else if (act.id == "lh/1.2") next.lineHeightMultiplier = 1.20f;
                    else if (act.id == "lh/1.4") next.lineHeightMultiplier = 1.40f;
                    else if (act.id == "lh/1.6") next.lineHeightMultiplier = 1.60f;

                    applyAppearanceSettings(next, /*persist=*/true);
                    std::ostringstream oss;
                    oss << "Appearance: " << kitui::Theme::presetName(appearance_.themePreset)
                        << "  |  Code " << static_cast<int>(std::lround(appearance_.codeFontPx)) << "px"
                        << "  |  Line " << std::fixed << std::setprecision(2) << appearance_.lineHeightMultiplier << "x";
                    statusMessage_ = oss.str();
                    return true;
                }
            }
        }
    }
    return true;
}

void IdeApp::renderSettingsModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!settingsModalOpen_) return;
    settingsActionRects_.clear();
    settingsCategoryRects_.clear();

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(900.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = std::min(620.0f, static_cast<float>(logicalH) - 48.0f);
    settingsModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW,
        dlgH
    };

    kitui::draw::drawElevation(g, theme_, settingsModalRect_, 8.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(settingsModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(settingsModalRect_));

    // Left Category Sidebar
    const float sideW = 166.0f;
    const kitui::RectF sidebar { settingsModalRect_.x, settingsModalRect_.y, sideW, dlgH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(sidebar));
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ sidebar.right() - 1.0f, sidebar.y, 1.0f, sidebar.h }));

    auto& tr = kitui::TextRenderer::instance();
    const float uiPx = tr.uiFontPx();
    const float smPx = tr.smallFontPx();

    tr.drawTextFitted(g, "Settings", sidebar.x + 16.0f, sidebar.y + 16.0f, sideW - 24.0f, uiPx + 2.0f, theme_.textPrimary);

    struct CatDef { SettingsCategory cat; const char* id; const char* label; };
    static constexpr CatDef kCats[] = {
        { SettingsCategory::Appearance, "cat/appearance", "Appearance" },
        { SettingsCategory::LiveMovie,  "cat/live_movie", "Live Movie" },
        { SettingsCategory::Hotkeys,    "cat/hotkeys",    "Hotkeys" },
    };

    float catY = sidebar.y + 52.0f;
    for (const auto& c : kCats) {
        const kitui::RectF cr { sidebar.x + 8.0f, catY, sideW - 16.0f, 32.0f };
        settingsCategoryRects_.push_back({ c.id, cr });
        const bool active = (settingsCategory_ == c.cat);
        if (active) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(cr));
            setColor(g, theme_.accent);
            g.fillRect(kitui::draw::toIntRect({ cr.x, cr.y + 5.0f, 3.0f, cr.h - 10.0f }));
        }
        kitui::draw::drawRipple(g, theme_, cr);
        tr.drawTextFitted(
            g, c.label, cr.x + 14.0f, cr.y + (cr.h - tr.lineHeight(uiPx)) * 0.5f,
            cr.w - 20.0f, uiPx, active ? theme_.textPrimary : theme_.textSecondary
        );
        catY += 36.0f;
    }

    // Right Content Pane
    const float pad = 20.0f;
    const float contentX = sidebar.right() + pad;
    const float innerW = dlgW - sideW - pad * 2.0f;
    const float footerH = 54.0f;
    float y = settingsModalRect_.y + 16.0f;

    if (settingsCategory_ == SettingsCategory::Appearance) {
        kitui::draw::drawTextFitted(
            g, "Appearance",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW), 2, theme_.textPrimary
        );
        y += 28.0f;

        // 1. IDE Theme Presets + Visual Theme Editor launcher
        kitui::draw::drawTextFitted(
            g, "IDE Theme",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW - 144.0f), 1, theme_.accent
        );
        const kitui::RectF openEditorBtn { contentX + innerW - 134.0f, y - 5.0f, 134.0f, 22.0f };
        settingsActionRects_.push_back({ "theme/open_editor", openEditorBtn });
        kitui::draw::drawButton(g, theme_, openEditorBtn, "Theme Editor...", kitui::ButtonVariant::Secondary, false, true);
        y += 22.0f;

        struct ThemeOpt {
            kitui::ThemePreset preset;
            const char* id;
            const char* label;
        };
        static constexpr ThemeOpt kThemes[] = {
            { kitui::ThemePreset::Dark,       "theme/dark",        "Dark" },
            { kitui::ThemePreset::Carbon,     "theme/carbon",      "Carbon" },
            { kitui::ThemePreset::Midnight,   "theme/midnight",    "Midnight" },
            { kitui::ThemePreset::Light,      "theme/light",       "White (Light)" },
            { kitui::ThemePreset::PaperLight, "theme/paper_light", "Paper Light" },
        };

        const float gap = 8.0f;
        const int themeCount = static_cast<int>(std::size(kThemes));
        const float cardW = (innerW - gap * static_cast<float>(themeCount - 1)) / static_cast<float>(themeCount);
        const float cardH = 52.0f;
        for (int i = 0; i < themeCount; ++i) {
            const auto& opt = kThemes[i];
            const kitui::RectF r {
                contentX + static_cast<float>(i) * (cardW + gap),
                y, cardW, cardH
            };
            settingsActionRects_.push_back({ opt.id, r });

            const bool active = (appearance_.themePreset == opt.preset);
            const kitui::Theme previewTheme = kitui::Theme::forPreset(opt.preset);

            setColor(g, active ? theme_.surfaceSelected : theme_.surface);
            g.fillRect(kitui::draw::toIntRect(r));
            kitui::draw::drawRipple(g, theme_, r);
            setColor(g, active ? theme_.focusRing : theme_.border);
            g.drawRect(kitui::draw::toIntRect(r));
            if (active) {
                g.drawRect(kitui::draw::toIntRect({ r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, r.h - 2.0f }));
            }

            const float swY = r.y + 8.0f;
            const float swW = 20.0f;
            const float swH = 12.0f;
            setColor(g, previewTheme.background);
            g.fillRect(kitui::draw::toIntRect({ r.x + 10.0f, swY, swW, swH }));
            setColor(g, previewTheme.surface);
            g.fillRect(kitui::draw::toIntRect({ r.x + 32.0f, swY, swW, swH }));
            setColor(g, previewTheme.accent);
            g.fillRect(kitui::draw::toIntRect({ r.x + 54.0f, swY, swW, swH }));
            setColor(g, theme_.border);
            g.drawRect(kitui::draw::toIntRect({ r.x + 10.0f, swY, 64.0f, swH }));

            kitui::draw::drawTextFitted(
                g, opt.label,
                static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 28,
                static_cast<int>(r.w) - 16, 1, active ? theme_.textPrimary : theme_.textSecondary
            );
        }
        y += cardH + 16.0f;

        // 2. Typography Controls
        kitui::draw::drawTextFitted(
            g, "Typography",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW), 1, theme_.accent
        );
        y += 22.0f;

        auto drawStepperRow = [&](const std::string& label,
                                  const std::string& valueText,
                                  const std::string& decId,
                                  const std::string& incId,
                                  const std::vector<std::pair<std::string, std::string>>& presets,
                                  const std::string& activePresetId) {
            const float rowH = 32.0f;
            const float lx = contentX;
            kitui::draw::drawTextFitted(g, label, static_cast<int>(lx), static_cast<int>(y) + 8, 160, 1, theme_.textPrimary);

            const kitui::RectF decR { lx + 166.0f, y, 30.0f, rowH };
            const kitui::RectF valR { decR.right() + 6.0f, y, 68.0f, rowH };
            const kitui::RectF incR { valR.right() + 6.0f, y, 30.0f, rowH };
            settingsActionRects_.push_back({ decId, decR });
            settingsActionRects_.push_back({ incId, incR });

            kitui::draw::drawButton(g, theme_, decR, "-", kitui::ButtonVariant::Secondary, false, true);
            setColor(g, theme_.surface);
            g.fillRect(kitui::draw::toIntRect(valR));
            setColor(g, theme_.border);
            g.drawRect(kitui::draw::toIntRect(valR));
            kitui::draw::drawTextFitted(g, valueText, static_cast<int>(valR.x) + 10, static_cast<int>(valR.y) + 8, static_cast<int>(valR.w) - 14, 1, theme_.textPrimary);
            kitui::draw::drawButton(g, theme_, incR, "+", kitui::ButtonVariant::Secondary, false, true);

            float px = incR.right() + 14.0f;
            for (const auto& [pid, plabel] : presets) {
                const kitui::RectF pr { px, y + 2.0f, 48.0f, rowH - 4.0f };
                settingsActionRects_.push_back({ pid, pr });
                const bool isCur = (pid == activePresetId);
                kitui::draw::drawButton(g, theme_, pr, plabel, isCur ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, false, true);
                px += 54.0f;
            }
            y += rowH + 10.0f;
        };

        const int codePxInt = static_cast<int>(std::lround(appearance_.codeFontPx));
        const int uiPxInt = static_cast<int>(std::lround(appearance_.uiFontPx));
        std::ostringstream lhOss;
        lhOss << std::fixed << std::setprecision(2) << appearance_.lineHeightMultiplier << "x";

        std::string activeLhPreset;
        if (std::fabs(appearance_.lineHeightMultiplier - 1.00f) < 0.01f) activeLhPreset = "lh/1.0";
        else if (std::fabs(appearance_.lineHeightMultiplier - 1.20f) < 0.01f) activeLhPreset = "lh/1.2";
        else if (std::fabs(appearance_.lineHeightMultiplier - 1.40f) < 0.01f) activeLhPreset = "lh/1.4";
        else if (std::fabs(appearance_.lineHeightMultiplier - 1.60f) < 0.01f) activeLhPreset = "lh/1.6";

        drawStepperRow(
            "Default Code Font",
            std::to_string(codePxInt) + " px",
            "code_font/dec", "code_font/inc",
            { { "code_font/12", "12" }, { "code_font/14", "14" }, { "code_font/16", "16" }, { "code_font/18", "18" } },
            "code_font/" + std::to_string(codePxInt)
        );
        drawStepperRow(
            "UI Font Size",
            std::to_string(uiPxInt) + " px",
            "ui_font/dec", "ui_font/inc",
            { { "ui_font/11", "11" }, { "ui_font/12", "12" }, { "ui_font/14", "14" } },
            "ui_font/" + std::to_string(uiPxInt)
        );
        drawStepperRow(
            "Line Height",
            lhOss.str(),
            "lh/dec", "lh/inc",
            { { "lh/1.0", "1.0x" }, { "lh/1.2", "1.2x" }, { "lh/1.4", "1.4x" }, { "lh/1.6", "1.6x" } },
            activeLhPreset
        );

        // 3. Configurable AI Fix Prompt Prefix
        y += 2.0f;
        settingsPrefixRect_ = { contentX, y, innerW, 34.0f };
        const std::string prefixDisplay = settingsPrefixInput_.isEditing()
            ? settingsPrefixInput_.text()
            : appearance_.fixPromptPrefix;
        kitui::draw::drawTextField(
            g, theme_, settingsPrefixRect_,
            "AI Fix Prompt Prefix",
            prefixDisplay,
            FixPromptBuilder::kDefaultPrefix,
            settingsPrefixInput_.isEditing(),
            settingsPrefixInput_.isEditing(),
            true
        );
        y = settingsPrefixRect_.bottom() + 10.0f;

        // 4. Live Code Snippet Preview
        kitui::draw::drawTextFitted(
            g, "Live Code Snippet Preview",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW), 1, theme_.accent
        );
        y += 18.0f;

        const float previewH = std::max(88.0f, settingsModalRect_.bottom() - footerH - y);
        const kitui::RectF previewRect { contentX, y, innerW, previewH };
        previewEditor_.render(g, theme_, previewRect, /*hasFocus=*/false);
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(previewRect));

        settingsResetBtnRect_ = { contentX, settingsModalRect_.bottom() - 44.0f, 138.0f, 32.0f };
        kitui::draw::drawButton(g, theme_, settingsResetBtnRect_, "Reset Defaults", kitui::ButtonVariant::Secondary, false, true);
    } else if (settingsCategory_ == SettingsCategory::LiveMovie) {
        settingsPrefixRect_ = {};
        kitui::draw::drawTextFitted(
            g, "Live Changes Movie & Replay",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW), 2, theme_.textPrimary
        );
        y += 32.0f;

        auto drawMovieRow = [&](const char* label, const std::string& valueStr,
                                const char* decId, const char* incId,
                                const std::vector<std::pair<const char*, const char*>>& presets,
                                const std::string& activePresetId) {
            const float rowH = 30.0f;
            tr.drawTextFitted(g, label, contentX, y + (rowH - tr.lineHeight(uiPx)) * 0.5f, 170.0f, uiPx, theme_.textPrimary);

            float rx = contentX + 178.0f;
            const kitui::RectF decR { rx, y + 3.0f, 28.0f, 24.0f };
            settingsActionRects_.push_back({ decId, decR });
            kitui::draw::drawButton(g, theme_, decR, "-", kitui::ButtonVariant::Secondary, false, true);
            rx = decR.right() + 6.0f;

            const kitui::RectF valR { rx, y + 3.0f, 68.0f, 24.0f };
            setColor(g, theme_.surface);
            g.fillRect(kitui::draw::toIntRect(valR));
            setColor(g, theme_.border);
            g.drawRect(kitui::draw::toIntRect(valR));
            const float vw = tr.measureWidth(valueStr, smPx);
            tr.drawTextFitted(g, valueStr, valR.x + (valR.w - vw) * 0.5f, valR.y + (valR.h - tr.lineHeight(smPx)) * 0.5f, valR.w - 6.0f, smPx, theme_.textPrimary);
            rx = valR.right() + 6.0f;

            const kitui::RectF incR { rx, y + 3.0f, 28.0f, 24.0f };
            settingsActionRects_.push_back({ incId, incR });
            kitui::draw::drawButton(g, theme_, incR, "+", kitui::ButtonVariant::Secondary, false, true);
            rx = incR.right() + 14.0f;

            for (const auto& [pid, plbl] : presets) {
                const float pw = std::max(46.0f, tr.measureWidth(plbl, smPx) + 16.0f);
                if (rx + pw > contentX + innerW) break;
                const kitui::RectF pr { rx, y + 3.0f, pw, 24.0f };
                settingsActionRects_.push_back({ pid, pr });
                kitui::draw::drawButton(
                    g, theme_, pr, plbl,
                    activePresetId == pid ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary,
                    false, true
                );
                rx = pr.right() + 6.0f;
            }
            y += rowH + 14.0f;
        };

        const int lpsInt = static_cast<int>(std::lround(appearance_.movieLinesPerSec));
        std::string activeLps;
        if (lpsInt == 3) activeLps = "movie/lps_3";
        else if (lpsInt == 5) activeLps = "movie/lps_5";
        else if (lpsInt == 8) activeLps = "movie/lps_8";
        else if (lpsInt == 12) activeLps = "movie/lps_12";
        else if (lpsInt == 20) activeLps = "movie/lps_20";
        drawMovieRow(
            "Playback Speed", std::to_string(lpsInt) + " l/s",
            "movie/lps_dec", "movie/lps_inc",
            { { "movie/lps_3", "3 l/s" }, { "movie/lps_5", "5 l/s" }, { "movie/lps_8", "8 l/s" },
              { "movie/lps_12", "12 l/s" }, { "movie/lps_20", "20 l/s" } },
            activeLps
        );

        std::ostringstream minOss;
        minOss << std::fixed << std::setprecision(1) << appearance_.movieMinFileSec << "s";
        std::string activeMin;
        if (std::fabs(appearance_.movieMinFileSec - 1.0f) < 0.05f) activeMin = "movie/min_1";
        else if (std::fabs(appearance_.movieMinFileSec - 2.0f) < 0.05f) activeMin = "movie/min_2";
        else if (std::fabs(appearance_.movieMinFileSec - 3.0f) < 0.05f) activeMin = "movie/min_3";
        else if (std::fabs(appearance_.movieMinFileSec - 5.0f) < 0.05f) activeMin = "movie/min_5";
        drawMovieRow(
            "Min Time per File", minOss.str(),
            "movie/min_dec", "movie/min_inc",
            { { "movie/min_1", "1.0s" }, { "movie/min_2", "2.0s" }, { "movie/min_3", "3.0s" }, { "movie/min_5", "5.0s" } },
            activeMin
        );

        // Animate Edits & New Files toggle
        const float rowH = 30.0f;
        tr.drawTextFitted(g, "Animate Diffs & New Files", contentX, y + (rowH - tr.lineHeight(uiPx)) * 0.5f, 174.0f, uiPx, theme_.textPrimary);
        const kitui::RectF animBtn { contentX + 178.0f, y + 3.0f, 88.0f, 24.0f };
        settingsActionRects_.push_back({ "movie/anim_toggle", animBtn });
        kitui::draw::drawButton(
            g, theme_, animBtn,
            appearance_.movieAnimateEdits ? "Enabled" : "Disabled",
            appearance_.movieAnimateEdits ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary,
            false, true
        );
        y += rowH + 14.0f;

        // Short explanation card
        const kitui::RectF infoBox { contentX, y, innerW, 92.0f };
        setColor(g, theme_.surface);
        g.fillRect(kitui::draw::toIntRect(infoBox));
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(infoBox));
        tr.drawTextFitted(g, "How Live Movie Playback Works:", infoBox.x + 12.0f, infoBox.y + 10.0f, infoBox.w - 24.0f, uiPx, theme_.accent);
        tr.drawTextFitted(g, "- Modified files: smoothly scrolls to each change hunk, highlights old code, then swaps in new code.", infoBox.x + 12.0f, infoBox.y + 32.0f, infoBox.w - 24.0f, smPx, theme_.textSecondary);
        tr.drawTextFitted(g, "- New files: reveals added code line by line at your configured lines/sec speed.", infoBox.x + 12.0f, infoBox.y + 52.0f, infoBox.w - 24.0f, smPx, theme_.textSecondary);
        tr.drawTextFitted(g, "- Duration per file scales with changed lines, never shorter than Min Time per File.", infoBox.x + 12.0f, infoBox.y + 72.0f, infoBox.w - 24.0f, smPx, theme_.textSecondary);

        settingsResetBtnRect_ = { contentX, settingsModalRect_.bottom() - 44.0f, 138.0f, 32.0f };
        kitui::draw::drawButton(g, theme_, settingsResetBtnRect_, "Reset Defaults", kitui::ButtonVariant::Secondary, false, true);
    } else {
        // Hotkeys Category
        settingsPrefixRect_ = {};
        settingsResetBtnRect_ = {};
        kitui::draw::drawTextFitted(
            g, "Keyboard Shortcuts (Hotkeys)",
            static_cast<int>(contentX), static_cast<int>(y),
            static_cast<int>(innerW), 2, theme_.textPrimary
        );
        y += 30.0f;

        const kitui::RectF listArea { contentX, y, innerW, std::max(100.0f, settingsModalRect_.bottom() - footerH - y) };
        const kit2d::Rect clip = kitui::draw::toIntRect(listArea);
        g.setClipRect(&clip);

        struct HotkeyRow { const char* group; const char* action; const char* keys; };
        static constexpr HotkeyRow kHotkeys[] = {
            { "File & Window",       nullptr, nullptr },
            { nullptr, "Save Active File",             "Cmd+S / Ctrl+S" },
            { nullptr, "Open Settings",                "Cmd+, / Ctrl+," },
            { nullptr, "Find in File",                 "Cmd+F / Ctrl+F" },
            { nullptr, "Toggle Full Screen (macOS)",   "Ctrl+Cmd+F" },
            { "Editing",             nullptr, nullptr },
            { nullptr, "Cut Selection / Line",         "Cmd+X / Ctrl+X" },
            { nullptr, "Copy Selection / Line",        "Cmd+C / Ctrl+C" },
            { nullptr, "Paste from Clipboard",         "Cmd+V / Ctrl+V" },
            { nullptr, "Undo",                         "Cmd+Z / Ctrl+Z" },
            { nullptr, "Redo",                         "Shift+Cmd+Z / Ctrl+Y" },
            { nullptr, "Duplicate Current Line",       "Cmd+D / Ctrl+D" },
            { nullptr, "Toggle Line Comment",          "Cmd+/ / Ctrl+/" },
            { nullptr, "Indent / Unindent Selection",  "Tab / Shift+Tab" },
            { nullptr, "Delete Word Backward",         "Opt+Backspace / Ctrl+Backspace" },
            { nullptr, "Forward Delete",               "Delete" },
            { "Selection & Navigation", nullptr, nullptr },
            { nullptr, "Select All",                   "Cmd+A / Ctrl+A" },
            { nullptr, "Extend Selection",             "Shift+Arrows / Drag / Shift+Click" },
            { nullptr, "Jump / Select by Word",        "Opt+Left/Right (+Shift)" },
            { nullptr, "Line Start / End",             "Cmd+Left/Right or Home/End" },
            { nullptr, "File Start / End",             "Cmd+Up/Down" },
            { nullptr, "Page Up / Down",               "PageUp / PageDown" },
            { nullptr, "Select Word / Block / String", "Double-Click" },
            { nullptr, "Select Whole Line",            "Triple-Click" },
            { "Code View & Autocomplete", nullptr, nullptr },
            { nullptr, "Trigger Autocomplete",         "Ctrl+Space" },
            { nullptr, "Increase / Decrease Code Font","Cmd+= / Cmd+-" },
            { nullptr, "Reset Code Font Zoom",         "Cmd+0 / Ctrl+0" },
        };

        float ry = listArea.y - settingsHotkeysScrollY_.offset();
        for (const auto& row : kHotkeys) {
            if (row.group) {
                ry += 6.0f;
                if (ry + 24.0f >= listArea.y && ry <= listArea.bottom()) {
                    tr.drawTextFitted(g, row.group, listArea.x + 2.0f, ry + 2.0f, listArea.w - 4.0f, uiPx, theme_.accent);
                    setColor(g, theme_.border);
                    g.fillRect(kitui::draw::toIntRect({ listArea.x, ry + 22.0f, listArea.w, 1.0f }));
                }
                ry += 28.0f;
                continue;
            }
            const float rowH = 26.0f;
            if (ry + rowH >= listArea.y && ry <= listArea.bottom()) {
                const kitui::RectF rr { listArea.x, ry, listArea.w, rowH - 2.0f };
                setColor(g, theme_.surface);
                g.fillRect(kitui::draw::toIntRect(rr));
                const float textY = rr.y + (rr.h - tr.lineHeight(smPx)) * 0.5f;
                tr.drawTextFitted(g, row.action, rr.x + 10.0f, textY, rr.w * 0.52f, smPx, theme_.textPrimary);

                const float kw = std::min(rr.w * 0.44f, tr.measureWidth(row.keys, smPx) + 16.0f);
                const kitui::RectF badge { rr.right() - kw - 8.0f, rr.y + 2.0f, kw, rr.h - 4.0f };
                setColor(g, theme_.badgeBg);
                g.fillRect(kitui::draw::toIntRect(badge));
                setColor(g, theme_.border);
                g.drawRect(kitui::draw::toIntRect(badge));
                tr.drawTextFitted(
                    g, row.keys, badge.x + 8.0f,
                    badge.y + (badge.h - tr.lineHeight(smPx)) * 0.5f,
                    badge.w - 14.0f, smPx, theme_.accent
                );
            }
            ry += rowH;
        }
        g.setClipRect(nullptr);
    }

    settingsCloseBtnRect_ = { settingsModalRect_.right() - pad - 96.0f, settingsModalRect_.bottom() - 44.0f, 96.0f, 32.0f };
    kitui::draw::drawButton(g, theme_, settingsCloseBtnRect_, "Done", kitui::ButtonVariant::Primary, false, true);
}

AiAgentView* IdeApp::findAiAgentView(std::string_view agentId) noexcept {
    for (auto& av : aiAgentViews_) {
        if (av->agentId() == agentId) return av.get();
    }
    return nullptr;
}

bool IdeApp::sendPromptToAiAgent(std::string_view agentId, const std::string& prompt) {
    auto* av = findAiAgentView(agentId);
    if (!av) return false;
    dock_.openPanel(av->panelId());
    terminalFocused_ = false;
    focusedAiPanelId_ = av->panelId();
    av->sendPrompt(prompt);
    statusMessage_ = "Prompt sent to " + av->displayName();
    return true;
}

void IdeApp::openContextMenuForFix(float x, float y, const FixTarget& target, std::vector<std::string> fileLines) {
    pendingFixTarget_ = target;
    pendingFixFileLines_ = std::move(fileLines);
    contextMenuX_ = x;
    contextMenuY_ = y;
    contextMenuOpen_ = true;
}

void IdeApp::openFixPromptForTarget(const FixTarget& target, const std::vector<std::string>& fileLines) {
    pendingFixTarget_ = target;
    pendingFixFileLines_ = fileLines;
    activeFixPrompt_ = FixPromptBuilder::buildCodeFixPrompt(appearance_.fixPromptPrefix, target, fileLines);
    fixPromptViewer_.setLanguage(kitui::CodeLanguage::Markdown);
    fixPromptViewer_.setText(activeFixPrompt_);
    fixPromptViewer_.markSaved();
    contextMenuOpen_ = false;
    settingsModalOpen_ = false;
    openModalOpen_ = false;
    fixPromptModalOpen_ = true;
    fixPromptSendMenuOpen_ = false;
    fixPromptHoveredAgentId_.clear();
    terminalFocused_ = false;
}

void IdeApp::closeFixPromptModal() {
    fixPromptModalOpen_ = false;
    fixPromptSendMenuOpen_ = false;
    fixPromptHoveredAgentId_.clear();
}

void IdeApp::openRemoteModal() {
    openModalOpen_ = false;
    settingsModalOpen_ = false;
    fixPromptModalOpen_ = false;
    contextMenuOpen_ = false;
    remoteModalOpen_ = true;
    terminalFocused_ = false;
    syncRemoteSnapshot();
}

void IdeApp::closeRemoteModal() {
    remoteModalOpen_ = false;
}

void IdeApp::syncRemoteSnapshot() {
    RemoteIdeStateSnapshot snap;
    snap.projectName = project_.root().filename().string();
    const auto& g = archView_.graph();

    std::size_t added = 0, modified = 0, removed = g.removedComponents;
    for (const auto& c : g.components) {
        if (c.diffStatus == DiffStatus::Added) ++added;
        else if (c.diffStatus == DiffStatus::Modified) ++modified;
    }
    snap.diffSummary = "+" + std::to_string(added) + " new  ~" + std::to_string(modified) +
                       " mod  -" + std::to_string(removed) + " del  |  " +
                       std::to_string(g.splitCandidates) + " splits";
    snap.selectedAgentId = remoteSelectedAgentId_;

    for (const auto& av : aiAgentViews_) {
        RemotePromptAgentInfo info;
        info.agentId = av->agentId();
        info.displayName = av->displayName();
        info.badge = av->badge();
        info.usageSummary = av->compactUsageLabel();
        info.lastResponse = av->lastTerminalLine();
        snap.agents.push_back(std::move(info));
    }

    // Prioritize changed & hotspot components first, then remaining components
    for (const auto& c : g.components) {
        std::string badge = c.kindBadge;
        if (c.diffStatus == DiffStatus::Added) badge = "+NEW";
        else if (c.diffStatus == DiffStatus::Modified) badge = "~MOD";
        else if (c.diffStatus == DiffStatus::Removed) badge = "-DEL";
        else if (c.inCycle) badge = "CYCLE";
        else if (c.splitCandidateCount > 0) badge = "SPLIT";

        snap.archItems.push_back({
            c.id,
            c.name,
            std::to_string(c.functions.size()) + " fns  •  " + std::to_string(c.totalLines) + "L",
            badge,
            c.primaryFile.string()
        });
    }

    if (!remoteInspectedFile_.empty()) {
        snap.inspectedFilePath = remoteInspectedFile_;
        snap.inspectedCodeLines = remoteInspectedLines_;
    } else if (const auto* tab = activeTab()) {
        snap.inspectedFilePath = tab->filePath.empty() ? tab->title : tab->filePath.string();
        snap.inspectedCodeLines = tab->editor.lines();
    }

    remoteBridge_.publishSnapshot(std::move(snap));
}

void IdeApp::processRemoteActions() {
    const auto actions = remoteBridge_.drainIncomingActions();
    if (actions.empty()) return;

    auto strVal = [](const kitstate::Value& v) -> std::string {
        if (const auto* s = std::get_if<std::string>(&v)) return *s;
        return {};
    };

    for (const auto& act : actions) {
        const std::string val = strVal(act.value);
        if (act.targetId == "remote/select_agent") {
            if (!val.empty()) {
                remoteSelectedAgentId_ = val;
            }
            statusMessage_ = "Phone selected agent: " + remoteSelectedAgentId_;
        } else if (act.targetId == "remote/send_prompt" && !val.empty()) {
            const std::string target = act.kind.rfind("agent:", 0) == 0
                ? act.kind.substr(6)
                : remoteSelectedAgentId_;
            if (target == "terminal" || !sendPromptToAiAgent(target, val)) {
                dock_.openPanel("panel/terminal");
                terminal().writeInput(val + "\n");
                statusMessage_ = "Phone prompt sent to Terminal";
            }
        } else if (act.targetId == "remote/arch_changes" && !val.empty()) {
            const std::filesystem::path p(val);
            if (const auto content = ProjectModel::readTextFile(p)) {
                remoteInspectedFile_ = p.string();
                remoteInspectedLines_ = splitLinesSimple(*content);
                statusMessage_ = "Phone inspecting: " + p.filename().string();
            }
        } else if (act.targetId == "remote/refresh_arch") {
            refreshArchitecture(/*async=*/false);
        } else if (act.targetId == "remote/build") {
            triggerBuild();
        }
    }
    syncRemoteSnapshot();
}

bool IdeApp::handleRemoteModal(const kit2d::EventFrame& frame) {
    if (!remoteModalOpen_) return false;
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                closeRemoteModal();
                return true;
            }
        }
    }
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (remoteCloseBtnRect_.contains(ptr->x, ptr->y) || !remoteModalRect_.contains(ptr->x, ptr->y)) {
                closeRemoteModal();
                return true;
            }
            if (remoteToggleBtnRect_.contains(ptr->x, ptr->y)) {
                if (remoteBridge_.isRunning()) {
                    remoteBridge_.stop();
                    statusMessage_ = "KitRemote phone server stopped";
                } else {
                    if (remoteBridge_.start("0.0.0.0", 0, /*requireEncryption=*/true)) {
                        syncRemoteSnapshot();
                        statusMessage_ = "KitRemote listening on port " + std::to_string(remoteBridge_.port());
                    } else {
                        statusMessage_ = "Failed to start KitRemote server";
                    }
                }
                return true;
            }
            if (remoteNewPinBtnRect_.contains(ptr->x, ptr->y)) {
                const std::string pin = remoteBridge_.regeneratePairingPin();
                statusMessage_ = "Generated new KitRemote pairing PIN: " + pin;
                return true;
            }
            if (remoteCopyUriBtnRect_.contains(ptr->x, ptr->y)) {
                copyTextToClipboard(remoteBridge_.pairingUri("127.0.0.1"));
                statusMessage_ = "Copied KitRemote pairing URI to clipboard";
                return true;
            }
        }
    }
    return true;
}

void IdeApp::renderRemoteModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!remoteModalOpen_) return;

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(640.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = 340.0f;
    remoteModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW, dlgH
    };

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(remoteModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(remoteModalRect_));

    const float pad = 20.0f;
    float y = remoteModalRect_.y + 18.0f;
    kitui::draw::drawTextFitted(g, "Phone Companion Remote (KitRemote)",
        static_cast<int>(remoteModalRect_.x + pad), static_cast<int>(y),
        static_cast<int>(dlgW - pad * 2.0f), 2, theme_.textPrimary);
    y += 30.0f;

    const bool running = remoteBridge_.isRunning();
    const std::string stLine = running
        ? ("Status: RUNNING (AEAD Encrypted)  |  Port: " + std::to_string(remoteBridge_.port()) +
           "  |  Phones: " + std::to_string(remoteBridge_.clientCount()))
        : "Status: STOPPED  |  Start server to pair with codeblast-mobile";
    kitui::draw::drawTextFitted(g, stLine,
        static_cast<int>(remoteModalRect_.x + pad), static_cast<int>(y),
        static_cast<int>(dlgW - pad * 2.0f), 1, running ? kit2d::Color { 74, 222, 128, 255 } : theme_.textSecondary);
    y += 28.0f;

    // Pairing PIN box
    const kitui::RectF pinBox { remoteModalRect_.x + pad, y, dlgW - pad * 2.0f, 52.0f };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(pinBox));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(pinBox));
    kitui::draw::drawTextFitted(g, "6-Digit SPAKE2 Pairing PIN:",
        static_cast<int>(pinBox.x) + 12, static_cast<int>(pinBox.y) + 8, 260, 1, theme_.textSecondary);
    kitui::draw::drawTextFitted(g, remoteBridge_.pairingPin(),
        static_cast<int>(pinBox.x) + 12, static_cast<int>(pinBox.y) + 26, 200, 2, theme_.accent);
    y = pinBox.bottom() + 14.0f;

    // Pairing URI box
    const kitui::RectF uriBox { remoteModalRect_.x + pad, y, dlgW - pad * 2.0f, 54.0f };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(uriBox));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(uriBox));
    kitui::draw::drawTextFitted(g, "Pairing URI (paste in codeblast-mobile Connect tab):",
        static_cast<int>(uriBox.x) + 12, static_cast<int>(uriBox.y) + 8, static_cast<int>(uriBox.w) - 24, 1, theme_.textSecondary);
    kitui::draw::drawTextFitted(g, running ? remoteBridge_.pairingUri("127.0.0.1") : "(Start server to generate URI)",
        static_cast<int>(uriBox.x) + 12, static_cast<int>(uriBox.y) + 28, static_cast<int>(uriBox.w) - 24, 1, theme_.textPrimary);

    const float by = remoteModalRect_.bottom() - 48.0f;
    remoteToggleBtnRect_ = { remoteModalRect_.x + pad, by, 140.0f, 34.0f };
    remoteNewPinBtnRect_ = { remoteToggleBtnRect_.right() + 10.0f, by, 110.0f, 34.0f };
    remoteCopyUriBtnRect_ = { remoteNewPinBtnRect_.right() + 10.0f, by, 128.0f, 34.0f };
    remoteCloseBtnRect_ = { remoteModalRect_.right() - pad - 92.0f, by, 92.0f, 34.0f };

    kitui::draw::drawButton(g, theme_, remoteToggleBtnRect_, running ? "Stop Server" : "Start Server",
        running ? kitui::ButtonVariant::Danger : kitui::ButtonVariant::Primary, false, true);
    kitui::draw::drawButton(g, theme_, remoteNewPinBtnRect_, "New PIN", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, remoteCopyUriBtnRect_, "Copy URI", kitui::ButtonVariant::Secondary, false, running);
    kitui::draw::drawButton(g, theme_, remoteCloseBtnRect_, "Close", kitui::ButtonVariant::Secondary, false, true);
}

void IdeApp::openAiStatusModal(const std::string& agentId) {
    openModalOpen_ = false;
    settingsModalOpen_ = false;
    fixPromptModalOpen_ = false;
    remoteModalOpen_ = false;
    contextMenuOpen_ = false;
    fileContextMenuOpen_ = false;
    createModalOpen_ = false;
    aiStatusAgentId_ = agentId;
    aiStatusModalOpen_ = true;
    terminalFocused_ = false;
    focusedAiPanelId_.clear();
    if (auto* av = findAiAgentView(agentId)) {
        av->checkCliAvailability();
        av->refreshUsage();
    }
}

void IdeApp::closeAiStatusModal() {
    aiStatusModalOpen_ = false;
}

bool IdeApp::handleAiStatusModal(const kit2d::EventFrame& frame) {
    if (!aiStatusModalOpen_) return false;

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                closeAiStatusModal();
                return true;
            }
        }
    }

    auto* av = findAiAgentView(aiStatusAgentId_);
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (aiStatusCloseBtnRect_.contains(ptr->x, ptr->y) || !aiStatusModalRect_.contains(ptr->x, ptr->y)) {
                closeAiStatusModal();
                return true;
            }
            if (av && aiStatusRefreshBtnRect_.contains(ptr->x, ptr->y)) {
                av->checkCliAvailability();
                av->refreshUsage();
                if (av->isCliAvailable()) {
                    av->restart();
                }
                statusMessage_ = av->displayName() + ": " + av->compactUsageLabel();
                return true;
            }
            if (av && aiStatusOpenTermBtnRect_.contains(ptr->x, ptr->y)) {
                closeAiStatusModal();
                dock_.openPanel(av->panelId());
                terminalFocused_ = false;
                focusedAiPanelId_ = av->panelId();
                return true;
            }
            if (av && !av->isCliAvailable() && av->canAutoInstall() && aiStatusInstallBtnRect_.contains(ptr->x, ptr->y)) {
                closeAiStatusModal();
                dock_.openPanel(av->panelId());
                terminalFocused_ = false;
                focusedAiPanelId_ = av->panelId();
                av->installCli();
                return true;
            }
        }
    }
    return true;
}

void IdeApp::renderAiStatusModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!aiStatusModalOpen_) return;
    auto* av = findAiAgentView(aiStatusAgentId_);
    if (!av) {
        aiStatusModalOpen_ = false;
        return;
    }

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(560.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = 310.0f;
    aiStatusModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW, dlgH
    };

    kitui::draw::drawElevation(g, theme_, aiStatusModalRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(aiStatusModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(aiStatusModalRect_));

    auto& tr = kitui::TextRenderer::instance();
    const float titlePx = tr.uiFontPx() + 2.0f;
    const float bodyPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(bodyPx);
    const float pad = 20.0f;
    float y = aiStatusModalRect_.y + 18.0f;

    // Accent bar + title
    setColor(g, av->accentColor());
    g.fillRect(kitui::draw::toIntRect({ aiStatusModalRect_.x + pad, y + 2.0f, 4.0f, tr.lineHeight(titlePx) - 2.0f }));
    tr.drawTextFitted(
        g, av->displayName() + " Status & Usage",
        aiStatusModalRect_.x + pad + 12.0f, y, dlgW - pad * 2.0f - 12.0f, titlePx, theme_.textPrimary
    );
    y += tr.lineHeight(titlePx) + 14.0f;

    // CLI & Session status card
    const kitui::RectF infoBox { aiStatusModalRect_.x + pad, y, dlgW - pad * 2.0f, 62.0f };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(infoBox));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(infoBox));

    const bool installed = av->isCliAvailable();
    const std::string cliLine = installed
        ? ("CLI: Installed (" + av->cliCommand() + ")")
        : ("CLI: Not Installed (" + av->cliCommand() + " not found on PATH)");
    tr.drawTextFitted(
        g, cliLine, infoBox.x + 12.0f, infoBox.y + 10.0f, infoBox.w - 24.0f, bodyPx,
        installed ? kit2d::Color { 74, 222, 128, 255 } : kit2d::Color { 251, 191, 36, 255 }
    );

    const std::string sessLine = std::string("Terminal Session: ") + (av->isRunning() ? "Running" : "Idle / Not Started");
    tr.drawTextFitted(
        g, sessLine, infoBox.x + 12.0f, infoBox.y + 14.0f + lineH + 4.0f, infoBox.w - 24.0f, bodyPx, theme_.textSecondary
    );
    y = infoBox.bottom() + 14.0f;

    // Usage / Quota card
    const auto usage = av->usageSnapshot();
    const kitui::RectF usageBox { aiStatusModalRect_.x + pad, y, dlgW - pad * 2.0f, 96.0f };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(usageBox));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(usageBox));

    const std::string planStr = "Plan: " + (usage.planLabel.empty() ? av->displayName() : usage.planLabel);
    tr.drawTextFitted(g, planStr, usageBox.x + 12.0f, usageBox.y + 10.0f, usageBox.w - 24.0f, bodyPx, theme_.textPrimary);

    if (usage.hasQuota && usage.creditsLimit > 0.0) {
        const double frac = usage.usedFraction();
        const int pctLeft = static_cast<int>(std::lround((1.0 - frac) * 100.0));
        const std::string quotaLine =
            "Remaining: " + std::to_string(static_cast<int>(std::lround(usage.creditsRemaining))) +
            " / " + std::to_string(static_cast<int>(std::lround(usage.creditsLimit))) +
            " " + usage.unit + " (" + std::to_string(pctLeft) + "% left)";
        tr.drawTextFitted(g, quotaLine, usageBox.x + 12.0f, usageBox.y + 32.0f, usageBox.w - 24.0f, bodyPx, theme_.accent);

        const kitui::RectF barBg { usageBox.x + 12.0f, usageBox.y + 56.0f, usageBox.w - 24.0f, 10.0f };
        setColor(g, theme_.badgeBg);
        g.fillRect(kitui::draw::toIntRect(barBg));
        setColor(g, av->accentColor());
        g.fillRect(kitui::draw::toIntRect({ barBg.x, barBg.y, barBg.w * static_cast<float>(1.0 - frac), barBg.h }));

        const std::string detail = usage.resetLabel.empty() ? usage.statusDetail : ("Reset: " + usage.resetLabel);
        tr.drawTextFitted(g, detail, usageBox.x + 12.0f, usageBox.y + 72.0f, usageBox.w - 24.0f, bodyPx, theme_.textSecondary);
    } else {
        const std::string statsLine =
            "Session Requests: " + std::to_string(usage.sessionPrompts) +
            "   |   Est. Tokens: ~" + std::to_string(usage.sessionEstTokens);
        tr.drawTextFitted(g, statsLine, usageBox.x + 12.0f, usageBox.y + 34.0f, usageBox.w - 24.0f, bodyPx, theme_.accent);
        const std::string detail = usage.statusDetail.empty() ? "Live quota not reported by CLI; tracking local session." : usage.statusDetail;
        tr.drawTextFitted(g, detail, usageBox.x + 12.0f, usageBox.y + 60.0f, usageBox.w - 24.0f, bodyPx, theme_.textSecondary);
    }

    // Bottom action buttons
    const float by = aiStatusModalRect_.bottom() - 48.0f;
    aiStatusRefreshBtnRect_ = { aiStatusModalRect_.x + pad, by, 96.0f, 34.0f };
    aiStatusOpenTermBtnRect_ = { aiStatusRefreshBtnRect_.right() + 10.0f, by, 126.0f, 34.0f };
    aiStatusInstallBtnRect_ = {};
    if (!installed && av->canAutoInstall()) {
        aiStatusInstallBtnRect_ = { aiStatusOpenTermBtnRect_.right() + 10.0f, by, 110.0f, 34.0f };
    }
    aiStatusCloseBtnRect_ = { aiStatusModalRect_.right() - pad - 86.0f, by, 86.0f, 34.0f };

    kitui::draw::drawButton(g, theme_, aiStatusRefreshBtnRect_, "Refresh", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, aiStatusOpenTermBtnRect_, "Open Terminal", kitui::ButtonVariant::Primary, false, true);
    if (aiStatusInstallBtnRect_.w > 0.0f) {
        kitui::draw::drawButton(g, theme_, aiStatusInstallBtnRect_, "Install CLI", kitui::ButtonVariant::Secondary, false, true);
    }
    kitui::draw::drawButton(g, theme_, aiStatusCloseBtnRect_, "Close", kitui::ButtonVariant::Secondary, false, true);
}

bool IdeApp::handleContextMenu(const kit2d::EventFrame& frame) {
    if (!contextMenuOpen_) return false;
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                contextMenuOpen_ = false;
                return true;
            }
        }
    }
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick && !ptr->rightClick) continue;
            if (!contextMenuRect_.contains(ptr->x, ptr->y)) {
                contextMenuOpen_ = false;
                return true;
            }
            if (ptr->leftClick) {
                for (const auto& item : contextMenuItems_) {
                    if (!item.rect.contains(ptr->x, ptr->y)) continue;
                    if (item.id == "ctx/cut") {
                        if (auto* tab = activeTab()) {
                            std::string cutText;
                            if (tab->editor.hasSelection()) {
                                cutText = tab->editor.selectedText();
                                tab->editor.deleteSelection();
                            } else {
                                const auto ln = tab->editor.cursor().line;
                                if (ln < tab->editor.lines().size()) {
                                    cutText = tab->editor.lines()[ln] + "\n";
                                    tab->editor.setSelection({ ln, 0 }, { ln, tab->editor.lines()[ln].size() });
                                    tab->editor.deleteSelection();
                                }
                            }
                            if (!cutText.empty()) copyTextToClipboard(cutText);
                        }
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/copy") {
                        if (auto* tab = activeTab()) {
                            const std::string copyText = tab->editor.hasSelection()
                                ? tab->editor.selectedText()
                                : (tab->editor.cursor().line < tab->editor.lines().size()
                                    ? (tab->editor.lines()[tab->editor.cursor().line] + "\n")
                                    : std::string {});
                            if (!copyText.empty()) copyTextToClipboard(copyText);
                        }
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/paste") {
                        if (auto* tab = activeTab()) {
                            const std::string clip = readTextFromClipboard();
                            if (!clip.empty()) tab->editor.insertText(clip);
                        }
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/select_all") {
                        if (auto* tab = activeTab()) tab->editor.selectAll();
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/undo") {
                        if (auto* tab = activeTab()) tab->editor.undo();
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/redo") {
                        if (auto* tab = activeTab()) tab->editor.redo();
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/duplicate_line") {
                        if (auto* tab = activeTab()) tab->editor.duplicateCurrentLine();
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/toggle_comment") {
                        if (auto* tab = activeTab()) tab->editor.toggleLineComment();
                        contextMenuOpen_ = false;
                    } else if (item.id == "ctx/get_fix_prompt") {
                        openFixPromptForTarget(pendingFixTarget_, pendingFixFileLines_);
                    } else if (item.id == "ctx/copy_fix_prompt") {
                        const std::string prompt = FixPromptBuilder::buildCodeFixPrompt(
                            appearance_.fixPromptPrefix, pendingFixTarget_, pendingFixFileLines_);
                        copyTextToClipboard(prompt);
                        contextMenuOpen_ = false;
                        statusMessage_ = "Fix prompt copied to clipboard (" + pendingFixTarget_.ruleId + ")";
                    } else if (item.id.rfind("ctx/send_agent/", 0) == 0) {
                        const std::string agentId = item.id.substr(15);
                        const std::string prompt = FixPromptBuilder::buildCodeFixPrompt(
                            appearance_.fixPromptPrefix, pendingFixTarget_, pendingFixFileLines_);
                        sendPromptToAiAgent(agentId, prompt);
                        contextMenuOpen_ = false;
                    }
                    return true;
                }
            }
            contextMenuOpen_ = false;
            return true;
        }
    }
    return true;
}

void IdeApp::renderContextMenu(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!contextMenuOpen_) return;
    contextMenuItems_.clear();

    struct MenuItem { std::string id; std::string label; std::string shortcut; bool sep { false }; };
    std::vector<MenuItem> items;
    if (mainViewMode_ == MainViewMode::Code && activeTab() != nullptr) {
        items.push_back({ "ctx/cut", "Cut", "Cmd+X", false });
        items.push_back({ "ctx/copy", "Copy", "Cmd+C", false });
        items.push_back({ "ctx/paste", "Paste", "Cmd+V", false });
        items.push_back({ "ctx/select_all", "Select All", "Cmd+A", false });
        items.push_back({ "", "", "", true });
        items.push_back({ "ctx/undo", "Undo", "Cmd+Z", false });
        items.push_back({ "ctx/redo", "Redo", "Shift+Cmd+Z", false });
        items.push_back({ "ctx/duplicate_line", "Duplicate Line", "Cmd+D", false });
        items.push_back({ "ctx/toggle_comment", "Toggle Comment", "Cmd+/", false });
        items.push_back({ "", "", "", true });
    }
    items.push_back({ "ctx/get_fix_prompt", "Get Fix Prompt...", "", false });
    items.push_back({ "ctx/copy_fix_prompt", "Copy Fix Prompt", "", false });
    for (const auto& av : aiAgentViews_) {
        items.push_back({ "ctx/send_agent/" + av->agentId(), "Send to " + av->displayName(), "", false });
    }

    const float menuW = 248.0f;
    const float rowH = 26.0f;
    const float sepH = 9.0f;
    float menuH = 10.0f;
    for (const auto& it : items) menuH += it.sep ? sepH : rowH;

    const float mx = std::clamp(contextMenuX_, 8.0f, std::max(8.0f, static_cast<float>(logicalW) - menuW - 8.0f));
    const float my = std::clamp(contextMenuY_, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - menuH - 8.0f));
    contextMenuRect_ = { mx, my, menuW, menuH };

    kitui::draw::drawElevation(g, theme_, contextMenuRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(contextMenuRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(contextMenuRect_));

    auto& tr = kitui::TextRenderer::instance();
    const float fontPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(fontPx);

    float ry = my + 5.0f;
    for (const auto& it : items) {
        if (it.sep) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ mx + 8.0f, ry + 4.0f, menuW - 16.0f, 1.0f }));
            ry += sepH;
            continue;
        }
        const kitui::RectF r { mx + 4.0f, ry, menuW - 8.0f, rowH - 2.0f };
        contextMenuItems_.push_back({ it.id, r });
        kitui::draw::drawRipple(g, theme_, r);
        const float textY = r.y + (r.h - lineH) * 0.5f;
        tr.drawTextFitted(g, it.label, r.x + 10.0f, textY, r.w - 86.0f, fontPx, theme_.textPrimary);
        if (!it.shortcut.empty()) {
            const float sw = tr.measureWidth(it.shortcut, fontPx);
            tr.drawTextFitted(g, it.shortcut, r.right() - sw - 8.0f, textY, sw + 4.0f, fontPx, theme_.textDisabled);
        }
        ry += rowH;
    }
}

void IdeApp::openFileContextMenu(float x, float y, const std::filesystem::path& targetPath) {
    contextMenuOpen_ = false;
    openMenuId_.clear();
    fileContextMenuOpen_ = true;
    fileContextMenuX_ = x;
    fileContextMenuY_ = y;
    fileCtxTargetPath_ = targetPath.empty() ? project_.root() : targetPath;
    std::error_code ec;
    fileCtxTargetDir_ = std::filesystem::is_directory(fileCtxTargetPath_, ec)
        ? fileCtxTargetPath_
        : fileCtxTargetPath_.parent_path();
    if (fileCtxTargetDir_.empty()) fileCtxTargetDir_ = project_.root();
    fileCtxTemplates_ = plugins_.fileTemplatesForDirectory(fileCtxTargetDir_);
    fileCtxHoveredId_.clear();
    fileCtxOpenSub_.clear();
    fileCtxHoveredSubId_.clear();
}

void IdeApp::openCreateModal(const std::string& kindId, const std::string& titleLabel) {
    fileContextMenuOpen_ = false;
    createModalOpen_ = true;
    createModalKindId_ = kindId;
    createModalTitle_ = titleLabel;
    createModalInput_.beginEditing("create/name", "");
    terminalFocused_ = false;
    focusedAiPanelId_.clear();
}

void IdeApp::openDiffTab(
    const std::string& tabId,
    const std::string& tabTitle,
    const std::string& headerTitle,
    const std::string& subtitle,
    std::string_view unifiedDiff
) {
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->id == tabId && tabs_[i]->diffView) {
            tabs_[i]->diffView->setDiff(headerTitle, subtitle, unifiedDiff);
            activeTabIndex_ = i;
            mainViewMode_ = MainViewMode::Code;
            dock_.closeOverlayPanels();
            terminalFocused_ = false;
            focusedAiPanelId_.clear();
            projectTreeFocused_ = false;
            return;
        }
    }
    auto tab = std::make_unique<EditorTab>();
    tab->id = tabId;
    tab->title = tabTitle;
    tab->kind = TabKind::Diff;
    tab->diffView = std::make_unique<CodeDiffView>();
    tab->diffView->setDiff(headerTitle, subtitle, unifiedDiff);
    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    mainViewMode_ = MainViewMode::Code;
    dock_.closeOverlayPanels();
    terminalFocused_ = false;
    focusedAiPanelId_.clear();
    projectTreeFocused_ = false;
}

void IdeApp::openGitHistoryTab(
    const std::filesystem::path& targetPath,
    const std::filesystem::path& repoDir,
    std::string_view formattedLog
) {
    const std::string tabId = "history:" + targetPath.string();
    const std::string name = targetPath.filename().string();
    const std::string tabTitle = "History: " + (name.empty() ? targetPath.string() : name);
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->id == tabId && tabs_[i]->historyView) {
            tabs_[i]->historyView->setHistory(targetPath, repoDir, formattedLog);
            activeTabIndex_ = i;
            mainViewMode_ = MainViewMode::Code;
            dock_.closeOverlayPanels();
            terminalFocused_ = false;
            focusedAiPanelId_.clear();
            projectTreeFocused_ = false;
            return;
        }
    }
    auto tab = std::make_unique<EditorTab>();
    tab->id = tabId;
    tab->title = tabTitle;
    tab->kind = TabKind::GitHistory;
    tab->filePath = targetPath;
    tab->historyView = std::make_unique<GitHistoryView>();
    tab->historyView->setHistory(targetPath, repoDir, formattedLog);
    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    mainViewMode_ = MainViewMode::Code;
    dock_.closeOverlayPanels();
    terminalFocused_ = false;
    focusedAiPanelId_.clear();
    projectTreeFocused_ = false;
}

void IdeApp::runGitActionForPath(const std::string& gitAction, const std::filesystem::path& targetPath) {
    std::error_code ec;
    std::filesystem::path repoDir = std::filesystem::is_directory(targetPath, ec)
        ? targetPath : targetPath.parent_path();
    if (repoDir.empty()) repoDir = project_.root();

    auto runCapture = [](const std::string& cmd) -> std::string {
        std::string output;
        if (FILE* pipe = ::popen(cmd.c_str(), "r")) {
            char buf[1024];
            while (const std::size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
                output.append(buf, n);
            }
            ::pclose(pipe);
        }
        return output;
    };

    const std::string qRepo = "\"" + repoDir.string() + "\"";
    const std::string qTarget = "\"" + targetPath.string() + "\"";
    const std::string name = targetPath.filename().string();

    if (gitAction == "fgit/diff") {
        std::string diffOut = runCapture("git -C " + qRepo + " diff -- " + qTarget + " 2>&1");
        std::string subtitle = targetPath.string();
        if (diffOut.empty()) {
            const std::string stagedOut = runCapture("git -C " + qRepo + " diff --cached -- " + qTarget + " 2>&1");
            if (!stagedOut.empty()) {
                diffOut = stagedOut;
                subtitle = targetPath.string() + "  (staged changes)";
            }
        }
        openDiffTab("diff:" + targetPath.string(), "Diff: " + name, "Git Diff — " + name, subtitle, diffOut);
        if (auto* tab = activeTab(); tab && tab->diffView) {
            statusMessage_ = "Git Diff: " + name + " (+" + std::to_string(tab->diffView->addedCount()) +
                             " / -" + std::to_string(tab->diffView->removedCount()) + ")";
        }
        return;
    }

    if (gitAction == "fgit/log") {
        const std::string logOut = runCapture(
            "git -C " + qRepo + " log -n 80 --date=short --pretty=format:%h%x1f%ad%x1f%an%x1f%s -- " + qTarget + " 2>&1"
        );
        openGitHistoryTab(targetPath, repoDir, logOut);
        if (auto* tab = activeTab(); tab && tab->historyView) {
            statusMessage_ = "Git History: " + name + " (" + std::to_string(tab->historyView->commits().size()) + " commits)";
        }
        return;
    }
}

void IdeApp::updateLiveDiffTab(
    const std::string& fileKey,
    const std::string& headerTitle,
    const std::string& subtitle,
    const std::string& unifiedDiff,
    bool activateTab
) {
    const std::string shortName = (fileKey == "__empty__" || headerTitle.empty())
        ? std::string("Live Diff")
        : std::filesystem::path(headerTitle).filename().string();
    const std::string tabTitle = (shortName == "Live Diff") ? shortName : ("Live: " + shortName);

    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->id == "tab/live_diff" && tabs_[i]->diffView) {
            tabs_[i]->title = tabTitle;
            tabs_[i]->diffView->setDiff(headerTitle, subtitle, unifiedDiff);
            if (liveChanges_) liveChanges_->setExternalDiffView(tabs_[i]->diffView.get());
            if (activateTab) {
                activeTabIndex_ = i;
                lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
                mainViewMode_ = MainViewMode::Code;
                terminalFocused_ = false;
                focusedAiPanelId_.clear();
                dock_.closeOverlayPanels();
            }
            return;
        }
    }

    // Only create the reusable live diff tab when explicitly activated (file click or movie playback)
    if (!activateTab) return;

    auto tab = std::make_unique<EditorTab>();
    tab->id = "tab/live_diff";
    tab->title = tabTitle;
    tab->kind = TabKind::Diff;
    tab->diffView = std::make_unique<CodeDiffView>();
    tab->diffView->setDiff(headerTitle, subtitle, unifiedDiff);
    if (liveChanges_) liveChanges_->setExternalDiffView(tab->diffView.get());
    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
    mainViewMode_ = MainViewMode::Code;
    terminalFocused_ = false;
    focusedAiPanelId_.clear();
    dock_.closeOverlayPanels();
}

void IdeApp::openLiveChangesTab() {
    if (liveChanges_) {
        liveChanges_->ensureBaselineCaptured();
    }
    dock_.togglePanel("panel/live_changes");
    livePanelFocused_ = dock_.isSideOpen(kitui::DockSide::Left) &&
        dock_.activePanelOn(kitui::DockSide::Left) == "panel/live_changes";
    if (livePanelFocused_) {
        terminalFocused_ = false;
        focusedAiPanelId_.clear();
        projectTreeFocused_ = false;
    }
    syncHiddenViewsToSettings();
}

void IdeApp::openThemeEditorTab() {
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->kind == TabKind::ThemeEditor) {
            activeTabIndex_ = i;
            mainViewMode_ = MainViewMode::Code;
            terminalFocused_ = false;
            return;
        }
    }
    auto tab = std::make_unique<EditorTab>();
    tab->id = "tab/theme_editor";
    tab->kind = TabKind::ThemeEditor;
    tab->title = "Theme Editor";
    tab->themeEditor = std::make_unique<ThemeEditorView>();
    if (activeCustomTheme_.has_value()) {
        tab->themeEditor->setDocument(*activeCustomTheme_);
    } else {
        tab->themeEditor->setDocument(CustomThemeDocument::fromPreset(appearance_.themePreset));
    }
    tab->themeEditor->setOnApply([this](const CustomThemeDocument& doc) {
        applyCustomTheme(doc);
    });
    tabs_.push_back(std::move(tab));
    activeTabIndex_ = tabs_.size() - 1;
    mainViewMode_ = MainViewMode::Code;
    terminalFocused_ = false;
    statusMessage_ = "Theme Editor  |  Click any IDE element or code token to customize its color";
}

void IdeApp::applyCustomTheme(const CustomThemeDocument& doc) {
    activeCustomTheme_ = doc;
    theme_ = doc.ideTheme;
    theme_.isLight = doc.isLight;
    theme_.syntax = doc.paletteForLanguage("cpp");
    syncKitfsTheme();

    // Persist the active custom theme to disk and record it in ~/.config/codeblast/settings.cfg
    if (const auto themesDir = CustomThemeDocument::defaultThemesDir(); !themesDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(themesDir, ec);
        const auto activePath = themesDir / "active.cbtheme";
        if (doc.saveToFile(activePath)) {
            appearance_.customThemeFile = activePath.string();
            if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
                saveAppearanceSettings(cfgPath);
            }
        }
    }
}

void IdeApp::openCommitDiff(const GitHistoryView& history, const GitCommitEntry& commit) {
    const std::filesystem::path repoDir = history.repoDir().empty() ? project_.root() : history.repoDir();
    const std::filesystem::path targetPath = history.targetPath().empty() ? project_.root() : history.targetPath();
    const std::string cmd = "git -C \"" + repoDir.string() + "\" show --format= " + commit.hash +
                            " -- \"" + targetPath.string() + "\" 2>&1";
    std::string diffOut;
    if (FILE* pipe = ::popen(cmd.c_str(), "r")) {
        char buf[1024];
        while (const std::size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
            diffOut.append(buf, n);
        }
        ::pclose(pipe);
    }
    const std::string name = targetPath.filename().string();
    const std::string title = "Commit " + commit.hash + " — " + name;
    const std::string subtitle = commit.date + "  |  " + commit.author + "  |  " + commit.subject;
    openDiffTab(
        "diff:" + commit.hash + ":" + targetPath.string(),
        commit.hash + ": " + name,
        title,
        subtitle,
        diffOut
    );
    if (auto* tab = activeTab(); tab && tab->diffView) {
        statusMessage_ = title + " (+" + std::to_string(tab->diffView->addedCount()) +
                         " / -" + std::to_string(tab->diffView->removedCount()) + ")";
    }
}

bool IdeApp::handleFileContextMenu(const kit2d::EventFrame& frame) {
    if (!fileContextMenuOpen_) return false;

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                fileContextMenuOpen_ = false;
                return true;
            }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;

        fileCtxHoveredSubId_.clear();
        bool inSub = false;
        if (!fileCtxOpenSub_.empty() && fileCtxSubRect_.contains(ptr->x, ptr->y)) {
            inSub = true;
            for (const auto& sr : fileCtxSubItemRects_) {
                if (sr.rect.contains(ptr->x, ptr->y)) {
                    fileCtxHoveredSubId_ = sr.id;
                    break;
                }
            }
        }

        if (!inSub) {
            fileCtxHoveredId_.clear();
            for (const auto& ir : fileCtxItemRects_) {
                if (ir.rect.contains(ptr->x, ptr->y)) {
                    fileCtxHoveredId_ = ir.id;
                    if (ir.id == "fctx/new" || ir.id == "fctx/git") {
                        fileCtxOpenSub_ = ir.id;
                    } else {
                        fileCtxOpenSub_.clear();
                    }
                    break;
                }
            }
        }

        if (ptr->leftClick) {
            if (!fileCtxOpenSub_.empty()) {
                for (const auto& sr : fileCtxSubItemRects_) {
                    if (!sr.rect.contains(ptr->x, ptr->y)) continue;
                    if (sr.id == "fnew/folder") {
                        openCreateModal("fnew/folder", "New Folder");
                    } else if (sr.id == "fnew/file") {
                        openCreateModal("fnew/file", "New File");
                    } else if (sr.id.rfind("fnew/tpl/", 0) == 0) {
                        const std::string tid = sr.id.substr(9);
                        std::string lbl = "New File";
                        for (const auto& t : fileCtxTemplates_) {
                            if (t.id == tid) { lbl = "New " + t.label; break; }
                        }
                        openCreateModal(sr.id, lbl);
                    } else if (sr.id.rfind("fgit/", 0) == 0) {
                        fileContextMenuOpen_ = false;
                        runGitActionForPath(sr.id, fileCtxTargetPath_);
                    }
                    return true;
                }
            }
            for (const auto& ir : fileCtxItemRects_) {
                if (!ir.rect.contains(ptr->x, ptr->y)) continue;
                if (ir.id == "fctx/new" || ir.id == "fctx/git") {
                    fileCtxOpenSub_ = ir.id;
                    return true;
                }
                if (ir.id == "fctx/refresh") {
                    fileContextMenuOpen_ = false;
                    refreshProjectTree();
                    statusMessage_ = "Refreshed Files tree";
                    return true;
                }
            }
            fileContextMenuOpen_ = false;
            return true;
        }
    }
    return true;
}

void IdeApp::renderFileContextMenu(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!fileContextMenuOpen_) return;
    fileCtxItemRects_.clear();
    fileCtxSubItemRects_.clear();
    fileCtxSubRect_ = {};

    struct Row { std::string id; std::string label; bool hasSub { false }; bool sep { false }; };
    const std::vector<Row> mainRows = {
        { "fctx/new",     "New",           true,  false },
        { "fctx/git",     "Git",           true,  false },
        { "",             "",              false, true  },
        { "fctx/refresh", "Refresh Files", false, false },
    };

    const float menuW = 196.0f;
    const float rowH = 26.0f;
    const float sepH = 9.0f;
    float menuH = 10.0f;
    for (const auto& r : mainRows) menuH += r.sep ? sepH : rowH;

    const float mx = std::clamp(fileContextMenuX_, 8.0f, std::max(8.0f, static_cast<float>(logicalW) - menuW - 8.0f));
    const float my = std::clamp(fileContextMenuY_, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - menuH - 8.0f));
    fileCtxMenuRect_ = { mx, my, menuW, menuH };

    kitui::draw::drawElevation(g, theme_, fileCtxMenuRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(fileCtxMenuRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(fileCtxMenuRect_));

    auto& tr = kitui::TextRenderer::instance();
    const float fontPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(fontPx);

    kitui::RectF subAnchorRect {};
    float ry = my + 5.0f;
    for (const auto& row : mainRows) {
        if (row.sep) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ mx + 8.0f, ry + 4.0f, menuW - 16.0f, 1.0f }));
            ry += sepH;
            continue;
        }
        const kitui::RectF r { mx + 4.0f, ry, menuW - 8.0f, rowH - 2.0f };
        fileCtxItemRects_.push_back({ row.id, r });
        if (fileCtxHoveredId_ == row.id || fileCtxOpenSub_ == row.id) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        kitui::draw::drawRipple(g, theme_, r);
        const float textY = r.y + (r.h - lineH) * 0.5f;
        tr.drawTextFitted(g, row.label, r.x + 10.0f, textY, r.w - 30.0f, fontPx, theme_.textPrimary);
        if (row.hasSub) {
            tr.drawTextFitted(g, ">", r.right() - 16.0f, textY, 12.0f, fontPx, theme_.accent);
            if (fileCtxOpenSub_ == row.id) subAnchorRect = r;
        }
        ry += rowH;
    }

    if (fileCtxOpenSub_.empty()) return;

    std::vector<Row> subRows;
    if (fileCtxOpenSub_ == "fctx/new") {
        subRows.push_back({ "fnew/folder", "Folder", false, false });
        subRows.push_back({ "fnew/file",   "File",   false, false });
        if (!fileCtxTemplates_.empty()) {
            subRows.push_back({ "", "", false, true });
            for (const auto& tpl : fileCtxTemplates_) {
                subRows.push_back({ "fnew/tpl/" + tpl.id, tpl.label, false, false });
            }
        }
    } else if (fileCtxOpenSub_ == "fctx/git") {
        subRows.push_back({ "fgit/diff", "Diff",    false, false });
        subRows.push_back({ "fgit/log",  "History", false, false });
    }

    if (subRows.empty()) return;
    const float subW = 224.0f;
    float subH = 10.0f;
    for (const auto& sr : subRows) subH += sr.sep ? sepH : rowH;

    float sx = fileCtxMenuRect_.right() - 2.0f;
    if (sx + subW > static_cast<float>(logicalW) - 8.0f) {
        sx = std::max(8.0f, fileCtxMenuRect_.x - subW + 2.0f);
    }
    const float sy = std::clamp(subAnchorRect.y - 5.0f, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - subH - 8.0f));
    fileCtxSubRect_ = { sx, sy, subW, subH };

    kitui::draw::drawElevation(g, theme_, fileCtxSubRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(fileCtxSubRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(fileCtxSubRect_));

    float sry = sy + 5.0f;
    for (const auto& sr : subRows) {
        if (sr.sep) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ sx + 8.0f, sry + 4.0f, subW - 16.0f, 1.0f }));
            sry += sepH;
            continue;
        }
        const kitui::RectF r { sx + 4.0f, sry, subW - 8.0f, rowH - 2.0f };
        fileCtxSubItemRects_.push_back({ sr.id, r });
        if (fileCtxHoveredSubId_ == sr.id) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        kitui::draw::drawRipple(g, theme_, r);
        tr.drawTextFitted(g, sr.label, r.x + 10.0f, r.y + (r.h - lineH) * 0.5f, r.w - 18.0f, fontPx, theme_.textPrimary);
        sry += rowH;
    }
}

bool IdeApp::handleCreateModal(const kit2d::EventFrame& frame) {
    if (!createModalOpen_) return false;

    auto commitCreate = [&]() {
        const std::string name = createModalInput_.text();
        createModalOpen_ = false;
        createModalInput_.cancelEditing();
        if (name.empty()) return;

        std::error_code ec;
        if (createModalKindId_ == "fnew/folder") {
            const auto newDir = fileCtxTargetDir_ / name;
            if (std::filesystem::create_directories(newDir, ec) || std::filesystem::is_directory(newDir, ec)) {
                if (!project_.isExpanded(fileCtxTargetDir_.string())) {
                    project_.toggleExpanded(fileCtxTargetDir_.string());
                }
                refreshProjectTree();
                statusMessage_ = "Created folder: " + newDir.filename().string();
            }
        } else if (createModalKindId_ == "fnew/file") {
            const auto newFile = fileCtxTargetDir_ / name;
            if (ProjectModel::writeTextFile(newFile, "")) {
                if (!project_.isExpanded(fileCtxTargetDir_.string())) {
                    project_.toggleExpanded(fileCtxTargetDir_.string());
                }
                refreshProjectTree();
                openFile(newFile);
                mainViewMode_ = MainViewMode::Code;
                dock_.closeOverlayPanels();
                projectTreeFocused_ = false;
                statusMessage_ = "Created file: " + newFile.filename().string();
            }
        } else if (createModalKindId_.rfind("fnew/tpl/", 0) == 0) {
            const std::string tid = createModalKindId_.substr(9);
            if (const auto created = plugins_.generateFileFromTemplate(tid, name, fileCtxTargetDir_)) {
                if (!project_.isExpanded(fileCtxTargetDir_.string())) {
                    project_.toggleExpanded(fileCtxTargetDir_.string());
                }
                refreshProjectTree();
                refreshArchitecture(/*async=*/true);
                openFile(*created);
                mainViewMode_ = MainViewMode::Code;
                dock_.closeOverlayPanels();
                projectTreeFocused_ = false;
                statusMessage_ = "Created " + created->filename().string();
            }
        }
    };

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                createModalOpen_ = false;
                createModalInput_.cancelEditing();
                return true;
            }
            if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                commitCreate();
                return true;
            }
            if (k->key == kit2d::Key::Backspace) { createModalInput_.backspace(); return true; }
            if (k->text >= 32 && k->text <= 126) { createModalInput_.insertChar(k->text); return true; }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (createModalOkRect_.contains(ptr->x, ptr->y)) {
                commitCreate();
                return true;
            }
            if (createModalCancelRect_.contains(ptr->x, ptr->y) || !createModalRect_.contains(ptr->x, ptr->y)) {
                createModalOpen_ = false;
                createModalInput_.cancelEditing();
                return true;
            }
        }
    }
    return true;
}

void IdeApp::syncHiddenViewsToSettings() {
    appearance_.hiddenViews.clear();
    for (const auto& p : dock_.panels()) {
        if (p.hidden) appearance_.hiddenViews.push_back(p.id);
    }
    appearance_.leftPanelOpen = dock_.isSideOpen(kitui::DockSide::Left);
    if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
        saveAppearanceSettings(cfgPath);
    }
}

void IdeApp::openViewsModal() {
    viewsModalOpen_ = true;
    viewsSearchInput_.beginEditing("views_search", "");
    viewsSelectedIdx_ = 0;
    openMenuId_.clear();
    contextMenuOpen_ = false;
    fileContextMenuOpen_ = false;
    tabOverflowMenuOpen_ = false;
}

bool IdeApp::handleViewsModal(const kit2d::EventFrame& frame) {
    if (!viewsModalOpen_) return false;

    auto sideLabel = [](kitui::DockSide s) -> std::string {
        if (s == kitui::DockSide::Left) return "left";
        if (s == kitui::DockSide::Right) return "right";
        return "bottom";
    };
    std::string q = viewsSearchInput_.text();
    std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::vector<std::string> filteredIds;
    for (const auto& p : dock_.panels()) {
        if (!q.empty()) {
            std::string hay = p.title + " " + p.id + " " + sideLabel(p.side);
            std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (hay.find(q) == std::string::npos) continue;
        }
        filteredIds.push_back(p.id);
    }
    if (filteredIds.empty()) viewsSelectedIdx_ = 0;
    else if (viewsSelectedIdx_ >= filteredIds.size()) viewsSelectedIdx_ = filteredIds.size() - 1;

    auto toggleViewVisibility = [&](const std::string& pid) {
        const bool wasHidden = dock_.isPanelHidden(pid);
        dock_.setPanelHidden(pid, !wasHidden);
        if (wasHidden) {
            dock_.openPanel(pid);
        }
        (void)dock_.consumeVisibilityChanged();
        syncHiddenViewsToSettings();
    };

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                viewsModalOpen_ = false;
                viewsSearchInput_.cancelEditing();
                return true;
            }
            if (k->key == kit2d::Key::Down && !filteredIds.empty()) {
                viewsSelectedIdx_ = (viewsSelectedIdx_ + 1) % filteredIds.size();
                return true;
            }
            if (k->key == kit2d::Key::Up && !filteredIds.empty()) {
                viewsSelectedIdx_ = (viewsSelectedIdx_ == 0) ? (filteredIds.size() - 1) : (viewsSelectedIdx_ - 1);
                return true;
            }
            if ((k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) && !filteredIds.empty()) {
                toggleViewVisibility(filteredIds[viewsSelectedIdx_]);
                return true;
            }
            if (k->key == kit2d::Key::Backspace) {
                viewsSearchInput_.backspace();
                viewsSelectedIdx_ = 0;
                return true;
            }
            if (k->text >= 32 && k->text <= 126) {
                viewsSearchInput_.insertChar(k->text);
                viewsSelectedIdx_ = 0;
                return true;
            }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (viewsCloseBtnRect_.contains(ptr->x, ptr->y) || !viewsModalRect_.contains(ptr->x, ptr->y)) {
                viewsModalOpen_ = false;
                viewsSearchInput_.cancelEditing();
                return true;
            }
            if (viewsShowAllBtnRect_.contains(ptr->x, ptr->y)) {
                for (const auto& p : dock_.panels()) {
                    dock_.setPanelHidden(p.id, false);
                }
                (void)dock_.consumeVisibilityChanged();
                syncHiddenViewsToSettings();
                return true;
            }
            if (viewsSearchRect_.contains(ptr->x, ptr->y)) {
                viewsSearchInput_.beginEditing("views_search", viewsSearchInput_.text());
                return true;
            }
            for (std::size_t i = 0; i < viewsRowRects_.size(); ++i) {
                if (viewsRowRects_[i].second.contains(ptr->x, ptr->y)) {
                    viewsSelectedIdx_ = i;
                    toggleViewVisibility(viewsRowRects_[i].first);
                    return true;
                }
            }
        }
    }
    return true;
}

void IdeApp::renderViewsModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    viewsRowRects_.clear();
    if (!viewsModalOpen_) return;

    setColor(g, { 0, 0, 0, 145 });
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float mw = std::min(500.0f, static_cast<float>(logicalW) - 48.0f);
    const float mh = std::min(460.0f, static_cast<float>(logicalH) - 64.0f);
    viewsModalRect_ = { (static_cast<float>(logicalW) - mw) * 0.5f, (static_cast<float>(logicalH) - mh) * 0.5f, mw, mh };

    kitui::draw::drawElevation(g, theme_, viewsModalRect_, 10.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(viewsModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(viewsModalRect_));

    auto& tr = kitui::TextRenderer::instance();
    const float uiPx = tr.uiFontPx();
    const float smPx = tr.smallFontPx();
    const float uiLH = tr.lineHeight(uiPx);
    const float smLH = tr.lineHeight(smPx);

    tr.drawTextFitted(g, "Views", viewsModalRect_.x + 16.0f, viewsModalRect_.y + 12.0f, mw - 32.0f, uiPx, theme_.textPrimary);
    tr.drawTextFitted(
        g, "Show or hide tool-window tabs across Left, Bottom, and Right rails",
        viewsModalRect_.x + 16.0f, viewsModalRect_.y + 14.0f + uiLH, mw - 32.0f, smPx, theme_.textSecondary
    );

    viewsSearchRect_ = { viewsModalRect_.x + 16.0f, viewsModalRect_.y + 52.0f, mw - 32.0f, 30.0f };
    kitui::draw::drawTextField(
        g, theme_, viewsSearchRect_, "", viewsSearchInput_.text(),
        "Search views by name or side (Left, Bottom, Right)...", true, true, true
    );

    const float listTop = viewsSearchRect_.bottom() + 10.0f;
    const float footerH = 44.0f;
    const float listH = std::max(60.0f, viewsModalRect_.bottom() - footerH - listTop);
    const kitui::RectF listRect { viewsModalRect_.x + 16.0f, listTop, mw - 32.0f, listH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(listRect));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(listRect));

    auto sideName = [](kitui::DockSide s) -> const char* {
        if (s == kitui::DockSide::Left) return "Left";
        if (s == kitui::DockSide::Right) return "Right";
        return "Bottom";
    };
    std::string q = viewsSearchInput_.text();
    std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    const kit2d::Rect listClip = kitui::draw::toIntRect(listRect);
    g.setClipRect(&listClip);
    const float rowH = 30.0f;
    float ry = listRect.y + 4.0f;
    std::size_t visIdx = 0;
    for (const auto& p : dock_.panels()) {
        if (!q.empty()) {
            std::string hay = p.title + " " + p.id + " " + sideName(p.side);
            std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (hay.find(q) == std::string::npos) continue;
        }
        if (ry + rowH > listRect.bottom() - 2.0f) break;
        const kitui::RectF rowR { listRect.x + 4.0f, ry, listRect.w - 8.0f, rowH - 2.0f };
        viewsRowRects_.push_back({ p.id, rowR });

        const bool sel = (visIdx == viewsSelectedIdx_);
        const bool hov = rowR.contains(lastMouseX_, lastMouseY_);
        if (sel || hov) {
            setColor(g, sel ? theme_.surfaceSelected : theme_.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(rowR));
        }

        const bool visible = !p.hidden;
        if (visible) {
            kitui::IconAtlas::instance().draw(
                g, kitui::IconId::ActionCheck,
                rowR.x + 8.0f, rowR.y + (rowR.h - 12.0f) * 0.5f, 12.0f,
                { 74, 222, 128, 255 }
            );
        } else {
            setColor(g, theme_.border);
            g.drawRect(kitui::draw::toIntRect({ rowR.x + 9.0f, rowR.y + (rowR.h - 10.0f) * 0.5f, 10.0f, 10.0f }));
        }

        tr.drawTextFitted(
            g, p.title,
            rowR.x + 28.0f, rowR.y + (rowR.h - uiLH) * 0.5f,
            rowR.w - 170.0f, uiPx,
            visible ? theme_.textPrimary : theme_.textDisabled
        );

        const kitui::RectF sideR { rowR.right() - 128.0f, rowR.y + 4.0f, 56.0f, rowR.h - 8.0f };
        setColor(g, theme_.badgeBg);
        g.fillRect(kitui::draw::toIntRect(sideR));
        tr.drawTextFitted(
            g, sideName(p.side),
            sideR.x + 8.0f, sideR.y + (sideR.h - smLH) * 0.5f,
            sideR.w - 12.0f, smPx, theme_.textSecondary
        );

        const kitui::RectF pillR { rowR.right() - 64.0f, rowR.y + 4.0f, 58.0f, rowR.h - 8.0f };
        setColor(g, visible ? kit2d::Color { 74, 222, 128, 34 } : theme_.badgeBg);
        g.fillRect(kitui::draw::toIntRect(pillR));
        setColor(g, visible ? kit2d::Color { 74, 222, 128, 180 } : theme_.border);
        g.drawRect(kitui::draw::toIntRect(pillR));
        tr.drawTextFitted(
            g, visible ? "Shown" : "Hidden",
            pillR.x + 9.0f, pillR.y + (pillR.h - smLH) * 0.5f,
            pillR.w - 12.0f, smPx,
            visible ? kit2d::Color { 74, 222, 128, 255 } : theme_.textSecondary
        );

        ry += rowH;
        ++visIdx;
    }
    if (visIdx == 0) {
        tr.drawTextFitted(g, "No matching views.", listRect.x + 12.0f, listRect.y + 12.0f, listRect.w - 24.0f, smPx, theme_.textDisabled);
    }
    g.setClipRect(nullptr);

    viewsShowAllBtnRect_ = { viewsModalRect_.x + 16.0f, viewsModalRect_.bottom() - 34.0f, 88.0f, 24.0f };
    kitui::draw::drawButton(g, theme_, viewsShowAllBtnRect_, "Show All", kitui::ButtonVariant::Secondary, false, true);

    viewsCloseBtnRect_ = { viewsModalRect_.right() - 84.0f, viewsModalRect_.bottom() - 34.0f, 68.0f, 24.0f };
    kitui::draw::drawButton(g, theme_, viewsCloseBtnRect_, "Close", kitui::ButtonVariant::Primary, false, true);
}

void IdeApp::renderCreateModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!createModalOpen_) return;

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(460.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = 158.0f;
    createModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW, dlgH
    };

    kitui::draw::drawElevation(g, theme_, createModalRect_, 8.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(createModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(createModalRect_));

    const float pad = 18.0f;
    kitui::draw::drawTextFitted(
        g, createModalTitle_ + "  in  " + fileCtxTargetDir_.filename().string() + "/",
        static_cast<int>(createModalRect_.x + pad), static_cast<int>(createModalRect_.y) + 14,
        static_cast<int>(dlgW - pad * 2.0f), 2, theme_.textPrimary
    );

    createModalInputRect_ = { createModalRect_.x + pad, createModalRect_.y + 52.0f, dlgW - pad * 2.0f, 34.0f };
    kitui::draw::drawTextField(
        g, theme_, createModalInputRect_,
        "Name", createModalInput_.text(),
        createModalKindId_ == "fnew/folder" ? "folder_name"
            : createModalKindId_ == "fnew/file" ? "filename.ext" : "ClassName",
        true, true, true
    );

    createModalOkRect_ = { createModalRect_.right() - pad - 92.0f, createModalRect_.bottom() - 44.0f, 92.0f, 30.0f };
    createModalCancelRect_ = { createModalOkRect_.x - 98.0f, createModalRect_.bottom() - 44.0f, 88.0f, 30.0f };
    kitui::draw::drawButton(g, theme_, createModalCancelRect_, "Cancel", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, createModalOkRect_, "Create", kitui::ButtonVariant::Primary, false, true);
}

bool IdeApp::handleFixPromptModal(const kit2d::EventFrame& frame) {
    if (!fixPromptModalOpen_) return false;
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                if (fixPromptSendMenuOpen_) {
                    fixPromptSendMenuOpen_ = false;
                    fixPromptHoveredAgentId_.clear();
                } else {
                    closeFixPromptModal();
                }
                return true;
            }
        }
    }
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (fixPromptSendMenuOpen_) {
                fixPromptHoveredAgentId_.clear();
                for (const auto& ab : fixPromptAgentBtnRects_) {
                    if (ab.rect.contains(ptr->x, ptr->y)) {
                        fixPromptHoveredAgentId_ = ab.id;
                        break;
                    }
                }
            }
            if (ptr->leftClick) {
                if (fixPromptSendMenuOpen_) {
                    for (const auto& ab : fixPromptAgentBtnRects_) {
                        if (ab.rect.contains(ptr->x, ptr->y)) {
                            if (ab.id == "__terminal__") {
                                dock_.openPanel("panel/terminal");
                                terminalFocused_ = true;
                                terminal().writeInput(activeFixPrompt_);
                                closeFixPromptModal();
                                statusMessage_ = "Fix prompt sent to Terminal";
                            } else {
                                sendPromptToAiAgent(ab.id, activeFixPrompt_);
                                closeFixPromptModal();
                            }
                            return true;
                        }
                    }
                    fixPromptSendMenuOpen_ = false;
                    fixPromptHoveredAgentId_.clear();
                    if (fixPromptSendAiBtnRect_.contains(ptr->x, ptr->y)) {
                        return true;
                    }
                }
                if (fixPromptCloseBtnRect_.contains(ptr->x, ptr->y) || !fixPromptModalRect_.contains(ptr->x, ptr->y)) {
                    closeFixPromptModal();
                    return true;
                }
                if (fixPromptCopyBtnRect_.contains(ptr->x, ptr->y)) {
                    copyTextToClipboard(activeFixPrompt_);
                    statusMessage_ = "Fix prompt copied to clipboard";
                    return true;
                }
                if (fixPromptSendAiBtnRect_.contains(ptr->x, ptr->y)) {
                    fixPromptSendMenuOpen_ = !fixPromptSendMenuOpen_;
                    fixPromptHoveredAgentId_.clear();
                    return true;
                }
                if (fixPromptEditPrefixBtnRect_.contains(ptr->x, ptr->y)) {
                    openSettingsModal();
                    settingsPrefixInput_.beginEditing("prefix", appearance_.fixPromptPrefix);
                    return true;
                }
            }
        }
    }
    // Allow scrolling the prompt preview viewer
    const kitui::RectF viewerRect {
        fixPromptModalRect_.x + 20.0f,
        fixPromptModalRect_.y + 66.0f,
        std::max(100.0f, fixPromptModalRect_.w - 40.0f),
        std::max(100.0f, fixPromptModalRect_.h - 126.0f)
    };
    fixPromptViewer_.handleFrame(viewerRect, frame, /*hasFocus=*/false);
    return true;
}

void IdeApp::renderFixPromptModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!fixPromptModalOpen_) return;

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(820.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = std::min(580.0f, static_cast<float>(logicalH) - 48.0f);
    fixPromptModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW, dlgH
    };

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(fixPromptModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(fixPromptModalRect_));

    const float pad = 20.0f;
    kitui::draw::drawTextFitted(
        g, "AI Fix Prompt  -  [" + pendingFixTarget_.ruleId + "] " + pendingFixTarget_.filePath.filename().string() + ":" + std::to_string(pendingFixTarget_.oneBasedLine),
        static_cast<int>(fixPromptModalRect_.x + pad), static_cast<int>(fixPromptModalRect_.y) + 14,
        static_cast<int>(dlgW - pad * 2.0f), 2, theme_.textPrimary
    );
    kitui::draw::drawTextFitted(
        g, pendingFixTarget_.problemSummary,
        static_cast<int>(fixPromptModalRect_.x + pad), static_cast<int>(fixPromptModalRect_.y) + 42,
        static_cast<int>(dlgW - pad * 2.0f), 1, theme_.textSecondary
    );

    const kitui::RectF viewerRect {
        fixPromptModalRect_.x + pad,
        fixPromptModalRect_.y + 66.0f,
        dlgW - pad * 2.0f,
        std::max(100.0f, dlgH - 126.0f)
    };
    fixPromptViewer_.render(g, theme_, viewerRect, /*hasFocus=*/false);
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(viewerRect));

    const float by = fixPromptModalRect_.bottom() - 46.0f;
    fixPromptCopyBtnRect_ = { fixPromptModalRect_.x + pad, by, 100.0f, 32.0f };
    fixPromptSendAiBtnRect_ = { fixPromptCopyBtnRect_.right() + 10.0f, by, 132.0f, 32.0f };
    fixPromptEditPrefixBtnRect_ = { fixPromptSendAiBtnRect_.right() + 10.0f, by, 112.0f, 32.0f };
    fixPromptCloseBtnRect_ = { fixPromptModalRect_.right() - pad - 82.0f, by, 82.0f, 32.0f };

    kitui::draw::drawButton(g, theme_, fixPromptCopyBtnRect_, "Copy", kitui::ButtonVariant::Primary, false, true);
    kitui::draw::drawButton(g, theme_, fixPromptSendAiBtnRect_, fixPromptSendMenuOpen_ ? "Send to... ^" : "Send to... v", kitui::ButtonVariant::Secondary, fixPromptSendMenuOpen_, true);
    kitui::draw::drawButton(g, theme_, fixPromptEditPrefixBtnRect_, "Edit Prefix", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, fixPromptCloseBtnRect_, "Close", kitui::ButtonVariant::Secondary, false, true);

    // Pop-up "Send to..." submenu anchored directly above the Send button
    fixPromptAgentBtnRects_.clear();
    if (fixPromptSendMenuOpen_) {
        const float itemH = 28.0f;
        const float sepH = 7.0f;
        const float menuW = 190.0f;
        const std::size_t agentCount = aiAgentViews_.size();
        const float menuH = 8.0f + static_cast<float>(agentCount) * itemH + (agentCount > 0 ? sepH : 0.0f) + itemH;
        const float mx = fixPromptSendAiBtnRect_.x;
        const float my = fixPromptSendAiBtnRect_.y - menuH - 4.0f;
        fixPromptSendMenuRect_ = { mx, my, menuW, menuH };

        kitui::draw::drawElevation(g, theme_, fixPromptSendMenuRect_, 5.0f);
        setColor(g, theme_.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(fixPromptSendMenuRect_));
        setColor(g, theme_.panelBorder);
        g.drawRect(kitui::draw::toIntRect(fixPromptSendMenuRect_));

        auto& tr = kitui::TextRenderer::instance();
        const float fontPx = tr.uiFontPx();
        const float lh = tr.lineHeight(fontPx);
        float iy = my + 4.0f;

        for (const auto& av : aiAgentViews_) {
            const kitui::RectF itemRect { mx + 4.0f, iy, menuW - 8.0f, itemH };
            fixPromptAgentBtnRects_.push_back({ av->agentId(), itemRect });
            const bool hovered = (fixPromptHoveredAgentId_ == av->agentId());
            if (hovered) {
                setColor(g, theme_.surfaceSelected);
                g.fillRect(kitui::draw::toIntRect(itemRect));
            }
            const auto ac = av->accentColor();
            setColor(g, ac);
            g.fillRect(kitui::draw::toIntRect({ itemRect.x + 8.0f, iy + (itemH - 6.0f) * 0.5f, 6.0f, 6.0f }));
            tr.drawTextFitted(
                g, av->displayName(),
                itemRect.x + 22.0f, iy + (itemH - lh) * 0.5f,
                itemRect.w - 30.0f, fontPx, theme_.textPrimary
            );
            iy += itemH;
        }

        if (agentCount > 0) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ mx + 8.0f, iy + 3.0f, menuW - 16.0f, 1.0f }));
            iy += sepH;
        }

        const kitui::RectF termRect { mx + 4.0f, iy, menuW - 8.0f, itemH };
        fixPromptAgentBtnRects_.push_back({ "__terminal__", termRect });
        if (fixPromptHoveredAgentId_ == "__terminal__") {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(termRect));
        }
        setColor(g, theme_.accent);
        g.fillRect(kitui::draw::toIntRect({ termRect.x + 8.0f, iy + (itemH - 6.0f) * 0.5f, 6.0f, 6.0f }));
        tr.drawTextFitted(
            g, "Terminal",
            termRect.x + 22.0f, iy + (itemH - lh) * 0.5f,
            termRect.w - 30.0f, fontPx, theme_.textPrimary
        );
    }
}

bool IdeApp::handleTopBarClick(float x, float y) {
    for (const auto& btn : toolbarButtons_) {
        if (!btn.bounds.contains(x, y)) continue;
        if (btn.id == "tb/view_toggle") {
            mainViewMode_ = (mainViewMode_ == MainViewMode::Architecture)
                ? MainViewMode::Code
                : MainViewMode::Architecture;
            terminalFocused_ = false;
            focusedAiPanelId_.clear();
            statusMessage_ = (mainViewMode_ == MainViewMode::Architecture)
                ? "Architecture View  |  Click a component to inspect functions & connections"
                : "Code View";
        } else if (btn.id == "tb/open") {
            openProjectModal();
        } else if (btn.id == "tb/arch") {
            mainViewMode_ = MainViewMode::Architecture;
            terminalFocused_ = false;
            statusMessage_ = "Architecture View  |  Click a component to inspect functions & connections";
        } else if (btn.id == "tb/code") {
            mainViewMode_ = MainViewMode::Code;
            terminalFocused_ = false;
            statusMessage_ = "Code View";
        } else if (btn.id == "tb/ai") {
            dock_.openPanel("panel/terminal");
            terminalFocused_ = true;
            statusMessage_ = "Terminal focused  |  Run codex, claude, agy, or shell commands";
        } else if (btn.id == "tb/save") saveActiveTab();
        else if (btn.id == "tb/build") triggerBuild();
        else if (btn.id == "tb/cmake") {
            dock_.openPanel("panel/cmake");
            terminalFocused_ = false;
            statusMessage_ = "CMake tool window opened";
        } else if (btn.id == "tb/find") {
            mainViewMode_ = MainViewMode::Code;
            findBarOpen_ = !findBarOpen_;
            if (findBarOpen_) {
                findInput_.beginEditing("find", activeTab() ? activeTab()->editor.searchQuery() : "");
            } else {
                findInput_.cancelEditing();
                if (auto* t = activeTab()) t->editor.setSearchQuery("");
            }
        } else if (btn.id == "tb/remote") {
            openRemoteModal();
        } else if (btn.id == "tb/settings") {
            openSettingsModal();
        } else if (btn.id == "tb/font_dec") {
            if (mainViewMode_ == MainViewMode::Code) {
                kitui::TextRenderer::instance().zoomOut();
                statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
            }
        } else if (btn.id == "tb/font_inc") {
            if (mainViewMode_ == MainViewMode::Code) {
                kitui::TextRenderer::instance().zoomIn();
                statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
            }
        }
        return true;
    }
    return false;
}

bool IdeApp::handlePanelFrame(const std::string& panelId, kitui::RectF content, const kit2d::EventFrame& frame) {
    if (panelId == "panel/live_changes") {
        if (!liveChanges_) return false;
        for (const auto& p : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&p)) {
                if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                    projectTreeFocused_ = false;
                    livePanelFocused_ = true;
                }
            }
        }
        const bool hasFocus = livePanelFocused_ && !terminalFocused_ && focusedAiPanelId_.empty() && !findBarOpen_;
        return liveChanges_->handleFrame(content, frame, LiveChangesView::Layout::Stacked, hasFocus);
    }
    if (panelId == "panel/project") {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/project") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/project") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/project") slot = &dg.bottom;
        if (slot) {
            const float btnW = 28.0f;
            projectFlattenBtnRect_ = { slot->moveButtonRect.x - btnW - 6.0f, slot->moveButtonRect.y, btnW, slot->moveButtonRect.h };
        } else {
            projectFlattenBtnRect_ = {};
        }
        for (const auto& p : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&p)) {
                if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                    projectTreeFocused_ = true;
                }
                if (ptr->leftClick && projectFlattenBtnRect_.contains(ptr->x, ptr->y)) {
                    project_.setFlattenPackages(!project_.flattenPackages());
                    appearance_.flattenPackages = project_.flattenPackages();
                    if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
                        saveAppearanceSettings(cfgPath);
                    }
                    refreshProjectTree();
                    statusMessage_ = project_.flattenPackages()
                        ? "Files: Flatten Packages ON"
                        : "Files: Flatten Packages OFF";
                    return true;
                }
            }
        }
        const bool treeHasFocus = projectTreeFocused_ && !terminalFocused_ && focusedAiPanelId_.empty() && !findBarOpen_;
        if (const auto act = projectTree_.handleFrame(content, frame, treeHasFocus)) {
            if (act->kind == kitui::TreeAction::Kind::ToggledFolder) {
                project_.toggleExpanded(act->nodeId);
                refreshProjectTree(/*refreshGit=*/false);
            } else if (act->kind == kitui::TreeAction::Kind::Activated) {
                openFile(act->nodeId);
                mainViewMode_ = MainViewMode::Code;
                terminalFocused_ = false;
                focusedAiPanelId_.clear();
                projectTreeFocused_ = false;
                dock_.closeOverlayPanels(); // Auto-hide temporary overlays; keep docked Left panel open
            } else if (act->kind == kitui::TreeAction::Kind::RightClicked) {
                projectTreeFocused_ = true;
                openFileContextMenu(act->pointerX, act->pointerY, act->nodeId);
            }
            return true;
        }
    } else if (panelId == "panel/cmake") {
        for (const auto& p : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&p)) {
                if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                }
            }
        }
        const bool treeHasFocus = !terminalFocused_ && focusedAiPanelId_.empty() && !findBarOpen_;
        if (const auto act = cmakeTree_.handleFrame(content, frame, treeHasFocus)) {
            if (act->kind == kitui::TreeAction::Kind::ToggledFolder) {
                cmake_.toggleGroup(act->nodeId);
                refreshCMakeTree();
            } else if (act->kind == kitui::TreeAction::Kind::Activated) {
                runCMakeTask(act->nodeId);
            }
            return true;
        }
    } else if (panelId == "panel/outline") {
        for (const auto& p : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&p)) {
                if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                }
            }
        }
        const bool treeHasFocus = !terminalFocused_ && focusedAiPanelId_.empty() && !findBarOpen_;
        if (const auto act = outlineTree_.handleFrame(content, frame, treeHasFocus)) {
            const std::size_t idx = static_cast<std::size_t>(std::atoi(act->nodeId.c_str()));
            if (idx < currentOutline_.size()) {
                if (auto* tab = activeTab()) {
                    tab->editor.goToLine(currentOutline_[idx].oneBasedLine);
                    statusMessage_ = "Jumped to " + currentOutline_[idx].name;
                }
            }
            return true;
        }
    } else if (panelId == "panel/terminal") {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/terminal") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/terminal") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/terminal") slot = &dg.bottom;

        // Recompute header tab rects so clicks in the panel header work on the very first frame
        termTabRects_.clear();
        termTabCloseRects_.clear();
        termNewBtnRect_ = {};
        if (slot) {
            auto& tr = kitui::TextRenderer::instance();
            const float tabFontPx = tr.smallFontPx();
            const float maxX = slot->moveButtonRect.x - 32.0f;
            float tx = slot->headerRect.x;
            for (std::size_t i = 0; i < terminalTabs_.size(); ++i) {
                const float titleW = tr.measureWidth(terminalTabs_[i]->title, tabFontPx);
                const float tw = std::clamp(titleW + 40.0f, 88.0f, 180.0f);
                if (tx + tw > maxX && i > 0) break;
                const kitui::RectF r { tx, slot->headerRect.y, tw, slot->headerRect.h };
                const kitui::RectF closeR { r.right() - 22.0f, r.y + 4.0f, 18.0f, r.h - 8.0f };
                termTabRects_.push_back(r);
                termTabCloseRects_.push_back(closeR);
                tx += tw;
            }
            if (tx + 24.0f <= slot->moveButtonRect.x - 6.0f) {
                termNewBtnRect_ = { tx + 4.0f, slot->headerRect.y + 4.0f, 22.0f, std::max(18.0f, slot->headerRect.h - 8.0f) };
            }
        }

        bool clickedInside = false;
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (!ptr->leftClick) continue;
                const bool inHeader = slot && slot->headerRect.contains(ptr->x, ptr->y);
                const bool inContent = content.contains(ptr->x, ptr->y);
                if (!inHeader && !inContent) continue;

                terminalFocused_ = true;
                focusedAiPanelId_.clear();
                clickedInside = true;

                if (inHeader) {
                    if (termNewBtnRect_.contains(ptr->x, ptr->y)) {
                        newTerminalTab();
                        statusMessage_ = "Opened new terminal tab";
                        return true;
                    }
                    for (std::size_t i = 0; i < termTabCloseRects_.size(); ++i) {
                        if (termTabCloseRects_[i].contains(ptr->x, ptr->y)) {
                            closeTerminalTab(i);
                            return true;
                        }
                    }
                    for (std::size_t i = 0; i < termTabRects_.size(); ++i) {
                        if (termTabRects_[i].contains(ptr->x, ptr->y)) {
                            activeTerminalIndex_ = i;
                            return true;
                        }
                    }
                }
                statusMessage_ = "Terminal focused";
            }
        }
        return terminal().handleFrame(content, frame, terminalFocused_ && !findBarOpen_) || clickedInside;
    } else if (panelId.rfind("panel/ai/", 0) == 0) {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == panelId) slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == panelId) slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == panelId) slot = &dg.bottom;

        for (auto& av : aiAgentViews_) {
            if (av->panelId() != panelId) continue;
            if (slot && av->handleHeaderControls(slot->headerRect, slot->moveButtonRect, frame)) {
                dock_.setPanelHeaderTitle(
                    av->panelId(),
                    av->isCliAvailable() ? "" : (av->displayName() + " not installed"),
                    { 251, 191, 36, 255 }
                );
                return true;
            }
            bool clickedInside = false;
            for (const auto& ptrInput : frame.pointerEvents) {
                if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                    if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                        terminalFocused_ = false;
                        focusedAiPanelId_ = panelId;
                        statusMessage_ = av->displayName() + " view focused";
                        clickedInside = true;
                    }
                }
            }
            const bool focused = (focusedAiPanelId_ == panelId) && !findBarOpen_;
            return av->handleFrame(content, frame, focused) || clickedInside;
        }
    } else if (panelId == "panel/output") {
        {
            std::lock_guard<std::mutex> lock(outputMutex_);
            const float maxOutScroll = std::max(0.0f, static_cast<float>(outputLines_.size()) * 20.0f - content.h + 16.0f);
            outputScrollY_.step(maxOutScroll);
        }
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (!content.contains(ptr->x, ptr->y)) continue;
                if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
                    outputScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 20.0f);
                    return true;
                }
                if (ptr->leftClick) {
                    const std::size_t row = static_cast<std::size_t>(std::max(0.0f, (ptr->y - content.y + outputScrollY_.offset()) / 20.0f));
                    std::optional<ParsedDiagnostic> clickedDiag;
                    {
                        std::lock_guard<std::mutex> lock(outputMutex_);
                        if (row < outputLines_.size()) {
                            clickedDiag = CompletionEngine::parseCompilerDiagnostic(outputLines_[row]);
                        }
                    }
                    if (clickedDiag.has_value()) {
                        if (openFile(clickedDiag->filePath)) {
                            if (auto* tab = activeTab()) {
                                tab->editor.goToLine(clickedDiag->oneBasedLine);
                            }
                        }
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

void IdeApp::handleFrame(const kit2d::EventFrame& frame, int logicalW, int logicalH) {
    tooltip_.beginFrame();
    // Update live busy indicators on dock rail tabs (Terminal tabs + AI agent CLIs)
    {
        bool anyTermBusy = false;
        for (const auto& tt : terminalTabs_) {
            if (tt->view.isBusy()) { anyTermBusy = true; break; }
        }
        dock_.setPanelBusy("panel/terminal", anyTermBusy);
        for (const auto& av : aiAgentViews_) {
            av->tickTurnState();
            dock_.setPanelBusy(av->panelId(), av->isBusy());
        }
    }
    // Drain any incoming prompts / commands from paired phone companions (codeblast-mobile)
    processRemoteActions();
    kitui::RippleManager::instance().handlePointerFrame(frame);
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            lastMouseX_ = ptr->x;
            lastMouseY_ = ptr->y;
        }
    }

    // Lazily install native macOS system menu bar once AppKit/NSApp is live, and dispatch clicks.
    syncNativeMenuBarIfAvailable();
    if (usingNativeMenuBar_) {
        for (const auto& actId : nativeMenuBar_.drainPendingActions()) {
            executeMenuAction(actId);
        }
    }

    // Apply any completed async architecture analysis snapshot
    {
        std::lock_guard<std::mutex> lock(pendingArchMutex_);
        if (pendingArchGraph_.has_value()) {
            archView_.setGraph(std::move(*pendingArchGraph_));
            pendingArchGraph_.reset();
            statusMessage_ = "Architecture refreshed (" +
                std::to_string(archView_.graph().components.size()) + " components, " +
                std::to_string(archView_.graph().splitCandidates) + " split candidates)";
            syncRemoteSnapshot();
        }
    }

    // Apply any completed async Git status snapshot for the Files tree
    {
        std::lock_guard<std::mutex> lock(pendingGitMutex_);
        if (pendingGitSnapshot_.has_value()) {
            project_.applyGitSnapshot(std::move(*pendingGitSnapshot_));
            pendingGitSnapshot_.reset();
            projectTree_.setNodes(project_.buildTreeNodes());
        }
    }

    const auto& geom = dock_.compute({ 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });

    if (openModalOpen_) {
        handleOpenProjectModal(frame, logicalW, logicalH);
        return;
    }

    if (remoteModalOpen_) {
        handleRemoteModal(frame);
        return;
    }

    if (aiStatusModalOpen_) {
        handleAiStatusModal(frame);
        return;
    }

    if (settingsModalOpen_) {
        handleSettingsModal(frame);
        return;
    }

    if (fixPromptModalOpen_) {
        handleFixPromptModal(frame);
        return;
    }

    if (createModalOpen_) {
        handleCreateModal(frame);
        return;
    }
    if (viewsModalOpen_) {
        handleViewsModal(frame);
        return;
    }

    if (tabContextMenuOpen_) {
        handleTabContextMenu(frame);
        return;
    }

    if (fileContextMenuOpen_) {
        handleFileContextMenu(frame);
        return;
    }

    if (contextMenuOpen_) {
        handleContextMenu(frame);
        return;
    }

    // Global & Code View shortcuts: Cmd/Ctrl+S (Save), Cmd/Ctrl+F (Find), Cmd/Ctrl+, (Settings), Cmd/Ctrl + (= / + / - / 0) (Code zoom)
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->key == kit2d::Key::ControlLeft || k->key == kit2d::Key::ControlRight) {
                ctrlHeld_ = k->pressed;
                continue;
            }
            if (k->key == kit2d::Key::SuperLeft || k->key == kit2d::Key::SuperRight) {
                superHeld_ = k->pressed;
                continue;
            }
            const bool primaryMod = ctrlHeld_ || superHeld_;
            if (primaryMod && k->pressed && k->key == kit2d::Key::S) {
                saveActiveTab();
                return;
            }
            if (primaryMod && k->pressed && k->key == kit2d::Key::F) {
                executeMenuAction("act/find");
                return;
            }
            if (primaryMod && k->pressed && k->text == ',') {
                openSettingsModal();
                return;
            }
            if (primaryMod && k->pressed && mainViewMode_ == MainViewMode::Code) {
                if (k->key == kit2d::Key::Equals || k->key == kit2d::Key::Plus) {
                    kitui::TextRenderer::instance().zoomIn();
                    statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
                    return;
                }
                if (k->key == kit2d::Key::Minus) {
                    kitui::TextRenderer::instance().zoomOut();
                    statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
                    return;
                }
                if (k->key == kit2d::Key::Num0) {
                    kitui::TextRenderer::instance().resetZoom();
                    statusMessage_ = "Code font reset: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
                    return;
                }
            }
        }
    }

    // Update menu bar rects (when using in-window menu bar) and workspace Arch/Code toggle rect
    const float menuBarH = usingNativeMenuBar_ ? 0.0f : geom.topBar.h;
    const kitui::RectF menuBarRect { geom.topBar.x, geom.topBar.y, geom.topBar.w, menuBarH };
    const float contentLeft = geom.leftRail.right();

    if (!usingNativeMenuBar_) {
        float mx = contentLeft - 10.0f;
        for (auto& m : menus_) {
            const float mw = std::max(46.0f, kitui::TextRenderer::instance().measureWidth(m.label, kitui::TextRenderer::instance().smallFontPx()) + 20.0f);
            m.bounds = { mx, menuBarRect.y + 2.0f, mw, std::max(16.0f, menuBarH - 4.0f) };
            mx += mw + 2.0f;
        }
    }

    viewToggleBtnRect_ = { geom.centerArea.right() - 36.0f, geom.centerArea.y + 5.0f, 30.0f, 24.0f };
    statusRemoteBtnRect_ = { viewToggleBtnRect_.x - 36.0f, geom.centerArea.y + 5.0f, 30.0f, 24.0f };
    liveChangesBtnRect_ = { statusRemoteBtnRect_.x - 36.0f, geom.centerArea.y + 5.0f, 30.0f, 24.0f };

    // Hover tooltips for toolbar & panel header icon buttons
    if (!contextMenuOpen_ && !fileContextMenuOpen_ && !tabContextMenuOpen_ && !tabOverflowMenuOpen_ && !viewsModalOpen_ && openMenuId_.empty() &&
        !openModalOpen_ && !settingsModalOpen_ && !remoteModalOpen_ &&
        !aiStatusModalOpen_ && !fixPromptModalOpen_ && !createModalOpen_) {
        if (viewToggleBtnRect_.contains(lastMouseX_, lastMouseY_)) {
            const bool inArch = (mainViewMode_ == MainViewMode::Architecture);
            tooltip_.request(
                "tb/view_toggle", viewToggleBtnRect_, lastMouseX_, lastMouseY_,
                { inArch ? "Architecture View" : "Code View",
                  inArch ? "Click to switch to Code View" : "Click to switch to Architecture View",
                  "", theme_.accent }
            );
        } else if (statusRemoteBtnRect_.contains(lastMouseX_, lastMouseY_)) {
            const bool on = remoteBridge_.isRunning();
            tooltip_.request(
                "tb/remote", statusRemoteBtnRect_, lastMouseX_, lastMouseY_,
                { on ? "Phone Remote (Active)" : "Phone Remote",
                  on ? "Mobile companion bridge is running. Click to manage pairing."
                     : "Pair and control CodeBlast from your phone.",
                  "", on ? kit2d::Color { 74, 222, 128, 255 } : theme_.accent }
            );
        } else if (liveChangesBtnRect_.contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/live_changes_full", liveChangesBtnRect_, lastMouseX_, lastMouseY_,
                { "Live Changes (Full Screen)",
                  "Watch live AI edits and session movie replay in a full-screen side-by-side tab.",
                  "", kit2d::Color { 251, 191, 36, 255 } }
            );
        } else if (mainViewMode_ == MainViewMode::Code && !hiddenTabIndices_.empty() &&
                   tabOverflowBtnRect_.contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/tab_overflow", tabOverflowBtnRect_, lastMouseX_, lastMouseY_,
                { "Hidden Tabs (" + std::to_string(hiddenTabIndices_.size()) + ")",
                  "Click to list and jump to tabs scrolled out of view. Scroll over the tab bar to pan tabs.",
                  "", theme_.accent }
            );
        } else if (geom.left.open && geom.left.activePanelId == "panel/project" &&
                   projectFlattenBtnRect_.contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/flatten", projectFlattenBtnRect_, lastMouseX_, lastMouseY_,
                { project_.flattenPackages() ? "Flatten Packages (On)" : "Flatten Packages (Off)",
                  "Collapse single-child nested directories into compact package paths.",
                  "", theme_.accent }
            );
        } else if (mainViewMode_ == MainViewMode::Architecture && archView_.filterAllRect().contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/arch_all", archView_.filterAllRect(), lastMouseX_, lastMouseY_,
                { "Show All Components", "Display every module and class in the current scope.", "", theme_.accent }
            );
        } else if (mainViewMode_ == MainViewMode::Architecture && archView_.filterDiffRect().contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/arch_diff", archView_.filterDiffRect(), lastMouseX_, lastMouseY_,
                { "Git Diff Filter", "Show only components with uncommitted Git changes.", "", kit2d::Color { 251, 191, 36, 255 } }
            );
        } else if (mainViewMode_ == MainViewMode::Architecture && archView_.filterHotRect().contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/arch_hotspots", archView_.filterHotRect(), lastMouseX_, lastMouseY_,
                { "Hotspots Filter", "Show only complex components (split candidates, cycles, or >60-line functions).", "", theme_.danger }
            );
        } else if (mainViewMode_ == MainViewMode::Architecture && archView_.refreshBtnRect().contains(lastMouseX_, lastMouseY_)) {
            tooltip_.request(
                "tb/arch_refresh", archView_.refreshBtnRect(), lastMouseX_, lastMouseY_,
                { "Refresh Architecture", "Re-analyze workspace architecture and Git diff.", "", theme_.accent }
            );
        } else {
            const kitui::DockSlotRects* slots[3] = { &geom.left, &geom.right, &geom.bottom };
            for (const auto* sl : slots) {
                if (sl->open && sl->moveButtonRect.contains(lastMouseX_, lastMouseY_)) {
                    tooltip_.request(
                        "tb/layout:" + sl->activePanelId, sl->moveButtonRect, lastMouseX_, lastMouseY_,
                        { "Panel Layout", "Move this panel to Left, Right, or Bottom dock.", "", theme_.accent }
                    );
                    break;
                }
            }
        }
    }

    if (!usingNativeMenuBar_ && handleMenuBarFrame(frame, menuBarRect)) {
        return;
    }

    // Handle find-bar keyboard input when active
    if (findBarOpen_ && findInput_.isEditing()) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (!k->pressed) continue;
                if (k->key == kit2d::Key::Escape) {
                    findBarOpen_ = false;
                    findInput_.cancelEditing();
                    if (auto* t = activeTab()) t->editor.setSearchQuery("");
                    return;
                }
                if (k->key == kit2d::Key::Enter) {
                    if (auto* t = activeTab()) {
                        t->editor.setSearchQuery(findInput_.text());
                        t->editor.jumpToNextMatch();
                    }
                    return;
                }
                if (k->key == kit2d::Key::Backspace) {
                    findInput_.backspace();
                    if (auto* t = activeTab()) t->editor.setSearchQuery(findInput_.text());
                    return;
                }
                if (k->text >= 32 && k->text <= 126) {
                    findInput_.insertChar(k->text);
                    if (auto* t = activeTab()) t->editor.setSearchQuery(findInput_.text());
                    return;
                }
            }
        }
    }

    // If a dock splitter is actively being dragged, let DockLayout consume the drag exclusively
    // and remember/persist the new width/height as soon as the user releases it.
    if (dock_.isDraggingSplitter()) {
        dock_.handlePointerFrame(frame);
        if (!dock_.isDraggingSplitter()) {
            appearance_.leftPanelWidth = dock_.leftWidth();
            appearance_.rightPanelWidth = dock_.rightWidth();
            appearance_.bottomPanelHeight = dock_.bottomHeight();
            if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
                saveAppearanceSettings(cfgPath);
            }
        }
        return;
    }

    // Dock chrome (rails, [L>B] re-docking, [x] close, splitter drag start)
    if (dock_.handlePointerFrame(frame)) {
        const auto& updated = dock_.geometry();
        const auto isPanelActive = [&](const std::string& pid) {
            return (updated.bottom.open && updated.bottom.activePanelId == pid) ||
                   (updated.left.open && updated.left.activePanelId == pid) ||
                   (updated.right.open && updated.right.activePanelId == pid);
        };
        focusedAiPanelId_.clear();
        for (const auto& av : aiAgentViews_) {
            if (isPanelActive(av->panelId())) {
                focusedAiPanelId_ = av->panelId();
                break;
            }
        }
        terminalFocused_ = focusedAiPanelId_.empty() && isPanelActive("panel/terminal");
        projectTreeFocused_ = focusedAiPanelId_.empty() && !terminalFocused_ && isPanelActive("panel/project");
        livePanelFocused_ = focusedAiPanelId_.empty() && !terminalFocused_ && !projectTreeFocused_ && isPanelActive("panel/live_changes");
        if (livePanelFocused_ && liveChanges_) {
            liveChanges_->ensureBaselineCaptured();
        }
        const bool leftNowOpen = dock_.isSideOpen(kitui::DockSide::Left);
        if (dock_.consumeVisibilityChanged() || leftNowOpen != appearance_.leftPanelOpen) {
            syncHiddenViewsToSettings();
        }
        return;
    }

    // Hidden Tabs overflow dropdown captures clicks and Escape while open
    if (tabOverflowMenuOpen_) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (k->pressed && k->key == kit2d::Key::Escape) {
                    tabOverflowMenuOpen_ = false;
                    return;
                }
            }
        }
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (!ptr->leftClick) continue;
                if (tabOverflowBtnRect_.contains(ptr->x, ptr->y)) {
                    tabOverflowMenuOpen_ = false;
                    return;
                }
                for (std::size_t row = 0; row < tabOverflowRowRects_.size() && row < hiddenTabIndices_.size(); ++row) {
                    if (tabOverflowRowRects_[row].contains(ptr->x, ptr->y)) {
                        const std::size_t tabIdx = hiddenTabIndices_[row];
                        tabOverflowMenuOpen_ = false;
                        if (tabIdx < tabs_.size()) {
                            activeTabIndex_ = tabIdx;
                            lastVisibleTabIndex_ = static_cast<std::size_t>(-1); // force scroll into view
                            terminalFocused_ = false;
                            projectTreeFocused_ = false;
                            refreshOutlineTree();
                            refreshActiveTabDiagnostics();
                        }
                        return;
                    }
                }
                tabOverflowMenuOpen_ = false;
                if (tabOverflowMenuRect_.contains(ptr->x, ptr->y)) return;
            }
        }
    }

    // Check top toolbar, status bar, and temporary overlay auto-hide on clicking Code/Arch area
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            // Horizontal (left/right) trackpad or wheel scrolling over the tab bar pans tabs horizontally
            if (!dock_.hasAnyOpenOverlayPanel() && mainViewMode_ == MainViewMode::Code &&
                tabMaxScrollX_ > 0.0f && tabStripRect_.contains(ptr->x, ptr->y)) {
                const bool hasH = (ptr->scrollX != 0 || std::fabs(ptr->scrollDeltaX) > 1e-4f);
                const bool hasV = (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f);
                if (hasH || hasV) {
                    if (hasH) {
                        const float rawX = (std::fabs(ptr->scrollDeltaX) > 1e-4f)
                            ? ptr->scrollDeltaX
                            : static_cast<float>(ptr->scrollX);
                        tabScrollX_ = std::clamp(tabScrollX_ + rawX * 26.0f, 0.0f, tabMaxScrollX_);
                    } else {
                        const float rawY = (std::fabs(ptr->scrollDeltaY) > 1e-4f)
                            ? ptr->scrollDeltaY
                            : static_cast<float>(ptr->scrollY);
                        tabScrollX_ = std::clamp(tabScrollX_ - rawY * 32.0f, 0.0f, tabMaxScrollX_);
                    }
                    return;
                }
            }
            // Right-clicking a file/editor tab opens the tab context menu
            if (ptr->rightClick && !dock_.hasAnyOpenOverlayPanel() && mainViewMode_ == MainViewMode::Code &&
                tabStripRect_.contains(ptr->x, ptr->y)) {
                for (std::size_t i = 0; i < tabRects_.size(); ++i) {
                    if (tabRects_[i].contains(ptr->x, ptr->y)) {
                        openTabContextMenu(ptr->x, ptr->y, i);
                        return;
                    }
                }
            }
            if (ptr->leftClick) {
                if (geom.topBar.contains(ptr->x, ptr->y) && handleTopBarClick(ptr->x, ptr->y)) {
                    return;
                }
                // Clicking Hidden Tabs overflow dropdown button
                if (!dock_.hasAnyOpenOverlayPanel() && mainViewMode_ == MainViewMode::Code &&
                    !hiddenTabIndices_.empty() && tabOverflowBtnRect_.contains(ptr->x, ptr->y)) {
                    tabOverflowMenuOpen_ = !tabOverflowMenuOpen_;
                    return;
                }
                // Clicking Live Changes button next to Remote / Arch / Code on the top-right bar
                if (liveChangesBtnRect_.contains(ptr->x, ptr->y)) {
                    openLiveChangesTab();
                    return;
                }
                // Clicking Remote button next to Arch / Code on the top-right of the workspace header bar
                if (statusRemoteBtnRect_.contains(ptr->x, ptr->y)) {
                    openRemoteModal();
                    return;
                }
                // Clicking the Arch / Code toggle pinned to the top-right of the workspace header bar
                if (viewToggleBtnRect_.contains(ptr->x, ptr->y)) {
                    mainViewMode_ = (mainViewMode_ == MainViewMode::Architecture)
                        ? MainViewMode::Code
                        : MainViewMode::Architecture;
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                    statusMessage_ = (mainViewMode_ == MainViewMode::Architecture)
                        ? "Architecture View"
                        : "Code View";
                    return;
                }
                // Clicking on Code/Architecture outside any open temporary overlay auto-hides overlays (keeps docked Left open)
                if (dock_.hasAnyOpenOverlayPanel() && geom.centerArea.contains(ptr->x, ptr->y) &&
                    !dock_.containsOpenOverlayPanel(ptr->x, ptr->y)) {
                    dock_.closeOverlayPanels();
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                    projectTreeFocused_ = false;
                }
                if (!dock_.hasAnyOpenOverlayPanel() && mainViewMode_ == MainViewMode::Code &&
                    tabStripRect_.contains(ptr->x, ptr->y)) {
                    for (std::size_t i = 0; i < tabCloseRects_.size(); ++i) {
                        if (tabCloseRects_[i].contains(ptr->x, ptr->y)) {
                            closeTab(i);
                            terminalFocused_ = false;
                            projectTreeFocused_ = false;
                            return;
                        }
                    }
                    for (std::size_t i = 0; i < tabRects_.size(); ++i) {
                        if (tabRects_[i].contains(ptr->x, ptr->y)) {
                            const auto now = std::chrono::steady_clock::now();
                            const bool isDoubleClick =
                                (lastClickedTabIndex_ == i) &&
                                (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTabClickTime_).count() <= 400);
                            lastClickedTabIndex_ = isDoubleClick ? static_cast<std::size_t>(-1) : i;
                            lastTabClickTime_ = now;

                            activeTabIndex_ = i;
                            lastVisibleTabIndex_ = static_cast<std::size_t>(-1);
                            terminalFocused_ = false;
                            projectTreeFocused_ = false;
                            refreshOutlineTree();
                            refreshActiveTabDiagnostics();

                            // Double-clicking a file tab reveals and selects it in the Files view
                            if (isDoubleClick && i < tabs_.size() &&
                                tabs_[i]->kind == TabKind::Code && !tabs_[i]->filePath.empty()) {
                                const std::string nodeId = project_.revealFilePath(tabs_[i]->filePath);
                                if (!nodeId.empty()) {
                                    if (!dock_.isSideOpen(kitui::DockSide::Left)) {
                                        dock_.openPanel("panel/project");
                                        appearance_.leftPanelOpen = true;
                                        if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
                                            saveAppearanceSettings(cfgPath);
                                        }
                                    } else if (dock_.activePanelOn(kitui::DockSide::Left) != "panel/project") {
                                        dock_.openPanel("panel/project");
                                    }
                                    const auto& updatedGeom = dock_.compute({ 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });
                                    refreshProjectTree(/*refreshGit=*/false);
                                    float treeH = updatedGeom.left.contentRect.h;
                                    if (updatedGeom.right.open && updatedGeom.right.activePanelId == "panel/project") treeH = updatedGeom.right.contentRect.h;
                                    else if (updatedGeom.bottom.open && updatedGeom.bottom.activePanelId == "panel/project") treeH = updatedGeom.bottom.contentRect.h;
                                    if (projectTree_.revealNode(nodeId, treeH)) {
                                        projectTreeFocused_ = true;
                                        statusMessage_ = "Revealed in Files: " + tabs_[i]->filePath.filename().string();
                                    }
                                }
                            }
                            return;
                        }
                    }
                }
                if (geom.centerArea.contains(ptr->x, ptr->y) && !dock_.containsOpenOverlayPanel(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                    projectTreeFocused_ = false;
                    livePanelFocused_ = false;
                }
            }
        }
    }

    // Active temporary overlay panels (Bottom / Right) consume input first, even where they cover the docked Left panel
    if (geom.bottom.open && handlePanelFrame(geom.bottom.activePanelId, geom.bottom.contentRect, frame)) return;
    if (geom.right.open && handlePanelFrame(geom.right.activePanelId, geom.right.contentRect, frame)) return;
    if (dock_.hasAnyOpenOverlayPanel()) {
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (dock_.containsOpenOverlayPanel(ptr->x, ptr->y)) return;
            }
        }
    }
    if (geom.left.open && handlePanelFrame(geom.left.activePanelId, geom.left.contentRect, frame)) return;
    // Block pointer events that land inside the docked Left panel from bleeding into Code/Arch
    if (geom.left.open) {
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (dock_.containsOpenPanel(ptr->x, ptr->y)) return;
            }
        }
    }

    // Center workspace: Architecture View (primary) OR Code/Diff/History tabs
    if (mainViewMode_ == MainViewMode::Architecture) {
        if (const auto archAct = archView_.handleFrame(geom.centerArea, frame)) {
            if (archAct->kind == ArchAction::Kind::OpenFunctionCode) {
                openFunctionInCode(archAct->filePath, archAct->oneBasedLine);
            } else if (archAct->kind == ArchAction::Kind::RefreshRequested) {
                refreshArchitecture(/*async=*/true);
            } else if (archAct->kind == ArchAction::Kind::OpenSubProject) {
                if (!parentWorkspaceGraph_.has_value() && archView_.graph().isMultiProject) {
                    parentWorkspaceGraph_ = archView_.graph();
                }
                activeArchRoot_ = archAct->filePath;
                archView_.zoomOutToSystem();
                archView_.setCanReturnToWorkspace(true);
                refreshArchitectureForRoot(activeArchRoot_, /*async=*/true);
            } else if (archAct->kind == ArchAction::Kind::ReturnToWorkspace) {
                activeArchRoot_.clear();
                archView_.setCanReturnToWorkspace(false);
                archView_.zoomOutToSystem();
                if (parentWorkspaceGraph_.has_value()) {
                    archView_.setGraph(std::move(*parentWorkspaceGraph_));
                    parentWorkspaceGraph_.reset();
                } else {
                    refreshArchitecture(/*async=*/true);
                }
            } else if (archAct->kind == ArchAction::Kind::RequestFixPrompt) {
                FixTarget target;
                std::vector<std::string> lines;
                if (const auto* comp = archView_.graph().findComponent(archAct->componentId)) {
                    if (archAct->functionIndex.has_value() && *archAct->functionIndex < comp->functions.size()) {
                        target = FixPromptBuilder::fromArchFunction(*comp, comp->functions[*archAct->functionIndex]);
                    } else {
                        target = FixPromptBuilder::fromArchComponent(*comp);
                    }
                } else {
                    target.filePath = archAct->filePath;
                    target.oneBasedLine = archAct->oneBasedLine;
                    target.ruleId = "ARCH-ISSUE";
                    target.severityLabel = "WARNING";
                    target.problemSummary = "Architecture hotspot detected at " + archAct->filePath.filename().string() + ":" + std::to_string(archAct->oneBasedLine);
                    target.fixHint = "Refactor this hotspot to improve modularity and readability.";
                }
                if (!target.filePath.empty()) {
                    if (const auto content = ProjectModel::readTextFile(target.filePath)) {
                        lines = splitLinesSimple(*content);
                    }
                }
                openContextMenuForFix(archAct->pointerX, archAct->pointerY, target, std::move(lines));
            }
        }
        return;
    }

    // Active tab (Code, Diff, or Git History)
    if (auto* tab = activeTab()) {
        if (tab->kind == TabKind::Diff && tab->diffView) {
            tab->diffView->handleFrame(editorRect_, frame);
            return;
        }
        if (tab->kind == TabKind::GitHistory && tab->historyView) {
            if (const auto clickedCommit = tab->historyView->handleFrame(editorRect_, frame)) {
                openCommitDiff(*tab->historyView, *clickedCommit);
            }
            return;
        }
        if (tab->kind == TabKind::ThemeEditor && tab->themeEditor) {
            tab->themeEditor->handleFrame(editorRect_, frame, !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty());
            return;
        }
        if (tab->kind == TabKind::LiveChanges && liveChanges_) {
            liveChanges_->handleFrame(
                editorRect_, frame,
                LiveChangesView::Layout::SideBySide,
                !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty()
            );
            return;
        }
        // Right-click inside Code View -> open Fix Prompt context menu for problem at clicked line
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (ptr->rightClick && editorRect_.contains(ptr->x, ptr->y)) {
                    const std::size_t clickedLine = tab->editor.cursor().line + 1;
                    // Prefer a plugin diagnostic on or near the cursor/clicked line
                    const PluginDiagnostic* bestDiag = nullptr;
                    std::size_t bestDist = 4; // match within ±3 lines
                    for (const auto& pd : activePluginDiagnostics_) {
                        const std::size_t dist = (pd.oneBasedLine > clickedLine)
                            ? (pd.oneBasedLine - clickedLine)
                            : (clickedLine - pd.oneBasedLine);
                        if (dist < bestDist) {
                            bestDist = dist;
                            bestDiag = &pd;
                        }
                    }
                    FixTarget target;
                    if (bestDiag) {
                        target = FixPromptBuilder::fromPluginDiagnostic(*bestDiag);
                    } else if (!activePluginDiagnostics_.empty()) {
                        target = FixPromptBuilder::fromPluginDiagnostic(activePluginDiagnostics_.front());
                    } else {
                        target.filePath = tab->filePath.empty() ? std::filesystem::path(tab->title) : tab->filePath;
                        target.oneBasedLine = clickedLine;
                        target.oneBasedCol = tab->editor.cursor().col + 1;
                        target.ruleId = "CB-FIX";
                        target.severityLabel = "INFO";
                        target.problemSummary = "Inspect and fix potential issue at line " + std::to_string(clickedLine) + ".";
                        target.fixHint = "Check for bugs, edge cases, clarity, and maintainability.";
                    }
                    openContextMenuForFix(ptr->x, ptr->y, target, tab->editor.lines());
                    return;
                }
            }
        }

        // Apply plugin diagnostics + any compiler build diagnostics matching this file
        {
            std::vector<kitui::DiagnosticMarker> fileDiags;
            for (const auto& pd : activePluginDiagnostics_) {
                fileDiags.push_back({
                    pd.oneBasedLine > 0 ? pd.oneBasedLine - 1 : 0,
                    pd.oneBasedCol > 0 ? pd.oneBasedCol - 1 : 0,
                    pd.severity,
                    pd.message,
                    pd.ruleId,
                    0
                });
            }
            std::lock_guard<std::mutex> lock(outputMutex_);
            for (const auto& d : diagnostics_) {
                if (!tab->filePath.empty() && d.filePath.find(tab->title) != std::string::npos) {
                    fileDiags.push_back({
                        d.oneBasedLine > 0 ? d.oneBasedLine - 1 : 0,
                        d.oneBasedCol > 0 ? d.oneBasedCol - 1 : 0,
                        d.severity,
                        d.message,
                        "compiler",
                        0
                    });
                }
            }
            tab->editor.setDiagnostics(std::move(fileDiags));
        }

        const std::size_t prevLines = tab->editor.lines().size();
        if (tab->editor.handleFrame(editorRect_, frame, !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty())) {
            if (tab->editor.lines().size() != prevLines) {
                refreshOutlineTree();
                refreshActiveTabDiagnostics();
            }
        }

        // Surface rich hover tooltip for hovered diagnostic markers (gutter dots & underlines)
        if (!contextMenuOpen_ && !fileContextMenuOpen_ && openMenuId_.empty() &&
            !openModalOpen_ && !settingsModalOpen_ && !remoteModalOpen_ &&
            !aiStatusModalOpen_ && !fixPromptModalOpen_ && !createModalOpen_) {
            if (const auto& hd = tab->editor.hoveredDiagnostic(); hd.has_value() && !hd->markers.empty()) {
                const auto& primary = hd->markers.front();
                auto sevRank = [](kitui::DiagnosticSeverity s) { return static_cast<int>(s); };
                kitui::DiagnosticSeverity topSev = primary.severity;
                for (const auto& m : hd->markers) {
                    if (sevRank(m.severity) > sevRank(topSev)) topSev = m.severity;
                }

                const auto sevLabel = [](kitui::DiagnosticSeverity s) -> const char* {
                    switch (s) {
                    case kitui::DiagnosticSeverity::Error:   return "Error";
                    case kitui::DiagnosticSeverity::Warning: return "Warning";
                    case kitui::DiagnosticSeverity::Info:    return "Info";
                    }
                    return "Diagnostic";
                };
                const auto sevColor = [&](kitui::DiagnosticSeverity s) -> kit2d::Color {
                    switch (s) {
                    case kitui::DiagnosticSeverity::Error:   return theme_.danger;
                    case kitui::DiagnosticSeverity::Warning: return { 251, 191, 36, 255 };
                    case kitui::DiagnosticSeverity::Info:    return theme_.accent;
                    }
                    return theme_.accent;
                };

                kitui::TooltipContent tc;
                tc.accentColor = sevColor(topSev);
                if (hd->markers.size() == 1) {
                    tc.title = sevLabel(primary.severity);
                    if (!primary.source.empty()) {
                        tc.title += "  [" + primary.source + "]";
                    }
                    tc.body = primary.message;
                } else {
                    tc.title = std::to_string(hd->markers.size()) + " Diagnostics";
                    for (std::size_t k = 0; k < hd->markers.size(); ++k) {
                        const auto& m = hd->markers[k];
                        if (k > 0) tc.body += "\n";
                        tc.body += std::string(sevLabel(m.severity));
                        if (!m.source.empty()) tc.body += " [" + m.source + "]";
                        tc.body += ": " + m.message;
                    }
                }
                tc.footer = "Line " + std::to_string(primary.line + 1) +
                            ", Col " + std::to_string(primary.col + 1) +
                            "  •  Right-click to Ask AI to fix";

                const std::string key = "diag:" + tab->title + ":" +
                    std::to_string(primary.line) + ":" + std::to_string(primary.col) +
                    ":" + std::to_string(hd->markers.size());
                tooltip_.request(key, hd->anchorRect, hd->pointerX, hd->pointerY, std::move(tc));
            }
        }
    }
}

bool IdeApp::executeMenuAction(const std::string& actionId) {
    openMenuId_.clear();
    hoveredMenuItemId_.clear();
    openSubmenuId_.clear();
    hoveredSubmenuItemId_.clear();

    if (actionId == "act/open") { openProjectModal(); return true; }
    if (actionId == "act/new_tab") { newScratchTab(); mainViewMode_ = MainViewMode::Code; terminalFocused_ = false; return true; }
    if (actionId == "act/save") { saveActiveTab(); return true; }
    if (actionId == "act/close_tab") { if (!tabs_.empty()) closeTab(activeTabIndex_); return true; }
    if (actionId == "act/settings") { openSettingsModal(); return true; }
    if (actionId == "act/open_settings_file") {
        if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(cfgPath, ec)) {
                saveAppearanceSettings(cfgPath);
            }
            openFile(cfgPath);
            mainViewMode_ = MainViewMode::Code;
            statusMessage_ = "Opened settings file: " + cfgPath.string();
        }
        return true;
    }
    if (actionId == "act/find") {
        mainViewMode_ = MainViewMode::Code;
        findBarOpen_ = !findBarOpen_;
        if (findBarOpen_) findInput_.beginEditing("find", activeTab() ? activeTab()->editor.searchQuery() : "");
        else { findInput_.cancelEditing(); if (auto* t = activeTab()) t->editor.setSearchQuery(""); }
        return true;
    }
    if (actionId == "act/font_inc") {
        kitui::TextRenderer::instance().zoomIn();
        statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
        return true;
    }
    if (actionId == "act/font_dec") {
        kitui::TextRenderer::instance().zoomOut();
        statusMessage_ = "Code font: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
        return true;
    }
    if (actionId == "act/font_reset") {
        kitui::TextRenderer::instance().resetZoom();
        statusMessage_ = "Code font reset: " + std::to_string(static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()))) + "px";
        return true;
    }
    if (actionId == "act/view_arch") { mainViewMode_ = MainViewMode::Architecture; terminalFocused_ = false; focusedAiPanelId_.clear(); return true; }
    if (actionId == "act/views_modal") { openViewsModal(); return true; }
    if (actionId == "act/view_code") { mainViewMode_ = MainViewMode::Code; terminalFocused_ = false; focusedAiPanelId_.clear(); return true; }
    if (actionId == "act/toggle_project") { dock_.togglePanel("panel/project"); return true; }
    if (actionId == "act/toggle_terminal") { dock_.togglePanel("panel/terminal"); return true; }
    if (actionId == "act/toggle_cmake") { dock_.togglePanel("panel/cmake"); return true; }
    if (actionId == "act/toggle_outline") { dock_.togglePanel("panel/outline"); return true; }
    if (actionId == "act/toggle_output") { dock_.togglePanel("panel/output"); return true; }
    if (actionId == "act/theme_dark") {
        AppearanceSettings next = appearance_;
        next.themePreset = kitui::ThemePreset::Dark;
        applyAppearanceSettings(next, /*persist=*/true);
        statusMessage_ = "Theme switched to Dark";
        return true;
    }
    if (actionId == "act/theme_light") {
        AppearanceSettings next = appearance_;
        next.themePreset = kitui::ThemePreset::Light;
        applyAppearanceSettings(next, /*persist=*/true);
        statusMessage_ = "Theme switched to White (Light)";
        return true;
    }
    if (actionId == "act/theme_carbon") {
        AppearanceSettings next = appearance_;
        next.themePreset = kitui::ThemePreset::Carbon;
        applyAppearanceSettings(next, /*persist=*/true);
        statusMessage_ = "Theme switched to Carbon";
        return true;
    }
    if (actionId == "act/theme_editor") {
        openThemeEditorTab();
        return true;
    }
    if (actionId == "act/build") { triggerBuild(); return true; }
    if (actionId == "act/cmake_reload") { runCMakeTask("cmake/task/reload"); return true; }
    if (actionId == "act/arch_refresh") { refreshArchitecture(/*async=*/true); return true; }
    if (actionId == "act/open_remote") { openRemoteModal(); return true; }
    if (actionId == "act/new_terminal") {
        dock_.openPanel("panel/terminal");
        newTerminalTab();
        terminalFocused_ = true;
        focusedAiPanelId_.clear();
        statusMessage_ = "Opened new terminal tab";
        return true;
    }
    if (actionId.rfind("act/install_agent/", 0) == 0) {
        const std::string aid = actionId.substr(18);
        if (auto* av = findAiAgentView(aid)) {
            dock_.openPanel(av->panelId());
            terminalFocused_ = false;
            focusedAiPanelId_ = av->panelId();
            av->installCli();
            statusMessage_ = "Installing " + av->displayName() + " CLI in terminal...";
            return true;
        }
    }
    if (actionId.rfind("act/restart_agent/", 0) == 0) {
        const std::string aid = actionId.substr(18);
        if (auto* av = findAiAgentView(aid)) {
            dock_.openPanel(av->panelId());
            terminalFocused_ = false;
            focusedAiPanelId_ = av->panelId();
            av->restart();
            statusMessage_ = "Restarted " + av->displayName() + " terminal";
            return true;
        }
    }
    if (actionId.rfind("act/refresh_agent/", 0) == 0) {
        const std::string aid = actionId.substr(18);
        if (auto* av = findAiAgentView(aid)) {
            av->checkCliAvailability();
            av->refreshUsage();
            dock_.setPanelHeaderTitle(
                av->panelId(),
                av->isCliAvailable() ? "" : (av->displayName() + " not installed"),
                { 251, 191, 36, 255 }
            );
            if (av->isCliAvailable()) {
                av->restart();
            }
            statusMessage_ = av->displayName() + ": " + av->compactUsageLabel();
            return true;
        }
    }
    if (actionId.rfind("act/agent_status/", 0) == 0) {
        const std::string aid = actionId.substr(17);
        openAiStatusModal(aid);
        return true;
    }
    if (actionId.rfind("act/ai_agent/", 0) == 0) {
        const std::string aid = actionId.substr(13);
        if (auto* av = findAiAgentView(aid)) {
            dock_.openPanel(av->panelId());
            terminalFocused_ = false;
            focusedAiPanelId_ = av->panelId();
            av->refreshUsage();
            statusMessage_ = "Opened " + av->displayName() + " view";
            return true;
        }
    }
    return false;
}

bool IdeApp::handleMenuBarFrame(const kit2d::EventFrame& frame, kitui::RectF menuBar) {
    auto closeAllMenus = [&]() {
        openMenuId_.clear();
        hoveredMenuItemId_.clear();
        openSubmenuId_.clear();
        hoveredSubmenuItemId_.clear();
    };

    if (!openMenuId_.empty()) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (k->pressed && k->key == kit2d::Key::Escape) {
                    closeAllMenus();
                    return true;
                }
            }
        }
    }

    auto findItemById = [&](const std::string& id) -> const MenuItemDef* {
        for (const auto& m : menus_) {
            if (m.id != openMenuId_) continue;
            for (const auto& it : m.items) {
                if (it.id == id) return &it;
            }
        }
        return nullptr;
    };

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;

        // Hover switching across top-level menus when a menu is already open
        if (!openMenuId_.empty() && menuBar.contains(ptr->x, ptr->y)) {
            for (const auto& m : menus_) {
                if (m.bounds.contains(ptr->x, ptr->y)) {
                    if (openMenuId_ != m.id) {
                        openMenuId_ = m.id;
                        openSubmenuId_.clear();
                        hoveredSubmenuItemId_.clear();
                    }
                    break;
                }
            }
        }

        // Track hovered item inside open dropdown and cascading submenu
        if (!openMenuId_.empty()) {
            hoveredSubmenuItemId_.clear();
            bool inSubmenu = false;
            if (!openSubmenuId_.empty() && openSubmenuRect_.contains(ptr->x, ptr->y)) {
                inSubmenu = true;
                for (const auto& sr : openSubmenuItemRects_) {
                    if (sr.rect.contains(ptr->x, ptr->y)) {
                        hoveredSubmenuItemId_ = sr.id;
                        break;
                    }
                }
            }

            if (!inSubmenu) {
                hoveredMenuItemId_.clear();
                for (const auto& ir : openMenuItemRects_) {
                    if (ir.rect.contains(ptr->x, ptr->y)) {
                        hoveredMenuItemId_ = ir.id;
                        if (const auto* item = findItemById(ir.id); item && !item->submenu.empty()) {
                            openSubmenuId_ = item->id;
                        } else {
                            openSubmenuId_.clear();
                        }
                        break;
                    }
                }
            }
        }

        if (ptr->leftClick) {
            // Clicking a top-level menu header toggles it
            if (menuBar.contains(ptr->x, ptr->y)) {
                for (const auto& m : menus_) {
                    if (m.bounds.contains(ptr->x, ptr->y)) {
                        if (openMenuId_ == m.id) {
                            closeAllMenus();
                        } else {
                            openMenuId_ = m.id;
                            hoveredMenuItemId_.clear();
                            openSubmenuId_.clear();
                            hoveredSubmenuItemId_.clear();
                        }
                        return true;
                    }
                }
                closeAllMenus();
                return true;
            }

            // Clicking inside open submenu executes its action
            if (!openMenuId_.empty() && !openSubmenuId_.empty()) {
                for (const auto& sr : openSubmenuItemRects_) {
                    if (sr.rect.contains(ptr->x, ptr->y)) {
                        executeMenuAction(sr.id);
                        return true;
                    }
                }
            }

            // Clicking inside open dropdown either toggles submenu or executes item
            if (!openMenuId_.empty()) {
                for (const auto& ir : openMenuItemRects_) {
                    if (ir.rect.contains(ptr->x, ptr->y)) {
                        if (const auto* item = findItemById(ir.id); item && !item->submenu.empty()) {
                            openSubmenuId_ = item->id;
                            return true;
                        }
                        executeMenuAction(ir.id);
                        return true;
                    }
                }
                closeAllMenus();
                return true;
            }
        }
    }
    return !openMenuId_.empty();
}

void IdeApp::syncNativeMenuBarIfAvailable() {
    if (nativeMenuAttempted_) return;
    if (!NativeMenuBar::isAvailable()) return;
    nativeMenuAttempted_ = true;

    auto convertItems = [](const auto& self, const std::vector<MenuItemDef>& src) -> std::vector<NativeMenuItem> {
        std::vector<NativeMenuItem> out;
        out.reserve(src.size());
        for (const auto& it : src) {
            NativeMenuItem ni;
            ni.id = it.id;
            ni.label = it.label;
            ni.shortcut = it.shortcut;
            ni.separator = it.separator;
            if (!it.submenu.empty()) {
                ni.submenu = self(self, it.submenu);
            }
            out.push_back(std::move(ni));
        }
        return out;
    };

    std::vector<NativeTopMenu> nativeMenus;
    nativeMenus.reserve(menus_.size());
    for (const auto& m : menus_) {
        NativeTopMenu nm;
        nm.id = m.id;
        nm.label = m.label;
        nm.items = convertItems(convertItems, m.items);
        nativeMenus.push_back(std::move(nm));
    }

    if (nativeMenuBar_.install(nativeMenus)) {
        usingNativeMenuBar_ = true;
        dock_.setTopBarHeight(0.0f); // Native macOS system menu bar; zero wasted top toolbar
        const std::string name = project_.root().filename().string();
        NativeMenuBar::setWindowTitle(name.empty() ? "CodeBlast" : ("CodeBlast - " + name));
    }
}

void IdeApp::renderTopBar(kit2d::Graphics& g, kitui::RectF bar) {
    if (usingNativeMenuBar_ || bar.h <= 0.0f) return;

    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(bar));

    auto& tr = kitui::TextRenderer::instance();
    const float contentLeft = dock_.geometry().leftRail.right();
    const float menuFontPx = tr.smallFontPx();
    const float menuLineH = tr.lineHeight(menuFontPx);

    float mx = contentLeft - 10.0f;
    for (auto& m : menus_) {
        const float mw = std::max(46.0f, tr.measureWidth(m.label, menuFontPx) + 20.0f);
        m.bounds = { mx, bar.y + 2.0f, mw, std::max(16.0f, bar.h - 4.0f) };
        const bool isOpen = (openMenuId_ == m.id);
        if (isOpen) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(m.bounds));
            setColor(g, theme_.focusRing);
            g.drawRect(kitui::draw::toIntRect(m.bounds));
        }
        tr.drawTextFitted(
            g, m.label,
            m.bounds.x + 10.0f,
            m.bounds.y + (m.bounds.h - menuLineH) * 0.5f,
            m.bounds.w - 12.0f,
            menuFontPx,
            isOpen ? theme_.textPrimary : theme_.textSecondary
        );
        mx += mw + 2.0f;
    }
}

void IdeApp::renderMenuDropdown(kit2d::Graphics& g, int logicalW, int logicalH) {
    openMenuItemRects_.clear();
    openSubmenuItemRects_.clear();
    openSubmenuRect_ = {};
    if (usingNativeMenuBar_ || openMenuId_.empty()) return;

    const TopMenuDef* activeMenu = nullptr;
    for (const auto& m : menus_) {
        if (m.id == openMenuId_) { activeMenu = &m; break; }
    }
    if (!activeMenu) return;

    const float menuW = 248.0f;
    const float rowH = 28.0f;
    const float sepH = 9.0f;
    float totalH = 8.0f;
    for (const auto& it : activeMenu->items) {
        totalH += it.separator ? sepH : rowH;
    }

    const float x = std::clamp(activeMenu->bounds.x, 4.0f, std::max(4.0f, static_cast<float>(logicalW) - menuW - 4.0f));
    const float y = activeMenu->bounds.bottom() + 2.0f;
    const float clampedH = std::min(totalH, static_cast<float>(logicalH) - y - 8.0f);
    openMenuDropdownRect_ = { x, y, menuW, clampedH };

    kitui::draw::drawElevation(g, theme_, openMenuDropdownRect_, 6.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(openMenuDropdownRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(openMenuDropdownRect_));

    const MenuItemDef* openSubParent = nullptr;
    kitui::RectF openSubParentRect {};

    float ry = y + 4.0f;
    for (const auto& it : activeMenu->items) {
        if (it.separator) {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ x + 8.0f, ry + 4.0f, menuW - 16.0f, 1.0f }));
            ry += sepH;
            continue;
        }
        const kitui::RectF r { x + 4.0f, ry, menuW - 8.0f, rowH - 2.0f };
        openMenuItemRects_.push_back({ it.id, r });
        const bool hovered = (hoveredMenuItemId_ == it.id) || (!openSubmenuId_.empty() && openSubmenuId_ == it.id);
        if (hovered) {
            setColor(g, theme_.surfaceSelected);
            g.fillRect(kitui::draw::toIntRect(r));
        }
        kitui::draw::drawTextFitted(
            g, it.label,
            static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 6,
            static_cast<int>(r.w) - 72, 1,
            theme_.textPrimary
        );
        if (!it.shortcut.empty()) {
            const int sx = !it.submenu.empty()
                ? static_cast<int>(r.right()) - 18
                : static_cast<int>(r.right()) - 58;
            kitui::draw::drawTextFitted(
                g, it.shortcut,
                sx, static_cast<int>(r.y) + 6,
                !it.submenu.empty() ? 14 : 52, 1,
                !it.submenu.empty() ? theme_.accent : theme_.textDisabled
            );
        }
        if (!it.submenu.empty() && openSubmenuId_ == it.id) {
            openSubParent = &it;
            openSubParentRect = r;
        }
        ry += rowH;
    }

    // Render cascading submenu if a parent tool item is hovered/selected
    if (openSubParent && !openSubParent->submenu.empty()) {
        const float subW = 228.0f;
        float subH = 8.0f;
        for (const auto& sit : openSubParent->submenu) {
            subH += sit.separator ? sepH : rowH;
        }
        float sx = openMenuDropdownRect_.right() - 2.0f;
        if (sx + subW > static_cast<float>(logicalW) - 4.0f) {
            sx = std::max(4.0f, openMenuDropdownRect_.x - subW + 2.0f);
        }
        const float sy = std::clamp(openSubParentRect.y - 4.0f, 4.0f, std::max(4.0f, static_cast<float>(logicalH) - subH - 8.0f));
        openSubmenuRect_ = { sx, sy, subW, subH };

        kitui::draw::drawElevation(g, theme_, openSubmenuRect_, 6.0f, kitui::ElevationEdge::All);
        setColor(g, theme_.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(openSubmenuRect_));
        setColor(g, theme_.focusRing);
        g.drawRect(kitui::draw::toIntRect(openSubmenuRect_));

        float sry = sy + 4.0f;
        for (const auto& sit : openSubParent->submenu) {
            if (sit.separator) {
                setColor(g, theme_.border);
                g.fillRect(kitui::draw::toIntRect({ sx + 8.0f, sry + 4.0f, subW - 16.0f, 1.0f }));
                sry += sepH;
                continue;
            }
            const kitui::RectF sr { sx + 4.0f, sry, subW - 8.0f, rowH - 2.0f };
            openSubmenuItemRects_.push_back({ sit.id, sr });
            if (hoveredSubmenuItemId_ == sit.id) {
                setColor(g, theme_.surfaceSelected);
                g.fillRect(kitui::draw::toIntRect(sr));
            }
            kitui::draw::drawTextFitted(
                g, sit.label,
                static_cast<int>(sr.x) + 10, static_cast<int>(sr.y) + 6,
                static_cast<int>(sr.w) - 20, 1,
                theme_.textPrimary
            );
            sry += rowH;
        }
    }
}

void IdeApp::renderCenterWorkspace(kit2d::Graphics& g, kitui::RectF area) {
    viewToggleBtnRect_ = { area.right() - 36.0f, area.y + 5.0f, 30.0f, 24.0f };
    statusRemoteBtnRect_ = { viewToggleBtnRect_.x - 36.0f, area.y + 5.0f, 30.0f, 24.0f };
    liveChangesBtnRect_ = { statusRemoteBtnRect_.x - 36.0f, area.y + 5.0f, 30.0f, 24.0f };
    auto drawIconToolbarBtn = [&](kitui::RectF r, kitui::IconId icon, bool highlighted, kit2d::Color iconCol) {
        const bool hovered = r.contains(lastMouseX_, lastMouseY_);
        setColor(g, highlighted ? theme_.surfaceSelected : (hovered ? theme_.surfaceElevated : theme_.badgeBg));
        g.fillRect(kitui::draw::toIntRect(r));
        kitui::draw::drawRipple(g, theme_, r);
        setColor(g, (highlighted || hovered) ? theme_.focusRing : theme_.border);
        g.drawRect(kitui::draw::toIntRect(r));
        const float icoSz = 16.0f;
        kitui::IconAtlas::instance().draw(
            g, icon,
            r.x + (r.w - icoSz) * 0.5f,
            r.y + (r.h - icoSz) * 0.5f,
            icoSz, iconCol
        );
    };
    auto drawViewToggle = [&]() {
        const bool liveActive = dock_.isSideOpen(kitui::DockSide::Left) &&
            dock_.activePanelOn(kitui::DockSide::Left) == "panel/live_changes";
        const bool hasChanges = liveChanges_ && liveChanges_->changedFileCount() > 0;
        drawIconToolbarBtn(
            liveChangesBtnRect_,
            kitui::IconId::ToolbarDiff,
            liveActive,
            (liveActive || hasChanges) ? kit2d::Color { 251, 191, 36, 255 } : theme_.textPrimary
        );
        const bool remoteOn = remoteBridge_.isRunning();
        drawIconToolbarBtn(
            statusRemoteBtnRect_,
            kitui::IconId::ToolbarRemote,
            remoteOn,
            remoteOn ? kit2d::Color { 74, 222, 128, 255 } : theme_.textPrimary
        );
        const bool inArch = (mainViewMode_ == MainViewMode::Architecture);
        drawIconToolbarBtn(
            viewToggleBtnRect_,
            inArch ? kitui::IconId::ToolbarArch : kitui::IconId::ToolbarCode,
            true,
            theme_.accent
        );
    };

    if (mainViewMode_ == MainViewMode::Architecture) {
        archView_.render(g, theme_, area);
        drawViewToggle();
        return;
    }

    setColor(g, theme_.background);
    g.fillRect(kitui::draw::toIntRect(area));

    // When no tabs are open, render a clean, unbroken dark editor surface (no empty tab bar or placeholder text).
    if (tabs_.empty()) {
        tabRects_.clear();
        tabCloseRects_.clear();
        hiddenTabIndices_.clear();
        tabStripRect_ = {};
        tabOverflowBtnRect_ = {};
        tabOverflowMenuOpen_ = false;
        tabScrollX_ = 0.0f;
        tabMaxScrollX_ = 0.0f;
        editorRect_ = area;
        setColor(g, theme_.border);
        g.fillRect(kitui::draw::toIntRect({ area.x, area.y, area.w, 1.0f }));
        g.fillRect(kitui::draw::toIntRect({ area.right() - 1.0f, area.y, 1.0f, area.h }));
        g.fillRect(kitui::draw::toIntRect({ area.x, area.bottom() - 1.0f, area.w, 1.0f }));
        if (!dock_.isSideOpen(kitui::DockSide::Left)) {
            g.fillRect(kitui::draw::toIntRect({ area.x, area.y, 1.0f, area.h }));
        }
        drawViewToggle();
        return;
    }

    // Editor tab bar (VS Code / Antigravity connected tab style, clipped before action buttons)
    const float tabBarH = 34.0f;
    const kitui::RectF tabBar { area.x, area.y, area.w, tabBarH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(tabBar));
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ tabBar.x, tabBar.bottom() - 1.0f, tabBar.w, 1.0f }));

    tabRects_.clear();
    tabCloseRects_.clear();
    hiddenTabIndices_.clear();
    auto& tr = kitui::TextRenderer::instance();
    const float tabFontPx = tr.smallFontPx();
    const float tabLineH = tr.lineHeight(tabFontPx);

    // Measure all tab widths upfront so we know whether scrolling + overflow dropdown are needed
    std::vector<float> tabWidths;
    tabWidths.reserve(tabs_.size());
    float totalTabsW = 0.0f;
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        const std::string title = t->editor.isDirty() ? ("* " + t->title) : t->title;
        const float tw = std::clamp(tr.measureWidth(title, tabFontPx) + 42.0f, 88.0f, 220.0f);
        tabWidths.push_back(tw);
        totalTabsW += tw;
    }

    const float rightActionsLeft = liveChangesBtnRect_.x - 8.0f;
    const float availNoOverflowW = std::max(0.0f, rightActionsLeft - tabBar.x);
    const bool hasOverflow = (totalTabsW > availNoOverflowW + 0.5f);
    if (hasOverflow) {
        tabOverflowBtnRect_ = { liveChangesBtnRect_.x - 44.0f, tabBar.y + 5.0f, 36.0f, 24.0f };
        tabStripRect_ = { tabBar.x, tabBar.y, std::max(0.0f, tabOverflowBtnRect_.x - 6.0f - tabBar.x), tabBarH };
        tabMaxScrollX_ = std::max(0.0f, totalTabsW - tabStripRect_.w);
    } else {
        tabOverflowBtnRect_ = {};
        tabOverflowMenuOpen_ = false;
        tabStripRect_ = { tabBar.x, tabBar.y, availNoOverflowW, tabBarH };
        tabMaxScrollX_ = 0.0f;
        tabScrollX_ = 0.0f;
    }

    // Automatically scroll active tab into view when switching or opening a tab
    if (hasOverflow && activeTabIndex_ < tabWidths.size() && lastVisibleTabIndex_ != activeTabIndex_) {
        float tabStart = 0.0f;
        for (std::size_t i = 0; i < activeTabIndex_; ++i) tabStart += tabWidths[i];
        const float tabEnd = tabStart + tabWidths[activeTabIndex_];
        if (tabStart < tabScrollX_) {
            tabScrollX_ = tabStart;
        } else if (tabEnd > tabScrollX_ + tabStripRect_.w) {
            tabScrollX_ = tabEnd - tabStripRect_.w;
        }
        lastVisibleTabIndex_ = activeTabIndex_;
    }
    tabScrollX_ = std::clamp(tabScrollX_, 0.0f, tabMaxScrollX_);

    const kit2d::Rect tabClip = kitui::draw::toIntRect(tabStripRect_);
    g.setClipRect(&tabClip);

    float tx = tabStripRect_.x - tabScrollX_;
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        const bool active = (i == activeTabIndex_);
        const std::string title = t->editor.isDirty() ? ("* " + t->title) : t->title;
        const float tw = tabWidths[i];
        const kitui::RectF r { tx, tabBar.y, tw, tabBarH };
        const kitui::RectF closeR { r.right() - 22.0f, r.y + 4.0f, 18.0f, r.h - 8.0f };
        tabRects_.push_back(r);
        tabCloseRects_.push_back(closeR);

        // Track tabs that are partially or fully outside the visible tab strip for the overflow dropdown
        if (hasOverflow && (r.x < tabStripRect_.x - 1.0f || r.right() > tabStripRect_.right() + 1.0f)) {
            hiddenTabIndices_.push_back(i);
        }

        if (r.right() > tabStripRect_.x && r.x < tabStripRect_.right()) {
            if (active) {
                // Active tab merges seamlessly into the dark editor canvas below (no bottom border)
                setColor(g, theme_.background);
                g.fillRect(kitui::draw::toIntRect(r));
                setColor(g, theme_.border);
                g.fillRect(kitui::draw::toIntRect({ r.x, r.y, r.w, 1.0f }));
                // Skip left border on the first tab when adjacent to the docked Left splitter to avoid a 2px double seam
                if (i > 0 || !dock_.isSideOpen(kitui::DockSide::Left) || tabScrollX_ > 0.5f) {
                    g.fillRect(kitui::draw::toIntRect({ r.x, r.y, 1.0f, r.h }));
                }
                g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y, 1.0f, r.h }));
            } else if (i + 1 != activeTabIndex_) {
                // Only draw the subtle inactive divider when the next tab isn't the active tab (which draws its own left border)
                setColor(g, theme_.border);
                g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y + 7.0f, 1.0f, r.h - 14.0f }));
            }

            const float textY = r.y + (r.h - tabLineH) * 0.5f;
            tr.drawTextFitted(g, title, r.x + 12.0f, textY, tw - 36.0f, tabFontPx, active ? theme_.textPrimary : theme_.textSecondary);
            const bool tabHovered = !dock_.hasAnyOpenOverlayPanel() && tabStripRect_.contains(lastMouseX_, lastMouseY_) &&
                r.contains(lastMouseX_, lastMouseY_);
            if (tabHovered) {
                const bool closeHovered = closeR.contains(lastMouseX_, lastMouseY_);
                drawTabCloseButton(g, theme_, closeR, closeHovered, active);
            }
        }
        tx += tw;
    }

    g.setClipRect(nullptr);

    // Subtle right-edge overflow dropdown button showing hidden tab count
    if (hasOverflow && !hiddenTabIndices_.empty()) {
        const bool hov = tabOverflowBtnRect_.contains(lastMouseX_, lastMouseY_);
        setColor(g, tabOverflowMenuOpen_ ? theme_.surfaceSelected : (hov ? theme_.surfaceElevated : theme_.badgeBg));
        g.fillRect(kitui::draw::toIntRect(tabOverflowBtnRect_));
        setColor(g, (tabOverflowMenuOpen_ || hov) ? theme_.focusRing : theme_.border);
        g.drawRect(kitui::draw::toIntRect(tabOverflowBtnRect_));
        const std::string cnt = std::to_string(hiddenTabIndices_.size());
        tr.drawTextFitted(
            g, cnt,
            tabOverflowBtnRect_.x + 5.0f,
            tabOverflowBtnRect_.y + (tabOverflowBtnRect_.h - tabLineH) * 0.5f,
            16.0f, tabFontPx,
            tabOverflowMenuOpen_ ? theme_.accent : theme_.textPrimary
        );
        kitui::IconAtlas::instance().draw(
            g, kitui::IconId::ChevronDown,
            tabOverflowBtnRect_.right() - 15.0f,
            tabOverflowBtnRect_.y + (tabOverflowBtnRect_.h - 12.0f) * 0.5f,
            12.0f,
            tabOverflowMenuOpen_ ? theme_.accent : theme_.textSecondary
        );
    }

    float editorTop = tabBar.bottom();

    // Subtle breadcrumb bar right below the connected tab strip (for Code tabs)
    if (const auto* tab = activeTab(); tab && tab->kind == TabKind::Code) {
        const float crumbH = 24.0f;
        const kitui::RectF crumbRect { area.x, editorTop, area.w, crumbH };
        setColor(g, theme_.background);
        g.fillRect(kitui::draw::toIntRect(crumbRect));

        std::string crumb = project_.root().filename().string();
        if (!tab->filePath.empty()) {
            std::error_code ec;
            const auto rel = std::filesystem::relative(tab->filePath, project_.root(), ec);
            const auto& displayPath = (!ec && !rel.empty()) ? rel : tab->filePath.filename();
            for (const auto& part : displayPath) {
                const std::string s = part.string();
                if (s.empty() || s == "." || s == "/") continue;
                if (!crumb.empty()) crumb += "  >  ";
                crumb += s;
            }
        } else if (!tab->title.empty()) {
            if (!crumb.empty()) crumb += "  >  ";
            crumb += tab->title;
        }
        tr.drawTextFitted(
            g, crumb,
            crumbRect.x + 12.0f,
            crumbRect.y + (crumbH - tabLineH) * 0.5f,
            std::max(0.0f, crumbRect.w - 24.0f),
            tabFontPx,
            theme_.textSecondary
        );
        editorTop = crumbRect.bottom();
    }

    if (findBarOpen_) {
        findBarRect_ = { area.x + 10.0f, editorTop + 4.0f, std::min(360.0f, area.w - 20.0f), 32.0f };
        kitui::draw::drawTextField(g, theme_, findBarRect_, "Find", findInput_.text(), "type to search...", true, true, true);
        editorTop = findBarRect_.bottom() + 4.0f;
    }

    editorRect_ = { area.x, editorTop, area.w, std::max(0.0f, area.bottom() - editorTop) };
    if (auto* tab = activeTab()) {
        if (tab->kind == TabKind::Diff && tab->diffView) {
            kitui::Theme diffTheme = theme_;
            if (activeCustomTheme_.has_value()) {
                diffTheme.syntax = activeCustomTheme_->paletteForLanguage(tab->diffView->languageId());
            }
            tab->diffView->render(g, diffTheme, editorRect_);
        } else if (tab->kind == TabKind::GitHistory && tab->historyView) {
            tab->historyView->render(g, theme_, editorRect_);
        } else if (tab->kind == TabKind::ThemeEditor && tab->themeEditor) {
            tab->themeEditor->render(g, theme_, editorRect_);
        } else if (tab->kind == TabKind::LiveChanges && liveChanges_) {
            liveChanges_->render(
                g, theme_, editorRect_,
                LiveChangesView::Layout::SideBySide,
                !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty()
            );
        } else {
            kitui::Theme editorTheme = theme_;
            if (activeCustomTheme_.has_value()) {
                editorTheme.syntax = activeCustomTheme_->paletteForLanguage(tab->editor.languageId());
            }
            tab->editor.render(g, editorTheme, editorRect_, !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty());
        }
    } else {
        kitui::draw::drawTextFitted(
            g,
            "No open files. Click a file in Project or press New.",
            static_cast<int>(editorRect_.x) + 24,
            static_cast<int>(editorRect_.y) + 24,
            static_cast<int>(editorRect_.w) - 48,
            2,
            theme_.textSecondary
        );
    }

    // Frame the editor canvas cleanly on right and bottom (and left only when no docked Left panel)
    // starting at tabBar.bottom() - 1 so it meets the tab bar divider seamlessly.
    const float frameTop = tabBar.bottom() - 1.0f;
    const float frameH = std::max(0.0f, area.bottom() - frameTop);
    setColor(g, theme_.border);
    if (!dock_.isSideOpen(kitui::DockSide::Left)) {
        g.fillRect(kitui::draw::toIntRect({ area.x, frameTop, 1.0f, frameH }));
    }
    g.fillRect(kitui::draw::toIntRect({ area.right() - 1.0f, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ area.x, area.bottom() - 1.0f, area.w, 1.0f }));
    drawViewToggle();
}

void IdeApp::renderPanelContent(kit2d::Graphics& g, const std::string& panelId, kitui::RectF content) {
    if (panelId == "panel/live_changes") {
        if (liveChanges_) {
            const bool hasFocus = livePanelFocused_ && !terminalFocused_ && focusedAiPanelId_.empty() && !findBarOpen_;
            liveChanges_->render(g, theme_, content, LiveChangesView::Layout::Stacked, hasFocus);
        }
        return;
    }
    if (panelId == "panel/project") {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/project") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/project") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/project") slot = &dg.bottom;
        if (slot) {
            const float btnW = 28.0f;
            projectFlattenBtnRect_ = { slot->moveButtonRect.x - btnW - 6.0f, slot->moveButtonRect.y, btnW, slot->moveButtonRect.h };
            const bool active = project_.flattenPackages();
            setColor(g, active ? theme_.surfaceSelected : theme_.badgeBg);
            g.fillRect(kitui::draw::toIntRect(projectFlattenBtnRect_));
            kitui::draw::drawRipple(g, theme_, projectFlattenBtnRect_);
            setColor(g, active ? theme_.focusRing : theme_.border);
            g.drawRect(kitui::draw::toIntRect(projectFlattenBtnRect_));
            const float icoSz = std::min(15.0f, std::min(projectFlattenBtnRect_.w, projectFlattenBtnRect_.h) - 4.0f);
            kitui::IconAtlas::instance().draw(
                g,
                kitui::IconId::ToolbarFlatten,
                projectFlattenBtnRect_.x + (projectFlattenBtnRect_.w - icoSz) * 0.5f,
                projectFlattenBtnRect_.y + (projectFlattenBtnRect_.h - icoSz) * 0.5f,
                icoSz,
                active ? theme_.accent : theme_.textSecondary
            );
        }
        projectTree_.render(g, theme_, content);
    } else if (panelId == "panel/cmake") {
        cmakeTree_.render(g, theme_, content);
    } else if (panelId == "panel/outline") {
        outlineTree_.render(g, theme_, content);
    } else if (panelId == "panel/terminal") {
        // Render terminal body first, then draw connected tabs in the header so the active tab
        // seamlessly covers the 1px header divider and merges into the terminal canvas below.
        terminal().render(g, theme_, content, terminalFocused_ && !findBarOpen_);

        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/terminal") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/terminal") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/terminal") slot = &dg.bottom;

        termTabRects_.clear();
        termTabCloseRects_.clear();
        termNewBtnRect_ = {};
        if (slot) {
            auto& tr = kitui::TextRenderer::instance();
            const float tabFontPx = tr.smallFontPx();
            const float tabLineH = tr.lineHeight(tabFontPx);
            const float maxX = slot->moveButtonRect.x - 32.0f;
            float tx = slot->headerRect.x;

            for (std::size_t i = 0; i < terminalTabs_.size(); ++i) {
                const bool active = (i == activeTerminalIndex_);
                const float titleW = tr.measureWidth(terminalTabs_[i]->title, tabFontPx);
                const float tw = std::clamp(titleW + 40.0f, 88.0f, 180.0f);
                if (tx + tw > maxX && i > 0) break;
                const kitui::RectF r { tx, slot->headerRect.y, tw, slot->headerRect.h };
                const kitui::RectF closeR { r.right() - 22.0f, r.y + 4.0f, 18.0f, r.h - 8.0f };
                termTabRects_.push_back(r);
                termTabCloseRects_.push_back(closeR);

                if (active) {
                    // Active tab merges seamlessly into the terminal canvas below (no bottom border)
                    setColor(g, theme_.background);
                    g.fillRect(kitui::draw::toIntRect({ r.x + 1.0f, r.y + 1.0f, std::max(0.0f, r.w - 2.0f), r.h + 1.0f }));
                    setColor(g, theme_.panelBorder);
                    g.fillRect(kitui::draw::toIntRect({ r.x, r.y, r.w, 1.0f }));
                    g.fillRect(kitui::draw::toIntRect({ r.x, r.y, 1.0f, r.h + 1.0f }));
                    g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y, 1.0f, r.h + 1.0f }));
                } else {
                    setColor(g, theme_.border);
                    g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y + 6.0f, 1.0f, r.h - 12.0f }));
                }
                kitui::draw::drawRipple(g, theme_, r);

                const float textY = r.y + (r.h - tabLineH) * 0.5f;
                const bool busy = terminalTabs_[i]->view.isBusy();
                if (busy) {
                    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()
                    ).count();
                    const int phase = static_cast<int>((ms / 130) % 4);
                    static constexpr float kDx[4] = { 0.0f, 2.5f, 0.0f, -2.5f };
                    static constexpr float kDy[4] = { -2.5f, 0.0f, 2.5f, 0.0f };
                    const float scx = r.x + 11.0f;
                    const float scy = r.centerY();
                    for (int sp = 0; sp < 4; ++sp) {
                        const int dist = (phase - sp + 4) % 4;
                        const std::uint8_t al = (dist == 0) ? 255 : ((dist == 1) ? 165 : ((dist == 2) ? 95 : 45));
                        setColor(g, { theme_.accent.r, theme_.accent.g, theme_.accent.b, al });
                        g.fillRect(kitui::draw::toIntRect({ scx + kDx[sp] - 1.0f, scy + kDy[sp] - 1.0f, 2.5f, 2.5f }));
                    }
                }
                const float titleX = r.x + (busy ? 20.0f : 10.0f);
                tr.drawTextFitted(g, terminalTabs_[i]->title, titleX, textY, tw - (busy ? 44.0f : 34.0f), tabFontPx, active ? theme_.textPrimary : theme_.textSecondary);
                drawTabCloseButton(g, theme_, closeR, closeR.contains(lastMouseX_, lastMouseY_), active);
                tx += tw;
            }

            if (tx + 24.0f <= slot->moveButtonRect.x - 6.0f) {
                termNewBtnRect_ = { tx + 4.0f, slot->headerRect.y + 4.0f, 24.0f, std::max(18.0f, slot->headerRect.h - 8.0f) };
                const bool hov = termNewBtnRect_.contains(lastMouseX_, lastMouseY_);
                setColor(g, hov ? theme_.surfaceSelected : theme_.badgeBg);
                g.fillRect(kitui::draw::toIntRect(termNewBtnRect_));
                kitui::draw::drawRipple(g, theme_, termNewBtnRect_);
                setColor(g, hov ? theme_.focusRing : theme_.border);
                g.drawRect(kitui::draw::toIntRect(termNewBtnRect_));
                const float icoSz = 14.0f;
                kitui::IconAtlas::instance().draw(
                    g, kitui::IconId::ToolbarPlus,
                    termNewBtnRect_.x + (termNewBtnRect_.w - icoSz) * 0.5f,
                    termNewBtnRect_.y + (termNewBtnRect_.h - icoSz) * 0.5f,
                    icoSz, theme_.textPrimary
                );
            }
        }
    } else if (panelId.rfind("panel/ai/", 0) == 0) {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == panelId) slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == panelId) slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == panelId) slot = &dg.bottom;

        for (auto& av : aiAgentViews_) {
            if (av->panelId() == panelId) {
                av->render(g, theme_, content, (focusedAiPanelId_ == panelId) && !findBarOpen_);
                if (slot) {
                    // Draw a single connected tab in the header (no bottom border, blue theme_.border)
                    // merging seamlessly with the AI terminal canvas below just like coding tabs.
                    auto& tr = kitui::TextRenderer::instance();
                    const float tabFontPx = tr.smallFontPx();
                    const float tabLineH = tr.lineHeight(tabFontPx);
                    const bool installed = av->isCliAvailable();
                    const std::string tabLabel = installed
                        ? av->displayName()
                        : (av->displayName() + " not installed");
                    const float rightLimit = installed
                        ? (slot->moveButtonRect.x - 42.0f)
                        : (slot->moveButtonRect.x - (av->canAutoInstall() ? 202.0f : 114.0f));
                    const float maxTabW = std::max(88.0f, rightLimit - slot->headerRect.x);
                    const bool busy = av->isBusy();
                    const float tw = std::min(maxTabW, std::max(96.0f, tr.measureWidth(tabLabel, tabFontPx) + (busy ? 38.0f : 26.0f)));
                    const kitui::RectF r { slot->headerRect.x, slot->headerRect.y, tw, slot->headerRect.h };

                    setColor(g, theme_.background);
                    g.fillRect(kitui::draw::toIntRect({ r.x + 1.0f, r.y + 1.0f, std::max(0.0f, r.w - 2.0f), r.h + 1.0f }));
                    setColor(g, theme_.panelBorder);
                    g.fillRect(kitui::draw::toIntRect({ r.x, r.y, r.w, 1.0f }));
                    g.fillRect(kitui::draw::toIntRect({ r.x, r.y, 1.0f, r.h + 1.0f }));
                    g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y, 1.0f, r.h + 1.0f }));

                    if (busy) {
                        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()
                        ).count();
                        const int phase = static_cast<int>((ms / 130) % 4);
                        static constexpr float kDx[4] = { 0.0f, 2.5f, 0.0f, -2.5f };
                        static constexpr float kDy[4] = { -2.5f, 0.0f, 2.5f, 0.0f };
                        const float scx = r.x + 12.0f;
                        const float scy = r.centerY();
                        const auto ac = av->accentColor();
                        for (int sp = 0; sp < 4; ++sp) {
                            const int dist = (phase - sp + 4) % 4;
                            const std::uint8_t al = (dist == 0) ? 255 : ((dist == 1) ? 165 : ((dist == 2) ? 95 : 45));
                            setColor(g, { ac.r, ac.g, ac.b, al });
                            g.fillRect(kitui::draw::toIntRect({ scx + kDx[sp] - 1.0f, scy + kDy[sp] - 1.0f, 2.5f, 2.5f }));
                        }
                    }

                    const kit2d::Color labelCol = installed
                        ? theme_.textPrimary
                        : kit2d::Color { 251, 191, 36, 255 };
                    tr.drawTextFitted(
                        g, tabLabel,
                        r.x + (busy ? 22.0f : 12.0f),
                        r.y + (r.h - tabLineH) * 0.5f,
                        std::max(20.0f, r.w - (busy ? 30.0f : 20.0f)),
                        tabFontPx,
                        labelCol
                    );

                    av->renderHeaderControls(g, theme_, slot->headerRect, slot->moveButtonRect);
                }
                break;
            }
        }
    } else if (panelId == "panel/output") {
        const kit2d::Rect clip = kitui::draw::toIntRect(content);
        g.setClipRect(&clip);
        std::lock_guard<std::mutex> lock(outputMutex_);
        const float rowH = 20.0f;
        for (std::size_t i = 0; i < outputLines_.size(); ++i) {
            const float y = content.y + 6.0f + static_cast<float>(i) * rowH - outputScrollY_.offset();
            if (y + rowH < content.y || y > content.bottom()) continue;
            kit2d::Color col = theme_.textSecondary;
            if (outputLines_[i].find("error:") != std::string::npos) col = theme_.danger;
            else if (outputLines_[i].find("warning:") != std::string::npos) col = { 251, 191, 36, 255 };
            else if (outputLines_[i].find("succeeded") != std::string::npos) col = { 134, 239, 172, 255 };
            kitui::draw::drawTextFitted(g, outputLines_[i], static_cast<int>(content.x) + 10, static_cast<int>(y), static_cast<int>(content.w) - 20, 1, col);
        }
        g.setClipRect(nullptr);
    }
}

void IdeApp::renderTabOverflowMenu(kit2d::Graphics& g, int logicalW, int logicalH) {
    tabOverflowRowRects_.clear();
    tabOverflowMenuRect_ = {};
    if (!tabOverflowMenuOpen_ || hiddenTabIndices_.empty() || tabOverflowBtnRect_.w <= 0.0f) return;

    auto& tr = kitui::TextRenderer::instance();
    const float fontPx = tr.smallFontPx();
    const float lineH = tr.lineHeight(fontPx);
    const float rowH = 26.0f;
    const float hdrH = 22.0f;
    const std::size_t maxRows = std::min<std::size_t>(hiddenTabIndices_.size(), 16);
    const float menuW = 248.0f;
    const float menuH = hdrH + static_cast<float>(maxRows) * rowH + 8.0f;
    const float mx = std::clamp(tabOverflowBtnRect_.right() - menuW, 8.0f, std::max(8.0f, static_cast<float>(logicalW) - menuW - 8.0f));
    const float my = std::clamp(tabOverflowBtnRect_.bottom() + 4.0f, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - menuH - 8.0f));
    tabOverflowMenuRect_ = { mx, my, menuW, menuH };

    kitui::draw::drawElevation(g, theme_, tabOverflowMenuRect_, 8.0f, kitui::ElevationEdge::All);
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(tabOverflowMenuRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(tabOverflowMenuRect_));

    const std::string hdr = "Hidden Tabs (" + std::to_string(hiddenTabIndices_.size()) + ")";
    tr.drawTextFitted(g, hdr, mx + 10.0f, my + (hdrH - lineH) * 0.5f, menuW - 20.0f, fontPx, theme_.textDisabled);
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ mx + 1.0f, my + hdrH, menuW - 2.0f, 1.0f }));

    for (std::size_t r = 0; r < maxRows; ++r) {
        const std::size_t idx = hiddenTabIndices_[r];
        if (idx >= tabs_.size()) continue;
        const auto& t = tabs_[idx];
        const bool isActive = (idx == activeTabIndex_);
        const kitui::RectF rowR { mx + 4.0f, my + hdrH + 4.0f + static_cast<float>(r) * rowH, menuW - 8.0f, rowH - 2.0f };
        tabOverflowRowRects_.push_back(rowR);

        const bool hov = rowR.contains(lastMouseX_, lastMouseY_);
        if (hov || isActive) {
            setColor(g, hov ? theme_.surfaceSelected : theme_.surface);
            g.fillRect(kitui::draw::toIntRect(rowR));
        }
        if (isActive) {
            setColor(g, theme_.accent);
            g.fillRect(kitui::draw::toIntRect({ rowR.x, rowR.y + 3.0f, 3.0f, rowR.h - 6.0f }));
        }

        const auto ico = kitui::IconAtlas::iconForFileName(t->title);
        kitui::IconAtlas::instance().draw(
            g, ico,
            rowR.x + 8.0f, rowR.y + (rowR.h - 14.0f) * 0.5f, 14.0f,
            kitui::IconAtlas::defaultColor(ico, theme_)
        );
        const std::string label = t->editor.isDirty() ? ("* " + t->title) : t->title;
        tr.drawTextFitted(
            g, label,
            rowR.x + 26.0f, rowR.y + (rowR.h - lineH) * 0.5f,
            rowR.w - 34.0f, fontPx,
            isActive ? theme_.textPrimary : theme_.textSecondary
        );
    }
}

void IdeApp::render(kit2d::Graphics& g, int logicalW, int logicalH) {
    const auto& geom = dock_.compute({ 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });
    renderTopBar(g, geom.topBar);
    dock_.renderRails(g, theme_);
    // Center workspace fills the space next to any docked panels
    renderCenterWorkspace(g, geom.centerArea);
    // Docked panels (Left) render side-by-side beneath floating overlays
    dock_.renderDockedChrome(g, theme_);
    if (geom.left.open && !dock_.isSideOverlay(kitui::DockSide::Left)) {
        renderPanelContent(g, geom.left.activePanelId, geom.left.contentRect);
    }
    if (geom.right.open && !dock_.isSideOverlay(kitui::DockSide::Right)) {
        renderPanelContent(g, geom.right.activePanelId, geom.right.contentRect);
    }
    if (geom.bottom.open && !dock_.isSideOverlay(kitui::DockSide::Bottom)) {
        renderPanelContent(g, geom.bottom.activePanelId, geom.bottom.contentRect);
    }
    // Floating overlay panels (Bottom / Right) draw cleanly ON TOP of both Files and Code/Architecture views
    dock_.renderOverlayChrome(g, theme_);
    if (geom.left.open && dock_.isSideOverlay(kitui::DockSide::Left)) {
        renderPanelContent(g, geom.left.activePanelId, geom.left.contentRect);
    }
    if (geom.right.open && dock_.isSideOverlay(kitui::DockSide::Right)) {
        renderPanelContent(g, geom.right.activePanelId, geom.right.contentRect);
    }
    if (geom.bottom.open && dock_.isSideOverlay(kitui::DockSide::Bottom)) {
        renderPanelContent(g, geom.bottom.activePanelId, geom.bottom.contentRect);
    }
    dock_.renderOverlays(g, theme_);
    renderMenuDropdown(g, logicalW, logicalH);
    renderTabOverflowMenu(g, logicalW, logicalH);
    renderOpenProjectModal(g, logicalW, logicalH);
    renderRemoteModal(g, logicalW, logicalH);
    renderAiStatusModal(g, logicalW, logicalH);
    renderSettingsModal(g, logicalW, logicalH);
    renderFixPromptModal(g, logicalW, logicalH);
    renderContextMenu(g, logicalW, logicalH);
    renderFileContextMenu(g, logicalW, logicalH);
    renderTabContextMenu(g, logicalW, logicalH);
    renderCreateModal(g, logicalW, logicalH);
    renderViewsModal(g, logicalW, logicalH);
    tooltip_.render(g, theme_, { 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });
}

} // namespace codeblast
