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

void read_resource_definitions(std::span<const uint8_t> chunk, std::vector<ReflectedBinding> &bindings, std::vector<ReflectedBuffer> &buffers)
{
	const uint32_t buffer_count = load(chunk, 0), buffers_at = load(chunk, 4), binding_count = load(chunk, 8), bindings_at = load(chunk, 12);
	// The longer layout of shader model 5, which newer compilers write for libraries of every model too, is marked after the creator.
	const bool sm5 = chunk.size() >= 32 && (!std::memcmp(chunk.data() + 28, "RD11", 4) || load(chunk, 28) == 0x25441313);
	const size_t binding_size = sm5 && load(chunk, 28) == 0x25441313 ? 40 : 32;
	for (uint32_t i = 0; i < binding_count; ++i) {
		const size_t at = bindings_at + size_t(i) * binding_size;
		ReflectedBinding binding;
		binding.name = text_at(chunk, load(chunk, at));
		binding.input_type = load(chunk, at + 4);
		binding.return_type = load(chunk, at + 8);
		binding.dimension = load(chunk, at + 12);
		binding.samples = load(chunk, at + 16);
		binding.bind_point = load(chunk, at + 20);
		binding.bind_count = load(chunk, at + 24);
		binding.flags = load(chunk, at + 28);
		bindings.push_back(binding);
	}
	for (uint32_t i = 0; i < buffer_count; ++i) {
		const size_t at = buffers_at + size_t(i) * 24;
		ReflectedBuffer buffer;
		buffer.name = text_at(chunk, load(chunk, at));
		const uint32_t variable_count = load(chunk, at + 4), variables_at = load(chunk, at + 8);
		buffer.size = load(chunk, at + 12);
		buffer.kind = load(chunk, at + 20);
		for (uint32_t k = 0; k < variable_count; ++k) {
			const size_t variable_at = variables_at + size_t(k) * (sm5 ? 40 : 24);
			ReflectedVariable variable;
			variable.name = text_at(chunk, load(chunk, variable_at));
			variable.offset = load(chunk, variable_at + 4);
			variable.size = load(chunk, variable_at + 8);
			variable.used = load(chunk, variable_at + 12) & 2;
			variable.type = read_type(chunk, load(chunk, variable_at + 16), sm5, 0);
			buffer.variables.push_back(variable);
		}
		buffers.push_back(buffer);
	}
}

std::optional<std::vector<Function>> read_library(std::span<const uint8_t> blob)
{
	try {
		const auto chunks = read_container(blob);
		const Chunk *header = find_chunk(chunks, "LIBH");
		if (!header)
			return std::nullopt;
		const uint32_t count = load(header->data, 12), table = load(header->data, 16);
		std::vector<Function> functions;
		for (const auto &chunk : chunks) {
			if (std::memcmp(chunk.tag.data(), "LIBF", 4))
				continue;
			if (functions.size() == count)
				return std::nullopt;
			Function function;
			function.name = text_at(header->data, load(header->data, table + functions.size() * 8 + 4));
			const auto parts = read_container(chunk.data);
			const Chunk *program = find_chunk(parts, "SHDR"), *parameters = find_chunk(parts, "LFS0"), *resources = find_chunk(parts, "RDEF");
			if (!program)
				program = find_chunk(parts, "SHEX");
			if (!program || !parameters || program->data.size() % 4)
				return std::nullopt;
			function.program.resize(program->data.size() / 4);
			std::memcpy(function.program.data(), program->data.data(), program->data.size());
			function.parameters = read_parameters(parameters->data);
			// The return value is the first record, named after the function and only written.
			function.returns = !function.parameters.empty() && function.parameters[0].flags == 2 && function.parameters[0].name == function.name;
			if (resources)
				read_resource_definitions(resources->data, function.bindings, function.buffers);
			functions.push_back(std::move(function));
		}
		if (functions.size() != count)
			return std::nullopt;
		return functions;
	} catch (const Failure &) {
		return std::nullopt;
	}
}

