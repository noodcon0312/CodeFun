#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>

static int w_wide(const char *s, wchar_t *out, int cap) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, cap) > 0;
}
static int w_reserved(const char *s, size_t n) {
    static const char *const dev[] = { "con", "prn", "aux", "nul", "conin$", "conout$" };
    size_t k = 0;
    while (k < n && s[k] != '.') k++;
    while (k && s[k - 1] == ' ') k--;
    for (int i = 0; i < 6; i++)
        if (strlen(dev[i]) == k && !_strnicmp(s, dev[i], k)) return 1;
    return k >= 4 && (!_strnicmp(s, "com", 3) || !_strnicmp(s, "lpt", 3))
        && ((k == 4 && s[3] >= '0' && s[3] <= '9') || (k == 5 && (unsigned char)s[3] == 0xC2));
}
/* windows reads many spellings as the same file, only allow plain ones */
static int w_plain(const char *p) {
    if (strchr(p, '\\')) return 0;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') p += 2;
    if (strchr(p, ':')) return 0;
    while (*p) {
        size_t n = strcspn(p, "/");
        if (n && !(n == 1 && p[0] == '.') && (p[n - 1] == '.' || p[n - 1] == ' ' || w_reserved(p, n))) return 0;
        p += n;
        if (*p) p++;
    }
    return 1;
}
static int w_final(const char *path, char *out, size_t cap) {
    wchar_t w[4096], f[4096];
    if (!w_wide(path, w, 4096)) return 0;
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD n = GetFinalPathNameByHandleW(h, f, 4096, 0);
    CloseHandle(h);
    if (!n || n >= 4096 || !WideCharToMultiByte(CP_UTF8, 0, f, -1, out, (int)cap, NULL, NULL)) return 0;
    for (char *c = out; *c; c++) if (*c == '\\') *c = '/';
    return 1;
}
static int w_present(const char *path) {
    wchar_t w[4096];
    return w_wide(path, w, 4096) && GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES;
}
static int w_join(const char *path, char *out, size_t cap) {
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    char dir[4096], real[4096];
    size_t n = slash ? (size_t)(slash - path) + 1 : 0;
    if (n >= sizeof dir) return 0;
    if (!n) strcpy(dir, ".");
    else { memcpy(dir, path, n); dir[n] = 0; }
    if (!w_final(dir, real, sizeof real)) return 0;
    size_t m = strlen(real);
    int k = snprintf(out, cap, "%s%s%s", real, m && real[m - 1] == '/' ? "" : "/", name);
    return k >= 0 && (size_t)k < cap;
}
static int w_resolve(const char *path, char *out, size_t cap) {
    if (w_final(path, out, cap)) return 1;
    return w_present(path) ? 0 : w_join(path, out, cap);
}
static int w_real_covers(const char *prefix, const char *real) {
    char canon[8192];
    return w_join(prefix, canon, sizeof canon) && w_covers(canon, real);
}

static FILE *w_stream(HANDLE h, int flags, const char *mode) {
    int fd = _open_osfhandle((intptr_t)h, flags);
    if (fd < 0) { CloseHandle(h); return NULL; }
    FILE *f = _fdopen(fd, mode);
    if (!f) _close(fd);
    return f;
}

static DWORD w_cpu_max;
static void w_die(const char *msg, UINT code) {
    DWORD n;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), msg, (DWORD)strlen(msg), &n, NULL);
    TerminateProcess(GetCurrentProcess(), code);
}
static DWORD WINAPI w_watch(LPVOID arg) {
    (void)arg;
    for (;;) {
        FILETIME a, b, k, u;
        Sleep(20);
        if (!GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u)) continue;
        ULONGLONG t = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime)
                    + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
        if (t / 10000000 >= w_cpu_max) w_die("codefun: runtime error: CPU time limit exceeded\n", 124);
    }
    return 0;
}
static LONG WINAPI w_fault(EXCEPTION_POINTERS *e) {
    DWORD c = e->ExceptionRecord->ExceptionCode;
    if (c == EXCEPTION_STACK_OVERFLOW || c == EXCEPTION_ACCESS_VIOLATION)
        w_die("codefun: runtime error: stack exhausted\n", 101);
    return EXCEPTION_CONTINUE_SEARCH;
}
static void w_win_init(int64_t cpu) {
    ULONG room = 1 << 16;
    SetThreadStackGuarantee(&room);
    AddVectoredExceptionHandler(1, w_fault);
    _setmode(1, _O_BINARY);
    if (cpu > 0) {
        w_cpu_max = cpu > 0x7fffffff ? 0x7fffffff : (DWORD)cpu;
        if (!CreateThread(NULL, 0, w_watch, NULL, 0, NULL)) w_die("codefun: runtime error: cannot enforce the CPU limit\n", 101);
    }
}

static FILE *w_open_read(const char *real, const char *shown, int64_t *hint, int32_t loc) {
    wchar_t w[4096];
    DWORD a = w_wide(real, w, 4096) ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) w_panic(loc, "cannot read `%s`: it is a directory", shown);
    HANDLE h = a == INVALID_FILE_ATTRIBUTES ? INVALID_HANDLE_VALUE
             : CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileType(h) != FILE_TYPE_DISK) w_panic(loc, "cannot read `%s`: not a regular file", shown);
    LARGE_INTEGER n;
    if (GetFileSizeEx(h, &n)) *hint = n.QuadPart;
    return w_stream(h, _O_RDONLY | _O_BINARY, "rb");
}
static int w_put(FILE *f, const w_str *data, int sync);
static void w_replace(const char *real, const char *shown, const w_str *data, int32_t loc) {
    wchar_t w[4096], t[4096];
    char tmp[8300];
    if (!w_wide(real, w, 4096)) w_panic(loc, "cannot open `%s` for writing", shown);
    DWORD a = GetFileAttributesW(w);
    if (a != INVALID_FILE_ATTRIBUTES) {
        if (a & FILE_ATTRIBUTE_DIRECTORY) w_panic(loc, "cannot write `%s`: it is a directory", shown);
        if (a & FILE_ATTRIBUTE_READONLY) w_panic(loc, "cannot open `%s` for writing", shown);
    }
    const char *slash = strrchr(real, '/');
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 100 && h == INVALID_HANDLE_VALUE; i++) {
        snprintf(tmp, sizeof tmp, "%.*s.codefun-%lu-%d", slash ? (int)(slash - real + 1) : 0, real, GetCurrentProcessId(), i);
        if (!w_wide(tmp, t, 4096)) break;
        h = CreateFileW(t, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
    }
    FILE *f = h == INVALID_HANDLE_VALUE ? NULL : w_stream(h, _O_WRONLY | _O_BINARY, "wb");
    if (!f) w_panic(loc, "cannot open `%s` for writing", shown);
    int err = w_put(f, data, 1);
    if (!err && !MoveFileExW(t, w, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) err = EACCES;
    if (err) { DeleteFileW(t); w_panic(loc, "cannot write `%s`: %s", shown, strerror(err)); }
}
