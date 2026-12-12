/* util.c -- growable buffers and small helpers.  Copyright (C) 2026 David Walther.  GPL-3.0-or-later. */
#define _POSIX_C_SOURCE 200809L
#include "winmore.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void die_oom(void) { fputs("winmore: out of memory\n", stderr); exit(70); }

void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) die_oom(); return p; }
void *xrealloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) die_oom(); return p; }
char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }
char *xstrndup(const char *s, size_t n) { char *p = xmalloc(n + 1); memcpy(p, s, n); p[n] = 0; return p; }

void sb_init(sb_t *b) { b->s = xmalloc(64); b->s[0] = 0; b->len = 0; b->cap = 64; }
void sb_free(sb_t *b) { free(b->s); b->s = NULL; b->len = b->cap = 0; }
static void sb_need(sb_t *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra + 1) cap *= 2;
    b->s = xrealloc(b->s, cap); b->cap = cap;
}
void sb_put(sb_t *b, const char *s, size_t n) { sb_need(b, n); memcpy(b->s + b->len, s, n); b->len += n; b->s[b->len] = 0; }
void sb_puts(sb_t *b, const char *s) { sb_put(b, s, strlen(s)); }
void sb_putc(sb_t *b, char c) { sb_put(b, &c, 1); }
void sb_printf(sb_t *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt); va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap); va_end(ap);
    if (n < 0) { va_end(ap2); return; }
    sb_need(b, (size_t)n);
    vsnprintf(b->s + b->len, (size_t)n + 1, fmt, ap2); va_end(ap2);
    b->len += (size_t)n;
}
char *sb_detach(sb_t *b, size_t *len) { char *p = b->s; if (len) *len = b->len; b->s = NULL; b->len = b->cap = 0; return p; }

/* Copy n bytes, replacing every invalid UTF-8 sequence (and NUL) with U+FFFD. */
void sb_put_utf8_clean(sb_t *b, const char *s, size_t n) {
    static const char repl[] = "\xEF\xBF\xBD";
    const unsigned char *p = (const unsigned char *)s;
    size_t i = 0;
    while (i < n) {
        unsigned char c = p[i];
        size_t need, k;
        unsigned cp, min;
        if (c == 0) { sb_put(b, repl, 3); i++; continue; }
        if (c < 0x80) { sb_putc(b, (char)c); i++; continue; }
        if ((c & 0xE0) == 0xC0) { need = 1; cp = c & 0x1Fu; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { need = 2; cp = c & 0x0Fu; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { need = 3; cp = c & 0x07u; min = 0x10000; }
        else { sb_put(b, repl, 3); i++; continue; }
        if (n - i < need + 1) { sb_put(b, repl, 3); i++; continue; }          /* truncated sequence */
        for (k = 1; k <= need; k++) {
            if ((p[i + k] & 0xC0) != 0x80) break;
            cp = (cp << 6) | (p[i + k] & 0x3Fu);
        }
        if (k <= need || cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { sb_put(b, repl, 3); i++; continue; }
        sb_put(b, s + i, need + 1);
        i += need + 1;
    }
}

double now_monotonic(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void winmore_data_dir(char *buf, size_t n) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) snprintf(buf, n, "%s/winmore", xdg); else snprintf(buf, n, "%s/.local/share/winmore", home ? home : "/tmp");
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", buf);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    /* The program was called winless until 2026-12-11: its data (notes, history, forms) moves to the new name, once, and is never lost. */
    struct stat st; char old[1100]; snprintf(old, sizeof old, "%.*s/winless", (int)(strrchr(buf, '/') - buf), buf);
    if (stat(old, &st) == 0) {
        static const char *const item[][2] = { { "winless.db", "winmore.db" }, { "winless.db-wal", "winmore.db-wal" }, { "winless.db-shm", "winmore.db-shm" },
                                               { "history", "history" }, { "forms.jsonl", "forms.jsonl" }, { "sources", "sources" } };
        mkdir(buf, 0755);
        for (size_t k = 0; k < sizeof item / sizeof *item; k++) {          /* only what the new directory does not have yet; nothing is overwritten */
            char o2[1300], n2[1300]; snprintf(o2, sizeof o2, "%s/%s", old, item[k][0]); snprintf(n2, sizeof n2, "%s/%s", buf, item[k][1]);
            if (stat(o2, &st) == 0 && (stat(n2, &st) != 0 || (S_ISREG(st.st_mode) && st.st_size == 0))) (void)rename(o2, n2);
        }
    }
    mkdir(buf, 0755);
}

void winmore_cache_dir(char *buf, size_t n) {
    const char *home = getenv("HOME"), *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && *xdg) snprintf(buf, n, "%s/winmore", xdg); else snprintf(buf, n, "%s/.cache/winmore", home ? home : "/tmp");
    char tmp[1024]; snprintf(tmp, sizeof tmp, "%s", buf);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(buf, 0755);
}

void winmore_port_file(int port, char *buf, size_t n, int create) {
    char dir[1024]; winmore_cache_dir(dir, sizeof dir);
    char pd[1100]; snprintf(pd, sizeof pd, "%s/ports", dir);
    if (create) { mkdir(pd, 0700); chmod(pd, 0700); }              /* the files in it hold secrets */
    snprintf(buf, n, "%s/%d", pd, port);
}

int winmore_port_token(int port, char *buf, size_t n) {
    char f[1300]; winmore_port_file(port, f, sizeof f, 0);
    FILE *fp = fopen(f, "r"); if (!fp) return 0;
    char l1[64] = "", l2[160] = "";
    int ok = fgets(l1, sizeof l1, fp) && fgets(l2, sizeof l2, fp);
    fclose(fp);
    if (!ok) return 0;
    size_t k = strlen(l2); while (k && (l2[k - 1] == '\n' || l2[k - 1] == '\r')) l2[--k] = 0;
    if (k < 16 || k >= n) return 0;
    memcpy(buf, l2, k + 1);
    return 1;
}

int token_make(char *buf, size_t n) {
    unsigned char raw[32];
    if (n < 65) return 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return 0;
    size_t got = fread(raw, 1, sizeof raw, f);
    fclose(f);
    if (got != sizeof raw) return 0;
    for (size_t i = 0; i < sizeof raw; i++) snprintf(buf + 2 * i, 3, "%02x", raw[i]);
    return 1;
}

char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    sb_t b; sb_init(&b);
    char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) sb_put(&b, buf, n);
    fclose(f);
    return sb_detach(&b, len);
}

