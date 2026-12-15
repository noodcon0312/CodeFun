#include "codefun.h"

typedef int (*EFn)(Expr *);
typedef int (*SFn)(Stmt *);

static Loc hitloc;

static int ew(Expr *e, EFn f) {
    if (!e) return 0;
    if (f(e)) return 1;
    if (ew(e->a, f) || ew(e->b, f)) return 1;
    for (int i = 0; i < e->nargs; i++) if (ew(e->args[i], f)) return 1;
    return 0;
}
static int sw_block(Block *b, EFn fe, SFn fs);
static int prune_dead;
static int sw(Stmt *s, EFn fe, SFn fs) {
    if (fs && fs(s)) return 1;
    if (fe && (ew(s->e, fe) || ew(s->e2, fe) || ew(s->lhs, fe))) return 1;
    if (prune_dead && s->kind == S_IF && s->e && s->e->cv == CV_BOOL) {
        if (s->e->cint) return s->body && sw_block(s->body, fe, fs);
        return s->els && sw_block(s->els, fe, fs);
    }
    if (prune_dead && s->kind == S_WHILE && s->e && s->e->cv == CV_BOOL && !s->e->cint) return 0;
    if (prune_dead && s->kind == S_FOR && s->e && s->e2 && s->e->cv == CV_INT && s->e2->cv == CV_INT
        && s->e2->cint <= s->e->cint) return 0;
    if (s->body && sw_block(s->body, fe, fs)) return 1;
    if (s->els && sw_block(s->els, fe, fs)) return 1;
    return 0;
}
static int sw_block(Block *b, EFn fe, SFn fs) {
    for (int i = 0; i < b->n; i++) if (sw(b->s[i], fe, fs)) return 1;
    return 0;
}

static int p_call(Expr *e) { return e->kind == E_CALL; }

static Var *root_var(Expr *e);
static int loop_off;

static int helper_grows(Expr *e) {
    if (e->kind != E_CALL || !e->fn || !e->fn->grows) return 0;
    for (int k = 0; k < e->nargs && k < e->fn->np; k++) {
        if (!e->fn->grows[k]) continue;
        Var *v = root_var(e->args[k]);
        if (v && v->decloff < loop_off) return 1;
    }
    return 0;
}
static int p_growth_e(Expr *e) {
    if ((e->kind == E_CALL && e->builtin == B_PUSH) || helper_grows(e)) { hitloc = e->loc; return 1; }
    return 0;
}
static int p_growth_s(Stmt *s) {
    if (s->kind == S_ASSIGN && s->lhs->ty && s->lhs->ty->kind == TY_STR) {
        if (s->op == P_PLUSEQ || (s->op == 0 && s->e->kind == E_BIN && s->e->op == P_PLUS)) { hitloc = s->loc; return 1; }
    }
    return 0;
}
static int p_write(Expr *e) {
    if (e->kind == E_CALL && (e->builtin == B_WRITE_FILE || (e->fn && e->fn->writes))) { hitloc = e->loc; return 1; }
    return 0;
}
static int walk_live(Block *b, EFn fe, SFn fs) {
    prune_dead = 1;
    int r = sw_block(b, fe, fs);
    prune_dead = 0;
    return r;
}
static int has_growth(Block *b) { return walk_live(b, p_growth_e, p_growth_s); }
static int has_write(Block *b) { return walk_live(b, p_write, NULL); }

static int blk_exit(Block *b, int nested);
static int st_exit(Stmt *s, int nested) {
    switch (s->kind) {
    case S_RETURN: return 1;
    case S_BREAK: return !nested;
    case S_IF:
        if (s->e->cv == CV_BOOL) {
            if (s->e->cint) return blk_exit(s->body, nested);
            return s->els && blk_exit(s->els, nested);
        }
        return blk_exit(s->body, nested) || (s->els && blk_exit(s->els, nested));
    case S_WHILE: case S_FOR: return blk_exit(s->body, 1);
    default: return 0;
    }
}
static int blk_exit(Block *b, int nested) {
    for (int i = 0; i < b->n; i++) if (st_exit(b->s[i], nested)) return 1;
    return 0;
}

