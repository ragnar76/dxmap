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
/* fileops.c - file and folder operations: popups, destination, copy, move, delete */
#include "dxmap.h"

static char lastdest[PATHLEN];
static short popup_x, popup_y;

#define MAXSUB   1000
#define ITEMLEN  96

enum { K_RECENT, K_DRIVE, K_FSEL, K_HERE, K_UP, K_DIR, K_PREV, K_MORE };

/* ---- folder operations: copy, move and delete whole folder trees ----------------------
 * Every folder is listed completely first and then processed, so deleting entries never
 * disturbs a running directory search. Symbolic links (MiNT) are never followed: they
 * are copied like files and deleted as links. */
typedef struct { char **v; int n, cap; } NameList;     /* entries "D<name>" or "F<name>" */

static long fop_files;                   /* files done by the current folder operation */
static clock_t fop_last;
static char fop_err[PATHLEN];            /* path the first error happened at */

static long copy_file(const char *src, const char *dst);
static void hist_drop(Node **st, int *n, const Node *d);
static Node *find_dir(const char *path);
static void note_new_file(const char *dst, u64 size, u32 mtime);
static int cmp_names(const void *a, const void *b);
static int add_name(char ***v, int *n, int *cap, const char *nm);
static int list_subdirs(const char *dir, char ***out);
static char *make_item(const char *fmt, const char *a);
static int run_popup_tree(char **items, int n, short x, short y);
static void free_list(char **v, int n);
static void free_items(char **items, char **names, const int *kind, int n);
static int pick_folder(const char *verb, short mx, short my, char *out, int max);
static int choose_dest_fsel(const Node *n, const char *ttl, char *dst, int max);
static int choose_dest(const Node *n, const char *verb, char *dst, int max);
static int same_file(const char *a, const char *b);
static void path_too_long(const Node *n);
static int dest_ok(const char *src, const char *dst);
static void op_copy(Node *n);
static void op_move(Node *n);
static void op_delete(Node *n);
static int nl_add(NameList *l, char type, const char *nm);
static void nl_free(NameList *l);
static long list_entries(const char *dir, NameList *l);
static void fop_start(void);
static void fop_fail(const char *path, long r);
static int fop_progress(int del);
static int path_add(char *path, size_t len, const char *name);
static long copy_tree(char *src, char *dst);
static long delete_tree(char *path);
static int dest_inside(const char *src, const char *dst);
static int dir_dest_ok(const char *src, const char *dst);
static Node *note_new_dir(const char *dst);
static void fop_finish(long r, const char *what, const char *nm, Node *redo1, Node *redo2, const char *ok_de, const char *ok_en);
static void op_copy_dir(Node *n);
static void op_move_dir(Node *n);
static void op_delete_dir(Node *n);

/* copy with progress in the status bar (every 250 ms) and Esc to abort */
static long copy_file(const char *src, const char *dst)
{
    long hs, hd, r = 0, n, bufsz = 32768L, total, done = 0;
    char *buf;
    const char *name;
    _DOSTIME dt;
    int have_dt;
    clock_t last = clock();

    buf = (char *)malloc(bufsz);
    if (!buf) { bufsz = 4096L; buf = (char *)malloc(bufsz); }
    if (!buf) return -39;

    hs = Fopen(src, 0);
    if (hs < 0) { free(buf); return hs; }
    hd = Fcreate(dst, 0);
    if (hd < 0) { Fclose((short)hs); free(buf); return hd; }

    have_dt = (Fdatime(&dt, (short)hs, 0) == 0);
    total = Fseek(0L, (short)hs, 2);
    Fseek(0L, (short)hs, 0);
    name = strrchr(src, '\\'); name = name ? name + 1 : src;
    for (;;) {
        n = Fread((short)hs, bufsz, buf);
        if (n < 0) { r = n; break; }
        if (n == 0) break;
        if (Fwrite((short)hd, n, buf) != n) { r = -1; break; }
        done += n;
        if (esc_pressed()) { r = COPY_ABORT; break; }
        if ((clock_t)(clock() - last) >= 50 && total > 0) {
            last = clock();
            snprintf(status_msg, sizeof status_msg, L("Kopiere %s: %ld %%  (Esc = Abbruch)",
                                                      "Copying %s: %ld %%  (Esc = cancel)"), name,
                     (long)((double)done * 100.0 / (double)total));
            update_info();
        }
    }
    if (r == 0 && have_dt) Fdatime(&dt, (short)hd, 1);
    Fclose((short)hs);
    Fclose((short)hd);
    if (r != 0) Fdelete(dst);
    free(buf);
    return r;
}

void size_adjust(Node *d, u64 delta, int add)
{
    for (; d; d = d->parent) {
        if (add) d->size += delta;
        else     d->size = (d->size >= delta) ? d->size - delta : 0;
        if (d->parent) d->parent->child = msort(d->parent->child);
    }
}

static void hist_drop(Node **st, int *n, const Node *d)    /* d and everything below it */
{
    int i, j;
    for (i = j = 0; i < *n; i++)
        if (!is_under(st[i], d)) st[j++] = st[i];
    *n = j;
}

