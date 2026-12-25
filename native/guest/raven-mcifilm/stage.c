/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The stage of a film: its thread, its graph and its windows. */
#include "film.h"

#define WM_FILM (WM_USER + 1)

static const WCHAR control_name[] = L"RavenFilmControl", window_name[] = L"RavenFilm";

static HINSTANCE module_of(void)
{
	HMODULE found = NULL;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const WCHAR *)control_name, &found);
	return found;
}

/* ---- the graph ---- */

/* The time of a frame, from the pictures the renderer gets. */
static LONGLONG frame_time(IBaseFilter *renderer)
{
	IEnumPins *pins;
	IPin *pin;
	AM_MEDIA_TYPE type;
	LONGLONG time = 0;
	if (FAILED(IBaseFilter_EnumPins(renderer, &pins)))
		return 0;
	while (!time && IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		if (SUCCEEDED(IPin_ConnectionMediaType(pin, &type))) {
			/* The two video headers have the time at the same place. */
			if (type.pbFormat && type.cbFormat >= sizeof(VIDEOINFOHEADER))
				time = ((const VIDEOINFOHEADER *)type.pbFormat)->AvgTimePerFrame;
			CoTaskMemFree(type.pbFormat);
			if (type.pUnk)
				IUnknown_Release(type.pUnk);
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return time;
}

static IBaseFilter *add_renderer(film *self)
{
	IBaseFilter *renderer;
	IVMRFilterConfig *config;
	if (FAILED(CoCreateInstance(&CLSID_VideoMixingRenderer, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)&renderer)))
		return NULL;
	if (SUCCEEDED(IBaseFilter_QueryInterface(renderer, &IID_IVMRFilterConfig, (void **)&config))) {
		IVMRFilterConfig_SetRenderingMode(config, VMRMode_Windowless);
		IVMRFilterConfig_Release(config);
		if (SUCCEEDED(IGraphBuilder_AddFilter(self->graph, renderer, L"Pictures")) &&
			SUCCEEDED(IBaseFilter_QueryInterface(renderer, &IID_IVMRWindowlessControl, (void **)&self->picture)))
			return renderer;
	}
	IBaseFilter_Release(renderer);
	return NULL;
}

/* The bits of a pixel, as the header of the first stream of pictures of an AVI file has them. */
static int depth_of(const WCHAR *path)
{
	BYTE head[4096];
	DWORD got = 0;
	int depth = 0;
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	if (!ReadFile(file, head, sizeof head, &got, NULL))
		got = 0;
	CloseHandle(file);
	BOOL pictures = FALSE;
	for (DWORD at = 0; at + 24 <= got && !depth; ++at) {
		pictures |= !memcmp(head + at, "strhvids", 4) && at + 12 <= got && !memcmp(head + at + 8, "vids", 4);
		if (pictures && !memcmp(head + at, "strf", 4))
			depth = head[at + 22] | head[at + 23] << 8;
	}
	return depth;
}

static MCIERROR load(film *self)
{
	LONGLONG duration = 0;
	LONG volume;
	if (GetFileAttributesW(self->path) == INVALID_FILE_ATTRIBUTES)
		return MCIERR_FILE_NOT_FOUND;
	if (FAILED(CoCreateInstance(&CLSID_FilterGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IGraphBuilder, (void **)&self->graph)))
		return MCIERR_CANNOT_LOAD_DRIVER;
	IBaseFilter *const renderer = add_renderer(self);
	if (FAILED(IGraphBuilder_RenderFile(self->graph, self->path, NULL)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaControl, (void **)&self->media)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaSeeking, (void **)&self->seeking)) ||
		FAILED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaEventEx, (void **)&self->events)) ||
		FAILED(IMediaSeeking_GetDuration(self->seeking, &duration))) {
		if (renderer)
			IBaseFilter_Release(renderer);
		return MCIERR_INVALID_FILE;
	}
	if (renderer) {
		if (FAILED(IVMRWindowlessControl_GetNativeVideoSize(self->picture, &self->size.cx, &self->size.cy, NULL, NULL)) || !self->size.cx) {
			/* Sound only: a renderer that gets nothing would have the graph wait for it. */
			IVMRWindowlessControl_Release(self->picture);
			self->picture = NULL;
			IGraphBuilder_RemoveFilter(self->graph, renderer);
		} else if (!(self->frame = frame_time(renderer))) {
			self->frame = 400000;
		}
		IBaseFilter_Release(renderer);
	}
	if (SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IBasicAudio, (void **)&self->sound)) && FAILED(IBasicAudio_get_Volume(self->sound, &volume))) {
		IBasicAudio_Release(self->sound);
		self->sound = NULL;
	}
	self->format = self->picture ? MCI_FORMAT_FRAMES : MCI_FORMAT_MILLISECONDS;
	if (!self->picture)
		self->frame = 10000;
	self->length = (DWORD)((duration + self->frame / 2) / self->frame);
	self->depth = IS_AVI ? depth_of(self->path) : 0;
	self->volume = IS_AVI && !self->sound ? 500 : 1000;
	return 0;
}

