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
/* view.c - zoom and history, selection, search, filter, colour by age, free space */
#include "dxmap.h"

/* ---- search by name ---------------------------------------------------------------- */
static Node **matches;
long   nmatch, capmatch, match_idx = -1;
static char   search_str[32];

/* search window: one text field, Suchen / Aufheben / Abbruch */
enum { F_ROOT, F_LABEL, F_TEXT, F_FIND, F_CLEAR, F_CANCEL, F_NOBJ };
static OBJECT  findtree[F_NOBJ];
static TEDINFO find_ted;
static char    find_txt[31], find_tmpl[31], find_valid[31];
WINDOW *findwin;

static void hist_push(Node **st, int *n, Node *v);
static void free_remove(void);
static void filter_count(const Node *d, u32 *n, u64 *sz);
static int ci_strstr(const char *h, const char *n);
static int search_mark(Node *n, const char *pat);
static void search_run(const char *pat);
static void __CDECL find_button(WINDOW *win, int index, int mode, void *data);
static void __CDECL findwin_destroy(WINDOW *win, short buff[8]);

void select_node(Node *n)
{
    Node *old = sel;
    status_msg[0] = 0;
    sel = n;
    hover = NULL;                        /* show the selection until the mouse moves on */
    redraw_node(old);
    redraw_node(n);
    if ((old ? old->parent : NULL) != (n ? n->parent : NULL)) {
        redraw_outline(old ? old->parent : NULL);
        redraw_outline(n ? n->parent : NULL);
    }
    update_info();
    lists_follow_sel();
}

/* ---- changing the view: one place for zoom, path bar, history, lists ------------- */

static void hist_push(Node **st, int *n, Node *v)
{
    if (*n == HIST) { memmove(st, st + 1, (HIST - 1) * sizeof *st); (*n)--; }
    st[(*n)++] = v;
}

int is_under(const Node *n, const Node *a)
{
    for (; n; n = n->parent) if (n == a) return 1;
    return 0;
}

void set_view(Node *v, int record)
{
    if (!v || v == view_root || scanning || !v->isdir) return;
    if (record) { hist_push(hist_back, &nback, view_root); nfwd = 0; }
    view_root = v;
    if (sel && !is_under(sel, v)) sel = NULL;
    update_title(); relayout_redraw(); update_info();
    lists_refresh();
}

void view_back(void)
{
    if (!nback || scanning) return;
    hist_push(hist_fwd, &nfwd, view_root);
    set_view(hist_back[--nback], 0);
}

void view_forward(void)
{
    if (!nfwd || scanning) return;
    hist_push(hist_back, &nback, view_root);
    set_view(hist_fwd[--nfwd], 0);
}

void view_home(void)
{
    if (root) set_view(root, 1);
}

void zoom_in(void)
{
    Node *a = sel;
    if (!a || scanning) return;
    while (a && a->parent != view_root) a = a->parent;
    if (a && a->isdir) set_view(a, 1);
}

void zoom_out(void)
{
    if (scanning || !view_root || !view_root->parent) return;
    set_view(view_root->parent, 1);
}

/* cursor keys: select the nearest cell in that direction */
void move_sel(int dx, int dy)
{
    long i, si = -1, best = -1;
    long cx, cy, bestscore = 0x7FFFFFFFL;
    if (!ncells || scanning) return;
    for (i = 0; i < ncells; i++) if (cells[i].n == sel) { si = i; break; }
    if (si < 0) { select_node(cells[0].n); return; }
    cx = cells[si].x + cells[si].w / 2;
    cy = cells[si].y + cells[si].h / 2;
    for (i = 0; i < ncells; i++) {
        long px, py, along, lateral, score;
        if (i == si || cells[i].n == sel) continue;
        px = cells[i].x + cells[i].w / 2 - cx;
        py = cells[i].y + cells[i].h / 2 - cy;
        along   = dx ? px * dx : py * dy;
        lateral = dx ? (py < 0 ? -py : py) : (px < 0 ? -px : px);
        if (along <= 0) continue;
        score = along + 2 * lateral;
        if (score < bestscore) { bestscore = score; best = i; }
    }
    if (best >= 0) select_node(cells[best].n);
}

