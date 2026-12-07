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
/* dxmap.h - types, macros, shared variables and functions of all modules */
#ifndef DXMAP_H
#define DXMAP_H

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

#define AE  "\204"
#define OE  "\224"
#define UE  "\201"
#define OEC "\231"

#define APPNAME     "DxMap"
/* user interface language: lang_cfg 0 = automatic (_AKP cookie), 1 = German, 2 = English;
 * lang_en is decided once at start (menus and windows are built from it) */
extern int lang_cfg, lang_en;
#define L(de, en)   (lang_en ? (en) : (de))
#define APPVERSION  "0.5.0"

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
extern WINDOW *mainwin;
extern short vh, cw, ch;
extern Node *root, *view_root, *sel, *todo;
extern Node *hover;                     /* entry under the mouse (status bar), or NULL */

/* view history (Undo / Shift+Undo) */
#define HIST 32
extern Node *hist_back[HIST], *hist_fwd[HIST];
extern int nback, nfwd;
/* exclusion list (settings): folder names or full paths, separated by ';' */
extern char excl_str[40];
extern int nexcl;
extern short win_pos[4];
extern int main_closed;
extern int keep_msg;
extern Node *rescan_next;
extern int scanning, endprog, oom, cells_full, want_open;
extern u32 n_files, n_dirs, scan_steps;
extern clock_t scan_t0, scan_ticks;
extern int scan_aborted;
/* Measuring (key T): where does the time go? All values in 200 Hz ticks (5 ms).
 * t_draw sums every redraw since the last layout, i.e. the full redraw after a
 * layout plus any small ones (selection) that follow. */
extern int show_timing;
extern clock_t t_sort, t_layout, t_draw, t_draw_shown;
/* Scan breakdown (key D). t_step = time inside scan_step() (OS calls + our per-entry
 * work), measured per folder for free in on_timer. t_node/t_hue = new_node() and the
 * extension lookup inside it, measured per entry only if T was on when the scan
 * started (probing), because the clock() calls themselves cost time. */
extern int probing, probed;
extern int layout_pending;
extern clock_t t_step, t_node, t_hue;
extern short scan_mask;
extern int show_hidden;
extern Cell *cells;
extern long ncells, capcells;
/* rectangles of the folders that were split up in the layout (not the lumped ones):
 * used to outline the folder of the selected file */
extern Cell *frames;
extern long nframes, capframes;
extern GRECT work;
extern short planes;
extern int cushion_ok, cushions_on, show_dirs;
/* Minimum size (settings, keys + and -): areas with a side shorter than min_px pixels
 * are not split any further. A folder that small becomes one grey cell, and the rest of
 * a folder whose remaining strip got that thin is lumped into one cell. Those areas were
 * only pixel crumbs anyway, but the layout used to compute every single file in them.
 * 1 = no limit (every file its own cell). */
extern const int min_steps[8];
#define NMIN  ((int)(sizeof min_steps / sizeof min_steps[0]))
extern int min_px;
/* Colour numbers: 0..11 named colours (file types can be mapped to any of them),
 * 12..19 age steps (new .. old, unknown). */
#define NNAMED   12
#define NAGE     8
#define NCOL     (NNAMED + NAGE)

/* file type categories = hue values from the extension table, 12 = unknown extension */
#define NCAT     13
extern int cat_color[NNAMED];
extern int age_mode, show_free, filter_cat;
extern Node *free_node;
extern u32 today_days;
extern char title[PATHLEN + 96], scan_root[PATHLEN], status_msg[PATHLEN];
extern int busy, use_mint;
#define BAR_H  (ch + 6)                 /* path bar under the menu */
#define STATUS_H (2 * ch + 8)           /* status bar at the bottom: two lines */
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
#define M_LEGEND   VM(16)
#define M_DUPES    VM(17)
#define NV         18
#define M_NOBJ     VM(NV)
extern const char *cat_name_de[NCAT];
extern const char *cat_name_en[NCAT];
extern const char *col_name_de[NNAMED];
extern const char *col_name_en[NNAMED];
#define cat_name  (lang_en ? cat_name_en : cat_name_de)
#define col_name  (lang_en ? col_name_en : col_name_de)
extern _DTA scan_dta;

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
extern int use_dx;
/* nearest of the 16 standard VDI colours for every colour number */
extern const short flatpen[NCOL];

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
extern ListWin lwin[2];
extern long nmatch, capmatch, match_idx;
extern WINDOW *findwin;
extern char inf_path[PATHLEN];

