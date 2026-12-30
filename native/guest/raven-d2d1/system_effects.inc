/* The Gaussian blur and the shadow of Direct2D, as it lays them out. A small blur weighs the pixels themselves, over a radius that is odd.
 * A larger one works on the image made smaller: its samples lie on a grid fixed in the image's own space, sample j at the place
 * step * (j + 1/4), so that how far the output reaches to the left and up depends on the blur alone, and to the right and down on where
 * the input ends too. The output is then what lies between the samples. */
struct blur_plan {
	float deviation, step;
	/* The pixels, or with a step the samples, weighed on each side of one. */
	LONG taps;
	BOOL hard, wide;
};

static void blur_plan_of(struct effect *effect, struct blur_plan *plan)
{
	const BOOL shadow = same_guid(&effect->clsid, &CLSID_D2D1Shadow);
	UINT32 optimization = 1, border = D2D1_BORDER_MODE_SOFT;
	float reach;
	memset(plan, 0, sizeof(*plan));
	plan->deviation = 3.0f;
	effect_property(effect, 0, &plan->deviation, sizeof(plan->deviation));
	effect_property(effect, shadow ? D2D1_SHADOW_PROP_OPTIMIZATION : D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, &optimization, sizeof(optimization));
	if (!shadow)
		effect_property(effect, D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, &border, sizeof(border));
	plan->hard = border == D2D1_BORDER_MODE_HARD;
	if (!(plan->deviation >= 1.0f / 6))
		return;
	plan->deviation = min(plan->deviation, 250.0f);
	reach = (optimization == 2 ? 3.0f : 2.5f) * plan->deviation;
	if (optimization == 2 ? plan->deviation <= 2.0f : plan->deviation < 1.6f) {
		plan->taps = max(float_edge(reach, TRUE) - 1, 1) | 1;
		return;
	}
	plan->step = min(max((plan->deviation + 6) / (optimization == 2 ? 6.0f : 4.0f), 2.0f), 20.0f);
	plan->taps = float_edge(reach / plan->step, TRUE) - 1;
	/* Every quality but the fastest reads between two sizes of the image, which reaches half a sample further. */
	plan->wide = optimization != 0 && plan->step > 2;
}

/* What the blur of the pixels from `low` up to `high` covers along one axis. */
static void blur_extent(const struct blur_plan *plan, LONG *low, LONG *high)
{
	const float scale = plan->step > 0 ? 1 / plan->step : 0, wide = plan->wide ? 0.5f : 0;
	LONG first, last;
	if (plan->hard)
		return;
	if (*low != INFINITE_LEFT) {
		if (plan->step > 0) {
			first = float_edge(((float)*low - 0.5f) * scale + 0.25f - wide, FALSE) - plan->taps;
			/* The pixels whose centers lie within half a sample of the samples. */
			*low = float_edge(((float)first - 0.5f - 0.25f) * plan->step - 0.5f, FALSE) + 1;
		} else
			*low -= plan->taps;
	}
	if (*high != INFINITE_RIGHT) {
		if (plan->step > 0) {
			last = float_edge(((float)*high + 0.5f) * scale + 0.25f + wide, TRUE) + plan->taps;
			*high = float_edge(((float)last + 0.5f - 0.25f) * plan->step - 0.5f, TRUE);
		} else
			*high += plan->taps;
	}
}

/* How far from a pixel those lie that it is blurred with. */
static LONG blur_span(const struct blur_plan *plan)
{
	return plan->step > 0 ? float_edge((float)(plan->taps + 3) * plan->step, TRUE) : plan->taps;
}

/* The weight of each pixel from -reach to reach around `place` in what the blur makes of it, along one axis. */
static void blur_weights(const struct blur_plan *plan, LONG place, LONG reach, float *weights)
{
	const float deviation = plan->step > 0 ? plan->deviation / plan->step : plan->deviation;
	const float at = plan->step > 0 ? ((float)place + 0.5f) / plan->step + 0.25f - 0.5f : 0;
	const LONG sample = float_edge(at, FALSE);
	float total = 0;
	LONG side, tap, pixel;
	memset(weights, 0, (size_t)(2 * reach + 1) * sizeof(float));
	for (tap = -plan->taps; tap <= plan->taps; ++tap) {
		const float weight = fexp(-(float)(tap * tap) / (2 * deviation * deviation));
		if (!(plan->step > 0)) {
			weights[reach + tap] = weight;
			total += weight;
			continue;
		}
		/* A sample is the mean of the pixels up to a step away, the nearer ones counting more, and a pixel lies between two samples. */
		for (side = 0; side < 2; ++side) {
			const float share = weight * (side ? at - (float)sample : 1 - (at - (float)sample));
			const float middle = plan->step * ((float)(sample + side + tap) + 0.25f) - 0.5f - (float)place;
			for (pixel = float_edge(middle - plan->step, TRUE); pixel <= float_edge(middle + plan->step, FALSE); ++pixel) {
				const float apart = (float)pixel - middle, weigh = 1 - (apart < 0 ? -apart : apart) / plan->step;
				if (weigh > 0 && pixel >= -reach && pixel <= reach) {
					weights[reach + pixel] += share * weigh;
					total += share * weigh;
				}
			}
		}
	}
	for (pixel = 0; pixel <= 2 * reach; ++pixel)
		weights[pixel] /= total;
}

/* Weighs lines of pixels: each pixel of the line made is the weighted sum of those around its place in the line read, which starts at
 * `start`. `step` and `line` are how many floats lie between two pixels of a line, and between two lines. */