/* ---- free space of the drive as a tile ------------------------------------------ */
static void free_remove(void)
{
    Node **pp;
    if (!free_node || !root) { free_node = NULL; return; }
    for (pp = &root->child; *pp; pp = &(*pp)->next)
        if (*pp == free_node) { *pp = free_node->next; break; }
    root->size -= free_node->size;
    if (sel == free_node) sel = NULL;
    free_node = NULL;
}

/* only when a whole drive was scanned ("C:"), not for U: (MiNT's unified drive) */
void free_add(void)
{
    _DISKINFO di;
    u64 fr;
    int c;
    if (!show_free || !root || free_node || scanning) return;
    if (strlen(root->name) != 2 || root->name[1] != ':') return;
    c = root->name[0] & 0xDF;
    if (c < 'A' || c > 'Z' || c == 'U') return;
    if (Dfree(&di, c - 'A' + 1) != 0) return;
    fr = (u64)(unsigned long)di.b_free * (unsigned long)di.b_secsiz * (unsigned long)di.b_clsiz;
    if (!fr) return;
    free_node = new_node(root, L("<Freier Speicher>", "<Free space>"), 0, fr);
    if (!free_node) return;
    free_node->flags = NF_FREE;
    free_node->hue = 0;
    root->size += fr;
    root->child = msort(root->child);
}

void toggle_free(void)
{
    if (scanning) return;
    show_free = !show_free;
    if (show_free) free_add(); else free_remove();
    menu_check(M_FREE, show_free);
    update_title(); relayout_redraw(); update_info();
    lists_refresh();
}

/* ---- colour by age --------------------------------------------------------------- */
void toggle_age(void)
{
    age_mode = !age_mode;
    today_days = (u32)dos_days((u32)(Tgetdate() & 0xFFFF));
    menu_check(M_AGE, age_mode);
    snprintf(status_msg, sizeof status_msg, "%s", age_mode
             ? L("Farbe nach Alter: Rot bis 1 Woche, Orange 1 Monat, Gelb 6 Mon., Gelbgr" UE "n 1 Jahr, "
                 "Gr" UE "n 2 J., Cyan 5 J., Blau " AE "lter, Grau ohne Datum",
                 "Colour by age: red up to 1 week, orange 1 month, yellow 6 months, yellow-green "
                 "1 year, green 2 years, cyan 5 years, blue older, grey no date")
             : L("Farbe nach Dateityp", "Colour by file type"));
    redraw_all();
    legend_refresh();
    update_info();
}

/* ---- filter: show only one file type --------------------------------------------- */
static void filter_count(const Node *d, u32 *n, u64 *sz)
{
    const Node *c;
    for (c = d->child; c; c = c->next)
        if (c->isdir) filter_count(c, n, sz);
        else if (cat_of(c) == filter_cat) { (*n)++; *sz += c->size; }
}

void filter_menu(short x, short y)
{
    static char items[NCAT + 1][32];
    static char *list[NCAT + 1];
    int i, r;
    for (i = 0; i <= NCAT; i++) {
        sprintf(items[i], "  %s  ", i ? cat_name[i - 1] : L("Alle anzeigen", "Show all"));
        list[i] = items[i];
    }
    r = MenuPopUp(list, x, y, NCAT + 1, -1, filter_cat + 2, P_LIST | P_WNDW | P_CHCK);
    if (r < 1 || r > NCAT + 1) return;
    set_filter(r - 2);
}

/* show only one file type (-1 = all); from the filter popup or the legend */
void set_filter(int cat)
{
    filter_cat = cat;
    if (filter_cat >= 0 && view_root) {
        u32 n = 0; u64 sz = 0; char b[40];
        filter_count(view_root, &n, &sz);
        fmt_size(sz, b);
        snprintf(status_msg, sizeof status_msg, L("Filter %s: %lu Dateien, %s  (F: " AE "ndern)",
                                                  "Filter %s: %lu files, %s  (F: change)"),
                 cat_name[filter_cat], n, b);
    } else
        snprintf(status_msg, sizeof status_msg, "%s", L("Filter aus", "Filter off"));
    redraw_all();
    update_info();
    legend_refresh();
}

