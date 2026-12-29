// The computer keyboard in the plug-in's window: the stand-alone program's keys press the panel's
// buttons (they do not play notes). The keys arrive through VSTGUI, from the window itself or from the
// host (IPlugView::onKeyDown); some hosts send both, so a key that is already down is not pressed twice.
// Keys that are not used, and everything with Ctrl / Cmd / Alt except the shortcuts below, are left to
// the host. The same file is used in the EPS-16 Plus and EPS plug-ins.
#pragma once
#include "vstgui/vstgui.h"
#include "vstgui/lib/events.h"
#include <functional>
#include <map>
#include <set>

void panel_keys_want_all(void *window);               // panel_keys_win.cpp

class PanelKeys : public VSTGUI::IKeyboardHook {
public:
    // buttons that differ between the machines (-1 = none)
    struct Extra { int patch_left = -1, patch_right = -1, audio_a = -1, audio_b = -1; };
    PanelKeys(Extra x, std::function<void(int, bool)> press) : ex(x), press_(std::move(press)) {}

    std::function<bool()> enabled;                                   // the "Keys" switch in the window
    std::function<bool()> on_page;                                   // the Floppy / SCSI page is open (instead of the panel)
    std::function<bool(VSTGUI::VirtualKey)> page_key;                // a key for that page: true = used

    bool down(int button) const { for (auto &h : held) if (h.second == button) return true; return false; }
    void release_all() {
        std::map<uint32_t, int> h; h.swap(held); used.clear();
        for (auto &k : h) press_(k.second, false);
    }

    void onKeyboardEvent(VSTGUI::KeyboardEvent &e, VSTGUI::CFrame *) override {
        using namespace VSTGUI;
        if (e.type != EventType::KeyDown && e.type != EventType::KeyUp) return;
        VirtualKey v = e.virt;
        uint32_t c = (uint32_t)e.character;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (v == VirtualKey::None) {                                 // (some hosts send only the character)
            if (c == ' ') v = VirtualKey::Space;
            else if (c == '\r' || c == '\n') v = VirtualKey::Return;
            else if (c == 27) v = VirtualKey::Escape;
            else if (c == 8 || c == 127) v = VirtualKey::Back;
        }
        const uint32_t id = v != VirtualKey::None ? (uint32_t)v : 0x10000u + c;
        if (e.type == EventType::KeyUp) {                            // always: the button must not stay down
            auto it = held.find(id);
            if (it != held.end()) { const int b = it->second; held.erase(it); press_(b, false); e.consumed = true; }
            else if (used.erase(id)) e.consumed = true;
            else if (id >= 0x10000u && !(c >= 'a' && c <= 'z')) {    // (1 pressed and ! released: Shift went down meanwhile)
                for (auto h = held.begin(); h != held.end();)
                    if (h->first >= 0x10000u) { const int b = h->second; h = held.erase(h); press_(b, false); e.consumed = true; } else ++h;
            }
            return;
        }
        if (enabled && !enabled()) return;
        if (e.modifiers.has(ModifierKey::Alt)) return;
        const bool ctrl = e.modifiers.has(ModifierKey::Control) || e.modifiers.has(ModifierKey::Super);
        const bool shift = e.modifiers.has(ModifierKey::Shift);
        if (on_page && on_page()) {
            if (!ctrl && page_key && page_key(v)) { used.insert(id); e.consumed = true; }
            return;
        }
        if (held.count(id) || (e.isRepeat && used.count(id))) { e.consumed = true; return; }   // the key's repeats
        // Ctrl+Space or Shift+Space = Stop/Continue, Ctrl+E = FX Select: a short press (macOS does not
        // report the release of a key pressed with Cmd)
        const int tap = v == VirtualKey::Space && (ctrl || shift) ? 23 : ctrl && !shift && c == 'e' ? 7 : -1;
        if (tap >= 0) {
            if (!e.isRepeat) { press_(tap, true); press_(tap, false); }
            used.insert(id); e.consumed = true;
            return;
        }
        if (ctrl) return;                                            // the host's shortcuts
        const int b = button_for(v, c);
        if (b < 0) return;
        e.consumed = true;
        if (e.isRepeat) return;                                      // (went down before the window had the keyboard)
        held[id] = b;
        press_(b, true);
    }

private:
    int button_for(VSTGUI::VirtualKey v, uint32_t c) const {
        using K = VSTGUI::VirtualKey;
        static const int inst[8] = { 2, 8, 14, 20, 4, 34, 28, 22 };                 // Instrument/Track 1-8
        static const int page[10] = { 12, 13, 18, 19, 24, 25, 30, 31, 36, 37 };     // the numeric keypad: the page buttons as printed
        if (v >= K::F1 && v <= K::F8) return inst[(int)v - (int)K::F1];
        if (v >= K::NumPad0 && v <= K::NumPad9) return page[(int)v - (int)K::NumPad0];
        switch (v) {
        case K::Up: return 10; case K::Down: return 11; case K::Left: return 16; case K::Right: return 17;
        case K::Return: case K::Enter: return 35;
        case K::Back: case K::Escape: return 33;
        case K::Space: return 29;                                                   // Play
        case K::F11: return ex.audio_a >= 0 ? ex.audio_a : ex.patch_left;
        case K::F12: return ex.audio_b >= 0 ? ex.audio_b : ex.patch_right;
        case K::None: break;
        default: return -1;
        }
        if (c >= '1' && c <= '8') return inst[c - '1'];
        switch (c) {
        case 'r': return 3;  case 'l': return 26; case 'e': return 5;  case 'c': return 6;
        case 'g': return 15; case 'h': return 21; case 'j': return 27; case 'k': return 9;
        case 'z': case '[': return ex.patch_left;
        case 'x': case ']': return ex.patch_right;
        case 'n': return ex.audio_a;
        case 'm': return ex.audio_b;
        }
        return -1;
    }
    Extra ex;
    std::function<void(int, bool)> press_;
    std::map<uint32_t, int> held;            // key -> the button it holds down
    std::set<uint32_t> used;                 // keys that did something without holding a button
};
