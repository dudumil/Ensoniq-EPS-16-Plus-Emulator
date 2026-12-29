#include "native_menu.h"
#include "display_colours.h"
#include "new_drive_sizes.h"

#if defined(_WIN32)
#include <SDL_syswm.h>
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <vector>

namespace {
HWND hwnd_of(SDL_Window *w) {
    SDL_SysWMinfo wi; SDL_VERSION(&wi.version);
    return SDL_GetWindowWMInfo(w, &wi) ? wi.info.win.window : nullptr;
}
// Aspect ratio while resizing: SDL's window procedure is wrapped so that WM_SIZING (sent, not
// posted, so SDL's message hook does not see it) can correct the rectangle being dragged.
float g_aspect = 0;                     // client width / height (0 = free)
WNDPROC g_prev_proc = nullptr;
LRESULT CALLBACK aspect_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SIZING && g_aspect > 0 && lp) {
        RECT *r = (RECT *)lp, wr, cr;
        GetWindowRect(h, &wr); GetClientRect(h, &cr);
        int ncw = (wr.right - wr.left) - (cr.right - cr.left);      // borders, title and menu bar
        int nch = (wr.bottom - wr.top) - (cr.bottom - cr.top);
        int cw = (r->right - r->left) - ncw, ch = (r->bottom - r->top) - nch;
        if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) {                  // height drives the width
            cw = (int)(ch * g_aspect + 0.5f);
            r->right = r->left + cw + ncw;
        } else {                                                    // width drives the height
            ch = (int)(cw / g_aspect + 0.5f);
            if (wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - ch - nch;
            else r->bottom = r->top + ch + nch;
        }
        CallWindowProcW(g_prev_proc, h, msg, wp, lp);
        return TRUE;
    }
    return CallWindowProcW(g_prev_proc, h, msg, wp, lp);
}
}

void NativeMenu::set_aspect(int w, int h) {
    g_aspect = (w > 0 && h > 0) ? (float)w / h : 0;
    HWND hw = hwnd_of(win);
    if (hw && !g_prev_proc) g_prev_proc = (WNDPROC)SetWindowLongPtrW(hw, GWLP_WNDPROC, (LONG_PTR)aspect_proc);
}

