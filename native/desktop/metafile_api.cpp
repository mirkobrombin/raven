#include "api.h"
#include "gdi.h"
#include "metafile.h"
#include "nt/api.h"

#include <algorithm>
#include <cstring>

// Metafiles as objects: the contexts that record them, the bytes they are made of and what their headers tell. The guest plays them and
// reads and writes their files (see raven-user32's metafile.c).

namespace raven {

namespace {

uint32_t field(const std::vector<uint8_t> &bytes, size_t at, size_t width = 4)
{
	uint32_t value = 0;
	if (at + width <= bytes.size())
		std::memcpy(&value, bytes.data() + at, width);
	return value;
}

bool enhanced_file(const std::vector<uint8_t> &bytes)
{
	return bytes.size() >= 88 && field(bytes, 0) == emr_header && field(bytes, 40) == 0x464d4520 && field(bytes, 4) >= 88 &&
		field(bytes, 4) <= bytes.size() && field(bytes, 48) <= bytes.size();
}

bool windows_file(const std::vector<uint8_t> &bytes)
{
	const auto kind = field(bytes, 0, 2), version = field(bytes, 4, 2);
	return bytes.size() >= 18 && (kind == 1 || kind == 2) && field(bytes, 2, 2) == 9 && (version == 0x300 || version == 0x100);
}

}

void NativeDesktop::register_metafile_api(ApiRegistry &registry)
{
	const auto guarded = [](ApiCall &call, const std::function<void()> &body) {
		try {
			body();
		} catch (const uint32_t &error) {
			call.fail(error);
		} catch (const std::bad_alloc &) {
			call.fail(8);
		}
	};
	const auto add = [this](ApiCall &call, DesktopMetafile file) {
		const auto handle = objects.add(std::move(file));
		if (!handle)
			throw uint32_t(8);
		call.ret(handle);
	};
	const auto bytes_of = [this](uint64_t handle, bool enhanced) -> const std::vector<uint8_t> & {
		const auto *file = objects.metafile(handle);
		if (!file || file->enhanced != enhanced)
			throw uint32_t(6);
		return file->bytes;
	};
	// RavenMetafileCreate(enhanced, reference context, frame, description, cookie): the context records for the device of the reference, the
	// screen without one. The description is the names of a program and of a picture, each with its zero, and another zero.
	registry.add("RavenMetafileCreate", 5, [=, this](ApiCall &call) {
		guarded(call, [&] {
			DesktopDC screen{0x10000, 0x10000};
			const auto *reference = call[1] ? std::as_const(objects).dc(call[1]) : &screen;
			if (!reference)
				throw uint32_t(6);
			const auto caps = [&](int32_t index) { return int32_t(device_caps(objects, *reference, index)); };
			const DeviceSize device{caps(8), caps(10), caps(4), caps(6)};
			std::optional<DesktopRect> frame;
			if (call[2])
				frame = DesktopRect{call.load<int32_t>(call[2]), call.load<int32_t>(call[2] + 4), call.load<int32_t>(call[2] + 8), call.load<int32_t>(call[2] + 12)};
			std::u16string description;
			for (int part = 0; call[3] && part < 2; ++part)
				description += call.wide(call[3] + description.size() * 2) + u'\0';
			if (!description.empty())
				description += u'\0';
			DesktopDC dc{0x10000, 0x10000};
			dc.recorder = std::make_shared<MetafileRecorder>(call[0] != 0, device, frame, std::move(description), call[4]);
			const auto handle = objects.add(std::move(dc));
			if (!handle)
				throw uint32_t(8);
			recording_contexts.insert(handle);
			call.ret(handle);
		});
	});
	// RavenMetafileClose(context, enhanced, cookie): the metafile its records make; the context is gone, and its cookie is given back.
	registry.add("RavenMetafileClose", 3, [=, this](ApiCall &call) {
		guarded(call, [&] {
			const auto *dc = std::as_const(objects).dc(call[0]);
			if (!dc || !dc->recorder || dc->recorder->enhanced != (call[1] != 0))
				throw uint32_t(6);
			const auto recorder = dc->recorder;
			if (call[2])
				call.store_pointer(call[2], recorder->cookie);
			add(call, {recorder->enhanced, recorder->finish()});
			objects.erase(call[0]);
			recording_contexts.erase(call[0]);
		});
	});

	// ---- the bytes ----
	for (const bool enhanced : {true, false}) {
		registry.add(enhanced ? "GetEnhMetaFileBits" : "GetMetaFileBitsEx", 3, [=](ApiCall &call) {
			guarded(call, [&] {
				const auto &bytes = bytes_of(call[0], enhanced);
				if (call[2]) {
					if (call.u32(1) < bytes.size())
						throw uint32_t(122);
					call.write(call[2], bytes);
				}
				call.ret(bytes.size());
			});
		});
		registry.add(enhanced ? "SetEnhMetaFileBits" : "SetMetaFileBitsEx", 2, [=](ApiCall &call) {
			guarded(call, [&] {
				if (!call[1] || call.u32(0) > 1U << 30)
					throw uint32_t(87);
				auto bytes = call.read(call[1], call.u32(0));
				if (enhanced ? !enhanced_file(bytes) : !windows_file(bytes))
					throw uint32_t(13);
				if (enhanced)
					bytes.resize(std::max<size_t>(field(bytes, 48), field(bytes, 4)));
				else
					bytes[0] = 1;
				add(call, {enhanced, std::move(bytes)});
			});
		});
		registry.add(enhanced ? "DeleteEnhMetaFile" : "DeleteMetaFile", 1, [=, this](ApiCall &call) {
			guarded(call, [&] {
				bytes_of(call[0], enhanced);
				call.ret(objects.erase(call[0]));
			});
