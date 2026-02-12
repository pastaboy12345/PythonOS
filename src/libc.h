#ifndef LIBC_H
#define LIBC_H

#include <stddef.h>

size_t kstrlen(const char *s);
int kstrcmp(const char *a, const char *b);
int kstrncmp(const char *a, const char *b, size_t n);
int kisdigit(char c);
int kisspace(char c);
void *kmemset(void *dst, int value, size_t n);

#endif
