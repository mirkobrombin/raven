/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ---- streaming a command list ----
 * ID2D1CommandList::Stream tells a program's own sink what a list holds, as programs that print or export a drawing ask. The list keeps
 * the commands as they went to the host, so the brushes, stroke styles, shapes and bitmaps handed to the sink are made anew from them.
 * An ellipse is a path by then, and what an effect drew is a bitmap. The headers declare the sink for C++ alone. */
struct sink_methods {
	void *unknown[3];
	HRESULT (STDMETHODCALLTYPE *BeginDraw)(void *);
	HRESULT (STDMETHODCALLTYPE *EndDraw)(void *);
	HRESULT (STDMETHODCALLTYPE *SetAntialiasMode)(void *, D2D1_ANTIALIAS_MODE);
	HRESULT (STDMETHODCALLTYPE *SetTags)(void *, D2D1_TAG, D2D1_TAG);
	HRESULT (STDMETHODCALLTYPE *SetTextAntialiasMode)(void *, D2D1_TEXT_ANTIALIAS_MODE);
	HRESULT (STDMETHODCALLTYPE *SetTextRenderingParams)(void *, IDWriteRenderingParams *);
	HRESULT (STDMETHODCALLTYPE *SetTransform)(void *, const D2D1_MATRIX_3X2_F *);
	HRESULT (STDMETHODCALLTYPE *SetPrimitiveBlend)(void *, D2D1_PRIMITIVE_BLEND);
	HRESULT (STDMETHODCALLTYPE *SetUnitMode)(void *, D2D1_UNIT_MODE);
	HRESULT (STDMETHODCALLTYPE *Clear)(void *, const D2D1_COLOR_F *);
	HRESULT (STDMETHODCALLTYPE *DrawGlyphRun)(void *, D2D1_POINT_2F, const DWRITE_GLYPH_RUN *, const DWRITE_GLYPH_RUN_DESCRIPTION *, void *brush,
		DWRITE_MEASURING_MODE);
	HRESULT (STDMETHODCALLTYPE *DrawLine)(void *, D2D1_POINT_2F, D2D1_POINT_2F, void *brush, FLOAT width, void *style);
	HRESULT (STDMETHODCALLTYPE *DrawGeometry)(void *, void *geometry, void *brush, FLOAT width, void *style);
	HRESULT (STDMETHODCALLTYPE *DrawRectangle)(void *, const D2D1_RECT_F *, void *brush, FLOAT width, void *style);
	HRESULT (STDMETHODCALLTYPE *DrawBitmap)(void *, void *bitmap, const D2D1_RECT_F *, FLOAT opacity, D2D1_INTERPOLATION_MODE, const D2D1_RECT_F *,
		const D2D1_MATRIX_4X4_F *);
	HRESULT (STDMETHODCALLTYPE *DrawImage)(void *, void *image, const D2D1_POINT_2F *, const D2D1_RECT_F *, D2D1_INTERPOLATION_MODE, D2D1_COMPOSITE_MODE);
	HRESULT (STDMETHODCALLTYPE *DrawGdiMetafile)(void *, void *metafile, const D2D1_POINT_2F *);
	HRESULT (STDMETHODCALLTYPE *FillMesh)(void *, void *mesh, void *brush);
	HRESULT (STDMETHODCALLTYPE *FillOpacityMask)(void *, void *mask, void *brush, const D2D1_RECT_F *, const D2D1_RECT_F *);
	HRESULT (STDMETHODCALLTYPE *FillGeometry)(void *, void *geometry, void *brush, void *opacity_brush);
	HRESULT (STDMETHODCALLTYPE *FillRectangle)(void *, const D2D1_RECT_F *, void *brush);
	HRESULT (STDMETHODCALLTYPE *PushAxisAlignedClip)(void *, const D2D1_RECT_F *, D2D1_ANTIALIAS_MODE);
	HRESULT (STDMETHODCALLTYPE *PushLayer)(void *, const D2D1_LAYER_PARAMETERS1 *, void *layer);
	HRESULT (STDMETHODCALLTYPE *PopAxisAlignedClip)(void *);
	HRESULT (STDMETHODCALLTYPE *PopLayer)(void *);
	/* ID2D1CommandSink1 */
	HRESULT (STDMETHODCALLTYPE *SetPrimitiveBlend1)(void *, D2D1_PRIMITIVE_BLEND);
};

