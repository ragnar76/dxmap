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
/* dup.c - duplicate files of the current view, and their result window.
 *
 * Sifted in stages from cheap to expensive, like fdupes/jdupes do, so that only real
 * suspects are read completely:
 *   1. same size        - from the scan, costs nothing; unique sizes drop out
 *   2. same beginning   - CRC32 of the first 4 KB, one read per file
 *   3. same content     - CRC32 of the whole file
 *   4. confirmation     - byte by byte against the first file of the group, so a CRC
 *                         collision can never produce a false duplicate
 * Under MiNT, hard links (same device and inode) are one file, not duplicates. */
#include "dxmap.h"

#define DUP_MIN   1024L                  /* smaller files are left out */
#define DUP_WARN  (2048L * 1024L)        /* ask first above this many candidate bytes */
#define DUP_HEAD  4096L                  /* stage 2 reads this much */

typedef struct { Node *n; u32 head, full; int bad; } DupF;
typedef struct { u64 size; long first; int cnt; } DupG;
typedef struct { Node *n; long grp; } DupRow;   /* n == NULL: group header (grp >= 0) or summary */

static Node  **mem;                      /* members of all groups, group by group */
static long    nmem, capmem;
static DupG   *grp;
static long    ngrp, capgrp;
static DupRow *rows;
static long    nrows, caprows;
static Node   *dup_root;                 /* tree the result belongs to */
static Node   *dup_view;                 /* folder that was searched */
static u64     dup_waste;
static int     dup_cancelled;
static WINDOW *dupwin;
static Node   *dup_cur;                  /* highlighted line */
static char    dup_title[48];

long           tree_gen;
static long    dup_gen;                 /* tree_gen the result was last checked at */
static char   *buf1, *buf2;
static long    bufsz;
static clock_t dup_last;
static long    dup_done, dup_todo;
static int     dup_stage;

/* ---- CRC32 (the zip/PNG polynomial), table driven ---------------------------------- */
static u32 crc_tab[256];

static void crc_init(void)
{
    u32 c;
    int i, k;
    if (crc_tab[1]) return;
    for (i = 0; i < 256; i++) {
        c = (u32)i;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
        crc_tab[i] = c;
    }
}

static u32 crc_add(u32 c, const unsigned char *p, long n)
{
    while (n-- > 0) c = crc_tab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}

/* ---- progress and cancel -------------------------------------------------------------- */
static int dup_progress(void)
{
    if ((clock_t)(clock() - dup_last) < 50) return 0;
    dup_last = clock();
    snprintf(status_msg, sizeof status_msg,
             L("Doppelte suchen: Stufe %d, %ld von %ld  (Esc = Abbruch)",
               "Finding duplicates: stage %d, %ld of %ld  (Esc = cancel)"), dup_stage, dup_done, dup_todo);
    update_info();
    if (esc_pressed()) dup_cancelled = 1;
    return dup_cancelled;
}

/* CRC32 of the first max bytes (max < 0: all); 0 = ok */
static int file_crc(const Node *n, long max, u32 *crc)
{
    char path[PATHLEN];
    long h, r, want;
    u32 c = 0xFFFFFFFFUL;
    if (!build_path(n, path, sizeof path)) return -1;
    h = Fopen(path, 0);
    if (h < 0) return -1;
    for (;;) {
        want = bufsz;
        if (max >= 0 && want > max) want = max;
        if (want <= 0) break;
        r = Fread((short)h, want, buf1);
        if (r < 0) { Fclose((short)h); return -1; }
        if (r == 0) break;
        c = crc_add(c, (unsigned char *)buf1, r);
        if (max >= 0) max -= r;
        if (dup_progress()) break;
    }
    Fclose((short)h);
    *crc = c ^ 0xFFFFFFFFUL;
    return dup_cancelled ? -1 : 0;
}

