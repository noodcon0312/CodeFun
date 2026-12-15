#define _XOPEN_SOURCE 700
#include "codefun.h"
#include <sys/stat.h>
#include <setjmp.h>

Prog P;

static TokVec T;
static int pp;
static jmp_buf jb;
static char *mod0;
static ModInfo *mi;
static int rdepth, udepth;
static int bdepth, edepth;
#define MAX_EXPR_DEPTH 500
#define MAX_UNARY_DEPTH 2000
#define MAX_BLOCK_DEPTH 60
#define MAX_MODULES 4096
static StrVec root_alias;
static int sids;
typedef struct { char *name; Loc loc; } PendImport;
VEC(PendVec, PendImport);
static PendVec pend;

char *mkkey(const char *mod, const char *name) {
    if (!mod || !mod[0]) return xstrdup(name);
    return xfmt("%s.%s", mod, name);
}
const char *canon_key(const char *key) {
    const char *dot = strchr(key, '.');
    if (!dot) return key;
    size_t n = (size_t)(dot - key);
    for (int i = 0; i < root_alias.n; i++)
        if (strlen(root_alias.a[i]) == n && strncmp(root_alias.a[i], key, n) == 0) return dot + 1;
    return key;
}

static Token *cur(void) { return &T.a[pp]; }
static Token *peekk(int k) { int i = pp + k; if (i >= T.n) i = T.n - 1; return &T.a[i]; }
static int at(int k) { return cur()->k == k; }
static Token *adv(void) { Token *t = cur(); if (t->k != T_EOF) pp++; return t; }
static int accept(int k) { if (at(k)) { adv(); return 1; } return 0; }

static const char *tdesc(Token *t) {
    if (t->k == T_IDENT) return xfmt("`%s`", t->s);
    if (t->k == T_INT) return "an integer";
    if (t->k == T_STR) return "a string";
    return tok_name(t->k);
}
static void perr(Loc l, const char *help, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    char buf[512]; vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Diag *d = derr("0001", "syntax", l, "%s", buf);
    dlabel(d, "%s", buf);
    if (help) dhelp(d, "%s", help);
    longjmp(jb, 1);
}
static Token *expect(int k) {
    if (!at(k)) {
        Token *t = cur();
        perr(t->loc, NULL, "expected %s, found %s", tok_name(k), tdesc(t));
    }
    return adv();
}
static char *expect_ident(void) { return expect(T_IDENT)->s; }

static int mod_index(void) {
    for (int i = 0; i < P.mods.n; i++) if (P.mods.a[i] == mi) return i;
    return 0;
}
static Expr *mke(int kind, Loc l) { Expr *e = xalloc(sizeof(Expr)); e->kind = kind; e->loc = l; return e; }
static Type *mkt(int kind, Loc l) { Type *t = xalloc(sizeof(Type)); t->kind = kind; t->loc = l; return t; }
static Expr *fin(Expr *e) {
    Token *p = &T.a[pp - 1];
    int len = p->loc.off + p->loc.len - e->loc.off;
    e->loc.len = len < 1 ? 1 : len;
    return e;
}

static Type *parse_type_inner(void);
static Type *parse_type(void) {
    if (++rdepth > MAX_EXPR_DEPTH + 1) perr(cur()->loc, "split the type into smaller parts", "type is nested too deeply (limit %d)", MAX_EXPR_DEPTH);
    Type *t = parse_type_inner();
    rdepth--;
    return t;
}
static Type *parse_type_inner(void) {
    Loc l = cur()->loc;
    if (accept(P_AMP)) {
        char *lt = NULL;
        if (at(T_LIFETIME)) lt = adv()->s;
        int m = accept(K_MUT);
        if (!lt && at(T_LIFETIME)) lt = adv()->s;
        Type *t = mkt(TY_REF, l);
        t->mut = m; t->ltime = lt; t->elem = parse_type();
        return t;
    }
    if (accept(P_LB)) {
        Type *t = mkt(TY_ARRAY, l);
        t->elem = parse_type();
        expect(P_SEMI);
        if (at(T_INT)) t->n = (int64_t)adv()->iv;
        else if (at(T_IDENT)) t->sizename = adv()->s;
        else perr(cur()->loc, NULL, "expected an array length (integer or constant), found %s", tdesc(cur()));
        expect(P_RB);
        return t;
    }
    if (accept(K_LIST)) {
        Type *t = mkt(TY_LIST, l);
        expect(P_LB);
        t->elem = parse_type();
        expect(P_RB);
        return t;
    }
    if (at(T_IDENT)) {
        char *n = adv()->s;
        char *full = NULL;
        if (accept(P_DOT)) {
            char *n2 = expect_ident();
            full = xfmt("%s.%s", n, n2);
        } else {
            if (!strcmp(n, "Self")) { Type *t = mkt(TY_NAMED, l); t->name = "Self"; return t; }
            if (!strcmp(n, "int")) return mkt(TY_INT, l);
            if (!strcmp(n, "float")) return mkt(TY_FLOAT, l);
            if (!strcmp(n, "bool")) return mkt(TY_BOOL, l);
            if (!strcmp(n, "str")) return mkt(TY_STR, l);
            full = mkkey(mod0, n);
        }
        if (accept(P_LB)) {
            Type *t = mkt(TY_APP, l);
            t->name = full;
            VEC_OF(Type *) v = {0};
            if (!at(P_RB)) {
                vpush(v, parse_type());
                while (accept(P_COMMA)) vpush(v, parse_type());
            }
            expect(P_RB);
            t->targs = v.a; t->ntargs = v.n;
            return t;
        }
        Type *t = mkt(TY_NAMED, l);
        t->name = full;
        return t;
    }
    perr(cur()->loc, NULL, "expected a type, found %s", tdesc(cur()));
    return NULL;
}

