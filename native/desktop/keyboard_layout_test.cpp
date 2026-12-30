#include "nt/providers.h"
#include <xkbcommon/xkbcommon.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

// A keyboard with two layouts: the fixture's caption says when it is ready for the keyboard and for the change to the second layout.

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

int main(int argc,char **argv)
{
	try {
		check(argc==3,"bootstrap and keyboard layout fixture required");
		std::ifstream file(argv[2],std::ios::binary | std::ios::ate); check(bool(file) && file.tellg()>0,"cannot read the keyboard layout fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short keyboard layout fixture");
		auto *context=xkb_context_new(XKB_CONTEXT_NO_FLAGS); check(context,"cannot create a keyboard context");
		xkb_rule_names names{}; names.layout="it,us";
		auto *map=xkb_keymap_new_from_names(context,&names,XKB_KEYMAP_COMPILE_NO_FLAGS); check(map,"cannot create a keymap of two layouts");
		auto *text=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1); check(text,"cannot serialize the keymap");
		const std::string keymap(text); std::free(text); xkb_keymap_unref(map); xkb_context_unref(context);
		raven::ModuleSet modules;
		auto &entry=modules.add("layouts.exe",bytes);
		uint64_t window=0;
		unsigned wanted=0,given=0;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view title,uint32_t,uint32_t,std::span<const uint8_t>) {
			window=handle; wanted=title=="layouts: next" ? 2 : title=="layouts: ready" ? 1 : wanted;
		};
		presentation.remove=[](uint64_t) {};
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (given==wanted) return events;
			if (++given==1) {
				events.push_back({window,0,0,0,raven::DesktopEventKind::keyboard_focus});
				raven::DesktopEvent layout{0,0}; layout.kind=raven::DesktopEventKind::keymap; layout.keymap=keymap;
				events.push_back(std::move(layout));
			} else events.push_back({window,0,0,uint64_t(1)<<32,raven::DesktopEventKind::modifiers});
			return events;
		};
		const auto result=entry.image.is_64 ? raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(15),{},{},presentation) :
			raven::run_native_process_x86(modules,entry,argv[1],std::chrono::seconds(15),{},presentation,{});
		std::cout<<"Keyboard layout workflow returned "<<result.value<<"\n";
		check(result.stop==raven::NativeStop::returned && !result.value,"keyboard layout workflow failed");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
