#ifndef CODEFUN_RT_H
#define CODEFUN_RT_H
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#ifndef __USE_MINGW_ANSI_STDIO
#define __USE_MINGW_ANSI_STDIO 1
#endif
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <math.h>
#if defined(__unix__) || defined(__APPLE__)
#define W_POSIX 1
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#endif
#if defined(W_POSIX) && !defined(CODEFUN_NO_FIBERS)
#define W_FIBERS 1
#include <ucontext.h>
/* the context routines are deprecated on macos (and by posix, which obsoleted them) but they are the
 * only portable way to run a task on its own stack, so they are used on purpose and wrapped once here:
 * a build with -Wall -Wextra must stay quiet whatever the system header says about them */
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
static int w_uc_get(ucontext_t *u) { return getcontext(u); }
static void w_uc_swap(ucontext_t *o, ucontext_t *n) { swapcontext(o, n); }
static void w_uc_make(ucontext_t *u, void (*fn)(void)) { makecontext(u, fn, 0); }
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif
#if defined(__APPLE__) && defined(__clang__)
/* the sdk deprecates the fibre api, and this file is one translation unit with the program it serves:
 * keep that one class of warning from reaching a program that is built with -Wall */
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600     /* condition variables for channels */
#endif
#include <windows.h>
#endif
#if !defined(_Thread_local)
#define _Thread_local __thread
#endif

#if defined(__GNUC__) || defined(__clang__)
#define W_NORETURN __attribute__((noreturn))
#define W_UNLIKELY(x) __builtin_expect(!!(x), 0)
#else
#define W_NORETURN
#define W_UNLIKELY(x) (x)
#endif

typedef struct { char *p; int64_t len, cap; } w_str;

static const char *const *w_filetab;
static int64_t w_mem_used, w_mem_peak, w_mem_max = (int64_t)512 << 20;
static _Thread_local int64_t w_depth;
static int64_t w_depth_max = 20000;
static int64_t w_out_used, w_out_max = (int64_t)64 << 20;
static int64_t w_file_used, w_file_max = (int64_t)16 << 20;

#ifdef _WIN32
static CRITICAL_SECTION w_lockobj;
static int w_lock_ready;
static void w_lock(void) { if (w_lock_ready) EnterCriticalSection(&w_lockobj); }
static void w_unlock(void) { if (w_lock_ready) LeaveCriticalSection(&w_lockobj); }
#else
static pthread_mutex_t w_lockobj = PTHREAD_MUTEX_INITIALIZER;
static void w_lock(void) { pthread_mutex_lock(&w_lockobj); }
static void w_unlock(void) { pthread_mutex_unlock(&w_lockobj); }
#endif


W_NORETURN static void w_panic(int32_t loc, const char *fmt, ...) {
    char msg[2048];
    int n;
    va_list ap;
    fflush(stdout);
    n = snprintf(msg, sizeof msg, "codefun: runtime error: ");
    va_start(ap, fmt);
    n += vsnprintf(msg + n, sizeof msg - (size_t)n, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof msg - 1) n = (int)sizeof msg - 1;
    if (loc != 0 && w_filetab) {
        const char *path = w_filetab[(uint32_t)loc >> 20];
        if (path) n += snprintf(msg + n, sizeof msg - (size_t)n, "\n  --> %s:%d", path, (int)((uint32_t)loc & 0xFFFFF));
        if (n > (int)sizeof msg - 1) n = (int)sizeof msg - 1;
    }
    msg[n++] = '\n';
    fwrite(msg, 1, (size_t)n, stderr);
    fflush(stderr);
    exit(101);
}
#define w_unreachable() w_panic(0, "unreachable code reached")
W_NORETURN static void w_overflow(int32_t loc) { w_panic(loc, "integer overflow"); }
W_NORETURN static void w_stack_overflow(int32_t loc) { w_panic(loc, "stack depth limit exceeded (limit %lld frames)", (long long)w_depth_max); }
static int64_t w_threads_live;
#define W_MAX_THREADS 1024
static void w_threads_add(int32_t loc) {
    w_lock();
    if (w_threads_live >= W_MAX_THREADS) {
        w_unlock();
        w_panic(loc, "too many threads at once (limit %d live threads)", W_MAX_THREADS);
    }
    w_threads_live++;
    w_unlock();
}
static void w_threads_done(void) {
    w_lock();
    if (w_threads_live > 0) w_threads_live--;
    w_unlock();
}
#ifdef _WIN32
typedef struct { void *(*fn)(void *); void *arg; void *res; } w_thrbox;
typedef struct { HANDLE h; w_thrbox *box; } w_thread;
static DWORD WINAPI w_thr_main(LPVOID p) {
    w_thrbox *b = (w_thrbox *)p;
    b->res = b->fn(b->arg);
    return 0;
}
static w_thread w_thread_spawn(void *(*fn)(void *), void *arg, int32_t loc) {
    w_thread t;
    w_threads_add(loc);
    t.box = (w_thrbox *)calloc(1, sizeof *t.box);
    if (!t.box) w_panic(loc, "out of memory");
    t.box->fn = fn; t.box->arg = arg;
    t.h = CreateThread(NULL, 0, w_thr_main, t.box, 0, NULL);
    if (!t.h) { free(t.box); w_panic(loc, "cannot create a thread"); }
    return t;
}
static void *w_thread_join(w_thread t, int32_t loc) {
    void *res;
    if (!t.h) return NULL;
    if (WaitForSingleObject(t.h, INFINITE) != WAIT_OBJECT_0) w_panic(loc, "cannot wait for a thread");
    res = t.box ? t.box->res : NULL;
    free(t.box);
    CloseHandle(t.h);
    w_threads_done();
    return res;
}
static void w_thread_detach(w_thread t) {
    if (t.h) CloseHandle(t.h);
    if (t.box) free(t.box);
    w_threads_done();
}
#else
typedef struct { pthread_t t; } w_thread;
typedef struct { void *(*fn)(void *); void *arg; } w_job;
static void *w_thr_start(void *p) {
    w_job j = *(w_job *)p;
    free(p);
    static _Thread_local char alt[1 << 16];
    stack_t ss, old;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = alt; ss.ss_size = sizeof alt;
    int stacked = sigaltstack(&ss, &old) == 0;
    void *r = j.fn(j.arg);
    if (stacked) sigaltstack(&old, NULL);
    return r;
}
static w_thread w_thread_spawn(void *(*fn)(void *), void *arg, int32_t loc) {
    w_thread t;
    w_threads_add(loc);
    w_job *j = (w_job *)malloc(sizeof *j);
    if (!j) { w_threads_done(); w_panic(loc, "out of memory"); }
    j->fn = fn; j->arg = arg;
    if (pthread_create(&t.t, NULL, w_thr_start, j) != 0) {
        free(j);
        w_threads_done();
        w_panic(loc, "cannot create a thread");
    }
    return t;
}
static void *w_thread_join(w_thread t, int32_t loc) {
    void *res = NULL;
    if (pthread_join(t.t, &res) != 0) w_panic(loc, "cannot wait for a thread");
    w_threads_done();
    return res;
}
static void w_thread_detach(w_thread t) { pthread_detach(t.t); w_threads_done(); }
#endif

