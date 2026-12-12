/* client.c -- the winmore command line: talks to the server, starts it on demand, opens the window.
 * Copyright (C) 2026 David Walther.  GPL-3.0-or-later. */
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700                  /* realpath: newer glibc declares it only with this (or _DEFAULT_SOURCE) when built with -std=c11 */
#include "winmore.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void msleep(int ms) { struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

/* ------------------------------------------------------------------------------------------------ HTTP client */
/* Returns the HTTP status (0 on a transport failure); *resp is the body (malloc'ed, NUL-terminated). */
static int http_do(int port, const char *method, const char *path, const char *body, size_t blen, double timeout, char **resp, size_t *rlen) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    struct timeval tv; tv.tv_sec = (time_t)timeout; tv.tv_usec = (suseconds_t)((timeout - (double)(time_t)timeout) * 1e6);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) < 0) { close(s); return 0; }
    sb_t req; sb_init(&req);
    char tok[96] = ""; winmore_port_token(port, tok, sizeof tok);        /* the server's secret, from the registry file only this user can read */
    sb_printf(&req, "%s %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\nX-Winmore-Token: %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n",
              method, path, port, tok, blen);
    if (blen) sb_put(&req, body, blen);
    size_t off = 0;
    while (off < req.len) {
        ssize_t n = send(s, req.s + off, req.len - off, MSG_NOSIGNAL);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; sb_free(&req); close(s); return 0; }
        off += (size_t)n;
    }
    sb_free(&req);
    sb_t in; sb_init(&in);
    char buf[65536]; ssize_t n;
    while ((n = recv(s, buf, sizeof buf, 0)) != 0) {
        if (n < 0) { if (errno == EINTR) continue; break; }
        sb_put(&in, buf, (size_t)n);
    }
    close(s);
    int code = 0;
    char *sep = strstr(in.s, "\r\n\r\n");
    if (in.len >= 12 && sep && sscanf(in.s, "HTTP/%*s %d", &code) == 1) {
        size_t hl = (size_t)(sep - in.s) + 4;
        if (resp) { *resp = xstrndup(in.s + hl, in.len - hl); if (rlen) *rlen = in.len - hl; }
    } else code = 0;
    sb_free(&in);
    return code;
}

int server_alive(int port) {
    char *r = NULL;
    int code = http_do(port, "GET", "/ping", NULL, 0, 1.0, &r, NULL);
    free(r);
    return code == 200;
}

static char *self_path(void) {
    static char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return NULL;
    buf[n] = 0;
    return buf;
}

static int spawn_detached(char *const argv[], int use_path, const char *logfile) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        setsid();
        int in = open("/dev/null", O_RDONLY);
        int out = logfile ? open(logfile, O_WRONLY | O_CREAT | O_APPEND, 0644) : open("/dev/null", O_WRONLY);
        if (in >= 0) dup2(in, 0);
        if (out >= 0) { dup2(out, 1); dup2(out, 2); }
        if (use_path) execvp(argv[0], argv); else execv(argv[0], argv);
        _exit(127);
    }
    return 1;
}

static void ensure_server(int port, double idle_secs) {
    if (server_alive(port)) return;
    char dir[1024], log[1100];
    winmore_cache_dir(dir, sizeof dir);
    snprintf(log, sizeof log, "%s/server.log", dir);
    char pbuf[16]; snprintf(pbuf, sizeof pbuf, "%d", port);
    char ibuf[16]; snprintf(ibuf, sizeof ibuf, "%d", (int)idle_secs);
    char *me = self_path();
    char *argv[8]; int n = 0;
    argv[n++] = me; argv[n++] = "--port"; argv[n++] = pbuf; argv[n++] = "serve";
    if (idle_secs > 0) { argv[n++] = "--exit-when-idle"; argv[n++] = ibuf; }
    argv[n] = NULL;
    if (!me || !spawn_detached(argv, 0, log)) { fprintf(stderr, "winmore: cannot start the server\n"); exit(1); }
    for (int i = 0; i < 50; i++) { if (server_alive(port)) return; msleep(100); }
    fprintf(stderr, "winmore: the server did not start (see %s)\n", log);
    exit(1);
}

/* POST a command (a JSON object body) to the server. */
static int send_cmd(int port, sb_t *json, char **resp) {
    ensure_server(port, 0);
    int code = http_do(port, "POST", "/cmd", json->s, json->len, 15.0, resp, NULL);
    sb_free(json);
    if (code != 200) { fprintf(stderr, "winmore: the server did not accept the command (HTTP %d)\n", code); return 1; }
    return 0;
}

static void jkey(sb_t *b, const char *k) { sb_printf(b, ",\"%s\":", k); }
static void jopt(sb_t *b, const char *k, const char *v) { jkey(b, k); if (v) json_put_string(b, v, strlen(v)); else sb_puts(b, "null"); }

static int simple_cmd(int port, const char *cmd) {
    sb_t b; sb_init(&b); sb_printf(&b, "{\"cmd\":\"%s\"}", cmd);
    return send_cmd(port, &b, NULL);
}

/* --------------------------------------------------------------------------------------------- the window */
static const char *BROWSERS[] = {
    "/mnt/c/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
    "/mnt/c/Program Files/Microsoft/Edge/Application/msedge.exe",
    "/mnt/c/Program Files/Google/Chrome/Application/chrome.exe",
    "/mnt/c/Program Files (x86)/Google/Chrome/Application/chrome.exe",
    "/mnt/c/Program Files/BraveSoftware/Brave-Browser/Application/brave.exe",
    NULL
};

static const char *find_browser(void) {
    const char *env = getenv("WINMORE_BROWSER");
    if (env && *env) return env;
    for (int i = 0; BROWSERS[i]; i++) if (access(BROWSERS[i], X_OK) == 0) return BROWSERS[i];
    return NULL;
}

/* Edge/Chrome hand a new window to an already-running browser process and then ignore flags such as --start-fullscreen.
 * A dedicated profile directory forces a separate process that honours them (and keeps winmore out of the user's own
 * browser profile).  The directory is %LOCALAPPDATA%\\winmore\\profile; $WINMORE_PROFILE overrides it (empty = none). */
static char *windows_profile_dir(void) {
    const char *env = getenv("WINMORE_PROFILE");
    if (env) return *env ? xstrdup(env) : NULL;
    FILE *p = popen("cd /mnt/c 2>/dev/null && cmd.exe /c \"echo %LOCALAPPDATA%\" 2>/dev/null", "r");
    if (!p) return NULL;
    char line[1024] = "";
    char *got = fgets(line, sizeof line, p);
    pclose(p);
    if (!got) return NULL;
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (n < 3 || line[1] != ':') return NULL;                       /* not a Windows path (the variable was not expanded) */
    sb_t b; sb_init(&b);
    sb_puts(&b, line); sb_puts(&b, "\\winmore\\profile");
    return sb_detach(&b, NULL);
}

int open_url_window(const char *url, int windowed) {              /* a chromeless browser window on URL (also used by the ssh relay) */
    char app[400];
    snprintf(app, sizeof app, "--app=%s", url);
    const char *b = find_browser();
    if (b) {
        char *argv[16]; int n = 0;
        argv[n++] = (char *)b; argv[n++] = app;
        argv[n++] = windowed ? "--window-size=1100,820" : "--start-fullscreen";
        argv[n++] = "--new-window"; argv[n++] = "--no-first-run"; argv[n++] = "--no-default-browser-check";
        /* keep painting and running timers while another window covers this one (the window is driven from the shell) */
        argv[n++] = "--disable-features=CalculateNativeWinOcclusion"; argv[n++] = "--disable-backgrounding-occluded-windows";
        argv[n++] = "--disable-background-timer-throttling"; argv[n++] = "--disable-renderer-backgrounding";
        char *prof = NULL, *udd = NULL;
        size_t bl = strlen(b);
        if (bl > 4 && !strcasecmp(b + bl - 4, ".exe") && (prof = windows_profile_dir()) != NULL) {
            sb_t u; sb_init(&u); sb_puts(&u, "--user-data-dir="); sb_puts(&u, prof);
            udd = sb_detach(&u, NULL);
            argv[n++] = udd;
        }
        argv[n] = NULL;
        int ok = spawn_detached(argv, 0, NULL);
        free(prof); free(udd);
        return ok;
    }
    char *ex[] = { "explorer.exe", (char *)url, NULL };
    if (spawn_detached(ex, 1, NULL)) return 1;
    char *xo[] = { "xdg-open", (char *)url, NULL };
    return spawn_detached(xo, 1, NULL);
}

static int open_window(int port, int windowed) {
    char url[200], tok[96] = "";
    winmore_port_token(port, tok, sizeof tok);
    snprintf(url, sizeof url, "http://localhost:%d/?t=%s", port, tok);      /* the first visit trades the secret for a cookie */
    return open_url_window(url, windowed);
}

