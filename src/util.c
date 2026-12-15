#include "codefun.h"

SrcFile *srcs;
int nfiles;
static int filecap;

typedef struct XAllocHeader XAllocHeader;
struct XAllocHeader { XAllocHeader *next, **prev; };
#define XALLOC_HEADER_SIZE (((sizeof(XAllocHeader) + _Alignof(max_align_t) - 1) / _Alignof(max_align_t)) * _Alignof(max_align_t))
static XAllocHeader *xalloc_head;
static int xalloc_cleanup_registered;

static void xalloc_cleanup(void) {
    while (xalloc_head) {
        XAllocHeader *h = xalloc_head;
        xalloc_head = h->next;
        free(h);
    }
}
static void xalloc_register_cleanup(void) {
    if (xalloc_cleanup_registered) return;
    if (atexit(xalloc_cleanup) != 0) {
        fprintf(stderr, "codefun: cannot register compiler memory cleanup\n");
        exit(2);
    }
    xalloc_cleanup_registered = 1;
}

int files_new_slot(void) {
    if (nfiles == filecap) {
        int nc = filecap ? filecap * 2 : 16;
        srcs = xrealloc(srcs, sizeof(SrcFile) * (size_t)nc);
        filecap = nc;
    }
    memset(&srcs[nfiles], 0, sizeof(SrcFile));
    return nfiles++;
}
Limits lim = { 512, 20000, 64, 10, 16 };

void *xalloc(size_t n) {
    xalloc_register_cleanup();
    if (n > SIZE_MAX - XALLOC_HEADER_SIZE) {
        fprintf(stderr, "codefun: out of memory\n");
        exit(2);
    }
    XAllocHeader *h = calloc(1, XALLOC_HEADER_SIZE + (n ? n : 1));
    if (!h) { fprintf(stderr, "codefun: out of memory\n"); exit(2); }
    h->next = xalloc_head;
    h->prev = &xalloc_head;
    if (xalloc_head) xalloc_head->prev = (XAllocHeader **)&h->next;
    xalloc_head = h;
    return (char *)h + XALLOC_HEADER_SIZE;
}
void *xrealloc(void *p, size_t n) {
    if (!p) return xalloc(n);
    if (n > SIZE_MAX - XALLOC_HEADER_SIZE) {
        fprintf(stderr, "codefun: out of memory\n");
        exit(2);
    }
    XAllocHeader *old = (XAllocHeader *)((char *)p - XALLOC_HEADER_SIZE);
    XAllocHeader **prev = old->prev;
    XAllocHeader *next = old->next;
    XAllocHeader *h = realloc(old, XALLOC_HEADER_SIZE + (n ? n : 1));
    if (!h) { fprintf(stderr, "codefun: out of memory\n"); exit(2); }
    h->prev = prev;
    h->next = next;
    *prev = h;
    if (next) next->prev = &h->next;
    return (char *)h + XALLOC_HEADER_SIZE;
}
void xfree(void *p) {
    if (!p) return;
    XAllocHeader *h = (XAllocHeader *)((char *)p - XALLOC_HEADER_SIZE);
    *h->prev = h->next;
    if (h->next) h->next->prev = h->prev;
    free(h);
}
char *xstrndup(const char *s, size_t n) {
    char *r = xalloc(n + 1);
    memcpy(r, s, n);
    return r;
}
char *xstrdup(const char *s) { return xstrndup(s, strlen(s)); }

static char *xvfmt(const char *fmt, va_list ap) {
    va_list c;
    va_copy(c, ap);
    int n = vsnprintf(NULL, 0, fmt, c);
    va_end(c);
    char *r = xalloc((size_t)n + 1);
    vsnprintf(r, (size_t)n + 1, fmt, ap);
    return r;
}
char *xfmt(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *r = xvfmt(fmt, ap);
    va_end(ap);
    return r;
}

void buf_putn(Buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->cap ? b->cap * 2 : 256);
        while (b->cap < b->len + n + 1) b->cap *= 2;
        b->p = xrealloc(b->p, b->cap);
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}
void buf_puts(Buf *b, const char *s) { buf_putn(b, s, strlen(s)); }
void buf_putc(Buf *b, char c) { buf_putn(b, &c, 1); }
void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *s = xvfmt(fmt, ap);
    va_end(ap);
    buf_puts(b, s);
    xfree(s);
}

int ovf_add(int64_t a, int64_t b, int64_t *r) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return 1;
    *r = a + b; return 0;
}
int ovf_sub(int64_t a, int64_t b, int64_t *r) {
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return 1;
    *r = a - b; return 0;
}
int ovf_mul(int64_t a, int64_t b, int64_t *r) {
    if (a == 0 || b == 0) { *r = 0; return 0; }
    if (a > 0) {
        if (b > 0) { if (a > INT64_MAX / b) return 1; }
        else { if (b < INT64_MIN / a) return 1; }
    } else {
        if (b > 0) { if (a < INT64_MIN / b) return 1; }
        else { if (b < INT64_MAX / a) return 1; }
    }
    *r = a * b; return 0;
}

char *src_text(Loc l) {
    if (l.file < 0 || l.file >= nfiles) return xstrdup("?");
    const char *t = srcs[l.file].text;
    int n = l.len;
    int i = l.off;
    int j = i;
    while (j < i + n && t[j] && t[j] != '\n') j++;
    return xstrndup(t + i, (size_t)(j - i));
}