static BOOL blur_lines(const struct blur_plan *plan, const float *from, LONG start, LONG count, size_t from_step, size_t from_line, float *to,
	LONG first, LONG made, size_t to_step, size_t to_line, LONG lines)
{
	const LONG reach = blur_span(plan);
	float *weights = ALLOC_UNSET((size_t)(2 * reach + 1) * sizeof(float));
	LONG place, line, pixel;
	if (!weights)
		return FALSE;
	for (place = first; place < first + made; ++place) {
		blur_weights(plan, place, reach, weights);
		for (line = 0; line < lines; ++line) {
			float *out = to + (size_t)line * to_line + (size_t)(place - first) * to_step, sum[4] = {0, 0, 0, 0};
			for (pixel = -reach; pixel <= reach; ++pixel) {
				LONG at = place + pixel - start;
				const float weight = weights[reach + pixel], *in;
				if (weight == 0 || ((at < 0 || at >= count) && !plan->hard))
					continue;
				at = min(max(at, 0), count - 1);
				in = from + (size_t)line * from_line + (size_t)at * from_step;
				sum[0] += in[0] * weight;
				sum[1] += in[1] * weight;
				sum[2] += in[2] * weight;
				sum[3] += in[3] * weight;
			}
			memcpy(out, sum, sizeof(sum));
		}
	}
	FREE(weights);
	return TRUE;
}

/* Blurs along the rows and then along the columns, which gives the same as weighing the whole square. Beyond the input a soft border reads
 * nothing and a hard one the input's edge. A shadow is its color wherever the blurred input is. */
static void blur_draw(struct effect *effect, const struct link *inputs, const D2D1_RECT_L *area, float *out, int depth)
{
	struct blur_plan plan;
	D2D1_RECT_L covered, made, read;
	float *source, *rows, *blurred;
	size_t at, pixels;
	LONG reach;
	blur_plan_of(effect, &plan);
	if (!link_bounds(&inputs[0], &covered, depth))
		return;
	reach = blur_span(&plan);
	made = covered;
	blur_extent(&plan, &made.left, &made.right);
	blur_extent(&plan, &made.top, &made.bottom);
	made = rect_intersect(&made, area);
	if (rect_empty(&made))
		return;
	read = made;
	read.left -= reach;
	read.top -= reach;
	read.right += reach;
	read.bottom += reach;
	read = rect_intersect(&read, &covered);
	if (rect_empty(&read) || (UINT64)rect_width(&read) * rect_height(&read) > RENDER_PIXELS)
		return;
	source = plane_alloc(&read);
	rows = ALLOC_UNSET((size_t)rect_width(&made) * rect_height(&read) * 4 * sizeof(float));
	blurred = plane_alloc(&made);
	if (source && rows && blurred) {
		const size_t read_line = (size_t)rect_width(&read) * 4, made_line = (size_t)rect_width(&made) * 4;
		link_render(&inputs[0], &read, source, depth);
		if (!plan.taps)
			plane_copy(source, &read, blurred, &made);
		else if (!blur_lines(&plan, source, read.left, (LONG)rect_width(&read), 4, read_line, rows, made.left, (LONG)rect_width(&made), 4, made_line,
				(LONG)rect_height(&read)) || !blur_lines(&plan, rows, read.top, (LONG)rect_height(&read), made_line, 4, blurred, made.top,
				(LONG)rect_height(&made), made_line, 4, (LONG)rect_width(&made)))
			memset(blurred, 0, made_line * rect_height(&made) * sizeof(float));
		if (same_guid(&effect->clsid, &CLSID_D2D1Shadow)) {
			D2D1_VECTOR_4F color = {0, 0, 0, 1};
			effect_property(effect, D2D1_SHADOW_PROP_COLOR, &color, sizeof(color));
			pixels = (size_t)rect_width(&made) * rect_height(&made);
			for (at = 0; at < pixels; ++at) {
				const float shade = blurred[at * 4 + 3] * color.w;
				blurred[at * 4] = color.x * shade;
				blurred[at * 4 + 1] = color.y * shade;
				blurred[at * 4 + 2] = color.z * shade;
				blurred[at * 4 + 3] = shade;
			}
		}
		plane_copy(blurred, &made, out, area);
	}
	FREE(source);
	FREE(rows);
	FREE(blurred);
}

/* ---- effects that put two images together ----
 * All on premultiplied colors. The first input is what lies below, the destination, and the second what is put on it, the source. */
static void composite_pixels(D2D1_COMPOSITE_MODE mode, const float *source, float *destination, size_t count)
{
	size_t at;
	int channel;
	for (at = 0; at < count; ++at, source += 4, destination += 4) {
		const float above = source[3], below = destination[3];
		float take = 1, keep = 1 - above;
		switch (mode) {
		case D2D1_COMPOSITE_MODE_DESTINATION_OVER: take = 1 - below; keep = 1; break;
		case D2D1_COMPOSITE_MODE_SOURCE_IN: take = below; keep = 0; break;
		case D2D1_COMPOSITE_MODE_DESTINATION_IN: take = 0; keep = above; break;
		case D2D1_COMPOSITE_MODE_SOURCE_OUT: take = 1 - below; keep = 0; break;
		case D2D1_COMPOSITE_MODE_DESTINATION_OUT: take = 0; break;
		case D2D1_COMPOSITE_MODE_SOURCE_ATOP: take = below; break;
		case D2D1_COMPOSITE_MODE_DESTINATION_ATOP: take = 1 - below; keep = above; break;
		case D2D1_COMPOSITE_MODE_XOR: take = 1 - below; break;
		case D2D1_COMPOSITE_MODE_PLUS: keep = 1; break;
		case D2D1_COMPOSITE_MODE_SOURCE_COPY:
		case D2D1_COMPOSITE_MODE_BOUNDED_SOURCE_COPY: keep = 0; break;
		case D2D1_COMPOSITE_MODE_MASK_INVERT:
			/* The colors below are turned over where the source is, and the alpha below stays. */
			for (channel = 0; channel < 3; ++channel)
				destination[channel] = source[channel] * (1 - destination[channel]) + destination[channel] * (1 - source[channel]);
			continue;
		default: break;
		}
		for (channel = 0; channel < 4; ++channel)
			destination[channel] = source[channel] * take + destination[channel] * keep;
	}
}