void node_remove(Node *n)
{
    Node *p = n->parent, **pp;
    u64 sz = n->size;
    if (!p) return;
    for (pp = &p->child; *pp; pp = &(*pp)->next)
        if (*pp == n) { *pp = n->next; break; }
    n->next = NULL;
    if (sel && is_under(sel, n)) sel = NULL;        /* memory stays in the pool until the next scan */
    if (n->isdir) {
        u32 f = 0, d = 0;
        count_tree(n, &f, &d);
        n_files = n_files > f ? n_files - f : 0;
        n_dirs  = n_dirs > d + 1 ? n_dirs - d - 1 : 0;
        if (is_under(view_root, n)) view_root = p;
        hist_drop(hist_back, &nback, n);
        hist_drop(hist_fwd, &nfwd, n);
        if (rescan_next && is_under(rescan_next, n)) rescan_next = NULL;
    } else if (n_files) n_files--;
    size_adjust(p, sz, 0);
}

static Node *find_dir(const char *path)
{
    char rp[PATHLEN], tp[PATHLEN];
    const char *p;
    Node *d;
    size_t len;

    if (!root) return NULL;
    build_path(root, rp, sizeof rp);
    strncpy(tp, path, sizeof tp - 1); tp[sizeof tp - 1] = 0;
    for (len = strlen(rp); len > 0 && (rp[len - 1] == '\\' || rp[len - 1] == '/'); ) rp[--len] = 0;
    for (len = strlen(tp); len > 0 && (tp[len - 1] == '\\' || tp[len - 1] == '/'); ) tp[--len] = 0;
    if (!ci_prefix(tp, rp)) return NULL;
    p = tp + strlen(rp);
    if (*p && *p != '\\' && *p != '/') return NULL;

    d = root;
    while (*p) {
        char comp[260];
        Node *c;
        int i = 0;
        p++;
        while (*p && *p != '\\' && *p != '/' && i < (int)sizeof comp - 1) comp[i++] = *p++;
        comp[i] = 0;
        if (!comp[0]) continue;
        for (c = d->child; c; c = c->next)
            if (c->isdir && ci_eq(c->name, comp)) break;
        if (!c) return NULL;
        d = c;
    }
    return d;
}

static void note_new_file(const char *dst, u64 size, u32 mtime)
{
    char dir[PATHLEN];
    const char *name;
    char *a, *b, *cut;
    Node *dd, *old;

    strncpy(dir, dst, sizeof dir - 1); dir[sizeof dir - 1] = 0;
    a = strrchr(dir, '\\'); b = strrchr(dir, '/');
    cut = (a > b) ? a : b;
    if (!cut) return;
    name = cut + 1;
    *cut = 0;
    dd = find_dir(dir);
    if (!dd) return;
    for (old = dd->child; old; old = old->next)
        if (!old->isdir && ci_eq(old->name, name)) { node_remove(old); break; }
    if ((old = new_node(dd, name, 0, size)) != NULL) {
        old->mtime = mtime;
        n_files++;
        dd->child = msort(dd->child);
        size_adjust(dd, size, 1);
    }
}

void finish_op(void)
{
    if (nmatch) search_clear();
    update_title();
    relayout_redraw();
    update_info();
    lists_refresh();
}

static int cmp_names(const void *a, const void *b)
{
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    while (*x && *y && ci_char((unsigned char)*x) == ci_char((unsigned char)*y)) { x++; y++; }
    return ci_char((unsigned char)*x) - ci_char((unsigned char)*y);
}

static int add_name(char ***v, int *n, int *cap, const char *nm)
{
    if (*n >= MAXSUB) return 0;
    if (*n >= *cap) {
        int nc = *cap + 32;
        char **nv = (char **)realloc(*v, nc * sizeof(char *));
        if (!nv) return 0;
        *v = nv; *cap = nc;
    }
    (*v)[*n] = strdup(nm);
    if (!(*v)[*n]) return 0;
    (*n)++;
    return 1;
}

static int list_subdirs(const char *dir, char ***out)
{
    char **v = NULL;
    int n = 0, cap = 0;
    char base[PATHLEN];
    size_t blen;

    strncpy(base, dir, sizeof base - 8); base[sizeof base - 8] = 0;
    blen = strlen(base);
    if (blen == 0 || (base[blen - 1] != '\\' && base[blen - 1] != '/')) { base[blen++] = '\\'; base[blen] = 0; }

    if (use_mint) {
        static char buf[1024];
        static XA xa;
        long h = Dopendir(base, 0);
        if (h >= 0) {
            for (;;) {
                int k = dir_next(h, base, buf, sizeof buf, &xa);
                if (k < 0) break;
                if (k > 0) continue;
                if ((xa.mode & XA_IFMT) == XA_IFDIR && !add_name(&v, &n, &cap, buf + 4)) break;
            }
            Dclosedir(h);
            goto done;
        }
        if (h != -32L) goto done;
        use_mint = 0;
    }
    {
        char pat[PATHLEN];
        _DTA *olddta = Fgetdta();
        long r;
        strcpy(pat, base); strcat(pat, "*.*");
        Fsetdta(&scan_dta);
        for (r = Fsfirst(pat, 0x17); r == 0; r = Fsnext()) {
            const char *nm = scan_dta.dta_name;
            if ((scan_dta.dta_attribute & 0x10) && !is_dots(nm) && !add_name(&v, &n, &cap, nm)) break;
        }
        Fsetdta(olddta);
    }
done:
    if (n > 1) qsort(v, n, sizeof(char *), cmp_names);
    *out = v;
    return n;
}

