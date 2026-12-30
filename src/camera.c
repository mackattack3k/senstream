/* camera.c - does the car have something of its own on the screen, the reversing camera for one? The app is not told: it stays shown behind it.
 * Two signs, both as Android Auto+ (aaayd) has them in src/wheel.c and src/graph30.c, seen by it in one car, an IHU 3.0, and here in one with a 3.2.
 *
 *   1. HMIManager calls notifyApplicationScreenStatus of the car's own AndroidAuto.exe, whether a phone is connected or not: 0 or 1, something
 *      covers the screen (half a second before the camera), 2 to 4, nothing does. After the camera a 3.0 often has no word at all.
 *      The calls to a program lie in a named memory that keeps the last one until the next. We only read it.
 *   2. The display has another mode while the camera is up. On the 3.2 it was back up to 5 s before the camera had gone, when driving forward
 *      after R; the 4 came just then. So the word is waited for, and the mode alone counts only after half a minute, or if no word began it. */
#include "unit.h"
#include "../core/jelly.h"
#define PROGRAMS 40
#define SCREEN_CALL 0x00210000u                        /* service 0x21, Android Auto, function 0 */
#define NO_WORD 0xFFFFFFFFu

volatile int car_covered;

/* ---- the unit's named memories. Each begins with its size, 4 bytes; the places below count from behind it.
 * UI_FUNCDB_SHAREDINFO_MEMORY: +0x80 number of programs, +0x88 + 128 * i the name of number i
 * UI_FUNCDB_QUEUE_FUNCTION_ii: room, bytes written, bytes read, state, then from +0x10 on the function and its arguments, 4 bytes each ---- */
static HANDLE (*mapping)(HANDLE, void *, DWORD, DWORD, DWORD, const wchar_t *);
static void *(*view_of)(HANDLE, DWORD, DWORD, DWORD, DWORD);
static BOOL (*view_end)(const void *);

static const volatile u32 *shared(const wchar_t *name, u32 least)      /* 0 if nobody has made it yet. It is kept until the app ends */
{
  HANDLE h = mapping(INVALID_HANDLE_VALUE, 0, 4 /* PAGE_READWRITE, as the unit's own do */, 0, 0x100, name);
  if (!h) return 0;
  const volatile u32 *p = GetLastError() == 183 /* ERROR_ALREADY_EXISTS */ ? view_of(h, 4 /* FILE_MAP_READ */, 0, 0, 0) : 0;
  if (p && p[0] >= least) return p + 1;
  if (p) view_end((const void *)p);
  CloseHandle(h);
  return 0;
}
static int number(const volatile u32 *info)            /* of the car's own Android Auto; the last one, should it have been started again */
{
  static const char name[] = "ANDROIDAUTO";
  u32 room = info[-1] > 0x88 ? (info[-1] - 0x88) / 128 : 0, n = info[0x80 / 4];
  if (room > PROGRAMS) room = PROGRAMS;
  for (int i = (int)(n < room ? n : room) - 1; i >= 0; i--) {
    const volatile WORD *w = (const volatile WORD *)info + (0x88 + 128 * i) / 2;
    u32 k = 0;
    while (k < sizeof name && w[k] == (WORD)name[k]) k++;
    if (k == sizeof name) return i;
  }
  return -1;
}

/* ---- the display's mode ---- */
typedef struct { u32 room[256]; } __attribute__((aligned(64))) object;      /* of the unit's C++; what it needs is not known, 0x100 bytes were enough on a 3.0 */
static int display_mode(void)                          /* -1: it cannot be read */
{
  static object lib, o;
  static int known;                                    /* 1 it can, -1 it cannot */
  static void *(*begin)(void *);
  static void (*end)(void *);
  static int (*get)(void *);
  static wchar_t w[320];
  if (known < 0) return -1;
  if (!known) {
    known = -1;
    wsprintfW(w, L"%smode.try", g_data);
    if (ihu_file_exists(w)) { LOGE("[camera] the app ended the last time the display was asked for its mode: it is left alone"); return -1; }
    os_save("mode.try", "1", 1);
    HANDLE d = dll_load("NDeviceLib.dll");
    void *(*make)(void *) = d ? dll_function(d, "??0NDeviceLibInitializer@@QAA@XZ") : 0;
    void (*init)(void *) = d ? dll_function(d, "?Initialize@NDeviceLibInitializer@@QAAXXZ") : 0;
    begin = d ? dll_function(d, "??0NMonitorSystem@@QAA@XZ") : 0;
    end = d ? dll_function(d, "??1NMonitorSystem@@UAA@XZ") : 0;
    get = d ? dll_function(d, "?GetMonitorMode@NMonitorSystem@@QAAHXZ") : 0;
    if (make && init && begin && end && get) { make(&lib); init(&lib); known = 1; }
  }
  int m = -1;
  if (known > 0) { begin(&o); m = get(&o); end(&o); }
  if (w[0]) { DeleteFileW(w); w[0] = 0; LOG("[camera] the display's mode %s %d", known > 0 ? "is" : "cannot be read:", m); }
  return m;
}

