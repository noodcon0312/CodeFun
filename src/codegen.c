#include "codefun.h"

static Buf lits, types, tfuncs, protos, funcs, jobs;
static Buf *out;
static int indent, tmpn, nlits, ntypes;

typedef struct { char *key, *cname; } TyEnt;
VEC(TyVec, TyEnt);
static TyVec tys;
typedef struct { char *name; Type *t; } Pend;
VEC(PendVec, Pend);
static PendVec pend;
typedef struct { Var **a; int n, cap; } ScopeL;
static ScopeL scopes[256];
static int nscopes;
static int lbase[64], nloopsc;
static FnDecl *curf;
static int depthon;

static char *vfmt_(const char *fmt, va_list ap) {
    va_list c;
    va_copy(c, ap);
    int n = vsnprintf(NULL, 0, fmt, c);
    va_end(c);
    char *r = xalloc((size_t)n + 1);
    vsnprintf(r, (size_t)n + 1, fmt, ap);
    return r;
}
static void emit(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *s = vfmt_(fmt, ap);
    va_end(ap);
    for (int i = 0; i < indent; i++) buf_puts(out, "    ");
    buf_puts(out, s);
    buf_putc(out, '\n');
}
/* 12 bits of file (4096 files at most) and 20 of line, kept in an int so it prints with %d.
 * file numbers from 2048 use the top bit, the runtime reads the value as unsigned.
 * lines past 2^20 stick at the last one instead of wrapping around */
static int locof(Loc l) {
    unsigned line = l.line > 0xFFFFF ? 0xFFFFFu : (unsigned)l.line;
    return (int)(((unsigned)l.file << 20) | line);
}
static char *newtmp(void) { return xfmt("t%d", tmpn++); }
static char *mangle(const char *key) {
    Buf b = {0};
    for (const char *p = key; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '.') buf_puts(&b, "__");
        else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') buf_putc(&b, (char)c);
        else buf_putc(&b, '_');
    }
    return b.p;
}
static char *fname(FnDecl *f) { return xfmt("wf_%s", mangle(f->key)); }

static const char *ct(Type *t);
static char *dr(Type *t, const char *lv);
static char *cl(Type *t, const char *lv, const char *loc);

static char *tkey(Type *t) {
    switch (t->kind) {
    case TY_INT: return "i"; case TY_FLOAT: return "f"; case TY_BOOL: return "b";
    case TY_STR: return "s"; case TY_UNIT: return "u";
    case TY_ARRAY: return xfmt("A%lld(%s)", (long long)t->n, tkey(t->elem));
    case TY_LIST: return xfmt("L(%s)", tkey(t->elem));
    case TY_STRUCT: return xfmt("S(%s)", t->sd->key);
    case TY_REF: return xfmt("R%d(%s)", t->mut, tkey(t->elem));
    case TY_HANDLE: return xfmt("H(%s)", tkey(t->elem));
    case TY_TASK: return xfmt("T(%s)", tkey(t->elem));
    case TY_CHAN: return xfmt("C(%s)", tkey(t->elem));
    default: return "e";
    }
}

static void type_funcs(Type *t, const char *cn) {
    if (!needs_drop(t)) return;
    buf_printf(&types, "static void d_%s(%s *p);\nstatic %s c_%s(const %s *p, int32_t loc);\n", cn, cn, cn, cn, cn);
    Buf *b = &tfuncs;
    if (t->kind == TY_HANDLE) {
        Type *el = t->elem;
        buf_printf(b, "static void d_%s(%s *p) {\n    void *r;\n    if (!p->live) return;\n    p->live = 0;\n    r = w_thread_join(p->th, 0);\n", cn, cn);
        if (el && el->kind != TY_UNIT && el->kind != TY_ERR) buf_printf(b, "    w_free(r, (int64_t)sizeof(%s));\n", ct(el));
        else buf_puts(b, "    (void)r;\n");
        buf_puts(b, "    memset(p, 0, sizeof *p);\n}\n");
        buf_printf(b, "static %s c_%s(const %s *p, int32_t loc) {\n    w_panic(loc, \"a thread handle cannot be copied\");\n    return *p;\n}\n", cn, cn, cn);
        return;
    }
    if (t->kind == TY_CHAN) {
        buf_printf(b, "static void d_%s(%s *p) {\n    if (!p->live) return;\n    p->live = 0;\n    w_chan_drop(p->c);\n    memset(p, 0, sizeof *p);\n}\n", cn, cn);
        buf_printf(b, "static %s c_%s(const %s *p, int32_t loc) {\n    w_panic(loc, \"a channel cannot be copied; share it with `share`\");\n    return *p;\n}\n", cn, cn, cn);
        return;
    }
    if (t->kind == TY_TASK) {
        buf_printf(b, "static void d_%s(%s *p) {\n    if (!p->live) return;\n    p->live = 0;\n    w_task_drop(p->t);\n    memset(p, 0, sizeof *p);\n}\n", cn, cn);
        buf_printf(b, "static %s c_%s(const %s *p, int32_t loc) {\n    w_panic(loc, \"a task cannot be copied\");\n    return *p;\n}\n", cn, cn, cn);
        return;
    }
    if (t->kind == TY_STRUCT && t->sd->close) {
        buf_printf(&types, "extern void w_close_%s(int64_t) __asm__(W_SYM(\"%s\"));\n", cn, t->sd->close);
        buf_printf(b, "static void d_%s(%s *p) {\n    if (p->h) w_close_%s(p->h);\n    p->h = 0;\n}\n", cn, cn, cn);
        buf_printf(b, "static %s c_%s(const %s *p, int32_t loc) {\n    w_panic(loc, \"a C resource cannot be copied\");\n    return *p;\n}\n", cn, cn, cn);
        return;
    }
    buf_printf(b, "static void d_%s(%s *p) {\n", cn, cn);
    if (t->kind == TY_LIST) {
        if (needs_drop(t->elem)) buf_printf(b, "    for (int64_t i = 0; i < p->len; i++) %s\n", dr(t->elem, "p->p[i]"));
        buf_printf(b, "    w_free(p->p, p->cap * (int64_t)sizeof(%s));\n    p->p = NULL; p->len = p->cap = 0;\n", ct(t->elem));
    } else if (t->kind == TY_ARRAY) {
        buf_printf(b, "    for (int64_t i = 0; i < %lld; i++) %s\n", (long long)t->n, dr(t->elem, "p->a[i]"));
    } else {
        for (int i = 0; i < t->sd->nf; i++)
            if (needs_drop(t->sd->ftypes[i])) buf_printf(b, "    %s\n", dr(t->sd->ftypes[i], xfmt("p->f_%s", t->sd->fnames[i])));
    }
    buf_puts(b, "}\n");
    buf_printf(b, "static %s c_%s(const %s *p, int32_t loc) {\n", cn, cn, cn);
    if (t->kind == TY_LIST) {
        buf_printf(b, "    %s r = {0};\n    if (p->len > 0) {\n        r.p = (%s *)w_alloc(p->len * (int64_t)sizeof(%s), loc);\n        r.cap = p->len;\n",
                   cn, ct(t->elem), ct(t->elem));
        buf_printf(b, "        for (int64_t i = 0; i < p->len; i++) r.p[i] = %s;\n        r.len = p->len;\n    }\n", cl(t->elem, "p->p[i]", "loc"));
        buf_puts(b, "    return r;\n");
    } else if (t->kind == TY_ARRAY) {
        buf_printf(b, "    %s r;\n    for (int64_t i = 0; i < %lld; i++) r.a[i] = %s;\n    return r;\n", cn, (long long)t->n, cl(t->elem, "p->a[i]", "loc"));
    } else {
        buf_printf(b, "    %s r;\n", cn);
        for (int i = 0; i < t->sd->nf; i++)
            buf_printf(b, "    r.f_%s = %s;\n", t->sd->fnames[i], cl(t->sd->ftypes[i], xfmt("p->f_%s", t->sd->fnames[i]), "loc"));
        buf_puts(b, "    return r;\n");
    }
    buf_puts(b, "}\n");
}

