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
/* scan.c - tree nodes, memory pool, reading folders, (re-)scanning */
#include "dxmap.h"

static char excl[12][40];
static Node *partial;                   /* folder being re-read (partial scan) */
static u64   partial_old;

static const struct { char ext[6]; unsigned char hue; } exttab[] = {
    {"PRG",1},{"APP",1},{"TOS",1},{"TTP",1},{"GTP",1},{"ACC",1},{"CPX",1},
    {"EXE",1},{"COM",1},{"DLL",1},{"SO",1},
    {"ZIP",2},{"LZH",2},{"LHA",2},{"ARC",2},{"ZOO",2},{"GZ",2},{"TGZ",2},
    {"TAR",2},{"BZ2",2},{"7Z",2},{"RAR",2},{"MSA",2},{"ST",2},{"STX",2},
    {"DIM",2},{"ATR",2},
    {"INF",3},{"CNF",3},{"CFG",3},{"INI",3},{"SYS",3},{"SET",3},{"RSC",3},
    {"RSO",3},{"DEF",3},
    {"IMG",4},{"PI1",4},{"PI2",4},{"PI3",4},{"NEO",4},{"TNY",4},{"DEG",4},
    {"GIF",4},{"JPG",4},{"JPEG",4},{"PNG",4},{"BMP",4},{"TIF",4},{"TGA",4},
    {"IFF",4},{"PCX",4},{"PC1",4},{"PC2",4},{"PC3",4},
    {"MOD",5},{"MP3",5},{"MP2",5},{"WAV",5},{"AVR",5},{"SND",5},{"SNDH",5},
    {"YM",5},{"OGG",5},{"MID",5},{"AIF",5},{"AIFF",5},{"FLAC",5},
    {"FLI",6},{"FLC",6},{"AVI",6},{"MPG",6},{"MPEG",6},{"MP4",6},{"FLM",6},
    {"MOV",6},
    {"TXT",7},{"DOC",7},{"ASC",7},{"RTF",7},{"HTM",7},{"HTML",7},{"PDF",7},
    {"HYP",7},{"1ST",7},{"MD",7},{"TEX",7},
    {"C",8},{"H",8},{"S",8},{"ASM",8},{"CPP",8},{"PAS",8},{"BAS",8},
    {"LUA",8},{"PY",8},{"O",8},{"A",8},
    {"FNT",9},{"VDI",9},{"DRV",9},{"DEV",9},{"TTF",9},{"OTF",9},{"LDG",9},
    {"SLB",9},{"XFS",9},{"XIF",9},
    {"DAT",10},{"DB",10},{"BIN",10},{"DBF",10},{"CSV",10},{"XML",10},
    {"JSON",10},{"MAP",10},
    {"BAK",11},{"TMP",11},{"OLD",11},{"$$$",11},{"LOG",11},{"CHK",11}
};

/* Extension lookup: all extensions in exttab have at most 4 characters, so they are
 * packed into one 32 bit key (upper case) and found by binary search with plain integer
 * compares, instead of a linear strcmp() over the whole table (measured with key D:
 * about 8 % of the scan time). The table is sorted once on first use. */
#define NEXT  ((int)(sizeof exttab / sizeof exttab[0]))
static u32           ext_key[NEXT];
static unsigned char ext_hue[NEXT];
static int           ext_ready;

/* Block allocator for the tree: node and name come in ONE piece from 32 KB blocks
 * instead of calloc() + strdup() per entry. Measured with key D this was about a third
 * of the scan time (two mintlib mallocs per file). Single nodes are never freed: a
 * removed node (file deleted/moved) just stays unused until the next scan, which drops
 * all blocks at once (pool_free_all). */
#define POOL_BLOCK  32768L
#define POOL_ALIGN  ((long)sizeof(void *) > 4 ? 7L : 3L)   /* 4 bytes on 68k, 8 on 64 bit hosts (tests) */

typedef struct pblock { struct pblock *next; long used, size; } PBlock;
static PBlock *pool;

_DTA scan_dta;
#define XA_IFREG  0100000

int use_dx = 1;

