/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: events. One goes to the handlers of the element it happens to, to those of the elements around it and to those of the
 * document: the function in an "on" property or attribute, the attached ones, the procedures VBScript names after them, and the programs that
 * listen through a connection point. */
#include "page.h"

/* ---- the event as an object ---- */

typedef struct {
	object base;
	WCHAR *type;
	happening what;
	node *source;
	BOOL stopped, prevented;
	VARIANT answer;
	int offset_x, offset_y;
	int screen_x, screen_y;
} event_object;

static event_object *of(object *self) { return (event_object *)self; }

static void destroy_event(object *self)
{
	event_object *const one = of(self);
	release_memory(one->type);
	VariantClear(&one->answer);
	if (one->source)
		object_drop(&one->source->base);
	if (one->what.from)
		object_drop(&one->what.from->base);
	if (one->what.to)
		object_drop(&one->what.to->base);
}

static HRESULT event_type(object *self, VARIANT *out) { return give_text(out, of(self)->type); }
static HRESULT event_source(object *self, VARIANT *out) { return give_node(out, of(self)->source); }
static HRESULT event_from(object *self, VARIANT *out) { return give_node(out, of(self)->what.from); }
static HRESULT event_to(object *self, VARIANT *out) { return give_node(out, of(self)->what.to); }
static HRESULT event_alt(object *self, VARIANT *out) { return give_flag(out, of(self)->what.alt); }
static HRESULT event_control(object *self, VARIANT *out) { return give_flag(out, of(self)->what.control); }
static HRESULT event_shift(object *self, VARIANT *out) { return give_flag(out, of(self)->what.shift); }
static HRESULT event_x(object *self, VARIANT *out) { return give_number(out, of(self)->what.x); }
static HRESULT event_y(object *self, VARIANT *out) { return give_number(out, of(self)->what.y); }
static HRESULT event_offset_x(object *self, VARIANT *out) { return give_number(out, of(self)->offset_x); }
static HRESULT event_offset_y(object *self, VARIANT *out) { return give_number(out, of(self)->offset_y); }
static HRESULT event_screen_x(object *self, VARIANT *out) { return give_number(out, of(self)->screen_x); }
static HRESULT event_screen_y(object *self, VARIANT *out) { return give_number(out, of(self)->screen_y); }
static HRESULT event_key(object *self, VARIANT *out) { return give_number(out, of(self)->what.key); }
static HRESULT event_button(object *self, VARIANT *out) { return give_number(out, of(self)->what.button); }
static HRESULT event_reason(object *self, VARIANT *out) { return give_number(out, 0); }
static HRESULT event_stopped(object *self, VARIANT *out) { return give_flag(out, of(self)->stopped); }
static HRESULT event_answer(object *self, VARIANT *out) { return VariantCopy(out, &of(self)->answer); }

static HRESULT put_event_key(object *self, VARIANT *value)
{
	of(self)->what.key = number_of(value, 0);
	return S_OK;
}

static HRESULT put_event_stopped(object *self, VARIANT *value)
{
	of(self)->stopped = flag_of(value);
	return S_OK;
}

static HRESULT put_event_answer(object *self, VARIANT *value)
{
	if (value->vt == VT_BOOL)
		of(self)->prevented = !value->boolVal;
	return VariantCopyInd(&of(self)->answer, value);
}

static HRESULT prevent(object *self, VARIANT *args, int count, VARIANT *out)
{
	of(self)->prevented = TRUE;
	return S_OK;
}

static HRESULT stop(object *self, VARIANT *args, int count, VARIANT *out)
{
	of(self)->stopped = TRUE;
	return S_OK;
}
