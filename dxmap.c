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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <mint/osbind.h>
#include <mint/mintbind.h>
#include <mint/ostruct.h>
#include <mint/cookie.h>
#include <mint/sysvars.h>
#include <sys/stat.h>
#include <windom.h>

#ifndef __CDECL
# define __CDECL
#endif

long _stksize = 32768L;

#define AE  "\204"
#define OE  "\224"
#define UE  "\201"
#define OEC "\231"

#define APPNAME     "DxMap"

/* user interface language: lang_cfg 0 = automatic (_AKP cookie), 1 = German, 2 = English;
 * lang_en is decided once at start (menus and windows are built from it) */
static int lang_cfg, lang_en;
#define L(de, en)   (lang_en ? (en) : (de))

/* country code from the TOS header (os_conf >> 1), for TOS without _AKP cookie (1.x-3.x).
 * Runs in supervisor mode: _sysbase is in protected low memory. */
static long tos_country(void)
{
    OSHEADER *h = *(OSHEADER **)_sysbase;
    if (h && h->os_beg) h = h->os_beg;
    return h ? (long)(h->os_conf >> 1) : -1;
}

/* 1 = English. Automatic: _AKP language, else TOS country; German for FRG (1) and
 * Swiss German (8), English for everything else */
static int lang_decide(void)
{
    long akp, c;
    if (lang_cfg == 1) return 0;
    if (lang_cfg == 2) return 1;
    if (Getcookie(0x5F414B50L /* _AKP */, &akp) == C_FOUND) c = (akp >> 8) & 0xFF;
    else c = Supexec(tos_country);
    return !(c == 1 || c == 8);
}
#define APPVERSION  "0.3.0"

typedef unsigned long long u64;
typedef unsigned long      u32;

#define NHUES       12
#define MAXCELLS    60000L
#define PATHLEN     1024

typedef struct node {
    struct node *parent, *child, *next, *todo;
    char *name;
    u64 size;
    u32 mtime;                          /* DOS date << 16 | DOS time, 0 = unknown */
    unsigned char isdir, hue, flags;
} Node;
#define NF_OPEN    0x01                 /* tree view: folder expanded */
#define NF_FREE    0x02                 /* pseudo file: free space of the drive */
#define NF_UNKNOWN 0x04                 /* extension not in the table, colour by hash */
#define NF_MATCH   0x08                 /* search hit */
#define NF_HASMATCH 0x10                /* folder contains a search hit */

typedef struct { short x, y, w, h; Node *n; } Cell;

static WINDOW *mainwin;
static short vh, cw, ch;
static Node *root, *view_root, *sel, *todo;

/* view history (Undo / Shift+Undo) */
#define HIST 32
static Node *hist_back[HIST], *hist_fwd[HIST];
static int   nback, nfwd;

static void lists_refresh(void);
static void lists_follow_sel(void);
static int  ci_prefix(const char *s, const char *pre);
static void free_add(void);
static int  ci_eq(const char *a, const char *b);
static int  ci_char(int c);
static void search_clear(void);
static int  file_exists(const char *path);
static void err_alert(const char *what, const char *name, long code);
static void size_adjust(Node *d, u64 delta, int add);

/* exclusion list (settings): folder names or full paths, separated by ';' */
static char excl_str[40] = "U:\\PROC;U:\\KERN;U:\\DEV";
static char excl[12][40];
static int  nexcl = -1;                 /* -1 = not parsed yet */
static Node *partial;                   /* folder being re-read (partial scan) */
static short win_pos[4];                /* main window x, y, w, h from DXMAP.INF (0 = none) */
static int   main_closed;
static u64   partial_old;
static int   keep_msg;                  /* finish_scan: keep status_msg of a folder operation */
static Node *rescan_next;               /* second folder to re-read after the current one */
static int   scanning, endprog, oom, cells_full, want_open;
static u32   n_files, n_dirs, scan_steps;
static clock_t scan_t0, scan_ticks;             /* scan start / duration, 200 Hz ticks */
static int   scan_aborted;

/* Measuring (key T): where does the time go? All values in 200 Hz ticks (5 ms).
 * t_draw sums every redraw since the last layout, i.e. the full redraw after a
 * layout plus any small ones (selection) that follow. */
static int     show_timing;
static clock_t t_sort, t_layout, t_draw, t_draw_shown;

/* Scan breakdown (key D). t_step = time inside scan_step() (OS calls + our per-entry
 * work), measured per folder for free in on_timer. t_node/t_hue = new_node() and the
 * extension lookup inside it, measured per entry only if T was on when the scan
 * started (probing), because the clock() calls themselves cost time. */
static int     probing, probed;

/* Debounced resizing: with live resizing the AES sends WM_SIZED for every step while the
 * user drags. Layout + full redraw take about a second with ~60000 cells, so the window
 * would lag behind. Instead the window is cleared and the layout runs once no further
 * WM_SIZED came for RESIZE_DELAY ticks. */
#define RESIZE_DELAY  60    /* 300 ms */
static int     layout_pending;
static clock_t resize_t;
static clock_t t_step, t_node, t_hue;
static short scan_mask = 0x17;
static int   show_hidden = 1;

static Cell *cells;
static long  ncells, capcells;

/* rectangles of the folders that were split up in the layout (not the lumped ones):
 * used to outline the folder of the selected file */
static Cell *frames;
static long  nframes, capframes;
static GRECT work;

static short planes;
static int   cushion_ok, cushions_on, show_dirs = 1;

/* Minimum size (settings, keys + and -): areas with a side shorter than min_px pixels
 * are not split any further. A folder that small becomes one grey cell, and the rest of
 * a folder whose remaining strip got that thin is lumped into one cell. Those areas were
 * only pixel crumbs anyway, but the layout used to compute every single file in them.
 * 1 = no limit (every file its own cell). */
static const int min_steps[] = { 1, 2, 3, 4, 6, 8, 12, 16 };
#define NMIN  ((int)(sizeof min_steps / sizeof min_steps[0]))
static int   min_px = 2;
/* Colour numbers: 0..11 named colours (file types can be mapped to any of them),
 * 12..19 age steps (new .. old, unknown). */
#define NNAMED   12
#define NAGE     8
#define NCOL     (NNAMED + NAGE)
static short pen_hi[NCOL], pen_lo[NCOL], pen_top[NCOL];

/* file type categories = hue values from the extension table, 12 = unknown extension */
#define NCAT     13
static int   cat_color[NNAMED] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static int   age_mode, show_free = 0, filter_cat = -1;
static Node *free_node;
static u32   today_days;

static char  title[PATHLEN + 96], scan_root[PATHLEN], status_msg[PATHLEN];
/* own status bar at the bottom of the work area (the AES info line sits under the title,
 * above the menu; Atari programs usually show their status at the bottom) */
static char  status_l[PATHLEN + 64], status_r[96];
static int   busy, use_mint;
#define BAR_H  (ch + 6)
#define MENU_H (ch + 4)                 /* own menu bar: title row (ch + 3) + line */

#define M_INFO     8
#define DM(i)      (10 + (i))          /* entries of the "Datei" drop-down */
#define ND         7
#define M_OPEN     DM(0)
#define M_SEARCH   DM(1)
#define M_EXPORT   DM(2)
#define M_PREF     DM(4)
#define M_QUIT     DM(6)
#define ABOX       (10 + ND)           /* the "Ansicht" drop-down box */
#define VM(i)      (ABOX + 1 + (i))    /* entries of the "Ansicht" drop-down */
#define M_COLOR    VM(0)
#define M_AGE      VM(1)
#define M_FREE     VM(2)
#define M_FILTER   VM(3)
#define M_COLORS   VM(4)
#define M_REFRESH  VM(6)
#define M_ZIN      VM(8)
#define M_ZOUT     VM(9)
#define M_BACK     VM(10)
#define M_FWD      VM(11)
#define M_HOME     VM(12)
#define M_TOP      VM(14)
#define M_TREE     VM(15)
#define NV         16
#define M_NOBJ     VM(NV)

static const char *cat_name_de[NCAT] = {
    "Ohne Endung", "Programme", "Archive/Disk-Images", "Konfiguration", "Bilder",
    "Musik/Klang", "Video/Animation", "Texte/Dokumente", "Quelltexte",
    "System/Treiber/Fonts", "Daten", "Tempor" "\204" "r/Backup", "Unbekannte Endung" };
static const char *cat_name_en[NCAT] = {
    "No extension", "Programs", "Archives/disk images", "Configuration", "Pictures",
    "Music/sound", "Video/animation", "Texts/documents", "Source code",
    "System/drivers/fonts", "Data", "Temporary/backup", "Unknown extension" };
static const char *col_name_de[NNAMED] = {
    "Grau", "Rot", "Orange", "Gelb", "Gelbgr" "\201" "n", "Gr" "\201" "n", "T" "\201" "rkis",
    "Cyan", "Himmelblau", "Blau", "Violett", "Magenta" };
static const char *col_name_en[NNAMED] = {
    "Grey", "Red", "Orange", "Yellow", "Yellow-green", "Green", "Turquoise",
    "Cyan", "Sky blue", "Blue", "Violet", "Magenta" };
#define cat_name  (lang_en ? cat_name_en : cat_name_de)
#define col_name  (lang_en ? col_name_en : col_name_de)

static OBJECT menutree[];
static void menu_check(int item, int on)
{
    if (on) menutree[item].ob_state |= OS_CHECKED;
    else    menutree[item].ob_state &= ~OS_CHECKED;
}

static void fmt_size(u64 s, char *buf)
{
    static const char *unit[] = { "Bytes", "KB", "MB", "GB", "TB" };
    u64 div = 1;
    int u = 0;
    while (u < 4 && s >= div * 1024) { div *= 1024; u++; }
    if (u == 0)
        sprintf(buf, "%lu Bytes", (unsigned long)s);
    else
        sprintf(buf, "%lu.%lu %s", (unsigned long)(s / div),
                (unsigned long)(((s % div) * 10) / div), unit[u]);
}

/* appends n's path to buf (length *len); returns 0 if it does not fit */
static int append_path(const Node *n, char *buf, int max, int *len)
{
    int nl;
    if (n->parent && !append_path(n->parent, buf, max, len)) return 0;
    nl = (int)strlen(n->name);
    if (n->parent) {
        if (*len + 1 >= max) return 0;
        buf[(*len)++] = '\\';
        buf[*len] = 0;
    }
    if (*len + nl >= max) return 0;
    memcpy(buf + *len, n->name, (size_t)nl + 1);
    *len += nl;
    return 1;
}

/* Full path of n. Returns 1 if complete, 0 if it was too long. On 0 buf holds only a
 * leading part: fine for display, but never use it for file operations. */
static int build_path(const Node *n, char *buf, int max)
{
    int len = 0;
    buf[0] = 0;
    if (!n || max <= 0) return 0;
    return append_path(n, buf, max, &len);
}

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

/* Block allocator for the tree: node and name come in ONE piece from 32 KB blocks
 * instead of calloc() + strdup() per entry. Measured with key D this was about a third
 * of the scan time (two mintlib mallocs per file). Single nodes are never freed: a
 * removed node (file deleted/moved) just stays unused until the next scan, which drops
 * all blocks at once (pool_free_all). */
#define POOL_BLOCK  32768L
#define POOL_ALIGN  ((long)sizeof(void *) > 4 ? 7L : 3L)   /* 4 bytes on 68k, 8 on 64 bit hosts (tests) */

typedef struct pblock { struct pblock *next; long used, size; } PBlock;
static PBlock *pool;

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

static void pool_free_all(void)
{
    while (pool) { PBlock *nx = pool->next; free(pool); pool = nx; }
}

static Node *new_node(Node *parent, const char *name, int isdir, u64 size)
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


static Node *msort(Node *l)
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

static _DTA scan_dta;

typedef struct {
    unsigned short mode;
    long           ino;
    unsigned short dev;
    short          rdev;
    unsigned short nlink, uid, gid;
    long           size, blksize, blocks;
    unsigned long  mtime, atime, ctime;
    short          attr, res1;
    long           res2[2];
} XA;
#define XA_IFMT   0170000
#define XA_IFDIR  0040000
#define XA_IFREG  0100000

static int use_dx = 1;

static int is_dots(const char *nm)
{
    return nm[0] == '.' && (nm[1] == 0 || (nm[1] == '.' && nm[2] == 0));
}

static int dir_next(long h, const char *base, char *buf, size_t bufsz, XA *xa)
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
static void parse_excl(void)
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

/* Files of 4 GB and more: XATTR has only 32 bits for the size, so ask Fstat64 (MiNT 1.15.12
 * and later), which also has the upper 32 bits. Only for files whose allocated blocks reach
 * 4 GB or whose size looks clipped, so the scan does not get slower. */
static int use_stat64 = 1;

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

