/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* MicroType Express, as its public specification describes it: outlines, control values and device metrics are written in fewer bytes, what
 * the instructions push and the instructions themselves go into blocks of their own, and each of the three blocks is compressed with
 * copies of what came before and codes that adapt to what is met. */
#include "microtype.h"

/* ---- buffers ---- */

BYTE *buffer_room(byte_buffer *self, DWORD size)
{
	if (self->failed || size > 0x7fffffff - self->size) {
		self->failed = TRUE;
		return NULL;
	}
	if (self->size + size > self->room) {
		const DWORD room = max(self->size + size, self->room > 0x3fffffff ? 0x7fffffff : self->room * 2 + 256);
		BYTE *const grown = self->bytes ? HeapReAlloc(GetProcessHeap(), 0, self->bytes, room) : HeapAlloc(GetProcessHeap(), 0, room);
		if (!grown) {
			self->failed = TRUE;
			return NULL;
		}
		self->bytes = grown;
		self->room = room;
	}
	BYTE *const at = self->bytes + self->size;
	memset(at, 0, size);
	self->size += size;
	return at;
}

void buffer_add(byte_buffer *self, const void *bytes, DWORD size)
{
	BYTE *const at = buffer_room(self, size);
	if (at)
		memcpy(at, bytes, size);
}

void buffer_byte(byte_buffer *self, DWORD value)
{
	const BYTE byte = (BYTE)value;
	buffer_add(self, &byte, 1);
}

void buffer_word(byte_buffer *self, DWORD value)
{
	BYTE bytes[2];
	put16(bytes, value);
	buffer_add(self, bytes, sizeof bytes);
}

void buffer_free(byte_buffer *self)
{
	if (self->bytes)
		HeapFree(GetProcessHeap(), 0, self->bytes);
	memset(self, 0, sizeof *self);
}

/* ---- fonts ---- */

DWORD read_tables(const BYTE *bytes, DWORD size, font_table *tables)
{
	const DWORD count = size >= FONT_HEADER ? get16(bytes + 4) : 0;
	if (!count || count > MOST_FONT_TABLES || FONT_HEADER + count * FONT_ENTRY > size)
		return 0;
	for (DWORD at = 0; at < count; ++at) {
		const BYTE *const entry = bytes + FONT_HEADER + at * FONT_ENTRY;
		const DWORD offset = get32(entry + 8), length = get32(entry + 12);
		if (offset > size || length > size - offset)
			return 0;
		tables[at].tag = get32(entry);
		tables[at].bytes = bytes + offset;
		tables[at].size = length;
	}
	return count;
}

font_table *table_of(font_table *tables, DWORD count, DWORD tag)
{
	static font_table none;
	for (DWORD at = 0; at < count; ++at)
		if (tables[at].tag == tag)
			return &tables[at];
	memset(&none, 0, sizeof none);
	return &none;
}

static DWORD sum_of(const BYTE *bytes, DWORD size)
{
	DWORD total = 0;
	for (DWORD at = 0; at < size; at += 4)
		total += get32(bytes + at);
	return total;
}

static void write_directory(byte_buffer *out, DWORD version, DWORD count)
{
	BYTE *const at = buffer_room(out, FONT_HEADER + count * FONT_ENTRY);
	DWORD power = 1, bits = 0;
	if (!at)
		return;
	while (power * 2 <= count) {
		power *= 2;
		++bits;
	}
	put32(at, version);
	put16(at + 4, count);
	put16(at + 6, power * FONT_ENTRY);
	put16(at + 8, bits);
	put16(at + 10, (count - power) * FONT_ENTRY);
}

static void pad(byte_buffer *out) { buffer_room(out, -out->size & 3); }

BOOL write_tables(DWORD version, const font_table *tables, DWORD count, byte_buffer *out)
{
	DWORD head = 0;
	write_directory(out, version, count);
	for (DWORD at = 0; at < count && !out->failed; ++at) {
		const DWORD place = out->size;
		buffer_add(out, tables[at].bytes, tables[at].size);
		pad(out);
		if (out->failed)
			break;
		if (tables[at].tag == FONT_TAG('h', 'e', 'a', 'd') && tables[at].size >= 12)
			put32(out->bytes + (head = place + 8), 0);
		BYTE *const entry = out->bytes + FONT_HEADER + at * FONT_ENTRY;
		put32(entry, tables[at].tag);
		put32(entry + 4, sum_of(out->bytes + place, out->size - place));
		put32(entry + 8, place);
		put32(entry + 12, tables[at].size);
	}
	if (!out->failed && head)
		put32(out->bytes + head, 0xb1b0afba - sum_of(out->bytes, out->size));
	return !out->failed;
}

/* ---- bits ---- */

/* From the highest bit of each byte to the lowest. Past the end there are zeros, and more of them than a code can take is an error. */
typedef struct {
	const BYTE *bytes;
	DWORD size, at;
	BYTE left;
	BOOL overrun;
} bit_reader;

typedef struct {
	byte_buffer *out;
	BYTE held, count;
} bit_writer;

static DWORD read_bit(bit_reader *self)
{
	if (!self->left) {
		self->left = 8;
		++self->at;
	}
	--self->left;
	if (self->at > self->size) {
		self->overrun = TRUE;
		return 0;
	}
	return (self->bytes[self->at - 1] >> self->left) & 1;
}

static void write_bit(bit_writer *self, DWORD bit)
{
	self->held = (BYTE)((self->held << 1) | bit);
	if (++self->count == 8) {
		buffer_byte(self->out, self->held);
		self->count = self->held = 0;
	}
}

static DWORD read_bits(bit_reader *self, DWORD count)
{
	DWORD value = 0;
	while (count--)
		value = value << 1 | read_bit(self);
	return value;
}

static void write_bits(bit_writer *self, DWORD value, DWORD count)
{
	while (count--)
		write_bit(self, (value >> count) & 1);
}

/* ---- codes that adapt ---- */

enum { PLAIN_CODES = 256, CHUNKS = 8, LONGEST_DISTANCE = 8, REPEATS = 3, MOST_CODES = PLAIN_CODES + CHUNKS * LONGEST_DISTANCE + REPEATS, DISTANT = 512 };

/* A tree of weights where each node weighs no less than the ones after it, and its root is node 1. */
typedef struct {
	short up[2 * MOST_CODES], left[2 * MOST_CODES], right[2 * MOST_CODES], code[2 * MOST_CODES], leaf[MOST_CODES];
	DWORD weight[2 * MOST_CODES];
} code_tree;

static void set_node(code_tree *self, short node, short left, short right, short code)
{
	self->left[node] = left;
	self->right[node] = right;
	self->code[node] = code;
	if (code >= 0) {
		self->leaf[code] = node;
	} else {
		self->up[left] = node;
		self->up[right] = node;
	}
}

static void swap_nodes(code_tree *self, short one, short other)
{
	const short left = self->left[one], right = self->right[one], code = self->code[one];
	set_node(self, one, self->left[other], self->right[other], self->code[other]);
	set_node(self, other, left, right, code);
}

/* A node that gets heavier first changes places with the first of those that weigh as much. */
static void count_code(code_tree *self, DWORD code)
{
	short node = self->leaf[code];
	while (node != 1) {
		short first = node;
		while (first > 2 && self->weight[first - 1] == self->weight[node])
			--first;
		if (first != node) {
			swap_nodes(self, node, first);
			node = first;
		}
		++self->weight[node];
		node = self->up[node];
	}
	++self->weight[1];
}

