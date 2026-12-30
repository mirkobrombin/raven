#include "opencl.h"

#include <algorithm>

namespace raven::opencl {

namespace {

// The properties of a context: names and values as wide as a pointer, up to a zero. The host has none for a device of Direct3D.
std::vector<uint64_t> context_properties(Parameters &given, uint64_t list, Shared &with)
{
	constexpr uint64_t platform = 0x1084, device_10 = 0x4014, device_11 = 0x401d;
	std::vector<uint64_t> properties;
	for (uint64_t place = list; place && properties.size() < 32; place += 2 * given.width) {
		const auto name = given.call.load_pointer(place);
		if (name == device_10 || name == device_11) {
			const auto device = given.call.load_pointer(place + given.width);
			if (device && with.resource)
				given.refuse(invalid_operation);
			if (device)
				with = {device, 0, name == device_10 ? 10U : 11U};
			continue;
		}
		properties.push_back(name);
		if (!name)
			break;
		auto value = given.call.load_pointer(place + given.width);
		if (name == platform) {
			const auto host = given.state.handles.take(value, Kind::platform);
			if (!host)
				given.refuse(invalid_platform);
			value = host.value_or(0);
		} else if (name != 0x1085) {
			// Contexts shared with the drawing libraries of Windows.
			given.refuse(invalid_operation);
		}
		properties.push_back(value);
	}
	return properties;
}

// The function a program gives a context hears of nothing, as the host tells of errors on threads of its own.
void create_context(Parameters &given)
{
	const auto list = given.pointer();
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	given.pointer();
	given.pointer();
	const auto error_at = given.pointer();
	Shared with;
	const auto properties = context_properties(given, list, with);
	int32_t error = given.refused;
	const auto context = error ? 0 : given.state.library.make("clCreateContext", error, list ? at(properties.data()) : 0, count, at(devices.data()), 0, 0);
	made_context(given, context, with, error_at, error);
}

void create_context_from_type(Parameters &given)
{
	const auto list = given.pointer();
	const auto type = given.wide();
	given.pointer();
	given.pointer();
	const auto error_at = given.pointer();
	Shared with;
	const auto properties = context_properties(given, list, with);
	int32_t error = given.refused;
	const auto context = error ? 0 : given.state.library.make("clCreateContextFromType", error, list ? at(properties.data()) : 0, type, 0, 0);
	made_context(given, context, with, error_at, error);
}

void create_from_source(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto count = given.number();
	const auto strings = given.pointer(), lengths = given.pointer(), error_at = given.pointer();
	std::string text;
	if (!count || !strings)
		given.refuse(invalid_value);
	for (uint32_t index = 0; !given.refused && index < count; ++index) {
		const auto part = given.call.load_pointer(strings + index * given.width);
		const auto length = lengths ? given.call.load_pointer(lengths + index * given.width) : 0;
		if (!part) {
			given.refuse(invalid_value);
		} else if (length) {
			const auto bytes = given.call.read(part, length);
			text.append(bytes.begin(), bytes.end());
		} else {
			text += given.call.narrow(part, size_t(1) << 26);
		}
	}
	int32_t error = given.refused;
	const char *const start = text.data();
	const uint64_t size = text.size();
	const auto program = error ? 0 : given.state.library.make("clCreateProgramWithSource", error, context, 1, at(&start), at(&size));
	given.made(program, Kind::program, error_at, error);
}

void create_from_binaries(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	const auto lengths = given.sizes(count);
	const auto list = given.pointer(), status_at = given.pointer(), error_at = given.pointer();
	std::vector<std::vector<uint8_t>> binaries;
	std::vector<uint64_t> places;
	if (!list || lengths.size() != count)
		given.refuse(invalid_value);
	for (uint32_t index = 0; !given.refused && index < count; ++index) {
		const auto address = given.call.load_pointer(list + index * given.width);
		if (!address || !lengths[index])
			given.refuse(invalid_value);
		else
			binaries.push_back(given.call.read(address, lengths[index]));
	}
	for (const auto &binary : binaries)
		places.push_back(at(binary.data()));
	std::vector<int32_t> loaded(count);
	int32_t error = given.refused;
	const auto program = error ? 0 : given.state.library.make("clCreateProgramWithBinary", error, context, count, at(devices.data()), at(lengths.data()), at(places.data()),
		at(loaded.data()));
	if (status_at && !given.refused)
		for (uint32_t index = 0; index < count; ++index)
			given.call.store<int32_t>(status_at + index * 4, loaded[index]);
	given.made(program, Kind::program, error_at, error);
}

void create_from_il(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto code = given.pointer(), size = given.size(), error_at = given.pointer();
	if (!code || !size)
		given.refuse(invalid_value);
	int32_t error = given.refused;
	const auto bytes = error ? std::vector<uint8_t>() : given.call.read(code, size);
	const auto program = error ? 0 : given.state.library.make("clCreateProgramWithIL", error, context, at(bytes.data()), size);
	given.made(program, Kind::program, error_at, error);
}

void create_built_in(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	const auto names = given.pointer(), error_at = given.pointer();
	const auto text = names ? given.call.narrow(names) : std::string();
	int32_t error = given.refused;
	const auto program = error ? 0 : given.state.library.make("clCreateProgramWithBuiltInKernels", error, context, count, at(devices.data()), names ? at(text.c_str()) : 0);
	given.made(program, Kind::program, error_at, error);
}

// The program's function hears of a building when it is over, before the call returns.
void tell_built(Parameters &given, uint64_t function, uint64_t program, uint64_t user)
{
	const auto before = given.call.result;
	if (!function)
		return;
	const uint64_t arguments[] = {program, user};
	if (const auto result = given.state.context.call(function, arguments); result.stop != NativeStop::returned)
		throw result;
	given.call.ret(before);
}

void build(Parameters &given, bool compile)
{
	const auto guest_program = given.call[0];
	const auto program = given.object(Kind::program);
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	const auto options = given.pointer();
	const auto headers = compile ? given.number() : 0;
	const auto parts = compile ? given.objects(headers, Kind::program, invalid_value) : std::vector<uint64_t>();
	const auto names_at = compile ? given.pointer() : 0;
	const auto function = given.pointer(), user = given.pointer();
	if (headers && !names_at)
		given.refuse(invalid_value);
	if (given.refused)
		return given.done(given.refused);
	const auto text = options ? given.call.narrow(options) : std::string();
	std::vector<std::string> names;
	std::vector<uint64_t> places;
	for (uint32_t index = 0; index < headers; ++index)
		names.push_back(given.call.narrow(given.call.load_pointer(names_at + index * given.width)));
	for (const auto &name : names)
		places.push_back(at(name.c_str()));
	const auto &library = given.state.library;
	const auto list = devices.empty() ? 0 : at(devices.data()), text_at = options ? at(text.c_str()) : 0;
	const auto error = given.state.aside([&] {
		return compile ? library.status("clCompileProgram", program, count, list, text_at, headers, headers ? at(parts.data()) : 0, headers ? at(places.data()) : 0, 0, 0)
			: library.status("clBuildProgram", program, count, list, text_at, 0, 0);
	});
	given.done(error);
	tell_built(given, function, guest_program, user);
}

void link(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	const auto options = given.pointer();
	const auto parts_count = given.number();
	const auto parts = given.objects(parts_count, Kind::program, invalid_value);
	const auto function = given.pointer(), user = given.pointer(), error_at = given.pointer();
	const auto text = options ? given.call.narrow(options) : std::string();
	int32_t error = given.refused;
	uint64_t program = 0;
	if (!error)
		given.state.aside([&] {
			program = given.state.library.make("clLinkProgram", error, context, count, devices.empty() ? 0 : at(devices.data()), options ? at(text.c_str()) : 0, parts_count,
				at(parts.data()), 0, 0);
			return 0;
		});
	// A program that could not be linked is given all the same, for its log.
	const auto number = given.state.handles.give(program, Kind::program);
	given.store_error(error_at, error);
	given.call.ret(number);
	if (number)
		tell_built(given, function, number, user);
}

void create_kernel(Parameters &given)
{
	const auto program = given.object(Kind::program);
	const auto name = given.pointer(), error_at = given.pointer();
	if (!name)
		given.refuse(invalid_value);
	const auto text = name ? given.call.narrow(name) : std::string();
	int32_t error = given.refused;
	const auto kernel = error ? 0 : given.state.library.make("clCreateKernel", error, program, at(text.c_str()));
	given.made(kernel, Kind::kernel, error_at, error);
}

void create_kernels(Parameters &given)
{
	const auto program = given.object(Kind::program);
	const auto room = given.number();
	const auto list = given.pointer(), count = given.pointer();
	std::vector<uint64_t> kernels(list ? room : 0);
	uint32_t found = 0;
	if (given.refused)
		return given.done(given.refused);
	const auto error = given.state.library.status("clCreateKernelsInProgram", program, kernels.size(), kernels.empty() ? 0 : at(kernels.data()), at(&found));
	for (size_t index = 0; !error && index < std::min<size_t>(found, kernels.size()); ++index)
		given.store_object(list + index * given.width, kernels[index], Kind::kernel);
	if (!error && count)
		given.call.store<uint32_t>(count, found);
	given.done(error);
}

// A value goes as it is, unless it is as wide as a pointer and the number of an object kernels take.
void set_argument(Parameters &given)
{
	const auto kernel = given.object(Kind::kernel);
	const auto index = given.number();
	const auto size = given.size(), value = given.pointer();
	const auto &library = given.state.library;
	if (given.refused)
		return given.done(given.refused);
	if (!value)
		return given.done(library.status("clSetKernelArg", kernel, index, size, 0));
	const auto bytes = given.call.read(value, size);
	if (size == given.width) {
		uint64_t number = 0;
		std::copy(bytes.begin(), bytes.end(), reinterpret_cast<uint8_t *>(&number));
		if (const auto object = given.state.handles.take_argument(number))
			return given.done(library.status("clSetKernelArg", kernel, index, sizeof *object, at(&*object)));
	}
	auto error = library.status("clSetKernelArg", kernel, index, size, at(bytes.data()));
	// No object at all is as wide as a pointer of the host.
	const uint64_t nothing = 0;
	if (error == invalid_argument_size && size == given.width && std::all_of(bytes.begin(), bytes.end(), [](uint8_t byte) { return !byte; }))
		error = library.status("clSetKernelArg", kernel, index, sizeof nothing, at(&nothing));
	given.done(error);
}

}

void add_programs(const Adder &add)
{
	add("clCreateContext", 6, 0, create_context);
	add("clCreateContextFromType", 5, 1, create_context_from_type);
	add("clCreateProgramWithSource", 5, 0, create_from_source);
	add("clCreateProgramWithBinary", 7, 0, create_from_binaries);
	add("clCreateProgramWithIL", 4, 0, create_from_il);
	add("clCreateProgramWithBuiltInKernels", 5, 0, create_built_in);
	add("clBuildProgram", 6, 0, [](Parameters &given) { build(given, false); });
	add("clCompileProgram", 9, 0, [](Parameters &given) { build(given, true); });
	add("clLinkProgram", 9, 0, link);
	add("clCreateKernel", 3, 0, create_kernel);
	add("clCreateKernelsInProgram", 4, 0, create_kernels);
	add("clCloneKernel", 2, 0, [](Parameters &given) {
		const auto kernel = given.object(Kind::kernel);
		const auto error_at = given.pointer();
		int32_t error = given.refused;
		const auto copy = error ? 0 : given.state.library.make("clCloneKernel", error, kernel);
		given.made(copy, Kind::kernel, error_at, error);
	});
	add("clSetKernelArg", 4, 0, set_argument);
	add("clSetProgramSpecializationConstant", 4, 0, [](Parameters &given) {
		const auto program = given.object(Kind::program);
		const auto constant = given.number();
		const auto size = given.size(), value = given.pointer();
		if (!value || size > 128)
			given.refuse(invalid_value);
		const auto bytes = given.refused ? std::vector<uint8_t>() : given.call.read(value, size);
		given.done(given.refused ? given.refused : given.state.library.status("clSetProgramSpecializationConstant", program, constant, size, at(bytes.data())));
	});
	add("clUnloadCompiler", 0, 0, [](Parameters &given) { given.done(success); });
	add("clUnloadPlatformCompiler", 1, 0, [](Parameters &given) {
		const auto platform = given.object(Kind::platform);
		given.done(given.refused ? given.refused : given.state.library.status("clUnloadPlatformCompiler", platform));
	});
}

}

