// Shader linking on a library made here: three functions of shader model 4, called by a graph and put together into a pixel shader.
#include "dxbc.h"
#include "hlsl_compile.h"
#include "link.h"
#include "sm4.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace raven::shader;

int failures = 0;

void check(bool condition, const char *what)
{
	if (!condition) {
		std::printf("FAIL: %s\n", what);
		++failures;
	}
}

std::vector<uint8_t> bytes_of(const std::vector<uint32_t> &tokens)
{
	std::vector<uint8_t> bytes(tokens.size() * 4);
	std::memcpy(bytes.data(), tokens.data(), bytes.size());
	return bytes;
}

struct Made {
	std::string name;
	std::vector<link::Parameter> parameters;
	std::vector<uint32_t> program;
	Generated reflection;
};

// LFS0: the count, the records' offset, 48 byte records, then their names.
std::vector<uint8_t> parameters_part(const std::vector<link::Parameter> &parameters)
{
	Writer out;
	std::string names;
	const size_t strings = 8 + 48 * parameters.size();
	out.u32(uint32_t(parameters.size()));
	out.u32(8);
	for (const auto &parameter : parameters) {
		out.u32(uint32_t(strings + names.size()));
		names += parameter.name + '\0';
		out.u32(0);
		for (const uint32_t value : {parameter.type, parameter.type_class, parameter.rows, parameter.columns, parameter.interpolation, parameter.flags})
			out.u32(value);
		for (const int32_t value : {parameter.first_in_register, parameter.first_in_component, parameter.first_out_register, parameter.first_out_component})
			out.u32(uint32_t(value));
	}
	out.text(names.substr(0, names.size() - 1), true);
	return out.take();
}

std::vector<uint8_t> library(const std::vector<Made> &functions)
{
	std::vector<Chunk> chunks;
	Writer header;
	std::string names;
	const size_t strings = 20 + 8 * functions.size();
	for (const uint32_t value : {1u, 0u, 0u, uint32_t(functions.size()), 20u})
		header.u32(value);
	for (const auto &function : functions) {
		header.u32(0);
		header.u32(uint32_t(strings + names.size()));
		names += function.name + '\0';
		std::vector<Chunk> parts{{{'R', 'D', 'E', 'F'}, resource_definitions(function.reflection, 0)},
			{{'L', 'F', 'S', '0'}, parameters_part(function.parameters)}, {{'S', 'H', 'D', 'R'}, bytes_of(function.program)}};
		chunks.push_back({{'L', 'I', 'B', 'F'}, container(parts)});
	}
	header.text(names.substr(0, names.size() - 1), true);
	chunks.push_back({{'L', 'I', 'B', 'H'}, header.take()});
	return container(chunks);
}

link::Parameter parameter(const char *name, uint32_t columns, uint32_t flags, int32_t in, int32_t out)
{
	link::Parameter made;
	made.name = name;
	made.columns = columns;
	made.flags = flags;
	made.first_in_register = in;
	made.first_in_component = in < 0 ? -1 : 0;
	made.first_out_register = out;
	made.first_out_component = out < 0 ? -1 : 0;
	return made;
}

}
