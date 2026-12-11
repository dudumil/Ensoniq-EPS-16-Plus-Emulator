#include "eps16_engine.h"
#include "efe_disk.h"
#include "search_dirs.h"
#include "hfe_image.h"
#include "settings.h"
#include "m68k.h"
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <chrono>
#if defined(_WIN32)
#include <windows.h>
#include <shlobj.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

// The folder the installer put the program in (with its roms folder), "" if it was not installed:
// Windows: the InstallLocation of its entry in the uninstall list; macOS: Applications/<product>.
static std::string installed_dir() {
#if defined(_WIN32)
    wchar_t buf[1024]; DWORD sz = sizeof buf;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\EPS16Emulator", L"InstallLocation",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, buf, &sz) != ERROR_SUCCESS) return std::string();
    std::error_code ec;
    fs::path p(buf);
    return fs::is_directory(p, ec) ? p.u8string() : std::string();
#elif defined(__APPLE__)
    std::error_code ec;
    fs::path p("/Applications/EPS-16 Plus Emulator");
    return fs::is_directory(p / "roms", ec) ? p.u8string() : std::string();
#else
    return std::string();
#endif
}

// ------------------------------------------------------------------ shared 68000 core
static std::mutex g_mx;                 // guards every machine and the Musashi globals
static Eps16Engine *g_owner = nullptr;  // instance whose CPU context is loaded in Musashi

// Patch Select buttons used by the editor (same indices as RackUI): a resistor network on AN1
static const int PATCH_L = 40, PATCH_R = 41;

Eps16Engine::Eps16Engine() { cpu_ctx.resize(m68k_context_size()); }

Eps16Engine::~Eps16Engine() {
    std::lock_guard<std::mutex> g(g_mx);
    if (m && m->fdc.dirty) m->fdc.save();
    if (m && m->flash.dirty) m->flash.save(flash_file());
    if (g_owner == this) g_owner = nullptr;
    m.reset();
    g_machine = g_owner ? g_owner->m.get() : nullptr;
}

void Eps16Engine::activate() {
    if (g_owner != this) {
        if (g_owner) m68k_get_context(g_owner->cpu_ctx.data());
        m68k_set_context(cpu_ctx.data());
        g_owner = this;
    }
    g_machine = m.get();
}

static bool copy_if_missing(const fs::path &src, const fs::path &dst) {
    std::error_code ec;
    if (fs::exists(dst, ec)) return true;
    if (!fs::exists(src, ec)) return false;
    fs::create_directories(dst.parent_path(), ec);
    return fs::copy_file(src, dst, ec);
}