static void unload(film *self)
{
	if (self->media)
		IMediaControl_Stop(self->media);
	if (self->picture)
		IVMRWindowlessControl_Release(self->picture);
	if (self->sound)
		IBasicAudio_Release(self->sound);
	if (self->events)
		IMediaEventEx_Release(self->events);
	if (self->seeking)
		IMediaSeeking_Release(self->seeking);
	if (self->media)
		IMediaControl_Release(self->media);
	if (self->graph)
		IGraphBuilder_Release(self->graph);
}

/* ---- playing ---- */

DWORD film_position(film *self)
{
	LONGLONG now;
	if ((self->mode != MCI_MODE_PLAY && self->mode != MCI_MODE_PAUSE) || self->reverse || !self->seeking || FAILED(IMediaSeeking_GetCurrentPosition(self->seeking, &now)))
		return self->position;
	const LONGLONG at = now / self->frame;
	return at < self->from ? self->from : at > self->until ? self->until : (DWORD)at;
}

static void tell(film *self, UINT how)
{
	const HWND window = self->notified;
	self->notified = NULL;
	if (window)
		mciDriverNotify(window, self->id, how);
}

void film_halt(film *self, UINT how)
{
	if (self->mode == MCI_MODE_PLAY || self->mode == MCI_MODE_PAUSE) {
		self->position = film_position(self);
		IMediaControl_Pause(self->media);
	}
	self->mode = MCI_MODE_STOP;
	self->reverse = FALSE;
	film_fill_screen(self, FALSE);
	tell(self, how);
	SetEvent(self->idle);
}

/* The time of a position; the end has no picture, the one before it stays. */
static LONGLONG time_of(const film *self, DWORD position)
{
	if (self->picture && position && position == self->length)
		--position;
	/* A little into the frame, so that no rounding shows the one before. */
	return position * self->frame + (position && self->picture ? self->frame / 8 : 0);
}

static void move_to(film *self, DWORD position, LONGLONG until)
{
	LONGLONG at = time_of(self, position);
	IMediaSeeking_SetPositions(self->seeking, &at, AM_SEEKING_AbsolutePositioning, &until, AM_SEEKING_AbsolutePositioning);
}

void film_cue(film *self)
{
	OAFilterState state;
	if (!self->media || self->mode == MCI_MODE_PLAY)
		return;
	if (!self->cued)
		move_to(self, self->position, self->length * self->frame);
	self->cued = TRUE;
	IMediaControl_Pause(self->media);
	IMediaControl_GetState(self->media, 2000, &state);
}

void film_seek(film *self, DWORD to)
{
	film_halt(self, MCI_NOTIFY_ABORTED);
	self->position = to;
	self->cued = FALSE;
	/* Sound has nothing to show for it. */
	if (self->picture)
		film_cue(self);
}

static MCIERROR run(film *self, DWORD from)
{
	LONG_PTR first, second;
	LONG event;
	const LONGLONG end = self->until * self->frame;
	IMediaControl_Pause(self->media);
	move_to(self, from, end);
	/* What an earlier run said is no news of this one. */
	while (IMediaEventEx_GetEvent(self->events, &event, &first, &second, 0) == S_OK)
		IMediaEventEx_FreeEventParams(self->events, event, first, second);
	self->cued = TRUE;
	return SUCCEEDED(IMediaControl_Run(self->media)) ? 0 : MCIERR_DRIVER_INTERNAL;
}

