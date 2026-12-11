// macOS menu bar items for the emulator (see native_menu.h)
#import <Cocoa/Cocoa.h>
#include <SDL.h>
#include <SDL_syswm.h>
#include <string>
#include "../display_colours.h"
#include "../new_drive_sizes.h"

static Uint32 g_event = 0;
static NSMenuItem *g_kb_item = nil;
static NSMenuItem *g_screen_items[2] = { nil, nil };
static NSMenuItem *g_colour_items[N_DISPLAY_COLOURS] = {};
static NSMenuItem *g_save_items[8] = {}, *g_load_items[8] = {};

@interface EmuMenuTarget : NSObject
- (void)openDisk:(id)sender;
- (void)ejectDisk:(id)sender;
- (void)saveDisk:(id)sender;
- (void)resetMachine:(id)sender;
- (void)toggleKeyboard:(id)sender;
- (void)showOptions:(id)sender;
- (void)recordWav:(id)sender;
- (void)exportWavs:(id)sender;
- (void)pickTag:(id)sender;
@end

static void push_cmd(int c) {
    SDL_Event e; SDL_zero(e);
    e.type = g_event; e.user.code = c;
    SDL_PushEvent(&e);
}

@implementation EmuMenuTarget
- (void)openDisk:(id)sender { push_cmd(1); }
- (void)ejectDisk:(id)sender { push_cmd(2); }
- (void)saveDisk:(id)sender { push_cmd(3); }
- (void)resetMachine:(id)sender { push_cmd(4); }
- (void)toggleKeyboard:(id)sender { push_cmd(6); }
- (void)showOptions:(id)sender { push_cmd(7); }
- (void)recordWav:(id)sender { push_cmd(8); }
- (void)exportWavs:(id)sender { push_cmd(13); }
- (void)pickTag:(id)sender { push_cmd((int)[sender tag]); }   // View > Screen / Colour (tag = command)
@end

static EmuMenuTarget *g_target = nil;

static NSMenuItem *add_item(NSMenu *m, NSString *title, SEL sel, NSString *key) {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:sel keyEquivalent:key];
    [it setTarget:g_target];
    [m addItem:it];
    return it;
}