/* Files of 4 GB and more: XATTR has only 32 bits for the size, so ask Fstat64 (MiNT 1.15.12
 * and later), which also has the upper 32 bits. Only for files whose allocated blocks reach
 * 4 GB or whose size looks clipped, so the scan does not get slower. */
static int use_stat64 = 1;

static void init_ext(void);
static unsigned char hue_for_name(const char *name);
static void *pool_alloc(long n);
static void finish_dir(Node *d);
static int excluded(const char *base, const char *nm);
static u64 big_size(const char *base, const char *nm, const XA *xa);
static int scan_dir_mint(Node *d, const char *dir);
static void hist_purge(Node **st, int *n, const Node *d);

static void init_ext(void)
{
    int i, j;
    for (i = 0; i < NEXT; i++) {
        const char *e = exttab[i].ext;
        u32 k = 0;
        while (*e) k = (k << 8) | (unsigned char)*e++;
        for (j = i; j > 0 && ext_key[j - 1] > k; j--) {     /* insertion sort, once */
            ext_key[j] = ext_key[j - 1];
            ext_hue[j] = ext_hue[j - 1];
        }
        ext_key[j] = k;
        ext_hue[j] = exttab[i].hue;
    }
    ext_ready = 1;
}

static unsigned char hue_for_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    unsigned long hash = 0;
    u32 key = 0;
    int i;

    if (!dot || dot == name || !dot[1]) return 0;
    dot++;
    for (i = 0; dot[i]; i++) {
        unsigned char c = (unsigned char)dot[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        hash = hash * 31UL + c;
        key = (key << 8) | c;
    }
    if (i <= 4) {
        int lo = 0, hi = NEXT - 1;
        if (!ext_ready) init_ext();
        while (lo <= hi) {
            int mid = (lo + hi) >> 1;
            if (ext_key[mid] == key) return ext_hue[mid];
            if (ext_key[mid] < key) lo = mid + 1; else hi = mid - 1;
        }
    }
    return (unsigned char)(0x80 | (1 + hash % (NHUES - 1)));   /* 0x80: not in the table */
}

static void *pool_alloc(long n)
{
    char *p;
    n = (n + POOL_ALIGN) & ~POOL_ALIGN;                  /* keep nodes aligned */
    if (!pool || pool->used + n > pool->size) {
        long sz = (n + (long)sizeof(PBlock) > POOL_BLOCK) ? n + (long)sizeof(PBlock) : POOL_BLOCK;
        PBlock *b = (PBlock *)malloc(sz);
        if (!b) return NULL;
        b->next = pool;
        b->used = ((long)sizeof(PBlock) + POOL_ALIGN) & ~POOL_ALIGN;
        b->size = sz;
        pool = b;
    }
    p = (char *)pool + pool->used;
    pool->used += n;
    return p;
}

void pool_free_all(void)
{
    while (pool) { PBlock *nx = pool->next; free(pool); pool = nx; }
}

Node *new_node(Node *parent, const char *name, int isdir, u64 size)
{
    clock_t ta = probing ? clock() : 0, tb;
    size_t len = strlen(name);
    Node *n = (Node *)pool_alloc((long)(sizeof(Node) + len + 1));
    if (!n) return NULL;
    memset(n, 0, sizeof(Node));
    n->name = (char *)(n + 1);
    memcpy(n->name, name, len + 1);
    n->parent = parent;
    n->isdir  = (unsigned char)isdir;
    n->size   = size;
    if (parent) { n->next = parent->child; parent->child = n; }
    tb = probing ? clock() : 0;
    if (!isdir) {
        unsigned char h = hue_for_name(name);
        n->hue = h & 0x7F;
        if (h & 0x80) n->flags |= NF_UNKNOWN;
    }
    if (probing) {
        clock_t tc = isdir ? tb : clock();
        t_hue  += tc - tb;
        t_node += tc - ta;
    }
    return n;
}

Node *msort(Node *l)
{
    Node *a, *b, *slow, *fast, head, *t;
    if (!l || !l->next) return l;
    slow = l; fast = l->next;
    while (fast && fast->next) { slow = slow->next; fast = fast->next->next; }
    b = slow->next; slow->next = NULL;
    a = msort(l); b = msort(b);
    t = &head;
    while (a && b) {
        if (a->size >= b->size) { t->next = a; a = a->next; }
        else                    { t->next = b; b = b->next; }
        t = t->next;
    }
    t->next = a ? a : b;
    return head.next;
}