/* byte for byte: 1 equal, 0 different or error */
static int files_equal(const Node *a, const Node *b)
{
    char pa[PATHLEN], pb[PATHLEN];
    long ha, hb, ra, rb;
    int eq = 1;
    if (!build_path(a, pa, sizeof pa) || !build_path(b, pb, sizeof pb)) return 0;
    if ((ha = Fopen(pa, 0)) < 0) return 0;
    if ((hb = Fopen(pb, 0)) < 0) { Fclose((short)ha); return 0; }
    for (;;) {
        ra = Fread((short)ha, bufsz, buf1);
        rb = Fread((short)hb, bufsz, buf2);
        if (ra != rb || ra < 0) { eq = 0; break; }
        if (ra == 0) break;
        if (memcmp(buf1, buf2, ra)) { eq = 0; break; }
        if (dup_progress()) { eq = 0; break; }
    }
    Fclose((short)ha);
    Fclose((short)hb);
    return eq;
}

/* ---- collecting and grouping ------------------------------------------------------------ */
static void collect(Node *d, Node **v, long *n)
{
    Node *c;
    for (c = d->child; c; c = c->next) {
        if (c->isdir) collect(c, v, n);
        else if (!(c->flags & NF_FREE) && c->size >= DUP_MIN) v[(*n)++] = c;
    }
}

static void count_files(const Node *d, long *n)
{
    const Node *c;
    for (c = d->child; c; c = c->next) {
        if (c->isdir) count_files(c, n);
        else if (!(c->flags & NF_FREE) && c->size >= DUP_MIN) (*n)++;
    }
}

static int cmp_size(const void *a, const void *b)
{
    u64 x = (*(Node *const *)a)->size, y = (*(Node *const *)b)->size;
    return x < y ? 1 : x > y ? -1 : 0;                   /* largest first */
}

static int cmp_head(const void *a, const void *b)
{
    const DupF *x = (const DupF *)a, *y = (const DupF *)b;
    if (x->bad != y->bad) return x->bad - y->bad;
    if (x->head != y->head) return x->head < y->head ? -1 : 1;
    return 0;
}

static int cmp_full(const void *a, const void *b)
{
    const DupF *x = (const DupF *)a, *y = (const DupF *)b;
    if (x->bad != y->bad) return x->bad - y->bad;
    if (x->full != y->full) return x->full < y->full ? -1 : 1;
    return 0;
}

static int add_member(Node *n)
{
    if (nmem >= capmem) {
        long nc = capmem + 256;
        Node **m = (Node **)realloc(mem, nc * sizeof(Node *));
        if (!m) return 0;
        mem = m; capmem = nc;
    }
    mem[nmem++] = n;
    return 1;
}

static void add_group(Node **m, int k, u64 size)
{
    int i;
    if (k < 2) return;
    if (ngrp >= capgrp) {
        long nc = capgrp + 64;
        DupG *g = (DupG *)realloc(grp, nc * sizeof(DupG));
        if (!g) return;
        grp = g; capgrp = nc;
    }
    grp[ngrp].size = size; grp[ngrp].first = nmem; grp[ngrp].cnt = 0;
    for (i = 0; i < k; i++)
        if (add_member(m[i])) grp[ngrp].cnt++;
    if (grp[ngrp].cnt >= 2) { dup_waste += size * (grp[ngrp].cnt - 1); ngrp++; }
    else nmem = grp[ngrp].first;
}

/* stage 4: files with the same CRC, confirmed byte by byte; hard links count once */
static void confirm(DupF *d, int k, u64 size)
{
    Node *g[64];
    int left = k, i;
    while (left >= 2 && !dup_cancelled) {
        int ng = 0, rest = 0;
        char p0[PATHLEN], pi[PATHLEN];
        g[ng++] = d[0].n;
        build_path(d[0].n, p0, sizeof p0);
        for (i = 1; i < left; i++) {
            int same = 0, eq;
            if (use_mint && build_path(d[i].n, pi, sizeof pi)) same = same_file(p0, pi);
            eq = same ? 0 : files_equal(d[0].n, d[i].n);
            if (eq && ng < 64) g[ng++] = d[i].n;
            else if (!same) d[rest++ + 1] = d[i];        /* differs: next round */
        }
        add_group(g, ng, size);
        for (i = 0; i < rest; i++) d[i] = d[i + 1];
        left = rest;
    }
}

