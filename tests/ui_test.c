/* ui_test.c - the screens without a screen: time is made up, touches go in as in the car, and what can be pressed is looked up in
 * browse.c. OpenGL is a stand-in that takes everything. Run by ui_test.py, against a Jellyfin made for testing.
 *   ui_test story            what a user does, step by step
 *   ui_test monkey <seed>    touches anywhere, for memory errors */
#include "../core/browse.c"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void host_folders(const char *project, const char *data);
static int fails, texts;
static char seen_text[60000];
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "ok   " : "FAIL ", what); fails += !ok; }

/* ---- the stand-in for OpenGL ---- */
static int gl_any(void) { return 0; }
static int gl_one(void) { return 1; }
static void gl_status(unsigned a, unsigned b, int *v) { (void)a; (void)b; *v = 1; }
static void gl_get(unsigned a, int *v) { (void)a; *v = 0; }
static void *find(const char *n)
{
  if (!strcmp(n, "glGetShaderiv") || !strcmp(n, "glGetProgramiv") || !strcmp(n, "glGetVertexAttribiv")) return (void *)gl_status;
  if (!strcmp(n, "glGetIntegerv")) return (void *)gl_get;
  if (!strcmp(n, "glCreateShader") || !strcmp(n, "glCreateProgram")) return (void *)gl_one;
  return (void *)gl_any;
}

static u32 t0;
static ui_player fake;
static int started, frames, staying;                   /* staying: the monkey may not log out, nor mark films played: other tests use them */
static void frame(void) { u32 r = os_ticks(); if ((int)(r - t0) > 0) t0 = r; ui_playing(&fake); if (ui_moving()) { draw_all(0, 0, 0, 0, 0, t0); frames++; } }
static void run_ms(int ms) { for (int i = 0; i < ms; i += 16) { t0 += 16; frame(); } }
static void begin(void) { memset(&fake, 0, sizeof fake); fake.now = ui_queue[ui_at]; fake.show = SHOW_PAUSE; fake.at = ui_from; fake.length = fake.now.length; fake.sound_only = fake.now.playable == 2; fake.next = ui_at + 1 < ui_count; started++; }
static int does(int what)
{
  if (what == UI_START) begin();
  if (what == UI_STOP) fake.show = SHOW_NOTHING;
  if (what == UI_FULL) ui_place(10, 56, 748, 856, 56, 0);
  if (what == UI_TOGGLE) fake.show = fake.show == SHOW_PAUSE ? SHOW_PLAY : SHOW_PAUSE;
  if (what == UI_SEEK) fake.at = ui_from;
  if (what == UI_NEXT && ui_at + 1 < ui_count) { ui_at++; ui_from = 0; begin(); }
  if (what == UI_CLIP) { memset(&fake, 0, sizeof fake); fake.show = SHOW_PAUSE; }
  return what;
}
static spot *find_spot(int id, int a, int b) { for (int i = 0; i < spot_count; i++) if (spots[i].id == id && (a < 0 || spots[i].a == a) && (b < 0 || spots[i].b == b)) return &spots[i]; return 0; }
static int tap_at(float x, float y)                    /* gives what it did, as the finger landed or as it was lifted */
{
  int d = does(ui_touch(0, (int)x, (int)y, t0)); run_ms(60);
  if (staying && (pressed.id == H_LOGOUT || pressed.id == H_PLAYED)) pressed.id = H_NONE;
  int u = does(ui_touch(1, (int)x, (int)y, t0)); run_ms(40);
  if (d && u) { printf("      one press did two things: %d, %d\n", d, u); fails++; }
  return d ? d : u;
}
static int tap(int id, int a, int b)
{
  spot *s = find_spot(id, a, b);
  if (!s) { printf("      cannot be pressed: %d %d %d\n", id, a, b); fails++; return -1; }
  return tap_at(s->x + s->w / 2, s->y + s->h / 2);
}
static void swipe(float x0, float y0, float x1, float y1) { does(ui_touch(0, (int)x0, (int)y0, t0)); for (int i = 1; i <= 8; i++) { run_ms(16); does(ui_touch(2, (int)(x0 + (x1 - x0) * i / 8), (int)(y0 + (y1 - y0) * i / 8), t0)); } does(ui_touch(1, (int)x1, (int)y1, t0)); }
static float fx, fy;                                   /* where the finger is */
static int land(int id, int a, int b) { spot *s = find_spot(id, a, b); if (!s) { printf("      cannot be pressed: %d %d %d\n", id, a, b); fails++; return -1; } fx = s->x + s->w / 2; fy = s->y + s->h / 2; return does(ui_touch(0, (int)fx, (int)fy, t0)); }
static int slide(float dx, float dy) { int r = 0; for (int i = 0; i < 8; i++) { run_ms(16); fx += dx / 8; fy += dy / 8; r |= does(ui_touch(2, (int)fx, (int)fy, t0)); } return r; }
static int lift(void) { int r = does(ui_touch(1, (int)fx, (int)fy, t0)); run_ms(40); return r; }
static int until(int (*f)(void), int ms) { for (int i = 0; i < ms / 10; i++) { frame(); if (f()) return 1; os_sleep(10); } return f(); }
static int is_in(void) { return login_state == LOGIN_IN; }
static int refused(void) { return login_state == LOGIN_FAILED; }
static int has_code(void) { return login_state == LOGIN_CODE; }
static int filled(void) { return depth && !stack[depth - 1]->busy && !home_next; }
static int settled(void) { return !login_switching && (login_state == LOGIN_IN || login_state == LOGIN_NONE); }
static page *top(void) { return stack[depth - 1]; }
static int picks_there(void) { return picks && picks->loaded && picks_set; }
static int big_back(float w, float h)                  /* at least that big, and over nothing else that can be pressed */
{
  spot *b = find_spot(H_BACK, -1, -1);
  if (!b || b->w < w || b->h < h) { printf("      %d x %d\n", b ? (int)b->w : 0, b ? (int)b->h : 0); return 0; }
  for (spot *s = spots; s < spots + spot_count; s++) if (s != b && s->x < b->x + b->w && b->x < s->x + s->w && s->y < b->y + b->h && b->y < s->y + s->h) { printf("      over %d\n", s->id); return 0; }
  return 1;
}
static int low_buttons(void)                           /* in the small place: nothing to press where a press is for the unit */
{
  for (spot *s = spots; s < spots + spot_count; s++) if (s->y < 499) { printf("      %d is at %d\n", s->id, (int)s->y); return 0; }
  return 1;
}
static void word(const char *s) { for (; *s; s++) { int upper = *s >= 'A' && *s <= 'Z', sign = !strchr("abcdefghijklmnopqrstuvwxyz1234567890.-/", *s | (upper ? 32 : 0)); if (upper) tap(H_KEY, K_SHIFT, -1); if (sign) tap(H_KEY, K_SIGNS, -1); if (*s == '-' || *s == '.' || *s == '/' || !sign || 1) tap(H_KEY, *s, -1); if (sign) tap(H_KEY, K_SIGNS, -1); } }

