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
/* legend.c - legend window: file types (or age steps) of the current view with colour,
 * number of files, size and share. Its own small window, so the main window keeps its
 * size; it fits its height to the number of lines. A click on a type sets the filter. */
#include "dxmap.h"

#define LG_MAX  (NCAT > NAGE ? NCAT : NAGE)
#define LG_NAME 20                               /* width of the name column */

typedef struct { int key; u32 n; u64 sz; } LgRow;  /* key = file type or age step */

int   legend_on;                                 /* open (DXMAP.INF "legend=on,x,y") */
short legend_pos[2];                             /* last position, 0,0 = none yet */

static WINDOW *lgwin;
static LgRow   rows[LG_MAX];
static int     nrows, lg_age, lg_counts;
static u32     tot_n;
static u64     tot_sz;
static char    lg_title[40];

static const char *age_de[NAGE] = {
    "bis 1 Woche", "bis 1 Monat", "bis 6 Monate", "bis 1 Jahr", "bis 2 Jahre",
    "bis 5 Jahre", AE "lter", "ohne Datum" };
static const char *age_en[NAGE] = {
    "up to 1 week", "up to 1 month", "up to 6 months", "up to 1 year", "up to 2 years",
    "up to 5 years", "older", "no date" };

#define LG_KIND  (NAME | CLOSER | MOVER | ((app.aes4 & AES4_SMALLER) ? SMALLER : 0))
#define LG_RH    (ch + 2)                        /* line height (room for the colour box) */

static void lg_count(const Node *d, u32 *n, u64 *sz)
{
    const Node *c;
    for (c = d->child; c; c = c->next) {
        int k;
        if (c->isdir) { lg_count(c, n, sz); continue; }
        if (c->flags & NF_FREE) continue;
        k = lg_age ? age_step(c) : cat_of(c);
        if (k < 0 || k >= LG_MAX) continue;
        n[k]++;
        sz[k] += c->size;
    }
}

static void lg_compute(void)
{
    u32 n[LG_MAX];
    u64 sz[LG_MAX];
    int i, j, cnt;

    lg_age = age_mode;
    cnt = lg_age ? NAGE : NCAT;
    memset(n, 0, sizeof n);
    memset(sz, 0, sizeof sz);
    nrows = 0; tot_n = 0; tot_sz = 0;
    if (view_root && !scanning) lg_count(view_root, n, sz);
    for (i = 0; i < cnt; i++) {
        if (!n[i]) continue;
        for (j = nrows; j > 0 && rows[j - 1].sz < sz[i]; j--) rows[j] = rows[j - 1];   /* by size */
        rows[j].key = i; rows[j].n = n[i]; rows[j].sz = sz[i];
        nrows++;
        tot_n += n[i]; tot_sz += sz[i];
    }
    strcpy(lg_title, lg_age ? L(" Legende: Alter ", " Legend: age ") : L(" Legende ", " Legend "));
}

/* work area size: lines + total; the number column only if the screen is wide enough */
static void lg_size(short *w, short *h)
{
    lg_counts = app.w / cw >= 60;
    *w = (short)((3 + LG_NAME + 1 + (lg_counts ? 7 : 0) + 9 + 1 + 4 + 1) * cw);
    *h = (short)(((nrows ? nrows : 1) + 1) * LG_RH + 4);
}

/* fit the window height to the lines, keeping its position */
static void lg_fit(void)
{
    short x, y, w, h, ww, wh, d, ow, oh;
    if (!lgwin || (lgwin->status & WS_ICONIFY)) return;
    lg_size(&ww, &wh);
    wind_calc(WC_BORDER, LG_KIND, 0, 0, ww, wh, &d, &d, &ow, &oh);
    WindGet(lgwin, WF_CURRXYWH, &x, &y, &w, &h);
    if (w != ow || h != oh) WindSet(lgwin, WF_CURRXYWH, x, y, ow, oh);
}

