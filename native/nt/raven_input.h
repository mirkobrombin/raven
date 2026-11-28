#pragma once

/*
 * The keyboard and the mouse as DirectInput (dinput8.dll) reads them from the runtime with RavenInputRead in ravenhost.dll: the state of
 * every key and button and the mouse's movement since the program started, and the last changes as numbered records, oldest first.
 *
 * RavenInputRead(after, records, capacity, state) first takes the input the host has for the program, as a window's message loop does,
 * then fills state and copies at most capacity records numbered above after; it returns how many it copied. Numbers start at 1 and grow
 * by one per record. The runtime keeps the last RAVEN_INPUT_KEPT records: a reader whose after is below oldest - 1 lost the ones between.
 *
 * Keys are DirectInput's key codes: the set 1 scan code, with 0x80 added for the extended keys. Buttons are 0 left, 1 right, 2 middle,
 * 3 and 4 the side buttons. The mouse's movement is the device's own when the host reports it, the pointer's otherwise; z is the wheel,
 * in WHEEL_DELTA units of 120.
 */

#include <stdint.h>

#define RAVEN_INPUT_KEPT 1024u

#define RAVEN_INPUT_KEY 0u
#define RAVEN_INPUT_AXIS 1u
#define RAVEN_INPUT_BUTTON 2u

typedef struct RavenInputRecord {
	uint32_t sequence;
	/* The message time of the change (GetTickCount's clock). */
	uint32_t time;
	uint32_t kind;
	/* The key code, the axis (0 x, 1 y, 2 z) or the button. */
	uint32_t code;
	/* 0x80 for a key or button going down and 0 for one going up; the movement along an axis. */
	int32_t value;
	uint32_t reserved;
} RavenInputRecord;

typedef struct RavenInputState {
	/* The number of the last record, and of the oldest one kept. */
	uint32_t sequence;
	uint32_t oldest;
	/* One bit per button, button 0 the lowest. */
	uint32_t buttons;
	uint32_t reserved;
	/* The movement along each axis since the program started. */
	int64_t x, y, z;
	/* 0x80 for each key down, by key code. */
	uint8_t keys[256];
} RavenInputState;

#ifdef __cplusplus
static_assert(sizeof(RavenInputRecord) == 24 && sizeof(RavenInputState) == 296 && alignof(RavenInputState) == 8,
	"the input records have one layout for every guest");
#endif

#ifdef _WIN32
__declspec(dllimport) DWORD WINAPI RavenInputRead(DWORD after, RavenInputRecord *records, DWORD capacity, RavenInputState *state);
#endif
