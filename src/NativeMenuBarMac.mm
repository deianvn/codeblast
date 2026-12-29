#include "NativeMenuBar.hpp"

#import <Cocoa/Cocoa.h>

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace {

std::mutex gMenuActionMutex;
std::vector<std::string> gPendingMenuActions;

bool isHeadlessVideoDriver() noexcept {
    const char* drv = std::getenv("SDL_VIDEODRIVER");
    return drv && std::strcmp(drv, "dummy") == 0;
}

NSString* toNSString(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()];
}

// Translates "Ctrl+," / "Ctrl++" / "Ctrl+-" / "Ctrl+0" into native macOS Cmd key equivalents.
void applyShortcut(NSMenuItem* item, const std::string& shortcut) {
    if (shortcut.empty()) return;
    if (shortcut.rfind("Ctrl+", 0) == 0 && shortcut.size() > 5) {
        std::string key = shortcut.substr(5);
        if (key == "+") key = "="; // Cmd+= (standard macOS Zoom In)
        item.keyEquivalent = toNSString(key);
        item.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    }
}

} // namespace

@interface CodeBlastMenuTarget : NSObject
- (void)onMenuItemClicked:(id)sender;
@end

@implementation CodeBlastMenuTarget
- (void)onMenuItemClicked:(id)sender {
    if (![sender isKindOfClass:[NSMenuItem class]]) return;
    NSMenuItem* item = (NSMenuItem*)sender;
    if (![item.representedObject isKindOfClass:[NSString class]]) return;
    NSString* actionId = (NSString*)item.representedObject;
    if (actionId.length == 0) return;
    std::lock_guard<std::mutex> lock(gMenuActionMutex);
    gPendingMenuActions.emplace_back([actionId UTF8String]);
}
@end

namespace {

CodeBlastMenuTarget* sharedMenuTarget() {
    static CodeBlastMenuTarget* target = [[CodeBlastMenuTarget alloc] init];
    return target;
}

NSMenu* buildNSMenu(const std::string& title, const std::vector<codeblast::NativeMenuItem>& items) {
    NSMenu* menu = [[NSMenu alloc] initWithTitle:toNSString(title)];
    menu.autoenablesItems = NO;
    CodeBlastMenuTarget* target = sharedMenuTarget();

    for (const auto& it : items) {
        if (it.separator) {
            [menu addItem:[NSMenuItem separatorItem]];
            continue;
        }
        NSMenuItem* nsItem = [[NSMenuItem alloc] initWithTitle:toNSString(it.label)
                                                        action:nil
                                                 keyEquivalent:@""];
        nsItem.enabled = YES;
        if (!it.submenu.empty()) {
            nsItem.submenu = buildNSMenu(it.label, it.submenu);
        } else {
            nsItem.target = target;
            nsItem.action = @selector(onMenuItemClicked:);
            nsItem.representedObject = toNSString(it.id);
            applyShortcut(nsItem, it.shortcut);
        }
        [menu addItem:nsItem];
    }
    return menu;
}

} // namespace

namespace codeblast {

NativeMenuBar::~NativeMenuBar() {
    clear();
}

bool NativeMenuBar::isAvailable() noexcept {
    if (isHeadlessVideoDriver()) return false;
    return NSApp != nil;
}

bool NativeMenuBar::install(const std::vector<NativeTopMenu>& menus) {
    if (!isAvailable()) return false;

    @autoreleasepool {
        NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@"MainMenu"];
        CodeBlastMenuTarget* target = sharedMenuTarget();

        // 1. Standard macOS Application menu ("CodeBlast")
        NSMenuItem* appMenuItem = [[NSMenuItem alloc] initWithTitle:@"CodeBlast" action:nil keyEquivalent:@""];
        NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"CodeBlast"];
        appMenu.autoenablesItems = NO;

        NSMenuItem* settingsItem = [[NSMenuItem alloc] initWithTitle:@"Settings..."
                                                              action:@selector(onMenuItemClicked:)
                                                       keyEquivalent:@","];
        settingsItem.target = target;
        settingsItem.representedObject = @"act/settings";
        settingsItem.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        settingsItem.enabled = YES;
        [appMenu addItem:settingsItem];

        [appMenu addItem:[NSMenuItem separatorItem]];

        NSMenuItem* hideItem = [[NSMenuItem alloc] initWithTitle:@"Hide CodeBlast"
                                                          action:@selector(hide:)
                                                   keyEquivalent:@"h"];
        hideItem.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        [appMenu addItem:hideItem];

        NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"Quit CodeBlast"
                                                          action:@selector(terminate:)
                                                   keyEquivalent:@"q"];
        quitItem.keyEquivalentModifierMask = NSEventModifierFlagCommand;
        [appMenu addItem:quitItem];

        appMenuItem.submenu = appMenu;
        [mainMenu addItem:appMenuItem];

        // 2. App-defined menus (File, Edit, View, Build, Tools with cascading submenus)
        for (const auto& top : menus) {
            NSMenuItem* topItem = [[NSMenuItem alloc] initWithTitle:toNSString(top.label)
                                                             action:nil
                                                      keyEquivalent:@""];
            topItem.submenu = buildNSMenu(top.label, top.items);
            [mainMenu addItem:topItem];
        }

        // 3. Standard macOS Window menu (Minimize, Zoom, Fullscreen)
        NSMenuItem* winMenuItem = [[NSMenuItem alloc] initWithTitle:@"Window" action:nil keyEquivalent:@""];
        NSMenu* winMenu = [[NSMenu alloc] initWithTitle:@"Window"];
        [winMenu addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
        [winMenu addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
        [winMenu addItem:[NSMenuItem separatorItem]];
        NSMenuItem* fsItem = [[NSMenuItem alloc] initWithTitle:@"Toggle Full Screen"
                                                        action:@selector(toggleFullScreen:)
                                                 keyEquivalent:@"f"];
        fsItem.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
        [winMenu addItem:fsItem];
        winMenuItem.submenu = winMenu;
        [mainMenu addItem:winMenuItem];

        [NSApp setMainMenu:mainMenu];
        [NSApp setWindowsMenu:winMenu];
    }

    installed_ = true;
    return true;
}

std::vector<std::string> NativeMenuBar::drainPendingActions() {
    std::lock_guard<std::mutex> lock(gMenuActionMutex);
    std::vector<std::string> out;
    out.swap(gPendingMenuActions);
    return out;
}

void NativeMenuBar::clear() {
    installed_ = false;
    std::lock_guard<std::mutex> lock(gMenuActionMutex);
    gPendingMenuActions.clear();
}

void NativeMenuBar::setWindowTitle(const std::string& title) {
    if (!isAvailable() || title.empty()) return;
    @autoreleasepool {
        NSWindow* win = [NSApp mainWindow];
        if (!win && [NSApp windows].count > 0) {
            win = [NSApp windows][0];
        }
        if (win) {
            win.title = toNSString(title);
        }
    }
}

void NativeMenuBar::setAppIcon(const std::string& iconPath) {
    if (!isAvailable() || iconPath.empty()) return;
    @autoreleasepool {
        NSImage* img = [[NSImage alloc] initWithContentsOfFile:toNSString(iconPath)];
        if (img) {
            [NSApp setApplicationIconImage:img];
        }
    }
}

} // namespace codeblast