namespace {

enum : uint32_t {
	customdata = 53, opcode_mov = 54, opcode_ret = 62, opcode_retc = 63, dcl_resource = 88, dcl_constant_buffer = 89, dcl_sampler = 90,
	dcl_input = 95, dcl_input_sgv = 96, dcl_input_ps = 98, dcl_input_ps_sgv = 99, dcl_input_ps_siv = 100, dcl_output = 101,
	dcl_output_siv = 103, dcl_temps = 104, dcl_indexable_temp = 105, dcl_global_flags = 106, immediate_constant_buffer_class = 3
};

bool is_declaration(uint32_t op)
{
	return (op >= 88 && op <= 106) || (op >= 113 && op <= 120) || (op >= 143 && op <= 162) || op == 206;
}

// Where the registers of one called function go in the program: its temps, indexable temps and immediate constants after those of
// the functions before it, and its parameter registers in temps of their own.
struct Placement {
	const Function *function = nullptr;
	const Instance *instance = nullptr;
	uint32_t temps = 0, indexables = 0, constants = 0;
	std::vector<uint32_t> inputs, outputs;
};

// What the program gathers from the functions it calls.
struct Program {
	std::vector<uint32_t> body;
	uint32_t instructions = 0, temps = 0, indexables = 0;
	std::map<uint32_t, std::vector<uint32_t>> buffers, samplers, resources;
	std::vector<std::vector<uint32_t>> indexable_declarations;
	std::vector<uint32_t> constants;
	std::vector<ReflectedBinding> bindings;
	std::vector<ReflectedBuffer> reflected;
};

uint32_t bound(const std::vector<Binding> &bindings, uint32_t slot, const std::string &what, const Function &function,
	uint32_t *offset = nullptr)
{
	for (const auto &binding : bindings)
		if (slot >= binding.source && slot - binding.source < binding.count) {
			if (offset)
				*offset = binding.offset / 16;
			return binding.destination + (slot - binding.source);
		}
	throw Failure{what + " " + std::to_string(slot) + " of " + function.name + " is not bound"};
}

// Copies one operand of the function's program, with its relative indices, moving its registers where the placement says.
void copy_operand(const std::vector<uint32_t> &in, size_t &at, size_t end, std::vector<uint32_t> &out, const Placement &place)
{
	const Function &function = *place.function;
	auto next = [&]() {
		if (at >= end)
			throw Failure{function.name + " has an operand that runs past its instruction"};
		return in[at++];
	};
	const uint32_t token = next();
	const size_t token_at = out.size();
	out.push_back(token);
	for (uint32_t extended = token >> 31; extended;) {
		const uint32_t more = next();
		out.push_back(more);
		extended = more >> 31;
	}
	const uint32_t type = token >> 12 & 0xff, components = token & 3;
	if (type == sm4::immediate32 || type == 5) {
		const uint32_t count = (components == 2 ? 4 : components == 1 ? 1 : 0) * (type == 5 ? 2 : 1);
		for (uint32_t i = 0; i < count; ++i)
			out.push_back(next());
		return;
	}
	if (type != sm4::temp && type != sm4::input && type != sm4::output && type != sm4::indexable_temp && type != sm4::sampler &&
		type != sm4::resource && type != sm4::constant_buffer && type != sm4::immediate_constant_buffer && type != sm4::null_register)
		throw Failure{function.name + " uses registers of type " + std::to_string(type) + ", which a library function cannot"};
	uint32_t written = token, moved_type = type, buffer_offset = 0;
	for (uint32_t d = 0; d < (token >> 20 & 3); ++d) {
		const uint32_t shift = 22 + 3 * d, representation = token >> shift & 7;
		if (representation == 1 || representation == 4 || representation > 4)
			throw Failure{function.name + " has an index of 64 bits"};
		const bool relative = representation >= 2;
		bool absolute = representation != 2;
		uint32_t index = absolute ? next() : 0, add = 0;
		auto fixed = [&](const char *what) {
			if (relative)
				throw Failure{function.name + " indexes " + what + " by a computed value"};
		};
		if (d == 0)
			switch (type) {
			case sm4::temp: fixed("temps"), index += place.temps; break;
			case sm4::indexable_temp: fixed("indexable temps"), index += place.indexables; break;
			case sm4::input:
			case sm4::output: {
				fixed("its parameters");
				const auto &registers = type == sm4::input ? place.inputs : place.outputs;
				if (index >= registers.size())
					throw Failure{function.name + " uses a parameter register none of its parameters has"};
				index = registers[index];
				moved_type = sm4::temp;
				break;
			}
			case sm4::sampler: fixed("samplers"), index = bound(place.instance->samplers, index, "sampler", function); break;
			case sm4::resource: fixed("resources"), index = bound(place.instance->resources, index, "resource", function); break;
			case sm4::constant_buffer:
				fixed("constant buffers"), index = bound(place.instance->buffers, index, "constant buffer", function, &buffer_offset);
				break;
			case sm4::immediate_constant_buffer: add = place.constants; break;
			}
		else if (type == sm4::constant_buffer)
			add = buffer_offset;
		if (add && absolute)
			index += add;
		else if (add) {
			index = add;
			absolute = true;
			written = (written & ~(7u << shift)) | 3u << shift;
		}
		if (absolute)
			out.push_back(index);
		if (relative)
			copy_operand(in, at, end, out, place);
	}
	out[token_at] = (written & ~(0xffu << 12)) | moved_type << 12;
}

// A declaration of a slot, kept once: two functions may declare the same slot alike, and a constant buffer as large as the larger.
void keep(std::map<uint32_t, std::vector<uint32_t>> &declared, std::vector<uint32_t> declaration, const std::string &what)
{
	if (declaration.size() < 3 || (declaration[1] >> 31))
		throw Failure{"a " + what + " declaration of an unexpected form"};
	auto [found, made] = declared.try_emplace(declaration[2], declaration);
	if (made || found->second == declaration)
		return;
	if (what == "constant buffer" && declaration.size() == found->second.size() && declaration.size() >= 4) {
		found->second[3] = std::max(found->second[3], declaration[3]);
		return;
	}
	throw Failure{"two functions declare " + what + " " + std::to_string(declaration[2]) + " differently"};
}

void inline_function(const Placement &place, Program &program)
{
	const Function &function = *place.function;
	const auto &code = function.program;
	if (code.size() < 2 || code[1] > code.size() || code[1] < 2)
		throw Failure{function.name + " has no whole program"};
	const size_t length = code[1];
	for (size_t at = 2; at < length;) {
		const uint32_t token = code[at], op = token & 0x7ff;
		const size_t size = op == customdata ? (at + 1 < length ? code[at + 1] : 0) : token >> 24 & 0x7f;
		if (!size || size > length - at)
			throw Failure{function.name + " has an instruction that runs past its program"};
		const size_t end = at + size;
		auto declaration = [&]() {
			std::vector<uint32_t> copy{token};
			size_t from = at + 1;
			copy_operand(code, from, end, copy, place);
			copy.insert(copy.end(), code.begin() + ptrdiff_t(from), code.begin() + ptrdiff_t(end));
			return copy;
		};
		if (op == dcl_resource)
			keep(program.resources, declaration(), "resource");
		else if (op == dcl_sampler)
			keep(program.samplers, declaration(), "sampler");
		else if (op == dcl_constant_buffer)
			keep(program.buffers, declaration(), "constant buffer");
		else if (op == dcl_indexable_temp && size == 4)
			program.indexable_declarations.push_back({token, code[at + 1] + place.indexables, code[at + 2], code[at + 3]});
		else if (op == customdata && token >> 11 == immediate_constant_buffer_class)
			program.constants.insert(program.constants.end(), code.begin() + ptrdiff_t(at + 2), code.begin() + ptrdiff_t(end));
		else if (op == opcode_ret && end == length)
			;
		else if (op == opcode_ret || op == opcode_retc)
			throw Failure{function.name + " returns before its end"};
		else if (op == customdata || (op >= dcl_input && op <= dcl_global_flags))
			;
		else if (is_declaration(op))
			throw Failure{function.name + " declares something a library function cannot (" + std::to_string(op) + ")"};
		else {
			std::vector<uint32_t> instruction{token};
			size_t from = at + 1;
			for (uint32_t extended = token >> 31; extended && from < end; ++from) {
				instruction.push_back(code[from]);
				extended = code[from] >> 31;
			}
			while (from < end)
				copy_operand(code, from, end, instruction, place);
			if (instruction.size() > 127)
				throw Failure{function.name + " has an instruction too long to move"};
			instruction[0] = (token & ~(0x7fu << 24)) | uint32_t(instruction.size()) << 24;
			program.body.insert(program.body.end(), instruction.begin(), instruction.end());
			++program.instructions;
		}
		at = end;
	}
}

}

