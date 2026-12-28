#include "MobileApp.hpp"

#include "kitui/TextRenderer.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace codeblast_mobile {
namespace {

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

kit2d::Color badgeColor(std::string_view badge, const kitui::Theme& theme) noexcept {
    if (badge == "+NEW") return { 74, 222, 128, 255 };
    if (badge == "~MOD") return { 251, 191, 36, 255 };
    if (badge == "-DEL" || badge == "SPLIT" || badge == "CYCLE") return theme.danger;
    return theme.accent;
}

} // namespace

MobileApp::MobileApp()
    : theme_(kitui::Theme::forPreset(kitui::ThemePreset::Dark, kitui::DeviceFormFactor::Phone)) {
    client_.setSnapshotCallback([this](const kitstate::ScreenDesc& desc) {
        std::lock_guard<std::mutex> lock(snapMutex_);
        latestSnap_ = desc;
    });

    mdns_.startBrowsing([this](const kitremote::DiscoveredHost& host) {
        std::lock_guard<std::mutex> lock(snapMutex_);
        for (auto& existing : discoveredHosts_) {
            if (existing.hostId == host.hostId) {
                existing = host;
                return;
            }
        }
        discoveredHosts_.push_back(host);
    });
}

MobileApp::~MobileApp() {
    mdns_.stopBrowsing();
    client_.disconnect();
}

bool MobileApp::pairAndConnectUri(std::string_view pairingUri) {
    const auto ep = kitremote::parsePairingUri(pairingUri);
    if (!ep.has_value()) {
        statusMessage_ = "Invalid kitremote:// pairing URI";
        return false;
    }
    return pairAndConnect(ep->address, ep->port, ep->pin, ep->hostId);
}

bool MobileApp::pairAndConnect(
    const std::string& host,
    std::uint16_t port,
    const std::string& pin,
    const std::string& expectedHostId
) {
    client_.disconnect();
    const auto paired = kitremote::RemoteClient::pair(host, port, pin, clientId_, "CodeBlast Phone", expectedHostId);
    if (!paired.has_value()) {
        statusMessage_ = "SPAKE2 pairing failed (check host/port/PIN)";
        return false;
    }
    if (!client_.connectPaired(host, port, clientId_, *paired)) {
        statusMessage_ = "Failed to establish AEAD session";
        return false;
    }
    if (const auto snap = client_.readState()) {
        std::lock_guard<std::mutex> lock(snapMutex_);
        latestSnap_ = *snap;
    }
    activeTab_ = MobileTab::Prompts;
    statusMessage_ = "Connected (AEAD Encrypted) to " + host + ":" + std::to_string(port);
    return true;
}

void MobileApp::disconnect() {
    client_.disconnect();
    statusMessage_ = "Disconnected";
}

bool MobileApp::selectAgent(const std::string& agentId) {
    selectedAgentId_ = agentId;
    if (!client_.isConnected()) return false;
    kitremote::RemoteAction act;
    act.reqId = nextReqId_++;
    act.kind = "choice";
    act.targetId = "remote/select_agent";
    act.value = agentId;
    return client_.sendAction(act);
}

bool MobileApp::sendPrompt(const std::string& promptText) {
    if (promptText.empty() || !client_.isConnected()) return false;
    kitremote::RemoteAction act;
    act.reqId = nextReqId_++;
    act.kind = "agent:" + selectedAgentId_;
    act.targetId = "remote/send_prompt";
    act.value = promptText;
    const bool ok = client_.sendAction(act);
    if (ok) {
        statusMessage_ = "Prompt sent to " + selectedAgentId_;
        if (const auto snap = client_.readState()) {
            std::lock_guard<std::mutex> lock(snapMutex_);
            latestSnap_ = *snap;
        }
    }
    return ok;
}