static Expr *parse_expr(void);
static Expr *parse_unary(void);

static Expr *parse_primary(void) {
    Token *t = cur();
    Loc l = t->loc;
    switch (t->k) {
    case T_INT: {
        adv();
        Expr *e = mke(E_INT, l);
        if (t->iv > (uint64_t)INT64_MAX + 1) perr(l, "CodeFun `int` is a 64-bit signed integer", "integer literal is too large for `int`");
        if (t->iv == (uint64_t)INT64_MAX + 1) { e->bigflag = 1; e->iv = INT64_MIN; }
        else e->iv = (int64_t)t->iv;
        return fin(e);
    }
    case T_FLOAT: { adv(); Expr *e = mke(E_FLOAT, l); e->fv = t->fv; return fin(e); }
    case T_STR: { adv(); Expr *e = mke(E_STR, l); e->s = t->s; e->slen = t->slen; return fin(e); }
    case K_TRUE: case K_FALSE: { adv(); Expr *e = mke(E_BOOL, l); e->iv = t->k == K_TRUE; return fin(e); }
    case T_IDENT: { adv(); Expr *e = mke(E_IDENT, l); e->name = t->s; return fin(e); }
    case P_LP: {
        adv();
        Expr *e = parse_expr();
        expect(P_RP);
        return e;
    }
    case P_LB: {
        adv();
        if (at(P_RB)) perr(l, "use `list[T]()` to create an empty growable list", "an array literal needs at least one element");
        Expr *first = parse_expr();
        if (accept(P_SEMI)) {
            Expr *e = mke(E_REPEAT, l);
            e->a = first; e->b = parse_expr();
            expect(P_RB);
            return fin(e);
        }
        Expr *e = mke(E_ARRAY, l);
        VEC_OF(Expr *) v = {0};
        vpush(v, first);
        while (accept(P_COMMA)) { if (at(P_RB)) break; vpush(v, parse_expr()); }
        expect(P_RB);
        e->args = v.a; e->nargs = v.n;
        return fin(e);
    }
    case K_CHANNEL: {
        adv();
        Expr *e = mke(E_CHANNEW, l);
        Type *ct2 = mkt(TY_CHAN, l);
        expect(P_LB);
        ct2->elem = parse_type();
        expect(P_RB);
        expect(P_LP); expect(P_RP);
        e->tref = ct2;
        return fin(e);
    }
    case K_LIST: {
        adv();
        Expr *e = mke(E_LISTNEW, l);
        Type *lt = mkt(TY_LIST, l);
        expect(P_LB);
        lt->elem = parse_type();
        expect(P_RB);
        expect(P_LP); expect(P_RP);
        e->tref = lt;
        return fin(e);
    }
    default:
        perr(l, NULL, "expected an expression, found %s", tdesc(t));
    }
    return NULL;
}

/* a chain like 1+1+1+... builds a left-deep tree, so every link costs one level
 * of the same budget as nesting, else the later passes overflow the C stack */
static void link_step(int *n) {
    (*n)++;
    if (++rdepth > MAX_EXPR_DEPTH + 1)
        perr(cur()->loc, "split the expression into smaller parts", "expression is nested too deeply (limit %d)", MAX_EXPR_DEPTH);
}

static int looks_like_type_args(void) {
    int i = pp, depth = 0;
    while (T.a[i].k != T_EOF) {
        int k = T.a[i].k;
        if (k == P_LB) depth++;
        else if (k == P_RB) {
            depth--;
            if (depth == 0) return T.a[i + 1].k == P_LP;
        } else if (k == T_NEWLINE || k == P_LP || k == P_RP || k == P_COLON) return 0;
        i++;
    }
    return 0;
}

