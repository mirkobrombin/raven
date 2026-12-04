/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Easing functions, which shape how a key frame animation moves between its key frames: CompositionEasingFunction's statics make one
 * of each kind for a compositor, and each keeps what it was made with, as its properties give back. Microsoft.UI.Composition's are the
 * same objects, through the twins of their interfaces. */

enum easing_kind { EASING_LINEAR, EASING_CUBIC_BEZIER, EASING_STEP, EASING_BACK, EASING_BOUNCE, EASING_CIRCLE, EASING_ELASTIC,
	EASING_EXPONENTIAL, EASING_POWER, EASING_SINE };

struct easing {
	struct node node;
	struct compositor *compositor; /* right after the node, as every kind keeps it */
	enum easing_kind kind;
	INT32 mode; /* CompositionEasingFunctionMode: in, out, or in and out */
	vector2 point1, point2;
	INT32 count; /* bounces, oscillations or steps */
	float amount; /* amplitude, bounciness, springiness, exponent or power */
	INT32 initial_step, final_step;
	boolean initial_single, final_single;
};

static const WCHAR *const easing_names[] = {L"Windows.UI.Composition.LinearEasingFunction", L"Windows.UI.Composition.CubicBezierEasingFunction",
	L"Windows.UI.Composition.StepEasingFunction", L"Windows.UI.Composition.BackEasingFunction",
	L"Windows.UI.Composition.BounceEasingFunction", L"Windows.UI.Composition.CircleEasingFunction",
	L"Windows.UI.Composition.ElasticEasingFunction", L"Windows.UI.Composition.ExponentialEasingFunction",
	L"Windows.UI.Composition.PowerEasingFunction", L"Windows.UI.Composition.SineEasingFunction"};
static const UINT easing_interfaces[] = {identity_ILinearEasingFunction, identity_ICubicBezierEasingFunction, identity_IStepEasingFunction,
	identity_IBackEasingFunction, identity_IBounceEasingFunction, identity_ICircleEasingFunction, identity_IElasticEasingFunction,
	identity_IExponentialEasingFunction, identity_IPowerEasingFunction, identity_ISineEasingFunction};

static struct easing *easing_of(void *iface)
{
	return (struct easing *)node_of(iface);
}

static void easing_destroy(struct node *base)
{
	node_release(&((struct easing *)base)->compositor->node);
}

#define EASING_GETTER(name, type, field) \
	static HRESULT STDMETHODCALLTYPE easing_##name(void *iface, type *out) \
	{ \
		if (!out) \
			return E_POINTER; \
		*out = easing_of(iface)->field; \
		return S_OK; \
	}
#define EASING_SETTER(name, type, field) \
	static HRESULT STDMETHODCALLTYPE easing_##name(void *iface, type value) \
	{ \
		easing_of(iface)->field = value; \
		return S_OK; \
	}

EASING_GETTER(get_Mode, INT32, mode)
EASING_GETTER(get_ControlPoint1, vector2, point1)
EASING_GETTER(get_ControlPoint2, vector2, point2)
EASING_GETTER(get_Count, INT32, count)
EASING_GETTER(get_Amount, float, amount)
EASING_GETTER(get_FinalStep, INT32, final_step)
EASING_SETTER(put_FinalStep, INT32, final_step)
EASING_GETTER(get_InitialStep, INT32, initial_step)
EASING_SETTER(put_InitialStep, INT32, initial_step)
EASING_GETTER(get_FinalSingle, boolean, final_single)
EASING_SETTER(put_FinalSingle, boolean, final_single)
EASING_GETTER(get_InitialSingle, boolean, initial_single)
EASING_SETTER(put_InitialSingle, boolean, initial_single)
EASING_SETTER(put_Count, INT32, count)

/* IInspectable's six methods, then each interface's own, as the metadata orders them. */
static void *easing_base_table[6], *easing_linear_table[6], *easing_bezier_table[8], *easing_step_table[16], *easing_mode_table[7],
	*easing_mode_amount_table[8], *easing_mode_count_amount_table[9];
