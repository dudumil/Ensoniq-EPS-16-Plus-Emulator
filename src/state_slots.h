// Save-state slots of the stand-alone program: 8 files in the "states" folder of the per-user
// settings folder (slot1.state .. slot8.state). Each holds the whole machine (Eps16::save_state).
#pragma once
#include <SDL.h>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace state_slots {

inline FILE *open_file(const std::string &utf8, const char *mode) {
#ifdef _WIN32
    std::wstring wm(mode, mode + std::char_traits<char>::length(mode));
    return _wfopen(std::filesystem::u8path(utf8).wstring().c_str(), wm.c_str());
#else
    return std::fopen(utf8.c_str(), mode);
#endif
}

inline std::string folder(const std::string &settings_dir) { return settings_dir + "states"; }

inline std::string path(const std::string &settings_dir, int slot) {      // slot 0..7
    return (std::filesystem::u8path(folder(settings_dir)) / ("slot" + std::to_string(slot + 1) + ".state")).u8string();
}

inline bool write(const std::string &file, const std::vector<uint8_t> &data) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(file).parent_path(), ec);
    const std::string tmp = file + ".tmp";               // (a crash while writing leaves the old state)
    FILE *f = open_file(tmp, "wb");
    if (!f) return false;
    bool ok = data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = std::fclose(f) == 0 && ok;
    if (!ok) { std::filesystem::remove(std::filesystem::u8path(tmp), ec); return false; }
    std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(file), ec);
    if (ec) {                                            // (a rename over an existing file may fail on Windows)
        std::filesystem::remove(std::filesystem::u8path(file), ec);
        ec.clear();
        std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(file), ec);
    }
    return !ec;
}

inline bool read(const std::string &file, std::vector<uint8_t> &data) {
    FILE *f = open_file(file, "rb");
    if (!f) return false;
    data.clear();
    uint8_t buf[65536]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    return !data.empty();
}

// "Slot 3  -  2026-12-10 14:32" (the file's time) or "Slot 3  (empty)"
inline std::string label(const std::string &settings_dir, int slot, bool *used = nullptr) {
    std::error_code ec;
    const auto p = std::filesystem::u8path(path(settings_dir, slot));
    const auto t = std::filesystem::last_write_time(p, ec);
    const bool there = !ec && std::filesystem::exists(p, ec);
    if (used) *used = there;
    std::string s = "Slot " + std::to_string(slot + 1);
    if (!there) return s + "  (empty)";
    const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        t - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    std::time_t tt = std::chrono::system_clock::to_time_t(sys);
    char b[32] = "";
    if (std::tm *lt = std::localtime(&tt)) std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", lt);
    return s + "  -  " + b;
}

inline void open_folder(const std::string &settings_dir) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(folder(settings_dir)), ec);
#if SDL_VERSION_ATLEAST(2, 0, 14)
    std::string url = "file://";
#ifdef _WIN32
    url += "/";
#endif
    for (char c : folder(settings_dir)) {
        if (c == '\\') url += '/'; else if (c == ' ') url += "%20"; else url += c;
    }
    SDL_OpenURL(url.c_str());
#endif
}

} // namespace state_slots
