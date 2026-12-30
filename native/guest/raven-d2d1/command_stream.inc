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

static HRESULT stream_bitmap(struct stream *self, const struct record *record)
{
	const struct command *command = &record->command;
	struct bitmap *const bitmap = record->source;
	const float *from = command->source;
	D2D1_RECT_F source, destination = {command->rect[0], command->rect[1], command->rect[2], command->rect[3]};
	if (!bitmap)
		return S_OK;
	source.left = from[0] * 96 / bitmap->dpi_x;
	source.top = from[1] * 96 / bitmap->dpi_y;
	source.right = (from[0] + from[2]) * 96 / bitmap->dpi_x;
	source.bottom = (from[1] + from[3]) * 96 / bitmap->dpi_y;
	if (command->blend < COMPOSITE_MODES)
		return self->to->DrawBitmap(self->sink, bitmap, &destination, command->opacity, (D2D1_INTERPOLATION_MODE)command->interpolation, &source, NULL);
	/* With a composite mode it is an image, which the transform stretches. */
	if (source.right > source.left && source.bottom > source.top) {
		const D2D1_POINT_2F corner = {0, 0};
		const D2D1_MATRIX_3X2_F m = matrix_of(command->transform);
		D2D1_MATRIX_3X2_F stretch = identity;
		HRESULT result;
		stretch._11 = (destination.right - destination.left) / (source.right - source.left);
		stretch._22 = (destination.bottom - destination.top) / (source.bottom - source.top);
		stretch._31 = destination.left;
		stretch._32 = destination.top;
		if (FAILED(result = stream_place(self, multiply(&stretch, &m))))
			return result;
		return self->to->DrawImage(self->sink, bitmap, &corner, &source, (D2D1_INTERPOLATION_MODE)command->interpolation,
			(D2D1_COMPOSITE_MODE)(command->blend - COMPOSITE_MODES));
	}
	return S_OK;
}

/* Glyphs, or the coverage of a mask, which becomes a bitmap of that alpha. */
static HRESULT stream_mask(struct stream *self, const struct record *record)
{
	const struct command *command = &record->command;
	IUnknown *const factory = self->list->base.factory;
	const float *data = (const float *)record->data;
	const D2D1_SIZE_U size = {command->mask_width, command->mask_height};
	const D2D1_PIXEL_FORMAT format = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED};
	const D2D1_RECT_F all = {command->rect[0], command->rect[1], command->rect[0] + size.width, command->rect[1] + size.height};
	const D2D1_RECT_F whole = {0, 0, (float)size.width, (float)size.height};
	struct brush *const brush = brush_again(factory, record, command->opacity, &data);
	struct bitmap *mask = NULL;
	BYTE *pixels = NULL;
	HRESULT result = E_OUTOFMEMORY;
	if (brush && record->run) {
		const UINT32 mode = record->aliased ? D2D1_TEXT_ANTIALIAS_MODE_ALIASED : D2D1_TEXT_ANTIALIAS_MODE_DEFAULT;
		result = S_OK;
		if (mode != self->text_antialias)
			result = self->to->SetTextAntialiasMode(self->sink, (D2D1_TEXT_ANTIALIAS_MODE)(self->text_antialias = mode));
		if (SUCCEEDED(result))
			result = self->to->DrawGlyphRun(self->sink, record->baseline, record->run, NULL, brush, record->measuring);
	} else if (brush && (mask = make_bitmap(factory, size, format, 96, 96, D2D1_BITMAP_OPTIONS_NONE)) &&
		(pixels = ALLOC((size_t)size.width * size.height * 4))) {
		UINT32 index;
		for (index = 0; index < size.width * size.height; ++index)
			pixels[index * 4 + 3] = ((const BYTE *)data)[index];
		canvas_pixels(mask->surface, 0, 0, size.width, size.height, pixels, size.width * 4, 1);
		/* An opacity mask is drawn without antialiasing alone. */
		if (SUCCEEDED(result = stream_antialias(self, D2D1_ANTIALIAS_MODE_ALIASED)))
			result = self->to->FillOpacityMask(self->sink, mask, brush, &all, &whole);
	}
	FREE(pixels);
	if (mask)
		object_Release(mask);
	if (brush)
		object_Release(brush);
	return result;
}

