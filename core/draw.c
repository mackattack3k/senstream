/* draw.c - see draw.h. The picture's part is from Android Auto+ (aaayd), src/screen.c.
 *
 * It runs inside Qt's afterRendering signal and leaves every setting as it was. No OpenGL function that takes a float is called: the
 * unit's libraries want those in other registers than this compiler puts them. */
#include "draw.h"
#include "browse.h"
#include "art.h"

enum {
  TRIANGLES = 4, TRIANGLE_STRIP = 5, UNSIGNED_BYTE = 0x1401, FLOAT = 0x1406, RGB = 0x1907, LUMINANCE = 0x1909, LUMINANCE_ALPHA = 0x190A, TEXTURE_2D = 0x0DE1, LINEAR = 0x2601,
  CLAMP = 0x812F, MAG = 0x2800, MIN = 0x2801, WRAP_S = 0x2802, WRAP_T = 0x2803, BLEND = 0x0BE2, DEPTH = 0x0B71, SCISSOR = 0x0C11, CULL = 0x0B44,
  STENCIL = 0x0B90, PROGRAM = 0x8B8D, ARRAY_BUFFER = 0x8892, ARRAY_BINDING = 0x8894, TEXTURE0 = 0x84C0, ACTIVE = 0x84E0, TEX_BINDING = 0x8069,
  ATTRIB_ENABLED = 0x8622, FRAGMENT = 0x8B30, VERTEX = 0x8B31, COMPILED = 0x8B81, LINKED = 0x8B82, ALIGNMENT = 0x0CF5, ONE = 1, ONE_MINUS_ALPHA = 0x0303,
  DST_RGB = 0x80C8, SRC_RGB = 0x80C9, DST_A = 0x80CA, SRC_A = 0x80CB
};
#define GL(X) \
  X(unsigned, CreateShader, (unsigned)) X(void, ShaderSource, (unsigned, int, const char *const *, const int *)) X(void, CompileShader, (unsigned)) \
  X(void, GetShaderiv, (unsigned, unsigned, int *)) X(unsigned, CreateProgram, (void)) X(void, AttachShader, (unsigned, unsigned)) \
  X(void, BindAttribLocation, (unsigned, unsigned, const char *)) X(void, LinkProgram, (unsigned)) X(void, GetProgramiv, (unsigned, unsigned, int *)) \
  X(void, UseProgram, (unsigned)) X(int, GetUniformLocation, (unsigned, const char *)) X(void, Uniform1i, (int, int)) \
  X(void, GenTextures, (int, unsigned *)) X(void, BindTexture, (unsigned, unsigned)) X(void, ActiveTexture, (unsigned)) \
  X(void, TexParameteri, (unsigned, unsigned, int)) X(void, PixelStorei, (unsigned, int)) \
  X(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *)) \
  X(void, TexSubImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *)) \
  X(void, GetIntegerv, (unsigned, int *)) X(unsigned char, IsEnabled, (unsigned)) X(void, BlendFuncSeparate, (unsigned, unsigned, unsigned, unsigned)) \
  X(void, Enable, (unsigned)) X(void, Disable, (unsigned)) X(void, BindBuffer, (unsigned, unsigned)) X(void, GetVertexAttribiv, (unsigned, unsigned, int *)) \
  X(void, EnableVertexAttribArray, (unsigned)) X(void, DisableVertexAttribArray, (unsigned)) \
  X(void, VertexAttribPointer, (unsigned, int, unsigned, unsigned char, int, const void *)) X(void, DrawArrays, (unsigned, int, int)) X(unsigned, GetError, (void))
#define X(ret, name, args) static ret (*gl##name) args;
GL(X)
#undef X
volatile int draw_broken = 1;

int draw_load(void *(*find)(const char *name))
{
#define X(ret, name, args) if (!(gl##name = (ret (*) args)find("gl" #name))) return 0;
  GL(X)
#undef X
  draw_broken = 0;
  return 1;
}

