#include "ArchitectureModel.hpp"
#include "ArchitectureView.hpp"
#include "CMakeModel.hpp"
#include "CompletionEngine.hpp"
#include "GitViews.hpp"
#include "IdeApp.hpp"
#include "LanguageAnalyzer.hpp"
#include "PluginManager.hpp"
#include "ProjectModel.hpp"
#include "kitremote/RemoteClient.hpp"

#include "kitui/TextRenderer.hpp"
#include <kit2d/core/Flags.hpp>
#include <kit2d/core/Kit.hpp>
#include <kit2d/core/Window.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace codeblast;

#define REQUIRE(cond)                                                                              \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL at " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n";          \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (false)

namespace {

void testCompletionOutlineAndDiagnostics() {
    CompletionEngine engine;
    const std::vector<std::string> lines {
        "#include <vector>",
        "namespace demo {",
        "class AudioMixer {",
        "public:",
        "    void processSamples(int count) {",
        "        int sampleRate = 48000;",
        "    }",
        "};",
        "}",
    };

    // Prefix completion finds buffer symbol "processSamples"
    const auto comp1 = engine.complete(kitui::CodeLanguage::Cpp, lines, { 5, 10 }, "proc");
    REQUIRE(!comp1.empty());
    REQUIRE(comp1.front().label == "processSamples");

    // STL completion finds std::vector
    const auto comp2 = engine.complete(kitui::CodeLanguage::Cpp, lines, { 5, 10 }, "std::vec");
    REQUIRE(!comp2.empty());
    REQUIRE(comp2.front().label == "std::vector");

    // Outline extraction finds include, namespace, class, function
    const auto outline = CompletionEngine::extractOutline(lines, kitui::CodeLanguage::Cpp);
    REQUIRE(outline.size() >= 4);
    REQUIRE(outline[0].kindBadge == "INC");
    REQUIRE(outline[1].kindBadge == "NS");
    REQUIRE(outline[2].kindBadge == "CLS");
    REQUIRE(outline[2].name == "AudioMixer");

    // Compiler diagnostic parser
    const auto diag = CompletionEngine::parseCompilerDiagnostic(
        "/tmp/foo/main.cpp:42:13: error: expected ';' after expression"
    );
    REQUIRE(diag.has_value());
    REQUIRE(diag->filePath == "/tmp/foo/main.cpp");
    REQUIRE(diag->oneBasedLine == 42);
    REQUIRE(diag->oneBasedCol == 13);
    REQUIRE(diag->severity == kitui::DiagnosticSeverity::Error);
    REQUIRE(diag->message == "expected ';' after expression");
}

void testCMakeModelParsingAndTree() {
    CMakeModel model;
    model.parseCMakeText(R"(
        cmake_minimum_required(VERSION 3.24)
        project(sample_app VERSION 1.0 LANGUAGES CXX)
        # add_executable(commented_out main.cpp)
        add_library(sample_core STATIC src/core.cpp)
        add_library(Sample::core ALIAS sample_core)
        add_executable(sample_cli src/main.cpp)
        add_test(NAME sample_unit_tests COMMAND sample_cli --test)
    )");

    REQUIRE(model.hasCMakeProject());
    REQUIRE(model.projectName() == "sample_app");
    REQUIRE(model.libraries().size() == 1);
    REQUIRE(model.libraries()[0].name == "sample_core");
    REQUIRE(model.executables().size() == 1);
    REQUIRE(model.executables()[0].name == "sample_cli");
    REQUIRE(model.tests().size() == 1);
    REQUIRE(model.tests()[0] == "sample_unit_tests");

    // Verify lifecycle, target build/run, and test tasks exist
    REQUIRE(model.findTask("cmake/task/cfg_debug").has_value());
    REQUIRE(model.findTask("cmake/task/build_all").has_value());
    REQUIRE(model.findTask("cmake/lib/build:sample_core").has_value());
    const auto runExe = model.findTask("cmake/exe/run:sample_cli");
    REQUIRE(runExe.has_value() && runExe->runInTerminal);
    REQUIRE(model.findTask("cmake/test/run:sample_unit_tests").has_value());

    const auto nodesBefore = model.buildTreeNodes();
    model.toggleGroup("cmake/group/lifecycle");
    const auto nodesAfter = model.buildTreeNodes();
    REQUIRE(nodesAfter.size() < nodesBefore.size());
}

void testArchitectureAnalyzerHealthAndCycles() {
    ArchitectureGraph graph;

    // Build a synthetic 110-line function to verify SplitCandidate (>= 100 lines) detection
    std::string bigFunc = "#include \"ServiceB.hpp\"\nclass ServiceA {\npublic:\n    void giantHandler(int x) {\n";
    for (int i = 0; i < 105; ++i) {
        bigFunc += "        if (x > " + std::to_string(i) + ") { x += 1; }\n";
    }
    bigFunc += "    }\n};\n";

    std::string cycleB = "#include \"ServiceA.hpp\"\nclass ServiceB {\npublic:\n    void helper() {\n        int y = 1;\n    }\n};\n";

    ArchitectureAnalyzer::analyzeSourceText("ServiceA.hpp", bigFunc, graph.components);
    ArchitectureAnalyzer::analyzeSourceText("ServiceB.hpp", cycleB, graph.components);
    ArchitectureAnalyzer::buildDependenciesAndInsights(graph);

    const auto* a = graph.findComponent("comp:ServiceA");
    const auto* b = graph.findComponent("comp:ServiceB");
    REQUIRE(a != nullptr && b != nullptr);
    REQUIRE(a->splitCandidateCount == 1);
    REQUIRE(a->maxFunctionLines >= 105);
    REQUIRE(a->inCycle && b->inCycle);
    REQUIRE(graph.cycleEdges >= 1);
    REQUIRE(graph.splitCandidates == 1);
    REQUIRE(!graph.insights.empty());
}

void testIdeAppHeadlessWorkflow() {
    const std::filesystem::path ws = "/Users/A1AC6BC/Projects/misc/codeblast";
    IdeApp app(ws);

    // Starts clean with no scratch tab, docked Left Files panel open, and Bottom/Right overlays closed
    REQUIRE(app.activeTab() == nullptr);
    REQUIRE(!app.dock().isSideOverlay(kitui::DockSide::Left));
    REQUIRE(app.dock().isSideOverlay(kitui::DockSide::Right));
    REQUIRE(app.dock().isSideOverlay(kitui::DockSide::Bottom));
    REQUIRE(app.dock().isSideOpen(kitui::DockSide::Left));
    REQUIRE(!app.dock().hasAnyOpenOverlayPanel());
    REQUIRE(app.dock().panelSide("panel/project") == kitui::DockSide::Left);
    REQUIRE(app.dock().panelSide("panel/terminal") == kitui::DockSide::Bottom);
    REQUIRE(app.dock().panelSide("panel/output") == kitui::DockSide::Bottom);
    REQUIRE(app.dock().panelSide("panel/cmake") == kitui::DockSide::Right);
    REQUIRE(app.dock().panelSide("panel/outline") == kitui::DockSide::Right);
    REQUIRE(app.cmakeModel().hasCMakeProject());
    REQUIRE(app.cmakeModel().projectName() == "codeblast");
    REQUIRE(app.terminal().isRunning());

    // Terminal can be re-docked to Right and back to Bottom
    REQUIRE(app.dock().movePanel("panel/terminal", kitui::DockSide::Right));
    REQUIRE(app.dock().panelSide("panel/terminal") == kitui::DockSide::Right);
    REQUIRE(app.dock().movePanel("panel/terminal", kitui::DockSide::Bottom));

    // Open a real file from the workspace
    REQUIRE(app.openFile(ws / "CMakeLists.txt"));
    REQUIRE(app.activeTab()->title == "CMakeLists.txt");
    REQUIRE(app.activeTab()->editor.language() == kitui::CodeLanguage::CMake);

    // Re-dock Outline from Right to Bottom and back
    REQUIRE(app.dock().movePanel("panel/outline", kitui::DockSide::Bottom));
    REQUIRE(app.dock().panelSide("panel/outline") == kitui::DockSide::Bottom);
    REQUIRE(app.dock().movePanel("panel/outline", kitui::DockSide::Right));

    // Trigger live autocomplete in the active editor
    app.activeTab()->editor.setCursor({ 0, 0 });
    app.activeTab()->editor.insertNewline();
    app.activeTab()->editor.setCursor({ 0, 0 });
    app.activeTab()->editor.insertChar('a');
    app.activeTab()->editor.insertChar('d');
    app.activeTab()->editor.insertChar('d');
    REQUIRE(app.activeTab()->editor.isAutocompleteOpen());
    REQUIRE(app.activeTab()->editor.acceptAutocomplete());

    // Architecture View starts at AppOverview (Level 0)
    REQUIRE(app.mainViewMode() == MainViewMode::Architecture);
    REQUIRE(app.architectureView().zoomLevel() == ArchZoomLevel::AppOverview);
    REQUIRE(!app.architectureView().graph().components.empty());
    REQUIRE(!app.architectureView().graph().dependencies.empty());
    REQUIRE(!app.architectureView().graph().modules.empty());

    // Open dependency info dialog and close it
    const std::string firstDepId = app.architectureView().graph().dependencies.front().id;
    app.architectureView().openDependencyDialog(firstDepId);
    REQUIRE(app.architectureView().activeDependencyDialogId() == firstDepId);
    app.architectureView().closeDependencyDialog();
    REQUIRE(app.architectureView().activeDependencyDialogId().empty());

    // 4-level semantic zoom: AppOverview -> Modules/Classes -> ComponentZoom -> back to AppOverview
    app.architectureView().drillIntoApp();
    REQUIRE(app.architectureView().zoomLevel() == ArchZoomLevel::Modules ||
            app.architectureView().zoomLevel() == ArchZoomLevel::Classes);
    const std::string firstCompId = app.architectureView().graph().components.front().id;
    app.architectureView().zoomIntoComponent(firstCompId);
    REQUIRE(app.architectureView().zoomLevel() == ArchZoomLevel::ComponentZoom);
    app.architectureView().zoomOutToSystem();
    REQUIRE(app.architectureView().zoomLevel() == ArchZoomLevel::AppOverview);

    // Switching workspaces dynamically reloads Project, CMake, Architecture, and AI Terminal
    REQUIRE(app.openWorkspace("/Users/A1AC6BC/Projects/misc/kitstate"));
    REQUIRE(app.cmakeModel().projectName() == "kitstate");
    REQUIRE(app.mainViewMode() == MainViewMode::Architecture);

    // Headless render test (both Architecture View, Open Project Modal, and Code View)
    kit2d::Kit kit(kit2d::Flags::INIT_VIDEO);
    kit2d::Window window(kit2d::WindowConfig { "CodeBlast Headless Test", 1440, 900, false, true });
    kit2d::Graphics g;
    g.setLogicalSize(1440, 900);
    g.clear();
    app.render(g, 1440, 900);
    app.openProjectModal();
    app.render(g, 1440, 900);
    app.closeProjectModal();
    app.architectureView().zoomIntoComponent(firstCompId);
    app.render(g, 1440, 900);
    app.setMainViewMode(MainViewMode::Code);
    app.render(g, 1440, 900);
    g.present();
    kitui::TextRenderer::instance().clearCache();
}

} // namespace