static void lg_line(char *buf, const char *name, u32 n, u64 sz)
{
    char s[40], nm[LG_NAME + 1];
    strncpy(nm, name, LG_NAME); nm[LG_NAME] = 0;
    fmt_size(sz, s);
    if (lg_counts)
        sprintf(buf, "%-*s %6lu %9s %3lu%%", LG_NAME, nm, (unsigned long)n, s,
                (unsigned long)(tot_sz ? sz * 100 / tot_sz : 0));
    else
        sprintf(buf, "%-*s %9s %3lu%%", LG_NAME, nm, s,
                (unsigned long)(tot_sz ? sz * 100 / tot_sz : 0));
}

static void __CDECL lg_draw(WINDOW *win, short buff[8])
{
    short x, y, w, h, pxy[4], d;
    char buf[80];
    int i;

    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    if (buff[6] <= 0 || buff[7] <= 0) return;
    pxy[0] = buff[4]; pxy[1] = buff[5];
    pxy[2] = buff[4] + buff[6] - 1; pxy[3] = buff[5] + buff[7] - 1;
    vh = win->graf->handle;
    vs_clip(vh, 1, pxy);
    vswr_mode(vh, MD_REPLACE);
    vsf_perimeter(vh, 0);
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    vr_recfl(vh, pxy);
    vst_alignment(vh, 0, 5, &d, &d);
    y += 2;

    if (!nrows) {
        vswr_mode(vh, MD_TRANS);
        vst_color(vh, 1);
        v_gtext(vh, (short)(x + cw), y, scanning ? L("(Scan l" AE "uft)", "(scanning)")
                                       : view_root ? L("(keine Dateien)", "(no files)")
                                                   : L("(kein Ordner)", "(no folder)"));
    }
    for (i = 0; i < nrows; i++) {
        short ry = (short)(y + i * LG_RH);
        int hl = !lg_age && rows[i].key == filter_cat;      /* active filter: inverted */
        Cell c;
        if (hl) {
            vsf_interior(vh, FIS_SOLID);
            vsf_color(vh, 1);
            pxy[0] = x; pxy[1] = ry - 1; pxy[2] = x + w - 1; pxy[3] = ry + LG_RH - 2;
            vr_recfl(vh, pxy);
        }
        c.x = (short)(x + cw / 2); c.y = (short)(ry + 1); c.w = (short)(2 * cw); c.h = (short)(ch - 2);
        c.n = NULL;
        if (lg_age)                    draw_color_box(&c, NNAMED + rows[i].key);
        else if (rows[i].key < NNAMED) draw_color_box(&c, cat_color[rows[i].key]);
        else                           draw_color_box(&c, -1);      /* unknown: colour by name */
        lg_line(buf, lg_age ? L(age_de[rows[i].key], age_en[rows[i].key]) : cat_name[rows[i].key],
                rows[i].n, rows[i].sz);
        vswr_mode(vh, MD_TRANS);
        vst_color(vh, hl ? 0 : 1);
        v_gtext(vh, (short)(x + cw / 2 + 3 * cw), ry, buf);
        vswr_mode(vh, MD_REPLACE);
    }
    if (nrows) {
        short ry = (short)(y + nrows * LG_RH + 1);
        vsl_color(vh, 1);
        vsl_type(vh, 1);
        pxy[0] = x + cw / 2; pxy[1] = pxy[3] = ry - 2; pxy[2] = x + w - 1 - cw / 2;
        v_pline(vh, 2, pxy);
        lg_line(buf, L("Gesamt", "Total"), tot_n, tot_sz);
        vswr_mode(vh, MD_TRANS);
        vst_color(vh, 1);
        v_gtext(vh, (short)(x + cw / 2 + 3 * cw), ry, buf);
    }
    vst_alignment(vh, 0, 0, &d, &d);
    vswr_mode(vh, MD_REPLACE);
    vs_clip(vh, 0, pxy);
}