static long status_num(int port, const char *key) {          /* a top-level number from /status */
    char *r = NULL; size_t rl = 0;
    long v = 0;
    if (http_do(port, "GET", "/status", NULL, 0, 10.0, &r, &rl) == 200) {
        jv *j = json_parse(r, rl); v = (long)json_getnum(j, key, 0); json_free(j);
    }
    free(r);
    return v;
}

/* Inside `winmore ssh`: this machine has no screen, so ask the desktop (through the ssh session's bell) to forward this server's port and open the window. */
static int ring_bell(int port, int windowed) {
    char tok[96] = ""; winmore_port_token(port, tok, sizeof tok);
    sb_t b; sb_init(&b); sb_printf(&b, "{\"cmd\":\"window\",\"port\":%d,\"windowed\":%s,\"token\":", port, windowed ? "true" : "false");
    json_put_string(&b, tok, strlen(tok)); sb_puts(&b, "}\n");
    char *rep = NULL;
    int rc = bell_call(b.s, b.len, &rep);
    sb_free(&b);
    if (rc) { fprintf(stderr, "winmore: the ssh session's window helper did not answer (did `winmore ssh` end?)\n"); free(rep); return 0; }
    jv *j = json_parse(rep ? rep : "", rep ? strlen(rep) : 0); free(rep);
    int ok = j && json_getbool(j, "ok", 0);
    if (!ok) { const char *e = j ? json_gets(j, "error", NULL) : NULL; fprintf(stderr, "winmore: the desktop could not open the window: %s\n", e ? e : "no answer"); }
    json_free(j);
    return ok;
}

static int ensure_window(int port, int windowed) {
    if (status_num(port, "clients") > 0) return 1;
    {
        char tried[2048];
        if (!viewer_html_find(tried, sizeof tried)) {          /* a window would only show an error page */
            fprintf(stderr, "winmore: cannot find viewer.html (looked in: %s); set WINMORE_HTML\n", tried);
            return 0;
        }
    }
    int via_bell = bell_available();
    if (via_bell) { if (!ring_bell(port, windowed)) return 0; }
    else if (!open_window(port, windowed)) {
        char tok[96] = ""; winmore_port_token(port, tok, sizeof tok);
        if (getenv("SSH_CONNECTION")) fprintf(stderr, "winmore: no window can be opened from this ssh session; reconnect with `winmore ssh HOST`\n");
        else fprintf(stderr, "winmore: no Windows browser found; open http://localhost:%d/?t=%s yourself\n", port, tok);
        return 0;
    }
    for (int i = 0; i < 100; i++) { if (status_num(port, "clients") > 0) return 1; msleep(200); }
    if (via_bell) fprintf(stderr, "winmore: the window did not connect (is the sshw session still up, and can the desktop's browser open http://localhost:%d/?)\n", port);
    else fprintf(stderr, "winmore: the window did not connect (is http://localhost:%d/ reachable from Windows?)\n", port);
    return 0;
}

/* -------------------------------------------------------------------------------------------------- commands */
static void usage(FILE *f) {
    fputs("usage: winmore [--port N] COMMAND [ARGS]\n"
          "  open [FILE|-] [--new|--here] [--force] [--name N] [--line N] [--search P] [--theme dark|light] [--font F] [--size PX]\n"
          "       [-N] [-S] [-M] [--outline|--stream] [--hook CMD|--source NAME:SPEC] [--windowed] [--no-window] [--wait]     show a file (or stdin)\n"
          "  ask [--wait] [--name T] [--theme T] [--no-window] FORM.json|-     a question form: radio buttons, checkboxes, text, scales      answers [--wait] [--timeout S]\n"
          "  goto LINE|N%|top|bottom      scroll [-p] N      search [-b] PATTERN   next  prev  clear\n"
          "  mark A[-B] [COLOR]  unmark   hl PATTERN [COLOR]  unhl   key KEY...   flash TEXT\n"
          "  config [--theme T] [--font F] [--size N] [--numbers|--no-numbers] [--wrap|--chop] [--markdown|--no-markdown]\n"
          "  propose FILE.json    review wait|comment N TEXT|reply N [TEXT] [--replace T] [--why T]|drop N|undecide N     (my own edit list as a review)\n"
          "  status [--json] [--text]     wait [--timeout S]     window [--windowed]   close\n"
          "  history | revert [N]    (every write keeps the old file; revert puts one back)\n"
          "  annotate [--kind K] R1 C1 R2 C2 [NOTE] | --file    annotations [--all]    unannotate [--restore] ID\n"
          "  revise [--id N | --range R1 C1 R2 C2] [--wait]   review status|accept N|reject N|edit N TEXT|finish|cancel   backend claude|api\n"
          "  filter R1 C1 R2 C2 [--lines] COMMAND       (replace a range with the output of a shell command)\n"
          "  windows   (list the open windows)    stop [--all] [--force]    serve | start      --version   --help\n"
          "  ssh [SSH-OPTIONS] HOST [COMMAND]   a shell on HOST whose `winmore open` shows its window on this desktop\n"
          "Each open starts its own server and window; with several open, commands ask which (or use --port N).\n"
          "See winmore(1).\n", f);
}

static const struct { const char *name, *key; } KEYNAMES[] = {
    {"space", " "}, {"enter", "Enter"}, {"return", "Enter"}, {"up", "ArrowUp"}, {"down", "ArrowDown"}, {"pgup", "PageUp"},
    {"pgdn", "PageDown"}, {"pageup", "PageUp"}, {"pagedown", "PageDown"}, {"home", "Home"}, {"end", "End"},
    {"esc", "Escape"}, {"escape", "Escape"}, {NULL, NULL}
};

static int is_num(const char *s) { char *e; if (!*s) return 0; strtod(s, &e); return !*e; }

static char *read_stdin(size_t *len) {
    sb_t b; sb_init(&b);
    char buf[65536]; ssize_t n;
    while ((n = read(0, buf, sizeof buf)) > 0) sb_put(&b, buf, (size_t)n);
    return sb_detach(&b, len);
}


/* ---- finding the running servers: each window is its own server, on a port chosen when it was opened ---- */
static int default_port(void) { const char *e = getenv("WINMORE_DEFAULT_PORT"); int p = e && *e ? atoi(e) : 0; return p > 0 ? p : DEFAULT_PORT; }

int free_local_port(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return 0;
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { close(s); return 0; }
    socklen_t l = sizeof a; getsockname(s, (struct sockaddr *)&a, &l);
    int port = ntohs(a.sin_port); close(s); return port;
}

typedef struct { int port; long clients; int dirty; char *name, *path; } sinfo;
static void sinfo_free(sinfo *s) { free(s->name); free(s->path); s->name = s->path = NULL; }
static int server_info(int port, sinfo *si) {
    memset(si, 0, sizeof *si); si->port = port;
    char *r = NULL; size_t rl = 0;
    if (http_do(port, "GET", "/content", NULL, 0, 5.0, &r, &rl) != 200) { free(r); return 0; }
    jv *j = json_parse(r, rl); free(r);
    if (!j) return 0;
    const char *n = json_gets(j, "name", NULL), *p = json_gets(j, "path", NULL);
    si->name = xstrdup(n ? n : ""); si->path = p ? xstrdup(p) : NULL; si->dirty = json_getbool(j, "dirty", 0);
    json_free(j);
    si->clients = status_num(port, "clients");
    return 1;
}
static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int list_servers(int *ports, int max) {          /* the live servers: the registry, plus the default port (old servers keep no record) */
    int n = 0;
    char dir[1024], pd[1100]; winmore_cache_dir(dir, sizeof dir); snprintf(pd, sizeof pd, "%s/ports", dir);
    DIR *d = opendir(pd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && n < max) {
            int p = atoi(e->d_name); if (p < 1 || p > 65535) continue;
            if (server_alive(p)) ports[n++] = p;
            else { char f[1400]; snprintf(f, sizeof f, "%s/%s", pd, e->d_name); unlink(f); }      /* a server that is gone */
        }
        closedir(d);
    }
    int dp = default_port(), have = 0;
    for (int i = 0; i < n; i++) if (ports[i] == dp) have = 1;
    if (!have && n < max && server_alive(dp)) ports[n++] = dp;
    qsort(ports, (size_t)n, sizeof *ports, cmp_int);
    return n;
}
static void print_windows(FILE *f, const int *ports, int n, int numbered) {
    for (int i = 0; i < n; i++) {
        sinfo si;
        if (numbered) fprintf(f, "  %d) ", i + 1); else fprintf(f, "  ");
        if (!server_info(ports[i], &si)) { fprintf(f, "port %d  (not answering)\n", ports[i]); continue; }
        fprintf(f, "port %-5d %-8s %s%s", ports[i], si.clients > 0 ? "window" : "no window", si.name && *si.name ? si.name : "(no name)", si.dirty ? " [unsaved]" : "");
        if (si.path) fprintf(f, "   %s", si.path);
        fputc('\n', f); sinfo_free(&si);
    }
}
/* Which server should a command act on?  One: that one.  Several: do not guess -- ask on a terminal, otherwise list them.
 * Returns the port, 0 if there is none, -1 if the choice was not made. */