static void scan_step(void)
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

static const Cell *find_frame(const Node *n)
{
    long i;
    if (!n) return NULL;
    for (i = 0; i < nframes; i++) if (frames[i].n == n) return &frames[i];
    return NULL;
}

static void layout_dir(Node *d, short x, short y, short w, short h);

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

#define WT(n) ((u32)((n)->size >> shift))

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

static void relayout(void)
{
    clock_t t0 = clock();
    ncells = 0; cells_full = 0; nframes = 0;
    layout_pending = 0;
    if (!mainwin) return;
    WindGet(mainwin, WF_WORKXYWH, &work.g_x, &work.g_y, &work.g_w, &work.g_h);
    if (view_root && work.g_h > MENU_H + 2 * BAR_H)      /* menu + path bar on top, status at bottom */
        layout_dir(view_root, work.g_x, (short)(work.g_y + MENU_H + BAR_H), work.g_w,
                   (short)(work.g_h - MENU_H - 2 * BAR_H));
    t_layout = clock() - t0;
    t_draw = 0;
}

static void post_redraw(const GRECT *g)
{
    GRECT r;
    if (!mainwin) return;
    r = *g;
    EvntRedrawGrect(mainwin, &r);
}

static void redraw_all(void)
{
    GRECT w;
    if (!mainwin) return;
    WindGet(mainwin, WF_WORKXYWH, &w.g_x, &w.g_y, &w.g_w, &w.g_h);
    post_redraw(&w);
}

/* busy bee while the layout is computed and the cushions are drawn (about a second with
 * many cells), arrow again afterwards unless a scan is still running */
static void mouse_busy(int on)
{
    graf_mouse((on || scanning) ? BUSYBEE : ARROW, 0L);
}

static void relayout_redraw(void)
{
    mouse_busy(1);
    relayout();
    redraw_all();
    mouse_busy(0);
}

static void bar_rect(GRECT *g)
{
    g->g_x = work.g_x; g->g_w = work.g_w;
    g->g_h = BAR_H;    g->g_y = work.g_y + work.g_h - BAR_H;
}

static void pathbar_rect(GRECT *g)
{
    g->g_x = work.g_x; g->g_w = work.g_w;
    g->g_h = BAR_H;    g->g_y = work.g_y + MENU_H;
}

/* Path bar: "C:\GAMES > DEMOS > XY", every part clickable. If it does not fit, parts
 * after the first are replaced by "...". pathbar_layout() is used for drawing and for
 * hit testing, so both always agree. */
#define MAXSEG 64
typedef struct { Node *n; short x, w; } Seg;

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

static Node *pathbar_hit(short mx)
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
static void post_full_redraw(void)
{
    short x, y, w, h;
    if (!mainwin) return;
    wind_get(mainwin->handle, WF_CURRXYWH, &x, &y, &w, &h);
    ApplWrite(_AESapid, WM_REDRAW, mainwin->handle, x, y, w, h);
}

static void redraw_node(const Node *n)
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

static void setup_colors(void)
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
static int cat_of(const Node *n)
{
    if (n->isdir || (n->flags & NF_FREE)) return -1;
    return (n->flags & NF_UNKNOWN) ? 12 : n->hue;
}

static long dos_days(u32 date)                   /* DOS date -> days, good enough for ages */
{
    long y = 1980 + ((date >> 9) & 0x7F), m = (date >> 5) & 15, d = date & 31;
    return y * 365 + y / 4 + (m ? m - 1 : 0) * 304 / 10 + d;
}

static int age_step(const Node *n)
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

/* nearest of the 16 standard VDI colours for every colour number */
static const short flatpen[NCOL] = { 8, 2, 10, 6, 11, 3, 13, 5, 12, 4, 15, 7,
                                     2, 10, 6, 11, 3, 5, 4, 8 };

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

/* draws text, cut at the front ("...tail") if longer than maxc characters */
static void bar_text(short x, short y, const char *txt, int maxc)
{
    char buf[PATHLEN + 64];
    int len = (int)strlen(txt);
    if (maxc <= 0) return;
    if (len > maxc) {
        if (maxc <= 3) { buf[0] = 0; }
        else { strcpy(buf, "..."); strcat(buf, txt + len - (maxc - 3)); }
        txt = buf;
    }
    v_gtext(vh, x, y, (char *)txt);
}

/* status bar at the bottom of the work area; clip = pxy of the current redraw rectangle */
static void draw_bar(const short *clip)
{
    GRECT b;
    short pxy[4], d;
    int maxc, rl, room;

    bar_rect(&b);
    if (b.g_w <= 0 || b.g_y > clip[3] || b.g_y + b.g_h - 1 < clip[1]) return;

    vsf_interior(vh, FIS_SOLID);
    vsf_color(vh, planes >= 4 ? 8 : 0);                 /* light grey, white on mono/4 colours */
    pxy[0] = b.g_x; pxy[1] = b.g_y;
    pxy[2] = b.g_x + b.g_w - 1; pxy[3] = b.g_y + b.g_h - 1;
    vr_recfl(vh, pxy);
    vsl_color(vh, 1);
    pxy[3] = pxy[1];
    v_pline(vh, 2, pxy);

    vswr_mode(vh, MD_TRANS);
    vst_color(vh, 1);
    vst_alignment(vh, 0, 5, &d, &d);                    /* left, top */
    maxc = (b.g_w - cw) / cw;
    rl = (int)strlen(status_r);
    if (rl > maxc) rl = 0;                              /* window too narrow: drop the timing */
    room = maxc - (rl ? rl + 2 : 0);
    bar_text((short)(b.g_x + cw / 2), (short)(b.g_y + 3), status_l, room);
    if (rl)
        v_gtext(vh, (short)(b.g_x + b.g_w - cw / 2 - rl * cw), (short)(b.g_y + 3), status_r);
    vst_alignment(vh, 0, 0, &d, &d);
    vswr_mode(vh, MD_REPLACE);
}

/* ---------------------------------------------------------------------------------
 * Own menu bar. WinDom's window menu (frm_menu) redraws the whole drop-down box twice
 * whenever the mouse moves to another entry - with 16 entries and TOS 4's VDI that
 * flickers badly - and restores the background with vro_cpyfm, which left stripes under
 * XaAES/ARAnyM. So DxMap draws the bar itself at the top of the work area, tracks the
 * mouse itself, redraws only the two entries that change, and gets the background back
 * through normal redraws (own window directly, others via form_dial(FMD_FINISH)).
 * ------------------------------------------------------------------------------- */
static void menu_place(void)
{
    menutree[0].ob_x = work.g_x; menutree[0].ob_y = work.g_y;
    menutree[0].ob_width = work.g_w; menutree[1].ob_width = work.g_w;
}

