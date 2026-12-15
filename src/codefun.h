#ifndef CODEFUN_H
#define CODEFUN_H
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <ctype.h>

void *xalloc(size_t n);
void *xrealloc(void *p, size_t n);
void xfree(void *p);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xfmt(const char *fmt, ...);

typedef struct { char *p; size_t len, cap; } Buf;
void buf_putn(Buf *b, const char *s, size_t n);
void buf_puts(Buf *b, const char *s);
void buf_putc(Buf *b, char c);
void buf_printf(Buf *b, const char *fmt, ...);

#define VEC(name, T) typedef struct { T *a; int n, cap; } name
#define VEC_OF(T) struct { T *a; int n, cap; }
#define vpush(v, x) do { if ((v).n >= (v).cap) { (v).cap = (v).cap ? (v).cap * 2 : 8; \
    (v).a = xrealloc((v).a, (size_t)(v).cap * sizeof(*(v).a)); } (v).a[(v).n++] = (x); } while (0)

int ovf_add(int64_t a, int64_t b, int64_t *r);
int ovf_sub(int64_t a, int64_t b, int64_t *r);
int ovf_mul(int64_t a, int64_t b, int64_t *r);

typedef struct { int file, line, col, len, off; } Loc;
typedef struct { char *path, *text, *mod; int len; } SrcFile;
extern SrcFile *srcs;
extern int nfiles;
int files_new_slot(void);
const char *canon_key(const char *key);
char *src_text(Loc l);

typedef struct { Loc loc; char *text; } Note;
typedef struct Diag {
    const char *code, *cat;
    char *msg, *label, *help;
    Loc loc;
    Note notes[6];
    int nnotes;
} Diag;
Diag *derr(const char *code, const char *cat, Loc loc, const char *fmt, ...);
void dlabel(Diag *d, const char *fmt, ...);
void dnote(Diag *d, Loc loc, const char *fmt, ...);
void dhelp(Diag *d, const char *fmt, ...);
int diag_count(void);
void diag_print_all(void);

enum {
    T_EOF, T_NEWLINE, T_INDENT, T_DEDENT, T_IDENT, T_INT, T_FLOAT, T_STR, T_LIFETIME,
    K_LET, K_MUT, K_FN, K_IF, K_ELIF, K_ELSE, K_WHILE, K_FOR, K_IN, K_RETURN,
    K_BREAK, K_CONTINUE, K_STRUCT, K_CONST, K_IMPORT, K_PERMIT, K_EXTERN, K_LIST, K_PASS,
    K_TRUE, K_FALSE, K_AND, K_OR, K_NOT, K_TRAIT, K_IMPL, K_ASYNC, K_AWAIT, K_CHANNEL, K_WHERE,
    P_LP, P_RP, P_LB, P_RB, P_COMMA, P_COLON, P_DOT, P_DOTDOT, P_ARROW,
    P_PLUS, P_MINUS, P_STAR, P_SLASH, P_PCT, P_EQ, P_EQEQ, P_NE, P_LT, P_LE,
    P_GT, P_GE, P_AMP, P_PLUSEQ, P_MINUSEQ, P_STAREQ, P_SLASHEQ, P_PCTEQ, P_SEMI
};
typedef struct { int k; Loc loc; char *s; uint64_t iv; double fv; int slen; } Token;
VEC(TokVec, Token);
bool lex_file(int fidx, TokVec *out);
const char *tok_name(int k);

typedef struct Type Type;
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Block Block;
typedef struct StructDecl StructDecl;
typedef struct FnDecl FnDecl;
typedef struct Var Var;
typedef struct ConstDecl ConstDecl;
typedef struct TraitDecl TraitDecl;
typedef struct ImplDecl ImplDecl;

enum { TY_ERR, TY_UNIT, TY_INT, TY_FLOAT, TY_BOOL, TY_STR, TY_ARRAY, TY_LIST,
       TY_STRUCT, TY_REF, TY_NAMED, TY_PARAM, TY_APP, TY_HANDLE, TY_TASK, TY_CHAN };
struct Type {
    int kind;
    Type *elem;
    int64_t n;
    char *sizename;
    int mut;
    StructDecl *sd;
    char *name;
    Loc loc;
    Type **targs;
    int ntargs;
    char *ltime;
};

enum { E_INT, E_FLOAT, E_BOOL, E_STR, E_IDENT, E_BIN, E_NEG, E_NOT, E_DEREF,
       E_ADDR, E_CALL, E_FIELD, E_INDEX, E_ARRAY, E_REPEAT, E_LISTNEW, E_CHANNEW };
enum { CV_NONE, CV_INT, CV_FLOAT, CV_BOOL };
enum { B_NONE, B_PRINT, B_LEN, B_PUSH, B_POP, B_CLEAR, B_CLONE, B_TO_STR,
       B_TO_FLOAT, B_TO_INT, B_SQRT, B_ABS, B_FABS, B_MIN, B_MAX, B_WADD,
       B_WSUB, B_WMUL, B_CHAR_AT, B_SUBSTR, B_ASSERT, B_READ_FILE, B_WRITE_FILE,
       B_SPAWN, B_JOIN, B_AWAIT, B_SEND, B_RECV, B_CLOSE_CHAN, B_SHARE, B_CHAN_NEW, B_SLEEP };