static int resolve_port(void) {
    int ports[64], n = list_servers(ports, 64);
    if (n == 1) return ports[0];
    if (n == 0) { fprintf(stderr, "winmore: no window is open (start one with `winmore open FILE`)\n"); return 0; }
    if (isatty(0) && isatty(2)) {
        fprintf(stderr, "Several windows are open:\n"); print_windows(stderr, ports, n, 1);
        fprintf(stderr, "Which one? [1-%d] ", n);
        char line[64]; if (!fgets(line, sizeof line, stdin)) return -1;
        int k = atoi(line); if (k >= 1 && k <= n) return ports[k - 1];
        fprintf(stderr, "winmore: no such window\n"); return -1;
    }
    fprintf(stderr, "winmore: %d windows are open; choose one with --port N:\n", n); print_windows(stderr, ports, n, 0);
    return -1;
}

static int cmd_open(int port, int explicit, int argc, char **argv) {
    const char *file = NULL, *name = NULL, *search = NULL, *theme = NULL, *font = NULL, *hook = NULL, *source = NULL;
    long line = 0, size = 0;
    int numbers = 0, markdown = 0, outline = 0, stream = 0, chop = 0, wait = 0, nowin = 0, windowed = 0, force = 0, newwin = 0, here = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--name") && i + 1 < argc) name = argv[++i];
        else if (!strcmp(a, "--line") && i + 1 < argc) line = atol(argv[++i]);
        else if (!strcmp(a, "--search") && i + 1 < argc) search = argv[++i];
        else if (!strcmp(a, "--theme") && i + 1 < argc) theme = argv[++i];
        else if (!strcmp(a, "--font") && i + 1 < argc) font = argv[++i];
        else if (!strcmp(a, "--size") && i + 1 < argc) size = atol(argv[++i]);
        else if (!strcmp(a, "-N") || !strcmp(a, "--numbers")) numbers = 1;
        else if (!strcmp(a, "-S") || !strcmp(a, "--chop")) chop = 1;
        else if (!strcmp(a, "-M") || !strcmp(a, "--markdown")) markdown = 1;
        else if (!strcmp(a, "--outline")) outline = 1;
        else if (!strcmp(a, "--stream")) stream = 1;
        else if (!strcmp(a, "--hook") && i + 1 < argc) hook = argv[++i];
        else if (!strcmp(a, "--source") && i + 1 < argc) source = argv[++i];
        else if (!strcmp(a, "--wait")) wait = 1;
        else if (!strcmp(a, "--force")) force = 1;
        else if (!strcmp(a, "--new")) newwin = 1;
        else if (!strcmp(a, "--here")) here = 1;
        else if (!strcmp(a, "--no-window")) nowin = 1;
        else if (!strcmp(a, "--windowed")) windowed = 1;
        else if (!strcmp(a, "-") && !file) file = a;
        else if (a[0] != '-' && !file) file = a;
        else { fprintf(stderr, "winmore open: unknown argument %s\n", a); return 2; }
    }
    if (source && hook) { fprintf(stderr, "winmore open: use --source or --hook, not both\n"); return 2; }
    /* Opening must never disturb a window that is already open: unless told otherwise, every open starts its own server,
     * on a port chosen now, and that server serves only this window.  --here replaces the text of the one existing window. */
    int fresh = 0;
    if (!explicit) {
        if (here) { int p = resolve_port(); if (p <= 0) return p == 0 ? 1 : 2; port = p; }
        else {
            char *rp0 = (file && strcmp(file, "-")) ? realpath(file, NULL) : NULL;
            if (rp0 && !newwin) {
                int ports[64], n = list_servers(ports, 64);
                for (int i = 0; i < n; i++) {
                    sinfo si;
                    if (server_info(ports[i], &si)) {
                        int same = si.path && !strcmp(si.path, rp0);
                        sinfo_free(&si);
                        if (same) { printf("already open on port %d (see `winmore windows`); use --new for another window\n", ports[i]); free(rp0); return 0; }
                    }
                }
            }
            free(rp0);
            port = free_local_port();
            if (!port) { fprintf(stderr, "winmore open: cannot find a free port\n"); return 1; }
            fresh = 1;
        }
    }
    ensure_server(port, fresh && !nowin ? 60.0 : 0);              /* a server made for a window quits once the window is gone and nothing is unsaved */
    char *data; size_t dlen;
    if (!file || !strcmp(file, "-")) {
        if (!file && isatty(0)) { fprintf(stderr, "winmore open: give a FILE, or pipe text in\n"); return 2; }
        data = read_stdin(&dlen); if (!name) name = "(stdin)";
    } else {
        data = read_file(file, &dlen);
        if (!data) { fprintf(stderr, "winmore open: cannot read %s: %s\n", file, strerror(errno)); return 1; }
        if (!name) { const char *sl = strrchr(file, '/'); name = sl ? sl + 1 : file; }
    }
    long since = status_num(port, "seq");
    sb_t clean; sb_init(&clean); sb_put_utf8_clean(&clean, data, dlen); free(data);
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"cmd\":\"load\""); if (force) sb_puts(&b, ",\"force\":true");
    jopt(&b, "name", name);
    jkey(&b, "text"); json_put_string(&b, clean.s, clean.len); sb_free(&clean);
    { char *rp = (file && strcmp(file, "-")) ? realpath(file, NULL) : NULL; jopt(&b, "path", rp); free(rp); }
    jopt(&b, "search", search);
    jkey(&b, "line"); if (line > 0) sb_printf(&b, "%ld", line); else sb_puts(&b, "null");
    sb_puts(&b, ",\"settings\":{");
    int first = 1;
    if (theme) { sb_puts(&b, "\"theme\":"); json_put_string(&b, theme, strlen(theme)); first = 0; }
    if (font) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"font\":"); json_put_string(&b, font, strlen(font)); first = 0; }
    if (size > 0) { if (!first) sb_putc(&b, ','); sb_printf(&b, "\"size\":%ld", size); first = 0; }
    if (numbers) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"numbers\":true"); first = 0; }
    if (markdown) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"markdown\":true"); first = 0; }
    if (outline) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"outline\":true"); first = 0; }
    if (stream) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"stream\":true"); first = 0; }
    if (hook) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"hook\":"); json_put_string(&b, hook, strlen(hook)); first = 0; }
    if (source) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"source\":"); json_put_string(&b, source, strlen(source)); first = 0; }
    if (chop) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"wrap\":false"); }
    sb_puts(&b, "}}");
    char *lresp = NULL;
    if (send_cmd(port, &b, &lresp)) return 1;
    { jv *lj = json_parse(lresp ? lresp : "", lresp ? strlen(lresp) : 0); free(lresp);
      if (lj && !json_getbool(lj, "ok", 1)) { const char *e = json_gets(lj, "error", NULL); fprintf(stderr, "winmore open: %s\n", e ? e : "refused"); json_free(lj); return 1; }
      json_free(lj); }
    if (!nowin) ensure_window(port, windowed);
    if (fresh) { printf("opened on port %d\n", port); fflush(stdout); }
    if (wait) {
        char path[96]; snprintf(path, sizeof path, "/wait?since=%ld&timeout=86400", since);
        char *r = NULL; size_t rl = 0;
        int code = http_do(port, "GET", path, NULL, 0, 86400.0 + 30, &r, &rl);
        int timed_out = 1;
        if (code == 200) { jv *j = json_parse(r, rl); timed_out = json_getbool(j, "timeout", 1); json_free(j); }
        free(r);
        return timed_out ? 1 : 0;
    }
    return 0;
}

/* winmore ask [--wait] [--name TITLE] [--theme T] [--new] [--no-window] FORM.json|-
 * winmore answers [--wait] [--timeout N]
 * A form window: radio buttons, checkboxes, text boxes, scales and notes, described by a JSON file; the answers are kept by the server as you fill them in
 * and printed as JSON.  With --wait, `ask` returns when the form is submitted (exit 0) or cancelled (exit 3), or the window is closed (exit 1), printing
 * {"state":..,"answers":{..}} on stdout. */
static int answers_wait(int port, long since, double timeout) {
    for (;;) {
        char path[128]; snprintf(path, sizeof path, "/wait?since=%ld&timeout=%g", since, timeout);
        char *r = NULL; size_t rl = 0;
        int code = http_do(port, "GET", path, NULL, 0, timeout + 30, &r, &rl);
        if (code != 200) { free(r); return -1; }
        jv *j = json_parse(r, rl); free(r);
        int to = json_getbool(j, "timeout", 1); long seq = (long)json_getnum(j, "seq", since);
        const char *ev = json_gets(j, "event", NULL); int done = !to && ev && (!strcmp(ev, "submit") || !strcmp(ev, "cancel") || !strcmp(ev, "closed") || !strcmp(ev, "quit"));
        json_free(j);
        if (to) return -1;
        if (done) return 0;
        since = seq;
    }
}