bool NativeMenu::init(SDL_Window *w, bool kb) {
    win = w;
    HWND h = hwnd_of(w);
    if (!h) return false;
    HMENU bar = CreateMenu(), file = CreatePopupMenu(), view = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, OPEN_DISK, L"&Open Disk Image...\tdrag && drop");
    AppendMenuW(file, MF_STRING, EJECT_DISK, L"&Eject Disk\tCtrl+Shift+E");
    AppendMenuW(file, MF_STRING, SAVE_DISK, L"&Save Disk Changes\tCtrl+S");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, RECORD_WAV, L"Record Song to &WAV...\tCtrl+W");
    AppendMenuW(file, MF_STRING, EXPORT_WAVS, L"Export Sa&mples to WAV...");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, RESET, L"&Reset\tCtrl+R");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, EXIT, L"E&xit\tAlt+F4");
    AppendMenuW(view, MF_STRING | (kb ? MF_CHECKED : 0), TOGGLE_KEYBOARD, L"Show &Keyboard\tF9");
    HMENU screen = CreatePopupMenu(), colour = CreatePopupMenu();
    AppendMenuW(screen, MF_STRING, SCREEN_VFD, L"&VFD (original)");
    AppendMenuW(screen, MF_STRING, SCREEN_LCD, L"&LCD (purple backlight)");
    for (int i = 0; i < N_DISPLAY_COLOURS; i++) {
        const char *n = DISPLAY_COLOURS[i].name;
        std::wstring wn(n, n + strlen(n));
        AppendMenuW(colour, MF_STRING, COLOUR_0 + i, wn.c_str());
    }
    (void)screen;                               // (the EPS-16 Plus has only the VFD)
    AppendMenuW(view, MF_POPUP, (UINT_PTR)colour, L"&Colour");
    screen_menu = screen; colour_menu = colour;
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"&View");
    AppendMenuW(bar, MF_STRING, OPTIONS, L"Setti&ngs");   // the settings page (audio, MIDI, disks): Ctrl+O
    AppendMenuW(bar, MF_STRING, OEX, L"&OEX");          // the Output Expander page (AUX outputs)
    HMENU floppy = CreatePopupMenu();
    AppendMenuW(floppy, MF_STRING, FLOPPY_PAGE, L"&Disk Library...\tCtrl+D");
    AppendMenuW(floppy, MF_STRING, FLOPPY_FOLDER, L"Choose Disks &Folder...");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)floppy, L"F&loppy");
    HMENU scsi = CreatePopupMenu(), create = CreatePopupMenu();
    AppendMenuW(scsi, MF_STRING, SCSI_LIBRARY, L"Drive &Library...\tCtrl+Shift+D");
    AppendMenuW(scsi, MF_STRING, SCSI_LIB_FOLDER, L"Choose Library F&older...");
    AppendMenuW(scsi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(scsi, MF_STRING, SCSI_FOLDER, L"Choose Drives &Folder...");
    AppendMenuW(scsi, MF_STRING, SCSI_MOUNT, L"&Mount Drive Image...");
    for (int i = 0; i < N_NEW_DRIVE_MB; i++) {
        const char *n = new_drive_label(i);
        std::wstring wn(n, n + strlen(n));
        AppendMenuW(create, MF_STRING, SCSI_CREATE_0 + i, wn.c_str());
    }
    AppendMenuW(scsi, MF_POPUP, (UINT_PTR)create, L"&Create Formatted Drive");
    AppendMenuW(scsi, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(scsi, MF_STRING, SCSI_PHYSICAL, L"&Drives and Physical Drives...");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)scsi, L"&SCSI");
    HMENU states = CreatePopupMenu(), ssave = CreatePopupMenu(), sload = CreatePopupMenu();
    for (int i = 0; i < 8; i++) {
        wchar_t t[64];
        swprintf(t, 64, L"Slot &%d\tCtrl+Shift+%d", i + 1, i + 1); AppendMenuW(ssave, MF_STRING, STATE_SAVE_0 + i, t);
        swprintf(t, 64, L"Slot &%d\tCtrl+%d", i + 1, i + 1);       AppendMenuW(sload, MF_STRING, STATE_LOAD_0 + i, t);
    }
    AppendMenuW(states, MF_POPUP, (UINT_PTR)ssave, L"&Save State");
    AppendMenuW(states, MF_POPUP, (UINT_PTR)sload, L"&Load State");
    AppendMenuW(states, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(states, MF_STRING, STATE_FOLDER, L"Open States &Folder");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)states, L"S&tates");
    save_menu = ssave; load_menu = sload;
    int cw, ch; SDL_GetWindowSize(w, &cw, &ch);
    SetMenu(h, bar);
    SDL_SetWindowSize(w, cw, ch);          // keep the client area (SDL accounts for the menu bar)
    SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);
    menu = view; ok = true;
    return true;
}

NativeMenu::Cmd NativeMenu::command(const SDL_Event &e) const {
    if (!ok || e.type != SDL_SYSWMEVENT || !e.syswm.msg) return NONE;
    const auto &m = e.syswm.msg->msg.win;
    if (m.msg != WM_COMMAND || HIWORD(m.wParam) != 0) return NONE;
    int id = LOWORD(m.wParam);
    if (id >= OPEN_DISK && id <= OEX) return (Cmd)id;
    if (id == SCREEN_VFD || id == SCREEN_LCD) return (Cmd)id;
    if (id >= SCSI_FOLDER && id <= SCSI_PHYSICAL) return (Cmd)id;
    if (id == EXPORT_WAVS || id == FLOPPY_PAGE || id == FLOPPY_FOLDER || id == SCSI_LIBRARY || id == SCSI_LIB_FOLDER) return (Cmd)id;
    if (id >= SCSI_CREATE_0 && id < SCSI_CREATE_0 + N_NEW_DRIVE_MB) return (Cmd)id;
    if (id >= COLOUR_0 && id < COLOUR_0 + N_DISPLAY_COLOURS) return (Cmd)id;
    if ((id >= STATE_SAVE_0 && id <= STATE_SAVE_LAST) || (id >= STATE_LOAD_0 && id <= STATE_LOAD_LAST) || id == STATE_FOLDER) return (Cmd)id;
    return NONE;
}