typedef struct { Var *v[32]; int n; } VarSet;
static VarSet cvars;
static int p_collect(Expr *e) {
    if (e->kind == E_IDENT && e->var) {
        for (int i = 0; i < cvars.n; i++) if (cvars.v[i] == e->var) return 0;
        if (cvars.n < 32) cvars.v[cvars.n++] = e->var;
    }
    return 0;
}
static Var *probe_var;
static int p_mods_e(Expr *e) {
    if (e->kind == E_ADDR && e->mut) { Var *r = place_root_var(e->a); if (r == probe_var) return 1; }
    if (e->kind == E_CALL)
        for (int i = 0; i < e->nargs; i++) {
            Expr *a = e->args[i];
            if (a->kind == E_IDENT && a->var == probe_var && a->ty->kind == TY_REF && a->ty->mut) return 1;
        }
    return 0;
}
static int p_mods_s(Stmt *s) {
    if (s->kind == S_ASSIGN) { Var *r = place_root_var(s->lhs); if (r == probe_var) return 1; }
    return 0;
}
static int body_modifies(Block *b, Var *v) {
    probe_var = v;
    return sw_block(b, p_mods_e, p_mods_s);
}

static Var *root_var(Expr *e) {
    while (e && e->kind != E_IDENT) e = e->a;
    return e ? e->var : NULL;
}
static Var *goal;
static int self_append(Stmt *s) {
    Var *v = root_var(s->lhs);
    return s->op == P_PLUSEQ || (s->op == 0 && s->e->kind == E_BIN && s->e->op == P_PLUS && s->lhs->kind == E_IDENT
                                 && s->e->a->kind == E_IDENT && s->e->a->var == v);
}
static int p_shrink_e(Expr *e) {
    if (e->kind != E_CALL || e->builtin == B_PUSH) return 0;
    for (int i = 0; i < e->nargs; i++) {
        Expr *a = e->args[i];
        if (root_var(a) == goal && a->ty && a->ty->kind == TY_REF && a->ty->mut) return 1;
        if ((e->builtin == B_POP || e->builtin == B_CLEAR) && root_var(a) == goal) return 1;
    }
    return 0;
}
static int p_shrink_s(Stmt *s) {
    if (s->kind == S_ASSIGN && root_var(s->lhs) == goal && !self_append(s)) return 1;
    return s->kind == S_LET && s->e && s->e->ty && s->e->ty->kind == TY_REF && s->e->ty->mut && root_var(s->e) == goal;
}
static int p_continue(Stmt *s) { return s->kind == S_CONTINUE; }
static int64_t sat_mul(int64_t a, int64_t b) { int64_t r; return __builtin_mul_overflow(a, b, &r) ? INT64_MAX : r; }
static int kept(Var *v, Stmt *outer) {
    if (!v || v->decloff >= outer->loc.off) return 0;
    goal = v;
    return !sw_block(outer->body, p_shrink_e, p_shrink_s);
}
static int64_t const_trips(Stmt *s) {
    if (s->kind != S_FOR || !s->e2 || s->e->cv != CV_INT || s->e2->cv != CV_INT) return 0;
    if (blk_exit(s->body, 0) || sw_block(s->body, NULL, p_continue)) return 0;
    int64_t n;
    if (s->e2->cint <= s->e->cint) return 0;
    return __builtin_sub_overflow(s->e2->cint, s->e->cint, &n) ? INT64_MAX : n;
}
static int64_t kept_bytes(Block *b, Stmt *outer, Loc *where) {
    int64_t total = 0;
    for (int i = 0; i < b->n; i++) {
        Stmt *s = b->s[i];
        int64_t add = 0;
        if (s->kind == S_EXPR && s->e->kind == E_CALL && s->e->builtin == B_PUSH && kept(root_var(s->e->args[0]), outer)) {
            Type *t = s->e->args[1]->ty;
            add = t && t->kind == TY_BOOL ? 1 : 8;
            *where = s->e->loc;
        } else if (s->kind == S_ASSIGN && s->lhs->ty && s->lhs->ty->kind == TY_STR && self_append(s) && kept(root_var(s->lhs), outer)) {
            Expr *x = s->op == P_PLUSEQ ? s->e : s->e->b;
            if (x->kind == E_STR) { add = (int64_t)strlen(x->s); *where = s->loc; }
        } else if (s->kind == S_FOR) {
            int64_t n = const_trips(s);
            if (n) add = sat_mul(n, kept_bytes(s->body, outer, where));
        }
        if (__builtin_add_overflow(total, add, &total)) total = INT64_MAX;
    }
    return total;
}
static int p_for(Stmt *s) { return s->kind == S_FOR; }