static int print_answers(int port, int *state_out) {
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"answers\"}");
    char *resp = NULL; if (send_cmd(port, &b, &resp)) return 1;
    jv *j = json_parse(resp ? resp : "", resp ? strlen(resp) : 0);
    if (!j || !json_getbool(j, "ok", 0)) { fprintf(stderr, "winmore answers: %s\n", resp ? resp : "no answer"); free(resp); json_free(j); return 1; }
    const char *st = json_gets(j, "state", NULL);
    if (state_out) *state_out = !st ? 0 : !strcmp(st, "submitted") ? 2 : !strcmp(st, "cancelled") ? 3 : !strcmp(st, "open") ? 1 : !strcmp(st, "closed") ? 4 : 0;
    sb_t o; sb_init(&o); json_write(&o, j); puts(o.s); sb_free(&o); free(resp); json_free(j);
    return 0;
}

static int cmd_ask(int port, int explicit, int argc, char **argv) {
    const char *file = NULL, *name = NULL, *theme = NULL, *font = NULL;
    long size = 0; int wait = 0, nowin = 0, windowed = 0, newwin = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--name") && i + 1 < argc) name = argv[++i];
        else if (!strcmp(a, "--theme") && i + 1 < argc) theme = argv[++i];
        else if (!strcmp(a, "--font") && i + 1 < argc) font = argv[++i];
        else if (!strcmp(a, "--size") && i + 1 < argc) size = atol(argv[++i]);
        else if (!strcmp(a, "--wait")) wait = 1;
        else if (!strcmp(a, "--new")) newwin = 1;
        else if (!strcmp(a, "--no-window")) nowin = 1;
        else if (!strcmp(a, "--windowed")) windowed = 1;
        else if (!strcmp(a, "-") && !file) file = a;
        else if (a[0] != '-' && !file) file = a;
        else { fprintf(stderr, "winmore ask: unknown argument %s\n", a); return 2; }
    }
    (void)newwin;
    if (!file) { fprintf(stderr, "winmore ask: give a FORM.json (or - to read it from stdin)\n"); return 2; }
    char *data; size_t dlen;
    if (!strcmp(file, "-")) data = read_stdin(&dlen);
    else { data = read_file(file, &dlen); if (!data) { fprintf(stderr, "winmore ask: cannot read %s: %s\n", file, strerror(errno)); return 1; } }
    jv *form = json_parse(data, dlen); free(data);
    if (!form) { fprintf(stderr, "winmore ask: %s is not valid JSON\n", file); return 1; }
    if (name && form->t == J_OBJ) {                      /* --name TITLE replaces the title in the file */
        jv *t = xmalloc(sizeof *t); memset(t, 0, sizeof *t); t->t = J_STR; t->str = xstrdup(name); t->slen = strlen(name);
        size_t i; for (i = 0; i < form->n; i++) if (!strcmp(form->keys[i], "title")) break;
        if (i < form->n) { json_free(form->items[i]); form->items[i] = t; }
        else { form->items = xrealloc(form->items, (form->n + 1) * sizeof *form->items); form->keys = xrealloc(form->keys, (form->n + 1) * sizeof *form->keys);
               form->items[form->n] = t; form->keys[form->n] = xstrdup("title"); form->n++; }
    }
    int fresh = 0;
    if (!explicit) { port = free_local_port(); if (!port) { fprintf(stderr, "winmore ask: cannot find a free port\n"); json_free(form); return 1; } fresh = 1; }
    ensure_server(port, fresh && !nowin ? 60.0 : 0);
    long since = status_num(port, "seq");
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"form\",\"form\":");
    { sb_t f; sb_init(&f); json_write(&f, form); sb_put(&b, f.s, f.len); sb_free(&f); }
    json_free(form);
    /* who is asking: kept with the questions and the answers */
    { char host[256] = "", cwd[1024] = ""; if (gethostname(host, sizeof host - 1)) host[0] = 0; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
      const char *user = getenv("USER"), *who = getenv("WINMORE_ASKED_BY"), *sess = getenv("CLAUDE_CODE_SESSION_ID");
      sb_puts(&b, ",\"context\":{\"host\":"); json_put_string(&b, host, strlen(host));
      sb_puts(&b, ",\"cwd\":"); json_put_string(&b, cwd, strlen(cwd));
      sb_puts(&b, ",\"user\":"); json_put_string(&b, user ? user : "", user ? strlen(user) : 0);
      if (who) { sb_puts(&b, ",\"asked_by\":"); json_put_string(&b, who, strlen(who)); }
      if (sess && *sess) { sb_puts(&b, ",\"session_id\":"); json_put_string(&b, sess, strlen(sess)); }      /* the Claude Code session that asks: chronicle links the form to its messages */
      sb_printf(&b, ",\"pid\":%d}", (int)getpid()); }
    sb_puts(&b, ",\"settings\":{");
    int first = 1;
    if (theme) { sb_puts(&b, "\"theme\":"); json_put_string(&b, theme, strlen(theme)); first = 0; }
    if (font) { if (!first) sb_putc(&b, ','); sb_puts(&b, "\"font\":"); json_put_string(&b, font, strlen(font)); first = 0; }
    if (size > 0) { if (!first) sb_putc(&b, ','); sb_printf(&b, "\"size\":%ld", size); }
    sb_puts(&b, "}}");
    char *resp = NULL, formid[40] = "";
    if (send_cmd(port, &b, &resp)) return 1;
    { jv *lj = json_parse(resp ? resp : "", resp ? strlen(resp) : 0); free(resp);
      if (!lj || !json_getbool(lj, "ok", 0)) { const char *e = lj ? json_gets(lj, "error", NULL) : NULL; fprintf(stderr, "winmore ask: %s\n", e ? e : "refused"); json_free(lj); return 1; }
      snprintf(formid, sizeof formid, "%s", json_gets(lj, "id", NULL) ? json_gets(lj, "id", NULL) : "");
      json_free(lj); }
    if (!nowin) ensure_window(port, windowed);
    if (fresh) { fprintf(wait ? stderr : stdout, "opened on port %d, form %s\n", port, formid); fflush(NULL); }
    if (!wait) return 0;
    if (answers_wait(port, since, 86400.0) < 0) { fprintf(stderr, "winmore ask: no answer from the form\n"); return 1; }
    int st = 0;
    if (print_answers(port, &st)) return 1;
    return st == 2 ? 0 : st == 3 ? 3 : 1;
}

static int cmd_answers(int port, int argc, char **argv) {
    int wait = 0; double timeout = 86400;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--wait")) wait = 1;
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout = atof(argv[++i]);
        else { fprintf(stderr, "winmore answers: unknown argument %s\n", argv[i]); return 2; }
    }
    if (wait) {
        long since = status_num(port, "seq");
        /* already submitted or cancelled? then there is nothing to wait for */
        sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"answers\"}"); char *resp = NULL;
        if (!send_cmd(port, &b, &resp)) { jv *j = json_parse(resp ? resp : "", resp ? strlen(resp) : 0); const char *st = j ? json_gets(j, "state", NULL) : NULL;
            int open = st && !strcmp(st, "open"); json_free(j); free(resp);
            if (open && answers_wait(port, since, timeout) < 0) { fprintf(stderr, "winmore answers: timed out\n"); return 1; } }
    }
    int st = 0; if (print_answers(port, &st)) return 1;
    return st == 2 ? 0 : st == 3 ? 3 : st == 1 ? 1 : 1;
}

/* winmore edit R1 C1 R2 C2 TEXT|-   replace the range [R1:C1, R2:C2) (rows from 1, columns in code points from 1, end excluded)
 * winmore undo                       undo the last edit
 * winmore redo                       redo the last undone edit
 * winmore write [-f]                 write the text to its file (-f: even if the file changed on disk) */
static int cmd_edit(int port, const char *cmd, int argc, char **argv) {
    sb_t b; sb_init(&b); sb_printf(&b, "{\"cmd\":\"%s\"", cmd);
    if (!strcmp(cmd, "edit")) {
        if (argc != 5) { sb_free(&b); fprintf(stderr, "usage: winmore edit R1 C1 R2 C2 TEXT|-\n"); return 2; }
        const char *names[4] = { "r1", "c1", "r2", "c2" };
        for (int i = 0; i < 4; i++) { jkey(&b, names[i]); json_put_number(&b, atof(argv[i])); }
        char *txt = NULL; size_t tl = 0;
        if (!strcmp(argv[4], "-")) txt = read_stdin(&tl); else { txt = xstrdup(argv[4]); tl = strlen(txt); }
        sb_t clean; sb_init(&clean); sb_put_utf8_clean(&clean, txt, tl); free(txt);
        jkey(&b, "text"); json_put_string(&b, clean.s, clean.len); sb_free(&clean);
    } else if (!strcmp(cmd, "write") && argc > 0 && !strcmp(argv[0], "-f")) sb_puts(&b, ",\"force\":true");
    else if (!strcmp(cmd, "revert")) {                      /* revert [N] [--force]: put back version N (default the latest) of the file */
        for (int i = 0; i < argc; i++) {
            if (!strcmp(argv[i], "--force") || !strcmp(argv[i], "-f")) sb_puts(&b, ",\"force\":true");
            else if (is_num(argv[i])) { jkey(&b, "n"); json_put_number(&b, atof(argv[i])); }
            else { sb_free(&b); fprintf(stderr, "usage: winmore revert [N] [--force]\n"); return 2; }
        }
    }
    sb_putc(&b, '}');
    char *resp = NULL;
    if (send_cmd(port, &b, &resp)) return 1;
    jv *j = json_parse(resp ? resp : "", resp ? strlen(resp) : 0); free(resp);
    int ok = json_getbool(j, "ok", 0);
    if (!ok) { const char *e = json_gets(j, "error", NULL); fprintf(stderr, "winmore %s: %s\n", cmd, e ? e : "failed"); }
    json_free(j);
    return ok ? 0 : 1;
}