static void finish_dir(Node *d)
{
    Node *c;
    u64 sum = 0;
    for (c = d->child; c; c = c->next) {
        if (c->isdir) finish_dir(c);
        sum += c->size;
    }
    d->size  = sum;
    d->child = msort(d->child);
}

int is_dots(const char *nm)
{
    return nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0));
}

int dir_next(long h, const char *base, char *buf, size_t bufsz, XA *xa)
{
    static char full[PATHLEN];
    const char *nm;
    long r, xr = 0;

    if (use_dx) {
        r = Dxreaddir((short)bufsz, h, buf, xa, &xr);
        if (r == -32L) { use_dx = 0; return 1; }
        if (r != 0) return -1;
        nm = buf + 4;
        if (is_dots(nm) || xr != 0) return 1;
    } else {
        r = Dreaddir((short)bufsz, h, buf);
        if (r != 0) return -1;
        nm = buf + 4;
        if (is_dots(nm)) return 1;
        if (strlen(base) + strlen(nm) >= sizeof full) return 1;
        strcpy(full, base); strcat(full, nm);
        if (Fxattr(1, full, xa) < 0) return 1;
    }
    return 0;
}

/* ',' or ';' separated list -> excl[]; '/' becomes '\', trailing '\' dropped */
void parse_excl(void)
{
    const char *p = excl_str;
    nexcl = 0;
    while (*p && nexcl < 12) {
        int n = 0;
        while (*p == ';' || *p == ',' || *p == ' ') p++;
        while (*p && *p != ';' && *p != ',' && n < 39) {
            excl[nexcl][n++] = (*p == '/') ? '\\' : *p;
            p++;
        }
        while (n > 0 && (excl[nexcl][n - 1] == ' ' || excl[nexcl][n - 1] == '\\')) n--;
        excl[nexcl][n] = 0;
        if (n) nexcl++;
        while (*p && *p != ';' && *p != ',') p++;
    }
}

/* base ends with '\'; an entry with ':' or '\' is a full path, otherwise a folder name */
static int excluded(const char *base, const char *nm)
{
    char full[PATHLEN];
    int i;
    if (nexcl < 0) parse_excl();
    if (!nexcl) return 0;
    if (strlen(base) + strlen(nm) >= sizeof full) return 0;
    strcpy(full, base); strcat(full, nm);
    for (i = 0; i < nexcl; i++) {
        if (strchr(excl[i], ':') || strchr(excl[i], '\\')) { if (ci_eq(full, excl[i])) return 1; }
        else if (ci_eq(nm, excl[i])) return 1;
    }
    return 0;
}

static u64 big_size(const char *base, const char *nm, const XA *xa)
{
    static char full[PATHLEN];
    static struct stat st;
    u64 sz = (u64)(unsigned long)xa->size;
    u64 alloc = (u64)(unsigned long)xa->blocks * (unsigned long)xa->blksize;
    if (!use_stat64 || (alloc < 0x100000000ULL && (unsigned long)xa->size != 0xFFFFFFFFUL &&
                        (unsigned long)xa->size != 0x7FFFFFFFUL))
        return sz;
    if (strlen(base) + strlen(nm) >= sizeof full) return sz;
    strcpy(full, base); strcat(full, nm);
    {
        long r = Fstat64(1, full, &st);
        if (r == -32L) { use_stat64 = 0; return sz; }   /* kernel without Fstat64 */
        if (r < 0) return sz;
    }
    return ((u64)st.__st_hi_size << 32) | (u64)(unsigned long)st.st_size;
}