static Diag **diags; static int ndiags, capdiags;

static char *vf(const char *fmt, va_list ap) { return xvfmt(fmt, ap); }

#define MAX_DIAGS 64
static int nsuppressed;

Diag *derr(const char *code, const char *cat, Loc loc, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *msg = vf(fmt, ap);
    va_end(ap);
    int same = 0;
    for (int i = 0; i < ndiags; i++)
        if (diags[i]->loc.file == loc.file && diags[i]->loc.off == loc.off && strcmp(diags[i]->code, code) == 0) {
            if (strcmp(diags[i]->msg, msg) == 0) return xalloc(sizeof(Diag));
            if (++same >= 2) { nsuppressed++; return xalloc(sizeof(Diag)); }
        }
    if (ndiags >= MAX_DIAGS) { nsuppressed++; return xalloc(sizeof(Diag)); }
    Diag *d = xalloc(sizeof(Diag));
    d->code = code; d->cat = cat; d->loc = loc; d->msg = msg;
    if (ndiags >= capdiags) {
        capdiags = capdiags ? capdiags * 2 : 16;
        diags = xrealloc(diags, (size_t)capdiags * sizeof(Diag *));
    }
    diags[ndiags++] = d;
    return d;
}
void dlabel(Diag *d, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); d->label = vf(fmt, ap); va_end(ap);
}
void dnote(Diag *d, Loc loc, const char *fmt, ...) {
    if (d->nnotes >= 6) return;
    va_list ap; va_start(ap, fmt);
    d->notes[d->nnotes].loc = loc;
    d->notes[d->nnotes].text = vf(fmt, ap);
    d->nnotes++;
    va_end(ap);
}
void dhelp(Diag *d, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); d->help = vf(fmt, ap); va_end(ap);
}
int diag_count(void) { return ndiags; }

static int cmp_diag(const void *x, const void *y) {
    const Diag *a = *(Diag *const *)x, *b = *(Diag *const *)y;
    if (a->loc.file != b->loc.file) return a->loc.file - b->loc.file;
    if (a->loc.line != b->loc.line) return a->loc.line - b->loc.line;
    if (a->loc.col != b->loc.col) return a->loc.col - b->loc.col;
    return (int)(a - b) > 0 ? 1 : -1;
}

static void line_of(Loc l, const char **tx, int *n) {
    const char *t = srcs[l.file].text;
    int i = 0, ln = 1;
    while (ln < l.line && t[i]) { if (t[i] == '\n') ln++; i++; }
    int j = i;
    while (t[j] && t[j] != '\n' && t[j] != '\r') j++;
    *tx = t + i; *n = j - i;
}
static int ndigits(int v) { int d = 1; while (v >= 10) { v /= 10; d++; } return d; }

static void source_line(int file, int line, int w) {
    const char *tx; int n;
    line_of((Loc){ .file = file, .line = line }, &tx, &n);
    fprintf(stderr, "%*d | %.*s\n", w, line, n, tx);
}

static int text_cols(const char *s, int n) {
    int c = 0;
    for (int i = 0; i < n && s[i]; i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) c++;
    return c;
}

static void snippet(Loc l, const char *label, char mark, int w) {
    const char *tx; int n;
    if (l.file != 0) fprintf(stderr, "%s\n", srcs[l.file].path);
    if (l.line > 1) {
        line_of((Loc){ .file = l.file, .line = l.line - 1 }, &tx, &n);
        if (n > 0) source_line(l.file, l.line - 1, w);
    }
    source_line(l.file, l.line, w);
    line_of(l, &tx, &n);
    int len = l.len < 1 ? 1 : l.len;
    if (l.col - 1 + len > n) len = n - (l.col - 1);
    if (len < 1) len = 1;
    int pad = text_cols(tx, l.col - 1);
    int marks = text_cols(tx + (l.col - 1), len);
    if (marks < 1) marks = 1;
    fprintf(stderr, "%*s%*s", w + 3, "", pad, "");
    for (int i = 0; i < marks; i++) fputc(mark, stderr);
    if (label) fprintf(stderr, " %s", label);
    fputc('\n', stderr);
}

void diag_print_all(void) {
    qsort(diags, (size_t)ndiags, sizeof(Diag *), cmp_diag);
    for (int i = 0; i < ndiags; i++) {
        Diag *d = diags[i];
        int w = ndigits(d->loc.line);
        for (int k = 0; k < d->nnotes; k++) {
            int x = ndigits(d->notes[k].loc.line);
            if (x > w) w = x;
        }
        fprintf(stderr, "[%s] %s\n\n", d->code, d->msg);
        snippet(d->loc, d->label, '^', w);
        for (int k = 0; k < d->nnotes; k++) {
            Note *nt = &d->notes[k];
            fprintf(stderr, "\n?%s?\n", nt->text);
            snippet(nt->loc, NULL, '~', w);
        }
        if (d->help) fprintf(stderr, "\n>%s<\n", d->help);
        fputc('\n', stderr);
    }
    if (nsuppressed)
        fprintf(stderr, "%d more error%s not shown; fix the ones above first\n", nsuppressed, nsuppressed == 1 ? " was" : "s were");
    fprintf(stderr, "%d error%s found, program not run\n", ndiags, ndiags == 1 ? "" : "s");
}