static Expr *parse_postfix(void) {
    int links = 0;
    Expr *e = parse_primary();
    for (;;) {
        if (at(P_LB) && looks_like_type_args()) {
            adv();
            VEC_OF(Type *) ts = {0};
            if (!at(P_RB)) {
                vpush(ts, parse_type());
                while (accept(P_COMMA)) vpush(ts, parse_type());
            }
            expect(P_RB);
            expect(P_LP);
            Expr *c = mke(E_CALL, e->loc);
            c->a = e;
            c->ctargs = ts.a; c->nctargs = ts.n;
            VEC_OF(Expr *) v = {0};
            while (!at(P_RP)) {
                vpush(v, parse_expr());
                if (!accept(P_COMMA)) break;
            }
            expect(P_RP);
            c->args = v.a; c->nargs = v.n;
            e = fin(c);
        } else if (at(P_LP)) {
            adv();
            Expr *c = mke(E_CALL, e->loc);
            c->a = e;
            VEC_OF(Expr *) v = {0};
            while (!at(P_RP)) {
                vpush(v, parse_expr());
                if (!accept(P_COMMA)) break;
            }
            expect(P_RP);
            c->args = v.a; c->nargs = v.n;
            e = fin(c);
        } else if (at(P_LB)) {
            adv();
            Expr *x = mke(E_INDEX, e->loc);
            x->a = e; x->b = parse_expr();
            expect(P_RB);
            e = fin(x);
        } else if (at(P_DOT)) {
            adv();
            Expr *f = mke(E_FIELD, e->loc);
            f->a = e; f->name = expect_ident();
            e = fin(f);
        } else break;
        link_step(&links);
    }
    rdepth -= links;
    return e;
}

static Expr *parse_unary_inner(void);
static Expr *parse_unary(void) {
    if (++udepth > MAX_UNARY_DEPTH + 1) perr(cur()->loc, "split the expression into smaller parts", "too many chained unary operators (limit %d)", MAX_UNARY_DEPTH);
    Expr *e = parse_unary_inner();
    udepth--;
    return e;
}
static Expr *parse_unary_inner(void) {
    Token *t = cur();
    if (t->k == P_MINUS) {
        adv();
        Expr *o = parse_unary();
        /* -(-9223372036854775808) overflows, so only fold a literal that is not already INT64_MIN */
        if (o->kind == E_INT && (o->bigflag || o->iv != INT64_MIN)) {
            o->iv = o->bigflag ? INT64_MIN : -o->iv; o->bigflag = 0;
            o->loc = t->loc; return fin(o);
        }
        if (o->kind == E_FLOAT) { o->fv = -o->fv; o->loc = t->loc; return fin(o); }
        Expr *e = mke(E_NEG, t->loc); e->a = o; return fin(e);
    }
    if (t->k == P_AMP) {
        adv();
        Expr *e = mke(E_ADDR, t->loc);
        e->mut = accept(K_MUT);
        e->a = parse_unary();
        return fin(e);
    }
    if (t->k == P_STAR) {
        adv();
        Expr *e = mke(E_DEREF, t->loc);
        e->a = parse_unary();
        return fin(e);
    }
    if (t->k == K_AWAIT) {
        adv();
        Expr *f = mke(E_IDENT, t->loc);
        f->name = "await";
        Expr *c = mke(E_CALL, t->loc);
        c->a = f;
        c->args = xalloc(sizeof(Expr *));
        c->args[0] = parse_unary();
        c->nargs = 1;
        return fin(c);
    }
    return parse_postfix();
}

static Expr *binop(int op, Expr *a, Expr *b) {
    Expr *e = mke(E_BIN, a->loc);
    e->op = op; e->a = a; e->b = b;
    return fin(e);
}
static Expr *parse_mul(void) {
    int links = 0;
    Expr *e = parse_unary();
    while (at(P_STAR) || at(P_SLASH) || at(P_PCT)) { int op = adv()->k; link_step(&links); e = binop(op, e, parse_unary()); }
    rdepth -= links;
    return e;
}
static Expr *parse_add(void) {
    int links = 0;
    Expr *e = parse_mul();
    while (at(P_PLUS) || at(P_MINUS)) { int op = adv()->k; link_step(&links); e = binop(op, e, parse_mul()); }
    rdepth -= links;
    return e;
}
static Expr *parse_cmp(void) {
    Expr *e = parse_add();
    int k = cur()->k;
    if (k == P_EQEQ || k == P_NE || k == P_LT || k == P_LE || k == P_GT || k == P_GE) {
        adv();
        e = binop(k, e, parse_add());
        k = cur()->k;
        if (k == P_EQEQ || k == P_NE || k == P_LT || k == P_LE || k == P_GT || k == P_GE)
            perr(cur()->loc, "write `a < b and b < c` instead", "comparisons cannot be chained");
    }
    return e;
}
static Expr *parse_not(void) {
    if (at(K_NOT)) {
        Token *t = adv();
        Expr *e = mke(E_NOT, t->loc);
        int one = 0;
        link_step(&one);
        e->a = parse_not();
        rdepth -= one;
        return fin(e);
    }
    return parse_cmp();
}
static Expr *parse_and(void) {
    int links = 0;
    Expr *e = parse_not();
    while (at(K_AND)) { adv(); link_step(&links); e = binop(K_AND, e, parse_not()); }
    rdepth -= links;
    return e;
}
static Expr *parse_expr_inner(void) {
    int links = 0;
    Expr *e = parse_and();
    while (at(K_OR)) { adv(); link_step(&links); e = binop(K_OR, e, parse_and()); }
    rdepth -= links;
    return e;
}
static Expr *parse_expr(void) {
    if (++rdepth > MAX_EXPR_DEPTH + 1) perr(cur()->loc, "split the expression into smaller parts", "expression is nested too deeply (limit %d)", MAX_EXPR_DEPTH);
    Expr *e = parse_expr_inner();
    rdepth--;
    return e;
}