/* ---- the two programs ---- */
#define PRECISE "#ifdef GL_ES\nprecision highp float;\n#endif\n"
#define PLACE "gl_Position = vec4(p.x / 384.0 - 1.0, 1.0 - p.y / 512.0, 0.0, 1.0);"
static const char picture_vertex[] = PRECISE "attribute vec4 p; varying vec2 v; void main() { v = p.zw; " PLACE " }";
static const char picture_fragment[] =                 /* BT.601, 16 to 235 */
  PRECISE "uniform sampler2D y; uniform sampler2D c; varying vec2 v;"
  "void main() { float l = (texture2D(y, v).r - 0.0627) * 1.1644; vec2 d = texture2D(c, v).ra - 0.502;"
  " gl_FragColor = vec4(l + 1.596 * d.y, l - 0.3918 * d.x - 0.813 * d.y, l + 2.0172 * d.x, 1.0); }";
/* everything else. z: half the width, half the height, the radius of the corners, and what it is: 0 a box, 1 a letter, 2 a poster. One unit of the edge is soft */
static const char shape_vertex[] = PRECISE "attribute vec4 p; attribute vec4 c; attribute vec4 z; attribute vec2 t; varying vec2 at; varying vec2 uv; varying vec4 colour; varying vec4 size;"
  "void main() { at = p.zw; uv = t; colour = c; size = z; " PLACE " }";
static const char shape_fragment[] = PRECISE "uniform sampler2D s; varying vec2 at; varying vec2 uv; varying vec4 colour; varying vec4 size;"
  "void main() { vec4 x = texture2D(s, uv); vec2 q = abs(at) - size.xy + size.z;"
  " float d = clamp(0.5 - length(max(q, 0.0)) - min(max(q.x, q.y), 0.0) + size.z, 0.0, 1.0);"
  " gl_FragColor = size.w < 0.5 ? colour * d : size.w < 1.5 ? colour * x.r : vec4(x.rgb, 1.0) * colour.a * d; }";

static unsigned program[2], texture[2], letters, posters[ART_SLOTS];
static int ready, tex_w, tex_h, sheet_w, sheet_h;
static const u8 *sheet;

static unsigned shader(unsigned kind, const char *text)
{
  int ok = 0;
  unsigned s = glCreateShader(kind);
  glShaderSource(s, 1, &text, 0);
  glCompileShader(s);
  glGetShaderiv(s, COMPILED, &ok);
  return ok ? s : 0;
}
static int set_up(void)
{
  for (int i = 0; i < 2; i++) {
    int ok = 0;
    unsigned v = shader(VERTEX, i ? shape_vertex : picture_vertex), f = shader(FRAGMENT, i ? shape_fragment : picture_fragment);
    if (!v || !f) return 0;
    program[i] = glCreateProgram();
    glAttachShader(program[i], v);
    glAttachShader(program[i], f);
    glBindAttribLocation(program[i], 0, "p");
    if (i) { glBindAttribLocation(program[i], 1, "c"); glBindAttribLocation(program[i], 2, "z"); glBindAttribLocation(program[i], 3, "t"); }
    glLinkProgram(program[i]);
    glGetProgramiv(program[i], LINKED, &ok);
    if (!ok) return 0;
  }
  glUseProgram(program[0]);
  glUniform1i(glGetUniformLocation(program[0], "y"), 0);
  glUniform1i(glGetUniformLocation(program[0], "c"), 1);
  glUseProgram(program[1]);
  glUniform1i(glGetUniformLocation(program[1], "s"), 0);
  glGenTextures(2, texture); glGenTextures(1, &letters); glGenTextures(ART_SLOTS, posters);
  for (int i = 0; i < 3 + ART_SLOTS; i++) {
    glBindTexture(TEXTURE_2D, i < 2 ? texture[i] : i == 2 ? letters : posters[i - 3]);
    glTexParameteri(TEXTURE_2D, MIN, LINEAR); glTexParameteri(TEXTURE_2D, MAG, LINEAR);
    glTexParameteri(TEXTURE_2D, WRAP_S, CLAMP); glTexParameteri(TEXTURE_2D, WRAP_T, CLAMP);
  }
  if (sheet) {
    glPixelStorei(ALIGNMENT, 1);
    glBindTexture(TEXTURE_2D, letters);
    glTexImage2D(TEXTURE_2D, 0, LUMINANCE, sheet_w, sheet_h, 0, LUMINANCE, UNSIGNED_BYTE, sheet);
  }
  return 1;
}

