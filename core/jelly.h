/* jelly.h - the settings, the login, and what the Jellyfin server knows */
#pragma once
#include "http.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- settings, kept in data\settings.txt ---- */
typedef struct {
  char address[160], token[80], user[40], name[48], device[40];
  int check;                                           /* only a server whose certificate is valid */
  int quality;                                         /* 0 low, 1 normal, 2 high, or QUALITY_AUTO */
  int sound_lang, sub_lang;                            /* in LANGS; 0: as the film has it, or no subtitles */
  int autoplay;                                        /* the next episode by itself */
  int delay;                                           /* ms that the pictures are held back, for speakers that lag */
  int drive_video;                                     /* 1: films also while driving. Dangerous; not kept, so off at every start */
  int update_check;                                    /* 1: look for a newer version, and say so */
  char skip_update[16];                                /* the newer version that "Skip this version" was pressed for */
  int display;                                         /* 1: what plays is told to the driver display */
  int backing;                                         /* what is paused while the car has the reversing camera on the screen: BACKING_... */
} settings;
enum { BACKING_NONE, BACKING_VIDEO, BACKING_ALL };
#define QUALITY_AUTO 3                                 /* shown first, but stored last: 0 to 2 are in settings files already */
extern settings g_set;
/* the other people signed in on this unit; g_set has the one using it now */
typedef struct { char address[160], token[80], user[40], name[48], device[40]; int check; } login;
#define OTHERS 3
extern login g_others[OTHERS];
extern int g_other_count;
void settings_load(void);
void settings_save(void);
void settings_tell(void);                              /* into the log, without server, user and token */
typedef struct { const char *name, *code, *other; } language;
#define LANG_COUNT 10
extern const language LANGS[LANG_COUNT];

/* ---- what there is to see and hear ---- */
enum { T_MOVIE, T_SERIES, T_SEASON, T_EPISODE, T_ALBUM, T_ARTIST, T_SONG, T_FOLDER, T_PLAYLIST, T_OTHER };
typedef struct {
  char id[36], art[36], tag[36], wide[36];             /* art: whose picture it is, "" for none. wide: the tag of a film's wide one */
  char series[36];
  char name[100], sub[72];
  int type, playable, played, number, season;
  u32 length, at;                                      /* ms; at: how far it has been seen */
  int pick_sound, pick_subs;                           /* 0: as the settings say. Else the stream's Index + 1; pick_subs -1: none */
  char of[100];                                        /* a song's album, an episode's series */
  int lower;                                           /* 1: Automatic has gone down a step for it */
  u32 dry;                                             /* the player's: the tick when it last ran dry, 0: not yet */
} item;
enum { SHAPE_TALL, SHAPE_SQUARE, SHAPE_WIDE, SHAPE_LIST };
typedef struct {
  char title[64], parent[36];
  int shape, count, total, cap;
  item *items;
  float x, v;                                          /* how far it has been pushed aside */
} row;
#define ROWS 16
enum { FILL_HOME, FILL_GRID, FILL_SERIES, FILL_ALBUM, FILL_MOVIE, FILL_SEARCH };      /* FILL_SEARCH: for about.name */
typedef struct page {
  int kind, fill, busy, loaded, dropped;               /* busy: the worker has it. Its rows are the worker's then, but for a grid that only grows */
  item about;                                          /* what the page is of */
  char text[900], error[200];
  int rows;
  row r[ROWS];
  float y, v;
  int more;                                            /* a grid: the next part is wanted */
  struct { int index; char name[48]; } sounds[8], subs[8];      /* a film's: what it can be played with */
  int sound_count, sub_count, sound_at, sub_at;        /* at: the one picked; sub_at -1: none */
} page;
void page_free(page *p);

/* ---- the login ---- */
enum { LOGIN_NONE, LOGIN_WORKING, LOGIN_CODE, LOGIN_IN, LOGIN_FAILED, LOGIN_NO_CODES };
extern volatile int login_state;
extern char login_code[12], login_text[200], login_server[64];

void jelly_start(void);                                /* the worker */
/* all of these come back at once; the worker does it */
void jelly_fill(page *p);
void jelly_connect(void);                              /* reaches the server at g_set.address and asks for a Quick Connect code */
void jelly_password(const char *name, const char *password);
void jelly_logout(void);                               /* then the next one who is signed in, if there is one */
extern volatile int login_switching;                   /* 1 from jelly_switch until it is done */
void jelly_switch(int other);                          /* g_others[other] uses it now, and the one before goes to their place */
void jelly_add(void);                                  /* the one using it goes to g_others, and a new one can sign in */
void jelly_cancel(void);
enum { REPORT_START, REPORT_PROGRESS, REPORT_STOP };
int jelly_who(void);                                   /* the login used now, as a number that changes with every change of login */
void jelly_report(int what, const item *i, const char *session, u32 at, int paused, int who);      /* who: jelly_who when it began to play. Sent only with that login */
void jelly_played(const item *i);                     /* tells the server i->played */

/* for threads of their own, with a connection of their own */
int jelly_server(server *s);
int jelly_login(server *s, char *auth, int cap);       /* the server and the header line that says who we are, of one login also while it switches. 0: no server */
/* where to stream it from; 0: it cannot be found out, http_error says why */
int jelly_stream(http *h, const item *i, u32 from, const char *session, char *path, int cap);
int jelly_next(http *h, const item *after, item *next);      /* the episode after this one; 0: there is none */
#ifdef __cplusplus
}
#endif