static FnDecl *sum_fn;
static int sum_changed;
static int param_index(Var *v) {
    if (!v || !v->is_param || !v->ty || v->ty->kind != TY_REF || !v->ty->mut) return -1;
    for (int k = 0; k < sum_fn->np; k++) if (sum_fn->params[k].var == v) return k;
    return -1;
}
static void sum_grow(Var *v) {
    int k = param_index(v);
    if (k < 0) return;
    if (!sum_fn->grows) sum_fn->grows = xalloc((size_t)sum_fn->np);
    if (!sum_fn->grows[k]) { sum_fn->grows[k] = 1; sum_changed = 1; }
}
static int sum_e(Expr *e) {
    if (e->kind != E_CALL) return 0;
    if (e->builtin == B_PUSH && e->nargs > 0) sum_grow(root_var(e->args[0]));
    if (e->builtin == B_WRITE_FILE || (e->fn && e->fn->writes)) {
        if (!sum_fn->writes) { sum_fn->writes = 1; sum_changed = 1; }
    }
    if (e->fn && e->fn->grows)
        for (int k = 0; k < e->nargs && k < e->fn->np; k++)
            if (e->fn->grows[k]) sum_grow(root_var(e->args[k]));
    return 0;
}
static int sum_s(Stmt *s) {
    if (s->kind == S_ASSIGN && s->lhs->ty && s->lhs->ty->kind == TY_STR && s->e
        && (s->op == P_PLUSEQ || (s->op == 0 && s->e->kind == E_BIN && s->e->op == P_PLUS)))
        sum_grow(root_var(s->lhs));
    return 0;
}
static void summarize_fns(void) {
    for (int pass = 0; pass < 16; pass++) {
        sum_changed = 0;
        for (int i = 0; i < P.fns.n; i++) {
            sum_fn = P.fns.a[i];
            if (sum_fn->errs || !sum_fn->body) continue;
            walk_live(sum_fn->body, sum_e, sum_s);
        }
        if (!sum_changed) break;
    }
}