void testMultiLanguageAnalyzers() {
    auto& reg = LanguageAnalyzerRegistry::instance();

    // Kotlin analyzer
    const auto* kt = reg.findForFile("Director.kt");
    REQUIRE(kt != nullptr && kt->languageId() == "kotlin");
    std::vector<ArchComponent> ktComps;
    kt->analyzeFile("Director.kt",
        "import dev.kit.StateNode\n"
        "class Director {\n"
        "    fun dispatch(action: String) {\n"
        "        if (action.isNotEmpty()) {\n"
        "            println(action)\n"
        "        }\n"
        "    }\n"
        "}\n",
        ktComps);
    REQUIRE(!ktComps.empty());
    REQUIRE(ktComps[0].name == "Director");
    REQUIRE(ktComps[0].functions.size() == 1);
    REQUIRE(ktComps[0].functions[0].name == "dispatch");

    // Python analyzer
    const auto* py = reg.findForFile("pipeline.py");
    REQUIRE(py != nullptr && py->languageId() == "python");
    std::vector<ArchComponent> pyComps;
    py->analyzeFile("pipeline.py",
        "from core import Runner\n"
        "class Pipeline:\n"
        "    def execute(self, items):\n"
        "        for x in items:\n"
        "            if x > 0:\n"
        "                print(x)\n",
        pyComps);
    REQUIRE(!pyComps.empty());
    REQUIRE(pyComps[0].name == "Pipeline");
    REQUIRE(pyComps[0].functions.size() == 1);
    REQUIRE(pyComps[0].functions[0].name == "execute");
    REQUIRE(pyComps[0].functions[0].branchCount >= 2);
}

void testDynamicPluginsAndKubernetesDiscovery() {
    PluginManager pm;
    const std::size_t loaded = pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR);
    REQUIRE(loaded >= 4); // lang_cpp, lang_kotlin, lang_python, arch_kubernetes

    // 1. C++ language plugin: highlighting + double-click smart selection + completions
    const auto* cpp = pm.findLanguagePluginById("cpp");
    REQUIRE(cpp != nullptr);
    const auto spans = pm.highlightLine(*cpp, "constexpr int answer = 42; // ok");
    REQUIRE(!spans.empty());

    const std::vector<std::string> sampleLines {
        "void compute(int x) {",
        "    std::string s = \"hello world\";",
        "}"
    };
    const auto selWord = pm.selectOnDoubleClick(*cpp, sampleLines, { 0, 7 }); // "compute"
    REQUIRE(selWord.has_value() && selWord->first.col == 5 && selWord->second.col == 12);
    const auto selStr = pm.selectOnDoubleClick(*cpp, sampleLines, { 1, 21 }); // right after '"'
    REQUIRE(selStr.has_value() && selStr->first.col == 21 && selStr->second.col == 32);

    // 2. Kotlin & Python language plugins loaded
    REQUIRE(pm.findLanguagePluginById("kotlin") != nullptr);
    REQUIRE(pm.findLanguagePluginById("python") != nullptr);

    // 3. Kubernetes Architecture Discovery plugin on synthetic K8s YAML manifest
    const std::filesystem::path tmpK8s = "/tmp/codeblast_k8s_plugin_test";
    std::filesystem::remove_all(tmpK8s);
    std::filesystem::create_directories(tmpK8s / "deploy");
    {
        std::ofstream ofs(tmpK8s / "deploy" / "stack.yaml");
        ofs << "apiVersion: apps/v1\n"
               "kind: Deployment\n"
               "metadata:\n"
               "  name: payments-api\n"
               "spec:\n"
               "  replicas: 3\n"
               "  template:\n"
               "    spec:\n"
               "      containers:\n"
               "        - image: ghcr.io/acme/payments:1.4\n"
               "---\n"
               "apiVersion: v1\n"
               "kind: Service\n"
               "metadata:\n"
               "  name: payments-svc\n"
               "spec:\n"
               "  selector:\n"
               "    app: payments-api\n";
    }
    ArchitectureGraph k8sGraph;
    pm.runArchitecturePlugins(tmpK8s, k8sGraph);
    REQUIRE(k8sGraph.dependencies.size() == 2);
    REQUIRE(!k8sGraph.edges.empty()); // Service -> Deployment selector edge
    std::filesystem::remove_all(tmpK8s);
}

