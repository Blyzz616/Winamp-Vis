/* Scope 3D - rotating 3D oscilloscope with scrolling history, for Winamp 2.x/5.x
 * Build: see build.sh. Plain Win32 + OpenGL 1.1, no runtime dependencies. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0501
#include <windows.h>
#include <windowsx.h>
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- Winamp API (subset) ------------------------------------------------ */
typedef struct winampVisModule {
    char *description; HWND hwndParent; HINSTANCE hDllInstance;
    int sRate, nCh, latencyMs, delayMs, spectrumNch, waveformNch;
    unsigned char spectrumData[2][576];
    unsigned char waveformData[2][576];          /* really signed 8-bit */
    void (__cdecl *Config)(struct winampVisModule *);
    int  (__cdecl *Init)(struct winampVisModule *);
    int  (__cdecl *Render)(struct winampVisModule *);
    void (__cdecl *Quit)(struct winampVisModule *);
    void *userData;
} winampVisModule;
typedef struct { int version; char *description; winampVisModule *(__cdecl *getModule)(int); } winampVisHeader;
typedef struct { HWND me; int flags; RECT r; void *user_ptr; int extra_data[64]; } embedWindowState;

#define WM_WA_IPC WM_USER
#define IPC_GETVERSION 0
#define IPC_GETINIDIRECTORY 335
#define IPC_GET_EMBEDIF 505
#define IPC_SETVISWND 611
#define IPC_CB_VISRANDOM 628
#define EMBED_FLAGS_NOTRANSPARENCY 2
#define ID_VIS_NEXT 40382
#define ID_VIS_PREV 40383
#define ID_VIS_RANDOM 40384
#define ID_VIS_FS 40389
#define ID_VIS_CFG 40390
#define ID_VIS_MENU 40391

/* ---- state -------------------------------------------------------------- */
#define COLS 192
#define ROWS 121                       /* row 0 is the live trace */
#define PI 3.14159265f
enum { ST_LINES, ST_RIDGE, ST_GRID, ST_SOLID, ST_POINTS, ST_TERRAIN, ST_MESH, NSTYLE };
enum { PAL_GREEN, PAL_AMBER, PAL_ICE, PAL_FIRE, PAL_RAINBOW, NPAL };
static const char *styleName[] = { "Lines", "Ridges", "Wireframe", "Solid", "Points", "Terrain", "Mesh" };
static const char *palName[]   = { "Green phosphor", "Amber", "Ice", "Fire", "Rainbow" };
static const char *lenName[]   = { "Short (1.5 s)", "Medium (3 s)", "Long (6 s)" };
static const float lenSecs[]   = { 1.5f, 3.f, 6.f };
static const char *spinName[]  = { "Off", "Slow", "Normal", "Fast" };
static const float spinDeg[]   = { 0.f, 8.f, 20.f, 45.f };
static const char *sizeName[]  = { "Small", "Normal", "Large" };
static const float sizeMul[]   = { .6f, 1.f, 1.6f };

static const char *fallName[]  = { "Off", "Gentle", "Medium", "Strong" };
static const float fallK[]     = { 0.f, 3.f, 8.f, 20.f };

static struct { int style, pal, len, spin, size, fall, random, x, y, w, h; } cfg =
    { ST_LINES, PAL_GREEN, 1, 2, 1, 2, 0, 100, 100, 420, 340 };

static winampVisModule *g_mod;
static embedWindowState g_embed;
static HWND  g_wnd, g_fs;              /* normal window, fullscreen window */
static HGLRC g_rc;
static int   g_pf, g_msaa, g_quit, g_closing;
static char  g_ini[MAX_PATH];

static float hist[ROWS][COLS];         /* ring of captured traces */
static int   head;                     /* newest stored row */
static unsigned serial;                /* absolute number of newest stored row */
static float live[COLS], frac, gain = 1.f;
static float yaw = 25.f, pitch = 27.f, zoom = 1.f, tsec, sincelook;
static int   dragging; static POINT dragAt;
static LARGE_INTEGER qpf, qpc;

typedef struct { float x, y, z; float r, g, b; } Vtx;
static Vtx vtx[ROWS][COLS];
static unsigned short idx[ROWS * COLS * 6];

