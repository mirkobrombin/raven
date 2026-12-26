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

static void tell(event_watch *watch, int kind, class_object *before, class_object *after)
{
	class_object *const object = after ? after : before;
	const class_schema *schema = watch->event;
	FILETIME now;
	BOOL kept = TRUE;
	class_object *event;
	if (!(watch->kinds & kind))
		return;
	/* Whoever asks for any change gets each by its own class. */
	if (same_text(schema->name, L"__InstanceOperationEvent"))
		schema = &schemas[kind == COMES ? 0 : kind == GOES ? 1 : 2];
	if (!(event = make_object(schema, TRUE)))
		return;
	GetSystemTimeAsFileTime(&now);
	put_number(event, L"TIME_CREATED", ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime);
	if (value_of(event, L"TargetInstance"))
		put_object(event, L"TargetInstance", object);
	if (kind == CHANGES)
		put_object(event, L"PreviousInstance", before);
	if (value_of(event, L"ProcessName")) {
		put_text(event, L"ProcessName", text_of(object, L"Name"));
		put_number(event, L"ProcessID", (ULONG)number_of(object, L"ProcessId", 0));
		put_number(event, L"ParentProcessID", (ULONG)number_of(object, L"ParentProcessId", 0));
		put_number(event, L"SessionID", (ULONG)number_of(object, L"SessionId", 0));
		put_number(event, L"ExitStatus", 0);
	}
	put_text(event, L"DriveName", text_of(object, L"DeviceID"));
	put_number(event, L"EventType", kind == COMES ? 2 : 3);
	if (watch->condition && (condition_holds(event, watch->condition, &kept) != S_OK || !kept))
		IWbemClassObject_Release(&event->IWbemClassObject_iface);
	else
		add_instance(&watch->ready, event);
}

static void look(event_watch *watch, BOOL first)
{
	instance_list now = {0};
	watch->target->fill(watch->target, &now);
	for (ULONG i = 0; !first && i < now.count; i++) {
		class_object *before = find_in(&watch->seen, now.objects[i]);
		if (!before)
			tell(watch, COMES, NULL, now.objects[i]);
		else if (watch->kinds & CHANGES && IWbemClassObject_CompareTo(&before->IWbemClassObject_iface, 0, &now.objects[i]->IWbemClassObject_iface) != WBEM_S_SAME)
			tell(watch, CHANGES, before, now.objects[i]);
	}
	for (ULONG i = 0; !first && i < watch->seen.count; i++)
		if (!find_in(&now, watch->seen.objects[i]))
			tell(watch, GOES, watch->seen.objects[i], NULL);
	clear_list(&watch->seen, 0);
	watch->seen = now;
}

HRESULT watch_open(const event_query *query, event_watch **out)
{
	event_watch *watch = wmi_alloc(sizeof(*watch));
	*out = watch;
	if (!watch)
		return E_OUTOFMEMORY;
	watch->event = query->event;
	watch->target = query->target;
	watch->condition = query->condition;
	watch->interval = query->interval;
	for (ULONG i = 0; i < ARRAYSIZE(origins); i++)
		if (same_text(origins[i].name, query->event->name)) {
			watch->kinds = origins[i].kinds;
			if (origins[i].watched)
				watch->target = find_schema(NULL, origins[i].watched, -1);
		}
	/* Without a class to look at, as for the registry's events, nothing ever comes. */
	if (watch->target && !watch->target->fill)
		watch->target = NULL;
	if (watch->target)
		look(watch, TRUE);
	watch->looked = GetTickCount64();
	return S_OK;
}

HRESULT watch_next(event_watch *watch, LONG timeout, HANDLE stop, class_object **out)
{
	const ULONGLONG start = GetTickCount64();
	*out = NULL;
	for (;;) {
		const ULONGLONG now = GetTickCount64();
		DWORD wait = INFINITE;
		/* One who asks often without waiting sees what is new as often as the query says too. */
		if (watch->target && now - watch->looked >= watch->interval) {
			look(watch, FALSE);
			watch->looked = now;
		}
		if (watch->given < watch->ready.count) {
			*out = watch->ready.objects[watch->given++];
			if (watch->given == watch->ready.count) {
				clear_list(&watch->ready, watch->given);
				watch->given = 0;
			}
			return S_OK;
		}
		if (watch->target)
			wait = (DWORD)(watch->interval - (now - watch->looked));
		if (timeout != WBEM_INFINITE) {
			if (now - start >= (ULONGLONG)timeout)
				return WBEM_S_TIMEDOUT;
			wait = min(wait, (DWORD)(timeout - (now - start)));
		}
		if (!stop)
			Sleep(wait);
		else if (WaitForSingleObject(stop, wait) == WAIT_OBJECT_0)
			return WBEM_E_CALL_CANCELLED;
	}
}

void watch_close(event_watch *watch)
{
	if (!watch)
		return;
	clear_list(&watch->seen, 0);
	clear_list(&watch->ready, watch->given);
	wmi_free(watch->condition);
	wmi_free(watch);
}
