#pragma once

#include "hlsl_codegen.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Shader linking, as d3dcompiler_47 offers it through ID3D11Linker and ID3D11FunctionLinkingGraph: functions of compiled libraries
// (lib_4_0 and up) are called by a graph of nodes and put together into one program.
namespace raven::shader::link {

// D3D11_PARAMETER_DESC: a parameter of a library function, or of the input or output signature of a graph.
struct Parameter {
	std::string name, semantic;
	// D3D_SHADER_VARIABLE_TYPE, D3D_SHADER_VARIABLE_CLASS and D3D_INTERPOLATION_MODE.
	uint32_t type = 3, type_class = 1, rows = 1, columns = 4, interpolation = 0;
	// D3D_PARAMETER_FLAGS: 1 in, 2 out.
	uint32_t flags = 0;
	int32_t first_in_register = -1, first_in_component = -1, first_out_register = -1, first_out_component = -1;
};

// One function of a library: its parameters with the return value first when it has one, its program and what it binds.
struct Function {
	std::string name;
	std::vector<Parameter> parameters;
	bool returns = false;
	std::vector<uint32_t> program;
	std::vector<ReflectedBinding> bindings;
	std::vector<ReflectedBuffer> buffers;
};

// The functions of a library module, in the order its header lists them; nothing when the bytes are not one.
std::optional<std::vector<Function>> read_library(std::span<const uint8_t> blob);

// The constant buffers and bindings an RDEF chunk describes.
void read_resource_definitions(std::span<const uint8_t> chunk, std::vector<ReflectedBinding> &bindings, std::vector<ReflectedBuffer> &buffers);

// ID3D11ModuleInstance's bindings: slots of the library moved to slots of the program, and for a constant buffer the byte offset its
// contents start at in the program's. A binding by name gives the name the library's functions bind the slot by instead.
struct Binding {
	uint32_t source = 0, destination = 0, count = 1, offset = 0;
	std::string name;
};

// A module instance of a library the linker uses: the library, the namespace its functions are called by, and its bindings.
struct Instance {
	std::vector<Function> functions;
	std::string space;
	std::vector<Binding> buffers, resources, samplers;
};

// The graph's nodes are numbered 0 for the input signature, 1 for the output signature and 2 on for the calls, in the order made.
enum : int32_t { input_node = 0, output_node = 1, return_parameter = -1 };

struct Call {
	std::string space, function;
};

// A value from a parameter of one node to a parameter of a later one, the components named by swizzles when given ("xy", "w").
struct Pass {
	int32_t source = 0, source_parameter = 0;
	std::string source_swizzle;
	int32_t destination = 0, destination_parameter = 0;
	std::string destination_swizzle;
};

struct Graph {
	std::vector<Parameter> inputs, outputs;
	std::vector<Call> calls;
	std::vector<Pass> passes;
};

struct Result {
	std::vector<uint8_t> code;
	std::string messages;
	bool failed = false;
};

// The program the graph describes for a target such as "ps_4_0" or "vs_5_0", with the libraries it uses.
Result link(const Graph &graph, const std::vector<Instance> &libraries, const std::string &target);

}
