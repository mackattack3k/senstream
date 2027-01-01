/* jelly.c - see jelly.h. Tried against Jellyfin 12.4; what it asks for has been there since 10.9. */
#include "jelly.h"

/* ---- settings ---- */
settings g_set = { "", "", "", "", "", 1, QUALITY_AUTO, 0, 0, 1, 0, 0, 1, "", 1, BACKING_VIDEO };
const language LANGS[LANG_COUNT] = { { "", "", "" }, { "Swedish", "swe", "sv" }, { "English", "eng", "en" }, { "Norwegian", "nor", "nob" }, { "Danish", "dan", "da" },
  { "Finnish", "fin", "fi" }, { "German", "ger", "deu" }, { "French", "fre", "fra" }, { "Spanish", "spa", "es" }, { "Italian", "ita", "it" } };
static const struct { const char *name; char *to; int cap; } texts[] = { { "address", g_set.address, sizeof g_set.address }, { "token", g_set.token, sizeof g_set.token },
  { "user", g_set.user, sizeof g_set.user }, { "name", g_set.name, sizeof g_set.name }, { "device", g_set.device, sizeof g_set.device },
  { "skip_update", g_set.skip_update, sizeof g_set.skip_update } };
static const struct { const char *name; int *to, from, most; } numbers[] = { { "check_certificate", &g_set.check, 0, 1 },
  { "quality", &g_set.quality, 0, QUALITY_AUTO }, { "sound_language", &g_set.sound_lang, 0, LANG_COUNT - 1 }, { "subtitles", &g_set.sub_lang, 0, LANG_COUNT - 1 },
  { "autoplay", &g_set.autoplay, 0, 1 }, { "sound_delay", &g_set.delay, -300, 500 }, { "update_check", &g_set.update_check, 0, 1 },
  { "display", &g_set.display, 0, 1 }, { "pause_when_backing", &g_set.backing, BACKING_NONE, BACKING_ALL } };
#define COUNT(a) (int)(sizeof(a) / sizeof *(a))
login g_others[OTHERS];
int g_other_count;

void settings_tell(void)
{
  server s;
  int ok = g_set.address[0] && server_parse(&s, g_set.address);
  os_log("[settings] server: %s, port %d, logged in %d, certificate check %d", !ok ? "none" : s.tls ? "https" : "http", ok ? s.port : 0, g_set.token[0] != 0, g_set.check);
  os_log("[settings] quality %d of 0 to 2 (3: automatic), sound language %s, subtitles %s, next episode by itself %d, picture held back %d ms", g_set.quality,
         g_set.sound_lang ? LANGS[g_set.sound_lang].code : "as it is", g_set.sub_lang ? LANGS[g_set.sub_lang].code : "none", g_set.autoplay, g_set.delay);
}
void settings_save(void)
{
  static char t[2400];
  int n = 0;
  for (int i = 0; i < COUNT(texts); i++) n += fmt(t + n, (int)sizeof t - n, "%s=%s\r\n", texts[i].name, texts[i].to);
  for (int i = 0; i < COUNT(numbers); i++) n += fmt(t + n, (int)sizeof t - n, "%s=%d\r\n", numbers[i].name, *numbers[i].to);
  for (int i = 0; i < g_other_count; i++) { login *o = &g_others[i]; n += fmt(t + n, (int)sizeof t - n, "other=%s\t%s\t%s\t%s\t%s\t%d\r\n", o->address, o->token, o->user, o->name, o->device, o->check); }
  if (!os_save("settings.txt", t, (u32)n)) os_log("[settings] cannot be saved");
}
static void new_device(char *d)                        /* each login has a DeviceId of its own: a new login with the same one ends the old */
{
  u8 r[12];
  os_random(r, sizeof r);
  for (int i = 0; i < 12; i++) fmt(d + 2 * i, 3, "%02x", (u32)r[i]);
}
static void read_other(login *o, char *v)              /* address, token, user, name, device and check, a tab between them */
{
  char *part[6] = { 0 };
  int n = 0;
  for (part[n++] = v; *v && n < 6; v++) if (*v == '\t') { *v = 0; part[n++] = v + 1; }
  memset(o, 0, sizeof *o);
  if (n < 6) return;
  str_copy(o->address, sizeof o->address, part[0]); str_copy(o->token, sizeof o->token, part[1]); str_copy(o->user, sizeof o->user, part[2]);
  str_copy(o->name, sizeof o->name, part[3]); str_copy(o->device, sizeof o->device, part[4]); o->check = str_int(part[5], 1) != 0;
}
void settings_load(void)
{
  u32 n = 0;
  char *t = (char *)os_load("settings.txt", &n), *p = t;
  while (p && *p) {
    char *v = p, *e;
    while (*v && *v != '=' && *v != '\n') v++;
    for (e = v; *e && *e != '\r' && *e != '\n'; ) e++;
    char end = *e;
    *e = 0;
    if (*v == '=') {
      *v++ = 0;
      for (int i = 0; i < COUNT(texts); i++) if (str_eq(p, texts[i].name)) str_copy(texts[i].to, texts[i].cap, v);
      for (int i = 0; i < COUNT(numbers); i++) if (str_eq(p, numbers[i].name)) { int k = str_int(v, *numbers[i].to); if (k >= numbers[i].from && k <= numbers[i].most) *numbers[i].to = k; }
      if (str_eq(p, "other") && g_other_count < OTHERS) read_other(&g_others[g_other_count++], v);
    }
    if (!end) break;
    for (p = e + 1; *p == '\n' || *p == '\r'; ) p++;
  }
  os_free(t);
  if (!g_set.device[0]) new_device(g_set.device);
}

