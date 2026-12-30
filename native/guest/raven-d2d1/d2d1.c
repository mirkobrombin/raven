/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Direct2D component: the factory, devices, device contexts and render targets, bitmaps, brushes, geometries and the other objects
 * that programs such as Paint.NET draw their windows with.
 *
 * The interfaces are COM objects written here. The pixels live with the host (ravenhost.dll, which draws with Skia): a bitmap or a
 * render target holds the number of a host surface, and every drawing call becomes one command record sent to it. Geometries are kept
 * here as paths of lines and Bezier curves. Every interface starts from a table of stubs that name the method they stand for
 * (d2d1_tables.h), so a call that nothing implements shows up by name in the trace (RAVEN_TRACE_DWRITE=1). */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION NTDDI_WIN10_RS3
#include <windows.h>
#include <d2d1_3.h>
#include <d2d1effectauthor.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <float.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "shader_run.h"

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
/* A buffer every byte of which is written before it is read, such as the pixels of a whole frame, needs no zeroing. */
#define ALLOC_UNSET(size) HeapAlloc(GetProcessHeap(), 0, (size))
#define GROW(block, size) ((block) ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (block), (size)) : ALLOC(size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))
#define CONTAINER(pointer, type, field) ((type *)((char *)(pointer) - offsetof(type, field)))

/* ---- the host services ---- */
__declspec(dllimport) DWORD WINAPI RavenCanvasBounds(DWORD surface, INT32 *rect);
__declspec(dllimport) DWORD WINAPI RavenCanvasChanged(DWORD surface, DWORD whole, INT32 *rect);
__declspec(dllimport) DWORD WINAPI RavenCanvasCreate(DWORD width, DWORD height);
__declspec(dllimport) void WINAPI RavenCanvasDestroy(DWORD surface);
__declspec(dllimport) DWORD WINAPI RavenCanvasSize(DWORD surface, DWORD *size);
__declspec(dllimport) DWORD WINAPI RavenCanvasPixels(DWORD surface, INT32 x, INT32 y, DWORD width, DWORD height, void *data, DWORD pitch, DWORD write);
__declspec(dllimport) DWORD WINAPI RavenCanvasShow(DWORD surface, HDC dc, INT32 x, INT32 y);
__declspec(dllimport) DWORD WINAPI RavenCanvasDraw(DWORD surface, const void *command, const void *data, DWORD size);
__declspec(dllimport) DWORD WINAPI RavenCanvasBatch(const void *records, DWORD size);
__declspec(dllimport) DWORD WINAPI RavenPathCombine(const float *one, DWORD one_count, const float *two, DWORD two_count, DWORD fills, DWORD mode,
	float *result, DWORD capacity);
__declspec(dllimport) DWORD WINAPI RavenPathWiden(const float *path, DWORD count, DWORD fill, const float *stroke, DWORD stroke_count, float *result,
	DWORD capacity);
__declspec(dllimport) void WINAPI RavenTrace(const char *text);

static HRESULT unimplemented(const char *interface_name, const char *method)
{
	char text[160];
	size_t at = 0;
	const char *part[] = {"d2d1: ", interface_name, "::", method, " is not implemented"};
	size_t index, length;
	for (index = 0; index < 5; ++index)
		for (length = 0; part[index][length] && at < sizeof(text) - 1; ++length)
			text[at++] = part[index][length];
	text[at] = 0;
	RavenTrace(text);
	return E_NOTIMPL;
}

#include "d2d1_tables.h"

/* The kind of pixel of a WIC bitmap a render target draws into: 1 for 8bppAlpha, 2 for 8bppGray (both a byte a pixel), 4 for 32 bits. */
static UINT wic_depth(IWICBitmap *wic)
{
	WICPixelFormatGUID format;
	if (FAILED(IWICBitmap_GetPixelFormat(wic, &format)))
		return 4;
	if (!memcmp(&format, &GUID_WICPixelFormat8bppAlpha, sizeof(format)))
		return 1;
	if (!memcmp(&format, &GUID_WICPixelFormat8bppGray, sizeof(format)))
		return 2;
	/* Halves and floats, red first: paint.net renders its adjustments into bitmaps of floats. */
	if (!memcmp(&format, &GUID_WICPixelFormat64bppPRGBAHalf, sizeof(format)) || !memcmp(&format, &GUID_WICPixelFormat64bppRGBAHalf, sizeof(format)))
		return 8;
	if (!memcmp(&format, &GUID_WICPixelFormat128bppPRGBAFloat, sizeof(format)) || !memcmp(&format, &GUID_WICPixelFormat128bppRGBAFloat, sizeof(format)))
		return 16;
	return 4;
}

/* The interface the DirectComposition WinUI ships asks a device context for, which no header declares (see composition_View). */
static const GUID composition_iid = {0x2ea67ed7, 0xd42e, 0x4c07, {0x9d, 0xd5, 0xa9, 0x1e, 0xa2, 0x3e, 0x01, 0xd2}};

/* The headers leave this one out. */
DEFINE_GUID(IID_ID2D1HwndRenderTarget, 0x2cd90698, 0x12e2, 0x11dc, 0x9f, 0xed, 0x00, 0x11, 0x43, 0xa0, 0x55, 0xf9);

/* A refused interface goes to the trace by its GUID, so a program that needs one more interface shows which. */
static HRESULT no_interface(REFIID iid)
{
	static const char digits[] = "0123456789abcdef";
	static const BYTE order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	char text[64] = "d2d1: no interface ";
	size_t at = 19;
	const BYTE *bytes = (const BYTE *)iid;
	for (size_t index = 0; index < 16; ++index) {
		if (index == 4 || index == 6 || index == 8 || index == 10)
			text[at++] = '-';
		text[at++] = digits[bytes[order[index]] >> 4];
		text[at++] = digits[bytes[order[index]] & 15];
	}
	text[at] = 0;
	RavenTrace(text);
	return E_NOINTERFACE;
}

static BOOL same_guid(const GUID *a, const GUID *b)
{
	return memcmp(a, b, sizeof(GUID)) == 0;
}

static BOOL any_guid(const GUID *riid, const GUID *const *list, size_t count)
{
	size_t index;
	for (index = 0; index < count; ++index)
		if (same_guid(riid, list[index]))
			return TRUE;
	return FALSE;
}

/* A table of its own for an object, copied from the generated stubs and then filled with what is written here. */
static void **make_table(void *const *stubs, size_t count)
{
	void **table = ALLOC(count * sizeof(void *));
	memcpy(table, stubs, count * sizeof(void *));
	return table;
}

/* ---- the command record the host reads (graphics/canvas.h) ---- */
enum { OP_CLEAR = 1, OP_FILL_PATH = 2, OP_STROKE_PATH = 3, OP_DRAW_BITMAP = 4, OP_FILL_MASK = 5, OP_PUSH_CLIP = 6, OP_PUSH_LAYER = 7,
	OP_POP = 8, OP_COPY = 9 };
enum { BRUSH_NONE = 0, BRUSH_SOLID = 1, BRUSH_LINEAR = 2, BRUSH_RADIAL = 3, BRUSH_BITMAP = 4 };

struct command {
	UINT32 op, antialias;
	float transform[6];
	UINT32 brush;
	float opacity;
	float color[4];
	float brush_transform[6];
	float brush_points[6];
	UINT32 stops, extend_x, extend_y, interpolation, bitmap;
	float source[4];
	float stroke_width;
	UINT32 start_cap, end_cap, dash_cap, line_join;
	float miter_limit;
	UINT32 dashes;
	float dash_offset;
	float rect[4];
	UINT32 path_floats, fill_mode, mask_width, mask_height;
	/* A blend of primitives, or a composite mode counted from COMPOSITE_MODES. */
	UINT32 blend;
};
/* The blend modes of BlendImage are counted from BLEND_MODES. */
enum { COMPOSITE_MODES = 16, BLEND_MODES = 32 };
typedef char command_size_check[sizeof(struct command) == 208 ? 1 : -1];

/* A growing buffer of bytes: the variable parts after a command record. */
struct bytes {
	BYTE *data;
	size_t size, capacity;
};

/* ---- the draw queue ----
 * Draw commands wait in one queue for the whole process, in the order they were made, and reach the host together: before any other
 * call that reads or changes a surface, when a target ends or flushes its drawing, when it goes away and when the queue fills. A record
 * is a header (the surface, the size of the variable parts, the status the host sets to 1 for a command that ran, the kind: 0 for a
 * command, 1 for pixels written), the command, its variable parts and padding to eight bytes. The target that made a command takes the error of one that failed. */
enum { QUEUE_SIZE = 512 * 1024, QUEUE_HEADER = 16, QUEUE_DIRECT = 64 * 1024, QUEUE_RECORDS = QUEUE_SIZE / (QUEUE_HEADER + sizeof(struct command)) + 1 };

struct target;
static void target_failed(struct target *target);
static CRITICAL_SECTION queue_lock;
static BYTE *queue_bytes;
static struct target **queue_owners;
static size_t queue_used;
static UINT32 queue_count;

static size_t queue_record_size(size_t data_size)
{
	return (QUEUE_HEADER + sizeof(struct command) + data_size + 7) & ~(size_t)7;
}

static void flush_queue_locked(void)
{
	UINT32 index;
	size_t at = 0;
	if (!queue_used)
		return;
	if (RavenCanvasBatch(queue_bytes, (DWORD)queue_used))
		for (index = 0; index < queue_count; ++index) {
			UINT32 header[4];
			memcpy(header, queue_bytes + at, sizeof(header));
			if (header[2] != 1 && queue_owners[index])
				target_failed(queue_owners[index]);
			at += queue_record_size(header[1]);
		}
	queue_used = 0;
	queue_count = 0;
}

static void flush_queue(void)
{
	EnterCriticalSection(&queue_lock);
	flush_queue_locked();
	LeaveCriticalSection(&queue_lock);
}

/* Queues a command, or runs it at once when its variable parts are large or the queue cannot be had; FALSE when one run at once failed. */
static BOOL queue_command(struct target *owner, DWORD surface, const struct command *command, const void *data, size_t size)
{
	const size_t need = queue_record_size(size);
	UINT32 header[4] = {surface, (UINT32)size, 0, 0};
	EnterCriticalSection(&queue_lock);
	if (!queue_bytes && size < QUEUE_DIRECT) {
		queue_bytes = ALLOC_UNSET(QUEUE_SIZE);
		queue_owners = ALLOC_UNSET(QUEUE_RECORDS * sizeof(*queue_owners));
		if (!queue_bytes || !queue_owners) {
			FREE(queue_bytes);
			FREE(queue_owners);
			queue_bytes = NULL;
			queue_owners = NULL;
		}
	}
	if (queue_used + need > QUEUE_SIZE || queue_count == QUEUE_RECORDS)
		flush_queue_locked();
	if (size >= QUEUE_DIRECT || !queue_bytes) {
		flush_queue_locked();
		LeaveCriticalSection(&queue_lock);
		return RavenCanvasDraw(surface, command, data, (DWORD)size) != 0;
	}
	memcpy(queue_bytes + queue_used, header, sizeof(header));
	memcpy(queue_bytes + queue_used + QUEUE_HEADER, command, sizeof(*command));
	if (size)
		memcpy(queue_bytes + queue_used + QUEUE_HEADER + sizeof(*command), data, size);
	queue_used += need;
	queue_owners[queue_count++] = owner;
	LeaveCriticalSection(&queue_lock);
	return TRUE;
}

/* The other services that read or change a surface run after the queued commands. Small writes of pixels join the queue themselves, as
 * a record whose header ends in 1 and whose command holds where the rows go, followed by the rows packed: Office uploads the icons it
 * draws one by one. Such a write is taken as done; a failed one shows as a failed command of no target. */
static DWORD canvas_pixels(DWORD surface, INT32 x, INT32 y, DWORD width, DWORD height, void *data, DWORD pitch, DWORD write)
{
	const size_t row = (size_t)width * 4, size = row * height;
	if (write && width && height && pitch >= row && size < QUEUE_DIRECT) {
		const size_t need = queue_record_size(size);
		UINT32 header[4] = {surface, (UINT32)size, 0, 1}, place[4] = {(UINT32)x, (UINT32)y, width, height};
		struct command command;
		UINT32 line;
		EnterCriticalSection(&queue_lock);
		if (queue_bytes) {
			if (queue_used + need > QUEUE_SIZE || queue_count == QUEUE_RECORDS)
				flush_queue_locked();
			memset(&command, 0, sizeof(command));
			memcpy(&command, place, sizeof(place));
			memcpy(queue_bytes + queue_used, header, sizeof(header));
			memcpy(queue_bytes + queue_used + QUEUE_HEADER, &command, sizeof(command));
			for (line = 0; line < height; ++line)
				memcpy(queue_bytes + queue_used + QUEUE_HEADER + sizeof(command) + line * row, (const BYTE *)data + (size_t)line * pitch, row);
			queue_used += need;
			queue_owners[queue_count++] = NULL;
			LeaveCriticalSection(&queue_lock);
			return 1;
		}
		LeaveCriticalSection(&queue_lock);
	}
	flush_queue();
	return RavenCanvasPixels(surface, x, y, width, height, data, pitch, write);
}

static void canvas_destroy(DWORD surface)
{
	flush_queue();
	RavenCanvasDestroy(surface);
}

static BOOL bytes_add(struct bytes *buffer, const void *data, size_t size)
{
	if (buffer->size + size > buffer->capacity) {
		size_t capacity = buffer->capacity ? buffer->capacity * 2 : 256;
		BYTE *grown;
		while (capacity < buffer->size + size)
			capacity *= 2;
		grown = GROW(buffer->data, capacity);
		if (!grown)
			return FALSE;
		buffer->data = grown;
		buffer->capacity = capacity;
	}
	memcpy(buffer->data + buffer->size, data, size);
	buffer->size += size;
	return TRUE;
}

/* ---- half floats ----
 * The 16-bit floats of a half-float texture for each 8-bit value, from 0 to 1: a sign bit, five bits of exponent biased by 15 and ten of
 * mantissa, made once from the float's own bits. */
static UINT16 byte_half[256];

static UINT16 float_half(float value)
{
	union { float f; UINT32 u; } bits = {value};
	const UINT32 sign = (bits.u >> 16) & 0x8000;
	const INT32 exponent = (INT32)((bits.u >> 23) & 255) - 127 + 15;
	UINT32 mantissa = bits.u & 0x7fffff;
	if (exponent <= 0) {
		/* Below the smallest normal half: a subnormal one, or zero. */
		if (exponent < -10)
			return (UINT16)sign;
		mantissa = (mantissa | 0x800000) >> (1 - exponent);
		return (UINT16)(sign | ((mantissa + 0x1000) >> 13));
	}
	if (exponent >= 31)
		return (UINT16)(sign | 0x7c00);
	return (UINT16)(sign | ((UINT32)exponent << 10) | ((mantissa + 0x1000) >> 13));
}

static void make_byte_half(void)
{
	UINT32 value;
	for (value = 0; value < 256; ++value)
		byte_half[value] = float_half(value / 255.0f);
}

/* A half's value as the 8-bit value the pixels here hold, 0 to 1 taken to 0 to 255. */
static BYTE half_byte(UINT16 half)
{
	const UINT32 exponent = (half >> 10) & 31, mantissa = half & 0x3ff;
	union { float f; UINT32 u; } bits;
	if (half & 0x8000 || (!exponent && !mantissa))
		return 0;
	if (exponent == 31)
		return 255;
	if (!exponent)
		bits.f = mantissa / 16777216.0f;
	else
		bits.u = ((exponent - 15 + 127) << 23) | (mantissa << 13);
	return bits.f >= 1 ? 255 : (BYTE)(bits.f * 255 + 0.5f);
}

/* ---- matrices ---- */
static const D2D1_MATRIX_3X2_F identity = {{{1, 0, 0, 1, 0, 0}}};

static D2D1_MATRIX_3X2_F multiply(const D2D1_MATRIX_3X2_F *a, const D2D1_MATRIX_3X2_F *b)
{
	D2D1_MATRIX_3X2_F r;
	r._11 = a->_11 * b->_11 + a->_12 * b->_21;
	r._12 = a->_11 * b->_12 + a->_12 * b->_22;
	r._21 = a->_21 * b->_11 + a->_22 * b->_21;
	r._22 = a->_21 * b->_12 + a->_22 * b->_22;
	r._31 = a->_31 * b->_11 + a->_32 * b->_21 + b->_31;
	r._32 = a->_31 * b->_12 + a->_32 * b->_22 + b->_32;
	return r;
}

static D2D1_POINT_2F apply(const D2D1_MATRIX_3X2_F *m, D2D1_POINT_2F p)
{
	D2D1_POINT_2F r = {p.x * m->_11 + p.y * m->_21 + m->_31, p.x * m->_12 + p.y * m->_22 + m->_32};
	return r;
}

static BOOL invert(const D2D1_MATRIX_3X2_F *m, D2D1_MATRIX_3X2_F *out)
{
	const float det = m->_11 * m->_22 - m->_12 * m->_21;
	if (det == 0)
		return FALSE;
	out->_11 = m->_22 / det;
	out->_12 = -m->_12 / det;
	out->_21 = -m->_21 / det;
	out->_22 = m->_11 / det;
	out->_31 = (m->_21 * m->_32 - m->_22 * m->_31) / det;
	out->_32 = (m->_12 * m->_31 - m->_11 * m->_32) / det;
	return TRUE;
}

static void put_matrix(float *to, const D2D1_MATRIX_3X2_F *m)
{
	to[0] = m->_11;
	to[1] = m->_12;
	to[2] = m->_21;
	to[3] = m->_22;
	to[4] = m->_31;
	to[5] = m->_32;
}

/* ---- paths: verbs 0 move, 1 line, 2 quadratic, 3 cubic, 4 close, each followed by its points ---- */
struct path {
	float *data;
	UINT32 count, capacity;
	D2D1_FILL_MODE fill;
};

static BOOL path_put(struct path *path, const float *values, UINT32 count)
{
	if (path->count + count > path->capacity) {
		UINT32 capacity = path->capacity ? path->capacity * 2 : 64;
		float *grown;
		while (capacity < path->count + count)
			capacity *= 2;
		grown = GROW(path->data, capacity * sizeof(float));
		if (!grown)
			return FALSE;
		path->data = grown;
		path->capacity = capacity;
	}
	memcpy(path->data + path->count, values, count * sizeof(float));
	path->count += count;
	return TRUE;
}

static void path_move(struct path *path, D2D1_POINT_2F p) { float v[3] = {0, p.x, p.y}; path_put(path, v, 3); }
static void path_line(struct path *path, D2D1_POINT_2F p) { float v[3] = {1, p.x, p.y}; path_put(path, v, 3); }
static void path_quad(struct path *path, D2D1_POINT_2F a, D2D1_POINT_2F b) { float v[5] = {2, a.x, a.y, b.x, b.y}; path_put(path, v, 5); }
static void path_cubic(struct path *path, D2D1_POINT_2F a, D2D1_POINT_2F b, D2D1_POINT_2F c)
{
	float v[7] = {3, a.x, a.y, b.x, b.y, c.x, c.y};
	path_put(path, v, 7);
}
static void path_close(struct path *path) { float v = 4; path_put(path, &v, 1); }

static void path_free(struct path *path)
{
	FREE(path->data);
	memset(path, 0, sizeof(*path));
}

static BOOL path_copy(struct path *to, const struct path *from)
{
	memset(to, 0, sizeof(*to));
	to->fill = from->fill;
	return !from->count || path_put(to, from->data, from->count);
}

/* Each point of a path through a matrix; the verbs stay. */
static void path_transform(struct path *path, const D2D1_MATRIX_3X2_F *m)
{
	UINT32 at = 0, points, index;
	while (at < path->count) {
		const UINT32 verb = (UINT32)path->data[at++];
		points = verb <= 1 ? 1 : verb == 2 ? 2 : verb == 3 ? 3 : 0;
		for (index = 0; index < points; ++index) {
			D2D1_POINT_2F p = {path->data[at], path->data[at + 1]};
			p = apply(m, p);
			path->data[at] = p.x;
			path->data[at + 1] = p.y;
			at += 2;
		}
	}
}

/* The box around every point, control points included: never smaller than the shape. */
static D2D1_RECT_F path_bounds(const struct path *path, const D2D1_MATRIX_3X2_F *m)
{
	D2D1_RECT_F r = {0, 0, 0, 0};
	BOOL first = TRUE;
	UINT32 at = 0, points, index;
	while (at < path->count) {
		const UINT32 verb = (UINT32)path->data[at++];
		points = verb <= 1 ? 1 : verb == 2 ? 2 : verb == 3 ? 3 : 0;
		for (index = 0; index < points; ++index) {
			D2D1_POINT_2F p = {path->data[at], path->data[at + 1]};
			if (m)
				p = apply(m, p);
			if (first) {
				r.left = r.right = p.x;
				r.top = r.bottom = p.y;
				first = FALSE;
			} else {
				if (p.x < r.left) r.left = p.x;
				if (p.x > r.right) r.right = p.x;
				if (p.y < r.top) r.top = p.y;
				if (p.y > r.bottom) r.bottom = p.y;
			}
			at += 2;
		}
	}
	if (first) {
		/* An empty geometry has bounds that contain nothing: infinite reversed, as Direct2D reports. */
		r.left = r.top = 3.402823466e+38f;
		r.right = r.bottom = -3.402823466e+38f;
	}
	return r;
}

/* A quarter of an ellipse as a cubic curve: the handle length that makes the curve meet the arc at its middle. */
#define KAPPA 0.5522847498f

static void path_ellipse(struct path *path, float cx, float cy, float rx, float ry)
{
	const float kx = rx * KAPPA, ky = ry * KAPPA;
	D2D1_POINT_2F p0 = {cx + rx, cy}, p1 = {cx, cy + ry}, p2 = {cx - rx, cy}, p3 = {cx, cy - ry};
	D2D1_POINT_2F a, b;
	path_move(path, p0);
	a.x = cx + rx; a.y = cy + ky; b.x = cx + kx; b.y = cy + ry; path_cubic(path, a, b, p1);
	a.x = cx - kx; a.y = cy + ry; b.x = cx - rx; b.y = cy + ky; path_cubic(path, a, b, p2);
	a.x = cx - rx; a.y = cy - ky; b.x = cx - kx; b.y = cy - ry; path_cubic(path, a, b, p3);
	a.x = cx + kx; a.y = cy - ry; b.x = cx + rx; b.y = cy - ky; path_cubic(path, a, b, p0);
	path_close(path);
}

static void path_rectangle(struct path *path, const D2D1_RECT_F *r)
{
	D2D1_POINT_2F p;
	p.x = r->left; p.y = r->top; path_move(path, p);
	p.x = r->right; path_line(path, p);
	p.y = r->bottom; path_line(path, p);
	p.x = r->left; path_line(path, p);
	path_close(path);
}

static void path_rounded(struct path *path, const D2D1_ROUNDED_RECT *rr)
{
	const D2D1_RECT_F *r = &rr->rect;
	float rx = rr->radiusX, ry = rr->radiusY;
	const float w = r->right - r->left, h = r->bottom - r->top;
	D2D1_POINT_2F a, b, c;
	if (rx > w / 2) rx = w / 2;
	if (ry > h / 2) ry = h / 2;
	if (rx <= 0 || ry <= 0) {
		path_rectangle(path, r);
		return;
	}
	a.x = r->left + rx; a.y = r->top; path_move(path, a);
	a.x = r->right - rx; path_line(path, a);
	a.x = r->right - rx + rx * KAPPA; a.y = r->top; b.x = r->right; b.y = r->top + ry - ry * KAPPA; c.x = r->right; c.y = r->top + ry; path_cubic(path, a, b, c);
	c.y = r->bottom - ry; path_line(path, c);
	a.x = r->right; a.y = r->bottom - ry + ry * KAPPA; b.x = r->right - rx + rx * KAPPA; b.y = r->bottom; c.x = r->right - rx; c.y = r->bottom; path_cubic(path, a, b, c);
	c.x = r->left + rx; path_line(path, c);
	a.x = r->left + rx - rx * KAPPA; a.y = r->bottom; b.x = r->left; b.y = r->bottom - ry + ry * KAPPA; c.x = r->left; c.y = r->bottom - ry; path_cubic(path, a, b, c);
	c.y = r->top + ry; path_line(path, c);
	a.x = r->left; a.y = r->top + ry - ry * KAPPA; b.x = r->left + rx - rx * KAPPA; b.y = r->top; c.x = r->left + rx; c.y = r->top; path_cubic(path, a, b, c);
	path_close(path);
}

/* ---- arithmetic the component needs without a C runtime ---- */
#define PI 3.14159265358979f

static float fsqrt(float x)
{
	return x > 0 ? __builtin_sqrtf(x) : 0;
}

static float fabs_(float x)
{
	return x < 0 ? -x : x;
}

/* Sine and cosine of an angle brought to [-pi, pi], from their series to the ninth power: errors below 1e-6. */
static void sincos_(float angle, float *s, float *c)
{
	float x = angle, x2;
	while (x > PI) x -= 2 * PI;
	while (x < -PI) x += 2 * PI;
	{
		/* Fold to [-pi/2, pi/2], where the series converge fast; the cosine changes sign on the way. */
		float sign = 1;
		if (x > PI / 2) { x = PI - x; sign = -1; }
		else if (x < -PI / 2) { x = -PI - x; sign = -1; }
		x2 = x * x;
		*s = x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72))));
		*c = sign * (1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90)))));
	}
}

/* The arc tangent through its series around zero after folding the argument below tan(pi/12). */
static float atan_(float x)
{
	BOOL negative = x < 0, inverted = FALSE, shifted = FALSE;
	float x2, r;
	if (negative) x = -x;
	if (x > 1) { x = 1 / x; inverted = TRUE; }
	if (x > 0.2679491924f) { x = (x * 1.7320508076f - 1) / (x + 1.7320508076f); shifted = TRUE; }
	x2 = x * x;
	r = x * (1 - x2 * (1.0f / 3 - x2 * (1.0f / 5 - x2 * (1.0f / 7 - x2 / 9))));
	if (shifted) r += PI / 6;
	if (inverted) r = PI / 2 - r;
	return negative ? -r : r;
}

static float atan2_(float y, float x)
{
	if (x > 0) return atan_(y / x);
	if (x < 0) return y >= 0 ? atan_(y / x) + PI : atan_(y / x) - PI;
	return y > 0 ? PI / 2 : y < 0 ? -PI / 2 : 0;
}

/* An elliptical arc from the current point, as SVG and Direct2D describe it (end point, radii, rotation, sweep and size), in cubic
 * curves of at most a quarter turn each. */
static void path_arc(struct path *path, D2D1_POINT_2F from, const D2D1_ARC_SEGMENT *arc)
{
	float rx = fabs_(arc->size.width), ry = fabs_(arc->size.height), s, c, x1, y1, lambda, factor, cx1, cy1, cx, cy, theta, delta;
	float ux, uy, vx, vy, segments_f;
	int segments, index;
	const D2D1_POINT_2F to = arc->point;
	if (rx == 0 || ry == 0 || (from.x == to.x && from.y == to.y)) {
		path_line(path, to);
		return;
	}
	sincos_(arc->rotationAngle * PI / 180, &s, &c);
	x1 = c * (from.x - to.x) / 2 + s * (from.y - to.y) / 2;
	y1 = -s * (from.x - to.x) / 2 + c * (from.y - to.y) / 2;
	lambda = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
	if (lambda > 1) {
		rx *= fsqrt(lambda);
		ry *= fsqrt(lambda);
	}
	factor = (rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1) / (rx * rx * y1 * y1 + ry * ry * x1 * x1);
	factor = fsqrt(factor < 0 ? 0 : factor);
	if ((arc->arcSize == D2D1_ARC_SIZE_LARGE) == (arc->sweepDirection == D2D1_SWEEP_DIRECTION_CLOCKWISE))
		factor = -factor;
	cx1 = factor * rx * y1 / ry;
	cy1 = -factor * ry * x1 / rx;
	cx = c * cx1 - s * cy1 + (from.x + to.x) / 2;
	cy = s * cx1 + c * cy1 + (from.y + to.y) / 2;
	ux = (x1 - cx1) / rx; uy = (y1 - cy1) / ry;
	vx = (-x1 - cx1) / rx; vy = (-y1 - cy1) / ry;
	theta = atan2_(uy, ux);
	delta = atan2_(vy, vx) - theta;
	if (arc->sweepDirection == D2D1_SWEEP_DIRECTION_CLOCKWISE && delta < 0)
		delta += 2 * PI;
	else if (arc->sweepDirection != D2D1_SWEEP_DIRECTION_CLOCKWISE && delta > 0)
		delta -= 2 * PI;
	segments_f = fabs_(delta) / (PI / 2);
	segments = (int)segments_f;
	if ((float)segments < segments_f)
		++segments;
	if (segments < 1)
		segments = 1;
	for (index = 0; index < segments; ++index) {
		const float a0 = theta + delta * index / segments, a1 = theta + delta * (index + 1) / segments;
		const float half = (a1 - a0) / 2;
		float s0, c0, s1, c1, sh, ch, k;
		D2D1_POINT_2F p1, p2, p3;
		sincos_(a0, &s0, &c0);
		sincos_(a1, &s1, &c1);
		sincos_(half, &sh, &ch);
		k = 4.0f / 3.0f * (1 - ch) / (sh == 0 ? 1 : sh);
		/* The points on the unit circle, stretched by the radii, turned by the rotation and moved to the center. */
		{
			const float e[3][2] = {{c0 - k * s0, s0 + k * c0}, {c1 + k * s1, s1 - k * c1}, {c1, s1}};
			D2D1_POINT_2F *out[3] = {&p1, &p2, &p3};
			int point;
			for (point = 0; point < 3; ++point) {
				const float px = e[point][0] * rx, py = e[point][1] * ry;
				out[point]->x = c * px - s * py + cx;
				out[point]->y = s * px + c * py + cy;
			}
		}
		if (index == segments - 1)
			p3 = to;
		path_cubic(path, p1, p2, p3);
	}
}

/* ---- point tests: the path flattened into lines, then crossings counted ---- */
struct flat {
	D2D1_POINT_2F *points;
	UINT32 *starts; /* where each figure begins */
	UINT32 count, figures, capacity, figure_capacity;
};

static void flat_add(struct flat *flat, D2D1_POINT_2F p)
{
	if (flat->count == flat->capacity) {
		const UINT32 capacity = flat->capacity ? flat->capacity * 2 : 128;
		D2D1_POINT_2F *grown = GROW(flat->points, capacity * sizeof(*grown));
		if (!grown)
			return;
		flat->points = grown;
		flat->capacity = capacity;
	}
	flat->points[flat->count++] = p;
}

static void flat_figure(struct flat *flat)
{
	if (flat->figures == flat->figure_capacity) {
		const UINT32 capacity = flat->figure_capacity ? flat->figure_capacity * 2 : 16;
		UINT32 *grown = GROW(flat->starts, capacity * sizeof(*grown));
		if (!grown)
			return;
		flat->starts = grown;
		flat->figure_capacity = capacity;
	}
	flat->starts[flat->figures++] = flat->count;
}

static void flatten(const struct path *path, const D2D1_MATRIX_3X2_F *m, float tolerance, struct flat *flat)
{
	UINT32 at = 0;
	D2D1_POINT_2F current = {0, 0};
	memset(flat, 0, sizeof(*flat));
	if (tolerance <= 0)
		tolerance = 0.25f;
	while (at < path->count) {
		const UINT32 verb = (UINT32)path->data[at++];
		D2D1_POINT_2F p[3];
		int n = verb <= 1 ? 1 : verb == 2 ? 2 : verb == 3 ? 3 : 0, index;
		for (index = 0; index < n; ++index) {
			p[index].x = path->data[at++];
			p[index].y = path->data[at++];
			if (m)
				p[index] = apply(m, p[index]);
		}
		if (verb == 0) {
			flat_figure(flat);
			flat_add(flat, p[0]);
			current = p[0];
		} else if (verb == 1) {
			flat_add(flat, p[0]);
			current = p[0];
		} else if (verb == 2 || verb == 3) {
			/* Enough steps that no chord strays further than the tolerance from the curve. */
			const D2D1_POINT_2F c1 = verb == 2 ? p[0] : p[0], c2 = verb == 2 ? p[0] : p[1], end = verb == 2 ? p[1] : p[2];
			const float span = fabs_(c1.x - current.x) + fabs_(c1.y - current.y) + fabs_(c2.x - c1.x) + fabs_(c2.y - c1.y) +
				fabs_(end.x - c2.x) + fabs_(end.y - c2.y);
			int steps = (int)(fsqrt(span / tolerance) * 2) + 1, step;
			if (steps > 256) steps = 256;
			for (step = 1; step <= steps; ++step) {
				const float t = (float)step / steps, u = 1 - t;
				D2D1_POINT_2F q;
				if (verb == 2) {
					q.x = u * u * current.x + 2 * u * t * c1.x + t * t * end.x;
					q.y = u * u * current.y + 2 * u * t * c1.y + t * t * end.y;
				} else {
					q.x = u * u * u * current.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * end.x;
					q.y = u * u * u * current.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * end.y;
				}
				flat_add(flat, q);
			}
			current = end;
		}
	}
}

static void flat_free(struct flat *flat)
{
	FREE(flat->points);
	FREE(flat->starts);
}

/* Winding number of a point: every figure counts as closed. */
static BOOL flat_contains(const struct flat *flat, D2D1_POINT_2F p, D2D1_FILL_MODE fill)
{
	int winding = 0;
	UINT32 figure;
	for (figure = 0; figure < flat->figures; ++figure) {
		const UINT32 begin = flat->starts[figure], end = figure + 1 < flat->figures ? flat->starts[figure + 1] : flat->count;
		UINT32 index;
		for (index = begin; index < end; ++index) {
			const D2D1_POINT_2F a = flat->points[index], b = flat->points[index + 1 < end ? index + 1 : begin];
			if (a.y <= p.y) {
				if (b.y > p.y && (b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y) > 0)
					++winding;
			} else if (b.y <= p.y && (b.x - a.x) * (p.y - a.y) - (p.x - a.x) * (b.y - a.y) < 0) {
				--winding;
			}
		}
	}
	return fill == D2D1_FILL_MODE_WINDING ? winding != 0 : (winding & 1) != 0;
}

/* Whether a point lies within half the stroke width of any segment. */
static BOOL flat_near(const struct flat *flat, D2D1_POINT_2F p, float distance, BOOL closed)
{
	UINT32 figure;
	for (figure = 0; figure < flat->figures; ++figure) {
		const UINT32 begin = flat->starts[figure], end = figure + 1 < flat->figures ? flat->starts[figure + 1] : flat->count;
		UINT32 index;
		for (index = begin; index + 1 < end || (closed && index < end); ++index) {
			const D2D1_POINT_2F a = flat->points[index], b = flat->points[index + 1 < end ? index + 1 : begin];
			const float dx = b.x - a.x, dy = b.y - a.y, length2 = dx * dx + dy * dy;
			float t = length2 > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / length2 : 0, qx, qy;
			if (t < 0) t = 0;
			if (t > 1) t = 1;
			qx = a.x + t * dx - p.x;
			qy = a.y + t * dy - p.y;
			if (qx * qx + qy * qy <= distance * distance)
				return TRUE;
		}
	}
	return FALSE;
}

/* ---- the objects: a table, a count, how to end, and the interfaces they answer for ---- */
struct object {
	void **vtbl;
	LONG refs;
	void (*destroy)(struct object *self);
	const GUID *const *iids;
	size_t iid_count;
	IUnknown *factory;
};

static void object_init(struct object *self, void **table, void (*destroy)(struct object *), const GUID *const *iids, size_t count, IUnknown *factory)
{
	self->vtbl = table;
	self->refs = 1;
	self->destroy = destroy;
	self->iids = iids;
	self->iid_count = count;
	self->factory = factory;
	if (factory)
		IUnknown_AddRef(factory);
}

static HRESULT STDMETHODCALLTYPE object_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct object *self = iface;
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || any_guid(riid, self->iids, self->iid_count)) {
		InterlockedIncrement(&self->refs);
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return no_interface(riid);
}

static ULONG STDMETHODCALLTYPE object_AddRef(void *iface)
{
	return (ULONG)InterlockedIncrement(&((struct object *)iface)->refs);
}

static ULONG STDMETHODCALLTYPE object_Release(void *iface)
{
	struct object *self = iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		IUnknown *factory = self->factory;
		if (self->destroy)
			self->destroy(self);
		FREE(self);
		if (factory)
			IUnknown_Release(factory);
	}
	return (ULONG)refs;
}

/* ID2D1Resource::GetFactory: every resource names the factory it came from. */
static void STDMETHODCALLTYPE object_GetFactory(void *iface, ID2D1Factory **factory)
{
	struct object *self = iface;
	*factory = (ID2D1Factory *)self->factory;
	if (self->factory)
		IUnknown_AddRef(self->factory);
}

static void set_unknown(void **table)
{
	table[0] = (void *)object_QueryInterface;
	table[1] = (void *)object_AddRef;
	table[2] = (void *)object_Release;
}

static void set_resource(void **table)
{
	set_unknown(table);
	table[3] = (void *)object_GetFactory;
}

/* ---- stroke styles ---- */
struct stroke {
	struct object base;
	D2D1_STROKE_STYLE_PROPERTIES1 properties;
	float *dashes;
	UINT32 dash_count;
};

static void stroke_destroy(struct object *base)
{
	FREE(((struct stroke *)base)->dashes);
}

static D2D1_CAP_STYLE STDMETHODCALLTYPE stroke_GetStartCap(void *iface) { return ((struct stroke *)iface)->properties.startCap; }
static D2D1_CAP_STYLE STDMETHODCALLTYPE stroke_GetEndCap(void *iface) { return ((struct stroke *)iface)->properties.endCap; }
static D2D1_CAP_STYLE STDMETHODCALLTYPE stroke_GetDashCap(void *iface) { return ((struct stroke *)iface)->properties.dashCap; }
static FLOAT STDMETHODCALLTYPE stroke_GetMiterLimit(void *iface) { return ((struct stroke *)iface)->properties.miterLimit; }
static D2D1_LINE_JOIN STDMETHODCALLTYPE stroke_GetLineJoin(void *iface) { return ((struct stroke *)iface)->properties.lineJoin; }
static FLOAT STDMETHODCALLTYPE stroke_GetDashOffset(void *iface) { return ((struct stroke *)iface)->properties.dashOffset; }
static D2D1_DASH_STYLE STDMETHODCALLTYPE stroke_GetDashStyle(void *iface) { return ((struct stroke *)iface)->properties.dashStyle; }
static UINT32 STDMETHODCALLTYPE stroke_GetDashesCount(void *iface) { return ((struct stroke *)iface)->dash_count; }
static void STDMETHODCALLTYPE stroke_GetDashes(void *iface, FLOAT *dashes, UINT32 count)
{
	struct stroke *self = iface;
	UINT32 index;
	for (index = 0; index < count; ++index)
		dashes[index] = index < self->dash_count ? self->dashes[index] : 0;
}
static D2D1_STROKE_TRANSFORM_TYPE STDMETHODCALLTYPE stroke_GetStrokeTransformType(void *iface) { return ((struct stroke *)iface)->properties.transformType; }

static void **stroke_table;
static const GUID *const stroke_iids[] = {&IID_ID2D1Resource, &IID_ID2D1StrokeStyle, &IID_ID2D1StrokeStyle1};

static HRESULT make_stroke(IUnknown *factory, const D2D1_STROKE_STYLE_PROPERTIES1 *properties, const FLOAT *dashes, UINT32 count, void **out)
{
	struct stroke *self = ALLOC(sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	object_init(&self->base, stroke_table, stroke_destroy, stroke_iids, 3, factory);
	self->properties = *properties;
	if (properties->dashStyle == D2D1_DASH_STYLE_CUSTOM && count) {
		self->dashes = ALLOC(count * sizeof(float));
		memcpy(self->dashes, dashes, count * sizeof(float));
		self->dash_count = count;
	}
	*out = self;
	return S_OK;
}

/* The dash pattern in units of the stroke width, as the predefined styles define it; the command gets lengths. */
static UINT32 stroke_pattern(const struct stroke *stroke, float width, float *out)
{
	static const float dash[] = {2, 2}, dot[] = {0, 2}, dash_dot[] = {2, 2, 0, 2}, dash_dot_dot[] = {2, 2, 0, 2, 0, 2};
	const float *pattern = NULL;
	UINT32 count = 0, index;
	if (!stroke)
		return 0;
	switch (stroke->properties.dashStyle) {
	case D2D1_DASH_STYLE_DASH: pattern = dash; count = 2; break;
	case D2D1_DASH_STYLE_DOT: pattern = dot; count = 2; break;
	case D2D1_DASH_STYLE_DASH_DOT: pattern = dash_dot; count = 4; break;
	case D2D1_DASH_STYLE_DASH_DOT_DOT: pattern = dash_dot_dot; count = 6; break;
	case D2D1_DASH_STYLE_CUSTOM: pattern = stroke->dashes; count = stroke->dash_count > 64 ? 64 : stroke->dash_count; break;
	default: return 0;
	}
	if (count & 1) {
		/* An odd pattern repeats twice to pair every dash with a gap. */
		for (index = 0; index < count * 2 && index < 64; ++index)
			out[index] = pattern[index % count] * width;
		return count * 2 > 64 ? 64 : count * 2;
	}
	for (index = 0; index < count; ++index)
		out[index] = pattern[index] * width;
	return count;
}

/* ---- geometries ---- */
enum { GEOMETRY_RECTANGLE, GEOMETRY_ROUNDED, GEOMETRY_ELLIPSE, GEOMETRY_PATH, GEOMETRY_GROUP, GEOMETRY_TRANSFORMED };

struct geometry {
	struct object base;
	int kind;
	struct path path; /* the shape in its own space */
	D2D1_RECT_F rect;
	D2D1_ROUNDED_RECT rounded;
	D2D1_ELLIPSE ellipse;
	D2D1_MATRIX_3X2_F transform; /* a transformed geometry's matrix */
	struct geometry *source;
	struct geometry **members;
	UINT32 member_count;
	/* A path geometry: open while its sink is, then fixed; its figures and segments are counted. */
	int state;
	UINT32 figures, segments;
	/* A group or a transformed geometry over a path that was not closed yet: it takes on what the path becomes. */
	BOOL follows;
};

static void geometry_destroy(struct object *base)
{
	struct geometry *self = (struct geometry *)base;
	UINT32 index;
	path_free(&self->path);
	if (self->source)
		object_Release(self->source);
	for (index = 0; index < self->member_count; ++index)
		object_Release(self->members[index]);
	FREE(self->members);
}

/* Makes the shape of a group or of a transformed geometry out of those it stands on. */
static void derive(struct geometry *self)
{
	const D2D1_FILL_MODE fill = self->path.fill;
	UINT32 index;
	path_free(&self->path);
	self->path.fill = fill;
	self->follows = FALSE;
	for (index = 0; index < self->member_count; ++index) {
		struct geometry *member = self->members[index];
		if (member->follows)
			derive(member);
		self->follows |= member->follows || (member->kind == GEOMETRY_PATH && member->state != 2);
		if (member->path.count)
			path_put(&self->path, member->path.data, member->path.count);
	}
	if (self->source) {
		if (self->source->follows)
			derive(self->source);
		self->follows = self->source->follows || (self->source->kind == GEOMETRY_PATH && self->source->state != 2);
		path_copy(&self->path, &self->source->path);
		path_transform(&self->path, &self->transform);
	}
}

static struct geometry *geometry_of(void *iface)
{
	struct geometry *self = iface;
	if (self->follows)
		derive(self);
	return self;
}

static HRESULT STDMETHODCALLTYPE geometry_GetBounds(void *iface, const D2D1_MATRIX_3X2_F *transform, D2D1_RECT_F *bounds)
{
	*bounds = path_bounds(&geometry_of(iface)->path, transform);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_GetWidenedBounds(void *iface, FLOAT width, ID2D1StrokeStyle *stroke, const D2D1_MATRIX_3X2_F *transform,
	FLOAT tolerance, D2D1_RECT_F *bounds)
{
	*bounds = path_bounds(&geometry_of(iface)->path, transform);
	if (bounds->left <= bounds->right) {
		/* Half the width on every side, more where miters may reach. */
		const float grow = width * (stroke && ((struct stroke *)stroke)->properties.lineJoin == D2D1_LINE_JOIN_MITER ?
			((struct stroke *)stroke)->properties.miterLimit : 1);
		bounds->left -= grow;
		bounds->top -= grow;
		bounds->right += grow;
		bounds->bottom += grow;
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_FillContainsPoint(void *iface, D2D1_POINT_2F point, const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance,
	BOOL *contains)
{
	struct geometry *self = geometry_of(iface);
	struct flat flat;
	flatten(&self->path, transform, tolerance, &flat);
	*contains = flat_contains(&flat, point, self->path.fill);
	flat_free(&flat);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_StrokeContainsPoint(void *iface, D2D1_POINT_2F point, FLOAT width, ID2D1StrokeStyle *stroke,
	const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance, BOOL *contains)
{
	struct geometry *self = geometry_of(iface);
	struct flat flat;
	flatten(&self->path, transform, tolerance, &flat);
	*contains = flat_near(&flat, point, width / 2 + (tolerance > 0 ? tolerance : 0.25f), TRUE);
	flat_free(&flat);
	return S_OK;
}

/* Feeds a path to a simplified sink: lines and cubic curves, or only lines when the curves are flattened. */
static HRESULT replay(const struct path *path, const D2D1_MATRIX_3X2_F *transform, BOOL lines_only, float tolerance, ID2D1SimplifiedGeometrySink *sink)
{
	UINT32 at = 0;
	BOOL open = FALSE;
	D2D1_POINT_2F current = {0, 0};
	ID2D1SimplifiedGeometrySink_SetFillMode(sink, path->fill);
	while (at < path->count) {
		const UINT32 verb = (UINT32)path->data[at++];
		D2D1_POINT_2F p[3];
		int n = verb <= 1 ? 1 : verb == 2 ? 2 : verb == 3 ? 3 : 0, index;
		for (index = 0; index < n; ++index) {
			p[index].x = path->data[at++];
			p[index].y = path->data[at++];
			if (transform)
				p[index] = apply(transform, p[index]);
		}
		if (verb == 0) {
			if (open)
				ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
			ID2D1SimplifiedGeometrySink_BeginFigure(sink, p[0], D2D1_FIGURE_BEGIN_FILLED);
			open = TRUE;
			current = p[0];
		} else if (verb == 1) {
			ID2D1SimplifiedGeometrySink_AddLines(sink, p, 1);
			current = p[0];
		} else if (verb == 2 || verb == 3) {
			const D2D1_POINT_2F end = verb == 2 ? p[1] : p[2];
			D2D1_BEZIER_SEGMENT bezier;
			if (verb == 2) {
				bezier.point1.x = current.x + 2.0f / 3 * (p[0].x - current.x);
				bezier.point1.y = current.y + 2.0f / 3 * (p[0].y - current.y);
				bezier.point2.x = end.x + 2.0f / 3 * (p[0].x - end.x);
				bezier.point2.y = end.y + 2.0f / 3 * (p[0].y - end.y);
			} else {
				bezier.point1 = p[0];
				bezier.point2 = p[1];
			}
			bezier.point3 = end;
			if (lines_only) {
				int steps = 16, step;
				for (step = 1; step <= steps; ++step) {
					const float t = (float)step / steps, u = 1 - t;
					D2D1_POINT_2F q;
					q.x = u * u * u * current.x + 3 * u * u * t * bezier.point1.x + 3 * u * t * t * bezier.point2.x + t * t * t * end.x;
					q.y = u * u * u * current.y + 3 * u * u * t * bezier.point1.y + 3 * u * t * t * bezier.point2.y + t * t * t * end.y;
					ID2D1SimplifiedGeometrySink_AddLines(sink, &q, 1);
				}
			} else {
				ID2D1SimplifiedGeometrySink_AddBeziers(sink, &bezier, 1);
			}
			current = end;
		} else if (verb == 4 && open) {
			ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_CLOSED);
			open = FALSE;
		}
	}
	if (open)
		ID2D1SimplifiedGeometrySink_EndFigure(sink, D2D1_FIGURE_END_OPEN);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_Simplify(void *iface, D2D1_GEOMETRY_SIMPLIFICATION_OPTION option, const D2D1_MATRIX_3X2_F *transform,
	FLOAT tolerance, ID2D1SimplifiedGeometrySink *sink)
{
	return replay(&geometry_of(iface)->path, transform, option == D2D1_GEOMETRY_SIMPLIFICATION_OPTION_LINES, tolerance, sink);
}

/* Two paths combined by the host (union, intersection, exclusive or, exclusion), the result fed to a sink. */
static HRESULT combine_paths(const struct path *one, const struct path *two, D2D1_COMBINE_MODE mode, const D2D1_MATRIX_3X2_F *transform,
	ID2D1SimplifiedGeometrySink *sink)
{
	const DWORD fills = (one->fill == D2D1_FILL_MODE_WINDING ? 1 : 0) | (two->fill == D2D1_FILL_MODE_WINDING ? 2 : 0);
	DWORD answer = RavenPathCombine(one->data, one->count, two->data, two->count, fills, (DWORD)mode, NULL, 0), count;
	struct path result = {0};
	HRESULT hr;
	if (answer == 0x7fffffff)
		return E_FAIL;
	count = answer & 0x7fffffff;
	if (count) {
		result.data = ALLOC(count * sizeof(float));
		if (!result.data)
			return E_OUTOFMEMORY;
		result.capacity = count;
		answer = RavenPathCombine(one->data, one->count, two->data, two->count, fills, (DWORD)mode, result.data, count);
		result.count = answer & 0x7fffffff;
	}
	result.fill = (answer >> 31) ? D2D1_FILL_MODE_WINDING : D2D1_FILL_MODE_ALTERNATE;
	hr = replay(&result, transform, FALSE, 0, sink);
	path_free(&result);
	return hr;
}

static HRESULT STDMETHODCALLTYPE geometry_CombineWithGeometry(void *iface, ID2D1Geometry *input, D2D1_COMBINE_MODE mode,
	const D2D1_MATRIX_3X2_F *input_transform, FLOAT tolerance, ID2D1SimplifiedGeometrySink *sink)
{
	struct geometry *self = geometry_of(iface);
	struct path other;
	HRESULT hr;
	if (!input || !sink)
		return E_INVALIDARG;
	path_copy(&other, &geometry_of(input)->path);
	if (input_transform)
		path_transform(&other, input_transform);
	hr = combine_paths(&self->path, &other, mode, NULL, sink);
	path_free(&other);
	return hr;
}

/* The area a stroke of the geometry covers, as figures to fill: the host strokes the path with the width and style. */
static HRESULT STDMETHODCALLTYPE geometry_Widen(void *iface, FLOAT width, ID2D1StrokeStyle *style, const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance,
	ID2D1SimplifiedGeometrySink *sink)
{
	struct geometry *self = geometry_of(iface);
	struct stroke *pattern = (struct stroke *)style;
	float stroke[7 + 64];
	struct path source, result = {0};
	DWORD answer, count;
	HRESULT hr;
	memset(stroke, 0, sizeof(stroke));
	stroke[0] = width;
	stroke[4] = 10;
	if (pattern) {
		stroke[1] = (float)pattern->properties.startCap;
		stroke[2] = (float)pattern->properties.endCap;
		stroke[3] = (float)pattern->properties.lineJoin;
		stroke[4] = pattern->properties.miterLimit;
		stroke[5] = pattern->properties.dashOffset * width;
		stroke[6] = (float)stroke_pattern(pattern, width, stroke + 7);
	}
	/* The stroke is taken in the space the transform leads to, as Direct2D widens a transformed geometry. */
	path_copy(&source, &self->path);
	if (transform)
		path_transform(&source, transform);
	answer = RavenPathWiden(source.data, source.count, source.fill == D2D1_FILL_MODE_WINDING, stroke, 7 + (DWORD)stroke[6], NULL, 0);
	if (answer == 0x7fffffff) {
		path_free(&source);
		return E_FAIL;
	}
	count = answer & 0x7fffffff;
	if (count && (result.data = ALLOC(count * sizeof(float)))) {
		result.capacity = count;
		answer = RavenPathWiden(source.data, source.count, source.fill == D2D1_FILL_MODE_WINDING, stroke, 7 + (DWORD)stroke[6], result.data, count);
		result.count = answer & 0x7fffffff;
	}
	result.fill = (answer >> 31) ? D2D1_FILL_MODE_WINDING : D2D1_FILL_MODE_ALTERNATE;
	hr = replay(&result, NULL, FALSE, 0, sink);
	path_free(&result);
	path_free(&source);
	return hr;
}

/* The outline: the figures with their overlaps merged, as the union with nothing gives them. */
static HRESULT STDMETHODCALLTYPE geometry_Outline(void *iface, const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance, ID2D1SimplifiedGeometrySink *sink)
{
	struct path empty = {0};
	empty.fill = D2D1_FILL_MODE_ALTERNATE;
	return combine_paths(&geometry_of(iface)->path, &empty, D2D1_COMBINE_MODE_UNION, transform, sink);
}

/* The area of the flattened figures, by the shoelace formula; the length, by summing the segments. */
static HRESULT STDMETHODCALLTYPE geometry_ComputeArea(void *iface, const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance, FLOAT *area)
{
	struct flat flat;
	UINT32 figure;
	float total = 0;
	flatten(&geometry_of(iface)->path, transform, tolerance, &flat);
	for (figure = 0; figure < flat.figures; ++figure) {
		const UINT32 begin = flat.starts[figure], end = figure + 1 < flat.figures ? flat.starts[figure + 1] : flat.count;
		UINT32 index;
		float sum = 0;
		for (index = begin; index < end; ++index) {
			const D2D1_POINT_2F a = flat.points[index], b = flat.points[index + 1 < end ? index + 1 : begin];
			sum += a.x * b.y - b.x * a.y;
		}
		total += fabs_(sum) / 2;
	}
	flat_free(&flat);
	*area = total;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_ComputeLength(void *iface, const D2D1_MATRIX_3X2_F *transform, FLOAT tolerance, FLOAT *length)
{
	struct flat flat;
	UINT32 figure;
	float total = 0;
	flatten(&geometry_of(iface)->path, transform, tolerance, &flat);
	for (figure = 0; figure < flat.figures; ++figure) {
		const UINT32 begin = flat.starts[figure], end = figure + 1 < flat.figures ? flat.starts[figure + 1] : flat.count;
		UINT32 index;
		for (index = begin; index + 1 < end; ++index) {
			const float dx = flat.points[index + 1].x - flat.points[index].x, dy = flat.points[index + 1].y - flat.points[index].y;
			total += fsqrt(dx * dx + dy * dy);
		}
	}
	flat_free(&flat);
	*length = total;
	return S_OK;
}

static void STDMETHODCALLTYPE geometry_GetRect(void *iface, D2D1_RECT_F *rect) { *rect = geometry_of(iface)->rect; }
static void STDMETHODCALLTYPE geometry_GetRoundedRect(void *iface, D2D1_ROUNDED_RECT *rect) { *rect = geometry_of(iface)->rounded; }
static void STDMETHODCALLTYPE geometry_GetEllipse(void *iface, D2D1_ELLIPSE *ellipse) { *ellipse = geometry_of(iface)->ellipse; }
static void STDMETHODCALLTYPE geometry_GetSourceGeometry(void *iface, ID2D1Geometry **source)
{
	struct geometry *self = geometry_of(iface);
	*source = (ID2D1Geometry *)self->source;
	if (self->source)
		object_AddRef(self->source);
}
static void STDMETHODCALLTYPE geometry_GetTransform(void *iface, D2D1_MATRIX_3X2_F *transform) { *transform = geometry_of(iface)->transform; }
static D2D1_FILL_MODE STDMETHODCALLTYPE geometry_GetFillMode(void *iface) { return geometry_of(iface)->path.fill; }
static UINT32 STDMETHODCALLTYPE geometry_GetSourceGeometryCount(void *iface) { return geometry_of(iface)->member_count; }
static void STDMETHODCALLTYPE geometry_GetSourceGeometries(void *iface, ID2D1Geometry **out, UINT32 count)
{
	struct geometry *self = geometry_of(iface);
	UINT32 index;
	for (index = 0; index < count; ++index) {
		out[index] = index < self->member_count ? (ID2D1Geometry *)self->members[index] : NULL;
		if (out[index])
			object_AddRef(out[index]);
	}
}
static HRESULT STDMETHODCALLTYPE geometry_GetSegmentCount(void *iface, UINT32 *count)
{
	struct geometry *self = geometry_of(iface);
	if (self->state != 2)
		return D2DERR_WRONG_STATE;
	*count = self->segments;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE geometry_GetFigureCount(void *iface, UINT32 *count)
{
	struct geometry *self = geometry_of(iface);
	if (self->state != 2)
		return D2DERR_WRONG_STATE;
	*count = self->figures;
	return S_OK;
}

static void **rectangle_table, **rounded_table, **ellipse_table, **path_table, **group_table, **transformed_table, **sink_table;
static const GUID *const rectangle_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1RectangleGeometry};
static const GUID *const rounded_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1RoundedRectangleGeometry};
static const GUID *const ellipse_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1EllipseGeometry};
static const GUID *const path_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1PathGeometry, &IID_ID2D1PathGeometry1};
static const GUID *const group_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1GeometryGroup};
static const GUID *const transformed_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Geometry, &IID_ID2D1TransformedGeometry};

static struct geometry *make_geometry(IUnknown *factory, int kind)
{
	struct geometry *self = ALLOC(sizeof(*self));
	void **table = kind == GEOMETRY_RECTANGLE ? rectangle_table : kind == GEOMETRY_ROUNDED ? rounded_table : kind == GEOMETRY_ELLIPSE ? ellipse_table :
		kind == GEOMETRY_PATH ? path_table : kind == GEOMETRY_GROUP ? group_table : transformed_table;
	const GUID *const *iids = kind == GEOMETRY_RECTANGLE ? rectangle_iids : kind == GEOMETRY_ROUNDED ? rounded_iids : kind == GEOMETRY_ELLIPSE ?
		ellipse_iids : kind == GEOMETRY_PATH ? path_iids : kind == GEOMETRY_GROUP ? group_iids : transformed_iids;
	if (!self)
		return NULL;
	object_init(&self->base, table, geometry_destroy, iids, kind == GEOMETRY_PATH ? 4 : 3, factory);
	self->kind = kind;
	self->path.fill = D2D1_FILL_MODE_ALTERNATE;
	self->transform = identity;
	return self;
}

/* ---- the sink a path geometry is written through ---- */
struct sink {
	struct object base;
	struct geometry *geometry;
	D2D1_POINT_2F current;
	BOOL in_figure;
};

static void sink_destroy(struct object *base)
{
	object_Release(((struct sink *)base)->geometry);
}

static struct geometry *sink_target(void *iface)
{
	return ((struct sink *)iface)->geometry;
}

static void STDMETHODCALLTYPE sink_SetFillMode(void *iface, D2D1_FILL_MODE mode) { sink_target(iface)->path.fill = mode; }
static void STDMETHODCALLTYPE sink_SetSegmentFlags(void *iface, D2D1_PATH_SEGMENT flags) {}
static void STDMETHODCALLTYPE sink_BeginFigure(void *iface, D2D1_POINT_2F start, D2D1_FIGURE_BEGIN begin)
{
	struct sink *self = iface;
	path_move(&self->geometry->path, start);
	self->current = start;
	self->in_figure = TRUE;
	++self->geometry->figures;
}
static void STDMETHODCALLTYPE sink_AddLines(void *iface, const D2D1_POINT_2F *points, UINT32 count)
{
	struct sink *self = iface;
	UINT32 index;
	for (index = 0; index < count; ++index)
		path_line(&self->geometry->path, points[index]);
	if (count)
		self->current = points[count - 1];
	self->geometry->segments += count;
}
static void STDMETHODCALLTYPE sink_AddBeziers(void *iface, const D2D1_BEZIER_SEGMENT *beziers, UINT32 count)
{
	struct sink *self = iface;
	UINT32 index;
	for (index = 0; index < count; ++index)
		path_cubic(&self->geometry->path, beziers[index].point1, beziers[index].point2, beziers[index].point3);
	if (count)
		self->current = beziers[count - 1].point3;
	self->geometry->segments += count;
}
static void STDMETHODCALLTYPE sink_EndFigure(void *iface, D2D1_FIGURE_END end)
{
	struct sink *self = iface;
	if (end == D2D1_FIGURE_END_CLOSED)
		path_close(&self->geometry->path);
	self->in_figure = FALSE;
}
static HRESULT STDMETHODCALLTYPE sink_Close(void *iface)
{
	struct sink *self = iface;
	if (self->geometry->state != 1)
		return D2DERR_WRONG_STATE;
	self->geometry->state = 2;
	return S_OK;
}
static void STDMETHODCALLTYPE sink_AddLine(void *iface, D2D1_POINT_2F point) { sink_AddLines(iface, &point, 1); }
static void STDMETHODCALLTYPE sink_AddBezier(void *iface, const D2D1_BEZIER_SEGMENT *bezier) { sink_AddBeziers(iface, bezier, 1); }
static void STDMETHODCALLTYPE sink_AddQuadraticBeziers(void *iface, const D2D1_QUADRATIC_BEZIER_SEGMENT *beziers, UINT32 count)
{
	struct sink *self = iface;
	UINT32 index;
	for (index = 0; index < count; ++index)
		path_quad(&self->geometry->path, beziers[index].point1, beziers[index].point2);
	if (count)
		self->current = beziers[count - 1].point2;
	self->geometry->segments += count;
}
static void STDMETHODCALLTYPE sink_AddQuadraticBezier(void *iface, const D2D1_QUADRATIC_BEZIER_SEGMENT *bezier) { sink_AddQuadraticBeziers(iface, bezier, 1); }
static void STDMETHODCALLTYPE sink_AddArc(void *iface, const D2D1_ARC_SEGMENT *arc)
{
	struct sink *self = iface;
	path_arc(&self->geometry->path, self->current, arc);
	self->current = arc->point;
	++self->geometry->segments;
}

static const GUID *const sink_iids[] = {&IID_ID2D1SimplifiedGeometrySink, &IID_ID2D1GeometrySink};

static HRESULT STDMETHODCALLTYPE geometry_Open(void *iface, ID2D1GeometrySink **out)
{
	struct geometry *self = geometry_of(iface);
	struct sink *sink;
	if (self->state != 0)
		return D2DERR_WRONG_STATE;
	if (!(sink = ALLOC(sizeof(*sink))))
		return E_OUTOFMEMORY;
	object_init(&sink->base, sink_table, sink_destroy, sink_iids, 2, NULL);
	sink->geometry = self;
	object_AddRef(self);
	self->state = 1;
	*out = (ID2D1GeometrySink *)sink;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE geometry_Stream(void *iface, ID2D1GeometrySink *sink)
{
	struct geometry *self = geometry_of(iface);
	if (self->state != 2)
		return D2DERR_WRONG_STATE;
	return replay(&self->path, NULL, FALSE, 0, (ID2D1SimplifiedGeometrySink *)sink);
}

/* Geometry slots shared by every kind (ID2D1Geometry, 4 to 16). */
static void set_geometry(void **table)
{
	set_resource(table);
	table[ID2D1RectangleGeometry_GetBounds_slot] = (void *)geometry_GetBounds;
	table[ID2D1RectangleGeometry_GetWidenedBounds_slot] = (void *)geometry_GetWidenedBounds;
	table[ID2D1RectangleGeometry_StrokeContainsPoint_slot] = (void *)geometry_StrokeContainsPoint;
	table[ID2D1RectangleGeometry_FillContainsPoint_slot] = (void *)geometry_FillContainsPoint;
	table[ID2D1RectangleGeometry_Simplify_slot] = (void *)geometry_Simplify;
	table[ID2D1RectangleGeometry_ComputeArea_slot] = (void *)geometry_ComputeArea;
	table[ID2D1RectangleGeometry_ComputeLength_slot] = (void *)geometry_ComputeLength;
	table[ID2D1RectangleGeometry_CombineWithGeometry_slot] = (void *)geometry_CombineWithGeometry;
	table[ID2D1RectangleGeometry_Outline_slot] = (void *)geometry_Outline;
	table[ID2D1RectangleGeometry_Widen_slot] = (void *)geometry_Widen;
}

static void build_geometry_tables(void)
{
	rectangle_table = make_table(ID2D1RectangleGeometry_table, ID2D1RectangleGeometry_methods);
	set_geometry(rectangle_table);
	rectangle_table[ID2D1RectangleGeometry_GetRect_slot] = (void *)geometry_GetRect;
	rounded_table = make_table(ID2D1RoundedRectangleGeometry_table, ID2D1RoundedRectangleGeometry_methods);
	set_geometry(rounded_table);
	rounded_table[ID2D1RoundedRectangleGeometry_GetRoundedRect_slot] = (void *)geometry_GetRoundedRect;
	ellipse_table = make_table(ID2D1EllipseGeometry_table, ID2D1EllipseGeometry_methods);
	set_geometry(ellipse_table);
	ellipse_table[ID2D1EllipseGeometry_GetEllipse_slot] = (void *)geometry_GetEllipse;
	path_table = make_table(ID2D1PathGeometry1_table, ID2D1PathGeometry1_methods);
	set_geometry(path_table);
	path_table[ID2D1PathGeometry1_Open_slot] = (void *)geometry_Open;
	path_table[ID2D1PathGeometry1_Stream_slot] = (void *)geometry_Stream;
	path_table[ID2D1PathGeometry1_GetSegmentCount_slot] = (void *)geometry_GetSegmentCount;
	path_table[ID2D1PathGeometry1_GetFigureCount_slot] = (void *)geometry_GetFigureCount;
	group_table = make_table(ID2D1GeometryGroup_table, ID2D1GeometryGroup_methods);
	set_geometry(group_table);
	group_table[ID2D1GeometryGroup_GetFillMode_slot] = (void *)geometry_GetFillMode;
	group_table[ID2D1GeometryGroup_GetSourceGeometryCount_slot] = (void *)geometry_GetSourceGeometryCount;
	group_table[ID2D1GeometryGroup_GetSourceGeometries_slot] = (void *)geometry_GetSourceGeometries;
	transformed_table = make_table(ID2D1TransformedGeometry_table, ID2D1TransformedGeometry_methods);
	set_geometry(transformed_table);
	transformed_table[ID2D1TransformedGeometry_GetSourceGeometry_slot] = (void *)geometry_GetSourceGeometry;
	transformed_table[ID2D1TransformedGeometry_GetTransform_slot] = (void *)geometry_GetTransform;
	sink_table = make_table(ID2D1GeometrySink_table, ID2D1GeometrySink_methods);
	set_unknown(sink_table);
	sink_table[ID2D1GeometrySink_SetFillMode_slot] = (void *)sink_SetFillMode;
	sink_table[ID2D1GeometrySink_SetSegmentFlags_slot] = (void *)sink_SetSegmentFlags;
	sink_table[ID2D1GeometrySink_BeginFigure_slot] = (void *)sink_BeginFigure;
	sink_table[ID2D1GeometrySink_AddLines_slot] = (void *)sink_AddLines;
	sink_table[ID2D1GeometrySink_AddBeziers_slot] = (void *)sink_AddBeziers;
	sink_table[ID2D1GeometrySink_EndFigure_slot] = (void *)sink_EndFigure;
	sink_table[ID2D1GeometrySink_Close_slot] = (void *)sink_Close;
	sink_table[ID2D1GeometrySink_AddLine_slot] = (void *)sink_AddLine;
	sink_table[ID2D1GeometrySink_AddBezier_slot] = (void *)sink_AddBezier;
	sink_table[ID2D1GeometrySink_AddQuadraticBezier_slot] = (void *)sink_AddQuadraticBezier;
	sink_table[ID2D1GeometrySink_AddQuadraticBeziers_slot] = (void *)sink_AddQuadraticBeziers;
	sink_table[ID2D1GeometrySink_AddArc_slot] = (void *)sink_AddArc;
	stroke_table = make_table(ID2D1StrokeStyle1_table, ID2D1StrokeStyle1_methods);
	set_resource(stroke_table);
	stroke_table[ID2D1StrokeStyle1_GetStartCap_slot] = (void *)stroke_GetStartCap;
	stroke_table[ID2D1StrokeStyle1_GetEndCap_slot] = (void *)stroke_GetEndCap;
	stroke_table[ID2D1StrokeStyle1_GetDashCap_slot] = (void *)stroke_GetDashCap;
	stroke_table[ID2D1StrokeStyle1_GetMiterLimit_slot] = (void *)stroke_GetMiterLimit;
	stroke_table[ID2D1StrokeStyle1_GetLineJoin_slot] = (void *)stroke_GetLineJoin;
	stroke_table[ID2D1StrokeStyle1_GetDashOffset_slot] = (void *)stroke_GetDashOffset;
	stroke_table[ID2D1StrokeStyle1_GetDashStyle_slot] = (void *)stroke_GetDashStyle;
	stroke_table[ID2D1StrokeStyle1_GetDashesCount_slot] = (void *)stroke_GetDashesCount;
	stroke_table[ID2D1StrokeStyle1_GetDashes_slot] = (void *)stroke_GetDashes;
	stroke_table[ID2D1StrokeStyle1_GetStrokeTransformType_slot] = (void *)stroke_GetStrokeTransformType;
}

/* ---- gradient stops ---- */
struct stops {
	struct object base;
	D2D1_GRADIENT_STOP *stops;
	UINT32 count;
	D2D1_GAMMA gamma;
	D2D1_EXTEND_MODE extend;
};

static void stops_destroy(struct object *base)
{
	FREE(((struct stops *)base)->stops);
}

static UINT32 STDMETHODCALLTYPE stops_GetGradientStopCount(void *iface) { return ((struct stops *)iface)->count; }
static void STDMETHODCALLTYPE stops_GetGradientStops(void *iface, D2D1_GRADIENT_STOP *out, UINT32 count)
{
	struct stops *self = iface;
	memcpy(out, self->stops, (count < self->count ? count : self->count) * sizeof(*out));
}
static D2D1_GAMMA STDMETHODCALLTYPE stops_GetColorInterpolationGamma(void *iface) { return ((struct stops *)iface)->gamma; }
static D2D1_EXTEND_MODE STDMETHODCALLTYPE stops_GetExtendMode(void *iface) { return ((struct stops *)iface)->extend; }
static D2D1_COLOR_SPACE STDMETHODCALLTYPE stops_GetSpace(void *iface) { return D2D1_COLOR_SPACE_SRGB; }
static D2D1_BUFFER_PRECISION STDMETHODCALLTYPE stops_GetBufferPrecision(void *iface) { return D2D1_BUFFER_PRECISION_8BPC_UNORM; }
static D2D1_COLOR_INTERPOLATION_MODE STDMETHODCALLTYPE stops_GetColorInterpolationMode(void *iface) { return D2D1_COLOR_INTERPOLATION_MODE_STRAIGHT; }

static void **stops_table;
static const GUID *const stops_iids[] = {&IID_ID2D1Resource, &IID_ID2D1GradientStopCollection, &IID_ID2D1GradientStopCollection1};

static HRESULT make_stops(IUnknown *factory, const D2D1_GRADIENT_STOP *stops, UINT32 count, D2D1_GAMMA gamma, D2D1_EXTEND_MODE extend, void **out)
{
	struct stops *self;
	if (!count || !stops)
		return E_INVALIDARG;
	if (!(self = ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	object_init(&self->base, stops_table, stops_destroy, stops_iids, 3, factory);
	self->stops = ALLOC(count * sizeof(*stops));
	memcpy(self->stops, stops, count * sizeof(*stops));
	self->count = count;
	self->gamma = gamma;
	self->extend = extend;
	/* The stops in order of position, as Direct2D sorts them. */
	{
		UINT32 i, j;
		for (i = 1; i < count; ++i)
			for (j = i; j > 0 && self->stops[j].position < self->stops[j - 1].position; --j) {
				const D2D1_GRADIENT_STOP swap = self->stops[j];
				self->stops[j] = self->stops[j - 1];
				self->stops[j - 1] = swap;
			}
	}
	*out = self;
	return S_OK;
}

/* The texture behind a DXGI surface, as `iid`. A surface made for a subresource of a texture, as the compositor of the Windows App SDK draws
 * through, leads to it only through GetResource. */
static HRESULT dxgi_texture(IDXGISurface *surface, REFIID iid, void **out)
{
	IDXGISurface2 *part = NULL;
	UINT index = 0;
	HRESULT hr;
	if (SUCCEEDED(hr = IDXGISurface_QueryInterface(surface, iid, out)) ||
		FAILED(IDXGISurface_QueryInterface(surface, &IID_IDXGISurface2, (void **)&part)))
		return hr;
	hr = IDXGISurface2_GetResource(part, iid, out, &index);
	IDXGISurface2_Release(part);
	if (SUCCEEDED(hr) && index) {
		IUnknown_Release((IUnknown *)*out);
		*out = NULL;
		return unimplemented("IDXGISurface", "a surface for a subresource other than the first");
	}
	return hr;
}

/* ---- bitmaps: a host surface, its size in pixels and its resolution ---- */
/* A drawing an effect made that waits for the texture behind a bitmap. A program that shows its picture through an effect on a surface
 * of its swap chain draws it every frame: run aside, read back, written into the pixels kept here and sent to the texture again when
 * the frame ends, the picture crosses between the graphics card and memory three times. Kept instead, the drawing is made in the
 * texture itself when the frame ends, after the pixels drawn before it have gone there; what is drawn after it goes to pixels of its
 * own, clear where nothing was drawn, which are laid over the texture last. The pixels kept here then lack the drawing: a program
 * that draws on such a surface draws the whole of it each frame, as the buffers of a swap chain do not keep the last one. */
enum { HELD_DRAWS = 4 };

struct held_draw {
	/* A batch of the compositor's own Direct3D drawing (see composition_Batch), held, and the pixels it may draw in; or an effect's
	 * shader and its inputs. */
	IUnknown *batch;
	D3D11_RECT scissor;
	const BYTE *code;
	UINT32 size;
	BYTE *constants;
	UINT32 constant_size;
	struct shader_image images[SHADER_INPUTS];
	BYTE *bytes[SHADER_INPUTS];
	UINT32 count;
	/* The pixels drawn, in the transform's space, and where the first of them goes in the texture. */
	D2D1_RECT_L drawn;
	INT32 x, y;
};

struct bitmap {
	struct object base;
	DWORD surface;
	D2D1_SIZE_U pixels;
	D2D1_PIXEL_FORMAT format;
	float dpi_x, dpi_y;
	D2D1_BITMAP_OPTIONS options;
	IDXGISurface *dxgi;
	BYTE *mapped;
	UINT32 mapped_pitch;
	D2D1_MAP_OPTIONS map_options;
	ID2D1ColorContext *color_context;
	/* For a bitmap over a Direct3D texture: the drawings that wait for the texture, the pixels what is drawn after them goes to and
	   whether anything was (see held_draw). */
	struct held_draw held[HELD_DRAWS];
	UINT32 held_count;
	DWORD over;
	BOOL over_drawn;
	/* How many of the clips pushed on the target were pushed before the first drawing waited, and so lie on both sets of pixels. */
	UINT32 over_shared;
	/* The two sets of pixels as the texture's device last took them (see shader_layer): a frame sends it what changed in them. */
	void *shown, *over_shown;
	/* For a bitmap over a Direct3D texture: whether Direct2D draws into it, so that its own pixels are the newer ones, the frame in
	 * which the texture's pixels were last read and the areas read in it. */
	BOOL targeted;
	/* Where Direct2D may have changed the pixels since the texture last took them; the texture keeps the rest, which the program may
	 * have written with its device as DirectComposition writes the white pixel of an atlas. */
	BOOL changed_anywhere;
	RECT changed;
	LONG read_frame;
	UINT32 read_count;
	RECT read[256];
	/* A staging texture of the same size holding, in the frame the areas are read in, a copy of the whole texture, mapped until the
	 * next frame. */
	ID3D11Texture2D *staging;
	ID3D11DeviceContext *staging_context;
	D3D11_MAPPED_SUBRESOURCE staging_mapped;
	/* For a bitmap shared from a WIC lock: the lock, kept while the bitmap lives, and the memory it gave, which what is drawn into the
	 * bitmap goes back to. */
	IWICBitmapLock *lock;
	BYTE *shared;
	UINT shared_stride, shared_size;
	/* What the memory held when it was last taken in, as a sum of it, while nothing else has changed the bitmap's pixels since. */
	UINT64 shared_sum;
	BOOL shared_taken;
	struct bitmap *next, *previous;
};

/* Every bitmap there is, to find the one a command names by its surface. */
static CRITICAL_SECTION bitmaps_lock;
static struct bitmap *all_bitmaps;

/* The bitmap over a surface, with a reference, or NULL. */
static struct bitmap *bitmap_over(DWORD surface)
{
	struct bitmap *found;
	EnterCriticalSection(&bitmaps_lock);
	for (found = all_bitmaps; found && found->surface != surface; found = found->next)
		;
	if (found)
		object_AddRef(found);
	LeaveCriticalSection(&bitmaps_lock);
	return found;
}

static void held_forget(struct bitmap *bitmap)
{
	UINT32 index, input;
	for (index = 0; index < bitmap->held_count; ++index) {
		if (bitmap->held[index].batch)
			IUnknown_Release(bitmap->held[index].batch);
		FREE(bitmap->held[index].constants);
		for (input = 0; input < SHADER_INPUTS; ++input)
			FREE(bitmap->held[index].bytes[input]);
	}
	memset(bitmap->held, 0, sizeof(bitmap->held));
	bitmap->held_count = 0;
	bitmap->over_drawn = FALSE;
	bitmap->over_shared = 0;
}

static void bitmap_destroy(struct object *base)
{
	struct bitmap *self = (struct bitmap *)base;
	EnterCriticalSection(&bitmaps_lock);
	if (self->previous)
		self->previous->next = self->next;
	else if (all_bitmaps == self)
		all_bitmaps = self->next;
	if (self->next)
		self->next->previous = self->previous;
	LeaveCriticalSection(&bitmaps_lock);
	held_forget(self);
	shader_layer_release(self->shown);
	shader_layer_release(self->over_shown);
	if (self->over)
		canvas_destroy(self->over);
	if (self->surface)
		canvas_destroy(self->surface);
	if (self->staging) {
		if (self->staging_mapped.pData)
			ID3D11DeviceContext_Unmap(self->staging_context, (ID3D11Resource *)self->staging, 0);
		ID3D11Texture2D_Release(self->staging);
		ID3D11DeviceContext_Release(self->staging_context);
	}
	if (self->dxgi)
		IDXGISurface_Release(self->dxgi);
	if (self->lock)
		IWICBitmapLock_Release(self->lock);
	FREE(self->mapped);
}

static D2D1_SIZE_F *STDMETHODCALLTYPE bitmap_GetSize(void *iface, D2D1_SIZE_F *size)
{
	struct bitmap *self = iface;
	size->width = self->pixels.width * 96.0f / self->dpi_x;
	size->height = self->pixels.height * 96.0f / self->dpi_y;
	return size;
}
static D2D1_SIZE_U *STDMETHODCALLTYPE bitmap_GetPixelSize(void *iface, D2D1_SIZE_U *size) { *size = ((struct bitmap *)iface)->pixels; return size; }
static D2D1_PIXEL_FORMAT *STDMETHODCALLTYPE bitmap_GetPixelFormat(void *iface, D2D1_PIXEL_FORMAT *format) { *format = ((struct bitmap *)iface)->format; return format; }
static void STDMETHODCALLTYPE bitmap_GetDpi(void *iface, FLOAT *x, FLOAT *y)
{
	*x = ((struct bitmap *)iface)->dpi_x;
	*y = ((struct bitmap *)iface)->dpi_y;
}
static D2D1_BITMAP_OPTIONS STDMETHODCALLTYPE bitmap_GetOptions(void *iface) { return ((struct bitmap *)iface)->options; }
static void STDMETHODCALLTYPE bitmap_GetColorContext(void *iface, ID2D1ColorContext **context) { *context = NULL; }
static HRESULT STDMETHODCALLTYPE bitmap_GetSurface(void *iface, IDXGISurface **surface)
{
	struct bitmap *self = iface;
	*surface = self->dxgi;
	if (!self->dxgi)
		return D2DERR_INVALID_CALL;
	IDXGISurface_AddRef(self->dxgi);
	return S_OK;
}

/* Pixels in the format of the bitmap: four bytes each, blue first, premultiplied unless the format says alpha is ignored. Programs
 * hand over 32-bit formats; other formats are refused. */

static HRESULT STDMETHODCALLTYPE bitmap_CopyFromMemory(void *iface, const D2D1_RECT_U *rect, const void *data, UINT32 pitch)
{
	struct bitmap *self = iface;
	D2D1_RECT_U area = {0, 0, self->pixels.width, self->pixels.height};
	self->changed_anywhere = TRUE;
	if (rect)
		area = *rect;
	self->shared_taken = FALSE;
	if (area.right <= area.left || area.bottom <= area.top)
		return S_OK;
	if (self->format.format == DXGI_FORMAT_A8_UNORM) {
		/* An alpha-only bitmap gives a byte a pixel: the host keeps it as black with that alpha. */
		const UINT32 width = area.right - area.left, height = area.bottom - area.top;
		BYTE *copy = ALLOC((size_t)width * height * 4);
		UINT32 row, column;
		if (!copy)
			return E_OUTOFMEMORY;
		for (row = 0; row < height; ++row) {
			const BYTE *from = (const BYTE *)data + (size_t)row * pitch;
			BYTE *to = copy + (size_t)row * width * 4;
			for (column = 0; column < width; ++column) {
				to[column * 4] = to[column * 4 + 1] = to[column * 4 + 2] = 0;
				to[column * 4 + 3] = from[column];
			}
		}
		canvas_pixels(self->surface, (INT32)area.left, (INT32)area.top, width, height, copy, width * 4, 1);
		FREE(copy);
		return S_OK;
	}
	if (self->format.format == DXGI_FORMAT_R32G32B32A32_FLOAT) {
		/* Floats, red first, sixteen bytes a pixel, kept as bytes like the halves below. */
		const UINT32 width = area.right - area.left, height = area.bottom - area.top;
		BYTE *copy = ALLOC((size_t)width * height * 4);
		UINT32 row, column, channel;
		if (!copy)
			return E_OUTOFMEMORY;
		for (row = 0; row < height; ++row) {
			const float *from = (const float *)((const BYTE *)data + (size_t)row * pitch);
			BYTE *to = copy + (size_t)row * width * 4;
			for (column = 0; column < width; ++column) {
				BYTE value[4];
				for (channel = 0; channel < 4; ++channel) {
					const float part = from[column * 4 + channel];
					value[channel] = part <= 0 ? 0 : part >= 1 ? 255 : (BYTE)(part * 255 + 0.5f);
				}
				if (self->format.alphaMode == D2D1_ALPHA_MODE_IGNORE)
					value[3] = 255;
				/* A color above its alpha is kept, as the floats held it. */
				to[column * 4] = value[2];
				to[column * 4 + 1] = value[1];
				to[column * 4 + 2] = value[0];
				to[column * 4 + 3] = value[3];
			}
		}
		canvas_pixels(self->surface, (INT32)area.left, (INT32)area.top, width, height, copy, width * 4, 1);
		FREE(copy);
		return S_OK;
	}
	if (self->format.format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
		/* Half floats, red first, eight bytes a pixel: the host keeps them as bytes, a color never past its coverage. */
		const UINT32 width = area.right - area.left, height = area.bottom - area.top;
		BYTE *copy = ALLOC((size_t)width * height * 4);
		UINT32 row, column;
		if (!copy)
			return E_OUTOFMEMORY;
		for (row = 0; row < height; ++row) {
			const UINT16 *from = (const UINT16 *)((const BYTE *)data + (size_t)row * pitch);
			BYTE *to = copy + (size_t)row * width * 4;
			for (column = 0; column < width; ++column) {
				const BYTE alpha = self->format.alphaMode == D2D1_ALPHA_MODE_IGNORE ? 255 : half_byte(from[column * 4 + 3]);
				to[column * 4] = half_byte(from[column * 4 + 2]);
				to[column * 4 + 1] = half_byte(from[column * 4 + 1]);
				to[column * 4 + 2] = half_byte(from[column * 4]);
				to[column * 4 + 3] = alpha;
			}
		}
		canvas_pixels(self->surface, (INT32)area.left, (INT32)area.top, width, height, copy, width * 4, 1);
		FREE(copy);
		return S_OK;
	}
	if (self->format.alphaMode == D2D1_ALPHA_MODE_IGNORE) {
		/* The alpha byte means nothing: the host keeps the pixels opaque. */
		const UINT32 width = area.right - area.left, height = area.bottom - area.top;
		BYTE *copy = ALLOC((size_t)width * height * 4);
		UINT32 row, column;
		if (!copy)
			return E_OUTOFMEMORY;
		for (row = 0; row < height; ++row) {
			const BYTE *from = (const BYTE *)data + (size_t)row * pitch;
			BYTE *to = copy + (size_t)row * width * 4;
			for (column = 0; column < width; ++column) {
				to[column * 4] = from[column * 4];
				to[column * 4 + 1] = from[column * 4 + 1];
				to[column * 4 + 2] = from[column * 4 + 2];
				to[column * 4 + 3] = 255;
			}
		}
		canvas_pixels(self->surface, (INT32)area.left, (INT32)area.top, width, height, copy, width * 4, 1);
		FREE(copy);
		return S_OK;
	}
	return canvas_pixels(self->surface, (INT32)area.left, (INT32)area.top, area.right - area.left, area.bottom - area.top, (void *)data, pitch, 1) ?
		S_OK : E_FAIL;
}

static void copy_surface(DWORD to, DWORD from, const D2D1_POINT_2U *point, const D2D1_RECT_U *rect, D2D1_SIZE_U source_size)
{
	struct command command;
	memset(&command, 0, sizeof(command));
	command.op = OP_COPY;
	command.bitmap = from;
	command.source[0] = rect ? (float)rect->left : 0;
	command.source[1] = rect ? (float)rect->top : 0;
	command.source[2] = rect ? (float)(rect->right - rect->left) : (float)source_size.width;
	command.source[3] = rect ? (float)(rect->bottom - rect->top) : (float)source_size.height;
	command.rect[0] = point ? (float)point->x : 0;
	command.rect[1] = point ? (float)point->y : 0;
	queue_command(NULL, to, &command, NULL, 0);
}

static void share_back(struct bitmap *bitmap);

/* A bitmap shared from a WIC lock shows what the lock's memory holds now: it is taken in again before the bitmap is read as a source,
 * since the program, or a target over the same WIC bitmap, writes there without telling. */
static void share_in(struct bitmap *bitmap)
{
	UINT64 sum = 0x9e3779b97f4a7c15ull;
	UINT at;
	if (!bitmap->shared)
		return;
	/* Memory that still holds what was taken in last is not taken in again: paint.net draws every tile of its document from such
	   bitmaps each frame, and few of them change from one frame to the next. */
	for (at = 0; at + 8 <= bitmap->shared_size; at += 8) {
		sum ^= *(const UINT64 *)(bitmap->shared + at);
		sum *= 0xff51afd7ed558ccdull;
		sum ^= sum >> 29;
	}
	for (; at < bitmap->shared_size; ++at)
		sum = (sum ^ bitmap->shared[at]) * 0x100000001b3ull;
	if (bitmap->shared_taken && sum == bitmap->shared_sum)
		return;
	bitmap_CopyFromMemory(bitmap, NULL, bitmap->shared, bitmap->shared_stride);
	bitmap->shared_sum = sum;
	bitmap->shared_taken = TRUE;
}

/* What is copied into a bitmap shared from a WIC lock reaches the lock's memory too: paint.net copies each rendered tile into such a
 * bitmap and reads its own memory. */
static HRESULT STDMETHODCALLTYPE bitmap_CopyFromBitmap(void *iface, const D2D1_POINT_2U *point, ID2D1Bitmap *source, const D2D1_RECT_U *rect)
{
	struct bitmap *self = iface, *from = (struct bitmap *)source;
	if (!from)
		return E_INVALIDARG;
	share_in(from);
	self->changed_anywhere = TRUE;
	copy_surface(self->surface, from->surface, point, rect, from->pixels);
	if (self->shared)
		share_back(self);
	return S_OK;
}

/* A CPU-readable bitmap is read whole into memory the program sees; writes go back on unmapping. */
static HRESULT STDMETHODCALLTYPE bitmap_Map(void *iface, D2D1_MAP_OPTIONS options, D2D1_MAPPED_RECT *mapped)
{
	struct bitmap *self = iface;
	const BOOL alpha = self->format.format == DXGI_FORMAT_A8_UNORM, halves = self->format.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
	const BOOL floats = self->format.format == DXGI_FORMAT_R32G32B32A32_FLOAT;
	if (self->mapped)
		return D2DERR_WRONG_STATE;
	/* The mapping is laid out as the format is: four bytes a pixel, one for an alpha-only bitmap, eight for half floats, sixteen for
	   floats. */
	self->mapped_pitch = self->pixels.width * (alpha ? 1 : halves ? 8 : floats ? 16 : 4);
	if (!(self->mapped = ALLOC((size_t)self->pixels.width * (floats ? 16 : halves ? 8 : 4) * self->pixels.height)))
		return E_OUTOFMEMORY;
	if (!(options & D2D1_MAP_OPTIONS_DISCARD)) {
		canvas_pixels(self->surface, 0, 0, self->pixels.width, self->pixels.height, self->mapped, self->pixels.width * 4, 0);
		if (alpha) {
			UINT32 index;
			for (index = 0; index < self->pixels.width * self->pixels.height; ++index)
				self->mapped[index] = self->mapped[index * 4 + 3];
		} else if (halves) {
			/* Widened from the last pixel back, so that each is read before its halves are written over it. */
			UINT32 index = self->pixels.width * self->pixels.height;
			UINT16 *to = (UINT16 *)self->mapped;
			while (index--) {
				const BYTE *from = self->mapped + (size_t)index * 4;
				const UINT16 blue = byte_half[from[0]], green = byte_half[from[1]], red = byte_half[from[2]], coverage = byte_half[from[3]];
				to[index * 4] = red;
				to[index * 4 + 1] = green;
				to[index * 4 + 2] = blue;
				to[index * 4 + 3] = coverage;
			}
		} else if (floats) {
			UINT32 index = self->pixels.width * self->pixels.height;
			float *to = (float *)self->mapped;
			while (index--) {
				const BYTE *from = self->mapped + (size_t)index * 4;
				const float blue = from[0] / 255.0f, green = from[1] / 255.0f, red = from[2] / 255.0f, coverage = from[3] / 255.0f;
				to[index * 4] = red;
				to[index * 4 + 1] = green;
				to[index * 4 + 2] = blue;
				to[index * 4 + 3] = coverage;
			}
		}
	}
	self->map_options = options;
	mapped->pitch = self->mapped_pitch;
	mapped->bits = self->mapped;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE bitmap_Unmap(void *iface)
{
	struct bitmap *self = iface;
	if (!self->mapped)
		return D2DERR_WRONG_STATE;
	if (self->map_options & D2D1_MAP_OPTIONS_WRITE)
		bitmap_CopyFromMemory(self, NULL, self->mapped, self->mapped_pitch);
	FREE(self->mapped);
	self->mapped = NULL;
	return S_OK;
}

static void **bitmap_table;
static const GUID *const bitmap_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Image, &IID_ID2D1Bitmap, &IID_ID2D1Bitmap1};

static struct bitmap *make_bitmap(IUnknown *factory, D2D1_SIZE_U size, D2D1_PIXEL_FORMAT format, float dpi_x, float dpi_y, D2D1_BITMAP_OPTIONS options)
{
	struct bitmap *self;
	if (!size.width || !size.height)
		size.width = size.height = 1;
	if (!(self = ALLOC(sizeof(*self))))
		return NULL;
	object_init(&self->base, bitmap_table, bitmap_destroy, bitmap_iids, 4, factory);
	self->surface = RavenCanvasCreate(size.width, size.height);
	if (!self->surface) {
		object_Release(self);
		return NULL;
	}
	EnterCriticalSection(&bitmaps_lock);
	if ((self->next = all_bitmaps))
		self->next->previous = self;
	all_bitmaps = self;
	LeaveCriticalSection(&bitmaps_lock);
	self->pixels = size;
	if (format.format == DXGI_FORMAT_UNKNOWN)
		format.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	if (format.alphaMode == D2D1_ALPHA_MODE_UNKNOWN)
		format.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	self->format = format;
	self->dpi_x = dpi_x > 0 ? dpi_x : 96;
	self->dpi_y = dpi_y > 0 ? dpi_y : 96;
	self->options = options;
	return self;
}

/* ---- command lists ----
 * Direct2D records what is drawn while a command list is the target and plays it back wherever the list is drawn. The list keeps the
 * commands, and beside them the pixels they give at the transform and resolution they were recorded at: a list drawn at that size on
 * whole pixels, which is how programs draw a part of a control once and place it, is drawn from its pixels, any other is played again. */
struct record {
	struct command command;
	BYTE *data;
	size_t size;
	/* The bitmap the command draws or paints with. A reference. */
	struct bitmap *source;
	/* For text: the glyphs, which are drawn anew at the size they are played at. The data is the brush's. */
	DWRITE_GLYPH_RUN *run;
	D2D1_POINT_2F baseline;
	DWRITE_MEASURING_MODE measuring;
	BOOL aliased;
};

struct command_list {
	struct object base;
	struct bitmap *bitmap;
	BOOL closed;
	struct record *records;
	UINT32 record_count, record_room;
	/* The clips and layers of the list itself that are pushed. */
	UINT32 depth;
	/* What the commands can reach, in pixels of the list, whether that goes past its pixels, and whether a color covers everything. */
	D2D1_RECT_F reach;
	BOOL outside, flooded;
	/* Whether it was recorded with no target before it, whose size would bound what is made of an effect drawn into it. */
	BOOL unbounded;
	/* What a closed list covers, once measured. */
	BOOL measured;
	D2D1_RECT_L drawn;
};

static void **command_list_table;
static const GUID *const command_list_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Image, &IID_ID2D1CommandList};

static void run_free(DWRITE_GLYPH_RUN *run)
{
	if (!run)
		return;
	if (run->fontFace)
		IDWriteFontFace_Release(run->fontFace);
	FREE((void *)run->glyphIndices);
	FREE((void *)run->glyphAdvances);
	FREE((void *)run->glyphOffsets);
	FREE(run);
}

static void record_free(struct record *record)
{
	FREE(record->data);
	if (record->source)
		object_Release(record->source);
	run_free(record->run);
}

static void list_settle(struct command_list *list);

static void command_list_destroy(struct object *base)
{
	struct command_list *self = (struct command_list *)base;
	UINT32 index;
	for (index = 0; index < self->record_count; ++index)
		record_free(&self->records[index]);
	FREE(self->records);
	if (self->bitmap)
		object_Release(self->bitmap);
}

static struct command_list *command_list_of(ID2D1Image *image)
{
	return image && command_list_table && *(void ***)image == command_list_table ? (struct command_list *)image : NULL;
}

/* The bitmap an image is drawn from: the image itself, or the pixels a command list holds; NULL for other images. A reference. */
static ID2D1Bitmap *image_bitmap(ID2D1Image *image)
{
	ID2D1Bitmap *bitmap = NULL;
	struct command_list *list = command_list_of(image);
	if (list) {
		list_settle(list);
		if (list->bitmap)
			object_AddRef(list->bitmap);
		return (ID2D1Bitmap *)list->bitmap;
	}
	if (!image || FAILED(IUnknown_QueryInterface((IUnknown *)image, &IID_ID2D1Bitmap, (void **)&bitmap)))
		return NULL;
	return bitmap;
}

/* A command list covers what was drawn into it, not the target it was recorded through. The commands are kept as the pixels they drew, so
 * what they covered is taken as the pixels they changed from the empty start, in pixels of the list; once the list is closed it is
 * measured only once. */
static D2D1_RECT_L list_drawn(struct command_list *list)
{
	D2D1_RECT_L drawn = {0, 0, 0, 0};
	const struct bitmap *bitmap;
	INT32 found[4];
	if (list->measured)
		return list->drawn;
	list_settle(list);
	if (!(bitmap = list->bitmap))
		return drawn;
	flush_queue();
	if (RavenCanvasBounds(bitmap->surface, found)) {
		drawn.left = found[0];
		drawn.top = found[1];
		drawn.right = found[2];
		drawn.bottom = found[3];
	}
	/* Its pixels start at the origin; what lies before that is only in its commands. */
	if (list->record_count && (list->reach.left < 0 || list->reach.top < 0)) {
		drawn.left = min(drawn.left, (LONG)max(list->reach.left, -16384.0f) - 1);
		drawn.top = min(drawn.top, (LONG)max(list->reach.top, -16384.0f) - 1);
	}
	if (list->closed) {
		list->drawn = drawn;
		list->measured = TRUE;
	}
	return drawn;
}

/* Closing ends the recording: a closed list can be drawn but no longer be a target. */
static HRESULT STDMETHODCALLTYPE command_list_Close(void *iface)
{
	struct command_list *self = iface;
	if (self->closed)
		return D2DERR_WRONG_STATE;
	self->closed = TRUE;
	return S_OK;
}

/* ---- brushes ---- */
enum { KIND_SOLID, KIND_LINEAR, KIND_RADIAL, KIND_BITMAP, KIND_IMAGE };

struct brush {
	struct object base;
	int kind;
	float opacity;
	D2D1_MATRIX_3X2_F transform;
	D2D1_COLOR_F color;
	struct stops *stops;
	D2D1_POINT_2F start, end, center, offset;
	float radius_x, radius_y;
	struct bitmap *bitmap;
	D2D1_EXTEND_MODE extend_x, extend_y;
	D2D1_INTERPOLATION_MODE interpolation;
	D2D1_RECT_F source;
	BOOL has_source;
};

static void brush_destroy(struct object *base)
{
	struct brush *self = (struct brush *)base;
	if (self->stops)
		object_Release(self->stops);
	if (self->bitmap)
		object_Release(self->bitmap);
}

static void STDMETHODCALLTYPE brush_SetOpacity(void *iface, FLOAT opacity) { ((struct brush *)iface)->opacity = opacity; }
static void STDMETHODCALLTYPE brush_SetTransform(void *iface, const D2D1_MATRIX_3X2_F *m) { ((struct brush *)iface)->transform = *m; }
static FLOAT STDMETHODCALLTYPE brush_GetOpacity(void *iface) { return ((struct brush *)iface)->opacity; }
static void STDMETHODCALLTYPE brush_GetTransform(void *iface, D2D1_MATRIX_3X2_F *m) { *m = ((struct brush *)iface)->transform; }
static void STDMETHODCALLTYPE brush_SetColor(void *iface, const D2D1_COLOR_F *color) { ((struct brush *)iface)->color = *color; }
static D2D1_COLOR_F *STDMETHODCALLTYPE brush_GetColor(void *iface, D2D1_COLOR_F *color) { *color = ((struct brush *)iface)->color; return color; }
static void STDMETHODCALLTYPE brush_SetStartPoint(void *iface, D2D1_POINT_2F p) { ((struct brush *)iface)->start = p; }
static void STDMETHODCALLTYPE brush_SetEndPoint(void *iface, D2D1_POINT_2F p) { ((struct brush *)iface)->end = p; }
static D2D1_POINT_2F *STDMETHODCALLTYPE brush_GetStartPoint(void *iface, D2D1_POINT_2F *p) { *p = ((struct brush *)iface)->start; return p; }
static D2D1_POINT_2F *STDMETHODCALLTYPE brush_GetEndPoint(void *iface, D2D1_POINT_2F *p) { *p = ((struct brush *)iface)->end; return p; }
static void STDMETHODCALLTYPE brush_GetGradientStopCollection(void *iface, ID2D1GradientStopCollection **stops)
{
	struct brush *self = iface;
	*stops = (ID2D1GradientStopCollection *)self->stops;
	if (self->stops)
		object_AddRef(self->stops);
}
static void STDMETHODCALLTYPE brush_SetCenter(void *iface, D2D1_POINT_2F p) { ((struct brush *)iface)->center = p; }
static void STDMETHODCALLTYPE brush_SetGradientOriginOffset(void *iface, D2D1_POINT_2F p) { ((struct brush *)iface)->offset = p; }
static void STDMETHODCALLTYPE brush_SetRadiusX(void *iface, FLOAT r) { ((struct brush *)iface)->radius_x = r; }
static void STDMETHODCALLTYPE brush_SetRadiusY(void *iface, FLOAT r) { ((struct brush *)iface)->radius_y = r; }
static D2D1_POINT_2F *STDMETHODCALLTYPE brush_GetCenter(void *iface, D2D1_POINT_2F *p) { *p = ((struct brush *)iface)->center; return p; }
static D2D1_POINT_2F *STDMETHODCALLTYPE brush_GetGradientOriginOffset(void *iface, D2D1_POINT_2F *p) { *p = ((struct brush *)iface)->offset; return p; }
static FLOAT STDMETHODCALLTYPE brush_GetRadiusX(void *iface) { return ((struct brush *)iface)->radius_x; }
static FLOAT STDMETHODCALLTYPE brush_GetRadiusY(void *iface) { return ((struct brush *)iface)->radius_y; }
static void STDMETHODCALLTYPE brush_SetExtendModeX(void *iface, D2D1_EXTEND_MODE mode) { ((struct brush *)iface)->extend_x = mode; }
static void STDMETHODCALLTYPE brush_SetExtendModeY(void *iface, D2D1_EXTEND_MODE mode) { ((struct brush *)iface)->extend_y = mode; }
static D2D1_EXTEND_MODE STDMETHODCALLTYPE brush_GetExtendModeX(void *iface) { return ((struct brush *)iface)->extend_x; }
static D2D1_EXTEND_MODE STDMETHODCALLTYPE brush_GetExtendModeY(void *iface) { return ((struct brush *)iface)->extend_y; }
/* The interpolation of Direct2D 1.0 (nearest or linear) and of 1.1 share one field: the old modes are the first two new ones. */
static void STDMETHODCALLTYPE brush_SetInterpolationMode(void *iface, UINT32 mode) { ((struct brush *)iface)->interpolation = mode; }
static UINT32 STDMETHODCALLTYPE brush_GetInterpolationMode(void *iface) { return ((struct brush *)iface)->interpolation; }
static void STDMETHODCALLTYPE brush_SetBitmap(void *iface, ID2D1Bitmap *bitmap)
{
	struct brush *self = iface;
	if (bitmap)
		object_AddRef(bitmap);
	if (self->bitmap)
		object_Release(self->bitmap);
	self->bitmap = (struct bitmap *)bitmap;
}
static void STDMETHODCALLTYPE brush_GetBitmap(void *iface, ID2D1Bitmap **bitmap)
{
	struct brush *self = iface;
	*bitmap = (ID2D1Bitmap *)self->bitmap;
	if (self->bitmap)
		object_AddRef(self->bitmap);
}
/* An image brush draws a bitmap or what a command list drew; effects are not drawn by this component. */
static void STDMETHODCALLTYPE brush_SetImage(void *iface, ID2D1Image *image)
{
	struct brush *self = iface;
	ID2D1Bitmap *bitmap = image_bitmap(image);
	brush_SetBitmap(iface, bitmap);
	if (bitmap)
		object_Release(bitmap);
	(void)self;
}
static void STDMETHODCALLTYPE brush_GetImage(void *iface, ID2D1Image **image) { brush_GetBitmap(iface, (ID2D1Bitmap **)image); }
static void STDMETHODCALLTYPE brush_SetSourceRectangle(void *iface, const D2D1_RECT_F *rect)
{
	((struct brush *)iface)->source = *rect;
	((struct brush *)iface)->has_source = TRUE;
}
static void STDMETHODCALLTYPE brush_GetSourceRectangle(void *iface, D2D1_RECT_F *rect) { *rect = ((struct brush *)iface)->source; }

static void **solid_table, **linear_table, **radial_table, **bitmap_brush_table, **image_brush_table;
static const GUID *const solid_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Brush, &IID_ID2D1SolidColorBrush};
static const GUID *const linear_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Brush, &IID_ID2D1LinearGradientBrush};
static const GUID *const radial_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Brush, &IID_ID2D1RadialGradientBrush};
static const GUID *const bitmap_brush_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Brush, &IID_ID2D1BitmapBrush, &IID_ID2D1BitmapBrush1};
static const GUID *const image_brush_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Brush, &IID_ID2D1ImageBrush};

static struct brush *make_brush(IUnknown *factory, int kind, const D2D1_BRUSH_PROPERTIES *properties)
{
	struct brush *self = ALLOC(sizeof(*self));
	if (!self)
		return NULL;
	switch (kind) {
	case KIND_SOLID: object_init(&self->base, solid_table, brush_destroy, solid_iids, 3, factory); break;
	case KIND_LINEAR: object_init(&self->base, linear_table, brush_destroy, linear_iids, 3, factory); break;
	case KIND_RADIAL: object_init(&self->base, radial_table, brush_destroy, radial_iids, 3, factory); break;
	case KIND_BITMAP: object_init(&self->base, bitmap_brush_table, brush_destroy, bitmap_brush_iids, 4, factory); break;
	default: object_init(&self->base, image_brush_table, brush_destroy, image_brush_iids, 3, factory); break;
	}
	self->kind = kind;
	self->opacity = properties ? properties->opacity : 1;
	self->transform = properties ? properties->transform : identity;
	self->interpolation = D2D1_INTERPOLATION_MODE_LINEAR;
	return self;
}

/* What a command record says of a brush. */
static BOOL put_brush(struct command *command, struct bytes *data, const struct brush *brush)
{
	if (!brush)
		return FALSE;
	command->opacity = brush->opacity;
	put_matrix(command->brush_transform, &brush->transform);
	switch (brush->kind) {
	case KIND_SOLID:
		command->brush = BRUSH_SOLID;
		command->color[0] = brush->color.r;
		command->color[1] = brush->color.g;
		command->color[2] = brush->color.b;
		command->color[3] = brush->color.a;
		return TRUE;
	case KIND_LINEAR:
	case KIND_RADIAL: {
		UINT32 index;
		if (!brush->stops)
			return FALSE;
		command->brush = brush->kind == KIND_LINEAR ? BRUSH_LINEAR : BRUSH_RADIAL;
		command->stops = brush->stops->count > 256 ? 256 : brush->stops->count;
		command->extend_x = command->extend_y = brush->stops->extend;
		if (brush->kind == KIND_LINEAR) {
			command->brush_points[0] = brush->start.x;
			command->brush_points[1] = brush->start.y;
			command->brush_points[2] = brush->end.x;
			command->brush_points[3] = brush->end.y;
		} else {
			command->brush_points[0] = brush->center.x;
			command->brush_points[1] = brush->center.y;
			command->brush_points[2] = brush->offset.x;
			command->brush_points[3] = brush->offset.y;
			command->brush_points[4] = brush->radius_x;
			command->brush_points[5] = brush->radius_y;
		}
		for (index = 0; index < command->stops; ++index) {
			const D2D1_GRADIENT_STOP *stop = &brush->stops->stops[index];
			const float values[5] = {stop->position, stop->color.r, stop->color.g, stop->color.b, stop->color.a};
			if (!bytes_add(data, values, sizeof(values)))
				return FALSE;
		}
		return TRUE;
	}
	default: {
		/* A bitmap brush paints the bitmap at its size in device pixels from the brush origin. */
		D2D1_MATRIX_3X2_F scale = identity;
		if (!brush->bitmap)
			return FALSE;
		command->brush = BRUSH_BITMAP;
		command->bitmap = brush->bitmap->surface;
		command->extend_x = brush->extend_x;
		command->extend_y = brush->extend_y;
		command->interpolation = brush->interpolation;
		scale._11 = 96.0f / brush->bitmap->dpi_x;
		scale._22 = 96.0f / brush->bitmap->dpi_y;
		scale = multiply(&scale, &brush->transform);
		put_matrix(command->brush_transform, &scale);
		if (brush->kind == KIND_IMAGE && brush->has_source) {
			command->source[0] = brush->source.left;
			command->source[1] = brush->source.top;
			command->source[2] = brush->source.right - brush->source.left;
			command->source[3] = brush->source.bottom - brush->source.top;
		}
		return TRUE;
	}
	}
}

/* ---- layers and drawing state blocks ---- */
struct layer {
	struct object base;
	D2D1_SIZE_F size;
};

static D2D1_SIZE_F *STDMETHODCALLTYPE layer_GetSize(void *iface, D2D1_SIZE_F *size) { *size = ((struct layer *)iface)->size; return size; }

static void **layer_table;
static const GUID *const layer_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Layer};

/* ---- color contexts: a color space, and for a custom one the ICC profile that defines it ---- */
struct color_context {
	struct object base;
	D2D1_COLOR_SPACE space;
	UINT32 size;
	BYTE *profile;
	/* What ID2D1ColorContext1 tells: made from a profile, from a DXGI color space, or from a simple profile. */
	D2D1_COLOR_CONTEXT_TYPE type;
	DXGI_COLOR_SPACE_TYPE dxgi;
	D2D1_SIMPLE_COLOR_PROFILE simple;
};

static void color_context_destroy(struct object *self) { FREE(((struct color_context *)self)->profile); }
static D2D1_COLOR_SPACE STDMETHODCALLTYPE color_context_GetColorSpace(void *iface) { return ((struct color_context *)iface)->space; }
static UINT32 STDMETHODCALLTYPE color_context_GetProfileSize(void *iface) { return ((struct color_context *)iface)->size; }

static HRESULT STDMETHODCALLTYPE color_context_GetProfile(void *iface, BYTE *profile, UINT32 size)
{
	const struct color_context *self = iface;
	if (size < self->size)
		return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
	if (self->size)
		memcpy(profile, self->profile, self->size);
	return S_OK;
}

static D2D1_COLOR_CONTEXT_TYPE STDMETHODCALLTYPE color_context_GetColorContextType(void *iface) { return ((struct color_context *)iface)->type; }
static DXGI_COLOR_SPACE_TYPE STDMETHODCALLTYPE color_context_GetDXGIColorSpace(void *iface) { return ((struct color_context *)iface)->dxgi; }

static HRESULT STDMETHODCALLTYPE color_context_GetSimpleColorProfile(void *iface, D2D1_SIMPLE_COLOR_PROFILE *profile)
{
	const struct color_context *self = iface;
	if (!profile)
		return E_INVALIDARG;
	if (self->type != D2D1_COLOR_CONTEXT_TYPE_SIMPLE)
		return D2DERR_INVALID_PROPERTY;
	*profile = self->simple;
	return S_OK;
}

/* ID2D1ColorContext1 adds three methods after those of ID2D1ColorContext. */
enum { color_context_type_slot = ID2D1ColorContext_methods, color_context_dxgi_slot, color_context_simple_slot, color_context_methods };
static void **color_context_table;
static const GUID *const color_context_iids[] = {&IID_ID2D1Resource, &IID_ID2D1ColorContext, &IID_ID2D1ColorContext1};

/* ---- the profiles of the standard spaces ----
 * Direct2D gives a context of a standard space the ICC profile of that space, which a program can read back. These are display profiles
 * (version 2.1) built from the values the specifications give: the primaries adapted to the D50 illuminant of the profile connection
 * space, the D65 white of the space, and its transfer curve, which the three channels share. sRGB has its piecewise curve as a table,
 * scRGB is linear, and Adobe RGB (1998) has one gamma of 563/256. */
enum { SRGB_CURVE_ENTRIES = 1024, RGB_PROFILE_ROOM = 128 + 4 + 9 * 12 + 4 * 20 + 12 + 2 * SRGB_CURVE_ENTRIES + 128 + 24 };
enum rgb_curve { CURVE_LINEAR, CURVE_GAMMA, CURVE_SRGB };

static void put_big(BYTE *at, UINT32 value)
{
	at[0] = (BYTE)(value >> 24);
	at[1] = (BYTE)(value >> 16);
	at[2] = (BYTE)(value >> 8);
	at[3] = (BYTE)value;
}

/* s15Fixed16Number, from a value given in hundred-thousandths. */
static UINT32 fixed16(UINT32 scaled)
{
	return (UINT32)(((UINT64)scaled * 65536 + 50000) / 100000);
}

/* The fifth root of a value from zero to one, by Newton's method from above. */
static double fifth_root(double value)
{
	double root = 1;
	int step;
	if (value <= 0)
		return 0;
	for (step = 0; step < 60; ++step) {
		const double square = root * root;
		root = (4 * root + value / (square * square)) / 5;
	}
	return root;
}

/* The sRGB transfer function, from an encoded value to a linear one: a line near black, then the power 2.4 of an offset value. */
static double srgb_linear(double encoded)
{
	double offset, square;
	if (encoded <= 0.04045)
		return encoded / 12.92;
	offset = (encoded + 0.055) / 1.055;
	square = offset * offset;
	return square * fifth_root(square);
}

static UINT32 rgb_profile(BYTE *profile, const UINT32 colors[4][3], enum rgb_curve curve, const char *name)
{
	static const char notice[] = "No copyright";
	static const UINT32 xyz_tags[4] = {0x77747074, 0x7258595a, 0x6758595a, 0x6258595a};
	static const UINT32 curve_tags[3] = {0x72545243, 0x67545243, 0x62545243};
	const UINT32 entries = curve == CURVE_LINEAR ? 0 : curve == CURVE_GAMMA ? 1 : SRGB_CURVE_ENTRIES;
	UINT32 name_size = 1;
	while (name[name_size - 1])
		++name_size;
	const UINT32 curve_size = 12 + 2 * entries, description_size = 12 + name_size + 8 + 3 + 67;
	UINT32 at = 128 + 4 + 9 * 12, tag = 0, index, axis, size;
	BYTE *table = profile + 132;
	memset(profile, 0, RGB_PROFILE_ROOM);
	put_big(profile + 8, 0x02100000);
	put_big(profile + 12, 0x6d6e7472);
	put_big(profile + 16, 0x52474220);
	put_big(profile + 20, 0x58595a20);
	put_big(profile + 36, 0x61637370);
	put_big(profile + 68, fixed16(96420));
	put_big(profile + 72, fixed16(100000));
	put_big(profile + 76, fixed16(82491));
	put_big(profile + 128, 9);
	for (index = 0; index < 4; ++index, at += 20) {
		put_big(table + tag * 12, xyz_tags[index]);
		put_big(table + tag * 12 + 4, at);
		put_big(table + tag++ * 12 + 8, 20);
		put_big(profile + at, 0x58595a20);
		for (axis = 0; axis < 3; ++axis)
			put_big(profile + at + 8 + axis * 4, fixed16(colors[index][axis]));
	}
	for (index = 0; index < 3; ++index) {
		put_big(table + tag * 12, curve_tags[index]);
		put_big(table + tag * 12 + 4, at);
		put_big(table + tag++ * 12 + 8, curve_size);
	}
	put_big(profile + at, 0x63757276);
	put_big(profile + at + 8, entries);
	if (curve == CURVE_GAMMA) {
		profile[at + 12] = 563 >> 8;
		profile[at + 13] = 563 & 0xff;
	}
	for (index = 0; curve == CURVE_SRGB && index < entries; ++index) {
		const UINT32 value = (UINT32)(srgb_linear((double)index / (entries - 1)) * 65535 + 0.5);
		profile[at + 12 + index * 2] = (BYTE)(value >> 8);
		profile[at + 13 + index * 2] = (BYTE)value;
	}
	at += (curve_size + 3) & ~3u;
	/* textDescriptionType: the ASCII name, then an empty Unicode one and the 67 bytes of an empty ScriptCode one. */
	put_big(table + tag * 12, 0x64657363);
	put_big(table + tag * 12 + 4, at);
	put_big(table + tag++ * 12 + 8, description_size);
	put_big(profile + at, 0x64657363);
	put_big(profile + at + 8, name_size);
	memcpy(profile + at + 12, name, name_size);
	at += (description_size + 3) & ~3u;
	put_big(table + tag * 12, 0x63707274);
	put_big(table + tag * 12 + 4, at);
	put_big(table + tag * 12 + 8, 8 + sizeof notice);
	put_big(profile + at, 0x74657874);
	memcpy(profile + at + 8, notice, sizeof notice);
	size = at + ((8 + sizeof notice + 3) & ~3u);
	put_big(profile, size);
	return size;
}

/* The white, red, green and blue of the spaces, in hundred-thousandths. sRGB and scRGB share the primaries of BT.709. */
static const UINT32 srgb_colors[4][3] = {{95045, 100000, 108905}, {43607, 22249, 1392}, {38515, 71687, 9708}, {14307, 6061, 71410}};
static const UINT32 adobe_colors[4][3] = {{95045, 100000, 108905}, {60974, 31111, 1947}, {20528, 62567, 6087}, {14919, 6322, 74457}};

/* A context of this kind and space, with the profile it was given, or the profile of sRGB or scRGB for those spaces; the caller checks the
   arguments. */
static HRESULT make_color_context(IUnknown *factory, D2D1_COLOR_SPACE space, const BYTE *profile, UINT32 size, D2D1_COLOR_CONTEXT_TYPE type,
	DXGI_COLOR_SPACE_TYPE dxgi, ID2D1ColorContext **out)
{
	struct color_context *color;
	BYTE standard[RGB_PROFILE_ROOM];
	if (!size && (space == D2D1_COLOR_SPACE_SRGB || space == D2D1_COLOR_SPACE_SCRGB)) {
		size = rgb_profile(standard, srgb_colors, space == D2D1_COLOR_SPACE_SRGB ? CURVE_SRGB : CURVE_LINEAR,
			space == D2D1_COLOR_SPACE_SRGB ? "sRGB" : "scRGB");
		profile = standard;
	}
	if (!(color = ALLOC(sizeof(*color))))
		return E_OUTOFMEMORY;
	if (size && !(color->profile = ALLOC(size))) {
		FREE(color);
		return E_OUTOFMEMORY;
	}
	if (size)
		memcpy(color->profile, profile, size);
	color->space = space;
	color->size = size;
	color->type = type;
	color->dxgi = dxgi;
	object_init(&color->base, color_context_table, color_context_destroy, color_context_iids, 3, factory);
	*out = (ID2D1ColorContext *)color;
	return S_OK;
}

/* ---- meshes: the triangles a tessellation sink writes, each a closed figure of one path that a target fills ---- */
struct mesh {
	struct object base;
	struct path path;
};

struct tessellation {
	struct object base;
	struct mesh *mesh;
};

static void mesh_destroy(struct object *base) { path_free(&((struct mesh *)base)->path); }
static void tessellation_destroy(struct object *base) { object_Release(((struct tessellation *)base)->mesh); }

static void STDMETHODCALLTYPE tessellation_AddTriangles(void *iface, const D2D1_TRIANGLE *triangles, UINT32 count)
{
	struct mesh *mesh = ((struct tessellation *)iface)->mesh;
	UINT32 index;
	for (index = 0; index < count; ++index) {
		path_move(&mesh->path, triangles[index].point1);
		path_line(&mesh->path, triangles[index].point2);
		path_line(&mesh->path, triangles[index].point3);
		path_close(&mesh->path);
	}
}

static HRESULT STDMETHODCALLTYPE tessellation_Close(void *iface) { return S_OK; }

static void *tessellation_table[] = {(void *)object_QueryInterface, (void *)object_AddRef, (void *)object_Release, (void *)tessellation_AddTriangles,
	(void *)tessellation_Close};
static const GUID *const tessellation_iids[] = {&IID_ID2D1TessellationSink};

static HRESULT STDMETHODCALLTYPE mesh_Open(void *iface, ID2D1TessellationSink **out)
{
	struct tessellation *sink = ALLOC(sizeof(*sink));
	if (!sink)
		return E_OUTOFMEMORY;
	object_init(&sink->base, tessellation_table, tessellation_destroy, tessellation_iids, 1, NULL);
	sink->mesh = iface;
	object_AddRef(iface);
	*out = (ID2D1TessellationSink *)sink;
	return S_OK;
}

static void *mesh_table[] = {(void *)object_QueryInterface, (void *)object_AddRef, (void *)object_Release, (void *)object_GetFactory, (void *)mesh_Open};
static const GUID *const mesh_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Mesh};

struct state_block {
	struct object base;
	D2D1_DRAWING_STATE_DESCRIPTION1 description;
	IDWriteRenderingParams *params;
};

static void state_block_destroy(struct object *base)
{
	struct state_block *self = (struct state_block *)base;
	if (self->params)
		IDWriteRenderingParams_Release(self->params);
}

static void STDMETHODCALLTYPE state_GetDescription(void *iface, D2D1_DRAWING_STATE_DESCRIPTION *out)
{
	memcpy(out, &((struct state_block *)iface)->description, sizeof(*out));
}
static void STDMETHODCALLTYPE state_SetDescription(void *iface, const D2D1_DRAWING_STATE_DESCRIPTION *in)
{
	memcpy(&((struct state_block *)iface)->description, in, sizeof(*in));
}
static void STDMETHODCALLTYPE state_GetDescription1(void *iface, D2D1_DRAWING_STATE_DESCRIPTION1 *out) { *out = ((struct state_block *)iface)->description; }
static void STDMETHODCALLTYPE state_SetDescription1(void *iface, const D2D1_DRAWING_STATE_DESCRIPTION1 *in) { ((struct state_block *)iface)->description = *in; }
static void STDMETHODCALLTYPE state_SetTextRenderingParams(void *iface, IDWriteRenderingParams *params)
{
	struct state_block *self = iface;
	if (params)
		IDWriteRenderingParams_AddRef(params);
	if (self->params)
		IDWriteRenderingParams_Release(self->params);
	self->params = params;
}
static void STDMETHODCALLTYPE state_GetTextRenderingParams(void *iface, IDWriteRenderingParams **params)
{
	struct state_block *self = iface;
	*params = self->params;
	if (self->params)
		IDWriteRenderingParams_AddRef(self->params);
}

static void **state_table;
static const GUID *const state_iids[] = {&IID_ID2D1Resource, &IID_ID2D1DrawingStateBlock, &IID_ID2D1DrawingStateBlock1};

static void build_resource_tables(void)
{
	stops_table = make_table(ID2D1GradientStopCollection1_table, ID2D1GradientStopCollection1_methods);
	set_resource(stops_table);
	stops_table[ID2D1GradientStopCollection1_GetGradientStopCount_slot] = (void *)stops_GetGradientStopCount;
	stops_table[ID2D1GradientStopCollection1_GetGradientStops_slot] = (void *)stops_GetGradientStops;
	stops_table[ID2D1GradientStopCollection1_GetColorInterpolationGamma_slot] = (void *)stops_GetColorInterpolationGamma;
	stops_table[ID2D1GradientStopCollection1_GetExtendMode_slot] = (void *)stops_GetExtendMode;
	stops_table[ID2D1GradientStopCollection1_GetGradientStops1_slot] = (void *)stops_GetGradientStops;
	stops_table[ID2D1GradientStopCollection1_GetPreInterpolationSpace_slot] = (void *)stops_GetSpace;
	stops_table[ID2D1GradientStopCollection1_GetPostInterpolationSpace_slot] = (void *)stops_GetSpace;
	stops_table[ID2D1GradientStopCollection1_GetBufferPrecision_slot] = (void *)stops_GetBufferPrecision;
	stops_table[ID2D1GradientStopCollection1_GetColorInterpolationMode_slot] = (void *)stops_GetColorInterpolationMode;

	bitmap_table = make_table(ID2D1Bitmap1_table, ID2D1Bitmap1_methods);
	set_resource(bitmap_table);
	bitmap_table[ID2D1Bitmap1_GetSize_slot] = (void *)bitmap_GetSize;
	bitmap_table[ID2D1Bitmap1_GetPixelSize_slot] = (void *)bitmap_GetPixelSize;
	bitmap_table[ID2D1Bitmap1_GetPixelFormat_slot] = (void *)bitmap_GetPixelFormat;
	bitmap_table[ID2D1Bitmap1_GetDpi_slot] = (void *)bitmap_GetDpi;
	bitmap_table[ID2D1Bitmap1_CopyFromBitmap_slot] = (void *)bitmap_CopyFromBitmap;
	bitmap_table[ID2D1Bitmap1_CopyFromMemory_slot] = (void *)bitmap_CopyFromMemory;
	bitmap_table[ID2D1Bitmap1_GetColorContext_slot] = (void *)bitmap_GetColorContext;
	bitmap_table[ID2D1Bitmap1_GetOptions_slot] = (void *)bitmap_GetOptions;
	bitmap_table[ID2D1Bitmap1_GetSurface_slot] = (void *)bitmap_GetSurface;
	bitmap_table[ID2D1Bitmap1_Map_slot] = (void *)bitmap_Map;
	bitmap_table[ID2D1Bitmap1_Unmap_slot] = (void *)bitmap_Unmap;

	command_list_table = make_table(ID2D1CommandList_table, ID2D1CommandList_methods);
	set_resource(command_list_table);
	command_list_table[ID2D1CommandList_Close_slot] = (void *)command_list_Close;

	solid_table = make_table(ID2D1SolidColorBrush_table, ID2D1SolidColorBrush_methods);
	linear_table = make_table(ID2D1LinearGradientBrush_table, ID2D1LinearGradientBrush_methods);
	radial_table = make_table(ID2D1RadialGradientBrush_table, ID2D1RadialGradientBrush_methods);
	bitmap_brush_table = make_table(ID2D1BitmapBrush1_table, ID2D1BitmapBrush1_methods);
	image_brush_table = make_table(ID2D1ImageBrush_table, ID2D1ImageBrush_methods);
	{
		void **tables[] = {solid_table, linear_table, radial_table, bitmap_brush_table, image_brush_table};
		int index;
		for (index = 0; index < 5; ++index) {
			set_resource(tables[index]);
			tables[index][ID2D1SolidColorBrush_SetOpacity_slot] = (void *)brush_SetOpacity;
			tables[index][ID2D1SolidColorBrush_SetTransform_slot] = (void *)brush_SetTransform;
			tables[index][ID2D1SolidColorBrush_GetOpacity_slot] = (void *)brush_GetOpacity;
			tables[index][ID2D1SolidColorBrush_GetTransform_slot] = (void *)brush_GetTransform;
		}
	}
	solid_table[ID2D1SolidColorBrush_SetColor_slot] = (void *)brush_SetColor;
	solid_table[ID2D1SolidColorBrush_GetColor_slot] = (void *)brush_GetColor;
	linear_table[ID2D1LinearGradientBrush_SetStartPoint_slot] = (void *)brush_SetStartPoint;
	linear_table[ID2D1LinearGradientBrush_SetEndPoint_slot] = (void *)brush_SetEndPoint;
	linear_table[ID2D1LinearGradientBrush_GetStartPoint_slot] = (void *)brush_GetStartPoint;
	linear_table[ID2D1LinearGradientBrush_GetEndPoint_slot] = (void *)brush_GetEndPoint;
	linear_table[ID2D1LinearGradientBrush_GetGradientStopCollection_slot] = (void *)brush_GetGradientStopCollection;
	radial_table[ID2D1RadialGradientBrush_SetCenter_slot] = (void *)brush_SetCenter;
	radial_table[ID2D1RadialGradientBrush_SetGradientOriginOffset_slot] = (void *)brush_SetGradientOriginOffset;
	radial_table[ID2D1RadialGradientBrush_SetRadiusX_slot] = (void *)brush_SetRadiusX;
	radial_table[ID2D1RadialGradientBrush_SetRadiusY_slot] = (void *)brush_SetRadiusY;
	radial_table[ID2D1RadialGradientBrush_GetCenter_slot] = (void *)brush_GetCenter;
	radial_table[ID2D1RadialGradientBrush_GetGradientOriginOffset_slot] = (void *)brush_GetGradientOriginOffset;
	radial_table[ID2D1RadialGradientBrush_GetRadiusX_slot] = (void *)brush_GetRadiusX;
	radial_table[ID2D1RadialGradientBrush_GetRadiusY_slot] = (void *)brush_GetRadiusY;
	radial_table[ID2D1RadialGradientBrush_GetGradientStopCollection_slot] = (void *)brush_GetGradientStopCollection;
	bitmap_brush_table[ID2D1BitmapBrush1_SetExtendModeX_slot] = (void *)brush_SetExtendModeX;
	bitmap_brush_table[ID2D1BitmapBrush1_SetExtendModeY_slot] = (void *)brush_SetExtendModeY;
	bitmap_brush_table[ID2D1BitmapBrush1_SetInterpolationMode_slot] = (void *)brush_SetInterpolationMode;
	bitmap_brush_table[ID2D1BitmapBrush1_SetBitmap_slot] = (void *)brush_SetBitmap;
	bitmap_brush_table[ID2D1BitmapBrush1_GetExtendModeX_slot] = (void *)brush_GetExtendModeX;
	bitmap_brush_table[ID2D1BitmapBrush1_GetExtendModeY_slot] = (void *)brush_GetExtendModeY;
	bitmap_brush_table[ID2D1BitmapBrush1_GetInterpolationMode_slot] = (void *)brush_GetInterpolationMode;
	bitmap_brush_table[ID2D1BitmapBrush1_GetBitmap_slot] = (void *)brush_GetBitmap;
	bitmap_brush_table[ID2D1BitmapBrush1_SetInterpolationMode1_slot] = (void *)brush_SetInterpolationMode;
	bitmap_brush_table[ID2D1BitmapBrush1_GetInterpolationMode1_slot] = (void *)brush_GetInterpolationMode;
	image_brush_table[ID2D1ImageBrush_SetImage_slot] = (void *)brush_SetImage;
	image_brush_table[ID2D1ImageBrush_SetExtendModeX_slot] = (void *)brush_SetExtendModeX;
	image_brush_table[ID2D1ImageBrush_SetExtendModeY_slot] = (void *)brush_SetExtendModeY;
	image_brush_table[ID2D1ImageBrush_SetInterpolationMode_slot] = (void *)brush_SetInterpolationMode;
	image_brush_table[ID2D1ImageBrush_SetSourceRectangle_slot] = (void *)brush_SetSourceRectangle;
	image_brush_table[ID2D1ImageBrush_GetImage_slot] = (void *)brush_GetImage;
	image_brush_table[ID2D1ImageBrush_GetExtendModeX_slot] = (void *)brush_GetExtendModeX;
	image_brush_table[ID2D1ImageBrush_GetExtendModeY_slot] = (void *)brush_GetExtendModeY;
	image_brush_table[ID2D1ImageBrush_GetInterpolationMode_slot] = (void *)brush_GetInterpolationMode;
	image_brush_table[ID2D1ImageBrush_GetSourceRectangle_slot] = (void *)brush_GetSourceRectangle;

	color_context_table = ALLOC(color_context_methods * sizeof(void *));
	memcpy(color_context_table, ID2D1ColorContext_table, ID2D1ColorContext_methods * sizeof(void *));
	color_context_table[color_context_type_slot] = (void *)color_context_GetColorContextType;
	color_context_table[color_context_dxgi_slot] = (void *)color_context_GetDXGIColorSpace;
	color_context_table[color_context_simple_slot] = (void *)color_context_GetSimpleColorProfile;
	set_resource(color_context_table);
	color_context_table[ID2D1ColorContext_GetColorSpace_slot] = (void *)color_context_GetColorSpace;
	color_context_table[ID2D1ColorContext_GetProfileSize_slot] = (void *)color_context_GetProfileSize;
	color_context_table[ID2D1ColorContext_GetProfile_slot] = (void *)color_context_GetProfile;

	layer_table = make_table(ID2D1Layer_table, ID2D1Layer_methods);
	set_resource(layer_table);
	layer_table[ID2D1Layer_GetSize_slot] = (void *)layer_GetSize;

	state_table = make_table(ID2D1DrawingStateBlock1_table, ID2D1DrawingStateBlock1_methods);
	set_resource(state_table);
	state_table[ID2D1DrawingStateBlock1_GetDescription_slot] = (void *)state_GetDescription;
	state_table[ID2D1DrawingStateBlock1_SetDescription_slot] = (void *)state_SetDescription;
	state_table[ID2D1DrawingStateBlock1_SetTextRenderingParams_slot] = (void *)state_SetTextRenderingParams;
	state_table[ID2D1DrawingStateBlock1_GetTextRenderingParams_slot] = (void *)state_GetTextRenderingParams;
	state_table[ID2D1DrawingStateBlock1_GetDescription_8_slot] = (void *)state_GetDescription1;
	state_table[ID2D1DrawingStateBlock1_SetDescription_9_slot] = (void *)state_SetDescription1;
}

/* ---- render targets and device contexts ---- */
enum { TARGET_HWND, TARGET_DC, TARGET_BITMAP, TARGET_WIC, TARGET_DXGI, TARGET_CONTEXT };

struct device;

/* One object answers as its render target, as a device context and for GDI interop: three interface pointers in one block. */
struct target {
	void **primary;
	void **context;
	void **gdi;
	void **composition;
	LONG refs;
	int kind;
	IUnknown *factory;
	struct device *device;
	struct bitmap *bitmap; /* what is drawn into */
	struct bitmap *own; /* the pixels of the window, device context or WIC bitmap the target was made for; weak */
	struct command_list *list; /* the command list that is the target, whose pixels `bitmap` is */
	D2D1_RECT_F path_box; /* while a path is sent to a list: what it covers, before its transform */
	HWND hwnd;
	HDC dc;
	RECT dc_rect;
	IWICBitmap *wic;
	D2D1_MATRIX_3X2_F transform;
	float dpi_x, dpi_y;
	D2D1_ANTIALIAS_MODE antialias;
	D2D1_TEXT_ANTIALIAS_MODE text_antialias;
	D2D1_UNIT_MODE unit;
	D2D1_PRIMITIVE_BLEND blend;
	/* While DrawImage draws with a composite mode of its own: that mode, counted from COMPOSITE_MODES. */
	UINT32 composite;
	D2D1_RENDERING_CONTROLS controls;
	D2D1_TAG tag1, tag2;
	IDWriteRenderingParams *params;
	BOOL drawing;
	/* Whether Direct2D drew since the target last handed its pixels on: a WIC bitmap is written back only then. */
	BOOL drawn;
	HRESULT error;
	UINT32 pushed;
	/* DirectComposition's clip, in pixels, under what the program pushes: the first of the pushes while it is set (see composition_Clip). */
	BOOL composition_clipped;
	D2D1_RECT_F composition_rect;
	D2D1_ANTIALIAS_MODE composition_mode;
	/* The part of one bitmap DirectComposition lets the program draw on, in pixels, under the composition clip while that bitmap is the
	   target (see composition_DrawingArea). */
	struct bitmap *area_bitmap; /* weak, only compared */
	RECT area;
	UINT32 base_pushes;
	/* The clips and layers pushed, as they were sent and on the pixels they were pushed on, to push them again on pixels that grow
	   under them. */
	struct pushed_state {
		struct bitmap *on; /* weak, only compared */
		struct command command;
		BYTE *data;
		size_t size;
	} pushes[32];
	D2D1_PIXEL_FORMAT format;
	/* GDI interop: a DIB section the program draws into between GetDC and ReleaseDC. */
	HDC gdi_dc;
	HBITMAP gdi_bitmap, gdi_previous;
	void *gdi_bits;
};

static void target_failed(struct target *target)
{
	if (!target->error)
		target->error = D2DERR_INVALID_CALL;
}

static void **hwnd_table, **dcrt_table, **bitmaprt_table, **rt_table, **context_table, **context_secondary_table, **gdi_table, **composition_table;

static struct target *target_of(void *iface)
{
	void **table = *(void ***)iface;
	if (table == context_secondary_table)
		return CONTAINER(iface, struct target, context);
	if (table == gdi_table)
		return CONTAINER(iface, struct target, gdi);
	if (table == composition_table)
		return CONTAINER(iface, struct target, composition);
	return iface;
}

static const GUID *const context_iids[] = {&IID_ID2D1DeviceContext, &IID_ID2D1DeviceContext1, &IID_ID2D1DeviceContext2, &IID_ID2D1DeviceContext3,
	&IID_ID2D1DeviceContext4, &IID_ID2D1DeviceContext5, &IID_ID2D1DeviceContext6};

static HRESULT STDMETHODCALLTYPE target_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct target *self = target_of(iface);
	void *found = NULL;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_ID2D1Resource) || same_guid(riid, &IID_ID2D1RenderTarget))
		found = &self->primary;
	else if (any_guid(riid, context_iids, 7))
		found = self->kind == TARGET_CONTEXT ? (void *)&self->primary : (void *)&self->context;
	else if (same_guid(riid, &IID_ID2D1HwndRenderTarget) && self->kind == TARGET_HWND)
		found = &self->primary;
	else if (same_guid(riid, &IID_ID2D1DCRenderTarget) && self->kind == TARGET_DC)
		found = &self->primary;
	else if (same_guid(riid, &IID_ID2D1BitmapRenderTarget) && self->kind == TARGET_BITMAP)
		found = &self->primary;
	else if (same_guid(riid, &IID_ID2D1GdiInteropRenderTarget))
		found = &self->gdi;
	else if (same_guid(riid, &composition_iid) && self->kind == TARGET_CONTEXT)
		found = &self->composition;
	if (!found) {
		*out = NULL;
		return no_interface(riid);
	}
	InterlockedIncrement(&self->refs);
	*out = found;
	return S_OK;
}

static ULONG STDMETHODCALLTYPE target_AddRef(void *iface)
{
	return (ULONG)InterlockedIncrement(&target_of(iface)->refs);
}

static ULONG STDMETHODCALLTYPE target_Release(void *iface)
{
	struct target *self = target_of(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		/* No queued command may name a target that is gone. */
		flush_queue();
		if (self->bitmap)
			object_Release(self->bitmap);
		if (self->list)
			object_Release(self->list);
		if (self->params)
			IDWriteRenderingParams_Release(self->params);
		if (self->wic)
			IWICBitmap_Release(self->wic);
		if (self->device)
			object_Release(self->device);
		if (self->factory)
			IUnknown_Release(self->factory);
		FREE(self);
	}
	return (ULONG)refs;
}

static void STDMETHODCALLTYPE target_GetFactory(void *iface, ID2D1Factory **factory)
{
	struct target *self = target_of(iface);
	*factory = (ID2D1Factory *)self->factory;
	IUnknown_AddRef(self->factory);
}

/* The matrix from the program's coordinates to pixels: its transform, then the resolution (device-independent pixels are 1/96 inch). */
static D2D1_MATRIX_3X2_F world(const struct target *self)
{
	D2D1_MATRIX_3X2_F scale = identity;
	if (self->unit == D2D1_UNIT_MODE_DIPS) {
		scale._11 = self->dpi_x / 96;
		scale._22 = self->dpi_y / 96;
	}
	return multiply(&self->transform, &scale);
}

static void command_start(const struct target *self, struct command *command, UINT32 op)
{
	D2D1_MATRIX_3X2_F m = world(self);
	memset(command, 0, sizeof(*command));
	command->op = op;
	command->antialias = self->antialias == D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	put_matrix(command->transform, &m);
	command->opacity = 1;
	if (op == OP_FILL_PATH || op == OP_STROKE_PATH || op == OP_DRAW_BITMAP || op == OP_FILL_MASK)
		command->blend = self->composite ? self->composite : (UINT32)self->blend;
}

/* ---- the commands of a command list ---- */
static D2D1_MATRIX_3X2_F matrix_of(const float *from)
{
	D2D1_MATRIX_3X2_F m;
	memcpy(&m, from, sizeof(m));
	return m;
}

/* The box around a rectangle after a transform. */
static D2D1_RECT_F box_after(const D2D1_RECT_F *rect, const D2D1_MATRIX_3X2_F *m)
{
	D2D1_RECT_F box = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
	int corner;
	for (corner = 0; corner < 4; ++corner) {
		const D2D1_POINT_2F at = {corner & 1 ? rect->right : rect->left, corner & 2 ? rect->bottom : rect->top}, to = apply(m, at);
		box.left = min(box.left, to.x);
		box.top = min(box.top, to.y);
		box.right = max(box.right, to.x);
		box.bottom = max(box.bottom, to.y);
	}
	return box;
}

static void box_meet(D2D1_RECT_F *box, const D2D1_RECT_F *other)
{
	box->left = max(box->left, other->left);
	box->top = max(box->top, other->top);
	box->right = min(box->right, other->right);
	box->bottom = min(box->bottom, other->bottom);
}

/* Widens what a list can reach by what a command covers inside the clips and layers of the list. */
static void list_cover(struct target *self, struct command_list *list, const struct command *command)
{
	const D2D1_MATRIX_3X2_F m = matrix_of(command->transform);
	D2D1_RECT_F box = {command->rect[0], command->rect[1], command->rect[2], command->rect[3]};
	UINT32 index;
	if (command->op == OP_FILL_PATH || command->op == OP_STROKE_PATH)
		box = self->path_box;
	else if (command->op == OP_FILL_MASK) {
		box.right = box.left + command->mask_width;
		box.bottom = box.top + command->mask_height;
	}
	box = box_after(&box, &m);
	for (index = 0; index < self->pushed && index < ARRAYSIZE(self->pushes); ++index)
		if (self->pushes[index].on == list->bitmap) {
			const struct command *pushed = &self->pushes[index].command;
			const D2D1_RECT_F rect = {pushed->rect[0], pushed->rect[1], pushed->rect[2], pushed->rect[3]};
			const D2D1_MATRIX_3X2_F moved = matrix_of(pushed->transform);
			const D2D1_RECT_F clip = box_after(&rect, &moved);
			box_meet(&box, &clip);
		}
	if (!(box.left < box.right) || !(box.top < box.bottom))
		return;
	if (list->reach.right <= list->reach.left)
		list->reach = box;
	else {
		list->reach.left = min(list->reach.left, box.left);
		list->reach.top = min(list->reach.top, box.top);
		list->reach.right = max(list->reach.right, box.right);
		list->reach.bottom = max(list->reach.bottom, box.bottom);
	}
	if (box.left < 0 || box.top < 0 || box.right > list->bitmap->pixels.width || box.bottom > list->bitmap->pixels.height)
		list->outside = TRUE;
}

/* Keeps a command of the list that is the target; NULL when it is not kept. */
static struct record *record_command(struct target *self, const struct command *command, const struct bytes *data)
{
	struct command_list *list = self->list;
	struct record *record;
	if (!list || list->closed || self->bitmap != list->bitmap)
		return NULL;
	if (command->op == OP_POP) {
		/* One pushed on the target the list took the place of is not the list's. */
		if (!list->depth)
			return NULL;
		--list->depth;
	} else if (command->op == OP_PUSH_CLIP || command->op == OP_PUSH_LAYER)
		++list->depth;
	else if (command->op == OP_CLEAR)
		list->flooded = command->color[3] > 0;
	else
		list_cover(self, list, command);
	if (list->record_count == list->record_room) {
		const UINT32 room = list->record_room ? list->record_room * 2 : 16;
		struct record *grown = GROW(list->records, room * sizeof(*grown));
		if (!grown) {
			self->error = E_OUTOFMEMORY;
			return NULL;
		}
		list->records = grown;
		list->record_room = room;
	}
	record = &list->records[list->record_count];
	memset(record, 0, sizeof(*record));
	record->command = *command;
	if (data && data->size) {
		if (!(record->data = ALLOC_UNSET(data->size))) {
			self->error = E_OUTOFMEMORY;
			return NULL;
		}
		memcpy(record->data, data->data, data->size);
		record->size = data->size;
	}
	if (command->bitmap)
		record->source = bitmap_over(command->bitmap);
	++list->record_count;
	return record;
}

static BOOL glyph_mask(const DWRITE_GLYPH_RUN *run, D2D1_POINT_2F baseline, const D2D1_MATRIX_3X2_F *m, BOOL aliased, DWRITE_MEASURING_MODE measuring,
	struct command *command, struct bytes *data);

/* Plays the commands of a list on a surface, the list's pixels moved by `place`. */
static void list_play(struct target *owner, const struct command_list *list, DWORD surface, const D2D1_MATRIX_3X2_F *place)
{
	struct command command;
	UINT32 index, depth = 0;
	for (index = 0; index < list->record_count; ++index) {
		const struct record *record = &list->records[index];
		struct bytes data = {0};
		D2D1_MATRIX_3X2_F m = matrix_of(record->command.transform);
		command = record->command;
		m = multiply(&m, place);
		put_matrix(command.transform, &m);
		if (record->source)
			command.bitmap = record->source->surface;
		depth += command.op == OP_PUSH_CLIP || command.op == OP_PUSH_LAYER;
		depth -= command.op == OP_POP;
		if (!record->run) {
			queue_command(owner, surface, &command, record->data, record->size);
			continue;
		}
		if ((!record->size || bytes_add(&data, record->data, record->size)) &&
			glyph_mask(record->run, record->baseline, &m, record->aliased, record->measuring, &command, &data))
			queue_command(owner, surface, &command, data.data, data.size);
		FREE(data.data);
	}
	memset(&command, 0, sizeof(command));
	command.op = OP_POP;
	put_matrix(command.transform, &identity);
	for (; depth; --depth)
		queue_command(owner, surface, &command, NULL, 0);
}

static LONG float_edge(float value, BOOL up);

/* A closed list whose commands go past its pixels has them played on pixels that reach as far, for what reads a list as a bitmap. */
static void list_settle(struct command_list *list)
{
	struct bitmap *before = list->bitmap, *wide;
	D2D1_SIZE_U size;
	if (!list->closed || !list->outside || !before)
		return;
	list->outside = FALSE;
	size.width = max(before->pixels.width, (UINT32)float_edge(min(max(list->reach.right, 1.0f), 16384.0f), TRUE));
	size.height = max(before->pixels.height, (UINT32)float_edge(min(max(list->reach.bottom, 1.0f), 16384.0f), TRUE));
	if ((size.width == before->pixels.width && size.height == before->pixels.height) || (UINT64)size.width * size.height > 32 * 1024 * 1024 ||
		!(wide = make_bitmap(before->base.factory, size, before->format, before->dpi_x, before->dpi_y, D2D1_BITMAP_OPTIONS_TARGET)))
		return;
	list_play(NULL, list, wide->surface, &identity);
	list->bitmap = wide;
	object_Release(before);
}

static void mark_changed(struct target *self, const struct command *command);
static void send_unrecorded(struct target *self, const struct command *command, const struct bytes *data)
{
	if (!self->bitmap)
		return;
	self->drawn = TRUE;
	mark_changed(self, command);
	/* A clear of the whole target does away with the drawings that wait for its texture; anything else drawn after them goes to the
	   pixels laid over them. */
	if (self->bitmap->held_count && command->op == OP_CLEAR && !self->pushed)
		held_forget(self->bitmap);
	if (self->bitmap->held_count && command->op == OP_POP && self->pushed <= self->bitmap->over_shared) {
		/* A clip pushed before the first drawing waited is popped where it was pushed too. */
		queue_command(self, self->bitmap->surface, command, NULL, 0);
		self->bitmap->over_shared = self->pushed - 1;
	} else if (self->bitmap->held_count)
		self->bitmap->over_drawn = TRUE;
	if (!queue_command(self, self->bitmap->held_count ? self->bitmap->over : self->bitmap->surface, command, data ? data->data : NULL,
			data ? data->size : 0) && !self->error)
		self->error = D2DERR_INVALID_CALL;
}

static void send(struct target *self, const struct command *command, const struct bytes *data)
{
	if (self->list)
		record_command(self, command, data);
	send_unrecorded(self, command, data);
}

/* A shape filled or stroked with a brush: the record, the brush's stops, the dash pattern and the path in that order. */
static void draw_path(struct target *self, const struct path *path, ID2D1Brush *brush, BOOL stroke, float width, ID2D1StrokeStyle *style)
{
	struct command command;
	struct bytes data = {0};
	struct stroke *pattern = (struct stroke *)style;
	command_start(self, &command, stroke ? OP_STROKE_PATH : OP_FILL_PATH);
	if (!path->count || !put_brush(&command, &data, (struct brush *)brush)) {
		FREE(data.data);
		return;
	}
	if (stroke) {
		float dashes[64];
		command.stroke_width = width;
		if (pattern) {
			command.start_cap = pattern->properties.startCap;
			command.end_cap = pattern->properties.endCap;
			command.dash_cap = pattern->properties.dashCap;
			command.line_join = pattern->properties.lineJoin;
			command.miter_limit = pattern->properties.miterLimit;
			command.dash_offset = pattern->properties.dashOffset * width;
			command.dashes = stroke_pattern(pattern, width, dashes);
			bytes_add(&data, dashes, command.dashes * sizeof(float));
		} else {
			command.miter_limit = 10;
		}
	}
	command.fill_mode = path->fill == D2D1_FILL_MODE_WINDING ? 1 : 0;
	command.path_floats = path->count;
	bytes_add(&data, path->data, path->count * sizeof(float));
	if (self->list) {
		const float around = stroke ? width / 2 * max(command.miter_limit, 1.5f) : 0;
		self->path_box = path_bounds(path, &identity);
		self->path_box.left -= around;
		self->path_box.top -= around;
		self->path_box.right += around;
		self->path_box.bottom += around;
	}
	send(self, &command, &data);
	FREE(data.data);
}

static void STDMETHODCALLTYPE target_DrawLine(void *iface, D2D1_POINT_2F p0, D2D1_POINT_2F p1, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	struct path path = {0};
	path_move(&path, p0);
	path_line(&path, p1);
	draw_path(target_of(iface), &path, brush, TRUE, width, style);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_DrawRectangle(void *iface, const D2D1_RECT_F *rect, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	struct path path = {0};
	path_rectangle(&path, rect);
	draw_path(target_of(iface), &path, brush, TRUE, width, style);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_FillRectangle(void *iface, const D2D1_RECT_F *rect, ID2D1Brush *brush)
{
	struct path path = {0};
	path_rectangle(&path, rect);
	draw_path(target_of(iface), &path, brush, FALSE, 0, NULL);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_DrawRoundedRectangle(void *iface, const D2D1_ROUNDED_RECT *rect, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	struct path path = {0};
	path_rounded(&path, rect);
	draw_path(target_of(iface), &path, brush, TRUE, width, style);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_FillRoundedRectangle(void *iface, const D2D1_ROUNDED_RECT *rect, ID2D1Brush *brush)
{
	struct path path = {0};
	path_rounded(&path, rect);
	draw_path(target_of(iface), &path, brush, FALSE, 0, NULL);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_DrawEllipse(void *iface, const D2D1_ELLIPSE *ellipse, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	struct path path = {0};
	path_ellipse(&path, ellipse->point.x, ellipse->point.y, ellipse->radiusX, ellipse->radiusY);
	draw_path(target_of(iface), &path, brush, TRUE, width, style);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_FillEllipse(void *iface, const D2D1_ELLIPSE *ellipse, ID2D1Brush *brush)
{
	struct path path = {0};
	path_ellipse(&path, ellipse->point.x, ellipse->point.y, ellipse->radiusX, ellipse->radiusY);
	draw_path(target_of(iface), &path, brush, FALSE, 0, NULL);
	path_free(&path);
}

static void STDMETHODCALLTYPE target_DrawGeometry(void *iface, ID2D1Geometry *geometry, ID2D1Brush *brush, FLOAT width, ID2D1StrokeStyle *style)
{
	if (geometry)
		draw_path(target_of(iface), &geometry_of(geometry)->path, brush, TRUE, width, style);
}

static void push_layer(struct target *self, const D2D1_LAYER_PARAMETERS *parameters);
static void pop(struct target *self);
static void STDMETHODCALLTYPE target_FillGeometry(void *iface, ID2D1Geometry *geometry, ID2D1Brush *brush, ID2D1Brush *opacity_brush)
{
	struct target *self = target_of(iface);
	D2D1_LAYER_PARAMETERS kept = {{-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX}, NULL, self->antialias, identity, 1, opacity_brush};
	if (!geometry)
		return;
	/* With a brush for the opacity both have to be bitmaps, of which the first gives the color. */
	if (opacity_brush && brush && ((struct brush *)brush)->kind != KIND_BITMAP) {
		if (!self->error)
			self->error = D2DERR_INCOMPATIBLE_BRUSH_TYPES;
		return;
	}
	if (opacity_brush)
		push_layer(self, &kept);
	draw_path(self, &geometry_of(geometry)->path, brush, FALSE, 0, NULL);
	if (opacity_brush)
		pop(self);
}

/* ---- geometry realizations: a geometry kept ready to fill or to stroke; it is drawn again from the geometry each time ---- */
struct realization {
	struct object base;
	struct geometry *geometry;
	BOOL stroked;
	float width;
	ID2D1StrokeStyle *style;
};

static void realization_destroy(struct object *base)
{
	struct realization *self = (struct realization *)base;
	IUnknown_Release((IUnknown *)self->geometry);
	if (self->style)
		IUnknown_Release((IUnknown *)self->style);
}

static void **realization_table;
static const GUID *const realization_iids[] = {&IID_ID2D1Resource, &IID_ID2D1GeometryRealization};

static HRESULT make_realization(void *iface, ID2D1Geometry *geometry, BOOL stroked, float width, ID2D1StrokeStyle *style,
	ID2D1GeometryRealization **out)
{
	struct realization *self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!geometry)
		return E_INVALIDARG;
	if (!realization_table) {
		realization_table = make_table(ID2D1GeometryRealization_table, ID2D1GeometryRealization_methods);
		set_resource(realization_table);
	}
	if (!(self = ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	object_init(&self->base, realization_table, realization_destroy, realization_iids, 2, target_of(iface)->factory);
	self->geometry = (struct geometry *)geometry;
	IUnknown_AddRef((IUnknown *)geometry);
	self->stroked = stroked;
	self->width = width;
	self->style = style;
	if (style)
		IUnknown_AddRef((IUnknown *)style);
	*out = (ID2D1GeometryRealization *)self;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE context_CreateFilledGeometryRealization(void *iface, ID2D1Geometry *geometry, FLOAT tolerance,
	ID2D1GeometryRealization **out)
{
	return make_realization(iface, geometry, FALSE, 0, NULL, out);
}

static HRESULT STDMETHODCALLTYPE context_CreateStrokedGeometryRealization(void *iface, ID2D1Geometry *geometry, FLOAT tolerance,
	FLOAT width, ID2D1StrokeStyle *style, ID2D1GeometryRealization **out)
{
	return make_realization(iface, geometry, TRUE, width, style, out);
}

static void STDMETHODCALLTYPE context_DrawGeometryRealization(void *iface, ID2D1GeometryRealization *realization, ID2D1Brush *brush)
{
	const struct realization *self = (const struct realization *)realization;
	if (self)
		draw_path(target_of(iface), &geometry_of(self->geometry)->path, brush, self->stroked, self->width, self->style);
}

/* A bitmap into a destination rectangle (by default its size in device-independent pixels) from a part of it (by default all). */
/* Drawing begins a new frame; a texture is read at most once in each. */
static LONG frame_number;

/* A bitmap over a Direct3D texture that the program fills itself, with its device or with a copy, is drawn with the texture's pixels:
 * they come through a staging copy into the bitmap's host surface. The texture is copied and mapped once a frame, which waits for the
 * device once, and only the areas the drawings sample go to the host surface: Office draws its ribbon icons as small pieces of one
 * large atlas. Formats without four bytes a pixel other than A8 are left as they are. */
static BOOL area_within(const RECT *areas, UINT32 count, const RECT *area)
{
	UINT32 index;
	for (index = 0; index < count; ++index)
		if (areas[index].left <= area->left && areas[index].top <= area->top && areas[index].right >= area->right
			&& areas[index].bottom >= area->bottom)
			return TRUE;
	return FALSE;
}

/* Makes the texture readable in the mapped staging texture: its first read in a frame copies the whole of it and maps it, which waits for
 * the device once, and every later area of the frame is read from that mapping. Copying the areas one by one waited for the device at
 * each new one, and Office samples dozens of icons of its atlas a frame. */
static BOOL stage_texture(struct bitmap *bitmap, const D3D11_TEXTURE2D_DESC *texture_desc, ID3D11Texture2D *texture)
{
	if (bitmap->staging_mapped.pData)
		return TRUE;
	if (!bitmap->staging) {
		ID3D11Device *device = NULL;
		D3D11_TEXTURE2D_DESC desc = *texture_desc;
		ID3D11Texture2D_GetDevice(texture, &device);
		if (!device)
			return FALSE;
		desc.MipLevels = 1;
		desc.ArraySize = 1;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.MiscFlags = 0;
		ID3D11Device_GetImmediateContext(device, &bitmap->staging_context);
		if (!bitmap->staging_context || FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &bitmap->staging))) {
			if (bitmap->staging_context)
				ID3D11DeviceContext_Release(bitmap->staging_context);
			bitmap->staging_context = NULL;
			bitmap->staging = NULL;
			ID3D11Device_Release(device);
			return FALSE;
		}
		ID3D11Device_Release(device);
	}
	ID3D11DeviceContext_CopySubresourceRegion(bitmap->staging_context, (ID3D11Resource *)bitmap->staging, 0, 0, 0, 0, (ID3D11Resource *)texture, 0, NULL);
	if (FAILED(ID3D11DeviceContext_Map(bitmap->staging_context, (ID3D11Resource *)bitmap->staging, 0, D3D11_MAP_READ, 0, &bitmap->staging_mapped))) {
		bitmap->staging_mapped.pData = NULL;
		return FALSE;
	}
	return TRUE;
}

static void read_texture(struct bitmap *bitmap, const RECT *wanted)
{
	ID3D11Texture2D *texture = NULL;
	D3D11_TEXTURE2D_DESC desc;
	BYTE *pixels;
	UINT32 row, column, index, width, height;
	RECT area = {0, 0, (LONG)bitmap->pixels.width, (LONG)bitmap->pixels.height};
	const LONG frame = frame_number;
	if (bitmap->targeted)
		return;
	if (bitmap->read_frame != frame) {
		/* The texture may have changed since: what the staging copy holds is old, and the areas read become the guess for this frame. */
		bitmap->read_frame = frame;
		bitmap->read_count = 0;
		if (bitmap->staging_mapped.pData) {
			ID3D11DeviceContext_Unmap(bitmap->staging_context, (ID3D11Resource *)bitmap->staging, 0);
			bitmap->staging_mapped.pData = NULL;
		}
	}
	if (wanted && bitmap->read_count < ARRAYSIZE(bitmap->read)) {
		area.left = max(wanted->left, 0);
		area.top = max(wanted->top, 0);
		area.right = min(wanted->right, (LONG)bitmap->pixels.width);
		area.bottom = min(wanted->bottom, (LONG)bitmap->pixels.height);
		if (area.right <= area.left || area.bottom <= area.top)
			return;
	}
	if (area_within(bitmap->read, bitmap->read_count, &area))
		return;
	if (bitmap->read_count < ARRAYSIZE(bitmap->read))
		bitmap->read[bitmap->read_count++] = area;
	else {
		/* Past as many areas as the frame keeps, the whole texture is read and stands for them all. */
		bitmap->read[0] = area;
		bitmap->read_count = 1;
	}
	width = (UINT32)(area.right - area.left);
	height = (UINT32)(area.bottom - area.top);
	if (FAILED(dxgi_texture(bitmap->dxgi, &IID_ID3D11Texture2D, (void **)&texture)))
		return;
	ID3D11Texture2D_GetDesc(texture, &desc);
	if (desc.SampleDesc.Count != 1 || desc.Width != bitmap->pixels.width || desc.Height != bitmap->pixels.height
		|| (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM && desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB && desc.Format != DXGI_FORMAT_B8G8R8X8_UNORM
			&& desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && desc.Format != DXGI_FORMAT_A8_UNORM)
		|| !stage_texture(bitmap, &desc, texture)) {
		ID3D11Texture2D_Release(texture);
		return;
	}
	if ((pixels = ALLOC_UNSET((size_t)width * height * 4))) {
		const UINT32 depth = desc.Format == DXGI_FORMAT_A8_UNORM ? 1 : 4;
		for (row = 0; row < height; ++row) {
			const BYTE *from = (const BYTE *)bitmap->staging_mapped.pData + (size_t)(area.top + row) * bitmap->staging_mapped.RowPitch
				+ (size_t)area.left * depth;
			BYTE *to = pixels + (size_t)row * width * 4;
			if (depth == 1)
				/* An alpha-only bitmap draws as black of that coverage. */
				for (column = 0; column < width; ++column) {
					to[column * 4] = to[column * 4 + 1] = to[column * 4 + 2] = 0;
					to[column * 4 + 3] = from[column];
				}
			else if (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
				for (column = 0; column < width; ++column) {
					to[column * 4] = from[column * 4 + 2];
					to[column * 4 + 1] = from[column * 4 + 1];
					to[column * 4 + 2] = from[column * 4];
					to[column * 4 + 3] = from[column * 4 + 3];
				}
			else
				memcpy(to, from, (size_t)width * 4);
		}
		canvas_pixels(bitmap->surface, (INT32)area.left, (INT32)area.top, width, height, pixels, width * 4, 1);
		FREE(pixels);
	}
	ID3D11Texture2D_Release(texture);
}

/* A command list has no size of its own: drawing past the pixels it keeps, as far as a bitmap drawn at a place says, makes them reach
 * that far, the pixels drawn so far kept where they are and the clips and layers pushed on them pushed again. A clip pushed on the
 * target the list took the place of stays with that target: paint.net clips its window, then records its whole document. Not under a
 * layer with an opacity, whose content is held apart from the pixels until it is popped. */
static void list_reach(struct target *self, const D2D1_RECT_F *destination)
{
	const D2D1_MATRIX_3X2_F m = world(self);
	struct bitmap *bitmap = self->bitmap;
	float right = 0, bottom = 0;
	UINT32 width, height;
	DWORD surface;
	BYTE *pixels;
	int corner;
	UINT32 index;
	if (!self->list || self->list->closed || !bitmap || self->pushed > ARRAYSIZE(self->pushes))
		return;
	for (index = 0; index < self->pushed; ++index)
		if (self->pushes[index].on == bitmap && self->pushes[index].command.op == OP_PUSH_LAYER &&
			(self->pushes[index].command.opacity < 1.0f || self->pushes[index].command.brush))
			return;
	for (corner = 0; corner < 4; ++corner) {
		const float x = corner & 1 ? destination->right : destination->left, y = corner & 2 ? destination->bottom : destination->top;
		right = max(right, x * m._11 + y * m._21 + m._31);
		bottom = max(bottom, x * m._12 + y * m._22 + m._32);
	}
	right = min(right, 16384.0f);
	bottom = min(bottom, 16384.0f);
	width = max(bitmap->pixels.width, (UINT32)right + ((float)(UINT32)right < right));
	height = max(bitmap->pixels.height, (UINT32)bottom + ((float)(UINT32)bottom < bottom));
	if ((width == bitmap->pixels.width && height == bitmap->pixels.height) || !(surface = RavenCanvasCreate(width, height)))
		return;
	if ((pixels = ALLOC_UNSET((size_t)bitmap->pixels.width * bitmap->pixels.height * 4))) {
		canvas_pixels(bitmap->surface, 0, 0, bitmap->pixels.width, bitmap->pixels.height, pixels, bitmap->pixels.width * 4, 0);
		canvas_pixels(surface, 0, 0, bitmap->pixels.width, bitmap->pixels.height, pixels, bitmap->pixels.width * 4, 1);
		FREE(pixels);
	}
	canvas_destroy(bitmap->surface);
	bitmap->surface = surface;
	bitmap->pixels.width = width;
	bitmap->pixels.height = height;
	for (index = 0; index < self->pushed; ++index)
		if (self->pushes[index].on == bitmap)
			queue_command(self, surface, &self->pushes[index].command, self->pushes[index].data, self->pushes[index].size);
}

static void draw_bitmap(struct target *self, struct bitmap *bitmap, const D2D1_RECT_F *destination, float opacity, UINT32 interpolation,
	const D2D1_RECT_F *source)
{
	struct command command;
	if (!bitmap)
		return;
	share_in(bitmap);
	if (bitmap->dxgi) {
		/* The source in pixels, a pixel wider on each side for the filtering that samples beside it. */
		RECT wanted;
		const float left = source ? source->left * bitmap->dpi_x / 96 : 0, top = source ? source->top * bitmap->dpi_y / 96 : 0;
		const float right = source ? source->right * bitmap->dpi_x / 96 : (float)bitmap->pixels.width;
		const float bottom = source ? source->bottom * bitmap->dpi_y / 96 : (float)bitmap->pixels.height;
		wanted.left = (LONG)left - 1;
		wanted.top = (LONG)top - 1;
		wanted.right = (LONG)right + 2;
		wanted.bottom = (LONG)bottom + 2;
		read_texture(bitmap, &wanted);
	}
	if (destination)
		list_reach(self, destination);
	command_start(self, &command, OP_DRAW_BITMAP);
	command.bitmap = bitmap->surface;
	command.opacity = opacity;
	command.interpolation = interpolation;
	if (source) {
		command.source[0] = source->left * bitmap->dpi_x / 96;
		command.source[1] = source->top * bitmap->dpi_y / 96;
		command.source[2] = (source->right - source->left) * bitmap->dpi_x / 96;
		command.source[3] = (source->bottom - source->top) * bitmap->dpi_y / 96;
	} else {
		command.source[2] = (float)bitmap->pixels.width;
		command.source[3] = (float)bitmap->pixels.height;
	}
	if (destination) {
		command.rect[0] = destination->left;
		command.rect[1] = destination->top;
		command.rect[2] = destination->right;
		command.rect[3] = destination->bottom;
	} else {
		command.rect[2] = source ? source->right - source->left : bitmap->pixels.width * 96.0f / bitmap->dpi_x;
		command.rect[3] = source ? source->bottom - source->top : bitmap->pixels.height * 96.0f / bitmap->dpi_y;
	}
	send(self, &command, NULL);
}

static void STDMETHODCALLTYPE target_DrawBitmap(void *iface, ID2D1Bitmap *bitmap, const D2D1_RECT_F *destination, FLOAT opacity,
	D2D1_BITMAP_INTERPOLATION_MODE interpolation, const D2D1_RECT_F *source)
{
	draw_bitmap(target_of(iface), (struct bitmap *)bitmap, destination, opacity, interpolation, source);
}

static void STDMETHODCALLTYPE target_DrawBitmap1(void *iface, ID2D1Bitmap *bitmap, const D2D1_RECT_F *destination, FLOAT opacity,
	D2D1_INTERPOLATION_MODE interpolation, const D2D1_RECT_F *source, const D2D1_MATRIX_4X4_F *perspective)
{
	draw_bitmap(target_of(iface), (struct bitmap *)bitmap, destination, opacity, interpolation, source);
}

struct effect;
static struct effect *effect_of_image(ID2D1Image *image);
static ID2D1Image *effect_drawn_input(struct effect *effect);
static void draw_effect(struct target *self, struct effect *effect, const D2D1_POINT_2F *offset, const D2D1_RECT_F *rect,
	D2D1_INTERPOLATION_MODE interpolation);

/* Draws a command list by playing its commands at the size it is drawn at, on pixels of their own that are then drawn as an image is, with
 * the composite mode asked for. FALSE when the list's own pixels are what that gives: drawn at their size on whole pixels. */
static BOOL draw_list(struct target *self, struct command_list *list, const D2D1_POINT_2F *offset, const D2D1_RECT_F *rect)
{
	const D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
	const D2D1_MATRIX_3X2_F before = self->transform, onto = world(self);
	const D2D1_UNIT_MODE unit = self->unit;
	D2D1_MATRIX_3X2_F place = identity;
	D2D1_RECT_F box, shown, target;
	D2D1_SIZE_U size;
	struct bitmap *played;
	if (!list->record_count || !list->bitmap || !self->bitmap)
		return FALSE;
	place._11 = 96.0f / list->bitmap->dpi_x;
	place._22 = 96.0f / list->bitmap->dpi_y;
	place._31 = (offset ? offset->x : 0) - (rect ? rect->left : 0);
	place._32 = (offset ? offset->y : 0) - (rect ? rect->top : 0);
	place = multiply(&place, &onto);
	if (!list->outside && list->reach.left >= 0 && list->reach.top >= 0 && place._11 > 0.9999f && place._11 < 1.0001f && place._22 > 0.9999f &&
		place._22 < 1.0001f && place._12 > -1e-5f && place._12 < 1e-5f && place._21 > -1e-5f && place._21 < 1e-5f &&
		place._31 == (float)float_edge(place._31, FALSE) && place._32 == (float)float_edge(place._32, FALSE))
		return FALSE;
	target.left = target.top = self->list ? -8192.0f : 0;
	target.right = self->list ? 8192.0f : (float)self->bitmap->pixels.width;
	target.bottom = self->list ? 8192.0f : (float)self->bitmap->pixels.height;
	box = list->flooded ? target : box_after(&list->reach, &place);
	box_meet(&box, &target);
	if (rect) {
		/* The part asked for, whose corner lies at the offset. */
		const D2D1_RECT_F part = {offset ? offset->x : 0, offset ? offset->y : 0, (offset ? offset->x : 0) + rect->right - rect->left,
			(offset ? offset->y : 0) + rect->bottom - rect->top};
		shown = box_after(&part, &onto);
		box_meet(&box, &shown);
	}
	if (!(box.left < box.right) || !(box.top < box.bottom))
		return TRUE;
	box.left = (float)float_edge(box.left, FALSE);
	box.top = (float)float_edge(box.top, FALSE);
	box.right = (float)float_edge(box.right, TRUE);
	box.bottom = (float)float_edge(box.bottom, TRUE);
	size.width = (UINT32)(box.right - box.left);
	size.height = (UINT32)(box.bottom - box.top);
	if (!(played = make_bitmap(self->factory, size, format, 96, 96, D2D1_BITMAP_OPTIONS_NONE)))
		return TRUE;
	place._31 -= box.left;
	place._32 -= box.top;
	if (rect) {
		D2D1_MATRIX_3X2_F moved = onto;
		struct command clip;
		command_start(self, &clip, OP_PUSH_CLIP);
		moved._31 -= box.left;
		moved._32 -= box.top;
		put_matrix(clip.transform, &moved);
		clip.rect[0] = offset ? offset->x : 0;
		clip.rect[1] = offset ? offset->y : 0;
		clip.rect[2] = clip.rect[0] + rect->right - rect->left;
		clip.rect[3] = clip.rect[1] + rect->bottom - rect->top;
		queue_command(self, played->surface, &clip, NULL, 0);
	}
	list_play(self, list, played->surface, &place);
	if (rect) {
		struct command end;
		command_start(self, &end, OP_POP);
		queue_command(self, played->surface, &end, NULL, 0);
	}
	self->transform = identity;
	self->unit = D2D1_UNIT_MODE_PIXELS;
	draw_bitmap(self, played, &box, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
	self->transform = before;
	self->unit = unit;
	object_Release(played);
	return TRUE;
}

/* DrawImage of a bitmap, or of what a command list drew, at an offset; an effect draws the input it passes through. */
static void draw_image(struct target *self, ID2D1Image *image, const D2D1_POINT_2F *offset, const D2D1_RECT_F *rect,
	D2D1_INTERPOLATION_MODE interpolation)
{
	ID2D1Bitmap *bitmap = NULL;
	struct bitmap *b;
	D2D1_RECT_F destination, source;
	if (command_list_of(image) && draw_list(self, command_list_of(image), offset, rect))
		return;
	if (!(bitmap = image_bitmap(image))) {
		struct effect *effect = effect_of_image(image);
		ID2D1Image *input = effect ? effect_drawn_input(effect) : NULL;
		/* A list nothing was drawn into draws nothing. */
		if (command_list_of(image))
			return;
		if (!effect) {
			unimplemented("ID2D1DeviceContext", "DrawImage of an image that is not a bitmap");
			return;
		}
		/* An effect that passes an input through draws that input; any other is rendered. */
		if (input && input != image)
			draw_image(self, input, offset, rect, interpolation);
		else
			draw_effect(self, effect, offset, rect, interpolation);
		return;
	}
	b = (struct bitmap *)bitmap;
	if (rect)
		source = *rect;
	else {
		source.left = source.top = 0;
		source.right = b->pixels.width * 96.0f / b->dpi_x;
		source.bottom = b->pixels.height * 96.0f / b->dpi_y;
	}
	destination.left = (offset ? offset->x : 0);
	destination.top = (offset ? offset->y : 0);
	destination.right = destination.left + source.right - source.left;
	destination.bottom = destination.top + source.bottom - source.top;
	draw_bitmap(self, b, &destination, 1, interpolation, &source);
	object_Release(bitmap);
}

static void STDMETHODCALLTYPE target_DrawImage(void *iface, ID2D1Image *image, const D2D1_POINT_2F *offset, const D2D1_RECT_F *rect,
	D2D1_INTERPOLATION_MODE interpolation, D2D1_COMPOSITE_MODE mode)
{
	struct target *self = target_of(iface);
	/* A mode of its own goes before the blend of primitives set on the target. */
	self->composite = mode == D2D1_COMPOSITE_MODE_SOURCE_OVER ? 0 : COMPOSITE_MODES + (UINT32)mode;
	draw_image(self, image, offset, rect, interpolation);
	self->composite = 0;
}

/* The coverage of a mask bitmap (its alpha) painted with a brush into a destination rectangle. */
static void STDMETHODCALLTYPE target_FillOpacityMask(void *iface, ID2D1Bitmap *mask, ID2D1Brush *brush, D2D1_OPACITY_MASK_CONTENT content,
	const D2D1_RECT_F *destination, const D2D1_RECT_F *source)
{
	struct target *self = target_of(iface);
	struct bitmap *bitmap = (struct bitmap *)mask;
	struct command command;
	struct bytes data = {0};
	BYTE *pixels;
	UINT32 index, count;
	if (!bitmap)
		return;
	count = bitmap->pixels.width * bitmap->pixels.height;
	if (!(pixels = ALLOC((size_t)count * 4)))
		return;
	canvas_pixels(bitmap->surface, 0, 0, bitmap->pixels.width, bitmap->pixels.height, pixels, bitmap->pixels.width * 4, 0);
	for (index = 0; index < count; ++index)
		pixels[index] = pixels[index * 4 + 3];
	command_start(self, &command, OP_FILL_MASK);
	if (!put_brush(&command, &data, (struct brush *)brush)) {
		FREE(pixels);
		FREE(data.data);
		return;
	}
	{
		/* The part of the mask the source names (by default all of it) is stretched to the destination (by default the mask's size at
		 * the origin) through the transform. */
		const UINT32 full_width = bitmap->pixels.width, full_height = bitmap->pixels.height;
		UINT32 left = 0, top = 0, width = full_width, height = full_height, row;
		D2D1_MATRIX_3X2_F stretch = identity, m = world(self);
		if (source) {
			const float x0 = source->left < 0 ? 0 : source->left, y0 = source->top < 0 ? 0 : source->top;
			const float x1 = source->right > full_width ? full_width : source->right, y1 = source->bottom > full_height ? full_height : source->bottom;
			if (x1 <= x0 || y1 <= y0) {
				FREE(pixels);
				FREE(data.data);
				return;
			}
			left = (UINT32)x0;
			top = (UINT32)y0;
			width = (UINT32)(x1 + 0.5f) - left;
			height = (UINT32)(y1 + 0.5f) - top;
			if (!width || !height || left + width > full_width || top + height > full_height) {
				FREE(pixels);
				FREE(data.data);
				return;
			}
			for (row = 0; row < height; ++row)
				memmove(pixels + (size_t)row * width, pixels + (size_t)(top + row) * full_width + left, width);
		}
		if (destination) {
			stretch._11 = (destination->right - destination->left) / width;
			stretch._22 = (destination->bottom - destination->top) / height;
			stretch._31 = destination->left;
			stretch._32 = destination->top;
		} else {
			stretch._11 = (float)full_width / width;
			stretch._22 = (float)full_height / height;
		}
		m = multiply(&stretch, &m);
		put_matrix(command.transform, &m);
		command.mask_width = width;
		command.mask_height = height;
		count = width * height;
	}
	bytes_add(&data, pixels, count);
	send(self, &command, &data);
	FREE(pixels);
	FREE(data.data);
}

/* ID2D1DeviceContext::FillOpacityMask: the same, without the content kind the render target form takes. */
static void STDMETHODCALLTYPE context_FillOpacityMask(void *iface, ID2D1Bitmap *mask, ID2D1Brush *brush, const D2D1_RECT_F *destination,
	const D2D1_RECT_F *source)
{
	target_FillOpacityMask(iface, mask, brush, D2D1_OPACITY_MASK_CONTENT_GRAPHICS, destination, source);
}

static void STDMETHODCALLTYPE target_SetTransform(void *iface, const D2D1_MATRIX_3X2_F *m) { target_of(iface)->transform = *m; }
static void STDMETHODCALLTYPE target_GetTransform(void *iface, D2D1_MATRIX_3X2_F *m) { *m = target_of(iface)->transform; }
static void STDMETHODCALLTYPE target_SetAntialiasMode(void *iface, D2D1_ANTIALIAS_MODE mode) { target_of(iface)->antialias = mode; }
static D2D1_ANTIALIAS_MODE STDMETHODCALLTYPE target_GetAntialiasMode(void *iface) { return target_of(iface)->antialias; }
static void STDMETHODCALLTYPE target_SetTextAntialiasMode(void *iface, D2D1_TEXT_ANTIALIAS_MODE mode) { target_of(iface)->text_antialias = mode; }
static D2D1_TEXT_ANTIALIAS_MODE STDMETHODCALLTYPE target_GetTextAntialiasMode(void *iface) { return target_of(iface)->text_antialias; }
static void STDMETHODCALLTYPE target_SetTextRenderingParams(void *iface, IDWriteRenderingParams *params)
{
	struct target *self = target_of(iface);
	if (params)
		IDWriteRenderingParams_AddRef(params);
	if (self->params)
		IDWriteRenderingParams_Release(self->params);
	self->params = params;
}
static void STDMETHODCALLTYPE target_GetTextRenderingParams(void *iface, IDWriteRenderingParams **params)
{
	struct target *self = target_of(iface);
	*params = self->params;
	if (self->params)
		IDWriteRenderingParams_AddRef(self->params);
}
static void STDMETHODCALLTYPE target_SetTags(void *iface, D2D1_TAG tag1, D2D1_TAG tag2)
{
	target_of(iface)->tag1 = tag1;
	target_of(iface)->tag2 = tag2;
}
static void STDMETHODCALLTYPE target_GetTags(void *iface, D2D1_TAG *tag1, D2D1_TAG *tag2)
{
	if (tag1) *tag1 = target_of(iface)->tag1;
	if (tag2) *tag2 = target_of(iface)->tag2;
}

/* A clip or layer pushed is kept as it was sent, its data with it. */
static void keep_push(struct target *self, const struct command *command, struct bytes *data)
{
	if (self->pushed < ARRAYSIZE(self->pushes)) {
		struct pushed_state *state = &self->pushes[self->pushed];
		state->on = self->bitmap;
		state->command = *command;
		state->data = data ? data->data : NULL;
		state->size = data ? data->size : 0;
	} else if (data && data->data) {
		FREE(data->data);
	}
	++self->pushed;
}

static void push_layer(struct target *self, const D2D1_LAYER_PARAMETERS *parameters)
{
	struct command command;
	struct bytes data = {0};
	command_start(self, &command, OP_PUSH_LAYER);
	/* The brush lies in the target's space as the layer is pushed. One without a bitmap to paint leaves nothing of the content. */
	if (parameters->opacityBrush && !put_brush(&command, &data, (struct brush *)parameters->opacityBrush)) {
		command.brush = 0;
		command.stops = 0;
		command.opacity = 0;
		data.size = 0;
	}
	command.opacity *= parameters->opacity;
	command.rect[0] = parameters->contentBounds.left;
	command.rect[1] = parameters->contentBounds.top;
	command.rect[2] = parameters->contentBounds.right;
	command.rect[3] = parameters->contentBounds.bottom;
	command.antialias = parameters->maskAntialiasMode == D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	if (parameters->geometricMask) {
		/* The mask is in its own transform, then the target's: its points are carried to the target's space here. */
		struct path mask;
		path_copy(&mask, &geometry_of(parameters->geometricMask)->path);
		path_transform(&mask, &parameters->maskTransform);
		command.fill_mode = mask.fill == D2D1_FILL_MODE_WINDING ? 1 : 0;
		command.path_floats = mask.count;
		bytes_add(&data, mask.data, mask.count * sizeof(float));
		path_free(&mask);
	}
	send(self, &command, &data);
	keep_push(self, &command, &data);
}

static void STDMETHODCALLTYPE target_PushLayer(void *iface, const D2D1_LAYER_PARAMETERS *parameters, ID2D1Layer *layer)
{
	push_layer(target_of(iface), parameters);
}

static void STDMETHODCALLTYPE target_PushLayer1(void *iface, const D2D1_LAYER_PARAMETERS1 *parameters, ID2D1Layer *layer)
{
	push_layer(target_of(iface), (const D2D1_LAYER_PARAMETERS *)parameters);
}

static void pop(struct target *self)
{
	struct command command;
	if (self->pushed <= self->base_pushes)
		return;
	command_start(self, &command, OP_POP);
	send(self, &command, NULL);
	if (self->pushed <= ARRAYSIZE(self->pushes) && self->pushes[self->pushed - 1].data)
		FREE(self->pushes[self->pushed - 1].data);
	--self->pushed;
}

/* The composition clip and the drawing area of the target, whichever are set, met in one rectangle; FALSE when neither is. */
static BOOL base_clip(const struct target *self, D2D1_RECT_F *rect)
{
	const BOOL area = self->bitmap && self->bitmap == self->area_bitmap;
	if (!self->composition_clipped && !area)
		return FALSE;
	*rect = self->composition_clipped ? self->composition_rect : (D2D1_RECT_F){-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX};
	if (area) {
		rect->left = max(rect->left, (float)self->area.left);
		rect->top = max(rect->top, (float)self->area.top);
		rect->right = min(rect->right, (float)self->area.right);
		rect->bottom = min(rect->bottom, (float)self->area.bottom);
	}
	return TRUE;
}

/* A drawing can change the target only within the composition clip and drawing area under it, the whole target without them. */
static LONG float_edge(float value, BOOL up);
static void mark_changed(struct target *self, const struct command *command)
{
	struct bitmap *bitmap = self->bitmap;
	D2D1_RECT_F rect;
	if (command->op == OP_PUSH_CLIP || command->op == OP_PUSH_LAYER || command->op == OP_POP || bitmap->changed_anywhere)
		return;
	if (!self->base_pushes || !base_clip(self, &rect)) {
		bitmap->changed_anywhere = TRUE;
		return;
	}
	const RECT area = {max(float_edge(rect.left, FALSE), 0), max(float_edge(rect.top, FALSE), 0),
		min(float_edge(rect.right, TRUE), (LONG)bitmap->pixels.width), min(float_edge(rect.bottom, TRUE), (LONG)bitmap->pixels.height)};
	if (area.right <= area.left || area.bottom <= area.top)
		return;
	if (bitmap->changed.right <= bitmap->changed.left || bitmap->changed.bottom <= bitmap->changed.top)
		bitmap->changed = area;
	else
		UnionRect(&bitmap->changed, &bitmap->changed, &area);
}

/* Pushes the composition clip and drawing area under nothing else, in pixels whatever the transform, when either is set. */
static void push_composition_clip(struct target *self)
{
	static const float still[6] = {1, 0, 0, 1, 0, 0};
	struct command command;
	D2D1_RECT_F rect;
	if (!base_clip(self, &rect))
		return;
	command_start(self, &command, OP_PUSH_CLIP);
	memcpy(command.transform, still, sizeof(still));
	command.antialias = self->composition_clipped && self->composition_mode == D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	command.rect[0] = rect.left;
	command.rect[1] = rect.top;
	command.rect[2] = rect.right;
	command.rect[3] = rect.bottom;
	send(self, &command, NULL);
	keep_push(self, &command, NULL);
	self->base_pushes = 1;
}

/* Takes off what the program pushed and the composition clip under it, keeping the program's pushes in `above`, top first; returns how
   many it kept. */
static UINT32 lift_pushes(struct target *self, struct pushed_state *above)
{
	UINT32 count = 0;
	while (self->pushed > self->base_pushes) {
		above[count] = self->pushes[self->pushed - 1];
		self->pushes[self->pushed - 1].data = NULL;
		pop(self);
		++count;
	}
	self->base_pushes = 0;
	pop(self);
	return count;
}

static void restore_pushes(struct target *self, struct pushed_state *above, UINT32 count)
{
	while (count) {
		struct pushed_state *state = &above[--count];
		struct bytes data = {state->data, state->size, state->size};
		send(self, &state->command, state->data ? &data : NULL);
		keep_push(self, &state->command, state->data ? &data : NULL);
	}
}

static void STDMETHODCALLTYPE target_PopLayer(void *iface) { pop(target_of(iface)); }
static void STDMETHODCALLTYPE target_PopAxisAlignedClip(void *iface) { pop(target_of(iface)); }

static void STDMETHODCALLTYPE target_PushAxisAlignedClip(void *iface, const D2D1_RECT_F *rect, D2D1_ANTIALIAS_MODE mode)
{
	struct target *self = target_of(iface);
	struct command command;
	command_start(self, &command, OP_PUSH_CLIP);
	command.antialias = mode == D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	command.rect[0] = rect->left;
	command.rect[1] = rect->top;
	command.rect[2] = rect->right;
	command.rect[3] = rect->bottom;
	send(self, &command, NULL);
	keep_push(self, &command, NULL);
}

static void STDMETHODCALLTYPE target_Clear(void *iface, const D2D1_COLOR_F *color)
{
	struct target *self = target_of(iface);
	struct command command;
	command_start(self, &command, OP_CLEAR);
	if (color) {
		command.color[0] = color->r;
		command.color[1] = color->g;
		command.color[2] = color->b;
		command.color[3] = self->format.alphaMode == D2D1_ALPHA_MODE_IGNORE ? 1 : color->a;
	}
	send(self, &command, NULL);
}

static void STDMETHODCALLTYPE target_SaveDrawingState(void *iface, ID2D1DrawingStateBlock *block)
{
	struct target *self = target_of(iface);
	struct state_block *state = (struct state_block *)block;
	state->description.antialiasMode = self->antialias;
	state->description.textAntialiasMode = self->text_antialias;
	state->description.tag1 = self->tag1;
	state->description.tag2 = self->tag2;
	state->description.transform = self->transform;
	state->description.primitiveBlend = self->blend;
	state->description.unitMode = self->unit;
	state_SetTextRenderingParams(state, self->params);
}

static void STDMETHODCALLTYPE target_RestoreDrawingState(void *iface, ID2D1DrawingStateBlock *block)
{
	struct target *self = target_of(iface);
	struct state_block *state = (struct state_block *)block;
	self->antialias = state->description.antialiasMode;
	self->text_antialias = state->description.textAntialiasMode;
	self->tag1 = state->description.tag1;
	self->tag2 = state->description.tag2;
	self->transform = state->description.transform;
	self->blend = state->description.primitiveBlend;
	self->unit = state->description.unitMode;
	target_SetTextRenderingParams(iface, state->params);
}

/* A WIC target starts from the bitmap's pixels, and takes them again at each BeginDraw, as the program may have written the bitmap itself
 * in between (Paint.NET renders brush masks on the CPU into the bitmap of a target it then draws on); an 8-bit bitmap gives the alpha or
 * the grey of each pixel. */
static void read_wic(struct target *self)
{
	UINT width = 0, height = 0, depth, bytes;
	BYTE *pixels;
	IWICBitmap_GetSize(self->wic, &width, &height);
	if (!self->bitmap || width != self->bitmap->pixels.width || height != self->bitmap->pixels.height)
		return;
	depth = wic_depth(self->wic);
	bytes = depth >= 4 ? depth : 1;
	if (!(pixels = ALLOC((size_t)width * height * max(bytes, 4))))
		return;
	if (SUCCEEDED(IWICBitmap_CopyPixels(self->wic, NULL, width * bytes, width * height * bytes, pixels))) {
		if (depth == 8 || depth == 16) {
			/* Narrowed in place from the first pixel on, each read whole before the bytes that take its place are written. */
			UINT index;
			for (index = 0; index < width * height; ++index) {
				BYTE value[4];
				UINT channel;
				for (channel = 0; channel < 4; ++channel) {
					if (depth == 8)
						value[channel] = half_byte(((const UINT16 *)pixels)[index * 4 + channel]);
					else {
						const float part = ((const float *)pixels)[index * 4 + channel];
						value[channel] = part <= 0 ? 0 : part >= 1 ? 255 : (BYTE)(part * 255 + 0.5f);
					}
				}
				pixels[index * 4] = value[2];
				pixels[index * 4 + 1] = value[1];
				pixels[index * 4 + 2] = value[0];
				pixels[index * 4 + 3] = value[3];
			}
		} else if (depth != 4) {
			UINT index = width * height;
			const BOOL alpha = depth == 1;
			while (index--) {
				const BYTE value = pixels[index];
				pixels[index * 4] = pixels[index * 4 + 1] = pixels[index * 4 + 2] = alpha ? 0 : value;
				pixels[index * 4 + 3] = alpha ? value : 255;
			}
		}
		canvas_pixels(self->bitmap->surface, 0, 0, width, height, pixels, width * 4, 1);
	}
	FREE(pixels);
}

/* The pixels of a bitmap shared from a WIC lock go back to the lock's memory in the bitmap's format. */
static void share_back(struct bitmap *bitmap)
{
	const UINT32 width = bitmap->pixels.width, height = bitmap->pixels.height;
	const DXGI_FORMAT format = bitmap->format.format;
	const UINT bytes = format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16 : format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 :
		format == DXGI_FORMAT_A8_UNORM ? 1 : 4;
	BYTE *pixels;
	UINT32 row, column;
	if (!(pixels = ALLOC_UNSET((size_t)width * height * 4)))
		return;
	bitmap->shared_taken = FALSE;
	flush_queue();
	canvas_pixels(bitmap->surface, 0, 0, width, height, pixels, width * 4, 0);
	for (row = 0; row < height && (size_t)row * bitmap->shared_stride + (size_t)width * bytes <= bitmap->shared_size; ++row) {
		const BYTE *from = pixels + (size_t)row * width * 4;
		BYTE *to = bitmap->shared + (size_t)row * bitmap->shared_stride;
		if (bytes == 4)
			memcpy(to, from, (size_t)width * 4);
		else
			for (column = 0; column < width; ++column) {
				const BYTE *pixel = from + column * 4;
				if (bytes == 16) {
					float *floats = (float *)to + column * 4;
					floats[0] = pixel[2] / 255.0f;
					floats[1] = pixel[1] / 255.0f;
					floats[2] = pixel[0] / 255.0f;
					floats[3] = pixel[3] / 255.0f;
				} else if (bytes == 8) {
					UINT16 *halves = (UINT16 *)to + column * 4;
					halves[0] = byte_half[pixel[2]];
					halves[1] = byte_half[pixel[1]];
					halves[2] = byte_half[pixel[0]];
					halves[3] = byte_half[pixel[3]];
				} else
					to[column] = pixel[3];
			}
	}
	FREE(pixels);
}

/* A batch draws where Direct2D's own drawing leaves the context's device: the texture behind the target bound, the whole of it in view,
 * and the scissor rectangle its rasterizer states clip to over the pixels it may draw in. The batch's fourth method renders it. */
static void render_batch(const struct held_draw *held, ID3D11Texture2D *texture)
{
	ID3D11Device *device = NULL;
	ID3D11DeviceContext *context = NULL;
	ID3D11RenderTargetView *view = NULL;
	D3D11_TEXTURE2D_DESC desc;
	ID3D11Texture2D_GetDesc(texture, &desc);
	ID3D11Texture2D_GetDevice(texture, &device);
	ID3D11Device_GetImmediateContext(device, &context);
	if (SUCCEEDED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)texture, NULL, &view))) {
		const D3D11_VIEWPORT viewport = {0, 0, (FLOAT)desc.Width, (FLOAT)desc.Height, 0, 1};
		ID3D11DeviceContext_OMSetRenderTargets(context, 1, &view, NULL);
		ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
		ID3D11DeviceContext_RSSetScissorRects(context, 1, &held->scissor);
		if (FAILED(((HRESULT (STDMETHODCALLTYPE *)(IUnknown *))(*(void ***)held->batch)[3])(held->batch)))
			unimplemented("composition", "a batch that failed to render");
		ID3D11DeviceContext_OMSetRenderTargets(context, 0, NULL, NULL);
		ID3D11RenderTargetView_Release(view);
	} else
		unimplemented("composition", "a batch over a texture that cannot be drawn into");
	ID3D11DeviceContext_Release(context);
	ID3D11Device_Release(device);
}

/* What a finished frame turns into: the window's pixels, the bound device context's, the Direct3D texture's or the WIC bitmap's. */
/* The drawings kept for a texture are made in it, in their order, over the pixels that have just gone there; then what was drawn
 * after them is laid over, clear where nothing was (see held_draw). */
static void held_draw_each(struct bitmap *bitmap, ID3D11Texture2D *texture)
{
	UINT32 index;
	for (index = 0; index < bitmap->held_count; ++index) {
		const struct held_draw *held = &bitmap->held[index];
		struct shader_image images[SHADER_INPUTS];
		UINT32 input;
		if (held->batch) {
			render_batch(held, texture);
			continue;
		}
		for (input = 0; input < held->count; ++input) {
			images[input] = held->images[input];
			images[input].bytes = held->bytes[input];
		}
		if (FAILED(shader_draw(texture, held->code, held->size, held->constants, held->constant_size, images, held->count,
				held->drawn.left, held->drawn.top, (UINT32)(held->drawn.right - held->drawn.left),
				(UINT32)(held->drawn.bottom - held->drawn.top), held->x, held->y)))
			unimplemented("ID2D1DeviceContext", "an effect drawn into its target's texture");
	}
}

static void held_draw_all(struct bitmap *bitmap, ID3D11Resource *resource)
{
	ID3D11Texture2D *texture = NULL;
	if (!bitmap->held_count)
		return;
	if (SUCCEEDED(ID3D11Resource_QueryInterface(resource, &IID_ID3D11Texture2D, (void **)&texture))) {
		held_draw_each(bitmap, texture);
		if (bitmap->over_drawn) {
			const UINT32 width = bitmap->pixels.width, height = bitmap->pixels.height;
			BYTE *over = ALLOC_UNSET((size_t)width * height * 4);
			if (over) {
				struct shader_image image;
				memset(&image, 0, sizeof(image));
				flush_queue();
				canvas_pixels(bitmap->over, 0, 0, width, height, over, width * 4, 0);
				image.bytes = over;
				image.width = width;
				image.height = height;
				shader_draw(texture, NULL, 0, NULL, 0, &image, 1, 0, 0, width, height, 0, 0);
				FREE(over);
			}
		}
		ID3D11Texture2D_Release(texture);
	}
	held_forget(bitmap);
}

static BOOL texture_drawable(struct bitmap *bitmap);

/* The device of a texture is sent what changed in one set of a bitmap's pixels since it last took them, into the layer it keeps of
 * them, and that part of the layer the drawings since could reach goes into the texture: in place of what it holds, or over it. What
 * they could not reach stays in the texture as the last frame left it, as a program that draws part of a frame expects. False when
 * the texture's device holds no such layer after that. */
static BOOL layer_show(DWORD surface, void **layer, ID3D11Texture2D *texture, BOOL over)
{
	INT32 rect[8];
	flush_queue();
	if (!RavenCanvasChanged(surface, !*layer, rect))
		return *layer != NULL;
	if (rect[6] > rect[4] && rect[7] > rect[5]) {
		const UINT32 width = (UINT32)(rect[6] - rect[4]), height = (UINT32)(rect[7] - rect[5]);
		BYTE *bytes = ALLOC_UNSET((size_t)width * height * 4);
		void *made = NULL;
		if (bytes && RavenCanvasPixels(surface, rect[4], rect[5], width, height, bytes, width * 4, 0))
			made = shader_layer(texture, *layer, (UINT32)rect[4], (UINT32)rect[5], width, height, bytes);
		else
			shader_layer_release(*layer);
		FREE(bytes);
		*layer = made;
	}
	return *layer && SUCCEEDED(shader_layer_draw(texture, *layer, over, (UINT32)rect[0], (UINT32)rect[1], (UINT32)(rect[2] - rect[0]),
		(UINT32)(rect[3] - rect[1])));
}

/* A frame goes to a texture that can be drawn into as its changes: the texture's device keeps both sets of the bitmap's pixels, takes
 * what changed in each, and draws the first, the drawings kept for the texture and then the second over them. A frame that changed a
 * corner of a large surface costs what the corner costs. False when the texture cannot take it so. */
static BOOL present_layers(struct bitmap *bitmap)
{
	ID3D11Texture2D *texture = NULL;
	BOOL shown = FALSE;
	if (!texture_drawable(bitmap) || FAILED(dxgi_texture(bitmap->dxgi, &IID_ID3D11Texture2D, (void **)&texture)))
		return FALSE;
	if (layer_show(bitmap->surface, &bitmap->shown, texture, FALSE)) {
		shown = TRUE;
		held_draw_each(bitmap, texture);
		if (bitmap->held_count && bitmap->over_drawn && !layer_show(bitmap->over, &bitmap->over_shown, texture, TRUE))
			unimplemented("ID2D1DeviceContext", "what is drawn after an effect kept for its target's texture");
		held_forget(bitmap);
	}
	ID3D11Texture2D_Release(texture);
	return shown;
}

/* The frame of a window's or a context's target goes there from the surface it was drawn on; a context that cannot take it so, such as
 * one that records a metafile, is given its pixels. */
static void show_frame(struct target *self, struct bitmap *bitmap, UINT32 width, UINT32 height)
{
	const BOOL window = self->kind == TARGET_HWND;
	HDC dc = window ? GetDC(self->hwnd) : self->dc;
	const int x = window ? 0 : self->dc_rect.left, y = window ? 0 : self->dc_rect.top;
	if (!dc)
		return;
	flush_queue();
	if (!RavenCanvasShow(bitmap->surface, dc, x, y)) {
		BYTE *pixels = ALLOC_UNSET((size_t)width * height * 4);
		BITMAPINFO info;
		memset(&info, 0, sizeof(info));
		info.bmiHeader.biSize = sizeof(info.bmiHeader);
		info.bmiHeader.biWidth = (LONG)width;
		info.bmiHeader.biHeight = -(LONG)height;
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;
		info.bmiHeader.biCompression = BI_RGB;
		if (pixels && canvas_pixels(bitmap->surface, 0, 0, width, height, pixels, width * 4, 0))
			SetDIBitsToDevice(dc, x, y, width, height, 0, 0, 0, height, pixels, &info, DIB_RGB_COLORS);
		FREE(pixels);
	}
	if (window)
		ReleaseDC(self->hwnd, dc);
}

static void present(struct target *self)
{
	struct bitmap *bitmap = self->bitmap;
	BYTE *pixels;
	const UINT32 width = bitmap ? bitmap->pixels.width : 0, height = bitmap ? bitmap->pixels.height : 0;
	/* The window, device context or WIC bitmap takes the frame only while the target draws into its own pixels: a device context given
	 * another target draws there alone. */
	const int kind = bitmap && bitmap == self->own ? self->kind : TARGET_CONTEXT;
	if (bitmap && bitmap->shared && bitmap != self->own) {
		if (self->drawn)
			share_back(bitmap);
		self->drawn = FALSE;
		return;
	}
	if (!bitmap || (kind != TARGET_HWND && kind != TARGET_DC && kind != TARGET_WIC && !bitmap->dxgi))
		return;
	/* A WIC bitmap nothing was drawn on keeps what the program wrote into it. */
	if (kind == TARGET_WIC && !self->drawn)
		return;
	self->drawn = FALSE;
	if (kind == TARGET_HWND || kind == TARGET_DC) {
		show_frame(self, bitmap, width, height);
		return;
	}
	if (kind != TARGET_WIC && present_layers(bitmap))
		return;
	if (!(pixels = ALLOC_UNSET((size_t)width * height * 4)))
		return;
	canvas_pixels(bitmap->surface, 0, 0, width, height, pixels, width * 4, 0);
	if (kind == TARGET_WIC && self->wic) {
		WICRect rect = {0, 0, (INT)width, (INT)height};
		IWICBitmapLock *lock = NULL;
		const UINT depth = wic_depth(self->wic);
		if (SUCCEEDED(IWICBitmap_Lock(self->wic, &rect, WICBitmapLockWrite, &lock))) {
			UINT stride = 0, size = 0, row, column;
			BYTE *data = NULL;
			IWICBitmapLock_GetStride(lock, &stride);
			IWICBitmapLock_GetDataPointer(lock, &size, &data);
			for (row = 0; data && row < height && (size_t)row * stride + width * (depth >= 4 ? depth : 1) <= size; ++row) {
				const BYTE *from = pixels + (size_t)row * width * 4;
				BYTE *to = data + (size_t)row * stride;
				if (depth == 4)
					memcpy(to, from, width * 4);
				else if (depth == 8)
					for (column = 0; column < width; ++column) {
						UINT16 *halves = (UINT16 *)to + column * 4;
						halves[0] = byte_half[from[column * 4 + 2]];
						halves[1] = byte_half[from[column * 4 + 1]];
						halves[2] = byte_half[from[column * 4]];
						halves[3] = byte_half[from[column * 4 + 3]];
					}
				else if (depth == 16)
					for (column = 0; column < width; ++column) {
						float *floats = (float *)to + column * 4;
						floats[0] = from[column * 4 + 2] / 255.0f;
						floats[1] = from[column * 4 + 1] / 255.0f;
						floats[2] = from[column * 4] / 255.0f;
						floats[3] = from[column * 4 + 3] / 255.0f;
					}
				else
					/* An 8-bit target keeps the alpha (A8, the format of DXGI_FORMAT_A8_UNORM targets) or the grey level. */
					for (column = 0; column < width; ++column)
						to[column] = depth == 1 ? from[column * 4 + 3] : from[column * 4];
			}
			IWICBitmapLock_Release(lock);
		} else
			unimplemented("IWICBitmap", "Lock for writing failed, so the frame");
	} else if (bitmap->dxgi) {
		/* The texture behind the surface takes the pixels through its device's immediate context; RGBA textures get their red and blue
		 * swapped on the way. */
		ID3D11Resource *resource = NULL;
		/* Only what Direct2D may have changed goes to the texture, so that what the program wrote there itself stays. */
		const RECT whole = {0, 0, (LONG)width, (LONG)height};
		const RECT changed = bitmap->changed_anywhere ? whole : bitmap->changed;
		const D3D11_BOX box = {(UINT)max(changed.left, 0), (UINT)max(changed.top, 0), 0, (UINT)max(changed.right, 0), (UINT)max(changed.bottom, 0), 1};
		const size_t first = (size_t)box.top * width + box.left;
		bitmap->changed_anywhere = FALSE;
		SetRectEmpty(&bitmap->changed);
		if (box.right > box.left && box.bottom > box.top && SUCCEEDED(dxgi_texture(bitmap->dxgi, &IID_ID3D11Resource, (void **)&resource))) {
			ID3D11Device *device = NULL;
			ID3D11DeviceContext *context = NULL;
			DXGI_SURFACE_DESC desc;
			IDXGISurface_GetDesc(bitmap->dxgi, &desc);
			if (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
				UINT32 index;
				for (index = 0; index < width * height; ++index) {
					const BYTE blue = pixels[index * 4];
					pixels[index * 4] = pixels[index * 4 + 2];
					pixels[index * 4 + 2] = blue;
				}
			}
			ID3D11Resource_GetDevice(resource, &device);
			if (device) {
				ID3D11Device_GetImmediateContext(device, &context);
				if (context && desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
					/* A texture of half floats, the scRGB of a swap chain that shows more than sRGB: each 8-bit value is the linear
					 * one the program drew, as it draws into such a target in linear light. */
					UINT16 *halves = ALLOC_UNSET((size_t)width * height * 8);
					UINT32 index;
					if (halves) {
						for (index = 0; index < width * height; ++index) {
							halves[index * 4] = byte_half[pixels[index * 4 + 2]];
							halves[index * 4 + 1] = byte_half[pixels[index * 4 + 1]];
							halves[index * 4 + 2] = byte_half[pixels[index * 4]];
							halves[index * 4 + 3] = byte_half[pixels[index * 4 + 3]];
						}
						ID3D11DeviceContext_UpdateSubresource(context, resource, 0, &box, halves + first * 4, width * 8, 0);
						FREE(halves);
					}
				} else if (context && desc.Format == DXGI_FORMAT_A8_UNORM) {
					/* An alpha-only texture takes the coverage alone, a byte a pixel; each pixel's byte lands at or before its own. */
					UINT32 index;
					for (index = 0; index < width * height; ++index)
						pixels[index] = pixels[index * 4 + 3];
					ID3D11DeviceContext_UpdateSubresource(context, resource, 0, &box, pixels + first, width, 0);
				} else if (context)
					ID3D11DeviceContext_UpdateSubresource(context, resource, 0, &box, pixels + first * 4, width * 4, 0);
				if (context)
					ID3D11DeviceContext_Release(context);
				ID3D11Device_Release(device);
			}
			held_draw_all(bitmap, resource);
			ID3D11Resource_Release(resource);
		}
	}
	FREE(pixels);
}

/* A render target bound to a device context draws over what the context already shows: its pixels are read in when drawing begins. */
static void read_bound_dc(struct target *self)
{
	const UINT32 width = self->bitmap->pixels.width, height = self->bitmap->pixels.height;
	BITMAPINFO info;
	void *bits = NULL;
	HDC memory;
	HBITMAP section, previous;
	UINT32 index;
	memset(&info, 0, sizeof(info));
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = (LONG)width;
	info.bmiHeader.biHeight = -(LONG)height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	if (!(memory = CreateCompatibleDC(self->dc)))
		return;
	if ((section = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0)) && bits) {
		previous = SelectObject(memory, section);
		BitBlt(memory, 0, 0, (int)width, (int)height, self->dc, self->dc_rect.left, self->dc_rect.top, SRCCOPY);
		/* GDI leaves the fourth byte undefined: the pixels are opaque. */
		for (index = 0; index < width * height; ++index)
			((BYTE *)bits)[index * 4 + 3] = 255;
		canvas_pixels(self->bitmap->surface, 0, 0, width, height, bits, width * 4, 1);
		SelectObject(memory, previous);
	}
	if (section)
		DeleteObject(section);
	DeleteDC(memory);
}

static void STDMETHODCALLTYPE target_BeginDraw(void *iface)
{
	struct target *self = target_of(iface);
	self->drawing = TRUE;
	self->error = S_OK;
	InterlockedIncrement(&frame_number);
	/* What the device context or WIC bitmap already shows is read in only when the target draws into its own pixels. */
	if (self->kind == TARGET_DC && self->dc && self->bitmap && self->bitmap == self->own)
		read_bound_dc(self);
	if (self->kind == TARGET_WIC && self->wic && self->bitmap == self->own)
		read_wic(self);
	self->drawn = FALSE;
	if (!self->pushed)
		push_composition_clip(self);
}

static HRESULT STDMETHODCALLTYPE target_EndDraw(void *iface, D2D1_TAG *tag1, D2D1_TAG *tag2)
{
	struct target *self = target_of(iface);
	HRESULT result;
	flush_queue();
	result = self->drawing ? self->error : D2DERR_WRONG_STATE;
	if (self->pushed > self->base_pushes && SUCCEEDED(result))
		result = D2DERR_POP_CALL_DID_NOT_MATCH_PUSH;
	while (self->pushed > self->base_pushes)
		pop(self);
	self->base_pushes = 0;
	pop(self);
	present(self);
	self->drawing = FALSE;
	if (tag1) *tag1 = self->tag1;
	if (tag2) *tag2 = self->tag2;
	return result;
}

static HRESULT STDMETHODCALLTYPE target_Flush(void *iface, D2D1_TAG *tag1, D2D1_TAG *tag2)
{
	struct target *self = target_of(iface);
	flush_queue();
	/* What was drawn so far reaches the texture or the WIC bitmap behind the target: paint.net flushes and reads its bitmap before it
	   ends the drawing. */
	if (self->bitmap && (self->bitmap->dxgi || self->bitmap->shared || (self->kind == TARGET_WIC && self->bitmap == self->own)))
		present(self);
	if (tag1) *tag1 = self->tag1;
	if (tag2) *tag2 = self->tag2;
	return self->error;
}

static D2D1_PIXEL_FORMAT *STDMETHODCALLTYPE target_GetPixelFormat(void *iface, D2D1_PIXEL_FORMAT *format) { *format = target_of(iface)->format; return format; }
static void STDMETHODCALLTYPE target_SetDpi(void *iface, FLOAT x, FLOAT y)
{
	struct target *self = target_of(iface);
	if (x <= 0 || y <= 0)
		x = y = 96;
	self->dpi_x = x;
	self->dpi_y = y;
}
static void STDMETHODCALLTYPE target_GetDpi(void *iface, FLOAT *x, FLOAT *y)
{
	*x = target_of(iface)->dpi_x;
	*y = target_of(iface)->dpi_y;
}
static D2D1_SIZE_F *STDMETHODCALLTYPE target_GetSize(void *iface, D2D1_SIZE_F *size)
{
	struct target *self = target_of(iface);
	size->width = self->bitmap ? self->bitmap->pixels.width * 96.0f / self->dpi_x : 0;
	size->height = self->bitmap ? self->bitmap->pixels.height * 96.0f / self->dpi_y : 0;
	return size;
}
static D2D1_SIZE_U *STDMETHODCALLTYPE target_GetPixelSize(void *iface, D2D1_SIZE_U *size)
{
	struct target *self = target_of(iface);
	size->width = self->bitmap ? self->bitmap->pixels.width : 0;
	size->height = self->bitmap ? self->bitmap->pixels.height : 0;
	return size;
}
static UINT32 STDMETHODCALLTYPE target_GetMaximumBitmapSize(void *iface) { return 16384; }
static BOOL STDMETHODCALLTYPE target_IsSupported(void *iface, const D2D1_RENDER_TARGET_PROPERTIES *properties) { return TRUE; }

/* ---- resources a target makes ---- */
static HRESULT STDMETHODCALLTYPE target_CreateBitmap(void *iface, D2D1_SIZE_U size, const void *data, UINT32 pitch,
	const D2D1_BITMAP_PROPERTIES *properties, ID2D1Bitmap **out)
{
	struct target *self = target_of(iface);
	D2D1_PIXEL_FORMAT format = properties ? properties->pixelFormat : self->format;
	struct bitmap *bitmap = make_bitmap(self->factory, size, format, properties ? properties->dpiX : 96, properties ? properties->dpiY : 96,
		D2D1_BITMAP_OPTIONS_NONE);
	if (!bitmap)
		return E_OUTOFMEMORY;
	if (data)
		bitmap_CopyFromMemory(bitmap, NULL, data, pitch);
	*out = (ID2D1Bitmap *)bitmap;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmap1(void *iface, D2D1_SIZE_U size, const void *data, UINT32 pitch,
	const D2D1_BITMAP_PROPERTIES1 *properties, ID2D1Bitmap1 **out)
{
	struct target *self = target_of(iface);
	D2D1_PIXEL_FORMAT format = properties ? properties->pixelFormat : self->format;
	struct bitmap *bitmap = make_bitmap(self->factory, size, format, properties ? properties->dpiX : 96, properties ? properties->dpiY : 96,
		properties ? properties->bitmapOptions : D2D1_BITMAP_OPTIONS_NONE);
	if (!bitmap)
		return E_OUTOFMEMORY;
	if (data)
		bitmap_CopyFromMemory(bitmap, NULL, data, pitch);
	*out = (ID2D1Bitmap1 *)bitmap;
	return S_OK;
}

/* A WIC source read as premultiplied BGRA, converted first when it holds another format. */
static HRESULT bitmap_from_wic(struct target *self, IWICBitmapSource *source, const D2D1_PIXEL_FORMAT *wanted, float dpi_x, float dpi_y,
	D2D1_BITMAP_OPTIONS options, struct bitmap **out)
{
	UINT width = 0, height = 0;
	WICPixelFormatGUID format;
	IWICBitmapSource *converted = NULL;
	struct bitmap *bitmap;
	BYTE *pixels;
	HRESULT hr;
	D2D1_SIZE_U size;
	D2D1_PIXEL_FORMAT pixel_format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
	if (!source)
		return E_INVALIDARG;
	if (FAILED(hr = IWICBitmapSource_GetSize(source, &width, &height)) || FAILED(hr = IWICBitmapSource_GetPixelFormat(source, &format)))
		return hr;
	if (!same_guid(&format, &GUID_WICPixelFormat32bppPBGRA)) {
		if (FAILED(hr = WICConvertBitmapSource(&GUID_WICPixelFormat32bppPBGRA, source, &converted)))
			return hr;
		source = converted;
	}
	if (wanted && wanted->alphaMode == D2D1_ALPHA_MODE_IGNORE)
		pixel_format.alphaMode = D2D1_ALPHA_MODE_IGNORE;
	size.width = width;
	size.height = height;
	if (!(bitmap = make_bitmap(self->factory, size, pixel_format, dpi_x, dpi_y, options))) {
		if (converted)
			IWICBitmapSource_Release(converted);
		return E_OUTOFMEMORY;
	}
	if ((pixels = ALLOC((size_t)width * height * 4))) {
		if (SUCCEEDED(hr = IWICBitmapSource_CopyPixels(source, NULL, width * 4, width * height * 4, pixels)))
			bitmap_CopyFromMemory(bitmap, NULL, pixels, width * 4);
		FREE(pixels);
	} else {
		hr = E_OUTOFMEMORY;
	}
	if (converted)
		IWICBitmapSource_Release(converted);
	if (FAILED(hr)) {
		object_Release(bitmap);
		return hr;
	}
	*out = bitmap;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmapFromWicBitmap(void *iface, IWICBitmapSource *source, const D2D1_BITMAP_PROPERTIES *properties,
	ID2D1Bitmap **out)
{
	return bitmap_from_wic(target_of(iface), source, properties ? &properties->pixelFormat : NULL, properties ? properties->dpiX : 96,
		properties ? properties->dpiY : 96, D2D1_BITMAP_OPTIONS_NONE, (struct bitmap **)out);
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmapFromWicBitmap1(void *iface, IWICBitmapSource *source, const D2D1_BITMAP_PROPERTIES1 *properties,
	ID2D1Bitmap1 **out)
{
	return bitmap_from_wic(target_of(iface), source, properties ? &properties->pixelFormat : NULL, properties ? properties->dpiX : 96,
		properties ? properties->dpiY : 96, properties ? properties->bitmapOptions : D2D1_BITMAP_OPTIONS_NONE, (struct bitmap **)out);
}

/* A bitmap over a DXGI surface: the size and format of the surface, and the surface kept to hand the pixels back at the end of a frame. */
static HRESULT bitmap_from_dxgi(struct target *self, IDXGISurface *surface, const D2D1_BITMAP_PROPERTIES1 *properties, struct bitmap **out)
{
	DXGI_SURFACE_DESC desc;
	D2D1_SIZE_U size;
	D2D1_PIXEL_FORMAT format;
	struct bitmap *bitmap;
	HRESULT hr;
	if (!surface)
		return E_INVALIDARG;
	if (FAILED(hr = IDXGISurface_GetDesc(surface, &desc)))
		return hr;
	size.width = desc.Width;
	size.height = desc.Height;
	format.format = desc.Format;
	format.alphaMode = properties && properties->pixelFormat.alphaMode ? properties->pixelFormat.alphaMode : D2D1_ALPHA_MODE_PREMULTIPLIED;
	if (!(bitmap = make_bitmap(self->factory, size, format, properties ? properties->dpiX : 96, properties ? properties->dpiY : 96,
			properties ? properties->bitmapOptions : D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW)))
		return E_OUTOFMEMORY;
	bitmap->dxgi = surface;
	IDXGISurface_AddRef(surface);
	*out = bitmap;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmapFromDxgiSurface(void *iface, IDXGISurface *surface, const D2D1_BITMAP_PROPERTIES1 *properties,
	ID2D1Bitmap1 **out)
{
	return bitmap_from_dxgi(target_of(iface), surface, properties, (struct bitmap **)out);
}

/* The composition interface of a device context. DirectComposition keeps its glyphs and small surfaces in atlases, textures it draws into
   with Direct2D: it makes a bitmap over an atlas, asks this interface for another view of that bitmap's texture with properties of its
   own (an alpha-only target over the atlas, for one), and names the area of the atlas it is about to draw into, and then no area, around
   each drawing. The area only bounds what the drawing touches, which it already does. It also clips what is drawn to a rectangle in
   pixels. It sets the context's target, and takes batches of the compositor's own Direct3D drawing, which run in their place among what
   the context draws. Its other methods have not been seen called: each says so in the trace. The unseen ones are named in octal. */
enum { COMPOSITION_METHODS = 32, COMPOSITION_TARGET_SLOT = 7, COMPOSITION_DRAWING_AREA_SLOT = 9, COMPOSITION_CLIP_SLOT = 10,
	COMPOSITION_VIEW_SLOT = 12, COMPOSITION_BATCH_SLOT = 15 };

static void STDMETHODCALLTYPE context_SetTarget(void *iface, ID2D1Image *image);
static BOOL hold_start(struct target *self);
static LONG float_edge(float value, BOOL up);

/* The compositor gives its target with a second argument it has been seen to leave out. */
static void STDMETHODCALLTYPE composition_Target(void *iface, ID2D1Bitmap1 *bitmap, const void *more)
{
	if (more)
		unimplemented("composition", "a target with its second argument");
	context_SetTarget(iface, (ID2D1Image *)bitmap);
}

/* A batch is an object whose fourth method renders Direct3D drawing the compositor set up, into the texture behind the target. It is held
   with the drawings that wait for the texture, and runs among them when the frame ends: over what was drawn before it, under what is
   drawn after it (see held_draw). */
static void STDMETHODCALLTYPE composition_Batch(void *iface, IUnknown *batch)
{
	struct target *self = target_of(iface);
	struct bitmap *onto = self->bitmap;
	struct held_draw held;
	if (!batch)
		return;
	if (!onto || !onto->dxgi) {
		unimplemented("composition", "a batch for a target without a texture");
		return;
	}
	/* With no room left, the frame so far goes to the texture first. */
	if (onto->held_count == HELD_DRAWS) {
		flush_queue();
		present(self);
	}
	if (!hold_start(self)) {
		unimplemented("composition", "a batch without pixels to draw after it");
		return;
	}
	memset(&held, 0, sizeof(held));
	held.batch = batch;
	/* The pixels of the target within the composition clip in force. */
	held.scissor.right = (LONG)onto->pixels.width;
	held.scissor.bottom = (LONG)onto->pixels.height;
	if (self->composition_clipped) {
		held.scissor.left = max(held.scissor.left, float_edge(self->composition_rect.left, FALSE));
		held.scissor.top = max(held.scissor.top, float_edge(self->composition_rect.top, FALSE));
		held.scissor.right = min(held.scissor.right, float_edge(self->composition_rect.right, TRUE));
		held.scissor.bottom = min(held.scissor.bottom, float_edge(self->composition_rect.bottom, TRUE));
	}
	IUnknown_AddRef(batch);
	onto->held[onto->held_count++] = held;
	onto->changed_anywhere = TRUE;
	self->drawn = TRUE;
}

/* Drawing on `bitmap` stays within `area` until it is given none; what was drawn before keeps the area it was drawn with, as XAML
   takes the area away before it ends drawing its text into the atlas. */
static void STDMETHODCALLTYPE composition_DrawingArea(void *iface, ID2D1Bitmap1 *bitmap, const RECT *area)
{
	struct target *self = target_of(iface);
	struct pushed_state above[ARRAYSIZE(self->pushes)];
	if (self->pushed > ARRAYSIZE(self->pushes)) {
		unimplemented("composition", "a drawing area under more pushes than are kept");
		return;
	}
	const BOOL drawing = self->drawing;
	const UINT32 count = drawing ? lift_pushes(self, above) : 0;
	self->area_bitmap = area ? (struct bitmap *)bitmap : NULL;
	if (area)
		self->area = *area;
	if (drawing)
		push_composition_clip(self);
	restore_pushes(self, above, count);
}

/* A clip in pixels under everything the program pushes, kept from one drawing to the next until it is given none. */
static void STDMETHODCALLTYPE composition_Clip(void *iface, const D2D1_RECT_F *rect, D2D1_ANTIALIAS_MODE mode)
{
	struct target *self = target_of(iface);
	struct pushed_state above[ARRAYSIZE(self->pushes)];
	if (self->pushed > ARRAYSIZE(self->pushes)) {
		unimplemented("composition", "a clip under more pushes than are kept");
		return;
	}
	const BOOL drawing = self->drawing;
	const UINT32 count = drawing ? lift_pushes(self, above) : 0;
	self->composition_clipped = rect != NULL;
	if (rect) {
		self->composition_rect = *rect;
		self->composition_mode = mode;
	}
	if (drawing)
		push_composition_clip(self);
	restore_pushes(self, above, count);
}

static HRESULT STDMETHODCALLTYPE composition_View(void *iface, ID2D1Bitmap1 *source, const D2D1_BITMAP_PROPERTIES1 *properties, ID2D1Bitmap1 **out)
{
	struct bitmap *bitmap = (struct bitmap *)source;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!bitmap || bitmap->base.vtbl != bitmap_table || !bitmap->dxgi)
		return E_INVALIDARG;
	return bitmap_from_dxgi(target_of(iface), bitmap->dxgi, properties, (struct bitmap **)out);
}

#define COMPOSITION_UNSEEN(n) static HRESULT STDMETHODCALLTYPE composition_unseen##n(void *iface) \
	{ RavenTrace("d2d1: composition method " #n " is not implemented"); return E_NOTIMPL; }
#define COMPOSITION_UNSEEN8(t) COMPOSITION_UNSEEN(t##0) COMPOSITION_UNSEEN(t##1) COMPOSITION_UNSEEN(t##2) COMPOSITION_UNSEEN(t##3) \
	COMPOSITION_UNSEEN(t##4) COMPOSITION_UNSEEN(t##5) COMPOSITION_UNSEEN(t##6) COMPOSITION_UNSEEN(t##7)
COMPOSITION_UNSEEN8() COMPOSITION_UNSEEN8(1) COMPOSITION_UNSEEN8(2) COMPOSITION_UNSEEN8(3)
#define COMPOSITION_ENTRIES8(t) (void *)composition_unseen##t##0, (void *)composition_unseen##t##1, (void *)composition_unseen##t##2, \
	(void *)composition_unseen##t##3, (void *)composition_unseen##t##4, (void *)composition_unseen##t##5, (void *)composition_unseen##t##6, \
	(void *)composition_unseen##t##7
static void *const composition_unseen[COMPOSITION_METHODS] = {COMPOSITION_ENTRIES8(), COMPOSITION_ENTRIES8(1), COMPOSITION_ENTRIES8(2),
	COMPOSITION_ENTRIES8(3)};

static HRESULT STDMETHODCALLTYPE target_CreateSharedBitmap(void *iface, REFIID riid, void *data, const D2D1_BITMAP_PROPERTIES *properties, ID2D1Bitmap **out)
{
	struct target *self = target_of(iface);
	if (same_guid(riid, &IID_ID2D1Bitmap) || same_guid(riid, &IID_ID2D1Bitmap1)) {
		object_AddRef(data);
		*out = data;
		return S_OK;
	}
	if (same_guid(riid, &IID_IDXGISurface) || same_guid(riid, &IID_IDXGISurface1) || same_guid(riid, &IID_IDXGISurface2))
		return bitmap_from_dxgi(self, data, NULL, (struct bitmap **)out);
	if (same_guid(riid, &IID_IWICBitmapLock)) {
		/* The bitmap shares the lock's pixels, as Direct2D's software targets do: they are taken in here, and what is drawn into the
		   bitmap while it is a target goes back to them. paint.net renders each tile of an adjustment into its own memory this way. */
		UINT width = 0, height = 0, stride = 0, size = 0;
		BYTE *pixels = NULL;
		D2D1_SIZE_U bitmap_size;
		D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
		struct bitmap *bitmap;
		IWICBitmapLock_GetSize((IWICBitmapLock *)data, &width, &height);
		IWICBitmapLock_GetStride((IWICBitmapLock *)data, &stride);
		IWICBitmapLock_GetDataPointer((IWICBitmapLock *)data, &size, &pixels);
		bitmap_size.width = width;
		bitmap_size.height = height;
		if (properties)
			format = properties->pixelFormat;
		if (!properties || format.format == DXGI_FORMAT_UNKNOWN) {
			/* Without a format of its own the bitmap takes the lock's: paint.net shares its thumbnails as premultiplied half floats. */
			WICPixelFormatGUID locked;
			format.format = DXGI_FORMAT_B8G8R8A8_UNORM;
			if (SUCCEEDED(IWICBitmapLock_GetPixelFormat((IWICBitmapLock *)data, &locked))) {
				if (same_guid(&locked, &GUID_WICPixelFormat64bppPRGBAHalf))
					format.format = DXGI_FORMAT_R16G16B16A16_FLOAT;
				else if (same_guid(&locked, &GUID_WICPixelFormat128bppPRGBAFloat))
					format.format = DXGI_FORMAT_R32G32B32A32_FLOAT;
			}
		}
		if (!(bitmap = make_bitmap(self->factory, bitmap_size, format, properties ? properties->dpiX : 96, properties ? properties->dpiY : 96, 0)))
			return E_OUTOFMEMORY;
		if (pixels) {
			bitmap_CopyFromMemory(bitmap, NULL, pixels, stride);
			bitmap->lock = (IWICBitmapLock *)data;
			IWICBitmapLock_AddRef(bitmap->lock);
			bitmap->shared = pixels;
			bitmap->shared_stride = stride;
			bitmap->shared_size = size;
		}
		*out = (ID2D1Bitmap *)bitmap;
		return S_OK;
	}
	return E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmapBrush(void *iface, ID2D1Bitmap *bitmap, const D2D1_BITMAP_BRUSH_PROPERTIES *bitmap_properties,
	const D2D1_BRUSH_PROPERTIES *properties, ID2D1BitmapBrush **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_BITMAP, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush_SetBitmap(brush, bitmap);
	if (bitmap_properties) {
		brush->extend_x = bitmap_properties->extendModeX;
		brush->extend_y = bitmap_properties->extendModeY;
		brush->interpolation = bitmap_properties->interpolationMode;
	}
	*out = (ID2D1BitmapBrush *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateBitmapBrush1(void *iface, ID2D1Bitmap *bitmap, const D2D1_BITMAP_BRUSH_PROPERTIES1 *bitmap_properties,
	const D2D1_BRUSH_PROPERTIES *properties, ID2D1BitmapBrush1 **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_BITMAP, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush_SetBitmap(brush, bitmap);
	if (bitmap_properties) {
		brush->extend_x = bitmap_properties->extendModeX;
		brush->extend_y = bitmap_properties->extendModeY;
		brush->interpolation = bitmap_properties->interpolationMode;
	}
	*out = (ID2D1BitmapBrush1 *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateImageBrush(void *iface, ID2D1Image *image, const D2D1_IMAGE_BRUSH_PROPERTIES *image_properties,
	const D2D1_BRUSH_PROPERTIES *properties, ID2D1ImageBrush **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_IMAGE, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush_SetImage(brush, image);
	if (image_properties) {
		brush->extend_x = image_properties->extendModeX;
		brush->extend_y = image_properties->extendModeY;
		brush->interpolation = image_properties->interpolationMode;
		brush_SetSourceRectangle(brush, &image_properties->sourceRectangle);
	}
	*out = (ID2D1ImageBrush *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateSolidColorBrush(void *iface, const D2D1_COLOR_F *color, const D2D1_BRUSH_PROPERTIES *properties,
	ID2D1SolidColorBrush **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_SOLID, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush->color = *color;
	*out = (ID2D1SolidColorBrush *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateGradientStopCollection(void *iface, const D2D1_GRADIENT_STOP *stops, UINT32 count, D2D1_GAMMA gamma,
	D2D1_EXTEND_MODE extend, ID2D1GradientStopCollection **out)
{
	return make_stops(target_of(iface)->factory, stops, count, gamma, extend, (void **)out);
}

static HRESULT STDMETHODCALLTYPE target_CreateGradientStopCollection1(void *iface, const D2D1_GRADIENT_STOP *stops, UINT32 count,
	D2D1_COLOR_SPACE pre, D2D1_COLOR_SPACE post, D2D1_BUFFER_PRECISION precision, D2D1_EXTEND_MODE extend, D2D1_COLOR_INTERPOLATION_MODE mode,
	ID2D1GradientStopCollection1 **out)
{
	return make_stops(target_of(iface)->factory, stops, count, D2D1_GAMMA_2_2, extend, (void **)out);
}

static HRESULT STDMETHODCALLTYPE target_CreateLinearGradientBrush(void *iface, const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES *gradient,
	const D2D1_BRUSH_PROPERTIES *properties, ID2D1GradientStopCollection *stops, ID2D1LinearGradientBrush **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_LINEAR, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush->start = gradient->startPoint;
	brush->end = gradient->endPoint;
	brush->stops = (struct stops *)stops;
	if (stops)
		object_AddRef(stops);
	*out = (ID2D1LinearGradientBrush *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateRadialGradientBrush(void *iface, const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES *gradient,
	const D2D1_BRUSH_PROPERTIES *properties, ID2D1GradientStopCollection *stops, ID2D1RadialGradientBrush **out)
{
	struct brush *brush = make_brush(target_of(iface)->factory, KIND_RADIAL, properties);
	if (!brush)
		return E_OUTOFMEMORY;
	brush->center = gradient->center;
	brush->offset = gradient->gradientOriginOffset;
	brush->radius_x = gradient->radiusX;
	brush->radius_y = gradient->radiusY;
	brush->stops = (struct stops *)stops;
	if (stops)
		object_AddRef(stops);
	*out = (ID2D1RadialGradientBrush *)brush;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE target_CreateLayer(void *iface, const D2D1_SIZE_F *size, ID2D1Layer **out)
{
	struct layer *layer = ALLOC(sizeof(*layer));
	if (!layer)
		return E_OUTOFMEMORY;
	object_init(&layer->base, layer_table, NULL, layer_iids, 2, target_of(iface)->factory);
	if (size)
		layer->size = *size;
	*out = (ID2D1Layer *)layer;
	return S_OK;
}

/* A standard space takes no profile and a custom one needs its profile, which the context keeps a copy of. Such a context counts as one
   made from a profile; the standard spaces have DXGI names of their own. */
static HRESULT STDMETHODCALLTYPE context_CreateColorContext(void *iface, D2D1_COLOR_SPACE space, const BYTE *profile, UINT32 size,
	ID2D1ColorContext **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (space == D2D1_COLOR_SPACE_CUSTOM ? !profile || !size : (space != D2D1_COLOR_SPACE_SRGB && space != D2D1_COLOR_SPACE_SCRGB) || profile || size)
		return E_INVALIDARG;
	return make_color_context(target_of(iface)->factory, space, profile, size, D2D1_COLOR_CONTEXT_TYPE_ICC,
		space == D2D1_COLOR_SPACE_SRGB ? DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 : space == D2D1_COLOR_SPACE_SCRGB ?
		DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_CUSTOM, out);
}

/* A WIC color context: one with a profile becomes a custom space with those bytes; one that names the sRGB of EXIF data is that space,
   and one that names Adobe RGB a custom space with the profile of that space, as Direct2D supplies one of its own. */
static HRESULT STDMETHODCALLTYPE context_CreateColorContextFromWicColorContext(void *iface, IWICColorContext *wic, ID2D1ColorContext **out)
{
	WICColorContextType type;
	UINT exif = 0, size = 0;
	BYTE *profile;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!wic)
		return E_INVALIDARG;
	if (FAILED(result = IWICColorContext_GetType(wic, &type)))
		return result;
	if (type == WICColorContextExifColorSpace) {
		if (FAILED(result = IWICColorContext_GetExifColorSpace(wic, &exif)))
			return result;
		if (exif == 2) {
			BYTE adobe[RGB_PROFILE_ROOM];
			const UINT32 made = rgb_profile(adobe, adobe_colors, CURVE_GAMMA, "Adobe RGB (1998)");
			return make_color_context(target_of(iface)->factory, D2D1_COLOR_SPACE_CUSTOM, adobe, made, D2D1_COLOR_CONTEXT_TYPE_ICC,
				DXGI_COLOR_SPACE_CUSTOM, out);
		}
		if (exif != 1)
			return E_INVALIDARG;
		return make_color_context(target_of(iface)->factory, D2D1_COLOR_SPACE_SRGB, NULL, 0, D2D1_COLOR_CONTEXT_TYPE_ICC,
			DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, out);
	}
	if (FAILED(result = IWICColorContext_GetProfileBytes(wic, 0, NULL, &size)))
		return result;
	if (!size)
		return E_INVALIDARG;
	if (!(profile = ALLOC(size)))
		return E_OUTOFMEMORY;
	if (SUCCEEDED(result = IWICColorContext_GetProfileBytes(wic, size, profile, &size)))
		result = make_color_context(target_of(iface)->factory, D2D1_COLOR_SPACE_CUSTOM, profile, size, D2D1_COLOR_CONTEXT_TYPE_ICC,
			DXGI_COLOR_SPACE_CUSTOM, out);
	FREE(profile);
	return result;
}

/* A DXGI color space: the two that sRGB and scRGB are keep those names, any other is a custom space. */
static HRESULT STDMETHODCALLTYPE context_CreateColorContextFromDxgiColorSpace(void *iface, DXGI_COLOR_SPACE_TYPE dxgi, ID2D1ColorContext1 **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (dxgi == DXGI_COLOR_SPACE_CUSTOM)
		return E_INVALIDARG;
	return make_color_context(target_of(iface)->factory, dxgi == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? D2D1_COLOR_SPACE_SRGB :
		dxgi == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 ? D2D1_COLOR_SPACE_SCRGB : D2D1_COLOR_SPACE_CUSTOM, NULL, 0,
		D2D1_COLOR_CONTEXT_TYPE_DXGI, dxgi, (ID2D1ColorContext **)out);
}

/* A simple profile, its primaries, white point and gamma, which the context gives back as it was given. */
static HRESULT STDMETHODCALLTYPE context_CreateColorContextFromSimpleColorProfile(void *iface, const D2D1_SIMPLE_COLOR_PROFILE *simple,
	ID2D1ColorContext1 **out)
{
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!simple)
		return E_INVALIDARG;
	if (SUCCEEDED(result = make_color_context(target_of(iface)->factory, D2D1_COLOR_SPACE_CUSTOM, NULL, 0, D2D1_COLOR_CONTEXT_TYPE_SIMPLE,
		DXGI_COLOR_SPACE_CUSTOM, (ID2D1ColorContext **)out)))
		((struct color_context *)*out)->simple = *simple;
	return result;
}

static HRESULT STDMETHODCALLTYPE target_CreateMesh(void *iface, ID2D1Mesh **out)
{
	struct mesh *mesh = ALLOC(sizeof(*mesh));
	if (!mesh)
		return E_OUTOFMEMORY;
	object_init(&mesh->base, mesh_table, mesh_destroy, mesh_iids, 2, target_of(iface)->factory);
	/* Triangles that share an edge, whichever way each turns, fill their union. */
	mesh->path.fill = D2D1_FILL_MODE_WINDING;
	*out = (ID2D1Mesh *)mesh;
	return S_OK;
}

static void STDMETHODCALLTYPE target_FillMesh(void *iface, ID2D1Mesh *mesh, ID2D1Brush *brush)
{
	if (mesh)
		draw_path(target_of(iface), &((struct mesh *)mesh)->path, brush, FALSE, 0, NULL);
}

static struct target *make_target(IUnknown *factory, int kind, const D2D1_RENDER_TARGET_PROPERTIES *properties);

static HRESULT STDMETHODCALLTYPE target_CreateCompatibleRenderTarget(void *iface, const D2D1_SIZE_F *size, const D2D1_SIZE_U *pixel_size,
	const D2D1_PIXEL_FORMAT *format, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS options, ID2D1BitmapRenderTarget **out)
{
	struct target *self = target_of(iface), *compatible;
	D2D1_RENDER_TARGET_PROPERTIES properties;
	D2D1_SIZE_U pixels;
	memset(&properties, 0, sizeof(properties));
	properties.pixelFormat = format ? *format : self->format;
	if (properties.pixelFormat.format == DXGI_FORMAT_UNKNOWN)
		properties.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
	if (properties.pixelFormat.alphaMode == D2D1_ALPHA_MODE_UNKNOWN)
		properties.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
	properties.dpiX = self->dpi_x;
	properties.dpiY = self->dpi_y;
	if (pixel_size)
		pixels = *pixel_size;
	else if (size) {
		pixels.width = (UINT32)(size->width * self->dpi_x / 96 + 0.5f);
		pixels.height = (UINT32)(size->height * self->dpi_y / 96 + 0.5f);
		if (size->width > 0 && pixel_size == NULL) {
			properties.dpiX = self->dpi_x;
			properties.dpiY = self->dpi_y;
		}
	} else {
		pixels = self->bitmap ? self->bitmap->pixels : (D2D1_SIZE_U){1, 1};
	}
	if (size && pixel_size && size->width > 0 && size->height > 0) {
		properties.dpiX = pixel_size->width * 96.0f / size->width;
		properties.dpiY = pixel_size->height * 96.0f / size->height;
	}
	if (!(compatible = make_target(self->factory, TARGET_BITMAP, &properties)))
		return E_OUTOFMEMORY;
	/* What the compatible target draws into is a target bitmap, which a device context can take as its target again. */
	if (!(compatible->bitmap = make_bitmap(self->factory, pixels, properties.pixelFormat, properties.dpiX, properties.dpiY,
			D2D1_BITMAP_OPTIONS_TARGET))) {
		target_Release(compatible);
		return E_OUTOFMEMORY;
	}
	*out = (ID2D1BitmapRenderTarget *)compatible;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE bitmaprt_GetBitmap(void *iface, ID2D1Bitmap **bitmap)
{
	struct target *self = target_of(iface);
	*bitmap = (ID2D1Bitmap *)self->bitmap;
	if (self->bitmap)
		object_AddRef(self->bitmap);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE bitmap_CopyFromRenderTarget(void *iface, const D2D1_POINT_2U *point, ID2D1RenderTarget *source, const D2D1_RECT_U *rect)
{
	struct bitmap *self = iface;
	struct target *from = target_of(source);
	if (!from || !from->bitmap)
		return E_INVALIDARG;
	self->changed_anywhere = TRUE;
	copy_surface(self->surface, from->bitmap->surface, point, rect, from->bitmap->pixels);
	if (self->shared)
		share_back(self);
	return S_OK;
}

/* ---- text: a layout drawn through a renderer that turns each glyph run into a coverage mask ---- */
static IDWriteFactory *text_factory;

static IDWriteFactory *writer(void)
{
	if (!text_factory)
		DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, &IID_IDWriteFactory, (IUnknown **)&text_factory);
	return text_factory;
}

/* The coverage of a glyph run through a transform, as a mask in pixels painted with the brush the command has, whose own transform is still
 * the one before `m`. */
static BOOL glyph_mask(const DWRITE_GLYPH_RUN *run, D2D1_POINT_2F baseline, const D2D1_MATRIX_3X2_F *m, BOOL aliased, DWRITE_MEASURING_MODE measuring,
	struct command *command, struct bytes *data)
{
	IDWriteGlyphRunAnalysis *analysis = NULL;
	DWRITE_MATRIX transform = {m->_11, m->_12, m->_21, m->_22, m->_31, m->_32};
	const DWRITE_TEXTURE_TYPE texture = aliased ? DWRITE_TEXTURE_ALIASED_1x1 : DWRITE_TEXTURE_CLEARTYPE_3x1;
	BOOL made = FALSE;
	RECT bounds;
	if (!writer() || FAILED(IDWriteFactory_CreateGlyphRunAnalysis(writer(), run, 1.0f, &transform,
			aliased ? DWRITE_RENDERING_MODE_ALIASED : DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, measuring, baseline.x, baseline.y, &analysis)))
		return FALSE;
	if (SUCCEEDED(IDWriteGlyphRunAnalysis_GetAlphaTextureBounds(analysis, texture, &bounds)) && bounds.right > bounds.left && bounds.bottom > bounds.top) {
		const UINT32 width = (UINT32)(bounds.right - bounds.left), height = (UINT32)(bounds.bottom - bounds.top);
		const UINT32 per_pixel = aliased ? 1 : 3, size = width * height * per_pixel;
		BYTE *coverage = ALLOC(size);
		if (coverage && SUCCEEDED(IDWriteGlyphRunAnalysis_CreateAlphaTexture(analysis, texture, &bounds, coverage, size))) {
			UINT32 index;
			/* Three subpixel coverages become one grey level; the mask is in device pixels, so the record carries no transform. */
			if (!aliased)
				for (index = 0; index < width * height; ++index)
					coverage[index] = (BYTE)((coverage[index * 3] + coverage[index * 3 + 1] + coverage[index * 3 + 2]) / 3);
			put_matrix(command->transform, &identity);
			if (command->brush != BRUSH_SOLID) {
				/* The brush keeps its place in the program's coordinates. */
				D2D1_MATRIX_3X2_F brush_space = matrix_of(command->brush_transform);
				brush_space = multiply(&brush_space, m);
				put_matrix(command->brush_transform, &brush_space);
			}
			command->rect[0] = (float)bounds.left;
			command->rect[1] = (float)bounds.top;
			command->mask_width = width;
			command->mask_height = height;
			made = bytes_add(data, coverage, width * height);
		}
		FREE(coverage);
	}
	IDWriteGlyphRunAnalysis_Release(analysis);
	return made;
}

static void *copy_of(const void *from, size_t size)
{
	void *copy = from ? ALLOC_UNSET(size) : NULL;
	if (copy)
		memcpy(copy, from, size);
	return copy;
}

static DWRITE_GLYPH_RUN *run_copy(const DWRITE_GLYPH_RUN *run)
{
	DWRITE_GLYPH_RUN *copy = copy_of(run, sizeof(*run));
	if (!copy)
		return NULL;
	if (copy->fontFace)
		IDWriteFontFace_AddRef(copy->fontFace);
	copy->glyphIndices = copy_of(run->glyphIndices, run->glyphCount * sizeof(*run->glyphIndices));
	copy->glyphAdvances = copy_of(run->glyphAdvances, run->glyphCount * sizeof(*run->glyphAdvances));
	copy->glyphOffsets = copy_of(run->glyphOffsets, run->glyphCount * sizeof(*run->glyphOffsets));
	if (!copy->glyphIndices || !copy->glyphAdvances != !run->glyphAdvances || !copy->glyphOffsets != !run->glyphOffsets) {
		run_free(copy);
		return NULL;
	}
	return copy;
}

static void draw_glyph_run(struct target *self, D2D1_POINT_2F baseline, const DWRITE_GLYPH_RUN *run, ID2D1Brush *brush, DWRITE_MEASURING_MODE measuring)
{
	const D2D1_MATRIX_3X2_F m = world(self);
	const BOOL aliased = self->text_antialias == D2D1_TEXT_ANTIALIAS_MODE_ALIASED;
	struct command command, painted;
	struct bytes data = {0};
	size_t brush_size;
	if (!run || !run->glyphCount || !run->glyphIndices)
		return;
	command_start(self, &command, OP_FILL_MASK);
	if (put_brush(&command, &data, (struct brush *)brush)) {
		painted = command;
		brush_size = data.size;
		if (glyph_mask(run, baseline, &m, aliased, measuring, &command, &data)) {
			struct record *record = self->list ? record_command(self, &command, &data) : NULL;
			/* A list keeps the glyphs in place of the pixels they give here. */
			if (record && (record->run = run_copy(run))) {
				painted.mask_width = painted.mask_height = 0;
				record->command = painted;
				record->size = brush_size;
				record->baseline = baseline;
				record->measuring = measuring;
				record->aliased = aliased;
			}
			send_unrecorded(self, &command, &data);
		}
	}
	FREE(data.data);
}

static void STDMETHODCALLTYPE target_DrawGlyphRun(void *iface, D2D1_POINT_2F baseline, const DWRITE_GLYPH_RUN *run, ID2D1Brush *brush,
	DWRITE_MEASURING_MODE measuring)
{
	draw_glyph_run(target_of(iface), baseline, run, brush, measuring);
}

static void STDMETHODCALLTYPE target_DrawGlyphRun1(void *iface, D2D1_POINT_2F baseline, const DWRITE_GLYPH_RUN *run,
	const DWRITE_GLYPH_RUN_DESCRIPTION *description, ID2D1Brush *brush, DWRITE_MEASURING_MODE measuring)
{
	draw_glyph_run(target_of(iface), baseline, run, brush, measuring);
}

/* The renderer a text layout draws through: glyph runs, underlines and strikethroughs, with the default brush unless the layout gives
 * a drawing effect that is a brush. */
struct renderer {
	IDWriteTextRenderer iface;
	struct target *target;
	ID2D1Brush *brush;
};

static ID2D1Brush *effect_brush(struct renderer *renderer, IUnknown *effect)
{
	ID2D1Brush *brush = NULL;
	if (effect && SUCCEEDED(IUnknown_QueryInterface(effect, &IID_ID2D1Brush, (void **)&brush))) {
		object_Release(brush);
		return brush;
	}
	return renderer->brush;
}

static HRESULT STDMETHODCALLTYPE renderer_QueryInterface(IDWriteTextRenderer *iface, REFIID riid, void **out)
{
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_IDWritePixelSnapping) || same_guid(riid, &IID_IDWriteTextRenderer)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return no_interface(riid);
}
static ULONG STDMETHODCALLTYPE renderer_AddRef(IDWriteTextRenderer *iface) { return 2; }
static ULONG STDMETHODCALLTYPE renderer_Release(IDWriteTextRenderer *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE renderer_IsPixelSnappingDisabled(IDWriteTextRenderer *iface, void *context, BOOL *disabled)
{
	*disabled = FALSE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_GetCurrentTransform(IDWriteTextRenderer *iface, void *context, DWRITE_MATRIX *out)
{
	D2D1_MATRIX_3X2_F m = world(((struct renderer *)iface)->target);
	DWRITE_MATRIX transform = {m._11, m._12, m._21, m._22, m._31, m._32};
	*out = transform;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_GetPixelsPerDip(IDWriteTextRenderer *iface, void *context, FLOAT *ppd)
{
	*ppd = ((struct renderer *)iface)->target->dpi_x / 96;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_DrawGlyphRun(IDWriteTextRenderer *iface, void *context, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode,
	const DWRITE_GLYPH_RUN *run, const DWRITE_GLYPH_RUN_DESCRIPTION *description, IUnknown *effect)
{
	struct renderer *renderer = (struct renderer *)iface;
	D2D1_POINT_2F baseline = {x, y};
	draw_glyph_run(renderer->target, baseline, run, effect_brush(renderer, effect), mode);
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_DrawLine(struct renderer *renderer, FLOAT x, FLOAT y, FLOAT width, FLOAT offset, FLOAT thickness,
	IUnknown *effect)
{
	D2D1_RECT_F rect = {x, y + offset, x + width, y + offset + (thickness > 0 ? thickness : 1)};
	target_FillRectangle(renderer->target, &rect, effect_brush(renderer, effect));
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE renderer_DrawUnderline(IDWriteTextRenderer *iface, void *context, FLOAT x, FLOAT y, const DWRITE_UNDERLINE *line,
	IUnknown *effect)
{
	return renderer_DrawLine((struct renderer *)iface, x, y, line->width, line->offset, line->thickness, effect);
}
static HRESULT STDMETHODCALLTYPE renderer_DrawStrikethrough(IDWriteTextRenderer *iface, void *context, FLOAT x, FLOAT y,
	const DWRITE_STRIKETHROUGH *line, IUnknown *effect)
{
	return renderer_DrawLine((struct renderer *)iface, x, y, line->width, line->offset, line->thickness, effect);
}
static HRESULT STDMETHODCALLTYPE renderer_DrawInlineObject(IDWriteTextRenderer *iface, void *context, FLOAT x, FLOAT y, IDWriteInlineObject *object,
	BOOL sideways, BOOL rtl, IUnknown *effect)
{
	return object ? IDWriteInlineObject_Draw(object, context, iface, x, y, sideways, rtl, effect) : S_OK;
}

static IDWriteTextRendererVtbl renderer_vtbl = {
	renderer_QueryInterface, renderer_AddRef, renderer_Release, renderer_IsPixelSnappingDisabled, renderer_GetCurrentTransform,
	renderer_GetPixelsPerDip, renderer_DrawGlyphRun, renderer_DrawUnderline, renderer_DrawStrikethrough, renderer_DrawInlineObject};

static void draw_layout(struct target *self, D2D1_POINT_2F origin, IDWriteTextLayout *layout, ID2D1Brush *brush)
{
	struct renderer renderer;
	renderer.iface.lpVtbl = &renderer_vtbl;
	renderer.target = self;
	renderer.brush = brush;
	IDWriteTextLayout_Draw(layout, NULL, &renderer.iface, origin.x, origin.y);
}

static void STDMETHODCALLTYPE target_DrawTextLayout(void *iface, D2D1_POINT_2F origin, IDWriteTextLayout *layout, ID2D1Brush *brush,
	D2D1_DRAW_TEXT_OPTIONS options)
{
	if (layout)
		draw_layout(target_of(iface), origin, layout, brush);
}

static void STDMETHODCALLTYPE target_DrawText(void *iface, const WCHAR *text, UINT32 length, IDWriteTextFormat *format, const D2D1_RECT_F *rect,
	ID2D1Brush *brush, D2D1_DRAW_TEXT_OPTIONS options, DWRITE_MEASURING_MODE measuring)
{
	struct target *self = target_of(iface);
	IDWriteTextLayout *layout = NULL;
	D2D1_POINT_2F origin;
	if (!format || !rect || !writer())
		return;
	if (FAILED(IDWriteFactory_CreateTextLayout(writer(), text, length, format, rect->right - rect->left, rect->bottom - rect->top, &layout)))
		return;
	if (options & D2D1_DRAW_TEXT_OPTIONS_CLIP)
		target_PushAxisAlignedClip(iface, rect, self->antialias);
	origin.x = rect->left;
	origin.y = rect->top;
	draw_layout(self, origin, layout, brush);
	if (options & D2D1_DRAW_TEXT_OPTIONS_CLIP)
		target_PopAxisAlignedClip(iface);
	IDWriteTextLayout_Release(layout);
}

/* ---- GDI interop: a DIB section over the target's pixels while the program draws with GDI ---- */
static HRESULT STDMETHODCALLTYPE gdi_GetDC(void *iface, D2D1_DC_INITIALIZE_MODE mode, HDC *out)
{
	struct target *self = target_of(iface);
	BITMAPINFO info;
	const UINT32 width = self->bitmap ? self->bitmap->pixels.width : 0, height = self->bitmap ? self->bitmap->pixels.height : 0;
	if (!self->bitmap || self->gdi_dc)
		return D2DERR_WRONG_STATE;
	memset(&info, 0, sizeof(info));
	info.bmiHeader.biSize = sizeof(info.bmiHeader);
	info.bmiHeader.biWidth = (LONG)width;
	info.bmiHeader.biHeight = -(LONG)height;
	info.bmiHeader.biPlanes = 1;
	info.bmiHeader.biBitCount = 32;
	info.bmiHeader.biCompression = BI_RGB;
	self->gdi_dc = CreateCompatibleDC(NULL);
	self->gdi_bitmap = CreateDIBSection(self->gdi_dc, &info, DIB_RGB_COLORS, &self->gdi_bits, NULL, 0);
	if (!self->gdi_bitmap || !self->gdi_bits) {
		DeleteDC(self->gdi_dc);
		self->gdi_dc = NULL;
		return E_FAIL;
	}
	self->gdi_previous = SelectObject(self->gdi_dc, self->gdi_bitmap);
	if (mode == D2D1_DC_INITIALIZE_MODE_COPY)
		canvas_pixels(self->bitmap->surface, 0, 0, width, height, self->gdi_bits, width * 4, 0);
	*out = self->gdi_dc;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE gdi_ReleaseDC(void *iface, const RECT *update)
{
	struct target *self = target_of(iface);
	const UINT32 width = self->bitmap ? self->bitmap->pixels.width : 0, height = self->bitmap ? self->bitmap->pixels.height : 0;
	if (!self->gdi_dc)
		return D2DERR_WRONG_STATE;
	self->bitmap->changed_anywhere = TRUE;
	canvas_pixels(self->bitmap->surface, 0, 0, width, height, self->gdi_bits, width * 4, 1);
	SelectObject(self->gdi_dc, self->gdi_previous);
	DeleteObject(self->gdi_bitmap);
	DeleteDC(self->gdi_dc);
	self->gdi_dc = NULL;
	self->gdi_bitmap = NULL;
	self->gdi_bits = NULL;
	return S_OK;
}

/* ---- what one kind of target adds ---- */
static D2D1_WINDOW_STATE STDMETHODCALLTYPE hwnd_CheckWindowState(void *iface)
{
	return IsWindow(target_of(iface)->hwnd) && IsIconic(target_of(iface)->hwnd) ? D2D1_WINDOW_STATE_OCCLUDED : D2D1_WINDOW_STATE_NONE;
}

static HRESULT replace_surface(struct target *self, D2D1_SIZE_U size)
{
	struct bitmap *bitmap = make_bitmap(self->factory, size, self->format, self->dpi_x, self->dpi_y, D2D1_BITMAP_OPTIONS_TARGET);
	if (!bitmap)
		return E_OUTOFMEMORY;
	if (self->bitmap)
		object_Release(self->bitmap);
	self->bitmap = self->own = bitmap;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE hwnd_Resize(void *iface, const D2D1_SIZE_U *size)
{
	return replace_surface(target_of(iface), *size);
}

static HWND STDMETHODCALLTYPE hwnd_GetHwnd(void *iface) { return target_of(iface)->hwnd; }

static HRESULT STDMETHODCALLTYPE dcrt_BindDC(void *iface, HDC dc, const RECT *rect)
{
	struct target *self = target_of(iface);
	D2D1_SIZE_U size;
	if (!dc || !rect)
		return E_INVALIDARG;
	self->dc = dc;
	self->dc_rect = *rect;
	size.width = rect->right > rect->left ? (UINT32)(rect->right - rect->left) : 1;
	size.height = rect->bottom > rect->top ? (UINT32)(rect->bottom - rect->top) : 1;
	if (self->bitmap && self->bitmap->pixels.width == size.width && self->bitmap->pixels.height == size.height)
		return S_OK;
	return replace_surface(self, size);
}

/* ---- what a device context adds ---- */
static HRESULT make_device(IUnknown *factory, IUnknown *dxgi, ID2D1Device **out);

/* A render target made for a window, a device context or a bitmap has a device of its own, made when it is first asked for. */
static void STDMETHODCALLTYPE context_GetDevice(void *iface, ID2D1Device **device)
{
	struct target *self = target_of(iface);
	if (!self->device) {
		ID2D1Device *made = NULL;
		if (SUCCEEDED(make_device(self->factory, NULL, &made)))
			self->device = (struct device *)made;
	}
	*device = (ID2D1Device *)self->device;
	if (self->device)
		object_AddRef(self->device);
}

static void STDMETHODCALLTYPE context_SetTarget(void *iface, ID2D1Image *image)
{
	struct target *self = target_of(iface);
	ID2D1Bitmap *bitmap = NULL;
	struct command_list *list = command_list_of(image);
	if (list) {
		/* A list records once, over the size of the target it takes the place of. */
		if (list->closed) {
			target_failed(self);
			return;
		}
		if (!list->bitmap) {
			/* A list has no format of its own: what is drawn into it keeps its coverage, even in place of an opaque target as paint.net
			   records its document in place of its swap chain. */
			D2D1_SIZE_U size = {1, 1};
			const D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
			if (self->bitmap)
				size = self->bitmap->pixels;
			else
				list->unbounded = TRUE;
			if (!(list->bitmap = make_bitmap(self->factory, size, format, self->dpi_x, self->dpi_y, D2D1_BITMAP_OPTIONS_TARGET)))
				return;
		}
		object_AddRef(list->bitmap);
		bitmap = (ID2D1Bitmap *)list->bitmap;
	} else if (image && FAILED(IUnknown_QueryInterface((IUnknown *)image, &IID_ID2D1Bitmap, (void **)&bitmap))) {
		unimplemented("ID2D1DeviceContext", "SetTarget to an image that is neither a bitmap nor a command list");
		return;
	}
	/* What was drawn reaches the old target before another takes its place in the middle of a draw, as XAML leaves its text. */
	if (self->drawing && self->bitmap && (ID2D1Bitmap *)self->bitmap != bitmap) {
		flush_queue();
		present(self);
	}
	if (self->bitmap)
		object_Release(self->bitmap);
	if (self->list)
		object_Release(self->list);
	self->list = list;
	if (list)
		object_AddRef(list);
	self->bitmap = (struct bitmap *)bitmap;
	if (bitmap) {
		self->bitmap->targeted = TRUE;
		self->format = self->bitmap->format;
		self->dpi_x = self->bitmap->dpi_x;
		self->dpi_y = self->bitmap->dpi_y;
	}
}

static void STDMETHODCALLTYPE context_GetTarget(void *iface, ID2D1Image **image)
{
	struct target *self = target_of(iface);
	*image = self->list ? (ID2D1Image *)self->list : (ID2D1Image *)self->bitmap;
	if (*image)
		object_AddRef(*image);
}

static HRESULT STDMETHODCALLTYPE context_CreateCommandList(void *iface, ID2D1CommandList **out)
{
	struct target *self = target_of(iface);
	struct command_list *list;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(list = ALLOC(sizeof(*list))))
		return E_OUTOFMEMORY;
	object_init(&list->base, command_list_table, command_list_destroy, command_list_iids, 3, self->factory);
	*out = (ID2D1CommandList *)list;
	return S_OK;
}

static void STDMETHODCALLTYPE context_SetRenderingControls(void *iface, const D2D1_RENDERING_CONTROLS *controls) { target_of(iface)->controls = *controls; }
static void STDMETHODCALLTYPE context_GetRenderingControls(void *iface, D2D1_RENDERING_CONTROLS *controls) { *controls = target_of(iface)->controls; }
static void STDMETHODCALLTYPE context_SetPrimitiveBlend(void *iface, D2D1_PRIMITIVE_BLEND blend) { target_of(iface)->blend = blend; }
static D2D1_PRIMITIVE_BLEND STDMETHODCALLTYPE context_GetPrimitiveBlend(void *iface) { return target_of(iface)->blend; }
static void STDMETHODCALLTYPE context_SetUnitMode(void *iface, D2D1_UNIT_MODE mode) { target_of(iface)->unit = mode; }
static D2D1_UNIT_MODE STDMETHODCALLTYPE context_GetUnitMode(void *iface) { return target_of(iface)->unit; }
static BOOL STDMETHODCALLTYPE context_IsDxgiFormatSupported(void *iface, DXGI_FORMAT format)
{
	return format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8X8_UNORM ||
		format == DXGI_FORMAT_A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}
static BOOL STDMETHODCALLTYPE context_IsBufferPrecisionSupported(void *iface, D2D1_BUFFER_PRECISION precision)
{
	return precision == D2D1_BUFFER_PRECISION_8BPC_UNORM || precision == D2D1_BUFFER_PRECISION_8BPC_UNORM_SRGB;
}

/* ---- a program's own effects ----
 * RegisterEffectFromString names an effect's custom properties in XML and binds each to a getter and a setter on the object the program's
 * factory makes. The registration is kept so that CreateEffect makes that object and routes the property values through the bindings. */
enum { REGISTERED_EFFECTS = 64, EFFECT_PROPERTIES = 32 };

/* D2D1_PROPERTY_BINDING and its functions, as d2d1effectauthor.h lays them out. */
typedef HRESULT (CALLBACK *property_setter)(IUnknown *effect, const BYTE *data, UINT32 size);
typedef HRESULT (CALLBACK *property_getter)(const IUnknown *effect, BYTE *data, UINT32 size, UINT32 *actual);

struct property_binding {
	const WCHAR *name;
	property_setter set;
	property_getter get;
};

struct effect_property {
	WCHAR *name;
	property_setter set;
	property_getter get;
	D2D1_PROPERTY_TYPE type;
};

struct registered_effect {
	CLSID clsid;
	PD2D1_EFFECT_FACTORY factory;
	/* The <Input> elements its XML lists. */
	UINT32 input_count;
	struct effect_property properties[EFFECT_PROPERTIES];
	UINT32 property_count;
	/* The values its XML gives DisplayName, Author, Category and Description, in the order of their property indexes. */
	WCHAR *descriptions[4];
};

static struct registered_effect registered_effects[REGISTERED_EFFECTS];
static UINT32 registered_effect_count;
static CRITICAL_SECTION registered_lock;
static LONG registered_lock_ready;

static void lock_registered(void)
{
	if (!InterlockedCompareExchange(&registered_lock_ready, 1, 0))
		InitializeCriticalSection(&registered_lock);
	EnterCriticalSection(&registered_lock);
}

static struct registered_effect *find_registered(REFCLSID clsid)
{
	UINT32 index;
	for (index = 0; index < registered_effect_count; ++index)
		if (same_guid(&registered_effects[index].clsid, clsid))
			return &registered_effects[index];
	return NULL;
}

static int wide_equal(const WCHAR *a, const WCHAR *b)
{
	while (*a && *a == *b) {
		++a;
		++b;
	}
	return *a == *b;
}

static size_t wide_length(const WCHAR *text)
{
	size_t length = 0;
	while (text[length])
		++length;
	return length;
}

/* Whether text starts with prefix. */
static int wide_starts(const WCHAR *text, const WCHAR *prefix)
{
	while (*prefix && *text == *prefix) {
		++text;
		++prefix;
	}
	return !*prefix;
}

static WCHAR *wide_copy(const WCHAR *text, size_t length)
{
	WCHAR *copy = ALLOC((length + 1) * sizeof(WCHAR));
	if (copy) {
		memcpy(copy, text, length * sizeof(WCHAR));
		copy[length] = 0;
	}
	return copy;
}

/* A property's type as the XML names it. */
static D2D1_PROPERTY_TYPE property_type_named(const WCHAR *name, size_t length)
{
	static const struct { const WCHAR *name; D2D1_PROPERTY_TYPE type; } types[] = {
		{L"string", D2D1_PROPERTY_TYPE_STRING}, {L"bool", D2D1_PROPERTY_TYPE_BOOL}, {L"uint32", D2D1_PROPERTY_TYPE_UINT32},
		{L"int32", D2D1_PROPERTY_TYPE_INT32}, {L"float", D2D1_PROPERTY_TYPE_FLOAT}, {L"vector2", D2D1_PROPERTY_TYPE_VECTOR2},
		{L"vector3", D2D1_PROPERTY_TYPE_VECTOR3}, {L"vector4", D2D1_PROPERTY_TYPE_VECTOR4}, {L"blob", D2D1_PROPERTY_TYPE_BLOB},
		{L"iunknown", D2D1_PROPERTY_TYPE_IUNKNOWN}, {L"enum", D2D1_PROPERTY_TYPE_ENUM}, {L"array", D2D1_PROPERTY_TYPE_ARRAY},
		{L"clsid", D2D1_PROPERTY_TYPE_CLSID}, {L"matrix3x2", D2D1_PROPERTY_TYPE_MATRIX_3X2}, {L"matrix4x3", D2D1_PROPERTY_TYPE_MATRIX_4X3},
		{L"matrix4x4", D2D1_PROPERTY_TYPE_MATRIX_4X4}, {L"matrix5x4", D2D1_PROPERTY_TYPE_MATRIX_5X4},
		{L"colorcontext", D2D1_PROPERTY_TYPE_COLOR_CONTEXT}};
	size_t index;
	for (index = 0; index < sizeof(types) / sizeof(*types); ++index)
		if (wide_length(types[index].name) == length && wide_starts(name, types[index].name))
			return types[index].type;
	return D2D1_PROPERTY_TYPE_UNKNOWN;
}

/* The value of an attribute within an element's text up to end, and its length; NULL when the element has none. */
static const WCHAR *attribute_value(const WCHAR *at, const WCHAR *end, const WCHAR *name, size_t *length)
{
	const size_t name_length = wide_length(name);
	for (; at < end; ++at)
		if ((at[-1] == ' ' || at[-1] == '\t' || at[-1] == '\r' || at[-1] == '\n') && wide_starts(at, name) && at[name_length] == '=' &&
			(at[name_length + 1] == '\'' || at[name_length + 1] == '"')) {
			const WCHAR quote = at[name_length + 1];
			const WCHAR *value = at + name_length + 2;
			*length = 0;
			while (value + *length < end && value[*length] != quote)
				++*length;
			return value;
		}
	return NULL;
}

/* The custom properties are the <Property> elements directly inside <Effect>, in order, other than the ones that describe the effect. */
static void parse_effect_properties(struct registered_effect *effect, const WCHAR *xml)
{
	static const WCHAR *const described[] = {L"DisplayName", L"Author", L"Category", L"Description"};
	int depth = 0;
	const WCHAR *at;
	for (at = xml; *at; ++at) {
		if (at[0] == '<' && wide_starts(at + 1, L"Input") && (at[6] == ' ' || at[6] == '/' || at[6] == '\t' || at[6] == '\r' || at[6] == '\n'))
			++effect->input_count;
		if (at[0] == '<' && at[1] == '/' && wide_starts(at + 2, L"Property")) {
			--depth;
			continue;
		}
		if (at[0] != '<' || !wide_starts(at + 1, L"Property") || (at[9] != ' ' && at[9] != '\t' && at[9] != '\r' && at[9] != '\n'))
			continue;
		{
			const WCHAR *end = at, *name, *type;
			size_t length = 0, type_length = 0;
			int closed;
			while (*end && *end != '>')
				++end;
			closed = end > at && end[-1] == '/';
			name = attribute_value(at + 1, end, L"name", &length);
			type = attribute_value(at + 1, end, L"type", &type_length);
			if (depth == 0 && name && length) {
				WCHAR *copy = wide_copy(name, length);
				UINT32 index;
				int skip = 0;
				for (index = 0; copy && index < sizeof(described) / sizeof(described[0]); ++index)
					skip |= wide_equal(copy, described[index]);
				for (index = 0; copy && index < sizeof(described) / sizeof(described[0]); ++index)
					if (wide_equal(copy, described[index]) && !effect->descriptions[index]) {
						size_t value_length = 0;
						const WCHAR *value = attribute_value(at + 1, end, L"value", &value_length);
						effect->descriptions[index] = wide_copy(value ? value : L"", value ? value_length : 0);
					}
				if (copy && !skip && effect->property_count < EFFECT_PROPERTIES) {
					effect->properties[effect->property_count].type = type ? property_type_named(type, type_length) : D2D1_PROPERTY_TYPE_UNKNOWN;
					effect->properties[effect->property_count++].name = copy;
				} else
					FREE(copy);
			}
			if (!closed)
				++depth;
			at = end;
			if (!*at)
				break;
		}
	}
}

static HRESULT register_effect(REFCLSID clsid, const WCHAR *xml, const D2D1_PROPERTY_BINDING *given, UINT32 count, PD2D1_EFFECT_FACTORY factory)
{
	const struct property_binding *bindings = (const struct property_binding *)given;
	struct registered_effect *effect;
	UINT32 index, property;
	if (!clsid || !xml || !factory || (count && !bindings))
		return E_INVALIDARG;
	lock_registered();
	if (!(effect = find_registered(clsid))) {
		if (registered_effect_count == REGISTERED_EFFECTS) {
			LeaveCriticalSection(&registered_lock);
			return E_OUTOFMEMORY;
		}
		effect = &registered_effects[registered_effect_count++];
		memset(effect, 0, sizeof(*effect));
		effect->clsid = *clsid;
		effect->factory = factory;
		parse_effect_properties(effect, xml);
		for (index = 0; index < count; ++index)
			for (property = 0; property < effect->property_count; ++property)
				if (bindings[index].name && wide_equal(bindings[index].name, effect->properties[property].name)) {
					effect->properties[property].set = bindings[index].set;
					effect->properties[property].get = bindings[index].get;
				}
	}
	LeaveCriticalSection(&registered_lock);
	return S_OK;
}

/* ---- effects ----
 * An effect keeps its inputs and the values set on its properties, and gives out one image as its output. What an effect computes is not
 * run here: its output draws nothing, which leaves what is under it, and its bounds are those of its first input. A program's own effects
 * (RegisterEffectFromString) are created the same way, so a program that draws through them keeps going. */
enum { EFFECT_INPUTS = 16, EFFECT_VALUES = 64 };

struct effect_value {
	UINT32 index, size;
	BYTE *data;
};

struct effect;

struct effect_image {
	struct object base;
	struct effect *effect;
};

struct effect {
	struct object base;
	/* ID2D1Resource, which an effect also is: its methods share the slots of the property methods, so it is a table of its own. */
	void **resource;
	struct effect_image *output;
	ID2D1Image *inputs[EFFECT_INPUTS];
	UINT32 input_count;
	struct effect_value values[EFFECT_VALUES];
	UINT32 value_count;
	/* For a program's own effect: the object its factory made, which the property bindings act on, and the registration. */
	IUnknown *impl;
	const struct registered_effect *registered;
	/* What the program's object set up when it was initialized: its transform graph, and the context it was given. */
	struct effect_graph *graph;
	struct effect_context *context;
	/* Whether its object has been asked to prepare since a property changed. */
	BOOL prepared;
	/* The class it was made as, which its D2D1_PROPERTY_CLSID gives. */
	CLSID clsid;
};

static const GUID *const effect_iids[] = {&IID_ID2D1Properties, &IID_ID2D1Effect};
static const GUID *const effect_image_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Image};
static void **effect_table, **effect_image_table;

static void effect_image_destroy(struct object *base)
{
	(void)base;
}

/* The image an effect gives out keeps the effect alive, as in Direct2D: a program may let the effect go and draw its output later. Each
 * reference to the image is one to its effect too, beside the one the effect holds on the image. */
static ULONG STDMETHODCALLTYPE effect_image_AddRef(void *iface)
{
	struct effect_image *self = iface;
	if (self->effect)
		object_AddRef(self->effect);
	return object_AddRef(self);
}

static ULONG STDMETHODCALLTYPE effect_image_Release(void *iface)
{
	struct effect_image *self = iface;
	struct effect *effect = self->effect;
	const ULONG refs = object_Release(self);
	if (effect)
		object_Release(effect);
	return refs;
}

static HRESULT STDMETHODCALLTYPE effect_image_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct effect_image *self = iface;
	const HRESULT result = object_QueryInterface(iface, riid, out);
	if (SUCCEEDED(result) && self->effect)
		object_AddRef(self->effect);
	return result;
}

static void effect_parts_release(struct effect *self);
static BOOL effect_holds_reference(const struct effect *self, UINT32 index);

static void effect_destroy(struct object *base)
{
	struct effect *self = (struct effect *)base;
	UINT32 index;
	for (index = 0; index < EFFECT_INPUTS; ++index)
		if (self->inputs[index])
			IUnknown_Release((IUnknown *)self->inputs[index]);
	for (index = 0; index < self->value_count; ++index) {
		if (effect_holds_reference(self, self->values[index].index) && self->values[index].size >= sizeof(IUnknown *) &&
			*(IUnknown **)self->values[index].data)
			IUnknown_Release(*(IUnknown **)self->values[index].data);
		FREE(self->values[index].data);
	}
	if (self->output) {
		self->output->effect = NULL;
		object_Release(self->output);
	}
	if (self->impl)
		IUnknown_Release(self->impl);
	effect_parts_release(self);
}

static struct effect_value *effect_value_at(struct effect *self, UINT32 index)
{
	UINT32 at;
	for (at = 0; at < self->value_count; ++at)
		if (self->values[at].index == index)
			return &self->values[at];
	return NULL;
}

/* The custom property at an index, for a program's own effect. */
static const struct effect_property *effect_property_at(const struct effect *self, UINT32 index)
{
	return self->registered && index < self->registered->property_count ? &self->registered->properties[index] : NULL;
}

static const WCHAR *system_description(REFCLSID clsid, UINT32 which);
static const D2D1_PROPERTY_TYPE *system_types(REFCLSID clsid, UINT32 *count);

/* The type of one of an effect's own properties: a program's own effect has those its XML gives, a system effect those its table gives. */
static D2D1_PROPERTY_TYPE effect_own_type(const struct effect *self, UINT32 index)
{
	const D2D1_PROPERTY_TYPE *types;
	UINT32 count;
	if (self->registered)
		return index < self->registered->property_count ? self->registered->properties[index].type : D2D1_PROPERTY_TYPE_UNKNOWN;
	types = system_types(&self->clsid, &count);
	return index < count ? types[index] : D2D1_PROPERTY_TYPE_UNKNOWN;
}

/* A property whose value is an interface holds a reference to it, and gives out another each time it is read. */
static BOOL effect_holds_reference(const struct effect *self, UINT32 index)
{
	const D2D1_PROPERTY_TYPE type = effect_own_type(self, index);
	return type == D2D1_PROPERTY_TYPE_COLOR_CONTEXT || type == D2D1_PROPERTY_TYPE_IUNKNOWN;
}

/* The strings past an effect's own properties that describe it, D2D1_PROPERTY_DISPLAYNAME to D2D1_PROPERTY_DESCRIPTION: a program's own
   effect has the values its XML gives, a system effect those of the table of system effects. Any other index has none. */
static const WCHAR *effect_description(const struct effect *self, UINT32 index)
{
	const WCHAR *text;
	if (index < D2D1_PROPERTY_DISPLAYNAME || index > D2D1_PROPERTY_DESCRIPTION)
		return NULL;
	if (!self->registered)
		return system_description(&self->clsid, index - D2D1_PROPERTY_DISPLAYNAME);
	text = self->registered->descriptions[index - D2D1_PROPERTY_DISPLAYNAME];
	return text ? text : L"";
}

static UINT32 STDMETHODCALLTYPE effect_GetPropertyCount(void *iface)
{
	const struct effect *self = iface;
	UINT32 count = 0;
	if (self->registered)
		return self->registered->property_count;
	system_types(&self->clsid, &count);
	return count;
}

static HRESULT STDMETHODCALLTYPE effect_GetPropertyName(void *iface, UINT32 index, WCHAR *name, UINT32 count)
{
	const struct effect_property *property = effect_property_at(iface, index);
	size_t length;
	if (name && count)
		name[0] = 0;
	if (!property)
		return D2DERR_INVALID_PROPERTY;
	length = wide_length(property->name);
	if (!name || count <= length)
		return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
	memcpy(name, property->name, (length + 1) * sizeof(WCHAR));
	return S_OK;
}

static UINT32 STDMETHODCALLTYPE effect_GetPropertyNameLength(void *iface, UINT32 index)
{
	const struct effect_property *property = effect_property_at(iface, index);
	return property ? (UINT32)wide_length(property->name) : 0;
}

/* A program's own effect has the types its XML gives, and every effect those of the properties that describe it; what the properties of
   the system's effects are is not known here. */
static D2D1_PROPERTY_TYPE STDMETHODCALLTYPE effect_GetType(void *iface, UINT32 index)
{
	const D2D1_PROPERTY_TYPE own = effect_own_type(iface, index);
	if (own != D2D1_PROPERTY_TYPE_UNKNOWN)
		return own;
	if (index == D2D1_PROPERTY_CLSID)
		return D2D1_PROPERTY_TYPE_CLSID;
	if (effect_description(iface, index))
		return D2D1_PROPERTY_TYPE_STRING;
	if (index == D2D1_PROPERTY_CACHED)
		return D2D1_PROPERTY_TYPE_BOOL;
	if (index == D2D1_PROPERTY_PRECISION)
		return D2D1_PROPERTY_TYPE_ENUM;
	return D2D1_PROPERTY_TYPE_UNKNOWN;
}

static UINT32 STDMETHODCALLTYPE effect_GetPropertyIndex(void *iface, const WCHAR *name)
{
	const struct effect *self = iface;
	UINT32 index;
	for (index = 0; name && self->registered && index < self->registered->property_count; ++index)
		if (wide_equal(self->registered->properties[index].name, name))
			return index;
	return UINT_MAX;
}

static HRESULT STDMETHODCALLTYPE effect_SetValue(void *iface, UINT32 index, D2D1_PROPERTY_TYPE type, const BYTE *data, UINT32 size);
static HRESULT STDMETHODCALLTYPE effect_GetValue(void *iface, UINT32 index, D2D1_PROPERTY_TYPE type, BYTE *data, UINT32 size);

static HRESULT STDMETHODCALLTYPE effect_SetValueByName(void *iface, const WCHAR *name, D2D1_PROPERTY_TYPE type, const BYTE *data, UINT32 size)
{
	const UINT32 index = effect_GetPropertyIndex(iface, name);
	return index == UINT_MAX ? S_OK : effect_SetValue(iface, index, type, data, size);
}

static HRESULT STDMETHODCALLTYPE effect_SetValue(void *iface, UINT32 index, D2D1_PROPERTY_TYPE type, const BYTE *data, UINT32 size)
{
	struct effect *self = iface;
	struct effect_value *value = effect_value_at(self, index);
	const struct effect_property *property = effect_property_at(self, index);
	BYTE *copy;
	if (size && !data)
		return E_INVALIDARG;
	self->prepared = FALSE;
	if (property && property->set && self->impl)
		return property->set(self->impl, data, size);
	if (!value) {
		if (self->value_count == EFFECT_VALUES)
			return E_OUTOFMEMORY;
		value = &self->values[self->value_count++];
		value->index = index;
		value->size = 0;
		value->data = NULL;
	}
	if (!(copy = ALLOC(size ? size : 1)))
		return E_OUTOFMEMORY;
	if (size)
		memcpy(copy, data, size);
	if (effect_holds_reference(self, index)) {
		if (size >= sizeof(IUnknown *) && *(IUnknown **)copy)
			IUnknown_AddRef(*(IUnknown **)copy);
		if (value->size >= sizeof(IUnknown *) && *(IUnknown **)value->data)
			IUnknown_Release(*(IUnknown **)value->data);
	}
	FREE(value->data);
	value->data = copy;
	value->size = size;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE effect_GetValueByName(void *iface, const WCHAR *name, D2D1_PROPERTY_TYPE type, BYTE *data, UINT32 size)
{
	const UINT32 index = effect_GetPropertyIndex(iface, name);
	if (index != UINT_MAX)
		return effect_GetValue(iface, index, type, data, size);
	if (data && size)
		memset(data, 0, size);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE effect_GetValue(void *iface, UINT32 index, D2D1_PROPERTY_TYPE type, BYTE *data, UINT32 size)
{
	const struct effect *self = iface;
	const struct effect_value *value = effect_value_at(iface, index);
	const struct effect_property *property = effect_property_at(self, index);
	if (size && !data)
		return E_INVALIDARG;
	const WCHAR *text = effect_description(self, index);
	if (property && property->get && self->impl) {
		UINT32 actual = 0;
		return property->get(self->impl, data, size, &actual);
	}
	if (index == D2D1_PROPERTY_CLSID) {
		if (size < sizeof(CLSID))
			return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
		memcpy(data, &self->clsid, sizeof(CLSID));
		return S_OK;
	}
	if (text) {
		const size_t bytes = (wide_length(text) + 1) * sizeof(WCHAR);
		if (size < bytes)
			return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
		memcpy(data, text, bytes);
		return S_OK;
	}
	if (size)
		memset(data, 0, size);
	if (value)
		memcpy(data, value->data, value->size < size ? value->size : size);
	if (effect_holds_reference(self, index) && size >= sizeof(IUnknown *) && *(IUnknown **)data)
		IUnknown_AddRef(*(IUnknown **)data);
	return S_OK;
}

static UINT32 STDMETHODCALLTYPE effect_GetValueSize(void *iface, UINT32 index)
{
	const struct effect *self = iface;
	const struct effect_value *value = effect_value_at(iface, index);
	const struct effect_property *property = effect_property_at(self, index);
	if (property && property->get && self->impl) {
		UINT32 actual = 0;
		property->get(self->impl, NULL, 0, &actual);
		return actual;
	}
	if (index == D2D1_PROPERTY_CLSID)
		return sizeof(CLSID);
	if (effect_description(self, index))
		return (UINT32)((wide_length(effect_description(self, index)) + 1) * sizeof(WCHAR));
	if (!value && (index == D2D1_PROPERTY_CACHED || index == D2D1_PROPERTY_PRECISION))
		return sizeof(UINT32);
	return value ? value->size : 0;
}

static HRESULT STDMETHODCALLTYPE effect_GetSubProperties(void *iface, UINT32 index, ID2D1Properties **out)
{
	if (out)
		*out = NULL;
	return D2DERR_NO_SUBPROPERTIES;
}

static void STDMETHODCALLTYPE effect_SetInput(void *iface, UINT32 index, ID2D1Image *input, BOOL invalidate)
{
	struct effect *self = iface;
	if (index >= EFFECT_INPUTS)
		return;
	if (input)
		IUnknown_AddRef((IUnknown *)input);
	if (self->inputs[index])
		IUnknown_Release((IUnknown *)self->inputs[index]);
	self->inputs[index] = input;
	if (index >= self->input_count)
		self->input_count = index + 1;
	self->prepared = FALSE;
}

static HRESULT STDMETHODCALLTYPE effect_SetInputCount(void *iface, UINT32 count)
{
	struct effect *self = iface;
	UINT32 index;
	if (count > EFFECT_INPUTS)
		return E_INVALIDARG;
	for (index = count; index < EFFECT_INPUTS; ++index)
		if (self->inputs[index]) {
			IUnknown_Release((IUnknown *)self->inputs[index]);
			self->inputs[index] = NULL;
		}
	self->input_count = count;
	return S_OK;
}

static void STDMETHODCALLTYPE effect_GetInput(void *iface, UINT32 index, ID2D1Image **input)
{
	struct effect *self = iface;
	*input = index < EFFECT_INPUTS ? self->inputs[index] : NULL;
	if (*input)
		IUnknown_AddRef((IUnknown *)*input);
}

static UINT32 STDMETHODCALLTYPE effect_GetInputCount(void *iface)
{
	return ((struct effect *)iface)->input_count;
}

static void STDMETHODCALLTYPE effect_GetOutput(void *iface, ID2D1Image **output)
{
	struct effect *self = iface;
	*output = (ID2D1Image *)self->output;
	effect_image_AddRef(self->output);
}

static void **effect_resource_table;

static struct effect *effect_of(void *iface)
{
	return *(void ***)iface == effect_resource_table ? CONTAINER(iface, struct effect, resource) : iface;
}

static HRESULT STDMETHODCALLTYPE effect_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct effect *self = effect_of(iface);
	void *found = NULL;
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || any_guid(riid, effect_iids, 2))
		found = self;
	else if (same_guid(riid, &IID_ID2D1Resource))
		found = &self->resource;
	else if (same_guid(riid, &IID_ID2D1Image)) {
		/* An effect answers for the image it gives out, as Direct2D's effects do: a program draws the effect where an image goes. */
		effect_image_AddRef(self->output);
		*out = self->output;
		return S_OK;
	}
	*out = found;
	if (!found)
		return no_interface(riid);
	InterlockedIncrement(&self->base.refs);
	return S_OK;
}

static ULONG STDMETHODCALLTYPE effect_AddRef(void *iface)
{
	return object_AddRef(effect_of(iface));
}

static ULONG STDMETHODCALLTYPE effect_Release(void *iface)
{
	return object_Release(effect_of(iface));
}

static void STDMETHODCALLTYPE effect_GetFactory(void *iface, ID2D1Factory **factory)
{
	object_GetFactory(effect_of(iface), factory);
}

static HRESULT make_effect(IUnknown *factory, ID2D1Effect **out)
{
	struct effect *self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!effect_table) {
		effect_table = make_table(ID2D1Properties_table, ID2D1Properties_methods + 5);
		effect_table[0] = (void *)effect_QueryInterface;
		effect_table[1] = (void *)effect_AddRef;
		effect_table[2] = (void *)effect_Release;
		effect_resource_table = ALLOC(4 * sizeof(void *));
		effect_resource_table[0] = (void *)effect_QueryInterface;
		effect_resource_table[1] = (void *)effect_AddRef;
		effect_resource_table[2] = (void *)effect_Release;
		effect_resource_table[3] = (void *)effect_GetFactory;
		effect_table[ID2D1Properties_GetPropertyCount_slot] = (void *)effect_GetPropertyCount;
		effect_table[ID2D1Properties_GetPropertyName_slot] = (void *)effect_GetPropertyName;
		effect_table[ID2D1Properties_GetPropertyNameLength_slot] = (void *)effect_GetPropertyNameLength;
		effect_table[ID2D1Properties_GetType_slot] = (void *)effect_GetType;
		effect_table[ID2D1Properties_GetPropertyIndex_slot] = (void *)effect_GetPropertyIndex;
		effect_table[ID2D1Properties_SetValueByName_slot] = (void *)effect_SetValueByName;
		effect_table[ID2D1Properties_SetValue_slot] = (void *)effect_SetValue;
		effect_table[ID2D1Properties_GetValueByName_slot] = (void *)effect_GetValueByName;
		effect_table[ID2D1Properties_GetValue_slot] = (void *)effect_GetValue;
		effect_table[ID2D1Properties_GetValueSize_slot] = (void *)effect_GetValueSize;
		effect_table[ID2D1Properties_GetSubProperties_slot] = (void *)effect_GetSubProperties;
		effect_table[ID2D1Properties_methods] = (void *)effect_SetInput;
		effect_table[ID2D1Properties_methods + 1] = (void *)effect_SetInputCount;
		effect_table[ID2D1Properties_methods + 2] = (void *)effect_GetInput;
		effect_table[ID2D1Properties_methods + 3] = (void *)effect_GetInputCount;
		effect_table[ID2D1Properties_methods + 4] = (void *)effect_GetOutput;
		effect_image_table = ALLOC(4 * sizeof(void *));
		set_resource(effect_image_table);
		effect_image_table[0] = (void *)effect_image_QueryInterface;
		effect_image_table[1] = (void *)effect_image_AddRef;
		effect_image_table[2] = (void *)effect_image_Release;
	}
	if (!(self = ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	memset(self, 0, sizeof(*self));
	if (!(self->output = ALLOC(sizeof(*self->output)))) {
		FREE(self);
		return E_OUTOFMEMORY;
	}
	object_init(&self->output->base, effect_image_table, effect_image_destroy, effect_image_iids, 2, factory);
	self->output->effect = self;
	object_init(&self->base, effect_table, effect_destroy, effect_iids, 2, factory);
	self->resource = effect_resource_table;
	*out = (ID2D1Effect *)self;
	return S_OK;
}

/* Two system effects the headers declare only for newer Windows targets than this one is built for. */
DEFINE_GUID(CLSID_D2D1WhiteLevelAdjustment, 0x44a1cadb, 0x6cdd, 0x4818, 0x8f, 0xf4, 0x26, 0xc1, 0xcf, 0xe9, 0x5b, 0xdb);
DEFINE_GUID(CLSID_D2D1HdrToneMap, 0x7b0b748d, 0x4610, 0x4486, 0xa9, 0x0c, 0x99, 0x9d, 0x9a, 0x2e, 0x2b, 0x11);

/* Color management's properties: the source context and rendering intent, the same for the destination, the alpha mode and the quality. */
static const D2D1_PROPERTY_TYPE color_management_types[] = {D2D1_PROPERTY_TYPE_COLOR_CONTEXT, D2D1_PROPERTY_TYPE_ENUM,
	D2D1_PROPERTY_TYPE_COLOR_CONTEXT, D2D1_PROPERTY_TYPE_ENUM, D2D1_PROPERTY_TYPE_ENUM, D2D1_PROPERTY_TYPE_ENUM};

/* The effects Direct2D itself provides, each with its name, the group Direct2D's documentation lists it in and, where a program reads them,
   the types of its properties; any other must be registered first, and a program that has its own registers it on being told so. */
static const struct {
	const CLSID *clsid;
	const WCHAR *name, *category;
	const D2D1_PROPERTY_TYPE *types;
	UINT32 type_count;
} system_effects[] = {
	{&CLSID_D2D12DAffineTransform, L"2D Affine Transform", L"Transform"},
	{&CLSID_D2D13DPerspectiveTransform, L"3D Perspective Transform", L"Transform"},
	{&CLSID_D2D13DTransform, L"3D Transform", L"Transform"},
	{&CLSID_D2D1AlphaMask, L"Alpha Mask", L"Composition"},
	{&CLSID_D2D1ArithmeticComposite, L"Arithmetic Composite", L"Composition"},
	{&CLSID_D2D1Atlas, L"Atlas", L"Transform"},
	{&CLSID_D2D1BitmapSource, L"Bitmap Source", L"Source"},
	{&CLSID_D2D1Blend, L"Blend", L"Composition"},
	{&CLSID_D2D1Border, L"Border", L"Transform"},
	{&CLSID_D2D1Brightness, L"Brightness", L"Photo"},
	{&CLSID_D2D1ChromaKey, L"Chroma Key", L"Transparency"},
	{&CLSID_D2D1ColorManagement, L"Color Management", L"Color", color_management_types,
		sizeof(color_management_types) / sizeof(*color_management_types)},
	{&CLSID_D2D1ColorMatrix, L"Color Matrix", L"Color"},
	{&CLSID_D2D1Composite, L"Composite", L"Composition"},
	{&CLSID_D2D1Contrast, L"Contrast", L"Photo"},
	{&CLSID_D2D1ConvolveMatrix, L"Convolve Matrix", L"Filter"},
	{&CLSID_D2D1Crop, L"Crop", L"Transform"},
	{&CLSID_D2D1CrossFade, L"Cross Fade", L"Composition"},
	{&CLSID_D2D1DirectionalBlur, L"Directional Blur", L"Filter"},
	{&CLSID_D2D1DiscreteTransfer, L"Discrete Transfer", L"Color"},
	{&CLSID_D2D1DisplacementMap, L"Displacement Map", L"Lighting and Stylizing"},
	{&CLSID_D2D1DistantDiffuse, L"Distant-diffuse Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1DistantSpecular, L"Distant-specular Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1DpiCompensation, L"DPI Compensation", L"Transform"},
	{&CLSID_D2D1EdgeDetection, L"Edge Detection", L"Filter"},
	{&CLSID_D2D1Emboss, L"Emboss", L"Lighting and Stylizing"},
	{&CLSID_D2D1Exposure, L"Exposure", L"Photo"},
	{&CLSID_D2D1Flood, L"Flood", L"Source"},
	{&CLSID_D2D1GammaTransfer, L"Gamma Transfer", L"Color"},
	{&CLSID_D2D1GaussianBlur, L"Gaussian Blur", L"Filter"},
	{&CLSID_D2D1Grayscale, L"Grayscale", L"Photo"},
	{&CLSID_D2D1HdrToneMap, L"HDR Tone Map", L"Color"},
	{&CLSID_D2D1HighlightsShadows, L"Highlights and Shadows", L"Photo"},
	{&CLSID_D2D1Histogram, L"Histogram", L"Photo"},
	{&CLSID_D2D1HueRotation, L"Hue Rotation", L"Color"},
	{&CLSID_D2D1HueToRgb, L"Hue to RGB", L"Color"},
	{&CLSID_D2D1Invert, L"Invert", L"Photo"},
	{&CLSID_D2D1LinearTransfer, L"Linear Transfer", L"Color"},
	{&CLSID_D2D1LookupTable3D, L"Lookup Table 3D", L"Color"},
	{&CLSID_D2D1LuminanceToAlpha, L"Luminance to Alpha", L"Transparency"},
	{&CLSID_D2D1Morphology, L"Morphology", L"Filter"},
	{&CLSID_D2D1Opacity, L"Opacity", L"Transparency"},
	{&CLSID_D2D1OpacityMetadata, L"Opacity Metadata", L"Transparency"},
	{&CLSID_D2D1PointDiffuse, L"Point-diffuse Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1PointSpecular, L"Point-specular Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1Posterize, L"Posterize", L"Lighting and Stylizing"},
	{&CLSID_D2D1Premultiply, L"Premultiply", L"Transparency"},
	{&CLSID_D2D1RgbToHue, L"RGB to Hue", L"Color"},
	{&CLSID_D2D1Saturation, L"Saturation", L"Color"},
	{&CLSID_D2D1Scale, L"Scale", L"Transform"},
	{&CLSID_D2D1Sepia, L"Sepia", L"Photo"},
	{&CLSID_D2D1Shadow, L"Shadow", L"Lighting and Stylizing"},
	{&CLSID_D2D1Sharpen, L"Sharpen", L"Photo"},
	{&CLSID_D2D1SpotDiffuse, L"Spot-diffuse Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1SpotSpecular, L"Spot-specular Lighting", L"Lighting and Stylizing"},
	{&CLSID_D2D1Straighten, L"Straighten", L"Photo"},
	{&CLSID_D2D1TableTransfer, L"Table Transfer", L"Color"},
	{&CLSID_D2D1TemperatureTint, L"Temperature and Tint", L"Photo"},
	{&CLSID_D2D1Tile, L"Tile", L"Transform"},
	{&CLSID_D2D1Tint, L"Tint", L"Color"},
	{&CLSID_D2D1Turbulence, L"Turbulence", L"Source"},
	{&CLSID_D2D1UnPremultiply, L"Unpremultiply", L"Transparency"},
	{&CLSID_D2D1Vignette, L"Vignette", L"Photo"},
	{&CLSID_D2D1WhiteLevelAdjustment, L"White Level Adjustment", L"Color"},
	{&CLSID_D2D1YCbCr, L"YCbCr", L"Source"},
};

static int system_effect(REFCLSID clsid)
{
	size_t index;
	for (index = 0; index < sizeof(system_effects) / sizeof(*system_effects); ++index)
		if (same_guid(system_effects[index].clsid, clsid))
			return 1;
	return 0;
}

/* How many inputs a system effect has when made, as Direct2D's documentation gives them: none for those that make an image, two for
   those that combine a pair, one for the rest. */
static UINT32 system_input_count(REFCLSID clsid)
{
	if (same_guid(clsid, &CLSID_D2D1Flood) || same_guid(clsid, &CLSID_D2D1Turbulence) || same_guid(clsid, &CLSID_D2D1BitmapSource))
		return 0;
	if (same_guid(clsid, &CLSID_D2D1Composite) || same_guid(clsid, &CLSID_D2D1Blend) || same_guid(clsid, &CLSID_D2D1ArithmeticComposite) ||
		same_guid(clsid, &CLSID_D2D1CrossFade) || same_guid(clsid, &CLSID_D2D1AlphaMask) || same_guid(clsid, &CLSID_D2D1DisplacementMap) ||
		same_guid(clsid, &CLSID_D2D1YCbCr))
		return 2;
	return 1;
}

/* The types of a system effect's own properties, as many as the count given. */
static const D2D1_PROPERTY_TYPE *system_types(REFCLSID clsid, UINT32 *count)
{
	size_t index;
	for (index = 0; index < sizeof(system_effects) / sizeof(*system_effects); ++index)
		if (same_guid(system_effects[index].clsid, clsid)) {
			*count = system_effects[index].type_count;
			return system_effects[index].types;
		}
	*count = 0;
	return NULL;
}

/* DisplayName, Author, Category and Description of a system effect, by their order. */
static const WCHAR *system_description(REFCLSID clsid, UINT32 which)
{
	size_t index;
	for (index = 0; index < sizeof(system_effects) / sizeof(*system_effects); ++index)
		if (same_guid(system_effects[index].clsid, clsid))
			return which == 0 ? system_effects[index].name : which == 1 ? L"Microsoft Corporation" : which == 2 ? system_effects[index].category : L"";
	return NULL;
}

/* ---- what a program's own effect sets up ----
 * Its object is initialized with an effect context, through which it loads shaders and makes transforms, and a transform graph, in which it
 * places them and joins them to each other and to the effect's inputs. The graph is kept as given, and drawing the effect runs it: each
 * draw transform of the program's is handed a draw info on being added, which says the pixel shader it draws with and its constants. */
enum { GRAPH_NODES = 32 };

/* What a node of the graph is: a transform of the program's own that draws with a pixel shader, one standing for an effect, a blend,
 * border, offset or bounds adjustment made by the context, or a kind that is not run here. */
enum node_kind { NODE_OTHER, NODE_DRAW, NODE_EFFECT, NODE_BLEND, NODE_BORDER, NODE_OFFSET, NODE_BOUNDS };

/* Where an input of a node comes from: another node of the graph, one of the effect's inputs, or nothing yet (both -1). */
struct node_source {
	INT32 node, input;
};

struct draw_info;

struct graph_node {
	IUnknown *node;
	/* For a draw transform, its ID2D1DrawTransform, which a program's object may give as another pointer than the node it added. */
	IUnknown *transform;
	enum node_kind kind;
	struct draw_info *info;
	struct node_source sources[EFFECT_INPUTS];
};

struct effect_graph {
	void **vtbl;
	LONG refs;
	/* The effect the graph belongs to, cleared when the effect goes. */
	struct effect *effect;
	/* The input a passthrough graph gives out, or -1. */
	INT32 passthrough;
	struct graph_node nodes[GRAPH_NODES];
	UINT32 node_count;
	/* The node whose output is the effect's, or -1. */
	INT32 output;
};

struct effect_context {
	void **vtbl;
	LONG refs;
	IUnknown *factory;
	/* The device context that made the effect, which the context answers for, as an effect asks it for that context's resources. */
	IUnknown *device_context;
};

/* A transform made by the context: blend, border, offset, bounds adjustment, or one standing for an effect. Each keeps what it is told. */
struct transform_node {
	void **vtbl;
	LONG refs;
	const GUID *iid;
	UINT32 inputs;
	BOOL cached;
	D2D1_BLEND_DESCRIPTION blend;
	D2D1_EXTEND_MODE extend_x, extend_y;
	D2D1_POINT_2L offset;
	D2D1_RECT_L bounds;
	/* The effect a node made from one draws, held while the node lives. */
	struct effect *effect;
};

/* ---- the shaders effects load ----
 * Direct2D keeps them by the identifiers effects give, for any effect to draw with; a program loads each once and then asks whether it is
 * there. Their code is kept for as long as the component is loaded, as the shaders made from it are kept by where it lies. */
struct stored_shader {
	GUID id;
	BYTE *code;
	UINT32 size;
};

enum { STORED_SHADERS = 256 };

static struct stored_shader stored_shaders[STORED_SHADERS];
static UINT32 stored_count;

static void lock_registered(void);

static const struct stored_shader *find_shader(REFGUID id)
{
	const struct stored_shader *found = NULL;
	UINT32 index;
	lock_registered();
	for (index = 0; index < stored_count && !found; ++index)
		if (same_guid(&stored_shaders[index].id, id))
			found = &stored_shaders[index];
	LeaveCriticalSection(&registered_lock);
	return found;
}

static HRESULT store_shader(REFGUID id, const BYTE *code, UINT32 size)
{
	HRESULT result = S_OK;
	BYTE *copy;
	if (find_shader(id))
		return S_OK;
	if (!(copy = ALLOC_UNSET(size)))
		return E_OUTOFMEMORY;
	memcpy(copy, code, size);
	lock_registered();
	if (stored_count < STORED_SHADERS) {
		stored_shaders[stored_count].id = *id;
		stored_shaders[stored_count].code = copy;
		stored_shaders[stored_count].size = size;
		++stored_count;
	} else
		result = E_OUTOFMEMORY;
	LeaveCriticalSection(&registered_lock);
	if (FAILED(result))
		FREE(copy);
	return result;
}

/* ---- the draw info a draw transform is given ---- */
enum { KEPT_DRAWINGS = 6 };

struct draw_info {
	void **vtbl;
	LONG refs;
	GUID shader;
	BOOL shaded;
	BYTE *constants;
	UINT32 constant_size;
	/* The filter each input is sampled with: linear unless the transform says otherwise. */
	UINT32 filters[EFFECT_INPUTS];
	/* What a transform without inputs last drew, with the area, shader and constants it drew it from: it draws the same until one of
	   them changes, as the checkerboard under paint.net's document does each frame. A few areas are kept, since one frame draws the
	   document and the four strips around it from the same transform. */
	struct kept_drawing {
		/* The drawing as floats, or as bytes where it was drawn as bytes (see effect_bytes). */
		float *pixels;
		BYTE *bytes;
		D2D1_RECT_L area;
		GUID shader;
		BYTE *constants;
		UINT32 size;
	} kept[KEPT_DRAWINGS];
	UINT32 kept_next;
};

static HRESULT STDMETHODCALLTYPE draw_info_QueryInterface(void *iface, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_ID2D1RenderInfo) || same_guid(riid, &IID_ID2D1DrawInfo)) {
		InterlockedIncrement(&((struct draw_info *)iface)->refs);
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return no_interface(riid);
}

static ULONG STDMETHODCALLTYPE draw_info_AddRef(void *iface) { return (ULONG)InterlockedIncrement(&((struct draw_info *)iface)->refs); }

static ULONG STDMETHODCALLTYPE draw_info_Release(void *iface)
{
	struct draw_info *self = iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		UINT32 index;
		FREE(self->constants);
		for (index = 0; index < KEPT_DRAWINGS; ++index) {
			FREE(self->kept[index].pixels);
			FREE(self->kept[index].bytes);
			FREE(self->kept[index].constants);
		}
		FREE(self);
	}
	return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE draw_info_SetInputDescription(void *iface, UINT32 index, D2D1_INPUT_DESCRIPTION description)
{
	struct draw_info *self = iface;
	if (index >= EFFECT_INPUTS)
		return E_INVALIDARG;
	self->filters[index] = description.filter;
	return S_OK;
}

/* The output is kept as floats whatever the precision asked, which holds every precision Direct2D offers. */
static HRESULT STDMETHODCALLTYPE draw_info_SetOutputBuffer(void *iface, D2D1_BUFFER_PRECISION precision, D2D1_CHANNEL_DEPTH depth) { return S_OK; }
static void STDMETHODCALLTYPE draw_info_SetCached(void *iface, BOOL cached) {}
static void STDMETHODCALLTYPE draw_info_SetInstructionCountHint(void *iface, UINT32 count) {}

static HRESULT STDMETHODCALLTYPE draw_info_SetPixelShaderConstantBuffer(void *iface, const BYTE *data, UINT32 size)
{
	struct draw_info *self = iface;
	BYTE *copy = NULL;
	if (size && !data)
		return E_INVALIDARG;
	if (size && !(copy = ALLOC_UNSET(size)))
		return E_OUTOFMEMORY;
	if (size)
		memcpy(copy, data, size);
	FREE(self->constants);
	self->constants = copy;
	self->constant_size = size;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE draw_info_SetResourceTexture(void *iface, UINT32 index, ID2D1ResourceTexture *texture)
{
	return unimplemented("ID2D1DrawInfo", "SetResourceTexture");
}

static HRESULT STDMETHODCALLTYPE draw_info_SetVertexShaderConstantBuffer(void *iface, const BYTE *data, UINT32 size)
{
	return unimplemented("ID2D1DrawInfo", "SetVertexShaderConstantBuffer");
}

static HRESULT STDMETHODCALLTYPE draw_info_SetPixelShader(void *iface, REFGUID id, D2D1_PIXEL_OPTIONS options)
{
	struct draw_info *self = iface;
	if (!id)
		return E_INVALIDARG;
	self->shader = *id;
	self->shaded = TRUE;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE draw_info_SetVertexProcessing(void *iface, ID2D1VertexBuffer *buffer, D2D1_VERTEX_OPTIONS options,
	const D2D1_BLEND_DESCRIPTION *blend, const D2D1_VERTEX_RANGE *range, const GUID *shader)
{
	return unimplemented("ID2D1DrawInfo", "SetVertexProcessing");
}

static void *draw_info_table[] = {(void *)draw_info_QueryInterface, (void *)draw_info_AddRef, (void *)draw_info_Release,
	(void *)draw_info_SetInputDescription, (void *)draw_info_SetOutputBuffer, (void *)draw_info_SetCached,
	(void *)draw_info_SetInstructionCountHint, (void *)draw_info_SetPixelShaderConstantBuffer, (void *)draw_info_SetResourceTexture,
	(void *)draw_info_SetVertexShaderConstantBuffer, (void *)draw_info_SetPixelShader, (void *)draw_info_SetVertexProcessing};

/* ID2D1Transform's methods after ID2D1TransformNode's, by slot, and ID2D1DrawTransform's own after them. */
typedef HRESULT (STDMETHODCALLTYPE *map_output_function)(void *, const D2D1_RECT_L *, D2D1_RECT_L *, UINT32);
typedef HRESULT (STDMETHODCALLTYPE *map_inputs_function)(void *, const D2D1_RECT_L *, const D2D1_RECT_L *, UINT32, D2D1_RECT_L *, D2D1_RECT_L *);
typedef HRESULT (STDMETHODCALLTYPE *set_draw_info_function)(void *, ID2D1DrawInfo *);
enum { TRANSFORM_MAP_OUTPUT = 4, TRANSFORM_MAP_INPUTS = 5, DRAW_TRANSFORM_SET_DRAW_INFO = 7 };

static UINT32 node_input_count(IUnknown *node) { return ((UINT32 (STDMETHODCALLTYPE *)(void *))(*(void ***)node)[3])(node); }

static ULONG STDMETHODCALLTYPE part_AddRef(void *iface) { return (ULONG)InterlockedIncrement(&((struct effect_graph *)iface)->refs); }

static HRESULT STDMETHODCALLTYPE graph_QueryInterface(void *iface, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_ID2D1TransformGraph)) {
		part_AddRef(iface);
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return no_interface(riid);
}

static void graph_empty(struct effect_graph *self)
{
	UINT32 index;
	for (index = 0; index < self->node_count; ++index) {
		if (self->nodes[index].info)
			draw_info_Release(self->nodes[index].info);
		if (self->nodes[index].transform)
			IUnknown_Release(self->nodes[index].transform);
		IUnknown_Release(self->nodes[index].node);
	}
	self->node_count = 0;
	self->output = -1;
	self->passthrough = -1;
}

static ULONG STDMETHODCALLTYPE graph_Release(void *iface)
{
	struct effect_graph *self = iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		graph_empty(self);
		FREE(self);
	}
	return (ULONG)refs;
}

static UINT32 STDMETHODCALLTYPE graph_GetInputCount(void *iface)
{
	const struct effect_graph *self = iface;
	return self->effect ? self->effect->input_count : 0;
}

static INT32 graph_find(const struct effect_graph *self, ID2D1TransformNode *node)
{
	UINT32 index;
	for (index = 0; index < self->node_count; ++index)
		if (self->nodes[index].node == (IUnknown *)node)
			return (INT32)index;
	return -1;
}

static HRESULT STDMETHODCALLTYPE node_QueryInterface(void *iface, REFIID riid, void **out);

/* A node joins the graph: one the context made is of the kind it was made as, and a draw transform of the program's is handed the draw
 * info it says how it draws through. */
static HRESULT STDMETHODCALLTYPE graph_AddNode(void *iface, ID2D1TransformNode *node)
{
	struct effect_graph *self = iface;
	struct graph_node *added;
	IUnknown *draw = NULL;
	UINT32 index;
	if (!node || graph_find(self, node) >= 0)
		return E_INVALIDARG;
	if (self->node_count == GRAPH_NODES)
		return E_OUTOFMEMORY;
	added = &self->nodes[self->node_count];
	memset(added, 0, sizeof(*added));
	for (index = 0; index < EFFECT_INPUTS; ++index)
		added->sources[index].node = added->sources[index].input = -1;
	if ((*(void ***)node)[0] == (void *)node_QueryInterface) {
		const GUID *iid = ((struct transform_node *)node)->iid;
		added->kind = iid == &IID_ID2D1BlendTransform ? NODE_BLEND : iid == &IID_ID2D1BorderTransform ? NODE_BORDER :
			iid == &IID_ID2D1OffsetTransform ? NODE_OFFSET : iid == &IID_ID2D1BoundsAdjustmentTransform ? NODE_BOUNDS : NODE_EFFECT;
	} else if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)node, &IID_ID2D1DrawTransform, (void **)&draw))) {
		struct draw_info *info = ALLOC(sizeof(*info));
		HRESULT result;
		if (!info) {
			IUnknown_Release(draw);
			return E_OUTOFMEMORY;
		}
		info->vtbl = draw_info_table;
		info->refs = 1;
		for (index = 0; index < EFFECT_INPUTS; ++index)
			info->filters[index] = D2D1_FILTER_MIN_MAG_MIP_LINEAR;
		result = ((set_draw_info_function)(*(void ***)draw)[DRAW_TRANSFORM_SET_DRAW_INFO])(draw, (ID2D1DrawInfo *)info);
		if (FAILED(result)) {
			IUnknown_Release(draw);
			draw_info_Release(info);
			return result;
		}
		added->kind = NODE_DRAW;
		added->info = info;
		added->transform = draw;
	} else {
		unimplemented("ID2D1TransformGraph", "AddNode of a compute or source transform");
		added->kind = NODE_OTHER;
	}
	IUnknown_AddRef((IUnknown *)node);
	added->node = (IUnknown *)node;
	++self->node_count;
	self->passthrough = -1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_RemoveNode(void *iface, ID2D1TransformNode *node)
{
	struct effect_graph *self = iface;
	const INT32 found = graph_find(self, node);
	UINT32 index, input;
	if (found < 0)
		return E_INVALIDARG;
	if (self->nodes[found].info)
		draw_info_Release(self->nodes[found].info);
	if (self->nodes[found].transform)
		IUnknown_Release(self->nodes[found].transform);
	IUnknown_Release(self->nodes[found].node);
	memmove(&self->nodes[found], &self->nodes[found + 1], (self->node_count - found - 1) * sizeof(*self->nodes));
	--self->node_count;
	/* What came from the node comes from nothing now, and the nodes after it move down a place. */
	for (index = 0; index < self->node_count; ++index)
		for (input = 0; input < EFFECT_INPUTS; ++input) {
			struct node_source *source = &self->nodes[index].sources[input];
			if (source->node == found)
				source->node = -1;
			else if (source->node > found)
				--source->node;
		}
	if (self->output == found)
		self->output = -1;
	else if (self->output > found)
		--self->output;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_SetOutputNode(void *iface, ID2D1TransformNode *node)
{
	struct effect_graph *self = iface;
	const INT32 found = graph_find(self, node);
	if (found < 0)
		return E_INVALIDARG;
	self->output = found;
	return S_OK;
}

/* The graph of a single node: its inputs are the effect's, by their order, and its output is the effect's. */
static HRESULT STDMETHODCALLTYPE graph_SetSingleTransformNode(void *iface, ID2D1TransformNode *node)
{
	struct effect_graph *self = iface;
	UINT32 index, count;
	HRESULT result;
	if (!node)
		return E_INVALIDARG;
	graph_empty(self);
	if (FAILED(result = graph_AddNode(iface, node)))
		return result;
	count = node_input_count((IUnknown *)node);
	for (index = 0; index < count && index < EFFECT_INPUTS; ++index)
		self->nodes[0].sources[index].input = (INT32)index;
	self->output = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_ConnectNode(void *iface, ID2D1TransformNode *from, ID2D1TransformNode *to, UINT32 index)
{
	struct effect_graph *self = iface;
	const INT32 source = graph_find(self, from), target = graph_find(self, to);
	if (source < 0 || target < 0 || index >= EFFECT_INPUTS)
		return E_INVALIDARG;
	self->nodes[target].sources[index].node = source;
	self->nodes[target].sources[index].input = -1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE graph_ConnectToEffectInput(void *iface, UINT32 input, ID2D1TransformNode *node, UINT32 index)
{
	struct effect_graph *self = iface;
	const INT32 target = graph_find(self, node);
	if (target < 0 || index >= EFFECT_INPUTS || (self->effect && input >= self->effect->input_count))
		return E_INVALIDARG;
	self->nodes[target].sources[index].node = -1;
	self->nodes[target].sources[index].input = (INT32)input;
	return S_OK;
}

static void STDMETHODCALLTYPE graph_Clear(void *iface) { graph_empty(iface); }

/* A passthrough graph gives out one of the effect's inputs as it is. */
static HRESULT STDMETHODCALLTYPE graph_SetPassthroughGraph(void *iface, UINT32 input)
{
	struct effect_graph *self = iface;
	if (self->effect && input >= self->effect->input_count)
		return E_INVALIDARG;
	graph_empty(self);
	self->passthrough = (INT32)input;
	return S_OK;
}

static void *graph_table[] = {(void *)graph_QueryInterface, (void *)part_AddRef, (void *)graph_Release, (void *)graph_GetInputCount,
	(void *)graph_SetSingleTransformNode, (void *)graph_AddNode, (void *)graph_RemoveNode, (void *)graph_SetOutputNode, (void *)graph_ConnectNode,
	(void *)graph_ConnectToEffectInput, (void *)graph_Clear, (void *)graph_SetPassthroughGraph};

static HRESULT STDMETHODCALLTYPE node_QueryInterface(void *iface, REFIID riid, void **out)
{
	const struct transform_node *self = iface;
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_ID2D1TransformNode) || same_guid(riid, self->iid) ||
		(same_guid(riid, &IID_ID2D1ConcreteTransform) && (self->iid == &IID_ID2D1BlendTransform || self->iid == &IID_ID2D1BorderTransform))) {
		part_AddRef(iface);
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return no_interface(riid);
}

static ULONG STDMETHODCALLTYPE node_Release(void *iface)
{
	struct transform_node *self = iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		if (self->effect)
			IUnknown_Release((IUnknown *)self->effect);
		FREE(self);
	}
	return (ULONG)refs;
}

static UINT32 STDMETHODCALLTYPE node_GetInputCount(void *iface) { return ((struct transform_node *)iface)->inputs; }
static HRESULT STDMETHODCALLTYPE node_SetOutputBuffer(void *iface, D2D1_BUFFER_PRECISION precision, D2D1_CHANNEL_DEPTH depth) { return S_OK; }
static void STDMETHODCALLTYPE node_SetCached(void *iface, BOOL cached) { ((struct transform_node *)iface)->cached = cached; }
static void STDMETHODCALLTYPE node_SetBlend(void *iface, const D2D1_BLEND_DESCRIPTION *blend) { if (blend) ((struct transform_node *)iface)->blend = *blend; }
static void STDMETHODCALLTYPE node_GetBlend(void *iface, D2D1_BLEND_DESCRIPTION *blend) { *blend = ((struct transform_node *)iface)->blend; }
static void STDMETHODCALLTYPE node_SetExtendX(void *iface, D2D1_EXTEND_MODE mode) { ((struct transform_node *)iface)->extend_x = mode; }
static void STDMETHODCALLTYPE node_SetExtendY(void *iface, D2D1_EXTEND_MODE mode) { ((struct transform_node *)iface)->extend_y = mode; }
static D2D1_EXTEND_MODE STDMETHODCALLTYPE node_GetExtendX(void *iface) { return ((struct transform_node *)iface)->extend_x; }
static D2D1_EXTEND_MODE STDMETHODCALLTYPE node_GetExtendY(void *iface) { return ((struct transform_node *)iface)->extend_y; }
static void STDMETHODCALLTYPE node_SetOffset(void *iface, D2D1_POINT_2L offset) { ((struct transform_node *)iface)->offset = offset; }
static D2D1_POINT_2L *STDMETHODCALLTYPE node_GetOffset(void *iface, D2D1_POINT_2L *offset) { *offset = ((struct transform_node *)iface)->offset; return offset; }
static void STDMETHODCALLTYPE node_SetBounds(void *iface, const D2D1_RECT_L *bounds) { if (bounds) ((struct transform_node *)iface)->bounds = *bounds; }
static void STDMETHODCALLTYPE node_GetBounds(void *iface, D2D1_RECT_L *bounds) { *bounds = ((struct transform_node *)iface)->bounds; }

/* The slots of each kind after IUnknown and GetInputCount: a concrete transform's two, then a blend's or a border's own; an offset's and a
   bounds adjustment's own come straight after GetInputCount. */
static void *blend_node_table[] = {(void *)node_QueryInterface, (void *)part_AddRef, (void *)node_Release, (void *)node_GetInputCount,
	(void *)node_SetOutputBuffer, (void *)node_SetCached, (void *)node_SetBlend, (void *)node_GetBlend};
static void *border_node_table[] = {(void *)node_QueryInterface, (void *)part_AddRef, (void *)node_Release, (void *)node_GetInputCount,
	(void *)node_SetOutputBuffer, (void *)node_SetCached, (void *)node_SetExtendX, (void *)node_SetExtendY, (void *)node_GetExtendX,
	(void *)node_GetExtendY};
static void *offset_node_table[] = {(void *)node_QueryInterface, (void *)part_AddRef, (void *)node_Release, (void *)node_GetInputCount,
	(void *)node_SetOffset, (void *)node_GetOffset};
static void *bounds_node_table[] = {(void *)node_QueryInterface, (void *)part_AddRef, (void *)node_Release, (void *)node_GetInputCount,
	(void *)node_SetBounds, (void *)node_GetBounds};
static void *effect_node_table[] = {(void *)node_QueryInterface, (void *)part_AddRef, (void *)node_Release, (void *)node_GetInputCount};

static HRESULT make_node(void **table, const GUID *iid, UINT32 inputs, void **out)
{
	struct transform_node *node;
	if (!out)
		return E_POINTER;
	if (!(*out = node = ALLOC(sizeof(*node))))
		return E_OUTOFMEMORY;
	node->vtbl = table;
	node->refs = 1;
	node->iid = iid;
	node->inputs = inputs;
	return S_OK;
}

static HRESULT create_effect(IUnknown *factory, IUnknown *device_context, REFCLSID clsid, ID2D1Effect **effect);

/* ID2D1EffectImpl's methods after IUnknown's, by slot: the C declaration in the headers leaves IUnknown's out of its table. */
typedef HRESULT (STDMETHODCALLTYPE *effect_initialize)(IUnknown *, ID2D1EffectContext *, ID2D1TransformGraph *);
typedef HRESULT (STDMETHODCALLTYPE *effect_prepare)(IUnknown *, D2D1_CHANGE_TYPE);

/* The later contexts the headers here lack: the first adds 3D lookup tables, the second color contexts from DXGI spaces and simple profiles. */
static const GUID effect_context1_iid = {0x84ab595a, 0xfc81, 0x4546, {0xba, 0xcd, 0xe8, 0xef, 0x4d, 0x8a, 0xbe, 0x7a}};
static const GUID effect_context2_iid = {0x577ad2a0, 0x9fc7, 0x4dda, {0x8b, 0x18, 0xda, 0xb8, 0x10, 0x14, 0x00, 0x52}};

static HRESULT STDMETHODCALLTYPE effect_context_QueryInterface(void *iface, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_guid(riid, &IID_IUnknown) || same_guid(riid, &IID_ID2D1EffectContext) || same_guid(riid, &effect_context1_iid) ||
		same_guid(riid, &effect_context2_iid)) {
		part_AddRef(iface);
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	if (((struct effect_context *)iface)->device_context && any_guid(riid, context_iids, sizeof(context_iids) / sizeof(*context_iids)))
		return IUnknown_QueryInterface(((struct effect_context *)iface)->device_context, riid, out);
	return no_interface(riid);
}

static ULONG STDMETHODCALLTYPE effect_context_Release(void *iface)
{
	struct effect_context *self = iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		if (self->factory)
			IUnknown_Release(self->factory);
		if (self->device_context)
			IUnknown_Release(self->device_context);
		FREE(self);
	}
	return (ULONG)refs;
}

static void STDMETHODCALLTYPE effect_context_GetDpi(void *iface, FLOAT *x, FLOAT *y) { *x = *y = 96.0f; }

static HRESULT STDMETHODCALLTYPE effect_context_CreateEffect(void *iface, REFCLSID clsid, ID2D1Effect **effect)
{
	return create_effect(((struct effect_context *)iface)->factory, ((struct effect_context *)iface)->device_context, clsid, effect);
}

/* The device is Direct3D 11 at feature level 11.0 or below it: the highest of those asked for that it reaches. */
static HRESULT STDMETHODCALLTYPE effect_context_GetMaximumSupportedFeatureLevel(void *iface, const D3D_FEATURE_LEVEL *levels, UINT32 count,
	D3D_FEATURE_LEVEL *level)
{
	UINT32 index;
	BOOL found = FALSE;
	if (!levels || !level)
		return E_INVALIDARG;
	for (index = 0; index < count; ++index)
		if (levels[index] <= D3D_FEATURE_LEVEL_11_0 && (!found || levels[index] > *level)) {
			*level = levels[index];
			found = TRUE;
		}
	return found ? S_OK : D2DERR_INSUFFICIENT_DEVICE_CAPABILITIES;
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateTransformNodeFromEffect(void *iface, ID2D1Effect *effect, ID2D1TransformNode **node)
{
	HRESULT result;
	if (!effect)
		return E_INVALIDARG;
	if (SUCCEEDED(result = make_node(effect_node_table, &IID_ID2D1TransformNode, ((struct effect *)effect)->input_count, (void **)node))) {
		IUnknown_AddRef((IUnknown *)effect);
		((struct transform_node *)*node)->effect = (struct effect *)effect;
	}
	return result;
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateBlendTransform(void *iface, UINT32 inputs, const D2D1_BLEND_DESCRIPTION *blend,
	ID2D1BlendTransform **out)
{
	HRESULT result;
	if (!blend)
		return E_INVALIDARG;
	if (SUCCEEDED(result = make_node(blend_node_table, &IID_ID2D1BlendTransform, inputs, (void **)out)))
		((struct transform_node *)*out)->blend = *blend;
	return result;
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateBorderTransform(void *iface, D2D1_EXTEND_MODE x, D2D1_EXTEND_MODE y, ID2D1BorderTransform **out)
{
	HRESULT result;
	if (SUCCEEDED(result = make_node(border_node_table, &IID_ID2D1BorderTransform, 1, (void **)out))) {
		((struct transform_node *)*out)->extend_x = x;
		((struct transform_node *)*out)->extend_y = y;
	}
	return result;
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateOffsetTransform(void *iface, D2D1_POINT_2L offset, ID2D1OffsetTransform **out)
{
	HRESULT result;
	if (SUCCEEDED(result = make_node(offset_node_table, &IID_ID2D1OffsetTransform, 1, (void **)out)))
		((struct transform_node *)*out)->offset = offset;
	return result;
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateBoundsAdjustmentTransform(void *iface, const D2D1_RECT_L *bounds, ID2D1BoundsAdjustmentTransform **out)
{
	HRESULT result;
	if (!bounds)
		return E_INVALIDARG;
	if (SUCCEEDED(result = make_node(bounds_node_table, &IID_ID2D1BoundsAdjustmentTransform, 1, (void **)out)))
		((struct transform_node *)*out)->bounds = *bounds;
	return result;
}

/* A shader is kept by its identifier, which the program's transforms name when they draw; pixel shaders are run, the vertex and compute
   shaders only kept. */
static HRESULT STDMETHODCALLTYPE effect_context_LoadShader(void *iface, REFGUID id, const BYTE *code, UINT32 size)
{
	if (!id || !code || !size)
		return E_INVALIDARG;
	return store_shader(id, code, size);
}

static BOOL STDMETHODCALLTYPE effect_context_IsShaderLoaded(void *iface, REFGUID id)
{
	return id && find_shader(id);
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateColorContext(void *iface, D2D1_COLOR_SPACE space, const BYTE *profile, UINT32 size,
	ID2D1ColorContext **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (space == D2D1_COLOR_SPACE_CUSTOM ? !profile || !size : (space != D2D1_COLOR_SPACE_SRGB && space != D2D1_COLOR_SPACE_SCRGB) || profile || size)
		return E_INVALIDARG;
	return make_color_context(((struct effect_context *)iface)->factory, space, profile, size, D2D1_COLOR_CONTEXT_TYPE_ICC,
		space == D2D1_COLOR_SPACE_SRGB ? DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 : space == D2D1_COLOR_SPACE_SCRGB ?
		DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_CUSTOM, out);
}

static HRESULT STDMETHODCALLTYPE effect_context_CheckFeatureSupport(void *iface, D2D1_FEATURE feature, void *data, UINT32 size)
{
	if (!data)
		return E_INVALIDARG;
	memset(data, 0, size);
	return S_OK;
}

static BOOL STDMETHODCALLTYPE effect_context_IsBufferPrecisionSupported(void *iface, D2D1_BUFFER_PRECISION precision)
{
	return precision == D2D1_BUFFER_PRECISION_8BPC_UNORM || precision == D2D1_BUFFER_PRECISION_8BPC_UNORM_SRGB;
}

/* The same color contexts a device context makes, as an effect builds its own for the spaces it converts between. */
static HRESULT STDMETHODCALLTYPE effect_context_CreateColorContextFromDxgiColorSpace(void *iface, DXGI_COLOR_SPACE_TYPE dxgi,
	ID2D1ColorContext1 **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (dxgi == DXGI_COLOR_SPACE_CUSTOM)
		return E_INVALIDARG;
	return make_color_context(((struct effect_context *)iface)->factory, dxgi == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ? D2D1_COLOR_SPACE_SRGB :
		dxgi == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 ? D2D1_COLOR_SPACE_SCRGB : D2D1_COLOR_SPACE_CUSTOM, NULL, 0,
		D2D1_COLOR_CONTEXT_TYPE_DXGI, dxgi, (ID2D1ColorContext **)out);
}

static HRESULT STDMETHODCALLTYPE effect_context_CreateColorContextFromSimpleColorProfile(void *iface, const D2D1_SIMPLE_COLOR_PROFILE *simple,
	ID2D1ColorContext1 **out)
{
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!simple)
		return E_INVALIDARG;
	if (SUCCEEDED(result = make_color_context(((struct effect_context *)iface)->factory, D2D1_COLOR_SPACE_CUSTOM, NULL, 0,
		D2D1_COLOR_CONTEXT_TYPE_SIMPLE, DXGI_COLOR_SPACE_CUSTOM, (ID2D1ColorContext **)out)))
		((struct color_context *)*out)->simple = *simple;
	return result;
}

static HRESULT STDMETHODCALLTYPE effect_context_unimplemented(void *iface)
{
	return unimplemented("ID2D1EffectContext", "resource textures, vertex buffers, lookup tables and color contexts from files");
}

static void *effect_context_table[] = {(void *)effect_context_QueryInterface, (void *)part_AddRef, (void *)effect_context_Release,
	(void *)effect_context_GetDpi, (void *)effect_context_CreateEffect, (void *)effect_context_GetMaximumSupportedFeatureLevel,
	(void *)effect_context_CreateTransformNodeFromEffect, (void *)effect_context_CreateBlendTransform, (void *)effect_context_CreateBorderTransform,
	(void *)effect_context_CreateOffsetTransform, (void *)effect_context_CreateBoundsAdjustmentTransform, (void *)effect_context_LoadShader,
	(void *)effect_context_LoadShader, (void *)effect_context_LoadShader, (void *)effect_context_IsShaderLoaded,
	(void *)effect_context_unimplemented, (void *)effect_context_unimplemented, (void *)effect_context_unimplemented,
	(void *)effect_context_unimplemented, (void *)effect_context_CreateColorContext, (void *)effect_context_unimplemented,
	(void *)effect_context_unimplemented, (void *)effect_context_CheckFeatureSupport, (void *)effect_context_IsBufferPrecisionSupported,
	(void *)effect_context_unimplemented, (void *)effect_context_CreateColorContextFromDxgiColorSpace,
	(void *)effect_context_CreateColorContextFromSimpleColorProfile};

static void effect_parts_release(struct effect *self)
{
	if (self->graph) {
		/* The nodes go with the effect, as they may hold the program's object, which may hold the graph. */
		self->graph->effect = NULL;
		graph_empty(self->graph);
		graph_Release(self->graph);
	}
	if (self->context)
		effect_context_Release(self->context);
}

/* A program's own effect: its object is made and initialized with a context and a graph of its own, as Direct2D does before the effect is
   handed out; the system's effects are made as they are. */
static HRESULT create_effect(IUnknown *factory, IUnknown *device_context, REFCLSID clsid, ID2D1Effect **effect)
{
	const struct registered_effect *registered;
	struct effect *made;
	IUnknown *impl = NULL;
	IUnknown *init = NULL;
	HRESULT result;
	if (!effect)
		return E_POINTER;
	*effect = NULL;
	if (!clsid)
		return E_INVALIDARG;
	lock_registered();
	registered = find_registered(clsid);
	LeaveCriticalSection(&registered_lock);
	{
		/* RAVEN_TRACE_DWRITE names the effects a program creates, as the trace names what is not implemented. */
		static const char digits[] = "0123456789abcdef";
		char text[80] = "d2d1: CreateEffect ";
		const BYTE *bytes = (const BYTE *)clsid;
		size_t at = 19, index;
		for (index = 0; index < 16; ++index) {
			text[at++] = digits[bytes[index] >> 4];
			text[at++] = digits[bytes[index] & 15];
		}
		text[at++] = registered ? '+' : '-';
		text[at] = 0;
		RavenTrace(text);
	}
	if (!registered && !system_effect(clsid))
		return D2DERR_EFFECT_IS_NOT_REGISTERED;
	/* A program's own effect starts with the object its factory makes. */
	if (registered && FAILED(result = registered->factory(&impl)))
		return result;
	if (FAILED(result = make_effect(factory, effect))) {
		if (impl)
			IUnknown_Release(impl);
		return result;
	}
	made = (struct effect *)*effect;
	made->clsid = *clsid;
	made->impl = impl;
	made->registered = registered;
	if (!registered) {
		made->input_count = system_input_count(clsid);
		return S_OK;
	}
	made->input_count = registered->input_count;
	if (!(made->graph = ALLOC(sizeof(*made->graph))) || !(made->context = ALLOC(sizeof(*made->context)))) {
		object_Release(made);
		*effect = NULL;
		return E_OUTOFMEMORY;
	}
	made->graph->vtbl = graph_table;
	made->graph->refs = 1;
	made->graph->effect = made;
	made->graph->passthrough = -1;
	made->graph->output = -1;
	made->context->vtbl = effect_context_table;
	made->context->refs = 1;
	made->context->factory = factory;
	if (factory)
		IUnknown_AddRef(factory);
	if ((made->context->device_context = device_context))
		IUnknown_AddRef(device_context);
	if (FAILED(result = IUnknown_QueryInterface(impl, &IID_ID2D1EffectImpl, (void **)&init)) ||
		FAILED(result = ((effect_initialize)(*(void ***)init)[3])(init, (ID2D1EffectContext *)made->context, (ID2D1TransformGraph *)made->graph))) {
		if (init)
			IUnknown_Release(init);
		object_Release(made);
		*effect = NULL;
		return result;
	}
	IUnknown_Release(init);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE context_CreateEffect(void *iface, REFCLSID clsid, ID2D1Effect **effect)
{
	return create_effect(target_of(iface)->factory, (IUnknown *)iface, clsid, effect);
}

static void effect_prepare_once(struct effect *effect);

/* The input an effect's output is, when its graph passes one through: a program's own effect is first asked to prepare. */
static ID2D1Image *effect_drawn_input(struct effect *effect)
{
	effect_prepare_once(effect);
	if (effect->graph && effect->graph->passthrough >= 0 && (UINT32)effect->graph->passthrough < EFFECT_INPUTS)
		return effect->inputs[effect->graph->passthrough];
	return NULL;
}

/* The image an effect gives out, when the image is one: an effect's output reaches back to its effect while the effect lives. */
static struct effect *effect_of_image(ID2D1Image *image)
{
	struct effect_image *output = (struct effect_image *)image;
	if (!image)
		return NULL;
	/* The effect itself stands for its output, as an effect answers for ID2D1Image. */
	if (effect_table && *(void ***)image == effect_table)
		return (struct effect *)image;
	return effect_image_table && output->base.vtbl == effect_image_table ? output->effect : NULL;
}

/* ---- drawing what an effect gives ----
 * An image is rendered over a rectangle of its own space, in pixels, into four floats a pixel, red, green, blue and alpha premultiplied,
 * the form Direct2D's effects pass between them. A bitmap gives its pixels, an effect what its graph or, for a system effect, its own
 * step makes of its inputs: a draw transform runs its pixel shader over the inputs it asks for (shader_run.c), the transforms the
 * context makes are done here. Each asks its inputs only for the pixels it needs, as Direct2D asks a transform which input rectangles an
 * output rectangle reads. */
#define INFINITE_LEFT ((INT32)0x80000000)
#define INFINITE_RIGHT ((INT32)0x7fffffff)
/* The most pixels one step holds, sixteen bytes each: more than any screen shows. */
enum { RENDER_PIXELS = 4096 * 4096 / 2, RENDER_DEPTH = 256 };

static const D2D1_RECT_L nothing = {0, 0, 0, 0};
static const D2D1_RECT_L everything = {INFINITE_LEFT, INFINITE_LEFT, INFINITE_RIGHT, INFINITE_RIGHT};

static BOOL rect_empty(const D2D1_RECT_L *r) { return r->right <= r->left || r->bottom <= r->top; }

static D2D1_RECT_L rect_intersect(const D2D1_RECT_L *a, const D2D1_RECT_L *b)
{
	D2D1_RECT_L r = {max(a->left, b->left), max(a->top, b->top), min(a->right, b->right), min(a->bottom, b->bottom)};
	return rect_empty(&r) ? nothing : r;
}

static D2D1_RECT_L rect_union(const D2D1_RECT_L *a, const D2D1_RECT_L *b)
{
	D2D1_RECT_L r = {min(a->left, b->left), min(a->top, b->top), max(a->right, b->right), max(a->bottom, b->bottom)};
	if (rect_empty(a))
		return *b;
	return rect_empty(b) ? *a : r;
}

/* Moved by a distance, an infinite edge staying where it is. */
static LONG edge_moved(LONG edge, LONG by)
{
	const INT64 moved = (INT64)edge + by;
	if (edge == INFINITE_LEFT || edge == INFINITE_RIGHT)
		return edge;
	return moved < INFINITE_LEFT ? INFINITE_LEFT : moved > INFINITE_RIGHT ? INFINITE_RIGHT : (LONG)moved;
}

static D2D1_RECT_L rect_moved(const D2D1_RECT_L *r, LONG x, LONG y)
{
	D2D1_RECT_L moved = {edge_moved(r->left, x), edge_moved(r->top, y), edge_moved(r->right, x), edge_moved(r->bottom, y)};
	return moved;
}

static UINT32 rect_width(const D2D1_RECT_L *r) { return (UINT32)(r->right - r->left); }
static UINT32 rect_height(const D2D1_RECT_L *r) { return (UINT32)(r->bottom - r->top); }

/* An area small enough to hold, cut from its right and bottom when it is not. */
static D2D1_RECT_L rect_held(D2D1_RECT_L r)
{
	if (rect_empty(&r))
		return nothing;
	if ((INT64)r.right - r.left > 16384)
		r.right = r.left + 16384;
	if ((INT64)r.bottom - r.top > 16384)
		r.bottom = r.top + 16384;
	while ((UINT64)rect_width(&r) * rect_height(&r) > RENDER_PIXELS)
		r.bottom = r.top + rect_height(&r) / 2;
	return r;
}

/* A coordinate as a whole pixel edge, rounded down or up; one past what a LONG holds is an infinite edge. */
static LONG float_edge(float value, BOOL up)
{
	LONG edge;
	if (!(value > -2147483520.0f))
		return INFINITE_LEFT;
	if (value >= 2147483520.0f)
		return INFINITE_RIGHT;
	edge = (LONG)value;
	if (up && (float)edge < value)
		++edge;
	else if (!up && (float)edge > value)
		--edge;
	return edge;
}

static float *plane_alloc(const D2D1_RECT_L *r) { return ALLOC((size_t)rect_width(r) * rect_height(r) * 4 * sizeof(float)); }

/* Copies what lies in both from one area's pixels into another's. */
static void plane_copy(const float *from, const D2D1_RECT_L *from_rect, float *to, const D2D1_RECT_L *to_rect)
{
	const D2D1_RECT_L both = rect_intersect(from_rect, to_rect);
	UINT32 row;
	for (row = 0; !rect_empty(&both) && row < rect_height(&both); ++row)
		memcpy(to + (((size_t)(both.top - to_rect->top + row) * rect_width(to_rect)) + (both.left - to_rect->left)) * 4,
			from + (((size_t)(both.top - from_rect->top + row) * rect_width(from_rect)) + (both.left - from_rect->left)) * 4,
			(size_t)rect_width(&both) * 4 * sizeof(float));
}

/* Where an image to render comes from: an image, or a node of a graph whose effect's inputs are `outer`. */
struct link {
	ID2D1Image *image;
	struct effect_graph *graph;
	INT32 node;
	const struct link *outer;
	UINT32 outer_count;
};

static BOOL link_bounds(const struct link *link, D2D1_RECT_L *bounds, int depth);
static void link_render(const struct link *link, const D2D1_RECT_L *area, float *out, int depth);
static void effect_render(struct effect *effect, const struct link *inputs, UINT32 count, const D2D1_RECT_L *area, float *out, int depth);
static BOOL effect_bounds(struct effect *effect, const struct link *inputs, UINT32 count, D2D1_RECT_L *bounds, int depth);

/* The links of an effect's own inputs. */
static UINT32 effect_links(struct effect *effect, struct link *links)
{
	UINT32 index, count = min(effect->input_count, EFFECT_INPUTS);
	for (index = 0; index < count; ++index) {
		memset(&links[index], 0, sizeof(*links));
		links[index].image = effect->inputs[index];
	}
	return count;
}

/* The link of a node's input, which is unset when nothing was joined to it. */
static BOOL node_link(struct effect_graph *graph, INT32 node, UINT32 input, const struct link *outer, UINT32 outer_count, struct link *link)
{
	const struct node_source *source = &graph->nodes[node].sources[input];
	memset(link, 0, sizeof(*link));
	if (source->node >= 0 && (UINT32)source->node < graph->node_count) {
		link->graph = graph;
		link->node = source->node;
		link->outer = outer;
		link->outer_count = outer_count;
		return TRUE;
	}
	if (source->input >= 0 && (UINT32)source->input < outer_count) {
		*link = outer[source->input];
		return TRUE;
	}
	return FALSE;
}

/* A program's own effect is asked to prepare before it is drawn, after anything about it changed. */
static void effect_prepare_once(struct effect *effect)
{
	IUnknown *init = NULL;
	if (effect->impl && !effect->prepared && SUCCEEDED(IUnknown_QueryInterface(effect->impl, &IID_ID2D1EffectImpl, (void **)&init))) {
		effect->prepared = TRUE;
		((effect_prepare)(*(void ***)init)[4])(init, D2D1_CHANGE_TYPE_PROPERTIES);
		IUnknown_Release(init);
	}
}

static BOOL image_bounds(ID2D1Image *image, D2D1_RECT_L *bounds, int depth)
{
	ID2D1Bitmap *bitmap;
	struct effect *effect;
	*bounds = nothing;
	if (!image || depth > RENDER_DEPTH)
		return FALSE;
	if (command_list_of(image) && command_list_of(image)->bitmap) {
		*bounds = list_drawn(command_list_of(image));
		return TRUE;
	}
	if ((bitmap = image_bitmap(image))) {
		bounds->right = (LONG)((struct bitmap *)bitmap)->pixels.width;
		bounds->bottom = (LONG)((struct bitmap *)bitmap)->pixels.height;
		object_Release(bitmap);
		return TRUE;
	}
	if ((effect = effect_of_image(image))) {
		struct link links[EFFECT_INPUTS];
		const UINT32 count = effect_links(effect, links);
		return effect_bounds(effect, links, count, bounds, depth + 1);
	}
	return FALSE;
}

/* A bitmap's pixels as floats, premultiplied whatever the bitmap keeps. */
static void bitmap_render(struct bitmap *bitmap, const D2D1_RECT_L *area, float *out)
{
	const D2D1_RECT_L whole = {0, 0, (LONG)bitmap->pixels.width, (LONG)bitmap->pixels.height};
	const D2D1_RECT_L read = rect_intersect(area, &whole);
	const BOOL straight = bitmap->format.alphaMode == D2D1_ALPHA_MODE_STRAIGHT, opaque = bitmap->format.alphaMode == D2D1_ALPHA_MODE_IGNORE;
	BYTE *pixels;
	UINT32 row, column;
	if (rect_empty(&read) || !(pixels = ALLOC_UNSET((size_t)rect_width(&read) * rect_height(&read) * 4)))
		return;
	if (bitmap->dxgi) {
		const RECT wanted = {read.left, read.top, read.right, read.bottom};
		read_texture(bitmap, &wanted);
	}
	share_in(bitmap);
	canvas_pixels(bitmap->surface, read.left, read.top, rect_width(&read), rect_height(&read), pixels, rect_width(&read) * 4, 0);
	for (row = 0; row < rect_height(&read); ++row)
		for (column = 0; column < rect_width(&read); ++column) {
			const BYTE *from = pixels + ((size_t)row * rect_width(&read) + column) * 4;
			float *to = out + (((size_t)(read.top - area->top + row) * rect_width(area)) + (read.left - area->left + column)) * 4;
			const float alpha = opaque ? 1.0f : from[3] / 255.0f, scale = straight ? alpha / 255.0f : 1.0f / 255.0f;
			to[0] = from[2] * scale;
			to[1] = from[1] * scale;
			to[2] = from[0] * scale;
			to[3] = alpha;
		}
	FREE(pixels);
}

static void image_render(ID2D1Image *image, const D2D1_RECT_L *area, float *out, int depth)
{
	ID2D1Bitmap *bitmap;
	struct effect *effect;
	if (!image || depth > RENDER_DEPTH)
		return;
	if ((bitmap = image_bitmap(image))) {
		bitmap_render((struct bitmap *)bitmap, area, out);
		object_Release(bitmap);
	} else if ((effect = effect_of_image(image))) {
		struct link links[EFFECT_INPUTS];
		const UINT32 count = effect_links(effect, links);
		effect_render(effect, links, count, area, out, depth + 1);
	} else if (!command_list_of(image))
		unimplemented("ID2D1Effect", "an input that is neither a bitmap nor an effect's output");
}

static BOOL node_bounds(struct effect_graph *graph, INT32 index, const struct link *outer, UINT32 outer_count, D2D1_RECT_L *bounds, int depth)
{
	struct graph_node *node = &graph->nodes[index];
	D2D1_RECT_L inputs[EFFECT_INPUTS], opaque[EFFECT_INPUTS], output_opaque;
	struct link links[EFFECT_INPUTS];
	UINT32 input, count = min(node_input_count(node->node), EFFECT_INPUTS);
	*bounds = nothing;
	if (depth > RENDER_DEPTH)
		return FALSE;
	for (input = 0; input < count; ++input) {
		inputs[input] = opaque[input] = nothing;
		if (node_link(graph, index, input, outer, outer_count, &links[input]))
			link_bounds(&links[input], &inputs[input], depth + 1);
	}
	switch (node->kind) {
	case NODE_DRAW:
		return SUCCEEDED(((map_inputs_function)(*(void ***)node->transform)[TRANSFORM_MAP_INPUTS])(node->transform, inputs, opaque, count, bounds,
			&output_opaque));
	case NODE_EFFECT: {
		struct transform_node *made = (struct transform_node *)node->node;
		return made->effect && effect_bounds(made->effect, links, count, bounds, depth + 1);
	}
	case NODE_OFFSET: {
		const struct transform_node *made = (struct transform_node *)node->node;
		*bounds = count ? rect_moved(&inputs[0], made->offset.x, made->offset.y) : nothing;
		return TRUE;
	}
	case NODE_BOUNDS:
		*bounds = ((struct transform_node *)node->node)->bounds;
		return TRUE;
	case NODE_BLEND:
		for (input = 0; input < count; ++input)
			*bounds = rect_union(bounds, &inputs[input]);
		return TRUE;
	case NODE_BORDER:
		*bounds = everything;
		return TRUE;
	default:
		return FALSE;
	}
}

/* Direct3D's blend of a source onto a destination, both premultiplied, with the factors and operations a blend transform gives. */
static float blend_factor(D2D1_BLEND factor, const float *source, const float *destination, const float *constant, int channel)
{
	switch (factor) {
	case D2D1_BLEND_ZERO: return 0;
	case D2D1_BLEND_ONE: return 1;
	case D2D1_BLEND_SRC_COLOR: return source[channel];
	case D2D1_BLEND_INV_SRC_COLOR: return 1 - source[channel];
	case D2D1_BLEND_SRC_ALPHA: return source[3];
	case D2D1_BLEND_INV_SRC_ALPHA: return 1 - source[3];
	case D2D1_BLEND_DEST_ALPHA: return destination[3];
	case D2D1_BLEND_INV_DEST_ALPHA: return 1 - destination[3];
	case D2D1_BLEND_DEST_COLOR: return destination[channel];
	case D2D1_BLEND_INV_DEST_COLOR: return 1 - destination[channel];
	case D2D1_BLEND_SRC_ALPHA_SAT: return channel == 3 ? 1 : min(source[3], 1 - destination[3]);
	case D2D1_BLEND_BLEND_FACTOR: return constant[channel];
	case D2D1_BLEND_INV_BLEND_FACTOR: return 1 - constant[channel];
	default: return 1;
	}
}

static float blend_operation(D2D1_BLEND_OPERATION operation, float source, float destination)
{
	switch (operation) {
	case D2D1_BLEND_OPERATION_SUBTRACT: return source - destination;
	case D2D1_BLEND_OPERATION_REV_SUBTRACT: return destination - source;
	case D2D1_BLEND_OPERATION_MIN: return min(source, destination);
	case D2D1_BLEND_OPERATION_MAX: return max(source, destination);
	default: return source + destination;
	}
}

static void blend_pixels(const D2D1_BLEND_DESCRIPTION *blend, const float *source, float *destination, size_t count)
{
	size_t at;
	int channel;
	for (at = 0; at < count; ++at, source += 4, destination += 4) {
		float result[4];
		for (channel = 0; channel < 4; ++channel) {
			const BOOL alpha = channel == 3;
			const float s = source[channel] * blend_factor(alpha ? blend->sourceBlendAlpha : blend->sourceBlend, source, destination,
				blend->blendFactor, channel);
			const float d = destination[channel] * blend_factor(alpha ? blend->destinationBlendAlpha : blend->destinationBlend, source,
				destination, blend->blendFactor, channel);
			result[channel] = blend_operation(alpha ? blend->blendOperationAlpha : blend->blendOperation, s, d);
		}
		memcpy(destination, result, sizeof(result));
	}
}

/* A draw transform: it says which rectangle of each input the area reads, those are rendered, and its pixel shader runs over them. */
static void draw_node_render(struct effect_graph *graph, INT32 index, const struct link *outer, UINT32 outer_count, const D2D1_RECT_L *area,
	float *out, int depth)
{
	struct graph_node *node = &graph->nodes[index];
	const struct stored_shader *shader = node->info->shaded ? find_shader(&node->info->shader) : NULL;
	struct shader_image images[SHADER_INPUTS];
	D2D1_RECT_L bounds, drawn, wanted[EFFECT_INPUTS];
	float *pixels[SHADER_INPUTS] = {0}, *result;
	UINT32 input, count = min(node_input_count(node->node), SHADER_INPUTS);
	if (!shader) {
		unimplemented("ID2D1DrawTransform", "drawing without a loaded pixel shader");
		return;
	}
	/* The transform is told what its inputs cover before it is asked what it needs, as Direct2D asks in that order. */
	if (!node_bounds(graph, index, outer, outer_count, &bounds, depth))
		return;
	drawn = rect_held(rect_intersect(area, &bounds));
	if (rect_empty(&drawn))
		return;
	for (input = 0; input < count; ++input)
		wanted[input] = nothing;
	/* A transform without inputs is not asked what it needs, as Direct2D does not ask it: paint.net's generators leave it unimplemented. */
	if (count && FAILED(((map_output_function)(*(void ***)node->transform)[TRANSFORM_MAP_OUTPUT])(node->transform, &drawn, wanted, count)))
		return;
	for (input = 0; input < count; ++input) {
		struct link link;
		D2D1_RECT_L covered = nothing;
		memset(&images[input], 0, sizeof(images[input]));
		images[input].filter = node->info->filters[input];
		if (!node_link(graph, index, input, outer, outer_count, &link))
			continue;
		link_bounds(&link, &covered, depth + 1);
		wanted[input] = rect_held(rect_intersect(&wanted[input], &covered));
		images[input].left = wanted[input].left;
		images[input].top = wanted[input].top;
		if (rect_empty(&wanted[input]) || !(pixels[input] = plane_alloc(&wanted[input])))
			continue;
		link_render(&link, &wanted[input], pixels[input], depth + 1);
		images[input].pixels = pixels[input];
		images[input].width = rect_width(&wanted[input]);
		images[input].height = rect_height(&wanted[input]);
	}
	{
		struct draw_info *info = node->info;
		const size_t floats = (size_t)rect_width(&drawn) * rect_height(&drawn) * 4;
		struct kept_drawing *kept = NULL;
		UINT32 slot;
		/* The drawing kept for this area, if one is: it is what would be drawn while the shader and its constants are the same. */
		for (slot = 0; !count && slot < KEPT_DRAWINGS && !kept; ++slot)
			if (info->kept[slot].pixels && !memcmp(&info->kept[slot].area, &drawn, sizeof(drawn)))
				kept = &info->kept[slot];
		if (kept && !memcmp(&kept->shader, &info->shader, sizeof(GUID)) && kept->size == info->constant_size &&
			(!info->constant_size || !memcmp(kept->constants, info->constants, info->constant_size))) {
			plane_copy(kept->pixels, &drawn, out, area);
		} else if ((result = ALLOC_UNSET(floats * sizeof(float)))) {
			const BOOL ran = SUCCEEDED(shader_run(shader->code, shader->size, info->constants, info->constant_size, images, count, drawn.left,
				drawn.top, rect_width(&drawn), rect_height(&drawn), result, NULL));
			if (ran)
				plane_copy(result, &drawn, out, area);
			else
				unimplemented("ID2D1DrawTransform", "drawing where no Direct3D 11 device runs its pixel shader");
			/* The area's own place is drawn over; a new area takes the place of the oldest. */
			if (!count && !kept)
				kept = &info->kept[info->kept_next++ % KEPT_DRAWINGS];
			if (kept) {
				FREE(kept->pixels);
				FREE(kept->bytes);
				FREE(kept->constants);
				kept->pixels = NULL;
				kept->bytes = NULL;
				kept->constants = NULL;
			}
			if (ran && kept && (!info->constant_size || (kept->constants = ALLOC_UNSET(info->constant_size)))) {
				if (info->constant_size)
					memcpy(kept->constants, info->constants, info->constant_size);
				kept->size = info->constant_size;
				kept->shader = info->shader;
				kept->area = drawn;
				kept->pixels = result;
			} else
				FREE(result);
		}
	}
	for (input = 0; input < count; ++input)
		FREE(pixels[input]);
}

/* A border transform repeats its input's edge pixels, its tiles or their mirror images beyond the input, as its extend modes say. */
static LONG border_coordinate(LONG at, LONG start, LONG end, D2D1_EXTEND_MODE mode)
{
	const LONG size = end - start;
	LONG offset = at - start;
	if (mode == D2D1_EXTEND_MODE_WRAP) {
		offset %= size;
		return start + (offset < 0 ? offset + size : offset);
	}
	if (mode == D2D1_EXTEND_MODE_MIRROR) {
		offset %= 2 * size;
		if (offset < 0)
			offset += 2 * size;
		return start + (offset < size ? offset : 2 * size - 1 - offset);
	}
	return at < start ? start : at >= end ? end - 1 : at;
}

static void border_render(D2D1_EXTEND_MODE extend_x, D2D1_EXTEND_MODE extend_y, const D2D1_RECT_L *tile, const struct link *link,
	const D2D1_RECT_L *area, float *out, int depth)
{
	D2D1_RECT_L covered, source;
	float *pixels;
	LONG x, y;
	if (!link_bounds(link, &covered, depth) || rect_empty(&covered))
		return;
	if (tile)
		covered = *tile;
	/* Tiles and mirror images repeat the whole input; edges only the input's pixels nearest the area. */
	if (extend_x == D2D1_EXTEND_MODE_CLAMP && extend_y == D2D1_EXTEND_MODE_CLAMP) {
		source.left = max(min(area->left, covered.right - 1), covered.left);
		source.top = max(min(area->top, covered.bottom - 1), covered.top);
		source.right = min(max(area->right, covered.left + 1), covered.right);
		source.bottom = min(max(area->bottom, covered.top + 1), covered.bottom);
	} else
		source = covered;
	if ((UINT64)rect_width(&source) * rect_height(&source) > RENDER_PIXELS || rect_empty(&source) || !(pixels = plane_alloc(&source)))
		return;
	link_render(link, &source, pixels, depth);
	for (y = area->top; y < area->bottom; ++y)
		for (x = area->left; x < area->right; ++x) {
			const LONG sx = border_coordinate(x, source.left, source.right, extend_x);
			const LONG sy = border_coordinate(y, source.top, source.bottom, extend_y);
			memcpy(out + (((size_t)(y - area->top) * rect_width(area)) + (x - area->left)) * 4,
				pixels + (((size_t)(sy - source.top) * rect_width(&source)) + (sx - source.left)) * 4, 4 * sizeof(float));
		}
	FREE(pixels);
}

static void node_render(struct effect_graph *graph, INT32 index, const struct link *outer, UINT32 outer_count, const D2D1_RECT_L *area,
	float *out, int depth)
{
	struct graph_node *node = &graph->nodes[index];
	struct transform_node *made = (struct transform_node *)node->node;
	struct link links[EFFECT_INPUTS];
	UINT32 input, count = min(node_input_count(node->node), EFFECT_INPUTS);
	BOOL linked[EFFECT_INPUTS];
	if (depth > RENDER_DEPTH)
		return;
	for (input = 0; input < count; ++input)
		linked[input] = node_link(graph, index, input, outer, outer_count, &links[input]);
	switch (node->kind) {
	case NODE_DRAW:
		draw_node_render(graph, index, outer, outer_count, area, out, depth + 1);
		break;
	case NODE_EFFECT:
		if (made->effect)
			effect_render(made->effect, links, count, area, out, depth + 1);
		break;
	case NODE_OFFSET:
		if (count && linked[0]) {
			const D2D1_RECT_L moved = rect_moved(area, -made->offset.x, -made->offset.y);
			link_render(&links[0], &moved, out, depth + 1);
		}
		break;
	case NODE_BOUNDS:
		if (count && linked[0]) {
			const D2D1_RECT_L kept = rect_intersect(area, &made->bounds);
			float *pixels;
			if (!rect_empty(&kept) && (pixels = plane_alloc(&kept))) {
				link_render(&links[0], &kept, pixels, depth + 1);
				plane_copy(pixels, &kept, out, area);
				FREE(pixels);
			}
		}
		break;
	case NODE_BLEND: {
		float *pixels = plane_alloc(area);
		for (input = 0; pixels && input < count; ++input) {
			if (!linked[input])
				continue;
			memset(pixels, 0, (size_t)rect_width(area) * rect_height(area) * 4 * sizeof(float));
			link_render(&links[input], area, pixels, depth + 1);
			blend_pixels(&made->blend, pixels, out, (size_t)rect_width(area) * rect_height(area));
		}
		FREE(pixels);
		break;
	}
	case NODE_BORDER:
		if (count && linked[0])
			border_render(made->extend_x, made->extend_y, NULL, &links[0], area, out, depth + 1);
		break;
	default:
		break;
	}
}

static BOOL link_bounds(const struct link *link, D2D1_RECT_L *bounds, int depth)
{
	if (link->image)
		return image_bounds(link->image, bounds, depth);
	if (link->graph && link->node >= 0 && (UINT32)link->node < link->graph->node_count)
		return node_bounds(link->graph, link->node, link->outer, link->outer_count, bounds, depth);
	*bounds = nothing;
	return FALSE;
}

static void link_render(const struct link *link, const D2D1_RECT_L *area, float *out, int depth)
{
	if (rect_empty(area))
		return;
	if (link->image)
		image_render(link->image, area, out, depth);
	else if (link->graph && link->node >= 0 && (UINT32)link->node < link->graph->node_count)
		node_render(link->graph, link->node, link->outer, link->outer_count, area, out, depth);
}

/* ---- the system effects done here ----
 * Each works on its input's pixels in place. Those that change colors work on them unpremultiplied, as Direct2D's own do. */
static float fpow(float x, float y);
static float fexp(float x);
void WINAPI D2D1SinCos(FLOAT angle, FLOAT *s, FLOAT *c);

/* Properties of system effects the headers here leave out, by their documented indices and values. */
enum {
	COLOR_MANAGEMENT_SOURCE = 0, COLOR_MANAGEMENT_DESTINATION = 2, COLOR_MANAGEMENT_ALPHA_MODE = 4,
	COLOR_MANAGEMENT_PREMULTIPLIED = 1, COLOR_MANAGEMENT_STRAIGHT = 2,
	WHITE_LEVEL_INPUT = 0, WHITE_LEVEL_OUTPUT = 1
};

/* A property's value as the effect keeps it, or FALSE when it was not set. */
static BOOL effect_property(struct effect *effect, UINT32 index, void *data, UINT32 size)
{
	const struct effect_value *value = effect_value_at(effect, index);
	if (!value || value->size < size)
		return FALSE;
	memcpy(data, value->data, size);
	return TRUE;
}

/* What a color context says of its values: the curve of each channel, from the value stored to light and back, and the colorants,
 * which place its red, green and blue in the profile connection space. sRGB and scRGB, the DXGI spaces and the simple profiles say it
 * outright; a profile is read for the tags a display profile of the matrix and curve kind has (ICC.1, clause 8.3): the colorants, and
 * for each channel a curve that is linear, a gamma, a table or a parametric function. A profile of any other kind is taken as sRGB. */
enum { CURVE_OF_SRGB, CURVE_OF_LIGHT, CURVE_OF_GAMMA, CURVE_OF_FUNCTION, CURVE_OF_TABLE };

struct channel_curve {
	int kind;
	UINT32 function, entries;
	/* The parameters of a parametric curve in the order the profile gives them: g, a, b, c, d, e, f. */
	float g, a, b, c, d, e, f;
	const BYTE *table;
};

struct color_model {
	struct channel_curve curves[3];
	/* A column for each of red, green and blue. */
	float colorants[9];
};

static const float srgb_colorants[9] = {0.4360f, 0.3851f, 0.1431f, 0.2225f, 0.7169f, 0.0606f, 0.0139f, 0.0971f, 0.7141f};

static UINT32 profile_u32(const BYTE *at)
{
	return (UINT32)at[0] << 24 | (UINT32)at[1] << 16 | (UINT32)at[2] << 8 | at[3];
}

static float profile_fixed(const BYTE *at)
{
	return (float)(INT32)profile_u32(at) / 65536.0f;
}

/* The element a tag of the profile names, or NULL when the profile has none that fits in it. */
static const BYTE *profile_tag(const BYTE *profile, UINT32 size, const char *name, UINT32 *length)
{
	UINT32 count, index;
	if (size < 132)
		return NULL;
	count = profile_u32(profile + 128);
	for (index = 0; index < count && 132 + (index + 1) * 12 <= size; ++index) {
		const BYTE *entry = profile + 132 + index * 12;
		const UINT32 at = profile_u32(entry + 4), bytes = profile_u32(entry + 8);
		if (memcmp(entry, name, 4))
			continue;
		if (at > size || bytes > size - at)
			return NULL;
		*length = bytes;
		return profile + at;
	}
	return NULL;
}

static BOOL profile_curve(const BYTE *profile, UINT32 size, const char *name, struct channel_curve *curve)
{
	static const UINT32 parameters[5] = {1, 3, 4, 5, 7};
	UINT32 length = 0, index;
	const BYTE *element = profile_tag(profile, size, name, &length);
	float *values = &curve->g;
	memset(curve, 0, sizeof(*curve));
	if (!element || length < 12)
		return FALSE;
	if (!memcmp(element, "curv", 4)) {
		const UINT32 entries = profile_u32(element + 8);
		if (entries > (length - 12) / 2)
			return FALSE;
		if (!entries)
			curve->kind = CURVE_OF_LIGHT;
		else if (entries == 1) {
			curve->kind = CURVE_OF_GAMMA;
			curve->g = (float)(element[12] << 8 | element[13]) / 256.0f;
		} else {
			curve->kind = CURVE_OF_TABLE;
			curve->entries = entries;
			curve->table = element + 12;
		}
		return curve->kind != CURVE_OF_GAMMA || curve->g > 0;
	}
	if (memcmp(element, "para", 4))
		return FALSE;
	curve->kind = CURVE_OF_FUNCTION;
	curve->function = (UINT32)(element[8] << 8 | element[9]);
	if (curve->function > 4 || length < 12 + parameters[curve->function] * 4)
		return FALSE;
	curve->a = 1;
	for (index = 0; index < parameters[curve->function]; ++index)
		values[index] = profile_fixed(element + 12 + index * 4);
	if (curve->function < 3)
		curve->c = curve->function == 2 ? curve->c : 0;
	return curve->g > 0 && curve->a != 0 && (curve->function < 3 || curve->c != 0);
}

static void color_model_of(IUnknown *context, struct color_model *model)
{
	const struct color_context *color = (const struct color_context *)context;
	static const char *const curves[3] = {"rTRC", "gTRC", "bTRC"}, *const colorants[3] = {"rXYZ", "gXYZ", "bXYZ"};
	struct color_model read;
	int channel, row;
	memset(model, 0, sizeof(*model));
	memcpy(model->colorants, srgb_colorants, sizeof(srgb_colorants));
	if (!color || color->space == D2D1_COLOR_SPACE_SRGB)
		return;
	if (color->space == D2D1_COLOR_SPACE_SCRGB || (color->type == D2D1_COLOR_CONTEXT_TYPE_DXGI &&
		color->dxgi == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709) || (color->type == D2D1_COLOR_CONTEXT_TYPE_SIMPLE &&
		color->simple.gamma == D2D1_GAMMA1_G10)) {
		for (channel = 0; channel < 3; ++channel)
			model->curves[channel].kind = CURVE_OF_LIGHT;
		return;
	}
	if (color->type != D2D1_COLOR_CONTEXT_TYPE_ICC || !color->profile || color->size < 132 || memcmp(color->profile + 16, "RGB ", 4) ||
		memcmp(color->profile + 20, "XYZ ", 4))
		return;
	read = *model;
	for (channel = 0; channel < 3; ++channel) {
		UINT32 length = 0;
		const BYTE *colorant = profile_tag(color->profile, color->size, colorants[channel], &length);
		if (!colorant || length < 20 || !profile_curve(color->profile, color->size, curves[channel], &read.curves[channel]))
			return;
		for (row = 0; row < 3; ++row)
			read.colorants[row * 3 + channel] = profile_fixed(colorant + 8 + row * 4);
	}
	*model = read;
}

/* A stored value as light. Values below zero, which the extended spaces hold, mirror those above it. */
static float curve_light(const struct channel_curve *curve, float value)
{
	const float v = value < 0 ? -value : value;
	float light = v;
	switch (curve->kind) {
	case CURVE_OF_SRGB: light = v <= 0.04045f ? v / 12.92f : fpow((v + 0.055f) / 1.055f, 2.4f); break;
	case CURVE_OF_GAMMA: light = fpow(v, curve->g); break;
	case CURVE_OF_FUNCTION:
		if (curve->function >= 3 && v < curve->d)
			light = curve->c * v + curve->f;
		else if (curve->function < 3 && curve->function > 0 && v < -curve->b / curve->a)
			light = curve->c;
		else
			light = fpow(curve->a * v + curve->b, curve->g) + (curve->function == 4 ? curve->e : curve->function == 2 ? curve->c : 0);
		break;
	case CURVE_OF_TABLE: {
		const float place = (v > 1 ? 1 : v) * (curve->entries - 1);
		const UINT32 low = (UINT32)place, high = low + 1 < curve->entries ? low + 1 : low;
		const float first = (float)(curve->table[low * 2] << 8 | curve->table[low * 2 + 1]) / 65535.0f;
		const float second = (float)(curve->table[high * 2] << 8 | curve->table[high * 2 + 1]) / 65535.0f;
		light = first + (second - first) * (place - low);
		break;
	}
	default: break;
	}
	return value < 0 ? -light : light;
}

/* Light as the value the curve stores for it: the curve read the other way. */
static float curve_stored(const struct channel_curve *curve, float value)
{
	const float l = value < 0 ? -value : value;
	float stored = l;
	switch (curve->kind) {
	case CURVE_OF_SRGB: stored = l <= 0.0031308f ? l * 12.92f : 1.055f * fpow(l, 1 / 2.4f) - 0.055f; break;
	case CURVE_OF_GAMMA: stored = fpow(l, 1 / curve->g); break;
	case CURVE_OF_FUNCTION: {
		const float offset = curve->function == 4 ? curve->e : curve->function == 2 ? curve->c : 0;
		if (curve->function >= 3 && l < curve->c * curve->d + curve->f)
			stored = (l - curve->f) / curve->c;
		else if (l <= offset)
			stored = -curve->b / curve->a;
		else
			stored = (fpow(l - offset, 1 / curve->g) - curve->b) / curve->a;
		break;
	}
	case CURVE_OF_TABLE: {
		/* The table rises, so the place of a value in it is found by halving. */
		UINT32 low = 0, high = curve->entries - 1;
		const float wanted = (l > 1 ? 1 : l) * 65535.0f;
		float first, second;
		while (high - low > 1) {
			const UINT32 middle = (low + high) / 2;
			if ((float)(curve->table[middle * 2] << 8 | curve->table[middle * 2 + 1]) <= wanted)
				low = middle;
			else
				high = middle;
		}
		first = (float)(curve->table[low * 2] << 8 | curve->table[low * 2 + 1]);
		second = (float)(curve->table[high * 2] << 8 | curve->table[high * 2 + 1]);
		stored = ((float)low + (second > first ? (wanted - first) / (second - first) : 0)) / (float)(curve->entries - 1);
		break;
	}
	default: break;
	}
	return value < 0 ? -stored : stored;
}

/* The matrix that takes light in the first model's colorants to light in the second's, or FALSE when the two share their colorants,
 * as sRGB and scRGB do, or the second's cannot be inverted. */
static BOOL colorant_change(const struct color_model *from, const struct color_model *to, float *change)
{
	const float *m = to->colorants;
	float inverse[9], determinant, difference = 0;
	int row, column, index;
	for (index = 0; index < 9; ++index) {
		const float apart = from->colorants[index] - to->colorants[index];
		difference += apart < 0 ? -apart : apart;
	}
	if (difference < 0.002f)
		return FALSE;
	determinant = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (determinant > -1e-6f && determinant < 1e-6f)
		return FALSE;
	inverse[0] = (m[4] * m[8] - m[5] * m[7]) / determinant;
	inverse[1] = (m[2] * m[7] - m[1] * m[8]) / determinant;
	inverse[2] = (m[1] * m[5] - m[2] * m[4]) / determinant;
	inverse[3] = (m[5] * m[6] - m[3] * m[8]) / determinant;
	inverse[4] = (m[0] * m[8] - m[2] * m[6]) / determinant;
	inverse[5] = (m[2] * m[3] - m[0] * m[5]) / determinant;
	inverse[6] = (m[3] * m[7] - m[4] * m[6]) / determinant;
	inverse[7] = (m[1] * m[6] - m[0] * m[7]) / determinant;
	inverse[8] = (m[0] * m[4] - m[1] * m[3]) / determinant;
	for (row = 0; row < 3; ++row)
		for (column = 0; column < 3; ++column)
			change[row * 3 + column] = inverse[row * 3] * from->colorants[column] + inverse[row * 3 + 1] * from->colorants[3 + column] +
				inverse[row * 3 + 2] * from->colorants[6 + column];
	return TRUE;
}

/* Whether two curves store light the same way, a parametric curve that spells out sRGB's counting as sRGB. */
static BOOL same_curve(const struct channel_curve *a, const struct channel_curve *b)
{
	const struct channel_curve *both[2] = {a, b};
	int kinds[2], index;
	for (index = 0; index < 2; ++index) {
		const struct channel_curve *curve = both[index];
		kinds[index] = curve->kind;
		if (curve->kind == CURVE_OF_FUNCTION && curve->function == 3 && curve->g > 2.39f && curve->g < 2.41f && curve->a > 0.947f &&
			curve->a < 0.949f && curve->b > 0.051f && curve->b < 0.053f && curve->c > 0.0773f && curve->c < 0.0775f && curve->d > 0.040f &&
			curve->d < 0.041f)
			kinds[index] = CURVE_OF_SRGB;
	}
	if (kinds[0] != kinds[1])
		return FALSE;
	if (kinds[0] == CURVE_OF_SRGB || kinds[0] == CURVE_OF_LIGHT)
		return TRUE;
	if (kinds[0] == CURVE_OF_TABLE)
		return a->entries == b->entries && !memcmp(a->table, b->table, (size_t)a->entries * 2);
	return a->function == b->function && !memcmp(&a->g, &b->g, 7 * sizeof(float));
}

static void unpremultiply(float *pixel)
{
	if (pixel[3] > 0) {
		pixel[0] /= pixel[3];
		pixel[1] /= pixel[3];
		pixel[2] /= pixel[3];
	}
}

static void premultiply(float *pixel)
{
	pixel[0] *= pixel[3];
	pixel[1] *= pixel[3];
	pixel[2] *= pixel[3];
}

static float clamp01(float value) { return value < 0 ? 0 : value > 1 ? 1 : value; }

static BOOL color_pixels(struct effect *effect, float *pixels, size_t count);

static void system_pixels(struct effect *effect, float *pixels, size_t count)
{
	const CLSID *clsid = &effect->clsid;
	size_t at;
	if (same_guid(clsid, &CLSID_D2D1Premultiply)) {
		for (at = 0; at < count; ++at)
			premultiply(pixels + at * 4);
	} else if (same_guid(clsid, &CLSID_D2D1UnPremultiply)) {
		for (at = 0; at < count; ++at)
			unpremultiply(pixels + at * 4);
	} else if (same_guid(clsid, &CLSID_D2D1ColorManagement)) {
		IUnknown *source = NULL, *destination = NULL;
		UINT32 alpha_mode = COLOR_MANAGEMENT_PREMULTIPLIED;
		struct color_model from, to;
		float change[9];
		BOOL mixed, curved;
		effect_property(effect, COLOR_MANAGEMENT_SOURCE, &source, sizeof(source));
		effect_property(effect, COLOR_MANAGEMENT_DESTINATION, &destination, sizeof(destination));
		effect_property(effect, COLOR_MANAGEMENT_ALPHA_MODE, &alpha_mode, sizeof(alpha_mode));
		color_model_of(source, &from);
		color_model_of(destination, &to);
		mixed = colorant_change(&from, &to, change);
		curved = !same_curve(&from.curves[0], &to.curves[0]) || !same_curve(&from.curves[1], &to.curves[1]) ||
			!same_curve(&from.curves[2], &to.curves[2]);
		if (!mixed && !curved)
			return;
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4, light[3];
			int channel;
			if (alpha_mode != COLOR_MANAGEMENT_STRAIGHT)
				unpremultiply(pixel);
			for (channel = 0; channel < 3; ++channel)
				light[channel] = curve_light(&from.curves[channel], pixel[channel]);
			if (mixed) {
				const float red = light[0], green = light[1], blue = light[2];
				for (channel = 0; channel < 3; ++channel)
					light[channel] = change[channel * 3] * red + change[channel * 3 + 1] * green + change[channel * 3 + 2] * blue;
			}
			for (channel = 0; channel < 3; ++channel)
				pixel[channel] = curve_stored(&to.curves[channel], light[channel]);
			if (alpha_mode != COLOR_MANAGEMENT_STRAIGHT)
				premultiply(pixel);
		}
	} else if (same_guid(clsid, &CLSID_D2D1WhiteLevelAdjustment)) {
		/* Values of the input's white level come out at the output's: a white of 80 nits read at 240 is a third as bright. */
		float input_level = 80, output_level = 80, scale;
		effect_property(effect, WHITE_LEVEL_INPUT, &input_level, sizeof(input_level));
		effect_property(effect, WHITE_LEVEL_OUTPUT, &output_level, sizeof(output_level));
		scale = output_level > 0 ? input_level / output_level : 1;
		for (at = 0; at < count; ++at) {
			pixels[at * 4] *= scale;
			pixels[at * 4 + 1] *= scale;
			pixels[at * 4 + 2] *= scale;
		}
	} else if (same_guid(clsid, &CLSID_D2D1ColorMatrix)) {
		D2D1_MATRIX_5X4_F m = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0}}};
		UINT32 alpha_mode = D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED;
		BOOL clamp = FALSE;
		effect_property(effect, D2D1_COLORMATRIX_PROP_COLOR_MATRIX, &m, sizeof(m));
		effect_property(effect, D2D1_COLORMATRIX_PROP_ALPHA_MODE, &alpha_mode, sizeof(alpha_mode));
		effect_property(effect, D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, &clamp, sizeof(clamp));
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4, in[4];
			int channel;
			if (alpha_mode == D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED)
				unpremultiply(pixel);
			memcpy(in, pixel, sizeof(in));
			for (channel = 0; channel < 4; ++channel) {
				pixel[channel] = in[0] * m.m[0][channel] + in[1] * m.m[1][channel] + in[2] * m.m[2][channel] + in[3] * m.m[3][channel] +
					m.m[4][channel];
				if (clamp)
					pixel[channel] = clamp01(pixel[channel]);
			}
			if (alpha_mode == D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED) {
				pixel[3] = clamp01(pixel[3]);
				premultiply(pixel);
			}
		}
	} else if (same_guid(clsid, &CLSID_D2D1Opacity)) {
		float opacity = 1;
		effect_property(effect, D2D1_OPACITY_PROP_OPACITY, &opacity, sizeof(opacity));
		for (at = 0; at < count * 4; ++at)
			pixels[at] *= opacity;
	} else if (same_guid(clsid, &CLSID_D2D1Crop)) {
		/* A crop keeps the pixels inside its rectangle as they are; which ones those are, system_bounds says. */
	} else if (same_guid(clsid, &CLSID_D2D1Invert)) {
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4;
			unpremultiply(pixel);
			pixel[0] = 1 - pixel[0];
			pixel[1] = 1 - pixel[1];
			pixel[2] = 1 - pixel[2];
			premultiply(pixel);
		}
	} else if (!color_pixels(effect, pixels, count)) {
		/* Each such effect is named once, by the first part of its CLSID. */
		static DWORD told[16];
		static LONG told_count;
		LONG index;
		char text[120];
		for (index = 0; index < told_count && told[index] != clsid->Data1; ++index)
			;
		if (index == told_count && told_count < ARRAYSIZE(told)) {
			told[InterlockedIncrement(&told_count) - 1] = clsid->Data1;
			wsprintfA(text, "system effect %08lx, other than those done here, which draws its input unchanged", (unsigned long)clsid->Data1);
			unimplemented("ID2D1Effect", text);
		}
	}
}

#include "system_effects.inc"
#include "command_stream.inc"

/* What a system effect covers: a crop its rectangle of its input, a flood everything, one that puts images together all of them, any other its input. */
static BOOL system_bounds(struct effect *effect, const struct link *inputs, UINT32 count, D2D1_RECT_L *bounds, int depth)
{
	struct neighbourhood around;
	struct placement placed;
	UINT32 input;
	*bounds = nothing;
	if (same_guid(&effect->clsid, &CLSID_D2D1Flood) || (count && repeats_input(&effect->clsid))) {
		*bounds = everything;
		return TRUE;
	}
	if (mixes_inputs(&effect->clsid)) {
		for (input = 0; input < count; ++input) {
			D2D1_RECT_L covered;
			if (link_bounds(&inputs[input], &covered, depth))
				*bounds = rect_union(bounds, &covered);
		}
		return TRUE;
	}
	if (!count || !link_bounds(&inputs[0], bounds, depth))
		return FALSE;
	if (placement_of(effect, &placed))
		return placement_bounds(&placed, bounds);
	if (neighbourhood_of(effect, &around)) {
		neighbourhood_bounds(&around, bounds);
		return TRUE;
	}
	if (same_guid(&effect->clsid, &CLSID_D2D1GaussianBlur) || same_guid(&effect->clsid, &CLSID_D2D1Shadow)) {
		struct blur_plan plan;
		blur_plan_of(effect, &plan);
		if (!rect_empty(bounds)) {
			blur_extent(&plan, &bounds->left, &bounds->right);
			blur_extent(&plan, &bounds->top, &bounds->bottom);
		}
	}
	if (same_guid(&effect->clsid, &CLSID_D2D1Crop)) {
		D2D1_VECTOR_4F crop;
		if (effect_property(effect, D2D1_CROP_PROP_RECT, &crop, sizeof(crop))) {
			const D2D1_RECT_L kept = {edge_nearest(crop.x), edge_nearest(crop.y), edge_nearest(crop.z), edge_nearest(crop.w)};
			*bounds = rect_intersect(bounds, &kept);
		}
	}
	return TRUE;
}

static void system_render(struct effect *effect, const struct link *inputs, UINT32 count, const D2D1_RECT_L *area, float *out, int depth)
{
	const size_t pixels = (size_t)rect_width(area) * rect_height(area);
	struct neighbourhood around;
	struct placement placed;
	D2D1_RECT_L covered;
	if (same_guid(&effect->clsid, &CLSID_D2D1Flood)) {
		D2D1_VECTOR_4F color = {0, 0, 0, 1};
		size_t at;
		effect_property(effect, D2D1_FLOOD_PROP_COLOR, &color, sizeof(color));
		for (at = 0; at < pixels; ++at) {
			out[at * 4] = color.x * color.w;
			out[at * 4 + 1] = color.y * color.w;
			out[at * 4 + 2] = color.z * color.w;
			out[at * 4 + 3] = color.w;
		}
		return;
	}
	if (mixes_inputs(&effect->clsid)) {
		UINT32 input;
		float *layer = count > 1 ? plane_alloc(area) : NULL;
		if (count)
			link_render(&inputs[0], area, out, depth);
		for (input = 1; layer && input < count; ++input) {
			memset(layer, 0, pixels * 4 * sizeof(float));
			link_render(&inputs[input], area, layer, depth);
			mix_pixels(effect, layer, out, pixels);
		}
		FREE(layer);
		return;
	}
	if (!count)
		return;
	if (repeats_input(&effect->clsid)) {
		repeat_input(effect, &inputs[0], area, out, depth);
		return;
	}
	if (placement_of(effect, &placed)) {
		placement_render(&placed, &inputs[0], area, out, depth);
		return;
	}
	if (neighbourhood_of(effect, &around)) {
		neighbourhood_render(&around, &inputs[0], area, out, depth);
		return;
	}
	if (same_guid(&effect->clsid, &CLSID_D2D1GaussianBlur) || same_guid(&effect->clsid, &CLSID_D2D1Shadow)) {
		blur_draw(effect, inputs, area, out, depth);
		return;
	}
	if (!system_bounds(effect, inputs, count, &covered, depth))
		return;
	covered = rect_intersect(&covered, area);
	if (rect_empty(&covered))
		return;
	if (covered.left == area->left && covered.top == area->top && covered.right == area->right && covered.bottom == area->bottom) {
		link_render(&inputs[0], area, out, depth);
		system_pixels(effect, out, pixels);
	} else {
		float *part = plane_alloc(&covered);
		if (!part)
			return;
		link_render(&inputs[0], &covered, part, depth);
		system_pixels(effect, part, (size_t)rect_width(&covered) * rect_height(&covered));
		plane_copy(part, &covered, out, area);
		FREE(part);
	}
}

static BOOL effect_bounds(struct effect *effect, const struct link *inputs, UINT32 count, D2D1_RECT_L *bounds, int depth)
{
	*bounds = nothing;
	if (depth > RENDER_DEPTH)
		return FALSE;
	effect_prepare_once(effect);
	if (!effect->registered)
		return system_bounds(effect, inputs, count, bounds, depth + 1);
	if (!effect->graph)
		return FALSE;
	if (effect->graph->passthrough >= 0)
		return (UINT32)effect->graph->passthrough < count && link_bounds(&inputs[effect->graph->passthrough], bounds, depth + 1);
	return effect->graph->output >= 0 && node_bounds(effect->graph, effect->graph->output, inputs, count, bounds, depth + 1);
}

static void effect_render(struct effect *effect, const struct link *inputs, UINT32 count, const D2D1_RECT_L *area, float *out, int depth)
{
	if (depth > RENDER_DEPTH || rect_empty(area))
		return;
	effect_prepare_once(effect);
	if (!effect->registered)
		system_render(effect, inputs, count, area, out, depth + 1);
	else if (effect->graph && effect->graph->passthrough >= 0) {
		if ((UINT32)effect->graph->passthrough < count)
			link_render(&inputs[effect->graph->passthrough], area, out, depth + 1);
	} else if (effect->graph && effect->graph->output >= 0)
		node_render(effect->graph, effect->graph->output, inputs, count, area, out, depth + 1);
}

/* An effect whose output is a bitmap moved by an offset, as a program shows a picture at its own size: the bitmap's bytes are its
 * output, with nothing to work out. With `held` given, a part of some size is left there for the texture, as effect_bytes leaves a
 * drawing, and nothing is returned; what is held then draws its first input as it is. */
static BYTE *offset_bytes(struct effect_graph *graph, const struct link *links, UINT32 link_count, const D2D1_RECT_L *area,
	struct held_draw *held)
{
	const struct transform_node *made = (const struct transform_node *)graph->nodes[graph->output].node;
	struct link link;
	struct bitmap *source;
	D2D1_RECT_L whole, covered = nothing, wanted, drawn;
	BYTE *out, *read = NULL;
	UINT32 row;
	if (!node_link(graph, graph->output, 0, links, link_count, &link) || !link.image ||
		!(source = (struct bitmap *)image_bitmap(link.image)))
		return NULL;
	if (source->format.format != DXGI_FORMAT_B8G8R8A8_UNORM || source->format.alphaMode != D2D1_ALPHA_MODE_PREMULTIPLIED ||
		!(out = ALLOC((size_t)rect_width(area) * rect_height(area) * 4))) {
		object_Release(source);
		return NULL;
	}
	whole.left = whole.top = 0;
	whole.right = (LONG)source->pixels.width;
	whole.bottom = (LONG)source->pixels.height;
	link_bounds(&link, &covered, 1);
	wanted = rect_moved(area, -made->offset.x, -made->offset.y);
	wanted = rect_intersect(&wanted, &covered);
	wanted = rect_intersect(&wanted, &whole);
	drawn = rect_moved(&wanted, made->offset.x, made->offset.y);
	if (!rect_empty(&wanted) && (read = ALLOC_UNSET((size_t)rect_width(&wanted) * rect_height(&wanted) * 4))) {
		if (source->dxgi) {
			const RECT texture = {wanted.left, wanted.top, wanted.right, wanted.bottom};
			read_texture(source, &texture);
		}
		share_in(source);
		canvas_pixels(source->surface, wanted.left, wanted.top, rect_width(&wanted), rect_height(&wanted), read, rect_width(&wanted) * 4, 0);
		if (held && (UINT64)rect_width(&drawn) * rect_height(&drawn) >= 200 * 200) {
			memset(&held->images[0], 0, sizeof(held->images[0]));
			held->images[0].left = drawn.left;
			held->images[0].top = drawn.top;
			held->images[0].width = rect_width(&drawn);
			held->images[0].height = rect_height(&drawn);
			held->bytes[0] = read;
			held->count = 1;
			held->drawn = drawn;
			read = NULL;
			FREE(out);
			out = NULL;
		} else
			for (row = 0; row < rect_height(&drawn); ++row)
				memcpy(out + (((size_t)(drawn.top - area->top + row) * rect_width(area)) + (drawn.left - area->left)) * 4,
					read + (size_t)row * rect_width(&drawn) * 4, (size_t)rect_width(&drawn) * 4);
	}
	FREE(read);
	object_Release(source);
	return out;
}

/* An effect whose output is one draw transform over bitmaps is drawn in bytes from end to end: the bitmaps' bytes go to the shader as they
 * are and what it gives comes back as bytes, where the floats effects pass between them would be made and unmade for every pixel of every
 * frame, as for the effect paint.net shows its whole document through. The bytes of `area`, blue first and premultiplied, or NULL when the
 * effect is not of that kind. */
/* With `held` given, a drawing of some size with inputs is not run: what it takes to run it is left there for the texture (see
 * held_draw), and nothing is returned. */
static BYTE *effect_bytes(struct effect *effect, const struct link *links, UINT32 link_count, const D2D1_RECT_L *area, struct held_draw *held)
{
	struct effect_graph *graph;
	struct graph_node *node;
	struct draw_info *info;
	const struct stored_shader *shader;
	struct shader_image images[SHADER_INPUTS];
	struct bitmap *sources[SHADER_INPUTS] = {0};
	struct kept_drawing *kept = NULL;
	BYTE *read[SHADER_INPUTS] = {0}, *out = NULL, *result = NULL;
	const BYTE *drawing = NULL;
	D2D1_RECT_L bounds, drawn, wanted[EFFECT_INPUTS];
	UINT32 input, count, slot, row;
	BOOL fits = TRUE;
	effect_prepare_once(effect);
	graph = effect->graph;
	if (!effect->registered || !graph || graph->passthrough >= 0 || graph->output < 0 || (UINT32)graph->output >= graph->node_count)
		return NULL;
	node = &graph->nodes[graph->output];
	info = node->info;
	if (node->kind == NODE_OFFSET)
		return offset_bytes(graph, links, link_count, area, held);
	if (node->kind != NODE_DRAW || !info || !info->shaded || !(shader = find_shader(&info->shader)))
		return NULL;
	count = node_input_count(node->node);
	if (count > SHADER_INPUTS)
		return NULL;
	for (input = 0; input < count && fits; ++input) {
		struct link link;
		fits = node_link(graph, graph->output, input, links, link_count, &link) && link.image &&
			(sources[input] = (struct bitmap *)image_bitmap(link.image)) != NULL &&
			sources[input]->format.format == DXGI_FORMAT_B8G8R8A8_UNORM && sources[input]->format.alphaMode == D2D1_ALPHA_MODE_PREMULTIPLIED;
	}
	if (fits && (out = ALLOC((size_t)rect_width(area) * rect_height(area) * 4)) &&
		node_bounds(graph, graph->output, links, link_count, &bounds, 0)) {
		drawn = rect_held(rect_intersect(area, &bounds));
		for (input = 0; input < count; ++input)
			wanted[input] = nothing;
		if (!rect_empty(&drawn) && (!count ||
			SUCCEEDED(((map_output_function)(*(void ***)node->transform)[TRANSFORM_MAP_OUTPUT])(node->transform, &drawn, wanted, count)))) {
			for (input = 0; input < count; ++input) {
				struct bitmap *source = sources[input];
				const D2D1_RECT_L whole = {0, 0, (LONG)source->pixels.width, (LONG)source->pixels.height};
				D2D1_RECT_L covered = nothing;
				struct link link;
				memset(&images[input], 0, sizeof(images[input]));
				images[input].filter = info->filters[input];
				node_link(graph, graph->output, input, links, link_count, &link);
				link_bounds(&link, &covered, 1);
				wanted[input] = rect_held(rect_intersect(&wanted[input], &covered));
				wanted[input] = rect_intersect(&wanted[input], &whole);
				images[input].left = wanted[input].left;
				images[input].top = wanted[input].top;
				if (rect_empty(&wanted[input]) || !(read[input] = ALLOC_UNSET((size_t)rect_width(&wanted[input]) * rect_height(&wanted[input]) * 4)))
					continue;
				if (source->dxgi) {
					const RECT texture = {wanted[input].left, wanted[input].top, wanted[input].right, wanted[input].bottom};
					read_texture(source, &texture);
				}
				share_in(source);
				canvas_pixels(source->surface, wanted[input].left, wanted[input].top, rect_width(&wanted[input]), rect_height(&wanted[input]),
					read[input], rect_width(&wanted[input]) * 4, 0);
				images[input].bytes = read[input];
				images[input].width = rect_width(&wanted[input]);
				images[input].height = rect_height(&wanted[input]);
			}
			/* A transform without inputs draws the same while its shader and constants are (see draw_node_render). */
			for (slot = 0; !count && slot < KEPT_DRAWINGS && !kept; ++slot)
				if (info->kept[slot].bytes && !memcmp(&info->kept[slot].area, &drawn, sizeof(drawn)))
					kept = &info->kept[slot];
			if (kept && !memcmp(&kept->shader, &info->shader, sizeof(GUID)) && kept->size == info->constant_size &&
				(!info->constant_size || !memcmp(kept->constants, info->constants, info->constant_size))) {
				drawing = kept->bytes;
			} else if (held && count && (UINT64)rect_width(&drawn) * rect_height(&drawn) >= 200 * 200 &&
				(!info->constant_size || (held->constants = ALLOC_UNSET(info->constant_size)))) {
				if (info->constant_size)
					memcpy(held->constants, info->constants, info->constant_size);
				held->constant_size = info->constant_size;
				held->code = shader->code;
				held->size = shader->size;
				held->count = count;
				held->drawn = drawn;
				for (input = 0; input < count; ++input) {
					held->images[input] = images[input];
					held->bytes[input] = read[input];
					read[input] = NULL;
				}
				FREE(out);
				out = NULL;
			} else if ((result = ALLOC_UNSET((size_t)rect_width(&drawn) * rect_height(&drawn) * 4))) {
				if (SUCCEEDED(shader_run(shader->code, shader->size, info->constants, info->constant_size, images, count, drawn.left, drawn.top,
						rect_width(&drawn), rect_height(&drawn), NULL, result)))
					drawing = result;
				if (!count && !kept)
					kept = &info->kept[info->kept_next++ % KEPT_DRAWINGS];
				if (kept) {
					FREE(kept->pixels);
					FREE(kept->bytes);
					FREE(kept->constants);
					kept->pixels = NULL;
					kept->bytes = NULL;
					kept->constants = NULL;
				}
			}
			for (row = 0; drawing && row < rect_height(&drawn); ++row)
				memcpy(out + (((size_t)(drawn.top - area->top + row) * rect_width(area)) + (drawn.left - area->left)) * 4,
					drawing + (size_t)row * rect_width(&drawn) * 4, (size_t)rect_width(&drawn) * 4);
			if (result && !drawing) {
				/* No device ran the shader: the floats' way says so. */
				FREE(out);
				out = NULL;
			}
			if (result && drawing && kept && (!info->constant_size || (kept->constants = ALLOC_UNSET(info->constant_size)))) {
				if (info->constant_size)
					memcpy(kept->constants, info->constants, info->constant_size);
				kept->size = info->constant_size;
				kept->shader = info->shader;
				kept->area = drawn;
				kept->bytes = result;
			} else
				FREE(result);
		}
	} else if (!fits) {
		FREE(out);
		out = NULL;
	}
	for (input = 0; input < SHADER_INPUTS; ++input) {
		FREE(read[input]);
		if (sources[input])
			object_Release(sources[input]);
	}
	return out;
}

/* Whether what is pushed on a target leaves a drawing over `area`, moved by `world`, as it is: nothing but clips along the axes, set
 * in pixels, that hold all of it. */
static BOOL clips_hold(const struct target *self, const D2D1_RECT_L *area, const D2D1_MATRIX_3X2_F *world)
{
	static const float still[6] = {1, 0, 0, 1, 0, 0};
	const float left = area->left + world->_31, top = area->top + world->_32, right = area->right + world->_31,
		bottom = area->bottom + world->_32;
	UINT32 index;
	if (self->pushed > ARRAYSIZE(self->pushes))
		return FALSE;
	for (index = 0; index < self->pushed; ++index) {
		const struct command *pushed = &self->pushes[index].command;
		if (pushed->op != OP_PUSH_CLIP || memcmp(pushed->transform, still, sizeof(still)) || pushed->rect[0] > left || pushed->rect[1] > top ||
			pushed->rect[2] < right || pushed->rect[3] < bottom)
			return FALSE;
	}
	return TRUE;
}

/* Whether the texture behind a bitmap can be drawn into as it is: one sample a pixel, bound as a render target, in a format the
 * drawings kept for it are written in. */
static BOOL texture_drawable(struct bitmap *bitmap)
{
	ID3D11Texture2D *texture = NULL;
	D3D11_TEXTURE2D_DESC desc;
	BOOL fits = FALSE;
	if (!bitmap->dxgi || FAILED(dxgi_texture(bitmap->dxgi, &IID_ID3D11Texture2D, (void **)&texture)))
		return FALSE;
	ID3D11Texture2D_GetDesc(texture, &desc);
	fits = (desc.BindFlags & D3D11_BIND_RENDER_TARGET) && desc.SampleDesc.Count == 1 && desc.Width == bitmap->pixels.width &&
		desc.Height == bitmap->pixels.height && (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
		desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
	ID3D11Texture2D_Release(texture);
	return fits;
}

/* What DrawImage draws of an effect: the part of its output that falls on the target, rendered and then drawn as a bitmap at its place,
 * through the target's transform as any image is. The corner of the part asked for goes to the offset, as for a bitmap. */
/* The first drawing held for the target's texture sends what is drawn from then on to pixels of their own, clear, with the clips in
 * force pushed on them too (see held_draw). False when there are no such pixels. */
static BOOL hold_start(struct target *self)
{
	struct bitmap *onto = self->bitmap;
	struct command clear;
	UINT32 at;
	if (onto->held_count)
		return TRUE;
	if (!onto->over && !(onto->over = RavenCanvasCreate(onto->pixels.width, onto->pixels.height)))
		return FALSE;
	command_start(self, &clear, OP_CLEAR);
	put_matrix(clear.transform, &identity);
	queue_command(self, onto->over, &clear, NULL, 0);
	for (at = 0; at < self->pushed; ++at)
		queue_command(self, onto->over, &self->pushes[at].command, self->pushes[at].data, self->pushes[at].size);
	onto->over_shared = self->pushed;
	onto->over_drawn = FALSE;
	return TRUE;
}

static void draw_effect(struct target *self, struct effect *effect, const D2D1_POINT_2F *offset, const D2D1_RECT_F *rect,
	D2D1_INTERPOLATION_MODE interpolation)
{
	struct link links[EFFECT_INPUTS];
	const UINT32 count = effect_links(effect, links);
	const float x = (offset ? offset->x : 0) - (rect ? rect->left : 0), y = (offset ? offset->y : 0) - (rect ? rect->top : 0);
	D2D1_MATRIX_3X2_F place = identity, world, back;
	D2D1_RECT_L covered, area;
	D2D1_POINT_2F corners[4];
	float left = 1e30f, top = 1e30f, right = -1e30f, bottom = -1e30f, *pixels;
	struct bitmap *drawn;
	BYTE *bytes;
	int corner;
	size_t at, size;
	if (!self->bitmap || !effect_bounds(effect, links, count, &covered, 0) || rect_empty(&covered))
		return;
	/* The target's pixels, brought back into the image's space, say which part of it can show. */
	place._31 = x;
	place._32 = y;
	world = multiply(&place, &self->transform);
	if (!invert(&world, &back))
		return;
	corners[0].x = corners[3].x = 0;
	corners[0].y = corners[1].y = 0;
	corners[1].x = corners[2].x = self->bitmap->pixels.width * 96.0f / self->dpi_x;
	corners[2].y = corners[3].y = self->bitmap->pixels.height * 96.0f / self->dpi_y;
	for (corner = 0; corner < 4; ++corner) {
		const D2D1_POINT_2F p = apply(&back, corners[corner]);
		left = min(left, p.x);
		top = min(top, p.y);
		right = max(right, p.x);
		bottom = max(bottom, p.y);
	}
	area.left = (LONG)max(left - 1, -1e9f);
	area.top = (LONG)max(top - 1, -1e9f);
	area.right = (LONG)min(right + 2, 1e9f);
	area.bottom = (LONG)min(bottom + 2, 1e9f);
	if (rect) {
		const D2D1_RECT_L asked = {float_edge(rect->left, 0), float_edge(rect->top, 0), float_edge(rect->right, 1), float_edge(rect->bottom, 1)};
		area = rect_intersect(&area, &asked);
	}
	/* A list recorded with no target before it has no size to cut an effect at. */
	if (self->list && self->list->unbounded && covered.left > -8192 && covered.top > -8192 && covered.right < 8192 && covered.bottom < 8192)
		area = covered;
	if (self->list && self->list->unbounded && rect) {
		const D2D1_RECT_L asked = {float_edge(rect->left, 0), float_edge(rect->top, 0), float_edge(rect->right, 1), float_edge(rect->bottom, 1)};
		area = rect_intersect(&area, &asked);
	}
	area = rect_held(rect_intersect(&area, &covered));
	/* The clips pushed on the target bound what of the image can show, and so what of it is made: a program that draws its whole
	   picture through an effect, inside a clip around the part that changed, has that part alone worked out. */
	if (self->pushed <= ARRAYSIZE(self->pushes) && world._11 == 1 && world._22 == 1 && world._12 == 0 && world._21 == 0) {
		static const float still[6] = {1, 0, 0, 1, 0, 0};
		UINT32 pushed;
		for (pushed = 0; pushed < self->pushed; ++pushed) {
			const struct command *clip = &self->pushes[pushed].command;
			if (clip->op == OP_PUSH_CLIP && !memcmp(clip->transform, still, sizeof(still))) {
				const D2D1_RECT_L inside = {float_edge(clip->rect[0] - world._31, 0), float_edge(clip->rect[1] - world._32, 0),
					float_edge(clip->rect[2] - world._31, 1), float_edge(clip->rect[3] - world._32, 1)};
				area = rect_intersect(&area, &inside);
			}
		}
		area = rect_held(area);
	}
	if (rect_empty(&area))
		return;
	size = (size_t)rect_width(&area) * rect_height(&area);
	{
		/* A target over a texture that can be drawn into, with nothing pushed on it and nothing but a whole-pixel move between the
		   image and its pixels, has the drawing made in the texture when the frame ends (see held_draw). */
		struct bitmap *onto = self->bitmap;
		const BOOL holds = onto->dxgi && clips_hold(self, &area, &world) && self->blend == D2D1_PRIMITIVE_BLEND_SOURCE_OVER && !self->composite &&
			onto->held_count < HELD_DRAWS &&
			world._11 == 1 && world._22 == 1 && world._12 == 0 && world._21 == 0 && world._31 == (float)(INT32)world._31 &&
			world._32 == (float)(INT32)world._32 && self->dpi_x == 96 && self->dpi_y == 96 && texture_drawable(onto);
		struct held_draw held;
		memset(&held, 0, sizeof(held));
		bytes = effect_bytes(effect, links, count, &area, holds ? &held : NULL);
		if (held.count) {
			held.x = held.drawn.left + (INT32)world._31;
			held.y = held.drawn.top + (INT32)world._32;
			if (!hold_start(self)) {
				FREE(held.constants);
				for (at = 0; at < SHADER_INPUTS; ++at)
					FREE(held.bytes[at]);
				memset(&held, 0, sizeof(held));
				bytes = effect_bytes(effect, links, count, &area, NULL);
				goto drawn_aside;
			}
			onto->held[onto->held_count++] = held;
			onto->changed_anywhere = TRUE;
			self->drawn = TRUE;
			return;
		}
	}
drawn_aside:
	if (!bytes) {
		if (!(pixels = plane_alloc(&area)))
			return;
		/* A target of floats keeps a color above its alpha, as Direct2D's own keeps whatever is drawn into it: a program that ends its
		   effects with colors no longer multiplied by their alpha reads them back so. One of bytes holds colors multiplied by theirs. */
		const BOOL kept = self->bitmap->format.format == DXGI_FORMAT_R32G32B32A32_FLOAT ||
			self->bitmap->format.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
		effect_render(effect, links, count, &area, pixels, 0);
		if ((bytes = ALLOC_UNSET(size * 4)))
			for (at = 0; at < size; ++at) {
				const float alpha = clamp01(pixels[at * 4 + 3]), most = kept ? 1 : alpha;
				bytes[at * 4] = (BYTE)(min(clamp01(pixels[at * 4 + 2]), most) * 255 + 0.5f);
				bytes[at * 4 + 1] = (BYTE)(min(clamp01(pixels[at * 4 + 1]), most) * 255 + 0.5f);
				bytes[at * 4 + 2] = (BYTE)(min(clamp01(pixels[at * 4]), most) * 255 + 0.5f);
				bytes[at * 4 + 3] = (BYTE)(alpha * 255 + 0.5f);
			}
		FREE(pixels);
	}
	if (bytes) {
		D2D1_SIZE_U pixel_size = {rect_width(&area), rect_height(&area)};
		D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
		if ((drawn = make_bitmap(self->factory, pixel_size, format, 96, 96, D2D1_BITMAP_OPTIONS_NONE))) {
			const D2D1_RECT_F destination = {area.left + x, area.top + y, area.right + x, area.bottom + y};
			canvas_pixels(drawn->surface, 0, 0, pixel_size.width, pixel_size.height, bytes, pixel_size.width * 4, 1);
			draw_bitmap(self, drawn, &destination, 1, interpolation, NULL);
			object_Release(drawn);
		}
		FREE(bytes);
	}
}

/* The bounds of an image: a bitmap's size in device-independent pixels, then through the transform for the world bounds. */
static HRESULT STDMETHODCALLTYPE context_GetImageLocalBounds(void *iface, ID2D1Image *image, D2D1_RECT_F *bounds)
{
	ID2D1Bitmap *bitmap = NULL;
	struct bitmap *b;
	if (!image || !bounds)
		return E_INVALIDARG;
	if (command_list_of(image) && command_list_of(image)->bitmap) {
		const struct command_list *list = command_list_of(image);
		const D2D1_RECT_L drawn = list_drawn(command_list_of(image));
		bounds->left = drawn.left * 96.0f / list->bitmap->dpi_x;
		bounds->top = drawn.top * 96.0f / list->bitmap->dpi_y;
		bounds->right = drawn.right * 96.0f / list->bitmap->dpi_x;
		bounds->bottom = drawn.bottom * 96.0f / list->bitmap->dpi_y;
		return S_OK;
	}
	if (!(bitmap = image_bitmap(image))) {
		/* An effect's output covers what its graph or its own step makes of its inputs' bounds. */
		struct effect *effect = effect_of_image(image);
		D2D1_RECT_L covered;
		if (effect && image_bounds(image, &covered, 0)) {
			bounds->left = covered.left == INFINITE_LEFT ? -FLT_MAX : (float)covered.left;
			bounds->top = covered.top == INFINITE_LEFT ? -FLT_MAX : (float)covered.top;
			bounds->right = covered.right == INFINITE_RIGHT ? FLT_MAX : (float)covered.right;
			bounds->bottom = covered.bottom == INFINITE_RIGHT ? FLT_MAX : (float)covered.bottom;
			return S_OK;
		}
		if (!effect && !command_list_of(image))
			unimplemented("ID2D1DeviceContext", "GetImageLocalBounds of an image that is neither a bitmap nor an effect's output");
		/* What draws nothing here covers nothing. */
		bounds->left = bounds->top = bounds->right = bounds->bottom = 0;
		return S_OK;
	}
	b = (struct bitmap *)bitmap;
	bounds->left = bounds->top = 0;
	bounds->right = b->pixels.width * 96.0f / b->dpi_x;
	bounds->bottom = b->pixels.height * 96.0f / b->dpi_y;
	object_Release(bitmap);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE context_GetImageWorldBounds(void *iface, ID2D1Image *image, D2D1_RECT_F *bounds)
{
	struct path path = {0};
	D2D1_MATRIX_3X2_F m = target_of(iface)->transform;
	HRESULT hr = context_GetImageLocalBounds(iface, image, bounds);
	if (FAILED(hr))
		return hr;
	path_rectangle(&path, bounds);
	*bounds = path_bounds(&path, &m);
	path_free(&path);
	return S_OK;
}

/* The box of a glyph run's ink in the program's coordinates after the world transform: each glyph's black box from the font's design
   metrics at the run's size, placed by the advances and offsets as the run is drawn, right to left when its level is odd. */
static HRESULT STDMETHODCALLTYPE context_GetGlyphRunWorldBounds(void *iface, D2D1_POINT_2F baseline, const DWRITE_GLYPH_RUN *run,
	DWRITE_MEASURING_MODE measuring, D2D1_RECT_F *bounds)
{
	DWRITE_GLYPH_METRICS *metrics;
	DWRITE_FONT_METRICS font;
	struct path path = {0};
	D2D1_MATRIX_3X2_F m = target_of(iface)->transform;
	D2D1_RECT_F box = {0};
	const float direction = run && (run->bidiLevel & 1) ? -1.0f : 1.0f;
	float pen = baseline.x, scale;
	BOOL any = FALSE;
	UINT32 index;
	if (!bounds || !run || (run->glyphCount && (!run->fontFace || !run->glyphIndices)))
		return E_INVALIDARG;
	memset(bounds, 0, sizeof(*bounds));
	if (!run->glyphCount)
		return S_OK;
	if (!(metrics = ALLOC(run->glyphCount * sizeof(*metrics))))
		return E_OUTOFMEMORY;
	IDWriteFontFace_GetMetrics(run->fontFace, &font);
	scale = run->fontEmSize / (float)font.designUnitsPerEm;
	if (FAILED(IDWriteFontFace_GetDesignGlyphMetrics(run->fontFace, run->glyphIndices, run->glyphCount, metrics, run->isSideways))) {
		FREE(metrics);
		return E_FAIL;
	}
	for (index = 0; index < run->glyphCount; ++index) {
		const DWRITE_GLYPH_METRICS *glyph = &metrics[index];
		const float advance = run->glyphAdvances ? run->glyphAdvances[index] : (float)glyph->advanceWidth * scale;
		const float along = run->glyphOffsets ? run->glyphOffsets[index].advanceOffset : 0.0f;
		const float up = run->glyphOffsets ? run->glyphOffsets[index].ascenderOffset : 0.0f;
		/* A right to left glyph stands to the left of the pen. */
		const float origin = direction > 0 ? pen + along : pen - advance - along;
		const float left = origin + (float)glyph->leftSideBearing * scale, right = origin + ((float)glyph->advanceWidth - (float)glyph->rightSideBearing) * scale;
		const float top = baseline.y - up + ((float)glyph->topSideBearing - (float)glyph->verticalOriginY) * scale;
		const float bottom = baseline.y - up + ((float)glyph->advanceHeight - (float)glyph->bottomSideBearing - (float)glyph->verticalOriginY) * scale;
		pen += direction * advance;
		if (right <= left || bottom <= top)
			continue;
		if (!any || left < box.left)
			box.left = left;
		if (!any || top < box.top)
			box.top = top;
		if (!any || right > box.right)
			box.right = right;
		if (!any || bottom > box.bottom)
			box.bottom = bottom;
		any = TRUE;
	}
	FREE(metrics);
	if (!any)
		return S_OK;
	path_rectangle(&path, &box);
	*bounds = path_bounds(&path, &m);
	path_free(&path);
	return S_OK;
}

static struct target *make_target(IUnknown *factory, int kind, const D2D1_RENDER_TARGET_PROPERTIES *properties)
{
	struct target *self = ALLOC(sizeof(*self));
	if (!self)
		return NULL;
	self->primary = kind == TARGET_HWND ? hwnd_table : kind == TARGET_DC ? dcrt_table : kind == TARGET_BITMAP ? bitmaprt_table :
		kind == TARGET_CONTEXT ? context_table : rt_table;
	self->context = context_secondary_table;
	self->gdi = gdi_table;
	self->composition = composition_table;
	self->refs = 1;
	self->kind = kind;
	self->factory = factory;
	IUnknown_AddRef(factory);
	self->transform = identity;
	/* Without a resolution of its own a render target has the desktop's, a device context 96. */
	self->dpi_x = !properties ? 96 : properties->dpiX > 0 ? properties->dpiX : GetDpiForSystem();
	self->dpi_y = !properties ? 96 : properties->dpiY > 0 ? properties->dpiY : GetDpiForSystem();
	self->format.format = properties && properties->pixelFormat.format ? properties->pixelFormat.format : DXGI_FORMAT_B8G8R8A8_UNORM;
	self->format.alphaMode = properties && properties->pixelFormat.alphaMode ? properties->pixelFormat.alphaMode : D2D1_ALPHA_MODE_PREMULTIPLIED;
	self->antialias = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
	self->text_antialias = D2D1_TEXT_ANTIALIAS_MODE_DEFAULT;
	self->unit = D2D1_UNIT_MODE_DIPS;
	return self;
}

/* ---- devices ---- */
struct device {
	struct object base;
	IUnknown *dxgi;
	UINT64 texture_memory;
	D2D1_RENDERING_PRIORITY priority;
	void **private_face;
};

/* An interface of the device that Windows does not document, which the compositor of the Windows App SDK asks for: its third method trims
 * the device's caches within a time and a 64-bit size and its fourth lets the resources of protected content go. Raven's device keeps neither,
 * so it is always under both. The methods before them say so when called. */
static const GUID IID_device_private = {0x46fdbfea, 0x53f8, 0x440c, {0xb9, 0xe2, 0x81, 0xdf, 0xec, 0x61, 0x2a, 0x72}};
static void **device_private_table;

static struct device *device_of(void *iface)
{
	return *(void ***)iface == device_private_table ? CONTAINER(iface, struct device, private_face) : iface;
}

static HRESULT STDMETHODCALLTYPE device_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct device *self = device_of(iface);
	if (out && same_guid(riid, &IID_device_private)) {
		InterlockedIncrement(&self->base.refs);
		*out = &self->private_face;
		return S_OK;
	}
	return object_QueryInterface(self, riid, out);
}

static ULONG STDMETHODCALLTYPE device_private_AddRef(void *iface) { return object_AddRef(device_of(iface)); }
static ULONG STDMETHODCALLTYPE device_private_Release(void *iface) { return object_Release(device_of(iface)); }
static HRESULT STDMETHODCALLTYPE device_private_method3(void *iface) { return unimplemented("device private interface", "method 3"); }
static HRESULT STDMETHODCALLTYPE device_private_method4(void *iface) { return unimplemented("device private interface", "method 4"); }
static HRESULT STDMETHODCALLTYPE device_private_TrimCaches(void *iface, UINT milliseconds, UINT64 bytes, BOOL *under)
{
	if (under)
		*under = TRUE;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE device_private_ClearProtectedResources(void *iface) { return S_OK; }

static void device_destroy(struct object *base)
{
	struct device *self = (struct device *)base;
	if (self->dxgi)
		IUnknown_Release(self->dxgi);
}

static HRESULT STDMETHODCALLTYPE device_CreateDeviceContext(void *iface, D2D1_DEVICE_CONTEXT_OPTIONS options, ID2D1DeviceContext **out)
{
	struct device *self = iface;
	struct target *context = make_target(self->base.factory, TARGET_CONTEXT, NULL);
	if (!context)
		return E_OUTOFMEMORY;
	context->device = self;
	object_AddRef(self);
	*out = (ID2D1DeviceContext *)context;
	return S_OK;
}
static void STDMETHODCALLTYPE device_SetMaximumTextureMemory(void *iface, UINT64 bytes) { ((struct device *)iface)->texture_memory = bytes; }
static UINT64 STDMETHODCALLTYPE device_GetMaximumTextureMemory(void *iface) { return ((struct device *)iface)->texture_memory; }
static void STDMETHODCALLTYPE device_ClearResources(void *iface, UINT32 milliseconds) {}
static D2D1_RENDERING_PRIORITY STDMETHODCALLTYPE device_GetRenderingPriority(void *iface) { return ((struct device *)iface)->priority; }
static void STDMETHODCALLTYPE device_SetRenderingPriority(void *iface, D2D1_RENDERING_PRIORITY priority) { ((struct device *)iface)->priority = priority; }
static HRESULT STDMETHODCALLTYPE device_FlushDeviceContexts(void *iface, ID2D1Bitmap *bitmap) { return S_OK; }
static HRESULT STDMETHODCALLTYPE device_GetDxgiDevice(void *iface, IDXGIDevice **out)
{
	struct device *self = iface;
	*out = (IDXGIDevice *)self->dxgi;
	if (!self->dxgi)
		return D2DERR_INVALID_CALL;
	IUnknown_AddRef(self->dxgi);
	return S_OK;
}
static void STDMETHODCALLTYPE device_SetMaximumColorGlyphCacheMemory(void *iface, UINT64 bytes) {}
static UINT64 STDMETHODCALLTYPE device_GetMaximumColorGlyphCacheMemory(void *iface) { return 0; }

static void **device_table;
static const GUID *const device_iids[] = {&IID_ID2D1Resource, &IID_ID2D1Device, &IID_ID2D1Device1, &IID_ID2D1Device2, &IID_ID2D1Device3,
	&IID_ID2D1Device4, &IID_ID2D1Device5, &IID_ID2D1Device6};
/* ID2D1Device5 and ID2D1Device6 each add one more CreateDeviceContext after those of ID2D1Device4, for the newer contexts, and the
   factory's newest CreateDevice hands out an ID2D1Device6. */
enum { ID2D1Device5_CreateDeviceContext_slot = ID2D1Device4_methods, ID2D1Device6_CreateDeviceContext_slot, device_methods };

static HRESULT make_device(IUnknown *factory, IUnknown *dxgi, ID2D1Device **out)
{
	struct device *self = ALLOC(sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	object_init(&self->base, device_table, device_destroy, device_iids, 8, factory);
	self->private_face = device_private_table;
	self->dxgi = dxgi;
	if (dxgi)
		IUnknown_AddRef(dxgi);
	self->texture_memory = 128 << 20;
	*out = (ID2D1Device *)self;
	return S_OK;
}

/* ---- the factory ---- */
struct factory {
	void **vtbl;
	void **multithread;
	void **private_face;
	LONG refs;
	D2D1_FACTORY_TYPE type;
	CRITICAL_SECTION lock;
	BOOL private_flag;
};

static void **factory_table, **multithread_table, **private_table;

static struct factory *factory_of(void *iface)
{
	if (*(void ***)iface == multithread_table)
		return CONTAINER(iface, struct factory, multithread);
	return *(void ***)iface == private_table ? CONTAINER(iface, struct factory, private_face) : iface;
}

/* An interface of the factory that Windows does not document, which the compositor of the Windows App SDK asks for: it gives a flag
 * through the fourth method and does not look at the result, and makes its Direct2D device through the thirteenth. The flag is kept, and
 * draws nothing differently here; the other methods say so when called. */
static const GUID IID_factory_private = {0x6f72c0a2, 0x6db7, 0x46e9, {0x9b, 0x62, 0xb5, 0x8a, 0x23, 0xf4, 0x92, 0x8b}};

static const GUID *const factory_iids[] = {&IID_ID2D1Factory, &IID_ID2D1Factory1, &IID_ID2D1Factory2, &IID_ID2D1Factory3, &IID_ID2D1Factory4,
	&IID_ID2D1Factory5, &IID_ID2D1Factory6, &IID_ID2D1Factory7};

static HRESULT STDMETHODCALLTYPE factory_QueryInterface(void *iface, REFIID riid, void **out)
{
	struct factory *self = factory_of(iface);
	void *found = NULL;
	if (same_guid(riid, &IID_IUnknown) || any_guid(riid, factory_iids, 8))
		found = self;
	else if (same_guid(riid, &IID_ID2D1Multithread))
		found = &self->multithread;
	else if (same_guid(riid, &IID_factory_private))
		found = &self->private_face;
	if (!found) {
		*out = NULL;
		return no_interface(riid);
	}
	InterlockedIncrement(&self->refs);
	*out = found;
	return S_OK;
}

static ULONG STDMETHODCALLTYPE factory_AddRef(void *iface)
{
	return (ULONG)InterlockedIncrement(&factory_of(iface)->refs);
}

static ULONG STDMETHODCALLTYPE factory_Release(void *iface)
{
	struct factory *self = factory_of(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		DeleteCriticalSection(&self->lock);
		FREE(self);
	}
	return (ULONG)refs;
}

static HRESULT STDMETHODCALLTYPE factory_ReloadSystemMetrics(void *iface) { return S_OK; }
static void STDMETHODCALLTYPE factory_GetDesktopDpi(void *iface, FLOAT *x, FLOAT *y)
{
	*x = *y = (FLOAT)GetDpiForSystem();
}

static HRESULT STDMETHODCALLTYPE factory_CreateRectangleGeometry(void *iface, const D2D1_RECT_F *rect, ID2D1RectangleGeometry **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_RECTANGLE);
	if (!geometry)
		return E_OUTOFMEMORY;
	geometry->rect = *rect;
	path_rectangle(&geometry->path, rect);
	*out = (ID2D1RectangleGeometry *)geometry;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateRoundedRectangleGeometry(void *iface, const D2D1_ROUNDED_RECT *rect, ID2D1RoundedRectangleGeometry **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_ROUNDED);
	if (!geometry)
		return E_OUTOFMEMORY;
	geometry->rounded = *rect;
	path_rounded(&geometry->path, rect);
	*out = (ID2D1RoundedRectangleGeometry *)geometry;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateEllipseGeometry(void *iface, const D2D1_ELLIPSE *ellipse, ID2D1EllipseGeometry **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_ELLIPSE);
	if (!geometry)
		return E_OUTOFMEMORY;
	geometry->ellipse = *ellipse;
	path_ellipse(&geometry->path, ellipse->point.x, ellipse->point.y, ellipse->radiusX, ellipse->radiusY);
	*out = (ID2D1EllipseGeometry *)geometry;
	return S_OK;
}

/* A group is the figures of its members in one path, under the group's fill mode. */
static HRESULT STDMETHODCALLTYPE factory_CreateGeometryGroup(void *iface, D2D1_FILL_MODE fill, ID2D1Geometry **members, UINT32 count,
	ID2D1GeometryGroup **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_GROUP);
	UINT32 index;
	if (!geometry)
		return E_OUTOFMEMORY;
	geometry->path.fill = fill;
	geometry->members = ALLOC((count ? count : 1) * sizeof(*geometry->members));
	for (index = 0; index < count; ++index) {
		struct geometry *member = (struct geometry *)members[index];
		geometry->members[index] = member;
		object_AddRef(member);
	}
	geometry->member_count = count;
	derive(geometry);
	*out = (ID2D1GeometryGroup *)geometry;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateTransformedGeometry(void *iface, ID2D1Geometry *source, const D2D1_MATRIX_3X2_F *transform,
	ID2D1TransformedGeometry **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_TRANSFORMED);
	if (!geometry)
		return E_OUTOFMEMORY;
	geometry->source = (struct geometry *)source;
	object_AddRef(source);
	geometry->transform = *transform;
	derive(geometry);
	*out = (ID2D1TransformedGeometry *)geometry;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreatePathGeometry(void *iface, ID2D1PathGeometry **out)
{
	struct geometry *geometry = make_geometry(iface, GEOMETRY_PATH);
	if (!geometry)
		return E_OUTOFMEMORY;
	*out = (ID2D1PathGeometry *)geometry;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateStrokeStyle(void *iface, const D2D1_STROKE_STYLE_PROPERTIES *properties, const FLOAT *dashes,
	UINT32 count, ID2D1StrokeStyle **out)
{
	D2D1_STROKE_STYLE_PROPERTIES1 properties1;
	memcpy(&properties1, properties, sizeof(*properties));
	properties1.transformType = D2D1_STROKE_TRANSFORM_TYPE_NORMAL;
	return make_stroke(iface, &properties1, dashes, count, (void **)out);
}

static HRESULT STDMETHODCALLTYPE factory_CreateStrokeStyle1(void *iface, const D2D1_STROKE_STYLE_PROPERTIES1 *properties, const FLOAT *dashes,
	UINT32 count, ID2D1StrokeStyle1 **out)
{
	return make_stroke(iface, properties, dashes, count, (void **)out);
}

static HRESULT make_state_block(IUnknown *factory, const D2D1_DRAWING_STATE_DESCRIPTION1 *description, IDWriteRenderingParams *params, void **out)
{
	struct state_block *self = ALLOC(sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	object_init(&self->base, state_table, state_block_destroy, state_iids, 3, factory);
	self->description.transform = identity;
	if (description)
		self->description = *description;
	state_SetTextRenderingParams(self, params);
	*out = self;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateDrawingStateBlock(void *iface, const D2D1_DRAWING_STATE_DESCRIPTION *description,
	IDWriteRenderingParams *params, ID2D1DrawingStateBlock **out)
{
	D2D1_DRAWING_STATE_DESCRIPTION1 description1;
	memset(&description1, 0, sizeof(description1));
	description1.transform = identity;
	if (description)
		memcpy(&description1, description, sizeof(*description));
	return make_state_block(iface, &description1, params, (void **)out);
}

static HRESULT STDMETHODCALLTYPE factory_CreateDrawingStateBlock1(void *iface, const D2D1_DRAWING_STATE_DESCRIPTION1 *description,
	IDWriteRenderingParams *params, ID2D1DrawingStateBlock1 **out)
{
	return make_state_block(iface, description, params, (void **)out);
}

static HRESULT STDMETHODCALLTYPE factory_CreateHwndRenderTarget(void *iface, const D2D1_RENDER_TARGET_PROPERTIES *properties,
	const D2D1_HWND_RENDER_TARGET_PROPERTIES *hwnd_properties, ID2D1HwndRenderTarget **out)
{
	struct target *target = make_target(iface, TARGET_HWND, properties);
	D2D1_SIZE_U size = hwnd_properties->pixelSize;
	HRESULT hr;
	if (!target)
		return E_OUTOFMEMORY;
	target->hwnd = hwnd_properties->hwnd;
	if (!size.width || !size.height) {
		RECT client;
		GetClientRect(hwnd_properties->hwnd, &client);
		size.width = client.right > client.left ? (UINT32)(client.right - client.left) : 1;
		size.height = client.bottom > client.top ? (UINT32)(client.bottom - client.top) : 1;
	}
	if (FAILED(hr = replace_surface(target, size))) {
		target_Release(target);
		return hr;
	}
	*out = (ID2D1HwndRenderTarget *)target;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateDCRenderTarget(void *iface, const D2D1_RENDER_TARGET_PROPERTIES *properties, ID2D1DCRenderTarget **out)
{
	struct target *target = make_target(iface, TARGET_DC, properties);
	if (!target)
		return E_OUTOFMEMORY;
	*out = (ID2D1DCRenderTarget *)target;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateWicBitmapRenderTarget(void *iface, IWICBitmap *wic, const D2D1_RENDER_TARGET_PROPERTIES *properties,
	ID2D1RenderTarget **out)
{
	struct target *target = make_target(iface, TARGET_WIC, properties);
	UINT width = 0, height = 0;
	D2D1_SIZE_U size;
	HRESULT hr;
	if (!target)
		return E_OUTOFMEMORY;
	IWICBitmap_GetSize(wic, &width, &height);
	size.width = width;
	size.height = height;
	target->wic = wic;
	IWICBitmap_AddRef(wic);
	/* A target that names no format takes the WIC bitmap's: floats, halves or alpha alone, else BGRA. */
	if (!properties || properties->pixelFormat.format == DXGI_FORMAT_UNKNOWN) {
		const UINT depth = wic_depth(wic);
		target->format.format = depth == 16 ? DXGI_FORMAT_R32G32B32A32_FLOAT : depth == 8 ? DXGI_FORMAT_R16G16B16A16_FLOAT :
			depth == 1 ? DXGI_FORMAT_A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
	}
	if (FAILED(hr = replace_surface(target, size))) {
		target_Release(target);
		return hr;
	}
	read_wic(target);
	*out = (ID2D1RenderTarget *)target;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateDxgiSurfaceRenderTarget(void *iface, IDXGISurface *surface, const D2D1_RENDER_TARGET_PROPERTIES *properties,
	ID2D1RenderTarget **out)
{
	struct target *target = make_target(iface, TARGET_DXGI, properties);
	struct bitmap *bitmap;
	HRESULT hr;
	if (!target)
		return E_OUTOFMEMORY;
	if (FAILED(hr = bitmap_from_dxgi(target, surface, NULL, &bitmap))) {
		target_Release(target);
		return hr;
	}
	bitmap->targeted = TRUE;
	target->bitmap = bitmap;
	*out = (ID2D1RenderTarget *)target;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_CreateDevice(void *iface, IDXGIDevice *dxgi, ID2D1Device **out)
{
	return make_device(iface, (IUnknown *)dxgi, out);
}

/* Effects of the program's own: the registration is kept for CreateEffect (see register_effect). */
static HRESULT STDMETHODCALLTYPE factory_RegisterEffectFromString(void *iface, REFCLSID clsid, const WCHAR *xml, const D2D1_PROPERTY_BINDING *bindings,
	UINT32 count, PD2D1_EFFECT_FACTORY effect_factory)
{
	return register_effect(clsid, xml, bindings, count, effect_factory);
}

static HRESULT STDMETHODCALLTYPE factory_RegisterEffectFromStream(void *iface, REFCLSID clsid, IStream *stream, const D2D1_PROPERTY_BINDING *bindings,
	UINT32 count, PD2D1_EFFECT_FACTORY effect_factory)
{
	/* The stream holds the XML in UTF-8 or UTF-16 with a byte order mark; it is read whole and widened when it is not UTF-16. */
	char *bytes;
	WCHAR *xml;
	ULONG read = 0, total = 0, capacity = 65536;
	HRESULT result;
	if (!stream)
		return E_INVALIDARG;
	if (!(bytes = ALLOC(capacity + 2)))
		return E_OUTOFMEMORY;
	while (total < capacity && SUCCEEDED(IStream_Read(stream, bytes + total, capacity - total, &read)) && read)
		total += read;
	bytes[total] = bytes[total + 1] = 0;
	if (total >= 2 && (BYTE)bytes[0] == 0xff && (BYTE)bytes[1] == 0xfe) {
		result = register_effect(clsid, (const WCHAR *)(bytes + 2), bindings, count, effect_factory);
	} else {
		const int length = MultiByteToWideChar(CP_UTF8, 0, bytes, -1, NULL, 0);
		if (!(xml = ALLOC((length ? length : 1) * sizeof(WCHAR)))) {
			FREE(bytes);
			return E_OUTOFMEMORY;
		}
		MultiByteToWideChar(CP_UTF8, 0, bytes, -1, xml, length);
		result = register_effect(clsid, xml, bindings, count, effect_factory);
		FREE(xml);
	}
	FREE(bytes);
	return result;
}
static HRESULT STDMETHODCALLTYPE factory_UnregisterEffect(void *iface, REFCLSID clsid) { return S_OK; }
/* What an effect is, told by an object that has its properties: an effect made without the program's object behind it. */
static HRESULT STDMETHODCALLTYPE factory_GetEffectProperties(void *iface, REFCLSID clsid, ID2D1Properties **out)
{
	const struct registered_effect *registered;
	ID2D1Effect *effect;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!clsid)
		return E_INVALIDARG;
	lock_registered();
	registered = find_registered(clsid);
	LeaveCriticalSection(&registered_lock);
	if (!registered && !system_effect(clsid))
		return D2DERR_EFFECT_IS_NOT_REGISTERED;
	if (FAILED(result = make_effect((IUnknown *)iface, &effect)))
		return result;
	((struct effect *)effect)->registered = registered;
	((struct effect *)effect)->clsid = *clsid;
	*out = (ID2D1Properties *)effect;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE factory_GetRegisteredEffects(void *iface, CLSID *effects, UINT32 capacity, UINT32 *returned, UINT32 *registered)
{
	if (returned) *returned = 0;
	if (registered) *registered = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE multithread_QueryInterface(void *iface, REFIID riid, void **out) { return factory_QueryInterface(iface, riid, out); }
static BOOL STDMETHODCALLTYPE multithread_GetMultithreadProtected(void *iface) { return factory_of(iface)->type == D2D1_FACTORY_TYPE_MULTI_THREADED; }
static void STDMETHODCALLTYPE multithread_Enter(void *iface) { EnterCriticalSection(&factory_of(iface)->lock); }
static void STDMETHODCALLTYPE multithread_Leave(void *iface) { LeaveCriticalSection(&factory_of(iface)->lock); }

static HRESULT STDMETHODCALLTYPE private_method3(void *iface) { return unimplemented("factory private interface", "method 3"); }
static HRESULT STDMETHODCALLTYPE private_method4(void *iface) { return unimplemented("factory private interface", "method 4"); }
static HRESULT STDMETHODCALLTYPE private_method5(void *iface) { return unimplemented("factory private interface", "method 5"); }
static HRESULT STDMETHODCALLTYPE private_method7(void *iface) { return unimplemented("factory private interface", "method 7"); }
static HRESULT STDMETHODCALLTYPE private_method8(void *iface) { return unimplemented("factory private interface", "method 8"); }
static HRESULT STDMETHODCALLTYPE private_method9(void *iface) { return unimplemented("factory private interface", "method 9"); }
static HRESULT STDMETHODCALLTYPE private_method10(void *iface) { return unimplemented("factory private interface", "method 10"); }
static HRESULT STDMETHODCALLTYPE private_method11(void *iface) { return unimplemented("factory private interface", "method 11"); }
static HRESULT STDMETHODCALLTYPE private_method12(void *iface) { return unimplemented("factory private interface", "method 12"); }
static HRESULT STDMETHODCALLTYPE private_method13(void *iface) { return unimplemented("factory private interface", "method 13"); }
static HRESULT STDMETHODCALLTYPE private_method14(void *iface) { return unimplemented("factory private interface", "method 14"); }

/* The compositor's device on a DXGI device, with flags of its own that change nothing drawn here. */
static HRESULT STDMETHODCALLTYPE private_CreateDevice(void *iface, UINT flags, IDXGIDevice *dxgi, ID2D1Device **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!dxgi)
		return E_INVALIDARG;
	return make_device((IUnknown *)factory_of(iface), (IUnknown *)dxgi, out);
}

static HRESULT STDMETHODCALLTYPE private_SetFlag(void *iface, BOOL flag)
{
	struct factory *self = factory_of(iface);
	EnterCriticalSection(&self->lock);
	self->private_flag = flag;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

/* ---- the method tables ---- */
static void set_target(void **table)
{
	table[0] = (void *)target_QueryInterface;
	table[1] = (void *)target_AddRef;
	table[2] = (void *)target_Release;
	table[ID2D1DeviceContext5_GetFactory_slot] = (void *)target_GetFactory;
	table[ID2D1DeviceContext5_CreateBitmap_slot] = (void *)target_CreateBitmap;
	table[ID2D1DeviceContext5_CreateBitmapFromWicBitmap_slot] = (void *)target_CreateBitmapFromWicBitmap;
	table[ID2D1DeviceContext5_CreateSharedBitmap_slot] = (void *)target_CreateSharedBitmap;
	table[ID2D1DeviceContext5_CreateBitmapBrush_slot] = (void *)target_CreateBitmapBrush;
	table[ID2D1DeviceContext5_CreateSolidColorBrush_slot] = (void *)target_CreateSolidColorBrush;
	table[ID2D1DeviceContext5_CreateGradientStopCollection_slot] = (void *)target_CreateGradientStopCollection;
	table[ID2D1DeviceContext5_CreateLinearGradientBrush_slot] = (void *)target_CreateLinearGradientBrush;
	table[ID2D1DeviceContext5_CreateRadialGradientBrush_slot] = (void *)target_CreateRadialGradientBrush;
	table[ID2D1DeviceContext5_CreateCompatibleRenderTarget_slot] = (void *)target_CreateCompatibleRenderTarget;
	table[ID2D1DeviceContext5_CreateLayer_slot] = (void *)target_CreateLayer;
	table[ID2D1DeviceContext5_CreateColorContext_slot] = (void *)context_CreateColorContext;
	table[ID2D1DeviceContext5_CreateColorContextFromWicColorContext_slot] = (void *)context_CreateColorContextFromWicColorContext;
	table[ID2D1DeviceContext5_CreateColorContextFromDxgiColorSpace_slot] = (void *)context_CreateColorContextFromDxgiColorSpace;
	table[ID2D1DeviceContext5_CreateColorContextFromSimpleColorProfile_slot] = (void *)context_CreateColorContextFromSimpleColorProfile;
	table[ID2D1DeviceContext5_CreateMesh_slot] = (void *)target_CreateMesh;
	table[ID2D1DeviceContext5_FillMesh_slot] = (void *)target_FillMesh;
	table[ID2D1DeviceContext5_DrawLine_slot] = (void *)target_DrawLine;
	table[ID2D1DeviceContext5_DrawRectangle_slot] = (void *)target_DrawRectangle;
	table[ID2D1DeviceContext5_FillRectangle_slot] = (void *)target_FillRectangle;
	table[ID2D1DeviceContext5_DrawRoundedRectangle_slot] = (void *)target_DrawRoundedRectangle;
	table[ID2D1DeviceContext5_FillRoundedRectangle_slot] = (void *)target_FillRoundedRectangle;
	table[ID2D1DeviceContext5_DrawEllipse_slot] = (void *)target_DrawEllipse;
	table[ID2D1DeviceContext5_FillEllipse_slot] = (void *)target_FillEllipse;
	table[ID2D1DeviceContext5_DrawGeometry_slot] = (void *)target_DrawGeometry;
	table[ID2D1DeviceContext5_FillGeometry_slot] = (void *)target_FillGeometry;
	table[ID2D1DeviceContext5_FillOpacityMask_slot] = (void *)target_FillOpacityMask;
	table[ID2D1DeviceContext5_FillOpacityMask_91_slot] = (void *)context_FillOpacityMask;
	table[ID2D1DeviceContext5_CreateFilledGeometryRealization_slot] = (void *)context_CreateFilledGeometryRealization;
	table[ID2D1DeviceContext5_CreateStrokedGeometryRealization_slot] = (void *)context_CreateStrokedGeometryRealization;
	table[ID2D1DeviceContext5_DrawGeometryRealization_slot] = (void *)context_DrawGeometryRealization;
	table[ID2D1DeviceContext5_DrawBitmap_slot] = (void *)target_DrawBitmap;
	table[ID2D1DeviceContext5_DrawText_slot] = (void *)target_DrawText;
	table[ID2D1DeviceContext5_DrawTextLayout_slot] = (void *)target_DrawTextLayout;
	table[ID2D1DeviceContext5_DrawGlyphRun_slot] = (void *)target_DrawGlyphRun;
	table[ID2D1DeviceContext5_SetTransform_slot] = (void *)target_SetTransform;
	table[ID2D1DeviceContext5_GetTransform_slot] = (void *)target_GetTransform;
	table[ID2D1DeviceContext5_SetAntialiasMode_slot] = (void *)target_SetAntialiasMode;
	table[ID2D1DeviceContext5_GetAntialiasMode_slot] = (void *)target_GetAntialiasMode;
	table[ID2D1DeviceContext5_SetTextAntialiasMode_slot] = (void *)target_SetTextAntialiasMode;
	table[ID2D1DeviceContext5_GetTextAntialiasMode_slot] = (void *)target_GetTextAntialiasMode;
	table[ID2D1DeviceContext5_SetTextRenderingParams_slot] = (void *)target_SetTextRenderingParams;
	table[ID2D1DeviceContext5_GetTextRenderingParams_slot] = (void *)target_GetTextRenderingParams;
	table[ID2D1DeviceContext5_SetTags_slot] = (void *)target_SetTags;
	table[ID2D1DeviceContext5_GetTags_slot] = (void *)target_GetTags;
	table[ID2D1DeviceContext5_PushLayer_slot] = (void *)target_PushLayer;
	table[ID2D1DeviceContext5_PopLayer_slot] = (void *)target_PopLayer;
	table[ID2D1DeviceContext5_Flush_slot] = (void *)target_Flush;
	table[ID2D1DeviceContext5_SaveDrawingState_slot] = (void *)target_SaveDrawingState;
	table[ID2D1DeviceContext5_RestoreDrawingState_slot] = (void *)target_RestoreDrawingState;
	table[ID2D1DeviceContext5_PushAxisAlignedClip_slot] = (void *)target_PushAxisAlignedClip;
	table[ID2D1DeviceContext5_PopAxisAlignedClip_slot] = (void *)target_PopAxisAlignedClip;
	table[ID2D1DeviceContext5_Clear_slot] = (void *)target_Clear;
	table[ID2D1DeviceContext5_BeginDraw_slot] = (void *)target_BeginDraw;
	table[ID2D1DeviceContext5_EndDraw_slot] = (void *)target_EndDraw;
	table[ID2D1DeviceContext5_GetPixelFormat_slot] = (void *)target_GetPixelFormat;
	table[ID2D1DeviceContext5_SetDpi_slot] = (void *)target_SetDpi;
	table[ID2D1DeviceContext5_GetDpi_slot] = (void *)target_GetDpi;
	table[ID2D1DeviceContext5_GetSize_slot] = (void *)target_GetSize;
	table[ID2D1DeviceContext5_GetPixelSize_slot] = (void *)target_GetPixelSize;
	table[ID2D1DeviceContext5_GetMaximumBitmapSize_slot] = (void *)target_GetMaximumBitmapSize;
	table[ID2D1DeviceContext5_IsSupported_slot] = (void *)target_IsSupported;
}

static void set_context(void **table)
{
	set_target(table);
	table[ID2D1DeviceContext5_CreateBitmap_57_slot] = (void *)target_CreateBitmap1;
	table[ID2D1DeviceContext5_CreateBitmapFromWicBitmap_58_slot] = (void *)target_CreateBitmapFromWicBitmap1;
	table[ID2D1DeviceContext5_CreateBitmapFromDxgiSurface_slot] = (void *)target_CreateBitmapFromDxgiSurface;
	table[ID2D1DeviceContext5_CreateGradientStopCollection_64_slot] = (void *)target_CreateGradientStopCollection1;
	table[ID2D1DeviceContext5_CreateImageBrush_slot] = (void *)target_CreateImageBrush;
	table[ID2D1DeviceContext5_CreateBitmapBrush_66_slot] = (void *)target_CreateBitmapBrush1;
	table[ID2D1DeviceContext5_IsDxgiFormatSupported_slot] = (void *)context_IsDxgiFormatSupported;
	table[ID2D1DeviceContext5_IsBufferPrecisionSupported_slot] = (void *)context_IsBufferPrecisionSupported;
	table[ID2D1DeviceContext5_GetImageLocalBounds_slot] = (void *)context_GetImageLocalBounds;
	table[ID2D1DeviceContext5_CreateEffect_slot] = (void *)context_CreateEffect;
	table[ID2D1DeviceContext5_GetImageWorldBounds_slot] = (void *)context_GetImageWorldBounds;
	table[ID2D1DeviceContext5_GetGlyphRunWorldBounds_slot] = (void *)context_GetGlyphRunWorldBounds;
	table[ID2D1DeviceContext5_GetDevice_slot] = (void *)context_GetDevice;
	table[ID2D1DeviceContext5_SetTarget_slot] = (void *)context_SetTarget;
	table[ID2D1DeviceContext5_GetTarget_slot] = (void *)context_GetTarget;
	table[ID2D1DeviceContext5_CreateCommandList_slot] = (void *)context_CreateCommandList;
	table[ID2D1DeviceContext5_SetRenderingControls_slot] = (void *)context_SetRenderingControls;
	table[ID2D1DeviceContext5_GetRenderingControls_slot] = (void *)context_GetRenderingControls;
	table[ID2D1DeviceContext5_SetPrimitiveBlend_slot] = (void *)context_SetPrimitiveBlend;
	table[ID2D1DeviceContext5_GetPrimitiveBlend_slot] = (void *)context_GetPrimitiveBlend;
	table[ID2D1DeviceContext5_SetUnitMode_slot] = (void *)context_SetUnitMode;
	table[ID2D1DeviceContext5_GetUnitMode_slot] = (void *)context_GetUnitMode;
	table[ID2D1DeviceContext5_DrawGlyphRun_82_slot] = (void *)target_DrawGlyphRun1;
	table[ID2D1DeviceContext5_DrawImage_slot] = (void *)target_DrawImage;
	table[ID2D1DeviceContext5_DrawBitmap_85_slot] = (void *)target_DrawBitmap1;
	table[ID2D1DeviceContext5_PushLayer_86_slot] = (void *)target_PushLayer1;
}

/* ID2D1DeviceContext6 adds one method after those of ID2D1DeviceContext5, which programs reach once they find the newer interface. */
enum { ID2D1DeviceContext6_BlendImage_slot = ID2D1DeviceContext5_methods, context_methods };

static void STDMETHODCALLTYPE context_BlendImage(void *iface, ID2D1Image *image, D2D1_BLEND_MODE mode, const D2D1_POINT_2F *offset,
	const D2D1_RECT_F *rect, D2D1_INTERPOLATION_MODE interpolation)
{
	struct target *self = target_of(iface);
	self->composite = BLEND_MODES + (UINT32)mode;
	draw_image(self, image, offset, rect, interpolation);
	self->composite = 0;
}

static void **make_context_table(void)
{
	void **table = ALLOC(context_methods * sizeof(void *));
	memcpy(table, ID2D1DeviceContext5_table, ID2D1DeviceContext5_methods * sizeof(void *));
	table[ID2D1DeviceContext6_BlendImage_slot] = (void *)context_BlendImage;
	return table;
}

/* A render target's table: set_target fills every slot of a device context, so it holds them all, past those of its own interface. */
static void **make_target_table(void *const *stubs, size_t count)
{
	void **table = ALLOC(ID2D1DeviceContext5_methods * sizeof(void *));
	memcpy(table, ID2D1DeviceContext5_table, ID2D1DeviceContext5_methods * sizeof(void *));
	memcpy(table, stubs, count * sizeof(void *));
	return table;
}

static void build_tables(void)
{
	build_geometry_tables();
	build_resource_tables();
	command_list_table[ID2D1CommandList_Stream_slot] = (void *)command_list_Stream;
	make_byte_half();
	hwnd_table = make_target_table(ID2D1HwndRenderTarget_table, ID2D1HwndRenderTarget_methods);
	set_target(hwnd_table);
	hwnd_table[ID2D1HwndRenderTarget_CheckWindowState_slot] = (void *)hwnd_CheckWindowState;
	hwnd_table[ID2D1HwndRenderTarget_Resize_slot] = (void *)hwnd_Resize;
	hwnd_table[ID2D1HwndRenderTarget_GetHwnd_slot] = (void *)hwnd_GetHwnd;
	dcrt_table = make_target_table(ID2D1DCRenderTarget_table, ID2D1DCRenderTarget_methods);
	set_target(dcrt_table);
	dcrt_table[ID2D1DCRenderTarget_BindDC_slot] = (void *)dcrt_BindDC;
	bitmaprt_table = make_target_table(ID2D1BitmapRenderTarget_table, ID2D1BitmapRenderTarget_methods);
	set_target(bitmaprt_table);
	bitmaprt_table[ID2D1BitmapRenderTarget_GetBitmap_slot] = (void *)bitmaprt_GetBitmap;
	rt_table = make_target_table(ID2D1DCRenderTarget_table, ID2D1DCRenderTarget_methods);
	set_target(rt_table);
	context_table = make_context_table();
	set_context(context_table);
	context_secondary_table = make_context_table();
	set_context(context_secondary_table);
	gdi_table = make_table(ID2D1GdiInteropRenderTarget_table, ID2D1GdiInteropRenderTarget_methods);
	gdi_table[0] = (void *)target_QueryInterface;
	gdi_table[1] = (void *)target_AddRef;
	gdi_table[2] = (void *)target_Release;
	gdi_table[ID2D1GdiInteropRenderTarget_GetDC_slot] = (void *)gdi_GetDC;
	gdi_table[ID2D1GdiInteropRenderTarget_ReleaseDC_slot] = (void *)gdi_ReleaseDC;
	composition_table = ALLOC(COMPOSITION_METHODS * sizeof(void *));
	memcpy(composition_table, composition_unseen, sizeof(composition_unseen));
	composition_table[0] = (void *)target_QueryInterface;
	composition_table[1] = (void *)target_AddRef;
	composition_table[2] = (void *)target_Release;
	composition_table[COMPOSITION_TARGET_SLOT] = (void *)composition_Target;
	composition_table[COMPOSITION_BATCH_SLOT] = (void *)composition_Batch;
	composition_table[COMPOSITION_DRAWING_AREA_SLOT] = (void *)composition_DrawingArea;
	composition_table[COMPOSITION_VIEW_SLOT] = (void *)composition_View;
	composition_table[COMPOSITION_CLIP_SLOT] = (void *)composition_Clip;
	bitmap_table[ID2D1Bitmap1_CopyFromRenderTarget_slot] = (void *)bitmap_CopyFromRenderTarget;

	device_table = ALLOC(device_methods * sizeof(void *));
	memcpy(device_table, ID2D1Device4_table, ID2D1Device4_methods * sizeof(void *));
	device_table[ID2D1Device5_CreateDeviceContext_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device6_CreateDeviceContext_slot] = (void *)device_CreateDeviceContext;
	set_resource(device_table);
	device_table[0] = (void *)device_QueryInterface;
	static void *const device_private_methods[] = {(void *)device_QueryInterface, (void *)device_private_AddRef,
		(void *)device_private_Release, (void *)device_private_method3, (void *)device_private_method4, (void *)device_private_TrimCaches,
		(void *)device_private_ClearProtectedResources};
	device_private_table = make_table(device_private_methods, ARRAYSIZE(device_private_methods));
	device_table[ID2D1Device4_CreateDeviceContext_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device4_SetMaximumTextureMemory_slot] = (void *)device_SetMaximumTextureMemory;
	device_table[ID2D1Device4_GetMaximumTextureMemory_slot] = (void *)device_GetMaximumTextureMemory;
	device_table[ID2D1Device4_ClearResources_slot] = (void *)device_ClearResources;
	device_table[ID2D1Device4_GetRenderingPriority_slot] = (void *)device_GetRenderingPriority;
	device_table[ID2D1Device4_SetRenderingPriority_slot] = (void *)device_SetRenderingPriority;
	device_table[ID2D1Device4_CreateDeviceContext_11_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device4_CreateDeviceContext_12_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device4_FlushDeviceContexts_slot] = (void *)device_FlushDeviceContexts;
	device_table[ID2D1Device4_GetDxgiDevice_slot] = (void *)device_GetDxgiDevice;
	device_table[ID2D1Device4_CreateDeviceContext_15_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device4_CreateDeviceContext_16_slot] = (void *)device_CreateDeviceContext;
	device_table[ID2D1Device4_SetMaximumColorGlyphCacheMemory_slot] = (void *)device_SetMaximumColorGlyphCacheMemory;
	device_table[ID2D1Device4_GetMaximumColorGlyphCacheMemory_slot] = (void *)device_GetMaximumColorGlyphCacheMemory;

	factory_table = make_table(ID2D1Factory7_table, ID2D1Factory7_methods);
	factory_table[0] = (void *)factory_QueryInterface;
	factory_table[1] = (void *)factory_AddRef;
	factory_table[2] = (void *)factory_Release;
	factory_table[ID2D1Factory7_ReloadSystemMetrics_slot] = (void *)factory_ReloadSystemMetrics;
	factory_table[ID2D1Factory7_GetDesktopDpi_slot] = (void *)factory_GetDesktopDpi;
	factory_table[ID2D1Factory7_CreateRectangleGeometry_slot] = (void *)factory_CreateRectangleGeometry;
	factory_table[ID2D1Factory7_CreateRoundedRectangleGeometry_slot] = (void *)factory_CreateRoundedRectangleGeometry;
	factory_table[ID2D1Factory7_CreateEllipseGeometry_slot] = (void *)factory_CreateEllipseGeometry;
	factory_table[ID2D1Factory7_CreateGeometryGroup_slot] = (void *)factory_CreateGeometryGroup;
	factory_table[ID2D1Factory7_CreateTransformedGeometry_slot] = (void *)factory_CreateTransformedGeometry;
	factory_table[ID2D1Factory7_CreatePathGeometry_slot] = (void *)factory_CreatePathGeometry;
	factory_table[ID2D1Factory7_CreateStrokeStyle_slot] = (void *)factory_CreateStrokeStyle;
	factory_table[ID2D1Factory7_CreateDrawingStateBlock_slot] = (void *)factory_CreateDrawingStateBlock;
	factory_table[ID2D1Factory7_CreateWicBitmapRenderTarget_slot] = (void *)factory_CreateWicBitmapRenderTarget;
	factory_table[ID2D1Factory7_CreateHwndRenderTarget_slot] = (void *)factory_CreateHwndRenderTarget;
	factory_table[ID2D1Factory7_CreateDxgiSurfaceRenderTarget_slot] = (void *)factory_CreateDxgiSurfaceRenderTarget;
	factory_table[ID2D1Factory7_CreateDCRenderTarget_slot] = (void *)factory_CreateDCRenderTarget;
	factory_table[ID2D1Factory7_CreateDevice_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateStrokeStyle_18_slot] = (void *)factory_CreateStrokeStyle1;
	factory_table[ID2D1Factory7_CreatePathGeometry_19_slot] = (void *)factory_CreatePathGeometry;
	factory_table[ID2D1Factory7_CreateDrawingStateBlock_20_slot] = (void *)factory_CreateDrawingStateBlock1;
	factory_table[ID2D1Factory7_RegisterEffectFromStream_slot] = (void *)factory_RegisterEffectFromStream;
	factory_table[ID2D1Factory7_RegisterEffectFromString_slot] = (void *)factory_RegisterEffectFromString;
	factory_table[ID2D1Factory7_GetEffectProperties_slot] = (void *)factory_GetEffectProperties;
	factory_table[ID2D1Factory7_UnregisterEffect_slot] = (void *)factory_UnregisterEffect;
	factory_table[ID2D1Factory7_GetRegisteredEffects_slot] = (void *)factory_GetRegisteredEffects;
	factory_table[ID2D1Factory7_CreateDevice_27_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateDevice_28_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateDevice_29_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateDevice_30_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateDevice_31_slot] = (void *)factory_CreateDevice;
	factory_table[ID2D1Factory7_CreateDevice_32_slot] = (void *)factory_CreateDevice;
	multithread_table = make_table(ID2D1Multithread_table, ID2D1Multithread_methods);
	multithread_table[0] = (void *)multithread_QueryInterface;
	multithread_table[1] = (void *)factory_AddRef;
	multithread_table[2] = (void *)factory_Release;
	multithread_table[ID2D1Multithread_GetMultithreadProtected_slot] = (void *)multithread_GetMultithreadProtected;
	multithread_table[ID2D1Multithread_Enter_slot] = (void *)multithread_Enter;
	multithread_table[ID2D1Multithread_Leave_slot] = (void *)multithread_Leave;
	static void *const private_methods[] = {(void *)factory_QueryInterface, (void *)factory_AddRef, (void *)factory_Release,
		(void *)private_method3, (void *)private_method4, (void *)private_method5, (void *)private_SetFlag, (void *)private_method7,
		(void *)private_method8, (void *)private_method9, (void *)private_method10, (void *)private_method11, (void *)private_method12,
		(void *)private_method13, (void *)private_method14, (void *)private_CreateDevice};
	private_table = make_table(private_methods, ARRAYSIZE(private_methods));
}

/* ---- the exports ---- */
static INIT_ONCE tables_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK tables_ready(INIT_ONCE *once, void *parameter, void **context)
{
	build_tables();
	return TRUE;
}

HRESULT WINAPI D2D1CreateFactory(D2D1_FACTORY_TYPE type, REFIID riid, const D2D1_FACTORY_OPTIONS *options, void **out)
{
	struct factory *factory;
	HRESULT hr;
	if (!out)
		return E_POINTER;
	*out = NULL;
	InitOnceExecuteOnce(&tables_once, tables_ready, NULL, NULL);
	if (!(factory = ALLOC(sizeof(*factory))))
		return E_OUTOFMEMORY;
	factory->vtbl = factory_table;
	factory->multithread = multithread_table;
	factory->private_face = private_table;
	factory->refs = 1;
	factory->type = type;
	InitializeCriticalSection(&factory->lock);
	hr = factory_QueryInterface(factory, riid, out);
	factory_Release(factory);
	return hr;
}

HRESULT WINAPI D2D1CreateDevice(IDXGIDevice *dxgi, const D2D1_CREATION_PROPERTIES *properties, ID2D1Device **out)
{
	ID2D1Factory1 *factory = NULL;
	HRESULT hr = D2D1CreateFactory(properties && properties->threadingMode == D2D1_THREADING_MODE_MULTI_THREADED ? D2D1_FACTORY_TYPE_MULTI_THREADED :
		D2D1_FACTORY_TYPE_SINGLE_THREADED, &IID_ID2D1Factory1, NULL, (void **)&factory);
	if (FAILED(hr))
		return hr;
	hr = make_device((IUnknown *)factory, (IUnknown *)dxgi, out);
	factory_Release(factory);
	return hr;
}

HRESULT WINAPI D2D1CreateDeviceContext(IDXGISurface *surface, const D2D1_CREATION_PROPERTIES *properties, ID2D1DeviceContext **out)
{
	ID2D1Device *device = NULL;
	struct bitmap *bitmap = NULL;
	struct target *context;
	HRESULT hr = D2D1CreateDevice(NULL, properties, &device);
	if (FAILED(hr))
		return hr;
	hr = device_CreateDeviceContext(device, D2D1_DEVICE_CONTEXT_OPTIONS_NONE, out);
	object_Release(device);
	if (FAILED(hr))
		return hr;
	context = target_of(*out);
	if (SUCCEEDED(bitmap_from_dxgi(context, surface, NULL, &bitmap))) {
		context_SetTarget(context, (ID2D1Image *)bitmap);
		object_Release(bitmap);
	}
	return S_OK;
}

void WINAPI D2D1MakeRotateMatrix(FLOAT angle, D2D1_POINT_2F center, D2D1_MATRIX_3X2_F *matrix)
{
	float s, c;
	sincos_(angle * PI / 180, &s, &c);
	matrix->_11 = c;
	matrix->_12 = s;
	matrix->_21 = -s;
	matrix->_22 = c;
	matrix->_31 = center.x - center.x * c + center.y * s;
	matrix->_32 = center.y - center.x * s - center.y * c;
}

void WINAPI D2D1MakeSkewMatrix(FLOAT angle_x, FLOAT angle_y, D2D1_POINT_2F center, D2D1_MATRIX_3X2_F *matrix)
{
	float sx, cx, sy, cy;
	sincos_(angle_x * PI / 180, &sx, &cx);
	sincos_(angle_y * PI / 180, &sy, &cy);
	matrix->_11 = 1;
	matrix->_12 = cy != 0 ? sy / cy : 0;
	matrix->_21 = cx != 0 ? sx / cx : 0;
	matrix->_22 = 1;
	matrix->_31 = -center.y * matrix->_21;
	matrix->_32 = -center.x * matrix->_12;
}

BOOL WINAPI D2D1IsMatrixInvertible(const D2D1_MATRIX_3X2_F *matrix)
{
	return matrix->_11 * matrix->_22 - matrix->_12 * matrix->_21 != 0;
}

BOOL WINAPI D2D1InvertMatrix(D2D1_MATRIX_3X2_F *matrix)
{
	D2D1_MATRIX_3X2_F inverse;
	if (!invert(matrix, &inverse))
		return FALSE;
	*matrix = inverse;
	return TRUE;
}

void WINAPI D2D1SinCos(FLOAT angle, FLOAT *s, FLOAT *c)
{
	sincos_(angle, s, c);
}

FLOAT WINAPI D2D1Tan(FLOAT angle)
{
	float s, c;
	sincos_(angle, &s, &c);
	return c != 0 ? s / c : 0;
}

FLOAT WINAPI D2D1Vec3Length(FLOAT x, FLOAT y, FLOAT z)
{
	return fsqrt(x * x + y * y + z * z);
}

/* The natural logarithm from the exponent and the mantissa of the float, and e^x from a power of two and a short series: enough for
 * color curves. */
static float flog(float x)
{
	union { float f; UINT32 bits; } value = {x};
	const int exponent = (int)((value.bits >> 23) & 0xff) - 127;
	float m, t, t2;
	value.bits = (value.bits & 0x7fffff) | 0x3f800000;
	m = value.f;
	/* log(m) for m in [1, 2) through atanh: log(m) = 2 atanh((m - 1) / (m + 1)). */
	t = (m - 1) / (m + 1);
	t2 = t * t;
	return 2 * t * (1 + t2 * (1.0f / 3 + t2 * (1.0f / 5 + t2 * (1.0f / 7 + t2 / 9)))) + exponent * 0.6931471806f;
}

static float fexp(float x)
{
	union { float f; UINT32 bits; } scale;
	int k;
	float r, sum;
	if (x < -87) return 0;
	if (x > 88) x = 88;
	k = (int)(x / 0.6931471806f + (x < 0 ? -0.5f : 0.5f));
	r = x - k * 0.6931471806f;
	sum = 1 + r * (1 + r / 2 * (1 + r / 3 * (1 + r / 4 * (1 + r / 5 * (1 + r / 6)))));
	scale.bits = (UINT32)(k + 127) << 23;
	return sum * scale.f;
}

static float fpow(float x, float y)
{
	return x <= 0 ? 0 : fexp(y * flog(x));
}

/* sRGB and scRGB, the two spaces of Direct2D: the standard curves both ways, alpha untouched. */
static float linear_to_srgb(float v)
{
	return v <= 0.0031308f ? v * 12.92f : 1.055f * fpow(v, 1 / 2.4f) - 0.055f;
}

static float srgb_to_linear(float v)
{
	return v <= 0.04045f ? v / 12.92f : fpow((v + 0.055f) / 1.055f, 2.4f);
}

D2D1_COLOR_F WINAPI D2D1ConvertColorSpace(D2D1_COLOR_SPACE source, D2D1_COLOR_SPACE destination, const D2D1_COLOR_F *color)
{
	D2D1_COLOR_F result = *color;
	if (source == D2D1_COLOR_SPACE_SRGB && destination == D2D1_COLOR_SPACE_SCRGB) {
		result.r = srgb_to_linear(color->r);
		result.g = srgb_to_linear(color->g);
		result.b = srgb_to_linear(color->b);
	} else if (source == D2D1_COLOR_SPACE_SCRGB && destination == D2D1_COLOR_SPACE_SRGB) {
		result.r = linear_to_srgb(color->r);
		result.g = linear_to_srgb(color->g);
		result.b = linear_to_srgb(color->b);
	}
	return result;
}

FLOAT WINAPI D2D1ComputeMaximumScaleFactor(const D2D1_MATRIX_3X2_F *matrix)
{
	/* The larger singular value of the 2x2 part. */
	const float a = matrix->_11, b = matrix->_12, c = matrix->_21, d = matrix->_22;
	const float s1 = a * a + b * b + c * c + d * d, s2 = fsqrt((a * a + b * b - c * c - d * d) * (a * a + b * b - c * c - d * d) +
		4 * (a * c + b * d) * (a * c + b * d));
	return fsqrt((s1 + s2) / 2);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(instance);
		InitializeCriticalSection(&queue_lock);
		InitializeCriticalSection(&bitmaps_lock);
	}
	return TRUE;
}
