/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Functions of a service this system has not, each of which only says so. The number counts the words a function takes, which it has to put
   away itself in a 32-bit program; a file that includes this gives the answers. */
#ifndef RAVEN_ABSENT_H
#define RAVEN_ABSENT_H

#include <windows.h>

#define EXPORT __declspec(dllexport)

#define WORDS_0 void
#define WORDS_1 void *a
#define WORDS_2 WORDS_1, void *b
#define WORDS_3 WORDS_2, void *c
#define WORDS_4 WORDS_3, void *d
#define WORDS_5 WORDS_4, void *e
#define WORDS_6 WORDS_5, void *f
#define WORDS_7 WORDS_6, void *g
#define WORDS_8 WORDS_7, void *h
#define WORDS_9 WORDS_8, void *i
#define WORDS_10 WORDS_9, void *j
#define WORDS_11 WORDS_10, void *k
#define WORDS_12 WORDS_11, void *l
#define WORDS_13 WORDS_12, void *m
#define WORDS_14 WORDS_13, void *n
#define WORDS_15 WORDS_14, void *o
#define WORDS_16 WORDS_15, void *p
#define WORDS_17 WORDS_16, void *q
#define WORDS_18 WORDS_17, void *r

#define ANSWER(type, name, words, answer) EXPORT type WINAPI name(WORDS_##words) { return answer; }

static inline void *nothing(DWORD error)
{
	SetLastError(error);
	return NULL;
}

#endif
