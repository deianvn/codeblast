#include "LanguageAnalyzer.hpp"

#include <algorithm>
#include <cctype>

namespace codeblast {
namespace {

bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    return std::string(sv.substr(a, b - a));
}

std::vector<std::string> splitLines(std::string_view content) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= content.size()) {
        const auto nl = content.find('\n', start);
        if (nl == std::string_view::npos) {
            std::string s(content.substr(start));
            if (!s.empty() && s.back() == '\r') s.pop_back();
            lines.push_back(std::move(s));
            break;
        }
        std::string s(content.substr(start, nl - start));
        if (!s.empty() && s.back() == '\r') s.pop_back();
        lines.push_back(std::move(s));
        start = nl + 1;
    }
    return lines;
}

std::size_t countWord(std::string_view line, std::string_view word) {
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = line.find(word, pos)) != std::string_view::npos) {
        const bool lOk = (pos == 0) || !isIdentChar(line[pos - 1]);
        const bool rOk = (pos + word.size() >= line.size()) || !isIdentChar(line[pos + word.size()]);
        if (lOk && rOk) ++count;
        pos += word.size();
    }
    return count;
}

HealthLevel classifyHealth(std::size_t lineCount, std::size_t maxNesting) noexcept {
    if (lineCount >= 100 || maxNesting >= 6) return HealthLevel::SplitCandidate;
    if (lineCount >= 60 || maxNesting >= 4) return HealthLevel::Warning;
    return HealthLevel::Healthy;
}

ArchComponent& findOrCreateComp(
    std::vector<ArchComponent>& comps,
    const std::string& name,
    const std::string& badge,
    const std::filesystem::path& filePath
) {
    const std::string key = "comp:" + name;
    for (auto& c : comps) {
        if (c.id == key) {
            if (c.kindBadge == "MOD" && badge != "MOD") c.kindBadge = badge;
            return c;
        }
    }
    ArchComponent comp;
    comp.id = key;
    comp.name = name;
    comp.kindBadge = badge;
    comp.primaryFile = filePath;
    comps.push_back(std::move(comp));
    return comps.back();
}

void measureBraceBlock(
    const std::vector<std::string>& lines,
    std::size_t startIdx,
    std::size_t& endIdxOut,
    std::size_t& branchesOut,
    std::size_t& maxNestOut
) {
    int depth = 0;
    bool entered = false;
    maxNestOut = 0;
    branchesOut = 0;
    endIdxOut = startIdx;

    for (std::size_t j = startIdx; j < lines.size(); ++j) {
        const std::string_view cur = lines[j];
        bool inStr = false;
        for (std::size_t k = 0; k < cur.size(); ++k) {
            if (cur[k] == '"' && (k == 0 || cur[k - 1] != '\\')) inStr = !inStr;
            if (inStr) continue;
            if (cur[k] == '/' && k + 1 < cur.size() && cur[k + 1] == '/') break;
            if (cur[k] == '{') {
                ++depth;
                entered = true;
                if (depth > 1) maxNestOut = std::max<std::size_t>(maxNestOut, static_cast<std::size_t>(depth - 1));
            } else if (cur[k] == '}') {
                --depth;
            }
        }
        branchesOut += countWord(cur, "if") + countWord(cur, "for") + countWord(cur, "while") +
                       countWord(cur, "when") + countWord(cur, "case") + countWord(cur, "catch");
        endIdxOut = j;
        if (entered && depth <= 0) break;
    }
}

// ============================================================================
// 1. C / C++20 Analyzer
// ============================================================================

class CppLanguageAnalyzer final : public LanguageAnalyzer {
public:
    std::string languageId() const override { return "cpp"; }

    bool supportsFile(const std::filesystem::path& path) const override {
        const std::string ext = path.extension().string();
        return ext == ".hpp" || ext == ".h" || ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".c";
    }

    void analyzeFile(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchComponent>& componentsOut
    ) const override {
        ArchitectureAnalyzer::analyzeSourceText(filePath, content, componentsOut);
    }

    std::vector<OutlineSymbol> extractOutline(const std::vector<std::string>& lines) const override {
        return CompletionEngine::extractOutline(lines, kitui::CodeLanguage::Cpp);
    }

