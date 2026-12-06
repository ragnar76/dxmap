/*
 * DxMap - treemap of disk usage for Atari TOS / MiNT / MagiC (GEM, WinDom)
 * Copyright (C) 2026 Bernd Mueller
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
/* draw.c - colours, cushions, drawing the window, path bar, status bar, title */
#include "dxmap.h"

static short pen_hi[NCOL], pen_lo[NCOL], pen_top[NCOL];
/* own status bar at the bottom of the work area (the AES info line sits under the title,
 * above the menu; Atari programs usually show their status at the bottom) */
static char  status_l[PATHLEN + 64], status_l2[PATHLEN + 64], status_r[96];

/* Path bar: "C:\GAMES > DEMOS > XY", every part clickable. If it does not fit, parts
 * after the first are replaced by "...". pathbar_layout() is used for drawing and for
 * hit testing, so both always agree. */
#define MAXSEG 64
typedef struct { Node *n; short x, w; } Seg;

const short flatpen[NCOL] = { 8, 2, 10, 6, 11, 3, 13, 5, 12, 4, 15, 7,
                                     2, 10, 6, 11, 3, 5, 4, 8 };

static void post_redraw(const GRECT *g);
static void bar_rect(GRECT *g);
static void pathbar_rect(GRECT *g);
static int pathbar_layout(Seg *seg, short *dots_x);
static void draw_pathbar(const short *clip);
static void hsv2rgb(int hdeg, int s, int v, short *rgb);
static short nearest_pen(const short *target, short sys_pal[256][3], int npens);
static int color_of(const Node *n);
static void draw_cushion(const Cell *c, int hue);
static void draw_flat(const Cell *c, int hue);
static void draw_special(const Cell *c, int kind);
static void draw_cell(const Cell *c);
static void draw_mark(const Cell *c);
static void draw_sel(const Cell *c);
static void draw_bar(const short *clip);
static void draw_outline(const Node *dir);

static void post_redraw(const GRECT *g)
{
    GRECT r;
    if (!mainwin) return;
    r = *g;
    EvntRedrawGrect(mainwin, &r);
}

void redraw_all(void)
{
    GRECT w;
    if (!mainwin) return;
    WindGet(mainwin, WF_WORKXYWH, &w.g_x, &w.g_y, &w.g_w, &w.g_h);
    post_redraw(&w);
}

/* busy bee while the layout is computed and the cushions are drawn (about a second with
 * many cells), arrow again afterwards unless a scan is still running */
void mouse_busy(int on)
{
    graf_mouse((on || scanning) ? BUSYBEE : ARROW, 0L);
}

void relayout_redraw(void)
{
    mouse_busy(1);
    relayout();
    redraw_all();
    mouse_busy(0);
}

static void bar_rect(GRECT *g)
{
    g->g_x = work.g_x; g->g_w = work.g_w;
    g->g_h = STATUS_H; g->g_y = work.g_y + work.g_h - STATUS_H;
}

static void pathbar_rect(GRECT *g)
{
    g->g_x = work.g_x; g->g_w = work.g_w;
    g->g_h = BAR_H;    g->g_y = work.g_y + MENU_H;
}

static int pathbar_layout(Seg *seg, short *dots_x)
{
    Node *chain[MAXSEG];
    int n = 0, i, avail, total, skip = 0;
    short x;
    const Node *v;

    *dots_x = -1;
    for (v = view_root; v && n < MAXSEG; v = v->parent) chain[n++] = (Node *)v;
    if (!n) return 0;
    for (i = 0; i < n / 2; i++) { Node *t = chain[i]; chain[i] = chain[n - 1 - i]; chain[n - 1 - i] = t; }
    avail = (work.g_w - cw) / cw;
    total = 0;
    for (i = 0; i < n; i++) total += (int)strlen(chain[i]->name) + (i ? 3 : 0);
    while (total > avail && skip < n - 2) {              /* drop parts after the root */
        total -= (int)strlen(chain[1 + skip]->name) + 3;
        if (!skip) total += 6;                           /* " > ..." */
        skip++;
    }
    x = (short)(work.g_x + cw / 2);
    if (total > avail && n >= 2) {                       /* still too long: "... > last" */
        for (i = 0; i < n - 1; i++) { seg[i].n = chain[i]; seg[i].w = 0; seg[i].x = x; }
        *dots_x = x;
        seg[n - 1].n = chain[n - 1];
        seg[n - 1].x = (short)(x + 6 * cw);
        seg[n - 1].w = (short)(strlen(chain[n - 1]->name) * cw);
        return n;
    }
    for (i = 0; i < n; i++) {
        seg[i].n = chain[i];
        if (i >= 1 && i <= skip) { seg[i].w = 0; seg[i].x = x; continue; }
        if (i) {
            x += 3 * cw;                                 /* " > " */
            if (i == skip + 1 && skip) { *dots_x = x; x += 6 * cw; }   /* "... > " */
        }
        seg[i].x = x;
        seg[i].w = (short)(strlen(chain[i]->name) * cw);
        x += seg[i].w;
    }
    return n;
}