bool mac_menu_init(Uint32 event_type, bool kb) {
    @autoreleasepool {
        g_event = event_type;
        NSMenu *bar = [NSApp mainMenu];
        if (!bar) return false;
        g_target = [[EmuMenuTarget alloc] init];
        // insert before the "Window" menu SDL creates (or at the end)
        NSInteger at = [bar numberOfItems];
        for (NSInteger i = 0; i < [bar numberOfItems]; i++)
            if ([[[bar itemAtIndex:i] title] isEqualToString:@"Window"]) { at = i; break; }

        NSMenu *file = [[NSMenu alloc] initWithTitle:@"File"];
        add_item(file, @"Open Disk Image…", @selector(openDisk:), @"o");
        add_item(file, @"Eject Disk", @selector(ejectDisk:), @"e");
        add_item(file, @"Save Disk Changes", @selector(saveDisk:), @"s");
        [file addItem:[NSMenuItem separatorItem]];
        add_item(file, @"Record Song to WAV…", @selector(recordWav:), @"R");   // shift-cmd-R
        add_item(file, @"Export Samples to WAV…", @selector(exportWavs:), @"");
        [file addItem:[NSMenuItem separatorItem]];
        add_item(file, @"Reset", @selector(resetMachine:), @"r");
        NSMenuItem *fileItem = [[NSMenuItem alloc] initWithTitle:@"File" action:nil keyEquivalent:@""];
        [fileItem setSubmenu:file];
        [bar insertItem:fileItem atIndex:at++];

        NSMenu *view = [[NSMenu alloc] initWithTitle:@"View"];
        g_kb_item = add_item(view, @"Show Keyboard", @selector(toggleKeyboard:), @"k");
        [g_kb_item setState:kb ? NSControlStateValueOn : NSControlStateValueOff];
        NSMenu *screen = [[NSMenu alloc] initWithTitle:@"Screen"];
        g_screen_items[0] = add_item(screen, @"VFD (original)", @selector(pickTag:), @""); [g_screen_items[0] setTag:20];
        g_screen_items[1] = add_item(screen, @"LCD (purple backlight)", @selector(pickTag:), @""); [g_screen_items[1] setTag:21];
        NSMenuItem *screenItem = [[NSMenuItem alloc] initWithTitle:@"Screen" action:nil keyEquivalent:@""];
        [screenItem setSubmenu:screen];
        (void)screenItem;                       // (the EPS-16 Plus has only the VFD)
        NSMenu *colour = [[NSMenu alloc] initWithTitle:@"Colour"];
        for (int i = 0; i < N_DISPLAY_COLOURS; i++) {
            g_colour_items[i] = add_item(colour, [NSString stringWithUTF8String:DISPLAY_COLOURS[i].name], @selector(pickTag:), @"");
            [g_colour_items[i] setTag:30 + i];
        }
        NSMenuItem *colourItem = [[NSMenuItem alloc] initWithTitle:@"Colour" action:nil keyEquivalent:@""];
        [colourItem setSubmenu:colour];
        [view addItem:colourItem];
        NSMenuItem *viewItem = [[NSMenuItem alloc] initWithTitle:@"View" action:nil keyEquivalent:@""];
        [viewItem setSubmenu:view];
        [bar insertItem:viewItem atIndex:at++];

        NSMenu *settings = [[NSMenu alloc] initWithTitle:@"Settings"];
        add_item(settings, @"Settings…", @selector(showOptions:), @",");
        NSMenuItem *settingsItem = [[NSMenuItem alloc] initWithTitle:@"Settings" action:nil keyEquivalent:@""];
        [settingsItem setSubmenu:settings];
        [bar insertItem:settingsItem atIndex:at++];

        NSMenu *oex = [[NSMenu alloc] initWithTitle:@"OEX"];
        NSMenuItem *oexIt = add_item(oex, @"Output Expander (OEX-6sr)…", @selector(pickTag:), @"x");
        [oexIt setKeyEquivalentModifierMask:NSEventModifierFlagCommand | NSEventModifierFlagShift];
        [oexIt setTag:9];
        NSMenuItem *oexItem = [[NSMenuItem alloc] initWithTitle:@"OEX" action:nil keyEquivalent:@""];
        [oexItem setSubmenu:oex];
        [bar insertItem:oexItem atIndex:at++];

        NSMenu *floppy = [[NSMenu alloc] initWithTitle:@"Floppy"];
        [add_item(floppy, @"Disk Library…", @selector(pickTag:), @"d") setTag:14];
        [add_item(floppy, @"Choose Disks Folder…", @selector(pickTag:), @"") setTag:15];
        NSMenuItem *floppyItem = [[NSMenuItem alloc] initWithTitle:@"Floppy" action:nil keyEquivalent:@""];
        [floppyItem setSubmenu:floppy];
        [bar insertItem:floppyItem atIndex:at++];

        NSMenu *scsi = [[NSMenu alloc] initWithTitle:@"SCSI"];
        NSMenuItem *libIt = add_item(scsi, @"Drive Library…", @selector(pickTag:), @"d");
        [libIt setKeyEquivalentModifierMask:NSEventModifierFlagCommand | NSEventModifierFlagShift];
        [libIt setTag:16];
        [add_item(scsi, @"Choose Library Folder…", @selector(pickTag:), @"") setTag:17];
        [scsi addItem:[NSMenuItem separatorItem]];
        [add_item(scsi, @"Choose Drives Folder…", @selector(pickTag:), @"") setTag:10];
        [add_item(scsi, @"Mount Drive Image…", @selector(pickTag:), @"") setTag:11];
        NSMenu *create = [[NSMenu alloc] initWithTitle:@"Create Formatted Drive"];
        for (int i = 0; i < N_NEW_DRIVE_MB; i++)
            [add_item(create, [NSString stringWithUTF8String:new_drive_label(i)], @selector(pickTag:), @"") setTag:50 + i];
        NSMenuItem *createItem = [[NSMenuItem alloc] initWithTitle:@"Create Formatted Drive" action:nil keyEquivalent:@""];
        [createItem setSubmenu:create];
        [scsi addItem:createItem];
        [scsi addItem:[NSMenuItem separatorItem]];
        [add_item(scsi, @"Drives and Physical Drives…", @selector(pickTag:), @"") setTag:12];
        NSMenuItem *scsiItem = [[NSMenuItem alloc] initWithTitle:@"SCSI" action:nil keyEquivalent:@""];
        [scsiItem setSubmenu:scsi];
        [bar insertItem:scsiItem atIndex:at++];

        NSMenu *states = [[NSMenu alloc] initWithTitle:@"States"];
        NSMenu *ssave = [[NSMenu alloc] initWithTitle:@"Save State"], *sload = [[NSMenu alloc] initWithTitle:@"Load State"];
        [sload setAutoenablesItems:NO];
        for (int i = 0; i < 8; i++) {
            NSString *t = [NSString stringWithFormat:@"Slot %d", i + 1], *k = [NSString stringWithFormat:@"%d", i + 1];
            g_save_items[i] = add_item(ssave, t, @selector(pickTag:), k);
            [g_save_items[i] setKeyEquivalentModifierMask:NSEventModifierFlagCommand | NSEventModifierFlagShift];
            [g_save_items[i] setTag:70 + i];
            g_load_items[i] = add_item(sload, t, @selector(pickTag:), k);
            [g_load_items[i] setTag:80 + i];
        }
        NSMenuItem *saveItem = [[NSMenuItem alloc] initWithTitle:@"Save State" action:nil keyEquivalent:@""];
        [saveItem setSubmenu:ssave]; [states addItem:saveItem];
        NSMenuItem *loadItem = [[NSMenuItem alloc] initWithTitle:@"Load State" action:nil keyEquivalent:@""];
        [loadItem setSubmenu:sload]; [states addItem:loadItem];
        [states addItem:[NSMenuItem separatorItem]];
        [add_item(states, @"Open States Folder", @selector(pickTag:), @"") setTag:88];
        NSMenuItem *statesItem = [[NSMenuItem alloc] initWithTitle:@"States" action:nil keyEquivalent:@""];
        [statesItem setSubmenu:states];
        [bar insertItem:statesItem atIndex:at];
        return true;
    }
}

