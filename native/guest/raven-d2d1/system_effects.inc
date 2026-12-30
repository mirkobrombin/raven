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
