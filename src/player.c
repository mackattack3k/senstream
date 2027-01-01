/* player.c - plays what the pages ask for: a film or a song from Jellyfin, or a test clip from a USB stick, \UH*\Senstream\*.ts.
 *
 *   [fetch thread]: server or file -> 14 MB, which a car needs: there are tunnels
 *   [reader thread]: -> ts.c -> video.c
 *                         `--> mp3.c -> sound.c, whose clock tells which picture is due */
#include "unit.h"
#include "../core/browse.h"
#include "../core/media.h"

volatile int player_state;
static HANDLE wake;
static volatile int begin, halt;
static const char *volatile text = "";
static char trouble[200];
static volatile int silent;                            /* no sound to go by: the unit's ticks are the clock */
static volatile u32 base_ms, base_tick, last_ms;
static volatile int have_video, have_audio, whole;     /* whole: all of the stream has been read */
static volatile u32 loading, wanted_sound;             /* ms of sound to have before it begins, or goes on */

/* what is to be played. LOCK_PLAY */
static item list[QUEUE_MOST];
static int list_count, list_at;
static u32 list_from;
static int clip_mode, clip_number;
/* what is being played */
static item cur;
static volatile u32 cur_from, origin;                  /* the film's time at which the stream begins, and the stream's own time there */
static char session[36];
static int who;                                        /* the login it began under: jelly_who */
static volatile int started;
static volatile u32 since;                             /* the tick when it began to play, after a start, a seek or a pause */

/* ---- the time ---- */
static u32 stream_ms(void)
{
  if (!silent) return have_audio ? sound_ms() : base_ms;
  return player_state == PLAYER_PLAYING ? base_ms + (GetTickCount() - base_tick) : base_ms;
}
u32 player_ms(void) { return stream_ms() - (silent ? 0 : (u32)g_set.delay); }
static u32 film_ms(void)
{
  int d = started ? (int)(stream_ms() - origin) : 0;
  return cur_from + (d > 0 ? (u32)d : 0);
}
static void to_silence(const char *why)
{
  if (silent) return;
  u32 at = stream_ms();
  LOG("[player] %s", why);
  base_ms = at; base_tick = GetTickCount(); silent = 1;
}

/* ---- fetching ---- */
#define PIPE (14u << 20)                               /* over a minute at 1.5 Mbps */
static u8 *pipe;
static u32 pipe_size;                                  /* PIPE, or less where the unit does not give that much */
static volatile u32 pipe_in, pipe_out;                 /* counted in bytes, round past 4 GB in a long film */
static u32 in_at, out_at;                              /* where in the pipe that is */
static volatile int fetching, quit;
static volatile int pipe_end;                          /* 1: that was all, 2: broken off */
static wchar_t path[420];