/* A list being told to a sink, and the state the sink was last given. */
struct stream {
	void *sink;
	const struct sink_methods *to;
	const struct command_list *list;
	BOOL placed;
	D2D1_MATRIX_3X2_F transform;
	UINT32 antialias, blend, text_antialias;
};

enum { UNSAID = 0xffffffff };

/* The brush of a command, NULL when it cannot be made; `data` moves past its stops. */
static struct brush *brush_again(IUnknown *factory, const struct record *record, float opacity, const float **data)
{
	const struct command *command = &record->command;
	const D2D1_BRUSH_PROPERTIES properties = {opacity, matrix_of(command->brush_transform)};
	const float *points = command->brush_points;
	const D2D1_POINT_2F first = {points[0], points[1]}, second = {points[2], points[3]};
	const int kind = command->brush == BRUSH_SOLID ? KIND_SOLID : command->brush == BRUSH_LINEAR ? KIND_LINEAR : command->brush == BRUSH_RADIAL ? KIND_RADIAL :
		command->source[2] > 0 ? KIND_IMAGE : KIND_BITMAP;
	struct brush *brush = make_brush(factory, kind, &properties);
	if (!brush)
		return NULL;
	if (kind == KIND_SOLID) {
		const D2D1_COLOR_F color = {command->color[0], command->color[1], command->color[2], command->color[3]};
		brush->color = color;
	} else if (kind == KIND_LINEAR || kind == KIND_RADIAL) {
		/* A stop is its position and its color, five numbers as in the command. */
		if (FAILED(make_stops(factory, (const D2D1_GRADIENT_STOP *)*data, command->stops, D2D1_GAMMA_2_2, (D2D1_EXTEND_MODE)command->extend_x,
				(void **)&brush->stops))) {
			object_Release(brush);
			return NULL;
		}
		*data += command->stops * 5;
		brush->start = brush->center = first;
		brush->end = brush->offset = second;
		brush->radius_x = points[4];
		brush->radius_y = points[5];
	} else {
		D2D1_MATRIX_3X2_F scale = identity;
		if (!record->source) {
			object_Release(brush);
			return NULL;
		}
		/* The command's matrix starts from the bitmap's pixels, the brush's from its size. */
		scale._11 = record->source->dpi_x / 96;
		scale._22 = record->source->dpi_y / 96;
		brush->transform = multiply(&scale, &properties.transform);
		brush_SetBitmap(brush, (ID2D1Bitmap *)record->source);
		brush->extend_x = (D2D1_EXTEND_MODE)command->extend_x;
		brush->extend_y = (D2D1_EXTEND_MODE)command->extend_y;
		brush->interpolation = (D2D1_INTERPOLATION_MODE)command->interpolation;
		if (kind == KIND_IMAGE) {
			const D2D1_RECT_F source = {command->source[0], command->source[1], command->source[0] + command->source[2], command->source[1] + command->source[3]};
			brush_SetSourceRectangle(brush, &source);
		}
	}
	return brush;
}

/* The style of a stroke, NULL for a plain one; `data` moves past its dashes, which are lengths in a command and widths in a style. */
static HRESULT stroke_again(IUnknown *factory, const struct command *command, const float **data, void **style)
{
	const float width = command->stroke_width > 0 ? command->stroke_width : 1;
	const D2D1_STROKE_STYLE_PROPERTIES1 properties = {(D2D1_CAP_STYLE)command->start_cap, (D2D1_CAP_STYLE)command->end_cap,
		(D2D1_CAP_STYLE)command->dash_cap, (D2D1_LINE_JOIN)command->line_join, command->miter_limit,
		command->dashes ? D2D1_DASH_STYLE_CUSTOM : D2D1_DASH_STYLE_SOLID, command->dash_offset / width, D2D1_STROKE_TRANSFORM_TYPE_NORMAL};
	float dashes[64];
	UINT32 index;
	*style = NULL;
	for (index = 0; index < command->dashes && index < ARRAYSIZE(dashes); ++index)
		dashes[index] = (*data)[index] / width;
	*data += command->dashes;
	if (!command->dashes && !command->start_cap && !command->end_cap && !command->dash_cap && !command->line_join && command->miter_limit == 10)
		return S_OK;
	return make_stroke(factory, &properties, dashes, index, style);
}

