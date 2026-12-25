/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Formatted input: one reader for text, streams and the console, which takes a character at a time and gives back the one it does not use.
 * Included by ucrtbase.c after the streams. */

#define SCAN_END (-1)
#define NO_WIDTH 0x7fffffff

CRT int _getche(void);
CRT int _ungetch(int key);
CRT wint_t _getwche(void);
CRT wint_t _ungetwch(wint_t key);
CRT wint_t fgetwc(void *stream);

/* Where characters come from: text of at most `left` characters, a stream, or the console when there is neither. */
typedef struct {
	const void *text;
	size_t left;
	void *stream;
	int wide;
	/* The next character, once somebody looked at it. */
	int seen, next;
	int taken;
} scan_source;

static int scan_fetch(scan_source *from)
{
	int c;
	if (from->text) {
		if (!from->left)
			return SCAN_END;
		c = from->wide ? *(const wchar_t *)from->text : *(const unsigned char *)from->text;
		if (!c)
			return SCAN_END;
		from->text = (const char *)from->text + (from->wide ? sizeof(wchar_t) : 1);
		--from->left;
		return c;
	}
	if (!from->wide)
		return from->stream ? stream_get(from->stream) : _getche();
	c = from->stream ? fgetwc(from->stream) : _getwche();
	return c == 0xffff ? SCAN_END : c;
}

static int scan_look(scan_source *from)
{
	if (!from->seen) {
		from->next = scan_fetch(from);
		from->seen = 1;
	}
	return from->next;
}

static int scan_take(scan_source *from)
{
	const int c = scan_look(from);
	from->seen = 0;
	from->taken += c != SCAN_END;
	return c;
}

/* Leaves the stream before the first character that was not used. */
static void scan_leave(scan_source *from)
{
	if (!from->seen || from->next == SCAN_END || from->text)
		return;
	if (from->stream)
		from->wide ? (void)ungetwc((wint_t)from->next, from->stream) : (void)ungetc(from->next, from->stream);
	else
		from->wide ? (void)_ungetwch((wint_t)from->next) : (void)_ungetch(from->next);
}

static int scan_blank(const scan_source *from, int c) { return c >= 0 && (from->wide || c < 0x80) && iswspace((wint_t)c); }

static void scan_skip_blanks(scan_source *from)
{
	while (scan_blank(from, scan_look(from)))
		scan_take(from);
}

static int scan_digit(int c, int base)
{
	const int value = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
	return value < base ? value : -1;
}

/* ---- what conversions store ---- */

typedef struct {
	char *narrow;
	wchar_t *wide;
	size_t room, written;
	/* The first byte of a character of two, while its second is awaited. */
	int lead;
} scan_target;