void NativeMenu::set_state_slots(const std::string labels[8], const bool used[8]) {
    if (!ok) return;
    for (int i = 0; i < 8; i++) {
        int n = MultiByteToWideChar(CP_UTF8, 0, labels[i].c_str(), -1, nullptr, 0);
        std::wstring w(n > 0 ? n - 1 : 0, L'\0');
        if (n > 1) MultiByteToWideChar(CP_UTF8, 0, labels[i].c_str(), -1, &w[0], n);
        std::wstring ws = w + L"\tCtrl+Shift+" + std::to_wstring(i + 1), wl = w + L"\tCtrl+" + std::to_wstring(i + 1);
        ModifyMenuW((HMENU)save_menu, STATE_SAVE_0 + i, MF_BYCOMMAND | MF_STRING, STATE_SAVE_0 + i, ws.c_str());
        ModifyMenuW((HMENU)load_menu, STATE_LOAD_0 + i, MF_BYCOMMAND | MF_STRING | (used[i] ? 0 : MF_GRAYED), STATE_LOAD_0 + i, wl.c_str());
    }
}

void NativeMenu::set_display(bool lcd, int colour) {
    if (!ok) return;
    CheckMenuRadioItem((HMENU)screen_menu, SCREEN_VFD, SCREEN_LCD, lcd ? SCREEN_LCD : SCREEN_VFD, MF_BYCOMMAND);
    CheckMenuRadioItem((HMENU)colour_menu, COLOUR_0, COLOUR_0 + N_DISPLAY_COLOURS - 1, COLOUR_0 + colour, MF_BYCOMMAND);
}

void NativeMenu::set_keyboard(bool shown) {
    if (ok) CheckMenuItem((HMENU)menu, TOGGLE_KEYBOARD, MF_BYCOMMAND | (shown ? MF_CHECKED : MF_UNCHECKED));
}

std::string NativeMenu::open_disk_dialog() {
    wchar_t buf[1024] = L"";
    OPENFILENAMEW of{}; of.lStructSize = sizeof of; of.hwndOwner = hwnd_of(win);
    of.lpstrFilter = L"Disk images and instruments (*.img;*.ede;*.eda;*.hfe;*.efe;*.efa;*.iso;*.hda)\0*.img;*.ede;*.eda;*.hfe;*.efe;*.efa;*.iso;*.hda\0All files (*.*)\0*.*\0";
    of.lpstrFile = buf; of.nMaxFile = 1024; of.lpstrTitle = L"Open disk image";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&of)) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, &s[0], n, nullptr, nullptr);
    return s;
}

std::string NativeMenu::choose_folder_dialog(const std::string &title) {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::wstring wt(title.begin(), title.end());
    BROWSEINFOW bi{}; bi.hwndOwner = hwnd_of(win); bi.lpszTitle = wt.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    std::string s;
    if (PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi)) {
        wchar_t buf[MAX_PATH * 4] = L"";
        if (SHGetPathFromIDListW(id, buf)) {
            int n = WideCharToMultiByte(CP_UTF8, 0, buf, -1, nullptr, 0, nullptr, nullptr);
            s.assign(n > 0 ? n - 1 : 0, '\0');
            if (n > 1) WideCharToMultiByte(CP_UTF8, 0, buf, -1, &s[0], n, nullptr, nullptr);
        }
        CoTaskMemFree(id);
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return s;
}

#elif defined(__APPLE__)
// implemented in mac/menu_mac.mm (pushes SDL user events)
extern bool mac_menu_init(Uint32 event_type, bool kb);
extern void mac_menu_set_keyboard(bool shown);
extern void mac_menu_set_display(bool lcd, int colour);
extern void mac_menu_set_state_slots(const std::string labels[8], const bool used[8]);
extern std::string mac_open_disk_dialog();
extern std::string mac_choose_folder_dialog(const std::string &title);
extern void mac_set_aspect(SDL_Window *w, int aw, int ah);
static Uint32 g_menu_event = 0;

bool NativeMenu::init(SDL_Window *w, bool kb) {
    win = w;
    g_menu_event = SDL_RegisterEvents(1);
    if (g_menu_event == (Uint32)-1) return false;
    ok = mac_menu_init(g_menu_event, kb);
    return ok;
}
NativeMenu::Cmd NativeMenu::command(const SDL_Event &e) const {
    if (!ok || e.type != g_menu_event) return NONE;
    return (Cmd)e.user.code;
}
void NativeMenu::set_keyboard(bool shown) { if (ok) mac_menu_set_keyboard(shown); }
void NativeMenu::set_display(bool lcd, int colour) { if (ok) mac_menu_set_display(lcd, colour); }
void NativeMenu::set_state_slots(const std::string l[8], const bool u[8]) { if (ok) mac_menu_set_state_slots(l, u); }
void NativeMenu::set_aspect(int w, int h) { if (win) mac_set_aspect(win, w, h); }
std::string NativeMenu::open_disk_dialog() { return mac_open_disk_dialog(); }
std::string NativeMenu::choose_folder_dialog(const std::string &t) { return mac_choose_folder_dialog(t); }

