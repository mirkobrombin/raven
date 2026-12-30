#pragma once

/*
 * The graphics tablets of the host as wintab32.dll reads them from the runtime, in ravenhost.dll.
 *
 * RavenTabletName(index, name) writes the name of a tablet, counted from 0 without gaps, in RAVEN_TABLET_NAME characters and returns 1, or
 * returns 0 when there are not that many.
 *
 * RavenTabletWatch(context, window, base, flags) says how a context, named by a number other than 0, hears of the pens: the context on top
 * of those that are on gets all of what they do, as samples, and the window gets the messages that tell of it, which start at base. With no
 * flags the context is gone.
 *
 * RavenTabletRead(context, after, samples, room) copies the samples of a context whose serial numbers follow after, the oldest first, and
 * returns how many. The runtime keeps the last RAVEN_TABLET_SAMPLES of them.
 */

#include <stdint.h>

#define RAVEN_TABLET_NAME 64u
#define RAVEN_TABLET_SAMPLES 4096u
/* The steps of a tablet along each pixel of the screen, and those of its pressure. */
#define RAVEN_TABLET_STEPS 32
#define RAVEN_TABLET_PRESSURE 8191u

/* The context is there; it is on; it goes on top of the others, or below them; its window hears of each sample, and of a change of pen;
 * the pen moving is worth a sample, and not only its buttons. */
#define RAVEN_TABLET_CONTEXT 1u
#define RAVEN_TABLET_ON 2u
#define RAVEN_TABLET_TOP 4u
#define RAVEN_TABLET_BOTTOM 8u
#define RAVEN_TABLET_MESSAGES 0x10u
#define RAVEN_TABLET_CURSOR_MESSAGES 0x20u
#define RAVEN_TABLET_MOVES 0x40u

typedef struct RavenTabletSample {
	uint32_t serial, time;
	/* The tablet, and the end of its pen as Wintab counts cursors: 1 the tip, 2 the eraser. */
	uint32_t tablet, cursor;
	/* The pen has left. */
	uint32_t away;
	/* Bit 0 the tip, bits 1 and 2 the buttons on the side. */
	uint32_t buttons;
	/* From the lower left corner of all the screens. */
	int32_t x, y;
	uint32_t pressure;
	/* Tenths of a degree: clockwise from the top edge of the tablet, up from its surface, and around the pen's own axis. */
	int32_t azimuth, altitude, twist;
} RavenTabletSample;

#ifdef __cplusplus
static_assert(sizeof(RavenTabletSample) == 48, "a sample has one layout for every guest");
#endif

#ifdef _WIN32
__declspec(dllimport) DWORD WINAPI RavenTabletName(DWORD index, WCHAR *name);
__declspec(dllimport) DWORD WINAPI RavenTabletWatch(DWORD context, HWND window, DWORD base, DWORD flags);
__declspec(dllimport) DWORD WINAPI RavenTabletRead(DWORD context, DWORD after, RavenTabletSample *samples, DWORD room);
#endif
