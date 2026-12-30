/* shell.cpp - the app's dealings with the unit's HMI: where on the screen it may draw, and when. Also what goes between the QML
 * and the rest: fingers.
 *
 * From aaayd's Homebrew and Android Auto+, where it runs in cars. The sequence follows sls13n's sensus-sdk.
 *
 * Built with ihu/toolchain.py and no Qt headers, so the object that receives Qt signals has its meta-object written out by hand
 * below (what moc would generate for a class with five slots). */
#include "view.h"

/* ---- meta-object of PlayerShell ------------------------------------------------ */

static const struct {
  QByteArrayData data[7];
  char chars[50];
} shell_strings = {
  { /* offset = where the text starts, counted from its own entry */
    { -1, 11, 0, 7 * 16 - 0 * 16 + 0 },      /* 0 "PlayerShell" */
    { -1, 6, 0, 7 * 16 - 1 * 16 + 12 },      /* 1 "onWill" */
    { -1, 0, 0, 7 * 16 - 2 * 16 + 19 },      /* 2 "" */
    { -1, 5, 0, 7 * 16 - 3 * 16 + 20 },      /* 3 "onDid" */
    { -1, 7, 0, 7 * 16 - 4 * 16 + 26 },      /* 4 "onFrame" */
    { -1, 7, 0, 7 * 16 - 5 * 16 + 34 },      /* 5 "onTouch" */
    { -1, 6, 0, 7 * 16 - 6 * 16 + 42 },      /* 6 "onDraw" */
  },
  "PlayerShell\0onWill\0\0onDid\0onFrame\0onTouch\0onDraw\0"
};

static const unsigned shell_data[] = {
  7,        /* revision */
  0,        /* class name */
  0, 0,     /* class info */
  5, 14,    /* methods: count, offset */
  0, 0,     /* properties */
  0, 0,     /* enums */
  0, 0,     /* constructors */
  0,        /* flags */
  0,        /* signal count */
  /* slots: name, argc, parameters, tag, flags (public slot) */
  1, 0, 39, 2, 0x0a,
  3, 0, 40, 2, 0x0a,
  4, 0, 41, 2, 0x0a,
  5, 0, 42, 2, 0x0a,
  6, 0, 43, 2, 0x0a,
  /* parameters: return type only (QMetaType::Void) */
  43, 43, 43, 43, 43,
  0
};

class PlayerShell;
static void shell_static_metacall(QObject *o, QMetaObject::Call c, int id, void **a);
static QMetaObject shell_meta = { { 0 /* QObject's, set at start */, &shell_strings, shell_data, shell_static_metacall, 0, 0 } };

/* ---- the collapsed tile ----------------------------------------------------------- */

/* What the home screen shows while the app's tile is collapsed, or another app is in it, is what the app itself
 * registers: a name and a picture (QIVIBuiltInSystemUI::registerAppDescriptions). The manifest's icons are for the
 * menu. The unit draws the last description over the open app too, so there it has to be empty. (As in sls13n's
 * sensus-capture, MIT licence, whose tile shows both on a car.)
 * The three strings are passed as addresses, and the function called destroys them. Each text has room for 63 bytes. */
typedef void (*register_fn)(void *ui, void *name, void *spoken, void *picture, int slider, unsigned, unsigned, unsigned, int);
static register_fn register_app;
static wchar_t tile_picture[320];

static void put_text(void *at, const wchar_t *s) { new (at) QString(QString::fromWCharArray((const ushort_t *)s, (int)ihu_wcslen(s))); }

static void describe(QIVIBuiltInSystemUI *ui, bool collapsed)
{
  void *text[3];
  if (!register_app) return;
  put_text(&text[0], collapsed ? L"Senstream" : L"");
  put_text(&text[1], L"");
  put_text(&text[2], collapsed ? tile_picture : L"");
  register_app(ui, &text[0], &text[1], &text[2], 0, 0, 0, 0, 0);
  LOG("[view] tile: %s", collapsed ? "name and picture given" : "cleared, the app is open");
}

/* ---- the car's buttons ------------------------------------------------------------ */

/* The unit's Qt gives the app that has the sound the buttons beside the knob as keys. (From aaayd's Plex app.) */
enum { BUTTON_NONE, BUTTON_TOGGLE, BUTTON_NEXT, BUTTON_PREV };
static int button(int qt_key)
{
  switch (qt_key) {
  case 0x01000080: case 0x01000085: case 0x01000086: return BUTTON_TOGGLE;      /* Qt::Key_MediaPlay, Pause, TogglePlayPause */
  case 0x01000083: return BUTTON_NEXT;
  case 0x01000082: return BUTTON_PREV;
  }
  return BUTTON_NONE;
}