static void analyze_loop(Stmt *s) {
    int infinite = 0;
    loop_off = s->loc.off;
    const char *why = "";
    if (s->kind == S_WHILE) {
        if (s->e->cv == CV_BOOL && s->e->cint) {
            if (!blk_exit(s->body, 0)) { infinite = 1; why = "the condition is always `true` and the body has no `break` or `return`"; }
        } else if (s->e->cv == CV_NONE && !ew(s->e, p_call)) {
            cvars.n = 0;
            ew(s->e, p_collect);
            if (cvars.n > 0 && !blk_exit(s->body, 0)) {
                int any = 0;
                for (int i = 0; i < cvars.n && !any; i++) any = body_modifies(s->body, cvars.v[i]);
                if (!any) { infinite = 1; why = "nothing in the loop body changes the variables used by the condition, and the body has no `break` or `return`"; }
            }
        }
        if (infinite) {
            if (has_growth(s->body)) {
                Loc gl = hitloc;
                Diag *d = derr("0502", "resource", s->loc, "unbounded allocation: this loop never ends and grows memory on every iteration");
                dlabel(d, "infinite loop: %s", why);
                dnote(d, gl, "memory is allocated here on each iteration");
                dhelp(d, "bound the loop (e.g. `for i in 0..n:`) or add a `break` condition");
            } else if (has_write(s->body)) {
                Loc wl = hitloc;
                Diag *d = derr("0504", "resource", s->loc, "unbounded file writes: this loop never ends and writes to disk on every iteration");
                dlabel(d, "infinite loop: %s", why);
                dnote(d, wl, "data is written here on each iteration");
                dhelp(d, "bound the number of iterations");
            } else {
                Diag *d = derr("0501", "resource", s->loc, "this loop can never terminate");
                dlabel(d, "%s", why);
                dhelp(d, "make the condition depend on something the loop changes, or add a `break`/`return`");
            }
        }
    } else if (s->kind == S_FOR && s->e2 && s->e->cv == CV_INT && s->e2->cv == CV_INT) {
        int64_t lo = s->e->cint, hi = s->e2->cint, n = 0;
        if (hi > lo) {   /* hi - lo can exceed int64, so subtract unsigned and clamp */
            uint64_t d = (uint64_t)hi - (uint64_t)lo;
            n = d > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)d;
        }
        if (n > 0 && has_growth(s->body)) {
            int64_t limit = lim.memmb * 1024 * 1024 / 8;
            if (n <= limit && const_trips(s) && sw_block(s->body, NULL, p_for)) {
                Loc gl = s->loc;
                int64_t per = kept_bytes(s->body, s, &gl), max = lim.memmb * 1024 * 1024;
                if (per <= max && sat_mul(n, per) > max) {
                    Diag *d = derr("0502", "resource", s->loc, "unbounded allocation: these nested loops grow memory beyond the limit");
                    dlabel(d, "at least %lld bytes would be allocated (memory limit is %lld MB)", (long long)sat_mul(n, per), (long long)lim.memmb);
                    dnote(d, gl, "memory is allocated here on each iteration");
                    dhelp(d, "reduce the iteration counts or process the data in smaller chunks");
                }
            }
            if (n > limit) {
                Loc gl = hitloc;
                Diag *d = derr("0502", "resource", s->loc, "unbounded allocation: this loop runs %lld times and grows memory each time", (long long)n);
                dlabel(d, "at least %lld bytes would be allocated (memory limit is %lld MB)", (long long)sat_mul(n, 8), (long long)lim.memmb);
                dnote(d, gl, "memory is allocated here on each iteration");
                dhelp(d, "reduce the iteration count or process the data in smaller chunks");
            }
        }
        if (n > 100000 && has_write(s->body)) {
            Loc wl = hitloc;
            Diag *d = derr("0504", "resource", s->loc, "unbounded file writes: this loop performs %lld file writes", (long long)n);
            dlabel(d, "too many file operations (limit 100000 statically)");
            dnote(d, wl, "file written here on each iteration");
            dhelp(d, "write once, after building the data, or reduce the loop count");
        }
    }
}

static int p_none_e(Expr *e) { (void)e; return 0; }
static int s_loops(Stmt *s) {
    if (s->kind == S_WHILE || s->kind == S_FOR) analyze_loop(s);
    return 0;
}

static int perm_covers(int kind, const char *path) {
    if (strstr(path, "..")) return 0;
    for (int i = 0; i < P.permits.n; i++) {
        Permit *p = &P.permits.a[i];
        if (p->kind != kind || p->modi != 0) continue;
        size_t n = strlen(p->path);
        if (n == 0 || strncmp(p->path, path, n) != 0) continue;
        /* trailing / covers the whole tree
         * otherwise its a name prefix in that dir only */
        if (p->path[n - 1] == '/' || strchr(path + n, '/') == NULL) return 1;
    }
    return 0;
}
static int p_perm(Expr *e) {
    if (e->kind != E_CALL || (e->builtin != B_READ_FILE && e->builtin != B_WRITE_FILE)) return 0;
    int kind = e->builtin == B_WRITE_FILE ? 1 : 0;
    const char *pname = kind ? "fs_write" : "fs_read";
    int have = 0;
    for (int i = 0; i < P.permits.n; i++) if (P.permits.a[i].kind == kind && P.permits.a[i].modi == 0) have = 1;
    if (!have) {
        Diag *d = derr("0601", "permission", e->loc, "permission denied: `%s` requires the `%s` permission", builtin_name(e->builtin), pname);
        dlabel(d, "file access is denied by default");
        dhelp(d, "declare it at the top of the main file, e.g. `permit %s \"data/\"`", pname);
        return 0;
    }
    Expr *a = e->args[0];
    const char *lit = a->kind == E_STR ? a->s : a->kind == E_IDENT && a->var ? a->var->cstr : NULL;
    if (lit && !perm_covers(kind, lit)) {
        Diag *d = derr("0601", "permission", a->loc, "permission denied: path \"%s\" is outside the permitted `%s` locations", lit, pname);
        dlabel(d, "not covered by any `permit %s` declaration", pname);
        for (int i = 0; i < P.permits.n; i++)
            if (P.permits.a[i].kind == kind) dnote(d, P.permits.a[i].loc, "permitted: \"%s\"", P.permits.a[i].path);
        dhelp(d, "use a path inside a permitted directory (paths with `..` are never allowed)");
    }
    return 0;
}

