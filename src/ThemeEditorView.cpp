#include "ThemeEditorView.hpp"

#include "kitui/TextRenderer.hpp"
#include "kitui/Widgets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace codeblast {
namespace {

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

std::string colorToHex(kit2d::Color c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", c.r, c.g, c.b);
    return buf;
}

std::optional<kit2d::Color> parseHexColor(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
    if (!sv.empty() && sv.front() == '#') sv.remove_prefix(1);
    if (sv.size() != 6) return std::nullopt;
    auto hexNib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    int vals[6];
    for (int i = 0; i < 6; ++i) {
        vals[i] = hexNib(sv[static_cast<std::size_t>(i)]);
        if (vals[i] < 0) return std::nullopt;
    }
    return kit2d::Color {
        static_cast<std::uint8_t>((vals[0] << 4) | vals[1]),
        static_cast<std::uint8_t>((vals[2] << 4) | vals[3]),
        static_cast<std::uint8_t>((vals[4] << 4) | vals[5]),
        255
    };
}

std::string sanitizeFileStem(std::string_view name) {
    std::string out;
    for (char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(std::tolower(u)));
        } else if (c == ' ' && !out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "custom_theme" : out;
}

const char* languageDisplayName(std::string_view langId) {
    if (langId == "cpp") return "C++";
    if (langId == "java") return "Java";
    if (langId == "kotlin") return "Kotlin";
    if (langId == "python") return "Python";
    if (langId == "rust") return "Rust";
    if (langId == "typescript") return "TypeScript";
    if (langId == "go") return "Go";
    if (langId == "cmake") return "CMake";
    return "Code";
}

struct SnippetTok {
    const char* text;
    const char* slotId; // empty = space / non-interactive
    const char* label;
};

using SnippetLine = std::vector<SnippetTok>;

std::vector<SnippetLine> snippetForLanguage(std::string_view langId) {
    if (langId == "java") {
        return {
            { { "// Java theme preview", "comment", "Comment" } },
            { { "import", "keyword", "Keyword" }, { " ", "", "" }, { "java.util", "namespaceSym", "Namespace" }, { ".", "operatorTok", "Operator" }, { "List", "type", "Type" }, { ";", "operatorTok", "Operator" } },
            { { "@Override", "preprocessor", "Annotation / Preprocessor" } },
            { { "public", "keyword", "Keyword" }, { " ", "", "" }, { "class", "keyword", "Keyword" }, { " ", "", "" }, { "Service", "type", "Type" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
            { { "    private", "keyword", "Keyword" }, { " ", "", "" }, { "static", "keyword", "Keyword" }, { " ", "", "" }, { "final", "keyword", "Keyword" }, { " ", "", "" }, { "int", "type", "Type" }, { " ", "", "" }, { "MAX_RETRIES", "constant", "Constant" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "3", "number", "Number" }, { ";", "operatorTok", "Operator" } },
            { { "    String", "type", "Type" }, { " ", "", "" }, { "greet", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { "String", "type", "Type" }, { " ", "", "" }, { "user", "plain", "Plain / Variable" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
            { { "        if", "keyword", "Keyword" }, { " ", "", "" }, { "(", "bracket", "Brackets () {}" }, { "!", "operatorTok", "Operator" }, { "user", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "isEmpty", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "&&", "operatorTok", "Operator" }, { " ", "", "" }, { "this", "keyword", "Keyword" }, { ".", "operatorTok", "Operator" }, { "active", "property", "Property" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
            { { "            return", "keyword", "Keyword" }, { " ", "", "" }, { "\"Hello, \"", "stringLit", "String" }, { " ", "", "" }, { "+", "operatorTok", "Operator" }, { " ", "", "" }, { "user", "plain", "Plain / Variable" }, { ";", "operatorTok", "Operator" } },
            { { "        }", "bracket", "Brackets () {}" } },
            { { "    }", "bracket", "Brackets () {}" } },
            { { "}", "bracket", "Brackets () {}" } },
        };
    }
    if (langId == "kotlin") {
        return {
            { { "// Kotlin theme preview", "comment", "Comment" } },
            { { "@Suppress", "preprocessor", "Annotation / Preprocessor" }, { "(", "bracket", "Brackets () {}" }, { "\"UNUSED\"", "stringLit", "String" }, { ")", "bracket", "Brackets () {}" } },
            { { "data", "keyword", "Keyword" }, { " ", "", "" }, { "class", "keyword", "Keyword" }, { " ", "", "" }, { "User", "type", "Type" }, { "(", "bracket", "Brackets () {}" }, { "val", "keyword", "Keyword" }, { " ", "", "" }, { "name", "property", "Property" }, { ":", "operatorTok", "Operator" }, { " ", "", "" }, { "String", "type", "Type" }, { ",", "operatorTok", "Operator" }, { " ", "", "" }, { "val", "keyword", "Keyword" }, { " ", "", "" }, { "age", "property", "Property" }, { ":", "operatorTok", "Operator" }, { " ", "", "" }, { "Int", "type", "Type" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "24", "number", "Number" }, { ")", "bracket", "Brackets () {}" } },
            { { "const", "keyword", "Keyword" }, { " ", "", "" }, { "val", "keyword", "Keyword" }, { " ", "", "" }, { "DEFAULT_TAG", "constant", "Constant" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "\"core\"", "stringLit", "String" } },
            { { "fun", "keyword", "Keyword" }, { " ", "", "" }, { "render", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { "items", "plain", "Plain / Variable" }, { ":", "operatorTok", "Operator" }, { " ", "", "" }, { "List<User>", "type", "Type" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
            { { "    if", "keyword", "Keyword" }, { " ", "", "" }, { "(", "bracket", "Brackets () {}" }, { "!", "operatorTok", "Operator" }, { "items", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "isEmpty", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "||", "operatorTok", "Operator" }, { " ", "", "" }, { "items", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "size", "property", "Property" }, { " ", "", "" }, { ">", "operatorTok", "Operator" }, { " ", "", "" }, { "0", "number", "Number" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
            { { "        kotlin.io", "namespaceSym", "Namespace" }, { ".", "operatorTok", "Operator" }, { "println", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { "DEFAULT_TAG", "constant", "Constant" }, { ")", "bracket", "Brackets () {}" } },
            { { "    }", "bracket", "Brackets () {}" } },
            { { "}", "bracket", "Brackets () {}" } },
        };
    }
    if (langId == "python") {
        return {
            { { "# Python theme preview", "comment", "Comment" } },
            { { "from", "keyword", "Keyword" }, { " ", "", "" }, { "pathlib", "namespaceSym", "Namespace" }, { " ", "", "" }, { "import", "keyword", "Keyword" }, { " ", "", "" }, { "Path", "type", "Type" } },
            { { "@dataclass", "preprocessor", "Decorator / Preprocessor" } },
            { { "class", "keyword", "Keyword" }, { " ", "", "" }, { "Config", "type", "Type" }, { ":", "operatorTok", "Operator" } },
            { { "    MAX_ITEMS", "constant", "Constant" }, { ":", "operatorTok", "Operator" }, { " ", "", "" }, { "int", "type", "Type" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "128", "number", "Number" } },
            { { "    def", "keyword", "Keyword" }, { " ", "", "" }, { "load", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { "self", "plain", "Plain / Variable" }, { ",", "operatorTok", "Operator" }, { " ", "", "" }, { "src", "plain", "Plain / Variable" }, { ":", "operatorTok", "Operator" }, { " ", "", "" }, { "Path", "type", "Type" }, { ")", "bracket", "Brackets () {}" }, { ":", "operatorTok", "Operator" } },
            { { "        if", "keyword", "Keyword" }, { " ", "", "" }, { "not", "keyword", "Keyword" }, { " ", "", "" }, { "src", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "exists", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { ")", "bracket", "Brackets () {}" }, { ":", "operatorTok", "Operator" } },
            { { "            return", "keyword", "Keyword" }, { " ", "", "" }, { "\"missing\"", "stringLit", "String" } },
            { { "        return", "keyword", "Keyword" }, { " ", "", "" }, { "self", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "title", "property", "Property" } },
        };
    }

    // Default C++ rich snippet covering all 13 token roles
    return {
        { { "// Click any token below to edit its color", "comment", "Comment" } },
        { { "#include", "preprocessor", "Preprocessor" }, { " ", "", "" }, { "<vector>", "includeHeader", "Include / Import Header" } },
        { { "namespace", "keyword", "Keyword" }, { " ", "", "" }, { "app::core", "namespaceSym", "Namespace" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
        { { "struct", "keyword", "Keyword" }, { " ", "", "" }, { "Widget", "type", "Type" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
        { { "    static", "keyword", "Keyword" }, { " ", "", "" }, { "constexpr", "keyword", "Keyword" }, { " ", "", "" }, { "int", "type", "Type" }, { " ", "", "" }, { "kMaxItems", "constant", "Constant" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "64", "number", "Number" }, { ";", "operatorTok", "Operator" } },
        { { "    std::string", "type", "Type" }, { " ", "", "" }, { "title", "property", "Property" }, { " ", "", "" }, { "=", "operatorTok", "Operator" }, { " ", "", "" }, { "\"CodeBlast\"", "stringLit", "String Literal" }, { ";", "operatorTok", "Operator" } },
        { { "    bool", "type", "Type" }, { " ", "", "" }, { "isReady", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { "const", "keyword", "Keyword" }, { " ", "", "" }, { "std::vector<int>", "type", "Type" }, { "&", "operatorTok", "Operator" }, { " ", "", "" }, { "ids", "plain", "Plain / Variable" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
        { { "        if", "keyword", "Keyword" }, { " ", "", "" }, { "(", "bracket", "Brackets () {}" }, { "!", "operatorTok", "Operator" }, { "ids", "plain", "Plain / Variable" }, { ".", "operatorTok", "Operator" }, { "empty", "function", "Function" }, { "(", "bracket", "Brackets () {}" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "&&", "operatorTok", "Operator" }, { " ", "", "" }, { "ids", "plain", "Plain / Variable" }, { "[", "operatorTok", "Operator" }, { "0", "number", "Number" }, { "]", "operatorTok", "Operator" }, { " ", "", "" }, { "<", "operatorTok", "Operator" }, { " ", "", "" }, { "kMaxItems", "constant", "Constant" }, { ")", "bracket", "Brackets () {}" }, { " ", "", "" }, { "{", "bracket", "Brackets () {}" } },
        { { "            std::cout", "namespaceSym", "Namespace" }, { " ", "", "" }, { "<<", "operatorTok", "Operator" }, { " ", "", "" }, { "title", "property", "Property" }, { ";", "operatorTok", "Operator" } },
        { { "            return", "keyword", "Keyword" }, { " ", "", "" }, { "true", "keyword", "Keyword" }, { ";", "operatorTok", "Operator" } },
        { { "        }", "bracket", "Brackets () {}" } },
        { { "    }", "bracket", "Brackets () {}" } },
        { { "};", "bracket", "Brackets () {}" } },
    };
}

void writePalette(std::ostream& out, const std::string& prefix, const kitui::SyntaxPalette& p) {
    out << prefix << "plain=" << colorToHex(p.plain) << "\n";
    out << prefix << "keyword=" << colorToHex(p.keyword) << "\n";
    out << prefix << "type=" << colorToHex(p.type) << "\n";
    out << prefix << "function=" << colorToHex(p.function) << "\n";
    out << prefix << "stringLit=" << colorToHex(p.stringLit) << "\n";
    out << prefix << "comment=" << colorToHex(p.comment) << "\n";
    out << prefix << "number=" << colorToHex(p.number) << "\n";
    out << prefix << "preprocessor=" << colorToHex(p.preprocessor) << "\n";
    out << prefix << "namespaceSym=" << colorToHex(p.namespaceSym) << "\n";
    out << prefix << "property=" << colorToHex(p.property) << "\n";
    out << prefix << "constant=" << colorToHex(p.constant) << "\n";
    out << prefix << "operatorTok=" << colorToHex(p.operatorTok) << "\n";
    out << prefix << "bracket=" << colorToHex(p.bracket) << "\n";
    out << prefix << "includeHeader=" << colorToHex(p.includeHeader) << "\n";
}

bool assignSyntaxField(kitui::SyntaxPalette& p, std::string_view field, kit2d::Color c) {
    if (field == "plain") { p.plain = c; return true; }
    if (field == "keyword") { p.keyword = c; return true; }
    if (field == "type") { p.type = c; return true; }
    if (field == "function") { p.function = c; return true; }
    if (field == "stringLit") { p.stringLit = c; return true; }
    if (field == "comment") { p.comment = c; return true; }
    if (field == "number") { p.number = c; return true; }
    if (field == "preprocessor") { p.preprocessor = c; return true; }
    if (field == "namespaceSym") { p.namespaceSym = c; return true; }
    if (field == "property") { p.property = c; return true; }
    if (field == "constant") { p.constant = c; return true; }
    if (field == "operatorTok") { p.operatorTok = c; return true; }
    if (field == "bracket") { p.bracket = c; return true; }
    if (field == "includeHeader") { p.includeHeader = c; return true; }
    return false;
}

} // namespace

CustomThemeDocument CustomThemeDocument::fromPreset(kitui::ThemePreset preset, std::string customName) {
    CustomThemeDocument doc;
    doc.ideTheme = kitui::Theme::forPreset(preset, kitui::DeviceFormFactor::Desktop);
    doc.isLight = doc.ideTheme.isLight;
    doc.name = customName.empty() ? std::string(kitui::Theme::presetName(preset)) : std::move(customName);
    doc.languagePalettes["cpp"] = doc.ideTheme.syntax;
    return doc;
}

std::filesystem::path CustomThemeDocument::defaultThemesDir() {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return std::filesystem::path(home) / ".config" / "codeblast" / "themes";
    }
    return {};
}

std::vector<std::filesystem::path> CustomThemeDocument::listSavedThemeFiles(const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> out;
    if (dir.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".cbtheme") {
            out.push_back(entry.path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

const kitui::SyntaxPalette& CustomThemeDocument::paletteForLanguage(const std::string& langId) const noexcept {
    if (const auto it = languagePalettes.find(langId); it != languagePalettes.end()) {
        return it->second;
    }
    return ideTheme.syntax;
}

kitui::SyntaxPalette& CustomThemeDocument::ensureLanguagePalette(const std::string& langId) {
    auto [it, inserted] = languagePalettes.emplace(langId, ideTheme.syntax);
    return it->second;
}

bool CustomThemeDocument::saveToFile(const std::filesystem::path& path) const {
    if (path.empty()) return false;
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::trunc);
    if (!out) return false;

    out << "# CodeBlast Custom Theme (.cbtheme)\n";
    out << "name=" << name << "\n";
    out << "mode=" << (isLight ? "light" : "dark") << "\n";
    out << "ide.background=" << colorToHex(ideTheme.background) << "\n";
    out << "ide.surface=" << colorToHex(ideTheme.surface) << "\n";
    out << "ide.surfaceElevated=" << colorToHex(ideTheme.surfaceElevated) << "\n";
    out << "ide.surfaceSelected=" << colorToHex(ideTheme.surfaceSelected) << "\n";
    out << "ide.border=" << colorToHex(ideTheme.border) << "\n";
    out << "ide.panelBorder=" << colorToHex(ideTheme.panelBorder) << "\n";
    out << "ide.focusRing=" << colorToHex(ideTheme.focusRing) << "\n";
    out << "ide.accent=" << colorToHex(ideTheme.accent) << "\n";
    out << "ide.textPrimary=" << colorToHex(ideTheme.textPrimary) << "\n";
    out << "ide.textSecondary=" << colorToHex(ideTheme.textSecondary) << "\n";
    out << "ide.textDisabled=" << colorToHex(ideTheme.textDisabled) << "\n";
    out << "ide.badgeBg=" << colorToHex(ideTheme.badgeBg) << "\n";
    out << "ide.danger=" << colorToHex(ideTheme.danger) << "\n";

    writePalette(out, "syntax.", ideTheme.syntax);
    for (const auto& [langId, pal] : languagePalettes) {
        writePalette(out, "lang." + langId + ".", pal);
    }
    return out.good();
}

std::optional<CustomThemeDocument> CustomThemeDocument::loadFromFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;

    CustomThemeDocument doc = fromPreset(kitui::ThemePreset::Carbon, path.stem().string());
    doc.languagePalettes.clear();

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);

        if (key == "name" && !val.empty()) {
            doc.name = val;
        } else if (key == "mode") {
            doc.isLight = (val == "light");
            doc.ideTheme.isLight = doc.isLight;
        } else if (key.rfind("ide.", 0) == 0) {
            const auto col = parseHexColor(val);
            if (!col) continue;
            const std::string_view f = std::string_view(key).substr(4);
            if (f == "background") doc.ideTheme.background = *col;
            else if (f == "surface") doc.ideTheme.surface = *col;
            else if (f == "surfaceElevated") doc.ideTheme.surfaceElevated = *col;
            else if (f == "surfaceSelected") doc.ideTheme.surfaceSelected = *col;
            else if (f == "border") doc.ideTheme.border = *col;
            else if (f == "panelBorder") doc.ideTheme.panelBorder = *col;
            else if (f == "focusRing") doc.ideTheme.focusRing = *col;
            else if (f == "accent") doc.ideTheme.accent = *col;
            else if (f == "textPrimary") doc.ideTheme.textPrimary = *col;
            else if (f == "textSecondary") doc.ideTheme.textSecondary = *col;
            else if (f == "textDisabled") doc.ideTheme.textDisabled = *col;
            else if (f == "badgeBg") doc.ideTheme.badgeBg = *col;
            else if (f == "danger") doc.ideTheme.danger = *col;
        } else if (key.rfind("syntax.", 0) == 0) {
            if (const auto col = parseHexColor(val)) {
                assignSyntaxField(doc.ideTheme.syntax, std::string_view(key).substr(7), *col);
            }
        } else if (key.rfind("lang.", 0) == 0) {
            const std::string_view rest = std::string_view(key).substr(5);
            const auto dot = rest.find('.');
            if (dot != std::string_view::npos) {
                const std::string langId(rest.substr(0, dot));
                const std::string_view field = rest.substr(dot + 1);
                if (const auto col = parseHexColor(val)) {
                    assignSyntaxField(doc.ensureLanguagePalette(langId), field, *col);
                }
            }
        }
    }

    if (doc.languagePalettes.empty()) {
        doc.languagePalettes["cpp"] = doc.ideTheme.syntax;
    }
    return doc;
}

ThemeEditorView::ThemeEditorView() {
    doc_ = CustomThemeDocument::fromPreset(kitui::ThemePreset::Carbon, "My Carbon");
}

void ThemeEditorView::setDocument(const CustomThemeDocument& doc) {
    doc_ = doc;
    if (doc_.languagePalettes.empty()) {
        doc_.languagePalettes["cpp"] = doc_.ideTheme.syntax;
    }
    if (doc_.languagePalettes.find(activeLanguageId_) == doc_.languagePalettes.end()) {
        activeLanguageId_ = doc_.languagePalettes.begin()->first;
    }
    nameInput_.cancelEditing();
    loadMenuOpen_ = false;
    addLangMenuOpen_ = false;
}

kit2d::Color* ThemeEditorView::resolveColor(TargetScope scope, const std::string& slotId) noexcept {
    if (scope == TargetScope::Ide) {
        if (slotId == "background") return &doc_.ideTheme.background;
        if (slotId == "surface") return &doc_.ideTheme.surface;
        if (slotId == "surfaceElevated") return &doc_.ideTheme.surfaceElevated;
        if (slotId == "surfaceSelected") return &doc_.ideTheme.surfaceSelected;
        if (slotId == "border") return &doc_.ideTheme.border;
        if (slotId == "panelBorder") return &doc_.ideTheme.panelBorder;
        if (slotId == "accent") return &doc_.ideTheme.accent;
        if (slotId == "focusRing") return &doc_.ideTheme.focusRing;
        if (slotId == "textPrimary") return &doc_.ideTheme.textPrimary;
        if (slotId == "textSecondary") return &doc_.ideTheme.textSecondary;
        if (slotId == "danger") return &doc_.ideTheme.danger;
        return nullptr;
    }
    auto& pal = doc_.ensureLanguagePalette(activeLanguageId_);
    if (slotId == "plain") return &pal.plain;
    if (slotId == "keyword") return &pal.keyword;
    if (slotId == "type") return &pal.type;
    if (slotId == "function") return &pal.function;
    if (slotId == "stringLit") return &pal.stringLit;
    if (slotId == "comment") return &pal.comment;
    if (slotId == "number") return &pal.number;
    if (slotId == "preprocessor") return &pal.preprocessor;
    if (slotId == "namespaceSym") return &pal.namespaceSym;
    if (slotId == "property") return &pal.property;
    if (slotId == "constant") return &pal.constant;
    if (slotId == "operatorTok") return &pal.operatorTok;
    if (slotId == "bracket") return &pal.bracket;
    if (slotId == "includeHeader") return &pal.includeHeader;
    return nullptr;
}

const kit2d::Color* ThemeEditorView::resolveColor(TargetScope scope, const std::string& slotId) const noexcept {
    return const_cast<ThemeEditorView*>(this)->resolveColor(scope, slotId);
}

kit2d::Color* ThemeEditorView::resolveSelectedColor() noexcept {
    return resolveColor(selectedScope_, selectedSlotId_);
}

const kit2d::Color* ThemeEditorView::resolveSelectedColor() const noexcept {
    return resolveColor(selectedScope_, selectedSlotId_);
}

void ThemeEditorView::notifyLiveChange() {
    if (selectedScope_ == TargetScope::Ide && selectedSlotId_ == "accent") {
        doc_.ideTheme.focusRing = doc_.ideTheme.accent;
    }
    if (selectedScope_ == TargetScope::Syntax && activeLanguageId_ == "cpp") {
        doc_.ideTheme.syntax = doc_.ensureLanguagePalette("cpp");
    }
    if (onApply_) {
        onApply_(doc_);
    }
}

void ThemeEditorView::saveCurrentTheme() {
    if (nameInput_.isEditing()) {
        if (!nameInput_.text().empty()) doc_.name = nameInput_.text();
        nameInput_.cancelEditing();
    }
    const auto dir = CustomThemeDocument::defaultThemesDir();
    if (dir.empty()) {
        statusBanner_ = "Cannot resolve HOME directory for theme save";
        return;
    }
    const auto path = dir / (sanitizeFileStem(doc_.name) + ".cbtheme");
    if (doc_.saveToFile(path)) {
        statusBanner_ = "Saved: " + path.filename().string();
        notifyLiveChange();
    } else {
        statusBanner_ = "Failed to save theme file";
    }
}

void ThemeEditorView::refreshLoadMenuEntries() {
    loadMenuEntries_.clear();
    loadMenuEntries_.push_back({ "preset:carbon", "Preset: Carbon", {} });
    loadMenuEntries_.push_back({ "preset:dark", "Preset: Dark", {} });
    loadMenuEntries_.push_back({ "preset:midnight", "Preset: Midnight", {} });
    loadMenuEntries_.push_back({ "preset:light", "Preset: White (Light)", {} });
    loadMenuEntries_.push_back({ "preset:paper_light", "Preset: Paper Light", {} });
    for (const auto& p : CustomThemeDocument::listSavedThemeFiles()) {
        loadMenuEntries_.push_back({ "file:" + p.string(), "Saved: " + p.stem().string(), {} });
    }
}

bool ThemeEditorView::handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame, bool hasFocus) {
    if (!hasFocus) return false;
    bool consumed = false;

    static constexpr kit2d::Color kQuickSwatches[12] = {
        { 224, 138, 114, 255 }, { 248, 113, 113, 255 }, { 245, 200, 92,  255 },
        { 110, 212, 174, 255 }, { 56,  189, 248, 255 }, { 59,  122, 232, 255 },
        { 204, 174, 236, 255 }, { 206, 142, 198, 255 }, { 226, 230, 234, 255 },
        { 154, 162, 168, 255 }, { 32,  36,  37,  255 }, { 21,  26,  27,  255 },
    };

    if (nameInput_.isEditing()) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (!k->pressed) continue;
                if (k->key == kit2d::Key::Escape) {
                    nameInput_.cancelEditing();
                    return true;
                }
                if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                    if (!nameInput_.text().empty()) doc_.name = nameInput_.text();
                    nameInput_.cancelEditing();
                    return true;
                }
                if (k->key == kit2d::Key::Backspace) {
                    nameInput_.backspace();
                    if (!nameInput_.text().empty()) doc_.name = nameInput_.text();
                    return true;
                }
                if (k->key == kit2d::Key::Left) { nameInput_.moveCursorLeft(); return true; }
                if (k->key == kit2d::Key::Right) { nameInput_.moveCursorRight(); return true; }
                if (k->key == kit2d::Key::Space) {
                    nameInput_.insertChar(' ');
                    doc_.name = nameInput_.text();
                    return true;
                }
                if (k->text >= 32 && k->text <= 126) {
                    nameInput_.insertChar(k->text);
                    doc_.name = nameInput_.text();
                    return true;
                }
            }
        }
    }

    auto applySliderAt = [&](int idx, float px) {
        kit2d::Color* col = resolveSelectedColor();
        if (!col || idx < 0 || idx >= 4) return;
        const auto& tr = sliderTrackRects_[idx];
        if (tr.w <= 1.0f) return;
        const float t = std::clamp((px - tr.x) / tr.w, 0.0f, 1.0f);
        if (idx == 0) col->r = static_cast<std::uint8_t>(std::lround(t * 255.0f));
        else if (idx == 1) col->g = static_cast<std::uint8_t>(std::lround(t * 255.0f));
        else if (idx == 2) col->b = static_cast<std::uint8_t>(std::lround(t * 255.0f));
        else if (idx == 3) {
            // Brightness scaler preserving hue ratio cleanly
            const float maxC = static_cast<float>(std::max({ col->r, col->g, col->b }));
            const float targetMax = std::clamp(t * 255.0f, 8.0f, 255.0f);
            if (maxC < 1.0f) {
                const auto v = static_cast<std::uint8_t>(std::lround(targetMax));
                col->r = col->g = col->b = v;
            } else {
                const float scale = targetMax / maxC;
                col->r = static_cast<std::uint8_t>(std::clamp(std::lround(col->r * scale), 0l, 255l));
                col->g = static_cast<std::uint8_t>(std::clamp(std::lround(col->g * scale), 0l, 255l));
                col->b = static_cast<std::uint8_t>(std::clamp(std::lround(col->b * scale), 0l, 255l));
            }
        }
        notifyLiveChange();
    };

    for (const auto& ptrInput : frame.pointerEvents) {
        const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput);
        if (!ptr) continue;

        const bool justPressed = ptr->leftDown && !prevLeftDown_;
        prevLeftDown_ = ptr->leftDown;

        // Active slider drag
        if (draggingSlider_ >= 0) {
            if (ptr->leftDown) {
                applySliderAt(draggingSlider_, ptr->x);
                consumed = true;
                continue;
            } else {
                draggingSlider_ = -1;
                consumed = true;
                continue;
            }
        }

        // Hover tracking for popups & interactive IDE mock / snippet elements
        hoveredLoadId_.clear();
        hoveredAddLangId_.clear();
        hoveredSlotId_.clear();
        hoveredLabel_.clear();

        if (loadMenuOpen_) {
            for (const auto& e : loadMenuEntries_) {
                if (e.rect.contains(ptr->x, ptr->y)) { hoveredLoadId_ = e.id; break; }
            }
        } else if (addLangMenuOpen_) {
            for (const auto& e : addLangMenuEntries_) {
                if (e.rect.contains(ptr->x, ptr->y)) { hoveredAddLangId_ = e.id; break; }
            }
        } else if (viewport.contains(ptr->x, ptr->y)) {
            // Check snippet tokens first (most specific), then IDE mock slots in reverse draw order (topmost wins)
            bool found = false;
            for (auto it = snippetSlots_.rbegin(); it != snippetSlots_.rend(); ++it) {
                if (it->rect.contains(ptr->x, ptr->y)) {
                    hoveredScope_ = it->scope;
                    hoveredSlotId_ = it->slotId;
                    hoveredLabel_ = it->label;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (auto it = ideMockSlots_.rbegin(); it != ideMockSlots_.rend(); ++it) {
                    if (it->rect.contains(ptr->x, ptr->y)) {
                        hoveredScope_ = it->scope;
                        hoveredSlotId_ = it->slotId;
                        hoveredLabel_ = it->label;
                        break;
                    }
                }
            }
        }

        // Slider press-down to begin smooth drag
        if (justPressed && !loadMenuOpen_ && !addLangMenuOpen_) {
            for (int s = 0; s < 4; ++s) {
                const kitui::RectF hit {
                    sliderTrackRects_[s].x - 8.0f,
                    sliderTrackRects_[s].y - 8.0f,
                    sliderTrackRects_[s].w + 16.0f,
                    sliderTrackRects_[s].h + 16.0f
                };
                if (hit.contains(ptr->x, ptr->y)) {
                    draggingSlider_ = s;
                    applySliderAt(s, ptr->x);
                    consumed = true;
                    break;
                }
            }
            if (draggingSlider_ >= 0) continue;
        }

        if (!ptr->leftClick) continue;

        // Handle open Load dropdown
        if (loadMenuOpen_) {
            for (const auto& e : loadMenuEntries_) {
                if (e.rect.contains(ptr->x, ptr->y)) {
                    if (e.id.rfind("preset:", 0) == 0) {
                        if (const auto p = kitui::Theme::presetFromKey(e.id.substr(7))) {
                            setDocument(CustomThemeDocument::fromPreset(*p));
                            statusBanner_ = std::string("Loaded preset: ") + kitui::Theme::presetName(*p);
                            notifyLiveChange();
                        }
                    } else if (e.id.rfind("file:", 0) == 0) {
                        if (const auto loaded = CustomThemeDocument::loadFromFile(e.id.substr(5))) {
                            setDocument(*loaded);
                            statusBanner_ = "Loaded theme: " + loaded->name;
                            notifyLiveChange();
                        }
                    }
                    loadMenuOpen_ = false;
                    return true;
                }
            }
            loadMenuOpen_ = false;
            if (loadBtnRect_.contains(ptr->x, ptr->y)) return true;
        }

        // Handle open + Add Language dropdown
        if (addLangMenuOpen_) {
            for (const auto& e : addLangMenuEntries_) {
                if (e.rect.contains(ptr->x, ptr->y)) {
                    doc_.ensureLanguagePalette(e.id);
                    activeLanguageId_ = e.id;
                    selectedScope_ = TargetScope::Syntax;
                    statusBanner_ = std::string("Added language palette: ") + languageDisplayName(e.id);
                    addLangMenuOpen_ = false;
                    notifyLiveChange();
                    return true;
                }
            }
            addLangMenuOpen_ = false;
            if (addLangBtnRect_.contains(ptr->x, ptr->y)) return true;
        }

        // Name input click
        if (nameInputRect_.contains(ptr->x, ptr->y)) {
            nameInput_.beginEditing("theme_name", doc_.name);
            return true;
        } else if (nameInput_.isEditing()) {
            if (!nameInput_.text().empty()) doc_.name = nameInput_.text();
            nameInput_.cancelEditing();
        }

        // Top toolbar buttons
        if (darkModeBtnRect_.contains(ptr->x, ptr->y)) {
            doc_.isLight = false;
            doc_.ideTheme.isLight = false;
            statusBanner_ = "Theme mode: Dark";
            notifyLiveChange();
            return true;
        }
        if (lightModeBtnRect_.contains(ptr->x, ptr->y)) {
            doc_.isLight = true;
            doc_.ideTheme.isLight = true;
            statusBanner_ = "Theme mode: Light";
            notifyLiveChange();
            return true;
        }
        if (saveBtnRect_.contains(ptr->x, ptr->y)) {
            saveCurrentTheme();
            return true;
        }
        if (loadBtnRect_.contains(ptr->x, ptr->y)) {
            refreshLoadMenuEntries();
            loadMenuOpen_ = !loadMenuOpen_;
            addLangMenuOpen_ = false;
            return true;
        }
        if (applyBtnRect_.contains(ptr->x, ptr->y)) {
            notifyLiveChange();
            statusBanner_ = "Applied theme to IDE";
            return true;
        }

        // Language tabs & + Add Language
        if (addLangBtnRect_.contains(ptr->x, ptr->y)) {
            addLangMenuOpen_ = !addLangMenuOpen_;
            loadMenuOpen_ = false;
            return true;
        }
        for (const auto& cl : langCloseRects_) {
            if (cl.rect.contains(ptr->x, ptr->y) && doc_.languagePalettes.size() > 1) {
                doc_.languagePalettes.erase(cl.id);
                if (activeLanguageId_ == cl.id) {
                    activeLanguageId_ = doc_.languagePalettes.begin()->first;
                }
                statusBanner_ = std::string("Removed language: ") + languageDisplayName(cl.id);
                notifyLiveChange();
                return true;
            }
        }
        for (const auto& lt : langTabRects_) {
            if (lt.rect.contains(ptr->x, ptr->y)) {
                activeLanguageId_ = lt.id;
                selectedScope_ = TargetScope::Syntax;
                return true;
            }
        }

        // Quick swatches
        for (int i = 0; i < 12; ++i) {
            if (swatchRects_[i].contains(ptr->x, ptr->y)) {
                if (kit2d::Color* col = resolveSelectedColor()) {
                    *col = kQuickSwatches[i];
                    notifyLiveChange();
                }
                return true;
            }
        }

        // Interactive snippet token click or IDE mock element click
        if (!hoveredSlotId_.empty()) {
            selectedScope_ = hoveredScope_;
            selectedSlotId_ = hoveredSlotId_;
            selectedLabel_ = hoveredLabel_;
            return true;
        }
    }

    return consumed;
}

void ThemeEditorView::render(kit2d::Graphics& g, const kitui::Theme& hostTheme, kitui::RectF viewport) {
    if (viewport.w <= 40.0f || viewport.h <= 40.0f) return;

    const kit2d::Rect clip = kitui::draw::toIntRect(viewport);
    g.setClipRect(&clip);

    setColor(g, hostTheme.background);
    g.fillRect(clip);

    auto& tr = kitui::TextRenderer::instance();
    const float uiPx = tr.uiFontPx();
    const float uiLH = tr.lineHeight(uiPx);
    const float pad = 14.0f;

    // 1. Top Action Bar (Theme Name, Dark/Light, Save, Load, Apply)
    const kitui::RectF topBar { viewport.x, viewport.y, viewport.w, 46.0f };
    setColor(g, hostTheme.surface);
    g.fillRect(kitui::draw::toIntRect(topBar));
    setColor(g, hostTheme.border);
    g.fillRect(kitui::draw::toIntRect({ topBar.x, topBar.bottom() - 1.0f, topBar.w, 1.0f }));

    float tx = topBar.x + pad;
    const float ty = topBar.y + 8.0f;
    const float btnH = 28.0f;

    tr.drawTextFitted(g, "Theme:", tx, ty + (btnH - uiLH) * 0.5f, 54.0f, uiPx, hostTheme.textSecondary);
    tx += 52.0f;

    nameInputRect_ = { tx, ty, 170.0f, btnH };
    setColor(g, hostTheme.background);
    g.fillRect(kitui::draw::toIntRect(nameInputRect_));
    setColor(g, nameInput_.isEditing() ? hostTheme.focusRing : hostTheme.border);
    g.drawRect(kitui::draw::toIntRect(nameInputRect_));
    const std::string shownName = nameInput_.isEditing() ? (nameInput_.text() + "|") : doc_.name;
    tr.drawTextFitted(g, shownName, nameInputRect_.x + 8.0f, ty + (btnH - uiLH) * 0.5f, nameInputRect_.w - 16.0f, uiPx, hostTheme.textPrimary);
    tx = nameInputRect_.right() + 12.0f;

    darkModeBtnRect_ = { tx, ty, 60.0f, btnH };
    kitui::draw::drawButton(g, hostTheme, darkModeBtnRect_, "Dark",
        !doc_.isLight ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, !doc_.isLight, true);
    tx = darkModeBtnRect_.right() + 4.0f;

    lightModeBtnRect_ = { tx, ty, 60.0f, btnH };
    kitui::draw::drawButton(g, hostTheme, lightModeBtnRect_, "Light",
        doc_.isLight ? kitui::ButtonVariant::Primary : kitui::ButtonVariant::Secondary, doc_.isLight, true);
    tx = lightModeBtnRect_.right() + 14.0f;

    saveBtnRect_ = { tx, ty, 74.0f, btnH };
    kitui::draw::drawButton(g, hostTheme, saveBtnRect_, "Save", kitui::ButtonVariant::Primary, false, true);
    tx = saveBtnRect_.right() + 8.0f;

    loadBtnRect_ = { tx, ty, 84.0f, btnH };
    kitui::draw::drawButton(g, hostTheme, loadBtnRect_, loadMenuOpen_ ? "Load ^" : "Load v", kitui::ButtonVariant::Secondary, loadMenuOpen_, true);
    tx = loadBtnRect_.right() + 8.0f;

    applyBtnRect_ = { tx, ty, 76.0f, btnH };
    kitui::draw::drawButton(g, hostTheme, applyBtnRect_, "Apply", kitui::ButtonVariant::Secondary, false, true);

    if (!statusBanner_.empty()) {
        const float sx = applyBtnRect_.right() + 14.0f;
        const float sw = topBar.right() - sx - pad;
        if (sw > 60.0f) {
            tr.drawTextFitted(g, statusBanner_, sx, ty + (btnH - uiLH) * 0.5f, sw, uiPx - 1.0f, hostTheme.accent);
        }
    }

    // 2. Main Split: Left Preview Column (IDE Mock + Code Snippet) | Right Color Inspector Sidebar
    const float bodyY = topBar.bottom() + pad;
    const float bodyH = std::max(120.0f, viewport.bottom() - bodyY - pad);
    const float rightW = std::clamp(viewport.w * 0.28f, 240.0f, 300.0f);
    const float leftW = std::max(260.0f, viewport.w - rightW - pad * 3.0f);
    const kitui::RectF leftCol { viewport.x + pad, bodyY, leftW, bodyH };
    const kitui::RectF rightCol { leftCol.right() + pad, bodyY, rightW, bodyH };

    // ------------------------------------------------------------------
    // 2a. TOP-LEFT: Stylized Clickable IDE Mock (IDE Colors)
    // ------------------------------------------------------------------
    const float mockSectionH = std::clamp(bodyH * 0.42f, 165.0f, 280.0f);
    tr.drawTextFitted(g, "IDE Colors  —  click any element in the mock IDE", leftCol.x, leftCol.y, leftCol.w, uiPx, hostTheme.textSecondary);

    const kitui::RectF mockBox { leftCol.x, leftCol.y + 22.0f, leftCol.w, mockSectionH - 26.0f };
    ideMockSlots_.clear();
    const auto& mt = doc_.ideTheme;

    auto registerMock = [&](const char* id, const char* label, kitui::RectF r) {
        ideMockSlots_.push_back({ TargetScope::Ide, id, label, r });
    };

    // Mock IDE outer frame (panelBorder) & code canvas (background)
    setColor(g, mt.background);
    g.fillRect(kitui::draw::toIntRect(mockBox));
    registerMock("background", "IDE: Code Background", mockBox);

    // Mock Top Bar (surface)
    const kitui::RectF mTop { mockBox.x + 2.0f, mockBox.y + 2.0f, mockBox.w - 4.0f, 28.0f };
    setColor(g, mt.surface);
    g.fillRect(kitui::draw::toIntRect(mTop));
    registerMock("surface", "IDE: Panel & Bar Surface", mTop);

    // Mock Accent Pill Button in Top Bar
    const kitui::RectF mAccentBtn { mTop.right() - 88.0f, mTop.y + 4.0f, 78.0f, 20.0f };
    setColor(g, mt.accent);
    g.fillRect(kitui::draw::toIntRect(mAccentBtn));
    tr.drawTextFitted(g, "Accent", mAccentBtn.x + 14.0f, mAccentBtn.y + 3.0f, 54.0f, uiPx - 1.5f, mt.isLight ? kit2d::Color{255,255,255,255} : kit2d::Color{12,18,28,255});
    registerMock("accent", "IDE: Accent & Focus", mAccentBtn);

    // Mock Left Files Sidebar (surface)
    const float mSideW = std::clamp(mockBox.w * 0.27f, 120.0f, 195.0f);
    const kitui::RectF mSide { mockBox.x + 2.0f, mTop.bottom() + 1.0f, mSideW, mockBox.bottom() - mTop.bottom() - 3.0f };
    setColor(g, mt.surface);
    g.fillRect(kitui::draw::toIntRect(mSide));
    registerMock("surface", "IDE: Panel & Bar Surface", mSide);

    // Mock Divider Border (border)
    const kitui::RectF mBorder { mSide.right(), mSide.y, 4.0f, mSide.h };
    setColor(g, mt.border);
    g.fillRect(kitui::draw::toIntRect({ mSide.right(), mSide.y, 2.0f, mSide.h }));
    registerMock("border", "IDE: Subtle Border", mBorder);

    // Mock Selected Row in Sidebar (surfaceSelected)
    const kitui::RectF mSelRow { mSide.x + 4.0f, mSide.y + 28.0f, mSide.w - 8.0f, 22.0f };
    setColor(g, mt.surfaceSelected);
    g.fillRect(kitui::draw::toIntRect(mSelRow));
    registerMock("surfaceSelected", "IDE: Selected Item", mSelRow);

    // Mock Primary & Secondary Text in Sidebar
    const kitui::RectF mPriText { mSelRow.x + 8.0f, mSelRow.y + 3.0f, mSelRow.w - 16.0f, 16.0f };
    tr.drawTextFitted(g, "Main.cpp", mPriText.x, mPriText.y, mPriText.w, uiPx - 1.0f, mt.textPrimary);
    registerMock("textPrimary", "IDE: Primary Text", mPriText);

    const kitui::RectF mSecText { mSide.x + 12.0f, mSelRow.bottom() + 6.0f, mSide.w - 20.0f, 16.0f };
    tr.drawTextFitted(g, "Helpers.hpp", mSecText.x, mSecText.y, mSecText.w, uiPx - 1.0f, mt.textSecondary);
    registerMock("textSecondary", "IDE: Secondary Text", mSecText);

    // Mock Danger / Error Badge
    const kitui::RectF mDanger { mSide.x + 12.0f, mSecText.bottom() + 8.0f, 68.0f, 18.0f };
    setColor(g, mt.danger);
    g.fillRect(kitui::draw::toIntRect({ mDanger.x, mDanger.y + 5.0f, 8.0f, 8.0f }));
    tr.drawTextFitted(g, "Error", mDanger.x + 14.0f, mDanger.y + 2.0f, 52.0f, uiPx - 1.5f, mt.danger);
    registerMock("danger", "IDE: Error / Danger", mDanger);

    // Mock Elevated Popup / Tooltip Card inside Code Area (surfaceElevated)
    const kitui::RectF mPopup {
        mSide.right() + 22.0f,
        mTop.bottom() + 26.0f,
        std::min(220.0f, mockBox.right() - mSide.right() - 40.0f),
        62.0f
    };
    if (mPopup.w > 80.0f) {
        setColor(g, mt.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(mPopup));
        setColor(g, mt.panelBorder);
        g.drawRect(kitui::draw::toIntRect(mPopup));
        tr.drawTextFitted(g, "Elevated Popup / Card", mPopup.x + 10.0f, mPopup.y + 10.0f, mPopup.w - 20.0f, uiPx - 1.0f, mt.textPrimary);
        tr.drawTextFitted(g, "Dialogs, menus & tooltips", mPopup.x + 10.0f, mPopup.y + 32.0f, mPopup.w - 20.0f, uiPx - 2.0f, mt.textSecondary);
        registerMock("surfaceElevated", "IDE: Elevated Popup", mPopup);
    }

    // Mock Outer Panel Border (panelBorder) — clickable 6px band along outer edges
    setColor(g, mt.panelBorder);
    g.drawRect(kitui::draw::toIntRect(mockBox));
    g.drawRect(kitui::draw::toIntRect({ mockBox.x + 1.0f, mockBox.y + 1.0f, mockBox.w - 2.0f, mockBox.h - 2.0f }));
    registerMock("panelBorder", "IDE: Panel Border", { mockBox.x, mockBox.bottom() - 6.0f, mockBox.w, 6.0f });
    registerMock("panelBorder", "IDE: Panel Border", { mockBox.right() - 6.0f, mockBox.y, 6.0f, mockBox.h });

    // Highlight hovered & selected IDE mock slot
    for (const auto& sl : ideMockSlots_) {
        const bool isSel = (selectedScope_ == TargetScope::Ide && selectedSlotId_ == sl.slotId);
        const bool isHov = (hoveredScope_ == TargetScope::Ide && hoveredSlotId_ == sl.slotId);
        if (isSel || isHov) {
            setColor(g, isSel ? hostTheme.focusRing : kit2d::Color { 255, 255, 255, 190 });
            g.drawRect(kitui::draw::toIntRect(sl.rect));
            if (isSel) {
                g.drawRect(kitui::draw::toIntRect({ sl.rect.x + 1.0f, sl.rect.y + 1.0f, std::max(0.0f, sl.rect.w - 2.0f), std::max(0.0f, sl.rect.h - 2.0f) }));
            }
        }
    }

    // ------------------------------------------------------------------
    // 2b. BOTTOM-LEFT: Per-Language Tabs + Interactive Clickable Snippet
    // ------------------------------------------------------------------
    const float snipSectionY = leftCol.y + mockSectionH + 10.0f;
    const float snipSectionH = std::max(120.0f, leftCol.bottom() - snipSectionY);

    // Language tabs + "+ Add Language" button
    langTabRects_.clear();
    langCloseRects_.clear();
    float ltx = leftCol.x;
    const float ltH = 26.0f;
    for (const auto& [langId, _] : doc_.languagePalettes) {
        const std::string lbl = languageDisplayName(langId);
        const bool canClose = doc_.languagePalettes.size() > 1;
        const float tabW = std::max(64.0f, tr.measureWidth(lbl, uiPx) + (canClose ? 36.0f : 22.0f));
        const kitui::RectF trRect { ltx, snipSectionY, tabW, ltH };
        const bool active = (langId == activeLanguageId_);
        setColor(g, active ? mt.background : hostTheme.surface);
        g.fillRect(kitui::draw::toIntRect(trRect));
        setColor(g, active ? mt.panelBorder : hostTheme.border);
        g.drawRect(kitui::draw::toIntRect(trRect));
        tr.drawTextFitted(g, lbl, trRect.x + 10.0f, trRect.y + (ltH - uiLH) * 0.5f, tabW - 22.0f, uiPx, active ? mt.textPrimary : hostTheme.textSecondary);
        langTabRects_.push_back({ langId, lbl, trRect });
        if (canClose) {
            const kitui::RectF clRect { trRect.right() - 18.0f, trRect.y + 5.0f, 14.0f, 16.0f };
            tr.drawTextFitted(g, "x", clRect.x + 3.0f, clRect.y + 1.0f, 10.0f, uiPx - 2.0f, hostTheme.textDisabled);
            langCloseRects_.push_back({ langId, "x", clRect });
        }
        ltx += tabW + 4.0f;
    }
    addLangBtnRect_ = { ltx + 4.0f, snipSectionY, 118.0f, ltH };
    kitui::draw::drawButton(g, hostTheme, addLangBtnRect_, "+ Add Language", kitui::ButtonVariant::Secondary, addLangMenuOpen_, true);

    // Interactive Code Snippet canvas (rendered in the edited theme's background + active language palette!)
    const kitui::RectF snipBox { leftCol.x, snipSectionY + ltH, leftCol.w, std::max(80.0f, snipSectionH - ltH) };
    setColor(g, mt.background);
    g.fillRect(kitui::draw::toIntRect(snipBox));
    setColor(g, mt.panelBorder);
    g.drawRect(kitui::draw::toIntRect(snipBox));

    snippetSlots_.clear();
    const auto& pal = doc_.paletteForLanguage(activeLanguageId_);
    const auto lines = snippetForLanguage(activeLanguageId_);
    const float codePx = std::max(12.0f, tr.codeFontPx());
    const float lineH = std::max(18.0f, tr.lineHeight(codePx) * 1.25f);

    auto paletteColorForSlot = [&](std::string_view slotId) -> kit2d::Color {
        if (slotId == "keyword") return pal.keyword;
        if (slotId == "type") return pal.type;
        if (slotId == "function") return pal.function;
        if (slotId == "stringLit") return pal.stringLit;
        if (slotId == "comment") return pal.comment;
        if (slotId == "number") return pal.number;
        if (slotId == "preprocessor") return pal.preprocessor;
        if (slotId == "namespaceSym") return pal.namespaceSym;
        if (slotId == "property") return pal.property;
        if (slotId == "constant") return pal.constant;
        if (slotId == "operatorTok") return pal.operatorTok;
        if (slotId == "bracket") return pal.bracket;
        if (slotId == "includeHeader") return pal.includeHeader;
        return pal.plain;
    };

    for (std::size_t li = 0; li < lines.size(); ++li) {
        const float ly = snipBox.y + 10.0f + static_cast<float>(li) * lineH;
        if (ly + lineH > snipBox.bottom() - 4.0f) break;

        // Line number
        tr.drawTextFitted(g, std::to_string(li + 1), snipBox.x + 10.0f, ly, 24.0f, codePx - 1.0f, mt.textDisabled);

        float cx = snipBox.x + 38.0f;
        for (const auto& tok : lines[li]) {
            const std::string_view sv(tok.text);
            const float tw = tr.measureWidth(sv, codePx);
            const std::string slot(tok.slotId);
            if (!slot.empty()) {
                const kitui::RectF tokRect { cx - 2.0f, ly - 1.0f, tw + 4.0f, lineH - 1.0f };
                snippetSlots_.push_back({ TargetScope::Syntax, slot, tok.label, tokRect });

                const bool isSel = (selectedScope_ == TargetScope::Syntax && selectedSlotId_ == slot);
                const bool isHov = (hoveredScope_ == TargetScope::Syntax && hoveredSlotId_ == slot);
                if (isSel) {
                    setColor(g, { hostTheme.focusRing.r, hostTheme.focusRing.g, hostTheme.focusRing.b, 48 });
                    g.fillRect(kitui::draw::toIntRect(tokRect));
                    setColor(g, hostTheme.focusRing);
                    g.drawRect(kitui::draw::toIntRect(tokRect));
                } else if (isHov) {
                    setColor(g, { 255, 255, 255, 28 });
                    g.fillRect(kitui::draw::toIntRect(tokRect));
                    setColor(g, { 255, 255, 255, 160 });
                    g.drawRect(kitui::draw::toIntRect(tokRect));
                }

                const kit2d::Color col = paletteColorForSlot(slot);
                if (slot == "operatorTok") {
                    tr.drawTextBold(g, sv, cx, ly, codePx, col);
                } else {
                    tr.drawText(g, sv, cx, ly, codePx, col);
                }
            } else {
                tr.drawText(g, sv, cx, ly, codePx, pal.plain);
            }
            cx += tw;
        }
    }

    // Hover pill badge in top-right of snippet
    if (!hoveredLabel_.empty()) {
        const std::string pill = "Hover: " + hoveredLabel_;
        const float pw = tr.measureWidth(pill, uiPx - 1.0f) + 16.0f;
        const kitui::RectF pillRect { snipBox.right() - pw - 8.0f, snipBox.y + 6.0f, pw, 22.0f };
        setColor(g, hostTheme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(pillRect));
        setColor(g, hostTheme.panelBorder);
        g.drawRect(kitui::draw::toIntRect(pillRect));
        tr.drawTextFitted(g, pill, pillRect.x + 8.0f, pillRect.y + 4.0f, pw - 16.0f, uiPx - 1.0f, hostTheme.textPrimary);
    }

    // ------------------------------------------------------------------
    // 3. RIGHT SIDEBAR: Color Inspector & RGB + Brightness Sliders
    // ------------------------------------------------------------------
    setColor(g, hostTheme.surface);
    g.fillRect(kitui::draw::toIntRect(rightCol));
    setColor(g, hostTheme.border);
    g.drawRect(kitui::draw::toIntRect(rightCol));

    float rx = rightCol.x + 14.0f;
    float ry = rightCol.y + 14.0f;
    const float rw = rightCol.w - 28.0f;

    const std::string scopePrefix = (selectedScope_ == TargetScope::Ide)
        ? "IDE Element"
        : (std::string(languageDisplayName(activeLanguageId_)) + " Syntax");
    tr.drawTextFitted(g, scopePrefix, rx, ry, rw, uiPx - 1.0f, hostTheme.accent);
    ry += 18.0f;
    tr.drawTextFitted(g, selectedLabel_, rx, ry, rw, uiPx + 2.0f, hostTheme.textPrimary);
    ry += 28.0f;

    const kit2d::Color* selColPtr = resolveSelectedColor();
    const kit2d::Color curCol = selColPtr ? *selColPtr : kit2d::Color { 200, 200, 200, 255 };

    // Large color swatch + Hex
    const kitui::RectF bigSwatch { rx, ry, rw, 44.0f };
    setColor(g, curCol);
    g.fillRect(kitui::draw::toIntRect(bigSwatch));
    setColor(g, hostTheme.border);
    g.drawRect(kitui::draw::toIntRect(bigSwatch));
    ry = bigSwatch.bottom() + 8.0f;

    tr.drawTextFitted(g, colorToHex(curCol) + "   RGB(" +
        std::to_string(curCol.r) + ", " + std::to_string(curCol.g) + ", " + std::to_string(curCol.b) + ")",
        rx, ry, rw, uiPx - 1.0f, hostTheme.textSecondary);
    ry += 26.0f;

    // 4 Sliders: R, G, B, Brightness
    const char* sliderNames[4] = { "Red", "Green", "Blue", "Brightness" };
    const kit2d::Color sliderFills[4] = {
        { 239, 68, 68, 255 },
        { 74, 222, 128, 255 },
        { 96, 165, 250, 255 },
        { 245, 200, 92, 255 }
    };
    const int maxC = std::max({ curCol.r, curCol.g, curCol.b });
    const int sliderVals[4] = { curCol.r, curCol.g, curCol.b, maxC };

    for (int s = 0; s < 4; ++s) {
        tr.drawTextFitted(g, sliderNames[s], rx, ry, rw - 40.0f, uiPx - 1.0f, hostTheme.textPrimary);
        tr.drawTextFitted(g, std::to_string(sliderVals[s]), rx + rw - 32.0f, ry, 32.0f, uiPx - 1.0f, hostTheme.textSecondary);
        ry += 18.0f;

        const kitui::RectF track { rx, ry + 4.0f, rw, 8.0f };
        sliderTrackRects_[s] = track;
        setColor(g, hostTheme.background);
        g.fillRect(kitui::draw::toIntRect(track));
        setColor(g, hostTheme.border);
        g.drawRect(kitui::draw::toIntRect(track));

        const float frac = static_cast<float>(sliderVals[s]) / 255.0f;
        setColor(g, sliderFills[s]);
        g.fillRect(kitui::draw::toIntRect({ track.x + 1.0f, track.y + 1.0f, std::max(0.0f, (track.w - 2.0f) * frac), track.h - 2.0f }));

        // Crisp draggable thumb
        const float thumbX = track.x + frac * track.w;
        const kitui::RectF thumb { thumbX - 5.0f, track.y - 4.0f, 10.0f, 16.0f };
        setColor(g, draggingSlider_ == s ? hostTheme.focusRing : hostTheme.textPrimary);
        g.fillRect(kitui::draw::toIntRect(thumb));
        setColor(g, hostTheme.background);
        g.drawRect(kitui::draw::toIntRect(thumb));

        ry += 28.0f;
    }

    // Quick Swatches (2 rows x 6)
    ry += 6.0f;
    tr.drawTextFitted(g, "Quick Swatches", rx, ry, rw, uiPx - 1.0f, hostTheme.textSecondary);
    ry += 20.0f;

    static constexpr kit2d::Color kQuickSwatches[12] = {
        { 224, 138, 114, 255 }, { 248, 113, 113, 255 }, { 245, 200, 92,  255 },
        { 110, 212, 174, 255 }, { 56,  189, 248, 255 }, { 59,  122, 232, 255 },
        { 204, 174, 236, 255 }, { 206, 142, 198, 255 }, { 226, 230, 234, 255 },
        { 154, 162, 168, 255 }, { 32,  36,  37,  255 }, { 21,  26,  27,  255 },
    };
    const float swGap = 6.0f;
    const float swSz = (rw - swGap * 5.0f) / 6.0f;
    for (int i = 0; i < 12; ++i) {
        const int colIdx = i % 6;
        const int rowIdx = i / 6;
        const kitui::RectF sr {
            rx + static_cast<float>(colIdx) * (swSz + swGap),
            ry + static_cast<float>(rowIdx) * (swSz + swGap),
            swSz, swSz
        };
        swatchRects_[i] = sr;
        setColor(g, kQuickSwatches[i]);
        g.fillRect(kitui::draw::toIntRect(sr));
        setColor(g, hostTheme.border);
        g.drawRect(kitui::draw::toIntRect(sr));
    }

    // ------------------------------------------------------------------
    // 4. Dropdown Overlays (Load Theme / + Add Language)
    // ------------------------------------------------------------------
    if (loadMenuOpen_ && !loadMenuEntries_.empty()) {
        const float itemH = 26.0f;
        const float mw = 210.0f;
        const float mh = 8.0f + static_cast<float>(loadMenuEntries_.size()) * itemH;
        loadMenuRect_ = { loadBtnRect_.x, loadBtnRect_.bottom() + 4.0f, mw, mh };
        kitui::draw::drawElevation(g, hostTheme, loadMenuRect_, 5.0f);
        setColor(g, hostTheme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(loadMenuRect_));
        setColor(g, hostTheme.panelBorder);
        g.drawRect(kitui::draw::toIntRect(loadMenuRect_));
        float iy = loadMenuRect_.y + 4.0f;
        for (auto& e : loadMenuEntries_) {
            e.rect = { loadMenuRect_.x + 4.0f, iy, mw - 8.0f, itemH };
            if (hoveredLoadId_ == e.id) {
                setColor(g, hostTheme.surfaceSelected);
                g.fillRect(kitui::draw::toIntRect(e.rect));
            }
            tr.drawTextFitted(g, e.label, e.rect.x + 8.0f, iy + (itemH - uiLH) * 0.5f, e.rect.w - 16.0f, uiPx, hostTheme.textPrimary);
            iy += itemH;
        }
    }

    if (addLangMenuOpen_) {
        static constexpr std::pair<const char*, const char*> kAllLangs[] = {
            { "cpp", "C++" }, { "java", "Java" }, { "kotlin", "Kotlin" },
            { "python", "Python" }, { "rust", "Rust" }, { "typescript", "TypeScript" },
            { "go", "Go" }, { "cmake", "CMake" }
        };
        addLangMenuEntries_.clear();
        const float itemH = 26.0f;
        const float mw = 150.0f;
        const float mh = 8.0f + static_cast<float>(std::size(kAllLangs)) * itemH;
        addLangMenuRect_ = { addLangBtnRect_.x, addLangBtnRect_.bottom() + 4.0f, mw, mh };
        if (addLangMenuRect_.bottom() > viewport.bottom() - 8.0f) {
            addLangMenuRect_.y = addLangBtnRect_.y - mh - 4.0f;
        }
        kitui::draw::drawElevation(g, hostTheme, addLangMenuRect_, 5.0f);
        setColor(g, hostTheme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(addLangMenuRect_));
        setColor(g, hostTheme.panelBorder);
        g.drawRect(kitui::draw::toIntRect(addLangMenuRect_));
        float iy = addLangMenuRect_.y + 4.0f;
        for (const auto& [id, lbl] : kAllLangs) {
            const kitui::RectF er { addLangMenuRect_.x + 4.0f, iy, mw - 8.0f, itemH };
            addLangMenuEntries_.push_back({ id, lbl, er });
            if (hoveredAddLangId_ == id) {
                setColor(g, hostTheme.surfaceSelected);
                g.fillRect(kitui::draw::toIntRect(er));
            }
            tr.drawTextFitted(g, lbl, er.x + 8.0f, iy + (itemH - uiLH) * 0.5f, er.w - 16.0f, uiPx, hostTheme.textPrimary);
            iy += itemH;
        }
    }

    g.setClipRect(nullptr);
}

} // namespace codeblast