static void draw_pathbar(const short *clip)
{
    GRECT b;
    Seg seg[MAXSEG];
    short pxy[4], d, dots_x, ty;
    int n, i;

    pathbar_rect(&b);
    if (b.g_w <= 0 || b.g_y > clip[3] || b.g_y + b.g_h - 1 < clip[1]) return;
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, planes >= 4 ? 8 : 0);
    pxy[0] = b.g_x; pxy[1] = b.g_y;
    pxy[2] = b.g_x + b.g_w - 1; pxy[3] = b.g_y + b.g_h - 1;
    vr_recfl(vh, pxy);
    vsl_color(vh, 1);
    pxy[1] = pxy[3];
    v_pline(vh, 2, pxy);
    if (!view_root) return;

    vswr_mode(vh, MD_TRANS);
    vst_color(vh, 1);
    vst_alignment(vh, 0, 5, &d, &d);
    ty = (short)(b.g_y + 3);
    n = pathbar_layout(seg, &dots_x);
    for (i = 0; i < n; i++) {
        if (!seg[i].w) continue;
        if (i) v_gtext(vh, (short)(seg[i].x - 3 * cw), ty, " > ");
        if (i == n - 1) vst_effects(vh, 1);              /* current folder in bold */
        v_gtext(vh, seg[i].x, ty, seg[i].n->name);
        vst_effects(vh, 0);
    }
    if (dots_x >= 0) {
        if (seg[0].w) v_gtext(vh, (short)(dots_x - 3 * cw), ty, " > ");
        v_gtext(vh, dots_x, ty, "...");
    }
    vst_alignment(vh, 0, 0, &d, &d);
    vswr_mode(vh, MD_REPLACE);
}

Node *pathbar_hit(short mx)
{
    Seg seg[MAXSEG];
    short dots_x;
    int n = pathbar_layout(seg, &dots_x), i;
    for (i = 0; i < n; i++)
        if (seg[i].w && mx >= seg[i].x && mx < seg[i].x + seg[i].w) return seg[i].n;
    return NULL;
}

/* full redraw of the whole window (borders, menu, work) via the message queue, so it
 * runs after the AES has finished removing a dialog or file selector */
void post_full_redraw(void)
{
    short x, y, w, h;
    if (!mainwin) return;
    wind_get(mainwin->handle, WF_CURRXYWH, &x, &y, &w, &h);
    ApplWrite(_AESapid, WM_REDRAW, mainwin->handle, x, y, w, h);
}

void redraw_node(const Node *n)
{
    long i;
    if (!n) return;
    for (i = 0; i < ncells; i++)
        if (cells[i].n == n) {
            GRECT g;
            g.g_x = cells[i].x; g.g_y = cells[i].y;
            g.g_w = cells[i].w; g.g_h = cells[i].h;
            post_redraw(&g);
            return;
        }
}