static float luminosity(const float *c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

/* A color brought to a luminosity, the colors past the ends pulled back toward it. */
static void set_luminosity(float *color, float wanted)
{
	const float move = wanted - luminosity(color);
	float low, high;
	int channel;
	for (channel = 0; channel < 3; ++channel)
		color[channel] += move;
	low = min(color[0], min(color[1], color[2]));
	high = max(color[0], max(color[1], color[2]));
	for (channel = 0; channel < 3; ++channel) {
		if (low < 0)
			color[channel] = wanted + (color[channel] - wanted) * wanted / (wanted - low);
		if (high > 1)
			color[channel] = wanted + (color[channel] - wanted) * (1 - wanted) / (high - wanted);
	}
}

static float saturation(const float *c) { return max(c[0], max(c[1], c[2])) - min(c[0], min(c[1], c[2])); }

static void set_saturation(float *color, float wanted)
{
	const float low = min(color[0], min(color[1], color[2])), spread = saturation(color);
	int channel;
	for (channel = 0; channel < 3; ++channel)
		color[channel] = spread > 0 ? (color[channel] - low) * wanted / spread : 0;
}

/* The blends that look at one channel at a time, of a source `s` and what lies below it, `d`, neither premultiplied. */
static float blend_channel(D2D1_BLEND_MODE mode, float s, float d)
{
	switch (mode) {
	case D2D1_BLEND_MODE_MULTIPLY: return s * d;
	case D2D1_BLEND_MODE_SCREEN: return s + d - s * d;
	case D2D1_BLEND_MODE_DARKEN: return min(s, d);
	case D2D1_BLEND_MODE_LIGHTEN: return max(s, d);
	case D2D1_BLEND_MODE_COLOR_BURN: return d >= 1 ? 1 : s > 0 ? 1 - min(1, (1 - d) / s) : 0;
	case D2D1_BLEND_MODE_LINEAR_BURN: return max(s + d - 1, 0);
	case D2D1_BLEND_MODE_COLOR_DODGE: return d <= 0 ? 0 : s < 1 ? min(1, d / (1 - s)) : 1;
	case D2D1_BLEND_MODE_LINEAR_DODGE: return min(s + d, 1);
	case D2D1_BLEND_MODE_OVERLAY: return d < 0.5f ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
	case D2D1_BLEND_MODE_SOFT_LIGHT:
		if (s <= 0.5f)
			return d - (1 - 2 * s) * d * (1 - d);
		return d + (2 * s - 1) * ((d <= 0.25f ? ((16 * d - 12) * d + 4) * d : fsqrt(d)) - d);
	case D2D1_BLEND_MODE_HARD_LIGHT: return s < 0.5f ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
	case D2D1_BLEND_MODE_VIVID_LIGHT:
		return s < 0.5f ? blend_channel(D2D1_BLEND_MODE_COLOR_BURN, 2 * s, d) : blend_channel(D2D1_BLEND_MODE_COLOR_DODGE, 2 * s - 1, d);
	case D2D1_BLEND_MODE_LINEAR_LIGHT: return clamp01(d + 2 * s - 1);
	case D2D1_BLEND_MODE_PIN_LIGHT: return s < 0.5f ? min(d, 2 * s) : max(d, 2 * s - 1);
	case D2D1_BLEND_MODE_HARD_MIX: return s + d >= 1 ? 1 : 0;
	case D2D1_BLEND_MODE_DIFFERENCE: return s > d ? s - d : d - s;
	case D2D1_BLEND_MODE_EXCLUSION: return s + d - 2 * s * d;
	case D2D1_BLEND_MODE_SUBTRACT: return max(d - s, 0);
	case D2D1_BLEND_MODE_DIVISION: return s > 0 ? min(d / s, 1) : 1;
	default: return s;
	}
}

/* Those that look at the whole color: they take its hue, saturation or luminosity from one side and the rest from the other. */
static void blend_color(D2D1_BLEND_MODE mode, const float *s, const float *d, float *out)
{
	const float *hue = mode == D2D1_BLEND_MODE_SATURATION || mode == D2D1_BLEND_MODE_LUMINOSITY ? d : s;
	if (mode == D2D1_BLEND_MODE_DARKER_COLOR || mode == D2D1_BLEND_MODE_LIGHTER_COLOR)
		hue = (luminosity(s) < luminosity(d)) == (mode == D2D1_BLEND_MODE_DARKER_COLOR) ? s : d;
	memcpy(out, hue, 3 * sizeof(float));
	if (mode == D2D1_BLEND_MODE_HUE || mode == D2D1_BLEND_MODE_SATURATION)
		set_saturation(out, saturation(mode == D2D1_BLEND_MODE_HUE ? d : s));
	if (mode == D2D1_BLEND_MODE_HUE || mode == D2D1_BLEND_MODE_SATURATION || mode == D2D1_BLEND_MODE_COLOR)
		set_luminosity(out, luminosity(d));
	if (mode == D2D1_BLEND_MODE_LUMINOSITY)
		set_luminosity(out, luminosity(s));
}

/* Where both are, the blend of their colors; where one is alone, that one. */
static void blend_effect_pixels(D2D1_BLEND_MODE mode, const float *source, float *destination, size_t count)
{
	size_t at;
	int channel;
	for (at = 0; at < count; ++at, source += 4, destination += 4) {
		float s[4], d[4], mixed[3];
		const float both = source[3] * destination[3], above = source[3], below = destination[3];
		memcpy(s, source, sizeof(s));
		memcpy(d, destination, sizeof(d));
		unpremultiply(s);
		unpremultiply(d);
		if (mode == D2D1_BLEND_MODE_DARKER_COLOR || mode == D2D1_BLEND_MODE_LIGHTER_COLOR || (mode >= D2D1_BLEND_MODE_HUE && mode <= D2D1_BLEND_MODE_LUMINOSITY))
			blend_color(mode, s, d, mixed);
		else
			for (channel = 0; channel < 3; ++channel)
				mixed[channel] = blend_channel(mode, s[channel], d[channel]);
		for (channel = 0; channel < 3; ++channel)
			destination[channel] = source[channel] * (1 - below) + destination[channel] * (1 - above) + both * mixed[channel];
		destination[3] = above + below - both;
	}
}

/* Whether an effect puts images together here, each on what those before it made. */
static BOOL mixes_inputs(const CLSID *clsid)
{
	return same_guid(clsid, &CLSID_D2D1Composite) || same_guid(clsid, &CLSID_D2D1Blend) || same_guid(clsid, &CLSID_D2D1ArithmeticComposite) ||
		same_guid(clsid, &CLSID_D2D1CrossFade) || same_guid(clsid, &CLSID_D2D1AlphaMask);
}

static void mix_pixels(struct effect *effect, const float *source, float *destination, size_t count)
{
	const CLSID *clsid = &effect->clsid;
	UINT32 mode = 0;
	size_t at;
	int channel;
	if (same_guid(clsid, &CLSID_D2D1Composite)) {
		effect_property(effect, D2D1_COMPOSITE_PROP_MODE, &mode, sizeof(mode));
		composite_pixels((D2D1_COMPOSITE_MODE)mode, source, destination, count);
	} else if (same_guid(clsid, &CLSID_D2D1Blend)) {
		effect_property(effect, D2D1_BLEND_PROP_MODE, &mode, sizeof(mode));
		blend_effect_pixels((D2D1_BLEND_MODE)mode, source, destination, count);
	} else if (same_guid(clsid, &CLSID_D2D1ArithmeticComposite)) {
		D2D1_VECTOR_4F c = {1, 0, 0, 0};
		BOOL clamp = FALSE;
		effect_property(effect, D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS, &c, sizeof(c));
		effect_property(effect, D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT, &clamp, sizeof(clamp));
		for (at = 0; at < count * 4; ++at) {
			destination[at] = c.x * source[at] * destination[at] + c.y * source[at] + c.z * destination[at] + c.w;
			if (clamp)
				destination[at] = clamp01(destination[at]);
		}
	} else if (same_guid(clsid, &CLSID_D2D1CrossFade)) {
		float weight = 0.5f;
		effect_property(effect, 0, &weight, sizeof(weight));
		for (at = 0; at < count * 4; ++at)
			destination[at] = weight * destination[at] + (1 - weight) * source[at];
	} else {
		/* The second input's alpha is how much of the first is left. */
		for (at = 0; at < count; ++at)
			for (channel = 0; channel < 4; ++channel)
				destination[at * 4 + channel] *= source[at * 4 + 3];
	}
}

/* ---- effects that place an image elsewhere ----
 * An affine transform, a scale and a transform in space of a flat image are all a matrix of nine: a point of the output, brought back
 * through its inverse, is where the input is read. */
enum { SCALE_FACTOR = 0, SCALE_CENTER = 1, SCALE_INTERPOLATION = 2, SCALE_BORDER = 3 };
enum { SAMPLE_NEAREST, SAMPLE_LINEAR };

struct placement {
	/* Rows for x, y and w, on columns: x' = m[0] x + m[1] y + m[2]. */
	float m[9];
	UINT32 interpolation, border;
	/* A move by whole pixels, which reads no pixel's neighbours. */
	BOOL exact;
};

static BOOL placement_of(struct effect *effect, struct placement *placed)
{
	const CLSID *clsid = &effect->clsid;
	float *m = placed->m;
	memset(placed, 0, sizeof(*placed));
	m[0] = m[4] = m[8] = 1;
	placed->interpolation = SAMPLE_LINEAR;
	if (same_guid(clsid, &CLSID_D2D12DAffineTransform)) {
		D2D1_MATRIX_3X2_F matrix = {{{1, 0, 0, 1, 0, 0}}};
		effect_property(effect, D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, &matrix, sizeof(matrix));
		effect_property(effect, D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE, &placed->interpolation, sizeof(UINT32));
		effect_property(effect, D2D1_2DAFFINETRANSFORM_PROP_BORDER_MODE, &placed->border, sizeof(UINT32));
		m[0] = matrix._11;
		m[1] = matrix._21;
		m[2] = matrix._31;
		m[3] = matrix._12;
		m[4] = matrix._22;
		m[5] = matrix._32;
	} else if (same_guid(clsid, &CLSID_D2D1Scale)) {
		D2D1_POINT_2F factor = {1, 1}, center = {0, 0};
		effect_property(effect, SCALE_FACTOR, &factor, sizeof(factor));
		effect_property(effect, SCALE_CENTER, &center, sizeof(center));
		effect_property(effect, SCALE_INTERPOLATION, &placed->interpolation, sizeof(UINT32));
		effect_property(effect, SCALE_BORDER, &placed->border, sizeof(UINT32));
		m[0] = factor.x;
		m[2] = center.x - center.x * factor.x;
		m[4] = factor.y;
		m[5] = center.y - center.y * factor.y;
	} else if (same_guid(clsid, &CLSID_D2D13DTransform)) {
		D2D1_MATRIX_4X4_F matrix = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
		effect_property(effect, 0, &placed->interpolation, sizeof(UINT32));
		effect_property(effect, 1, &placed->border, sizeof(UINT32));
		effect_property(effect, 2, &matrix, sizeof(matrix));
		m[0] = matrix._11;
		m[1] = matrix._21;
		m[2] = matrix._41;
		m[3] = matrix._12;
		m[4] = matrix._22;
		m[5] = matrix._42;
		m[6] = matrix._14;
		m[7] = matrix._24;
		m[8] = matrix._44;
	} else
		return FALSE;
	placed->exact = m[0] == 1 && m[4] == 1 && m[8] == 1 && !m[1] && !m[3] && !m[6] && !m[7] && m[2] == (float)float_edge(m[2], FALSE) &&
		m[5] == (float)float_edge(m[5], FALSE);
	return TRUE;
}

/* A coordinate as the nearest whole edge, a half going to the even one. */
static LONG edge_nearest(float value)
{
	const LONG low = float_edge(value, FALSE);
	const float past = value - (float)low;
	if (low == INFINITE_LEFT || low == INFINITE_RIGHT)
		return low;
	return past > 0.5f || (past == 0.5f && (low & 1)) ? low + 1 : low;
}

/* What an image covers once placed: its corners, half a pixel further out for the neighbours a pixel is read with, brought where they go. */
static BOOL placement_bounds(const struct placement *placed, D2D1_RECT_L *bounds)
{
	const float grown = placed->exact ? 0 : 0.5f, *m = placed->m;
	float low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX};
	int corner;
	if (rect_empty(bounds))
		return TRUE;
	if (bounds->left == INFINITE_LEFT || bounds->top == INFINITE_LEFT || bounds->right == INFINITE_RIGHT || bounds->bottom == INFINITE_RIGHT) {
		*bounds = everything;
		return TRUE;
	}
	for (corner = 0; corner < 4; ++corner) {
		const float x = corner & 1 ? (float)bounds->right + grown : (float)bounds->left - grown;
		const float y = corner & 2 ? (float)bounds->bottom + grown : (float)bounds->top - grown;
		const float w = m[6] * x + m[7] * y + m[8], px = (m[0] * x + m[1] * y + m[2]) / w, py = (m[3] * x + m[4] * y + m[5]) / w;
		/* A corner behind the eye has no place. */
		if (!(w > 0)) {
			*bounds = nothing;
			return FALSE;
		}
		low[0] = min(low[0], px);
		low[1] = min(low[1], py);
		high[0] = max(high[0], px);
		high[1] = max(high[1], py);
	}
	bounds->left = edge_nearest(low[0]);
	bounds->top = edge_nearest(low[1]);
	bounds->right = edge_nearest(high[0]);
	bounds->bottom = edge_nearest(high[1]);
	return TRUE;
}