static void *w_alloc(int64_t n, int32_t loc) {
    void *p;
    if (n <= 0) return NULL;
    w_lock();
    if (n > w_mem_max - w_mem_used) { w_unlock(); w_panic(loc, "memory limit exceeded (limit %lld MB)", (long long)(w_mem_max >> 20)); }
    p = malloc((size_t)n);
    if (!p) { w_unlock(); w_panic(loc, "out of memory"); }
    w_mem_used += n;
    if (w_mem_used > w_mem_peak) w_mem_peak = w_mem_used;
    w_unlock();
    return p;
}
static void *w_realloc(void *p, int64_t oldn, int64_t newn, int32_t loc) {
    void *q;
    w_lock();
    if (newn - oldn > w_mem_max - w_mem_used) { w_unlock(); w_panic(loc, "memory limit exceeded (limit %lld MB)", (long long)(w_mem_max >> 20)); }
    q = realloc(p, (size_t)newn);
    if (!q) { w_unlock(); w_panic(loc, "out of memory"); }
    w_mem_used += newn - oldn;
    if (w_mem_used > w_mem_peak) w_mem_peak = w_mem_used;
    w_unlock();
    return q;
}
static void w_free(void *p, int64_t n) {
    if (!p) return;
    free(p);
    w_lock();
    w_mem_used -= n;
    w_unlock();
}
static void *w_grow(void *p, int64_t *cap, int64_t esz, int32_t loc) {
    int64_t nc = *cap ? *cap * 2 : 4;
    if (nc > INT64_MAX / esz) w_panic(loc, "list too large");
    void *q = w_realloc(p, *cap * esz, nc * esz, loc);
    *cap = nc;
    return q;
}