static const char *reg_type(Type *t, char *key) {
    char *cn;
    TyEnt ent;
    if (t->kind == TY_LIST) {
        const char *en = ct(t->elem);
        cn = xfmt("L%d", ntypes++);
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct { %s *p; int64_t len, cap; } %s;\n", en, cn);
        buf_printf(&types, "static inline void pu_%s(%s *l, %s v, int32_t loc) { if (l->len == l->cap) l->p = (%s *)w_grow(l->p, &l->cap, (int64_t)sizeof(%s), loc); l->p[l->len++] = v; }\n",
                   cn, cn, en, en, en);
        buf_printf(&types, "static inline %s po_%s(%s *l, int32_t loc) { if (l->len == 0) w_panic(loc, \"pop from an empty list\"); return l->p[--l->len]; }\n",
                   en, cn, cn);
        type_funcs(t, cn);
    } else if (t->kind == TY_ARRAY) {
        const char *en = ct(t->elem);
        cn = xfmt("A%d", ntypes++);
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct { %s a[%lld]; } %s;\n", en, (long long)t->n, cn);
        type_funcs(t, cn);
    } else if (t->kind == TY_CHAN) {
        cn = xfmt("C%d", ntypes++);
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct { w_chan *c; int live; } %s;\n", cn);
        type_funcs(t, cn);
    } else if (t->kind == TY_TASK) {
        cn = xfmt("T%d", ntypes++);
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct { w_task *t; int live; } %s;\n", cn);
        type_funcs(t, cn);
    } else if (t->kind == TY_HANDLE) {
        cn = xfmt("H%d", ntypes++);
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct { w_thread th; void *res; int live; } %s;\n", cn);
        type_funcs(t, cn);
    } else {
        for (int i = 0; i < t->sd->nf; i++) ct(t->sd->ftypes[i]);
        cn = xfmt("S_%s", mangle(t->sd->key));
        ent.key = key; ent.cname = cn; vpush(tys, ent);
        buf_printf(&types, "typedef struct %s {\n", cn);
        if (t->sd->close) buf_puts(&types, "    int64_t h;\n");
        for (int i = 0; i < t->sd->nf; i++) buf_printf(&types, "    %s f_%s;\n", ct(t->sd->ftypes[i]), t->sd->fnames[i]);
        buf_printf(&types, "} %s;\n", cn);
        type_funcs(t, cn);
    }
    return cn;
}

static const char *ct(Type *t) {
    switch (t->kind) {
    case TY_UNIT: return "void";
    case TY_INT: case TY_ERR: return "int64_t";
    case TY_FLOAT: return "double";
    case TY_BOOL: return "bool";
    case TY_STR: return "w_str";
    case TY_REF: return xfmt("%s*", ct(t->elem));
    default: break;
    }
    char *k = tkey(t);
    for (int i = 0; i < tys.n; i++) if (!strcmp(tys.a[i].key, k)) return tys.a[i].cname;
    return reg_type(t, k);
}

static char *dr(Type *t, const char *lv) {
    if (!needs_drop(t)) return "";
    if (t->kind == TY_STR) return xfmt("w_str_drop(&%s);", lv);
    return xfmt("d_%s(&%s);", ct(t), lv);
}
static char *cl(Type *t, const char *lv, const char *loc) {
    if (!needs_drop(t)) return xstrdup(lv);
    if (t->kind == TY_STR) return xfmt("w_str_clone(&%s, %s)", lv, loc);
    return xfmt("c_%s(&%s, %s)", ct(t), lv, loc);
}

static char *gv(Expr *e);
static char *gplace(Expr *e);
static char *gborrow(Expr *e);

static void flush_pend(int mark) {
    for (int i = pend.n - 1; i >= mark; i--) {
        char *d = dr(pend.a[i].t, pend.a[i].name);
        if (*d) emit("%s", d);
    }
    pend.n = mark;
}

static int has_side(Expr *e) {
    if (!e) return 0;
    switch (e->kind) {
    case E_CALL: case E_REPEAT: return 1;
    case E_IDENT: return e->var && !is_copy(e->ty) && e->ty->kind != TY_REF;
    case E_BIN:
        if (is_strlike(e->a->ty) && e->op == P_PLUS) return 1;
        return has_side(e->a) || has_side(e->b);
    default: {
        if (has_side(e->a) || has_side(e->b)) return 1;
        for (int i = 0; i < e->nargs; i++) if (has_side(e->args[i])) return 1;
        return 0;
    }
    }
}

