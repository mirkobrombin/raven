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
static const IID iid_configuration_factory = {0x4c8421ca, 0x3863, 0x5236, {0xb0, 0x9a, 0x75, 0x7c, 0xf6, 0x8c, 0x5f, 0xa5}};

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

/* Windows.UI.Internal.Input.ActivationConfigurationInputObject: made from the activation face of a site, it holds the site's two
 * policies, whether a pointer that lands on the island activates its window and whether that pointer is then eaten. They are kept as
 * they are set; Raven's windows activate on a click whatever they say. */
struct configuration {
	struct object object;
	IUnknown *site;
	INT32 activate, eat;
};

static void destroy_configuration(struct object *object)
{
	struct configuration *self = (struct configuration *)object;
	if (self->site)
		IUnknown_Release(self->site);
}

static HRESULT WINAPI configuration_get_activate(void *iface, INT32 *out)
{
	if (!out)
		return E_POINTER;
	*out = ((struct configuration *)owner(iface))->activate;
	return S_OK;
}

static HRESULT WINAPI configuration_put_activate(void *iface, INT32 value)
{
	((struct configuration *)owner(iface))->activate = value;
	return S_OK;
}

static HRESULT WINAPI configuration_get_eat(void *iface, INT32 *out)
{
	if (!out)
		return E_POINTER;
	*out = ((struct configuration *)owner(iface))->eat;
	return S_OK;
}

static HRESULT WINAPI configuration_put_eat(void *iface, INT32 value)
{
	((struct configuration *)owner(iface))->eat = value;
	return S_OK;
}

TABLE(configuration_table, 0, INSPECTABLE, (const void *)configuration_get_activate, (const void *)configuration_put_activate,
	(const void *)configuration_get_eat, (const void *)configuration_put_eat);
static const struct face_iid configuration_iids[] = {{NULL, 0}};
static const struct kind configuration_kind = {"ActivationConfigurationInputObject", L"Windows.UI.Internal.Input.ActivationConfigurationInputObject",
	configuration_iids, destroy_configuration};

static HRESULT WINAPI configuration_create(void *iface, IUnknown *site, IUnknown **out)
{
	const void *const *tables[] = {configuration_table.slots};
	struct configuration *self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!site)
		return E_INVALIDARG;
	if (!(self = make(sizeof *self, &configuration_kind, tables, 1)))
		return E_OUTOFMEMORY;
	IUnknown_AddRef(site);
	self->site = site;
	*out = face_of(&self->object, 0);
	return S_OK;
}

TABLE(configuration_class_table, 0, FACTORY);
TABLE(configuration_class_create_table, 1, INSPECTABLE, (const void *)configuration_create);
static const struct face_iid configuration_class_iids[] = {{&iid_factory, 0}, {&iid_configuration_factory, 1}, {NULL, 0}};
static const struct kind configuration_class_kind = {"ActivationConfigurationInputObject",
	L"Windows.UI.Internal.Input.ActivationConfigurationInputObject", configuration_class_iids, NULL};
struct object activation_configuration_class = {{configuration_class_table.slots, configuration_class_create_table.slots},
	&configuration_class_kind};