/* ---- settings ----------------------------------------------------------- */
static void iniPath(void) {
    char *dir = NULL;
    if (g_mod && IsWindow(g_mod->hwndParent) &&
        SendMessageA(g_mod->hwndParent, WM_WA_IPC, 0, IPC_GETVERSION) >= 0x5011)
        dir = (char *)SendMessageA(g_mod->hwndParent, WM_WA_IPC, 0, IPC_GETINIDIRECTORY);
    if ((UINT_PTR)dir > 65536 && lstrlenA(dir) < MAX_PATH - 40) {
        wsprintfA(g_ini, "%s\\Plugins", dir);
        CreateDirectoryA(g_ini, NULL);
        lstrcatA(g_ini, "\\vis_scope3d.ini");
    } else {
        char *p;
        GetModuleFileNameA(g_mod->hDllInstance, g_ini, MAX_PATH - 1);
        p = strrchr(g_ini, '.');
        if (p) lstrcpyA(p, ".ini");
    }
}
static int rd(const char *k, int def, int lo, int hi) {
    int v = (int)GetPrivateProfileIntA("Scope3D", k, def, g_ini);
    return v < lo || v > hi ? def : v;
}
static void wr(const char *k, int v) {
    char b[16]; wsprintfA(b, "%d", v); WritePrivateProfileStringA("Scope3D", k, b, g_ini);
}
static void loadCfg(void) {
    iniPath();
    cfg.style = rd("style", cfg.style, 0, NSTYLE - 1);
    cfg.pal   = rd("colour", cfg.pal, 0, NPAL - 1);
    cfg.len   = rd("history", cfg.len, 0, 2);
    cfg.spin  = rd("spin", cfg.spin, 0, 3);
    cfg.size  = rd("size", cfg.size, 0, 2);
    cfg.fall  = rd("falloff", cfg.fall, 0, 3);
    cfg.random = rd("random", cfg.random, 0, 1);
    cfg.x = rd("x", cfg.x, -20000, 20000); cfg.y = rd("y", cfg.y, -20000, 20000);
    cfg.w = rd("w", cfg.w, 100, 10000);    cfg.h = rd("h", cfg.h, 100, 10000);
    {   /* don't reopen on a monitor that's gone */
        RECT r; SetRect(&r, cfg.x, cfg.y, cfg.x + cfg.w, cfg.y + cfg.h);
        if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) cfg.x = cfg.y = 100;
    }
}
static void saveCfg(void) {
    wr("style", cfg.style); wr("colour", cfg.pal); wr("history", cfg.len);
    wr("spin", cfg.spin); wr("size", cfg.size); wr("falloff", cfg.fall); wr("random", cfg.random);
    wr("x", cfg.x); wr("y", cfg.y); wr("w", cfg.w); wr("h", cfg.h);
}

/* ---- signal ------------------------------------------------------------- */
static void capture(float dt) {
    float mono[576], tmp[COLS], peak = 0, want;
    int i, j, start = 0, two = g_mod->nCh > 1;
    float best = -1;
    for (i = 0; i < 576; i++) {
        float l = (signed char)g_mod->waveformData[0][i] / 128.f;
        float r = two ? (signed char)g_mod->waveformData[1][i] / 128.f : l;
        mono[i] = (l + r) * .5f;
    }
    /* trigger on the steepest rising zero crossing, so successive traces line
     * up and the history forms continuous ridges instead of noise */
    for (i = 4; i < 576 - 2 * COLS - 4; i++)
        if (mono[i - 1] < 0 && mono[i] >= 0) {
            float s = mono[i + 4] - mono[i - 4];
            if (s > best) { best = s; start = i; }
        }
    for (j = 0; j < COLS; j++) tmp[j] = (mono[start + 2 * j] + mono[start + 2 * j + 1]) * .5f;
    for (j = 0; j < COLS; j++) {
        float e = (float)(j < COLS - 1 - j ? j : COLS - 1 - j) / 14.f, a, v;
        a = tmp[j ? j - 1 : j]; v = tmp[j < COLS - 1 ? j + 1 : j];
        v = a * .25f + tmp[j] * .5f + v * .25f;
        if (fabsf(v) > peak) peak = fabsf(v);
        if (e < 1) v *= e * e * (3 - 2 * e);              /* settle to flat at the edges */
        tmp[j] = v;
    }
    /* slow automatic gain: fast to back off, slow to come up */
    want = peak > .02f ? .8f / peak : gain;
    if (want > 3.5f) want = 3.5f;
    gain += (want - gain) * (1 - expf(-dt * (want < gain ? 12.f : .5f)));
    for (j = 0; j < COLS; j++) {
        float v = tmp[j] * gain;
        live[j] = v > 1.1f ? 1.1f : v < -1.1f ? -1.1f : v;
    }
}
static void advance(float dt) {
    int n = 0;
    frac += dt * (ROWS - 1) / lenSecs[cfg.len];
    while (frac >= 1.f) {
        frac -= 1.f;
        if (n++ < ROWS) { head = (head + 1) % ROWS; serial++; memcpy(hist[head], live, sizeof live); }
    }
}

