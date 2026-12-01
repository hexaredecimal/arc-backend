/*
 * nob.h - Single-header C build library (NoBuild style)
 * Supports POSIX (Linux, macOS) and Windows (MSVC, MinGW, Clang).
 *
 * Usage:
 *   #define NOB_IMPLEMENTATION
 *   #include "nob.h"
 */

#ifndef NOB_H_
#define NOB_H_

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#  include <io.h>
#  define NOB_PATH_SEP "\\"
#else
#  include <dirent.h>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  define NOB_PATH_SEP "/"
#endif

#define NOB_ARRAY_LEN(arr) (sizeof(arr) / sizeof((arr)[0]))
#define NOB_DA_INIT_CAP 64

#define nob_da_append(da, item)                                                          \
    do {                                                                                 \
        if ((da)->count >= (da)->capacity) {                                             \
            size_t new_cap = (da)->capacity == 0 ? NOB_DA_INIT_CAP : (da)->capacity * 2; \
            void *new_items = realloc((da)->items, new_cap * sizeof(*(da)->items));      \
            assert(new_items != NULL && "Buy more RAM");                                 \
            (da)->items = new_items;                                                     \
            (da)->capacity = new_cap;                                                    \
        }                                                                                \
        (da)->items[(da)->count++] = (item);                                             \
    } while (0)

#define nob_da_append_many(da, new_items, new_items_count)                                    \
    do {                                                                                      \
        if ((da)->count + (new_items_count) > (da)->capacity) {                               \
            size_t new_cap = (da)->capacity == 0 ? NOB_DA_INIT_CAP : (da)->capacity;          \
            while ((da)->count + (new_items_count) > new_cap) new_cap *= 2;                   \
            void *buf = realloc((da)->items, new_cap * sizeof(*(da)->items));                 \
            assert(buf != NULL && "Buy more RAM");                                            \
            (da)->items = buf;                                                                \
            (da)->capacity = new_cap;                                                         \
        }                                                                                     \
        memcpy((da)->items + (da)->count, (new_items), (new_items_count) * sizeof(*(da)->items)); \
        (da)->count += (new_items_count);                                                     \
    } while (0)

#define nob_da_free(da) do { free((da)->items); (da)->items = NULL; (da)->count = 0; (da)->capacity = 0; } while (0)

typedef enum {
    NOB_INFO,
    NOB_WARNING,
    NOB_ERROR,
} Nob_Log_Level;

typedef struct {
    char *items;
    size_t count;
    size_t capacity;
} Nob_String_Builder;

typedef struct {
    const char **items;
    size_t count;
    size_t capacity;
} Nob_File_Paths;

typedef struct {
    const char **items;
    size_t count;
    size_t capacity;
} Nob_Cmd;

#ifdef _WIN32
typedef HANDLE Nob_Proc;
#define NOB_INVALID_PROC INVALID_HANDLE_VALUE
#else
typedef int Nob_Proc;
#define NOB_INVALID_PROC (-1)
#endif

void nob_log(Nob_Log_Level level, const char *fmt, ...);
void nob_sb_append_cstr(Nob_String_Builder *sb, const char *cstr);
void nob_sb_append_buf(Nob_String_Builder *sb, const char *data, size_t size);
void nob_sb_append_null(Nob_String_Builder *sb);
void nob_sb_free(Nob_String_Builder *sb);

void nob_cmd_append_impl(Nob_Cmd *cmd, ...);
#define nob_cmd_append(cmd, ...) nob_cmd_append_impl(cmd, __VA_ARGS__, NULL)
void nob_cmd_render(Nob_Cmd cmd, Nob_String_Builder *render);
Nob_Proc nob_cmd_run_async(Nob_Cmd cmd);
bool nob_proc_wait(Nob_Proc proc);
bool nob_cmd_run_sync(Nob_Cmd cmd);
bool nob_cmd_run_sync_and_reset(Nob_Cmd *cmd);