bool Eps16Engine::boot(const std::string &resources, const std::string &user) {
    std::lock_guard<std::mutex> g(g_mx);
    res_dir = resources; user_dir = user;
    if (g_owner && g_owner != this) m68k_get_context(g_owner->cpu_ctx.data());   // keep the running one
    m.reset(new Eps16());                  // the constructor points g_machine at the new machine
    g_owner = this;
    m->fdc.fast = true;                    // fast floppy transfers, as in the stand-alone program
    m->out_rate = fs;
    m->midi_out = [this](uint8_t b) { midi_out.push_back(b); };
    // The files are where the stand-alone program finds them: its "roms" folder (the program
    // records its folder in eps16.cfg as app_dir), the per-user folder, and last the bundle.
    Settings st; st.load((fs::u8path(user) / "eps16.cfg").u8string());
    {   // installed with the installer: the files are in the folder it installed (its roms folder has the
        // ROMs and the OS disk the installer asked for), whatever program folder was recorded before
        const std::string inst = installed_dir();
        std::error_code ec2;
        if (!inst.empty() && fs::is_directory(fs::u8path(inst) / "roms", ec2)) st.app_dir = inst;
    }
    std::vector<std::string> dirs;
    if (!st.app_dir.empty()) { for (auto &d : rom_subdirs(st.app_dir)) dirs.push_back(d); dirs.push_back(st.app_dir); }
    dirs.push_back((fs::u8path(user) / "roms").u8string()); dirs.push_back(user);
    if (!resources.empty()) dirs.push_back(resources);
    app_dir = st.app_dir;
    std::string rom_dir;
    for (auto &d : dirs) if (m->load_rom_dir(d)) { rom_dir = d; break; }
    if (rom_dir.empty()) {
        err = "EPS-16 Plus ROM not found: put eps16plus-u27.bin and eps16plus-u28.bin in the emulator's roms folder or in " + (fs::u8path(user) / "roms").u8string();
        return ok = false;
    }
    // the OS disk: the same image the program uses (it is written to, as a floppy is)
    std::error_code ec;
    auto find_disk = [&](const std::string &dir) -> fs::path {
        fs::path d = fs::u8path(dir);
        if (fs::exists(d / "os130.img", ec)) return d / "os130.img";
        std::vector<fs::path> imgs;
        for (auto &e : fs::directory_iterator(d, ec)) {
            std::string ext = e.path().extension().string();
            for (auto &c : ext) c = (char)tolower((unsigned char)c);
            if (hfe::is_floppy_image_ext(ext) && e.is_regular_file(ec) && (fs::file_size(e.path(), ec) <= 2 * 1024 * 1024 || ext == ".hfe")) imgs.push_back(e.path());
        }
        std::sort(imgs.begin(), imgs.end());
        return imgs.empty() ? fs::path() : imgs[0];
    };
    // The OS disk is looked for where the program is (its "roms" folder) and in the bundle, never in the per-user
    // folder: an image left there is not used once it has been removed from the program's folder. (An image that
    // is only in the bundle is copied to the user folder, as the bundle may not be writable; the copy is used
    // only while the bundle image exists.)
    fs::path os;
    if (!st.app_dir.empty())
        for (auto &d : rom_subdirs(st.app_dir)) { os = find_disk(d); if (!os.empty()) break; }
    if (os.empty() && !resources.empty()) {
        fs::path b = find_disk(resources);
        if (!b.empty() && copy_if_missing(b, fs::u8path(user) / b.filename())) os = fs::u8path(user) / b.filename();
    }
    os_disk = os.empty() ? std::string() : os.u8string();
    boot_scsi_ = st.boot_scsi;
    floppy = (os.empty() || st.boot_scsi) ? std::string() : os.u8string();   // boot = scsi: no floppy at start
    if (!floppy.empty() && !m->fdc.load(floppy)) floppy.clear();
    m->analog[Eps16::AN_VOLUME] = 1000;
    apply_settings(*m, true);              // the stand-alone program's settings (eps16.cfg)
    m->reset();
    ok = true;
    set_status(floppy.empty() ? (st.boot_scsi ? "Booting from SCSI: no floppy in the drive" : "No OS disk: drop a disk image on the panel") : "");
    return true;
}

void Eps16Engine::set_status(const std::string &s) { status = s; status_serial++; }

void Eps16Engine::set_sample_rate(double rate) {
    std::lock_guard<std::mutex> g(g_mx);
    fs = rate > 1000 ? rate : 44100;
    if (m) { m->out_rate = fs; m->audio.clear(); m->audio_aux.clear(); }
}

void Eps16Engine::run_commands() {
    std::vector<std::function<void(Eps16 &)>> todo;
    { std::lock_guard<std::mutex> g(cmd_mx); todo.swap(cmds); }
    for (auto &f : todo) f(*m);
}

void Eps16Engine::ensure_frames(size_t frames) {
    for (int guard = 0; m->audio.size() / 2 < frames && guard < 10000; guard++) {
        size_t have = m->audio.size() / 2;
        double clocks = (double)(frames - have) * m->cpu_clock / fs;
        m->run((int64_t)clocks + 64);
    }
}