static char *spill_e(Expr *e, char *s) {
    if (e->cv || !is_copy(e->ty)) return s;
    char *t = newtmp();
    emit("%s %s = %s;", ct(e->ty), t, s);
    return t;
}

static char **gen_list(Expr **es, int n) {
    char **r = xalloc(sizeof(char *) * (size_t)(n + 1));
    int *later = xalloc(sizeof(int) * (size_t)(n + 1));
    int any = 0;
    for (int i = n - 1; i >= 0; i--) { later[i] = any; if (has_side(es[i])) any = 1; }
    for (int i = 0; i < n; i++) {
        r[i] = gv(es[i]);
        if (later[i]) r[i] = spill_e(es[i], r[i]);
    }
    return r;
}

static char *cv_str(Expr *e) {
    if (e->cv == CV_INT) {
        if (e->cint == INT64_MIN) return "(-INT64_C(9223372036854775807)-1)";
        return xfmt("INT64_C(%lld)", (long long)e->cint);
    }
    if (e->cv == CV_BOOL) return e->cint ? "true" : "false";
    double v = e->cfloat;
    if (v != v) return "(0.0/0.0)";
    if (v > 1.7976931348623157e308) return "(1.0/0.0)";
    if (v < -1.7976931348623157e308) return "(-1.0/0.0)";
    char b[64];
    snprintf(b, sizeof b, "%.17g", v);
    if (!strpbrk(b, ".eE")) strcat(b, ".0");
    return xstrdup(b);
}

static char *lit_str(Expr *e) {
    int id = nlits++;
    Buf b = {0};
    for (int i = 0; i < e->slen; i++) {
        unsigned char c = (unsigned char)e->s[i];
        if (c >= 32 && c < 127 && c != '"' && c != '\\' && c != '?') buf_putc(&b, (char)c);
        else buf_printf(&b, "\\%03o", c);
    }
    buf_printf(&lits, "static w_str K%d = {(char *)\"%s\", %d, 0};\n", id, b.p ? b.p : "", e->slen);
    return xfmt("(&K%d)", id);
}

static char *gbase(Expr *x) {
    if (x->ty->kind == TY_REF) return xfmt("(*%s)", gv(x));
    if (is_place(x)) return gplace(x);
    char *v = gv(x), *t = newtmp();
    emit("%s %s = %s;", ct(x->ty), t, v);
    if (needs_drop(x->ty)) { Pend p = { t, x->ty }; vpush(pend, p); }
    return t;
}

static char *gplace(Expr *e) {
    switch (e->kind) {
    case E_IDENT: return xfmt("v%d", e->var->id);
    case E_DEREF: return xfmt("(*%s)", gv(e->a));
    case E_FIELD: return xfmt("%s.f_%s", gbase(e->a), e->name);
    case E_INDEX: {
        Type *st = strip_ref(e->a->ty);
        char *b = gbase(e->a);
        char *i = gv(e->b);
        int loc = locof(e->loc);
        if (st->kind == TY_LIST)
            return e->safe ? xfmt("%s.p[%s]", b, i) : xfmt("%s.p[w_chk(%s, %s.len, %d)]", b, i, b, loc);
        return e->safe ? xfmt("%s.a[%s]", b, i) : xfmt("%s.a[w_chk(%s, INT64_C(%lld), %d)]", b, i, (long long)st->n, loc);
    }
    default: break;
    }
    return "0";
}

static char *gborrow(Expr *e) {
    if (e->ty->kind == TY_REF) return gv(e);
    if (is_place(e)) return xfmt("&(%s)", gplace(e));
    char *v = gv(e), *t = newtmp();
    emit("%s %s = %s;", ct(e->ty), t, v);
    if (needs_drop(e->ty)) { Pend p = { t, e->ty }; vpush(pend, p); }
    return xfmt("&%s", t);
}

static int next_job;
static char *gen_spawn(Expr *e, int loc) {
    FnDecl *f = e->fn;
    int sid = next_job++;
    const char *jt = xfmt("J%d", sid);
    const char *tt = xfmt("tr%d", sid);
    int unit = !f->ret || f->ret->kind == TY_UNIT;
    char **a = gen_list(e->args, e->nargs);
    Buf jd = {0};
    buf_printf(&jd, "typedef struct {\n");
    for (int i = 0; i < e->nargs; i++) buf_printf(&jd, "    %s a%d;\n", ct(e->args[i]->ty), i);
    if (e->nargs == 0) buf_puts(&jd, "    char unused;\n");
    buf_printf(&jd, "} %s;\n", jt);
    buf_printf(&jd, "static void *%s(void *p) {\n    %s *j = (%s *)p;\n", tt, jt, jt);
    Buf call = {0};
    buf_printf(&call, "%s(", fname(f));
    for (int i = 0; i < e->nargs; i++) buf_printf(&call, "%sj->a%d", i ? ", " : "", i);
    buf_putc(&call, ')');
    if (unit) {
        buf_printf(&jd, "    %s;\n    w_free(j, (int64_t)sizeof *j);\n    w_cstr_cleanup();\n    return NULL;\n}\n", call.p);
    } else {
        buf_printf(&jd, "    %s r = %s;\n    %s *out;\n", ct(f->ret), call.p, ct(f->ret));
        buf_puts(&jd, "    w_free(j, (int64_t)sizeof *j);\n");
        buf_printf(&jd, "    out = (%s *)w_alloc((int64_t)sizeof *out, %d);\n    *out = r;\n    w_cstr_cleanup();\n    return out;\n}\n", ct(f->ret), loc);
    }
    buf_puts(&jobs, jd.p);
    char *t = newtmp();
    emit("%s *%s = (%s *)w_alloc((int64_t)sizeof *%s, %d);", jt, t, jt, t, loc);
    for (int i = 0; i < e->nargs; i++) emit("%s->a%d = %s;", t, i, a[i]);
    char *h = newtmp();
    Type *ht = e->ty;
    emit("%s %s = {w_thread_spawn(%s, %s, %d), NULL, 1};", ct(ht), h, tt, t, loc);
    return h;
}

