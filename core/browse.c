/* browse.c - see browse.h.
 *
 * A frame is put together from nothing each time, and whatever can be pressed says so while it is drawn (hot). A touch is looked up in
 * what the last frame has left. LOCK_UI is held throughout, as Qt draws on another thread than it takes touches on. */
#include "browse.h"
#include "art.h"
#include "update.h"

enum { INK = 0xF2F4F8, DIM = 0x98A2B3, FAINT = 0x5B6474, CARD = 0x1A1F29, LIFT = 0x262D3A, BACK = 0x0B0D12, BLUE = 0x00A4DC, RED = 0xF07178 };
#define EDGE 24.0f

item ui_queue[QUEUE_MOST];
int ui_count, ui_at;
u32 ui_from;

static float px, py, pw, ph, free_y;                   /* free_y: above it a press is for the unit, which folds the small place in: nothing to press there. Else py */
static int tile;
static volatile int moving = 1;
static u32 now, gone;                                  /* this frame's time, and ms since the last one */
static ui_player pl;
static int player_open, settings_open, users_open, typing_login, other_server, on_search;      /* on_search: the page on top is a search */
static u32 touched;                                    /* the controls over a film stay for a while after a touch */
static int zoom;                                       /* of a film's picture: 0 all of it, 1 a third of the way, 2 it fills the place. Two quick taps change it */
static struct { int on, hidden; float x, y; u32 t; } tapped;   /* the last touch over a film that pressed nothing: a second one there makes two taps. Were the controls hidden? */
static int update_seen, update_drawn;                  /* seen: Later was pressed, not again until the next start */

static const char UNOFFICIAL[] = "Unofficial Jellyfin client. Not made or endorsed by the Jellyfin team.";

/* ---- what can be pressed ---- */
enum { H_NONE, H_FULL, H_BACK, H_SETTINGS, H_CARD, H_ALL, H_AGAIN, H_PLAY, H_PLAY_START, H_KEY, H_FIELD, H_CHECK, H_CONNECT, H_LOGIN, H_USE_PASSWORD, H_USE_CODE, H_OTHER,
  H_SET, H_LESS, H_MORE, H_LOGOUT, H_CLIP, H_TOGGLE, H_LATER, H_EARLIER, H_BAR, H_NEXT, H_OPEN_PLAYER, H_STOP, H_SEARCH, H_FIND,
  H_USERS, H_USER, H_ADD_USER, H_CANCEL_ADD, H_TRACK, H_PLAYED, H_SHUFFLE, H_UPDATE_OK, H_UPDATE_SKIP, H_ROW_BACK, H_ROW_ON, H_PICKS, H_PICKS_DONE, H_NOTHING };
typedef struct { short id; int a, b; float x, y, w, h; int scrolls; } spot;      /* scrolls: it lies on a page that scrolls */
static spot spots[260];
static int spot_count;
static spot pressed;
static float press;                                    /* 0 to 1 */
static rect view;                                      /* what is clipped to */
static int on_page;                                    /* what is drawn now lies on a page that scrolls */

static void clip_to(float x, float y, float w, float h) { rect r = { x, y, w, h }; view = r; d_clip(r); }
static float hot(int id, int a, int b, float x, float y, float w, float h)
{
  if (y < view.y) { h -= view.y - y; y = view.y; }
  if (y + h > view.y + view.h) h = view.y + view.h - y;
  if (h > 8 && spot_count < (int)(sizeof spots / sizeof *spots)) { spot s = { (short)id, a, b, x, y, w, h, on_page }; spots[spot_count++] = s; }
  return pressed.id == id && pressed.a == a && pressed.b == b ? press : 0;
}
static float to(float a, float b, float ms)            /* on its way from a to b */
{
  float k = (float)gone / ms, d = b - a;
  if (k >= 1 || (d < 0.004f && d > -0.004f)) return b;
  moving = 1;
  return a + d * k;
}

/* ---- the finger, and what it moves ---- */
static struct { float y0, y1; row *r; float most; } bands[ROWS];
static int band_count;
static struct { row *r; float x; } going;              /* a row on its way to x, after a press on its arrows */
static float page_most;                                /* how far the page can go */
static float set_y, set_v;                             /* the settings' */
static float *scroll_y = &set_y, *scroll_v = &set_v;
static struct { int on, drag; float x, y, lx, ly; u32 t; row *r; float most; } finger;      /* drag 1: the page, 2: a row, 3: the bar, 4: a key, 5: nothing, its press is done */
static float bar_x, bar_w, bar_at = -1;                /* bar_at: where it is being pulled to, 0 to 1 */

/* ---- the pages one has gone through ---- */
#define DEEP 12
static page *stack[DEEP], *home_next, *trash[8];
static int depth;
static u32 page_since;

static void throw_away(page *p)
{
  if (!p) return;
  memset(&finger, 0, sizeof finger);                   /* nothing may go on pointing into it */
  band_count = 0; scroll_y = &set_y; scroll_v = &set_v; going.r = 0;
  p->dropped = 1;
  if (!p->busy) { page_free(p); return; }
  for (int i = 0; i < 8; i++) if (!trash[i]) { trash[i] = p; return; }      /* with none free it is never given back: small, and rare */
}
static page *new_page(int fill, const item *about)
{
  page *p = os_alloc(sizeof *p);
  if (!p) return 0;
  p->fill = fill;
  if (about) p->about = *about;
  if (fill == FILL_SEARCH && !p->about.name[0]) p->loaded = 1;      /* nothing asked yet */
  else jelly_fill(p);
  return p;
}
static void open_page(int fill, const item *about)
{
  page *p = depth < DEEP ? new_page(fill, about) : 0;
  if (p) { stack[depth++] = p; page_since = now; }
}
static void close_pages(void) { while (depth) throw_away(stack[--depth]); throw_away(home_next); home_next = 0; }