static char *make_item(const char *fmt, const char *a)
{
    char *it = (char *)malloc(ITEMLEN);
    if (it) snprintf(it, ITEMLEN, fmt, a);
    return it;
}

static int run_popup_tree(char **items, int n, short x, short y)
{
    OBJECT *tree;
    int i, maxw = 4, r;
    int ih = ch + 2;

    if (n <= 0) return -1;
    for (i = 0; i < n; i++) {
        int l = (int)strlen(items[i]);
        if (l > maxw) maxw = l;
    }
    tree = (OBJECT *)calloc((size_t)(n + 1), sizeof(OBJECT));
    if (!tree) return -1;

    tree[0].ob_next = -1;
    tree[0].ob_head = 1;
    tree[0].ob_tail = (short)n;
    tree[0].ob_type = G_BOX;
    tree[0].ob_flags = OF_NONE;
    tree[0].ob_state = OS_SHADOWED;
    tree[0].ob_spec.index = 0x00FF1100L;
    tree[0].ob_x = 0;
    tree[0].ob_y = 0;
    tree[0].ob_width = (short)(maxw * cw);
    tree[0].ob_height = (short)(n * ih);

    for (i = 0; i < n; i++) {
        OBJECT *o = &tree[i + 1];
        o->ob_next = (i == n - 1) ? 0 : (short)(i + 2);
        o->ob_head = -1;
        o->ob_tail = -1;
        o->ob_type = G_STRING;
        o->ob_flags = OF_SELECTABLE | ((i == n - 1) ? OF_LASTOB : OF_NONE);
        o->ob_state = OS_NORMAL;
        o->ob_spec.free_string = items[i];
        o->ob_x = 0;
        o->ob_y = (short)(i * ih);
        o->ob_width = (short)(maxw * cw);
        o->ob_height = (short)ih;
    }

    r = MenuPopUp(tree, x, y, 0, 0, 1, P_WNDW);
    free(tree);
    if (r >= 1 && r <= n) return r - 1;
    return -1;
}

static void free_list(char **v, int n)
{
    int i;
    if (!v) return;
    for (i = 0; i < n; i++) free(v[i]);
    free(v);
}

static void free_items(char **items, char **names, const int *kind, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        free(items[i]);
        if (kind[i] == K_DRIVE) free(names[i]);        /* K_DIR names belong to sub[] */
    }
}

/* returns 0 = cancelled, 1 = folder chosen (out ends with '\'), 2 = use the file selector.
 * A popup has no scrollbar, so long folder lists are split into pages that fit on the
 * screen: "< Vorherige" / "> Weitere" entries flip through them. The sub folder list is read
 * once per folder and kept while paging. */
static int pick_folder(const char *verb, short mx, short my, char *out, int max)
{
    char cur[PATHLEN];
    short x = mx, y = my;
    int rows = app.h / (ch + 3) - 2;
    int cap, result = 0;
    char **items = NULL, **names = NULL;
    int *kind = NULL;
    char **sub = NULL;
    int nsub = 0, have_sub = 0, page = 0;

    if (rows < 6) rows = 6;
    cap = rows + 40;                                   /* room for up to 26 drives */
    items = (char **)malloc(cap * sizeof(char *));
    names = (char **)malloc(cap * sizeof(char *));
    kind  = (int *)malloc(cap * sizeof(int));
    cur[0] = 0;
    if (!items || !names || !kind) goto out;

    for (;;) {
        int n = 0, r, i, len, fail = 0, done = 0, newdir = 0;
        int perpage = 0, first = 0, last = 0;
        short mb, ks;
        char t[64], label[ITEMLEN];

        if (!cur[0]) {                                           /* level 0: drives */
            long map = Drvmap();
            if (lastdest[0]) {
                safe_text(t, lastdest, 34);
                items[n] = make_item(L(" Zuletzt: %s ", " Recent: %s "), t); names[n] = NULL; kind[n++] = K_RECENT;
            }
            for (i = 0; i < 26 && n < cap - 2; i++)
                if (map & (1L << i)) {
                    char dl[4];
                    dl[0] = (char)('A' + i); dl[1] = ':'; dl[2] = '\\'; dl[3] = 0;
                    snprintf(label, sizeof label, " %c:  >", 'A' + i);
                    items[n] = strdup(label); names[n] = strdup(dl); kind[n++] = K_DRIVE;
                }
            items[n] = strdup(L(" Dateiauswahl... ", " File selector... ")); names[n] = NULL; kind[n++] = K_FSEL;
        } else {                                                 /* folder level */
            if (!have_sub) { nsub = list_subdirs(cur, &sub); have_sub = 1; }

            safe_text(t, cur, 30);
            snprintf(label, sizeof label, L(" %s hierher: %s ", " %s here: %s "), verb, t);
            items[n] = strdup(label); names[n] = NULL; kind[n++] = K_HERE;
            items[n] = strdup(L(" .. Zur" UE "ck ", " .. Back ")); names[n] = NULL; kind[n++] = K_UP;

            /* everything fits on one page, otherwise leave room for the two paging entries */
            perpage = (nsub <= rows - 2) ? nsub : rows - 4;
            if (perpage < 1) perpage = 1;
            first = page * perpage;
            if (first >= nsub) { page = 0; first = 0; }
            last = first + perpage;
            if (last > nsub) last = nsub;

            if (first > 0) {
                snprintf(label, sizeof label, L(" < Vorherige %d-%d ", " < Previous %d-%d "),
                         first - perpage + 1, first);
                items[n] = strdup(label); names[n] = NULL; kind[n++] = K_PREV;
            }
            for (i = first; i < last; i++) {
                safe_text(t, sub[i], 34);
                snprintf(label, sizeof label, " %s  >", t);
                items[n] = strdup(label); names[n] = sub[i]; kind[n++] = K_DIR;
            }
            if (last < nsub) {
                int to = last + perpage;
                if (to > nsub) to = nsub;
                snprintf(label, sizeof label, L(" > Weitere %d-%d von %d ", " > More %d-%d of %d "),
                         last + 1, to, nsub);
                items[n] = strdup(label); names[n] = NULL; kind[n++] = K_MORE;
            }
        }

        for (i = 0; i < n; i++) if (!items[i]) fail = 1;
        if (fail) { free_items(items, names, kind, n); goto out; }

        r = run_popup_tree(items, n, x, y);
        graf_mkstate(&x, &y, &mb, &ks);

        if (r < 0 || r >= n) { free_items(items, names, kind, n); goto out; }

        switch (kind[r]) {
        case K_RECENT:
            strncpy(out, lastdest, max - 1); out[max - 1] = 0; result = 1; done = 1; break;
        case K_FSEL:
            result = 2; done = 1; break;
        case K_HERE:
            strncpy(out, cur, max - 1); out[max - 1] = 0; result = 1; done = 1; break;
        case K_DRIVE:
            strcpy(cur, names[r]); newdir = 1; break;
        case K_UP:
            len = (int)strlen(cur);
            while (len > 0 && cur[len - 1] == '\\') cur[--len] = 0;
            {
                char *bs = strrchr(cur, '\\');
                if (bs) bs[1] = 0; else cur[0] = 0;              /* "C:\" -> drive list */
            }
            newdir = 1; break;
        case K_DIR:
            if (strlen(cur) + strlen(names[r]) + 2 < sizeof cur) {
                strcat(cur, names[r]); strcat(cur, "\\");
            }
            newdir = 1; break;
        case K_PREV:
            if (page > 0) page--;
            break;
        case K_MORE:
            page++;
            break;
        }
        free_items(items, names, kind, n);
        if (done) goto out;
        if (newdir) { free_list(sub, nsub); sub = NULL; nsub = 0; have_sub = 0; page = 0; }
    }
out:
    free_list(sub, nsub);
    free(items); free(names); free(kind);
    return result;
}

