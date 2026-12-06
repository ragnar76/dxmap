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
/* lists.c - list windows (largest files, tree view) and list export */
#include "dxmap.h"

ListWin lwin[2];

static int lw_add(ListWin *l, Node *n, int depth);
static void top_collect(const Node *d, Node **best, int *nb);
static void tree_add(ListWin *l, Node *n, int depth);
static long lw_find(const ListWin *l, const Node *n);
static void lw_update(ListWin *l, long keep);
static void lw_rebuild(ListWin *l, int kind);
static void lw_end_trunc(char *dst, const char *src, int maxc);
static void lw_draw_row(ListWin *l, int kind, long r, short x, short y, short w);
static void __CDECL lw_draw(WINDOW *win, short buff[8]);
static int tree_open_to(Node *n);
static void __CDECL lw_click(WINDOW *win, short buff[8]);
static void __CDECL lw_destroy(WINDOW *win, short buff[8]);
static long export_node(FILE *f, const Node *n);

static int lw_add(ListWin *l, Node *n, int depth)
{
    if (l->n >= l->cap) {
        long nc = l->cap + 256;
        Node **r = (Node **)realloc(l->row, nc * sizeof(Node *));
        unsigned char *d;
        if (!r) return 0;
        l->row = r;
        d = (unsigned char *)realloc(l->dep, nc);
        if (!d) return 0;
        l->dep = d; l->cap = nc;
    }
    l->row[l->n] = n;
    l->dep[l->n] = (unsigned char)(depth > 255 ? 255 : depth);
    l->n++;
    return 1;
}

static void top_collect(const Node *d, Node **best, int *nb)
{
    const Node *c;
    for (c = d->child; c; c = c->next) {
        if (c->isdir) { top_collect(c, best, nb); continue; }
        if (c->flags & NF_FREE) continue;
        if (*nb < TOPN || c->size > best[*nb - 1]->size) {
            int i = (*nb < TOPN) ? (*nb)++ : TOPN - 1;
            while (i > 0 && best[i - 1]->size < c->size) { best[i] = best[i - 1]; i--; }
            best[i] = (Node *)c;
        }
    }
}

static void tree_add(ListWin *l, Node *n, int depth)
{
    Node *c;
    if (!lw_add(l, n, depth)) return;
    if (n->isdir && (n->flags & NF_OPEN))
        for (c = n->child; c; c = c->next) tree_add(l, c, depth + 1);
}

static long lw_find(const ListWin *l, const Node *n)
{
    long i;
    for (i = 0; i < l->n; i++) if (l->row[i] == n) return i;
    return -1;
}

void lw_redraw(ListWin *l)
{
    GRECT g;
    WindGet(l->win, WF_WORKXYWH, &g.g_x, &g.g_y, &g.g_w, &g.g_h);
    EvntRedrawGrect(l->win, &g);
}

/* slider and scroll position after the number of lines changed; keep row visible */
static void lw_update(ListWin *l, long keep)
{
    WINDOW *w = l->win;
    short x, y, ww, h;
    long vis;
    WindGet(w, WF_WORKXYWH, &x, &y, &ww, &h);
    vis = h / ch; if (vis < 1) vis = 1;
    w->h_u = ch; w->w_u = cw;
    w->xpos = 0; w->xpos_max = 1;
    w->ypos_max = l->n > 0 ? l->n : 1;
    if (keep >= 0) {
        if (keep < w->ypos) w->ypos = keep;
        else if (keep >= w->ypos + vis) w->ypos = keep - vis + 1;
    }
    if (w->ypos > w->ypos_max - vis) w->ypos = w->ypos_max - vis;
    if (w->ypos < 0) w->ypos = 0;
    WindSlider(w, VSLIDER);
    lw_redraw(l);
}

static void lw_rebuild(ListWin *l, int kind)
{
    l->n = 0;
    if (!l->win || scanning || !root || !view_root) return;
    if (kind == LW_TOP) {
        Node *best[TOPN];
        int nb = 0, i;
        top_collect(view_root, best, &nb);
        for (i = 0; i < nb; i++) lw_add(l, best[i], 0);
    } else {
        root->flags |= NF_OPEN;
        tree_add(l, root, 0);
    }
}

static void lw_end_trunc(char *dst, const char *src, int maxc)
{
    int len = (int)strlen(src);
    if (maxc <= 0) { dst[0] = 0; return; }
    if (len <= maxc) { strcpy(dst, src); return; }
    if (maxc <= 3) { dst[0] = 0; return; }
    memcpy(dst, src, maxc - 3);
    strcpy(dst + maxc - 3, "...");
}

