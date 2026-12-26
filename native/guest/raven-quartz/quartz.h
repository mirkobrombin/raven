/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the parts of quartz.dll, and the filters of qedit.dll, share. */
#pragma once

#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

static inline BOOL same(REFGUID left, REFGUID right) { return !memcmp(left, right, sizeof(GUID)); }

/* The height of a picture is negative in a header when its first line comes first. */
static inline LONG magnitude(LONG value) { return value < 0 ? -value : value; }

/* The identity methods of an interface that is the member `member` of an object, over its functions `query`, `reference` and `release`. */
#define FACE_OF(object, iface, member, query, reference, release) \
static inline object *of_##member(iface *self) { return CONTAINING_RECORD(self, object, member); } \
static HRESULT WINAPI member##_query(iface *self, REFIID iid, void **out) { return query(of_##member(self), iid, out); } \
static ULONG WINAPI member##_reference(iface *self) { return reference(of_##member(self)); } \
static ULONG WINAPI member##_release(iface *self) { return release(of_##member(self)); }

/* The methods of IDispatch for the dual interfaces, which programs call through their tables. */
#define NO_DISPATCH(iface, member) \
static HRESULT WINAPI member##_type_count(iface *self, UINT *count) { (void)self; return count ? (*count = 0, S_OK) : E_POINTER; } \
static HRESULT WINAPI member##_type(iface *self, UINT index, LCID locale, ITypeInfo **out) \
{ \
	(void)self, (void)index, (void)locale; \
	return out ? (*out = NULL, E_NOTIMPL) : E_POINTER; \
} \
static HRESULT WINAPI member##_names(iface *self, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids) \
{ \
	(void)self, (void)iid, (void)names, (void)count, (void)locale, (void)ids; \
	return E_NOTIMPL; \
} \
static HRESULT WINAPI member##_invoke(iface *self, DISPID id, REFIID iid, LCID locale, WORD flags, DISPPARAMS *given, VARIANT *result, EXCEPINFO *failure, \
	UINT *wrong) \
{ \
	(void)self, (void)id, (void)iid, (void)locale, (void)flags, (void)given, (void)result, (void)failure, (void)wrong; \
	return E_NOTIMPL; \
}

/* ---- parts of other objects ---- */

/* Gives an interface of the object beside IUnknown, with a reference. */
typedef HRESULT joint_find(void *owner, REFIID iid, void **out);
typedef void joint_destroy(void *owner);
/* The identity of an object that can be a part of another one: `own` is its own IUnknown, which counts its references, and every other
 * interface answers for `whole`, the object it is a part of or itself. */
typedef struct {
	IUnknown own;
	IUnknown *whole;
	LONG references;
	joint_find *find;
	joint_destroy *destroy;
	void *owner;
} joint;

/* The object has one reference, and `destroy` frees it. */
void open_joint(joint *self, void *owner, IUnknown *outer, joint_find *find, joint_destroy *destroy);
HRESULT query_joint(joint *self, REFIID iid, void **out);
ULONG reference_joint(joint *self);
ULONG release_joint(joint *self);
/* Hands a new object to the caller who asked for one of its interfaces. */
HRESULT hand_out(joint *self, REFIID iid, void **out);

/* ---- media types ---- */

HRESULT copy_type(AM_MEDIA_TYPE *to, const AM_MEDIA_TYPE *from);
void clear_type(AM_MEDIA_TYPE *type);
AM_MEDIA_TYPE *clone_type(const AM_MEDIA_TYPE *from);
void delete_type(AM_MEDIA_TYPE *type);
BOOL same_type(const AM_MEDIA_TYPE *left, const AM_MEDIA_TYPE *right);
/* Whether a type has what another one asks for; GUID_NULL there leaves a part open. */
BOOL fits_type(const AM_MEDIA_TYPE *type, const AM_MEDIA_TYPE *wanted);
/* The picture that a type of video describes, in its VIDEOINFOHEADER or VIDEOINFOHEADER2; NULL for another type. */
const BITMAPINFOHEADER *picture_of(const AM_MEDIA_TYPE *type);

