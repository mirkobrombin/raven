#include "windows.h"
#include "nt/text.h"
#include <sys/mman.h>
#include <algorithm>
#include <utility>

namespace raven {

static void put(std::span<uint8_t> bytes,size_t at,uint64_t value,size_t width)
{
	for (size_t i=0;i<width;++i) bytes[at+i]=uint8_t(value>>(i*8));
}

uint64_t NativeWindows::class_info(std::string_view name,std::span<const uint64_t> args)
{
	const bool real=name=="RealGetWindowClassW" || name=="RealGetWindowClassA";
	if (name=="GetClassNameW" || name=="GetClassNameA" || real) {
		const auto *window=std::as_const(objects).window(args[0]);
		const auto foreign=window ? std::nullopt : foreign_window_traits(args[0]);
		if (!window && !foreign) throw uint32_t(1400);
		const auto count=uint32_t(args[2]); if (count<=1) throw uint32_t(122);
		std::string_view value=window ? std::string_view(objects.window_class(window->class_id)->name) : std::string_view(foreign->class_name);
		// The real class of a window whose class a program derived from a system control, with that control's procedure, is the control's.
		if (real && window)
			for (const std::string_view base : {"Button","ComboBox","ComboLBox","Edit","ListBox","MDIClient","ScrollBar","Static","#32770"})
				if (const auto *system=objects.window_class(objects.find_class(0,base));
					system && (system->style & 0x4000) && system->procedure==objects.window_class(window->class_id)->procedure) {
					value=base;
					break;
				}
		// A class registered inside an activation context keeps its plain name for the program: the version before '!' stays internal.
		if (const auto mark=value.find('!'); mark!=value.npos && value.find_first_not_of("0123456789.")==mark) value.remove_prefix(mark+1);
		// The name is kept as UTF-8: the wide calls answer it in UTF-16, the ANSI ones in the code page the desktop's ANSI calls use.
		const auto wide=from_utf8(value);
		std::vector<uint8_t> bytes;
		size_t length=0;
		if (name.ends_with('W')) {
			length=std::min(size_t(count-1),wide.size());
			bytes.resize((length+1)*2);
			for (size_t i=0;i<length;++i) { bytes[i*2]=uint8_t(wide[i]); bytes[i*2+1]=uint8_t(wide[i]>>8); }
		} else {
			const auto narrow=to_ansi(wide,system_ansi_page());
			length=std::min(size_t(count-1),narrow.size());
			bytes.assign(narrow.begin(),narrow.begin()+ptrdiff_t(length));
			bytes.push_back(0);
		}
		process.write_memory(args[1],bytes); return length;
	}
	return fill_class_info(atom(args[1],args[0]),name=="GetClassInfoExW",args);
}

uint64_t NativeWindows::kept_menu_name(const std::u16string &name)
{
	if (const auto known=menu_names.find(name); known!=menu_names.end()) return known->second;
	std::vector<uint8_t> bytes((name.size()+1)*2);
	std::copy_n(reinterpret_cast<const uint8_t *>(name.data()),name.size()*2,bytes.begin());
	const auto at=process.map_memory((bytes.size()+4095) & ~size_t(4095),PROT_READ | PROT_WRITE);
	process.write_memory(at,bytes);
	return menu_names[name]=at;
}

uint64_t NativeWindows::fill_class_info(uint16_t id,bool extended,std::span<const uint64_t> args)
{
	const auto *definition=objects.window_class(id); if (!definition) throw uint32_t(1411);
	const bool narrow=process.mode()==NativeMode::x86;
	const size_t P=narrow ? 4 : 8,shift=narrow && extended ? 4 : 0;
	const auto old=process.read_memory(args[2],narrow ? (extended ? 48 : 40) : (extended ? 80 : 72));
	std::vector<uint8_t> bytes(old.size());
	if (extended) std::copy_n(old.begin(),4,bytes.begin());
	put(bytes,extended ? 4 : 0,definition->style,4);
	put(bytes,P+shift,definition->procedure,P);
	put(bytes,2*P+shift,definition->extra.size(),4); put(bytes,2*P+4+shift,definition->window_extra,4);
	put(bytes,2*P+8+shift,args[0],P); put(bytes,3*P+8+shift,definition->icon,P); put(bytes,4*P+8+shift,definition->cursor,P);
	put(bytes,6*P+8+shift,definition->menu_name.empty() ? definition->menu_id : kept_menu_name(definition->menu_name),P);
	put(bytes,5*P+8+shift,definition->background,P); put(bytes,7*P+8+shift,args[1],P);
	process.write_memory(args[2],bytes);
	return definition->atom;
}

}
