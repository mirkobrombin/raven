#include "nt/providers.h"
#include <xkbcommon/xkbcommon.h>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

// The DirectInput component reading the keyboard and the mouse: the fixture says it is ready in its caption, and the host then types A,
// holds the up arrow, moves the mouse twice, holds the left button and turns the wheel.

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

static std::vector<uint8_t> read_bytes(const char *path)
{
	std::ifstream file(path,std::ios::binary | std::ios::ate);
	check(bool(file) && file.tellg()>0 && file.tellg()<16*1024*1024,"cannot read a DirectInput fixture file");
	std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
	check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short DirectInput fixture file");
	return bytes;
}

int main(int argc,char **argv)
{
	try {
		check(argc==4,"bootstrap, DirectInput fixture and dinput8.dll required");
		auto *context=xkb_context_new(XKB_CONTEXT_NO_FLAGS); check(context,"cannot create reference keyboard context");
		xkb_rule_names names{}; names.layout="us";
		auto *map=xkb_keymap_new_from_names(context,&names,XKB_KEYMAP_COMPILE_NO_FLAGS); check(map,"cannot create reference keyboard map");
		auto *text=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1); check(text,"cannot serialize keyboard map");
		const std::string keymap(text); std::free(text); xkb_keymap_unref(map); xkb_context_unref(context);
		raven::ModuleSet modules;
		auto &entry=modules.add("dinput.exe",read_bytes(argv[2]));
		const std::string component=argv[3];
		uint64_t window=0;
		bool ready=false,injected=false;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view title,uint32_t,uint32_t,std::span<const uint8_t>) {
			window=handle; ready=title=="dinput: ready";
		};
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (ready && !injected) {
				injected=true;
				raven::DesktopEvent layout{0,0}; layout.kind=raven::DesktopEventKind::keymap; layout.keymap=keymap;
				events.push_back(std::move(layout));
				events.push_back({window,0,0,0,raven::DesktopEventKind::keyboard_focus});
				// Evdev codes: 30 is A, 103 the up arrow.
				events.push_back({window,30,1,0,raven::DesktopEventKind::key});
				events.push_back({window,30,0,0,raven::DesktopEventKind::key});
				events.push_back({window,103,1,0,raven::DesktopEventKind::key});
				events.push_back({window,0,0,0,raven::DesktopEventKind::pointer_relative,5,-3});
				events.push_back({window,0x110,1,0,raven::DesktopEventKind::pointer_button,6,7});
				events.push_back({window,120,0,0,raven::DesktopEventKind::pointer_wheel,6,7});
				events.push_back({window,0,0,0,raven::DesktopEventKind::pointer_relative,7,9});
			}
			return events;
		};
		const auto source=[&](std::string_view name) -> std::optional<raven::ModuleBytes> {
			std::string lower(name);
			for (auto &character : lower) character=char(std::tolower(static_cast<unsigned char>(character)));
			if (lower!="dinput8.dll") return std::nullopt;
			return raven::ModuleBytes(read_bytes(component.c_str()));
		};
		const auto result=entry.image.is_64 ?
			raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(10),source,{},presentation) :
			raven::run_native_process_x86(modules,entry,argv[1],std::chrono::seconds(10),{},presentation,source);
		std::cout<<"DirectInput workflow returned "<<result.value<<"\n";
		check(result.stop==raven::NativeStop::returned && !result.value && injected,"DirectInput workflow failed");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