/* ---- the handshake --------------------------------------------------------------- */

class PlayerShell : public QObject {
public:
  QQuickView *const view;

  PlayerShell(QQuickView *v, QIVIBuiltInSystemUI *ui)
    : QObject(0), view(v), sysui(ui), timer(0), ticks(0),
      changing(false), allowed(false), loaded(false),
      frames(0), blank(0), described(0), beat(0), free_y(0), told_keys(0), pressed(0), last()
  {
  }

  const QMetaObject *metaObject() const override { return &shell_meta; }
  void *qt_metacast(const char *wanted) override
  {
    return wanted && str_eq(wanted, "PlayerShell") ? this : QObject::qt_metacast(wanted);
  }
  int qt_metacall(QMetaObject::Call c, int id, void **a) override
  {
    id = QObject::qt_metacall(c, id, a);
    if (id < 0) return id;
    if (c == QMetaObject::InvokeMetaMethod) {
      if (id < 5) shell_static_metacall(this, c, id, a);
      id -= 5;
    }
    return id;
  }

  /* The unit wants to move the app, or a swipe to another pane has begun. It is told to go on, and the window stays: a pane whose
   * window goes away now is black for as long as the finger is down. What came of it is known in onDid. */
  void onWill()
  {
    LOG("[view] notifyWillSetWidgetState");
    changing = true;
    described = 0;                                     /* given anew after every change, as the unit may have shown another app */
    watch();
    sysui->reportWillSetWidgetStateCompleted(QIVIBuiltInSystemUI::PausingResultNoCapture);
  }

  /* the change is done: take the new place and report at once */
  void onDid()
  {
    LOG("[view] notifyDidSetWidgetState");
    changing = false;
    applyLayout();
    sysui->reportDidSetWidgetStateCompleted(QIVIBuiltInSystemUI::DrawingResultFirstDrawCompleted);
    watch();
  }

  /* asked for here and in onBeat: while a film runs or something moves, each frame asks for the next one, at the pace of the screen */
  void onFrame()
  {
    if (!frames++) LOG("[view] first frame drawn");
    if (allowed && (player_state == PLAYER_PLAYING || ui_moving())) view->quickWindow()->update();
  }

  /* finger(int kind, int x, int y) of main.qml: 0 down, 1 up, 2 moved. Most buttons act on down, the one for the full screen too: the
   * unit may make the change while the finger is still there. That is why the window has to stay through it (onWill, applyLayout). */
  void onTouch(void **a)
  {
    if (!a || !a[1] || !a[2] || !a[3]) return;
    if (*(int *)a[1] == 0 && *(int *)a[3] < free_y) LOG("[view] a touch at %d,%d, where a banner of the unit can be", *(int *)a[2], *(int *)a[3]);
    int what = ui_touch(*(int *)a[1], *(int *)a[2], *(int *)a[3], GetTickCount());
    if (what == UI_TOGGLE) player_toggle();
    if (what == UI_START) player_play(ui_queue, ui_count, ui_at, ui_from);
    if (what == UI_CLIP) player_clip();
    if (what == UI_SEEK) player_seek(ui_from);
    if (what == UI_NEXT) player_next();
    if (what == UI_STOP) player_stop();
    if (what == UI_FULL && sysui) { LOG("[view] full screen asked for"); sysui->requestFullScreenView(); }
    onBeat();
    view->quickWindow()->update();
  }

  /* everything sent to the window comes past here first */
  bool eventFilter(QObject *, QEvent *e) override
  {
    int type = e->type();
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease) return false;
    QKeyEvent *k = reinterpret_cast<QKeyEvent *>(e);
    int key = k->key(), what = button(key);
    if (told_keys < 60) { told_keys++; LOG("[view] key %x %s", key, type == QEvent::KeyPress ? "down" : "up"); }
    if (!what) return false;
    if (k->isAutoRepeat()) return true;
    /* at times only the end of a press is told */
    if (type == QEvent::KeyPress) { pressed = key; onButton(what); }
    else { if (pressed != key) onButton(what); pressed = 0; }
    return true;
  }

  /* the QML is there: show the window if the unit already gave the app its place */
  void start()
  {
    loaded = true;
    beat = startTimer(20, Qt::CoarseTimer);
    if (!sysui) {                                      /* no way to ask the unit: just show it */
      last.x = 10; last.y = 56; last.width = 748; last.height = 856; last.layoutState = 4;
      place();
      render(true);
      return;
    }
    applyLayout();
    watch();
  }

  /* The window covers the whole screen and stays there; the app moves inside it (qml/main.qml). */
  void applyLayout()
  {
    if (!sysui) return;
    SystemUI_LayoutInfo l = sysui->getWidgetAttribute();
    int now = l.layoutState == 2 ? 1 : 2;
    if (described != now) { described = now; describe(sysui, now == 1); }
    if (changing && l.layoutState != 3 && l.layoutState != 4) return;      /* on its way out: as it is until onDid */
    if (l.x != last.x || l.y != last.y || l.width != last.width || l.height != last.height || l.secondaryY != last.secondaryY || l.layoutState != last.layoutState) {
      last = l;
      LOG("[view] layout x=%d y=%d w=%d h=%d free from %d,%d state=%u", l.x, l.y, l.width, l.height, l.secondaryX, l.secondaryY, l.layoutState);
      if (l.width > 0 && l.height > 0) place();
    }
    render(l.layoutState == 3 || l.layoutState == 4);    /* on the home screen, full screen */
  }

