#include "link.h"

#include "dxbc.h"
#include "hlsl_compile.h"
#include "sm4.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>

namespace raven::shader::link {

namespace {

struct Failure {
	std::string message;
};

uint32_t load(std::span<const uint8_t> bytes, size_t at)
{
	if (at > bytes.size() || bytes.size() - at < 4)
		throw Failure{"a library part ends early"};
	uint32_t value;
	std::memcpy(&value, bytes.data() + at, 4);
	return value;
}

std::string text_at(std::span<const uint8_t> bytes, size_t at)
{
	std::string text;
	while (at < bytes.size() && bytes[at])
		text += char(bytes[at++]);
	if (at >= bytes.size())
		throw Failure{"a library name runs past its part"};
	return text;
}

const Chunk *find_chunk(const std::vector<Chunk> &chunks, const char *tag)
{
	for (const auto &chunk : chunks)
		if (!std::memcmp(chunk.tag.data(), tag, 4))
			return &chunk;
	return nullptr;
}

// LFS0: a count and the offset of 48 byte D3D11_PARAMETER_DESC records whose names are offsets into the part.
std::vector<Parameter> read_parameters(std::span<const uint8_t> chunk)
{
	std::vector<Parameter> parameters;
	const uint32_t count = load(chunk, 0), at = load(chunk, 4);
	for (uint32_t i = 0; i < count; ++i) {
		const size_t record = at + size_t(i) * 48;
		Parameter parameter;
		const uint32_t name = load(chunk, record), semantic = load(chunk, record + 4);
		parameter.name = name ? text_at(chunk, name) : std::string();
		parameter.semantic = semantic ? text_at(chunk, semantic) : std::string();
		parameter.type = load(chunk, record + 8);
		parameter.type_class = load(chunk, record + 12);
		parameter.rows = load(chunk, record + 16);
		parameter.columns = load(chunk, record + 20);
		parameter.interpolation = load(chunk, record + 24);
		parameter.flags = load(chunk, record + 28);
		parameter.first_in_register = int32_t(load(chunk, record + 32));
		parameter.first_in_component = int32_t(load(chunk, record + 36));
		parameter.first_out_register = int32_t(load(chunk, record + 40));
		parameter.first_out_component = int32_t(load(chunk, record + 44));
		parameters.push_back(parameter);
	}
	return parameters;
}

ReflectedType read_type(std::span<const uint8_t> chunk, size_t at, bool sm5, int depth)
{
	if (depth > 32)
		throw Failure{"a library type nests too deep"};
	ReflectedType type;
	const uint32_t kind = load(chunk, at), shape = load(chunk, at + 4), counts = load(chunk, at + 8), members = load(chunk, at + 12);
	type.type_class = uint16_t(kind);
	type.type = uint16_t(kind >> 16);
	type.rows = uint16_t(shape);
	type.columns = uint16_t(shape >> 16);
	type.elements = uint16_t(counts);
	if (sm5 && load(chunk, at + 32))
		type.name = text_at(chunk, load(chunk, at + 32));
	for (uint32_t i = 0; i < counts >> 16; ++i) {
		const size_t member = members + size_t(i) * 12;
		type.members.emplace_back(text_at(chunk, load(chunk, member)), read_type(chunk, load(chunk, member + 4), sm5, depth + 1));
		type.member_offsets.push_back(load(chunk, member + 8));
	}
	return type;
}

}

}