    std::vector<kitui::CompletionItem> builtinCompletions() const override {
        return {
            { "#include <>", "#include <>", "preprocessor", "INC" },
            { "#pragma once", "#pragma once", "header guard", "INC" },
            { "namespace", "namespace ", "keyword", "KW" },
            { "class", "class ", "keyword", "KW" },
            { "struct", "struct ", "keyword", "KW" },
            { "constexpr", "constexpr ", "keyword", "KW" },
            { "noexcept", "noexcept", "keyword", "KW" },
            { "override", "override", "keyword", "KW" },
            { "return", "return ", "keyword", "KW" },
            { "template", "template <typename T>", "snippet", "KW" },
            { "std::vector", "std::vector<>", "<vector>", "TY" },
            { "std::string", "std::string", "<string>", "TY" },
            { "std::string_view", "std::string_view", "<string_view>", "TY" },
            { "std::optional", "std::optional<>", "<optional>", "TY" },
            { "std::unique_ptr", "std::unique_ptr<>", "<memory>", "TY" },
            { "std::shared_ptr", "std::shared_ptr<>", "<memory>", "TY" },
            { "std::unordered_map", "std::unordered_map<, >", "<unordered_map>", "TY" },
            { "std::span", "std::span<>", "<span>", "TY" },
        };
    }

    std::optional<std::string> parseAddedImport(std::string_view diffPlusLine) const override {
        if (diffPlusLine.rfind("+#include", 0) != 0) return std::nullopt;
        const auto q1 = diffPlusLine.find_first_of("\"<");
        const auto q2 = diffPlusLine.find_last_of("\">");
        if (q1 == std::string_view::npos || q2 == std::string_view::npos || q2 <= q1 + 1) return std::nullopt;
        return std::filesystem::path(diffPlusLine.substr(q1 + 1, q2 - q1 - 1)).stem().string();
    }
};

// ============================================================================
// 2. Kotlin / Java Analyzer (Android, Compose, JVM)
// ============================================================================

class KotlinJavaLanguageAnalyzer final : public LanguageAnalyzer {
public:
    explicit KotlinJavaLanguageAnalyzer(std::string langId) : langId_(std::move(langId)) {}

    std::string languageId() const override { return langId_; }

    bool supportsFile(const std::filesystem::path& path) const override {
        const std::string ext = path.extension().string();
        if (langId_ == "kotlin") return ext == ".kt" || ext == ".kts";
        return ext == ".java";
    }

