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
/* main.c - start, event loop, keyboard and mouse, window geometry */
#include "dxmap.h"

long _stksize = 32768L;

WINDOW *mainwin;
short vh, cw, ch;
Node *root, *view_root, *sel, *todo;
Node *hover;
Node *hist_back[HIST], *hist_fwd[HIST];
int   nback, nfwd;

char excl_str[40] = "U:\\PROC;U:\\KERN;U:\\DEV";
int  nexcl = -1;                 /* -1 = not parsed yet */
short win_pos[4];                /* main window x, y, w, h from DXMAP.INF (0 = none) */
int   main_closed;
int   keep_msg;                  /* finish_scan: keep status_msg of a folder operation */
Node *rescan_next;               /* second folder to re-read after the current one */
int   scanning, endprog, oom, cells_full, want_open;
u32   n_files, n_dirs, scan_steps;
clock_t scan_t0, scan_ticks;             /* scan start / duration, 200 Hz ticks */
int   scan_aborted;

int     show_timing;
clock_t t_sort, t_layout, t_draw, t_draw_shown;

int     probing, probed;

/* Debounced resizing: with live resizing the AES sends WM_SIZED for every step while the
 * user drags. Layout + full redraw take about a second with ~60000 cells, so the window
 * would lag behind. Instead the window is cleared and the layout runs once no further
 * WM_SIZED came for RESIZE_DELAY ticks. */
#define RESIZE_DELAY  60    /* 300 ms */
int     layout_pending;
static clock_t resize_t;
clock_t t_step, t_node, t_hue;
short scan_mask = 0x17;
int   show_hidden = 1;

Cell *cells;
long  ncells, capcells;

Cell *frames;
long  nframes, capframes;
GRECT work;

short planes;
int   cushion_ok, cushions_on, show_dirs = 1;

const int min_steps[8] = { 1, 2, 3, 4, 6, 8, 12, 16 };
int   min_px = 2;
int   cat_color[NNAMED] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
int   age_mode, show_free = 0, filter_cat = -1;
Node *free_node;
u32   today_days;

char  title[PATHLEN + 96], scan_root[PATHLEN], status_msg[PATHLEN];
int   busy, use_mint;

const char *cat_name_de[NCAT] = {
    "Ohne Endung", "Programme", "Archive/Disk-Images", "Konfiguration", "Bilder",
    "Musik/Klang", "Video/Animation", "Texte/Dokumente", "Quelltexte",
    "System/Treiber/Fonts", "Daten", "Tempor" "\204" "r/Backup", "Unbekannte Endung" };
const char *cat_name_en[NCAT] = {
    "No extension", "Programs", "Archives/disk images", "Configuration", "Pictures",
    "Music/sound", "Video/animation", "Texts/documents", "Source code",
    "System/drivers/fonts", "Data", "Temporary/backup", "Unknown extension" };
const char *col_name_de[NNAMED] = {
    "Grau", "Rot", "Orange", "Gelb", "Gelbgr" "\201" "n", "Gr" "\201" "n", "T" "\201" "rkis",
    "Cyan", "Himmelblau", "Blau", "Violett", "Magenta" };
const char *col_name_en[NNAMED] = {
    "Grey", "Red", "Orange", "Yellow", "Yellow-green", "Green", "Turquoise",
    "Cyan", "Sky blue", "Blue", "Violet", "Magenta" };

/* Scan in time slices: read folders for up to SCAN_SLICE ticks (200 Hz) per event round
 * instead of one folder per round, so the AES round trip no longer dominates. Between
 * slices EvntWindom() runs, so Esc, menus and window moves stay responsive. The status
 * line is refreshed at most every INFO_EVERY ticks, since each update redraws the bar. */
#define SCAN_SLICE  10      /* 50 ms */
#define INFO_EVERY  50      /* 250 ms */

static void __CDECL on_geom(WINDOW *win, short buff[8]);
static void __CDECL on_destroy(WINDOW *win, short buff[8]);
static void __CDECL on_apterm(WINDOW *win, short buff[8]);
static void __CDECL on_timer(WINDOW *win, short buff[8]);
static void __CDECL on_click(WINDOW *win, short buff[8]);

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

void __CDECL on_key(WINDOW *win, short buff[8])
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
        case 0x20: dup_find(); return;                                    /* ^D */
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
    case 'L': legend_toggle(); break;
    case 'N': search_goto(match_idx + 1); break;
    case 'F': if (!scanning && root) { short x, y, d; graf_mkstate(&x, &y, &d, &d); filter_menu(x, y); } break;
    case '\r': case '\n': zoom_in(); break;
    case 0x08: zoom_out(); break;
    case 0x1B: if (scanning) { scan_aborted = 1; finish_scan(); } break;
    case 'H': case '?': show_info(); break;
    default: break;
    }
}