/* ---- colour ------------------------------------------------------------- */
static void hue(float h, float *c) {
    int i;
    for (i = 0; i < 3; i++) {
        float k = h + (3 - i) % 3 / 3.f, v;
        k -= floorf(k); v = fabsf(k * 6 - 3) - 1;
        c[i] = v < 0 ? 0 : v > 1 ? 1 : v;
    }
}
static void colour(float v, float age, float *c) {         /* v: 0..1 deflection */
    float q = v * v;
    switch (cfg.pal) {
    case PAL_GREEN: c[0] = .05f + .75f * q; c[1] = .50f + .50f * v; c[2] = .18f + .55f * q; break;
    case PAL_AMBER: c[0] = .75f + .25f * v; c[1] = .36f + .50f * v; c[2] = .02f + .50f * q; break;
    case PAL_ICE:   c[0] = .08f + .85f * q; c[1] = .38f + .60f * v; c[2] = .80f + .20f * v; break;
    case PAL_FIRE:  c[0] = .65f + .60f * v; c[1] = .08f + .95f * v * sqrtf(v); c[2] = .10f - .1f * v + .6f * q * q; break;
    default:        hue(age * .8f - tsec * .05f, c);
                    c[0] += (1 - c[0]) * q * .7f; c[1] += (1 - c[1]) * q * .7f; c[2] += (1 - c[2]) * q * .7f;
    }
}
static void buildMesh(void) {
    int i, j;
    float amp = .62f * sizeMul[cfg.size];
    for (i = 0; i < ROWS; i++) {
        const float *src = i ? hist[(head - (i - 1) + ROWS) % ROWS] : live;
        float pos = i ? (i - 1 + frac) : 0, age = pos / (ROWS - 1), f, k;
        if (age > 1) age = 1;
        f = 1 - age; f = i ? powf(f, .6f) : 1.f;
        k = fallK[cfg.fall] * age;
        if (i && k > 0) {                       /* the tail keeps its height, so keep it visible too */
            f = .3f + .7f * f;
            if (age > .96f) f *= (1 - age) / .04f;
        }
        for (j = 0; j < COLS; j++) {
            Vtx *p = &vtx[i][j]; float c[3], v = fabsf(src[j]);
            /* log fall-off: ln(1+kv)/k is v at k=0; as k grows with age it pulls
             * tall peaks down much faster than small ripples, and never hits 0 */
            if (k > 1e-3f) v = logf(1 + k * v) / k;
            colour(v > 1 ? 1 : v, age, c);
            p->x = (j / (COLS - 1.f) - .5f) * 3.1f;
            p->y = (src[j] < 0 ? -v : v) * amp;
            p->z = 1.35f - age * 2.7f + (i ? 0 : .012f);     /* live trace sits just proud */
            p->r = c[0] * f; p->g = c[1] * f; p->b = c[2] * f;
        }
    }
    if (cfg.style == ST_SOLID)
        for (i = 0; i < ROWS; i++) {
            int a = i ? i - 1 : 0, b = i < ROWS - 1 ? i + 1 : i;
            for (j = 0; j < COLS; j++) {
                int l = j ? j - 1 : 0, r = j < COLS - 1 ? j + 1 : j;
                Vtx *p = &vtx[i][j];
                float dx = (vtx[i][r].y - vtx[i][l].y) / (vtx[i][r].x - vtx[i][l].x);
                float dzz = vtx[b][j].z - vtx[a][j].z;
                float dz = dzz < -1e-4f ? (vtx[b][j].y - vtx[a][j].y) / dzz : 0;
                float n = 1 / sqrtf(dx * dx + dz * dz + 1), d, s;
                d = (.45f * dx + .78f - .43f * dz) * n; if (d < 0) d = 0;
                s = d * d; s *= s; s *= s; s *= .35f * (1 - i / (float)ROWS);
                d = .32f + .85f * d;
                p->r = p->r * d + s; p->g = p->g * d + s; p->b = p->b * d + s;
            }
        }
}

/* ---- drawing ------------------------------------------------------------ */
static void rowLines(int step) {
    int i;
    for (i = ROWS - 1; i > 0; i--)                 /* pick rows by serial so lines travel with the data */
        if ((serial - (unsigned)(i - 1)) % (unsigned)step == 0)
            glDrawArrays(GL_LINE_STRIP, i * COLS, COLS);
}
#define MSTEP 6                        /* Mesh is see-through, so it needs a coarser grid to stay readable */
#define PSTEP 3                        /* one dot per 3 samples, or they merge into lines; must divide COLS */
static void rowPoints(int step) {
    int i;
    glVertexPointer(3, GL_FLOAT, PSTEP * sizeof(Vtx), &vtx[0][0].x);
    glColorPointer(3, GL_FLOAT, PSTEP * sizeof(Vtx), &vtx[0][0].r);
    for (i = ROWS - 1; i > 0; i--)
        if ((serial - (unsigned)(i - 1)) % (unsigned)step == 0)
            glDrawArrays(GL_POINTS, i * (COLS / PSTEP), COLS / PSTEP);
}
/* The Points grid with every dot joined to its 4 neighbours. Straight links
 * between dots (not along the full-resolution trace) give the faceted look.
 * opaque: black facets hide what's behind (Terrain); else only lines (Mesh). */
