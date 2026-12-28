#include "PluginManager.hpp"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace codeblast {
namespace {

bool isPluginLibraryPath(const std::filesystem::path& p) {
    const std::string ext = p.extension().string();
#if defined(_WIN32)
    return ext == ".dll";
#elif defined(__APPLE__)
    return ext == ".dylib" || ext == ".so";
#else
    return ext == ".so";
#endif
}

std::vector<std::string> splitCsv(const char* csv) {
    std::vector<std::string> out;
    if (!csv) return out;
    std::string_view sv(csv);
    std::size_t pos = 0;
    while (pos < sv.size()) {
        const auto comma = sv.find(',', pos);
        const auto tok = (comma == std::string_view::npos) ? sv.substr(pos) : sv.substr(pos, comma - pos);
        if (!tok.empty()) out.emplace_back(tok);
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return out;
}

void closeNativeLib(void* handle) noexcept {
    if (!handle) return;
#if defined(_WIN32)
    ::FreeLibrary(static_cast<HMODULE>(handle));
#else
    ::dlclose(handle);
#endif
}

} // namespace

PluginManager::~PluginManager() {
    unloadAll();
}

void PluginManager::unloadAll() {
    for (auto& p : plugins_) {
        closeNativeLib(p.nativeHandle);
        p.nativeHandle = nullptr;
    }
    plugins_.clear();
}

bool PluginManager::loadPluginFile(const std::filesystem::path& libraryPath) {
#if defined(_WIN32)
    HMODULE h = ::LoadLibraryA(libraryPath.string().c_str());
    if (!h) return false;
    auto entry = reinterpret_cast<CodeBlastPluginEntryFn>(::GetProcAddress(h, CODEBLAST_PLUGIN_ENTRY_SYMBOL));
    void* rawHandle = static_cast<void*>(h);
#else
    void* rawHandle = ::dlopen(libraryPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!rawHandle) return false;
    auto entry = reinterpret_cast<CodeBlastPluginEntryFn>(::dlsym(rawHandle, CODEBLAST_PLUGIN_ENTRY_SYMBOL));
#endif

    if (!entry) {
        closeNativeLib(rawHandle);
        return false;
    }
    const CodeBlastPluginDescriptor* desc = entry();
    if (!desc || desc->abiVersion != CODEBLAST_PLUGIN_ABI_VERSION) {
        closeNativeLib(rawHandle);
        return false;
    }

    LoadedPlugin lp;
    lp.libraryPath = libraryPath;
    lp.nativeHandle = rawHandle;
    lp.descriptor = desc;
    if (desc->languagePlugin) {
        lp.extensions = splitCsv(desc->languagePlugin->extensionsCsv);
    }
    plugins_.push_back(std::move(lp));
    return true;
}

std::size_t PluginManager::loadFromDirectory(const std::filesystem::path& pluginsDir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(pluginsDir, ec)) return 0;

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsDir, ec)) {
        if (ec) break;
        if (entry.is_regular_file(ec) && isPluginLibraryPath(entry.path())) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    std::size_t loaded = 0;
    for (const auto& f : files) {
        if (loadPluginFile(f)) ++loaded;
    }
    return loaded;
}

const CodeBlastLanguagePlugin* PluginManager::findLanguagePluginById(std::string_view languageId) const noexcept {
    for (const auto& p : plugins_) {
        if (p.descriptor && p.descriptor->languagePlugin &&
            p.descriptor->languagePlugin->languageId &&
            languageId == p.descriptor->languagePlugin->languageId) {
            return p.descriptor->languagePlugin;
        }
    }
    return nullptr;
}

const CodeBlastLanguagePlugin* PluginManager::findLanguagePluginForFile(const std::filesystem::path& path) const noexcept {
    const std::string ext = path.extension().string();
    if (ext.empty()) return nullptr;
    for (const auto& p : plugins_) {
        if (!p.descriptor || !p.descriptor->languagePlugin) continue;
        if (std::find(p.extensions.begin(), p.extensions.end(), ext) != p.extensions.end()) {
            return p.descriptor->languagePlugin;
        }
    }
    return nullptr;
}

std::vector<kitui::TextStyleSpan> PluginManager::highlightLine(
    const CodeBlastLanguagePlugin& plugin,
    std::string_view line
) const {
    std::vector<kitui::TextStyleSpan> out;
    if (!plugin.highlightLine || line.empty()) return out;

    auto emit = [](const CodeBlastStyleSpan* s, void* ud) {
        if (!s || !ud) return;
        auto* vec = static_cast<std::vector<kitui::TextStyleSpan>*>(ud);
        vec->push_back({
            s->startCol,
            s->length,
            kit2d::Color { s->r, s->g, s->b, s->a },
            std::nullopt,
            s->underline != 0
        });
    };
    plugin.highlightLine(line.data(), line.size(), emit, &out);
    return out;
}