static FnDecl *rec_target;
static int rec_skipped;
static int e_calls(Expr *e) {
    if (!e) return 0;
    switch (e->kind) {
    case E_CALL:
        if (e->fn == rec_target) return 1;
        for (int i = 0; i < e->nargs; i++) if (e_calls(e->args[i])) return 1;
        return 0;
    case E_BIN:
        if (e->op == K_AND || e->op == K_OR) return e_calls(e->a);
        return e_calls(e->a) || e_calls(e->b);
    case E_ARRAY: for (int i = 0; i < e->nargs; i++) if (e_calls(e->args[i])) return 1; return 0;
    default: return e_calls(e->a) || e_calls(e->b);
    }
}
static int rec_block(Block *b, int *called);
static int rec_stmt(Stmt *s, int *called) {
    switch (s->kind) {
    case S_LET: case S_EXPR:
        if (!*called && e_calls(s->e)) *called = 1;
        return 0;
    case S_ASSIGN:
        if (!*called && (e_calls(s->e) || e_calls(s->lhs))) *called = 1;
        return 0;
    case S_RETURN: {
        int leak = !*called && !(s->e && e_calls(s->e));
        *called = 1;
        return leak;
    }
    case S_IF: {
        if (!*called && e_calls(s->e)) *called = 1;
        if (s->e->cv == CV_BOOL) {
            if (s->e->cint) return rec_block(s->body, called);
            return s->els ? rec_block(s->els, called) : 0;
        }
        int c1 = *called, c2 = *called;
        int leak = rec_block(s->body, &c1);
        if (s->els) leak |= rec_block(s->els, &c2);
        *called = c1 && c2;
        return leak;
    }
    case S_WHILE: case S_FOR: {
        if (!*called && (e_calls(s->e) || e_calls(s->e2))) *called = 1;
        int runs = 0;
        if (s->kind == S_WHILE) {
            if (s->e->cv == CV_BOOL && !s->e->cint) return 0;
            runs = s->e->cv == CV_BOOL;
        } else if (!s->e2) {
            Type *t = strip_ref(s->e->ty);
            runs = t->kind == TY_ARRAY && t->n > 0;
        } else if (s->e->cv == CV_INT && s->e2->cv == CV_INT) {
            if (s->e2->cint <= s->e->cint) return 0;
            runs = 1;
        }
        int outer = rec_skipped, c = *called;
        rec_skipped = 0;
        int leak = rec_block(s->body, &c);
        if (runs && !rec_skipped) *called = c;
        rec_skipped = outer;
        return leak;
    }
    case S_BREAK: case S_CONTINUE:
        if (!*called) rec_skipped = 1;
        *called = 1;
        return 0;
    default: return 0;
    }
}
static int rec_block(Block *b, int *called) {
    int leak = 0;
    for (int i = 0; i < b->n; i++) leak |= rec_stmt(b->s[i], called);
    return leak;
}
static int always_calls(FnDecl *f, FnDecl *t) {
    rec_target = t;
    int called = 0;
    int leak = rec_block(f->body, &called);
    return !leak && called;
}
static Loc fcall;
static FnDecl *find_target;
static int p_findcall(Expr *e) {
    if (e->kind == E_CALL && e->fn == find_target) { fcall = e->loc; return 1; }
    return 0;
}

