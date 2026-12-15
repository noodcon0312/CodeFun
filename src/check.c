#include "codefun.h"

Type *ty_err, *ty_unit, *ty_int, *ty_float, *ty_bool, *ty_str, *ty_refstr;

#define MAX_ARRAY_BYTES (1 << 20)

static int nvar;
static FnDecl *fn0;
static const char *mod0 = "";
typedef struct { const char *name; Var *v; } Sym;
VEC(SymVec, Sym);
static SymVec syms;
static int lend[128];
static int nloop;
static char **cur_tparams;
static int cur_ntparams;
static Type *cur_self;
static Type *cur_expect;
static char **cur_ltparams;
static int cur_nltparams;
static Type *rt(Type *t, int top);
static void struct_dfs(StructDecl *s);
static void check_fn(FnDecl *f);
static Type *clone_type(Type *t);
static Type *subst_type(Type *t, char **tps, int ntps, Type **targs);
static StructDecl *instantiate_struct(StructDecl *tmpl, Type **targs, int ntargs, Loc at);
static FnDecl *instantiate_fn(FnDecl *tmpl, Type **targs, int ntargs, Loc at);
static void process_lifetimes(FnDecl *f);
static FnDecl *impl_method(ImplDecl *im, const char *name);
static FnDecl *impl_method_for(const char *name, StructDecl *sd, ImplDecl **which);
static ImplDecl *impl_for_type(const char *trait_key, Type *t);
static void check_bound_satisfied(const char *key, Type *t, const char *owner, Loc at, Loc bound_at, int argno);
static int find_tparam_in(char **tps, int ntps, const char *name) {
    for (int i = 0; i < ntps; i++) if (!strcmp(tps[i], name)) return i;
    return -1;
}
static int find_ltparam_in(char **lps, int nlps, const char *name) {
    for (int i = 0; i < nlps; i++) if (!strcmp(lps[i], name)) return i;
    return -1;
}

static Type *mkty(int kind, Type *elem) {
    Type *t = xalloc(sizeof(Type));
    t->kind = kind; t->elem = elem;
    return t;
}
Type *ty_ref(Type *e, int mut) { Type *t = mkty(TY_REF, e); t->mut = mut; return t; }

static void init_types(void) {
    ty_err = mkty(TY_ERR, NULL); ty_unit = mkty(TY_UNIT, NULL); ty_int = mkty(TY_INT, NULL);
    ty_float = mkty(TY_FLOAT, NULL); ty_bool = mkty(TY_BOOL, NULL); ty_str = mkty(TY_STR, NULL);
    ty_refstr = ty_ref(ty_str, 0);
}

static const char *lt_disp(const char *lt) {
    if (!lt) return "";
    if (strncmp(lt, "__elided", 8) != 0) return lt;
    int n = atoi(lt + 8);
    if (n < 0) n = 0;
    static char buf[16][16];
    static int slot;
    char *b = buf[slot++ & 15];
    if (n < 26) snprintf(b, 16, "%c", 'a' + n);
    else snprintf(b, 16, "z%d", n);
    return b;
}

static char *type_str_d(Type *t, int d) {
    if (!t) return "?";
    if (d > 5) return "...";
    switch (t->kind) {
    case TY_ERR: return "{error}";
    case TY_UNIT: return "()";
    case TY_INT: return "int";
    case TY_FLOAT: return "float";
    case TY_BOOL: return "bool";
    case TY_STR: return "str";
    case TY_ARRAY: return xfmt("[%s; %lld]", type_str_d(t->elem, d + 1), (long long)t->n);
    case TY_LIST: return xfmt("list[%s]", type_str_d(t->elem, d + 1));
    case TY_STRUCT: return t->sd->key;
    case TY_NAMED: return t->name;
    case TY_PARAM: return t->name;
    case TY_APP: {
        char *r = xfmt("%s[", t->name);
        for (int i = 0; i < t->ntargs; i++) r = xfmt("%s%s%s", r, i ? ", " : "", type_str_d(t->targs[i], d + 1));
        return xfmt("%s]", r);
    }
    case TY_HANDLE: return xfmt("JoinHandle[%s]", type_str_d(t->elem, d + 1));
    case TY_TASK: return xfmt("Task[%s]", d < 4 ? type_str_d(t->elem, d + 1) : "...");
    case TY_CHAN: return xfmt("Channel[%s]", d < 4 ? type_str_d(t->elem, d + 1) : "...");
    case TY_REF:
        if (t->ltime) return xfmt(t->mut ? "&'%s mut %s" : "&'%s %s", lt_disp(t->ltime), type_str_d(t->elem, d + 1));
        return xfmt(t->mut ? "&mut %s" : "&%s", type_str_d(t->elem, d + 1));
    }
    return "?";
}
char *type_str(Type *t) { return type_str_d(t, 0); }

int teq(Type *a, Type *b) {
    if (!a || !b || a->kind == TY_ERR || b->kind == TY_ERR) return 1;
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
    case TY_ARRAY: return a->n == b->n && teq(a->elem, b->elem);
    case TY_LIST: return teq(a->elem, b->elem);
    case TY_STRUCT: return a->sd == b->sd;
    case TY_REF: return a->mut == b->mut && teq(a->elem, b->elem);
    case TY_PARAM: return !strcmp(a->name, b->name);
    case TY_APP: {
        if (strcmp(a->name, b->name) || a->ntargs != b->ntargs) return 0;
        for (int i = 0; i < a->ntargs; i++) if (!teq(a->targs[i], b->targs[i])) return 0;
        return 1;
    }
    case TY_HANDLE: return teq(a->elem, b->elem);
    case TY_TASK: return teq(a->elem, b->elem);
    case TY_CHAN: return teq(a->elem, b->elem);
    default: return 1;
    }
}
static int assignable(Type *dst, Type *src) {
    if (teq(dst, src)) return 1;
    if (dst->kind == TY_REF && !dst->mut && src->kind == TY_REF && src->mut && teq(dst->elem, src->elem)) return 1;
    return 0;
}

int is_copy(Type *t) {
    switch (t->kind) {
    case TY_STR: case TY_LIST: case TY_HANDLE: case TY_TASK: case TY_CHAN: return 0;
    case TY_ARRAY: return is_copy(t->elem);
    case TY_STRUCT: {
        StructDecl *s = t->sd;
        if (s->copy < 0) {
            s->copy = 1;
            for (int i = 0; i < s->nf; i++) if (!is_copy(s->ftypes[i])) { s->copy = 0; break; }
        }
        return s->copy;
    }
    case TY_REF: return !t->mut;
    default: return 1;
    }
}
static int has_handle(Type *t, int depth) {
    if (depth > 500) return 0;
    if (t->kind == TY_HANDLE || t->kind == TY_TASK) return 1;
    if (t->kind == TY_LIST || t->kind == TY_ARRAY) return has_handle(t->elem, depth + 1);
    if (t->kind != TY_STRUCT) return 0;
    if (t->sd->close) return 1;
    for (int i = 0; i < t->sd->nf; i++) if (has_handle(t->sd->ftypes[i], depth + 1)) return 1;
    return 0;
}
int needs_drop(Type *t) {
    switch (t->kind) {
    case TY_STR: case TY_LIST: case TY_HANDLE: case TY_TASK: case TY_CHAN: return 1;
    case TY_ARRAY: return needs_drop(t->elem);
    case TY_STRUCT:
        if (t->sd->close) return 1;
        for (int i = 0; i < t->sd->nf; i++) if (needs_drop(t->sd->ftypes[i])) return 1;
        return 0;
    default: return 0;
    }
}
Type *strip_ref(Type *t) { return t && t->kind == TY_REF ? t->elem : t; }
int is_strlike(Type *t) { t = strip_ref(t); return t && t->kind == TY_STR; }

/* sizes of types that contain themselves, or fan out (two fields of the next struct, and so on),
 * would recurse forever or for ages, so there is a depth and a work limit.
 * hitting one counts as huge, struct_dfs reports real cycles itself */
static int tb_depth;
static long tb_budget;
static int64_t type_bytes(Type *t) {
    const int64_t CAP = (int64_t)1 << 40;
    if (tb_depth == 0) tb_budget = 1000000;
    if (--tb_budget < 0 || tb_depth > 1000) return CAP;
    int64_t r = 8;
    tb_depth++;
    switch (t->kind) {
    case TY_INT: case TY_FLOAT: case TY_REF: r = 8; break;
    case TY_BOOL: r = 1; break;
    case TY_STR: case TY_LIST: case TY_HANDLE: r = 24; break;
    case TY_TASK: case TY_CHAN: r = 16; break;
    case TY_ARRAY: {
        int64_t e = type_bytes(t->elem);
        if (t->n > 0 && e > CAP / t->n) r = CAP;
        else r = e * (t->n > 0 ? t->n : 1);
        break;
    }
    case TY_STRUCT: {
        if (t->sd->tb_busy) { r = 0; break; }
        t->sd->tb_busy = 1;
        int64_t s = 0;
        for (int i = 0; i < t->sd->nf; i++) { s += type_bytes(t->sd->ftypes[i]); if (s > CAP) { s = CAP; break; } }
        t->sd->tb_busy = 0;
        r = s;
        break;
    }
    default: r = 8; break;
    }
    tb_depth--;
    return r;
}

static unsigned hash_key(const char *k) {
    unsigned h = 2166136261u;
    for (; *k; k++) h = (h ^ (unsigned char)*k) * 16777619u;
    return h;
}
#define KEY_INDEX(RET, NAME, VEC) \
RET *NAME(const char *key) { \
    static RET **tab; static int size, built; \
    key = canon_key(key); \
    if (!tab || built != VEC.n) { \
        size = 16; \
        while (size < 2 * VEC.n) size *= 2; \
        tab = xalloc((size_t)size * sizeof *tab); \
        for (int i = 0; i < VEC.n; i++) { \
            unsigned h = hash_key(VEC.a[i]->key) & (unsigned)(size - 1); \
            int dup = 0; \
            for (; tab[h]; h = (h + 1) & (unsigned)(size - 1)) \
                if (!strcmp(tab[h]->key, VEC.a[i]->key)) { dup = 1; break; } \
            if (!dup) tab[h] = VEC.a[i]; \
        } \
        built = VEC.n; \
    } \
    for (unsigned h = hash_key(key) & (unsigned)(size - 1); tab[h]; h = (h + 1) & (unsigned)(size - 1)) \
        if (!strcmp(tab[h]->key, key)) return tab[h]; \
    return NULL; \
}
KEY_INDEX(TraitDecl, find_trait, P.traits)
KEY_INDEX(FnDecl, find_fn, P.fns)
static KEY_INDEX(StructDecl, find_struct, P.structs)
static KEY_INDEX(ConstDecl, find_const, P.consts)

static const struct { const char *name; int id; } builtins[] = {
    {"print", B_PRINT}, {"len", B_LEN}, {"push", B_PUSH}, {"pop", B_POP}, {"clear", B_CLEAR},
    {"clone", B_CLONE}, {"to_str", B_TO_STR}, {"to_float", B_TO_FLOAT}, {"to_int", B_TO_INT},
    {"sqrt", B_SQRT}, {"abs", B_ABS}, {"fabs", B_FABS}, {"min", B_MIN}, {"max", B_MAX},
    {"wrap_add", B_WADD}, {"wrap_sub", B_WSUB}, {"wrap_mul", B_WMUL}, {"char_at", B_CHAR_AT},
    {"substr", B_SUBSTR}, {"assert", B_ASSERT}, {"read_file", B_READ_FILE},
    {"write_file", B_WRITE_FILE}, {"spawn", B_SPAWN}, {"join", B_JOIN}, {"await", B_AWAIT},
    {"send", B_SEND}, {"recv", B_RECV}, {"close", B_CLOSE_CHAN}, {"share", B_SHARE}, {"sleep", B_SLEEP}, {NULL, 0}
};
static int builtin_id(const char *n) {
    for (int i = 0; builtins[i].name; i++) if (!strcmp(builtins[i].name, n)) return builtins[i].id;
    return B_NONE;
}
const char *builtin_name(int b) {
    for (int i = 0; builtins[i].name; i++) if (builtins[i].id == b) return builtins[i].name;
    return "?";
}

