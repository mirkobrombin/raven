/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: queries for events, which give an object whenever something comes, changes or goes. */
#ifndef RAVEN_WMI_EVENTS_H
#define RAVEN_WMI_EVENTS_H

#include "wmi.h"

/* The classes of events. */
extern const schema_table event_classes;

typedef struct event_watch event_watch;

/* What a query for events asks: the class of the event, the class of the objects it tells about where the condition names one, the condition,
 * and how often to look. The watch takes the condition over when it opens. */
typedef struct event_query {
	const class_schema *event, *target;
	WCHAR *condition;
	DWORD interval;
} event_query;

HRESULT watch_open(const event_query *query, event_watch **out);
/* The next event, as WBEM_S_TIMEDOUT without one in so many milliseconds and WBEM_E_CALL_CANCELLED once the stop event, if any, is set. */
HRESULT watch_next(event_watch *watch, LONG timeout, HANDLE stop, class_object **out);
void watch_close(event_watch *watch);

/* In wmi.c: whether an object meets a condition, and an object's path, which the caller frees. */
HRESULT condition_holds(const class_object *row, const WCHAR *condition, BOOL *kept);
WCHAR *relative_path(const class_object *object);

#endif