static void hsv2rgb(int hdeg, int s, int v, short *rgb)
{
    int i = hdeg / 60, f = hdeg % 60;
    long p = (long)v * (1000 - s) / 1000;
    long q = (long)v * (1000 - (long)s * f / 60) / 1000;
    long t = (long)v * (1000 - (long)s * (60 - f) / 60) / 1000;
    long r, g, b;
    switch (i) {
    case 0:  r = v; g = t; b = p; break;
    case 1:  r = q; g = v; b = p; break;
    case 2:  r = p; g = v; b = t; break;
    case 3:  r = p; g = q; b = v; break;
    case 4:  r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    rgb[0] = (short)r; rgb[1] = (short)g; rgb[2] = (short)b;
}

static short nearest_pen(const short *target, short sys_pal[256][3], int npens)   /* no const: C won't convert short(*)[3] */
{
    int i, best = 1;
    long best_d = 0x7FFFFFFFL;
    for (i = 0; i < npens; i++) {
        long dr, dg, db, d;
        if (sys_pal[i][0] < 0) continue;                 /* pen does not exist */
        dr = (long)target[0] - sys_pal[i][0];
        dg = (long)target[1] - sys_pal[i][1];
        db = (long)target[2] - sys_pal[i][2];
        d = dr * dr + dg * dg + db * db;
        if (d < best_d) {
            best_d = d;
            best = i;
            if (d == 0) break;
        }
    }
    return (short)best;
}

void setup_colors(void)
{
    /* named colours: grey, red, orange, yellow, yellow-green, green, turquoise, cyan,
     * sky blue, blue, violet, magenta; then the age steps new (red) .. old (blue), grey */
    static const short hue_deg[NCOL] =
        { 0, 0, 28, 52, 95, 135, 175, 200, 220, 255, 285, 325,
          0, 28, 52, 95, 135, 200, 255, 0 };
    short ext[57];
    short sys_pal[256][3];
    int npens, i, hue;

    vq_extnd(vh, 1, ext);
    planes = ext[4];
    if (planes <= 4) {
        cushion_ok = 0;
        cushions_on = 0;
        return;
    }

    /* only pens that really exist: 2^planes, at most 256 (true colour modes use 256) */
    npens = (planes >= 8) ? 256 : (1 << planes);
    for (i = 0; i < 256; i++) {
        sys_pal[i][0] = sys_pal[i][1] = sys_pal[i][2] = -1;      /* -1 = not available */
        if (i < npens && vq_color(vh, (short)i, 0, sys_pal[i]) < 0)
            sys_pal[i][0] = -1;
    }

    for (hue = 0; hue < NCOL; hue++) {
        short rgb[3];
        int grey = (hue == 0 || hue == NCOL - 1);
        hsv2rgb(hue_deg[hue], grey ? 0 : 750, 720, rgb);
        pen_hi[hue] = nearest_pen(rgb, sys_pal, npens);
        hsv2rgb(hue_deg[hue], grey ? 0 : 850, 380, rgb);
        pen_lo[hue] = nearest_pen(rgb, sys_pal, npens);
        hsv2rgb(hue_deg[hue], grey ? 0 : 400, 960, rgb);
        pen_top[hue] = nearest_pen(rgb, sys_pal, npens);
    }
    cushion_ok = 1;
    cushions_on = 1;
}

/* category of a node for the filter: 0..11 type, 12 unknown extension, -1 none */
int cat_of(const Node *n)
{
    if (n->isdir || (n->flags & NF_FREE)) return -1;
    return (n->flags & NF_UNKNOWN) ? 12 : n->hue;
}

long dos_days(u32 date)                   /* DOS date -> days, good enough for ages */
{
    long y = 1980 + ((date >> 9) & 0x7F), m = (date >> 5) & 15, d = date & 31;
    return y * 365 + y / 4 + (m ? m - 1 : 0) * 304 / 10 + d;
}

int age_step(const Node *n)
{
    static const long lim[] = { 7, 31, 182, 365, 730, 1825 };
    long age;
    int i;
    if (!n->mtime || !today_days) return NAGE - 1;
    age = (long)today_days - dos_days(n->mtime >> 16);
    for (i = 0; i < 6; i++) if (age <= lim[i]) return i;
    return 6;
}

/* colour number of a cell: -1 free space, -2 hidden by the filter */
static int color_of(const Node *n)
{
    if (n->flags & NF_FREE) return -1;
    if (filter_cat >= 0 && cat_of(n) != filter_cat) return -2;
    if (n->isdir) return 0;
    if (age_mode) return NNAMED + age_step(n);
    return cat_color[n->hue];
}

static void draw_cushion(const Cell *c, int hue)
{
    short pxy[10];
    short x0 = c->x, y0 = c->y;
    short x1 = c->x + c->w - 1, y1 = c->y + c->h - 1;

    vsf_color(vh, pen_hi[hue]);
    pxy[0] = x0; pxy[1] = y0;
    pxy[2] = x1; pxy[3] = y1;
    vr_recfl(vh, pxy);

    if (c->w >= 4 && c->h >= 4) {
        vsl_color(vh, pen_top[hue]);
        pxy[0] = x0 + 1; pxy[1] = y1 - 1;
        pxy[2] = x0 + 1; pxy[3] = y0 + 1;
        pxy[4] = x1 - 1; pxy[5] = y0 + 1;
        v_pline(vh, 3, pxy);

        vsl_color(vh, pen_lo[hue]);
        pxy[0] = x1 - 1; pxy[1] = y0 + 1;
        pxy[2] = x1 - 1; pxy[3] = y1 - 1;
        pxy[4] = x0 + 1; pxy[5] = y1 - 1;
        v_pline(vh, 3, pxy);
    }

    if (c->w >= 6 && c->h >= 6) {
        vsl_color(vh, pen_top[hue]);
        pxy[0] = x0 + 2; pxy[1] = y1 - 2;
        pxy[2] = x0 + 2; pxy[3] = y0 + 2;
        pxy[4] = x1 - 2; pxy[5] = y0 + 2;
        v_pline(vh, 3, pxy);

        vsl_color(vh, pen_lo[hue]);
        pxy[0] = x1 - 2; pxy[1] = y0 + 2;
        pxy[2] = x1 - 2; pxy[3] = y1 - 2;
        pxy[4] = x0 + 2; pxy[5] = y1 - 2;
        v_pline(vh, 3, pxy);
    }

    if (c->w >= 3 && c->h >= 3) {
        vsl_color(vh, 1);
        pxy[0] = x0; pxy[1] = y0;
        pxy[2] = x1; pxy[3] = y0;
        pxy[4] = x1; pxy[5] = y1;
        pxy[6] = x0; pxy[7] = y1;
        pxy[8] = x0; pxy[9] = y0;
        v_pline(vh, 5, pxy);
    }
}

static void draw_flat(const Cell *c, int hue)
{
    short pxy[10];

    if (planes >= 4) {
        vsf_interior(vh, FIS_SOLID);
        vsf_color(vh, flatpen[hue]);
    } else {
        vsf_interior(vh, FIS_PATTERN);
        vsf_style(vh, 1 + (hue % NNAMED) * 2);
        vsf_color(vh, (planes == 2) ? 1 + hue % 3 : 1);
    }
    pxy[0] = c->x; pxy[1] = c->y;
    pxy[2] = c->x + c->w - 1; pxy[3] = c->y + c->h - 1;
    vr_recfl(vh, pxy);

    if (c->w >= 3 && c->h >= 3) {
        vsl_color(vh, 1);
        pxy[4] = pxy[2]; pxy[5] = pxy[3];
        pxy[6] = pxy[0]; pxy[7] = pxy[3];
        pxy[8] = pxy[0]; pxy[9] = pxy[1];
        pxy[2] = pxy[4]; pxy[3] = pxy[1];
        v_pline(vh, 5, pxy);
    }
}

/* free space: white with hatching; filtered out: plain light area */
static void draw_special(const Cell *c, int kind)
{
    short pxy[10];
    pxy[0] = c->x; pxy[1] = c->y;
    pxy[2] = c->x + c->w - 1; pxy[3] = c->y + c->h - 1;
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, kind == -2 && planes >= 4 ? 8 : 0);
    vr_recfl(vh, pxy);
    if (kind == -1) {
        vsf_interior(vh, FIS_HATCH);
        vsf_style(vh, 3);
        vsf_color(vh, planes >= 4 ? 9 : 1);
        vr_recfl(vh, pxy);
    } else if (planes < 4) {
        vsf_interior(vh, FIS_PATTERN);
        vsf_style(vh, 1);
        vsf_color(vh, 1);
        vr_recfl(vh, pxy);
    }
    vsf_interior(vh, FIS_SOLID);
    if (c->w >= 3 && c->h >= 3) {
        vsl_color(vh, planes >= 4 ? 9 : 1);
        pxy[4] = pxy[2]; pxy[5] = pxy[3];
        pxy[6] = pxy[0]; pxy[7] = pxy[3];
        pxy[8] = pxy[0]; pxy[9] = pxy[1];
        pxy[2] = pxy[4]; pxy[3] = pxy[1];
        v_pline(vh, 5, pxy);
    }
}