static Block *parse_block(void);

static Stmt *mks(int kind, Loc l) {
    Stmt *s = xalloc(sizeof(Stmt));
    s->kind = kind; s->loc = l; s->id = ++sids;
    return s;
}

static int assign_op(int k) {
    switch (k) {
    case P_EQ: return -1;
    case P_PLUSEQ: case P_MINUSEQ: case P_STAREQ: case P_SLASHEQ: case P_PCTEQ: return k;
    default: return -2;
    }
}

static Stmt *parse_if(void) {
    Token *kw = adv();
    Stmt *s = mks(S_IF, kw->loc);
    s->e = parse_expr();
    expect(P_COLON);
    s->body = parse_block();
    if (at(K_ELIF)) {
        if (++edepth > MAX_EXPR_DEPTH)
            perr(cur()->loc, "use a separate `if` or a lookup instead", "too many `elif` branches in one chain (limit %d)", MAX_EXPR_DEPTH);
        Stmt *n = parse_if();
        edepth--;
        Block *b = xalloc(sizeof(Block));
        b->s = xalloc(sizeof(Stmt *)); b->s[0] = n; b->n = 1;
        b->soff = n->loc.off;
        b->eoff = T.a[pp - 1].loc.off;
        s->els = b;
    } else if (at(K_ELSE)) {
        adv();
        expect(P_COLON);
        s->els = parse_block();
    }
    return s;
}

static Stmt *parse_stmt(void) {
    Token *t = cur();
    Loc l = t->loc;
    switch (t->k) {
    case K_LET: {
        adv();
        Stmt *s = mks(S_LET, l);
        s->mut = accept(K_MUT);
        Token *nm = expect(T_IDENT);
        s->name = nm->s; s->loc = nm->loc;
        if (accept(P_COLON)) s->ty = parse_type();
        if (accept(P_EQ)) s->e = parse_expr();
        if (!s->ty && !s->e) perr(nm->loc, "write `let x = value` or `let x: type`", "`let %s` needs a type or an initial value", nm->s);
        expect(T_NEWLINE);
        return s;
    }
    case K_IF: return parse_if();
    case K_ELIF: case K_ELSE:
        perr(l, "`elif`/`else` must follow an `if` block at the same indentation", "unexpected %s without a matching `if`", tok_name(t->k));
        return NULL;
    case K_WHILE: {
        adv();
        Stmt *s = mks(S_WHILE, l);
        s->e = parse_expr();
        expect(P_COLON);
        s->body = parse_block();
        return s;
    }
    case K_FOR: {
        adv();
        Stmt *s = mks(S_FOR, l);
        Token *nm = expect(T_IDENT);
        s->name = nm->s; s->loc = nm->loc;
        expect(K_IN);
        s->e = parse_expr();
        if (accept(P_DOTDOT)) s->e2 = parse_expr();
        expect(P_COLON);
        s->body = parse_block();
        return s;
    }
    case K_RETURN: {
        adv();
        Stmt *s = mks(S_RETURN, l);
        if (!at(T_NEWLINE)) s->e = parse_expr();
        expect(T_NEWLINE);
        return s;
    }
    case K_BREAK: adv(); { Stmt *s = mks(S_BREAK, l); expect(T_NEWLINE); return s; }
    case K_CONTINUE: adv(); { Stmt *s = mks(S_CONTINUE, l); expect(T_NEWLINE); return s; }
    case K_PASS: adv(); { Stmt *s = mks(S_PASS, l); expect(T_NEWLINE); return s; }
    case T_INDENT:
        perr(l, NULL, "unexpected indentation");
        return NULL;
    default: break;
    }
    Expr *e = parse_expr();
    int ao = assign_op(cur()->k);
    if (ao != -2) {
        Token *opt = adv();
        Stmt *s = mks(S_ASSIGN, e->loc);
        s->lhs = e; s->op = ao == -1 ? 0 : opt->k;
        s->e = parse_expr();
        expect(T_NEWLINE);
        return s;
    }
    Stmt *s = mks(S_EXPR, e->loc);
    s->e = e;
    if (!at(T_NEWLINE)) perr(cur()->loc, NULL, "expected end of line, found %s", tdesc(cur()));
    adv();
    return s;
}