static void pour(const u8 *p, u32 k)
{
  while (k && !quit) {
    u32 room = pipe_size - (pipe_in - pipe_out), m = k < room ? k : room;
    if (!m) { Sleep(20); continue; }
    if (m > pipe_size - in_at) m = pipe_size - in_at;
    copy_fast(pipe + in_at, p, m);
    in_at = (in_at + m) % pipe_size;
    __atomic_store_n(&pipe_in, pipe_in + m, __ATOMIC_RELEASE);
    p += m; k -= m;
  }
}
static const char NO_SUBS[] = "The server could not add the subtitles, so they are off.";
static volatile u32 no_subs_at;                        /* when it was said: it goes after a while, it is over the film */
static int fetch_film(http *h)                         /* gives pipe_end */
{
  static u8 piece[16384];
  static char where[1300];
  char auth[400];
  server s;
  if (!jelly_login(&s, auth, sizeof auth)) return 2;
  if (!jelly_stream(h, &cur, cur_from, session, where, sizeof where)) { str_copy(trouble, sizeof trouble, http_error(h)); return 2; }
  int status = http_ask(h, &s, "GET", where, auth, 0), r = 0;
  if (status == 500 && cur.pick_subs >= 0 && str_find(where, "subtitleStreamIndex=") >= 0) {      /* its ffmpeg may not draw subtitles (no libass): without them, then */
    LOG("[player] the server cannot give it with subtitles drawn in; without them");
    http_close(h);
    cur.pick_subs = -1;
    os_lock(LOCK_PLAY); if (str_eq(list[list_at].id, cur.id)) list[list_at].pick_subs = -1; os_unlock(LOCK_PLAY);      /* a seek or a new try does not ask again */
    no_subs_at = GetTickCount(); text = NO_SUBS;
    return fetch_film(h);
  }
  if (status != 200) {
    if (status < 0) str_copy(trouble, sizeof trouble, http_error(h)); else fmt(trouble, sizeof trouble, "The server returned an error (%d).", status);
    LOG("[player] the stream does not come: %d", status);
    http_close(h);
    return 2;
  }
  /* a connection that is silent (-2) is given up after 25 s, but not while there is still something to play: it may come back */
  for (u32 heard = GetTickCount(); !quit; ) {
    r = http_read(h, piece, sizeof piece, 1000);
    if (r > 0) { pour(piece, (u32)r); heard = GetTickCount(); }
    else if (r != -2 || (GetTickCount() - heard >= 25000 && pipe_in == __atomic_load_n(&pipe_out, __ATOMIC_ACQUIRE))) break;
  }
  http_close(h);                                       /* what has not been read is not wanted any more */
  if (r < 0 && !quit) { LOG("[player] the connection is lost: %d", r); str_copy(trouble, sizeof trouble, "The connection to the server was lost."); }
  return r ? 2 : 1;
}
static int fetch_clip(void)
{
  static u8 piece[32768];
  DWORD k = 0;
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (f == INVALID_HANDLE_VALUE) return 2;
  while (!quit && ReadFile(f, piece, sizeof piece, &k, 0) && k) pour(piece, k);
  CloseHandle(f);
  return 1;
}
static void fetcher(void *unused)
{
  http *h = http_new(&quit);
  (void)unused;
  for (;;) {
    if (!fetching) { Sleep(20); continue; }
    pipe_end = h ? path[0] ? fetch_clip() : fetch_film(h) : 2;
    __atomic_store_n(&fetching, 0, __ATOMIC_RELEASE);
  }
}

/* ---- the reader thread ---- */
static void tell_server(int what)
{
  static u32 told;
  if (!cur.id[0] || (what == REPORT_PROGRESS && GetTickCount() - told < 10000)) return;
  told = GetTickCount();
  jelly_report(what, &cur, session, film_ms(), player_state == PLAYER_PAUSED, who);
}
/* called whenever the reader waits or has read something: is there enough to begin, or to go on? stuck 1: there is no room for more
 * pictures, so sound that has not come by now is not coming; 2: none for more sound */
static void ready_yet(int stuck)
{
  if (started) tell_server(REPORT_PROGRESS);
  if (player_state != PLAYER_LOADING || halt || !(have_video || have_audio)) return;
  u32 t = GetTickCount() - loading;
  int pictures = video_ready() >= 4 || video_state != VIDEO_FINE || !have_video, sound = have_audio ? sound_waiting() >= wanted_sound : stuck;
  if (!(pictures && sound) && !whole && !(stuck && t >= 8000)) return;
  LOG("[player] begins after %u ms: %d pictures and %u ms of sound are ready, %u kB behind them", t, video_ready(), sound_waiting(), (pipe_in - pipe_out) >> 10);
  if (!have_audio) to_silence("there is no sound in it"); else if (!silent) sound_play(1);
  if (text != NO_SUBS) text = "";                      /* that one stays its while */
  base_tick = GetTickCount();
  if (!started) since = base_tick;
  player_state = PLAYER_PLAYING;
  if (!started) { started = 1; tell_server(REPORT_START); }
}