static void finish(film *self, UINT how)
{
	IMediaControl_Pause(self->media);
	self->position = self->until;
	self->mode = MCI_MODE_STOP;
	self->reverse = FALSE;
	film_fill_screen(self, FALSE);
	tell(self, how);
	SetEvent(self->idle);
}

MCIERROR film_start(film *self, DWORD from, DWORD to)
{
	self->from = from;
	self->until = to;
	self->position = from;
	if (self->picture && !self->whole)
		film_show(self);
	if (self->reverse ? from <= to : from >= to) {
		self->until = self->reverse ? to : from;
		finish(self, MCI_NOTIFY_SUCCESSFUL);
		return 0;
	}
	if (!self->reverse) {
		const MCIERROR failed = run(self, from);
		if (failed)
			return failed;
	}
	ResetEvent(self->idle);
	self->last_step = GetTickCount();
	self->signal_seen = from;
	self->mode = MCI_MODE_PLAY;
	return 0;
}

void film_pause(film *self, BOOL paused)
{
	if (paused)
		self->position = film_position(self);
	if (paused)
		IMediaControl_Pause(self->media);
	else if (!self->reverse)
		IMediaControl_Run(self->media);
	self->last_step = GetTickCount();
	self->mode = paused ? MCI_MODE_PAUSE : MCI_MODE_PLAY;
}

/* A speed of zero is as fast as the pictures come: nothing waits for a clock then. */
void film_set_speed(film *self, DWORD speed)
{
	IMediaFilter *whole;
	if ((!speed != !self->speed) && SUCCEEDED(IGraphBuilder_QueryInterface(self->graph, &IID_IMediaFilter, (void **)&whole))) {
		const DWORD at = film_position(self);
		IMediaControl_Stop(self->media);
		if (speed)
			IGraphBuilder_SetDefaultSyncSource(self->graph);
		else
			IMediaFilter_SetSyncSource(whole, NULL);
		IMediaFilter_Release(whole);
		if (self->mode == MCI_MODE_PLAY && !self->reverse)
			run(self, at);
		else
			self->cued = FALSE;
	}
	self->speed = speed;
	if (speed)
		IMediaSeeking_SetRate(self->seeking, speed / 1000.0);
}

/* The renderer counts in hundredths of a decibel, the commands in thousandths of the full volume. */
void film_set_volume(film *self)
{
	/* 2000 times the decimal logarithm of 2 to the power of each sixteenth. */
	static const short parts[17] = {0, 38, 75, 113, 151, 188, 226, 263, 301, 339, 376, 414, 452, 489, 527, 564, 602};
	LONG value = -10000;
	if (self->volume && !self->muted) {
		/* The volume as a fraction of 1024, doubled up to the full one. */
		DWORD scaled = self->volume >= 1000 ? 65536 : self->volume * 65536 / 1000;
		value = 0;
		for (; scaled < 32768; scaled *= 2)
			value -= 602;
		int step = 0;
		/* What is left lies between a half and one: which power it is, by multiplying up. */
		for (DWORD reached = 32768; step < 16 && reached < scaled; ++step)
			reached += reached * 443 / 10000;
		value += parts[step] - 602;
	}
	if (self->sound)
		IBasicAudio_put_Volume(self->sound, max(value, -10000));
}

/* ---- the windows ---- */

/* A window of the program has the film's own as a child with "mpegvideo", which draws itself again whenever it has to. */
static BOOL nested(const film *self) { return !IS_AVI && self->shown != self->own; }

void film_place(film *self)
{
	if (!self->picture)
		return;
	RECT from = {self->source.left, self->source.top, self->source.left + self->source.right, self->source.top + self->source.bottom};
	RECT to = {self->target.left, self->target.top, self->target.left + self->target.right, self->target.top + self->target.bottom};
	if (self->whole) {
		/* As large as it goes with its shape. */
		const int across = GetSystemMetrics(SM_CXSCREEN), down = GetSystemMetrics(SM_CYSCREEN);
		const int width = min(across, MulDiv(down, from.right - from.left, from.bottom - from.top)), height = min(down, MulDiv(across, from.bottom - from.top, from.right - from.left));
		SetRect(&to, (across - width) / 2, (down - height) / 2, (across + width) / 2, (down + height) / 2);
		IVMRWindowlessControl_SetVideoClippingWindow(self->picture, self->whole);
		IVMRWindowlessControl_SetVideoPosition(self->picture, &from, &to);
		return;
	}
	if (nested(self)) {
		SetWindowPos(self->own, HWND_TOP, to.left, to.top, self->target.right, self->target.bottom, SWP_NOACTIVATE);
		OffsetRect(&to, -to.left, -to.top);
	}
	IVMRWindowlessControl_SetVideoClippingWindow(self->picture, nested(self) ? self->own : self->shown);
	IVMRWindowlessControl_SetVideoPosition(self->picture, &from, &to);
	if (self->shown == self->own || nested(self))
		InvalidateRect(self->own, NULL, TRUE);
}