static int choose_dest_fsel(const Node *n, const char *ttl, char *dst, int max)
{
    static char dpath[PATHLEN], dname[260];
    int len;

    if (lastdest[0]) strcpy(dpath, lastdest);
    else {
        if (!build_path(n->parent, dpath, sizeof dpath - 2))
            snprintf(dpath, sizeof dpath - 2, "%s", scan_root);   /* fsel needs a '\\' in it */
        len = (int)strlen(dpath);
        if (len > 0 && dpath[len - 1] != '\\') { dpath[len++] = '\\'; dpath[len] = 0; }
    }
    strncpy(dname, n->name, sizeof dname - 1); dname[sizeof dname - 1] = 0;
    len = FselInput(dpath, dname, "*.*", (char *)ttl, NULL, NULL);
    post_full_redraw();
    if (!len) return 0;
    if (!dname[0]) return 0;

    strncpy(lastdest, dpath, sizeof lastdest - 1); lastdest[sizeof lastdest - 1] = 0;
    len = (int)strlen(dpath);
    if (len > 0 && dpath[len - 1] != '\\' && dpath[len - 1] != '/') { dpath[len++] = '\\'; dpath[len] = 0; }
    if (len + (int)strlen(dname) + 1 >= max) return 0;
    strcpy(dst, dpath);
    strcat(dst, dname);
    return 1;
}

static int choose_dest(const Node *n, const char *verb, char *dst, int max)
{
    char folder[PATHLEN], ttl[48];
    int r, len;

    r = pick_folder(verb, popup_x, popup_y, folder, sizeof folder);
    if (r == 0) return 0;
    if (r == 2) {
        snprintf(ttl, sizeof ttl, L("%s nach", "%s to"), verb);
        return choose_dest_fsel(n, ttl, dst, max);
    }
    strncpy(lastdest, folder, sizeof lastdest - 1); lastdest[sizeof lastdest - 1] = 0;
    len = (int)strlen(folder);
    if (len > 0 && folder[len - 1] != '\\' && folder[len - 1] != '/') { folder[len++] = '\\'; folder[len] = 0; }
    if (len + (int)strlen(n->name) + 1 >= max) return 0;
    strcpy(dst, folder);
    strcat(dst, n->name);
    return 1;
}

/* Same file? Under MiNT/MagiC one file can have several spellings (U:\c\x, C:\X, case
 * differences, links), so compare device + inode there. String compare only as fallback. */
static int same_file(const char *a, const char *b)
{
    if (use_mint) {
        static XA xa, xb;
        if (Fxattr(0, a, &xa) == 0) {
            if (Fxattr(0, b, &xb) != 0) return 0;        /* target does not exist */
            return xa.dev == xb.dev && xa.ino == xb.ino;
        }
    }
    return ci_eq(a, b);
}