static void begin_tree(code_tree *self, DWORD codes)
{
	memset(self, 0, sizeof *self);
	for (DWORD at = 0; at < codes; ++at) {
		self->weight[codes + at] = 1;
		set_node(self, (short)(codes + at), -1, -1, (short)at);
	}
	for (DWORD node = codes - 1; node; --node) {
		set_node(self, (short)node, (short)(node * 2), (short)(node * 2 + 1), -1);
		self->weight[node] = self->weight[node * 2] + self->weight[node * 2 + 1];
	}
	if (codes > PLAIN_CODES) {
		/* What is likely before anything was met: the nearest copies, and the same byte again. */
		count_code(self, PLAIN_CODES);
		count_code(self, PLAIN_CODES + 1);
		for (int time = 0; time < 12; ++time)
			count_code(self, codes - 3);
		for (int time = 0; time < 6; ++time)
			count_code(self, codes - 2);
	} else {
		for (int time = 0; time < 2; ++time)
			for (DWORD code = 0; code < codes; ++code)
				count_code(self, code);
	}
}

static DWORD read_code(code_tree *self, bit_reader *bits)
{
	short node = 1;
	while (self->code[node] < 0)
		node = read_bit(bits) ? self->right[node] : self->left[node];
	const DWORD code = self->code[node];
	count_code(self, code);
	return code;
}

static void write_code(code_tree *self, bit_writer *bits, DWORD code)
{
	BYTE path[2 * MOST_CODES];
	DWORD length = 0;
	for (short node = self->leaf[code]; node != 1; node = self->up[node])
		path[length++] = self->right[self->up[node]] == node;
	while (length--)
		write_bit(bits, path[length]);
	count_code(self, code);
}

/* ---- blocks ---- */

/* What copies can be made of before there is anything: every pair of a small number and a byte below 96, and every byte four times. */
enum { PRELOADED = 32 * 96 * 2 + 256 * 4, SHORTEST_COPY = 2, HASHES = 4096, MOST_TRIES = 64 };

typedef struct {
	code_tree distances, lengths, codes;
	/* How many octal digits a distance may have. */
	DWORD digits;
} block_codes;

static void begin_codes(block_codes *self, DWORD size)
{
	self->digits = 1;
	for (DWORD reach = 8; reach < size; reach *= 8)
		++self->digits;
	begin_tree(&self->distances, 8);
	begin_tree(&self->lengths, 8);
	begin_tree(&self->codes, PLAIN_CODES + self->digits * CHUNKS + REPEATS);
}

static void preload(byte_buffer *window)
{
	for (int first = 0; first < 32; ++first)
		for (int second = 0; second < 96; ++second) {
			buffer_byte(window, first);
			buffer_byte(window, second);
		}
	for (int value = 0; value < 256; ++value)
		for (int time = 0; time < 4; ++time)
			buffer_byte(window, value);
}

/* Runs of a byte are written as a byte met seldom, how many, and which; that byte itself as one with no run. */
static BOOL expand_runs(const BYTE *bytes, DWORD size, byte_buffer *out)
{
	for (DWORD at = 1; at < size;) {
		if (bytes[at] != bytes[0]) {
			buffer_byte(out, bytes[at++]);
		} else if (at + 1 < size && !bytes[at + 1]) {
			buffer_byte(out, bytes[0]);
			at += 2;
		} else if (at + 2 < size) {
			BYTE *const run = buffer_room(out, bytes[at + 1]);
			if (run)
				memset(run, bytes[at + 2], bytes[at + 1]);
			at += 3;
		} else {
			return FALSE;
		}
	}
	return !out->failed;
}

static BOOL read_block(const BYTE *bytes, DWORD size, byte_buffer *out)
{
	bit_reader bits = {bytes, size, 0, 0, FALSE};
	byte_buffer window = {0};
	block_codes *const codes = HeapAlloc(GetProcessHeap(), 0, sizeof *codes);
	const BOOL runs = read_bit(&bits);
	const DWORD length = read_bits(&bits, 24);
	if (!codes)
		return FALSE;
	begin_codes(codes, length);
	preload(&window);
	const DWORD repeats = PLAIN_CODES + codes->digits * CHUNKS;
	while (window.size < PRELOADED + length && !window.failed && !bits.overrun) {
		const DWORD code = read_code(&codes->codes, &bits);
		if (code < PLAIN_CODES) {
			buffer_byte(&window, code);
			continue;
		}
		if (code >= repeats) {
			buffer_byte(&window, window.bytes[window.size - 2 * (code - repeats + 1)]);
			continue;
		}
		DWORD chunk = (code - PLAIN_CODES) % CHUNKS, count = chunk & 3, distance = 0;
		while (chunk & 4 && !bits.overrun) {
			chunk = read_code(&codes->lengths, &bits);
			count = count << 2 | (chunk & 3);
		}
		for (DWORD digit = 0; digit <= (code - PLAIN_CODES) / CHUNKS; ++digit)
			distance = distance << 3 | read_code(&codes->distances, &bits);
		++distance;
		count += SHORTEST_COPY + (distance >= DISTANT);
		if (count > PRELOADED + length - window.size || distance + count - 1 > window.size) {
			bits.overrun = TRUE;
			break;
		}
		const DWORD from = window.size - distance - count + 1;
		BYTE *const to = buffer_room(&window, count);
		if (to)
			memcpy(to, window.bytes + from, count);
	}
	BOOL read = !window.failed && !bits.overrun;
	if (read && runs && length)
		read = expand_runs(window.bytes + PRELOADED, length, out);
	else if (read)
		buffer_add(out, window.bytes + PRELOADED, length);
	buffer_free(&window);
	HeapFree(GetProcessHeap(), 0, codes);
	return read && !out->failed;
}

static BOOL collapse_runs(const byte_buffer *plain, byte_buffer *out)
{
	DWORD met[256] = {0}, seldom = 0;
	for (DWORD at = 0; at < plain->size; ++at)
		++met[plain->bytes[at]];
	for (DWORD value = 1; value < 256; ++value)
		if (met[value] < met[seldom])
			seldom = value;
	buffer_byte(out, seldom);
	for (DWORD at = 0, count; at < plain->size; at += count) {
		const BYTE value = plain->bytes[at];
		for (count = 1; count < 255 && at + count < plain->size && plain->bytes[at + count] == value; ++count)
			;
		if (count > 3) {
			buffer_byte(out, seldom);
			buffer_byte(out, count);
			buffer_byte(out, value);
		} else {
			count = 1;
			buffer_byte(out, value);
			if (value == seldom)
				buffer_byte(out, 0);
		}
	}
	return !out->failed && out->size < plain->size;
}

typedef struct {
	/* The last place of each three bytes, and the one before each place, plus one. */
	DWORD last[HASHES], *before;
} earlier_places;

static DWORD hash_of(const BYTE *at) { return ((at[0] << 8) ^ (at[1] << 4) ^ at[2]) % HASHES; }

/* The longest copy that can be made for the bytes at a place. A copy ends before the place it is for. */
static DWORD find_copy(const earlier_places *places, const byte_buffer *window, DWORD at, DWORD reach, DWORD *distance)
{
	DWORD best = 0;
	if (window->size - at < 3)
		return 0;
	DWORD from = places->last[hash_of(window->bytes + at)];
	for (int tries = 0; from && tries < MOST_TRIES; ++tries, from = places->before[from - 1]) {
		const DWORD start = from - 1, most = min(window->size - at, at - start);
		DWORD length = 0;
		while (length < most && window->bytes[start + length] == window->bytes[at + length])
			++length;
		if (length <= best || length < 3)
			continue;
		const DWORD distance_back = at - start - length + 1;
		if (distance_back > reach || (length == 3 && distance_back >= DISTANT * 8))
			continue;
		best = length;
		*distance = distance_back;
	}
	return best;
}

