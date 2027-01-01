/* browse.h - all that is seen and touched: setting up, browsing, settings, and the controls over a film. Plain C, drawn through draw.h. */
#pragma once
#include "draw.h"
#include "jelly.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- the window's thread ---- */
void ui_start(void);                                   /* after settings_load */
/* where the app may draw; free_y: above it a press is for the unit, which folds the app in, else y; tile: the small place, with a button for the full screen */
void ui_place(int x, int y, int w, int h, int free_y, int tile);
/* kind 0: down, 1: up, 2: moved. Gives what the rest of the app has to do */
enum { UI_NOTHING, UI_TOGGLE, UI_FULL, UI_START, UI_STOP, UI_SEEK, UI_NEXT, UI_CLIP };
int ui_touch(int kind, int x, int y, u32 ticks);
/* for UI_START: what to play, one after the other, from ui_at on, and that one from ui_from ms. For UI_SEEK: ui_from */
#define QUEUE_MOST 300
extern item ui_queue[QUEUE_MOST];
extern int ui_count, ui_at;
extern u32 ui_from;
int ui_moving(void);                                   /* 1: something has changed or is on its way, draw again */

enum { SHOW_NOTHING, SHOW_PLAY, SHOW_PAUSE, SHOW_BUSY };
typedef struct { int show, sound_only, next; u32 at, length; item now; const char *text; int active; } ui_player;      /* active: loading, playing or paused, not only a text */
void ui_playing(const ui_player *p);                   /* what the player does, told all the time. SHOW_NOTHING: there is nothing in it */

/* ---- the drawing thread, from draw_all ---- */
int ui_frame(u32 ticks, rect *film, float *zoomed);    /* film: where its picture goes, w 0 for nowhere. zoomed: 0 all of it is seen, 1 it fills the place. 0: there is no place to draw */
#ifdef __cplusplus
}
#endif
