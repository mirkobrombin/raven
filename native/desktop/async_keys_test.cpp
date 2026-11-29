#include "nt/providers.h"
#include <xkbcommon/xkbcommon.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

// Presses Enter (evdev code 28) in the async-keys fixture once its title says it is ready and lets it go 300 ms later, and requires the
// fixture, which polls GetAsyncKeyState and reads no message while it polls, to see both. The keymap comes first, as a compositor sends it.
int main(int argc,char **argv)
{
	try {
		check(argc==3,"bootstrap and async-keys fixture required");
		std::ifstream file(argv[2],std::ios::binary | std::ios::ate);
		check(bool(file) && file.tellg()>0 && file.tellg()<1024*1024,"invalid async-keys fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short async-keys fixture");
		raven::ModuleSet modules;
		auto &entry=modules.add("async-keys.exe",bytes);
		auto *context=xkb_context_new(XKB_CONTEXT_NO_FLAGS); check(context,"cannot create keyboard context");
		xkb_rule_names names{}; names.layout="us";
		auto *map=xkb_keymap_new_from_names(context,&names,XKB_KEYMAP_COMPILE_NO_FLAGS); check(map,"cannot create keyboard map");
		auto *text=xkb_keymap_get_as_string(map,XKB_KEYMAP_FORMAT_TEXT_V1); check(text,"cannot serialize keyboard map");
		const std::string keymap(text); std::free(text); xkb_keymap_unref(map); xkb_context_unref(context);
		uint64_t window=0;
		bool ready=false,pressed=false,released=false;
		std::chrono::steady_clock::time_point pressed_at;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view title,uint32_t,uint32_t,std::span<const uint8_t>) {
			window=handle; ready=title=="async: ready";
		};
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (ready && !pressed) {
				pressed=true; pressed_at=std::chrono::steady_clock::now();
				raven::DesktopEvent layout{0,0}; layout.kind=raven::DesktopEventKind::keymap; layout.keymap=keymap;
				events.push_back(std::move(layout));
				events.push_back({window,0,0,0,raven::DesktopEventKind::keyboard_focus});
				events.push_back({window,28,1,0,raven::DesktopEventKind::key});
			} else if (pressed && !released && std::chrono::steady_clock::now()-pressed_at>std::chrono::milliseconds(300)) {
				released=true;
				events.push_back({window,28,0,0,raven::DesktopEventKind::key});
			}
			return events;
		};
		const auto result=raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(8),{},{},presentation);
		std::cout<<"Async-keys workflow returned "<<result.value<<"\n";
		check(result.stop==raven::NativeStop::returned && !result.value && released,"async-keys workflow failed");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