static Type *clone_type(Type *t) {
    if (!t) return NULL;
    Type *r = xalloc(sizeof(Type));
    *r = *t;
    if (t->elem) r->elem = clone_type(t->elem);
    if (t->targs) {
        r->targs = xalloc(sizeof(Type *) * (size_t)(t->ntargs > 0 ? t->ntargs : 1));
        for (int i = 0; i < t->ntargs; i++) r->targs[i] = clone_type(t->targs[i]);
    }
    return r;
}
static int type_has_param(Type *t, char **tps, int ntps) {
    if (!t) return 0;
    if (t->kind == TY_PARAM) return 1;
    if (t->kind == TY_NAMED && find_tparam_in(tps, ntps, t->name) >= 0) return 1;
    if (type_has_param(t->elem, tps, ntps)) return 1;
    for (int i = 0; i < t->ntargs; i++) if (type_has_param(t->targs[i], tps, ntps)) return 1;
    return 0;
}
static Type *subst_type(Type *t, char **tps, int ntps, Type **targs) {
    if (!t) return NULL;
    if (t->kind == TY_PARAM) {
        int idx = find_tparam_in(tps, ntps, t->name);
        if (idx >= 0 && targs && targs[idx]) return clone_type(targs[idx]);
        return clone_type(t);
    }
    if (t->kind == TY_NAMED) {
        int idx = find_tparam_in(tps, ntps, t->name);
        if (idx >= 0 && targs && targs[idx]) return clone_type(targs[idx]);
        return clone_type(t);
    }
    Type *r = xalloc(sizeof(Type));
    *r = *t;
    if (t->elem) r->elem = subst_type(t->elem, tps, ntps, targs);
    if (t->targs) {
        r->targs = xalloc(sizeof(Type *) * (size_t)(t->ntargs > 0 ? t->ntargs : 1));
        for (int i = 0; i < t->ntargs; i++) r->targs[i] = subst_type(t->targs[i], tps, ntps, targs);
    }
    return r;
}
static void normalize_template_type(Type *t, char **tps, int ntps) {
    if (!t) return;
    if (t->kind == TY_NAMED && find_tparam_in(tps, ntps, t->name) >= 0) {
        t->kind = TY_PARAM;
        return;
    }
    normalize_template_type(t->elem, tps, ntps);
    for (int i = 0; i < t->ntargs; i++) normalize_template_type(t->targs[i], tps, ntps);
}
static char *mangle_type(Type *t) {
    char *s = type_str(t);
    char *r = xalloc(strlen(s) + 1);
    int j = 0;
    for (int i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_') r[j++] = (char)c;
        else r[j++] = '_';
    }
    r[j] = 0;
    return r;
}
static char *inst_key(const char *base, Type **targs, int ntargs) {
    char *r = xstrdup(base);
    for (int i = 0; i < ntargs; i++) r = xfmt("%s__%s", r, mangle_type(targs[i]));
    return r;
}
static void process_lifetimes(FnDecl *f) {
    int n = 0, nref = 0;
    const char *only = NULL;
    for (int i = 0; i < f->np; i++) {
        Type *t = f->params[i].ty;
        if (t && t->kind == TY_REF) {
            if (!t->ltime) t->ltime = xfmt("__elided%d", n++);
            nref++;
            only = t->ltime;
        }
    }
    if (!f->ret || f->ret->kind != TY_REF || f->ret->ltime) return;
    if (nref == 1) { f->ret->ltime = xstrdup(only); return; }
    if (nref == 0) return;
    Diag *d = derr("0206", "ownership", f->ret->loc, "missing lifetime specifier: `%s` borrows from more than one parameter", type_str(f->ret));
    dlabel(d, "the returned reference could come from any of the %d reference parameters", nref);
    dnote(d, f->loc, "`%s` is declared here", f->name);
    dhelp(d, "name the lifetimes and use one of them: `fn %s['a](x: &'a %s, y: &'a %s) -> &'a %s`", f->name, type_str(strip_ref(f->params[0].ty)), type_str(strip_ref(f->params[1].ty)), type_str(f->ret->elem));
}
static Expr *clone_expr(Expr *e, char **tps, int ntps, Type **targs);
static Block *clone_block(Block *b, char **tps, int ntps, Type **targs);
static Stmt *clone_stmt(Stmt *s, char **tps, int ntps, Type **targs) {
    Stmt *r = xalloc(sizeof(Stmt));
    *r = *s;
    r->var = NULL;
    if (s->e) r->e = clone_expr(s->e, tps, ntps, targs);
    if (s->e2) r->e2 = clone_expr(s->e2, tps, ntps, targs);
    if (s->lhs) r->lhs = clone_expr(s->lhs, tps, ntps, targs);
    if (s->ty) r->ty = subst_type(s->ty, tps, ntps, targs);
    if (s->body) r->body = clone_block(s->body, tps, ntps, targs);
    if (s->els) r->els = clone_block(s->els, tps, ntps, targs);
    return r;
}
static Block *clone_block(Block *b, char **tps, int ntps, Type **targs) {
    if (!b) return NULL;
    Block *r = xalloc(sizeof(Block));
    *r = *b;
    r->s = xalloc(sizeof(Stmt *) * (size_t)(b->n > 0 ? b->n : 1));
    for (int i = 0; i < b->n; i++) r->s[i] = clone_stmt(b->s[i], tps, ntps, targs);
    return r;
}
static Expr *clone_expr(Expr *e, char **tps, int ntps, Type **targs) {
    if (!e) return NULL;
    Expr *r = xalloc(sizeof(Expr));
    *r = *e;
    r->ty = NULL;
    r->var = NULL;
    r->fn = NULL;
    r->sd = NULL;
    r->builtin = B_NONE;
    r->cv = CV_NONE;
    r->cint = 0;
    r->cfloat = 0;
    r->safe = 0;
    r->two_phase = 0;
    r->method_call = 0;
    if (e->a) r->a = clone_expr(e->a, tps, ntps, targs);
    if (e->b) r->b = clone_expr(e->b, tps, ntps, targs);
    if (e->args) {
        r->args = xalloc(sizeof(Expr *) * (size_t)(e->nargs > 0 ? e->nargs : 1));
        for (int i = 0; i < e->nargs; i++) r->args[i] = clone_expr(e->args[i], tps, ntps, targs);
    }
    if (e->tref) r->tref = subst_type(e->tref, tps, ntps, targs);
    if (e->ctargs) {
        r->ctargs = xalloc(sizeof(Type *) * (size_t)(e->nctargs > 0 ? e->nctargs : 1));
        for (int i = 0; i < e->nctargs; i++) r->ctargs[i] = subst_type(e->ctargs[i], tps, ntps, targs);
    }
    return r;
}
#define MAX_INSTANTIATIONS 512
static int ninst;
static int instantiation_budget(const char *name, Loc at) {
    if (ninst < MAX_INSTANTIATIONS) { ninst++; return 1; }
    static int warned;
    if (!warned) {
        warned = 1;
        Diag *d = derr("0001", "limit", at, "generic code expands without end (limit %d specializations)", MAX_INSTANTIATIONS);
        dlabel(d, "instantiating `%s` needs a new specialization every time", name);
        dhelp(d, "a generic function that calls itself with a bigger type never finishes; add a non-generic base case");
    }
    return 0;
}
static int same_targs(Type **a, int na, Type **b, int nb) {
    if (na != nb) return 0;
    for (int i = 0; i < na; i++) if (!teq(a[i], b[i])) return 0;
    return 1;
}
static char *inst_key_n(const char *base, Type **targs, int ntargs, int n) {
    char *k = inst_key(base, targs, ntargs);
    return n == 0 ? k : xfmt("%s_%d", k, n);
}
static StructDecl *instantiate_struct(StructDecl *tmpl, Type **targs, int ntargs, Loc at) {
    if (!tmpl || tmpl->ntparams == 0) return tmpl;
    char *key = inst_key(tmpl->key, targs, ntargs);
    StructDecl *ex = find_struct(key);
    for (int n = 1; ex; n++) {
        if (ex->generic_origin == tmpl && same_targs(ex->gtargs, ex->ngtargs, targs, ntargs)) return ex;
        key = inst_key_n(tmpl->key, targs, ntargs, n);
        ex = find_struct(key);
    }
    for (int i = 0; i < tmpl->ntparams; i++)
        if (i < tmpl->ntbounds)
            check_bound_satisfied(tmpl->tbounds[i], targs[i], tmpl->name, at, tmpl->loc, i + 1);
    if (!instantiation_budget(tmpl->name, at)) return tmpl;
    StructDecl *s = xalloc(sizeof(StructDecl));
    s->name = tmpl->name;
    s->key = key;
    s->mod = tmpl->mod;
    s->loc = tmpl->loc;
    s->nf = tmpl->nf;
    s->copy = -1;
    s->state = 0;
    s->close = tmpl->close;
    s->generic_origin = tmpl;
    s->ngtargs = ntargs;
    s->gtargs = xalloc(sizeof(Type *) * (size_t)(ntargs > 0 ? ntargs : 1));
    for (int i = 0; i < ntargs; i++) s->gtargs[i] = clone_type(targs[i]);
    s->fnames = xalloc(sizeof(char *) * (size_t)(tmpl->nf > 0 ? tmpl->nf : 1));
    s->ftypes = xalloc(sizeof(Type *) * (size_t)(tmpl->nf > 0 ? tmpl->nf : 1));
    s->flocs = xalloc(sizeof(Loc) * (size_t)(tmpl->nf > 0 ? tmpl->nf : 1));
    for (int i = 0; i < tmpl->nf; i++) {
        s->fnames[i] = tmpl->fnames[i];
        s->flocs[i] = tmpl->flocs[i];
        s->ftypes[i] = subst_type(tmpl->ftypes[i], tmpl->tparams, tmpl->ntparams, targs);
        if (s->ftypes[i] && s->ftypes[i]->loc.line == 0) s->ftypes[i]->loc = at;
    }
    Type *st = xalloc(sizeof(Type));
    st->kind = TY_STRUCT;
    st->sd = s;
    st->loc = tmpl->loc;
    s->ty = st;
    vpush(P.structs, s);
    char **saved_tp = cur_tparams;
    int saved_ntp = cur_ntparams;
    char **saved_lp = cur_ltparams;
    int saved_nlp = cur_nltparams;
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = tmpl->ltparams; cur_nltparams = tmpl->nltparams;
    for (int i = 0; i < s->nf; i++) rt(s->ftypes[i], 0);
    cur_tparams = saved_tp; cur_ntparams = saved_ntp;
    cur_ltparams = saved_lp; cur_nltparams = saved_nlp;
    struct_dfs(s);
    {
        Type self = {0};
        self.kind = TY_STRUCT; self.sd = s;
        int64_t total = type_bytes(&self);
        if (total > MAX_ARRAY_BYTES) {
            int one_field = 0;
            for (int k = 0; k < s->nf; k++) if (type_bytes(s->ftypes[k]) > MAX_ARRAY_BYTES) one_field = 1;
            if (!one_field) {
                Diag *d = derr("0502", "resource", s->loc, "struct `%s` of %lld bytes is too large for the stack (limit %d bytes)", s->key, (long long)total, MAX_ARRAY_BYTES);
                dlabel(d, "its fields together would exhaust the stack");
                dhelp(d, "use a growable `list[T]` for large data");
            }
        }
    }
    return s;
}
static FnDecl *instantiate_fn(FnDecl *tmpl, Type **targs, int ntargs, Loc at) {
    if (!tmpl || tmpl->ntparams == 0) return tmpl;
    char *key = inst_key(tmpl->key, targs, ntargs);
    FnDecl *ex = find_fn(key);
    for (int n = 1; ex; n++) {
        if (ex->origin == tmpl && same_targs(ex->targs, ex->ntargs, targs, ntargs)) return ex;
        key = inst_key_n(tmpl->key, targs, ntargs, n);
        ex = find_fn(key);
    }
    for (int i = 0; i < tmpl->ntparams; i++)
        if (i < tmpl->ntbounds)
            check_bound_satisfied(tmpl->tbounds[i], targs[i], tmpl->name, at, tmpl->loc, i + 1);
    if (!instantiation_budget(tmpl->name, at)) return tmpl;
    FnDecl *f = xalloc(sizeof(FnDecl));
    f->name = tmpl->name;
    f->key = key;
    f->mod = tmpl->mod;
    f->modi = tmpl->modi;
    f->is_async = tmpl->is_async;
    f->loc = tmpl->loc;
    f->origin = tmpl;
    f->ltparams = tmpl->ltparams;
    f->nltparams = tmpl->nltparams;
    f->ntargs = ntargs;
    f->targs = xalloc(sizeof(Type *) * (size_t)(ntargs > 0 ? ntargs : 1));
    for (int i = 0; i < ntargs; i++) f->targs[i] = clone_type(targs[i]);
    f->np = tmpl->np;
    f->params = xalloc(sizeof(Param) * (size_t)(tmpl->np > 0 ? tmpl->np : 1));
    for (int i = 0; i < tmpl->np; i++) {
        f->params[i] = tmpl->params[i];
        f->params[i].var = NULL;
        f->params[i].ty = subst_type(tmpl->params[i].ty, tmpl->tparams, tmpl->ntparams, targs);
    }
    if (tmpl->ret) f->ret = subst_type(tmpl->ret, tmpl->tparams, tmpl->ntparams, targs);
    f->body = clone_block(tmpl->body, tmpl->tparams, tmpl->ntparams, targs);
    vpush(P.fns, f);
    char **saved_tp = cur_tparams;
    int saved_ntp = cur_ntparams;
    char **saved_lp = cur_ltparams;
    int saved_nlp = cur_nltparams;
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = f->ltparams; cur_nltparams = f->nltparams;
    for (int i = 0; i < f->np; i++) rt(f->params[i].ty, 1);
    if (f->ret) rt(f->ret, 1);
    cur_tparams = saved_tp; cur_ntparams = saved_ntp;
    cur_ltparams = saved_lp; cur_nltparams = saved_nlp;
    process_lifetimes(f);
    return f;
}
static int apply_explicit_targs(Expr *e, char **tps, int ntps, const char *owner, Type **targs, int *bound) {
    if (e->nctargs == 0) return 1;
    if (ntps == 0) {
        Diag *d = derr("0101", "type", e->loc, "`%s` does not take type arguments", owner);
        dlabel(d, "only a generic function or struct accepts `[...]` here");
        dhelp(d, "remove the brackets, or declare it with `fn %s[T](...)`", owner);
        return 0;
    }
    if (e->nctargs != ntps) {
        Diag *d = derr("0103", "type", e->loc, "`%s` takes %d type argument%s but %d %s supplied", owner, ntps, ntps == 1 ? "" : "s", e->nctargs, e->nctargs == 1 ? "was" : "were");
        dlabel(d, "wrong number of type arguments");
        return 0;
    }
    for (int i = 0; i < ntps; i++) {
        rt(e->ctargs[i], 1);
        if (e->ctargs[i]->kind == TY_ERR) return 0;
        targs[i] = e->ctargs[i];
        bound[i] = 1;
    }
    return 1;
}

static void unify_type(Type *pat, Type *arg, FnDecl *tmpl, Type **targs, int *bound, Loc at) {
    if (!pat || !arg || arg->kind == TY_ERR) return;
    if (pat->kind == TY_PARAM) {
        int idx = find_tparam_in(tmpl->tparams, tmpl->ntparams, pat->name);
        if (idx < 0) return;
        if (!bound[idx]) { bound[idx] = 1; targs[idx] = clone_type(arg); }
        else if (!teq(targs[idx], arg)) {
            Diag *d = derr("0101", "type", at, "mismatched types: expected `%s`, found `%s`", type_str(targs[idx]), type_str(arg));
            dlabel(d, "type parameter `%s` was already inferred as `%s`", pat->name, type_str(targs[idx]));
        }
        return;
    }
    if (pat->kind == TY_NAMED) {
        int idx = find_tparam_in(tmpl->tparams, tmpl->ntparams, pat->name);
        if (idx >= 0) {
            if (!bound[idx]) { bound[idx] = 1; targs[idx] = clone_type(arg); }
            else if (!teq(targs[idx], arg)) {
                Diag *d = derr("0101", "type", at, "mismatched types: expected `%s`, found `%s`", type_str(targs[idx]), type_str(arg));
                dlabel(d, "type parameter `%s` was already inferred as `%s`", pat->name, type_str(targs[idx]));
            }
        }
        return;
    }
    if (pat->kind == TY_LIST && arg->kind == TY_LIST) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_ARRAY && arg->kind == TY_ARRAY) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_REF && arg->kind == TY_REF) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_HANDLE && arg->kind == TY_HANDLE) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_TASK && arg->kind == TY_TASK) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_CHAN && arg->kind == TY_CHAN) { unify_type(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_APP && arg->kind == TY_STRUCT && arg->sd->generic_origin) {
        StructDecl *origin = arg->sd->generic_origin;
        if (!strcmp(pat->name, origin->key) && pat->ntargs == arg->sd->ngtargs) {
            for (int i = 0; i < pat->ntargs; i++) unify_type(pat->targs[i], arg->sd->gtargs[i], tmpl, targs, bound, at);
        }
        return;
    }
    if (pat->kind == TY_APP && arg->kind == TY_APP) {
        if (!strcmp(pat->name, arg->name) && pat->ntargs == arg->ntargs) {
            for (int i = 0; i < pat->ntargs; i++) unify_type(pat->targs[i], arg->targs[i], tmpl, targs, bound, at);
        }
        return;
    }
}
static void unify_struct_field(Type *pat, Type *arg, StructDecl *tmpl, Type **targs, int *bound, Loc at) {
    if (!pat || !arg || arg->kind == TY_ERR) return;
    if (pat->kind == TY_PARAM) {
        int idx = find_tparam_in(tmpl->tparams, tmpl->ntparams, pat->name);
        if (idx < 0) return;
        if (!bound[idx]) { bound[idx] = 1; targs[idx] = clone_type(arg); }
        else if (!teq(targs[idx], arg)) {
            Diag *d = derr("0101", "type", at, "mismatched types: expected `%s`, found `%s`", type_str(targs[idx]), type_str(arg));
            dlabel(d, "type parameter `%s` was already inferred as `%s`", pat->name, type_str(targs[idx]));
        }
        return;
    }
    if (pat->kind == TY_NAMED) {
        int idx = find_tparam_in(tmpl->tparams, tmpl->ntparams, pat->name);
        if (idx >= 0) {
            if (!bound[idx]) { bound[idx] = 1; targs[idx] = clone_type(arg); }
            else if (!teq(targs[idx], arg)) {
                Diag *d = derr("0101", "type", at, "mismatched types: expected `%s`, found `%s`", type_str(targs[idx]), type_str(arg));
                dlabel(d, "type parameter `%s` was already inferred as `%s`", pat->name, type_str(targs[idx]));
            }
        }
        return;
    }
    if (pat->kind == TY_LIST && arg->kind == TY_LIST) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_ARRAY && arg->kind == TY_ARRAY) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_REF && arg->kind == TY_REF) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_HANDLE && arg->kind == TY_HANDLE) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_TASK && arg->kind == TY_TASK) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_CHAN && arg->kind == TY_CHAN) { unify_struct_field(pat->elem, arg->elem, tmpl, targs, bound, at); return; }
    if (pat->kind == TY_APP && arg->kind == TY_STRUCT && arg->sd->generic_origin) {
        StructDecl *origin = arg->sd->generic_origin;
        if (!strcmp(pat->name, origin->key) && pat->ntargs == arg->sd->ngtargs) {
            for (int i = 0; i < pat->ntargs; i++) unify_struct_field(pat->targs[i], arg->sd->gtargs[i], tmpl, targs, bound, at);
        }
        return;
    }
    if (pat->kind == TY_APP && arg->kind == TY_APP) {
        if (!strcmp(pat->name, arg->name) && pat->ntargs == arg->ntargs) {
            for (int i = 0; i < pat->ntargs; i++) unify_struct_field(pat->targs[i], arg->targs[i], tmpl, targs, bound, at);
        }
        return;
    }
}

static ModInfo *cur_modinfo(void) {
    for (int i = 0; i < P.mods.n; i++) if (!strcmp(P.mods.a[i]->name, mod0)) return P.mods.a[i];
    return NULL;
}
static int is_module(const char *name) {
    ModInfo *m = cur_modinfo();
    if (!m) return 0;
    for (int i = 0; i < m->imports.n; i++) if (!strcmp(m->imports.a[i], name)) return 1;
    return 0;
}

