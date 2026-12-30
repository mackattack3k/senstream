/* draw.h - draws with OpenGL ES 2: the film's picture, and over it the boxes, letters and posters that browse.c puts down.
 * Plain C with nothing of the unit in it, so tools/preview.py draws the same on a Mac.
 * All places are in units of a window of 768 x 1024, whatever its pixels are. */
#pragma once
#include "util.h"
#ifdef __cplusplus
extern "C" {
#endif
int draw_load(void *(*find)(const char *name));        /* OpenGL's functions; 0: one is missing */
int draw_font(const u8 *file, u32 n);                  /* content/font.bin, which has to stay in memory; 0: it is not one */
/* the drawing thread, with OpenGL's context current. y: 0 for no picture, else a plane of w x h and pairs of w/2 x h/2 */
void draw_all(const u8 *y, const u8 *uv, int w, int h, int fresh, u32 ticks);
extern volatile int draw_broken;

/* ---- for browse.c, while a frame is put together ---- */
typedef struct { float x, y, w, h; } rect;
rect d_clip(rect r);                                   /* nothing is drawn outside; gives the one before */
void d_box(float x, float y, float w, float h, float round, u32 rgb, float alpha);
void d_triangle(float x, float y, float s, u32 rgb, float alpha);      /* pointing right (s below 0: left), around x, y */
void d_back(float x, float y, float s, float thick, u32 rgb, float alpha);      /* the arrow to go back, "<": its tip at x, y, and s wide and up and down from there */
void d_art(int slot, float aspect, float x, float y, float w, float h, float round, float alpha);      /* fills the place; what is too much of it is cut off */
enum { SMALL, NORMAL, BIG, HUGE_NAME };                /* letters of 20, 26 and 40; of 96, only those in "Senstream" */
float d_width(int size, const char *s);
/* y: the line that the letters stand on. Cut with "..." at `most` wide. Gives its width */
float d_text(int size, float x, float y, const char *s, float most, u32 rgb, float alpha);
/* over several lines, `step` apart; gives how many there are. lines: at most that many; draw 0: only counts */
int d_lines(int size, float x, float y, const char *s, float most, float step, int lines, u32 rgb, float alpha, int draw);
#ifdef __cplusplus
}
#endif
