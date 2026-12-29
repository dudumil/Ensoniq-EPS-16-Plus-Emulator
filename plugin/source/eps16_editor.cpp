#include "display_colours.h"
#include "eps16_editor.h"
#include "efe_disk.h"
#include "floppy_page.h"
#include "scsi_page.h"
#include "ui_text.h"
#include "panel_keys.h"
#include <SDL.h>
#include <new>
#include "vstgui/lib/platform/iplatformbitmap.h"
#include "vstgui/lib/platform/iplatformframe.h"
#include "vstgui/lib/cfileselector.h"
#include <cstring>
#include <string>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <functional>
#include <filesystem>

namespace Eps16Vst {

using namespace VSTGUI;

static uint32_t now_ms() {
    using namespace std::chrono;
    return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// disk images (.img, Giebler .ede/.eda, SCSI images) go in the drive / on the SCSI bus; instrument
// files (.efe/.efa) given together go on one temporary floppy
static void put_in_drive(Plugin *plug, const std::vector<std::string> &files) {
    std::vector<std::string> efes;
    for (auto &f : files) { if (efe::is_single_file(f)) efes.push_back(f); else plug->engine().insert_disk(f); }
    if (!efes.empty()) plug->engine().insert_files(efes);
}

// ------------------------------------------------------------------ drop target
class RackDrop : public NonAtomicReferenceCounted, public DropTargetAdapter {
public:
    explicit RackDrop(Plugin *p) : plug(p) {}
    DragOperation onDragEnter(DragEventData d) override { return has_file(d) ? DragOperation::Copy : DragOperation::None; }
    DragOperation onDragMove(DragEventData d) override { return has_file(d) ? DragOperation::Copy : DragOperation::None; }
    bool onDrop(DragEventData d) override {
        bool any = false;
        std::vector<std::string> files;
        for (uint32_t i = 0; i < d.drag->getCount(); i++) {
            const void *buf = nullptr; IDataPackage::Type t;
            d.drag->getData(i, buf, t);
            if (t != IDataPackage::kFilePath || !buf) continue;
            files.push_back((const char *)buf);
            any = true;
        }
        put_in_drive(plug, files);
        return any;
    }
private:
    static bool has_file(DragEventData d) {
        for (uint32_t i = 0; d.drag && i < d.drag->getCount(); i++) if (d.drag->getDataType(i) == IDataPackage::kFilePath) return true;
        return false;
    }
    Plugin *plug;
};

// ------------------------------------------------------------------ rack view
class RackView : public CView {
public:
    RackView(const CRect &r, Plugin *p, int render_px) : CView(r), plug(p) {
        drop = makeOwned<RackDrop>(p);
        set_resolution(render_px);
    }
    bool ready() const { return off && off->ok() && bmp && bmp->getPlatformBitmap(); }
    int resolution() const { return off ? off->width() : 0; }
    // the panel drawn again at render_px pixels wide (for the view's new size)
    void set_resolution(int render_px) {
        const CRect r = getViewSize();
        off = std::make_unique<RackOffscreen>(render_px);
        bmp = makeOwned<CBitmap>(CPoint(r.getWidth(), r.getHeight()), (double)render_px / r.getWidth());
        last_key.clear();
        invalid();
    }
    // a new place / size: the same pixels shown at the new size until set_resolution()
    void place(const CRect &r) {
        const CRect o = getViewSize();
        setViewSize(r); setMouseableArea(r);
        if (off && (o.getWidth() != r.getWidth() || o.getHeight() != r.getHeight())) {
            bmp = makeOwned<CBitmap>(CPoint(r.getWidth(), r.getHeight()), (double)off->width() / r.getWidth());
            if (ready() && off->height() > 0) copy_pixels(0, 0, off->width(), off->height());
        }
        invalid();
    }

    void update(const EngineSnapshot &snap) {
        if (!ready()) return;
        bool held[64] = {};
        if (held_button >= 0 && held_button < 64) held[held_button] = true;
        if (arrows_both) held[10] = held[11] = true;
        if (rec_latched) held[3] = true;
        if (key_down) for (int i = 0; i < 64; i++) if (key_down(i)) held[i] = true;   // (the computer keyboard)
        RackState rs;
        rs.panel = &snap.panel; rs.ticks = now_ms(); rs.held = held;
        rs.volume = (float)volume_value(); rs.data = (float)data;
        rs.disk = snap.disk; rs.drive_busy = snap.drive_busy; rs.scsi_activity = snap.scsi_activity; rs.scsi_writes = snap.scsi_writes;
        rs.power_held = power_held;
        // draw only when something visible changed (the panel is drawn by the software renderer)
        {
            const uint32_t t = rs.ticks;
            if (snap.scsi_activity != seen_scsi || snap.scsi_writes != seen_scsiw) { seen_scsi = snap.scsi_activity; seen_scsiw = snap.scsi_writes; scsi_t = t; }
            uint64_t hb = 0;
            for (int i = 0; i < 64; i++) if (held[i]) hb |= 1ull << i;
            char k[256];
            snprintf(k, sizeof k, "%llu %u %llx %.4f %.4f %d %d %u %d %d", (unsigned long long)snap.panel.updates, (t / 250) & 1, (unsigned long long)hb,
                     rs.volume, rs.data, (int)snap.disk, (int)snap.drive_busy, t - scsi_t < 1500 ? t / 25 : 0, (int)power_held, plug->engine().colour());
            size_t n = strlen(k);
            (void)n;
            std::string key = k;                 // (and the display itself)
            const Panel &pn = snap.panel;
            key.append(pn.disp, Panel::COLS);
            key.append((const char *)pn.attr, Panel::COLS);
            key.append((const char *)pn.ind, 16); key.append((const char *)pn.ind2, 16); key.append((const char *)pn.ind3, 16);
            key += std::to_string(pn.meter) + "," + std::to_string(pn.meter_a) + "," + std::to_string(pn.meter_peak);
            if (last_key == key) return;
            last_key = key;
        }
        { const DisplayColour &dc = display_colour(plug->engine().colour()); off->set_colour(dc.vfd, dc.accent); }
        // only what changed is drawn again, copied, and invalidated
        if (!off->render(rs)) return;
        const SDL_Rect d = off->dirty();
        copy_pixels(d.x, d.y, d.w, d.h);
        const CRect v = getViewSize();
        const double sc = v.getWidth() / (double)off->width();
        CRect inv(v.left + std::floor(d.x * sc) - 1, v.top + std::floor(d.y * sc) - 1, v.left + std::ceil((d.x + d.w) * sc) + 1, v.top + std::ceil((d.y + d.h) * sc) + 1);
        invalidRect(inv);
    }

    void draw(CDrawContext *ctx) override {
        if (bmp) bmp->draw(ctx, getViewSize());
        setDirty(false);
    }

    void onMouseDownEvent(MouseDownEvent &e) override {
        CPoint p = to_px(e.mousePosition);
        RackUI &ui = off->ui();
        int bi = ui.button_at((int)p.x, (int)p.y);
        Eps16Engine &eng = plug->engine();
        if (!e.buttonState.isLeft()) {
            // right click on an arrow = both arrows: the OS jumps to the middle of the range
            if (e.buttonState.isRight() && (bi == 10 || bi == 11)) {
                arrows_both = true; eng.button(10, true); eng.button(11, true); e.consumed = true;
            }
            return;
        }
        if (bi == 3) { rec_latched = !rec_latched; eng.button(3, rec_latched); }   // RECORD latches
        else if (bi >= 0) { held_button = bi; eng.button(bi, true); }
        else {
            RackUI::Area a = ui.area_at((int)p.x, (int)p.y);
            if (a == RackUI::POWER) { power_held = true; power_t = now_ms(); }
            else if (a == RackUI::EJECT) eng.eject_disk();
            else if (a == RackUI::DRIVE) { if (on_drive) on_drive(); }
            else if (hit(ui.volume_slider(), p)) { drag = 1; drag_to(p); }
            else if (hit(ui.data_slider(), p)) { drag = 2; drag_to(p); }
        }
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent &e) override {
        if (drag) { drag_to(to_px(e.mousePosition)); e.consumed = true; }
    }
    void onMouseUpEvent(MouseUpEvent &e) override {
        Eps16Engine &eng = plug->engine();
        if (power_held) {
            power_held = false;
            if (now_ms() - power_t >= 700) eng.power_reset();
        }
        if (arrows_both) { eng.button(11, false); eng.button(10, false); arrows_both = false; }
        if (held_button >= 0) { eng.button(held_button, false); held_button = -1; }
        drag = 0;
        e.consumed = true;
    }
    void onMouseCancelEvent(MouseCancelEvent &e) override {
        if (held_button >= 0) { plug->engine().button(held_button, false); held_button = -1; }
        drag = 0; power_held = false;
        e.consumed = true;
    }
    void onMouseWheelEvent(MouseWheelEvent &e) override {      // wheel = up / down arrows
        if (e.deltaY == 0) return;
        int idx = e.deltaY > 0 ? 10 : 11;
        plug->engine().button(idx, true); plug->engine().button(idx, false);
        e.consumed = true;
    }
    SharedPointer<IDropTarget> getDropTarget() override { return drop; }

    std::function<void()> on_drive;
    std::function<bool(int)> key_down;      // a button held by the computer keyboard
    std::function<void()> on_leave;         // the window lost the keyboard
    void key_pressed(int b) { if (b == 3) rec_latched = false; }      // (the Record key takes over from a latched Record)
    void looseFocus() override { if (on_leave) on_leave(); CView::looseFocus(); }
    bool wantsWindowActiveStateChangeNotification() const override { return true; }
    void onWindowActivate(bool active) override { if (!active && on_leave) on_leave(); }

private:
    double volume_value() { return plug->getParamNormalized(kVolume); }
    CPoint to_px(CPoint where) const {
        CPoint p = where - getViewSize().getTopLeft();
        double k = (double)off->width() / getViewSize().getWidth();
        return CPoint(p.x * k, p.y * k);
    }
    static bool hit(const RackUI::Slider &s, CPoint p) {
        double m = s.w;                      // the knob overhangs the travel
        return p.x >= s.x - 4 && p.x < s.x + s.w + 4 && p.y >= s.y - m && p.y < s.y + s.h + m;
    }
    void drag_to(CPoint p) {
        RackUI::Slider s = drag == 1 ? off->ui().volume_slider() : off->ui().data_slider();
        double v = 1.0 - (p.y - s.y) / s.h;
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        if (drag == 1) plug->edit_volume(v), plug->engine().analog(Eps16::AN_VOLUME, (uint16_t)(v * 1023));
        else { data = v; plug->engine().analog(Eps16::AN_DATA, (uint16_t)(280 + v * (1020 - 280))); }   // (the top of the OS's scale, see sdl_main)
    }
    void copy_pixels(int x0, int y0, int cw, int ch) {
        auto pb = bmp->getPlatformBitmap();
        auto acc = pb->lockPixels(true);
        if (!acc) return;
        uint8_t *dst = acc->getAddress();
        uint32_t bpr = acc->getBytesPerRow();
        int w = std::min<int>(off->width(), (int)pb->getSize().x), h = std::min<int>(off->height(), (int)pb->getSize().y);
        auto fmt = acc->getPixelFormat();
        const int xe = std::min(w, x0 + cw), ye = std::min(h, y0 + ch);
        for (int y = std::max(0, y0); y < ye; y++) {
            const uint32_t *src = (const uint32_t *)((const uint8_t *)off->pixels() + (size_t)y * off->pitch());
            uint8_t *d = dst + (size_t)y * bpr;
            d += (size_t)std::max(0, x0) * 4;
            for (int x = std::max(0, x0); x < xe; x++, d += 4) {
                uint32_t c = src[x];
                uint8_t r = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c, a = 255;
                switch (fmt) {
                case IPlatformBitmapPixelAccess::kARGB: d[0] = a; d[1] = r; d[2] = g; d[3] = b; break;
                case IPlatformBitmapPixelAccess::kRGBA: d[0] = r; d[1] = g; d[2] = b; d[3] = a; break;
                case IPlatformBitmapPixelAccess::kABGR: d[0] = a; d[1] = b; d[2] = g; d[3] = r; break;
                case IPlatformBitmapPixelAccess::kBGRA: d[0] = b; d[1] = g; d[2] = r; d[3] = a; break;
                }
            }
        }
    }

    Plugin *plug;
    std::unique_ptr<RackOffscreen> off;
    SharedPointer<CBitmap> bmp;
    SharedPointer<RackDrop> drop;
    int held_button = -1, drag = 0;
    bool rec_latched = false, power_held = false, arrows_both = false;
    uint32_t power_t = 0;
    double data = 0.5;
    std::string last_key;                 // what the last drawing showed
    uint32_t seen_scsi = 0, seen_scsiw = 0, scsi_t = 0;
};

// ------------------------------------------------------------------ tabs
class TabBar : public CView {
public:
    TabBar(const CRect &r, std::function<void(int)> f, std::function<void()> k) : CView(r), pick(std::move(f)), toggle_keys(std::move(k)) {}
    void set(int t) { if (t != sel) { sel = t; invalid(); } }
    void set_keys(bool on) { if (on != keys) { keys = on; invalid(); } }
    void set_accent(uint32_t a) { if (a != accent) { accent = a; invalid(); } }
    void draw(CDrawContext *ctx) override {
        const CRect v = getViewSize();
        ctx->setFillColor(CColor(24, 25, 28));
        ctx->drawRect(v, kDrawFilled);
        const double tw = std::min(150.0, v.getWidth() / 4.2), h = v.getHeight();
        auto font = makeOwned<CFontDesc>(*kNormalFont);
        font->setSize(std::max(9.0, h * 0.42));
        ctx->setFont(font);
        for (int i = 0; i < 3; i++) {
            CRect r(v.left + 8 + i * (tw + 4), v.top + 3, v.left + 8 + i * (tw + 4) + tw, v.bottom);
            const bool on = i == sel, hov = i == hover;
            ctx->setFillColor(on ? CColor(47, 49, 54) : hov ? CColor(36, 38, 42) : CColor(30, 31, 35));
            ctx->drawRect(r, kDrawFilled);
            if (on) {
                ctx->setFillColor(CColor((accent >> 16) & 255, (accent >> 8) & 255, accent & 255));
                ctx->drawRect(CRect(r.left, r.top, r.right, r.top + std::max(2.0, h * 0.08)), kDrawFilled);
            }
            ctx->setFontColor(on ? CColor(235, 238, 242) : CColor(150, 154, 160));
            ctx->drawString(NAMES[i], r, kCenterText, true);
        }
        draw_keys(ctx);
        setDirty(false);
    }
    void onMouseDownEvent(MouseDownEvent &e) override {
        const int t = tab_at(e.mousePosition);
        if (t == KEYS) { if (toggle_keys) toggle_keys(); }
        else if (t >= 0 && pick) pick(t);
        e.consumed = true;
    }
    void onMouseMoveEvent(MouseMoveEvent &e) override { const int t = tab_at(e.mousePosition); if (t != hover) { hover = t; invalid(); } }
    void onMouseExitEvent(MouseExitEvent &e) override { if (hover >= 0) { hover = -1; invalid(); } e.consumed = true; }
private:
    enum { KEYS = 101 };
    // the computer keyboard works the panel: on / off (off: the keys are left to the host)
    CRect keys_rect() const {
        const CRect v = getViewSize();
        const double w = std::min(130.0, v.getWidth() / 5.6), r = getViewSize().right - 8;
        return CRect(r - w, v.top + 3, r, v.bottom);
    }
    void draw_keys(CDrawContext *ctx) {
        const CRect k = keys_rect();
        ctx->setFillColor(hover == KEYS ? CColor(36, 38, 42) : CColor(30, 31, 35));
        ctx->drawRect(k, kDrawFilled);
        ctx->setFontColor(keys ? CColor((accent >> 16) & 255, (accent >> 8) & 255, accent & 255) : CColor(150, 154, 160));
        ctx->drawString(keys ? "Keyboard: on" : "Keyboard: off", k, kCenterText, true);
    }
    int tab_at(CPoint p) const {
        const CRect v = getViewSize();
        const CRect k = keys_rect();
        if (p.x >= k.left && p.x < k.right) return KEYS;
        const double tw = std::min(150.0, v.getWidth() / 4.2);
        for (int i = 0; i < 3; i++) if (p.x >= v.left + 8 + i * (tw + 4) && p.x < v.left + 8 + i * (tw + 4) + tw) return i;
        return -1;
    }
    static constexpr const char *NAMES[3] = { "Panel", "Floppy disks", "SCSI drives" };
    std::function<void(int)> pick;
    std::function<void()> toggle_keys;
    bool keys = true;
    int sel = 0, hover = -1;
    uint32_t accent = 0x3fa9f5;
};

// ------------------------------------------------------------------ the Floppy and SCSI pages
// The stand-alone program's pages, drawn off screen (1400 units wide, as its window) and shown as a bitmap.
class PageView : public CView {
public:
    static constexpr int LW = 1400;           // the page's width in its own units
    PageView(const CRect &r, Plugin *p, Editor *e) : CView(r), plug(p), ed(e) { sp.machine = "EPS-16 Plus"; }
    ~PageView() override { drop_renderer(); }
    void set_tab(int t) { tab = t; dirty = true; }
    void set_resolution(int px) {
        const CRect r = getViewSize();
        if (px == pw && rend) return;
        drop_renderer();
        pw = px; ph = std::max(1, (int)std::lround(px * r.getHeight() / r.getWidth()));
        surface = SDL_CreateRGBSurfaceWithFormat(0, pw, ph, 32, SDL_PIXELFORMAT_ARGB8888);
        if (surface) rend = SDL_CreateSoftwareRenderer(surface);
        if (rend) { SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_BLEND); if (!ui.init(rend)) { SDL_DestroyRenderer(rend); rend = nullptr; } }
        bmp = makeOwned<CBitmap>(CPoint(r.getWidth(), r.getHeight()), (double)pw / r.getWidth());
        dirty = true;
    }
    int resolution() const { return pw; }
    void place(const CRect &r) {
        setViewSize(r); setMouseableArea(r);
        if (bmp) bmp = makeOwned<CBitmap>(CPoint(r.getWidth(), r.getHeight()), (double)pw / r.getWidth());
        dirty = true; invalid();
    }
    // the folders (the project's choice, else the stand-alone program's), the bus, the drive: drawn again when needed
    void update(const EngineSnapshot &snap) {
        if (!rend || !isVisible()) return;
        const Eps16Engine::Folders f = plug->engine().folders();
        const std::string fd = !plug->floppy_folder.empty() ? plug->floppy_folder : f.floppy;
        const std::string sd = !plug->scsi_folder.empty() ? plug->scsi_folder : !f.scsi_library.empty() ? f.scsi_library : f.scsi_drives;
        if (tab == 1 && fp.folder() != fd && !fd.empty()) fp.set_folder(fd);
        if (tab == 2 && sp.folder() != sd && !sd.empty()) sp.set_folder(sd);
        fp.set_labels_folder(f.labels); sp.set_labels_folder(f.labels);
        fp.label_style = 1;
        std::map<std::string, int> types = f.scsi_type;
        const std::vector<int> ty = plug->engine().scsi_types();
        for (int i = 0; i < 8 && i < (int)ty.size(); i++) if (!snap.bus[i].empty()) { if (ty[i] >= 0) types[snap.bus[i]] = ty[i]; else types.erase(snap.bus[i]); }
        sp.set_types(types);
        std::string key = std::to_string(tab) + "|" + snap.floppy;
        for (auto &b : snap.bus) key += "|" + b;
        const uint32_t t = now_ms();
        if (key != last_key || t - drawn_at > 400) dirty = true;     // (and now and then: the scans, the cards' pictures)
        if ((tab == 1 && fp.animating()) || (tab == 2 && sp.animating())) dirty = true;   // (gliding to a scroll position)
        if (!dirty) return;
        last_key = key; drawn_at = t; dirty = false;
        render(snap);
    }
    void draw(CDrawContext *ctx) override { if (bmp) bmp->draw(ctx, getViewSize()); setDirty(false); }

    void onMouseDownEvent(MouseDownEvent &e) override {
        e.consumed = true;
        if (!e.buttonState.isLeft()) return;
        const CPoint p = to_page(e.mousePosition);
        Eps16Engine &eng = plug->engine();
        if (tab == 1) {
            std::string path;
            switch (fp.click((int)p.x, (int)p.y, path)) {
            case FloppyPage::INSERT: eng.insert_disk(path); break;
            case FloppyPage::EJECT: eng.eject_disk(); break;
            case FloppyPage::CLOSE: if (on_close) on_close(); break;
            case FloppyPage::CHOOSE_FOLDER: choose_folder(true); break;
            default: break;
            }
        } else if (tab == 2) {
            std::string path; int id = -1;
            switch (sp.click((int)p.x, (int)p.y, path, id)) {
            case ScsiPage::MOUNT: eng.mount_scsi(id, path, sp.mount_type()); break;
            case ScsiPage::UNMOUNT: eng.unmount_scsi(id); break;
            case ScsiPage::CLOSE: if (on_close) on_close(); break;
            case ScsiPage::CHOOSE_FOLDER: choose_folder(false); break;
            default: break;
            }
        }
        dirty = true;
    }
    void onMouseMoveEvent(MouseMoveEvent &e) override {
        const CPoint p = to_page(e.mousePosition);
        if ((int)p.x != mx || (int)p.y != my) { mx = (int)p.x; my = (int)p.y; dirty = true; }
    }
    void onMouseExitEvent(MouseExitEvent &e) override { mx = my = -1; dirty = true; e.consumed = true; }
    void onMouseWheelEvent(MouseWheelEvent &e) override {
        if (e.deltaY == 0) return;
        // notches; a trackpad's are pixels / 10: about the page's pixels (half a row, ~110 units, a notch)
        const double n = (e.flags & MouseWheelEvent::PreciseDeltas) ? e.deltaY * 10 / 110 : e.deltaY;
        const float dy = (float)std::clamp(n, -4.0, 4.0);
        if (tab == 1) fp.wheel(dy); else if (tab == 2) sp.wheel(dy);
        dirty = true; e.consumed = true;
    }
    // the page's keys, as in the stand-alone program: true = used
    bool key(VirtualKey v) {
        SDL_Keycode k = 0;
        switch (v) {
        case VirtualKey::Escape:
            if (tab == 2 && sp.chooser_open()) sp.close_chooser(); else if (on_close) on_close();
            dirty = true;
            return true;
        case VirtualKey::Up: k = SDLK_UP; break;
        case VirtualKey::Down: k = SDLK_DOWN; break;
        case VirtualKey::PageUp: k = SDLK_PAGEUP; break;
        case VirtualKey::PageDown: k = SDLK_PAGEDOWN; break;
        case VirtualKey::Home: k = SDLK_HOME; break;
        case VirtualKey::End: k = SDLK_END; break;
        case VirtualKey::F5: k = SDLK_F5; break;
        default: return false;
        }
        if (tab == 1) fp.key(k); else sp.key(k);
        dirty = true;
        return true;
    }
    std::function<void()> on_close;

private:
    CPoint to_page(CPoint where) const {
        const CRect v = getViewSize();
        const double k = LW / v.getWidth();
        return CPoint((where.x - v.left) * k, (where.y - v.top) * k);
    }
    int page_h() const { return (int)std::lround(ph * (double)LW / pw); }
    void choose_folder(bool floppy) {
        CFrame *frame = getFrame();
        CNewFileSelector *sel = frame ? CNewFileSelector::create(frame, CNewFileSelector::kSelectDirectory) : nullptr;
        if (!sel) return;
        sel->setTitle(floppy ? "Floppy disk images folder" : "SCSI drive images folder");
        Plugin *pl = plug;
        sel->run([pl, floppy](CNewFileSelector *fs) {
            if (fs->getNumSelectedFiles() < 1) return;
            if (const char *d = fs->getSelectedFile(0)) (floppy ? pl->floppy_folder : pl->scsi_folder) = d;
        });
        sel->forget();
        dirty = true;
    }
    void render(const EngineSnapshot &snap) {
        const float sc = (float)pw / LW;
        SDL_RenderSetScale(rend, 1, 1);
        SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(rend, 0x1e, 0x1f, 0x22, 255);
        SDL_RenderClear(rend);
        SDL_SetRenderDrawBlendMode(rend, SDL_BLENDMODE_BLEND);
        SDL_RenderSetScale(rend, sc, sc);
        const uint32_t accent = display_colour(plug->engine().colour()).accent;
        const SDL_Rect area{ 24, 12, LW - 48, page_h() - 24 };
        if (tab == 1) fp.draw(rend, ui, area, snap.floppy, accent, mx, my);
        else if (tab == 2) sp.draw(rend, ui, area, snap.bus, 3, accent, mx, my);
        SDL_RenderPresent(rend);
        // into the bitmap
        auto pb = bmp ? bmp->getPlatformBitmap() : nullptr;
        if (!pb) return;
        auto acc = pb->lockPixels(true);
        if (!acc) return;
        uint8_t *dst = acc->getAddress();
        const uint32_t bpr = acc->getBytesPerRow();
        const int w = std::min<int>(pw, (int)pb->getSize().x), h = std::min<int>(ph, (int)pb->getSize().y);
        const auto fmt = acc->getPixelFormat();
        for (int y = 0; y < h; y++) {
            const uint32_t *src = (const uint32_t *)((const uint8_t *)surface->pixels + (size_t)y * surface->pitch);
            uint8_t *d = dst + (size_t)y * bpr;
            for (int x = 0; x < w; x++, d += 4) {
                const uint32_t c = src[x];
                const uint8_t r = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c, a = 255;
                switch (fmt) {
                case IPlatformBitmapPixelAccess::kARGB: d[0] = a; d[1] = r; d[2] = g; d[3] = b; break;
                case IPlatformBitmapPixelAccess::kRGBA: d[0] = r; d[1] = g; d[2] = b; d[3] = a; break;
                case IPlatformBitmapPixelAccess::kABGR: d[0] = a; d[1] = b; d[2] = g; d[3] = r; break;
                case IPlatformBitmapPixelAccess::kBGRA: d[0] = b; d[1] = g; d[2] = r; d[3] = a; break;
                }
            }
        }
        acc = nullptr;
        invalid();
    }
    void drop_renderer() {
        if (rend) { fp.release_textures(); sp.release_textures(); }
        ui.~UiText(); new (&ui) UiText();
        if (rend) SDL_DestroyRenderer(rend);
        if (surface) SDL_FreeSurface(surface);
        rend = nullptr; surface = nullptr;
    }

    Plugin *plug;
    Editor *ed;
    FloppyPage fp;
    ScsiPage sp;
    UiText ui;
    SDL_Surface *surface = nullptr;
    SDL_Renderer *rend = nullptr;
    SharedPointer<CBitmap> bmp;
    int tab = 0, pw = 0, ph = 0, mx = -1, my = -1;
    bool dirty = true;
    std::string last_key;
    uint32_t drawn_at = 0;
};

// ------------------------------------------------------------------ editor

static int rack_height() {
    static int h = 0;
    if (!h) { RackUI r((float)Editor::W); h = (int)(r.height() + RackUI::OY * Editor::W / 1400.0f + 2); }
    return h;
}

// sizes: the tabs and the panel, in the panel's proportions, from half to three times the default width
static int total_height() { return rack_height() + Editor::BAR; }
static int height_for(int w) { return (int)std::lround(w * (double)total_height() / Editor::W); }
static int clamp_width(int w) { return std::clamp(w, Editor::W / 2, Editor::W * 3); }

Editor::Editor(Plugin *p) : VSTGUIEditor(p), plug(p) {
    const int w = plug->editor_width ? clamp_width(plug->editor_width) : W;
    ViewRect vr(0, 0, w, height_for(w));
    setRect(vr);
}

tresult PLUGIN_API Editor::canResize() { return kResultTrue; }

tresult PLUGIN_API Editor::checkSizeConstraint(ViewRect *r) {
    if (!r) return kInvalidArgument;
    // the side that moved the most decides the size; the other follows the panel's proportions
    const ViewRect cur = getRect();
    int w = r->getWidth(), h = r->getHeight();
    if (std::abs(h - cur.getHeight()) * W > std::abs(w - cur.getWidth()) * total_height())
        w = (int)std::lround(h * (double)W / total_height());
    w = clamp_width(w);
    r->right = r->left + w; r->bottom = r->top + height_for(w);
    return kResultTrue;
}

tresult PLUGIN_API Editor::onSize(ViewRect *r) {
    tresult res = VSTGUIEditor::onSize(r);
    if (r) layout(r->getWidth(), r->getHeight());
    return res;
}

// the panel fitted in the frame (centred, if the host gave other proportions), its pixels
// redrawn at the new size a moment after the last change
void Editor::layout(int fw, int fh) {
    if (!rack || fw <= 0 || fh <= 0) return;
    const double s = std::min(fw / (double)W, fh / (double)total_height());
    const double w = W * s, h = total_height() * s, bar = BAR * s;
    const double x0 = (fw - w) / 2, y0 = (fh - h) / 2;
    if (tabs) { CRect tr(x0, y0, x0 + w, y0 + bar); tabs->setViewSize(tr); tabs->setMouseableArea(tr); tabs->invalid(); }
    const CRect rr(x0, y0 + bar, x0 + w, y0 + h);
    rack->place(rr);
    if (page) page->place(rr);
    if (status) { CRect st(rr.left + 10, rr.bottom - 30, rr.right - 10, rr.bottom - 8); status->setViewSize(st); status->setMouseableArea(st); }
    plug->editor_width = (int)std::lround(w);
    shown_w = w;
    want_px = render_px_for(w);
    want_page_px = page_px_for(w);
    resized_at = now_ms();
}

// The bitmaps are shown pixel for pixel on the screen, or the panel's at exactly 2:1 (where the
// host's scaling of a bitmap by any other ratio, with only 4 pixels to each one, would make small
// text and fine lines jagged). The pages are drawn whole each time: at most 2000 pixels wide.
double Editor::screen_scale() const {
    const double s = frame ? frame->getScaleFactor() : 1.0;
    return s >= 0.5 && s <= 8 ? s : 1.0;
}
int Editor::render_px_for(double w) const {
    const double s = screen_scale();
    return std::clamp((int)std::lround(w * s * (s < 1.5 ? 2 : 1)), W, 5600);
}
int Editor::page_px_for(double w) const { return std::clamp((int)std::lround(w * screen_scale()), 600, 2000); }

Editor::~Editor() = default;

bool PLUGIN_API Editor::open(void *parent, const PlatformType &type) {
    if (frame) return false;
    const ViewRect vr = getRect();
    const int fw = vr.getWidth(), fh = vr.getHeight();
    CRect size(0, 0, fw, fh);
    frame = new CFrame(size, this);
    frame->setBackgroundColor(CColor(12, 13, 14));
    frame->open(parent, type);

    const int bar = (int)std::lround(BAR * fw / (double)W);
    rack = new RackView(CRect(0, bar, fw, height_for(fw)), plug, render_px_for(fw));
    // a click on the drive slot opens a file chooser (dropping files on the panel works too, where
    // the host passes drops on to plug-ins)
    rack->on_drive = [this]() {
        CNewFileSelector *sel = frame ? CNewFileSelector::create(frame, CNewFileSelector::kSelectFile) : nullptr;
        if (!sel) { plug->engine().message("Drop a disk image (.img, .ede, .eda, .hfe) or an instrument (.efe/.efa) on the panel to put it in the drive"); return; }
        sel->setTitle("Put a disk image or instrument files in the drive");
        sel->setAllowMultiFileSelection(true);
        sel->addFileExtension(CFileExtension("Disk images and instruments", "img"));
        sel->addFileExtension(CFileExtension("Giebler disk image (EPS / EPS-16 Plus / ASR)", "ede"));
        sel->addFileExtension(CFileExtension("Giebler disk image (ASR-10 HD)", "eda"));
        sel->addFileExtension(CFileExtension("HxC floppy image", "hfe"));
        sel->addFileExtension(CFileExtension("Ensoniq instrument file", "efe"));
        sel->addFileExtension(CFileExtension("Ensoniq instrument file (ASR)", "efa"));
        sel->addFileExtension(CNewFileSelector::getAllFilesExtension());
        Plugin *pl = plug;
        sel->run([pl](CNewFileSelector *fs) {
            std::vector<std::string> files;
            for (uint32_t i = 0; i < fs->getNumSelectedFiles(); i++) if (const char *f = fs->getSelectedFile(i)) files.push_back(f);
            put_in_drive(pl, files);
        });
        sel->forget();
    };
    frame->addView(rack);
    // the Floppy and SCSI pages (in place of the panel), and the tabs that choose
    page = new PageView(CRect(0, bar, fw, height_for(fw)), plug, this);
    page->set_resolution(page_px_for(fw));
    page->on_close = [this]() { show_tab(0); };
    page->setVisible(false);
    frame->addView(page);
    tabs = new TabBar(CRect(0, 0, fw, bar), [this](int t) { show_tab(t); }, [this]() { toggle_keys(); });
    frame->addView(tabs);

    // messages (disk inserted, errors...) appear for a few seconds over the bottom of the panel
    status = new CTextLabel(CRect(10, rack_height() - 30, W - 10, rack_height() - 8), "");
    status->setFont(kNormalFontSmall);
    status->setFontColor(CColor(200, 225, 245));
    status->setBackColor(CColor(0, 0, 0, 190));
    status->setFrameColor(CColor(0, 0, 0, 0));
    status->setHoriAlign(kLeftText);
    status->setTextInset(CPoint(8, 0));
    status->setVisible(false);
    frame->addView(status);

    keys = std::make_unique<PanelKeys>(PanelKeys::Extra{ RackUI::PATCH_L, RackUI::PATCH_R, -1, -1 }, [this](int b, bool down) { if (rack) rack->key_pressed(b); plug->engine().button(b, down); });
    keys->enabled = [this]() { return plug->editor_keys; };
    keys->on_page = [this]() { return plug->editor_tab != 0; };
    keys->page_key = [this](VirtualKey v) { return page && page->key(v); };
    rack->key_down = [this](int b) { return keys && keys->down(b); };
    rack->on_leave = [this]() { if (keys) keys->release_all(); };
    rack->setWantsFocus(true);                      // (it is told when the window loses the keyboard)
    frame->registerKeyboardHook(keys.get());
    if (auto pf = frame->getPlatformFrame()) panel_keys_want_all(pf->getPlatformRepresentation());
    tabs->set_keys(plug->editor_keys);

    layout(fw, fh);
    want_px = want_page_px = 0;
    last_scale = screen_scale();
    show_tab(plug->editor_tab);
    timer = makeOwned<CVSTGUITimer>([this](CVSTGUITimer *) { tick(); }, 33, true);
    tick();
    return true;
}

void PLUGIN_API Editor::close() {
    if (timer) { timer->stop(); timer = nullptr; }
    if (keys) { keys->release_all(); if (frame) frame->unregisterKeyboardHook(keys.get()); }
    if (frame) { frame->forget(); frame = nullptr; }
    keys.reset();
    rack = nullptr; status = nullptr; page = nullptr; tabs = nullptr;
}

void Editor::show_tab(int t) {
    if (!rack || !page || !tabs) return;
    t = std::clamp(t, 0, 2);
    plug->editor_tab = t;
    tabs->set(t);
    if (keys) keys->release_all();
    rack->setVisible(t == 0);
    page->setVisible(t != 0);
    page->set_tab(t);
    if (t == 0) rack->invalid();
}

void Editor::toggle_keys() {
    plug->editor_keys = !plug->editor_keys;
    if (keys) keys->release_all();
    if (tabs) tabs->set_keys(plug->editor_keys);
}

void Editor::tick() {
    if (!rack) return;
    if (screen_scale() != last_scale) {                     // (moved to a screen with another scale)
        last_scale = screen_scale();
        if (shown_w > 0) { want_px = render_px_for(shown_w); want_page_px = page_px_for(shown_w); resized_at = 0; }
    }
    if (want_px && now_ms() - resized_at > 200) {           // (resizing has stopped)
        if (std::abs(want_px - rack->resolution()) > rack->resolution() / 20) rack->set_resolution(want_px);
        if (page && want_page_px && page->resolution() != want_page_px) page->set_resolution(want_page_px);
        want_px = want_page_px = 0;
    }
    if (++settings_ticks >= 60) { settings_ticks = 0; plug->engine().check_settings(); plug->engine().flash_tick(); }   // ~2 s
    EngineSnapshot s = plug->engine().snapshot();
    if (tabs) tabs->set_accent(display_colour(plug->engine().colour()).accent);
    if (rack->isVisible()) rack->update(s);
    if (page && page->isVisible()) page->update(s);
    const std::string &err = plug->engine().error();
    if (status && !err.empty()) {                   // the machine could not start: say why, for good
        if (!status->isVisible() || status->getText() != err.c_str()) { status->setText(err.c_str()); status->setVisible(true); }
    } else if (status && s.status_serial != last_status) {
        last_status = s.status_serial;
        if (!s.status.empty()) { status->setText(s.status.c_str()); status->setVisible(true); status_until = now_ms() + 5000; }
    } else if (status && status->isVisible() && now_ms() > status_until) status->setVisible(false);
}

void Editor::valueChanged(CControl *) {}

} // namespace Eps16Vst
