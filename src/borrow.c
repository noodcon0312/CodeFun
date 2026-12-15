#include "codefun.h"

enum { ST_UNINIT, ST_INIT, ST_MOVED, ST_MAYBE_MOVED, ST_MAYBE_UNINIT };
enum { A_READ, A_WRITE, A_BORROW_S, A_BORROW_M, A_MOVE };

typedef struct { Var *holder, *target, *origin; int mut, two_phase; Loc loc; int sid; int dangling; } Loan;
VEC(LoanVec, Loan);
typedef struct { int dead; unsigned char *vs; Loc *vloc; LoanVec loans; } State;

typedef struct { State brk, cont; int has_brk, has_cont; int start, end; } LoopCtx;

static FnDecl *F;
static State S;
static int nv, csid, sidc;
static LoopCtx loops[64];   /* parser caps nesting at 60 */
static int nloops;
static long work, maxwork;
static int warned;

static State st_new(void) {
    State s; memset(&s, 0, sizeof s);
    s.vs = xalloc((size_t)nv + 1);
    s.vloc = xalloc(((size_t)nv + 1) * sizeof(Loc));
    return s;
}
static State st_clone(State *a) {
    State s = st_new();
    memcpy(s.vs, a->vs, (size_t)nv);
    memcpy(s.vloc, a->vloc, (size_t)nv * sizeof(Loc));
    s.dead = a->dead;
    for (int i = 0; i < a->loans.n; i++) vpush(s.loans, a->loans.a[i]);
    return s;
}
static void st_xfree(State *s) {
    xfree(s->vs);
    xfree(s->vloc);
    xfree(s->loans.a);
    memset(s, 0, sizeof *s);
}
static void st_set(State *dst, State src) {
    st_xfree(dst);
    *dst = src;
}
static void loan_add_unique(LoanVec *v, Loan l) {
    for (int i = 0; i < v->n; i++) {
        Loan *m = &v->a[i];
        if (m->holder == l.holder && m->target == l.target && m->origin == l.origin && m->mut == l.mut && m->two_phase == l.two_phase && m->loc.off == l.loc.off && m->sid == l.sid) {
            if (l.dangling) m->dangling = 1;
            return;
        }
    }
    vpush(*v, l);
}
static State st_merge(State *a, State *b) {
    if (a->dead) return st_clone(b);
    if (b->dead) return st_clone(a);
    State s = st_clone(a);
    for (int i = 0; i < nv; i++) {
        if (a->vs[i] == b->vs[i]) continue;
        unsigned char x = a->vs[i], y = b->vs[i];
        if (x == ST_MOVED || x == ST_MAYBE_MOVED) { s.vs[i] = ST_MAYBE_MOVED; s.vloc[i] = a->vloc[i]; }
        else if (y == ST_MOVED || y == ST_MAYBE_MOVED) { s.vs[i] = ST_MAYBE_MOVED; s.vloc[i] = b->vloc[i]; }
        else s.vs[i] = ST_MAYBE_UNINIT;
    }
    for (int i = 0; i < b->loans.n; i++) loan_add_unique(&s.loans, b->loans.a[i]);
    return s;
}
static int loan_in(LoanVec *v, Loan *l) {
    for (int i = 0; i < v->n; i++) {
        Loan *m = &v->a[i];
        if (m->holder == l->holder && m->target == l->target && m->origin == l->origin && m->mut == l->mut && m->two_phase == l->two_phase && m->loc.off == l->loc.off && m->sid == l->sid) return 1;
    }
    return 0;
}
static int st_equal(State *a, State *b) {
    if (a->dead != b->dead) return 0;
    if (a->dead) return 1;
    if (memcmp(a->vs, b->vs, (size_t)nv) != 0) return 0;
    for (int i = 0; i < a->loans.n; i++) if (!loan_in(&b->loans, &a->loans.a[i])) return 0;
    for (int i = 0; i < b->loans.n; i++) if (!loan_in(&a->loans, &b->loans.a[i])) return 0;
    return 1;
}
static int decl_in(Var *v, int start, int end) { return v->decloff >= start && v->decloff <= end; }
static void prune_range(State *s, int start, int end) {
    int k = 0;
    for (int i = 0; i < s->loans.n; i++) {
        Loan l = s->loans.a[i];
        if (l.holder && decl_in(l.holder, start, end)) continue;
        s->loans.a[k++] = l;
    }
    s->loans.n = k;
}
static void remove_sid(int sid) {
    int k = 0;
    for (int i = 0; i < S.loans.n; i++) {
        Loan l = S.loans.a[i];
        if (!l.holder && l.sid == sid) continue;
        S.loans.a[k++] = l;
    }
    S.loans.n = k;
}
static void remove_holder(Var *v) {
    int k = 0;
    for (int i = 0; i < S.loans.n; i++) {
        Loan l = S.loans.a[i];
        if (l.holder == v) continue;
        S.loans.a[k++] = l;
    }
    S.loans.n = k;
}
static int loan_active(Loan *l, int pos) { return l->holder ? l->holder->lastuse > pos : 1; }