static void remember_place(earlier_places *places, const byte_buffer *window, DWORD at)
{
	if (window->size - at < 3)
		return;
	DWORD *const last = &places->last[hash_of(window->bytes + at)];
	places->before[at] = *last;
	*last = at + 1;
}

static void write_copy(block_codes *codes, bit_writer *bits, DWORD length, DWORD distance)
{
	const DWORD count = length - SHORTEST_COPY - (distance >= DISTANT);
	DWORD digits = 1, chunks = 1;
	while ((distance - 1) >> 3 * digits)
		++digits;
	while (count >> 2 * chunks)
		++chunks;
	write_code(&codes->codes, bits, PLAIN_CODES + (digits - 1) * CHUNKS + (count >> 2 * (chunks - 1)) + (chunks > 1 ? 4 : 0));
	for (DWORD at = chunks - 1; at--;)
		write_code(&codes->lengths, bits, ((count >> 2 * at) & 3) + (at ? 4 : 0));
	for (DWORD at = digits; at--;)
		write_code(&codes->distances, bits, ((distance - 1) >> 3 * at) & 7);
}

static BOOL write_block(const byte_buffer *plain, byte_buffer *out)
{
	byte_buffer shorter = {0}, window = {0};
	const BOOL runs = collapse_runs(plain, &shorter);
	const byte_buffer *const from = runs ? &shorter : plain;
	block_codes *const codes = HeapAlloc(GetProcessHeap(), 0, sizeof *codes);
	earlier_places *const places = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *places);
	bit_writer bits = {out, 0, 0};
	preload(&window);
	buffer_add(&window, from->bytes, from->size);
	if (places)
		places->before = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, window.size * sizeof(DWORD));
	const BOOL ready = codes && places && places->before && !window.failed && from->size < 1 << 24;
	if (ready) {
		begin_codes(codes, from->size);
		const DWORD repeats = PLAIN_CODES + codes->digits * CHUNKS, reach = 1u << 3 * codes->digits;
		write_bit(&bits, runs);
		write_bits(&bits, from->size, 24);
		for (DWORD at = 0; at < PRELOADED; ++at)
			remember_place(places, &window, at);
		for (DWORD at = PRELOADED, length; at < window.size; at += length) {
			DWORD distance = 0, again = 0;
			if ((length = find_copy(places, &window, at, reach, &distance))) {
				write_copy(codes, &bits, length, distance);
			} else {
				length = 1;
				while (again < REPEATS && window.bytes[at - 2 * (again + 1)] != window.bytes[at])
					++again;
				write_code(&codes->codes, &bits, again < REPEATS ? repeats + again : window.bytes[at]);
			}
			for (DWORD each = 0; each < length; ++each)
				remember_place(places, &window, at + each);
		}
		while (bits.count)
			write_bit(&bits, 0);
	}
	if (places && places->before)
		HeapFree(GetProcessHeap(), 0, places->before);
	if (places)
		HeapFree(GetProcessHeap(), 0, places);
	if (codes)
		HeapFree(GetProcessHeap(), 0, codes);
	buffer_free(&window);
	buffer_free(&shorter);
	return ready && !out->failed;
}

/* ---- numbers of one to three bytes ---- */

typedef struct {
	const BYTE *bytes;
	DWORD size, at;
	BOOL overrun;
} byte_reader;

static const BYTE *take(byte_reader *self, DWORD size)
{
	static const BYTE none[16];
	const BYTE *const at = self->bytes + self->at;
	if (size > self->size - self->at) {
		self->overrun = TRUE;
		self->at = self->size;
		return size <= sizeof none ? none : NULL;
	}
	self->at += size;
	return at;
}

static DWORD take_byte(byte_reader *self) { return *take(self, 1); }
static int take_word(byte_reader *self) { return (short)get16(take(self, 2)); }

static DWORD take_count(byte_reader *self)
{
	const DWORD code = take_byte(self);
	return code == 253 ? get16(take(self, 2)) : code == 254 ? 506 + take_byte(self) : code == 255 ? 253 + take_byte(self) : code;
}

static void write_count(byte_buffer *out, DWORD value)
{
	if (value < 253) {
		buffer_byte(out, value);
	} else if (value < 506) {
		buffer_byte(out, 255);
		buffer_byte(out, value - 253);
	} else if (value < 762) {
		buffer_byte(out, 254);
		buffer_byte(out, value - 506);
	} else {
		buffer_byte(out, 253);
		buffer_word(out, value);
	}
}

/* ---- what instructions push ---- */

enum { NPUSHB = 0x40, NPUSHW = 0x41, PUSHB = 0xb0, PUSHW = 0xb8, FEW_PUSHED = 8, MOST_PUSHED = 255 };
enum { NEGATIVE = 250, SAME_AROUND_ONE = 251, SAME_AROUND_TWO = 252, WHOLE_WORD = 253, PLUS_500 = 254, PLUS_250 = 255 };

typedef struct {
	short *values;
	DWORD count, room;
	BOOL failed;
} pushed_values;

static void add_pushed(pushed_values *self, int value)
{
	if (self->count == self->room) {
		const DWORD room = self->room * 2 + 64;
		short *const grown = self->values ? HeapReAlloc(GetProcessHeap(), 0, self->values, room * sizeof *grown) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *grown);
		if (!grown) {
			self->failed = TRUE;
			return;
		}
		self->values = grown;
		self->room = room;
	}
	self->values[self->count++] = (short)value;
}

static int take_pushed(byte_reader *self, DWORD code)
{
	int sign = 1;
	if (code == NEGATIVE) {
		sign = -1;
		code = take_byte(self);
	}
	return sign * (code == WHOLE_WORD ? take_word(self) : code == PLUS_500 ? 500 + (int)take_byte(self) : code == PLUS_250 ? 250 + (int)take_byte(self) : (int)code);
}

/* Two codes stand for the value two before, once more around the next value or the next two. */
static BOOL read_pushed(byte_reader *from, DWORD count, pushed_values *out)
{
	out->count = 0;
	while (out->count < count && !from->overrun && !out->failed) {
		const DWORD code = take_byte(from);
		if (code != SAME_AROUND_ONE && code != SAME_AROUND_TWO) {
			add_pushed(out, take_pushed(from, code));
			continue;
		}
		if (out->count < 2)
			return FALSE;
		const int same = out->values[out->count - 2];
		add_pushed(out, same);
		for (DWORD between = SAME_AROUND_ONE; between <= code; ++between) {
			add_pushed(out, take_pushed(from, take_byte(from)));
			add_pushed(out, same);
		}
	}
	return !from->overrun && !out->failed && out->count == count;
}

static void write_pushed(byte_buffer *out, int value)
{
	const int size = value < 0 ? -value : value;
	if (value < 0 && size < 250) {
		buffer_byte(out, NEGATIVE);
		buffer_byte(out, size);
	} else if (value < 0 || size >= 756) {
		buffer_byte(out, WHOLE_WORD);
		buffer_word(out, value);
	} else if (size >= 500) {
		buffer_byte(out, PLUS_500);
		buffer_byte(out, size - 500);
	} else if (size >= 250) {
		buffer_byte(out, PLUS_250);
		buffer_byte(out, size - 250);
	} else {
		buffer_byte(out, size);
	}
}

