/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * mciavi32.dll and mciqtz32.dll, the drivers of the Media Control Interface that play films: "avivideo", and "mpegvideo" for every other
 * kind of file and for sound. Both play through the filter graphs of quartz.dll. Everything a film has belongs to a thread of its own, its
 * stage, which has the film's window too; a command is a message to that thread, so the program's windows keep answering meanwhile. With
 * CODEC_AVI the one, without the other: they differ in what they say of themselves and in how they use a window of the program.
 */
#pragma once

#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <mmddk.h>
#include <digitalv.h>
#include <dshow.h>

#ifdef FILM_AVI
#define IS_AVI TRUE
#else
#define IS_AVI FALSE
#endif

typedef struct {
	MCIDEVICEID id;
	HANDLE thread, ready;
	/* Set while nothing plays, for the commands that wait. */
	HANDLE idle;
	/* The window that takes the commands, the film's own, and the one it is shown in: its own or one of the program. */
	HWND control, own, shown;
	/* Over the whole screen while a play that asks for it lasts, NULL otherwise. */
	HWND whole;
	WCHAR path[MAX_PATH];
	IGraphBuilder *graph;
	IMediaControl *media;
	IMediaSeeking *seeking;
	IMediaEventEx *events;
	/* NULL for a film without sound, and for sound without a film. */
	IBasicAudio *sound;
	IVMRWindowlessControl *picture;
	SIZE size;
	int depth;
	/* The part of the picture that is shown, and where in the window: a corner and a size. */
	RECT source, target;
	/* A frame's time in units of 100 nanoseconds. Lengths and positions are in frames; without pictures in milliseconds, and this is one. */
	LONGLONG frame;
	DWORD length, position, from, until, mode, format, speed, volume;
	BOOL repeats, reverse, muted, dark, exact, cued;
	DWORD last_step;
	HWND notified;
	/* The position a program wants to be told of. */
	HWND signalled;
	DWORD signal_at, signal_every, signal_user, signal_seen;
	BOOL signals;
} film;

typedef struct {
	UINT message;
	DWORD_PTR flags;
	void *params;
} request;

/* Opens the file and its windows on a stage of its own; an MCI error. */
MCIERROR film_open(film *self, const WCHAR *path, HWND parent, DWORD style);
void film_close(film *self);
/* Runs a command on the stage. */
MCIERROR film_send(film *self, UINT message, DWORD_PTR flags, void *params);

/* A command, on the stage. */
MCIERROR film_command(film *self, UINT message, DWORD_PTR flags, void *params);

/* ---- what the commands do, on the stage ---- */

DWORD film_position(film *self);
/* Ends what plays where it is and tells whoever waits for it. */
void film_halt(film *self, UINT how);
MCIERROR film_start(film *self, DWORD from, DWORD to);
void film_pause(film *self, BOOL paused);
void film_seek(film *self, DWORD to);
/* Has the picture of the position ready, without sound. */
void film_cue(film *self);
void film_set_speed(film *self, DWORD speed);
void film_set_volume(film *self);
/* Shows the film in a window of the program, or in its own for NULL. */
void film_set_window(film *self, HWND window);
/* Has the renderer follow the source and the target. */
void film_place(film *self);
void film_draw(film *self, HDC to);
void film_show(film *self);
void film_fill_screen(film *self, BOOL fills);

/* What a play has for the whole screen; the public headers leave it out. */
#define PLAY_WHOLE_SCREEN 0x02000000
