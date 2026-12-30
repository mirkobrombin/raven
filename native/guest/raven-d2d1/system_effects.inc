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
