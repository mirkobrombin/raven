/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the reliable protocol of DirectPlay 8 between two machines, [MC-DPL8R]. Whoever calls it holds the lock of the owner. */
#pragma once

#include <winsock2.h>
#include <windows.h>
#include <dplay8.h>

/* The flags of a message, with the values they have on the network. */
enum { LINE_RELIABLE = 0x02, LINE_IN_ORDER = 0x04, LINE_USER_1 = 0x40, LINE_USER_2 = 0x80, LINE_COALESCED = 0x100 };
enum { PRIORITY_HIGH, PRIORITY_NORMAL, PRIORITY_LOW, PRIORITIES };
enum { SIGNS_NOTHING, SIGNS_FAST, SIGNS_FULLY };
/* What of a message fits in one frame. */
enum { LARGEST_PIECE = 1372, WINDOW = 64 };

/* A message on its way out. The owner keeps it until it hears line_sent. */
typedef struct sending {
	struct sending *next;
	BYTE *bytes;
	DWORD size, flags, given, frames, retries, rtt, started, expires;
	BOOL may_expire, whole, spoiled;
	/* What the owner knows the message by. */
	void *context;
	DWORD kind;
} sending;

/* One packet on the network, or one that arrived too early. */
typedef struct frame {
	struct frame *next;
	sending *message;
	const BYTE *bytes;
	DWORD size, tries, due, first_sent;
	BYTE command, control, sequence;
	/* `lost` is one that is never sent again, and `kept` one the other side has although others before it are missing. */
	BOOL lost, kept, hurried;
} frame;

typedef struct {
	BYTE *bytes;
	DWORD size;
	BYTE command, control;
	BOOL here, given, dropped;
} early;

typedef struct {
	ULONGLONG now, before, modifier;
	BOOL modified;
} secrets;

/* A line waits while an earlier one to the same machine still ends. */
typedef enum { LINE_WAITS, LINE_CALLS, LINE_ANSWERS, LINE_OPEN, LINE_CUTS, LINE_ENDED } line_state;

typedef struct line {
	struct line *next;
	void *owner, *context;
	SOCKADDR_IN there;
	line_state state;
	BOOL outbound;
	DWORD session, version, tries, due, signs;
	BYTE message, answers;
	/* The way out. */
	sending *waiting[PRIORITIES], *current;
	frame *flight;
	DWORD in_flight, window, rtt;
	BYTE next_send;
	/* The way in. */
	early slots[WINDOW];
	BYTE next_receive;
	BYTE *whole;
	DWORD whole_size, whole_room, whole_flags;
	BOOL collects, broken, retried;
	BOOL owes_answer;
	DWORD answer_due, last_heard;
	/* `ends` was asked for, `end_sent` is on its way or arrived, and `end_heard` is that of the other side. */
	BOOL ends, end_sent, end_known, end_heard;
	secrets ours, theirs;
	DPN_CONNECTION_INFO info;
} line;

/* What a line may do, from the capabilities the program set. */
typedef struct {
	DWORD connect_timeout, connect_retries, keep_alive, largest, send_retries, longest_retry, cuts, longest_cut;
} line_limits;

/* ---- what the owner calls ---- */

line *make_call(void *owner, const SOCKADDR_IN *there, DWORD signs, void *context);
void begin_call(line *self);
void drop_line(line *self);
/* Ends it here, without a word to the other side. */
void finish_line(line *self, HRESULT status);
/* Takes over the message, whose bytes the owner frees after line_sent. */
void send_on_line(line *self, sending *message, DWORD priority);
/* Takes a message back that has not begun to leave; line_sent hears of it. */
BOOL take_back(line *self, sending *message, HRESULT why);
/* Lets everything arrive first, or does not. */
void end_line(line *self);
void cut_line(line *self);
/* Does what is due, and lowers `wait` to the time of the next thing. */
void tend_line(line *self, DWORD now, DWORD *wait);
/* A packet of this protocol; `found` is the line it belongs to, or NULL, and a new line comes back when somebody calls. */
line *hear_packet(void *owner, line *found, const SOCKADDR_IN *from, BYTE *bytes, DWORD size, BOOL listens, DWORD signs);
void count_waiting(const line *self, DWORD priorities, DWORD *messages, DWORD *bytes);

/* ---- what the owner does ---- */

const line_limits *limits_of(void *owner);
void line_out(void *owner, const SOCKADDR_IN *to, const BYTE *bytes, DWORD size);
void line_opened(line *self);
void line_heard(line *self, const BYTE *bytes, DWORD size, DWORD flags);
void line_sent(line *self, sending *message, HRESULT status);
/* The last word about a line, which the owner may drop only later. */
void line_ended(line *self, HRESULT status);

/* The first 64 bits of the SHA-1 digest of two pieces of memory. */
ULONGLONG digest(const void *first, DWORD first_size, const void *second, DWORD second_size);
ULONGLONG random_secret(void);

void *make_room(SIZE_T size);
void give_back(void *memory);