void film_draw(film *self, HDC to)
{
	const HWND window = self->whole ? self->whole : nested(self) ? self->own : self->shown;
	const HDC screen = to ? to : GetDC(window);
	if (self->picture && !self->dark && screen) {
		film_cue(self);
		IVMRWindowlessControl_RepaintVideo(self->picture, window, screen);
	}
	if (!to && screen)
		ReleaseDC(window, screen);
}

void film_fill_screen(film *self, BOOL fills)
{
	const HWND was = self->whole;
	if (fills == (was != NULL))
		return;
	self->whole = fills ? CreateWindowExW(WS_EX_TOPMOST, window_name, NULL, WS_POPUP, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, module_of(), NULL) : NULL;
	film_place(self);
	if (self->whole) {
		SetWindowLongPtrW(self->whole, GWLP_USERDATA, (LONG_PTR)self);
		ShowWindow(self->whole, SW_SHOW);
	}
	if (was)
		DestroyWindow(was);
}

void film_show(film *self)
{
	if (!IsWindowVisible(self->own) && (self->shown == self->own || nested(self)))
		ShowWindow(self->own, nested(self) ? SW_SHOWNA : SW_SHOW);
}

void film_set_window(film *self, HWND window)
{
	if (!window)
		window = self->own;
	if (window == self->shown)
		return;
	if (IS_AVI) {
		if (self->shown == self->own)
			ShowWindow(self->own, SW_HIDE);
	} else if (window == self->own) {
		ShowWindow(self->own, SW_HIDE);
		SetParent(self->own, NULL);
		SetWindowLongW(self->own, GWL_STYLE, WS_OVERLAPPEDWINDOW);
	} else {
		/* Disabled, so that the mouse is still the program's window's. */
		ShowWindow(self->own, SW_HIDE);
		SetWindowLongW(self->own, GWL_STYLE, WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS);
		SetParent(self->own, window);
		SetRect(&self->target, 0, 0, self->size.cx, self->size.cy);
	}
	self->shown = window;
	film_place(self);
	if (nested(self) && self->picture)
		film_show(self);
}

static LRESULT WINAPI window_procedure(HWND window, UINT message, WPARAM first, LPARAM second)
{
	film *const self = (film *)GetWindowLongPtrW(window, GWLP_USERDATA);
	switch (message) {
	case WM_PAINT: {
		PAINTSTRUCT paint;
		const HDC to = BeginPaint(window, &paint);
		if (self && (self->whole == window || self->shown == window || nested(self)))
			film_draw(self, to);
		EndPaint(window, &paint);
		return 0;
	}
	case WM_KEYDOWN:
	case WM_LBUTTONDOWN:
		/* The user leaves the whole screen with a click or the escape key. */
		if (self && self->whole == window && (message == WM_LBUTTONDOWN || first == VK_ESCAPE))
			film_halt(self, MCI_NOTIFY_ABORTED);
		return 0;
	case WM_SIZE:
		if (self && self->shown == window && first != SIZE_MINIMIZED) {
			SetRect(&self->target, 0, 0, LOWORD(second), HIWORD(second));
			film_place(self);
		}
		break;
	case WM_CLOSE:
		/* The film stays open: the program closes it. */
		if (self)
			film_halt(self, MCI_NOTIFY_ABORTED);
		ShowWindow(window, SW_HIDE);
		return 0;
	case WM_NCDESTROY:
		/* A child goes with the window of the program it is in. */
		if (self && self->own == window) {
			if (self->shown == window)
				self->shown = NULL;
			self->own = NULL;
		}
		break;
	}
	return DefWindowProcW(window, message, first, second);
}

