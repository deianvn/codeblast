#include "RemoteHostBridge.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <random>
#include <sstream>

namespace codeblast {

RemoteHostBridge::RemoteHostBridge()
    : pairingPin_(generateRandomPin()),
      pairingStore_(std::make_shared<kitremote::PairingStore>()) {
    host_ = std::make_unique<kitremote::RemoteHost>(
        [this]() {
            std::lock_guard<std::mutex> lock(stateMutex_);
            return buildScreenDescLocked();
        },
        [this](const kitremote::RemoteAction& action) {
            std::lock_guard<std::mutex> lock(actionsMutex_);
            pendingActions_.push_back(action);
        }
    );
}

RemoteHostBridge::~RemoteHostBridge() {
    stop();
}

std::string RemoteHostBridge::generateRandomPin() {
    std::random_device rd;
    std::uniform_int_distribution<int> dist(0, 999999);
    std::ostringstream oss;
    oss << std::setw(6) << std::setfill('0') << dist(rd);
    return oss.str();
}

bool RemoteHostBridge::start(const std::string& bindAddress, std::uint16_t port, bool requireEncryption) {
    if (host_->isRunning()) return true;

    kitremote::RemoteHost::SecurityConfig sec;
    sec.requireEncryption = requireEncryption;
    sec.hostName = "CodeBlast IDE";
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        sec.pairingPin = pairingPin_;
    }
    sec.pairingStore = pairingStore_;
    host_->setSecurityConfig(std::move(sec));

    if (!host_->start(bindAddress, port)) {
        return false;
    }

    // Best-effort LAN mDNS advertisement (non-fatal if multicast is blocked in sandbox/CI)
    kitremote::DiscoveredHost adv;
    adv.hostId = host_->hostId();
    adv.name = "CodeBlast IDE";
    adv.address = (bindAddress == "0.0.0.0") ? "127.0.0.1" : bindAddress;
    adv.port = host_->port();
    mdns_.startAdvertising(adv);
    return true;
}

void RemoteHostBridge::stop() {
    mdns_.stopAdvertising();
    if (host_) host_->stop();
}

bool RemoteHostBridge::isRunning() const noexcept {
    return host_ && host_->isRunning();
}

std::uint16_t RemoteHostBridge::port() const noexcept {
    return host_ ? host_->port() : 0;
}

std::size_t RemoteHostBridge::clientCount() const {
    return host_ ? host_->clientCount() : 0;
}

std::string RemoteHostBridge::hostId() const {
    return host_ ? host_->hostId() : "";
}

std::string RemoteHostBridge::pairingPin() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return pairingPin_;
}

std::string RemoteHostBridge::regeneratePairingPin() {
    std::string pin = generateRandomPin();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        pairingPin_ = pin;
    }
    if (host_) host_->setPairingPin(pin);
    return pin;
}

std::string RemoteHostBridge::pairingUri(const std::string& advertiseHost) const {
    kitremote::PairingEndpoint ep;
    ep.address = advertiseHost;
    ep.port = port();
    ep.hostId = hostId();
    ep.pin = pairingPin();
    ep.name = "CodeBlast IDE";
    return kitremote::encodePairingUri(ep);
}

void RemoteHostBridge::publishSnapshot(RemoteIdeStateSnapshot state) {
    kitstate::ScreenDesc desc;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_ = std::move(state);
        ++rev_;
        desc = buildScreenDescLocked();
    }
    if (host_ && host_->isRunning()) {
        host_->notifyChanged(desc);
    }
}

std::vector<kitremote::RemoteAction> RemoteHostBridge::drainIncomingActions() {
    std::lock_guard<std::mutex> lock(actionsMutex_);
    std::vector<kitremote::RemoteAction> out;
    out.swap(pendingActions_);
    return out;
}

kitstate::ScreenDesc RemoteHostBridge::buildScreenDescLocked() const {
    kitstate::ScreenDesc desc;
    desc.rev = rev_;
    desc.screen = state_.projectName.empty() ? "CodeBlast IDE" : state_.projectName;
    desc.status = state_.diffSummary.empty() ? "Ready" : state_.diffSummary;

    // 1. Target AI Agent selector
    std::vector<std::string> agentOpts;
    for (const auto& a : state_.agents) {
        agentOpts.push_back(a.agentId + "|" + a.displayName + "|" + a.usageSummary);
    }
    agentOpts.push_back("terminal|Terminal|Interactive shell");
    desc.controls.push_back(kitstate::Control::radioGroup(
        "remote/select_agent", "Target AI Agent", std::move(agentOpts), state_.selectedAgentId));

    // 2. Prompt input & inspected file path metadata
    desc.controls.push_back(kitstate::Control::text("remote/send_prompt", "Send Prompt to IDE", ""));
    desc.controls.push_back(kitstate::Control::text(
        "remote/inspected_file", "Inspected File", state_.inspectedFilePath, false));

    // 3. Quick Actions
    desc.controls.push_back(kitstate::Control::trigger("remote/refresh_arch", "Refresh Arch Diff"));
    desc.controls.push_back(kitstate::Control::trigger("remote/build", "Run Build"));

    // 4. Unified items list partitioned by stable domain prefix:
    //    "agent:<id>", "arch:<filePathOrId>", "code:<1basedLine>"
    for (const auto& a : state_.agents) {
        desc.items.push_back({
            "agent:" + a.agentId,
            a.displayName + "  (" + a.usageSummary + ")",
            a.lastResponse.empty() ? "Ready for prompts" : a.lastResponse,
            a.badge,
            a.agentId == state_.selectedAgentId
        });
    }

    for (const auto& item : state_.archItems) {
        const std::string key = item.filePath.empty() ? item.id : item.filePath;
        desc.items.push_back({
            "arch:" + key,
            item.title,
            item.subtitle,
            item.badge,
            !state_.inspectedFilePath.empty() && item.filePath == state_.inspectedFilePath
        });
    }

    const std::size_t maxLines = std::min<std::size_t>(250, state_.inspectedCodeLines.size());
    for (std::size_t i = 0; i < maxLines; ++i) {
        desc.items.push_back({
            "code:" + std::to_string(i + 1),
            state_.inspectedCodeLines[i],
            "",
            std::to_string(i + 1),
            false
        });
    }
    desc.total = static_cast<std::uint32_t>(desc.items.size());

    return desc;
}

} // namespace codeblast
