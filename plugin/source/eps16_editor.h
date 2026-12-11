// Plug-in editor: tabs at the top (Panel, Floppy, SCSI), then the rack front panel, or the stand-alone
// program's Floppy page (the disk library) or SCSI page (the drive library: mount images on SCSI IDs).
// Everything is drawn off screen with SDL's software renderer and shown as a bitmap in a VSTGUI frame.
// Disks also go in by drag and drop; the other settings are the stand-alone program's.
#pragma once
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"
#include "eps16_plugin.h"
#include "rack_offscreen.h"
#include <memory>

namespace Eps16Vst {

class RackView;
class PageView;
class TabBar;

class Editor : public VSTGUIEditor, public VSTGUI::IControlListener {
public:
    explicit Editor(Plugin *p);
    ~Editor() override;
    bool PLUGIN_API open(void *parent, const VSTGUI::PlatformType &type) SMTG_OVERRIDE;
    void PLUGIN_API close() SMTG_OVERRIDE;
    void valueChanged(VSTGUI::CControl *control) override;
    // resizable, keeping the panel's proportions
    Steinberg::tresult PLUGIN_API canResize() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect *rect) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect *newSize) SMTG_OVERRIDE;
    Plugin *plugin() { return plug; }

    static constexpr int W = 1120;          // logical size of the panel (points)
    static constexpr int BAR = 30;          // the tabs' height at that width

private:
    void tick();
    void show_tab(int t);
    void layout(int frame_w, int frame_h);
    static int render_px_for(double w);
    int want_px = 0;                          // redraw at this resolution once resizing stops
    uint32_t resized_at = 0;
    Plugin *plug;
    RackView *rack = nullptr;
    PageView *page = nullptr;
    TabBar *tabs = nullptr;
    VSTGUI::CTextLabel *status = nullptr;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
    uint32_t last_status = ~0u, status_until = 0;
    int settings_ticks = 0;
};

} // namespace Eps16Vst