/* ---- entry under the mouse for the status bar ---------------------------------------
 * GEM has no plain "mouse moved" event, so the loop waits for MU_M1 = the mouse leaving a
 * rectangle: the cell under the mouse (one event when it moves to the next cell), the
 * map area from outside (enter), or else the pixel under the mouse. Finding the cell is
 * a run through all cells, so it happens at most every 40 ms. */
static long    hover_cell = -1;          /* index of hover in cells[] */
static int     hover_pending;            /* moved on, check again when the timer fires */
static clock_t hover_t;
static short   hover_mx, hover_my;       /* mouse position of the last check */

void hover_reset(void)
{
    hover = NULL;
    hover_cell = -1;
    hover_pending = 0;
}

static void map_rect(GRECT *g)
{
    g->g_x = work.g_x;
    g->g_y = work.g_y + MENU_H + BAR_H;
    g->g_w = work.g_w;
    g->g_h = work.g_h - MENU_H - BAR_H - STATUS_H;
}

static int in_rect(short x, short y, short w, short h, short mx, short my)
{
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static void hover_check(void)
{
    short mb, ks;
    Node *n = NULL;
    long i;

    hover_pending = 0;
    hover_t = clock();
    graf_mkstate(&hover_mx, &hover_my, &mb, &ks);
    if (!scanning && !busy && !layout_pending && mainwin && !(mainwin->status & WS_ICONIFY) &&
        wind_find(hover_mx, hover_my) == mainwin->handle) {
        const Cell *c = (hover_cell >= 0 && hover_cell < ncells) ? &cells[hover_cell] : NULL;
        if (c && in_rect(c->x, c->y, c->w, c->h, hover_mx, hover_my)) n = c->n;
        else {
            hover_cell = -1;
            for (i = 0; i < ncells; i++) {
                c = &cells[i];
                if (in_rect(c->x, c->y, c->w, c->h, hover_mx, hover_my)) { hover_cell = i; n = c->n; break; }
            }
        }
    } else
        hover_cell = -1;
    if (n != hover) {
        hover = n;
        update_info();
    }
}

static void __CDECL on_motion(WINDOW *win, short buff[8])
{
    if ((clock_t)(clock() - hover_t) >= 8) hover_check();
    else hover_pending = 1;
}

/* sets the M1 rectangle for the next event; 0 = no mouse tracking now */
static int hover_m1(void)
{
    GRECT m;
    if (hover_pending || scanning || !ncells || !mainwin || (mainwin->status & WS_ICONIFY)) return 0;
    map_rect(&m);
    evnt.m1_flag = 1;                                    /* leave ... */
    if (hover_cell >= 0 && hover_cell < ncells) {        /* ... the cell under the mouse */
        const Cell *c = &cells[hover_cell];
        evnt.m1_x = c->x; evnt.m1_y = c->y; evnt.m1_w = c->w; evnt.m1_h = c->h;
    } else if (!in_rect(m.g_x, m.g_y, m.g_w, m.g_h, hover_mx, hover_my)) {
        evnt.m1_flag = 0;                                /* enter the map area */
        evnt.m1_x = m.g_x; evnt.m1_y = m.g_y; evnt.m1_w = m.g_w; evnt.m1_h = m.g_h;
    } else {                                             /* ... the pixel (gap, covered) */
        evnt.m1_x = hover_mx; evnt.m1_y = hover_my; evnt.m1_w = evnt.m1_h = 1;
    }
    return 1;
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
    EvntAttach(mainwin, WM_XM1, on_motion);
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
    legend_restore();                                /* open again if it was open last time */

    av_init();
    if (argc > 1 && argv[1][0]) open_path(argv[1]);
    else                        want_open = 1;

    while (!endprog) {
        int pending = show_timing && !scanning && t_draw != t_draw_shown;
        int flags = MU_MESAG | MU_KEYBD | MU_BUTTON |
                    ((scanning || pending || layout_pending || hover_pending) ? MU_TIMER : 0);
        if (hover_m1()) flags |= MU_M1;
        evnt.bclick = 258; evnt.bmask = 3; evnt.bstate = 0;
        evnt.timer = scanning ? 0 : hover_pending ? 40 : 100;   /* pending display/layout */
        EvntWindom(flags);
        if (hover_pending && (clock_t)(clock() - hover_t) >= 8) hover_check();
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