/* ---- asking ---- */
volatile int login_state;
char login_code[12], login_text[200], login_server[64];
static void login_fail(const char *why) { os_log("[login] failed: %s", why); str_copy(login_text, sizeof login_text, why); login_state = LOGIN_FAILED; }

int jelly_server(server *s) { int ok = server_parse(s, g_set.address); s->check = g_set.check; return ok; }
static const char *jelly_auth(char *out, int cap)
{
  int n = fmt(out, cap, "Authorization: MediaBrowser Client=\"Senstream\", Device=\"Volvo\", DeviceId=\"%s\", Version=\"" APP_VERSION "\"", g_set.device);
  if (g_set.token[0]) n += fmt(out + n, cap - n, ", Token=\"%s\"", g_set.token);
  fmt(out + n, cap - n, "\r\n");
  return out;
}
int jelly_login(server *s, char *auth, int cap)
{
  os_lock(LOCK_LOGIN);
  int ok = jelly_server(s);
  jelly_auth(auth, cap);
  os_unlock(LOCK_LOGIN);
  return ok;
}
static u8 *ask(http *h, const char *method, const char *path, const char *body, int *status)
{
  char auth[400];
  server s;
  u32 n;
  if (status) *status = -1;
  int known = g_set.token[0];
  if (!jelly_login(&s, auth, sizeof auth)) return 0;
  int code = -1;
  u8 *r = http_all(h, &s, method, path, auth, body, 4u << 20, &n, &code);
  if (status) *status = code;
  if (code == 401 && known && login_state == LOGIN_IN) login_fail("Your session has expired. Please sign in again.");
  return r;
}

/* ---- reading an item ---- */
static void read_item(item *i, jv o)
{
  char t[40];
  static const struct { const char *name; int type; } types[] = { { "Movie", T_MOVIE }, { "Series", T_SERIES }, { "Season", T_SEASON }, { "Episode", T_EPISODE },
    { "MusicAlbum", T_ALBUM }, { "MusicArtist", T_ARTIST }, { "Audio", T_SONG }, { "Folder", T_FOLDER }, { "CollectionFolder", T_FOLDER }, { "BoxSet", T_FOLDER }, { "Playlist", T_PLAYLIST } };
  memset(i, 0, sizeof *i);
  json_str(json_key(o, "Id"), i->id, sizeof i->id);
  json_str(json_key(o, "Name"), i->name, sizeof i->name);
  json_str(json_key(o, "SeriesId"), i->series, sizeof i->series);
  json_str(json_key(o, "Type"), t, sizeof t);
  i->type = json_true(json_key(o, "IsFolder")) ? T_FOLDER : T_OTHER;
  for (int k = 0; k < COUNT(types); k++) if (str_eq(t, types[k].name)) i->type = types[k].type;
  json_str(json_key(o, "MediaType"), t, sizeof t);
  i->playable = str_eq(t, "Video") ? 1 : str_eq(t, "Audio") ? 2 : 0;
  i->number = json_int(json_key(o, "IndexNumber"), 0);
  i->season = json_int(json_key(o, "ParentIndexNumber"), 0);
  i->length = json_ticks(json_key(o, "RunTimeTicks"));
  jv u = json_key(o, "UserData");
  i->at = json_ticks(json_key(u, "PlaybackPositionTicks"));
  i->played = json_true(json_key(u, "Played"));
  json_str(json_key(json_key(o, "ImageTags"), "Primary"), i->tag, sizeof i->tag);
  if (i->tag[0]) str_copy(i->art, sizeof i->art, i->id);
  else {                                               /* a song has the picture of its album, an episode that of its series */
    json_str(json_key(o, "AlbumPrimaryImageTag"), i->tag, sizeof i->tag);
    if (i->tag[0]) json_str(json_key(o, "AlbumId"), i->art, sizeof i->art);
    else { json_str(json_key(o, "SeriesPrimaryImageTag"), i->tag, sizeof i->tag); if (i->tag[0]) str_copy(i->art, sizeof i->art, i->series); }
  }
  jv back = { 0, 0 };
  if (i->type == T_MOVIE && json_next(json_key(o, "BackdropImageTags"), &back)) json_str(back, i->wide, sizeof i->wide);
  int year = json_int(json_key(o, "ProductionYear"), 0);
  if (i->type == T_EPISODE) {
    char series[60];
    json_str(json_key(o, "SeriesName"), series, sizeof series);
    json_str(json_key(o, "SeriesName"), i->of, sizeof i->of);
    fmt(i->sub, sizeof i->sub, "S%d E%d  %s", i->season, i->number, series);
  } else if (i->type == T_SONG || i->type == T_ALBUM) {
    jv a = { 0, 0 };
    if (i->type == T_ALBUM) json_str(json_key(o, "AlbumArtist"), i->sub, sizeof i->sub);
    if (!i->sub[0] && json_next(json_key(o, "Artists"), &a)) json_str(a, i->sub, sizeof i->sub);
    if (!i->sub[0]) json_str(json_key(o, "AlbumArtist"), i->sub, sizeof i->sub);
    json_str(json_key(o, "Album"), i->of, sizeof i->of);
  } else if (year) fmt(i->sub, sizeof i->sub, "%d", year);
}

