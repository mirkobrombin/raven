/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What reaches the screen: the primary surface copied to the window of the program it is seen in, and the surfaces that take turns. */
#include "directdraw.h"

/* ---- GDI's side of the pixels ---- */

/* The colours a surface of numbers is seen in: its own, those of the screen, or GDI's usual ones. */
static void refresh_table(surface *self, pixels *store)
{
	palette *const from = self->colors ? self->colors : self->owner->primary ? self->owner->primary->colors : NULL;
	RGBQUAD table[256];
	if (!(self->about.ddpfPixelFormat.dwFlags & DDPF_PALETTEINDEXED8) || (store->tinted && store->table == from && (!from || store->table_change == from->changes)))
		return;
	if (from) {
		palette_colors(from, table);
	} else {
		PALETTEENTRY usual[256] = {{0}};
		const HPALETTE plain = CreateHalftonePalette(NULL);
		GetPaletteEntries(plain, 0, 256, usual);
		DeleteObject(plain);
		for (int at = 0; at < 256; ++at)
			table[at] = (RGBQUAD){usual[at].peBlue, usual[at].peGreen, usual[at].peRed, 0};
	}
	SetDIBColorTable(store->dc, 0, 256, table);
	store->tinted = TRUE;
	store->table = from;
	store->table_change = from ? from->changes : 0;
}

static HDC store_dc(surface *self, pixels *store)
{
	if (!store->dc) {
		store->dc = CreateCompatibleDC(NULL);
		SelectObject(store->dc, store->bitmap);
		store->tinted = FALSE;
	}
	refresh_table(self, store);
	return store->dc;
}

HRESULT begin_dc(surface *self, HDC *out)
{
	const DDPIXELFORMAT *const format = &self->about.ddpfPixelFormat;
	const int width = self->about.dwWidth, height = self->about.dwHeight;
	pixels *store = &self->store;
	fetch(self);
	if (format->dwFlags & (DDPF_FOURCC | DDPF_ZBUFFER | DDPF_LUMINANCE | DDPF_BUMPDUDV | DDPF_ALPHA))
		return DDERR_CANTCREATEDC;
	if (!store->bitmap) {
		const HRESULT status = make_pixels(&self->lent, format, width, height, TRUE);
		if (FAILED(status) || !self->lent.bitmap) {
			drop_pixels(&self->lent);
			return FAILED(status) ? status : DDERR_CANTCREATEDC;
		}
		for (int y = 0; y < height; ++y)
			memcpy(self->lent.bits + y * self->lent.pitch, store->bits + y * store->pitch, min(self->lent.pitch, store->pitch));
		store = &self->lent;
	}
	self->dc = store_dc(self, store);
	/* The rows of the bitmap may be wider than those of the surface. What the program sets in the context ends with it. */
	SaveDC(self->dc);
	const HRGN area = CreateRectRgn(0, 0, width, height);
	SelectClipRgn(self->dc, area);
	DeleteObject(area);
	*out = self->dc;
	return DD_OK;
}

void end_dc(surface *self)
{
	if (!self->dc)
		return;
	RestoreDC(self->dc, 1);
	GdiFlush();
	self->dc = NULL;
	if (self->lent.bits) {
		if (self->store.bits)
			for (int y = 0; y < (int)self->about.dwHeight; ++y)
				memcpy(self->store.bits + y * self->store.pitch, self->lent.bits + y * self->lent.pitch, min(self->lent.pitch, self->store.pitch));
		drop_pixels(&self->lent);
	}
}

/* ---- the screen ---- */

/* A window of this program that the middle of a part of the screen lies in. */
static HWND window_under(const RECT *part)
{
	const POINT middle = {(part->left + part->right) / 2, (part->top + part->bottom) / 2};
	const HWND found = WindowFromPoint(middle);
	DWORD process = 0;
	GetWindowThreadProcessId(found, &process);
	return found && process == GetCurrentProcessId() ? found : GetActiveWindow();
}
