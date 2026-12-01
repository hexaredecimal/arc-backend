#ifndef ARC_RT_H_
#define ARC_RT_H_

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ArcDestroyFn)(void *obj);

typedef struct ArcTypeInfo {
    const char *name;
    ArcDestroyFn destroy;
} ArcTypeInfo;

typedef struct ArcHeader {
    int64_t rc;
    const ArcTypeInfo *type;
} ArcHeader;

typedef struct ArcStats {
    int64_t allocs;
    int64_t frees;
    int64_t retains;
    int64_t releases;
    int64_t live_objects;
} ArcStats;

static ArcStats g_arc_stats = {0, 0, 0, 0, 0};

static inline void *arc_alloc(size_t total_size, const ArcTypeInfo *type) {
    ArcHeader *hdr = (ArcHeader *)calloc(1, total_size);
    if (!hdr) {
        fprintf(stderr, "arc_rt: out of memory allocating %zu bytes for %s\n",
                total_size, type ? type->name : "<unknown>");
        exit(1);
    }
    hdr->rc = 1;
    hdr->type = type;
    g_arc_stats.allocs++;
    g_arc_stats.live_objects++;
    return (void *)hdr;
}

static inline void *arc_retain(void *ptr) {
    if (!ptr) return NULL;
    ArcHeader *hdr = (ArcHeader *)ptr;
    hdr->rc++;
    g_arc_stats.retains++;
    return ptr;
}

static inline void arc_release(void *ptr) {
    if (!ptr) return;
    ArcHeader *hdr = (ArcHeader *)ptr;
    g_arc_stats.releases++;
    hdr->rc--;
    if (hdr->rc == 0) {
        if (hdr->type && hdr->type->destroy) {
            hdr->type->destroy(ptr);
        }
        g_arc_stats.frees++;
        g_arc_stats.live_objects--;
        free(ptr);
    } else if (hdr->rc < 0) {
        fprintf(stderr, "arc_rt: FATAL double-release on %s (rc=%lld)\n",
                hdr->type ? hdr->type->name : "<unknown>", (long long)hdr->rc);
        exit(2);
    }
}

/* Built-in ARC String */
typedef struct ArcStr {
    ArcHeader hdr;
    size_t len;
    char data[1];
} ArcStr;

static const ArcTypeInfo ARC_STR_TYPE = {"str", NULL};

static inline ArcStr *arc_str_from_cstr(const char *cstr) {
    if (!cstr) cstr = "";
    size_t len = strlen(cstr);
    ArcStr *s = (ArcStr *)arc_alloc(sizeof(ArcStr) + len, &ARC_STR_TYPE);
    s->len = len;
    memcpy(s->data, cstr, len + 1);
    return s;
}

static inline ArcStr *arc_str_concat(ArcStr *a, ArcStr *b) {
    const char *sa = a ? a->data : "";
    size_t la = a ? a->len : 0;
    const char *sb = b ? b->data : "";
    size_t lb = b ? b->len : 0;
    ArcStr *res = (ArcStr *)arc_alloc(sizeof(ArcStr) + la + lb, &ARC_STR_TYPE);
    res->len = la + lb;
    memcpy(res->data, sa, la);
    memcpy(res->data + la, sb, lb);
    res->data[la + lb] = '\0';
    return res;
}

static inline int64_t arc_str_len(ArcStr *s) {
    return s ? (int64_t)s->len : 0;
}

static inline bool arc_str_eq(ArcStr *a, ArcStr *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    if (a->len != b->len) return false;
    return memcmp(a->data, b->data, a->len) == 0;
}

/* Closure fat-pointer representation */
typedef struct ArcClosure {
    void *fn;
    void *env; /* ARC-managed heap environment (NULL for non-capturing closures) */
} ArcClosure;

static inline ArcClosure arc_closure_retain(ArcClosure c) {
    if (c.env) arc_retain(c.env);
    return c;
}

static inline void arc_closure_release(ArcClosure c) {
    if (c.env) arc_release(c.env);
}

/* Standard runtime printing & assertions */
static inline void arc_print_i64(int64_t v) {
    printf("%lld\n", (long long)v);
}

static inline void arc_print_f64(double v) {
    printf("%.6g\n", v);
}

static inline void arc_print_bool(bool v) {
    printf("%s\n", v ? "true" : "false");
}

static inline void arc_print_str(ArcStr *s) {
    printf("%s\n", s ? s->data : "<null>");
}

static inline void arc_assert_eq_i64(int64_t actual, int64_t expected) {
    if (actual != expected) {
        fprintf(stderr, "ASSERTION FAILED: got %lld, expected %lld\n",
                (long long)actual, (long long)expected);
        exit(3);
    }
}

static inline void arc_assert_true(bool cond) {
    if (!cond) {
        fprintf(stderr, "ASSERTION FAILED: expected true\n");
        exit(3);
    }
}

static inline ArcStats arc_rt_get_stats(void) {
    return g_arc_stats;
}

static inline int arc_rt_verify_no_leaks(void) {
    if (g_arc_stats.live_objects != 0) {
        fprintf(stderr,
                "ARC LEAK DETECTED: live_objects=%lld (allocs=%lld, frees=%lld, retains=%lld, releases=%lld)\n",
                (long long)g_arc_stats.live_objects,
                (long long)g_arc_stats.allocs,
                (long long)g_arc_stats.frees,
                (long long)g_arc_stats.retains,
                (long long)g_arc_stats.releases);
        return 1;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* ARC_RT_H_ */