static char *gen_call(Expr *e) {
    int loc = locof(e->loc);
    if (e->sd) {
        char **a = gen_list(e->args, e->nargs);
        Buf b = {0};
        buf_printf(&b, "(%s){", ct(e->sd->ty));
        for (int i = 0; i < e->nargs; i++) buf_printf(&b, "%s%s", i ? ", " : "", a[i]);
        buf_putc(&b, '}');
        return b.p;
    }
    if (e->builtin == B_SPAWN) return gen_spawn(e, loc);
    if (e->fn) {
        char **a = gen_list(e->args, e->nargs);
        Buf b = {0};
        buf_printf(&b, "%s(", fname(e->fn));
        for (int i = 0; i < e->nargs; i++) buf_printf(&b, "%s%s", i ? ", " : "", a[i]);
        buf_putc(&b, ')');
        if (!e->fn->is_async && (!e->fn->ret || e->fn->ret->kind == TY_UNIT)) { emit("%s;", b.p); return "0"; }
        char *t = newtmp();
        emit("%s %s = %s;", ct(e->ty ? e->ty : e->fn->ret), t, b.p);
        return t;
    }
    Expr **A = e->args;
    switch (e->builtin) {
    case B_PRINT: {
        int n = e->nargs;
        char **s = xalloc(sizeof(char *) * (size_t)(n + 1));
        int *lside = xalloc(sizeof(int) * (size_t)(n + 1)), any = 0;
        for (int i = n - 1; i >= 0; i--) { lside[i] = any; if (has_side(A[i])) any = 1; }
        for (int i = 0; i < n; i++) {
            Type *st = strip_ref(A[i]->ty);
            if (st->kind == TY_STR) s[i] = gborrow(A[i]);
            else {
                char *v = gv(A[i]);
                if (A[i]->ty->kind == TY_REF) v = xfmt("(*%s)", v);
                else if (lside[i]) v = spill_e(A[i], v);
                s[i] = v;
            }
        }
        for (int i = 0; i < n; i++) {
            if (i) emit("w_print_sep();");
            Type *st = strip_ref(A[i]->ty);
            switch (st->kind) {
            case TY_STR: emit("w_print_str(%s);", s[i]); break;
            case TY_FLOAT: emit("w_print_float(%s);", s[i]); break;
            case TY_BOOL: emit("w_print_bool(%s);", s[i]); break;
            default: emit("w_print_int(%s);", s[i]); break;
            }
        }
        emit("w_print_nl();");
        return "0";
    }
    case B_LEN: {
        Type *st = strip_ref(A[0]->ty);
        if (st->kind == TY_CHAN) return xfmt("w_chan_len((%s)->c)", gborrow(A[0]));
        if (st->kind == TY_ARRAY) {
            if (has_side(A[0])) (void)gbase(A[0]);
            return xfmt("INT64_C(%lld)", (long long)st->n);
        }
        return xfmt("(%s)->len", gborrow(A[0]));
    }
    case B_PUSH: {
        char *p = gv(A[0]);
        char *v = gv(A[1]);
        emit("pu_%s(%s, %s, %d);", ct(A[0]->ty->elem), p, v, loc);
        return "0";
    }
    case B_POP: {
        char *p = gv(A[0]);
        char *t = newtmp();
        emit("%s %s = po_%s(%s, %d);", ct(e->ty), t, ct(A[0]->ty->elem), p, loc);
        return t;
    }
    case B_CLEAR: {
        char *p = gv(A[0]);
        emit("%s", dr(A[0]->ty->elem, xfmt("(*%s)", p)));
        return "0";
    }
    case B_CLONE: {
        Type *st = strip_ref(A[0]->ty);
        char *p = gborrow(A[0]);
        char *t = newtmp();
        emit("%s %s = %s;", ct(st), t, cl(st, xfmt("(*%s)", p), xfmt("%d", loc)));
        return t;
    }
    case B_TO_STR: {
        if (is_strlike(A[0]->ty)) {
            char *p = gborrow(A[0]), *t0 = newtmp();
            emit("w_str %s = w_str_clone(%s, %d);", t0, p, loc);
            return t0;
        }
        char *v = gv(A[0]), *t = newtmp();
        const char *fn = A[0]->ty->kind == TY_INT ? "w_i2s" : A[0]->ty->kind == TY_FLOAT ? "w_f2s" : "w_b2s";
        emit("w_str %s = %s(%s, %d);", t, fn, v, loc);
        return t;
    }
    case B_TO_FLOAT: return xfmt("((double)%s)", gv(A[0]));
    case B_TO_INT: return xfmt("w_f2i(%s, %d)", gv(A[0]), loc);
    case B_SQRT: return xfmt("sqrt(%s)", gv(A[0]));
    case B_FABS: return xfmt("fabs(%s)", gv(A[0]));
    case B_ABS: return xfmt("w_abs(%s, %d)", gv(A[0]), loc);
    case B_MIN: case B_MAX: case B_WADD: case B_WSUB: case B_WMUL: {
        char **a = gen_list(A, 2);
        const char *fn = e->builtin == B_MIN ? "w_min" : e->builtin == B_MAX ? "w_max" : e->builtin == B_WADD ? "w_wadd" : e->builtin == B_WSUB ? "w_wsub" : "w_wmul";
        return xfmt("%s(%s, %s)", fn, a[0], a[1]);
    }
    case B_CHAR_AT: {
        char *p = gborrow(A[0]);
        char *i = gv(A[1]);
        return xfmt("w_char_at(%s, %s, %d)", p, i, loc);
    }
    case B_SUBSTR: {
        char *p = gborrow(A[0]);
        char *a = gv(A[1]);
        if (has_side(A[2])) a = spill_e(A[1], a);
        char *b = gv(A[2]), *t = newtmp();
        emit("w_str %s = w_substr(%s, %s, %s, %d);", t, p, a, b, loc);
        return t;
    }
    case B_ASSERT: {
        char *c = gv(A[0]);
        emit("if (!(%s)) w_panic(%d, \"assertion failed\");", c, loc);
        return "0";
    }
    case B_READ_FILE: {
        char *p = gborrow(A[0]), *t = newtmp();
        emit("w_str %s = w_read_file(%s, %d);", t, p, loc);
        return t;
    }
    case B_WRITE_FILE: {
        char *p = gborrow(A[0]);
        char *q = gborrow(A[1]);
        emit("w_write_file(%s, %s, %d);", p, q, loc);
        return "0";
    }
    case B_SLEEP: {
        char *v = gv(A[0]);
        emit("w_sleep(%s, %d);", v, loc);
        return "0";
    }
    case B_SEND: {
        Type *el = strip_ref(A[0]->ty)->elem;
        char *p = gborrow(A[0]);
        if (el && needs_drop(el)) {
            char *v = gv(A[1]);
            emit("w_chan_send((%s)->c, &%s, (int64_t)sizeof %s, %d);", p, v, v, loc);
        } else {
            char *v = gborrow(A[1]);
            emit("w_chan_send((%s)->c, %s, (int64_t)sizeof(%s), %d);", p, v, ct(el), loc);
        }
        return "0";
    }
    case B_RECV: {
        Type *el = strip_ref(A[0]->ty)->elem;
        char *p = gborrow(A[0]);
        char *t = newtmp();
        emit("%s %s;", ct(el), t);
        emit("w_chan_recv((%s)->c, &%s, (int64_t)sizeof %s, %d);", p, t, t, loc);
        return t;
    }
    case B_CLOSE_CHAN: {
        char *p = gborrow(A[0]);
        emit("w_chan_close((%s)->c);", p);
        return "0";
    }
    case B_SHARE: {
        Type *cty = strip_ref(A[0]->ty);
        char *p = gborrow(A[0]);
        char *t = newtmp();
        emit("w_chan_share((%s)->c);", p);
        emit("%s %s = {(%s)->c, 1};", ct(cty), t, p);
        return t;
    }
    case B_AWAIT: {
        Type *tk = A[0]->ty;
        Type *rt_ = tk->elem;
        char *h = gv(A[0]);
        if (!rt_ || rt_->kind == TY_UNIT) {
            emit("w_task_await(%s.t, NULL, 0, %d);", h, loc);
            emit("%s.live = 0;", h);
            return "0";
        }
        char *t = newtmp();
        emit("%s %s;", ct(rt_), t);
        emit("w_task_await(%s.t, &%s, (int64_t)sizeof %s, %d);", h, t, t, loc);
        emit("%s.live = 0;", h);
        return t;
    }
    case B_JOIN: {
        Type *ht = A[0]->ty;
        Type *rt_ = ht->elem;
        char *h = gv(A[0]);
        char *t = newtmp();
        emit("void *%s = w_thread_join(%s.th, %d);", t, h, loc);
        emit("%s.live = 0;", h);
        if (!rt_ || rt_->kind == TY_UNIT) {
            emit("w_free(%s, (int64_t)sizeof(void *));", t);
            return "0";
        }
        char *r = newtmp();
        emit("%s %s = *((%s *)%s);", ct(rt_), r, ct(rt_), t);
        emit("w_free(%s, (int64_t)sizeof(%s));", t, ct(rt_));
        return r;
    }
    }
    return "0";
}

