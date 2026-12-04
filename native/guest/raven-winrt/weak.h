/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Weak references to Raven's Windows Runtime objects: IWeakReferenceSource as an interface of the object, IWeakReference as an object
 * of its own that outlives it and resolves to nothing once the object's count has reached zero. Any object with a reference count
 * of its own can hold one, whatever else it is built on. */
#ifndef RAVEN_WINRT_WEAK_H
#define RAVEN_WINRT_WEAK_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <inspectable.h>
#include <weakreference.h>

struct winrt_weak;

/* Embedded in the object it answers for; the object returns &source->iface for IID_IWeakReferenceSource. owner is the object's
 * IUnknown and refs its count: a weak reference resolves by raising that count only while it is above zero. */
struct winrt_weak_source {
	IWeakReferenceSource iface;
	IUnknown *owner;
	LONG *refs;
	struct winrt_weak *weak;
};

void winrt_weak_source_init(struct winrt_weak_source *source, IUnknown *owner, LONG *refs);
/* Called once the object's count has reached zero and before it is freed: its weak references resolve to nothing from then on. */
void winrt_weak_source_end(struct winrt_weak_source *source);

#endif
