#include "CompletionEngine.hpp"

#include "LanguageAnalyzer.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_set>

namespace codeblast {
namespace {

bool isIdentChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

bool isIdentStart(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) != 0 || c == '_';
}

std::string toLowerStr(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

// Returns match score (higher = better), or 0 if no match.
int matchScore(std::string_view candidate, std::string_view prefix) {
    if (prefix.empty()) return 10;
    const std::string candLow = toLowerStr(candidate);
    const std::string prefLow = toLowerStr(prefix);

    if (candidate == prefix) return 1000;
    if (candidate.rfind(prefix, 0) == 0) return 500 - static_cast<int>(candidate.size());
    if (candLow.rfind(prefLow, 0) == 0) return 400 - static_cast<int>(candidate.size());

    // Substring match
    if (candLow.find(prefLow) != std::string::npos) {
        return 250 - static_cast<int>(candidate.size());
    }

    // Subsequence fuzzy match
    std::size_t pi = 0;
    for (const char c : candLow) {
        if (pi < prefLow.size() && c == prefLow[pi]) ++pi;
    }
    if (pi == prefLow.size()) {
        return 100 - static_cast<int>(candidate.size());
    }
    return 0;
}

std::string trimLeft(std::string_view sv) {
    std::size_t i = 0;
    while (i < sv.size() && (sv[i] == ' ' || sv[i] == '\t')) ++i;
    return std::string(sv.substr(i));
}

} // namespace

std::vector<std::string> CompletionEngine::extractIdentifiers(const std::vector<std::string>& lines) {
    std::unordered_set<std::string> seen;
    std::vector<std::string> out;
    for (const auto& line : lines) {
        std::size_t i = 0;
        const std::size_t n = line.size();
        while (i < n) {
            if (isIdentStart(line[i])) {
                const std::size_t start = i++;
                while (i < n && isIdentChar(line[i])) ++i;
                const std::size_t len = i - start;
                if (len >= 3 && len <= 64) {
                    std::string word = line.substr(start, len);
                    if (seen.insert(word).second) {
                        out.push_back(std::move(word));
                    }
                }
            } else {
                ++i;
            }
        }
    }
    return out;
}

std::vector<kitui::CompletionItem> CompletionEngine::complete(
    kitui::CodeLanguage language,
    const std::vector<std::string>& activeLines,
    kitui::TextPos cursor,
    std::string_view prefix,
    const std::vector<std::string>& workspaceSymbols
) const {
    std::string_view langId = "text";
    if (language == kitui::CodeLanguage::Cpp) langId = "cpp";
    else if (language == kitui::CodeLanguage::CMake) langId = "cmake";
    else if (language == kitui::CodeLanguage::Json) langId = "json";
    else if (language == kitui::CodeLanguage::Markdown) langId = "markdown";
    return completeForLanguageId(langId, activeLines, cursor, prefix, workspaceSymbols);
}

std::vector<kitui::CompletionItem> CompletionEngine::completeForLanguageId(
    std::string_view languageId,
    const std::vector<std::string>& activeLines,
    kitui::TextPos,
    std::string_view prefix,
    const std::vector<std::string>& workspaceSymbols
) const {
    struct Scored {
        int score;
        kitui::CompletionItem item;
    };
    std::vector<Scored> candidates;
    std::unordered_set<std::string> dedup;

    auto consider = [&](kitui::CompletionItem item, int bonus = 0) {
        if (!dedup.insert(item.label).second) return;
        const int s = matchScore(item.label, prefix);
        if (s > 0) {
            candidates.push_back({ s + bonus, std::move(item) });
        }
    };

    if (const auto* analyzer = LanguageAnalyzerRegistry::instance().findByLanguageId(languageId)) {
        for (const auto& item : analyzer->builtinCompletions()) {
            consider(item, 15);
        }
    } else if (languageId == "cmake") {
        static const std::vector<kitui::CompletionItem> kCMakeBuiltins {
            { "cmake_minimum_required", "cmake_minimum_required(VERSION 3.24)", "CMake", "KW" },
            { "project", "project(name LANGUAGES CXX)", "CMake", "KW" },
            { "add_executable", "add_executable(target src/main.cpp)", "CMake", "FN" },
            { "add_library", "add_library(target STATIC )", "CMake", "FN" },
            { "target_link_libraries", "target_link_libraries(target PRIVATE )", "CMake", "FN" },
            { "target_include_directories", "target_include_directories(target PUBLIC )", "CMake", "FN" },
            { "find_package", "find_package(Pkg CONFIG REQUIRED)", "CMake", "FN" },
        };
        for (const auto& item : kCMakeBuiltins) consider(item, 15);
    }

    // Live identifiers from active buffer (high priority)
    for (const auto& id : extractIdentifiers(activeLines)) {
        if (id == prefix) continue;
        consider({ id, id, "buffer", "SYM" }, 25);
    }
    // Cross-file workspace identifiers
    for (const auto& id : workspaceSymbols) {
        if (id == prefix) continue;
        consider({ id, id, "workspace", "SYM" }, 5);
    }

    std::sort(candidates.begin(), candidates.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.item.label < b.item.label;
    });