static char *gv(Expr *e) {
    int loc = locof(e->loc);
    if (e->cv) return cv_str(e);
    switch (e->kind) {
    case E_STR: return lit_str(e);
    case E_IDENT: {
        Var *v = e->var;
        char *n = xfmt("v%d", v->id);
        if (!is_copy(v->ty) && v->ty->kind != TY_REF) {
            char *t = newtmp();
            emit("%s %s = %s;", ct(v->ty), t, n);
            emit("%s = (%s){0};", n, ct(v->ty));
            return t;
        }
        return n;
    }
    case E_BIN: {
        int op = e->op;
        if (op == K_AND || op == K_OR) {
            char *a = gv(e->a);
            if (has_side(e->b)) {
                char *t = newtmp();
                emit("bool %s = %s;", t, a);
                emit(op == K_AND ? "if (%s) {" : "if (!%s) {", t);
                indent++;
                int mark = pend.n;
                char *b = gv(e->b);
                emit("%s = %s;", t, b);
                flush_pend(mark);
                indent--;
                emit("}");
                return t;
            }
            return xfmt("(%s %s %s)", a, op == K_AND ? "&&" : "||", gv(e->b));
        }
        if (is_strlike(e->a->ty)) {
            char *pa = gborrow(e->a);
            char *pb = gborrow(e->b);
            if (op == P_PLUS) {
                char *t = newtmp();
                emit("w_str %s = w_concat(%s, %s, %d);", t, pa, pb, loc);
                return t;
            }
            return xfmt(op == P_EQEQ ? "w_str_eq(%s, %s)" : "(!w_str_eq(%s, %s))", pa, pb);
        }
        char *a = gv(e->a);
        if (has_side(e->b)) a = spill_e(e->a, a);
        char *b = gv(e->b);
        if (e->a->ty->kind == TY_INT) {
            switch (op) {
            case P_PLUS: return xfmt("w_add(%s, %s, %d)", a, b, loc);
            case P_MINUS: return xfmt("w_sub(%s, %s, %d)", a, b, loc);
            case P_STAR: return xfmt("w_mul(%s, %s, %d)", a, b, loc);
            case P_SLASH: return xfmt("w_div(%s, %s, %d)", a, b, loc);
            case P_PCT: return xfmt("w_rem(%s, %s, %d)", a, b, loc);
            default: break;
            }
        }
        const char *o = "==";
        switch (op) {
        case P_PLUS: o = "+"; break; case P_MINUS: o = "-"; break; case P_STAR: o = "*"; break;
        case P_SLASH: o = "/"; break; case P_EQEQ: o = "=="; break; case P_NE: o = "!="; break;
        case P_LT: o = "<"; break; case P_LE: o = "<="; break; case P_GT: o = ">"; break; case P_GE: o = ">="; break;
        }
        return xfmt("(%s %s %s)", a, o, b);
    }
    case E_NEG:
        if (e->ty->kind == TY_INT) return xfmt("w_neg(%s, %d)", gv(e->a), loc);
        return xfmt("(-(%s))", gv(e->a));
    case E_NOT: return xfmt("(!%s)", gv(e->a));
    case E_DEREF: return xfmt("(*%s)", gv(e->a));
    case E_ADDR:
        if (e->a->ty->kind == TY_REF) return gv(e->a);
        return xfmt("&(%s)", gplace(e->a));
    case E_CALL: return gen_call(e);
    case E_FIELD: case E_INDEX: return gplace(e);
    case E_ARRAY: {
        char **a = gen_list(e->args, e->nargs);
        Buf b = {0};
        buf_printf(&b, "(%s){{", ct(e->ty));
        for (int i = 0; i < e->nargs; i++) buf_printf(&b, "%s%s", i ? ", " : "", a[i]);
        buf_puts(&b, "}}");
        return b.p;
    }
    case E_REPEAT: {
        char *v = gv(e->a), *t = newtmp();
        emit("%s %s;", ct(e->ty), t);
        emit("for (int64_t i_ = 0; i_ < %lld; i_++) %s.a[i_] = %s;", (long long)e->ty->n, t, v);
        return t;
    }
    case E_LISTNEW: return xfmt("(%s){0}", ct(e->ty));
    case E_CHANNEW: return xfmt("(%s){w_chan_new(), 1}", ct(e->ty));
    default: break;
    }
    return "0";
}