/* colour box for the legend, drawn like a cell; col < 0: only a frame */
void draw_color_box(const Cell *c, int col)
{
    short pxy[10];
    if (col >= 0) {
        if (cushions_on) { vsf_interior(vh, FIS_SOLID); draw_cushion(c, col); }
        else draw_flat(c, col);
        return;
    }
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    pxy[0] = c->x; pxy[1] = c->y; pxy[2] = c->x + c->w - 1; pxy[3] = c->y + c->h - 1;
    vr_recfl(vh, pxy);
    vsl_color(vh, 1);
    pxy[4] = pxy[2]; pxy[5] = pxy[3];
    pxy[6] = pxy[0]; pxy[7] = pxy[3];
    pxy[8] = pxy[0]; pxy[9] = pxy[1];
    pxy[2] = pxy[4]; pxy[3] = pxy[1];
    v_pline(vh, 5, pxy);
}

static void draw_cell(const Cell *c)
{
    int col = color_of(c->n);
    if (col < 0) draw_special(c, col);
    else if (cushions_on) { vsf_interior(vh, FIS_SOLID); draw_cushion(c, col); }
    else draw_flat(c, col);
}

/* search hit: black frame with a yellow (mono: dashed white) inner frame */
static void draw_mark(const Cell *c)
{
    short pxy[10];
    int k;
    for (k = 0; k < 3; k++) {
        short x0 = c->x + k, y0 = c->y + k, x1 = c->x + c->w - 1 - k, y1 = c->y + c->h - 1 - k;
        if (x1 < x0 || y1 < y0) break;
        vsl_color(vh, k == 0 ? 1 : (planes >= 4 ? 6 : 0));
        vsl_type(vh, (k && planes < 4) ? 3 : 1);
        pxy[0] = x0; pxy[1] = y0; pxy[2] = x1; pxy[3] = y0;
        pxy[4] = x1; pxy[5] = y1; pxy[6] = x0; pxy[7] = y1;
        pxy[8] = x0; pxy[9] = y0;
        v_pline(vh, 5, pxy);
    }
    vsl_type(vh, 1);
}