/* Where viewer.html lives, tried in this order (so a binary copied to another machine or prefix still finds its page):
 * $WINMORE_HTML; the directory this build was configured to install into; beside the executable (source tree, a copy sshw uploaded);
 * ../share/winmore beside the executable (any install prefix); the user's data directory ($XDG_DATA_HOME/winmore or ~/.local/share/winmore).
 * Returns the first readable one, or NULL; *tried (if given) then names every place looked at, for an error message. */
const char *viewer_html_find(char *tried, size_t tn) {
    static char buf[4200];
    char cand[6][4200]; int nc = 0;
    const char *env = getenv("WINMORE_HTML");
    if (env && *env) snprintf(cand[nc++], sizeof cand[0], "%s", env);
#ifdef PKGDATADIR
    snprintf(cand[nc++], sizeof cand[0], "%s/viewer.html", PKGDATADIR);
#endif
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) {
        exe[n] = 0;
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = 0;
            snprintf(cand[nc++], sizeof cand[0], "%s/viewer.html", exe);
            snprintf(cand[nc++], sizeof cand[0], "%s/../share/winmore/viewer.html", exe);
        }
    }
    {
        const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME");
        if (xdg && *xdg) snprintf(cand[nc++], sizeof cand[0], "%s/winmore/viewer.html", xdg);
        else if (home && *home) snprintf(cand[nc++], sizeof cand[0], "%s/.local/share/winmore/viewer.html", home);
    }
    if (tried && tn) tried[0] = 0;
    for (int i = 0; i < nc; i++) {
        if (access(cand[i], R_OK) == 0) { snprintf(buf, sizeof buf, "%.4000s", cand[i]); return buf; }
        if (tried && tn) {
            size_t l = strlen(tried);
            snprintf(tried + l, tn - l, "%s%s", l ? ", " : "", cand[i]);
        }
    }
    return NULL;
}

const char *viewer_html_path(void) {
    const char *p = viewer_html_find(NULL, 0);
    return p ? p : "viewer.html";
}