protected:
  /* right after a change the unit may not have settled the place yet: ask again for six seconds */
  void timerEvent(QTimerEvent *e) override
  {
    if (e->timerId() == beat) { onBeat(); return; }
    applyLayout();                                       /* full screen is only asked for by the user: onTouch */
    /* two seconds on the screen without a frame: taking the window away and bringing it back gets Qt to draw */
    if (allowed && !frames && ++blank % 8 == 0) {
      LOG("[view] no frame drawn yet: the window is shown again");
      view->window()->hide();
      view->window()->show();
      view->window()->requestActivate();
      if (blank < 40) ticks = 24;
    }
    if (--ticks <= 0 && timer) { killTimer(timer); timer = 0; LOG("[view] settled: state %u, %u frames drawn", last.layoutState, frames); }
  }

private:
  void onButton(int what)
  {
    ui_player p;
    player_tell(&p);
    if (p.show == SHOW_NOTHING || player_stopping()) return;                  /* nothing is open: a button does not bring back what was stopped */
    if (what == BUTTON_TOGGLE) player_toggle();
    if (what == BUTTON_NEXT) player_next();
    if (what == BUTTON_PREV) player_prev();
  }

  void put(const char *name, const int v)
  {
    if (QObject *page = reinterpret_cast<QObject *>(view->rootObject())) page->setProperty(name, QVariant(v));
  }

  /* in the small place a banner of the unit can cover the upper part; there is a button for the full screen, which is the user's to ask for */
  void place()
  {
    int top = last.layoutState == 3 && last.secondaryY > last.y && last.secondaryY < last.y + last.height - 100 ? last.secondaryY : last.y;
    put("safeX", last.x); put("safeY", last.y); put("safeWidth", last.width); put("safeHeight", last.height);
    free_y = top;
    ui_place(last.x, last.y, last.width, last.height, top, last.layoutState == 3);
    view->quickWindow()->update();
  }

  /* fifty times a second */
  void onBeat()
  {
    health();
    player_beat();
    permit_beat();
    static ui_player p;
    player_tell(&p);
    ui_playing(&p);
    if (allowed && (ui_moving() || video_due(player_ms()))) view->quickWindow()->update();
  }

  /* once a minute how the app is doing, and at once when the window's thread has stood still */
  void health()
  {
    static u32 beat_at, told, longest, frames_then;
    static void (*memory)(DWORD *);
    static bool looked;
    u32 t = GetTickCount(), gap = beat_at ? t - beat_at : 0;
    beat_at = t;
    if (gap > longest) longest = gap;
    if (gap > 500) LOGE("[view] the window stood still for %u ms", gap);
    if (!looked) { looked = true; *(void **)&memory = dll_function(dll_load("coredll.dll"), "GlobalMemoryStatus"); told = t; }
    else if (t - told < 60000) return;
    DWORD m[8] = { sizeof m };                           /* size, load, memory, free, page file, free, address space, free */
    if (memory) memory(m);
    LOG("[health] memory %u%% used, %u of %u MB free, address space %u of %u MB free; %u frames in %u s, longest wait of the window %u ms; %s, player state %d, car moving %d",
        m[1], m[3] >> 20, m[2] >> 20, m[7] >> 20, m[6] >> 20, frames - frames_then, (t - told) / 1000, longest, allowed ? "shown" : "hidden", player_state, car_moving);
    told = t; longest = 0; frames_then = frames;
  }

  void watch()
  {
    ticks = 24;
    if (!timer) timer = startTimer(250, Qt::CoarseTimer);
  }

  void render(bool on)
  {
    if (on == allowed || (on && !loaded)) return;
    allowed = on;
    LOG("[view] window %s", on ? "shown" : "hidden");
    if (!on) {
      player_hidden();
      view->window()->hide();
      return;
    }
    view->window()->show();
    view->window()->requestActivate();
  }

  QIVIBuiltInSystemUI *sysui;
  int timer, ticks;
  bool changing, allowed, loaded;
  unsigned frames, blank;
  int described, beat;                                 /* described: what the tile was given last. 0 nothing yet, 1 name and picture, 2 cleared */
  int free_y;                                          /* see place() */
  int told_keys, pressed;                              /* pressed: the key whose press was told */
  SystemUI_LayoutInfo last;
};