namespace raven {

void register_opencl_api(ApiRegistry &registry, KernelContext &context)
{
	using namespace opencl;
	const Adder add(registry, std::make_shared<State>(context));
	add_questions(add);
	add_memory(add);
	add_commands(add);
	add_programs(add);
	add_sharing(add);
	// Functions asked for by name are those the library has.
	const auto by_name = [&registry, &context](Parameters &given, uint64_t name) {
		const auto text = name ? given.call.narrow(name) : std::string();
		if (shares_by_name(text))
			return given.call.ret(given.state.sharing.find(context.process, context.modules, context.call, text));
		given.call.ret(text.starts_with("cl") && registry.has(text) ? context.modules.resolve(PEImport{"opencl.dll", text, 0, false, 0}) : 0);
	};
	add("clGetExtensionFunctionAddress", 1, 0, [by_name](Parameters &given) { by_name(given, given.pointer()); });
	add("clGetExtensionFunctionAddressForPlatform", 2, 0, [by_name](Parameters &given) {
		given.object(Kind::platform);
		by_name(given, given.pointer());
	});
	// Memory shared by address, the program's own functions as commands, pipes, and objects of the drawing libraries of Windows, none of
	// which the devices are said to have.
	static constexpr std::pair<std::string_view, uint32_t> refused[]{{"clEnqueueNativeKernel", 10}, {"clEnqueueSVMFree", 8}, {"clEnqueueSVMMap", 9},
		{"clEnqueueSVMMemFill", 8}, {"clEnqueueSVMMemcpy", 8}, {"clEnqueueSVMMigrateMem", 9}, {"clEnqueueSVMUnmap", 5}, {"clSetKernelArgSVMPointer", 3},
		{"clSetKernelExecInfo", 4}, {"clSetMemObjectDestructorCallback", 3}, {"clSetProgramReleaseCallback", 3},
		{"clSetContextDestructorCallback", 3}, {"clSetDefaultDeviceCommandQueue", 3}, {"clEnqueueAcquireGLObjects", 6}, {"clEnqueueReleaseGLObjects", 6},
		{"clGetGLObjectInfo", 3}, {"clGetGLTextureInfo", 5}, {"clSetCommandQueueProperty", 5}};
	for (const auto &[name, words] : refused)
		add(name, words, 0, [](Parameters &given) { given.done(invalid_operation); });
	add("clSVMAlloc", 4, 1, [](Parameters &given) { given.call.ret(0); });
	add("clSVMFree", 2, 0, [](Parameters &given) { given.call.ret(0); });
	// The error comes last: after a context, flags and what each names.
	static constexpr std::pair<std::string_view, uint32_t> none_made[]{{"clCreateFromGLBuffer", 4}, {"clCreateFromGLRenderbuffer", 4}, {"clCreateFromGLTexture", 6},
		{"clCreateFromGLTexture2D", 6}, {"clCreateFromGLTexture3D", 6}, {"clCreatePipe", 6}};
	for (const auto &[name, parameters] : none_made)
		add(name, parameters, 1, [parameters](Parameters &given) {
			given.store_error(given.call[parameters - 1 + (given.width == 4 ? 1 : 0)], invalid_operation);
			given.call.ret(0);
		});
}

}