static void push_scope(void) { scopes[nscopes].n = 0; nscopes++; }
static void pop_scope(void) { nscopes--; }
static void scope_add(Var *v) { vpush(scopes[nscopes - 1], v); }
static void emit_scope_drops(int from) {
    for (int s = nscopes - 1; s >= from; s--)
        for (int k = scopes[s].n - 1; k >= 0; k--) {
            Var *v = scopes[s].a[k];
            char *d = dr(v->ty, xfmt("v%d", v->id));
            if (*d) emit("%s", d);
        }
}

static void gen_body(Block *b);

static void gen_stmt(Stmt *s) {
    int mark = pend.n;
    switch (s->kind) {
    case S_LET: {
        Var *v = s->var;
        if (s->e) {
            char *val = gv(s->e);
            emit("%s v%d = %s;", ct(v->ty), v->id, val);
        } else emit("%s v%d = {0};", ct(v->ty), v->id);
        flush_pend(mark);
        if (needs_drop(v->ty)) scope_add(v);
        break;
    }
    case S_ASSIGN: {
        int loc = locof(s->loc);
        Type *lt = s->lhs->ty;
        if (s->op == 0) {
            char *val = gv(s->e);
            char *pl = gplace(s->lhs);
            if (needs_drop(lt)) emit("%s", dr(lt, pl));
            emit("%s = %s;", pl, val);
        } else if (lt->kind == TY_STR) {
            char *p = gborrow(s->e);
            char *pl = gplace(s->lhs);
            emit("w_str_append(&%s, %s, %d);", pl, p, loc);
        } else {
            char *val = gv(s->e);
            char *pl = gplace(s->lhs);
            if (lt->kind == TY_INT) {
                const char *fn = s->op == P_PLUSEQ ? "w_add" : s->op == P_MINUSEQ ? "w_sub" : s->op == P_STAREQ ? "w_mul" : s->op == P_SLASHEQ ? "w_div" : "w_rem";
                emit("%s = %s(%s, %s, %d);", pl, fn, pl, val, loc);
            } else {
                const char *o = s->op == P_PLUSEQ ? "+" : s->op == P_MINUSEQ ? "-" : s->op == P_STAREQ ? "*" : "/";
                emit("%s = %s %s %s;", pl, pl, o, val);
            }
        }
        flush_pend(mark);
        break;
    }
    case S_EXPR: {
        char *v = gv(s->e);
        if (s->e->ty->kind != TY_UNIT && needs_drop(s->e->ty)) emit("%s", dr(s->e->ty, v));
        flush_pend(mark);
        break;
    }
    case S_IF: {
        char *c = gv(s->e), *t = newtmp();
        emit("bool %s = %s;", t, c);
        flush_pend(mark);
        emit("if (%s) {", t);
        indent++; gen_body(s->body); indent--;
        if (s->els) { emit("} else {"); indent++; gen_body(s->els); indent--; }
        emit("}");
        break;
    }
    case S_WHILE: {
        emit("for (;;) {");
        indent++;
        if (!(s->e->cv == CV_BOOL && s->e->cint)) {
            char *c = gv(s->e), *t = newtmp();
            emit("bool %s = %s;", t, c);
            flush_pend(mark);
            emit("if (!%s) break;", t);
        }
        lbase[nloopsc++] = nscopes;
        gen_body(s->body);
        nloopsc--;
        indent--;
        emit("}");
        break;
    }
    case S_FOR: {
        Var *v = s->var;
        emit("{");
        indent++;
        if (s->e2) {
            char *lo = gv(s->e);
            if (has_side(s->e2)) lo = spill_e(s->e, lo);
            char *hi = gv(s->e2);
            char *tl = newtmp(), *th = newtmp();
            emit("int64_t %s = %s, %s = %s;", tl, lo, th, hi);
            flush_pend(mark);
            emit("for (int64_t v%d = %s; v%d < %s; v%d++) {", v->id, tl, v->id, th, v->id);
        } else {
            Type *st = strip_ref(s->e->ty);
            char *base = gbase(s->e);
            char *n = newtmp(), *k = newtmp();
            if (st->kind == TY_LIST) emit("int64_t %s = %s.len;", n, base);
            else emit("int64_t %s = %lld;", n, (long long)st->n);
            flush_pend(mark);
            emit("for (int64_t %s = 0; %s < %s; %s++) {", k, k, n, k);
            indent++;
            emit("%s v%d = %s.%s[%s];", ct(v->ty), v->id, base, st->kind == TY_LIST ? "p" : "a", k);
            indent--;
        }
        indent++;
        lbase[nloopsc++] = nscopes;
        gen_body(s->body);
        nloopsc--;
        indent--;
        emit("}");
        indent--;
        emit("}");
        break;
    }
    case S_RETURN: {
        int unit = !curf->ret || curf->ret->kind == TY_UNIT;
        char *t = NULL;
        if (s->e && !unit) {
            char *v = gv(s->e);
            t = newtmp();
            emit("%s %s = %s;", ct(curf->ret), t, v);
        } else if (s->e) gv(s->e);
        flush_pend(mark);
        emit_scope_drops(0);
        if (depthon) emit("w_depth--;");
        if (t) emit("return %s;", t); else emit("return;");
        break;
    }
    case S_BREAK:
        emit_scope_drops(lbase[nloopsc - 1]);
        emit("break;");
        break;
    case S_CONTINUE:
        emit_scope_drops(lbase[nloopsc - 1]);
        emit("continue;");
        break;
    default: break;
    }
}

