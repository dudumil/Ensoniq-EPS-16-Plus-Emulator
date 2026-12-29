// Native menu bar of the window: File (open / eject / save disk, reset, exit), View
// (keyboard strip, options), and States (save states, 8 slots). Windows: a Win32 menu on the SDL window; macOS: items in the
// application menu bar; Linux: a bar drawn by the program at the top of its window.
#pragma once
#include <SDL.h>
#include <string>

class UiText;

class NativeMenu {
public:
    enum Cmd { NONE = 0, OPEN_DISK, EJECT_DISK, SAVE_DISK, RESET, EXIT, TOGGLE_KEYBOARD, OPTIONS, RECORD_WAV, OEX,
               EXPORT_WAVS = 13,                                 // File > Export Samples to WAV
               FLOPPY_PAGE = 14, FLOPPY_FOLDER = 15,             // menu Floppy
               SCSI_LIBRARY = 16, SCSI_LIB_FOLDER = 17,          // SCSI > Drive Library, Choose Library Folder
               SCSI_FOLDER = 10, SCSI_MOUNT, SCSI_PHYSICAL,      // menu SCSI
               SCREEN_VFD = 20, SCREEN_LCD = 21,
               STATE_SAVE_0 = 70, STATE_SAVE_LAST = 77,          // States > Save State > slot 1..8
               STATE_LOAD_0 = 80, STATE_LOAD_LAST = 87,          // States > Load State > slot 1..8
               STATE_FOLDER = 88,                                // States > Open States Folder
               SCSI_CREATE_0 = 50, SCSI_CREATE_LAST = 50 + 15,   // SCSI > Create Formatted Drive: + index in NEW_DRIVE_MB
               COLOUR_0 = 30, COLOUR_LAST = 30 + 15 };   // View > Colour: COLOUR_0 + index in DISPLAY_COLOURS
    bool init(SDL_Window *w, bool keyboard_shown);   // false if the platform has no native menu
    Cmd command(const SDL_Event &e) const;            // the menu command an event carries, or NONE
    void set_keyboard(bool shown);                   // check mark of View > Show Keyboard
    void set_display(bool lcd, int colour);          // check marks of View > Screen and View > Colour
    // States menu: the label of each slot ("Slot 1  -  2026-12-10 14:32" or "Slot 1  (empty)");
    // an empty slot cannot be loaded
    void set_state_slots(const std::string labels[8], const bool used[8]);
    // keep the window's client area at w:h while the user resizes it (Windows: WM_SIZING,
    // macOS: NSWindow contentAspectRatio; elsewhere the program corrects the size afterwards)
    void set_aspect(int w, int h);
#if defined(_WIN32) || defined(__APPLE__)
    static constexpr int BAR_H = 0;                   // the system draws the menu
    bool bar_event(SDL_Event &, Cmd &) { return false; }
    void bar_draw(SDL_Renderer *, UiText &, int, int) {}
#else
    static constexpr int BAR_H = 26;                  // height of the bar (window units), above the panel
    static constexpr bool HAS_LCD = false;             // View > Screen
    // true if the menu took the event (cmd = the command chosen, or NONE); the mouse's position in the
    // events it leaves is given from the top of the panel
    bool bar_event(SDL_Event &e, Cmd &cmd);
    // draws the bar and the open menu over a window of w x (BAR_H + h)
    void bar_draw(SDL_Renderer *R, UiText &ui, int w, int h);
    ~NativeMenu();
#endif
    // file dialog for a disk image (Windows/macOS; zenity or kdialog on Linux); "" if cancelled or not available
    std::string open_disk_dialog();
    // folder picker (Windows/macOS; zenity or kdialog on Linux); "" if cancelled or not available
    std::string choose_folder_dialog(const std::string &title);
    bool active() const { return ok; }
private:
    SDL_Window *win = nullptr;
    bool ok = false;
    struct Bar; Bar *bar = nullptr;                   // (Linux)
    void *menu = nullptr;     // HMENU of View
    void *screen_menu = nullptr, *colour_menu = nullptr, *save_menu = nullptr, *load_menu = nullptr;
};