static int ci_strstr(const char *h, const char *n)
{
    int ln = (int)strlen(n);
    if (!ln) return 0;
    for (; *h; h++) {
        int i = 0;
        while (i < ln && h[i] && ci_char((unsigned char)h[i]) == ci_char((unsigned char)n[i])) i++;
        if (i == ln) return 1;
    }
    return 0;
}

static int search_mark(Node *n, const char *pat)
{
    Node *c;
    int hit = 0;
    n->flags &= ~(NF_MATCH | NF_HASMATCH);
    if (n != root && !(n->flags & NF_FREE) && pat[0] && ci_strstr(n->name, pat)) {
        n->flags |= NF_MATCH;
        if (nmatch >= capmatch) {
            long nc = capmatch + 256;
            Node **m = (Node **)realloc(matches, nc * sizeof(Node *));
            if (m) { matches = m; capmatch = nc; }
        }
        if (nmatch < capmatch) matches[nmatch++] = n;
        hit = 1;
    }
    for (c = n->child; c; c = c->next)
        if (search_mark(c, pat)) { n->flags |= NF_HASMATCH; hit = 1; }
    return hit;
}

void search_clear(void)
{
    nmatch = 0; match_idx = -1;
    if (search_str[0] && root) { search_str[0] = 0; search_mark(root, ""); }
    search_str[0] = 0;
}

void search_goto(long i)
{
    Node *m;
    if (!nmatch || scanning) return;
    match_idx = (i % nmatch + nmatch) % nmatch;
    m = matches[match_idx];
    if (m->isdir) set_view(m, 1);
    else {
        if (m->parent) set_view(m->parent, 1);
        select_node(m);
    }
    snprintf(status_msg, sizeof status_msg, L("Suche \"%s\": Treffer %ld von %ld  (N: n" AE "chster)",
                                              "Search \"%s\": hit %ld of %ld  (N: next)"),
             search_str, match_idx + 1, nmatch);
    update_info();
}

static void search_run(const char *pat)
{
    if (!root || scanning) return;
    nmatch = 0; match_idx = -1;
    strncpy(search_str, pat, sizeof search_str - 1);
    search_str[sizeof search_str - 1] = 0;
    search_mark(root, search_str);
    redraw_all();
    if (nmatch) search_goto(0);
    else {
        snprintf(status_msg, sizeof status_msg,
                 search_str[0] ? L("Suche \"%s\": nichts gefunden", "Search \"%s\": nothing found")
                               : L("Suche aufgehoben", "Search cleared"), search_str);
        update_info();
    }
}

static void __CDECL find_button(WINDOW *win, int index, int mode, void *data)
{
    int n;
    ObjcChange(OC_FORM, win, index, OS_NORMAL, FALSE);
    ApplWrite(_AESapid, WM_DESTROY, win->handle, 0, 0, 0, 0);
    if (index == F_CANCEL) return;
    if (index == F_CLEAR) find_txt[0] = 0;
    n = (int)strlen(find_txt);
    while (n > 0 && find_txt[n - 1] == ' ') find_txt[--n] = 0;
    search_run(find_txt);
}

static void __CDECL findwin_destroy(WINDOW *win, short buff[8])
{
    findwin = NULL;
}