/* ---- filters and pins ---- */

typedef struct filter filter;
typedef struct pin pin;

/* What a kind of pin does. Any but `accepts` may be NULL. */
typedef struct {
	BOOL (*accepts)(pin *self, const AM_MEDIA_TYPE *type);
	/* What a connection with a type that is not accepted gets instead of the usual error. */
	HRESULT (*refuses)(pin *self, const AM_MEDIA_TYPE *type);
	/* The types the pin offers, by index; VFW_S_NO_MORE_ITEMS after the last. */
	HRESULT (*offer)(pin *self, ULONG index, AM_MEDIA_TYPE *out);
	/* A connection with the type in `type` is made, before its buffers are, and one is over. */
	HRESULT (*joined)(pin *self);
	void (*left)(pin *self);
	/* The buffers an output pin needs. */
	void (*buffers)(pin *self, ALLOCATOR_PROPERTIES *wanted);
	/* The calls of an input pin, once the pin itself has seen to them. */
	HRESULT (*receive)(pin *self, IMediaSample *sample);
	HRESULT (*ended)(pin *self);
	void (*flush)(pin *self, BOOL begins);
	void (*segment)(pin *self);
	/* Interfaces beside those every pin has. */
	HRESULT (*query)(pin *self, REFIID iid, void **out);
	/* The output pin is read from through IAsyncReader, so no buffers are agreed on. */
	BOOL pulled;
	/* The samples stay the filter's own, and who gets them only reads them. */
	BOOL keeps;
	/* What comes in goes out at once, so it waits only when somebody behind the filter does. */
	BOOL passes;
	/* Of such a pin, once the other side took it: whether that side can read from it. */
	HRESULT (*reached)(pin *self);
} pin_class;

struct pin {
	IPin face;
	IMemInputPin input;
	IQualityControl quality;
	filter *owner;
	const pin_class *class;
	PIN_DIRECTION direction;
	WCHAR name[32];
	/* What the pin is found by, when that is not its name. */
	const WCHAR *id;
	IPin *peer;
	IMemInputPin *receiver;
	IMemAllocator *allocator;
	BOOL read_only;
	AM_MEDIA_TYPE type;
	REFERENCE_TIME start, stop;
	double rate;
	volatile LONG flushing, ended;
	/* A pin that the filter has dropped is kept for those who still know it. */
	pin *retired;
};

typedef struct {
	/* From stopped to paused, from paused to running, from running to paused and to stopped. Called without the lock. */
	HRESULT (*pause)(filter *self);
	HRESULT (*run)(filter *self, REFERENCE_TIME start);
	HRESULT (*hold)(filter *self);
	HRESULT (*stop)(filter *self);
	/* Waits until a pause is complete, as a renderer is with its first sample. */
	HRESULT (*settled)(filter *self, DWORD timeout);
	void (*clocked)(filter *self, IReferenceClock *clock);
	HRESULT (*query)(filter *self, REFIID iid, void **out);
	void (*destroy)(filter *self);
} filter_class;

struct filter {
	IBaseFilter face;
	joint joint;
	const filter_class *class;
	CLSID identity;
	CRITICAL_SECTION lock;
	volatile LONG state;
	REFERENCE_TIME started;
	IReferenceClock *clock;
	/* Not counted, as a graph counts its filters. */
	IFilterGraph *graph;
	IMediaEventSink *events;
	WCHAR name[MAX_FILTER_NAME];
	pin **pins, *retired;
	ULONG count, version;
};

/* An object larger than its filter starts with it. The filter has one reference. */
filter *make_filter(SIZE_T size, REFCLSID identity, IUnknown *outer, const filter_class *class);
/* The same for a pin, which the filter keeps and frees. */
pin *add_pin(filter *owner, SIZE_T size, PIN_DIRECTION direction, const WCHAR *name, const pin_class *class);
/* Drops the pins from `first` on, and disconnects them. */
void remove_pins(filter *owner, ULONG first);
ULONG reference_filter(filter *self);
ULONG release_filter(filter *self);
HRESULT query_filter(filter *self, REFIID iid, void **out);
HRESULT query_pin(pin *self, REFIID iid, void **out);
/* The graph hears an event of the filter; a graph that is gone does not. */
void tell_graph(filter *self, LONG code, LONG_PTR first, LONG_PTR second);