/* ---- what a frame is made of ---- */
typedef struct { float x, y, dx, dy; u8 c[4]; float z[4], u, v; } corner;
#define CORNERS (6 * 2600)
static corner points[CORNERS];
static int count;
static struct { int art, from; } runs[200];            /* stretches of corners with the same poster; -1: none, the letters */
static int run_count;
static rect limit;

rect d_clip(rect r) { rect old = limit; limit = r; return old; }

static void quad(float x, float y, float w, float h, float round, int kind, const float *uv, u32 rgb, float alpha)
{
  static const u8 TURN[6] = { 0, 1, 2, 2, 1, 3 };
  float l = x, t = y, r = x + w, b = y + h, cx = x + w / 2, cy = y + h / 2;
  if (l < limit.x) l = limit.x;
  if (t < limit.y) t = limit.y;
  if (r > limit.x + limit.w) r = limit.x + limit.w;
  if (b > limit.y + limit.h) b = limit.y + limit.h;
  if (r <= l || b <= t || alpha <= 0 || count + 6 > CORNERS) return;
  if (alpha > 1) alpha = 1;
  corner k[4];
  for (int i = 0; i < 4; i++) {
    corner *c = &k[i];
    c->x = i & 1 ? r : l; c->y = i & 2 ? b : t;
    c->dx = c->x - cx; c->dy = c->y - cy;
    for (int j = 0; j < 3; j++) c->c[j] = (u8)((float)(rgb >> (16 - 8 * j) & 255) * alpha);
    c->c[3] = (u8)(255 * alpha);
    c->z[0] = w / 2; c->z[1] = h / 2; c->z[2] = round; c->z[3] = (float)kind;
    c->u = uv ? uv[0] + (c->x - x) / w * (uv[2] - uv[0]) : 0;
    c->v = uv ? uv[1] + (c->y - y) / h * (uv[3] - uv[1]) : 0;
  }
  for (int i = 0; i < 6; i++) points[count++] = k[TURN[i]];
}
static void run(int art)
{
  if (runs[run_count - 1].art == art) return;
  if (run_count == (int)(sizeof runs / sizeof *runs)) return;
  runs[run_count].art = art; runs[run_count++].from = count;
}

void d_box(float x, float y, float w, float h, float round, u32 rgb, float alpha) { quad(x, y, w, h, round, 0, 0, rgb, alpha); }
void d_triangle(float x, float y, float s, u32 rgb, float alpha)
{
  float a = s < 0 ? -s : s;
  if (count + 3 > CORNERS || alpha <= 0 || y - a < limit.y || y + a > limit.y + limit.h) return;
  for (int i = 0; i < 3; i++) {
    corner k = { x + (i == 1 ? 0.9f : -0.75f) * s, y + (float)(i - 1) * a, 0, 0, { 0 }, { 99, 99, 0, 0 }, 0, 0 };
    for (int j = 0; j < 3; j++) k.c[j] = (u8)((float)(rgb >> (16 - 8 * j) & 255) * alpha);
    k.c[3] = (u8)(255 * alpha);
    points[count++] = k;
  }
}
void d_back(float x, float y, float s, float thick, u32 rgb, float alpha)
{
  static const u8 TURN[6] = { 0, 1, 2, 2, 1, 3 };
  float k = 0.7071f, l = s * k + thick / 2, t = thick / 2;      /* two boxes with round ends, turned 45 degrees: half as long, half as thick */
  if (count + 12 > CORNERS || alpha <= 0 || y - s - t < limit.y || y + s + t > limit.y + limit.h) return;
  for (int i = 0; i < 12; i++) {
    int n = TURN[i % 6];
    float up = i < 6 ? -1 : 1, dx = n & 1 ? l : -l, dy = n & 2 ? t : -t;
    corner c = { x + s / 2 + (dx - up * dy) * k, y + up * s / 2 + (up * dx + dy) * k, dx, dy, { 0 }, { l, t, t, 0 }, 0, 0 };
    for (int j = 0; j < 3; j++) c.c[j] = (u8)((float)(rgb >> (16 - 8 * j) & 255) * alpha);
    c.c[3] = (u8)(255 * alpha);
    points[count++] = c;
  }
}
void d_art(int slot, float aspect, float x, float y, float w, float h, float round, float alpha)
{
  float all[4] = { 0, 0, 1, 1 }, want = w / h;
  if (aspect > want) { all[0] = (1 - want / aspect) / 2; all[2] = 1 - all[0]; } else { all[1] = (1 - aspect / want) / 2; all[3] = 1 - all[1]; }
  int before = count;
  if (run_count == (int)(sizeof runs / sizeof *runs)) return;
  run(slot);
  quad(x, y, w, h, round, 2, all, 0, alpha);
  if (count == before) run_count--;                    /* it is out of sight */
  run(-1);
}