static void carry(LoanVec *out, Loan l) { if (out) { l.holder = NULL; vpush(*out, l); } }
static void carry_held(Var *v, LoanVec *out) {
    if (!out) return;
    for (int i = 0; i < S.loans.n; i++) if (S.loans.a[i].holder == v) {
        Loan l = S.loans.a[i];
        l.origin = v;
        carry(out, l);
    }
}
static void carry_reborrow(Var *v, LoanVec *out, int mut) {
    if (!out) return;
    for (int i = 0; i < S.loans.n; i++) if (S.loans.a[i].holder == v) {
        Loan l = S.loans.a[i];
        l.origin = v;
        if (!mut) l.mut = 0;
        carry(out, l);
    }
}

static int check_state(Var *v, Loc at) {
    if (S.dead) return 1;
    unsigned char st = S.vs[v->idx];
    if (st == ST_INIT) return 1;
    Diag *d;
    Loc ml = S.vloc[v->idx];
    switch (st) {
    case ST_UNINIT:
        d = derr("0202", "ownership", at, "used binding `%s` isn't initialized", v->name);
        dlabel(d, "`%s` used here but it isn't initialized", v->name);
        dnote(d, v->loc, "variable `%s` declared here without a value", v->name);
        dhelp(d, "give it a value before using it, e.g. `let %s = ...`", v->name);
        break;
    case ST_MOVED:
        d = derr("0201", "ownership", at, "use of moved value: `%s`", v->name);
        if (ml.off > at.off) {
            dlabel(d, "value used here after having been moved in a previous iteration of the loop");
            dnote(d, ml, "value moved here, in previous iteration of loop");
        } else {
            dlabel(d, "value used here after move");
            dnote(d, ml, "value moved here");
        }
        dnote(d, v->loc, "move occurs because `%s` has type `%s`, which owns its data and is not `Copy`", v->name, type_str(v->ty));
        dhelp(d, "borrow it instead (`&%s`), or duplicate it with `clone(&%s)`", v->name, v->name);
        break;
    case ST_MAYBE_MOVED:
        d = derr("0201", "ownership", at, "use of %smoved value: `%s`", ml.off > at.off ? "" : "possibly-", v->name);
        if (ml.off > at.off) {
            dlabel(d, "value moved in a previous iteration of the loop, then used here again");
            dnote(d, ml, "value moved here, in previous iteration of loop");
        } else {
            dlabel(d, "value used here, but it was moved on some path");
            dnote(d, ml, "value moved here");
        }
        dhelp(d, "clone the value before moving it, or restructure so every path agrees");
        break;
    default:
        d = derr("0202", "ownership", at, "used binding `%s` is possibly uninitialized", v->name);
        dlabel(d, "`%s` is not initialized on every path to here", v->name);
        dnote(d, v->loc, "declared here");
        dhelp(d, "assign `%s` in every branch before using it", v->name);
        break;
    }
    S.vs[v->idx] = ST_INIT;
    return 0;
}

