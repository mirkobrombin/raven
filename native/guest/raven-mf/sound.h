/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the sound that an audio renderer plays on an endpoint, and the time that it has reached. */
#pragma once

#include "mf.h"
#include <audioclient.h>
#include <audiopolicy.h>

typedef struct sound sound;

/* Opens the endpoint that the attributes name. The stream events of the renderer go to `events`, which must outlive the sound. */
HRESULT open_sound(IMFAttributes *wanted, IMFMediaEventQueue *events, sound **out);
/* Stops the sound for good; what is called afterwards fails or does nothing. */
void end_sound(sound *self);
void free_sound(sound *self);

/* The types that the endpoint plays best, by index. */
HRESULT sound_type(sound *self, DWORD index, IMFMediaType **out);
HRESULT sound_plays(sound *self, IMFMediaType *type);
HRESULT set_sound_type(sound *self, IMFMediaType *type);

HRESULT add_sound(sound *self, IMFSample *sample);
HRESULT mark_sound(sound *self, BOOL ends, const PROPVARIANT *context);
HRESULT flush_sound(sound *self);
HRESULT preroll_sound(sound *self);

/* The clock whose time the sound follows after a gap; NULL for none. */
void set_sound_clock(sound *self, IMFPresentationClock *clock);
HRESULT start_sound(sound *self, LONGLONG offset);
HRESULT stop_sound(sound *self);
HRESULT pause_sound(sound *self);
HRESULT restart_sound(sound *self);
MFCLOCK_STATE sound_state(sound *self);
/* The time of what is heard now. */
LONGLONG sound_time(sound *self);

ISimpleAudioVolume *sound_volume(sound *self);
/* The volume of each channel, once the type is set; the caller releases it. */
HRESULT sound_levels(sound *self, IAudioStreamVolume **out);
