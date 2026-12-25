#include "api.h"
#include "graphics/icon_file.h"
#include "nt/nls.h"

#include <array>
#include <new>
#include <stdexcept>

namespace raven {

bool NativeDesktop::extract_dispatch(std::string_view name)
{
	if (name!="PrivateExtractIconsW") return false;
	const auto args=process.api_arguments(8);
	const auto count=uint32_t(args[6]);
	uint64_t result=UINT32_MAX;
	std::vector<uint64_t> staged;
	try {
		if (!args[0]) throw uint32_t(87);
		if (uint32_t(args[7]) & ~64U) throw uint32_t(120);
		if (count>1024 || (!args[4] && args[5] && count)) throw uint32_t(120);
		std::u16string path;
		for (;;) {
			if (path.size()==32766) throw uint32_t(120);
			if (args[0]>UINT64_MAX-path.size()*2-2) throw uint32_t(87);
			const auto bytes=process.read_memory(args[0]+path.size()*2,2);
			const auto value=char16_t(uint16_t(bytes[0]) | uint16_t(bytes[1])<<8);
			if (!value) break;
			path.push_back(value);
		}
		if (path.starts_with(u".\\") || path.starts_with(u"./")) path.erase(0,2);
		if (path.empty()) throw uint32_t(87);
		auto filename=encode_utf8(path);
		for (auto &value:filename) if (value>='A' && value<='Z') value=char(value-'A'+'a');
		// The icons of a library the runtime answers for are in its component, whether it is named alone or in the system's folder.
		const auto folder=filename.find_last_of("/\\");
		const bool system=folder==filename.npos || filename.starts_with("c:\\windows\\sys");
		const auto component=system ? resources.component_file(std::string_view(filename).substr(folder+1)) : std::nullopt;
		// A name alone is a module of the program or a file of its folder first; otherwise, and with a path, it is a file.
		const auto module=!component && source && path.find_first_of(u"/\\:")==path.npos ? source(filename) : std::nullopt;
		std::optional<std::vector<uint8_t>> contents;
		if (!component && !module && read_host_file) contents=read_host_file(path);
		if (!component && !module && !contents && read_host_file && path.find_first_of(u"/\\:")==path.npos) contents=read_host_file(u"C:\\Windows\\System32\\"+path);
		if (!component && !module && !contents) throw uint32_t(2);
		const auto data=component ? *component : module ? std::span<const uint8_t>(*module) : std::span<const uint8_t>(*contents);
		if (data.empty()) throw uint32_t(1006);
		if (data.size()>128*1024*1024) throw uint32_t(120);
		std::optional<IconFile> file;
		try { file.emplace(data); }
		catch (const std::runtime_error &) { throw uint32_t(13); }
		environment.set_last_error(0);
		result=0;
		if (args[5]) {
			const std::array<uint8_t,4> invalid{255,255,255,255};process.write_memory(args[5],invalid);
		}
		if (!args[4]) {
			if (!args[5] || (data.size()>=4 && data[0]==0 && data[1]==0 && data[2]==1 && data[3]==0)) result=file->count();
		} else if (!count) {
			// ICO has one logical icon even when no output slots were requested.
			if (data.size()>=4 && data[0]==0 && data[1]==0 && data[2]==1 && data[3]==0) result=file->count();
		} else {
			const auto first=file->group(int32_t(uint32_t(args[1])));
			if (first) {
				const uint32_t cx=uint32_t(args[2]),cy=uint32_t(args[3]);
				const bool pair=(cx>>16) && (cy>>16);
				if (bool(cx>>16)!=bool(cy>>16) || (pair && (count & 1))) throw uint32_t(120);
				std::vector<uint32_t> ids;
				staged.reserve(size_t(count));ids.reserve(size_t(count));
				for (size_t group=*first;group<file->count() && staged.size()<count;++group) {
					std::optional<FileIcon> primary;
					for (unsigned part=0;part<(pair ? 2U : 1U) && staged.size()<count;++part) {
						const auto display=objects.display();
						const uint32_t width=((cx>>(part*16)) & 65535U) ? ((cx>>(part*16)) & 65535U) : display.width;
						const uint32_t height=((cy>>(part*16)) & 65535U) ? ((cy>>(part*16)) & 65535U) : display.height;
						if (width>8192 || height>8192 || uint64_t(width)*height>16*1024*1024) throw uint32_t(87);
						std::optional<FileIcon> image;
						try { image=file->image(group,width,height,display); }
						catch (const std::runtime_error &) { throw uint32_t(13); }
						if (!image) continue;
						if (!part) primary=image;
						// The pinned reference scales both packed outputs from the first selected payload.
						const auto icon=create_icon(primary ? primary->bytes : image->bytes,width,height,0);
						if (!icon) throw environment.last_error();
						staged.push_back(icon);ids.push_back(image->id);
					}
				}
				const size_t width=process.mode()==NativeMode::x86 ? 4 : 8;
				if (!staged.empty()) process.validate_write_memory(args[4],staged.size()*width);
				if (args[5] && !ids.empty()) process.validate_write_memory(args[5],ids.size()*4);
				std::vector<uint8_t> handles(staged.size()*width),identifiers(ids.size()*4);
				for (size_t i=0;i<staged.size();++i) {
					for (unsigned j=0;j<width;++j) handles[i*width+j]=uint8_t(staged[i]>>(j*8));
					for (unsigned j=0;j<4;++j) identifiers[i*4+j]=uint8_t(ids[i]>>(j*8));
				}
				if (!handles.empty()) process.write_memory(args[4],handles);
				if (args[5] && !identifiers.empty()) process.write_memory(args[5],identifiers);
				result=staged.size();staged.clear();
			}
		}
	} catch (uint32_t error) { result=UINT32_MAX;environment.set_last_error(error); }
	catch (const std::bad_alloc &) { result=UINT32_MAX;environment.set_last_error(8); }
	catch (...) { for (const auto icon:staged) objects.erase(icon);throw; }
	for (const auto icon:staged) objects.erase(icon);
	process.return_api(result);
	return true;
}

}