std::optional<std::pair<kitui::TextPos, kitui::TextPos>> PluginManager::selectOnDoubleClick(
    const CodeBlastLanguagePlugin& plugin,
    const std::vector<std::string>& lines,
    kitui::TextPos clickedPos
) const {
    if (!plugin.selectOnDoubleClick || lines.empty()) return std::nullopt;
    std::vector<const char*> ptrs;
    ptrs.reserve(lines.size());
    for (const auto& l : lines) ptrs.push_back(l.c_str());

    CodeBlastRange range {};
    if (plugin.selectOnDoubleClick(ptrs.data(), ptrs.size(), clickedPos.line, clickedPos.col, &range) == 0) {
        return std::nullopt;
    }
    return std::make_pair(
        kitui::TextPos { range.startLine, range.startCol },
        kitui::TextPos { range.endLine, range.endCol }
    );
}

namespace {

int completionMatchRank(std::string_view candidate, std::string_view prefix) {
    if (prefix.empty()) return 10;
    if (candidate == prefix) return 400;
    if (candidate.rfind(prefix, 0) == 0) return 300;
    auto toLow = [](std::string_view sv) {
        std::string s;
        s.reserve(sv.size());
        for (char c : sv) s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        return s;
    };
    const std::string cLow = toLow(candidate);
    const std::string pLow = toLow(prefix);
    if (cLow.rfind(pLow, 0) == 0) return 200;
    if (cLow.find(pLow) != std::string::npos) return 100;
    return 50;
}

void sortCompletionsByPriority(std::vector<kitui::CompletionItem>& items, std::string_view prefix) {
    std::stable_sort(items.begin(), items.end(), [&](const kitui::CompletionItem& a, const kitui::CompletionItem& b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        const int ra = completionMatchRank(a.label, prefix);
        const int rb = completionMatchRank(b.label, prefix);
        if (ra != rb) return ra > rb;
        return a.label < b.label;
    });
}

} // namespace

std::vector<kitui::CompletionItem> PluginManager::completionsFor(
    const CodeBlastLanguagePlugin& plugin,
    std::string_view prefix
) const {
    return completionsForContext(plugin, {}, {}, prefix);
}

std::vector<kitui::CompletionItem> PluginManager::completionsForContext(
    const CodeBlastLanguagePlugin& plugin,
    const std::vector<std::string>& lines,
    kitui::TextPos cursor,
    std::string_view prefix
) const {
    std::vector<kitui::CompletionItem> out;
    const std::string prefStr(prefix);

    auto emit = [](const CodeBlastCompletion* c, void* ud) {
        if (!c || !ud || !c->label) return;
        auto* vec = static_cast<std::vector<kitui::CompletionItem>*>(ud);
        vec->push_back({
            c->label,
            c->insertText ? c->insertText : c->label,
            c->detail ? c->detail : "",
            c->kindBadge ? c->kindBadge : "",
            static_cast<int>(c->priority)
        });
    };

    if (plugin.completeInContext && !lines.empty()) {
        std::vector<const char*> ptrs;
        ptrs.reserve(lines.size());
        for (const auto& l : lines) ptrs.push_back(l.c_str());
        plugin.completeInContext(ptrs.data(), ptrs.size(), cursor.line, cursor.col, prefStr.c_str(), emit, &out);
    } else if (plugin.complete) {
        plugin.complete(prefStr.c_str(), emit, &out);
    }

    sortCompletionsByPriority(out, prefix);
    return out;
}