/* winmore history: the earlier versions of the file that writes have kept, oldest first (winmore revert N puts one back) */
static int cmd_history(int port) {
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"history\"}");
    char *resp = NULL;
    if (send_cmd(port, &b, &resp)) return 1;
    jv *j = json_parse(resp ? resp : "", resp ? strlen(resp) : 0); free(resp);
    if (!j || !json_getbool(j, "ok", 0)) { const char *e = j ? json_gets(j, "error", NULL) : NULL; fprintf(stderr, "winmore history: %s\n", e ? e : "failed"); json_free(j); return 1; }
    const jv *items = json_get(j, "items");
    printf("%s\n", json_gets(j, "path", NULL));
    if (!items || items->t != J_ARR || items->n == 0) puts("  (no earlier versions kept yet)");
    else for (size_t i = 0; i < items->n; i++) {
        const jv *it = items->items[i]; const char *t = json_gets(it, "time", NULL);
        char when[40] = "";
        if (t && strlen(t) >= 16) snprintf(when, sizeof when, "%.4s-%.2s-%.2s %.2s:%.2s:%.2s UTC", t, t + 4, t + 6, t + 9, t + 11, t + 13);
        printf("  %4.0f  %s  %.0f bytes\n", json_getnum(it, "n", 0), when, json_getnum(it, "bytes", 0));
    }
    json_free(j);
    return 0;
}

/* ---- annotations and filters (the work is done by the server; these are the command-line doors to it) ---- */
static jv *ask(int port, sb_t *b, const char *what) {         /* send a command, parse the reply, print its error; NULL on failure */
    char *resp = NULL;
    if (send_cmd(port, b, &resp)) return NULL;
    jv *j = json_parse(resp ? resp : "", resp ? strlen(resp) : 0); free(resp);
    if (!j || !json_getbool(j, "ok", 0)) { const char *e = j ? json_gets(j, "error", NULL) : NULL; fprintf(stderr, "winmore %s: %s\n", what, e ? e : "failed"); json_free(j); return NULL; }
    return j;
}
/* annotate [--kind note|slop|keep] R1 C1 R2 C2 [NOTE]   (rows and columns from 1, the end excluded -- as for edit)
 * annotate [--kind K] --file [NOTE]                      (the whole file).  A note is needed only for kind note. */
static int cmd_annotate(int port, int argc, char **argv) {
    const char *kind = "note";
    while (argc >= 2 && !strcmp(argv[0], "--kind")) { kind = argv[1]; argc -= 2; argv += 2; }
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"annotate\""); jopt(&b, "kind", kind);
    const char *note = "";
    if (argc >= 1 && !strcmp(argv[0], "--file") && argc <= 2) { sb_puts(&b, ",\"file\":true"); if (argc == 2) note = argv[1]; }
    else if (argc == 4 || argc == 5) {
        const char *names[4] = { "r1", "c1", "r2", "c2" };
        for (int i = 0; i < 4; i++) { jkey(&b, names[i]); json_put_number(&b, atof(argv[i])); }
        if (argc == 5) note = argv[4];
    } else { sb_free(&b); fprintf(stderr, "usage: winmore annotate [--kind note|slop|keep] R1 C1 R2 C2 [NOTE] | annotate [--kind K] --file [NOTE]\n"); return 2; }
    sb_t clean; sb_init(&clean); sb_put_utf8_clean(&clean, note, strlen(note));
    jopt(&b, "note", clean.s); sb_free(&clean); sb_putc(&b, '}');
    jv *j = ask(port, &b, "annotate"); if (!j) return 1;
    printf("%s %.0f saved (%s)\n", json_gets(j, "kind", NULL), json_getnum(j, "id", 0), json_gets(j, "scope", NULL)); json_free(j);
    return 0;
}
/* annotations [--all] [--deleted]: the notes on this file (or on every file) */
static int cmd_annotations(int port, int argc, char **argv) {
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"annotations\"");
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--all")) sb_puts(&b, ",\"all\":true"); else if (!strcmp(argv[i], "--deleted")) sb_puts(&b, ",\"deleted\":true");
        else { sb_free(&b); fprintf(stderr, "usage: winmore annotations [--all] [--deleted]\n"); return 2; }
    }
    sb_putc(&b, '}');
    jv *j = ask(port, &b, "annotations"); if (!j) return 1;
    const jv *items = json_get(j, "items");
    if (!items || items->n == 0) puts("no notes");
    else for (size_t i = 0; i < items->n; i++) {
        const jv *it = items->items[i]; const char *scope = json_gets(it, "scope", NULL), *note = json_gets(it, "note", NULL), *text = json_gets(it, "text", NULL), *paras = json_gets(it, "paragraphs", NULL);
        char where[80];
        if (scope && !strcmp(scope, "text")) snprintf(where, sizeof where, "%.0f:%.0f-%.0f:%.0f", json_getnum(it, "r1", 0), json_getnum(it, "c1", 0), json_getnum(it, "r2", 0), json_getnum(it, "c2", 0));
        else if (scope && !strcmp(scope, "paragraphs")) snprintf(where, sizeof where, "paragraphs %s", paras ? paras : "?");
        else snprintf(where, sizeof where, "whole file");
        const char *kind = json_gets(it, "kind", NULL), *status = json_gets(it, "status", NULL);
        printf("#%.0f  %s%s %s  %s  %s\n", json_getnum(it, "id", 0), json_getbool(it, "deleted", 0) ? "[hidden] " : "", kind ? kind : "note", status && strcmp(status, "open") ? status : "", where, note ? note : "");
        if (text) printf("      on: %s\n", text);
    }
    json_free(j);
    return 0;
}
/* unannotate [--restore] ID: hide a note (nothing is deleted from the database), or bring it back */
static int cmd_unannotate(int port, int argc, char **argv) {
    int restore = argc > 0 && !strcmp(argv[0], "--restore");
    if (argc != 1 + restore || !is_num(argv[restore])) { fprintf(stderr, "usage: winmore unannotate [--restore] ID\n"); return 2; }
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"unannotate\""); jkey(&b, "id"); json_put_number(&b, atof(argv[restore])); if (restore) sb_puts(&b, ",\"restore\":true"); sb_putc(&b, '}');
    jv *j = ask(port, &b, "unannotate"); if (!j) return 1; json_free(j);
    return 0;
}
/* filter R1 C1 R2 C2 [--lines] [--timeout S] COMMAND: replace the range with the output of a shell command run on it (one undoable edit) */
static int cmd_filter(int port, int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "usage: winmore filter R1 C1 R2 C2 [--lines] [--timeout S] COMMAND\n"); return 2; }
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"filter\"");
    const char *names[4] = { "r1", "c1", "r2", "c2" };
    for (int i = 0; i < 4; i++) { jkey(&b, names[i]); json_put_number(&b, atof(argv[i])); }
    int i = 4;
    for (; i < argc - 1; i++) {
        if (!strcmp(argv[i], "--lines")) sb_puts(&b, ",\"linewise\":true");
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc - 1) { jkey(&b, "timeout"); json_put_number(&b, atof(argv[++i])); }
        else break;
    }
    if (i != argc - 1) { sb_free(&b); fprintf(stderr, "usage: winmore filter R1 C1 R2 C2 [--lines] [--timeout S] COMMAND\n"); return 2; }
    jopt(&b, "command", argv[i]); sb_putc(&b, '}');
    jv *j = ask(port, &b, "filter"); if (!j) return 1; json_free(j);
    return 0;
}