static void story(const char *server_, const char *name, const char *pass)
{
  int cap;
  ui_place(8, 320, 748, 576, 499, 1); run_ms(50);
  check("in the small place there is only the way to the full screen", find_spot(H_FULL, -1, -1) && spot_count == 1);
  check("full screen is asked for as the finger lands", land(H_FULL, -1, -1) == UI_FULL); run_ms(300);
  check("and lifting it presses nothing on the setup that is there now", lift() == UI_NOTHING && login_state == LOGIN_NONE && g_set.check && !fake.show); run_ms(50);
  check("then it asks for the server", find_spot(H_CONNECT, -1, -1) != 0);
  while (field_text(&cap)[0]) tap(H_KEY, K_DELETE, -1);
  { spot *k = find_spot(H_KEY, 'q', -1); float x = k->x + k->w / 2, y = k->y + k->h / 2;      /* a finger that lands on a key and slides off it */
    float was = *scroll_y;
    swipe(x, y, x + 3 * k->w, y + 2 * k->h); check("a key types as it is pressed, even if the finger slides off", str_eq(field_text(&cap), "q")); tap(H_KEY, K_DELETE, -1);
    swipe(x, y, x, y - 300); check("a finger that slides up from a key does not move the page", *scroll_y == was); tap(H_KEY, K_DELETE, -1);
    spot a = *find_spot(H_KEY, 'a', -1), s = *find_spot(H_KEY, 's', -1);      /* a copy: the spots are drawn again */
    does(ui_touch(0, (int)(a.x + a.w / 2), (int)(a.y + a.h / 2), t0)); run_ms(30); does(ui_touch(1, (int)(s.x + s.w / 2), (int)(s.y + s.h / 2), t0)); run_ms(30);
    check("a finger lifted on the next key types only the key it pressed", str_eq(field_text(&cap), "a")); tap(H_KEY, K_DELETE, -1);
    does(ui_touch(0, (int)(a.x + a.w / 2), (int)(a.y + a.h / 2), t0)); run_ms(30); does(ui_touch(1, -1000, -1000, t0)); run_ms(30);
    check("a press the screen cancels still types", str_eq(field_text(&cap), "a")); tap(H_KEY, K_DELETE, -1);
    spot sl = *find_spot(H_KEY, '/', -1);
    for (int i = 0; i < 2; i++) { does(ui_touch(0, (int)(sl.x + sl.w / 2), (int)(sl.y + sl.h / 2), t0)); run_ms(16); does(ui_touch(1, (int)(sl.x + sl.w / 2), (int)(sl.y + sl.h / 2), t0)); run_ms(16); }
    check("two quick presses on / give //", str_eq(field_text(&cap), "//")); while (field_text(&cap)[0]) tap(H_KEY, K_DELETE, -1);
    spot e = *find_spot(H_KEY, 'e', -1); int ex = (int)(e.x + e.w / 2), ey = (int)(e.y + e.h / 2);      /* held down: its accents */
    does(ui_touch(0, ex, ey, t0)); run_ms(60); check("a short tap shows no accents", !held.open); does(ui_touch(1, ex, ey, t0)); run_ms(30);
    check("and types only the letter", str_eq(field_text(&cap), "e")); tap(H_KEY, K_DELETE, -1);
    does(ui_touch(0, ex, ey, t0)); run_ms(500); check("a letter held down shows its accents over it", held.open && held.n == 4 && held.alt[1] == 0xE8 && held.y < e.y);
    does(ui_touch(2, (int)(held.x + held.w * 1.5f), (int)(held.y + held.h / 2), t0)); run_ms(30); does(ui_touch(1, (int)(held.x + held.w * 1.5f), (int)(held.y + held.h / 2), t0)); run_ms(30);
    check("sliding to one and lifting types it, in place of the letter", str_eq(field_text(&cap), "\xC3\xA8")); tap(H_KEY, K_DELETE, -1);
    does(ui_touch(0, ex, ey, t0)); run_ms(500); does(ui_touch(1, ex, ey, t0)); run_ms(30); check("lifted on the key itself, it is only the letter", str_eq(field_text(&cap), "e")); tap(H_KEY, K_DELETE, -1);
    for (int i = 0; i < 3; i++) {                      /* where it is lifted counts, not where it moved last */
      does(ui_touch(0, ex, ey, t0)); run_ms(500); int ax = (int)(held.x + held.w * 1.5f), ay = (int)(held.y + held.h / 2);
      if (i < 2) { does(ui_touch(2, ax, ay, t0)); run_ms(30); }
      does(i == 0 ? ui_touch(1, -1000, -1000, t0) : i == 1 ? ui_touch(1, ex, ey, t0) : ui_touch(1, ax, ay, t0)); run_ms(30);
      check(i == 0 ? "a touch the screen cancels on an accent leaves the letter" : i == 1 ? "so does one that is lifted back on the key" : "one lifted on an accent types it, also without a move before", str_eq(field_text(&cap), i < 2 ? "e" : "\xC3\xA8"));
      tap(H_KEY, K_DELETE, -1); }
    does(ui_touch(0, ex, ey, t0)); run_ms(500); float was_y = held.y; ui_place(10, 56, 748, 700, 56, 0); run_ms(50); e = *find_spot(H_KEY, 'e', -1);
    check("the accents follow their key when the page changes its size", held.open && held.y != was_y && held.y == e.y - held.h - 6);
    does(ui_touch(1, -1000, -1000, t0)); ui_place(10, 56, 748, 856, 56, 0); run_ms(50); tap(H_KEY, K_DELETE, -1);
    tap(H_KEY, K_SHIFT, -1); e = *find_spot(H_KEY, 'E', -1); does(ui_touch(0, (int)(e.x + e.w / 2), (int)(e.y + e.h / 2), t0)); run_ms(500);
    does(ui_touch(2, (int)(held.x + held.w / 2), (int)(held.y + held.h / 2), t0)); run_ms(30); does(ui_touch(1, (int)(held.x + held.w / 2), (int)(held.y + held.h / 2), t0)); run_ms(30);
    check("with Shift, the accents are capitals", str_eq(field_text(&cap), "\xC3\x89") && !shift); while (field_text(&cap)[0]) tap(H_KEY, K_DELETE, -1); }
  word(server_); check("the address as it was typed", str_eq(address, server_)); if (!str_eq(address, server_)) printf("      %s\n", address);
  tap(H_CHECK, -1, -1); check("the certificate's check can be turned off", !g_set.check); tap(H_CHECK, -1, -1);
  land(H_CHECK, -1, -1); check("a button of the setup acts as the finger lands", !g_set.check); slide(0, 60); lift(); check("once, also when the finger slides off", !g_set.check); tap(H_CHECK, -1, -1);
  tap(H_CONNECT, -1, -1); check("a code is shown", until(has_code, 20000)); run_ms(50);
  tap(H_USE_PASSWORD, -1, -1); run_ms(50); check("the password can be typed instead", find_spot(H_LOGIN, -1, -1) != 0);
  word(name); tap(H_FIELD, 2, -1); word("wrong"); tap(H_LOGIN, -1, -1); until(refused, 20000); run_ms(100); check("a wrong password does not get in", login_state == LOGIN_FAILED && !password[0]);
  word(pass); tap(H_LOGIN, -1, -1); check("the right one does", until(is_in, 20000)); frame(); check("the home page comes", until(filled, 20000)); run_ms(300);
  page *home = top();
  int films = -1;
  for (int i = 0; i < home->rows; i++) if (str_eq(home->r[i].title, "Movies")) films = i;
  check("it has a row of films", films >= 0 && home->r[films].count >= 4);
  /* a newer version: the note on the home page */
  { static const char LIST[] = "{\"apps\": [{\"id\": \"0x00000001\", \"version\": \"9.0.0\"}, {\"id\": \"0x000000E8\", \"name\": \"Senstream\", \"version\": \"0.10.0\"}]}";
    char v[16];
    check("the list gives the version of this app's ID", update_read(LIST, sizeof LIST - 1, "0x000000E8", v, sizeof v) && str_eq(v, "0.10.0"));
    { static const char BAD[] = "{\"apps\": [{\"id\": \"0xE8\", \"version\": \"9.0.0\\r\\naddress=x\"}]}";
      check("a version with more than digits and dots is none", !update_read(BAD, sizeof BAD - 1, "0xE8", v, sizeof v) && !v[0]); }
    check("an ID that is not in the list gives none", !update_read(LIST, sizeof LIST - 1, "0x000000E9", v, sizeof v));
    check("the ID is a number, however it is written", update_read(LIST, sizeof LIST - 1, "0xe8", v, sizeof v) && update_read(LIST, sizeof LIST - 1, "232", v, sizeof v));
    check("versions are compared part by part", version_newer("0.10.0", "0.9.9") && version_newer("1.0.0", "0.99.0") && !version_newer("0.3.0", "0.3.0") && !version_newer("0.2.9", "0.3.0"));
    check("what is not a version is not newer", !version_newer("preview", "0.3.0") && !version_newer("0.4.0", "test"));
    { static const char LONG[] = "{\"apps\": [{\"id\": \"0xE8\", \"version\": \"1.0.0000000000000-beta\"}]}";
      check("nor one that is cut off", !update_read(LONG, sizeof LONG - 1, "0xE8", v, sizeof v) && !v[0]); }
    check("a number that does not fit is no version", !version_newer("0.4294967299.0", "0.1.0") && !version_newer("99999999999.0.0", "0.1.0"));
    fake.show = SHOW_PLAY; fake.text = "a text"; frame(); check("a text of the player does not hold the check back", !update_wait);
    fake.active = 1; frame(); check("something that is paused does", update_wait); memset(&fake, 0, sizeof fake); run_ms(50);
    check("no note while nothing newer is known", !find_spot(H_UPDATE_OK, -1, -1));
    str_copy(update_version, sizeof update_version, "99.0.0"); update_ready = 1; run_ms(50);
    check("a newer version brings the note", find_spot(H_UPDATE_OK, -1, -1) && find_spot(H_UPDATE_SKIP, -1, -1));
    tap(H_UPDATE_OK, -1, -1); check("Later takes it away", !find_spot(H_UPDATE_OK, -1, -1) && !g_set.skip_update[0]);
    update_seen = 0; moving = 1; run_ms(50);
    tap(H_UPDATE_SKIP, -1, -1); check("Skip this version takes it away and keeps that version", !find_spot(H_UPDATE_OK, -1, -1) && str_eq(g_set.skip_update, "99.0.0"));
    str_copy(update_version, sizeof update_version, "99.1.0"); moving = 1; run_ms(50);
    check("a newer one than that asks again", find_spot(H_UPDATE_OK, -1, -1) != 0);
    tap(H_SETTINGS, -1, -1); run_ms(300); tap(H_SET, 7, -1); u32 sn = 0; char *saved = (char *)os_load("settings.txt", &sn);
    check("the setting turns it off, and is kept", !g_set.update_check && saved && str_find(saved, "update_check=0") >= 0); os_free(saved);
    tap(H_BACK, -1, -1); run_ms(300); check("then there is no note", !find_spot(H_UPDATE_OK, -1, -1));
    tap(H_SETTINGS, -1, -1); run_ms(300); tap(H_SET, 7, -1); tap(H_BACK, -1, -1); run_ms(300); check("on again, the note is back", g_set.update_check && find_spot(H_UPDATE_OK, -1, -1));
    update_ready = 0; update_version[0] = g_set.skip_update[0] = 0; settings_save(); run_ms(50); }
  /* moving about */
  float row_y = 0; for (int i = 0; i < band_count; i++) if (bands[i].r == &home->r[films]) row_y = (bands[i].y0 + bands[i].y1) / 2;
  swipe(600, row_y, 300, row_y); float at = home->r[films].x; run_ms(1500); check("a row goes sideways and on by itself", at > 200 && home->r[films].x > at && home->y == 0);
  for (int i = 0; i < 6; i++) swipe(650, row_y, 100, row_y); run_ms(2500); float w = (float)home->r[films].count * 176 - 16 - 700; check("and stops at its end", home->r[films].x > w - 2 && home->r[films].x < w + 2);
  for (int i = 0; i < 6; i++) swipe(100, row_y, 700, row_y); run_ms(2500); check("and at its beginning", home->r[films].x == 0);
  int before = depth, s0 = started; swipe(400, 800, 400, 500); check("a swipe presses nothing", depth == before && started == s0); run_ms(2000); check("the page went down", home->y > 250);
  swipe(400, 400, 400, 900); swipe(400, 400, 400, 900); run_ms(2500); check("and up again", home->y == 0);
  land(H_CARD, films, 0); run_ms(60); check("a film is not opened as the finger lands", depth == 1 && pressed.id == H_CARD); slide(0, -200); lift(); check("nor by a scroll that begins on it", depth == 1 && home->y > 100);
  run_ms(2500); swipe(400, 400, 400, 900); swipe(400, 400, 400, 900); run_ms(2500);
  swipe(400, 800, 400, 400); run_ms(32); tap_at(300, 700); check("a touch stops what flies, and presses nothing", depth == before && started == s0); at = home->y; run_ms(300); check("and it stands", home->y == at);
  swipe(400, 400, 400, 900); swipe(400, 400, 400, 900); run_ms(2500);
  for (int n = 0; n < 10; n++) { tap(H_ALL, films, 0); if (depth != 2) { check("See all opens, every time", 0); break; } until(filled, 20000); run_ms(250); tap(H_BACK, -1, -1); if (depth != 1) { check("back, every time", 0); break; } run_ms(250); if (n == 9) check("See all and back, ten times", 1); }
  swipe(400, 400, 400, 900); run_ms(16); int d0 = depth; run_ms(1500); tap(H_ALL, films, 0); check("also after a swipe against the end", depth == d0 + 1); until(filled, 20000); run_ms(250);
  check("all films", top()->r[0].count == 8);
  check("the button to go back is big on a page", big_back(160, 76));
  ui_place(8, 320, 748, 576, 499, 1); run_ms(50); check("and in the small place", big_back(160, 60));
  { spot *c = find_spot(H_CARD, 0, 0); check("nothing there is to be pressed in the part that is the unit's", c && low_buttons()); }
  tap(H_BACK, -1, -1); run_ms(400);                    /* the rows of the home page: the unit takes a swipe to the side there, so there are arrows */
  { row *r = &top()->r[films]; r->x = 0; top()->y = 0; run_ms(100);
    for (int i = 0; i < 20 && !find_spot(H_ROW_ON, films, -1); i++) { top()->y += 60; run_ms(50); }
    check("a row has an arrow on, and none back at its beginning", find_spot(H_ROW_ON, films, -1) && !find_spot(H_ROW_BACK, films, -1) && low_buttons());
    tap(H_ROW_ON, films, -1); run_ms(1200); float most = (float)r->count * 176 - 16 - 700; check("it moves four films on", r->x == (704 < most ? 704 : most) && depth == 1);
    for (int i = 0; i < 5 && find_spot(H_ROW_ON, films, -1); i++) { tap(H_ROW_ON, films, -1); run_ms(1200); } check("then to the end, and there is no more", r->x == most && !find_spot(H_ROW_ON, films, -1));
    for (int i = 0; i < 5 && find_spot(H_ROW_BACK, films, -1); i++) { tap(H_ROW_BACK, films, -1); run_ms(1200); } check("and back to the beginning", r->x == 0 && !find_spot(H_ROW_BACK, films, -1));
    ui_place(10, 56, 748, 856, 56, 0); top()->y = 0; run_ms(100); check("no arrows in full screen", !find_spot(H_ROW_ON, -1, -1)); }
  tap(H_ALL, films, 0); until(filled, 20000); run_ms(250);
  /* played: on a film the other tests do not use; the first one has a place to resume from */
  int other = -1; for (int i = 0; i < top()->r[0].count; i++) if (str_find(top()->r[0].items[i].name, "A Very Long Film") >= 0) other = i;
  tap(H_CARD, 0, other); until(filled, 20000); run_ms(250);
  int was = top()->about.played; check("a film's page has Mark played", find_spot(H_PLAYED, -1, -1) != 0);
  tap(H_PLAYED, -1, -1); check("a press marks it played", top()->about.played == !was && top()->about.at == 0 && stack[depth - 2]->r[0].items[other].played == !was && home_next); run_ms(800);
  tap(H_PLAYED, -1, -1); check("and again not", top()->about.played == was); run_ms(800);
  tap(H_BACK, -1, -1); run_ms(250);
  /* a button that stays in place acts at once, and then the finger is done */
  tap(H_CARD, 0, 0); until(filled, 20000); run_ms(250); land(H_BACK, -1, -1); check("back acts as the finger lands", depth == 2); run_ms(300);
  lift(); check("and lifting it on the next page's button does not go back again", depth == 2 && pressed.id == H_NONE);
  tap(H_CARD, 0, 0); until(filled, 20000); run_ms(250); land(H_BACK, -1, -1); run_ms(300); slide(0, 200); lift(); run_ms(300);
  check("nor does lifting it on a film there open that", depth == 2);
  tap(H_CARD, 0, 0); check("a film's page", depth == 3 && top()->fill == FILL_MOVIE); until(filled, 20000); run_ms(250);
  /* a film */
  zoom = 2; tap(find_spot(H_PLAY_START, -1, -1) ? H_PLAY_START : H_PLAY, -1, -1); check("play begins the film from the start", started == s0 + 1 && ui_count == 1 && ui_from == 0 && player_open); check("and not zoomed", zoom == 0);
  run_ms(200); check("the button to go back is big over a film", big_back(160, 110));
  ui_place(8, 320, 748, 576, 499, 1); run_ms(50); check("and over a film in the small place", big_back(160, 110) && low_buttons()); ui_place(10, 56, 748, 856, 56, 0); run_ms(50);
  run_ms(4200); check("the controls go by themselves", !ui_moving()); s0 = fake.show; tap_at(384, 484); run_ms(400); check("the first touch only brings them back", fake.show == s0); tap(H_TOGGLE, -1, -1); check("then the button pauses", fake.show == SHOW_PLAY); tap(H_TOGGLE, -1, -1);
  run_ms(4200); fx = 384; fy = 484; int t1 = does(ui_touch(0, 384, 484, t0)); run_ms(300); check("with the controls hidden, the button that comes under the finger is not pressed", t1 == UI_NOTHING && find_spot(H_TOGGLE, -1, -1) && lift() == UI_NOTHING && fake.show == SHOW_PAUSE);
  check("then it pauses as the finger lands", land(H_TOGGLE, -1, -1) == UI_TOGGLE && fake.show == SHOW_PLAY); run_ms(100); check("and lifting does not go on again", lift() == UI_NOTHING && fake.show == SHOW_PLAY);
  tap(H_TOGGLE, -1, -1);
  run_ms(4200); s0 = fake.show; tap_at(384, 484); tap_at(384, 484); check("two quick taps on the middle of a film zoom it, and do not pause", zoom == 1 && fake.show == s0); run_ms(400); check("and the controls are gone", !ui_moving());
  tap_at(384, 484); tap_at(384, 484); check("two more fill the place", zoom == 2 && fake.show == s0); run_ms(400);
  tap_at(384, 200); tap_at(384, 200); check("and two more show all of it again, also beside the buttons", zoom == 0 && fake.show == s0); run_ms(4200);
  tap_at(384, 200); run_ms(400); tap_at(384, 200); check("two slow taps do not zoom", zoom == 0); run_ms(4200);
  tap_at(100, 200); tap_at(600, 200); check("nor do two in different places", zoom == 0); run_ms(400);
  tap(H_TOGGLE, -1, -1); tap(H_TOGGLE, -1, -1); check("two quick presses of a button are two presses", zoom == 0 && fake.show == s0); run_ms(400);
  spot *near = find_spot(H_TOGGLE, -1, -1); float nx = near->x + near->w; tap_at(nx + 6, 484); tap_at(nx - 6, 484); check("a tap beside a button and a quick one on it press the button", zoom == 0 && fake.show != s0); run_ms(400); tap(H_TOGGLE, -1, -1); run_ms(400);
  zoom = 0; ui_touch(0, 384, 200, t0); run_ms(30); ui_touch(2, 384, 250, t0); run_ms(30); ui_touch(1, 384, 250, t0); run_ms(30); tap_at(384, 200); check("a swipe and a quick tap do not zoom", zoom == 0); run_ms(400);
  zoom = 0; ui_touch(0, 384, 200, t0); run_ms(30); ui_touch(1, -1000, -1000, t0); run_ms(30); tap_at(384, 200); check("nor do a touch that was taken away and a quick tap", zoom == 0); run_ms(400);
  tap(H_LATER, -1, -1); check("+30 s", fake.at == 30000); tap(H_EARLIER, -1, -1); tap(H_EARLIER, -1, -1); tap(H_EARLIER, -1, -1); tap(H_EARLIER, -1, -1); check("not before the beginning", fake.at == 0);
  fake.at = fake.length - 5000; run_ms(30); u32 end = fake.at; tap(H_LATER, -1, -1); check("not past the end", fake.at == end);
  spot *bar = find_spot(H_BAR, -1, -1); float bx = bar_x + bar_w / 2, by = bar->y + 30; swipe(bar_x + 10, by, bx, by); check("the bar is pulled to the middle", fake.at > fake.length / 2 - 1500 && fake.at < fake.length / 2 + 1500);
  u32 was_at = fake.at; int early = land(H_BAR, -1, -1); early |= slide(100, 0); check("the bar does nothing until it is let go", early == UI_NOTHING && fake.at == was_at && lift() == UI_SEEK && fake.at > was_at);
  check("back stops the film as the finger lands", land(H_BACK, -1, -1) == UI_STOP && !player_open && depth == 3); run_ms(200); check("and lifting it stays on the film's page", lift() == UI_NOTHING && depth == 3); run_ms(200); tap(H_BACK, -1, -1); run_ms(200); tap(H_BACK, -1, -1); until(filled, 20000); run_ms(300);
  /* music */
  home = top(); int album = -1; for (int i = 0; i < home->rows; i++) if (str_eq(home->r[i].title, "Music")) album = i;
  int tv = -1; for (int i = 0; i < home->rows; i++) if (str_eq(home->r[i].title, "TV Shows")) tv = i;
  for (int i = 0; i < 12 && !(home->y > 100 && find_spot(H_CARD, tv, 0)); i++) { swipe(400, 700, 400, 550); run_ms(1500); }      /* down, until the shows are in sight */
  s0 = started; float down = home->y; tap(H_CARD, tv, 0); until(filled, 20000); run_ms(250); tap(H_CARD, 0, 0); until(filled, 20000); run_ms(250);
  check("an episode has a page too, and does not play by itself", depth == 3 && top()->fill == FILL_MOVIE && top()->about.type == T_EPISODE && started == s0 && !player_open && find_spot(H_PLAY, -1, -1));
  tap(H_PLAY, -1, -1); check("play plays it", started == s0 + 1 && ui_queue[0].type == T_EPISODE); tap(H_BACK, -1, -1); check("back leads to its page", !player_open && depth == 3); run_ms(400); tap(H_BACK, -1, -1); run_ms(250);
  land(H_BACK, -1, -1); run_ms(300); slide(0, 300); slide(0, -200); check("a finger that went back does not scroll the next page", depth == 1 && top()->y == down); lift(); until(filled, 20000); run_ms(600); home = top(); check("home is where it was left", down > 100 && home->y == down);
  tap(H_CARD, album, 0); until(filled, 20000); run_ms(250); tap(H_CARD, 0, 1);
  check("a song brings the whole album", ui_count == 3 && ui_at == 1 && fake.sound_only); zoom = 2; tap(H_NEXT, -1, -1); check("the next one, then no more", ui_at == 2 && !fake.next); check("the zoom stays for the next one", zoom == 2); zoom = 0; run_ms(50); check("no button for more", !find_spot(H_NEXT, -1, -1));
  ui_place(8, 320, 748, 576, 499, 1); run_ms(50); check("in the small place a song's buttons are below the unit's part", low_buttons()); tap(H_BACK, -1, -1); run_ms(50);
  { spot *m = find_spot(H_OPEN_PLAYER, -1, -1), *b = find_spot(H_BACK, -1, -1); check("and under the pages it is at the bottom", m && b && m->y + m->h == 896 && low_buttons()); }
  tap(H_OPEN_PLAYER, -1, -1); run_ms(300); ui_place(10, 56, 748, 856, 56, 0); run_ms(50);
  tap(H_BACK, -1, -1); check("music goes on under the pages", fake.show == SHOW_PAUSE && !player_open); run_ms(50); tap(H_TOGGLE, -1, -1); check("and is paused there", fake.show == SHOW_PLAY); land(H_OPEN_PLAYER, -1, -1); check("and opened again", player_open); run_ms(300);
  spot *under = find_spot(H_BAR, -1, -1); was_at = fake.at; check("the finger that opened it is on the time bar now, and does not move it", under && fy > under->y && fy < under->y + under->h && slide(100, 0) == UI_NOTHING && bar_at < 0 && lift() == UI_NOTHING && fake.at == was_at); tap(H_STOP, -1, -1); check("and stopped", fake.show == SHOW_NOTHING); run_ms(300);
  /* a playlist */
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); } until(filled, 20000); run_ms(300);
  home = top(); int lists = -1; for (int i = 0; i < home->rows; i++) if (str_eq(home->r[i].title, "Playlists")) lists = i;
  for (int i = 0; i < 16 && !find_spot(H_CARD, lists, 0); i++) { swipe(400, 700, 400, 550); run_ms(1500); }
  tap(H_CARD, lists, 0); until(filled, 20000); run_ms(250);
  check("a playlist opens as a list", depth == 2 && top()->fill == FILL_ALBUM && top()->about.type == T_PLAYLIST && top()->r[0].count == 3 && top()->r[0].shape == SHAPE_LIST);
  s0 = started; tap(H_CARD, 0, 1); check("a song in it brings the whole list, in its order", started == s0 + 1 && ui_count == 3 && ui_at == 1 && str_eq(ui_queue[0].id, top()->r[0].items[0].id) && str_eq(ui_queue[2].id, top()->r[0].items[2].id));
  tap(H_STOP, -1, -1); check("and stops", fake.show == SHOW_NOTHING); run_ms(300);
  s0 = started; tap(H_SHUFFLE, -1, -1);
  int each = ui_count == 3; for (int k = 0; k < 3; k++) { int seen = 0; for (int q = 0; q < ui_count; q++) seen += str_eq(ui_queue[q].id, top()->r[0].items[k].id); each &= seen == 1; }
  check("Shuffle plays every song once, from the first of the mix", started == s0 + 1 && each && ui_at == 0);
  tap(H_STOP, -1, -1); run_ms(300);
  /* starred */
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); } until(filled, 20000); run_ms(300);
  home = top(); int fav = -1; for (int i = 0; i < home->rows; i++) if (str_eq(home->r[i].title, "Favorite Music")) fav = i;
  for (int i = 0; i < 16 && !find_spot(H_CARD, fav, 0); i++) { swipe(400, 700, 400, 550); run_ms(1500); }
  check("Favorites are the last rows of home", fav == home->rows - 1 && str_eq(home->r[fav - 1].title, "Favorites"));
  tap(H_CARD, fav, 0); until(filled, 20000); run_ms(250); check("a starred album opens", depth == 2 && top()->fill == FILL_ALBUM && top()->r[0].count == 3);
  /* settings, from wherever the home page has been scrolled to */
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); } until(filled, 20000); run_ms(300);
  int opened = 0;
  for (int n = 0; n < 40; n++) {
    float to = 300 + (float)(n * 37 % 400); swipe(400, 750, 400, to); if (n % 3 == 0) swipe(600, 300, 200, 300); run_ms(2500);
    tap(H_SETTINGS, -1, -1); opened += settings_open; if (settings_open) tap(H_BACK, -1, -1); run_ms(200);
    if (n % 4 == 3) { swipe(400, 300, 400, 900); swipe(400, 300, 400, 900); run_ms(2500); }
  }
  check("the settings open every time, 40 times", opened == 40); printf("      %d of 40\n", opened);
  tap(H_SETTINGS, -1, -1); run_ms(100); check("video quality is Automatic at first", g_set.quality == QUALITY_AUTO);
  tap(H_SET, 1, -1); check("then the lowest", g_set.quality == 0); tap(H_SET, 1, -1); tap(H_SET, 1, -1); tap(H_MORE, 5, -1); tap(H_SET, 4, -1); check("settings change", g_set.quality == 2 && g_set.delay == 25 && !g_set.autoplay);
  u32 n; char *file = (char *)os_load("settings.txt", &n); check("and are kept", strstr(file, "quality=2") && strstr(file, "sound_delay=25") && strstr(file, "autoplay=0")); os_free(file);
  tap(H_SET, 1, -1); file = (char *)os_load("settings.txt", &n); check("after the highest comes Automatic, and is kept", g_set.quality == QUALITY_AUTO && strstr(file, "quality=3")); os_free(file);
  for (int i = 0; i < 40; i++) tap(H_MORE, 5, -1); check("up to 500 ms", g_set.delay == 500);
  swipe(400, 800, 400, 300); run_ms(2500);             /* the last ones are further down */
  check("video while driving is off at first", !g_set.drive_video); tap(H_SET, 6, -1); check("and can be turned on", g_set.drive_video == 1);
  file = (char *)os_load("settings.txt", &n); check("but is not kept, so a new start has it off", file && !strstr(file, "drive")); os_free(file);
  check("the driver display is told what plays, unless it is turned off", g_set.display == 1); tap(H_SET, 8, -1);
  file = (char *)os_load("settings.txt", &n); check("which is kept", !g_set.display && file && strstr(file, "\ndisplay=0"));
  g_set.display = 1; settings_load(); check("and read at a new start", !g_set.display);
  char *line = file ? strstr(file, "\ndisplay=0") : 0; if (line) *line = 0; g_set.display = 1; os_save("settings.txt", file, (u32)strlen(file)); settings_load(); os_free(file);
  check("settings of an older version, without it, leave it on", line && g_set.display == 1); settings_save();
  check("only films wait for the reversing camera at first", g_set.backing == BACKING_VIDEO); tap(H_SET, 9, -1); check("or music too", g_set.backing == BACKING_ALL); tap(H_SET, 9, -1); check("or nothing", g_set.backing == BACKING_NONE);
  g_set.backing = BACKING_VIDEO; settings_load(); check("which is kept", g_set.backing == BACKING_NONE); tap(H_SET, 9, -1); check("and round to films", g_set.backing == BACKING_VIDEO);
  tap(H_SET, 6, -1); check("and off again", !g_set.drive_video); tap(H_BACK, -1, -1);
  /* search */
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); } until(filled, 20000); run_ms(300);
  tap(H_SEARCH, -1, -1); run_ms(100); check("search opens, ready to type", depth == 2 && top()->fill == FILL_SEARCH && !top()->rows && find_spot(H_KEY, 'k', -1));
  word("kustvakten"); tap(H_FIND, -1, -1); until(filled, 20000); run_ms(250);
  int shows = -1, episodes = -1; for (int i = 0; i < top()->rows; i++) { if (str_eq(top()->r[i].title, "Shows")) shows = i; if (str_eq(top()->r[i].title, "Episodes")) episodes = i; }
  check("it finds the series and its episodes, by kind", shows == 0 && episodes == 1 && top()->r[0].count == 1 && top()->r[1].count == 4 && top()->rows == 2);
  check("and the keyboard goes away", !find_spot(H_KEY, -1, -1));
  tap(H_CARD, shows, 0); until(filled, 20000); run_ms(250); check("a series found opens its page", depth == 3 && top()->fill == FILL_SERIES);
  tap(H_SEARCH, -1, -1); run_ms(100); word("paper"); tap(H_FIND, -1, -1); until(filled, 20000); run_ms(250); check("a search from there", depth == 4 && top()->rows > 0);
  tap(H_BACK, -1, -1); run_ms(250); tap(H_BACK, -1, -1); run_ms(250);
  check("back leads to what was found, with its own words", depth == 2 && top()->rows == 2 && str_eq(words, "kustvakten") && !find_spot(H_KEY, -1, -1));
  tap(H_FIELD, 3, -1); while (words[0]) tap(H_KEY, K_DELETE, -1); word("f");
  check("letters with accents have no keys of their own", !find_spot(H_KEY, 0xE5, -1) && !find_spot(H_KEY, 0xE4, -1) && !find_spot(H_KEY, 0xF6, -1));
  { spot o = *find_spot(H_KEY, 'o', -1); does(ui_touch(0, (int)(o.x + o.w / 2), (int)(o.y + o.h / 2), t0)); run_ms(500); int hx = (int)(held.x + held.w / 2), hy = (int)(held.y + held.h / 2); does(ui_touch(2, hx, hy, t0)); run_ms(30); does(ui_touch(1, hx, hy, t0)); run_ms(30); }
  word("rsta"); tap(H_FIND, -1, -1); until(filled, 20000); run_ms(250);
  check("letters like \xC3\xB6 find too", str_eq(words, "f\xC3\xB6rsta") && top()->rows == 1 && str_eq(top()->r[0].title, "Albums") && top()->r[0].count == 1);
  tap(H_FIELD, 3, -1); while (words[0]) tap(H_KEY, K_DELETE, -1); word("road"); tap(H_FIND, -1, -1); until(filled, 20000); run_ms(250);
  check("a playlist is found", top()->rows == 1 && str_eq(top()->r[0].title, "Playlists") && top()->r[0].shape == SHAPE_SQUARE && top()->r[0].count == 1);
  tap(H_CARD, 0, 0); until(filled, 20000); run_ms(250);
  check("a playlist found opens as a list", depth == 3 && top()->fill == FILL_ALBUM && top()->about.type == T_PLAYLIST && top()->r[0].count == 3 && top()->r[0].shape == SHAPE_LIST);
  s0 = started; tap(H_CARD, 0, 0);
  check("a song in it plays the whole list, in its order", started == s0 + 1 && ui_count == 3 && ui_at == 0 && str_eq(ui_queue[0].id, top()->r[0].items[0].id) && str_eq(ui_queue[1].id, top()->r[0].items[1].id) && str_eq(ui_queue[2].id, top()->r[0].items[2].id));
  tap(H_STOP, -1, -1); run_ms(300); tap(H_BACK, -1, -1); run_ms(250);
  tap(H_FIELD, 3, -1); while (words[0]) tap(H_KEY, K_DELETE, -1); word("zzzq"); tap(H_FIND, -1, -1); until(filled, 20000); run_ms(250);
  check("nothing found is said", top()->loaded && !top()->rows && !top()->error[0]);
  tap(H_FIELD, 3, -1); while (words[0]) tap(H_KEY, K_DELETE, -1); tap(H_FIND, -1, -1); check("an empty search asks nothing", top()->rows == 0 && !top()->busy);
  tap(H_BACK, -1, -1); run_ms(250); check("back leads home", depth == 1);
  /* two people */
  char device[40]; str_copy(device, sizeof device, g_set.device);
  tap(H_USERS, -1, -1); run_ms(100); check("the name at the top leads to the users", users_open && find_spot(H_ADD_USER, -1, -1) && !find_spot(H_USER, -1, -1));
  tap(H_ADD_USER, -1, -1); until(settled, 5000); run_ms(100);
  check("Add User leads to the setup, with a way back", login_state == LOGIN_NONE && g_other_count == 1 && !g_set.token[0] && find_spot(H_CONNECT, -1, -1) && find_spot(H_CANCEL_ADD, -1, -1));
  login_switching = 1; run_ms(50); check("nothing of the setup can be pressed while the users change", !find_spot(H_CONNECT, -1, -1) && !find_spot(H_CANCEL_ADD, -1, -1)); login_switching = 0; run_ms(50);
  spot off = *find_spot(H_CANCEL_ADD, -1, -1), con = *find_spot(H_CONNECT, -1, -1);      /* Connect at once, before a new picture is drawn */
  does(ui_touch(0, (int)off.x + 20, (int)off.y + 20, t0)); does(ui_touch(1, (int)off.x + 20, (int)off.y + 20, t0));      /* no time in between: Cancel acts as the finger lands */
  does(ui_touch(0, (int)con.x + 20, (int)con.y + 20, t0)); run_ms(60); does(ui_touch(1, (int)con.x + 20, (int)con.y + 20, t0)); run_ms(300);
  until(settled, 5000); until(filled, 20000); run_ms(250);
  check("Cancel leads back to the one before", login_state == LOGIN_IN && str_eq(g_set.name, name) && str_eq(g_set.device, device) && !g_other_count && top()->fill == FILL_HOME && !top()->error[0]);
  tap(H_USERS, -1, -1); run_ms(100); tap(H_ADD_USER, -1, -1); until(settled, 5000); run_ms(100);
  tap(H_CONNECT, -1, -1); until(has_code, 20000); run_ms(50); tap(H_USE_PASSWORD, -1, -1); run_ms(50);
  while (field_text(&cap)[0]) tap(H_KEY, K_DELETE, -1);
  word("passenger"); tap(H_FIELD, 2, -1); word("also-made-up"); tap(H_LOGIN, -1, -1); until(is_in, 20000); until(filled, 20000); run_ms(250);
  check("another one signs in, with a device of their own", str_eq(g_set.name, "passenger") && g_other_count == 1 && str_eq(g_others[0].name, name) && !str_eq(g_set.device, device) && top()->rows > 0);
  tap(H_USERS, -1, -1); run_ms(100); check("both are there", find_spot(H_USER, 0, -1) && find_spot(H_ADD_USER, -1, -1));
  tap(H_USER, 0, -1); until(settled, 5000); until(filled, 20000); run_ms(250);
  check("the first one again, still signed in", login_state == LOGIN_IN && str_eq(g_set.name, name) && str_eq(g_set.device, device) && top()->rows > 0 && !top()->error[0] && str_eq(g_others[0].name, "passenger"));
  file = (char *)os_load("settings.txt", &n); check("both are kept", file && strstr(file, "\nother=") && strstr(file, "\tpassenger\t")); os_free(file);
  tap(H_USERS, -1, -1); run_ms(100); tap(H_USER, 0, -1); until(settled, 5000); until(filled, 20000); run_ms(250);
  tap(H_SETTINGS, -1, -1); run_ms(100);
  for (int i = 0; i < 8 && !find_spot(H_LOGOUT, -1, -1); i++) { swipe(400, 700, 400, 400); run_ms(1500); }      /* down to it, should the settings grow */
  tap(H_LOGOUT, -1, -1); until(settled, 20000); until(filled, 20000); run_ms(250);
  check("signing out leads to the one still signed in", login_state == LOGIN_IN && str_eq(g_set.name, name) && !g_other_count && top()->rows > 0 && !top()->error[0]);
  file = (char *)os_load("settings.txt", &n); check("and the other is gone from the settings", file && !strstr(file, "passenger")); os_free(file);
  /* a film's tracks */
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); } until(filled, 20000); run_ms(300);
  for (int i = 0; i < 4; i++) swipe(400, 400, 400, 900); run_ms(2500);
  int mv = -1; for (int i = 0; i < top()->rows; i++) if (str_eq(top()->r[i].title, "Movies")) mv = i;
  tap(H_ALL, mv, 0); until(filled, 20000); run_ms(250);
  int eagle = -1; for (int i = 0; i < top()->r[0].count; i++) if (str_find(top()->r[0].items[i].name, "rnens Dal") >= 0) eagle = i;
  tap(H_CARD, 0, eagle); until(filled, 20000); run_ms(250);
  check("a film with two languages shows Audio and Subtitles", top()->fill == FILL_MOVIE && find_spot(H_TRACK, 0, -1) && find_spot(H_TRACK, 1, -1) && top()->sound_count == 2 && top()->sub_count == 2);
  check("the file's default sound is picked at first, and no subtitles", top()->sound_at == 1 && top()->sub_at == -1);
  tap(H_TRACK, 0, -1); tap(H_TRACK, 1, -1); tap(H_TRACK, 1, -1); check("a press goes to the next one", top()->sound_at == 0 && top()->sub_at == 1);
  tap(H_TRACK, 1, -1); check("subtitles go round through Off", top()->sub_at == -1); tap(H_TRACK, 1, -1); tap(H_TRACK, 1, -1);
  int s1 = started; tap(find_spot(H_PLAY_START, -1, -1) ? H_PLAY_START : H_PLAY, -1, -1);
  check("play takes them along", started == s1 + 1 && ui_queue[0].pick_sound == top()->sounds[0].index + 1 && ui_queue[0].pick_subs == top()->subs[1].index + 1);
  /* and while it plays */
  run_ms(300); s1 = started; tap(H_PICKS, -1, -1); until(picks_there, 20000); run_ms(100);
  check("a button over the film opens Audio, Subtitles and Quality, in place of the other buttons", picks && find_spot(H_TRACK, 0, -1) && find_spot(H_TRACK, 1, -1) && find_spot(H_TRACK, 2, -1) && !find_spot(H_TOGGLE, -1, -1));
  check("they show what plays", picks && picks->sound_at == 0 && picks->sub_at == 1 && picks_quality == g_set.quality);
  tap(H_TRACK, 1, -1); check("back leaves the film as it was", tap(H_BACK, -1, -1) == UI_NOTHING && !picks && player_open && started == s1 && find_spot(H_TOGGLE, -1, -1));
  tap(H_PICKS, -1, -1); until(picks_there, 20000); run_ms(100);
  check("Done with nothing changed does nothing either", picks && picks->sub_at == 1 && tap(H_PICKS_DONE, -1, -1) == UI_NOTHING && !picks && started == s1);
  tap(H_PICKS, -1, -1); until(picks_there, 20000); run_ms(100); tap(H_TRACK, 1, -1);
  { char was[36]; str_copy(was, sizeof was, fake.now.id); str_copy(fake.now.id, sizeof fake.now.id, "another"); ui_playing(&fake);      /* the next one begins before a frame is drawn */
    int r = does(ui_touch(0, (int)(find_spot(H_PICKS_DONE, -1, -1)->x + 20), (int)(find_spot(H_PICKS_DONE, -1, -1)->y + 20), t0)); does(ui_touch(1, -1000, -1000, t0));
    check("Done does nothing when another film has begun meanwhile", r == UI_NOTHING && !picks && started == s1);
    str_copy(fake.now.id, sizeof fake.now.id, was); run_ms(100); }
  int q0 = g_set.quality; fake.at = 61000;
  tap(H_PICKS, -1, -1); until(picks_there, 20000); run_ms(100); tap(H_TRACK, 1, -1); tap(H_TRACK, 2, -1);
  check("nothing changes before Done", started == s1 && g_set.quality == q0 && picks && picks->sub_at == -1);
  zoom = 1;
  check("Done plays on from the same place with them, and keeps the zoom", tap(H_PICKS_DONE, -1, -1) == UI_START && started == s1 + 1 && !picks && player_open && ui_from == 61000
        && ui_queue[0].pick_sound == top()->sounds[0].index + 1 && ui_queue[0].pick_subs == -1 && g_set.quality == (q0 == QUALITY_AUTO ? 0 : q0 + 1) && zoom == 1);
  zoom = 0;
  g_set.quality = q0; settings_save();
  tap(H_BACK, -1, -1); run_ms(300); until(filled, 20000); run_ms(300); check("and the film's page shows the same after playing", top()->sound_at == 0 && top()->sub_at == -1);
  tap(H_BACK, -1, -1); run_ms(250); tap(H_CARD, 0, eagle == 0 ? 1 : 0); until(filled, 20000); run_ms(250);
  check("a film with one sound and no subtitles shows neither", top()->fill == FILL_MOVIE && !find_spot(H_TRACK, -1, -1));
  while (depth > 1) { tap(H_BACK, -1, -1); run_ms(250); }
  /* the login ends on the server */
  str_copy(g_set.token, sizeof g_set.token, "0123456789abcdef0123456789abcdef"); if (depth > 1) tap(H_BACK, -1, -1); run_ms(100); int f = -1; for (int i = 0; i < top()->rows; i++) if (str_eq(top()->r[i].title, "Movies")) f = i;
  for (int i = 0; i < 4; i++) swipe(400, 400, 400, 900); run_ms(2500); tap(H_ALL, f, 0); until(refused, 20000); run_ms(200); check("a login that the server has ended leads back to the setup, in words", login_state == LOGIN_FAILED && !depth && find_spot(H_CONNECT, -1, -1) && str_find(login_text, "sign in again") >= 0);
}

