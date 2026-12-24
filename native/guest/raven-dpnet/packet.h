/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the packets of the reliable protocol, and what the two halves of a line share. */
#pragma once

#include "line.h"

/* The first byte of a packet, with the values of [MC-DPL8R] 2.2. */
enum { COMMAND_DATA = 0x01, COMMAND_POLL = 0x08, COMMAND_NEW = 0x10, COMMAND_END = 0x20, COMMAND_FRAME = 0x80 };
enum { CODE_CONNECT = 1, CODE_CONNECTED = 2, CODE_CONNECTED_SIGNED = 3, CODE_HARD_DISCONNECT = 4, CODE_SACK = 6 };
enum {
	CONTROL_RETRY = 0x01, CONTROL_KEEP_ALIVE = 0x02, CONTROL_COALESCED = 0x04, CONTROL_LAST = 0x08, CONTROL_KEPT_LOW = 0x10, CONTROL_KEPT_HIGH = 0x20,
	CONTROL_LOST_LOW = 0x40, CONTROL_LOST_HIGH = 0x80
};
enum { SACK_ANSWERS = 0x01, SACK_KEPT_LOW = 0x02, SACK_KEPT_HIGH = 0x04, SACK_LOST_LOW = 0x08, SACK_LOST_HIGH = 0x10 };
/* The version that knows keep-alives with the session, coalesced payloads and signatures. */
enum { OUR_VERSION = 0x00010006, KEEP_ALIVE_VERSION = 0x00010005 };

#pragma pack(push, 1)
typedef struct {
	BYTE command, code, message, answers;
	DWORD version, session, time;
} greeting;

typedef struct {
	greeting head;
	ULONGLONG cookie, sender, receiver;
	DWORD options, echo;
} signed_greeting;

typedef struct {
	greeting head;
	ULONGLONG signature;
} cut_packet;
#pragma pack(pop)

/* ---- frames.c ---- */

/* Sends what the window lets out. */
void push_frames(line *self);
void send_keep_alive(line *self);
void send_acknowledgment(line *self);
/* FALSE when the other side does not answer any more. */
BOOL tend_frames(line *self, DWORD now, DWORD *wait);
/* What the other side has: everything before `next`, and what the bits of `kept` say about those behind it. */
void take_acknowledgment(line *self, BYTE next, ULONGLONG kept);

/* ---- hearing.c ---- */

void hear_data(line *self, BYTE *bytes, DWORD size);
void hear_acknowledgment(line *self, BYTE *bytes, DWORD size);
/* Bit n is the packet n + 1 behind the next one that is missing. */
ULONGLONG kept_packets(const line *self);

/* ---- signing.c ---- */

/* The signature of a packet, whose own place in it counts as zero. */
ULONGLONG sign(line *self, BOOL retry, BYTE sequence, BYTE *bytes, DWORD size, DWORD place);
BOOL is_signed_well(line *self, BYTE sequence, const BYTE *bytes, DWORD size, DWORD place);
/* The secrets change whenever the numbers begin again, by the first reliable payload of each round. */
void remember_payload(secrets *self, BYTE sequence, const BYTE *bytes, DWORD size);
void change_secret(secrets *self);

/* ---- line.c ---- */

void finish_line(line *self, HRESULT status);