#else
// ---- Linux (and others): there is no menu bar to use without a toolkit, so the program draws one at the
// top of its window, with the same menus as on Windows and macOS.
#include "ui_text.h"
#include <algorithm>
#include <cstdio>
#include <sys/wait.h>
#include <vector>

struct NativeMenu::Bar {
    struct Item { std::string text, keys; int cmd = 0; bool sep = false, mark = false, on = true; std::vector<Item> sub; };
    struct Top { std::string text; char key; int cmd; std::vector<Item> items; };
    struct Box { SDL_Rect r{ 0, 0, 0, 0 }; std::vector<SDL_Rect> rows; };
    // what the menus show
    bool kb = true, lcd = false; int colour = 0;
    std::string slot[8]; bool used[8] = {};
    // what is open, and where it was drawn
    int open = -1, hot = -1, sub = -1, sub_hot = -1, bar_hot = -1;
    std::vector<SDL_Rect> tops;
    Box main_box, sub_box;

    static Item it(const char *t, int cmd, const char *keys = "") { Item i; i.text = t; i.cmd = cmd; i.keys = keys; return i; }
    static Item line() { Item i; i.sep = true; i.on = false; return i; }
    std::vector<Top> build() const {
        Item screen = it("Screen", 0), colours = it("Colour", 0), create = it("Create Formatted Drive", 0), save = it("Save State", 0), load = it("Load State", 0);
        screen.sub = { it("VFD (original)", SCREEN_VFD), it("LCD", SCREEN_LCD) };
        screen.sub[lcd ? 1 : 0].mark = true;
        for (int i = 0; i < N_DISPLAY_COLOURS; i++) { colours.sub.push_back(it(DISPLAY_COLOURS[i].name, COLOUR_0 + i)); colours.sub.back().mark = i == colour; }
        for (int i = 0; i < N_NEW_DRIVE_MB; i++) create.sub.push_back(it(new_drive_label(i), SCSI_CREATE_0 + i));
        for (int i = 0; i < 8; i++) {
            const std::string n = std::to_string(i + 1), t = slot[i].empty() ? "Slot " + n : slot[i];
            save.sub.push_back(it(t.c_str(), STATE_SAVE_0 + i, ("Ctrl+Shift+" + n).c_str()));
            load.sub.push_back(it(t.c_str(), STATE_LOAD_0 + i, ("Ctrl+" + n).c_str())); load.sub.back().on = used[i];
        }
        Item keyboard = it("Show Keyboard", TOGGLE_KEYBOARD, "F9"); keyboard.mark = kb;
        std::vector<Item> view = { keyboard };
        if (HAS_LCD) view.push_back(screen);
        view.push_back(colours);
        return {
            { "File", 'f', 0, { it("Open Disk Image...", OPEN_DISK, "drag & drop"), it("Eject Disk", EJECT_DISK, "Ctrl+Shift+E"), it("Save Disk Changes", SAVE_DISK, "Ctrl+S"), line(),
                                it("Record Song to WAV...", RECORD_WAV, "Ctrl+W"), it("Export Samples to WAV...", EXPORT_WAVS, "Ctrl+Shift+W"), line(),
                                it("Reset", RESET, "Ctrl+R"), line(), it("Exit", EXIT) } },
            { "View", 'v', 0, view },
            { "Settings", 'n', OPTIONS, {} },
            { "OEX", 'o', OEX, {} },
            { "Floppy", 'l', 0, { it("Disk Library...", FLOPPY_PAGE, "Ctrl+D"), it("Choose Disks Folder...", FLOPPY_FOLDER) } },
            { "SCSI", 's', 0, { it("Drive Library...", SCSI_LIBRARY, "Ctrl+Shift+D"), it("Choose Library Folder...", SCSI_LIB_FOLDER), line(),
                                it("Choose Drives Folder...", SCSI_FOLDER), it("Mount Drive Image...", SCSI_MOUNT), create, line(),
                                it("Drives and Physical Drives...", SCSI_PHYSICAL) } },
            { "States", 't', 0, { save, load, line(), it("Open States Folder", STATE_FOLDER) } },
        };
    }
    void close() { open = hot = sub = sub_hot = -1; main_box = Box(); sub_box = Box(); }
    void show(int i) { close(); open = i; }
    static bool in(const SDL_Rect &r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
    static int row_at(const Box &b, int x, int y) { for (size_t i = 0; i < b.rows.size(); i++) if (in(b.rows[i], x, y)) return (int)i; return -1; }
    int top_at(int x, int y) const { for (size_t i = 0; i < tops.size(); i++) if (in(tops[i], x, y)) return (int)i; return -1; }
    // the next row up or down that can be chosen
    static int step(const std::vector<Item> &v, int from, int dir) {
        const int n = (int)v.size();
        if (from < 0) from = dir > 0 ? -1 : n;
        for (int k = 0; k < n; k++) { from = (from + dir + n) % n; if (v[from].on) return from; }
        return -1;
    }
};

NativeMenu::~NativeMenu() { delete bar; }
bool NativeMenu::init(SDL_Window *w, bool kb) {
    win = w;
    if (!bar) bar = new Bar;
    bar->kb = kb;
    return ok = true;
}
NativeMenu::Cmd NativeMenu::command(const SDL_Event &) const { return NONE; }
void NativeMenu::set_keyboard(bool shown) { if (bar) bar->kb = shown; }
void NativeMenu::set_display(bool lcd, int colour) { if (bar) { bar->lcd = lcd; bar->colour = colour; } }
void NativeMenu::set_state_slots(const std::string l[8], const bool u[8]) { if (bar) for (int i = 0; i < 8; i++) { bar->slot[i] = l[i]; bar->used[i] = u[i]; } }
void NativeMenu::set_aspect(int, int) {}   // the program corrects the size after a resize

bool NativeMenu::bar_event(SDL_Event &e, Cmd &cmd) {
    cmd = NONE;
    if (!bar) return false;
    Bar &b = *bar;
    auto choose = [&](const Bar::Item &i) { if (i.on && !i.sep && i.sub.empty()) { cmd = (Cmd)i.cmd; b.close(); } };
    switch (e.type) {
    case SDL_MOUSEMOTION: {
        const int x = e.motion.x, y = e.motion.y, t = b.top_at(x, y);
        b.bar_hot = t;
        if (b.open < 0) { e.motion.y -= BAR_H; return false; }
        if (t >= 0 && t != b.open) b.show(t);                 // along the bar with a menu open: the next one opens
        else if (b.sub >= 0 && Bar::in(b.sub_box.r, x, y)) { b.sub_hot = Bar::row_at(b.sub_box, x, y); b.hot = b.sub; }
        else if (Bar::in(b.main_box.r, x, y)) {
            const int h = Bar::row_at(b.main_box, x, y);
            const auto tops = b.build();
            b.hot = h; b.sub_hot = -1;
            if (h >= 0 && b.sub != h) { b.sub = !tops[b.open].items[h].sub.empty() ? h : -1; b.sub_box = Bar::Box(); }
        } else { b.hot = b.sub; b.sub_hot = -1; }
        return true;
    }
    case SDL_MOUSEBUTTONDOWN: {
        const int x = e.button.x, y = e.button.y;
        if (y >= 0 && y < BAR_H) {
            const int t = b.top_at(x, y), was = b.open;
            b.close();
            if (t < 0 || e.button.button != SDL_BUTTON_LEFT) return true;
            const auto tops = b.build();
            if (tops[t].items.empty()) cmd = (Cmd)tops[t].cmd;
            else if (t != was) b.show(t);
            return true;
        }
        if (b.open < 0) { e.button.y -= BAR_H; return false; }
        if (!Bar::in(b.main_box.r, x, y) && !(b.sub >= 0 && Bar::in(b.sub_box.r, x, y))) b.close();   // (a click elsewhere only closes it)
        return true;
    }
    case SDL_MOUSEBUTTONUP: {
        if (b.open < 0) { e.button.y -= BAR_H; return false; }
        const int x = e.button.x, y = e.button.y;
        const auto tops = b.build();
        const auto &items = tops[b.open].items;
        if (b.sub >= 0 && Bar::in(b.sub_box.r, x, y)) { const int h = Bar::row_at(b.sub_box, x, y); if (h >= 0) choose(items[b.sub].sub[h]); }
        else if (Bar::in(b.main_box.r, x, y)) { const int h = Bar::row_at(b.main_box, x, y); if (h >= 0) choose(items[h]); }
        return true;
    }
    case SDL_MOUSEWHEEL: case SDL_TEXTINPUT: return b.open >= 0;
    case SDL_WINDOWEVENT:
        if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST || e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) b.close();
        if (e.window.event == SDL_WINDOWEVENT_LEAVE) b.bar_hot = -1;
        return false;
    case SDL_KEYDOWN: {
        const SDL_Keycode k = e.key.keysym.sym;
        const auto tops = b.build();
        if ((e.key.keysym.mod & KMOD_LALT) && !(e.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)))
            for (size_t i = 0; i < tops.size(); i++) if (k == (SDL_Keycode)tops[i].key) {
                b.close();
                if (tops[i].items.empty()) cmd = (Cmd)tops[i].cmd;
                else { b.show((int)i); b.hot = Bar::step(tops[i].items, -1, 1); }
                return true;
            }
        if (b.open < 0) return false;
        const auto &items = tops[b.open].items;
        const bool insub = b.sub >= 0 && b.sub_hot >= 0;
        auto side = [&](int dir) {                            // the menu to the left or right (those that open)
            int t = b.open;
            do t = (t + dir + (int)tops.size()) % (int)tops.size(); while (tops[t].items.empty());
            b.show(t); b.hot = Bar::step(tops[t].items, -1, 1);
        };
        switch (k) {
        case SDLK_ESCAPE: if (insub) { b.sub = b.sub_hot = -1; } else b.close(); break;
        case SDLK_DOWN: case SDLK_UP: {
            const int d = k == SDLK_DOWN ? 1 : -1;
            if (insub) b.sub_hot = Bar::step(items[b.sub].sub, b.sub_hot, d); else { b.sub = -1; b.hot = Bar::step(items, b.hot, d); }
            break;
        }
        case SDLK_RIGHT: case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
            if (insub) { if (k == SDLK_RIGHT) side(1); else choose(items[b.sub].sub[b.sub_hot]); }
            else if (b.hot >= 0 && !items[b.hot].sub.empty()) { b.sub = b.hot; b.sub_box = Bar::Box(); b.sub_hot = Bar::step(items[b.sub].sub, -1, 1); }
            else if (k == SDLK_RIGHT) side(1);
            else if (b.hot >= 0) choose(items[b.hot]);
            break;
        case SDLK_LEFT: if (insub) { b.sub = b.sub_hot = -1; } else side(-1); break;
        default: break;
        }
        return true;
    }
    default: return false;
    }
}