    std::vector<kitui::CompletionItem> out;
    const std::size_t limit = std::min<std::size_t>(candidates.size(), 14);
    out.reserve(limit);
    for (std::size_t i = 0; i < limit; ++i) {
        out.push_back(std::move(candidates[i].item));
    }
    return out;
}

std::vector<OutlineSymbol> CompletionEngine::extractOutline(
    const std::vector<std::string>& lines,
    kitui::CodeLanguage language
) {
    std::vector<OutlineSymbol> out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string t = trimLeft(lines[i]);
        if (t.empty() || t.rfind("//", 0) == 0) continue;

        if (language == kitui::CodeLanguage::Cpp) {
            if (t.rfind("#include", 0) == 0) {
                out.push_back({ t.substr(8), "INC", i + 1 });
                continue;
            }
            auto extractAfterKeyword = [&](std::string_view kw, std::string badge) -> bool {
                if (t.rfind(kw, 0) != 0) return false;
                std::size_t p = kw.size();
                while (p < t.size() && t[p] == ' ') ++p;
                const std::size_t start = p;
                while (p < t.size() && (isIdentChar(t[p]) || t[p] == ':')) ++p;
                if (p > start) {
                    out.push_back({ t.substr(start, p - start), std::move(badge), i + 1 });
                    return true;
                }
                return false;
            };
            if (extractAfterKeyword("namespace ", "NS")) continue;
            if (extractAfterKeyword("class ", "CLS")) continue;
            if (extractAfterKeyword("struct ", "STR")) continue;
            if (extractAfterKeyword("enum class ", "ENM")) continue;

            // Heuristic function definition: contains '(' and '{' or ends with ')' and not control flow
            const auto lparen = t.find('(');
            if (lparen != std::string::npos && lparen > 1 &&
                t.rfind("if", 0) != 0 && t.rfind("for", 0) != 0 &&
                t.rfind("while", 0) != 0 && t.rfind("switch", 0) != 0 &&
                t.rfind("return", 0) != 0 &&
                (t.find('{') != std::string::npos || t.back() == ')')) {
                std::size_t endName = lparen;
                while (endName > 0 && t[endName - 1] == ' ') --endName;
                std::size_t startName = endName;
                while (startName > 0 && (isIdentChar(t[startName - 1]) || t[startName - 1] == ':' || t[startName - 1] == '~')) {
                    --startName;
                }
                if (endName > startName) {
                    out.push_back({ t.substr(startName, endName - startName) + "()", "FN", i + 1 });
                }
            }
        } else if (language == kitui::CodeLanguage::Markdown) {
            if (t.rfind("#", 0) == 0) {
                out.push_back({ t, "HD", i + 1 });
            }
        }
    }
    return out;
}