/* Adds what the input holds at a place to `sum`. Beyond its edge a soft border has nothing and a hard one the edge. */
static void sample_plane(const float *pixels, const D2D1_RECT_L *held, const struct placement *placed, float x, float y, float *sum)
{
	const BOOL linear = placed->interpolation != SAMPLE_NEAREST;
	const LONG left = float_edge(linear ? x - 0.5f : x, FALSE), top = float_edge(linear ? y - 0.5f : y, FALSE);
	const float across = linear ? x - 0.5f - (float)left : 0, down = linear ? y - 0.5f - (float)top : 0;
	int corner, channel;
	for (corner = 0; corner < 4; ++corner) {
		const float weight = (corner & 1 ? across : 1 - across) * (corner & 2 ? down : 1 - down);
		LONG at = left + (corner & 1), line = top + (corner >> 1);
		const float *pixel;
		if (!(weight > 0))
			continue;
		if (at < held->left || at >= held->right || line < held->top || line >= held->bottom) {
			if (placed->border != D2D1_BORDER_MODE_HARD)
				continue;
			at = min(max(at, held->left), held->right - 1);
			line = min(max(line, held->top), held->bottom - 1);
		}
		pixel = pixels + ((size_t)(line - held->top) * rect_width(held) + (at - held->left)) * 4;
		for (channel = 0; channel < 4; ++channel)
			sum[channel] += pixel[channel] * weight;
	}
}