static inline int64_t w_add(int64_t a, int64_t b, int32_t loc) {
#if defined(__GNUC__) || defined(__clang__)
    int64_t r;
    if (W_UNLIKELY(__builtin_add_overflow(a, b, &r))) w_overflow(loc);
    return r;
#else
    if (W_UNLIKELY((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))) w_overflow(loc);
    return a + b;
#endif
}
static inline int64_t w_sub(int64_t a, int64_t b, int32_t loc) {
#if defined(__GNUC__) || defined(__clang__)
    int64_t r;
    if (W_UNLIKELY(__builtin_sub_overflow(a, b, &r))) w_overflow(loc);
    return r;
#else
    if (W_UNLIKELY((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b))) w_overflow(loc);
    return a - b;
#endif
}
static inline int64_t w_mul(int64_t a, int64_t b, int32_t loc) {
#if defined(__GNUC__) || defined(__clang__)
    int64_t r;
    if (W_UNLIKELY(__builtin_mul_overflow(a, b, &r))) w_overflow(loc);
    return r;
#else
    if (a != 0 && b != 0) {
        if (a > 0 ? (b > 0 ? a > INT64_MAX / b : b < INT64_MIN / a) : (b > 0 ? a < INT64_MIN / b : b < INT64_MAX / a)) w_overflow(loc);
    }
    return a * b;
#endif
}
static inline int64_t w_div(int64_t a, int64_t b, int32_t loc) {
    if (W_UNLIKELY(b == 0)) w_panic(loc, "division by zero");
    if (W_UNLIKELY(a == INT64_MIN && b == -1)) w_overflow(loc);
    return a / b;
}
static inline int64_t w_rem(int64_t a, int64_t b, int32_t loc) {
    if (W_UNLIKELY(b == 0)) w_panic(loc, "remainder by zero");
    if (W_UNLIKELY(a == INT64_MIN && b == -1)) w_overflow(loc);
    return a % b;
}
static inline int64_t w_neg(int64_t a, int32_t loc) {
    if (W_UNLIKELY(a == INT64_MIN)) w_overflow(loc);
    return -a;
}
static inline int64_t w_abs(int64_t a, int32_t loc) { return a < 0 ? w_neg(a, loc) : a; }
static inline int64_t w_wadd(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
static inline int64_t w_wsub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int64_t w_wmul(int64_t a, int64_t b) { return (int64_t)((uint64_t)a * (uint64_t)b); }
static inline int64_t w_min(int64_t a, int64_t b) { return a < b ? a : b; }
static inline int64_t w_max(int64_t a, int64_t b) { return a > b ? a : b; }
static inline int64_t w_f2i(double v, int32_t loc) {
    if (!(v >= -9223372036854775808.0 && v < 9223372036854775808.0)) w_panic(loc, "float to int conversion out of range");
    return (int64_t)v;
}
W_NORETURN static void w_oob(int64_t i, int64_t n, int32_t loc) {
    w_panic(loc, "index out of bounds: the index is %lld but the length is %lld", (long long)i, (long long)n);
}
static inline int64_t w_chk(int64_t i, int64_t n, int32_t loc) {
    if (W_UNLIKELY((uint64_t)i >= (uint64_t)n)) w_oob(i, n, loc);
    return i;
}

static void w_out(const char *s, int64_t n) {
    w_lock();
    w_out_used += n;
    if (w_out_used > w_out_max) {
        w_unlock();
        fflush(stdout);
        w_panic(0, "output limit exceeded (limit %lld MB)", (long long)(w_out_max >> 20));
    }
    if (fwrite(s, 1, (size_t)n, stdout) != (size_t)n) {
        w_unlock();
        w_panic(0, "cannot write to standard output: %s", strerror(errno));
    }
    w_unlock();
}
static int w_fmt_double(char *b, size_t cap, double v) {
    if (v != v) return snprintf(b, cap, "nan");
    if (v > 1.7976931348623157e308) return snprintf(b, cap, "inf");
    if (v < -1.7976931348623157e308) return snprintf(b, cap, "-inf");
    int n = 0;
    for (int prec = 15; prec <= 17; prec++) {
        n = snprintf(b, cap, "%.*g", prec, v);
        if (strtod(b, NULL) == v) break;
    }
    if (!strpbrk(b, ".e")) { b[n++] = '.'; b[n++] = '0'; b[n] = 0; }
    return n;
}
static void w_print_int(int64_t v) { char b[32]; int n = snprintf(b, sizeof b, "%lld", (long long)v); w_out(b, n); }
static void w_print_float(double v) { char b[48]; int n = w_fmt_double(b, sizeof b, v); w_out(b, n); }

/* calls into C (`extern fn`, needs `permit ffi`). the symbol of an extern is named with an asm label
 * so it cannot clash with a header, macOS puts an underscore in front of C symbols */
#ifdef __APPLE__
#define W_SYM(s) "_" s
#else
#define W_SYM(s) s
#endif
static int w_to_cint(int32_t loc, int64_t v) {
    if (v < -2147483648LL || v > 2147483647LL) w_panic(loc, "value %lld does not fit a C int", (long long)v);
    return (int)v;
}
/* A NUL-terminated copy stays valid through the call; at most 16 strings are live. */
static _Thread_local char *w_cstr_ring[16];
static _Thread_local int64_t w_cstr_sizes[16];
static _Thread_local unsigned w_cstr_next;
static void w_cstr_cleanup(void) {
    for (int i = 0; i < 16; i++) {
        w_free(w_cstr_ring[i], w_cstr_sizes[i]);
        w_cstr_ring[i] = NULL;
        w_cstr_sizes[i] = 0;
    }
}
static const char *w_cstr(int32_t loc, const w_str *s) {
    if (s->len > ((int64_t)1 << 24)) w_panic(loc, "a string passed to C is too long (limit 16 MB)");
    if (s->len > 0 && memchr(s->p, 0, (size_t)s->len)) w_panic(loc, "a string passed to C cannot contain a zero byte");
    unsigned slot = w_cstr_next++ % 16;
    w_free(w_cstr_ring[slot], w_cstr_sizes[slot]);
    w_cstr_ring[slot] = (char *)w_alloc(s->len + 1, loc);
    w_cstr_sizes[slot] = s->len + 1;
    char *b = w_cstr_ring[slot];
    if (s->len > 0) memcpy(b, s->p, (size_t)s->len);
    b[s->len] = 0;
    return b;
}
static void w_print_bool(bool v) { if (v) w_out("true", 4); else w_out("false", 5); }
static void w_print_str(const w_str *s) { w_out(s->p ? s->p : "", s->len); }
static void w_print_sep(void) { w_out(" ", 1); }
static void w_print_nl(void) { w_out("\n", 1); }

static w_str w_str_from(const char *s, int64_t n, int32_t loc) {
    w_str r = {0, 0, 0};
    if (n > 0) { r.p = (char *)w_alloc(n, loc); memcpy(r.p, s, (size_t)n); r.len = r.cap = n; }
    return r;
}
static void w_str_drop(w_str *s) { w_free(s->p, s->cap); s->p = NULL; s->len = s->cap = 0; }
static w_str w_str_clone(const w_str *s, int32_t loc) { return w_str_from(s->p, s->len, loc); }
static w_str w_concat(const w_str *a, const w_str *b, int32_t loc) {
    w_str r = {0, 0, 0};
    if (a->len > INT64_MAX - b->len) w_panic(loc, "string too large");
    int64_t n = a->len + b->len;
    if (n > 0) {
        r.p = (char *)w_alloc(n, loc);
        if (a->len) memcpy(r.p, a->p, (size_t)a->len);
        if (b->len) memcpy(r.p + a->len, b->p, (size_t)b->len);
        r.len = r.cap = n;
    }
    return r;
}
static void w_str_append(w_str *s, const w_str *t, int32_t loc) {
    if (t->len == 0) return;
    if (s->len > INT64_MAX - t->len) w_panic(loc, "string too large");
    int64_t n = s->len + t->len;
    if (n > s->cap) {
        int64_t nc = s->cap > INT64_MAX / 2 ? n : s->cap * 2;
        if (nc < n) nc = n;
        if (nc < 16) nc = 16;
        s->p = (char *)w_realloc(s->p, s->cap, nc, loc);
        s->cap = nc;
    }
    memcpy(s->p + s->len, t->p, (size_t)t->len);
    s->len = n;
}
static bool w_str_eq(const w_str *a, const w_str *b) {
    return a->len == b->len && (a->len == 0 || memcmp(a->p, b->p, (size_t)a->len) == 0);
}
static w_str w_i2s(int64_t v, int32_t loc) { char b[32]; int n = snprintf(b, sizeof b, "%lld", (long long)v); return w_str_from(b, n, loc); }
static w_str w_f2s(double v, int32_t loc) { char b[48]; int n = w_fmt_double(b, sizeof b, v); return w_str_from(b, n, loc); }
static w_str w_b2s(bool v, int32_t loc) { return v ? w_str_from("true", 4, loc) : w_str_from("false", 5, loc); }
static int64_t w_char_at(const w_str *s, int64_t i, int32_t loc) {
    if (W_UNLIKELY((uint64_t)i >= (uint64_t)s->len)) w_oob(i, s->len, loc);
    return (unsigned char)s->p[i];
}
static w_str w_substr(const w_str *s, int64_t a, int64_t b, int32_t loc) {
    if (a < 0 || b < a || b > s->len) w_panic(loc, "substring range %lld..%lld is outside a string of length %lld", (long long)a, (long long)b, (long long)s->len);
    return w_str_from(s->p + a, b - a, loc);
}

static const char **w_perm[2];
static int w_nperm[2];
static void w_allow(int kind, const char *prefix) {
    const char **p = (const char **)realloc((void *)w_perm[kind], sizeof *p * (size_t)(w_nperm[kind] + 1));
    if (!p) { fputs("codefun: runtime error: out of memory\n", stderr); exit(101); }
    w_perm[kind] = p;
    p[w_nperm[kind]++] = prefix;
}
/* trailing / covers the tree, otherwise only files in that dir */
static int w_covers(const char *prefix, const char *path) {
    size_t n = strlen(prefix);
    if (n == 0 || strncmp(path, prefix, n) != 0) return 0;
    return prefix[n - 1] == '/' || strchr(path + n, '/') == NULL;
}
#ifdef _WIN32
#include "codefun_win.h"
#elif defined(W_POSIX)
/* text check isnt enough since fopen follows symlinks */
static int w_resolve(const char *path, char *out, size_t cap) {
    char *r = realpath(path, NULL);
    if (r) { int k = snprintf(out, cap, "%s", r); free(r); return k >= 0 && (size_t)k < cap; }
    struct stat st;
    if (lstat(path, &st) == 0) return 0;
    const char *slash = strrchr(path, '/');
    char dir[4096];
    size_t n = slash ? (size_t)(slash - path) : 0;
    if (n >= sizeof dir) return 0;
    if (!slash) strcpy(dir, ".");
    else if (n == 0) strcpy(dir, "/");
    else { memcpy(dir, path, n); dir[n] = 0; }
    r = realpath(dir, NULL);
    if (!r) return 0;
    int k = snprintf(out, cap, "%s/%s", strcmp(r, "/") ? r : "", slash ? slash + 1 : path);
    free(r);
    return k >= 0 && (size_t)k < cap;
}
static int w_real_covers(const char *prefix, const char *real) {
    const char *slash = strrchr(prefix, '/');
    const char *name = slash ? slash + 1 : prefix;
    char dir[4096], canon[8192];
    size_t n = slash ? (size_t)(slash - prefix) : 0;
    if (n >= sizeof dir) return 0;
    if (!slash) strcpy(dir, ".");
    else if (n == 0) strcpy(dir, "/");
    else { memcpy(dir, prefix, n); dir[n] = 0; }
    char *r = realpath(dir, NULL);
    if (!r) return 0;
    snprintf(canon, sizeof canon, "%s/%s", strcmp(r, "/") ? r : "", name);
    free(r);
    return w_covers(canon, real);
}
static int w_present(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0;
}
#else
#error "codefun supports linux, macos and windows"
#endif
static void w_path(const w_str *p, int kind, char *buf, size_t cap, int32_t loc) {
    if (p->len <= 0 || (size_t)p->len >= cap) w_panic(loc, "invalid file path");
    memcpy(buf, p->p, (size_t)p->len);
    buf[p->len] = 0;
    if (strlen(buf) != (size_t)p->len) w_panic(loc, "invalid file path");
    int ok = strstr(buf, "..") == NULL;
#ifdef _WIN32
    ok = ok && w_plain(buf);
#endif
    if (ok) {
        ok = 0;
        for (int i = 0; i < w_nperm[kind]; i++) {
            if (w_covers(w_perm[kind][i], buf)) { ok = 1; break; }
        }
    }
    if (!ok) w_panic(loc, "permission denied: `%s` is outside the permitted %s locations", buf, kind ? "fs_write" : "fs_read");
}
/* check where the path really lands, 0 if it cant resolve */
static int w_target(const char *buf, int kind, char *real, size_t cap, int32_t loc) {
    if (!w_resolve(buf, real, cap)) {
        if (w_present(buf)) w_panic(loc, "permission denied: `%s` is a symlink that cannot be resolved", buf);
        return 0;
    }
    int ok = 0;
    for (int i = 0; i < w_nperm[kind] && !ok; i++) ok = w_real_covers(w_perm[kind][i], real);
    if (!ok) w_panic(loc, "permission denied: `%s` resolves (through a symlink) to `%s`, outside the permitted locations", buf, real);
    return 1;
}
static w_str w_read_file(const w_str *path, int32_t loc) {
    char buf[4096], real[8192];
    w_path(path, 0, buf, sizeof buf, loc);
    if (!w_target(buf, 0, real, sizeof real, loc)) w_panic(loc, "cannot open `%s` for reading", buf);
    int64_t hint = 0;
#ifdef W_POSIX
    /* nonblock so a fifo cant hang us */
    int fd = open(real, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0) w_panic(loc, "cannot open `%s` for reading", buf);
    if (S_ISDIR(st.st_mode)) w_panic(loc, "cannot read `%s`: it is a directory", buf);
    if (!S_ISREG(st.st_mode) && !S_ISCHR(st.st_mode)) w_panic(loc, "cannot read `%s`: not a regular file", buf);
    if (S_ISREG(st.st_mode)) hint = (int64_t)st.st_size;
    FILE *f = fdopen(fd, "rb");
#else
    FILE *f = w_open_read(real, buf, &hint, loc);
#endif
    if (!f) w_panic(loc, "cannot open `%s` for reading", buf);
    w_str r = {0, 0, 0};
    char chunk[4096];
    size_t got;
    if (hint > 0) { r.p = (char *)w_alloc(hint, loc); r.cap = hint; }
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) {
        int64_t need = r.len + (int64_t)got;
        if (need > r.cap) {
            int64_t nc = r.cap * 2 > need ? r.cap * 2 : need;
            r.p = (char *)w_realloc(r.p, r.cap, nc, loc);
            r.cap = nc;
        }
        memcpy(r.p + r.len, chunk, got);
        r.len = need;
    }
    if (ferror(f)) w_panic(loc, "cannot read `%s`: %s", buf, strerror(errno));
    fclose(f);
    if (r.len == 0) w_str_drop(&r);
    return r;
}
static int w_put(FILE *f, const w_str *data, int sync) {
    int err = 0;
    if (data->len && fwrite(data->p, 1, (size_t)data->len, f) != (size_t)data->len) err = errno;
    if (!err && fflush(f) != 0) err = errno;
#ifdef W_POSIX
    if (!err && sync && fsync(fileno(f)) != 0) err = errno;
#else
    if (!err && sync && _commit(_fileno(f)) != 0) err = errno;
#endif
    if (fclose(f) != 0 && !err) err = errno;
    return err;
}
/* temp then rename so a failed write keeps the old file
 * char devices write in place, fifos and such are refused */