static void **const easing_tables[] = {easing_linear_table, easing_bezier_table, easing_step_table, easing_mode_amount_table,
	easing_mode_count_amount_table, easing_mode_table, easing_mode_count_amount_table, easing_mode_amount_table, easing_mode_amount_table,
	easing_mode_table};

static void build_easing_tables(void)
{
	void **tables[] = {easing_base_table, easing_linear_table, easing_bezier_table, easing_step_table, easing_mode_table,
		easing_mode_amount_table, easing_mode_count_amount_table};
	void *step[] = {easing_get_FinalStep, easing_put_FinalStep, easing_get_InitialStep, easing_put_InitialStep, easing_get_FinalSingle,
		easing_put_FinalSingle, easing_get_InitialSingle, easing_put_InitialSingle, easing_get_Count, easing_put_Count};
	UINT index;
	for (index = 0; index < ARRAYSIZE(tables); ++index)
		set_inspectable(tables[index]);
	easing_bezier_table[6] = easing_get_ControlPoint1;
	easing_bezier_table[7] = easing_get_ControlPoint2;
	for (index = 0; index < ARRAYSIZE(step); ++index)
		easing_step_table[6 + index] = step[index];
	easing_mode_table[6] = easing_mode_amount_table[6] = easing_mode_count_amount_table[6] = easing_get_Mode;
	easing_mode_amount_table[7] = easing_get_Amount;
	easing_mode_count_amount_table[7] = easing_get_Count;
	easing_mode_count_amount_table[8] = easing_get_Amount;
}

static struct easing *make_easing(void *owner, enum easing_kind kind, INT32 mode)
{
	struct easing *self;
	if (!owner || !(self = ALLOC(sizeof(*self))))
		return NULL;
	self->compositor = compositor_of(owner);
	node_addref(&self->compositor->node);
	self->kind = kind;
	self->mode = mode;
	node_init(&self->node, easing_names[kind], easing_destroy);
	node_add(&self->node, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionObject, ICompositionObject_table);
	node_add(&self->node, &microsoft_identities[identity_ICompositionEasingFunction].windows, easing_base_table);
	node_add(&self->node, &microsoft_identities[easing_interfaces[kind]].windows, easing_tables[kind]);
	return self;
}

/* Hands out a new easing function through its own interface, or fails as Windows does when there is no owner. */
static HRESULT easing_out(struct easing *made, void *owner, void **out)
{
	HRESULT hr;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!owner)
		return E_INVALIDARG;
	if (!made)
		return E_OUTOFMEMORY;
	hr = hand_out(&made->node, &microsoft_identities[easing_interfaces[made->kind]].windows, out);
	node_release(&made->node);
	return hr;
}