void Eps16Engine::process(float *const *out, const float *in_l, const float *in_r, int frames,
                          const std::vector<EngineMidi> &midi, const bool aux_active[3]) {
    std::lock_guard<std::mutex> g(g_mx);
    if (!ok || frames <= 0) {
        for (int c = 0; c < 8; c++) if (out[c]) memset(out[c], 0, sizeof(float) * (frames > 0 ? frames : 0));
        return;
    }
    activate();
    run_commands();
    bool sep_before = m->aux_separate();
    for (int i = 0; i < 3; i++) m->aux_to_main[i] = !aux_active[i];
    if (m->aux_separate() != sep_before) m->audio_aux.assign((m->audio.size() / 2) * 6, 0.0f);
    if (in_l && in_r) {
        static thread_local std::vector<float> tmp;
        tmp.resize((size_t)frames * 2);
        for (int i = 0; i < frames; i++) { tmp[2 * i] = in_l[i]; tmp[2 * i + 1] = in_r[i]; }
        m->feed_input(tmp.data(), frames, fs);
    }
    const int ch = midi_channel.load();
    for (auto &e : midi) {
        ensure_frames((size_t)std::max(0, std::min(e.offset, frames)));
        for (int k = 0; k < e.len; k++) {
            uint8_t b = e.bytes[k];
            // the OS disk is set to MIDI MULTI (instruments on channels 9-16): channel messages
            // from the host go to the chosen channel, like the stand-alone "MIDI In > channel"
            if (ch >= 1 && ch <= 16 && b >= 0x80 && b < 0xf0) b = (uint8_t)((b & 0xf0) | (ch - 1));
            m->midi_in(b);
        }
    }
    ensure_frames((size_t)frames);
    const float *a = m->audio.data();
    if (out[0]) for (int i = 0; i < frames; i++) out[0][i] = a[2 * i];
    if (out[1]) for (int i = 0; i < frames; i++) out[1][i] = a[2 * i + 1];
    bool sep = m->aux_separate() && m->audio_aux.size() >= (size_t)frames * 6;
    for (int c = 2; c < 8; c++) {
        if (!out[c]) continue;
        if (sep) { const float *x = m->audio_aux.data(); for (int i = 0; i < frames; i++) out[c][i] = x[6 * i + (c - 2)]; }
        else memset(out[c], 0, sizeof(float) * frames);
    }
    m->audio.erase(m->audio.begin(), m->audio.begin() + (size_t)frames * 2);
    if (sep) m->audio_aux.erase(m->audio_aux.begin(), m->audio_aux.begin() + (size_t)frames * 6);
    else m->audio_aux.clear();

    // Fast disk access: while a file loads or saves (sequencer stopped) the machine also runs ahead
    // for up to ~40% of this block's duration of host time; that sound is dropped, so the outputs fade
    // out over the first such block and back in after the last one.
    // (not while a slider or wheel moves: browsing the files with the Data Entry slider reads the
    // disk, and the OS must see the slider at the machine's own pace)
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool fast = fast_disk_ && m->disk_busy() && now_ms - ctl_touch_ms_ > 500;
    if (fast || turbo_prev_) {
        for (int c = 0; c < 8; c++) {
            if (!out[c]) continue;
            for (int i = 0; i < frames; i++) {
                const float t = (float)i / (float)frames;
                out[c][i] *= fast ? (turbo_prev_ ? 0.0f : 1.0f - t) : t;
            }
        }
    }
    if (fast) {
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        const double budget = 0.4 * frames / fs;
        const int64_t step = (int64_t)(m->cpu_clock / 1000);     // 1 ms of the machine's time
        while (m->disk_busy() && std::chrono::duration<double>(clk::now() - t0).count() < budget) {
            m->run(step);
            m->audio.clear(); m->audio_aux.clear();
        }
        m->audio.clear(); m->audio_aux.clear();
    }
    turbo_prev_ = fast;
}

std::vector<uint8_t> Eps16Engine::take_midi_out() {
    std::vector<uint8_t> r;
    r.swap(midi_out);             // filled while the machine runs inside process(): same thread
    return r;
}

// ------------------------------------------------------------------ control
static void push(std::mutex &mx, std::vector<std::function<void(Eps16 &)>> &q, std::function<void(Eps16 &)> f) {
    std::lock_guard<std::mutex> g(mx); q.push_back(std::move(f));
}

void Eps16Engine::button(int idx, bool down) {
    push(cmd_mx, cmds, [this, idx, down](Eps16 &a) {
        if (idx == PATCH_L || idx == PATCH_R) {
            patch_held[idx - PATCH_L] = down;
            static const uint16_t v[4] = { 0, 770, 500, 1010 };   // none, left, right, both
            a.analog[1] = v[(patch_held[0] ? 1 : 0) | (patch_held[1] ? 2 : 0)];
        } else if (idx >= 0 && idx < 64) a.panel.button(idx, down);
    });
}

