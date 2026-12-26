// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "x86_context.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace raven {

namespace {

// The places of the registers in the context.
enum : size_t {
	debug_at = 4, x87_at = 28, gs_at = 140, fs_at = 144, es_at = 148, ds_at = 152, edi_at = 156, esi_at = 160, ebx_at = 164, edx_at = 168,
	ecx_at = 172, eax_at = 176, ebp_at = 180, eip_at = 184, cs_at = 188, eflags_at = 192, esp_at = 196, ss_at = 200, extended_at = 204
};
constexpr size_t x87_size = 108, x87_values = 28, x87_unused = 4, fx_size = 512, fx_values = 32, registers = 8, value_size = 10;
// What Windows gives every 32-bit program for its data segments and for the segment of its thread block.
constexpr uint32_t data_segment = 0x2b, thread_segment = 0x53, code_segment = 0x23;

uint32_t word(std::span<const uint8_t> bytes, size_t at, size_t size = 4)
{
	uint32_t value = 0;
	std::memcpy(&value, bytes.data() + at, size);
	return value;
}

void put(std::span<uint8_t> bytes, size_t at, uint64_t value)
{
	const auto kept = uint32_t(value);
	std::memcpy(bytes.data() + at, &kept, 4);
}

// The two bits FNSAVE keeps for a register, of which FXSAVE only tells whether it is empty: valid, zero, special or empty.
uint32_t tag_of(std::span<const uint8_t> value)
{
	uint64_t fraction;
	std::memcpy(&fraction, value.data(), 8);
	const uint32_t exponent = (uint32_t(value[8]) | uint32_t(value[9]) << 8) & 0x7fff;
	if (exponent == 0 && fraction == 0)
		return 1;
	return exponent == 0 || exponent == 0x7fff || !(fraction >> 63) ? 2 : 0;
}

// The registers stand from the top of the stack on, the tags by their fixed numbers.
void write_x87(std::span<const uint8_t> fx, std::span<uint8_t> saved)
{
	const uint32_t status = word(fx, 2, 2), top = status >> 11 & 7, kept = fx[4];
	uint32_t tags = 0;
	for (size_t index = 0; index < registers; ++index) {
		const auto value = fx.subspan(fx_values + index * 16, value_size);
		const uint32_t number = (top + uint32_t(index)) & 7;
		tags |= (kept >> number & 1 ? tag_of(value) : 3) << (number * 2);
		std::copy(value.begin(), value.end(), saved.begin() + ptrdiff_t(x87_values + index * value_size));
	}
	put(saved, 0, 0xffff0000U | word(fx, 0, 2));
	put(saved, 4, 0xffff0000U | status);
	put(saved, 8, 0xffff0000U | tags);
	put(saved, 12, word(fx, 8));
	put(saved, 16, word(fx, 12, 2) | word(fx, 6, 2) << 16);
	put(saved, 20, word(fx, 16));
	put(saved, 24, 0xffff0000U | word(fx, 20, 2));
}

void read_x87(std::span<const uint8_t> saved, std::span<uint8_t> fx)
{
	const uint32_t tags = word(saved, 8, 2);
	uint8_t kept = 0;
	for (size_t number = 0; number < registers; ++number)
		if ((tags >> (number * 2) & 3) != 3)
			kept = uint8_t(kept | 1U << number);
	std::memcpy(fx.data(), saved.data(), 2);
	std::memcpy(fx.data() + 2, saved.data() + 4, 2);
	fx[4] = kept;
	std::memcpy(fx.data() + 6, saved.data() + 18, 2);
	std::memcpy(fx.data() + 8, saved.data() + 12, 6);
	std::memcpy(fx.data() + 16, saved.data() + 20, 6);
	for (size_t index = 0; index < registers; ++index)
		std::copy_n(saved.begin() + ptrdiff_t(x87_values + index * value_size), value_size, fx.begin() + ptrdiff_t(fx_values + index * 16));
}

}

void read_x86_context(const NativeContext &native, std::span<uint8_t> context)
{
	if (context.size() < x86_context::size)
		throw std::invalid_argument("the context of a 32-bit thread needs its whole record");
	const auto &r = native.registers;
	const uint32_t flags = word(context, 0);
	if (flags & x86_context::debug)
		std::fill_n(context.begin() + debug_at, x87_at - debug_at, uint8_t(0));
	if ((flags & x86_context::floating) && native.xstate.size() >= fx_size) {
		write_x87(std::span(native.xstate).first(fx_size), context.subspan(x87_at, x87_size));
		put(context, x87_at + x87_size, 0);
	}
	if (flags & x86_context::segments) {
		put(context, gs_at, data_segment);
		put(context, fs_at, thread_segment);
		put(context, es_at, data_segment);
		put(context, ds_at, data_segment);
	}
	if (flags & x86_context::integer) {
		put(context, edi_at, r.rdi);
		put(context, esi_at, r.rsi);
		put(context, ebx_at, r.rbx);
		put(context, edx_at, r.rdx);
		put(context, ecx_at, r.rcx);
		put(context, eax_at, r.rax);
	}
	if (flags & x86_context::control) {
		put(context, ebp_at, r.rbp);
		put(context, eip_at, r.rip);
		put(context, cs_at, code_segment);
		put(context, eflags_at, r.eflags);
		put(context, esp_at, r.rsp);
		put(context, ss_at, data_segment);
	}
	if ((flags & x86_context::extended) && native.xstate.size() >= fx_size)
		std::copy_n(native.xstate.begin(), fx_size, context.begin() + extended_at);
}

void apply_x86_context(NativeContext &native, std::span<const uint8_t> context)
{
	if (context.size() < x86_context::size)
		throw std::invalid_argument("the context of a 32-bit thread needs its whole record");
	auto &r = native.registers;
	const uint32_t flags = word(context, 0);
	if (flags & x86_context::integer) {
		r.rdi = word(context, edi_at);
		r.rsi = word(context, esi_at);
		r.rbx = word(context, ebx_at);
		r.rdx = word(context, edx_at);
		r.rcx = word(context, ecx_at);
		r.rax = word(context, eax_at);
	}
	if (flags & x86_context::control) {
		// The flags a program may change: the status flags, direction and trap; the rest stay as the processor needs them.
		constexpr uint32_t own_flags = 0xdd5;
		r.eflags = (r.eflags & ~uint64_t(own_flags)) | (word(context, eflags_at) & own_flags);
		r.rbp = word(context, ebp_at);
		r.rip = word(context, eip_at);
		r.rsp = word(context, esp_at);
	}
	if (native.xstate.size() < fx_size)
		return;
	// The mask of the control word's allowed bits is the processor's own and stays.
	constexpr size_t mask_at = 28, mask_size = 4;
	const auto area = std::span(native.xstate).first(fx_size);
	if (flags & x86_context::extended) {
		std::array<uint8_t, mask_size> mask;
		std::copy_n(area.begin() + mask_at, mask_size, mask.begin());
		std::copy_n(context.begin() + extended_at, fx_size, area.begin());
		std::copy(mask.begin(), mask.end(), area.begin() + mask_at);
		// The upper half of MXCSR is reserved, and the processor refuses an area that has any of it.
		area[26] = area[27] = 0;
	}
	if (flags & x86_context::floating)
		read_x87(context.subspan(x87_at, x87_size), area);
	// The processor takes the legacy states from the area only when its head, where there is one, says that they are there.
	if ((flags & (x86_context::extended | x86_context::floating)) && native.xstate.size() > fx_size)
		native.xstate[fx_size] = uint8_t(native.xstate[fx_size] | 3);
}

}
