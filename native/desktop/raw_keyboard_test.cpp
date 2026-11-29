#include "nt/providers.h"
#include <xkbcommon/xkbcommon.h>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

// Types Enter and the right arrow (evdev codes 28 and 106) under a US keymap into the raw-keyboard fixture once its title says it
// registered the keyboard, and requires the fixture to read them from WM_INPUT.
int main(int argc,char **argv)
{
	try {
		check(argc==3,"bootstrap and raw-keyboard fixture required");
		std::ifstream file(argv[2],std::ios::binary | std::ios::ate);
		check(bool(file) && file.tellg()>0 && file.tellg()<1024*1024,"invalid raw-keyboard fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short raw-keyboard fixture");
		auto *context=xkb_context_new(XKB_CONTEXT_NO_FLAGS); check(context,"cannot create reference keyboard context");
		xkb_rule_names names{}; names.layout="us";
		auto *map=xkb_keymap_new_from_names(context,&names,XKB_KEYMAP_COMPILE_NO_FLAGS); check(map,"cannot create reference keyboard map");
		auto *text=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1); check(text,"cannot serialize keyboard map");
		const std::string keymap(text); std::free(text); xkb_keymap_unref(map); xkb_context_unref(context);
		raven::ModuleSet modules;
		auto &entry=modules.add("raw-keyboard.exe",bytes);
		uint64_t window=0;
		bool ready=false,typed=false;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view title,uint32_t,uint32_t,std::span<const uint8_t>) {
			window=handle; ready=title=="raw: ready";
		};
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (ready && !typed) {
				typed=true;
				raven::DesktopEvent layout{0,0}; layout.kind=raven::DesktopEventKind::keymap; layout.keymap=keymap;
				events.push_back(std::move(layout));
				events.push_back({window,0,0,0,raven::DesktopEventKind::keyboard_focus});
				for (const uint32_t code : {28U,106U}) {
					events.push_back({window,code,1,0,raven::DesktopEventKind::key});
					events.push_back({window,code,0,0,raven::DesktopEventKind::key});
				}
			}
			return events;
		};
		const auto result=entry.image.is_64 ?
			raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(5),{},{},presentation) :
			raven::run_native_process_x86(modules,entry,argv[1],std::chrono::seconds(5),{},presentation);
		std::cout<<"Raw-keyboard workflow returned "<<result.value<<"\n";
		check(result.stop==raven::NativeStop::returned && !result.value && typed,"raw-keyboard workflow failed");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