void testRemovedModuleAndEdgeArchDiff() {
    const std::filesystem::path tmpRepo = "/tmp/codeblast_arch_diff_test";
    std::filesystem::remove_all(tmpRepo);
    std::filesystem::create_directories(tmpRepo / "src");

    // Initial commit: App depends on OldAuth
    {
        std::ofstream(tmpRepo / "src" / "OldAuth.hpp") << "class OldAuth { public: void login() {} };\n";
        std::ofstream(tmpRepo / "src" / "App.cpp") << "#include \"OldAuth.hpp\"\nclass App { public: void run() {} };\n";
    }
    const std::string git = "git -C \"" + tmpRepo.string() + "\" ";
    REQUIRE(std::system((git + "init -q && " + git + "config user.email test@test && " +
                         git + "config user.name test && " + git + "add . && " +
                         git + "commit -q -m init").c_str()) == 0);

    // Working-tree change: delete OldAuth.hpp, add NewOAuth.hpp, rewire App.cpp to NewOAuth.hpp
    std::filesystem::remove(tmpRepo / "src" / "OldAuth.hpp");
    {
        std::ofstream(tmpRepo / "src" / "NewOAuth.hpp") << "class NewOAuth { public: void authorize() {} };\n";
        std::ofstream(tmpRepo / "src" / "App.cpp") << "#include \"NewOAuth.hpp\"\nclass App { public: void run() {} };\n";
    }

    const auto graph = ArchitectureAnalyzer::analyzeWorkspace(tmpRepo, /*includeGitDiff=*/true);
    const auto* oldAuth = graph.findComponent("comp:OldAuth");
    const auto* newAuth = graph.findComponent("comp:NewOAuth");
    REQUIRE(oldAuth != nullptr && oldAuth->diffStatus == DiffStatus::Removed);
    REQUIRE(newAuth != nullptr && newAuth->diffStatus == DiffStatus::Added);
    REQUIRE(graph.removedComponents >= 1);
    REQUIRE(graph.removedEdges >= 1);
    REQUIRE(graph.newEdges >= 1);

    std::filesystem::remove_all(tmpRepo);
}

void testAppearanceSettingsAndPersistence() {
    const std::filesystem::path tmpDir = "/tmp/codeblast_appearance_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);

    IdeApp app(tmpDir);
    REQUIRE(!app.isSettingsModalOpen());
    app.openSettingsModal();
    REQUIRE(app.isSettingsModalOpen());

    AppearanceSettings custom;
    custom.themePreset = kitui::ThemePreset::Light;
    custom.codeFontPx = 16.0f;
    custom.uiFontPx = 14.0f;
    custom.lineHeightMultiplier = 1.45f;
    app.applyAppearanceSettings(custom, /*persist=*/false);

    REQUIRE(app.theme().isLight);
    REQUIRE(app.theme().preset == kitui::ThemePreset::Light);
    REQUIRE(std::fabs(kitui::TextRenderer::instance().baseCodeFontPx() - 16.0f) < 0.01f);
    REQUIRE(std::fabs(kitui::TextRenderer::instance().baseUiFontPx() - 14.0f) < 0.01f);
    REQUIRE(std::fabs(kitui::TextRenderer::instance().lineHeightMultiplier() - 1.45f) < 0.01f);

    const auto cfgFile = tmpDir / "appearance.cfg";
    REQUIRE(app.saveAppearanceSettings(cfgFile));

    // Reset to defaults then reload from file
    app.applyAppearanceSettings(AppearanceSettings {}, /*persist=*/false);
    REQUIRE(!app.theme().isLight);
    REQUIRE(app.loadAppearanceSettings(cfgFile));
    REQUIRE(app.theme().isLight);
    REQUIRE(app.theme().preset == kitui::ThemePreset::Light);
    REQUIRE(std::fabs(app.appearanceSettings().codeFontPx - 16.0f) < 0.01f);
    REQUIRE(std::fabs(app.appearanceSettings().lineHeightMultiplier - 1.45f) < 0.01f);

    // Restore clean defaults for subsequent tests
    app.applyAppearanceSettings(AppearanceSettings {}, /*persist=*/false);
    app.closeSettingsModal();
    REQUIRE(!app.isSettingsModalOpen());

    std::filesystem::remove_all(tmpDir);
}