static void write_all_pushed(byte_buffer *out, const pushed_values *pushed)
{
	const short *const values = pushed->values;
	for (DWORD at = 0; at < pushed->count; ++at) {
		const DWORD left = pushed->count - at;
		const BOOL one = at >= 2 && left >= 3 && values[at] == values[at - 2] && values[at + 2] == values[at];
		if (!one) {
			write_pushed(out, values[at]);
		} else if (left >= 5 && values[at + 4] == values[at]) {
			buffer_byte(out, SAME_AROUND_TWO);
			write_pushed(out, values[at + 1]);
			write_pushed(out, values[at + 3]);
			at += 4;
		} else {
			buffer_byte(out, SAME_AROUND_ONE);
			write_pushed(out, values[at + 1]);
			at += 2;
		}
	}
}

/* The values the instructions begin with pushing. Returns the size of those instructions. */
static DWORD find_pushed(const BYTE *code, DWORD size, pushed_values *out)
{
	DWORD at = 0;
	out->count = 0;
	while (at < size) {
		const BYTE operation = code[at];
		const BOOL counted = operation == NPUSHB || operation == NPUSHW, few = operation >= PUSHB && operation < PUSHB + 2 * FEW_PUSHED;
		if (!few && (!counted || at + 1 >= size))
			break;
		const BOOL words = operation == NPUSHW || operation >= PUSHW;
		const DWORD count = counted ? code[at + 1] : (DWORD)operation % FEW_PUSHED + 1, begun = at + 1 + counted;
		if (count << words > size - begun)
			break;
		for (DWORD each = 0; each < count; ++each)
			add_pushed(out, words ? (short)get16(code + begun + each * 2) : code[begun + each]);
		at = begun + (count << words);
	}
	return at;
}

static BOOL is_byte(int value) { return value >= 0 && value < 256; }

/* How many of the values follow each other as bytes. */
static DWORD bytes_ahead(const pushed_values *values, DWORD at)
{
	DWORD count = 0;
	while (at + count < values->count && is_byte(values->values[at + count]))
		++count;
	return count;
}

/* The instructions that push the values: in bytes where they fit, and in words where a byte or two among them would cost another instruction. */
static void write_pushing(byte_buffer *out, const pushed_values *values)
{
	for (DWORD at = 0, count; at < values->count; at += count) {
		const DWORD bytes = bytes_ahead(values, at);
		const BOOL words = !bytes;
		count = bytes;
		while (words && at + count < values->count) {
			const DWORD among = bytes_ahead(values, at + count);
			if (among > 2 || (among && at + count + among == values->count))
				break;
			count += among ? among : 1;
		}
		count = min(count, MOST_PUSHED);
		if (count <= FEW_PUSHED) {
			buffer_byte(out, (words ? PUSHW : PUSHB) + count - 1);
		} else {
			buffer_byte(out, words ? NPUSHW : NPUSHB);
			buffer_byte(out, count);
		}
		for (DWORD each = 0; each < count; ++each)
			if (words)
				buffer_word(out, values->values[at + each]);
			else
				buffer_byte(out, values->values[at + each]);
	}
}

/* ---- outlines ---- */

enum { ON_CURVE = 1, SHORT_X = 2, SHORT_Y = 4, REPEATED = 8, SAME_X = 16, SAME_Y = 32 };
enum { PART_WORDS = 1, PART_SCALE = 8, PART_MORE = 32, PART_TWO_SCALES = 64, PART_MATRIX = 128, PART_INSTRUCTIONS = 256 };
enum { BOX_FOLLOWS = 0x7fff, MOST_POINTS = 0xffff, OFF_CURVE = 0x80 };

typedef struct {
	int x, y;
	BOOL on;
} point;

typedef struct {
	point *points;
	DWORD room;
} point_room;

typedef struct {
	int left, bottom, right, top;
} box;

static point *room_for_points(point_room *self, DWORD count)
{
	if (count > self->room) {
		point *const grown = HeapAlloc(GetProcessHeap(), 0, count * sizeof *grown);
		if (!grown)
			return NULL;
		if (self->points)
			HeapFree(GetProcessHeap(), 0, self->points);
		self->points = grown;
		self->room = count;
	}
	return self->points;
}

static int with_sign(DWORD positive, int value) { return positive & 1 ? value : -value; }

/* A point is a flag that tells how many bytes follow, the high bits of the step from the point before, and its signs. */
static void take_step(byte_reader *from, DWORD flag, int *x, int *y)
{
	*x = *y = 0;
	if (flag < 10) {
		*y = with_sign(flag, ((flag & 14) << 7) + take_byte(from));
	} else if (flag < 20) {
		*x = with_sign(flag, (((flag - 10) & 14) << 7) + take_byte(from));
	} else if (flag < 84) {
		const DWORD high = flag - 20, low = take_byte(from);
		*x = with_sign(flag, 1 + (high & 0x30) + (low >> 4));
		*y = with_sign(flag >> 1, 1 + ((high & 0x0c) << 2) + (low & 15));
	} else if (flag < 120) {
		const DWORD high = flag - 84;
		*x = with_sign(flag, 1 + (high / 12 << 8) + take_byte(from));
		*y = with_sign(flag >> 1, 1 + (high % 12 >> 2 << 8) + take_byte(from));
	} else if (flag < 124) {
		const BYTE *const bytes = take(from, 3);
		*x = with_sign(flag, bytes[0] << 4 | bytes[1] >> 4);
		*y = with_sign(flag >> 1, (bytes[1] & 15) << 8 | bytes[2]);
	} else {
		const BYTE *const bytes = take(from, 4);
		*x = with_sign(flag, get16(bytes));
		*y = with_sign(flag >> 1, get16(bytes + 2));
	}
}

static BYTE write_step(byte_buffer *out, int x, int y)
{
	const int across = x < 0 ? -x : x, up = y < 0 ? -y : y;
	const BYTE signs = (x >= 0) | (y >= 0) << 1;
	if (!x && up < 1280) {
		buffer_byte(out, up);
		return (BYTE)((up & 0xf00) >> 7 | (y >= 0));
	}
	if (!y && across < 1280) {
		buffer_byte(out, across);
		return (BYTE)(10 + ((across & 0xf00) >> 7 | (x >= 0)));
	}
	if (across && up && across < 65 && up < 65) {
		buffer_byte(out, ((across - 1) & 15) << 4 | ((up - 1) & 15));
		return (BYTE)(20 + ((across - 1) & 0x30) + (((up - 1) & 0x30) >> 2) + signs);
	}
	if (across && up && across < 769 && up < 769) {
		buffer_byte(out, across - 1);
		buffer_byte(out, up - 1);
		return (BYTE)(84 + 12 * ((across - 1) >> 8) + 4 * ((up - 1) >> 8) + signs);
	}
	if (across < 4096 && up < 4096) {
		buffer_byte(out, across >> 4);
		buffer_byte(out, (across & 15) << 4 | up >> 8);
		buffer_byte(out, up);
		return (BYTE)(120 + signs);
	}
	buffer_word(out, across);
	buffer_word(out, up);
	return (BYTE)(124 + signs);
}

static box box_of(const point *points, DWORD count)
{
	box around = {0};
	for (DWORD at = 0; at < count; ++at) {
		if (!at || points[at].x < around.left)
			around.left = points[at].x;
		if (!at || points[at].x > around.right)
			around.right = points[at].x;
		if (!at || points[at].y < around.bottom)
			around.bottom = points[at].y;
		if (!at || points[at].y > around.top)
			around.top = points[at].y;
	}
	return around;
}

static void write_box(byte_buffer *out, const box *around)
{
	buffer_word(out, around->left);
	buffer_word(out, around->bottom);
	buffer_word(out, around->right);
	buffer_word(out, around->top);
}

/* The three streams of a font. */
typedef struct {
	byte_reader outlines, pushed, code;
	pushed_values values;
	point_room points;
} outline_reader;