void PluginManager::runArchitecturePlugins(
    const std::filesystem::path& workspaceRoot,
    ArchitectureGraph& graph
) const {
    const std::string rootStr = workspaceRoot.string();

    struct Collector {
        ArchitectureGraph* graph;
        std::string pluginName;
    };

    for (const auto& p : plugins_) {
        if (!p.descriptor || !p.descriptor->archPlugin || !p.descriptor->archPlugin->discoverWorkspace) {
            continue;
        }
        Collector col { &graph, p.descriptor->archPlugin->displayName ? p.descriptor->archPlugin->displayName : "Plugin" };

        auto onNode = [](const CodeBlastArchNode* n, void* ud) {
            if (!n || !ud || !n->name) return;
            auto* c = static_cast<Collector*>(ud);
            ArchDependency dep;
            dep.id = n->id ? n->id : ("plugin:" + std::string(n->name));
            dep.name = n->name;
            dep.version = n->version ? n->version : "";
            dep.buildSystem = c->pluginName;
            dep.sourceKind = n->category ? n->category : "Plugin";
            dep.repoUrl = n->repoUrl ? n->repoUrl : "";
            dep.details = n->details ? n->details : "";
            c->graph->dependencies.push_back(std::move(dep));

            // Also add as an external system chip if it represents infra (e.g. Kubernetes)
            bool seenExt = false;
            for (const auto& e : c->graph->externalSystems) {
                if (e.name == c->pluginName) { seenExt = true; break; }
            }
            if (!seenExt) {
                c->graph->externalSystems.push_back({
                    c->pluginName,
                    n->kindBadge ? n->kindBadge : "INFRA",
                    n->repoUrl ? std::filesystem::path(n->repoUrl).filename().string() : ""
                });
            }
        };

        auto onEdge = [](const CodeBlastArchEdge* e, void* ud) {
            if (!e || !ud || !e->fromId || !e->toId) return;
            auto* c = static_cast<Collector*>(ud);
            c->graph->edges.push_back({
                e->fromId,
                e->toId,
                e->label ? e->label : "plugin",
                false,
                DiffStatus::Unchanged
            });
        };

        p.descriptor->archPlugin->discoverWorkspace(rootStr.c_str(), onNode, onEdge, &col);
    }
}

std::vector<PluginDiagnostic> PluginManager::runDiagnosticsPlugins(
    const std::filesystem::path& filePath,
    const std::vector<std::string>& lines
) const {
    std::vector<PluginDiagnostic> out;
    if (lines.empty()) return out;

    const std::string pathStr = filePath.string();
    std::vector<const char*> ptrs;
    ptrs.reserve(lines.size());
    for (const auto& l : lines) ptrs.push_back(l.c_str());

    struct DiagCollector {
        std::vector<PluginDiagnostic>* out;
        std::string pluginName;
        std::string fallbackPath;
    };

    for (const auto& p : plugins_) {
        if (!p.descriptor || !p.descriptor->diagnosticsPlugin || !p.descriptor->diagnosticsPlugin->analyzeFile) {
            continue;
        }
        DiagCollector col {
            &out,
            p.descriptor->diagnosticsPlugin->displayName ? p.descriptor->diagnosticsPlugin->displayName : "Analyzer",
            pathStr
        };

        auto onDiag = [](const CodeBlastDiagnostic* d, void* ud) {
            if (!d || !ud || !d->message) return;
            auto* c = static_cast<DiagCollector*>(ud);
            PluginDiagnostic pd;
            pd.filePath = (d->filePath && *d->filePath) ? d->filePath : c->fallbackPath;
            pd.oneBasedLine = std::max<std::size_t>(1, d->oneBasedLine);
            pd.oneBasedCol = std::max<std::size_t>(1, d->oneBasedCol);
            pd.severity = (d->severity >= 2) ? kitui::DiagnosticSeverity::Error : kitui::DiagnosticSeverity::Warning;
            pd.ruleId = d->ruleId ? d->ruleId : "CB-ISSUE";
            pd.symbolName = d->symbolName ? d->symbolName : "";
            pd.message = d->message;
            pd.fixHint = d->fixHint ? d->fixHint : "";
            pd.pluginName = c->pluginName;
            c->out->push_back(std::move(pd));
        };

        p.descriptor->diagnosticsPlugin->analyzeFile(pathStr.c_str(), ptrs.data(), ptrs.size(), onDiag, &col);
    }
    return out;
}

std::vector<const CodeBlastAiAgentPlugin*> PluginManager::aiAgentPlugins() const {
    std::vector<const CodeBlastAiAgentPlugin*> out;
    for (const auto& p : plugins_) {
        if (p.descriptor && p.descriptor->aiAgentPlugin) {
            out.push_back(p.descriptor->aiAgentPlugin);
        }
    }
    return out;
}

const CodeBlastAiAgentPlugin* PluginManager::findAiAgentPluginById(std::string_view agentId) const noexcept {
    for (const auto& p : plugins_) {
        if (p.descriptor && p.descriptor->aiAgentPlugin &&
            p.descriptor->aiAgentPlugin->agentId &&
            agentId == p.descriptor->aiAgentPlugin->agentId) {
            return p.descriptor->aiAgentPlugin;
        }
    }
    return nullptr;
}

} // namespace codeblast