bool MobileApp::inspectFile(const std::string& filePath) {
    if (filePath.empty() || !client_.isConnected()) return false;
    kitremote::RemoteAction act;
    act.reqId = nextReqId_++;
    act.kind = "item.activate";
    act.targetId = "remote/arch_changes";
    act.value = filePath;
    const bool ok = client_.sendAction(act);
    if (ok) {
        activeTab_ = MobileTab::CodeReadOnly;
        codeScrollY_.jumpTo(0.0f);
        if (const auto snap = client_.readState()) {
            std::lock_guard<std::mutex> lock(snapMutex_);
            latestSnap_ = *snap;
        }
    }
    return ok;
}

bool MobileApp::requestRefreshArch() {
    if (!client_.isConnected()) return false;
    kitremote::RemoteAction act;
    act.reqId = nextReqId_++;
    act.kind = "trigger";
    act.targetId = "remote/refresh_arch";
    const bool ok = client_.sendAction(act);
    if (ok) {
        statusMessage_ = "Refreshed architecture diff";
        if (const auto snap = client_.readState()) {
            std::lock_guard<std::mutex> lock(snapMutex_);
            latestSnap_ = *snap;
        }
    }
    return ok;
}

bool MobileApp::requestBuild() {
    if (!client_.isConnected()) return false;
    kitremote::RemoteAction act;
    act.reqId = nextReqId_++;
    act.kind = "trigger";
    act.targetId = "remote/build";
    const bool ok = client_.sendAction(act);
    if (ok) statusMessage_ = "Build triggered on desktop IDE";
    return ok;
}

std::optional<kitstate::ScreenDesc> MobileApp::currentSnapshot() const {
    std::lock_guard<std::mutex> lock(snapMutex_);
    return latestSnap_;
}

