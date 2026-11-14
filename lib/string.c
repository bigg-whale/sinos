/*
 * string.c: the "built-in" string functions, which turn out to be plain
 * loops that somebody once wrote. Now we are that somebody.
 */

#include "string.h"
#include <stdint.h>

/* Count characters until the 0 byte that ends every C string. */
size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

/* 0 if equal; otherwise negative/positive like the real strcmp. */
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

/* Fill n bytes with one value. */
void *memset(void *dest, int value, size_t n)
{
    uint8_t *d = dest;
    while (n--)
        *d++ = (uint8_t)value;
    return dest;
}

/* Copy n bytes. The two areas must not overlap. */
void *memcpy(void *dest, const void *src, size_t n)
{
    uint8_t *d = dest;
    const uint8_t *s = src;
    while (n--)
        *d++ = *s++;
    return dest;
}

/* Copy n bytes even if the areas overlap: copy backwards when dest is
 * after src, so we never overwrite bytes we still need to read. */
void *memmove(void *dest, const void *src, size_t n)
{
    uint8_t *d = dest;
    const uint8_t *s = src;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dest;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] - y[i];
    return 0;
}

/* Like strcmp, but looks at no more than n characters. */
int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || a[i] == 0)
            return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

/* Copy at most n characters. If src is shorter than n, the rest of dest
 * is filled with 0 bytes. WARNING (same as the real one): if src has n or
 * more characters, dest is NOT ended with a 0 byte. */
char *strncpy(char *dest, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++)
        dest[i] = src[i];
    for (; i < n; i++)
        dest[i] = 0;
    return dest;
}

/* Length of s, but never looks past max characters. Safe for text that
 * might not be properly ended (like names read from a file). */
size_t strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n])
        n++;
    return n;
}

/* First place where character c appears in s, or 0 if it does not.
 * Searching for 0 finds the end of the string, like the real one. */
char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)s;
        if (*s == 0)
            return 0;
    }
}

/* Like strchr, but the LAST place. */
char *strrchr(const char *s, int c)
{
    const char *last = 0;
    for (;; s++) {
        if (*s == (char)c)
            last = s;
        if (*s == 0)
            return (char *)last;
    }
}