std::optional<ParsedDiagnostic> CompletionEngine::parseCompilerDiagnostic(std::string_view line) {
    // Matches: <file>:<line>:<col>: error|warning: <message>
    const auto errPos = line.find(": error:");
    const auto warnPos = line.find(": warning:");
    std::size_t sevPos = std::string_view::npos;
    kitui::DiagnosticSeverity sev = kitui::DiagnosticSeverity::Error;
    std::size_t msgOffset = 0;

    if (errPos != std::string_view::npos) {
        sevPos = errPos;
        sev = kitui::DiagnosticSeverity::Error;
        msgOffset = 8;
    } else if (warnPos != std::string_view::npos) {
        sevPos = warnPos;
        sev = kitui::DiagnosticSeverity::Warning;
        msgOffset = 10;
    } else {
        return std::nullopt;
    }

    const std::string_view loc = line.substr(0, sevPos);
    const auto c2 = loc.rfind(':');
    if (c2 == std::string_view::npos || c2 == 0) return std::nullopt;
    const auto c1 = loc.rfind(':', c2 - 1);
    if (c1 == std::string_view::npos || c1 == 0) return std::nullopt;

    auto parseNum = [](std::string_view sv) -> std::optional<std::size_t> {
        if (sv.empty()) return std::nullopt;
        std::size_t val = 0;
        for (const char c : sv) {
            if (c < '0' || c > '9') return std::nullopt;
            val = val * 10 + static_cast<std::size_t>(c - '0');
        }
        return val;
    };

    const auto ln = parseNum(loc.substr(c1 + 1, c2 - c1 - 1));
    const auto col = parseNum(loc.substr(c2 + 1));
    if (!ln || !col) return std::nullopt;

    ParsedDiagnostic out;
    out.filePath = std::string(loc.substr(0, c1));
    out.oneBasedLine = *ln;
    out.oneBasedCol = *col;
    out.severity = sev;
    out.message = trimLeft(line.substr(sevPos + msgOffset));
    return out;
}