static void recursion_check(void) {
    int n = P.fns.n;
    if (n == 0) return;
    for (int i = 0; i < n; i++) P.fns.a[i]->idx1 = i + 1;
    int **adj = xalloc(sizeof(int *) * (size_t)n);
    int *nadj = xalloc(sizeof(int) * (size_t)n);
    int *stamp = xalloc(sizeof(int) * (size_t)n);
    int *indeg = xalloc(sizeof(int) * (size_t)n);
    for (int i = 0; i < n; i++) {
        FnDecl *f = P.fns.a[i];
        if (f->errs) continue;
        VEC_OF(int) v = {0};
        for (int c = 0; c < f->calls.n; c++) {
            FnDecl *g = f->calls.a[c];
            int j = g->idx1 - 1;
            if (j < 0 || stamp[j] == i + 1) continue;
            stamp[j] = i + 1;
            if (!g->calls.n) continue;
            if (always_calls(f, g)) { vpush(v, j); indeg[j]++; }
        }
        adj[i] = v.a; nadj[i] = v.n;
    }
    int *rstart = xalloc(sizeof(int) * (size_t)(n + 1));
    for (int i = 0; i < n; i++) rstart[i + 1] = rstart[i] + indeg[i];
    int *radj = xalloc(sizeof(int) * (size_t)(rstart[n] + 1));
    int *rfill = xalloc(sizeof(int) * (size_t)n);
    for (int u = 0; u < n; u++)
        for (int k = 0; k < nadj[u]; k++) { int w = adj[u][k]; radj[rstart[w] + rfill[w]++] = u; }
    int *outdeg = xalloc(sizeof(int) * (size_t)n);
    unsigned char *dead = xalloc((size_t)n), *queued = xalloc((size_t)n);
    int *queue = xalloc(sizeof(int) * (size_t)n);
    int qh = 0, qt = 0;
    for (int i = 0; i < n; i++) {
        outdeg[i] = nadj[i];
        if (indeg[i] == 0 || outdeg[i] == 0) { queued[i] = 1; queue[qt++] = i; }
    }
    while (qh < qt) {
        int u = queue[qh++];
        dead[u] = 1;
        for (int k = 0; k < nadj[u]; k++) {
            int w = adj[u][k];
            if (!dead[w] && !queued[w] && --indeg[w] == 0) { queued[w] = 1; queue[qt++] = w; }
        }
        for (int k = rstart[u]; k < rstart[u + 1]; k++) {
            int w = radj[k];
            if (!dead[w] && !queued[w] && --outdeg[w] == 0) { queued[w] = 1; queue[qt++] = w; }
        }
    }
    unsigned char *done = xalloc((size_t)n);
    int *stack = xalloc(sizeof(int) * (size_t)(n + 1));
    int *prev = xalloc(sizeof(int) * (size_t)n);
    int *seen = xalloc(sizeof(int) * (size_t)n);
    for (int i = 0; i < n; i++) {
        if (done[i] || dead[i]) continue;
        int sp = 0, found = 0;
        stack[sp++] = i;
        while (sp > 0 && !found) {
            int u = stack[--sp];
            for (int k = 0; k < nadj[u]; k++) {
                int v = adj[u][k];
                if (dead[v]) continue;
                if (v == i) { prev[i] = u; found = 1; break; }
                if (seen[v] != i + 1) { seen[v] = i + 1; prev[v] = u; stack[sp++] = v; }
            }
        }
        if (!found) continue;
        int chain[64], cl = 0, total = 1;
        int x = prev[i];
        chain[cl++] = i;
        done[i] = 1;
        while (x != i) { done[x] = 1; total++; if (cl < 63) chain[cl++] = x; x = prev[x]; }
        int cut = total > cl;
        FnDecl *f = P.fns.a[i];
        Diag *d;
        if (cl == 1) {
            find_target = f; fcall = f->loc;
            sw_block(f->body, p_findcall, NULL);
            d = derr("0503", "resource", f->loc, "infinite recursion: `%s` calls itself on every path (no base case)", f->name);
            dlabel(d, "every execution of `%s` makes another recursive call, so the stack would overflow", f->name);
            dnote(d, fcall, "recursive call here");
            dhelp(d, "add a base case that returns before recursing, e.g. `if n <= 0: return 0`");
        } else {
            char *names = xstrdup("");
            names = xfmt("`%s`", P.fns.a[chain[0]]->name);
            for (int k = cl - 1; k >= 1; k--) names = xfmt("%s -> `%s`", names, P.fns.a[chain[k]]->name);
            names = cut ? xfmt("%s -> ...", names) : xfmt("%s -> `%s`", names, P.fns.a[chain[0]]->name);
            d = derr("0503", "resource", f->loc, "infinite recursion: functions call each other in a cycle on every path");
            dlabel(d, "cycle: %s", names);
            for (int k = cut ? 1 : 0; k < cl; k++) {
                FnDecl *g = P.fns.a[chain[k]];
                int nx = chain[(k + cl - 1) % cl];
                find_target = P.fns.a[nx]; fcall = g->loc;
                sw_block(g->body, p_findcall, NULL);
                dnote(d, fcall, "`%s` calls `%s` here", g->name, P.fns.a[nx]->name);
            }
            dhelp(d, "give at least one function in the cycle a base case that returns without recursing");
        }
    }
}

