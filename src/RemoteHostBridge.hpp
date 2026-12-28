#pragma once

#include "kitremote/Discovery.hpp"
#include "kitremote/Pairing.hpp"
#include "kitremote/RemoteHost.hpp"
#include "kitstate/ScreenDesc.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace codeblast {

struct RemotePromptAgentInfo {
    std::string agentId;
    std::string displayName;
    std::string badge;
    std::string usageSummary;
    std::string lastResponse;
};

struct RemoteArchChangeItem {
    std::string id;
    std::string title;
    std::string subtitle;
    std::string badge; // "+NEW", "~MOD", "-DEL", "SPLIT!", "OK"
    std::string filePath;
};

struct RemoteIdeStateSnapshot {
    std::string projectName;
    std::string diffSummary;
    std::string selectedAgentId { "ai_antigravity" };
    std::string inspectedFilePath;
    std::vector<std::string> inspectedCodeLines;
    std::vector<RemotePromptAgentInfo> agents;
    std::vector<RemoteArchChangeItem> archItems;
};

// Bridges desktop `IdeApp` to phone companion (`codeblast-mobile`) over `kitremote`
// with SPAKE2 6-digit PIN pairing, ChaCha20-Poly1305 AEAD encryption, and mDNS discovery.
class RemoteHostBridge {
public:
    RemoteHostBridge();
    ~RemoteHostBridge();

    RemoteHostBridge(const RemoteHostBridge&) = delete;
    RemoteHostBridge& operator=(const RemoteHostBridge&) = delete;

    // Starts the KitRemote server. `port = 0` chooses an ephemeral port.
    bool start(const std::string& bindAddress = "0.0.0.0", std::uint16_t port = 0, bool requireEncryption = true);
    void stop();

    bool isRunning() const noexcept;
    std::uint16_t port() const noexcept;
    std::size_t clientCount() const;
    std::string hostId() const;
    std::string pairingPin() const;
    std::string regeneratePairingPin();
    std::string pairingUri(const std::string& advertiseHost = "127.0.0.1") const;

    // Updates the latest IDE snapshot and pushes it to all connected phones.
    void publishSnapshot(RemoteIdeStateSnapshot state);

    // Drains incoming actions sent by connected phone clients for execution on the UI thread.
    std::vector<kitremote::RemoteAction> drainIncomingActions();

private:
    kitstate::ScreenDesc buildScreenDescLocked() const;
    static std::string generateRandomPin();

    mutable std::mutex stateMutex_;
    RemoteIdeStateSnapshot state_;
    std::uint64_t rev_ { 1 };
    std::string pairingPin_;

    mutable std::mutex actionsMutex_;
    std::vector<kitremote::RemoteAction> pendingActions_;

    std::shared_ptr<kitremote::PairingStore> pairingStore_;
    std::unique_ptr<kitremote::RemoteHost> host_;
    kitremote::DesktopMdnsDiscovery mdns_;
};

} // namespace codeblast
