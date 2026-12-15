#include "codefun.h"

static const struct { const char *s; int k; } kws[] = {
    {"let", K_LET}, {"mut", K_MUT}, {"fn", K_FN}, {"if", K_IF}, {"elif", K_ELIF},
    {"else", K_ELSE}, {"while", K_WHILE}, {"for", K_FOR}, {"in", K_IN},
    {"return", K_RETURN}, {"break", K_BREAK}, {"continue", K_CONTINUE},
    {"struct", K_STRUCT}, {"const", K_CONST}, {"import", K_IMPORT},
    {"permit", K_PERMIT}, {"extern", K_EXTERN}, {"list", K_LIST}, {"pass", K_PASS}, {"true", K_TRUE},
    {"false", K_FALSE}, {"and", K_AND}, {"or", K_OR}, {"not", K_NOT},
    {"trait", K_TRAIT}, {"impl", K_IMPL}, {"async", K_ASYNC}, {"await", K_AWAIT},
    {"channel", K_CHANNEL}, {"where", K_WHERE}, {NULL, 0}
};

const char *tok_name(int k) {
    switch (k) {
    case T_EOF: return "end of file"; case T_NEWLINE: return "end of line";
    case T_INDENT: return "indent"; case T_DEDENT: return "dedent";
    case T_IDENT: return "identifier"; case T_INT: return "integer";
    case T_FLOAT: return "float"; case T_STR: return "string"; case T_LIFETIME: return "lifetime";
    case P_LP: return "`(`"; case P_RP: return "`)`"; case P_LB: return "`[`";
    case P_RB: return "`]`"; case P_COMMA: return "`,`"; case P_COLON: return "`:`";
    case P_DOT: return "`.`"; case P_DOTDOT: return "`..`"; case P_ARROW: return "`->`";
    case P_PLUS: return "`+`"; case P_MINUS: return "`-`"; case P_STAR: return "`*`";
    case P_SLASH: return "`/`"; case P_PCT: return "`%`"; case P_EQ: return "`=`";
    case P_EQEQ: return "`==`"; case P_NE: return "`!=`"; case P_LT: return "`<`";
    case P_LE: return "`<=`"; case P_GT: return "`>`"; case P_GE: return "`>=`";
    case P_AMP: return "`&`";
    default: break;
    }
    for (int i = 0; kws[i].s; i++)
        if (kws[i].k == k) return xfmt("`%s`", kws[i].s);
    return "token";
}

static void emit(TokVec *o, int k, int fi, int line, int col, int off, int len) {
    Token t; memset(&t, 0, sizeof t);
    t.k = k;
    t.loc.file = fi; t.loc.line = line; t.loc.col = col; t.loc.off = off; t.loc.len = len;
    vpush(*o, t);
}

