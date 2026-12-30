/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Which OpenCL device is the graphics card an adapter of DXGI stands for: the one with its identity where both libraries tell it, else the
 * one in its slot, else one of the same maker. */
#include "clinterop.h"
#include <initguid.h>

/* DXVK's interface to the Vulkan device behind an adapter. */
DEFINE_GUID(IID_vulkan_adapter, 0x3a6d8f2c, 0xb0e8, 0x4ab4, 0xb4, 0xdc, 0x4f, 0xd2, 0x48, 0x91, 0xbf, 0xa5);
typedef struct vulkan_adapter vulkan_adapter;
struct vulkan_adapter {
	const struct {
		HRESULT (WINAPI *QueryInterface)(vulkan_adapter *self, REFIID iid, void **out);
		ULONG (WINAPI *AddRef)(vulkan_adapter *self);
		ULONG (WINAPI *Release)(vulkan_adapter *self);
		void (WINAPI *GetVulkanHandles)(vulkan_adapter *self, void **instance, void **device);
	} *calls;
};

enum { PROPERTIES_2 = 1000059001, ID_PROPERTIES = 1000071004, PCI_PROPERTIES = 1000212000, SOFTWARE_DEVICE = 4, UNKNOWN = -1 };

typedef struct {
	UINT type;
	void *next;
	UINT domain, bus, device, function;
} pci_properties;

typedef struct {
	UINT type;
	void *next;
	BYTE device[16], driver[16], luid[8];
	UINT nodes, luid_valid;
} id_properties;

/* VkPhysicalDeviceProperties2, with room for the limits nobody reads here. */
typedef struct {
	UINT type;
	void *next;
	DECLSPEC_ALIGN(8) UINT api;
	UINT driver, vendor, device, kind;
	BYTE rest[1200];
} properties;

typedef struct {
	UINT vendor;
	BOOL software, told;
	BYTE uuid[16];
	pci_properties place;
} card;

static BOOL ask_vulkan(IDXGIAdapter *adapter, card *out)
{
	typedef void (WINAPI *ask)(void *device, properties *out);
	const HMODULE library = GetModuleHandleW(L"vulkan-1.dll");
	void *(WINAPI *find)(void *instance, const char *name) = library ? (void *)GetProcAddress(library, "vkGetInstanceProcAddr") : NULL;
	pci_properties place = {PCI_PROPERTIES, NULL, UNKNOWN, UNKNOWN, UNKNOWN, UNKNOWN};
	id_properties ids = {ID_PROPERTIES, &place};
	properties all = {PROPERTIES_2, &ids};
	void *instance = NULL, *device = NULL;
	vulkan_adapter *interop;
	ask question;
	if (!find || FAILED(IDXGIAdapter_QueryInterface(adapter, &IID_vulkan_adapter, (void **)&interop)))
		return FALSE;
	interop->calls->GetVulkanHandles(interop, &instance, &device);
	interop->calls->Release(interop);
	if (!device || !(question = (ask)find(instance, "vkGetPhysicalDeviceProperties2")))
		return FALSE;
	question(device, &all);
	out->software = all.kind == SOFTWARE_DEVICE;
	out->vendor = all.vendor;
	memcpy(out->uuid, ids.device, sizeof out->uuid);
	out->place = place;
	return TRUE;
}

static BOOL same_card(const card *card, cl_object device)
{
	const compute *const cl = open_cl();
	ULONGLONG type = 0;
	UINT place[4], vendor = 0;
	BYTE uuid[16];
	cl->device_info(device, DEVICE_TYPE, sizeof type, &type, NULL);
	/* Drawing and computing without a card both happen on the processor. */
	if (card->software || type & TYPE_CPU)
		return card->software && type & TYPE_CPU;
	if (card->told && !cl->device_info(device, DEVICE_UUID, sizeof uuid, uuid, NULL) && !memcmp(uuid, card->uuid, sizeof uuid))
		return TRUE;
	if (card->told && card->place.bus != (UINT)UNKNOWN && !cl->device_info(device, DEVICE_PCI, sizeof place, place, NULL))
		return place[0] == card->place.domain && place[1] == card->place.bus && place[2] == card->place.device && place[3] == card->place.function;
	return !cl->device_info(device, DEVICE_VENDOR, sizeof vendor, &vendor, NULL) && (vendor == card->vendor || !card->vendor);
}

IDXGIAdapter *adapter_of(IUnknown *device)
{
	IDXGIAdapter *adapter = NULL;
	IDXGIDevice *dxgi;
	if (SUCCEEDED(IUnknown_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi))) {
		if (FAILED(IDXGIDevice_GetAdapter(dxgi, &adapter)))
			adapter = NULL;
		IDXGIDevice_Release(dxgi);
	}
	return adapter;
}

/* Leaves the devices that match at the start of the list, and tells how many. */
static UINT keep_matching(const card *card, cl_object *list, UINT count)
{
	UINT index, kept = 0;
	for (index = 0; index < count; ++index)
		if (same_card(card, list[index]))
			list[kept++] = list[index];
	return kept;
}

BOOL holds_text(const char *text, const char *part)
{
	const int length = lstrlenA(part);
	for (; text && *text; ++text)
		if (!memcmp(text, part, min(length, lstrlenA(text))) && lstrlenA(text) >= length)
			return TRUE;
	return FALSE;
}

/* The same for the card the current context of OpenGL draws with, which only its names tell. */
UINT devices_drawing(cl_object *list, UINT count)
{
	card card = {0};
	card.vendor = drawing_vendor(&card.software);
	return keep_matching(&card, list, count);
}

UINT matching_devices(IDXGIAdapter *adapter, cl_object *list, UINT count)
{
	DXGI_ADAPTER_DESC about;
	card card = {0};
	if (FAILED(IDXGIAdapter_GetDesc(adapter, &about)))
		return 0;
	card.vendor = about.VendorId;
	card.told = ask_vulkan(adapter, &card);
	return keep_matching(&card, list, count);
}