static void report_conflict(Var *v, int acc, Loc at, Loan *l) {
    Diag *d;
    switch (acc) {
    case A_READ:
        d = derr("0301", "borrow", at, "cannot use `%s` because it is mutably borrowed", v->name);
        dlabel(d, "use of `%s` while a mutable borrow is live", v->name); break;
    case A_BORROW_S:
        d = derr("0301", "borrow", at, "cannot borrow `%s` as immutable because it is also borrowed as mutable", v->name);
        dlabel(d, "immutable borrow occurs here"); break;
    case A_BORROW_M:
        if (l->mut) d = derr("0301", "borrow", at, "cannot borrow `%s` as mutable more than once at a time", v->name);
        else d = derr("0301", "borrow", at, "cannot borrow `%s` as mutable because it is also borrowed as immutable", v->name);
        dlabel(d, "mutable borrow occurs here"); break;
    case A_WRITE:
        d = derr("0301", "borrow", at, "cannot assign to `%s` because it is borrowed", v->name);
        dlabel(d, "assignment to borrowed `%s`", v->name); break;
    default:
        d = derr("0301", "borrow", at, "cannot move out of `%s` because it is borrowed", v->name);
        dlabel(d, "move out of `%s` occurs here", v->name); break;
    }
    dnote(d, l->loc, "%s borrow of `%s` occurs here", l->mut ? "mutable" : "immutable", v->name);
    if (l->holder && l->holder->lastuse > at.off)
        dnote(d, l->holder->lastloc, "the borrow is later used here, through `%s`", l->holder->name);
    if (l->holder) dhelp(d, "finish using `%s` before touching `%s` again, or `clone` the data instead of borrowing it", l->holder->name, v->name);
    else dhelp(d, "do not use `%s` while it is borrowed by another argument of the same call", v->name);
}

static void check_conflicts(Var *v, int acc, Loc at) {
    if (S.dead) return;
    for (int i = 0; i < S.loans.n; i++) {
        Loan *l = &S.loans.a[i];
        if (l->target != v || !loan_active(l, at.off)) continue;
        int bad = (acc == A_READ || acc == A_BORROW_S) ? l->mut : 1;
        if (l->two_phase && (acc == A_READ || acc == A_BORROW_S)) bad = 0;
        if (!bad) continue;
        report_conflict(v, acc, at, l);
        return;
    }
}
static void access(Var *v, int acc, Loc at) {
    check_state(v, at);
    check_conflicts(v, acc, at);
    if (S.dead) return;
    for (int i = 0; i < S.loans.n; i++) {
        Loan *l = &S.loans.a[i];
        if (l->holder != v || !l->dangling) continue;
        Diag *d = derr("0302", "borrow", l->loc, "`%s` does not live long enough", l->target->name);
        dlabel(d, "borrowed value does not live long enough");
        dnote(d, l->target->loc, "`%s` only lives inside the loop and is dropped when the loop (or the iteration) ends", l->target->name);
        dnote(d, at, "the reference is used here, after `%s` was dropped (dangling reference)", l->target->name);
        dhelp(d, "declare `%s` before the loop so it lives long enough", l->target->name);
        l->dangling = 0;
    }
}

static void ev(Expr *e, LoanVec *out);
static void bor(Expr *e, LoanVec *out);

static Var *place_use_at_provenance(Expr *e, int acc, const Loc *force, LoanVec *via) {
    switch (e->kind) {
    case E_IDENT:
        if (e->var) access(e->var, acc, force ? *force : e->loc);
        return e->var;
    case E_FIELD: case E_DEREF:
        return place_use_at_provenance(e->a, acc, force, via);
    case E_INDEX:
        ev(e->b, NULL);
        return place_use_at_provenance(e->a, acc, force, via);
    default:
        ev(e, via);
        return NULL;
    }
}
static Var *place_use_at(Expr *e, int acc, const Loc *force) {
    return place_use_at_provenance(e, acc, force, NULL);
}
static Var *place_use(Expr *e, int acc) { return place_use_at(e, acc, NULL); }

static void hold(Var *root, Loc at) {
    if (S.dead) return;
    LoanVec held = {0};
    if (root->ty->kind == TY_REF) carry_held(root, &held);
    Loan l = { .target = root, .origin = root->ty->kind == TY_REF ? root : NULL, .loc = at };
    vpush(held, l);
    for (int i = 0; i < held.n; i++) {
        held.a[i].holder = NULL;
        held.a[i].sid = csid;
        vpush(S.loans, held.a[i]);
    }
}

static void move_out_err(Expr *e) {
    if (e->ty->kind == TY_ERR) return;
    const char *what = e->kind == E_INDEX ? "an indexed element" : e->kind == E_FIELD ? "a field" : "borrowed content";
    char *txt = src_text(e->loc);
    Diag *d = derr("0203", "ownership", e->loc, "cannot move out of %s: `%s` has type `%s`, which owns heap data", what, txt, type_str(e->ty));
    dlabel(d, "move occurs here, but the owner is still using the data");
    dhelp(d, "borrow it with `&%s`, or duplicate it with `clone(&%s)`", txt, txt);
}