static void path_too_long(const Node *n)
{
    err_alert(L("Pfad zu lang", "Path too long"), n->name, -64L);           /* -64 = ERANGE */
}

static int dest_ok(const char *src, const char *dst)
{
    if (same_file(src, dst)) {
        FormAlert(1, (char *)L("[1][Quelle und Ziel sind|identisch.][ OK ]",
                               "[1][Source and destination|are the same.][ OK ]"));
        return 0;
    }
    if (file_exists(dst)) {
        if (FormAlert(2, (char *)L("[2][Die Zieldatei existiert.|\232berschreiben?][Ja|Nein]",
                                   "[2][The destination exists.|Overwrite it?][Yes|No]")) != 1)
            return 0;
        return 2;
    }
    return 1;
}

static void op_copy(Node *n)
{
    char src[PATHLEN], dst[PATHLEN], nm[300];
    long r;
    int ok;
    u64 size = n->size;
    u32 mt = n->mtime;

    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    if (!choose_dest(n, L("Kopieren", "Copy"), dst, sizeof dst)) return;
    if (!(ok = dest_ok(src, dst))) return;

    graf_mouse(BUSYBEE, 0L);
    r = copy_file(src, dst);
    graf_mouse(ARROW, 0L);
    if (r == COPY_ABORT) {
        snprintf(status_msg, sizeof status_msg, L("Kopieren abgebrochen: %s", "Copy cancelled: %s"), n->name);
        update_info();
        return;
    }
    if (r < 0) { status_msg[0] = 0; err_alert(L("Kopieren fehlgeschlagen", "Copy failed"), n->name, r); return; }

    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;
    note_new_file(dst, size, mt);
    snprintf(status_msg, sizeof status_msg, L("Kopiert: %s", "Copied: %s"), nm);
    finish_op();
}

static void op_move(Node *n)
{
    char src[PATHLEN], dst[PATHLEN], nm[300];
    long r;
    int ok, copied = 0;
    u64 size = n->size;
    u32 mt = n->mtime;

    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    if (!choose_dest(n, L("Verschieben", "Move"), dst, sizeof dst)) return;
    if (!(ok = dest_ok(src, dst))) return;
    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;

    graf_mouse(BUSYBEE, 0L);
    if (ok == 2) Fdelete(dst);
    r = Frename(0, src, dst);
    if (r < 0) {
        r = copy_file(src, dst);
        if (r == 0) {
            copied = 1;
            if (Fdelete(src) < 0) copied = 2;
        }
    }
    graf_mouse(ARROW, 0L);
    if (r == COPY_ABORT) {
        snprintf(status_msg, sizeof status_msg, L("Verschieben abgebrochen: %s", "Move cancelled: %s"), nm);
        update_info();
        return;
    }
    if (r < 0) { status_msg[0] = 0; err_alert(L("Verschieben fehlgeschlagen", "Move failed"), nm, r); return; }

    if (copied != 2) node_remove(n);
    note_new_file(dst, size, mt);
    if (copied == 2)
        snprintf(status_msg, sizeof status_msg, L("Kopiert, Quelle nicht gel" OE "scht: %s",
                                                  "Copied, source not deleted: %s"), nm);
    else
        snprintf(status_msg, sizeof status_msg, L("Verschoben: %s", "Moved: %s"), nm);
    finish_op();
}

static void op_delete(Node *n)
{
    char src[PATHLEN], b[300], t[48], sz[40], nm[300];
    long r;

    safe_text(t, n->name, 36);
    fmt_size(n->size, sz);
    sprintf(b, L("[2][Datei l" OE "schen?|%s|%s][L" OE "schen|Abbruch]",
                 "[2][Delete file?|%s|%s][Delete|Cancel]"), t, sz);
    if (FormAlert(2, b) != 1) return;

    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;
    r = Fdelete(src);
    if (r < 0) { err_alert(L("L" OE "schen fehlgeschlagen", "Delete failed"), nm, r); return; }

    node_remove(n);
    snprintf(status_msg, sizeof status_msg, L("Gel" OE "scht: %s", "Deleted: %s"), nm);
    finish_op();
}

static int nl_add(NameList *l, char type, const char *nm)
{
    size_t len = strlen(nm);
    char *e;
    if (l->n >= l->cap) {
        int nc = l->cap ? l->cap * 2 : 32;
        char **nv = (char **)realloc(l->v, nc * sizeof(char *));
        if (!nv) return 0;
        l->v = nv; l->cap = nc;
    }
    if (!(e = (char *)malloc(len + 2))) return 0;
    e[0] = type;
    memcpy(e + 1, nm, len + 1);
    l->v[l->n++] = e;
    return 1;
}