/* Keep name suggestions small and local: a useful nudge beats a long list of guesses. */
enum { SUG_VALUE, SUG_TYPE, SUG_CONST, SUG_FUNCTION };
static void suggestion_add(StrVec *names, const char *name) {
    if (!name || !*name) return;
    for (int i = 0; i < names->n; i++) if (!strcmp(names->a[i], name)) return;
    vpush(*names, (char *)name);
}
static int name_distance(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    if (na > 128 || nb > 128) return 999;
    size_t cols = nb + 1;
    int *d = xalloc((na + 1) * cols * sizeof(int));
    for (size_t i = 0; i <= na; i++) d[i * cols] = (int)i;
    for (size_t j = 0; j <= nb; j++) d[j] = (int)j;
    for (size_t i = 1; i <= na; i++) for (size_t j = 1; j <= nb; j++) {
        int sub = d[(i - 1) * cols + j - 1] + (a[i - 1] != b[j - 1]);
        int del = d[(i - 1) * cols + j] + 1;
        int ins = d[i * cols + j - 1] + 1;
        int best = sub < del ? (sub < ins ? sub : ins) : (del < ins ? del : ins);
        if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
            int swap = d[(i - 2) * cols + j - 2] + 1;
            if (swap < best) best = swap;
        }
        d[i * cols + j] = best;
    }
    int result = d[na * cols + nb];
    xfree(d);
    return result;
}

static void suggest_name(Diag *d, const char *needle, int kind, const char *module) {
    if (!d || !needle || strlen(needle) < 3) return;
    StrVec names = {0};
    if (kind == SUG_VALUE) {
        for (int i = 0; i < syms.n; i++) suggestion_add(&names, syms.a[i].name);
        for (int i = 0; i < P.consts.n; i++)
            if (!strcmp(P.consts.a[i]->mod, mod0)) suggestion_add(&names, P.consts.a[i]->name);
    } else if (kind == SUG_TYPE) {
        suggestion_add(&names, "int"); suggestion_add(&names, "float");
        suggestion_add(&names, "bool"); suggestion_add(&names, "str");
        for (int i = 0; i < P.structs.n; i++)
            if (!strcmp(P.structs.a[i]->mod, mod0)) suggestion_add(&names, P.structs.a[i]->name);
    } else if (kind == SUG_CONST) {
        for (int i = 0; i < P.consts.n; i++)
            if (!module && !strcmp(P.consts.a[i]->mod, mod0)) suggestion_add(&names, P.consts.a[i]->name);
            else if (module && !strcmp(P.consts.a[i]->mod, module)) suggestion_add(&names, P.consts.a[i]->name);
    } else if (kind == SUG_FUNCTION) {
        for (int i = 0; i < P.fns.n; i++)
            if ((!module && !strcmp(P.fns.a[i]->mod, mod0)) ||
                (module && !strcmp(P.fns.a[i]->mod, module))) suggestion_add(&names, P.fns.a[i]->name);
        if (!module) {
            static const char *builtins[] = {"print", "len", "push", "pop", "clear", "clone", "to_str", "to_float", "to_int", "sqrt", "abs", "fabs", "min", "max", "wrap_add", "wrap_sub", "wrap_mul", "char_at", "substr", "assert", "read_file", "write_file", "spawn", "join", NULL};
            for (int i = 0; builtins[i]; i++) suggestion_add(&names, builtins[i]);
        }
    }
    int best = 99, ties = 0;
    const char *pick = NULL;
    for (int i = 0; i < names.n; i++) {
        if (!strcmp(needle, names.a[i])) continue;
        int dist = name_distance(needle, names.a[i]);
        if (dist < best) { best = dist; pick = names.a[i]; ties = 1; }
        else if (dist == best) ties++;
    }
    /* One edit (including an adjacent swap) is enough for common typos; beyond that
       the compiler starts guessing at names the author may have meant differently. */
    if (pick && best <= 1 && ties == 1) dhelp(d, "did you mean `%s`?", pick);
}

static Var *lookup_var(const char *name) {
    for (int i = syms.n - 1; i >= 0; i--) if (!strcmp(syms.a[i].name, name)) return syms.a[i].v;
    return NULL;
}
static Var *new_var(const char *name, Type *ty, int mut, Loc loc) {
    Var *v = xalloc(sizeof(Var));
    v->name = (char *)name; v->ty = ty; v->mut = mut; v->loc = loc;
    v->id = ++nvar; v->idx = fn0->vars.n;
    v->decloff = loc.off; v->lastuse = -1; v->ldepth = nloop;
    vpush(fn0->vars, v);
    Sym s = { name, v };
    vpush(syms, s);
    return v;
}
static void use_var(Var *v, Loc loc) {
    if (loc.off > v->lastuse) { v->lastuse = loc.off; v->lastloc = loc; }
    for (int d = v->ldepth; d < nloop; d++)
        if (lend[d] > v->lastuse) { v->lastuse = lend[d]; v->lastloc = loc; }
}

int is_place(Expr *e) {
    switch (e->kind) {
    case E_IDENT: return e->var != NULL;
    case E_DEREF: return 1;
    case E_FIELD: case E_INDEX:
        if (e->a->ty && e->a->ty->kind == TY_REF) return 1;
        return is_place(e->a);
    default: return 0;
    }
}
static char *place_ltime(Expr *e) {
    if (!e) return NULL;
    if (e->a && e->a->ty && e->a->ty->kind == TY_REF && e->a->ty->ltime) return e->a->ty->ltime;
    switch (e->kind) {
    case E_IDENT: return e->var && e->var->ty && e->var->ty->kind == TY_REF ? e->var->ty->ltime : NULL;
    case E_DEREF: case E_FIELD: case E_INDEX: return place_ltime(e->a);
    default: return NULL;
    }
}

Var *place_root_var(Expr *e) {
    switch (e->kind) {
    case E_IDENT: return e->var;
    case E_DEREF: case E_FIELD: case E_INDEX: return place_root_var(e->a);
    default: return NULL;
    }
}
static int place_mut(Expr *e) {
    switch (e->kind) {
    case E_IDENT: return e->var->mut || e->var->noinit;
    case E_DEREF: return e->a->ty->kind != TY_REF || e->a->ty->mut;
    case E_FIELD: case E_INDEX:
        if (e->a->ty->kind == TY_REF) return e->a->ty->mut;
        return is_place(e->a) ? place_mut(e->a) : 1;
    default: return 1;
    }
}
static void report_not_mut(Expr *e, Loc at, int is_borrow) {
    Var *root = place_root_var(e);
    Expr *x = e; Var *via = NULL;
    while (x) {
        if (x->kind == E_DEREF && x->a->ty->kind == TY_REF && !x->a->ty->mut) { via = place_root_var(x->a); break; }
        if ((x->kind == E_FIELD || x->kind == E_INDEX) && x->a->ty->kind == TY_REF && !x->a->ty->mut) { via = place_root_var(x->a); break; }
        if (x->kind == E_IDENT) break;
        x = x->a;
    }
    char *txt = src_text(e->loc);
    if (via) {
        Diag *d = derr("0204", "ownership", at, is_borrow ? "cannot borrow `%s` as mutable, it is behind a `&` reference" : "cannot assign to `%s`, which is behind a `&` reference", txt);
        dlabel(d, "`%s` is a shared (read-only) reference", via->name);
        dnote(d, via->loc, "`%s` declared here", via->name);
        dhelp(d, "take the parameter as `&mut` if the function needs to modify it");
    } else if (root) {
        Diag *d = derr("0204", "ownership", at, is_borrow ? "cannot borrow `%s` as mutable, as `%s` is not declared as mutable" : "cannot assign to `%s`, as `%s` is not declared as mutable", txt, root->name);
        dlabel(d, is_borrow ? "cannot borrow as mutable" : "cannot assign");
        dnote(d, root->loc, "`%s` is declared immutable here", root->name);
        dhelp(d, "declare it with `let mut %s`", root->name);
    }
}

static void check_array_size(Type *t, Loc at) {
    if (t->n <= 0) {
        Diag *d = derr("0101", "type", at, "array length must be positive");
        dlabel(d, "length is %lld", (long long)t->n);
        t->n = 1;
        return;
    }
    if (type_bytes(t) > MAX_ARRAY_BYTES) {
        Diag *d = derr("0502", "resource", at, "array of %lld bytes is too large for the stack (limit %d bytes)",
                       (long long)type_bytes(t), MAX_ARRAY_BYTES);
        dlabel(d, "this would exhaust the stack");
        dhelp(d, "use a growable `list[T]` for large data");
    }
}

static void tc_const(ConstDecl *c);
static Type *tc_expr(Expr *e, Type *expect);

static Type *rt(Type *t, int top) {
    if (!t) return t;
    switch (t->kind) {
    case TY_PARAM: break;
    case TY_APP: {
        const char *ck = canon_key(t->name);
        if (!strcmp(ck, "JoinHandle") && !find_struct(t->name)) {
            if (t->ntargs != 1) {
                Diag *d = derr("0101", "type", t->loc, "`JoinHandle` takes exactly one type argument");
                dlabel(d, "wrong number of type arguments");
                t->kind = TY_ERR;
                break;
            }
            Type *elem = rt(t->targs[0], 0);
            t->kind = TY_HANDLE;
            t->elem = elem;
            t->targs = NULL; t->ntargs = 0;
            if (!top) {
                Diag *d = derr("0101", "type", t->loc, "thread handles cannot be stored inside structs, arrays or lists");
                dlabel(d, "a handle only lives in a local variable");
                dhelp(d, "keep the handle in a `let` and pass it to `join` there");
                t->kind = TY_ERR;
            }
            break;
        }
        if (!strcmp(ck, "Task") && !find_struct(t->name)) {
            if (t->ntargs != 1) {
                Diag *d = derr("0101", "type", t->loc, "`Task` takes exactly one type argument");
                dlabel(d, "wrong number of type arguments");
                t->kind = TY_ERR;
                break;
            }
            Type *elem = rt(t->targs[0], 0);
            t->kind = TY_TASK;
            t->elem = elem;
            t->targs = NULL; t->ntargs = 0;
            if (!top) {
                Diag *d = derr("0101", "type", t->loc, "a task cannot be stored inside a struct, an array or a list");
                dlabel(d, "a task only lives in a local variable");
                dhelp(d, "keep it in a `let` and `await` it there");
                t->kind = TY_ERR;
            }
            break;
        }
        if (!strcmp(ck, "Channel") && !find_struct(t->name)) {
            if (t->ntargs != 1) {
                Diag *d = derr("0101", "type", t->loc, "`Channel` takes exactly one type argument");
                dlabel(d, "wrong number of type arguments");
                dhelp(d, "write the type of the values, for example `Channel[int]`");
                t->kind = TY_ERR;
                break;
            }
            Type *elem = rt(t->targs[0], 0);
            t->kind = TY_CHAN;
            t->elem = elem;
            t->targs = NULL; t->ntargs = 0;
            if (elem && (elem->kind == TY_REF || elem->kind == TY_HANDLE || elem->kind == TY_TASK || elem->kind == TY_UNIT)) {
                Diag *d = derr("0101", "type", t->loc, "a channel cannot carry `%s`", type_str(elem));
                dlabel(d, elem->kind == TY_REF ? "the value would outlive its owner" : "this type only lives in a local variable");
                dhelp(d, "send owned data instead; what crosses a channel is copied or moved, never borrowed");
                t->elem = ty_err;
            }
            break;
        }
        StructDecl *sd = find_struct(t->name);
        if (!sd) {
            Diag *d = derr("0102", "type", t->loc, "cannot find type `%s` in this scope", t->name);
            dlabel(d, "unknown type");
            dhelp(d, "built-in types are int, float, bool, str, [T; N], list[T], JoinHandle[T], Task[T], Channel[T]; declare structs with `struct Name:`");
            suggest_name(d, t->name, SUG_TYPE, NULL);
            t->kind = TY_ERR;
            break;
        }
        if (sd->ntparams == 0) {
            Diag *d = derr("0101", "type", t->loc, "struct `%s` does not take type arguments", sd->name);
            dlabel(d, "not a generic struct");
            t->kind = TY_ERR;
            break;
        }
        if (t->ntargs != sd->ntparams) {
            Diag *d = derr("0101", "type", t->loc, "struct `%s` takes %d type argument%s but %d %s supplied", sd->name, sd->ntparams, sd->ntparams == 1 ? "" : "s", t->ntargs, t->ntargs == 1 ? "was" : "were");
            dlabel(d, "wrong number of type arguments");
            t->kind = TY_ERR;
            break;
        }
        for (int i = 0; i < t->ntargs; i++) rt(t->targs[i], 0);
        if (type_has_param(t, cur_tparams, cur_ntparams)) break;
        {
            StructDecl *inst = instantiate_struct(sd, t->targs, t->ntargs, t->loc);
            t->kind = TY_STRUCT;
            t->sd = inst;
            t->targs = NULL; t->ntargs = 0;
        }
        break;
    }
    case TY_HANDLE:
        if (!top) {
            Diag *d = derr("0101", "type", t->loc, "thread handles cannot be stored inside structs, arrays or lists");
            dlabel(d, "a handle only lives in a local variable");
            dhelp(d, "keep the handle in a `let` and pass it to `join` there");
            t->kind = TY_ERR;
            break;
        }
        rt(t->elem, 0);
        break;
    case TY_TASK:
        if (!top) {
            Diag *d = derr("0101", "type", t->loc, "a task cannot be stored inside a struct, an array or a list");
            dlabel(d, "a task only lives in a local variable");
            dhelp(d, "keep it in a `let` and `await` it there");
            t->kind = TY_ERR;
            break;
        }
        rt(t->elem, 0);
        break;
    case TY_NAMED: {
        if (!strcmp(t->name, "Self")) {
            if (!cur_self) {
                Diag *d = derr("0104", "trait", t->loc, "`Self` is only available inside a `trait` or an `impl`");
                dlabel(d, "no type to stand for here");
                dhelp(d, "write the concrete type, for example `&Point`");
                t->kind = TY_ERR;
                break;
            }
            *t = *cur_self;
            break;
        }
        if (find_tparam_in(cur_tparams, cur_ntparams, t->name) >= 0) {
            t->kind = TY_PARAM;
            break;
        }
        if (!strcmp(canon_key(t->name), "JoinHandle")) {
            Diag *d = derr("0101", "type", t->loc, "`JoinHandle` needs the type of the value the thread returns");
            dlabel(d, "missing type argument");
            dhelp(d, "write the return type of the thread function, for example `JoinHandle[int]`");
            t->kind = TY_ERR;
            break;
        }
        StructDecl *sd = find_struct(t->name);
        if (!sd) {
            Diag *d = derr("0102", "type", t->loc, "cannot find type `%s` in this scope", t->name);
            dlabel(d, "unknown type");
            dhelp(d, "built-in types are int, float, bool, str, [T; N], list[T], JoinHandle[T], Task[T], Channel[T]; declare structs with `struct Name:`");
            suggest_name(d, t->name, SUG_TYPE, NULL);
            t->kind = TY_ERR;
        } else if (sd->ntparams > 0) {
            Diag *d = derr("0101", "type", t->loc, "struct `%s` takes %d type argument%s but none were supplied", sd->name, sd->ntparams, sd->ntparams == 1 ? "" : "s");
            dlabel(d, "missing type arguments");
            dhelp(d, "write `%s[...]` with the concrete types, for example `%s[int]`", sd->name, sd->name);
            t->kind = TY_ERR;
        } else { t->kind = TY_STRUCT; t->sd = sd; }
        break;
    }
    case TY_ARRAY:
        rt(t->elem, 0);
        if (t->sizename) {
            ConstDecl *c = find_const(mkkey(mod0, t->sizename));
            if (!c) {
                Diag *d = derr("0102", "type", t->loc, "cannot find constant `%s` for the array length", t->sizename);
                dlabel(d, "unknown constant");
                suggest_name(d, t->sizename, SUG_CONST, NULL);
                t->n = 1;
            } else {
                tc_const(c);
                if (c->cv != CV_INT) { derr("0101", "type", t->loc, "array length `%s` must be an integer constant", t->sizename); t->n = 1; }
                else t->n = c->ci;
            }
            t->sizename = NULL;
        }
        check_array_size(t, t->loc);
        break;
    case TY_LIST: rt(t->elem, 0); break;
    case TY_CHAN: {
        Type *el;
        rt(t->elem, 1);
        el = t->elem;
        if (el && el->kind != TY_ERR && el->kind != TY_PARAM) {
            if (el->kind == TY_REF) {
                Diag *d = derr("0101", "type", t->loc, "a channel cannot carry a reference");
                dlabel(d, "the value would outlive its owner");
                dhelp(d, "send owned data instead; a reference never crosses to another thread");
                t->elem = ty_err;
            } else if (el->kind == TY_HANDLE || el->kind == TY_TASK) {
                Diag *d = derr("0101", "type", t->loc, "a channel cannot carry a `%s`", type_str(el));
                dlabel(d, "a handle only lives in a local variable");
                dhelp(d, "send the value the task or thread produces, not the handle");
                t->elem = ty_err;
            } else if (el->kind == TY_UNIT) {
                Diag *d = derr("0101", "type", t->loc, "a channel needs a value type");
                dlabel(d, "`%s` carries nothing", type_str(t));
                t->elem = ty_err;
            }
        }
        break;
    }
    case TY_REF:
        if (!top) {
            Diag *d = derr("0101", "type", t->loc, "references cannot be stored inside structs, arrays or lists");
            dlabel(d, "reference type not allowed here");
            dhelp(d, "store the value itself (owned), or an index, instead of a reference");
            t->kind = TY_ERR;
            break;
        }
        if (t->ltime && strcmp(t->ltime, "static") != 0 && find_ltparam_in(cur_ltparams, cur_nltparams, t->ltime) < 0) {
            Diag *d = derr("0102", "type", t->loc, "cannot find lifetime `'%s` in this scope", t->ltime);
            dlabel(d, "unknown lifetime");
            dhelp(d, "declare it in the brackets after the function name, for example `fn f['a](x: &'a int):`");
            t->ltime = NULL;
        }
        if (t->elem->kind == TY_REF) {
            Diag *d = derr("0101", "type", t->loc, "references to references are not supported");
            dlabel(d, "use a single `&`");
        }
        rt(t->elem, 0);
        break;
    default: break;
    }
    return t;
}

