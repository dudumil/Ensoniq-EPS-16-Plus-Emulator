// Pictures of the user's own drawn over the rack panel (faceplate/logos.png next to the program
// or in the settings folder): a PNG with transparency, stretched over the top of the window
// (the rack, 1400 x 398 window units: draw it at 2800 x 796 or larger for a sharp result; it is
// shrunk to the window's real pixel size with an area filter). It is read
// again when the file changes, so it can be edited while the emulator runs.
#pragma once
#include <SDL.h>
#include <string>
#include <vector>

class Faceplate {
public:
    void set_paths(std::vector<std::string> candidates) { paths = std::move(candidates); }
    // checks the file (at most every second) and draws the picture into dst, if there is one
    void draw(SDL_Renderer *R, const SDL_Rect &dst);
    ~Faceplate();
private:
    std::vector<std::string> paths;
    std::string loaded;            // the file the texture comes from
    long long stamp = 0;           // its modification time when it was read
    uint32_t checked = 0;
    SDL_Texture *tex = nullptr;
    std::vector<uint32_t> argb; int pw = 0, ph = 0;   // the picture, for the copy at the window's pixel size
    SDL_Texture *fit = nullptr; int fit_w = 0, fit_h = 0;
    void reload(SDL_Renderer *R);
};