static Block *parse_block(void) {
    expect(T_NEWLINE);
    Token *ind = cur();
    if (!at(T_INDENT)) perr(ind->loc, "indent the block body by 4 spaces (use `pass` for an empty block)", "expected an indented block");
    adv();
    if (++bdepth > MAX_BLOCK_DEPTH + 1) perr(ind->loc, "move the inner code into its own function", "blocks are nested too deeply (limit %d)", MAX_BLOCK_DEPTH);
    Block *b = xalloc(sizeof(Block));
    b->soff = ind->loc.off;
    VEC_OF(Stmt *) v = {0};
    while (!at(T_DEDENT) && !at(T_EOF)) vpush(v, parse_stmt());
    b->eoff = T.a[pp - 1].loc.off;
    expect(T_DEDENT);
    bdepth--;
    b->s = v.a; b->n = v.n;
    return b;
}

static void parse_bracket_params(char ***tps, int *ntps, char ***lps, int *nlps, char ***bps, int *nbps) {
    VEC_OF(char *) tv = {0};
    VEC_OF(char *) lv = {0};
    VEC_OF(char *) bv = {0};
    if (accept(P_LB)) {
        if (!at(P_RB)) {
            for (;;) {
                if (at(T_LIFETIME)) {
                    vpush(lv, adv()->s);
                } else if (at(T_IDENT)) {
                    char *n = adv()->s;
                    vpush(tv, mkkey(mod0, n));
                    char *bound = NULL;
                    if (accept(P_COLON)) {
                        if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `[T: Trait]`", "expected a trait name, found %s", tdesc(cur()));
                        char *m = mod0, *bn = adv()->s;
                        if (accept(P_DOT)) {
                            if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `[T: module.Trait]`", "expected a trait name after `.`, found %s", tdesc(cur()));
                            m = bn; bn = adv()->s;
                        }
                        bound = mkkey(m, bn);
                        while (accept(P_PLUS)) {
                            if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `[T: Trait]`", "expected a trait name after `+`, found %s", tdesc(cur()));
                            char *m2 = mod0, *bn2 = adv()->s;
                            if (accept(P_DOT)) {
                                if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `[T: module.Trait]`", "expected a trait name after `.`, found %s", tdesc(cur()));
                                m2 = bn2; bn2 = adv()->s;
                            }
                            bound = xfmt("%s+%s", bound, mkkey(m2, bn2));
                        }
                    }
                    vpush(bv, bound);
                } else {
                    perr(cur()->loc, NULL, "expected a type or lifetime parameter, found %s", tdesc(cur()));
                }
                if (!accept(P_COMMA)) break;
            }
        }
        expect(P_RB);
    }
    *tps = tv.a; *ntps = tv.n;
    *lps = lv.a; *nlps = lv.n;
    *bps = bv.a; *nbps = bv.n;
}

static char *parse_bound_list(void) {
    char *bound;
    if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `where T: Trait`", "expected a trait name, found %s", tdesc(cur()));
    {
        char *m = mod0, *bn = adv()->s;
        if (accept(P_DOT)) {
            if (!at(T_IDENT)) perr(cur()->loc, "write a bound like `where T: module.Trait`", "expected a trait name after `.`, found %s", tdesc(cur()));
            m = bn; bn = adv()->s;
        }
        bound = mkkey(m, bn);
    }
    while (accept(P_PLUS)) bound = xfmt("%s+%s", bound, parse_bound_list());
    return bound;
}

static void parse_where(char ***bps, int *nbps, char **tps, int ntps) {
    if (!accept(K_WHERE)) return;
    for (;;) {
        Token *nm = expect(T_IDENT);
        int idx = -1, i;
        for (i = 0; i < ntps; i++) if (!strcmp(tps[i], mkkey(mod0, nm->s))) idx = i;
        if (idx < 0) {
            perr(nm->loc, ntps ? "the type parameters are the ones in the brackets after the name" : "declare it first, like `fn f[T]`",
                 "`%s` is not a type parameter of this declaration", nm->s);
            idx = 0;
        }
        expect(P_COLON);
        {
            char *b = parse_bound_list();
            if (idx < *nbps) {
                char *old = (*bps)[idx];
                (*bps)[idx] = old ? xfmt("%s+%s", old, b) : b;
            }
        }
        if (!accept(P_COMMA)) break;
    }
}