namespace {

// The temps and indexable temps a function declares.
void measure(const Function &function, uint32_t &temps, uint32_t &indexables)
{
	const auto &code = function.program;
	for (size_t at = 2; at < code.size() && at < code[1];) {
		const uint32_t token = code[at], op = token & 0x7ff;
		const size_t size = op == customdata ? (at + 1 < code.size() ? code[at + 1] : 0) : token >> 24 & 0x7f;
		if (!size)
			break;
		if (op == dcl_temps && at + 1 < code.size())
			temps = code[at + 1];
		if (op == dcl_indexable_temp && at + 1 < code.size())
			indexables = std::max(indexables, code[at + 1] + 1);
		at += size;
	}
}

// D3D_NAME of a system value semantic, zero for another.
uint32_t system_value(const std::string &semantic)
{
	static const std::map<std::string, uint32_t> names{{"SV_POSITION", 1}, {"SV_CLIPDISTANCE", 2}, {"SV_CULLDISTANCE", 3},
		{"SV_RENDERTARGETARRAYINDEX", 4}, {"SV_VIEWPORTARRAYINDEX", 5}, {"SV_VERTEXID", 6}, {"SV_PRIMITIVEID", 7}, {"SV_INSTANCEID", 8},
		{"SV_ISFRONTFACE", 9}, {"SV_SAMPLEINDEX", 10}, {"SV_TARGET", 64}, {"SV_DEPTH", 65}};
	std::string upper;
	for (const char c : semantic)
		upper += char(std::toupper(static_cast<unsigned char>(c)));
	if (!upper.starts_with("SV_"))
		return 0;
	const auto found = names.find(upper);
	if (found == names.end())
		throw Failure{"the system value " + semantic + " cannot be linked"};
	return found->second;
}

// A signature parameter's semantic and index: "TEXCOORD3" is TEXCOORD, 3.
SignatureElement element_of(const Parameter &parameter)
{
	SignatureElement element;
	size_t digits = parameter.semantic.size();
	while (digits && std::isdigit(static_cast<unsigned char>(parameter.semantic[digits - 1])))
		--digits;
	if (!digits)
		throw Failure{"the signature parameter " + parameter.name + " has no semantic"};
	element.semantic = parameter.semantic.substr(0, digits);
	element.semantic_index = digits < parameter.semantic.size() ? uint32_t(std::stoul(parameter.semantic.substr(digits))) : 0;
	element.system_value = system_value(element.semantic);
	// D3D_SVT_FLOAT 3, D3D_SVT_INT 2, D3D_SVT_UINT 19 and D3D_SVT_BOOL 1.
	if (parameter.type == 3)
		element.component_type = 3;
	else if (parameter.type == 2)
		element.component_type = 2;
	else if (parameter.type == 19 || parameter.type == 1)
		element.component_type = 1;
	else
		throw Failure{"the signature parameter " + parameter.name + " has a type a signature cannot carry"};
	if (!parameter.columns || parameter.columns > 4 || !parameter.rows || parameter.rows > 4)
		throw Failure{"the signature parameter " + parameter.name + " has no shape a register holds"};
	element.mask = uint8_t((1u << parameter.columns) - 1);
	return element;
}

uint32_t opcode(uint32_t op, size_t length, uint32_t controls = 0)
{
	return op | controls << 11 | uint32_t(length) << 24;
}

uint32_t mask_operand(uint32_t type, uint32_t mask)
{
	return 2 | mask << 4 | type << 12 | 1u << 20;
}

// The register of a parameter row and its first component, in the program.
struct Location {
	uint32_t type = sm4::temp, reg = 0, component = 0;
};

void emit_move(Program &program, const Location &from, const std::vector<uint32_t> &sources, const Location &to,
	const std::vector<uint32_t> &destinations)
{
	uint32_t mask = 0, swizzle = 0;
	for (size_t i = 0; i < destinations.size(); ++i) {
		const uint32_t to_component = to.component + destinations[i], from_component = from.component + sources[i];
		if (to_component > 3 || from_component > 3 || (mask >> to_component & 1))
			throw Failure{"a value is passed to components a register does not have"};
		mask |= 1u << to_component;
	}
	for (uint32_t c = 0, last = from.component + sources[0]; c < 4; ++c) {
		for (size_t i = 0; i < destinations.size(); ++i)
			if (to.component + destinations[i] == c)
				last = from.component + sources[i];
		swizzle |= last << (2 * c);
	}
	if (to.type == sm4::output_depth)
		program.body.insert(program.body.end(), {opcode(opcode_mov, 4), 1u | to.type << 12});
	else
		program.body.insert(program.body.end(), {opcode(opcode_mov, 5), mask_operand(to.type, mask), to.reg});
	program.body.insert(program.body.end(), {2u | 1u << 2 | swizzle << 4 | from.type << 12 | 1u << 20, from.reg});
	++program.instructions;
}

std::vector<uint32_t> components_of(const std::string &swizzle, uint32_t columns)
{
	std::vector<uint32_t> components;
	for (const char c : swizzle) {
		const auto at = std::string("xyzw").find(c), color = std::string("rgba").find(c);
		const size_t component = at != std::string::npos ? at : color;
		if (component == std::string::npos || component >= columns)
			throw Failure{"the swizzle " + swizzle + " names components the parameter does not have"};
		components.push_back(uint32_t(component));
	}
	if (components.empty() || components.size() > 4)
		throw Failure{"an empty or long swizzle"};
	return components;
}


// The bindings and constant buffers reflection reports, of the slots the program declares, where the instances bound them.
void reflect(const std::vector<Placement> &places, Program &program)
{
	for (const auto &place : places)
		for (const auto &binding : place.function->bindings) {
			const auto &list = binding.input_type == 0 ? place.instance->buffers : binding.input_type == 3 ? place.instance->samplers : place.instance->resources;
			const auto &declared = binding.input_type == 0 ? program.buffers : binding.input_type == 3 ? program.samplers : program.resources;
			const Binding *found = nullptr;
			for (const auto &moved : list)
				if (binding.bind_point >= moved.source && binding.bind_point - moved.source < moved.count)
					found = &moved;
			if (!found || !declared.contains(found->destination + (binding.bind_point - found->source)))
				continue;
			ReflectedBinding moved = binding;
			moved.bind_point = found->destination + (binding.bind_point - found->source);
			const auto same = std::find_if(program.bindings.begin(), program.bindings.end(), [&](const ReflectedBinding &other) {
				return other.input_type == moved.input_type && other.bind_point == moved.bind_point;
			});
			const std::string name = same == program.bindings.end() ? moved.name : same->name;
			if (same == program.bindings.end())
				program.bindings.push_back(moved);
			if (binding.input_type != 0)
				continue;
			for (const auto &buffer : place.function->buffers) {
				if (buffer.name != binding.name)
					continue;
				auto kept = std::find_if(program.reflected.begin(), program.reflected.end(), [&](const ReflectedBuffer &other) { return other.name == name; });
				if (kept == program.reflected.end()) {
					program.reflected.push_back({name, 0, buffer.kind, {}});
					kept = program.reflected.end() - 1;
				}
				for (auto variable : buffer.variables) {
					variable.offset += found->offset;
					kept->size = std::max(kept->size, buffer.size + found->offset);
					if (std::none_of(kept->variables.begin(), kept->variables.end(), [&](const ReflectedVariable &other) { return other.name == variable.name; }))
						kept->variables.push_back(variable);
				}
			}
		}
}

std::vector<uint8_t> assemble(const Graph &graph, const std::vector<Placement> &places, Program &program,
	const std::vector<SignatureElement> &inputs, const std::vector<SignatureElement> &outputs, bool pixel, uint32_t major, uint32_t minor)
{
	reflect(places, program);
	std::vector<uint32_t> tokens{(pixel ? 0u : 1u) << 16 | major << 4 | minor, 0};
	uint32_t declarations = 0;
	auto declare = [&](std::initializer_list<uint32_t> declaration) {
		tokens.insert(tokens.end(), declaration);
		++declarations;
	};
	// Refactoring allowed, as the compiler marks the programs it writes.
	declare({opcode(dcl_global_flags, 1, 1)});
	if (!program.constants.empty()) {
		declare({customdata | immediate_constant_buffer_class << 11, uint32_t(program.constants.size() + 2)});
		tokens.insert(tokens.end(), program.constants.begin(), program.constants.end());
	}
	for (const auto *declared : {&program.buffers, &program.samplers, &program.resources})
		for (const auto &[slot, declaration] : *declared) {
			tokens.insert(tokens.end(), declaration.begin(), declaration.end());
			++declarations;
		}
	size_t element = 0;
	for (const auto &parameter : graph.inputs)
		for (uint32_t r = 0; r < parameter.rows; ++r, ++element) {
			const auto &input = inputs[element];
			const uint32_t operand = mask_operand(sm4::input, input.mask), name = input.system_value;
			if (pixel && !name) {
				const uint32_t interpolation = parameter.interpolation ? parameter.interpolation : input.component_type == 3 ? 2 : 1;
				declare({opcode(dcl_input_ps, 3, interpolation), operand, input.reg});
			} else if (pixel && name >= 1 && name <= 5) {
				const uint32_t interpolation = name == 1 && parameter.interpolation <= 2 ? 4 : parameter.interpolation ? parameter.interpolation : 2;
				declare({opcode(dcl_input_ps_siv, 4, interpolation), operand, input.reg, name});
			} else if (pixel && (name == 7 || name == 9 || name == 10))
				declare({opcode(dcl_input_ps_sgv, 4), operand, input.reg, name});
			else if (!pixel && !name)
				declare({opcode(dcl_input, 3), operand, input.reg});
			else if (!pixel && (name == 6 || name == 8))
				declare({opcode(dcl_input_sgv, 4), operand, input.reg, name});
			else
				throw Failure{"the input " + parameter.semantic + " cannot be read by this stage"};
		}
	for (const auto &output : outputs) {
		const uint32_t name = output.system_value;
		if (pixel && name == 65)
			declare({opcode(dcl_output, 2), 1u | uint32_t(sm4::output_depth) << 12});
		else if (pixel || !name)
			declare({opcode(dcl_output, 3), mask_operand(sm4::output, output.mask), output.reg});
		else if (name >= 1 && name <= 5)
			declare({opcode(dcl_output_siv, 4), mask_operand(sm4::output, output.mask), output.reg, name});
		else
			throw Failure{"the output " + output.semantic + " cannot be written by this stage"};
	}
	if (program.temps)
		declare({opcode(dcl_temps, 2), program.temps});
	for (const auto &declaration : program.indexable_declarations) {
		tokens.insert(tokens.end(), declaration.begin(), declaration.end());
		++declarations;
	}
	tokens.insert(tokens.end(), program.body.begin(), program.body.end());
	tokens.push_back(opcode(opcode_ret, 1));
	tokens[1] = uint32_t(tokens.size());

	Generated generated;
	generated.stage = pixel ? Stage::pixel : Stage::vertex;
	generated.major = major;
	generated.minor = minor;
	generated.bindings = program.bindings;
	generated.buffers = program.reflected;
	std::vector<uint8_t> code(tokens.size() * 4);
	std::memcpy(code.data(), tokens.data(), code.size());
	Writer statistics;
	std::vector<uint32_t> counts(major >= 5 ? 37 : 29);
	counts[0] = program.instructions + 1;
	counts[1] = program.temps;
	counts[3] = declarations;
	for (const auto count : counts)
		statistics.u32(count);
	std::vector<Chunk> chunks;
	chunks.push_back({{'R', 'D', 'E', 'F'}, resource_definitions(generated, 0)});
	chunks.push_back({{'I', 'S', 'G', 'N'}, signature(inputs, false)});
	chunks.push_back({{'O', 'S', 'G', 'N'}, signature(outputs, false)});
	chunks.push_back({major >= 5 ? std::array<char, 4>{'S', 'H', 'E', 'X'} : std::array<char, 4>{'S', 'H', 'D', 'R'}, std::move(code)});
	chunks.push_back({{'S', 'T', 'A', 'T'}, statistics.take()});
	return container(chunks);
}

}