void NativeMenu::bar_draw(SDL_Renderer *R, UiText &ui, int w, int h) {
    if (!bar) return;
    Bar &b = *bar;
    const auto F = UiText::BODY;
    const int ROW = 25, SEP = 9, PADX = 28;
    const uint32_t INK = 0xdcdde0, DIM = 0x7c7e84, HOT = display_colour(b.colour).accent, BG = 0x1c1d20;
    const bool caps = ui.caps;
    ui.caps = false;
    auto fill = [&](int x, int y, int ww, int hh, uint32_t c) {
        SDL_SetRenderDrawColor(R, (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255);
        SDL_Rect r{ x, y, ww, hh }; SDL_RenderFillRect(R, &r);
    };
    auto text = [&](const std::string &t, int x, int y, int hh, uint32_t c, int align = 0) { ui.draw(F, t, (float)x, y + (hh - ui.line(F)) / 2.0f, c, 0, align); };
    const auto tops = b.build();
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
    fill(0, 0, w, BAR_H, BG); fill(0, BAR_H - 1, w, 1, 0x050506);
    b.tops.clear();
    int x = 6;
    for (size_t i = 0; i < tops.size(); i++) {
        const int tw = (int)ui.width(F, tops[i].text) + 22;
        const SDL_Rect r{ x, 0, tw, BAR_H - 1 };
        b.tops.push_back(r);
        if ((int)i == b.open) fill(r.x, r.y, r.w, r.h, HOT);
        else if ((int)i == b.bar_hot && b.open < 0) fill(r.x, r.y, r.w, r.h, 0x34363b);
        text(tops[i].text, x + tw / 2, 0, BAR_H - 1, (int)i == b.open ? 0xffffff : INK, 1);
        x += tw;
    }
    auto popup = [&](const std::vector<Bar::Item> &v, int px, int py, int hot, Bar::Box &box) {
        int tw = 0, kw = 0, ph = 8;
        for (const auto &i : v) {
            tw = std::max(tw, (int)ui.width(F, i.text)); kw = std::max(kw, (int)ui.width(F, i.keys)); ph += i.sep ? SEP : ROW;
        }
        const int pw = PADX + tw + (kw ? kw + 30 : 0) + 26;
        if (px + pw > w - 2) px = std::max(2, w - 2 - pw);
        if (py + ph > BAR_H + h - 2) py = std::max(BAR_H, BAR_H + h - 2 - ph);
        box.r = { px, py, pw, ph }; box.rows.clear();
        fill(px - 1, py - 1, pw + 2, ph + 2, 0x4a4c51); fill(px, py, pw, ph, 0x232427);
        int y = py + 4;
        for (size_t k = 0; k < v.size(); k++) {
            const auto &i = v[k];
            if (i.sep) { fill(px + 8, y + SEP / 2, pw - 16, 1, 0x3c3d42); box.rows.push_back({ px, y, 0, 0 }); y += SEP; continue; }
            box.rows.push_back({ px, y, pw, ROW });
            const bool lit = (int)k == hot && i.on;
            if (lit) fill(px + 3, y, pw - 6, ROW, HOT);
            const uint32_t c = !i.on ? DIM : lit ? 0xffffff : INK;
            if (i.mark) fill(px + 12, y + ROW / 2 - 3, 6, 6, c);
            text(i.text, px + PADX, y, ROW, c);
            if (!i.keys.empty()) text(i.keys, px + pw - 14, y, ROW, lit ? 0xffffff : DIM, 2);
            if (!i.sub.empty()) for (int q = 0; q < 5; q++) fill(px + pw - 16 + q, y + ROW / 2 - 4 + q, 1, 9 - 2 * q, c);   // the arrow
            y += ROW;
        }
    };
    if (b.open >= 0) {
        const auto &items = tops[b.open].items;
        popup(items, b.tops[b.open].x, BAR_H, b.hot, b.main_box);
        if (b.sub >= 0) popup(items[b.sub].sub, b.main_box.r.x + b.main_box.r.w - 2, b.main_box.rows[b.sub].y - 4, b.sub_hot, b.sub_box);
    }
    ui.caps = caps;
}

// ---- file and folder dialogs: zenity (GNOME) or kdialog (KDE), whichever is installed
static std::string quoted(const std::string &s) { std::string r = "'"; for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; } return r + "'"; }
static std::string run_dialog(const std::string cmds[2], SDL_Window *win) {
    for (int k = 0; k < 2; k++) {
        FILE *f = popen((cmds[k] + " 2>/dev/null").c_str(), "r");
        if (!f) continue;
        char buf[4096]; std::string out;
        while (fgets(buf, sizeof buf, f)) out += buf;
        const int rc = pclose(f);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
        if (rc == 0 && !out.empty()) return out;
        if (rc == 0 || (WIFEXITED(rc) && WEXITSTATUS(rc) == 1)) return "";   // cancelled
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "No file dialog",
        "To choose files and folders here, install \"zenity\" or \"kdialog\" with your distribution's package manager.\n\n"
        "Disk images and instruments can also be dropped on the window.", win);
    return "";
}
std::string NativeMenu::open_disk_dialog() {
    std::string pat, upper;
    for (const char *e : { "img", "ede", "eda", "hfe", "efe", "efa", "iso", "hda" }) {
        std::string u; for (const char *c = e; *c; c++) u += (char)(*c - 32);
        pat += std::string(" *.") + e; upper += " *." + u;
    }
    pat = pat.substr(1) + upper;
    const std::string cmds[2] = { "zenity --file-selection --title='Open disk image' --file-filter=" + quoted("Disk images and instruments | " + pat) + " --file-filter='All files | *'",
                                  "kdialog --title 'Open disk image' --getopenfilename . " + quoted("Disk images and instruments (" + pat + ")") };
    return run_dialog(cmds, win);
}
std::string NativeMenu::choose_folder_dialog(const std::string &title) {
    const std::string cmds[2] = { "zenity --file-selection --directory --title=" + quoted(title),
                                  "kdialog --title " + quoted(title) + " --getexistingdirectory ." };
    return run_dialog(cmds, win);
}
#endif
