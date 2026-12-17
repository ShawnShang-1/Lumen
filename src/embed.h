#pragma once
#include <windows.h>

struct Embed {
    HWND tray, rebar, task, list, notify, chevron, pager, clock, action, desk;
    int natural_gap;
    int ready;
};

void embed_init(Embed* e);
void embed_restore(Embed* e);
void embed_relayout(Embed* e, HWND widget, int widget_w);
int embed_anchor_x(Embed* e);
int embed_ready(Embed* e);
HWND embed_clock(Embed* e);
HWND embed_tray(Embed* e);