static void draw_sel(const Cell *c)
{
    short pxy[10];
    int inset;
    for (inset = 0; inset < 2; inset++) {
        short x0 = c->x + inset, y0 = c->y + inset;
        short x1 = c->x + c->w - 1 - inset, y1 = c->y + c->h - 1 - inset;
        if (x1 < x0 || y1 < y0) break;
        vsl_color(vh, inset == 0 ? 1 : 0);
        pxy[0] = x0; pxy[1] = y0; pxy[2] = x1; pxy[3] = y0;
        pxy[4] = x1; pxy[5] = y1; pxy[6] = x0; pxy[7] = y1;
        pxy[8] = x0; pxy[9] = y0;
        v_pline(vh, 5, pxy);
    }
}

/* The status bar is white, and both lines are always drawn as full-width strings padded
 * with blanks in replace mode: new text simply overwrites the old one in a single pass.
 * A change of the text (mouse over the next cell) draws only the lines that changed,
 * directly into the window, without clearing anything first - so nothing flickers. */
static char bar_drawn[2][PATHLEN + 64];          /* what is on screen now */

/* copies txt into dst (maxc characters), cut at the front ("...tail") if too long */
static void fit_front(char *dst, const char *txt, int maxc)
{
    int len = (int)strlen(txt);
    if (maxc <= 0) { dst[0] = 0; return; }
    if (len > maxc) {
        if (maxc <= 3) { dst[0] = 0; return; }
        strcpy(dst, "...");
        strcpy(dst + 3, txt + len - (maxc - 3));
    } else
        strcpy(dst, txt);
}

/* the two lines exactly maxc characters wide; returns maxc */
static int bar_compose(char l[2][PATHLEN + 64])
{
    GRECT b;
    int maxc, rl, room, i, len;
    bar_rect(&b);
    maxc = (b.g_w - cw) / cw;
    if (maxc > PATHLEN + 60) maxc = PATHLEN + 60;
    if (maxc <= 0) { l[0][0] = l[1][0] = 0; return 0; }
    rl = (int)strlen(status_r);
    if (rl > maxc) rl = 0;                              /* window too narrow: drop the timing */
    room = maxc - (rl ? rl + 2 : 0);
    fit_front(l[0], status_l, room);
    fit_front(l[1], status_l2, maxc);
    for (i = 0; i < 2; i++) {
        for (len = (int)strlen(l[i]); len < maxc; len++) l[i][len] = ' ';
        l[i][maxc] = 0;
    }
    if (rl) memcpy(l[0] + maxc - rl, status_r, rl);
    return maxc;
}

static void bar_line(const GRECT *b, int i, const char *txt)
{
    v_gtext(vh, (short)(b->g_x + cw / 2), (short)(b->g_y + 3 + i * (ch + 2)), (char *)txt);
}