/* what `permit ffi "..."` may name: a plain library, or a C source, object or archive file
 * in the program's folder. nothing that could be read as a compiler option or leave the folder */
int ffi_spec_kind(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > 200 || s[0] == '-' || s[0] == '/' || s[0] == '.' || strstr(s, "..") || strstr(s, "//")) return 0;
    for (const char *c = s; *c; c++) {
        unsigned char u = (unsigned char)*c;
        if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' || u == '.' || u == '+' || u == '-' || u == '/')) return 0;
    }
    if (n > 2 && s[n - 2] == '.' && (s[n - 1] == 'c' || s[n - 1] == 'o' || s[n - 1] == 'a')) return s[n - 1] ? 2 : 0;
    return strchr(s, '/') ? 0 : 1;
}

void resource_check(void) {
    int nffi = 0, ffi_declared = 0;
    for (int i = 0; i < P.permits.n; i++) {
        Permit *p = &P.permits.a[i];
        if (p->modi != 0) {
            Diag *d = derr("0601", "permission", p->loc, "only the main program file may declare permissions");
            dlabel(d, "imported modules cannot grant themselves access");
            dhelp(d, "move this `permit` line to the main file so the user of the program sees it");
        } else if (p->kind >= 3) {
            Diag *d = derr("0601", "permission", p->loc, "permission `%s` is not available", p->path);
            dlabel(d, "unknown or unsupported permission");
            dhelp(d, "CodeFun has no network or process APIs, and threads need no permission; supported: fs_read, fs_write, ffi");
        } else if (p->kind == 2) {
            if (!ffi_spec_kind(p->path)) {
                Diag *d = derr("0601", "permission", p->loc, "`permit ffi \"%s\"` does not name a usable C library", p->path);
                dlabel(d, "not a library name or a .c, .o or .a file in the program's folder");
                dhelp(d, "write a library name like `\"m\"` (linked as -lm) or a file like `\"helpers.c\"`; no absolute paths, `..` or leading `-`");
            } else if (++nffi > 32) {
                Diag *d = derr("0601", "permission", p->loc, "too many `permit ffi` lines (limit 32)");
                dlabel(d, "this one is over the limit");
            }
        }
    }
    for (int i = 0; i < P.permits.n; i++) if (P.permits.a[i].kind == 2 && P.permits.a[i].modi == 0) ffi_declared = 1;
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *f = P.fns.a[i];
        if (!f->is_extern || ffi_declared) continue;
        Diag *d = derr("0601", "permission", f->loc, "permission denied: `extern fn %s` calls C, which needs the `ffi` permission", f->name);
        dlabel(d, "calling C is denied by default");
        dhelp(d, "declare the library at the top of the main file, e.g. `permit ffi \"m\"`, and run with --allow=ffi");
        ffi_declared = 1;   /* once is enough */
    }
    summarize_fns();
    for (int i = 0; i < P.fns.n; i++) {
        FnDecl *f = P.fns.a[i];
        if (f->errs || f->is_extern || f->ntparams > 0) continue;
        sw_block(f->body, p_none_e, s_loops);
        sw_block(f->body, p_perm, NULL);
    }
    recursion_check();
}