/* ---- letters ---- */
typedef struct { u16 code, size, x, y, w, h; short left, top; u16 advance; } glyph;
typedef char glyph_check[sizeof(glyph) == 18 ? 1 : -1];
static const glyph *glyphs;
static int glyph_count, first_of[5];
static const float HIGH[4] = { 20, 26, 40, 96 };

int draw_font(const u8 *f, u32 n)
{
  u16 head[4];
  if (!f || n < 12 || f[0] != 'F' || f[3] != '1') return 0;
  memcpy(head, f + 4, 8);
  if (n != 12 + (u32)head[2] * 18 + (u32)head[0] * head[1]) return 0;
  glyphs = (const glyph *)(const void *)(f + 12); glyph_count = head[2];
  sheet = f + 12 + (u32)head[2] * 18; sheet_w = head[0]; sheet_h = head[1];
  for (int i = glyph_count - 1; i >= 0; i--) first_of[glyphs[i].size] = i;
  first_of[4] = glyph_count;
  return 1;
}
static const glyph *find_glyph(int size, u32 code)
{
  int a = first_of[size], b = first_of[size + 1];
  while (a < b) { int m = (a + b) / 2; if (glyphs[m].code < code) a = m + 1; else b = m; }
  return a < first_of[size + 1] && glyphs[a].code == code ? &glyphs[a] : 0;
}
static const glyph *next_glyph(int size, const char **s)
{
  const u8 *p = (const u8 *)*s;
  u32 c = *p++;
  int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (more) c &= 0x3Fu >> more;
  while (more-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
  *s = (const char *)p;
  const glyph *g = find_glyph(size, c);
  return g ? g : find_glyph(size, '?');
}
static float wide(int size, const char *s, const char *end)
{
  float w = 0;
  while (glyphs && *s && (!end || s < end)) { const glyph *g = next_glyph(size, &s); if (g) w += (float)g->advance / 16; }
  return w;
}
float d_width(int size, const char *s) { return wide(size, s, 0); }

static float letters_of(int size, float x, float y, const char *s, const char *end, u32 rgb, float alpha)
{
  float at = x;
  while (glyphs && *s && (!end || s < end)) {
    const glyph *g = next_glyph(size, &s);
    if (!g) continue;
    if (g->w && g->h) {
      float uv[4] = { (float)g->x / (float)sheet_w, (float)g->y / (float)sheet_h, (float)(g->x + g->w) / (float)sheet_w, (float)(g->y + g->h) / (float)sheet_h };
      quad((float)(int)(at + 0.5f) + (float)g->left, (float)(int)y - HIGH[size] + (float)g->top, (float)g->w, (float)g->h, 0, 1, uv, rgb, alpha);
    }
    at += (float)g->advance / 16;
  }
  return at - x;
}
float d_text(int size, float x, float y, const char *s, float most, u32 rgb, float alpha)
{
  float w = d_width(size, s), dots = 0;
  const char *e = s;
  if (w <= most) return letters_of(size, x, y, s, 0, rgb, alpha);
  dots = d_width(size, "\xE2\x80\xA6");
  for (float at = 0; *e; ) { const char *n = e; const glyph *g = next_glyph(size, &n); at += g ? (float)g->advance / 16 : 0; if (at + dots > most) break; e = n; }
  while (e > s && e[-1] == ' ') e--;
  w = letters_of(size, x, y, s, e, rgb, alpha);
  return w + letters_of(size, x + w, y, "\xE2\x80\xA6", 0, rgb, alpha);
}
int d_lines(int size, float x, float y, const char *s, float most, float step, int lines, u32 rgb, float alpha, int draw)
{
  int n = 0;
  while (*s == ' ') s++;
  while (*s && n < lines) {
    const char *e = s, *good = 0;
    float at = 0;
    while (*e) {
      const char *k = e;
      if (*e == ' ') good = e;
      const glyph *g = next_glyph(size, &k);
      at += g ? (float)g->advance / 16 : 0;
      if (at > most && *e != ' ') break;
      e = k;
    }
    if (!*e) good = e;
    if (!good || good == s) good = e > s ? e : e + 1;  /* a word wider than the line */
    if (draw) { if (n == lines - 1 && *good) d_text(size, x, y + (float)n * step, s, most, rgb, alpha); else letters_of(size, x, y + (float)n * step, s, good, rgb, alpha); }
    n++;
    for (s = good; *s == ' '; ) s++;
  }
  return n;
}

/* ---- all of it ---- */
void draw_all(const u8 *luma, const u8 *uv, int w, int h, int fresh, u32 ticks)
{
  static const unsigned unwanted[] = { SCISSOR, STENCIL, DEPTH, CULL };
  int prog, buffer, unit, bound, bound1, align, attrib[4], mix[4];
  rect film;
  float zoomed;
  unsigned char blend;
  int were_on = 0;                                     /* a bit for each of unwanted */
  if (draw_broken) return;
  count = 0; run_count = 1; runs[0].art = -1; runs[0].from = 0;
  if (!ui_frame(ticks, &film, &zoomed)) return;        /* puts everything down that is to be seen */

  /* what Qt had set is noted here and set again at the end */
  glGetIntegerv(PROGRAM, &prog);
  glGetIntegerv(ARRAY_BINDING, &buffer);
  glGetIntegerv(ACTIVE, &unit);
  glGetIntegerv(ALIGNMENT, &align);
  glActiveTexture(TEXTURE0 + 1); glGetIntegerv(TEX_BINDING, &bound1);
  glActiveTexture(TEXTURE0); glGetIntegerv(TEX_BINDING, &bound);
  for (int i = 0; i < 4; i++) glGetVertexAttribiv((unsigned)i, ATTRIB_ENABLED, &attrib[i]);
  glGetIntegerv(SRC_RGB, &mix[0]); glGetIntegerv(DST_RGB, &mix[1]); glGetIntegerv(SRC_A, &mix[2]); glGetIntegerv(DST_A, &mix[3]);
  for (int k = 0; k < 4; k++) {
    if (!glIsEnabled(unwanted[k])) continue;
    were_on |= 1 << k;
    glDisable(unwanted[k]);
  }
  if ((blend = glIsEnabled(BLEND))) glDisable(BLEND);

  if (!ready) { while (glGetError()) {} ready = set_up(); if (!ready || glGetError()) draw_broken = 1; }
  if (!draw_broken) {
    glBindBuffer(ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(0);
    if (luma && film.w > 0) {                                       /* as large as it fits, in the middle; zoomed it is larger, and what is too much of it is cut off */
      float kx = film.w / (float)w, ky = film.h / (float)h, k = kx < ky ? kx + (ky - kx) * zoomed : ky + (kx - ky) * zoomed;
      float fw = k * (float)w, fh = k * (float)h, u = 0, v = 0;
      if (fw > film.w) { u = (1 - film.w / fw) / 2; fw = film.w; }
      if (fh > film.h) { v = (1 - film.h / fh) / 2; fh = film.h; }
      float l = film.x + (film.w - fw) / 2, t = film.y + (film.h - fh) / 2;
      float at[16] = { l, t, u, v, l + fw, t, 1 - u, v, l, t + fh, u, 1 - v, l + fw, t + fh, 1 - u, 1 - v };
      int news = w != tex_w || h != tex_h;
      glUseProgram(program[0]);
      glPixelStorei(ALIGNMENT, 1);
      glActiveTexture(TEXTURE0 + 1);
      glBindTexture(TEXTURE_2D, texture[1]);
      if (news) glTexImage2D(TEXTURE_2D, 0, LUMINANCE_ALPHA, w / 2, h / 2, 0, LUMINANCE_ALPHA, UNSIGNED_BYTE, uv);
      else if (fresh) glTexSubImage2D(TEXTURE_2D, 0, 0, 0, w / 2, h / 2, LUMINANCE_ALPHA, UNSIGNED_BYTE, uv);
      glActiveTexture(TEXTURE0);
      glBindTexture(TEXTURE_2D, texture[0]);
      if (news) glTexImage2D(TEXTURE_2D, 0, LUMINANCE, w, h, 0, LUMINANCE, UNSIGNED_BYTE, luma);
      else if (fresh) glTexSubImage2D(TEXTURE_2D, 0, 0, 0, w, h, LUMINANCE, UNSIGNED_BYTE, luma);
      tex_w = w; tex_h = h;
      glVertexAttribPointer(0, 4, FLOAT, 0, 16, at);
      glDrawArrays(TRIANGLE_STRIP, 0, 4);
    }
    glActiveTexture(TEXTURE0);
    glPixelStorei(ALIGNMENT, 1);
    for (int i = 0, slot, aw, ah; i < 2; i++) {        /* posters that have come; two a frame, so that none is late */
      u8 *rgb = art_ready(&slot, &aw, &ah);
      if (!rgb) break;
      glBindTexture(TEXTURE_2D, posters[slot]);
      glTexImage2D(TEXTURE_2D, 0, RGB, aw, ah, 0, RGB, UNSIGNED_BYTE, rgb);
      art_taken(slot);
    }
    if (count) {
      glUseProgram(program[1]);
      glEnable(BLEND);
      glBlendFuncSeparate(ONE, ONE_MINUS_ALPHA, ONE, ONE_MINUS_ALPHA);
      for (unsigned i = 1; i < 4; i++) glEnableVertexAttribArray(i);
      glVertexAttribPointer(0, 4, FLOAT, 0, (int)sizeof(corner), &points[0].x);
      glVertexAttribPointer(1, 4, UNSIGNED_BYTE, 1, (int)sizeof(corner), points[0].c);
      glVertexAttribPointer(2, 4, FLOAT, 0, (int)sizeof(corner), points[0].z);
      glVertexAttribPointer(3, 2, FLOAT, 0, (int)sizeof(corner), &points[0].u);
      for (int i = 0; i < run_count; i++) {
        int to = i + 1 < run_count ? runs[i + 1].from : count;
        if (to == runs[i].from) continue;
        glBindTexture(TEXTURE_2D, runs[i].art < 0 ? letters : posters[runs[i].art]);
        glDrawArrays(TRIANGLES, runs[i].from, to - runs[i].from);
      }
      glDisable(BLEND);
    }
    if (ready == 1) { ready = 2; if (glGetError()) draw_broken = 1; }      /* only once: asking makes the processor wait */
  }

  for (int i = 0; i < 4; i++) if (!attrib[i]) glDisableVertexAttribArray((unsigned)i);
  for (int k = 0; k < 4; k++) if (were_on >> k & 1) glEnable(unwanted[k]);
  glBlendFuncSeparate((unsigned)mix[0], (unsigned)mix[1], (unsigned)mix[2], (unsigned)mix[3]);
  if (blend) glEnable(BLEND);
  glPixelStorei(ALIGNMENT, align);
  glActiveTexture(TEXTURE0 + 1); glBindTexture(TEXTURE_2D, (unsigned)bound1);
  glActiveTexture(TEXTURE0); glBindTexture(TEXTURE_2D, (unsigned)bound);
  glActiveTexture((unsigned)unit);
  glBindBuffer(ARRAY_BUFFER, (unsigned)buffer);
  glUseProgram((unsigned)prog);
}