bool lex_file(int fi, TokVec *o) {
    const char *src = srcs[fi].text;
    int n = srcs[fi].len;
    int i = 0, line = 1, depth = 0, lstart = 0;
    int ind[256]; int ni = 1; ind[0] = 0;
    Loc L; memset(&L, 0, sizeof L); L.file = fi;
#define ERRAT(off_, len_, ...) do { Loc l_ = L; l_.line = line; l_.off = (off_); l_.col = (off_) - lstart + 1; l_.len = (len_); \
        Diag *d_ = derr("0001", "syntax", l_, __VA_ARGS__); (void)d_; return false; } while (0)
    while (i < n) {
        lstart = i;
        while (i < n && src[i] == ' ') i++;
        if (i < n && src[i] == '\t') ERRAT(i, 1, "tab characters are not allowed; indent with spaces");
        if (i >= n) break;
        if (src[i] == '\n' || src[i] == '\r' || src[i] == '#') {
            while (i < n && src[i] != '\n') i++;
            if (i < n) i++;
            line++;
            continue;
        }
        int w = i - lstart;
        if (w > ind[ni - 1]) {
            if (ni >= 255) ERRAT(i, 1, "blocks nested too deeply");
            ind[ni++] = w;
            emit(o, T_INDENT, fi, line, 1, lstart, 0);
        } else {
            while (w < ind[ni - 1]) { ni--; emit(o, T_DEDENT, fi, line, 1, lstart, 0); }
            if (w != ind[ni - 1]) ERRAT(i, 1, "unindent does not match any outer indentation level");
        }
        for (;;) {
            while (i < n && (src[i] == ' ' || src[i] == '\r')) i++;
            if (i >= n) break;
            char c = src[i];
            int col = i - lstart + 1;
            if (c == '\t') ERRAT(i, 1, "tab characters are not allowed; indent with spaces");
            if (c == '#') { while (i < n && src[i] != '\n') i++; continue; }
            if (c == '\n') {
                i++;
                if (depth > 0) { line++; lstart = i; continue; }
                emit(o, T_NEWLINE, fi, line, col, i - 1, 1);
                line++;
                break;
            }
            if (c == '\'') {
                int s = i;
                i++;
                if (i >= n || !(isalpha((unsigned char)src[i]) || src[i] == '_')) ERRAT(s, 1, "expected a lifetime name after `'`");
                while (i < n && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
                emit(o, T_LIFETIME, fi, line, col, s, i - s);
                o->a[o->n - 1].s = xstrndup(src + s + 1, (size_t)(i - s - 1));
                continue;
            }
            if (isalpha((unsigned char)c) || c == '_') {
                int s = i;
                while (i < n && (isalnum((unsigned char)src[i]) || src[i] == '_')) i++;
                int k = T_IDENT;
                for (int j = 0; kws[j].s; j++)
                    if ((int)strlen(kws[j].s) == i - s && strncmp(kws[j].s, src + s, (size_t)(i - s)) == 0) { k = kws[j].k; break; }
                emit(o, k, fi, line, col, s, i - s);
                if (k == T_IDENT) o->a[o->n - 1].s = xstrndup(src + s, (size_t)(i - s));
                continue;
            }
            if (isdigit((unsigned char)c)) {
                int s = i;
                while (i < n && isdigit((unsigned char)src[i])) i++;
                int isf = 0;
                if (i + 1 < n && src[i] == '.' && isdigit((unsigned char)src[i + 1])) {
                    isf = 1; i++;
                    while (i < n && isdigit((unsigned char)src[i])) i++;
                }
                if (i < n && (src[i] == 'e' || src[i] == 'E') &&
                    (isdigit((unsigned char)src[i + 1]) || ((src[i + 1] == '-' || src[i + 1] == '+') && i + 2 < n && isdigit((unsigned char)src[i + 2])))) {
                    isf = 1; i += 2;
                    while (i < n && isdigit((unsigned char)src[i])) i++;
                }
                char *txt = xstrndup(src + s, (size_t)(i - s));
                emit(o, isf ? T_FLOAT : T_INT, fi, line, col, s, i - s);
                Token *t = &o->a[o->n - 1];
                if (isf) t->fv = strtod(txt, NULL);
                else {
                    uint64_t v = 0;
                    for (char *p = txt; *p; p++) {
                        uint64_t dgt = (uint64_t)(*p - '0');
                        if (v > (UINT64_MAX - dgt) / 10) ERRAT(s, i - s, "integer literal is too large");
                        v = v * 10 + dgt;
                    }
                    t->iv = v;
                }
                continue;
            }
            if (c == '"') {
                int s = i++;
                Buf b = {0};
                for (;;) {
                    if (i >= n || src[i] == '\n') ERRAT(s, 1, "unterminated string literal");
                    if (src[i] == '"') { i++; break; }
                    if (src[i] == '\\') {
                        i++;
                        char e = i < n ? src[i] : 0;
                        switch (e) {
                        case 'n': buf_putc(&b, '\n'); break;
                        case 't': buf_putc(&b, '\t'); break;
                        case 'r': buf_putc(&b, '\r'); break;
                        case '0': buf_putc(&b, 0); break;
                        case '\\': buf_putc(&b, '\\'); break;
                        case '"': buf_putc(&b, '"'); break;
                        default: ERRAT(i - 1, 2, "unknown escape sequence `\\%c`", e ? e : '?');
                        }
                        i++;
                    } else buf_putc(&b, src[i++]);
                }
                emit(o, T_STR, fi, line, col, s, i - s);
                Token *t = &o->a[o->n - 1];
                t->s = b.p ? b.p : xstrdup(""); t->slen = (int)b.len;
                continue;
            }
            int k = -1, len = 1;
            char d = i + 1 < n ? src[i + 1] : 0;
            switch (c) {
            case '(': k = P_LP; depth++; break;
            case ')': k = P_RP; if (depth > 0) depth--; break;
            case '[': k = P_LB; depth++; break;
            case ']': k = P_RB; if (depth > 0) depth--; break;
            case ',': k = P_COMMA; break;
            case ':': k = P_COLON; break;
            case '.': if (d == '.') { k = P_DOTDOT; len = 2; } else k = P_DOT; break;
            case '-': if (d == '>') { k = P_ARROW; len = 2; } else if (d == '=') { k = P_MINUSEQ; len = 2; } else k = P_MINUS; break;
            case '+': if (d == '=') { k = P_PLUSEQ; len = 2; } else k = P_PLUS; break;
            case '*': if (d == '=') { k = P_STAREQ; len = 2; } else k = P_STAR; break;
            case '/': if (d == '=') { k = P_SLASHEQ; len = 2; } else k = P_SLASH; break;
            case '%': if (d == '=') { k = P_PCTEQ; len = 2; } else k = P_PCT; break;
            case '=': if (d == '=') { k = P_EQEQ; len = 2; } else k = P_EQ; break;
            case '!': if (d == '=') { k = P_NE; len = 2; } break;
            case '<': if (d == '=') { k = P_LE; len = 2; } else k = P_LT; break;
            case '>': if (d == '=') { k = P_GE; len = 2; } else k = P_GT; break;
            case '&': k = P_AMP; break;
            case ';':
                if (depth > 0) { k = P_SEMI; break; }
                ERRAT(i, 1, "semicolons are not used in CodeFun; put one statement per line");
            case '{': case '}': ERRAT(i, 1, "braces are not used in CodeFun; blocks are made with indentation");
            default: break;
            }
            if (k < 0) ERRAT(i, 1, "unexpected character `%c`", c);
            emit(o, k, fi, line, col, i, len);
            i += len;
        }
        if (i >= n && depth == 0 && (o->n == 0 || o->a[o->n - 1].k != T_NEWLINE))
            emit(o, T_NEWLINE, fi, line, 1, n, 0);
    }
    if (depth > 0) ERRAT(n > 0 ? n - 1 : 0, 1, "unclosed bracket at end of file");
    if (o->n > 0 && o->a[o->n - 1].k != T_NEWLINE && o->a[o->n - 1].k != T_DEDENT)
        emit(o, T_NEWLINE, fi, line, 1, n, 0);
    while (ni > 1) { ni--; emit(o, T_DEDENT, fi, line, 1, n, 0); }
    emit(o, T_EOF, fi, line, 1, n, 0);
    return true;
#undef ERRAT
}
