/* verify stub: snprintf/printf bodies are in model.c (see README: formatting is not verified). */
#ifndef VSTUB_STDIO_H
#define VSTUB_STDIO_H
#include <stddef.h>
typedef struct vstub_file FILE;
extern FILE *stdout;
int snprintf(char *buf, size_t n, const char *fmt, ...);
int printf(const char *fmt, ...);
int fflush(FILE *f);
#endif