void Eps16Engine::analog(int ch, uint16_t v) {
    ctl_touch_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    push(cmd_mx, cmds, [ch, v](Eps16 &a) { if (ch >= 0 && ch < 8) a.analog[ch] = v; });
}

void Eps16Engine::save_floppy() {
    std::lock_guard<std::mutex> g(g_mx);
    if (m && m->fdc.dirty && m->fdc.save()) set_status("Disk saved: " + m->fdc.path);
    if (m && m->flash.dirty) m->flash.save(flash_file());
}

// the FB-2 Flash Bank's contents, the same file as the stand-alone program's: flashbank/fb2.bin next to
// the program (the folder it records in eps16.cfg), or fb2.bin in the per-user folder
std::string Eps16Engine::flash_file() const { return FlashBank::file_for(app_dir, user_dir, true); }

// (editor timer, ~2 s) the flash is written to its file once it has stopped changing
void Eps16Engine::flash_tick() {
    std::vector<uint8_t> copy;
    {
        std::lock_guard<std::mutex> g(g_mx);
        if (!ok || !m || !m->flash.dirty) return;
        if (m->flash.changes != flash_seen) { flash_seen = m->flash.changes; return; }
        copy = m->flash.mem;
        m->flash.dirty = false;
    }
    if (!FlashBank::write_file(flash_file(), copy)) set_status("Cannot write " + flash_file());
}

void Eps16Engine::insert_files(const std::vector<std::string> &files) {
    push(cmd_mx, cmds, [this, files](Eps16 &a) {
        if (efe::too_big_for_floppy(files, false)) {      // too big for a floppy: on a temporary SCSI hard disk, on a free ID
            std::string path, label, err = efe::make_scsi_disk_file(files, false, "eps16-scsi-", path, label);
            if (!err.empty()) { set_status(err); return; }
            int id = -1;
            for (int c : { 5, 6, 4, 2, 1, 0, 7 }) if (id < 0 && (!a.scsi.dev[c] || a.scsi.dev[c]->path.find("eps16-scsi-") != std::string::npos)) id = c;
            if (id < 0) { set_status("Too big for a floppy disk, and every SCSI ID is in use"); return; }
            if (!a.scsi.attach(id, path, ScsiDevice::HD)) { set_status("Cannot mount " + path); return; }
            const std::string n = std::to_string(id);
            set_status((files.size() == 1 ? "\"" + label + "\"" : std::to_string(files.size()) + " files") + " went on a SCSI hard disk (ID " + n + "): hold Power ~1 s (reset), then CMD > System > CHANGE STORAGE DEVICE = SCSI " + n + ", then LOAD");
            return;
        }
        std::string path, label, err = efe::make_disk_file(files, false, "eps16-", path, label);
        if (!err.empty()) { set_status(err); return; }
        if (a.fdc.dirty) a.fdc.save();
        if (a.insert_disk(path)) { floppy = path; set_status("\"" + label + "\" is on the disk in the drive: press LOAD to load it"); }
        else set_status("Cannot open " + path);
    });
}

void Eps16Engine::insert_disk(const std::string &path) {
    if (efe::is_single_file(path)) { insert_files({ path }); return; }
    push(cmd_mx, cmds, [this, path](Eps16 &a) {
        std::error_code ec;
        auto size = fs::file_size(fs::u8path(path), ec);
        if (!ec && size > 2 * 1024 * 1024 && !hfe::is_hfe_path(path)) {      // a hard disk image: on the SCSI bus
            bool before[8];
            for (int i = 0; i < 8; i++) before[i] = a.scsi.dev[i] != nullptr;
            std::string r = a.scsi.attach_file(path, 3, 4);
            for (int i = 0; i < 8; i++) if (!before[i] && a.scsi.dev[i]) {
                if (scsi_list.size() <= (size_t)i) scsi_list.resize(i + 1);
                scsi_list[i] = path;
            }
            set_status(r.empty() ? "Cannot attach " + path : r + "  (hold Power ~1 s so that the OS sees it)");
            return;
        }
        if (a.fdc.dirty) a.fdc.save();
        if (a.insert_disk(path)) { floppy = path; set_status(a.fdc.mirage() ? std::string("Mirage disk in the drive: Command > System/MIDI > LOAD MIRAGE-DSK SOUND (the OS disk is needed first)") : "Disk: " + path); }
        else set_status("Cannot open " + path);
    });
}

