// Colours of the display (View > Colour): the lit segments of the VFD, and the accent of the
// panel and of the options page (the purple rules of the EPS-16 Plus panel), which follows the
// display colour.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

struct DisplayColour { const char *key, *name; uint32_t vfd, accent; };
static const DisplayColour DISPLAY_COLOURS[] = {   // (plain C++11: also included by the Objective-C++ menu code)
    { "cyan",   "Cyan (original)", 0x6ff5ea, 0x6c3a72 },
    { "red",    "Red",             0xff4b3e, 0x8e3a34 },
    { "yellow", "Yellow",          0xffe45a, 0x8c7c34 },
    { "green",  "Green",           0x6cff7e, 0x357e45 },
    { "blue",   "Blue",            0x5aa6ff, 0x34558e },
    { "pink",   "Pink",            0xff78c8, 0x8e3e74 },
    { "white",  "White",           0xf0f3f6, 0x8a8c90 },
    { "orange", "Orange",          0xffa040, 0x8e5e2a },
    { "purple", "Purple",          0xbc86ff, 0x6a46a0 },
};
static const int N_DISPLAY_COLOURS = (int)(sizeof DISPLAY_COLOURS / sizeof DISPLAY_COLOURS[0]);
static inline const DisplayColour &display_colour(int i) { return DISPLAY_COLOURS[i >= 0 && i < N_DISPLAY_COLOURS ? i : 0]; }
static inline int display_colour_index(const std::string &key) {
    for (int i = 0; i < N_DISPLAY_COLOURS; i++) if (key == DISPLAY_COLOURS[i].key) return i;
    return 0;
}