static BOOL write_instructions(outline_reader *self, byte_buffer *glyf)
{
	const DWORD pushed = take_count(&self->outlines), size = take_count(&self->outlines), begun = glyf->size;
	buffer_word(glyf, 0);
	if (!read_pushed(&self->pushed, pushed, &self->values))
		return FALSE;
	write_pushing(glyf, &self->values);
	const BYTE *const code = take(&self->code, size);
	if (self->code.overrun)
		return FALSE;
	buffer_add(glyf, code, size);
	if (glyf->failed || glyf->size - begun - 2 > 0xffff)
		return FALSE;
	put16(glyf->bytes + begun, glyf->size - begun - 2);
	return TRUE;
}

/* The records of the parts of a glyph made of others. Returns whether instructions follow. */
static BOOL copy_parts(byte_reader *from, byte_buffer *out)
{
	DWORD flags = PART_MORE;
	BOOL instructions = FALSE;
	while (flags & PART_MORE && !from->overrun) {
		const BYTE *const record = take(from, 4);
		flags = get16(record);
		buffer_add(out, record, 4);
		const DWORD more = (flags & PART_WORDS ? 4 : 2) + (flags & PART_SCALE ? 2 : flags & PART_TWO_SCALES ? 4 : flags & PART_MATRIX ? 8 : 0);
		buffer_add(out, take(from, more), more);
		instructions |= (flags & PART_INSTRUCTIONS) != 0;
	}
	return instructions;
}

static BYTE flag_of(const point *points, DWORD at)
{
	const int x = points[at].x - (at ? points[at - 1].x : 0), y = points[at].y - (at ? points[at - 1].y : 0);
	BYTE flag = points[at].on ? ON_CURVE : 0;
	flag |= !x ? SAME_X : x > -256 && x < 256 ? SHORT_X | (x > 0 ? SAME_X : 0) : 0;
	flag |= !y ? SAME_Y : y > -256 && y < 256 ? SHORT_Y | (y > 0 ? SAME_Y : 0) : 0;
	return flag;
}

static void write_coordinate(byte_buffer *out, int step, BOOL small)
{
	if (small)
		buffer_byte(out, step < 0 ? -step : step);
	else if (step)
		buffer_word(out, step);
}

static void write_points(byte_buffer *out, const point *points, DWORD count)
{
	for (DWORD at = 0, same; at < count; at += same) {
		const BYTE flag = flag_of(points, at);
		for (same = 1; same < 256 && at + same < count && flag_of(points, at + same) == flag; ++same)
			;
		buffer_byte(out, same > 1 ? flag | REPEATED : flag);
		if (same > 1)
			buffer_byte(out, same - 1);
	}
	for (DWORD at = 0; at < count; ++at)
		write_coordinate(out, points[at].x - (at ? points[at - 1].x : 0), (flag_of(points, at) & SHORT_X) != 0);
	for (DWORD at = 0; at < count; ++at)
		write_coordinate(out, points[at].y - (at ? points[at - 1].y : 0), (flag_of(points, at) & SHORT_Y) != 0);
}

static BOOL unpack_simple(outline_reader *self, DWORD contours, byte_buffer *glyf)
{
	byte_reader *const from = &self->outlines;
	const BYTE *given = NULL;
	if (contours == BOX_FOLLOWS) {
		contours = get16(take(from, 2));
		given = take(from, 8);
	}
	if (!contours)
		return !from->overrun;
	if (contours > from->size)
		return FALSE;
	const DWORD begun = glyf->size;
	buffer_room(glyf, 10);
	DWORD count = 0;
	for (DWORD contour = 0; contour < contours; ++contour) {
		count += take_count(from) + !contour;
		if (count > MOST_POINTS || from->overrun)
			return FALSE;
		buffer_word(glyf, count - 1);
	}
	point *const points = room_for_points(&self->points, count);
	const BYTE *const flags = take(from, count);
	int x = 0, y = 0;
	if (!points || from->overrun)
		return FALSE;
	for (DWORD at = 0; at < count; ++at) {
		int across, up;
		take_step(from, flags[at] & 0x7f, &across, &up);
		points[at].x = x = (short)(x + across);
		points[at].y = y = (short)(y + up);
		points[at].on = !(flags[at] & OFF_CURVE);
	}
	if (from->overrun || !write_instructions(self, glyf))
		return FALSE;
	write_points(glyf, points, count);
	if (glyf->failed)
		return FALSE;
	const box around = box_of(points, count);
	BYTE *const head = glyf->bytes + begun;
	put16(head, contours);
	put16(head + 2, around.left);
	put16(head + 4, around.bottom);
	put16(head + 6, around.right);
	put16(head + 8, around.top);
	if (given)
		memcpy(head + 2, given, 8);
	return TRUE;
}

static BOOL unpack_glyph(outline_reader *self, byte_buffer *glyf)
{
	const int contours = take_word(&self->outlines);
	if (contours >= 0)
		return unpack_simple(self, contours, glyf);
	buffer_word(glyf, contours);
	buffer_add(glyf, take(&self->outlines, 8), 8);
	return !copy_parts(&self->outlines, glyf) || write_instructions(self, glyf);
}

static BOOL unpack_outlines(outline_reader *self, DWORD glyphs, BOOL long_places, byte_buffer *glyf, byte_buffer *loca)
{
	for (DWORD glyph = 0; glyph <= glyphs; ++glyph) {
		if (!long_places && glyf->size > 0x1fffe)
			return FALSE;
		if (long_places)
			put32(loca->bytes + glyph * 4, glyf->size);
		else
			put16(loca->bytes + glyph * 2, glyf->size / 2);
		if (glyph == glyphs)
			break;
		if (!unpack_glyph(self, glyf) || self->outlines.overrun)
			return FALSE;
		buffer_room(glyf, glyf->size & 1);
	}
	return !glyf->failed;
}

/* The places of the glyphs of a font, and the glyphs. */
typedef struct {
	font_table glyf, loca;
	DWORD glyphs;
	BOOL long_places;
} outline_tables;

static DWORD place_of(const outline_tables *self, DWORD glyph) { return self->long_places ? get32(self->loca.bytes + glyph * 4) : get16(self->loca.bytes + glyph * 2) * 2; }

static BOOL read_points(byte_reader *from, point *points, DWORD count)
{
	BYTE *const flags = HeapAlloc(GetProcessHeap(), 0, count ? count : 1);
	int x = 0, y = 0;
	if (!flags)
		return FALSE;
	for (DWORD at = 0; at < count && !from->overrun;) {
		const BYTE flag = (BYTE)take_byte(from);
		for (DWORD same = flag & REPEATED ? take_byte(from) + 1 : 1; same && at < count; --same)
			flags[at++] = flag;
	}
	for (DWORD at = 0; at < count && !from->overrun; ++at) {
		x += flags[at] & SHORT_X ? with_sign(flags[at] / SAME_X, take_byte(from)) : flags[at] & SAME_X ? 0 : take_word(from);
		points[at].x = x = (short)x;
		points[at].on = flags[at] & ON_CURVE;
	}
	for (DWORD at = 0; at < count && !from->overrun; ++at) {
		y += flags[at] & SHORT_Y ? with_sign(flags[at] / SAME_Y, take_byte(from)) : flags[at] & SAME_Y ? 0 : take_word(from);
		points[at].y = y = (short)y;
	}
	HeapFree(GetProcessHeap(), 0, flags);
	return !from->overrun;
}

typedef struct {
	byte_buffer outlines, pushed, code;
	pushed_values values;
	point_room points;
} outline_writer;

static void pack_instructions(outline_writer *self, const BYTE *code, DWORD size)
{
	const DWORD pushing = find_pushed(code, size, &self->values);
	write_count(&self->outlines, self->values.count);
	write_count(&self->outlines, size - pushing);
	write_all_pushed(&self->pushed, &self->values);
	buffer_add(&self->code, code + pushing, size - pushing);
}

