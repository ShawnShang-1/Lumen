#include "logic.h"
#include "embed.h"
#include <windows.h>
#include <stdio.h>
#include <string.h>

static RECT gr(HWND h) {
    RECT r;
    memset(&r, 0, sizeof(r));
    if (h) GetWindowRect(h, &r);
    return r;
}

static void set_screen(HWND h, RECT s) {
    if (!h) return;
    HWND p = GetParent(h);
    int x = s.left, y = s.top;
    int w = s.right - s.left, ht = s.bottom - s.top;
    if (w < 0) w = 0;
    if (ht < 0) ht = 0;
    if (p) {
        POINT pt;
        pt.x = s.left;
        pt.y = s.top;
        ScreenToClient(p, &pt);
        x = pt.x;
        y = pt.y;
    }
    SetWindowPos(h, NULL, x, y, w, ht, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

static HWND child_of(HWND p, const wchar_t* cls) {
    return FindWindowExW(p, NULL, cls, NULL);
}

static int find_bar(Embed* e) {
    e->tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!e->tray) return 0;
    e->rebar = child_of(e->tray, L"ReBarWindow32");
    e->task = child_of(e->rebar, L"MSTaskSwWClass");
    e->list = child_of(e->task, L"MSTaskListWClass");
    e->notify = child_of(e->tray, L"TrayNotifyWnd");
    e->chevron = child_of(e->notify, L"Button");
    e->pager = child_of(e->notify, L"SysPager");
    e->clock = child_of(e->notify, L"TrayClockWClass");
    e->action = child_of(e->notify, L"TrayButton");
    e->desk = child_of(e->notify, L"TrayShowDesktopButtonWClass");
    return e->clock && e->notify && e->pager;
}

static int clock_gap(Embed* e) {
    RECT c = gr(e->clock);
    RECT p = gr(e->pager);
    return c.left - p.right;
}

static int task_gap(Embed* e) {
    RECT rebar = gr(e->rebar);
    RECT notify = gr(e->notify);
    return notify.left - rebar.right;
}

// Older builds opened the hole between the tray icons and the clock.
// Close that hole without moving the clock, then the widget uses the
// space to the left of the notification area instead.
static void close_clock_hole(Embed* e, int shift) {
    if (!shift) return;
    RECT chev = gr(e->chevron), pager = gr(e->pager);
    chev.left += shift; chev.right += shift;
    pager.left += shift; pager.right += shift;
    set_screen(e->chevron, chev);
    set_screen(e->pager, pager);
}

int embed_anchor_x(Embed* e) {
    if (!e) return 0;
    RECT chev = gr(e->chevron);
    if (e->chevron && chev.right - chev.left >= 8) return chev.left;
    if (e->pager) return gr(e->pager).left;
    // Windows 11 draws the tray in XAML. TrayNotifyWnd has no clock or pager
    // child, but its left edge is the hidden-icons button, which is left of
    // the network and volume icons.
    if (e->notify) return gr(e->notify).left;
    return 0;
}

static void shrink_tasks(Embed* e, int shift) {
    if (!shift) return;
    RECT rebar = gr(e->rebar), task = gr(e->task), list = gr(e->list);
    rebar.right -= shift;
    task.right -= shift;
    list.right -= shift;
    set_screen(e->rebar, rebar);
    set_screen(e->task, task);
    set_screen(e->list, list);
}

static int win11_bar(Embed* e) {
    return e && e->tray && e->notify && !e->clock && !e->pager;
}

void embed_init(Embed* e) {
    memset(e, 0, sizeof(*e));
    if (!find_bar(e)) {
        if (win11_bar(e)) e->ready = 1;
        return;
    }
    int undo = crash_undo_shift(clock_gap(e), 2);
    if (undo > 0) {
        close_clock_hole(e, undo);
        find_bar(e);
    }
    e->natural_gap = task_gap(e);
    e->ready = 1;
}

void embed_restore(Embed* e) {
    if (!e->ready || !find_bar(e)) return;
    int anchor = embed_anchor_x(e);
    RECT rebar = gr(e->rebar);
    int delta = rebar.right - anchor;
    if (delta > 8 || delta < -8) shrink_tasks(e, delta);
}

void embed_relayout(Embed* e, HWND widget, int widgetW) {
    if (!widget || widgetW < 40) return;
    if (!find_bar(e)) {
        if (!win11_bar(e)) return;
        RECT n = gr(e->notify);
        // The hidden-icons arrow is drawn a little inside TrayNotifyWnd.
        // Move the widget into that empty margin so the temperatures sit beside the arrow.
        UINT dpi = GetDpiForWindow(e->notify);
        if (!dpi) dpi = 96;
        int inward = MulDiv(9, (int)dpi, 96);
        int place = n.left + inward;
        if (place < 40) return;
        int h = n.bottom - n.top;
        if (h < 24) h = 40;
        RECT slot;
        slot.left = place - kWidgetGap - widgetW;
        slot.top = n.top;
        slot.right = place - kWidgetGap;
        slot.bottom = n.top + h;
        set_screen(widget, slot);
        SetWindowPos(widget, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        e->ready = 1;
        return;
    }
    if (!e->ready) embed_init(e);
    int undo = crash_undo_shift(clock_gap(e), 2);
    if (undo > 0) close_clock_hole(e, undo);
    int anchor = embed_anchor_x(e);
    RECT rebar = gr(e->rebar);
    int target = anchor - kWidgetGap - widgetW;
    int delta = rebar.right - target;
    if (delta > 2 || delta < -2) shrink_tasks(e, delta);
    RECT clock = gr(e->clock);
    int h = clock.bottom - clock.top;
    if (h < 24) h = 40;
    // A top-level widget is positioned in screen space. Reparenting it into
    // the tray makes the light theme recolor its text.
    if ((GetWindowLongW(widget, GWL_STYLE) & WS_CHILD) && GetParent(widget) != e->notify)
        SetParent(widget, e->notify);
    RECT slot;
    int place = embed_anchor_x(e);
    slot.left = place - kWidgetGap - widgetW;
    slot.top = clock.top;
    slot.right = place - kWidgetGap;
    slot.bottom = clock.top + h;
    set_screen(widget, slot);
    if (GetWindowLongW(widget, GWL_STYLE) & WS_CHILD)
        SetWindowPos(widget, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    else
        SetWindowPos(widget, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

int embed_ready(Embed* e) { return e->ready; }
HWND embed_clock(Embed* e) { return e->clock; }
HWND embed_tray(Embed* e) { return e->tray; }
