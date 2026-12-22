/* SPDX-License-Identifier: MIT
 *
 * The software synthesizer behind the MIDI output: General MIDI's instruments and drums as pairs of sines, one bending the other, and
 * noise. It keeps no clock: whoever renders decides at which frame each message lands. Not safe for two threads at once.
 */
#pragma once

#include <windows.h>

typedef struct synth synth;

/* Builds the tables every synthesizer shares; called once, before any other. */
void synth_init(void);
/* The size of a synthesizer, whose zeroed memory synth_start makes ready to play. */
SIZE_T synth_size(void);
void synth_start(synth *synth, UINT rate);
/* A message of up to three bytes, the status in the lowest. */
void synth_message(synth *synth, DWORD message);
/* A system exclusive message, from its F0. The resets of General MIDI, GS and XG and the master volume are known. */
void synth_exclusive(synth *synth, const BYTE *data, DWORD size);
/* Ends every note, at once or as a key is let go. */
void synth_silence(synth *synth, BOOL at_once);
/* Adds nothing to what out holds: writes frames pairs of samples, scaled by the volume of each side from 0 to 1. */
void synth_render(synth *synth, short *out, UINT frames, float left, float right);
/* Whether anything still sounds. */
BOOL synth_sounding(const synth *synth);