void testDiagnosticsPluginAndFixPrompt() {
    PluginManager pm;
    const std::size_t loaded = pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR);
    REQUIRE(loaded >= 5); // lang_cpp, lang_kotlin, lang_python, arch_kubernetes, diag_quality

    std::vector<std::string> lines;
    lines.push_back("#pragma once");
    lines.push_back("using namespace std;");
    lines.push_back("// FIXME: clean up legacy allocation");
    lines.push_back("void processOrders() {");
    lines.push_back("    int* p = new int(42);");
    lines.push_back("    try { (void)p; } catch (...) {}");
    for (int i = 0; i < 82; ++i) {
        lines.push_back("    int x" + std::to_string(i) + " = " + std::to_string(i) + ";");
    }
    lines.push_back("}");

    const auto diags = pm.runDiagnosticsPlugins("include/Orders.hpp", lines);
    auto hasRule = [&](std::string_view rule) {
        for (const auto& d : diags) {
            if (d.ruleId == rule) return true;
        }
        return false;
    };
    REQUIRE(hasRule("CB-HDR-USING-NS"));
    REQUIRE(hasRule("CB-TODO"));
    REQUIRE(hasRule("CB-RAW-NEW"));
    REQUIRE(hasRule("CB-EMPTY-CATCH"));
    REQUIRE(hasRule("CB-LONG-FN"));

    // Build configurable Fix Prompt for CB-LONG-FN
    PluginDiagnostic longFnDiag;
    for (const auto& d : diags) {
        if (d.ruleId == "CB-LONG-FN") { longFnDiag = d; break; }
    }
    const std::string customPrefix = "As a senior software developer, refactor cleanly and make no mistakes.";
    const std::string prompt = FixPromptBuilder::buildCodeFixPrompt(
        customPrefix,
        FixPromptBuilder::fromPluginDiagnostic(longFnDiag),
        lines
    );
    REQUIRE(prompt.find(customPrefix) == 0);
    REQUIRE(prompt.find("[CB-LONG-FN]") != std::string::npos);
    REQUIRE(prompt.find("include/Orders.hpp:4") != std::string::npos);
    REQUIRE(prompt.find("processOrders") != std::string::npos);
    REQUIRE(prompt.find(">>>") != std::string::npos);

    // Verify IdeApp prefix persistence & Fix Prompt modal
    const std::filesystem::path tmpDir = "/tmp/codeblast_fixprompt_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);
    IdeApp app(tmpDir);
    AppearanceSettings st = app.appearanceSettings();
    st.fixPromptPrefix = customPrefix;
    app.applyAppearanceSettings(st, /*persist=*/false);
    const auto cfg = tmpDir / "appearance.cfg";
    REQUIRE(app.saveAppearanceSettings(cfg));
    app.applyAppearanceSettings(AppearanceSettings {}, /*persist=*/false);
    REQUIRE(app.loadAppearanceSettings(cfg));
    REQUIRE(app.appearanceSettings().fixPromptPrefix == customPrefix);

    app.openFixPromptForTarget(FixPromptBuilder::fromPluginDiagnostic(longFnDiag), lines);
    REQUIRE(app.isFixPromptModalOpen());
    REQUIRE(app.activeFixPrompt().find(customPrefix) == 0);
    app.closeFixPromptModal();
    REQUIRE(!app.isFixPromptModalOpen());

    // Verify Window Menu Bar actions dispatch cleanly
    REQUIRE(app.executeMenuAction("act/theme_light"));
    REQUIRE(app.theme().isLight);
    REQUIRE(app.executeMenuAction("act/theme_dark"));
    REQUIRE(!app.theme().isLight);
    REQUIRE(app.executeMenuAction("act/open_remote"));
    REQUIRE(app.isRemoteModalOpen());
    app.closeRemoteModal();

    // Verify multiple independent terminal tabs
    REQUIRE(app.terminalTabCount() == 1);
    REQUIRE(app.executeMenuAction("act/new_terminal"));
    REQUIRE(app.terminalTabCount() == 2);
    REQUIRE(app.activeTerminalIndex() == 1);
    app.setActiveTerminalIndex(0);
    REQUIRE(app.activeTerminalIndex() == 0);
    app.closeTerminalTab(1);
    REQUIRE(app.terminalTabCount() == 1);

    // Verify Left panel is docked side-by-side while Bottom and Right remain temporary overlays
    REQUIRE(!app.dock().isSideOverlay(kitui::DockSide::Left));
    REQUIRE(app.dock().isSideOverlay(kitui::DockSide::Right));
    REQUIRE(app.dock().isSideOverlay(kitui::DockSide::Bottom));
    app.dock().closeAllPanels();
    REQUIRE(!app.dock().hasAnyOpenPanel());
    const float fullCenterW = app.dock().compute({ 0.0f, 0.0f, 1440.0f, 900.0f }).centerArea.w;

    // Opening Left panel docks it next to centerArea (takes width from centerArea, full height)
    app.dock().openPanel("panel/project");
    const auto& gLeftOpen = app.dock().compute({ 0.0f, 0.0f, 1440.0f, 900.0f });
    REQUIRE(gLeftOpen.left.open);
    REQUIRE(gLeftOpen.centerArea.w < fullCenterW - 100.0f);
    REQUIRE(std::fabs(gLeftOpen.left.panelRect.y - gLeftOpen.centerArea.y) < 1.0f);
    REQUIRE(std::fabs(gLeftOpen.left.panelRect.h - gLeftOpen.centerArea.h) < 1.0f);
    const float dockedCenterW = gLeftOpen.centerArea.w;

    // Opening Right panel floats over centerArea without shrinking it, and keeps Left open
    app.dock().openPanel("panel/cmake");
    const auto& gRightOpen = app.dock().compute({ 0.0f, 0.0f, 1440.0f, 900.0f });
    REQUIRE(gRightOpen.left.open);
    REQUIRE(gRightOpen.right.open);
    REQUIRE(std::fabs(gRightOpen.centerArea.w - dockedCenterW) < 1.0f);
    REQUIRE(std::fabs(gRightOpen.right.panelRect.y - (gRightOpen.centerArea.y + 33.0f + 14.0f)) < 1.0f);
    REQUIRE(std::fabs(gRightOpen.right.panelRect.h - (gRightOpen.centerArea.h - 33.0f - 28.0f)) < 1.0f);

    // Clicking on the center area outside the Right overlay auto-hides Right, but keeps docked Left open
    kit2d::EventFrame clickCenter;
    clickCenter.pointerEvents.emplace_back(kit2d::PointerEvent {
        gRightOpen.centerArea.x + 60.0f, gRightOpen.centerArea.centerY(), true, false, 0, 0.0f, false
    });
    app.handleFrame(clickCenter, 1440, 900);
    REQUIRE(!app.dock().hasAnyOpenOverlayPanel());
    REQUIRE(app.dock().isSideOpen(kitui::DockSide::Left));

    std::filesystem::remove_all(tmpDir);
}

void testAiAgentPluginsAndViews() {
    PluginManager pm;
    const std::size_t loaded = pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR);
    REQUIRE(loaded >= 7); // 3 lang + k8s + diag_quality + antigravity + codex

    const auto* agy = pm.findAiAgentPluginById("ai_antigravity");
    const auto* codex = pm.findAiAgentPluginById("ai_codex");
    REQUIRE(agy != nullptr);
    REQUIRE(codex != nullptr);
    REQUIRE(std::string(agy->displayName) == "Antigravity");
    REQUIRE(std::string(codex->displayName) == "Codex");

    char cmdBuf[1024] {};
    agy->buildPromptCommand("/tmp/my proj", "Fix 'quotes' cleanly", cmdBuf, sizeof(cmdBuf));
    const std::string agyCmd(cmdBuf);
    REQUIRE(agyCmd.find("agy -p") != std::string::npos);
    REQUIRE(agyCmd.find("'\\''quotes'\\''") != std::string::npos);

    codex->buildPromptCommand("/tmp/my proj", "Refactor helper", cmdBuf, sizeof(cmdBuf));
    const std::string codexCmd(cmdBuf);
    REQUIRE(codexCmd.find("codex exec") != std::string::npos);

    // Verify cross-platform auto-install commands are provided by both plugins
    REQUIRE(agy->buildInstallCommand != nullptr);
    REQUIRE(codex->buildInstallCommand != nullptr);
    agy->buildInstallCommand(cmdBuf, sizeof(cmdBuf));
    REQUIRE(std::string(cmdBuf).find("antigravity.google/cli/install") != std::string::npos);
    codex->buildInstallCommand(cmdBuf, sizeof(cmdBuf));
    REQUIRE(std::string(cmdBuf).find("@openai/codex") != std::string::npos);

    // Verify IdeApp auto-registers dockable Antigravity & Codex views and routes Fix Prompts
    const std::filesystem::path tmpDir = "/tmp/codeblast_ai_views_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir);
    IdeApp app(tmpDir);
    auto* agyView = app.findAiAgentView("ai_antigravity");
    auto* codexView = app.findAiAgentView("ai_codex");
    REQUIRE(agyView != nullptr);
    REQUIRE(codexView != nullptr);

    REQUIRE(app.sendPromptToAiAgent("ai_antigravity", "Review architecture"));
    REQUIRE(app.sendPromptToAiAgent("ai_codex", "Split long function"));
    REQUIRE(agyView->isRunning());
    REQUIRE(codexView->isRunning());
    REQUIRE(agyView->usageSnapshot().sessionPrompts >= 1);
    REQUIRE(codexView->usageSnapshot().sessionPrompts >= 1);

    // Verify live quota & remaining credits reporting via plugin queryUsage
