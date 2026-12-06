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
/* util.c - small helpers: sizes, paths, names, alerts */
#include "dxmap.h"

static int append_path(const Node *n, char *buf, int max, int *len);

void fmt_size(u64 s, char *buf)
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
int build_path(const Node *n, char *buf, int max)
{
    int len = 0;
    buf[0] = 0;
    if (!n || max <= 0) return 0;
    return append_path(n, buf, max, &len);
}

void fmt_ticks(clock_t t, char *buf)       /* 200 Hz ticks -> "12.35" seconds */
{
    sprintf(buf, "%lu.%02lu", (unsigned long)(t / 200), (unsigned long)(t % 200 / 2));
}

/* ---- export the current view as a list ------------------------------------------- */
void u64_dec(u64 v, char *buf)
{
    char t[24];
    int i = 0, j = 0;
    do { t[i++] = (char)('0' + (int)(v % 10)); v /= 10; } while (v);
    while (i) buf[j++] = t[--i];
    buf[j] = 0;
}

int ci_char(int c)
{
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c == '/') c = '\\';
    return c;
}

int ci_eq(const char *a, const char *b)
{
    while (*a && *b && ci_char((unsigned char)*a) == ci_char((unsigned char)*b)) { a++; b++; }
    return *a == 0 && *b == 0;
}

int ci_prefix(const char *s, const char *pre)
{
    while (*pre && *s && ci_char((unsigned char)*s) == ci_char((unsigned char)*pre)) { s++; pre++; }
    return *pre == 0;
}

void safe_text(char *dst, const char *src, int max)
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

void err_alert(const char *what, const char *name, long code)
{
    char n[48], b[300];
    safe_text(n, name, 36);
    sprintf(b, L("[3][%s|%s|Fehler %ld][ OK ]", "[3][%s|%s|Error %ld][ OK ]"), what, n, code);
    FormAlert(1, b);
}

int file_exists(const char *path)
{
    long h = Fopen(path, 0);
    if (h >= 0) { Fclose((short)h); return 1; }
    return 0;
}

/* Esc pressed? Polls the AES keyboard without waiting (other keys are dropped) */
int esc_pressed(void)
{
    short msg[8], d, key = 0;
    int ev = evnt_multi(MU_KEYBD | MU_TIMER, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        msg, 0L, &d, &d, &d, &d, &key, &d);
    return (ev & MU_KEYBD) && (key & 0xFF) == 0x1B;
}

int is_dir(const char *path)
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

void strip_slash(char *p)
{
    size_t len = strlen(p);
    while (len > 3 && (p[len - 1] == '\\' || p[len - 1] == '/')) p[--len] = 0;
}