void mac_menu_set_keyboard(bool shown) {
    if (g_kb_item) [g_kb_item setState:shown ? NSControlStateValueOn : NSControlStateValueOff];
}

std::string mac_open_disk_dialog() {
    @autoreleasepool {
        NSOpenPanel *p = [NSOpenPanel openPanel];
        [p setCanChooseFiles:YES];
        [p setCanChooseDirectories:NO];
        [p setAllowsMultipleSelection:NO];
        [p setTitle:@"Open disk image"];
        if ([p runModal] != NSModalResponseOK) return "";
        NSURL *u = [[p URLs] firstObject];
        return u ? std::string([[u path] UTF8String]) : std::string();
    }
}

std::string mac_choose_folder_dialog(const std::string &title) {
    @autoreleasepool {
        NSOpenPanel *p = [NSOpenPanel openPanel];
        [p setCanChooseFiles:NO];
        [p setCanChooseDirectories:YES];
        [p setCanCreateDirectories:YES];
        [p setAllowsMultipleSelection:NO];
        [p setTitle:[NSString stringWithUTF8String:title.c_str()]];
        [p setMessage:[NSString stringWithUTF8String:title.c_str()]];
        [NSApp activateIgnoringOtherApps:YES];       // also when no window is open yet (ROMs not found)
        if ([p runModal] != NSModalResponseOK) return "";
        NSURL *u = [[p URLs] firstObject];
        return u ? std::string([[u path] UTF8String]) : std::string();
    }
}

// keep the window's content at aw:ah while the user resizes it
void mac_set_aspect(SDL_Window *w, int aw, int ah) {
    SDL_SysWMinfo wi; SDL_VERSION(&wi.version);
    if (aw <= 0 || ah <= 0 || !SDL_GetWindowWMInfo(w, &wi)) return;
    @autoreleasepool {
        NSWindow *nw = wi.info.cocoa.window;
        [nw setContentAspectRatio:NSMakeSize(aw, ah)];
    }
}

void mac_menu_set_display(bool lcd, int colour) {
    for (int i = 0; i < 2; i++) if (g_screen_items[i]) [g_screen_items[i] setState:(i == (lcd ? 1 : 0)) ? NSControlStateValueOn : NSControlStateValueOff];
    for (int i = 0; i < N_DISPLAY_COLOURS; i++) if (g_colour_items[i]) [g_colour_items[i] setState:i == colour ? NSControlStateValueOn : NSControlStateValueOff];
}

void mac_menu_set_state_slots(const std::string labels[8], const bool used[8]) {
    for (int i = 0; i < 8; i++) {
        NSString *t = [NSString stringWithUTF8String:labels[i].c_str()];
        if (g_save_items[i]) [g_save_items[i] setTitle:t];
        if (g_load_items[i]) { [g_load_items[i] setTitle:t]; [g_load_items[i] setEnabled:used[i]]; }
    }
}