#define COPY_ABORT  (-1000L)
#define VA_START       0x4711
extern int av_ok;
#define AV_CAN_OPEN   av_can(0, 5)
#define AV_CAN_XWIND  av_can(0, 11)
#define AV_CAN_DEL    av_can(1, 1)
extern OBJECT menutree[M_NOBJ];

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
extern TextWin tw_info, tw_det;

/* ---- functions ---- */

/* dup.c */
extern long tree_gen;                   /* counts removals from the tree (re-read, delete) */
void dup_find(void);
void dup_refresh(void);

/* legend.c */
extern int   legend_on;
extern short legend_pos[2];
void legend_refresh(void);
void legend_remember(void);
void legend_toggle(void);
void legend_restore(void);

/* main.c */
void hover_reset(void);
void __CDECL on_key(WINDOW *win, short buff[8]);

/* scan.c */
void pool_free_all(void);
Node *new_node(Node *parent, const char *name, int isdir, u64 size);
Node *msort(Node *l);
int is_dots(const char *nm);
int dir_next(long h, const char *base, char *buf, size_t bufsz, XA *xa);
void parse_excl(void);
void scan_step(void);
void count_tree(const Node *n, u32 *f, u32 *d);
void start_scan(const char *p);
void finish_scan(void);
void choose_folder(void);
void rescan_dir(Node *d);
void refresh(void);

/* layout.c */
const Cell *find_frame(const Node *n);
void relayout(void);

/* draw.c */
void redraw_all(void);
void mouse_busy(int on);
void relayout_redraw(void);
Node *pathbar_hit(short mx);
void post_full_redraw(void);
void redraw_node(const Node *n);
void setup_colors(void);
int cat_of(const Node *n);
int age_step(const Node *n);
void draw_color_box(const Cell *c, int col);
long dos_days(u32 date);
void redraw_outline(const Node *dir);
void __CDECL on_icondraw(WINDOW *win, short buff[8]);
void __CDECL evnt_draw(WINDOW *win, short buff[8]);
void update_title(void);
void update_info(void);

/* menu.c */
void menu_check(int item, int on);
void menu_place(void);
void draw_menubar(const short *clip);
void build_menu(int scrw);
int menu_loop(int title);
void menu_exec(int item);

/* view.c */
void select_node(Node *n);
int is_under(const Node *n, const Node *a);
void set_view(Node *v, int record);
void view_back(void);
void view_forward(void);
void view_home(void);
void zoom_in(void);
void zoom_out(void);
void move_sel(int dx, int dy);
void free_add(void);
void toggle_free(void);
void toggle_age(void);
void filter_menu(short x, short y);
void set_filter(int cat);
void search_clear(void);
void search_goto(long i);
void search_window(void);
void toggle_colors(void);
void set_min_px(int step);

/* lists.c */
void lw_redraw(ListWin *l);
void lists_refresh(void);
void lists_follow_sel(void);
void lw_set_title(int kind);
void open_list(int kind);
void export_list(void);

/* settings.c */
int lang_decide(void);
void colors_window(void);
void load_settings(void);
void save_win_pos(void);
void remember_pos(void);
void settings(void);

/* fileops.c */
void size_adjust(Node *d, u64 delta, int add);
void node_remove(Node *n);
void finish_op(void);
void file_popup(Node *n, short mx, short my);
int same_file(const char *a, const char *b);
void dir_popup(Node *n, short mx, short my);

/* desktop.c */
void av_init(void);
int av_can(int word, int bit);
int av_open_file(const Node *n);
int av_show(const Node *n);
void av_delete(Node *n);
void open_path(const char *p);
void __CDECL on_vastart(WINDOW *win, short buff[8]);
void __CDECL on_dragdrop(WINDOW *win, short buff[8]);

/* textwin.c */
void show_info(void);
void show_scan_details(void);

/* util.c */
void fmt_size(u64 s, char *buf);
int build_path(const Node *n, char *buf, int max);
void fmt_ticks(clock_t t, char *buf);
void u64_dec(u64 v, char *buf);
int ci_char(int c);
int ci_eq(const char *a, const char *b);
int ci_prefix(const char *s, const char *pre);
void safe_text(char *dst, const char *src, int max);
void err_alert(const char *what, const char *name, long code);
int file_exists(const char *path);
int esc_pressed(void);
int is_dir(const char *path);
void strip_slash(char *p);

#endif