/* status bar at the bottom of the work area; clip = pxy of the current redraw rectangle */
static void draw_bar(const short *clip)
{
    GRECT b;
    short pxy[4], d;
    char l[2][PATHLEN + 64];

    bar_rect(&b);
    if (b.g_w <= 0 || b.g_y > clip[3] || b.g_y + b.g_h - 1 < clip[1]) return;

    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    pxy[0] = b.g_x; pxy[1] = b.g_y;
    pxy[2] = b.g_x + b.g_w - 1; pxy[3] = b.g_y + b.g_h - 1;
    vr_recfl(vh, pxy);
    vsl_color(vh, 1);
    pxy[3] = pxy[1];
    v_pline(vh, 2, pxy);

    if (bar_compose(l) > 0) {
        vswr_mode(vh, MD_REPLACE);
        vst_color(vh, 1);
        vst_alignment(vh, 0, 5, &d, &d);                /* left, top */
        bar_line(&b, 0, l[0]);
        bar_line(&b, 1, l[1]);
        vst_alignment(vh, 0, 0, &d, &d);
    }
    memcpy(bar_drawn, l, sizeof bar_drawn);
}

/* new status text: overwrite only the lines that changed, in every visible part of the
 * window (rectangle list), with the screen locked */
static void bar_update(void)
{
    GRECT b, r, g;
    short pxy[4], d;
    char l[2][PATHLEN + 64];
    int i, changed[2];

    if (!mainwin || work.g_w <= 0 || (mainwin->status & WS_ICONIFY)) return;
    bar_rect(&b);
    if (bar_compose(l) <= 0) return;
    for (i = 0; i < 2; i++) changed[i] = strcmp(l[i], bar_drawn[i]) != 0;
    if (!changed[0] && !changed[1]) return;

    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0L);
    vswr_mode(vh, MD_REPLACE);
    vst_color(vh, 1);
    vst_alignment(vh, 0, 5, &d, &d);
    wind_get(mainwin->handle, WF_FIRSTXYWH, &r.g_x, &r.g_y, &r.g_w, &r.g_h);
    while (r.g_w && r.g_h) {
        for (i = 0; i < 2; i++) {
            if (!changed[i]) continue;
            g.g_x = b.g_x; g.g_y = b.g_y + 3 + i * (ch + 2); g.g_w = b.g_w; g.g_h = ch;
            if (!rc_intersect(&r, &g)) continue;
            pxy[0] = g.g_x; pxy[1] = g.g_y; pxy[2] = g.g_x + g.g_w - 1; pxy[3] = g.g_y + g.g_h - 1;
            vs_clip(vh, 1, pxy);
            bar_line(&b, i, l[i]);
        }
        wind_get(mainwin->handle, WF_NEXTXYWH, &r.g_x, &r.g_y, &r.g_w, &r.g_h);
    }
    vs_clip(vh, 0, pxy);
    vst_alignment(vh, 0, 0, &d, &d);
    graf_mouse(M_ON, 0L);
    wind_update(END_UPDATE);
    memcpy(bar_drawn, l, sizeof bar_drawn);
}

/* dashed outline around the folder that contains the selected file (not for the folder
 * that fills the whole view) */
static void draw_outline(const Node *dir)
{
    const Cell *f;
    short pxy[10];
    int k;
    if (!dir || dir == view_root || !(f = find_frame(dir)) || f->w < 4 || f->h < 4) return;
    for (k = 0; k < 2; k++) {
        short x0 = f->x + k, y0 = f->y + k, x1 = f->x + f->w - 1 - k, y1 = f->y + f->h - 1 - k;
        vsl_type(vh, k ? 1 : 5);                          /* outer dashed black, inner white */
        vsl_color(vh, k ? 0 : 1);
        pxy[0] = x0; pxy[1] = y0; pxy[2] = x1; pxy[3] = y0;
        pxy[4] = x1; pxy[5] = y1; pxy[6] = x0; pxy[7] = y1;
        pxy[8] = x0; pxy[9] = y0;
        v_pline(vh, 5, pxy);
    }
    vsl_type(vh, 1);
}

/* redraw only the 2 pixel edges of a folder outline (old/new selection) */
void redraw_outline(const Node *dir)
{
    const Cell *f;
    GRECT g;
    if (!dir || dir == view_root || !(f = find_frame(dir))) return;
    g.g_x = f->x; g.g_y = f->y; g.g_w = f->w; g.g_h = 2;           post_redraw(&g);
    g.g_y = f->y + f->h - 2;                                       post_redraw(&g);
    g.g_y = f->y; g.g_w = 2; g.g_h = f->h;                         post_redraw(&g);
    g.g_x = f->x + f->w - 2;                                       post_redraw(&g);
}