static Expr *new_expr(int kind, Loc l) { Expr *e = xalloc(sizeof(Expr)); e->kind = kind; e->loc = l; return e; }

static void mismatch(Expr *e, Type *want, Type *got) {
    if (want->kind == TY_ERR || got->kind == TY_ERR) return;
    Diag *d = derr("0101", "type", e->loc, "mismatched types: expected `%s`, found `%s`", type_str(want), type_str(got));
    dlabel(d, "expected `%s`, found `%s`", type_str(want), type_str(got));
    if (want->kind == TY_REF && teq(want->elem, got) && is_place(e))
        dhelp(d, "borrow the value instead: `&%s%s`", want->mut ? "mut " : "", src_text(e->loc));
    else if (got->kind == TY_REF && teq(got->elem, want))
        dhelp(d, "dereference the reference with `*%s`", src_text(e->loc));
    else if (want->kind == TY_FLOAT && got->kind == TY_INT) dhelp(d, "convert explicitly with `to_float(%s)`", src_text(e->loc));
    else if (want->kind == TY_INT && got->kind == TY_FLOAT) dhelp(d, "convert explicitly with `to_int(%s)`", src_text(e->loc));
    else if (want->kind == TY_BOOL) dhelp(d, "conditions must be `bool`; compare explicitly, e.g. `x != 0`");
}

static int sx_block(Block *b, const char *v);
static int sx_expr(Expr *e, const char *v) {
    if (!e) return 0;
    switch (e->kind) {
    case E_IDENT: return !strcmp(e->name, v);
    case E_INDEX:
        if (e->a->kind == E_IDENT && !strcmp(e->a->name, v)) return sx_expr(e->b, v);
        return sx_expr(e->a, v) || sx_expr(e->b, v);
    case E_ADDR:
        if (!e->mut && e->a->kind == E_IDENT && !strcmp(e->a->name, v)) return 0;
        return sx_expr(e->a, v);
    case E_CALL: {
        Expr *c = e->a;
        if (c->kind == E_IDENT && !strcmp(c->name, "len") && e->nargs == 1) {
            Expr *a0 = e->args[0];
            if (a0->kind == E_ADDR && !a0->mut) a0 = a0->a;
            if (a0->kind == E_IDENT && !strcmp(a0->name, v)) return 0;
        }
        if (c->kind == E_FIELD && !strcmp(c->name, "len") && e->nargs == 0 &&
            c->a->kind == E_IDENT && !strcmp(c->a->name, v)) return 0;
        int r = sx_expr(c, v);
        for (int i = 0; i < e->nargs; i++) r |= sx_expr(e->args[i], v);
        return r;
    }
    default: {
        int r = sx_expr(e->a, v) || sx_expr(e->b, v);
        for (int i = 0; i < e->nargs; i++) r |= sx_expr(e->args[i], v);
        return r;
    }
    }
}
static int sx_stmt(Stmt *s, const char *v) {
    switch (s->kind) {
    case S_LET: return !strcmp(s->name, v) || sx_expr(s->e, v);
    case S_ASSIGN: return sx_expr(s->lhs, v) || sx_expr(s->e, v);
    case S_EXPR: case S_RETURN: return sx_expr(s->e, v);
    case S_IF: return sx_expr(s->e, v) || sx_block(s->body, v) || (s->els && sx_block(s->els, v));
    case S_WHILE: return sx_expr(s->e, v) || sx_block(s->body, v);
    case S_FOR: return !strcmp(s->name, v) || sx_expr(s->e, v) || sx_expr(s->e2, v) || sx_block(s->body, v);
    default: return 0;
    }
}
static int sx_block(Block *b, const char *v) {
    for (int i = 0; i < b->n; i++) if (sx_stmt(b->s[i], v)) return 1;
    return 0;
}

static void fold_bin(Expr *e) {
    Expr *a = e->a, *b = e->b;
    int op = e->op;
    if (a->cv == CV_INT && b->cv == CV_INT) {
        int64_t x = a->cint, y = b->cint, r = 0;
        int ov = 0, bres = 0;
        switch (op) {
        case P_PLUS: ov = ovf_add(x, y, &r); break;
        case P_MINUS: ov = ovf_sub(x, y, &r); break;
        case P_STAR: ov = ovf_mul(x, y, &r); break;
        case P_SLASH: if (y == 0) return; if (x == INT64_MIN && y == -1) ov = 1; else r = x / y; break;
        case P_PCT: if (y == 0) return; if (x == INT64_MIN && y == -1) ov = 1; else r = x % y; break;
        case P_EQEQ: r = x == y; bres = 1; break;
        case P_NE: r = x != y; bres = 1; break;
        case P_LT: r = x < y; bres = 1; break;
        case P_LE: r = x <= y; bres = 1; break;
        case P_GT: r = x > y; bres = 1; break;
        case P_GE: r = x >= y; bres = 1; break;
        default: return;
        }
        if (ov) {
            Diag *d = derr("0402", "overflow", e->loc, "integer overflow in constant expression `%s`", src_text(e->loc));
            dlabel(d, "result does not fit in `int` (-9223372036854775808 .. 9223372036854775807)");
            dhelp(d, "use `wrap_add` / `wrap_sub` / `wrap_mul` if wrap-around is intended, or use smaller values");
            return;
        }
        e->cv = bres ? CV_BOOL : CV_INT; e->cint = r;
    } else if (a->cv == CV_FLOAT && b->cv == CV_FLOAT) {
        double x = a->cfloat, y = b->cfloat;
        switch (op) {
        case P_PLUS: e->cv = CV_FLOAT; e->cfloat = x + y; break;
        case P_MINUS: e->cv = CV_FLOAT; e->cfloat = x - y; break;
        case P_STAR: e->cv = CV_FLOAT; e->cfloat = x * y; break;
        case P_SLASH: if (y != 0.0) { e->cv = CV_FLOAT; e->cfloat = x / y; } break;
        case P_EQEQ: e->cv = CV_BOOL; e->cint = x == y; break;
        case P_NE: e->cv = CV_BOOL; e->cint = x != y; break;
        case P_LT: e->cv = CV_BOOL; e->cint = x < y; break;
        case P_LE: e->cv = CV_BOOL; e->cint = x <= y; break;
        case P_GT: e->cv = CV_BOOL; e->cint = x > y; break;
        case P_GE: e->cv = CV_BOOL; e->cint = x >= y; break;
        }
    } else if (a->cv == CV_BOOL && b->cv == CV_BOOL) {
        int64_t x = a->cint, y = b->cint;
        switch (op) {
        case K_AND: e->cv = CV_BOOL; e->cint = x && y; break;
        case K_OR: e->cv = CV_BOOL; e->cint = x || y; break;
        case P_EQEQ: e->cv = CV_BOOL; e->cint = x == y; break;
        case P_NE: e->cv = CV_BOOL; e->cint = x != y; break;
        }
    }
}

static const char *opname(int op) {
    switch (op) {
    case P_PLUS: return "+"; case P_MINUS: return "-"; case P_STAR: return "*";
    case P_SLASH: return "/"; case P_PCT: return "%"; case P_EQEQ: return "==";
    case P_NE: return "!="; case P_LT: return "<"; case P_LE: return "<=";
    case P_GT: return ">"; case P_GE: return ">="; case K_AND: return "and"; case K_OR: return "or";
    }
    return "?";
}

static Type *tc_binary(Expr *e) {
    int op = e->op;
    if (op == K_AND || op == K_OR) {
        Type *ta = tc_expr(e->a, ty_bool), *tb = tc_expr(e->b, ty_bool);
        if (!teq(ta, ty_bool)) mismatch(e->a, ty_bool, ta);
        if (!teq(tb, ty_bool)) mismatch(e->b, ty_bool, tb);
        fold_bin(e);
        return ty_bool;
    }
    Type *ta = tc_expr(e->a, NULL), *tb = tc_expr(e->b, NULL);
    if (ta->kind == TY_ERR || tb->kind == TY_ERR) return ty_err;
    int cmp = op == P_EQEQ || op == P_NE || op == P_LT || op == P_LE || op == P_GT || op == P_GE;
    int eqop = op == P_EQEQ || op == P_NE;
    int sa = is_strlike(ta), sb = is_strlike(tb);
    if (sa || sb) {
        if (sa && sb && op == P_PLUS) return ty_str;
        if (sa && sb && eqop) return ty_bool;
        Diag *d = derr("0101", "type", e->loc, "cannot apply `%s` to `%s` and `%s`", opname(op), type_str(ta), type_str(tb));
        dlabel(d, "invalid operands");
        if (sa && sb) dhelp(d, "strings support `+` (concatenate), `==` and `!=`");
        else dhelp(d, "convert numbers with `to_str(x)` before joining with a string");
        return ty_err;
    }
    if (!teq(ta, tb)) {
        Diag *d = derr("0101", "type", e->loc, "mismatched types: cannot apply `%s` to `%s` and `%s`", opname(op), type_str(ta), type_str(tb));
        dlabel(d, "`%s` on the left, `%s` on the right", type_str(ta), type_str(tb));
        if ((ta->kind == TY_INT && tb->kind == TY_FLOAT) || (ta->kind == TY_FLOAT && tb->kind == TY_INT))
            dhelp(d, "CodeFun never converts numbers implicitly: use `to_float(...)` or `to_int(...)`");
        else if (ta->kind == TY_REF || tb->kind == TY_REF)
            dhelp(d, "dereference a reference with `*r` before using it in arithmetic");
        return ty_err;
    }
    if (ta->kind == TY_INT || ta->kind == TY_FLOAT) {
        if (!cmp && ta->kind == TY_FLOAT && op == P_PCT) {
            Diag *d = derr("0101", "type", e->loc, "operator `%%` is only defined for `int`");
            dlabel(d, "floats have no remainder operator");
            return ty_err;
        }
        if ((op == P_SLASH || op == P_PCT) && ta->kind == TY_INT && e->b->cv == CV_INT && e->b->cint == 0) {
            Diag *d = derr("0403", "overflow", e->b->loc, "division by zero");
            dlabel(d, "the divisor is the constant 0");
            dhelp(d, "check the divisor before dividing: `if d != 0:`");
            return ty_int;
        }
        fold_bin(e);
        return cmp ? ty_bool : ta;
    }
    if (ta->kind == TY_BOOL && eqop) { fold_bin(e); return ty_bool; }
    Diag *d = derr("0101", "type", e->loc, "operator `%s` cannot be applied to type `%s`", opname(op), type_str(ta));
    dlabel(d, "unsupported operand type");
    return ty_err;
}

static Type *tc_builtin(Expr *e, int bi, Expr **args, int n, int recvdone) {
    const char *name = builtin_name(bi);
    Type **at = xalloc(sizeof(Type *) * (size_t)(n + 1));
    for (int i = 0; i < n; i++) at[i] = (i == 0 && recvdone) ? args[0]->ty : tc_expr(args[i], NULL);
#define ARITY(k) do { if (n != (k)) { Diag *d_ = derr("0103", "type", e->loc, "`%s` takes %d argument%s but %d %s supplied", name, (k), (k) == 1 ? "" : "s", n, n == 1 ? "was" : "were"); dlabel(d_, "wrong number of arguments"); return ty_err; } } while (0)
#define WANT(i, T) do { if (!teq((T), at[i])) { mismatch(args[i], (T), at[i]); return ty_err; } } while (0)
    switch (bi) {
    case B_PRINT:
        for (int i = 0; i < n; i++) {
            Type *s = strip_ref(at[i]);
            if (s->kind == TY_ERR) continue;
            if (s->kind != TY_INT && s->kind != TY_FLOAT && s->kind != TY_BOOL && s->kind != TY_STR) {
                Diag *d = derr("0101", "type", args[i]->loc, "cannot print a value of type `%s`", type_str(at[i]));
                dlabel(d, "not printable");
                dhelp(d, "print supports int, float, bool and str; print fields or elements one by one");
            }
        }
        return ty_unit;
    case B_LEN: {
        ARITY(1);
        Type *s = strip_ref(at[0]);
        if (s->kind == TY_ERR) return ty_int;
        if (s->kind == TY_CHAN) return ty_int;
        if (s->kind != TY_STR && s->kind != TY_LIST && s->kind != TY_ARRAY) {
            Diag *d = derr("0101", "type", args[0]->loc, "`len` expects a str, array, list or channel, found `%s`", type_str(at[0]));
            dlabel(d, "no length");
            return ty_int;
        }
        if (s->kind == TY_ARRAY && (is_place(args[0]) || args[0]->kind == E_ADDR)) { e->cv = CV_INT; e->cint = s->n; }
        return ty_int;
    }
    case B_PUSH: {
        ARITY(2);
        Type *l = at[0];
        if (l->kind == TY_ERR) return ty_unit;
        if (!(l->kind == TY_REF && l->mut && l->elem->kind == TY_LIST)) {
            Diag *d = derr("0101", "type", args[0]->loc, "`push` needs a mutable list: expected `&mut list[T]`, found `%s`", type_str(l));
            dlabel(d, "not a mutable borrow of a list");
            dhelp(d, "write `push(&mut v, x)` or `v.push(x)` where `v` is a `let mut` list");
            return ty_unit;
        }
        if (!assignable(l->elem->elem, at[1])) mismatch(args[1], l->elem->elem, at[1]);
        return ty_unit;
    }
    case B_POP: case B_CLEAR: {
        ARITY(1);
        Type *l = at[0];
        if (l->kind == TY_ERR) return bi == B_POP ? ty_err : ty_unit;
        if (!(l->kind == TY_REF && l->mut && l->elem->kind == TY_LIST)) {
            Diag *d = derr("0101", "type", args[0]->loc, "`%s` needs a mutable list: expected `&mut list[T]`, found `%s`", name, type_str(l));
            dlabel(d, "not a mutable borrow of a list");
            return bi == B_POP ? ty_err : ty_unit;
        }
        return bi == B_POP ? l->elem->elem : ty_unit;
    }
    case B_CLONE: {
        ARITY(1);
        Type *s = strip_ref(at[0]);
        if (s->kind == TY_CHAN) {
            Diag *d = derr("0101", "type", args[0]->loc, "a channel cannot be cloned");
            dlabel(d, "two handles would close the channel twice");
            dhelp(d, "write `share(&ch)` to hand out another handle for the same channel");
        }
        if (has_handle(s, 0)) {
            Diag *d = derr("0101", "type", args[0]->loc, "`%s` holds a C resource and cannot be cloned", type_str(s));
            dlabel(d, "two owners would close it twice");
        }
        return s;
    }
    case B_TO_STR:
        ARITY(1);
        if (at[0]->kind != TY_INT && at[0]->kind != TY_FLOAT && at[0]->kind != TY_BOOL && at[0]->kind != TY_ERR && !is_strlike(at[0])) {
            Diag *d = derr("0101", "type", args[0]->loc, "`to_str` expects int, float, bool or str, found `%s`", type_str(at[0]));
            dlabel(d, "cannot convert to str");
            return ty_str;
        }
        return ty_str;
    case B_TO_FLOAT: ARITY(1); WANT(0, ty_int); return ty_float;
    case B_TO_INT: ARITY(1); WANT(0, ty_float); return ty_int;
    case B_SQRT: ARITY(1); WANT(0, ty_float); return ty_float;
    case B_FABS: ARITY(1); WANT(0, ty_float); return ty_float;
    case B_ABS: ARITY(1); WANT(0, ty_int); return ty_int;
    case B_MIN: case B_MAX: case B_WADD: case B_WSUB: case B_WMUL:
        ARITY(2); WANT(0, ty_int); WANT(1, ty_int); return ty_int;
    case B_CHAR_AT:
        ARITY(2);
        if (!is_strlike(at[0]) && at[0]->kind != TY_ERR) { mismatch(args[0], ty_refstr, at[0]); return ty_int; }
        WANT(1, ty_int);
        return ty_int;
    case B_SUBSTR:
        ARITY(3);
        if (!is_strlike(at[0]) && at[0]->kind != TY_ERR) { mismatch(args[0], ty_refstr, at[0]); return ty_str; }
        WANT(1, ty_int); WANT(2, ty_int);
        return ty_str;
    case B_ASSERT: ARITY(1); WANT(0, ty_bool); return ty_unit;
    case B_READ_FILE:
        ARITY(1);
        if (!is_strlike(at[0]) && at[0]->kind != TY_ERR) { mismatch(args[0], ty_refstr, at[0]); }
        return ty_str;
    case B_WRITE_FILE:
        ARITY(2);
        for (int i = 0; i < 2; i++)
            if (!is_strlike(at[i]) && at[i]->kind != TY_ERR) mismatch(args[i], ty_refstr, at[i]);
        return ty_unit;
    case B_JOIN:
        ARITY(1);
        if (at[0]->kind == TY_ERR) return ty_err;
        if (at[0]->kind != TY_HANDLE) {
            Diag *d = derr("0101", "type", args[0]->loc, "`join` expects a `JoinHandle[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a thread handle");
            dhelp(d, "create a handle with `spawn(worker, ...)` first");
            return ty_err;
        }
        return at[0]->elem ? at[0]->elem : ty_unit;
    case B_AWAIT:
        ARITY(1);
        if (at[0]->kind == TY_ERR) return ty_err;
        if (at[0]->kind != TY_TASK) {
            Diag *d = derr("0101", "type", args[0]->loc, "`await` expects a `Task[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a task");
            dhelp(d, "call an `async fn` to get one, then `await` that value");
            return ty_err;
        }
        return at[0]->elem ? at[0]->elem : ty_unit;
    case B_SEND: {
        ARITY(2);
        Type *c = strip_ref(at[0]);
        if (c->kind == TY_ERR) return ty_unit;
        if (c->kind != TY_CHAN) {
            Diag *d = derr("0101", "type", args[0]->loc, "`send` needs a `Channel[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a channel");
            dhelp(d, "create one with `channel[T]()` and share it with `share(ch)`");
            return ty_unit;
        }
        if (!assignable(c->elem, at[1])) mismatch(args[1], c->elem, at[1]);
        return ty_unit;
    }
    case B_RECV: {
        ARITY(1);
        Type *c = strip_ref(at[0]);
        if (c->kind == TY_ERR) return ty_err;
        if (c->kind != TY_CHAN) {
            Diag *d = derr("0101", "type", args[0]->loc, "`recv` needs a `Channel[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a channel");
            dhelp(d, "create one with `channel[T]()` and share it with `share(ch)`");
            return ty_err;
        }
        return c->elem ? c->elem : ty_err;
    }
    case B_CLOSE_CHAN: {
        ARITY(1);
        Type *c = strip_ref(at[0]);
        if (c->kind == TY_ERR) return ty_unit;
        if (c->kind != TY_CHAN) {
            Diag *d = derr("0101", "type", args[0]->loc, "`close` needs a `Channel[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a channel");
            return ty_unit;
        }
        return ty_unit;
    }
    case B_SHARE: {
        ARITY(1);
        Type *c = strip_ref(at[0]);
        if (c->kind == TY_ERR) return ty_err;
        if (c->kind != TY_CHAN) {
            Diag *d = derr("0101", "type", args[0]->loc, "`share` needs a `Channel[T]`, found `%s`", type_str(at[0]));
            dlabel(d, "not a channel");
            dhelp(d, "`share` hands out another handle for the same channel");
            return ty_err;
        }
        return c;
    }
    case B_SLEEP:
        ARITY(1);
        WANT(0, ty_int);
        return ty_unit;
    case B_SPAWN:
        return ty_err;
    }
    return ty_err;
#undef ARITY
#undef WANT
}