/* What an output pin gives the pin it is connected to. */
HRESULT take_buffer(pin *self, IMediaSample **out);
HRESULT deliver(pin *self, IMediaSample *sample);
void deliver_end(pin *self);
void deliver_flush(pin *self, BOOL begins);
void deliver_segment(pin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate);

/* ---- showing samples on time ---- */

typedef struct {
	filter *owner;
	/* Set by a change of the state and by a flush; the first sample is there. */
	HANDLE wake, ready;
	/* When the last sample is over. */
	REFERENCE_TIME until;
} pacer;

void open_pacer(pacer *self, filter *owner);
void close_pacer(pacer *self);
/* The filter leaves the stopped state with that input, and the state has changed in any way. */
void begin_pace(pacer *self, pin *input);
void change_pace(pacer *self);
void flush_pace(pacer *self, BOOL begins);
HRESULT settle_pace(pacer *self, DWORD timeout);
/* Waits for a time of the stream; what a sample is answered with when the filter stops or is flushed before. */
HRESULT wait_pace(pacer *self, const pin *input, REFERENCE_TIME time);
/* Tells the graph that all was shown, once the last sample is over. */
void end_pace(pacer *self, const pin *input);

/* ---- clocks ---- */

/* The events and semaphores that a clock sets once it shows their time. */
typedef struct alarm alarm;
typedef struct {
	REFERENCE_TIME (*now)(void *owner);
	void *owner;
	CRITICAL_SECTION lock;
	HANDLE news, thread;
	alarm *first;
	BOOL leaving;
} alarms;

void open_alarms(alarms *self, REFERENCE_TIME (*now)(void *owner), void *owner);
void close_alarms(alarms *self);
/* A period of zero makes an event that is set once, another one a semaphore that is released again and again. */
HRESULT add_alarm(alarms *self, REFERENCE_TIME time, REFERENCE_TIME period, HANDLE handle, DWORD_PTR *cookie);
HRESULT remove_alarm(alarms *self, DWORD_PTR cookie);
/* The time since the system started, in 100 ns and as fine as the system counts. */
REFERENCE_TIME system_time(void);

/* ---- the objects ---- */

HRESULT make_allocator(IMemAllocator **out);
HRESULT make_joined_allocator(IUnknown *outer, REFIID iid, void **out);
HRESULT make_system_clock(IUnknown *outer, REFIID iid, void **out);
HRESULT make_graph(IUnknown *outer, REFIID iid, void **out);
HRESULT make_reader(IUnknown *outer, REFIID iid, void **out);
HRESULT make_splitter(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
HRESULT make_sound_renderer(IUnknown *outer, REFIID iid, void **out);
HRESULT make_sounds(IUnknown *outer, REFIID iid, void **out);
HRESULT make_pictures(IUnknown *outer, REFIID iid, void **out);
HRESULT make_colours(IUnknown *outer, REFIID iid, void **out);
HRESULT make_video_renderer(REFCLSID identity, IUnknown *outer, REFIID iid, void **out);
/* Positions in seconds, a part of an object that has IMediaSeeking as well. */
typedef struct {
	IMediaPosition position;
	/* Not counted, as it is the whole object. */
	IUnknown *outer;
} seconds;
void make_seconds(seconds *self, IUnknown *outer);
/* Seeking for a renderer, which asks the filter above its input pin: `outer` is the renderer, and the IUnknown given is the inner one. */
HRESULT make_pass_through(IUnknown *outer, IPin *input, IUnknown **out);
HRESULT make_passer(IUnknown *outer, REFIID iid, void **out);
static inline HRESULT hand_over(filter *made, REFIID iid, void **out) { return made ? hand_out(&made->joint, iid, out) : E_OUTOFMEMORY; }