static void terrain(int step, int cstep, float width, int opaque) {
    int row[ROWS], nr = 0, nc = COLS / cstep, i, j, n = 0;
    row[nr++] = 0;                                 /* live trace joins on at the front */
    for (i = 1; i < ROWS; i++)
        if ((serial - (unsigned)(i - 1)) % (unsigned)step == 0) row[nr++] = i;
#define V(a, b) (unsigned short)(row[a] * COLS + (b) * cstep)
    if (opaque) {
        for (i = 0; i < nr - 1; i++) for (j = 0; j < nc - 1; j++) {
            idx[n++] = V(i, j);     idx[n++] = V(i, j + 1); idx[n++] = V(i + 1, j);
            idx[n++] = V(i, j + 1); idx[n++] = V(i + 1, j + 1); idx[n++] = V(i + 1, j);
        }
        glDisable(GL_BLEND); glEnable(GL_POLYGON_OFFSET_FILL);
        glDisableClientState(GL_COLOR_ARRAY); glColor3f(0, 0, 0);
        glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx);
        glEnableClientState(GL_COLOR_ARRAY); glDisable(GL_POLYGON_OFFSET_FILL);
    } else glDisable(GL_DEPTH_TEST);
    for (n = i = 0; i < nr; i++) for (j = 0; j < nc; j++) {
        if (i && j < nc - 1) { idx[n++] = V(i, j); idx[n++] = V(i, j + 1); }
        if (i < nr - 1)      { idx[n++] = V(i, j); idx[n++] = V(i + 1, j); }
    }