const std::vector<HeaderSymbolEntry>& CompletionEngine::coreCppHeaderSymbols() {
    static const std::vector<HeaderSymbolEntry> kEntries = []() {
        std::vector<HeaderSymbolEntry> out;
        auto add = [&](const char* sym, const char* badge, const char* hdr) {
            HeaderSymbolEntry e;
            e.symbol = sym;
            const auto pos = e.symbol.rfind("::");
            e.shortName = (pos != std::string::npos) ? e.symbol.substr(pos + 2) : e.symbol;
            e.kindBadge = badge;
            e.includeLine = std::string("#include <") + hdr + ">";
            e.displayPath = std::string("Core <") + hdr + ">";
            e.isCoreHeader = true;
            out.push_back(std::move(e));
        };

        // <iostream>
        add("std::cout", "VAR", "iostream");
        add("std::cerr", "VAR", "iostream");
        add("std::clog", "VAR", "iostream");
        add("std::cin", "VAR", "iostream");
        add("std::endl", "FN", "iostream");
        // <string> & <string_view>
        add("std::string", "TY", "string");
        add("std::wstring", "TY", "string");
        add("std::to_string", "FN", "string");
        add("std::stoi", "FN", "string");
        add("std::stol", "FN", "string");
        add("std::stoll", "FN", "string");
        add("std::stod", "FN", "string");
        add("std::stof", "FN", "string");
        add("std::getline", "FN", "string");
        add("std::string_view", "TY", "string_view");
        // Containers
        add("std::vector", "TY", "vector");
        add("std::array", "TY", "array");
        add("std::deque", "TY", "deque");
        add("std::list", "TY", "list");
        add("std::map", "TY", "map");
        add("std::multimap", "TY", "map");
        add("std::unordered_map", "TY", "unordered_map");
        add("std::set", "TY", "set");
        add("std::multiset", "TY", "set");
        add("std::unordered_set", "TY", "unordered_set");
        add("std::queue", "TY", "queue");
        add("std::priority_queue", "TY", "queue");
        add("std::stack", "TY", "stack");
        add("std::span", "TY", "span");
        // Smart pointers & vocabulary types
        add("std::unique_ptr", "TY", "memory");
        add("std::shared_ptr", "TY", "memory");
        add("std::weak_ptr", "TY", "memory");
        add("std::make_unique", "FN", "memory");
        add("std::make_shared", "FN", "memory");
        add("std::optional", "TY", "optional");
        add("std::nullopt", "VAR", "optional");
        add("std::variant", "TY", "variant");
        add("std::visit", "FN", "variant");
        add("std::get", "FN", "variant");
        add("std::get_if", "FN", "variant");
        add("std::holds_alternative", "FN", "variant");
        add("std::tuple", "TY", "tuple");
        add("std::make_tuple", "FN", "tuple");
        add("std::tie", "FN", "tuple");
        add("std::pair", "TY", "utility");
        add("std::make_pair", "FN", "utility");
        add("std::move", "FN", "utility");
        add("std::forward", "FN", "utility");
        add("std::swap", "FN", "utility");
        add("std::exchange", "FN", "utility");
        // Algorithms & numeric
        add("std::sort", "FN", "algorithm");
        add("std::stable_sort", "FN", "algorithm");
        add("std::find", "FN", "algorithm");
        add("std::find_if", "FN", "algorithm");
        add("std::clamp", "FN", "algorithm");
        add("std::min", "FN", "algorithm");
        add("std::max", "FN", "algorithm");
        add("std::transform", "FN", "algorithm");
        add("std::remove_if", "FN", "algorithm");
        add("std::all_of", "FN", "algorithm");
        add("std::any_of", "FN", "algorithm");
        add("std::none_of", "FN", "algorithm");
        add("std::for_each", "FN", "algorithm");
        add("std::copy", "FN", "algorithm");
        add("std::fill", "FN", "algorithm");
        add("std::reverse", "FN", "algorithm");
        add("std::lower_bound", "FN", "algorithm");
        add("std::upper_bound", "FN", "algorithm");
        add("std::accumulate", "FN", "numeric");
        add("std::iota", "FN", "numeric");
        add("std::reduce", "FN", "numeric");
        add("std::gcd", "FN", "numeric");
        add("std::lcm", "FN", "numeric");
        // Functional
        add("std::function", "TY", "functional");
        add("std::bind", "FN", "functional");
        add("std::ref", "FN", "functional");
        add("std::cref", "FN", "functional");
        // Filesystem & streams
        add("std::filesystem::path", "TY", "filesystem");
        add("std::filesystem::exists", "FN", "filesystem");
        add("std::filesystem::is_directory", "FN", "filesystem");
        add("std::filesystem::is_regular_file", "FN", "filesystem");
        add("std::filesystem::create_directories", "FN", "filesystem");
        add("std::filesystem::directory_iterator", "TY", "filesystem");
        add("std::filesystem::recursive_directory_iterator", "TY", "filesystem");
        add("std::filesystem::current_path", "FN", "filesystem");
        add("std::ifstream", "TY", "fstream");
        add("std::ofstream", "TY", "fstream");
        add("std::fstream", "TY", "fstream");
        add("std::stringstream", "TY", "sstream");
        add("std::ostringstream", "TY", "sstream");
        add("std::istringstream", "TY", "sstream");
        add("std::setw", "FN", "iomanip");
        add("std::setprecision", "FN", "iomanip");
        add("std::fixed", "VAR", "iomanip");
        add("std::hex", "VAR", "iomanip");
        // Time & concurrency
        add("std::chrono::steady_clock", "TY", "chrono");
        add("std::chrono::system_clock", "TY", "chrono");
        add("std::chrono::milliseconds", "TY", "chrono");
        add("std::chrono::seconds", "TY", "chrono");
        add("std::chrono::duration_cast", "FN", "chrono");
        add("std::thread", "TY", "thread");
        add("std::jthread", "TY", "thread");
        add("std::this_thread::sleep_for", "FN", "thread");
        add("std::mutex", "TY", "mutex");
        add("std::lock_guard", "TY", "mutex");
        add("std::unique_lock", "TY", "mutex");
        add("std::scoped_lock", "TY", "mutex");
        add("std::atomic", "TY", "atomic");
        add("std::condition_variable", "TY", "condition_variable");
        add("std::future", "TY", "future");
        add("std::promise", "TY", "future");
        add("std::async", "FN", "future");
        // Math, C headers, exceptions, formatting, regex, random
        add("std::abs", "FN", "cmath");
        add("std::fabs", "FN", "cmath");
        add("std::sqrt", "FN", "cmath");
        add("std::pow", "FN", "cmath");
        add("std::sin", "FN", "cmath");
        add("std::cos", "FN", "cmath");
        add("std::floor", "FN", "cmath");
        add("std::ceil", "FN", "cmath");
        add("std::round", "FN", "cmath");
        add("std::uint8_t", "TY", "cstdint");
        add("std::uint16_t", "TY", "cstdint");
        add("std::uint32_t", "TY", "cstdint");
        add("std::uint64_t", "TY", "cstdint");
        add("std::int8_t", "TY", "cstdint");
        add("std::int16_t", "TY", "cstdint");
        add("std::int32_t", "TY", "cstdint");
        add("std::int64_t", "TY", "cstdint");
        add("std::size_t", "TY", "cstddef");
        add("std::ptrdiff_t", "TY", "cstddef");
        add("std::byte", "TY", "cstddef");
        add("std::printf", "FN", "cstdio");
        add("std::snprintf", "FN", "cstdio");
        add("std::fprintf", "FN", "cstdio");
        add("std::getenv", "FN", "cstdlib");
        add("std::exit", "FN", "cstdlib");
        add("std::memcpy", "FN", "cstring");
        add("std::memset", "FN", "cstring");
        add("std::strlen", "FN", "cstring");
        add("std::strcmp", "FN", "cstring");
        add("std::isalpha", "FN", "cctype");
        add("std::isdigit", "FN", "cctype");
        add("std::isalnum", "FN", "cctype");
        add("std::isspace", "FN", "cctype");
        add("std::tolower", "FN", "cctype");
        add("std::toupper", "FN", "cctype");
        add("std::runtime_error", "CLS", "stdexcept");
        add("std::logic_error", "CLS", "stdexcept");
        add("std::invalid_argument", "CLS", "stdexcept");
        add("std::out_of_range", "CLS", "stdexcept");
        add("std::numeric_limits", "TY", "limits");
        add("std::format", "FN", "format");
        add("std::regex", "TY", "regex");
        add("std::smatch", "TY", "regex");
        add("std::regex_match", "FN", "regex");
        add("std::regex_search", "FN", "regex");
        add("std::mt19937", "TY", "random");
        add("std::random_device", "TY", "random");
        add("std::uniform_int_distribution", "TY", "random");
        add("std::uniform_real_distribution", "TY", "random");
        return out;
    }();
    return kEntries;
}