namespace {

// Bindings made by name take the slot the library's functions bind that name to.
std::vector<Instance> resolve_names(const std::vector<Instance> &libraries)
{
	auto resolved = libraries;
	for (auto &instance : resolved) {
		auto resolve = [&](std::vector<Binding> &bindings, auto kind, const char *what) {
			for (auto &binding : bindings) {
				if (binding.name.empty())
					continue;
				const ReflectedBinding *found = nullptr;
				for (const auto &function : instance.functions)
					for (const auto &reflected : function.bindings)
						if (!found && reflected.name == binding.name && kind(reflected.input_type))
							found = &reflected;
				if (!found)
					throw Failure{"no function of the library binds the " + std::string(what) + " " + binding.name};
				binding.source = found->bind_point;
			}
		};
		// D3D_SIT_CBUFFER 0 and D3D_SIT_SAMPLER 3; textures, texture buffers and read-only buffers are the rest a library may read.
		resolve(instance.buffers, [](uint32_t type) { return type == 0; }, "constant buffer");
		resolve(instance.samplers, [](uint32_t type) { return type == 3; }, "sampler");
		resolve(instance.resources, [](uint32_t type) { return type != 0 && type != 3; }, "resource");
	}
	return resolved;
}

}

namespace {

// One link: where the calls' registers go, the signatures, and the program made so far.
struct Linking {
	Linking(const Graph &graph, bool pixel) : graph(graph), pixel(pixel) {}

