#include "codefun.h"
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define getpid _getpid
#define rmdir _rmdir
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef CODEFUN_RT_DIR
#define CODEFUN_RT_DIR "runtime"
#endif

static int analyze(const char *path, int *nfns) {
    if (!parse_program(path)) { diag_print_all(); return 1; }
    check_program();
    for (int i = 0; i < P.fns.n; i++)
        borrow_check_fn(P.fns.a[i]);
    resource_check();
    if (diag_count() > 0) { diag_print_all(); return 1; }
    if (nfns) *nfns = P.fns.n;
    return 0;
}

static void slashes(char *s) {
#ifdef _WIN32
    for (; *s; s++) if (*s == '\\') *s = '/';
#else
    (void)s;
#endif
}

static char *tmp_dir(void) {
#ifdef _WIN32
    char base[MAX_PATH + 1];
    DWORD n = GetTempPathA(sizeof base, base);
    if (!n || n >= sizeof base) return NULL;
    slashes(base);
    for (int i = 0; i < 100; i++) {
        char *d = xfmt("%scodefun_%d_%lu_%d", base, (int)getpid(), GetTickCount(), i);
        if (_mkdir(d) == 0) return d;
    }
    return NULL;
#else
    const char *td = getenv("TMPDIR");
    char *d = xfmt("%s/codefun_XXXXXX", td && *td ? td : "/tmp");
    return mkdtemp(d) ? d : NULL;
#endif
}

static int file_exists(const char *p);

#ifdef _WIN32
static char *quoted(const char *a) {
    char *q = xalloc(2 * strlen(a) + 3), *o = q;
    size_t bs = 0;
    *o++ = '"';
    for (; *a; a++) {
        if (*a == '\\') bs++;
        else {
            if (*a == '"') for (size_t i = 0; i <= bs; i++) *o++ = '\\';
            bs = 0;
        }
        *o++ = *a;
    }
    while (bs--) *o++ = '\\';
    *o++ = '"';
    *o = 0;
    return q;
}
#endif

/* windows has no setenv, and the child is started from the C runtime environment */
static void set_env_var(const char *name, const char *val) {
#ifdef _WIN32
    if (_putenv_s(name, val) != 0) fprintf(stderr, "codefun: cannot set `%s`\n", name);
#else
    if (setenv(name, val, 1) != 0) fprintf(stderr, "codefun: cannot set `%s`\n", name);
#endif
}

/* no shell, so file names are never read as commands.
 * returns the exit code, 127 not found, 126 not executable */
static int spawn(char **argv) {
#ifdef _WIN32
    const char *q[160];
    int n = 0;
    for (; argv[n] && n < 159; n++) q[n] = quoted(argv[n]);
    q[n] = NULL;
    intptr_t rc = _spawnvp(_P_WAIT, argv[0], q);
    if (rc == -1) return errno == ENOENT ? 127 : 126;
    return (int)rc;
#else
    pid_t pid = fork();
    if (pid < 0) return 126;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(errno == ENOENT ? 127 : 126);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR) return 1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : (WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 1);
#endif
}

static int split_cc(const char *cc, char **argv, int max) {
    int n = 0;
    if (file_exists(cc)) { argv[n++] = xstrdup(cc); return n; }
    char *p = xstrdup(cc);
    while (n < max) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *stop = *p == '"' ? "\"" : " \t";
        if (*p == '"') p++;
        argv[n++] = p;
        p += strcspn(p, stop);
        if (*p) *p++ = 0;
    }
    return n;
}

/* a leading - or @ would be taken as a compiler option */
static char *as_path(char *p) { return *p == '-' || *p == '@' ? xfmt("./%s", p) : p; }

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) { fclose(f); return 1; } return 0; }