#define ART "&enableImageTypes=Primary,Backdrop&imageTypeLimit=1"
/* the items of an answer go to the end of a row. How many, -1: it did not work */
static int into_row(http *h, row *r, const char *path, const char *key)
{
  int added = 0;
  u8 *t = ask(h, "GET", path, 0, 0);
  if (!t) return -1;
  jv all = json((char *)t, (u32)strlen((char *)t)), list = *key ? json_key(all, key) : all, it = { 0, 0 };
  int count = 0;
  while (json_next(list, &it)) count++;
  if (r->count + count > r->cap) {
    int cap = r->total > r->count + count ? r->total : r->count + count;
    if (cap > 2000) cap = r->count + count > 2000 ? r->count + count : 2000;
    item *n = os_alloc((size_t)cap * sizeof *n), *old = r->items;
    if (!n) { os_free(t); return -1; }
    if (r->count) memcpy(n, old, (size_t)r->count * sizeof *n);
    os_lock(LOCK_UI); r->items = n; r->cap = cap; os_unlock(LOCK_UI);
    os_free(old);
  }
  it.p = 0;
  while (json_next(list, &it)) read_item(&r->items[r->count + added++], it);
  int total = json_int(json_key(all, "TotalRecordCount"), r->count + added);
  os_lock(LOCK_UI); r->count += added; r->total = total > r->count && added ? total : r->count; os_unlock(LOCK_UI);
  os_free(t);
  return added;
}
static row *new_row(page *p, const char *title, int shape)
{
  row *r = &p->r[p->rows < ROWS ? p->rows : ROWS - 1];
  memset(r, 0, sizeof *r);
  str_copy(r->title, sizeof r->title, title);
  r->shape = shape;
  return r;
}
static void keep_row(page *p, row *r) { if (r->count && p->rows < ROWS) p->rows++; else { os_free(r->items); r->items = 0; r->count = 0; } }