	const Graph &graph;
	bool pixel = false;
	Program program;
	std::vector<Placement> places;
	std::vector<SignatureElement> inputs, outputs;
	// The first register of each signature parameter; ~0 for depth.
	std::vector<uint32_t> input_registers, output_registers;

	void place(const std::vector<Instance> &libraries);
	void sign();
	const Parameter &parameter(int32_t node, int32_t index) const;
	void pass_into(int32_t node);
};

void Linking::place(const std::vector<Instance> &libraries)
{
	for (const auto &call : graph.calls) {
		Placement place;
		for (const auto &library : libraries)
			for (const auto &function : library.functions)
				if (!place.function && library.space == call.space && function.name == call.function)
					place.function = &function, place.instance = &library;
		if (!place.function)
			throw Failure{"no library used in the namespace '" + call.space + "' has the function " + call.function};
		uint32_t temps = 0, indexables = 0, in = 0, out = 0;
		measure(*place.function, temps, indexables);
		for (const auto &parameter : place.function->parameters) {
			if ((parameter.flags & 1) && parameter.first_in_register >= 0)
				in = std::max(in, uint32_t(parameter.first_in_register) + parameter.rows);
			if ((parameter.flags & 2) && parameter.first_out_register >= 0)
				out = std::max(out, uint32_t(parameter.first_out_register) + parameter.rows);
		}
		place.temps = program.temps;
		place.indexables = program.indexables;
		program.temps += temps;
		program.indexables += indexables;
		for (uint32_t i = 0; i < in; ++i)
			place.inputs.push_back(program.temps++);
		for (uint32_t i = 0; i < out; ++i)
			place.outputs.push_back(program.temps++);
		places.push_back(place);
	}
}

// A register a row, inputs in order; a pixel shader writes each target to the register of its index.
void Linking::sign()
{
	for (const auto &parameter : graph.inputs) {
		input_registers.push_back(uint32_t(inputs.size()));
		for (uint32_t r = 0; r < parameter.rows; ++r) {
			auto element = element_of(parameter);
			element.semantic_index += r;
			element.reg = uint32_t(inputs.size());
			element.used = element.mask;
			inputs.push_back(element);
		}
	}
	for (const auto &parameter : graph.outputs) {
		const auto first = element_of(parameter);
		const bool target_output = pixel && first.system_value == 64, depth = pixel && first.system_value == 65;
		if (pixel && !target_output && !depth)
			throw Failure{"a pixel shader writes only targets and depth, not " + parameter.semantic};
		output_registers.push_back(depth ? ~0u : target_output ? first.semantic_index : uint32_t(outputs.size()));
		for (uint32_t r = 0; r < parameter.rows; ++r) {
			auto element = first;
			element.semantic_index += r;
			element.reg = depth ? ~0u : output_registers.back() + r;
			for (const auto &other : outputs)
				if (other.reg == element.reg)
					throw Failure{"two outputs are written to one register"};
			outputs.push_back(element);
		}
	}
}

const Parameter &Linking::parameter(int32_t node, int32_t index) const
{
	if (node == input_node || node == output_node) {
		const auto &list = node == input_node ? graph.inputs : graph.outputs;
		if (index < 0 || size_t(index) >= list.size())
			throw Failure{"a value is passed to or from a signature parameter there is not"};
		return list[size_t(index)];
	}
	if (node < 2 || size_t(node - 2) >= places.size())
		throw Failure{"a value is passed to or from a node there is not"};
	const Function &function = *places[size_t(node - 2)].function;
	const size_t at = index == return_parameter ? 0 : size_t(index) + (function.returns ? 1 : 0);
	if ((index == return_parameter && !function.returns) || index < return_parameter || at >= function.parameters.size())
		throw Failure{function.name + " has no parameter " + std::to_string(index)};
	return function.parameters[at];
}

// The components a pass reads and writes: all of them when it names none.
void components(const Pass &pass, const Parameter &from, const Parameter &to, std::vector<uint32_t> &sources,
	std::vector<uint32_t> &destinations)
{
	if (pass.source_swizzle.empty() && pass.destination_swizzle.empty()) {
		if (from.columns != to.columns)
			throw Failure{"the parameters " + from.name + " and " + to.name + " have different sizes"};
		for (uint32_t c = 0; c < to.columns; ++c)
			sources.push_back(c), destinations.push_back(c);
		return;
	}
	sources = components_of(pass.source_swizzle.empty() ? std::string("xyzw", from.columns) : pass.source_swizzle, from.columns);
	destinations = components_of(pass.destination_swizzle.empty() ? std::string("xyzw", to.columns) : pass.destination_swizzle, to.columns);
	if (sources.size() != destinations.size())
		throw Failure{"the swizzles of a passed value differ in length"};
}

void Linking::pass_into(int32_t node)
{
	const int32_t calls = int32_t(places.size());
	auto rank = [&](int32_t at) { return at == input_node ? 0 : at == output_node ? calls + 1 : at - 1; };
	for (const auto &pass : graph.passes) {
		if (pass.destination != node)
			continue;
		if (rank(pass.source) >= rank(node))
			throw Failure{"a value is passed from a node to one made before it"};
		const Parameter &from = parameter(pass.source, pass.source_parameter), &to = parameter(node, pass.destination_parameter);
		if (pass.source != input_node && (!(from.flags & 2) || from.first_out_register < 0))
			throw Failure{"the parameter " + from.name + " gives no value"};
		if (node != output_node && (!(to.flags & 1) || to.first_in_register < 0))
			throw Failure{"the parameter " + to.name + " takes no value"};
		if (from.rows != to.rows)
			throw Failure{"the parameters " + from.name + " and " + to.name + " have different rows"};
		std::vector<uint32_t> sources, destinations;
		components(pass, from, to, sources, destinations);
		for (uint32_t r = 0; r < to.rows; ++r) {
			Location source, destination;
			if (pass.source == input_node)
				source = {sm4::input, input_registers[size_t(pass.source_parameter)] + r, 0};
			else
				source = {sm4::temp, places[size_t(pass.source - 2)].outputs.at(size_t(from.first_out_register) + r), uint32_t(from.first_out_component)};
			if (node == output_node && output_registers[size_t(pass.destination_parameter)] == ~0u)
				destination = {sm4::output_depth, 0, 0};
			else if (node == output_node)
				destination = {sm4::output, output_registers[size_t(pass.destination_parameter)] + r, 0};
			else
				destination = {sm4::temp, places[size_t(node - 2)].inputs.at(size_t(to.first_in_register) + r), uint32_t(to.first_in_component)};
			emit_move(program, source, sources, destination, destinations);
		}
	}
}

}

