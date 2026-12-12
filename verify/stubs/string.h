/* verify stub: strncmp uses CBMC's built-in library model; memset, strcmp and strerror
 * have bodies in model.c. */
#ifndef VSTUB_STRING_H
#define VSTUB_STRING_H
#include <stddef.h>
void *memset(void *s, int c, size_t n);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strerror(int e);
#endif
