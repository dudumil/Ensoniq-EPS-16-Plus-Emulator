// EPS-16 Plus emulator - SDL2 front end
//   rack front panel (display, LEDs, 38 buttons, sliders, drive), 61-note keyboard, audio output,
//   MIDI in/out (RtMidi, optional), floppy image insert/eject (drag & drop).
#include "eps16.h"
#include "vfd.h"
#include "rack_ui.h"
#include "efe_disk.h"
#include "ui_text.h"
#include "native_menu.h"
#include "free_notice.h"
#include "win/eps16_icon64.h"
#include "audio_io.h"
#include "search_dirs.h"
#include "hfe_image.h"
#include "settings.h"
#include "midi_pacer.h"
#include "safe_start.h"
#include "oex_title.h"
#include "floppy_page.h"
#include "scsi_page.h"
#include "state_slots.h"
#include "display_colours.h"
#include "faceplate.h"
#include "hq_scale.h"
#include "sample_export.h"
#include "raw_disk.h"
#include "new_drive_sizes.h"
#include "wav_recorder.h"
#include <SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <algorithm>
#include <cctype>
#include <vector>
#include <deque>
#include <map>
#include <thread>
#include <atomic>
#include <chrono>
#include <mutex>
#include <memory>
#include <filesystem>
#include <cmath>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include "../third_party/font8x8_basic.h"
#ifdef EPS_WITH_RTMIDI
#include "../third_party/RtMidi.h"
#endif

// the wheel in notches, with the fractions of trackpads and smooth wheels
static float wheel_y(const SDL_MouseWheelEvent &w) {
#if SDL_VERSION_ATLEAST(2, 0, 18)
    return w.preciseY;
#else
    return (float)w.y;
#endif
}

// ------------------------------------------------------------------ window layout
// The rack front panel fills the top (see rack_ui.*); below it a strip with pitch/mod wheels
// and a 61-note keyboard (the rack has none: it is for playing with the mouse or the computer
// keyboard), then the status lines.
static const int W = 1400, H = 606;                    // full window (with the keyboard strip)                    // full window (with the keyboard strip)
static const int STRIP_Y = 398, STATUS_Y = 606;
static const int STATUS_H = 0;                         // (the status line is gone: menus + window title)
// current layout: the keyboard strip can be hidden (F9 / TECLADO), leaving just the rack
static int H_cur = H, status_y = STATUS_Y;

// ------------------------------------------------------------------ drawing
static SDL_Renderer *R;

static void fill(int x, int y, int w, int h, uint32_t c) {
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, 255);
    SDL_Rect r{x, y, w, h}; SDL_RenderFillRect(R, &r);
}
static void frame(int x, int y, int w, int h, uint32_t c) {
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, 255);
    SDL_Rect r{x, y, w, h}; SDL_RenderDrawRect(R, &r);
}
// a rectangle shaded from colour a to colour b (top to bottom, or left to right), with alpha
// (0xAARRGGBB; alpha 0 in both = opaque)
static void grad(float x, float y, float w, float h, uint32_t a, uint32_t b, bool horizontal = false) {
    auto col = [](uint32_t c, bool opaque) {
        return SDL_Color{ (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, opaque ? (uint8_t)255 : (uint8_t)(c >> 24) };
    };
    const bool opaque = (a >> 24) == 0 && (b >> 24) == 0;
    SDL_Color ca = col(a, opaque), cb = col(b, opaque);
    SDL_Vertex v[4] = {
        { { x, y },         ca, { 0, 0 } },
        { { x + w, y },     horizontal ? cb : ca, { 0, 0 } },
        { { x + w, y + h }, cb, { 0, 0 } },
        { { x, y + h },     horizontal ? ca : cb, { 0, 0 } },
    };
    const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    if (!opaque) SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(R, nullptr, v, 4, idx, 6);
    if (!opaque) SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
}
static void glyph(int x, int y, unsigned char ch, int s, uint32_t c, bool dots = false) {
    if (ch > 127) ch = '?';
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, 255);
    for (int row = 0; row < 8; row++) {
        uint8_t bits = (uint8_t)font8x8_basic[ch][row];
        for (int col = 0; col < 8; col++) if (bits & (1 << col)) {
            SDL_Rect r{x + col * s, y + row * s, dots ? s - 1 : s, dots ? s - 1 : s};
            SDL_RenderFillRect(R, &r);
        }
    }
}
static void text(int x, int y, const char *t, int s, uint32_t c) {
    for (; *t; t++, x += 8 * s) glyph(x, y, (unsigned char)*t, s, c);
}
static void text_c(int cx, int y, const char *t, int s, uint32_t c) {
    // centred; '\n' starts a new line (block is vertically centred on y)
    std::vector<std::string> lines(1);
    for (const char *p = t; *p; p++) { if (*p == '\n') lines.emplace_back(); else lines.back() += *p; }
    int y0 = y - (int)(lines.size() - 1) * 5 * s;
    for (size_t i = 0; i < lines.size(); i++)
        text(cx - (int)lines[i].size() * 4 * s, y0 + (int)i * 10 * s, lines[i].c_str(), s, c);
}

// ------------------------------------------------------------------ keyboard
static const int KEYS = 61, KB_X = 176, KB_Y = 412, KB_W = 1206, KB_H = 182;
static bool is_black(int k) { int n = k % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; }
static int white_index(int k) { static const int wi[12] = {0,0,1,1,2,3,3,4,4,5,5,6}; return (k / 12) * 7 + wi[k % 12]; }
static const int WHITE = 36;
// The keys are laid out on the screen's own pixels (the window is usually scaled): every white key
// is the same number of pixels wide with the same gap after it, every black key the same width and
// centred on the gap between its two white keys. kb_sx / kb_vx: the renderer's scale and viewport
// offset, set before the keys are drawn (and used by the hit test, so both always agree).
static float kb_sx = 1.0f, kb_vx = 0.0f;
static SDL_FRect key_rectf(int k) {
    const float sx = kb_sx > 0 ? kb_sx : 1.0f;
    const int pitch = std::max(4, (int)std::floor(KB_W * sx / WHITE));          // (screen pixels)
    const int gap = std::max(1, (int)std::lround(sx));
    const int x0 = (int)std::lround((KB_X + kb_vx) * sx + (KB_W * sx - pitch * WHITE) / 2.0f);
    auto lg = [sx](float px) { return px / sx - kb_vx; };                         // screen -> window units
    if (!is_black(k)) {
        const int xp = x0 + white_index(k) * pitch;
        return SDL_FRect{ lg((float)xp), (float)KB_Y, (pitch - gap) / sx, (float)KB_H };
    }
    int bw = (int)std::lround(pitch * 0.64);
    if ((bw - gap) % 2) bw++;                                                    // (so that it sits exactly centred on the gap)
    const int xp = x0 + (white_index(k) + 1) * pitch - gap - (bw - gap) / 2;
    return SDL_FRect{ lg((float)xp), (float)KB_Y, bw / sx, KB_H * 62 / 100.0f };
}
static SDL_Rect key_rect(int k) {
    SDL_FRect f = key_rectf(k);
    return SDL_Rect{ (int)std::lround(f.x), (int)f.y, (int)std::lround(f.w), (int)f.h };
}
static int key_at(int x, int y) {
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < KEYS; k++) {
            if (is_black(k) != (pass == 0)) continue;
            SDL_FRect r = key_rectf(k);
            if (pass == 1) { r.w += (kb_sx > 0 ? 1.0f / kb_sx : 1.0f) * std::max(1.0f, std::round(kb_sx)); }   // (the gap counts as the key to its left)
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return k;
        }
    return -1;
}
static void fillf(float x, float y, float w, float h, uint32_t c) {
    SDL_SetRenderDrawColor(R, c >> 16, (c >> 8) & 255, c & 255, 255);
    SDL_FRect r{ x, y, w, h }; SDL_RenderFillRectF(R, &r);
}

// ------------------------------------------------------------------ analog controls
// left of the keys, as on the keyboard models: the pitch and mod wheels, each in its slot
static const int WHEEL_X[2] = { 50, 102 }, WHEEL_Y = 432, WHEEL_W = 24, WHEEL_H = 128;
// value 0..1 mapped onto the 10-bit A/D channel of the controller
struct Ctl { int ch; const char *label; float x, y, w, h; bool vertical; bool spring; double val; bool on_rack; };
static std::vector<Ctl> make_controls(const RackUI &rack) {
    RackUI::Slider v = rack.volume_slider(), d = rack.data_slider();
    return {
        { Eps16::AN_PITCH,  "Pitch", (float)WHEEL_X[0], (float)WHEEL_Y, (float)WHEEL_W, (float)WHEEL_H, true,  true,  0.5, false },
        { Eps16::AN_MOD,    "Mod",   (float)WHEEL_X[1], (float)WHEEL_Y, (float)WHEEL_W, (float)WHEEL_H, true,  false, 0.0, false },
        { Eps16::AN_DATA,   "DATA ENTRY", d.x, d.y, d.w, d.h, true, false, 0.5, true },
        { Eps16::AN_VOLUME, "VOLUME",     v.x, v.y, v.w, v.h, true, false, 1.0, true },
    };
}
static uint16_t ctl_raw(const Ctl &c) {
    double v = c.val < 0 ? 0 : c.val > 1 ? 1 : c.val;
    // The OS reads the sliders against the reference input (AN7 = 600): Volume is at maximum from
    // ~1.6 x the reference, Data Entry spans about 0.48..1.6 x the reference (-99..+99 measured).
    if (c.ch == Eps16::AN_VOLUME) return (uint16_t)(v * 1023);
    // A real Data Entry slider never reads exactly 0 at the bottom. The OS treats a reading of 0
    // as a moving slider and keeps forcing the value to the minimum, which locked the arrows.
    // the Data Entry slider: the OS reaches the top of a 0..99 parameter at about 1000 (it averages
    // the readings: stopping at 940 gave 96-97 of 99)
    if (c.ch == Eps16::AN_DATA) return (uint16_t)(280 + v * (1020 - 280));
    return (uint16_t)(v * 1023);
}
static bool ctl_hit(const Ctl &c, int x, int y) {      // the knob overhangs the travel a little
    float m = c.on_rack ? 16 : 0;
    return x >= c.x && x < c.x + c.w && y >= c.y - m && y < c.y + c.h + m;
}
static void ctl_from_mouse(Ctl &c, int x, int y) {
    c.val = c.vertical ? 1.0 - (double)(y - c.y) / c.h : (double)(x - c.x) / c.w;
    if (c.val < 0) c.val = 0; if (c.val > 1) c.val = 1;
}

// ------------------------------------------------------------------ MIDI in, shown on the screen
// The bytes from the MIDI input go to the machine as they are; this follows them too, so that the
// keyboard, the wheels and the Patch Select buttons in the window move with what is played on a
// MIDI keyboard (notes on any channel, pitch bend, controller 1 = mod wheel, controller 70 =
// Patch Select: 0x40 left, 0x20 right). Written by the emulation
// thread, read by the drawing.
struct MidiView {
    std::atomic<uint16_t> note[KEYS];             // one bit per channel holding the key (notes 36..96)
    std::atomic<int> bend{8192}, mod{0}, patch{0};
    std::atomic<uint32_t> bend_seq{0}, mod_seq{0};
    uint8_t status = 0, d0 = 0; int need = 0, got = 0; bool sysex = false;
    MidiView() { for (auto &n : note) n.store(0); }
    void clear_channel(int ch) { for (auto &n : note) n.fetch_and((uint16_t)~(1u << ch)); }
    void message(uint8_t st, uint8_t a, uint8_t b) {
        const int ch = st & 15;
        switch (st & 0xf0) {
        case 0x90: if (b) { if (a >= 36 && a < 36 + KEYS) note[a - 36].fetch_or((uint16_t)(1u << ch)); break; }
                   [[fallthrough]];
        case 0x80: if (a >= 36 && a < 36 + KEYS) note[a - 36].fetch_and((uint16_t)~(1u << ch)); break;
        case 0xe0: bend.store(a | (b << 7)); bend_seq++; break;
        case 0xb0:
            if (a == 1) { mod.store(b); mod_seq++; }
            else if (a == 70) patch.store(b);
            else if (a == 121) { bend.store(8192); bend_seq++; mod.store(0); mod_seq++; }
            else if (a == 120 || a == 123) clear_channel(ch);
            break;
        }
    }
    void byte(uint8_t x) {
        if (x >= 0xf8) return;                                    // realtime: running status kept
        if (x == 0xf0) { sysex = true; status = 0; return; }
        if (x >= 0xf1) { sysex = false; status = 0; return; }     // other system messages (and F7)
        if (x & 0x80) {
            sysex = false; status = x; got = 0;
            need = ((x & 0xf0) == 0xc0 || (x & 0xf0) == 0xd0) ? 1 : 2;
            return;
        }
        if (sysex || !status) return;
        if (got == 0) d0 = x;
        if (++got < need) return;
        got = 0;
        message(status, d0, need == 2 ? x : 0);
    }
};
static MidiView midi_view;

// ------------------------------------------------------------------ audio ring buffer
// Single producer (emulation thread) / single consumer (audio callback). One frame = 8 floats:
// main L/R, AUX1 L/R, AUX2 L/R, AUX3 L/R.
struct AudioRing {
    static constexpr int CH = 8;
    explicit AudioRing(size_t frames) : buf(frames * CH), cap(frames) {}
    size_t size() const { return w.load(std::memory_order_acquire) - r.load(std::memory_order_acquire); }
    bool push(const float *f) {
        size_t wi = w.load(std::memory_order_relaxed);
        if (wi - r.load(std::memory_order_acquire) >= cap) return false;
        memcpy(&buf[(wi % cap) * CH], f, CH * sizeof(float));
        w.store(wi + 1, std::memory_order_release);
        return true;
    }
    bool pop(float *f) {
        size_t ri = r.load(std::memory_order_relaxed);
        if (ri == w.load(std::memory_order_acquire)) return false;
        memcpy(f, &buf[(ri % cap) * CH], CH * sizeof(float));
        r.store(ri + 1, std::memory_order_release);
        return true;
    }
    void reset() { r.store(0); w.store(0); }      // only while neither side is running
private:
    std::vector<float> buf;
    size_t cap;
    std::atomic<size_t> w{0}, r{0};
};

// ------------------------------------------------------------------ MIDI ports
// Input bytes are queued by the RtMidi thread and fed to the machine by the emulation thread.
struct MidiPorts {
    std::mutex qmx, pmx;                 // queue / ports (the input callback only takes qmx)
    std::deque<uint8_t> q;
    std::string in_name, out_name, error;
#ifdef EPS_WITH_RTMIDI
    std::unique_ptr<RtMidiIn> in;
    std::unique_ptr<RtMidiOut> out;
#endif
    std::vector<std::string> in_ports() {
        std::vector<std::string> r;
#ifdef EPS_WITH_RTMIDI
        try { RtMidiIn p; for (unsigned i = 0; i < p.getPortCount(); i++) r.push_back(p.getPortName(i)); } catch (...) {}
#endif
        return r;
    }
    std::vector<std::string> out_ports() {
        std::vector<std::string> r;
#ifdef EPS_WITH_RTMIDI
        try { RtMidiOut p; for (unsigned i = 0; i < p.getPortCount(); i++) r.push_back(p.getPortName(i)); } catch (...) {}
#endif
        return r;
    }
    // open the named ports ("" = none); returns false and sets `error` if something failed
    bool apply(const std::string &inn, const std::string &outn) {
        std::lock_guard<std::mutex> g(pmx);
        error.clear();
#ifdef EPS_WITH_RTMIDI
        in.reset(); out.reset(); in_name.clear(); out_name.clear();
        try {
            if (!inn.empty()) {
                std::unique_ptr<RtMidiIn> p(new RtMidiIn());
                for (unsigned i = 0; i < p->getPortCount(); i++) if (p->getPortName(i) == inn) {
                    p->openPort(i, "EPS-16 Plus in");
                    p->ignoreTypes(false, true, true);   // keep SysEx, drop timing clock and active sensing
                    p->setCallback([](double, std::vector<unsigned char> *msg, void *ud) {
                        auto *self = (MidiPorts *)ud;
                        std::lock_guard<std::mutex> g2(self->qmx);
                        for (auto b : *msg) self->q.push_back(b);
                    }, this);
                    in = std::move(p); in_name = inn; break;
                }
                if (!in) error = "MIDI In not found: " + inn;
            }
        } catch (std::exception &e) { error = std::string("MIDI In: ") + e.what(); in.reset(); }
        try {
            if (!outn.empty()) {
                std::unique_ptr<RtMidiOut> p(new RtMidiOut());
                for (unsigned i = 0; i < p->getPortCount(); i++) if (p->getPortName(i) == outn) {
                    p->openPort(i, "EPS-16 Plus out"); out = std::move(p); out_name = outn; break;
                }
                if (!out && error.empty()) error = "MIDI Out not found: " + outn;
            }
        } catch (std::exception &e) { if (error.empty()) error = std::string("MIDI Out: ") + e.what(); out.reset(); }
#else
        if (!inn.empty() || !outn.empty()) error = "this build has no MIDI support";
#endif
        return error.empty();
    }
    void send(std::vector<unsigned char> &msg) {
        std::lock_guard<std::mutex> g(pmx);
#ifdef EPS_WITH_RTMIDI
        if (out) { try { out->sendMessage(&msg); } catch (...) {} }
#else
        (void)msg;
#endif
    }
    void close() {
        std::lock_guard<std::mutex> g(pmx);
#ifdef EPS_WITH_RTMIDI
        in.reset(); out.reset();
#endif
    }
};

// ------------------------------------------------------------------ text helpers
// the 8x8 font is plain ASCII: fold UTF-8 (device names) to ASCII for display
static std::string ascii(const std::string &s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { r += (char)c; continue; }
        unsigned cp = 0; int extra = 0;
        if ((c & 0xe0) == 0xc0) { cp = c & 0x1f; extra = 1; } else if ((c & 0xf0) == 0xe0) { cp = c & 0x0f; extra = 2; }
        else if ((c & 0xf8) == 0xf0) { cp = c & 0x07; extra = 3; } else { r += '?'; continue; }
        for (int k = 0; k < extra && i + 1 < s.size(); k++) cp = (cp << 6) | ((unsigned char)s[++i] & 0x3f);
        static const char *latin = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
        r += (cp >= 0xc0 && cp <= 0xff) ? latin[cp - 0xc0] : '?';
    }
    return r;
}
// upper case for UTF-8 text with Latin-1 accented letters (a toupper() per byte breaks them)
[[maybe_unused]] static std::string upper_utf8(const std::string &s) {
    std::string r = s;
    for (size_t i = 0; i < r.size(); i++) {
        unsigned char c = (unsigned char)r[i];
        if (c < 0x80) r[i] = (char)toupper(c);
        else if (c == 0xc3 && i + 1 < r.size()) {
            unsigned char d = (unsigned char)r[i + 1];
            if (d >= 0xa0 && d <= 0xbe && d != 0xb7) r[i + 1] = (char)(d - 0x20);
            i++;
        }
    }
    return r;
}
static std::string clip(const std::string &s, size_t n) { return s.size() <= n ? s : s.substr(0, n - 2) + ".."; }

// ------------------------------------------------------------------ main
static void usage() {
    printf("eps16 [--disk image.img] [--mem MB] [--u28 u28.bin --u27 u27.bin] [--midi-in N] [--midi-out N]\n"
           "      [--list-midi] [--readonly] [--no-fx] [--real-disk-speed] [--scale F]\n"
           "      [--audio-driver ID] [--audio-in] [--list-audio] [--input-wav file.wav]\n"
           "      [--scsi-dir DIR] [--scsi ID:image[:cd]] [--no-scsi] [--boot floppy|scsi]\n"
           "Audio and MIDI devices are chosen on the options page (F10) and saved in eps16.cfg.\n");
}

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned long __stdcall GetConsoleProcessList(unsigned long *, unsigned long);
extern "C" __declspec(dllimport) int __stdcall FreeConsole(void);
#endif

// first disk image in dir: os130.img if present, otherwise the first disk image (.img, .ede, .eda, .hfe; alphabetically)
static std::string find_disk(const std::string &dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const char *n : { "/os130.img", "/Ensoniq_EPS16_OS_v130_untouched_Omniflop_format.img" })
        if (fs::exists(dir + n, ec)) return dir + n;
    std::vector<std::string> imgs;
    for (auto &e : fs::directory_iterator(dir, ec)) {
        std::string ext = e.path().extension().string();
        for (auto &c : ext) c = (char)tolower((unsigned char)c);
        if (hfe::is_floppy_image_ext(ext) && e.is_regular_file(ec)) imgs.push_back(e.path().string());
    }
    std::sort(imgs.begin(), imgs.end());
    return imgs.empty() ? "" : imgs[0];
}