static void ev_ident(Expr *e, LoanVec *out) {
    Var *v = e->var;
    if (!v) return;
    check_state(v, e->loc);
    if (!is_copy(v->ty)) {
        check_conflicts(v, A_MOVE, e->loc);
        if (!S.dead) { S.vs[v->idx] = ST_MOVED; S.vloc[v->idx] = e->loc; }
    } else check_conflicts(v, A_READ, e->loc);
    if (v->ty->kind == TY_REF) {
        carry_held(v, out);
        if (out) {
            Loan l = { .target = v, .origin = v, .mut = v->ty->mut, .loc = e->loc, .sid = csid };
            carry(out, l);
        }
    }
}

static void ev_addr_from_result(Expr *e, LoanVec *via, LoanVec *out, LoanVec *pend) {
    for (int i = 0; i < via->n; i++) {
        Loan l = via->a[i];
        l.mut = l.mut && e->mut;
        l.holder = NULL;
        l.loc = e->loc;
        l.sid = csid;
        l.two_phase = 0;
        carry(out, l);
        if (S.dead) continue;
        if (pend && l.mut) {
            l.two_phase = 1;
            vpush(*pend, l);
            loan_add_unique(&S.loans, l);
        } else loan_add_unique(&S.loans, l);
    }
}

static void ev_addr(Expr *e, LoanVec *out, LoanVec *pend) {
    LoanVec via = {0};
    Var *root = place_use_at_provenance(e->a, e->mut ? A_BORROW_M : A_BORROW_S, &e->loc, &via);
    if (!root) {
        ev_addr_from_result(e, &via, out, pend);
        xfree(via.a);
        return;
    }
    xfree(via.a);
    Loan l; memset(&l, 0, sizeof l);
    l.target = root; l.mut = e->mut; l.loc = e->loc; l.sid = csid;
    if (root->ty->kind == TY_REF) {
        l.origin = root;
        carry_reborrow(root, out, e->mut);
    }
    carry(out, l);
    if (S.dead) return;
    if (pend && l.mut) {
        l.two_phase = 1;
        vpush(*pend, l);
        loan_add_unique(&S.loans, l);
    } else vpush(S.loans, l);
}

static int implicit_borrow_arg(Expr *call, int i) {
    switch (call->builtin) {
    case B_PRINT: case B_LEN: case B_CLONE: case B_READ_FILE: case B_WRITE_FILE: return 1;
    case B_CHAR_AT: case B_SUBSTR: return i == 0;
    case B_SEND: case B_RECV: case B_CLOSE_CHAN: case B_SHARE: return i == 0;
    default: return 0;
    }
}

/* A returned reference can carry a borrow through a call, even when the source
 * expression is not itself `&x`. Compare each argument's possible referents with
 * earlier reference arguments before the callee gets both of them. */
static void check_call_aliases(LoanVec *seen, LoanVec *current, Loc at) {
    for (int i = 0; i < current->n; i++) {
        Loan *now = &current->a[i];
        if (!now->target) continue;
        for (int j = 0; j < seen->n; j++) {
            Loan *before = &seen->a[j];
            if (before->target != now->target || (!before->mut && !now->mut)) continue;
            report_conflict(now->target, now->mut ? A_BORROW_M : A_BORROW_S, at, before);
            return;
        }
    }
}

