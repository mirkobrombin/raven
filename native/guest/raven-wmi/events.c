/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: events. Windows has the providers tell of them, or looks at a class again and again when the
 * query says how often; here a watch always looks: it lists the class, compares with what it saw last and gives an event for each
 * difference. */
#include "events.h"

enum { COMES = 1, GOES = 2, CHANGES = 4 };

static const class_property instance_event[] = {{L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"TargetInstance", CIM_OBJECT}, {L"TIME_CREATED", CIM_UINT64}};
static const class_property change_event[] = {{L"PreviousInstance", CIM_OBJECT}, {L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"TargetInstance", CIM_OBJECT},
	{L"TIME_CREATED", CIM_UINT64}};
static const class_property process_event[] = {{L"ExitStatus", CIM_UINT32}, {L"ParentProcessID", CIM_UINT32}, {L"ProcessID", CIM_UINT32}, {L"ProcessName", CIM_STRING},
	{L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"SessionID", CIM_UINT32}, {L"TIME_CREATED", CIM_UINT64}};
static const class_property volume_event[] = {{L"DriveName", CIM_STRING}, {L"EventType", CIM_UINT16}, {L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY},
	{L"TIME_CREATED", CIM_UINT64}};
static const class_property device_event[] = {{L"EventType", CIM_UINT16}, {L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY}, {L"TIME_CREATED", CIM_UINT64}};
static const class_property registry_event[] = {{L"Hive", CIM_STRING}, {L"KeyPath", CIM_STRING}, {L"RootPath", CIM_STRING}, {L"SECURITY_DESCRIPTOR", CIM_UINT8 | CIM_FLAG_ARRAY},
	{L"TIME_CREATED", CIM_UINT64}, {L"ValueName", CIM_STRING}};

static const class_schema schemas[] = {
	{L"__InstanceCreationEvent", PROPERTIES(instance_event)}, {L"__InstanceDeletionEvent", PROPERTIES(instance_event)},
	{L"__InstanceModificationEvent", PROPERTIES(change_event)}, {L"__InstanceOperationEvent", PROPERTIES(change_event)},
	{L"Win32_ProcessStartTrace", PROPERTIES(process_event)}, {L"Win32_ProcessStopTrace", PROPERTIES(process_event)},
	{L"Win32_VolumeChangeEvent", PROPERTIES(volume_event)}, {L"Win32_DeviceChangeEvent", PROPERTIES(device_event)},
	{L"RegistryKeyChangeEvent", PROPERTIES(registry_event), .space = L"default"}, {L"RegistryValueChangeEvent", PROPERTIES(registry_event), .space = L"default"},
	{L"RegistryTreeChangeEvent", PROPERTIES(registry_event), .space = L"default"},
};
const schema_table event_classes = {PROPERTIES(schemas)};

/* What each event is of, and the class whose changes make it when the query does not name one. */
static const struct {
	const WCHAR *name, *watched;
	int kinds;
} origins[] = {{L"__InstanceCreationEvent", NULL, COMES}, {L"__InstanceDeletionEvent", NULL, GOES}, {L"__InstanceModificationEvent", NULL, CHANGES},
	{L"__InstanceOperationEvent", NULL, COMES | GOES | CHANGES}, {L"Win32_ProcessStartTrace", L"Win32_Process", COMES},
	{L"Win32_ProcessStopTrace", L"Win32_Process", GOES}, {L"Win32_VolumeChangeEvent", L"Win32_LogicalDisk", COMES | GOES},
	{L"Win32_DeviceChangeEvent", L"Win32_LogicalDisk", COMES | GOES}};

struct event_watch {
	const class_schema *event, *target;
	WCHAR *condition;
	DWORD interval;
	int kinds;
	instance_list seen, ready;
	ULONG given;
	ULONGLONG looked;
};

static void clear_list(instance_list *list, ULONG from)
{
	for (; from < list->count; from++)
		IWbemClassObject_Release(&list->objects[from]->IWbemClassObject_iface);
	wmi_free(list->objects);
	ZeroMemory(list, sizeof(*list));
}

static class_object *find_in(const instance_list *list, const class_object *wanted)
{
	class_object *found = NULL;
	WCHAR *path = relative_path(wanted);
	for (ULONG i = 0; path && !found && i < list->count; i++) {
		WCHAR *other = relative_path(list->objects[i]);
		if (same_text(path, other))
			found = list->objects[i];
		wmi_free(other);
	}
	wmi_free(path);
	return found;
}

static void put_object(class_object *event, const WCHAR *name, class_object *object)
{
	VARIANT value = {{{VT_UNKNOWN}}};
	V_UNKNOWN(&value) = (IUnknown *)&object->IWbemClassObject_iface;
	IWbemClassObject_Put(&event->IWbemClassObject_iface, name, 0, &value, 0);
}