#undef V
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glLineWidth(width);
    glDrawElements(GL_LINES, n, GL_UNSIGNED_SHORT, idx);
}
static void surface(void) {
    int i, j, n = 0;
    for (i = 0; i < ROWS - 1; i++) for (j = 0; j < COLS - 1; j++) {
        unsigned short a = i * COLS + j, b = a + 1, c = a + COLS, d = c + 1;
        idx[n++] = a; idx[n++] = b; idx[n++] = c; idx[n++] = b; idx[n++] = d; idx[n++] = c;
    }
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx);
}
static void draw(HWND w) {
    RECT rc; HDC dc; int i, j, W, H; float asp, t, n = .1f, px;
    if (!w || !g_rc) return;
    GetClientRect(w, &rc); W = rc.right; H = rc.bottom;
    if (W < 1 || H < 1) return;
    dc = GetDC(w);
    if (!wglMakeCurrent(dc, g_rc)) { ReleaseDC(w, dc); return; }
    asp = (float)W / H;
    px = H / 420.f; if (px < 1) px = 1; if (px > 3) px = 3;       /* thicker lines when large */
    buildMesh();
    glViewport(0, 0, W, H);
    glClearColor(0, 0, 0, 1); glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION); glLoadIdentity();
    t = n * .40f; if (asp < 1.35f) t *= 1.35f / asp;               /* keep the width in view */
    glFrustum(-t * asp, t * asp, -t, t, n, 40);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glTranslatef(0, 0, -4.4f * zoom);
    glRotatef(pitch + 5 * sinf(tsec * .23f), 1, 0, 0);
    glRotatef(yaw, 0, 1, 0);

    glDisable(GL_CULL_FACE); glShadeModel(GL_SMOOTH);
    glEnable(GL_POINT_SMOOTH); glHint(GL_POINT_SMOOTH_HINT, GL_NICEST);
    glEnable(GL_LINE_SMOOTH); glHint(GL_LINE_SMOOTH_HINT, GL_NICEST);
    if (g_msaa) glEnable(0x809D);                                   /* GL_MULTISAMPLE */
    glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, sizeof(Vtx), &vtx[0][0].x);
    glColorPointer(3, GL_FLOAT, sizeof(Vtx), &vtx[0][0].r);
    glDepthFunc(GL_LEQUAL); glEnable(GL_DEPTH_TEST);
    glPolygonOffset(1.f, 2.f);

    switch (cfg.style) {
    case ST_LINES:                                                  /* see-through, additive glow */
        glDisable(GL_DEPTH_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glLineWidth(1.4f * px); rowLines(2);
        break;
    case ST_POINTS:                                                 /* Lines, as dots */
        glDisable(GL_DEPTH_TEST); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glPointSize(2.f * px); rowPoints(2);
        break;
    case ST_TERRAIN:
        terrain(2, PSTEP, 1.f * px, 1);
        glPointSize(2.f * px); rowPoints(2);
        break;
    case ST_MESH:                                                   /* open wire grid, no fill, no dots */
        terrain(4, MSTEP, 1.f * px, 0);
        break;
    case ST_RIDGE:                                                  /* black curtain under each trace */
        glDisable(GL_BLEND); glEnable(GL_POLYGON_OFFSET_FILL);
        glDisableClientState(GL_COLOR_ARRAY); glColor3f(0, 0, 0);
        for (i = 0; i < ROWS; i++) {
            if (i && (serial - (unsigned)(i - 1)) % 4u) continue;
            glBegin(GL_QUAD_STRIP);
            for (j = 0; j < COLS; j++) {
                glVertex3f(vtx[i][j].x, vtx[i][j].y, vtx[i][j].z);
                glVertex3f(vtx[i][j].x, -1.12f, vtx[i][j].z);
            }
            glEnd();
        }
        glEnableClientState(GL_COLOR_ARRAY); glDisable(GL_POLYGON_OFFSET_FILL);
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glLineWidth(1.3f * px); rowLines(4);
        break;
    case ST_GRID:                                                   /* hidden-line wireframe */
        glDisable(GL_BLEND); glEnable(GL_POLYGON_OFFSET_FILL);
        glDisableClientState(GL_COLOR_ARRAY); glColor3f(0, 0, 0);
        surface();
        glEnableClientState(GL_COLOR_ARRAY); glDisable(GL_POLYGON_OFFSET_FILL);
        glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glLineWidth(1.f * px); rowLines(4);
        for (j = 0; j < COLS; j += j + 6 >= COLS && j < COLS - 1 ? COLS - 1 - j : 6) {
            unsigned short *q = idx;
            for (i = 0; i < ROWS; i++) *q++ = i * COLS + j;
            glDrawElements(GL_LINE_STRIP, ROWS, GL_UNSIGNED_SHORT, idx);
        }
        break;
    default:
        glDisable(GL_BLEND); surface();
    }
    /* live trace on the leading edge: soft halo, then bright core */
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE); glDepthMask(GL_FALSE);
    glDisableClientState(GL_COLOR_ARRAY);
    {
        float c[3]; colour(.75f, 0, c);
        if (cfg.style == ST_TERRAIN || cfg.style == ST_MESH) {
            int cs = cfg.style == ST_MESH ? MSTEP : PSTEP;
            glVertexPointer(3, GL_FLOAT, cs * sizeof(Vtx), &vtx[0][0].x);              /* front edge has the same facets */
            glColor4f(c[0], c[1], c[2], .22f); glLineWidth(6 * px); glDrawArrays(GL_LINE_STRIP, 0, COLS / cs);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glColor4f(c[0], c[1], c[2], 1.f);  glLineWidth(1.6f * px); glDrawArrays(GL_LINE_STRIP, 0, COLS / cs);
            if (cfg.style == ST_TERRAIN) { glPointSize(3 * px); glDrawArrays(GL_POINTS, 0, COLS / PSTEP); }
        } else if (cfg.style == ST_POINTS) {
            glColor4f(c[0], c[1], c[2], .22f); glPointSize(7 * px); glDrawArrays(GL_POINTS, 0, COLS / PSTEP);
            glColor4f(c[0], c[1], c[2], 1.f);  glPointSize(3 * px); glDrawArrays(GL_POINTS, 0, COLS / PSTEP);
        } else {
        glColor4f(c[0], c[1], c[2], .22f); glLineWidth(6 * px); glDrawArrays(GL_LINE_STRIP, 0, COLS);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor4f(c[0], c[1], c[2], 1.f);  glLineWidth(2 * px); glDrawArrays(GL_LINE_STRIP, 0, COLS);
        glPointSize(2 * px); glDrawArrays(GL_POINTS, 0, COLS);             /* fill the joints */
        }
    }
    glDisableClientState(GL_VERTEX_ARRAY);
    SwapBuffers(dc);
    wglMakeCurrent(NULL, NULL);
    ReleaseDC(w, dc);
}
static void look(int d) {                                          /* step through style x colour */
    int n = NSTYLE * NPAL, k = (cfg.pal * NSTYLE + cfg.style + d + n) % n;
    cfg.style = k % NSTYLE; cfg.pal = k / NSTYLE; sincelook = 0;
}
static void frame(void) {
    LARGE_INTEGER now; float dt;
    QueryPerformanceCounter(&now);
    dt = qpc.QuadPart ? (float)((double)(now.QuadPart - qpc.QuadPart) / qpf.QuadPart) : 0;
    qpc = now;
#ifdef TEST_DT
    dt = TEST_DT;                      /* test builds: fixed clock */
#endif
    if (dt < 0) dt = 0;
    if (dt > .25f) dt = .25f;
    tsec += dt; sincelook += dt;
    if (cfg.random && sincelook > 20)
        look(1 + (int)(now.QuadPart % (NSTYLE * NPAL - 1)));
    if (!dragging) { yaw += dt * spinDeg[cfg.spin]; if (yaw > 360) yaw -= 360; }
    capture(dt); advance(dt);
#ifdef TEST_DT
    if (!GetPropA(g_mod->hwndParent, "draw")) return;
#endif
    draw(g_fs ? g_fs : g_wnd);
}

