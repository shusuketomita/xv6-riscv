// kernel/string.h
#ifndef _KERNEL_STRING_H_
#define _KERNEL_STRING_H_

#include "types.h"

// memory
void *memset(void *dst, int c, uint n);
int   memcmp(const void *v1, const void *v2, uint n);
void *memmove(void *dst, const void *src, uint n);
void *memcpy(void *dst, const void *src, uint n);

// string
int   strncmp(const char *p, const char *q, uint n);
int   strcmp(const char *p, const char *q);
char *strncpy(char *s, const char *t, int n);
char *safestrcpy(char *s, const char *t, int n);
int   strlen(const char *s);

#endif