/* ---- typing ---- */
static char address[160], user[48], password[96], words[100];
static int field, shift, signs;                        /* field 0: address, 1: user, 2: password, 3: what to search for, 4: none */
static char *field_text(int *cap)
{
  *cap = field == 0 ? (int)sizeof address : field == 1 ? (int)sizeof user : field == 2 ? (int)sizeof password : (int)sizeof words;
  return field == 0 ? address : field == 1 ? user : field == 2 ? password : words;
}
static const char *const KEYS[3][4] = {
  { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm.-/" },
  { "1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM.-/" },
  { "1234567890", "!\"#$%&/()=?", "@+*'^~<>|\\:", "_-;,.{}[]" } };
enum { K_SHIFT = 1000, K_SIGNS, K_DELETE, K_SPACE };
static const struct { char key; u16 alt[7]; } ACCENTS[] = {      /* a letter held down gives these, as on a phone */
  { 'a', { 0xE0, 0xE1, 0xE2, 0xE4, 0xE5, 0xE6, 0xE3 } }, { 'c', { 0xE7 } }, { 'e', { 0xE9, 0xE8, 0xEA, 0xEB } }, { 'i', { 0xED, 0xEC, 0xEE, 0xEF } }, { 'n', { 0xF1 } },
  { 'o', { 0xF6, 0xF8, 0xF3, 0xF2, 0xF4, 0xF5 } }, { 's', { 0xDF } }, { 'u', { 0xFC, 0xFA, 0xF9, 0xFB } }, { 'y', { 0xFD, 0xFF } } };
static struct { int key, typed, n, at, open; u32 t; float x, y, w, h; int alt[7]; } held;      /* the key held down; open: its accents are drawn from x, y, each w x h */

static void type(int key)
{
  int cap, n;
  char *t = field_text(&cap);
  n = (int)strlen(t);
  if (field > 3) return;
  if (key == K_SHIFT) { shift = !shift; return; }
  if (key == K_SIGNS) { signs = !signs; return; }
  if (key == K_DELETE) { while (n && ((u8)t[n - 1] & 0xC0) == 0x80) n--; if (n) n--; t[n] = 0; return; }
  if (n + 3 >= cap) return;
  if (key == K_SPACE) key = ' ';
  if (key >= 0x80) { t[n++] = (char)(0xC0 | key >> 6); t[n++] = (char)(0x80 | (key & 63)); } else t[n++] = (char)key;
  t[n] = 0;
  shift = 0;
}

/* ---- what a press does ---- */
static int start_one(const item *i, u32 from) { ui_queue[0] = *i; ui_count = 1; ui_at = 0; ui_from = from; player_open = 1; touched = now; return UI_START; }

/* audio, subtitles and quality while a film plays: a page of the film that is not among the others, only for its tracks */
static page *picks;
static char picks_id[36];
static int picks_quality, picks_set, picks_sound, picks_sub;      /* set: its tracks show what plays; sound, sub: what they were then */
static void close_picks(void) { if (picks) throw_away(picks); picks = 0; }
static void open_picks(void)
{
  if (picks || !pl.now.id[0] || !(picks = new_page(FILL_MOVIE, &pl.now))) return;
  str_copy(picks_id, sizeof picks_id, pl.now.id);
  picks_quality = g_set.quality; picks_set = 0;
}
static void set_picks(void)                            /* once its tracks are there: the ones that play are the ones picked */
{
  if (picks_set || !picks->loaded) return;
  for (int k = 0; k < picks->sound_count; k++) if (pl.now.pick_sound > 0 && picks->sounds[k].index == pl.now.pick_sound - 1) picks->sound_at = k;
  if (pl.now.pick_subs < 0) picks->sub_at = -1;
  for (int k = 0; k < picks->sub_count; k++) if (pl.now.pick_subs > 0 && picks->subs[k].index == pl.now.pick_subs - 1) picks->sub_at = k;
  picks_sound = picks->sound_at; picks_sub = picks->sub_at; picks_set = 1;
}
static int use_picks(void)                             /* Done: the film goes on from where it is, with what has changed */
{
  item i = pl.now;
  page *p = depth ? stack[depth - 1] : 0;
  int changed = 0;
  if (!str_eq(i.id, picks_id)) { close_picks(); return UI_NOTHING; }      /* the next one has begun meanwhile: these are not its tracks */
  if (picks_set && picks->sound_count && picks->sound_at != picks_sound) { i.pick_sound = picks->sounds[picks->sound_at].index + 1; changed = 1; }
  if (picks_set && picks->sub_count && picks->sub_at != picks_sub) { i.pick_subs = picks->sub_at < 0 ? -1 : picks->subs[picks->sub_at].index + 1; changed = 1; }
  if (picks_quality != g_set.quality) { g_set.quality = picks_quality; settings_save(); i.lower = 0; i.dry = 0; changed = 1; }
  if (changed && p && p->fill == FILL_MOVIE && p->loaded && str_eq(p->about.id, i.id)) {      /* the film's page shows the same */
    for (int k = 0; k < p->sound_count; k++) if (i.pick_sound > 0 && p->sounds[k].index == i.pick_sound - 1) p->sound_at = k;
    if (i.pick_subs < 0 && p->sub_count) p->sub_at = -1;
    for (int k = 0; k < p->sub_count; k++) if (i.pick_subs > 0 && p->subs[k].index == i.pick_subs - 1) p->sub_at = k;
  }
  close_picks();
  return changed ? start_one(&i, pl.at) : UI_NOTHING;
}
static int start_picked(const page *p, u32 from)       /* a film's page: with the tracks picked on it */
{
  item i = p->about;
  if (p->sound_count) i.pick_sound = p->sounds[p->sound_at].index + 1;
  if (p->sub_count) i.pick_subs = p->sub_at < 0 ? -1 : p->subs[p->sub_at].index + 1;
  return start_one(&i, from);
}
static int open_item(const item *i, const row *r, int index)
{
  if (i->type == T_SONG && r && r->shape == SHAPE_LIST) {      /* the songs of the list from here on; a playlist may have films in it too */
    ui_count = 0; ui_at = 0;
    for (int k = 0; k < r->count && ui_count < QUEUE_MOST; k++) {
      if (r->items[k].type != T_SONG) continue;
      if (k == index) ui_at = ui_count;
      ui_queue[ui_count++] = r->items[k];
    }
    ui_from = 0; player_open = 1; touched = now;
    return UI_START;
  }
  if (i->type == T_SERIES) open_page(FILL_SERIES, i);
  else if (i->type == T_SEASON && i->series[0]) { item s = *i; str_copy(s.id, sizeof s.id, i->series); s.type = T_SERIES; open_page(FILL_SERIES, &s); }
  else if (i->type == T_ALBUM || i->type == T_PLAYLIST) open_page(FILL_ALBUM, i);
  else if (i->type == T_MOVIE || i->playable == 1) open_page(FILL_MOVIE, i);      /* what it is about, and where to begin: nothing plays by itself */
  else if (i->playable) return start_one(i, i->at);
  else open_page(FILL_GRID, i);
  return UI_NOTHING;
}
static void set(int which, int by)
{
  int *v[] = { &g_set.check, &g_set.quality, &g_set.sound_lang, &g_set.sub_lang, &g_set.autoplay, &g_set.delay, &g_set.drive_video, &g_set.update_check, &g_set.display, &g_set.backing };
  static const int count[] = { 2, QUALITY_AUTO + 1, LANG_COUNT, LANG_COUNT, 2, 0, 2, 2, 2, 3 };
  if (which == 5) { int d = *v[5] + 25 * by; if (d >= -300 && d <= 500) *v[5] = d; }
  else *v[which] = (*v[which] + by + count[which]) % count[which];
  settings_save(); settings_tell();
  if (which == 6) os_log("[settings] video while driving is turned %s", g_set.drive_video ? "on" : "off");
  if (which == 7) { os_log("[settings] check for updates is turned %s", g_set.update_check ? "on" : "off"); update_start(); }
  if (which == 8) os_log("[settings] the driver display is turned %s", g_set.display ? "on" : "off");
}
static const char *const PRESSED[H_NOTHING + 1] = { [H_FULL] = "full screen", [H_BACK] = "back", [H_SETTINGS] = "settings", [H_CARD] = "a card", [H_ALL] = "see all", [H_AGAIN] = "try again",
  [H_PLAY] = "play", [H_PLAY_START] = "from the start", [H_CHECK] = "validate certificate", [H_CONNECT] = "connect", [H_LOGIN] = "log in",
  [H_USE_PASSWORD] = "use a password", [H_USE_CODE] = "use a code", [H_OTHER] = "other server", [H_SET] = "a setting", [H_LESS] = "a setting, less", [H_MORE] = "a setting, more", [H_LOGOUT] = "log out",
  [H_CLIP] = "test clip", [H_TOGGLE] = "play or pause", [H_LATER] = "+30 s", [H_EARLIER] = "-10 s", [H_NEXT] = "next", [H_OPEN_PLAYER] = "open the player", [H_STOP] = "stop",
  [H_SEARCH] = "search", [H_FIND] = "search for it", [H_USERS] = "users", [H_USER] = "another user", [H_ADD_USER] = "add user", [H_CANCEL_ADD] = "cancel adding", [H_TRACK] = "a track", [H_PLAYED] = "played", [H_SHUFFLE] = "shuffle",
  [H_UPDATE_OK] = "update: later", [H_UPDATE_SKIP] = "update: skip this version",
  [H_ROW_BACK] = "a row, back", [H_ROW_ON] = "a row, on", [H_PICKS] = "audio, subtitles and quality", [H_PICKS_DONE] = "done with them" };
#define CARD_GAP 16.0f
static const float CARD_W[3] = { 160, 160, 288 }, CARD_H[3] = { 240, 160, 162 };
static float row_most(const row *r) { float most = (float)r->count * (CARD_W[r->shape] + CARD_GAP) - CARD_GAP - (pw - 2 * EDGE); return most > 0 ? most : 0; }
static void row_step(row *r, int by)                   /* on by as many whole cards as there is room for, and one begins at the edge */
{
  float step = CARD_W[r->shape] + CARD_GAP, most = row_most(r), from = going.r == r ? going.x : r->x;
  int n = (int)((pw - 2 * EDGE + CARD_GAP) / step), at = (int)(from / step + (by > 0 ? 0.01f : 0.99f)) + by * (n > 0 ? n : 1);
  float x = (float)at * step;
  going.r = r; going.x = x < 0 ? 0 : x > most ? most : x; r->v = 0;
}
static int act(const spot *s)
{
  if (s->id > 0 && s->id <= H_NOTHING && PRESSED[s->id]) os_log("[ui] pressed: %s (%d, %d), %d pages deep%s", PRESSED[s->id], s->a, s->b, depth, player_open ? ", in the player" : settings_open ? ", in the settings" : users_open ? ", in the users" : "");
  page *p = depth ? stack[depth - 1] : 0;
  switch (s->id) {
  case H_FULL: return UI_FULL;
  case H_SETTINGS: settings_open = 1; set_y = set_v = 0; page_since = now; break;
  case H_BACK:
    page_since = now;
    if (picks) { close_picks(); break; }               /* back to the film, as it was */
    if (player_open) { player_open = 0; return pl.show != SHOW_NOTHING && !pl.sound_only ? UI_STOP : UI_NOTHING; }
    if (settings_open) settings_open = 0;
    else if (users_open) users_open = 0;
    else if (depth > 1) {
      throw_away(stack[--depth]);
      if (stack[depth - 1]->fill == FILL_SEARCH) { str_copy(words, sizeof words, stack[depth - 1]->about.name); field = 4; }      /* its own words again, after a search further in */
    }
    break;
  case H_CARD: if (p && !(p->busy && !p->loaded) && s->a < p->rows && s->b < p->r[s->a].count) return open_item(&p->r[s->a].items[s->b], &p->r[s->a], s->b); break;
  case H_ALL: if (p && s->a < p->rows) { item l; memset(&l, 0, sizeof l); l.type = T_FOLDER; str_copy(l.id, sizeof l.id, p->r[s->a].parent); str_copy(l.name, sizeof l.name, p->r[s->a].title); l.number = p->r[s->a].shape; open_page(FILL_GRID, &l); } break;
  case H_ROW_BACK: case H_ROW_ON: if (p && s->a < p->rows) row_step(&p->r[s->a], s->id == H_ROW_ON ? 1 : -1); break;
  case H_AGAIN: if (p && !p->busy) { int f = p->fill; item a = p->about; throw_away(p); depth--; open_page(f, &a); } break;
  case H_PLAY: if (p) return start_picked(p, p->about.at); break;
  case H_PLAY_START: if (p) return start_picked(p, 0); break;
  case H_TRACK:                                        /* the next one; subtitles go round through none */
    if (picks) { p = picks; touched = now; }
    if (p && s->a == 0 && p->sound_count) p->sound_at = (p->sound_at + 1) % p->sound_count;
    if (p && s->a == 1 && p->sub_count) p->sub_at = p->sub_at + 1 >= p->sub_count ? -1 : p->sub_at + 1;
    if (picks && s->a == 2) picks_quality = picks_quality == QUALITY_AUTO ? 0 : picks_quality + 1;
    break;
  case H_PICKS: open_picks(); touched = now; break;
  case H_PICKS_DONE: if (picks) return use_picks(); break;
  case H_PLAYED:                                       /* shown at once; the server forgets where it was seen to, either way */
    if (p && p->loaded) {
      p->about.played = !p->about.played; p->about.at = 0; jelly_played(&p->about);
      for (int d = 0; d < depth - 1; d++)               /* its card on the pages under it, too */
        for (int k = 0; k < stack[d]->rows; k++)
          for (int i = 0; i < stack[d]->r[k].count; i++)
            if (str_eq(stack[d]->r[k].items[i].id, p->about.id)) { stack[d]->r[k].items[i].played = p->about.played; stack[d]->r[k].items[i].at = 0; }
      if (!home_next && login_state == LOGIN_IN) home_next = new_page(FILL_HOME, 0);      /* Continue Watching and Next Up change */
    }
    break;
  case H_UPDATE_OK: update_seen = 1; break;
  case H_UPDATE_SKIP: str_copy(g_set.skip_update, sizeof g_set.skip_update, update_version); settings_save(); break;
  case H_SHUFFLE:                                      /* the songs of the list, mixed */
    if (p && p->loaded && p->rows) {
      u32 r[1];
      ui_count = 0;
      for (int k = 0; k < p->r[0].count && ui_count < QUEUE_MOST; k++) if (p->r[0].items[k].type == T_SONG) ui_queue[ui_count++] = p->r[0].items[k];
      if (!ui_count) break;
      for (int k = ui_count - 1; k > 0; k--) { os_random((u8 *)r, sizeof r); int o = (int)(r[0] % (u32)(k + 1)); item t = ui_queue[k]; ui_queue[k] = ui_queue[o]; ui_queue[o] = t; }
      ui_at = 0; ui_from = 0; player_open = 1; touched = now;
      return UI_START;
    }
    break;
  case H_KEY: type(s->a); break;
  case H_FIELD: field = s->a; if (field == 3) shift = signs = 0; break;
  case H_CHECK: g_set.check = !g_set.check; break;
  case H_CONNECT: str_copy(g_set.address, sizeof g_set.address, address); other_server = 0; typing_login = 0; jelly_connect(); break;
  case H_USE_PASSWORD: jelly_cancel(); typing_login = 1; field = 1; shift = signs = 0; break;
  case H_USE_CODE: typing_login = 0; jelly_connect(); break;
  case H_OTHER: jelly_cancel(); other_server = 1; typing_login = 0; field = 0; break;
  case H_LOGIN: if (user[0]) { jelly_password(user, password); memset(password, 0, sizeof password); } break;
  case H_SET: set(s->a, 1); break;
  case H_LESS: set(s->a, -1); break;
  case H_MORE: set(s->a, 1); break;
  case H_LOGOUT: settings_open = 0; player_open = 0; close_pages(); art_forget(); jelly_logout(); return UI_STOP;
  case H_CLIP: player_open = 1; touched = now; return UI_CLIP;
  case H_TOGGLE: touched = now; return UI_TOGGLE;
  case H_LATER: case H_EARLIER: {
    int t = (int)pl.at + (s->id == H_LATER ? 30000 : -10000);
    touched = now;
    ui_from = t < 0 ? 0 : (u32)t;
    return pl.length && ui_from >= pl.length ? UI_NOTHING : UI_SEEK;
  }
  case H_NEXT: touched = now; return UI_NEXT;
  case H_OPEN_PLAYER: player_open = 1; touched = now; break;
  case H_STOP: player_open = 0; return UI_STOP;
  case H_USERS: users_open = 1; page_since = now; break;
  case H_USER: case H_ADD_USER: case H_CANCEL_ADD:     /* the pages and pictures were someone else's */
    users_open = settings_open = player_open = 0; close_pages(); art_forget();
    spot_count = 0;                                    /* and what is still on the screen cannot be pressed any more */
    if (s->id == H_ADD_USER) { typing_login = other_server = 0; str_copy(address, sizeof address, g_set.address); jelly_add(); }
    else jelly_switch(s->id == H_USER ? s->a : g_other_count - 1);
    return UI_STOP;
  case H_SEARCH: users_open = 0; words[0] = 0; field = 3; shift = signs = 0; open_page(FILL_SEARCH, 0); break;
  case H_FIND:
    if (p && p->fill == FILL_SEARCH && words[0]) { item a; memset(&a, 0, sizeof a); str_copy(a.name, sizeof a.name, words); throw_away(p); depth--; open_page(FILL_SEARCH, &a); field = 4; }
    break;
  default: break;
  }
  return UI_NOTHING;
}

static int touch(int kind, float x, float y, u32 ticks)
{
  now = ticks;
  if (kind == 0) {
    int film_on = player_open && !pl.sound_only && pl.show != SHOW_NOTHING && !picks, over_film = film_on && pl.show == SHOW_PAUSE && ticks - touched > 3000;
    int again = film_on && tapped.on && ticks - tapped.t < 350 && x - tapped.x < 60 && tapped.x - x < 60 && y - tapped.y < 60 && tapped.y - y < 60;
    int flying = *scroll_v > 60 || *scroll_v < -60;
    memset(&finger, 0, sizeof finger);
    finger.on = 1; finger.x = finger.lx = x; finger.y = finger.ly = y; finger.t = ticks;
    for (int i = 0; i < band_count; i++) if (y >= bands[i].y0 && y < bands[i].y1) { finger.r = bands[i].r; finger.most = bands[i].most; if (finger.r->v > 60 || finger.r->v < -60 || going.r == finger.r) flying = 1; finger.r->v = 0; going.r = 0; }
    *scroll_v = 0;
    pressed.id = H_NONE; press = 0;
    touched = ticks;
    tapped.on = 0;
    int hit = spot_count - 1;
    while (hit >= 0 && !(x >= spots[hit].x && x < spots[hit].x + spots[hit].w && y >= spots[hit].y && y < spots[hit].y + spots[hit].h)) hit--;
    if (again && (tapped.hidden || hit < 0)) {         /* a button goes first, but not one that the first tap has brought under the finger */
      zoom = (zoom + 1) % 3; touched = ticks - 3001;   /* the controls go at once, to see it and to tap again */
      finger.drag = 5;
      os_log("[ui] two taps on the film: zoom %d of 0 to 2", zoom);
      return UI_NOTHING;
    }
    if (over_film) { tapped.on = tapped.hidden = 1; tapped.x = x; tapped.y = y; tapped.t = ticks; }
    if (over_film || flying) return UI_NOTHING;        /* the first touch only brings the controls, or stops what flies */
    if (hit >= 0) pressed = spots[hit];
    if (film_on && pressed.id == H_NONE) { tapped.on = 1; tapped.hidden = 0; tapped.x = x; tapped.y = y; tapped.t = ticks; }
    if (pressed.id == H_BAR) finger.drag = 3;
    if (pressed.id == H_KEY) {                         /* a key types when pressed: a finger that slides or lifts beside it still counts */
      int cap, n = (int)strlen(field_text(&cap)), r;
      finger.drag = 4; r = act(&pressed);
      memset(&held, 0, sizeof held); held.key = pressed.a; held.t = ticks; held.at = -1; held.typed = (int)strlen(field_text(&cap)) > n;
      return r;
    }
    if (pressed.id != H_NONE && pressed.id != H_BAR && !pressed.scrolls) {      /* so does a button that stays in place. On a page that scrolls it waits for the lift: a scroll may begin on it */
      int r = act(&pressed);
      finger.on = 1; finger.drag = 5;                  /* after act, which may forget the finger with a page: what comes next is under it, and is not touched until it lands again */
      return r;
    }
  }
  if (kind == 1 && x < -500) tapped.on = 0;            /* taken away: no tap */
  if (finger.drag == 4 && kind && held.open) held.at = y >= held.y - 60 && y < held.y + held.h && x >= held.x && x < held.x + held.w * (float)held.n ? (int)((x - held.x) / held.w) : -1;
  if (finger.drag == 4 && kind == 1) { if (held.open && held.at >= 0 && held.typed) { type(K_DELETE); type(held.alt[held.at]); } memset(&held, 0, sizeof held); }      /* the accent in place of the letter */
  if (finger.drag >= 4 && kind != 1) return UI_NOTHING;
  if (!finger.on) return UI_NOTHING;
  if (finger.drag == 3 && kind != 1 && bar_w > 0) { float k = (x - bar_x) / bar_w; bar_at = k < 0 ? 0 : k > 0.995f ? 0.995f : k; touched = ticks; return UI_NOTHING; }
  if (kind == 2) {
    float dx = x - finger.x, dy = y - finger.y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (!finger.drag && (ax > 14 || ay > 14)) { finger.drag = finger.r && ax > ay ? 2 : 1; finger.lx = x; finger.ly = y; pressed.id = H_NONE; tapped.on = 0; }
    if (!finger.drag) return UI_NOTHING;
    float d = finger.drag == 2 ? finger.lx - x : finger.ly - y, t = (float)(ticks - finger.t), *at = finger.drag == 2 ? &finger.r->x : scroll_y, *v = finger.drag == 2 ? &finger.r->v : scroll_v;
    *at += d;
    if (t > 0) { *v = *v * 0.4f + d / t * 1000 * 0.6f; finger.t = ticks; }
    finger.lx = x; finger.ly = y;
  }
  if (kind == 1) {
    int drag = finger.drag;
    spot s = pressed;
    finger.on = 0; finger.drag = 0; pressed.id = H_NONE;
    if (drag == 3) { float k = bar_at; bar_at = -1; if (k < 0 || x < -500 || !pl.length) return UI_NOTHING; ui_from = (u32)(k * (float)pl.length); return UI_SEEK; }
    if (drag) { if (ticks - finger.t > 90) { *scroll_v = 0; if (finger.r) finger.r->v = 0; } return UI_NOTHING; }      /* held still before it was lifted */
    if (s.id != H_NONE && x >= s.x - 12 && x < s.x + s.w + 12 && y >= s.y - 12 && y < s.y + s.h + 12) return act(&s);
  }
  return UI_NOTHING;
}
int ui_touch(int kind, int x, int y, u32 ticks)
{
  os_lock(LOCK_UI);
  int same = picks != 0;                               /* Done: the same film goes on with other tracks */
  int r = touch(kind, (float)x, (float)y, ticks);
  if ((r == UI_START && !same) || r == UI_CLIP) zoom = 0;      /* not for the next one of a list: it keeps the zoom */
  moving = 1;
  os_unlock(LOCK_UI);
  return r;
}

/* ---- pieces ---- */
static void centred(int size, float cx, float y, const char *s, float most, u32 rgb, float a) { float w = d_width(size, s); if (w > most) w = most; d_text(size, cx - w / 2, y, s, most, rgb, a); }
static void button(int id, int a, float x, float y, float w, float h, const char *s, int strong)
{
  float p = hot(id, a, 0, x, y, w, h);
  d_box(x + p * 2, y + p * 2, w - p * 4, h - p * 4, h / 2, strong ? BLUE : LIFT, 1 - 0.3f * p);
  centred(NORMAL, x + w / 2, y + h / 2 + 9, s, w - 30, INK, 1);
}
static void full_sign(float cx, float cy, float s, float a)      /* four corners */
{
  for (int i = 0; i < 4; i++) {
    float sx = i & 1 ? s : -s, sy = i & 2 ? s : -s, x = cx + sx * 14, y = cy + sy * 14;
    d_box(x - (sx > 0 ? 10 : 0), y - 1.7f, 10, 3.4f, 1.6f, INK, a);
    d_box(x - 1.7f, y - (sy > 0 ? 10 : 0), 3.4f, 10, 1.6f, INK, a);
  }
}
static void round_button(int id, float cx, float cy, float r, float a)
{
  float p = hot(id, 0, 0, cx - r - 6, cy - r - 6, 2 * r + 12, 2 * r + 12), k = r * (1 - 0.08f * p);
  d_box(cx - k, cy - k, 2 * k, 2 * k, k, p > 0 ? 0x3A4356 : LIFT, 0.8f * a);
}
#define BACK_W 160.0f                                  /* wide, to be hit with the arm stretched out; it reaches over the title, which cannot be pressed */
#define TITLE_X (EDGE + 60)                            /* where a title begins beside it */
static void back_button(float y, float h, float cy, float a) { float p = hot(H_BACK, 0, 0, px, y, BACK_W, h); d_back(px + EDGE + 4, cy, 19, 7, p > 0 ? BLUE : INK, a); }
static void dots(float cx, float cy, float a)
{
  int t = (int)(now / 250 % 3);
  for (int i = 0; i < 3; i++) d_box(cx + (float)(i - 1) * 20 - 5.5f, cy - 5.5f, 11, 11, 5.5f, INK, (i == t ? 1.0f : 0.35f) * a);
  moving = 1;
}
static void clock_text(char *to_, int cap, u32 ms) { u32 s = ms / 1000; if (s >= 3600) fmt(to_, cap, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60); else fmt(to_, cap, "%d:%02d", s / 60, s % 60); }

/* moves on by itself after the finger has gone, and stops at the ends */
static void roll(float *at, float *v, float most)
{
  if (!finger.on || !finger.drag) {
    if (*v > 5 || *v < -5) { float t = (float)gone; *at += *v * t / 1000; *v -= *v * (t > 200 ? 0.6f : t / 330); moving = 1; } else *v = 0;
  }
  if (most < 0) most = 0;
  if (*at < 0) { *at = 0; *v = 0; }
  if (*at > most) { *at = most; *v = 0; }
}

/* the song that plays: its cover, and beside it what it is. room: what the letters may take */
static void song(float y, float s, float room)
{
  u32 since;
  float aspect, x = px + EDGE + s + 24;
  int art = art_get(&pl.now, SHAPE_SQUARE, now, &since, &aspect);
  if (art >= 0) d_art(art, aspect, px + EDGE, y, s, s, 12, 1); else d_box(px + EDGE, y, s, s, 12, CARD, 1);
  d_text(NORMAL, x, y + 40, pl.now.name, room, INK, 1); d_text(SMALL, x, y + 72, pl.now.sub, room, DIM, 1);
}
static void brand(float cy)                            /* the app's icon, as tools/make-icons.py draws it, and its name */
{
  float s = 100, w = s + 24 + d_width(HUGE_NAME, "Senstream"), x = px + (pw - w) / 2, y = cy - s / 2;
  for (int i = 0; i < 25; i++) {                       /* from violet to blue, in stripes of one box */
    rect stripe = { x, y + (float)i * 4, s, 4 };
    u32 k = (u32)i;
    d_clip(stripe);
    d_box(x, y, s, s, 23, (150 - 130 * k / 24) << 16 | (80 + 70 * k / 24) << 8 | (190 + 20 * k / 24), 1);
  }
  d_clip(view);
  d_triangle(x + 54, cy, 23, 0xFFFFFF, 1);
  d_text(HUGE_NAME, x + s + 24, cy + 35, "Senstream", pw, INK, 1);
}
#define HEADER_H (tile ? 60.0f : 76.0f)
#define ROOF (free_y - py >= 60)                       /* there is a part above the buttons, with nothing to press: the song that plays, else the app's name */
static void header(const char *title, int back)
{
  float h = HEADER_H, y = free_y, x = px + EDGE, cy = y + h / 2, right = px + pw - EDGE;
  clip_to(px, py, pw, ph);
  d_box(px, py, pw, y + h - py, 0, BACK, 1);
  if (ROOF) {
    if (pl.show != SHOW_NOTHING && pl.sound_only) { float s = y - py - 24; song(py + 16, s, pw - 2 * EDGE - s - 24); }
    else brand((py + y) / 2);
  }
  if (back) { back_button(y, h, cy, 1); x = px + TITLE_X; }
  if (tile) { hot(H_FULL, 0, 0, right - 44, y, 44 + EDGE, h); full_sign(right - 20, cy, pressed.id == H_FULL ? 0.9f : 1, 1); right -= 72; }
  if (!settings_open) {                                /* three sliders */
    float p = hot(H_SETTINGS, 0, 0, right - 50, y, 62, h);
    static const float KNOB[3] = { 20, 8, 15 };
    for (int i = 0; i < 3; i++) { float ly = cy + (float)(i - 1) * 10; d_box(right - 38, ly - 1.5f, 32, 3, 1.5f, p > 0 ? BLUE : INK, 0.9f); d_box(right - 38 + KNOB[i], ly - 4.5f, 9, 9, 4.5f, p > 0 ? BLUE : INK, 1); }
    right -= 64;
  }
  if (!settings_open && !on_search && !tile) {         /* a ring with a handle; not in the small place, which has no room for the keyboard */
    float p = hot(H_SEARCH, 0, 0, right - 50, y, 58, h);
    u32 ink = p > 0 ? BLUE : INK;
    d_box(right - 38, cy - 15, 24, 24, 12, ink, 1); d_box(right - 34.5f, cy - 11.5f, 17, 17, 8.5f, BACK, 1);
    for (int i = 0; i < 4; i++) d_box(right - 18 + (float)i * 2.5f, cy + 5 + (float)i * 2.5f, 5, 5, 2.5f, ink, 1);
    right -= 60;
  }
  if (!back && g_set.name[0]) {                        /* the home page says who is signed in, and leads to the others */
    float w = d_width(SMALL, g_set.name);
    if (w > 220) w = 220;
    if (ROOF) right = x + w;                           /* where the title is otherwise: the name is above */
    float p = hot(H_USERS, 0, 0, right - w - 12, y, w + 24, h);
    d_text(SMALL, right - w, cy + 7, g_set.name, 220, p > 0 ? BLUE : DIM, 1); right -= w + 16;
  }
  if (!ROOF || back) d_text(back ? NORMAL : BIG, x, cy + (back ? 9 : 14), title, right - x - 10, INK, 1);
}

static void picture(const item *i, int shape, float x, float y, float w, float h, float a)
{
  u32 since;
  float aspect = 1;
  int s = y + h > view.y - 100 && y < view.y + view.h + 200 && x < px + pw + 170 && x + w > px - 100 ? art_get(i, shape, now, &since, &aspect) : -1;      /* a little ahead of being seen */
  float in = s < 0 ? 0 : now - since < 220 ? (float)(now - since) / 220 : 1;
  if (in < 1) d_box(x, y, w, h, 8, CARD, a);
  if (s >= 0) d_art(s, aspect, x, y, w, h, 8, in * a);
  if (s >= 0 && in < 1) moving = 1;
}
static void card(const item *i, int shape, int r, int k, float x, float y)
{
  float w = CARD_W[shape], h = CARD_H[shape];
  if (x > px + pw + 170 || x + w < px - 100 || y > view.y + view.h + 200 || y + h + 60 < view.y - 100) return;
  float p = hot(H_CARD, r, k, x, y, w, h + 54), in = 5 * p;
  picture(i, shape, x + in, y + in, w - 2 * in, h - 2 * in, 1 - 0.25f * p);
  if (!i->art[0]) d_lines(SMALL, x + 14, y + 34, i->name, w - 28, 26, 4, DIM, 1, 1);
  if (i->at && i->length) {                            /* how far it has been seen */
    float k_ = (float)i->at / (float)i->length;
    d_box(x + 10, y + h - 14, w - 20, 5, 2.5f, 0, 0.6f); d_box(x + 10, y + h - 14, (w - 20) * (k_ > 1 ? 1 : k_), 5, 2.5f, BLUE, 1);
  } else if (i->played) { d_box(x + w - 32, y + 8, 24, 24, 12, BLUE, 1); d_box(x + w - 25, y + 15, 10, 10, 5, INK, 1); }
  d_text(SMALL, x, y + h + 24, i->name, w, INK, 1);
  d_text(SMALL, x, y + h + 48, i->sub, w, DIM, 1);
}

/* ---- the pages ---- */
static float about(page *p, float y)                   /* what is at the top of a page of one thing */
{
  const item *i = &p->about;
  int wide = p->fill == FILL_MOVIE && i->type != T_MOVIE, shape = p->fill == FILL_ALBUM ? SHAPE_SQUARE : wide ? SHAPE_WIDE : SHAPE_TALL;      /* an episode's picture is one out of it */
  float h = CARD_H[shape], x = px + EDGE, tx = x + CARD_W[shape] + 24, w = px + pw - EDGE - tx;
  picture(i, shape, x, y, CARD_W[shape], h, 1);
  int n = d_lines(BIG, tx, y + 36, i->name, w, 44, wide ? 2 : 3, INK, 1, 1);
  float ty = y + 36 + (float)n * 44 - 8;
  char t[120], l[20];
  if (i->length) { clock_text(l, sizeof l, i->length); fmt(t, sizeof t, i->sub[0] ? "%s   %s" : "%s%s", i->sub, l); } else str_copy(t, sizeof t, i->sub);
  d_text(SMALL, tx, ty, t, w, DIM, 1);
  if (p->fill == FILL_ALBUM && p->loaded && p->rows && p->r[0].count > 1) button(H_SHUFFLE, 0, tx, y + h - 60 < ty + 20 ? ty + 20 : y + h - 60, 200, 60, "Shuffle", 0);
  if (p->fill != FILL_MOVIE) return y + h + 28;
  float by = y + h - 60;
  if (by < ty + 20) by = ty + 20;
  if (wide) { by = y + h + 28; tx = x; }               /* under the picture: there is no room beside it */
  float bx = tx, ex;
  if (i->at) {
    static const char again[] = "Play from beginning";
    clock_text(l, sizeof l, i->at); fmt(t, sizeof t, "Resume from %s", l);
    float a = d_width(NORMAL, t) + 40, b = d_width(NORMAL, again) + 40;
    button(H_PLAY, 0, tx, by, a, 60, t, 1);
    if (tx + a + 12 + b > px + pw - EDGE) { tx -= a + 12; by += 72; }      /* no room beside it: under it */
    button(H_PLAY_START, 0, tx + a + 12, by, b, 60, again, 0);
    ex = tx + a + 12 + b;
  } else { button(H_PLAY, 0, tx, by, 200, 60, "Play", 1); ex = tx + 200; }
  if (p->loaded) {
    const char *s = i->played ? "Played" : "Mark played";
    float c = d_width(NORMAL, s) + 40;
    if (ex + 12 + c > px + pw - EDGE) { ex = bx - 12; by += 72; }
    button(H_PLAYED, 0, ex + 12, by, c, 60, s, i->played);
  }
  y = by + 60 + 30;
  if (p->loaded && (p->sound_count > 1 || p->sub_count)) {      /* only when there is something to pick */
    static const char *const NAME[2] = { "Audio", "Subtitles" };
    for (int k = 0; k < 2; k++) {
      if (k == 0 ? p->sound_count < 2 : !p->sub_count) continue;      /* each only when it has something to pick */
      const char *v = k == 0 ? (p->sound_count ? p->sounds[p->sound_at].name : "") : p->sub_at < 0 ? "Off" : p->subs[p->sub_at].name;
      float q = hot(H_TRACK, k, 0, x, y, pw - 2 * EDGE, 64);
      if (q > 0) d_box(x - 8, y + 2, pw - 2 * EDGE + 16, 60, 10, CARD, q);
      d_text(NORMAL, x, y + 42, NAME[k], 220, INK, 1);
      d_text(NORMAL, x + 220, y + 42, v[0] ? v : "Default", pw - 2 * EDGE - 220, BLUE, 1);
      d_box(x, y + 63, pw - 2 * EDGE, 1, 0, LIFT, 0.7f);
      y += 64;
    }
    y += 30;                                           /* the description's first line rises above where it is written */
  }
  y += 14;
  n = d_lines(SMALL, x, y, p->text, pw - 2 * EDGE, 30, 40, DIM, 1, 1);
  return y + (float)n * 30;
}
static float list_row(page *p, int k, float y)
{
  const row *r = &p->r[0];
  const item *i = &r->items[k];
  float x = px + EDGE, w = pw - 2 * EDGE;
  if (y > view.y + view.h || y + 68 < view.y) return y + 68;
  int on = pl.show != SHOW_NOTHING && str_eq(pl.now.id, i->id);
  float q = hot(H_CARD, 0, k, x, y, w, 68);
  char t[20];
  if (q > 0) d_box(x - 8, y + 2, w + 16, 64, 10, CARD, q);
  fmt(t, sizeof t, "%d", i->number && p->about.type != T_PLAYLIST ? i->number : k + 1);
  d_text(SMALL, x + 4, y + 42, t, 40, FAINT, 1);
  if (p->about.type == T_PLAYLIST && i->sub[0]) {      /* songs of many: who it is by, too */
    d_text(NORMAL, x + 52, y + 32, i->name, w - 150, on ? BLUE : INK, 1);
    d_text(SMALL, x + 52, y + 57, i->sub, w - 150, DIM, 1);
  } else d_text(NORMAL, x + 52, y + 43, i->name, w - 150, on ? BLUE : INK, 1);
  clock_text(t, sizeof t, i->length);
  d_text(SMALL, x + w - 4 - d_width(SMALL, t), y + 42, t, 90, DIM, 1);
  d_box(x, y + 67, w, 1, 0, LIFT, 0.7f);
  return y + 68;
}
static float update_note(float y)                     /* a newer version is out, at the top of the home page */
{
  if (tile || !g_set.update_check || !update_ready || update_seen || str_eq(update_version, g_set.skip_update)) return y;      /* the tile has no room for it */
  char t[120];
  fmt(t, sizeof t, "Senstream %s is available. Update it in Homebrew or with a USB stick.", update_version);
  float x = px + EDGE, w = pw - 2 * EDGE;
  int n = d_lines(NORMAL, x + 24, y + 44, t, w - 48, 36, 3, INK, 1, 0);
  float h = 44 + (float)n * 36 + 80;
  d_box(x, y + 4, w, h, 18, CARD, 1);
  d_lines(NORMAL, x + 24, y + 44, t, w - 48, 36, 3, INK, 1, 1);
  button(H_UPDATE_OK, 0, x + 24, y + h - 76, 160, 60, "Later", 1);
  button(H_UPDATE_SKIP, 0, x + 200, y + h - 76, 300, 60, "Skip this version", 0);
  return y + h + 24;
}
static void show_page(page *p, float top, float bottom)
{
  float in = now - page_since < 180 ? (float)(now - page_since) / 180 : 1;
  int grid = p->fill == FILL_GRID, usable = p->loaded || (grid && !p->busy);
  if (in < 1) moving = 1;
  clip_to(px, top, pw, bottom - top);
  on_page = 1;
  scroll_y = &p->y; scroll_v = &p->v;
  static const page *most_of;                          /* page_most is of the page that was drawn last: another one is not held to it */
  if (most_of != p) { most_of = p; page_most = 1e9f; }
  roll(&p->y, &p->v, page_most);
  float y = top - (float)(int)p->y + (1 - in) * 30 + 6, start = y;
  if (!grid && p->fill != FILL_HOME && p->fill != FILL_SEARCH) y = about(p, y + 8);
  if (p->fill == FILL_HOME) y = update_note(y);
  if (p->error[0] && !p->busy) {
    int n = d_lines(NORMAL, px + 60, y + 60, p->error, pw - 120, 36, 4, INK, 1, 1);
    button(H_AGAIN, 0, px + pw / 2 - 100, y + 50 + (float)n * 36, 200, 60, "Retry", 0);
  } else if (!usable) dots(px + pw / 2, (y + bottom) / 2, 1);
  else if (!p->rows || (grid && !p->r[0].count)) {
    char t[160];
    if (p->fill == FILL_SEARCH && p->about.name[0]) { fmt(t, sizeof t, "Sorry! No results found for \"%s\"", p->about.name); d_lines(NORMAL, px + 60, y + 80, t, pw - 120, 36, 3, DIM, 1, 1); }
    else if (p->fill != FILL_MOVIE && p->fill != FILL_SEARCH) centred(NORMAL, px + pw / 2, y + 80, "Nothing here.", pw - 80, DIM, 1);
  }
  if (usable || (grid && p->rows)) for (int k = 0; k < p->rows; k++) {
    row *r = &p->r[k];
    if (r->shape == SHAPE_LIST) { for (int i = 0; i < r->count; i++) y = list_row(p, i, y); continue; }
    float w = CARD_W[r->shape], h = CARD_H[r->shape];
    if (grid) {
      int across = (int)((pw - 2 * EDGE + 20) / (w + 20));
      float gap = across > 1 ? (pw - 2 * EDGE - w * (float)across) / (float)(across - 1) : 0;
      for (int i = 0; i < r->count; i++) card(&r->items[i], r->shape, k, i, px + EDGE + (float)(i % across) * (w + gap), y + (float)(i / across) * (h + 74));
      y += (float)((r->count + across - 1) / across) * (h + 74);
      if (r->count < r->total) {
        if (!p->busy && !p->error[0] && y < bottom + 900) jelly_fill(p);
        dots(px + pw / 2, y + 20, 1); y += 60;
      }
      continue;
    }
    char title[90];
    fmt(title, sizeof title, p->fill == FILL_HOME && r->parent[0] ? "Recently Added in %s" : "%s", r->title);
    d_text(NORMAL, px + EDGE, y + 32, title, pw - 240, INK, 1);
    if (r->parent[0]) { float q = hot(H_ALL, k, 0, px + pw - 150, y, 150, 50); d_text(SMALL, px + pw - EDGE - d_width(SMALL, "See all \xE2\x80\xBA"), y + 31, "See all \xE2\x80\xBA", 140, q > 0 ? INK : BLUE, 1); }
    float most = row_most(r);
    if (tile && most > 0) for (int i = 0; i < 2; i++) {      /* there the unit takes a swipe to the side for itself, and shows its next pane */
      float ax = px + pw - 150 - 144 + (float)i * 72, to_ = going.r == r ? going.x : r->x;
      int more = i ? to_ < most - 1 : to_ > 1;
      float q = more ? hot(i ? H_ROW_ON : H_ROW_BACK, k, 0, ax, y - 8, 72, 58) : 0;
      d_box(ax + 6, y - 1, 60, 44, 22, q > 0 ? 0x3A4356 : LIFT, more ? 1 : 0.4f);
      d_triangle(ax + 36, y + 21, i ? 10.0f : -10.0f, INK, more ? 1 : 0.25f);
    }
    y += 50;
    if (band_count < ROWS) { bands[band_count].y0 = y < view.y ? view.y : y; bands[band_count].y1 = y + h + 54; bands[band_count].r = r; bands[band_count++].most = most; }
    if (going.r == r) { r->x = to(r->x, going.x, 90); if (r->x - going.x < 0.5f && going.x - r->x < 0.5f) { r->x = going.x; going.r = 0; } }
    roll(&r->x, &r->v, most);
    for (int i = 0; i < r->count; i++) card(&r->items[i], r->shape, k, i, px + EDGE + (float)i * (w + CARD_GAP) - r->x, y);
    y += h + 54 + 26;
  }
  page_most = y + 20 - start - (bottom - top);
  on_page = 0;
}

/* ---- settings ---- */
static float set_row(int which, float y, const char *name, const char *value, int on)      /* on 0/1: a switch, 2: a choice, 3: less and more */
{
  float x = px + EDGE, w = pw - 2 * EDGE, r = x + w;
  float q = on < 3 ? hot(H_SET, which, 0, x, y, w, 76) : 0;
  if (q > 0) d_box(x - 8, y + 2, w + 16, 72, 10, CARD, q);
  d_text(NORMAL, x, y + 47, name, on < 2 ? w - 90 : w - 300, INK, 1);      /* a switch needs less room than a choice */
  if (on < 2) { static float k[9]; k[which] = to(k[which], (float)on, 60); d_box(r - 64, y + 21, 64, 34, 17, on ? BLUE : LIFT, 1); d_box(r - 60 + 30 * k[which], y + 25, 26, 26, 13, INK, 1); }
  else if (on == 2) d_text(NORMAL, r - d_width(NORMAL, value), y + 47, value, 280, BLUE, 1);
  else {
    button(H_LESS, which, r - 270, y + 10, 70, 56, "\xE2\x88\x92", 0); button(H_MORE, which, r - 70, y + 10, 70, 56, "+", 0);
    centred(NORMAL, r - 135, y + 47, value, 120, INK, 1);
  }
  d_box(x, y + 75, w, 1, 0, LIFT, 0.7f);
  return y + 76;
}
static const char *const QUALITY[] = { "700 kbps", "1.5 Mbps", "3 Mbps", "Automatic" };      /* for the settings, and for the panel over a film */
static void show_settings(float top, float bottom)
{
  static float most;
  char t[40], who[260];
  clip_to(px, top, pw, bottom - top);
  on_page = 1;
  scroll_y = &set_y; scroll_v = &set_v;
  roll(&set_y, &set_v, most);
  float y = top - (float)(int)set_y, start = y;
  fmt(who, sizeof who, "Signed in as %s", g_set.name);
  d_text(NORMAL, px + EDGE, y + 38, who, pw - 2 * EDGE, INK, 1); d_text(SMALL, px + EDGE, y + 68, g_set.address, pw - 2 * EDGE, DIM, 1);
  y += 88;
  y = set_row(1, y, "Video Quality", QUALITY[g_set.quality], 2);
  y = set_row(2, y, "Preferred audio language", g_set.sound_lang ? LANGS[g_set.sound_lang].name : "Any language", 2);
  y = set_row(3, y, "Preferred subtitle language", g_set.sub_lang ? LANGS[g_set.sub_lang].name : "Off", 2);
  y = set_row(4, y, "Play next episode automatically", "", g_set.autoplay);
  fmt(t, sizeof t, "%d ms", g_set.delay);
  y = set_row(5, y, "Video Delay", t, 3);
  static const char *const backing[] = { "None", "Video", "All" };
  y = set_row(9, y, "Pause when backing", backing[g_set.backing], 2);
  y = set_row(8, y, "Show on driver display", "", g_set.display);
  y = set_row(0, y, "Validate certificate", "", g_set.check);
  if (str_find(g_set.address, "http://") == 0) { int n = d_lines(SMALL, px + EDGE, y + 34, "This connection is not secure. Others on the network may be able to read your password.", pw - 2 * EDGE, 28, 3, RED, 1, 1); y += 18 + 28 * (float)n; }
  y = set_row(7, y, "Check for updates", "", g_set.update_check);
  y = set_row(6, y, "Allow video while driving (dangerous)", "", g_set.drive_video);
  { int n = d_lines(SMALL, px + EDGE, y + 34, "Watching video while driving is dangerous, and against the law in many countries. You are responsible for using this. It turns off when the app starts again.", pw - 2 * EDGE, 28, 4, RED, 1, 1); y += 18 + 28 * (float)n; }
  y += 24;
  button(H_LOGOUT, 0, px + EDGE, y, 220, 60, "Sign Out", 0); button(H_CLIP, 0, px + EDGE + 240, y, 300, 60, "Test clip from USB", 0);
  y += 90;
  d_text(SMALL, px + EDGE, y + 10, "Senstream " APP_VERSION, 400, FAINT, 1);
  d_text(SMALL, px + EDGE, y + 38, UNOFFICIAL, pw - 2 * EDGE, FAINT, 1);
  most = y + 68 - start - (bottom - top);
  on_page = 0;
}

/* ---- who uses it ---- */
static void show_users(float top, float bottom)
{
  float x = px + EDGE, w = pw - 2 * EDGE, y = top + 12;
  clip_to(px, top, pw, bottom - top);
  for (int i = -1; i < g_other_count; i++) {           /* -1: the one using it now */
    const char *name = i < 0 ? g_set.name : g_others[i].name, *at = i < 0 ? g_set.address : g_others[i].address;
    float q = i < 0 ? 0 : hot(H_USER, i, 0, x, y, w, 88);
    if (q > 0) d_box(x - 8, y + 2, w + 16, 84, 10, CARD, q);
    d_box(x, y + 14, 60, 60, 30, i < 0 ? BLUE : LIFT, 1);
    char first[8] = { name[0], 0 };
    for (int k = 1; k < 4 && ((u8)name[k] & 0xC0) == 0x80; k++) first[k] = name[k];      /* the first letter, also when it is two bytes or more */
    centred(NORMAL, x + 30, y + 54, first, 50, INK, 1);
    d_text(NORMAL, x + 80, y + 40, name, w - 260, INK, 1); d_text(SMALL, x + 80, y + 70, at, w - 260, DIM, 1);
    if (i < 0) d_text(SMALL, x + w - d_width(SMALL, "Signed in"), y + 52, "Signed in", 200, BLUE, 1);
    d_box(x, y + 87, w, 1, 0, LIFT, 0.7f);
    y += 88;
  }
  if (g_other_count < OTHERS) button(H_ADD_USER, 0, x, y + 28, 240, 60, "Add User", 0);
}

/* ---- setting up ---- */
static void keyboard(float bottom)
{
  float kh = 66, y = bottom - 5 * kh - 8, w = (pw - 16) / (signs ? 11 : 10);      /* as many as the longest row has */
  for (int r = 0; r < 4; r++, y += kh) {
    const char *k = KEYS[signs ? 2 : shift][r];
    int n = 0;
    for (const char *s = k; *s; s++) if (((u8)*s & 0xC0) != 0x80) n++;
    float x = px + (pw - (float)n * w) / 2;
    for (int i = 0; i < n; i++, x += w) {
      char t[3] = { *k++, 0, 0 };
      int code = (u8)t[0];
      if (code >= 0x80) { t[1] = *k++; code = (code & 31) << 6 | (t[1] & 63); }
      float p = hot(H_KEY, code, r, x, y, w, kh);
      if (finger.drag == 4 && pressed.id == H_KEY && r == pressed.b && (code | 32) == (pressed.a | 32)) { pressed.x = x; pressed.y = y; pressed.w = w; }      /* the keys can move under the finger: the accents follow */
      d_box(x + 3, y + 3, w - 6, kh - 6, 9, p > 0 ? BLUE : LIFT, 1);
      centred(NORMAL, x + w / 2, y + kh / 2 + 9, t, w, INK, 1);
    }
  }
  static const struct { int code; float w; const char *text; } LAST[4] = { { K_SHIFT, 2, "Shift" }, { K_SIGNS, 2, "#+=" }, { K_SPACE, 4.5f, "Space" }, { K_DELETE, 2.5f, "Delete" } };
  float x = px + 8, letter = w;
  w = (pw - 16) / 11;                                  /* the last row stays as it is with the signs */
  for (int i = 0; i < 4; x += LAST[i++].w * w) {
    float p = hot(H_KEY, LAST[i].code, 9, x, y, LAST[i].w * w, kh);
    int on = (LAST[i].code == K_SHIFT && shift) || (LAST[i].code == K_SIGNS && signs);
    d_box(x + 3, y + 3, LAST[i].w * w - 6, kh - 6, 9, p > 0 || on ? BLUE : CARD, 1);
    centred(SMALL, x + LAST[i].w * w / 2, y + kh / 2 + 7, LAST[i].text, 200, INK, 1);
  }
  w = letter;
  held.open = held.n = 0;
  if (!finger.on || finger.drag != 4 || pressed.id != H_KEY) return;
  for (int i = 0; i < (int)(sizeof ACCENTS / sizeof *ACCENTS); i++)      /* a letter held down: its accents over it, capitals for a capital */
    if (ACCENTS[i].key == (held.key | 32)) for (int k = 0; k < 7 && ACCENTS[i].alt[k]; k++) { int c = ACCENTS[i].alt[k]; held.alt[held.n++] = held.key & 32 || c == 0xDF ? c : c == 0xFF ? 0x178 : c - 32; }
  if (!held.n) return;
  if (now - held.t < 450) { moving = 1; return; }      /* drawn again when it is time */
  held.open = 1; held.w = w; held.h = kh; held.y = pressed.y - kh - 6; held.x = pressed.x + pressed.w / 2 - w * (float)held.n / 2;
  if (held.x < px + 8) held.x = px + 8;
  if (held.x + w * (float)held.n > px + pw - 8) held.x = px + pw - 8 - w * (float)held.n;
  d_box(held.x - 6, held.y - 6, w * (float)held.n + 12, kh + 12, 14, BACK, 1);
  for (int i = 0; i < held.n; i++) {
    char t[3] = { (char)(0xC0 | held.alt[i] >> 6), (char)(0x80 | (held.alt[i] & 63)), 0 };
    float x = held.x + (float)i * w;
    d_box(x + 3, held.y + 3, w - 6, kh - 6, 9, i == held.at ? BLUE : LIFT, 1);
    centred(NORMAL, x + w / 2, held.y + kh / 2 + 9, t, w, INK, 1);
  }
}
static void text_field(int which, float y, const char *name, const char *text, const char *example)
{
  float x = px + EDGE, w = pw - 2 * EDGE - (which == 3 ? 216 : 0);
  char s[100];
  hot(H_FIELD, which, 0, x, y, w, 96);
  d_text(SMALL, x, y + 20, name, w, DIM, 1);
  d_box(x, y + 32, w, 60, 10, field == which ? BLUE : LIFT, 1); d_box(x + 2, y + 34, w - 4, 56, 8, CARD, 1);
  if (which == 2) { int n = 0; for (const char *c = text; *c && n < 40; c++) if (((u8)*c & 0xC0) != 0x80) s[n++] = '*'; s[n] = 0; text = s; }
  while (d_width(NORMAL, text) > w - 50) { text++; while (((u8)*text & 0xC0) == 0x80) text++; }      /* its end is what is being typed */
  if (*text) d_text(NORMAL, x + 16, y + 71, text, w, INK, 1); else d_text(NORMAL, x + 16, y + 71, example, w - 30, FAINT, 1);
  if (field == which) { if (now / 500 % 2) d_box(x + 18 + d_width(NORMAL, text), y + 44, 2.5f, 36, 1, INK, 1); moving = 1; }
}
static void set_up(void)
{
  float bottom = py + ph, cx = px + pw / 2, w = pw - 2 * EDGE, y;
  int state = login_state;
  clip_to(px, py, pw, ph);
  if (!tile && g_other_count && !g_set.token[0]) button(H_CANCEL_ADD, 0, px + pw - EDGE - 160, py + 12, 160, 56, "Cancel", 0);      /* another one is signed in */
  if (tile) {
    centred(BIG, cx, free_y + 120, "Senstream", w, INK, 1);
    centred(NORMAL, cx, free_y + 170, "Open in full screen to set up.", w, DIM, 1);
    button(H_FULL, 0, cx - 130, free_y + 215, 260, 64, "Full screen", 1);
    return;
  }
  if (state == LOGIN_CODE) {
    char t[24];
    int n = 0;
    centred(NORMAL, cx, py + 130, login_server[0] ? login_server : "Jellyfin", w, DIM, 1);
    centred(BIG, cx, py + 185, "Quick Connect code", w, INK, 1);
    d_box(cx - 200, py + 235, 400, 110, 18, CARD, 1);
    for (int i = 0; login_code[i] && n < 20; i++) { if (i == 3) t[n++] = ' '; t[n++] = login_code[i]; t[n++] = ' '; }
    t[n ? n - 1 : 0] = 0;
    centred(BIG, cx, py + 304, t, 390, INK, 1);
    d_lines(NORMAL, px + 80, py + 410, "To sign in, open Jellyfin on a device where you are already signed in, select Quick Connect in the user menu and enter this code.", pw - 160, 38, 5, DIM, 1, 1);
    dots(cx, py + 580, 0.6f);
    button(H_USE_PASSWORD, 0, cx - 170, bottom - 180, 340, 60, "Manual Login", 0); button(H_OTHER, 0, cx - 170, bottom - 100, 340, 60, "Change Server", 0);
    return;
  }
  if (!other_server && (typing_login || state == LOGIN_NO_CODES)) {
    if (field == 0) field = 1;
    d_text(BIG, px + EDGE, py + 58, "Please sign in", w, INK, 1);
    text_field(1, py + 84, "Username", user, ""); text_field(2, py + 190, "Password", password, "");
    y = py + 312;
    if (state == LOGIN_WORKING) dots(px + EDGE + 100, y + 30, 1); else button(H_LOGIN, 0, px + EDGE, y, 200, 60, "Sign In", 1);
    button(H_USE_CODE, 0, px + EDGE + 216, y, 250, 60, "Quick Connect", 0); button(H_OTHER, 0, px + EDGE + 482, y, 218, 60, "Change Server", 0);
    if (state == LOGIN_FAILED || state == LOGIN_NO_CODES) d_lines(SMALL, px + EDGE, y + 94, login_text, w, 28, 3, state == LOGIN_FAILED ? RED : DIM, 1, 1);
    keyboard(bottom);
    return;
  }
  field = 0;
  d_text(BIG, px + EDGE, py + 58, "Connect to Server", w, INK, 1);
  text_field(0, py + 84, "Host", address, "https://jellyfin.example.com");
  float q = hot(H_CHECK, 0, 0, px + EDGE, py + 190, w, 70);
  static float knob = 1;
  knob = to(knob, (float)g_set.check, 60);
  d_box(px + EDGE, py + 208, 64, 34, 17, g_set.check ? BLUE : LIFT, 1 - 0.3f * q); d_box(px + EDGE + 4 + 30 * knob, py + 212, 26, 26, 13, INK, 1);
  d_text(NORMAL, px + EDGE + 82, py + 234, "Validate certificate", 300, INK, 1);
  if (state == LOGIN_WORKING) dots(px + pw - EDGE - 100, py + 226, 1); else button(H_CONNECT, 0, px + pw - EDGE - 200, py + 194, 200, 62, "Connect", 1);
  const char *say = state == LOGIN_FAILED ? login_text : !str_find(address, "http://") ? "This connection is not secure. Others on the network may be able to read your password."
                  : !g_set.check ? "The server's certificate is not checked. Only use this with your own server." : "Video uses about 300 MB to 1.4 GB of data per hour.";
  d_lines(SMALL, px + EDGE, py + 296, say, w, 28, 4, state == LOGIN_FAILED ? RED : DIM, 1, 1);
  d_lines(SMALL, px + EDGE, py + 436, UNOFFICIAL, w - 330, 28, 2, FAINT, 1, 1);
  button(H_CLIP, 0, px + pw - EDGE - 300, py + 414, 300, 60, "Test clip from USB", 0);
  keyboard(bottom);
}

/* ---- search ---- */
static void show_search(page *p, float top, float bottom)      /* the field stays where it is; the keyboard is there while it is typed in */
{
  int keys = field == 3 && !tile;
  float end = keys ? bottom - 5 * 66 - 8 : bottom;
  show_page(p, top + 104, end);
  clip_to(px, top, pw, bottom - top);
  text_field(3, top, "", words, "Search");
  button(H_FIND, 0, px + pw - EDGE - 200, top + 32, 200, 60, "Search", 1);
  if (keys) keyboard(bottom);
}

/* ---- the player ---- */
static void show_picks(float a)                        /* in place of the buttons over the film */
{
  static const char *const NAME[3] = { "Audio", "Subtitles", "Quality" };
  set_picks();
  int has[3] = { picks->loaded && picks->sound_count > 1, picks->loaded && picks->sub_count, 1 }, failed = !picks->busy && !picks->loaded, rows = has[0] + has[1] + 1 + (picks->busy || failed ? 1 : 0);      /* each only when it has something to pick */
  float w = pw - 2 * EDGE - 56 > 620 ? 620 : pw - 2 * EDGE - 56, x = px + (pw - w) / 2, h = 20 + (float)rows * 64 + 24 + 60 + 28, y = py + (ph - h) / 2;
  if (y < py + 110) y = py + 110;
  d_box(x - 28, y, w + 56, h, 18, BACK, 0.92f * a);
  y += 20;
  if (picks->busy) { dots(px + pw / 2, y + 32, a); y += 64; moving = 1; }
  if (failed) { d_text(SMALL, x, y + 40, picks->error[0] ? picks->error : "The audio and subtitles could not be read.", w, DIM, a); y += 64; }      /* the quality can still be changed */
  for (int k = 0; k < 3; k++) {
    if (!has[k]) continue;
    const char *v = k == 0 ? picks->sounds[picks->sound_at].name : k == 2 ? QUALITY[picks_quality] : picks->sub_at < 0 ? "Off" : picks->subs[picks->sub_at].name;
    float q = hot(H_TRACK, k, 0, x, y, w, 64);
    if (q > 0) d_box(x - 8, y + 2, w + 16, 60, 10, CARD, q * a);
    d_text(NORMAL, x, y + 42, NAME[k], 220, INK, a);
    d_text(NORMAL, x + 220, y + 42, v[0] ? v : "Default", w - 220, BLUE, a);
    d_box(x, y + 63, w, 1, 0, LIFT, 0.7f * a);
    y += 64;
  }
  button(H_PICKS_DONE, 0, x + w - 200, y + 24, 200, 60, "Done", 1);
}
static void show_player(rect *film)
{
  static float seen;
  int film_on = !pl.sound_only && pl.show != SHOW_NOTHING, stay = !film_on || pl.show != SHOW_PAUSE || now - touched < 3000 || bar_at >= 0 || picks;
  float cx = px + pw / 2, cy = (free_y + py + ph) / 2, a;                          /* the picture has the whole place, the buttons are in the free part of it */
  clip_to(px, py, pw, ph);
  seen = to(seen, stay ? 1 : 0, 90);
  if (film_on && pl.show == SHOW_PAUSE && stay) moving = 1;      /* until they go */
  a = seen;
  if (film_on) { film->x = px; film->y = py; film->w = pw; film->h = ph; }
  if (a <= 0) return;
  if (pl.sound_only) {
    float s = tile ? 150 : 300, y = !tile ? py + 110 : free_y - py > s ? (py + free_y - s) / 2 : free_y + 66;      /* nothing to press on the cover: it goes above the buttons */
    u32 since;
    float aspect;
    if (tile) song(y, s, pw - s - (ROOF ? 2 * EDGE + 24 : 250));      /* without that part the button for the full screen is beside it */
    else { int art = art_get(&pl.now, SHAPE_SQUARE, now, &since, &aspect); if (art >= 0) d_art(art, aspect, cx - s / 2, y, s, s, 14, 1); else d_box(cx - s / 2, y, s, s, 14, CARD, 1);
      centred(BIG, cx, y + s + 60, pl.now.name, pw - 80, INK, 1); centred(NORMAL, cx, y + s + 98, pl.now.sub, pw - 80, DIM, 1); }
    cy = tile ? py + ph - 130 : py + ph - 220;
  } else if (tile) d_box(px, py, pw, ph, 0, 0, 0.45f * a);
  else { d_box(px, py, pw, 110, 0, 0, 0.55f * a); d_box(px, py + ph - 120, pw, 120, 0, 0, 0.55f * a); }

  back_button(free_y, 110, free_y + 46, a);
  if (!pl.sound_only) { float x = px + (ROOF ? EDGE : TITLE_X); d_text(NORMAL, x, py + 42, pl.now.name, pw - TITLE_X - 110, INK, a); d_text(SMALL, x, py + 72, pl.now.sub, pw - TITLE_X - 110, DIM, a); }
  if (tile) { hot(H_FULL, 0, 0, px + pw - 100, free_y, 100, 84); full_sign(px + pw - EDGE - 20, free_y + 42, 1, a); }
  if (picks) { show_picks(a); return; }
  int ends = pl.length > 0;                            /* a test clip has no length: no going back and forth */
  if (ends && pl.show != SHOW_NOTHING) {
    round_button(H_EARLIER, cx - 130, cy, 40, a); centred(SMALL, cx - 130, cy + 7, "\xE2\x88\x92""10 s", 80, INK, a);
    round_button(H_LATER, cx + 130, cy, 40, a); centred(SMALL, cx + 130, cy + 7, "+30 s", 80, INK, a);
  }
  if (pl.next) { round_button(H_NEXT, cx + 240, cy, 40, a); d_triangle(cx + 236, cy, 13, INK, a); d_box(cx + 250, cy - 13, 4, 26, 1.5f, INK, a); }
  if (pl.sound_only) { round_button(H_STOP, cx - 240, cy, 40, a); d_box(cx - 251, cy - 11, 22, 22, 3, INK, a); }
  else if (!tile && pl.now.id[0] && pl.show != SHOW_NOTHING) {      /* audio, subtitles and quality: three lines with a knob on each. A clip from a stick has none of them */
    static const float KNOB[3] = { 16, 4, 11 };
    round_button(H_PICKS, cx - 240, cy, 40, a);
    for (int k = 0; k < 3; k++) { float y = cy - 10 + (float)k * 9; d_box(cx - 254, y, 28, 2, 1, INK, a); d_box(cx - 254 + KNOB[k], y - 3, 6, 8, 2, INK, a); }
  }
  if (pl.show == SHOW_BUSY) { d_box(cx - 52, cy - 52, 104, 104, 52, LIFT, 0.8f * a); dots(cx, cy, a); }
  else {
    round_button(H_TOGGLE, cx, cy, 52, a);
    if (pl.show == SHOW_PAUSE) { d_box(cx - 16, cy - 21, 10, 42, 2.5f, INK, a); d_box(cx + 6, cy - 21, 10, 42, 2.5f, INK, a); } else d_triangle(cx, cy, 23, INK, a);
  }
  if (pl.text && pl.text[0]) {
    int n = d_lines(NORMAL, 0, 0, pl.text, pw - 120, 34, 3, INK, 1, 0);
    float y = cy + 70, h = (float)n * 34 + 20;
    if (pl.sound_only) y = cy - 70 - h;
    d_box(px + 40, y, pw - 80, h, 14, 0, 0.7f);
    d_lines(NORMAL, px + 60, y + 36, pl.text, pw - 120, 34, 3, INK, 1, 1);
  }
  if (!ends) return;
  char t[24];
  u32 at = bar_at >= 0 ? (u32)(bar_at * (float)pl.length) : pl.at;
  float k = (float)at / (float)pl.length, y = py + ph - 44;
  bar_x = px + 110; bar_w = pw - 220;
  hot(H_BAR, 0, 0, bar_x - 20, y - 30, bar_w + 40, 60);
  if (k > 1) k = 1;
  d_box(bar_x, y - 3, bar_w, 6, 3, INK, 0.25f * a); d_box(bar_x, y - 3, bar_w * k, 6, 3, BLUE, a);
  float kr = bar_at >= 0 ? 14 : 9;
  d_box(bar_x + bar_w * k - kr, y - kr, 2 * kr, 2 * kr, kr, INK, a);
  clock_text(t, sizeof t, at); d_text(SMALL, bar_x - 18 - d_width(SMALL, t), y + 7, t, 100, INK, a);
  clock_text(t, sizeof t, pl.length); d_text(SMALL, bar_x + bar_w + 18, y + 7, t, 100, DIM, a);
}
static float small_player(void)                        /* music goes on under the pages; gives where they end */
{
  float h = tile ? 66 : 84, y = py + ph - h, cy = y + h / 2;
  clip_to(px, py, pw, ph);
  hot(H_OPEN_PLAYER, 0, 0, px, y, pw, h);
  d_box(px, y, pw, h, 0, CARD, 1);
  if (pl.length) d_box(px, y, pw * ((float)pl.at / (float)pl.length), 3, 0, BLUE, 1);
  u32 since;
  float aspect;
  int art = art_get(&pl.now, SHAPE_SQUARE, now, &since, &aspect);
  if (art >= 0) d_art(art, aspect, px + 12, y + 10, h - 20, h - 20, 6, 1);
  d_text(NORMAL, px + h + 8, cy - (tile ? -2 : 2), pl.now.name, pw - h - 130, INK, 1);
  d_text(SMALL, px + h + 8, cy + (tile ? 24 : 26), pl.now.sub, pw - h - 130, DIM, 1);
  float cx = px + pw - 56;
  hot(H_TOGGLE, 0, 0, cx - 50, y, 106, h);
  if (pl.show == SHOW_BUSY) dots(cx, cy, 1);
  else if (pl.show == SHOW_PAUSE) { d_box(cx - 13, cy - 16, 8, 32, 2, INK, 1); d_box(cx + 5, cy - 16, 8, 32, 2, INK, 1); }
  else d_triangle(cx, cy, 17, INK, 1);
  return y;
}

/* ---- a frame ---- */
static int drawn_login = -1;
int ui_frame(u32 ticks, rect *film, float *zoomed)
{
  memset(film, 0, sizeof *film);
  os_lock(LOCK_UI);
  *zoomed = zoom == 2 ? 1 : zoom ? 1 / 3.0f : 0;
  gone = ticks - now;
  if (gone > 100) gone = 16;                           /* nothing was drawn for a while: begin gently */
  now = ticks;
  moving = 0; art_news = 0;                            /* before anything is read: a change from now on sets it again */
  spot_count = band_count = 0;
  for (int i = 0; i < 8; i++) if (trash[i] && !trash[i]->busy) { page_free(trash[i]); trash[i] = 0; }
  if (pw <= 0 || ph <= 0) { os_unlock(LOCK_UI); return 0; }
  press = pressed.id ? to(press, 1, 40) : 0;
  int state = drawn_login = login_state, in = state == LOGIN_IN;
  update_drawn = update_ready;
  if (picks && (!player_open || tile || pl.sound_only || pl.show == SHOW_NOTHING || !str_eq(pl.now.id, picks_id))) close_picks();      /* it is of the film that plays, in the full screen */
  if (player_open) show_player(film);
  else if (login_switching) { clip_to(px, py, pw, ph); dots(px + pw / 2, py + ph / 2, 1); }      /* before the setup: Connect would sign out the one who is coming back */
  else if (!in) { if (depth && state != LOGIN_WORKING) { close_pages(); settings_open = 0; } users_open = 0; set_up(); }
  else {
    if (!depth) { typing_login = other_server = 0; open_page(FILL_HOME, 0); }
    if (home_next && !home_next->busy && !finger.on) {      /* a newer home page takes the place of the old one, where that was */
      if (home_next->loaded && depth) { home_next->y = stack[0]->y; throw_away(stack[0]); stack[0] = home_next; } else throw_away(home_next);
      home_next = 0;
    }
    float top = free_y + HEADER_H, bottom = pl.show != SHOW_NOTHING && pl.sound_only ? small_player() : py + ph;
    page *p = depth ? stack[depth - 1] : 0;
    if (p && p->busy) moving = 1;                        /* what comes has to be drawn, also when nothing else moves by then */
    on_search = p && p->fill == FILL_SEARCH;
    if (settings_open) show_settings(top, bottom);
    else if (users_open) show_users(top, bottom);
    else if (on_search) show_search(p, top, bottom);
    else if (p) show_page(p, top, bottom);
    header(settings_open ? "Settings" : users_open ? "Users" : on_search ? "Search" : p && depth > 1 && p->fill == FILL_GRID ? p->about.name : depth > 1 ? "" : "Senstream", settings_open || users_open || depth > 1);
  }
  os_unlock(LOCK_UI);
  return 1;
}
int ui_moving(void)
{
  int fresh = 0;
  if (moving || art_news || login_state != drawn_login || update_ready != update_drawn) return 1;
  os_lock(LOCK_UI);
  if (home_next && !home_next->busy && !finger.on) fresh = 1;
  os_unlock(LOCK_UI);
  return fresh;
}

void ui_place(int x, int y, int w, int h, int from, int small) { os_lock(LOCK_UI); px = (float)x; py = (float)y; pw = (float)w; ph = (float)h; free_y = (float)from; tile = small; touched = now; moving = 1; os_unlock(LOCK_UI); }

void ui_playing(const ui_player *p)
{
  os_lock(LOCK_UI);
  int was = pl.show;
  if (p->show != pl.show || p->text != pl.text || p->at / 500 != pl.at / 500 || !str_eq(p->now.id, pl.now.id)) moving = 1;
  if (p->show != pl.show && p->show == SHOW_PAUSE) touched = now;
  pl = *p;
  update_wait = pl.active;
  if (was != SHOW_NOTHING && pl.show == SHOW_NOTHING) {      /* over: what was seen is under Continue watching now, or no longer */
    if (!(p->text && p->text[0])) player_open = 0;
    if (depth && !home_next && login_state == LOGIN_IN) home_next = new_page(FILL_HOME, 0);
    page *top = depth ? stack[depth - 1] : 0;
    if (top && top->fill == FILL_MOVIE && top->loaded && !top->busy && login_state == LOGIN_IN) jelly_fill(top);      /* how far it has been seen now */
  }
  os_unlock(LOCK_UI);
}
void ui_start(void) { str_copy(address, sizeof address, g_set.address[0] ? g_set.address : "https://"); str_copy(user, sizeof user, g_set.name); }