const kitstate::Control* MobileApp::findControl(const kitstate::ScreenDesc& snap, std::string_view id) const noexcept {
    for (const auto& c : snap.controls) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

void MobileApp::handleFrame(const kit2d::EventFrame& frame, int logicalW, int logicalH) {
    (void)logicalW;
    (void)logicalH;
    promptsScrollY_.step(4000.0f);
    archScrollY_.step(4000.0f);
    codeScrollY_.step(8000.0f);

    // Keyboard input for active text fields
    for (const auto& ev : frame.controls) {
        if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
            if (!k->pressed) continue;
            if (activeTab_ == MobileTab::Prompts && promptInput_.isEditing()) {
                if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                    const std::string p = promptInput_.text();
                    promptInput_.beginEditing("prompt", "");
                    sendPrompt(p);
                    return;
                }
                if (k->key == kit2d::Key::Backspace) { promptInput_.backspace(); return; }
                if (k->text >= 32 && k->text <= 126) { promptInput_.insertChar(k->text); return; }
            }
            if (activeTab_ == MobileTab::Connect && uriInput_.isEditing()) {
                if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                    pairAndConnectUri(uriInput_.text());
                    return;
                }
                if (k->key == kit2d::Key::Backspace) { uriInput_.backspace(); return; }
                if (k->text >= 32 && k->text <= 126) { uriInput_.insertChar(k->text); return; }
            }
        }
    }

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;

        if (ptr->scrollY != 0 || std::fabs(ptr->scrollDeltaY) > 1e-4f) {
            if (activeTab_ == MobileTab::Prompts) promptsScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 20.0f);
            else if (activeTab_ == MobileTab::ArchDiff) archScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 22.0f);
            else if (activeTab_ == MobileTab::CodeReadOnly) codeScrollY_.addWheelDelta(ptr->scrollDeltaY, ptr->scrollY, 22.0f);
            continue;
        }

        if (!ptr->leftClick) continue;

        if (themeToggleBtnRect_.contains(ptr->x, ptr->y)) {
            const auto nextPreset = theme_.isLight ? kitui::ThemePreset::Dark : kitui::ThemePreset::Light;
            theme_ = kitui::Theme::forPreset(nextPreset, kitui::DeviceFormFactor::Phone);
            return;
        }

        for (const auto& nav : bottomNavRects_) {
            if (nav.rect.contains(ptr->x, ptr->y)) {
                if (nav.id == "nav/prompts") activeTab_ = MobileTab::Prompts;
                else if (nav.id == "nav/arch") activeTab_ = MobileTab::ArchDiff;
                else if (nav.id == "nav/code") activeTab_ = MobileTab::CodeReadOnly;
                else if (nav.id == "nav/connect") activeTab_ = MobileTab::Connect;
                return;
            }
        }

        if (activeTab_ == MobileTab::Prompts) {
            for (const auto& chip : agentChipRects_) {
                if (chip.rect.contains(ptr->x, ptr->y)) {
                    selectAgent(chip.id);
                    return;
                }
            }
            if (promptInputRect_.contains(ptr->x, ptr->y)) {
                promptInput_.beginEditing("prompt", promptInput_.text());
                return;
            }
            if (promptSendBtnRect_.contains(ptr->x, ptr->y)) {
                const std::string p = promptInput_.text();
                promptInput_.beginEditing("prompt", "");
                sendPrompt(p);
                return;
            }
        } else if (activeTab_ == MobileTab::ArchDiff) {
            if (archRefreshBtnRect_.contains(ptr->x, ptr->y)) { requestRefreshArch(); return; }
            if (archBuildBtnRect_.contains(ptr->x, ptr->y)) { requestBuild(); return; }
            for (const auto& item : archItemRects_) {
                if (item.rect.contains(ptr->x, ptr->y)) {
                    inspectFile(item.id);
                    return;
                }
            }
        } else if (activeTab_ == MobileTab::CodeReadOnly) {
            if (codeZoomOutRect_.contains(ptr->x, ptr->y)) {
                codeFontPx_ = std::max(9.0f, codeFontPx_ - 1.0f);
                return;
            }
            if (codeZoomInRect_.contains(ptr->x, ptr->y)) {
                codeFontPx_ = std::min(22.0f, codeFontPx_ + 1.0f);
                return;
            }
        } else if (activeTab_ == MobileTab::Connect) {
            if (uriInputRect_.contains(ptr->x, ptr->y)) {
                uriInput_.beginEditing("uri", uriInput_.text());
                return;
            }
            if (connectBtnRect_.contains(ptr->x, ptr->y)) {
                pairAndConnectUri(uriInput_.text());
                return;
            }
            if (disconnectBtnRect_.contains(ptr->x, ptr->y)) {
                disconnect();
                return;
            }
            for (const auto& dh : discoveredHostRects_) {
                if (dh.rect.contains(ptr->x, ptr->y)) {
                    uriInput_.beginEditing("uri", dh.id);
                    statusMessage_ = "Selected LAN host — enter 6-digit PIN & tap Pair";
                    return;
                }
            }
        }
    }
}

void MobileApp::renderHeader(kit2d::Graphics& g, kitui::RectF bar, const std::optional<kitstate::ScreenDesc>& snap) {
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(bar));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(bar));

    const std::string title = snap.has_value() ? snap->screen : "CodeBlast Mobile";
    const std::string sub = snap.has_value() ? snap->status : statusMessage_;
    kitui::draw::drawTextFitted(g, title, static_cast<int>(bar.x) + 12, static_cast<int>(bar.y) + 8, static_cast<int>(bar.w) - 130, 2, theme_.textPrimary);
    kitui::draw::drawTextFitted(g, sub, static_cast<int>(bar.x) + 12, static_cast<int>(bar.y) + 30, static_cast<int>(bar.w) - 130, 1, theme_.textSecondary);

    const std::string badge = isConnected() ? (isEncrypted() ? "AEAD" : "LIVE") : "OFFLINE";
    const kit2d::Color bcol = isConnected() ? kit2d::Color { 74, 222, 128, 255 } : theme_.textDisabled;
    kitui::draw::drawTextFitted(g, badge, static_cast<int>(bar.right()) - 116, static_cast<int>(bar.y) + 16, 52, 1, bcol);

    themeToggleBtnRect_ = { bar.right() - 62.0f, bar.y + 10.0f, 52.0f, 30.0f };
    kitui::draw::drawButton(g, theme_, themeToggleBtnRect_, theme_.isLight ? "Dark" : "Light", kitui::ButtonVariant::Secondary, false, true);
}

