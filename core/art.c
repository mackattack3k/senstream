/* art.c - see art.h */
#include "art.h"

static void *again(void *p, size_t old, size_t n)
{
  void *q = os_alloc(n);
  if (q && p) memcpy(q, p, old < n ? old : n);
  if (q) os_free(p);
  return q;
}
#define STBI_MALLOC os_alloc
#define STBI_FREE os_free
#define STBI_REALLOC_SIZED again
#define STBI_ASSERT(x) ((void)0)
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

enum { EMPTY, WANTED, COMING, COME, THERE, NOTHING };  /* COME: decoded, not with OpenGL yet. NOTHING: it cannot be had */
static struct { char id[36], tag[36]; int shape, back, state, w, h; u32 used, since; u8 *rgb; } slots[ART_SLOTS];
static const short SIZE[3][2] = { { 160, 240 }, { 160, 160 }, { 288, 162 } };
volatile int art_news;

int art_get(const item *it, int shape, u32 ticks, u32 *since, float *aspect)
{
  int back = shape == SHAPE_WIDE && it->wide[0];
  const char *id = back ? it->id : it->art, *tag = back ? it->wide : it->tag;
  int free = -1, found = -1;
  *since = 0;
  *aspect = 1;
  if (!id[0]) return -1;
  os_lock(LOCK_ART);
  for (int i = 0; i < ART_SLOTS; i++) {
    if (slots[i].state != EMPTY && slots[i].shape == shape && str_eq(slots[i].id, id) && str_eq(slots[i].tag, tag)) { found = i; break; }
    if (slots[i].state == COMING || slots[i].state == COME) continue;
    if (slots[i].state == EMPTY) { if (free < 0 || slots[free].state != EMPTY) free = i; }
    else if (ticks - slots[i].used > 200 && (free < 0 || (slots[free].state != EMPTY && (int)(slots[i].used - slots[free].used) < 0))) free = i;      /* the one not seen for longest */
  }
  int r = -1;
  if (found >= 0) { slots[found].used = ticks; if (slots[found].state == THERE) { r = found; *since = slots[found].since; *aspect = (float)slots[found].w / (float)slots[found].h; } }
  else if (free >= 0) {
    str_copy(slots[free].id, 36, id); str_copy(slots[free].tag, 36, tag); slots[free].back = back;
    slots[free].shape = shape; slots[free].used = ticks; slots[free].state = WANTED;
  }
  os_unlock(LOCK_ART);
  return r;
}
void art_forget(void)
{
  os_lock(LOCK_ART);
  for (int i = 0; i < ART_SLOTS; i++) if (slots[i].state != COMING && slots[i].state != COME) slots[i].state = EMPTY;
  os_unlock(LOCK_ART);
}
u8 *art_ready(int *slot, int *w, int *h)
{
  u8 *r = 0;
  os_lock(LOCK_ART);
  for (int i = 0; i < ART_SLOTS && !r; i++) if (slots[i].state == COME) { *slot = i; *w = slots[i].w; *h = slots[i].h; r = slots[i].rgb; }
  os_unlock(LOCK_ART);
  return r;
}
void art_taken(int i)
{
  os_lock(LOCK_ART);
  os_free(slots[i].rgb);
  slots[i].rgb = 0; slots[i].state = THERE; slots[i].since = os_ticks();
  os_unlock(LOCK_ART);
  art_news = 1;
}

static void loader(void *unused)
{
  static volatile int never;
  http *h = http_new(&never);
  char path[260], auth[400];
  u32 idle = 0;
  (void)unused;
  while (h) {
    int k = -1, w = 0, hh = 0, c;
    u32 n = 0, now = os_ticks();
    server s;
    os_lock(LOCK_ART);                                 /* what was asked for last is what is on the screen */
    for (int i = 0; i < ART_SLOTS; i++) if (slots[i].state == WANTED) {
      if (now - slots[i].used > 1500 && now - slots[i].used < 0x80000000u) { slots[i].state = EMPTY; continue; }      /* scrolled past */
      if (k < 0 || (int)(slots[i].used - slots[k].used) > 0) k = i;
    }
    if (k >= 0) {
      slots[k].state = COMING;
      fmt(path, sizeof path, "/Items/%s/Images/%s?fillWidth=%d&fillHeight=%d&quality=85&format=Jpg&tag=%s", slots[k].id, slots[k].back ? "Backdrop" : "Primary", SIZE[slots[k].shape][0], SIZE[slots[k].shape][1], slots[k].tag);
    }
    os_unlock(LOCK_ART);
    if (k < 0) { if (++idle == 250) http_close(h); os_sleep(40); continue; }
    idle = 0;
    u8 *t = jelly_login(&s, auth, sizeof auth) ? http_all(h, &s, "GET", path, auth, 0, 1u << 20, &n, 0) : 0, *rgb = t ? stbi_load_from_memory(t, (int)n, &w, &hh, &c, 3) : 0;
    if (!rgb) os_log("[art] a poster cannot be shown: %u bytes came%s", n, t ? ", not a picture that can be read" : "");
    os_free(t);
    if (rgb && (w > 1024 || hh > 1024)) { os_free(rgb); rgb = 0; }
    os_lock(LOCK_ART);
    slots[k].rgb = rgb; slots[k].w = w; slots[k].h = hh; slots[k].state = rgb ? COME : NOTHING;
    os_unlock(LOCK_ART);
    art_news = 1;
  }
}
void art_start(void) { os_thread("posters", loader, 0); }