/* one run of files with the same size: stages 2 to 4 */
static void process_run(Node **v, int k, u64 size)
{
    DupF *d = (DupF *)malloc(k * sizeof(DupF));
    int i, j, a, b;
    if (!d) return;
    for (i = 0; i < k && !dup_cancelled; i++) {          /* stage 2: the beginning */
        d[i].n = v[i]; d[i].full = 0;
        d[i].bad = file_crc(v[i], DUP_HEAD, &d[i].head) != 0;
        dup_done++;
    }
    if (dup_cancelled) { free(d); return; }
    qsort(d, k, sizeof(DupF), cmp_head);
    for (a = 0; a < k; a = b) {
        for (b = a + 1; b < k && !d[b].bad && !d[a].bad && d[b].head == d[a].head; b++) ;
        if (d[a].bad || b - a < 2) continue;
        dup_stage = 3;
        for (j = a; j < b && !dup_cancelled; j++) {      /* stage 3: the whole file */
            if (size <= (u64)DUP_HEAD) d[j].full = d[j].head;
            else d[j].bad = file_crc(d[j].n, -1, &d[j].full) != 0;
        }
        if (dup_cancelled) break;
        qsort(d + a, b - a, sizeof(DupF), cmp_full);
        {
            int c, e;
            for (c = a; c < b; c = e) {
                for (e = c + 1; e < b && !d[e].bad && !d[c].bad && d[e].full == d[c].full; e++) ;
                if (!d[c].bad && e - c >= 2) { dup_stage = 4; confirm(d + c, e - c, size); }
            }
        }
        dup_stage = 2;
    }
    free(d);
}

static int cmp_waste(const void *a, const void *b)
{
    const DupG *x = (const DupG *)a, *y = (const DupG *)b;
    u64 wx = x->size * (x->cnt - 1), wy = y->size * (y->cnt - 1);
    return wx < wy ? 1 : wx > wy ? -1 : 0;
}

static int add_row(Node *n, long g)
{
    if (nrows >= caprows) {
        long nc = caprows + 256;
        DupRow *r = (DupRow *)realloc(rows, nc * sizeof(DupRow));
        if (!r) return 0;
        rows = r; caprows = nc;
    }
    rows[nrows].n = n; rows[nrows].grp = g;
    nrows++;
    return 1;
}

static void build_rows(void)
{
    long g;
    int i;
    nrows = 0;
    add_row(NULL, -1);                                   /* summary line */
    for (g = 0; g < ngrp; g++) {
        add_row(NULL, g);
        for (i = 0; i < grp[g].cnt; i++) add_row(mem[grp[g].first + i], g);
    }
}

static void dup_clear(void)
{
    nmem = ngrp = nrows = 0;
    dup_waste = 0;
    dup_root = dup_view = dup_cur = NULL;
}

/* ---- the result window ------------------------------------------------------------------ */
static void dup_redraw(void)
{
    GRECT g;
    if (!dupwin) return;
    WindGet(dupwin, WF_WORKXYWH, &g.g_x, &g.g_y, &g.g_w, &g.g_h);
    EvntRedrawGrect(dupwin, &g);
}

