#include "IdeApp.hpp"
#include "NativeMenuBar.hpp"

#include "kitui/IconAtlas.hpp"
#include "kitui/TextRenderer.hpp"
#include <kit2d/core/Flags.hpp>
#include <kit2d/core/Kit.hpp>
#include <kit2d/core/Window.hpp>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace {

std::filesystem::path findAppIconPath(const char* argv0, bool macStyle) {
    const std::string fileName = macStyle ? "codeblast_icon_mac.png" : "codeblast_256.png";
    const std::string fallbackName = "codeblast_icon.png";
    std::vector<std::filesystem::path> roots;
    if (argv0 && *argv0) {
        std::error_code ec;
        const auto exeDir = std::filesystem::weakly_canonical(argv0, ec).parent_path();
        if (!exeDir.empty()) {
            roots.push_back(exeDir / "assets" / "icons");
            roots.push_back(exeDir / ".." / "Resources");
        }
    }
#ifdef CODEBLAST_DEFAULT_ASSETS_DIR
    roots.push_back(std::filesystem::path(CODEBLAST_DEFAULT_ASSETS_DIR) / "icons");
#endif
    roots.push_back(std::filesystem::current_path() / "assets" / "icons");

    std::error_code ec;
    for (const auto& dir : roots) {
        if (std::filesystem::is_regular_file(dir / fileName, ec)) return dir / fileName;
        if (macStyle && std::filesystem::is_regular_file(dir / "codeblast.icns", ec)) return dir / "codeblast.icns";
        if (std::filesystem::is_regular_file(dir / fallbackName, ec)) return dir / fallbackName;
    }
    return {};
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path workspace = std::filesystem::current_path();
    std::filesystem::path initialFile;
    if (argc > 1) {
        std::filesystem::path arg(argv[1]);
        if (std::filesystem::is_regular_file(arg)) {
            initialFile = arg;
            workspace = arg.parent_path().empty() ? std::filesystem::current_path() : arg.parent_path();
        } else if (std::filesystem::is_directory(arg)) {
            workspace = arg;
        }
    } else if (const auto lastWs = codeblast::IdeApp::loadLastWorkspacePath(); lastWs.has_value()) {
        workspace = *lastWs;
    }

    kit2d::Kit kit(kit2d::Flags::INIT_VIDEO);
    int curW = 1440;
    int curH = 900;
    const std::string wsName = workspace.filename().string();
    const std::string initialTitle = wsName.empty() ? "CodeBlast" : ("CodeBlast - " + wsName);
    kit2d::Window window(kit2d::WindowConfig { initialTitle, curW, curH, false, false });
#if defined(__APPLE__)
    if (const auto iconPath = findAppIconPath(argc > 0 ? argv[0] : nullptr, true); !iconPath.empty()) {
        codeblast::NativeMenuBar::setAppIcon(iconPath.string());
    }
#else
    if (const auto iconPath = findAppIconPath(argc > 0 ? argv[0] : nullptr, false); !iconPath.empty()) {
        window.setIcon(iconPath.string().c_str());
    }
#endif
    kit2d::Graphics g;
    g.setLogicalSize(curW, curH);

    codeblast::IdeApp app(workspace);
    if (!initialFile.empty()) {
        app.openFile(initialFile);
        app.setMainViewMode(codeblast::MainViewMode::Code);
    } else {
        app.restoreCurrentWorkspaceSession();
    }

    while (true) {
        const auto frame = window.pollEvents();
        if (frame.quitRequested) break;

        // Dynamically match window bounds on resize/maximize so there are zero bezels.
        const auto bounds = window.getBounds();
        const int w = std::max(640, bounds.width);
        const int h = std::max(400, bounds.height);
        if (w != curW || h != curH) {
            curW = w;
            curH = h;
            g.setLogicalSize(curW, curH);
        }

        app.handleFrame(frame, curW, curH);
        window.setSystemCursor(app.desiredCursor());
        g.clear();
        app.render(g, curW, curH);
        g.present();
    }
    kitui::IconAtlas::instance().clearCache();
    kitui::RippleManager::instance().clearCache();
    kitui::TextRenderer::instance().clearCache();
    return 0;
}
