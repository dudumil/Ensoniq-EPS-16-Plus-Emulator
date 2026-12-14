// Anti-aliased text for the options page (FreeSans atlases from ui_font.h), Latin-1 + UTF-8 input.
#pragma once
#include <SDL.h>
#include <string>
#include <cstdint>

struct UiFace;
class UiText {
public:
    enum Face { SMALL, BODY, BOLD, TITLE, LABEL, LABEL_MONO, N_FACES };   // LABEL: the floppy labels (Sylfaen or FreeSerif); LABEL_MONO: the EPS labels (condensed mono)
    bool init(SDL_Renderer *r);
    ~UiText();
    // draws with the top of the line at y; align 0 = left, 1 = centre, 2 = right; returns the width
    float draw(Face f, const std::string &utf8, float x, float y, uint32_t rgb, float spacing = 0, int align = 0, uint8_t alpha = 255);
    float width(Face f, const std::string &utf8, float spacing = 0) const;
    float line(Face f) const;
    float ascent(Face f) const;                       // (window units) top of the line to the baseline
    float em(Face f) const;                           // the face's size (window units)
    float cap(Face f) const;                          // the height of its capitals (window units)
    // shortens the text with "..." until it fits in w
    std::string fit(Face f, const std::string &utf8, float w, float spacing = 0) const;
    // small capitals, like the lettering of the panels: everything in capitals, the first letter
    // of each word a little bigger than the others (paths and file names are left as they are)
    bool caps = true;
private:
    SDL_Renderer *R = nullptr;
    SDL_Texture *tex[N_FACES] = {};
    // smaller copies of each face's glyphs (halved 1, 2 and 3 times, each glyph on its own with a gap):
    // text drawn far smaller than its atlas comes from the nearest one, so that it is not aliased
    // (linear filtering only looks at 4 texels); made once in init()
    static const int MIPS = 3;
    SDL_Texture *mip[N_FACES][MIPS] = {};
    SDL_Rect *mip_rect[N_FACES][MIPS] = {};
    void make_mips(int f, const uint32_t *px);
    static const UiFace *face(Face f);
};