/* ---- the pages ---- */
static int fill_home(http *h, page *p)
{
  char path[300];
  row *r = new_row(p, "Continue Watching", SHAPE_WIDE);
  if (into_row(h, r, "/UserItems/Resume?limit=12&mediaTypes=Video&enableTotalRecordCount=false" ART, "Items") < 0) return 0;
  keep_row(p, r);
  r = new_row(p, "Next Up", SHAPE_WIDE);
  into_row(h, r, "/Shows/NextUp?limit=12&enableResumable=false&enableTotalRecordCount=false" ART, "Items");
  keep_row(p, r);
  u8 *t = ask(h, "GET", "/UserViews", 0, 0);
  if (!t) return 0;
  jv it = { 0, 0 }, views = json_key(json((char *)t, (u32)strlen((char *)t)), "Items");
  /* films, series, music, then whatever else there is */
  static const char *const order[] = { "movies", "tvshows", "music" };
  for (int turn = 0; turn < 4; turn++) for (it.p = 0; json_next(views, &it); ) {
    char kind[24], id[36], name[64];
    int k = 0;
    json_str(json_key(it, "CollectionType"), kind, sizeof kind);
    while (k < 3 && !str_eq(kind, order[k])) k++;
    if (k != turn || str_eq(kind, "livetv") || str_eq(kind, "books") || p->rows >= ROWS) continue;      /* full: new_row would take the last row's place */
    json_str(json_key(it, "Id"), id, sizeof id); json_str(json_key(it, "Name"), name, sizeof name);
    r = new_row(p, name, k == 2 || str_eq(kind, "playlists") ? SHAPE_SQUARE : SHAPE_TALL);
    str_copy(r->parent, sizeof r->parent, id);
    fmt(path, sizeof path, "/Items/Latest?limit=16&parentId=%s" ART, id);
    into_row(h, r, path, "");
    if (!r->count) { fmt(path, sizeof path, "/Items?limit=16&parentId=%s&sortBy=SortName" ART, id); into_row(h, r, path, "Items"); r->total = r->count; }
    keep_row(p, r);
  }
  os_free(t);
  if (p->rows < ROWS) {                                /* starred in Jellyfin: last, so the libraries stay on the first screen. Only where there is room: */
    r = new_row(p, "Favorites", SHAPE_TALL);            /* new_row on a full page would take the last row's place */
    into_row(h, r, "/Items?filters=IsFavorite&recursive=true&includeItemTypes=Movie,Series&sortBy=SortName&limit=16&enableTotalRecordCount=false" ART, "Items");
    keep_row(p, r);
  }
  if (p->rows < ROWS) {
    r = new_row(p, "Favorite Music", SHAPE_SQUARE);
    into_row(h, r, "/Items?filters=IsFavorite&recursive=true&includeItemTypes=MusicAlbum,MusicArtist,Playlist&sortBy=SortName&limit=16&enableTotalRecordCount=false" ART, "Items");
    keep_row(p, r);
  }
  return 1;
}
#define PART 60
static int fill_grid(http *h, page *p)
{
  char path[360];
  if (!p->rows) {
    row *r = new_row(p, "", p->about.type == T_ARTIST || p->about.number == SHAPE_SQUARE ? SHAPE_SQUARE : SHAPE_TALL);
    (void)r;
    p->rows = 1;
  }
  if (p->about.type == T_ARTIST) fmt(path, sizeof path, "/Items?albumArtistIds=%s&recursive=true&includeItemTypes=MusicAlbum&sortBy=ProductionYear,SortName&startIndex=%d&limit=%d" ART, p->about.id, p->r[0].count, PART);
  else fmt(path, sizeof path, "/Items?parentId=%s&sortBy=IsFolder,SortName&startIndex=%d&limit=%d" ART, p->about.id, p->r[0].count, PART);
  return into_row(h, &p->r[0], path, "Items") >= 0;
}
static int fill_series(http *h, page *p)
{
  char path[300], season[36];
  fmt(path, sizeof path, "/Shows/%s/Seasons?enableUserData=false", p->about.id);
  u8 *t = ask(h, "GET", path, 0, 0);
  if (!t) return 0;
  jv it = { 0, 0 }, list = json_key(json((char *)t, (u32)strlen((char *)t)), "Items");
  while (json_next(list, &it) && p->rows < ROWS) {
    char name[64];
    json_str(json_key(it, "Id"), season, sizeof season); json_str(json_key(it, "Name"), name, sizeof name);
    row *r = new_row(p, name, SHAPE_WIDE);
    fmt(path, sizeof path, "/Shows/%s/Episodes?seasonId=%s&isMissing=false" ART, p->about.id, season);
    into_row(h, r, path, "Items");
    r->total = r->count;
    keep_row(p, r);
  }
  os_free(t);
  return 1;
}
static int fill_album(http *h, page *p)
{
  char path[300];
  row *r = new_row(p, "", SHAPE_LIST);
  if (p->about.type == T_PLAYLIST) fmt(path, sizeof path, "/Items?parentId=%s&limit=300" ART, p->about.id);      /* in its own order */
  else fmt(path, sizeof path, "/Items?parentId=%s&recursive=true&mediaTypes=Audio&sortBy=ParentIndexNumber,IndexNumber,SortName&limit=300" ART, p->about.id);
  if (into_row(h, r, path, "Items") < 0) return 0;
  r->total = r->count;
  keep_row(p, r);
  return 1;
}
static int find_stream(jv streams, const char *type, int lang);
static int fill_movie(http *h, page *p)
{
  char path[120];
  fmt(path, sizeof path, "/Items/%s", p->about.id);
  u8 *t = ask(h, "GET", path, 0, 0);
  if (!t) return 0;
  jv o = json((char *)t, (u32)strlen((char *)t));
  static char text[900];                               /* the worker's */
  static page tracks;                                  /* only its tracks */
  item now;
  json_str(json_key(o, "Overview"), text, sizeof text);
  read_item(&now, o);
  jv streams = json_key(o, "MediaStreams"), it = { 0, 0 }, source = { 0, 0 };
  int sound_lang = g_set.sound_lang ? find_stream(streams, "Audio", g_set.sound_lang) : -1, sub_lang = g_set.sub_lang ? find_stream(streams, "Subtitle", g_set.sub_lang) : -1;
  if (sound_lang < 0 && json_next(json_key(o, "MediaSources"), &source)) sound_lang = json_int(json_key(source, "DefaultAudioStreamIndex"), -1);      /* the one the server plays when none is asked for */
  tracks.sound_count = tracks.sub_count = 0; tracks.sound_at = 0; tracks.sub_at = -1;
  while (json_next(streams, &it)) {                    /* what the settings ask for is picked at first, as playing without a pick would */
    char t[16];
    int index = json_int(json_key(it, "Index"), -1), sound;
    json_str(json_key(it, "Type"), t, sizeof t);
    if (index < 0 || !((sound = str_eq(t, "Audio")) || str_eq(t, "Subtitle"))) continue;
    int *count = sound ? &tracks.sound_count : &tracks.sub_count, want = sound ? sound_lang : sub_lang;
    int slot = *count < 8 ? (*count)++ : index == want ? 7 : -1;      /* full: the wanted one still gets the last place */
    if (slot < 0) continue;
    if (sound) { tracks.sounds[slot].index = index; json_str(json_key(it, "DisplayTitle"), tracks.sounds[slot].name, sizeof tracks.sounds[0].name); if (index == want) tracks.sound_at = slot; }
    else { tracks.subs[slot].index = index; json_str(json_key(it, "DisplayTitle"), tracks.subs[slot].name, sizeof tracks.subs[0].name); if (index == want) tracks.sub_at = slot; }
  }
  os_lock(LOCK_UI);
  memcpy(p->text, text, sizeof text); p->about = now;
  if (p->loaded) {                                     /* filled again after playing: what was picked stays, each where it still is */
    int was_sound = p->sound_count ? p->sounds[p->sound_at].index : -1, was_sub = p->sub_at < 0 ? -1 : p->subs[p->sub_at].index;
    for (int k = 0; k < tracks.sound_count; k++) if (tracks.sounds[k].index == was_sound) tracks.sound_at = k;
    if (p->sub_count && was_sub < 0) tracks.sub_at = -1;      /* Off stays off */
    for (int k = 0; k < tracks.sub_count; k++) if (tracks.subs[k].index == was_sub) tracks.sub_at = k;
  }
  memcpy(p->sounds, tracks.sounds, sizeof tracks.sounds); memcpy(p->subs, tracks.subs, sizeof tracks.subs);
  p->sound_count = tracks.sound_count; p->sub_count = tracks.sub_count; p->sound_at = tracks.sound_at; p->sub_at = tracks.sub_at;
  os_unlock(LOCK_UI);
  os_free(t);
  return 1;
}

