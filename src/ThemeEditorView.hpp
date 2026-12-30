#pragma once

#include "kitui/TextInputState.hpp"
#include "kitui/Theme.hpp"
#include "kitui/Types.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace codeblast {

// Serializable custom theme document supporting IDE chrome colors, Dark/Light mode,
// and per-language syntax highlighting palettes.
struct CustomThemeDocument {
    std::string name { "My Theme" };
    bool isLight { false };
    kitui::Theme ideTheme { kitui::Theme::forPreset(kitui::ThemePreset::Carbon) };
    std::map<std::string, kitui::SyntaxPalette> languagePalettes;

    static CustomThemeDocument fromPreset(kitui::ThemePreset preset, std::string customName = {});
    static std::filesystem::path defaultThemesDir();
    static std::vector<std::filesystem::path> listSavedThemeFiles(const std::filesystem::path& dir = defaultThemesDir());

    const kitui::SyntaxPalette& paletteForLanguage(const std::string& langId) const noexcept;
    kitui::SyntaxPalette& ensureLanguagePalette(const std::string& langId);

    bool saveToFile(const std::filesystem::path& path) const;
    static std::optional<CustomThemeDocument> loadFromFile(const std::filesystem::path& path);
};

// Interactive visual Theme Editor with:
// - Stylized clickable IDE mock for IDE chrome colors
// - Per-language tabs (+ Add Language) and interactive clickable code snippet
// - Mouse-over highlighting & click-to-select for every element
// - Live RGB + Brightness sliders and .cbtheme Save/Load
class ThemeEditorView {
public:
    using ApplyCallback = std::function<void(const CustomThemeDocument&)>;

    ThemeEditorView();

    void setDocument(const CustomThemeDocument& doc);
    const CustomThemeDocument& document() const noexcept { return doc_; }
    void setOnApply(ApplyCallback cb) { onApply_ = std::move(cb); }

    bool handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame, bool hasFocus);
    void render(kit2d::Graphics& g, const kitui::Theme& hostTheme, kitui::RectF viewport);

private:
    enum class TargetScope : std::uint8_t { Ide = 0, Syntax };

    struct HitSlot {
        TargetScope scope { TargetScope::Ide };
        std::string slotId;
        std::string label;
        kitui::RectF rect {};
    };

    struct PopupEntry {
        std::string id;
        std::string label;
        kitui::RectF rect {};
    };

    kit2d::Color* resolveSelectedColor() noexcept;
    const kit2d::Color* resolveSelectedColor() const noexcept;
    kit2d::Color* resolveColor(TargetScope scope, const std::string& slotId) noexcept;
    const kit2d::Color* resolveColor(TargetScope scope, const std::string& slotId) const noexcept;

    void notifyLiveChange();
    void saveCurrentTheme();
    void refreshLoadMenuEntries();

    CustomThemeDocument doc_;
    ApplyCallback onApply_;

    // Selection & hover state
    TargetScope selectedScope_ { TargetScope::Syntax };
    std::string selectedSlotId_ { "keyword" };
    std::string selectedLabel_ { "Keyword" };
    TargetScope hoveredScope_ { TargetScope::Syntax };
    std::string hoveredSlotId_;
    std::string hoveredLabel_;

    std::string activeLanguageId_ { "cpp" };
    kitui::TextInputState nameInput_;
    std::string statusBanner_;

    // Slider drag state
    int draggingSlider_ { -1 }; // 0=R, 1=G, 2=B, 3=Brightness
    bool prevLeftDown_ { false };
    kitui::RectF sliderTrackRects_[4] {};
    kitui::RectF swatchRects_[12] {};

    // Top bar & popup rects
    kitui::RectF nameInputRect_ {};
    kitui::RectF darkModeBtnRect_ {};
    kitui::RectF lightModeBtnRect_ {};
    kitui::RectF saveBtnRect_ {};
    kitui::RectF loadBtnRect_ {};
    kitui::RectF applyBtnRect_ {};
    kitui::RectF addLangBtnRect_ {};

    bool loadMenuOpen_ { false };
    kitui::RectF loadMenuRect_ {};
    std::vector<PopupEntry> loadMenuEntries_;
    std::string hoveredLoadId_;

    bool addLangMenuOpen_ { false };
    kitui::RectF addLangMenuRect_ {};
    std::vector<PopupEntry> addLangMenuEntries_;
    std::string hoveredAddLangId_;

    std::vector<PopupEntry> langTabRects_;
    std::vector<PopupEntry> langCloseRects_;
    std::vector<HitSlot> ideMockSlots_;
    std::vector<HitSlot> snippetSlots_;
};

} // namespace codeblast
