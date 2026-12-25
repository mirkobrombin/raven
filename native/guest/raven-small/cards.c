/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* cards.dll: the playing cards of the games that came with Windows, which others drew theirs with too. The cards are drawn here, not kept as
 * pictures, so that they stay sharp in every size. */
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define WIDTH 71
#define HEIGHT 96
#define FIRST_BACK 53

enum mode {
	MODE_FACE,
	MODE_BACK,
	MODE_HIGHLIGHT,
	MODE_GHOST,
	MODE_REMOVE,
	MODE_INVISIBLE_GHOST,
	MODE_CROSS,
	MODE_CIRCLE
};

enum suit {
	CLUBS,
	DIAMONDS,
	HEARTS,
	SPADES
};

typedef struct {
	HDC dc;
	int x, y, width, height;    /* of the card */
} canvas;

/* Positions on a card are given in thousandths of it. */
static POINT at(const canvas *to, int x, int y)
{
	return (POINT){to->x + MulDiv(x, to->width, 1000), to->y + MulDiv(y, to->height, 1000)};
}

static void oval(const canvas *to, int x, int y, int across, int down)
{
	const POINT from = at(to, x - across, y - down), end = at(to, x + across, y + down);
	Ellipse(to->dc, from.x, from.y, end.x + 1, end.y + 1);
}

/* A sign of `size` around a place; the ones in the lower half of a card stand on their heads. */
static void draw_suit(const canvas *to, enum suit suit, int x, int y, int size, BOOL down)
{
	const int way = down ? -1 : 1, half = size / 2, high = size * WIDTH / HEIGHT, middle = high / 2;
	const POINT stem[] = {at(to, x, y), at(to, x - size / 4, y + way * high), at(to, x + size / 4, y + way * high)};
	if (suit == DIAMONDS) {
		const POINT shape[] = {at(to, x, y - high), at(to, x + size * 3 / 4, y), at(to, x, y + high), at(to, x - size * 3 / 4, y)};
		Polygon(to->dc, shape, 4);
		return;
	}
	if (suit == CLUBS) {
		oval(to, x, y - way * middle, half, middle);
		oval(to, x - half, y + way * middle / 3, half, middle);
		oval(to, x + half, y + way * middle / 3, half, middle);
		Polygon(to->dc, stem, 3);
		return;
	}
	/* A spade is a heart the other way round, on a stem. */
	const int turned = suit == SPADES ? -way : way;
	const POINT point[] = {at(to, x - size * 19 / 20, y - turned * middle / 4), at(to, x + size * 19 / 20, y - turned * middle / 4), at(to, x, y + turned * high)};
	oval(to, x - half, y - turned * middle, half, middle);
	oval(to, x + half, y - turned * middle, half, middle);
	Polygon(to->dc, point, 3);
	if (suit == SPADES)
		Polygon(to->dc, stem, 3);
}

static void draw_text(const canvas *to, const char *text, int x, int y, int size, BOOL down)
{
	const POINT place = at(to, x, y);
	const HFONT font = CreateFontA(-MulDiv(size, to->height, 1000), 0, down ? 1800 : 0, down ? 1800 : 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
		CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FF_ROMAN, "Times New Roman");
	const HGDIOBJ before = SelectObject(to->dc, font);
	SIZE wide;
	GetTextExtentPoint32A(to->dc, text, lstrlenA(text), &wide);
	SetTextAlign(to->dc, TA_LEFT | TA_TOP);
	TextOutA(to->dc, place.x - (down ? -wide.cx : wide.cx) / 2, place.y - (down ? -wide.cy : wide.cy) / 2, text, lstrlenA(text));
	DeleteObject(SelectObject(to->dc, before));
}