static int origin_has_ancestor(Var *origin, Var *candidate, int depth) {
    (void)depth;
    if (!origin || !candidate) return 0;
    /* Avoid recursive walks here: generated programs can contain very long chains of
       reference aliases. Capping the walk only makes us more conservative. */
    enum { MAX_ORIGIN_WALK = 512 };
    Var *todo[MAX_ORIGIN_WALK], *seen[MAX_ORIGIN_WALK];
    int ntodo = 0, nseen = 0;
    todo[ntodo++] = origin;
    while (ntodo && nseen < MAX_ORIGIN_WALK) {
        Var *v = todo[--ntodo];
        if (v == candidate) return 1;
        int duplicate = 0;
        for (int i = 0; i < nseen; i++) if (seen[i] == v) { duplicate = 1; break; }
        if (duplicate) continue;
        seen[nseen++] = v;
        for (int i = 0; i < S.loans.n && ntodo < MAX_ORIGIN_WALK; i++) {
            Loan *l = &S.loans.a[i];
            if (l->holder == v && l->origin) todo[ntodo++] = l->origin;
        }
    }
    return 0;
}
static int is_current_arg_loan(LoanVec *current, Loan *existing) {
    if (existing->holder || existing->sid != csid) return 0;
    for (int i = 0; i < current->n; i++) {
        Loan *l = &current->a[i];
        if (l->target == existing->target && l->origin == existing->origin &&
            l->mut == existing->mut && l->loc.off == existing->loc.off && l->sid == existing->sid)
            return 1;
    }
    return 0;
}
static void check_call_state_aliases(LoanVec *current, Loc at) {
    for (int i = 0; i < current->n; i++) {
        Loan *now = &current->a[i];
        if (!now->target) continue;
        for (int j = 0; j < S.loans.n; j++) {
            Loan *held = &S.loans.a[j];
            if (held->target != now->target || (!held->mut && !now->mut)) continue;
            if (held->two_phase && !now->mut) continue;
            if (is_current_arg_loan(current, held)) continue;
            if (held->holder && origin_has_ancestor(now->origin, held->holder, 0)) continue;
            if (!loan_active(held, at.off)) continue;
            report_conflict(now->target, now->mut ? A_BORROW_M : A_BORROW_S, at, held);
            return;
        }
    }
}
static int is_pending_loan(LoanVec *pend, Loan *l) {
    for (int i = 0; i < pend->n; i++)
        if (pend->a[i].target == l->target && pend->a[i].mut == l->mut &&
            pend->a[i].loc.off == l->loc.off && pend->a[i].sid == l->sid) return 1;
    return 0;
}

static void ev_call(Expr *e, LoanVec *out) {
    int saved = csid;
    csid = ++sidc;
    LoanVec pend = {0}, argc = {0}, seen = {0};
    for (int i = 0; i < e->nargs; i++) {
        Expr *a = e->args[i];
        LoanVec c = {0};
        int defer_receiver = e->method_call && i == 0 &&
            (a->two_phase || (a->kind == E_IDENT && a->var && a->ty->kind == TY_REF && a->ty->mut));
        if (!e->fn && !e->sd && implicit_borrow_arg(e, i)) {
            bor(a, &c);
        } else if (a->kind == E_ADDR) {
            ev_addr(a, &c, a->two_phase ? &pend : NULL);
        } else if (a->kind == E_IDENT && a->var && a->ty->kind == TY_REF && a->ty->mut) {
            Var *r = a->var;
            check_state(r, a->loc);
            carry_held(r, &c);
            Loan l; memset(&l, 0, sizeof l);
            l.target = r; l.origin = r; l.mut = 1; l.loc = a->loc; l.sid = csid;
            if (!S.dead && defer_receiver) {
                l.two_phase = 1;
                vpush(pend, l);
                loan_add_unique(&S.loans, l);
            } else if (!S.dead) loan_add_unique(&S.loans, l);
        } else {
            ev(a, &c);
        }
        if (a->ty->kind == TY_REF) {
            check_call_aliases(&seen, &c, a->loc);
            check_call_state_aliases(&c, a->loc);
            for (int k = 0; k < c.n; k++) {
                vpush(argc, c.a[k]);
                vpush(seen, c.a[k]);
            }
        }
        for (int k = 0; k < c.n; k++) if (!S.dead && !is_pending_loan(&pend, &c.a[k])) {
            Loan t = c.a[k]; t.holder = NULL; t.sid = csid;
            if (defer_receiver) t.two_phase = 1;
            loan_add_unique(&S.loans, t);
        }
        xfree(c.a);
    }
    /* A pending mutable method receiver permits short read-only argument borrows,
       but must be exclusive once argument evaluation has finished. */
    int k = 0;
    for (int i = 0; i < S.loans.n; i++) {
        Loan l = S.loans.a[i];
        if (l.sid == csid && l.two_phase) continue;
        S.loans.a[k++] = l;
    }
    S.loans.n = k;
    for (int i = 0; i < pend.n; i++) {
        Loan l = pend.a[i];
        l.two_phase = 0;
        check_state(l.target, l.loc);
        check_conflicts(l.target, A_BORROW_M, l.loc);
        if (!S.dead) loan_add_unique(&S.loans, l);
    }
    if (e->fn && e->fn->ret && e->fn->ret->kind == TY_REF && out)
        for (int i = 0; i < argc.n; i++) vpush(*out, argc.a[i]);
    remove_sid(csid);
    xfree(pend.a); xfree(argc.a); xfree(seen.a);
    csid = saved;
}

