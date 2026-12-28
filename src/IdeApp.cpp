#include "IdeApp.hpp"

#include "LanguageAnalyzer.hpp"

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
    dock_.registerPanel({ "panel/terminal", "Terminal", "TRM", kitui::DockSide::Bottom });
    dock_.registerPanel({ "panel/output", "Build & Problems", "OUT", kitui::DockSide::Bottom });
    dock_.registerPanel({ "panel/cmake", "CMake", "CMK", kitui::DockSide::Right });
    dock_.registerPanel({ "panel/outline", "Outline", "SYM", kitui::DockSide::Right });
    dock_.setTopBarHeight(62.0f);  // 26px Window Menu Bar + 36px Compact Toolbar
    dock_.setSideHeaderInset(33.0f); // Overlap the 1px bottom border of the 34px workspace tab/top bar
    dock_.setOverlayMode(true);    // Panels are temporary overlays floating over Code/Arch
    dock_.setLeftWidth(appearance_.leftPanelWidth);
    dock_.setRightWidth(appearance_.rightPanelWidth);
    dock_.setBottomHeight(appearance_.bottomPanelHeight);
    dock_.closeAllPanels();        // Start clean with full-bleed Architecture/Code view
    terminalFocused_ = false;

    // Minimal primary toolbar: single Arch/Code switch on left, Remote on right.
    // All other actions (Build, AI Terminal, Find, Settings, etc.) live in the Window Menu Bar.
    toolbarButtons_ = {
        { "tb/view_toggle", "View: Arch", kitui::ButtonVariant::Primary, {} },
        { "tb/remote", "Remote", kitui::ButtonVariant::Secondary, {} },
    };

    menus_ = {
        { "menu/file", "File", {}, {
            { "act/open", "Open Project...", "", false },
            { "act/new_tab", "New Scratch Tab", "", false },
            { "act/save", "Save", "", false },
            { "act/close_tab", "Close Active Tab", "", false },
            { "", "", "", true },
            { "act/settings", "Settings...", "Ctrl+,", false },
        }},
        { "menu/edit", "Edit", {}, {
            { "act/find", "Find in File...", "", false },
            { "", "", "", true },
            { "act/font_inc", "Increase Code Font", "Ctrl++", false },
            { "act/font_dec", "Decrease Code Font", "Ctrl+-", false },
            { "act/font_reset", "Reset Code Font", "Ctrl+0", false },
        }},
        { "menu/view", "View", {}, {
            { "act/view_arch", "Architecture View", "", false },
            { "act/view_code", "Code View", "", false },
            { "", "", "", true },
            { "act/toggle_project", "Toggle Files Panel", "", false },
            { "act/toggle_terminal", "Toggle Terminal", "", false },
            { "act/toggle_cmake", "Toggle CMake Panel", "", false },
            { "act/toggle_outline", "Toggle Outline Panel", "", false },
            { "act/toggle_output", "Toggle Build & Problems", "", false },
            { "", "", "", true },
            { "act/theme_dark", "Theme: Dark", "", false },
            { "act/theme_light", "Theme: White (Light)", "", false },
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

    // Load persisted appearance settings (theme, default font sizes, line height)
    if (const auto cfgPath = defaultAppearanceConfigPath(); !cfgPath.empty()) {
        loadAppearanceSettings(cfgPath);
    }
    applyAppearanceSettings(appearance_, /*persist=*/false);

    project_.setRoot(workspaceRoot);
    // Dynamically load all .dylib / .so / .dll language, architecture, diagnostics & AI agent plugins
#ifdef CODEBLAST_DEFAULT_PLUGINS_DIR
    plugins_.loadFromDirectory(CODEBLAST_DEFAULT_PLUGINS_DIR);
#endif
    // Auto-register a dockable AI Agent View for every loaded AI Agent plugin (Antigravity, Codex, etc.)
    std::size_t toolInsertIdx = 0;
    for (const auto* agentPlugin : plugins_.aiAgentPlugins()) {
        if (!agentPlugin) continue;
        auto view = std::make_unique<AiAgentView>(*agentPlugin, project_.root());
        dock_.registerPanel({ view->panelId(), view->displayName(), view->badge(), kitui::DockSide::Bottom });
        // Group all actions for each AI tool under a single submenu in Tools (e.g. Antigravity >, Codex >)
        for (auto& m : menus_) {
            if (m.id == "menu/tools") {
                MenuItemDef toolGroup;
                toolGroup.id = "sub/tool/" + view->agentId();
                toolGroup.label = view->displayName();
                toolGroup.shortcut = ">";
                toolGroup.submenu.push_back({ "act/ai_agent/" + view->agentId(), "Open Terminal", "", false, {} });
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
        aiAgentViews_.push_back(std::move(view));
    }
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

    // Open a welcome scratch tab so the editor is immediately usable even on empty folders.
    newScratchTab();
    if (auto* tab = activeTab()) {
        tab->editor.setText(
            "#include <iostream>\n"
            "#include <string>\n"
            "#include <vector>\n\n"
            "namespace demo {\n\n"
            "class Greeter {\n"
            "public:\n"
            "    void sayHello(const std::string& name) const {\n"
            "        std::cout << \"Hello from CodeBlast, \" << name << \"!\\n\";\n"
            "    }\n"
            "};\n\n"
            "} // namespace demo\n\n"
            "int main() {\n"
            "    demo::Greeter greeter;\n"
            "    greeter.sayHello(\"Developer\");\n"
            "    return 0;\n"
            "}\n"
        );
        tab->editor.markSaved();
    }
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
    syncRemoteSnapshot();
}

IdeApp::~IdeApp() {
    remoteBridge_.stop();
    for (auto& tt : terminalTabs_) {
        tt->view.stop();
    }
    buildJobs_.cancelAll();
}

kitui::TerminalView& IdeApp::terminal() noexcept {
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
    // 1. Plugin-driven syntax styling (editor itself stays plain-text core)
    editor.setStyleProvider([this, &editor](std::size_t, std::string_view line) {
        if (const auto* langPlugin = plugins_.findLanguagePluginById(editor.languageId())) {
            return plugins_.highlightLine(*langPlugin, line);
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

    // 3. Plugin-driven autocomplete with strict priority ranking (local functions ALWAYS first)
    editor.setCompletionProvider([this, &editor](
        const std::vector<std::string>& lines,
        kitui::TextPos cursor,
        std::string_view prefix
    ) {
        std::vector<kitui::CompletionItem> merged;
        auto mergeItem = [&](kitui::CompletionItem item) {
            auto it = std::find_if(merged.begin(), merged.end(),
                [&](const kitui::CompletionItem& existing) { return existing.label == item.label; });
            if (it == merged.end()) {
                merged.push_back(std::move(item));
            } else if (item.priority > it->priority) {
                *it = std::move(item);
            }
        };

        // 3a. Language plugin completions (local functions = 1000, local types = 750, locals = 650, APIs = 150, keywords = 50)
        if (const auto* langPlugin = plugins_.findLanguagePluginById(editor.languageId())) {
            for (auto& pi : plugins_.completionsForContext(*langPlugin, lines, cursor, prefix)) {
                mergeItem(std::move(pi));
            }
        }

        // 3b. Cross-file workspace identifiers + built-in fallback (lower priority than local functions)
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

        // 3c. Rank strictly by priority tier first (local functions always on top), then prefix match quality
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
    if (!tab) return;
    const std::filesystem::path p = tab->filePath.empty() ? std::filesystem::path(tab->title) : tab->filePath;
    activePluginDiagnostics_ = plugins_.runDiagnosticsPlugins(p, tab->editor.lines());
}

void IdeApp::refreshProjectTree() {
    projectTree_.setNodes(project_.buildTreeNodes());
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

void IdeApp::refreshOutlineTree() {
    auto* tab = activeTab();
    if (!tab) {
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
        if (!tabs_[i]->filePath.empty() && tabs_[i]->filePath == path) {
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
    if (!tab) return false;
    if (tab->filePath.empty()) {
        tab->filePath = project_.root() / tab->title;
    }
    if (!ProjectModel::writeTextFile(tab->filePath, tab->editor.text())) {
        statusMessage_ = "Save failed: " + tab->filePath.string();
        return false;
    }
    tab->editor.markSaved();
    statusMessage_ = "Saved " + tab->filePath.filename().string();
    refreshProjectTree();
    refreshArchitecture(/*async=*/true);
    return true;
}

void IdeApp::closeTab(std::size_t index) {
    if (index >= tabs_.size()) return;
    tabs_.erase(tabs_.begin() + static_cast<std::ptrdiff_t>(index));
    if (tabs_.empty()) {
        activeTabIndex_ = 0;
    } else if (activeTabIndex_ >= tabs_.size()) {
        activeTabIndex_ = tabs_.size() - 1;
    }
    refreshOutlineTree();
    refreshActiveTabDiagnostics();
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

    project_.setRoot(workspaceRoot);
    refreshProjectTree();
    cmake_.reload(project_.root());
    refreshCMakeTree();
    refreshOutlineTree();
    parentWorkspaceGraph_.reset();
    activeArchRoot_.clear();
    archView_.setCanReturnToWorkspace(false);
    archView_.zoomOutToSystem();
    refreshArchitecture(/*async=*/true);

    for (auto& tt : terminalTabs_) {
        tt->view.stop();
        tt->view.start(project_.root().string());
    }
    if (terminalTabs_.empty()) {
        newTerminalTab("Terminal 1");
    }
    for (auto& av : aiAgentViews_) {
        av->setWorkspaceRoot(project_.root());
    }
    mainViewMode_ = MainViewMode::Architecture;
    terminalFocused_ = false;
    closeProjectModal();
    statusMessage_ = "Opened project: " + project_.root().filename().string() + "  (analyzing architecture...)";
    return true;
}

void IdeApp::openProjectModal() {
    openModalOpen_ = true;
    terminalFocused_ = false;
    openPathInput_.beginEditing("open/path", project_.root().string());
    projectCandidates_.clear();

    // Populate sibling folders in parent directory for one-click project switching
    std::error_code ec;
    const auto parent = project_.root().parent_path();
    if (!parent.empty() && std::filesystem::is_directory(parent, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(parent, ec)) {
            if (ec) break;
            std::error_code e2;
            if (!entry.is_directory(e2)) continue;
            const std::string name = entry.path().filename().string();
            if (name.empty() || name[0] == '.') continue;

            std::string badge = "DIR";
            if (std::filesystem::exists(entry.path() / "CMakeLists.txt", e2)) badge = "CMK";
            else if (std::filesystem::exists(entry.path() / ".git", e2)) badge = "GIT";
            projectCandidates_.push_back({ entry.path(), name, badge, {} });
        }
        std::sort(projectCandidates_.begin(), projectCandidates_.end(),
            [](const ProjectCandidate& a, const ProjectCandidate& b) { return a.name < b.name; });
    }
}

void IdeApp::closeProjectModal() {
    openModalOpen_ = false;
    openPathInput_.cancelEditing();
}

bool IdeApp::handleOpenProjectModal(const kit2d::EventFrame& frame) {
    if (!openModalOpen_) return false;

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                closeProjectModal();
                return true;
            }
            if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                openWorkspace(openPathInput_.text());
                return true;
            }
            if (k->key == kit2d::Key::Backspace) {
                openPathInput_.backspace();
                return true;
            }
            if (k->text >= 32 && k->text <= 126) {
                openPathInput_.insertChar(k->text);
                return true;
            }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (openCancelBtnRect_.contains(ptr->x, ptr->y) || !openModalRect_.contains(ptr->x, ptr->y)) {
                closeProjectModal();
                return true;
            }
            if (openConfirmBtnRect_.contains(ptr->x, ptr->y)) {
                openWorkspace(openPathInput_.text());
                return true;
            }
            for (const auto& cand : projectCandidates_) {
                if (cand.rect.contains(ptr->x, ptr->y)) {
                    openWorkspace(cand.path);
                    return true;
                }
            }
        }
    }
    return true; // Modal traps all input while open
}

void IdeApp::renderOpenProjectModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!openModalOpen_) return;

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(720.0f, static_cast<float>(logicalW) - 64.0f);
    const float dlgH = std::min(520.0f, static_cast<float>(logicalH) - 64.0f);
    openModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW,
        dlgH
    };

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(openModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(openModalRect_));

    kitui::draw::drawTextFitted(
        g, "Open Project Folder",
        static_cast<int>(openModalRect_.x) + 20,
        static_cast<int>(openModalRect_.y) + 16,
        static_cast<int>(dlgW) - 40, 2, theme_.textPrimary
    );

    openPathRect_ = { openModalRect_.x + 20.0f, openModalRect_.y + 52.0f, dlgW - 40.0f, 38.0f };
    kitui::draw::drawTextField(
        g, theme_, openPathRect_, "Path", openPathInput_.text(), "/path/to/project", true, true, true
    );

    kitui::draw::drawTextFitted(
        g, "Quick Open (click any sibling project):",
        static_cast<int>(openModalRect_.x) + 20,
        static_cast<int>(openPathRect_.bottom()) + 14,
        static_cast<int>(dlgW) - 40, 1, theme_.accent
    );

    const float listTop = openPathRect_.bottom() + 34.0f;
    const float listBottom = openModalRect_.bottom() - 62.0f;
    const float colW = (dlgW - 52.0f) * 0.5f;
    const float rowH = 34.0f;
    const std::size_t maxPerCol = static_cast<std::size_t>(std::max(1.0f, (listBottom - listTop) / (rowH + 6.0f)));

    for (std::size_t i = 0; i < projectCandidates_.size() && i < maxPerCol * 2; ++i) {
        const std::size_t col = i / maxPerCol;
        const std::size_t row = i % maxPerCol;
        auto& cand = projectCandidates_[i];
        cand.rect = {
            openModalRect_.x + 20.0f + static_cast<float>(col) * (colW + 12.0f),
            listTop + static_cast<float>(row) * (rowH + 6.0f),
            colW,
            rowH
        };
        const bool isCurrent = (cand.path == project_.root());
        setColor(g, isCurrent ? theme_.surfaceSelected : theme_.surface);
        g.fillRect(kitui::draw::toIntRect(cand.rect));
        setColor(g, isCurrent ? theme_.accent : theme_.border);
        g.drawRect(kitui::draw::toIntRect(cand.rect));

        setColor(g, theme_.badgeBg);
        g.fillRect({ static_cast<int>(cand.rect.x) + 8, static_cast<int>(cand.rect.y) + 8, 30, 18 });
        kitui::draw::drawTextFitted(g, cand.badge, static_cast<int>(cand.rect.x) + 12, static_cast<int>(cand.rect.y) + 13, 24, 1, theme_.accent);
        kitui::draw::drawTextFitted(g, cand.name, static_cast<int>(cand.rect.x) + 46, static_cast<int>(cand.rect.y) + 12, static_cast<int>(colW) - 54, 1, theme_.textPrimary);
    }

    openConfirmBtnRect_ = { openModalRect_.right() - 220.0f, openModalRect_.bottom() - 48.0f, 96.0f, 34.0f };
    openCancelBtnRect_ = { openModalRect_.right() - 114.0f, openModalRect_.bottom() - 48.0f, 94.0f, 34.0f };
    kitui::draw::drawButton(g, theme_, openConfirmBtnRect_, "Open", kitui::ButtonVariant::Primary, false, true);
    kitui::draw::drawButton(g, theme_, openCancelBtnRect_, "Cancel", kitui::ButtonVariant::Secondary, false, true);
}

std::filesystem::path IdeApp::defaultAppearanceConfigPath() const {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "codeblast" / "appearance.cfg";
    }
    return {};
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
    appearance_.codeFontPx = std::clamp(std::round(settings.codeFontPx), 10.0f, 24.0f);
    appearance_.uiFontPx = std::clamp(std::round(settings.uiFontPx), 10.0f, 18.0f);
    appearance_.lineHeightMultiplier = std::clamp(std::round(settings.lineHeightMultiplier * 20.0f) / 20.0f, 1.00f, 2.00f);
    appearance_.fixPromptPrefix = settings.fixPromptPrefix.empty()
        ? std::string(FixPromptBuilder::kDefaultPrefix)
        : settings.fixPromptPrefix;
    appearance_.leftPanelWidth = std::clamp(settings.leftPanelWidth, 180.0f, 1100.0f);
    appearance_.rightPanelWidth = std::clamp(settings.rightPanelWidth, 180.0f, 1100.0f);
    appearance_.bottomPanelHeight = std::clamp(settings.bottomPanelHeight, 130.0f, 760.0f);

    dock_.setLeftWidth(appearance_.leftPanelWidth);
    dock_.setRightWidth(appearance_.rightPanelWidth);
    dock_.setBottomHeight(appearance_.bottomPanelHeight);

    theme_ = kitui::Theme::forPreset(appearance_.themePreset, kitui::DeviceFormFactor::Desktop);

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
    out << "theme=" << kitui::Theme::presetKey(appearance_.themePreset) << "\n";
    out << "code_font_px=" << static_cast<int>(std::lround(appearance_.codeFontPx)) << "\n";
    out << "ui_font_px=" << static_cast<int>(std::lround(appearance_.uiFontPx)) << "\n";
    out << std::fixed << std::setprecision(2) << "line_height=" << appearance_.lineHeightMultiplier << "\n";
    std::string cleanPrefix = appearance_.fixPromptPrefix;
    std::replace(cleanPrefix.begin(), cleanPrefix.end(), '\n', ' ');
    std::replace(cleanPrefix.begin(), cleanPrefix.end(), '\r', ' ');
    out << "fix_prompt_prefix=" << cleanPrefix << "\n";
    out << "dock_left_w=" << static_cast<int>(std::lround(appearance_.leftPanelWidth)) << "\n";
    out << "dock_right_w=" << static_cast<int>(std::lround(appearance_.rightPanelWidth)) << "\n";
    out << "dock_bottom_h=" << static_cast<int>(std::lround(appearance_.bottomPanelHeight)) << "\n";
    return out.good();
}

bool IdeApp::loadAppearanceSettings(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return false;
    AppearanceSettings loaded = appearance_;
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        if (key == "theme") {
            if (const auto p = kitui::Theme::presetFromKey(val)) {
                loaded.themePreset = *p;
            }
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
        }
    }
    applyAppearanceSettings(loaded, /*persist=*/false);
    return true;
}

bool IdeApp::handleSettingsModal(const kit2d::EventFrame& frame) {
    if (!settingsModalOpen_) return false;

    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->key == kit2d::Key::ControlLeft || k->key == kit2d::Key::ControlRight) {
                ctrlHeld_ = k->pressed;
                continue;
            }
            if (!k->pressed) continue;
            if (k->key == kit2d::Key::Escape) {
                closeSettingsModal();
                return true;
            }
            if (settingsPrefixInput_.isEditing()) {
                if (ctrlHeld_ && (k->key == kit2d::Key::V || k->text == 'v' || k->text == 'V')) {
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
            if (!ptr->leftClick) continue;

            if (settingsPrefixRect_.contains(ptr->x, ptr->y)) {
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
            if (settingsResetBtnRect_.contains(ptr->x, ptr->y)) {
                kitui::TextRenderer::instance().resetZoom();
                settingsPrefixInput_.cancelEditing();
                applyAppearanceSettings(AppearanceSettings {}, /*persist=*/true);
                statusMessage_ = "Appearance reset to defaults";
                return true;
            }
            for (const auto& act : settingsActionRects_) {
                if (!act.rect.contains(ptr->x, ptr->y)) continue;
                AppearanceSettings next = appearance_;
                if (act.id == "theme/dark") next.themePreset = kitui::ThemePreset::Dark;
                else if (act.id == "theme/light") next.themePreset = kitui::ThemePreset::Light;
                else if (act.id == "theme/midnight") next.themePreset = kitui::ThemePreset::Midnight;
                else if (act.id == "theme/paper_light") next.themePreset = kitui::ThemePreset::PaperLight;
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
    return true;
}

void IdeApp::renderSettingsModal(kit2d::Graphics& g, int logicalW, int logicalH) {
    if (!settingsModalOpen_) return;
    settingsActionRects_.clear();

    setColor(g, theme_.scrim);
    g.fillRect({ 0, 0, logicalW, logicalH });

    const float dlgW = std::min(780.0f, static_cast<float>(logicalW) - 48.0f);
    const float dlgH = std::min(600.0f, static_cast<float>(logicalH) - 48.0f);
    settingsModalRect_ = {
        (static_cast<float>(logicalW) - dlgW) * 0.5f,
        (static_cast<float>(logicalH) - dlgH) * 0.5f,
        dlgW,
        dlgH
    };

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(settingsModalRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(settingsModalRect_));

    const float pad = 20.0f;
    const float innerW = dlgW - pad * 2.0f;
    float y = settingsModalRect_.y + 16.0f;

    kitui::draw::drawTextFitted(
        g, "Appearance Settings",
        static_cast<int>(settingsModalRect_.x + pad), static_cast<int>(y),
        static_cast<int>(innerW), 2, theme_.textPrimary
    );
    y += 28.0f;

    // 1. IDE Theme Presets
    kitui::draw::drawTextFitted(
        g, "IDE Theme",
        static_cast<int>(settingsModalRect_.x + pad), static_cast<int>(y),
        static_cast<int>(innerW), 1, theme_.accent
    );
    y += 20.0f;

    struct ThemeOpt {
        kitui::ThemePreset preset;
        const char* id;
        const char* label;
    };
    static constexpr ThemeOpt kThemes[] = {
        { kitui::ThemePreset::Dark,       "theme/dark",        "Dark" },
        { kitui::ThemePreset::Light,      "theme/light",       "White (Light)" },
        { kitui::ThemePreset::Midnight,   "theme/midnight",    "Midnight" },
        { kitui::ThemePreset::PaperLight, "theme/paper_light", "Paper Light" },
    };

    const float gap = 10.0f;
    const float cardW = (innerW - gap * 3.0f) / 4.0f;
    const float cardH = 52.0f;
    for (int i = 0; i < 4; ++i) {
        const auto& opt = kThemes[i];
        const kitui::RectF r {
            settingsModalRect_.x + pad + static_cast<float>(i) * (cardW + gap),
            y, cardW, cardH
        };
        settingsActionRects_.push_back({ opt.id, r });

        const bool active = (appearance_.themePreset == opt.preset);
        const kitui::Theme previewTheme = kitui::Theme::forPreset(opt.preset);

        setColor(g, active ? theme_.surfaceSelected : theme_.surface);
        g.fillRect(kitui::draw::toIntRect(r));
        setColor(g, active ? theme_.focusRing : theme_.border);
        g.drawRect(kitui::draw::toIntRect(r));
        if (active) {
            g.drawRect(kitui::draw::toIntRect({ r.x + 1.0f, r.y + 1.0f, r.w - 2.0f, r.h - 2.0f }));
        }

        // Mini 3-color swatch preview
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

    // 2. Typography Controls (Code Font Size, UI Font Size, Line Height)
    kitui::draw::drawTextFitted(
        g, "Typography",
        static_cast<int>(settingsModalRect_.x + pad), static_cast<int>(y),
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
        const float lx = settingsModalRect_.x + pad;
        kitui::draw::drawTextFitted(g, label, static_cast<int>(lx), static_cast<int>(y) + 8, 170, 1, theme_.textPrimary);

        const kitui::RectF decR { lx + 178.0f, y, 32.0f, rowH };
        const kitui::RectF valR { decR.right() + 6.0f, y, 74.0f, rowH };
        const kitui::RectF incR { valR.right() + 6.0f, y, 32.0f, rowH };
        settingsActionRects_.push_back({ decId, decR });
        settingsActionRects_.push_back({ incId, incR });

        kitui::draw::drawButton(g, theme_, decR, "-", kitui::ButtonVariant::Secondary, false, true);
        setColor(g, theme_.surface);
        g.fillRect(kitui::draw::toIntRect(valR));
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(valR));
        kitui::draw::drawTextFitted(g, valueText, static_cast<int>(valR.x) + 12, static_cast<int>(valR.y) + 8, static_cast<int>(valR.w) - 16, 1, theme_.textPrimary);
        kitui::draw::drawButton(g, theme_, incR, "+", kitui::ButtonVariant::Secondary, false, true);

        float px = incR.right() + 18.0f;
        for (const auto& [pid, plabel] : presets) {
            const kitui::RectF pr { px, y + 2.0f, 52.0f, rowH - 4.0f };
            settingsActionRects_.push_back({ pid, pr });
            const bool isCur = (pid == activePresetId);
            kitui::draw::drawButton(g, theme_, pr, plabel, isCur ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, false, true);
            px += 58.0f;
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
        "Default Code Font Size",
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
    settingsPrefixRect_ = { settingsModalRect_.x + pad, y, innerW, 34.0f };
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
        static_cast<int>(settingsModalRect_.x + pad), static_cast<int>(y),
        static_cast<int>(innerW), 1, theme_.accent
    );
    y += 18.0f;

    const float footerH = 54.0f;
    const float previewH = std::max(88.0f, settingsModalRect_.bottom() - footerH - y);
    const kitui::RectF previewRect { settingsModalRect_.x + pad, y, innerW, previewH };
    previewEditor_.render(g, theme_, previewRect, /*hasFocus=*/false);
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(previewRect));

    // Footer buttons
    settingsResetBtnRect_ = { settingsModalRect_.x + pad, settingsModalRect_.bottom() - 44.0f, 138.0f, 32.0f };
    settingsCloseBtnRect_ = { settingsModalRect_.right() - pad - 96.0f, settingsModalRect_.bottom() - 44.0f, 96.0f, 32.0f };
    kitui::draw::drawButton(g, theme_, settingsResetBtnRect_, "Reset Defaults", kitui::ButtonVariant::Secondary, false, true);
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
    terminalFocused_ = false;
}

void IdeApp::closeFixPromptModal() {
    fixPromptModalOpen_ = false;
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
                    if (item.id == "ctx/get_fix_prompt") {
                        openFixPromptForTarget(pendingFixTarget_, pendingFixFileLines_);
                    } else if (item.id == "ctx/copy_fix_prompt") {
                        const std::string prompt = FixPromptBuilder::buildCodeFixPrompt(
                            appearance_.fixPromptPrefix, pendingFixTarget_, pendingFixFileLines_);
                        copyTextToClipboard(prompt);
                        contextMenuOpen_ = false;
                        statusMessage_ = "Fix prompt copied to clipboard (" + pendingFixTarget_.ruleId + ")";
                    } else if (item.id == "ctx/send_ai_terminal") {
                        const std::string prompt = FixPromptBuilder::buildCodeFixPrompt(
                            appearance_.fixPromptPrefix, pendingFixTarget_, pendingFixFileLines_);
                        dock_.openPanel("panel/terminal");
                        terminalFocused_ = true;
                        focusedAiPanelId_.clear();
                        terminal().writeInput(prompt);
                        contextMenuOpen_ = false;
                        statusMessage_ = "Fix prompt sent to Terminal";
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

    struct MenuItem { std::string id; std::string label; };
    std::vector<MenuItem> items = {
        { "ctx/get_fix_prompt", "Get Fix Prompt..." },
        { "ctx/copy_fix_prompt", "Copy Fix Prompt" },
        { "ctx/send_ai_terminal", "Send to Terminal" },
    };
    for (const auto& av : aiAgentViews_) {
        items.push_back({ "ctx/send_agent/" + av->agentId(), "Send to " + av->displayName() });
    }

    const float menuW = 244.0f;
    const float rowH = 30.0f;
    const float headerH = 24.0f;
    const float menuH = headerH + rowH * static_cast<float>(items.size()) + 8.0f;
    const float mx = std::clamp(contextMenuX_, 8.0f, std::max(8.0f, static_cast<float>(logicalW) - menuW - 8.0f));
    const float my = std::clamp(contextMenuY_, 8.0f, std::max(8.0f, static_cast<float>(logicalH) - menuH - 8.0f));
    contextMenuRect_ = { mx, my, menuW, menuH };

    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(contextMenuRect_));
    setColor(g, theme_.focusRing);
    g.drawRect(kitui::draw::toIntRect(contextMenuRect_));

    const std::string hdr = "[" + (pendingFixTarget_.ruleId.empty() ? std::string("FIX") : pendingFixTarget_.ruleId) + "] " +
                            pendingFixTarget_.filePath.filename().string() + ":" + std::to_string(pendingFixTarget_.oneBasedLine);
    kitui::draw::drawTextFitted(g, hdr, static_cast<int>(mx) + 10, static_cast<int>(my) + 6, static_cast<int>(menuW) - 20, 1, theme_.accent);

    float ry = my + headerH + 2.0f;
    for (const auto& it : items) {
        const kitui::RectF r { mx + 4.0f, ry, menuW - 8.0f, rowH - 2.0f };
        contextMenuItems_.push_back({ it.id, r });
        setColor(g, theme_.surface);
        g.fillRect(kitui::draw::toIntRect(r));
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(r));
        kitui::draw::drawTextFitted(g, it.label, static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 7, static_cast<int>(r.w) - 16, 1, theme_.textPrimary);
        ry += rowH;
    }
}

bool IdeApp::handleFixPromptModal(const kit2d::EventFrame& frame) {
    if (!fixPromptModalOpen_) return false;
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->pressed && k->key == kit2d::Key::Escape) {
                closeFixPromptModal();
                return true;
            }
        }
    }
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (ptr->leftClick) {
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
                    dock_.openPanel("panel/terminal");
                    terminalFocused_ = true;
                    terminal().writeInput(activeFixPrompt_);
                    closeFixPromptModal();
                    statusMessage_ = "Fix prompt sent to Terminal";
                    return true;
                }
                if (fixPromptEditPrefixBtnRect_.contains(ptr->x, ptr->y)) {
                    openSettingsModal();
                    settingsPrefixInput_.beginEditing("prefix", appearance_.fixPromptPrefix);
                    return true;
                }
                for (const auto& ab : fixPromptAgentBtnRects_) {
                    if (ab.rect.contains(ptr->x, ptr->y)) {
                        sendPromptToAiAgent(ab.id, activeFixPrompt_);
                        closeFixPromptModal();
                        return true;
                    }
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
    fixPromptCopyBtnRect_ = { fixPromptModalRect_.x + pad, by, 108.0f, 32.0f };
    fixPromptSendAiBtnRect_ = { fixPromptCopyBtnRect_.right() + 8.0f, by, 118.0f, 32.0f };
    fixPromptAgentBtnRects_.clear();
    float ax = fixPromptSendAiBtnRect_.right() + 8.0f;
    for (const auto& av : aiAgentViews_) {
        const kitui::RectF ar { ax, by, 118.0f, 32.0f };
        fixPromptAgentBtnRects_.push_back({ av->agentId(), ar });
        kitui::draw::drawButton(g, theme_, ar, "-> " + av->displayName(), kitui::ButtonVariant::Secondary, false, true);
        ax = ar.right() + 8.0f;
    }
    fixPromptEditPrefixBtnRect_ = { ax, by, 106.0f, 32.0f };
    fixPromptCloseBtnRect_ = { fixPromptModalRect_.right() - pad - 82.0f, by, 82.0f, 32.0f };

    kitui::draw::drawButton(g, theme_, fixPromptCopyBtnRect_, "Copy", kitui::ButtonVariant::Primary, false, true);
    kitui::draw::drawButton(g, theme_, fixPromptSendAiBtnRect_, "-> Terminal", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, fixPromptEditPrefixBtnRect_, "Edit Prefix", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, fixPromptCloseBtnRect_, "Close", kitui::ButtonVariant::Secondary, false, true);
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
    if (panelId == "panel/project") {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/project") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/project") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/project") slot = &dg.bottom;
        if (slot) {
            const float btnW = 58.0f;
            projectFlattenBtnRect_ = { slot->moveButtonRect.x - btnW - 6.0f, slot->moveButtonRect.y, btnW, slot->moveButtonRect.h };
        } else {
            projectFlattenBtnRect_ = {};
        }
        for (const auto& p : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&p)) {
                if (ptr->leftClick && projectFlattenBtnRect_.contains(ptr->x, ptr->y)) {
                    project_.setFlattenPackages(!project_.flattenPackages());
                    refreshProjectTree();
                    statusMessage_ = project_.flattenPackages()
                        ? "Files: Flatten Packages ON"
                        : "Files: Flatten Packages OFF";
                    return true;
                }
            }
        }
        if (const auto act = projectTree_.handleFrame(content, frame)) {
            if (act->kind == kitui::TreeAction::Kind::ToggledFolder) {
                project_.toggleExpanded(act->nodeId);
                refreshProjectTree();
            } else if (act->kind == kitui::TreeAction::Kind::Activated) {
                openFile(act->nodeId);
                mainViewMode_ = MainViewMode::Code;
                terminalFocused_ = false;
                focusedAiPanelId_.clear();
                dock_.closeAllPanels(); // Auto-hide temporary Files overlay after picking a file
            }
            return true;
        }
    } else if (panelId == "panel/cmake") {
        if (const auto act = cmakeTree_.handleFrame(content, frame)) {
            if (act->kind == kitui::TreeAction::Kind::ToggledFolder) {
                cmake_.toggleGroup(act->nodeId);
                refreshCMakeTree();
            } else if (act->kind == kitui::TreeAction::Kind::Activated) {
                runCMakeTask(act->nodeId);
            }
            return true;
        }
    } else if (panelId == "panel/outline") {
        if (const auto act = outlineTree_.handleFrame(content, frame)) {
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
        bool clickedInside = false;
        const float tabBarH = 26.0f;
        const kitui::RectF termBody { content.x, content.y + tabBarH, content.w, std::max(0.0f, content.h - tabBarH) };
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (ptr->leftClick && content.contains(ptr->x, ptr->y)) {
                    terminalFocused_ = true;
                    focusedAiPanelId_.clear();
                    clickedInside = true;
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
                    statusMessage_ = "Terminal focused";
                }
            }
        }
        return terminal().handleFrame(termBody, frame, terminalFocused_ && !findBarOpen_) || clickedInside;
    } else if (panelId.rfind("panel/ai/", 0) == 0) {
        for (auto& av : aiAgentViews_) {
            if (av->panelId() != panelId) continue;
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
    // Drain any incoming prompts / commands from paired phone companions (codeblast-mobile)
    processRemoteActions();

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

    const auto& geom = dock_.compute({ 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });

    if (openModalOpen_) {
        handleOpenProjectModal(frame);
        return;
    }

    if (remoteModalOpen_) {
        handleRemoteModal(frame);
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

    if (contextMenuOpen_) {
        handleContextMenu(frame);
        return;
    }

    // Global & Code View shortcuts: Ctrl+, (Settings), Ctrl + (= / + / - / 0) (Code zoom)
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (k->key == kit2d::Key::ControlLeft || k->key == kit2d::Key::ControlRight) {
                ctrlHeld_ = k->pressed;
                continue;
            }
            if (ctrlHeld_ && k->pressed && k->text == ',') {
                openSettingsModal();
                return;
            }
            if (ctrlHeld_ && k->pressed && mainViewMode_ == MainViewMode::Code) {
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

    // Update menu bar & compact toolbar button rects (aligned with workspace left edge)
    const float menuBarH = usingNativeMenuBar_ ? 0.0f : 26.0f;
    const kitui::RectF menuBarRect { geom.topBar.x, geom.topBar.y, geom.topBar.w, menuBarH };
    const kitui::RectF toolRowRect { geom.topBar.x, geom.topBar.y + menuBarH, geom.topBar.w, std::max(0.0f, geom.topBar.h - menuBarH) };
    const float contentLeft = geom.leftRail.right();

    if (!usingNativeMenuBar_) {
        float mx = contentLeft - 10.0f;
        for (auto& m : menus_) {
            const float mw = std::max(46.0f, kitui::TextRenderer::instance().measureWidth(m.label, kitui::TextRenderer::instance().smallFontPx()) + 20.0f);
            m.bounds = { mx, menuBarRect.y + 2.0f, mw, menuBarH - 4.0f };
            mx += mw + 2.0f;
        }
    }

    const float contentRight = geom.rightRail.x;
    for (auto& btn : toolbarButtons_) {
        if (btn.id == "tb/remote") {
            const float bw = 84.0f;
            btn.bounds = { contentRight - bw, toolRowRect.y + 4.0f, bw, std::max(20.0f, toolRowRect.h - 8.0f) };
        } else {
            const float bw = 104.0f;
            btn.bounds = { contentLeft, toolRowRect.y + 4.0f, bw, std::max(20.0f, toolRowRect.h - 8.0f) };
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
        return;
    }

    // Check top toolbar, status bar, and temporary overlay auto-hide on clicking Code/Arch area
    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (ptr->leftClick) {
                if (geom.topBar.contains(ptr->x, ptr->y) && handleTopBarClick(ptr->x, ptr->y)) {
                    return;
                }
                if (geom.statusBar.contains(ptr->x, ptr->y)) {
                    for (const auto& pill : statusAgentPillRects_) {
                        if (pill.rect.contains(ptr->x, ptr->y)) {
                            if (auto* av = findAiAgentView(pill.id)) {
                                dock_.openPanel(av->panelId());
                                terminalFocused_ = false;
                                focusedAiPanelId_ = av->panelId();
                                av->refreshUsage();
                                statusMessage_ = "Opened " + av->displayName() + " usage & chat view";
                            }
                            return;
                        }
                    }
                }
                // Clicking on Code/Architecture outside the open temporary panel auto-hides the overlay!
                if (dock_.hasAnyOpenPanel() && geom.centerArea.contains(ptr->x, ptr->y) &&
                    !dock_.containsOpenPanel(ptr->x, ptr->y)) {
                    dock_.closeAllPanels();
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                }
                if (!dock_.hasAnyOpenPanel() && mainViewMode_ == MainViewMode::Code) {
                    for (std::size_t i = 0; i < tabCloseRects_.size(); ++i) {
                        if (tabCloseRects_[i].contains(ptr->x, ptr->y)) {
                            closeTab(i);
                            terminalFocused_ = false;
                            return;
                        }
                    }
                    for (std::size_t i = 0; i < tabRects_.size(); ++i) {
                        if (tabRects_[i].contains(ptr->x, ptr->y)) {
                            activeTabIndex_ = i;
                            terminalFocused_ = false;
                            refreshOutlineTree();
                            refreshActiveTabDiagnostics();
                            return;
                        }
                    }
                }
                if (geom.centerArea.contains(ptr->x, ptr->y) && !dock_.containsOpenPanel(ptr->x, ptr->y)) {
                    terminalFocused_ = false;
                    focusedAiPanelId_.clear();
                }
            }
        }
    }

    // Active temporary overlay panel consumes input over the center workspace
    if (geom.left.open && handlePanelFrame(geom.left.activePanelId, geom.left.contentRect, frame)) return;
    if (geom.right.open && handlePanelFrame(geom.right.activePanelId, geom.right.contentRect, frame)) return;
    if (geom.bottom.open && handlePanelFrame(geom.bottom.activePanelId, geom.bottom.contentRect, frame)) return;
    // Block pointer events that land inside an open overlay panel from bleeding into Code/Arch underneath
    if (dock_.hasAnyOpenPanel()) {
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (dock_.containsOpenPanel(ptr->x, ptr->y)) return;
            }
        }
    }

    // Center workspace: Architecture View (primary) OR Code View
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

    // Active code editor
    if (auto* tab = activeTab()) {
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
                    "[" + pd.ruleId + "] " + pd.message
                });
            }
            std::lock_guard<std::mutex> lock(outputMutex_);
            for (const auto& d : diagnostics_) {
                if (!tab->filePath.empty() && d.filePath.find(tab->title) != std::string::npos) {
                    fileDiags.push_back({
                        d.oneBasedLine > 0 ? d.oneBasedLine - 1 : 0,
                        d.oneBasedCol > 0 ? d.oneBasedCol - 1 : 0,
                        d.severity,
                        d.message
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
            statusMessage_ = av->displayName() + ": " + av->compactUsageLabel();
            return true;
        }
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
        dock_.setTopBarHeight(36.0f); // Reclaim 26px in-window menu bar height on macOS
    }
}

void IdeApp::renderTopBar(kit2d::Graphics& g, kitui::RectF bar) {
    const float menuBarH = usingNativeMenuBar_ ? 0.0f : 26.0f;
    const kitui::RectF menuBar { bar.x, bar.y, bar.w, menuBarH };
    const kitui::RectF toolRow { bar.x, bar.y + menuBarH, bar.w, std::max(0.0f, bar.h - menuBarH) };

    // 1. Window Menu Bar (non-macOS / fallback) + Primary Toolbar
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(bar));

    auto& tr = kitui::TextRenderer::instance();
    const float contentLeft = dock_.geometry().leftRail.right();
    if (!usingNativeMenuBar_) {
        const float menuFontPx = tr.smallFontPx();
        const float menuLineH = tr.lineHeight(menuFontPx);

        float mx = contentLeft - 10.0f;
        for (auto& m : menus_) {
            const float mw = std::max(46.0f, tr.measureWidth(m.label, menuFontPx) + 20.0f);
            m.bounds = { mx, menuBar.y + 2.0f, mw, menuBarH - 4.0f };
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

    // 2. Minimal Primary Toolbar: Arch/Code switch on left, Remote on right
    const float contentRight = dock_.geometry().rightRail.x;
    float leftEnd = contentLeft;
    float rightStart = contentRight;
    for (auto& btn : toolbarButtons_) {
        kitui::ButtonVariant v = btn.variant;
        std::string label = btn.label;
        if (btn.id == "tb/view_toggle") {
            const float bw = 104.0f;
            btn.bounds = { contentLeft, toolRow.y + 4.0f, bw, std::max(20.0f, toolRow.h - 8.0f) };
            label = (mainViewMode_ == MainViewMode::Architecture) ? "View: Arch" : "View: Code";
            v = (!terminalFocused_ && focusedAiPanelId_.empty())
                ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary;
            leftEnd = btn.bounds.right();
        } else if (btn.id == "tb/remote") {
            const float bw = 84.0f;
            btn.bounds = { contentRight - bw, toolRow.y + 4.0f, bw, std::max(20.0f, toolRow.h - 8.0f) };
            v = remoteBridge_.isRunning() ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary;
            rightStart = btn.bounds.x;
        }
        kitui::draw::drawButton(g, theme_, btn.bounds, label, v, false, true);
    }

    const float titleFontPx = tr.uiFontPx();
    tr.drawTextFitted(
        g,
        "CodeBlast IDE  -  " + project_.root().filename().string(),
        leftEnd + 16.0f,
        toolRow.y + (toolRow.h - tr.lineHeight(titleFontPx)) * 0.5f,
        std::max(0.0f, rightStart - leftEnd - 32.0f),
        titleFontPx,
        theme_.textSecondary
    );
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
    if (mainViewMode_ == MainViewMode::Architecture) {
        archView_.render(g, theme_, area);
        return;
    }

    setColor(g, theme_.background);
    g.fillRect(kitui::draw::toIntRect(area));

    // Editor tab bar (VS Code / Antigravity connected tab style)
    const float tabBarH = 34.0f;
    const kitui::RectF tabBar { area.x, area.y, area.w, tabBarH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(tabBar));
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ tabBar.x, tabBar.bottom() - 1.0f, tabBar.w, 1.0f }));

    tabRects_.clear();
    tabCloseRects_.clear();
    auto& tr = kitui::TextRenderer::instance();
    const float tabFontPx = tr.smallFontPx();
    const float tabLineH = tr.lineHeight(tabFontPx);
    float tx = tabBar.x;
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const auto& t = tabs_[i];
        const bool active = (i == activeTabIndex_);
        const std::string title = t->editor.isDirty() ? ("* " + t->title) : t->title;
        const float titleW = tr.measureWidth(title, tabFontPx);
        const float tw = std::clamp(titleW + 42.0f, 88.0f, 220.0f);
        const kitui::RectF r { tx, tabBar.y, tw, tabBarH };
        const kitui::RectF closeR { r.right() - 22.0f, r.y + 4.0f, 18.0f, r.h - 8.0f };
        tabRects_.push_back(r);
        tabCloseRects_.push_back(closeR);

        if (active) {
            // Active tab merges seamlessly into the dark editor canvas below (no bottom border)
            setColor(g, theme_.background);
            g.fillRect(kitui::draw::toIntRect(r));
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ r.x, r.y, r.w, 1.0f }));
            g.fillRect(kitui::draw::toIntRect({ r.x, r.y, 1.0f, r.h }));
            g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y, 1.0f, r.h }));
        } else {
            setColor(g, theme_.border);
            g.fillRect(kitui::draw::toIntRect({ r.right() - 1.0f, r.y + 7.0f, 1.0f, r.h - 14.0f }));
        }

        const float textY = r.y + (r.h - tabLineH) * 0.5f;
        tr.drawTextFitted(g, title, r.x + 12.0f, textY, tw - 36.0f, tabFontPx, active ? theme_.textPrimary : theme_.textSecondary);
        tr.drawTextFitted(g, "x", closeR.x + 4.0f, textY, 12.0f, tabFontPx, active ? theme_.textSecondary : theme_.textDisabled);
        tx += tw;
    }

    float editorTop = tabBar.bottom();

    // Subtle breadcrumb bar right below the connected tab strip (e.g. codeblast > include > PluginApi.h)
    if (const auto* tab = activeTab()) {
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
        tab->editor.render(g, theme_, editorRect_, !findBarOpen_ && !terminalFocused_ && focusedAiPanelId_.empty());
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

    // Frame the editor canvas cleanly on left, right, and bottom starting at tabBar.bottom() - 1
    // so it meets the tab bar divider without intersecting the top bar or outer rails.
    const float frameTop = tabBar.bottom() - 1.0f;
    const float frameH = std::max(0.0f, area.bottom() - frameTop);
    setColor(g, theme_.border);
    g.fillRect(kitui::draw::toIntRect({ area.x, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ area.right() - 1.0f, frameTop, 1.0f, frameH }));
    g.fillRect(kitui::draw::toIntRect({ area.x, area.bottom() - 1.0f, area.w, 1.0f }));
}