static void gen_body(Block *b) {
    push_scope();
    for (int i = 0; i < b->n; i++) gen_stmt(b->s[i]);
    emit_scope_drops(nscopes - 1);
    pop_scope();
}

static char *fn_sig_named(FnDecl *f, const char *name) {
    Buf b = {0};
    buf_printf(&b, "%s %s(", (!f->ret || f->ret->kind == TY_UNIT) ? "void" : ct(f->ret), name);
    if (f->np == 0) buf_puts(&b, "void");
    for (int i = 0; i < f->np; i++) buf_printf(&b, "%s%s v%d", i ? ", " : "", ct(f->params[i].ty), f->params[i].var->id);
    buf_putc(&b, ')');
    return b.p;
}
static char *fn_sig(FnDecl *f) { return fn_sig_named(f, fname(f)); }

/* an `extern fn` becomes a normal looking function that converts the arguments and calls the C symbol,
 * so every call site is emitted like any other call */
static int next_ext;
static void gen_extern(FnDecl *f) {
    int id = next_ext++;
    int unit = !f->ret || f->ret->kind == TY_UNIT;
    Buf decl = {0}, call = {0};
    int handle = !unit && f->ret->kind == TY_STRUCT;
    buf_printf(&decl, "extern %s w_ext%d(", unit ? "void" : f->ret->kind == TY_FLOAT ? "double" : f->cint_ret ? "int" : "int64_t", id);
    if (f->np == 0) buf_puts(&decl, "void");
    for (int i = 0; i < f->np; i++) {
        Type *t = f->params[i].ty;
        const char *c = t->kind == TY_FLOAT ? "double" : t->kind == TY_REF && t->elem->kind == TY_STR ? "const char *" : f->cint_param[i] ? "int" : "int64_t";
        buf_printf(&decl, "%s%s", i ? ", " : "", c);
        int vid = f->params[i].var->id;
        if (i) buf_puts(&call, ", ");
        if (t->kind == TY_REF && t->elem->kind == TY_STRUCT) buf_printf(&call, "v%d->h", vid);
        else if (t->kind == TY_STRUCT) buf_printf(&call, "v%d.h", vid);
        else if (t->kind == TY_REF) buf_printf(&call, "w_cstr(%d, v%d)", locof(f->loc), vid);
        else if (f->cint_param[i]) buf_printf(&call, "w_to_cint(%d, v%d)", locof(f->loc), vid);
        else buf_printf(&call, "v%d", vid);
    }
    buf_printf(&decl, ") __asm__(W_SYM(\"%s\"));\n", f->name);
    buf_puts(&protos, decl.p);
    char *sig = fn_sig(f);
    buf_printf(&protos, "static inline %s;\n", sig);
    if (handle) {
        const char *rt = ct(f->ret);
        buf_printf(&funcs, "static inline %s {\n    %s r;\n    r.h = w_ext%d(%s);\n    if (!r.h) w_panic(%d, \"C returned a null handle\");\n    return r;\n}\n\n",
                   sig, rt, id, call.p ? call.p : "", locof(f->loc));
        return;
    }
    buf_printf(&funcs, "static inline %s {\n    %sw_ext%d(%s);\n}\n\n", sig, unit ? "" : "return ", id, call.p ? call.p : "");
}

static void gen_async_support(FnDecl *f, const char *inner) {
    int loc = locof(f->loc);
    int unit = !f->ret || f->ret->kind == TY_UNIT;
    char *key = mangle(f->key);
    Type tk;
    memset(&tk, 0, sizeof tk);
    tk.kind = TY_TASK;
    tk.elem = f->ret ? f->ret : ty_unit;
    Buf b = {0};
    buf_printf(&b, "typedef struct { w_task *t;");
    for (int i = 0; i < f->np; i++) buf_printf(&b, " %s a%d;", ct(f->params[i].ty), i);
    buf_printf(&b, " } A_%s;\n", key);
    buf_printf(&b, "static void %s__body(void *w_p) {\n    A_%s *w_a = (A_%s *)w_p;\n", fname(f), key, key);
    if (unit) {
        buf_printf(&b, "    %s(", inner);
        for (int i = 0; i < f->np; i++) buf_printf(&b, "%sw_a->a%d", i ? ", " : "", i);
        buf_printf(&b, ");\n    w_task_set_result(w_a->t, NULL, 0, %d);\n}\n", loc);
    } else {
        buf_printf(&b, "    %s w_r = %s(", ct(f->ret), inner);
        for (int i = 0; i < f->np; i++) buf_printf(&b, "%sw_a->a%d", i ? ", " : "", i);
        buf_printf(&b, ");\n    w_task_set_result(w_a->t, &w_r, (int64_t)sizeof w_r, %d);\n}\n", loc);
    }
    buf_printf(&b, "static inline %s %s(", ct(&tk), fname(f));
    if (f->np == 0) buf_puts(&b, "void");
    for (int i = 0; i < f->np; i++) buf_printf(&b, "%s%s v%d", i ? ", " : "", ct(f->params[i].ty), f->params[i].var->id);
    buf_printf(&b, ") {\n    A_%s *w_p = (A_%s *)w_alloc((int64_t)sizeof *w_p, %d);\n", key, key, loc);
    for (int i = 0; i < f->np; i++) buf_printf(&b, "    w_p->a%d = v%d;\n", i, f->params[i].var->id);
    buf_puts(&b, "    w_p->t = NULL;\n");
    buf_printf(&b, "    w_task *w_t = w_task_new(%s__body, w_p, (int64_t)sizeof *w_p, (int64_t)%s, %d);\n",
               fname(f), unit ? "0" : xfmt("sizeof(%s)", ct(f->ret)), loc);
    buf_printf(&b, "    %s w_h = {w_t, 1};\n    return w_h;\n}\n\n", ct(&tk));
    buf_printf(&protos, "static inline %s %s(", ct(&tk), fname(f));
    if (f->np == 0) buf_puts(&protos, "void");
    for (int i = 0; i < f->np; i++) buf_printf(&protos, "%s%s v%d", i ? ", " : "", ct(f->params[i].ty), f->params[i].var->id);
    buf_puts(&protos, ");\n");
    buf_puts(&jobs, b.p);
}

