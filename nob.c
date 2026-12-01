#define NOB_IMPLEMENTATION
#include "nob.h"

#ifdef _WIN32
#  define EXE_EXT ".exe"
#  define PATH_SEP "\\"
#else
#  define EXE_EXT ""
#  define PATH_SEP "/"
#endif

static const char *compiler_sources[] = {
    "src/main.cpp",
    "src/lexer_parser.cpp",
    "src/passes.cpp",
    "src/arc_pass.cpp",
    "src/codegen_c.cpp",
};

static bool build_compiler(const char *out_bin) {
    Nob_Cmd cmd = {0};
#ifdef _MSC_VER
    nob_cmd_append(&cmd, "cl", "/nologo", "/EHsc", "/std:c++17", "/O2", "/W3", "/Icompiler");
    for (size_t i = 0; i < NOB_ARRAY_LEN(compiler_sources); ++i) {
        nob_da_append(&cmd, compiler_sources[i]);
    }
    nob_cmd_append(&cmd, nob_temp_sprintf("/Fe:%s", out_bin));
#else
    nob_cmd_append(&cmd, "g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Iinclude", "-o", out_bin);
    for (size_t i = 0; i < NOB_ARRAY_LEN(compiler_sources); ++i) {
        nob_da_append(&cmd, compiler_sources[i]);
    }
#endif
    bool ok = nob_cmd_run_sync_and_reset(&cmd);
    nob_da_free(&cmd);
    return ok;
}

static bool compile_c_file(const char *c_path, const char *bin_path) {
    Nob_Cmd cmd = {0};
#ifdef _MSC_VER
    nob_cmd_append(&cmd, "cl", "/nologo", "/std:c11", "/O2", "/Iruntime", c_path, nob_temp_sprintf("/Fe:%s", bin_path));
#else
    nob_cmd_append(&cmd, "gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Iinclude", "-Wno-unused-label", "-Wno-unused-variable", "-Iruntime", "-o", bin_path, c_path);
#endif
    bool ok = nob_cmd_run_sync_and_reset(&cmd);
    nob_da_free(&cmd);
    return ok;
}

static int compare_cstrs(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static bool run_tests(const char *arcir_bin) {
    if (!nob_mkdir_if_not_exists("build/tests")) return false;

    Nob_File_Paths files = {0};
    if (!nob_read_entire_dir("tests", &files)) return false;
    qsort(files.items, files.count, sizeof(files.items[0]), compare_cstrs);

    size_t total = 0;
    size_t passed = 0;

    for (size_t i = 0; i < files.count; ++i) {
        const char *name = files.items[i];
        size_t len = strlen(name);
        if (len < 7 || strcmp(name + len - 6, ".arcir") != 0) continue;

        total++;
        char *stem = nob_temp_strdup(name);
        stem[len - 6] = '\0';

        const char *ir_path  = nob_temp_sprintf("tests" PATH_SEP "%s", name);
        const char *c_path   = nob_temp_sprintf("build" PATH_SEP "tests" PATH_SEP "%s.c", stem);
        const char *bin_path = nob_temp_sprintf("build" PATH_SEP "tests" PATH_SEP "%s" EXE_EXT, stem);

        nob_log(NOB_INFO, "=== Test %zu: %s ===", total, name);

        Nob_Cmd c_cmd = {0};
        nob_cmd_append(&c_cmd, arcir_bin, ir_path, "-o", c_path);
        if (!nob_cmd_run_sync_and_reset(&c_cmd)) {
            nob_log(NOB_ERROR, "FAIL (IR -> C): %s", name);
            nob_da_free(&c_cmd);
            continue;
        }
        nob_da_free(&c_cmd);

        if (!compile_c_file(c_path, bin_path)) {
            nob_log(NOB_ERROR, "FAIL (C -> Native): %s", name);
            continue;
        }

        Nob_Cmd run_cmd = {0};
#ifdef _WIN32
        nob_cmd_append(&run_cmd, bin_path);
#else
        nob_cmd_append(&run_cmd, nob_temp_sprintf("./%s", bin_path));
#endif
        if (!nob_cmd_run_sync_and_reset(&run_cmd)) {
            nob_log(NOB_ERROR, "FAIL (Runtime): %s", name);
            nob_da_free(&run_cmd);
            continue;
        }
        nob_da_free(&run_cmd);

        nob_log(NOB_INFO, "PASS: %s", name);
        passed++;
    }

    nob_da_free(&files);
    nob_temp_reset();
    nob_log(NOB_INFO, "Test Summary: %zu / %zu passed", passed, total);
    return passed == total && total > 0;
}

int main(int argc, char **argv) {
    NOB_GO_REBUILD_URSELF(argc, argv);

    const char *program = nob_shift_args(&argc, &argv);
    const char *subcmd = argc > 0 ? nob_shift_args(&argc, &argv) : "build";
    (void)program;

    if (strcmp(subcmd, "clean") == 0) {
        nob_log(NOB_INFO, "Cleaning build artifacts...");
#ifdef _WIN32
        Nob_Cmd cmd = {0};
        nob_cmd_append(&cmd, "cmd", "/c", "if exist build rmdir /s /q build");
        nob_cmd_run_sync_and_reset(&cmd);
        nob_da_free(&cmd);
#else
        Nob_Cmd cmd = {0};
        nob_cmd_append(&cmd, "rm", "-rf", "build");
        nob_cmd_run_sync_and_reset(&cmd);
        nob_da_free(&cmd);
#endif
        return 0;
    }

    if (!nob_mkdir_if_not_exists("build")) return 1;

    const char *arcir_bin = "build" PATH_SEP "arcir" EXE_EXT;
    if (!build_compiler(arcir_bin)) {
        nob_log(NOB_ERROR, "Failed to build arcir compiler");
        return 1;
    }

    if (strcmp(subcmd, "test") == 0) {
        if (!run_tests(arcir_bin)) return 1;
    } else if (strcmp(subcmd, "compile") == 0) {
        if (argc < 2) {
            nob_log(NOB_ERROR, "Usage: nob compile <input.arcir> <output.c>");
            return 1;
        }
        const char *in_ir = nob_shift_args(&argc, &argv);
        const char *out_c = nob_shift_args(&argc, &argv);
        Nob_Cmd cmd = {0};
        nob_cmd_append(&cmd, arcir_bin, in_ir, "-o", out_c);
        bool ok = nob_cmd_run_sync_and_reset(&cmd);
        nob_da_free(&cmd);
        if (!ok) return 1;
    } else if (strcmp(subcmd, "build") != 0) {
        nob_log(NOB_ERROR, "Unknown command: %s (expected build | test | compile | clean)", subcmd);
        return 1;
    }

    return 0;
}
