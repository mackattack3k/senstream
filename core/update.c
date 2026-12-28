/* update.c - see update.h */
#include "update.h"

#ifndef UPDATE_LIST
#define UPDATE_LIST ""                                 /* none: the check is off, as in a fork that has no list of its own */
#endif
#ifndef APP_ID
#define APP_ID ""
#endif

char update_version[16];
volatile int update_ready, update_wait;
static volatile int started, off;                      /* off: turned off in the settings, which also ends a check that is on its way */

static int part_of(const char *s) { int n = 0; while (s[n] >= '0' && s[n] <= '9') n++; return n && n < 9 ? str_int(s, -1) : -1; }      /* -1: no number, or none that fits */

int version_newer(const char *a, const char *b)
{
  for (int part = 0; part < 3; part++) {
    int x = part_of(a), y = part_of(b);
    if (x < 0 || y < 0) return 0;                      /* not a version: nothing is said */
    if (x != y) return x > y;
    while (*a >= '0' && *a <= '9') a++;
    while (*b >= '0' && *b <= '9') b++;
    if (*a == '.') a++;
    if (*b == '.') b++;
  }
  return 0;
}

static long id_number(const char *s)                  /* "0x000000E8" or "232"; -1: neither */
{
  long n = 0;
  int hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X'), any = 0;
  for (s += hex ? 2 : 0; *s; s++, any = 1) {
    int d = *s >= '0' && *s <= '9' ? *s - '0' : hex && (*s | 32) >= 'a' && (*s | 32) <= 'f' ? (*s | 32) - 'a' + 10 : -1;
    if (d < 0 || n > 0x7FFFFFF) return -1;
    n = n * (hex ? 16 : 10) + d;
  }
  return any ? n : -1;
}
int update_read(const char *t, u32 n, const char *id, char *version, int cap)
{
  jv it = { 0, 0 }, apps = json_key(json(t, n), "apps");
  char one[24], all[64];
  version[0] = 0;
  while (json_next(apps, &it)) {
    json_str(json_key(it, "id"), one, sizeof one);
    if (id_number(one) < 0 || id_number(one) != id_number(id)) continue;      /* the same number however it is written */
    json_str(json_key(it, "version"), all, sizeof all);
    int k = 0;
    while ((all[k] >= '0' && all[k] <= '9') || all[k] == '.') k++;
    if (!k || all[k] || k >= cap) return 0;            /* it goes into settings.txt: digits and dots only, and all of it */
    str_copy(version, cap, all);
    return 1;
  }
  return 0;
}

static void check(void *unused)
{
  static http *h;
  server s;
  u32 n = 0;
  int status = 0;
  char newest[16];
  (void)unused;
  while (update_wait && !off) os_sleep(1000);
  if (!h) h = http_new(&off);
  if (!h || !server_parse(&s, UPDATE_LIST)) return;
  u8 *t = off ? 0 : http_all(h, &s, "GET", "", "", 0, 64 * 1024, &n, &status);
  if (off) os_log("[update] turned off before the list was read");
  else if (!t) os_log("[update] the list cannot be read: %s", http_error(h));
  else if (!update_read((char *)t, n, APP_ID, newest, sizeof newest)) os_log("[update] the list has no app with the ID " APP_ID);
  else {
    int newer = version_newer(newest, APP_VERSION);
    os_log("[update] the list has %s, this is " APP_VERSION "%s", newest, newer ? ": newer" : "");
    if (newer) { os_lock(LOCK_UI); str_copy(update_version, sizeof update_version, newest); update_ready = 1; os_unlock(LOCK_UI); }
  }
  os_free(t);
  http_close(h);
  os_lock(LOCK_UI); if (off) started = 0; os_unlock(LOCK_UI);      /* turned on again, it is asked then */
}

void update_start(void)
{
  server s;
  off = !g_set.update_check;
  if (started || !g_set.update_check || !UPDATE_LIST[0] || !server_parse(&s, UPDATE_LIST)) return;
  started = 1;
  os_thread("update", check, 0);
}
