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