    void analyzeFile(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchComponent>& componentsOut
    ) const override {
        const auto lines = splitLines(content);
        std::vector<std::string> imports;
        std::string owner = filePath.stem().string();
        std::string badge = "MOD";

        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.rfind("import ", 0) == 0) {
                std::string imp = trim(t.substr(7));
                if (!imp.empty() && imp.back() == ';') imp.pop_back();
                const auto dot = imp.rfind('.');
                imports.push_back(dot == std::string::npos ? imp : imp.substr(dot + 1));
                continue;
            }
            for (const std::string_view kw : { "class ", "interface ", "object " }) {
                const auto pos = t.find(kw);
                if (pos != std::string::npos) {
                    std::size_t p = pos + kw.size();
                    while (p < t.size() && t[p] == ' ') ++p;
                    const std::size_t start = p;
                    while (p < t.size() && isIdentChar(t[p])) ++p;
                    if (p > start) {
                        owner = t.substr(start, p - start);
                        badge = (kw == "interface ") ? "INT" : (kw == "object " ? "OBJ" : "CLS");
                        findOrCreateComp(componentsOut, owner, badge, filePath);
                        break;
                    }
                }
            }
        }

        auto& comp = findOrCreateComp(componentsOut, owner, badge, filePath);
        comp.totalLines += lines.size();
        for (const auto& imp : imports) {
            if (std::find(comp.includes.begin(), comp.includes.end(), imp) == comp.includes.end()) {
                comp.includes.push_back(imp);
            }
        }

        // Extract functions: Kotlin `fun name(` or Java method `name(...) {`
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.empty() || t.rfind("//", 0) == 0) continue;

            std::string fnName;
            if (langId_ == "kotlin") {
                const auto fp = t.find("fun ");
                if (fp == std::string::npos) continue;
                std::size_t p = fp + 4;
                // Skip generic <T> if present
                if (p < t.size() && t[p] == '<') {
                    const auto gt = t.find('>', p);
                    if (gt != std::string::npos) p = gt + 1;
                }
                while (p < t.size() && t[p] == ' ') ++p;
                const auto lp = t.find('(', p);
                if (lp == std::string::npos || lp <= p) continue;
                fnName = trim(t.substr(p, lp - p));
            } else {
                const auto lp = t.find('(');
                if (lp == std::string::npos || t.find('{') == std::string::npos) continue;
                if (t.rfind("if", 0) == 0 || t.rfind("for", 0) == 0 || t.rfind("while", 0) == 0 || t.rfind("switch", 0) == 0) continue;
                std::size_t end = lp;
                while (end > 0 && t[end - 1] == ' ') --end;
                std::size_t start = end;
                while (start > 0 && isIdentChar(t[start - 1])) --start;
                if (end <= start) continue;
                fnName = t.substr(start, end - start);
            }

            std::size_t endIdx = i;
            std::size_t branches = 0;
            std::size_t maxNest = 0;
            if (t.find('{') != std::string::npos || (i + 1 < lines.size() && lines[i + 1].find('{') != std::string::npos)) {
                measureBraceBlock(lines, i, endIdx, branches, maxNest);
            }
            const std::size_t lc = (endIdx >= i) ? (endIdx - i + 1) : 1;
            comp.functions.push_back({
                fnName, filePath, i + 1, endIdx + 1, lc, branches, maxNest,
                DiffStatus::Unchanged, classifyHealth(lc, maxNest)
            });
            i = endIdx;
        }
    }

    std::vector<OutlineSymbol> extractOutline(const std::vector<std::string>& lines) const override {
        std::vector<OutlineSymbol> out;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.rfind("class ", 0) == 0 || t.find(" class ") != std::string::npos) {
                out.push_back({ t, "CLS", i + 1 });
            } else if (t.rfind("interface ", 0) == 0) {
                out.push_back({ t, "INT", i + 1 });
            } else if (langId_ == "kotlin" && (t.rfind("fun ", 0) == 0 || t.find(" fun ") != std::string::npos)) {
                out.push_back({ t, "FN", i + 1 });
            }
        }
        return out;
    }

    std::vector<kitui::CompletionItem> builtinCompletions() const override {
        if (langId_ == "kotlin") {
            return {
                { "fun", "fun name() {\n    \n}", "Kotlin function", "KW" },
                { "data class", "data class Name()", "Kotlin data class", "KW" },
                { "sealed interface", "sealed interface ", "Kotlin sealed", "KW" },
                { "suspend fun", "suspend fun ", "Coroutine", "KW" },
                { "StateFlow", "StateFlow<>", "kotlinx.coroutines", "TY" },
                { "@Composable", "@Composable", "Jetpack Compose", "INC" },
            };
        }
        return {
            { "public class", "public class ", "Java class", "KW" },
            { "public void", "public void ", "Java method", "KW" },
            { "@Override", "@Override", "Annotation", "INC" },
        };
    }

    std::optional<std::string> parseAddedImport(std::string_view diffPlusLine) const override {
        if (diffPlusLine.rfind("+import ", 0) != 0) return std::nullopt;
        std::string imp = trim(diffPlusLine.substr(8));
        if (!imp.empty() && imp.back() == ';') imp.pop_back();
        const auto dot = imp.rfind('.');
        return dot == std::string::npos ? imp : imp.substr(dot + 1);
    }

private:
    std::string langId_;
};

// ============================================================================
// 3. Python Analyzer (indentation-based blocks)
// ============================================================================

class PythonLanguageAnalyzer final : public LanguageAnalyzer {
public:
    std::string languageId() const override { return "python"; }

    bool supportsFile(const std::filesystem::path& path) const override {
        const std::string ext = path.extension().string();
        return ext == ".py" || ext == ".pyi";
    }