static void lg_redraw(void)
{
    GRECT g;
    if (!lgwin) return;
    WindGet(lgwin, WF_WORKXYWH, &g.g_x, &g.g_y, &g.g_w, &g.g_h);
    EvntRedrawGrect(lgwin, &g);
}

/* click on a file type: filter to it, again on the same one (or on the total): filter off */
static void __CDECL lg_click(WINDOW *win, short buff[8])
{
    short x, y, w, h, d, mb = buff[5] ? buff[5] : evnt.mbut;
    int r;
    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    if (mb & 2) return;                                   /* left button only */
    do graf_mkstate(&d, &d, &mb, &d); while (mb);        /* one click = one action */
    if (lg_age || scanning || !root) return;
    r = (buff[4] - y - 2) / LG_RH;
    if (r < 0) return;
    if (r >= nrows) { if (filter_cat >= 0) set_filter(-1); return; }
    set_filter(filter_cat == rows[r].key ? -1 : rows[r].key);
}

static void remember_legend(WINDOW *win)
{
    short x, y, w, h;
    if (win->status & WS_ICONIFY) WindGet(win, WF_UNICONIFY, &x, &y, &w, &h);
    else                          WindGet(win, WF_CURRXYWH, &x, &y, &w, &h);
    legend_pos[0] = x; legend_pos[1] = y;
}

static void __CDECL lg_destroy(WINDOW *win, short buff[8])
{
    remember_legend(win);
    lgwin = NULL;
    legend_on = 0;
    menu_check(M_LEGEND, 0);
}

/* new numbers: view changed, scan, file operation, filter, colours, colour by age, language */
void legend_refresh(void)
{
    if (!lgwin) return;
    lg_compute();
    WindSetStr(lgwin, WF_NAME, lg_title);
    lg_fit();
    lg_redraw();
}

/* at exit: is the legend open, and where (for DXMAP.INF) */
void legend_remember(void)
{
    if (lgwin) remember_legend(lgwin);
}

static void legend_open(void)
{
    WINDOW *w;
    short ww, wh, d, ow, oh, x, y;
    if (lgwin) { WindSet(lgwin, WF_TOP, 0, 0, 0, 0); return; }
    w = WindCreate(LG_KIND, app.x, app.y, app.w, app.h);
    if (!w) return;
    lgwin = w;
    lg_compute();
    WindSetStr(w, WF_NAME, lg_title);
    WindSetStr(w, WF_ICONTITLE, (char *)L("Legende", "Legend"));
    EvntAttach(w, WM_REDRAW,   lg_draw);
    EvntAttach(w, WM_ICONDRAW, on_icondraw);
    EvntAttach(w, WM_XBUTTON,  lg_click);
    EvntAttach(w, WM_XKEYBD,   on_key);              /* shortcuts work here too */
    EvntAdd(w, WM_DESTROY, lg_destroy, EV_TOP);
    lg_size(&ww, &wh);
    wind_calc(WC_BORDER, LG_KIND, 0, 0, ww, wh, &d, &d, &ow, &oh);
    if (ow > app.w) ow = app.w;
    x = (short)(app.x + app.w - ow - 8);             /* default: top right */
    y = (short)(app.y + 8);
    if (legend_pos[0] >= app.x && legend_pos[1] >= app.y &&
        legend_pos[0] + 4 * cw <= app.x + app.w && legend_pos[1] + ch <= app.y + app.h) {
        x = legend_pos[0]; y = legend_pos[1];        /* where it was last time */
    }
    WindOpen(w, x, y, ow, oh);
    legend_on = 1;
    menu_check(M_LEGEND, 1);
}

void legend_toggle(void)
{
    if (lgwin) ApplWrite(_AESapid, WM_DESTROY, lgwin->handle, 0, 0, 0, 0);
    else       legend_open();
}

/* at start: open it again if it was open at the end of the last session */
void legend_restore(void)
{
    if (legend_on) { legend_on = 0; legend_open(); }
}