static char *call_ltime(FnDecl *f, Expr **args, int total) {
    if (!f || !f->ret || f->ret->kind != TY_REF || !f->ret->ltime) return NULL;
    const char *want = f->ret->ltime;
    for (int i = 0; i < total && i < f->np; i++) {
        Type *pt = f->params[i].ty;
        if (!pt || pt->kind != TY_REF || !pt->ltime || strcmp(pt->ltime, want)) continue;
        Type *at = args[i] ? args[i]->ty : NULL;
        if (at && at->kind == TY_REF && at->ltime) return at->ltime;
    }
    return NULL;
}
static Type *task_of(Type *elem) {
    Type *t = xalloc(sizeof(Type));
    memset(t, 0, sizeof *t);
    t->kind = TY_TASK;
    t->elem = elem;
    t->loc = elem ? elem->loc : (Loc){0};
    return t;
}

static Type *call_ret_type(FnDecl *f, Expr **args, int total) {
    Type *r = f->ret ? f->ret : ty_unit;
    if (f->is_async) return task_of(r);
    if (r->kind != TY_REF || !r->ltime) return r;
    Type *c = clone_type(r);
    c->ltime = call_ltime(f, args, total);
    return c;
}

static Type *tc_call(Expr *e) {
    Expr *c = e->a;
    char *name = NULL, *qual = NULL;
    Expr *recv = NULL;
    if (c->kind == E_IDENT) {
        name = c->name;
        if (lookup_var(name)) {
            Diag *d = derr("0101", "type", c->loc, "`%s` is a variable, not a function", name);
            dlabel(d, "cannot call a value");
            for (int i = 0; i < e->nargs; i++) tc_expr(e->args[i], NULL);
            return ty_err;
        }
    } else if (c->kind == E_FIELD) {
        Expr *b = c->a;
        name = c->name;
        if (b->kind == E_IDENT && !lookup_var(b->name) && is_module(b->name)) qual = b->name;
        else recv = b;
    } else {
        Diag *d = derr("0101", "type", c->loc, "this expression cannot be called");
        dlabel(d, "not a function");
        for (int i = 0; i < e->nargs; i++) tc_expr(e->args[i], NULL);
        return ty_err;
    }

    if (!recv && !qual && name && !strcmp(name, "spawn") && !find_fn(mkkey(mod0, name)) && !find_struct(mkkey(mod0, name))) {
        if (e->nctargs) {
            apply_explicit_targs(e, NULL, 0, "spawn", NULL, NULL);
            return ty_err;
        }
        if (e->nargs < 1) {
            Diag *d = derr("0103", "type", e->loc, "`spawn` takes a function name and its arguments but none were supplied");
            dlabel(d, "wrong number of arguments");
            return ty_err;
        }
        Expr *fa = e->args[0];
        char *wname = NULL, *wqual = NULL;
        if (fa->kind == E_IDENT) wname = fa->name;
        else if (fa->kind == E_FIELD && fa->a->kind == E_IDENT && is_module(fa->a->name)) { wqual = fa->a->name; wname = fa->name; }
        else {
            Diag *d = derr("0101", "type", fa->loc, "`spawn` expects a function name as its first argument");
            dlabel(d, "not a function name");
            dhelp(d, "write `spawn(worker, ...)` where `worker` is a declared function");
            for (int i = 1; i < e->nargs; i++) tc_expr(e->args[i], NULL);
            return ty_err;
        }
        char *wkey = wqual ? mkkey(wqual, wname) : mkkey(mod0, wname);
        FnDecl *worker = find_fn(wkey);
        if (!worker) {
            Diag *d = derr("0102", "type", fa->loc, "cannot find function `%s` in this scope", wname);
            dlabel(d, "not found");
            dhelp(d, "declare the thread function before spawning it");
            for (int i = 1; i < e->nargs; i++) tc_expr(e->args[i], NULL);
            return ty_err;
        }
        if (worker->is_extern) {
            Diag *d = derr("0101", "type", fa->loc, "cannot spawn an `extern fn` as a thread");
            dlabel(d, "C functions cannot be thread entry points");
            for (int i = 1; i < e->nargs; i++) tc_expr(e->args[i], NULL);
            return ty_err;
        }
        if (worker->is_async) {
            Diag *d = derr("0101", "type", fa->loc, "`%s` is `async`, so it already runs on the executor", worker->name);
            dlabel(d, "no thread needed");
            dhelp(d, "call `%s(...)` to get a `Task`, then `await` it", worker->name);
            for (int i = 1; i < e->nargs; i++) tc_expr(e->args[i], NULL);
            return ty_err;
        }
        int sntotal = e->nargs - 1;
        FnDecl *wconc = worker;
        Type **argtys = xalloc(sizeof(Type *) * (size_t)(sntotal > 0 ? sntotal : 1));
        if (worker->ntparams > 0) {
            if (sntotal != worker->np) {
                Diag *d = derr("0103", "type", e->loc, "function `%s` takes %d argument%s but %d %s supplied", worker->name, worker->np, worker->np == 1 ? "" : "s", sntotal, sntotal == 1 ? "was" : "were");
                dlabel(d, "wrong number of arguments");
                dnote(d, worker->loc, "function `%s` defined here", worker->name);
                for (int i = 0; i < sntotal; i++) tc_expr(e->args[i + 1], NULL);
                return ty_err;
            }
            Type **targs = xalloc(sizeof(Type *) * (size_t)worker->ntparams);
            int *bound = xalloc(sizeof(int) * (size_t)worker->ntparams);
            for (int i = 0; i < sntotal; i++) {
                argtys[i] = tc_expr(e->args[i + 1], NULL);
                unify_type(worker->params[i].ty, argtys[i], worker, targs, bound, e->args[i + 1]->loc);
            }
            for (int i = 0; i < worker->ntparams; i++) {
                if (!bound[i]) {
                    Diag *d = derr("0101", "type", e->loc, "cannot infer type parameter `%s` for function `%s`", worker->tparams[i], worker->name);
                    dlabel(d, "type cannot be inferred from the arguments");
                    dhelp(d, "pass an argument whose type determines `%s`", worker->tparams[i]);
                }
            }
            wconc = instantiate_fn(worker, targs, worker->ntparams, e->loc);
            for (int i = 0; i < sntotal; i++) if (!assignable(wconc->params[i].ty, argtys[i])) mismatch(e->args[i + 1], wconc->params[i].ty, argtys[i]);
        } else {
            if (sntotal != worker->np) {
                Diag *d = derr("0103", "type", e->loc, "function `%s` takes %d argument%s but %d %s supplied", worker->name, worker->np, worker->np == 1 ? "" : "s", sntotal, sntotal == 1 ? "was" : "were");
                dlabel(d, "wrong number of arguments");
                dnote(d, worker->loc, "function `%s` defined here", worker->name);
                for (int i = 0; i < sntotal; i++) tc_expr(e->args[i + 1], NULL);
                return ty_err;
            }
            for (int i = 0; i < sntotal; i++) {
                argtys[i] = tc_expr(e->args[i + 1], wconc->params[i].ty);
                if (!assignable(wconc->params[i].ty, argtys[i])) mismatch(e->args[i + 1], wconc->params[i].ty, argtys[i]);
            }
        }
        for (int i = 0; i < wconc->np; i++) {
            if (wconc->params[i].ty->kind == TY_REF) {
                Diag *d = derr("0101", "type", wconc->params[i].loc, "thread function `%s` cannot take a reference parameter `%s`", wconc->name, wconc->params[i].name);
                dlabel(d, "references cannot be sent to another thread");
                dhelp(d, "pass owned values by value instead; they are moved into the thread");
            }
        }
        e->builtin = B_SPAWN;
        e->fn = wconc;
        if (fn0) vpush(fn0->calls, wconc);
        Expr **nargs = xalloc(sizeof(Expr *) * (size_t)(sntotal > 0 ? sntotal : 1));
        for (int i = 0; i < sntotal; i++) nargs[i] = e->args[i + 1];
        e->args = nargs;
        e->nargs = sntotal;
        Type *ht = xalloc(sizeof(Type));
        ht->kind = TY_HANDLE;
        ht->loc = e->loc;
        ht->elem = wconc->ret ? wconc->ret : ty_unit;
        return ht;
    }
    e->method_call = recv != NULL;
    FnDecl *fn = NULL; StructDecl *sd = NULL; int bi = B_NONE;
    Type *rty = NULL;
    if (qual) {
        char *key = mkkey(qual, name);
        fn = find_fn(key); sd = find_struct(key);
    } else if (!recv) {
        char *key = mkkey(mod0, name);
        fn = find_fn(key); sd = find_struct(key);
        if (!fn && !sd) bi = builtin_id(name);
    } else {
        rty = tc_expr(recv, NULL);
        fn = find_fn(mkkey(mod0, name));
        Type *st = strip_ref(rty);
        if (!fn && st->kind == TY_STRUCT) fn = find_fn(mkkey(st->sd->mod, name));
        if (!fn && st->kind == TY_STRUCT) {
            ImplDecl *which = NULL;
            fn = impl_method_for(name, st->sd, &which);
            if (!fn && which) {
                Diag *d = derr("0104", "trait", c->loc, "more than one trait gives `%s` a method `%s`", st->sd->name, name);
                dlabel(d, "ambiguous method");
                for (int i = 0; i < P.impls.n; i++) {
                    ImplDecl *im = P.impls.a[i];
                    if (im->sd != st->sd || !impl_method(im, name)) continue;
                    TraitDecl *tr = find_trait(im->trait_key);
                    dnote(d, i < 6 ? im->loc : im->loc, "in trait `%s`", tr ? tr->name : im->trait_name);
                }
                dhelp(d, "rename one of the methods, or call the function that implements it directly");
                for (int i = 0; i < e->nargs; i++) tc_expr(e->args[i], NULL);
                return ty_err;
            }
        }
        if (!fn) bi = builtin_id(name);
    }
    int off = recv ? 1 : 0;
    int total = e->nargs + off;
    Expr **args = xalloc(sizeof(Expr *) * (size_t)(total + 1));
    if (recv) args[0] = recv;
    for (int i = 0; i < e->nargs; i++) args[i + off] = e->args[i];

    if (!fn && !sd && bi == B_NONE) {
        Diag *d;
        if (recv) {
            d = derr("0102", "type", c->loc, "no function or method `%s` found for type `%s`", name, type_str(rty));
            dlabel(d, "unknown method");
        } else if (qual) {
            d = derr("0102", "type", c->loc, "cannot find `%s` in module `%s`", name, qual);
            dlabel(d, "not found in module");
        } else {
            d = derr("0102", "type", c->loc, "cannot find function `%s` in this scope", name);
            dlabel(d, "not found");
            dhelp(d, "check the spelling, or declare/import the function before calling it");
        }
        if (recv) {
            Type *mt = strip_ref(rty);
            for (int i = 0; i < P.impls.n && mt && mt->kind == TY_STRUCT; i++) {
                ImplDecl *im = P.impls.a[i];
                if (!im->sd || !impl_method(im, name)) continue;
                TraitDecl *tr = find_trait(im->trait_key);
                dhelp(d, "`%s` gets `%s` from trait `%s`; write `impl %s for %s:`", im->sd->name, name, tr ? tr->name : im->trait_name, tr ? tr->name : im->trait_name, type_str(mt));
                break;
            }
            suggest_name(d, name, SUG_FUNCTION, NULL);
        }
        else if (qual) suggest_name(d, name, SUG_FUNCTION, qual);
        else suggest_name(d, name, SUG_FUNCTION, NULL);
        for (int i = off; i < total; i++) tc_expr(args[i], NULL);
        return ty_err;
    }

    if (recv) {
        int needref = 0, needmut = 0;
        if (fn && fn->np > 0 && fn->params[0].ty->kind == TY_REF) { needref = 1; needmut = fn->params[0].ty->mut; }
        else if (!fn && (bi == B_PUSH || bi == B_POP || bi == B_CLEAR)) { needref = 1; needmut = 1; }
        if (needref && rty->kind != TY_REF && rty->kind != TY_ERR) {
            if (!is_place(recv)) {
                Diag *d = derr("0101", "type", recv->loc, "cannot call `%s` on a temporary value that must be borrowed", name);
                dlabel(d, "temporary value");
                dhelp(d, "store it in a variable first with `let`");
            } else {
                if (needmut && !place_mut(recv)) report_not_mut(recv, recv->loc, 1);
                Expr *ad = new_expr(E_ADDR, recv->loc);
                ad->a = recv; ad->mut = needmut; ad->ty = ty_ref(rty, needmut);
                ad->two_phase = recv->kind == E_IDENT;
                args[0] = ad;
            }
        }
    }
    e->args = args; e->nargs = total;

    if (sd) {
        if (e->nctargs && sd->ntparams == 0) {
            apply_explicit_targs(e, NULL, 0, sd->name, NULL, NULL);
            return ty_err;
        }
        if (sd->close) {
            Diag *d = derr("0101", "type", e->loc, "`%s` comes from C and cannot be built in CodeFun", sd->name);
            dlabel(d, "only an `extern fn` can return one");
            return ty_err;
        }
        if (sd->ntparams > 0) {
            if (total != sd->nf) {
                Diag *d = derr("0103", "type", e->loc, "struct `%s` has %d field%s but %d value%s supplied", sd->name, sd->nf, sd->nf == 1 ? "" : "s", total, total == 1 ? " was" : "s were");
                dlabel(d, "wrong number of fields");
                for (int i = 0; i < total; i++) tc_expr(args[i], NULL);
                return ty_err;
            }
            Type **targs = xalloc(sizeof(Type *) * (size_t)sd->ntparams);
            int *bound = xalloc(sizeof(int) * (size_t)sd->ntparams);
            Type **argtys = xalloc(sizeof(Type *) * (size_t)(total > 0 ? total : 1));
            if (!apply_explicit_targs(e, sd->tparams, sd->ntparams, sd->name, targs, bound)) return ty_err;
            if (cur_expect && cur_expect->kind == TY_STRUCT && cur_expect->sd->generic_origin == sd
                && cur_expect->sd->ngtargs == sd->ntparams) {
                for (int i = 0; i < sd->ntparams; i++) {
                    if (!type_has_param(cur_expect->sd->gtargs[i], sd->tparams, sd->ntparams)) {
                        bound[i] = 1;
                        targs[i] = clone_type(cur_expect->sd->gtargs[i]);
                    }
                }
            }
            for (int i = 0; i < total; i++) {
                argtys[i] = tc_expr(args[i], NULL);
                unify_struct_field(sd->ftypes[i], argtys[i], sd, targs, bound, args[i]->loc);
            }
            int missing = 0;
            for (int i = 0; i < sd->ntparams; i++) {
                if (!bound[i]) {
                    missing = 1;
                    Diag *d = derr("0101", "type", e->loc, "cannot infer type parameter `%s` for struct `%s`", sd->tparams[i], sd->name);
                    dlabel(d, "type cannot be inferred from the field values");
                    dhelp(d, "pass a value whose type determines `%s`, or annotate the variable: `let v: %s[...] = ...`", sd->tparams[i], sd->name);
                }
            }
            if (missing) return ty_err;
            StructDecl *inst = instantiate_struct(sd, targs, sd->ntparams, e->loc);
            if (inst == sd) return ty_err;
            e->sd = inst;
            for (int i = 0; i < total; i++) if (!assignable(inst->ftypes[i], argtys[i])) mismatch(args[i], inst->ftypes[i], argtys[i]);
            return inst->ty;
        }
        e->sd = sd;
        if (total != sd->nf) {
            Diag *d = derr("0103", "type", e->loc, "struct `%s` has %d field%s but %d value%s supplied", sd->name, sd->nf, sd->nf == 1 ? "" : "s", total, total == 1 ? " was" : "s were");
            dlabel(d, "wrong number of fields");
            for (int i = 0; i < total; i++) tc_expr(args[i], NULL);
        } else {
            for (int i = 0; i < total; i++) {
                Type *t = tc_expr(args[i], sd->ftypes[i]);
                if (!assignable(sd->ftypes[i], t)) mismatch(args[i], sd->ftypes[i], t);
            }
        }
        return sd->ty;
    }
    if (fn) {
        if (e->nctargs && fn->ntparams == 0) {
            apply_explicit_targs(e, NULL, 0, fn->name, NULL, NULL);
            return ty_err;
        }
        if (fn->ntparams > 0) {
            if (total != fn->np) {
                Diag *d = derr("0103", "type", e->loc, "function `%s` takes %d argument%s but %d %s supplied", fn->name, fn->np, fn->np == 1 ? "" : "s", total, total == 1 ? "was" : "were");
                dlabel(d, "wrong number of arguments");
                dnote(d, fn->loc, "function `%s` defined here", fn->name);
                for (int i = off; i < total; i++) tc_expr(args[i], NULL);
                return ty_err;
            }
            Type **targs = xalloc(sizeof(Type *) * (size_t)fn->ntparams);
            int *bound = xalloc(sizeof(int) * (size_t)fn->ntparams);
            Type **argtys = xalloc(sizeof(Type *) * (size_t)(total > 0 ? total : 1));
            if (!apply_explicit_targs(e, fn->tparams, fn->ntparams, fn->name, targs, bound)) return ty_err;
            if (cur_expect && fn->ret && !type_has_param(cur_expect, fn->tparams, fn->ntparams))
                unify_type(fn->ret, cur_expect, fn, targs, bound, e->loc);
            for (int i = 0; i < total; i++) {
                argtys[i] = (i == 0 && recv) ? args[0]->ty : tc_expr(args[i], NULL);
                unify_type(fn->params[i].ty, argtys[i], fn, targs, bound, args[i]->loc);
            }
            int missing = 0;
            for (int i = 0; i < fn->ntparams; i++) {
                if (!bound[i]) {
                    missing = 1;
                    Diag *d = derr("0101", "type", e->loc, "cannot infer type parameter `%s` for function `%s`", fn->tparams[i], fn->name);
                    dlabel(d, "type cannot be inferred from the arguments");
                    dhelp(d, "pass an argument whose type determines `%s`", fn->tparams[i]);
                }
            }
            if (missing) return ty_err;
            FnDecl *inst = instantiate_fn(fn, targs, fn->ntparams, e->loc);
            if (inst == fn) return ty_err;
            e->fn = inst;
            if (fn0) vpush(fn0->calls, inst);
            for (int i = 0; i < total; i++) if (!assignable(inst->params[i].ty, argtys[i])) mismatch(args[i], inst->params[i].ty, argtys[i]);
            return call_ret_type(inst, args, total);
        }
        e->fn = fn;
        if (fn0) vpush(fn0->calls, fn);
        if (total != fn->np) {
            Diag *d = derr("0103", "type", e->loc, "function `%s` takes %d argument%s but %d %s supplied", fn->name, fn->np, fn->np == 1 ? "" : "s", total, total == 1 ? "was" : "were");
            dlabel(d, "wrong number of arguments");
            dnote(d, fn->loc, "function `%s` defined here", fn->name);
            for (int i = off; i < total; i++) tc_expr(args[i], NULL);
        } else {
            for (int i = 0; i < total; i++) {
                Type *pt = fn->params[i].ty;
                Type *t = (i == 0 && recv) ? args[0]->ty : tc_expr(args[i], pt);
                if (!assignable(pt, t)) mismatch(args[i], pt, t);
            }
        }
        return call_ret_type(fn, args, total);
    }
    if (e->nctargs) {
        apply_explicit_targs(e, NULL, 0, name ? name : "this call", NULL, NULL);
        return ty_err;
    }
    e->builtin = bi;
    return tc_builtin(e, bi, args, total, recv ? 1 : 0);
}