static void url_text(char *out, int cap, const char *s)      /* s in a URL's query: all but letters and digits as %XX */
{
  int n = 0;
  for (; *s && n + 4 < cap; s++) {
    u8 c = (u8)*s;
    if ((c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z')) out[n++] = (char)c;
    else n += fmt(out + n, cap - n, "%%%02x", c);
  }
  out[n] = 0;
}
static int fill_search(http *h, page *p)               /* one question for most kinds, one for playlists so they are not crowded out */
{
  static const struct { int type, shape; const char *title; } KINDS[] = { { T_MOVIE, SHAPE_TALL, "Movies" }, { T_SERIES, SHAPE_TALL, "Shows" },
    { T_EPISODE, SHAPE_WIDE, "Episodes" }, { T_ALBUM, SHAPE_SQUARE, "Albums" }, { T_ARTIST, SHAPE_SQUARE, "Artists" }, { T_SONG, SHAPE_SQUARE, "Songs" } };
  char path[520], words[310];                          /* 99 bytes typed are at most 297 written as %XX, and the rest of the path is under 200 */
  url_text(words, sizeof words, p->about.name);
  fmt(path, sizeof path, "/Items?searchTerm=%s&recursive=true&includeItemTypes=Movie,Series,Episode,MusicAlbum,MusicArtist,Audio&limit=100" ART, words);
  u8 *t = ask(h, "GET", path, 0, 0);
  if (!t) return 0;
  jv list = json_key(json((char *)t, (u32)strlen((char *)t)), "Items"), it = { 0, 0 };
  static item one;                                     /* the worker's */
  for (int k = 0; k < COUNT(KINDS); k++) {
    int count = 0;
    for (it.p = 0; json_next(list, &it); ) { read_item(&one, it); count += one.type == KINDS[k].type; }
    if (!count) continue;
    row *r = new_row(p, KINDS[k].title, KINDS[k].shape);
    if (!(r->items = os_alloc((size_t)count * sizeof *r->items))) { os_free(t); return 0; }      /* the error and Retry, not "nothing found" */
    r->cap = count;
    for (it.p = 0; json_next(list, &it); ) { read_item(&one, it); if (one.type == KINDS[k].type) r->items[r->count++] = one; }
    r->total = r->count;
    keep_row(p, r);
  }
  os_free(t);
  if (p->rows < ROWS) {
    row *r = new_row(p, "Playlists", SHAPE_SQUARE);
    fmt(path, sizeof path, "/Items?searchTerm=%s&recursive=true&includeItemTypes=Playlist&limit=100&enableTotalRecordCount=false" ART, words);
    if (into_row(h, r, path, "Items") < 0) {
      while (p->rows > 0) { p->rows--; os_free(p->r[p->rows].items); p->r[p->rows].items = 0; p->r[p->rows].count = 0; }
      return 0;
    }
    r->total = r->count;
    keep_row(p, r);
  }
  return 1;
}

void page_free(page *p) { for (int i = 0; i < ROWS; i++) os_free(p->r[i].items); os_free(p); }

/* ---- the login ---- */
volatile int login_switching;
static volatile int login_gen;                         /* goes up with each change of who uses it */
static void plain(char *s) { for (; *s; s++) if ((u8)*s < 0x20 || *s == 0x7F) *s = ' '; }      /* a name with a tab or a line in it would break settings.txt */
static void now_using(login *o)                        /* g_set and o change places; with LOCK_LOGIN */
{
  login was;
  str_copy(was.address, sizeof was.address, g_set.address); str_copy(was.token, sizeof was.token, g_set.token); str_copy(was.user, sizeof was.user, g_set.user);
  str_copy(was.name, sizeof was.name, g_set.name); str_copy(was.device, sizeof was.device, g_set.device); was.check = g_set.check;
  str_copy(g_set.address, sizeof g_set.address, o->address); str_copy(g_set.token, sizeof g_set.token, o->token); str_copy(g_set.user, sizeof g_set.user, o->user);
  str_copy(g_set.name, sizeof g_set.name, o->name); str_copy(g_set.device, sizeof g_set.device, o->device); g_set.check = o->check;
  *o = was;
  login_gen++;
}
static void drop_other(int i) { if (i < 0 || i >= g_other_count) return; memmove(&g_others[i], &g_others[i + 1], (size_t)(g_other_count - i - 1) * sizeof *g_others); g_other_count--; }
static void switch_work(int i)
{
  if (i >= 0 && i < g_other_count) {
    os_lock(LOCK_LOGIN); now_using(&g_others[i]); os_unlock(LOCK_LOGIN);
    if (!g_others[i].token[0]) drop_other(i);          /* nobody had signed in yet: an added one that was given up */
    settings_save(); settings_tell();
    os_log("[login] switched to another one, %d others", g_other_count);
    login_state = g_set.token[0] ? LOGIN_IN : LOGIN_NONE;
  }
  login_switching = 0;
}
static void add_work(void)
{
  if (g_set.token[0] && g_other_count < OTHERS) {
    memset(&g_others[g_other_count], 0, sizeof *g_others);
    os_lock(LOCK_LOGIN);
    now_using(&g_others[g_other_count++]);             /* with an empty one */
    str_copy(g_set.address, sizeof g_set.address, g_others[g_other_count - 1].address); g_set.check = g_others[g_other_count - 1].check;
    new_device(g_set.device);
    os_unlock(LOCK_LOGIN);
    settings_save();
    os_log("[login] another one can sign in now, %d others", g_other_count);
  }
  login_state = g_set.token[0] ? LOGIN_IN : LOGIN_NONE;
  login_switching = 0;
}
static volatile int turn;                              /* goes up with every new try and every cancel: an older one ends */

static int take_login(u8 *t)                           /* what the server says to a login that it accepts */
{
  jv o = json((char *)t, (u32)strlen((char *)t)), u = json_key(o, "User");
  os_lock(LOCK_LOGIN);
  json_str(json_key(o, "AccessToken"), g_set.token, sizeof g_set.token);
  json_str(json_key(u, "Id"), g_set.user, sizeof g_set.user);
  json_str(json_key(u, "Name"), g_set.name, sizeof g_set.name);
  plain(g_set.token); plain(g_set.user); plain(g_set.name);
  login_gen++;
  os_unlock(LOCK_LOGIN);
  if (!g_set.token[0]) return 0;
  for (int i = g_other_count - 1; i >= 0; i--) if (str_eq(g_others[i].user, g_set.user) && str_eq(g_others[i].address, g_set.address)) drop_other(i);
  settings_save();
  os_log("[login] done, and kept");
  settings_tell();
  login_state = LOGIN_IN;
  return 1;
}

static void connect_work(http *h, int mine)
{
  int status;
  char path[120], secret[80], body[120];
  server s;
  if (mine != turn) return;
  login_state = LOGIN_WORKING; login_code[0] = 0;
  if (!jelly_server(&s)) { login_fail("Please enter a valid address, for example https://jellyfin.example.com"); return; }
  g_set.token[0] = 0;
  u8 *t = ask(h, "GET", "/System/Info/Public", 0, &status);
  if (!t) { login_fail(http_error(h)); return; }
  jv o = json((char *)t, (u32)strlen((char *)t));
  json_str(json_key(o, "ServerName"), login_server, sizeof login_server);
  char version[24];
  json_str(json_key(o, "Version"), version, sizeof version);
  int right = json_key(o, "ProductName").p && version[0];
  os_free(t);
  if (!right) { login_fail("This address is not a Jellyfin server."); return; }
  os_log("[login] a Jellyfin server, version %s", version);
  settings_save();
  t = ask(h, "POST", "/QuickConnect/Initiate", 0, &status);
  if (!t) {
    if (status >= 400) { str_copy(login_text, sizeof login_text, "Quick Connect is not active on this server."); login_state = LOGIN_NO_CODES; }
    else login_fail(http_error(h));
    return;
  }
  o = json((char *)t, (u32)strlen((char *)t));
  json_str(json_key(o, "Code"), login_code, sizeof login_code);
  json_str(json_key(o, "Secret"), secret, sizeof secret);
  os_free(t);
  login_state = LOGIN_CODE;
  fmt(path, sizeof path, "/QuickConnect/Connect?secret=%s", secret);
  for (int missed = 0; ; ) {
    for (int i = 0; i < 20 && mine == turn; i++) os_sleep(100);
    if (mine != turn) return;
    t = ask(h, "GET", path, 0, &status);
    if (!t) { if (status == 404 || ++missed > 10) { login_fail("The Quick Connect code has expired. Please try again."); return; } continue; }
    missed = 0;
    int yes = json_true(json_key(json((char *)t, (u32)strlen((char *)t)), "Authenticated"));
    os_free(t);
    if (yes) break;
  }
  int n = fmt(body, sizeof body, "{\"Secret\":");
  n += json_quote(body + n, (int)sizeof body - n - 2, secret);
  fmt(body + n, (int)sizeof body - n, "}");
  t = ask(h, "POST", "/Users/AuthenticateWithQuickConnect", body, 0);
  if (!t || !take_login(t)) login_fail(http_error(h));
  os_free(t);
}

static void password_work(http *h, char *name, char *password)
{
  char body[420];
  int status, n = fmt(body, sizeof body, "{\"Username\":");
  login_state = LOGIN_WORKING;
  g_set.token[0] = 0;
  n += json_quote(body + n, 180, name);
  n += fmt(body + n, (int)sizeof body - n, ",\"Pw\":");
  n += json_quote(body + n, 200, password);
  fmt(body + n, (int)sizeof body - n, "}");
  u8 *t = ask(h, "POST", "/Users/AuthenticateByName", body, &status);
  memset(body, 0, sizeof body); memset(password, 0, strlen(password));
  if (!t || !take_login(t)) login_fail(status == 401 ? "Invalid username or password. Please try again." : http_error(h));
  os_free(t);
}

/* ---- the worker ---- */
enum { JOB_FILL, JOB_CONNECT, JOB_PASSWORD, JOB_LOGOUT, JOB_REPORT, JOB_SWITCH, JOB_ADD, JOB_PLAYED };
typedef struct { int what, gen; page *p; char text[640]; } job;      /* gen: login_gen when it was put */
#define JOBS 16
static job jobs[JOBS];
static u32 jobs_in, jobs_out;
static void put_as(int what, page *p, const char *a, const char *b, int gen)
{
  os_lock(LOCK_JOBS);
  if (jobs_in - jobs_out < JOBS) {
    job *j = &jobs[jobs_in++ % JOBS];
    j->what = what; j->p = p; j->gen = gen;
    str_copy(j->text, 256, a ? a : "");
    str_copy(j->text + 256, sizeof j->text - 256, b ? b : "");
  } else { os_log("[jelly] too much to do at once, job %d is dropped", what); if (p) p->busy = 0; }
  os_unlock(LOCK_JOBS);
}
static void put(int what, page *p, const char *a, const char *b) { put_as(what, p, a, b, login_gen); }

static void work(http *h, job *j)
{
  if (j->what == JOB_FILL) {
    page *p = j->p;
    static const char *const NAMES[] = { "home", "library", "series", "album", "film", "search" };
    int ok = 1, things = 0;
    u32 t = os_ticks();
    p->error[0] = 0;
    if (!p->dropped) {
      ok = p->fill == FILL_HOME ? fill_home(h, p) : p->fill == FILL_GRID ? fill_grid(h, p) : p->fill == FILL_SERIES ? fill_series(h, p) : p->fill == FILL_ALBUM ? fill_album(h, p) : p->fill == FILL_SEARCH ? fill_search(h, p) : fill_movie(h, p);
      if (!ok) str_copy(p->error, sizeof p->error, http_error(h));
      for (int i = 0; i < p->rows; i++) things += p->r[i].count;
      os_log("[jelly] page %s: %s after %u ms, %d rows with %d things%s%s", NAMES[p->fill], ok ? "filled" : "failed", os_ticks() - t, p->rows, things, ok ? "" : ": ", ok ? "" : p->error);
    }
    os_lock(LOCK_UI); p->loaded = ok || (p->fill == FILL_MOVIE && p->loaded); p->more = 0; p->busy = 0; os_unlock(LOCK_UI);
  } else if (j->what == JOB_CONNECT) connect_work(h, str_int(j->text, 0));
  else if (j->what == JOB_PASSWORD) password_work(h, j->text, j->text + 256);
  else if (j->what == JOB_REPORT) { if (j->gen == login_gen)      /* login_gen only changes on this thread: it cannot change before ask() is done */
 os_free(ask(h, "POST", j->text, j->text + 256, 0)); else os_log("[jelly] a report of the one before is not sent"); }
  else if (j->what == JOB_SWITCH) switch_work(str_int(j->text, -1));
  else if (j->what == JOB_ADD) add_work();
  else if (j->what == JOB_PLAYED) os_free(ask(h, j->text + 256, j->text, 0, 0));
  else {
    os_free(ask(h, "POST", "/Sessions/Logout", 0, 0));
    os_lock(LOCK_LOGIN); g_set.token[0] = g_set.user[0] = g_set.name[0] = 0; login_gen++; os_unlock(LOCK_LOGIN);
    os_log("[login] logged out");
    if (g_other_count) { login_switching = 1; switch_work(0); return; }      /* the next one who is signed in */
    settings_save();
    login_state = LOGIN_NONE;
  }
}
static void worker(void *unused)
{
  static job now;
  u32 idle = 0;
  http *h = http_new(0);
  (void)unused;
  while (h) {
    int any;
    os_lock(LOCK_JOBS);
    if ((any = jobs_in != jobs_out)) { now = jobs[jobs_out % JOBS]; memset(&jobs[jobs_out++ % JOBS], 0, sizeof now); }
    os_unlock(LOCK_JOBS);
    if (any) { work(h, &now); idle = 0; }
    else { if (++idle == 330) http_close(h); os_sleep(30); }      /* ten seconds: the car's leave to be online is given back then */
  }
}
void jelly_start(void) { login_state = g_set.token[0] ? LOGIN_IN : LOGIN_NONE; os_thread("jellyfin", worker, 0); }
void jelly_fill(page *p) { p->busy = 1; put(JOB_FILL, p, 0, 0); }
void jelly_cancel(void) { turn++; login_state = LOGIN_NONE; }
void jelly_connect(void) { char t[12]; fmt(t, sizeof t, "%d", ++turn); login_state = LOGIN_WORKING; put(JOB_CONNECT, 0, t, 0); }
void jelly_password(const char *n, const char *p) { turn++; login_state = LOGIN_WORKING; put(JOB_PASSWORD, 0, n, p); }
void jelly_logout(void) { login_state = LOGIN_WORKING; put(JOB_LOGOUT, 0, 0, 0); }
void jelly_switch(int other) { char t[12]; fmt(t, sizeof t, "%d", other); turn++; login_switching = 1; put(JOB_SWITCH, 0, t, 0); }
void jelly_add(void) { turn++; login_switching = 1; put(JOB_ADD, 0, 0, 0); }

int jelly_who(void) { return login_gen; }
void jelly_report(int what, const item *i, const char *session, u32 at, int paused, int who)
{
  char body[384], ticks[16];
  if (!i->id[0]) return;
  fmt(ticks, sizeof ticks, at ? "%u0000" : "0", at);   /* 10000 to a ms */
  fmt(body, sizeof body, "{\"ItemId\":\"%s\",\"MediaSourceId\":\"%s\",\"PlaySessionId\":\"%s\",\"PositionTicks\":%s,\"IsPaused\":%s,\"CanSeek\":true,\"PlayMethod\":\"Transcode\"}",
      i->id, i->id, session, ticks, paused ? "true" : "false");
  put_as(JOB_REPORT, 0, what == REPORT_START ? "/Sessions/Playing" : what == REPORT_STOP ? "/Sessions/Playing/Stopped" : "/Sessions/Playing/Progress", body, who);
}

void jelly_played(const item *i)
{
  char path[80];
  if (!i->id[0]) return;
  fmt(path, sizeof path, "/UserPlayedItems/%s", i->id);
  put(JOB_PLAYED, 0, path, i->played ? "POST" : "DELETE");
}

/* ---- streams ---- */
static int find_stream(jv streams, const char *type, int lang)
{
  jv it = { 0, 0 };
  while (json_next(streams, &it)) {
    char t[16], l[16];
    json_str(json_key(it, "Type"), t, sizeof t); json_str(json_key(it, "Language"), l, sizeof l);
    if (str_eq(t, type) && (str_eq(l, LANGS[lang].code) || str_eq(l, LANGS[lang].other))) return json_int(json_key(it, "Index"), -1);
  }
  return -1;
}
int jelly_stream(http *h, const item *i, u32 from, const char *session, char *path, int cap)
{
  static const int rates[3] = { 700000, 1500000, 3000000 }, widths[3] = { 480, 736, 736 };
  int n, quality = g_set.quality == QUALITY_AUTO ? i->lower ? 0 : 1 : g_set.quality;
  char ticks[16];
  fmt(ticks, sizeof ticks, from ? "%u0000" : "0", from);
  if (i->playable == 2) {
    fmt(path, cap, "/Audio/%s/stream.mp3?static=false&audioCodec=mp3&audioBitRate=192000&audioSampleRate=48000&maxAudioChannels=2&deviceId=%s&playSessionId=%s&startTimeTicks=%s", i->id, g_set.device, session, ticks);
    return 1;
  }
  n = fmt(path, cap, "/Videos/%s/stream.ts?static=false&mediaSourceId=%s&deviceId=%s&playSessionId=%s&videoCodec=h264&audioCodec=mp3&maxWidth=%d&maxHeight=832&videoBitRate=%d"
          "&audioBitRate=128000&audioSampleRate=48000&maxAudioChannels=2&transcodingMaxAudioChannels=2&profile=main&level=31&maxFramerate=30&startTimeTicks=%s"
          "&allowVideoStreamCopy=false&allowAudioStreamCopy=false&context=Streaming", i->id, i->id, g_set.device, session, widths[quality], rates[quality], ticks);
  int sound = i->pick_sound > 0 ? i->pick_sound - 1 : -1, sub = i->pick_subs > 0 ? i->pick_subs - 1 : -1;
  int by_lang = (!i->pick_sound && g_set.sound_lang) || (!i->pick_subs && g_set.sub_lang);
  if (by_lang) {                                       /* the film's streams, for the language of the settings */
    char ask_for[100];
    fmt(ask_for, sizeof ask_for, "/Items/%s?fields=MediaStreams", i->id);
    u8 *t = ask(h, "GET", ask_for, 0, 0);
    if (!t) return 0;
    jv streams = json_key(json((char *)t, (u32)strlen((char *)t)), "MediaStreams");
    if (!i->pick_sound && g_set.sound_lang) sound = find_stream(streams, "Audio", g_set.sound_lang);
    if (!i->pick_subs && g_set.sub_lang) sub = find_stream(streams, "Subtitle", g_set.sub_lang);
    os_free(t);
  }
  os_log("[jelly] streams: sound %d, subtitles %d (picked: %d, %d)", sound, sub, i->pick_sound, i->pick_subs);
  if (sound >= 0) n += fmt(path + n, cap - n, "&audioStreamIndex=%d", sound);
  if (sub >= 0) n += fmt(path + n, cap - n, "&subtitleStreamIndex=%d&subtitleMethod=Encode", sub);
  return 1;
}
int jelly_next(http *h, const item *after, item *next)
{
  char path[200];
  int found = 0;
  if (after->type != T_EPISODE || !after->series[0]) return 0;
  fmt(path, sizeof path, "/Shows/%s/Episodes?startItemId=%s&limit=2&isMissing=false", after->series, after->id);
  u8 *t = ask(h, "GET", path, 0, 0);
  if (!t) return 0;
  jv it = { 0, 0 }, list = json_key(json((char *)t, (u32)strlen((char *)t)), "Items");
  while (json_next(list, &it)) { read_item(next, it); if (!str_eq(next->id, after->id)) { found = 1; break; } }
  os_free(t);
  return found;
}
