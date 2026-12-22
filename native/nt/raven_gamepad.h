#pragma once

/*
 * The game controllers of the host as winmm.dll's joystick calls and DirectInput read them from the runtime with RavenGamepadRead in
 * ravenhost.dll. XInput reads the same controllers in the runtime itself.
 *
 * RavenGamepadRead(index, pad) fills pad with the controller in one of the RAVEN_GAMEPADS places and returns 1, or returns 0 when the
 * place is empty. A controller keeps its place until it is unplugged. RavenGamepadRumble(index, low, high) runs its two motors at a speed
 * of 0 to 65535 each until the next call, and returns 0 when it has none.
 */

#include <stdint.h>

#define RAVEN_GAMEPADS 16u

/* The controller has the buttons, sticks and triggers of an Xbox controller; it has motors. */
#define RAVEN_GAMEPAD_STANDARD 1u
#define RAVEN_GAMEPAD_RUMBLE 2u

/* The places in axes, as DirectInput names them. */
enum { RAVEN_AXIS_X, RAVEN_AXIS_Y, RAVEN_AXIS_Z, RAVEN_AXIS_RX, RAVEN_AXIS_RY, RAVEN_AXIS_RZ, RAVEN_AXIS_SLIDER0, RAVEN_AXIS_SLIDER1, RAVEN_AXES };

typedef struct RavenGamepad {
	/* Grows with every change of the controller. */
	uint32_t sequence;
	uint32_t flags;
	uint16_t vendor, product, version;
	/* One bit for each of the axes the controller has. */
	uint16_t axis_mask;
	/* From 0 to 65535, down and right the larger. */
	int32_t axes[RAVEN_AXES];
	uint32_t button_count;
	uint32_t buttons[4];
	/* The direction of each hat in hundredths of a degree clockwise from up, or -1 when it is centred. */
	uint32_t hat_count;
	int32_t hats[4];
	uint16_t name[64];
} RavenGamepad;

#ifdef __cplusplus
static_assert(sizeof(RavenGamepad) == 216, "the controller has one layout for every guest");
#endif

#ifdef _WIN32
__declspec(dllimport) DWORD WINAPI RavenGamepadRead(DWORD index, RavenGamepad *pad);
__declspec(dllimport) DWORD WINAPI RavenGamepadRumble(DWORD index, DWORD low, DWORD high);
#endif