static void w_write_file(const w_str *path, const w_str *data, int32_t loc) {
    char buf[4096], real[8192];
    w_path(path, 1, buf, sizeof buf, loc);
    w_lock();
    if (w_file_used >= w_file_max || data->len > w_file_max - w_file_used) {
        w_unlock();
        w_panic(loc, "file output limit exceeded (limit %lld MB)", (long long)(w_file_max >> 20));
    }
    w_file_used += data->len;
    w_unlock();
    if (!w_target(buf, 1, real, sizeof real, loc)) w_panic(loc, "cannot open `%s` for writing", buf);
#ifdef _WIN32
    w_replace(real, buf, data, loc);
#else
    int err;
    struct stat st;
    int exists = stat(real, &st) == 0;
    if (exists && !S_ISREG(st.st_mode)) {
        if (S_ISDIR(st.st_mode)) w_panic(loc, "cannot write `%s`: it is a directory", buf);
        if (!S_ISCHR(st.st_mode)) w_panic(loc, "cannot write `%s`: not a regular file", buf);
        /* nonblock open, recheck the fd, then block again */
        int fd = open(real, O_WRONLY | O_NOFOLLOW | O_NONBLOCK);
        struct stat now;
        if (fd < 0 || fstat(fd, &now) != 0 || !S_ISCHR(now.st_mode) || fcntl(fd, F_SETFL, 0) != 0)
            w_panic(loc, "cannot open `%s` for writing", buf);
        FILE *f = fdopen(fd, "wb");
        if (!f) w_panic(loc, "cannot open `%s` for writing", buf);
        err = w_put(f, data, 0);
    } else {
        /* rename would clobber a read only file */
        if (exists && access(real, W_OK) != 0) w_panic(loc, "cannot open `%s` for writing", buf);
        mode_t mode;
        if (exists) mode = st.st_mode & 0777;
        else { mode_t mask = umask(0); umask(mask); mode = 0666 & ~mask; }
        char tmp[8300];
        char *slash = strrchr(real, '/');
        snprintf(tmp, sizeof tmp, "%.*s.codefun-XXXXXX", slash ? (int)(slash - real + 1) : 0, real);
        int fd = mkstemp(tmp);
        if (fd < 0) w_panic(loc, "cannot open `%s` for writing: %s", buf, strerror(errno));
        FILE *f = fchmod(fd, mode) == 0 ? fdopen(fd, "wb") : NULL;
        if (!f) { err = errno; close(fd); }
        else err = w_put(f, data, 1);
        if (!err && rename(tmp, real) != 0) err = errno;
        if (err) unlink(tmp);
    }
    if (err) w_panic(loc, "cannot write `%s`: %s", buf, strerror(err));
#endif
}