static FnDecl *parse_fn(int ext) {
    int is_async = 0;
    if (at(K_ASYNC)) {
        if (ext) perr(cur()->loc, "an `extern fn` cannot be `async`", "`async` is not allowed here");
        is_async = 1;
        adv();
    }
    adv();
    Token *nm = expect(T_IDENT);
    FnDecl *f = xalloc(sizeof(FnDecl));
    f->name = nm->s; f->loc = nm->loc; f->mod = mod0; f->key = mkkey(mod0, nm->s);
    f->modi = mod_index();
    f->is_async = is_async;
    parse_bracket_params(&f->tparams, &f->ntparams, &f->ltparams, &f->nltparams, &f->tbounds, &f->ntbounds);
    expect(P_LP);
    VEC_OF(Param) ps = {0};
    VEC_OF(unsigned char) cints = {0};
    while (!at(P_RP)) {
        Param p; memset(&p, 0, sizeof p);
        p.mut = accept(K_MUT);
        Token *pn = expect(T_IDENT);
        p.name = pn->s; p.loc = pn->loc;
        expect(P_COLON);
        unsigned char ci = 0;
        if (ext && at(T_IDENT) && !strcmp(cur()->s, "c_int")) { p.ty = mkt(TY_INT, cur()->loc); adv(); ci = 1; }
        else p.ty = parse_type();
        vpush(ps, p);
        vpush(cints, ci);
        if (!accept(P_COMMA)) break;
    }
    expect(P_RP);
    f->params = ps.a; f->np = ps.n;
    if (ext) {
        f->is_extern = 1;
        f->cint_param = cints.a;
        if (accept(P_ARROW)) {
            if (at(T_IDENT) && !strcmp(cur()->s, "c_int")) { f->ret = mkt(TY_INT, cur()->loc); adv(); f->cint_ret = 1; }
            else f->ret = parse_type();
        }
        expect(T_NEWLINE);
        vpush(P.fns, f);
        return f;
    }
    if (accept(P_ARROW)) f->ret = parse_type();
    parse_where(&f->tbounds, &f->ntbounds, f->tparams, f->ntparams);
    expect(P_COLON);
    f->body = parse_block();
    vpush(P.fns, f);
    return f;
}

static void parse_struct(void) {
    adv();
    Token *nm = expect(T_IDENT);
    StructDecl *s = xalloc(sizeof(StructDecl));
    s->name = nm->s; s->loc = nm->loc; s->mod = mod0; s->key = mkkey(mod0, nm->s); s->copy = -1;
    parse_bracket_params(&s->tparams, &s->ntparams, &s->ltparams, &s->nltparams, &s->tbounds, &s->ntbounds);
    parse_where(&s->tbounds, &s->ntbounds, s->tparams, s->ntparams);
    expect(P_COLON);
    expect(T_NEWLINE);
    if (!at(T_INDENT)) perr(cur()->loc, "declare fields like `x: int`", "expected an indented list of fields");
    adv();
    VEC_OF(char *) names = {0}; VEC_OF(Type *) tys = {0}; VEC_OF(Loc) locs = {0};
    while (!at(T_DEDENT) && !at(T_EOF)) {
        Token *fn = expect(T_IDENT);
        expect(P_COLON);
        Type *t = parse_type();
        expect(T_NEWLINE);
        vpush(names, fn->s); vpush(tys, t); vpush(locs, fn->loc);
    }
    expect(T_DEDENT);
    s->fnames = names.a; s->ftypes = tys.a; s->flocs = locs.a; s->nf = names.n;
    Type *st = mkt(TY_STRUCT, nm->loc);
    st->sd = s;
    s->ty = st;
    vpush(P.structs, s);
}

static void parse_trait(void) {
    adv();
    Token *nm = expect(T_IDENT);
    TraitDecl *tr = xalloc(sizeof(TraitDecl));
    tr->name = nm->s; tr->loc = nm->loc; tr->mod = mod0; tr->key = mkkey(mod0, nm->s);
    expect(P_COLON);
    expect(T_NEWLINE);
    if (!at(T_INDENT)) perr(cur()->loc, "declare methods like `fn area(self: &Self) -> float`", "expected an indented list of methods");
    adv();
    VEC_OF(TraitMethod) ms = {0};
    while (!at(T_DEDENT) && !at(T_EOF)) {
        if (!at(K_FN)) perr(cur()->loc, "a trait only declares methods: `fn name(self: &Self) -> type`", "expected `fn`, found %s", tdesc(cur()));
        adv();
        Token *mn = expect(T_IDENT);
        TraitMethod m; memset(&m, 0, sizeof m);
        m.name = mn->s; m.loc = mn->loc;
        expect(P_LP);
        VEC_OF(Param) ps = {0};
        while (!at(P_RP)) {
            Param pm; memset(&pm, 0, sizeof pm);
            pm.mut = accept(K_MUT);
            Token *pn = expect(T_IDENT);
            pm.name = pn->s; pm.loc = pn->loc;
            expect(P_COLON);
            pm.ty = parse_type();
            vpush(ps, pm);
            if (!accept(P_COMMA)) break;
        }
        expect(P_RP);
        if (accept(P_ARROW)) m.ret = parse_type();
        expect(T_NEWLINE);
        m.params = ps.a; m.np = ps.n;
        vpush(ms, m);
    }
    expect(T_DEDENT);
    tr->methods = ms.a; tr->nmeth = ms.n;
    vpush(P.traits, tr);
}