void MobileApp::renderPromptsTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap) {
    agentChipRects_.clear();
    const float pad = 12.0f;
    float y = area.y + pad;

    // Target agent selector chips
    kitui::draw::drawTextFitted(g, "Target AI Agent:", static_cast<int>(area.x + pad), static_cast<int>(y), 200, 1, theme_.accent);
    y += 20.0f;

    std::vector<std::pair<std::string, std::string>> agents;
    if (snap.has_value()) {
        if (const auto* sel = findControl(*snap, "remote/select_agent")) {
            for (const auto& opt : sel->options) {
                const auto p1 = opt.find('|');
                const auto p2 = (p1 == std::string::npos) ? std::string::npos : opt.find('|', p1 + 1);
                if (p1 != std::string::npos) {
                    const std::string id = opt.substr(0, p1);
                    const std::string name = (p2 == std::string::npos) ? opt.substr(p1 + 1) : opt.substr(p1 + 1, p2 - p1 - 1);
                    agents.emplace_back(id, name);
                }
            }
        }
    }
    if (agents.empty()) {
        agents = { { "ai_antigravity", "Antigravity" }, { "ai_codex", "Codex" }, { "terminal", "Terminal" } };
    }

    float cx = area.x + pad;
    const float chipW = std::min(126.0f, (area.w - pad * 2.0f - 12.0f) / static_cast<float>(agents.size()));
    for (const auto& [aid, aname] : agents) {
        const kitui::RectF r { cx, y, chipW, 32.0f };
        agentChipRects_.push_back({ aid, r });
        kitui::draw::drawButton(g, theme_, r, aname,
            aid == selectedAgentId_ ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, false, true);
        cx += chipW + 6.0f;
    }
    y += 42.0f;

    // Agent Usage & Latest Response cards
    const float composerH = 50.0f;
    const kitui::RectF listArea { area.x, y, area.w, std::max(60.0f, area.bottom() - composerH - y) };
    const kit2d::Rect clip = kitui::draw::toIntRect(listArea);
    g.setClipRect(&clip);

    float cy = listArea.y - promptsScrollY_.offset();
    if (snap.has_value()) {
        for (const auto& it : snap->items) {
            if (it.id.rfind("agent:", 0) != 0) continue;
            const kitui::RectF card { area.x + pad, cy, area.w - pad * 2.0f, 84.0f };
            if (card.bottom() >= listArea.y && card.y <= listArea.bottom()) {
                setColor(g, it.selected ? theme_.surfaceSelected : theme_.surfaceElevated);
                g.fillRect(kitui::draw::toIntRect(card));
                setColor(g, it.selected ? theme_.focusRing : theme_.border);
                g.drawRect(kitui::draw::toIntRect(card));

                kitui::draw::drawTextFitted(g, "[" + it.badge + "] " + it.label,
                    static_cast<int>(card.x) + 10, static_cast<int>(card.y) + 8, static_cast<int>(card.w) - 20, 1, theme_.accent);
                kitui::draw::drawTextFitted(g, it.sublabel,
                    static_cast<int>(card.x) + 10, static_cast<int>(card.y) + 32, static_cast<int>(card.w) - 20, 1, theme_.textPrimary);
            }
            cy += 92.0f;
        }
    } else {
        kitui::draw::drawTextFitted(g, "Connect to CodeBlast IDE to view AI usage & send prompts.",
            static_cast<int>(area.x + pad), static_cast<int>(listArea.y) + 16, static_cast<int>(area.w - pad * 2.0f), 1, theme_.textSecondary);
    }
    g.setClipRect(nullptr);

    // Bottom prompt composer
    const kitui::RectF comp { area.x, area.bottom() - composerH, area.w, composerH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(comp));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(comp));

    promptSendBtnRect_ = { comp.right() - 78.0f, comp.y + 8.0f, 68.0f, 34.0f };
    promptInputRect_ = { comp.x + 10.0f, comp.y + 8.0f, std::max(80.0f, promptSendBtnRect_.x - comp.x - 16.0f), 34.0f };
    kitui::draw::drawTextField(g, theme_, promptInputRect_, "", promptInput_.text(), "Type prompt for desktop IDE...",
        promptInput_.isEditing(), promptInput_.isEditing(), true);
    kitui::draw::drawButton(g, theme_, promptSendBtnRect_, "Send", kitui::ButtonVariant::Primary, false, isConnected());
}