bool nob_mkdir_if_not_exists(const char *path);
bool nob_file_exists(const char *path);
bool nob_read_entire_dir(const char *parent, Nob_File_Paths *children);
bool nob_read_entire_file(const char *path, Nob_String_Builder *sb);
bool nob_write_entire_file(const char *path, const void *data, size_t size);
int nob_needs_rebuild(const char *output_path, const char **input_paths, size_t input_paths_count);
int nob_needs_rebuild1(const char *output_path, const char *input_path);
bool nob_rename(const char *old_path, const char *new_path);
bool nob_delete_file(const char *path);

const char *nob_shift_args(int *argc, char ***argv);
char *nob_temp_strdup(const char *cstr);
char *nob_temp_sprintf(const char *fmt, ...);
void nob_temp_reset(void);

#ifndef NOB_NO_GO_REBUILD_URSELF
void nob_go_rebuild_urself_impl(int argc, char **argv, const char *source_path, ...);
#define NOB_GO_REBUILD_URSELF(argc, argv) nob_go_rebuild_urself_impl((argc), (argv), __FILE__, NULL)
#endif

#endif // NOB_H_

#ifdef NOB_IMPLEMENTATION

#define NOB_TEMP_CAP (4 * 1024 * 1024)
static char nob_temp_buf[NOB_TEMP_CAP];
static size_t nob_temp_size = 0;

void *nob_temp_alloc(size_t size) {
    size = (size + 7) & ~(size_t)7;
    if (nob_temp_size + size > NOB_TEMP_CAP) {
        nob_temp_size = 0;
    }
    void *ptr = &nob_temp_buf[nob_temp_size];
    nob_temp_size += size;
    return ptr;
}

char *nob_temp_strdup(const char *cstr) {
    size_t n = strlen(cstr);
    char *dup = (char *)nob_temp_alloc(n + 1);
    memcpy(dup, cstr, n + 1);
    return dup;
}

char *nob_temp_sprintf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    assert(n >= 0);
    char *result = (char *)nob_temp_alloc((size_t)n + 1);
    va_start(args, fmt);
    vsnprintf(result, (size_t)n + 1, fmt, args);
    va_end(args);
    return result;
}

void nob_temp_reset(void) {
    nob_temp_size = 0;
}

void nob_log(Nob_Log_Level level, const char *fmt, ...) {
    switch (level) {
        case NOB_INFO:    fprintf(stderr, "[INFO] "); break;
        case NOB_WARNING: fprintf(stderr, "[WARN] "); break;
        case NOB_ERROR:   fprintf(stderr, "[ERROR] "); break;
    }
    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fprintf(stderr, "\n");
}

void nob_sb_append_buf(Nob_String_Builder *sb, const char *data, size_t size) {
    nob_da_append_many(sb, data, size);
}

void nob_sb_append_cstr(Nob_String_Builder *sb, const char *cstr) {
    nob_sb_append_buf(sb, cstr, strlen(cstr));
}

void nob_sb_append_null(Nob_String_Builder *sb) {
    nob_da_append(sb, '\0');
}

void nob_sb_free(Nob_String_Builder *sb) {
    nob_da_free(sb);
}

void nob_cmd_append_impl(Nob_Cmd *cmd, ...) {
    va_list args;
    va_start(args, cmd);
    const char *arg = va_arg(args, const char *);
    while (arg != NULL) {
        nob_da_append(cmd, arg);
        arg = va_arg(args, const char *);
    }
    va_end(args);
}

void nob_cmd_render(Nob_Cmd cmd, Nob_String_Builder *render) {
    for (size_t i = 0; i < cmd.count; ++i) {
        const char *arg = cmd.items[i];
        if (i > 0) nob_sb_append_cstr(render, " ");
        bool needs_quotes = (strchr(arg, ' ') != NULL) || (strchr(arg, '\t') != NULL) || (arg[0] == '\0');
        if (needs_quotes) nob_sb_append_cstr(render, "\"");
        nob_sb_append_cstr(render, arg);
        if (needs_quotes) nob_sb_append_cstr(render, "\"");
    }
}

#ifdef _WIN32