static HRESULT STDMETHODCALLTYPE easing_CreateCubicBezier(void *iface, void *owner, vector2 point1, vector2 point2, void **out)
{
	struct easing *made = make_easing(owner, EASING_CUBIC_BEZIER, 0);
	if (made) {
		made->point1 = point1;
		made->point2 = point2;
	}
	return easing_out(made, owner, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateLinear(void *iface, void *owner, void **out)
{
	return easing_out(make_easing(owner, EASING_LINEAR, 0), owner, out);
}

/* A step easing function has one step unless told otherwise, and its final step is the last of them. */
static HRESULT STDMETHODCALLTYPE easing_CreateStepCount(void *iface, void *owner, INT32 count, void **out)
{
	struct easing *made = make_easing(owner, EASING_STEP, 0);
	if (made)
		made->count = made->final_step = count;
	return easing_out(made, owner, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateStep(void *iface, void *owner, void **out)
{
	return easing_CreateStepCount(iface, owner, 1, out);
}

static HRESULT easing_make_with(enum easing_kind kind, void *owner, INT32 mode, INT32 count, float amount, void **out)
{
	struct easing *made = make_easing(owner, kind, mode);
	if (made) {
		made->count = count;
		made->amount = amount;
	}
	return easing_out(made, owner, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateBack(void *iface, void *owner, INT32 mode, float amplitude, void **out)
{
	return easing_make_with(EASING_BACK, owner, mode, 0, amplitude, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateBounce(void *iface, void *owner, INT32 mode, INT32 bounces, float bounciness, void **out)
{
	return easing_make_with(EASING_BOUNCE, owner, mode, bounces, bounciness, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateCircle(void *iface, void *owner, INT32 mode, void **out)
{
	return easing_make_with(EASING_CIRCLE, owner, mode, 0, 0, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateElastic(void *iface, void *owner, INT32 mode, INT32 oscillations, float springiness,
	void **out)
{
	return easing_make_with(EASING_ELASTIC, owner, mode, oscillations, springiness, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateExponential(void *iface, void *owner, INT32 mode, float exponent, void **out)
{
	return easing_make_with(EASING_EXPONENTIAL, owner, mode, 0, exponent, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreatePower(void *iface, void *owner, INT32 mode, float power, void **out)
{
	return easing_make_with(EASING_POWER, owner, mode, 0, power, out);
}

static HRESULT STDMETHODCALLTYPE easing_CreateSine(void *iface, void *owner, INT32 mode, void **out)
{
	return easing_make_with(EASING_SINE, owner, mode, 0, 0, out);
}

/* The compositor's own ways to make some of them, which it is the owner of. */
static HRESULT STDMETHODCALLTYPE compositor_CreateCubicBezierEasingFunction(void *iface, vector2 point1, vector2 point2, void **out)
{
	return easing_CreateCubicBezier(NULL, iface, point1, point2, out);
}

static HRESULT STDMETHODCALLTYPE compositor_CreateLinearEasingFunction(void *iface, void **out)
{
	return easing_CreateLinear(NULL, iface, out);
}

static HRESULT STDMETHODCALLTYPE compositor_CreateStepEasingFunction(void *iface, void **out)
{
	return easing_CreateStep(NULL, iface, out);
}

static HRESULT STDMETHODCALLTYPE compositor_CreateStepEasingFunctionWithCount(void *iface, INT32 count, void **out)
{
	return easing_CreateStepCount(NULL, iface, count, out);
}

/* CompositionEasingFunction's statics: one object, alive as long as the library. */
static void *easing_statics_table[17];
static struct node easing_statics;

static void build_easing_statics(void)
{
	void *makers[] = {easing_CreateCubicBezier, easing_CreateLinear, easing_CreateStep, easing_CreateStepCount, easing_CreateBack,
		easing_CreateBounce, easing_CreateCircle, easing_CreateElastic, easing_CreateExponential, easing_CreatePower, easing_CreateSine};
	UINT index;
	set_inspectable(easing_statics_table);
	for (index = 0; index < ARRAYSIZE(makers); ++index)
		easing_statics_table[6 + index] = makers[index];
	ICompositor_table[ICompositor_CreateCubicBezierEasingFunction_slot] = (void *)compositor_CreateCubicBezierEasingFunction;
	ICompositor_table[ICompositor_CreateLinearEasingFunction_slot] = (void *)compositor_CreateLinearEasingFunction;
	ICompositor2_table[ICompositor2_CreateStepEasingFunction_slot] = (void *)compositor_CreateStepEasingFunction;
	ICompositor2_table[ICompositor2_CreateStepEasingFunction_18_slot] = (void *)compositor_CreateStepEasingFunctionWithCount;
	node_init(&easing_statics, L"Windows.UI.Composition.CompositionEasingFunction", NULL);
	node_add(&easing_statics, &microsoft_identities[identity_ICompositionEasingFunctionStatics].windows, easing_statics_table);
}