static Type *tc_expr_inner(Expr *e, Type *expect) {
    switch (e->kind) {
    case E_INT:
        if (e->bigflag) {
            Diag *d = derr("0402", "overflow", e->loc, "integer literal is too large for `int`");
            dlabel(d, "9223372036854775808 does not fit; the largest `int` is 9223372036854775807");
        }
        e->cv = CV_INT; e->cint = e->iv;
        return ty_int;
    case E_FLOAT: e->cv = CV_FLOAT; e->cfloat = e->fv; return ty_float;
    case E_BOOL: e->cv = CV_BOOL; e->cint = e->iv; return ty_bool;
    case E_STR: return ty_refstr;
    case E_IDENT: {
        Var *v = lookup_var(e->name);
        if (v) { e->var = v; use_var(v, e->loc); if (v->cv) { e->cv = v->cv; e->cint = v->cint; } return v->ty; }
        ConstDecl *c = find_const(mkkey(mod0, e->name));
        if (c) {
            tc_const(c);
            e->cv = c->cv; e->cint = c->ci; e->cfloat = c->cf;
            return c->ty;
        }
        Diag *d;
        if (find_fn(mkkey(mod0, e->name)) || builtin_id(e->name)) {
            d = derr("0102", "type", e->loc, "`%s` is a function, not a value", e->name);
            dlabel(d, "functions must be called");
            dhelp(d, "call it like `%s(...)`", e->name);
        } else {
            d = derr("0102", "type", e->loc, "cannot find value `%s` in this scope", e->name);
            dlabel(d, "not found");
            dhelp(d, "declare it first with `let %s = ...`", e->name);
            suggest_name(d, e->name, SUG_VALUE, NULL);
        }
        return ty_err;
    }
    case E_BIN: return tc_binary(e);
    case E_NEG: {
        Type *t = tc_expr(e->a, NULL);
        if (t->kind == TY_ERR) return t;
        if (t->kind != TY_INT && t->kind != TY_FLOAT) {
            Diag *d = derr("0101", "type", e->loc, "cannot negate a value of type `%s`", type_str(t));
            dlabel(d, "only int and float can be negated");
            return ty_err;
        }
        if (e->a->cv == CV_INT) {
            if (e->a->cint == INT64_MIN) {
                Diag *d = derr("0402", "overflow", e->loc, "integer overflow in constant expression `%s`", src_text(e->loc));
                dlabel(d, "negating the smallest `int` overflows");
            } else { e->cv = CV_INT; e->cint = -e->a->cint; }
        } else if (e->a->cv == CV_FLOAT) { e->cv = CV_FLOAT; e->cfloat = -e->a->cfloat; }
        return t;
    }
    case E_NOT: {
        Type *t = tc_expr(e->a, ty_bool);
        if (!teq(t, ty_bool)) { mismatch(e->a, ty_bool, t); return ty_bool; }
        if (e->a->cv == CV_BOOL) { e->cv = CV_BOOL; e->cint = !e->a->cint; }
        return ty_bool;
    }
    case E_DEREF: {
        Type *t = tc_expr(e->a, NULL);
        if (t->kind == TY_ERR) return t;
        if (t->kind != TY_REF) {
            Diag *d = derr("0101", "type", e->loc, "cannot dereference a value of type `%s`", type_str(t));
            dlabel(d, "only references (`&T`, `&mut T`) can be dereferenced");
            return ty_err;
        }
        return t->elem;
    }
    case E_ADDR: {
        Type *it = tc_expr(e->a, NULL);
        if (it->kind == TY_ERR) return ty_err;
        if (!is_place(e->a)) {
            Diag *d = derr("0301", "borrow", e->loc, "cannot borrow a temporary value");
            dlabel(d, "this value would be dropped immediately, leaving a dangling reference");
            dhelp(d, "store it in a variable first: `let tmp = ...` then borrow `&tmp`");
            return ty_err;
        }
        if (it->kind == TY_REF) {
            if (e->mut && !it->mut) {
                Diag *d = derr("0204", "ownership", e->loc, "cannot borrow data behind a `&` reference as mutable");
                dlabel(d, "`%s` is a shared reference", src_text(e->a->loc));
                dhelp(d, "take the parameter as `&mut` instead");
            }
            Type *r = ty_ref(it->elem, e->mut && it->mut);
            r->ltime = it->ltime;
            return r;
        }
        if (e->mut && !place_mut(e->a)) report_not_mut(e->a, e->loc, 1);
        {
            Type *r = ty_ref(it, e->mut);
            r->ltime = place_ltime(e->a);
            return r;
        }
    }
    case E_CALL: return tc_call(e);
    case E_FIELD: {
        if (e->a->kind == E_IDENT && !lookup_var(e->a->name) && is_module(e->a->name)) {
            ConstDecl *c = find_const(mkkey(e->a->name, e->name));
            if (c) {
                tc_const(c);
                e->cv = c->cv; e->cint = c->ci; e->cfloat = c->cf;
                return c->ty;
            }
            Diag *d = derr("0102", "type", e->loc, "cannot find `%s` in module `%s`", e->name, e->a->name);
            dlabel(d, "not found in module");
            suggest_name(d, e->name, SUG_CONST, e->a->name);
            return ty_err;
        }
        Type *bt = tc_expr(e->a, NULL);
        Type *st = strip_ref(bt);
        if (st->kind == TY_ERR) return ty_err;
        if (st->kind != TY_STRUCT) {
            Diag *d = derr("0101", "type", e->loc, "no field `%s` on type `%s`", e->name, type_str(bt));
            dlabel(d, "only structs have fields");
            return ty_err;
        }
        for (int i = 0; i < st->sd->nf; i++)
            if (!strcmp(st->sd->fnames[i], e->name)) { e->fidx = i; return st->sd->ftypes[i]; }
        Diag *d = derr("0101", "type", e->loc, "no field `%s` on struct `%s`", e->name, st->sd->name);
        dlabel(d, "unknown field");
        int best = 99, ties = 0; const char *pick = NULL;
        for (int i = 0; i < st->sd->nf; i++) {
            int dist = name_distance(e->name, st->sd->fnames[i]);
            if (dist < best) { best = dist; pick = st->sd->fnames[i]; ties = 1; }
            else if (dist == best) ties++;
        }
        if (pick && strlen(e->name) >= 3 && best <= 1 && ties == 1)
            dhelp(d, "did you mean `%s`?", pick);
        else {
            char *fl = xstrdup("");
            for (int i = 0; i < st->sd->nf; i++) fl = xfmt("%s%s`%s`", fl, i ? ", " : "", st->sd->fnames[i]);
            dhelp(d, "available fields: %s", fl);
        }
        return ty_err;
    }
    case E_INDEX: {
        Type *bt = tc_expr(e->a, NULL);
        Type *it = tc_expr(e->b, ty_int);
        Type *st = strip_ref(bt);
        if (it->kind != TY_INT && it->kind != TY_ERR) mismatch(e->b, ty_int, it);
        if (st->kind == TY_ERR) return ty_err;
        if (st->kind != TY_ARRAY && st->kind != TY_LIST) {
            Diag *d = derr("0101", "type", e->loc, "cannot index into a value of type `%s`", type_str(bt));
            dlabel(d, "only arrays and lists can be indexed");
            if (st->kind == TY_STR) dhelp(d, "use `char_at(&s, i)` to read a byte of a string");
            return ty_err;
        }
        Expr *ix = e->b;
        if (ix->cv == CV_INT) {
            if (ix->cint < 0 || (st->kind == TY_ARRAY && ix->cint >= st->n)) {
                Diag *d = derr("0401", "bounds", ix->loc, "index out of bounds: the index is %lld", (long long)ix->cint);
                if (st->kind == TY_ARRAY) {
                    dlabel(d, "valid indexes are 0..%lld (the array has %lld element%s)", (long long)st->n - 1, (long long)st->n, st->n == 1 ? "" : "s");
                    dhelp(d, "use an index below %lld, or check the length first", (long long)st->n);
                } else dlabel(d, "list indexes cannot be negative");
            } else if (st->kind == TY_ARRAY) e->safe = 1;
        } else if (ix->kind == E_IDENT && ix->var) {
            Var *iv = ix->var;
            if (st->kind == TY_ARRAY && iv->has_range && iv->rlo >= 0 && iv->rhi <= st->n) e->safe = 1;
            else if (iv->lenof && e->a->kind == E_IDENT && e->a->var == iv->lenof) e->safe = 1;
        }
        return st->elem;
    }
    case E_ARRAY: {
        Type *want = expect && expect->kind == TY_ARRAY ? expect->elem : NULL;
        Type *et = NULL;
        for (int i = 0; i < e->nargs; i++) {
            Type *t = tc_expr(e->args[i], et ? et : want);
            if (!et) { et = t; if (t->kind == TY_REF) {
                    Diag *d = derr("0101", "type", e->args[i]->loc, "references cannot be stored inside arrays");
                    dlabel(d, "reference element"); et = ty_err; } }
            else if (!teq(et, t)) mismatch(e->args[i], et, t);
        }
        Type *at = mkty(TY_ARRAY, et ? et : ty_err);
        at->n = e->nargs;
        check_array_size(at, e->loc);
        return at;
    }
    case E_REPEAT: {
        Type *want = expect && expect->kind == TY_ARRAY ? expect->elem : NULL;
        Type *et = tc_expr(e->a, want);
        Type *ct = tc_expr(e->b, ty_int);
        if (ct->kind != TY_INT && ct->kind != TY_ERR) mismatch(e->b, ty_int, ct);
        if (e->b->cv != CV_INT) {
            if (ct->kind == TY_INT) {
                Diag *d = derr("0101", "type", e->b->loc, "array length must be a compile-time constant");
                dlabel(d, "not a constant");
                dhelp(d, "use a `const` or an integer literal, or use a growable `list[T]`");
            }
            return ty_err;
        }
        if (et->kind != TY_ERR && !is_copy(et)) {
            Diag *d = derr("0101", "type", e->a->loc, "`[x; N]` needs a `Copy` element, but `%s` owns heap data", type_str(et));
            dlabel(d, "cannot be duplicated implicitly");
            dhelp(d, "build a `list[T]` with a loop and `push(&mut v, clone(&x))`");
            return ty_err;
        }
        Type *at = mkty(TY_ARRAY, et);
        at->n = e->b->cint;
        check_array_size(at, e->loc);
        return at;
    }
    case E_LISTNEW: return rt(e->tref, 0);
    case E_CHANNEW: return rt(e->tref, 0);
    }
    return ty_err;
}

