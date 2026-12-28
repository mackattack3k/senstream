/* update.h - is there a newer Senstream? Asked once a start, from the Homebrew list in app.conf (UpdateList).
 * The app checks that list however it was installed: Homebrew only offers updates from the list an app came from. */
#pragma once
#include "jelly.h"
#ifdef __cplusplus
extern "C" {
#endif

extern char update_version[16];                        /* the newer one, "" while there is none. Written once, before update_ready */
extern volatile int update_ready;
extern volatile int update_wait;                       /* set by the UI while something plays: the car lets the app register one address at a time */
void update_start(void);                               /* after settings_load, and when g_set.update_check changes. Once a start, and only while that is on */

int version_newer(const char *a, const char *b);       /* 1: a is newer than b, both like 1.2.3 */
int update_read(const char *json, u32 n, const char *id, char *version, int cap);      /* the version of the app with that ID in a list; 0: none */
#ifdef __cplusplus
}
#endif