/* on Qt's drawing thread: touches nothing of the object */
static void draw()
{
  static bool told;
  int w = 0, h = 0, fresh = 0;
  const u8 *uv = 0, *y = video_take(player_ms(), &uv, &w, &h, &fresh);
  draw_all(y, uv, w, h, fresh, GetTickCount());
  if (draw_broken && !told) { told = true; LOGE("[view] OpenGL: a shader or a setting is refused, nothing can be drawn"); }
}

static void shell_static_metacall(QObject *o, QMetaObject::Call c, int id, void **a)
{
  PlayerShell *s = static_cast<PlayerShell *>(o);
  if (c != QMetaObject::InvokeMetaMethod) return;
  if (id == 0) s->onWill();
  else if (id == 1) s->onDid();
  else if (id == 2) s->onFrame();
  else if (id == 3) s->onTouch(a);
  else if (id == 4) draw();
}

static bool link_signal(QObject *sender, const char *signal, QObject *receiver, const char *slot, const char *what, Qt::ConnectionType how = Qt::AutoConnection)
{
  /* "2" and "1" are what Qt's SIGNAL() and SLOT() macros put in front */
  QMetaObject::Connection c = QObject::connect(sender, signal, receiver, slot, how);
  LOG("[view] connect %s: %s", what, c.d_ptr ? "ok" : "FAILED");
  return c.d_ptr != 0;
}

/* ---- IVIExtension.dll, loaded while running ------------------------------------------ */

struct LateImport { void **slot; const char *name; };
extern "C" LateImport late_IVIExtension[];                /* made by ihu/toolchain.py from qt.imports */

static bool load_ivi()
{
  HANDLE m = LoadLibraryW(L"IVIExtension.dll");
  if (!m) { LOG("[view] IVIExtension.dll cannot be loaded, error %u", GetLastError()); return false; }
  for (LateImport *f = late_IVIExtension; f->slot; f++) {
    wchar_t w[200];
    int i = 0;
    for (; f->name[i] && i < 199; i++) w[i] = (wchar_t)f->name[i];
    w[i] = 0;
    *f->slot = GetProcAddressW(m, w);
    if (!*f->slot) { LOG("[view] IVIExtension.dll has no %S", w); return false; }
  }
  register_app = (register_fn)GetProcAddressW(m, L"?registerAppDescriptions@QIVIBuiltInSystemUI@@QAAXVQString@@00W4SliderType@1@III_N@Z");
  if (!register_app) LOG("[view] IVIExtension.dll cannot register a name for the tile");
  wsprintfW(tile_picture, L"%sapp\\tile_icon.png", g_base);
  LOG("[view] IVIExtension.dll loaded");
  return true;
}

/* ---- setting it up ------------------------------------------------------------------- */

PlayerShell *shell_start(QQuickView *view)
{
  QIVIBuiltInSystemUI *sysui = load_ivi() ? new (ihu_alloc(1024)) QIVIBuiltInSystemUI() : 0;
  shell_meta.d.superdata = qobject_meta_import;
  PlayerShell *shell = new (ihu_alloc(sizeof(PlayerShell) + 64)) PlayerShell(view, sysui);
  view->object()->installEventFilter(shell);
  link_signal(view->object(), "2frameSwapped()", shell, "1onFrame()", "frameSwapped");
  link_signal(view->object(), "2afterRendering()", shell, "1onDraw()", "afterRendering", Qt::DirectConnection);
  if (sysui) {
    link_signal(sysui->object(), "2notifyWillSetWidgetState()", shell, "1onWill()", "notifyWillSetWidgetState");
    link_signal(sysui->object(), "2notifyDidSetWidgetState()", shell, "1onDid()", "notifyDidSetWidgetState");
    SystemUI_StartUpInfo st = sysui->requestGetStartUpInformation();
    LOG("[view] start-up info: resume=%u category=%u audio=%u", st.isResume, st.appCategory, st.audioPriority);
    sysui->requestSwitchImageOperationOnTile(true);
  }
  return shell;
}

void shell_qml_loaded(PlayerShell *shell)
{
  QObject *root = reinterpret_cast<QObject *>(shell->view->rootObject());
  if (root) link_signal(root, "2finger(int,int,int)", shell, "1onTouch()", "finger");
  else LOG("[view] the QML did not load");
  shell->start();
}