#if !defined(_WIN32)
    ::setenv("AGY_CREDITS_USED", "260", 1);
    ::setenv("AGY_CREDITS_LIMIT", "1000", 1);
    ::setenv("AGY_PLAN", "Team", 1);
    agyView->refreshUsage();
    const auto u = agyView->usageSnapshot();
    REQUIRE(u.hasQuota);
    REQUIRE(std::fabs(u.creditsRemaining - 740.0) < 0.01);
    REQUIRE(agyView->compactUsageLabel().find("740") != std::string::npos);
    REQUIRE(agyView->compactUsageLabel().find("74% left") != std::string::npos);
    ::unsetenv("AGY_CREDITS_USED");
    ::unsetenv("AGY_CREDITS_LIMIT");
    ::unsetenv("AGY_PLAN");
#endif
    std::filesystem::remove_all(tmpDir);
}

void testKitRemotePhoneBridgeEndToEnd() {
    const std::filesystem::path tmpDir = "/tmp/codeblast_kitremote_e2e_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir / "src");
    {
        std::ofstream(tmpDir / "src" / "PaymentService.hpp")
            << "class PaymentService {\npublic:\n    void charge() {}\n};\n";
    }

    IdeApp app(tmpDir);
    REQUIRE(app.remoteBridge().start("127.0.0.1", 0, /*requireEncryption=*/true));
    app.syncRemoteSnapshot();
    const std::string uri = app.remoteBridge().pairingUri("127.0.0.1");
    const auto ep = kitremote::parsePairingUri(uri);
    REQUIRE(ep.has_value());

    // Pair with SPAKE2 6-digit PIN and establish ChaCha20-Poly1305 AEAD session
    const auto paired = kitremote::RemoteClient::pair(
        ep->address, ep->port, ep->pin, "test-phone", "Test Phone", ep->hostId);
    REQUIRE(paired.has_value());

    kitremote::RemoteClient phone;
    REQUIRE(phone.connectPaired(ep->address, ep->port, "test-phone", *paired));
    REQUIRE(phone.isEncrypted());

    const auto snap = phone.readState();
    REQUIRE(snap.has_value());
    REQUIRE(snap->screen == "codeblast_kitremote_e2e_test");

    // Send a prompt from the phone to Antigravity on desktop IDE
    kitremote::RemoteAction promptAct;
    promptAct.reqId = 1;
    promptAct.kind = "agent:ai_antigravity";
    promptAct.targetId = "remote/send_prompt";
    promptAct.value = std::string("Review PaymentService for edge cases");
    REQUIRE(phone.sendAction(promptAct));

    // Process incoming phone actions on desktop IDE main loop
    app.processRemoteActions();
    auto* agy = app.findAiAgentView("ai_antigravity");
    REQUIRE(agy != nullptr);
    REQUIRE(agy->usageSnapshot().sessionPrompts >= 1);

    // Inspect PaymentService.hpp read-only from phone
    kitremote::RemoteAction openAct;
    openAct.reqId = 2;
    openAct.kind = "item.activate";
    openAct.targetId = "remote/arch_changes";
    openAct.value = (tmpDir / "src" / "PaymentService.hpp").string();
    REQUIRE(phone.sendAction(openAct));
    app.processRemoteActions();

    const auto snap2 = phone.readState();
    REQUIRE(snap2.has_value());
    bool foundCodeLine = false;
    for (const auto& item : snap2->items) {
        if (item.id.rfind("code:", 0) == 0 && item.label.find("class PaymentService") != std::string::npos) {
            foundCodeLine = true;
        }
    }
    REQUIRE(foundCodeLine);

    phone.disconnect();
    app.remoteBridge().stop();
    std::filesystem::remove_all(tmpDir);
}

void testPluginAutocompleteLocalFunctionPriority() {
    PluginManager pm;
    REQUIRE(pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR) >= 3);

    // C++ plugin: local function `returnOrderTotal()` must rank strictly above keyword `return`
    {
        const auto* cpp = pm.findLanguagePluginById("cpp");
        REQUIRE(cpp != nullptr);
        const std::vector<std::string> lines {
            "class OrderEngine {",
            "public:",
            "    int returnOrderTotal(int count) {",
            "        int returnValue = count;",
            "        return returnValue;",
            "    }",
            "};"
        };
        const auto items = pm.completionsForContext(*cpp, lines, { 4, 12 }, "ret");
        REQUIRE(!items.empty());
        REQUIRE(items.front().label == "returnOrderTotal");
        REQUIRE(items.front().kindBadge == "FN");
        REQUIRE(items.front().priority == CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION);
        // Verify local function outranks keyword `return` and local var `returnValue`
        bool sawKeyword = false;
        for (const auto& it : items) {
            if (it.label == "return") {
                sawKeyword = true;
                REQUIRE(items.front().priority > it.priority);
            }
        }
        REQUIRE(sawKeyword);
    }

    // Kotlin plugin: local `fun suspendSync()` must rank strictly above keyword `suspend fun`
    {
        const auto* kt = pm.findLanguagePluginById("kotlin");
        REQUIRE(kt != nullptr);
        const std::vector<std::string> lines {
            "class SyncController {",
            "    suspend fun suspendSync() {}",
            "}"
        };
        const auto items = pm.completionsForContext(*kt, lines, { 1, 20 }, "susp");
        REQUIRE(!items.empty());
        REQUIRE(items.front().label == "suspendSync");
        REQUIRE(items.front().kindBadge == "FN");
    }

    // Python plugin: local `def default_config()` must rank strictly above keyword `def`
    {
        const auto* py = pm.findLanguagePluginById("python");
        REQUIRE(py != nullptr);
        const std::vector<std::string> lines {
            "def default_config():",
            "    return {}",
            "def"
        };
        const auto items = pm.completionsForContext(*py, lines, { 2, 3 }, "def");
        REQUIRE(!items.empty());
        REQUIRE(items.front().label == "default_config");
        REQUIRE(items.front().kindBadge == "FN");
    }
}

