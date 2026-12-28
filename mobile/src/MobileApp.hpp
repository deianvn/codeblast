#pragma once

#include "kitremote/Discovery.hpp"
#include "kitremote/RemoteClient.hpp"
#include "kitstate/ScreenDesc.hpp"
#include "kitui/SmoothScroll.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Types.hpp"
#include "kitui/Widgets.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace codeblast_mobile {

enum class MobileTab : std::uint8_t {
    Prompts = 0,
    ArchDiff,
    CodeReadOnly,
    Connect,
};

// Lightweight phone companion for CodeBlast IDE over KitRemote:
// - Send prompts to Antigravity / Codex / AI Terminal
// - Monitor AI agent usage & remaining credits
// - Inspect Architecture Diffs (+NEW, ~MOD, -DEL)
// - Read-only Code Viewer (no phone editing clutter)
class MobileApp {
public:
    MobileApp();
    ~MobileApp();

    // Pairs using a `kitremote://host:port?id=...&pin=...` URI and connects with AEAD encryption.
    bool pairAndConnectUri(std::string_view pairingUri);
    // Pairs explicitly with host, port, and 6-digit SPAKE2 PIN.
    bool pairAndConnect(const std::string& host, std::uint16_t port, const std::string& pin, const std::string& expectedHostId = "");
    void disconnect();

    bool isConnected() const noexcept { return client_.isConnected(); }
    bool isEncrypted() const noexcept { return client_.isEncrypted(); }

    bool selectAgent(const std::string& agentId);
    bool sendPrompt(const std::string& promptText);
    bool inspectFile(const std::string& filePath);
    bool requestRefreshArch();
    bool requestBuild();

    MobileTab activeTab() const noexcept { return activeTab_; }
    void setActiveTab(MobileTab tab) noexcept { activeTab_ = tab; }
    std::optional<kitstate::ScreenDesc> currentSnapshot() const;
    const std::string& statusMessage() const noexcept { return statusMessage_; }

    void handleFrame(const kit2d::EventFrame& frame, int logicalW, int logicalH);
    void render(kit2d::Graphics& g, int logicalW, int logicalH);

private:
    struct HitRect {
        std::string id;
        kitui::RectF rect {};
    };

    const kitstate::Control* findControl(const kitstate::ScreenDesc& snap, std::string_view id) const noexcept;
    void renderHeader(kit2d::Graphics& g, kitui::RectF bar, const std::optional<kitstate::ScreenDesc>& snap);
    void renderPromptsTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap);
    void renderArchDiffTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap);
    void renderCodeReadOnlyTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap);
    void renderConnectTab(kit2d::Graphics& g, kitui::RectF area);
    void renderBottomNav(kit2d::Graphics& g, kitui::RectF bar);

    kitui::Theme theme_;
    MobileTab activeTab_ { MobileTab::Connect };
    kitremote::RemoteClient client_;
    kitremote::DesktopMdnsDiscovery mdns_;
    std::uint64_t nextReqId_ { 1 };
    std::string clientId_ { "codeblast-phone-1" };
    std::string selectedAgentId_ { "ai_antigravity" };
    std::string statusMessage_ { "Enter Pairing URI or pick a LAN CodeBlast host" };

    mutable std::mutex snapMutex_;
    std::optional<kitstate::ScreenDesc> latestSnap_;
    std::vector<kitremote::DiscoveredHost> discoveredHosts_;

    kitui::TextInputState promptInput_;
    kitui::TextInputState uriInput_;
    kitui::SmoothScroll promptsScrollY_;
    kitui::SmoothScroll archScrollY_;
    kitui::SmoothScroll codeScrollY_;
    float codeFontPx_ { 12.0f };

    // Cached hit rects
    kitui::RectF themeToggleBtnRect_ {};
    kitui::RectF promptInputRect_ {};
    kitui::RectF promptSendBtnRect_ {};
    kitui::RectF archRefreshBtnRect_ {};
    kitui::RectF archBuildBtnRect_ {};
    kitui::RectF codeZoomOutRect_ {};
    kitui::RectF codeZoomInRect_ {};
    kitui::RectF uriInputRect_ {};
    kitui::RectF connectBtnRect_ {};
    kitui::RectF disconnectBtnRect_ {};
    std::vector<HitRect> agentChipRects_;
    std::vector<HitRect> archItemRects_;
    std::vector<HitRect> discoveredHostRects_;
    std::vector<HitRect> bottomNavRects_;
};

} // namespace codeblast_mobile