static void dup_update(long keep)
{
    WINDOW *w = dupwin;
    short x, y, ww, h;
    long vis;
    if (!w) return;
    WindGet(w, WF_WORKXYWH, &x, &y, &ww, &h);
    vis = h / ch; if (vis < 1) vis = 1;
    w->h_u = ch; w->w_u = cw;
    w->xpos = 0; w->xpos_max = 1;
    w->ypos_max = nrows > 0 ? nrows : 1;
    if (keep >= 0) {
        if (keep < w->ypos) w->ypos = keep;
        else if (keep >= w->ypos + vis) w->ypos = keep - vis + 1;
    }
    if (w->ypos > w->ypos_max - vis) w->ypos = w->ypos_max - vis;
    if (w->ypos < 0) w->ypos = 0;
    WindSlider(w, VSLIDER);
    dup_redraw();
}

static void row_text(long r, char *buf, int maxc)
{
    char sz[40], wz[40], path[PATHLEN], base[PATHLEN];
    const DupRow *row = &rows[r];
    if (!row->n && row->grp < 0) {                       /* summary */
        fmt_size(dup_waste, wz);
        if (dup_cancelled)
            snprintf(buf, maxc + 1, "%s", L("Suche abgebrochen - Ergebnis unvollst" AE "ndig",
                                            "Search cancelled - result incomplete"));
        else if (!ngrp)
            snprintf(buf, maxc + 1, "%s", L("Keine doppelten Dateien gefunden", "No duplicate files found"));
        else
            snprintf(buf, maxc + 1, L("%ld Gruppen, %s doppelt belegt", "%ld groups, %s wasted"), ngrp, wz);
        return;
    }
    if (!row->n) {                                       /* group header */
        const DupG *g = &grp[row->grp];
        fmt_size(g->size, sz);
        fmt_size(g->size * (g->cnt - 1), wz);
        snprintf(buf, maxc + 1, L("%d x %s  (%s doppelt)", "%d x %s  (%s wasted)"), g->cnt, sz, wz);
        return;
    }
    build_path(row->n, path, sizeof path);               /* member: path below the searched folder */
    if (dup_view && build_path(dup_view, base, sizeof base) && ci_prefix(path, base) &&
        path[strlen(base)] == '\\') {
        char *rel = path + strlen(base) + 1;
        memmove(path, rel, strlen(rel) + 1);
    }
    {
        int len = (int)strlen(path), room = maxc - 3;
        if (room < 4) room = 4;
        if (len > room) snprintf(buf, maxc + 1, "   ...%s", path + len - (room - 3));
        else            snprintf(buf, maxc + 1, "   %s", path);
    }
}

static void __CDECL dup_draw(WINDOW *win, short buff[8])
{
    short x, y, w, h, pxy[4], d;
    long r, first, last;
    char buf[PATHLEN + 64];
    int maxc;

    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    if (buff[6] <= 0 || buff[7] <= 0) return;
    pxy[0] = buff[4]; pxy[1] = buff[5];
    pxy[2] = buff[4] + buff[6] - 1; pxy[3] = buff[5] + buff[7] - 1;
    vh = win->graf->handle;
    vs_clip(vh, 1, pxy);
    vswr_mode(vh, MD_REPLACE);
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    vr_recfl(vh, pxy);
    vswr_mode(vh, MD_TRANS);
    vst_alignment(vh, 0, 5, &d, &d);
    maxc = (w - cw) / cw;
    if (maxc > PATHLEN) maxc = PATHLEN;
    first = win->ypos + (pxy[1] - y) / ch;
    last  = win->ypos + (pxy[3] - y) / ch;
    if (first < 0) first = 0;
    for (r = first; r <= last && r < nrows; r++) {
        short ry = (short)(y + (r - win->ypos) * ch);
        int hl = rows[r].n && rows[r].n == dup_cur;
        if (hl) {
            short b[4];
            vsf_color(vh, 1);
            b[0] = x; b[1] = ry; b[2] = x + w - 1; b[3] = ry + ch - 1;
            vr_recfl(vh, b);
        }
        row_text(r, buf, maxc);
        vst_effects(vh, rows[r].n ? 0 : 1);              /* headers in bold */
        vst_color(vh, hl ? 0 : 1);
        v_gtext(vh, (short)(x + cw / 2), ry, buf);
    }
    vst_effects(vh, 0);
    vst_alignment(vh, 0, 0, &d, &d);
    vswr_mode(vh, MD_REPLACE);
    vs_clip(vh, 0, pxy);
}