void testProjectTreeDeepNestingAndFlattenPackages() {
    const std::filesystem::path tmpDir = "/tmp/codeblast_project_flatten_test";
    std::filesystem::remove_all(tmpDir);
    const auto deepDir = tmpDir / "src" / "main" / "java" / "com" / "acme" / "feature" / "ui";
    std::filesystem::create_directories(deepDir);
    {
        std::ofstream(deepDir / "App.kt") << "fun main() {}\n";
    }

    ProjectModel model;
    model.setRoot(tmpDir);

    // Default: flattenPackages == true -> root folder (depth 0, expanded) + collapsed single-child chain (depth 1)
    REQUIRE(model.flattenPackages());
    auto nodes = model.buildTreeNodes();
    REQUIRE(nodes.size() == 2);
    REQUIRE(nodes[0].label == tmpDir.filename().string());
    REQUIRE(nodes[0].isFolder);
    REQUIRE(nodes[0].expanded);
    REQUIRE(nodes[0].depth == 0);
    REQUIRE(nodes[1].label == "src/main/java/com/acme/feature/ui");
    REQUIRE(nodes[1].isFolder);
    REQUIRE(nodes[1].depth == 1);

    // Expanding the flattened folder immediately reveals the deeply nested file (depth 7 > old cap 4)
    model.toggleExpanded(nodes[1].id);
    nodes = model.buildTreeNodes();
    REQUIRE(nodes.size() == 3);
    REQUIRE(nodes[2].label == "App.kt");

    // Disable flattenPackages -> each level is separate and still expands past depth 4
    model.setFlattenPackages(false);
    model.setRoot(tmpDir);
    std::filesystem::path cur = model.root();
    for (const char* seg : { "src", "main", "java", "com", "acme", "feature", "ui" }) {
        cur /= seg;
        model.toggleExpanded(cur.string());
    }
    const auto unflattened = model.buildTreeNodes();
    bool foundDeepFile = false;
    for (const auto& n : unflattened) {
        if (n.label == "App.kt" && n.depth == 8) foundDeepFile = true;
    }
    REQUIRE(foundDeepFile);

    std::filesystem::remove_all(tmpDir);
}

void testJavaPluginAndImportCollapsing() {
    PluginManager pm;
    REQUIRE(pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR) >= 4);

    // 1. Java plugin loaded, highlights, and prioritizes local methods above language APIs
    const auto* java = pm.findLanguagePluginById("java");
    REQUIRE(java != nullptr);
    REQUIRE(pm.findLanguagePluginForFile("OrderService.java") == java);
    const std::vector<std::string> javaLines {
        "package com.acme.orders;",
        "",
        "import java.util.List;",
        "import java.util.Map;",
        "import java.util.Optional;",
        "",
        "public class OrderService {",
        "    public Optional<String> optionalSummary(int id) {",
        "        return Optional.empty();",
        "    }",
        "}"
    };
    const auto spans = pm.highlightLine(*java, javaLines[6]);
    REQUIRE(!spans.empty());

    const auto items = pm.completionsForContext(*java, javaLines, { 8, 18 }, "opt");
    REQUIRE(!items.empty());
    REQUIRE(items.front().label == "optionalSummary");
    REQUIRE(items.front().kindBadge == "FN");
    REQUIRE(items.front().priority == CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION);

    // 2. Automatic import section collapsing in CodeEditor (Java, Kotlin, C++)
    kitui::CodeEditor editor;
    editor.setLanguageId("java");
    editor.setText(
        "package com.acme.orders;\n"
        "\n"
        "import java.util.List;\n"
        "import java.util.Map;\n"
        "import java.util.Optional;\n"
        "\n"
        "public class OrderService {\n"
        "}\n"
    );
    REQUIRE(editor.hasImportFold());
    REQUIRE(editor.isImportSectionCollapsed());
    REQUIRE(editor.visualLineCount() == editor.lines().size() - 2); // 3 import lines collapsed to 1

    editor.toggleImportFold();
    REQUIRE(!editor.isImportSectionCollapsed());
    REQUIRE(editor.visualLineCount() == editor.lines().size());

    // Jumping to a line inside the collapsed import section automatically expands it
    editor.setImportSectionCollapsed(true);
    REQUIRE(editor.isImportSectionCollapsed());
    editor.goToLine(4); // 2nd import line
    REQUIRE(!editor.isImportSectionCollapsed());
}

void testMultiProjectWorkspaceDiscovery() {
    const std::filesystem::path tmpRoot = "/tmp/codeblast_multiproject_test";
    std::filesystem::remove_all(tmpRoot);
    std::filesystem::create_directories(tmpRoot / "kit2d" / "src");
    std::filesystem::create_directories(tmpRoot / "movieblast" / "src");
    std::filesystem::create_directories(tmpRoot / "rusttool" / "src");

    {
        std::ofstream f(tmpRoot / "kit2d" / "CMakeLists.txt");
        f << "cmake_minimum_required(VERSION 3.20)\nproject(kit2d)\n";
    }
    {
        std::ofstream f(tmpRoot / "kit2d" / "src" / "Canvas.cpp");
        f << "class Canvas { void draw() {} };\n";
    }
    {
        std::ofstream f(tmpRoot / "movieblast" / "CMakeLists.txt");
        f << "cmake_minimum_required(VERSION 3.20)\nproject(MovieBlast)\nadd_subdirectory(../kit2d kit2d-build)\n";
    }
    {
        std::ofstream f(tmpRoot / "movieblast" / "src" / "Player.cpp");
        f << "class Player { void play() {} };\n";
    }
    {
        std::ofstream f(tmpRoot / "rusttool" / "Cargo.toml");
        f << "[package]\nname = \"rusttool\"\nversion = \"0.1.0\"\n";
    }

    const auto graph = ArchitectureAnalyzer::analyzeWorkspace(tmpRoot, /*includeGitDiff=*/false);
    REQUIRE(graph.isMultiProject);
    REQUIRE(graph.projects.size() == 3);
    REQUIRE(graph.projectEdges.size() == 1);
    REQUIRE(graph.projectEdges[0].fromProjectId == "proj:movieblast");
    REQUIRE(graph.projectEdges[0].toProjectId == "proj:kit2d");

    std::filesystem::remove_all(tmpRoot);
}

