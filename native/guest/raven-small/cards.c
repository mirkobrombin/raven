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

static void draw_face(const canvas *to, int card)
{
	/* Where the signs of a card lie, by its value: the column and the row in tenths of the space for them. */
	static const char *const places[] = {"", "55", "5059", "505559", "20802989", "2080552989", "208025852989", "20802585522989", "2080258552572989",
		"208023832686298955", "20802383268629895158"};
	static const char *const names[] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
	const int value = card / 4 + 1;
	const enum suit suit = card % 4;
	const COLORREF color = suit == DIAMONDS || suit == HEARTS ? RGB(200, 0, 0) : RGB(0, 0, 0);
	const HGDIOBJ brush = SelectObject(to->dc, CreateSolidBrush(color)), pen = SelectObject(to->dc, CreatePen(PS_SOLID, 1, color));
	SetTextColor(to->dc, color);
	draw_text(to, names[value - 1], 105, 90, 150, FALSE);
	draw_text(to, names[value - 1], 895, 910, 150, TRUE);
	draw_suit(to, suit, 105, 205, 60, FALSE);
	draw_suit(to, suit, 895, 795, 60, TRUE);
	if (value > 10) {
		const POINT from = at(to, 220, 100), end = at(to, 780, 900);
		const HGDIOBJ filled = SelectObject(to->dc, GetStockObject(NULL_BRUSH));
		Rectangle(to->dc, from.x, from.y, end.x, end.y);
		SelectObject(to->dc, filled);
		draw_text(to, names[value - 1], 500, 500, 480, FALSE);
		draw_suit(to, suit, 320, 200, 90, FALSE);
		draw_suit(to, suit, 680, 800, 90, TRUE);
	} else {
		for (const char *place = places[value]; *place; place += 2) {
			const int row = place[1] - '0';
			draw_suit(to, suit, 290 + (place[0] - '2') * 70, 150 + row * 700 / 9 + (value == 1 || row == 5 ? 350 - 5 * 700 / 9 : 0), value == 1 ? 180 : 95, row > 5);
		}
	}
	DeleteObject(SelectObject(to->dc, brush));
	DeleteObject(SelectObject(to->dc, pen));
}

/* The backs differ in their colour and in how they are hatched. */
static void draw_back(const canvas *to, int back)
{
	static const COLORREF colors[] = {RGB(0, 0, 160), RGB(160, 0, 0), RGB(0, 110, 40), RGB(110, 0, 110), RGB(0, 100, 120), RGB(130, 80, 0), RGB(60, 60, 60)};
	static const int hatches[] = {HS_DIAGCROSS, HS_CROSS, HS_BDIAGONAL, HS_FDIAGONAL, HS_VERTICAL, HS_HORIZONTAL};
	const POINT from = at(to, 60, 45), end = at(to, 940, 955);
	const COLORREF color = colors[back % 7];
	const HGDIOBJ brush = SelectObject(to->dc, CreateHatchBrush(hatches[back % 6], color)), pen = SelectObject(to->dc, CreatePen(PS_SOLID, 1, color));
	Rectangle(to->dc, from.x, from.y, end.x, end.y);
	DeleteObject(SelectObject(to->dc, brush));
	DeleteObject(SelectObject(to->dc, pen));
}

EXPORT BOOL WINAPI cdtDrawExt(HDC dc, int x, int y, int width, int height, int card, int mode, DWORD color)
{
	const canvas to = {dc, x, y, width, height};
	const int corner = MulDiv(8, width, WIDTH);
	/* The highest bit leaves the corners as they are, which they are here anyway. */
	const enum mode kind = mode & 0x7fffffff;
	if (width <= 0 || height <= 0 || kind > MODE_CIRCLE || ((kind == MODE_FACE || kind == MODE_HIGHLIGHT) && (card < 0 || card > 51)))
		return FALSE;
	const int saved = SaveDC(dc);
	if (!saved)
		return FALSE;
	SetBkMode(dc, kind == MODE_BACK ? OPAQUE : TRANSPARENT);
	SetBkColor(dc, RGB(255, 255, 255));
	if (kind == MODE_REMOVE || kind == MODE_GHOST) {
		const RECT whole = {x, y, x + width, y + height};
		const HBRUSH ground = CreateSolidBrush(color);
		FillRect(dc, &whole, ground);
		DeleteObject(ground);
	}
	if (kind != MODE_REMOVE) {
		SelectObject(dc, GetStockObject(BLACK_PEN));
		SelectObject(dc, GetStockObject(kind == MODE_GHOST || kind == MODE_INVISIBLE_GHOST || kind >= MODE_CROSS ? NULL_BRUSH : WHITE_BRUSH));
		RoundRect(dc, x, y, x + width, y + height, corner, corner);
	}
	switch (kind) {
	case MODE_FACE:
	case MODE_HIGHLIGHT:
		draw_face(&to, card);
		break;
	case MODE_BACK:
		draw_back(&to, card >= FIRST_BACK ? card - FIRST_BACK : 0);
		break;
	case MODE_CROSS:
	case MODE_CIRCLE:
		SetTextColor(dc, kind == MODE_CROSS ? RGB(200, 0, 0) : RGB(0, 128, 0));
		draw_text(&to, kind == MODE_CROSS ? "X" : "O", 500, 500, 500, FALSE);
		break;
	default:
		break;
	}
	RestoreDC(dc, saved);
	if (kind == MODE_HIGHLIGHT)
		PatBlt(dc, x + 1, y + 1, width - 2, height - 2, DSTINVERT);
	return TRUE;
}

EXPORT BOOL WINAPI cdtDraw(HDC dc, int x, int y, int card, int mode, DWORD color)
{
	return cdtDrawExt(dc, x, y, WIDTH, HEIGHT, card, mode, color);
}

/* The backs here do not move. */
EXPORT BOOL WINAPI cdtAnimate(HDC dc, int back, int x, int y, int frame) { return FALSE; }

EXPORT BOOL WINAPI cdtInit(int *width, int *height)
{
	*width = WIDTH;
	*height = HEIGHT;
	return TRUE;
}

EXPORT void WINAPI cdtTerm(void) {}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