static void monkey(unsigned seed)
{
  srand(seed); staying = 1;
  u32 end = os_ticks() + 25000; int touches = 0, opened = 0, played = 0;
  ui_place(10, 56, 748, 856, 56, 0);
  while ((int)(end - os_ticks()) > 0) {
    int x = rand() % 768, y = rand() % 1024, k = rand() % 100;
    if (k < 55) { spot *s = spot_count ? &spots[rand() % spot_count] : 0; if (s && s->id != H_LOGOUT && s->id != H_PLAYED && s->id != H_USE_PASSWORD && s->id != H_OTHER && s->id != H_ADD_USER) tap_at(s->x + s->w / 2, s->y + s->h / 2); }
    else if (k < 60) tap_at((float)x, (float)y);
    else if (k < 88) swipe((float)x, (float)y, (float)(rand() % 768), (float)(rand() % 1024));
    else if (k < 91) { ui_place(8, 320, 748, 576, 499, 1); run_ms(50); }
    else if (k < 94) { ui_place(10, 56, 748, 856, 56, 0); run_ms(50); }
    else if (k < 96) fake.show = rand() % 4;
    else if (k < 97) does(ui_touch(rand() % 3, -1000, 5000, t0));
    else if (k < 98) os_sleep(60);                     /* lets the pages come */
    else run_ms(rand() % 400);
    touches++; if (depth > opened) opened = depth; played = started;
  }
  printf("      %d touches, %d frames, up to %d pages deep, %d times something played\n", touches, frames, opened, played);
  check("nothing broke", 1); check("it got about", opened > 2 && played > 3);
}

int main(int argc, char **argv)
{
  u32 n;
  (void)texts; (void)seen_text; (void)argc;
  host_folders(getenv("PROJECT"), getenv("DATA"));
  u8 *font = os_load("content/font.bin", &n);
  check("the font", draw_font(font, n)); check("a font that is cut off is none", !draw_font(font, n - 1)); draw_load(find);
  settings_load(); jelly_start(); art_start(); ui_start(); t0 = os_ticks();
  if (!strcmp(argv[1], "story")) story(getenv("JELLY"), getenv("JELLY_USER"), getenv("JELLY_PASSWORD")); else monkey((unsigned)atoi(argv[2]));
  printf("%s\n", fails ? "FAILED" : "all ok"); fflush(stdout); _Exit(fails != 0);
}