static void placement_render(const struct placement *placed, const struct link *input, const D2D1_RECT_L *area, float *out, int depth)
{
	const float *m = placed->m;
	const float inverse[9] = {m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4], m[5] * m[6] - m[3] * m[8],
		m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5], m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]};
	const float determinant = m[0] * inverse[0] + m[1] * inverse[3] + m[2] * inverse[6];
	const float shrunk = fsqrt(determinant < 0 ? -determinant : determinant);
	/* The finer modes read an image made smaller at several places of each pixel. */
	const int fine = placed->interpolation > SAMPLE_LINEAR && shrunk > 0 && shrunk < 1 ? (int)min(float_edge(1 / shrunk, TRUE), 8) : 1;
	D2D1_RECT_L held, covered;
	float *pixels;
	LONG x, y;
	int part, channel;
	if (!link_bounds(input, &held, depth) || determinant == 0)
		return;
	covered = held;
	if (!placement_bounds(placed, &covered))
		return;
	covered = rect_intersect(&covered, area);
	/* An image without an end, as a flood is, is the same everywhere. */
	if (held.left == INFINITE_LEFT || held.top == INFINITE_LEFT || held.right == INFINITE_RIGHT || held.bottom == INFINITE_RIGHT)
		held = covered;
	held = rect_held(held);
	if (rect_empty(&covered) || rect_empty(&held) || !(pixels = plane_alloc(&held)))
		return;
	link_render(input, &held, pixels, depth);
	for (y = covered.top; y < covered.bottom; ++y)
		for (x = covered.left; x < covered.right; ++x) {
			float *pixel = out + ((size_t)(y - area->top) * rect_width(area) + (x - area->left)) * 4, sum[4] = {0, 0, 0, 0};
			for (part = 0; part < fine * fine; ++part) {
				const float px = (float)x + ((float)(part % fine) + 0.5f) / (float)fine, py = (float)y + ((float)(part / fine) + 0.5f) / (float)fine;
				const float w = inverse[6] * px + inverse[7] * py + inverse[8];
				if (w * determinant > 0)
					sample_plane(pixels, &held, placed, (inverse[0] * px + inverse[1] * py + inverse[2]) / w,
						(inverse[3] * px + inverse[4] * py + inverse[5]) / w, sum);
			}
			for (channel = 0; channel < 4; ++channel)
				pixel[channel] = sum[channel] / (float)(fine * fine);
		}
	FREE(pixels);
}

