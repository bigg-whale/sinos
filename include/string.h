/*
 * string.h: SinOS's own versions of the basic C memory and text helpers.
 *
 * There is no C library under us, so even strlen() has to be written by
 * hand. GCC also quietly calls memset/memcpy/memmove/memcmp on its own
 * (for example to zero a big array), so these four MUST exist.
 */

#ifndef SINOS_STRING_H
#define SINOS_STRING_H

#include <stddef.h>

size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
void  *memset(void *dest, int value, size_t n);
void  *memcpy(void *dest, const void *src, size_t n);
void  *memmove(void *dest, const void *src, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
int    strncmp(const char *a, const char *b, size_t n);
char  *strncpy(char *dest, const char *src, size_t n);
size_t strnlen(const char *s, size_t max);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);

#endif