static void __CDECL dup_click(WINDOW *win, short buff[8])
{
    short x, y, w, h, d, mb = buff[5] ? buff[5] : evnt.mbut;
    short mx = buff[3], my = buff[4];
    int dbl = evnt.nb_click >= 2;
    long r;
    Node *n;

    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    if (!(mb & 2)) do graf_mkstate(&d, &d, &mb, &d); while (mb);
    else mb = 2;
    if (my < y || scanning) return;
    r = win->ypos + (my - y) / ch;
    if (r < 0 || r >= nrows || !(n = rows[r].n)) return;
    dup_cur = n;
    dup_redraw();
    if (dbl || !is_under(n, view_root)) set_view(n->parent, 1);
    if (is_under(n, view_root)) select_node(n);
    if (mb & 2) file_popup(n, mx, my);                   /* copy, move, delete ... */
}

static void __CDECL dup_destroy(WINDOW *win, short buff[8])
{
    dupwin = NULL;
}

static void dup_set_title(void)
{
    strcpy(dup_title, L(" Doppelte Dateien ", " Duplicate files "));
    if (dupwin) WindSetStr(dupwin, WF_NAME, dup_title);
}

static void dup_open_window(void)
{
    WINDOW *w;
    short ww = 52 * cw, wh = (short)(app.h * 3 / 5);
    if (dupwin) { WindSet(dupwin, WF_TOP, 0, 0, 0, 0); dup_update(0); return; }
    w = WindCreate(NAME | CLOSER | MOVER | SIZER | FULLER | UPARROW | DNARROW | VSLIDE |
                   ((app.aes4 & AES4_SMALLER) ? SMALLER : 0), app.x, app.y, app.w, app.h);
    if (!w) return;
    dupwin = w;
    dup_set_title();
    WindSetStr(w, WF_ICONTITLE, (char *)L("Doppelte", "Duplicates"));
    EvntAttach(w, WM_REDRAW,   dup_draw);
    EvntAttach(w, WM_ICONDRAW, on_icondraw);
    EvntAttach(w, WM_XBUTTON,  dup_click);
    EvntAttach(w, WM_XKEYBD,   on_key);              /* shortcuts work here too */
    EvntAdd(w, WM_DESTROY, dup_destroy, EV_TOP);
    w->w_min = 24 * cw; w->h_min = 6 * ch;
    if (ww > app.w) ww = app.w;
    WindOpen(w, (short)(app.x + (app.w - ww) / 2), (short)(app.y + 3 * ch), ww, wh);
    dup_update(0);
}