void search_window(void)
{
    char *label = (char *)L("Dateiname enth" AE "lt:", "File name contains:");
    char *b1 = (char *)L("Suchen", "Find"), *b2 = (char *)L("Aufheben", "Clear"), *b3 = (char *)L("Abbruch", "Cancel");
    OBJECT *o = findtree;
    int bh = ch + 4, W = 36 * cw, H = 5 * ch + bh, i;

    if (!root || scanning) return;
    if (findwin) { WindSet(findwin, WF_TOP, 0, 0, 0, 0); return; }
    memset(o, 0, sizeof findtree);
    for (i = 0; i < 30; i++) { find_tmpl[i] = '_'; find_valid[i] = 'X'; }
    find_tmpl[30] = find_valid[30] = 0;
    strcpy(find_txt, search_str);
    find_ted.te_ptext = find_txt; find_ted.te_ptmplt = find_tmpl; find_ted.te_pvalid = find_valid;
    find_ted.te_font = 3; find_ted.te_just = 0; find_ted.te_color = 0x1180;
    find_ted.te_thickness = -1; find_ted.te_txtlen = 31; find_ted.te_tmplen = 31;

    o[0].ob_next = -1; o[0].ob_head = F_LABEL; o[0].ob_tail = F_CANCEL;
    o[0].ob_type = G_BOX; o[0].ob_spec.index = 0x00001100L; o[0].ob_width = W; o[0].ob_height = H;
    o[F_LABEL].ob_next = F_TEXT; o[F_LABEL].ob_head = o[F_LABEL].ob_tail = -1;
    o[F_LABEL].ob_type = G_STRING; o[F_LABEL].ob_spec.free_string = label;
    o[F_LABEL].ob_x = 2 * cw; o[F_LABEL].ob_y = ch / 2; o[F_LABEL].ob_width = 20 * cw; o[F_LABEL].ob_height = ch;
    o[F_TEXT].ob_next = F_FIND; o[F_TEXT].ob_head = o[F_TEXT].ob_tail = -1;
    o[F_TEXT].ob_type = G_FTEXT; o[F_TEXT].ob_flags = OF_EDITABLE;
    o[F_TEXT].ob_spec.tedinfo = &find_ted;
    o[F_TEXT].ob_x = 3 * cw; o[F_TEXT].ob_y = 2 * ch; o[F_TEXT].ob_width = 30 * cw; o[F_TEXT].ob_height = ch;
    {
        static char *bt[3];
        int k;
        bt[0] = b1; bt[1] = b2; bt[2] = b3;
        for (k = 0; k < 3; k++) {
            OBJECT *b = &o[F_FIND + k];
            b->ob_next = k == 2 ? 0 : F_FIND + k + 1; b->ob_head = b->ob_tail = -1;
            b->ob_type = G_BUTTON; b->ob_flags = OF_SELECTABLE | OF_EXIT;
            if (k == 0) b->ob_flags |= OF_DEFAULT;
            if (k == 2) b->ob_flags |= OF_LASTOB;
            b->ob_spec.free_string = bt[k];
            b->ob_x = (2 + k * 11) * cw; b->ob_y = 4 * ch - ch / 2; b->ob_width = 10 * cw; b->ob_height = bh;
        }
    }
    findwin = FormCreate(findtree, WAT_FORM, NULL, (char *)L(" " APPNAME ": Suchen ", " " APPNAME ": Find "),
                         NULL, TRUE, FALSE);
    if (!findwin) return;
    EvntAdd(findwin, WM_DESTROY, findwin_destroy, EV_TOP);
    ObjcAttachFormFunc(findwin, F_FIND,   find_button, NULL);
    ObjcAttachFormFunc(findwin, F_CLEAR,  find_button, NULL);
    ObjcAttachFormFunc(findwin, F_CANCEL, find_button, NULL);
}

void toggle_colors(void)
{
    if (!cushion_ok) return;
    cushions_on = !cushions_on;
    menu_check(M_COLOR, cushions_on);
    redraw_all();
    legend_refresh();
}

void set_min_px(int step)               /* step -1 / +1 through min_steps */
{
    int i = 0;
    while (i < NMIN - 1 && min_steps[i] < min_px) i++;
    i += step;
    if (i < 0) i = 0;
    if (i >= NMIN) i = NMIN - 1;
    if (min_steps[i] == min_px) return;
    min_px = min_steps[i];
    snprintf(status_msg, sizeof status_msg, L("Mindestgr" OE "\236e: %d Pixel%s", "Minimum size: %d pixels%s"),
             min_px, min_px == 1 ? L(" (alles einzeln)", " (everything single)") : "");
    relayout_redraw();
    update_info();
}