static Type *tc_expr(Expr *e, Type *expect) {
    Type *saved = cur_expect;
    cur_expect = expect;
    Type *t = tc_expr_inner(e, expect);
    cur_expect = saved;
    e->ty = t;
    return t;
}

static void tc_const(ConstDecl *c) {
    if (c->done) return;
    if (c->busy) {
        Diag *d = derr("0101", "type", c->loc, "constant `%s` depends on itself", c->name);
        dlabel(d, "cyclic definition");
        c->ty = ty_err;
        c->done = 1;
        return;
    }
    static int cdepth;
    if (cdepth >= 1000) {
        Diag *d = derr("0001", "syntax", c->loc, "constants depend on each other too deeply (limit 1000)");
        dlabel(d, "too deep");
        dhelp(d, "declare constants before the ones that use them");
        c->ty = ty_err; c->done = 1;
        return;
    }
    cdepth++;
    c->busy = 1;
    const char *sm = mod0; FnDecl *sf = fn0;
    mod0 = c->mod; fn0 = NULL;
    Type *ann = c->ty ? rt(c->ty, 0) : NULL;
    Type *t = tc_expr(c->init, ann);
    if (t->kind != TY_ERR) {
        if (c->init->cv == CV_NONE) {
            Diag *d = derr("0101", "type", c->init->loc, "constant `%s` must be initialised with a compile-time constant", c->name);
            dlabel(d, "not a constant expression");
            c->ty = ty_err;
        } else {
            if (ann && !teq(ann, t)) mismatch(c->init, ann, t);
            c->ty = ann ? ann : t;
            c->cv = c->init->cv; c->ci = c->init->cint; c->cf = c->init->cfloat;
        }
    } else c->ty = ty_err;
    c->done = 1; c->busy = 0; cdepth--;
    mod0 = sm; fn0 = sf;
}

static void tc_block(Block *b);

static int is_lt_param(const char *lt) {
    if (!lt || !fn0) return 0;
    return find_ltparam_in(fn0->ltparams, fn0->nltparams, lt) >= 0;
}
static void check_return_lifetime(Expr *e, Type *got, Type *want) {
    if (!e || !got || !want) return;
    if (want->kind != TY_REF || got->kind != TY_REF) return;
    if (!is_lt_param(want->ltime) || !is_lt_param(got->ltime)) return;
    if (!strcmp(want->ltime, got->ltime)) return;
    Diag *d = derr("0205", "ownership", e->loc, "lifetime mismatch: returning a reference valid for `'%s` where the signature promises `'%s`", got->ltime, want->ltime);
    dlabel(d, "the returned reference does not live as long as declared");
    dnote(d, fn0->loc, "`%s` declares `%s` as its return type", fn0->name, type_str(want));
    dhelp(d, "return the value bound to `'%s`, or change the return type to `&'%s %s`", want->ltime, got->ltime, type_str(got->elem));
}

static Type *tc_lhs(Expr *l, int plain) {
    if (plain && l->kind == E_IDENT) {
        Var *v = lookup_var(l->name);
        if (v) { l->var = v; l->ty = v->ty; return v->ty; }
    }
    return tc_expr(l, NULL);
}

static void tc_stmt(Stmt *s) {
    switch (s->kind) {
    case S_LET: {
        Type *ann = s->ty ? rt(s->ty, 1) : NULL;
        Type *t = ann;
        if (s->e) {
            Type *it = tc_expr(s->e, ann);
            if (it->kind == TY_UNIT) {
                Diag *d = derr("0101", "type", s->e->loc, "this expression produces no value");
                dlabel(d, "function returns nothing");
                it = ty_err;
            }
            if (ann) { if (!assignable(ann, it)) mismatch(s->e, ann, it); }
            else t = it;
        }
        if (!t) t = ty_err;
        Var *v = new_var(s->name, t, s->mut, s->loc);
        v->noinit = s->e == NULL;
        if (!s->mut && s->e && ((t->kind == TY_INT && s->e->cv == CV_INT) || (t->kind == TY_BOOL && s->e->cv == CV_BOOL))) {
            v->cv = s->e->cv; v->cint = s->e->cint;
        }
        if (!s->mut && s->e) {
            if (s->e->kind == E_STR) v->cstr = s->e->s;
            else if (s->e->kind == E_IDENT && s->e->var) v->cstr = s->e->var->cstr;
        }
        s->var = v;
        break;
    }
    case S_ASSIGN: {
        Type *rt_ = tc_expr(s->e, NULL);
        Type *lt = tc_lhs(s->lhs, s->op == 0);
        if (lt->kind == TY_ERR) break;
        if (!is_place(s->lhs)) {
            Diag *d = derr("0101", "type", s->lhs->loc, "cannot assign to this expression");
            dlabel(d, "not a variable, field, element or dereference");
            break;
        }
        if (!place_mut(s->lhs)) report_not_mut(s->lhs, s->lhs->loc, 0);
        if (s->op == 0) {
            if (!assignable(lt, rt_)) mismatch(s->e, lt, rt_);
        } else {
            int ok = (lt->kind == TY_INT || lt->kind == TY_FLOAT) && teq(lt, rt_) && !(lt->kind == TY_FLOAT && s->op == P_PCTEQ);
            if (lt->kind == TY_STR && s->op == P_PLUSEQ && is_strlike(rt_)) ok = 1;
            if (!ok && rt_->kind != TY_ERR) {
                Diag *d = derr("0101", "type", s->loc, "cannot apply compound assignment to `%s` with `%s`", type_str(lt), type_str(rt_));
                dlabel(d, "mismatched operand types");
                if (lt->kind == TY_INT && rt_->kind == TY_FLOAT) dhelp(d, "convert with `to_int(...)`");
            }
            if (s->op == P_SLASHEQ || s->op == P_PCTEQ) {
                if (s->e->cv == CV_INT && s->e->cint == 0 && lt->kind == TY_INT) {
                    Diag *d = derr("0403", "overflow", s->e->loc, "division by zero");
                    dlabel(d, "the divisor is the constant 0");
                }
            }
        }
        break;
    }
    case S_EXPR: {
        Type *t = tc_expr(s->e, NULL);
        if (s->e->kind != E_CALL && t->kind != TY_ERR) {
            Diag *d = derr("0101", "type", s->e->loc, "expression statement has no effect");
            dlabel(d, "only function calls can be used as statements");
        }
        break;
    }
    case S_IF: {
        Type *t = tc_expr(s->e, ty_bool);
        if (!teq(t, ty_bool)) mismatch(s->e, ty_bool, t);
        tc_block(s->body);
        if (s->els) tc_block(s->els);
        break;
    }
    case S_WHILE: {
        lend[nloop++] = s->body->eoff;
        Type *t = tc_expr(s->e, ty_bool);
        if (!teq(t, ty_bool)) mismatch(s->e, ty_bool, t);
        tc_block(s->body);
        nloop--;
        break;
    }
    case S_FOR: {
        int mark = syms.n;
        if (s->e2) {
            Type *ta = tc_expr(s->e, ty_int), *tb = tc_expr(s->e2, ty_int);
            if (ta->kind != TY_INT && ta->kind != TY_ERR) mismatch(s->e, ty_int, ta);
            if (tb->kind != TY_INT && tb->kind != TY_ERR) mismatch(s->e2, ty_int, tb);
            lend[nloop++] = s->body->eoff;
            Var *v = new_var(s->name, ty_int, 0, s->loc);
            s->var = v;
            if (s->e->cv == CV_INT && s->e2->cv == CV_INT) {
                v->has_range = 1; v->rlo = s->e->cint; v->rhi = s->e2->cint;
            } else if (s->e->cv == CV_INT && s->e->cint >= 0 && s->e2->kind == E_CALL && s->e2->builtin == B_LEN && s->e2->nargs == 1) {
                Expr *a0 = s->e2->args[0];
                if (a0->kind == E_ADDR) a0 = a0->a;
                if (a0->kind == E_IDENT && a0->var && !sx_block(s->body, a0->var->name)) v->lenof = a0->var;
            }
        } else {
            Type *ct = tc_expr(s->e, NULL);
            Type *st = strip_ref(ct);
            Type *et = ty_err;
            if (st->kind == TY_ARRAY || st->kind == TY_LIST) {
                et = st->elem;
                if (!is_copy(et)) {
                    Diag *d = derr("0203", "ownership", s->e->loc, "cannot iterate by value over `%s`: its elements own heap data", type_str(ct));
                    dlabel(d, "elements would have to be moved or copied out");
                    dhelp(d, "loop over indexes instead: `for i in 0..len(&v):` and borrow `&v[i]`");
                    et = ty_err;
                }
                if (!is_place(s->e) && ct->kind != TY_REF) {
                    Diag *d = derr("0101", "type", s->e->loc, "can only iterate over a variable or a borrowed collection");
                    dlabel(d, "temporary collection");
                    dhelp(d, "store it in a variable first");
                }
            } else if (st->kind != TY_ERR) {
                Diag *d = derr("0101", "type", s->e->loc, "cannot iterate over a value of type `%s`", type_str(ct));
                dlabel(d, "not an array, list or range");
                dhelp(d, "use `for i in 0..n:` for a counting loop");
            }
            lend[nloop++] = s->body->eoff;
            s->var = new_var(s->name, et, 0, s->loc);
        }
        tc_block(s->body);
        nloop--;
        syms.n = mark;
        break;
    }
    case S_RETURN: {
        Type *want = fn0->ret ? fn0->ret : ty_unit;
        if (s->e) {
            Type *t = tc_expr(s->e, want);
            check_return_lifetime(s->e, t, want);
            if (want->kind == TY_UNIT) {
                Diag *d = derr("0101", "type", s->e->loc, "function `%s` returns nothing, but a value is returned", fn0->name);
                dlabel(d, "unexpected return value");
                dhelp(d, "add a return type: `fn %s(...) -> %s:`", fn0->name, type_str(t));
            } else if (!assignable(want, t)) mismatch(s->e, want, t);
        } else if (want->kind != TY_UNIT && want->kind != TY_ERR) {
            Diag *d = derr("0101", "type", s->loc, "`return` needs a value of type `%s`", type_str(want));
            dlabel(d, "missing return value");
        }
        break;
    }
    case S_BREAK: case S_CONTINUE:
        if (nloop == 0) {
            Diag *d = derr("0101", "type", s->loc, "`%s` outside of a loop", s->kind == S_BREAK ? "break" : "continue");
            dlabel(d, "not inside `while` or `for`");
        }
        break;
    default: break;
    }
}

static void tc_block(Block *b) {
    int mark = syms.n;
    for (int i = 0; i < b->n; i++) tc_stmt(b->s[i]);
    syms.n = mark;
}

static FnDecl *impl_method(ImplDecl *im, const char *name) {
    for (int i = 0; i < im->nfns; i++) if (!strcmp(im->fns[i]->name, name)) return im->fns[i];
    return NULL;
}
static int trait_has_method(TraitDecl *tr, const char *name) {
    for (int i = 0; i < tr->nmeth; i++) if (!strcmp(tr->methods[i].name, name)) return 1;
    return 0;
}
static TraitMethod *trait_method(TraitDecl *tr, const char *name) {
    for (int i = 0; i < tr->nmeth; i++) if (!strcmp(tr->methods[i].name, name)) return &tr->methods[i];
    return NULL;
}
static int same_self(const char *a, const char *b) { return !strcmp(canon_key(a), canon_key(b)); }
static ImplDecl *impl_of(const char *trait_key, StructDecl *sd) {
    for (int i = 0; i < P.impls.n; i++) {
        ImplDecl *im = P.impls.a[i];
        if (im->sd == sd && same_self(im->trait_key, trait_key)) return im;
    }
    return NULL;
}
static ImplDecl *impl_for_type(const char *trait_key, Type *t) {
    Type *st = strip_ref(t);
    if (!st || st->kind != TY_STRUCT) return NULL;
    return impl_of(trait_key, st->sd);
}
static FnDecl *impl_method_for(const char *name, StructDecl *sd, ImplDecl **which) {
    FnDecl *found = NULL;
    for (int i = 0; i < P.impls.n; i++) {
        ImplDecl *im = P.impls.a[i];
        if (im->sd != sd) continue;
        FnDecl *f = impl_method(im, name);
        if (!f) continue;
        if (found) { if (which) *which = im; return NULL; }
        found = f;
        if (which) *which = im;
    }
    return found;
}
static Type *self_type_of(ImplDecl *im) {
    Type *t = xalloc(sizeof(Type));
    memset(t, 0, sizeof *t);
    t->kind = TY_STRUCT;
    t->sd = im->sd;
    return t;
}

static char *bound_next(const char *key, int *pos) {
    if (!key || *pos < 0) return NULL;
    const char *p = key + *pos;
    if (!*p) return NULL;
    const char *plus = strchr(p, '+');
    size_t n = plus ? (size_t)(plus - p) : strlen(p);
    char *one = xalloc(n + 1);
    memcpy(one, p, n);
    one[n] = 0;
    if (plus) *pos += (int)n + 1;
    else *pos = -1;
    return one;
}

static void check_bound_names(void) {
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *f = P.fns.a[i];
        for (int k = 0; k < f->ntbounds; k++) {
            int pos = 0;
            char *one;
            while ((one = bound_next(f->tbounds[k], &pos))) {
                if (find_trait(one)) continue;
                Diag *d = derr("0104", "trait", f->loc, "cannot find trait `%s`", one);
                dlabel(d, "unknown trait in a bound");
                dhelp(d, "declare it with `trait %s:`", one);
            }
        }
    }
    for (int i = 0; i < P.structs.n; i++) {
        StructDecl *s = P.structs.a[i];
        for (int k = 0; k < s->ntbounds; k++) {
            int pos = 0;
            char *one;
            while ((one = bound_next(s->tbounds[k], &pos))) {
                if (find_trait(one)) continue;
                Diag *d = derr("0104", "trait", s->loc, "cannot find trait `%s`", one);
                dlabel(d, "unknown trait in a bound");
                dhelp(d, "declare it with `trait %s:`", one);
            }
        }
    }
}

static void check_bound_satisfied(const char *key, Type *t, const char *owner, Loc at, Loc bound_at, int argno) {
    if (!key || !t || t->kind == TY_ERR) return;
    int pos = 0;
    char *one;
    while ((one = bound_next(key, &pos))) {
        if (impl_for_type(one, t)) continue;
        TraitDecl *tr = find_trait(one);
        const char *tn = tr ? tr->name : one;
        Type *st = strip_ref(t);
        Diag *d = derr("0104", "trait", at, "`%s` does not implement `%s`, which `%s` requires", st ? type_str(st) : type_str(t), tn, owner);
        dlabel(d, "type argument %d of `%s` is bound to `%s`", argno, owner, tn);
        if (bound_at.line) dnote(d, bound_at, "bound declared here");
        dhelp(d, "write `impl %s for %s:` with the methods the trait declares", tn, st ? type_str(st) : "the type");
        return;
    }
}

