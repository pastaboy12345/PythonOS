#include "libc.h"

size_t kstrlen(const char *s) {
    size_t len = 0;
    while (s[len] != '\0') {
        len++;
    }
    return len;
}

int kstrcmp(const char *a, const char *b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return (unsigned char)a[i] - (unsigned char)b[i];
        }
        i++;
    }
    return (unsigned char)a[i] - (unsigned char)b[i];
}

int kstrncmp(const char *a, const char *b, size_t n) {
    size_t i = 0;
    while (i < n && a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return (unsigned char)a[i] - (unsigned char)b[i];
        }
        i++;
    }
    if (i == n) {
        return 0;
    }
    return (unsigned char)a[i] - (unsigned char)b[i];
}

int kisdigit(char c) {
    return c >= '0' && c <= '9';
}

int kisspace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

void *kmemset(void *dst, int value, size_t n) {
    unsigned char *out = (unsigned char *)dst;
    for (size_t i = 0; i < n; i++) {
        out[i] = (unsigned char)value;
    }
    return dst;
}

#define MALLOC_HEAP_BYTES (8 * 1024 * 1024)

static unsigned char malloc_heap[MALLOC_HEAP_BYTES];
static size_t malloc_used = 0;

static size_t align_up(size_t value, size_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

void *malloc(size_t n) {
    if (n == 0) {
        return 0;
    }

    size_t aligned = align_up(n, 8);
    if (malloc_used + aligned > MALLOC_HEAP_BYTES) {
        return 0;
    }

    void *ptr = &malloc_heap[malloc_used];
    malloc_used += aligned;
    return ptr;
}

void free(void *ptr) {
    (void)ptr;
}

void *realloc(void *ptr, size_t size) {
    if (ptr == 0) {
        return malloc(size);
    }

    void *new_ptr = malloc(size);
    if (new_ptr == 0 || size == 0) {
        return new_ptr;
    }

    unsigned char *dst = (unsigned char *)new_ptr;
    unsigned char *src = (unsigned char *)ptr;
    for (size_t i = 0; i < size; i++) {
        dst[i] = src[i];
    }

    return new_ptr;
}

void *calloc(size_t nmemb, size_t size) {
    if (nmemb == 0 || size == 0) {
        return malloc(0);
    }

    if (nmemb > ((size_t)-1) / size) {
        return 0;
    }

    size_t total = nmemb * size;
    unsigned char *ptr = (unsigned char *)malloc(total);
    if (ptr == 0) {
        return 0;
    }

    for (size_t i = 0; i < total; i++) {
        ptr[i] = 0;
    }

    return ptr;
}