static int scan_dir_mint(Node *d, const char *dir)
{
    static char buf[1024];
    static XA xa;
    char base[PATHLEN];
    size_t blen;
    long h;

    strncpy(base, dir, sizeof base - 3); base[sizeof base - 3] = 0;
    blen = strlen(base);
    if (blen == 0 || base[blen - 1] == ':') base[blen++] = '\\';
    base[blen] = 0;

    h = Dopendir(base, 0);
    if (h == -32L) return -1;
    if (h < 0) return 0;

    if (base[blen - 1] != '\\') { base[blen++] = '\\'; base[blen] = 0; }

    for (;;) {
        const char *nm;
        int k = dir_next(h, base, buf, sizeof buf, &xa);
        if (k < 0) break;
        if (k > 0) continue;
        nm = buf + 4;
        if (!show_hidden && (xa.attr & 0x06)) continue;
        if ((xa.mode & XA_IFMT) == XA_IFDIR) {
            Node *n;
            if (excluded(base, nm)) continue;
            n = new_node(d, nm, 1, 0);
            if (!n) { oom = 1; break; }
            n->todo = todo; todo = n; n_dirs++;
        } else if ((xa.mode & XA_IFMT) == XA_IFREG) {
            Node *n = new_node(d, nm, 0, big_size(base, nm, &xa));
            if (!n) { oom = 1; break; }
            /* XATTR: mtime (time) then mdate (date) as two words */
            n->mtime = ((xa.mtime & 0xFFFFUL) << 16) | (xa.mtime >> 16);
            n_files++;
        }
    }
    Dclosedir(h);
    return 0;
}

void scan_step(void)
{
    static char path[PATHLEN], fbase[PATHLEN];
    Node *d = todo;
    _DTA *olddta;
    long r;

    if (!d) { scanning = 0; return; }
    todo = d->todo;

    if (!build_path(d, path, (int)sizeof(path) - 8)) {     /* path too long: skip folder */
        if (!todo) scanning = 0;
        return;
    }

    if (use_mint) {
        if (scan_dir_mint(d, path) == 0) {
            if (oom) todo = NULL;
            if (!todo) scanning = 0;
            return;
        }
        use_mint = 0;
    }

    strcpy(fbase, path); strcat(fbase, "\\");
    strcat(path, "\\*.*");
    olddta = Fgetdta();
    Fsetdta(&scan_dta);
    r = Fsfirst(path, scan_mask);
    while (r == 0) {
        const char *nm = scan_dta.dta_name;
        int dots = (nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0)));
        if (!dots && !(scan_dta.dta_attribute & 0x08)) {
            if (scan_dta.dta_attribute & 0x10) {
                Node *n;
                if (excluded(fbase, nm)) { r = Fsnext(); continue; }
                n = new_node(d, nm, 1, 0);
                if (!n) { oom = 1; break; }
                n->todo = todo; todo = n; n_dirs++;
            } else {
                Node *n = new_node(d, nm, 0, (u64)(unsigned long)scan_dta.dta_size);
                if (!n) { oom = 1; break; }
                n->mtime = ((u32)(unsigned short)scan_dta.dta_date << 16) |
                           (unsigned short)scan_dta.dta_time;
                n_files++;
            }
        }
        r = Fsnext();
    }
    Fsetdta(olddta);
    if (oom) todo = NULL;
    if (!todo) scanning = 0;
}

void count_tree(const Node *n, u32 *f, u32 *d)
{
    const Node *c;
    for (c = n->child; c; c = c->next)
        if (c->isdir) { (*d)++; count_tree(c, f, d); }
        else if (!(c->flags & NF_FREE)) (*f)++;
}