static BOOL pack_simple(outline_writer *self, DWORD contours, const BYTE *given, byte_reader *from)
{
	byte_buffer *const out = &self->outlines;
	const BYTE *const ends = take(from, contours * 2);
	const DWORD size = get16(take(from, 2));
	const BYTE *const code = take(from, size);
	if (from->overrun)
		return FALSE;
	const DWORD count = get16(ends + contours * 2 - 2) + 1;
	point *const points = room_for_points(&self->points, count);
	if (!points || !read_points(from, points, count))
		return FALSE;
	const box around = box_of(points, count);
	BYTE computed[8];
	put16(computed, around.left);
	put16(computed + 2, around.bottom);
	put16(computed + 4, around.right);
	put16(computed + 6, around.top);
	if (memcmp(computed, given, sizeof computed)) {
		buffer_word(out, BOX_FOLLOWS);
		buffer_word(out, contours);
		buffer_add(out, given, sizeof computed);
	} else {
		buffer_word(out, contours);
	}
	for (DWORD contour = 0; contour < contours; ++contour) {
		const DWORD end = get16(ends + contour * 2), before = contour ? get16(ends + contour * 2 - 2) : 0;
		if (end < before)
			return FALSE;
		write_count(out, end - before);
	}
	const DWORD flags = out->size;
	buffer_room(out, count);
	for (DWORD at = 0; at < count; ++at) {
		const BYTE flag = write_step(out, (short)(points[at].x - (at ? points[at - 1].x : 0)), (short)(points[at].y - (at ? points[at - 1].y : 0)));
		if (out->failed)
			return FALSE;
		out->bytes[flags + at] = points[at].on ? flag : flag | OFF_CURVE;
	}
	pack_instructions(self, code, size);
	return TRUE;
}

static BOOL pack_glyph(outline_writer *self, const BYTE *glyph, DWORD size)
{
	byte_reader from = {glyph, size, 0, FALSE};
	if (!size) {
		buffer_word(&self->outlines, 0);
		return TRUE;
	}
	const int contours = take_word(&from);
	const BYTE *const around = take(&from, 8);
	if (from.overrun)
		return FALSE;
	if (contours > 0)
		return contours < BOX_FOLLOWS && pack_simple(self, contours, around, &from);
	buffer_word(&self->outlines, contours);
	if (!contours)
		return TRUE;
	buffer_add(&self->outlines, around, 8);
	if (!copy_parts(&from, &self->outlines))
		return !from.overrun;
	const DWORD length = get16(take(&from, 2));
	const BYTE *const code = take(&from, length);
	if (from.overrun)
		return FALSE;
	pack_instructions(self, code, length);
	return TRUE;
}

static BOOL pack_outlines(outline_writer *self, const outline_tables *font)
{
	for (DWORD glyph = 0; glyph < font->glyphs; ++glyph) {
		const DWORD from = place_of(font, glyph), to = place_of(font, glyph + 1);
		if (from > to || to > font->glyf.size || !pack_glyph(self, font->glyf.bytes + from, to - from))
			return FALSE;
	}
	return !self->outlines.failed && !self->pushed.failed && !self->code.failed && !self->values.failed;
}

/* ---- control values ---- */

enum { LEAST_NEGATIVE = 239, LEAST_POSITIVE = 248, VALUE_WORD = 238, STEP = 238 };

static BOOL unpack_values(byte_reader *from, byte_buffer *out)
{
	const DWORD count = get16(take(from, 2));
	int value = 0;
	for (DWORD at = 0; at < count && !from->overrun; ++at) {
		const DWORD code = take_byte(from);
		if (code == VALUE_WORD)
			value += take_word(from);
		else if (code >= LEAST_POSITIVE)
			value += (code - LEAST_POSITIVE + 1) * STEP + take_byte(from);
		else if (code >= LEAST_NEGATIVE)
			value -= (code - LEAST_NEGATIVE) * STEP + take_byte(from);
		else
			value += code;
		buffer_word(out, value);
	}
	return !from->overrun && !out->failed;
}

static void pack_values(const font_table *table, byte_buffer *out)
{
	int before = 0;
	buffer_word(out, table->size / 2);
	for (DWORD at = 0; at + 1 < table->size; at += 2) {
		const int value = (short)get16(table->bytes + at), step = (short)(value - before), size = step < 0 ? -step : step;
		before = value;
		if (step >= 0 && size < STEP) {
			buffer_byte(out, size);
		} else if (size < STEP * 9) {
			buffer_byte(out, step < 0 ? LEAST_NEGATIVE + size / STEP : LEAST_POSITIVE + size / STEP - 1);
			buffer_byte(out, size % STEP);
		} else {
			buffer_byte(out, VALUE_WORD);
			buffer_word(out, step);
		}
	}
}

/* ---- device metrics ---- */

/* Differences from what is expected: as many ones as the difference is large, a zero, and the sign. These bits go from the lowest up. */
typedef struct {
	byte_reader *from;
	BYTE held, left;
} difference_reader;

typedef struct {
	byte_buffer *out;
	BYTE held, count;
} difference_writer;

static DWORD take_low_bit(difference_reader *self)
{
	if (!self->left) {
		self->held = (BYTE)take_byte(self->from);
		self->left = 8;
	}
	const DWORD bit = self->held & 1;
	self->held >>= 1;
	--self->left;
	return bit;
}

static int take_difference(difference_reader *self)
{
	int size = 0;
	while (take_low_bit(self) && !self->from->overrun)
		++size;
	return size && take_low_bit(self) ? -size : size;
}

static void add_low_bit(difference_writer *self, DWORD bit)
{
	self->held |= bit << self->count;
	if (++self->count == 8) {
		buffer_byte(self->out, self->held);
		self->count = self->held = 0;
	}
}

static void add_difference(difference_writer *self, int value)
{
	for (int left = value < 0 ? -value : value; left; --left)
		add_low_bit(self, 1);
	add_low_bit(self, 0);
	if (value)
		add_low_bit(self, value < 0);
}

static void end_differences(difference_writer *self)
{
	while (self->count)
		add_low_bit(self, 0);
}

/* What the widths of a font are expected to be at a size. */
typedef struct {
	font_table hmtx;
	DWORD glyphs, advances, units;
} font_widths;

static int expected_width(const font_widths *self, DWORD glyph, DWORD size)
{
	const DWORD at = min(glyph, self->advances - 1) * 4;
	const DWORD advance = at + 2 <= self->hmtx.size ? get16(self->hmtx.bytes + at) : 0;
	return ((64 * size * advance + self->units / 2) / self->units + 32) / 64;
}

enum { DEVICE_HEADER = 8, KEPT_AS_IS = 0x8000 };

/* A table that would not get smaller is there as it was, but for its version. */
static BOOL kept_as_is(const font_table *table, byte_buffer *out)
{
	if (table->size < 2 || get16(table->bytes) < KEPT_AS_IS)
		return FALSE;
	buffer_add(out, table->bytes, table->size);
	if (!out->failed)
		put16(out->bytes, 0xffff - get16(table->bytes));
	return TRUE;
}

