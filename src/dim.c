/* dim.c - what plays, on the driver display: four lines and the path of a picture for QVICIFBuiltInDIM of QtVictoriaIF.dll. The car shows them
 * while this app has the sound; its DIMManager.exe reads the picture itself (8 to 153599 bytes). An 8-inch display leaves the picture out.
 * (From aaayd's Plex app, which has it from Android Auto+, where this runs in a car.)
 *
 *   [dim thread]: looks at the player, and is the only one that calls the car
 *   [cover thread]: gets the picture, so that a slow server holds up neither the text nor the next song */
#include "unit.h"
#include "../core/jelly.h"

int player_item(item *i);                              /* player.c */

typedef struct { const char *p; u32 n; } text;
/* the 0 at the end counts: the car copies just so many bytes and then reads on to a 0 */
static text text_of(const char *s) { text t = { s, (u32)strlen(s) }; if (t.n) t.n++; return t; }
static int (*tell)(const void *, const text *, const text *, const text *, const text *, const text *);

/* ---- the picture. What is asked for belongs to the cover thread while fetching is 1 ---- */
static volatile int fetching, drop, fetched;           /* drop: it is not wanted any more */
static char ask_for[200], ask_name[16];
static int ask_who;                                    /* the login it is of: jelly_who */

static DWORD cover(void *unused)
{
  static server s;
  static char auth[400];
  http *h = http_new(&drop);
  (void)unused;
  touch_stack(20);                                     /* BearSSL's arithmetic has large frames */
  for (;; Sleep(100)) {
    u32 n = 0;
    if (!__atomic_load_n(&fetching, __ATOMIC_ACQUIRE)) continue;
    /* the login is looked at after it was read: another one's server is not asked */
    u8 *p = h && jelly_login(&s, auth, sizeof auth) && jelly_who() == ask_who ? http_all(h, &s, "GET", ask_for, auth, 0, 1u << 18, &n, 0) : 0;
    if (h) http_close(h);
    fetched = p && n >= 8 && n < 153600 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8) && !drop && os_save(ask_name, p, n);
    if (!fetched && !drop) LOG("[dim] no picture: %u bytes came", n);
    os_free(p);
    __atomic_store_n(&fetching, 0, __ATOMIC_RELEASE);
  }
  return 0;
}

/* ---- what plays ---- */
typedef struct { char title[100], artist[100], album[100], cover[200]; int any; } playing;      /* cover: where the server has it, "" for none */
static void look(playing *p)
{
  static item i;
  memset(p, 0, sizeof *p);                             /* all of it: they are compared as a whole */
  if (!g_set.display || !player_item(&i)) return;
  int episode = i.type == T_EPISODE;
  p->any = 1;
  str_copy(p->title, sizeof p->title, i.name);
  if (i.type == T_SONG) { str_copy(p->artist, sizeof p->artist, i.sub); str_copy(p->album, sizeof p->album, i.of); }
  if (episode) str_copy(p->artist, sizeof p->artist, i.of);
  /* PNG: whether the car reads anything else is not known. An episode's own picture is a scene, its series has the poster */
  if (episode && i.series[0]) fmt(p->cover, sizeof p->cover, "/Items/%s/Images/Primary?maxWidth=200&maxHeight=200&format=Png", i.series);
  else if (i.art[0]) fmt(p->cover, sizeof p->cover, "/Items/%s/Images/Primary?maxWidth=200&maxHeight=200&format=Png&tag=%s", i.art, i.tag);
}

static void *reach(void)
{
  void *(*instance)(void) = qvi("?GetInstance@QVICIFBuiltInDIM@@SAPAV1@XZ");
  void (*begin)(void *) = qvi("?Initialize@QVICIFBuiltInDIM@@QAAXXZ");
  tell = qvi("?RequestSetNowPlayingInfo@QVICIFBuiltInDIM@@QBA_NUQVICIF_Common_String@@0000@Z");
  void *dim = instance && begin && tell ? instance() : 0;
  LOG("[dim] %s", dim ? "the driver display is opened" : "the driver display cannot be reached on this unit");
  if (dim) { begin(dim); thread_start("cover", cover, 0, 256 * 1024, 252); }
  return dim;
}

static DWORD show(void *unused)
{
  static playing now, want;
  static char have[200], path[340];                    /* the picture we have: where it is from, and the file */
  void *dim = 0;
  int left = 0, was_ours = 0, turn = 0, need = 0, need_who = 0, asked = 0, again = 0, have_who = 0;      /* left: how often it is still to be sent; again: another song with the same cover began while that was asked for */
  u32 at = 0, wait = 0, since = 0;
  (void)unused;
  for (;; Sleep(200)) {
    int ours = sound_ours(), who = jelly_who();
    u32 t = GetTickCount();
    if (ours && !was_ours && want.any) left = 2;       /* the car may have shown another's meanwhile */
    was_ours = ours;
    if (!ours) continue;                               /* it shows the other source */
    look(&now);
    if (who != have_who) { have[0] = 0; have_who = need_who = who; need = want.cover[0] != 0; }      /* another server may have another picture there */
    if (memcmp(&now, &want, sizeof now)) {
      if (!str_eq(now.cover, want.cover) || !asked) { drop = 1; need = now.cover[0] && !str_eq(now.cover, have); need_who = who; again = 0; }      /* one that did not come is asked for again with the next song */
      else again = 1;
      want = now; left = 2; since = t;                 /* the car drops an update while it is busy with the last one, and says nothing: so each goes twice */
      if (wait > 700) wait = 700;
      if (!want.any) wait = 0;                         /* the app may be closing */
    }
    if (!dim && want.any && !(dim = reach())) return 0;
    if (asked && !__atomic_load_n(&fetching, __ATOMIC_ACQUIRE)) {
      asked = 0;
      if (fetched && !drop && ask_who == who) {
        turn ^= 1;                                     /* another name each time: the display may keep a picture by its name */
        str_copy(have, sizeof have, ask_for); fmt(path, sizeof path, "%S%s", g_data, ask_name);
        left = 2;
        if (wait > 700) wait = 700;
      } else if (again && !drop) { need = 1; need_who = who; }
      again = 0;
    }
    if (need && !asked && player_state != PLAYER_LOADING) {      /* what plays comes first */
      str_copy(ask_for, sizeof ask_for, want.cover); fmt(ask_name, sizeof ask_name, "cover%d.png", turn ^ 1); ask_who = need_who;
      need = drop = 0; asked = 1;
      __atomic_store_n(&fetching, 1, __ATOMIC_RELEASE);
    }
    if (!left || t - at < wait || ((need || (asked && !drop)) && t - since < 2000)) continue;      /* a picture that comes soon goes with the text */
    int pictured = want.cover[0] && str_eq(want.cover, have);
    text l[5] = { text_of(want.any ? "Senstream" : ""), text_of(want.artist), text_of(want.album), text_of(want.title), text_of(pictured ? path : "") };
    int ok = tell(dim, &l[0], &l[1], &l[2], &l[3], &l[4]) & 0xFF;
    LOG("[dim] %s%s: %s", want.any ? "what plays" : "nothing plays", pictured ? ", with its picture" : "", ok ? "taken" : "not taken");
    if (ok) left--;
    at = GetTickCount(); wait = !ok ? 5000 : left ? 3000 : 700;
  }
  return 0;
}
void dim_start(void) { thread_start("dim", show, 0, 0, 252); }
