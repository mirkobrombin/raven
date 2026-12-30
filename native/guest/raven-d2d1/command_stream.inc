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