std::vector<HeaderSymbolEntry> CompletionEngine::indexProjectHeaders(const std::filesystem::path& workspaceRoot) {
    std::vector<HeaderSymbolEntry> out;
    if (workspaceRoot.empty()) return out;

    std::error_code ec;
    const auto canonRoot = std::filesystem::weakly_canonical(workspaceRoot, ec);
    if (ec || !std::filesystem::is_directory(canonRoot, ec)) return out;

    auto isHeaderExt = [](const std::filesystem::path& p) {
        const std::string ext = toLowerStr(p.extension().string());
        return ext == ".hpp" || ext == ".h" || ext == ".hh" || ext == ".hxx";
    };
    auto isSkippedDir = [](const std::string& name) {
        return name.empty() || name[0] == '.' ||
               name == "build" || name == "cmake-build-debug" || name == "cmake-build-release" ||
               name == "node_modules" || name == "dist" || name == "out" || name == "target" ||
               name == "third_party" || name == "vendor";
    };

    struct ScanRoot {
        std::filesystem::path dir;
        std::string libPrefix; // empty for workspace itself; sibling folder name for external sibling libs
        bool isExternal { false };
    };
    std::vector<ScanRoot> scanRoots;
    scanRoots.push_back({ canonRoot, "", false });

    // Also discover sibling library `include/` directories (e.g. ../kitui/include, ../kit2d/include)
    const auto parentDir = canonRoot.parent_path();
    if (!parentDir.empty() && parentDir != canonRoot && std::filesystem::is_directory(parentDir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(parentDir, ec)) {
            if (!entry.is_directory(ec)) continue;
            const auto sibling = entry.path();
            if (sibling == canonRoot) continue;
            const auto sibName = sibling.filename().string();
            if (isSkippedDir(sibName)) continue;
            const auto sibInclude = sibling / "include";
            if (std::filesystem::is_directory(sibInclude, ec)) {
                scanRoots.push_back({ sibInclude, sibName, true });
            }
        }
    }

    auto computeIncludeSpec = [&](const std::filesystem::path& filePath, const ScanRoot& sr) -> std::pair<std::string, std::string> {
        // Prefer path relative to the nearest `include/` ancestor if present
        std::filesystem::path rel;
        if (sr.isExternal) {
            rel = std::filesystem::relative(filePath, sr.dir, ec);
            const std::string relStr = rel.generic_string();
            return { "#include \"" + relStr + "\"", sr.libPrefix + ": " + relStr };
        }
        // Check if file is under `<something>/include/...` inside workspace
        std::filesystem::path cur = filePath.parent_path();
        while (!cur.empty() && cur != canonRoot.parent_path()) {
            if (cur.filename() == "include") {
                rel = std::filesystem::relative(filePath, cur, ec);
                if (!ec && !rel.empty()) {
                    const std::string relStr = rel.generic_string();
                    return { "#include \"" + relStr + "\"", relStr };
                }
            }
            if (cur == canonRoot) break;
            cur = cur.parent_path();
        }
        rel = std::filesystem::relative(filePath, canonRoot, ec);
        const std::string relStr = rel.generic_string();
        // If inside `src/Foo.hpp`, include as "Foo.hpp" while displaying "src/Foo.hpp"
        if (relStr.rfind("src/", 0) == 0 && relStr.find('/', 4) == std::string::npos) {
            return { "#include \"" + relStr.substr(4) + "\"", relStr };
        }
        return { "#include \"" + relStr + "\"", relStr };
    };

    std::unordered_set<std::string> visitedFiles;
    std::unordered_set<std::string> dedupSymHdr;
    std::size_t filesScanned = 0;
    constexpr std::size_t kMaxFiles = 1200;

    for (const auto& sr : scanRoots) {
        if (filesScanned >= kMaxFiles) break;
        std::filesystem::recursive_directory_iterator it(
            sr.dir, std::filesystem::directory_options::skip_permission_denied, ec
        );
        std::filesystem::recursive_directory_iterator end;
        for (; !ec && it != end && filesScanned < kMaxFiles; it.increment(ec)) {
            if (it->is_directory(ec)) {
                if (isSkippedDir(it->path().filename().string())) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(ec) || !isHeaderExt(it->path())) continue;

            const auto canonFile = std::filesystem::weakly_canonical(it->path(), ec);
            const std::string fileKey = ec ? it->path().string() : canonFile.string();
            if (!visitedFiles.insert(fileKey).second) continue;
            ++filesScanned;

            std::ifstream f(it->path());
            if (!f) continue;

            const auto [incLine, dispPath] = computeIncludeSpec(it->path(), sr);

            std::vector<std::pair<std::string, int>> nsStack; // (namespace name, brace depth when entered)
            int braceDepth = 0;
            bool inBlockComment = false;
            std::string line;
            std::size_t lineNo = 0;

            while (std::getline(f, line) && ++lineNo <= 800) {
                std::string t = trimLeft(line);
                if (t.empty()) continue;

                if (inBlockComment) {
                    const auto endC = t.find("*/");
                    if (endC == std::string::npos) continue;
                    inBlockComment = false;
                    t = trimLeft(t.substr(endC + 2));
                    if (t.empty()) continue;
                }
                if (t.rfind("//", 0) == 0) continue;
                if (t.rfind("/*", 0) == 0) {
                    const auto endC = t.find("*/", 2);
                    if (endC == std::string::npos) { inBlockComment = true; continue; }
                    t = trimLeft(t.substr(endC + 2));
                    if (t.empty()) continue;
                }

                // Track namespace openings
                if (t.rfind("namespace ", 0) == 0 && t.find('=') == std::string::npos) {
                    std::size_t p = 10;
                    while (p < t.size() && t[p] == ' ') ++p;
                    const std::size_t s = p;
                    while (p < t.size() && (isIdentChar(t[p]) || t[p] == ':')) ++p;
                    if (p > s && t.find('{', p) != std::string::npos) {
                        nsStack.push_back({ t.substr(s, p - s), braceDepth + 1 });
                    }
                }

                // Only index declarations at namespace scope (not private members inside classes/functions)
                const int nsDepth = nsStack.empty() ? 0 : nsStack.back().second;
                if (braceDepth == nsDepth) {
                    auto buildPrefix = [&]() -> std::string {
                        std::string q;
                        for (const auto& [ns, _] : nsStack) {
                            if (!q.empty()) q += "::";
                            q += ns;
                        }
                        return q;
                    };
                    auto addDecl = [&](std::string name, std::string badge) {
                        if (name.size() < 2 || name[0] == '_') return;
                        const std::string nsPrefix = buildPrefix();
                        const std::string qualified = nsPrefix.empty() ? name : (nsPrefix + "::" + name);
                        const std::string key = qualified + "|" + incLine;
                        if (!dedupSymHdr.insert(key).second) return;
                        out.push_back(HeaderSymbolEntry {
                            qualified,
                            std::move(name),
                            std::move(badge),
                            incLine,
                            dispPath,
                            it->path(),
                            false
                        });
                    };

                    auto matchTypeDecl = [&](std::string_view kw, const char* badge) -> bool {
                        if (t.rfind(kw, 0) != 0) return false;
                        std::size_t p = kw.size();
                        while (p < t.size() && t[p] == ' ') ++p;
                        // Skip optional export macro like CODEBLAST_API / KITUI_EXPORT
                        const std::size_t s1 = p;
                        while (p < t.size() && isIdentChar(t[p])) ++p;
                        std::string first = t.substr(s1, p - s1);
                        while (p < t.size() && t[p] == ' ') ++p;
                        if (p < t.size() && isIdentStart(t[p]) &&
                            t.compare(p, 5, "final") != 0 && t[p] != ':') {
                            const std::size_t s2 = p;
                            while (p < t.size() && isIdentChar(t[p])) ++p;
                            first = t.substr(s2, p - s2);
                        }
                        // Ignore forward declarations (`class Foo;`)
                        if (!first.empty() && t.find(';', p) != p) {
                            addDecl(std::move(first), badge);
                            return true;
                        }
                        return false;
                    };

                    if (!matchTypeDecl("class ", "CLS") &&
                        !matchTypeDecl("struct ", "STR") &&
                        !matchTypeDecl("enum class ", "ENM") &&
                        !matchTypeDecl("enum ", "ENM")) {
                        if (t.rfind("using ", 0) == 0 && t.find('=') != std::string::npos) {
                            std::size_t p = 6;
                            while (p < t.size() && t[p] == ' ') ++p;
                            const std::size_t s = p;
                            while (p < t.size() && isIdentChar(t[p])) ++p;
                            if (p > s) addDecl(t.substr(s, p - s), "TY");
                        }
                    }
                }

                // Update brace depth & pop closed namespaces
                bool inStr = false;
                for (std::size_t ci = 0; ci < t.size(); ++ci) {
                    const char ch = t[ci];
                    if (ch == '"' && (ci == 0 || t[ci - 1] != '\\')) inStr = !inStr;
                    if (inStr) continue;
                    if (ch == '/' && ci + 1 < t.size() && t[ci + 1] == '/') break;
                    if (ch == '{') ++braceDepth;
                    else if (ch == '}') {
                        --braceDepth;
                        while (!nsStack.empty() && braceDepth < nsStack.back().second) {
                            nsStack.pop_back();
                        }
                    }
                }
            }
        }
    }
    return out;
}