void testCodeDiffAndGitHistoryViews() {
    CodeDiffView diff;
    const std::string sampleDiff =
        "diff --git a/src/Foo.cpp b/src/Foo.cpp\n"
        "index 1111111..2222222 100644\n"
        "--- a/src/Foo.cpp\n"
        "+++ b/src/Foo.cpp\n"
        "@@ -10,4 +10,5 @@ int foo() {\n"
        "     int a = 1;\n"
        "-    int b = 2;\n"
        "+    int b = 3;\n"
        "+    int c = 4;\n"
        "     return a + b;\n";
    diff.setDiff("Git Diff — Foo.cpp", "src/Foo.cpp", sampleDiff);
    REQUIRE(diff.addedCount() == 2);
    REQUIRE(diff.removedCount() == 1);
    REQUIRE(diff.lines().size() == 7); // FileHeader + HunkHeader + 5 body lines
    REQUIRE(diff.lines()[0].kind == DiffLineKind::FileHeader);
    REQUIRE(diff.lines()[0].text == "src/Foo.cpp");
    REQUIRE(diff.lines()[1].kind == DiffLineKind::HunkHeader);
    REQUIRE(diff.lines()[2].kind == DiffLineKind::Context);
    REQUIRE(diff.lines()[2].oldLine == 10);
    REQUIRE(diff.lines()[2].newLine == 10);
    REQUIRE(diff.lines()[3].kind == DiffLineKind::Removed);
    REQUIRE(diff.lines()[3].oldLine == 11);
    REQUIRE(diff.lines()[3].newLine == 0);
    REQUIRE(diff.lines()[4].kind == DiffLineKind::Added);
    REQUIRE(diff.lines()[4].oldLine == 0);
    REQUIRE(diff.lines()[4].newLine == 11);
    REQUIRE(diff.lines()[5].kind == DiffLineKind::Added);
    REQUIRE(diff.lines()[5].newLine == 12);

    GitHistoryView hist;
    const std::string sampleLog =
        "a1b2c3d\x1f" "2026-12-28\x1f" "Alice\x1f" "Add diff viewer\n"
        "e4f5g6h\x1f" "2026-12-27\x1f" "Bob\x1f" "Initial commit\n";
    hist.setHistory("/tmp/repo/src/Foo.cpp", "/tmp/repo", sampleLog);
    REQUIRE(hist.commits().size() == 2);
    REQUIRE(hist.commits()[0].hash == "a1b2c3d");
    REQUIRE(hist.commits()[0].date == "2026-12-28");
    REQUIRE(hist.commits()[0].author == "Alice");
    REQUIRE(hist.commits()[0].subject == "Add diff viewer");
    REQUIRE(hist.commits()[1].hash == "e4f5g6h");

    // 3. ProjectModel git uncommitted file status & root unpushed indicator
    const std::filesystem::path gitRepo = "/tmp/codeblast_git_status_test";
    std::filesystem::remove_all(gitRepo);
    std::filesystem::create_directories(gitRepo / "src");
    {
        std::ofstream(gitRepo / "src" / "main.cpp") << "int main() { return 0; }\n";
    }
    const std::string initCmd =
        "git -C \"" + gitRepo.string() + "\" init -q && "
        "git -C \"" + gitRepo.string() + "\" config user.email test@example.com && "
        "git -C \"" + gitRepo.string() + "\" config user.name Tester && "
        "git -C \"" + gitRepo.string() + "\" add . && "
        "git -C \"" + gitRepo.string() + "\" commit -q -m \"Initial commit\"";
    REQUIRE(std::system(initCmd.c_str()) == 0);

    // Modify tracked file and create an untracked file
    {
        std::ofstream(gitRepo / "src" / "main.cpp") << "int main() { return 1; }\n";
        std::ofstream(gitRepo / "src" / "extra.cpp") << "void extra() {}\n";
    }

    ProjectModel pm;
    pm.setRoot(gitRepo);
    REQUIRE(pm.repoUnpushedCount(gitRepo) >= 1);
    REQUIRE(pm.gitFileStatus(gitRepo / "src" / "main.cpp") == 'M');
    REQUIRE(pm.gitFileStatus(gitRepo / "src" / "extra.cpp") == '?');
    REQUIRE(pm.dirHasUncommittedChanges(gitRepo / "src"));

    const auto nodes = pm.buildTreeNodes();
    REQUIRE(!nodes.empty());
    REQUIRE(nodes[0].depth == 0);
    REQUIRE(nodes[0].statusTag.find("unpushed") != std::string::npos);

    std::filesystem::remove_all(gitRepo);
}

void testSemanticHighlightingAndThemePalettes() {
    PluginManager pm;
    REQUIRE(pm.loadFromDirectory(CODEBLAST_TEST_PLUGINS_DIR) >= 4);
    const auto* cpp = pm.findLanguagePluginById("cpp");
    REQUIRE(cpp != nullptr);

    const auto darkTheme = kitui::Theme::forPreset(kitui::ThemePreset::Dark);
    const auto lightTheme = kitui::Theme::forPreset(kitui::ThemePreset::Light);
    const auto midTheme = kitui::Theme::forPreset(kitui::ThemePreset::Midnight);
    const auto paperTheme = kitui::Theme::forPreset(kitui::ThemePreset::PaperLight);
    // Distinct per-theme syntax palettes
    REQUIRE(darkTheme.syntax.type.r != lightTheme.syntax.type.r || darkTheme.syntax.type.g != lightTheme.syntax.type.g);
    REQUIRE(darkTheme.syntax.keyword.r != midTheme.syntax.keyword.r || darkTheme.syntax.keyword.g != midTheme.syntax.keyword.g);
    REQUIRE(lightTheme.syntax.keyword.r != paperTheme.syntax.keyword.r || lightTheme.syntax.keyword.g != paperTheme.syntax.keyword.g);

    const std::vector<std::string> buf {
        "struct my_widget { int count; float ratio; };",
        "/* block comment",
        "   still inside comment */",
        "void demo(my_widget w, MyClass c, std::string s) {",
        "    std::cout << s;",
        "}"
    };

    auto colorEq = [](kit2d::Color a, kit2d::Color b) {
        return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
    };

    // Line 2 is inside a multi-line block comment
    const auto cmtSpans = pm.highlightLineInContext(*cpp, buf, 2, darkTheme.syntax);
    REQUIRE(!cmtSpans.empty());
    REQUIRE(colorEq(cmtSpans[0].foreground, darkTheme.syntax.comment));

    // Line 3: void, my_widget (lowercase declared struct!), MyClass, std::string all colored as Type
    const auto declSpans = pm.highlightLineInContext(*cpp, buf, 3, lightTheme.syntax);
    bool foundLowerStructType = false;
    bool foundPascalType = false;
    bool foundStdStringType = false;
    for (const auto& sp : declSpans) {
        const std::string_view tok = std::string_view(buf[3]).substr(sp.startCol, sp.length);
        if (tok == "my_widget" && colorEq(sp.foreground, lightTheme.syntax.type)) foundLowerStructType = true;
        if (tok == "MyClass" && colorEq(sp.foreground, lightTheme.syntax.type)) foundPascalType = true;
        if (tok == "std::string" && colorEq(sp.foreground, lightTheme.syntax.type)) foundStdStringType = true;
    }
    REQUIRE(foundLowerStructType);
    REQUIRE(foundPascalType);
    REQUIRE(foundStdStringType);

    // Line 4: `std::cout` is emitted as ONE unified span with namespaceSym color
    const auto coutSpans = pm.highlightLineInContext(*cpp, buf, 4, darkTheme.syntax);
    bool foundUnifiedStdCout = false;
    for (const auto& sp : coutSpans) {
        const std::string_view tok = std::string_view(buf[4]).substr(sp.startCol, sp.length);
        if (tok == "std::cout" && colorEq(sp.foreground, darkTheme.syntax.namespaceSym)) {
            foundUnifiedStdCout = true;
        }
    }
    REQUIRE(foundUnifiedStdCout);

    // Separate #include directive color from included header (<iostream> / "Foo.hpp")
    const std::vector<std::string> incBuf { "#include <iostream>" };
    const auto incSpans = pm.highlightLineInContext(*cpp, incBuf, 0, darkTheme.syntax);
    bool foundIncDir = false;
    bool foundIncHdr = false;
    for (const auto& sp : incSpans) {
        const std::string_view tok = std::string_view(incBuf[0]).substr(sp.startCol, sp.length);
        if (tok == "#include" && colorEq(sp.foreground, darkTheme.syntax.preprocessor)) foundIncDir = true;
        if (tok == "<iostream>" && colorEq(sp.foreground, darkTheme.syntax.includeHeader)) foundIncHdr = true;
    }
    REQUIRE(foundIncDir);
    REQUIRE(foundIncHdr);
}

