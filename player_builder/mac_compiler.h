#pragma once
// Apple's compiler, for the player builder, the launcher and the game's own
// repairs. A Mac release brings no compiler: the player installs Apple's free
// Command Line Tools (or Xcode) once.
#ifdef __APPLE__
#include <cstdio>
#include <filesystem>
#include <string>

namespace gsr_mac {

// What builds run. It picks the installed tools and their SDK by itself. It
// exists on every Mac, with or without the tools.
inline constexpr const char* kCompiler = "/usr/bin/clang++";

// The compiler kCompiler stands for, or empty when neither the Command Line
// Tools nor Xcode are installed. Never opens Apple's install window, which
// running kCompiler without the tools does.
inline std::filesystem::path installed_compiler() {
    namespace fs = std::filesystem;
    std::string folder;
    if (FILE* pipe = popen("/usr/bin/xcode-select -p 2>/dev/null", "r")) {
        char line[1024];
        while (std::fgets(line, sizeof(line), pipe)) folder += line;
        if (pclose(pipe) != 0) folder.clear();
    }
    while (!folder.empty() && folder.back() == '\n') folder.pop_back();
    if (folder.empty()) return {};
    std::error_code ec;
    for (const char* place : {"usr/bin/clang++",
                              "Toolchains/XcodeDefault.xctoolchain/usr/bin/clang++"}) {
        const fs::path compiler = fs::path(folder) / place;
        if (fs::is_regular_file(compiler, ec)) return compiler;
    }
    return {};
}

}  // namespace gsr_mac
#endif