static char *type_tag(Type *t) {
    if (!t) return "";
    if (t->kind == TY_NAMED) return t->name;
    if (t->kind == TY_APP) return xfmt("%s_%d", t->name, t->ntargs);
    if (t->kind == TY_INT) return "int";
    if (t->kind == TY_FLOAT) return "float";
    if (t->kind == TY_BOOL) return "bool";
    if (t->kind == TY_STR) return "str";
    return "type";
}

static void parse_impl(void) {
    adv();
    Token *tn = expect(T_IDENT);
    char *trm = mod0, *trn = tn->s;
    if (accept(P_DOT)) {
        if (!at(T_IDENT)) perr(cur()->loc, "write `impl module.Trait for Type:`", "expected a trait name after `.`, found %s", tdesc(cur()));
        trm = tn->s; trn = adv()->s;
    }
    if (!at(K_FOR)) perr(cur()->loc, "write `impl Trait for Type:`", "expected `for`, found %s", tdesc(cur()));
    adv();
    Type *target = parse_type();
    expect(P_COLON);
    expect(T_NEWLINE);
    if (!at(T_INDENT)) perr(cur()->loc, "write the methods the trait declares, with bodies", "expected an indented list of methods");
    adv();
    ImplDecl *im = xalloc(sizeof(ImplDecl));
    im->loc = tn->loc; im->mod = mod0; im->trait_name = trn; im->trait_key = mkkey(trm, trn);
    im->target = target;
    VEC_OF(FnDecl *) fns = {0};
    while (!at(T_DEDENT) && !at(T_EOF)) {
        if (!at(K_FN) && !at(K_ASYNC)) perr(cur()->loc, "an impl block holds the trait methods with bodies", "expected `fn`, found `%s`", tdesc(cur()));
        vpush(fns, parse_fn(0));
    }
    expect(T_DEDENT);
    im->fns = fns.a; im->nfns = fns.n;
    char *tag = type_tag(target);
    int block = P.impls.n;
    for (int i = 0; i < im->nfns; i++) {
        FnDecl *f = im->fns[i];
        f->in_impl = im;
        f->key = xfmt("%s#%s#%s#%d#%d", im->trait_key, f->name, tag, block, i);
    }
    vpush(P.impls, im);
}

#if defined(__GNUC__)
__attribute__((noinline))   /* keeps locals out of the setjmp frame */
#endif
static void parse_toplevel(void) {
    while (at(T_NEWLINE)) adv();
    while (!at(T_EOF)) {
        Token *t = cur();
        switch (t->k) {
        case K_FN: parse_fn(0); break;
        case K_EXTERN:
            adv();
            if (at(T_IDENT) && !strcmp(cur()->s, "type")) {
                adv();
                Token *nm = expect(T_IDENT);
                expect(P_EQ);
                Token *cf = expect(T_IDENT);
                expect(T_NEWLINE);
                StructDecl *s = xalloc(sizeof(StructDecl));
                s->name = nm->s; s->loc = nm->loc; s->mod = mod0; s->key = mkkey(mod0, nm->s);
                s->copy = 0; s->close = cf->s;
                s->ty = mkt(TY_STRUCT, nm->loc); s->ty->sd = s;
                vpush(P.structs, s);
                break;
            }
            if (!at(K_FN)) perr(cur()->loc, "declare a C function like `extern fn sqrt(x: float) -> float`", "expected `fn` after `extern`, found %s", tdesc(cur()));
            parse_fn(1);
            break;
        case K_ASYNC: parse_fn(0); break;
        case K_STRUCT: parse_struct(); break;
        case K_TRAIT: parse_trait(); break;
        case K_IMPL: parse_impl(); break;
        case K_CONST: {
            adv();
            ConstDecl *c = xalloc(sizeof(ConstDecl));
            Token *nm = expect(T_IDENT);
            c->name = nm->s; c->loc = nm->loc; c->mod = mod0; c->key = mkkey(mod0, nm->s);
            if (accept(P_COLON)) c->ty = parse_type();
            expect(P_EQ);
            c->init = parse_expr();
            expect(T_NEWLINE);
            vpush(P.consts, c);
            break;
        }
        case K_IMPORT: {
            adv();
            Token *nm = expect(T_IDENT);
            expect(T_NEWLINE);
            vpush(mi->imports, nm->s);
            PendImport pi = { nm->s, nm->loc };
            vpush(pend, pi);
            break;
        }
        case K_PERMIT: {
            adv();
            Token *kind = expect(T_IDENT);
            Token *path = expect(T_STR);
            expect(T_NEWLINE);
            Permit pm; memset(&pm, 0, sizeof pm);
            pm.kind = !strcmp(kind->s, "fs_read") ? 0 : !strcmp(kind->s, "fs_write") ? 1 : !strcmp(kind->s, "ffi") ? 2 : 3;
            pm.path = pm.kind < 3 ? path->s : kind->s;
            if (pm.kind < 2) {
                int meaningful = 0;
                for (const char *c = path->s; *c; c++) if (*c != '/') meaningful = 1;
                if (!meaningful) {
                    Diag *d = derr("0601", "permission", path->loc, "permit prefix \"%s\" would grant access to the whole file system", path->s);
                    dlabel(d, "an empty prefix (or one made only of `/`) matches every path");
                    dhelp(d, "name the directory you need, for example `permit %s \"data/\"`", kind->s);
                }
            }
            pm.loc = kind->loc;
            pm.modi = mod_index();
            vpush(P.permits, pm);
            break;
        }
        case T_INDENT:
            perr(t->loc, NULL, "unexpected indentation");
            break;
        default:
            perr(t->loc, "top level code must be `fn`, `extern fn`, `struct`, `trait`, `impl`, `const`, `import` or `permit`",
                 "expected a declaration, found %s", tdesc(t));
        }
        while (at(T_NEWLINE)) adv();
    }
}