Result link(const Graph &graph, const std::vector<Instance> &libraries, const std::string &target)
{
	Result result;
	try {
		// The Direct3D 9 feature level forms are shader model 4.0 programs, as the compiler writes them.
		const bool level9 = target.size() == 16 && target.compare(2, 13, "_4_0_level_9_") == 0 && (target[15] == '1' || target[15] == '3');
		if ((target.size() != 6 && !level9) || target[2] != '_' || target[4] != '_' || (target.compare(0, 2, "ps") && target.compare(0, 2, "vs")) ||
			target[3] < '4' || target[3] > '5' || target[5] < '0' || target[5] > (target[3] == '4' ? '1' : '0'))
			throw Failure{"programs are linked for the pixel and vertex shader targets of shader models 4.0 to 5.0, not " + target};
		const auto resolved = resolve_names(libraries);
		Linking linking(graph, target[0] == 'p');
		linking.place(resolved);
		linking.sign();
		for (const auto &pass : graph.passes)
			if (pass.destination == input_node)
				throw Failure{"a value is passed to the input signature"};
		for (size_t k = 0; k < linking.places.size(); ++k) {
			linking.pass_into(int32_t(k + 2));
			linking.places[k].constants = uint32_t(linking.program.constants.size() / 4);
			inline_function(linking.places[k], linking.program);
		}
		linking.pass_into(output_node);
		result.code = assemble(graph, linking.places, linking.program, linking.inputs, linking.outputs, linking.pixel, uint32_t(target[3] - '0'),
			uint32_t(target[5] - '0'));
	} catch (const Failure &failure) {
		result.failed = true;
		result.messages = "error: " + failure.message + "\n";
	} catch (const std::out_of_range &) {
		result.failed = true;
		result.messages = "error: a value is passed to a parameter register the function does not have\n";
	}
	return result;
}

}