void MobileApp::renderArchDiffTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap) {
    archItemRects_.clear();
    const float pad = 12.0f;

    // Action strip (Refresh Diff / Run Build)
    archRefreshBtnRect_ = { area.x + pad, area.y + 10.0f, 134.0f, 32.0f };
    archBuildBtnRect_ = { archRefreshBtnRect_.right() + 10.0f, area.y + 10.0f, 112.0f, 32.0f };
    kitui::draw::drawButton(g, theme_, archRefreshBtnRect_, "Refresh Diff", kitui::ButtonVariant::Primary, false, isConnected());
    kitui::draw::drawButton(g, theme_, archBuildBtnRect_, "Run Build", kitui::ButtonVariant::Secondary, false, isConnected());

    const kitui::RectF listArea { area.x, area.y + 52.0f, area.w, std::max(60.0f, area.h - 52.0f) };
    const kit2d::Rect clip = kitui::draw::toIntRect(listArea);
    g.setClipRect(&clip);

    float y = listArea.y - archScrollY_.offset();
    if (snap.has_value()) {
        for (const auto& it : snap->items) {
            if (it.id.rfind("arch:", 0) != 0) continue;
            const std::string targetPath = it.id.substr(5);
            const kitui::RectF row { area.x + pad, y, area.w - pad * 2.0f, 56.0f };
            archItemRects_.push_back({ targetPath, row });
            if (row.bottom() >= listArea.y && row.y <= listArea.bottom()) {
                setColor(g, it.selected ? theme_.surfaceSelected : theme_.surfaceElevated);
                g.fillRect(kitui::draw::toIntRect(row));
                const kit2d::Color bc = badgeColor(it.badge, theme_);
                setColor(g, bc);
                g.drawRect(kitui::draw::toIntRect(row));

                setColor(g, theme_.badgeBg);
                g.fillRect(kitui::draw::toIntRect({ row.x + 8.0f, row.y + 10.0f, 44.0f, 18.0f }));
                kitui::draw::drawTextFitted(g, it.badge, static_cast<int>(row.x) + 12, static_cast<int>(row.y) + 13, 38, 1, bc);
                kitui::draw::drawTextFitted(g, it.label, static_cast<int>(row.x) + 60, static_cast<int>(row.y) + 10, static_cast<int>(row.w) - 70, 1, theme_.textPrimary);
                kitui::draw::drawTextFitted(g, it.sublabel + "  •  Tap to inspect code >",
                    static_cast<int>(row.x) + 60, static_cast<int>(row.y) + 32, static_cast<int>(row.w) - 70, 1, theme_.textSecondary);
            }
            y += 64.0f;
        }
    } else {
        kitui::draw::drawTextFitted(g, "Connect to CodeBlast IDE to see live Architecture Diffs.",
            static_cast<int>(area.x + pad), static_cast<int>(listArea.y) + 16, static_cast<int>(area.w - pad * 2.0f), 1, theme_.textSecondary);
    }
    g.setClipRect(nullptr);
}