void Eps16Engine::eject_disk() {
    push(cmd_mx, cmds, [this](Eps16 &a) {
        if (!a.fdc.has_disk()) { set_status("The drive is empty"); return; }
        if (a.fdc.dirty) a.fdc.save();
        a.eject_disk(); floppy.clear(); set_status("Disk ejected");
    });
}

void Eps16Engine::attach_scsi(const std::string &path) {
    push(cmd_mx, cmds, [this, path](Eps16 &a) {
        int id = -1;
        for (int i = 0; i < 8 && id < 0; i++) if (i != 3 && !a.scsi.dev[i]) id = i;
        if (id < 0) { set_status("SCSI: no free ID"); return; }
        if (!a.scsi.attach(id, path, scsi_guess_type(path))) { set_status("Cannot open " + path); return; }
        if (scsi_list.size() <= (size_t)id) scsi_list.resize(id + 1);
        scsi_list[id] = path;
        set_status("SCSI ID " + std::to_string(id) + ": " + path + "  (hold Power ~1 s so that the OS sees it)");
    });
}

static ScsiDevice::Type type_for(int t, const std::string &path) {
    return t == ScsiDevice::HD || t == ScsiDevice::CD || t == ScsiDevice::REMOVABLE ? (ScsiDevice::Type)t : scsi_guess_type(path);
}

std::string Eps16Engine::scsi_folder_path() const {
    std::error_code ec;
    if (!scsi_folder.empty() && fs::is_directory(fs::u8path(scsi_folder), ec)) return scsi_folder;
    // the app's folder first (macOS: the "scsi" folder next to the .app), the per-user folder last
    if (!app_dir.empty() && fs::is_directory(fs::u8path(app_dir) / "scsi", ec)) return (fs::u8path(app_dir) / "scsi").u8string();
    fs::path d = fs::u8path(user_dir) / "scsi";
    if (fs::is_directory(d, ec)) return d.u8string();
    return std::string();
}

std::string Eps16Engine::attach_scsi_folder(Eps16 &a) {
    for (auto &d : a.scsi.dev) d.reset();
    std::error_code ec;
    for (size_t i = 0; i < scsi_list.size(); i++)        // images attached one by one stay
        if (!scsi_list[i].empty() && fs::exists(fs::u8path(scsi_list[i]), ec))
            a.scsi.attach((int)i, scsi_list[i], type_for(i < scsi_type_list.size() ? scsi_type_list[i] : -1, scsi_list[i]));
    std::string d = scsi_folder_path();
    if (!d.empty()) a.scsi.attach_dir(d);
    return d;
}

// The plug-in has no settings of its own: it follows the stand-alone program's eps16.cfg (SCSI
// folder, MIDI In > channel, BUS 2/3 into main, AUX 1 off), read at start and whenever it changes.
static fs::file_time_type cfg_time(const std::string &p) {
    std::error_code ec;
    auto t = fs::last_write_time(fs::u8path(p), ec);
    return ec ? fs::file_time_type::min() : t;
}

void Eps16Engine::apply_settings(Eps16 &a, bool first) {
    std::string cfg = (fs::u8path(user_dir) / "eps16.cfg").u8string();
    cfg_stamp = cfg_time(cfg);
    Settings st; st.load(cfg);
    midi_channel = st.midi_remap ? st.kbd_channel : 0;
    fast_disk_ = st.fast_disk;
    colour_ = st.colour;
    a.bus_to_main[0] = a.bus_to_main[1] = true;
    a.aux1_mix = st.aux_pair[0] != -2;
    if (first) { std::string f = FlashBank::file_for(app_dir, user_dir, st.flash_bank); if (!f.empty()) a.flash.load(f); }
    if (first || st.flash_bank != a.flash.installed()) {      // FB-2 fitted or removed (the contents are kept)
        a.flash.install(st.flash_bank);
        if (!first) { a.reset(); set_status(st.flash_bank ? "FB-2 Flash Bank installed (from the app's options): the EPS restarted" : "FB-2 Flash Bank removed (from the app's options): the EPS restarted"); }
    }
    {
        std::lock_guard<std::mutex> g(fold_mx);
        folders_.floppy = st.floppy_dir; folders_.scsi_library = st.scsi_library; folders_.labels = st.labels_dir;
        folders_.scsi_type = st.scsi_type;
    }
    if (first || st.scsi_dir != scsi_folder) {
        scsi_folder = st.scsi_dir;
        std::string d = attach_scsi_folder(a);
        if (!first) set_status(d.empty() ? "No SCSI folder" : "SCSI folder (from the app): " + d + "  (hold Power ~1 s so that the OS sees the drives)");
    }
    { std::lock_guard<std::mutex> g(fold_mx); folders_.scsi_drives = scsi_folder_path(); }
}

