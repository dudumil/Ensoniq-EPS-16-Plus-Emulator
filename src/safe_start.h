// Safe start: settings that make an audio or MIDI driver crash or hang must not keep the program
// from opening again. A marker file is written in the settings folder before the devices open (at
// start, and on Options > Apply) and removed once the program has run for a few seconds with them,
// and when it closes. If it is still there at the next start, that start (or Apply) never got that
// far: the audio and MIDI settings go back to the defaults (the old settings file is kept as
// <name>.before-safe-mode) and the program says so. --safe-mode does the same on purpose.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

struct SafeStart {
    std::string marker;
    bool armed = false;
    uint32_t armed_at = 0;
    static constexpr uint32_t SETTLE_MS = 8000;      // running this long with the devices open = fine

    void init(const std::string &settings_dir) { marker = settings_dir + "starting.lock"; }
    bool previous_failed() const {
        std::error_code ec;
        return !marker.empty() && std::filesystem::exists(std::filesystem::u8path(marker), ec);
    }
    void arm(const char *what, uint32_t now) {
        if (marker.empty()) return;
        std::ofstream f(std::filesystem::u8path(marker), std::ios::trunc);
        f << "opening the audio and MIDI devices (" << what << ")\n";
        armed = true; armed_at = now;
    }
    void disarm() {
        if (marker.empty()) return;
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(marker), ec);
        armed = false;
    }
    void tick(uint32_t now) { if (armed && now - armed_at > SETTLE_MS) disarm(); }
    // keeps a copy of the settings file before they are reset
    static void keep_copy(const std::string &cfg_path) {
        std::error_code ec;
        std::filesystem::copy_file(std::filesystem::u8path(cfg_path), std::filesystem::u8path(cfg_path + ".before-safe-mode"),
                                   std::filesystem::copy_options::overwrite_existing, ec);
    }
};
