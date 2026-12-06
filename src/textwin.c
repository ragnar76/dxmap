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
/* textwin.c - text windows (info, scan details) */
#include "dxmap.h"

TextWin tw_info, tw_det;

static void __CDECL tw_destroy(WINDOW *win, short buff[8]);
static void __CDECL tw_ok(WINDOW *win, int index, int mode, void *data);
static void text_window(TextWin *t, int n);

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

void show_info(void)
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

void show_scan_details(void)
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