static void nl_free(NameList *l)
{
    int i;
    for (i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    l->v = NULL; l->n = l->cap = 0;
}

/* all entries of dir (hidden ones too, no volume label); < 0 = error */
static long list_entries(const char *dir, NameList *l)
{
    char base[PATHLEN];
    size_t blen;

    strncpy(base, dir, sizeof base - 8); base[sizeof base - 8] = 0;
    blen = strlen(base);
    if (blen == 0 || (base[blen - 1] != '\\' && base[blen - 1] != '/')) { base[blen++] = '\\'; base[blen] = 0; }

    if (use_mint) {
        static char buf[1024];
        static XA xa;
        long h = Dopendir(base, 0), r = 0;
        if (h >= 0) {
            for (;;) {
                int k = dir_next(h, base, buf, sizeof buf, &xa);
                if (k < 0) break;
                if (k > 0) continue;
                if (!nl_add(l, (xa.mode & XA_IFMT) == XA_IFDIR ? 'D' : 'F', buf + 4)) { r = -39; break; }
            }
            Dclosedir(h);
            return r;
        }
        if (h != -32L) return h;
        use_mint = 0;
    }
    {
        char pat[PATHLEN];
        _DTA *olddta = Fgetdta();
        long r;
        strcpy(pat, base); strcat(pat, "*.*");
        Fsetdta(&scan_dta);
        for (r = Fsfirst(pat, 0x17); r == 0; r = Fsnext()) {
            const char *nm = scan_dta.dta_name;
            if (is_dots(nm) || (scan_dta.dta_attribute & 0x08)) continue;
            if (!nl_add(l, (scan_dta.dta_attribute & 0x10) ? 'D' : 'F', nm)) { Fsetdta(olddta); return -39; }
        }
        Fsetdta(olddta);
        return (r == -33L || r == -49L) ? 0 : r;          /* no (more) files is fine */
    }
}

static void fop_start(void)
{
    fop_files = 0; fop_err[0] = 0;
    fop_last = clock();
}

static void fop_fail(const char *path, long r)
{
    if (r < 0 && r != COPY_ABORT && !fop_err[0]) {
        strncpy(fop_err, path, sizeof fop_err - 1); fop_err[sizeof fop_err - 1] = 0;
    }
}

/* progress in the status bar every 250 ms; returns 1 if Esc was pressed */
static int fop_progress(int del)
{
    if ((clock_t)(clock() - fop_last) < 50) return 0;
    fop_last = clock();
    snprintf(status_msg, sizeof status_msg,
             del ? L("L" OE "sche: %ld Dateien  (Esc = Abbruch)", "Deleting: %ld files  (Esc = cancel)")
                 : L("Kopiere: %ld Dateien  (Esc = Abbruch)", "Copying: %ld files  (Esc = cancel)"), fop_files);
    update_info();
    return esc_pressed();
}

/* append "\name" to path (in place, PATHLEN buffer); 0 if too long */
static int path_add(char *path, size_t len, const char *name)
{
    if (len + strlen(name) + 2 > PATHLEN) return 0;
    path[len] = '\\';
    strcpy(path + len + 1, name);
    return 1;
}

static long copy_tree(char *src, char *dst)
{
    NameList l = { NULL, 0, 0 };
    size_t ls = strlen(src), ld = strlen(dst);
    long r = Dcreate(dst);
    int i;

    if (r < 0 && !is_dir(dst)) { fop_fail(dst, r); return r; }
    r = list_entries(src, &l);
    if (r < 0) fop_fail(src, r);
    for (i = 0; r >= 0 && i < l.n; i++) {
        const char *nm = l.v[i] + 1;
        if (!path_add(src, ls, nm) || !path_add(dst, ld, nm)) { src[ls] = 0; fop_fail(src, r = -64L); break; }
        if (l.v[i][0] == 'D') r = copy_tree(src, dst);
        else {
            r = copy_file(src, dst);
            if (r == 0) fop_files++;
            else        fop_fail(src, r);
        }
        src[ls] = 0; dst[ld] = 0;
        if (r == 0 && fop_progress(0)) r = COPY_ABORT;
    }
    src[ls] = 0; dst[ld] = 0;
    nl_free(&l);
    return r;
}

static long delete_tree(char *path)
{
    NameList l = { NULL, 0, 0 };
    size_t lp = strlen(path);
    long r = list_entries(path, &l);
    int i;

    if (r < 0) fop_fail(path, r);
    for (i = 0; r >= 0 && i < l.n; i++) {
        if (!path_add(path, lp, l.v[i] + 1)) { fop_fail(path, r = -64L); break; }
        if (l.v[i][0] == 'D') r = delete_tree(path);
        else {
            r = Fdelete(path);
            if (r == 0) fop_files++;
            else        fop_fail(path, r);
        }
        path[lp] = 0;
        if (r == 0 && fop_progress(1)) r = COPY_ABORT;
    }
    path[lp] = 0;
    nl_free(&l);
    if (r >= 0) {
        r = Ddelete(path);
        if (r < 0) fop_fail(path, r);
    }
    return r;
}

/* is dst the folder src itself or somewhere below it? */
static int dest_inside(const char *src, const char *dst)
{
    char t[PATHLEN];
    char *cut;
    strncpy(t, dst, sizeof t - 1); t[sizeof t - 1] = 0;
    for (;;) {
        if (same_file(src, t)) return 1;
        cut = strrchr(t, '\\');
        if (!cut || cut - t <= 2) return 0;              /* "C:\" reached */
        *cut = 0;
    }
}

/* 0 = cancel, 1 = new folder, 2 = merge into an existing folder */
static int dir_dest_ok(const char *src, const char *dst)
{
    if (dest_inside(src, dst)) {
        FormAlert(1, (char *)L("[1][Das Ziel liegt im|Quellordner.][ OK ]",
                               "[1][The destination is inside|the source folder.][ OK ]"));
        return 0;
    }
    if (is_dir(dst)) {
        if (FormAlert(2, (char *)L("[2][Der Zielordner existiert.|Zusammenf" UE "hren? Gleich-|namige Dateien werden|" UE "berschrieben.][Ja|Nein]",
                                   "[2][The folder exists.|Merge? Files with the|same name are replaced.][Yes|No]")) != 1)
            return 0;
        return 2;
    }
    if (file_exists(dst)) {
        FormAlert(1, (char *)L("[1][Am Ziel gibt es schon|eine Datei mit dem Namen.][ OK ]",
                               "[1][A file with this name|exists at the destination.][ OK ]"));
        return 0;
    }
    return 1;
}

/* the tree node of a folder that was just created or filled on disk, or NULL */
static Node *note_new_dir(const char *dst)
{
    char dir[PATHLEN];
    char *cut;
    Node *dd, *c;
    strncpy(dir, dst, sizeof dir - 1); dir[sizeof dir - 1] = 0;
    cut = strrchr(dir, '\\');
    if (!cut) return NULL;
    *cut = 0;
    if (!is_dir(dst) || !(dd = find_dir(dir))) return NULL;   /* not created, or outside the tree */
    for (c = dd->child; c; c = c->next)
        if (c->isdir && ci_eq(c->name, cut + 1)) return c;
    if ((c = new_node(dd, cut + 1, 1, 0)) != NULL) n_dirs++;
    return c;
}

/* status text, the error alert and the re-reading after a folder operation */
static void fop_finish(long r, const char *what, const char *nm, Node *redo1, Node *redo2,
                       const char *ok_de, const char *ok_en)
{
    if (r < 0 && r != COPY_ABORT) {
        status_msg[0] = 0;
        err_alert(what, fop_err[0] ? fop_err : nm, r);
    }
    if (r == COPY_ABORT)
        snprintf(status_msg, sizeof status_msg, L("Abgebrochen: %s (%ld Dateien erledigt)",
                                                  "Cancelled: %s (%ld files done)"), nm, fop_files);
    else if (r < 0)
        snprintf(status_msg, sizeof status_msg, L("Fehler: %s (%ld Dateien erledigt)",
                                                  "Error: %s (%ld files done)"), nm, fop_files);
    else
        snprintf(status_msg, sizeof status_msg, L(ok_de, ok_en), nm, fop_files);
    if (redo2 && redo1 && is_under(redo2, redo1)) redo2 = NULL;
    if (redo1 && redo2 && is_under(redo1, redo2)) { redo1 = redo2; redo2 = NULL; }
    if (!redo1) { redo1 = redo2; redo2 = NULL; }
    if (redo1) {
        char msg[sizeof status_msg];
        strcpy(msg, status_msg);
        rescan_next = redo2;
        rescan_dir(redo1);
        strcpy(status_msg, msg);
        keep_msg = 1;
        update_info();
    } else
        finish_op();
}

static void op_copy_dir(Node *n)
{
    char src[PATHLEN], dst[PATHLEN], nm[300];
    long r;

    if (!n->parent) return;
    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    strip_slash(src);
    if (!choose_dest(n, L("Kopieren", "Copy"), dst, sizeof dst)) return;
    strip_slash(dst);
    if (!dir_dest_ok(src, dst)) return;
    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;

    fop_start();
    graf_mouse(BUSYBEE, 0L);
    r = copy_tree(src, dst);
    graf_mouse(ARROW, 0L);
    fop_finish(r, L("Kopieren fehlgeschlagen", "Copy failed"), nm, note_new_dir(dst), NULL,
               "Ordner kopiert: %s (%ld Dateien)", "Folder copied: %s (%ld files)");
}

static void op_move_dir(Node *n)
{
    char src[PATHLEN], dst[PATHLEN], nm[300];
    long r = -1;
    int ok, gone = 0;
    Node *redo_src = NULL;

    if (!n->parent) return;
    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    strip_slash(src);
    if (!choose_dest(n, L("Verschieben", "Move"), dst, sizeof dst)) return;
    strip_slash(dst);
    if (!(ok = dir_dest_ok(src, dst))) return;
    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;

    fop_start();
    graf_mouse(BUSYBEE, 0L);
    if (ok == 1 && Frename(0, src, dst) == 0) { r = 0; gone = 1; }   /* same drive: just rename */
    else {
        r = copy_tree(src, dst);
        if (r == 0) {
            long k = fop_files;
            r = delete_tree(src);
            fop_files = k;
            gone = (r == 0);
        }
    }
    graf_mouse(ARROW, 0L);
    if (gone) node_remove(n);
    else if (r != 0 || is_dir(src)) redo_src = n;        /* partly copied or partly deleted */
    fop_finish(r, L("Verschieben fehlgeschlagen", "Move failed"), nm, note_new_dir(dst), redo_src,
               "Ordner verschoben: %s", "Folder moved: %s");
}

static void op_delete_dir(Node *n)
{
    char src[PATHLEN], b[300], t[48], sz[40], nm[300];
    u32 f = 0, d = 0;
    long r;

    if (!n->parent) return;
    safe_text(t, n->name, 28);
    fmt_size(n->size, sz);
    count_tree(n, &f, &d);
    sprintf(b, L("[3][Ordner mit Inhalt l" OE "schen?|%s|%s, %lu Dateien|%lu Ordner][L" OE "schen|Abbruch]",
                 "[3][Delete folder and contents?|%s|%s, %lu files|%lu folders][Delete|Cancel]"),
            t, sz, (unsigned long)f, (unsigned long)d);
    if (FormAlert(2, b) != 1) return;

    if (!build_path(n, src, sizeof src)) { path_too_long(n); return; }
    strip_slash(src);
    strncpy(nm, n->name, sizeof nm - 1); nm[sizeof nm - 1] = 0;

    fop_start();
    graf_mouse(BUSYBEE, 0L);
    r = delete_tree(src);
    graf_mouse(ARROW, 0L);
    if (r == 0) {
        node_remove(n);
        fop_finish(r, "", nm, NULL, NULL, "Ordner gel" OE "scht: %s (%ld Dateien)", "Folder deleted: %s (%ld files)");
    } else
        fop_finish(r, L("L" OE "schen fehlgeschlagen", "Delete failed"), nm, n, NULL, "", "");
}

void file_popup(Node *n, short mx, short my)
{
    enum { P_OPEN, P_SHOW, P_COPY, P_MOVE, P_DEL, P_AVDEL, P_RESCAN, P_DIR };
    static char diritem[40];
    char *items[9], t[24];
    int kind[9], n_ = 0, r;

    if (n->flags & NF_FREE) return;                 /* not a real file */
    if (AV_CAN_OPEN)  { items[n_] = (char *)L("  " OEC "ffnen  ", "  Open  ");                kind[n_++] = P_OPEN; }
    if (AV_CAN_XWIND) { items[n_] = (char *)L("  Im Desktop zeigen  ", "  Show on desktop  "); kind[n_++] = P_SHOW; }
    items[n_] = (char *)L("  Kopieren...  ", "  Copy...  ");                                  kind[n_++] = P_COPY;
    items[n_] = (char *)L("  Verschieben...  ", "  Move...  ");                               kind[n_++] = P_MOVE;
    items[n_] = (char *)L("  L" OE "schen  ", "  Delete  ");                                  kind[n_++] = P_DEL;
    if (AV_CAN_DEL)   { items[n_] = (char *)L("  " UE "ber Desktop l" OE "schen  ", "  Delete via desktop  ");
                        kind[n_++] = P_AVDEL; }
    items[n_] = (char *)L("  Ordner neu einlesen  ", "  Re-read folder  ");                   kind[n_++] = P_RESCAN;
    safe_text(t, n->parent->name, 20);                 /* operations on the folder of the file */
    snprintf(diritem, sizeof diritem, L("  Ordner %s ...  ", "  Folder %s ...  "), t);
    items[n_] = diritem;                                                                      kind[n_++] = P_DIR;
    busy = 1;
    popup_x = mx; popup_y = my;
    select_node(n);
    r = run_popup_tree(items, n_, mx, my);
    busy = 0;
    if (r < 0 || r >= n_) return;
    switch (kind[r]) {
    case P_OPEN:   av_open_file(n); break;
    case P_SHOW:   av_show(n); break;
    case P_COPY:   op_copy(n); break;
    case P_MOVE:   op_move(n); break;
    case P_DEL:    op_delete(n); break;
    case P_AVDEL:  av_delete(n); break;
    case P_RESCAN: rescan_dir(n->parent); break;
    case P_DIR:    dir_popup(n->parent, mx, my); break;
    }
}

/* right click on a folder: lumped folder cell, folder frame or path bar */
void dir_popup(Node *n, short mx, short my)
{
    enum { D_RESCAN, D_ZOOM, D_SHOW, D_COPY, D_MOVE, D_DEL, D_AVDEL };
    char *items[8];
    int kind[8], n_ = 0, r;

    items[n_] = (char *)L("  Ordner neu einlesen  ", "  Re-read folder  ");            kind[n_++] = D_RESCAN;
    if (n != view_root) { items[n_] = (char *)L("  Hineinzoomen  ", "  Zoom in  ");      kind[n_++] = D_ZOOM; }
    if (AV_CAN_XWIND) { items[n_] = (char *)L("  Im Desktop " OEC "ffnen  ", "  Open on desktop  "); kind[n_++] = D_SHOW; }
    if (n->parent) {                                 /* not the scanned folder itself */
        items[n_] = (char *)L("  Kopieren...  ", "  Copy...  ");                        kind[n_++] = D_COPY;
        items[n_] = (char *)L("  Verschieben...  ", "  Move...  ");                     kind[n_++] = D_MOVE;
        items[n_] = (char *)L("  L" OE "schen  ", "  Delete  ");                        kind[n_++] = D_DEL;
        if (AV_CAN_DEL) { items[n_] = (char *)L("  " UE "ber Desktop l" OE "schen  ", "  Delete via desktop  ");
                          kind[n_++] = D_AVDEL; }
    }
    busy = 1;
    popup_x = mx; popup_y = my;
    if (n != view_root) select_node(n);
    r = run_popup_tree(items, n_, mx, my);
    busy = 0;
    if (r < 0 || r >= n_) return;
    switch (kind[r]) {
    case D_RESCAN: rescan_dir(n); break;
    case D_ZOOM:   set_view(n, 1); break;
    case D_SHOW:   av_show(n); break;
    case D_COPY:   op_copy_dir(n); break;
    case D_MOVE:   op_move_dir(n); break;
    case D_DEL:    op_delete_dir(n); break;
    case D_AVDEL:  av_delete(n); break;
    }
}