static void on_video(void *ctx, const u8 *p, u32 k, u32 ms)
{
  int w, h, key = h264_size(p, k, &w, &h);
  (void)ctx;
  if (halt || (!have_video && !key)) return;
  if (!have_video) { if (!have_audio) origin = base_ms = ms; have_video = 1; video_start(w, h); }
  if ((int)(ms - last_ms) > 0) last_ms = ms;
  while (!halt && !video_push(p, k, ms, key)) { ready_yet(1); Sleep(10); }
}
static void on_sound(void *ctx, const short *s, int frames, int channels, int rate, u32 ms)
{
  (void)ctx;
  if (!have_audio) { LOG("[player] sound: %d Hz, %d channels", rate, channels); if (!have_video) origin = ms; }
  while (!halt && !silent && !sound_put(s, frames, channels, rate, ms)) { ready_yet(2); Sleep(10); }
  have_audio = 1;
}
static void on_audio(void *ctx, const u8 *p, u32 k, u32 ms) { (void)ctx; if (!halt) mp3_push(p, k, ms); }

/* the n-th clip by name on the first stick that has any; 0: there is none */
static int find_clip(int which)
{
  static wchar_t names[32][64];
  WIN32_FIND_DATAW s, f;
  wchar_t w[340];
  int count = 0;
  HANDLE h = FindFirstFileW(L"\\UH*", &s);
  if (h == INVALID_HANDLE_VALUE) { LOG("[player] no USB stick"); return 0; }
  do {
    wsprintfW(w, L"\\%s\\" APP_FOLDER L"\\*.ts", s.cFileName);
    HANDLE k = FindFirstFileW(w, &f);
    if (k == INVALID_HANDLE_VALUE) continue;
    do {
      if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY || f.cFileName[0] == '.' || ihu_wcslen(f.cFileName) > 63 || count == 32) continue;      /* "._name" is what a Mac adds */
      int at = count++;
      for (; at > 0; at--) {                           /* into its place in the alphabet */
        const wchar_t *a = names[at - 1], *b = f.cFileName;
        while (*a && *a == *b) a++, b++;
        if (*a <= *b) break;
        memcpy(names[at], names[at - 1], sizeof names[at]);
      }
      memcpy(names[at], f.cFileName, (ihu_wcslen(f.cFileName) + 1) * 2);
    } while (FindNextFileW(k, &f));
    FindClose(k);
    if (count) break;
  } while (FindNextFileW(h, &s));
  FindClose(h);
  if (!count) { LOG("[player] no clip on the stick"); return 0; }
  LOG("[player] clip %d of %d", which % count + 1, count);  /* not its name: others can read the log */
  wsprintfW(path, L"\\%s\\" APP_FOLDER L"\\%s", s.cFileName, names[which % count]);
  return 1;
}

static u32 tell_at, tell_got;                          /* the last time, for the speed */
static void tell(void)
{
  u32 shown, skipped, now = GetTickCount(), in = pipe_in;
  video_counts(&shown, &skipped);
  LOG("[player] at %u ms: %u pictures decoded in time, %u left out as too late, %d waiting, %u ms of sound waiting, %u kB fetched ahead, %u kB/s came", stream_ms(), shown, skipped, video_ready(), sound_waiting(), (pipe_in - pipe_out) >> 10,
      (in - tell_got) / (now - tell_at ? now - tell_at : 1));
  tell_at = now; tell_got = in;
}

