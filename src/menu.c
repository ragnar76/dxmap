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
/* menu.c - own menu bar inside the window: building, drawing, tracking */
#include "dxmap.h"

OBJECT menutree[M_NOBJ];

static void obj(int i, int next, int head, int tail, int type, int flags, int state, long spec, const char *str, int x, int y, int w, int h);
static void mitem(char *dst, const char *label, const char *key, int width);
static int menu_box_of(int title);
static void menu_obj_rect(int ob, int margin, GRECT *g);
static void menu_draw(int start, int depth, const GRECT *g);
static int menu_is_item(int box, int ob);
static void menu_open(int title);
static void menu_close(int title);

void menu_check(int item, int on)
{
    if (on) menutree[item].ob_state |= OS_CHECKED;
    else    menutree[item].ob_state &= ~OS_CHECKED;
}

/* ---------------------------------------------------------------------------------
 * Own menu bar. WinDom's window menu (frm_menu) redraws the whole drop-down box twice
 * whenever the mouse moves to another entry - with 16 entries and TOS 4's VDI that
 * flickers badly - and restores the background with vro_cpyfm, which left stripes under
 * XaAES/ARAnyM. So DxMap draws the bar itself at the top of the work area, tracks the
 * mouse itself, redraws only the two entries that change, and gets the background back
 * through normal redraws (own window directly, others via form_dial(FMD_FINISH)).
 * ------------------------------------------------------------------------------- */
void menu_place(void)
{
    menutree[0].ob_x = work.g_x; menutree[0].ob_y = work.g_y;
    menutree[0].ob_width = work.g_w; menutree[1].ob_width = work.g_w;
}

void draw_menubar(const short *clip)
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

void build_menu(int scrw)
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
        { "Gr" OE "\236te Dateien", "^G" }, { "Baumansicht", "^B" }, { "Legende", "L" },
        { "Doppelte Dateien...", "^D" } };
    static const char *vl_en[NV][2] = {
        { "Colour mode", "^C" }, { "Colour by age", "A" },
        { "Show free space", "" }, { "Filter...", "F" }, { "Colours...", "" },
        { NULL, NULL },
        { "Refresh", "^R" },
        { NULL, NULL },
        { "Zoom in", "Return" }, { "One level up", "Backspace" },
        { "Back", "Undo" }, { "Forward", "Shift+Undo" }, { "Top level", "Home" },
        { NULL, NULL },
        { "Largest files", "^G" }, { "Tree view", "^B" }, { "Legend", "L" },
        { "Duplicate files...", "^D" } };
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
int menu_loop(int title)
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

void menu_exec(int item)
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
    case M_LEGEND:  legend_toggle(); break;
    case M_DUPES:   dup_find(); break;
    }
}