static void bor(Expr *e, LoanVec *out) {
    if (is_place(e)) {
        Var *r = place_use(e, A_READ);
        if (!r) return;
        if (e->ty->kind == TY_REF && e->kind == E_IDENT) carry_held(r, out);
        if (!is_copy(e->ty) || (e->ty->kind == TY_REF && !e->ty->mut)) hold(r, e->loc);
        return;
    }
    ev(e, out);
}

static void ev(Expr *e, LoanVec *out) {
    if (!e) return;
    if (!e->ty) e->ty = ty_err;
    switch (e->kind) {
    case E_INT: case E_FLOAT: case E_BOOL: case E_STR: case E_LISTNEW: return;
    case E_IDENT: ev_ident(e, out); return;
    case E_BIN:
        if (e->op == K_AND || e->op == K_OR) {
            ev(e->a, NULL);
            State saved = st_clone(&S);
            ev(e->b, NULL);
            st_set(&S, st_merge(&S, &saved));
            st_xfree(&saved);
        } else if (is_strlike(e->a->ty) && is_strlike(e->b->ty)) {
            int saved = csid;
            csid = ++sidc;
            bor(e->a, NULL);
            bor(e->b, NULL);
            remove_sid(csid);
            csid = saved;
        }
        else { ev(e->a, NULL); ev(e->b, NULL); }
        return;
    case E_NEG: case E_NOT: ev(e->a, NULL); return;
    case E_DEREF:
        place_use(e, A_READ);
        if (!is_copy(e->ty)) move_out_err(e);
        return;
    case E_ADDR: ev_addr(e, out, NULL); return;
    case E_CALL: ev_call(e, out); return;
    case E_FIELD: case E_INDEX:
        if (e->cv) return;
        place_use(e, A_READ);
        if (!is_copy(e->ty)) move_out_err(e);
        return;
    case E_ARRAY: for (int i = 0; i < e->nargs; i++) ev(e->args[i], NULL); return;
    case E_REPEAT: ev(e->a, NULL); return;
    }
}

static void bc_block(Block *b);

static void exit_block(Block *b) {
    if (!S.dead) {
        for (int i = 0; i < S.loans.n; i++) {
            Loan *l = &S.loans.a[i];
            if (!l->holder) continue;
            if (decl_in(l->target, b->soff, b->eoff) && !decl_in(l->holder, b->soff, b->eoff) &&
                l->holder->lastuse > b->eoff && l->target->ty->kind != TY_REF) {
                Diag *d = derr("0302", "borrow", l->loc, "`%s` does not live long enough", l->target->name);
                dlabel(d, "borrowed value does not live long enough");
                dnote(d, l->target->loc, "`%s` is declared inside this block and dropped when the block ends", l->target->name);
                dnote(d, l->holder->lastloc, "the reference is used here, after `%s` was dropped (dangling reference)", l->target->name);
                dhelp(d, "declare `%s` in an outer scope so it lives long enough", l->target->name);
            }
        }
    }
    prune_range(&S, b->soff, b->eoff);
}

static void add_holder_loans(Var *v, LoanVec *c) {
    if (S.dead || v->ty->kind != TY_REF) return;
    for (int i = 0; i < c->n; i++) {
        Loan l = c->a[i];
        l.holder = v; l.sid = 0;
        loan_add_unique(&S.loans, l);
    }
}

static void do_cond(Expr *c) {
    int saved = csid;
    csid = ++sidc;
    ev(c, NULL);
    remove_sid(csid);
    csid = saved;
}

static void loop_escape_check(State *st, LoopCtx *lc) {
    if (st->dead) return;
    for (int i = 0; i < st->loans.n; i++) {
        Loan *l = &st->loans.a[i];
        if (!l->holder || l->target->ty->kind == TY_REF) continue;
        if (decl_in(l->target, lc->start, lc->end) && !decl_in(l->holder, lc->start, lc->end)) l->dangling = 1;
    }
}

/* 1 means out of budget, reject since we cant prove safety */
static int loop_budget_exceeded(Loc at) {
    if (++work <= maxwork) return 0;
    if (!warned) {
        warned = 1;
        Diag *d = derr("0001", "limit", at, "function `%s` is too complex for the borrow checker", F->name);
        dlabel(d, "too many nested loops with moves or borrows inside");
        dhelp(d, "split the loops into separate functions");
    }
    return 1;
}