#ifdef W_POSIX
static void w_on_segv(int sig) {
    static const char m[] = "codefun: runtime error: stack exhausted\n";
    (void)sig;
    if (write(2, m, sizeof m - 1)) {}
    _exit(101);
}
static void w_on_cpu(int sig) {
    static const char m[] = "codefun: runtime error: CPU time limit exceeded\n";
    (void)sig;
    if (write(2, m, sizeof m - 1)) {}
    _exit(124);
}
static char w_altstack[1 << 16];
#endif

/* ---- async tasks --------------------------------------------------------- */
static int64_t w_tasks_live;
#define W_MAX_TASKS 4096
#define W_FIBER_STACK ((int64_t)128 << 10)

typedef struct w_task w_task;
struct w_task {
    void (*entry)(void *);
    void *arg;
    int64_t argsize, ressize;
    void *res;
    int done, ended, parked, ready;
    w_task *waiters, *wnext, *qnext;
#if defined(W_FIBERS)
    ucontext_t ctx;
    char *stack;
#else
    w_thread th;
#endif
};

static void w_mem_take(int64_t n, int32_t loc) {
    w_lock();
    if (n > w_mem_max - w_mem_used) { w_unlock(); w_panic(loc, "memory limit exceeded (limit %lld MB)", (long long)(w_mem_max >> 20)); }
    w_mem_used += n;
    if (w_mem_used > w_mem_peak) w_mem_peak = w_mem_used;
    w_unlock();
}
static void w_mem_give(int64_t n) {
    w_lock();
    w_mem_used -= n;
    w_unlock();
}
static void w_tasks_add(int32_t loc) {
    w_lock();
    if (w_tasks_live >= W_MAX_TASKS) {
        w_unlock();
        w_panic(loc, "too many tasks at once (limit %d live tasks)", W_MAX_TASKS);
    }
    w_tasks_live++;
    w_unlock();
}
static void w_tasks_done(void) {
    w_lock();
    if (w_tasks_live > 0) w_tasks_live--;
    w_unlock();
}
static void w_task_set_result(w_task *t, const void *src, int64_t n, int32_t loc) {
    if (!t) return;
    if (n > 0 && src) {
        void *r = w_alloc(n, loc);
        memcpy(r, src, (size_t)n);
        t->res = r;
    }
}
static void w_task_release(w_task *t) {
    if (!t) return;
    if (t->res) {
        w_free(t->res, t->ressize);
        t->res = NULL;
    }
    w_tasks_done();
    free(t);
}

#if defined(W_FIBERS)
static pthread_mutex_t w_sched = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t w_sched_cv = PTHREAD_COND_INITIALIZER;
static pthread_cond_t w_done_cv = PTHREAD_COND_INITIALIZER;
static w_task *w_qhead, *w_qtail;
static int w_booted, w_workers_started;
static _Thread_local w_task *w_cur;
static _Thread_local ucontext_t w_workctx;