/* ---- OpenGL setup ------------------------------------------------------- */
static const PIXELFORMATDESCRIPTOR pfd0 = { sizeof(PIXELFORMATDESCRIPTOR), 1,
    PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32,
    0,0,0,0,0,0,0,0,0,0,0,0,0, 24, 0, 0, PFD_MAIN_PLANE, 0, 0, 0, 0 };

static void findMsaa(void) {           /* needs a throwaway window: a pixel format can be set only once */
    typedef BOOL (WINAPI *CPF)(HDC, const int *, const float *, UINT, int *, UINT *);
    static const int at[] = { 0x2001,1, 0x2010,1, 0x2011,1, 0x2013,0x202B, 0x2014,24, 0x2022,24,
                              0x2041,1, 0x2042,4, 0,0 };
    HWND w = CreateWindowA("Scope3DTmp", "", WS_POPUP, 0, 0, 8, 8, NULL, NULL, g_mod->hDllInstance, NULL);
    HDC dc; HGLRC rc; int pf;
    g_pf = g_msaa = 0;
    if (!w) return;
    dc = GetDC(w); pf = ChoosePixelFormat(dc, &pfd0);
    if (pf && SetPixelFormat(dc, pf, &pfd0) && (rc = wglCreateContext(dc))) {
        CPF cpf; UINT n = 0; int got = 0;
        wglMakeCurrent(dc, rc);
        *(PROC *)&cpf = wglGetProcAddress("wglChoosePixelFormatARB");
        if (cpf && cpf(dc, at, NULL, 1, &got, &n) && n) { g_pf = got; g_msaa = 1; }
        wglMakeCurrent(NULL, NULL); wglDeleteContext(rc);
    }
    ReleaseDC(w, dc); DestroyWindow(w);
}
static int setFormat(HWND w) {
    HDC dc = GetDC(w); PIXELFORMATDESCRIPTOR p = pfd0; int ok = 0;
    if (g_pf) { DescribePixelFormat(dc, g_pf, sizeof p, &p); ok = SetPixelFormat(dc, g_pf, &p); }
    if (!ok) { g_pf = ChoosePixelFormat(dc, &pfd0); g_msaa = 0; ok = g_pf && SetPixelFormat(dc, g_pf, &pfd0); }
    ReleaseDC(w, dc);
    return ok;
}
static int initGL(void) {
    HDC dc; BOOL (WINAPI *swap)(int);
    findMsaa();
    if (!setFormat(g_wnd)) return 0;
    dc = GetDC(g_wnd);
    g_rc = wglCreateContext(dc);
    if (g_rc && wglMakeCurrent(dc, g_rc)) {
        *(PROC *)&swap = wglGetProcAddress("wglSwapIntervalEXT");
        if (swap) swap(1);
        wglMakeCurrent(NULL, NULL);
    }
    ReleaseDC(g_wnd, dc);
    return g_rc != NULL;
}