static int loop_end_iter(LoopCtx *lc, State *head) {
    State tail = lc->has_cont ? st_merge(&S, &lc->cont) : st_clone(&S);
    prune_range(&tail, lc->start, lc->end);
    State next = st_merge(head, &tail);
    int stable = st_equal(head, &next);
    st_xfree(&tail);
    st_set(head, next);
    return stable;
}

static void bc_stmt(Stmt *s) {
    int saved = csid;
    csid = ++sidc;
    int mysid = csid;
    switch (s->kind) {
    case S_LET: {
        Var *v = s->var;
        LoanVec c = {0};
        remove_holder(v);
        if (s->e) {
            ev(s->e, &c);
            if (!S.dead) { S.vs[v->idx] = ST_INIT; S.vloc[v->idx] = s->loc; }
        } else if (!S.dead) { S.vs[v->idx] = ST_UNINIT; S.vloc[v->idx] = s->loc; }
        add_holder_loans(v, &c);
        break;
    }
    case S_ASSIGN: {
        LoanVec c = {0};
        if (s->op == P_PLUSEQ && s->e->ty && is_strlike(s->e->ty)) bor(s->e, NULL);
        else ev(s->e, &c);
        Expr *l = s->lhs;
        if (l->kind == E_IDENT && l->var) {
            Var *v = l->var;
            if (s->op == 0) {
                if (!S.dead) {
                    unsigned char st = S.vs[v->idx];
                    if (!v->mut && v->noinit && st != ST_UNINIT) {
                        Diag *d = derr("0204", "ownership", l->loc, "cannot assign twice to immutable variable `%s`", v->name);
                        dlabel(d, "second assignment to `%s`", v->name);
                        dnote(d, v->loc, "`%s` is declared without `mut`", v->name);
                        dhelp(d, "declare it with `let mut %s`", v->name);
                    }
                    check_conflicts(v, A_WRITE, l->loc);
                    S.vs[v->idx] = ST_INIT; S.vloc[v->idx] = l->loc;
                }
                remove_holder(v);
                add_holder_loans(v, &c);
            } else access(v, A_WRITE, l->loc);
        } else place_use(l, A_WRITE);
        break;
    }
    case S_EXPR: ev(s->e, NULL); break;
    case S_IF: {
        do_cond(s->e);
        State sv = st_clone(&S);
        bc_block(s->body);
        State thenst = S;
        S = sv;
        if (s->els) bc_block(s->els);
        st_set(&S, st_merge(&thenst, &S));
        st_xfree(&thenst);
        break;
    }
    case S_WHILE: {
        LoopCtx *lc = &loops[nloops++];
        memset(lc, 0, sizeof *lc);
        lc->start = s->loc.off; lc->end = s->body->eoff;
        State head = st_clone(&S), exitst = st_clone(&S);
        for (;;) {
            if (loop_budget_exceeded(s->loc)) break;
            st_set(&S, st_clone(&head));
            do_cond(s->e);
            st_set(&exitst, st_clone(&S));
            if (s->e->cv == CV_BOOL && s->e->cint) exitst.dead = 1;
            bc_block(s->body);
            if (loop_end_iter(lc, &head)) break;
        }
        st_set(&S, exitst);
        if (lc->has_brk) st_set(&S, st_merge(&S, &lc->brk));
        st_xfree(&head);
        st_xfree(&lc->brk);
        st_xfree(&lc->cont);
        loop_escape_check(&S, lc);
        prune_range(&S, lc->start, lc->end);
        nloops--;
        break;
    }
    case S_FOR: {
        LoanVec c = {0};
        Var *lv = s->var;
        if (s->e2) { do_cond(s->e); do_cond(s->e2); }
        else {
            if (s->e->kind == E_ADDR) {
                ev_addr(s->e, &c, NULL);
                for (int k = 0; k < c.n; k++) if (!S.dead) {
                    Loan t = c.a[k]; t.holder = NULL; t.sid = mysid;
                    loan_add_unique(&S.loans, t);
                }
            } else if (is_place(s->e)) {
                Var *root = place_use(s->e, A_BORROW_S);
                if (root && !S.dead) {
                    LoanVec held = {0};
                    if (root->ty->kind == TY_REF) carry_reborrow(root, &held, 0);
                    Loan l; memset(&l, 0, sizeof l);
                    l.target = root; l.origin = root->ty->kind == TY_REF ? root : NULL;
                    l.loc = s->e->loc; l.sid = mysid;
                    vpush(held, l);
                    for (int k = 0; k < held.n; k++) {
                        Loan t = held.a[k]; t.holder = NULL; t.sid = mysid;
                        loan_add_unique(&S.loans, t);
                    }
                    xfree(held.a);
                }
            } else {
                ev(s->e, &c);
                for (int k = 0; k < c.n; k++) if (!S.dead) { Loan t = c.a[k]; t.holder = NULL; t.sid = mysid; loan_add_unique(&S.loans, t); }
            }
        }
        LoopCtx *lc = &loops[nloops++];
        memset(lc, 0, sizeof *lc);
        lc->start = s->loc.off; lc->end = s->body->eoff;
        State head = st_clone(&S), exitst = st_clone(&S);
        for (;;) {
            if (loop_budget_exceeded(s->loc)) break;
            st_set(&S, st_clone(&head));
            st_set(&exitst, st_clone(&S));
            if (!S.dead) { S.vs[lv->idx] = ST_INIT; S.vloc[lv->idx] = s->loc; }
            bc_block(s->body);
            if (loop_end_iter(lc, &head)) break;
        }
        st_set(&S, exitst);
        if (lc->has_brk) st_set(&S, st_merge(&S, &lc->brk));
        st_xfree(&head);
        st_xfree(&lc->brk);
        st_xfree(&lc->cont);
        loop_escape_check(&S, lc);
        prune_range(&S, lc->start, lc->end);
        nloops--;
        break;
    }
    case S_RETURN: {
        LoanVec c = {0};
        if (s->e) ev(s->e, &c);
        for (int i = 0; i < c.n; i++) {
            Var *t = c.a[i].target;
            if (t->ty->kind == TY_REF || S.dead) continue;
            Diag *d = derr("0302", "borrow", s->e->loc, "cannot return a reference to local variable `%s`", t->name);
            dlabel(d, "returns a reference to data owned by the current function");
            dnote(d, t->loc, "`%s` is %s and is dropped when `%s` returns, leaving the reference dangling", t->name, t->is_param ? "an owned parameter" : "declared here", F->name);
            dhelp(d, "return an owned value instead (e.g. `clone(&%s)`), or return a reference derived from a reference parameter", t->name);
        }
        S.dead = 1;
        break;
    }
    case S_BREAK: case S_CONTINUE: {
        if (nloops > 0 && !S.dead) {
            LoopCtx *lc = &loops[nloops - 1];
            State *tgt = s->kind == S_BREAK ? &lc->brk : &lc->cont;
            int *has = s->kind == S_BREAK ? &lc->has_brk : &lc->has_cont;
            State cl = st_clone(&S);
            prune_range(&cl, lc->start, lc->end);
            if (*has) {
                st_set(tgt, st_merge(tgt, &cl));
                st_xfree(&cl);
            } else {
                *tgt = cl;
                *has = 1;
            }
        }
        S.dead = 1;
        break;
    }
    default: break;
    }
    remove_sid(mysid);
    csid = saved;
}

static void bc_block(Block *b) {
    for (int i = 0; i < b->n; i++) bc_stmt(b->s[i]);
    exit_block(b);
}

void borrow_check_fn(FnDecl *f) {
    if (f->is_extern || f->ntparams > 0 || !f->body) return;
    F = f;
    nv = f->vars.n;
    S = st_new();
    csid = 0; nloops = 0;
    work = 0; warned = 0;
    maxwork = 2000000L / (nv + 1);
    if (maxwork < 200) maxwork = 200;
    for (int i = 0; i < f->np; i++) if (f->params[i].var) { S.vs[f->params[i].var->idx] = ST_INIT; S.vloc[f->params[i].var->idx] = f->params[i].loc; }
    bc_block(f->body);
    if (!S.dead && f->errs == 0 && f->ret && f->ret->kind != TY_UNIT && f->ret->kind != TY_ERR) {
        Diag *d = derr("0101", "control-flow", f->loc, "function `%s` can reach its end without returning a value of type `%s`", f->name, type_str(f->ret));
        dlabel(d, "not every path returns a value");
        dhelp(d, "add a `return` at the end of the function or in every branch");
    }
    st_xfree(&S);
}
