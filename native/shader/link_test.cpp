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

// float4 Sample(float2 uv): texture0.Sample(sampler0, uv).
Made sample()
{
	Made made{"Sample", {parameter("Sample", 4, 2, -1, 0), parameter("uv", 2, 1, 0, -1)}, {}, {}};
	made.program = {0xfff00040, 0, 0x0300005a, 0x00106000, 0, 0x04001858, 0x00107000, 0, 0x5555, 0x0300005f, 0x00101032, 0,
		0x03000065, 0x001020f2, 0, 0x09000045, 0x001020f2, 0, 0x00101046, 0, 0x00107e46, 0, 0x00106000, 0, 0x0100003e};
	made.program[1] = uint32_t(made.program.size());
	made.reflection.bindings = {{"sampler0", 3, 0, 0, 0, 0, 1}, {"texture0", 2, 5, 4, 0xffffffff, 0, 1}};
	return made;
}

// float4 Tint(): the first value of the constant buffer Tints.
Made tint()
{
	Made made{"Tint", {parameter("Tint", 4, 2, -1, 0)}, {}, {}};
	made.program = {0xfff00040, 0, 0x04000059, 0x00208e46, 0, 1, 0x03000065, 0x001020f2, 0, 0x06000036, 0x001020f2, 0, 0x00208e46, 0, 0,
		0x0100003e};
	made.program[1] = uint32_t(made.program.size());
	made.reflection.bindings = {{"Tints", 0, 0, 0, 0, 0, 1}};
	ReflectedVariable value{"tint", 0, 16, true, {}, {}};
	value.type.type_class = 1, value.type.type = 3, value.type.rows = 1, value.type.columns = 4;
	made.reflection.buffers = {{"Tints", 16, 0, {value}}};
	return made;
}

// float4 Over(float4 top, float4 bottom): top + (1 - top.a) * bottom.
Made over()
{
	Made made{"Over", {parameter("Over", 4, 2, -1, 0), parameter("top", 4, 1, 0, -1), parameter("bottom", 4, 1, 1, -1)}, {}, {}};
	made.program = {0xfff00040, 0, 0x0300005f, 0x001010f2, 0, 0x0300005f, 0x001010f2, 1, 0x03000065, 0x001020f2, 0, 0x02000068, 1,
		0x08000000, 0x00100012, 0, 0x8010103a, 0x41, 0, 0x00004001, 0x3f800000, 0x09000032, 0x001020f2, 0, 0x00100006, 0, 0x00101e46, 1,
		0x00101e46, 0, 0x0100003e};
	made.program[1] = uint32_t(made.program.size());
	return made;
}

std::string program_text(const std::vector<uint8_t> &code)
{
	for (const auto &chunk : read_container(code))
		if (!std::memcmp(chunk.tag.data(), "SHDR", 4)) {
			std::vector<uint32_t> tokens(chunk.data.size() / 4);
			std::memcpy(tokens.data(), chunk.data.data(), chunk.data.size());
			return sm4::disassemble(tokens);
		}
	return {};
}

}

int main()
{
	const auto functions = link::read_library(library({sample(), tint(), over()}));
	check(functions && functions->size() == 3, "the library's three functions are read");
	if (!functions)
		return 1;
	const auto &first = (*functions)[0];
	check(first.name == "Sample" && first.returns && first.parameters.size() == 2 && first.parameters[1].name == "uv", "Sample's parameters");
	check(first.bindings.size() == 2 && first.bindings[1].name == "texture0" && first.bindings[1].dimension == 4, "Sample's bindings");
	check((*functions)[1].buffers.size() == 1 && (*functions)[1].buffers[0].variables[0].name == "tint", "Tint's constant buffer");
	check(!link::read_library(bytes_of({1, 2, 3})), "bytes that are not a library");
	std::printf(failures ? "%d failed\n" : "linking passed\n", failures);
	return failures ? 1 : 0;
}