/* iconified window: a small treemap as the icon */
void __CDECL on_icondraw(WINDOW *win, short buff[8])
{
    static const short box[5][5] = {                 /* x, y, w, h in % and colour */
        {  0,  0, 55, 100, RED }, { 55,  0, 45, 55, BLUE }, { 55, 55, 25, 45, GREEN },
        { 80, 55, 20, 25, YELLOW }, { 80, 80, 20, 20, CYAN } };
    short x, y, w, h, pxy[4], i;
    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    vswr_mode(vh, MD_REPLACE);
    vsf_perimeter(vh, 0);
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, WHITE);
    pxy[0] = x; pxy[1] = y; pxy[2] = x + w - 1; pxy[3] = y + h - 1;
    v_bar(vh, pxy);
    x += 4; y += 4; w -= 8; h -= 8;
    if (w < 8 || h < 8) return;
    vsf_perimeter(vh, 1);
    for (i = 0; i < 5; i++) {
        if (planes >= 4) { vsf_interior(vh, FIS_SOLID); vsf_color(vh, box[i][4]); }
        else             { vsf_interior(vh, FIS_PATTERN); vsf_style(vh, (short)(2 + i)); vsf_color(vh, BLACK); }
        pxy[0] = x + (short)((long)w * box[i][0] / 100);
        pxy[1] = y + (short)((long)h * box[i][1] / 100);
        pxy[2] = x + (short)((long)w * (box[i][0] + box[i][2]) / 100) - 1;
        pxy[3] = y + (short)((long)h * (box[i][1] + box[i][3]) / 100) - 1;
        v_bar(vh, pxy);
    }
    vsf_perimeter(vh, 0);
}

void __CDECL evnt_draw(WINDOW *win, short buff[8])
{
    GRECT clip;
    short pxy[4];
    long i;
    clock_t t0;

    clip.g_x = buff[4];
    clip.g_y = buff[5];
    clip.g_w = buff[6];
    clip.g_h = buff[7];

    vh = win->graf->handle;
    if (clip.g_w <= 0 || clip.g_h <= 0) return;
    t0 = clock();

    pxy[0] = clip.g_x; pxy[1] = clip.g_y;
    pxy[2] = clip.g_x + clip.g_w - 1; pxy[3] = clip.g_y + clip.g_h - 1;
    vs_clip(vh, 1, pxy);

    vswr_mode(vh, 1);
    vsf_perimeter(vh, 0);
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    vr_recfl(vh, pxy);
    vsl_type(vh, 1);
    vsl_width(vh, 1);

    if (ncells == 0) {
        vst_color(vh, 1);
        if (scanning || layout_pending)
            ;
        else if (view_root)
            v_gtext(vh, work.g_x + cw, work.g_y + MENU_H + BAR_H + 2 * ch, L("(leer)", "(empty)"));
        else
            v_gtext(vh, work.g_x + cw, work.g_y + MENU_H + BAR_H + 2 * ch,
                    L("Datei > " "\231" "ffnen: Laufwerk oder Ordner w" "\204" "hlen",
                      "File > Open: choose a drive or folder"));
    }

    if (cushions_on) vsf_interior(vh, FIS_SOLID);
    if (pxy[1] >= work.g_y + work.g_h - STATUS_H || pxy[3] < work.g_y + MENU_H + BAR_H)
        i = ncells;                                      /* only a bar: skip the cells */
    else i = 0;
    for (; i < ncells; i++) {
        const Cell *c = &cells[i];
        if (c->x > pxy[2] || c->y > pxy[3] ||
            c->x + c->w - 1 < pxy[0] || c->y + c->h - 1 < pxy[1])
            continue;
        draw_cell(c);
        if (c->n->flags & (NF_MATCH | NF_HASMATCH)) draw_mark(c);
        if (c->n == sel) draw_sel(c);
    }

    draw_outline(sel ? sel->parent : NULL);
    draw_pathbar(pxy);
    draw_menubar(pxy);
    draw_bar(pxy);
    vs_clip(vh, 0, pxy);
    t_draw += clock() - t0;
}

void update_title(void)
{
    char path[PATHLEN], sz[40];
    if (view_root) {
        u64 used = view_root->size;
        if (free_node && free_node->parent == view_root) used -= free_node->size;
        build_path(view_root, path, sizeof path);
        fmt_size(used, sz);
        if (free_node && free_node->parent == view_root) {
            char fs[24];
            fmt_size(free_node->size, fs);
            strcat(sz, L(", frei ", ", free "));
            strcat(sz, fs);
        }
        if (scanning) snprintf(title, sizeof title, " %s: %s ", APPNAME, path);
        else {
            u32 f = 0, d = 0;                    /* counts of the current view (zoom!) */
            count_tree(view_root, &f, &d);
            snprintf(title, sizeof title, L(" %s: %s  (%s, %lu Dateien, %lu Ordner)%s%s ",
                                            " %s: %s  (%s, %lu files, %lu folders)%s%s "),
                     APPNAME, path, sz, f, d,
                     oom ? L("  [unvollst" AE "ndig]", "  [incomplete]") : "",
                     cells_full ? L("  [Anzeige begrenzt]", "  [display limited]") : "");
        }
    } else
        snprintf(title, sizeof title, " %s ", APPNAME);
    if (mainwin) WindSetStr(mainwin, WF_NAME, title);
}