/* ---- effects on the color of each pixel ----
 * Those that are a matrix over red, green and blue do the same to premultiplied colors as to others. */
static BOOL color_matrix_of(struct effect *effect, float m[3][3])
{
	static const float weights[3] = {0.213f, 0.715f, 0.072f}, turned[3][3] = {{-0.213f, -0.715f, 0.928f}, {0.143f, 0.140f, -0.283f}, {-0.787f, 0.715f, 0.072f}};
	const CLSID *clsid = &effect->clsid;
	const BOOL saturation_effect = same_guid(clsid, &CLSID_D2D1Saturation), hue = same_guid(clsid, &CLSID_D2D1HueRotation);
	float value = saturation_effect ? 0.5f : 0, sine = 0, cosine = 1;
	int row, column;
	if (!saturation_effect && !hue && !same_guid(clsid, &CLSID_D2D1Grayscale))
		return FALSE;
	effect_property(effect, 0, &value, sizeof(value));
	if (hue) {
		D2D1SinCos(value * 3.14159265f / 180, &sine, &cosine);
		value = cosine;
	}
	/* Each output channel is the luminance, moved toward the channel itself by the saturation, or turned around the grays by the angle. */
	for (row = 0; row < 3; ++row)
		for (column = 0; column < 3; ++column)
			m[row][column] = weights[column] + value * ((row == column) - weights[column]) + sine * turned[row][column];
	return TRUE;
}

/* The transfer effects: a function of its own for each channel of a color that is not premultiplied, unless it is turned off. */
enum transfer { TRANSFER_NONE, TRANSFER_LINEAR, TRANSFER_GAMMA, TRANSFER_TABLE, TRANSFER_DISCRETE };
static enum transfer transfer_of(const CLSID *clsid)
{
	return same_guid(clsid, &CLSID_D2D1LinearTransfer) ? TRANSFER_LINEAR : same_guid(clsid, &CLSID_D2D1GammaTransfer) ? TRANSFER_GAMMA :
		same_guid(clsid, &CLSID_D2D1TableTransfer) ? TRANSFER_TABLE : same_guid(clsid, &CLSID_D2D1DiscreteTransfer) ? TRANSFER_DISCRETE : TRANSFER_NONE;
}

static float transferred(enum transfer kind, const float *values, UINT32 count, float in)
{
	const float at = clamp01(in);
	UINT32 step;
	if (kind == TRANSFER_LINEAR)
		return values[0] + in * values[1];
	if (kind == TRANSFER_GAMMA)
		return values[0] * fpow(max(in, 0), values[1]) + values[2];
	if (!count)
		return in;
	step = min((UINT32)(at * (float)(kind == TRANSFER_TABLE ? count - 1 : count)), count - 1);
	if (kind == TRANSFER_DISCRETE || step + 1 >= count)
		return values[step];
	return values[step] + (at * (float)(count - 1) - (float)step) * (values[step + 1] - values[step]);
}

static void transfer_pixels(struct effect *effect, enum transfer kind, float *pixels, size_t count)
{
	/* How many properties a channel has: its values, then whether it is turned off. */
	const UINT32 numbers = kind == TRANSFER_LINEAR ? 2 : kind == TRANSFER_GAMMA ? 3 : 1;
	static const float identity[2] = {0, 1};
	BOOL clamp = FALSE;
	size_t at;
	UINT32 channel, index;
	effect_property(effect, 4 * (numbers + 1), &clamp, sizeof(clamp));
	for (at = 0; at < count; ++at)
		unpremultiply(pixels + at * 4);
	for (channel = 0; channel < 4; ++channel) {
		const UINT32 first = channel * (numbers + 1);
		float simple[3] = {kind == TRANSFER_GAMMA ? 1.0f : 0.0f, 1, 0};
		const float *values = simple;
		UINT32 entries = 2;
		BOOL off = FALSE;
		effect_property(effect, first + numbers, &off, sizeof(off));
		if (kind == TRANSFER_TABLE || kind == TRANSFER_DISCRETE) {
			const struct effect_value *table = effect_value_at(effect, first);
			values = table ? (const float *)table->data : identity;
			entries = table ? table->size / sizeof(float) : 2;
		} else
			for (index = 0; index < numbers; ++index)
				effect_property(effect, first + index, &simple[index], sizeof(float));
		for (at = 0; !off && at < count; ++at)
			pixels[at * 4 + channel] = transferred(kind, values, entries, pixels[at * 4 + channel]);
	}
	for (at = 0; at < count; ++at) {
		for (channel = 0; clamp && channel < 4; ++channel)
			pixels[at * 4 + channel] = clamp01(pixels[at * 4 + channel]);
		premultiply(pixels + at * 4);
	}
}

/* Works on the pixels if the effect is one of these. */
static BOOL color_pixels(struct effect *effect, float *pixels, size_t count)
{
	const CLSID *clsid = &effect->clsid;
	const enum transfer kind = transfer_of(clsid);
	float m[3][3];
	size_t at;
	int channel;
	if (kind != TRANSFER_NONE) {
		transfer_pixels(effect, kind, pixels, count);
	} else if (color_matrix_of(effect, m)) {
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4;
			const float red = pixel[0], green = pixel[1], blue = pixel[2];
			for (channel = 0; channel < 3; ++channel)
				pixel[channel] = m[channel][0] * red + m[channel][1] * green + m[channel][2] * blue;
		}
	} else if (same_guid(clsid, &CLSID_D2D1LuminanceToAlpha)) {
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4;
			pixel[3] = 0.2125f * pixel[0] + 0.7154f * pixel[1] + 0.0721f * pixel[2];
			pixel[0] = pixel[1] = pixel[2] = 0;
		}
	} else if (same_guid(clsid, &CLSID_D2D1Exposure)) {
		float stops = 0, scale;
		effect_property(effect, 0, &stops, sizeof(stops));
		scale = fpow(2, stops);
		for (at = 0; at < count; ++at)
			for (channel = 0; channel < 3; ++channel)
				pixels[at * 4 + channel] *= scale;
	} else if (same_guid(clsid, &CLSID_D2D1Tint)) {
		D2D1_VECTOR_4F color = {1, 1, 1, 1};
		BOOL clamp = FALSE;
		effect_property(effect, 0, &color, sizeof(color));
		effect_property(effect, 1, &clamp, sizeof(clamp));
		for (at = 0; at < count; ++at) {
			float *pixel = pixels + at * 4;
			pixel[0] *= color.x * color.w;
			pixel[1] *= color.y * color.w;
			pixel[2] *= color.z * color.w;
			pixel[3] *= color.w;
			for (channel = 0; clamp && channel < 4; ++channel)
				pixel[channel] = clamp01(pixel[channel]);
		}
	} else
		/* What an image says of its opacity changes no pixel, and neither does the resolution it is meant for at the one kept here. */
		return same_guid(clsid, &CLSID_D2D1OpacityMetadata) || same_guid(clsid, &CLSID_D2D1DpiCompensation);
	return TRUE;
}