void start_scan(const char *p)
{
    char buf[PATHLEN];
    int i, len;

    strncpy(buf, p, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (i = 0; buf[i]; i++) if (buf[i] == '/') buf[i] = '\\';
    len = (int)strlen(buf);
    while (len > 0 && buf[len - 1] == '\\') buf[--len] = 0;
    if (len == 0) { buf[0] = 'A' + (char)Dgetdrv(); buf[1] = ':'; buf[2] = 0; }

    root = view_root = sel = todo = NULL;           /* drop the old tree in one go */
    hover_reset();
    ncells = 0; nframes = 0;                        /* cells point into the pool */
    nback = nfwd = 0;
    free_node = NULL;
    partial = NULL;
    search_clear();
    lists_refresh();                                /* lists must drop their node pointers */
    pool_free_all();
    status_msg[0] = 0;
    oom = 0; cells_full = 0;
    n_files = n_dirs = scan_steps = 0;
    strcpy(scan_root, buf);

    root = new_node(NULL, buf, 1, 0);
    if (!root) { oom = 1; update_info(); return; }
    view_root = root;
    todo = root;
    scanning = 1;
    scan_aborted = 0;
    t_step = t_node = t_hue = 0;
    probing = probed = show_timing;
    scan_t0 = clock();
    graf_mouse(BUSYBEE, 0L);
    update_title(); update_info(); redraw_all();
}

void finish_scan(void)
{
    scan_ticks = clock() - scan_t0;
    probing = 0;
    scanning = 0; todo = NULL;
    mouse_busy(1);                          /* sort + layout + draw still to come */
    if (partial) {                          /* only one folder was re-read */
        clock_t t0 = clock();
        u32 f = 0, d = 0;
        Node *p = partial;
        finish_dir(p);
        if (p->parent) {
            p->parent->child = msort(p->parent->child);
            if (p->size >= partial_old) size_adjust(p->parent, p->size - partial_old, 1);
            else                        size_adjust(p->parent, partial_old - p->size, 0);
        }
        t_sort = clock() - t0;
        count_tree(root, &f, &d);
        n_files = f; n_dirs = d;
        if (!keep_msg)
            snprintf(status_msg, sizeof status_msg, L("Neu eingelesen: %s%s", "Re-read: %s%s"), p->name,
                     scan_aborted ? L(" (abgebrochen)", " (cancelled)") : "");
        partial = NULL;
    } else if (root) {
        clock_t t0 = clock();
        finish_dir(root);
        t_sort = clock() - t0;
        free_add();
    }
    keep_msg = 0;
    if (rescan_next) {                      /* folder operation: the source folder too */
        Node *nx = rescan_next;
        char msg[sizeof status_msg];
        rescan_next = NULL;
        strcpy(msg, status_msg);
        rescan_dir(nx);
        strcpy(status_msg, msg);
        keep_msg = 1;
        update_info();
        return;
    }
    update_title();
    relayout_redraw();                      /* ends with the arrow */
    update_info();
    lists_refresh();
}

void choose_folder(void)
{
    static char fpath[PATHLEN], fname[260];        /* FSLX writes up to 65, fsel_exinput may write long names */
    int len, r;

    if (!fpath[0]) sprintf(fpath, "%c:\\", 'A' + (int)Dgetdrv());
    fname[0] = 0;
    r = FselInput(fpath, fname, "*.*", (char *)L(APPNAME ": Ordner w" AE "hlen", APPNAME ": choose folder"),
                  NULL, NULL);
    post_full_redraw();                            /* area under the file selector */
    if (!r) return;
    len = (int)strlen(fpath);
    if (len > 0) start_scan(fpath);
}

/* ---- re-read one folder only ------------------------------------------------------ */
static void hist_purge(Node **st, int *n, const Node *d)
{
    int i, j;
    for (i = j = 0; i < *n; i++)
        if (st[i] == d || !is_under(st[i], d)) st[j++] = st[i];
    *n = j;
}

void rescan_dir(Node *d)
{
    if (scanning || !d || !d->isdir) return;
    if (d == root) { refresh(); return; }
    search_clear();
    tree_gen++;                          /* the old children leave the tree */
    partial = d;
    partial_old = d->size;
    if (sel && is_under(sel, d)) sel = NULL;
    if (view_root != d && is_under(view_root, d)) view_root = d;
    hist_purge(hist_back, &nback, d);
    hist_purge(hist_fwd, &nfwd, d);
    d->child = NULL;                     /* old children stay in the pool, unlinked */
    d->todo = NULL;
    todo = d;
    oom = 0; scan_aborted = 0;
    scanning = 1;
    t_step = t_node = t_hue = 0;
    probing = probed = show_timing;
    scan_t0 = clock();
    status_msg[0] = 0;
    graf_mouse(BUSYBEE, 0L);
    update_title(); update_info();
    lists_refresh();
}

void refresh(void)
{
    char p[PATHLEN];
    if (scanning) return;
    if (!scan_root[0]) { choose_folder(); return; }
    strcpy(p, scan_root);
    start_scan(p);
}