void MobileApp::renderCodeReadOnlyTab(kit2d::Graphics& g, kitui::RectF area, const std::optional<kitstate::ScreenDesc>& snap) {
    const float hdrH = 38.0f;
    const kitui::RectF hdr { area.x, area.y, area.w, hdrH };
    setColor(g, theme_.surface);
    g.fillRect(kitui::draw::toIntRect(hdr));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(hdr));

    std::string fileLabel = "Read-Only Code Viewer";
    if (snap.has_value()) {
        if (const auto* f = findControl(*snap, "remote/inspected_file")) {
            if (const auto* s = std::get_if<std::string>(&f->value); s && !s->empty()) {
                fileLabel = *s;
            }
        }
    }

    codeZoomInRect_ = { hdr.right() - 44.0f, hdr.y + 5.0f, 36.0f, 28.0f };
    codeZoomOutRect_ = { codeZoomInRect_.x - 42.0f, hdr.y + 5.0f, 36.0f, 28.0f };
    kitui::draw::drawTextFitted(g, fileLabel, static_cast<int>(hdr.x) + 10, static_cast<int>(hdr.y) + 11,
        static_cast<int>(codeZoomOutRect_.x - hdr.x) - 16, 1, theme_.accent);
    kitui::draw::drawButton(g, theme_, codeZoomOutRect_, "A-", kitui::ButtonVariant::Secondary, false, true);
    kitui::draw::drawButton(g, theme_, codeZoomInRect_, "A+", kitui::ButtonVariant::Secondary, false, true);

    const kitui::RectF codeArea { area.x, hdr.bottom(), area.w, std::max(60.0f, area.h - hdrH) };
    setColor(g, theme_.background);
    g.fillRect(kitui::draw::toIntRect(codeArea));

    const kit2d::Rect clip = kitui::draw::toIntRect(codeArea);
    g.setClipRect(&clip);

    auto& tr = kitui::TextRenderer::instance();
    const float lh = std::max(14.0f, tr.lineHeight(codeFontPx_) + 3.0f);
    bool renderedAnyCode = false;
    if (snap.has_value()) {
        float y = codeArea.y + 6.0f - codeScrollY_.offset();
        for (const auto& ln : snap->items) {
            if (ln.id.rfind("code:", 0) != 0) continue;
            renderedAnyCode = true;
            if (y + lh >= codeArea.y && y <= codeArea.bottom()) {
                tr.drawTextFitted(g, ln.badge, codeArea.x + 8.0f, y, 36.0f, codeFontPx_, theme_.textDisabled);
                tr.drawTextFitted(g, ln.label, codeArea.x + 48.0f, y, codeArea.w - 56.0f, codeFontPx_, theme_.textPrimary);
            }
            y += lh;
        }
    }
    if (!renderedAnyCode) {
        kitui::draw::drawTextFitted(g, "Tap any component in Arch Diff to inspect its source read-only.",
            static_cast<int>(codeArea.x) + 14, static_cast<int>(codeArea.y) + 18, static_cast<int>(codeArea.w) - 28, 1, theme_.textSecondary);
    }
    g.setClipRect(nullptr);
}