static HRESULT stream_layer(struct stream *self, const struct record *record)
{
	const struct command *command = &record->command;
	IUnknown *const factory = self->list->base.factory;
	const float *data = (const float *)record->data;
	/* The opacity of the layer and of its brush are one number in the command. */
	struct brush *const brush = command->brush ? brush_again(factory, record, 1, &data) : NULL;
	struct geometry *const mask = command->path_floats ? geometry_again(factory, command, data) : NULL;
	const D2D1_LAYER_PARAMETERS1 layer = {{command->rect[0], command->rect[1], command->rect[2], command->rect[3]}, (ID2D1Geometry *)mask,
		command->antialias ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED, identity, command->opacity, (ID2D1Brush *)brush,
		D2D1_LAYER_OPTIONS1_NONE};
	const HRESULT result = (command->brush && !brush) || (command->path_floats && !mask) ? E_OUTOFMEMORY : self->to->PushLayer(self->sink, &layer, NULL);
	if (mask)
		object_Release(mask);
	if (brush)
		object_Release(brush);
	return result;
}

static HRESULT stream_record(struct stream *self, const struct record *record, BYTE *pushes, UINT32 *depth)
{
	const struct command *command = &record->command;
	const D2D1_RECT_F rect = {command->rect[0], command->rect[1], command->rect[2], command->rect[3]};
	const D2D1_COLOR_F color = {command->color[0], command->color[1], command->color[2], command->color[3]};
	const D2D1_ANTIALIAS_MODE mode = command->antialias ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED;
	HRESULT result;
	if (command->op == OP_POP) {
		if (!*depth)
			return S_OK;
		return pushes[--*depth] == OP_PUSH_LAYER ? self->to->PopLayer(self->sink) : self->to->PopAxisAlignedClip(self->sink);
	}
	if (command->op == OP_CLEAR)
		return self->to->Clear(self->sink, &color);
	if (FAILED(result = stream_place(self, matrix_of(command->transform))))
		return result;
	if (command->op == OP_PUSH_CLIP || command->op == OP_PUSH_LAYER) {
		pushes[(*depth)++] = (BYTE)command->op;
		return command->op == OP_PUSH_LAYER ? stream_layer(self, record) : self->to->PushAxisAlignedClip(self->sink, &rect, mode);
	}
	if (command->blend >= BLEND_MODES || (command->blend >= COMPOSITE_MODES && command->op != OP_DRAW_BITMAP))
		return unimplemented("ID2D1CommandList", "Stream of an image blended with what lies under it");
	if (FAILED(result = stream_antialias(self, mode)) || FAILED(result = stream_blend(self, command->blend < COMPOSITE_MODES ? command->blend : 0)))
		return result;
	return command->op == OP_DRAW_BITMAP ? stream_bitmap(self, record) : command->op == OP_FILL_MASK ? stream_mask(self, record) : stream_path(self, record);
}

/* The first failure of the sink ends the streaming and is its result. */
static HRESULT STDMETHODCALLTYPE command_list_Stream(void *iface, ID2D1CommandSink *to)
{
	struct command_list *list = iface;
	struct stream stream = {to, NULL, list, FALSE, identity, UNSAID, UNSAID, UNSAID};
	UINT32 index, depth = 0;
	BYTE *pushes;
	HRESULT result;
	if (!to)
		return E_INVALIDARG;
	if (!list->closed)
		return D2DERR_WRONG_STATE;
	if (!(pushes = ALLOC(list->record_count + 1)))
		return E_OUTOFMEMORY;
	stream.to = *(const struct sink_methods **)to;
	result = stream.to->BeginDraw(to);
	for (index = 0; index < list->record_count && SUCCEEDED(result); ++index)
		result = stream_record(&stream, &list->records[index], pushes, &depth);
	while (SUCCEEDED(result) && depth)
		result = pushes[--depth] == OP_PUSH_LAYER ? stream.to->PopLayer(to) : stream.to->PopAxisAlignedClip(to);
	FREE(pushes);
	return SUCCEEDED(result) ? stream.to->EndDraw(to) : result;
}