static BOOL unpack_widths(byte_reader *from, const font_widths *font, byte_buffer *out)
{
	const BYTE *const head = take(from, DEVICE_HEADER);
	const DWORD records = get16(head + 2), size = get32(head + 4);
	buffer_add(out, head, DEVICE_HEADER);
	const BYTE *const sizes = take(from, records * 2);
	if (from->overrun || size < font->glyphs + 2 || size > font->glyphs + 64)
		return FALSE;
	difference_reader differences = {from, 0, 0};
	for (DWORD record = 0; record < records && !from->overrun; ++record) {
		BYTE *const to = buffer_room(out, size);
		if (!to)
			return FALSE;
		memcpy(to, sizes + record * 2, 2);
		for (DWORD glyph = 0; glyph < font->glyphs; ++glyph)
			to[2 + glyph] = (BYTE)(expected_width(font, glyph, to[0]) + take_difference(&differences));
	}
	return !from->overrun;
}

static BOOL pack_widths(const font_table *table, const font_widths *font, byte_buffer *out)
{
	const DWORD records = table->size >= DEVICE_HEADER ? get16(table->bytes + 2) : 0, size = records ? get32(table->bytes + 4) : 0;
	if (!records || size < font->glyphs + 2 || size > font->glyphs + 64 || records > (table->size - DEVICE_HEADER) / size)
		return FALSE;
	buffer_add(out, table->bytes, DEVICE_HEADER);
	for (DWORD record = 0; record < records; ++record)
		buffer_add(out, table->bytes + DEVICE_HEADER + record * size, 2);
	difference_writer differences = {out, 0, 0};
	for (DWORD record = 0; record < records && out->size < table->size; ++record) {
		const BYTE *const from = table->bytes + DEVICE_HEADER + record * size;
		for (DWORD glyph = 0; glyph < font->glyphs; ++glyph)
			add_difference(&differences, from[2 + glyph] - expected_width(font, glyph, from[0]));
	}
	end_differences(&differences);
	return out->size < table->size;
}

enum { VERTICAL_HEADER = 6, SMALLEST_SIZE = 8 };

/* How high and low a font reaches at a size, for a share of it in 2048ths. */
static int expected_reach(int size, int share) { return (size * share + 1024) / 2048; }

static BOOL unpack_heights(byte_reader *from, byte_buffer *out)
{
	const DWORD begun = from->at;
	const BYTE *const head = take(from, VERTICAL_HEADER);
	const DWORD groups = get16(head + 2), ratios = get16(head + 4);
	buffer_add(out, head, VERTICAL_HEADER);
	const BYTE *const shapes = take(from, ratios * 4);
	if (from->overrun)
		return FALSE;
	buffer_add(out, shapes, ratios * 4);
	const BYTE *const places = take(from, ratios * 2);
	if (from->overrun || !ratios || out->failed)
		return FALSE;
	const DWORD offsets = out->size;
	buffer_add(out, places, ratios * 2);
	if (begun + get16(places) > from->size)
		return FALSE;
	from->at = begun + get16(places);
	for (DWORD group = 0; group < groups; ++group) {
		const DWORD packed = from->at - begun, unpacked = out->size;
		const BYTE *const shares = take(from, 6);
		const DWORD count = get16(shares);
		const int above = (short)get16(shares + 2), below = (short)get16(shares + 4);
		difference_reader differences = {from, 0, 0};
		int size = SMALLEST_SIZE, first = 0;
		if (from->overrun || count > (from->size - from->at) * 8)
			return FALSE;
		buffer_room(out, 4);
		for (DWORD at = 0; at < count; ++at) {
			size += take_difference(&differences);
			const int high = expected_reach(size, above) + take_difference(&differences), low = take_difference(&differences) - expected_reach(size, below);
			if (!at)
				first = size;
			buffer_word(out, size++);
			buffer_word(out, high);
			buffer_word(out, low);
		}
		if (out->failed || from->overrun)
			return FALSE;
		put16(out->bytes + unpacked, count);
		out->bytes[unpacked + 2] = (BYTE)first;
		out->bytes[unpacked + 3] = (BYTE)(size - 1);
		/* Groups change their places as they grow, and several shapes may name one. */
		for (DWORD ratio = 0; ratio < ratios; ++ratio)
			if (get16(places + ratio * 2) == packed)
				put16(out->bytes + offsets + ratio * 2, unpacked);
	}
	pad(out);
	return !out->failed;
}

static BOOL pack_group(const font_table *table, DWORD place, byte_buffer *out)
{
	const DWORD count = place + 4 <= table->size ? get16(table->bytes + place) : 0;
	const BYTE *const records = table->bytes + place + 4;
	if (!count || count > (table->size - place - 4) / 6)
		return FALSE;
	__int64 above = 0, below = 0;
	for (DWORD at = 0; at < count; ++at) {
		const int size = get16(records + at * 6), high = (short)get16(records + at * 6 + 2), low = (short)get16(records + at * 6 + 4);
		if (!size)
			return FALSE;
		above += (high * 65536 + size / 2) / size;
		below += (low * 65536 - size / 2) / size;
	}
	const int high_share = ((int)((above + count / 2) / count) + 16) >> 5, low_share = (-(int)((below - count / 2) / (int)count) + 16) >> 5;
	buffer_word(out, count);
	buffer_word(out, high_share);
	buffer_word(out, low_share);
	difference_writer differences = {out, 0, 0};
	int expected = SMALLEST_SIZE;
	for (DWORD at = 0; at < count && out->size < table->size; ++at) {
		const int size = get16(records + at * 6);
		add_difference(&differences, size - expected);
		add_difference(&differences, (short)get16(records + at * 6 + 2) - expected_reach(size, high_share));
		add_difference(&differences, (short)get16(records + at * 6 + 4) + expected_reach(size, low_share));
		expected = size + 1;
	}
	end_differences(&differences);
	return TRUE;
}

/* The groups are written in the order of their places, each once, and the shapes name their new places. */
static BOOL pack_heights(const font_table *table, byte_buffer *out)
{
	const DWORD ratios = table->size >= VERTICAL_HEADER ? get16(table->bytes + 4) : 0, places = VERTICAL_HEADER + ratios * 4;
	if (!ratios || places + ratios * 2 > table->size)
		return FALSE;
	buffer_add(out, table->bytes, places + ratios * 2);
	DWORD groups = 0;
	for (DWORD done = 0;;) {
		DWORD next = 0x10000;
		for (DWORD ratio = 0; ratio < ratios; ++ratio) {
			const DWORD place = get16(table->bytes + places + ratio * 2);
			if (place > done && place < next)
				next = place;
		}
		if (next == 0x10000)
			break;
		const DWORD begun = out->size;
		if (!pack_group(table, next, out) || out->failed || out->size >= table->size)
			return FALSE;
		for (DWORD ratio = 0; ratio < ratios; ++ratio)
			if (get16(table->bytes + places + ratio * 2) == next)
				put16(out->bytes + places + ratio * 2, begun);
		done = next;
		++groups;
	}
	return groups == get16(table->bytes + 2);
}

/* ---- the font ---- */

enum { PACKED_HEADER = 10, PACKED_VERSION = 3, HEAD_UNITS = 18, HEAD_PLACES = 50, WIDE_METRICS = 34 };

/* What the tables that change need of the ones that do not. */
static BOOL measure_font(font_table *tables, DWORD count, font_widths *widths, BOOL *long_places)
{
	const font_table head = *table_of(tables, count, FONT_TAG('h', 'e', 'a', 'd')), hhea = *table_of(tables, count, FONT_TAG('h', 'h', 'e', 'a')),
		maxp = *table_of(tables, count, FONT_TAG('m', 'a', 'x', 'p'));
	widths->hmtx = *table_of(tables, count, FONT_TAG('h', 'm', 't', 'x'));
	if (head.size < HEAD_PLACES + 2 || maxp.size < 6 || hhea.size < WIDE_METRICS + 2)
		return FALSE;
	widths->glyphs = get16(maxp.bytes + 4);
	widths->advances = get16(hhea.bytes + WIDE_METRICS);
	widths->units = get16(head.bytes + HEAD_UNITS);
	*long_places = get16(head.bytes + HEAD_PLACES) != 0;
	return widths->glyphs && widths->advances && widths->units;
}

