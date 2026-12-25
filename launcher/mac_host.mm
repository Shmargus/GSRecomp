#include "mac_host.h"

#include "launcher_text.h"
#include "mac_system.h"
#include "../player_builder/mac_compiler.h"

#include <SDL.h>

#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <sys/xattr.h>

#include <cstdlib>
#include <fstream>
#include <iterator>

namespace gsr_mac {
namespace fs = std::filesystem;

namespace {

// Names one build of the app's files; the release script writes it.
constexpr char kPackageId[] = "package-id.txt";

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

NSString* text(const std::string& value) {
    return [NSString stringWithUTF8String:value.c_str()];
}

}  // namespace

fs::path packaged_collection() {
    const auto contents = executable_file().parent_path().parent_path();
    const auto files = contents / "Resources" / "collection";
    std::error_code ec;
    return contents.filename() == "Contents" && fs::is_directory(files, ec) ? files : fs::path{};
}

fs::path storage_root() {
    const char* home = std::getenv("HOME");
    const fs::path folder = home && *home ? fs::path(home) : fs::path(NSHomeDirectory().UTF8String);
    return folder / "Library" / "Application Support" / "Golden Sun Recompiled";
}

bool prepare_collection(std::string* error) {
    const auto source = packaged_collection();
    const auto root = storage_root();
    try {
        const auto id = read_file(source / kPackageId);
        if (id.empty()) throw std::runtime_error("The app is incomplete. Please download it again.");
        if (read_file(root / kPackageId) == id) return true;
        fs::create_directories(root);
        // First, so an interrupted copy starts over with any version of the app.
        fs::remove(root / kPackageId);
        // An older release's inputs must not mix with this one's.
        for (const char* game : {"The Broken Seal", "The Lost Age"})
            for (const char* inputs : {"data", "engine"})
                fs::remove_all(root / "games" / game / "builder" / inputs);
        for (const auto& entry : fs::recursive_directory_iterator(source)) {
            const auto relative = entry.path().lexically_relative(source);
            const auto target = root / relative;
            if (entry.is_directory()) { fs::create_directories(target); continue; }
            if (relative == kPackageId) continue;
            // Always a new file: macOS stops a program whose file was
            // rewritten in place, because its signature no longer matches.
            auto staged = target;
            staged += ".new";
            fs::copy_file(entry.path(), staged, fs::copy_options::overwrite_existing);
            // The copy inherits the download mark. The player allowed the app,
            // not these files, so macOS would refuse to run them.
            removexattr(staged.c_str(), "com.apple.quarantine", 0);
            fs::rename(staged, target);
        }
        std::ofstream(root / kPackageId, std::ios::binary | std::ios::trunc) << id;
        if (read_file(root / kPackageId) != id) throw std::runtime_error("The disk may be full.");
        return true;
    } catch (const std::exception& failure) {
        *error = "Could not prepare " + root.string() + ": " + failure.what();
        return false;
    }
}

fs::path pick_file(const std::string& title, const fs::path& folder,
                   const std::vector<std::string>& extensions) {
    @autoreleasepool {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        // The panel has no title bar: its message is what the player reads.
        panel.message = text(title);
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        NSMutableArray<UTType*>* types = [NSMutableArray array];
        for (const auto& extension : extensions)
            if (UTType* type = [UTType typeWithFilenameExtension:text(extension)]) [types addObject:type];
        if (types.count == extensions.size()) panel.allowedContentTypes = types;
        std::error_code ec;
        if (fs::is_directory(folder, ec))
            panel.directoryURL = [NSURL fileURLWithPath:text(folder.string()) isDirectory:YES];
        [NSApp activateIgnoringOtherApps:YES];
        if ([panel runModal] != NSModalResponseOK || !panel.URL) return {};
        return panel.URL.fileSystemRepresentation;
    }
}

bool developer_tools_ready(SDL_Window* window) {
    if (!installed_compiler().empty()) return true;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Install"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, gsr_launcher::lt("Not now")}};
    const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_INFORMATION, window, "Apple's Command Line Tools are needed",
        "The game is built on this Mac from your ROM, with Apple's free Command Line Tools. "
        "They are not installed yet.\n\n"
        "Choose Install to have macOS download them. When it has finished, build the game again.",
        2, buttons, nullptr};
    int answer = 0;
    if (SDL_ShowMessageBox(&dialog, &answer) == 0 && answer == 1 &&
        std::system("/usr/bin/xcode-select --install >/dev/null 2>&1") != 0)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Apple's Command Line Tools",
            "macOS could not start the installation, or it is already running. You can also open "
            "Terminal and enter: xcode-select --install", window);
    return false;
}

void show_in_dock(bool shown) {
    @autoreleasepool {
        [NSApp setActivationPolicy:shown ? NSApplicationActivationPolicyRegular
                                         : NSApplicationActivationPolicyAccessory];
        if (shown) [NSApp activateIgnoringOtherApps:YES];
    }
}

}  // namespace gsr_mac