enum { WENT_STOPPED, WENT_ENDED, WENT_BROKEN, WENT_NOTHING };
static int play(void)
{
  static ts demux;
  static u8 video[TS_VIDEO_MOST], audio[TS_AUDIO_MOST], piece[188 * 170];
  u32 told = GetTickCount(), total = 0;
  int song = cur.playable == 2, first = 1;
  u8 r[16];
  text = ""; trouble[0] = 0;
  loading = GetTickCount(); wanted_sound = 300;
  have_video = have_audio = whole = silent = started = 0; base_ms = last_ms = origin = 0;
  for (u32 t = GetTickCount(); sound_state != SOUND_IDLE && GetTickCount() - t < 1000; ) Sleep(10);      /* the last one's end */
  sound_flush();
  if (!pipe) {
    for (pipe_size = PIPE; !(pipe = ihu_alloc(pipe_size)) && pipe_size > 4u << 20; ) pipe_size /= 2;
    if (!pipe) { text = "Not enough memory to play this."; return WENT_NOTHING; }
    if (pipe_size < PIPE) LOG("[player] the unit gives only %u kB to fetch ahead into, not %u", pipe_size >> 10, PIPE >> 10);
  }
  os_random(r, sizeof r);
  for (int i = 0; i < 16; i++) fmt(session + 2 * i, 3, "%02x", (u32)r[i]);
  who = jelly_who();
  pipe_in = pipe_out = in_at = out_at = 0; pipe_end = 0; quit = 0;
  tell_at = GetTickCount(); tell_got = 0;
  __atomic_store_n(&fetching, 1, __ATOMIC_RELEASE);
  ts_start(&demux, video, audio, on_video, on_audio, 0);
  mp3_start(on_sound, 0);
  while (!halt) {
    int end = pipe_end;                                /* before looking whether there is more */
    u32 k = __atomic_load_n(&pipe_in, __ATOMIC_ACQUIRE) - pipe_out;
    if (!k) { if (end) break; ready_yet(0); Sleep(10); continue; }
    if (k > sizeof piece) k = sizeof piece;
    if (k > pipe_size - out_at) k = pipe_size - out_at;
    copy_fast(piece, pipe + out_at, k);
    out_at = (out_at + k) % pipe_size;
    __atomic_store_n(&pipe_out, pipe_out + k, __ATOMIC_RELEASE);
    total += k;
    if (!song) ts_push(&demux, piece, k); else if (first) mp3_push(piece, k, 0); else mp3_more(piece, k);
    first = 0;
    ready_yet(0);
    if (GetTickCount() - told > 10000) { told = GetTickCount(); tell(); }
  }
  if (!halt) { ts_end(&demux); mp3_end(); }
  whole = 1;
  LOG("[player] %u kB read%s", total >> 10, halt ? ", stopped" : pipe_end == 2 ? ", broken off" : ", to the end");
  int went = halt ? WENT_STOPPED : pipe_end == 2 ? WENT_BROKEN : WENT_ENDED;
  if (!have_video && !have_audio && went == WENT_ENDED) { text = "Playback failed because the media is not supported."; LOGE("[player] neither H.264 nor MP3 in it, %u bytes unusable", demux.lost); went = WENT_NOTHING; }
  while (!halt && (have_video || have_audio)) {        /* what is still on its way */
    ready_yet(1);
    if (player_state == PLAYER_PLAYING && (silent ? (int)(stream_ms() - last_ms) > 200 : !sound_waiting())) { Sleep(300); break; }
    Sleep(20);
  }
  if (halt) went = WENT_STOPPED;
  tell();
  u32 at = film_ms();
  if (started) { if (went == WENT_ENDED && cur.length) at = cur.length; jelly_report(REPORT_STOP, &cur, session, at, 0, who); }
  quit = 1;
  sound_play(0);
  video_stop();
  while (__atomic_load_n(&fetching, __ATOMIC_ACQUIRE)) Sleep(10);
  if (started && went != WENT_ENDED) { cur_from = at; started = 0; }      /* to go on from there. The stream's own time is in it now, and counts no more */
  return went;
}

static int next_one(void)                              /* what comes by itself: the album's next song, the series' next episode */
{
  static http *h;
  static item n;
  int found = 0;
  os_lock(LOCK_PLAY);
  if (!begin && list_at + 1 < list_count) { list_at++; list_from = 0; found = 1; }
  os_unlock(LOCK_PLAY);
  if (found || !g_set.autoplay || cur.type != T_EPISODE) return found;
  if (!h) h = http_new(&halt);
  found = h && jelly_next(h, &cur, &n);
  if (h) http_close(h);
  os_lock(LOCK_PLAY);
  if (found && !begin && !halt) { list[0] = n; list_count = 1; list_at = 0; list_from = 0; } else found = 0;
  os_unlock(LOCK_PLAY);
  LOG("[player] another episode: %d", found);
  return found;
}

