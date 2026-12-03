/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.UI.Internal.Input.InputSite, the class the Windows App SDK's input layer makes the input site of a content island from: its
 * factory takes the owner the site reports to and gives the site. Windows does not document it; what is written here is what that
 * layer is seen to call. */
#include "object.h"

static const IID iid_site_factory = {0x8ca0442d, 0xae80, 0x47b0, {0xaf, 0x23, 0x81, 0x3f, 0xc1, 0xda, 0x9c, 0xd0}};
/* The face FrameworkUdk asks a site for before making the site's activation configuration from it. */
static const IID iid_site_activation = {0xf77d91d0, 0x46ca, 0x4464, {0x99, 0xc1, 0x89, 0x02, 0xae, 0xd1, 0x76, 0x80}};

struct site {
	struct object object;
	IUnknown *owner;
};

static void destroy_site(struct object *object)
{
	struct site *self = (struct site *)object;
	if (self->owner)
		IUnknown_Release(self->owner);
}

TABLE(site_table, 0, INSPECTABLE);
TABLE(site_activation_table, 1, INSPECTABLE);
static const struct face_iid site_iids[] = {{&iid_site_activation, 1}, {NULL, 0}};
static const struct kind site_kind = {"InputSite", L"Windows.UI.Internal.Input.InputSite", site_iids, destroy_site};

static HRESULT WINAPI factory_create(void *iface, IUnknown *owner, IUnknown **out)
{
	const void *const *tables[] = {site_table.slots, site_activation_table.slots};
	struct site *self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!owner)
		return E_INVALIDARG;
	if (!(self = make(sizeof *self, &site_kind, tables, 2)))
		return E_OUTOFMEMORY;
	IUnknown_AddRef(owner);
	self->owner = owner;
	*out = face_of(&self->object, 0);
	return S_OK;
}

TABLE(class_factory_table, 0, FACTORY);
TABLE(class_site_factory_table, 1, INSPECTABLE, (const void *)factory_create);
static const struct face_iid class_iids[] = {{&iid_factory, 0}, {&iid_site_factory, 1}, {NULL, 0}};
static const struct kind class_kind = {"InputSite", L"Windows.UI.Internal.Input.InputSite", class_iids, NULL};
struct object input_site_class = {{class_factory_table.slots, class_site_factory_table.slots}, &class_kind};