static void w_qpush(w_task *t) {
    t->qnext = NULL;
    if (w_qtail) w_qtail->qnext = t;
    else w_qhead = t;
    w_qtail = t;
    pthread_cond_signal(&w_sched_cv);
}
static void w_task_complete(w_task *t) {
    t->done = 1;
    while (t->waiters) {
        w_task *w = t->waiters;
        t->waiters = w->wnext;
        w->wnext = NULL;
        if (w->parked == 2) { w->parked = 0; w_qpush(w); }
        else w->ready = 1;
    }
    pthread_cond_broadcast(&w_done_cv);
}
static void w_fiber_entry(void) {
    w_task *t = w_cur;
    t->entry(t->arg);
    if (t->arg) { w_free(t->arg, t->argsize); t->arg = NULL; }
    t->ended = 1;
    w_uc_swap(&t->ctx, &w_workctx);
}
static void w_task_run(w_task *t) {
    w_cur = t;
    w_uc_swap(&w_workctx, &t->ctx);
    w_cur = NULL;
    pthread_mutex_lock(&w_sched);
    if (t->ended) {
        pthread_mutex_unlock(&w_sched);
        if (t->stack) {
            long ps = sysconf(_SC_PAGESIZE);
            if (ps < 1) ps = 4096;
            munmap(t->stack, (size_t)(W_FIBER_STACK + ps));
            t->stack = NULL;
            w_mem_give(W_FIBER_STACK);
        }
        pthread_mutex_lock(&w_sched);
        w_task_complete(t);
        pthread_mutex_unlock(&w_sched);
        return;
    }
    if (t->parked == 1) {
        if (t->ready) { t->parked = 0; t->ready = 0; w_qpush(t); }
        else t->parked = 2;
    }
    pthread_mutex_unlock(&w_sched);
}
static void *w_worker_main(void *unused) {
    (void)unused;
    static _Thread_local char alt[1 << 16];
    stack_t ss, old;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    int stacked = sigaltstack(&ss, &old) == 0;
    for (;;) {
        pthread_mutex_lock(&w_sched);
        w_task *t = w_qhead;
        if (!t) {
            pthread_cond_wait(&w_sched_cv, &w_sched);
            pthread_mutex_unlock(&w_sched);
            continue;
        }
        w_qhead = t->qnext;
        if (!w_qhead) w_qtail = NULL;
        t->qnext = NULL;
        pthread_mutex_unlock(&w_sched);
        w_task_run(t);
    }
    if (stacked) sigaltstack(&old, NULL);
    return NULL;
}
static void w_task_boot(int32_t loc) {
    long n = 0, i;
    const char *e;
    w_lock();
    if (w_booted) { w_unlock(); return; }
    w_booted = 1;
    w_unlock();
    e = getenv("CODEFUN_WORKERS");
    if (e && *e) n = strtol(e, NULL, 10);
    if (n <= 0) n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 64) n = 64;
    for (i = 0; i < n; i++) {
        pthread_t th;
        if (pthread_create(&th, NULL, w_worker_main, NULL) != 0) break;
        pthread_detach(th);
        w_workers_started++;
    }
    if (w_workers_started == 0) w_panic(loc, "cannot start a worker thread");
}
static w_task *w_task_new(void (*entry)(void *), void *arg, int64_t argsize, int64_t ressize, int32_t loc) {
    long ps;
    size_t total;
    char *st;
    w_task *t;
    w_task_boot(loc);
    w_tasks_add(loc);
    t = (w_task *)calloc(1, sizeof *t);
    if (!t) { w_tasks_done(); w_panic(loc, "out of memory"); }
    t->entry = entry;
    t->arg = arg;
    t->argsize = argsize;
    t->ressize = ressize;
    w_mem_take(W_FIBER_STACK, loc);
    ps = sysconf(_SC_PAGESIZE);
    if (ps < 1) ps = 4096;
    total = (size_t)W_FIBER_STACK + (size_t)ps;
    st = (char *)mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (st == MAP_FAILED) { w_mem_give(W_FIBER_STACK); w_tasks_done(); free(t); w_panic(loc, "out of memory"); }
    if (mprotect(st, (size_t)ps, PROT_NONE) != 0) {
        munmap(st, total);
        w_mem_give(W_FIBER_STACK);
        w_tasks_done();
        free(t);
        w_panic(loc, "cannot protect a task stack");
    }
    t->stack = st;
    /* the argument block starts with the task pointer, so the body can store its result */
    if (arg && argsize >= (int64_t)sizeof(w_task *)) *(w_task **)arg = t;
    if (w_uc_get(&t->ctx) != 0) {
        munmap(st, total);
        w_mem_give(W_FIBER_STACK);
        w_tasks_done();
        free(t);
        w_panic(loc, "cannot create a task context");
    }
    t->ctx.uc_stack.ss_sp = st + ps;
    t->ctx.uc_stack.ss_size = (size_t)W_FIBER_STACK;
    t->ctx.uc_link = NULL;
    w_uc_make(&t->ctx, w_fiber_entry);
    pthread_mutex_lock(&w_sched);
    w_qpush(t);
    pthread_mutex_unlock(&w_sched);
    return t;
}
static void w_task_wait(w_task *t, int32_t loc) {
    (void)loc;
    for (;;) {
        pthread_mutex_lock(&w_sched);
        if (t->done) { pthread_mutex_unlock(&w_sched); return; }
        if (w_cur) {
            w_task *me = w_cur;
            me->parked = 1;
            me->ready = 0;
            me->wnext = t->waiters;
            t->waiters = me;
            pthread_mutex_unlock(&w_sched);
            w_uc_swap(&me->ctx, &w_workctx);
            continue;
        }
        pthread_cond_wait(&w_done_cv, &w_sched);
        pthread_mutex_unlock(&w_sched);
    }
}
#else
static void *w_task_tramp(void *p) {
    w_task *t = (w_task *)p;
    t->entry(t->arg);
    if (t->arg) { w_free(t->arg, t->argsize); t->arg = NULL; }
    return NULL;
}
static w_task *w_task_new(void (*entry)(void *), void *arg, int64_t argsize, int64_t ressize, int32_t loc) {
    w_task *t;
    w_tasks_add(loc);
    t = (w_task *)calloc(1, sizeof *t);
    if (!t) { w_tasks_done(); w_panic(loc, "out of memory"); }
    t->entry = entry;
    t->arg = arg;
    t->argsize = argsize;
    t->ressize = ressize;
    if (arg && argsize >= (int64_t)sizeof(w_task *)) *(w_task **)arg = t;
    t->th = w_thread_spawn(w_task_tramp, t, loc);
    return t;
}
static void w_task_wait(w_task *t, int32_t loc) {
    if (t->done) return;
    t->done = 1;
    w_thread_join(t->th, loc);
}
#endif