void Eps16Engine::check_settings() {
    if (!ok || cfg_time((fs::u8path(user_dir) / "eps16.cfg").u8string()) == cfg_stamp) return;
    push(cmd_mx, cmds, [this](Eps16 &a) { apply_settings(a, false); });
}


void Eps16Engine::mount_scsi(int id, const std::string &path, int type) {
    if (id < 0 || id > 7 || id == 3) return;
    push(cmd_mx, cmds, [this, id, path, type](Eps16 &a) {
        for (int j = 0; j < 8; j++)                    // (an image on one ID at a time)
            if (j != id && a.scsi.dev[j] && a.scsi.dev[j]->path == path) {
                a.scsi.dev[j].reset();
                if ((size_t)j < scsi_list.size()) scsi_list[j].clear();
            }
        if (!a.scsi.attach(id, path, type_for(type, path))) { set_status("Cannot open " + path); return; }
        if (scsi_list.size() <= (size_t)id) scsi_list.resize(id + 1);
        if (scsi_type_list.size() < scsi_list.size()) scsi_type_list.resize(scsi_list.size(), -1);
        scsi_list[id] = path; scsi_type_list[id] = type;
        set_status("SCSI ID " + std::to_string(id) + ": " + a.scsi.dev[id]->describe() + "  (hold Power ~1 s so that the OS sees it)");
    });
}

void Eps16Engine::unmount_scsi(int id) {
    if (id < 0 || id > 7) return;
    push(cmd_mx, cmds, [this, id](Eps16 &a) {
        a.scsi.dev[id].reset();
        if ((size_t)id < scsi_list.size()) scsi_list[id].clear();
        set_status("SCSI ID " + std::to_string(id) + ": empty");
    });
}

std::vector<int> Eps16Engine::scsi_types() const {
    std::vector<int> t = scsi_type_list;
    t.resize(scsi_list.size(), -1);
    return t;
}
void Eps16Engine::set_scsi_types(const std::vector<int> &t) { push(cmd_mx, cmds, [this, t](Eps16 &) { scsi_type_list = t; }); }

Eps16Engine::Folders Eps16Engine::folders() const { std::lock_guard<std::mutex> g(fold_mx); return folders_; }

void Eps16Engine::detach_scsi() {
    push(cmd_mx, cmds, [this](Eps16 &a) {
        for (int i = 0; i < 8; i++) a.scsi.dev[i].reset();
        scsi_list.clear(); set_status("SCSI disks detached");
    });
}

void Eps16Engine::power_reset() {
    push(cmd_mx, cmds, [this](Eps16 &a) {
        if (a.fdc.dirty) a.fdc.save();
        a.reset(); set_status("Reset (Power)");
    });
}

std::string Eps16Engine::floppy_path() const { return floppy; }
std::vector<std::string> Eps16Engine::scsi_paths() const { return scsi_list; }

std::vector<uint8_t> Eps16Engine::machine_state() {
    std::vector<uint8_t> raw;
    {
        std::lock_guard<std::mutex> g(g_mx);
        if (!ok || !m) return raw;
        activate();                        // (the CPU registers are in Musashi's globals)
        run_commands();
        if (m->fdc.dirty) m->fdc.save();   // the state takes the floppy back from its file
        raw = m->save_state_raw();
    }
    return Eps16::pack_state(raw);         // (packed without holding up the audio thread)
}

