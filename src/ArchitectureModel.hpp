#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace codeblast {

enum class DiffStatus : std::uint8_t {
    Unchanged = 0,
    Modified,
    Added,
    Removed,
};

enum class HealthLevel : std::uint8_t {
    Healthy = 0,
    Warning,        // >= 60 lines or nesting >= 4
    SplitCandidate, // >= 100 lines or nesting >= 6
};

struct ArchFunction {
    std::string name;
    std::filesystem::path filePath;
    std::size_t startLine { 1 }; // 1-based
    std::size_t endLine { 1 };   // 1-based inclusive
    std::size_t lineCount { 0 };
    std::size_t branchCount { 0 };
    std::size_t maxNesting { 0 };
    DiffStatus diffStatus { DiffStatus::Unchanged };
    HealthLevel health { HealthLevel::Healthy };
};

struct ArchComponent {
    std::string id;         // stable key (e.g. "comp:IdeApp")
    std::string name;       // display name ("IdeApp")
    std::string kindBadge;  // "CLS", "STR", "MOD", "INT", "OBJ"
    std::string moduleId;   // owning module ("mod:src" or "mod:local_utils")
    std::filesystem::path primaryFile;
    std::size_t totalLines { 0 };
    std::size_t maxFunctionLines { 0 };
    std::size_t splitCandidateCount { 0 };
    bool inCycle { false };
    DiffStatus diffStatus { DiffStatus::Unchanged };
    std::vector<ArchFunction> functions;
    std::vector<std::string> includes;
};

struct ArchEdge {
    std::string fromId;
    std::string toId;
    std::string reason; // e.g., "#include" or "import"
    bool isCyclic { false };
    DiffStatus diffStatus { DiffStatus::Unchanged };
};

struct ArchDependency {
    std::string id;
    std::string name;        // e.g. "kit2d", "kitfs", "SDL3"
    std::string version;     // e.g. "v0.9", "0.8", ""
    std::string buildSystem; // "CMake", "Gradle", "Cargo", "Maven", "Git Submodule"
    std::string sourceKind;  // "FetchContent", "find_package", "Submodule", "add_subdirectory", "Gradle"
    std::string repoUrl;     // e.g. "https://github.com/deianvn/kit2d"
    std::string details;     // extra context or local path
};

struct ArchExternalSystem {
    std::string name;     // e.g. "SMB / CIFS", "WebDAV / HTTP", "TCP / IP", "Kafka", "REST API"
    std::string category; // "Protocol", "Network", "Messaging", "Storage", "Media", "Hardware"
    std::string evidence; // file where detected
};

struct ArchModule {
    std::string id;
    std::string name; // e.g. "player", "ui", "Local Utils"
    bool isUtilsGroup { false };
    std::vector<std::string> componentIds;
    std::size_t totalLines { 0 };
    std::size_t totalFunctions { 0 };
    std::size_t splitCandidates { 0 };
    DiffStatus diffStatus { DiffStatus::Unchanged };
};

struct ArchModuleEdge {
    std::string fromModId;
    std::string toModId;
    std::size_t weight { 1 };
    bool isCyclic { false };
    DiffStatus diffStatus { DiffStatus::Unchanged };
};

struct ArchProject {
    std::string id;          // e.g. "proj:movieblast"
    std::string name;        // e.g. "movieblast"
    std::filesystem::path rootPath;
    std::string buildSystem; // "CMake", "Gradle", "Cargo", "Maven", "Node", "Python", "Go"
    std::size_t fileCount { 0 };
    std::size_t depCount { 0 };
    std::vector<std::string> depNames;
};

struct ArchProjectEdge {
    std::string fromProjectId;
    std::string toProjectId;
    std::string reason;
};

struct ArchInsight {
    HealthLevel severity { HealthLevel::Warning };
    std::string tag;         // "SPLIT", "CYCLE", "NEW EDGE", "LONG"
    std::string message;
    std::string componentId;
    std::filesystem::path filePath;
    std::size_t line { 1 };
};

struct ArchitectureGraph {
    std::filesystem::path workspaceRoot;
    std::string appName;
    std::string buildSystem { "Project" };
    bool isMultiProject { false };

    std::vector<ArchProject> projects;
    std::vector<ArchProjectEdge> projectEdges;

    std::vector<ArchDependency> dependencies;
    std::vector<ArchExternalSystem> externalSystems;
    std::vector<ArchModule> modules;
    std::vector<ArchModuleEdge> moduleEdges;

    std::vector<ArchComponent> components;
    std::vector<ArchEdge> edges;
    std::vector<ArchInsight> insights;

    std::size_t totalFiles { 0 };
    std::size_t changedComponents { 0 };
    std::size_t removedComponents { 0 };
    std::size_t newEdges { 0 };
    std::size_t removedEdges { 0 };
    std::size_t splitCandidates { 0 };
    std::size_t cycleEdges { 0 };

    const ArchComponent* findComponent(std::string_view id) const noexcept;
    const ArchModule* findModule(std::string_view id) const noexcept;
    const ArchDependency* findDependency(std::string_view id) const noexcept;
};

// Scans a workspace (build files, dependencies, external protocols, modules, classes,
// functions, and optional git HEAD diff) into an ArchitectureGraph.
class ArchitectureAnalyzer {
public:
    static ArchitectureGraph analyzeWorkspace(
        const std::filesystem::path& workspaceRoot,
        bool includeGitDiff = true
    );

    // Pure single-file C++ analyzer helper (used by CppLanguageAnalyzer and unit tests).
    static void analyzeSourceText(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchComponent>& componentsOut
    );

    static void buildDependenciesAndInsights(ArchitectureGraph& graph);
    static void buildModules(ArchitectureGraph& graph);
    static void parseBuildDependencies(const std::filesystem::path& workspaceRoot, ArchitectureGraph& graph);
    static void detectExternalSystems(
        const std::filesystem::path& filePath,
        std::string_view content,
        std::vector<ArchExternalSystem>& out
    );
};

} // namespace codeblast