static void draw_menubar(const short *clip)
{
    short pxy[4];
    if (clip[1] > work.g_y + MENU_H - 1 || clip[3] < work.g_y) return;
    menu_place();
    objc_draw(menutree, 1, 2, clip[0], clip[1], clip[2] - clip[0] + 1, clip[3] - clip[1] + 1);
    vsl_color(vh, 1);
    vsl_type(vh, 1);
    pxy[0] = work.g_x; pxy[2] = work.g_x + work.g_w - 1;
    pxy[1] = pxy[3] = work.g_y + MENU_H - 1;
    v_pline(vh, 2, pxy);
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
static void redraw_outline(const Node *dir)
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
static void __CDECL on_icondraw(WINDOW *win, short buff[8])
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

static void __CDECL evnt_draw(WINDOW *win, short buff[8])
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
    if (pxy[1] >= work.g_y + work.g_h - BAR_H || pxy[3] < work.g_y + MENU_H + BAR_H)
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

static void count_tree(const Node *n, u32 *f, u32 *d)
{
    const Node *c;
    for (c = n->child; c; c = c->next)
        if (c->isdir) { (*d)++; count_tree(c, f, d); }
        else if (!(c->flags & NF_FREE)) (*f)++;
}

static void update_title(void)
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

static void fmt_ticks(clock_t t, char *buf)       /* 200 Hz ticks -> "12.35" seconds */
{
    sprintf(buf, "%lu.%02lu", (unsigned long)(t / 200), (unsigned long)(t % 200 / 2));
}

static void update_info(void)
{
    char path[PATHLEN], sz[40];
    char *out = status_l;
    size_t cap = sizeof status_l;

    if (scanning)
        snprintf(out, cap, L("Scanne: %lu Dateien, %lu Ordner   (Esc = Abbruch)",
                             "Scanning: %lu files, %lu folders   (Esc = cancel)"),
                 n_files, n_dirs);
    else if (status_msg[0])
        snprintf(out, cap, "%s", status_msg);
    else if (sel && (sel->flags & NF_FREE)) {
        fmt_size(sel->size, sz);
        snprintf(out, cap, L("Freier Speicher auf %s   %s (%lu %%)", "Free space on %s   %s (%lu %%)"),
                 root->name, sz,
                 (unsigned long)(root->size ? sel->size * 100 / root->size : 0));
    } else if (sel) {
        build_path(sel, path, sizeof path);
        fmt_size(sel->size, sz);
        snprintf(out, cap, "%s   %s", path, sz);
    } else if (oom)                                 /* only until something is selected */
        snprintf(out, cap, "%s", L("Speicher voll - Ergebnis unvollst" AE "ndig",
                                   "Out of memory - result incomplete"));
    else if (view_root)
        snprintf(out, cap, L("%lu Dateien, %lu Ordner   (Scan %lu.%lu s%s)",
                             "%lu files, %lu folders   (scan %lu.%lu s%s)"), n_files, n_dirs,
                 (unsigned long)(scan_ticks / 200), (unsigned long)(scan_ticks % 200 / 20),
                 scan_aborted ? L(", abgebrochen - unvollst" AE "ndig", ", cancelled - incomplete") : "");
    else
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

    if (mainwin && work.g_w > 0) {
        GRECT g;
        clock_t keep = t_draw;          /* drawing the bar is not part of the measurement */
        bar_rect(&g);
        post_redraw(&g);
        t_draw = keep;
    }
}

static void start_scan(const char *p)
{
    char buf[PATHLEN];
    int i, len;

    strncpy(buf, p, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (i = 0; buf[i]; i++) if (buf[i] == '/') buf[i] = '\\';
    len = (int)strlen(buf);
    while (len > 0 && buf[len - 1] == '\\') buf[--len] = 0;
    if (len == 0) { buf[0] = 'A' + (char)Dgetdrv(); buf[1] = ':'; buf[2] = 0; }

    root = view_root = sel = todo = NULL;           /* drop the old tree in one go */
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

static void rescan_dir(Node *d);

static void finish_scan(void)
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

static void choose_folder(void)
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

static void select_node(Node *n)
{
    Node *old = sel;
    status_msg[0] = 0;
    sel = n;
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

static int is_under(const Node *n, const Node *a)
{
    for (; n; n = n->parent) if (n == a) return 1;
    return 0;
}

static void set_view(Node *v, int record)
{
    if (!v || v == view_root || scanning || !v->isdir) return;
    if (record) { hist_push(hist_back, &nback, view_root); nfwd = 0; }
    view_root = v;
    if (sel && !is_under(sel, v)) sel = NULL;
    update_title(); relayout_redraw(); update_info();
    lists_refresh();
}

static void view_back(void)
{
    if (!nback || scanning) return;
    hist_push(hist_fwd, &nfwd, view_root);
    set_view(hist_back[--nback], 0);
}

static void view_forward(void)
{
    if (!nfwd || scanning) return;
    hist_push(hist_back, &nback, view_root);
    set_view(hist_fwd[--nfwd], 0);
}

static void view_home(void)
{
    if (root) set_view(root, 1);
}

static void zoom_in(void)
{
    Node *a = sel;
    if (!a || scanning) return;
    while (a && a->parent != view_root) a = a->parent;
    if (a && a->isdir) set_view(a, 1);
}

static void zoom_out(void)
{
    if (scanning || !view_root || !view_root->parent) return;
    set_view(view_root->parent, 1);
}

/* cursor keys: select the nearest cell in that direction */
static void move_sel(int dx, int dy)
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

/* ---------------------------------------------------------------------------------
 * List windows: "Größte Dateien" (the 50 largest files of the current view) and
 * "Baumansicht" (folder tree with sizes and percentages, expandable). Both use WinDom's
 * scrolling model: h_u = line height, ypos = first visible line, ypos_max = number of
 * lines; WinDom's standard handlers do arrows, slider and paging. We only draw lines.
 * ------------------------------------------------------------------------------- */
#define LW_TOP   0
#define LW_TREE  1
#define TOPN     50

typedef struct {
    WINDOW        *win;
    char           name[48];
    Node         **row;
    unsigned char *dep;
    long           n, cap;
    Node          *cur;                  /* highlighted line */
} ListWin;
static ListWin lwin[2];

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

static void lw_redraw(ListWin *l)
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

static void lists_refresh(void)
{
    int k;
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
static void lists_follow_sel(void)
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

static void __CDECL on_key(WINDOW *win, short buff[8]);

static void lw_set_title(int kind)
{
    ListWin *l = &lwin[kind];
    strcpy(l->name, kind == LW_TOP ? L(" Gr" OE "\236te Dateien ", " Largest files ")
                                   : L(" Baumansicht ", " Tree view "));
}

static void open_list(int kind)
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
static void free_add(void)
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

static void toggle_free(void)
{
    if (scanning) return;
    show_free = !show_free;
    if (show_free) free_add(); else free_remove();
    menu_check(M_FREE, show_free);
    update_title(); relayout_redraw(); update_info();
    lists_refresh();
}

/* ---- colour by age --------------------------------------------------------------- */
static void toggle_age(void)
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

static void filter_menu(short x, short y)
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
    filter_cat = r - 2;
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
}

/* ---- colour window: one colour per file type --------------------------------------- */
enum { C_ROOT, C_TITLE, C_ROW0, C_STD = C_ROW0 + 3 * NNAMED, C_SAVE, C_CANCEL, C_OK, C_NOBJ };
static OBJECT  coltree[C_NOBJ];
static WINDOW *colwin;
static int     t_col[NNAMED];
static char    col_txt[NNAMED][24];

static int  save_settings(void);

static void col_to_tree(void)
{
    int i;
    for (i = 0; i < NNAMED; i++) {
        OBJECT *sw = &coltree[C_ROW0 + 3 * i + 1];
        sprintf(col_txt[i], " %s \002", col_name[t_col[i]]);
        sw->ob_spec.index = (0x00011170L & ~0xFL) | (flatpen[t_col[i]] & 0xF);
    }
}

static void col_redraw(WINDOW *win)
{
    short x, y, w, h;
    wind_get(win->handle, WF_CURRXYWH, &x, &y, &w, &h);
    ApplWrite(_AESapid, WM_REDRAW, win->handle, x, y, w, h);
}

static void __CDECL col_popup(WINDOW *win, int index, int mode, void *data)
{
    static char *list[NNAMED];
    static char items[NNAMED][24];
    int row = (int)(long)data, i, r;
    short x, y, d, mb;
    for (i = 0; i < NNAMED; i++) { sprintf(items[i], "  %s  ", col_name[i]); list[i] = items[i]; }
    objc_offset(coltree, index, &x, &y);
    r = MenuPopUp(list, x, y, NNAMED, -1, t_col[row] + 1, P_LIST | P_WNDW | P_CHCK);
    if (r >= 1 && r <= NNAMED) { t_col[row] = r - 1; col_to_tree(); }
    do graf_mkstate(&d, &d, &mb, &d); while (mb);
    col_redraw(win);
}

static void __CDECL col_button(WINDOW *win, int index, int mode, void *data)
{
    int i;
    ObjcChange(OC_FORM, win, index, OS_NORMAL, TRUE);
    if (index == C_STD) {
        for (i = 0; i < NNAMED; i++) t_col[i] = i;
        col_to_tree();
        col_redraw(win);
        return;
    }
    if (index == C_CANCEL) { ApplWrite(_AESapid, WM_DESTROY, win->handle, 0, 0, 0, 0); return; }
    for (i = 0; i < NNAMED; i++) cat_color[i] = t_col[i];
    redraw_all();
    if (index == C_SAVE) {
        snprintf(status_msg, sizeof status_msg, "%s", save_settings()
                 ? L("Farben gesichert", "Colours saved")
                 : L("Konnte DXMAP.INF nicht schreiben", "Could not write DXMAP.INF"));
        update_info();
        return;
    }
    ApplWrite(_AESapid, WM_DESTROY, win->handle, 0, 0, 0, 0);
}

static void __CDECL colwin_destroy(WINDOW *win, short buff[8])
{
    colwin = NULL;
}

static void colors_window(void)
{
    const char *title = L("Farbe je Dateityp:", "Colour per file type:");
    const char *b_std = L("Standard", "Default"), *b_save = L("Sichern", "Save");
    const char *b_cancel = L("Abbruch", "Cancel"), *b_ok = "OK";
    int i, rh = ch + 6, bh = ch + 4, W = 46 * cw, yb, H;
    OBJECT *o = coltree;

    if (colwin) { WindSet(colwin, WF_TOP, 0, 0, 0, 0); return; }
    for (i = 0; i < NNAMED; i++) t_col[i] = cat_color[i];
    yb = 2 * ch + NNAMED * rh + ch / 2;
    H = yb + bh + ch;
    memset(o, 0, sizeof coltree);
    o[0].ob_next = -1; o[0].ob_head = C_TITLE; o[0].ob_tail = C_OK;
    o[0].ob_type = G_BOX; o[0].ob_spec.index = 0x00001100L; o[0].ob_width = W; o[0].ob_height = H;
    o[C_TITLE].ob_next = C_ROW0; o[C_TITLE].ob_head = o[C_TITLE].ob_tail = -1;
    o[C_TITLE].ob_type = G_STRING; o[C_TITLE].ob_spec.free_string = (char *)title;
    o[C_TITLE].ob_x = 2 * cw; o[C_TITLE].ob_y = ch / 2; o[C_TITLE].ob_width = 18 * cw; o[C_TITLE].ob_height = ch;
    for (i = 0; i < NNAMED; i++) {
        OBJECT *l = &o[C_ROW0 + 3 * i], *sw = l + 1, *pp = l + 2;
        int y = 2 * ch + i * rh;
        l->ob_next = C_ROW0 + 3 * i + 1; l->ob_head = l->ob_tail = -1;
        l->ob_type = G_STRING; l->ob_spec.free_string = (char *)cat_name[i];
        l->ob_x = 2 * cw; l->ob_y = y + 3; l->ob_width = 22 * cw; l->ob_height = ch;
        sw->ob_next = C_ROW0 + 3 * i + 2; sw->ob_head = sw->ob_tail = -1;
        sw->ob_type = G_BOX; sw->ob_flags = planes >= 4 ? OF_NONE : OF_HIDETREE;
        sw->ob_x = 25 * cw; sw->ob_y = y + 3; sw->ob_width = 3 * cw; sw->ob_height = ch;
        pp->ob_next = C_ROW0 + 3 * i + 3; pp->ob_head = pp->ob_tail = -1;
        pp->ob_type = G_BUTTON; pp->ob_flags = OF_TOUCHEXIT; pp->ob_state = OS_SHADOWED;
        pp->ob_spec.free_string = col_txt[i];
        pp->ob_x = 30 * cw; pp->ob_y = y; pp->ob_width = 14 * cw; pp->ob_height = ch + 4;
    }
    {
        static char *bt[4];
        int k;
        bt[0] = (char *)b_std; bt[1] = (char *)b_save; bt[2] = (char *)b_cancel; bt[3] = (char *)b_ok;
        for (k = 0; k < 4; k++) {
            OBJECT *b = &o[C_STD + k];
            b->ob_next = k == 3 ? 0 : C_STD + k + 1; b->ob_head = b->ob_tail = -1;
            b->ob_type = G_BUTTON; b->ob_flags = OF_SELECTABLE | OF_EXIT;
            if (k == 3) b->ob_flags |= OF_DEFAULT | OF_LASTOB;
            b->ob_spec.free_string = bt[k];
            b->ob_x = (2 + k * 11) * cw; b->ob_y = yb; b->ob_width = 9 * cw; b->ob_height = bh;
        }
    }
    col_to_tree();
    colwin = FormCreate(coltree, WAT_FORM, NULL, (char *)L(" " APPNAME ": Farben ", " " APPNAME ": Colours "),
                        NULL, TRUE, FALSE);
    if (!colwin) return;
    EvntAdd(colwin, WM_DESTROY, colwin_destroy, EV_TOP);
    for (i = 0; i < NNAMED; i++)
        ObjcAttachFormFunc(colwin, C_ROW0 + 3 * i + 2, col_popup, (void *)(long)i);
    ObjcAttachFormFunc(colwin, C_STD,    col_button, NULL);
    ObjcAttachFormFunc(colwin, C_SAVE,   col_button, NULL);
    ObjcAttachFormFunc(colwin, C_CANCEL, col_button, NULL);
    ObjcAttachFormFunc(colwin, C_OK,     col_button, NULL);
}

/* ---- re-read one folder only ------------------------------------------------------ */
static void hist_purge(Node **st, int *n, const Node *d)
{
    int i, j;
    for (i = j = 0; i < *n; i++)
        if (st[i] == d || !is_under(st[i], d)) st[j++] = st[i];
    *n = j;
}

static void refresh(void);

static void rescan_dir(Node *d)
{
    if (scanning || !d || !d->isdir) return;
    if (d == root) { refresh(); return; }
    search_clear();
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

/* ---- search by name ---------------------------------------------------------------- */
static Node **matches;
static long   nmatch, capmatch, match_idx = -1;
static char   search_str[32];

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

static void search_clear(void)
{
    nmatch = 0; match_idx = -1;
    if (search_str[0] && root) { search_str[0] = 0; search_mark(root, ""); }
    search_str[0] = 0;
}

static void search_goto(long i)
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

/* search window: one text field, Suchen / Aufheben / Abbruch */
enum { F_ROOT, F_LABEL, F_TEXT, F_FIND, F_CLEAR, F_CANCEL, F_NOBJ };
static OBJECT  findtree[F_NOBJ];
static TEDINFO find_ted;
static char    find_txt[31], find_tmpl[31], find_valid[31];
static WINDOW *findwin;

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

static void search_window(void)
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

/* ---- export the current view as a list ------------------------------------------- */
static void u64_dec(u64 v, char *buf)
{
    char t[24];
    int i = 0, j = 0;
    do { t[i++] = (char)('0' + (int)(v % 10)); v /= 10; } while (v);
    while (i) buf[j++] = t[--i];
    buf[j] = 0;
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

static void export_list(void)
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

static void refresh(void)
{
    char p[PATHLEN];
    if (scanning) return;
    if (!scan_root[0]) { choose_folder(); return; }
    strcpy(p, scan_root);
    start_scan(p);
}

static void toggle_colors(void)
{
    if (!cushion_ok) return;
    cushions_on = !cushions_on;
    menu_check(M_COLOR, cushions_on);
    redraw_all();
}

static void set_min_px(int step)               /* step -1 / +1 through min_steps */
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

/* ---------------------------------------------------------------------------------
 * Settings window: a WinDom form in its own window, built in code like the menu.
 * Checkboxes are a G_BOXCHAR square ('X' or blank) plus a clickable label, both
 * TOUCHEXIT. WinDom's own 3D checkbox type (DCRBUTTON) is drawn by xobjc.ldg and would
 * fall back to nothing if that LDG is missing, so plain AES objects are used.
 * Changes go to the t_* copies; OK applies them, Sichern applies and writes DXMAP.INF,
 * Abbruch (or the closer) throws them away.
 * ------------------------------------------------------------------------------- */
enum { S_ROOT, S_T1, S_CB_DIRS, S_L_DIRS, S_CB_CUSH, S_L_CUSH, S_L_MIN, S_POP_MIN,
       S_L_LANG, S_POP_LANG, S_T2, S_CB_HID, S_L_HID, S_NOTE, S_L_EXCL, S_EXCL, S_SAVE, S_CANCEL, S_OK, S_NOBJ };

static OBJECT  settree[S_NOBJ];
static WINDOW *setwin;
static int     t_dirs, t_cush, t_hid, t_min, t_lang;
static char    pop_txt[32], lang_txt[32];
static const char *lang_name(int k)
{
    return k == 1 ? "Deutsch" : k == 2 ? "English" : L("Automatisch", "Automatic");
}
static TEDINFO excl_ted;                              /* editable exclusion list */
static char    t_excl[37], excl_tmpl[37], excl_valid[37];
static char    inf_path[PATHLEN];

static void sobj(int i, int next, int head, int tail, int type, int flags, int state,
                 long spec, const char *str, int x, int y, int w, int h)
{
    OBJECT *o = &settree[i];
    o->ob_next = next; o->ob_head = head; o->ob_tail = tail;
    o->ob_type = type; o->ob_flags = flags; o->ob_state = state;
    if (str) o->ob_spec.free_string = (char *)str; else o->ob_spec.index = spec;
    o->ob_x = x; o->ob_y = y; o->ob_width = w; o->ob_height = h;
}

/* G_BOXCHAR: char, 1 pixel frame, colour word 0x1170 = frame 1, text 1, fill pattern 7
 * (solid) in colour 0 (white). Must be opaque: the box alone is redrawn when toggled,
 * and with a hollow fill a ' ' drawn over an 'X' left the X standing. */
#define CB_SPEC(on)  ((((long)((on) ? 'X' : ' ')) << 24) | 0x00011170L)

static void set_pop_txt(int px)
{
    sprintf(pop_txt, L(" %d Pixel \002", " %d pixels \002"), px);              /* \002 = arrow down (Atari font) */
}

static void build_settings(void)
{
    const char *t1 = L("Darstellung", "Display"), *t2 = "Scan";
    const char *l_dirs = L("Ordnerr" AE "nder anzeigen", "Show folder borders");
    const char *l_cush = L("Kissen-Schattierung (Farbmodus)", "Cushion shading (colour mode)");
    const char *l_min  = L("Mindestgr" OE "\236e:", "Minimum size:");
    const char *l_lang = L("Sprache:", "Language:");
    const char *l_hid  = L("Versteckte Dateien mitz" AE "hlen", "Count hidden files");
    const char *note   = L("(gilt beim n" AE "chsten Scan)", "(applies to the next scan)");
    const char *l_excl = L("Nicht scannen (Ordner/Pfade, ; trennt):", "Do not scan (folders/paths, ; separated):");
    const char *b_save = L("Sichern", "Save"), *b_cancel = L("Abbruch", "Cancel"), *b_ok = "OK";
    int Y = ch / 2;                                       /* half a text line */
    int cb = ch;                                          /* checkbox: square */
    int lx = 4 * cw + cb;                                 /* label x */
    int bh = ch + 4;
    int W = 44 * cw, H = 36 * Y + bh, i;
    int cflag = cushion_ok ? 0 : OS_DISABLED;

    sobj(S_ROOT,   -1, S_T1, S_OK, G_BOX, OF_NONE, OS_NORMAL, 0x00001100L, NULL, 0, 0, W, H);
    sobj(S_T1,      S_CB_DIRS, -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, t1, 2 * cw, 2 * Y, 11 * cw, ch);
    sobj(S_CB_DIRS, S_L_DIRS,  -1, -1, G_BOXCHAR, OF_TOUCHEXIT, OS_NORMAL, CB_SPEC(0), NULL, 3 * cw, 5 * Y, cb, cb);
    sobj(S_L_DIRS,  S_CB_CUSH, -1, -1, G_STRING, OF_TOUCHEXIT, OS_NORMAL, 0, l_dirs, lx, 5 * Y, 30 * cw, ch);
    sobj(S_CB_CUSH, S_L_CUSH,  -1, -1, G_BOXCHAR, OF_TOUCHEXIT, cflag, CB_SPEC(0), NULL, 3 * cw, 8 * Y, cb, cb);
    sobj(S_L_CUSH,  S_L_MIN,   -1, -1, G_STRING, OF_TOUCHEXIT, cflag, 0, l_cush, lx, 8 * Y, 31 * cw, ch);
    sobj(S_L_MIN,   S_POP_MIN, -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, l_min, 3 * cw, 11 * Y + 2, 26 * cw, ch);
    sobj(S_POP_MIN, S_L_LANG,  -1, -1, G_BUTTON, OF_TOUCHEXIT, OS_SHADOWED, 0, pop_txt, 29 * cw, 11 * Y, 14 * cw, ch + 4);
    sobj(S_L_LANG,  S_POP_LANG, -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, l_lang, 3 * cw, 14 * Y + 2, 26 * cw, ch);
    sobj(S_POP_LANG, S_T2,     -1, -1, G_BUTTON, OF_TOUCHEXIT, OS_SHADOWED, 0, lang_txt, 29 * cw, 14 * Y, 14 * cw, ch + 4);
    sobj(S_T2,      S_CB_HID,  -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, t2, 2 * cw, 18 * Y, 4 * cw, ch);
    sobj(S_CB_HID,  S_L_HID,   -1, -1, G_BOXCHAR, OF_TOUCHEXIT, OS_NORMAL, CB_SPEC(0), NULL, 3 * cw, 21 * Y, cb, cb);
    sobj(S_L_HID,   S_NOTE,    -1, -1, G_STRING, OF_TOUCHEXIT, OS_NORMAL, 0, l_hid, lx, 21 * Y, 30 * cw, ch);
    sobj(S_NOTE,    S_L_EXCL,  -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, note, lx, 23 * Y, 30 * cw, ch);
    sobj(S_L_EXCL,  S_EXCL,    -1, -1, G_STRING, OF_NONE, OS_NORMAL, 0, l_excl, 3 * cw, 26 * Y, 41 * cw, ch);
    for (i = 0; i < 36; i++) { excl_tmpl[i] = '_'; excl_valid[i] = 'X'; }
    excl_tmpl[36] = excl_valid[36] = 0;
    excl_ted.te_ptext = t_excl; excl_ted.te_ptmplt = excl_tmpl; excl_ted.te_pvalid = excl_valid;
    excl_ted.te_font = 3; excl_ted.te_just = 0; excl_ted.te_color = 0x1180;
    excl_ted.te_thickness = -1; excl_ted.te_txtlen = 37; excl_ted.te_tmplen = 37;
    settree[S_EXCL].ob_spec.tedinfo = &excl_ted;
    sobj(S_EXCL,    S_SAVE,    -1, -1, G_FTEXT, OF_EDITABLE, OS_NORMAL, (long)&excl_ted, NULL,
         3 * cw, 28 * Y + 2, 36 * cw, ch);
    sobj(S_SAVE,    S_CANCEL,  -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT, OS_NORMAL, 0, b_save, 2 * cw, 32 * Y, 10 * cw, bh);
    sobj(S_CANCEL,  S_OK,      -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT, OS_NORMAL, 0, b_cancel, 17 * cw, 32 * Y, 10 * cw, bh);
    sobj(S_OK,      S_ROOT,    -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT | OF_DEFAULT | OF_LASTOB,
         OS_NORMAL, 0, b_ok, 32 * cw, 32 * Y, 10 * cw, bh);
}

static void settings_to_tree(void)
{
    settree[S_CB_DIRS].ob_spec.index = CB_SPEC(t_dirs);
    settree[S_CB_CUSH].ob_spec.index = CB_SPEC(t_cush);
    settree[S_CB_HID].ob_spec.index  = CB_SPEC(t_hid);
    set_pop_txt(t_min);
    sprintf(lang_txt, " %s \002", lang_name(t_lang));
    strncpy(t_excl, excl_str, 36); t_excl[36] = 0;
}

static void lang_switch(void);

/* returns 1 if the language changed (the caller closes the settings window) */
static int apply_settings(void)
{
    int relay = (t_dirs != show_dirs) || (t_min != min_px), newlang;
    int recolor = cushion_ok && (t_cush != cushions_on);

    show_dirs   = t_dirs;
    min_px      = t_min;
    show_hidden = t_hid;
    lang_cfg    = t_lang;
    scan_mask   = show_hidden ? 0x17 : 0x10;
    {
        int n = (int)strlen(t_excl);
        while (n > 0 && t_excl[n - 1] == ' ') t_excl[--n] = 0;
        strcpy(excl_str, t_excl);
        parse_excl();
    }
    if (recolor) {
        cushions_on = t_cush;
        menu_check(M_COLOR, cushions_on);
    }
    if (relay) relayout_redraw();
    else if (recolor) redraw_all();
    newlang = lang_decide();
    if (newlang != lang_en) { lang_en = newlang; lang_switch(); return 1; }
    return 0;
}

/* DXMAP.INF: plain "key=value" lines, next to the program (start directory) */
static void load_settings(void)
{
    char line[80], key[24];
    int v;
    FILE *f = fopen(inf_path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "win=", 4)) {
            int x, y, w, h;
            if (sscanf(line + 4, "%d,%d,%d,%d", &x, &y, &w, &h) == 4) {
                win_pos[0] = x; win_pos[1] = y; win_pos[2] = w; win_pos[3] = h;
            }
            continue;
        }
        if (!strncmp(line, "exclude=", 8)) {
            int n;
            strncpy(excl_str, line + 8, sizeof excl_str - 1);
            excl_str[sizeof excl_str - 1] = 0;
            n = (int)strlen(excl_str);
            while (n > 0 && (excl_str[n - 1] == '\n' || excl_str[n - 1] == '\r')) excl_str[--n] = 0;
            nexcl = -1;
            continue;
        }
        if (sscanf(line, "%23[^=]=%d", key, &v) == 2) {
            if      (!strcmp(key, "dirs"))     show_dirs = v != 0;
            else if (!strcmp(key, "cushions")) { if (cushion_ok) cushions_on = v != 0; }
            else if (!strcmp(key, "hidden"))   show_hidden = v != 0;
            else if (!strcmp(key, "minpx")) {
                int i;
                for (i = 0; i < NMIN; i++) if (min_steps[i] == v) min_px = v;
            }
            else if (!strcmp(key, "agecolor")) age_mode = v != 0;
            else if (!strcmp(key, "lang"))     lang_cfg = (v >= 0 && v <= 2) ? v : 0;
            else if (!strcmp(key, "free"))     show_free = v != 0;
            else if (!strncmp(key, "color", 5)) {
                int k = atoi(key + 5);
                if (k >= 0 && k < NNAMED && v >= 0 && v < NNAMED && key[5]) cat_color[k] = v;
            }
        }
    }
    fclose(f);
    scan_mask = show_hidden ? 0x17 : 0x10;
}

/* at exit: replace only the "win=" line of an existing DXMAP.INF, the other
 * settings stay as the user saved them (a key pressed for a moment is not stored) */
static void save_win_pos(void)
{
    static char lines[40][80];
    char l[80];
    int n = 0, i;
    FILE *f = fopen(inf_path, "r");
    if (!f || win_pos[2] <= 0) { if (f) fclose(f); return; }
    while (n < 39 && fgets(l, sizeof l, f))
        if (strncmp(l, "win=", 4)) strcpy(lines[n++], l);
    fclose(f);
    f = fopen(inf_path, "w");
    if (!f) return;
    for (i = 0; i < n; i++) fputs(lines[i], f);
    fprintf(f, "win=%d,%d,%d,%d\n", win_pos[0], win_pos[1], win_pos[2], win_pos[3]);
    fclose(f);
}

static void remember_pos(void)
{
    if (!mainwin || main_closed) return;
    if (mainwin->status & WS_ICONIFY)                /* the size before iconifying */
        WindGet(mainwin, WF_UNICONIFY, &win_pos[0], &win_pos[1], &win_pos[2], &win_pos[3]);
    else
        wind_get(mainwin->handle, WF_CURRXYWH, &win_pos[0], &win_pos[1], &win_pos[2], &win_pos[3]);
}

static int save_settings(void)
{
    FILE *f;
    remember_pos();
    f = fopen(inf_path, "w");
    if (!f) return 0;
    int i;
    fprintf(f, "; " APPNAME " settings\ndirs=%d\ncushions=%d\nhidden=%d\nminpx=%d\n",
            show_dirs, cushions_on, show_hidden, min_px);
    fprintf(f, "agecolor=%d\nfree=%d\nlang=%d\nexclude=%s\n", age_mode, show_free, lang_cfg, excl_str);
    if (win_pos[2] > 0)
        fprintf(f, "win=%d,%d,%d,%d\n", win_pos[0], win_pos[1], win_pos[2], win_pos[3]);
    for (i = 0; i < NNAMED; i++) fprintf(f, "color%d=%d\n", i, cat_color[i]);
    return fclose(f) == 0;
}

static void close_settings(WINDOW *win)
{
    ApplWrite(_AESapid, WM_DESTROY, win->handle, 0, 0, 0, 0);
}

static void __CDECL set_toggle(WINDOW *win, int index, int mode, void *data)
{
    int *var = (int *)data;
    int cbox = (index == S_L_DIRS || index == S_CB_DIRS) ? S_CB_DIRS :
               (index == S_L_CUSH || index == S_CB_CUSH) ? S_CB_CUSH : S_CB_HID;
    if (settree[cbox].ob_state & OS_DISABLED) return;
    *var = !*var;
    settree[cbox].ob_spec.index = CB_SPEC(*var);
    ObjcDrawParent(OC_FORM, win, cbox, 1, MAX_DEPTH);     /* root (white) + box, clipped */
    {   /* WinDom returns TOUCHEXIT objects on the press; the main loop waits for "any
         * button down", so the same click came in again and toggled straight back */
        short d, mb;
        do graf_mkstate(&d, &d, &mb, &d); while (mb);
    }
}

static void __CDECL set_popup(WINDOW *win, int index, int mode, void *data)
{
    static char items[NMIN][28];
    static char *list[NMIN];
    short x, y;
    int i, cur = 0, r;

    for (i = 0; i < NMIN; i++) {
        sprintf(items[i], L("  %2d Pixel%s  ", "  %2d pixels%s  "), min_steps[i],
                min_steps[i] == 1 ? L(" (alles einzeln)", " (everything single)") : "");
        list[i] = items[i];
        if (min_steps[i] == t_min) cur = i;
    }
    objc_offset(settree, index, &x, &y);
    r = MenuPopUp(list, x, y, NMIN, -1, cur + 1, P_LIST | P_WNDW | P_CHCK);
    if (r >= 1 && r <= NMIN) {
        t_min = min_steps[r - 1];
        set_pop_txt(t_min);
    }
    {   /* the popup's background was not restored in monochrome (TOS 4.04), so redraw
         * the whole settings window through the queue */
        short wx, wy, ww, wh;
        wind_get(win->handle, WF_CURRXYWH, &wx, &wy, &ww, &wh);
        ApplWrite(_AESapid, WM_REDRAW, win->handle, wx, wy, ww, wh);
    }
}

static void __CDECL set_lang_popup(WINDOW *win, int index, int mode, void *data)
{
    static char items[3][24];
    static char *list[3];
    short x, y, wx, wy, ww, wh;
    int i, r;
    for (i = 0; i < 3; i++) { sprintf(items[i], "  %s  ", lang_name(i)); list[i] = items[i]; }
    objc_offset(settree, index, &x, &y);
    r = MenuPopUp(list, x, y, 3, -1, t_lang + 1, P_LIST | P_WNDW | P_CHCK);
    if (r >= 1 && r <= 3) {
        t_lang = r - 1;
        sprintf(lang_txt, " %s \002", lang_name(t_lang));
    }
    wind_get(win->handle, WF_CURRXYWH, &wx, &wy, &ww, &wh);
    ApplWrite(_AESapid, WM_REDRAW, win->handle, wx, wy, ww, wh);
}

static void __CDECL set_button(WINDOW *win, int index, int mode, void *data)
{
    int newlang;
    ObjcChange(OC_FORM, win, index, OS_NORMAL, TRUE);
    if (index == S_CANCEL) { close_settings(win); return; }
    newlang = apply_settings();
    if (index == S_SAVE) {
        if (save_settings())
            snprintf(status_msg, sizeof status_msg, "%s", L("Einstellungen gesichert", "Settings saved"));
        else
            snprintf(status_msg, sizeof status_msg, L("Konnte %s nicht schreiben", "Could not write %s"), inf_path);
        update_info();
        if (!newlang) return;                             /* Sichern keeps the window open ... */
    }
    close_settings(win);                                  /* ... unless it is in the old language */
}

static void __CDECL setwin_destroy(WINDOW *win, short buff[8])
{
    setwin = NULL;
}

static void settings(void)
{
    if (setwin) {                                         /* already open: bring it to front */
        WindSet(setwin, WF_TOP, 0, 0, 0, 0);
        return;
    }
    t_dirs = show_dirs; t_cush = cushions_on; t_hid = show_hidden; t_min = min_px; t_lang = lang_cfg;
    build_settings();
    settings_to_tree();
    setwin = FormCreate(settree, WAT_FORM, NULL, (char *)L(APPNAME ": Einstellungen", APPNAME ": Settings"),
                        NULL, TRUE, FALSE);
    if (!setwin) return;
    EvntAdd(setwin, WM_DESTROY, setwin_destroy, EV_TOP);
    ObjcAttachFormFunc(setwin, S_CB_DIRS, set_toggle, &t_dirs);
    ObjcAttachFormFunc(setwin, S_L_DIRS,  set_toggle, &t_dirs);
    ObjcAttachFormFunc(setwin, S_CB_CUSH, set_toggle, &t_cush);
    ObjcAttachFormFunc(setwin, S_L_CUSH,  set_toggle, &t_cush);
    ObjcAttachFormFunc(setwin, S_CB_HID,  set_toggle, &t_hid);
    ObjcAttachFormFunc(setwin, S_L_HID,   set_toggle, &t_hid);
    ObjcAttachFormFunc(setwin, S_POP_MIN, set_popup, NULL);
    ObjcAttachFormFunc(setwin, S_POP_LANG, set_lang_popup, NULL);
    ObjcAttachFormFunc(setwin, S_SAVE,    set_button, NULL);
    ObjcAttachFormFunc(setwin, S_CANCEL,  set_button, NULL);
    ObjcAttachFormFunc(setwin, S_OK,      set_button, NULL);
}

static char lastdest[PATHLEN];
static short popup_x, popup_y;

static int ci_char(int c)
{
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == '/') c = '\\';
    return c;
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b && ci_char((unsigned char)*a) == ci_char((unsigned char)*b)) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int ci_prefix(const char *s, const char *pre)
{
    while (*pre && *s && ci_char((unsigned char)*s) == ci_char((unsigned char)*pre)) { s++; pre++; }
    return *pre == 0;
}

static void safe_text(char *dst, const char *src, int max)
{
    int len = (int)strlen(src), i = 0;
    if (len > max) { src += len - max + 3; dst[i++] = '.'; dst[i++] = '.'; dst[i++] = '.'; }
    for (; *src && i < max; src++) {
        char c = *src;
        if (c == '|' || c == '[' || c == ']' || c == '%') c = '_';
        dst[i++] = c;
    }
    dst[i] = 0;
}

static void err_alert(const char *what, const char *name, long code)
{
    char n[48], b[300];
    safe_text(n, name, 36);
    sprintf(b, L("[3][%s|%s|Fehler %ld][ OK ]", "[3][%s|%s|Error %ld][ OK ]"), what, n, code);
    FormAlert(1, b);
}

static int file_exists(const char *path)
{
    long h = Fopen(path, 0);
    if (h >= 0) { Fclose((short)h); return 1; }
    return 0;
}

/* Esc pressed? Polls the AES keyboard without waiting (other keys are dropped) */
static int esc_pressed(void)
{
    short msg[8], d, key = 0;
    int ev = evnt_multi(MU_KEYBD | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 0L, &d, &d, &d, &d, &key, &d);
    return (ev & MU_KEYBD) && (key & 0xFF) == 0x1B;
}

#define COPY_ABORT  (-1000L)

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

static void size_adjust(Node *d, u64 delta, int add)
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

static void node_remove(Node *n)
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

static void finish_op(void)
{
    if (nmatch) search_clear();
    update_title();
    relayout_redraw();
    update_info();
    lists_refresh();
}

#define MAXSUB   1000
#define ITEMLEN  96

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

enum { K_RECENT, K_DRIVE, K_FSEL, K_HERE, K_UP, K_DIR, K_PREV, K_MORE };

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

/* ---- folder operations: copy, move and delete whole folder trees ----------------------
 * Every folder is listed completely first and then processed, so deleting entries never
 * disturbs a running directory search. Symbolic links (MiNT) are never followed: they
 * are copied like files and deleted as links. */
typedef struct { char **v; int n, cap; } NameList;     /* entries "D<name>" or "F<name>" */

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

static int is_dir(const char *path)
{
    if (use_mint) {
        static XA xa;
        if (Fxattr(0, path, &xa) == 0) return (xa.mode & XA_IFMT) == XA_IFDIR;
    }
    {
        long a = Fattrib(path, 0, 0);
        return a >= 0 && (a & 0x10);
    }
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

static long fop_files;                   /* files done by the current folder operation */
static clock_t fop_last;
static char fop_err[PATHLEN];            /* path the first error happened at */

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

static void strip_slash(char *p)
{
    size_t len = strlen(p);
    while (len > 3 && (p[len - 1] == '\\' || p[len - 1] == '/')) p[--len] = 0;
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

/* ---------------------------------------------------------------------------------
 * Desktop integration
 *  - AV protocol (Thing, Jinnee, Gemini, MagiC desktop, TeraDesk ...): open a file with
 *    its program (AV_STARTPROG), show it in a desktop window (AV_XWIND), delete via the
 *    desktop (AV_DELFILE). Only offered if the server announces the message in
 *    VA_PROTOSTATUS. Strings sent to the server live in global memory (Mxalloc
 *    MX_GLOBAL), otherwise MiNT's memory protection would stop the server reading them.
 *  - VA_START: the desktop hands over a folder (folder dropped on the running DxMap's
 *    icon, or double click when DxMap is the viewer) -> scan it.
 *  - AP_DRAGDROP: a folder or file dropped on a DxMap window (MiNT/MagiC pipes).
 * ------------------------------------------------------------------------------- */
#define AV_PROTOKOLL   0x4700
#define VA_START       0x4711
#define AV_STARTPROG   0x4722
#define AV_EXIT        0x4736
#define AV_STARTED     0x4738
#define AV_XWIND       0x4740
#define AV_DELFILE     0x4757
#define VA_FILEDELETED 0x4758

static char *av_mem;                     /* 2 * PATHLEN of global memory */
static int   av_ok;

static void av_init(void)
{
    long m = Mxalloc(2L * PATHLEN, MX_GLOBAL | 3);
    if (m <= 0) m = (long)Malloc(2L * PATHLEN);
    av_mem = m > 0 ? (char *)m : NULL;
    av_ok = av_mem && AvInit("DXMAP   ", 0x0002 /* VA_START understood */, 1000L) >= 0;
}

static int av_can(int word, int bit)
{
    INT16 *st;
    if (!av_ok || !(st = AvStatus())) return 0;
    return (st[word] >> bit) & 1;
}
#define AV_CAN_OPEN   av_can(0, 5)
#define AV_CAN_XWIND  av_can(0, 11)
#define AV_CAN_DEL    av_can(1, 1)

static int av_open_file(const Node *n)
{
    if (!AV_CAN_OPEN || !build_path(n, av_mem, PATHLEN)) return 0;
    ApplWrite(app.avid, AV_STARTPROG, ADR(av_mem), 0, 0, 0);
    return 1;
}

/* open a desktop window on the folder; for a file the wildcard selects it */
static int av_show(const Node *n)
{
    const Node *dir = n->isdir ? n : n->parent;
    int len;
    if (!AV_CAN_XWIND || !dir || !build_path(dir, av_mem, PATHLEN - 2)) return 0;
    len = (int)strlen(av_mem);
    if (len && av_mem[len - 1] != '\\') strcat(av_mem, "\\");
    strncpy(av_mem + PATHLEN, n->isdir ? "*" : n->name, PATHLEN - 1);
    av_mem[2 * PATHLEN - 1] = 0;
    ApplWrite(app.avid, AV_XWIND, ADR(av_mem), ADR(av_mem + PATHLEN), n->isdir ? 0x0005 : 0x0007);
    return 1;
}

static void av_delete(Node *n)
{
    INT16 msg[8];
    char t[48], b[200];
    int len, gone;
    if (!AV_CAN_DEL || !n->parent || !build_path(n, av_mem, PATHLEN - 2)) return;
    safe_text(t, n->name, 28);
    if (n->isdir)
        sprintf(b, L("[3][Ordner mit Inhalt " UE "ber|den Desktop l" OE "schen?|%s][L" OE "schen|Abbruch]",
                     "[3][Delete folder and contents|via the desktop?|%s][Delete|Cancel]"), t);
    else
        sprintf(b, L("[2][Datei " UE "ber den Desktop|l" OE "schen?|%s][L" OE "schen|Abbruch]",
                     "[2][Delete file via|the desktop?|%s][Delete|Cancel]"), t);
    if (FormAlert(2, b) != 1) return;
    len = (int)strlen(av_mem);
    if (n->isdir && len && av_mem[len - 1] != '\\') strcat(av_mem, "\\");   /* AV: folders end in '\\' */
    ApplWrite(app.avid, AV_DELFILE, ADR(av_mem), 0, 0, 0);
    mouse_busy(1);
    if (!AvWaitfor(VA_FILEDELETED, msg, n->isdir ? 600000L : 10000L)) msg[3] = 0;
    mouse_busy(0);
    if (n->isdir) { strip_slash(av_mem); gone = !is_dir(av_mem); }
    else          gone = !file_exists(av_mem);
    if (n->isdir && !gone && msg[3] == 1) {          /* only partly deleted: re-read it */
        snprintf(status_msg, sizeof status_msg, L("Desktop hat nicht alles gel" OE "scht: %s",
                                                  "Desktop did not delete everything: %s"), n->name);
        rescan_dir(n);
        keep_msg = 1;
        return;
    }
    if (msg[3] == 1 && gone) {
        snprintf(status_msg, sizeof status_msg, L("Gel" OE "scht (Desktop): %s", "Deleted (desktop): %s"), n->name);
        node_remove(n);
        finish_op();
    } else {
        snprintf(status_msg, sizeof status_msg, L("Desktop hat nicht gel" OE "scht: %s",
                                                  "Desktop did not delete: %s"), n->name);
        update_info();
    }
}

/* first argument of an Atari command line; 'quoted' arguments with '' for a quote */
static void first_arg(const char *src, char *dst, int max)
{
    int n = 0;
    while (*src == ' ') src++;
    if (*src == '\'') {
        src++;
        while (*src && n < max - 1) {
            if (*src == '\'') { if (src[1] == '\'') { dst[n++] = '\''; src += 2; continue; } break; }
            dst[n++] = *src++;
        }
    } else
        while (*src && *src != ' ' && n < max - 1) dst[n++] = *src++;
    dst[n] = 0;
}

/* scan a folder handed over by the desktop; for a file, its folder */
static void open_path(const char *p)
{
    char path[PATHLEN];
    int len;
    strncpy(path, p, sizeof path - 1); path[sizeof path - 1] = 0;
    len = (int)strlen(path);
    if (!len) return;
    if (path[len - 1] != '\\' && path[len - 1] != ':') {
        if (!is_dir(path)) {
            char *bs = strrchr(path, '\\');
            if (bs) *bs = 0;
        }
    }
    start_scan(path);
}

static void __CDECL on_vastart(WINDOW *win, short buff[8])
{
    char *cmd = *(char **)&buff[3];
    char arg[PATHLEN];
    if (cmd) {
        first_arg(cmd, arg, sizeof arg);
        if (arg[0]) open_path(arg);
    }
    ApplWrite(buff[1], AV_STARTED, buff[3], buff[4], 0, 0, 0);
}

/* AP_DRAGDROP receiver: answer with "ARGS" as the wanted type, read the file names */
#define DD_OK   0
#define DD_NAK  1
#define DD_EXT  2

static void __CDECL on_dragdrop(WINDOW *win, short buff[8])
{
    static char pipe[] = "U:\\PIPE\\DRAGDROP.AA";
    char exts[32], hdr[128], *data = NULL;
    unsigned short hlen;
    long fd, size, oldsig;
    int done = 0;

    if (!use_mint) return;
    pipe[17] = (char)((buff[7] >> 8) & 0xFF);
    pipe[18] = (char)(buff[7] & 0xFF);
    fd = Fopen(pipe, 2);
    if (fd < 0) return;
    oldsig = Psignal(13 /* SIGPIPE */, (long)1 /* SIG_IGN */);
    memset(exts, 0, sizeof exts);
    memcpy(exts, "ARGS", 4);
    hdr[0] = DD_OK;
    Fwrite((short)fd, 1, hdr);
    Fwrite((short)fd, 32, exts);
    while (!done) {
        if (Fread((short)fd, 2, &hlen) != 2 || hlen < 8) break;
        if (hlen <= sizeof hdr) {
            if (Fread((short)fd, hlen, hdr) != hlen) break;
        } else {                                          /* long names: keep type+size */
            long rest = hlen - (long)sizeof hdr;
            char skip[64];
            if (Fread((short)fd, sizeof hdr, hdr) != (long)sizeof hdr) break;
            while (rest > 0) {
                long k = rest > (long)sizeof skip ? (long)sizeof skip : rest;
                if (Fread((short)fd, k, skip) != k) { rest = -1; break; }
                rest -= k;
            }
            if (rest < 0) break;
        }
        size = ((long)(unsigned char)hdr[4] << 24) | ((long)(unsigned char)hdr[5] << 16) |
               ((long)(unsigned char)hdr[6] << 8) | (unsigned char)hdr[7];
        if (memcmp(hdr, "ARGS", 4) || size <= 0 || size > 4 * PATHLEN ||
            !(data = (char *)malloc(size + 1))) {
            char c = DD_EXT;                              /* please try another type */
            Fwrite((short)fd, 1, &c);
            continue;
        }
        { char c = DD_OK; Fwrite((short)fd, 1, &c); }
        if (Fread((short)fd, size, data) == size) {
            char arg[PATHLEN];
            data[size] = 0;
            first_arg(data, arg, sizeof arg);
            if (arg[0]) open_path(arg);
        }
        done = 1;
    }
    if (data) free(data);
    Fclose((short)fd);
    Psignal(13, oldsig);
}

static void dir_popup(Node *n, short mx, short my);

static void file_popup(Node *n, short mx, short my)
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
static void dir_popup(Node *n, short mx, short my)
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

static OBJECT menutree[M_NOBJ];

static void obj(int i, int next, int head, int tail, int type, int flags,
                int state, long spec, const char *str,
                int x, int y, int w, int h)
{
    OBJECT *o = &menutree[i];
    o->ob_next = next; o->ob_head = head; o->ob_tail = tail;
    o->ob_type = type; o->ob_flags = flags; o->ob_state = state;
    if (str) o->ob_spec.free_string = (char *)str; else o->ob_spec.index = spec;
    o->ob_x = x; o->ob_y = y; o->ob_width = w; o->ob_height = h;
}

/* "  label .... key  " with all entries of a drop-down padded to the same width */
static void mitem(char *dst, const char *label, const char *key, int width)
{
    int n;
    sprintf(dst, "  %s", label);
    n = (int)strlen(dst);
    while (n < width - (int)strlen(key) - 2) dst[n++] = ' ';
    dst[n] = 0;
    strcat(dst, key);
    strcat(dst, "  ");
}

static void build_menu(int scrw)
{
    static char t0[] = " " APPNAME " ";
    char *t1 = (char *)L(" Datei ", " File "), *t2 = (char *)L(" Ansicht ", " View ");
    static char i_info[]  = "  Info...  ^I  ";
    static char dv[ND][48], sep1[48];
    static const char *dl_de[ND][2] = {
        { OEC "ffnen...", "^O" }, { "Suchen...", "^F" }, { "Liste exportieren...", "^L" },
        { NULL, NULL }, { "Einstellungen...", "^E" }, { NULL, NULL }, { "Beenden", "^Q" } };
    static const char *dl_en[ND][2] = {
        { "Open...", "^O" }, { "Find...", "^F" }, { "Export list...", "^L" },
        { NULL, NULL }, { "Settings...", "^E" }, { NULL, NULL }, { "Quit", "^Q" } };
    static char v[NV][48], sep3[48];
    static const char *vl_de[NV][2] = {
        { "Farbmodus", "^C" }, { "Nach Alter f" AE "rben", "A" },
        { "Freien Speicher zeigen", "" }, { "Filter...", "F" }, { "Farben...", "" },
        { NULL, NULL },
        { "Aktualisieren", "^R" },
        { NULL, NULL },
        { "Hineinzoomen", "Return" }, { "Eine Ebene hoch", "Backspace" },
        { "Zur" UE "ck", "Undo" }, { "Vor", "Shift+Undo" }, { "Ganz nach oben", "Home" },
        { NULL, NULL },
        { "Gr" OE "\236te Dateien", "^G" }, { "Baumansicht", "^B" } };
    static const char *vl_en[NV][2] = {
        { "Colour mode", "^C" }, { "Colour by age", "A" },
        { "Show free space", "" }, { "Filter...", "F" }, { "Colours...", "" },
        { NULL, NULL },
        { "Refresh", "^R" },
        { NULL, NULL },
        { "Zoom in", "Return" }, { "One level up", "Backspace" },
        { "Back", "Undo" }, { "Forward", "Shift+Undo" }, { "Top level", "Home" },
        { NULL, NULL },
        { "Largest files", "^G" }, { "Tree view", "^B" } };
    const char *(*dl)[2] = lang_en ? dl_en : dl_de;
    const char *(*vl)[2] = lang_en ? vl_en : vl_de;
    int barh = ch + 3;
    int l0 = (int)strlen(t0), l1 = (int)strlen(t1), l2 = (int)strlen(t2);
    int w0 = (int)strlen(i_info);
    int w1 = 0, w2 = 0, ml = 0, mk = 0;
    int tx0 = 0, tx1 = l0 * cw, tx2 = (l0 + l1) * cw;
    int base = cw;
    int i;

    for (i = 0; i < NV; i++)
        if (vl[i][0]) {
            if ((int)strlen(vl[i][0]) > ml) ml = (int)strlen(vl[i][0]);
            if ((int)strlen(vl[i][1]) > mk) mk = (int)strlen(vl[i][1]);
        }
    w2 = 2 + ml + 2 + mk + 2;
    ml = mk = 0;
    for (i = 0; i < ND; i++)
        if (dl[i][0]) {
            if ((int)strlen(dl[i][0]) > ml) ml = (int)strlen(dl[i][0]);
            if ((int)strlen(dl[i][1]) > mk) mk = (int)strlen(dl[i][1]);
        }
    w1 = 2 + ml + 2 + mk + 2;
    for (i = 0; i < w1; i++) sep1[i] = '-';
    sep1[w1] = 0;
    for (i = 0; i < ND; i++)
        if (dl[i][0]) mitem(dv[i], dl[i][0], dl[i][1], w1);
    for (i = 0; i < w2; i++) sep3[i] = '-';
    sep3[w2] = 0;
    for (i = 0; i < NV; i++)
        if (vl[i][0]) mitem(v[i], vl[i][0], vl[i][1], w2);

    obj(0, -1, 1, 6, G_IBOX, OF_NONE, 0, 0L, NULL, 0, 0, scrw, barh + NV * ch);
    obj(1, 6, 2, 2, G_BOX, OF_NONE, 0, 0x00001100L, NULL, 0, 0, scrw, barh);
    obj(2, 1, 3, 5, G_IBOX, OF_NONE, 0, 0L, NULL, base, 0, (l0 + l1 + l2) * cw, barh);
    obj(3, 4, -1, -1, G_TITLE, OF_NONE, 0, 0L, t0, tx0, 0, l0 * cw, barh);
    obj(4, 5, -1, -1, G_TITLE, OF_NONE, 0, 0L, t1, tx1, 0, l1 * cw, barh);
    obj(5, 2, -1, -1, G_TITLE, OF_NONE, 0, 0L, t2, tx2, 0, l2 * cw, barh);
    obj(6, 0, 7, ABOX, G_IBOX, OF_NONE, 0, 0L, NULL, 0, barh, scrw, NV * ch);

    obj(7, 9, 8, 8, G_BOX, OF_NONE, 0, 0x00FF1100L, NULL, base + tx0, 0, w0 * cw, ch);
    obj(M_INFO, 7, -1, -1, G_STRING, OF_NONE, 0, 0L, i_info, 0, 0, w0 * cw, ch);

    obj(9, ABOX, DM(0), DM(ND - 1), G_BOX, OF_NONE, 0, 0x00FF1100L, NULL, base + tx1, 0, w1 * cw, ND * ch);
    for (i = 0; i < ND; i++) {
        int o = DM(i), last = (i == ND - 1);
        if (dl[i][0])
            obj(o, last ? 9 : o + 1, -1, -1, G_STRING, OF_NONE, 0, 0L, dv[i], 0, i * ch, w1 * cw, ch);
        else
            obj(o, o + 1, -1, -1, G_STRING, OF_NONE, OS_DISABLED, 0L, sep1, 0, i * ch, w1 * cw, ch);
    }

    obj(ABOX, 6, VM(0), VM(NV - 1), G_BOX, OF_NONE, 0, 0x00FF1100L, NULL, base + tx2, 0, w2 * cw, NV * ch);
    for (i = 0; i < NV; i++) {
        int o = VM(i), last = (i == NV - 1);
        if (vl[i][0])
            obj(o, last ? ABOX : o + 1, -1, -1, G_STRING, last ? OF_LASTOB : OF_NONE, 0, 0L,
                v[i], 0, i * ch, w2 * cw, ch);
        else
            obj(o, o + 1, -1, -1, G_STRING, OF_NONE, OS_DISABLED, 0L, sep3, 0, i * ch, w2 * cw, ch);
    }

    if (!cushion_ok) menutree[M_COLOR].ob_state |= OS_DISABLED;
}

/* ---------------------------------------------------------------------------------
 * Text windows (Info, scan details): a WinDom form in its own window instead of a
 * modal alert, so under MiNT/MagiC the rest of the system keeps running. Lines are
 * G_STRINGs plus an OK button; OK or the closer close it, and the AES sends the
 * redraw for what was under it. Opening it again just tops it (FormCreate finds the
 * window by its tree) and refreshes the text.
 * ------------------------------------------------------------------------------- */
#define TW_MAXL  12
typedef struct {
    OBJECT  tree[TW_MAXL + 2];
    char    line[TW_MAXL][64];
    char    name[48];
    WINDOW *win;
} TextWin;
static TextWin tw_info, tw_det;

static void __CDECL tw_destroy(WINDOW *win, short buff[8])
{
    if (tw_info.win == win) tw_info.win = NULL;
    if (tw_det.win  == win) tw_det.win  = NULL;
}

static void __CDECL tw_ok(WINDOW *win, int index, int mode, void *data)
{
    ObjcChange(OC_FORM, win, index, OS_NORMAL, FALSE);
    ApplWrite(_AESapid, WM_DESTROY, win->handle, 0, 0, 0, 0);
}

static void text_window(TextWin *t, int n)
{
    OBJECT *o = t->tree;
    int i, maxl = 20, bh = ch + 4, W, H, ok = n + 1;
    short rx = o[0].ob_x, ry = o[0].ob_y;               /* keep the position if open */

    for (i = 0; i < n; i++) if ((int)strlen(t->line[i]) > maxl) maxl = (int)strlen(t->line[i]);
    W = (maxl + 4) * cw;
    H = (n + 3) * ch + bh;
    memset(o, 0, sizeof t->tree);
    o[0].ob_next = -1; o[0].ob_head = 1; o[0].ob_tail = ok;
    o[0].ob_type = G_BOX; o[0].ob_spec.index = 0x00001100L;
    o[0].ob_x = t->win ? rx : 0; o[0].ob_y = t->win ? ry : 0;
    o[0].ob_width = W; o[0].ob_height = H;
    for (i = 0; i < n; i++) {
        OBJECT *l = &o[i + 1];
        l->ob_next = i + 2; l->ob_head = l->ob_tail = -1;
        l->ob_type = G_STRING; l->ob_spec.free_string = t->line[i];
        l->ob_x = 2 * cw; l->ob_y = (i + 1) * ch;
        l->ob_width = (int)strlen(t->line[i]) * cw; l->ob_height = ch;
    }
    o[ok].ob_next = 0; o[ok].ob_head = o[ok].ob_tail = -1;
    o[ok].ob_type = G_BUTTON; o[ok].ob_spec.free_string = "OK";
    o[ok].ob_flags = OF_SELECTABLE | OF_EXIT | OF_DEFAULT | OF_LASTOB;
    o[ok].ob_width = 10 * cw; o[ok].ob_height = bh;
    o[ok].ob_x = (W - 10 * cw) / 2; o[ok].ob_y = (n + 2) * ch;

    if (t->win) {                                        /* already open: top + refresh */
        short x, y, w, h;
        WindSet(t->win, WF_TOP, 0, 0, 0, 0);
        wind_get(t->win->handle, WF_CURRXYWH, &x, &y, &w, &h);
        ApplWrite(_AESapid, WM_REDRAW, t->win->handle, x, y, w, h);
        return;
    }
    t->win = FormCreate(o, WAT_FORM, NULL, t->name, NULL, TRUE, FALSE);
    if (!t->win) return;
    EvntAdd(t->win, WM_DESTROY, tw_destroy, EV_TOP);
    ObjcAttachFormFunc(t->win, ok, tw_ok, NULL);
}

static void show_info(void)
{
    static const char *txt_de[] = {
        APPNAME " " APPVERSION " f" UE "r Atari",
        "Treemap der Plattenbelegung",
        "",
        "\275 2026 Bernd Mueller",
        "Freie Software unter der GNU GPL v3 oder",
        "sp" AE "ter, ohne jede Gew" AE "hr.",
        "",
        "Klick: w" AE "hlen     Doppelklick/Return: Zoom",
        "Backspace: heraus   Rechtsklick: Datei-Men" UE,
        "+ / -: Mindestgr" OE "\236e   T: Messung   D: Details",
        "Esc: Scan abbrechen   Strg+Q: Beenden"
    };
    static const char *txt_en[] = {
        APPNAME " " APPVERSION " for Atari",
        "Treemap of disk usage",
        "",
        "\275 2026 Bernd Mueller",
        "Free software under the GNU GPL v3 or",
        "later, without any warranty.",
        "",
        "Click: select      Double click/Return: zoom",
        "Backspace: zoom out   Right click: file menu",
        "+ / -: minimum size   T: timing   D: details",
        "Esc: cancel scan   Ctrl+Q: quit"
    };
    const char **txt = lang_en ? txt_en : txt_de;
    int i, n = (int)(sizeof txt_de / sizeof txt_de[0]);
    for (i = 0; i < n; i++) { strncpy(tw_info.line[i], txt[i], 63); tw_info.line[i][63] = 0; }
    strcpy(tw_info.name, " " APPNAME ": Info ");
    text_window(&tw_info, n);
}

static void show_scan_details(void)
{
    char a1[12], a2[12], a3[12], a4[12], a5[12];
    const char *mode = !use_mint ? "Fsfirst" : use_dx ? "Dxreaddir" : "Dreaddir+Fxattr";
    clock_t rest = scan_ticks > t_step ? scan_ticks - t_step : 0;
    char (*L)[64] = tw_det.line;

    fmt_ticks(scan_ticks, a1);
    fmt_ticks(rest, a5);
    sprintf(L[0], L("Scan gesamt     %7s s", "Scan total      %7s s"), a1);
    sprintf(L[1], L("Lesemethode     %s", "Read method     %s"), mode);
    if (probed) {
        fmt_ticks(t_step > t_node ? t_step - t_node : 0, a2);
        fmt_ticks(t_node - t_hue, a3);
        fmt_ticks(t_hue, a4);
        sprintf(L[2], L("OS lesen        %7s s", "OS reading      %7s s"), a2);
        sprintf(L[3], L("Knoten/malloc   %7s s", "Nodes/malloc    %7s s"), a3);
        sprintf(L[4], L("Endung/Farbe    %7s s", "Extension/colour%7s s"), a4);
    } else {
        fmt_ticks(t_step, a2);
        sprintf(L[2], L("Ordner lesen    %7s s", "Folder reading  %7s s"), a2);
        sprintf(L[3], "%s", L("Knoten/malloc         -", "Nodes/malloc          -"));
        sprintf(L[4], "%s", L("Endung/Farbe          -", "Extension/colour      -"));
    }
    sprintf(L[5], L("GUI/Rest        %7s s", "GUI/rest        %7s s"), a5);
    sprintf(L[6], L("Dateien/Ordner  %lu / %lu", "Files/folders   %lu / %lu"), n_files, n_dirs);
    sprintf(L[7], "%s", probed ? L("(gemessen mit T; die Messung kostet selbst Zeit)",
                                   "(measured with T; measuring costs time itself)")
                               : L("Genauer: T vor dem Scan einschalten.",
                                   "More detail: switch on T before the scan."));
    strcpy(tw_det.name, L(" " APPNAME ": Scan-Details ", " " APPNAME ": Scan details "));
    text_window(&tw_det, 8);
}

/* language changed while running: rebuild the menu, close windows that were built in
 * the old language (they come back in the new one when opened again), rename list
 * windows and the free-space tile, redraw everything */
static void lang_switch(void)
{
    int k;
    build_menu(app.w);
    menu_check(M_COLOR, cushions_on);
    menu_check(M_AGE, age_mode);
    menu_check(M_FREE, show_free);
    if (colwin)      ApplWrite(_AESapid, WM_DESTROY, colwin->handle, 0, 0, 0, 0);
    if (findwin)     ApplWrite(_AESapid, WM_DESTROY, findwin->handle, 0, 0, 0, 0);
    if (tw_info.win) ApplWrite(_AESapid, WM_DESTROY, tw_info.win->handle, 0, 0, 0, 0);
    if (tw_det.win)  ApplWrite(_AESapid, WM_DESTROY, tw_det.win->handle, 0, 0, 0, 0);
    for (k = 0; k < 2; k++)
        if (lwin[k].win) {
            lw_set_title(k);
            WindSetStr(lwin[k].win, WF_NAME, lwin[k].name);
            lw_redraw(&lwin[k]);
        }
    if (free_node) free_node->name = (char *)L("<Freier Speicher>", "<Free space>");
    snprintf(status_msg, sizeof status_msg, "%s", L("Sprache: Deutsch", "Language: English"));
    update_title();
    update_info();
    post_full_redraw();
}


/* ---- own menu loop ---------------------------------------------------------------- */
static int menu_box_of(int title)
{
    return title == 3 ? 7 : title == 4 ? 9 : ABOX;
}

static void menu_obj_rect(int ob, int margin, GRECT *g)
{
    short x, y;
    objc_offset(menutree, ob, &x, &y);
    g->g_x = x - margin; g->g_y = y - margin;
    g->g_w = menutree[ob].ob_width + 2 * margin; g->g_h = menutree[ob].ob_height + 2 * margin;
}

/* draw a part of the menu tree, clipped to g, with the screen locked */
static void menu_draw(int start, int depth, const GRECT *g)
{
    wind_update(BEG_UPDATE);
    graf_mouse(M_OFF, 0L);
    objc_draw(menutree, start, depth, g->g_x, g->g_y, g->g_w, g->g_h);
    graf_mouse(M_ON, 0L);
    wind_update(END_UPDATE);
}

static int menu_is_item(int box, int ob)
{
    int c;
    for (c = menutree[box].ob_head; c != box && c >= 0; c = menutree[c].ob_next)
        if (c == ob) return 1;
    return 0;
}

static void menu_open(int title)
{
    GRECT g;
    int box = menu_box_of(title);
    menutree[title].ob_state |= OS_SELECTED;
    menu_obj_rect(title, 0, &g);
    menu_draw(1, 2, &g);
    menu_obj_rect(box, 2, &g);
    form_dial(FMD_START, 0, 0, 0, 0, g.g_x, g.g_y, g.g_w, g.g_h);
    menu_draw(box, MAX_DEPTH, &g);
}

/* close a drop-down: title back to normal, area under the box redrawn */
static void menu_close(int title)
{
    GRECT g, w;
    int box = menu_box_of(title);
    menutree[title].ob_state &= ~OS_SELECTED;
    menu_obj_rect(title, 0, &g);
    menu_draw(1, 2, &g);
    menu_obj_rect(box, 2, &g);
    w = work;
    if (g.g_x >= w.g_x && g.g_y >= w.g_y && g.g_x + g.g_w <= w.g_x + w.g_w &&
        g.g_y + g.g_h <= w.g_y + w.g_h)
        EvntRedrawGrect(mainwin, &g);                    /* inside our window: redraw now */
    else
        form_dial(FMD_FINISH, 0, 0, 0, 0, g.g_x, g.g_y, g.g_w, g.g_h);   /* AES informs all */
}

/* runs while a title is open; returns the chosen entry or -1 */
static int menu_loop(int title)
{
    short mx, my, mb, ks, key, d, msg[8];
    int item = -1, ev;

    wind_update(BEG_MCTRL);
    menu_place();
    menu_open(title);
    do graf_mkstate(&mx, &my, &mb, &ks); while (mb);     /* the click that opened it */
    for (;;) {
        int ob, box = menu_box_of(title), nitem;
        ev = evnt_multi(MU_BUTTON | MU_KEYBD | MU_TIMER, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 30L, &mx, &my, &mb, &ks, &key, &d);
        if (ev & MU_KEYBD) { if (item >= 0) menutree[item].ob_state &= ~OS_SELECTED; item = -1; break; }
        ob = objc_find(menutree, 0, MAX_DEPTH, mx, my);
        if (ob >= 3 && ob <= 5 && ob != title && !(menutree[ob].ob_state & OS_DISABLED)) {
            if (item >= 0) menutree[item].ob_state &= ~OS_SELECTED;
            item = -1;
            menu_close(title);
            title = ob;
            menu_open(title);
            continue;
        }
        nitem = (ob >= 0 && menu_is_item(box, ob) && !(menutree[ob].ob_state & OS_DISABLED)) ? ob : -1;
        if (nitem != item) {                             /* only the two entries change */
            GRECT g;
            if (item >= 0) {
                menutree[item].ob_state &= ~OS_SELECTED;
                menu_obj_rect(item, 0, &g);
                menu_draw(box, MAX_DEPTH, &g);
            }
            if (nitem >= 0) {
                menutree[nitem].ob_state |= OS_SELECTED;
                menu_obj_rect(nitem, 0, &g);
                menu_draw(box, MAX_DEPTH, &g);
            }
            item = nitem;
        }
        if (ev & MU_BUTTON) break;                       /* click: entry or outside = cancel */
    }
    if (item >= 0) menutree[item].ob_state &= ~OS_SELECTED;
    menu_close(title);
    do graf_mkstate(&mx, &my, &mb, &ks); while (mb);
    wind_update(END_MCTRL);
    return item;
}

static void menu_exec(int item)
{
    short x, y, d;
    switch (item) {
    case M_INFO:    show_info(); break;
    case M_OPEN:    if (!scanning) choose_folder(); break;
    case M_SEARCH:  search_window(); break;
    case M_EXPORT:  export_list(); break;
    case M_PREF:    settings(); break;
    case M_QUIT:    ApplWrite(_AESapid, WM_DESTROY, mainwin->handle, 0, 0, 0, 0); break;
    case M_COLOR:   toggle_colors(); break;
    case M_AGE:     toggle_age(); break;
    case M_FREE:    toggle_free(); break;
    case M_FILTER:  graf_mkstate(&x, &y, &d, &d); filter_menu(x, y); break;
    case M_COLORS:  colors_window(); break;
    case M_REFRESH: refresh(); break;
    case M_ZIN:     zoom_in(); break;
    case M_ZOUT:    zoom_out(); break;
    case M_BACK:    view_back(); break;
    case M_FWD:     view_forward(); break;
    case M_HOME:    view_home(); break;
    case M_TOP:     open_list(LW_TOP); break;
    case M_TREE:    open_list(LW_TREE); break;
    }
}

static void __CDECL on_geom(WINDOW *win, short buff[8])
{
    GRECT w;
    long i;
    WindGet(win, WF_WORKXYWH, &w.g_x, &w.g_y, &w.g_w, &w.g_h);
    if (w.g_w != work.g_w || w.g_h != work.g_h) {
        if (buff[0] == WM_SIZED) {          /* clear now, layout when the user stops */
            work = w;
            ncells = 0;
            layout_pending = 1;
            resize_t = clock();
            mouse_busy(1);                  /* until the cushions are back */
            redraw_all();
        } else
            relayout_redraw();              /* fuller, iconify etc.: one step, do it now */
    } else if (w.g_x != work.g_x || w.g_y != work.g_y) {
        short dx = w.g_x - work.g_x;
        short dy = w.g_y - work.g_y;
        for (i = 0; i < ncells; i++) {
            cells[i].x += dx;
            cells[i].y += dy;
        }
        for (i = 0; i < nframes; i++) {
            frames[i].x += dx;
            frames[i].y += dy;
        }
        work = w;
    }
}

static void __CDECL on_destroy(WINDOW *win, short buff[8])
{
    remember_pos();                     /* still valid here (EV_TOP, before WinDom's own) */
    main_closed = 1;
    endprog = 1;
}

static void __CDECL on_apterm(WINDOW *win, short buff[8])
{
    if (mainwin) ApplWrite(_AESapid, WM_DESTROY, mainwin->handle, 0, 0, 0, 0);
    else endprog = 1;
}

/* Scan in time slices: read folders for up to SCAN_SLICE ticks (200 Hz) per event round
 * instead of one folder per round, so the AES round trip no longer dominates. Between
 * slices EvntWindom() runs, so Esc, menus and window moves stay responsive. The status
 * line is refreshed at most every INFO_EVERY ticks, since each update redraws the bar. */
#define SCAN_SLICE  10      /* 50 ms */
#define INFO_EVERY  50      /* 250 ms */

static void __CDECL on_timer(WINDOW *win, short buff[8])
{
    static clock_t last_info;
    clock_t t0, last, now;

    if (busy || !scanning) return;
    t0 = last = clock();
    do {
        scan_step();
        scan_steps++;
        now = clock();
        t_step += now - last;
        last = now;
    } while (scanning && (clock_t)(now - t0) < SCAN_SLICE);

    if (!scanning) { finish_scan(); return; }
    if ((clock_t)(t0 - last_info) >= INFO_EVERY) { last_info = t0; update_info(); }
}

static void __CDECL on_key(WINDOW *win, short buff[8])
{
    int k = evnt.keybd & 0xFF;
    if (mainwin && (mainwin->status & WS_ICONIFY) && !(scanning && k == 0x1B)) return;
    if (evnt.mkstate & K_CTRL) {                 /* menu shortcuts, by scan code */
        switch ((evnt.keybd >> 8) & 0xFF) {
        case 0x17: show_info(); return;                                   /* ^I */
        case 0x18: if (!scanning) choose_folder(); return;                /* ^O */
        case 0x12: settings(); return;                                    /* ^E */
        case 0x10: ApplWrite(_AESapid, WM_DESTROY, mainwin->handle, 0, 0, 0, 0); return;  /* ^Q */
        case 0x22: open_list(LW_TOP); return;                             /* ^G */
        case 0x21: search_window(); return;                               /* ^F */
        case 0x26: export_list(); return;                                 /* ^L */
        case 0x30: open_list(LW_TREE); return;                            /* ^B */
        case 0x2E: toggle_colors(); return;                               /* ^C */
        case 0x13: refresh(); return;                                     /* ^R */
        }
    }
    if (k == 0) {                                /* keys without ASCII: by scan code */
        switch ((evnt.keybd >> 8) & 0xFF) {
        case 0x61: if (evnt.mkstate & (K_LSHIFT | K_RSHIFT)) view_forward(); else view_back(); return;
        case 0x47: view_home(); return;                                  /* Clr/Home */
        case 0x48: move_sel(0, -1); return;                              /* cursor keys */
        case 0x50: move_sel(0, 1); return;
        case 0x4B: move_sel(-1, 0); return;
        case 0x4D: move_sel(1, 0); return;
        }
        return;
    }
    if (k >= 'a' && k <= 'z') k -= 32;
    switch (k) {
    case 'Q': case 0x11: ApplWrite(_AESapid, WM_DESTROY, mainwin->handle, 0, 0, 0, 0); break;
    case 'O': if (!scanning) choose_folder(); break;
    case 'R': refresh(); break;
    case 'C': toggle_colors(); break;
    case 'D': if (!scanning && root) show_scan_details(); break;
    case 'T': show_timing = !show_timing; t_draw_shown = t_draw; update_info(); break;
    case '+': set_min_px(+1); break;
    case '-': set_min_px(-1); break;
    case 'G': show_dirs = !show_dirs; relayout_redraw(); break;
    case 'A': toggle_age(); break;
    case 'N': search_goto(match_idx + 1); break;
    case 'F': if (!scanning && root) { short x, y, d; graf_mkstate(&x, &y, &d, &d); filter_menu(x, y); } break;
    case '\r': case '\n': zoom_in(); break;
    case 0x08: zoom_out(); break;
    case 0x1B: if (scanning) { scan_aborted = 1; finish_scan(); } break;
    case 'H': case '?': show_info(); break;
    default: break;
    }
}

static void __CDECL on_click(WINDOW *win, short buff[8])
{
    short mx = buff[3] ? buff[3] : evnt.mx;
    short my = buff[4] ? buff[4] : evnt.my;
    short mb = buff[5] ? buff[5] : evnt.mbut;
    long i;
    if (mainwin && (mainwin->status & WS_ICONIFY)) return;   /* double click restores (WinDom) */
    if (my >= work.g_y && my < work.g_y + MENU_H) {         /* own menu bar */
        int t;
        if (mb & 2) return;
        menu_place();
        t = objc_find(menutree, 2, 1, mx, my);
        if (t >= 3 && t <= 5 && !(menutree[t].ob_state & OS_DISABLED)) {
            int it = menu_loop(t);
            if (it >= 0) menu_exec(it);
        }
        return;
    }
    if (scanning) return;
    if (my >= work.g_y + MENU_H && my < work.g_y + MENU_H + BAR_H) {   /* path bar */
        Node *v = pathbar_hit(mx);
        if (v && (mb & 2)) dir_popup(v, mx, my);
        else if (v)        set_view(v, 1);
        return;
    }
    for (i = 0; i < ncells; i++) {
        const Cell *c = &cells[i];
        if (mx >= c->x && mx < c->x + c->w && my >= c->y && my < c->y + c->h) {
            if (mb & 2) {
                if (c->n->isdir) dir_popup(c->n, mx, my);
                else             file_popup(c->n, mx, my);
            } else {
                select_node(c->n);
                if (evnt.nb_click >= 2) {
                    if ((evnt.mkstate & (K_LSHIFT | K_RSHIFT)) && !c->n->isdir) av_open_file(c->n);
                    else zoom_in();
                }
            }
            return;
        }
    }
    if (mb & 2) {                                   /* frame of a folder: the innermost one */
        const Cell *best = NULL;
        for (i = 0; i < nframes; i++) {
            const Cell *f = &frames[i];
            if (mx >= f->x && mx < f->x + f->w && my >= f->y && my < f->y + f->h &&
                (!best || (long)f->w * f->h < (long)best->w * best->h))
                best = f;
        }
        if (best && best->n && best->n->isdir) dir_popup(best->n, mx, my);
    }
}

int main(int argc, char **argv)
{
    ApplInit();
    ApplSet(APS_FLAG, FLG_NOPAL, 1, 0, 0);          /* no palette swapping on (un)topping by WinDom */
    {
        short d;
        graf_handle(&cw, &ch, &d, &d);
    }

    if (Pgetpid() >= 0) {
        use_mint = 1;
        Pdomain(1);
    }

    mainwin = WindCreate(NAME | CLOSER | FULLER | MOVER | SIZER |
                         ((app.aes4 & AES4_SMALLER) ? SMALLER : 0),     /* iconifier: AES 4.1 */
                         app.x, app.y, app.w, app.h);
    if (!mainwin) {
        FormAlert(1, (char *)L("[3][Kein Fenster frei!][ OK ]", "[3][No free window!][ OK ]"));
        ApplExit();
        return 1;
    }
    mainwin->w_min = 200;
    mainwin->h_min = 120;
    vh = mainwin->graf->handle;
    setup_colors();
    {                                               /* DXMAP.INF in the start directory */
        char d[PATHLEN];
        d[0] = 0;
        Dgetpath(d, 0);
        snprintf(inf_path, sizeof inf_path, "%c:%s\\DXMAP.INF", 'A' + (int)Dgetdrv(), d);
        load_settings();
    }
    lang_en = lang_decide();                        /* setting, _AKP cookie or TOS header */
    build_menu(app.w);

    EvntAdd(mainwin, WM_REDRAW,    evnt_draw,  EV_BOT);
    EvntAttach(mainwin, WM_ICONDRAW, on_icondraw);
    WindSetStr(mainwin, WF_ICONTITLE, (char *)APPNAME);
    EvntAdd(mainwin, WM_MOVED,     on_geom,    EV_BOT);
    EvntAdd(mainwin, WM_SIZED,     on_geom,    EV_BOT);
    EvntAdd(mainwin, WM_REPOSED,   on_geom,    EV_BOT);
    EvntAdd(mainwin, WM_FULLED,    on_geom,    EV_BOT);
    EvntAdd(mainwin, WM_UNICONIFY, on_geom,    EV_BOT);
    EvntAdd(mainwin, WM_DESTROY,   on_destroy, EV_TOP);
    EvntAttach(mainwin, WM_XKEYBD,  on_key);
    EvntAttach(mainwin, WM_XBUTTON, on_click);
    EvntAttach(NULL, WM_XTIMER, on_timer);
    EvntAttach(NULL, AP_TERM,   on_apterm);
    EvntAttach(NULL, VA_START,  on_vastart);
    EvntAttach(NULL, AP_DRAGDROP, on_dragdrop);
    EvntAttach(mainwin, AP_DRAGDROP, on_dragdrop);

    menu_check(M_COLOR, cushions_on);
    menu_check(M_AGE, age_mode);
    menu_check(M_FREE, show_free);
    today_days = (u32)dos_days((u32)(Tgetdate() & 0xFFFF));

    update_title();
    update_info();
    {
        short ww = (short)(app.w * 2 / 3), wh = (short)(app.h * 2 / 3);
        short wx = app.x + (app.w - ww) / 2, wy = app.y + (app.h - wh) / 2;
        if (win_pos[2] >= 200 && win_pos[3] >= 120 && win_pos[0] >= app.x && win_pos[1] >= app.y &&
            win_pos[0] + win_pos[2] <= app.x + app.w && win_pos[1] + win_pos[3] <= app.y + app.h) {
            wx = win_pos[0]; wy = win_pos[1]; ww = win_pos[2]; wh = win_pos[3];   /* from DXMAP.INF */
        }
        WindOpen(mainwin, wx, wy, ww, wh);
    }
    relayout();

    av_init();
    if (argc > 1 && argv[1][0]) open_path(argv[1]);
    else                        want_open = 1;

    while (!endprog) {
        int pending = show_timing && !scanning && t_draw != t_draw_shown;
        int flags = MU_MESAG | MU_KEYBD | MU_BUTTON |
                    ((scanning || pending || layout_pending) ? MU_TIMER : 0);
        evnt.bclick = 258; evnt.bmask = 3; evnt.bstate = 0;
        evnt.timer = scanning ? 0 : 100;          /* pending display/layout: wake up in 100 ms */
        EvntWindom(flags);
        if (layout_pending && (clock_t)(clock() - resize_t) >= RESIZE_DELAY) {
            relayout_redraw();
            update_info();
        }
        if (show_timing && !scanning && t_draw != t_draw_shown) {   /* redraw done: show its time */
            static clock_t last;                  /* at most every 250 ms */
            clock_t now = clock();
            if ((clock_t)(now - last) >= 50) {
                last = now;
                t_draw_shown = t_draw;
                update_info();
            }
        }
        if (want_open && !endprog) { want_open = 0; choose_folder(); }
    }

    if (av_ok) AvExit();
    save_win_pos();                                  /* only if DXMAP.INF exists */
    pool_free_all();
    free(cells);
    free(frames);
    ApplExit();
    return 0;
}