static char *find_runtime(const char *argv0) {
    const char *env = getenv("CODEFUN_HOME");
    char *cand;
    if (env) { cand = xfmt("%s/runtime/codefun_rt.h", env); if (file_exists(cand)) return xfmt("%s/runtime", env); }
    cand = xfmt("%s/codefun_rt.h", CODEFUN_RT_DIR);
    if (file_exists(cand)) return xstrdup(CODEFUN_RT_DIR);
#ifdef _WIN32
    static char self[MAX_PATH + 1];
    DWORD n = GetModuleFileNameA(NULL, self, sizeof self);
    if (n && n < sizeof self) { slashes(self); argv0 = self; }
#endif
    const char *slash = strrchr(argv0, '/');
    if (slash) {
        char *dir = xstrndup(argv0, (size_t)(slash - argv0));
        cand = xfmt("%s/../runtime/codefun_rt.h", dir);
        if (file_exists(cand)) return xfmt("%s/../runtime", dir);
    }
    if (file_exists("runtime/codefun_rt.h")) return "runtime";
    return NULL;
}

static int flush_stdout(void) {
    if (fflush(stdout) == 0 && !ferror(stdout)) return 0;
    fprintf(stderr, "codefun: cannot write to standard output\n");
    return 2;
}

static const char *find_cc(void) {
    const char *e = getenv("CODEFUN_CC");
    if (e && *e) return e;
    e = getenv("CC");
    if (e && *e) return e;
    static const char *cands[] = { "cc", "gcc", "clang", "tcc", NULL };
    for (int i = 0; cands[i]; i++) {
#ifdef _WIN32
        char *cmd = xfmt("where %s >NUL 2>&1", cands[i]);
#else
        char *cmd = xfmt("command -v %s >/dev/null 2>&1", cands[i]);
#endif
        if (system(cmd) == 0) return cands[i];
    }
    return NULL;
}

static void usage(void) {
    fprintf(stderr,
        "CodeFun - safe, fast, easy to learn\n\n"
        "usage:\n"
        "  codefun check  <file.fun>               analyse the whole program, run nothing\n"
        "  codefun run    <file.fun> [options]     analyse, compile natively, run\n"
        "  codefun build  <file.fun> -o <exe>      analyse and compile to a native executable\n"
        "  codefun emit-c <file.fun>               print the generated C code\n\n"
        "options:\n"
        "  --max-mem=MB (512)  --max-stack=FRAMES (20000)  --max-out=MB (64)\n"
        "  --max-cpu=SEC (10)  --max-file=MB (16; 0 = no file writes)\n"
        "  --workers=N                worker threads for `async` tasks (default: one per core)\n"
        "  --allow=fs_read,fs_write,ffi   grant the permissions the program declares\n"
        "  --link-dir=DIR             extra folder to look for `permit ffi` libraries (repeatable)\n"
        "  --leak-check               check that CodeFun-managed heap memory is released\n"
        "  --keep-c                   keep the generated C file\n");
}

#define MAX_LIMIT_MB (INT64_MAX >> 20)

static int64_t parse_limit(const char *s) {
    if (*s < '0' || *s > '9') return -1;
    char *end;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    return *end || errno == ERANGE ? -1 : (int64_t)v;
}