static void nob_win32_quote_arg(Nob_String_Builder *sb, const char *arg) {
    bool needs_quotes = (arg[0] == '\0') || (strpbrk(arg, " \t\n\v\"") != NULL);
    if (!needs_quotes) {
        nob_sb_append_cstr(sb, arg);
        return;
    }
    nob_sb_append_cstr(sb, "\"");
    for (const char *p = arg; *p; ++p) {
        size_t backslashes = 0;
        while (*p == '\\') {
            backslashes++;
            p++;
        }
        if (*p == '\0') {
            for (size_t i = 0; i < backslashes * 2; ++i) nob_sb_append_cstr(sb, "\\");
            break;
        } else if (*p == '"') {
            for (size_t i = 0; i < backslashes * 2 + 1; ++i) nob_sb_append_cstr(sb, "\\");
            nob_sb_append_cstr(sb, "\"");
        } else {
            for (size_t i = 0; i < backslashes; ++i) nob_sb_append_cstr(sb, "\\");
            nob_da_append(sb, *p);
        }
    }
    nob_sb_append_cstr(sb, "\"");
}

Nob_Proc nob_cmd_run_async(Nob_Cmd cmd) {
    if (cmd.count < 1) {
        nob_log(NOB_ERROR, "Could not run empty command");
        return NOB_INVALID_PROC;
    }
    Nob_String_Builder sb = {0};
    nob_cmd_render(cmd, &sb);
    nob_sb_append_null(&sb);
    nob_log(NOB_INFO, "CMD: %s", sb.items);
    nob_sb_free(&sb);

    Nob_String_Builder cmdline = {0};
    for (size_t i = 0; i < cmd.count; ++i) {
        if (i > 0) nob_sb_append_cstr(&cmdline, " ");
        nob_win32_quote_arg(&cmdline, cmd.items[i]);
    }
    nob_sb_append_null(&cmdline);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.dwFlags |= STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    BOOL ok = CreateProcessA(NULL, cmdline.items, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    nob_sb_free(&cmdline);
    if (!ok) {
        nob_log(NOB_ERROR, "CreateProcessA failed (%lu)", GetLastError());
        return NOB_INVALID_PROC;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

bool nob_proc_wait(Nob_Proc proc) {
    if (proc == NOB_INVALID_PROC) return false;
    DWORD result = WaitForSingleObject(proc, INFINITE);
    if (result == WAIT_FAILED) {
        nob_log(NOB_ERROR, "WaitForSingleObject failed (%lu)", GetLastError());
        CloseHandle(proc);
        return false;
    }
    DWORD exit_status = 1;
    if (!GetExitCodeProcess(proc, &exit_status)) {
        nob_log(NOB_ERROR, "GetExitCodeProcess failed (%lu)", GetLastError());
        CloseHandle(proc);
        return false;
    }
    CloseHandle(proc);
    if (exit_status != 0) {
        nob_log(NOB_ERROR, "Command exited with exit code %lu", exit_status);
        return false;
    }
    return true;
}

bool nob_mkdir_if_not_exists(const char *path) {
    if (CreateDirectoryA(path, NULL)) {
        nob_log(NOB_INFO, "Created directory `%s`", path);
        return true;
    }
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) return true;
    nob_log(NOB_ERROR, "Could not create directory `%s`: %lu", path, err);
    return false;
}

bool nob_file_exists(const char *path) {
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES;
}

bool nob_read_entire_dir(const char *parent, Nob_File_Paths *children) {
    char *pattern = nob_temp_sprintf("%s\\*", parent);
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        nob_log(NOB_ERROR, "Could not open directory `%s`", parent);
        return false;
    }
    do {
        if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0) {
            nob_da_append(children, nob_temp_strdup(fd.cFileName));
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
    return true;
}

static bool nob_get_file_mtime_win32(const char *path, ULARGE_INTEGER *out) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &data)) return false;
    out->LowPart = data.ftLastWriteTime.dwLowDateTime;
    out->HighPart = data.ftLastWriteTime.dwHighDateTime;
    return true;
}

int nob_needs_rebuild(const char *output_path, const char **input_paths, size_t input_paths_count) {
    ULARGE_INTEGER out_time;
    if (!nob_get_file_mtime_win32(output_path, &out_time)) return 1;
    for (size_t i = 0; i < input_paths_count; ++i) {
        ULARGE_INTEGER in_time;
        if (!nob_get_file_mtime_win32(input_paths[i], &in_time)) {
            nob_log(NOB_ERROR, "Could not stat `%s`", input_paths[i]);
            return -1;
        }
        if (in_time.QuadPart > out_time.QuadPart) return 1;
    }
    return 0;
}

