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

	link::Instance instance;
	instance.functions = *functions;
	instance.resources = {{0, 3, 1, 0}};
	instance.samplers = {{0, 1, 1, 0}};
	instance.buffers = {{0, 2, 1, 32}};
	link::Graph graph;
	link::Parameter position = parameter("position", 4, 1, 0, -1), uv = parameter("uv", 2, 1, 0, -1), color = parameter("color", 4, 2, -1, 0);
	position.semantic = "SV_Position", uv.semantic = "TEXCOORD0", color.semantic = "SV_Target";
	graph.inputs = {position, uv};
	graph.outputs = {color};
	graph.calls = {{"", "Sample"}, {"", "Tint"}, {"", "Over"}};
	graph.passes = {{link::input_node, 1, "", 2, 0, ""}, {2, link::return_parameter, "", 4, 0, ""}, {3, link::return_parameter, "", 4, 1, ""},
		{4, link::return_parameter, "", link::output_node, 0, ""}};
	const auto linked = link::link(graph, {instance}, "ps_4_0");
	check(!linked.failed, "the graph links");
	const std::string expected = "ps_4_0\ndcl_global_flags (0x1)\ndcl_constant_buffer cb[2][3].xyzw\ndcl_sampler s1\n"
		"dcl_resource (0x3) t3, 21845\ndcl_input_ps_siv (0x4) v0.xyzw, 1\ndcl_input_ps (0x2) v1.xy\ndcl_output o0.xyzw\ndcl_temps 7\n"
		"mov r0.xy, v1.xyyy\nsample r1.xyzw, r0.xyxx, t3.xyzw, s1\nmov r2.xyzw, cb[2][2].xyzw\nmov r4.xyzw, r1.xyzw\nmov r5.xyzw, r2.xyzw\n"
		"add r3.x, -r4.w, l(0x3f800000)\nmad r6.xyzw, r3.xxxx, r5.xyzw, r4.xyzw\nmov o0.xyzw, r6.xyzw\nret\n";
	const auto text = program_text(linked.code);
	check(text == expected, "the linked program");
	if (text != expected)
		std::printf("%s", text.c_str());
	std::vector<ReflectedBinding> bindings;
	std::vector<ReflectedBuffer> buffers;
	for (const auto &chunk : read_container(linked.code))
		if (!std::memcmp(chunk.tag.data(), "RDEF", 4))
			link::read_resource_definitions(chunk.data, bindings, buffers);
	check(bindings.size() == 3 && bindings[0].name == "sampler0" && bindings[0].bind_point == 1 && bindings[1].bind_point == 3 &&
		bindings[2].name == "Tints" && bindings[2].bind_point == 2, "the program's bindings are where the instance put them");
	check(buffers.size() == 1 && buffers[0].size == 48 && buffers[0].variables[0].offset == 32, "the constant buffer starts at its offset");

	auto swizzled = graph;
	swizzled.passes.back() = {4, link::return_parameter, "w", link::output_node, 0, "y"};
	check(program_text(link::link(swizzled, {instance}, "ps_4_0").code).find("mov o0.y, r6.wwww") != std::string::npos, "a swizzled pass");
	auto unbound = instance;
	unbound.resources.clear();
	const auto missing = link::link(graph, {unbound}, "ps_4_0");
	check(missing.failed && missing.messages.find("resource 0 of Sample is not bound") != std::string::npos, "an unbound resource");
	auto named = instance;
	named.resources = {{0, 4, 1, 0, "texture0"}};
	check(program_text(link::link(graph, {named}, "ps_4_0").code).find("t4.xyzw, s1") != std::string::npos, "a resource bound by name");
	named.resources[0].name = "texture9";
	check(link::link(graph, {named}, "ps_4_0").messages.find("binds the resource texture9") != std::string::npos, "an unknown name");
	auto backwards = graph;
	backwards.passes.push_back({4, link::return_parameter, "", 2, 0, ""});
	check(link::link(backwards, {instance}, "ps_4_0").failed, "a value passed to an earlier call");
	auto elsewhere = graph;
	elsewhere.calls[1].space = "other";
	check(link::link(elsewhere, {instance}, "ps_4_0").messages.find("the function Tint") != std::string::npos, "a call into another namespace");
	check(program_text(link::link(graph, {instance}, "ps_4_0_level_9_3").code).starts_with("ps_4_0\n"), "a Direct3D 9 feature level target");
	check(link::link(graph, {instance}, "ps_2_0").failed, "a target of shader model 2");
	std::printf(failures ? "%d failed\n" : "linking passed\n", failures);
	return failures ? 1 : 0;
}
