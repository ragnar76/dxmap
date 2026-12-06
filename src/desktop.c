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
/* desktop.c - desktop integration: AV protocol, VA_START, drag & drop */
#include "dxmap.h"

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
#define AV_STARTPROG   0x4722
#define AV_EXIT        0x4736
#define AV_STARTED     0x4738
#define AV_XWIND       0x4740
#define AV_DELFILE     0x4757
#define VA_FILEDELETED 0x4758

static char *av_mem;                     /* 2 * PATHLEN of global memory */
int   av_ok;

/* AP_DRAGDROP receiver: answer with "ARGS" as the wanted type, read the file names */
#define DD_OK   0
#define DD_NAK  1
#define DD_EXT  2

static void first_arg(const char *src, char *dst, int max);

void av_init(void)
{
    long m = Mxalloc(2L * PATHLEN, MX_GLOBAL | 3);
    if (m <= 0) m = (long)Malloc(2L * PATHLEN);
    av_mem = m > 0 ? (char *)m : NULL;
    av_ok = av_mem && AvInit("DXMAP   ", 0x0002 /* VA_START understood */, 1000L) >= 0;
}

int av_can(int word, int bit)
{
    INT16 *st;
    if (!av_ok || !(st = AvStatus())) return 0;
    return (st[word] >> bit) & 1;
}

int av_open_file(const Node *n)
{
    if (!AV_CAN_OPEN || !build_path(n, av_mem, PATHLEN)) return 0;
    ApplWrite(app.avid, AV_STARTPROG, ADR(av_mem), 0, 0, 0);
    return 1;
}

/* open a desktop window on the folder; for a file the wildcard selects it */
int av_show(const Node *n)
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

void av_delete(Node *n)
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
void open_path(const char *p)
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

void __CDECL on_vastart(WINDOW *win, short buff[8])
{
    char *cmd = *(char **)&buff[3];
    char arg[PATHLEN];
    if (cmd) {
        first_arg(cmd, arg, sizeof arg);
        if (arg[0]) open_path(arg);
    }
    ApplWrite(buff[1], AV_STARTED, buff[3], buff[4], 0, 0, 0);
}

void __CDECL on_dragdrop(WINDOW *win, short buff[8])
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