void Eps16Engine::restore(const std::string &fl, const std::vector<std::string> &scsi, const std::vector<uint8_t> &machine) {
    push(cmd_mx, cmds, [this, fl, scsi, machine](Eps16 &a) {
        std::error_code ec;
        bool any = false;
        scsi_list.clear();
        for (size_t i = 0; i < scsi.size() && i < 8; i++) {
            if (scsi[i].empty() || i == 3 || !fs::exists(fs::u8path(scsi[i]), ec)) continue;
            if (scsi_list.size() <= i) scsi_list.resize(i + 1);
            scsi_list[i] = scsi[i]; any = true;
        }
        attach_scsi_folder(a);
        // (a saved project's floppy is not restored when it is a copy of the OS disk in the per-user folder, or the
        // OS disk while booting from SCSI)
        fs::path flp = fs::u8path(fl), ud = fs::u8path(user_dir);
        bool auto_os = !fl.empty() && (flp.parent_path() == ud || flp.parent_path() == ud / "roms" ||
                                       (boot_scsi_ && !os_disk.empty() && flp.filename() == fs::u8path(os_disk).filename()));
        if (!fl.empty() && !auto_os && fl != floppy && fs::exists(flp, ec)) {
            if (a.fdc.dirty) a.fdc.save();
            if (a.fdc.load(fl)) floppy = fl;
        }
        if (!machine.empty()) {                      // the machine as it was when the project was saved
            std::string why;
            if (a.load_state(machine, &why)) {
                floppy = a.fdc.has_disk() ? a.fdc.path : std::string();
                a.audio.clear(); a.audio_aux.clear();
                set_status(why.empty() ? "Resumed where the project was saved" : "Resumed where the project was saved (" + why + ")");
                return;
            }
            set_status("The saved machine state could not be used (" + why + "): the EPS-16 Plus restarted");
            a.reset();
            return;
        }
        if (any || !fl.empty()) a.reset();           // the OS looks for SCSI devices when it boots
    });
}

EngineSnapshot Eps16Engine::snapshot() {
    EngineSnapshot s;
    std::lock_guard<std::mutex> g(g_mx);
    if (!m) return s;
    if (ok) { activate(); run_commands(); }
    s.booted = ok;
    s.panel = m->panel;
    s.disk = m->fdc.has_disk(); s.drive_busy = m->fdc.motor_on(); s.scsi_activity = m->scsi.activity.load(std::memory_order_relaxed);
    s.scsi_writes = m->scsi.writes.load(std::memory_order_relaxed);
    s.floppy = s.disk ? m->fdc.path : std::string();
    for (int i = 0; i < 8; i++) s.bus[i] = m->scsi.dev[i] ? m->scsi.dev[i]->path : std::string();
    s.scsi = m->scsi.summary();
    s.status = ok ? status : err; s.status_serial = status_serial;
    return s;
}

double Eps16Engine::emulated_seconds() {
    std::lock_guard<std::mutex> g(g_mx);
    return m ? m->cycles() / m->cpu_clock : 0;
}

// ------------------------------------------------------------------ folders
std::string eps16_module_dir() {
#if defined(_WIN32)
    HMODULE h = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&eps16_module_dir, &h);
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(h, buf, MAX_PATH * 2);
    return fs::path(std::wstring(buf, n)).parent_path().u8string();
#else
    Dl_info info;
    if (dladdr((void *)&eps16_module_dir, &info) && info.dli_fname)
        return fs::path(info.dli_fname).parent_path().u8string();
    return ".";
#endif
}

std::string eps16_user_dir() {
    fs::path p;
#if defined(_WIN32)
    if (const wchar_t *a = _wgetenv(L"APPDATA")) p = fs::path(a) / "Ensoniq" / "EPS16emu";
#elif defined(__APPLE__)
    if (const char *h = getenv("HOME")) p = fs::path(h) / "Library" / "Application Support" / "Ensoniq" / "EPS16emu";
#else
    if (const char *x = getenv("XDG_DATA_HOME")) p = fs::path(x) / "Ensoniq" / "EPS16emu";
    else if (const char *h = getenv("HOME")) p = fs::path(h) / ".local" / "share" / "Ensoniq" / "EPS16emu";
#endif
    if (p.empty()) p = fs::temp_directory_path() / "EPS16emu";
    std::error_code ec;
    fs::create_directories(p, ec);
    return p.u8string();
}