static void w_task_await(w_task *t, void *dst, int64_t n, int32_t loc) {
    if (!t) w_panic(loc, "this task was already awaited");
    w_task_wait(t, loc);
    if (dst) {
        if (t->ressize != n || !t->res) w_panic(loc, "a task result does not match the type it is awaited as");
        memcpy(dst, t->res, (size_t)n);
    }
    w_task_release(t);
}
static void w_task_drop(w_task *t) {
    if (!t) return;
    w_task_wait(t, 0);
    w_task_release(t);
}
/* ---- end of async tasks -------------------------------------------------- */

/* ---- channels ------------------------------------------------------------ */
typedef struct w_chan_node {
    struct w_chan_node *next;
    int64_t n;
    char data[];
} w_chan_node;
typedef struct {
    int refs;
    int closed;
    int64_t len;
    w_chan_node *head, *tail;
    w_task *waiters;
#ifdef _WIN32
    CRITICAL_SECTION mu;
    CONDITION_VARIABLE cv;
#else
    pthread_mutex_t mu;
    pthread_cond_t cv;
#endif
} w_chan;

static void w_chan_lock_init(w_chan *c) {
#ifdef _WIN32
    InitializeCriticalSection(&c->mu);
    InitializeConditionVariable(&c->cv);
#else
    pthread_mutex_init(&c->mu, NULL);
    pthread_cond_init(&c->cv, NULL);
#endif
}
static void w_chan_lock(w_chan *c) {
#ifdef _WIN32
    EnterCriticalSection(&c->mu);
#else
    pthread_mutex_lock(&c->mu);
#endif
}
static void w_chan_unlock(w_chan *c) {
#ifdef _WIN32
    LeaveCriticalSection(&c->mu);
#else
    pthread_mutex_unlock(&c->mu);
#endif
}
static int w_chan_wait(w_chan *c) {
#ifdef _WIN32
    return SleepConditionVariableCS(&c->cv, &c->mu, INFINITE) != 0;
#else
    return pthread_cond_wait(&c->cv, &c->mu) == 0;
#endif
}
static void w_chan_wake(w_chan *c) {
#ifdef _WIN32
    WakeAllConditionVariable(&c->cv);
#else
    pthread_cond_broadcast(&c->cv);
#endif
}

#ifdef W_FIBERS
/* a task that waits for a value is parked, not blocked, so the worker keeps running */
static void w_chan_wake_tasks(w_chan *c) {
    w_task *w;
    if (!c->waiters) return;
    pthread_mutex_lock(&w_sched);
    while ((w = c->waiters) != NULL) {
        c->waiters = w->wnext;
        w->wnext = NULL;
        if (w->parked == 2) { w->parked = 0; w_qpush(w); }
        else w->ready = 1;
    }
    pthread_mutex_unlock(&w_sched);
}
#else
static void w_chan_wake_tasks(w_chan *c) { (void)c; }
#endif

