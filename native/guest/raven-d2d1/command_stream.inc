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