/* ---- revision: hand the open notes to a model, then review what it proposes ---- */
static void print_review(const jv *j) {
    const char *state = json_gets(j, "state", NULL);
    printf("review: %s (%s, %.0f s) -- %.0f note(s); accepted %.0f, rejected %.0f, pending %.0f\n", state ? state : "?", json_gets(j, "backend", NULL),
           json_getnum(j, "elapsed", 0), json_getnum(j, "notes", 0), json_getnum(j, "accepted", 0), json_getnum(j, "rejected", 0), json_getnum(j, "pending", 0));
    const char *err = json_gets(j, "error", NULL); if (err) printf("  error: %s\n", err);
    const jv *isl = json_get(j, "islands");
    for (size_t i = 0; isl && i < isl->n; i++) {
        const jv *it = isl->items[i]; const jv *ed = json_get(it, "edits");
        printf("  %.0f. lines %.0f-%.0f  [%s]", json_getnum(it, "n", 0), json_getnum(it, "r1", 0), json_getnum(it, "r2", 0), json_gets(it, "decision", NULL));
        for (size_t k = 0; ed && k < ed->n; k++) { const char *why = json_gets(ed->items[k], "why", NULL); printf("  #%.0f%s%s%s", json_getnum(ed->items[k], "annotation", 0), json_getbool(ed->items[k], "also", 0) ? " (also)" : "", why && *why ? ": " : "", why ? why : ""); }
        printf("\n    - %.100s\n    + %.100s\n", json_gets(it, "old", NULL), json_gets(it, "new", NULL));
    }
    const jv *pr = json_get(j, "problems");
    for (size_t i = 0; pr && i < pr->n; i++) printf("  could not apply #%.0f: %s  \"%.60s\"\n", json_getnum(pr->items[i], "annotation", 0), json_gets(pr->items[i], "problem", NULL), json_gets(pr->items[i], "find", NULL));
}
static jv *review_call(int port, const char *action, long n, const char *text) {
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"review\""); jopt(&b, "action", action);
    if (n > 0) { jkey(&b, "n"); json_put_number(&b, (double)n); }
    if (text) jopt(&b, "text", text);
    sb_putc(&b, '}');
    return ask(port, &b, "review");
}
/* revise [--backend claude|api] [--id N | --range R1 C1 R2 C2] [--wait]: ask a model to address the open notes (all of them, one, or those inside a range) */
static int cmd_revise(int port, int argc, char **argv) {
    int wait = 0; const char *backend = NULL; sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"revise\"");
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--wait")) wait = 1;
        else if (!strcmp(argv[i], "--backend") && i + 1 < argc) backend = argv[++i];
        else if (!strcmp(argv[i], "--id") && i + 1 < argc) { jkey(&b, "id"); json_put_number(&b, atof(argv[++i])); }
        else if (!strcmp(argv[i], "--range") && i + 4 < argc) { const char *nm[4] = { "r1", "c1", "r2", "c2" }; for (int k = 0; k < 4; k++) { jkey(&b, nm[k]); json_put_number(&b, atof(argv[++i])); } }
        else { sb_free(&b); fprintf(stderr, "usage: winmore revise [--backend claude|api] [--id N | --range R1 C1 R2 C2] [--wait]\n"); return 2; }
    }
    if (backend) jopt(&b, "backend", backend);
    sb_putc(&b, '}');
    jv *j = ask(port, &b, "revise"); if (!j) return 1;
    printf("revising with %.0f note(s) (%s)\n", json_getnum(j, "notes", 0), json_gets(j, "backend", NULL)); json_free(j);
    if (!wait) return 0;
    for (;;) {
        msleep(200);
        jv *s = review_call(port, "status", 0, NULL); if (!s) return 1;
        const char *state = json_gets(s, "state", NULL);
        if (state && strcmp(state, "running")) { print_review(s); int ok = !strcmp(state, "ready"); json_free(s); return ok ? 0 : 1; }
        json_free(s);
    }
}
/* review status | accept N | reject N | accept-all | reject-all | edit N TEXT | finish | cancel */
/* propose FILE.json: hand the open window my own list of edits ({"edits":[{find, replace, why, id?, category?, source?, annotation?}]}); they open as a review */
static int cmd_propose(int port, int argc, char **argv) {
    if (argc != 1) { fprintf(stderr, "usage: winmore propose FILE.json|-\n"); return 2; }
    sb_t in; sb_init(&in);
    FILE *f = !strcmp(argv[0], "-") ? stdin : fopen(argv[0], "r");
    if (!f) { fprintf(stderr, "winmore propose: cannot read %s\n", argv[0]); return 1; }
    char buf[8192]; size_t k; while ((k = fread(buf, 1, sizeof buf, f)) > 0) sb_put(&in, buf, k);
    if (f != stdin) fclose(f);
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"propose\""); jkey(&b, "json"); json_put_string(&b, in.s, in.len); sb_free(&in);
    if (strcmp(argv[0], "-")) {                                    /* the decisions are kept beside the proposals: FILE.json -> FILE.state.json */
        size_t l = strlen(argv[0]); char *sp = xmalloc(l + 16); snprintf(sp, l + 16, "%.*s.state.json", (int)(l > 5 && !strcmp(argv[0] + l - 5, ".json") ? l - 5 : l), argv[0]);
        char *rp = realpath(sp, NULL); if (!rp) { char *d = realpath(".", NULL); if (d) { if (sp[0] == '/') rp = xstrdup(sp); else { rp = xmalloc(strlen(d) + strlen(sp) + 2); sprintf(rp, "%s/%s", d, sp); } free(d); } }
        if (rp) { jopt(&b, "state", rp); free(rp); } free(sp);
    }
    sb_putc(&b, '}');
    jv *j = ask(port, &b, "propose"); if (!j) return 1;
    printf("%.0f edit(s), %.0f usable, %.0f change(s) to review\n", json_getnum(j, "edits", 0), json_getnum(j, "usable", 0), json_getnum(j, "changes", 0));
    json_free(j);
    return 0;
}
static void print_awaiting(const jv *j, int json) {          /* the changes the author has commented on and I have not answered */
    const jv *isl = json_get(j, "islands");
    for (size_t i = 0; isl && i < isl->n; i++) {
        const jv *it = isl->items[i]; if (!json_getbool(it, "awaiting", 0)) continue;
        const jv *th = json_get(it, "thread"); if (!th || !th->n) continue;
        const jv *last = th->items[th->n - 1];
        if (json) printf("{\"n\":%.0f,\"id\":\"%s\",\"comment\":\"%s\"}\n", json_getnum(it, "n", 0), json_gets(it, "id", NULL) ? json_gets(it, "id", NULL) : "", json_gets(last, "text", NULL));
        else printf("change %.0f%s%s%s: %s\n", json_getnum(it, "n", 0), json_gets(it, "id", NULL) ? " (" : "", json_gets(it, "id", NULL) ? json_gets(it, "id", NULL) : "", json_gets(it, "id", NULL) ? ")" : "", json_gets(last, "text", NULL));
    }
}
/* journal [--limit N] [--verify]: what changed the notes, when and by whom; --verify replays the whole journal and compares it with the notes as they are */
static int cmd_journal(int port, int argc, char **argv) {
    long limit = 0; int verify = 0;
    for (int i = 0; i < argc; i++) { if (!strcmp(argv[i], "--verify")) verify = 1; else if (!strcmp(argv[i], "--limit") && i + 1 < argc) limit = atol(argv[++i]); else { fprintf(stderr, "usage: winmore journal [--limit N] [--verify]\n"); return 2; } }
    sb_t b; sb_init(&b); sb_printf(&b, "{\"cmd\":\"journal\",\"limit\":%ld,\"verify\":%s}", limit, verify ? "true" : "false");
    jv *j = ask(port, &b, "journal"); if (!j) return 1;
    if (verify) { int m = json_getbool(j, "match", 0); printf("%s: the journal (%.0f entries) %s the notes as they are\n", m ? "ok" : "MISMATCH", json_getnum(j, "head", 0), m ? "replays to" : "does NOT replay to"); json_free(j); return m ? 0 : 1; }
    const jv *items = json_get(j, "items");
    for (size_t i = 0; items && i < items->n; i++) {
        const jv *it = items->items[i];
        printf("%.0f  %s  %-8s  %s %.0f  %s\n", json_getnum(it, "seq", 0), json_gets(it, "ts", NULL), json_gets(it, "who", NULL), json_gets(it, "table", NULL), json_getnum(it, "key", 0), json_gets(it, "op", NULL));
    }
    json_free(j);
    return 0;
}
static int cmd_review(int port, int argc, char **argv) {
    const char *act = argc > 0 ? argv[0] : "status"; long n = 0; const char *text = NULL;
    if (!strcmp(act, "wait")) {                                    /* wait [--json] [--timeout S]: until the author has a comment I have not answered, or the review ends */
        int json = 0; double tmo = 0;
        for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "--json")) json = 1; else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) tmo = atof(argv[++i]); else { fprintf(stderr, "usage: winmore review wait [--json] [--timeout S]\n"); return 2; } }
        double t0 = now_monotonic();
        for (;;) {
            jv *s = review_call(port, "status", 0, NULL); if (!s) return 1;
            const char *state = json_gets(s, "state", NULL);
            if (!state || strcmp(state, "ready")) { printf("%s\n", json ? "{\"state\":\"ended\"}" : "the review has ended"); json_free(s); return 0; }
            if (json_getnum(s, "awaiting", 0) > 0) { print_awaiting(s, json); json_free(s); return 0; }
            json_free(s);
            if (tmo > 0 && now_monotonic() - t0 > tmo) return 3;
            msleep(300);
        }
    }
    if (!strcmp(act, "comment") || !strcmp(act, "reply")) {        /* comment N TEXT | reply N [--say T] [--replace T] [--why T] [--edit K] */
        if (argc < 3 || !is_num(argv[1])) { fprintf(stderr, "usage: winmore review comment N TEXT | reply N [TEXT] [--replace T] [--why T] [--edit K]\n"); return 2; }
        sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"review\""); jopt(&b, "action", act); jkey(&b, "n"); json_put_number(&b, atof(argv[1]));
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--replace") && i + 1 < argc) jopt(&b, "replace", argv[++i]);
            else if (!strcmp(argv[i], "--why") && i + 1 < argc) jopt(&b, "why", argv[++i]);
            else if (!strcmp(argv[i], "--edit") && i + 1 < argc) { jkey(&b, "edit"); json_put_number(&b, atof(argv[++i])); }
            else if (!strcmp(argv[i], "--say") && i + 1 < argc) jopt(&b, "text", argv[++i]);
            else if (argv[i][0] != '-') jopt(&b, "text", argv[i]);
            else { sb_free(&b); fprintf(stderr, "winmore review: unknown argument %s\n", argv[i]); return 2; }
        }
        sb_putc(&b, '}');
        jv *j = ask(port, &b, "review"); if (!j) return 1; json_free(j);
        return 0;
    }
    if (!strcmp(act, "drop") || !strcmp(act, "undecide")) { if (argc < 2 || !is_num(argv[1])) { fprintf(stderr, "usage: winmore review drop N | undecide N\n"); return 2; } n = atol(argv[1]); jv *j = review_call(port, act, n, NULL); if (!j) return 1; json_free(j); return 0; }
    if (!strcmp(act, "accept") || !strcmp(act, "reject") || !strcmp(act, "edit")) {
        if (argc < 2 || !is_num(argv[1]) || (!strcmp(act, "edit") && argc < 3)) { fprintf(stderr, "usage: winmore review accept N | reject N | edit N TEXT\n"); return 2; }
        n = atol(argv[1]); if (argc > 2) text = argv[2];
    } else if (strcmp(act, "status") && strcmp(act, "accept-all") && strcmp(act, "reject-all") && strcmp(act, "finish") && strcmp(act, "cancel")) {
        fprintf(stderr, "usage: winmore review status | accept N | reject N | accept-all | reject-all | edit N TEXT | finish | cancel\n"); return 2;
    }
    jv *j = review_call(port, act, n, text); if (!j) return 1;
    if (!strcmp(act, "status")) print_review(j);
    else if (!strcmp(act, "finish")) {
        printf("accepted %.0f, rejected %.0f, pending %.0f; %s%s\n", json_getnum(j, "accepted", 0), json_getnum(j, "rejected", 0), json_getnum(j, "pending", 0),
               json_gets(j, "note", NULL), json_gets(j, "commit", NULL) ? " " : "");
        if (json_gets(j, "commit", NULL)) printf("commit %s\n", json_gets(j, "commit", NULL));
    }
    json_free(j);
    return 0;
}
static int cmd_backend(int port, int argc, char **argv) {
    if (argc != 1 || (strcmp(argv[0], "claude") && strcmp(argv[0], "api"))) { fprintf(stderr, "usage: winmore backend claude|api\n"); return 2; }
    sb_t b; sb_init(&b); sb_puts(&b, "{\"cmd\":\"backend\""); jopt(&b, "value", argv[0]); sb_putc(&b, '}');
    jv *j = ask(port, &b, "backend"); if (!j) return 1; json_free(j);
    return 0;
}

