#include "codeblast/PluginApi.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

struct K8sResource {
    std::string id;
    std::string kind; // Deployment, Service, Ingress, StatefulSet, CronJob, ConfigMap
    std::string name;
    std::string replicas;
    std::string image;
    std::string selectorApp;
    std::string targetService;
    std::string manifestPath;
};

std::string trim(std::string_view sv) {
    std::size_t a = 0;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1]))) --b;
    std::string out(sv.substr(a, b - a));
    if (out.size() >= 2 && ((out.front() == '"' && out.back() == '"') || (out.front() == '\'' && out.back() == '\''))) {
        out = out.substr(1, out.size() - 2);
    }
    return out;
}

bool isSkipDir(const std::string& name) noexcept {
    return name.empty() || name[0] == '.' || name == "build" || name == "node_modules" || name == "third_party";
}

void parseK8sYamlDocument(
    const std::string& docText,
    const std::filesystem::path& filePath,
    std::vector<K8sResource>& out
) {
    std::istringstream iss(docText);
    std::string line;
    K8sResource res;
    res.manifestPath = filePath.string();
    bool hasApiVersion = false;
    bool inMetadata = false;
    bool inSelector = false;

    while (std::getline(iss, line)) {
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        const std::string t = trim(line);
        if (t.empty()) continue;

        const bool topLevel = !line.empty() && !std::isspace(static_cast<unsigned char>(line[0]));
        if (topLevel) {
            inMetadata = (t == "metadata:");
            inSelector = false;
        }
        if (t == "selector:" || t == "matchLabels:") {
            inSelector = true;
            continue;
        }

        const auto colon = t.find(':');
        if (colon == std::string::npos) continue;
        const std::string key = trim(std::string_view(t).substr(0, colon));
        const std::string val = trim(std::string_view(t).substr(colon + 1));

        if (topLevel && key == "apiVersion" && !val.empty()) hasApiVersion = true;
        else if (topLevel && key == "kind" && !val.empty()) res.kind = val;
        else if (inMetadata && key == "name" && res.name.empty() && !val.empty()) res.name = val;
        else if (key == "replicas" && !val.empty()) res.replicas = val;
        else if (key == "image" && res.image.empty() && !val.empty()) res.image = val;
        else if (inSelector && key == "app" && res.selectorApp.empty() && !val.empty()) res.selectorApp = val;
        else if (key == "serviceName" && !val.empty()) res.targetService = val;
        else if (key == "name" && res.kind == "Ingress" && !inMetadata && res.targetService.empty() && !val.empty()) {
            res.targetService = val;
        }
    }

    if (hasApiVersion && !res.kind.empty() && !res.name.empty()) {
        res.id = "k8s:" + res.kind + "/" + res.name;
        out.push_back(std::move(res));
    }
}

void k8sDiscoverWorkspace(
    const char* workspaceRoot,
    CodeBlastEmitArchNodeFn emitNode,
    CodeBlastEmitArchEdgeFn emitEdge,
    void* userData
) {
    if (!workspaceRoot || !emitNode) return;
    std::error_code ec;
    const std::filesystem::path root(workspaceRoot);
    if (!std::filesystem::is_directory(root, ec)) return;

    std::vector<K8sResource> resources;
    std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->is_directory(ec)) {
            if (isSkipDir(it->path().filename().string())) it.disable_recursion_pending();
            continue;
        }
        const std::string ext = it->path().extension().string();
        if (ext != ".yaml" && ext != ".yml") continue;

        std::ifstream ifs(it->path(), std::ios::binary);
        if (!ifs.is_open()) continue;
        std::ostringstream oss;
        oss << ifs.rdbuf();
        const std::string full = oss.str();

        // Split multi-document YAML on "---"
        std::size_t pos = 0;
        while (pos < full.size()) {
            const auto sep = full.find("\n---", pos);
            const std::string doc = (sep == std::string::npos) ? full.substr(pos) : full.substr(pos, sep - pos);
            parseK8sYamlDocument(doc, it->path(), resources);
            if (sep == std::string::npos) break;
            pos = sep + 4;
        }
    }

    std::unordered_map<std::string, std::string> deploymentByName;
    std::unordered_map<std::string, std::string> serviceByName;

    for (const auto& r : resources) {
        if (r.kind == "Deployment" || r.kind == "StatefulSet") deploymentByName[r.name] = r.id;
        if (r.kind == "Service") serviceByName[r.name] = r.id;

        const std::string versionStr = !r.replicas.empty() ? ("replicas: " + r.replicas) : r.kind;
        std::string details = "K8s " + r.kind;
        if (!r.image.empty()) details += "  |  image: " + r.image;
        if (!r.selectorApp.empty()) details += "  |  selector: app=" + r.selectorApp;

        const std::string category = "K8s " + r.kind;
        const CodeBlastArchNode node {
            r.id.c_str(),
            r.name.c_str(),
            "K8S",
            category.c_str(),
            versionStr.c_str(),
            r.manifestPath.c_str(),
            details.c_str()
        };
        emitNode(&node, userData);
    }

    if (emitEdge) {
        for (const auto& r : resources) {
            if (r.kind == "Service" && !r.selectorApp.empty()) {
                if (const auto itDep = deploymentByName.find(r.selectorApp); itDep != deploymentByName.end()) {
                    const CodeBlastArchEdge edge { r.id.c_str(), itDep->second.c_str(), "k8s selector" };
                    emitEdge(&edge, userData);
                }
            } else if (r.kind == "Ingress" && !r.targetService.empty()) {
                if (const auto itSvc = serviceByName.find(r.targetService); itSvc != serviceByName.end()) {
                    const CodeBlastArchEdge edge { r.id.c_str(), itSvc->second.c_str(), "k8s ingress" };
                    emitEdge(&edge, userData);
                }
            }
        }
    }
}

const CodeBlastArchPlugin kK8sPlugin {
    "arch_kubernetes",
    "Kubernetes",
    &k8sDiscoverWorkspace
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast Kubernetes Architecture Discovery Plugin",
    "1.0.0",
    nullptr,
    &kK8sPlugin,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