bool nob_rename(const char *old_path, const char *new_path) {
    if (!MoveFileExA(old_path, new_path, MOVEFILE_REPLACE_EXISTING)) {
        nob_log(NOB_ERROR, "Could not rename `%s` to `%s`", old_path, new_path);
        return false;
    }
    return true;
}

bool nob_delete_file(const char *path) {
    if (!DeleteFileA(path)) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) return true;
        nob_log(NOB_ERROR, "Could not delete `%s` (%lu)", path, err);
        return false;
    }
    return true;
}

#else // POSIX

Nob_Proc nob_cmd_run_async(Nob_Cmd cmd) {
    if (cmd.count < 1) {
        nob_log(NOB_ERROR, "Could not run empty command");
        return NOB_INVALID_PROC;
    }
    Nob_String_Builder sb = {0};
    nob_cmd_render(cmd, &sb);
    nob_sb_append_null(&sb);
    nob_log(NOB_INFO, "CMD: %s", sb.items);
    nob_sb_free(&sb);

    pid_t cpid = fork();
    if (cpid < 0) {
        nob_log(NOB_ERROR, "Could not fork child process: %s", strerror(errno));
        return NOB_INVALID_PROC;
    }
    if (cpid == 0) {
        Nob_Cmd cmd_null = {0};
        nob_da_append_many(&cmd_null, cmd.items, cmd.count);
        nob_da_append(&cmd_null, NULL);
        if (execvp(cmd.items[0], (char *const *)cmd_null.items) < 0) {
            nob_log(NOB_ERROR, "Could not exec `%s`: %s", cmd.items[0], strerror(errno));
            _exit(127);
        }
    }
    return cpid;
}

bool nob_proc_wait(Nob_Proc proc) {
    if (proc == NOB_INVALID_PROC) return false;
    for (;;) {
        int wstatus = 0;
        if (waitpid(proc, &wstatus, 0) < 0) {
            nob_log(NOB_ERROR, "waitpid failed: %s", strerror(errno));
            return false;
        }
        if (WIFEXITED(wstatus)) {
            int exit_status = WEXITSTATUS(wstatus);
            if (exit_status != 0) {
                nob_log(NOB_ERROR, "Command exited with exit code %d", exit_status);
                return false;
            }
            return true;
        }
        if (WIFSIGNALED(wstatus)) {
            nob_log(NOB_ERROR, "Command terminated by signal %d", WTERMSIG(wstatus));
            return false;
        }
    }
}

bool nob_mkdir_if_not_exists(const char *path) {
    int result = mkdir(path, 0755);
    if (result < 0) {
        if (errno == EEXIST) return true;
        nob_log(NOB_ERROR, "Could not create directory `%s`: %s", path, strerror(errno));
        return false;
    }
    nob_log(NOB_INFO, "Created directory `%s`", path);
    return true;
}

bool nob_file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

bool nob_read_entire_dir(const char *parent, Nob_File_Paths *children) {
    DIR *dir = opendir(parent);
    if (!dir) {
        nob_log(NOB_ERROR, "Could not open directory `%s`: %s", parent, strerror(errno));
        return false;
    }
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            nob_da_append(children, nob_temp_strdup(ent->d_name));
        }
    }
    closedir(dir);
    return true;
}

int nob_needs_rebuild(const char *output_path, const char **input_paths, size_t input_paths_count) {
    struct stat st_out;
    if (stat(output_path, &st_out) < 0) {
        if (errno == ENOENT) return 1;
        nob_log(NOB_ERROR, "Could not stat `%s`: %s", output_path, strerror(errno));
        return -1;
    }
    for (size_t i = 0; i < input_paths_count; ++i) {
        struct stat st_in;
        if (stat(input_paths[i], &st_in) < 0) {
            nob_log(NOB_ERROR, "Could not stat `%s`: %s", input_paths[i], strerror(errno));
            return -1;
        }
        if (st_in.st_mtime > st_out.st_mtime) return 1;
    }
    return 0;
}

bool nob_rename(const char *old_path, const char *new_path) {
    if (rename(old_path, new_path) < 0) {
        nob_log(NOB_ERROR, "Could not rename `%s` to `%s`: %s", old_path, new_path, strerror(errno));
        return false;
    }
    return true;
}

