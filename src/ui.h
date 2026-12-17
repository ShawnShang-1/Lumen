#pragma once
#include "logic.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

struct Hit {
    RECT rc;
    int id;
};

HFONT ui_font(int slot, int px, int weight);
HFONT ui_make_font(const wchar_t* face, int px, int weight, int quality);
void ui_reset_fonts();
void ui_set_dpi(int dpi);
int ui_dpi();

void paint_widget(HDC hdc, RECT rc, const Sample* s, COLORREF bg);
void paint_overlay(HDC hdc, RECT rc, const Sample* s, int alphaPass);
void paint_details(HDC hdc, RECT rc, int module, const Sample* s, const History* h,
                   const ProcRow* procs, int nprocs, Hit* hits, int* nHits);
int details_light_theme();

struct UiPrefs {
    int desk[5];
    int game[5];
    int fpsDesk;
    int fpsGame;
    int deskScale;
    int gameScale;
    int autostart;
    double fps;
    int fpsState;
};
UiPrefs* ui_prefs();
int ui_quiet_width();
int ui_bar_height();
void paint_settings(HDC hdc, RECT rc, Hit* hits, int* nHits);
void fps_start();
void fps_stop();
void fps_set_target(DWORD pid);
void fps_tick();
double fps_value();
int fps_state();
long fps_seen();
long fps_seen42();
long fps_kept();
int fps_last_id();
DWORD fps_target();
void fps_pid_report(char* out, int n);