static DWORD reader(void *unused)
{
  int tries = 0, again = 0;
  (void)unused;
  touch_stack(20);                                     /* minimp3 wants 16 kB at once */
  for (;;) {
    if (!again) { WaitForSingleObject(wake, 250); tries = 0; }
    os_lock(LOCK_PLAY);
    int wanted = begin || again;
    if (!wanted && player_state == PLAYER_LOADING) player_state = PLAYER_IDLE;      /* stopped before it had begun */
    os_unlock(LOCK_PLAY);
    if (!wanted) continue;
    again = 0;
    os_lock(LOCK_PLAY);
    begin = 0; halt = 0;
    player_state = PLAYER_LOADING;
    if (clip_mode) { memset(&cur, 0, sizeof cur); str_copy(cur.name, sizeof cur.name, "Test clip"); cur.playable = 1; cur_from = 0; }
    else { cur = list[list_at]; cur_from = list_from; }
    os_unlock(LOCK_PLAY);
    path[0] = 0;
    if (clip_mode && !find_clip(clip_number)) { text = "No test clip found. Put .ts files in a folder called Senstream on a USB stick, then press play."; player_state = PLAYER_IDLE; continue; }
    u32 from = cur_from;
    static const char *const TYPES[T_OTHER + 1] = { "film", "series", "season", "episode", "album", "artist", "song", "folder", "playlist", "other" };
    LOG("[player] play: %s, from %u ms of %u, number %d of %d, try %d", clip_mode ? "test clip" : TYPES[cur.type], cur_from, cur.length, clip_mode ? 1 : list_at + 1, clip_mode ? 1 : list_count, tries + 1);
    if (car_moving && (clip_mode || cur.playable != 2)) LOG("[player] a film starts while driving: video while driving is turned on");      /* also the next episode by itself */
    int went = play();
    if (begin) { again = 1; tries = 0; continue; }     /* something else is wanted already */
    if (went == WENT_ENDED && clip_mode) clip_number++;
    if (went == WENT_ENDED && !clip_mode && next_one()) { player_state = PLAYER_LOADING; again = 1; tries = 0; continue; }
    if (went == WENT_BROKEN && !clip_mode && !begin) {
      if (cur_from - from > 20000) tries = 0;
      if (++tries <= 6) {
        LOG("[player] try %d to go on", tries);
        os_lock(LOCK_PLAY); if (!begin) list_from = cur_from; os_unlock(LOCK_PLAY);
        player_state = PLAYER_LOADING;
        if (tries > 1) text = trouble;
        for (int i = 0; i < 30 * tries && !halt; i++) Sleep(100);
        if (!halt || begin) { again = 1; continue; }
      } else text = trouble;
    }
    os_lock(LOCK_PLAY); if (!begin) list_from = went == WENT_ENDED ? 0 : cur_from; os_unlock(LOCK_PLAY);
    if (!begin) player_state = PLAYER_IDLE;
  }
  return 0;
}