void IdeApp::renderPanelContent(kit2d::Graphics& g, const std::string& panelId, kitui::RectF content) {
    if (panelId == "panel/project") {
        const auto& dg = dock_.geometry();
        const kitui::DockSlotRects* slot = nullptr;
        if (dg.left.open && dg.left.activePanelId == "panel/project") slot = &dg.left;
        else if (dg.right.open && dg.right.activePanelId == "panel/project") slot = &dg.right;
        else if (dg.bottom.open && dg.bottom.activePanelId == "panel/project") slot = &dg.bottom;
        if (slot) {
            const float btnW = 58.0f;
            projectFlattenBtnRect_ = { slot->moveButtonRect.x - btnW - 6.0f, slot->moveButtonRect.y, btnW, slot->moveButtonRect.h };
            const bool active = project_.flattenPackages();
            setColor(g, active ? theme_.surfaceSelected : theme_.badgeBg);
            g.fillRect(kitui::draw::toIntRect(projectFlattenBtnRect_));
            setColor(g, active ? theme_.focusRing : theme_.border);
            g.drawRect(kitui::draw::toIntRect(projectFlattenBtnRect_));
            auto& tr = kitui::TextRenderer::instance();
            const float lblPx = tr.smallFontPx();
            const float lblW = tr.measureWidth("Flatten", lblPx);
            const float lx = projectFlattenBtnRect_.x + std::max(4.0f, (projectFlattenBtnRect_.w - lblW) * 0.5f);
            const float ly = projectFlattenBtnRect_.y + (projectFlattenBtnRect_.h - tr.lineHeight(lblPx)) * 0.5f;
            tr.drawTextFitted(
                g, "Flatten", lx, ly, projectFlattenBtnRect_.w - 6.0f, lblPx,
                active ? theme_.accent : theme_.textSecondary
            );
        }
        projectTree_.render(g, theme_, content);
    } else if (panelId == "panel/cmake") {
        cmakeTree_.render(g, theme_, content);
    } else if (panelId == "panel/outline") {
        outlineTree_.render(g, theme_, content);
    } else if (panelId == "panel/terminal") {
        const float tabBarH = 26.0f;
        const kitui::RectF tabBar { content.x, content.y, content.w, tabBarH };
        setColor(g, theme_.surface);
        g.fillRect(kitui::draw::toIntRect(tabBar));
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(tabBar));

        termTabRects_.clear();
        termTabCloseRects_.clear();
        float tx = tabBar.x + 4.0f;
        for (std::size_t i = 0; i < terminalTabs_.size(); ++i) {
            const bool active = (i == activeTerminalIndex_);
            const float tw = 122.0f;
            const kitui::RectF r { tx, tabBar.y + 2.0f, tw, tabBarH - 4.0f };
            const kitui::RectF closeR { r.right() - 18.0f, r.y + 3.0f, 15.0f, r.h - 6.0f };
            termTabRects_.push_back(r);
            termTabCloseRects_.push_back(closeR);

            setColor(g, active ? theme_.surfaceElevated : theme_.surface);
            g.fillRect(kitui::draw::toIntRect(r));
            setColor(g, active ? theme_.accent : theme_.border);
            g.drawRect(kitui::draw::toIntRect(r));
            kitui::draw::drawTextFitted(g, terminalTabs_[i]->title,
                static_cast<int>(r.x) + 8, static_cast<int>(r.y) + 5, static_cast<int>(tw) - 28, 1,
                active ? theme_.textPrimary : theme_.textSecondary);
            kitui::draw::drawTextFitted(g, "x",
                static_cast<int>(closeR.x) + 4, static_cast<int>(closeR.y) + 2, 10, 1, theme_.textDisabled);
            tx += tw + 4.0f;
        }

        termNewBtnRect_ = { tx, tabBar.y + 2.0f, 26.0f, tabBarH - 4.0f };
        kitui::draw::drawButton(g, theme_, termNewBtnRect_, "+", kitui::ButtonVariant::Secondary, false, true);

        const kitui::RectF termBody { content.x, tabBar.bottom(), content.w, std::max(0.0f, content.h - tabBarH) };
        terminal().render(g, theme_, termBody, terminalFocused_ && !findBarOpen_);
    } else if (panelId.rfind("panel/ai/", 0) == 0) {
        for (auto& av : aiAgentViews_) {
            if (av->panelId() == panelId) {
                av->render(g, theme_, content, (focusedAiPanelId_ == panelId) && !findBarOpen_);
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

void IdeApp::renderStatusBar(kit2d::Graphics& g, kitui::RectF bar) {
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(bar));

    std::string rightInfo;
    if (mainViewMode_ == MainViewMode::Architecture) {
        const auto& ag = archView_.graph();
        if (archView_.zoomLevel() == ArchZoomLevel::ComponentZoom) {
            if (const auto* comp = ag.findComponent(archView_.focusedComponentId())) {
                rightInfo = "Arch: " + comp->name +
                            "  |  " + std::to_string(comp->functions.size()) + " fns" +
                            "  |  " + std::to_string(comp->totalLines) + " lines" +
                            "  |  " + std::to_string(comp->splitCandidateCount) + " hotspots";
            }
        }
        if (rightInfo.empty()) {
            const char* zoomName = "Overview";
            if (archView_.zoomLevel() == ArchZoomLevel::Modules) zoomName = "Modules";
            else if (archView_.zoomLevel() == ArchZoomLevel::Classes) zoomName = "Classes";
            else if (archView_.zoomLevel() == ArchZoomLevel::ComponentZoom) zoomName = "Component";
            rightInfo = std::string("Arch: ") + zoomName +
                        "  |  " + std::to_string(ag.components.size()) + " components" +
                        "  |  " + std::to_string(ag.dependencies.size()) + " deps" +
                        "  |  " + std::to_string(ag.insights.size()) + " insights";
        }
    } else {
        const int fontPx = static_cast<int>(std::lround(kitui::TextRenderer::instance().codeFontPx()));
        rightInfo = std::to_string(fontPx) + "px";
        if (const auto* tab = activeTab()) {
            const auto pos = tab->editor.cursor();
            const auto& langSpec = kitui::LanguageRegistry::instance().get(tab->editor.languageId());
            rightInfo = langSpec.displayName +
                        "  |  " + std::to_string(fontPx) + "px" +
                        "  |  Ln " + std::to_string(pos.line + 1) +
                        ", Col " + std::to_string(pos.col + 1) +
                        (tab->editor.isDirty() ? "  |  Modified" : "  |  Saved");
        }
    }

    kitui::draw::drawTextFitted(
        g,
        statusMessage_,
        static_cast<int>(bar.x) + 12,
        static_cast<int>(bar.y) + 9,
        static_cast<int>(bar.w * 0.34f),
        1,
        theme_.textSecondary
    );

    // Compact per-agent usage & credits pills (clickable to open each agent view)
    statusAgentPillRects_.clear();
    float pillX = bar.x + bar.w * 0.36f;
    for (const auto& av : aiAgentViews_) {
        const std::string label = av->compactUsageLabel();
        const float pillW = std::clamp(kitui::TextRenderer::instance().measureWidth(label, kitui::TextRenderer::instance().smallFontPx()) + 24.0f, 88.0f, 185.0f);
        if (pillX + pillW > bar.right() - 230.0f) break;
        const kitui::RectF pr { pillX, bar.y + 4.0f, pillW, bar.h - 8.0f };
        statusAgentPillRects_.push_back({ av->agentId(), pr });

        setColor(g, theme_.surface);
        g.fillRect(kitui::draw::toIntRect(pr));
        setColor(g, av->accentColor());
        g.fillRect(kitui::draw::toIntRect({ pr.x + 5.0f, pr.y + 6.0f, 5.0f, pr.h - 12.0f }));
        setColor(g, theme_.border);
        g.drawRect(kitui::draw::toIntRect(pr));
        kitui::draw::drawTextFitted(g, label, static_cast<int>(pr.x) + 14, static_cast<int>(pr.y) + 5, static_cast<int>(pr.w) - 18, 1, theme_.textPrimary);
        pillX += pillW + 8.0f;
    }

    if (!rightInfo.empty()) {
        const int rw = kit2d::BitmapFont::measureWidth(rightInfo, 1);
        kitui::draw::drawTextFitted(
            g,
            rightInfo,
            static_cast<int>(bar.right()) - rw - 12,
            static_cast<int>(bar.y) + 9,
            rw + 8,
            1,
            theme_.accent
        );
    }
}

void IdeApp::render(kit2d::Graphics& g, int logicalW, int logicalH) {
    const auto& geom = dock_.compute({ 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) });
    renderTopBar(g, geom.topBar);
    dock_.renderRails(g, theme_);
    // Center workspace always fills 100% between the edge rails
    renderCenterWorkspace(g, geom.centerArea);
    // Temporary overlay panels float cleanly ON TOP of Code / Architecture view
    dock_.renderOpenPanelChrome(g, theme_);
    if (geom.left.open) renderPanelContent(g, geom.left.activePanelId, geom.left.contentRect);
    if (geom.right.open) renderPanelContent(g, geom.right.activePanelId, geom.right.contentRect);
    if (geom.bottom.open) renderPanelContent(g, geom.bottom.activePanelId, geom.bottom.contentRect);
    dock_.renderOverlays(g, theme_);
    renderStatusBar(g, geom.statusBar);
    renderMenuDropdown(g, logicalW, logicalH);
    renderOpenProjectModal(g, logicalW, logicalH);
    renderRemoteModal(g, logicalW, logicalH);
    renderSettingsModal(g, logicalW, logicalH);
    renderFixPromptModal(g, logicalW, logicalH);
    renderContextMenu(g, logicalW, logicalH);
}

} // namespace codeblast
