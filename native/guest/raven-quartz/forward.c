/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the graph passes on to the filter that shows the pictures and to the one that plays the sound. */
#include "graph.h"

/* Calls a method of the first filter that has the interface. */
#define PASS(iface, member, name, method, declared, ...) \
static HRESULT WINAPI member##_##name declared \
{ \
	iface *part; \
	HRESULT status = find_part(of_##member(self), &IID_##iface, (void **)&part); \
	if (SUCCEEDED(status)) { \
		status = part->lpVtbl->method(part, ##__VA_ARGS__); \
		iface##_Release(part); \
	} \
	return status; \
}

#define PUT(iface, member, property) PASS(iface, member, put_##property, put_##property, (iface *self, LONG value), value)
#define GET(iface, member, property) PASS(iface, member, get_##property, get_##property, (iface *self, LONG *out), out)
#define BOTH(iface, member, property) PUT(iface, member, property) GET(iface, member, property)
#define FOUR(iface, member, method) \
PASS(iface, member, method, method, (iface *self, LONG left, LONG top, LONG width, LONG height), left, top, width, height)
#define FOUR_OUT(iface, member, method) \
PASS(iface, member, method, method, (iface *self, LONG *left, LONG *top, LONG *width, LONG *height), left, top, width, height)
#define SIZE_OUT(iface, member, method) PASS(iface, member, method, method, (iface *self, LONG *width, LONG *height), width, height)
#define PLAIN(iface, member, method) PASS(iface, member, method, method, (iface *self))

/* ---- IVideoWindow ---- */

FACE_OF(graph, IVideoWindow, window, query_graph, reference_graph, release_graph)
NO_DISPATCH(IVideoWindow, window)
PASS(IVideoWindow, window, put_Caption, put_Caption, (IVideoWindow *self, BSTR text), text)
PASS(IVideoWindow, window, get_Caption, get_Caption, (IVideoWindow *self, BSTR *out), out)
BOTH(IVideoWindow, window, WindowStyle)
BOTH(IVideoWindow, window, WindowStyleEx)
BOTH(IVideoWindow, window, AutoShow)
BOTH(IVideoWindow, window, WindowState)
BOTH(IVideoWindow, window, BackgroundPalette)
BOTH(IVideoWindow, window, Visible)
BOTH(IVideoWindow, window, Left)
BOTH(IVideoWindow, window, Width)
BOTH(IVideoWindow, window, Top)
BOTH(IVideoWindow, window, Height)
PASS(IVideoWindow, window, put_Owner, put_Owner, (IVideoWindow *self, OAHWND owner), owner)
PASS(IVideoWindow, window, get_Owner, get_Owner, (IVideoWindow *self, OAHWND *out), out)
PASS(IVideoWindow, window, put_MessageDrain, put_MessageDrain, (IVideoWindow *self, OAHWND drain), drain)
PASS(IVideoWindow, window, get_MessageDrain, get_MessageDrain, (IVideoWindow *self, OAHWND *out), out)
BOTH(IVideoWindow, window, BorderColor)
BOTH(IVideoWindow, window, FullScreenMode)
PASS(IVideoWindow, window, SetWindowForeground, SetWindowForeground, (IVideoWindow *self, LONG focus), focus)
PASS(IVideoWindow, window, NotifyOwnerMessage, NotifyOwnerMessage, (IVideoWindow *self, OAHWND owner, LONG message, LONG_PTR first, LONG_PTR second),
	owner, message, first, second)
FOUR(IVideoWindow, window, SetWindowPosition)
FOUR_OUT(IVideoWindow, window, GetWindowPosition)
SIZE_OUT(IVideoWindow, window, GetMinIdealImageSize)
SIZE_OUT(IVideoWindow, window, GetMaxIdealImageSize)
FOUR_OUT(IVideoWindow, window, GetRestorePosition)
PASS(IVideoWindow, window, HideCursor, HideCursor, (IVideoWindow *self, LONG hide), hide)
PASS(IVideoWindow, window, IsCursorHidden, IsCursorHidden, (IVideoWindow *self, LONG *out), out)

#define OF_BOTH(member, property) .put_##property = member##_put_##property, .get_##property = member##_get_##property
#define IDENTITY(member) .QueryInterface = member##_query, .AddRef = member##_reference, .Release = member##_release, \
	.GetTypeInfoCount = member##_type_count, .GetTypeInfo = member##_type, .GetIDsOfNames = member##_names, .Invoke = member##_invoke

static IVideoWindowVtbl window_table = {IDENTITY(window), OF_BOTH(window, Caption), OF_BOTH(window, WindowStyle), OF_BOTH(window, WindowStyleEx),
	OF_BOTH(window, AutoShow), OF_BOTH(window, WindowState), OF_BOTH(window, BackgroundPalette), OF_BOTH(window, Visible), OF_BOTH(window, Left),
	OF_BOTH(window, Width), OF_BOTH(window, Top), OF_BOTH(window, Height), OF_BOTH(window, Owner), OF_BOTH(window, MessageDrain),
	OF_BOTH(window, BorderColor), OF_BOTH(window, FullScreenMode), .SetWindowForeground = window_SetWindowForeground,
	.NotifyOwnerMessage = window_NotifyOwnerMessage, .SetWindowPosition = window_SetWindowPosition, .GetWindowPosition = window_GetWindowPosition,
	.GetMinIdealImageSize = window_GetMinIdealImageSize, .GetMaxIdealImageSize = window_GetMaxIdealImageSize,
	.GetRestorePosition = window_GetRestorePosition, .HideCursor = window_HideCursor, .IsCursorHidden = window_IsCursorHidden};

/* ---- IBasicVideo2 ---- */

FACE_OF(graph, IBasicVideo2, picture, query_graph, reference_graph, release_graph)
NO_DISPATCH(IBasicVideo2, picture)
PASS(IBasicVideo2, picture, get_AvgTimePerFrame, get_AvgTimePerFrame, (IBasicVideo2 *self, REFTIME *out), out)
GET(IBasicVideo2, picture, BitRate)
GET(IBasicVideo2, picture, BitErrorRate)
GET(IBasicVideo2, picture, VideoWidth)
GET(IBasicVideo2, picture, VideoHeight)
BOTH(IBasicVideo2, picture, SourceLeft)
BOTH(IBasicVideo2, picture, SourceWidth)
BOTH(IBasicVideo2, picture, SourceTop)
BOTH(IBasicVideo2, picture, SourceHeight)
BOTH(IBasicVideo2, picture, DestinationLeft)
BOTH(IBasicVideo2, picture, DestinationWidth)
BOTH(IBasicVideo2, picture, DestinationTop)
BOTH(IBasicVideo2, picture, DestinationHeight)
FOUR(IBasicVideo2, picture, SetSourcePosition)
FOUR_OUT(IBasicVideo2, picture, GetSourcePosition)
PLAIN(IBasicVideo2, picture, SetDefaultSourcePosition)
FOUR(IBasicVideo2, picture, SetDestinationPosition)
FOUR_OUT(IBasicVideo2, picture, GetDestinationPosition)
PLAIN(IBasicVideo2, picture, SetDefaultDestinationPosition)
SIZE_OUT(IBasicVideo2, picture, GetVideoSize)
PASS(IBasicVideo2, picture, GetVideoPaletteEntries, GetVideoPaletteEntries, (IBasicVideo2 *self, LONG first, LONG count, LONG *given, LONG *out), first,
	count, given, out)
PASS(IBasicVideo2, picture, GetCurrentImage, GetCurrentImage, (IBasicVideo2 *self, LONG *size, LONG *out), size, out)
PLAIN(IBasicVideo2, picture, IsUsingDefaultSource)
PLAIN(IBasicVideo2, picture, IsUsingDefaultDestination)
SIZE_OUT(IBasicVideo2, picture, GetPreferredAspectRatio)

static IBasicVideo2Vtbl picture_table = {IDENTITY(picture), .get_AvgTimePerFrame = picture_get_AvgTimePerFrame, .get_BitRate = picture_get_BitRate,
	.get_BitErrorRate = picture_get_BitErrorRate, .get_VideoWidth = picture_get_VideoWidth, .get_VideoHeight = picture_get_VideoHeight,
	OF_BOTH(picture, SourceLeft), OF_BOTH(picture, SourceWidth), OF_BOTH(picture, SourceTop), OF_BOTH(picture, SourceHeight),
	OF_BOTH(picture, DestinationLeft), OF_BOTH(picture, DestinationWidth), OF_BOTH(picture, DestinationTop), OF_BOTH(picture, DestinationHeight),
	.SetSourcePosition = picture_SetSourcePosition, .GetSourcePosition = picture_GetSourcePosition,
	.SetDefaultSourcePosition = picture_SetDefaultSourcePosition, .SetDestinationPosition = picture_SetDestinationPosition,
	.GetDestinationPosition = picture_GetDestinationPosition, .SetDefaultDestinationPosition = picture_SetDefaultDestinationPosition,
	.GetVideoSize = picture_GetVideoSize, .GetVideoPaletteEntries = picture_GetVideoPaletteEntries, .GetCurrentImage = picture_GetCurrentImage,
	.IsUsingDefaultSource = picture_IsUsingDefaultSource, .IsUsingDefaultDestination = picture_IsUsingDefaultDestination,
	.GetPreferredAspectRatio = picture_GetPreferredAspectRatio};

/* ---- IBasicAudio ---- */

FACE_OF(graph, IBasicAudio, sound, query_graph, reference_graph, release_graph)
NO_DISPATCH(IBasicAudio, sound)
BOTH(IBasicAudio, sound, Volume)
BOTH(IBasicAudio, sound, Balance)
static IBasicAudioVtbl sound_table = {IDENTITY(sound), OF_BOTH(sound, Volume), OF_BOTH(sound, Balance)};

void set_forward_tables(graph *self)
{
	self->window.lpVtbl = &window_table;
	self->picture.lpVtbl = &picture_table;
	self->sound.lpVtbl = &sound_table;
}
