#include "kernel_context.h"

#include "shader/d3dbc.h"
#include "shader/dxbc.h"
#include "shader/hlsl_compile.h"
#include "shader/link.h"
#include "shader/sm4.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>

namespace raven {

namespace {

// What a request produced, kept until the component has read it.
struct ShaderResult {
	// 0 done, 1 failed with messages, 2 an include file is needed first, 3 the input lacks the part asked for,
	// 4 it is no shader or the question has no answer, 5 its checksum is wrong.
	uint32_t status = 0;
	std::vector<uint8_t> code;
	std::string messages;
	std::string include;
	uint32_t include_system = 0;
};

std::mutex shader_mutex;
std::map<uint32_t, ShaderResult> shader_results;
uint32_t next_shader_result = 1;

// Requests are words and length-prefixed byte strings, as raven-d3dcompiler writes them.
class Reader {
public:
	explicit Reader(const std::vector<uint8_t> &bytes) : bytes(bytes) {}

	uint32_t u32()
	{
		if (bytes.size() - at < 4)
			throw std::runtime_error("short shader request");
		uint32_t value;
		std::memcpy(&value, bytes.data() + at, 4);
		at += 4;
		return value;
	}

	std::string text()
	{
		const uint32_t size = u32();
		if (bytes.size() - at < size)
			throw std::runtime_error("short shader request");
		std::string value(reinterpret_cast<const char *>(bytes.data() + at), size);
		at += size;
		return value;
	}

private:
	const std::vector<uint8_t> &bytes;
	size_t at = 0;
};

enum class Mode : uint32_t { compile = 0, preprocess = 1, part = 2, strip = 3, set_part = 4, disassemble = 5, link = 6, library = 7, assemble = 8, check = 9 };

bool tag_is(const shader::Chunk &chunk, const char *tag) { return std::memcmp(chunk.tag.data(), tag, 4) == 0; }

std::vector<uint8_t> bytes_of(const std::string &text) { return std::vector<uint8_t>(text.begin(), text.end()); }

// The answers about containers: a part that is not there, bytes that are no container or a question nobody answers, and a wrong checksum.
constexpr uint32_t absent = 3, refused = 4, unsound = 5;

// D3D_BLOB_PART: the signatures come back as containers of their own, the other parts as their bytes.
void blob_part(const std::vector<shader::Chunk> &chunks, uint32_t part, ShaderResult &result)
{
	// Each list holds the names one part goes by; every list of a kind has to be found.
	using Names = std::vector<const char *>;
	static const Names input{"ISGN", "ISG1"}, output{"OSGN", "OSG5", "OSG1"}, patch{"PCSG", "PSG1"};
	static const std::vector<std::vector<Names>> kinds{{input}, {output}, {input, output}, {patch}, {input, output, patch}, {{"SDBG", "SPDB"}}, {{"Aon9"}}, {{"XNAP"}},
		{{"XNAS"}}, {{"SPDB"}}, {{"PRIV"}}, {{"RTS0"}}, {{"ILDN"}}};
	if (part >= kinds.size()) {
		// The test forms compilers for other machines add.
		result.status = part >= 0x8000 && part <= 0x8003 ? absent : refused;
		return;
	}
	// The first chunk of each name counts, in the order of the lists: the signatures come before the one of the patch.
	std::vector<size_t> picked;
	for (const auto &names : kinds[part]) {
		const auto found = std::find_if(chunks.begin(), chunks.end(), [&](const shader::Chunk &chunk) {
			return std::any_of(names.begin(), names.end(), [&](const char *name) { return tag_is(chunk, name); });
		});
		if (found == chunks.end()) {
			result.status = absent;
			return;
		}
		picked.push_back(size_t(found - chunks.begin()));
	}
	std::vector<shader::Chunk> parts;
	for (const auto at : picked)
		parts.push_back(chunks[at]);
	if (part <= 4)
		result.code = shader::container(parts);
	else
		result.code = parts[0].data;
}

shader::link::Parameter read_parameter(Reader &in)
{
	shader::link::Parameter parameter;
	parameter.name = in.text();
	parameter.semantic = in.text();
	for (auto *value : {&parameter.type, &parameter.type_class, &parameter.rows, &parameter.columns, &parameter.interpolation, &parameter.flags})
		*value = in.u32();
	for (auto *value : {&parameter.first_in_register, &parameter.first_in_component, &parameter.first_out_register, &parameter.first_out_component})
		*value = int32_t(in.u32());
	return parameter;
}

template <typename Item, typename Read> std::vector<Item> read_list(Reader &in, Read read)
{
	std::vector<Item> items(in.u32());
	for (auto &item : items)
		item = read(in);
	return items;
}

// The target, the libraries with their namespaces and bindings, then the graph, as raven-d3dcompiler's linker writes them.
void link_program(Reader &in, ShaderResult &result)
{
	namespace link = shader::link;
	const std::string target = in.text();
	auto read_binding = [](Reader &from) {
		link::Binding binding;
		binding.source = from.u32();
		binding.name = from.text();
		binding.destination = from.u32();
		binding.count = from.u32();
		binding.offset = from.u32();
		return binding;
	};
	std::vector<link::Instance> instances(in.u32());
	for (auto &instance : instances) {
		const auto blob = bytes_of(in.text());
		auto functions = link::read_library(blob);
		if (!functions)
			throw std::runtime_error("a library that is not one");
		instance.functions = std::move(*functions);
		instance.space = in.text();
		instance.buffers = read_list<link::Binding>(in, read_binding);
		instance.resources = read_list<link::Binding>(in, read_binding);
		instance.samplers = read_list<link::Binding>(in, read_binding);
	}
	link::Graph graph;
	graph.inputs = read_list<link::Parameter>(in, read_parameter);
	graph.outputs = read_list<link::Parameter>(in, read_parameter);
	graph.calls = read_list<link::Call>(in, [](Reader &from) {
		link::Call call;
		call.space = from.text();
		call.function = from.text();
		return call;
	});
	graph.passes = read_list<link::Pass>(in, [](Reader &from) {
		link::Pass pass;
		pass.source = int32_t(from.u32());
		pass.source_parameter = int32_t(from.u32());
		pass.source_swizzle = from.text();
		pass.destination = int32_t(from.u32());
		pass.destination_parameter = int32_t(from.u32());
		pass.destination_swizzle = from.text();
		return pass;
	});
	auto linked = link::link(graph, instances, target);
	result.status = linked.failed ? 1 : 0;
	result.code = std::move(linked.code);
	result.messages = std::move(linked.messages);
}

ShaderResult serve(const std::vector<uint8_t> &bytes)
{
	ShaderResult result;
	Reader in(bytes);
	const auto mode = Mode(in.u32());
	if (mode == Mode::compile || mode == Mode::preprocess || mode == Mode::assemble) {
		shader::CompileRequest request;
		request.flags = in.u32();
		// D3DCOMPILE_EFFECT_CHILD_EFFECT.
		request.child_effect = in.u32() & 1;
		request.source = in.text();
		request.name = in.text();
		request.entry = in.text();
		request.target = in.text();
		for (uint32_t count = in.u32(); count; --count) {
			shader::Macro macro;
			macro.name = in.text();
			macro.value = in.text();
			request.macros.push_back(macro);
		}
		std::map<std::string, std::string> files;
		for (uint32_t count = in.u32(); count; --count) {
			auto name = in.text();
			files[name] = in.text();
		}
		// An include the component has not read yet stops the compile; the component opens it and asks again with it attached.
		request.include = [&](const std::string &name, bool system) -> std::optional<std::string> {
			if (const auto found = files.find(name); found != files.end())
				return found->second;
			if (result.include.empty()) {
				result.include = name;
				result.include_system = system ? 1 : 0;
			}
			return std::nullopt;
		};
		if (mode == Mode::preprocess) {
			const auto text = shader::preprocess_text(request);
			if (!result.include.empty())
				result.status = 2;
			else if (text.failed) {
				result.status = 1;
				result.messages = text.messages;
			} else
				result.code = text.code;
			return result;
		}
		auto compiled = mode == Mode::assemble ? shader::assemble_text(request) : shader::compile(request);
		if (!result.include.empty()) {
			result.status = 2;
			return result;
		}
		result.status = compiled.failed ? 1 : 0;
		result.code = std::move(compiled.code);
		result.messages = std::move(compiled.messages);
		return result;
	}
	if (mode == Mode::link) {
		link_program(in, result);
		return result;
	}
	const auto blob = bytes_of(in.text());
	if (mode == Mode::library) {
		result.status = shader::link::read_library(blob) ? 0 : 3;
		return result;
	}
	// Shader model 1 to 3 programs are bare tokens, not containers; only their listing is asked of them.
	if (mode == Mode::disassemble && blob.size() >= 4 && blob.size() % 4 == 0) {
		std::vector<uint32_t> tokens(blob.size() / 4);
		std::memcpy(tokens.data(), blob.data(), blob.size());
		if (shader::d3dbc::is_program(tokens)) {
			result.code = bytes_of(shader::d3dbc::disassemble(tokens));
			return result;
		}
	}
	auto chunks = shader::read_container(blob);
	if (chunks.empty()) {
		result.status = refused;
		return result;
	}
	if (const auto sum = shader::container_checksum(blob); std::memcmp(blob.data() + 4, sum.data(), sizeof sum)) {
		result.status = unsound;
		return result;
	}
	switch (mode) {
	case Mode::check:
		break;
	case Mode::part:
		blob_part(chunks, in.u32(), result);
		break;
	case Mode::strip: {
		// D3DCOMPILER_STRIP_FLAGS: reflection 1, debug information 2, test blobs 4, private data 8, root signature 16.
		const uint32_t flags = in.u32();
		std::erase_if(chunks, [flags](const shader::Chunk &chunk) {
			return ((flags & 1) && (tag_is(chunk, "RDEF") || tag_is(chunk, "STAT"))) ||
				((flags & 2) && (tag_is(chunk, "SDBG") || tag_is(chunk, "SPDB") || tag_is(chunk, "ILDB") || tag_is(chunk, "ILDN"))) ||
				((flags & 8) && tag_is(chunk, "PRIV")) || ((flags & 16) && tag_is(chunk, "RTS0"));
		});
		result.code = shader::container(chunks);
		break;
	}
	case Mode::set_part: {
		// Private data and the debugger's name of the shader may be set, as on Windows.
		const uint32_t part = in.u32();
		const auto data = bytes_of(in.text());
		const char *const tag = part == 10 ? "PRIV" : part == 12 ? "ILDN" : nullptr;
		if (!tag || data.empty()) {
			result.status = refused;
			break;
		}
		std::erase_if(chunks, [tag](const shader::Chunk &chunk) { return tag_is(chunk, tag); });
		shader::Chunk added;
		std::memcpy(added.tag.data(), tag, 4);
		added.data = data;
		chunks.push_back(std::move(added));
		result.code = shader::container(chunks);
		break;
	}
	case Mode::disassemble: {
		for (const auto &chunk : chunks)
			if (tag_is(chunk, "SHDR") || tag_is(chunk, "SHEX")) {
				std::vector<uint32_t> tokens(chunk.data.size() / 4);
				std::memcpy(tokens.data(), chunk.data.data(), tokens.size() * 4);
				result.code = bytes_of(shader::sm4::disassemble(tokens));
				return result;
			}
		result.status = 3;
		break;
	}
	default:
		result.status = 3;
		break;
	}
	return result;
}

}

void register_shader_service(ApiRegistry &registry, KernelContext &)
{
	// Runs one request and returns the handle its result is read through, or 0 when the request is malformed.
	registry.add("RavenShaderRequest", 2, [](ApiCall &call) {
		ShaderResult result;
		try {
			result = serve(call.read(call[0], call.u32(1)));
		} catch (const std::exception &) {
			call.ret(0);
			return;
		}
		std::lock_guard lock(shader_mutex);
		const uint32_t handle = next_shader_result++;
		shader_results[handle] = std::move(result);
		call.ret(handle);
	});
	// Part 0 is the code, 1 the messages, 2 the name of the include needed, 3 two words: the status and whether that include is a system one.
	// Returns the part's size and copies it when the buffer can hold it.
	registry.add("RavenShaderResult", 4, [](ApiCall &call) {
		std::lock_guard lock(shader_mutex);
		const auto found = shader_results.find(call.u32(0));
		if (found == shader_results.end()) {
			call.ret(0);
			return;
		}
		const auto &result = found->second;
		std::vector<uint8_t> part;
		switch (call.u32(1)) {
		case 0:
			part = result.code;
			break;
		case 1:
			part = bytes_of(result.messages);
			break;
		case 2:
			part = bytes_of(result.include);
			break;
		default:
			part.resize(8);
			std::memcpy(part.data(), &result.status, 4);
			std::memcpy(part.data() + 4, &result.include_system, 4);
			break;
		}
		if (call[2] && call.u32(3) >= part.size() && !part.empty())
			call.write(call[2], part);
		call.ret(uint32_t(part.size()));
	});
	registry.add("RavenShaderRelease", 1, [](ApiCall &call) {
		std::lock_guard lock(shader_mutex);
		shader_results.erase(call.u32(0));
	});
}

}