static void gen_fn(FnDecl *f) {
    if (f->is_extern) { gen_extern(f); return; }
    curf = f;
    Buf body = {0};
    out = &body;
    indent = 1; nscopes = 0; nloopsc = 0; pend.n = 0;
    push_scope();
    for (int i = 0; i < f->np; i++)
        if (needs_drop(f->params[i].ty)) scope_add(f->params[i].var);
    depthon = f->recursive;
    if (depthon) emit("if (W_UNLIKELY(++w_depth > w_depth_max)) w_stack_overflow(%d);", locof(f->loc));
    gen_body(f->body);
    int unit = !f->ret || f->ret->kind == TY_UNIT;
    if (unit) {
        emit_scope_drops(0);
        if (depthon) emit("w_depth--;");
    } else emit("w_unreachable();");
    pop_scope();
    char *body_name = f->is_async ? xfmt("%s__inner", mangle(f->key)) : fname(f);
    char *sig = fn_sig_named(f, body_name);
    buf_printf(&protos, "static %s%s;\n", f->recursive ? "" : "inline ", sig);
    buf_printf(&funcs, "static %s%s {\n%s}\n\n", f->recursive ? "" : "inline ", sig, body.p ? body.p : "");
    if (f->is_async) gen_async_support(f, body_name);
}

static void mark_reach(FnDecl *root) {
    int n = P.fns.n, depth = 0, top = 0, order = 0;
    for (int i = 0; i < n; i++) P.fns.a[i]->idx1 = i + 1;
    int *num = xalloc((size_t)n * sizeof *num);
    int *low = xalloc((size_t)n * sizeof *low);
    int *next = xalloc((size_t)n * sizeof *next);
    int *path = xalloc((size_t)n * sizeof *path);
    int *stk = xalloc((size_t)n * sizeof *stk);
    unsigned char *open = xalloc((size_t)n);
    int v = root->idx1 - 1;
    for (;;) {
        if (!num[v]) {
            num[v] = low[v] = ++order;
            P.fns.a[v]->reachable = 1;
            path[depth++] = v;
            stk[top++] = v;
            open[v] = 1;
        }
        FnDecl *f = P.fns.a[v];
        if (next[v] < f->calls.n) {
            FnDecl *c = f->calls.a[next[v]++];
            int w = c->idx1 - 1;
            if (c == f) f->recursive = 1;
            if (!num[w]) v = w;
            else if (open[w] && num[w] < low[v]) low[v] = num[w];
            continue;
        }
        if (low[v] == num[v]) {
            int cycle = stk[top - 1] != v, w;
            do {
                w = stk[--top];
                open[w] = 0;
                if (cycle) P.fns.a[w]->recursive = 1;
            } while (w != v);
        }
        if (--depth == 0) break;
        int u = path[depth - 1];
        if (low[v] < low[u]) low[u] = low[v];
        v = u;
    }
    xfree(num); xfree(low); xfree(next); xfree(path); xfree(stk); xfree(open);
}

char *gen_c(int *nreach) {
    FnDecl *m = find_fn("main");
    mark_reach(m);
    int count = 0;
    for (int i = 0; i < P.fns.n; i++)
        if (P.fns.a[i]->reachable && P.fns.a[i]->ntparams == 0) { gen_fn(P.fns.a[i]); count++; }
    if (nreach) *nreach = count;

    Buf all = {0};
    buf_puts(&all, "/* generated by the CodeFun compiler */\n"
                   "#if defined(__GNUC__)   /* the runtime and type helpers are emitted whole; the C compiler drops unused ones */\n"
                   "#pragma GCC diagnostic ignored \"-Wunused-function\"\n"
                   "#pragma GCC diagnostic ignored \"-Wunused-variable\"\n"
                   "#pragma GCC diagnostic ignored \"-Wunused-but-set-variable\"\n"
                   "#endif\n"
                   "#include \"codefun_rt.h\"\n\n");
    buf_puts(&all, "static const char *const w_files[] = {");
    for (int i = 0; i < nfiles; i++) {
        buf_putc(&all, '"');
        for (const char *p = srcs[i].path; *p; p++) { if (*p == '"' || *p == '\\') buf_putc(&all, '\\'); buf_putc(&all, *p); }
        buf_puts(&all, "\", ");
    }
    buf_puts(&all, "0};\n");
    if (lits.p) buf_puts(&all, lits.p);
    if (types.p) buf_puts(&all, types.p);
    if (tfuncs.p) buf_puts(&all, tfuncs.p);
    if (protos.p) buf_puts(&all, protos.p);
    buf_puts(&all, "\n");
    if (jobs.p) buf_puts(&all, jobs.p);
    if (funcs.p) buf_puts(&all, funcs.p);
    buf_printf(&all, "int main(void) {\n    w_init(%lld, %lld, %lld, %lld, %lld, w_files);\n",
               (long long)lim.memmb, (long long)lim.stack, (long long)lim.outmb, (long long)lim.cpu, (long long)lim.filemb);
    for (int i = 0; i < P.permits.n; i++) {
        Permit *p = &P.permits.a[i];
        if (p->kind > 1 || p->modi != 0) continue;
        buf_printf(&all, "    w_allow(%d, \"", p->kind);
        for (const char *q = p->path; *q; q++) { if (*q == '"' || *q == '\\') buf_putc(&all, '\\'); buf_putc(&all, *q); }
        buf_puts(&all, "\");\n");
    }
    buf_printf(&all, "    %s();\n    w_flush();\n    w_leakcheck();\n    return 0;\n}\n", fname(m));
    return all.p;
}