/* ---- windows ------------------------------------------------------------ */
static void fullscreen(int on) {
    if (on && !g_fs) {
        MONITORINFO mi; mi.cbSize = sizeof mi;
        GetMonitorInfoA(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &mi);
        g_fs = CreateWindowExA(WS_EX_TOPMOST, "Scope3DWnd", "Scope 3D", WS_POPUP,
            mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top, NULL, NULL, g_mod->hDllInstance, NULL);
        if (!g_fs) return;
        if (!setFormat(g_fs)) { HWND w = g_fs; g_fs = NULL; DestroyWindow(w); return; }
        ShowWindow(g_fs, SW_SHOW); SetForegroundWindow(g_fs); SetFocus(g_fs);
    } else if (!on && g_fs) {
        HWND w = g_fs; g_fs = NULL; dragging = 0;
        DestroyWindow(w);
        if (g_wnd) { InvalidateRect(g_wnd, NULL, FALSE); SetFocus(g_wnd); }
    }
}
static void group(HMENU m, const char *title, const char **names, int n, int cur, int base) {
    HMENU s = CreatePopupMenu(); int i;
    for (i = 0; i < n; i++) AppendMenuA(s, MF_STRING | (i == cur ? MF_CHECKED : 0), base + i, names[i]);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)s, title);
}
static void setRandom(int on) {
    cfg.random = on; sincelook = 0;
    PostMessageA(g_mod->hwndParent, WM_WA_IPC, on, IPC_CB_VISRANDOM);
}
static void menu(HWND w) {
    HMENU m = CreatePopupMenu(); POINT p; int c;
    group(m, "Style", styleName, NSTYLE, cfg.style, 100);
    group(m, "Colour", palName, NPAL, cfg.pal, 200);
    group(m, "History", lenName, 3, cfg.len, 300);
    group(m, "Rotation", spinName, 4, cfg.spin, 400);
    group(m, "Wave height", sizeName, 3, cfg.size, 500);
    group(m, "Fall-off", fallName, 4, cfg.fall, 600);
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, 1, "Next look\tSpace");
    AppendMenuA(m, MF_STRING | (cfg.random ? MF_CHECKED : 0), 2, "Random look every 20 s");
    AppendMenuA(m, MF_STRING, 3, "Reset view");
    AppendMenuA(m, MF_STRING | (g_fs ? MF_CHECKED : 0), 4, "Fullscreen\tDouble-click");
    GetCursorPos(&p);
    SetTimer(w, 1, 20, NULL);                                      /* keep animating while the menu is up */
    c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, w, NULL);
    if (IsWindow(w)) KillTimer(w, 1);
    DestroyMenu(m);
    if (c >= 600) cfg.fall = c - 600; else if (c >= 500) cfg.size = c - 500; else if (c >= 400) cfg.spin = c - 400;
    else if (c >= 300) cfg.len = c - 300; else if (c >= 200) cfg.pal = c - 200;
    else if (c >= 100) cfg.style = c - 100;
    else if (c == 1) look(1);
    else if (c == 2) setRandom(!cfg.random);
    else if (c == 3) { yaw = 25; pitch = 27; zoom = 1; }
    else if (c == 4) fullscreen(!g_fs);
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(w, NULL); return 0;
    case WM_TIMER: frame(); return 0;
    case WM_SETCURSOR:
        if (w == g_fs && LOWORD(lp) == HTCLIENT && !dragging) { SetCursor(NULL); return TRUE; }
        break;
    case WM_LBUTTONDOWN:
        SetFocus(w); SetCapture(w); dragging = 1;
        dragAt.x = GET_X_LPARAM(lp); dragAt.y = GET_Y_LPARAM(lp); return 0;
    case WM_MOUSEMOVE:
        if (dragging) {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            yaw += (x - dragAt.x) * .4f; pitch += (y - dragAt.y) * .3f;
            if (pitch < -5) pitch = -5;
            if (pitch > 85) pitch = 85;
            dragAt.x = x; dragAt.y = y;
        }
        return 0;
    case WM_LBUTTONUP: if (dragging) ReleaseCapture(); return 0;
    case WM_CAPTURECHANGED: dragging = 0; return 0;
    case WM_LBUTTONDBLCLK: fullscreen(!g_fs); return 0;
    case WM_RBUTTONUP: menu(w); return 0;
    case WM_MOUSEWHEEL:
        zoom *= powf(.9f, GET_WHEEL_DELTA_WPARAM(wp) / 120.f);
        if (zoom < .4f) zoom = .4f;
        if (zoom > 2.5f) zoom = 2.5f;
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_SPACE) { look(1); return 0; }
        if (wp == VK_ESCAPE && g_fs) { fullscreen(0); return 0; }
        PostMessageA(g_mod->hwndParent, m, wp, lp); return 0;      /* everything else is Winamp's */
    case WM_KEYUP: PostMessageA(g_mod->hwndParent, m, wp, lp); return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_VIS_NEXT: look(1); return 0;
        case ID_VIS_PREV: look(-1); return 0;
        case ID_VIS_RANDOM:                       /* high word: 0xFFFF = Winamp asks for state, else new state */
            if (HIWORD(wp) == 0xFFFF) setRandom(cfg.random);
            else { cfg.random = HIWORD(wp) != 0; sincelook = 0; if (cfg.random) look(1); }
            return 0;
        case ID_VIS_FS: fullscreen(!g_fs); return 0;
        case ID_VIS_CFG: case ID_VIS_MENU: menu(w); return 0;
        }
        break;
    case WM_CLOSE:
        if (w == g_fs) { fullscreen(0); return 0; }
        break;
    case WM_DESTROY:
        if (w == g_wnd) {
            g_quit = 1;
            if (g_fs) { HWND f = g_fs; g_fs = NULL; DestroyWindow(f); }
            if (g_rc) { wglMakeCurrent(NULL, NULL); wglDeleteContext(g_rc); g_rc = NULL; }
            if (!g_embed.me) { RECT r; GetWindowRect(w, &r); cfg.x = r.left; cfg.y = r.top; cfg.w = r.right - r.left; cfg.h = r.bottom - r.top; }
            g_wnd = NULL;
            if (!g_closing) PostQuitMessage(0);                     /* user closed it: end the vis thread */
        } else if (w == g_fs) g_fs = NULL;
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

