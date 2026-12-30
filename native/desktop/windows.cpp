#include <iostream>
#include <unistd.h>
#include "windows.h"
#include "nt/actctx.h"
#include "nt/desktop_lock.h"
#include "nt/text.h"
#include "nt/sandbox.h"
#include "api.h"
#include "brush.h"
#include "nt/nls.h"
#include "nt/raven_input.h"
#include "gdi.h"
#include "canvas.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <x86intrin.h>
#include <thread>
#include <utility>

namespace raven {

// A key's state as Windows keeps it: SHIFT, CONTROL and MENU also have a left and a right key, told apart by the scan code of right
// SHIFT and the extended bit of the right CONTROL and ALT, and the shared key is down while either side is.
void record_key(std::array<uint8_t,256> &state,uint32_t code,uint64_t lparam,bool down)
{
	const auto set=[&](uint32_t key,bool held) { state[key]=held ? (state[key] | 0x80) : (state[key] & 0x7f); };
	if (code<0x10 || code>0x12) { set(code & 255,down); return; }
	const bool right=code==0x10 ? ((lparam>>16) & 0xff)==0x36 : ((lparam>>24) & 1)!=0;
	const uint32_t left_key=0xa0+(code-0x10)*2;
	set(left_key+(right ? 1 : 0),down);
	set(code,(state[left_key] & 0x80) || (state[left_key+1] & 0x80));
}

static uint64_t read(std::span<const uint8_t> bytes,size_t at,size_t width);

NativeWindows::NativeWindows(NativeProcess &process, NativeEnvironment &environment, DesktopObjects &objects)
	: process(process), environment(environment), objects(objects), deadline(std::chrono::steady_clock::now()) {}

void NativeWindows::dump_windows()
{
	if (std::getenv("RAVEN_DUMP_WINDOWS") || std::getenv("RAVEN_DUMP_WINDOWS_ON")) {
		for (const auto handle : objects.window_handles()) {
			const auto *window=std::as_const(objects).window(handle);
			const auto *definition=objects.window_class(window->class_id);
			std::cerr << "window " << std::hex << handle << std::dec << " " << (definition ? definition->name : "?") << " parent=" << std::hex << window->parent << " owner=" << window->owner << std::dec
				<< " style=" << std::hex << window->style << " ex=" << window->ex_style << std::dec << " visible=" << window->visible
				<< " outer=" << window->outer.left << "," << window->outer.top << "," << window->outer.right << "," << window->outer.bottom
				<< " client=" << window->x << "," << window->y << "," << window->width << "x" << window->height
				<< " order=" << window->order << " update=" << !window->update.empty() << " shown=" << objects.window_visible(handle)
				<< " title=" << to_utf8(window->title) << "\n";
		}
	}
}

void NativeWindows::shutdown()
{
	const DesktopScope desktop_scope;
	dump_windows();
	try { flush_dirty(true); } catch (...) {}
	// What the process left open is closed, as if it had done so itself.
	if (const auto state=clipboard.look(); state.open && state.open_process==uint32_t(::getpid()))
		try { close_clipboard(); } catch (...) {}
	for (const auto handle : objects.window_handles()) {
		const auto *window=std::as_const(objects).window(handle);
		if (handle!=desktop && !window->parent && window->bitmap && presentation.remove) remove_host_window(handle);
	}
}

void NativeWindows::remove_host_window(uint64_t handle)
{
	hide_guest_popup(handle);
	if (surface_cleanup) surface_cleanup(handle);
	if (presentation.remove) presentation.remove(handle);
	host_windows.erase(handle);
	glazed_frames.erase(handle);
}

void NativeWindows::set_deadline(std::chrono::steady_clock::time_point end)
{
	deadline=end;
}

void NativeWindows::set_call(std::function<NativeResult(uint64_t,std::span<const uint64_t>)> caller)
{
	invoke=std::move(caller);
}

void NativeWindows::set_presentation(DesktopPresentation backend)
{
	const DesktopScope desktop_scope;
	presentation=std::move(backend);
	take_resolution();
	if (presentation.poll) {
		auto poll=presentation.poll;
		presentation.poll=[this,poll=std::move(poll)](std::chrono::milliseconds budget) {
			auto events=poll(budget);
			for (const auto &event : events) note_arrival(event);
			publish_async_keys();
			if (!taking_arrivals) refresh_screen();
			return events;
		};
	}
}

void NativeWindows::take_arriving_input()
{
	if (presentation.quiet && presentation.quiet()) return;
	{
		taking_arrivals=true;
		const struct Done { bool &flag; ~Done() { flag=false; } } done{taking_arrivals};
		collect_input(std::chrono::milliseconds(0));
	}
	// A thread that polls takes a new screen size in and hands its maximized windows the size in the same call (refresh_screen), so the
	// program never reads the new metrics with its windows still at the old size: the threads with top-level windows are woken to poll.
	if (!presentation.screen_size || chosen_mode) return;
	const auto size=presentation.screen_size();
	const auto &metrics=std::as_const(objects).nonclient_metrics();
	if (!size || (size->first==metrics.screen_x && size->second==metrics.screen_y && !other_screens_changed())) return;
	for (const auto handle : top_level_windows())
		if (const auto thread=owner(handle)) queue_changed(thread,0);
}

// The outputs beside the primary one, without those larger than any window can be and those there is no room for.
std::vector<DesktopMonitor> NativeWindows::other_screens() const
{
	std::vector<DesktopMonitor> screens;
	if (!presentation.other_screens) return screens;
	const auto areas=presentation.other_screens();
	const bool each=!areas.empty() && dpi_context::awareness(process_context)==2 && presentation.resolutions;
	const auto resolutions=each ? presentation.resolutions() : std::vector<uint32_t>{};
	const auto &metrics=std::as_const(objects).nonclient_metrics();
	for (size_t index=0;index<areas.size();++index) {
		const auto &[left,top,right,bottom]=areas[index];
		const DesktopRect area{left,top,right,bottom};
		if (right>left && bottom>top && right-left<=8192 && bottom-top<=8192 && screens.size()<metrics.others.size())
			screens.push_back({area,area,index+1<resolutions.size() ? resolutions[index+1] : metrics.dpi});
	}
	return screens;
}

uint32_t NativeWindows::primary_resolution() const
{
	if (dpi_context::awareness(process_context)!=2 || !presentation.resolutions) return 0;
	const auto known=presentation.resolutions();
	return known.empty() ? 0 : known[0];
}

bool NativeWindows::other_screens_changed() const
{
	const auto &metrics=std::as_const(objects).nonclient_metrics();
	if (const auto primary=primary_resolution(); primary && primary!=metrics.monitor(0).dpi) return true;
	const auto screens=other_screens();
	return !std::equal(screens.begin(),screens.end(),metrics.others.begin(),metrics.others.begin()+ptrdiff_t(metrics.other_count),
		[](const DesktopMonitor &screen,const DesktopMonitor &known) { return screen.area==known.area && screen.dpi==known.dpi; });
}

void NativeWindows::refresh_screen(bool redraw)
{
	if (presentation.tablets) {
		const auto tablets=presentation.tablets();
		if (objects.set_tablets(std::any_of(tablets.begin(),tablets.end(),[](const auto &name) { return !name.empty(); })) && system_table)
			set_system_table(system_table);
	}
	if (!presentation.screen_size && !screen_before) return;
	const auto size=chosen_mode ? std::optional(std::pair{chosen_mode->width,chosen_mode->height}) : std::optional(own_screen());
	if (!size) return;
	const bool resized=objects.set_screen_size(size->first,size->second);
	bool moved=false;
	if (other_screens_changed()) {
		moved=objects.set_primary_resolution(primary_resolution());
		moved=objects.set_other_monitors(other_screens()) || moved;
	}
	if (!resized && !moved && !redraw) return;
	publish_process_context();
	if (system_table) set_system_table(system_table);
	if (auto *window=objects.window(desktop)) {
		window->outer={0,0,size->first,size->second};
		window->x=window->y=0;
		window->width=size->first; window->height=size->second;
		// Existing screen DCs remain valid when a mode changes, including their guest-side capability table.
		if (screen_block && objects.bitmap(window->bitmap)) {
			const DesktopDC device{window->bitmap,window->bitmap,desktop};
			for (int32_t index=0;index<128;++index) {
				const uint32_t value=device_caps(objects,device,index);
				std::memcpy(screen_block+screen_caps+size_t(index)*4,&value,4);
			}
		}
	}
	for (const auto handle : top_level_windows()) {
		const auto *window=std::as_const(objects).window(handle);
		// Polling also runs while the scheduler checks another thread's wait, where no guest procedure may run: the program's own message
		// loop takes the new size.
		const auto area=objects.nonclient_metrics().monitor(objects.nonclient_metrics().nearest_monitor(window->outer)).area;
		if ((window->style & 0x21000000U)==0x01000000U)
			pending_events.push_back({handle,0,0,0,DesktopEventKind::resize,area.right-area.left,area.bottom-area.top});
		// The monitor it is on may have another resolution now.
		if (dpi_context::awareness(process_context)==2) pending_events.push_back({handle,0,0,0,DesktopEventKind::moved,area.left,area.top});
		post(handle,0x7e,32,uint16_t(size->first) | (uint64_t(uint16_t(size->second))<<16));
	}
}

void NativeWindows::prepare_surface(uint64_t handle)
{
	if (!desktop_lock().held_whole()) return;
	// A child draws on its root's surface.
	const auto *window=std::as_const(objects).window(handle);
	if (window && window->parent) {
		handle=objects.window_root(handle);
		window=std::as_const(objects).window(handle);
	}
	if (!window || window->dc || window->parent || spare_surfaces.contains(handle)) return;
	const auto width=std::max<int64_t>(int64_t(window->outer.right)-window->outer.left,1),height=std::max<int64_t>(int64_t(window->outer.bottom)-window->outer.top,1);
	if (width>8192 || height>8192 || uint64_t(width)*uint64_t(height)>16*1024*1024) return;
	const auto size=(size_t(width)*size_t(height)*4+4095)&~size_t(4095);
	std::shared_ptr<SharedPixels> shared;
	uint64_t address=0;
	try {
		const DesktopRelease release;
		shared=std::make_shared<SharedPixels>(size);
		address=process.map_shared(shared->descriptor(),size);
	} catch (...) {
		return;
	}
	// Another thread may have given the window its surface, or destroyed it, meanwhile.
	window=std::as_const(objects).window(handle);
	if (!window || window->dc || spare_surfaces.contains(handle)) { released_surfaces.push_back(address); return; }
	spare_surfaces[handle]={shared,address,size};
}

uint64_t NativeWindows::surface_dc(uint64_t handle)
{
	if (const auto *known=std::as_const(objects).window(handle); known && known->dc) return known->dc;
	auto *window=objects.window(handle);
	if (!window) throw uint32_t(1400);
	if (window->parent) {
		const auto root=objects.window_root(handle);surface_dc(root);
		window=objects.window(handle);const auto bitmap=objects.window(root)->bitmap;
		DesktopDC device{bitmap,bitmap,handle};objects.configure_window_dc(handle,device,false);
		const auto dc=objects.add(device);if (!dc) throw uint32_t(8);
		window=objects.window(handle);window->bitmap=bitmap;window->dc=dc;return dc;
	}

	// An empty window still owns a surface, one pixel large; its DCs clip every drawing operation away.
	const auto width=std::max<int64_t>(int64_t(window->outer.right)-window->outer.left,1),height=std::max<int64_t>(int64_t(window->outer.bottom)-window->outer.top,1);
	if (width>8192 || height>8192 || uint64_t(width)*uint64_t(height)>16*1024*1024)
		throw uint32_t(87);
	const auto size=(size_t(width)*size_t(height)*4+4095)&~size_t(4095);
	std::shared_ptr<SharedPixels> shared;
	uint64_t address=0;
	// A window given another size keeps what its client area showed until it paints: Windows leaves the old pixels there too, and a
	// program that takes a while over its new layout does not show an empty window meanwhile.
	std::vector<uint8_t> before;
	uint32_t before_width=0,before_height=0;
	DesktopRect kept{};
	if (const auto spare=spare_surfaces.find(handle); spare!=spare_surfaces.end() && spare->second.width && spare->second.height &&
		size_t(spare->second.width)*spare->second.height*4<=spare->second.pixels->size()) {
		before_width=spare->second.width; before_height=spare->second.height; kept=spare->second.client;
		before.assign(spare->second.pixels->data(),spare->second.pixels->data()+size_t(before_width)*before_height*4);
	}
	if (const auto spare=spare_surfaces.find(handle); spare!=spare_surfaces.end() && spare->second.size>=size) {
		shared=spare->second.pixels;
		address=spare->second.address;
		spare_surfaces.erase(spare);
	} else {
		drop_spare_surface(handle);
		shared=std::make_shared<SharedPixels>(size);
		address=process.map_shared(shared->descriptor(),size);
	}
	// What nothing has drawn on yet shows the window's background, not black: a program that takes seconds over its first paint, or
	// over controls that a graphics driver draws, shows them as empty panels while they load.
	{
		const uint32_t pixel=unpainted_pixel(*window);
		auto *words=reinterpret_cast<uint32_t *>(shared->data());
		std::fill(words,words+std::min(size,shared->size())/4,pixel);
	}
	// The old client area moves to where the client area lies now. The frame and what was drawn beside the client area are not kept: at
	// the old edges they would lie inside a larger window, and presenting draws the frame again.
	const int64_t client_left=int64_t(window->x)-window->outer.left,client_top=int64_t(window->y)-window->outer.top;
	const int64_t shift_x=client_left-kept.left,shift_y=client_top-kept.top;
	const int64_t left=std::max<int64_t>({kept.left,0,std::max<int64_t>(client_left,0)-shift_x});
	const int64_t top=std::max<int64_t>({kept.top,0,std::max<int64_t>(client_top,0)-shift_y});
	const int64_t right=std::min<int64_t>({kept.right,before_width,std::min<int64_t>(client_left+window->width,width)-shift_x});
	const int64_t bottom=std::min<int64_t>({kept.bottom,before_height,std::min<int64_t>(client_top+window->height,height)-shift_y});
	for (int64_t row=top;row<bottom && left<right;++row)
		std::memcpy(shared->data()+(size_t(row+shift_y)*size_t(width)+size_t(left+shift_x))*4,before.data()+(size_t(row)*before_width+size_t(left))*4,
			size_t(right-left)*4);
	uint64_t bitmap=0,dc=0;
	try {
		bitmap=objects.add(DesktopBitmap{uint32_t(width),uint32_t(height),32,{},address,true,true,false,shared});
		if (!bitmap) throw uint32_t(8);
		DesktopDC device{bitmap,bitmap,handle};
		objects.configure_window_dc(handle,device,false);
		dc=objects.add(device);
		if (!dc) throw uint32_t(8);
		window=objects.window(handle); window->bitmap=bitmap; window->dc=dc;
		objects.attach_window_dcs(handle,bitmap);
		return dc;
	} catch (...) { if (dc) objects.erase(dc); if (bitmap) objects.erase(bitmap); process.unmap_memory(address); throw; }
}

uint32_t NativeWindows::unpainted_pixel(const DesktopWindow &window) const
{
	// A window that composes its own alpha or lets the frame show through what it leaves black starts transparent, as before.
	if ((window.ex_style & 0x00280000U) || window.glass) return 0;
	uint32_t color=objects.system_color(5);
	// The class background as a system color index plus one, or a brush of one color; a class without one shows the window color, as
	// what a program paints over it later is all that differs.
	if (const auto *type=objects.window_class(window.class_id); type && type->background) {
		if (type->background<=31) color=objects.system_color(int32_t(type->background)-1);
		else if (const auto *brush=objects.brush(type->background); brush && !brush->hollow && !brush->style) color=brush->color;
	}
	// COLORREF is red in the low byte; the surface holds blue, green, red and an alpha that GDI leaves at zero.
	return ((color & 0xff)<<16) | (color & 0xff00) | ((color>>16) & 0xff);
}

bool NativeWindows::blank_client(uint64_t handle) const
{
	const auto *window=std::as_const(objects).window(handle);
	const auto *bitmap=window ? objects.bitmap(window->bitmap) : nullptr;
	if (!window) return false;
	if (!bitmap) return true;
	// Only erased so far: no WM_PAINT finished on the window and no other process has drawn anything into it or one of its children.
	if (!window->painted) {
		bool drawn=false;
		for (const auto drawn_window : foreign_content)
			if (drawn_window==handle || objects.is_child(handle,drawn_window)) { drawn=true; break; }
		if (!drawn) return true;
	}
	const auto pixels=bitmap->pixels();
	const int64_t left=std::max<int64_t>(int64_t(window->x)-window->outer.left,0),top=std::max<int64_t>(int64_t(window->y)-window->outer.top,0);
	const int64_t right=std::min<int64_t>(left+window->width,bitmap->width),bottom=std::min<int64_t>(top+window->height,bitmap->height);
	if (pixels.size()<size_t(bitmap->width)*bitmap->height*4) return false;
	const auto *root=std::as_const(objects).window(objects.window_root(handle));
	const uint32_t empty=root ? unpainted_pixel(*root) : 0;
	for (int64_t y=top;y<bottom;++y) {
		const auto *row=pixels.data()+(size_t(y)*bitmap->width+size_t(left))*4;
		for (int64_t x=left;x<right;++x,row+=4) {
			uint32_t pixel;
			std::memcpy(&pixel,row,4);
			if (pixel!=empty && (row[0] | row[1] | row[2] | row[3])) return false;
		}
	}
	return true;
}

// Wine also excludes minimized windows and windows maximized with their captions (is_fullscreen in win32u).
bool NativeWindows::full_screen(const DesktopWindow &window) const
{
	const auto &metrics=std::as_const(objects).nonclient_metrics();
	const auto &outer=window.outer;
	const auto screen=metrics.monitor(metrics.nearest_monitor(outer)).area;
	const bool covers=outer.left<=screen.left && outer.top<=screen.top && outer.right>=screen.right && outer.bottom>=screen.bottom;
	const bool maximized=(window.style & 0x01000000U)!=0,captioned=(window.style & 0x00c00000U)==0x00c00000U;
	return covers && !(maximized && captioned) && !(window.style & 0x20000000U);
}

void NativeWindows::present(uint64_t handle, bool force)
{
	// The desktop is the screen itself; guest drawing on it never becomes a host window.
	if (handle==desktop) return;
	// The part of the surface this frame can differ from the last in, when the drawings since said where they reached. It is this
	// frame's alone: one presented while this one is made, as a handler shows another window, shows all of its surface.
	const auto part=std::exchange(presenting,std::nullopt);
	handle=objects.window_root(handle);
	if (!handle) throw uint32_t(1400);
	// A window shown as soon as it is painted, by UpdateWindow or EndPaint, keeps what other processes drew in it as well.
	if (dirty_roots.contains(handle)) lay_foreign_again(handle);
	dirty_roots.erase(handle);
	dirty_areas.erase(handle);
	dirty_whole.erase(handle);
	if (const auto *window=std::as_const(objects).window(handle); window && window->stand_in) { present_stand_in(handle); return; }
	// Without a display the frame has nowhere to go and is dropped; the window lives on as on a screen that is switched off.
	if (!presentation.present) return;
	// A window without area shows nothing, as on Windows. Office sizes the shadows of its dialogs and menus only through
	// UpdateLayeredWindow, which draws nothing here: shown, they were black pixels where windows open by default.
	if (const auto *empty=std::as_const(objects).window(handle);
		empty && (empty->outer.right<=empty->outer.left || empty->outer.bottom<=empty->outer.top)) {
		remove_host_window(handle);
		return;
	}
	// The compositor does not show a window or its controls as empty rectangles: while the window or a visible child of the same thread
	// still waits for its first WM_PAINT, the frame is put off, for at most a quarter of a second (two seconds before the window first
	// shows, as a program can take that long to paint it), so that everything appears painted together. A window that has painted once
	// already shows its old content, so a program redrawing continuously, as while the user draws, is never held back. A surface about to
	// go, as the process ends or the window loses it, shows what was drawn on it at once (force).
	if (auto *waiting=force ? nullptr : objects.window(handle)) {
		const auto me=environment.thread_id();
		// The window itself waiting for its first WM_PAINT is held back the same way: it would show as an unpainted, black surface.
		bool pending=!waiting->painted && waiting->needs_paint() && (!waiting->thread || waiting->thread==me);
		for (const auto other : objects.window_handles()) {
			if (pending) break;
			const auto *candidate=std::as_const(objects).window(other);
			if (candidate && other!=handle && !candidate->painted && candidate->needs_paint() && objects.is_child(handle,other) &&
				objects.window_visible(other) && (!candidate->thread || candidate->thread==me)) {
				pending=true;
				break;
			}
		}
		// A window whose client area nothing reached yet would show as a black rectangle too: a program that draws it from another
		// process, as a browser's compositor does, ends WM_PAINT without drawing. In a program drawn that way its first frame waits a
		// moment for that drawing. A window that hands its client area to a graphics driver shows that surface instead and is not held.
		const bool blank=!pending && !waiting->presented && !foreign_content.empty() && !hosts_surface(handle) && blank_client(handle);
		const auto now=std::chrono::steady_clock::now();
		if (pending || blank) {
			if (!waiting->present_waiting) waiting->present_waiting=now;
			if (now-*waiting->present_waiting<std::chrono::milliseconds(blank ? 1000 : waiting->presented ? 250 : 2000)) {
				// The frame put off is still owed all that this one would have shown.
				dirty_roots.insert(handle);
				if (part) drawing(handle,&*part);
				else dirty_whole.insert(handle);
				return;
			}
		}
		waiting->present_waiting.reset();
		waiting->presented=true;
	}
	surface_dc(handle);
	paint_nonclient(handle);
	paint_child_frames(handle);
	paint_scrollbars(handle);
	// Painting sends messages, and a handler may have destroyed the window.
	const auto *window=std::as_const(objects).window(handle);
	if (!window) return;
	const auto *bitmap=objects.bitmap(window->bitmap);
	if (!bitmap) return;
	auto pixels=std::span<const uint8_t>(bitmap->pixels().data(),size_t(bitmap->width)*bitmap->height*4);
	// The frame extended into the client area shows through what the program painted black there, black with no alpha to GDI, as the
	// Windows compositor shows its frame, and the compositor draws the caption buttons over it when the client area covers the caption.
	if (window->glass) {
		const int32_t width=int32_t(bitmap->width),height=int32_t(bitmap->height);
		const int32_t left=std::max(window->x-window->outer.left,0),top=std::max(window->y-window->outer.top,0);
		const int32_t right=std::min(width,left+window->width),bottom=std::min(height,top+window->height);
		const auto &margins=*window->glass;
		const bool whole=margins[0]<0 || margins[1]<0 || margins[2]<0 || margins[3]<0;
		// The frame kept from the last time is brought up to the surface where the surface can have changed, and the frame is laid
		// there again: what a frame costs follows what changed in it, not the size of the window.
		auto &glazed=glazed_frames[handle];
		const bool kept=part && glazed.size()==pixels.size();
		const int32_t x0=kept ? std::clamp(part->left,0,width) : 0,y0=kept ? std::clamp(part->top,0,height) : 0;
		const int32_t x1=kept ? std::clamp(part->right,x0,width) : width,y1=kept ? std::clamp(part->bottom,y0,height) : height;
		if (!kept) glazed.resize(pixels.size());
		for (int32_t y=y0;y<y1 && x0<x1;++y)
			std::memcpy(glazed.data()+(size_t(y)*width+x0)*4,pixels.data()+(size_t(y)*width+x0)*4,size_t(x1-x0)*4);
		paint::Canvas canvas{glazed.data(),width,height};
		const uint32_t title=caption_color(*window,active==handle);
		const auto glaze=[&](int32_t y,int32_t from,int32_t to) {
			from=std::max(from,x0); to=std::min(to,x1);
			for (int32_t x=from;x<to;++x) {
				const auto *pixel=glazed.data()+(size_t(y)*width+x)*4;
				if (!pixel[0] && !pixel[1] && !pixel[2])
					canvas.set(x,y,title);
			}
		};
		for (int32_t y=std::max(top,y0);y<std::min(bottom,y1);++y) {
			if (whole || y<top+margins[2] || y>=bottom-margins[3]) glaze(y,left,right);
			else {
				glaze(y,left,std::min(left+margins[0],right));
				glaze(y,std::max(right-margins[1],left),right);
			}
		}
		const auto layout=frame_layout(*window);
		if (themed() && layout.close.right>layout.close.left && top<=layout.close.top)
			paint_caption_buttons(handle,*window,layout,canvas,active==handle);
		pixels=glazed;
	} else glazed_frames.erase(handle);
	// A popup without a caption that another window owns (a menu, a drop-down list), or an owned tool window (a palette), opens where the
	// program placed it: as a popup of the owner's host window, since a host window of its own would be placed by the compositor.
	const auto owner=host_owner(*window);
	const auto *owning=owner && owner!=handle ? objects.window(owner) : nullptr;
	// A popup of a popup shows over the same holder.
	const auto lent=lent_popups.find(owner);
	const auto holder=lent==lent_popups.end() ? owner : lent->second.holder;
	if (owning && holders.contains(holder)) {
		// Only the owner's process can put a popup where the program wants it on the owner's host window.
		if (shown_on_owner(*window)) { present_guest_popup(handle,holder,*bitmap,pixels); return; }
		owning=nullptr;
	}
	if (presentation.owned_popup && owning && shown_on_owner(*window)) {
		try {
			presentation.owned_popup(handle,owner,window->outer.left-owning->outer.left,window->outer.top-owning->outer.top,bitmap->width,bitmap->height,pixels);
			place_host_surface(handle);
			return;
		} catch (const std::exception &) {}
	}
	const bool maximized=(window->style & 0x01000000U)!=0;
	// Where the host cannot enlarge a window, one that covers a smaller screen the program chose stays a window of that size.
	if (const auto &metrics=objects.nonclient_metrics(); presentation.full_screen_on && metrics.other_count) {
		const auto screen=metrics.monitor(metrics.nearest_monitor(window->outer)).area;
		presentation.full_screen_on(handle,screen.left,screen.top);
	}
	if (presentation.full_screen) presentation.full_screen(handle,full_screen(*window) && (!chosen_mode || presentation.screen_mode));
	if (presentation.maximize) presentation.maximize(handle,maximized);
	if (presentation.transient_for) presentation.transient_for(handle,owning ? owner : 0);
	if (part && presentation.changed_within) presentation.changed_within(handle,{part->left,part->top,part->right,part->bottom});
	if (maximized && presentation.shown_within) {
		const auto &metrics=objects.nonclient_metrics();
		const auto &outer=window->outer;
		const auto work=metrics.monitor(metrics.nearest_monitor(outer)).work;
		presentation.shown_within(handle,{std::max(work.left-outer.left,0),std::max(work.top-outer.top,0),std::min(work.right,outer.right)-outer.left,
			std::min(work.bottom,outer.bottom)-outer.top});
	}
	// Host titles use replacement characters; the guest retains every UTF-16 code unit.
	if (presentation.drawn_at && dpi_context::awareness(process_context)==2) presentation.drawn_at(handle,window_dpi(*window));
	presentation.present(handle,encode_utf8(window->title,true),bitmap->width,bitmap->height,pixels);
	place_host_surface(handle);
	place_overlays(handle,*bitmap,pixels);
	// Windows it owns stay above it, as on Windows. A program can show them before their owner, as VLC shows its first-run dialog
	// before its main window, and a compositor puts a newly shown window on top: the owned windows already shown are shown again, over it.
	if (!host_windows.insert(handle).second) return;
	std::vector<uint64_t> owned;
	for (const auto other : host_windows)
		if (const auto *candidate=std::as_const(objects).window(other); other!=handle && candidate && host_owner(*candidate)==handle &&
			!hosts_surface(other))
			owned.push_back(other);
	for (const auto other : owned) {
		remove_host_window(other);
		present(other,true);
	}
}

// A visible child that GDI draws, put by the program on a window a driver renders to, shows over that window's surface with all it holds,
// as Windows composes child windows over a swap chain: the edit box of a pane Office draws with Direct2D. Its pixels are those painted
// in the root's frame.
void NativeWindows::place_overlays(uint64_t root,const DesktopBitmap &bitmap,std::span<const uint8_t> pixels)
{
	if (!presentation.overlay) return;
	const auto *top=std::as_const(objects).window(root);
	std::set<uint64_t> wanted;
	if (top && !hosted_windows.empty())
		for (const auto child : objects.window_handles()) {
			const auto *window=std::as_const(objects).window(child);
			if (!window || !window->parent || !hosted_windows.contains(window->parent) || hosted_windows.contains(child) ||
				objects.window_root(child)!=root || !objects.window_visible(child))
				continue;
			const int32_t left=std::max(window->outer.left-top->outer.left,0),top_edge=std::max(window->outer.top-top->outer.top,0);
			const int32_t right=std::min(window->outer.right-top->outer.left,int32_t(bitmap.width));
			const int32_t bottom=std::min(window->outer.bottom-top->outer.top,int32_t(bitmap.height));
			if (right<=left || bottom<=top_edge) continue;
			const size_t stride=size_t(bitmap.width)*4;
			presentation.overlay(root,child,left,top_edge,uint32_t(right-left),uint32_t(bottom-top_edge),
				pixels.subspan(size_t(top_edge)*stride+size_t(left)*4),stride);
			overlay_windows[child]=root;
			wanted.insert(child);
		}
	for (auto entry=overlay_windows.begin();entry!=overlay_windows.end();) {
		if (entry->second!=root || wanted.contains(entry->first)) { ++entry; continue; }
		presentation.overlay(root,entry->first,0,0,0,0,{},0);
		entry=overlay_windows.erase(entry);
	}
}

std::optional<HostSurface> NativeWindows::host_surface(uint64_t handle,bool hidden)
{
	if (!presentation.host_surface) return std::nullopt;
	const auto root=objects.window_root(handle);
	if (!std::as_const(objects).window(root) || !std::as_const(objects).window(handle) || (!hidden && !objects.window_visible(handle))) return std::nullopt;
	// GPU drawing supplies the client pixels itself, so it cannot wait for WM_PAINT. A hidden window may get a surface nothing shows yet,
	// as a program makes its swap chain before it shows the window.
	if (objects.window_visible(root)) {
		try { present(root,true); } catch (...) { return std::nullopt; }
	}
	if (!std::as_const(objects).window(handle)) return std::nullopt;
	hosted_windows[handle]=root;
	auto surface=place_hosted(handle);
	if (!surface) hosted_windows.erase(handle);
	return surface;
}

bool NativeWindows::hosts_surface(uint64_t root) const
{
	for (const auto &[window,placed] : hosted_windows) if (placed==root) return true;
	return false;
}

std::optional<HostSurface> NativeWindows::place_hosted(uint64_t handle)
{
	const auto root=objects.window_root(handle);
	const auto *top=std::as_const(objects).window(root);
	const auto *window=std::as_const(objects).window(handle);
	if (!top || !window) return std::nullopt;
	hosted_windows[handle]=root;
	// A child shows inside the client areas of the windows that hold it, and a driver's surface is not cut to them as its pixels in the
	// root's frame are: one that lies wholly outside, as the controls of a part a window has folded away, does not show.
	bool inside=objects.window_visible(handle);
	DesktopRect seen{window->x,window->y,window->x+window->width,window->y+window->height};
	for (auto above=window->parent;inside && above;) {
		const auto *holder=std::as_const(objects).window(above);
		if (!holder) break;
		seen={std::max(seen.left,holder->x),std::max(seen.top,holder->y),std::min(seen.right,holder->x+holder->width),
			std::min(seen.bottom,holder->y+holder->height)};
		inside=seen.right>seen.left && seen.bottom>seen.top;
		above=holder->parent;
	}
	// Window positions are on the screen, children's included, so the client origin inside the frame the host window shows is the
	// window's position less the frame's.
	return presentation.host_surface(root,handle,window->x-top->outer.left,window->y-top->outer.top,uint32_t(std::max(window->width,1)),
		uint32_t(std::max(window->height,1)),inside);
}

void NativeWindows::place_host_surface(uint64_t root)
{
	if (!presentation.host_surface) return;
	std::vector<uint64_t> placed;
	for (const auto &[window,last] : hosted_windows)
		if (last==root || objects.window_root(window)==root) placed.push_back(window);
	for (const auto window:placed) place_hosted(window);
}

std::optional<std::pair<uint32_t,uint32_t>> NativeWindows::client_size(uint64_t handle)
{
	const auto *window=std::as_const(objects).window(handle);
	if (!window) return std::nullopt;
	return std::pair<uint32_t,uint32_t>{uint32_t(std::max(window->width,1)),uint32_t(std::max(window->height,1))};
}

bool NativeWindows::shown(uint64_t handle)
{
	// A window of another program is not this one's to call hidden: it is drawn into through the surface that program shares.
	return !std::as_const(objects).window(handle) || objects.window_visible(objects.window_root(handle));
}

void NativeWindows::release_host_surface(uint64_t handle)
{
	if (!presentation.release_host_surface) return;
	hosted_windows.erase(handle);
	presentation.release_host_surface(handle);
}

// A frame for what one window has just drawn or changed of itself: a child's reaches its own rectangle of the root's surface, with
// what the drawings before it reached, and the rest of the surface is as the last frame showed it.
void NativeWindows::present_drawn(uint64_t handle)
{
	const auto root=objects.window_root(handle);
	const auto *window=std::as_const(objects).window(handle);
	const auto *top=std::as_const(objects).window(root);
	const auto known=dirty_areas.find(root);
	if (window && top && root!=handle && !dirty_whole.contains(root) && (known!=dirty_areas.end() || !dirty_roots.contains(root))) {
		DesktopRect area{window->outer.left-top->outer.left,window->outer.top-top->outer.top,window->outer.right-top->outer.left,
			window->outer.bottom-top->outer.top};
		if (known!=dirty_areas.end())
			area={std::min(area.left,known->second.left),std::min(area.top,known->second.top),std::max(area.right,known->second.right),
				std::max(area.bottom,known->second.bottom)};
		presenting=area;
	}
	// A program can draw straight into the shared pixels, which marks nothing: what other processes show in the window goes over it again.
	if (root && (!guests.empty() || !foreign_frames.empty())) dirty_roots.insert(root);
	struct Presenting {
		std::optional<DesktopRect> &area;
		~Presenting() { area.reset(); }
	} guard{presenting};
	present(handle);
}

void NativeWindows::drawing(uint64_t handle, const DesktopRect *area)
{
	if (handle==desktop) return;
	const auto *window=std::as_const(objects).window(handle);
	if (!window || !objects.window_visible(handle)) return;
	const auto root=objects.window_root(handle);
	dirty_roots.insert(root);
	if (!area) { dirty_whole.insert(root); return; }
	const auto [known,first]=dirty_areas.try_emplace(root,*area);
	if (!first) {
		auto &held=known->second;
		held={std::min(held.left,area->left),std::min(held.top,area->top),std::max(held.right,area->right),std::max(held.bottom,area->bottom)};
	}
}

bool NativeWindows::input_ready()
{
	flush_dirty();
	caret_idle();
	scroll_idle();
	collect_input(std::chrono::milliseconds(0));
	deliver_pending();
	serve_sent();
	destroy_ended_guests();
	const auto me=environment.thread_id();
	if (queued_for(me) || quits.contains(me))
		return true;
	post_due_timers();
	return queued_for(me) || invalid_owned(0);
}

// Input belongs to the thread that owns the window it is for, as on Windows, where the hit test, the cursor and the activation a
// pointer event asks of the window run on that thread as it reads its queue. Another thread of the program that pumps messages of its
// own leaves such an event where it is: handled from there, every move would wait for the owner to answer what is sent for it, one
// move for each turn of the owner's loop, and a press would reach the program long after the hand made it.
uint32_t NativeWindows::input_thread(const DesktopEvent &event) const
{
	// A menu's drop-down is no guest window: its input belongs to the thread of the window the menu opened on, which runs the menu
	// while the other threads go on.
	auto window=event.window ? event.window : focus;
	for (size_t depth=0;depth<popups.size();++depth) {
		const auto found=std::find_if(popups.begin(),popups.end(),[&](const MenuPopup &popup) { return popup.handle==window; });
		if (found==popups.end()) break;
		// The window a menu of another process's guest opened on is that process's, but the menu is the guest's.
		window=holders.contains(found->parent) ? open_menu_window : found->parent;
	}
	return owner(window);
}

bool NativeWindows::pending_for(uint32_t thread) const
{
	return std::any_of(pending_events.begin(),pending_events.end(),[&](const DesktopEvent &event) {
		const auto owning=input_thread(event);
		return !owning || !thread || owning==thread;
	});
}

void NativeWindows::deliver_pending()
{
	const auto me=environment.thread_id();
	// What the keyboard sent stays in the order it came: a key left for the thread that owns its window is read with the layout and
	// the modifiers that came before it, so those that came after it wait behind it, whichever thread they would otherwise go to. A
	// virtual keyboard sends its own layout, a modifier, a key and the layout that was there before in one go.
	bool keyboard_left=false;
	for (auto remaining=pending_events.size();remaining && !pending_events.empty();--remaining) {
		const auto event = pending_events.front();
		pending_events.pop_front();
		const bool keyboard=event.kind==DesktopEventKind::key || event.kind==DesktopEventKind::modifiers || event.kind==DesktopEventKind::keymap ||
			event.kind==DesktopEventKind::composition;
		if (const auto owning=input_thread(event); (owning && me && owning!=me) || (keyboard && keyboard_left)) {
			pending_events.push_back(event);
			keyboard_left=keyboard_left || keyboard;
			continue;
		}
		// The window an event was collected for may have been hidden or destroyed before the event could be delivered: such an
		// event no longer has a target, as one for a surface the host no longer shows. A menu popup is no guest window; the menu
		// loop decides about its events.
		const bool popup=event.window>=0x7b000000ULL && event.window<next_popup;
		if (event.kind==DesktopEventKind::selection_request) {
			answer_host_selection(event.wparam,event.keymap);
			continue;
		}
		if (event.kind==DesktopEventKind::selection_changed) {
			import_host_selection();
			continue;
		}
		if (guests.contains(event.window)) { if (event.pen) receive(event); else guest_event(event); continue; }
		if (event.window && !popup && (!std::as_const(objects).window(event.window) || !std::as_const(objects).window(event.window)->visible))
			continue;
		receive(event);
	}
}

static uint32_t event_kinds(const DesktopEvent &event)
{
	switch (event.kind) {
	case DesktopEventKind::key: case DesktopEventKind::modifiers: case DesktopEventKind::composition: return 1;
	case DesktopEventKind::pointer_motion: return 2;
	case DesktopEventKind::pointer_button: case DesktopEventKind::pointer_wheel: return 4;
	case DesktopEventKind::pen: return 0x1006;
	case DesktopEventKind::pointer_relative: return 0x400;
	case DesktopEventKind::message: return 0x108;
	case DesktopEventKind::keymap: return 0;
	default: return 0x40;
	}
}

// What the host has for the program is taken in for the threads it belongs to, each told that its queue changed.
void NativeWindows::collect_input(std::chrono::milliseconds budget)
{
	if (!presentation.poll) return;
	for (const auto &event : presentation.poll(budget)) {
		// The size the host gives a window replaces one it gave before that the program has not yet taken: the host means the last,
		// and a program that lays itself out for each size on the way would still be at it long after the user let go of the edge.
		if (event.kind==DesktopEventKind::resize)
			std::erase_if(pending_events,[&](const DesktopEvent &earlier) {
				return earlier.kind==DesktopEventKind::resize && earlier.window==event.window;
			});
		pending_events.push_back(event);
		queue_changed(input_thread(event),event_kinds(event));
	}
}

uint32_t NativeWindows::foreign_kinds(uint32_t thread)
{
	// What other processes sent or posted to the thread's windows waits in the windows directory until the thread reads its queue
	// (answer_foreign_sends, import_foreign_posts). The directory is read again only when it changed.
	if (const auto stamp=foreign_frames_stamp(); stamp!=waiting_stamp) {
		waiting_stamp=stamp;
		foreign_waiting=foreign_messages_waiting([this](uint64_t window) { return own_window(window)!=nullptr; });
	}
	uint32_t kinds=0;
	// A window destroyed since has no thread and concerns none.
	for (const auto &[window,waiting] : foreign_waiting)
		if (owner(window)==thread) kinds|=waiting;
	// The guest answers PeekMessage itself while the thread's queue was quiet (mark_quiet): such a message must reach the runtime's.
	if (kinds) wake(thread);
	return kinds;
}

uint32_t NativeWindows::queue_status(uint32_t thread,uint32_t mask,bool clear)
{
	collect_input(std::chrono::milliseconds(0));
	post_due_timers();
	return status_bits(thread,mask,clear);
}

uint32_t NativeWindows::status_bits(uint32_t thread,uint32_t mask,bool clear)
{
	const auto event_thread=[&](const DesktopEvent &event) { return input_thread(event); };
	uint32_t current=0;
	for (const auto &message : messages)
		if (!message.thread || message.thread==thread) current|=message.kinds;
	if (quits.contains(thread)) current|=0x108;
	if (sent_for(thread)) current|=0x40;
	const uint32_t foreign=foreign_kinds(thread);
	current|=foreign;
	for (const auto &event : pending_events)
		if (!event_thread(event) || event_thread(event)==thread) current|=event_kinds(event);
	auto &state=queues[thread];
	auto paints=objects.paint_generations(thread);
	for (const auto &[handle,generation] : paints) {
		current|=0x20;
		const auto previous=state.paints.find(handle);
		if (previous==state.paints.end() || previous->second!=generation) state.changed|=0x20;
	}
	state.paints=std::move(paints);
	state.changed=(state.changed | (current & ~state.current)) & current;
	// Another process's messages are news once for each change of the directory: a call that clears them leaves the news to the next
	// call that keeps them (mark_quiet's), so one that came while PeekMessage took the others still wakes the wait.
	if (foreign && state.foreign_stamp!=waiting_stamp) {
		state.changed|=foreign;
		if (!clear) state.foreign_stamp=waiting_stamp;
	}
	state.current=current;
	const uint32_t result=((current<<16) | state.changed) & ((mask<<16) | mask);
	if (clear) state.changed&=~mask;
	return result;
}

void NativeWindows::mark_quiet(uint32_t thread)
{
	if (!quiet_table) return;
	// The kinds of message the queue holds, which the call that found nothing did not ask for: a window waiting to be painted
	// answers PeekMessage, not GetInputState.
	const uint32_t holds=queue_status(thread,0xffff,false)>>16;
	watch_input();
	quiet_until(thread,holds);
}

void NativeWindows::quiet_until(uint32_t thread,uint32_t holds)
{
	if (!quiet_table) return;
	// The time stamp counter's rate, taken against the steady clock since the process's desktop was made: until that is two
	// milliseconds ago the guest asks the runtime every time. The deadline lies at most 16 ms ahead, and the clock reads to a fraction
	// of a microsecond, so the rate is already far closer than that needs; a program whose threads poll a few hundred times within its
	// first tenth of a second has them answered in the guest from the start.
	const uint64_t ticks=__rdtsc();
	const auto now=std::chrono::steady_clock::now();
	const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(now-made_time).count();
	if (elapsed<2'000'000 || ticks<=made_ticks) return;
	auto until=now+std::chrono::milliseconds(16);
	for (const auto &timer : timers)
		if (!timer.thread || timer.thread==thread) until=std::min(until,timer.due);
	if (until<=now) return;
	const double rate=double(ticks-made_ticks)/double(elapsed);
	const uint64_t deadline=ticks+uint64_t(rate*double(std::chrono::duration_cast<std::chrono::nanoseconds>(until-now).count()));
	auto *slot=quiet_table+(thread%quiet_slots)*quiet_slot;
	__atomic_store_n(reinterpret_cast<uint64_t *>(slot+8),uint64_t(0),__ATOMIC_RELEASE);
	std::memcpy(slot,&thread,4);
	std::memcpy(slot+4,&holds,4);
	__atomic_store_n(reinterpret_cast<uint64_t *>(slot+8),deadline,__ATOMIC_RELEASE);
}

void NativeWindows::watch_input()
{
	if (input_watched || !quiet_table || !presentation.descriptor) return;
	const int descriptor=presentation.descriptor();
	if (descriptor<0) return;
	input_watched=true;
	uint8_t *table=quiet_table;
	std::thread([table,descriptor,unread=presentation.unread] {
		for (;;) {
			pollfd entry{descriptor,POLLIN,0};
			// What a driver read for the program leaves the connection silent.
			const int ready=unread && unread() ? 1 : ::poll(&entry,1,-1);
			if (ready<0 && errno==EINTR) continue;
			if (ready<0 || (entry.revents & (POLLERR|POLLHUP|POLLNVAL))) return;
			// A driver that waits for the display reads what came for it at once, several times a frame. What is still there a moment
			// later, or was read with it for the program, is news to the program.
			if (unread) {
				std::this_thread::sleep_for(std::chrono::microseconds(300));
				if (::poll(&entry,1,0)==0 && !unread()) continue;
			}
			for (size_t slot=0;slot<quiet_slots;++slot)
				__atomic_store_n(reinterpret_cast<uint64_t *>(table+slot*quiet_slot+8),uint64_t(0),__ATOMIC_RELEASE);
			// The events stay unread until a thread of the program asks for its messages: look again a moment later, not at once.
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}).detach();
}

ForeignWindowTraits NativeWindows::window_traits(const DesktopWindow &window) const
{
	const auto *definition=objects.window_class(window.class_id);
	return {window.style,window.ex_style,definition ? definition->name : std::string(),window.parent,window.visible,to_utf8(window.title)};
}

std::optional<IconBitmap> NativeWindows::icon_picture(uint64_t icon, uint32_t largest) const
{
	const auto *found = std::as_const(objects).icon(icon);
	if (!found || !found->image.color.width || !found->image.color.height)
		return std::nullopt;
	auto copy = *found;
	const auto width = copy.image.color.width, height = copy.image.color.height, side = std::max(width, height);
	if (side > largest)
		resize_icon(copy, std::max(1U, width * largest / side), std::max(1U, height * largest / side));
	return std::move(copy.image);
}

void NativeWindows::publish_traits(uint64_t handle)
{
	const auto *window=std::as_const(objects).window(handle);
	if (!window || window->destroying) return;
	auto traits=window_traits(*window);
	directory([handle,traits=std::move(traits)] { publish_window_traits(handle,traits); });
}

uint64_t NativeWindows::foreign_dc(uint64_t handle)
{
	auto size=foreign_window_size(handle);
	if (!size) throw uint32_t(1400);
	size->first=std::max<uint32_t>(size->first,1);
	size->second=std::max<uint32_t>(size->second,1);
	auto &target=foreign_targets[handle];
	if (!target.surface || target.surface->width!=size->first || target.surface->height!=size->second) {
		if (target.bitmap) {
			if (const auto *bitmap=objects.bitmap(target.bitmap); bitmap && bitmap->address) process.unmap_memory(bitmap->address);
			objects.erase(target.bitmap);
			target.bitmap=0;
		}
		target.surface=ForeignSurface::open_for_drawing(handle,size->first,size->second);
		if (!target.surface) throw uint32_t(8);
		const auto &pixels=*target.surface->pixels;
		const auto address=process.map_shared(pixels.descriptor(),pixels.size(),pixels.offset());
		DesktopBitmap record{size->first,size->second,32,{},address,true,false,true,target.surface->pixels};
		record.stride=size->first*4;
		target.bitmap=objects.add(std::move(record));
		if (!target.bitmap) { process.unmap_memory(address); throw uint32_t(8); }
	}
	DesktopDC device{target.bitmap,target.bitmap,0};
	device.leased=true; device.foreign=handle;
	const auto dc=objects.add(device);
	if (!dc) throw uint32_t(8);
	return dc;
}

void NativeWindows::import_foreign_frames()
{
	// New frames are looked for at most every 8 ms; a window whose root was drawn over since is given its last frame again, since the
	// owner's painting of the parent does not leave out the area another process draws.
	const auto now=std::chrono::steady_clock::now();
	const bool poll=now-foreign_checked>=std::chrono::milliseconds(8);
	if (poll) foreign_checked=now;
	if (!poll && dirty_roots.empty()) return;
	// Only windows another process has drawn into are looked at on every poll; all of them only when the set of drawn windows changed.
	bool every=false;
	if (poll) {
		const auto stamp=foreign_frames_stamp();
		every=stamp!=foreign_stamp;
		foreign_stamp=stamp;
	}
	for (const auto handle : objects.window_handles()) {
		if (handle<window_handle_base() || handle>window_handle_base()+0xffff) continue;
		const auto known=foreign_frames.find(handle);
		const bool drawn=known!=foreign_frames.end() && known->second;
		const bool redraw=drawn && dirty_roots.contains(objects.window_root(handle));
		if (!poll && !redraw) continue;
		if (poll && !redraw && !every && !drawn) continue;
		if (redraw) foreign_frames[handle]=0;
		lay_foreign_frame(handle,now);
	}
	import_guest_frames(poll);
}

void NativeWindows::lay_foreign_again(uint64_t root)
{
	const auto now=std::chrono::steady_clock::now();
	for (auto &[handle,seen] : foreign_frames)
		if (seen && objects.window_root(handle)==root) {
			seen=0;
			lay_foreign_frame(handle,now);
		}
	import_guest_frames(false);
}

void NativeWindows::lay_foreign_frame(uint64_t handle,std::chrono::steady_clock::time_point now)
{
	take_foreign_frame(handle,foreign_frames[handle],[&](const uint8_t *pixels,uint32_t width,uint32_t height) {
		const auto root=objects.window_root(handle);
		if (!root) return;
		// A browser's compositor hands a window frames of plain black before it has anything to show: first, and again while a page
		// it navigates to loads. Only a frame with something on it counts as drawn. Black frames are left out, so the old page stays
		// until the new one paints, as the browser keeps it, however long the network takes; a window never drawn waits four seconds.
		bool black=true;
		for (size_t at=0;at<size_t(width)*height*4 && black;at+=4)
			black=!(pixels[at] | pixels[at+1] | pixels[at+2]);
		if (!black) { foreign_content.insert(handle); foreign_black.erase(handle); }
		else if (foreign_content.contains(handle) || now-foreign_black.try_emplace(handle,now).first->second<std::chrono::seconds(4)) return;
		surface_dc(root);
		const auto *top=std::as_const(objects).window(root);
		const auto *window=std::as_const(objects).window(handle);
		const auto *bitmap=top ? objects.bitmap(top->bitmap) : nullptr;
		if (!window || !bitmap || !bitmap->shared) return;
		// The client origin inside the root's surface: window positions are on the screen, children's included.
		const int64_t x=int64_t(window->x)-top->outer.left,y=int64_t(window->y)-top->outer.top;
		const auto stride=size_t(bitmap->width)*4;
		auto target=bitmap->shared->data();
		const auto columns=std::min<int64_t>({int64_t(width),int64_t(window->width),int64_t(bitmap->width)-x});
		for (int64_t row=0; row<int64_t(height) && row<window->height && y+row<int64_t(bitmap->height); ++row) {
			if (y+row<0 || x<0 || columns<=0) continue;
			auto *line=target+size_t(y+row)*stride+size_t(x)*4;
			std::memcpy(line,pixels+size_t(row)*width*4,size_t(columns)*4);
			for (int64_t column=0; column<columns; ++column) line[column*4+3]=0xff;
		}
		dirty_roots.insert(root);
		dirty_whole.insert(root);
	});
}

void NativeWindows::update_warp_lock(bool warped)
{
	const bool hidden=cursor_count<0;
	if (warp_lock_window && (!hidden || !std::as_const(objects).window(warp_lock_window) || warp_lock_window!=active)) {
		if (presentation.confine && clip_window!=warp_lock_window) presentation.confine(warp_lock_window,std::nullopt);
		warp_lock_window=0;
	}
	if (!warped || !hidden || warp_lock_window || !active || !presentation.confine || clip_window==active) return;
	const auto *window=std::as_const(objects).window(active);
	if (!window || cursor_x<window->outer.left || cursor_x>=window->outer.right || cursor_y<window->outer.top || cursor_y>=window->outer.bottom) return;
	const int32_t x=cursor_x-window->outer.left,y=cursor_y-window->outer.top;
	presentation.confine(active,std::array<int32_t,4>{x,y,x+1,y+1});
	warp_lock_window=active;
}

void NativeWindows::show_cursor()
{
	if (!presentation.cursor) return;
	uint32_t shape=32512;
	std::shared_ptr<const CursorPicture> picture;
	const auto *cursor=std::as_const(objects).icon(current_cursor);
	if (cursor_count<0 || !current_cursor) shape=0;
	else if (cursor && cursor->system) shape=cursor->system;
	else if (cursor && cursor->animation) picture=cursor->animation;
	else if (cursor) {
		// A handle is never given out twice, so the picture made for it stays right.
		if (pictured_cursor!=current_cursor) {
			const auto &image=cursor->image.color;
			CursorPicture made;
			made.frames.push_back(cursor_frame(cursor->image,cursor->cursor ? cursor->hotspot_x : image.width/2,
				cursor->cursor ? cursor->hotspot_y : image.height/2));
			cursor_picture=std::make_shared<const CursorPicture>(std::move(made));
			pictured_cursor=current_cursor;
		}
		picture=cursor_picture;
	}
	static const bool trace=std::getenv("RAVEN_TRACE_CURSOR")!=nullptr;
	if (trace) fprintf(stderr,"cursor %llx count %d shape %u\n",(unsigned long long)current_cursor,cursor_count,shape);
	tell_cursor(shape,picture.get());
	presentation.cursor(shape,std::move(picture));
}

void NativeWindows::flush_dirty(bool force)
{
	settle_focus_leave(false);
	present_dirty(force);
}

void NativeWindows::present_dirty(bool force)
{
	tend_guests();
	import_foreign_frames();
	const auto roots=std::move(dirty_roots);
	const auto areas=std::move(dirty_areas);
	const auto whole=std::move(dirty_whole);
	dirty_roots.clear();
	dirty_areas.clear();
	dirty_whole.clear();
	// Guests are drawn for their holder with a display of their own or without one.
	if (!presentation.present && holders.empty()) return;
	struct Presenting {
		std::optional<DesktopRect> &area;
		~Presenting() { area.reset(); }
	} guard{presenting};
	for (const auto root:roots)
		if (std::as_const(objects).window(root) && objects.window_visible(root)) {
			const auto area=areas.find(root);
			presenting=area!=areas.end() && !whole.contains(root) ? std::optional<DesktopRect>(area->second) : std::nullopt;
			present(root, force);
			presenting.reset();
		}
}

std::chrono::steady_clock::time_point NativeWindows::present_frames()
{
	// A frame that cannot be shown does not end the caller's wait with its error.
	try { present_dirty(); } catch (uint32_t) {}
	return foreign_look(std::chrono::steady_clock::now()+std::chrono::milliseconds(20));
}

std::chrono::steady_clock::time_point NativeWindows::foreign_look(std::chrono::steady_clock::time_point limit) const
{
	// A holder whose process ended says nothing: whether it is there is looked at now and then.
	if (!holders.empty()) limit=std::min(limit,guests_checked+std::chrono::milliseconds(500));
	const bool drawn=std::any_of(foreign_frames.begin(),foreign_frames.end(),[](const auto &frame) { return frame.second!=0; });
	return drawn || !guests.empty() ? std::min(limit,foreign_checked+std::chrono::milliseconds(8)) : limit;
}

// The window leaves the desktop: it stops holding the focus and the activation. Releasing a surface alone does not do this, because a
// window keeps both while it is resized or moved under another root, and the foreground a program reads must not drop to nothing then.
bool NativeWindows::erase_window(uint64_t handle)
{
	if (focus==handle) focus=0;
	if (active==handle) active=0;
	return objects.erase(handle);
}

void NativeWindows::release_surface(uint64_t handle)
{
	const auto *window=std::as_const(objects).window(handle);
	if (!window) return;
	// A surface about to disappear still shows what the guest last drew.
	if (!window->parent && dirty_roots.contains(handle) && presentation.present && window->bitmap) {
		try { present(handle, true); } catch (...) {}
	}
	objects.abandon_paint(handle);
	objects.detach_window_dcs(handle);
	if (!window->parent) {
		// Children draw on the root's bitmap through their own surface contexts; those follow it out.
		const auto drop=[&](auto &&self,uint64_t node) -> void {
			for (const auto child:objects.child_windows(node)) {
				self(self,child);
				objects.abandon_paint(child);
				objects.detach_window_dcs(child);
				if (auto *record=objects.window(child)) {
					if (record->dc) objects.erase(record->dc);
					record->dc=record->bitmap=0;
				}
			}
		};
		drop(drop,handle);
		window=objects.window(handle);
	}
	// A resize keeps the host window: the next frame has the new size.
	if (!window->parent && window->bitmap && presentation.remove && !keep_host_window) remove_host_window(handle);
	const auto bitmap=window->bitmap,dc=window->dc;
	if (dc) objects.erase(dc);
	if (bitmap && !window->parent) {
		const auto *record=objects.bitmap(bitmap);
		const auto address=record->address;
		if (resizing && record->shared) {
			drop_spare_surface(handle);
			const int32_t left=window->x-window->outer.left,top=window->y-window->outer.top;
			spare_surfaces[handle]={record->shared,address,record->shared->size(),record->width,record->height,
				{left,top,left+window->width,top+window->height}};
		} else {
			released_surfaces.push_back(address);
		}
		objects.erase(bitmap);
	}
	if (!resizing) drop_spare_surface(handle);
}

void NativeWindows::drop_spare_surface(uint64_t handle)
{
	const auto found=spare_surfaces.find(handle);
	if (found==spare_surfaces.end()) return;
	released_surfaces.push_back(found->second.address);
	spare_surfaces.erase(found);
}

DesktopRect NativeWindows::update_rect(uint64_t handle,uint64_t address)
{
	const auto *window=std::as_const(objects).window(handle); if (!window) throw uint32_t(1400);
	DesktopRect rect{0,0,window->width,window->height};
	if (address) {
		const auto bytes=process.read_memory(address,16);
		rect={int32_t(read(bytes,0,4)),int32_t(read(bytes,4,4)),int32_t(read(bytes,8,4)),int32_t(read(bytes,12,4))};
		rect.left=std::max(rect.left,0); rect.top=std::max(rect.top,0);
		rect.right=std::min(rect.right,window->width); rect.bottom=std::min(rect.bottom,window->height);
	}
	return rect;
}

// A child with a border, or with room it reserved in WM_NCCALCSIZE, hears WM_NCPAINT as BeginPaint starts, as on Windows. A program that draws that border itself, answering
// without the default handling, keeps what it drew: the frame the surface draws for children leaves that window out.
void NativeWindows::paint_frame(uint64_t handle)
{
	const auto *window=std::as_const(objects).window(handle);
	const bool reserved=window && (window->outer.right-window->outer.left!=window->width || window->outer.bottom-window->outer.top!=window->height);
	if (!window || !window->parent || !((window->ex_style & 0x20200U) || (window->style & 0x800000U) || reserved)) return;
	const auto saved=framing; const bool saved_default=framed_by_default;
	framing=handle; framed_by_default=false;
	send(handle,0x85,1,0);
	const bool by_default=framed_by_default;
	framing=saved; framed_by_default=saved_default;
	if (auto *record=objects.window(handle)) record->own_frame=!by_default;
}

NativeWindows::PaintStart NativeWindows::start_paint(uint64_t handle)
{
	paint_frame(handle);
	if (!std::as_const(objects).window(handle)) throw std::runtime_error("frame callback destroyed its painting window");
	const auto dc=surface_dc(handle);
	const bool erase=objects.start_paint(handle);
	const auto rect=objects.dc(dc)->clip->bounds();
	if (std::getenv("RAVEN_TRACE_PAINT")) {
		const auto *device=objects.dc(dc);
		std::cerr << "start " << std::hex << handle << std::dec << " clip " << rect.left << ',' << rect.top << ',' << rect.right << ',' << rect.bottom;
		if (device->bounds) std::cerr << " bounds " << device->bounds->left << ',' << device->bounds->top << ',' << device->bounds->right << ',' << device->bounds->bottom;
		if (device->visible) { const auto box = device->visible->bounds(); std::cerr << " visible " << box.left << ',' << box.top << ',' << box.right << ',' << box.bottom; }
		std::cerr << " erase " << erase << '\n';
	}
	const bool pending=erase && !send(handle,0x14,dc,0);
	if (!std::as_const(objects).window(handle)) throw std::runtime_error("background callback destroyed its painting window");
	return {dc,rect,pending};
}

void NativeWindows::finish_paint(uint64_t handle)
{
	const auto *window=std::as_const(objects).window(handle);
	// A window whose surface went away while it painted, as when another thread moves it to another root, has no paint left to finish.
	if (!window || !window->painting) return;
	// A parent without WS_CLIPCHILDREN, or with WS_EX_COMPOSITED, may have drawn over its children: they draw again on top, as the
	// children on Windows show.
	std::optional<DesktopRect> painted;
	if (!(window->style & 0x02000000U) || (window->ex_style & 0x02000000U))
		if (const auto *device=objects.dc(window->dc); device && device->clip) painted=device->clip->bounds();
	objects.finish_paint(handle);
	if (painted)
		if (const auto *owner=std::as_const(objects).window(handle))
			for (const auto child : objects.child_windows(handle)) {
				const auto *inner=std::as_const(objects).window(child);
				if (!inner || !inner->visible) continue;
				const DesktopRect inside{std::max(painted->left+owner->x,inner->x)-inner->x,std::max(painted->top+owner->y,inner->y)-inner->y,
					std::min(painted->right+owner->x,inner->x+inner->width)-inner->x,std::min(painted->bottom+owner->y,inner->y+inner->height)-inner->y};
				if (inside.left<inside.right && inside.top<inside.bottom) objects.invalidate(child,inside,true);
			}
	// WS_EX_COMPOSITED paints the whole tree in one pass, from the bottom up: the children it covered paint now, before the frame
	// is shown, so that no frame shows the parent over unpainted children.
	if (painted && (window=objects.window(handle)) && (window->ex_style & 0x02000000U)) {
		const auto me=environment.thread_id();
		for (const auto child : objects.child_windows(handle)) {
			const auto *inner=std::as_const(objects).window(child);
			if (inner && inner->visible && inner->needs_paint() && !inner->painting && (!inner->thread || inner->thread==me))
				send(child,0x0f,0,0);
		}
	}
}

static uint64_t read(std::span<const uint8_t> bytes, size_t at, size_t width)
{
	uint64_t value=0;
	for (size_t byte=0; byte<width; ++byte) value|=uint64_t(bytes[at+byte])<<(byte*8);
	return value;
}

static void put(std::span<uint8_t> bytes, size_t at, uint64_t value, size_t width)
{
	for (size_t byte=0; byte<width; ++byte) bytes[at+byte]=uint8_t(value>>(byte*8));
}

// Guest MSG: hwnd, message, wParam, lParam, time, pt. Offsets differ between the 32-bit and 64-bit Windows ABIs.
struct MessageLayout { size_t size, message, wparam, lparam, time, x, y, pointer; };
static MessageLayout message_layout(bool narrow)
{
	return narrow ? MessageLayout{28,4,8,12,16,20,24,4} : MessageLayout{48,8,16,24,32,36,40,8};
}

void NativeWindows::raw_report(uint64_t target,RawReport report)
{
	if (!target || !std::as_const(objects).window(target) || messages.size()>=10000) return;
	// Reports nobody read are dropped oldest first, as the system discards raw input a program leaves in its queue.
	while (raw_reports.size()>=1024) {
		const auto expired=raw_reports.begin()->first;
		std::erase_if(messages,[&](const Message &message) { return message.message==0xff && (message.kinds & 0x400) && message.lparam==expired; });
		raw_reports.erase(raw_reports.begin());
	}
	const auto handle=next_raw_report++;
	raw_reports[handle]=report;
	queue({target,0,handle,0xffU,message_time(),cursor_x,cursor_y},0x400);
}

void NativeWindows::raw_mouse_input(int64_t dx,int64_t dy,uint32_t button_flags,int16_t wheel)
{
	raw_report(raw_mouse.target && std::as_const(objects).window(raw_mouse.target) ? raw_mouse.target : focus,
		{0,{int32_t(std::clamp<int64_t>(dx,INT32_MIN,INT32_MAX)),int32_t(std::clamp<int64_t>(dy,INT32_MIN,INT32_MAX)),int32_t(button_flags),
		int32_t(wheel),0,0}});
}

// A key as raw input reports it: the scan code without the extended prefix, which RI_KEY_E0 carries, RI_KEY_BREAK on a release, the
// virtual key and the key message the press or release would post.
void NativeWindows::raw_keyboard_input(uint32_t scan,bool extended,bool pressed,uint32_t code,uint32_t message)
{
	raw_report(raw_keyboard.target && std::as_const(objects).window(raw_keyboard.target) ? raw_keyboard.target : focus,
		{1,{int32_t(scan & 0xff),int32_t((pressed ? 0 : 1) | (extended ? 2 : 0)),int32_t(code),int32_t(message),0,0}});
}

bool NativeWindows::post_message(uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam)
{
	try { post(window,message,wparam,lparam); return true; } catch (uint32_t) { return false; }
}

// Messages whose parameters point at what their sender holds, which has to wait for the answer.
bool NativeWindows::points_to_memory(uint32_t message)
{
	static constexpr uint32_t pointing[]={0x01,0x0c,0x0d,0x24,0x46,0x47,0x4a,0x4e,0x81,0x83};
	return std::find(std::begin(pointing),std::end(pointing),message)!=std::end(pointing);
}

void NativeWindows::post(uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam)
{
	// A broadcast goes to every top-level window, each in its own thread's queue, those of the other programs of the prefix included. A
	// window that is destroyed, or a program that ends, in the meantime is passed over.
	if (to_every_window(window)) {
		for (const auto handle : top_level_windows()) post(handle,message,wparam,lparam);
		for (const auto handle : foreign_top_level_windows())
			try { post(handle,message,wparam,message==0x1a ? 0 : lparam); } catch (uint32_t) {}
		return;
	}
	if (window && !own_window(window)) {
		if (!foreign_window_size(window)) throw uint32_t(1400);
		// A message whose parameters point into this process cannot reach another one; Windows answers that it may only be sent.
		if (points_to_memory(message)) throw uint32_t(1159);
		const auto data=pack_dde(message,lparam);
		if (!post_foreign_message(window,message,wparam,lparam,data)) throw uint32_t(1400);
		return;
	}
	if (messages.size()>=10000) throw uint32_t(1816);
	queue({window,wparam,lparam,message,message_time(),cursor_x,cursor_y});
}

void NativeWindows::import_foreign_posts()
{
	// The directory changes when a message is posted to any window of the prefix; only then are the posted messages looked at.
	const auto stamp=foreign_frames_stamp();
	if (stamp==posts_stamp) return;
	posts_stamp=stamp;
	take_foreign_messages([this](uint64_t window) { return own_window(window)!=nullptr; },
		[this](uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam,const std::vector<uint8_t> &data) {
			// The runtime's control panel and file dialog take no orders from other programs, as Windows keeps a program from driving one
			// that runs with more rights.
			if (sandbox().trusted()) return;
			if (guest_question(message)) { take_guest_news(window,wparam,lparam,data); return; }
			if (messages.size()<10000) queue({window,wparam,unpack_dde(message,lparam,data),message,message_time(),cursor_x,cursor_y});
		});
}

std::vector<uint64_t> NativeWindows::foreign_top_level_windows()
{
	auto windows=foreign_windows();
	std::erase_if(windows,[](uint64_t window) { const auto traits=foreign_window_traits(window); return !traits || traits->parent; });
	return windows;
}

uint64_t NativeWindows::send_to_all(uint32_t message,uint64_t wparam,uint64_t lparam,std::chrono::milliseconds timeout)
{
	uint64_t answer=0;
	for (const auto handle : top_level_windows())
		if (std::as_const(objects).window(handle)) answer=send(handle,message,wparam,lparam);
	// What points into this process stays in it; a changed setting is announced to the others without its name.
	for (const auto handle : foreign_top_level_windows())
		try {
			if (const auto foreign=send_foreign(handle,message,wparam,message==0x1a ? 0 : lparam,timeout)) answer=*foreign;
		} catch (uint32_t) {}
	return answer;
}

// The messages of a DDE conversation that carry global memory: WM_DDE_ADVISE, WM_DDE_ACK, WM_DDE_DATA, WM_DDE_POKE and WM_DDE_EXECUTE.
// PackDDElParam puts two values in a block of their own for all but the last. What travels starts with the second value, or the
// sender's handle of a command, in eight bytes; then come the status of an answer or the bytes of the memory.
std::vector<uint8_t> NativeWindows::pack_dde(uint32_t message,uint64_t &lparam)
{
	const bool command=message==0x3e8,answer=message==0x3e4;
	if ((!command && !answer && message!=0x3e2 && message!=0x3e5 && message!=0x3e7) || !lparam || !global_memory.size) return {};
	const size_t width=process.mode()==NativeMode::x86 ? 4 : 8;
	const auto size_of=[this](uint64_t handle) { return handle ? global_memory.size(global_memory.data(handle)) : UINT64_MAX; };
	uint64_t memory=lparam,second=lparam;
	if (!command) {
		if (const auto size=size_of(lparam); size==UINT64_MAX || size<2*width) return {};
		const auto pair=process.read_memory(global_memory.data(lparam),2*width);
		memory=second=0;
		std::memcpy(&memory,pair.data(),width);
		std::memcpy(&second,pair.data()+width,width);
		global_memory.release(lparam);
		lparam=0;
	}
	std::vector<uint8_t> data(8);
	if (answer) {
		// The answer to a command gives its memory back: the sender's own there, the copy here.
		if (const auto known=dde_commands.find(second); known!=dde_commands.end()) {
			global_memory.release(second);
			second=known->second;
			dde_commands.erase(known);
		}
		data.resize(16);
		std::memcpy(data.data()+8,&memory,8);
	} else if (const auto size=size_of(memory); size!=UINT64_MAX && size && size<(64U<<20)) {
		const auto bytes=process.read_memory(global_memory.data(memory),size);
		data.insert(data.end(),bytes.begin(),bytes.end());
		// DDE_FRELEASE: the receiver frees the data, which is its copy, so the sender's goes here.
		if ((message==0x3e5 || message==0x3e7) && size>=2 && (bytes[1] & 0x20)) global_memory.release(memory);
	}
	std::memcpy(data.data(),&second,8);
	return data;
}

uint64_t NativeWindows::unpack_dde(uint32_t message,uint64_t lparam,const std::vector<uint8_t> &data)
{
	if (data.size()<8 || !global_memory.allocate) return lparam;
	const size_t width=process.mode()==NativeMode::x86 ? 4 : 8;
	uint64_t first=0,second=0;
	std::memcpy(&second,data.data(),8);
	if (message==0x3e4 && data.size()==16) std::memcpy(&first,data.data()+8,8);
	else if (data.size()>8) {
		first=global_memory.allocate(data.size()-8);
		if (first) process.write_memory(global_memory.data(first),std::span(data).subspan(8));
	}
	if (message==0x3e8) {
		if (first) dde_commands[first]=second;
		return first;
	}
	const auto pair=global_memory.allocate(2*width);
	if (!pair) return 0;
	std::vector<uint8_t> bytes(2*width);
	std::memcpy(bytes.data(),&first,width);
	std::memcpy(bytes.data()+width,&second,width);
	process.write_memory(global_memory.data(pair),bytes);
	return pair;
}

void NativeWindows::answer_foreign_sends()
{
	const auto stamp=foreign_frames_stamp();
	if (stamp==sends_stamp) return;
	sends_stamp=stamp;
	take_foreign_sends([this](uint64_t window) { return own_window(window)!=nullptr; },
		[this](uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam,const std::vector<uint8_t> &data,bool answered) -> uint64_t {
			if (!std::as_const(objects).window(window)) return 0;
			// A trusted program answers no message other programs send.
			if (sandbox().trusted()) return 0;
			if (guest_question(message)) return answer_guest(window,wparam,lparam);
			// Its sender waits in the other process, which a reply given early reaches with the answer.
			const auto item=std::make_shared<SentMessage>(SentMessage{window,message,wparam,lparam});
			item->from=answered ? UINT32_MAX : 0;
			const auto deliver=[&](uint64_t pointer) {
				arriving=item;
				const auto answer=send(window,message,wparam,pointer);
				arriving.reset();
				return item->replied ? item->result : answer;
			};
			if (message!=0x4a) return deliver(lparam);
			// WM_COPYDATA: the bytes and a COPYDATASTRUCT that points at them live in this process while the window reads them.
			const bool narrow=process.mode()==NativeMode::x86;
			const size_t header=narrow ? 12 : 24;
			const auto address=process.map_memory(std::max<size_t>(4096,(header+data.size()+4095)&~size_t(4095)),PROT_READ|PROT_WRITE);
			try {
				std::vector<uint8_t> bytes(header+data.size());
				const auto put_at=[&](size_t at,uint64_t value,size_t width) { std::memcpy(bytes.data()+at,&value,width); };
				put_at(0,lparam,narrow ? 4 : 8);
				put_at(narrow ? 4 : 8,data.size(),4);
				put_at(narrow ? 8 : 16,data.empty() ? 0 : address+header,narrow ? 4 : 8);
				if (!data.empty()) std::memcpy(bytes.data()+header,data.data(),data.size());
				process.write_memory(address,bytes);
				const auto result=deliver(address);
				process.unmap_memory(address);
				return result;
			} catch (...) {
				process.unmap_memory(address);
				throw;
			}
		});
}

// Where the message that a thread is handling came from, in the numbers of InSendMessageEx.
uint32_t NativeWindows::sent_state(uint32_t thread) const
{
	const auto found=handled.find(thread);
	const auto item=found==handled.end() || found->second.empty() ? nullptr : found->second.back();
	if (!item) return 0;
	return (item->callback ? 4 : item->from ? 1 : 2) | (item->replied ? 8 : 0);
}

std::optional<uint64_t> NativeWindows::send_foreign(uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam,std::chrono::milliseconds timeout)
{
	static constexpr uint32_t pointing[]={0x01,0x0c,0x0d,0x24,0x46,0x47,0x4e,0x81,0x83};
	if (std::find(std::begin(pointing),std::end(pointing),message)!=std::end(pointing)) throw uint32_t(1159);
	std::vector<uint8_t> data;
	if (message==0x4a) {
		// The sender's COPYDATASTRUCT travels as its first word and the bytes it points at.
		if (!lparam) throw uint32_t(87);
		const bool narrow=process.mode()==NativeMode::x86;
		const auto header=process.read_memory(lparam,narrow ? 12 : 24);
		uint64_t value=0,pointer=0;
		uint32_t size=0;
		std::memcpy(&value,header.data(),narrow ? 4 : 8);
		std::memcpy(&size,header.data()+(narrow ? 4 : 8),4);
		std::memcpy(&pointer,header.data()+(narrow ? 8 : 16),narrow ? 4 : 8);
		if (size>(64U<<20) || (size && !pointer)) throw uint32_t(87);
		if (size) data=process.read_memory(pointer,size);
		lparam=value;
	}
	// The owner may send messages of its own to windows here before it answers, as a DDE server does, or hand this process a handle
	// (DuplicateHandle into it), which only the scheduler's services take in: a wait that ends at once runs them.
	return send_foreign_message(window,message,wparam,lparam,data,timeout,[this] {
		serve_sent();
		answer_foreign_sends();
		if (block_hook) block_hook([] { return false; },std::chrono::steady_clock::now());
	});
}

uint32_t NativeWindows::owner(uint64_t window) const
{
	const auto *record=std::as_const(objects).window(window);
	return record ? record->thread : 0;
}

void NativeWindows::queue(Message message,uint32_t kinds)
{
	if (!message.thread) message.thread=message.window ? owner(message.window) : environment.thread_id();
	message.kinds=kinds;
	queue_changed(message.thread,kinds);
	messages.push_back(message);
}

// A program that falls behind finds the notches that came meanwhile in one message, as long as no other input came between them.
void NativeWindows::queue_wheel(const Message &message)
{
	const auto thread=owner(message.window);
	for (auto waiting=messages.rbegin();waiting!=messages.rend();++waiting) {
		if (waiting->thread!=thread || !(waiting->kinds & 0x1407)) continue;
		const int32_t before=int16_t(waiting->wparam>>16),more=int16_t(message.wparam>>16),sum=before+more;
		if (waiting->message!=message.message || waiting->window!=message.window || waiting->lparam!=message.lparam ||
			uint16_t(waiting->wparam)!=uint16_t(message.wparam) || (before<0)!=(more<0) || sum<INT16_MIN || sum>INT16_MAX) break;
		waiting->wparam=uint64_t(uint16_t(sum))<<16 | uint16_t(message.wparam);
		waiting->time=message.time;
		queue_changed(thread,4);
		return;
	}
	queue(message,4);
}

bool NativeWindows::queued_for(uint32_t thread) const
{
	return std::any_of(messages.begin(),messages.end(),[&](const Message &message) { return !message.thread || message.thread==thread; });
}

bool NativeWindows::sent_for(uint32_t thread) const
{
	return std::any_of(sent.begin(),sent.end(),[&](const auto &item) { return item->thread==thread && !item->taken; });
}

void NativeWindows::thread_ended(uint32_t thread)
{
	clipboard_thread_ended(thread);
	handled.erase(thread);
	pen_read.erase(thread);
	std::erase_if(sent,[&](const auto &item) {
		if (item->thread!=thread || item->taken) return false;
		item->result=0;
		item->done=true;
		if (item->release) process.unmap_memory(item->release);
		tell(item->from);
		return true;
	});
}

void NativeWindows::serve_sent()
{
	const auto me=environment.thread_id();
	for (;;) {
		const auto found=std::find_if(sent.begin(),sent.end(),[&](const auto &item) { return item->thread==me && !item->taken; });
		if (found==sent.end()) return;
		const auto item=*found;
		item->taken=true;
		try {
			if (item->answer) {
				const uint64_t arguments[]{item->window,item->message,item->data,item->result};
				const auto result=invoke(item->callback,arguments);
				if (result.stop!=NativeStop::returned) throw result;
				std::erase(sent,item);
				continue;
			}
			const bool stale=item->activation && (item->message==7 ? focus : active)!=item->window;
			arriving=item;
			const auto answer=!stale && objects.window(item->window) ? send(item->window,item->message,item->wparam,item->lparam) : 0;
			arriving.reset();
			// The sender of a message that was replied to has gone on with that answer.
			if (!item->replied) item->result=answer;
			if (item->release) process.unmap_memory(std::exchange(item->release,0));
			if (item->callback) {
				auto back=std::make_shared<SentMessage>(*item);
				back->thread=item->from;
				back->taken=false;
				back->answer=true;
				sent.push_back(back);
				queue_changed(item->from,0x40);
			}
		} catch (...) {
			if (item->release) process.unmap_memory(std::exchange(item->release,0));
			item->done=true;
			std::erase(sent,item);
			tell(item->from);
			throw;
		}
		item->done=true;
		std::erase(sent,item);
		tell(item->from);
	}
}

uint64_t NativeWindows::invalid_owned(uint64_t filter,uint32_t thread) const
{
	return objects.paint_target(filter,thread ? thread : environment.thread_id(),paint_cursor);
}

void NativeWindows::direct_input_change(uint32_t kind,uint32_t code,int32_t value)
{
	auto &journal=direct_input;
	if (kind==RAVEN_INPUT_KEY) {
		if (code>255 || journal.keys[code]==uint8_t(value)) return;
		journal.keys[code]=uint8_t(value);
	} else if (kind==RAVEN_INPUT_BUTTON) {
		const uint32_t bit=1U<<code;
		if (((journal.buttons & bit)!=0)==(value!=0)) return;
		journal.buttons^=bit;
	} else {
		if (!value) return;
		(code==0 ? journal.x : code==1 ? journal.y : journal.z)+=value;
	}
	if (journal.records.size()==RAVEN_INPUT_KEPT) journal.records.pop_front();
	journal.records.push_back({++journal.sequence,message_time(),kind,code,uint32_t(value)});
}

void NativeWindows::direct_input_release()
{
	for (uint32_t code=0;code<256;++code)
		if (direct_input.keys[code]) direct_input_change(RAVEN_INPUT_KEY,code,0);
	for (uint32_t button=0;button<5;++button) direct_input_change(RAVEN_INPUT_BUTTON,button,0);
}

// A compositor that moves the keyboard between two windows of the program reports a leave first. The leave waits a moment, so the
// arrival that follows can be read as the move it is: a popup that never activates does not take the focus from where it was.
void NativeWindows::settle_focus_leave(bool now)
{
	if (!focus_leaving || (!now && std::chrono::steady_clock::now()-focus_left<std::chrono::milliseconds(150))) return;
	focus_leaving=false;
	key_down={}; key_translation.reset();
	direct_input_release();
	set_focus(0);
	activate(0);
}

// A key of the keyboard, or one SendInput typed, to the focus window: its message, raw input and the key state the thread sees.
void NativeWindows::deliver_key(const KeyboardKey &key,bool pressed,bool previous)
{
	const bool modifier=key.code>=0x10 && key.code<=0x12;
	// A modifier already reported through the keymap state is not announced twice.
	if (modifier && ((vk_delivered[key.code] & 0x80)!=0)==pressed) return;
	// ALT makes a key a system key, unless CONTROL is held with it: CTRL+ALT combinations, AltGr among them, are ordinary keys.
	const bool alt=key.code==0x12 || (vk_delivered[0x12] & 0x80),control=key.code==0x11 ? pressed : (vk_delivered[0x11] & 0x80)!=0;
	const bool system=(alt && !control) || key.code==0x79;
	const uint64_t flags=1 | (uint64_t(key.scan & 0xff)<<16) | (uint64_t(key.extended)<<24) | (system && alt ? uint64_t(1)<<29 : 0) |
		(uint64_t(previous)<<30) | (uint64_t(!pressed)<<31);
	const uint32_t message=system ? (pressed ? 0x104U : 0x105U) : (pressed ? 0x100U : 0x101U);
	if (raw_keyboard.registered) raw_keyboard_input(key.scan,key.extended,pressed,key.code,message);
	if (!raw_keyboard.registered || !raw_keyboard.no_legacy)
		queue({focus,key.code,flags,message,message_time(),cursor_x,cursor_y,pressed ? key.character : 0},1);
	record_key(vk_delivered,key.code&255,flags,pressed);
}

// A key the host reports, decoded with the keymap it came after; its release matches its press, as receive does.
void NativeWindows::arrival_key(uint32_t code,bool pressed)
{
	const bool previous=arrival_down[code];
	if (pressed==previous) return;
	const auto key=pressed || !arrival_pressed[code].code ? arrival_map.decode(code) : arrival_pressed[code];
	arrival_down[code]=pressed;
	arrival_pressed[code]=pressed ? key : KeyboardKey{};
	if (!key.code) return;
	record_key(vk_async,key.code&255,(uint64_t(key.scan)<<16) | (uint64_t(key.extended)<<24),pressed);
	if (pressed && (key.code==0x14 || key.code==0x90 || key.code==0x91)) vk_async[key.code]^=1;
}

// The asynchronous key state moves as input arrives, whichever thread reads it later and whether one reads it at all. The keyboard
// leaving the program lets every key it held go: the host reports keys to the window that has the keyboard only.
void NativeWindows::note_arrival(const DesktopEvent &event)
{
	switch (event.kind) {
	case DesktopEventKind::keymap:
		arrival_map.load(event.keymap);
		return;
	case DesktopEventKind::modifiers: {
		arrival_map.modifiers(event.message,uint32_t(event.wparam),uint32_t(event.lparam),uint32_t(event.lparam>>32));
		static constexpr uint32_t scans[3]{0x2a,0x1d,0x38};
		for (uint32_t index=0;index<3;++index) {
			const uint32_t code=0x10+index;
			const bool active=arrival_map.modifier_active(code);
			if (active!=((vk_async[code] & 0x80)!=0)) record_key(vk_async,code,uint64_t(scans[index])<<16,active);
		}
		return;
	}
	case DesktopEventKind::key:
		if (event.message<arrival_down.size() && event.wparam<=1) arrival_key(event.message,event.wparam!=0);
		return;
	case DesktopEventKind::keyboard_focus: {
		std::array<bool,256> held{};
		for (const auto code : event.held_keys)
			if (code<held.size()) held[code]=true;
		for (uint32_t code=0;code<held.size();++code) arrival_key(code,held[code]);
		return;
	}
	case DesktopEventKind::pointer_button: {
		const uint32_t key=event.message==0x110 ? 0x01 : event.message==0x111 ? 0x02 : event.message==0x112 ? 0x04 : 0;
		if (key && event.wparam<=1) vk_async[key]=event.wparam ? (vk_async[key] | 0x80) : (vk_async[key] & 0x7f);
		return;
	}
	case DesktopEventKind::pen:
		if (event.pen) note_pen(*event.pen);
		return;
	default:
		return;
	}
}

void NativeWindows::receive(const DesktopEvent &event)
{
	if (placing_pointer && (event.kind==DesktopEventKind::pointer_motion || event.kind==DesktopEventKind::pointer_button ||
		event.kind==DesktopEventKind::pointer_wheel || event.kind==DesktopEventKind::pointer_relative || event.kind==DesktopEventKind::key ||
		event.kind==DesktopEventKind::pen)) {
		held_input.push_back(event);
		return;
	}
	// A key means one of the program's windows still has the keyboard, so a pending leave did not happen after all.
	if (event.kind==DesktopEventKind::key) focus_leaving=false;
	else if (event.kind!=DesktopEventKind::keyboard_focus) settle_focus_leave(false);
	if (event.kind==DesktopEventKind::pen) { receive_pen(event); return; }
	if (event.kind==DesktopEventKind::keyboard_focus) trace_focus("the keyboard comes to",event.window);
	if (menu_event(event) || guest_keyboard(event) || guest_event(event)) return;
	if (event.kind==DesktopEventKind::message) { post(event.window,event.message,event.wparam,event.lparam); return; }
	if (event.kind==DesktopEventKind::keymap) {
		const auto before=keyboard_map.layout().handle;
		keyboard_map.load(event.keymap); key_translation.reset();
		keyboard_layout_changed(before);
		return;
	}
	if (event.kind==DesktopEventKind::composition) { receive_composition(event); return; }
	if (event.kind==DesktopEventKind::modifiers) {
		const auto before=keyboard_map.layout().handle;
		keyboard_map.modifiers(event.message,uint32_t(event.wparam),uint32_t(event.lparam),uint32_t(event.lparam>>32));
		keyboard_layout_changed(before);
		if (std::getenv("RAVEN_TRACE_KEYS"))
			fprintf(stderr,"modifiers taken: focus %llx shift %d control %d alt %d\n",(unsigned long long)focus,int(keyboard_map.modifier_active(0x10)),
				int(keyboard_map.modifier_active(0x11)),int(keyboard_map.modifier_active(0x12)));
		// A virtual keyboard reports modifiers without key events; the guest still sees them go down and up.
		if (focus && std::as_const(objects).window(focus) && messages.size()<9990) {
			static constexpr uint32_t scans[3]{0x2a,0x1d,0x38};
			for (uint32_t index=0;index<3;++index) {
				const uint32_t code=0x10+index;
				const bool active=keyboard_map.modifier_active(code),down=(vk_delivered[code] & 0x80)!=0;
				if (active==down) continue;
				const bool system=(code==0x12 || (vk_delivered[0x12] & 0x80)) && (code==0x11 ? !active : !(vk_delivered[0x11] & 0x80));
				const uint64_t lparam=1 | (uint64_t(scans[index])<<16) | (uint64_t(!active)<<30) | (uint64_t(!active)<<31) | (system ? uint64_t(1)<<29 : 0);
				record_key(vk_delivered,code,lparam,active);
				direct_input_change(RAVEN_INPUT_KEY,scans[index],active ? 0x80 : 0);
				const uint32_t message=active ? (system ? 0x104U : 0x100U) : (system ? 0x105U : 0x101U);
				if (raw_keyboard.registered) raw_keyboard_input(scans[index],false,active,code,message);
				if (!raw_keyboard.registered || !raw_keyboard.no_legacy)
					queue({focus,code,lparam,message,message_time(),cursor_x,cursor_y,0},1);
			}
		}
		return;
	}
	if (event.kind==DesktopEventKind::keyboard_focus) {
		std::array<bool,256> initial{};
		for (const auto code : event.held_keys) {
			if (code>=initial.size() || initial[code]) throw std::runtime_error("invalid initial keyboard key state");
			initial[code]=true;
		}
		if (!event.window && !event.held_keys.empty())
			throw std::runtime_error("keyboard focus requires its visible guest window");
		// The keyboard moving between two windows of the program (a leave of one came just before) can carry a key pressed while it moved:
		// the compositor reports it as held on arrival and never sends its press. That press is the program's, so it is delivered.
		const bool moving=focus_leaving;
		const auto before=key_down;
		const auto deliver_moving_keys=[&] {
			if (!moving || !focus || !std::as_const(objects).window(focus)) return;
			for (size_t code=0;code<initial.size();++code)
				if (initial[code] && !before[code]) {
					key_down[code]=false;
					receive({event.window ? event.window : focus,uint32_t(code),1,0,DesktopEventKind::key});
				}
		};
		// The host can give the focus to a window the program hides or destroys before the event is read; there is nothing to focus then.
		if (event.window && (!std::as_const(objects).window(event.window) || !std::as_const(objects).window(event.window)->visible)) {
			// A popup gone before the compositor focused it does not take the focus either: the program's focus stays.
			if (focus && std::as_const(objects).window(focus) && objects.window_visible(focus)) {
				focus_leaving=false;
				key_down=initial; key_translation.reset();
				deliver_moving_keys();
			} else {
				settle_focus_leave(true);
			}
			return;
		}
		if (!event.window && event.held_keys.empty() && focus) {
			// The keys the program saw pressed stay recorded until the leave turns out to be real.
			focus_leaving=true;
			focus_left=std::chrono::steady_clock::now();
			return;
		}
		// Windows never gives the keyboard to a window that does not activate (WS_EX_NOACTIVATE) or to an owned popup without a caption
		// (a completion list, a menu, a dropdown): the compositor focusing one as it appears leaves the program's focus where it is.
		if (event.window && focus && std::as_const(objects).window(focus) && objects.window_visible(focus)) {
			const auto *target=std::as_const(objects).window(event.window);
			const bool passive=(target->ex_style & 0x08000000U) || ((target->style & 0x80000000U) && target->owner && (target->style & 0x00c00000U)!=0x00c00000U);
			if (passive && objects.window_root(focus)!=event.window) {
				focus_leaving=false;
				key_down=initial; key_translation.reset();
				deliver_moving_keys();
				return;
			}
		}
		focus_leaving=false;
		key_down=initial; key_translation.reset();
		if (!event.window) { set_focus(0); activate(0); }
		else if (!focus || objects.window_root(focus)!=event.window) set_focus(event.window);
		tell_text_place();
		deliver_moving_keys();
		return;
	}
	if (event.kind==DesktopEventKind::key) {
		// Keys go to the focus window whichever of the program's host windows the compositor reports them on. The compositor sends keys
		// only to the program that has the keyboard, so a key that comes without a window (the keyboard appeared after the compositor
		// focused the window and no enter followed) is the program's too. With no focus left (a dialog ended by the previous key), the
		// key goes nowhere.
		if (!focus || !std::as_const(objects).window(focus) || !objects.window_visible(focus)) {
			if (event.message<key_down.size()) key_down[event.message]=event.wparam!=0;
			return;
		}
		if (event.wparam>1 || event.message>=key_down.size() || messages.size()>=10000)
			throw std::runtime_error("invalid native keyboard event or queue exhaustion");
		const bool pressed=event.wparam!=0,previous=key_down[event.message];
		if (!pressed && !previous) return;
		const auto key=pressed || !key_pressed[event.message].code ? keyboard_map.decode(event.message) : key_pressed[event.message];
		key_down[event.message]=pressed;
		key_pressed[event.message]=pressed ? key : KeyboardKey{};
		if (key.scan && key.scan<0x80) direct_input_change(RAVEN_INPUT_KEY,key.scan | (key.extended ? 0x80U : 0),pressed ? 0x80 : 0);
		if (key.code) deliver_key(key,pressed,previous);
		return;
	}
	if (event.kind==DesktopEventKind::resize) {
		// The host's configured size applies to resizable windows and to a requested maximization.
		const auto *window=std::as_const(objects).window(event.window);
		if (!window || window->parent || !(window->style & (0x40000U | 0x01000000U)) || event.x<=0 || event.y<=0) return;
		DesktopRect outer{window->outer.left,window->outer.top,window->outer.left+event.x,window->outer.top+event.y};
		// The size the host gives a window it shows maximized is the work area's.
		if ((window->style & 0x01000000U) && event.wparam) {
			const auto on=objects.nonclient_metrics().nearest_monitor(window->outer);
			objects.set_work_area(on,event.x,event.y);
			outer=objects.nonclient_metrics().monitor(on).work;
		}
		if (outer.left==window->outer.left && outer.top==window->outer.top && outer.right==window->outer.right && outer.bottom==window->outer.bottom)
			return;
		// The compositor already resized the host window, so it stays and receives the next frame at the new size.
		keep_host_window=true;
		try { place_window(event.window,outer,0,0x14); } catch (...) { keep_host_window=false; throw; }
		keep_host_window=false;
		return;
	}
	if (event.kind==DesktopEventKind::moved) { follow_monitor(event.window,event.x,event.y); return; }
	if (event.kind==DesktopEventKind::pointer_leave) {
		// The pointer went over another program's window: the window that asked to know gets WM_MOUSELEAVE, and the point under the
		// cursor is no longer one of this program's windows, so a tooltip polling it hides.
		pointer_away=true;
		track_pointer(0);
		return;
	}
	if (event.kind==DesktopEventKind::pointer_relative) {
		// The mouse's own movement: once the host reports it, raw input uses it rather than the change of the pointer position.
		raw_mouse.relative=true;
		if (raw_mouse.registered) raw_mouse_input(event.x,event.y,0,0);
		direct_input_change(RAVEN_INPUT_AXIS,0,event.x);
		direct_input_change(RAVEN_INPUT_AXIS,1,event.y);
		return;
	}
	if (event.kind==DesktopEventKind::pointer_wheel) {
		// The wheel goes to the window under the pointer, as Windows scrolls inactive windows by default, with the screen position of
		// the pointer; to the focus window when the pointer is over none of the program's.
		const auto *source=std::as_const(objects).window(event.window);
		if (!source || messages.size()>=10000) return;
		const auto x=int64_t(source->outer.left)+event.x,y=int64_t(source->outer.top)+event.y;
		if (x<INT16_MIN || x>INT16_MAX || y<INT16_MIN || y>INT16_MAX) return;
		uint64_t target=capture && std::as_const(objects).window(capture) ? capture : 0;
		if (!target && source->visible && x>=source->outer.left && y>=source->outer.top && x<source->outer.right && y<source->outer.bottom)
			target=pointer_child(event.window,int32_t(x),int32_t(y));
		if (!target || !objects.window_visible(target)) target=focus;
		if (!target || !std::as_const(objects).window(target)) return;
		const auto delta=uint64_t(uint16_t(int16_t(int32_t(event.message))));
		if (raw_mouse.registered) raw_mouse_input(0,0,event.wparam ? 0x800 : 0x400,int16_t(int32_t(event.message)));
		if (!event.wparam) direct_input_change(RAVEN_INPUT_AXIS,2,int16_t(int32_t(event.message)));
		queue_wheel({target,(delta<<16)|mouse_buttons|keyboard_map.mouse_modifiers(),uint16_t(x)|(uint64_t(uint16_t(y))<<16),event.wparam ? 0x20eU : 0x20aU,message_time(),int32_t(x),int32_t(y)});
		return;
	}
	if (event.x<INT16_MIN || event.x>INT16_MAX || event.y<INT16_MIN || event.y>INT16_MAX)
		throw std::runtime_error("pointer coordinates exceed the guest message contract");
	pointer_away=false;
	uint32_t message=0x200,buttons=mouse_buttons;
	if (event.kind==DesktopEventKind::pointer_button) {
		uint32_t mask=0;
		if (event.message==0x110) { mask=1; message=0x201; }
		else if (event.message==0x111) { mask=2; message=0x204; }
		else if (event.message==0x112) { mask=16; message=0x207; }
		else throw std::runtime_error("unsupported pointer button");
		if (event.wparam>1) throw std::runtime_error("invalid pointer button state");
		// A program that exchanged the buttons gets the left one's messages from the right one and the other way round.
		if (mask!=16 && objects.nonclient_metrics().swapped_buttons) { mask^=3; message^=5; }
		if (event.wparam) buttons|=mask; else { buttons&=~mask; ++message; }
	}
	// RAVEN_TRACE_TIME stamps each pointer event as the host hands it over, to follow its way to the guest and the screen.
	static const bool trace_time=std::getenv("RAVEN_TRACE_TIME")!=nullptr;
	if (trace_time)
		fprintf(stderr,"t=%lld pointer %x at %d,%d\n",(long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
			message,event.x,event.y);
	static const bool trace_buttons=std::getenv("RAVEN_TRACE_MSG")!=nullptr;
	if (trace_buttons && event.kind==DesktopEventKind::pointer_button)
		fprintf(stderr,"button %x on %llx at %d,%d capture %llx\n",message,(unsigned long long)event.window,event.x,event.y,(unsigned long long)capture);
	// DirectInput's buttons: left, right and middle.
	const auto direct_buttons=[&] {
		static constexpr uint32_t masks[3]{1,2,16};
		for (uint32_t button=0;button<3;++button) direct_input_change(RAVEN_INPUT_BUTTON,button,(buttons & masks[button]) ? 0x80 : 0);
	};
	if (!event.window && event.kind==DesktopEventKind::pointer_button) { direct_buttons(); mouse_buttons=buttons; return; }
	const auto *window=std::as_const(objects).window(event.window);
	if (!window || !window->visible) throw std::runtime_error("pointer event targets an unavailable guest window");
	if (messages.size()>=10000) throw std::runtime_error("guest input queue limit reached");
	const auto x=int64_t(window->outer.left)+event.x,y=int64_t(window->outer.top)+event.y;
	if (x<INT32_MIN || x>INT32_MAX || y<INT32_MIN || y>INT32_MAX)
		throw std::runtime_error("guest cursor coordinates overflow");
	if (raw_mouse.registered) {
		// The raw report carries the movement of the host pointer and the buttons that changed: down and up flags for left, right, middle.
		const int64_t dx=raw_mouse.have_position && !raw_mouse.relative ? x-raw_mouse.x : 0,dy=raw_mouse.have_position && !raw_mouse.relative ? y-raw_mouse.y : 0;
		raw_mouse.x=x; raw_mouse.y=y; raw_mouse.have_position=true;
		uint32_t button_flags=0;
		const uint32_t changed=buttons^mouse_buttons;
		if (changed & 1) button_flags|=(buttons & 1) ? 0x1 : 0x2;
		if (changed & 2) button_flags|=(buttons & 2) ? 0x4 : 0x8;
		if (changed & 16) button_flags|=(buttons & 16) ? 0x10 : 0x20;
		if (dx || dy || button_flags) raw_mouse_input(dx,dy,button_flags,0);
	}
	if (direct_input.have_position && !raw_mouse.relative) {
		direct_input_change(RAVEN_INPUT_AXIS,0,int32_t(x-direct_input.pointer_x));
		direct_input_change(RAVEN_INPUT_AXIS,1,int32_t(y-direct_input.pointer_y));
	}
	direct_input.pointer_x=x; direct_input.pointer_y=y; direct_input.have_position=true;
	direct_buttons();
	mouse_buttons=buttons; cursor_x=int32_t(x); cursor_y=int32_t(y);
	if (raw_mouse.registered && raw_mouse.no_legacy) return;
	if (frame_drag.window) {
		// The drag of a tool window's caption follows the pointer until the button goes up, wherever the pointer is over the program.
		if (!std::as_const(objects).window(frame_drag.window) || !(buttons & 1)) {
			frame_drag.window=0;
		} else if (message==0x200) {
			const int32_t dx=int32_t(x)-frame_drag.start_x,dy=int32_t(y)-frame_drag.start_y;
			const auto &origin=frame_drag.origin;
			place_window(frame_drag.window,{origin.left+dx,origin.top+dy,origin.right+dx,origin.bottom+dy},0,0x1 | 0x4 | 0x10);
			return;
		}
	}
	if (scroll_drag.window && (message==0x200 || message==0x202 || message==0x201) && scroll_motion(message,int32_t(x),int32_t(y))) return;
	if (capture && !std::as_const(objects).window(capture)) capture=0;
	// The event is placed before any input read while the program handles the messages sent for it: the cursor a move asks the window
	// for, the activation a press brings. A program that reads its queue from there would otherwise find the events that came after
	// queued ahead of this one, and a move from before a press would reach it after the press, saying no button is held.
	if (!placing_pointer) {
		placing_pointer=true;
		try {
			place_pointer(event,message,buttons,x,y);
		} catch (...) {
			placing_pointer=false;
			held_input.clear();
			throw;
		}
		release_held_input();
		return;
	}
	place_pointer(event,message,buttons,x,y);
}

static bool trace_buttons_enabled()
{
	static const bool enabled=std::getenv("RAVEN_TRACE_MSG")!=nullptr;
	return enabled;
}

uint64_t NativeWindows::host_owner(const DesktopWindow &window) const
{
	if (window.owner) return objects.window_root(window.owner);
	if (window.shown_on) return objects.window_root(window.shown_on);
	// A page engine gives its drop-down lists and tooltips no owner, but never the keyboard either: they belong to the window its thread
	// works in, which lies in another process's.
	if (!holders.empty() && !window.parent && (window.style & 0x80000000U) && (window.style & 0x00c00000U)!=0x00c00000U && (window.ex_style & 0x08000080U)) {
		for (const auto used : {capture,focus,active})
			if (const auto root=used ? objects.window_root(used) : 0; root && holders.contains(root)) return root;
		if (holders.contains(pointer_holder)) return pointer_holder;
	}
	// A tool window that is a popup without a caption and has no owner, as Qt makes its tooltips, opens over the window the program
	// placed it on: the topmost window shown under its top left corner, or else the active window. A compositor that places windows
	// itself would put it anywhere.
	const bool tip=!window.parent && (window.ex_style & 0x80U) && (window.style & 0x80000000U) && (window.style & 0x00c00000U)!=0x00c00000U;
	if (!tip) return 0;
	const auto windows=top_level_windows();
	for (auto candidate=windows.rbegin();candidate!=windows.rend();++candidate) {
		const auto *other=std::as_const(objects).window(*candidate);
		if (!other || other==&window || !host_windows.contains(*candidate) || !objects.window_visible(*candidate)) continue;
		if (window.outer.left>=other->outer.left && window.outer.left<other->outer.right && window.outer.top>=other->outer.top &&
			window.outer.top<other->outer.bottom)
			return *candidate;
	}
	const auto *focused=std::as_const(objects).window(active);
	return focused && focused!=&window && host_windows.contains(active) ? active : 0;
}

bool NativeWindows::shown_on_owner(const DesktopWindow &window) const
{
	const auto owner=host_owner(window);
	if (!owner || window.parent || !objects.window_visible(owner))
		return false;
	return ((window.style & 0x80000000U) && (window.style & 0x00c00000U)!=0x00c00000U) || (window.ex_style & 0x80U);
}

void NativeWindows::release_held_input()
{
	placing_pointer=false;
	while (!held_input.empty()) {
		const auto next=held_input.front();
		held_input.pop_front();
		receive(next);
	}
}

void NativeWindows::place_pointer(const DesktopEvent &event,uint32_t message,uint32_t buttons,int64_t x,int64_t y)
{
	const auto target=capture ? capture : pointer_child(event.window,int32_t(x),int32_t(y));auto *window=objects.window(target);
	// The holder's own part is its process's, which kept what is not a guest's.
	if (!window || window->stand_in || !objects.window_visible(target)) return;
	track_pointer(target);
	const bool inset=window->x!=window->outer.left || window->y!=window->outer.top ||
		int64_t(window->width)!=int64_t(window->outer.right)-window->outer.left ||
		int64_t(window->height)!=int64_t(window->outer.bottom)-window->outer.top;
	const bool inside=x>=window->outer.left && y>=window->outer.top && x<window->outer.right && y<window->outer.bottom;
	const auto hit=!capture && inset && inside ? send(target,0x84,0,uint16_t(x)|(uint64_t(uint16_t(y))<<16)) : 1;
	window=objects.window(target);
	if (trace_buttons_enabled() && message!=0x200)
		fprintf(stderr,"button %x target %llx hit %llx visible %d\n",message,(unsigned long long)target,(unsigned long long)hit,
			window && objects.window_visible(target) ? 1 : 0);
	if (!window || !objects.window_visible(target) || !hit) return;
	// A pen's press asked already, before the program heard of it.
	if (!capture && !event.lparam && (message==0x201 || message==0x204 || message==0x207 || message==0x20b)) {
		if (!press_reaches(target,uint16_t(hit),message)) return;
		window=objects.window(target);
		if (!window || !objects.window_visible(target)) return;
	}
	// Unless the mouse is captured, the window under the pointer chooses the cursor before the mouse message arrives.
	if (!capture && (message==0x200 || message==0x201 || message==0x204 || message==0x207)) {
		send(target,0x20,target,uint16_t(hit)|(uint64_t(message)<<16));
		window=objects.window(target);
		if (!window || !objects.window_visible(target)) return;
	}
	// Scroll bars and the frame may run a loop of their own that waits for the release, so what was held goes in first.
	if (hit!=1 && placing_pointer) release_held_input();
	if ((hit==6 || hit==7) && scroll_pointer(target,hit,message,int32_t(x),int32_t(y))) return;
	// Outside the client area the window hears the WM_NC* form of the message, with the hit code and the screen position; the default
	// procedure runs the frame from it, so a program that draws its own caption can take the press first.
	if (hit!=1) {
		if (messages.size()>=10000) throw std::runtime_error("guest input queue limit reached");
		const auto nonclient=message-0x200+0xa0;
		Message input{target,hit,uint16_t(x)|(uint64_t(uint16_t(y))<<16),nonclient,message_time(),int32_t(x),int32_t(y)};
		input.extra=event.lparam;
		if (nonclient==0xa0 && !messages.empty() && messages.back().message==0xa0 && messages.back().window==target) {
			const auto thread=messages.back().thread;
			messages.back()=input;
			messages.back().thread=thread;
			messages.back().kinds=2;
			queue_changed(thread,2);
			return;
		}
		queue(input,nonclient==0xa0 ? 2 : 4);
		return;
	}
	// A second press of the same button on the same window within the double-click time and rectangle (SM_CXDOUBLECLK, 4 by 4)
	// is a double click when the window's class asks for them (CS_DBLCLKS); the press after a double click starts over.
	if (message==0x201 || message==0x204 || message==0x207) {
		const auto now=message_time();
		const auto *type=objects.window_class(window->class_id);
		const bool again=last_press.window==target && last_press.message==message && now-last_press.time<=double_click_time &&
			std::abs(int64_t(x)-last_press.x)<=objects.nonclient_metrics().scaled(objects.nonclient_metrics().double_click_x)/2 &&
			std::abs(int64_t(y)-last_press.y)<=objects.nonclient_metrics().scaled(objects.nonclient_metrics().double_click_y)/2;
		if (again && type && (type->style & 8)) { message+=2; last_press={}; }
		else last_press={target,message,now,int32_t(x),int32_t(y)};
	}
	if ((message==0x201 || message==0x204 || message==0x207) && window->parent && !(window->ex_style & 4)) {
		for (auto parent=window->parent;parent;) {
			const auto *ancestor=std::as_const(objects).window(parent);if (!ancestor) break;
			const auto next=ancestor->parent;
			send(parent,0x210,message,uint16_t(x-ancestor->x)|(uint64_t(uint16_t(y-ancestor->y))<<16));
			parent=next;
		}
		window=objects.window(target);if (!window || !objects.window_visible(target)) return;
	}
	if (messages.size()>=10000) throw std::runtime_error("guest input queue limit reached");
	Message input{target,buttons|keyboard_map.mouse_modifiers(),uint16_t(x-window->x)|(uint64_t(uint16_t(y-window->y))<<16),message,message_time(),
		int32_t(x),int32_t(y)};
	input.extra=event.lparam;
	// As on Windows, a move the program has not retrieved yet is replaced by the newer one rather than queued after it: a program slow
	// to handle each move (a paint program drawing along the pointer) would otherwise fall ever further behind and never reach WM_PAINT.
	// The messages the program posted meanwhile do not stand between the two, as Windows keeps the pending move apart from the posted
	// messages: only another input message of the same thread, a button or a key, keeps the older move as it is.
	if (message==0x200) {
		const uint32_t owner_thread=owner(target);
		for (auto pending=messages.rbegin();pending!=messages.rend();++pending) {
			if (pending->thread!=owner_thread || !(pending->kinds & 7U)) continue;
			if (pending->message!=0x200 || pending->window!=target || pending->wparam!=input.wparam) break;
			const auto thread=pending->thread;
			*pending=input;
			pending->thread=thread;
			pending->kinds=2;
			queue_changed(thread,2);
			return;
		}
	}
	queue(input,message==0x200 || message==0xa0 ? 2 : 4);
}

NativeWindows::Modifiers NativeWindows::modifier_state() const
{
	return Modifiers{(vk_state[0x10] & 0x80)!=0,(vk_state[0x11] & 0x80)!=0,(vk_state[0x12] & 0x80)!=0};
}

uint64_t NativeWindows::retrieve(std::span<const uint64_t> args,bool blocking,
	const std::function<void(uint64_t,std::span<const uint8_t>)> *beside)
{
	// Beside the turn no procedure of the guest can run: a retrieval that would call one, a hook, a message another thread or process
	// sent, input to be received first or taken now, goes to the turn and is done there from the start.
	const bool alone=beside!=nullptr;
	if (alone && (blocking || has_hook(2) || has_hook(3) || has_hook(7))) throw ApiNeedsTurn{};
	const auto write=[&](uint64_t address,std::span<const uint8_t> bytes) {
		if (alone) (*beside)(address,bytes);
		else process.write_memory(address,bytes);
	};
	const auto layout=message_layout(process.mode()==NativeMode::x86);
	// A 32-bit (HWND)-1 selects thread messages exactly like its 64-bit sign extension.
	const auto window=process.mode()==NativeMode::x86 && args[1]==UINT32_MAX ? UINT64_MAX : args[1];
	const auto minimum=uint32_t(args[2]),maximum=uint32_t(args[3]);
	if (window && window!=UINT64_MAX && !std::as_const(objects).window(window)) throw uint32_t(1400);
	if ((minimum || maximum) && (minimum>maximum || maximum>0xffff)) throw uint32_t(87);
	const auto flags=blocking ? 1U : uint32_t(args[4]);
	if (flags & ~0x1dff0003U) throw uint32_t(87);
	const auto kinds=flags>>16 ? flags>>16 : 0x1dffU;
	const auto seen=(kinds | 8U) & ((minimum || maximum || (flags>>16)) ? ~0x100U : UINT32_MAX);
	flush_dirty();
	const auto me=environment.thread_id();
	const auto matches=[&](const Message &message) {
		return (!message.thread || message.thread==me) && (message.kinds & kinds) &&
			(!window || (window==UINT64_MAX ? !message.window : message.window==window || objects.is_child(window,message.window))) &&
			(message.message==0x12 || (!minimum && !maximum) || (message.message>=minimum && message.message<=maximum));
	};
	for (;;) {
		collect_input(std::chrono::milliseconds(0));
		if (alone && pending_for(me)) throw ApiNeedsTurn{};
		deliver_pending();
		// A message that carries memory takes a block of the guest's heap, which only the turn can call.
		if (alone && (kinds & 0x8) && foreign_frames_stamp()!=posts_stamp) throw ApiNeedsTurn{};
		if (kinds & 0x8) { import_foreign_posts(); deliver_pending(); }
		if (guests_ended()) {
			if (alone) throw ApiNeedsTurn{};
			destroy_ended_guests();
		}
		if (alone && (kinds & 0x40) && foreign_frames_stamp()!=sends_stamp) throw ApiNeedsTurn{};
		if (kinds & 0x40) answer_foreign_sends();
		// Messages sent from other threads run before anything is retrieved, as they do while a Windows thread pumps its queue.
		if (alone && (kinds & 0x40) && sent_for(me)) throw ApiNeedsTurn{};
		if (kinds & 0x40) serve_sent();
		if ((kinds & 6) && pen_for_mouse_loop(window,minimum,maximum,alone)) {
			if (alone) throw ApiNeedsTurn{};
			continue;
		}
		auto found=std::find_if(messages.begin(),messages.end(),matches);
		const auto quit=(kinds & 0x108) ? quits.find(me) : quits.end();
		if (found!=messages.end() || quit!=quits.end()) {
			const auto value=found!=messages.end() ? *found : Message{0,quit->second,0,0x12,message_time(),cursor_x,cursor_y};
			std::vector<uint8_t> bytes(layout.size);
			put(bytes,0,value.window,layout.pointer); put(bytes,layout.message,value.message,4);
			put(bytes,layout.wparam,value.wparam,layout.pointer); put(bytes,layout.lparam,value.lparam,layout.pointer);
			put(bytes,layout.time,value.time,4);
			put(bytes,layout.x,uint32_t(value.x),4); put(bytes,layout.y,uint32_t(value.y),4);
			const bool pointed=(value.message>=0x200 && value.message<=0x20e) || (value.message>=0xa0 && value.message<=0xad);
			const bool input=(value.message>=0x200 && value.message<=0x20e) || (value.message>=0x100 && value.message<=0x109) || value.pen;
			// Taking input tells the scheduler, which only the turn does.
			if (alone && (flags & 1U) && input_taken && input) throw ApiNeedsTurn{};
			write(args[0],bytes);
			if ((flags & 1U) && input_taken && input)
				input_taken();
			if (value.pen) pen_read[me]=value.pen;
			if ((flags & 1U) && (pointed || value.pen)) message_extra_info()=value.extra;
			// RAVEN_TRACE_MSG also follows what each retrieval returns, with the filter it was asked with.
			static const char *const trace_retrieval=std::getenv("RAVEN_TRACE_MSG");
			if (trace_retrieval)
				fprintf(stderr,"get %llx %x filter %llx %x-%x %s\n",(unsigned long long)value.window,value.message,(unsigned long long)window,minimum,maximum,
					(flags & 1U) ? "remove" : "peek");
			if (value.message>=0x100 && value.message<=0x105 && value.message!=0x102 && value.message!=0x103) {
				key_translation=value;
				// Key state seen by GetKeyState follows the messages the thread has retrieved, not the physical keys.
				if (flags & 1U) {
					const auto code=uint32_t(value.wparam & 255);
					const bool down=value.message==0x100 || value.message==0x104;
					const bool repeat=(value.lparam>>30) & 1;
					// VK_PROCESSKEY stands for what an input method made of its keys, and is not held.
					if (code!=0xe5) record_key(vk_state,code,value.lparam,down);
					if (down && !repeat && (code==0x14 || code==0x90 || code==0x91)) vk_state[code]^=1;
				}
			}
			// The buttons seen by GetKeyState likewise follow the pointer messages retrieved.
			if ((flags & 1U) && ((value.message>=0x200 && value.message<=0x20e) || (value.message>=0x2a0 && value.message<=0x2a3)))
				mouse_keys(vk_state,value.wparam);
			// A click takes the menu bar away from an ALT that is still held; so does the keyboard going elsewhere.
			if ((flags & 1U) && (value.message==0x201 || value.message==0x204 || value.message==0x207 || value.message==0x20b ||
				value.message==0xa1 || value.message==0xa4 || value.message==0xa7 || value.message==0xab)) menu_key=0;
			if (flags & 1U) retrieved[me]={value.time,value.x,value.y};
			if (flags & 1U) { if (found!=messages.end()) messages.erase(found); else quits.erase(me); }
			if (value.message!=0x12) {
				// Keyboard and mouse hooks may swallow the message; the get-message hook only observes it.
				if (has_hook(2) && (value.message>=0x100 && value.message<=0x105) && (flags & 1U) &&
					call_hooks(2,0,value.wparam,value.lparam)) continue;
				if (has_hook(7) && value.message>=0x200 && value.message<=0x20e && (flags & 1U)) {
					const size_t width=process.mode()==NativeMode::x86 ? 4 : 8;
					std::vector<uint8_t> hook(32);
					put(hook,0,uint32_t(value.x),4); put(hook,4,uint32_t(value.y),4); put(hook,8,value.window,width); put(hook,8+width,1,4);
					const auto at=scratch_allocate(hook.size()); process.write_memory(at,hook);
					if (call_hooks(7,0,value.message,at)) continue;
				}
				if (has_hook(3)) call_hooks(3,0,(flags & 1U) ? 1 : 0,args[0]);
			}
			queue_status(me,seen,true);
			return blocking && value.message==0x12 ? 0 : 1;
		}
		// WM_TIMER ranks below input and paint, so it is only generated when neither is waiting.
		if (found==messages.end() && quit==quits.end()) {
			const auto before=messages.size();
			// A paint waiting holds the timers back only from a retrieval that would take it.
			const bool paint_eligible=(kinds & 0x20) && ((!minimum && !maximum) || (minimum<=0x0f && maximum>=0x0f));
			if ((kinds & 0x10) && (!paint_eligible || !invalid_owned(window))) post_due_timers();
			if (messages.size()!=before) continue;
		}
		const auto paint=(kinds & 0x20) && ((!minimum && !maximum) || (minimum<=0x0f && maximum>=0x0f)) ? invalid_owned(window) : 0;
		if (paint) {
			if (std::getenv("RAVEN_TRACE_PAINT")) {
				std::cerr << "paint " << std::hex << paint << " pending";
				for (const auto handle : objects.window_handles())
					if (const auto *other = std::as_const(objects).window(handle); other && !other->update.empty())
						std::cerr << ' ' << handle << (objects.window_visible(handle) ? "" : "(hidden)");
				std::cerr << std::dec << "\n";
			}
			paint_cursor=paint;
			std::vector<uint8_t> bytes(layout.size);
			put(bytes,0,paint,layout.pointer); put(bytes,layout.message,0x0f,4); put(bytes,layout.time,message_time(),4);
			write(args[0],bytes);
			queue_status(me,seen,true);
			return 1;
		}
		if (!blocking) { queue_status(me,seen,true); mark_quiet(me); return 0; }
		if (std::chrono::steady_clock::now()>=deadline) throw NativeResult{NativeStop::timeout,0,0,0};
		// RAVEN_DUMP_WINDOWS lists the windows once, after nine seconds or after as many seconds as its value names.
		if (const char *dump=std::getenv("RAVEN_DUMP_WINDOWS"); dump && !dumped && std::chrono::steady_clock::now()-started>std::chrono::seconds(std::max(9,std::atoi(dump)))) { dumped=true; dump_windows(); }
		// RAVEN_DUMP_WINDOWS_ON names a file: whenever it is touched every process lists its windows again.
		if (const char *trigger=std::getenv("RAVEN_DUMP_WINDOWS_ON")) {
			static timespec dumped_at{};
			struct stat touched{};
			if (::stat(trigger,&touched)==0 && (touched.st_mtim.tv_sec!=dumped_at.tv_sec || touched.st_mtim.tv_nsec!=dumped_at.tv_nsec)) {
				dumped_at=touched.st_mtim;
				dump_windows();
			}
		}
		caret_idle();
		scroll_idle();
		flush_dirty();
		deliver_pending();
		if (message_wait) {
			auto until=std::min(deadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(20));
			for (const auto &timer : timers) until=std::min(until,timer.due);
			if (caret && caret->hidden<=0 && !caret->blank) until=std::min(until,caret->next);
			if (scroll_drag.window) until=std::min(until,scroll_drag.next);
			until=foreign_look(until);
			message_wait([&] {
				// Collect host input without invoking a guest procedure while the scheduler checks another thread.
				queue_status(me,0,false);
				return pending_for(me) || ((kinds & 0x40) && sent_for(me)) || (foreign_kinds(me) & kinds) ||
					((kinds & 0x108) && quits.contains(me)) || std::any_of(messages.begin(),messages.end(),matches) ||
					((kinds & 6) && pen_for_mouse_loop(window,minimum,maximum,true)) ||
					((kinds & 0x20) && ((!minimum && !maximum) || (minimum<=0x0f && maximum>=0x0f)) && invalid_owned(window,me));
			},until);
			continue;
		}
		if (presentation.poll && presentation.descriptor && idle_until && presentation.descriptor()>=0) {
			wait_idle(deadline);
		} else if (presentation.poll) {
			const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now());
			collect_input(std::min(remaining,std::chrono::milliseconds(20)));
			deliver_pending();
		} else std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

// What makes the peek go whole: host input or events to take in, messages other processes posted or sent, messages other threads sent
// this one, drawing to present, a timer of the thread due, a focus leaving, frames other processes draw, hooks to call; and a message
// of input, which moves the key state. Those change only under the whole lock, which the shared one keeps away while they are read.
std::optional<uint64_t> NativeWindows::peek_shared(std::span<const uint64_t> args,
	const std::function<void(uint64_t,std::span<const uint8_t>)> &write)
{
	const auto me=environment.thread_id();
	const auto now=std::chrono::steady_clock::now();
	const auto stamp=foreign_frames_stamp();
	// Without a host connection there is nothing to take in; one that cannot tell is polled.
	if (!me || (presentation.poll && !presentation.quiet) || has_hook(2) || has_hook(3) || has_hook(7) || !pending_events.empty() ||
		!held_input.empty() || !dirty_roots.empty() || !holders.empty() || !guests.empty() || focus_leaving ||
		stamp!=posts_stamp || stamp!=sends_stamp || stamp!=foreign_stamp ||
		sent_for(me) || std::any_of(foreign_frames.begin(),foreign_frames.end(),[](const auto &entry) { return entry.second!=0; }) ||
		std::any_of(timers.begin(),timers.end(),[&](const Timer &timer) { return (!timer.thread || timer.thread==me) && timer.due<=now; }))
		return std::nullopt;
	const auto layout=message_layout(process.mode()==NativeMode::x86);
	const auto window=process.mode()==NativeMode::x86 && args[1]==UINT32_MAX ? UINT64_MAX : args[1];
	const auto minimum=uint32_t(args[2]),maximum=uint32_t(args[3]),flags=uint32_t(args[4]);
	// A call retrieve fails is failed there.
	if ((window && window!=UINT64_MAX && !std::as_const(objects).window(window)) ||
		((minimum || maximum) && (minimum>maximum || maximum>0xffff)) || (flags & ~0x1dff0003U) ||
		(presentation.poll && !presentation.quiet()))
		return std::nullopt;
	const auto kinds=flags>>16 ? flags>>16 : 0x1dffU;
	const auto seen=(kinds | 8U) & ((minimum || maximum || (flags>>16)) ? ~0x100U : UINT32_MAX);
	const std::lock_guard turn(queue_turn);
	const auto found=std::find_if(messages.begin(),messages.end(),[&](const Message &message) {
		return (!message.thread || message.thread==me) && (message.kinds & kinds) &&
			(!window || (window==UINT64_MAX ? !message.window : message.window==window || objects.is_child(window,message.window))) &&
			(message.message==0x12 || (!minimum && !maximum) || (message.message>=minimum && message.message<=maximum));
	});
	const auto quit=(kinds & 0x108) ? quits.find(me) : quits.end();
	Message value{0,0,0,0,message_time(),0,0};
	if (found!=messages.end()) {
		const auto number=found->message;
		if ((number>=0x100 && number<=0x109) || (number>=0x200 && number<=0x20e) || (number>=0x2a0 && number<=0x2a3) || found->pen)
			return std::nullopt;
		value=*found;
	} else if (quit!=quits.end()) value=Message{0,quit->second,0,0x12,message_time(),cursor_x,cursor_y};
	else if (const auto paint=(kinds & 0x20) && ((!minimum && !maximum) || (minimum<=0x0f && maximum>=0x0f)) ?
		objects.paint_target(window,me,paint_cursor) : 0) {
		value.window=paint;
		value.message=0x0f;
	} else {
		status_bits(me,seen,true);
		quiet_until(me,status_bits(me,0xffff,false)>>16);
		return 0;
	}
	std::vector<uint8_t> bytes(layout.size);
	put(bytes,0,value.window,layout.pointer); put(bytes,layout.message,value.message,4);
	put(bytes,layout.wparam,value.wparam,layout.pointer); put(bytes,layout.lparam,value.lparam,layout.pointer);
	put(bytes,layout.time,value.time,4);
	put(bytes,layout.x,uint32_t(value.x),4); put(bytes,layout.y,uint32_t(value.y),4);
	write(args[0],bytes);
	static const char *const trace_retrieval=std::getenv("RAVEN_TRACE_MSG");
	if (trace_retrieval)
		fprintf(stderr,"get %llx %x filter %llx %x-%x %s shared\n",(unsigned long long)value.window,value.message,
			(unsigned long long)window,minimum,maximum,(flags & 1U) ? "remove" : "peek");
	if (value.message==0x0f) paint_cursor=value.window;
	else if (flags & 1U) {
		retrieved[me]={value.time,value.x,value.y};
		if (found!=messages.end()) messages.erase(found);
		else quits.erase(me);
	}
	status_bits(me,seen,true);
	return 1;
}

void NativeWindows::wait_idle(std::chrono::steady_clock::time_point deadline)
{
	const auto now=std::chrono::steady_clock::now();
	auto until=std::min(deadline,now+std::chrono::seconds(1));
	for (const auto &timer : timers) until=std::min(until,timer.due);
	if (caret && caret->hidden<=0 && !caret->blank) until=std::min(until,caret->next);
	if (scroll_drag.window) until=std::min(until,scroll_drag.next);
	// Windows another process draws into are looked at as often as before; one starting to draw shows in the windows directory.
	until=foreign_look(until);
	if (pending_for(environment.thread_id()) || !dirty_roots.empty()) until=now;
	until=idle_until(until);
	if (until>now) {
		std::vector<pollfd> descriptors{{presentation.descriptor(),POLLIN,0},{foreign_frames_descriptor(),POLLIN,0}};
		idle_descriptors(descriptors);
		const auto left=std::chrono::duration_cast<std::chrono::nanoseconds>(until-now).count();
		const timespec timeout{left/1000000000,left%1000000000};
		{
			// Threads answered beside the turn post and send meanwhile: the desktop lock is not held over the wait.
			const DesktopRelease desktop_release;
			::ppoll(descriptors.data(),descriptors.size(),&timeout,nullptr);
		}
		idle_drain();
		if (descriptors[1].revents & POLLIN) {
			drain_foreign_frames_descriptor();
			foreign_checked={};
		}
	}
	collect_input(std::chrono::milliseconds(0));
	deliver_pending();
}

// A class name, kept as UTF-8 like every other name the desktop shares between processes.
std::string NativeWindows::text(uint64_t address)
{
	std::u16string result;
	for (size_t index=0; index<256; ++index) {
		const auto character=char16_t(read(process.read_memory(address+index*2,2),0,2));
		if (!character) return to_utf8(result);
		result.push_back(character);
	}
	throw uint32_t(87);
}

std::u16string NativeWindows::window_text(uint64_t address)
{
	std::u16string result;
	if (!address) return result;
	for (size_t index=0;index<=32766;++index) {
		if (address>UINT64_MAX-index*2) throw uint32_t(87);
		const auto character=char16_t(read(process.read_memory(address+index*2,2),0,2));
		if (!character) return result;
		if (index==32766) throw uint32_t(120);
		result.push_back(character);
	}
	throw uint32_t(120);
}

uint64_t NativeWindows::copy_window_text(uint64_t handle,uint64_t output,uint64_t capacity)
{
	const auto *window=std::as_const(objects).window(handle);if (!window) throw uint32_t(1400);
	if (!capacity) return 0;
	const auto length=std::min(uint64_t(window->title.size()),capacity-1);
	std::vector<uint8_t> bytes(size_t(length+1)*2);
	for (size_t index=0;index<length;++index) put(bytes,index*2,window->title[index],2);
	process.write_memory(output,bytes);return length;
}

uint16_t NativeWindows::atom(uint64_t name, uint64_t instance)
{
	// The predefined system class atoms 0x8000..0x8004 name the classes "#32768".."#32772".
	if (name>=0x8000 && name<=0x8004) return objects.find_class(instance,"#"+std::to_string(name));
	if (name && name<=UINT16_MAX) {
		return objects.find_class(instance,uint16_t(name));
	}
	auto value=text(name);
	// A class an assembly of the thread's activation context declares is first looked for under its versioned name.
	auto &contexts=activation_contexts();
	if (contexts.current_thread)
		if (const auto versioned=contexts.lookup_name(contexts.current_thread(),value))
			if (const auto found=objects.find_class(instance,*versioned)) return found;
	for (auto &character : value)
		if (character>='A' && character<='Z') character=char(character+('a'-'A'));
	return objects.find_class(instance,value);
}

uint64_t NativeWindows::send(uint64_t handle, uint32_t message, uint64_t wparam, uint64_t lparam)
{
	// A program that does not answer keeps a broadcast for a few seconds, after which Windows takes it for a hung one.
	if (to_every_window(handle)) {
		send_to_all(message,wparam,lparam,std::chrono::seconds(5));
		return 1;
	}
	const bool posted=std::exchange(dispatching,false);
	const auto *window=own_window(handle);
	if (!window) {
		// A window of another process answers from its own message loop; SendMessage waits as long as the owner lives.
		// The holder of a guest may go before the guest does, which then tells its parent nothing.
		const bool held=holders.contains(handle);
		if (!foreign_window_size(handle)) { if (held) return 0; throw uint32_t(1400); }
		const auto answer=send_foreign(handle,message,wparam,lparam,std::chrono::hours(24*365));
		if (!answer) { if (held) return 0; throw uint32_t(1400); }
		return *answer;
	}
	if (!invoke) throw std::runtime_error("native window callbacks are not connected");
	// A window of another thread runs its procedure on that thread: the message waits in its queue of sent messages, and this thread
	// answers the messages sent to its own windows while it waits for the result.
	if (const auto me=environment.thread_id(); window->thread && me && window->thread!=me && block_hook) {
		auto item=std::make_shared<SentMessage>(SentMessage{handle,message,wparam,lparam,0,window->thread});
		item->from=me;
		sent.push_back(item);
		queue_changed(item->thread,0x40);
		const auto began=std::chrono::steady_clock::now();
		bool reported=false;
		while (!item->done) {
			serve_sent();
			if (item->done) break;
			block_hook([&] { return item->done || sent_for(me) || (!reported && std::chrono::steady_clock::now()-began>std::chrono::seconds(5)); },std::nullopt);
			// A receiver that does not answer for seconds is named once: two threads waiting for each other stop the program here.
			if (!reported && !item->done && std::chrono::steady_clock::now()-began>std::chrono::seconds(5)) {
				reported=true;
				std::fprintf(stderr,"raven: thread %u waits for window %llx of thread %u to answer message %x\n",me,(unsigned long long)handle,
					item->thread,message);
			}
		}
		return item->result;
	}
	// What is handled within the procedure is this message, until it returns or throws.
	struct Handling {
		std::vector<std::shared_ptr<SentMessage>> &messages;
		Handling(std::vector<std::shared_ptr<SentMessage>> &list,std::shared_ptr<SentMessage> item) : messages(list) { messages.push_back(std::move(item)); }
		~Handling() { messages.pop_back(); }
	} const handling(handled[environment.thread_id()],std::exchange(arriving,nullptr));
	if (!posted && has_hook(4)) {
		show_sent(4,handle,message,wparam,lparam,0);
		if (!(window=std::as_const(objects).window(handle))) return 0;
	}
	const auto procedure=window->procedure;
	const uint64_t arguments[]{handle,message,wparam,lparam};
	// The desktop window belongs to the system and has no guest procedure.
	if (!procedure) return default_message(arguments);
	// RAVEN_TRACE_MSG follows every message delivered to a guest procedure; a value limits it to one window handle.
	static const char *const trace_message=std::getenv("RAVEN_TRACE_MSG");
	const bool traced=trace_message && (std::string_view(trace_message)=="1" || std::strtoull(trace_message,nullptr,16)==handle);
	if (traced) fprintf(stderr,"msg %llx %x %llx %llx\n",(unsigned long long)handle,message,(unsigned long long)wparam,(unsigned long long)lparam);
	const auto began=std::chrono::steady_clock::now();
	const auto result=[&] {
		const ContextScope context(*this,window->dpi_context);
		return invoke(procedure,arguments);
	}();
	if (result.stop!=NativeStop::returned) throw result;
	// The trace also says how long the procedure kept the message, to find the ones a program is slow on.
	if (traced) fprintf(stderr,"msg %llx %x -> %llx in %lld ms\n",(unsigned long long)handle,message,(unsigned long long)result.value,
		(long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-began).count());
	if (!posted && has_hook(12)) show_sent(12,handle,message,wparam,lparam,result.value);
	return result.value;
}

void NativeWindows::notify(uint64_t handle, uint32_t message, uint64_t wparam, uint64_t lparam, uint64_t release)
{
	const auto *window=own_window(handle);
	if (!window) {
		if (release) process.unmap_memory(release);
		else notify_foreign_message(handle,message,wparam,lparam);
		return;
	}
	if (const auto me=environment.thread_id(); window->thread && me && window->thread!=me && block_hook) {
		// Windows sends activation and focus synchronously, so they never reach a window that has lost them again. A queued one that
		// arrives after another window took them is dropped: a dialog would otherwise take the focus back for its control.
		const bool activation=((message==0x86 || message==6) && (wparam&0xffff)) || message==7;
		auto item=std::make_shared<SentMessage>(SentMessage{handle,message,wparam,lparam,0,window->thread,false,false,activation});
		item->release=release;
		sent.push_back(item);
		queue_changed(window->thread,0x40);
		return;
	}
	try { send(handle,message,wparam,lparam); } catch (...) { if (release) process.unmap_memory(release); throw; }
	if (release) process.unmap_memory(release);
}

void NativeWindows::activate(uint64_t handle)
{
	if (handle) handle=objects.window_root(handle);
	// A window that is activated while another activation is being delivered takes its turn when that one is done.
	if (activating) { queued_activation=handle; has_queued_activation=true; return; }
	for (;;) {
		if (active!=handle) {
			activating=true;
			try {
				const auto previous=active;
				// HCBT_ACTIVATE with a CBTACTIVATESTRUCT comes first and may keep the window from being activated. Programs place message boxes
				// and change their buttons there.
				if (handle && has_hook(5)) {
					const bool narrow=process.mode()==NativeMode::x86;
					std::vector<uint8_t> about(narrow ? 8 : 16);
					put(about,narrow ? 4 : 8,previous,narrow ? 4 : 8);
					const auto at=scratch_allocate(about.size());
					process.write_memory(at,about);
					if (call_hooks(5,5,handle,at)) {
						activating=false;
						if (!has_queued_activation) return;
						handle=queued_activation;
						has_queued_activation=false;
						continue;
					}
				}
				const auto thread_of=[this](uint64_t window) -> uint32_t {
					const auto *record=window ? std::as_const(objects).window(window) : nullptr;
					return record ? record->thread : 0;
				};
				const auto previous_thread=thread_of(previous);
				if (previous && own_window(previous)) {
					notify(previous,0x86,0,handle);
					notify(previous,6,0,handle);
				}
				if (handle && !std::as_const(objects).window(handle)) handle=0;
				active=handle;
				if (auto *record=objects.window(handle); record && previous) record->active_before=previous;
				// Every window on the way to the last owner remembers it, itself included, so that a returning owner forgets its popup.
				for (auto at=handle;at;) {
					auto *record=objects.window(at);
					if (!record) break;
					record->last_popup=handle;
					at=record->owner ? objects.window_root(record->owner) : 0;
				}
				// RAVEN_TRACE_ACTIVATION follows the active window, and with it what GetForegroundWindow answers (see publish_words).
				if (std::getenv("RAVEN_TRACE_ACTIVATION"))
					fprintf(stderr,"raven: activation %llx -> %llx in process %d on thread %u\n",(unsigned long long)previous,
						(unsigned long long)handle,int(getpid()),environment.thread_id());
				// When the activation moves to another thread, the top-level windows of the thread that loses it receive WM_ACTIVATEAPP false
				// and those of the thread that gains it WM_ACTIVATEAPP true, each with the other thread's id, after the old window was
				// deactivated and before the new one is activated. Games that leave full screen or pause while inactive go by it.
				if (const auto next_thread=thread_of(handle); next_thread!=previous_thread)
					for (const bool gaining:{false,true}) {
						const auto thread=gaining ? next_thread : previous_thread;
						if (!thread) continue;
						for (const auto top:objects.child_windows(0))
							if (const auto *record=std::as_const(objects).window(top); record && record->thread==thread && !record->message_only)
								notify(top,0x1c,gaining,gaining ? previous_thread : next_thread);
					}
				// A holder is activated by its own process, once it hears that a guest takes the keyboard.
				if (own_window(handle)) {
					stack_window(handle,0); notify(handle,0x86,1,previous);
					// The high word of WM_ACTIVATE tells a minimized window, which DefWindowProc gives no focus.
					const auto *record=std::as_const(objects).window(handle);
					notify(handle,6,(pressing ? 2U : 1U) | (record && (record->style & 0x20000000U) ? 0x10000U : 0U),previous);
				}
				activating=false;
			} catch (...) { activating=false; has_queued_activation=false; throw; }
		}
		if (!has_queued_activation) return;
		handle=queued_activation;
		has_queued_activation=false;
		if (handle && !std::as_const(objects).window(handle)) handle=0;
	}
}

// RAVEN_TRACE_ACTIVATION follows the keyboard too: what happens to it, the window it is about, and who had it before.
void NativeWindows::trace_focus(const char *what,uint64_t window) const
{
	static const bool traced=std::getenv("RAVEN_TRACE_ACTIVATION")!=nullptr;
	if (traced)
		fprintf(stderr,"raven: %s %llx in process %d, focus %llx active %llx guest %llx\n",what,(unsigned long long)window,int(getpid()),
			(unsigned long long)focus,(unsigned long long)active,(unsigned long long)guest_focus);
}

uint64_t NativeWindows::set_focus(uint64_t handle)
{
	if (handle!=focus) menu_key=0;
	if (handle && (!std::as_const(objects).window(handle) || std::as_const(objects).window(handle)->destroying)) throw uint32_t(1400);
	// The keyboard for a window of another process that holds windows of this one is given there.
	trace_focus("focus",handle);
	if (handle && !own_window(handle)) {
		tell_focus(handle);
		handle=0;
	}
	if (handle && guest_focus) {
		leave_guest_keyboard();
		guest_focus=0;
	}
	if (handle) activate(handle);
	const auto previous=focus;
	if (previous==handle) return previous;
	// HCBT_SETFOCUS may keep the keyboard where it is.
	if (handle && has_hook(5) && call_hooks(5,9,handle,previous)) return 0;
	// A handler may move the focus again; the nested change completes first and the outer one stops when it was superseded.
	++focusing;
	try {
		focus=handle;
		if (previous && std::as_const(objects).window(previous)) notify(previous,8,handle,0);
		if (focus==handle) move_input_context(previous,handle);
		if (handle && focus==handle && std::as_const(objects).window(handle)) notify(handle,7,previous,0);
		if (handle && focus==handle) tell_focus(handle);
		--focusing;
		return previous;
	} catch (...) { --focusing; throw; }
}

bool NativeWindows::destroy(uint64_t handle)
{
	auto *window=objects.window(handle);
	if (!window || window->destroying || window->stand_in) throw uint32_t(5);
	for (const auto owned:objects.window_handles())
		if (objects.is_child(handle,owned) && std::as_const(objects).window(owned)->destroying) throw uint32_t(120);
	// HCBT_DESTROYWND comes first and may veto the destruction.
	if (has_hook(5) && call_hooks(5,4,handle,0)) return false;
	window=objects.window(handle);
	if (!window || window->destroying) throw uint32_t(5);
	window->destroying=true;window->visible=false;window->style&=~0x10000000U;
	directory([handle] { withdraw_window(handle); });
	end_guests(handle);
	clear_windows.erase(handle);
	if (embedded.erase(handle) && presentation.embed) presentation.embed(handle,0);
	// The owner of a closing active window, a dialog's among them, becomes active and takes the keyboard back.
	if (active==handle) activate(successor(handle));
	if (focus==handle || objects.is_child(handle,focus)) set_focus(0);
	parent_notify(handle,2);
	release_clipboard(handle);
	// The windows it owns go before it; one of another thread only loses its owner.
	for (const auto owned:objects.window_handles()) {
		const auto *other=std::as_const(objects).window(owned);
		if (!other || other->owner!=handle || other->destroying || other->stand_in) continue;
		if (other->thread==environment.thread_id()) destroy(owned);
		else objects.window(owned)->owner=0;
	}
	send(handle,2,0,0);
	for (const auto child:objects.child_windows(handle,true)) if (std::as_const(objects).window(child)) destroy(child);
	if (std::as_const(objects).window(handle)) send(handle,0x82,0,0);
	window=objects.window(handle);
	if (window && window->parent) {
		const auto *parent=std::as_const(objects).window(window->parent);
		if (parent && !parent->destroying) expose(window->parent,window->outer,handle);
	}
	// OpenGL lets go of what it drew on; that of a window of its own went with the host window.
	if (surface_cleanup) surface_cleanup(handle);
	// A driver may still hold the surface of a window going away, which then only stops showing.
	if (hosted_windows.contains(handle) && presentation.host_surface) {
		place_hosted(handle);
		hosted_windows.erase(handle);
	}
	release_surface(handle);
	painted_frames.erase(handle);
	// The window menu goes with its window.
	if (const auto menu=system_menus.find(handle); menu!=system_menus.end()) {
		if (objects.menu(menu->second)) objects.erase(menu->second);
		system_menus.erase(menu);
	}
	forget_input_context(handle);
	forget_clipboard_window(handle);
	unthemed_windows.erase(handle);
	dark_windows.erase(handle);
	named_windows.erase(handle);
	dark_allowed_windows.erase(handle);
	foreign_content.erase(handle);
	foreign_black.erase(handle);
	// A parent that clips its children draws where this one was again.
	const auto *leaving=std::as_const(objects).window(handle);
	const auto parent=leaving ? leaving->parent : 0;
	const bool erased=erase_window(handle);
	if (erased && parent && std::as_const(objects).window(parent)) objects.update_window_dcs(parent);
	return erased;
}

uint64_t NativeWindows::default_message(std::span<const uint64_t> args)
{
	const auto *window=std::as_const(objects).window(args[0]);
	if (!window) throw uint32_t(1400);
	const auto message=uint32_t(args[1]);
	if (message==0x200 || message==0x201 || message==0x202 || message==0x204 || message==0x207 || message==0x208) return 0;
	// WM_POINTERACTIVATE: PA_ACTIVATE. The pen's other messages become the mouse's.
	if (message==0x24b) return 1;
	if (message>=0x241 && message<=0x247 && pen_makes_mouse(message,uint32_t(args[2]))) return 0;
	// The wheel over a child that has no use for it goes on to its parent, whose answer stays there.
	if (message==0x20a || message==0x20e) {
		if ((window->style & 0x40000000U) && window->parent) send(window->parent,message,args[2],args[3]);
		return 0;
	}
	// WM_SHOWWINDOW because of the owner (SW_PARENTCLOSING, SW_PARENTOPENING): the window goes and comes back with it.
	if (message==0x18 && uint32_t(args[3])==1 && !args[2] && window->visible) {
		show_window(args[0],0);
		if (auto *hidden=objects.window(args[0])) hidden->hidden_by_owner=true;
		return 0;
	}
	if (message==0x18 && uint32_t(args[3])==3 && args[2] && window->hidden_by_owner) {
		show_window(args[0],8);
		return 0;
	}
	// A child that does not answer passes the menu request up to its parent.
	if (message==0x7b) {
		if ((window->style & 0x40000000U) && window->parent) send(window->parent,0x7b,args[2],args[3]);
		return 0;
	}
	if (message==0x205) {
		const auto x=uint16_t(int64_t(window->x)+int16_t(uint16_t(args[3])));
		const auto y=uint16_t(int64_t(window->y)+int16_t(uint16_t(args[3]>>16)));
		send(args[0],0x7b,args[0],uint32_t(x)|(uint32_t(y)<<16));
		return 0;
	}
	// WM_NCMOUSEMOVE to WM_NCMBUTTONDBLCLK: the frame answers the pointer, given in screen coordinates, as the window's host saw it.
	if (message>=0xa0 && message<=0xa9) {
		const auto root=objects.window_root(args[0]);
		const auto *host=std::as_const(objects).window(root);
		if (!host) return 0;
		const auto x=int32_t(int16_t(uint16_t(args[3])))-host->outer.left,y=int32_t(int16_t(uint16_t(args[3]>>16)))-host->outer.top;
		const auto pointer=message==0xa3 ? 0x201U : message==0xa6 ? 0x204U : message==0xa9 ? 0x207U : message-0xa0+0x200;
		nonclient_pointer(args[0],args[2],pointer,x,y);
		return 0;
	}
	// WM_WINDOWPOSCHANGED: the window hears where its client area went, unless SWP_NOCLIENTMOVE or SWP_NOCLIENTSIZE say it stayed.
	if (message==0x47 && args[3]) {
		const bool narrow=process.mode()==NativeMode::x86;
		uint32_t flags=0;
		const auto bytes=process.read_memory(args[3]+(narrow ? 24 : 32),4);
		std::memcpy(&flags,bytes.data(),4);
		const auto *parent=window->parent ? std::as_const(objects).window(window->parent) : nullptr;
		const int64_t x=int64_t(window->x)-(parent ? parent->x : 0),y=int64_t(window->y)-(parent ? parent->y : 0);
		const uint64_t kind=(window->style & 0x01000000U) ? 2 : (window->style & 0x20000000U) ? 1 : 0;
		const uint64_t size=uint16_t(window->width) | (uint64_t(uint16_t(window->height))<<16);
		if (!(flags & 0x800U)) send(args[0],3,0,uint16_t(x) | (uint64_t(uint16_t(y))<<16));
		if (!(flags & 0x1000U) && std::as_const(objects).window(args[0])) send(args[0],5,kind,size);
		return 0;
	}
	if (message==0x210 && (uint16_t(args[2])==1 || uint16_t(args[2])==2 || uint16_t(args[2])==0x201 || uint16_t(args[2])==0x204 || uint16_t(args[2])==0x207)) return 0;
	if (message==0x86) return 1;
	// WM_NOTIFYFORMAT: a window takes notifications in the characters its procedure does (NFR_ANSI, NFR_UNICODE); NF_REQUERY asks the parent again.
	if (message==0x55) {
		if (uint32_t(args[3])==3) return takes_narrow(window->procedure) ? 1 : 2;
		if (uint32_t(args[3])==4 && window->parent) return send(window->parent,0x55,args[0],3);
		return 0;
	}
	if (message==6) { if (uint16_t(args[2]) && !uint16_t(args[2]>>16)) set_focus(args[0]); return 0; }
	if (message==7 || message==8) return 0;
	if (message==0x81 || message==0x0c) {
		const bool narrow=process.mode()==NativeMode::x86;
		const auto address=message==0x81 ? (narrow ? read(process.read_memory(args[3],48),36,4) :
			read(process.read_memory(args[3],80),56,8)) : args[3];
		if (!objects.set_title(args[0],window_text(address))) throw uint32_t(8);
		// Other processes look top-level windows up by title; a control's text changing often stays out of the shared directory.
		if (!window->parent) publish_traits(args[0]);
		if (objects.window_visible(args[0])) present_drawn(args[0]);
		return 1;
	}
	if (message==0x0e) return window->title.size();
	if (message==0x0d) return copy_window_text(args[0],args[3],args[2]);
	if (message==0x10) { destroy(args[0]); return 0; }
	if (message>=0x132 && message<=0x138) {
		if (message==0x137) throw uint32_t(120);
		auto *dc=objects.dc(args[2]);if (!dc) throw uint32_t(6);
		const auto background=message==0x133 || message==0x134 ? 5 : 15;
		dc->text_color=objects.system_color(8);dc->background_color=objects.system_color(background);
		return objects.system_brush(background);
	}
	if (message==0x14) {
		const auto background=objects.window_class(window->class_id)->background;
		if (!background) return 0;
		const auto *dc=objects.dc(args[2]);
		const auto *bitmap=dc ? objects.bitmap(dc->bitmap) : nullptr;
		if (!bitmap) throw uint32_t(6);
		const auto target=dc->window; const bool leased=dc->leased;
		const auto changed=fill_rect(process,objects,args[2],{INT32_MIN,INT32_MIN,INT32_MAX,INT32_MAX},background);
		if (changed && target && leased) drawing(target);
		return 1;
	}
	if (message==0x85) {
		// The frame is repainted from window state each time the surface is presented; a child's waits for that, as its WM_NCPAINT
		// comes while it starts painting.
		if (args[0]==framing) framed_by_default=true;
		if (window->parent) drawing(args[0]);
		else if (objects.window_visible(args[0])) present(args[0]);
		return 0;
	}
	if (message>=0x91 && message<=0x94) { default_menu_bar(args[0],message); return 0; }
	if (message==0x84 && !window->parent && (frame_layout(*window).border || frame_layout(*window).caption_height || window->menu))
		return nonclient_hit(*window,int16_t(uint16_t(args[3])),int16_t(uint16_t(args[3]>>16)));
	if (message==0x84) {
		const auto x=int16_t(uint16_t(args[3])),y=int16_t(uint16_t(args[3]>>16));
		if (const auto bar=scroll_hit(*window,x,y)) return bar;
		return x>=window->outer.left && y>=window->outer.top && x<window->outer.right && y<window->outer.bottom &&
			x>=window->x && y>=window->y && int64_t(x)<int64_t(window->x)+window->width &&
			int64_t(y)<int64_t(window->y)+window->height ? 1 : 0;
	}
	if (message==0x20) {
		// WM_SETCURSOR: the parent of a child chooses first. The client area shows the class cursor, the frame the cursor of its edge
		// and the rest the arrow.
		if ((window->style & 0x40000000U) && window->parent && std::as_const(objects).window(window->parent) && send(window->parent,0x20,args[2],args[3])) return 1;
		window=objects.window(args[0]);
		if (!window) return 0;
		const auto hit=int16_t(uint16_t(args[3]));
		uint64_t cursor=desktop_stock_cursor;
		if (hit==1) {
			const auto *definition=objects.window_class(window->class_id);
			if (!definition || !definition->cursor) return 0;
			cursor=definition->cursor;
		}
		else if (hit==10 || hit==11) cursor=desktop_stock_cursor+(32644-32512);
		else if (hit==12 || hit==15) cursor=desktop_stock_cursor+(32645-32512);
		else if (hit==13 || hit==17) cursor=desktop_stock_cursor+(32642-32512);
		else if (hit==14 || hit==16) cursor=desktop_stock_cursor+(32643-32512);
		current_cursor=cursor;
		show_cursor();
		return hit==1 || (hit>=10 && hit<=17);
	}
	if (message==0x317) {
		// WM_PRINT: the default procedure replays its flags as the erase and client-paint requests.
		if (args[3] & 0x8) send(args[0],0x14,args[2],0);
		if (std::as_const(objects).window(args[0]) && (args[3] & 0x4)) send(args[0],0x318,args[2],args[3]);
		if (std::as_const(objects).window(args[0]) && (args[3] & 0x10)) print_children(args[0],args[2],args[3]);
		return 0;
	}
	if (message==0x318) {
		// WM_PRINTCLIENT: the default procedure paints the window into the supplied device context.
		if (args[2]) send(args[0],0x0f,args[2],0);
		return 0;
	}
	if (message==0x0f && args[2]) return 0;
	if (message==0x0f) {
		// Inside a paint the window already began, the update is taken: nothing is left for the default procedure to paint.
		if (window->painting) return 0;
		start_paint(args[0]); finish_paint(args[0]);
		if (std::as_const(objects).window(args[0])->visible) present_drawn(args[0]);
		return 0;
	}
	if (message==0x83) {
		// The extended form (NCCALCSIZE_PARAMS) starts with the proposed window rectangle, which becomes the client rectangle.
		auto rect=process.read_memory(args[3],16);
		// The client area is the window rectangle minus what AdjustWindowRectEx adds for this style.
		const auto metrics=metrics_of(*window);
		const auto frame=adjust_window_rect(metrics,{0,0,0,0},window->style & ~0x10000000U,window->menu!=0,window->ex_style);
		// The menu bar may be as high as the program asked for.
		if (window->menu) {
			measure_menu_bar(args[0]);
			window=std::as_const(objects).window(args[0]);
			if (!window) return 0;
		}
		const int32_t higher=window->menu ? menu_bar_height(*window)-metrics.scaled(metrics.menu) : 0;
		const int32_t edges[4]={frame.left,frame.top-higher,frame.right,frame.bottom};
		for (size_t index=0;index<4;++index)
			put(rect,index*4,uint32_t(int32_t(read(rect,index*4,4))-edges[index]),4);
		// Scroll bars sit between the edge and the client area on the right and bottom.
		const auto bar=metrics.scaled(metrics.scroll_width);
		if (window->style & 0x200000U) put(rect,8,uint32_t(int32_t(read(rect,8,4))-bar),4);
		if (window->style & 0x100000U) put(rect,12,uint32_t(int32_t(read(rect,12,4))-bar),4);
		process.write_memory(args[3],rect);
		return 0;
	}
	if (message==0x100 || message==0x101 || message==0x104 || message==0x105) {
		default_key(args[0],message,args[2],args[3]);
		return 0;
	}
	if (message==0x106) {
		// A system character reaches the menu through the top-level window, whichever child had the focus.
		const auto root=objects.window_root(args[0]);
		if (root) send(root,0x112,0xf100,args[2]);
		return 0;
	}
	if (message==0x112) {
		// While the mouse is captured the keyboard starts no menu.
		if ((uint32_t(args[2]) & 0xfff0U)==0xf100U && capture) return 0;
		if ((uint32_t(args[2]) & 0xfff0U)==0xf100U && args[3]==' ' && !window->parent) {
			// SC_KEYMENU with a space is Alt+Space: the window menu opens under the caption icon.
			const auto layout=frame_layout(*window);
			system_menu_open(args[0],layout.icon.left,layout.caption.bottom+1);
			return 0;
		}
		if ((uint32_t(args[2]) & 0xfff0U)==0xf100U && !args[3]) { menu_enter_bar(args[0]); return 0; }
		if ((uint32_t(args[2]) & 0xfff0U)==0xf100U && window->menu) {
			// SC_KEYMENU: Alt plus a menu bar mnemonic opens that menu.
			if (const auto index=menu_bar_mnemonic(args[0],uint32_t(args[3]))) menu_open_bar(args[0],*index);
			return 0;
		}
		// SC_CLOSE becomes WM_CLOSE; the other system commands need window state transitions that are not modeled.
		if ((uint32_t(args[2]) & 0xfff0U)==0xf060U) { send(args[0],0x10,0,0); return 0; }
		// Size commands change the window state: maximize, minimize and restore.
		if ((uint32_t(args[2]) & 0xfff0U)==0xf030U) { show_window(args[0],3); return 0; }
		if ((uint32_t(args[2]) & 0xfff0U)==0xf020U) { show_window(args[0],6); return 0; }
		if ((uint32_t(args[2]) & 0xfff0U)==0xf120U) { show_window(args[0],9); return 0; }
		// SC_MOVE and SC_SIZE hand the window to the compositor, which moves or sizes host windows itself.
		if (((uint32_t(args[2]) & 0xfff0U)==0xf010U || (uint32_t(args[2]) & 0xfff0U)==0xf000U) && presentation.interactive && !window->parent &&
			!(window->style & 0x01000000U)) {
			tell_limits(args[0]);
			presentation.interactive(args[0],(uint32_t(args[2]) & 0xfff0U)==0xf010U ? 0 : 10);
			return 0;
		}
		return 0;
	}
	if (message==0x21) {
		// A child asks its parent first, and activates when that has no answer.
		const auto answer=(window->style & 0x40000000U) && window->parent ? send(window->parent,0x21,args[2],args[3]) : 0;
		return answer ? answer : 1;
	}
	if (message==0x11) return 1;
	if (!message || message==1 || message==2 || message==3 || message==5 || message==0x82 || message==0x18) return 0;
	if (composition_message(message)) {
		if (!text_input.fallback) return 0;
		const auto result=invoke(text_input.fallback,args.first(4));
		if (result.stop!=NativeStop::returned) throw result;
		return result.value;
	}
	if (message==0x46) {
		// A window that is about to change its size keeps to the sizes it may take. The host decides that of a maximized window.
		// WINDOWPOS: two handles, the place, the size and the flags, whose lowest bit is SWP_NOSIZE.
		const auto place=args[3]+(process.mode()==NativeMode::x86 ? 8 : 16);
		const auto bytes=process.read_memory(place,20);
		if ((read(bytes,16,4) & 1) || !limited(window->style) || (window->style & 0x21000000U)) return 0;
		const auto limits=size_limits(args[0],keep_host_window);
		std::vector<uint8_t> size(8);
		put(size,0,uint32_t(std::clamp(int32_t(uint32_t(read(bytes,8,4))),limits.least_x,limits.most_x)),4);
		put(size,4,uint32_t(std::clamp(int32_t(uint32_t(read(bytes,12,4))),limits.least_y,limits.most_y)),4);
		process.write_memory(place+8,size);
		return 0;
	}
	// Messages whose Windows default is "no action, result 0": activation notices, window-position notices,
	// non-client mouse notices, capture loss, keyboard and timer/command traffic nobody consumed.
	if (message==0x16 || message==0x1c || message==0x24 || message==0x47 || message==0x4e ||
		message==0x7f || message==0x80 || (message>=0xa0 && message<=0xa9) || message==0x215 || (message>=0x100 && message<=0x109) ||
		message==0x111 || message==0x113 || (message>=0x116 && message<=0x120) || message==0x211 || message==0x212) return 0;
	// Every other message has no default action in DefWindowProc and answers zero.
	return 0;
}

uint64_t NativeWindows::create(std::span<const uint64_t> args)
{
	const auto style=uint32_t(args[3]),ex_style=uint32_t(args[0]);
	// A message-only window (parent HWND_MESSAGE, with or without WS_CHILD) only receives messages: it is a top-level window that is never shown.
	const bool message_only=args[8]==UINT64_MAX-2 || args[8]==0xfffffffdULL;
	const bool child=!message_only && (style & 0x40000000U)!=0;
	const uint64_t owner_handle=message_only ? 0 : args[8];
	const auto effective_style=message_only ? style & ~0x50000000U : style;
	// A parent or an owner may be a window of another process, which then holds or shows this one.
	if (owner_handle) stand_in_for(owner_handle);
	const auto *parent=child ? objects.window(args[8]) : nullptr;
	if (child && (!parent || parent->destroying)) throw uint32_t(1400);
	// An owner of a top-level window must be a top-level window; message-only parents (HWND_MESSAGE) are not modelled.
	if (!child && owner_handle && !std::as_const(objects).window(owner_handle)) throw uint32_t(1400);
	const auto class_atom=atom(args[1],args[10]);
	const auto *definition=objects.window_class(class_atom);
	if (!definition) {
		if (std::getenv("RAVEN_TRACE_API")) {
			std::string name;
			try { if (args[1]>0xffff) { const auto text=process.read_memory(args[1],64); for (size_t i=0;i<32 && (text[i*2]|text[i*2+1]);++i) name.push_back(char(text[i*2])); } else name="#"+std::to_string(args[1]); } catch (...) {}
			std::cerr << "raven: window class not found: " << name << "\n";
		}
		throw uint32_t(1407);
	}
	auto x=int32_t(args[4]),y=int32_t(args[5]);
	auto width=int32_t(args[6]),height=int32_t(args[7]);
	// For a visible overlapped window at CW_USEDEFAULT, y is the initial ShowWindow command.
	const bool default_show=x==INT32_MIN && !(effective_style & 0xc0000000U) && (effective_style & 0x10000000U);
	const uint32_t show_command=y==INT32_MIN ? 5 : uint32_t(y);
	if (x==INT32_MIN) { x=0; y=0; }
	if (y==INT32_MIN) y=0;
	if (width==INT32_MIN || height==INT32_MIN) {
		const auto &screen=objects.nonclient_metrics();
		if (width==INT32_MIN) width=child ? 0 : screen.screen_x*3/4;
		if (height==INT32_MIN) height=child ? 0 : screen.screen_y*3/4;
	}
	// A negative size, as a child sized from a parent not laid out yet gets, makes an empty window: CreateWindowEx does not refuse it.
	width=std::max(width,0);
	height=std::max(height,0);
	if (width>8192 || height>8192 || int64_t(x)+width>INT32_MAX || int64_t(y)+height>INT32_MAX)
		throw uint32_t(87);
	const auto relative_x=x,relative_y=y;
	if (parent) {
		const auto absolute_x=int64_t(parent->x)+x,absolute_y=int64_t(parent->y)+y;
		if (absolute_x<INT32_MIN || absolute_y<INT32_MIN || absolute_x+width>INT32_MAX || absolute_y+height>INT32_MAX) throw uint32_t(87);
		x=int32_t(absolute_x);y=int32_t(absolute_y);
	}
	if (args[2]) window_text(args[2]);
	DesktopWindow record{class_atom,definition->procedure,{},x,y,width,height};
	record.thread=environment.thread_id();
	record.dpi_context=child && parent ? parent->dpi_context : context_of_new_window();
	if (!child && dpi_context::awareness(process_context)==2) {
		const auto &screens=objects.nonclient_metrics();
		record.dpi=screens.monitor(screens.nearest_monitor(record.outer)).dpi;
	}
	record.instance=args[10]; record.style=effective_style | (child ? 0U : 0x04000000U);record.ex_style=ex_style;
	record.parent=child ? args[8] : 0;record.child_id=child ? args[9] : 0;record.client_ready=false;
	record.owner=child ? 0 : owner_handle;
	record.message_only=message_only;
	if (!child) record.menu=args[9];
	// A window created without a menu takes the default menu of its class.
	if (!child && !args[9] && definition->menu_id) {
		if (!menu_loader) throw uint32_t(120);
		record.menu=menu_loader(definition->instance,definition->menu_id);
		if (std::getenv("RAVEN_TRACE_API")) std::cerr << "class menu " << definition->menu_id << " instance " << std::hex << definition->instance << " -> " << record.menu << std::dec << "\n";
	} else if (!child && !args[9] && !definition->menu_name.empty()) {
		// A class menu named by a string loads by that name; a name the module has no menu for leaves the window without one.
		if (!menu_loader) throw uint32_t(120);
		std::vector<uint8_t> name((definition->menu_name.size()+1)*2);
		std::memcpy(name.data(),definition->menu_name.data(),definition->menu_name.size()*2);
		const auto at=process.map_memory(4096,PROT_READ | PROT_WRITE);
		try {
			process.write_memory(at,std::span<const uint8_t>(name.data(),std::min<size_t>(name.size(),4096)));
			record.menu=menu_loader(definition->instance,at);
		} catch (...) { process.unmap_memory(at); throw; }
		process.unmap_memory(at);
	}
	record.extra.resize(definition->window_extra);
	record.linked=false;
	const auto handle=objects.add(std::move(record));
	if (!handle) throw uint32_t(8);
	uint64_t scratch=0;
	try {
		scratch=process.lend_memory(4096);
		// CREATESTRUCTW followed by the 16-byte window rectangle used for WM_NCCALCSIZE.
		const bool narrow=process.mode()==NativeMode::x86;
		const size_t rect_at=narrow ? 48 : 80;
		std::vector<uint8_t> bytes(rect_at+16);
		if (narrow) {
			put(bytes,0,args[11],4); put(bytes,4,args[10],4);put(bytes,8,args[9],4);put(bytes,12,args[8],4);
			put(bytes,16,uint32_t(height),4); put(bytes,20,uint32_t(width),4);
			put(bytes,24,uint32_t(relative_y),4); put(bytes,28,uint32_t(relative_x),4); put(bytes,32,uint32_t(args[3]),4);
			put(bytes,36,args[2],4); put(bytes,40,args[1],4);put(bytes,44,ex_style,4);
		} else {
			put(bytes,0,args[11],8); put(bytes,8,args[10],8);put(bytes,16,args[9],8);put(bytes,24,args[8],8);
			put(bytes,32,uint32_t(height),4); put(bytes,36,uint32_t(width),4);
			put(bytes,40,uint32_t(relative_y),4); put(bytes,44,uint32_t(relative_x),4); put(bytes,48,uint32_t(args[3]),4);
			put(bytes,56,args[2],8); put(bytes,64,args[1],8);put(bytes,72,ex_style,4);
		}
		put(bytes,rect_at,uint32_t(x),4); put(bytes,rect_at+4,uint32_t(y),4);
		put(bytes,rect_at+8,uint32_t(x+width),4); put(bytes,rect_at+12,uint32_t(y+height),4);
		process.write_memory(scratch,bytes);
		// A CBT hook sees the window before WM_NCCREATE (HCBT_CREATEWND with a CBT_CREATEWND of the create structure and the window to
		// insert after); class libraries subclass their windows there, and a nonzero answer cancels the creation.
		if (has_hook(5)) {
			std::vector<uint8_t> cbt(narrow ? 8 : 16);
			put(cbt,0,scratch,narrow ? 4 : 8);
			const auto at=scratch+rect_at+16;
			process.write_memory(at,cbt);
			if (call_hooks(5,3,handle,at) || !std::as_const(objects).window(handle)) {
				if (std::as_const(objects).window(handle)) { release_surface(handle); erase_window(handle); }
				process.return_memory(scratch); return 0;
			}
		}
		// The window is asked for the sizes it may take before it hears of anything else.
		if (!message_only && limited(style)) {
			const auto limits=size_limits(handle,false);
			auto *sized=objects.window(handle);
			if (!sized) { process.return_memory(scratch); return 0; }
			width=std::clamp(width,limits.least_x,limits.most_x);
			height=std::clamp(height,limits.least_y,limits.most_y);
			sized->width=width; sized->height=height;
			sized->outer={sized->outer.left,sized->outer.top,sized->outer.left+width,sized->outer.top+height};
		}
		const auto accepted=send(handle,0x81,0,scratch);
		if (!std::as_const(objects).window(handle)) { process.return_memory(scratch); return 0; }
		if (!accepted) {
			send(handle,0x82,0,0);
			release_surface(handle);
			erase_window(handle); process.return_memory(scratch); return 0;
		}
		objects.window(handle)->linked=true;
		// A new child sits below its siblings, so controls created first stay on top of those created later.
		if (child) objects.restack(handle,false);
		else stack_window(handle,0);
		// WM_NCCREATE may already have moved or sized the window, so the frame calculation starts from its current rectangle.
		{
			const auto &outer=objects.window(handle)->outer;
			put(bytes,rect_at,uint32_t(outer.left),4); put(bytes,rect_at+4,uint32_t(outer.top),4);
			put(bytes,rect_at+8,uint32_t(outer.right),4); put(bytes,rect_at+12,uint32_t(outer.bottom),4);
			process.write_memory(scratch+rect_at,std::span<const uint8_t>(bytes.data()+rect_at,16));
		}
		send(handle,0x83,0,scratch+rect_at);
		if (!std::as_const(objects).window(handle)) { process.return_memory(scratch); return 0; }
		const auto client=process.read_memory(scratch+rect_at,16);
		const auto left=int32_t(uint32_t(read(client,0,4))),top=int32_t(uint32_t(read(client,4,4)));
		// A window smaller than its frame has an empty client area, not a negative one.
		const auto right=uint32_t(std::max(int32_t(uint32_t(read(client,8,4))),left)),bottom=uint32_t(std::max(int32_t(uint32_t(read(client,12,4))),top));
		if (int64_t(left)-x<INT32_MIN || int64_t(left)-x>INT32_MAX || int64_t(top)-y<INT32_MIN || int64_t(top)-y>INT32_MAX) {
			send(handle,0x82,0,0);
			throw uint32_t(120);
		}
		auto *geometry=objects.window(handle);
		// Children the window made during WM_NCCREATE were laid out in its window rectangle; they follow the client origin.
		const std::pair<int32_t,int32_t> laid_out{geometry->x,geometry->y};
		geometry->x=left; geometry->y=top;
		if (left!=laid_out.first || top!=laid_out.second)
			for (const auto inner : objects.child_windows(handle))
				shift_window(inner,left-laid_out.first,top-laid_out.second);
		geometry=objects.window(handle);
		geometry->width=int32_t(right-uint32_t(left)); geometry->height=int32_t(bottom-uint32_t(top));
		objects.update_window_dcs(handle);geometry->client_ready=true;
		const auto created=send(handle,1,0,scratch);
		process.return_memory(scratch); scratch=0;
		if (!std::as_const(objects).window(handle)) return 0;
		if (created==UINT64_MAX) { reject_tree(handle);return 0; }
		auto *window=objects.window(handle);
		if (!(window->style & 0xc0000000U)) {
			window->need_size=true;
		} else {
			send(handle,5,0,uint16_t(window->width) | (uint64_t(uint16_t(window->height))<<16));
			window=objects.window(handle);
			if (!window) throw uint32_t(1400);
			send(handle,3,0,uint16_t(child ? int64_t(window->x)-objects.window(args[8])->x : window->x) |
				(uint64_t(uint16_t(child ? int64_t(window->y)-objects.window(args[8])->y : window->y))<<16));
			if (!std::as_const(objects).window(handle)) throw uint32_t(1400);
		}
		if (child) parent_notify(handle,1);
		if (!std::as_const(objects).window(handle)) return 0;
		if (const auto *created=std::as_const(objects).window(handle)) {
			const uint32_t width=uint32_t(std::max(created->width,0)),height=uint32_t(std::max(created->height,0));
			// No other process can send a message to this one before it shows them its first window: the intake of sent messages starts
			// from the directory as it is now, or the first look of each thread at its queue would need the turn to read it.
			if (sends_stamp==UINT64_MAX) sends_stamp=foreign_frames_stamp();
			directory([handle,width,height,traits=window_traits(*created)] { publish_window(handle,width,height,&traits); });
		}
		if (default_show) {
			show_window(handle,show_command);
			if (!std::as_const(objects).window(handle)) return 0;
		} else if (effective_style & 0x10000000U) {
			auto *window=objects.window(handle);window->visible=true;objects.update_window_dcs(child ? window->parent : handle);
			if (objects.window_visible(handle)) present(handle);
			if (!objects.invalidate(handle,{0,0,window->width,window->height},true)) throw uint32_t(8);
			// A top-level window made visible at creation is shown as ShowWindow(SW_SHOW) shows it: active, with the keyboard. A focus
			// that the WM_ACTIVATE handler put on a control stays there; a handler that set none leaves it to the window, as in Wine,
			// unless it disabled the window or the window is minimized. A disabled window cannot be activated. WM_CREATE may have moved
			// it under a parent.
			if (!window->parent && !window->message_only && !(window->style & 0x08000000U) && !(window->ex_style & 0x08000000U)) {
				activate(handle);
				const auto *activated=std::as_const(objects).window(handle);
				if (activated && !(activated->style & 0x28000000U) && active==handle && (!focus || objects.window_root(focus)!=handle))
					set_focus(handle);
				if (!std::as_const(objects).window(handle)) return 0;
			}
		}
		return handle;
	} catch (...) {
		discard_tree(handle);
		if (scratch) process.return_memory(scratch);
		throw;
	}
}

uint64_t NativeWindows::map_points(uint64_t from,uint64_t to,uint64_t points,uint32_t count)
{
	const auto origin = [&](uint64_t handle) {
		if (!handle) return std::pair<int32_t,int32_t>{0,0};
		const auto *window=std::as_const(objects).window(handle);
		if (!window) throw uint32_t(1400);
		return std::pair<int32_t,int32_t>{window->x,window->y};
	};
	const auto source=origin(from),destination=origin(to);
	const auto dx=uint32_t(int64_t(source.first)-destination.first);
	const auto dy=uint32_t(int64_t(source.second)-destination.second);
	if (count>65536) throw uint32_t(120);
	if (count) {
		auto bytes=process.read_memory(points,size_t(count)*8);
		for (size_t offset=0;offset<bytes.size();offset+=8) {
			put(bytes,offset,uint32_t(read(bytes,offset,4))+dx,4);
			put(bytes,offset+4,uint32_t(read(bytes,offset+4,4))+dy,4);
		}
		process.write_memory(points,bytes);
	}
	return uint16_t(dx) | (uint32_t(uint16_t(dy))<<16);
}

void NativeWindows::publish_screen_dc(uint64_t desktop)
{
	if (!screen_block)
		return;
	auto &published=*reinterpret_cast<uint64_t *>(screen_block+screen_dc);
	// A published context that is gone (deleted rather than released) is withdrawn, and so is one a caller holds: it stays that
	// caller's, an ordinary context its ReleaseDC brings to the runtime, and the next GetDC(NULL) in the guest takes a new one.
	if (const uint64_t current=__atomic_load_n(&published,__ATOMIC_ACQUIRE); current &&
		(!std::as_const(objects).dc(current) || __atomic_load_n(screen_state(),__ATOMIC_ACQUIRE)>>32))
		withdraw_screen_dc(current);
	if (__atomic_load_n(&published,__ATOMIC_ACQUIRE))
		return;
	// A context of its own, free: the caller keeps the one it asked for, which a program may hold for its whole life.
	const auto *window=std::as_const(objects).window(desktop);
	DesktopDC device{window->bitmap,window->bitmap,desktop}; device.leased=true;
	objects.configure_window_dc(desktop,device,false);
	uint64_t handle=0;
	try { handle=objects.add(device); } catch (...) { return; }
	if (!handle)
		return;
	const auto &made=*std::as_const(objects).dc(handle);
	for (int32_t index=0;index<128;++index) {
		const uint32_t value=device_caps(objects,made,index);
		std::memcpy(screen_block+screen_caps+size_t(index)*4,&value,4);
	}
	__atomic_store_n(&published,handle,__ATOMIC_RELEASE);
	__atomic_store_n(screen_state(),handle,__ATOMIC_RELEASE);
}

bool NativeWindows::move_screen_dc(uint64_t handle, uint64_t from, uint64_t to) const
{
	uint64_t expected=from<<32 | handle;
	return __atomic_compare_exchange_n(screen_state(),&expected,to<<32 | handle,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}

bool NativeWindows::withdraw_screen_dc(uint64_t handle)
{
	if (!screen_block || !handle)
		return false;
	auto &published=*reinterpret_cast<uint64_t *>(screen_block+screen_dc);
	if (__atomic_load_n(&published,__ATOMIC_ACQUIRE)!=handle)
		return false;
	// A GetDC that took it a moment ago keeps it, as a context of its own.
	__atomic_store_n(screen_state(),uint64_t(0),__ATOMIC_RELEASE);
	__atomic_store_n(&published,uint64_t(0),__ATOMIC_RELEASE);
	return true;
}

void NativeWindows::set_window_table(uint8_t *table)
{
	window_table=table;
	const DesktopScope desktop_scope;
	objects.touched_windows().overflow=true;
	publish_windows();
}

// The fixed part of a window's record: everything but its handle and properties. While a hook watches sent messages no record names the
// window's thread, so the guest asks the runtime to send them instead of calling the procedure itself.
static void window_fields(const DesktopWindow &window,uint8_t *record,bool sends_hooked)
{
	const auto put=[&](size_t offset,auto value) { std::memcpy(record+offset,&value,sizeof(value)); };
	put(8,window.userdata); put(16,window.procedure); put(24,window.instance);
	put(32,window.parent ? window.parent : window.owner); put(40,window.child_id);
	put(48,window.style); put(52,window.ex_style);
	put(56,window.width); put(60,window.height);
	put(64,window.outer.left); put(68,window.outer.top); put(72,window.outer.right); put(76,window.outer.bottom);
	put(88,window.parent);
	put(NativeWindows::window_origin,window.x); put(NativeWindows::window_origin+4,window.y);
	// The thread that made the window, zero while the runtime has to say which it is, and the process.
	static const uint32_t own_process=uint32_t(::getpid());
	put(NativeWindows::window_owner,sends_hooked ? 0U : uint32_t(window.thread)); put(NativeWindows::window_owner+4,own_process);
	put(NativeWindows::window_context,window.dpi_context);
	// Extra bytes beyond the record are read by the runtime.
	const bool extra=window.extra.size()<=NativeWindows::window_extra_bytes;
	put(80,uint32_t(extra ? window.extra.size() : 0));
	if (extra && !window.extra.empty()) std::memcpy(record+160,window.extra.data(),window.extra.size());
}

void NativeWindows::publish_window_record(uint64_t handle,const DesktopWindow *window)
{
	auto *record=window_table+(handle%window_records)*window_record;
	const auto put=[&](size_t offset,auto value) { std::memcpy(record+offset,&value,sizeof(value)); };
	uint64_t occupant=0;
	std::memcpy(&occupant,record,8);
	// What is asked of a holder goes to its process, never to the guest's own answers.
	if (!window || window->stand_in) {
		if (occupant==handle) put(0,uint64_t(0));
		return;
	}
	// Two windows whose handles share the low bits: the first keeps the record and the other is answered by the runtime.
	if (occupant && occupant!=handle && std::as_const(objects).window(occupant))
		return;
	put(0,uint64_t(0));
	window_fields(*window,record,sends_hooked());
	// Properties named by an atom are keyed "#" and its number in decimal; up to four of them travel with the record.
	uint32_t count=0;
	for (const auto &[key,value] : window->properties) {
		if (key.size()<2 || key.size()>6 || key[0]!=u'#' || (key[1]==u'0' && key.size()>2)) continue;
		uint64_t atom=0;
		bool digits=true;
		for (size_t index=1;index<key.size() && digits;++index) {
			digits=key[index]>=u'0' && key[index]<=u'9';
			atom=atom*10+uint64_t(key[index]-u'0');
		}
		if (!digits || atom>0xffff) continue;
		if (count==4) { count=UINT32_MAX; break; }
		put(96+size_t(count)*16,atom); put(104+size_t(count)*16,value);
		++count;
	}
	put(84,count);
	put(0,handle);
}

void NativeWindows::publish_window_alone(uint64_t handle)
{
	if (!window_table || !screen_block)
		return;
	// The guest reads a record between two looks at an even count that did not change: one writer at a time keeps it odd throughout.
	const std::lock_guard lock(publishing_alone);
	auto *version=reinterpret_cast<uint64_t *>(screen_block+table_version);
	__atomic_fetch_add(version,1,__ATOMIC_SEQ_CST);
	publish_window_record(handle,std::as_const(objects).window(handle));
	__atomic_fetch_add(version,1,__ATOMIC_SEQ_CST);
}

void NativeWindows::publish_dc_alone(uint64_t handle)
{
	if (!dc_table)
		return;
	const std::lock_guard lock(publishing_alone);
	const auto *device=std::as_const(objects).dc(handle);
	publish_dc(handle,device);
	// A call of the turn that a callback interrupted may still watch a context released meanwhile.
	if (!device)
		std::erase_if(watched_dcs,[handle](const auto &item) { return item.first==handle; });
}

void NativeWindows::publish_windows()
{
	if (!window_table)
		return;
	// The records are read from windows that other threads change beside the turn under the lock held shared.
	if (!desktop_lock().held_whole())
		throw std::logic_error("the windows' records are written without the desktop lock");
	// Nothing touched, watched or released since the last time: only the few published words can have changed.
	uint32_t logged=0;
	if (deferred_log) std::memcpy(&logged,deferred_log,4);
	const auto idle=[](auto &touched) { return touched.handles.empty() && !touched.overflow; };
	if (!logged && deferred_pending.empty() && idle(objects.touched_windows()) && idle(objects.touched_menus()) &&
		idle(objects.touched_bitmaps()) && idle(objects.touched_dcs()) && idle(objects.touched_icons()) && idle(objects.touched_regions()) && watched.empty() &&
		watched_bitmaps.empty() && watched_dcs.empty()) {
		publish_words();
		return;
	}
	struct Change {
		uint64_t *version;
		explicit Change(uint8_t *block) : version(block ? reinterpret_cast<uint64_t *>(block+table_version) : nullptr)
		{
			if (version) __atomic_fetch_add(version,1,__ATOMIC_SEQ_CST);
		}
		~Change() { if (version) __atomic_fetch_add(version,1,__ATOMIC_SEQ_CST); }
	} change{screen_block};
	if (!idle(objects.touched_windows()) || !watched.empty()) objects.windows_changed();
	// Handles the guest released in a call still in progress keep out of its tables until the runtime carries the release out.
	deferred_pending.clear();
	if (deferred_log) {
		uint32_t count=0;
		std::memcpy(&count,deferred_log,4);
		for (uint32_t index=0;index<std::min<uint32_t>(count,deferred_entries);++index) {
			uint64_t handle=0;
			std::memcpy(&handle,deferred_log+16+size_t(index)*16,8);
			deferred_pending.push_back(handle);
		}
	}
	auto &touched=objects.touched_windows().handles;
	if (objects.touched_windows().overflow) {
		std::memset(window_table,0,window_records*window_record);
		watched.clear();
		for (const auto handle : objects.window_handles()) {
			const auto *window=std::as_const(objects).window(handle);
			publish_window_record(handle,window);
			watched.push_back({handle,window,api_depth});
		}
		objects.touched_windows().overflow=false;
		touched.clear();
	}
	// Windows handed out since the guest last ran are written whole; they stay watched while the call that touched them goes on.
	for (const auto handle : objects.touched_windows().settled()) {
		const auto *window=std::as_const(objects).window(handle);
		publish_window_record(handle,window);
		const auto found=std::find_if(watched.begin(),watched.end(),[&](const auto &item) { return item.first==handle; });
		if (found!=watched.end()) {
			if (window) { found->second=window; found->depth=std::min(found->depth,api_depth); }
			else watched.erase(found);
		} else if (window && watching) {
			watched.push_back({handle,window,api_depth});
		}
	}
	touched.clear();
	// A watched window may have been changed through a pointer taken before the guest last ran: its fields are compared again.
	for ([[maybe_unused]] const auto &[handle,window,depth] : watched) {
		auto *record=window_table+(handle%window_records)*window_record;
		uint64_t occupant=0;
		std::memcpy(&occupant,record,8);
		if (occupant!=handle) continue;
		alignas(8) uint8_t fields[window_record];
		window_fields(*window,fields,sends_hooked());
		const size_t extra=window->extra.size()<=window_extra_bytes ? window->extra.size() : 0;
		if (std::memcmp(fields+8,record+8,76) || std::memcmp(fields+88,record+88,8) || (extra && std::memcmp(fields+160,record+160,extra)) ||
			std::memcmp(fields+window_context,record+window_context,24))
			publish_window_record(handle,window);
	}
	publish_menus();
	publish_bitmaps();
	publish_dcs();
	publish_icons();
	publish_regions();
	if (!api_depth) watched.clear();
	publish_words();
}

void NativeWindows::set_menu_table(uint8_t *table)
{
	menu_table=table;
	const DesktopScope desktop_scope;
	objects.touched_menus().overflow=true;
	publish_menus();
}

static size_t menu_block_size(const DesktopMenu &menu)
{
	size_t size=menu.items.size()*32;
	for (const auto &item : menu.items) size+=item.text.size()*2;
	return (size+7)&~size_t(7);
}

void NativeWindows::publish_menu(uint64_t handle,const DesktopMenu *menu)
{
	auto *slot=menu_table+(handle%menu_slots)*16;
	uint64_t occupant=0;
	std::memcpy(&occupant,slot,8);
	if (!menu) {
		if (occupant==handle) std::memset(slot,0,8);
		return;
	}
	// Two menus whose handles share the low bits: the first keeps the slot and the other is answered by the runtime.
	if (occupant && occupant!=handle && objects.menu(occupant))
		return;
	// An unchanged menu is left as it is, and one whose new block fits where its old one is written there again.
	if (occupant==handle && menu_matches(handle,*menu))
		return;
	const size_t size=menu_block_size(*menu);
	size_t at=menu_used;
	if (occupant==handle) {
		uint32_t place=0;
		std::memcpy(&place,slot+8,4);
		if (const auto found=menu_capacity.find(handle); found!=menu_capacity.end() && found->second.first==place && size<=found->second.second)
			at=place;
	}
	std::memset(slot,0,8);
	if (menu->items.size()>4096 || size>menu_area-menu_blocks)
		return;
	if (at==menu_used && menu_used+size>menu_area) {
		// The blocks are full of old copies: every menu is written again from the start.
		std::memset(menu_table,0,menu_blocks);
		menu_used=menu_blocks;
		menu_capacity.clear();
		for (const auto other : objects.menu_handles())
			if (const auto *record=objects.menu(other); record && menu_used+menu_block_size(*record)<=menu_area) publish_menu(other,record);
		return;
	}
	auto *block=menu_table+at;
	uint32_t text=uint32_t(at+menu->items.size()*32);
	for (const auto &item : menu->items) {
		const uint32_t fields[4]={item.type,item.state,item.id,uint32_t(item.text.size())};
		std::memcpy(block,fields,16);
		std::memcpy(block+16,&item.submenu,8);
		std::memcpy(block+24,&text,4);
		const uint32_t told=menu_item_state(item);
		std::memcpy(block+28,&told,4);
		std::memcpy(menu_table+text,item.text.data(),item.text.size()*2);
		text+=uint32_t(item.text.size()*2);
		block+=32;
	}
	const uint32_t place[2]={uint32_t(at),uint32_t(menu->items.size())};
	std::memcpy(slot+8,place,8);
	if (at==menu_used) {
		menu_capacity[handle]={uint32_t(at),size};
		menu_used+=size;
	}
	std::memcpy(slot,&handle,8);
}

bool NativeWindows::menu_matches(uint64_t handle,const DesktopMenu &menu) const
{
	const auto *slot=menu_table+(handle%menu_slots)*16;
	uint64_t occupant=0;
	uint32_t place[2]={};
	std::memcpy(&occupant,slot,8);
	std::memcpy(place,slot+8,8);
	if (occupant!=handle) return true;
	if (place[1]!=menu.items.size()) return false;
	const auto *block=menu_table+place[0];
	for (const auto &item : menu.items) {
		uint32_t fields[4]={},text=0,told=0;
		uint64_t submenu=0;
		std::memcpy(fields,block,16);
		std::memcpy(&told,block+28,4);
		std::memcpy(&submenu,block+16,8);
		std::memcpy(&text,block+24,4);
		if (fields[0]!=item.type || fields[1]!=item.state || fields[2]!=item.id || fields[3]!=item.text.size() || submenu!=item.submenu || told!=menu_item_state(item) ||
			std::memcmp(menu_table+text,item.text.data(),item.text.size()*2))
			return false;
		block+=32;
	}
	return true;
}

void NativeWindows::publish_menus()
{
	if (!menu_table)
		return;
	auto &touched=objects.touched_menus().handles;
	if (objects.touched_menus().overflow) {
		std::memset(menu_table,0,menu_blocks);
		menu_used=menu_blocks;
		menu_capacity.clear();
		for (const auto handle : objects.menu_handles()) publish_menu(handle,objects.menu(handle));
		objects.touched_menus().overflow=false;
		touched.clear();
	}
	// Menus handed out since the guest last ran are written again. None is watched as windows are: the calls that change menus never run
	// the guest while they hold one.
	for (const auto handle : objects.touched_menus().settled())
		publish_menu(handle,objects.menu(handle));
	touched.clear();
}

void NativeWindows::set_region_table(uint8_t *table)
{
	region_table=table;
	const DesktopScope desktop_scope;
	objects.touched_regions().overflow=true;
	publish_regions();
}

void NativeWindows::publish_region(uint64_t handle)
{
	auto *record=region_table+(handle%region_records)*region_record;
	uint64_t occupant=0;
	std::memcpy(&occupant,record,8);
	const auto *region=objects.region(handle);
	if (!region) {
		if (occupant==handle) std::memset(record,0,8);
		return;
	}
	// Two regions whose handles share the low bits: the first keeps the record and the other is answered by the runtime.
	if (occupant && occupant!=handle && objects.region(occupant))
		return;
	std::memset(record,0,8);
	const auto rectangles=region->rectangles();
	const auto box=region->bounds();
	const uint32_t count=uint32_t(std::min<size_t>(rectangles.size(),UINT32_MAX)),complexity=region->complexity();
	const int32_t bounds[4]{box.left,box.top,box.right,box.bottom};
	std::memcpy(record+8,&count,4);
	std::memcpy(record+12,&complexity,4);
	std::memcpy(record+16,bounds,16);
	if (rectangles.size()<=region_rectangles)
		for (size_t index=0;index<rectangles.size();++index) {
			const int32_t fields[4]{rectangles[index].left,rectangles[index].top,rectangles[index].right,rectangles[index].bottom};
			std::memcpy(record+32+index*16,fields,16);
		}
	std::memcpy(record,&handle,8);
}

void NativeWindows::publish_regions()
{
	if (!region_table)
		return;
	auto &touched=objects.touched_regions();
	if (touched.overflow) {
		std::memset(region_table,0,region_records*region_record);
		for (const auto handle : objects.region_handles()) publish_region(handle);
		touched.overflow=false;
		touched.handles.clear();
	}
	for (const auto handle : touched.settled()) publish_region(handle);
	touched.handles.clear();
}

void NativeWindows::set_bitmap_table(uint8_t *table)
{
	bitmap_table=table;
	const DesktopScope desktop_scope;
	objects.touched_bitmaps().overflow=true;
	publish_bitmaps();
}

// What GetObject answers for a bitmap in 32 bytes (see NativeDesktop::get_object).
static std::array<uint8_t,32> bitmap_fields_of(const DesktopBitmap &bitmap)
{
	std::array<uint8_t,32> bytes{};
	const auto put=[&](size_t offset,auto value) { std::memcpy(bytes.data()+offset,&value,sizeof(value)); };
	put(4,int32_t(bitmap.width));
	put(8,int32_t(bitmap.height));
	put(12,uint32_t(bitmap.stride ? bitmap.stride : bitmap.address ? size_t(bitmap.width)*4 : bitmap.bits.size()/bitmap.height));
	put(16,uint16_t(1));
	put(18,uint16_t(bitmap.depth));
	put(24,uint64_t(bitmap.dib_section ? bitmap.address : 0));
	return bytes;
}

void NativeWindows::publish_bitmap(uint64_t handle,const DesktopBitmap *bitmap,bool touched)
{
	auto *record=bitmap_table+(handle%bitmap_records)*bitmap_record;
	uint64_t occupant=0;
	std::memcpy(&occupant,record,8);
	if (!bitmap || !bitmap->height) {
		if (occupant==handle) std::memset(record,0,8);
		return;
	}
	// Two bitmaps whose handles share the low bits: the first keeps the record and the other is answered by the runtime.
	if (occupant && occupant!=handle && objects.bitmap(occupant))
		return;
	if (deferred(handle))
		return;
	const auto fields=bitmap_fields_of(*bitmap);
	// Bit 1: DeleteObject may release it in the guest, as it is neither a stock bitmap, nor a window's surface, nor selected anywhere.
	// Only a bitmap handed out since the guest last ran can have become selected (SelectObject looks it up), so only its selection
	// is looked for again; a bitmap a context let go keeps the bit clear and is released by the runtime, as before.
	uint64_t previous=0;
	if (occupant==handle) std::memcpy(&previous,record+8,8);
	const bool deletable=touched ? !bitmap->stock && !bitmap->shared && !objects.selected(handle) : (previous & 2)!=0;
	const uint64_t flags=(bitmap->dib_section ? 1 : 0) | (deletable ? 2 : 0);
	if (occupant==handle && !std::memcmp(record+8,&flags,8) && !std::memcmp(record+16,fields.data(),fields.size()))
		return;
	std::memset(record,0,8);
	std::memcpy(record+8,&flags,8);
	std::memcpy(record+16,fields.data(),fields.size());
	std::memcpy(record,&handle,8);
}

void NativeWindows::publish_bitmaps()
{
	if (!bitmap_table)
		return;
	auto &touched=objects.touched_bitmaps();
	if (touched.overflow) {
		std::memset(bitmap_table,0,bitmap_records*bitmap_record);
		watched_bitmaps.clear();
		for (const auto handle : objects.bitmap_handles()) publish_bitmap(handle,std::as_const(objects).bitmap(handle),true);
		touched.overflow=false;
		touched.handles.clear();
	}
	// As with windows: bitmaps handed out since the guest last ran are written again, and stay watched while the call goes on.
	for (const auto handle : touched.settled()) {
		const auto *bitmap=std::as_const(objects).bitmap(handle);
		publish_bitmap(handle,bitmap,true);
		const auto found=std::find_if(watched_bitmaps.begin(),watched_bitmaps.end(),[&](const auto &item) { return item.first==handle; });
		if (found!=watched_bitmaps.end()) {
			if (bitmap) { found->second=bitmap; found->depth=std::min(found->depth,api_depth); }
			else watched_bitmaps.erase(found);
		} else if (bitmap && watching) {
			watched_bitmaps.push_back({handle,bitmap,api_depth});
		}
	}
	touched.handles.clear();
	for ([[maybe_unused]] const auto &[handle,bitmap,depth] : watched_bitmaps) publish_bitmap(handle,bitmap,false);
	if (!api_depth) watched_bitmaps.clear();
}

void NativeWindows::set_system_table(uint8_t *table)
{
	system_table=table;
	const DesktopScope desktop_scope;
	for (int32_t index=0;index<128;++index) {
		const uint32_t value=system_metric(objects.nonclient_metrics(),index);
		std::memcpy(table+size_t(index)*4,&value,4);
	}
	for (int32_t index=0;index<64;++index) {
		const uint32_t value=objects.system_color(index);
		std::memcpy(table+512+size_t(index)*4,&value,4);
	}
	publish_keyboard_layout();
}

void NativeWindows::set_dc_table(uint8_t *table)
{
	dc_table=table;
	const DesktopScope desktop_scope;
	static_assert(brushes_at>=8+64*8 && brushes_at+DesktopObjects::shown_brushes*8<=dc_slots_at && brushes_at==0x400,"the drawn FillRect reads the brushes there");
	objects.set_brush_table(reinterpret_cast<uint64_t *>(table+brushes_at));
	objects.touched_dcs().overflow=true;
	publish_dcs();
}

void NativeWindows::apply_dc_log()
{
	if (!dc_table)
		return;
	uint32_t count=0;
	std::memcpy(&count,dc_table,4);
	for (uint32_t index=0;index<std::min<uint32_t>(count,64);++index) {
		uint64_t handle=0;
		std::memcpy(&handle,dc_table+8+size_t(index)*8,8);
		const auto *slot=dc_table+dc_slots_at+(handle%dc_slots)*dc_slot;
		uint64_t occupant=0;
		std::memcpy(&occupant,slot,8);
		auto *device=occupant==handle ? objects.dc(handle) : nullptr;
		if (!device)
			continue;
		std::memcpy(&device->text_color,slot+8,4);
		std::memcpy(&device->background_color,slot+12,4);
		std::memcpy(&device->background_mode,slot+16,4);
		std::memcpy(&device->text_align,slot+20,4);
	}
	std::memset(dc_table,0,4);
}

void NativeWindows::publish_dc(uint64_t handle,const DesktopDC *device)
{
	auto *slot=dc_table+dc_slots_at+(handle%dc_slots)*dc_slot;
	uint64_t occupant=0;
	std::memcpy(&occupant,slot,8);
	// The guest does not see what a metafile context records: its calls all come to the runtime.
	if (!device || device->recorder) {
		if (occupant==handle) std::memset(slot,0,8);
		return;
	}
	// Two contexts whose handles share the low bits: the first keeps the slot and the other is answered by the runtime.
	if (occupant && occupant!=handle && objects.dc(occupant))
		return;
	if (deferred(handle))
		return;
	// Where the logical origin lies on the context's pixels, as two 16-bit numbers; an origin they cannot hold, or a mapping that does more
	// than move, is left to the runtime.
	const bool near_origin=!device->mapped && device->user_dx>=INT16_MIN && device->user_dx<=INT16_MAX && device->user_dy>=INT16_MIN && device->user_dy<=INT16_MAX;
	const uint32_t origin=near_origin ? uint32_t(uint16_t(device->user_dx)) | uint32_t(uint16_t(device->user_dy))<<16 : 0x80008000U;
	// Drawing on a plain context depends on nothing but what the runtime holds, and nobody reads the pixels without the runtime: the guest
	// need not wait for it (see DrawingQueue).
	const auto *bitmap=std::as_const(objects).bitmap(device->bitmap);
	const bool plain=bitmap && bitmap->depth==32 && !bitmap->dib_section && !device->mapped && !device->path && !device->printer && !device->foreign;
	const uint32_t traits=(device->window ? 1U : 0U) | (plain ? 4U : 0U);
	const uint32_t fields[6]={device->text_color,device->background_color,device->background_mode,device->text_align,traits,origin};
	if (occupant==handle && !std::memcmp(slot+8,fields,24))
		return;
	std::memset(slot,0,8);
	std::memcpy(slot+8,fields,24);
	std::memcpy(slot,&handle,8);
}

void NativeWindows::publish_dcs()
{
	if (!dc_table)
		return;
	auto &touched=objects.touched_dcs();
	if (touched.overflow) {
		std::memset(dc_table+dc_slots_at,0,dc_slots*dc_slot);
		watched_dcs.clear();
		for (const auto handle : objects.dc_handles()) publish_dc(handle,std::as_const(objects).dc(handle));
		touched.overflow=false;
		touched.handles.clear();
	}
	// As with windows: contexts handed out since the guest last ran are written again, and stay watched while the call goes on.
	for (const auto handle : touched.settled()) {
		const auto *device=std::as_const(objects).dc(handle);
		publish_dc(handle,device);
		const auto found=std::find_if(watched_dcs.begin(),watched_dcs.end(),[&](const auto &item) { return item.first==handle; });
		if (found!=watched_dcs.end()) {
			if (device) { found->second=device; found->depth=std::min(found->depth,api_depth); }
			else watched_dcs.erase(found);
		} else if (device && watching) {
			watched_dcs.push_back({handle,device,api_depth});
		}
	}
	touched.handles.clear();
	for ([[maybe_unused]] const auto &[handle,device,depth] : watched_dcs) publish_dc(handle,device);
	if (!api_depth) watched_dcs.clear();
}

void NativeWindows::set_deferred_tables(uint8_t *log,uint8_t *icons)
{
	deferred_log=log;
	icon_table=icons;
	const DesktopScope desktop_scope;
	objects.touched_icons().overflow=true;
	publish_icons();
}

void NativeWindows::take_deferred(const std::function<void(uint32_t,uint64_t)> &apply)
{
	if (!deferred_log)
		return;
	uint32_t count=0;
	std::memcpy(&count,deferred_log,4);
	if (!count)
		return;
	std::memset(deferred_log,0,4);
	deferred_pending.clear();
	for (uint32_t index=0;index<std::min<uint32_t>(count,deferred_entries);++index) {
		uint64_t entry[2]={};
		std::memcpy(entry,deferred_log+16+size_t(index)*16,16);
		apply(uint32_t(entry[1]),entry[0]);
	}
}

void NativeWindows::publish_icons()
{
	if (!icon_table)
		return;
	auto &touched=objects.touched_icons();
	const auto publish=[&](uint64_t handle) {
		auto *slot=icon_table+(handle%icon_slots)*8;
		uint64_t occupant=0;
		std::memcpy(&occupant,slot,8);
		if (deferred(handle))
			return;
		if (std::as_const(objects).icon(handle)) {
			// Two icons whose handles share the low bits: the first keeps the slot and the other is answered by the runtime.
			if (!occupant || occupant==handle || !std::as_const(objects).icon(occupant)) std::memcpy(slot,&handle,8);
		} else if (occupant==handle) {
			std::memset(slot,0,8);
		}
	};
	if (touched.overflow) {
		std::memset(icon_table,0,icon_slots*8);
		for (const auto handle : objects.icon_handles()) publish(handle);
		touched.overflow=false;
	}
	for (const auto handle : touched.settled()) publish(handle);
	touched.handles.clear();
}

void NativeWindows::publish_words()
{
	publish_keys();
	if (system_table && published_accelerators!=objects.accelerators_version()) {
		published_accelerators=objects.accelerators_version();
		const auto tables=objects.accelerator_handles();
		const uint32_t count=tables.size()<=64 ? uint32_t(tables.size()) : UINT32_MAX;
		std::memset(system_table+1024,0,4);
		if (count!=UINT32_MAX) std::memcpy(system_table+1032,tables.data(),tables.size()*8);
		std::memcpy(system_table+1024,&count,4);
	}
	if (screen_block) {
		const uint32_t flags=1U | (has_hook(-1) ? 2U : 0U);
		std::memcpy(screen_block+loop_flags,&flags,4);
		const uint64_t shown_desktop=desktop && std::as_const(objects).window(desktop) ? desktop : 0;
		std::memcpy(screen_block+desktop_handle,&shown_desktop,8);
		__atomic_store_n(reinterpret_cast<uint64_t *>(screen_block+focus_window),focus,__ATOMIC_RELEASE);
		if (const auto was=__atomic_load_n(reinterpret_cast<uint64_t *>(screen_block+foreground_window),__ATOMIC_ACQUIRE);
			was!=active && std::getenv("RAVEN_TRACE_ACTIVATION"))
			fprintf(stderr,"raven: foreground published %llx over %llx in process %d on thread %u\n",(unsigned long long)active,
				(unsigned long long)was,int(getpid()),environment.thread_id());
		__atomic_store_n(reinterpret_cast<uint64_t *>(screen_block+foreground_window),active,__ATOMIC_RELEASE);
		const uint64_t position=uint64_t(uint32_t(cursor_x)) | uint64_t(uint32_t(cursor_y))<<32;
		__atomic_store_n(reinterpret_cast<uint64_t *>(screen_block+cursor_position),position,__ATOMIC_RELEASE);
		__atomic_store_n(reinterpret_cast<uint64_t *>(screen_block+focus_published),uint64_t(1),__ATOMIC_RELEASE);
	}
}

std::function<bool()> NativeWindows::desktop_condition(std::function<bool()> ready)
{
	return [ready = std::move(ready)] {
		const DesktopScope desktop_scope;
		return ready();
	};
}

void NativeWindows::api_left()
{
	// What the returning call touched is written now: the call is over, so no pointer of its can change it later.
	watching=false;
	publish_windows();
	watching=true;
	--api_depth;
	// What the returning call touched no longer needs watching for it.
	const auto outlived=[&](const auto &item) { return item.depth>api_depth; };
	std::erase_if(watched,outlived);
	std::erase_if(watched_bitmaps,outlived);
	std::erase_if(watched_dcs,outlived);
}

uint64_t NativeWindows::published_screen_dc() const
{
	return screen_block ? __atomic_load_n(reinterpret_cast<const uint64_t *>(screen_block+screen_dc),__ATOMIC_ACQUIRE) : 0;
}

void NativeWindows::screen_dc_use(std::string_view name)
{
	if (screen_block && __atomic_load_n(reinterpret_cast<uint64_t *>(screen_block+screen_dc),__ATOMIC_ACQUIRE))
		screen_dc_use(name,process.api_arguments(1)[0]);
}

void NativeWindows::screen_dc_use(std::string_view name, uint64_t first)
{
	if (!screen_block)
		return;
	const uint64_t published=__atomic_load_n(reinterpret_cast<uint64_t *>(screen_block+screen_dc),__ATOMIC_ACQUIRE);
	if (!published || name=="GetDeviceCaps" || name=="ReleaseDC")
		return;
	// Only the first argument: the calls that change a context take it there, and the other registers may hold anything.
	if (first==published && !move_screen_dc(published,1,2))
		move_screen_dc(published,0,2);
}

bool NativeWindows::dispatch(std::string_view name)
{
	const bool done=dispatch_call(name);
	finish_call();
	return done;
}

void NativeWindows::finish_call()
{
	if (released_surfaces.empty() && directory_work.empty()) return;
	const auto addresses=std::exchange(released_surfaces,{});
	const auto work=std::exchange(directory_work,{});
	const std::lock_guard order(directory_order);
	const DesktopRelease release;
	for (const auto address : addresses) process.unmap_memory(address);
	for (const auto &item : work) item();
}

void NativeWindows::directory(std::function<void()> work)
{
	// Under the shared lock a call changes only objects of its own thread, and nothing waits for it to let go.
	if (!desktop_lock().held_whole()) {
		const std::lock_guard order(directory_order);
		work();
		return;
	}
	directory_work.push_back(std::move(work));
}

bool NativeWindows::dispatch_call(std::string_view name)
{
	if (tree_dispatch(name) || system_dispatch(name)) return true;
	// A 32-bit program's window data accessors are served by the shared handlers, which apply style changes.
	if (process.mode()==NativeMode::x86 && (name=="GetWindowLongW" || name=="SetWindowLongW")) return false;
	const bool data=(name.starts_with("GetWindowLong") || name.starts_with("SetWindowLong") || name.starts_with("GetClassLong") || name.starts_with("SetClassLong"));
	const bool info=name=="GetClassInfoW" || name=="GetClassInfoExW" || name=="GetClassNameW" || name=="GetClassNameA" ||
		name=="RealGetWindowClassW" || name=="RealGetWindowClassA";
	const bool registration=name=="RegisterClassExW" || name=="RegisterClassW";
	const bool creation=name=="CreateWindowExW";
	const bool coordinate=name=="ClientToScreen" || name=="ScreenToClient";
	const bool adjustment=name=="AdjustWindowRect" || name=="AdjustWindowRectEx";
	if (!adjustment && name!="GetSystemMetrics" && !coordinate && name!="MapWindowPoints" && !info && !data && name!="CallWindowProcW" && !registration && !creation && name!="DestroyWindow" && name!="SendMessageW" && name!="SendMessageTimeoutW" && name!="IsWindow" &&
		name!="IsWindowUnicode" && name!="UnregisterClassW" && name!="ShowWindow" && name!="GetDC" && name!="GetWindowDC" && name!="WindowFromDC" && name!="ReleaseDC" &&
		name!="UpdateWindow" && name!="IsWindowVisible" && name!="BeginPaint" && name!="EndPaint" &&
		name!="PostMessageW" && name!="SendNotifyMessageW" && name!="SendMessageCallbackW" && name!="PostThreadMessageW" && name!="PeekMessageW" && name!="GetMessageW" && name!="DispatchMessageW" &&
		name!="TranslateMessage" && name!="PostQuitMessage" && name!="DefWindowProcW" &&
		name!="GetWindowTextW" && name!="InternalGetWindowText" && name!="GetWindowTextLengthW" && name!="SetWindowTextW" &&
		name!="GetFocus" && name!="SetFocus" && name!="GetActiveWindow" && name!="GetClientRect" && name!="GetWindowRect" &&
		name!="InvalidateRect" && name!="ValidateRect" && name!="GetUpdateRect") return false;
	const auto args=process.api_arguments(adjustment ? (name=="AdjustWindowRectEx" ? 4 : 3) : coordinate ? 2 : name=="MapWindowPoints" ? 4 : info ? 3 : data ? (name.starts_with("Set") ? 3 : 2) : name=="CallWindowProcW" ? 5 : registration ? 1 : creation ? 12 : name=="SendMessageW" ? 4 : name=="SendMessageTimeoutW" ? 7 :
		name=="PostMessageW" || name=="SendNotifyMessageW" || name=="SendMessageCallbackW" || name=="PostThreadMessageW" || name=="GetMessageW" || name=="DefWindowProcW" ? 4 : name=="PeekMessageW" ? 5 :
		name=="GetWindowTextW" || name=="InternalGetWindowText" || name=="InvalidateRect" || name=="GetUpdateRect" ? 3 :
		name=="SetWindowTextW" || name=="GetClientRect" || name=="GetWindowRect" || name=="ValidateRect" ? 2 :
		name=="UnregisterClassW" || name=="ShowWindow" || name=="ReleaseDC" || name=="BeginPaint" || name=="EndPaint" ? 2 : 1);
	uint64_t result=name=="GetMessageW" ? UINT64_MAX : 0;
	try {
		if (name=="GetSystemMetrics") {
			// The icon size belongs to the display the icons are drawn for; every other metric comes from the shared table.
			const auto index=int32_t(uint32_t(args[0]));
			if (index==11 || index==12) {
				const auto display=objects.display();result=index==11 ? display.width : display.height;
			} else result=system_metric(objects.nonclient_metrics(),index);
		}
		else if (adjustment) {
			const auto bytes=process.read_memory(args[0],16);
			const DesktopRect rect{int32_t(read(bytes,0,4)),int32_t(read(bytes,4,4)),int32_t(read(bytes,8,4)),int32_t(read(bytes,12,4))};
			const auto adjusted=adjust_window_rect(objects.nonclient_metrics(),rect,uint32_t(args[1]),uint32_t(args[2])!=0,name=="AdjustWindowRectEx" ? uint32_t(args[3]) : 0);
			std::array<uint8_t,16> output{};
			put(output,0,uint32_t(adjusted.left),4); put(output,4,uint32_t(adjusted.top),4);
			put(output,8,uint32_t(adjusted.right),4); put(output,12,uint32_t(adjusted.bottom),4);
			process.write_memory(args[0],output); result=1;
		} else if (coordinate) {
			if (!std::as_const(objects).window(args[0])) throw uint32_t(1400);
			map_points(name=="ClientToScreen" ? args[0] : 0,name=="ScreenToClient" ? args[0] : 0,args[1],1);
			result=1;
		} else if (name=="MapWindowPoints") result=map_points(args[0],args[1],args[2],uint32_t(args[3]));
		else if (info) result=class_info(name,args);
		else if (data) result=long_value(name,args);
		else if (name=="CallWindowProcW") {
			if (!args[0] || !invoke) throw uint32_t(120);
			const auto called=invoke(args[0],std::span<const uint64_t>(args).subspan(1));
			if (called.stop!=NativeStop::returned) throw called;
			result=called.value;
		}
		else if (name=="GetFocus") result=focus;
		else if (name=="GetActiveWindow") result=active;
		else if (name=="SetFocus") result=set_focus(args[0]);
		else if (name=="InvalidateRect" || name=="ValidateRect") {
			if (!args[0]) throw uint32_t(120);
			const auto rect=update_rect(args[0],args[1]);
			if (!(name=="InvalidateRect" ? objects.invalidate(args[0],rect,args[2]!=0) : objects.validate(args[0],rect))) throw uint32_t(8);
			result=1;
		} else if (name=="GetUpdateRect") {
			const auto *window=std::as_const(objects).window(args[0]); if (!window) throw uint32_t(1400);
			if (args[2]) throw uint32_t(120);
			const auto rect=window->update.bounds();
			if (args[1]) {
				std::array<uint8_t,16> bytes{};
				put(bytes,0,uint32_t(rect.left),4); put(bytes,4,uint32_t(rect.top),4);
				put(bytes,8,uint32_t(rect.right),4); put(bytes,12,uint32_t(rect.bottom),4);
				process.write_memory(args[1],bytes);
			}
			result=!window->update.empty();
		}
		else if (name=="GetClientRect" || name=="GetWindowRect") {
			const auto *window=std::as_const(objects).window(args[0]);
			DesktopRect bounds{};
			if (window) bounds=name=="GetClientRect" ? DesktopRect{0,0,window->width,window->height} : window->outer;
			else if (const auto place=name=="GetWindowRect" ? guest_place(args[0]) : std::nullopt) bounds=*place;
			else {
				const auto size=name=="GetClientRect" ? foreign_window_size(args[0]) : std::nullopt;
				if (!size || size->first>INT32_MAX || size->second>INT32_MAX) throw uint32_t(1400);
				bounds={0,0,int32_t(size->first),int32_t(size->second)};
			}
			std::array<uint8_t,16> rect{};
			put(rect,0,uint32_t(bounds.left),4); put(rect,4,uint32_t(bounds.top),4);
			put(rect,8,uint32_t(bounds.right),4); put(rect,12,uint32_t(bounds.bottom),4);
			process.write_memory(args[1],rect); result=1;
		}
		else if (name=="DefWindowProcW") result=default_message(args);
		// The title of another process's window comes from what it published; its procedure is not asked.
		else if (const auto foreign=(name=="GetWindowTextLengthW" || name=="GetWindowTextW") && !own_window(args[0]) ?
			foreign_window_traits(args[0]) : std::nullopt) {
			const auto title=from_utf8(foreign->title);
			if (name=="GetWindowTextLengthW") result=title.size();
			else if (int32_t(args[2])>0) {
				const auto count=std::min<size_t>(title.size(),size_t(uint32_t(args[2]))-1);
				std::vector<uint8_t> bytes((count+1)*2);
				std::memcpy(bytes.data(),title.data(),count*2);
				process.write_memory(args[1],bytes);
				result=count;
			}
		}
		else if (name=="GetWindowTextLengthW") result=send(args[0],0x0e,0,0);
		else if (name=="SetWindowTextW") result=send(args[0],0x0c,0,args[1]);
		else if (name=="GetWindowTextW") {
			if (int32_t(args[2])>0) result=send(args[0],0x0d,uint32_t(args[2]),args[1]);
		}
		else if (name=="InternalGetWindowText") {
			if (int32_t(args[2])>0) result=copy_window_text(args[0],args[1],uint32_t(args[2]));
		}
		else if (name=="PostMessageW") {
			if (points_to_memory(uint32_t(args[1])) && std::as_const(objects).window(args[0])) throw uint32_t(1159);
			post(args[0],uint32_t(args[1]),args[2],args[3]);
			result=1;
		}
		// A notification does not wait for the receivers, which get it in their queues.
		else if (name=="SendNotifyMessageW") {
			if (points_to_memory(uint32_t(args[1])) && !to_every_window(args[0])) throw uint32_t(1159);
			if (own_window(args[0])) notify(args[0],uint32_t(args[1]),args[2],args[3]);
			else if (!foreign_window_size(args[0]) || to_every_window(args[0]) || !notify_foreign_message(args[0],uint32_t(args[1]),args[2],args[3]))
				post(args[0],uint32_t(args[1]),args[2],args[3]);
			result=1;
		}
		// SendMessageCallbackW: a window of this thread answers at once and the callback follows its procedure; one of another thread
		// answers in that thread without this one waiting. With no callback and 1 as its data the message waits as a sent one for a
		// window of this thread too, as Windows has it, until the thread next looks at its messages. A broadcast calls no routine back.
		else if (name=="SendMessageCallbackW") {
			const auto callback_arguments=process.api_arguments(6);
			const auto *window=std::as_const(objects).window(args[0]);
			const auto me=environment.thread_id();
			const bool queued=!callback_arguments[4] && callback_arguments[5]==1;
			if (to_every_window(args[0])) {
				post(args[0],uint32_t(args[1]),args[2],args[3]);
				result=1;
			}
			else if (!window) throw uint32_t(1400);
			else if ((window->thread && me && window->thread!=me) || (queued && (window->thread ? window->thread : me))) {
				auto item=std::make_shared<SentMessage>(SentMessage{args[0],uint32_t(args[1]),args[2],args[3],0,window->thread ? window->thread : me});
				item->from=me;
				item->callback=callback_arguments[4];
				item->data=callback_arguments[5];
				sent.push_back(item);
				queue_changed(item->thread,0x40);
				result=1;
			} else {
				const uint64_t arguments[]{args[0],args[1],callback_arguments[5],send(args[0],uint32_t(args[1]),args[2],args[3])};
				if (callback_arguments[4]) {
					const auto called=invoke(callback_arguments[4],arguments);
					if (called.stop!=NativeStop::returned) throw called;
				}
				result=1;
			}
		}
		// A message for a thread has no window and goes to that thread's queue.
		else if (name=="PostThreadMessageW") {
			if (messages.size()>=10000) throw uint32_t(1816);
			queue({0,args[2],args[3],uint32_t(args[1]),message_time(),cursor_x,cursor_y,0,uint32_t(args[0])});
			result=1;
		}
		else if (name=="PostQuitMessage") { const auto me=environment.thread_id(); quits[me]=uint32_t(args[0]); queue_changed(me,0x108); }
		else if (name=="PeekMessageW" || name=="GetMessageW") result=retrieve(args,name=="GetMessageW");
		else if (name=="DispatchMessageW" || name=="TranslateMessage") {
			const auto layout=message_layout(process.mode()==NativeMode::x86);
			const auto bytes=process.read_memory(args[0],layout.size);
			const auto message=uint32_t(read(bytes,layout.message,4));
			if (name=="TranslateMessage") {
				if (message==0x100 || message==0x101 || message==0x104 || message==0x105) {
					// The character comes with the key message the thread retrieved last. Another key message (one the program made, or an
					// earlier one it kept) is accepted as Windows accepts it, without a character to post.
					const bool current=key_translation && key_translation->window==read(bytes,0,layout.pointer) && key_translation->message==message &&
						key_translation->wparam==read(bytes,layout.wparam,layout.pointer) && key_translation->lparam==read(bytes,layout.lparam,layout.pointer) &&
						key_translation->time==read(bytes,layout.time,4);
					const auto key=current ? *key_translation : Message{};
					if (current && message==0x100 && (key.wparam & 0xffff)==0xe5) translate_composition(key);
					else if (current && (message==0x100 || message==0x104) && key.character) {
						// Posted character messages are retrieved before input still waiting in the queue.
						const auto units=key.character>0xffff ? 2U : 1U;
						const uint32_t kind=message==0x104 ? 0x106U : 0x102U;
						if (messages.size()>10000-units) throw std::runtime_error("guest character queue limit reached");
						queue_changed(environment.thread_id(),0x108);
						if (units==2) {
							const auto value=key.character-0x10000;
							messages.insert(messages.begin(),Message{key.window,0xd800+(value>>10),key.lparam,kind,key.time,key.x,key.y,0,environment.thread_id()});
							messages.insert(messages.begin()+1,Message{key.window,0xdc00+(value & 0x3ff),key.lparam,kind,key.time,key.x,key.y,0,environment.thread_id()});
						} else messages.insert(messages.begin(),Message{key.window,key.character,key.lparam,kind,key.time,key.x,key.y,0,environment.thread_id()});
					}
					result=1;
				} else if (message>=0x100 && message<=0x109) throw uint32_t(120);
			} else if (message==0x113 && read(bytes,layout.lparam,layout.pointer)) {
				// A timer with its own callback bypasses the window procedure, and a thread timer, which has no window, runs it too.
				if (!invoke) throw std::runtime_error("native window callbacks are not connected");
				const uint64_t arguments[]{read(bytes,0,layout.pointer),0x113,read(bytes,layout.wparam,layout.pointer),read(bytes,layout.time,4)};
				const auto called=invoke(read(bytes,layout.lparam,layout.pointer),arguments);
				if (called.stop!=NativeStop::returned) throw called;
				result=0;
			} else if (read(bytes,0,layout.pointer)) {
				const auto target=read(bytes,0,layout.pointer);
				dispatching=true;
				result=send(target,message,read(bytes,layout.wparam,layout.pointer),read(bytes,layout.lparam,layout.pointer));
			}
		}
		else if (registration) {
			const bool extended=name=="RegisterClassExW";
			const bool narrow=process.mode()==NativeMode::x86;
			const size_t P=narrow ? 4 : 8;
			// WNDCLASSW fields follow style at 0; the 32-bit WNDCLASSEXW shifts all of them by its cbSize.
			const size_t shift=narrow && extended ? 4 : 0;
			const size_t size=narrow ? (extended ? 48 : 40) : (extended ? 80 : 72);
			const auto bytes=process.read_memory(args[0],size);
			if (extended && read(bytes,0,4)!=size) throw uint32_t(87);
			const auto style=uint32_t(read(bytes,extended ? 4 : 0,4));
			const auto icon=read(bytes,3*P+8+shift,P),cursor=read(bytes,4*P+8+shift,P),menu_name=read(bytes,6*P+8+shift,P);
			if ((icon && !objects.icon(icon)) || (cursor && !objects.icon(cursor))) throw uint32_t(1402);
			const auto class_extra=int32_t(uint32_t(read(bytes,2*P+shift,4))),window_extra=int32_t(uint32_t(read(bytes,2*P+4+shift,4)));
			if (class_extra<0 || window_extra<0) throw uint32_t(87);
			if (class_extra>4096 || window_extra>4096) throw uint32_t(120);
			const auto background=read(bytes,5*P+8+shift,P);
			if (background && background>31 && !objects.brush(background)) throw uint32_t(background<=32 ? 120 : 6);
			const auto procedure=wide_procedure(read(bytes,P+shift,P));
			auto instance=read(bytes,2*P+8+shift,P);
			// A class registered without a module is the program's: PEB.ImageBaseAddress.
			if (!instance) instance=read(process.read_memory(environment.peb()+(narrow ? 8 : 0x10),P),0,P);
			auto class_name=text(read(bytes,7*P+8+shift,P));
			if (!procedure || class_name.empty()) throw uint32_t(87);
			// Inside an activation context whose assembly declares the class, it registers under its versioned name.
			if (auto &contexts=activation_contexts(); contexts.current_thread)
				if (auto versioned=contexts.registered_name(contexts.current_thread(),class_name)) class_name=std::move(*versioned);
			if (objects.class_registered(instance,class_name,(style & 0x4000)!=0)) throw uint32_t(1410);
			DesktopClass definition{std::move(class_name),instance,procedure,background,uint32_t(window_extra),std::vector<uint8_t>(size_t(class_extra)),style};
			definition.icon=icon; definition.cursor=cursor;
			if (menu_name && menu_name<=UINT16_MAX) definition.menu_id=uint32_t(menu_name);
			else if (menu_name) definition.menu_name=window_text(menu_name);
			const auto id=objects.register_class(std::move(definition));
			if (!id) throw uint32_t(8);
			result=objects.window_class(id)->atom;
		} else if (creation) result=create(args);
		else if (name=="SendMessageW") result=send(args[0],uint32_t(args[1]),args[2],args[3]);
		// A window of the process answers at once, so only another program's can let the time limit run out.
		else if (name=="SendMessageTimeoutW") {
			uint64_t answer=0;
			if (to_every_window(args[0])) answer=send_to_all(uint32_t(args[1]),args[2],args[3],std::chrono::milliseconds(uint32_t(args[5])));
			else {
				if (own_window(args[0])) answer=send(args[0],uint32_t(args[1]),args[2],args[3]);
				else if (!foreign_window_size(args[0])) throw uint32_t(1400);
				else if (const auto foreign=send_foreign(args[0],uint32_t(args[1]),args[2],args[3],std::chrono::milliseconds(uint32_t(args[5])))) answer=*foreign;
				// The time ran out: ERROR_TIMEOUT, and nothing is returned.
				else throw uint32_t(1460);
			}
			if (args[6]) {
				const auto width=process.mode()==NativeMode::x86 ? 4 : 8;
				std::vector<uint8_t> bytes(width);
				for (size_t at=0;at<bytes.size();++at) bytes[at]=uint8_t(answer>>(8*at));
				process.write_memory(args[6],bytes);
			}
			result=1;
		}
		else if (name=="DestroyWindow") result=destroy(args[0]);
		else if (name=="WindowFromDC") {
			// The window a device context belongs to: a window's own context names it, the screen's names the desktop, any other has none.
			const auto *device=objects.dc(args[0]);
			result=device && device->window && std::as_const(objects).window(device->window) ? device->window : 0;
		}
		else if (name=="GetDC" || name=="GetWindowDC") {
			// Parallel guests trap here: the host owns the cache until the guest preludes can publish atomically.
			if (process.parallel() && screen_block && !args[0] && name=="GetDC") {
				const auto cached=published_screen_dc();
				if (cached && objects.dc(cached) && move_screen_dc(cached,0,1)) {
					process.return_api(cached);
					return true;
				}
			}
			// A null window selects the screen, which is the desktop window's surface.
			const auto target=args[0] ? args[0] : desktop_window();
			if (!std::as_const(objects).window(target)) { result=foreign_dc(target); process.return_api(result); return true; }
			prepare_surface(target);
			surface_dc(target);
			// Without a display no frame is presented, and the window's own is drawn when the program can come to see it.
			if (name=="GetWindowDC" && !presentation.present) paint_nonclient(target);
			const auto *window=std::as_const(objects).window(target);
			if (!window) throw uint32_t(1400);
			DesktopDC device{window->bitmap,window->bitmap,target}; device.leased=true;
			objects.configure_window_dc(target,device,name=="GetWindowDC");
			result=objects.add(device);
			if (!result) throw uint32_t(8);
			if (!args[0] && name=="GetDC") publish_screen_dc(target);
		}
		else if (name=="BeginPaint") {
			prepare_surface(args[0]);
			auto *window=objects.window(args[0]); if (!window) throw uint32_t(1400);
			const bool narrow=process.mode()==NativeMode::x86;
			const size_t P=narrow ? 4 : 8;
			const auto old=process.read_memory(args[1],narrow ? 64 : 72); process.write_memory(args[1],old);
			if (window->painting) {
				// A paint begun inside another of the same window gets a context of its own over what is left to update, which the
				// first paint already took: nothing, and an empty paint rectangle.
				surface_dc(args[0]);
				const auto *painted=std::as_const(objects).window(args[0]);
				DesktopDC device{painted->bitmap,painted->bitmap,args[0]}; device.leased=true;
				objects.configure_window_dc(args[0],device,false);
				device.clip=DesktopRegion{};
				result=objects.add(device);
				if (!result) throw uint32_t(8);
				std::vector<uint8_t> output(old.size());
				put(output,0,result,P);
				process.write_memory(args[1],output);
				process.return_api(result);
				return true;
			}
			const auto paint=start_paint(args[0]);
			std::vector<uint8_t> output(old.size());
			put(output,0,paint.dc,P); put(output,P,paint.erase,4);
			put(output,P+4,uint32_t(paint.rect.left),4); put(output,P+8,uint32_t(paint.rect.top),4);
			put(output,P+12,uint32_t(paint.rect.right),4); put(output,P+16,uint32_t(paint.rect.bottom),4);
			process.write_memory(args[1],output); result=paint.dc;
		} else if (name=="EndPaint") {
			auto *window=objects.window(args[0]); if (!window) throw uint32_t(1400);
			const bool narrow=process.mode()==NativeMode::x86;
			const auto paint=process.read_memory(args[1],narrow ? 64 : 72);
			// A paint the window's surface ended early, when the window changed size inside it, has nothing left to finish; EndPaint
			// still succeeds, as it always does on Windows.
			const uint64_t context=read(paint,0,narrow ? 4 : 8);
			if (window->painting && context!=window->dc) {
				// The end of a paint begun inside another: its own context goes, and the outer paint goes on.
				const auto *device=objects.dc(context);
				if (!device || !device->leased || device->window!=args[0]) throw uint32_t(87);
				objects.erase(context);
				process.return_api(1);
				return true;
			}
			if (window->painting) finish_paint(args[0]);
			if (objects.window_visible(args[0])) present_drawn(args[0]);
			result=1;
		}
		else if (name=="ReleaseDC") {
			const auto owner=args[0] ? args[0] : desktop_window();
			const auto *window=std::as_const(objects).window(owner);
			const auto *device=objects.dc(args[1]);
			// Releasing the context of another process's window hands the frame drawn into it to that process.
			if (!window && device && device->foreign==owner) {
				if (const auto found=foreign_targets.find(owner); found!=foreign_targets.end() && found->second.surface) found->second.surface->publish_frame();
				result=objects.erase(args[1]);
			}
			if (window) {
				if (!device || !device->leased || device->window!=owner) throw uint32_t(1400);
				if (process.parallel() && screen_block && !args[0] && published_screen_dc()==args[1] && move_screen_dc(args[1],1,0)) {
					process.return_api(1);
					return true;
				}
				result=objects.erase(args[1]);
				// The published context comes back here once a call changed it; a fresh one takes its place.
				if (withdraw_screen_dc(args[1])) publish_screen_dc(owner);
			}
		} else if (name=="IsWindowVisible") {
			if (std::as_const(objects).window(args[0])) result=objects.window_visible(args[0]);
			else if (const auto foreign=foreign_window_traits(args[0])) result=foreign->visible;
		} else if (name=="ShowWindow") {
			if (show_foreign(args[0],uint32_t(args[1]))) result=1;
			else result=show_window(args[0],uint32_t(args[1])==10 ? environment.show_default() : uint32_t(args[1]));
		} else if (name=="UpdateWindow") {
			if (!std::as_const(objects).window(args[0])) throw uint32_t(1400);
			if (std::as_const(objects).window(args[0])->needs_paint()) send(args[0],0x0f,0,0);
			result=1;
		}
		else if (name=="UnregisterClassW") {
			const auto error=objects.unregister_class(atom(args[0],args[1]));
			if (error) throw error;
			result=1;
		} else result=objects.window(args[0])!=nullptr || foreign_window_size(args[0]).has_value();
	} catch (uint32_t error) { environment.set_last_error(error); }
	catch (const std::bad_alloc &) { environment.set_last_error(8); }
	catch (const std::runtime_error &failure) {
		const std::string_view message=failure.what();
		if (std::getenv("RAVEN_TRACE_API")) std::cerr << "raven: " << message << "\n";
		if (message.find("readable")==message.npos && message.find("writable")==message.npos) throw;
		environment.set_last_error(998);
	}
	process.return_api(result);
	return true;
}

}