static void check_traits(void) {
    check_bound_names();
    for (int i = 0; i < P.traits.n; i++) {
        TraitDecl *tr = P.traits.a[i];
        TraitDecl *first = find_trait(tr->key);
        if (first && first != tr) {
            Diag *d = derr("0104", "trait", tr->loc, "trait `%s` is declared more than once", tr->name);
            dlabel(d, "duplicate declaration");
            dnote(d, first->loc, "first declared here");
        }
        if (tr->nmeth == 0) continue;
        for (int m = 0; m < tr->nmeth; m++) {
            TraitMethod *tm = &tr->methods[m];
            if (tm->np == 0) {
                Diag *d = derr("0104", "trait", tm->loc, "method `%s` of `%s` needs a receiver", tm->name, tr->name);
                dlabel(d, "no parameters");
                dhelp(d, "start with `self: &Self`, so a call like `value.%s()` knows what to borrow", tm->name);
            } else if (!(tm->params[0].ty->kind == TY_REF && tm->params[0].ty->elem->kind == TY_NAMED
                         && !strcmp(tm->params[0].ty->elem->name, "Self"))) {
                Diag *d = derr("0104", "trait", tm->loc, "the first parameter of `%s` must be `&Self` or `&mut Self`", tm->name);
                dlabel(d, "wrong receiver type");
                dhelp(d, "write `fn %s(self: &Self)` or `fn %s(self: &mut Self)`", tm->name, tm->name);
            }
            for (int k = 0; k < m; k++) {
                if (!strcmp(tr->methods[k].name, tm->name)) {
                    Diag *d = derr("0104", "trait", tm->loc, "trait `%s` declares `%s` twice", tr->name, tm->name);
                    dlabel(d, "duplicate method");
                    dnote(d, tr->methods[k].loc, "first declared here");
                }
            }
        }
    }
    for (int i = 0; i < P.impls.n; i++) {
        ImplDecl *im = P.impls.a[i];
        TraitDecl *tr = find_trait(im->trait_key);
        if (!tr) {
            Diag *d = derr("0104", "trait", im->loc, "cannot find trait `%s`", im->trait_name);
            dlabel(d, "unknown trait");
            dhelp(d, "declare it with `trait %s:` before implementing it", im->trait_name);
            suggest_name(d, im->trait_name, SUG_TYPE, NULL);
            continue;
        }
        Type *tg = im->target;
        if (!tg) continue;
        if (tg->kind != TY_NAMED) {
            Diag *d = derr("0104", "trait", im->loc, "`impl %s for ...` needs a struct type", tr->name);
            dlabel(d, "this is not a struct");
            dhelp(d, "implement the trait for a struct you declare, for example `impl %s for Point:`", tr->name);
            continue;
        }
        StructDecl *sd = find_struct(tg->name);
        if (!sd) {
            Diag *d = derr("0102", "type", tg->loc, "cannot find type `%s` in this scope", tg->name);
            dlabel(d, "unknown type");
            suggest_name(d, tg->name, SUG_TYPE, NULL);
            continue;
        }
        if (sd->close) {
            Diag *d = derr("0104", "trait", im->loc, "`%s` comes from C, so `impl %s for %s` is not allowed", sd->name, tr->name, sd->name);
            dlabel(d, "extern handle type");
            continue;
        }
        if (sd->ntparams > 0) {
            Diag *d = derr("0104", "trait", im->loc, "`%s` is generic, and a trait cannot be implemented for it yet", sd->name);
            dlabel(d, "generic struct");
            dhelp(d, "implement the trait for a concrete struct, or wrap the generic one in one");
            continue;
        }
        if (impl_of(tr->key, sd)) {
            Diag *d = derr("0104", "trait", im->loc, "`%s` already implements `%s`", sd->name, tr->name);
            dlabel(d, "second implementation");
            dnote(d, impl_of(tr->key, sd)->loc, "first implemented here");
            continue;
        }
        im->sd = sd;
        Type *self_ty = self_type_of(im);
        Type *saved_self = cur_self;
        cur_self = self_ty;
        for (int k = 0; k < im->nfns; k++) {
            for (int j = 0; j < k; j++) {
                if (strcmp(im->fns[j]->name, im->fns[k]->name)) continue;
                Diag *d = derr("0104", "trait", im->fns[k]->loc, "`impl %s for %s` defines `%s` twice", tr->name, sd->name, im->fns[k]->name);
                dlabel(d, "duplicate method");
                dnote(d, im->fns[j]->loc, "first defined here");
                break;
            }
        }
        for (int k = 0; k < im->nfns; k++) {
            FnDecl *f = im->fns[k];
            TraitMethod *tm = trait_method(tr, f->name);
            if (!tm) {
                Diag *d = derr("0104", "trait", f->loc, "`%s` has no method `%s`", tr->name, f->name);
                dlabel(d, "not declared by the trait");
                dhelp(d, "remove it, or declare it in `trait %s:`", tr->name);
                continue;
            }
            if (f->np != tm->np) {
                Diag *d = derr("0104", "trait", f->loc, "`%s` declares `%s` with %d parameter%s, but this impl has %d", tr->name, f->name, tm->np, tm->np == 1 ? "" : "s", f->np);
                dlabel(d, "different parameter count");
                dnote(d, tm->loc, "declared here");
                continue;
            }
            int bad = 0;
            for (int p = 0; p < f->np && !bad; p++) {
                Type *want = clone_type(tm->params[p].ty), *have = clone_type(f->params[p].ty);
                rt(want, 1); rt(have, 1);
                if (want->kind == TY_ERR || have->kind == TY_ERR) continue;
                if (!teq(want, have)) {
                    Diag *d = derr("0104", "trait", f->params[p].loc, "parameter `%s` has type `%s`, but `%s` declares `%s`", f->params[p].name, type_str(have), tr->name, type_str(want));
                    dlabel(d, "different parameter type");
                    dnote(d, tm->loc, "declared here");
                    bad = 1;
                }
            }
            if (bad) continue;
            Type *wret = tm->ret ? clone_type(tm->ret) : NULL, *hret = f->ret ? clone_type(f->ret) : NULL;
            if (wret) rt(wret, 1);
            if (hret) rt(hret, 1);
            if ((wret ? wret->kind : TY_UNIT) != (hret ? hret->kind : TY_UNIT) || (wret && hret && !teq(wret, hret))) {
                Diag *d = derr("0104", "trait", f->loc, "`%s` returns `%s`, but `%s` declares `%s`", f->name, hret ? type_str(hret) : "()", tr->name, wret ? type_str(wret) : "()");
                dlabel(d, "different return type");
                dnote(d, tm->loc, "declared here");
            }
        }
        for (int m = 0; m < tr->nmeth; m++) {
            if (impl_method(im, tr->methods[m].name)) continue;
            Diag *d = derr("0104", "trait", im->loc, "`impl %s for %s` does not provide `%s`", tr->name, sd->name, tr->methods[m].name);
            dlabel(d, "missing method");
            dnote(d, tr->methods[m].loc, "declared here");
            dhelp(d, "add `fn %s(...)` to the impl block", tr->methods[m].name);
        }
        cur_self = saved_self;
    }
}

static void check_fn(FnDecl *f) {
    if (f->ntparams > 0) return;
    fn0 = f; mod0 = f->mod;
    cur_self = f->in_impl && f->in_impl->sd ? self_type_of(f->in_impl) : NULL;
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = f->ltparams; cur_nltparams = f->nltparams;
    if (!f->origin) process_lifetimes(f);
    syms.n = 0; nloop = 0;
    int before = diag_count();
    for (int i = 0; i < f->np; i++) {
        Var *v = new_var(f->params[i].name, f->params[i].ty, f->params[i].mut, f->params[i].loc);
        v->is_param = 1;
        f->params[i].var = v;
    }
    if (f->is_extern) {
        /* only what crosses to C unchanged: int, float, c_int, and `&str` as a C string */
        for (int i = 0; i < f->np; i++) {
            Type *t = f->params[i].ty;
            int ok = t->kind == TY_INT || t->kind == TY_FLOAT || t->kind == TY_ERR
                  || (t->kind == TY_REF && !t->mut && t->elem->kind == TY_STR)
                  || (t->kind == TY_STRUCT && t->sd->close)
                  || (t->kind == TY_REF && t->elem->kind == TY_STRUCT && t->elem->sd->close);
            if (f->params[i].mut || !ok) {
                Diag *d = derr("0101", "type", f->params[i].loc, "parameter `%s` of `extern fn %s` cannot be passed to C", f->params[i].name, f->name);
                dlabel(d, f->params[i].mut ? "`mut` has no meaning for C" : "`%s` is not a C type", type_str(t));
                dhelp(d, "use `int`, `float`, `c_int` or `&str`; pass pointers and handles as `int`");
            }
        }
        int strs = 0;
        for (int i = 0; i < f->np; i++) {
            Type *t = f->params[i].ty;
            if (t->kind == TY_REF && t->elem->kind == TY_STR) strs++;
        }
        if (strs > 16) {
            Diag *d = derr("0101", "type", f->loc, "`extern fn %s` takes too many strings", f->name);
            dlabel(d, "the limit is 16 `&str` parameters");
        }
        Type *r = f->ret;
        if (r && r->kind != TY_UNIT && r->kind != TY_INT && r->kind != TY_FLOAT && r->kind != TY_ERR
            && !(r->kind == TY_STRUCT && r->sd->close)) {
            Diag *d = derr("0101", "type", f->loc, "`extern fn %s` cannot return `%s`", f->name, type_str(r));
            dlabel(d, "C can only hand back an int or a float");
            dhelp(d, "return `int`, `float` or `c_int`; a pointer can be returned as `int`");
        }
    } else tc_block(f->body);
    f->errs = diag_count() - before;
    fn0 = NULL;
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = NULL; cur_nltparams = 0;
}

static Type *struct_base(Type *t) {
    while (t && (t->kind == TY_ARRAY || t->kind == TY_LIST)) t = t->elem;
    return t;
}
#define MAX_STRUCT_DEPTH 500
static int sdepth;
static void struct_dfs(StructDecl *s) {
    if (s->state == 2) return;
    s->state = 1;
    for (int i = 0; i < s->nf; i++) {
        Type *b = struct_base(s->ftypes[i]);
        if (b && b->kind == TY_STRUCT) {
            if (b->sd->state == 1) {
                Diag *d = derr("0101", "type", s->flocs[i], "recursive struct `%s` has infinite size", s->name);
                dlabel(d, "field `%s` contains `%s` again", s->fnames[i], type_str(b));
                dhelp(d, "recursive types are not supported; store an index into a list instead");
                s->ftypes[i] = ty_err;
            } else if (sdepth >= MAX_STRUCT_DEPTH) {
                /* cut the chain here, later passes walk it recursively too */
                Diag *d = derr("0001", "syntax", s->flocs[i], "structs contain each other too deeply (limit %d)", MAX_STRUCT_DEPTH);
                dlabel(d, "field `%s` of `%s` is nested too deep", s->fnames[i], s->name);
                dhelp(d, "store some of these structs in a list instead of inside each other");
                s->ftypes[i] = ty_err;
            } else {
                sdepth++;
                struct_dfs(b->sd);
                sdepth--;
            }
        }
    }
    s->state = 2;
}

void check_program(void) {
    init_types();
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *first = find_fn(P.fns.a[i]->key);
        if (first && first != P.fns.a[i]) {
            Diag *d = derr("0102", "type", P.fns.a[i]->loc, "function `%s` is defined more than once", P.fns.a[i]->name);
            dlabel(d, "duplicate definition");
            dnote(d, first->loc, "first defined here");
        }
    }
    for (int i = 0; i < P.consts.n; i++) {
        ConstDecl *first = find_const(P.consts.a[i]->key);
        if (first && first != P.consts.a[i]) {
            Diag *d = derr("0102", "type", P.consts.a[i]->loc, "constant `%s` is defined more than once", P.consts.a[i]->name);
            dlabel(d, "duplicate definition");
            dnote(d, first->loc, "first defined here");
        }
    }
    for (int i = 0; i < P.structs.n; i++) {
        StructDecl *first = find_struct(P.structs.a[i]->key);
        if (first && first != P.structs.a[i]) {
            Diag *d = derr("0102", "type", P.structs.a[i]->loc, "struct `%s` is defined more than once", P.structs.a[i]->name);
            dlabel(d, "duplicate definition");
            dnote(d, first->loc, "first defined here");
        }
    }
    check_traits();
    for (int i = 0; i < P.structs.n; i++) {
        StructDecl *s = P.structs.a[i];
        mod0 = s->mod;
        cur_tparams = s->tparams; cur_ntparams = s->ntparams;
        cur_ltparams = s->ltparams; cur_nltparams = s->nltparams;
        if (s->nf == 0 && !s->close) {
            Diag *d = derr("0101", "type", s->loc, "struct `%s` has no fields", s->name);
            dlabel(d, "a struct needs at least one field");
        }
        for (int k = 0; k < s->nf; k++) {
            rt(s->ftypes[k], 0);
            for (int m = 0; m < k; m++)
                if (!strcmp(s->fnames[k], s->fnames[m])) {
                    Diag *d = derr("0102", "type", s->flocs[k], "field `%s` is declared twice in `%s`", s->fnames[k], s->name);
                    dlabel(d, "duplicate field");
                }
        }
    }
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = NULL; cur_nltparams = 0;
    for (int i = 0; i < P.structs.n; i++) struct_dfs(P.structs.a[i]);
    for (int i = 0; i < P.structs.n; i++) {
        StructDecl *sd = P.structs.a[i];
        Type self = {0};
        self.kind = TY_STRUCT; self.sd = sd;
        int64_t total = type_bytes(&self);
        if (total <= MAX_ARRAY_BYTES) continue;
        int one_field = 0;
        for (int k = 0; k < sd->nf; k++) if (type_bytes(sd->ftypes[k]) > MAX_ARRAY_BYTES) one_field = 1;
        if (one_field) continue;
        Diag *d = derr("0502", "resource", sd->loc, "struct `%s` of %lld bytes is too large for the stack (limit %d bytes)",
                       sd->name, (long long)total, MAX_ARRAY_BYTES);
        dlabel(d, "its fields together would exhaust the stack");
        dhelp(d, "use a growable `list[T]` for large data");
    }
    for (int i = 0; i < P.consts.n; i++) tc_const(P.consts.a[i]);
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *f = P.fns.a[i];
        mod0 = f->mod;
        cur_self = f->in_impl && f->in_impl->sd ? self_type_of(f->in_impl) : NULL;
        cur_tparams = f->tparams; cur_ntparams = f->ntparams;
        cur_ltparams = f->ltparams; cur_nltparams = f->nltparams;
        for (int k = 0; k < f->np; k++) rt(f->params[k].ty, 1);
        if (f->ret) rt(f->ret, 1);
    }
    cur_tparams = NULL; cur_ntparams = 0;
    cur_ltparams = NULL; cur_nltparams = 0;
    cur_self = NULL;
    FnDecl *m = find_fn("main");
    if (!m) {
        Loc l = {0, 1, 1, 1, 0};
        Diag *d = derr("0102", "type", l, "no `main` function found");
        dlabel(d, "the program needs an entry point");
        dhelp(d, "add `fn main():` to the main file");
    } else if (m->np != 0 || (m->ret && m->ret->kind != TY_UNIT)) {
        Diag *d = derr("0101", "type", m->loc, "`main` must take no parameters and return nothing");
        dlabel(d, "wrong signature for `main`");
    } else if (m->is_async) {
        Diag *d = derr("0101", "type", m->loc, "`main` cannot be `async`");
        dlabel(d, "the program already starts on a thread");
        dhelp(d, "call `async` functions from `main` and `await` the tasks there");
    }
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *f = P.fns.a[i];
        if (!f->is_async) continue;
        if (f->in_impl) {
            Diag *d = derr("0101", "type", f->loc, "an `async` function cannot be a trait or impl method");
            dlabel(d, "`%s` implements a trait", f->name);
            dhelp(d, "declare it as a plain `fn` and await its task at the call site");
        }
        for (int k = 0; k < f->np; k++) {
            if (f->params[k].ty->kind != TY_REF) continue;
            Diag *d = derr("0101", "type", f->params[k].loc, "an `async` function cannot take the reference `%s`", f->params[k].name);
            dlabel(d, "the task may outlive the borrow");
            dnote(d, f->loc, "`%s` is declared here", f->name);
            dhelp(d, "pass the value by value, or wait for the task before the value goes out of scope");
        }
    }
    for (int i = 0; i < P.fns.n; i++) check_fn(P.fns.a[i]);
}