static LRESULT WINAPI control_procedure(HWND window, UINT message, WPARAM first, LPARAM second)
{
	if (message == WM_FILM) {
		const request *const wanted = (const request *)second;
		return (LRESULT)film_command((film *)first, wanted->message, wanted->flags, wanted->params);
	}
	if (message == WM_CLOSE) {
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(window, message, first, second);
}

typedef struct {
	film *self;
	HWND parent;
	DWORD style;
	MCIERROR result;
} opening;

static MCIERROR make_windows(film *self, HWND parent, DWORD style)
{
	const HINSTANCE module = module_of();
	WNDCLASSW control = {.lpfnWndProc = control_procedure, .hInstance = module, .lpszClassName = control_name};
	WNDCLASSW window = {.lpfnWndProc = window_procedure, .hInstance = module, .lpszClassName = window_name, .hbrBackground = GetStockObject(BLACK_BRUSH),
		.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW), .style = CS_DBLCLKS};
	RECT place = {0, 0, self->size.cx, self->size.cy}, client;
	const WCHAR *title = L"ActiveMovie Window";
	RegisterClassW(&control);
	RegisterClassW(&window);
	if (!(self->control = CreateWindowExW(0, control_name, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL)))
		return MCIERR_CREATEWINDOW;
	if (IS_AVI) {
		title = self->path;
		for (const WCHAR *at = self->path; *at; ++at)
			if (*at == L'\\' || *at == L'/')
				title = at + 1;
		AdjustWindowRect(&place, style & ~WS_VISIBLE, FALSE);
		self->own = CreateWindowExW(0, window_name, title, style & ~WS_VISIBLE, 0, 0, place.right - place.left, place.bottom - place.top, parent, NULL, module, NULL);
	} else {
		/* Made as a window of its own first: a style that is given changes only what it looks like. */
		AdjustWindowRect(&place, WS_OVERLAPPEDWINDOW, FALSE);
		self->own = CreateWindowExW(0, window_name, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, place.right - place.left, place.bottom - place.top, NULL, NULL,
			module, NULL);
		if (self->own && style != WS_OVERLAPPEDWINDOW)
			SetWindowLongW(self->own, GWL_STYLE, (LONG)(style & ~WS_VISIBLE));
		if (self->own && parent) {
			if (style & WS_CHILD)
				SetParent(self->own, parent);
			else
				SetWindowLongPtrW(self->own, GWLP_HWNDPARENT, (LONG_PTR)parent);
			SetWindowPos(self->own, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		}
	}
	if (!self->own)
		return MCIERR_CREATEWINDOW;
	self->shown = self->own;
	SetRect(&self->source, 0, 0, self->size.cx, self->size.cy);
	SetRect(&self->target, 0, 0, self->size.cx, self->size.cy);
	if (IS_AVI && GetClientRect(self->own, &client))
		self->target = client;
	SetWindowLongPtrW(self->own, GWLP_USERDATA, (LONG_PTR)self);
	film_place(self);
	return 0;
}

/* ---- the thread ---- */

static void take_events(film *self)
{
	LONG_PTR first, second;
	LONG event;
	while (self->events && IMediaEventEx_GetEvent(self->events, &event, &first, &second, 0) == S_OK) {
		IMediaEventEx_FreeEventParams(self->events, event, first, second);
		if (self->mode != MCI_MODE_PLAY || self->reverse || (event != EC_COMPLETE && event != EC_ERRORABORT))
			continue;
		if (event == EC_COMPLETE && self->repeats)
			run(self, self->from);
		else
			finish(self, event == EC_COMPLETE ? MCI_NOTIFY_SUCCESSFUL : MCI_NOTIFY_FAILURE);
	}
}

/* Backwards the graph cannot play: each frame is sought when its time comes. */
static void step_back(film *self)
{
	const DWORD each = max((DWORD)(self->frame / 10 / (self->speed ? self->speed : 1000)), 1), now = GetTickCount(), steps = (now - self->last_step) / each;
	if (!steps)
		return;
	self->last_step += steps * each;
	self->position = self->position > self->until + steps ? self->position - steps : self->until;
	if (self->position == self->until) {
		if (self->repeats)
			self->position = self->from;
		else {
			move_to(self, self->position, self->length * self->frame);
			finish(self, MCI_NOTIFY_SUCCESSFUL);
			return;
		}
	}
	move_to(self, self->position, self->length * self->frame);
}

static void look(film *self)
{
	const DWORD now = film_position(self);
	if (self->signals && self->mode == MCI_MODE_PLAY && now != self->signal_seen) {
		const DWORD low = min(now, self->signal_seen), high = max(now, self->signal_seen);
		BOOL due = self->signal_at > low && self->signal_at <= high;
		if (self->signal_every)
			due = low < self->signal_at ? due : (high - self->signal_at) / self->signal_every != (low - self->signal_at) / self->signal_every;
		if (due)
			PostMessageW(self->signalled, MM_MCISIGNAL, self->id, (LPARAM)self->signal_user);
		self->signal_seen = now;
	}
	if (self->mode != MCI_MODE_PLAY)
		return;
	if (self->reverse)
		step_back(self);
	else if (self->until < self->length && now >= self->until) {
		if (self->repeats)
			run(self, self->from);
		else
			finish(self, MCI_NOTIFY_SUCCESSFUL);
	}
}

static DWORD WINAPI stage(void *parameter)
{
	opening *const how = parameter;
	film *const self = how->self;
	HANDLE news = NULL;
	MSG message;
	const HRESULT joined = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	how->result = *self->path ? load(self) : 0;
	if (!how->result)
		how->result = make_windows(self, how->parent, how->style);
	const BOOL good = !how->result;
	SetEvent(self->ready);
	if (good && self->events)
		IMediaEventEx_GetEventHandle(self->events, (OAEVENT *)&news);
	while (good) {
		const BOOL watched = self->mode == MCI_MODE_PLAY && (self->reverse || self->signals || self->until < self->length);
		const DWORD woken = MsgWaitForMultipleObjects(news != NULL, &news, FALSE, watched ? 5 : INFINITE, QS_ALLINPUT);
		if (news && woken == WAIT_OBJECT_0)
			take_events(self);
		if (watched)
			look(self);
		BOOL leave = FALSE;
		while (!leave && PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			leave = message.message == WM_QUIT;
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		if (leave)
			break;
	}
	unload(self);
	if (self->whole)
		DestroyWindow(self->whole);
	if (self->own)
		DestroyWindow(self->own);
	if (self->control)
		DestroyWindow(self->control);
	if (SUCCEEDED(joined))
		CoUninitialize();
	return 0;
}

/* Waits for the stage, whose windows may have to ask those of this thread. */
static void wait_answering(HANDLE for_what)
{
	while (MsgWaitForMultipleObjects(1, &for_what, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
		MSG message;
		PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
}

MCIERROR film_open(film *self, const WCHAR *path, HWND parent, DWORD style)
{
	opening how = {self, parent, style, MCIERR_OUT_OF_MEMORY};
	WCHAR *name;
	self->mode = MCI_MODE_STOP;
	self->speed = 1000;
	self->exact = TRUE;
	self->frame = 10000;
	if (path && (IS_AVI ? !GetFullPathNameW(path, MAX_PATH, self->path, &name) : lstrlenW(path) >= MAX_PATH))
		return MCIERR_FILENAME_REQUIRED;
	if (path && !IS_AVI)
		lstrcpynW(self->path, path, MAX_PATH);
	self->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
	self->idle = CreateEventW(NULL, TRUE, TRUE, NULL);
	if (self->ready && self->idle && (self->thread = CreateThread(NULL, 0, stage, &how, 0, NULL)))
		wait_answering(self->ready);
	if (how.result)
		film_close(self);
	return how.result;
}

void film_close(film *self)
{
	if (self->thread) {
		if (self->control)
			PostMessageW(self->control, WM_CLOSE, 0, 0);
		wait_answering(self->thread);
		CloseHandle(self->thread);
	}
	if (self->ready)
		CloseHandle(self->ready);
	if (self->idle)
		CloseHandle(self->idle);
	memset(self, 0, sizeof *self);
}

MCIERROR film_send(film *self, UINT message, DWORD_PTR flags, void *params)
{
	const request wanted = {message, flags, params};
	if (!self->control)
		return MCIERR_INVALID_DEVICE_ID;
	const MCIERROR result = (MCIERROR)SendMessageW(self->control, WM_FILM, (WPARAM)self, (LPARAM)&wanted);
	if (!result && flags & MCI_WAIT && (message == MCI_PLAY || message == MCI_STEP))
		wait_answering(self->idle);
	return result;
}