static void fatal(const std::string &msg) {
    fprintf(stderr, "%s\n", msg.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ensoniq EPS-16 Plus", msg.c_str(), nullptr);
}

int main(int argc, char **argv) {
    bool safe_mode_arg = false;
#ifdef _WIN32
    // the window drawn at the monitor's real pixels: without this, Windows draws it at 96 dpi and
    // stretches the picture (blurred) on monitors set to 125 %, 150 %...; window sizes stay in
    // scaled units (as before), the renderer gets the real pixels
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_SCALING, "1");
    {   // started by double-click: the console window belongs to us alone, so hide it
        unsigned long pids[2];
        if (GetConsoleProcessList(pids, 2) == 1) FreeConsole();
    }
#endif
    std::string rom_dir = "roms"; bool lo_set = false, hi_set = false;
    std::string lo = "roms/eps16plus-u28.bin", hi = "roms/eps16plus-u27.bin", disk;   // lo = even (U28), hi = odd (U27)
    bool force_bank0 = false;
    int ram_mb = 2, midi_in_port = -2, midi_out_port = -2;    // 2 MB sound memory = maximum expansion
    bool readonly = false, list_midi = false, nofx = false, real_disk = false;
    std::string force_boot;
    std::vector<std::string> scsi_dirs, scsi_specs, scsi_files; bool no_scsi = false;
    double scale = 1.0;
    bool audio_in = false, list_audio = false; std::string audio_driver;
    std::string input_wav_path; double input_wav_at = -1;
    double shot_at = -1, quit_at = -1; std::string shot_path;   // testing aids
    bool open_opts_at_start = false, open_oex_at_start = false, open_scsi_at_start = false;
    std::string open_floppy_at_start, open_scsi_lib_at_start;    // (testing aids: --open-floppy, --open-scsi-library)
    int create_at_start = 0;                                      // (testing aids)
    std::vector<std::pair<double,int>> auto_buttons;
    bool want_export_t = false;
    double export_at = -1; std::string export_dir;      // (testing aid: File > Export Samples to WAV at a time)
    std::string record_dir;
    std::vector<std::pair<double, std::string>> timed_inserts;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (a == "--safe-mode") safe_mode_arg = true;   // audio and MIDI settings back to the defaults
        else if (a == "--disk") disk = next();
        else if (a == "--u28" || a == "--lo") { lo = next(); lo_set = true; }
        else if (a == "--u27" || a == "--hi") { hi = next(); hi_set = true; }
        else if (a == "--roms") rom_dir = next();
        else if (a == "--mem" || a == "--ram") ram_mb = atoi(next().c_str());
        else if (a == "--bank0-ram") force_bank0 = true;   // (the memory mod, for this run)
        else if (a == "--midi-in") midi_in_port = atoi(next().c_str());
        else if (a == "--midi-out") midi_out_port = atoi(next().c_str());
        else if (a == "--list-midi") list_midi = true;
        else if (a == "--readonly") readonly = true;
        else if (a == "--scsi-dir") scsi_dirs.push_back(next());
        else if (a == "--scsi") scsi_specs.push_back(next());
        else if (a == "--no-scsi") no_scsi = true;
        else if (a == "--no-fx") nofx = true;
        else if (a == "--real-disk-speed") real_disk = true;
        else if (a == "--boot") force_boot = next();         // floppy | scsi (this run only)
        else if (a == "--audio-in") audio_in = true;
        else if (a == "--audio-driver") audio_driver = next();
        else if (a == "--list-audio") list_audio = true;
        else if (a == "--input-wav") input_wav_path = next();
        else if (a == "--input-wav-at") input_wav_at = atof(next().c_str());
        else if (a == "--scale") scale = atof(next().c_str());
        else if (a == "--screenshot") { shot_at = atof(next().c_str()); shot_path = next(); }
        else if (a == "--quit-after") quit_at = atof(next().c_str());
        else if (a == "--insert") { std::string v = next(); size_t c = v.find(':'); if (c != std::string::npos) timed_inserts.push_back({ atof(v.substr(0, c).c_str()), v.substr(c + 1) }); }   // test: T:image
        else if (a == "--record-wav") record_dir = next();   // arm File > Record Song to WAV with this folder
        else if (a == "--open-options") open_opts_at_start = true;
        else if (a == "--open-oex") open_oex_at_start = true;            // (testing aid)
        else if (a == "--open-scsi-drives") open_scsi_at_start = true;   // (testing aid)
        else if (a == "--open-floppy") open_floppy_at_start = next();     // (testing aid) folder
        else if (a == "--open-scsi-library") open_scsi_lib_at_start = next();   // (testing aid) folder
        else if (a == "--create-drive") create_at_start = atoi(next().c_str());   // (testing aid) MB
        else if (a == "--export-at") { std::string v = next(); size_t c = v.find(':'); if (c != std::string::npos) { export_at = atof(v.substr(0, c).c_str()); export_dir = v.substr(c + 1); } }   // (testing aid) T:folder
        else if (a == "--press") { double t; int i; if (sscanf(next().c_str(), "%lf:%d", &t, &i) == 2) auto_buttons.push_back({t, i}); }
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a.size() > 4 && a[0] != '-') {      // bare image path: floppy, or SCSI if it is big
            std::error_code ec; auto sz = std::filesystem::file_size(a, ec);
            if (!ec && sz > 2 * 1024 * 1024 && !hfe::is_hfe_path(a)) scsi_files.push_back(a); else disk = a;
        }
    }
    // an instrument file (.efe) given at start: boot from the OS disk, then put it in the drive
    std::string startup_efe;
    if (!disk.empty() && efe::is_single_file(disk)) { startup_efe = disk; disk.clear(); }

    Eps16 m;
    m.set_wave_mb(ram_mb);
    std::string base_dir;                           // the program's folder (in an .app: Contents/Resources)
    if (char *bp = SDL_GetBasePath()) { base_dir = bp; SDL_free(bp); }
    // Folders for the ROMs, best first: "roms" in the working directory, the program folder's
    // "roms" (or "rom", any case) folder and the program folder, and on macOS the "roms" folder
    // next to the .app and the folder that holds the .app; last the per-user folder.
    const bool custom_rom_dir = rom_dir != "roms";
    std::vector<std::string> rom_dirs{ rom_dir };
    if (custom_rom_dir) { if (!base_dir.empty()) rom_dirs.push_back(base_dir + rom_dir); }
    else {
        for (auto &d : rom_subdirs("")) rom_dirs.push_back(d);
        for (auto &d : program_rom_dirs(base_dir)) rom_dirs.push_back(d);
    }
    std::string rom_found;                          // the folder the ROMs came from
    std::string rom_chosen;                         // ... when the user pointed at it (now or before)
    std::string pref_early;                         // per-user folder (settings)
    if (char *pp = SDL_GetPrefPath("Ensoniq", "EPS16emu")) { pref_early = pp; SDL_free(pp); }
    Settings saved;                                 // a ROM folder chosen before is remembered there
    if (!pref_early.empty()) saved.load(pref_early + "eps16.cfg");
    saved.path = pref_early + "eps16.cfg";
    const std::string user_roms = pref_early.empty() ? std::string() : pref_early + "roms";
    if (!custom_rom_dir && !saved.rom_dir.empty()) rom_dirs.push_back(saved.rom_dir);
    if (!user_roms.empty()) rom_dirs.push_back(user_roms);
    bool rom_ok = false;
    if (lo_set || hi_set) rom_ok = m.load_rom(lo, hi);
    else {
        for (auto &d : rom_dirs) if (m.load_rom_dir(d)) { rom_ok = true; rom_found = d; break; }
        if (!rom_ok) rom_ok = m.load_rom(lo, hi);
        if (rom_ok && !saved.rom_dir.empty() && rom_found == saved.rom_dir) rom_chosen = rom_found;
    }
    // Not found: say where they were looked for and let the user point at the folder that holds them
    // (it is remembered). This also covers macOS running a downloaded app from a hidden copy.
    std::string not_there;
    while (!rom_ok && !lo_set && !hi_set) {
        namespace fs = std::filesystem;
        std::vector<std::string> shown;
        std::error_code ec;
        auto show = [&](const std::string &d) {
            fs::path a = fs::absolute(fs::u8path(d), ec);
            std::string l = ec ? d : a.lexically_normal().u8string();
            while (l.size() > 1 && (l.back() == '/' || l.back() == '\\')) l.pop_back();
            if (std::find(shown.begin(), shown.end(), l) == shown.end()) shown.push_back(l);
        };
        show(rom_dir);
        if (!bundle_parent(base_dir).empty()) show((fs::u8path(bundle_parent(base_dir)) / "roms").u8string());
        for (auto &d : rom_dirs) show(d);
        std::string where;
        for (auto &l : shown) where += "\n  " + l;
        std::string msg = "EPS-16 Plus ROM not found.\n\nThe ROM files (eps16plus-u28.bin + eps16plus-u27.bin or u28.bin + u27.bin) were looked for in:" + where;
        if (!not_there.empty()) msg += "\n\nThey are not in the chosen folder either:\n  " + not_there;
        msg += "\n\nPut them in a \"roms\" folder next to the program, or choose the folder that holds them.";
        SDL_Init(SDL_INIT_VIDEO);
        const SDL_MessageBoxButtonData btns[] = {
            { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit" },
            { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose folder..." },
        };
        const SDL_MessageBoxData mb{ SDL_MESSAGEBOX_ERROR, nullptr, "Ensoniq EPS-16 Plus", msg.c_str(), 2, btns, nullptr };
        int hit = 0;
        fprintf(stderr, "%s\n", msg.c_str());
        if (SDL_ShowMessageBox(&mb, &hit) != 0 || hit != 1) break;
        NativeMenu picker;
        std::string d = picker.choose_folder_dialog("Choose the folder with the EPS-16 Plus ROM files");
        if (d.empty()) continue;                    // cancelled: back to the message
        std::vector<std::string> cands{ d };
        for (auto &sd : rom_subdirs(d)) cands.push_back(sd);
        for (auto &c : cands) if (m.load_rom_dir(c)) { rom_ok = true; rom_found = rom_chosen = c; break; }
        if (!rom_ok) { not_there = d; continue; }
        saved.rom_dir = rom_found;                  // remembered for the next start
        if (!pref_early.empty()) saved.save();
    }
    if (!rom_ok) { usage(); return 1; }
    std::string pref_dir;                           // per-user folder (settings, writable disk images)
    if (char *pp = SDL_GetPrefPath("Ensoniq", "EPS16emu")) { pref_dir = pp; SDL_free(pp); }
    // start-up mode: from the OS disk image (floppy) or from a SCSI drive with no floppy in the drive
    bool boot_scsi = force_boot == "scsi" ? true : force_boot == "floppy" ? false : [&]() {
        Settings early; if (!pref_dir.empty()) early.load(pref_dir + "eps16.cfg");
        return early.boot_scsi;
    }();
    // The OS disk image is looked for next to the program only (the "roms" folder in the working directory or next to
    // the executable): an image left in the per-user folder is not used when it has been removed from there.
    std::string os_disk;
    if (disk.empty()) {                             // no image given: use the OS disk of the roms folder
        std::vector<std::string> os_dirs{ rom_dir };
        if (custom_rom_dir) { if (!base_dir.empty()) os_dirs.push_back(base_dir + rom_dir); }
        else {
            for (auto &d : rom_subdirs("")) os_dirs.push_back(d);
            for (auto &d : program_os_dirs(base_dir)) os_dirs.push_back(d);
        }
        if (!rom_chosen.empty()) { os_dirs.push_back(rom_chosen); for (auto &d : rom_subdirs(rom_chosen)) os_dirs.push_back(d); }
        for (auto &d : os_dirs) { os_disk = find_disk(d); if (!os_disk.empty()) break; }
#ifdef __APPLE__
        // inside the .app bundle the image must not be written to (it would break the
        // signature): work on a copy in ~/Library/Application Support/Ensoniq/EPS16emu
        if (!os_disk.empty() && !pref_dir.empty() && !bundle_parent(base_dir).empty()
            && os_disk.compare(0, base_dir.size(), base_dir) == 0) {
            namespace fs = std::filesystem;
            std::error_code ec;
            fs::path dst = fs::path(pref_dir) / fs::path(os_disk).filename();
            if (!fs::exists(dst, ec)) fs::copy_file(os_disk, dst, ec);
            if (fs::exists(dst, ec)) os_disk = dst.string();
        }
#endif
        if (!boot_scsi) disk = os_disk;
        if (!disk.empty()) fprintf(stderr, "disk: %s\n", disk.c_str());
        else if (boot_scsi) fprintf(stderr, "boot: SCSI (no floppy)\n");
        else fprintf(stderr, "no OS disk image found in the roms folder\n");
    }
    if (!disk.empty() && !m.fdc.load(disk)) fatal("Cannot open the disk image:\n" + disk);
    m.fx_enabled = !nofx;
    m.fdc.fast = !real_disk;                        // fast floppy transfers and seeks unless asked otherwise
    m.scsi_fitted = !no_scsi;
    m.reset();

    // SCSI (SP-3 option): ZuluSCSI-style folder (HD<id>.img, CD<id>.iso ...) and/or explicit images.
    // Without options a folder called "scsi" next to the program or in the working directory is used.
    m.scsi_fitted = !no_scsi;
    m.scsi.force_readonly = readonly;
    // the default folder: "scsi" in the working directory, in the settings folder or next to the program
    auto default_scsi_dir = [&]() -> std::string {
        namespace fs = std::filesystem;
        std::error_code ec;
        // the program's folders first (macOS: the "scsi" folder next to the .app), the per-user folder last
        if (fs::is_directory("scsi", ec)) return "scsi";
        if (char *bp = SDL_GetBasePath()) {
            std::string d = std::string(bp) + "scsi"; SDL_free(bp);
            if (fs::is_directory(d, ec)) return d;
        }
        std::string bpar = bundle_parent(base_dir);
        if (!bpar.empty() && fs::is_directory(fs::u8path(bpar) / "scsi", ec)) return (fs::u8path(bpar) / "scsi").u8string();
        if (!pref_dir.empty() && fs::is_directory(pref_dir + "scsi", ec)) return pref_dir + "scsi";
        return "";
    };
    // without SCSI options on the command line the folder chosen in the options is used (below)
    const bool scsi_from_cfg = scsi_dirs.empty() && scsi_specs.empty() && scsi_files.empty();
    for (auto &d : scsi_dirs) printf("%s", m.scsi.attach_dir(d).c_str());
    for (auto &sp : scsi_specs) {
        int id = atoi(sp.c_str()); size_t c = sp.find(':');
        std::string path = c == std::string::npos ? "" : sp.substr(c + 1);
        bool cd = path.size() > 3 && path.substr(path.size() - 3) == ":cd";
        if (cd) path.resize(path.size() - 3);
        if (m.scsi.attach(id, path, cd ? ScsiDevice::CD : ScsiDevice::HD)) printf("SCSI ID %d: %s\n", id, m.scsi.dev[id]->describe().c_str());
        else fprintf(stderr, "cannot attach SCSI %s\n", sp.c_str());
    }
    for (auto &f : scsi_files) printf("%s\n", m.scsi.attach_file(f).c_str());

    // ---------------------------------------------------------------- SDL
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }

    // ---------------------------------------------------------------- settings
    Settings cfg;
    SafeStart safe;
    std::string safe_note;
    {
        std::string dir;
        if (char *pp = SDL_GetPrefPath("Ensoniq", "EPS16emu")) { dir = pp; SDL_free(pp); }
        cfg.load(dir + "eps16.cfg");
        cfg.path = dir + "eps16.cfg";
        safe.init(dir);
    }
    // safe start: the last start or Options > Apply crashed or hung while opening the audio or MIDI
    // devices (or --safe-mode): their settings go back to the defaults before anything opens
    if (safe_mode_arg || safe.previous_failed()) {
        SafeStart::keep_copy(cfg.path);
        cfg.reset_audio_midi();
        cfg.save();
        safe_note = safe_mode_arg ? "Safe mode: the audio and MIDI settings are back to the defaults (Options to choose them again)"
                                  : "The last start did not finish opening the audio / MIDI devices: their settings are back to the defaults (Options to choose them again)";
        fprintf(stderr, "%s\n", safe_note.c_str());
    }
    safe.arm("start", SDL_GetTicks());
    // record the program's folder: the VST3 plug-in looks for the ROMs, the OS disk and the
    // "scsi" folder there too, so that both use the same files. When the ROMs came from a roms
    // folder elsewhere (macOS: next to the .app) the folder that holds it is recorded instead.
    {
        namespace fs = std::filesystem;
        std::string b = base_dir;
        if (!rom_found.empty() && fs::u8path(rom_found).is_absolute()) {
            std::string f = rom_found;
            while (f.size() > 1 && (f.back() == '/' || f.back() == '\\')) f.pop_back();
            std::string leaf = fs::u8path(f).filename().u8string();
            for (auto &c : leaf) c = (char)tolower((unsigned char)c);
            b = (leaf == "roms" || leaf == "rom") ? fs::u8path(f).parent_path().u8string() : f;
        }
        while (b.size() > 1 && (b.back() == '/' || b.back() == '\\')) b.pop_back();
        if (!b.empty() && cfg.app_dir != b) { cfg.app_dir = b; cfg.save(); }
    }
    if (!audio_driver.empty()) cfg.audio_api = audio_driver;
    if (audio_in) cfg.audio_in = "*";
    auto scsi_dir_of = [&](const Settings &st) {
        std::error_code ec;
        if (!st.scsi_dir.empty() && std::filesystem::is_directory(std::filesystem::u8path(st.scsi_dir), ec)) return st.scsi_dir;
        return default_scsi_dir();
    };
    if (scsi_from_cfg) { std::string d = scsi_dir_of(cfg); if (!d.empty()) printf("%s", m.scsi.attach_dir(d).c_str()); }
    // the drives mounted from SCSI > Drive Library (scsi_mount0..7): over what the folder gave
    auto apply_saved_mounts = [&]() {
        for (int i = 0; i < 8; i++) {
            if (i == 3) continue;
            const std::string &p = cfg.scsi_mount[i];
            if (p.empty()) continue;
            if (p == "-") { m.scsi.dev[i].reset(); continue; }
            ScsiDrive d;
            if (!scsi_drive_read(p, d)) continue;
            { auto t = cfg.scsi_type.find(p); scsi_set_type(d, t == cfg.scsi_type.end() ? -1 : t->second); }
            for (int j = 0; j < 8; j++) if (j != i && m.scsi.dev[j] && m.scsi.dev[j]->path == p) m.scsi.dev[j].reset();
            m.scsi.attach(i, p, d.type, d.block_size);
        }
    };
    if (scsi_from_cfg) apply_saved_mounts();
    // Ensoniq single files too big for the floppy drive (over 800 KB together) go on a temporary SCSI
    // hard disk, on a free SCSI ID (the one used last time for this, when it is still ours). The EPS
    // looks for SCSI drives when it starts only: one mounted later is found after a reset.
    int efe_scsi_id = -1; std::string efe_scsi_path, startup_msg;
    auto mount_efe_scsi = [&](const std::vector<std::string> &files, std::string &label, int &id) -> std::string {
        if (!m.scsi_fitted) return "Too big for a floppy disk: turn SCSI on (Options) to load it from a hard disk";
        std::string path, err = efe::make_scsi_disk_file(files, false, "eps16-scsi-", path, label);
        if (!err.empty()) return err;
        id = -1;
        if (efe_scsi_id >= 0 && m.scsi.dev[efe_scsi_id] && m.scsi.dev[efe_scsi_id]->path == efe_scsi_path) id = efe_scsi_id;
        for (int c : { 5, 6, 4, 2, 1, 0, 7 }) if (id < 0 && !m.scsi.dev[c]) id = c;
        if (id < 0) return "Too big for a floppy disk, and every SCSI ID is in use";
        if (!m.scsi.attach(id, path, ScsiDevice::HD)) return "Cannot mount " + path;
        efe_scsi_id = id; efe_scsi_path = path;
        return "";
    };
    auto efe_scsi_text = [](const std::vector<std::string> &files, const std::string &label, int id, bool reset) {
        return (files.size() == 1 ? "\"" + label + "\"" : std::to_string(files.size()) + " files") + " went on a SCSI hard disk (ID " +
               std::to_string(id) + ")" + (reset ? ": reset the EPS (File > Reset), then" : ":") + " CMD > System > CHANGE STORAGE DEVICE = SCSI " +
               std::to_string(id) + ", then LOAD";
    };
    if (!startup_efe.empty() && efe::too_big_for_floppy({ startup_efe }, false)) {   // mounted before the EPS starts: no reset needed
        std::string label; int id = -1;
        std::string err = mount_efe_scsi({ startup_efe }, label, id);
        startup_msg = err.empty() ? efe_scsi_text({ startup_efe }, label, id, false) : err;
        startup_efe.clear();
    }
    // FB-2 Flash Bank: its contents live in flashbank/fb2.bin next to the program (or, when that folder
    // cannot be written, next to eps16.cfg); a missing file = an erased board
    const std::string pref_folder = std::filesystem::u8path(cfg.path).parent_path().u8string();
    std::string flash_path = FlashBank::file_for(cfg.app_dir, pref_folder, cfg.flash_bank);
    if (!flash_path.empty()) m.flash.load(flash_path);
    m.flash.install(cfg.flash_bank && !force_bank0);   // (always fitted; --bank0-ram: the memory mod on J2 instead, for this run)
    m.set_bank0_ram(force_bank0);
    uint32_t flash_seen = 0, flash_t = 0;           // the file is written once the flash has stopped changing
    std::vector<uint8_t> flash_out;

    // ---------------------------------------------------------------- MIDI
    MidiPorts midi;
    {
        auto ins = midi.in_ports(), outs = midi.out_ports();
        if (list_midi) {
            for (size_t i = 0; i < ins.size(); i++) printf("MIDI in  %zu: %s\n", i, ins[i].c_str());
            for (size_t i = 0; i < outs.size(); i++) printf("MIDI out %zu: %s\n", i, outs[i].c_str());
            return 0;
        }
        if (midi_in_port >= 0) { cfg.midi_in = (size_t)midi_in_port < ins.size() ? ins[midi_in_port] : ""; cfg.midi_in_set = true; }
        if (midi_out_port >= 0) cfg.midi_out = (size_t)midi_out_port < outs.size() ? outs[midi_out_port] : "";
        if (!cfg.midi_in_set && !ins.empty()) cfg.midi_in = ins[0];      // first run: first input port
        midi.apply(cfg.midi_in, cfg.midi_out);
        if (!midi.error.empty()) fprintf(stderr, "%s\n", midi.error.c_str());
        if (!midi.in_name.empty()) printf("MIDI in: %s\n", midi.in_name.c_str());
        if (!midi.out_name.empty()) printf("MIDI out: %s\n", midi.out_name.c_str());
    }
    // MIDI out: the DUART's bytes go out at the MIDI cable's rate, not in bursts (midi_pacer.h)
    MidiPacer midi_pacer([&](std::vector<unsigned char> &v) { midi.send(v); });
    m.midi_out = [&](uint8_t b) { midi_pacer.push(b); };

    // ---------------------------------------------------------------- audio devices
    std::map<std::string, std::vector<AudioDevice>> dev_cache;
    auto devices_of = [&](const std::string &api, bool refresh = false) -> const std::vector<AudioDevice> & {
        auto it = dev_cache.find(api);
        if (it == dev_cache.end() || refresh) it = dev_cache.insert_or_assign(api, AudioIO::devices(api)).first;
        return it->second;
    };
    const std::vector<AudioApi> apis = AudioIO::apis();
    if (cfg.audio_api.empty() || std::none_of(apis.begin(), apis.end(), [&](const AudioApi &a) { return a.id == cfg.audio_api; }))
        cfg.audio_api = apis.empty() ? "sdl" : apis[0].id;
    if (list_audio) {
        for (auto &a : apis) {
            printf("[%s] %s\n", a.id.c_str(), a.name.c_str());
            for (auto &dv : devices_of(a.id))
                printf("    %s  (outputs %d, inputs %d%s)\n", dv.name.c_str(), dv.outputs, dv.inputs, dv.default_out ? ", default" : "");
        }
        return 0;
    }

    // ---------------------------------------------------------------- window
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");          // the click that brings the window to the front also counts
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");          // the .exe icon (all sizes) for the window
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
#endif
    SDL_Window *win = SDL_CreateWindow("Ensoniq EPS-16 Plus", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       (int)(W * scale), (int)((H + NativeMenu::BAR_H) * scale), SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
#ifndef _WIN32
    if (SDL_Surface *ic = SDL_CreateRGBSurfaceWithFormatFrom((void *)APP_ICON64, 64, 64, 32, 64 * 4, SDL_PIXELFORMAT_ABGR8888)) {
        SDL_SetWindowIcon(win, ic); SDL_FreeSurface(ic);
    }
#endif
    R = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!R) R = SDL_CreateRenderer(win, -1, 0);
    SDL_RenderSetLogicalSize(R, W, H + NativeMenu::BAR_H);
    VfdRenderer vfd;
    if (!vfd.init(R)) { fprintf(stderr, "VFD textures: %s\n", SDL_GetError()); return 1; }
    RackUI rack((float)W);
    if (!rack.init(R)) { fprintf(stderr, "panel textures: %s\n", SDL_GetError()); return 1; }
    // display colour: the VFD segments and the panel's purple rules (View > Colour)
    auto apply_colour = [&]() {
        const DisplayColour &dc = display_colour(cfg.colour);
        vfd.set_colour(dc.vfd);
        rack.set_accent(dc.accent);
    };
    apply_colour();
    // the user's own pictures over the panel (faceplate/logos.png) and the OEX-6 page (faceplate/oex.png)
    Faceplate faceplate, oex_face;
    {
        namespace fs = std::filesystem;
        std::vector<std::string> fp;
        if (!cfg.app_dir.empty()) fp.push_back((fs::u8path(cfg.app_dir) / "faceplate" / "logos.png").u8string());
        if (!cfg.path.empty()) fp.push_back((fs::u8path(cfg.path).parent_path() / "faceplate" / "logos.png").u8string());
        faceplate.set_paths(fp);
        for (auto &p : fp) p = (fs::u8path(p).parent_path() / "oex.png").u8string();
        oex_face.set_paths(fp);
    }
    UiText ui;
    if (!ui.init(R)) { fprintf(stderr, "font textures: %s\n", SDL_GetError()); return 1; }
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    SDL_EventState(SDL_DROPBEGIN, SDL_ENABLE);
    SDL_EventState(SDL_DROPCOMPLETE, SDL_ENABLE);

    // WAV played into the sampler input (Ctrl+P)
    std::vector<float> wav_in; double wav_rate = 44100; size_t wav_pos = 0;
    std::atomic<bool> wav_playing{false};
    if (!input_wav_path.empty()) {
        SDL_AudioSpec ws; Uint8 *buf = nullptr; Uint32 len = 0;
        if (SDL_LoadWAV(input_wav_path.c_str(), &ws, &buf, &len)) {
            SDL_AudioCVT cvt;
            if (SDL_BuildAudioCVT(&cvt, ws.format, ws.channels, ws.freq, AUDIO_F32SYS, 2, ws.freq) >= 0) {
                cvt.len = (int)len; std::vector<Uint8> tmp((size_t)len * (cvt.len_mult > 0 ? cvt.len_mult : 1));
                memcpy(tmp.data(), buf, len); cvt.buf = tmp.data();
                if (cvt.needed) SDL_ConvertAudio(&cvt); else cvt.len_cvt = (int)len;
                wav_in.assign((float *)tmp.data(), (float *)(tmp.data() + cvt.len_cvt));
                wav_rate = ws.freq;
            }
            SDL_FreeWAV(buf);
        } else fprintf(stderr, "cannot load %s: %s\n", input_wav_path.c_str(), SDL_GetError());
    }

    // ---------------------------------------------------------------- emulation thread + audio
    // The machine runs in its own thread, kept just ahead of the audio device through a ring
    // buffer; the window thread takes `mmx` whenever it touches the machine.
    std::mutex mmx;
    AudioRing ring(1 << 15);
    std::atomic<bool> stop{false}, audio_active{false}, input_on{true};
    std::atomic<unsigned> target_frames{1024}, cur_rate{48000}, underruns{0};
    // fast disk access: while a file loads / saves the machine runs flat out and its sound is dropped
    std::atomic<bool> fast_disk{cfg.fast_disk}, turbo{false};
    std::atomic<int> turbo_quiet{0};                // the output is allowed to run dry (no underrun count)
    // no fast disk access while a slider or wheel is in the hand (and shortly after): browsing the
    // files with the Data Entry slider reads the disk, and the OS must see the slider move at the
    // machine's own pace, as with the arrows (Eps16::disk_busy)
    std::atomic<bool> ctl_in_hand{false};
    std::atomic<uint32_t> ctl_touch_t{0};
    std::atomic<int> route_main{0}, route_aux[3], in_rel_l{0}, in_rel_r{1};
    for (auto &a : route_aux) a = -1;
    AudioIO aio;
    std::string audio_status;
    const int64_t slice = 16000;                    // 1 ms of CPU time

    WavRecorder rec;                                // used with mmx held (the emulation thread, and here)
    rec.fallback_name = "EPS-16 Plus recording";
    if (!record_dir.empty()) rec.arm(record_dir);
    auto render = [&](float *out, int ch, int frames) {
        std::fill(out, out + (size_t)ch * frames, 0.0f);
        const int mp = route_main * 2;
        int ap[3]; for (int a = 0; a < 3; a++) ap[a] = route_aux[a] >= 0 ? route_aux[a] * 2 : -1;
        float fr[AudioRing::CH];
        // when the ring runs dry the last frame fades out (~2 ms), and the sound fades back in: no clicks
        static float last[AudioRing::CH] = {}, g = 1.0f;
        for (int f = 0; f < frames; f++) {
            if (ring.pop(fr)) {
                if (g < 1.0f) { g = std::min(1.0f, g + 1.0f / 96); for (float &v : fr) v *= g; }
                memcpy(last, fr, sizeof fr);
            } else {
                if (!turbo_quiet) underruns++;
                g = std::max(0.0f, g - 1.0f / 96);
                for (int c = 0; c < AudioRing::CH; c++) fr[c] = last[c] * g;
            }
            float *o = out + (size_t)f * ch;
            auto add = [&](int c, float v) { if (c >= 0 && c < ch) o[c] += v; };
            add(mp, fr[0]); add(mp + 1, fr[1]);
            for (int a = 0; a < 3; a++) if (ap[a] >= 0) { add(ap[a], fr[2 + a * 2]); add(ap[a] + 1, fr[3 + a * 2]); }
        }
    };
    auto capture = [&](const float *in, int ch, int frames) {
        if (!input_on || wav_playing) return;
        int l = std::min((int)in_rel_l, ch - 1), r = std::min((int)in_rel_r, ch - 1);
        float buf[2 * 256];
        for (int done = 0; done < frames; ) {
            int n = std::min(256, frames - done);
            for (int i = 0; i < n; i++) { buf[i * 2] = in[(size_t)(done + i) * ch + l]; buf[i * 2 + 1] = in[(size_t)(done + i) * ch + r]; }
            m.feed_input(buf, (size_t)n, (double)cur_rate);
            done += n;
        }
    };

    // one emulation step: MIDI in, WAV input, 1 ms of machine time, audio to the ring
    auto feed_wav = [&]() {
        if (!wav_playing) return;
        static double acc = 0;
        acc += wav_rate * slice / m.cpu_clock;
        size_t n = (size_t)acc; acc -= n;
        if (wav_pos >= wav_in.size()) { wav_playing = false; return; }
        n = std::min(n * 2, wav_in.size() - wav_pos) / 2;
        m.feed_input(&wav_in[wav_pos], n, wav_rate);
        wav_pos += n * 2;
    };
    static const char *dbg_wav = getenv("EPS_GUI_WAV");   // debug: everything the machine produced
    std::vector<float> dbg_out;
    auto step = [&]() {
        {
            std::lock_guard<std::mutex> g(midi.qmx);
            while (!midi.q.empty()) {
                uint8_t b = midi.q.front(); midi.q.pop_front();
                midi_view.byte(b);            // (for the keys and wheels on the screen)
                // channel messages go to the keyboard channel (the factory OS disk is in MULTI
                // mode with instruments 1-8 on channels 9-16, so a keyboard on channel 1 is silent)
                if (cfg.midi_remap && b >= 0x80 && b < 0xf0) b = (uint8_t)((b & 0xf0) | (std::clamp(cfg.kbd_channel, 1, 16) - 1));
                m.midi_in(b);
            }
        }
        feed_wav();
        m.run(slice);
        const bool fast = fast_disk && m.disk_busy() && !ctl_in_hand && SDL_GetTicks() - ctl_touch_t > 500;
        turbo = fast;
        if (fast) turbo_quiet = 100;                    // (and for ~100 ms of output after it)
        else if (turbo_quiet > 0) turbo_quiet--;
        {   // File > Record Song to WAV: the main output, while the sequencer runs (PLAY annunciator,
            // or REC / ODUB without STOP)
            const auto &pn = m.panel;
            bool playing = pn.ind3[12] != 0 || ((pn.ind3[3] || pn.ind3[14]) && !pn.ind3[11]);
            rec.process(m.audio.data(), m.audio.size() / 2, (int)m.out_rate, playing, pn.disp);
        }
        if (dbg_wav) dbg_out.insert(dbg_out.end(), m.audio.begin(), m.audio.end());
        if (audio_active && !fast) {                    // (at full speed the sound is dropped)
            size_t n = m.audio.size() / 2;
            bool sep = m.audio_aux.size() >= n * 6;
            float fr[AudioRing::CH] = {};
            for (size_t i = 0; i < n; i++) {
                fr[0] = m.audio[i * 2]; fr[1] = m.audio[i * 2 + 1];
                for (int c = 0; c < 6; c++) fr[2 + c] = sep ? m.audio_aux[i * 6 + c] : 0.0f;
                if (!ring.push(fr)) break;
            }
        }
        m.audio.clear(); m.audio_aux.clear();
    };
    std::thread emu([&]() {
        SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
        const double freq = (double)SDL_GetPerformanceFrequency();
        uint64_t last = SDL_GetPerformanceCounter();
        double pending = 0;
        while (!stop) {
            if (turbo) {                            // fast disk access: as fast as it goes
                { std::lock_guard<std::mutex> g(mmx); step(); }
                std::this_thread::yield();          // (lets the window thread take the machine)
                last = SDL_GetPerformanceCounter(); pending = 0;
            } else if (audio_active) {
                if (ring.size() >= target_frames) { std::this_thread::sleep_for(std::chrono::microseconds(500)); last = SDL_GetPerformanceCounter(); continue; }
                std::lock_guard<std::mutex> g(mmx);
                step();
            } else {                                // no audio device: pace by the wall clock
                uint64_t now = SDL_GetPerformanceCounter();
                double dt = (now - last) / freq; last = now;
                if (dt > 0.1) dt = 0.1;
                pending += dt * m.cpu_clock;
                {
                    std::lock_guard<std::mutex> g(mmx);
                    while (pending >= slice) { step(); pending -= slice; }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
    });

    // (re)opens the audio streams from cfg; call with mmx held
    auto apply_audio = [&]() {
        audio_active = false;
        aio.close();
        ring.reset();
        m.audio.clear(); m.audio_aux.clear();
        const auto &devs = devices_of(cfg.audio_api);
        // outputs needed by the routing
        int outs = 2;
        for (auto &d : devs) if (d.name == cfg.audio_out || (cfg.audio_out.empty() && d.default_out)) { outs = d.outputs; break; }
        if (cfg.audio_api == "sdl") outs = 2;
        int need = cfg.main_pair * 2 + 2;
        for (int a = 0; a < 3; a++) if (cfg.aux_pair[a] >= 0) need = std::max(need, cfg.aux_pair[a] * 2 + 2);
        AudioSetup s;
        s.api = cfg.audio_api; s.out_dev = cfg.audio_out; s.in_dev = cfg.audio_in;
        s.rate = cfg.rate; s.buffer = cfg.buffer;
        s.out_channels = std::max(2, std::min(need, outs));
        s.in_first = cfg.in_left;
        s.in_count = 1;
        std::string err;
        bool ok = aio.open(s, render, capture, err);
        if (!ok && s.api != "sdl") {                 // fall back to SDL's default output so there is sound
            AudioSetup fb; fb.api = "sdl"; fb.buffer = s.buffer;
            std::string e2;
            if (aio.open(fb, render, capture, e2)) { ok = true; err = "failed: " + err + " - using SDL"; }
        }
        int och = ok ? aio.out_channels() : 2;
        int mp = cfg.main_pair * 2 + 1 < och ? cfg.main_pair : 0;
        route_main = mp;
        for (int a = 0; a < 3; a++) {
            int p = cfg.aux_pair[a];
            bool sep = p >= 0 && p != mp && p * 2 + 1 < och;
            m.aux_to_main[a] = !sep;
            route_aux[a] = sep ? p : -1;
            // the effect programs never read the AUX 1 bus: on an EPS without the OEX-6 it is
            // silent. Here it is mixed dry into the main outputs unless it has outputs of its
            // own or is switched off (also when the device lacks the outputs it was given).
            if (a == 0) m.aux1_mix = !sep && p != -2;
        }
        in_rel_l = cfg.in_left - s.in_first; in_rel_r = (int)in_rel_l;   // the EPS-16 Plus has one (mono) input
        if (aio.in_channels() == 2 && cfg.audio_api == "sdl") { in_rel_l = 0; in_rel_r = 0; }
        m.bus_to_main[0] = m.bus_to_main[1] = true;   // BUS 2/3 always reach the main mix, as on the EPS (the OS decides what goes there)
        cur_rate = ok ? aio.rate() : 48000;
        m.out_rate = cur_rate;
        unsigned buf = ok ? aio.buffer() : 256;
        target_frames = std::max(2 * buf, (unsigned)(cur_rate * 0.006)) + 32;   // ~6 ms ahead of the device
        underruns = 0;
        audio_status = ok ? aio.description() : "No audio: " + err;
        if (ok && !err.empty()) audio_status += "  (" + err + ")";
        audio_active = ok;
        fprintf(stderr, "%s\n", audio_status.c_str());
    };
    {
        std::lock_guard<std::mutex> g(mmx);
        apply_audio();
    }

    // ---------------------------------------------------------------- options page
    struct OptRow { std::string label; std::vector<std::string> items; int sel = 0; };
    bool opts_open = false;
    bool oex_apply = false;         // a choice was made on the OEX page: apply it
    bool oex_mode = false;          // the options machinery showing the OEX-6 page (menu OEX) instead
    int drop_row = -1, drop_hover = -1, drop_top = 0;   // open drop-down list of the options page
    int opt_cur = 0;
    std::vector<OptRow> rows;
    Settings edit;                                  // settings being edited
    std::vector<std::string> midi_ins, midi_outs;
    NativeMenu nmenu;
    FreeNotice notice;
    notice.open = cfg.notice_seen != APP_VERSION && quit_at < 0;     // (not in the automatic tests)
    std::string opt_msg, scsi_note;
    enum { O_API, O_OUT, O_RATE, O_BUF, O_MAIN, O_AUX1, O_AUX2, O_AUX3, O_IN, O_INL, O_MIDIIN, O_MIDIOUT, O_KBCH, O_MIDIMAP, O_SCSI, O_NEWSIZE, O_NEWMAKE, O_BOOT, O_FAST, O_FLOPDIR, O_LIBDIR, O_LABDIR, O_N };
    static const unsigned BUFS[] = { 32, 64, 128, 256, 512, 1024, 2048 };
    auto out_dev_info = [&](const Settings &st) -> AudioDevice {
        for (auto &d : devices_of(st.audio_api)) if (d.outputs > 0 && (d.name == st.audio_out || (st.audio_out.empty() && d.default_out))) return d;
        for (auto &d : devices_of(st.audio_api)) if (d.outputs > 0) return d;
        return AudioDevice{};
    };
    auto in_dev_info = [&](const Settings &st) -> AudioDevice {
        for (auto &d : devices_of(st.audio_api)) if (d.inputs > 0 && (d.name == st.audio_in || (st.audio_in == "*" && d.default_in))) return d;
        return AudioDevice{};
    };
    // rebuild the option rows from `edit`
    // creating a formatted SCSI hard disk image (50 MB - 2 GB) from the options page
    const std::vector<int> NEW_SIZES = { 50, 100, 150, 200, 250, 300, 400, 500, 600, 700, 750, 800, 900,
                                         1000, 1024, 1200, 1250, 1400, 1500, 1600, 1750, 1800, 2000, 2048 };
    int new_mb = 500;
    auto new_drive_folder = [&]() -> std::string {   // the folder chosen in the page, or the default one
        std::error_code ec;
        const std::string &sd = opts_open ? edit.scsi_dir : cfg.scsi_dir;
        if (!sd.empty() && std::filesystem::is_directory(std::filesystem::u8path(sd), ec)) return sd;
        return default_scsi_dir();
    };
    auto new_drive_id = [&]() -> int {               // first SCSI ID with no image in the folder and no device
        namespace fs = std::filesystem;
        std::string dir = new_drive_folder();
        bool used[8] = {};
        used[3] = true;                              // the EPS itself
        std::error_code ec;
        if (!dir.empty())
            for (auto &e : fs::directory_iterator(fs::u8path(dir), ec)) {
                std::string n = e.path().filename().u8string();
                if (n.size() >= 3 && isdigit((unsigned char)n[2])) {
                    char t0 = (char)toupper((unsigned char)n[0]), t1 = (char)toupper((unsigned char)n[1]);
                    if ((t0 == 'H' && t1 == 'D') || (t0 == 'C' && t1 == 'D') || (t0 == 'R' && t1 == 'E') || (t0 == 'M' && t1 == 'O'))
                        used[(n[2] - '0') & 7] = true;
                }
            }
        for (int i = 0; i < 7; i++) if (!used[i] && !m.scsi.dev[i]) return i;
        return -1;
    };
    // ---- a new formatted drive is written in the background, with a progress window
    //      (SCSI > Create Formatted Drive, or New drive on the options page)
    struct DriveJob {
        std::thread th;
        std::atomic<double> progress{0};
        std::atomic<int> state{0};          // 0 nothing, 1 writing, 2 done, 3 failed
        std::atomic<bool> cancel{false};
        std::string path, name, result;     // result: the error (state 3) or the closing message
        int id = -1; unsigned mb = 0;
        bool open = false, finished = false;
    } job;
    auto create_drive = [&](unsigned mb) {
        namespace fs = std::filesystem;
        if (job.open) return;
        if (job.th.joinable()) job.th.join();
        job.open = true; job.finished = false; job.cancel = false; job.progress = 0; job.mb = mb;
        job.result.clear(); job.path.clear(); job.id = -1;
        job.name = mb % 1024 == 0 ? std::to_string(mb / 1024) + " GB" : std::to_string(mb) + " MB";
        std::error_code ec;
        std::string dir = new_drive_folder();
        if (dir.empty()) {                           // no folder yet: make "scsi" in the settings folder
            dir = (pref_dir.empty() ? std::string("") : pref_dir) + "scsi";
            fs::create_directories(fs::u8path(dir), ec);
            if (ec) { job.result = "Cannot create the folder " + dir + ": " + ec.message(); job.state = 3; return; }
        }
        int id = new_drive_id();
        if (id < 0) { job.result = "No free SCSI ID (0-6): every ID has a drive or an image in " + dir; job.state = 3; return; }
        job.id = id;
        job.path = (fs::u8path(dir) / ("HD" + std::to_string(id) + ".img")).u8string();
        const std::string path = job.path, label = "DISK00" + std::to_string(id);
        job.state = 1;
        job.th = std::thread([&job, path, mb, label]() {
            std::string err = efe::make_scsi_image(path, mb, false, label,
                                                   [&job](double p) { job.progress = p; return !job.cancel.load(); });
            job.result = err;
            job.state = err.empty() ? 2 : 3;
        });
    };
    // ---- SCSI > Drives and Physical Drives: the bus, and the computer's own drives
    struct PhysScan {
        std::thread th;
        std::mutex mx;
        std::vector<RawDisk::Info> list;
        std::atomic<bool> busy{false};
        bool open = false;
        std::atomic<bool> scanned{false};
        std::string msg; bool msg_err = false;
    } phys;
    auto phys_rescan = [&]() {
        if (phys.busy) return;
        if (phys.th.joinable()) phys.th.join();
        phys.busy = true;
        phys.th = std::thread([&phys]() {
            auto l = RawDisk::scan();
            { std::lock_guard<std::mutex> g(phys.mx); phys.list = std::move(l); }
            phys.scanned = true;
            phys.busy = false;
        });
    };
    [[maybe_unused]] auto free_scsi_id = [&]() -> int { for (int i = 0; i < 7; i++) if (i != 3 && !m.scsi.dev[i]) return i; return -1; };
    // window geometry: drives list (PB*), progress window (JB*)
    const int PBX = 190, PBY = 36, PBW = 1020, PBH = 540, PROWS = 7, PY0 = PBY + 292, PROW_H = 28;
    const int JBX = 390, JBY = 110, JBW = 620, JBH = 190;
    auto bus_btn = [&](int i) { return SDL_Rect{ PBX + PBW - 136, PBY + 66 + i * 23, 100, 19 }; };
    auto phys_btn = [&](int j) { return SDL_Rect{ PBX + PBW - 136, PY0 + j * PROW_H + 3, 100, 21 }; };
    const SDL_Rect btn_rescan{ PBX + PBW - 256, PBY + PBH - 42, 100, 26 }, btn_pclose{ PBX + PBW - 136, PBY + PBH - 42, 100, 26 };
    const SDL_Rect btn_job{ JBX + JBW - 136, JBY + JBH - 44, 100, 26 };
    int phys_top = 0;
    auto build_rows = [&]() {
        rows.assign(O_N, OptRow{});
        auto &r = rows;
        r[O_API].label = "Audio driver";
        for (size_t i = 0; i < apis.size(); i++) { r[O_API].items.push_back(apis[i].name); if (apis[i].id == edit.audio_api) r[O_API].sel = (int)i; }
        const auto &devs = devices_of(edit.audio_api);
        r[O_OUT].label = "Output device";
        r[O_OUT].items.push_back("(default)");
        for (auto &d : devs) if (d.outputs > 0) { r[O_OUT].items.push_back(d.name); if (d.name == edit.audio_out) r[O_OUT].sel = (int)r[O_OUT].items.size() - 1; }
        AudioDevice od = out_dev_info(edit);
        r[O_RATE].label = "Sample rate";
        r[O_RATE].items.push_back("automatic");
        std::vector<unsigned> rates = od.rates.empty() ? std::vector<unsigned>{ 44100, 48000, 88200, 96000 } : od.rates;
        for (unsigned v : rates) { if (v < 22050 || v > 192000) continue; r[O_RATE].items.push_back(std::to_string(v) + " Hz"); if (v == edit.rate) r[O_RATE].sel = (int)r[O_RATE].items.size() - 1; }
        r[O_BUF].label = "Buffer";
        for (unsigned b : BUFS) { r[O_BUF].items.push_back(std::to_string(b) + " samples"); if (b == edit.buffer) r[O_BUF].sel = (int)r[O_BUF].items.size() - 1; }
        int pairs = edit.audio_api == "sdl" ? 1 : std::max(1, od.outputs / 2);
        r[O_MAIN].label = "Main outputs";
        for (int p = 0; p < pairs; p++) r[O_MAIN].items.push_back("outputs " + std::to_string(p * 2 + 1) + "-" + std::to_string(p * 2 + 2));
        r[O_MAIN].sel = std::min(edit.main_pair, pairs - 1);
        for (int a = 0; a < 3; a++) {
            OptRow &x = r[O_AUX1 + a];
            // OEX-6 outputs: AUX 1, BUS 2, BUS 3 (BUS 2/3 are the internal effect buses)
            x.label = a == 0 ? "OEX-6 AUX 1" : "OEX-6 BUS " + std::to_string(a + 1);
            int first = 0;
            if (a == 0) { x.items.push_back("mixed into Main (dry)"); x.items.push_back("off"); first = 2; }
            else { x.items.push_back("off"); first = 1; }
            for (int p = 0; p < pairs; p++) x.items.push_back("outputs " + std::to_string(p * 2 + 1) + "-" + std::to_string(p * 2 + 2));
            int ap = edit.aux_pair[a];
            if (ap >= 0 && ap < pairs) x.sel = first + ap;
            else x.sel = (a == 0 && ap == -2) ? 1 : 0;
        }
        r[O_IN].label = "Input device";
        r[O_IN].items.push_back("(none)");
        r[O_IN].items.push_back("(default)");
        if (edit.audio_in == "*") r[O_IN].sel = 1;
        for (auto &d : devs) if (d.inputs > 0) {
            if (edit.audio_api == "asio" && d.name != od.name) continue;   // ASIO: one device at a time
            r[O_IN].items.push_back(d.name);
            if (d.name == edit.audio_in) r[O_IN].sel = (int)r[O_IN].items.size() - 1;
        }
        AudioDevice idv = in_dev_info(edit);
        int nin = edit.audio_api == "sdl" ? 2 : std::max(1, idv.inputs);
        r[O_INL].label = "Channel (mono)";
        for (int c = 0; c < nin; c++) r[O_INL].items.push_back(std::to_string(c + 1));
        r[O_INL].sel = std::min(edit.in_left, nin - 1);
        r[O_MIDIIN].label = "MIDI In";
        r[O_MIDIIN].items.push_back("(none)");
        for (auto &p : midi_ins) { r[O_MIDIIN].items.push_back(p); if (p == edit.midi_in) r[O_MIDIIN].sel = (int)r[O_MIDIIN].items.size() - 1; }
        r[O_MIDIOUT].label = "MIDI Out";
        r[O_MIDIOUT].items.push_back("(none)");
        for (auto &p : midi_outs) { r[O_MIDIOUT].items.push_back(p); if (p == edit.midi_out) r[O_MIDIOUT].sel = (int)r[O_MIDIOUT].items.size() - 1; }
        r[O_KBCH].label = "Keyboard channel";
        for (int c = 1; c <= 16; c++) r[O_KBCH].items.push_back(std::to_string(c));
        r[O_KBCH].sel = std::clamp(edit.kbd_channel, 1, 16) - 1;
        r[O_MIDIMAP].label = "MIDI In → channel";
        r[O_MIDIMAP].items = { "the on-screen keyboard one", "as received (all)" };
        r[O_MIDIMAP].sel = edit.midi_remap ? 0 : 1;
        // SCSI folder: default, the chosen folder (shown by its path), or pick another one
        r[O_SCSI].label = "Drive images folder";
        r[O_SCSI].items.push_back("\"scsi\" next to the program");
        if (!edit.scsi_dir.empty()) { r[O_SCSI].items.push_back(edit.scsi_dir); r[O_SCSI].sel = 1; }
        r[O_SCSI].items.push_back("Choose folder...");
        // a new hard disk image, already formatted, in that folder (on the first free SCSI ID)
        r[O_NEWSIZE].label = "New drive size";
        for (int mb : NEW_SIZES) {
            r[O_NEWSIZE].items.push_back(mb % 1024 == 0 ? std::to_string(mb / 1024) + " GB" : std::to_string(mb) + " MB");
            if (mb == new_mb) r[O_NEWSIZE].sel = (int)r[O_NEWSIZE].items.size() - 1;
        }
        // folders: the Floppy page's disk images, the Drive Library's drive images, pictures of labels / covers
        auto folder_row = [&](int row, const char *label, const char *none, const std::string &v) {
            r[row].label = label;
            r[row].items.push_back(none);
            if (!v.empty()) { r[row].items.push_back(v); r[row].sel = 1; }
            r[row].items.push_back("Choose folder...");
        };
        folder_row(O_FLOPDIR, "Floppy disk images", "(not chosen)", edit.floppy_dir);
        folder_row(O_LIBDIR, "SCSI drive images", "the SCSI drives folder", edit.scsi_library);
        folder_row(O_LABDIR, "Label pictures / CD covers", "next to the images only", edit.labels_dir);
        r[O_NEWMAKE].label = "New drive";
        int id = new_drive_id();
        r[O_NEWMAKE].items.push_back(id < 0 ? "No free SCSI ID in the folder" : "Create HD" + std::to_string(id) + ".img (formatted)");
        r[O_BOOT].label = "Boot from";
        r[O_BOOT].items = { "Floppy: the OS disk image", "No floppy: SCSI drive or Flash Bank" };
        r[O_BOOT].sel = edit.boot_scsi ? 1 : 0;
        r[O_FAST].label = "Loading / saving";
        r[O_FAST].items = { "Fast: full speed, no sound meanwhile", "Real speed (as the EPS-16 Plus)" };
        r[O_FAST].sel = edit.fast_disk ? 0 : 1;
    };
    // a row changed: write it back into `edit` and rebuild the dependent rows
    auto row_changed = [&](int row) {
        const OptRow &x = rows[row];
        const std::string &v = x.items.empty() ? std::string() : x.items[x.sel];
        switch (row) {
        case O_API: edit.audio_api = apis[x.sel].id; edit.audio_out.clear(); edit.audio_in.clear(); edit.rate = 0;
                    edit.main_pair = 0; for (auto &p : edit.aux_pair) p = -1; edit.in_left = edit.in_right = 0; break;
        case O_OUT: edit.audio_out = x.sel == 0 ? "" : v; edit.rate = 0; break;
        case O_RATE: edit.rate = x.sel == 0 ? 0 : (unsigned)atoi(v.c_str()); break;
        case O_BUF: edit.buffer = BUFS[x.sel]; break;
        case O_MAIN: edit.main_pair = x.sel; break;
        case O_AUX1: edit.aux_pair[0] = x.sel == 0 ? -1 : x.sel == 1 ? -2 : x.sel - 2; break;
        case O_AUX2: case O_AUX3: edit.aux_pair[row - O_AUX1] = x.sel - 1; break;
        case O_IN: edit.audio_in = x.sel == 0 ? "" : x.sel == 1 ? "*" : v; edit.in_left = edit.in_right = 0; break;
        case O_INL: edit.in_left = edit.in_right = x.sel; break;
        case O_MIDIMAP: edit.midi_remap = x.sel == 0; break;
        case O_MIDIIN: edit.midi_in = x.sel == 0 ? "" : v; edit.midi_in_set = true; break;
        case O_MIDIOUT: edit.midi_out = x.sel == 0 ? "" : v; break;
        case O_NEWSIZE: new_mb = NEW_SIZES[std::clamp(x.sel, 0, (int)NEW_SIZES.size() - 1)]; break;
        case O_FLOPDIR: case O_LIBDIR: case O_LABDIR: {
            std::string &v = row == O_FLOPDIR ? edit.floppy_dir : row == O_LIBDIR ? edit.scsi_library : edit.labels_dir;
            if (x.sel == 0) v.clear();
            else if (x.sel == (int)x.items.size() - 1) {      // "Choose folder..."
                std::string d = nmenu.choose_folder_dialog(row == O_FLOPDIR ? "Floppy disk images folder" : row == O_LIBDIR ? "SCSI drive images folder"
                                                                            : "Folder of label pictures and CD covers");
                if (!d.empty()) v = d;
            }
            break;
        }
        case O_SCSI:
            if (x.sel == 0) edit.scsi_dir.clear();
            else if (x.sel == (int)x.items.size() - 1) {      // "Choose folder..."
                std::string d = nmenu.choose_folder_dialog("SCSI drive images folder (HD0.img, CD5.iso ...)");
                if (!d.empty()) edit.scsi_dir = d;
#if !defined(_WIN32) && !defined(__APPLE__)
                else opt_msg = "No folder chosen (the dialog needs zenity or kdialog): scsi_dir can also be set in eps16.cfg";
#endif
            }
            break;
        case O_KBCH: edit.kbd_channel = x.sel + 1; break;
        case O_BOOT: edit.boot_scsi = x.sel == 1; break;
        case O_FAST: edit.fast_disk = x.sel == 0; break;
        }
        build_rows();
        if (oex_mode) oex_apply = true;        // (the OEX page has no Apply button: done after the events)
    };
    // the Floppy page (Disk Library) and the SCSI page (Drive Library): one at a time, over the panel
    FloppyPage fpage;
    bool floppy_open = false;
    ScsiPage spage;
    spage.machine = "EPS-16 Plus";
    fpage.label_style = 1;                       // (the EPS-16 Plus sound library labels)
    spage.set_types(cfg.scsi_type);
    fpage.set_labels_folder(cfg.labels_dir);
    spage.set_labels_folder(cfg.labels_dir);
    bool scsi_open = false;
    int mouse_x = -1, mouse_y = -1;
    auto open_options = [&]() {
        for (auto it = dev_cache.begin(); it != dev_cache.end(); ) {
            if (it->first == "asio" && cfg.audio_api == "asio" && audio_active) ++it;   // loading ASIO drivers would stop the stream
            else it = dev_cache.erase(it);
        }
        edit = cfg;
        midi_ins = midi.in_ports(); midi_outs = midi.out_ports();
        build_rows();
        scsi_open = floppy_open = false;                // (one page at a time)
        opts_open = true;
        drop_row = -1;
        oex_mode = false;
        if ((opt_cur >= O_AUX1 && opt_cur <= O_AUX3) || (opt_cur >= O_SCSI && opt_cur <= O_NEWMAKE)) opt_cur = O_API;   // (rows of the OEX and SCSI pages)
    };
    auto open_oex = [&]() { open_options(); oex_mode = true; opt_cur = O_AUX1; };
    auto apply_options = [&]() {           // call with mmx NOT held
        safe.arm("Options > Apply", SDL_GetTicks());   // (a driver that crashes with the new settings)
        bool scsi_changed = edit.scsi_dir != cfg.scsi_dir;
        bool boot_changed = edit.boot_scsi != cfg.boot_scsi;
        bool flash_changed = edit.flash_bank != cfg.flash_bank || edit.bank0_ram != cfg.bank0_ram;
        cfg = edit;
        cfg.midi_in_set = true;
        nmenu.set_display(false, cfg.colour);
        {
            std::lock_guard<std::mutex> g(mmx);
            apply_audio();
            if (scsi_changed) {           // the drives of the old folder go, the new folder's come in
                for (auto &d : m.scsi.dev) d.reset();
                std::string d = scsi_dir_of(cfg);
                if (!d.empty()) m.scsi.attach_dir(d);
                apply_saved_mounts();
                scsi_note = "SCSI: " + (d.empty() ? std::string("no folder") : d) + "  (restart the EPS to scan the new drives)";
            }
            if (boot_changed) {           // restart the EPS the new way: no floppy (SCSI boot) or the OS disk in the drive
                if (m.fdc.has_disk() && m.fdc.dirty && !readonly) m.fdc.save();
                if (cfg.boot_scsi) { if (m.fdc.has_disk()) m.eject_disk(); }
                else if (!m.fdc.has_disk() && !os_disk.empty()) m.insert_disk(os_disk);
                m.reset();
                scsi_note = cfg.boot_scsi ? (cfg.flash_bank ? "Restarted: no floppy in the drive, booting from the Flash Bank or a SCSI drive" : "Restarted: booting from the SCSI drive (no floppy in the drive)")
                                          : (os_disk.empty() ? "Restarted: no OS disk image found in the roms folder"
                                                             : "Restarted: booting from the OS disk image");
            }
            if (flash_changed) {          // fitting or removing a board: the EPS is switched off and on again
                if (m.flash.dirty && !flash_path.empty()) m.flash.save(flash_path);
                if (cfg.flash_bank) {     // (a board fitted for the first time: its file's place is made now)
                    std::string p = FlashBank::file_for(cfg.app_dir, pref_folder, true);
                    if (p != flash_path) { flash_path = p; if (!m.flash.load(flash_path)) m.flash.mem.assign(FlashBank::SIZE, 0xff); }
                }
                m.flash.install(cfg.flash_bank);
                m.set_bank0_ram(cfg.bank0_ram && !cfg.flash_bank);
                if (!boot_changed) { if (m.fdc.has_disk() && m.fdc.dirty && !readonly) m.fdc.save(); m.reset(); }
                scsi_note = cfg.flash_bank ? "Restarted with the FB-2 Flash Bank (contents: " + flash_path + ")"
                          : cfg.bank0_ram ? "Restarted with 2 MB of RAM on J2 (memory mod: the stock OS does not use it yet)"
                                          : "Restarted without the FB-2 Flash Bank (its contents are kept)";
            }
        }
        if (fpage.folder() != cfg.floppy_dir && !cfg.floppy_dir.empty()) fpage.set_folder(cfg.floppy_dir);
        if (!cfg.scsi_library.empty()) { if (spage.folder() != cfg.scsi_library) spage.set_folder(cfg.scsi_library); }
        else if (spage.folder() != scsi_dir_of(cfg)) spage.set_folder(scsi_dir_of(cfg));
        fpage.set_labels_folder(cfg.labels_dir);
        spage.set_labels_folder(cfg.labels_dir);
        midi.apply(cfg.midi_in, cfg.midi_out);
        opt_msg = midi.error.empty() ? "" : midi.error;
        fast_disk = cfg.fast_disk;
        cfg.save();
    };
    // layout of the options page: a faceplate-like panel with two columns of drop-down fields
    const int OX = 110, OY = 52, OW = 1180, OH = 554;
    const int ROW_H = 29, Y0 = OY + 74, LABEL_W = 214, FIELD_W = 330, COL_X[2] = { OX + 36, OX + 616 };
    const SDL_Rect btn_apply{OX + OW - 214, OY + OH - 46, 70, 26}, btn_close{OX + OW - 112, OY + OH - 46, 70, 26};
    struct Sect { const char *title; int col, y; std::vector<int> rows; };
    // sections: title, column, top, rows. (The AUX outputs and the SCSI drives are not here: they
    // have their own menus, OEX and SCSI)
    const Sect sects[5] = {
        { "Audio Outputs", 0, Y0, { O_API, O_OUT, O_RATE, O_BUF, O_MAIN } },
        { "Sampler Input", 1, Y0, { O_IN, O_INL } },
        { "MIDI", 1, Y0 + ROW_H * 3 + 6, { O_MIDIIN, O_MIDIOUT, O_KBCH, O_MIDIMAP } },
        { "Hardware", 0, Y0 + ROW_H * 6 + 6, { O_FAST, O_BOOT } },
        { "Folders", 1, Y0 + ROW_H * 8 + 14, { O_FLOPDIR, O_LIBDIR, O_LABDIR } } };
    // OEX-6 page (menu OEX): a copy of the Output Expander's top, with the AUX 1 / BUS 2 / BUS 3
    // outputs chosen under their legends. Positions in "photo units" (a 1450 x 645 picture of the box).
    const int XX = 150, XY = 40, XW = 1100, XH = 452;
    const float XS = XW / 1450.0f;
    auto oxp = [&](float u) { return XX + u * XS; };
    auto oyp = [&](float v) { return XY + v * XS; };
    const float OEX_CX[3] = { 555, 908, 1259 };            // centres of the AUX 1 / BUS 2 / BUS 3 groups
    auto field_rect = [&](int row) -> SDL_Rect {
        if (oex_mode) {
            if (row < O_AUX1 || row > O_AUX3) return SDL_Rect{ 0, 0, 0, 0 };
            const float cx = OEX_CX[row - O_AUX1];
            return SDL_Rect{ (int)oxp(cx - 112), (int)oyp(108), (int)(224 * XS), 22 };
        }
        for (const Sect &sc : sects)
            for (size_t i = 0; i < sc.rows.size(); i++)
                if (sc.rows[i] == row) return SDL_Rect{ COL_X[sc.col] + LABEL_W, sc.y + ROW_H * (1 + (int)i) + 3, FIELD_W, ROW_H - 6 };
        return SDL_Rect{ 0, 0, 0, 0 };
    };
    // drop-down list of the open field
    const int DROP_H = 24, DROP_MAX = 12;
    auto drop_rect = [&]() -> SDL_Rect {
        SDL_Rect f = field_rect(drop_row);
        int n = std::min((int)rows[drop_row].items.size(), DROP_MAX);
        SDL_Rect r{ f.x, f.y + f.h + 2, f.w, n * DROP_H + 6 };
        if (r.y + r.h > H - 8) r.y = f.y - 2 - r.h;          // no room below: open upwards
        return r;
    };
    auto open_drop = [&](int row) {
        if (row == O_NEWMAKE) { if (!oex_mode) create_drive((unsigned)new_mb); build_rows(); return; }   // an action, not a list
        if (row < 0 || rows[row].items.empty()) return;
        drop_row = row; drop_hover = rows[row].sel;
        int n = (int)rows[row].items.size();
        drop_top = std::clamp(rows[row].sel - DROP_MAX / 2, 0, std::max(0, n - DROP_MAX));
    };
    auto drop_scroll_to = [&](int i) {
        int n = (int)rows[drop_row].items.size();
        if (i < drop_top) drop_top = i;
        if (i >= drop_top + DROP_MAX) drop_top = i - DROP_MAX + 1;
        drop_top = std::clamp(drop_top, 0, std::max(0, n - DROP_MAX));
    };
    // keyboard order of the fields
    const int ORDER[] = { O_API, O_OUT, O_RATE, O_BUF, O_MAIN, O_FAST, O_BOOT,
                          O_IN, O_INL, O_MIDIIN, O_MIDIOUT, O_KBCH, O_MIDIMAP };
    const int N_ORDER = (int)(sizeof ORDER / sizeof ORDER[0]);
    auto order_pos = [&](int row) { for (int i = 0; i < N_ORDER; i++) if (ORDER[i] == row) return i; return 0; };
    bool show_kb = cfg.show_keyboard;
    // window layout: keyboard strip shown or hidden (it is always there while the options are
    // open, they need the room)
    auto apply_layout = [&]() {
        bool full = show_kb || opts_open || phys.open || floppy_open || scsi_open;
        int nh = full ? H : STRIP_Y + STATUS_H;
        if (nh == H_cur) return;
        int ww, wh; SDL_GetWindowSize(win, &ww, &wh);
        bool resizable = !(SDL_GetWindowFlags(win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP));
        float sc = (float)wh / (H_cur + NativeMenu::BAR_H);
        H_cur = nh; status_y = full ? STATUS_Y : STRIP_Y;
        SDL_RenderSetLogicalSize(R, W, H_cur + NativeMenu::BAR_H);
        nmenu.set_aspect(W, H_cur);
        if (resizable) SDL_SetWindowSize(win, ww, (int)((H_cur + NativeMenu::BAR_H) * sc + 0.5f));
    };
    nmenu.init(win, show_kb);
    nmenu.set_display(false, cfg.colour);
    nmenu.set_aspect(W, H_cur);           // resizing keeps the panel's proportions
    auto toggle_keyboard = [&]() {
        show_kb = !show_kb; cfg.show_keyboard = show_kb; cfg.save();
        nmenu.set_keyboard(show_kb);
        apply_layout();
    };
    auto inside = [](const SDL_Rect &r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
    auto change = [&](int row, int dir) {
        if (row < 0 || row >= O_N || rows[row].items.empty()) return;
        int n = (int)rows[row].items.size();
        rows[row].sel = (rows[row].sel + dir + n) % n;
        row_changed(row);
    };

    // ---------------------------------------------------------------- UI state
    auto controls = make_controls(rack);
    uint32_t power_down_t = 0; bool power_held = false;
    bool rec_latched = false;       // RECORD works as a toggle in the window
    // Patch Select buttons (on the keyboard model they sit left of the wheels; panel indices 0/1)
    int held_ctl = -1;
    { std::lock_guard<std::mutex> g(mmx); for (auto &c : controls) m.analog[c.ch] = ctl_raw(c); }
    int held_button = -1, held_key = -1;
    bool arrows_both = false;                       // right click on Up/Down: both arrows held
    bool kb_down[KEYS] = {};
    bool wheel_from_midi[2] = { false, false };     // the wheel in the window shows the MIDI value
    int velocity = 100;
    std::string status = disk.empty() ? (boot_scsi ? (cfg.flash_bank ? "No floppy in the drive: booting from the Flash Bank or SCSI (drop a disk image on the window to insert one)" : "Booting from SCSI: no floppy in the drive (drop a disk image on the window to insert one)")
                                                   : "No OS disk found in the roms folder: drop a disk image (.img, .ede, .eda, .hfe) or an instrument (.efe) on the window")
                                      : "Disk: " + disk;
    uint32_t status_t = SDL_GetTicks();
    if (!safe_note.empty()) status = safe_note;

    auto press_key = [&](int k, bool down, int vel) {
        if (k < 0 || k >= KEYS) return;
        if (kb_down[k] == down) return;
        kb_down[k] = down;
        // the rack has no keyboard: the strip is a MIDI keyboard on the chosen channel
        int ch = (std::clamp(cfg.kbd_channel, 1, 16) - 1);
        m.midi_in((uint8_t)(0x90 | ch)); m.midi_in((uint8_t)(k + 36)); m.midi_in((uint8_t)(down ? vel : 0));
    };
    // pitch / mod wheels of the strip: MIDI pitch bend and modulation (CC 1) on the same channel
    auto wheel_midi = [&](const Ctl &c) {
        if (c.on_rack) return;
        int ch = (std::clamp(cfg.kbd_channel, 1, 16) - 1);
        double v = std::clamp(c.val, 0.0, 1.0);
        if (c.ch == Eps16::AN_PITCH) { int b = std::clamp((int)(v * 16383 + 0.5), 0, 16383); m.midi_in((uint8_t)(0xe0 | ch)); m.midi_in((uint8_t)(b & 127)); m.midi_in((uint8_t)(b >> 7)); }
        else if (c.ch == Eps16::AN_MOD) { m.midi_in((uint8_t)(0xb0 | ch)); m.midi_in(1); m.midi_in((uint8_t)std::clamp((int)(v * 127 + 0.5), 0, 127)); }
    };
    // Patch Select is not a panel key: the two buttons switch resistors on the analog input AN1
    // (measured thresholds with the reference at 600: none < 368 < right < 628 < left < 916 < both)
    bool patch_held[2] = { false, false };
    auto btn = [&](int idx, bool down) {
        if (idx == RackUI::PATCH_L || idx == RackUI::PATCH_R) {
            patch_held[idx - RackUI::PATCH_L] = down;
            static const uint16_t v[4] = { 0, 770, 500, 1010 };   // none, left, right, both
            m.analog[1] = v[(patch_held[0] ? 1 : 0) | (patch_held[1] ? 2 : 0)];
            return;
        }
        m.panel.button(idx, down);
    };
    // a disk image: SCSI if it is named/sized like one (HD0.img, CD5.iso, > 2 MB), else the floppy drive
    // Ensoniq single files (.efe/.efa, Giebler format) dropped together go on one temporary
    // floppy, which is then put in the drive: load them with LOAD as from any disk
    std::vector<std::string> drop_files;
    if (!startup_msg.empty()) { status = startup_msg; status_t = SDL_GetTicks(); }
    auto insert_files = [&](const std::vector<std::string> &files) {
        if (efe::too_big_for_floppy(files, false)) {
            std::string label; int id = -1;
            std::string err = mount_efe_scsi(files, label, id);
            status = err.empty() ? efe_scsi_text(files, label, id, true) : err;
            status_t = SDL_GetTicks();
            return;
        }
        std::string path, label, err = efe::make_disk_file(files, false, "eps16-", path, label);
        if (!err.empty()) { status = err; status_t = SDL_GetTicks(); return; }
        if (m.fdc.dirty && !readonly) m.fdc.save();
        if (m.insert_disk(path))
            status = (files.size() == 1 ? "\"" + label + "\" was mounted as a floppy disk" : std::to_string(files.size()) + " files were mounted as a floppy disk") +
                     std::string(": press LOAD to load ") + (files.size() == 1 ? "it" : "them");
        else status = "Cannot open " + path;
        status_t = SDL_GetTicks();
    };
    auto open_image = [&](const std::string &p) {
        if (efe::is_single_file(p)) { insert_files({ p }); return; }
        std::string r = m.scsi.attach_file(p, 3, 4);        // (an .iso goes on SCSI ID 4)
        if (!r.empty()) { status = r; status_t = SDL_GetTicks(); return; }
        if (m.fdc.dirty && !readonly) m.fdc.save();
        if (m.insert_disk(p)) status = m.fdc.mirage() ? std::string("Mirage disk in the drive: Command > System/MIDI > LOAD MIRAGE-DSK SOUND (the OS disk is needed first)") : "Disk inserted: " + p;
        else status = "Cannot open " + p;
        status_t = SDL_GetTicks();
    };
    auto save_disk = [&]() {
        if (readonly || !m.fdc.dirty) return;
        if (m.fdc.save()) { status = "Disk saved: " + m.fdc.path; status_t = SDL_GetTicks(); }
    };
    // ---- save states (States menu, Ctrl+Shift+1..8 = save, Ctrl+1..8 = load); the machine lock is held
    auto refresh_state_slots = [&]() {
        if (pref_dir.empty()) return;
        std::string l[8]; bool u[8];
        for (int i = 0; i < 8; i++) l[i] = state_slots::label(pref_dir, i, &u[i]);
        nmenu.set_state_slots(l, u);
    };
    auto state_slot = [&](int slot, bool save) {
        status_t = SDL_GetTicks();
        if (pref_dir.empty()) { status = "No settings folder: save states are not available"; return; }
        const std::string f = state_slots::path(pref_dir, slot), n = std::to_string(slot + 1);
        if (save) {
            save_disk();                                // (the state takes the floppy back from its file)
            status = state_slots::write(f, m.save_state()) ? "State saved in slot " + n : "Cannot write " + f;
            refresh_state_slots();
            return;
        }
        std::vector<uint8_t> d;
        if (!state_slots::read(f, d)) { status = "Slot " + n + " is empty"; return; }
        save_disk();
        std::string why;
        if (!m.load_state(d, &why)) { status = "Cannot load slot " + n + ": " + why; return; }
        held_button = -1; held_key = -1; held_ctl = -1;
        status = "State " + n + " loaded" + (why.empty() ? std::string() : "  (" + why + ")");
    };
    refresh_state_slots();

    auto shortcut = [&](SDL_Keycode kc) -> int {
        switch (kc) {
        case SDLK_UP: return 10; case SDLK_DOWN: return 11; case SDLK_LEFT: return 16; case SDLK_RIGHT: return 17;
        case SDLK_RETURN: case SDLK_KP_ENTER: return 35;
        case SDLK_BACKSPACE: case SDLK_ESCAPE: return 33;
        // number row 1-8 (and F1-F8) = Instrument/Track buttons 1-8
        case SDLK_1: case SDLK_F1: return 2; case SDLK_2: case SDLK_F2: return 8;
        case SDLK_3: case SDLK_F3: return 14; case SDLK_4: case SDLK_F4: return 20;
        case SDLK_5: case SDLK_F5: return 4; case SDLK_6: case SDLK_F6: return 34;
        case SDLK_7: case SDLK_F7: return 28; case SDLK_8: case SDLK_F8: return 22;
        case SDLK_r: return 3;        // RECORD (hold it and press Space for record + play)
        // numeric keypad = the page buttons, as printed on the keypad (1 = Env 1, 4 = Pitch... 0 = Track)
        case SDLK_KP_1: return 13; case SDLK_KP_2: return 18; case SDLK_KP_3: return 19; case SDLK_KP_4: return 24;
        case SDLK_KP_5: return 25; case SDLK_KP_6: return 30; case SDLK_KP_7: return 31; case SDLK_KP_8: return 36;
        case SDLK_KP_9: return 37; case SDLK_KP_0: return 12;
        case SDLK_SPACE: return 29;   // PLAY (Ctrl+Space / Shift+Space = STOP/CONT, see below)
        // the mode buttons
        case SDLK_l: return 26;       // LOAD
        case SDLK_e: return 5;        // EDIT
        case SDLK_c: return 6;        // CMD
        case SDLK_g: return 15;       // INST
        case SDLK_h: return 21;       // SEQ/SONG
        case SDLK_j: return 27;       // SYSTEM/MIDI
        case SDLK_k: return 9;        // EFFECTS
        case SDLK_z: case SDLK_F11: return RackUI::PATCH_L;   // Patch Select left / right
        case SDLK_x: case SDLK_F12: return RackUI::PATCH_R;
        }
        return -1;
    };
    int held_kbd_button[512]; for (auto &x : held_kbd_button) x = -1;
    bool quit = false;
    std::string shown_title;

    while (!quit) {
        // an ASIO driver that asked for a reset: its device is opened again from here (after a moment, as
        // drivers ask several times in a row; not for ever, if opening it makes the driver ask again)
        {
            static Uint32 asked = 0, first = 0; static int times = 0;
            const Uint32 now = SDL_GetTicks();
            if (aio.reset_requested()) asked = now | 1;
            if (asked && now - asked > 250) {
                asked = 0;
                if (now - first > 10000) { first = now; times = 0; }
                if (++times <= 4) { std::lock_guard<std::mutex> g(mmx); apply_audio(); }
            }
        }
        safe.tick(SDL_GetTicks());   // (the devices have run a while: the marker goes)
        Panel pv;                     // snapshot of the machine state for drawing
        bool fdc_dirty, has_disk, scsi_fitted, drive_busy;
        uint32_t scsi_act = 0, scsi_wr = 0;
        std::string scsi_sum, disk_path;
        bool had_events = false;      // (the frame is drawn again when something happened)
        bool want_options = false, want_oex = false, want_scsi_folder = false, want_scsi_mount = false, want_apply = false, want_kb_toggle = false, want_open = false, want_record = false, want_export = false, want_floppy = false, want_floppy_folder = false, want_scsi_lib = false, want_scsi_lib_folder = false;
        std::string bus_paths[8];
        {
            // collect the events first: on Windows SDL_PollEvent can block while the window is
            // dragged, and the machine must not stay locked meanwhile
            std::vector<SDL_Event> evs;
            // (the menu commands are read here: SDL reuses the Windows message of an event on the next
            // SDL_PollEvent, so read later they would often be lost)
            std::vector<NativeMenu::Cmd> cmds;
            {
                SDL_Event ev;
                while (SDL_PollEvent(&ev)) {
                    NativeMenu::Cmd mc = nmenu.command(ev);
                    if (nmenu.bar_event(ev, mc) && !mc) { had_events = true; continue; }     // (Linux: the menu in the window)
                    if (!mc && notice.event(ev)) {
                        had_events = true;
                        if (!notice.open) { cfg.notice_seen = APP_VERSION; cfg.save(); }
                        continue;
                    }
                    if (ev.type == SDL_SYSWMEVENT && !mc) continue;      // other Windows messages: not used
                    evs.push_back(ev); cmds.push_back(mc); had_events = true;
                }
            }
            std::unique_lock<std::mutex> lk(mmx, std::defer_lock);
            for (SDL_Event &e : evs) {
                if (e.type == SDL_QUIT) { quit = true; break; }
                if (const NativeMenu::Cmd mc = cmds[&e - evs.data()]) {
                    if (!lk.owns_lock()) lk.lock();
                    switch (mc) {
                    case NativeMenu::OPEN_DISK: want_open = true; break;
                    case NativeMenu::EJECT_DISK:
                        if (m.fdc.has_disk()) { save_disk(); m.eject_disk(); status = "Disk ejected"; } else status = "The drive is empty";
                        status_t = SDL_GetTicks(); break;
                    case NativeMenu::SAVE_DISK: save_disk(); if (!m.fdc.dirty) { status = "Disk saved"; status_t = SDL_GetTicks(); } break;
                    case NativeMenu::RESET: save_disk(); m.reset(); status = "Reset"; status_t = SDL_GetTicks(); break;
                    case NativeMenu::EXIT: quit = true; break;
                    case NativeMenu::TOGGLE_KEYBOARD: want_kb_toggle = true; break;
                    case NativeMenu::OPTIONS: if (opts_open && !oex_mode) opts_open = false; else want_options = true; break;
                    case NativeMenu::OEX: if (opts_open && oex_mode) opts_open = false; else want_oex = true; break;
                    case NativeMenu::SCSI_FOLDER: want_scsi_folder = true; break;
                    case NativeMenu::SCSI_MOUNT: want_scsi_mount = true; break;
                    case NativeMenu::SCSI_PHYSICAL: phys.open = true; phys.msg.clear(); phys_rescan(); break;
                    case NativeMenu::FLOPPY_PAGE: if (floppy_open) { floppy_open = false; apply_layout(); } else want_floppy = true; break;
                    case NativeMenu::FLOPPY_FOLDER: want_floppy_folder = true; break;
                    case NativeMenu::SCSI_LIBRARY: if (scsi_open) { scsi_open = false; apply_layout(); } else want_scsi_lib = true; break;
                    case NativeMenu::SCSI_LIB_FOLDER: want_scsi_lib_folder = true; break;
                    case NativeMenu::RECORD_WAV: want_record = true; break;
                    case NativeMenu::EXPORT_WAVS: want_export = true; break;
                    case NativeMenu::STATE_FOLDER: if (!pref_dir.empty()) state_slots::open_folder(pref_dir); break;
                    default:
                        if (mc >= NativeMenu::STATE_SAVE_0 && mc <= NativeMenu::STATE_SAVE_LAST) state_slot(mc - NativeMenu::STATE_SAVE_0, true);
                        if (mc >= NativeMenu::STATE_LOAD_0 && mc <= NativeMenu::STATE_LOAD_LAST) state_slot(mc - NativeMenu::STATE_LOAD_0, false);
                        if (mc >= NativeMenu::SCSI_CREATE_0 && mc < NativeMenu::SCSI_CREATE_0 + N_NEW_DRIVE_MB)
                            create_drive((unsigned)NEW_DRIVE_MB[mc - NativeMenu::SCSI_CREATE_0]);
                        if (mc >= NativeMenu::COLOUR_0 && mc < NativeMenu::COLOUR_0 + N_DISPLAY_COLOURS) {   // View > Colour
                            cfg.colour = mc - NativeMenu::COLOUR_0; edit.colour = cfg.colour; cfg.save();
                            apply_colour(); nmenu.set_display(false, cfg.colour);
                        }
                        break;
                    }
                    continue;
                }
                // ---- Floppy page: it takes the input
                if (e.type == SDL_MOUSEMOTION) { mouse_x = e.motion.x; mouse_y = e.motion.y; }
                // ---- SCSI page (Drive Library): it takes the input
                if (scsi_open && !job.open && !phys.open) {
                    if (e.type == SDL_KEYDOWN) {
                        SDL_Keycode kc = e.key.keysym.sym;
                        const bool ctrl = (e.key.keysym.mod & KMOD_CTRL) != 0;
                        if (kc == SDLK_ESCAPE && spage.chooser_open()) spage.close_chooser();
                        else if (kc == SDLK_ESCAPE || (kc == SDLK_d && ctrl)) { scsi_open = false; apply_layout(); if (kc == SDLK_d && !(e.key.keysym.mod & KMOD_SHIFT)) want_floppy = true; }
                        else spage.key(kc);
                    } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                        std::string pth; int sid = -1;
                        switch (spage.click(e.button.x, e.button.y, pth, sid)) {
                        case ScsiPage::MOUNT: {
                            if (!lk.owns_lock()) lk.lock();
                            ScsiDrive d;
                            if (!scsi_drive_read(pth, d)) { status = "Cannot read " + pth; status_t = SDL_GetTicks(); break; }
                            {   // the kind chosen in "Mount as" (kept for this image)
                                const int mt = spage.mount_type();
                                if (mt < 0) cfg.scsi_type.erase(pth); else cfg.scsi_type[pth] = mt;
                                spage.set_types(cfg.scsi_type);
                                scsi_set_type(d, mt);
                            }
                            for (int j = 0; j < 8; j++)
                                if (j != sid && m.scsi.dev[j] && m.scsi.dev[j]->path == pth) { m.scsi.dev[j].reset(); cfg.scsi_mount[j] = "-"; }
                            const std::string before = m.scsi.dev[sid] ? m.scsi.dev[sid]->path : std::string();
                            if (m.scsi.attach(sid, pth, d.type, d.block_size)) {
                                cfg.scsi_mount[sid] = pth; cfg.save();
                                status = d.kind_name + " " + (d.id.empty() ? d.file : "\"" + d.id + "\"") + " on SCSI ID " + std::to_string(sid) +
                                         (before.empty() ? "" : " (in place of " + std::filesystem::u8path(before).filename().u8string() + ")") +
                                         ": reset the EPS-16 Plus (File > Reset) for it to find the drive";
                            } else status = "Cannot mount " + d.file + (m.scsi.attach_error.empty() ? "" : ": " + m.scsi.attach_error);
                            status_t = SDL_GetTicks();
                            break;
                        }
                        case ScsiPage::UNMOUNT:
                            if (!lk.owns_lock()) lk.lock();
                            if (sid >= 0 && sid < 8 && m.scsi.dev[sid]) {
                                status = "SCSI ID " + std::to_string(sid) + " unmounted: " + std::filesystem::u8path(m.scsi.dev[sid]->path).filename().u8string();
                                status_t = SDL_GetTicks();
                                m.scsi.dev[sid].reset();
                                cfg.scsi_mount[sid] = "-"; cfg.save();
                            }
                            break;
                        case ScsiPage::CHOOSE_FOLDER: want_scsi_lib_folder = true; break;
                        case ScsiPage::CLOSE: scsi_open = false; apply_layout(); break;
                        default: break;
                        }
                    } else if (e.type == SDL_MOUSEWHEEL) spage.wheel(wheel_y(e.wheel));
                    if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP ||
                        e.type == SDL_MOUSEWHEEL || e.type == SDL_MOUSEMOTION || e.type == SDL_TEXTINPUT) continue;
                }
                if (floppy_open && !job.open && !phys.open) {
                    if (e.type == SDL_KEYDOWN) {
                        SDL_Keycode kc = e.key.keysym.sym;
                        if (kc == SDLK_ESCAPE || (kc == SDLK_d && (e.key.keysym.mod & KMOD_CTRL))) { floppy_open = false; apply_layout(); if (kc == SDLK_d && (e.key.keysym.mod & KMOD_SHIFT)) want_scsi_lib = true; }
                        else fpage.key(kc);
                    } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                        std::string pth;
                        switch (fpage.click(e.button.x, e.button.y, pth)) {
                        case FloppyPage::INSERT: {
                            if (!lk.owns_lock()) lk.lock();
                            FloppyDisk fd;
                            open_image(pth);
                            if (floppy_read(pth, fd) && m.fdc.has_disk()) {
                                status = "Disk " + (fd.id.empty() ? std::string() : "\"" + fd.id + "\" ") + "in the drive (" + fd.file + "): press LOAD to load from it";
                                status_t = SDL_GetTicks();
                            }
                            floppy_open = false; apply_layout();
                            break;
                        }
                        case FloppyPage::CHOOSE_FOLDER: want_floppy_folder = true; break;
                        case FloppyPage::EJECT:
                            if (!lk.owns_lock()) lk.lock();
                            save_disk(); m.eject_disk(); status = "Disk ejected"; status_t = SDL_GetTicks();
                            break;
                        case FloppyPage::CLOSE: floppy_open = false; apply_layout(); break;
                        default: break;
                        }
                    } else if (e.type == SDL_MOUSEWHEEL) fpage.wheel(wheel_y(e.wheel));
                    if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP ||
                        e.type == SDL_MOUSEWHEEL || e.type == SDL_MOUSEMOTION || e.type == SDL_TEXTINPUT) continue;
                }
                // ---- SCSI windows (progress of a new drive, drives list): they take the input
                if (job.open || phys.open) {
                    if (e.type == SDL_KEYDOWN) {
                        SDL_Keycode kc = e.key.keysym.sym;
                        if (job.open) {
                            if (job.state == 1) { if (kc == SDLK_ESCAPE) job.cancel = true; }
                            else if (job.finished && (kc == SDLK_ESCAPE || kc == SDLK_RETURN || kc == SDLK_KP_ENTER || kc == SDLK_SPACE)) job.open = false;
                        } else if (kc == SDLK_ESCAPE) phys.open = false;
                        else if (kc == SDLK_F5) phys_rescan();
                    } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                        const int x = e.button.x, y = e.button.y;
                        if (job.open) {
                            if (inside(btn_job, x, y)) { if (job.state == 1) job.cancel = true; else if (job.finished) job.open = false; }
                        } else if (inside(btn_pclose, x, y)) phys.open = false;
                        else if (inside(btn_rescan, x, y)) phys_rescan();
                        else {
                            if (!lk.owns_lock()) lk.lock();
                            for (int i = 0; i < 8; i++)
                                if (i != 3 && m.scsi.dev[i] && inside(bus_btn(i), x, y)) {
                                    phys.msg = "ID " + std::to_string(i) + " unmounted: " + m.scsi.dev[i]->path; phys.msg_err = false;
                                    m.scsi.dev[i].reset();
                                }
                            std::vector<RawDisk::Info> l;
                            { std::lock_guard<std::mutex> g(phys.mx); l = phys.list; }
                            for (int j = 0; !phys.busy && j < PROWS && phys_top + j < (int)l.size(); j++) {
                                const RawDisk::Info &in = l[phys_top + j];
                                if (!in.ensoniq || !inside(phys_btn(j), x, y)) continue;
                                bool there = false;
                                for (auto &d : m.scsi.dev) if (d && d->path == in.path) there = true;
                                if (there) break;
                                const int id = 4;            // (a physical drive always goes on SCSI ID 4, as dropped .iso images)
                                const std::string before = m.scsi.dev[id] ? m.scsi.dev[id]->path : std::string();
                                if (m.scsi.attach(id, in.path, in.cd ? ScsiDevice::CD : ScsiDevice::HD)) {
                                    phys.msg = in.name + " mounted on SCSI ID " + std::to_string(id) + (before.empty() ? "" : " (in place of " + before + ")") + " (read-only). Reset the EPS (File > Reset) to see it";
                                    phys.msg_err = false;
                                } else { phys.msg = "Cannot mount " + in.name + ": " + m.scsi.attach_error; phys.msg_err = true; }
                                break;
                            }
                        }
                    } else if (e.type == SDL_MOUSEWHEEL && phys.open && !job.open) {
                        int n; { std::lock_guard<std::mutex> g(phys.mx); n = (int)phys.list.size(); }
                        phys_top = std::clamp(phys_top - e.wheel.y, 0, std::max(0, n - PROWS));
                    }
                    continue;
                }
                // ---- options page
                if (opts_open) {
                    auto do_apply = [&]() { if (lk.owns_lock()) lk.unlock(); apply_options(); };
                    if (e.type == SDL_KEYDOWN) {
                        SDL_Keycode kc = e.key.keysym.sym;
                        if (drop_row >= 0) {                     // list open
                            int n = (int)rows[drop_row].items.size();
                            if (kc == SDLK_ESCAPE) drop_row = -1;
                            else if (kc == SDLK_UP) { drop_hover = std::max(0, drop_hover - 1); drop_scroll_to(drop_hover); }
                            else if (kc == SDLK_DOWN) { drop_hover = std::min(n - 1, drop_hover + 1); drop_scroll_to(drop_hover); }
                            else if (kc == SDLK_PAGEUP) { drop_hover = std::max(0, drop_hover - DROP_MAX); drop_scroll_to(drop_hover); }
                            else if (kc == SDLK_PAGEDOWN) { drop_hover = std::min(n - 1, drop_hover + DROP_MAX); drop_scroll_to(drop_hover); }
                            else if (kc == SDLK_RETURN || kc == SDLK_KP_ENTER || kc == SDLK_SPACE) {
                                if (drop_hover >= 0) { rows[drop_row].sel = drop_hover; row_changed(drop_row); }
                                drop_row = -1;
                            }
                        } else {
                            if (kc == SDLK_ESCAPE || kc == SDLK_F10) opts_open = false;
                            else if (oex_mode && kc == SDLK_UP) opt_cur = O_AUX1 + (opt_cur - O_AUX1 + 2) % 3;
                            else if (oex_mode && (kc == SDLK_DOWN || kc == SDLK_TAB)) opt_cur = O_AUX1 + (opt_cur - O_AUX1 + 1) % 3;
                            else if (kc == SDLK_UP) opt_cur = ORDER[(order_pos(opt_cur) + N_ORDER - 1) % N_ORDER];
                            else if (kc == SDLK_DOWN || kc == SDLK_TAB) opt_cur = ORDER[(order_pos(opt_cur) + 1) % N_ORDER];
                            else if (kc == SDLK_LEFT) change(opt_cur, -1);
                            else if (kc == SDLK_RIGHT) change(opt_cur, +1);
                            else if (kc == SDLK_RETURN || kc == SDLK_KP_ENTER || kc == SDLK_SPACE) open_drop(opt_cur);
                            else if (kc == SDLK_a) do_apply();
                        }
                    } else if (e.type == SDL_MOUSEMOTION && drop_row >= 0) {
                        SDL_Rect d = drop_rect();
                        int x = e.motion.x, y = e.motion.y;
                        if (inside(d, x, y)) drop_hover = std::min((int)rows[drop_row].items.size() - 1, drop_top + (y - d.y - 3) / DROP_H);
                    } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                        int x = e.button.x, y = e.button.y;
                        if (drop_row >= 0) {
                            SDL_Rect d = drop_rect();
                            if (inside(d, x, y)) {
                                int i = drop_top + (y - d.y - 3) / DROP_H;
                                if (i >= 0 && i < (int)rows[drop_row].items.size()) { rows[drop_row].sel = i; row_changed(drop_row); }
                                drop_row = -1;
                                continue;
                            }
                            int was = drop_row; drop_row = -1;
                            if (inside(field_rect(was), x, y)) continue;       // a second click closes it
                        }
                        if (oex_mode) {           // OEX page: a field, or outside the box = close
                            SDL_Rect box{ XX, XY, XW, XH };
                            if (!inside(box, x, y)) { opts_open = false; continue; }
                            for (int row = O_AUX1; row <= O_AUX3; row++)
                                if (inside(field_rect(row), x, y)) { opt_cur = row; open_drop(row); break; }
                            continue;
                        }
                        if (inside(btn_apply, x, y)) do_apply();
                        else if (inside(btn_close, x, y)) opts_open = false;
                        else for (int row = 0; row < O_N; row++) {
                            SDL_Rect f = field_rect(row);
                            SDL_Rect hit{ f.x - LABEL_W, f.y - 3, f.w + LABEL_W, f.h + 6 };
                            if (inside(hit, x, y)) { opt_cur = row; if (inside(f, x, y)) open_drop(row); break; }
                        }
                    } else if (e.type == SDL_MOUSEWHEEL && drop_row >= 0) {
                        int n = (int)rows[drop_row].items.size();
                        drop_top = std::clamp(drop_top - e.wheel.y, 0, std::max(0, n - DROP_MAX));
                    }
                    continue;
                }
                if (!lk.owns_lock()) lk.lock();
                switch (e.type) {
#if !defined(_WIN32) && !defined(__APPLE__)
                case SDL_WINDOWEVENT:   // no native aspect lock here: correct the height after a resize
                    if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED
                        && !(SDL_GetWindowFlags(win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP))) {
                        int ww = e.window.data1, wh = e.window.data2, want = (int)((float)ww * (H_cur + NativeMenu::BAR_H) / W + 0.5f);
                        if (std::abs(want - wh) > 2) SDL_SetWindowSize(win, ww, want);
                    }
                    break;
#endif
                case SDL_DROPBEGIN: drop_files.clear(); break;
                case SDL_DROPFILE: {
                    std::string p = e.drop.file; SDL_free(e.drop.file);
                    if (efe::is_single_file(p)) drop_files.push_back(p);   // collected until the drop is complete
                    else open_image(p);
                    break;
                }
                case SDL_DROPCOMPLETE:
                    if (!drop_files.empty()) { insert_files(drop_files); drop_files.clear(); }
                    break;
                case SDL_MOUSEBUTTONDOWN: {
                    int x = e.button.x, y = e.button.y;
                    {
                        int bi = rack.button_at(x, y);
                        if (bi == 3) {               // RECORD latches: one click holds it down, the next releases it
                            rec_latched = !rec_latched; btn(3, rec_latched); break;
                        }
                        // right click on an arrow = both arrows at once: the OS jumps to the middle of
                        // the range (0 for -99..+99, 50 for 0..99), as when both are pressed on the unit
                        if ((bi == 10 || bi == 11) && e.button.button != SDL_BUTTON_LEFT) {
                            arrows_both = true; btn(10, true); btn(11, true); break;
                        }
                        if (bi >= 0) { held_button = bi; btn(bi, true); break; }
                        RackUI::Area a = rack.area_at(x, y);
                        if (a == RackUI::POWER) { power_held = true; power_down_t = SDL_GetTicks(); break; }
                        if (a == RackUI::EJECT) {
                            if (m.fdc.has_disk()) { save_disk(); m.eject_disk(); status = "Disk ejected"; }
                            else status = "The drive is empty: drop a disk image (.img, .ede, .eda, .hfe) or an instrument (.efe) on the window";
                            status_t = SDL_GetTicks(); break;
                        }
                        if (a == RackUI::DRIVE) {
                            status = m.fdc.has_disk() ? "Disk in the drive: " + m.fdc.path + "  (eject button or Ctrl+E)"
                                                      : "The drive is empty: drop a disk image on the window";
                            status_t = SDL_GetTicks(); break;
                        }
                    }
                    for (size_t ci = 0; ci < controls.size() && held_button < 0; ci++) {
                        Ctl &c = controls[ci];
                        if (!c.on_rack && H_cur != H) continue;          // keyboard strip hidden
                        if (ctl_hit(c, x, y)) {
                            held_ctl = (int)ci; ctl_from_mouse(c, x, y); if (c.on_rack) m.analog[c.ch] = ctl_raw(c); wheel_midi(c); ctl_in_hand = true; ctl_touch_t = SDL_GetTicks();
                        }
                    }
                    if (held_button < 0 && held_ctl < 0 && H_cur == H) {
                        int k = key_at(x, y);
                        if (k >= 0) {
                            SDL_Rect r = key_rect(k);
                            int v = 30 + 97 * (y - r.y) / (r.h > 0 ? r.h : 1);   // lower on the key = louder
                            held_key = k; press_key(k, true, v > 127 ? 127 : v);
                        }
                    }
                    break;
                }
                case SDL_MOUSEBUTTONUP:
                    if (power_held) {
                        power_held = false;
                        if (SDL_GetTicks() - power_down_t >= 700) { save_disk(); m.reset(); status = "Reset (Power)"; }
                        else status = "Hold Power down for about 1 s to restart";
                        status_t = SDL_GetTicks();
                    }
                    if (held_ctl >= 0) {
                        Ctl &c = controls[held_ctl];
                        if (c.spring) { c.val = 0.5; if (c.on_rack) m.analog[c.ch] = ctl_raw(c); wheel_midi(c); }
                        held_ctl = -1; ctl_in_hand = false; ctl_touch_t = SDL_GetTicks();
                    }
                    if (arrows_both) { btn(11, false); btn(10, false); arrows_both = false; }
                    if (held_button >= 0) { btn(held_button, false); held_button = -1; }
                    if (held_key >= 0) { press_key(held_key, false, 64); held_key = -1; }
                    break;
                case SDL_MOUSEMOTION:
                    if (held_ctl >= 0) { Ctl &c = controls[held_ctl]; ctl_from_mouse(c, e.motion.x, e.motion.y); if (c.on_rack) m.analog[c.ch] = ctl_raw(c); wheel_midi(c); ctl_touch_t = SDL_GetTicks(); }
                    if (held_key >= 0 && (e.motion.state & SDL_BUTTON_LMASK)) {
                        int k = key_at(e.motion.x, e.motion.y);
                        if (k >= 0 && k != held_key) { press_key(held_key, false, 64); held_key = k; press_key(k, true, velocity); }
                    }
                    break;
                case SDL_MOUSEWHEEL: {   // wheel = data entry (up/down arrows)
                    int idx = e.wheel.y > 0 ? 10 : 11;
                    btn(idx, true); btn(idx, false);
                    ctl_touch_t = SDL_GetTicks();
                    break;
                }
                case SDL_KEYDOWN: case SDL_KEYUP: {
                    bool down = e.type == SDL_KEYDOWN;
                    if (e.key.repeat) break;
                    SDL_Keycode kc = e.key.keysym.sym;
                    int sc = e.key.keysym.scancode & 511;
                    if (down && kc == SDLK_F10) { want_options = true; break; }
                    if (down && kc == SDLK_F9) { toggle_keyboard(); break; }
                    if (!down) {                 // a released key lets go of the button it pressed
                        if (held_kbd_button[sc] >= 0) { btn(held_kbd_button[sc], false); held_kbd_button[sc] = -1; }
                        break;
                    }
                    {   // Ctrl+Space (or Shift+Space) = STOP/CONT, Ctrl+E = EFFECT (SELECT / BYPASS)
                        const bool ctrl = (e.key.keysym.mod & KMOD_CTRL) != 0, shift = (e.key.keysym.mod & KMOD_SHIFT) != 0;
                        int cb = -1;
                        if (kc == SDLK_SPACE && (ctrl || shift)) cb = 23;
                        else if (ctrl && !shift && kc == SDLK_e) cb = 7;
                        if (cb >= 0) { held_kbd_button[sc] = cb; btn(cb, true); break; }
                    }
                    if (down && (e.key.keysym.mod & KMOD_CTRL)) {
                        if (kc >= SDLK_1 && kc <= SDLK_8) { state_slot((int)(kc - SDLK_1), (e.key.keysym.mod & KMOD_SHIFT) != 0); break; }
                        if (kc == SDLK_o) want_options = true;
                        if (kc == SDLK_d) { if (e.key.keysym.mod & KMOD_SHIFT) want_scsi_lib = true; else want_floppy = true; }   // the Floppy page / SCSI > Drive Library
                        if (kc == SDLK_x && (e.key.keysym.mod & KMOD_SHIFT)) want_oex = true;   // the OEX page
                        if (kc == SDLK_w) { if (e.key.keysym.mod & KMOD_SHIFT) want_export = true; else want_record = true; }   // (Ctrl+Shift+W: Export Samples to WAV)
                        if (kc == SDLK_c && (e.key.keysym.mod & KMOD_SHIFT)) {   // Ctrl+Shift+C: the next display colour (as View > Colour)
                            cfg.colour = (cfg.colour + 1) % N_DISPLAY_COLOURS; edit.colour = cfg.colour; cfg.save();
                            apply_colour(); nmenu.set_display(false, cfg.colour);
                            status = std::string("Display colour: ") + display_colour(cfg.colour).name; status_t = SDL_GetTicks();
                        }
                        if (kc == SDLK_e) { save_disk(); m.eject_disk(); status = "Disk ejected"; status_t = SDL_GetTicks(); }   // (Ctrl+Shift+E)
                        if (kc == SDLK_s) save_disk();
                        if (kc == SDLK_f) { m.fx_enabled = !m.fx_enabled; status = m.fx_enabled ? "Effects on" : "Effects off (dry sound)"; status_t = SDL_GetTicks(); }
                        if (kc == SDLK_r) { m.reset(); status = "Reset"; status_t = SDL_GetTicks(); }
                        if (kc == SDLK_i) {
                            if (!aio.has_input()) status = "No audio input: choose one in View > Options";
                            else { input_on = !input_on; status = input_on ? "Audio input on" : "Audio input off"; }
                            status_t = SDL_GetTicks();
                        }
                        if (kc == SDLK_p) {
                            if (wav_in.empty()) status = "No --input-wav given";
                            else { wav_pos = 0; wav_playing = true; status = "Playing " + input_wav_path + " into the input"; }
                            status_t = SDL_GetTicks();
                        }
                        break;
                    }
                    int b = shortcut(kc);
                    if (b >= 0) { held_kbd_button[sc] = b; btn(b, true); break; }
                    break;
                }
                }
            }
            if (!lk.owns_lock()) lk.lock();
            // test hooks (emulated time)
            double emu_t = m.cycles() / m.cpu_clock;
            if (export_at >= 0 && emu_t >= export_at) { export_at = -1; want_export_t = true; }
            if (input_wav_at >= 0 && emu_t >= input_wav_at && !wav_in.empty()) { wav_pos = 0; wav_playing = true; input_wav_at = -1; }
            for (auto &ti : timed_inserts) if (ti.first >= 0 && emu_t >= ti.first) { ti.first = -1; open_image(ti.second); }
            for (auto &ab : auto_buttons) {
                if (ab.first >= 0 && emu_t >= ab.first) {
                    if (ab.second == 1000) want_options = true;
                    else if (ab.second == 1003) { opt_cur = O_RATE; open_drop(opt_cur); }      // test: open a list
                    else if (ab.second == 1004) { lk.unlock(); open_drop(O_NEWMAKE); lk.lock(); }   // test: create a drive
                    else if (ab.second == 1002) want_kb_toggle = true;                       // test: keyboard strip
                    else if (ab.second == 1001) want_apply = true;                          // test: apply options
                    else if (ab.second >= 4000 && ab.second < 4208) {                       // test: save (40xx) / load (41xx) state slot xx
                        state_slot(ab.second % 100, ab.second < 4100); ab.first = -1e30; continue;
                    }
                    else if (ab.second >= 2000) press_key(ab.second - 2000, true, 100);   // test: key on
                    else btn(ab.second, true);
                    ab.first = -(emu_t + 0.1);
                }
                else if (ab.first < -0.5 && emu_t >= -ab.first + (ab.second >= 2000 ? 0.9 : 0)) {
                    if (ab.second >= 2000) press_key(ab.second - 2000, false, 64);
                    else if (ab.second != 1000 && ab.second != 1002) btn(ab.second, false);
                    ab.first = -0.25;
                }
            }
            if (!startup_efe.empty() && emu_t >= 5.0) { insert_files({ startup_efe }); startup_efe.clear(); }
            if (quit_at >= 0 && emu_t >= quit_at) quit = true;
            pv = m.panel;
            fdc_dirty = m.fdc.dirty; has_disk = m.fdc.has_disk(); scsi_fitted = m.scsi_fitted; disk_path = m.fdc.path;
            for (int i = 0; i < 8; i++) bus_paths[i] = m.scsi.dev[i] ? m.scsi.dev[i]->path : std::string();
            drive_busy = m.fdc.motor_on(); scsi_act = m.scsi.activity.load(std::memory_order_relaxed);
            scsi_wr = m.scsi.writes.load(std::memory_order_relaxed);
            m.in_peak = 0;
            scsi_sum = scsi_fitted ? m.scsi.summary() : std::string("off");
            if (m.flash.dirty) {
                if (m.flash.changes != flash_seen) { flash_seen = m.flash.changes; flash_t = SDL_GetTicks(); }
                else if (SDL_GetTicks() - flash_t > 1500) { flash_out = m.flash.mem; m.flash.dirty = false; }
            }
            // WAV recording: what happened, or what it is doing, stays in the status line
            if (!rec.event.empty()) { status = rec.event; rec.event.clear(); status_t = SDL_GetTicks(); }
            else if (rec.active()) { status = rec.status(); status_t = SDL_GetTicks(); }
            if (shot_at >= 0 && emu_t >= shot_at) shot_at = -2;      // take it after drawing
            if (open_opts_at_start) { open_opts_at_start = false; open_options(); apply_layout(); }
            if (open_oex_at_start) { open_oex_at_start = false; open_oex(); apply_layout(); }
            if (open_scsi_at_start) { open_scsi_at_start = false; phys.open = true; phys_rescan(); apply_layout(); }
            if (!open_scsi_lib_at_start.empty()) { spage.set_folder(open_scsi_lib_at_start); open_scsi_lib_at_start.clear(); scsi_open = true; apply_layout(); }
            if (!open_floppy_at_start.empty()) { fpage.set_folder(open_floppy_at_start); open_floppy_at_start.clear(); floppy_open = true; apply_layout(); }
            if (create_at_start) { create_drive((unsigned)create_at_start); create_at_start = 0; }
        }
        if (!flash_out.empty()) {              // (the copy is written with the machine unlocked)
            if (!FlashBank::write_file(flash_path, flash_out)) { status = "Cannot write " + flash_path; status_t = SDL_GetTicks(); }
            flash_out.clear();
        }
        if (want_options) { open_options(); oex_mode = false; }   // enumerates devices: done with the machine unlocked
        if (want_oex) open_oex();
        if (want_floppy_folder) {              // Floppy > Choose Disks Folder
            std::string d = nmenu.choose_folder_dialog("Folder with your floppy disk images (.img, .ede, .eda, .hfe)");
            if (!d.empty()) { cfg.floppy_dir = d; cfg.save(); fpage.set_folder(d); want_floppy = true; }
        }
        if (want_scsi_lib_folder) {            // SCSI > Choose Library Folder
            std::string d = nmenu.choose_folder_dialog("Folder with your SCSI drive images (hard disks, CD-ROMs, Zip, Jaz, SyQuest, MO)");
            if (!d.empty()) { cfg.scsi_library = d; cfg.save(); spage.set_folder(d); want_scsi_lib = true; }
        }
        if (want_scsi_lib) {                   // SCSI > Drive Library
            const std::string d = cfg.scsi_library.empty() ? scsi_dir_of(cfg) : cfg.scsi_library;
            if (spage.folder() != d) spage.set_folder(d);
            if (opts_open) opts_open = false;
            phys.open = false; floppy_open = false;
            scsi_open = true; apply_layout();
        }
        if (want_floppy) {                     // Floppy > Disk Library
            if (fpage.folder() != cfg.floppy_dir) fpage.set_folder(cfg.floppy_dir);
            if (opts_open) opts_open = false;
            phys.open = false; scsi_open = false;
            floppy_open = true; apply_layout();
        }
        if (want_scsi_folder) {                // SCSI > Choose Drives Folder (the dialog runs with the machine unlocked)
            std::string d = nmenu.choose_folder_dialog("SCSI drive images folder (HD0.img, CD5.iso ...)");
            if (!d.empty()) {
                std::lock_guard<std::mutex> g(mmx);
                cfg.scsi_dir = d; edit.scsi_dir = d; cfg.save();
                for (auto &dv : m.scsi.dev) dv.reset();
                m.scsi.attach_dir(d);
                status = "SCSI drives folder: " + d + "  (" + m.scsi.summary() + ")  -  reset the EPS to scan the drives";
                status_t = SDL_GetTicks();
                if (opts_open) build_rows();
            }
        }
        if (want_open) {                       // the file dialog runs with the machine unlocked
            std::string p = nmenu.open_disk_dialog();
            if (!p.empty()) { std::lock_guard<std::mutex> g(mmx); open_image(p); }
        }
        if (want_record) {                     // File > Record Song to WAV: arm, or stop / cancel
            bool was_active;
            { std::lock_guard<std::mutex> g(mmx); was_active = rec.active(); if (was_active) rec.stop(); }
            if (!was_active) {
                std::string d = nmenu.choose_folder_dialog("Folder for the WAV file (it gets the name of the song / sequence)");
                if (!d.empty()) { std::lock_guard<std::mutex> g(mmx); rec.arm(d); }
            }
        }
        if (want_export_t) { want_export = true; want_export_t = false; }
        if (want_export) {                     // File > Export Samples to WAV
            std::string d = export_dir.empty() ? nmenu.choose_folder_dialog("Folder for the WAV files (a folder is made for each instrument)") : export_dir;
            export_dir.clear();
            if (!d.empty()) {
                std::vector<uint8_t> snap;     // the wave RAM (instruments and samples), as big-endian words
                std::vector<uint8_t> os_ram;   // (the OS's table of the instruments in use)
                {
                    std::lock_guard<std::mutex> g(mmx);
                    os_ram = m.ram;
                    snap.resize(m.wave.size() * 2);
                    for (size_t i = 0; i < m.wave.size(); i++) { snap[2 * i] = (uint8_t)(m.wave[i] >> 8); snap[2 * i + 1] = (uint8_t)m.wave[i]; }
                }
                sample_export::Live live; live.os = &os_ram; live.base = 0x600000;   // (the wave RAM's CPU address)
                auto res = sample_export::export_wavs(snap, d, live);
                if (!res.error.empty() && !res.samples) status = res.error;
                else status = "Exported " + std::to_string(res.samples) + " samples from " + std::to_string(res.instruments) +
                              (res.instruments == 1 ? " instrument" : " instruments") + (res.error.empty() ? "" : " (" + res.error + ")");
                status_t = SDL_GetTicks();
            }
        }
        if (want_kb_toggle) toggle_keyboard();
        apply_layout();                        // the keyboard strip comes back while the options are open
        if (want_apply && opts_open) apply_options();
        if (oex_apply) { oex_apply = false; if (opts_open && oex_mode) apply_options(); }

        // ------------------------------------------------------------ draw
        uint32_t t = SDL_GetTicks();
        bool blink_on = (t / 250) & 1;
        // Nothing to draw when nothing has changed: the display, LEDs, sliders, keys, status line and
        // the mouse are the same as in the last frame (with the options or a drive page open, and at
        // least every two seconds, it is drawn anyway). The window keeps its picture meanwhile.
        {
            static uint64_t last_key = 0;
            static uint32_t last_draw = 0;
            uint64_t k = 1469598103934665603ull;
            auto mix = [&](uint64_t v) { k = (k ^ v) * 1099511628211ull; };
            bool blinks = false;           // (LEDs, annunciators or characters that blink)
            for (int i = 0; i < 16; i++) blinks |= pv.ind[i] % 3 == 2 || pv.ind2[i] % 3 == 2 || pv.ind3[i] % 3 == 2;
            for (int i = 0; i < Panel::COLS; i++) blinks |= (pv.attr[i] & 4) != 0;
            if (blinks) mix(t / 250);
            mix(pv.updates); mix((uint64_t)(held_button + 1)); mix((uint64_t)(held_key + 1));
            mix(has_disk); mix(drive_busy); mix(power_held); mix(fdc_dirty); mix(scsi_act); mix(scsi_wr);
            {   // (the SCSI LED blinks for a moment after each access)
                static uint32_t seen = 0, seen_t = 0;
                if (scsi_act != seen) { seen = scsi_act; seen_t = t; }
                if (t - seen_t < 400) mix(t / 25);
            }
            for (const Ctl &c : controls) mix((uint64_t)(c.val * 1e6));
            for (int i = 0; i < KEYS; i++) mix(midi_view.note[i].load());
            mix(midi_view.bend.load()); mix(midi_view.mod.load());
            mix(std::hash<std::string>()(status)); mix(status_t);
            if (t - status_t < 12000) mix((t - status_t) / 100);
            int mx, my; const uint32_t mb = SDL_GetMouseState(&mx, &my); mix((uint64_t)mx << 32 | (uint32_t)my); mix(mb);
            mix(rec.active()); mix((uint64_t)H_cur);
            const bool must = had_events || opts_open || phys.open || job.open || scsi_open || floppy_open || shot_at == -2 || t - last_draw > 2000;
            if (!must && k == last_key) { SDL_Delay(15); continue; }
            last_key = k; last_draw = t;
        }
        // the whole window first: with a window of other proportions (maximized, full screen) the
        // bars beside the panel would otherwise show old frames
        SDL_SetRenderDrawColor(R, 0x0c, 0x0d, 0x0e, 255);
        SDL_RenderClear(R);
        if (NativeMenu::BAR_H) {               // the panel goes under the menu bar
            SDL_Rect vp; SDL_RenderGetViewport(R, &vp);
            vp.y += NativeMenu::BAR_H; vp.h = H_cur;
            SDL_RenderSetViewport(R, &vp);
        }
        fill(0, 0, W, H_cur, 0x0c0d0e);
        {
            bool held_any[64] = {};
            if (held_button >= 0) held_any[held_button & 63] = true;
            if (arrows_both) held_any[10] = held_any[11] = true;
            if (rec_latched) held_any[3] = true;
            for (int s2 = 0; s2 < 512; s2++) if (held_kbd_button[s2] >= 0 && held_kbd_button[s2] < 64) held_any[held_kbd_button[s2]] = true;
            RackState rs;
            rs.panel = &pv; rs.ticks = t; rs.held = held_any;
            for (auto &c : controls) {
                if (c.ch == Eps16::AN_VOLUME) rs.volume = (float)c.val;
                if (c.ch == Eps16::AN_DATA) rs.data = (float)c.val;
            }
            rs.disk = has_disk; rs.drive_busy = drive_busy; rs.scsi_activity = scsi_act; rs.scsi_writes = scsi_wr;
            rs.power_held = power_held;
            rack.set_pixel_scale(hq_pixel_scale(R));      // (copies of the legends at the window's pixel size)
            rack.draw(rs, vfd);
            faceplate.draw(R, SDL_Rect{ 0, 0, W, STRIP_Y });
        }
        (void)blink_on;

        if (H_cur == H) {
            // controller strip, drawn like the keyboard models: dark case, the wheels on the left,
            // the keys under a rail; what comes in by MIDI moves the keys and wheels too
            uint16_t mnote[KEYS];
            for (int k = 0; k < KEYS; k++) mnote[k] = midi_view.note[k].load();
            {
                static uint32_t seen_seq[2] = { 0, 0 };
                const uint32_t sq[2] = { midi_view.bend_seq.load(), midi_view.mod_seq.load() };
                for (int w = 0; w < 2; w++) if (sq[w] != seen_seq[w]) { seen_seq[w] = sq[w]; wheel_from_midi[w] = true; }
            }
            fill(0, STRIP_Y, W, STATUS_Y - STRIP_Y, 0x141517);
            grad(0, STRIP_Y, W, 10, 0x26272a, 0x141517);
            fill(0, STRIP_Y, W, 1, 0x34353a);

            // wheels: a dark rubber cylinder in a slot, with grooves that roll with the value
            for (size_t ci = 0; ci < controls.size(); ci++) {
                Ctl &c = controls[ci];
                if (c.on_rack) continue;
                const int w = c.ch == Eps16::AN_PITCH ? 0 : 1;
                if ((int)ci == held_ctl) wheel_from_midi[w] = false;
                double val = c.val;
                if (wheel_from_midi[w]) val = w == 0 ? midi_view.bend.load() / 16383.0 : midi_view.mod.load() / 127.0;
                const float cx = c.x, cy = c.y, cw = c.w, ch = c.h;
                fill((int)cx - 4, (int)cy - 7, (int)cw + 8, (int)ch + 14, 0x050506);   // the slot
                grad(cx - 4, cy - 7, cw + 8, 4, 0xa0000000, 0x00000000);
                fill((int)cx - 4, (int)(cy + ch + 6), (int)cw + 8, 1, 0x2c2d30);        // lit lower lip
                // the cylinder: brightest where it faces up, darker towards both ends
                const int N = 22;
                for (int i = 0; i < N; i++) {
                    double a0 = -M_PI / 2 + M_PI * i / N, a1 = -M_PI / 2 + M_PI * (i + 1) / N;
                    float y0 = cy + ch / 2 + (float)(ch / 2 * sin(a0)), y1 = cy + ch / 2 + (float)(ch / 2 * sin(a1));
                    auto shade = [](double a) {
                        double l = 0.18 + 0.82 * cos(a - 0.25);
                        if (l < 0.1) l = 0.1;
                        int g = (int)(10 + 50 * l);
                        return (uint32_t)((g << 16) | (g << 8) | (g + 2));
                    };
                    grad(cx, y0, cw, y1 - y0 + 0.5f, shade(a0), shade(a1));
                }
                // rounded edges of the wheel (it is narrower than its slot)
                grad(cx, cy, 4, ch, 0x90000000, 0x00000000, true);
                grad(cx + cw - 4, cy, 4, ch, 0x00000000, 0x90000000, true);
                // the dent pressed into the rim: it marks where the wheel is (about 100 degrees of
                // travel; centred at rest for the pitch wheel, low for the mod wheel at 0)
                const double turn = (val - 0.5) * 1.75, da = 0.13;
                const double a = -turn;
                auto ry = [&](double t) { return cy + ch / 2 + (float)(ch / 2 * sin(t)); };
                if (a - da > -M_PI / 2 && a + da < M_PI / 2) {
                    const float y0 = ry(a - da), ym = ry(a), y1 = ry(a + da);
                    const float x0 = cx + 2, xw = cw - 4;
                    grad(x0, y0, xw, ym - y0, 0x050506, 0x18181a);               // upper wall, in shadow
                    grad(x0, ym, xw, y1 - ym, 0x1c1c1e, 0x4a4a4e);               // lower wall, catching the light
                    fill((int)x0, (int)y1, (int)xw, 1, 0x6a6a6f);                // its lit edge
                    grad(x0, y0, 2, y1 - y0, 0x80000000, 0x00000000, true);
                    grad(x0 + xw - 2, y0, 2, y1 - y0, 0x00000000, 0x80000000, true);
                }
                // legend, in the panel's lettering
                ui.draw(UiText::SMALL, c.label, cx + cw / 2, cy + ch + 10, 0xd2d3d5, 0, 1);
            }

            // keys: ivory white keys with a front lip, glossy black keys with a sloped front
            fill(KB_X - 4, KB_Y, KB_W + 8, KB_H + 4, 0x0b0b0c);             // between and under the keys
            const int LIP = 9;
            {   // (the keys are laid out on the screen's pixels: see key_rectf)
                SDL_Rect vp; SDL_RenderGetViewport(R, &vp);
                float sx, sy; SDL_RenderGetScale(R, &sx, &sy);
                kb_sx = sx; kb_vx = (float)vp.x;
            }
            const float px1 = 1.0f / (kb_sx > 0 ? kb_sx : 1.0f);              // one screen pixel
            for (int k = 0; k < KEYS; k++) {
                if (is_black(k)) continue;
                SDL_FRect r = key_rectf(k);
                const bool dn = kb_down[k] || mnote[k];
                const float x = r.x, y = r.y, w = r.w, h = r.h;
                if (!dn) {
                    grad(x, y, w, h - LIP, 0xd8d4c8, 0xf1eee5);
                    fillf(x, y + h - LIP, w, 1, 0xfbf9f3);                        // edge of the top
                    grad(x, y + h - LIP + 1, w, LIP - 1, 0xe0ddd2, 0xa9a598);     // front face
                    fillf(x, y, px1, h - LIP, 0xf7f5ee);
                    fillf(x + w - px1, y, px1, h - LIP, 0xc2beb2);
                } else {
                    // pushed down: the top tilts away from the light and less of the front shows
                    grad(x, y, w, h - 4, 0xaaa699, 0xc9c5b9);
                    fillf(x, y + h - 4, w, 1, 0xdedbd1);
                    grad(x, y + h - 3, w, 3, 0xbab6aa, 0x8f8b80);
                    grad(x, y, 3, h - 4, 0x60000000, 0x00000000, true);
                    grad(x + w - 3, y, 3, h - 4, 0x00000000, 0x60000000, true);
                }
                if (k % 12 == 0) {
                    char n[8]; snprintf(n, sizeof n, "C%d", k / 12 + 2);
                    ui.draw(UiText::SMALL, n, x + w / 2, y + h - LIP - 17, dn ? 0x8e8a80 : 0xb3afa4, 0, 1);
                }
            }
            for (int k = 0; k < KEYS; k++) {
                if (!is_black(k)) continue;
                SDL_FRect r = key_rectf(k);
                const bool dn = kb_down[k] || mnote[k];
                const float x = r.x, y = r.y, w = r.w, h = r.h;
                if (!dn) grad(x + 1, y + h, w - 1, 6, 0x60000000, 0x00000000);       // shadow on the white keys
                grad(x + w, y + 14, 3, h - 14, 0x38000000, 0x00000000, true);
                fillf(x, y, w, h, 0x050505);
                const float bev = dn ? 6 : 15;                                 // sloped front
                const float sx = x + 3, sw = w - 6, top_h = h - bev - 3;
                grad(x, y, 3, h - 2, 0x2b2b2d, 0x1d1d1f, false);                // left side, catching light
                grad(sx, y, sw, top_h, dn ? 0x222225 : 0x151516, dn ? 0x343438 : 0x1e1e20);
                fillf(sx + 1, y, px1, top_h, dn ? 0x38383b : 0x303033);         // gloss along the top
                grad(sx, y + top_h, sw, bev, dn ? 0x2c2c2f : 0x343437, 0x101011);
                fillf(sx, y + top_h, sw, 1, dn ? 0x48484c : 0x5a5a5f);
                fillf(x + 1, y + h - 2, w - 2, 2, 0x0e0e0f);
            }
            // the rail over the back of the keys, and its shadow
            grad(KB_X - 4, STRIP_Y + 6, KB_W + 8, KB_Y + 4 - (STRIP_Y + 6), 0x202124, 0x0c0c0d);
            fill(KB_X - 4, KB_Y + 4, KB_W + 8, 1, 0x2e2f33);
            grad(KB_X, KB_Y + 5, KB_W, 12, 0x90000000, 0x00000000);

        }

        // window title: the disk in the drive, "*" when it has unsaved changes
        {
            std::string tt = std::string("Ensoniq EPS-16 Plus");
            if (has_disk) { std::string fn = disk_path; size_t sl = fn.find_last_of("/\\"); if (sl != std::string::npos) fn = fn.substr(sl + 1); tt += "  -  " + fn + (fdc_dirty ? " *" : ""); }
            if (tt != shown_title) { SDL_SetWindowTitle(win, tt.c_str()); shown_title = tt; }
        }
        // transient messages (disk inserted, ejected...): a small box over the bottom of the window
        // (in the bold face, easier to read over the panel; long messages stay up longer)
        if (!status.empty() && t - status_t < std::max<Uint32>(3500, 70 * (Uint32)status.size())) {
            std::string msg = ui.fit(UiText::BOLD, status, W - 120.0f);
            float mw = ui.width(UiText::BOLD, msg) + 40;
            const int bh = (int)ui.line(UiText::BOLD) + 10;
            int bx = (int)((W - mw) / 2), by = H_cur - bh - 14;
            SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(R, 8, 9, 10, 225); SDL_Rect bxr{bx, by, (int)mw, bh}; SDL_RenderFillRect(R, &bxr);
            SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
            frame(bx, by, (int)mw, bh, 0x3a3b3f);
            ui.draw(UiText::BOLD, msg, bx + 20.0f, by + 5.0f, 0xf2f3f5);
        }

        // options page: same look as the faceplate (brushed dark metal, light grey legends, purple
        // rules, fields like the display window, light grey buttons with their legend above)
        if (opts_open) {
            // the rules and the field text follow the display colour (View > Colour)
            const DisplayColour &dcol = display_colour(cfg.colour);
            auto dimc = [](uint32_t c, float k) { uint32_t r = 0; for (int s = 0; s <= 16; s += 8) r |= (uint32_t)(((c >> s) & 255) * k + 0.5f) << s; return r; };
            const uint32_t LEG = 0xd2d3d5, LEG_DIM = 0x9a9ca0, PURPLE = dcol.accent, VFD = dcol.vfd,
                           VFD_DIM = dcol.vfd == 0x6ff5ea ? 0x3fa39b : dimc(dcol.vfd, 0.64f);
            auto vgrad = [&](int x, int y, int w, int h, uint32_t a, uint32_t b) {
                for (int i = 0; i < h; i++) {
                    float t = h > 1 ? (float)i / (h - 1) : 0;
                    auto ch = [&](int sh) { return (uint32_t)(((a >> sh) & 255) * (1 - t) + ((b >> sh) & 255) * t + 0.5f); };
                    fill(x, y + i, w, 1, (ch(16) << 16) | (ch(8) << 8) | ch(0));
                }
            };
            auto tri_down = [&](float cx, float cy, float sz, uint32_t c) {
                SDL_Color col{ (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255 };
                SDL_Vertex v[3] = { { { cx - sz, cy - sz * 0.5f }, col, {0, 0} }, { { cx + sz, cy - sz * 0.5f }, col, {0, 0} }, { { cx, cy + sz * 0.6f }, col, {0, 0} } };
                SDL_RenderGeometry(R, nullptr, v, 3, nullptr, 0);
            };
            SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(R, 0, 0, 0, 165); SDL_Rect all{0, 0, W, H_cur}; SDL_RenderFillRect(R, &all);
            SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
            if (oex_mode) {
            // ---- the OEX-6: black box, light grey legends, the signal diagram printed on it, and
            //      the AUX 1 / BUS 2 / BUS 3 outputs chosen under their legends
            const uint32_t INK = 0xc9cacc;
            auto line = [&](float x0, float y0, float x1, float y1) {     // a printed line (photo units), 1.5 px wide
                const float ax = oxp(x0), ay = oyp(y0), bx = oxp(x1), by = oyp(y1);
                float dx = bx - ax, dy = by - ay, len = std::sqrt(dx * dx + dy * dy);
                if (len < 0.01f) return;
                const float hw = 0.75f, nx = -dy / len * hw, ny = dx / len * hw, ex = dx / len * hw, ey = dy / len * hw;
                SDL_Color col{ (Uint8)(INK >> 16), (Uint8)(INK >> 8), (Uint8)INK, 255 };
                SDL_Vertex v[4] = { { { ax + nx - ex, ay + ny - ey }, col, {0, 0} }, { { bx + nx + ex, by + ny + ey }, col, {0, 0} },
                                    { { bx - nx + ex, by - ny + ey }, col, {0, 0} }, { { ax - nx - ex, ay - ny - ey }, col, {0, 0} } };
                const int idx[6] = { 0, 1, 2, 0, 2, 3 };
                SDL_RenderGeometry(R, nullptr, v, 4, idx, 6);
            };
            auto tri = [&](float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c) {
                SDL_Color col{ (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255 };
                SDL_Vertex v[3] = { { { oxp(x0), oyp(y0) }, col, {0, 0} }, { { oxp(x1), oyp(y1) }, col, {0, 0} }, { { oxp(x2), oyp(y2) }, col, {0, 0} } };
                SDL_RenderGeometry(R, nullptr, v, 3, nullptr, 0);
            };
            auto arrow_up = [&](float x, float y) { tri(x - 7, y + 14, x + 7, y + 14, x, y, INK); };
            auto rect = [&](float x0, float y0, float x1, float y1) { line(x0, y0, x1, y0); line(x0, y1, x1, y1); line(x0, y0, x0, y1); line(x1, y0, x1, y1); };
            auto dot = [&](float x, float y) { grad(oxp(x) - 2.5f, oyp(y) - 2.5f, 5, 5, INK, INK); };
            auto txt = [&](UiText::Face f, const char *t, float u, float v, int align = 1) { ui.draw(f, t, oxp(u), oyp(v), INK, 0, align); };
            fill(XX - 4, XY - 4, XW + 8, XH + 14, 0x040405);
            vgrad(XX, XY, XW, XH, 0x1b1c1f, 0x111214);
            for (int yy = XY + 2; yy < XY + XH; yy += 2) {        // fine grain of the paint
                uint32_t hsh = (uint32_t)yy * 2654435761u;
                if ((hsh >> 28) < 2) fill(XX, yy, XW, 1, 0x18191c);
            }
            fill(XX, XY, XW, 2, 0x3c3d41); fill(XX, XY, 1, XH, 0x2a2b2e); fill(XX + XW - 1, XY, 1, XH, 0x0c0c0d);
            vgrad(XX, XY + XH, XW, 9, 0x0e0e10, 0x040405);         // the front edge of the box
            // INPUT, and what feeds it: the main unit's outputs
            txt(UiText::SMALL, "Input", 242, 46);
            {
                std::string dev = edit.audio_out.empty() ? std::string("Default output device") : edit.audio_out;
                ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, dev, 330 * XS), oxp(242), oyp(92), 0x8e9094, 0, 1);
                int mp = edit.main_pair;
                std::string mains = "Main: outputs " + std::to_string(mp * 2 + 1) + "-" + std::to_string(mp * 2 + 2);
                ui.draw(UiText::SMALL, mains, oxp(242), oyp(92) + 14, 0x8e9094, 0, 1);
            }
            // AUX 1 / BUS 2 / BUS 3: Left / Right over a rule, the name under it, the output pair
            static const char *const XN[3] = { "Aux 1", "Bus 2", "Bus 3" };
            for (int a = 0; a < 3; a++) {
                const float cx = OEX_CX[a];
                txt(UiText::SMALL, "Left", cx - 67, 46);
                txt(UiText::SMALL, "Right", cx + 70, 46);
                line(cx - 95, 63, cx + 95, 63);
                txt(UiText::BODY, XN[a], cx, 70);
                const int row = O_AUX1 + a;
                SDL_Rect f = field_rect(row);
                const bool focus = opt_cur == row;
                fill(f.x - 2, f.y - 2, f.w + 4, f.h + 4, focus ? PURPLE : 0x2b2c2f);
                fill(f.x, f.y, f.w, f.h, 0x040506);
                const std::string &v = rows[row].items.empty() ? std::string() : rows[row].items[rows[row].sel];
                ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, v, f.w - 26.0f), f.x + 7.0f, f.y + 5.0f, VFD);
                tri_down(f.x + f.w - 11.0f, f.y + f.h / 2.0f, 5, VFD_DIM);
            }
            // the diagram: wavesample/track output -> VOL -> PAN -> one of AUX 1 / BUS 3 / BUS 2 / BUS 1;
            // AUX 1 and BUS 2/3 also go out of the OEX-6, BUS 1-3 through the FX processor to the main outputs
            const float B0 = 522, B1 = 1347, T0 = 268, T1 = 533;   // the frame
            line(B0, T0, B1, T0); line(B0, T1, B1, T1); line(B0, T0, B0, T1); line(B1, T0, B1, T1);
            txt(UiText::SMALL, "Wavesample / Track", 652, 276); txt(UiText::SMALL, "Output", 652, 296);
            // VOL triangle and PAN box
            line(534, 324, 534, 386); line(534, 324, 596, 355); line(534, 386, 596, 355);
            txt(UiText::SMALL, "Vol", 556, 346);
            line(596, 355, 615, 355); tri(615, 349, 615, 361, 626, 355, INK);
            rect(626, 334, 676, 376); txt(UiText::SMALL, "Pan", 651, 346);
            // round dots and arrows of the printed diagram
            auto disc = [&](float x, float y, float r, uint32_t c) {     // r in photo units
                SDL_Color col{ (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, 255 };
                const int N = 20; SDL_Vertex v[N * 3];
                const float cx = oxp(x), cy = oyp(y), rr = r * XS;
                for (int i = 0; i < N; i++) {
                    float a0 = (float)(2 * M_PI * i / N), a1 = (float)(2 * M_PI * (i + 1) / N);
                    v[i * 3] = { { cx, cy }, col, {0, 0} };
                    v[i * 3 + 1] = { { cx + rr * cosf(a0), cy + rr * sinf(a0) }, col, {0, 0} };
                    v[i * 3 + 2] = { { cx + rr * cosf(a1), cy + rr * sinf(a1) }, col, {0, 0} };
                }
                SDL_RenderGeometry(R, nullptr, v, N * 3, nullptr, 0);
            };
            auto arrow = [&](float x0, float y0, float x1, float y1, float k = 1) {    // a line ending in an arrowhead at x1,y1
                float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
                if (len < 1) return;
                dx /= len; dy /= len;
                const float L = 15 * k, Wd = 6 * k;
                line(x0, y0, x1 - dx * L * 0.8f, y1 - dy * L * 0.8f);
                tri(x1, y1, x1 - dx * L - dy * Wd, y1 - dy * L + dx * Wd, x1 - dx * L + dy * Wd, y1 - dy * L - dx * Wd, INK);
            };
            // the pan's L/R to the selector
            const float SX = 754;
            static const char *const OUTS[4] = { "Aux 1", "Bus 3", "Bus 2", "Bus 1" };
            const float LY[4] = { 300, 336, 372, 408 };             // the four output lines, evenly spaced
            arrow(676, 348, 703, 348, 0.6f); arrow(676, 362, 703, 362, 0.6f);    // the pan's two outputs, to the switch
            txt(UiText::SMALL, "L", 708, 322); txt(UiText::SMALL, "R", 708, 368);
            disc(712, 355, 3.5f, INK); arrow(712, 355, SX - 7, LY[1] + 3.5f, 0.8f);   // the switch, on BUS 3
            for (int k = 0; k < 4; k++) { dot(SX, LY[k]); txt(UiText::SMALL, OUTS[k], SX + 8, LY[k] - 21, 0); }
            // AUX 1: right and up to its output (the arrows stop under the choice fields)
            const float AT = 141;                                    // arrow tips: just under the fields
            line(SX, LY[0], 845, LY[0]); line(845, 182, 845, LY[0]); line(555, 182, 845, 182); arrow(555, 182, 555, AT);
            // BUS 3: right, a branch up to its output; BUS 2: a branch up to its output
            line(SX, LY[1], 1012, LY[1]);
            disc(966, LY[1], 4, INK); line(966, 196, 966, LY[1]); line(966, 196, 1259, 196); arrow(1259, 196, 1259, AT);
            line(SX, LY[2], 1012, LY[2]);
            disc(908, LY[2], 4, INK); arrow(908, LY[2], 908, AT);
            line(SX, LY[3], 1012, LY[3]);
            // FX PROCESSOR: BUS 3 and BUS 2 through a switch each, BUS 1 straight, into the summing point
            rect(1012, 283, 1176, 427);
            txt(UiText::SMALL, "FX Processor", 1094, 290);
            const float SUMX = 1142, SUMY = LY[2], SUMR = 10;
            for (int k = 1; k <= 2; k++) {
                const float y = LY[k];
                line(1012, y, 1040, y); disc(1040, y, 4, INK);
                arrow(1040, y, 1066, y - 24);                       // the open switch
                disc(1080, y, 4, INK);
            }
            line(1080, LY[1], 1094, LY[1]); arrow(1094, LY[1], SUMX - SUMR * 0.75f, SUMY - SUMR * 0.75f);
            arrow(1080, LY[2], SUMX - SUMR - 1, SUMY);
            line(1012, LY[3], 1094, LY[3]); arrow(1094, LY[3], SUMX - SUMR * 0.75f, SUMY + SUMR * 0.75f);
            disc(SUMX, SUMY, SUMR, INK); disc(SUMX, SUMY, SUMR - 1.6f, 0x151619);
            line(SUMX - 6, SUMY, SUMX + 6, SUMY); line(SUMX, SUMY - 6, SUMX, SUMY + 6);
            // to the main outputs, through the volume slider
            line(SUMX + SUMR, SUMY, 1235, SUMY); line(1235, 335, 1235, SUMY);
            line(1222, 335, 1248, 335); line(1222, 335, 1235, 312); line(1248, 335, 1235, 312);
            arrow(1235, 312, 1235, 278);
            txt(UiText::SMALL, "L", 1222, 282); txt(UiText::SMALL, "R", 1250, 282);
            txt(UiText::SMALL, "Main Stereo", 1236, 222); txt(UiText::SMALL, "Outputs", 1236, 240);
            txt(UiText::SMALL, "Volume", 1258, 324, 0); txt(UiText::SMALL, "Slider", 1258, 342, 0);
            // the keyboard, with the two wheels
            rect(548, 452, 574, 500); line(561, 452, 561, 500);
            {
                const float k0 = 598, k1 = 1268, ky0 = 438, ky1 = 518;
                grad(oxp(k0), oyp(ky0), oxp(k1) - oxp(k0), oyp(ky1) - oyp(ky0), 0xe6e6e2, 0xe6e6e2);
                const int NW = 36;
                for (int i = 0; i <= NW; i++) { float x = k0 + (k1 - k0) * i / NW; grad(oxp(x), oyp(ky0), 1, oyp(ky1) - oyp(ky0), 0x16171a, 0x16171a); }
                for (int i = 0; i < NW; i++) {
                    int n = i % 7;
                    if (n == 2 || n == 6 || i == NW - 1) continue;   // none after E and B, nor after the top C
                    float x = k0 + (k1 - k0) * (i + 1) / NW;
                    grad(oxp(x) - 4, oyp(ky0), 8, (oyp(ky1) - oyp(ky0)) * 0.6f, 0x16171a, 0x16171a);
                }
            }
            // the user's own pictures for the box (faceplate/oex.png), if there are any
            {   // "OUTPUT EXPANDER" where the OEX-6 has it: under "OEX-6", left of the diagram (photo units:
                // left edge, baseline, capitals' height), Helvetica-like bold small capitals from
                // tools/make_panel_art.py, made at the window's real pixel size with an area filter
                const float left = 137, base = 306.5f, capu = 22.5f, k = capu / OEX_TITLE_CAP;
                const float tw = OEX_TITLE_W * k, th = OEX_TITLE_H * k;
                static SDL_Texture *ttex = nullptr;
                static int ttex_w = 0;
                const int want = std::clamp((int)std::lround(tw * XS * hq_pixel_scale(R)), 16, OEX_TITLE_W);
                if (!ttex || ttex_w != want) {
                    if (ttex) SDL_DestroyTexture(ttex);
                    const int hh = std::max(2, (int)std::lround((double)want * OEX_TITLE_H / OEX_TITLE_W));
                    std::vector<uint32_t> px((size_t)OEX_TITLE_W * OEX_TITLE_H);
                    for (size_t q = 0; q < px.size(); q++) px[q] = ((uint32_t)OEX_TITLE_ALPHA[q] << 24) | INK;
                    std::vector<uint32_t> sm = hq_shrink(px.data(), OEX_TITLE_W, OEX_TITLE_H, want, hh);
                    ttex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, want, hh);
                    SDL_UpdateTexture(ttex, nullptr, sm.data(), want * 4);
                    SDL_SetTextureBlendMode(ttex, SDL_BLENDMODE_BLEND);
                    SDL_SetTextureScaleMode(ttex, SDL_ScaleModeLinear);
                    ttex_w = want;
                }
                SDL_FRect d{ oxp(left), oyp(base - capu), tw * XS, th * XS };
                SDL_RenderCopyF(R, ttex, nullptr, &d);
            }
            oex_face.draw(R, SDL_Rect{ XX, XY, XW, XH });
            ui.draw(UiText::SMALL, "Choose where each output goes  -  used at once  -  Esc or a click outside the box: close",
                    W / 2.0f, XY + XH + 16.0f, 0x8a8c90, 0, 1);
            } else {
            // the plate
            fill(OX - 3, OY - 3, OW + 6, OH + 7, 0x050506);
            vgrad(OX, OY, OW, OH, 0x232427, 0x17181a);
            for (int yy = OY + 2; yy < OY + OH; yy += 2) {   // fine brushing
                uint32_t hsh = (uint32_t)yy * 2654435761u;
                if ((hsh >> 28) < 2) fill(OX, yy, OW, 1, 0x202124);
                else if ((hsh >> 28) < 4) fill(OX, yy, OW, 1, 0x1c1d1f);
            }
            fill(OX, OY, OW, 1, 0x4a4c51); fill(OX, OY + OH - 1, OW, 1, 0x0b0b0c);
            // title, letter-spaced like "DIGITAL SAMPLING WORKSTATION", with purple rules
            float tw = ui.width(UiText::TITLE, "Settings  -  Audio, MIDI and disks", 3);
            ui.draw(UiText::TITLE, "Settings  -  Audio, MIDI and disks", OX + OW / 2.0f, OY + 18, LEG, 3, 1);
            fill(OX + 36, OY + 30, (int)(OW / 2.0f - tw / 2 - 56), 2, PURPLE);
            fill((int)(OX + OW / 2.0f + tw / 2 + 20), OY + 30, (int)(OW / 2.0f - tw / 2 - 56), 2, PURPLE);
            // sections and rows
            for (const Sect &sc : sects) {
                int x0 = COL_X[sc.col], w0 = LABEL_W + FIELD_W;
                float sw = ui.width(UiText::BOLD, sc.title, 2.5f);
                ui.draw(UiText::BOLD, sc.title, (float)x0, sc.y + 6, LEG, 2.5f);
                fill((int)(x0 + sw + 12), sc.y + 14, (int)(w0 - sw - 12), 2, PURPLE);
                for (int row : sc.rows) {
                    SDL_Rect f = field_rect(row);
                    bool focus = row == opt_cur;
                    std::string lab = rows[row].label;              // (UiText sets it in small capitals)
                    ui.draw(UiText::SMALL, lab, (float)x0, f.y + 5, focus ? 0xffffff : LEG_DIM, 1.2f);
                    if (focus) fill(x0 - 12, f.y + 5, 4, 12, 0xff2a1a);         // a little red LED marks the focus
                    // field: smoked glass like the display window
                    fill(f.x - 2, f.y - 2, f.w + 4, f.h + 4, focus ? PURPLE : 0x2b2c2f);
                    fill(f.x, f.y, f.w, f.h, 0x030405);
                    std::string v = rows[row].items.empty() ? "-" : rows[row].items[rows[row].sel];
                    ui.draw(UiText::BODY, ui.fit(UiText::BODY, v, f.w - 40.0f), f.x + 10.0f, f.y + 3.0f, rows[row].items.empty() ? VFD_DIM : VFD);
                    if (row != O_NEWMAKE) {                  // (the "New drive" field is a button)
                        fill(f.x + f.w - 26, f.y + 4, 1, f.h - 8, 0x1b1c1e);
                        tri_down(f.x + f.w - 13.0f, f.y + f.h / 2.0f, 5, drop_row == row ? VFD : LEG);
                    }
                }
            }
            // status
            int sy = OY + OH - 92;
            fill(OX + 36, sy - 12, OW - 72, 1, 0x2b2c2f);
            ui.draw(UiText::SMALL, "Audio", OX + 36.0f, (float)sy, LEG_DIM, 1.2f);
            ui.draw(UiText::BODY, ui.fit(UiText::BODY, audio_status, OW - 220.0f), OX + 128.0f, sy - 2.0f, audio_active ? 0x80e080 : 0xff8070);
            char u[64]; snprintf(u, sizeof u, "%u", (unsigned)underruns);
            ui.draw(UiText::SMALL, "Dropouts", OX + 36.0f, sy + 22.0f, LEG_DIM, 1.2f);
            ui.draw(UiText::BODY, u, OX + 128.0f, sy + 20.0f, underruns ? 0xffc060 : LEG);
            ui.draw(UiText::SMALL, "MIDI", OX + 230.0f, sy + 22.0f, LEG_DIM, 1.2f);
            std::string mi = "In: " + (midi.in_name.empty() ? std::string("-") : midi.in_name) + "     Out: " + (midi.out_name.empty() ? std::string("-") : midi.out_name);
            ui.draw(UiText::BODY, ui.fit(UiText::BODY, mi, 640), OX + 280.0f, sy + 20.0f, LEG);
            if (!opt_msg.empty()) ui.draw(UiText::BODY, ui.fit(UiText::BODY, opt_msg, OW - 400.0f), OX + 36.0f, sy + 44.0f, 0xff8070);
            else if (!scsi_note.empty()) ui.draw(UiText::BODY, ui.fit(UiText::BODY, scsi_note, OW - 400.0f), OX + 36.0f, sy + 44.0f, 0x80e080);
            else ui.draw(UiText::SMALL, FreeNotice::SHORT_TEXT, OX + 36.0f, sy + 45.0f, 0x9a9ca0);
            ui.draw(UiText::SMALL, "Click a field to see its choices  ·  Arrows/Tab: move between fields  ·  Enter: open/choose  ·  A: apply  ·  Esc: close",
                    OX + 36.0f, OY + OH - 22.0f, 0x7a7c80);
            // buttons with their legends above, like Load/Cmd/Edit
            for (int k = 0; k < 2; k++) {
                const SDL_Rect &r = k ? btn_close : btn_apply;
                ui.draw(UiText::SMALL, k ? "Close" : "Apply", r.x + r.w / 2.0f, r.y - 16.0f, LEG, 1.2f, 1);
                fill(r.x - 1, r.y - 1, r.w + 2, r.h + 4, 0x060607);
                vgrad(r.x, r.y, r.w, r.h, 0x6e7074, 0x56585c);
                fill(r.x, r.y, r.w, 1, 0x8a8c90);
                fill(r.x, r.y + r.h - 1, r.w, 1, 0x3a3b3e);
            }
            }   // (options page)
            // the open list, last so it covers everything
            if (drop_row >= 0) {
                SDL_Rect d = drop_rect();
                const auto &items = rows[drop_row].items;
                int n = (int)items.size();
                fill(d.x - 2, d.y - 2, d.w + 4, d.h + 4, PURPLE);
                fill(d.x, d.y, d.w, d.h, 0x040506);
                for (int i = drop_top; i < std::min(n, drop_top + DROP_MAX); i++) {
                    int iy = d.y + 3 + (i - drop_top) * DROP_H;
                    bool hov = i == drop_hover, cur = i == rows[drop_row].sel;
                    if (hov) fill(d.x + 2, iy, d.w - 4, DROP_H, 0x10302e);
                    if (cur) fill(d.x + 8, iy + DROP_H / 2 - 2, 4, 4, VFD);
                    ui.draw(UiText::BODY, ui.fit(UiText::BODY, items[i], d.w - 44.0f), d.x + 20.0f, iy + 4.0f, hov || cur ? VFD : VFD_DIM);
                }
                if (n > DROP_MAX) {                               // scroll bar
                    int th = std::max(16, (d.h - 6) * DROP_MAX / n), ty = d.y + 3 + (d.h - 6 - th) * drop_top / std::max(1, n - DROP_MAX);
                    fill(d.x + d.w - 7, d.y + 3, 3, d.h - 6, 0x1b1c1e);
                    fill(d.x + d.w - 7, ty, 3, th, LEG_DIM);
                }
            }
        }

        // ---- SCSI windows: drives list, and the progress of a new drive over everything
        if (phys.open || job.open) {
            const DisplayColour &dc = display_colour(cfg.colour);
            const uint32_t INK = 0xe6e7e9, DIM = 0x9a9ca0, ACC = dc.accent, OK = 0x80e080, BAD = 0xff8070;
            auto box = [&](int x, int y, int w, int h) {
                SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(R, 0, 0, 0, 150); SDL_Rect all{ 0, 0, W, H_cur }; SDL_RenderFillRect(R, &all);
                SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_NONE);
                fill(x - 3, y - 3, w + 6, h + 7, 0x050506);
                grad((float)x, (float)y, (float)w, (float)h, 0x2b2c30, 0x1d1e21);
                fill(x, y, w, 1, 0x4a4c51);
            };
            auto button = [&](const SDL_Rect &r, const char *t, bool on) {
                fill(r.x - 1, r.y - 1, r.w + 2, r.h + 3, 0x060607);
                grad((float)r.x, (float)r.y, (float)r.w, (float)r.h, on ? 0x3a3b40 : 0x232427, on ? 0x1f2023 : 0x1a1b1d);
                fill(r.x, r.y, r.w, 1, on ? 0x56585d : 0x2c2d30);
                ui.draw(UiText::BODY, t, r.x + r.w / 2.0f, r.y + (r.h - ui.line(UiText::BODY)) / 2.0f, on ? INK : 0x66686c, 0, 1);
            };
            auto mb_text = [](uint64_t b) {
                char t[32];
                if (b >= (1ull << 30)) snprintf(t, sizeof t, "%.1f GB", b / 1073741824.0); else snprintf(t, sizeof t, "%.0f MB", b / 1048576.0);
                return std::string(t);
            };
            if (phys.open) {
                box(PBX, PBY, PBW, PBH);
                ui.draw(UiText::TITLE, "SCSI drives", PBX + 30.0f, PBY + 14.0f, 0xd2d3d5);
                ui.draw(UiText::BODY, "On the SCSI bus", PBX + 30.0f, PBY + 44.0f, 0xd2d3d5, 0.3f);
                fill(PBX + 30, PBY + 62, PBW - 60, 1, ACC);
                for (int i = 0; i < 8; i++) {
                    const int y = PBY + 66 + i * 23;
                    char idt[8]; snprintf(idt, sizeof idt, "ID %d", i);
                    ui.draw(UiText::BODY, idt, PBX + 34.0f, y + 1.0f, DIM);
                    std::string d;
                    bool have = false;
                    if (i == 3) d = "the EPS-16 Plus itself";
                    else if (m.scsi.dev[i]) {
                        have = true;
                        const ScsiDevice &dv = *m.scsi.dev[i];
                        d = std::string(dv.type == ScsiDevice::CD ? "CD-ROM  " : "Disk  ") + mb_text(dv.bytes) + "  " + dv.path + (dv.readonly ? "  (read-only)" : "");
                    } else d = "-";
                    ui.draw(UiText::BODY, ui.fit(UiText::BODY, d, PBW - 260.0f), PBX + 90.0f, y + 1.0f, have ? INK : 0x6a6c70);
                    if (have) button(bus_btn(i), "Unmount", true);
                }
                ui.draw(UiText::BODY, "Physical drives of this computer (read-only; only Ensoniq disks can be mounted)", PBX + 30.0f, PBY + 266.0f, 0xd2d3d5, 0.3f);
                fill(PBX + 30, PBY + 284, PBW - 60, 1, ACC);
                std::vector<RawDisk::Info> l;
                { std::lock_guard<std::mutex> g(phys.mx); l = phys.list; }
                if (phys.busy) ui.draw(UiText::BODY, "Looking for drives...  (a CD drive can take a few seconds to spin up)", PBX + 34.0f, PBY + 292.0f, DIM);
                else if (phys.scanned && l.empty()) ui.draw(UiText::BODY, "No drives found", PBX + 34.0f, PBY + 292.0f, DIM);
                for (int j = 0; !phys.busy && j < PROWS && phys_top + j < (int)l.size(); j++) {
                    const RawDisk::Info &in = l[phys_top + j];
                    const int y = PY0 + j * PROW_H;
                    if (j & 1) fill(PBX + 30, y, PBW - 60, PROW_H, 0x232427);
                    ui.draw(UiText::BODY, ui.fit(UiText::BODY, in.name, 330), PBX + 34.0f, y + 6.0f, INK);
                    if (in.bytes) ui.draw(UiText::BODY, mb_text(in.bytes), PBX + 380.0f, y + 6.0f, DIM);
                    std::string st; uint32_t sc = DIM;
                    bool there = false;
                    for (auto &d : m.scsi.dev) if (d && d->path == in.path) there = true;
                    if (!in.problem.empty()) { st = in.problem; sc = 0xffc060; }
                    else if (in.ensoniq) { st = "Ensoniq disk" + (in.label.empty() ? std::string() : " \"" + in.label + "\"") + (there ? "  -  mounted" : ""); sc = OK; }
                    else st = "not an Ensoniq disk";
                    ui.draw(UiText::BODY, ui.fit(UiText::BODY, st, PBW - 640.0f), PBX + 470.0f, y + 6.0f, sc);
                    if (in.ensoniq && in.problem.empty()) button(phys_btn(j), there ? "Mounted" : "Mount", !there);
                }
                if ((int)l.size() > PROWS) {
                    char t[64]; snprintf(t, sizeof t, "%d-%d of %d  (mouse wheel: more)", phys_top + 1, std::min((int)l.size(), phys_top + PROWS), (int)l.size());
                    ui.draw(UiText::SMALL, t, PBX + 34.0f, PY0 + PROWS * PROW_H + 4.0f, DIM);
                }
                if (!phys.msg.empty()) ui.draw(UiText::BODY, ui.fit(UiText::BODY, phys.msg, PBW - 330.0f), PBX + 30.0f, PBY + PBH - 38.0f, phys.msg_err ? BAD : OK);
#if defined(_WIN32)
                else ui.draw(UiText::SMALL, "Hard disks and SD/USB drives need the emulator run as administrator; CD drives do not.", PBX + 30.0f, PBY + PBH - 34.0f, DIM);
#elif defined(__APPLE__)
                else ui.draw(UiText::SMALL, "Most drives need administrator rights to be read directly.", PBX + 30.0f, PBY + PBH - 34.0f, DIM);
#endif
                button(btn_rescan, "Rescan", !phys.busy);
                button(btn_pclose, "Close", true);
            }
            if (job.open) {
                box(JBX, JBY, JBW, JBH);
                const int st = job.state;
                std::string title = "New SCSI drive: " + job.name + (job.id >= 0 ? "  (HD" + std::to_string(job.id) + ".img)" : "");
                ui.draw(UiText::TITLE, title, JBX + 28.0f, JBY + 16.0f, 0xd2d3d5);
                if (!job.path.empty()) ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, job.path, JBW - 56.0f), JBX + 28.0f, JBY + 46.0f, DIM);
                const SDL_Rect bar{ JBX + 28, JBY + 74, JBW - 56, 20 };
                const double p = st == 2 ? 1.0 : job.progress.load();
                fill(bar.x - 1, bar.y - 1, bar.w + 2, bar.h + 2, 0x050506);
                fill(bar.x, bar.y, bar.w, bar.h, 0x101113);
                int pw = (int)(bar.w * std::clamp(p, 0.0, 1.0));
                if (pw > 0) grad((float)bar.x, (float)bar.y, (float)pw, (float)bar.h, st == 3 ? 0xa04a40 : dc.vfd, st == 3 ? 0x6a2a24 : ACC);
                char pc[16]; snprintf(pc, sizeof pc, "%d %%", (int)(p * 100 + 0.5));
                ui.draw(UiText::BODY, pc, bar.x + bar.w / 2.0f, bar.y + 2.0f, 0xffffff, 0, 1);
                if (st == 1) ui.draw(UiText::BODY, job.cancel ? "Cancelling..." : "Writing the formatted drive...", JBX + 28.0f, JBY + 106.0f, INK);
                else if (st == 2 && job.finished) {
                    ui.draw(UiText::BOLD, "Done", JBX + 28.0f, JBY + 104.0f, OK);
                    ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, job.result, JBW - 56.0f), JBX + 28.0f, JBY + 124.0f, INK);
                } else if (st == 3) {
                    ui.draw(UiText::BOLD, job.result == "Cancelled" ? "Cancelled" : "The drive could not be created", JBX + 28.0f, JBY + 104.0f, BAD);
                    if (job.result != "Cancelled") ui.draw(UiText::SMALL, ui.fit(UiText::SMALL, job.result, JBW - 56.0f), JBX + 28.0f, JBY + 124.0f, INK);
                }
                button(btn_job, st == 1 ? "Cancel" : "Close", st == 1 ? !job.cancel : job.finished);
            }
        }

        if (scsi_open) {
            spage.draw(R, ui, SDL_Rect{ 24, 16, W - 48, H_cur - 32 }, bus_paths, 3, display_colour(cfg.colour).accent, mouse_x, mouse_y);
        }
        if (floppy_open) {
            fpage.draw(R, ui, SDL_Rect{ 24, 16, W - 48, H_cur - 32 }, has_disk ? disk_path : std::string(), display_colour(cfg.colour).accent, mouse_x, mouse_y);
        }
        notice.draw(R, ui, W, H_cur, display_colour(cfg.colour).accent);
        if (NativeMenu::BAR_H) {
            SDL_RenderSetLogicalSize(R, W, H_cur + NativeMenu::BAR_H);      // (the whole window again)
            nmenu.bar_draw(R, ui, W, H_cur);
        }
        if (shot_at == -2) {
            int ow, oh; SDL_GetRendererOutputSize(R, &ow, &oh);      // (the window's real pixels)
            SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ARGB8888);
            SDL_RenderSetLogicalSize(R, 0, 0);
            SDL_Rect all{ 0, 0, ow, oh };
            if (SDL_RenderReadPixels(R, &all, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0)
                SDL_SaveBMP(sf, shot_path.c_str());
            SDL_RenderSetLogicalSize(R, W, H_cur + NativeMenu::BAR_H);
            SDL_FreeSurface(sf);
            shot_at = -1;
        }
        SDL_RenderPresent(R);
        // at most 60 frames a second (the panel needs no more; screens at 120-144 Hz, or no vsync,
        // would draw it two or more times as often for nothing)
        {
            static uint64_t next_frame = 0;
            const uint64_t pf = SDL_GetPerformanceFrequency(), now = SDL_GetPerformanceCounter(), per = pf / 60;
            if (next_frame > now && next_frame - now < per * 2) SDL_Delay((Uint32)((next_frame - now) * 1000 / pf));
            else if (!audio_active) SDL_Delay(1);
            const uint64_t t = SDL_GetPerformanceCounter();
            next_frame = (next_frame > t && next_frame - t < per * 2) ? next_frame + per : t + per;
        }
    }
    stop = true;
    emu.join();
    job.cancel = true; if (job.th.joinable()) job.th.join();     // (a drive being written is removed)
    if (phys.th.joinable()) phys.th.join();
    rec.finish();                                   // a recording in progress is kept
    aio.close();
    midi.close();
    safe.disarm();
    {
        std::lock_guard<std::mutex> g(mmx);
        save_disk();
        if (m.flash.dirty) m.flash.save(flash_path);
    }
    if (dbg_wav) if (FILE *f = fopen(dbg_wav, "wb")) {
        uint32_t n = (uint32_t)dbg_out.size(), sr = (uint32_t)cur_rate, br = sr * 4, ds = n * 2, rs = 36 + ds;
        fwrite("RIFF", 1, 4, f); fwrite(&rs, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
        uint32_t fl = 16; uint16_t fmt = 1, chn = 2, ba = 4, bps = 16;
        fwrite(&fl, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&chn, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bps, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&ds, 4, 1, f);
        for (float v : dbg_out) { int x = (int)(std::clamp(v, -1.0f, 1.0f) * 32767); int16_t y = (int16_t)x; fwrite(&y, 2, 1, f); }
        fclose(f);
    }
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