    void analyzeFile(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchComponent>& componentsOut
    ) const override {
        const auto lines = splitLines(content);
        std::string owner = filePath.stem().string();
        std::string badge = "MOD";
        std::vector<std::string> imports;

        auto leadingSpaces = [](std::string_view s) -> std::size_t {
            std::size_t n = 0;
            for (const char c : s) {
                if (c == ' ') ++n;
                else if (c == '\t') n += 4;
                else break;
            }
            return n;
        };

        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.rfind("import ", 0) == 0) {
                imports.push_back(trim(t.substr(7)));
            } else if (t.rfind("from ", 0) == 0) {
                const auto impPos = t.find(" import ");
                if (impPos != std::string::npos) {
                    const std::string mod = trim(t.substr(5, impPos - 5));
                    const auto dot = mod.rfind('.');
                    imports.push_back(dot == std::string::npos ? mod : mod.substr(dot + 1));
                }
            } else if (t.rfind("class ", 0) == 0) {
                std::size_t p = 6;
                while (p < t.size() && isIdentChar(t[p])) ++p;
                if (p > 6) {
                    owner = t.substr(6, p - 6);
                    badge = "CLS";
                    findOrCreateComp(componentsOut, owner, badge, filePath);
                }
            }
        }

        auto& comp = findOrCreateComp(componentsOut, owner, badge, filePath);
        comp.totalLines += lines.size();
        for (const auto& imp : imports) {
            if (std::find(comp.includes.begin(), comp.includes.end(), imp) == comp.includes.end()) {
                comp.includes.push_back(imp);
            }
        }

        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            const bool isAsync = (t.rfind("async def ", 0) == 0);
            if (!isAsync && t.rfind("def ", 0) != 0) continue;
            const std::size_t nameStart = isAsync ? 10 : 4;
            const auto lp = t.find('(', nameStart);
            if (lp == std::string::npos) continue;
            const std::string fnName = trim(t.substr(nameStart, lp - nameStart));
            const std::size_t baseIndent = leadingSpaces(lines[i]);

            std::size_t endIdx = i;
            std::size_t branches = 0;
            std::size_t maxNest = 0;
            for (std::size_t j = i + 1; j < lines.size(); ++j) {
                const std::string jt = trim(lines[j]);
                if (jt.empty() || jt[0] == '#') continue;
                const std::size_t ind = leadingSpaces(lines[j]);
                if (ind <= baseIndent) break;
                endIdx = j;
                const std::size_t relNest = (ind - baseIndent) / 4;
                if (relNest > 1) maxNest = std::max(maxNest, relNest - 1);
                branches += countWord(jt, "if") + countWord(jt, "elif") + countWord(jt, "for") +
                            countWord(jt, "while") + countWord(jt, "except");
            }
            const std::size_t lc = endIdx - i + 1;
            comp.functions.push_back({
                fnName, filePath, i + 1, endIdx + 1, lc, branches, maxNest,
                DiffStatus::Unchanged, classifyHealth(lc, maxNest)
            });
        }
    }

    std::vector<OutlineSymbol> extractOutline(const std::vector<std::string>& lines) const override {
        std::vector<OutlineSymbol> out;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const std::string t = trim(lines[i]);
            if (t.rfind("class ", 0) == 0) out.push_back({ t, "CLS", i + 1 });
            else if (t.rfind("def ", 0) == 0 || t.rfind("async def ", 0) == 0) out.push_back({ t, "FN", i + 1 });
        }
        return out;
    }

    std::vector<kitui::CompletionItem> builtinCompletions() const override {
        return {
            { "def", "def name():\n    ", "Python function", "KW" },
            { "async def", "async def name():\n    ", "Async function", "KW" },
            { "class", "class Name:\n    ", "Python class", "KW" },
            { "dataclass", "@dataclass", "dataclasses", "INC" },
        };
    }

    std::optional<std::string> parseAddedImport(std::string_view diffPlusLine) const override {
        if (diffPlusLine.rfind("+import ", 0) == 0) return trim(diffPlusLine.substr(8));
        if (diffPlusLine.rfind("+from ", 0) == 0) {
            const auto imp = diffPlusLine.find(" import ");
            if (imp != std::string_view::npos) return trim(diffPlusLine.substr(6, imp - 6));
        }
        return std::nullopt;
    }
};

} // namespace

LanguageAnalyzerRegistry& LanguageAnalyzerRegistry::instance() {
    static LanguageAnalyzerRegistry reg;
    return reg;
}

LanguageAnalyzerRegistry::LanguageAnalyzerRegistry() {
    registerBuiltins();
}

void LanguageAnalyzerRegistry::registerBuiltins() {
    registerAnalyzer(std::make_shared<CppLanguageAnalyzer>());
    registerAnalyzer(std::make_shared<KotlinJavaLanguageAnalyzer>("kotlin"));
    registerAnalyzer(std::make_shared<KotlinJavaLanguageAnalyzer>("java"));
    registerAnalyzer(std::make_shared<PythonLanguageAnalyzer>());
}

void LanguageAnalyzerRegistry::registerAnalyzer(std::shared_ptr<LanguageAnalyzer> analyzer) {
    if (!analyzer) return;
    analyzers_.push_back(std::move(analyzer));
}

const LanguageAnalyzer* LanguageAnalyzerRegistry::findForFile(const std::filesystem::path& filePath) const noexcept {
    for (const auto& a : analyzers_) {
        if (a->supportsFile(filePath)) return a.get();
    }
    return nullptr;
}

const LanguageAnalyzer* LanguageAnalyzerRegistry::findByLanguageId(std::string_view langId) const noexcept {
    for (const auto& a : analyzers_) {
        if (a->languageId() == langId) return a.get();
    }
    return nullptr;
}

bool LanguageAnalyzerRegistry::supportsAnyFile(const std::filesystem::path& filePath) const noexcept {
    return findForFile(filePath) != nullptr;
}

} // namespace codeblast
