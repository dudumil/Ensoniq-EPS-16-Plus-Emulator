// "This program is free": a box over the window the first time each version is started, on every system
// (the Windows and macOS installers and the Linux install.sh say it too). OK, Enter or Esc closes it.
#pragma once
#include <SDL.h>
#include <string>
#include "ui_text.h"

class FreeNotice {
public:
    static constexpr const char *SHORT_TEXT = "Free and open source  -  if you paid for it, ask for your money back";
    bool open = false;
    // true if the box took the event
    bool event(const SDL_Event &e) {
        if (!open) return false;
        switch (e.type) {
        case SDL_MOUSEBUTTONDOWN:
            if (e.button.button == SDL_BUTTON_LEFT) {
                if (in(ok, e.button.x, e.button.y)) open = false;
                else if (in(page, e.button.x, e.button.y)) SDL_OpenURL(APP_URL);
            }
            return true;
        case SDL_KEYDOWN:
            if (e.key.keysym.sym == SDLK_ESCAPE || e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) open = false;
            return true;
        case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_MOUSEWHEEL: case SDL_TEXTINPUT: return true;
        default: return false;
        }
    }
    void draw(SDL_Renderer *R, UiText &ui, int w, int h, uint32_t accent) {
        if (!open) return;
        const int bw = 760, bh = 250, x = (w - bw) / 2, y = (h - bh) / 2, cx = w / 2;
        auto fill = [&](int fx, int fy, int fw, int fh, uint32_t c, uint8_t a = 255) {
            SDL_SetRenderDrawBlendMode(R, a < 255 ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(R, (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, a);
            SDL_Rect r{ fx, fy, fw, fh }; SDL_RenderFillRect(R, &r);
        };
        fill(0, 0, w, h, 0, 165);
        fill(x - 3, y - 3, bw + 6, bh + 6, 0x050506); fill(x, y, bw, bh, 0x232427); fill(x, y, bw, 4, accent);
        auto line = [&](UiText::Face f, const char *t, int dy, uint32_t c) { ui.draw(f, t, (float)cx, (float)(y + dy), c, 0, 1); };
        line(UiText::TITLE, "This software is free and open source", 28, 0xf2f3f5);
        line(UiText::BOLD, "If you paid for it, you were scammed and should demand your money back.", 74, 0xffc060);
        line(UiText::BODY, "Download it at no cost from:", 112, 0xd2d3d5);
        line(UiText::BODY, APP_URL, 134, 0xd2d3d5);
        page = { cx - 190, y + 184, 230, 36 }; ok = { cx + 60, y + 184, 130, 36 };
        const SDL_Rect *b[2] = { &page, &ok };
        for (int k = 0; k < 2; k++) {
            fill(b[k]->x, b[k]->y, b[k]->w, b[k]->h, k ? accent : 0x3a3b40);
            ui.draw(UiText::BODY, k ? "OK" : "Open the download page", b[k]->x + b[k]->w / 2.0f, b[k]->y + (b[k]->h - ui.line(UiText::BODY)) / 2.0f, 0xffffff, 0, 1);
        }
    }
private:
    SDL_Rect ok{ 0, 0, 0, 0 }, page{ 0, 0, 0, 0 };
    static bool in(const SDL_Rect &r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }
};
