/* what uam expects of a POSIX libc, for the PC tool only */
#pragma once
#include <stdlib.h>
#include <string.h>
#include <errno.h>
static inline int posix_memalign(void **p, size_t a, size_t n) { (void)a; *p = malloc(n); return *p ? 0 : ENOMEM; }
#ifdef __cplusplus
static inline char *strchrnul(const char *s, int c) { while (*s && *s != (char)c) ++s; return (char *)s; }
#else
static inline char *strchrnul(const char *s, int c) { while (*s && *s != (char)c) ++s; return (char *)s; }
#endif
#define strndup uam_strndup
/* Mesa frees some of its aligned blocks with free() */
#include <malloc.h>
#define _aligned_malloc(n, a) malloc(n)
#define _aligned_realloc(p, n, a) realloc(p, n)
#define _aligned_free(p) free(p)
