#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

#include <string_view>
#include <unordered_set>

namespace {

const std::unordered_set<std::string_view>& javaKeywords() {
    static const std::unordered_set<std::string_view> kKeywords {
        "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char", "class",
        "const", "continue", "default", "do", "double", "else", "enum", "extends", "false",
        "final", "finally", "float", "for", "if", "implements", "import", "instanceof", "int",
        "interface", "long", "native", "new", "non-sealed", "null", "package", "permits",
        "private", "protected", "public", "record", "return", "sealed", "short", "static",
        "strictfp", "super", "switch", "synchronized", "this", "throw", "throws", "transient",
        "true", "try", "var", "void", "volatile", "while", "yield"
    };
    return kKeywords;
}

void javaHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    static const std::unordered_set<std::string_view> kTypes {
        "ArrayList", "Boolean", "Byte", "CharSequence", "Character", "Collection",
        "CompletableFuture", "Double", "Duration", "Exception", "Float", "HashMap",
        "HashSet", "Instant", "Integer", "Iterable", "List", "Long", "Map", "Object",
        "Optional", "Path", "Runnable", "RuntimeException", "Set", "Short", "Stream",
        "String", "StringBuilder", "System", "Thread", "Throwable", "UUID"
    };
    codeblast::plugin_util::highlightRuleDriven({ line, len }, "//", '@', javaKeywords(), kTypes, emit, userData);
}

static constexpr CodeBlastCompletion kJavaBuiltins[] = {
    { "public class", "public class Name {\n    \n}", "Java class", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public record", "public record Name() {}", "Java record", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public interface", "public interface Name {\n    \n}", "Java interface", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public static void main", "public static void main(String[] args) {\n    \n}", "Entry point", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "import", "import ", "Java import", "INC", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "@Override", "@Override", "Annotation", "INC", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "String", "String", "java.lang", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "List", "List<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "ArrayList", "ArrayList<>()", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Map", "Map<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "HashMap", "HashMap<>()", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Optional", "Optional<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "CompletableFuture", "CompletableFuture<>", "java.util.concurrent", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "System.out.println", "System.out.println();", "java.lang", "FN", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
};

void javaComplete(const char* prefix, CodeBlastEmitCompletionFn emit, void* userData) {
    codeblast::plugin_util::completeWithLocalPriority(
        nullptr, 0, 0, 0, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        javaKeywords(),
        kJavaBuiltins, sizeof(kJavaBuiltins) / sizeof(kJavaBuiltins[0]),
        emit, userData
    );
}

void javaCompleteInContext(
    const char* const* lines, size_t lineCount,
    size_t cursorLine, size_t cursorCol,
    const char* prefix,
    CodeBlastEmitCompletionFn emit, void* userData
) {
    codeblast::plugin_util::completeWithLocalPriority(
        lines, lineCount, cursorLine, cursorCol, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        javaKeywords(),
        kJavaBuiltins, sizeof(kJavaBuiltins) / sizeof(kJavaBuiltins[0]),
        emit, userData
    );
}

const CodeBlastLanguagePlugin kJavaLang {
    "java",
    "Java (Plugin)",
    "JAVA",
    ".java",
    &javaHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &javaComplete,
    &javaCompleteInContext
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast Java Language Plugin",
    "1.0.0",
    &kJavaLang,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