static char *read_all(const char *path, int *len) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *b = xalloc((size_t)n + 2);
    size_t got = fread(b, 1, (size_t)n, f);
    int bad = ferror(f);
    fclose(f);
    if (bad) { xfree(b); return NULL; }
    b[got] = 0;
    if (got >= 3 && (unsigned char)b[0] == 0xEF && (unsigned char)b[1] == 0xBB && (unsigned char)b[2] == 0xBF) {
        memmove(b, b + 3, got - 2);
        got -= 3;
    }
    *len = (int)got;
    return b;
}

static int add_file(const char *path, const char *text, int len, const char *mod) {
    int i = files_new_slot();
    srcs[i].path = xstrdup(path);
    srcs[i].text = (char *)text;
    srcs[i].len = len;
    srcs[i].mod = xstrdup(mod);
    return i;
}

#if defined(__GNUC__)
__attribute__((noinline))
#endif
static bool try_parse_toplevel(void) {
    if (setjmp(jb)) return false;
    parse_toplevel();
    return true;
}

static bool same_file(const char *a, const char *b) {
#ifdef _WIN32
    char *ra = _fullpath(NULL, a, 0), *rb = _fullpath(NULL, b, 0);
#else
    char *ra = realpath(a, NULL), *rb = realpath(b, NULL);
#endif
    bool same = ra && rb ? strcmp(ra, rb) == 0 : strcmp(a, b) == 0;
    free(ra); free(rb);
    return same;
}

static bool parse_file(int fi, const char *modname) {
    memset(&T, 0, sizeof T);
    pp = 0; pend.n = 0;
    rdepth = 0; udepth = 0; bdepth = 0; edepth = 0;
    if (!lex_file(fi, &T)) return false;
    mod0 = xstrdup(modname);
    mi = xalloc(sizeof(ModInfo));
    mi->name = mod0; mi->file = fi;
    vpush(P.mods, mi);
    if (!try_parse_toplevel()) return false;
    PendVec mine = pend;
    pend.a = NULL; pend.n = pend.cap = 0;
    const char *path = srcs[fi].path;
    const char *slash = strrchr(path, '/');
    char *dir = slash ? xstrndup(path, (size_t)(slash - path + 1)) : xstrdup("");
    bool ok = true;
    for (int i = 0; i < mine.n; i++) {
        bool have = false;
        for (int m = 0; m < P.mods.n; m++) if (!strcmp(P.mods.a[m]->name, mine.a[i].name)) have = true;
        if (have) continue;
        char *mp = xfmt("%s%s.fun", dir, mine.a[i].name);
        if (P.mods.n > 0 && same_file(mp, srcs[P.mods.a[0]->file].path)) {
            vpush(root_alias, xstrdup(mine.a[i].name));
            continue;
        }
        int len;
        char *text = read_all(mp, &len);
        if (!text) {
            Diag *d = derr("0001", "syntax", mine.a[i].loc, "cannot find module `%s`", mine.a[i].name);
            dlabel(d, "no file `%s`", mp);
            dhelp(d, "create `%s` or fix the module name", mp);
            ok = false;
            continue;
        }
        if (nfiles >= MAX_MODULES) {
            Diag *d = derr("0001", "limit", mine.a[i].loc, "too many modules (limit %d source files)", MAX_MODULES);
            dlabel(d, "this import goes over the limit");
            return false;
        }
        int nf = add_file(mp, text, len, mine.a[i].name);
        if (!parse_file(nf, mine.a[i].name)) ok = false;
    }
    return ok;
}

bool parse_program(const char *path) {
    int len;
    char *text = read_all(path, &len);
    if (!text) { fprintf(stderr, "codefun: cannot read `%s`\n", path); exit(2); }
    int fi = add_file(path, text, len, "");
    return parse_file(fi, "");
}