/* ---- module entry points ------------------------------------------------ */
static void __cdecl Quit(winampVisModule *m) {
    g_closing = 1;
    if (g_embed.me && IsWindow(g_embed.me)) {
        if (!IsIconic(g_embed.me)) {
            cfg.x = g_embed.r.left; cfg.y = g_embed.r.top;
            cfg.w = g_embed.r.right - g_embed.r.left; cfg.h = g_embed.r.bottom - g_embed.r.top;
        }
    }
    saveCfg();
    if (IsWindow(m->hwndParent)) SendMessageA(m->hwndParent, WM_WA_IPC, 0, IPC_SETVISWND);
    fullscreen(0);
    if (g_wnd) DestroyWindow(g_wnd);
    if (g_embed.me && IsWindow(g_embed.me)) DestroyWindow(g_embed.me);
    g_embed.me = NULL;
    UnregisterClassA("Scope3DWnd", m->hDllInstance);
    UnregisterClassA("Scope3DTmp", m->hDllInstance);
}
static int __cdecl Init(winampVisModule *m) {
    WNDCLASSA wc = { 0 };
    HWND (__cdecl *embed)(embedWindowState *) = NULL;
    HWND par = NULL;
    g_mod = m; g_quit = g_closing = dragging = 0; frac = 0; gain = 1; qpc.QuadPart = 0;
    memset(hist, 0, sizeof hist); memset(live, 0, sizeof live); memset(&g_embed, 0, sizeof g_embed);
    QueryPerformanceFrequency(&qpf);
    loadCfg();
    wc.style = CS_OWNDC | CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = m->hDllInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpszClassName = "Scope3DWnd";
    RegisterClassA(&wc);
    wc.style = CS_OWNDC; wc.lpfnWndProc = DefWindowProcA; wc.lpszClassName = "Scope3DTmp";
    RegisterClassA(&wc);

    if (SendMessageA(m->hwndParent, WM_WA_IPC, 0, IPC_GETVERSION) >= 0x2900) {
        LRESULT e = SendMessageA(m->hwndParent, WM_WA_IPC, 0, IPC_GET_EMBEDIF);
        if (e > 65536 || e < 0) embed = (HWND (__cdecl *)(embedWindowState *))e;
    }
    if (embed) {
        g_embed.flags = EMBED_FLAGS_NOTRANSPARENCY;
        SetRect(&g_embed.r, cfg.x, cfg.y, cfg.x + cfg.w, cfg.y + cfg.h);
        par = embed(&g_embed);
    }
    if (par) {
        RECT r; GetClientRect(par, &r);
        if (!g_embed.me) g_embed.me = par;
        SetWindowTextA(par, "Scope 3D");
        g_wnd = CreateWindowExA(0, "Scope3DWnd", "Scope 3D",
            WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            0, 0, r.right, r.bottom, par, NULL, m->hDllInstance, NULL);
    } else {
        g_embed.me = NULL;
        g_wnd = CreateWindowExA(0, "Scope3DWnd", "Scope 3D", WS_OVERLAPPEDWINDOW,
            cfg.x, cfg.y, cfg.w, cfg.h, m->hwndParent, NULL, m->hDllInstance, NULL);
    }
    if (!g_wnd || !initGL()) {
        MessageBoxA(m->hwndParent, "Scope 3D couldn't start OpenGL.\nCheck that your graphics driver is installed.",
                    "Scope 3D", MB_ICONERROR);
        Quit(m);
        return 1;
    }
    if (par) {
        SendMessageA(m->hwndParent, WM_WA_IPC, (WPARAM)g_wnd, IPC_SETVISWND);
        ShowWindow(par, SW_SHOWNORMAL);
    } else ShowWindow(g_wnd, SW_SHOWNORMAL);
    return 0;
}
static int __cdecl Render(winampVisModule *m) {
    (void)m;
    if (g_quit || !g_wnd) return 1;
    frame();
    return 0;
}
static void __cdecl Config(winampVisModule *m) {
    MessageBoxA(m->hwndParent,
        "Start the plugin, then right-click its window to change settings.\n\n"
        "Drag\trotate the view\n"
        "Wheel\tzoom\n"
        "Space\tnext look\n"
        "Double-click\tfullscreen (Esc to leave)\n\n"
        "Prev / Next / Random in Winamp's visualizer window also change the look.",
        "Scope 3D", MB_OK | MB_ICONINFORMATION);
}

static winampVisModule mod = { "Scope 3D", NULL, NULL, 0, 0, 25, 10, 0, 2, {{0}}, {{0}}, Config, Init, Render, Quit, NULL };
static winampVisModule *__cdecl getModule(int i) { return i == 0 ? &mod : NULL; }
static winampVisHeader hdr = { 0x101, "Scope 3D - rotating oscilloscope v1.4.0", getModule };
__declspec(dllexport) winampVisHeader *__cdecl winampVisGetHeader(void) { return &hdr; }