struct Expr {
    int kind;
    Loc loc;
    Type *ty;
    int op;
    int64_t iv; int bigflag;
    double fv;
    char *s; int slen;
    Expr *a, *b;
    Expr **args; int nargs;
    Type *tref;
    Type **ctargs; int nctargs;
    char *name;
    Var *var;
    FnDecl *fn;
    StructDecl *sd;
    int builtin;
    int fidx;
    int cv; int64_t cint; double cfloat;
    int safe;
    int mut;
    int two_phase;
    int method_call;
    int litid;
};

enum { S_LET, S_ASSIGN, S_EXPR, S_IF, S_WHILE, S_FOR, S_RETURN, S_BREAK,
       S_CONTINUE, S_PASS };
struct Stmt {
    int kind;
    Loc loc;
    int id;
    Expr *e, *e2, *lhs;
    Type *ty;
    char *name;
    int mut;
    int op;
    Block *body, *els;
    Var *var;
};
struct Block { Stmt **s; int n; int soff, eoff; };

struct Var {
    char *name; Type *ty;
    int mut, is_param, noinit;
    int id, idx;
    Loc loc;
    int decloff, lastuse; Loc lastloc;
    int ldepth;
    int has_range; int64_t rlo, rhi;
    Var *lenof;
    int cv; int64_t cint;   /* value of immutable let, CV_NONE if unknown */
    const char *cstr;
};
VEC(VarVec, Var *);
VEC(FnVec, FnDecl *);
VEC(StrVec, char *);

typedef struct { char *name; Type *ty; int mut; Loc loc; Var *var; } Param;

struct FnDecl {
    char *name, *key, *mod;
    int modi;
    Loc loc;
    Param *params; int np;
    Type *ret;
    Block *body;
    VarVec vars;
    FnVec calls;
    int reachable, recursive, errs;
    unsigned char *grows; /* resource.c: per param, 1 if the body may grow it; NULL if none */
    int writes;
    int idx1;
    int is_extern;
    int is_async;
    unsigned char *cint_param;
    int cint_ret;
    char **tparams;
    int ntparams;
    char **ltparams;
    int nltparams;
    FnDecl *origin;
    Type **targs;
    int ntargs;
    char **tbounds;
    int ntbounds;
    ImplDecl *in_impl;
};
struct StructDecl {
    char *name, *key, *mod;
    Loc loc;
    int nf;
    char **fnames; Type **ftypes; Loc *flocs;
    int copy;            /* -1 unknown */
    int state;
    int tb_busy;
    char *close;
    Type *ty;
    char **tparams;
    int ntparams;
    char **ltparams;
    int nltparams;
    StructDecl *generic_origin;
    Type **gtargs;
    int ngtargs;
    char **tbounds;
    int ntbounds;
};
typedef struct { char *name; Param *params; int np; Type *ret; Loc loc; } TraitMethod;
struct TraitDecl {
    char *name, *key, *mod;
    Loc loc;
    TraitMethod *methods;
    int nmeth;
};
struct ImplDecl {
    char *mod;
    Loc loc;
    char *trait_name, *trait_key;
    Type *target;
    StructDecl *sd;
    FnDecl **fns;
    int nfns;
};
VEC(TraitVec, TraitDecl *);
VEC(ImplVec, ImplDecl *);
struct ConstDecl {
    char *name, *key, *mod;
    Loc loc;
    Type *ty; Expr *init;
    int done, busy, cv; int64_t ci; double cf;
};
typedef struct { int kind; char *path; Loc loc; int modi; } Permit;   /* 0 fs_read, 1 fs_write, 2 ffi (path is the library), 3 unknown */
typedef struct { char *name; int file; StrVec imports; } ModInfo;
VEC(StructVec, StructDecl *);
VEC(ConstVec, ConstDecl *);
VEC(PermitVec, Permit);
VEC(ModVec, ModInfo *);
typedef struct { FnVec fns; StructVec structs; ConstVec consts; PermitVec permits; ModVec mods; TraitVec traits; ImplVec impls; } Prog;
extern Prog P;

typedef struct { int64_t memmb, stack, outmb, cpu, filemb; } Limits;
extern Limits lim;

bool parse_program(const char *path);
void check_program(void);
void borrow_check_fn(FnDecl *f);
void resource_check(void);
int ffi_spec_kind(const char *s);
char *gen_c(int *nreach);

extern Type *ty_err, *ty_unit, *ty_int, *ty_float, *ty_bool, *ty_str, *ty_refstr;
Type *ty_ref(Type *e, int mut);
char *type_str(Type *t);
int teq(Type *a, Type *b);
int is_copy(Type *t);
int needs_drop(Type *t);
Type *strip_ref(Type *t);
int is_strlike(Type *t);
int is_place(Expr *e);
Var *place_root_var(Expr *e);
char *mkkey(const char *mod, const char *name);
FnDecl *find_fn(const char *key);
TraitDecl *find_trait(const char *key);
const char *builtin_name(int b);

#endif