static BOOL unpack_tables(font_table *tables, DWORD count, const byte_buffer *blocks, byte_buffer *made)
{
	font_widths widths;
	BOOL long_places;
	if (!measure_font(tables, count, &widths, &long_places))
		return FALSE;
	enum { GLYF, LOCA, CVT, HDMX, VDMX };
	static const DWORD tags[] = {FONT_TAG('g', 'l', 'y', 'f'), FONT_TAG('l', 'o', 'c', 'a'), FONT_TAG('c', 'v', 't', ' '), FONT_TAG('h', 'd', 'm', 'x'), FONT_TAG('V', 'D', 'M', 'X')};
	for (int part = 0; part < ARRAYSIZE(tags); ++part) {
		font_table *const table = table_of(tables, count, tags[part]);
		byte_reader from = {table->bytes, table->size, 0, FALSE};
		BOOL read = TRUE;
		if (!table->tag || (part != LOCA && !table->size))
			continue;
		if (part == GLYF) {
			/* Its size is not to be trusted: what follows it may be part of it. */
			outline_reader reader = {{table->bytes, (DWORD)(blocks[0].bytes + blocks[0].size - table->bytes), 0, FALSE}, {blocks[1].bytes, blocks[1].size, 0, FALSE}, {blocks[2].bytes, blocks[2].size, 0, FALSE}};
			buffer_room(&made[LOCA], (widths.glyphs + 1) * (long_places ? 4 : 2));
			read = !made[LOCA].failed && unpack_outlines(&reader, widths.glyphs, long_places, &made[GLYF], &made[LOCA]);
			if (reader.values.values)
				HeapFree(GetProcessHeap(), 0, reader.values.values);
			if (reader.points.points)
				HeapFree(GetProcessHeap(), 0, reader.points.points);
		} else if (part == CVT) {
			read = unpack_values(&from, &made[CVT]);
		} else if (part == HDMX) {
			read = kept_as_is(table, &made[HDMX]) || unpack_widths(&from, &widths, &made[HDMX]);
		} else if (part == VDMX) {
			read = kept_as_is(table, &made[VDMX]) || unpack_heights(&from, &made[VDMX]);
		}
		if (!read || made[part].failed)
			return FALSE;
		table->bytes = made[part].bytes;
		table->size = made[part].size;
	}
	return TRUE;
}

BOOL microtype_unpack(const BYTE *bytes, DWORD size, byte_buffer *font)
{
	byte_buffer blocks[3] = {0}, made[5] = {0};
	font_table tables[MOST_FONT_TABLES];
	DWORD count = 0;
	if (size < PACKED_HEADER)
		return FALSE;
	const DWORD ends[] = {PACKED_HEADER, get32(bytes + 3) & 0xffffff, get32(bytes + 6) & 0xffffff, size};
	BOOL read = TRUE;
	for (int block = 0; read && block < 3; ++block)
		read = ends[block] <= ends[block + 1] && ends[block + 1] <= size && read_block(bytes + ends[block], ends[block + 1] - ends[block], &blocks[block]);
	read = read && (count = read_tables(blocks[0].bytes, blocks[0].size, tables)) && unpack_tables(tables, count, blocks, made) &&
		write_tables(get32(blocks[0].bytes), tables, count, font);
	for (int block = 0; block < 3; ++block)
		buffer_free(&blocks[block]);
	for (int part = 0; part < ARRAYSIZE(made); ++part)
		buffer_free(&made[part]);
	return read;
}

static void put24(BYTE *at, DWORD value)
{
	at[0] = (BYTE)(value >> 16);
	put16(at + 1, value);
}

/* The first block: the font with its tables in their short forms, and none for the places of the glyphs, which the outlines tell. */
static BOOL pack_font(const BYTE *bytes, font_table *tables, DWORD count, outline_writer *outlines, byte_buffer *out)
{
	font_widths widths;
	outline_tables glyphs;
	if (!measure_font(tables, count, &widths, &glyphs.long_places))
		return FALSE;
	glyphs.glyphs = widths.glyphs;
	glyphs.glyf = *table_of(tables, count, FONT_TAG('g', 'l', 'y', 'f'));
	glyphs.loca = *table_of(tables, count, FONT_TAG('l', 'o', 'c', 'a'));
	if (!glyphs.glyf.tag || glyphs.loca.size / (glyphs.long_places ? 4 : 2) <= glyphs.glyphs || !pack_outlines(outlines, &glyphs))
		return FALSE;
	buffer_add(out, bytes, FONT_HEADER + count * FONT_ENTRY);
	for (DWORD at = 0; at < count && !out->failed; ++at) {
		byte_buffer shorter = {0};
		const DWORD place = out->size, tag = tables[at].tag;
		const BOOL sizes = tag == FONT_TAG('h', 'd', 'm', 'x'), heights = tag == FONT_TAG('V', 'D', 'M', 'X');
		const BOOL shortened = sizes ? pack_widths(&tables[at], &widths, &shorter) : heights && pack_heights(&tables[at], &shorter);
		if (tag == FONT_TAG('g', 'l', 'y', 'f'))
			buffer_add(out, outlines->outlines.bytes, outlines->outlines.size);
		else if (tag == FONT_TAG('c', 'v', 't', ' '))
			pack_values(&tables[at], out);
		else if (shortened)
			buffer_add(out, shorter.bytes, shorter.size);
		else if (tag != FONT_TAG('l', 'o', 'c', 'a'))
			buffer_add(out, tables[at].bytes, tables[at].size);
		if ((sizes || heights) && !shortened && !out->failed && tables[at].size >= 2)
			put16(out->bytes + place, 0xffff - get16(tables[at].bytes));
		buffer_free(&shorter);
		if (out->failed)
			break;
		BYTE *const entry = out->bytes + FONT_HEADER + at * FONT_ENTRY;
		put32(entry + 8, tag == FONT_TAG('l', 'o', 'c', 'a') ? 0 : place);
		put32(entry + 12, out->size - place);
		pad(out);
	}
	return !out->failed;
}

BOOL microtype_pack(const BYTE *bytes, DWORD size, byte_buffer *packed)
{
	font_table tables[MOST_FONT_TABLES];
	outline_writer outlines = {{0}};
	byte_buffer font = {0};
	const DWORD count = read_tables(bytes, size, tables);
	BOOL made = count && pack_font(bytes, tables, count, &outlines, &font);
	if (made) {
		buffer_room(packed, PACKED_HEADER);
		made = write_block(&font, packed);
		const DWORD second = packed->size;
		made = made && write_block(&outlines.pushed, packed);
		const DWORD third = packed->size;
		made = made && write_block(&outlines.code, packed) && third < 1 << 24;
		if (made) {
			/* How far back a copy may reach, which readers may take as the room they need. */
			const DWORD reach = PRELOADED + max(font.size, max(outlines.pushed.size, outlines.code.size)) + 256;
			packed->bytes[0] = PACKED_VERSION;
			put24(packed->bytes + 1, min(reach, 0xffffff));
			put24(packed->bytes + 4, second);
			put24(packed->bytes + 7, third);
		}
	}
	buffer_free(&font);
	buffer_free(&outlines.outlines);
	buffer_free(&outlines.pushed);
	buffer_free(&outlines.code);
	if (outlines.values.values)
		HeapFree(GetProcessHeap(), 0, outlines.values.values);
	if (outlines.points.points)
		HeapFree(GetProcessHeap(), 0, outlines.points.points);
	return made;
}