int main(int argc, char **argv) {
    if (argc < 3) { usage(); return 2; }
    const char *cmd = argv[1], *file = argv[2], *outpath = NULL;
    if (file[0] == '-' && !file_exists(file)) {
        fprintf(stderr, "codefun: the file comes before the options, e.g. `codefun %s prog.fun %s`\n", cmd, file);
        return 2;
    }
    int leak = 0, keep = 0, nlinkdirs = 0, workers = 0;
    char *linkdirs[16];
    slashes(argv[2]);
    char *allow = xstrdup("");
    for (int i = 3; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "--max-mem=", 10)) lim.memmb = parse_limit(a + 10);
        else if (!strncmp(a, "--max-stack=", 12)) lim.stack = parse_limit(a + 12);
        else if (!strncmp(a, "--max-out=", 10)) lim.outmb = parse_limit(a + 10);
        else if (!strncmp(a, "--max-cpu=", 10)) lim.cpu = parse_limit(a + 10);
        else if (!strncmp(a, "--max-file=", 11)) lim.filemb = parse_limit(a + 11);
        else if (!strncmp(a, "--allow=", 8)) allow = xfmt("%s,%s,", allow, a + 8);
        else if (!strncmp(a, "--link-dir=", 11)) {
            if (!a[11] || nlinkdirs >= 16) { fprintf(stderr, "codefun: --link-dir needs a folder (at most 16)\n"); return 2; }
            slashes(argv[i]);
            linkdirs[nlinkdirs++] = argv[i] + 11;
        }
        else if (!strncmp(a, "--workers=", 10)) workers = (int)parse_limit(a + 10);
        else if (!strcmp(a, "--leak-check")) leak = 1;
        else if (!strcmp(a, "--keep-c")) keep = 1;
        else if (!strcmp(a, "-o") && i + 1 < argc) { slashes(argv[++i]); outpath = argv[i]; }
        else { fprintf(stderr, "codefun: unknown option `%s`\n", a); usage(); return 2; }
    }
    if (workers != 0 && (workers < 1 || workers > 64)) {
        fprintf(stderr, "codefun: --workers needs a whole number from 1 to 64\n");
        return 2;
    }
    if (workers > 0) {
        char buf[8];
        snprintf(buf, sizeof buf, "%d", workers);
        set_env_var("CODEFUN_WORKERS", buf);
    }
    if (lim.memmb < 1 || lim.stack < 1 || lim.outmb < 1 || lim.cpu < 1 || lim.filemb < 0
        || lim.memmb > MAX_LIMIT_MB || lim.outmb > MAX_LIMIT_MB || lim.filemb > MAX_LIMIT_MB) {
        fprintf(stderr, "codefun: limits must be positive whole numbers (--max-file also accepts 0 = no file writes;\n"
                        "      sizes in MB must not exceed %lld)\n", (long long)MAX_LIMIT_MB);
        return 2;
    }
    int is_check = !strcmp(cmd, "check"), is_run = !strcmp(cmd, "run"), is_build = !strcmp(cmd, "build"), is_emit = !strcmp(cmd, "emit-c");
    if (!is_check && !is_run && !is_build && !is_emit) { usage(); return 2; }

    int nfns = 0;
    if (analyze(file, &nfns)) return 1;
    if (is_check) {
        printf("ok: %d function%s analysed (including unused ones), no problems found\n", nfns, nfns == 1 ? "" : "s");
        return flush_stdout();
    }

    for (int i = 0; i < P.permits.n; i++) {
        const char *k = P.permits.a[i].kind == 0 ? "fs_read" : P.permits.a[i].kind == 1 ? "fs_write" : "ffi";
        char *needle = xfmt("%s,", k);
        char *all = xfmt(",%s", allow);
        if (!strstr(all, xfmt(",%s", needle))) {
            fprintf(stderr, "codefun: the program declares `permit %s \"%s\"` but the permission was not granted.\n"
                            "      re-run with --allow=%s to allow it (everything is denied by default).\n", k, P.permits.a[i].path, k);
            return 3;
        }
    }

    int reach = 0;
    char *gen = gen_c(&reach);
    if (is_emit) { fputs(gen, stdout); return flush_stdout(); }

    char *rt = find_runtime(argv[0]);
    if (!rt) { fprintf(stderr, "codefun: cannot find runtime/codefun_rt.h (set CODEFUN_HOME)\n"); return 2; }
    const char *cc = find_cc();
    if (!cc) { fprintf(stderr, "codefun: no C compiler found (looked for cc, gcc, clang, tcc; set CODEFUN_CC)\n"); return 2; }

    char *exe, *csrc, *tmpdir = NULL;
    if (is_build) {
        if (!outpath) {
            const char *base = strrchr(file, '/');
            base = base ? base + 1 : file;
            char *n = xstrdup(base);
            char *dot = strrchr(n, '.');
            if (dot) *dot = 0;
            outpath = n;
        }
        exe = xstrdup(outpath);
        csrc = xfmt("%s.c", outpath);
#ifdef _WIN32
        const char *leaf = strrchr(exe, '/');
        if (!strchr(leaf ? leaf : exe, '.')) exe = xfmt("%s.exe", exe);
#endif
    } else {
        tmpdir = tmp_dir();
        if (!tmpdir) { fprintf(stderr, "codefun: cannot create a temporary directory\n"); return 2; }
#ifdef _WIN32
        exe = xfmt("%s/prog.exe", tmpdir);
#else
        exe = xfmt("%s/prog", tmpdir);
#endif
        csrc = xfmt("%s/prog.c", tmpdir);
    }
    FILE *f = fopen(csrc, "wb");
    if (!f) { fprintf(stderr, "codefun: cannot write `%s`\n", csrc); return 2; }
    int bad = fputs(gen, f) < 0;
    if (fclose(f) != 0 || bad) {
        fprintf(stderr, "codefun: cannot write `%s`\n", csrc);
        if (tmpdir) { remove(csrc); rmdir(tmpdir); }
        return 2;
    }
    char *args[160];
    int n = split_cc(cc, args, 60);
    if (!n) { fprintf(stderr, "codefun: the C compiler setting is empty\n"); return 2; }
    args[n++] = "-O3";
    args[n++] = "-std=c11";
    args[n++] = "-w";
    args[n++] = xfmt("-I%s", rt);