/* ---- the window's thread ---- */
static const char PARKED[] = "Video is only available while parked.", HELD[] = "The app closed unexpectedly the last time a video started. Press play to try again.";
static int film(void) { return clip_mode || list[list_at].playable != 2; }
static int held_back(void) { return film() && car_moving && !g_set.drive_video; }      /* only while parked, unless the setting says otherwise */
static int for_camera, for_sound;                      /* the pause is from wait_or_go() or the car taking the sound, and nobody has pressed anything since */
static void go(void)                                   /* with LOCK_PLAY */
{
  for_camera = for_sound = 0;
  if (held_back()) { text = PARKED; if (player_state != PLAYER_IDLE) halt = 1; return; }
  if (film() && video_state == VIDEO_HELD) { text = HELD; if (player_state != PLAYER_IDLE) halt = 1; return; }
  text = "";
  begin = 1; halt = 1;                                 /* ends what is playing; the reader takes halt back when it begins */
  player_state = PLAYER_LOADING;
  SetEvent(wake);
}
void player_play(const item *items, int count, int at, u32 from)
{
  os_lock(LOCK_PLAY);
  memcpy(list, items, (size_t)count * sizeof *list);
  list_count = count; list_at = at; list_from = from; clip_mode = 0;
  go();
  os_unlock(LOCK_PLAY);
}
void player_clip(void) { os_lock(LOCK_PLAY); clip_mode = 1; go(); os_unlock(LOCK_PLAY); }
void player_seek(u32 ms) { os_lock(LOCK_PLAY); if (!clip_mode && list_count) { list_from = ms; go(); } os_unlock(LOCK_PLAY); }
void player_next(void) { os_lock(LOCK_PLAY); if (!clip_mode && list_at + 1 < list_count) { list_at++; list_from = 0; go(); } os_unlock(LOCK_PLAY); }
void player_prev(void)
{
  os_lock(LOCK_PLAY);
  if (!clip_mode && list_count) {
    u32 at = started && !begin && str_eq(cur.id, list[list_at].id) ? film_ms() : list_from;
    if (at <= 5000 && list_at) list_at--;
    list_from = 0; go();
  }
  os_unlock(LOCK_PLAY);
}

void player_toggle(void)
{
  for_camera = for_sound = 0;
  if (player_state == PLAYER_PLAYING) {
    base_ms = stream_ms();
    player_state = PLAYER_PAUSED;
    sound_play(0);
    LOG("[player] paused");
  } else if (held_back()) text = PARKED;
  else if (player_state == PLAYER_PAUSED) {
    LOG("[player] goes on");
    text = "";
    base_tick = since = GetTickCount();
    if (!silent) sound_play(1);
    player_state = PLAYER_PLAYING;
  } else if (player_state == PLAYER_IDLE) {
    os_lock(LOCK_PLAY);
    if (video_state == VIDEO_HELD) video_dare();
    if (clip_mode || list_count) go();
    os_unlock(LOCK_PLAY);
  }
}

void player_stop(void)
{
  os_lock(LOCK_PLAY);
  for_camera = for_sound = 0;
  if (player_state != PLAYER_IDLE) LOG("[player] stopped");
  begin = 0; halt = 1;                                 /* the reader sees it, also when it has not begun yet, and ends everything */
  text = "";
  os_unlock(LOCK_PLAY);
}
int player_stopping(void) { return halt && !begin && player_state != PLAYER_IDLE; }
void player_hidden(void) { if (film()) player_stop(); }      /* music goes on; the decoder is the car's too and is not kept while nobody looks */

/* it has run dry. With the quality on Automatic a film that does so twice within three minutes goes on from there at the lower step; 1: it does.
 * What runs out within ten seconds of a start, a seek or a pause does not count: little was ready then */
static int step_down(void)
{
  int down = 0;
  u32 t = GetTickCount();
  os_lock(LOCK_PLAY);
  item *i = &list[list_at];
  if (g_set.quality == QUALITY_AUTO && !clip_mode && film() && !i->lower && !halt && str_eq(i->id, cur.id) && t - since >= 10000) {
    down = i->dry && t - i->dry <= 180000;
    if (down) { LOG("[player] ran dry twice within %u s: automatic quality goes down to 700 kbps", (t - i->dry) / 1000); i->lower = 1; list_from = film_ms(); go(); }
    i->dry = t | 1;
  }
  os_unlock(LOCK_PLAY);
  return down;
}

static const char TAKEN[] = "Paused because another source is playing.", BACKING[] = "Paused while backing.";
static int backs(void) { return g_set.backing == BACKING_ALL || (g_set.backing != BACKING_NONE && film()); }