static void lw_draw_row(ListWin *l, int kind, long r, short x, short y, short w)
{
    char left[PATHLEN + 64], right[48], buf[PATHLEN + 64], sz[40];
    Node *n = l->row[r];
    short pxy[4];
    int maxc = (w - cw) / cw, rl, hl = (n == l->cur);

    fmt_size(n->size, sz);
    if (kind == LW_TOP) {
        char base[PATHLEN];
        int bl;
        build_path(n, buf, sizeof buf);
        build_path(view_root, base, sizeof base);
        bl = (int)strlen(base);
        strcpy(left, (ci_prefix(buf, base) && buf[bl] == '\\') ? buf + bl + 1 : buf);
        strcpy(right, sz);
    } else {
        int d = l->dep[r], i;
        for (i = 0; i < 2 * d && i < 120; i++) left[i] = ' ';
        left[i] = 0;
        strcat(left, n->isdir ? ((n->flags & NF_OPEN) ? "- " : "+ ") : "  ");
        strcat(left, n->name);
        if (n->parent && n->parent->size)
            sprintf(right, "%s %3lu%%", sz, (unsigned long)(n->size * 100 / n->parent->size));
        else
            sprintf(right, "%s 100%%", sz);
    }
    rl = (int)strlen(right);
    if (rl > maxc) rl = 0;
    lw_end_trunc(buf, left, maxc - (rl ? rl + 1 : 0));

    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, hl ? 1 : 0);
    pxy[0] = x; pxy[1] = y; pxy[2] = x + w - 1; pxy[3] = y + ch - 1;
    vr_recfl(vh, pxy);
    vst_color(vh, hl ? 0 : 1);
    v_gtext(vh, (short)(x + cw / 2), y, buf);
    if (rl) v_gtext(vh, (short)(x + w - cw / 2 - rl * cw), y, right);
}

static void __CDECL lw_draw(WINDOW *win, short buff[8])
{
    int kind = (win == lwin[LW_TOP].win) ? LW_TOP : LW_TREE;
    ListWin *l = &lwin[kind];
    short x, y, w, h, pxy[4], d;
    long r, first, last;

    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    pxy[0] = buff[4]; pxy[1] = buff[5];
    pxy[2] = buff[4] + buff[6] - 1; pxy[3] = buff[5] + buff[7] - 1;
    if (buff[6] <= 0 || buff[7] <= 0) return;
    vh = win->graf->handle;
    vs_clip(vh, 1, pxy);
    vswr_mode(vh, MD_REPLACE);
    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, 0);
    vr_recfl(vh, pxy);
    vswr_mode(vh, MD_TRANS);
    vst_alignment(vh, 0, 5, &d, &d);
    first = win->ypos + (pxy[1] - y) / ch;
    last  = win->ypos + (pxy[3] - y) / ch;
    if (first < 0) first = 0;
    for (r = first; r <= last && r < l->n; r++)
        lw_draw_row(l, kind, r, x, (short)(y + (r - win->ypos) * ch), w);
    if (!l->n) {
        vst_color(vh, 1);
        v_gtext(vh, (short)(x + cw), (short)(y + ch / 2),
                scanning ? L("(Scan l" AE "uft)", "(scanning)") : root ? L("(leer)", "(empty)")
                                                                     : L("(kein Ordner)", "(no folder)"));
    }
    vst_alignment(vh, 0, 0, &d, &d);
    vswr_mode(vh, MD_REPLACE);
    vs_clip(vh, 0, pxy);
}

/* open the folders on the way to n, so it shows up in the tree; 1 if anything changed */
static int tree_open_to(Node *n)
{
    int ch_ = 0;
    for (n = n ? n->parent : NULL; n; n = n->parent)
        if (!(n->flags & NF_OPEN)) { n->flags |= NF_OPEN; ch_ = 1; }
    return ch_;
}

void lists_refresh(void)
{
    int k;
    legend_refresh();
    dup_refresh();
    for (k = 0; k < 2; k++) {
        ListWin *l = &lwin[k];
        if (!l->win) { l->n = 0; continue; }
        l->cur = NULL;
        if (k == LW_TREE && view_root && !scanning) {
            tree_open_to(sel ? sel : view_root);
            l->cur = sel ? sel : view_root;
        }
        if (k == LW_TOP) l->cur = sel;
        lw_rebuild(l, k);
        lw_update(l, l->cur ? lw_find(l, l->cur) : -1);
    }
}

/* the selection in the map changed: follow it in the lists */
void lists_follow_sel(void)
{
    ListWin *t = &lwin[LW_TREE], *b = &lwin[LW_TOP];
    if (b->win) { b->cur = sel; lw_update(b, sel ? lw_find(b, sel) : -1); }
    if (t->win && sel && !scanning) {
        if (tree_open_to(sel)) lw_rebuild(t, LW_TREE);
        t->cur = sel;
        lw_update(t, lw_find(t, sel));
    }
}

