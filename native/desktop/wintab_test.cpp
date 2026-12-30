#include "nt/providers.h"
#include <cctype>
#include <fstream>
#include <iostream>
#include <stdexcept>

// A pen as wintab32.dll tells of it: the fixture says it is ready in its caption, and the host then brings the pen near its window, puts the
// tip down, draws with it and takes it away.

static void check(bool value,const char *message)
{
	if (!value) throw std::runtime_error(message);
}

static std::vector<uint8_t> read_bytes(const char *path)
{
	std::ifstream file(path,std::ios::binary | std::ios::ate);
	check(bool(file) && file.tellg()>0 && file.tellg()<16*1024*1024,"cannot read a Wintab fixture file");
	std::vector<uint8_t> bytes(size_t(file.tellg())); file.seekg(0);
	check(bool(file.read(reinterpret_cast<char *>(bytes.data()),std::streamsize(bytes.size()))),"short Wintab fixture file");
	return bytes;
}

int main(int argc,char **argv)
{
	try {
		check(argc==4,"bootstrap, Wintab fixture and wintab32.dll required");
		raven::ModuleSet modules;
		auto &entry=modules.add("wintab.exe",read_bytes(argv[2]));
		const std::string component=argv[3];
		uint64_t window=0;
		bool ready=false;
		unsigned step=0;
		raven::DesktopPresentation presentation;
		presentation.present=[&](uint64_t handle,std::string_view title,uint32_t,uint32_t,std::span<const uint8_t>) {
			window=handle; ready=ready || title=="wintab: ready";
		};
		presentation.remove=[](uint64_t) {};
		presentation.tablets=[] { return std::vector<std::string>{"Small Tablet"}; };
		presentation.poll=[&](std::chrono::milliseconds) {
			std::vector<raven::DesktopEvent> events;
			if (!ready) return events;
			const auto pen=[&](double x,double y,uint32_t pressure) {
				raven::PenState state;
				state.tablet=1; state.tool=1; state.measures=raven::PenState::has_pressure | raven::PenState::has_tilt;
				state.in_range=true; state.contact=pressure!=0; state.pressure=pressure;
				state.x=x; state.y=y; state.tilt_x=10; state.tilt_y=-20;
				raven::DesktopEvent event{window,0,0,0,raven::DesktopEventKind::pen,int32_t(x),int32_t(y)};
				event.pen=std::make_shared<raven::PenState>(state);
				events.push_back(event);
			};
			switch (step++) {
			case 0: pen(20,10,0); break;
			case 20: pen(20,10,32768); break;
			case 40: pen(22.5,10,40000); pen(24,11,50000); pen(26,12,65535); break;
			case 60: {
				raven::DesktopEvent event{0,0,0,0,raven::DesktopEventKind::pen};
				event.pen=std::make_shared<raven::PenState>();
				events.push_back(event);
				break;
			}
			default: break;
			}
			return events;
		};
		const auto source=[&](std::string_view name) -> std::optional<raven::ModuleBytes> {
			std::string lower(name);
			for (auto &character : lower) character=char(std::tolower(static_cast<unsigned char>(character)));
			if (lower!="wintab32.dll") return std::nullopt;
			return raven::ModuleBytes(read_bytes(component.c_str()));
		};
		const auto result=entry.image.is_64 ?
			raven::run_native_process(modules,entry,argv[1],std::chrono::seconds(15),source,{},presentation) :
			raven::run_native_process_x86(modules,entry,argv[1],std::chrono::seconds(15),{},presentation,source);
		std::cout<<"Wintab workflow returned "<<result.value<<"\n";
		check(result.stop==raven::NativeStop::returned && !result.value,"Wintab workflow failed");
	} catch (const std::exception &error) { std::cerr<<error.what()<<'\n'; return 1; }
	return 0;
}