static struct geometry *geometry_again(IUnknown *factory, const struct command *command, const float *data)
{
	const struct path path = {(float *)data, command->path_floats, 0, command->fill_mode ? D2D1_FILL_MODE_WINDING : D2D1_FILL_MODE_ALTERNATE};
	struct geometry *geometry = make_geometry(factory, GEOMETRY_PATH);
	UINT32 at;
	if (!geometry)
		return NULL;
	if (!path_copy(&geometry->path, &path)) {
		object_Release(geometry);
		return NULL;
	}
	geometry->state = 2;
	/* A figure starts with a move and ends with a close, which are no segments. */
	for (at = 0; at < path.count;) {
		const UINT32 verb = (UINT32)data[at];
		geometry->figures += verb == 0;
		geometry->segments += verb != 0 && verb != 4;
		at += verb == 4 ? 1 : verb == 3 ? 7 : verb == 2 ? 5 : 3;
	}
	return geometry;
}

/* Whether a path is what path_rectangle() makes of a rectangle. */
static BOOL is_rectangle(const float *path, UINT32 count, D2D1_RECT_F *rect)
{
	const D2D1_RECT_F read = count == 13 ? (D2D1_RECT_F){path[1], path[2], path[4], path[8]} : (D2D1_RECT_F){0};
	*rect = read;
	return count == 13 && path[0] == 0 && path[3] == 1 && path[6] == 1 && path[9] == 1 && path[12] == 4 &&
		path[5] == read.top && path[7] == read.right && path[10] == read.left && path[11] == read.bottom;
}

/* Gives the sink the transform, in the program's units: a command's ends in pixels. */
static HRESULT stream_place(struct stream *self, D2D1_MATRIX_3X2_F m)
{
	const struct bitmap *pixels = self->list->bitmap;
	D2D1_MATRIX_3X2_F scale = identity;
	if (pixels) {
		scale._11 = 96 / pixels->dpi_x;
		scale._22 = 96 / pixels->dpi_y;
	}
	m = multiply(&m, &scale);
	if (self->placed && !memcmp(&m, &self->transform, sizeof(m)))
		return S_OK;
	self->placed = TRUE;
	self->transform = m;
	return self->to->SetTransform(self->sink, &m);
}

/* The blends past the first two are a later sink's. */
static HRESULT stream_blend(struct stream *self, UINT32 blend)
{
	void *newer = NULL;
	HRESULT result;
	if (blend == self->blend)
		return S_OK;
	self->blend = blend;
	if (blend <= D2D1_PRIMITIVE_BLEND_COPY)
		return self->to->SetPrimitiveBlend(self->sink, (D2D1_PRIMITIVE_BLEND)blend);
	if (FAILED(result = IUnknown_QueryInterface((IUnknown *)self->sink, &IID_ID2D1CommandSink1, &newer)))
		return result;
	result = (*(const struct sink_methods **)newer)->SetPrimitiveBlend1(newer, (D2D1_PRIMITIVE_BLEND)blend);
	IUnknown_Release((IUnknown *)newer);
	return result;
}

static HRESULT stream_antialias(struct stream *self, D2D1_ANTIALIAS_MODE mode)
{
	if (self->antialias == (UINT32)mode)
		return S_OK;
	self->antialias = mode;
	return self->to->SetAntialiasMode(self->sink, mode);
}

static HRESULT stream_path(struct stream *self, const struct record *record)
{
	const struct command *command = &record->command;
	IUnknown *const factory = self->list->base.factory;
	const BOOL stroke = command->op == OP_STROKE_PATH;
	const float *data = (const float *)record->data;
	struct brush *const brush = brush_again(factory, record, command->opacity, &data);
	struct geometry *geometry = NULL;
	void *style = NULL;
	D2D1_RECT_F rect;
	HRESULT result = E_OUTOFMEMORY;
	if (!brush || (stroke && FAILED(stroke_again(factory, command, &data, &style))))
		;
	else if (is_rectangle(data, command->path_floats, &rect))
		result = stroke ? self->to->DrawRectangle(self->sink, &rect, brush, command->stroke_width, style) : self->to->FillRectangle(self->sink, &rect, brush);
	else if (stroke && command->path_floats == 6 && data[0] == 0 && data[3] == 1) {
		const D2D1_POINT_2F from = {data[1], data[2]}, to = {data[4], data[5]};
		result = self->to->DrawLine(self->sink, from, to, brush, command->stroke_width, style);
	} else if ((geometry = geometry_again(factory, command, data)))
		result = stroke ? self->to->DrawGeometry(self->sink, geometry, brush, command->stroke_width, style) :
			self->to->FillGeometry(self->sink, geometry, brush, NULL);
	if (geometry)
		object_Release(geometry);
	if (style)
		object_Release(style);
	if (brush)
		object_Release(brush);
	return result;
}