#ifndef _WIN32
    args[n++] = "-pthread";
#endif
    if (leak) args[n++] = "-DCODEFUN_LEAKCHECK";
    args[n++] = as_path(csrc);
    /* what `permit ffi` names: files next to the program first, then -L folders and -l libraries */
    {
        const char *slash = strrchr(file, '/');
        char *dir = slash ? xstrndup(file, (size_t)(slash - file) + 1) : xstrdup("");
        for (int i = 0; i < P.permits.n; i++) {
            Permit *p = &P.permits.a[i];
            if (p->kind != 2 || p->modi != 0 || ffi_spec_kind(p->path) != 2) continue;
            char *path = xfmt("%s%s", dir, p->path);
            if (!file_exists(path)) {
                fprintf(stderr, "codefun: `permit ffi \"%s\"`: cannot find `%s`\n", p->path, path);
                if (tmpdir && !keep) { remove(csrc); rmdir(tmpdir); }
                return 2;
            }
            args[n++] = as_path(path);
        }
        for (int i = 0; i < nlinkdirs; i++) args[n++] = xfmt("-L%s", linkdirs[i]);
        for (int i = 0; i < P.permits.n; i++) {
            Permit *p = &P.permits.a[i];
            if (p->kind == 2 && p->modi == 0 && ffi_spec_kind(p->path) == 1) args[n++] = xfmt("-l%s", p->path);
        }
    }
    args[n++] = "-o";
    args[n++] = as_path(exe);
#ifdef _WIN32
    args[n++] = "-Wl,--stack,8388608";
#else
    args[n++] = "-lm";
#endif
    args[n] = NULL;
    int rc = spawn(args);
    if (rc) {
        if (rc == 127 || rc == 126) {
            const char *w = getenv("CODEFUN_CC"), *c = getenv("CC");
            const char *var = w && *w ? "CODEFUN_CC" : c && *c ? "CC" : NULL;
            fprintf(stderr, "codefun: cannot run the C compiler `%s`%s%s: %s\n", cc, var ? " set by " : "", var ? var : "",
                    rc == 127 ? "not found" : "not executable");
        } else {
            fprintf(stderr, "codefun: internal error: the C compiler rejected the generated code (command:");
            for (int i = 0; i < n; i++) fprintf(stderr, " %s", args[i]);
            fprintf(stderr, ")\n");
        }
        if (tmpdir && !keep) { remove(csrc); remove(exe); rmdir(tmpdir); }
        return 2;
    }
    if (is_build) {
        if (!keep) remove(csrc);
        printf("built `%s` (%d function%s compiled, unreachable code removed)\n", exe, reach, reach == 1 ? "" : "s");
        return flush_stdout();
    }
    fflush(stdout);
    char *prog[] = { exe, NULL };
    int code = spawn(prog);
    if (keep) fprintf(stderr, "codefun: kept %s\n", csrc);
    else remove(csrc);
    remove(exe);
    rmdir(tmpdir);
    return code;
}