static void covers(int on, const char *why)
{
  static int count;
  if (on) car_covered = ++count; else car_covered = 0;
  LOG("[camera] %s: %s", on ? "the car has something else on the screen" : "the screen is ours again", why);
}

static DWORD camera_thread(void *unused)
{
  const volatile u32 *info = 0, *call = 0;
  int id = -1, told = 0, home = -1, sure = 0, mode = -1, went = 0, over = 0, said = 0;      /* home: the mode without anything of the car's; sure: a whole time in reverse has shown it; went: it has left that; over: the car says that nothing covers;
                                                                                                    * said: 2 a word began it, 1 only the mode, but the last word was that something covers */
  u32 word = NO_WORD, before = NO_WORD, looked = 0, checked = GetTickCount() - 2000, since = 0, back = 0, turned = 0, heard = 0;
  (void)unused;
  HANDLE core = dll_load("coredll.dll");
  mapping = dll_function(core, "CreateFileMappingW"); view_of = dll_function(core, "MapViewOfFile"); view_end = dll_function(core, "UnmapViewOfFile");
  int can = mapping && view_of && view_end;
  for (;;) {
    u32 t = GetTickCount();
    int busy = player_state != PLAYER_IDLE;
    if (can && t - checked >= 2000) {
      checked = t;
      if (!info) info = shared(L"UI_FUNCDB_SHAREDINFO_MEMORY", 0x88);
      int now = info ? number(info) : -1;
      if (now != id || (now >= 0 && !call)) {
        wchar_t name[48];
        id = now; call = 0;
        wsprintfW(name, L"UI_FUNCDB_QUEUE_FUNCTION_%02d", id);
        if (id >= 0) call = shared(name, 0x18);
        if (call) { word = before = call[4] == SCREEN_CALL ? call[5] : NO_WORD; LOG("[camera] the car's words about the screen can be heard, program %d; the last one was %d", id, (int)word); }
      }
      if (!call && !told) { told = 1; LOG("[camera] the car's words about the screen cannot be heard yet: %s", !info ? "no list of programs" : id < 0 ? "Android Auto is not in it" : "it has no calls"); }
    }
    if (call) {                                        /* read twice the same: a call is written word by word over the one before it */
      u32 w = call[4] == SCREEN_CALL ? call[5] : NO_WORD;
      if (w == before && w != word) {
        word = w;
        if (w != NO_WORD) LOG("[camera] the car says %u about the screen", w);
        if (w <= 1) { over = went = 0; said = mode == home ? 2 : 1; back = 0; since = t; covers(1, "it says so"); }
        else if (w <= 4) { over = 1; heard = t; }
      }
      before = w;
    }
    if (busy && t - looked >= 100) {
      int m = display_mode();
      looked = t;
      if (m != mode) { LOG("[camera] the display's mode is %d, it was %d", m, mode); mode = m; turned = t; }
      if (home < 0) home = m;
      if (m != home && !went) { went = 1; back = 0; if (!car_covered) { over = over && !sure && t - heard < 10000; said = word <= 1; since = t; covers(1, "the display's mode"); } }
    }
    if (!busy) {                                       /* a word may have no end: nothing of it is left for the next film */
      if (car_covered) covers(0, "nothing plays");
      if (!sure) home = -1;
      mode = -1; went = over = 0;
    } else if (car_covered) {
      if (!sure && said < 2 && over && mode != home && t - turned >= 1000 && t - heard >= 1000) home = mode;      /* the camera was up when home was looked at: this is the mode without it */
      if (mode != home) back = 0; else if (!back) back = t | 1;
      const char *why = back && over && t - since >= 1000 ? "the car says so" : back && went && (int)(t - back) >= (said ? 30000 : 500) ? "the display is back in its mode" : 0;
      if (why) { if (over && went && said == 2) sure = 1; covers(0, why); went = over = 0; }
    }
    Sleep(busy && call ? 2 : 50);                      /* the next call can follow within milliseconds, and nothing keeps the one before it */
  }
  return 0;
}
void camera_start(void) { thread_start("camera", camera_thread, 0, 0, 251); }
