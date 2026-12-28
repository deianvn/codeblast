#include "MobileApp.hpp"

#include "kitui/TextRenderer.hpp"
#include <kit2d/core/Flags.hpp>
#include <kit2d/core/Kit.hpp>
#include <kit2d/core/Window.hpp>

#include <algorithm>

int main(int argc, char** argv) {
    kit2d::Kit kit(kit2d::Flags::INIT_VIDEO);
    int curW = 430;
    int curH = 840;
    kit2d::Window window(kit2d::WindowConfig { "CodeBlast Mobile", curW, curH, false, false });
    kit2d::Graphics g;
    g.setLogicalSize(curW, curH);

    codeblast_mobile::MobileApp mobile;
    if (argc > 1 && argv[1] && argv[1][0] != '\0') {
        mobile.pairAndConnectUri(argv[1]);
    }

    while (true) {
        const auto frame = window.pollEvents();
        if (frame.quitRequested) break;

        const auto bounds = window.getBounds();
        const int w = std::max(320, bounds.width);
        const int h = std::max(480, bounds.height);
        if (w != curW || h != curH) {
            curW = w;
            curH = h;
            g.setLogicalSize(curW, curH);
        }

        mobile.handleFrame(frame, curW, curH);
        g.clear();
        mobile.render(g, curW, curH);
        g.present();
    }

    kitui::TextRenderer::instance().clearCache();
    return 0;
}
