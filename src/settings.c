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
/* settings.c - language, settings window, colour window, DXMAP.INF */
#include "dxmap.h"

int lang_cfg, lang_en;

/* ---- colour window: one colour per file type --------------------------------------- */
enum { C_ROOT, C_TITLE, C_ROW0, C_STD = C_ROW0 + 3 * NNAMED, C_SAVE, C_CANCEL, C_OK, C_NOBJ };
static OBJECT  coltree[C_NOBJ];
static WINDOW *colwin;
static int     t_col[NNAMED];
static char    col_txt[NNAMED][24];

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
static TEDINFO excl_ted;                              /* editable exclusion list */
static char    t_excl[37], excl_tmpl[37], excl_valid[37];
char    inf_path[PATHLEN];

/* G_BOXCHAR: char, 1 pixel frame, colour word 0x1170 = frame 1, text 1, fill pattern 7
 * (solid) in colour 0 (white). Must be opaque: the box alone is redrawn when toggled,
 * and with a hollow fill a ' ' drawn over an 'X' left the X standing. */
#define CB_SPEC(on)  ((((long)((on) ? 'X' : ' ')) << 24) | 0x00011170L)

static long tos_country(void);
static void col_to_tree(void);
static void col_redraw(WINDOW *win);
static void __CDECL col_popup(WINDOW *win, int index, int mode, void *data);
static void __CDECL col_button(WINDOW *win, int index, int mode, void *data);
static void __CDECL colwin_destroy(WINDOW *win, short buff[8]);
static const char *lang_name(int k);
static void sobj(int i, int next, int head, int tail, int type, int flags, int state, long spec, const char *str, int x, int y, int w, int h);
static void set_pop_txt(int px);
static void build_settings(void);
static void settings_to_tree(void);
static int apply_settings(void);
static int save_settings(void);
static void close_settings(WINDOW *win);
static void __CDECL set_toggle(WINDOW *win, int index, int mode, void *data);
static void __CDECL set_popup(WINDOW *win, int index, int mode, void *data);
static void __CDECL set_lang_popup(WINDOW *win, int index, int mode, void *data);
static void __CDECL set_button(WINDOW *win, int index, int mode, void *data);
static void __CDECL setwin_destroy(WINDOW *win, short buff[8]);
static void lang_switch(void);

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
int lang_decide(void)
{
    long akp, c;
    if (lang_cfg == 1) return 0;
    if (lang_cfg == 2) return 1;
    if (Getcookie(0x5F414B50L /* _AKP */, &akp) == C_FOUND) c = (akp >> 8) & 0xFF;
    else c = Supexec(tos_country);
    return !(c == 1 || c == 8);
}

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
    legend_refresh();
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

void colors_window(void)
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
static const char *lang_name(int k)
{
    return k == 1 ? "Deutsch" : k == 2 ? "English" : L("Automatisch", "Automatic");
}

static void sobj(int i, int next, int head, int tail, int type, int flags, int state,
                 long spec, const char *str, int x, int y, int w, int h)
{
    OBJECT *o = &settree[i];
    o->ob_next = next; o->ob_head = head; o->ob_tail = tail;
    o->ob_type = type; o->ob_flags = flags; o->ob_state = state;
    if (str) o->ob_spec.free_string = (char *)str; else o->ob_spec.index = spec;
    o->ob_x = x; o->ob_y = y; o->ob_width = w; o->ob_height = h;
}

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
    if (recolor) legend_refresh();
    newlang = lang_decide();
    if (newlang != lang_en) { lang_en = newlang; lang_switch(); return 1; }
    return 0;
}

/* DXMAP.INF: plain "key=value" lines, next to the program (start directory) */
void load_settings(void)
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
        if (!strncmp(line, "legend=", 7)) {
            int on, x, y;
            if (sscanf(line + 7, "%d,%d,%d", &on, &x, &y) == 3) {
                legend_on = on != 0; legend_pos[0] = x; legend_pos[1] = y;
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
void save_win_pos(void)
{
    static char lines[40][80];
    char l[80];
    int n = 0, i;
    FILE *f = fopen(inf_path, "r");
    if (!f || win_pos[2] <= 0) { if (f) fclose(f); return; }
    while (n < 39 && fgets(l, sizeof l, f))
        if (strncmp(l, "win=", 4) && strncmp(l, "legend=", 7)) strcpy(lines[n++], l);
    fclose(f);
    f = fopen(inf_path, "w");
    if (!f) return;
    for (i = 0; i < n; i++) fputs(lines[i], f);
    fprintf(f, "win=%d,%d,%d,%d\n", win_pos[0], win_pos[1], win_pos[2], win_pos[3]);
    legend_remember();
    fprintf(f, "legend=%d,%d,%d\n", legend_on, legend_pos[0], legend_pos[1]);
    fclose(f);
}

void remember_pos(void)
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
    legend_remember();
    fprintf(f, "legend=%d,%d,%d\n", legend_on, legend_pos[0], legend_pos[1]);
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

void settings(void)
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
    menu_check(M_LEGEND, legend_on);
    legend_refresh();
    dup_refresh();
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
