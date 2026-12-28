#include "MobileApp.hpp"

#include "kitremote/Discovery.hpp"
#include "kitremote/Pairing.hpp"
#include "kitremote/RemoteHost.hpp"
#include "kitstate/ScreenDesc.hpp"

#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

#define REQUIRE(cond)                                                                      \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";  \
            std::exit(1);                                                                  \
        }                                                                                  \
    } while (0)

int main() {
    std::mutex mtx;
    std::vector<kitremote::RemoteAction> receivedActions;
    std::uint64_t rev = 1;

    auto makeSnap = [&]() {
        kitstate::ScreenDesc desc;
        desc.rev = rev;
        desc.screen = "demo_project";
        desc.status = "+1 new  ~2 mod  -1 del";

        desc.controls.push_back(kitstate::Control::radioGroup(
            "remote/select_agent", "Target AI Agent",
            { "ai_antigravity|Antigravity|AGY: 740 credits (74% left)", "ai_codex|Codex|CDX: 2 reqs" },
            "ai_antigravity"
        ));
        desc.controls.push_back(kitstate::Control::text("remote/inspected_file", "Inspected File", "src/NewOAuth.hpp", false));

        desc.items.push_back({ "agent:ai_antigravity", "Antigravity (740 credits left)", "Ready", "AGY", true });
        desc.items.push_back({ "arch:src/NewOAuth.hpp", "NewOAuth", "3 fns  •  42L", "+NEW", false });
        desc.items.push_back({ "arch:src/OldAuth.hpp", "OldAuth", "2 fns  •  30L", "-DEL", false });
        desc.items.push_back({ "code:1", "class NewOAuth { public: void authorize(); };", "", "1", false });
        desc.total = static_cast<std::uint32_t>(desc.items.size());
        return desc;
    };

    kitremote::RemoteHost host(
        [&]() {
            std::lock_guard<std::mutex> lock(mtx);
            return makeSnap();
        },
        [&](const kitremote::RemoteAction& act) {
            std::lock_guard<std::mutex> lock(mtx);
            receivedActions.push_back(act);
            ++rev;
        }
    );

    kitremote::RemoteHost::SecurityConfig sec;
    sec.requireEncryption = true;
    sec.hostName = "CodeBlast Desktop";
    sec.pairingPin = "482913";
    sec.pairingStore = std::make_shared<kitremote::PairingStore>();
    host.setSecurityConfig(std::move(sec));
    REQUIRE(host.start("127.0.0.1", 0));

    kitremote::PairingEndpoint ep { "127.0.0.1", host.port(), host.hostId(), "482913", "CodeBlast Desktop" };
    const std::string uri = kitremote::encodePairingUri(ep);

    codeblast_mobile::MobileApp mobile;
    REQUIRE(mobile.pairAndConnectUri(uri));
    REQUIRE(mobile.isConnected());
    REQUIRE(mobile.isEncrypted());

    const auto snap = mobile.currentSnapshot();
    REQUIRE(snap.has_value());
    REQUIRE(snap->screen == "demo_project");

    REQUIRE(mobile.selectAgent("ai_codex"));
    REQUIRE(mobile.sendPrompt("Explain the OAuth diff"));
    REQUIRE(mobile.inspectFile("src/NewOAuth.hpp"));
    REQUIRE(mobile.activeTab() == codeblast_mobile::MobileTab::CodeReadOnly);

    {
        std::lock_guard<std::mutex> lock(mtx);
        REQUIRE(receivedActions.size() == 3);
        REQUIRE(receivedActions[1].targetId == "remote/send_prompt");
        REQUIRE(receivedActions[1].kind == "agent:ai_codex");
        REQUIRE(std::get<std::string>(receivedActions[1].value) == "Explain the OAuth diff");
        REQUIRE(receivedActions[2].targetId == "remote/arch_changes");
        REQUIRE(std::get<std::string>(receivedActions[2].value) == "src/NewOAuth.hpp");
    }

    mobile.disconnect();
    host.stop();
    std::cout << "codeblast_mobile_tests: ALL PASSED\n";
    return 0;
}
