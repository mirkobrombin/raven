#include "nt/providers.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

// Drives a pen over the windows of the fixture, a step at a time, as a tablet reports it.
int main(int argc,char **argv)
{
	try {
		check(argc==3,"bootstrap and pen fixture required");
		std::ifstream file(argv[2],std::ios::binary | std::ios::ate); check(bool(file) && file.tellg()>0,"cannot read pen fixture");
		std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
		check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short pen fixture");
		raven::ModuleSet modules; auto &entry=modules.add("pen.exe",bytes);
		uint64_t window=0;
		unsigned step=0;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view,uint32_t,uint32_t,std::span<const uint8_t>) { if (!window) window=handle; };
		presentation.remove=[](uint64_t) {};
		presentation.tablets=[] { return std::vector<std::string>{"Small Tablet"}; };
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (!window) return events;
			const auto pen=[&](double x,double y,uint32_t pressure,uint32_t buttons=0) {
				raven::PenState state;
				state.tablet=1; state.tool=1; state.measures=raven::PenState::has_pressure | raven::PenState::has_tilt;
				state.in_range=true; state.contact=pressure!=0; state.pressure=pressure; state.buttons=buttons;
				state.x=x; state.y=y; state.tilt_x=10; state.tilt_y=-20;
				raven::DesktopEvent event{window,0,0,0,raven::DesktopEventKind::pen,int32_t(x),int32_t(y)};
				event.pen=std::make_shared<raven::PenState>(state);
				events.push_back(event);
			};
			const auto gone=[&] {
				raven::DesktopEvent event{0,0,0,0,raven::DesktopEventKind::pen};
				event.pen=std::make_shared<raven::PenState>();
				events.push_back(event);
			};
			switch (step++) {
			// The window that reads the pen: near, down, three steps at once, up outside of it, and away.
			case 0: pen(20,10,0); break;
			case 20: pen(20,10,32768); break;
			case 40: pen(22.5,10,40000); pen(24,11,50000); pen(26,12,65535); break;
			case 60: pen(90,10,0); break;
			case 70: gone(); break;
			// The one that does not: near, a drag with the left button, and a press with the button on the pen's side.
			case 90: pen(10,60,0); break;
			case 110: pen(10,60,30000); break;
			case 130: pen(20,60,30000); break;
			case 150: pen(30,60,30000); break;
			case 170: pen(30,60,0); break;
			case 190: pen(30,60,30000,1); break;
			case 210: pen(30,60,0,1); break;
			case 230: gone(); break;
			case 250: events.push_back({window,0x10}); break;
			default: break;
			}
			return events;
		};
		const auto result=raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(15),{},{},presentation);
		if (result.stop!=raven::NativeStop::returned || result.value) std::cerr<<"fixture answered "<<result.value<<'\n';
		check(result.stop==raven::NativeStop::returned && !result.value,"the pen did not reach the program as it should");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