static void __CDECL lw_click(WINDOW *win, short buff[8])
{
    int kind = (win == lwin[LW_TOP].win) ? LW_TOP : LW_TREE;
    ListWin *l = &lwin[kind];
    short mx = buff[3], my = buff[4], x, y, w, h, d, mb;
    int dbl = evnt.nb_click >= 2;
    long r;
    Node *n;

    WindGet(win, WF_WORKXYWH, &x, &y, &w, &h);
    do graf_mkstate(&d, &d, &mb, &d); while (mb);        /* one click = one action */
    if (my < y || scanning) return;
    r = win->ypos + (my - y) / ch;
    if (r < 0 || r >= l->n) return;
    n = l->row[r];
    if (kind == LW_TOP) {
        if (dbl) set_view(n->parent, 1);
        if (is_under(n, view_root)) select_node(n);
        return;
    }
    {
        int col = (mx - x - cw / 2) / cw, dep = 2 * l->dep[r];
        if (n->isdir && ((col >= dep && col < dep + 2) || dbl)) {   /* +/- or double click */
            n->flags ^= NF_OPEN;
            l->cur = n;
            lw_rebuild(l, LW_TREE);
            lw_update(l, lw_find(l, n));
            return;
        }
    }
    if (n->isdir) set_view(n, 1);
    else {
        set_view(n->parent, 1);
        select_node(n);
    }
}

static void __CDECL lw_destroy(WINDOW *win, short buff[8])
{
    if (win == lwin[LW_TOP].win)  lwin[LW_TOP].win  = NULL;
    if (win == lwin[LW_TREE].win) lwin[LW_TREE].win = NULL;
}

void lw_set_title(int kind)
{
    ListWin *l = &lwin[kind];
    strcpy(l->name, kind == LW_TOP ? L(" Gr" OE "\236te Dateien ", " Largest files ")
                                   : L(" Baumansicht ", " Tree view "));
}

void open_list(int kind)
{
    ListWin *l = &lwin[kind];
    WINDOW *w;
    short ww = 46 * cw, wh = (short)(app.h * 3 / 5);
    if (l->win) { WindSet(l->win, WF_TOP, 0, 0, 0, 0); return; }
    w = WindCreate(NAME | CLOSER | MOVER | SIZER | FULLER | UPARROW | DNARROW | VSLIDE,
                   app.x, app.y, app.w, app.h);
    if (!w) return;
    lw_set_title(kind);
    WindSetStr(w, WF_NAME, l->name);
    EvntAttach(w, WM_REDRAW,  lw_draw);
    EvntAttach(w, WM_XBUTTON, lw_click);
    EvntAttach(w, WM_XKEYBD,  on_key);                   /* shortcuts work here too */
    EvntAdd(w, WM_DESTROY, lw_destroy, EV_TOP);
    w->w_min = 20 * cw; w->h_min = 6 * ch;
    if (ww > app.w) ww = app.w;
    WindOpen(w, (short)(app.x + app.w - ww - 8 - kind * 3 * cw),
             (short)(app.y + 8 + kind * 2 * ch), ww, wh);
    l->win = w;
    lists_refresh();
}

static long export_node(FILE *f, const Node *n)
{
    char path[PATHLEN], num[24];
    const Node *c;
    long cnt = 0;
    if (n->flags & NF_FREE) return 0;
    if (!build_path(n, path, sizeof path)) return 0;
    u64_dec(n->size, num);
    fprintf(f, "%s;%c;%s\n", num, n->isdir ? 'D' : 'F', path);
    cnt++;
    for (c = n->child; c; c = c->next) cnt += export_node(f, c);
    return cnt;
}

void export_list(void)
{
    static char epath[PATHLEN], ename[260];
    char full[PATHLEN + 260];
    FILE *f;
    long cnt;
    int r, len;

    if (!view_root || scanning) return;
    if (!epath[0]) sprintf(epath, "%c:\\", 'A' + (int)Dgetdrv());
    if (!ename[0]) strcpy(ename, "DXMAP.TXT");
    r = FselInput(epath, ename, "*.TXT", (char *)L(APPNAME ": Liste exportieren", APPNAME ": export list"),
                  NULL, NULL);
    post_full_redraw();
    if (!r || !ename[0]) return;
    len = (int)strlen(epath);
    if (len + strlen(ename) + 2 >= sizeof full) return;
    strcpy(full, epath);
    if (len && full[len - 1] != '\\') strcat(full, "\\");
    strcat(full, ename);
    if (file_exists(full) &&
        FormAlert(2, (char *)L("[2][Die Datei existiert.|" "\232" "berschreiben?][Ja|Nein]",
                               "[2][The file exists.|Overwrite it?][Yes|No]")) != 1) return;
    f = fopen(full, "w");
    if (!f) { err_alert(L("Export fehlgeschlagen", "Export failed"), ename, -36L); return; }
    mouse_busy(1);
    fprintf(f, "%s", L("Bytes;Art;Pfad\n", "Bytes;Type;Path\n"));
    cnt = export_node(f, view_root);
    r = fclose(f);
    mouse_busy(0);
    if (r != 0) { err_alert(L("Export fehlgeschlagen", "Export failed"), ename, -1L); return; }
    snprintf(status_msg, sizeof status_msg, L("Exportiert: %ld Eintr" AE "ge nach %s",
                                              "Exported: %ld entries to %s"), cnt, full);
    update_info();
}
