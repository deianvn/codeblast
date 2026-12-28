#include "IdeApp.hpp"

#include "kitui/TextRenderer.hpp"
#include <kit2d/core/Flags.hpp>
#include <kit2d/core/Kit.hpp>
#include <kit2d/core/Window.hpp>

#include <algorithm>
#include <filesystem>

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
    }

    kit2d::Kit kit(kit2d::Flags::INIT_VIDEO);
    int curW = 1440;
    int curH = 900;
    kit2d::Window window(kit2d::WindowConfig { "CodeBlast IDE", curW, curH, false, false });
    kit2d::Graphics g;
    g.setLogicalSize(curW, curH);

    codeblast::IdeApp app(workspace);
    if (!initialFile.empty()) {
        app.openFile(initialFile);
        app.setMainViewMode(codeblast::MainViewMode::Code);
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
    kitui::TextRenderer::instance().clearCache();
    return 0;
}
