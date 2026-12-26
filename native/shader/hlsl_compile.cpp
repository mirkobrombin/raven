#include "hlsl_compile.h"

#include "d3dbc.h"
#include "dxbc.h"
#include "hlsl_codegen.h"
#include "hlsl_effect.h"
#include "hlsl_legacy.h"
#include "hlsl_parser.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <algorithm>
#include <map>
#include <unistd.h>

namespace raven::shader {

namespace {

// Strings written after the fixed part of a chunk, each once, at offsets from the chunk start.
class Strings {
public:
	explicit Strings(size_t start) : at(start) {}

	uint32_t add(const std::string &text)
	{
		if (auto found = offsets.find(text); found != offsets.end())
			return found->second;
		const uint32_t offset = uint32_t(at);
		offsets[text] = offset;
		order.push_back(text);
		at += text.size() + 1;
		return offset;
	}

	void write(Writer &out) const
	{
		for (const auto &text : order)
			out.text(text);
		out.align(4);
	}

private:
	size_t at;
	std::map<std::string, uint32_t> offsets;
	std::vector<std::string> order;
};

}

// The second mask of an element: the components read of an input, those never written of an output.
std::vector<uint8_t> signature(const std::vector<SignatureElement> &elements, bool streams, bool written)
{
	const size_t entry = streams ? 28 : 24;
	Strings names(8 + entry * elements.size());
	std::vector<uint32_t> name_offsets;
	for (const auto &element : elements)
		name_offsets.push_back(names.add(element.semantic));
	Writer out;
	out.u32(uint32_t(elements.size()));
	out.u32(8);
	for (size_t i = 0; i < elements.size(); ++i) {
		const auto &element = elements[i];
		if (streams)
			out.u32(element.stream);
		out.u32(name_offsets[i]);
		out.u32(element.semantic_index);
		out.u32(element.system_value);
		out.u32(element.component_type);
		out.u32(element.reg);
		out.u32(uint32_t(element.mask) | (written ? ~uint32_t(element.mask) & 15 : uint32_t(element.used)) << 8);
	}
	names.write(out);
	return out.take();
}

namespace {

uint32_t program_type(Stage stage)
{
	switch (stage) {
	case Stage::pixel: return 0xffff;
	case Stage::vertex: return 0xfffe;
	case Stage::geometry: return 0x4753;
	case Stage::hull: return 0x4853;
	case Stage::domain: return 0x4453;
	default: return 0x4353;
	}
}

}

// Resource definitions: constant buffers with their variables and types, the bound resources and the creator.
std::vector<uint8_t> resource_definitions(const Generated &generated, uint32_t flags)
{
	const bool sm5 = generated.major >= 5;
	const bool sm51 = sm5 && generated.minor == 1;
	const size_t header = sm5 ? 60 : 28, binding_size = sm51 ? 40 : 32, buffer_size = 24, variable_size = sm5 ? 40 : 24;
	// Fixed parts first: header, bindings, buffers, then every buffer's variables; types and strings follow.
	size_t at = header;
	const size_t bindings_at = at;
	at += binding_size * generated.bindings.size();
	const size_t buffers_at = at;
	at += buffer_size * generated.buffers.size();
	std::vector<size_t> variables_at;
	for (const auto &buffer : generated.buffers) {
		variables_at.push_back(at);
		at += variable_size * buffer.variables.size();
	}
	// Types are laid out depth first: a structure's members (12 bytes each) and their types come after it.
	Writer types;
	std::vector<std::pair<size_t, std::string>> type_names;
	std::function<uint32_t(const ReflectedType &)> put_type = [&](const ReflectedType &type) -> uint32_t {
		const size_t offset = at + types.size();
		types.u32(uint32_t(type.type_class) | uint32_t(type.type) << 16);
		types.u32(uint32_t(type.rows) | uint32_t(type.columns) << 16);
		types.u32(uint32_t(type.elements) | uint32_t(type.members.size()) << 16);
		const size_t members_field = types.size();
		types.u32(0);
		if (sm5) {
			for (int i = 0; i < 4; ++i)
				types.u32(0);
			// A lone unsigned number goes by its older name.
			type_names.emplace_back(types.size(), type.type_class == 0 && type.type == 19 ? "dword" : type.name);
			types.u32(0);
		}
		if (!type.members.empty()) {
			const size_t members_at = at + types.size();
			types.patch(members_field, uint32_t(members_at));
			std::vector<size_t> fields;
			for (size_t i = 0; i < type.members.size(); ++i) {
				type_names.emplace_back(types.size(), type.members[i].first);
				types.u32(0);
				fields.push_back(types.size());
				types.u32(0);
				types.u32(type.member_offsets[i]);
			}
			for (size_t i = 0; i < type.members.size(); ++i)
				types.patch(fields[i], put_type(type.members[i].second));
		}
		return uint32_t(offset);
	};
	std::vector<std::vector<uint32_t>> type_offsets;
	for (const auto &buffer : generated.buffers) {
		type_offsets.emplace_back();
		for (const auto &variable : buffer.variables)
			type_offsets.back().push_back(put_type(variable.type));
	}
	at += types.size();
	Writer defaults;
	std::vector<std::vector<uint32_t>> default_offsets;
	for (const auto &buffer : generated.buffers) {
		default_offsets.emplace_back();
		for (const auto &variable : buffer.variables) {
			const auto registers = default_registers(variable, false);
			default_offsets.back().push_back(registers.empty() ? 0 : uint32_t(at + defaults.size()));
			for (const uint32_t value : registers)
				defaults.u32(value);
		}
	}
	at += defaults.size();
	Strings strings(at);
	const uint32_t creator = strings.add("Raven HLSL Compiler");
	for (auto &[field, name] : type_names)
		types.patch(field, strings.add(name));

	Writer out;
	out.u32(uint32_t(generated.buffers.size()));
	out.u32(generated.buffers.empty() ? 0 : uint32_t(buffers_at));
	out.u32(uint32_t(generated.bindings.size()));
	out.u32(generated.bindings.empty() ? 0 : uint32_t(bindings_at));
	out.u32(generated.minor | generated.major << 8 | program_type(generated.stage) << 16);
	// Windows' compiler always notes that no part of the shader was moved to the processor.
	constexpr uint32_t no_preshader = 1 << 8;
	out.u32(flags | no_preshader);
	out.u32(creator);
	if (sm5) {
		// Shader model 5.1 marks its larger bindings, which add the space and range, with a different tag.
		if (sm51)
			out.u32(0x25441313);
		else
			out.bytes(std::span(reinterpret_cast<const uint8_t *>("RD11"), 4));
		for (const uint32_t value : {60u, 24u, uint32_t(binding_size), 40u, 36u, 12u, 0u})
			out.u32(value);
	}
	for (const auto &binding : generated.bindings) {
		out.u32(strings.add(binding.name));
		out.u32(binding.input_type);
		out.u32(binding.return_type);
		out.u32(binding.dimension);
		out.u32(binding.samples);
		out.u32(binding.bind_point);
		out.u32(binding.bind_count);
		out.u32(binding.flags);
		if (sm51) {
			out.u32(binding.space);
			out.u32(binding.range);
		}
	}
	for (size_t i = 0; i < generated.buffers.size(); ++i) {
		const auto &buffer = generated.buffers[i];
		out.u32(strings.add(buffer.name));
		out.u32(uint32_t(buffer.variables.size()));
		out.u32(uint32_t(variables_at[i]));
		out.u32(buffer.size);
		out.u32(0);
		out.u32(buffer.kind);
	}
	for (size_t i = 0; i < generated.buffers.size(); ++i)
		for (size_t k = 0; k < generated.buffers[i].variables.size(); ++k) {
			const auto &variable = generated.buffers[i].variables[k];
			out.u32(strings.add(variable.name));
			out.u32(variable.offset);
			out.u32(variable.size);
			out.u32(variable.used ? 2 : 0);
			out.u32(type_offsets[i][k]);
			out.u32(default_offsets[i][k]);
			if (sm5) {
				out.u32(~0u);
				out.u32(0);
				out.u32(~0u);
				out.u32(0);
			}
		}
	auto type_bytes = types.take();
	out.bytes(type_bytes);
	const auto default_bytes = defaults.take();
	out.bytes(default_bytes);
	strings.write(out);
	return out.take();
}

namespace {

std::vector<uint8_t> statistics(const std::vector<uint32_t> &program)
{
	Writer out;
	for (const auto value : sm4::statistics(program))
		out.u32(value);
	return out.take();
}

std::string message(const std::string &name, uint32_t line, const std::string &text)
{
	// A text may begin with a number of its own, as "X3025: ..."; one without a line is about the whole source.
	const bool numbered = text.size() > 6 && text[0] == 'X' && text[5] == ':';
	const std::string place = line ? (name.empty() ? std::string("memory") : name) + "(" + std::to_string(line) + ",1): " : std::string();
	return place + (numbered ? "error " : "error X3000: ") + text + "\n";
}

}

// The bytecode of a generated program: DXBC from shader model 4 on, D3D9 bytecode before; throws a GenerateError.
std::vector<uint8_t> bytecode(const Generated &generated, uint32_t flags);

CompileResult compile_source(const CompileRequest &request);

// RAVEN_DUMP_HLSL names a folder: each source that fails to compile is written there with its messages, to be compiled again alone.
CompileResult compile(const CompileRequest &request)
{
	auto result = compile_source(request);
	static const char *folder = std::getenv("RAVEN_DUMP_HLSL");
	if (folder && result.failed) {
		static std::atomic<unsigned> count;
		const auto stem = std::filesystem::path(folder) / ("failed-" + std::to_string(::getpid()) + "-" + std::to_string(count++));
		std::ofstream source(stem.string() + ".hlsl");
		for (const auto &macro : request.macros)
			source << "#define " << macro.name << ' ' << macro.value << '\n';
		source << request.source;
		std::ofstream(stem.string() + ".txt") << request.entry << ' ' << request.target << '\n' << result.messages;
	}
	return result;
}

CompileResult compile_source(const CompileRequest &request)
{
	CompileResult result;
	// The first zero ends a source, whatever its size.
	const auto preprocessed = preprocess(request.source.substr(0, request.source.find('\0')), request.name, request.macros, request.include);
	if (preprocessed.failed) {
		result.messages = preprocessed.errors;
		result.failed = true;
		return result;
	}
	auto parsed = parse(preprocessed.tokens, request.name);
	if (parsed.failed) {
		result.messages = parsed.errors;
		result.failed = true;
		return result;
	}
	try {
		if (request.target.starts_with("fx_")) {
			const auto shader = [&](const std::string &entry, const std::string &target, const std::vector<const Expr *> &uniforms, uint32_t line) {
				if (target.starts_with("fx_"))
					throw GenerateError{line, "an effect cannot compile an effect"};
				const auto generated = generate(parsed.program, entry, target, request.flags, uniforms);
				result.messages += generated.warnings;
				return bytecode(generated, request.flags);
			};
			// Pools of effects ended with version 4: a later effect is the same with the flag as without it.
			const bool child = request.child_effect && (request.target == "fx_4_0" || request.target == "fx_4_1");
			if (request.target == "fx_2_0") {
				if (parsed.program.techniques.empty()) {
					result.messages += "ID3DXEffectCompiler: There were no techniques\n";
					result.failed = true;
					return result;
				}
				result.code = effect9_binary(parsed.program, request.flags, shader);
				return result;
			}
			auto effect = effect_binary(parsed.program, request.target, request.flags, child, shader);
			// Direct3D 10 effects come in a container; the Direct3D 11 effect runtime reads fx_5_0 bytes as they are.
			if (request.target == "fx_5_0")
				result.code = std::move(effect);
			else
				result.code = container(std::vector<Chunk>{{{'F', 'X', '1', '0'}, std::move(effect)}});
			return result;
		}
		const auto generated = generate(parsed.program, request.entry, request.target, request.flags);
		result.messages = generated.warnings;
		result.code = bytecode(generated, request.flags);
	} catch (const GenerateError &error) {
		result.messages += message(request.name, error.line, error.message);
		result.code.clear();
		result.failed = true;
	}
	return result;
}

std::vector<uint8_t> bytecode(const Generated &generated, uint32_t flags)
{
	// Shader model 2 and 3 programs are D3D9 bytecode, without a container.
	if (generated.major < 4) {
		const auto program = legacy_program(generated, flags);
		std::vector<uint8_t> code(program.size() * 4);
		for (size_t i = 0; i < program.size(); ++i)
			for (int b = 0; b < 4; ++b)
				code[i * 4 + size_t(b)] = uint8_t(program[i] >> (8 * b));
		return code;
	}
	const uint32_t type = uint32_t(generated.stage);
	const auto program = sm4::encode(type << 16 | generated.major << 4 | generated.minor, generated.instructions);
	std::vector<uint8_t> tokens(program.size() * 4);
	for (size_t i = 0; i < program.size(); ++i)
		for (int b = 0; b < 4; ++b)
			tokens[i * 4 + size_t(b)] = uint8_t(program[i] >> (8 * b));
	const bool streams = generated.stage == Stage::geometry && generated.major >= 5;
	std::vector<Chunk> chunks;
	chunks.push_back({{'R', 'D', 'E', 'F'}, resource_definitions(generated, flags)});
	chunks.push_back({{'I', 'S', 'G', 'N'}, signature(generated.inputs, false, false)});
	// The patch constants a hull shader writes and a domain shader reads, after the outputs of the one and before those of the other.
	const bool patches = generated.stage == Stage::hull || generated.stage == Stage::domain;
	if (patches && generated.stage == Stage::domain)
		chunks.push_back({{'P', 'C', 'S', 'G'}, signature(generated.patch_constants, false, false)});
	chunks.push_back({streams ? std::array<char, 4>{'O', 'S', 'G', '5'} : std::array<char, 4>{'O', 'S', 'G', 'N'}, signature(generated.outputs, streams, true)});
	if (patches && generated.stage == Stage::hull)
		chunks.push_back({{'P', 'C', 'S', 'G'}, signature(generated.patch_constants, false, true)});
	// Shader model 4 has what it borrowed from model 5 in a part of the newer name.
	const bool extended = generated.major >= 5 || std::any_of(generated.bindings.begin(), generated.bindings.end(), [](const ReflectedBinding &binding) {
		return binding.input_type >= 4;
	});
	chunks.push_back({extended ? std::array<char, 4>{'S', 'H', 'E', 'X'} : std::array<char, 4>{'S', 'H', 'D', 'R'}, std::move(tokens)});
	if (generated.needs) {
		Writer needs;
		needs.u32(generated.needs);
		needs.u32(0);
		chunks.push_back({{'S', 'F', 'I', '0'}, needs.take()});
	}
	chunks.push_back({{'S', 'T', 'A', 'T'}, statistics(program)});
	return container(chunks);
}

CompileResult preprocess_text(const CompileRequest &request)
{
	CompileResult result;
	// The first zero ends a source, whatever its size.
	const auto preprocessed = preprocess(request.source.substr(0, request.source.find('\0')), request.name, request.macros, request.include);
	if (preprocessed.failed) {
		result.messages = preprocessed.errors;
		result.failed = true;
		return result;
	}
	std::string text;
	uint32_t line = preprocessed.tokens.empty() ? 0 : preprocessed.tokens[0].line;
	for (const auto &token : preprocessed.tokens) {
		if (token.kind == TokenKind::end)
			break;
		if (token.line != line) {
			text += '\n';
			line = token.line;
		} else if (!text.empty() && text.back() != '\n')
			text += ' ';
		text += token.text;
	}
	text += '\n';
	result.code.assign(text.begin(), text.end());
	return result;
}

CompileResult assemble_text(const CompileRequest &request)
{
	CompileResult result;
	// A semicolon starts a comment, which may hold what no token does.
	std::string source;
	for (size_t at = 0; at < request.source.size(); ++at) {
		if (request.source[at] == ';')
			at = std::min(request.source.find('\n', at), request.source.size());
		if (at < request.source.size())
			source += request.source[at];
	}
	const auto preprocessed = preprocess(source, request.name, request.macros, request.include);
	if (preprocessed.failed) {
		result.messages = preprocessed.errors;
		result.failed = true;
		return result;
	}
	const auto program = d3dbc::assemble(preprocessed.tokens);
	if (!program.error.empty()) {
		result.messages = request.name + "(" + std::to_string(program.line) + "): error X5000: " + program.error + "\n";
		result.failed = true;
		return result;
	}
	result.code.resize(program.tokens.size() * 4);
	std::memcpy(result.code.data(), program.tokens.data(), result.code.size());
	return result;
}

}