/* ---- entry points ------------------------------------------------------------------------- */
/* View → Duplicate files: search the current view, show the result */
void dup_find(void)
{
    Node **v;
    long n = 0, k = 0, i, j, todo = 0;
    u64 bytes = 0;
    clock_t t0;

    if (scanning || !view_root) return;
    count_files(view_root, &n);
    v = n ? (Node **)malloc(n * sizeof(Node *)) : NULL;
    if (n && !v) { err_alert(L("Doppelte suchen", "Find duplicates"), "", -39L); return; }
    if (n) {                                              /* stage 1: same size, nothing read yet */
        collect(view_root, v, &k);
        qsort(v, k, sizeof(Node *), cmp_size);
        for (i = 0; i < k; i = j) {
            for (j = i + 1; j < k && v[j]->size == v[i]->size; j++) ;
            if (j - i >= 2) { todo += j - i; bytes += v[i]->size * (u64)(j - i); }
        }
    }
    if (bytes > DUP_WARN) {                               /* may take long on slow machines */
        char b[300], sz[40];
        fmt_size(bytes, sz);
        sprintf(b, L("[2][Zu pr" UE "fen: %ld Dateien,|bis zu %s.|Das kann auf langsamen|"
                     "Rechnern lange dauern.|Abbrechen mit Esc.][Suchen|Abbruch]",
                     "[2][To check: %ld files,|up to %s.|This can take long on|"
                     "slow machines.|Cancel with Esc.][Search|Cancel]"),
                todo, sz);
        if (FormAlert(1, b) != 1) { free(v); return; }
    }
    dup_clear();
    dup_cancelled = 0;
    dup_root = root; dup_view = view_root;
    dup_gen = tree_gen;
    if (!bufsz) {                                        /* two read buffers, as big as possible */
        for (bufsz = 16384L; bufsz >= 1024L; bufsz /= 2) {
            buf1 = (char *)malloc(bufsz);
            buf2 = buf1 ? (char *)malloc(bufsz) : NULL;
            if (buf2) break;
            free(buf1); buf1 = NULL;
        }
        if (!buf2) { bufsz = 0; free(v); err_alert(L("Doppelte suchen", "Find duplicates"), "", -39L); return; }
    }
    crc_init();
    graf_mouse(BUSYBEE, 0L);
    t0 = clock();
    dup_todo = todo; dup_done = 0; dup_stage = 2; dup_last = clock();
    for (i = 0; i < k && !dup_cancelled; i = j) {
        for (j = i + 1; j < k && v[j]->size == v[i]->size; j++) ;
        if (j - i >= 2) process_run(v + i, (int)(j - i), v[i]->size);
    }
    free(v);
    if (ngrp > 1) {                                       /* groups by wasted space */
        qsort(grp, ngrp, sizeof(DupG), cmp_waste);
    }
    build_rows();
    graf_mouse(ARROW, 0L);
    {
        char wz[40], ts[12];
        fmt_size(dup_waste, wz);
        fmt_ticks(clock() - t0, ts);
        if (dup_cancelled)
            snprintf(status_msg, sizeof status_msg, "%s", L("Suche nach Doppelten abgebrochen",
                                                            "Duplicate search cancelled"));
        else
            snprintf(status_msg, sizeof status_msg, L("Doppelte: %ld Gruppen, %s doppelt  (%s s)",
                                                      "Duplicates: %ld groups, %s wasted  (%s s)"), ngrp, wz, ts);
    }
    update_info();
    dup_cur = NULL;
    dup_open_window();
}

/* is n still part of the tree (not deleted or re-read since)? */
static int node_linked(const Node *n)
{
    const Node *m, *c;
    for (m = n; m->parent; m = m->parent) {
        for (c = m->parent->child; c && c != m; c = c->next) ;
        if (!c) return 0;
    }
    return m == root;
}

/* the tree changed (file operation, re-read, new scan): drop what is gone */
void dup_refresh(void)
{
    long g, i, out = 0, gout = 0;
    if (!ngrp && !dupwin) return;
    dup_set_title();
    if (!root || root != dup_root) dup_clear();          /* new scan: old nodes are freed */
    else if (dup_gen != tree_gen) {                      /* something left the tree */
        dup_waste = 0;
        for (g = 0; g < ngrp; g++) {
            long first = out;
            int cnt = 0;
            for (i = 0; i < grp[g].cnt; i++) {
                Node *n = mem[grp[g].first + i];
                if (node_linked(n)) { mem[out++] = n; cnt++; }
            }
            if (cnt >= 2) {
                grp[gout].size = grp[g].size; grp[gout].first = first; grp[gout].cnt = cnt;
                dup_waste += grp[gout].size * (cnt - 1);
                gout++;
            } else out = first;
        }
        nmem = out; ngrp = gout;
        if (dup_cur && !node_linked(dup_cur)) dup_cur = NULL;
    } else
        return;                                          /* unchanged */
    dup_gen = tree_gen;
    build_rows();
    dup_update(-1);
}