void MobileApp::renderConnectTab(kit2d::Graphics& g, kitui::RectF area) {
    discoveredHostRects_.clear();
    const float pad = 14.0f;
    float y = area.y + pad;

    kitui::draw::drawTextFitted(g, "Pair with Desktop CodeBlast IDE",
        static_cast<int>(area.x + pad), static_cast<int>(y), static_cast<int>(area.w - pad * 2.0f), 2, theme_.textPrimary);
    y += 28.0f;

    uriInputRect_ = { area.x + pad, y, area.w - pad * 2.0f, 40.0f };
    kitui::draw::drawTextField(g, theme_, uriInputRect_, "Pairing URI", uriInput_.text(),
        "kitremote://192.168.1.10:PORT?id=...&pin=123456", uriInput_.isEditing(), uriInput_.isEditing(), true);
    y = uriInputRect_.bottom() + 12.0f;

    connectBtnRect_ = { area.x + pad, y, 160.0f, 36.0f };
    disconnectBtnRect_ = { connectBtnRect_.right() + 10.0f, y, 118.0f, 36.0f };
    kitui::draw::drawButton(g, theme_, connectBtnRect_, "Pair & Connect", kitui::ButtonVariant::Primary, false, true);
    kitui::draw::drawButton(g, theme_, disconnectBtnRect_, "Disconnect", kitui::ButtonVariant::Secondary, false, isConnected());
    y += 50.0f;

    kitui::draw::drawTextFitted(g, "Discovered LAN Hosts (mDNS):",
        static_cast<int>(area.x + pad), static_cast<int>(y), static_cast<int>(area.w - pad * 2.0f), 1, theme_.accent);
    y += 22.0f;

    std::vector<kitremote::DiscoveredHost> hosts;
    {
        std::lock_guard<std::mutex> lock(snapMutex_);
        hosts = discoveredHosts_;
    }
    if (hosts.empty()) {
        kitui::draw::drawTextFitted(g, "Scanning LAN for _kitremote._tcp.local hosts...",
            static_cast<int>(area.x + pad), static_cast<int>(y), static_cast<int>(area.w - pad * 2.0f), 1, theme_.textSecondary);
    } else {
        for (const auto& h : hosts) {
            const kitui::RectF r { area.x + pad, y, area.w - pad * 2.0f, 48.0f };
            kitremote::PairingEndpoint ep { h.address, h.port, h.hostId, "", h.name };
            discoveredHostRects_.push_back({ kitremote::encodePairingUri(ep), r });
            setColor(g, theme_.surfaceElevated);
            g.fillRect(kitui::draw::toIntRect(r));
            setColor(g, theme_.border);
            g.drawRect(kitui::draw::toIntRect(r));
            kitui::draw::drawTextFitted(g, h.name + "  (" + h.address + ":" + std::to_string(h.port) + ")",
                static_cast<int>(r.x) + 10, static_cast<int>(r.y) + 15, static_cast<int>(r.w) - 20, 1, theme_.textPrimary);
            y += 56.0f;
        }
    }
}

void MobileApp::renderBottomNav(kit2d::Graphics& g, kitui::RectF bar) {
    bottomNavRects_.clear();
    setColor(g, theme_.surfaceElevated);
    g.fillRect(kitui::draw::toIntRect(bar));
    setColor(g, theme_.border);
    g.drawRect(kitui::draw::toIntRect(bar));

    struct NavDef { MobileTab tab; const char* id; const char* label; };
    static constexpr NavDef kNav[] = {
        { MobileTab::Prompts,      "nav/prompts", "Prompts" },
        { MobileTab::ArchDiff,     "nav/arch",    "Arch Diff" },
        { MobileTab::CodeReadOnly, "nav/code",    "Code" },
        { MobileTab::Connect,      "nav/connect", "Connect" },
    };
    const float w = bar.w / 4.0f;
    for (int i = 0; i < 4; ++i) {
        const kitui::RectF r { bar.x + static_cast<float>(i) * w + 4.0f, bar.y + 6.0f, w - 8.0f, bar.h - 12.0f };
        bottomNavRects_.push_back({ kNav[i].id, r });
        kitui::draw::drawButton(g, theme_, r, kNav[i].label,
            activeTab_ == kNav[i].tab ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, false, true);
    }
}

void MobileApp::render(kit2d::Graphics& g, int logicalW, int logicalH) {
    const kitui::RectF full { 0.0f, 0.0f, static_cast<float>(logicalW), static_cast<float>(logicalH) };
    setColor(g, theme_.background);
    g.fillRect(kitui::draw::toIntRect(full));

    const float hdrH = 54.0f;
    const float navH = 54.0f;
    const kitui::RectF hdr { 0.0f, 0.0f, full.w, hdrH };
    const kitui::RectF content { 0.0f, hdrH, full.w, std::max(0.0f, full.h - hdrH - navH) };
    const kitui::RectF nav { 0.0f, full.h - navH, full.w, navH };

    const auto snap = currentSnapshot();
    renderHeader(g, hdr, snap);
    switch (activeTab_) {
    case MobileTab::Prompts:      renderPromptsTab(g, content, snap); break;
    case MobileTab::ArchDiff:     renderArchDiffTab(g, content, snap); break;
    case MobileTab::CodeReadOnly: renderCodeReadOnlyTab(g, content, snap); break;
    case MobileTab::Connect:      renderConnectTab(g, content); break;
    }
    renderBottomNav(g, nav);
}

} // namespace codeblast_mobile
