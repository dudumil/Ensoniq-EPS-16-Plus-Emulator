// Windows: hosts whose plug-in windows are dialogs keep the arrows, Enter and Esc for moving between
// the dialog's controls, unless the window answers that it wants all the keys (VSTGUI's does not).
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static const wchar_t PROP[] = L"EnsoniqPanelKeysProc";
static LRESULT CALLBACK keys_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    WNDPROC prev = (WNDPROC)GetPropW(h, PROP);
    if (!prev) return DefWindowProcW(h, msg, wp, lp);
    if (msg == WM_NCDESTROY) { RemovePropW(h, PROP); SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)prev); }
    const LRESULT r = CallWindowProcW(prev, h, msg, wp, lp);
    return msg == WM_GETDLGCODE ? r | DLGC_WANTALLKEYS | DLGC_WANTARROWS : r;
}
void panel_keys_want_all(void *hwnd) {
    HWND h = (HWND)hwnd;
    if (!h || GetPropW(h, PROP)) return;
    SetPropW(h, PROP, (HANDLE)GetWindowLongPtrW(h, GWLP_WNDPROC));
    SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)keys_proc);
}
#else
void panel_keys_want_all(void *) {}
#endif