/* ---- effects that read the pixels around each one ---- */
enum neighbourhood_kind { NEIGHBOURS_NONE, NEIGHBOURS_MORPHOLOGY, NEIGHBOURS_CONVOLUTION, NEIGHBOURS_LINE };
struct neighbourhood {
	enum neighbourhood_kind kind;
	/* How many pixels are read to each side of one. */
	LONG left, top, right, bottom;
	BOOL hard;
	/* The largest or the smallest of each channel, for morphology. */
	BOOL dilate;
	/* The kernel's own size, its numbers from the top left one on, and what is done with their sum. */
	UINT32 columns, rows;
	const float *kernel;
	float divisor, bias;
	BOOL keep_alpha, clamp;
	/* A blur along a line. */
	float deviation, across, down;
};

static BOOL neighbourhood_of(struct effect *effect, struct neighbourhood *around)
{
	static const float middle[9] = {0, 0, 0, 0, 1, 0, 0, 0, 0};
	const CLSID *clsid = &effect->clsid;
	UINT32 width = 1, height = 1, border = D2D1_BORDER_MODE_SOFT, mode = 0;
	memset(around, 0, sizeof(*around));
	if (same_guid(clsid, &CLSID_D2D1Morphology)) {
		around->kind = NEIGHBOURS_MORPHOLOGY;
		effect_property(effect, D2D1_MORPHOLOGY_PROP_MODE, &mode, sizeof(mode));
		effect_property(effect, D2D1_MORPHOLOGY_PROP_WIDTH, &width, sizeof(width));
		effect_property(effect, D2D1_MORPHOLOGY_PROP_HEIGHT, &height, sizeof(height));
		width = min(max(width, 1), 100);
		height = min(max(height, 1), 100);
		around->dilate = mode == D2D1_MORPHOLOGY_MODE_DILATE;
	} else if (same_guid(clsid, &CLSID_D2D1ConvolveMatrix)) {
		const struct effect_value *kernel = effect_value_at(effect, D2D1_CONVOLVEMATRIX_PROP_KERNEL_MATRIX);
		around->kind = NEIGHBOURS_CONVOLUTION;
		width = height = 3;
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_X, &width, sizeof(width));
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_KERNEL_SIZE_Y, &height, sizeof(height));
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_PRESERVE_ALPHA, &around->keep_alpha, sizeof(BOOL));
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_CLAMP_OUTPUT, &around->clamp, sizeof(BOOL));
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_BORDER_MODE, &border, sizeof(border));
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_BIAS, &around->bias, sizeof(float));
		around->divisor = 1;
		effect_property(effect, D2D1_CONVOLVEMATRIX_PROP_DIVISOR, &around->divisor, sizeof(float));
		around->kernel = kernel ? (const float *)kernel->data : middle;
		if (!width || !height || width > 100 || height > 100 || (kernel ? kernel->size / sizeof(float) : 9) < (size_t)width * height || around->divisor == 0) {
			width = height = 3;
			around->kernel = middle;
			around->divisor = 1;
		}
	} else if (same_guid(clsid, &CLSID_D2D1DirectionalBlur)) {
		float angle = 0;
		LONG reach;
		around->kind = NEIGHBOURS_LINE;
		around->deviation = 3;
		effect_property(effect, D2D1_DIRECTIONALBLUR_PROP_STANDARD_DEVIATION, &around->deviation, sizeof(float));
		effect_property(effect, D2D1_DIRECTIONALBLUR_PROP_ANGLE, &angle, sizeof(angle));
		effect_property(effect, D2D1_DIRECTIONALBLUR_PROP_BORDER_MODE, &border, sizeof(border));
		around->deviation = min(max(around->deviation, 0), 250);
		/* The angle turns against the clock from the x axis, and rows go down. */
		D2D1SinCos(angle * 3.14159265f / 180, &around->down, &around->across);
		around->down = -around->down;
		reach = float_edge(3 * around->deviation * (around->across < 0 ? -around->across : around->across), TRUE);
		around->left = around->right = reach;
		reach = float_edge(3 * around->deviation * (around->down < 0 ? -around->down : around->down) - 0.001f, TRUE);
		around->top = around->bottom = reach;
	} else
		return FALSE;
	around->hard = border == D2D1_BORDER_MODE_HARD;
	if (around->kind != NEIGHBOURS_LINE) {
		around->columns = width;
		around->rows = height;
		around->left = (LONG)(width - 1) / 2;
		around->right = (LONG)width / 2;
		around->top = (LONG)(height - 1) / 2;
		around->bottom = (LONG)height / 2;
	}
	return TRUE;
}