static w_chan *w_chan_new(void) {
    w_chan *c = (w_chan *)calloc(1, sizeof *c);
    if (!c) w_panic(0, "out of memory");
    c->refs = 1;
    w_chan_lock_init(c);
    return c;
}
static void w_chan_share(w_chan *c) {
    w_chan_lock(c);
    c->refs++;
    w_chan_unlock(c);
}
static void w_chan_drop(w_chan *c) {
    int last;
    w_chan_node *n, *next;
    if (!c) return;
    w_chan_lock(c);
    last = --c->refs <= 0;
    if (!last) {
        w_chan_unlock(c);
        return;
    }
    n = c->head;
    c->head = c->tail = NULL;
    c->len = 0;
    c->closed = 1;
    w_chan_wake(c);
    w_chan_wake_tasks(c);
    w_chan_unlock(c);
    while (n) {
        next = n->next;
        w_free(n, (int64_t)sizeof *n + n->n);
        n = next;
    }
#ifdef _WIN32
    DeleteCriticalSection(&c->mu);
#else
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
#endif
    free(c);
}
static void w_chan_send(w_chan *c, const void *v, int64_t n, int32_t loc) {
    w_chan_node *node;
    if (!c) w_panic(loc, "send on a channel that is gone");
    w_chan_lock(c);
    if (c->closed) {
        w_chan_unlock(c);
        w_panic(loc, "send on a closed channel");
    }
    w_chan_unlock(c);
    node = (w_chan_node *)w_alloc((int64_t)sizeof *node + n, loc);
    node->next = NULL;
    node->n = n;
    if (n > 0) memcpy(node->data, v, (size_t)n);
    w_chan_lock(c);
    if (c->closed) {
        w_chan_unlock(c);
        w_free(node, (int64_t)sizeof *node + n);
        w_panic(loc, "send on a closed channel");
    }
    if (c->tail) c->tail->next = node;
    else c->head = node;
    c->tail = node;
    c->len++;
    w_chan_wake(c);
    w_chan_wake_tasks(c);
    w_chan_unlock(c);
}
static void w_chan_recv(w_chan *c, void *dst, int64_t n, int32_t loc) {
    w_chan_node *node;
    if (!c) w_panic(loc, "receive on a channel that is gone");
    w_chan_lock(c);
    while (!c->head && !c->closed) {
#ifdef W_FIBERS
        if (w_cur) {
            w_task *me = w_cur;
            me->parked = 1;
            me->ready = 0;
            me->wnext = c->waiters;
            c->waiters = me;
            w_chan_unlock(c);
            w_uc_swap(&me->ctx, &w_workctx);
            w_chan_lock(c);
            continue;
        }
#endif
        if (!w_chan_wait(c)) { w_chan_unlock(c); w_panic(loc, "cannot wait for a value"); }
    }
    node = c->head;
    if (!node) {
        w_chan_unlock(c);
        w_panic(loc, "receive on a closed channel");
    }
    c->head = node->next;
    if (!c->head) c->tail = NULL;
    c->len--;
    w_chan_unlock(c);
    if (dst) {
        if (node->n != n) w_panic(loc, "a channel value does not match the type it is received as");
        memcpy(dst, node->data, (size_t)n);
    }
    w_free(node, (int64_t)sizeof *node + node->n);
}
static int64_t w_chan_len(w_chan *c) {
    int64_t n;
    if (!c) return 0;
    w_chan_lock(c);
    n = c->len;
    w_chan_unlock(c);
    return n;
}
static void w_chan_close(w_chan *c) {
    if (!c) return;
    w_chan_lock(c);
    c->closed = 1;
    w_chan_wake(c);
    w_chan_wake_tasks(c);
    w_chan_unlock(c);
}
/* ---- end of channels ----------------------------------------------------- */
/* ---- sleeping ------------------------------------------------------------ */
#ifdef W_FIBERS
typedef struct w_timer {
    struct w_timer *next;
    w_task *t;
    int64_t at;         /* absolute deadline, nanoseconds since the epoch */
    int64_t id;
} w_timer;
static pthread_mutex_t w_tm_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t w_tm_cv = PTHREAD_COND_INITIALIZER;
static pthread_once_t w_tm_once = PTHREAD_ONCE_INIT;
static w_timer *w_tm_head;
static int64_t w_tm_ids;
static int64_t w_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
static void *w_timer_main(void *arg) {
    w_timer *tm;
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&w_tm_mu);
        while (!w_tm_head) pthread_cond_wait(&w_tm_cv, &w_tm_mu);
        for (;;) {
            int64_t now = w_now_ns();
            struct timespec ts;
            tm = w_tm_head;
            if (tm->at > now) {
                ts.tv_sec = (time_t)(tm->at / 1000000000);
                ts.tv_nsec = (long)(tm->at % 1000000000);
                pthread_cond_timedwait(&w_tm_cv, &w_tm_mu, &ts);
                continue;
            }
            w_tm_head = tm->next;
            pthread_mutex_unlock(&w_tm_mu);
            pthread_mutex_lock(&w_sched);
            if (tm->t->parked == 2) { tm->t->parked = 0; w_qpush(tm->t); }
            else tm->t->ready = 1;
            pthread_mutex_unlock(&w_sched);
            free(tm);
            pthread_mutex_lock(&w_tm_mu);
            if (!w_tm_head) break;
        }
        pthread_mutex_unlock(&w_tm_mu);
    }
    return NULL;
}
static void w_timer_start(void) {
    pthread_t th;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, (size_t)128 * 1024);
    if (pthread_create(&th, &a, w_timer_main, NULL) == 0) pthread_detach(th);
    pthread_attr_destroy(&a);
}
#endif
static void w_sleep(int64_t ms, int32_t loc) {
    if (ms < 0) w_panic(loc, "sleep needs a count of milliseconds that is not negative");
#ifdef W_FIBERS
    {
        w_timer *tm;
        if (w_cur) {
            w_task *me = w_cur;
            tm = (w_timer *)calloc(1, sizeof *tm);
            if (!tm) w_panic(loc, "out of memory");
            tm->t = me;
            tm->at = w_now_ns() + ms * 1000000;
            tm->id = ++w_tm_ids;
            pthread_once(&w_tm_once, w_timer_start);
            pthread_mutex_lock(&w_sched);
            me->parked = 1;
            me->ready = 0;
            pthread_mutex_unlock(&w_sched);
            pthread_mutex_lock(&w_tm_mu);
            {
                w_timer **p = &w_tm_head;
                while (*p && ((*p)->at < tm->at || ((*p)->at == tm->at && (*p)->id < tm->id))) p = &(*p)->next;
                tm->next = *p;
                *p = tm;
            }
            pthread_cond_broadcast(&w_tm_cv);
            pthread_mutex_unlock(&w_tm_mu);
            w_uc_swap(&me->ctx, &w_workctx);
            return;
        }
    }
#endif
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    {
        struct timespec ts;
        ts.tv_sec = (time_t)(ms / 1000);
        ts.tv_nsec = (long)((ms % 1000) * 1000000);
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
    }
#endif
}
/* ---- end of sleeping ----------------------------------------------------- */


static void w_init(int64_t memmb, int64_t depth, int64_t outmb, int64_t cpu, int64_t filemb, const char *const *files) {
    w_mem_max = memmb << 20; w_depth_max = depth; w_out_max = outmb << 20; w_file_max = filemb << 20;
    w_filetab = files;
#ifdef _WIN32
    InitializeCriticalSection(&w_lockobj);
    w_lock_ready = 1;
#endif
    w_depth = 0;
#ifdef W_POSIX
    stack_t ss;
    ss.ss_sp = w_altstack; ss.ss_size = sizeof w_altstack; ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = w_on_segv;
    sa.sa_flags = SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    if (cpu > 0) {
        struct rlimit rl;
        rl.rlim_cur = (rlim_t)cpu; rl.rlim_max = (rlim_t)cpu + 2;
        setrlimit(RLIMIT_CPU, &rl);
        sa.sa_handler = w_on_cpu;
        sa.sa_flags = 0;
        sigaction(SIGXCPU, &sa, NULL);
    }
#else
    w_win_init(cpu);
#endif
}
static void w_flush(void) {
    if (fflush(stdout) != 0 || ferror(stdout)) w_panic(0, "cannot write to standard output: %s", strerror(errno));
}
static void w_leakcheck(void) {
    w_cstr_cleanup();
#ifdef CODEFUN_LEAKCHECK
    fflush(stdout);
    w_lock();
    if (w_mem_used != 0) { fprintf(stderr, "codefun: LEAK: %lld bytes still allocated at exit\n", (long long)w_mem_used); exit(102); }
    fprintf(stderr, "codefun: leak check passed: every allocation was released (peak heap %lld bytes)\n", (long long)w_mem_peak);
#endif
}
#endif