std::vector<kitui::CompletionItem> CompletionEngine::completeWithHeaders(
    std::string_view prefix,
    const std::vector<std::string>& activeLines,
    const std::filesystem::path& activeFilePath,
    const std::vector<HeaderSymbolEntry>& projectHeaders
) {
    std::vector<kitui::CompletionItem> out;
    if (prefix.size() < 2) return out;

    // Collect already-included headers in the active file so we can mark/skip redundant auto-includes
    std::unordered_set<std::string> existingIncludes;
    for (const auto& line : activeLines) {
        const std::string t = trimLeft(line);
        if (t.rfind("#include", 0) != 0) continue;
        const auto lt = t.find('<');
        const auto gt = (lt != std::string::npos) ? t.find('>', lt + 1) : std::string::npos;
        if (lt != std::string::npos && gt != std::string::npos) {
            existingIncludes.insert("#include " + t.substr(lt, gt - lt + 1));
        } else {
            const auto q1 = t.find('"');
            const auto q2 = (q1 != std::string::npos) ? t.find('"', q1 + 1) : std::string::npos;
            if (q1 != std::string::npos && q2 != std::string::npos) {
                existingIncludes.insert("#include " + t.substr(q1, q2 - q1 + 1));
            }
        }
    }

    std::error_code ec;
    const auto canonActive = activeFilePath.empty()
        ? std::filesystem::path {}
        : std::filesystem::weakly_canonical(activeFilePath, ec);

    struct Scored {
        int score;
        kitui::CompletionItem item;
    };
    std::vector<Scored> matches;

    auto considerEntry = [&](const HeaderSymbolEntry& e, int basePriority) {
        // Don't suggest auto-including the currently open header into itself
        if (!canonActive.empty() && !e.sourceFile.empty()) {
            std::error_code fe;
            const auto cf = std::filesystem::weakly_canonical(e.sourceFile, fe);
            if (!fe && cf == canonActive) return;
        }

        const int sFull = matchScore(e.symbol, prefix);
        const int sShort = (e.shortName != e.symbol) ? matchScore(e.shortName, prefix) : 0;
        const int bestScore = std::max(sFull, sShort);
        if (bestScore <= 0) return;

        const bool alreadyIncluded = existingIncludes.count(e.includeLine) > 0;
        kitui::CompletionItem item;
        item.label = e.symbol;
        item.insertText = e.symbol;
        item.kindBadge = e.kindBadge;
        item.detail = alreadyIncluded ? (e.displayPath + " (included)") : e.displayPath;
        item.priority = basePriority + (alreadyIncluded ? 40 : 0);
        item.autoInclude = alreadyIncluded ? "" : e.includeLine;
        item.isCoreHeader = e.isCoreHeader;
        matches.push_back({ bestScore, std::move(item) });
    };

    for (const auto& e : coreCppHeaderSymbols()) {
        considerEntry(e, 320);
    }
    for (const auto& e : projectHeaders) {
        considerEntry(e, 360);
    }

    std::sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.item.priority != b.item.priority) return a.item.priority > b.item.priority;
        return a.item.label < b.item.label;
    });

    const std::size_t limit = std::min<std::size_t>(matches.size(), 16);
    out.reserve(limit);
    for (std::size_t i = 0; i < limit; ++i) {
        out.push_back(std::move(matches[i].item));
    }
    return out;
}

} // namespace codeblast