static int cmd_status(int port, int argc, char **argv) {
    int json = 0, text = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) json = 1; else if (!strcmp(argv[i], "--text")) text = 1;
        else { fprintf(stderr, "winmore status: unknown argument %s\n", argv[i]); return 2; }
    }
    ensure_server(port, 0);
    char *r = NULL; size_t rl = 0;
    if (http_do(port, "GET", "/status", NULL, 0, 10.0, &r, &rl) != 200) { fprintf(stderr, "winmore: no status\n"); free(r); return 1; }
    if (json) { printf("%s\n", r); free(r); return 0; }
    jv *j = json_parse(r, rl); free(r);
    const jv *v = json_get(j, "view");
    if (json_getnum(j, "clients", 0) < 1) { puts("no window connected"); json_free(j); return 0; }
    const char *name = json_gets(v, "name", NULL); if (!name) name = json_gets(j, "name", NULL);
    double total = json_getnum(v, "total", 0), bottom = json_getnum(v, "bottom", 0);
    int pct = total > 0 ? (int)(100.0 * bottom / total + 0.5) : 0;
    printf("%s: lines %.0f-%.0f of %.0f (%d%%)%s\n", name ? name : "", json_getnum(v, "top", 0), bottom, total, pct,
           json_getbool(v, "atEnd", 0) ? "  [END]" : "");
    const char *search = json_gets(v, "search", NULL);
    if (search) printf("search /%s: %.0f line(s); current line %.0f\n", search, json_getnum(v, "matchLines", 0), json_getnum(v, "curLine", 0));
    const char *theme = json_gets(v, "theme", NULL);
    printf("window %.0fx%.0fpx  numbers=%s wrap=%s theme=%s\n", json_getnum(v, "width", 0), json_getnum(v, "height", 0),
           json_getbool(v, "numbers", 0) ? "true" : "false", json_getbool(v, "wrap", 0) ? "true" : "false", theme ? theme : "");
    if (text) {
        puts("--- visible ---");
        const jv *vis = json_get(v, "visible");
        if (vis && vis->t == J_ARR) for (size_t i = 0; i < vis->n; i++) if (vis->items[i]->t == J_STR) printf("%s\n", vis->items[i]->str);
    }
    json_free(j);
    return 0;
}

static int cmd_wait(int port, int argc, char **argv) {
    double timeout = 86400;
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeout = atof(argv[++i]);
        else { fprintf(stderr, "winmore wait: unknown argument %s\n", argv[i]); return 2; }
    }
    ensure_server(port, 0);
    long since = status_num(port, "seq");
    char path[128]; snprintf(path, sizeof path, "/wait?since=%ld&timeout=%g", since, timeout);
    char *r = NULL; size_t rl = 0;
    int code = http_do(port, "GET", path, NULL, 0, timeout + 30, &r, &rl);
    if (code != 200) { fprintf(stderr, "winmore wait: no answer from the server\n"); free(r); return 1; }
    jv *j = json_parse(r, rl); free(r);
    int to = json_getbool(j, "timeout", 1);
    const char *ev = json_gets(j, "event", NULL);
    puts(to || !ev ? "timeout" : ev);
    json_free(j);
    return to ? 1 : 0;
}