/* the reversing camera is up, or another source took the sound: what plays waits, and goes on by itself, unless play or pause was pressed meanwhile */
static void wait_or_go(void)
{
  static int seen;                                     /* the car_covered that was dealt with */
  int c = car_covered;
  if (player_state != PLAYER_PAUSED) for_camera = for_sound = 0;
  if (c && c != seen && player_state == PLAYER_PLAYING) {
    seen = c;
    if (!backs()) return;
    player_toggle();
    text = BACKING;
    for_camera = 1;
  }
  if (!c && for_camera) {
    for_camera = 0;
    if (silent || sound_ours()) player_toggle();
    else { for_sound = 1; text = TAKEN; }              /* another source may have taken the sound */
  }
  if (for_sound && sound_ours() && !halt && !held_back()) {
    if (c && backs()) { seen = c; for_sound = 0; for_camera = 1; text = BACKING; }      /* wait for the camera too */
    else { LOG("[player] the sound is back"); player_toggle(); }
  }
}

void player_beat(void)
{
  static const char *said = "";
  if (text == NO_SUBS && GetTickCount() - no_subs_at > 8000) text = "";
  if (text != said) { said = text; if (said[0]) LOG("[player] the screen says: %s", said); }
  static u32 dry;
  if (held_back() && player_state != PLAYER_IDLE && !halt) { player_stop(); text = PARKED; }
  wait_or_go();
  if (player_state != PLAYER_PLAYING) { dry = 0; return; }
  if (sound_state == SOUND_REFUSED && !silent) {
    if (film()) { to_silence("no sound: the ticks are the clock now"); sound_play(0); text = "No sound. The car is not allowing audio right now."; }
    else { player_toggle(); text = "The car is not allowing audio right now."; }
  }
  if (sound_state == SOUND_TAKEN) { player_toggle(); text = TAKEN; for_sound = 1; }
  if (video_state == VIDEO_BROKEN && have_video) text = "Playback failed due to an error decoding the media.";
  /* the stream does not keep up: wait until there is more of it */
  if (silent || whole || !have_audio || sound_state != SOUND_ON || sound_waiting()) { dry = 0; return; }
  if (!dry) dry = GetTickCount() | 1;
  if ((int)(GetTickCount() - dry) < 250) return;       /* signed: with its | 1 it may be a ms ahead */
  LOG("[player] nothing left to play, waiting for more");
  dry = 0;
  if (step_down()) return;
  loading = GetTickCount(); wanted_sound = 2000;
  player_state = PLAYER_LOADING;
  sound_play(0);
}

void player_tell(ui_player *p)                         /* for the screen */
{
  static u32 shown_at;
  int s = player_state;
  os_lock(LOCK_PLAY);
  p->text = text;
  p->show = s == PLAYER_PLAYING ? SHOW_PAUSE : s == PLAYER_PAUSED ? SHOW_PLAY : s == PLAYER_LOADING && !(halt && !begin) ? SHOW_BUSY : text[0] ? SHOW_PLAY : SHOW_NOTHING;
  p->active = s != PLAYER_IDLE;
  if (begin || !clip_mode) p->now = list[list_at];
  if (clip_mode) { memset(&p->now, 0, sizeof p->now); str_copy(p->now.name, sizeof p->now.name, "Test clip"); p->now.playable = 1; }
  p->sound_only = p->now.playable == 2;
  p->length = p->now.length;
  p->next = !clip_mode && list_at + 1 < list_count;
  if (started && !begin && s != PLAYER_IDLE && str_eq(cur.id, p->now.id)) shown_at = film_ms(); else shown_at = clip_mode ? 0 : list_from;
  p->at = shown_at;
  os_unlock(LOCK_PLAY);
}

int player_item(item *i)                               /* what is loading, playing or paused, for the driver display, from any thread. 0: nothing, or it is being stopped */
{
  os_lock(LOCK_PLAY);
  int any = player_state != PLAYER_IDLE && (begin || !halt);
  if (any && !clip_mode) *i = list[list_at];
  if (any && clip_mode) { memset(i, 0, sizeof *i); str_copy(i->name, sizeof i->name, "Test clip"); i->type = T_OTHER; }
  os_unlock(LOCK_PLAY);
  return any;
}

void player_start(void)
{
  wake = CreateEventW(0, 0, 0, 0);
  thread_start("player", reader, 0, 256 * 1024, 249);
  os_thread("fetch", fetcher, 0);
}