bool nob_delete_file(const char *path) {
    if (unlink(path) < 0) {
        if (errno == ENOENT) return true;
        nob_log(NOB_ERROR, "Could not delete `%s`: %s", path, strerror(errno));
        return false;
    }
    return true;
}

#endif // _WIN32

bool nob_cmd_run_sync(Nob_Cmd cmd) {
    Nob_Proc p = nob_cmd_run_async(cmd);
    if (p == NOB_INVALID_PROC) return false;
    return nob_proc_wait(p);
}

bool nob_cmd_run_sync_and_reset(Nob_Cmd *cmd) {
    bool ok = nob_cmd_run_sync(*cmd);
    cmd->count = 0;
    return ok;
}

int nob_needs_rebuild1(const char *output_path, const char *input_path) {
    return nob_needs_rebuild(output_path, &input_path, 1);
}

bool nob_read_entire_file(const char *path, Nob_String_Builder *sb) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        nob_log(NOB_ERROR, "Could not open `%s`: %s", path, strerror(errno));
        return false;
    }
    if (fseek(f, 0, SEEK_END) < 0) { fclose(f); return false; }
    long m = ftell(f);
    if (m < 0) { fclose(f); return false; }
    if (fseek(f, 0, SEEK_SET) < 0) { fclose(f); return false; }
    size_t new_count = sb->count + (size_t)m;
    if (new_count > sb->capacity) {
        size_t new_cap = new_count + 1;
        char *buf = (char *)realloc(sb->items, new_cap);
        assert(buf != NULL);
        sb->items = buf;
        sb->capacity = new_cap;
    }
    size_t n = fread(sb->items + sb->count, 1, (size_t)m, f);
    sb->count += n;
    fclose(f);
    return n == (size_t)m;
}

bool nob_write_entire_file(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        nob_log(NOB_ERROR, "Could not open `%s` for writing: %s", path, strerror(errno));
        return false;
    }
    size_t n = fwrite(data, 1, size, f);
    fclose(f);
    return n == size;
}

const char *nob_shift_args(int *argc, char ***argv) {
    assert(*argc > 0);
    const char *result = **argv;
    (*argv) += 1;
    (*argc) -= 1;
    return result;
}

#ifndef NOB_NO_GO_REBUILD_URSELF
void nob_go_rebuild_urself_impl(int argc, char **argv, const char *source_path, ...) {
    assert(argc > 0);
    const char *binary_path = argv[0];

    Nob_File_Paths sources = {0};
    nob_da_append(&sources, source_path);
    va_list args;
    va_start(args, source_path);
    const char *extra = va_arg(args, const char *);
    while (extra != NULL) {
        nob_da_append(&sources, extra);
        extra = va_arg(args, const char *);
    }
    va_end(args);

    int rebuild = nob_needs_rebuild(binary_path, sources.items, sources.count);
    nob_da_free(&sources);
    if (rebuild < 0) exit(1);
    if (rebuild == 0) return;

    const char *old_binary = nob_temp_sprintf("%s.old", binary_path);
    if (!nob_rename(binary_path, old_binary)) exit(1);

    Nob_Cmd cmd = {0};
#ifdef _MSC_VER
    nob_cmd_append(&cmd, "cl", "/nologo", "/W3", source_path, nob_temp_sprintf("/Fe:%s", binary_path));
#elif defined(_WIN32)
    nob_cmd_append(&cmd, "gcc", "-Wall", "-Wextra", "-o", binary_path, source_path);
#else
    nob_cmd_append(&cmd, "cc", "-Wall", "-Wextra", "-o", binary_path, source_path);
#endif
    if (!nob_cmd_run_sync(cmd)) {
        nob_rename(old_binary, binary_path);
        exit(1);
    }
    nob_da_free(&cmd);
    nob_delete_file(old_binary);

    Nob_Cmd rerun = {0};
    for (int i = 0; i < argc; ++i) nob_da_append(&rerun, argv[i]);
    if (!nob_cmd_run_sync(rerun)) exit(1);
    exit(0);
}
#endif

#endif // NOB_IMPLEMENTATION