/* the two status lines for an entry, like gdmap: line 1 = the folder (or file) directly
 * in the current view that contains it, line 2 = the entry with its path from there */
static void node_lines(const Node *n, char *l1, char *l2, size_t cap)
{
    char sz[40], path[PATHLEN], tpath[PATHLEN];
    const Node *top = n;

    if (n->flags & NF_FREE) {
        fmt_size(n->size, sz);
        snprintf(l1, cap, L("%9s  Freier Speicher auf %s (%lu %%)", "%9s  Free space on %s (%lu %%)"),
                 sz, root->name, (unsigned long)(root->size ? n->size * 100 / root->size : 0));
        l2[0] = 0;
        return;
    }
    if (n == view_root || !is_under(n, view_root)) {  /* not inside the view: full path */
        fmt_size(n->size, sz);
        build_path(n, path, sizeof path);
        snprintf(l1, cap, "%9s  %s", sz, path);
        l2[0] = 0;
        return;
    }
    while (top->parent != view_root) top = top->parent;
    fmt_size(top->size, sz);
    snprintf(l1, cap, "%9s  %s%s", sz, top->name, top->isdir && top != n ? "\\" : "");
    if (!build_path(n, path, sizeof path)) { snprintf(l2, cap, "%9s  %s", "", n->name); return; }
    if (top == n) {                                 /* directly in the view: full path */
        snprintf(l2, cap, "%9s  %s", "", path);
        return;
    }
    fmt_size(n->size, sz);
    if (build_path(top, tpath, sizeof tpath) && strlen(path) > strlen(tpath))
        snprintf(l2, cap, "%9s  %s", sz, path + strlen(tpath) + 1);
    else
        snprintf(l2, cap, "%9s  %s", sz, path);
}

void update_info(void)
{
    char path[PATHLEN], sz[40];
    char *out = status_l;
    size_t cap = sizeof status_l;
    const Node *n = hover ? hover : sel;            /* entry under the mouse, else selection */

    status_l2[0] = 0;
    if (scanning)
        snprintf(out, cap, L("Scanne: %lu Dateien, %lu Ordner   (Esc = Abbruch)",
                             "Scanning: %lu files, %lu folders   (Esc = cancel)"),
                 n_files, n_dirs);
    else if (status_msg[0]) {
        snprintf(out, cap, "%s", status_msg);
        if (n && !(n->flags & NF_FREE) && build_path(n, path, sizeof path)) {
            fmt_size(n->size, sz);
            snprintf(status_l2, sizeof status_l2, "%9s  %s", sz, path);
        }
    } else if (n)
        node_lines(n, out, status_l2, cap);
    else if (view_root) {
        snprintf(out, cap, L("%lu Dateien, %lu Ordner   (Scan %lu.%lu s%s)",
                             "%lu files, %lu folders   (scan %lu.%lu s%s)"), n_files, n_dirs,
                 (unsigned long)(scan_ticks / 200), (unsigned long)(scan_ticks % 200 / 20),
                 scan_aborted ? L(", abgebrochen - unvollst" AE "ndig", ", cancelled - incomplete") : "");
        if (oom)
            snprintf(status_l2, sizeof status_l2, "%s", L("Speicher voll - Ergebnis unvollst" AE "ndig",
                                                          "Out of memory - result incomplete"));
    } else
        snprintf(out, cap, "%s", L("Kein Ordner gew" AE "hlt", "No folder chosen"));

    /* timing (key T) goes to the right part, so the file name stays visible */
    status_r[0] = 0;
    if (show_timing && view_root && !scanning) {
        char a[12], b[12], c[12], d[12];
        fmt_ticks(scan_ticks, a); fmt_ticks(t_sort, b);
        fmt_ticks(t_layout, c);   fmt_ticks(t_draw, d);
        snprintf(status_r, sizeof status_r, L("Scan %s  Sort %s  Layout %s  Zeichnen %s s  (%ld)",
                                              "Scan %s  Sort %s  Layout %s  Draw %s s  (%ld)"),
                 a, b, c, d, ncells);
    }

    bar_update();
}