void testAutoIncludeCompletionChoices() {
    // 1. Core C++ STL symbol -> Core <iostream> auto-include on user accept
    kitui::CodeEditor ed;
    ed.setLanguage(kitui::CodeLanguage::Cpp);
    ed.setText("#include <string>\n\nint main() {\n    std::cou\n}\n");
    ed.setCursor({ 3, 12 });

    const std::vector<HeaderSymbolEntry> emptyProj;
    ed.setCompletionProvider([&](const std::vector<std::string>& lines, kitui::TextPos, std::string_view prefix) {
        return CompletionEngine::completeWithHeaders(prefix, lines, {}, emptyProj);
    });
    ed.triggerAutocomplete(/*manual=*/true);
    REQUIRE(ed.isAutocompleteOpen());

    bool foundCoutCore = false;
    for (const auto& item : ed.completions()) {
        if (item.label == "std::cout" && item.isCoreHeader &&
            item.autoInclude == "#include <iostream>" &&
            item.detail.find("Core <iostream>") != std::string::npos) {
            foundCoutCore = true;
            break;
        }
    }
    REQUIRE(foundCoutCore);
    REQUIRE(ed.acceptAutocomplete());
    const std::string afterAccept = ed.text();
    REQUIRE(afterAccept.find("#include <iostream>") != std::string::npos);
    REQUIRE(afterAccept.find("std::cout") != std::string::npos);

    // 2. Project & external library header indexing
    const std::filesystem::path tmpRoot = "/tmp/codeblast_autoinc_test";
    std::filesystem::remove_all(tmpRoot);
    std::filesystem::create_directories(tmpRoot / "app" / "include" / "myproj");
    std::filesystem::create_directories(tmpRoot / "extlib" / "include" / "extlib");
    {
        std::ofstream(tmpRoot / "app" / "include" / "myproj" / "Widget.hpp")
            << "#pragma once\nnamespace myproj {\nclass SuperWidget {\npublic:\n    void draw();\n};\n}\n";
        std::ofstream(tmpRoot / "extlib" / "include" / "extlib" / "NetClient.hpp")
            << "#pragma once\nnamespace extlib {\nstruct SuperClient {\n    int port;\n};\n}\n";
    }
    const auto indexed = CompletionEngine::indexProjectHeaders(tmpRoot / "app");
    const auto projChoices = CompletionEngine::completeWithHeaders("Super", {}, {}, indexed);

    bool foundLocal = false;
    bool foundExternal = false;
    for (const auto& item : projChoices) {
        if (item.label == "myproj::SuperWidget" && !item.isCoreHeader &&
            item.autoInclude == "#include \"myproj/Widget.hpp\"") {
            foundLocal = true;
        }
        if (item.label == "extlib::SuperClient" && !item.isCoreHeader &&
            item.autoInclude == "#include \"extlib/NetClient.hpp\"" &&
            item.detail.find("extlib:") != std::string::npos) {
            foundExternal = true;
        }
    }
    REQUIRE(foundLocal);
    REQUIRE(foundExternal);
    std::filesystem::remove_all(tmpRoot);
}

void testSessionSaveAndRestore() {
    const std::filesystem::path tmpDir = "/tmp/codeblast_session_test";
    std::filesystem::remove_all(tmpDir);
    std::filesystem::create_directories(tmpDir / "src");
    const auto f1 = tmpDir / "src" / "Alpha.cpp";
    const auto f2 = tmpDir / "src" / "Beta.hpp";
    {
        std::ofstream(f1) << "// Alpha\nint a = 1;\nint b = 2;\n";
        std::ofstream(f2) << "#pragma once\nstruct Beta {\n    int x = 42;\n};\n";
    }
    const auto sessionFile = tmpDir / "session.cfg";

    {
        IdeApp app(tmpDir);
        REQUIRE(app.openFile(f1));
        REQUIRE(app.openFile(f2));
        REQUIRE(app.activeTab() != nullptr);
        app.activeTab()->editor.setCursor({ 2, 8 });
        app.setMainViewMode(MainViewMode::Code);
        REQUIRE(app.saveSession(sessionFile));
    }

    {
        IdeApp app2(tmpDir);
        REQUIRE(app2.tabs().empty());
        REQUIRE(app2.loadSession(sessionFile));
        REQUIRE(app2.tabs().size() == 2);
        REQUIRE(app2.activeTab() != nullptr);
        REQUIRE(app2.activeTab()->title == "Beta.hpp");
        REQUIRE(app2.activeTab()->editor.cursor().line == 2);
        REQUIRE(app2.activeTab()->editor.cursor().col == 8);
        REQUIRE(app2.mainViewMode() == MainViewMode::Code);
    }

    std::filesystem::remove_all(tmpDir);
}

void testCustomThemeSaveAndLoad() {
    auto doc = CustomThemeDocument::fromPreset(kitui::ThemePreset::Carbon, "Neon Zero One");
    doc.isLight = false;
    doc.ideTheme.panelBorder = { 42, 210, 195, 255 };
    doc.ensureLanguagePalette("cpp").keyword = { 255, 110, 90, 255 };
    doc.ensureLanguagePalette("python").function = { 120, 200, 255, 255 };
    doc.ensureLanguagePalette("java").type = { 90, 230, 150, 255 };

    const std::filesystem::path tmpFile = "/tmp/codeblast_custom_theme_test.cbtheme";
    std::filesystem::remove(tmpFile);
    REQUIRE(doc.saveToFile(tmpFile));

    const auto loaded = CustomThemeDocument::loadFromFile(tmpFile);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->name == "Neon Zero One");
    REQUIRE(!loaded->isLight);
    REQUIRE(loaded->ideTheme.panelBorder.r == 42 && loaded->ideTheme.panelBorder.g == 210 && loaded->ideTheme.panelBorder.b == 195);
    REQUIRE(loaded->languagePalettes.size() == 3);
    REQUIRE(loaded->paletteForLanguage("cpp").keyword.r == 255 && loaded->paletteForLanguage("cpp").keyword.g == 110);
    REQUIRE(loaded->paletteForLanguage("python").function.r == 120 && loaded->paletteForLanguage("python").function.b == 255);
    REQUIRE(loaded->paletteForLanguage("java").type.g == 230);
    std::filesystem::remove(tmpFile);
}

int main() {
    testCompletionOutlineAndDiagnostics();
    testCMakeModelParsingAndTree();
    testArchitectureAnalyzerHealthAndCycles();
    testMultiLanguageAnalyzers();
    testDynamicPluginsAndKubernetesDiscovery();
    testRemovedModuleAndEdgeArchDiff();
    testAppearanceSettingsAndPersistence();
    testDiagnosticsPluginAndFixPrompt();
    testPluginAutocompleteLocalFunctionPriority();
    testProjectTreeDeepNestingAndFlattenPackages();
    testJavaPluginAndImportCollapsing();
    testMultiProjectWorkspaceDiscovery();
    testCodeDiffAndGitHistoryViews();
    testSemanticHighlightingAndThemePalettes();
    testAutoIncludeCompletionChoices();
    testSessionSaveAndRestore();
    testCustomThemeSaveAndLoad();
    testAiAgentPluginsAndViews();
    testKitRemotePhoneBridgeEndToEnd();
    testIdeAppHeadlessWorkflow();
    std::cout << "codeblast_tests: ALL PASSED\n";
    return 0;
}