/* What the effect covers: with a soft border as much more as the pixels it reads lie around, unless it takes the smallest of them. */
static void neighbourhood_bounds(const struct neighbourhood *around, D2D1_RECT_L *bounds)
{
	if (rect_empty(bounds) || around->hard || (around->kind == NEIGHBOURS_MORPHOLOGY && !around->dilate))
		return;
	bounds->left = edge_moved(bounds->left, -around->right);
	bounds->top = edge_moved(bounds->top, -around->bottom);
	bounds->right = edge_moved(bounds->right, around->left);
	bounds->bottom = edge_moved(bounds->bottom, around->top);
}

/* The pixel at a place of a plane; beyond it nothing, or its edge. */
static const float *plane_pixel(const float *pixels, const D2D1_RECT_L *held, LONG x, LONG y, BOOL hard)
{
	static const float none[4];
	if (x < held->left || x >= held->right || y < held->top || y >= held->bottom) {
		if (!hard)
			return none;
		x = min(max(x, held->left), held->right - 1);
		y = min(max(y, held->top), held->bottom - 1);
	}
	return pixels + ((size_t)(y - held->top) * rect_width(held) + (x - held->left)) * 4;
}

static void neighbourhood_pixel(const struct neighbourhood *around, const float *pixels, const D2D1_RECT_L *held, LONG x, LONG y, float *out)
{
	const float *own = plane_pixel(pixels, held, x, y, around->hard);
	LONG column, row, tap;
	int channel;
	if (around->kind == NEIGHBOURS_LINE) {
		const LONG reach = float_edge(3 * around->deviation, TRUE);
		const struct placement straight = {{0}, SAMPLE_LINEAR, around->hard ? D2D1_BORDER_MODE_HARD : D2D1_BORDER_MODE_SOFT, FALSE};
		float total = 0;
		for (tap = -reach; tap <= reach; ++tap) {
			const float weight = around->deviation > 0 ? fexp(-(float)(tap * tap) / (2 * around->deviation * around->deviation)) : 1;
			float sum[4] = {0, 0, 0, 0};
			sample_plane(pixels, held, &straight, (float)x + 0.5f + (float)tap * around->across, (float)y + 0.5f + (float)tap * around->down, sum);
			for (channel = 0; channel < 4; ++channel)
				out[channel] += sum[channel] * weight;
			total += weight;
		}
		for (channel = 0; channel < 4; ++channel)
			out[channel] /= total;
		return;
	}
	if (around->kind == NEIGHBOURS_MORPHOLOGY)
		memcpy(out, own, 4 * sizeof(float));
	for (row = 0; row < (LONG)around->rows; ++row)
		for (column = 0; column < (LONG)around->columns; ++column) {
			const float *in = plane_pixel(pixels, held, x + column - around->left, y + row - around->top, around->hard);
			for (channel = 0; channel < 4; ++channel)
				if (around->kind == NEIGHBOURS_MORPHOLOGY)
					out[channel] = around->dilate ? max(out[channel], in[channel]) : min(out[channel], in[channel]);
				else
					out[channel] += in[channel] * around->kernel[(size_t)row * around->columns + column];
		}
	for (channel = 0; around->kind == NEIGHBOURS_CONVOLUTION && channel < 4; ++channel) {
		out[channel] = out[channel] / around->divisor + around->bias;
		if (channel == 3 && around->keep_alpha)
			out[channel] = own[3];
		if (around->clamp)
			out[channel] = clamp01(out[channel]);
	}
}

static void neighbourhood_render(const struct neighbourhood *around, const struct link *input, const D2D1_RECT_L *area, float *out, int depth)
{
	D2D1_RECT_L held, made;
	float *pixels;
	LONG x, y;
	if (!link_bounds(input, &held, depth))
		return;
	made = held;
	neighbourhood_bounds(around, &made);
	made = rect_intersect(&made, area);
	if (rect_empty(&made))
		return;
	{
		const D2D1_RECT_L needed = {made.left - around->left - 1, made.top - around->top - 1, made.right + around->right + 1, made.bottom + around->bottom + 1};
		held = rect_intersect(&held, &needed);
	}
	if (rect_empty(&held) || (UINT64)rect_width(&held) * rect_height(&held) > RENDER_PIXELS || !(pixels = plane_alloc(&held)))
		return;
	link_render(input, &held, pixels, depth);
	for (y = made.top; y < made.bottom; ++y)
		for (x = made.left; x < made.right; ++x)
			neighbourhood_pixel(around, pixels, &held, x, y, out + ((size_t)(y - area->top) * rect_width(area) + (x - area->left)) * 4);
	FREE(pixels);
}

/* The border effect goes on past its input's edges, and the tile effect repeats a part of it: both cover everything. */
static BOOL repeats_input(const CLSID *clsid) { return same_guid(clsid, &CLSID_D2D1Border) || same_guid(clsid, &CLSID_D2D1Tile); }

static void repeat_input(struct effect *effect, const struct link *input, const D2D1_RECT_L *area, float *out, int depth)
{
	UINT32 modes[2] = {D2D1_BORDER_EDGE_MODE_CLAMP, D2D1_BORDER_EDGE_MODE_CLAMP};
	D2D1_RECT_L tile;
	D2D1_VECTOR_4F part = {0, 0, 100, 100};
	if (same_guid(&effect->clsid, &CLSID_D2D1Tile)) {
		effect_property(effect, D2D1_TILE_PROP_RECT, &part, sizeof(part));
		tile.left = edge_nearest(part.x);
		tile.top = edge_nearest(part.y);
		tile.right = edge_nearest(part.z);
		tile.bottom = edge_nearest(part.w);
		border_render(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, &tile, input, area, out, depth);
		return;
	}
	/* The edge modes are numbered as the extend modes of brushes are. */
	effect_property(effect, D2D1_BORDER_PROP_EDGE_MODE_X, &modes[0], sizeof(modes[0]));
	effect_property(effect, D2D1_BORDER_PROP_EDGE_MODE_Y, &modes[1], sizeof(modes[1]));
	border_render((D2D1_EXTEND_MODE)modes[0], (D2D1_EXTEND_MODE)modes[1], NULL, input, area, out, depth);
}
