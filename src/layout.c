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
/* layout.c - squarified treemap layout: cells and folder frames */
#include "dxmap.h"

#define WT(n) ((u32)((n)->size >> shift))

static void add_cell(Node *n, short x, short y, short w, short h);
static void add_frame(Node *n, short x, short y, short w, short h);
static void place(Node *n, short x, short y, short w, short h);
static void layout_dir(Node *d, short x, short y, short w, short h);

static void add_cell(Node *n, short x, short y, short w, short h)
{
    if (ncells >= capcells) {
        long ncap = capcells + 1024;
        Cell *nc;
        if (ncells >= MAXCELLS) { cells_full = 1; return; }
        nc = (Cell *)realloc(cells, ncap * sizeof(Cell));
        if (!nc) { cells_full = 1; return; }
        cells = nc; capcells = ncap;
    }
    cells[ncells].x = x; cells[ncells].y = y;
    cells[ncells].w = w; cells[ncells].h = h;
    cells[ncells].n = n;
    ncells++;
}

static void add_frame(Node *n, short x, short y, short w, short h)
{
    if (nframes >= capframes) {
        long ncap = capframes + 256;
        Cell *nf = (Cell *)realloc(frames, ncap * sizeof(Cell));
        if (!nf) return;                                 /* only cosmetic, so just skip */
        frames = nf; capframes = ncap;
    }
    frames[nframes].x = x; frames[nframes].y = y;
    frames[nframes].w = w; frames[nframes].h = h;
    frames[nframes].n = n;
    nframes++;
}

const Cell *find_frame(const Node *n)
{
    long i;
    if (!n) return NULL;
    for (i = 0; i < nframes; i++) if (frames[i].n == n) return &frames[i];
    return NULL;
}

static void place(Node *n, short x, short y, short w, short h)
{
    if (w <= 0 || h <= 0) return;
    if (n->isdir) {
        if (w < min_px || h < min_px) { add_cell(n, x, y, w, h); return; }   /* too small: one cell */
        add_frame(n, x, y, w, h);
        if (show_dirs && w >= 10 && h >= 10) { x++; y++; w -= 2; h -= 2; }
        layout_dir(n, x, y, w, h);
    } else
        add_cell(n, x, y, w, h);
}

static void layout_dir(Node *d, short x, short y, short w, short h)
{
    Node *c, *p, *q;
    u32 R = 0;
    int shift = 0;
    u64 total;

    if (w <= 0 || h <= 0 || !d->child || d->size == 0) return;

    total = d->size;
    while ((total >> shift) > 0xFFFFFFUL) shift++;
    for (c = d->child; c && WT(c) > 0; c = c->next) R += WT(c);

    c = d->child;
    while (c && WT(c) > 0 && R > 0 && w > 0 && h > 0) {
        if (w < min_px || h < min_px) {          /* remaining strip too thin: lump the rest */
            add_cell(d, x, y, w, h);
            break;
        }
        u64  A    = (u64)(u32)w * (u32)h;
        long side = (w >= h) ? h : w;
        long len  = (w >= h) ? w : h;
        u64  k    = (A << 16) / R;
        u64  sq   = (u64)side * (u64)side;
        u64  S = 0, amax = 0, worst_prev = 0;
        u32  Wsum = 0;
        int  n = 0, i;
        long t, pos;
        u64  cum;

        for (p = c; p && WT(p) > 0; p = p->next) {
            u64 a = ((u64)WT(p) * k) >> 16;
            u64 S2, w1, w2, worst;
            if (a < 1) a = 1;
            S2 = S + a;
            if (n == 0) amax = a;
            w1 = (sq * amax * 256) / (S2 * S2);
            w2 = (S2 * S2 * 256) / (sq * a);
            worst = (w1 > w2) ? w1 : w2;
            if (n > 0 && worst > worst_prev) break;
            S = S2; worst_prev = worst; Wsum += WT(p); n++;
        }

        if (!p || WT(p) == 0) t = len;
        else {
            t = ((long)S + side / 2) / side;
            if (t < 1) t = 1;
            if (t > len) t = len;
        }
        if (t < min_px) {                        /* row thinner than the minimum: all that is */
            add_cell(d, x, y, w, h);             /* left in this folder is crumbs, one cell   */
            break;
        }

        pos = 0; cum = 0;
        for (i = 0, q = c; i < n; i++, q = q->next) {
            u64 a = ((u64)WT(q) * k) >> 16;
            long end;
            if (a < 1) a = 1;
            cum += a;
            end = (i == n - 1) ? side : (long)((cum * (u64)side) / S);
            if (end > pos) {
                if (w >= h) place(q, x, (short)(y + pos), (short)t, (short)(end - pos));
                else        place(q, (short)(x + pos), y, (short)(end - pos), (short)t);
                pos = end;
            }
        }

        if (w >= h) { x += (short)t; w -= (short)t; }
        else        { y += (short)t; h -= (short)t; }
        R -= Wsum;
        c = p;
    }
}

void relayout(void)
{
    clock_t t0 = clock();
    ncells = 0; cells_full = 0; nframes = 0;
    layout_pending = 0;
    if (!mainwin) return;
    WindGet(mainwin, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
    hover_reset();                                        /* cells are rebuilt */
    if (view_root && work.g_h > MENU_H + BAR_H + STATUS_H) /* menu + path bar on top, status at bottom */
        layout_dir(view_root, work.g_x, (short)(work.g_y + MENU_H + BAR_H), work.g_w,
                   (short)(work.g_h - MENU_H - BAR_H - STATUS_H));
    t_layout = clock() - t0;
    t_draw = 0;
}
