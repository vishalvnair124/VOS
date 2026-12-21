#define _DEFAULT_SOURCE
#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

void arena_init(Arena *a, size_t cap) {
    void *mem = mmap(NULL, cap, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap failed"); exit(1); }
    a->base = (uint8_t *)mem; a->used = 0; a->cap = cap;
}

void *arena_alloc(Arena *a, size_t size) {
    size = (size + 7) & ~(size_t)7;
    if (a->used + size > a->cap) { fprintf(stderr, "error: arena out of memory\n"); exit(1); }
    void *p = a->base + a->used; a->used += size; return p;
}

char *read_file(Arena *a, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); exit(1); }
    char *buf = (char *)arena_alloc(a, (size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    buf[got] = '\0'; fclose(f); return buf;
}