int client_main(int port, int explicit_port, int argc, char **argv) {
    if (argc < 1) { usage(stderr); return 2; }
    const char *cmd = argv[0];
    int ac = argc - 1; char **av = argv + 1;
    sb_t b;

    if (!strcmp(cmd, "help")) { usage(stdout); return 0; }
    if (!strcmp(cmd, "ssh")) return remote_ssh_main(ac, av);              /* these two do not talk to a server of their own */
    if (!strcmp(cmd, "relay")) return remote_relay_main(ac, av);
    int stop_all = !strcmp(cmd, "stop") && ac > 0 && (!strcmp(av[0], "--all") || (ac > 1 && !strcmp(av[1], "--all")));
    if (!strcmp(cmd, "windows") || !strcmp(cmd, "list")) {
        int ports[64], n = list_servers(ports, 64);
        if (!n) { puts("no windows open"); return 0; }
        print_windows(stdout, ports, n, 0);
        return 0;
    }
    if (!explicit_port) {
        int own = !strcmp(cmd, "open") || !strcmp(cmd, "ask") || stop_all;
        if (!strcmp(cmd, "serve") || !strcmp(cmd, "start")) port = default_port();
        else if (!own) { int p = resolve_port(); if (p == 0) return 1; if (p < 0) return 2; port = p; }
    }
    if (!strcmp(cmd, "serve")) {
        double idle = 0;
        for (int i = 0; i + 1 < ac; i++) if (!strcmp(av[i], "--exit-when-idle")) idle = atof(av[i + 1]);
        return server_run(port, idle);
    }
    if (!strcmp(cmd, "start")) { ensure_server(port, 0); printf("winmore server on port %d\n", port); return 0; }
    if (!strcmp(cmd, "stop")) {
        int force = 0; for (int i = 0; i < ac; i++) if (!strcmp(av[i], "--force")) force = 1;
        int ports[64], n = 0, refused = 0;
        if (stop_all) n = list_servers(ports, 64); else { ports[0] = port; n = 1; }
        for (int i = 0; i < n; i++) {
            if (!server_alive(ports[i])) continue;
            char *r = NULL; size_t rl = 0;
            const char *body = force ? "{\"cmd\":\"stop\",\"force\":true}" : "{\"cmd\":\"stop\"}";
            http_do(ports[i], "POST", "/cmd", body, strlen(body), 5.0, &r, &rl);
            jv *j = json_parse(r ? r : "", r ? rl : 0); free(r);
            if (j && !json_getbool(j, "ok", 1)) { const char *e = json_gets(j, "error", NULL); fprintf(stderr, "winmore stop (port %d): %s\n", ports[i], e ? e : "refused"); refused = 1; }
            json_free(j);
        }
        return refused ? 1 : 0;
    }
    if (!strcmp(cmd, "open")) return cmd_open(port, explicit_port, ac, av);
    if (!strcmp(cmd, "ask")) return cmd_ask(port, explicit_port, ac, av);
    if (!strcmp(cmd, "answers")) return cmd_answers(port, ac, av);
    if (!strcmp(cmd, "status")) return cmd_status(port, ac, av);
    if (!strcmp(cmd, "history")) return cmd_history(port);
    if (!strcmp(cmd, "revise")) return cmd_revise(port, ac, av);
    if (!strcmp(cmd, "propose")) return cmd_propose(port, ac, av);
    if (!strcmp(cmd, "journal")) return cmd_journal(port, ac, av);
    if (!strcmp(cmd, "review")) return cmd_review(port, ac, av);
    if (!strcmp(cmd, "backend")) return cmd_backend(port, ac, av);
    if (!strcmp(cmd, "annotate")) return cmd_annotate(port, ac, av);
    if (!strcmp(cmd, "annotations")) return cmd_annotations(port, ac, av);
    if (!strcmp(cmd, "unannotate")) return cmd_unannotate(port, ac, av);
    if (!strcmp(cmd, "filter")) return cmd_filter(port, ac, av);
    if (!strcmp(cmd, "edit") || !strcmp(cmd, "undo") || !strcmp(cmd, "redo") || !strcmp(cmd, "write") || !strcmp(cmd, "revert")) return cmd_edit(port, cmd, ac, av);
    if (!strcmp(cmd, "wait")) return cmd_wait(port, ac, av);
    if (!strcmp(cmd, "window")) {
        int windowed = ac > 0 && !strcmp(av[0], "--windowed");
        ensure_server(port, 0);
        return ensure_window(port, windowed) ? 0 : 1;
    }
    if (!strcmp(cmd, "type")) {                            /* winmore type [--commit] TEXT: fill the open bottom panel (and apply it) */
        int commit = ac > 0 && !strcmp(av[0], "--commit");
        if (ac < 1 + commit) { fprintf(stderr, "usage: winmore type [--commit] TEXT\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"type\""); jopt(&b, "text", av[commit]); if (commit) sb_puts(&b, ",\"commit\":true"); sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "ex")) {                              /* winmore ex COMMAND: run an ex command (s/a/b/g, 5, w ...) in the window */
        if (ac < 1) { fprintf(stderr, "usage: winmore ex COMMAND\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"ex\""); jopt(&b, "text", av[0]); sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "goto")) {
        if (ac != 1) { fprintf(stderr, "usage: winmore goto LINE|N%%|top|bottom\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"goto\"");
        size_t l = strlen(av[0]);
        if (!strcasecmp(av[0], "top") || !strcasecmp(av[0], "bottom")) { for (char *p = av[0]; *p; p++) *p = (char)((*p >= 'A' && *p <= 'Z') ? *p + 32 : *p); jopt(&b, "where", av[0]); }
        else if (l > 1 && av[0][l - 1] == '%') { jkey(&b, "percent"); json_put_number(&b, atof(av[0])); }
        else if (is_num(av[0])) { jkey(&b, "line"); json_put_number(&b, atof(av[0])); }
        else { sb_free(&b); fprintf(stderr, "winmore goto: not a line, percentage, top or bottom: %s\n", av[0]); return 2; }
        sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "scroll")) {
        int page = 0; const char *n = NULL;
        for (int i = 0; i < ac; i++) { if (!strcmp(av[i], "-p") || !strcmp(av[i], "--page")) page = 1; else if (is_num(av[i]) && !n) n = av[i]; else { fprintf(stderr, "usage: winmore scroll [-p] N\n"); return 2; } }
        if (!n) { fprintf(stderr, "usage: winmore scroll [-p] N\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"scroll\",\"n\":"); json_put_number(&b, atof(n)); sb_printf(&b, ",\"page\":%s}", page ? "true" : "false");
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "search")) {
        int back = 0; const char *pat = NULL;
        for (int i = 0; i < ac; i++) { if (!strcmp(av[i], "-b") || !strcmp(av[i], "--backward")) back = 1; else if (!pat) pat = av[i]; else { fprintf(stderr, "usage: winmore search [-b] PATTERN\n"); return 2; } }
        if (!pat) { fprintf(stderr, "usage: winmore search [-b] PATTERN\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"search\""); jopt(&b, "pattern", pat); sb_printf(&b, ",\"backward\":%s}", back ? "true" : "false");
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "mark")) {
        if (ac < 1 || ac > 2) { fprintf(stderr, "usage: winmore mark A[-B] [COLOR]\n"); return 2; }
        long lo = atol(av[0]), hi = lo; const char *dash = strchr(av[0], '-');
        if (dash && dash[1]) hi = atol(dash + 1);
        sb_init(&b); sb_printf(&b, "{\"cmd\":\"mark\",\"a\":%ld,\"b\":%ld", lo, hi); jopt(&b, "color", ac > 1 ? av[1] : NULL); sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "hl")) {
        if (ac < 1 || ac > 2) { fprintf(stderr, "usage: winmore hl PATTERN [COLOR]\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"hl\""); jopt(&b, "pattern", av[0]); jopt(&b, "color", ac > 1 ? av[1] : NULL); sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "key")) {
        if (ac < 1) { fprintf(stderr, "usage: winmore key KEY...\n"); return 2; }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"key\",\"keys\":[");
        for (int i = 0; i < ac; i++) {
            const char *k = av[i];
            for (int j = 0; KEYNAMES[j].name; j++) if (!strcasecmp(k, KEYNAMES[j].name)) { k = KEYNAMES[j].key; break; }
            if (i) sb_putc(&b, ',');
            json_put_string(&b, k, strlen(k));
        }
        sb_puts(&b, "]}");
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "config")) {
        const char *theme = NULL, *font = NULL; long size = 0; int numbers = -1, wrap = -1, markdown = -1;
        for (int i = 0; i < ac; i++) {
            if (!strcmp(av[i], "--theme") && i + 1 < ac) theme = av[++i];
            else if (!strcmp(av[i], "--font") && i + 1 < ac) font = av[++i];
            else if (!strcmp(av[i], "--size") && i + 1 < ac) size = atol(av[++i]);
            else if (!strcmp(av[i], "--numbers")) numbers = 1; else if (!strcmp(av[i], "--no-numbers")) numbers = 0;
            else if (!strcmp(av[i], "--wrap")) wrap = 1; else if (!strcmp(av[i], "--chop")) wrap = 0;
            else if (!strcmp(av[i], "--markdown")) markdown = 1; else if (!strcmp(av[i], "--no-markdown")) markdown = 0;
            else { fprintf(stderr, "winmore config: unknown argument %s\n", av[i]); return 2; }
        }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"config\"");
        if (theme) jopt(&b, "theme", theme);
        if (font) jopt(&b, "font", font);
        if (size > 0) { jkey(&b, "size"); sb_printf(&b, "%ld", size); }
        if (numbers >= 0) { jkey(&b, "numbers"); sb_puts(&b, numbers ? "true" : "false"); }
        if (wrap >= 0) { jkey(&b, "wrap"); sb_puts(&b, wrap ? "true" : "false"); }
        if (markdown >= 0) { jkey(&b, "markdown"); sb_puts(&b, markdown ? "true" : "false"); }
        sb_putc(&b, '}');
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "flash")) {
        if (ac < 1) { fprintf(stderr, "usage: winmore flash TEXT\n"); return 2; }
        sb_t t; sb_init(&t);
        for (int i = 0; i < ac; i++) { if (i) sb_putc(&t, ' '); sb_puts(&t, av[i]); }
        sb_init(&b); sb_puts(&b, "{\"cmd\":\"flash\""); jopt(&b, "text", t.s); sb_putc(&b, '}'); sb_free(&t);
        return send_cmd(port, &b, NULL);
    }
    if (!strcmp(cmd, "next") || !strcmp(cmd, "prev") || !strcmp(cmd, "clear") || !strcmp(cmd, "unmark") || !strcmp(cmd, "unhl") || !strcmp(cmd, "close"))
        return simple_cmd(port, cmd);

    fprintf(stderr, "winmore: unknown command: %s\n", cmd);
    usage(stderr);
    return 2;
}
