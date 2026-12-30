#include "wayland.h"
#include "output_layout.h"
#include "wayland_cursor.h"
#include "wayland_frames.h"
#ifdef RAVEN_WAYLAND_TABLET
#include "wayland_tablets.h"
#endif
#include "wayland_text_input.h"
#include "xdg-shell-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
#include "cursor-shape-v1-client-protocol.h"
#endif
#ifdef RAVEN_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif

#include <wayland-client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <optional>
#include <set>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace raven {

#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
// The named shape that looks like a system cursor of Windows; the ones without a counterpart show the default pointer.
static uint32_t cursor_shape(uint32_t cursor)
{
	switch (cursor) {
	case 32513: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
	case 32514: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT;
	case 32515: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
	case 32642: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
	case 32643: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
	case 32644: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
	case 32645: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
	case 32640: case 32646: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE;
	case 32648: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED;
	case 32649: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
	case 32650: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_PROGRESS;
	case 32651: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP;
	default: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
	}
}
#endif

struct WaylandPresentation::State {
	struct Output {
		wl_output *proxy=nullptr;
		zxdg_output_v1 *logical=nullptr;
		struct Geometry { int32_t x=0,y=0,width=0,height=0; } mode, pending, current;
		int32_t scale=1,transform=0;
		void commit() {
			current=pending;
			if (current.width>0 && current.height>0) return;
			current=mode;
			if (transform & 1) std::swap(current.width,current.height);
			current.width/=scale; current.height/=scale;
		}
		// Its size in its own pixels, whichever way it is turned.
		std::pair<int32_t,int32_t> pixels() const { return transform & 1 ? std::pair{mode.height,mode.width} : std::pair{mode.width,mode.height}; }
		// How many of its pixels are one of the compositor's units: a multiple of 1/120, as compositors keep it, that the rounded size in
		// units hides.
		double density() const {
			if (current.width<=0 || pixels().first<=0) return 1;
			return std::clamp(std::round(pixels().first*120.0/current.width)/120,1.0,5.0);
		}
		~Output() {
			if (logical) zxdg_output_v1_destroy(logical);
			if (proxy) {
				if (wl_output_get_version(proxy)>=3) wl_output_release(proxy);
				else wl_output_destroy(proxy);
			}
		}
	};
	struct Buffer {
		wl_buffer *proxy=nullptr;
		// The pool stays with the buffer, with room for a larger frame: a window that changes size cuts its next buffers from pages
		// both processes already hold.
		wl_shm_pool *pool=nullptr;
		void *pixels=MAP_FAILED;
		size_t size=0,capacity=0;
		uint32_t width=0,height=0;
		// What changed since this buffer last received a frame (left, top, right, bottom): only that part is copied into it again.
		std::array<int32_t,4> stale{0,0,0,0};
		bool released=false;
		// Whether its pixels carry premultiplied alpha (ARGB) or are opaque (XRGB).
		bool alpha=false;
		~Buffer() { if (proxy) wl_buffer_destroy(proxy); if (pool) wl_shm_pool_destroy(pool); if (pixels!=MAP_FAILED) munmap(pixels,capacity); }
	};
	struct Surface {
		const State *host=nullptr;
		wl_surface *proxy=nullptr;
		xdg_surface *shell=nullptr;
		xdg_toplevel *role=nullptr;
		xdg_popup *popup=nullptr;
		// A window another owns that takes no grab is a subsurface of the owner's host window: this is its role, the window it lies on
		// and the surface of that window it was made for.
		wl_subsurface *attached=nullptr;
		uint64_t attached_to=0,attached_serial=0;
		bool is_popup=false;
		// Where a popup or an attached window sits on its parent, and whether it took a grab.
		int32_t popup_x=0,popup_y=0;
		bool grabbed=false;
		bool configured=false, closed=false, resized=false, close_posted=false, first_frame=false, maximized=false, mapped=false, alpha=false, iconic=false;
		// What the compositor was last told of the surface's opaque area: all of it, none of it, or nothing yet.
		std::optional<bool> opaque;
		// Whether the compositor's last configure shows the window maximized, whether the state Raven asked for is still to come, and
		// whether the program was told of a state the compositor chose itself.
		bool shown_maximized=false, state_asked=true, state_reported=false;
		// Whether the window covers the screen and the compositor was asked to show it full screen.
		bool full_screen=false;
		// The outputs that show some of the window, and the one the program was last told of.
		std::vector<wl_output *> outputs;
		wl_output *told=nullptr;
		// The output it was asked to be full screen on.
		wl_output *asked=nullptr;
		// How many of its pixels are one of the compositor's units (see State::density) in the frames it is given.
		double density=1;
		// How much larger than its pixels the window is shown: a program that gave the screen a smaller size fills the output.
		double zoom=1;
#ifdef RAVEN_WAYLAND_VIEWPORTER
		wp_viewport *viewport=nullptr;
#endif
		// The size of the window geometry, and where it starts in the frame.
		uint32_t width=0,height=0,pending_width=0,pending_height=0;
		int32_t geometry_x=0,geometry_y=0;
		std::vector<std::unique_ptr<Buffer>> buffers;
		// The buffer of the last commit, whose pixels are what the compositor shows, and the hash of each of its rows.
		Buffer *shown=nullptr;
		std::vector<uint64_t> row_hashes;
		// Tells this surface from one made later for the same window, which surfaces stacked over it must be attached to again.
		static inline uint64_t made=0;
		const uint64_t serial=++made;
		~Surface() {
#ifdef RAVEN_WAYLAND_VIEWPORTER
			if (viewport) wp_viewport_destroy(viewport);
#endif
			if (attached) wl_subsurface_destroy(attached);
			if (popup) xdg_popup_destroy(popup);
			if (role) xdg_toplevel_destroy(role);
			if (shell) xdg_surface_destroy(shell);
			if (proxy) wl_surface_destroy(proxy);
		}
	};
	wl_display *display=nullptr;
	// The connection as the thread that watches it sees it (see DesktopPresentation::unread), which may outlive this state.
	struct Watched {
		std::mutex lock;
		wl_display *display=nullptr;
	};
	std::shared_ptr<Watched> watched=std::make_shared<Watched>();
	wl_registry *registry=nullptr;
	wl_compositor *compositor=nullptr;
	wl_subcompositor *subcompositor=nullptr;
	wl_shm *shm=nullptr;
	zxdg_output_manager_v1 *output_manager=nullptr;
	std::map<uint32_t,std::unique_ptr<Output>> outputs;
	// How many pixels of the program are one of the compositor's units. More than one where the program draws for the output's own pixels:
	// each window is then shown that much smaller than its pixels, which puts one on each pixel of the output.
	double density=1;
	// Whether each window is drawn for the output it is on instead, and the density each one that was told of is drawn for.
	bool by_output=false;
	std::map<uint64_t,double> densities;
	xdg_wm_base *shell=nullptr;
	wl_seat *seat=nullptr;
	wl_pointer *pointer=nullptr;
	wl_keyboard *keyboard=nullptr;
	// Relative motion of the mouse and the constraint that keeps the pointer in (or holds it on) one window.
	zwp_relative_pointer_manager_v1 *relative_manager=nullptr;
	zwp_relative_pointer_v1 *relative=nullptr;
	zwp_pointer_constraints_v1 *constraints=nullptr;
	zwp_confined_pointer_v1 *confined=nullptr;
	zwp_locked_pointer_v1 *locked=nullptr;
	int64_t relative_x=0,relative_y=0;
	// The accelerated relative motion of the pointer frame being received, and whether the frame also moved the pointer to a place: a
	// compositor may report a mouse by relative motion alone for a while (labwc over a full screen game), and the cursor follows it.
	int64_t frame_x=0,frame_y=0;
	bool moved_relatively=false,moved_to_place=false;
	// The requested rectangle survives a change of pointer on the seat.
	uint64_t constrained_window=0;
	std::array<int32_t,4> constraint{};
#ifdef RAVEN_WAYLAND_VIEWPORTER
	wp_viewporter *viewporter=nullptr;
#endif
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
	wp_cursor_shape_manager_v1 *shape_manager=nullptr;
	wp_cursor_shape_device_v1 *shape_device=nullptr;
#endif
	// The cursor the program shows and the serial of the pointer's arrival on one of its surfaces, which setting the cursor quotes.
	uint32_t cursor=32512,enter_serial=0;
	// The picture of a cursor of the program, and what shows it once there was one.
	std::shared_ptr<const CursorPicture> cursor_picture;
	std::unique_ptr<WaylandCursor> picture_cursor;
	bool pointer_inside=false;
	uint64_t pointer_window=0;
	uint64_t keyboard_window=0;
	std::optional<WaylandTextInput> text_input{std::in_place,[this](TextComposition composition) {
		DesktopEvent event{keyboard_window,0,0,0,DesktopEventKind::composition};
		event.composition=std::make_shared<TextComposition>(std::move(composition));
		keyboard_event(std::move(event));
	}};
	int32_t pointer_x=0,pointer_y=0;
#ifdef RAVEN_WAYLAND_TABLET
	std::optional<WaylandTablets> tablets{std::in_place,WaylandTablets::Host{
		[this](wl_surface *surface) {
			for (const auto &[handle,window] : surfaces) if (window->proxy==surface) return std::pair{handle,window->zoom};
			return std::pair{uint64_t(0),1.0};
		},
		[this](DesktopEvent event) { keyboard_event(std::move(event)); },
		[this](uint32_t serial,bool pressed) {
			last_serial=serial;
			if (pressed) press_serial=serial;
			else show_cursor();
		}}};
#endif
	bool input_failed=false;
	// Serial of the newest input event, and of the newest button or key press: a compositor grants a popup grab only for a press.
	uint32_t last_serial=0,press_serial=0;
	// Pointer buttons held down, and a window whose move the window menu asked for while none was: the compositor starts a move only
	// from a press, so the move begins with the next press on that window, as a click ends the move on Windows; a key cancels it.
	uint32_t buttons_down=0;
	uint64_t pending_move=0;
	const char *input_error="unsupported native input event or input queue exhaustion";
	std::vector<DesktopEvent> pending;
	// Host selection: text offered by other clients is fetched on demand, text from the guest is served to whoever asks.
	wl_data_device_manager *data_manager=nullptr;
	wl_data_device *data_device=nullptr;
	wl_data_source *data_source=nullptr;
	std::set<int> selection_requests;
	std::map<wl_data_offer *,std::set<std::string>> offer_mimes;
	wl_data_offer *selection_offer=nullptr;
	wl_data_offer *drag_offer=nullptr;
	uint64_t selection_counter=0;
	std::map<uint64_t,std::unique_ptr<Surface>> surfaces;
	// A surface a graphics driver renders to for one window of the program: a subsurface of the host window of its root, stacked over it
	// while the window shows and under it while hidden, where the compositor still paces the driver's frames; without a role while the
	// root has no host window, so that the driver keeps a valid surface while nothing shows it.
	struct Hosted {
		wl_surface *proxy=nullptr;
		wl_subsurface *role=nullptr;
		uint64_t parent=0;
		int32_t x=0,y=0;
		bool placed=false,above=false;
		// When its role was made, among the driver's surfaces: a later one lies over an earlier.
		uint64_t order=0;
		// The window's client size, which the surface is shown at: a driver's buffers keep the size of the swap chain, which a program
		// resizes after its window or not at all, and Windows shows them stretched over the client area rather than past its edges.
		uint32_t width=0,height=0;
#ifdef RAVEN_WAYLAND_VIEWPORTER
		wp_viewport *viewport=nullptr;
#endif
		void drop_role() { if (role) wl_subsurface_destroy(role); role=nullptr; parent=0; placed=false; }
		~Hosted() {
			drop_role();
#ifdef RAVEN_WAYLAND_VIEWPORTER
			if (viewport) wp_viewport_destroy(viewport);
#endif
			if (proxy) wl_surface_destroy(proxy);
		}
	};
	std::map<uint64_t,std::unique_ptr<Hosted>> hosted;
	// The rectangle the next frame of a window differs from its last in, when its presenter said so.
	std::map<uint64_t,std::array<int32_t,4>> within;
	// The part of the next frame of a maximized window that lies in the work area.
	std::map<uint64_t,std::array<int32_t,4>> on_screen;
	uint64_t hosted_order=0;
	// Child windows drawn by GDI shown over the driver's surfaces of their root (see overlay).
	struct Overlay {
		wl_surface *proxy=nullptr;
		wl_subsurface *role=nullptr;
		uint64_t root=0,parent=0;
		int32_t x=0,y=0;
#ifdef RAVEN_WAYLAND_VIEWPORTER
		wp_viewport *viewport=nullptr;
#endif
		std::vector<std::unique_ptr<Buffer>> buffers;
		~Overlay() {
			buffers.clear();
#ifdef RAVEN_WAYLAND_VIEWPORTER
			if (viewport) wp_viewport_destroy(viewport);
#endif
			if (role) wl_subsurface_destroy(role);
			if (proxy) wl_surface_destroy(proxy);
		}
	};
	std::map<uint64_t,std::unique_ptr<Overlay>> overlays;
	std::set<uint64_t> maximized;
	// The sizes the user may give a window, as DesktopPresentation::limits says them. They outlive a surface that is made anew.
	std::map<uint64_t,std::array<int32_t,4>> limits;
	// Windows that cover the screen, which the compositor shows full screen on the output instead of placing them.
	std::set<uint64_t> full_screens;
	// Where the outputs that windows are to be full screen on lie, from the main one's corner.
	std::map<uint64_t,std::pair<int32_t,int32_t>> full_screen_places;
	// The size a program gave the screen.
	std::optional<std::pair<int32_t,int32_t>> mode;
	// The top-level window that owns each window, which the compositor keeps it above.
	std::map<uint64_t,uint64_t> owners;
	// The windows of other programs that top-level windows show inside, by handle (see embed): such a window's toplevel names the other
	// window in its application id, for the compositor of that program to show it there (the bridge of a VST 3 plugin, native/vst).
	std::map<uint64_t,uint64_t> embedders;
	// Windows whose pixels carry premultiplied alpha, which the compositor blends over what lies below.
	std::set<uint64_t> translucent;

	~State() {
		picture_cursor.reset();
#ifdef RAVEN_WAYLAND_TABLET
		tablets.reset();
#endif
		text_input.reset();
		release_constraint();
		if (relative) zwp_relative_pointer_v1_destroy(relative);
		if (relative_manager) zwp_relative_pointer_manager_v1_destroy(relative_manager);
		if (constraints) zwp_pointer_constraints_v1_destroy(constraints);
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		if (shape_device) wp_cursor_shape_device_v1_destroy(shape_device);
		if (shape_manager) wp_cursor_shape_manager_v1_destroy(shape_manager);
#endif
		overlays.clear();
		hosted.clear();
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (viewporter) wp_viewporter_destroy(viewporter);
#endif
		surfaces.clear();
		outputs.clear();
		if (output_manager) zxdg_output_manager_v1_destroy(output_manager);
		if (data_source) wl_data_source_destroy(data_source);
		if (selection_offer) wl_data_offer_destroy(selection_offer);
		if (drag_offer) wl_data_offer_destroy(drag_offer);
		if (data_device) wl_data_device_destroy(data_device);
		if (data_manager) wl_data_device_manager_destroy(data_manager);
		if (pointer) wl_pointer_destroy(pointer);
		if (keyboard) wl_keyboard_destroy(keyboard);
		if (seat) wl_seat_destroy(seat);
		if (shell) xdg_wm_base_destroy(shell);
		if (shm) wl_shm_destroy(shm);
		if (subcompositor) wl_subcompositor_destroy(subcompositor);
		if (compositor) wl_compositor_destroy(compositor);
		if (registry) wl_registry_destroy(registry);
		{ const std::lock_guard turn(watched->lock); watched->display=nullptr; }
		if (display) { wl_display_flush(display); wl_display_disconnect(display); }
	}

	int64_t wheel_remainder=0,horizontal_remainder=0;

	void release_constraint() {
		if (confined) { zwp_confined_pointer_v1_destroy(confined); confined=nullptr; }
		if (locked) { zwp_locked_pointer_v1_destroy(locked); locked=nullptr; }
	}

	void confine(uint64_t handle,std::optional<std::array<int32_t,4>> rectangle) {
		release_constraint();
		constrained_window=0;
		const auto found=surfaces.find(handle);
		if (rectangle && constraints && found!=surfaces.end() && !found->second->is_popup) {
			constrained_window=handle;
			constraint=*rectangle;
			if (!pointer) return;
			const auto &value=constraint;
			if (value[2]-value[0]<=2 && value[3]-value[1]<=2) {
				locked=zwp_pointer_constraints_v1_lock_pointer(constraints,found->second->proxy,pointer,nullptr,ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
			} else {
				wl_region *region=wl_compositor_create_region(compositor);
				const auto zoom=found->second->zoom;
				wl_region_add(region,zoomed(value[0],zoom),zoomed(value[1],zoom),std::max(zoomed(value[2]-value[0],zoom),1),std::max(zoomed(value[3]-value[1],zoom),1));
				confined=zwp_pointer_constraints_v1_confine_pointer(constraints,found->second->proxy,pointer,region,ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
				wl_region_destroy(region);
			}
		}
		if (display) wl_display_flush(display);
	}

	void watch_relative_motion() {
		if (relative || !relative_manager || !pointer) return;
		relative=zwp_relative_pointer_manager_v1_get_relative_pointer(relative_manager,pointer);
		static const zwp_relative_pointer_v1_listener listener{
			[](void *data,zwp_relative_pointer_v1 *,uint32_t,uint32_t,wl_fixed_t accelerated_x,wl_fixed_t accelerated_y,wl_fixed_t dx,wl_fixed_t dy) {
				// The unaccelerated movement in whole units; the fractions add up across reports.
				auto &state=*static_cast<State *>(data);
				const auto zoom=state.zoom_of(state.pointer_window);
				state.frame_x+=int64_t(accelerated_x/zoom); state.frame_y+=int64_t(accelerated_y/zoom); state.moved_relatively=true;
				state.relative_x+=dx; state.relative_y+=dy;
				const auto x=int32_t(state.relative_x/256),y=int32_t(state.relative_y/256);
				state.relative_x-=int64_t(x)*256; state.relative_y-=int64_t(y)*256;
				if ((!x && !y) || state.pending.size()>=10000) return;
				try { state.pending.push_back({state.pointer_window,0,0,0,DesktopEventKind::pointer_relative,x,y}); }
				catch (...) { state.input_failed=true; }
			}};
		zwp_relative_pointer_v1_add_listener(relative,&listener,this);
	}

	void watch_cursor_shape() {
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		if (shape_device || !shape_manager || !pointer) return;
		shape_device=wp_cursor_shape_manager_v1_get_pointer(shape_manager,pointer);
#endif
	}

	void show_cursor() {
#ifdef RAVEN_WAYLAND_TABLET
		show_pen_cursor();
#endif
		if (!pointer || !pointer_inside) return;
		if (cursor_picture) {
			if (!picture_cursor) picture_cursor=std::make_unique<WaylandCursor>(display,compositor,shm);
#ifdef RAVEN_WAYLAND_VIEWPORTER
			picture_cursor->shrink(viewporter,density_of(pointer_window));
#endif
			picture_cursor->show([this](uint32_t serial,wl_surface *surface,int32_t x,int32_t y) { wl_pointer_set_cursor(pointer,serial,surface,x,y); },
				enter_serial,cursor_picture);
			return;
		}
		if (picture_cursor) picture_cursor->release();
		if (!cursor) wl_pointer_set_cursor(pointer,enter_serial,nullptr,0,0);
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		else if (shape_device) wp_cursor_shape_device_v1_set_shape(shape_device,enter_serial,cursor_shape(cursor));
#endif
		if (display) wl_display_flush(display);
	}

#ifdef RAVEN_WAYLAND_TABLET
	void show_pen_cursor() {
		wp_cursor_shape_manager_v1 *shapes=nullptr;
		uint32_t shape=cursor;
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		shapes=shape_manager;
		if (cursor) shape=cursor_shape(cursor);
#endif
		tablets->show_cursor(shape,cursor_picture,shapes,[this] {
			auto shown=std::make_unique<WaylandCursor>(display,compositor,shm);
#ifdef RAVEN_WAYLAND_VIEWPORTER
			shown->shrink(viewporter,density);
#endif
			return shown;
		});
		if (display) wl_display_flush(display);
	}
#endif

	// The end of a pointer frame. When it moved the pointer only relatively, the cursor moves by that much within the window it is on;
	// a held (locked) pointer stays put, as a cursor clipped to a point does.
	void pointer_frame() {
		if (moved_relatively && !moved_to_place && pointer_window && !locked) {
			const auto x=int32_t(frame_x/256),y=int32_t(frame_y/256);
			frame_x-=int64_t(x)*256; frame_y-=int64_t(y)*256;
			const auto found=surfaces.find(pointer_window);
			const auto limit=[](int64_t value,uint32_t size) {
				return int32_t(size ? std::clamp<int64_t>(value,0,int64_t(size)-1) : value);
			};
			const auto width=found!=surfaces.end() ? found->second->width : 0,height=found!=surfaces.end() ? found->second->height : 0;
			const auto next_x=limit(int64_t(pointer_x)+x,width),next_y=limit(int64_t(pointer_y)+y,height);
			if (next_x!=pointer_x || next_y!=pointer_y) {
				pointer_x=next_x; pointer_y=next_y;
				pointer_event(DesktopEventKind::pointer_motion);
			}
		} else if (moved_to_place) frame_x=frame_y=0;
		moved_relatively=moved_to_place=false;
	}

	void pointer_event(DesktopEventKind kind,uint32_t button=0,uint32_t pressed=0) {
		if (!pointer_window && kind==DesktopEventKind::pointer_motion) return;
		if (pending.size()>=10000) { input_failed=true; return; }
		try { pending.push_back({pointer_window,button,pressed,0,kind,pointer_x,pointer_y}); }
		catch (...) { input_failed=true; }
	}

	void keyboard_event(DesktopEvent event) {
		if (pending.size()>=10000) { input_failed=true; return; }
		try { pending.push_back(std::move(event)); } catch (...) { input_failed=true; }
	}

	void keymap_event(uint32_t format,int descriptor,uint32_t size) {
		struct stat info{};
		if (format!=WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !size || size>1024*1024 || fstat(descriptor,&info)<0 || info.st_size<size) {
			close(descriptor); input_failed=true; return;
		}
		const auto *mapping=static_cast<const char *>(mmap(nullptr,size,PROT_READ,MAP_PRIVATE,descriptor,0)); close(descriptor);
		if (std::getenv("RAVEN_TRACE_KEYS")) fprintf(stderr,"keymap of %u bytes\n",size);
		if (mapping==MAP_FAILED) { input_failed=true; return; }
		try {
			size_t bytes=0; for (const auto &event : pending) bytes+=event.keymap.size();
			// The protocol does not require the terminating null: some compositors (niri) end the text at its last character.
			const uint32_t length=mapping[size-1] ? size : size-1;
			if (bytes+length>4*1024*1024) input_failed=true;
			else { DesktopEvent event{0,0}; event.kind=DesktopEventKind::keymap; event.keymap.assign(mapping,length); keyboard_event(std::move(event)); }
		} catch (...) { input_failed=true; }
		munmap(const_cast<char *>(mapping),size);
	}

	static int32_t coordinate(wl_fixed_t value) {
		return value>=0 ? value/256 : int32_t(-((-int64_t(value)+255)/256));
	}

	double zoom_of(uint64_t handle) const {
		const auto found=surfaces.find(handle);
		return found==surfaces.end() ? 1 : found->second->zoom;
	}

	static int32_t zoomed(int32_t value,double zoom) { return zoom==1 ? value : int32_t(std::lround(value*zoom)); }

	// Where the pointer is, in the pixels of the window it is on.
	void pointer_at(wl_fixed_t x,wl_fixed_t y) {
		const auto zoom=zoom_of(pointer_window);
		pointer_x=coordinate(zoom==1 ? x : wl_fixed_t(x/zoom)); pointer_y=coordinate(zoom==1 ? y : wl_fixed_t(y/zoom));
	}

	// Shows a full-screen window as large as the output lets the screen the program chose be, in its own shape: the compositor centres what
	// does not cover the output. Of a window larger than that screen the part on it shows.
	void fill_screen(Surface &window,uint32_t &width,uint32_t &height) {
		double wanted=1;
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (const auto size=mode && window.full_screen && viewporter ? screen_size() : std::nullopt) {
			wanted=std::min(double(size->first)/mode->first,double(size->second)/mode->second);
			width=std::min(width,uint32_t(mode->first)); height=std::min(height,uint32_t(mode->second));
		}
#endif
		zoom_window(window,width,height,wanted/window.density);
	}

	void zoom_window(Surface &window,uint32_t width,uint32_t height,double wanted) {
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (wanted==1) {
			if (window.viewport) wp_viewport_destroy(std::exchange(window.viewport,nullptr));
		} else {
			if (!window.viewport) window.viewport=wp_viewporter_get_viewport(viewporter,window.proxy);
			wp_viewport_set_source(window.viewport,0,0,wl_fixed_from_int(int32_t(width)),wl_fixed_from_int(int32_t(height)));
			wp_viewport_set_destination(window.viewport,std::max(zoomed(int32_t(width),wanted),1),std::max(zoomed(int32_t(height),wanted),1));
		}
		window.zoom=wanted;
#endif
	}

	static void capabilities(void *data,wl_seat *seat,uint32_t flags) {
		auto &state=*static_cast<State *>(data);
		if ((flags & WL_SEAT_CAPABILITY_POINTER) && !state.pointer) {
			state.pointer=wl_seat_get_pointer(seat);
			static const auto listener=[] {
				wl_pointer_listener value{};
				value.enter=[](void *data,wl_pointer *,uint32_t serial,wl_surface *surface,wl_fixed_t x,wl_fixed_t y) {
					auto &state=*static_cast<State *>(data); state.pointer_window=0; state.last_serial=serial;
					for (const auto &[handle,window] : state.surfaces) if (window->proxy==surface) state.pointer_window=handle;
					state.enter_serial=serial; state.pointer_inside=true; state.moved_to_place=true; state.show_cursor();
					state.pointer_at(x,y); state.pointer_event(DesktopEventKind::pointer_motion);
				};
				value.leave=[](void *data,wl_pointer *,uint32_t,wl_surface *) {
					auto &state=*static_cast<State *>(data); state.pointer_window=0; state.pointer_inside=false;
					if (state.picture_cursor) state.picture_cursor->release();
					state.pointer_event(DesktopEventKind::pointer_leave);
				};
				value.motion=[](void *data,wl_pointer *,uint32_t,wl_fixed_t x,wl_fixed_t y) {
					auto &state=*static_cast<State *>(data); state.pointer_at(x,y);
					state.moved_to_place=true; state.pointer_event(DesktopEventKind::pointer_motion);
				};
				value.button=[](void *data,wl_pointer *,uint32_t serial,uint32_t,uint32_t button,uint32_t pressed) {
					auto &state=*static_cast<State *>(data);
					state.last_serial=serial;
					if (pressed) state.press_serial=serial;
					state.buttons_down=pressed ? state.buttons_down+1 : state.buttons_down ? state.buttons_down-1 : 0;
					if (pressed && state.pending_move) {
						const auto found=state.surfaces.find(state.pending_move);
						const bool here=state.pending_move==state.pointer_window;
						state.pending_move=0;
						if (here && found!=state.surfaces.end() && found->second->role) {
							xdg_toplevel_move(found->second->role,state.seat,serial);
							state.buttons_down=0;
							return;
						}
					}
					state.pointer_event(DesktopEventKind::pointer_button,button,pressed);
				};
				value.axis=[](void *data,wl_pointer *,uint32_t,uint32_t axis,wl_fixed_t amount) {
					auto &state=*static_cast<State *>(data);
					// A notch reports about ten units. Scrolling down is positive and becomes a negative wheel delta; scrolling right keeps its sign.
					const bool horizontal=axis==WL_POINTER_AXIS_HORIZONTAL_SCROLL;
					if ((!horizontal && axis!=WL_POINTER_AXIS_VERTICAL_SCROLL) || !state.pointer_window) return;
					auto &remainder=horizontal ? state.horizontal_remainder : state.wheel_remainder;
					remainder+=(horizontal ? 1 : -1)*int64_t(amount)*120/(10*256);
					const auto delta=int32_t(remainder/120)*120;
					remainder-=delta;
					if (delta) state.pointer_event(DesktopEventKind::pointer_wheel,uint32_t(delta),horizontal ? 1 : 0);
				};
				// Version 5 groups the pointer's events in frames; the source and end of scrolling and its steps add nothing here.
				value.frame=[](void *data,wl_pointer *) { static_cast<State *>(data)->pointer_frame(); };
				value.axis_source=[](void *,wl_pointer *,uint32_t) {};
				value.axis_stop=[](void *,wl_pointer *,uint32_t,uint32_t) {};
				value.axis_discrete=[](void *,wl_pointer *,uint32_t,int32_t) {};
				return value;
			}();
			wl_pointer_add_listener(state.pointer,&listener,&state);
			state.watch_relative_motion();
			state.watch_cursor_shape();
			if (state.constrained_window) state.confine(state.constrained_window,state.constraint);
		} else if (!(flags & WL_SEAT_CAPABILITY_POINTER) && state.pointer) {
			state.release_constraint();
			if (state.relative) { zwp_relative_pointer_v1_destroy(state.relative); state.relative=nullptr; }
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
			if (state.shape_device) { wp_cursor_shape_device_v1_destroy(state.shape_device); state.shape_device=nullptr; }
#endif
			if (state.picture_cursor) state.picture_cursor->release();
			wl_pointer_destroy(state.pointer); state.pointer=nullptr; state.pointer_window=0; state.pointer_inside=false;
		}
		if ((flags & WL_SEAT_CAPABILITY_KEYBOARD) && !state.keyboard) {
			state.keyboard=wl_seat_get_keyboard(seat);
			static const auto listener=[] {
				wl_keyboard_listener value{};
				value.keymap=[](void *data,wl_keyboard *,uint32_t format,int32_t descriptor,uint32_t size) {
					static_cast<State *>(data)->keymap_event(format,descriptor,size);
				};
				value.enter=[](void *data,wl_keyboard *,uint32_t,wl_surface *surface,wl_array *keys) {
					auto &state=*static_cast<State *>(data);
					if (keys->size%sizeof(uint32_t) || keys->size>256*sizeof(uint32_t) || (keys->size && !keys->data)) {
						state.input_error="invalid native keyboard focus key array"; state.input_failed=true; return;
					}
					state.keyboard_window=0;
					for (const auto &[handle,window] : state.surfaces) if (window->proxy==surface) state.keyboard_window=handle;
					if (std::getenv("RAVEN_TRACE_KEYS")) fprintf(stderr,"keyboard enter %p -> %llx\n",(void *)surface,(unsigned long long)state.keyboard_window);
					// Focus sent to a surface just destroyed, as a popup menu made again or closed, was on its way before the compositor heard: nothing has focus.
					if (!state.keyboard_window) { state.keyboard_event({0,0,0,0,DesktopEventKind::keyboard_focus}); return; }
					// Wayland does not say when a minimized window comes back; the window getting the keyboard is the sign, and the program is
					// told to restore it (WM_SYSCOMMAND SC_RESTORE), as it is on X11.
					if (auto &shown=*state.surfaces.at(state.keyboard_window); shown.iconic) {
						shown.iconic=false;
						state.keyboard_event({state.keyboard_window,0x112,0xf120,0});
					}
					DesktopEvent event{state.keyboard_window,0,0,0,DesktopEventKind::keyboard_focus};
					try {
						event.held_keys.resize(keys->size/sizeof(uint32_t));
						if (keys->size) std::memcpy(event.held_keys.data(),keys->data,keys->size);
					} catch (...) { state.input_error="cannot retain native keyboard focus keys"; state.input_failed=true; return; }
					state.keyboard_event(std::move(event));
				};
				value.leave=[](void *data,wl_keyboard *,uint32_t,wl_surface *surface) {
					auto &state=*static_cast<State *>(data); state.keyboard_window=0;
					if (std::getenv("RAVEN_TRACE_KEYS")) fprintf(stderr,"keyboard leave %p\n",(void *)surface);
					state.keyboard_event({0,0,0,0,DesktopEventKind::keyboard_focus});
				};
				value.key=[](void *data,wl_keyboard *,uint32_t serial,uint32_t,uint32_t key,uint32_t pressed) {
					auto &state=*static_cast<State *>(data);
					state.last_serial=serial;
					if (pressed) { state.press_serial=serial; state.pending_move=0; }
					if (std::getenv("RAVEN_TRACE_KEYS")) {
						timespec now{}; clock_gettime(CLOCK_REALTIME,&now);
						fprintf(stderr,"key %u %s at %lld ns\n",key,pressed ? "down" : "up",(long long)now.tv_sec*1000000000LL+now.tv_nsec);
					}
					state.keyboard_event({state.keyboard_window,key,pressed,0,DesktopEventKind::key});
				};
				value.modifiers=[](void *data,wl_keyboard *,uint32_t,uint32_t depressed,uint32_t latched,uint32_t locked,uint32_t group) {
					if (std::getenv("RAVEN_TRACE_KEYS")) fprintf(stderr,"modifiers %x %x %x group %u\n",depressed,latched,locked,group);
					static_cast<State *>(data)->keyboard_event({0,depressed,latched,uint64_t(locked)|(uint64_t(group)<<32),DesktopEventKind::modifiers});
				};
				// Key repeat is the program's own business, as on Windows.
				value.repeat_info=[](void *,wl_keyboard *,int32_t,int32_t) {};
				return value;
			}();
			wl_keyboard_add_listener(state.keyboard,&listener,&state);
		} else if (!(flags & WL_SEAT_CAPABILITY_KEYBOARD) && state.keyboard) {
			wl_keyboard_destroy(state.keyboard); state.keyboard=nullptr;
			state.keyboard_window=0;
			state.keyboard_event({0,0,0,0,DesktopEventKind::keyboard_focus});
			state.keyboard_event({0,0,0,0,DesktopEventKind::modifiers});
		}
	}

	void release_drag_offer() {
		if (!drag_offer) return;
		offer_mimes.erase(drag_offer);
		wl_data_offer_destroy(drag_offer);
		drag_offer=nullptr;
	}

	void make_data_device() {
		if (data_device || !data_manager || !seat) return;
		data_device=wl_data_device_manager_get_data_device(data_manager,seat);
		static const wl_data_device_listener listener{
			[](void *data,wl_data_device *,wl_data_offer *offer) {
				auto &state=*static_cast<State *>(data);
				state.offer_mimes[offer].clear();
				static const wl_data_offer_listener offers{[](void *data,wl_data_offer *offer,const char *mime) {
					static_cast<State *>(data)->offer_mimes[offer].insert(mime);
				},[](void *,wl_data_offer *,uint32_t) {},[](void *,wl_data_offer *,uint32_t) {}};
				wl_data_offer_add_listener(offer,&offers,&state);
			},
			// libwayland aborts on an event without a handler. Windows are no drop targets yet, so a dragged offer is only released.
			[](void *data,wl_data_device *,uint32_t,wl_surface *,wl_fixed_t,wl_fixed_t,wl_data_offer *offer) {
				auto &state=*static_cast<State *>(data);
				state.release_drag_offer();
				state.drag_offer=offer;
			},
			[](void *data,wl_data_device *) { static_cast<State *>(data)->release_drag_offer(); },
			[](void *,wl_data_device *,uint32_t,wl_fixed_t,wl_fixed_t) {},
			[](void *data,wl_data_device *) { static_cast<State *>(data)->release_drag_offer(); },
			[](void *data,wl_data_device *,wl_data_offer *offer) {
				auto &state=*static_cast<State *>(data);
				if (state.selection_offer && state.selection_offer!=offer) { state.offer_mimes.erase(state.selection_offer); wl_data_offer_destroy(state.selection_offer); }
				state.selection_offer=offer; ++state.selection_counter;
				state.keyboard_event({0,0,0,0,DesktopEventKind::selection_changed});
			}};
		wl_data_device_add_listener(data_device,&listener,this);
	}

	void publish_selection(const std::vector<std::string> &forms) {
		if (!data_device || !data_manager) return;
		if (data_source) { wl_data_source_destroy(data_source); data_source=nullptr; }
		data_source=wl_data_device_manager_create_data_source(data_manager);
		static const wl_data_source_listener listener{
			[](void *,wl_data_source *,const char *) {},
			// The program that owns what is asked for may still have to render it, which it does when it next looks at its messages.
			[](void *data,wl_data_source *,const char *form,int32_t descriptor) {
				auto &state=*static_cast<State *>(data);
				fcntl(descriptor,F_SETFD,FD_CLOEXEC);
				DesktopEvent event{0,0,uint64_t(descriptor),0,DesktopEventKind::selection_request};
				event.keymap=form;
				state.selection_requests.insert(descriptor);
				state.keyboard_event(std::move(event));
			},
			[](void *data,wl_data_source *source) {
				auto &state=*static_cast<State *>(data);
				if (state.data_source==source) state.data_source=nullptr;
				wl_data_source_destroy(source);
			},[](void *,wl_data_source *) {},[](void *,wl_data_source *) {},[](void *,wl_data_source *,uint32_t) {}};
		wl_data_source_add_listener(data_source,&listener,this);
		for (const auto &form : forms) wl_data_source_offer(data_source,form.c_str());
		wl_data_device_set_selection(data_device,data_source,last_serial);
		wl_display_flush(display);
	}

	// The client reads from a pipe, which holds less than a picture: a thread of its own writes what it takes, at its pace.
	void answer_selection(uint64_t request,std::string_view text) {
		const int descriptor=int(request);
		if (!selection_requests.erase(descriptor)) return;
		std::thread([descriptor,data=std::string(text)] {
			sigset_t broken;
			sigemptyset(&broken);
			sigaddset(&broken,SIGPIPE);
			pthread_sigmask(SIG_BLOCK,&broken,nullptr);
			for (size_t done=0;done<data.size();) {
				pollfd entry{descriptor,POLLOUT,0};
				if (::poll(&entry,1,10000)<=0) break;
				const auto wrote=write(descriptor,data.data()+done,data.size()-done);
				if (wrote<0 && errno==EINTR) continue;
				if (wrote<=0) break;
				done+=size_t(wrote);
			}
			close(descriptor);
		}).detach();
	}

	std::optional<SelectionOffer> offered_selection() const {
		if (!data_device || !selection_offer || data_source) return std::nullopt;
		const auto known=offer_mimes.find(selection_offer);
		if (known==offer_mimes.end()) return std::nullopt;
		return SelectionOffer{selection_counter,{known->second.begin(),known->second.end()}};
	}

	// Every form is asked for at once and read as it comes, so the slowest one, not their sum, is what the program waits for.
	std::map<std::string,std::string> fetch_selection(const std::vector<std::string> &forms) {
		std::map<std::string,std::string> taken;
		if (!data_device || !selection_offer) return taken;
		std::vector<pollfd> pipes;
		std::vector<std::string> names;
		for (const auto &form : forms) {
			int ends[2];
			if (pipe2(ends,O_CLOEXEC)<0) break;
			wl_data_offer_receive(selection_offer,form.c_str(),ends[1]);
			close(ends[1]);
			pipes.push_back({ends[0],POLLIN,0});
			names.push_back(form);
		}
		wl_display_flush(display);
		const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(2);
		std::vector<char> buffer(65536);
		for (size_t open=pipes.size();open;) {
			const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(limit-std::chrono::steady_clock::now()).count();
			if (left<=0 || ::poll(pipes.data(),pipes.size(),int(left))<=0) break;
			for (size_t index=0;index<pipes.size();++index) {
				if (pipes[index].fd<0 || !pipes[index].revents) continue;
				const auto count=read(pipes[index].fd,buffer.data(),buffer.size());
				auto &text=taken[names[index]];
				if (count>0 && text.size()<=(64U<<20)) { text.append(buffer.data(),size_t(count)); continue; }
				if (count>0) text.clear();
				close(std::exchange(pipes[index].fd,-1));
				--open;
			}
		}
		// A form cut short by the limit is not passed on.
		for (size_t index=0;index<pipes.size();++index)
			if (pipes[index].fd>=0) { close(pipes[index].fd); taken.erase(names[index]); }
		return taken;
	}

	void watch_output(Output &output) {
		if (!output_manager || output.logical) return;
		output.logical=zxdg_output_manager_v1_get_xdg_output(output_manager,output.proxy);
		static const zxdg_output_v1_listener listener{
			[](void *data,zxdg_output_v1 *,int32_t x,int32_t y) { auto &o=*static_cast<Output *>(data); o.pending.x=x; o.pending.y=y; },
			[](void *data,zxdg_output_v1 *,int32_t width,int32_t height) { auto &o=*static_cast<Output *>(data); o.pending.width=width; o.pending.height=height; },
			[](void *data,zxdg_output_v1 *) { static_cast<Output *>(data)->commit(); },
			[](void *,zxdg_output_v1 *,const char *) {}, [](void *,zxdg_output_v1 *,const char *) {}};
		zxdg_output_v1_add_listener(output.logical,&listener,&output);
	}

	// The output at the origin, as on Windows. Where none is there, the largest: Wayland does not tell which one is the main one.
	const Output *main_output() const {
		const Output *selected=nullptr;
		const auto area=[](const Output &output) { return int64_t(output.current.width)*output.current.height; };
		for (const auto &[name,output] : outputs) {
			(void)name;
			if (output->current.width<=0 || output->current.height<=0) continue;
			if (!output->current.x && !output->current.y) { selected=output.get(); break; }
			if (!selected || area(*output)>area(*selected)) selected=output.get();
		}
		return selected;
	}

	// The density the program draws for on an output.
	double density_on(const Output &output) const { return by_output ? output.density() : density; }

	double density_of(uint64_t handle) const {
		const auto found=densities.find(handle);
		return found==densities.end() ? density : found->second;
	}

	// A size in the compositor's units in pixels of that density. That of an output is known exactly.
	std::pair<int32_t,int32_t> in_pixels(int32_t width,int32_t height,double dense) const {
		if (dense==1) return {width,height};
		std::pair pixels{zoomed(width,dense),zoomed(height,dense)};
		for (const auto &[name,output] : outputs) {
			(void)name;
			if (output->current.width<=0 || output->density()!=dense) continue;
			const auto [across,down]=output->pixels();
			if (width==output->current.width) pixels.first=across;
			if (height==output->current.height) pixels.second=down;
		}
		return pixels;
	}

	static uint32_t dots(double density) { return uint32_t(std::lround(96*density)); }

	// Draws for the compositor's units, for the pixels of the main output or for those of each one; gives the dots per inch.
	uint32_t draw_for(uint32_t awareness) {
		density=1;
		by_output=false;
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (awareness) {
			connect();
			if (const auto *main=viewporter ? main_output() : nullptr) density=main->density();
			by_output=awareness>1 && viewporter;
		}
#endif
		return dots(density);
	}

	void drawn_at(uint64_t handle,uint32_t dpi) {
		auto &dense=densities[handle];
		if (dense>0 && dots(dense)==dpi) return;
		dense=dots(density)==dpi ? density : dpi/96.0;
		for (const auto &[name,output] : outputs) {
			(void)name;
			if (dots(output->density())==dpi) dense=output->density();
		}
	}

	std::optional<std::pair<int32_t,int32_t>> screen_size() const {
		const auto *selected=main_output();
		if (!selected) return std::nullopt;
		return in_pixels(selected->current.width,selected->current.height,density_on(*selected));
	}

	// The monitors of the program, the main one first, where they lie in its pixels. Outputs that show the same part of the desktop are one.
	struct Monitor { const Output *output; DesktopRect area; };
	std::vector<Monitor> monitors() const {
		std::vector<Monitor> found;
		const auto *main=main_output();
		if (!main) return found;
		std::vector<ScaledOutput> places;
		const auto add=[&](const Output &output) {
			const auto &place=output.current;
			const DesktopRect units{place.x,place.y,place.x+place.width,place.y+place.height};
			if (place.width<=0 || place.height<=0 || std::any_of(places.begin(),places.end(),[&](const auto &known) { return known.units==units; })) return;
			const auto [width,height]=in_pixels(place.width,place.height,density_on(output));
			places.push_back({units,width,height,density_on(output)});
			found.push_back({&output,{}});
		};
		add(*main);
		for (const auto &[name,output] : outputs) {
			(void)name;
			if (output->current.x!=main->current.x || output->current.y!=main->current.y) add(*output);
		}
		const auto areas=lay_out(places);
		for (size_t index=0;index<found.size();++index) found[index].area=areas[index];
		return found;
	}

	std::vector<std::array<int32_t,4>> other_screens() const {
		std::vector<std::array<int32_t,4>> screens;
		if (outputs.size()<2) return screens;
		const auto known=monitors();
		for (size_t index=1;index<known.size();++index)
			screens.push_back({known[index].area.left,known[index].area.top,known[index].area.right,known[index].area.bottom});
		return screens;
	}

	std::vector<uint32_t> resolutions() const {
		const auto *main=main_output();
		if (main && outputs.size()==1) return {dots(density_on(*main))};
		std::vector<uint32_t> known;
		for (const auto &monitor : monitors()) known.push_back(dots(density_on(*monitor.output)));
		return known;
	}

	// The output whose corner a program knows.
	wl_output *output_at(int32_t x,int32_t y) const {
		for (const auto &monitor : monitors())
			if (monitor.area.left==x && monitor.area.top==y) return monitor.output->proxy;
		return nullptr;
	}

	// The output of a window that lies on it alone, when the program was last told of another one. Not where there is just one.
	const Output *new_output(const Surface &surface) const {
		if (outputs.size()<2 || surface.is_popup || surface.outputs.size()!=1 || surface.outputs[0]==surface.told) return nullptr;
		for (const auto &[name,output] : outputs) {
			(void)name;
			if (output->proxy==surface.outputs[0] && output->current.width>0) return output.get();
		}
		return nullptr;
	}

	static void global(void *data,wl_registry *registry,uint32_t name,const char *interface,uint32_t version) {
		auto &state=*static_cast<State *>(data);
		if (!std::strcmp(interface,"wl_compositor")) state.compositor=static_cast<wl_compositor *>(wl_registry_bind(registry,name,&wl_compositor_interface,std::min(version,4U)));
		else if (!std::strcmp(interface,"wl_subcompositor")) state.subcompositor=static_cast<wl_subcompositor *>(wl_registry_bind(registry,name,&wl_subcompositor_interface,1));
		else if (!std::strcmp(interface,"wl_shm")) state.shm=static_cast<wl_shm *>(wl_registry_bind(registry,name,&wl_shm_interface,1));
		else if (!std::strcmp(interface,"wl_output")) {
			auto output=std::make_unique<Output>();
			output->proxy=static_cast<wl_output *>(wl_registry_bind(registry,name,&wl_output_interface,std::min(version,4U)));
			static const wl_output_listener listener{
				[](void *data,wl_output *proxy,int32_t x,int32_t y,int32_t,int32_t,int32_t,const char *,const char *,int32_t transform) {
					auto &o=*static_cast<Output *>(data); o.mode.x=x; o.mode.y=y; o.transform=transform;
					if (wl_output_get_version(proxy)<2) o.commit();
				},
				[](void *data,wl_output *proxy,uint32_t flags,int32_t width,int32_t height,int32_t) {
					auto &o=*static_cast<Output *>(data);
					if (flags & WL_OUTPUT_MODE_CURRENT) { o.mode.width=width; o.mode.height=height; }
					if (wl_output_get_version(proxy)<2) o.commit();
				},
				[](void *data,wl_output *) { static_cast<Output *>(data)->commit(); },
				[](void *data,wl_output *,int32_t scale) { static_cast<Output *>(data)->scale=std::max(scale,1); },
				[](void *,wl_output *,const char *) {}, [](void *,wl_output *,const char *) {}};
			wl_output_add_listener(output->proxy,&listener,output.get());
			state.watch_output(*output);
			state.outputs.emplace(name,std::move(output));
		}
		else if (!std::strcmp(interface,"zxdg_output_manager_v1")) {
			// Version two supplies its own done event, so logical changes are committed together on every wl_output version.
			state.output_manager=static_cast<zxdg_output_manager_v1 *>(wl_registry_bind(registry,name,&zxdg_output_manager_v1_interface,std::min(version,2U)));
			for (auto &[id,output] : state.outputs) { (void)id; state.watch_output(*output); }
		}
		else if (!std::strcmp(interface,"wl_seat")) {
			if (state.seat) { state.input_failed=true; return; }
			// Version 5 for the pointer's frames.
			state.seat=static_cast<wl_seat *>(wl_registry_bind(registry,name,&wl_seat_interface,std::min(version,5U)));
			static const wl_seat_listener listener{capabilities,[](void *,wl_seat *,const char *) {}};
			wl_seat_add_listener(state.seat,&listener,&state);
			state.make_data_device();
			state.text_input->use_seat(state.seat);
#ifdef RAVEN_WAYLAND_TABLET
			state.tablets->use_seat(state.seat);
#endif
		}
		else if (!std::strcmp(interface,"wl_data_device_manager")) {
			state.data_manager=static_cast<wl_data_device_manager *>(wl_registry_bind(registry,name,&wl_data_device_manager_interface,std::min(version,3U)));
			state.make_data_device();
		}
		else if (!std::strcmp(interface,"zwp_relative_pointer_manager_v1")) {
			state.relative_manager=static_cast<zwp_relative_pointer_manager_v1 *>(wl_registry_bind(registry,name,&zwp_relative_pointer_manager_v1_interface,1));
			state.watch_relative_motion();
		}
#ifdef RAVEN_WAYLAND_VIEWPORTER
		else if (!std::strcmp(interface,"wp_viewporter"))
			state.viewporter=static_cast<wp_viewporter *>(wl_registry_bind(registry,name,&wp_viewporter_interface,1));
#endif
#ifdef RAVEN_WAYLAND_CURSOR_SHAPE
		else if (!std::strcmp(interface,"wp_cursor_shape_manager_v1")) {
			state.shape_manager=static_cast<wp_cursor_shape_manager_v1 *>(wl_registry_bind(registry,name,&wp_cursor_shape_manager_v1_interface,1));
			state.watch_cursor_shape();
		}
#endif
		else if (!std::strcmp(interface,"zwp_text_input_manager_v3")) state.text_input->bind(registry,name);
#ifdef RAVEN_WAYLAND_TABLET
		else if (!std::strcmp(interface,"zwp_tablet_manager_v2")) state.tablets->bind(registry,name);
#endif
		else if (!std::strcmp(interface,"zwp_pointer_constraints_v1"))
			state.constraints=static_cast<zwp_pointer_constraints_v1 *>(wl_registry_bind(registry,name,&zwp_pointer_constraints_v1_interface,1));
		else if (!std::strcmp(interface,"xdg_wm_base")) {
			state.shell=static_cast<xdg_wm_base *>(wl_registry_bind(registry,name,&xdg_wm_base_interface,1));
			static const xdg_wm_base_listener listener{[](void *,xdg_wm_base *base,uint32_t serial) { xdg_wm_base_pong(base,serial); }};
			xdg_wm_base_add_listener(state.shell,&listener,nullptr);
		}
	}

	void events(std::chrono::milliseconds budget) {
		if (wl_display_dispatch_pending(display)<0) throw std::runtime_error("Wayland event dispatch failed");
		while (wl_display_prepare_read(display)!=0)
			if (wl_display_dispatch_pending(display)<0) throw std::runtime_error("Wayland pending events failed");
		const auto flushed=wl_display_flush(display);
		pollfd socket{wl_display_get_fd(display),short(POLLIN | (flushed<0 ? POLLOUT : 0)),0};
		const auto ready=poll(&socket,1,int(budget.count()));
		const auto polling_error=ready<0 ? errno : 0;
		if (ready<=0 || !(socket.revents & POLLIN)) wl_display_cancel_read(display);
		else if (wl_display_read_events(display)<0) throw std::runtime_error("Wayland socket read failed");
		if ((ready<0 && polling_error!=EINTR) || (socket.revents & (POLLERR|POLLHUP|POLLNVAL)) || wl_display_dispatch_pending(display)<0)
			throw std::runtime_error("Wayland connection failed");
		if (input_failed) throw std::runtime_error(input_error);
	}

	// See DesktopPresentation::quiet. A graphics driver presenting to the program's windows reads the same connection, so events can sit
	// in the queue with the socket empty. Only polling changes what is kept here, under the whole desktop lock.
	bool quiet() {
		if (!display) return true;
		if (!pending.empty() || input_failed) return false;
		for (const auto &[handle,surface] : surfaces) {
			if (surface->is_popup) { if (surface->closed && !surface->close_posted) return false; continue; }
			const bool settled=surface->shown_maximized==surface->maximized;
			if (new_output(*surface) || (!settled && !surface->state_asked && !surface->state_reported) ||
				(surface->resized && (settled || !surface->state_reported)) || (surface->closed && !surface->close_posted)) return false;
		}
		if (wl_display_prepare_read(display)!=0) return false;
		const bool flushed=wl_display_flush(display)>=0;
		pollfd socket{wl_display_get_fd(display),POLLIN,0};
		const bool readable=::poll(&socket,1,0)!=0;
		wl_display_cancel_read(display);
		return flushed && !readable;
	}

	void sync() {
		bool complete=false;
		wl_callback *callback=wl_display_sync(display);
		static const wl_callback_listener listener{[](void *data,wl_callback *callback,uint32_t) {
			*static_cast<bool *>(data)=true; wl_callback_destroy(callback);
		}};
		wl_callback_add_listener(callback,&listener,&complete);
		const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(2);
		try {
			while (!complete && std::chrono::steady_clock::now()<end) events(std::chrono::milliseconds(20));
		} catch (...) { if (!complete) wl_callback_destroy(callback); throw; }
		if (!complete) { wl_callback_destroy(callback); throw std::runtime_error("Wayland synchronization timed out"); }
	}

	void connect() {
		if (display) {
			if (!compositor || !shm || !shell) throw std::runtime_error("Wayland presentation connection is incomplete");
			return;
		}
		display=wl_display_connect(nullptr);
		if (!display) throw std::runtime_error("cannot connect native Wayland presentation");
		{ const std::lock_guard turn(watched->lock); watched->display=display; }
		registry=wl_display_get_registry(display);
		static const wl_registry_listener listener{global,[](void *data,wl_registry *,uint32_t name) {
			auto &state=*static_cast<State *>(data);
			const auto gone=state.outputs.find(name);
			if (gone==state.outputs.end()) return;
			for (auto &[handle,surface] : state.surfaces) {
				(void)handle;
				std::erase(surface->outputs,gone->second->proxy);
				if (surface->told==gone->second->proxy) surface->told=nullptr;
			}
			state.outputs.erase(gone);
		}};
		wl_registry_add_listener(registry,&listener,this);
		sync();
		// Registry callbacks bind the outputs; their mode and logical-size events follow those requests.
		sync();
		if (!compositor || !shm || !shell) throw std::runtime_error("Wayland compositor lacks required presentation protocols");
	}

	// The rectangle of a frame that differs from the one shown, empty when they match.
	// A row's 64-bit hash in four independent lanes, so that a frame is read at the speed of memory.
	static uint64_t row_hash(const uint8_t *row,size_t length) {
		constexpr uint64_t factor=0x9e3779b97f4a7c15ULL;
		uint64_t lanes[4]={1,2,3,4};
		size_t at=0;
		for (;at+32<=length;at+=32)
			for (int lane=0;lane<4;++lane) {
				uint64_t word=0;
				std::memcpy(&word,row+at+size_t(lane)*8,8);
				lanes[lane]=(lanes[lane]^word)*factor;
			}
		for (;at<length;++at) lanes[0]=(lanes[0]^row[at])*factor;
		return lanes[0]^(lanes[1]<<1)^(lanes[2]<<2)^(lanes[3]<<3)^length;
	}

	// The rectangle of a frame that differs from the one shown, empty when they match. The rows whose hash changed since the shown
	// frame are the only ones compared, so the shown frame is read only where something changed; the hashes then describe the new frame.
	static std::array<int32_t,4> changed_area(Surface &window,const Buffer &shown,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,
		const std::array<int32_t,4> *within) {
		const size_t stride=size_t(width)*4;
		const auto *old=static_cast<const uint8_t *>(shown.pixels);
		const bool known=window.row_hashes.size()==height;
		window.row_hashes.resize(height);
		uint32_t top=height,bottom=0,left=width,right=0;
		// Rows the caller knows unchanged keep the hashes they have.
		const uint32_t first=known && within ? uint32_t(std::clamp<int32_t>((*within)[1],0,int32_t(height))) : 0;
		const uint32_t last=known && within ? uint32_t(std::clamp<int32_t>((*within)[3],0,int32_t(height))) : height;
		for (uint32_t y=first;y<last;++y) {
			const auto *row=pixels.data()+y*stride;
			const auto hash=row_hash(row,stride);
			const bool same=known && window.row_hashes[y]==hash;
			window.row_hashes[y]=hash;
			if (same) continue;
			const auto *previous=old+y*stride;
			if (!std::memcmp(previous,row,stride)) continue;
			top=std::min(top,y); bottom=y+1;
			uint32_t x=0;
			while (x<left && !std::memcmp(previous+x*4,row+x*4,4)) ++x;
			left=std::min(left,x);
			x=width;
			while (x>right && !std::memcmp(previous+(x-1)*4,row+(x-1)*4,4)) --x;
			right=std::max(right,x);
		}
		if (top>=bottom) return {0,0,0,0};
		return {int32_t(left),int32_t(top),int32_t(right-left),int32_t(bottom-top)};
	}

	void attach_frame(Surface &window,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,const std::array<int32_t,4> *within=nullptr) {
		events(std::chrono::milliseconds(0));
		// Released buffers are reused, cut again from their pool for another size; the compositor only repaints what changed since the
		// shown frame.
		std::array<int32_t,4> damage{0,0,int32_t(width),int32_t(height)};
		const bool same_size=window.shown && window.shown->width==width && window.shown->height==height && window.shown->alpha==window.alpha;
		// Hashes describe the shown frame only after a comparison made them; a frame presented whole leaves none.
		if (!same_size) window.row_hashes.clear();
		if (same_size) {
			damage=changed_area(window,*window.shown,width,height,pixels,within);
			if (!damage[2]) {
				wl_surface_commit(window.proxy);
				return;
			}
		}
		static const wl_buffer_listener buffer_listener{[](void *data,wl_buffer *) { static_cast<Buffer *>(data)->released=true; }};
		const auto format=window.alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
		const auto other=[&](const Buffer &buffer) {
			return buffer.released && &buffer!=window.shown && (buffer.width!=width || buffer.height!=height || buffer.alpha!=window.alpha);
		};
		constexpr size_t memory_limit=256*1024*1024;
		size_t used=0;
		for (const auto &[key,surface] : surfaces)
			for (const auto &buffer : surface->buffers) used+=buffer->size;
		for (auto &buffer : window.buffers)
			if (other(*buffer) && buffer->capacity>=pixels.size() && used-buffer->size+pixels.size()<=memory_limit) {
				// The pages past the new frame go back to the system: a buffer holds only what its frame uses.
				const size_t kept=(pixels.size()+4095)&~size_t(4095);
				madvise(static_cast<uint8_t *>(buffer->pixels)+kept,buffer->capacity-kept,MADV_REMOVE);
				used=used-buffer->size+pixels.size();
				wl_buffer_destroy(buffer->proxy);
				buffer->proxy=wl_shm_pool_create_buffer(buffer->pool,0,int32_t(width),int32_t(height),int32_t(width*4),format);
				wl_buffer_add_listener(buffer->proxy,&buffer_listener,buffer.get());
				buffer->size=pixels.size(); buffer->width=width; buffer->height=height; buffer->alpha=window.alpha;
				buffer->stale={0,0,int32_t(width),int32_t(height)};
			}
		std::erase_if(window.buffers,[&](const auto &buffer) { return other(*buffer); });
		Buffer *target=nullptr;
		size_t pending=0;
		for (const auto &buffer : window.buffers) {
			if (buffer->released && buffer.get()!=window.shown && !target) target=buffer.get();
			else if (!buffer->released) ++pending;
		}
		if (!target) {
			if (pending>=3) throw std::runtime_error("Wayland presentation buffer limit reached");
			used=0;
			for (const auto &[key,surface] : surfaces)
				for (const auto &buffer : surface->buffers) used+=buffer->size;
			if (used+pixels.size()>memory_limit) throw std::runtime_error("Wayland presentation memory limit reached");
			auto buffer=std::make_unique<Buffer>(); buffer->size=pixels.size(); buffer->width=width; buffer->height=height;
			buffer->stale={0,0,int32_t(width),int32_t(height)}; buffer->alpha=window.alpha;
			// Twice the frame: the file is sparse, so the room costs nothing until a larger frame fills it.
			buffer->capacity=(buffer->size*2+4095)&~size_t(4095);
			const int descriptor=int(syscall(SYS_memfd_create,"raven-frame",MFD_CLOEXEC));
			if (descriptor<0) throw std::runtime_error("Wayland frame descriptor failed");
			if (ftruncate(descriptor,off_t(buffer->capacity))<0) { close(descriptor); throw std::runtime_error("Wayland frame sizing failed"); }
			buffer->pixels=mmap(nullptr,buffer->capacity,PROT_READ|PROT_WRITE,MAP_SHARED,descriptor,0);
			if (buffer->pixels==MAP_FAILED) { close(descriptor); throw std::runtime_error("Wayland frame mapping failed"); }
			buffer->pool=wl_shm_create_pool(shm,descriptor,int32_t(buffer->capacity)); close(descriptor);
			buffer->proxy=wl_shm_pool_create_buffer(buffer->pool,0,int32_t(width),int32_t(height),int32_t(width*4),format);
			wl_buffer_add_listener(buffer->proxy,&buffer_listener,buffer.get());
			target=buffer.get();
			window.buffers.push_back(std::move(buffer));
		}
		for (const auto &buffer : window.buffers) {
			if (buffer->width!=width || buffer->height!=height) continue;
			auto &stale=buffer->stale;
			const std::array<int32_t,4> changed{damage[0],damage[1],damage[0]+damage[2],damage[1]+damage[3]};
			stale=stale[2]<=stale[0] ? changed : std::array<int32_t,4>{std::min(stale[0],changed[0]),std::min(stale[1],changed[1]),
				std::max(stale[2],changed[2]),std::max(stale[3],changed[3])};
		}
		{
			const auto &stale=target->stale;
			const size_t stride=size_t(width)*4,from=size_t(stale[0])*4,length=size_t(stale[2]-stale[0])*4;
			if (stale[0]==0 && stale[2]==int32_t(width))
				std::memcpy(static_cast<uint8_t *>(target->pixels)+size_t(stale[1])*stride,pixels.data()+size_t(stale[1])*stride,size_t(stale[3]-stale[1])*stride);
			else
				for (int32_t y=stale[1];y<stale[3];++y)
					std::memcpy(static_cast<uint8_t *>(target->pixels)+size_t(y)*stride+from,pixels.data()+size_t(y)*stride+from,length);
			target->stale={0,0,0,0};
		}
		target->released=false;
		wl_surface_attach(window.proxy,target->proxy,0,0);
		if (window.zoom!=1) wl_surface_damage(window.proxy,0,0,INT32_MAX,INT32_MAX);
		else wl_surface_damage(window.proxy,damage[0],damage[1],damage[2],damage[3]);
		// A close the compositor sends meanwhile is a request, which the next poll hands the program as WM_CLOSE: the surface lives on.
		wl_surface_commit(window.proxy); window.shown=target;
		// The compositor learns which surfaces hide what lies below them from the opaque region, and finds again what shows through a
		// window only when that region changes, judged with the buffer already there: a layered window shown first opaque, then given
		// alpha by UpdateLayeredWindow, otherwise keeps the windows under it hidden and shows black where it is transparent. So the region
		// follows the new buffer in a commit of its own.
		if (window.opaque!=!window.alpha) {
			wl_region *region=nullptr;
			if (!window.alpha) {
				region=wl_compositor_create_region(compositor);
				wl_region_add(region,0,0,INT32_MAX,INT32_MAX);
			}
			wl_surface_set_opaque_region(window.proxy,region);
			if (region) wl_region_destroy(region);
			window.opaque=!window.alpha;
			wl_surface_commit(window.proxy);
		}
		sync();
	}

	void popup_surface(uint64_t handle,uint64_t parent,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,
		bool grab=true) {
		if (!handle || !width || !height || width>4096 || height>4096 || pixels.size()!=size_t(width)*height*4)
			throw std::runtime_error("invalid native Wayland popup frame");
		connect();
		if (!grab && subcompositor) {
			attach_surface(handle,parent,x,y,width,height,pixels);
			return;
		}
		auto found=surfaces.find(handle);
		// A popup that moved or changed size is made again where it now is; one that was a window before becomes a popup.
		if (found!=surfaces.end() && !grab && (!found->second->is_popup || found->second->popup_x!=x || found->second->popup_y!=y ||
			found->second->width!=width || found->second->height!=height || found->second->closed)) {
			surfaces.erase(found);
			found=surfaces.end();
		}
		if (found==surfaces.end()) {
			auto owner=surfaces.find(parent);
			// A popup of an attached window opens on the host window that one lies on, as far in as it lies.
			if (owner!=surfaces.end() && owner->second->attached) {
				x+=owner->second->popup_x; y+=owner->second->popup_y;
				owner=surfaces.find(owner->second->attached_to);
			}
			if (owner==surfaces.end() || !owner->second->shell) throw std::runtime_error("Wayland popup has no presented parent surface");
			auto window=std::make_unique<Surface>();
			window->width=width; window->height=height; window->is_popup=true;
			window->popup_x=x; window->popup_y=y; window->grabbed=grab;
			window->proxy=wl_compositor_create_surface(compositor);
			window->shell=xdg_wm_base_get_xdg_surface(shell,window->proxy);
			xdg_positioner *positioner=xdg_wm_base_create_positioner(shell);
			const auto zoom=owner->second->zoom;
			zoom_window(*window,width,height,zoom);
			xdg_positioner_set_size(positioner,std::max(zoomed(int32_t(width),zoom),1),std::max(zoomed(int32_t(height),zoom),1));
			xdg_positioner_set_anchor_rect(positioner,zoomed(x-owner->second->geometry_x,zoom),zoomed(y-owner->second->geometry_y,zoom),1,1);
			xdg_positioner_set_anchor(positioner,XDG_POSITIONER_ANCHOR_TOP_LEFT);
			xdg_positioner_set_gravity(positioner,XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
			// A menu that would leave the screen opens on the other side of the point, as Windows opens one near the bottom upwards; with
			// no room on either side it slides along the edge.
			xdg_positioner_set_constraint_adjustment(positioner,XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X|XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y|
				XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X|XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
			window->popup=xdg_surface_get_popup(window->shell,owner->second->shell,positioner);
			xdg_positioner_destroy(positioner);
			static const xdg_surface_listener surface_listener{[](void *data,xdg_surface *surface,uint32_t serial) {
				xdg_surface_ack_configure(surface,serial); static_cast<Surface *>(data)->configured=true;
			}};
			static const xdg_popup_listener popup_listener{
				[](void *,xdg_popup *,int32_t,int32_t,int32_t,int32_t) {},
				[](void *data,xdg_popup *) { static_cast<Surface *>(data)->closed=true; },
				nullptr};
			xdg_surface_add_listener(window->shell,&surface_listener,window.get());
			xdg_popup_add_listener(window->popup,&popup_listener,window.get());
			if (seat && grab) xdg_popup_grab(window->popup,seat,press_serial);
			// The compositor can give a grabbing popup the keyboard along with its first configure, so the surface is known before then.
			found=surfaces.emplace(handle,std::move(window)).first;
			auto &made=*found->second;
			wl_surface_commit(made.proxy);
			try {
				const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(2);
				while (!made.configured && !made.closed && std::chrono::steady_clock::now()<end) events(std::chrono::milliseconds(20));
				if (!made.configured || made.closed) throw std::runtime_error("Wayland popup configuration failed");
			} catch (...) { surfaces.erase(found); throw; }
		}
		auto &window=*found->second;
		if (!window.is_popup || window.closed || window.width!=width || window.height!=height)
			throw std::runtime_error("Wayland popup cannot accept this frame");
		window.alpha=translucent.contains(handle);
		attach_frame(window,width,height,pixels);
	}

	// A window another owns that takes no grab (a palette, a tool window, a drop-down list) is shown as a subsurface of the owner's host
	// window: it stays where the program put it on the owner, moves with the owner and lies under whatever the compositor stacks over
	// the owner, as an owned window does on Windows. A popup of the shell stays over every window, a dialog of the owner among them, and
	// not every compositor moves it along with its parent.
	void attach_surface(uint64_t handle,uint64_t parent,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels) {
		auto owner=surfaces.find(parent);
		if (owner!=surfaces.end() && owner->second->attached) {
			x+=owner->second->popup_x; y+=owner->second->popup_y;
			owner=surfaces.find(owner->second->attached_to);
		}
		if (owner==surfaces.end() || owner->second->closed || owner->second->attached)
			throw std::runtime_error("Wayland owned window has no presented owner surface");
		auto &root=*owner->second;
		auto found=surfaces.find(handle);
		// One that was a window or a popup before, or lay on a surface since made again, is attached anew.
		if (found!=surfaces.end() && (!found->second->attached || found->second->attached_serial!=root.serial)) {
			surfaces.erase(found);
			found=surfaces.end();
		}
		bool placed=false;
		if (found==surfaces.end()) {
			auto window=std::make_unique<Surface>();
			window->is_popup=true; window->configured=true;
			window->proxy=wl_compositor_create_surface(compositor);
			window->attached=wl_subcompositor_get_subsurface(subcompositor,window->proxy,root.proxy);
			wl_subsurface_set_desync(window->attached);
			window->attached_to=owner->first; window->attached_serial=root.serial;
			found=surfaces.emplace(handle,std::move(window)).first;
			placed=true;
		}
		auto &window=*found->second;
		if (placed || window.popup_x!=x || window.popup_y!=y) {
			wl_subsurface_set_position(window.attached,zoomed(x,root.zoom),zoomed(y,root.zoom));
			window.popup_x=x; window.popup_y=y;
			placed=true;
		}
		window.width=width; window.height=height;
		window.alpha=translucent.contains(handle);
		zoom_window(window,width,height,root.zoom);
		attach_frame(window,width,height,pixels);
		// Where a subsurface lies takes effect with the next commit of its parent.
		if (placed) wl_surface_commit(root.proxy);
		wl_display_flush(display);
	}

	std::optional<HostSurface> host_surface(uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,bool shown) {
		if (!subcompositor) return std::nullopt;
		// The surface of a hidden window goes under the root's own, and a root smaller than it would leave it showing past its edges,
		// as a window that folds away a part of itself with the controls on it: hidden, it is a point under the root's corner.
		if (!shown) { x=y=0; width=height=1; }
		const auto found=surfaces.find(handle);
		auto *parent=found!=surfaces.end() && !found->second->closed ? found->second.get() : nullptr;
		auto &entry=hosted[window];
		if (!entry) {
			entry=std::make_unique<Hosted>();
			entry->proxy=wl_compositor_create_surface(compositor);
			// Input stays with the window: the driver's surface takes none of it.
			wl_region *none=wl_compositor_create_region(compositor);
			wl_surface_set_input_region(entry->proxy,none);
			wl_region_destroy(none);
			// Windows shows what a driver draws for a window opaque, whatever alpha its pixels hold: a game that never writes alpha
			// leaves it at zero. The compositor cuts the region to the surface's size.
			wl_region *whole=wl_compositor_create_region(compositor);
			wl_region_add(whole,0,0,INT32_MAX,INT32_MAX);
			wl_surface_set_opaque_region(entry->proxy,whole);
			wl_region_destroy(whole);
		}
		// A host window made again for the root leaves the old role inert.
		const bool moved=entry->role && (!parent || entry->parent!=parent->serial);
		if (moved) entry->drop_role();
		bool changed=moved;
		if (parent && !entry->role) {
			entry->role=wl_subcompositor_get_subsurface(subcompositor,entry->proxy,parent->proxy);
			wl_subsurface_set_desync(entry->role);
			entry->parent=parent->serial;
			entry->above=true;
			// A subsurface made later stacks over those made before it. The driver's surface belongs under the windows the root owns
			// that lie on it and under what its children draw over it: over the driver's surfaces made before it, or else the root.
			const Hosted *under=nullptr;
			for (const auto &[other,earlier] : hosted)
				if (earlier.get()!=entry.get() && earlier->role && earlier->parent==parent->serial && earlier->above &&
					(!under || earlier->order>under->order))
					under=earlier.get();
			wl_subsurface_place_above(entry->role,under ? under->proxy : parent->proxy);
			entry->order=++hosted_order;
			changed=true;
		}
		if (parent && parent->zoom!=1) {
			x=zoomed(x,parent->zoom); y=zoomed(y,parent->zoom);
			width=uint32_t(zoomed(int32_t(width),parent->zoom)); height=uint32_t(zoomed(int32_t(height),parent->zoom));
		}
		if (parent && (!entry->placed || entry->x!=x || entry->y!=y)) {
			wl_subsurface_set_position(entry->role,x,y);
			entry->x=x; entry->y=y; entry->placed=true;
			changed=true;
		}
		if (parent && entry->above!=shown) {
			if (shown) wl_subsurface_place_above(entry->role,parent->proxy); else wl_subsurface_place_below(entry->role,parent->proxy);
			entry->above=shown;
			changed=true;
		}
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (viewporter && width && height && (entry->width!=width || entry->height!=height)) {
			if (!entry->viewport) entry->viewport=wp_viewporter_get_viewport(viewporter,entry->proxy);
			wp_viewport_set_destination(entry->viewport,int32_t(width),int32_t(height));
			entry->width=width; entry->height=height;
			// The size applies now, not only when the driver shows its next frame.
			wl_surface_commit(entry->proxy);
		}
#endif
		if (changed && parent) wl_surface_commit(parent->proxy);
		wl_display_flush(display);
		return HostSurface{display,entry->proxy};
	}

	void overlay(uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,size_t stride) {
		if (!width || !height) {
			if (overlays.erase(window) && display) wl_display_flush(display);
			return;
		}
		if (!subcompositor || !shm || width>4096 || height>4096 || stride<size_t(width)*4 || pixels.size()<stride*(height-1)+size_t(width)*4)
			return;
		const auto found=surfaces.find(handle);
		if (found==surfaces.end() || found->second->closed) return;
		auto &parent=*found->second;
		auto &entry=overlays[window];
		if (entry && entry->parent!=parent.serial) entry.reset();
		bool moved=false;
		if (!entry) {
			entry=std::make_unique<Overlay>();
			entry->proxy=wl_compositor_create_surface(compositor);
			wl_region *none=wl_compositor_create_region(compositor);
			wl_surface_set_input_region(entry->proxy,none);
			wl_region_destroy(none);
			// A subsurface made later stacks over those made before it, the driver's surfaces of the window among them.
			entry->role=wl_subcompositor_get_subsurface(subcompositor,entry->proxy,parent.proxy);
			wl_subsurface_set_desync(entry->role);
			entry->root=handle; entry->parent=parent.serial;
			moved=true;
		}
		x=zoomed(x,parent.zoom); y=zoomed(y,parent.zoom);
#ifdef RAVEN_WAYLAND_VIEWPORTER
		if (parent.zoom!=1 && !entry->viewport) entry->viewport=wp_viewporter_get_viewport(viewporter,entry->proxy);
		if (entry->viewport) wp_viewport_set_destination(entry->viewport,std::max(zoomed(int32_t(width),parent.zoom),1),std::max(zoomed(int32_t(height),parent.zoom),1));
#endif
		if (moved || entry->x!=x || entry->y!=y) {
			wl_subsurface_set_position(entry->role,x,y);
			entry->x=x; entry->y=y; moved=true;
		}
		std::erase_if(entry->buffers,[&](const std::unique_ptr<Buffer> &buffer) {
			return buffer->released && (buffer->width!=width || buffer->height!=height);
		});
		Buffer *target=nullptr;
		for (const auto &buffer : entry->buffers) if (buffer->released && !target) target=buffer.get();
		if (!target) {
			if (entry->buffers.size()>=3) return;
			auto buffer=std::make_unique<Buffer>(); buffer->size=buffer->capacity=size_t(width)*height*4; buffer->width=width; buffer->height=height;
			const int descriptor=int(syscall(SYS_memfd_create,"raven-overlay",MFD_CLOEXEC));
			if (descriptor<0) return;
			if (ftruncate(descriptor,off_t(buffer->size))<0) { close(descriptor); return; }
			buffer->pixels=mmap(nullptr,buffer->size,PROT_READ|PROT_WRITE,MAP_SHARED,descriptor,0);
			if (buffer->pixels==MAP_FAILED) { close(descriptor); return; }
			wl_shm_pool *pool=wl_shm_create_pool(shm,descriptor,int32_t(buffer->size)); close(descriptor);
			buffer->proxy=wl_shm_pool_create_buffer(pool,0,int32_t(width),int32_t(height),int32_t(width*4),WL_SHM_FORMAT_XRGB8888);
			wl_shm_pool_destroy(pool);
			static const wl_buffer_listener buffer_listener{[](void *data,wl_buffer *) { static_cast<Buffer *>(data)->released=true; }};
			wl_buffer_add_listener(buffer->proxy,&buffer_listener,buffer.get());
			target=buffer.get();
			entry->buffers.push_back(std::move(buffer));
		}
		for (uint32_t row=0;row<height;++row)
			std::memcpy(static_cast<uint8_t *>(target->pixels)+size_t(row)*width*4,pixels.data()+size_t(row)*stride,size_t(width)*4);
		target->released=false;
		wl_surface_attach(entry->proxy,target->proxy,0,0);
		wl_surface_damage(entry->proxy,0,0,int32_t(width),int32_t(height));
		wl_surface_commit(entry->proxy);
		if (moved) wl_surface_commit(parent.proxy);
		wl_display_flush(display);
	}

	// A window stays above the window that owns it, as on Windows: the compositor learns it as the window's parent once the parent is
	// mapped, since a parent that is not mapped yet does not count.
	void apply_owner(uint64_t handle) {
		const auto found=surfaces.find(handle);
		if (found==surfaces.end() || !found->second->role) return;
		const auto owner=owners.find(handle);
		const auto parent=owner==owners.end() ? surfaces.end() : surfaces.find(owner->second);
		const bool shown=parent!=surfaces.end() && parent->second->role && parent->second->mapped;
		xdg_toplevel_set_parent(found->second->role,shown ? parent->second->role : nullptr);
	}

	// Shows a top-level window inside a window of another program from its next frame on, or on its own again for 0.
	void embed(uint64_t handle,uint64_t host) {
		const auto known=embedders.find(handle);
		if (known==embedders.end() ? !host : known->second==host) return;
		if (host) embedders[handle]=host;
		else embedders.erase(known);
		// A window shown already is made again, with its new application id, by its next frame.
		if (const auto found=surfaces.find(handle); found!=surfaces.end() && found->second->role) {
			surfaces.erase(found);
			sync();
		}
	}

	void transient_for(uint64_t handle,uint64_t owner) {
		const auto known=owners.find(handle);
		if (owner ? known!=owners.end() && known->second==owner : known==owners.end()) return;
		if (owner) owners[handle]=owner; else owners.erase(handle);
		apply_owner(handle);
	}

	// A minimized window keeps its surface and its place on the taskbar; only the compositor hides it.
	void minimize(uint64_t handle) {
		const auto found=surfaces.find(handle);
		if (found==surfaces.end() || !found->second->role) return;
		found->second->iconic=true;
		xdg_toplevel_set_minimized(found->second->role);
		wl_display_flush(display);
	}

	void apply_limits(uint64_t handle,const Surface &window) {
		const auto found=limits.find(handle);
		const auto sizes=found==limits.end() ? std::array<int32_t,4>{} : found->second;
		const auto shown=[&](int32_t value) { return value ? std::max(zoomed(value,window.zoom),1) : 0; };
		xdg_toplevel_set_min_size(window.role,shown(sizes[0]),shown(sizes[1]));
		xdg_toplevel_set_max_size(window.role,shown(sizes[2]),shown(sizes[3]));
	}

	void limit(uint64_t handle,std::array<int32_t,4> sizes) {
		if (sizes==std::array<int32_t,4>{} && !limits.contains(handle)) return;
		limits[handle]=sizes;
		const auto found=surfaces.find(handle);
		// Before its first frame a window is held at the size it asked for, and takes these with that frame.
		if (found==surfaces.end() || !found->second->role || found->second->first_frame) return;
		apply_limits(handle,*found->second);
		wl_surface_commit(found->second->proxy);
	}

	void maximize(uint64_t handle,bool wanted) {
		if (wanted) maximized.insert(handle); else maximized.erase(handle);
		const auto found=surfaces.find(handle);
		if (found==surfaces.end() || !found->second->role || found->second->maximized==wanted) return;
		auto &window=*found->second;
		window.maximized=wanted;
		window.state_reported=false;
		// The program follows a state the compositor chose itself, which needs no request.
		if (!window.state_asked && window.shown_maximized==wanted) return;
		window.state_asked=true;
		window.configured=false;
		if (wanted) xdg_toplevel_set_maximized(window.role);
		else xdg_toplevel_unset_maximized(window.role);
		const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(2);
		while (!window.configured && !window.closed && std::chrono::steady_clock::now()<end) events(std::chrono::milliseconds(20));
		if (!window.configured || window.closed) throw std::runtime_error("Wayland maximization configuration failed");
	}

	// The output the program shows a full-screen window on; the compositor chooses where the program has one monitor.
	wl_output *full_screen_output(uint64_t handle) const {
		const auto wanted=full_screen_places.find(handle);
		return wanted==full_screen_places.end() ? nullptr : output_at(wanted->second.first,wanted->second.second);
	}

	void full_screen(uint64_t handle,bool wanted) {
		if (wanted) full_screens.insert(handle); else full_screens.erase(handle);
		const auto found=surfaces.find(handle);
		if (found==surfaces.end() || !found->second->role) return;
		auto &window=*found->second;
		auto *output=wanted ? full_screen_output(handle) : nullptr;
		if (window.full_screen==wanted && window.asked==output) return;
		window.full_screen=wanted;
		window.asked=output;
		if (wanted) xdg_toplevel_set_fullscreen(window.role,output);
		else xdg_toplevel_unset_fullscreen(window.role);
	}

	void present(uint64_t handle,std::string_view title,uint32_t width,uint32_t height,std::span<const uint8_t> pixels) {
		const auto shown=on_screen.extract(handle);
		if (!handle || !width || !height || width>8192 || height>8192 || uint64_t(width)*height>16*1024*1024 || pixels.size()!=size_t(width)*height*4)
			throw std::runtime_error("invalid native Wayland frame");
		connect();
		const auto area=within.extract(handle);
		auto part=std::array<int32_t,4>{0,0,int32_t(width),int32_t(height)};
		if (shown && 0<=shown.mapped()[0] && shown.mapped()[0]<shown.mapped()[2] && shown.mapped()[2]<=part[2] && 0<=shown.mapped()[1] &&
			shown.mapped()[1]<shown.mapped()[3] && shown.mapped()[3]<=part[3])
			part=shown.mapped();
		const auto shown_width=uint32_t(part[2]-part[0]),shown_height=uint32_t(part[3]-part[1]);
		auto found=surfaces.find(handle);
		// A window shown as a popup until now becomes a window of its own.
		if (found!=surfaces.end() && found->second->is_popup) {
			surfaces.erase(found);
			found=surfaces.end();
		}
		if (found==surfaces.end()) {
			auto window=std::make_unique<Surface>();
			window->width=shown_width; window->height=shown_height;
			window->host=this; window->density=density_of(handle); window->zoom=1/window->density;
			window->maximized=maximized.contains(handle);
			window->full_screen=full_screens.contains(handle);
			window->proxy=wl_compositor_create_surface(compositor);
			window->shell=xdg_wm_base_get_xdg_surface(shell,window->proxy);
			window->role=xdg_surface_get_toplevel(window->shell);
			static const xdg_surface_listener surface_listener{[](void *data,xdg_surface *surface,uint32_t serial) {
				xdg_surface_ack_configure(surface,serial); static_cast<Surface *>(data)->configured=true;
			}};
			static const xdg_toplevel_listener role_listener{
				[](void *data,xdg_toplevel *,int32_t width,int32_t height,wl_array *states) {
					auto &window=*static_cast<Surface *>(data);
					// Told apart in the compositor's units, of which one can stand for more than one size in pixels.
					if (width>0 && height>0 && (width!=zoomed(int32_t(window.width),window.zoom) || height!=zoomed(int32_t(window.height),window.zoom))) {
						const auto [across,down]=window.host->in_pixels(width,height,window.density);
						window.pending_width=uint32_t(across); window.pending_height=uint32_t(down); window.resized=true;
					} else if (window.zoom!=1) {
						window.pending_width=window.width; window.pending_height=window.height;
					}
					const auto *state=static_cast<const uint32_t *>(states->data);
					window.shown_maximized=std::find(state,state+states->size/sizeof(uint32_t),uint32_t(XDG_TOPLEVEL_STATE_MAXIMIZED))!=
						state+states->size/sizeof(uint32_t);
				}, [](void *data,xdg_toplevel *) { static_cast<Surface *>(data)->closed=true; },nullptr,nullptr};
			static const wl_surface_listener output_listener=[] {
				wl_surface_listener value{};
				value.enter=[](void *data,wl_surface *,wl_output *output) { static_cast<Surface *>(data)->outputs.push_back(output); };
				value.leave=[](void *data,wl_surface *,wl_output *output) { std::erase(static_cast<Surface *>(data)->outputs,output); };
				return value;
			}();
			wl_surface_add_listener(window->proxy,&output_listener,window.get());
			xdg_surface_add_listener(window->shell,&surface_listener,window.get());
			xdg_toplevel_add_listener(window->role,&role_listener,window.get());
			xdg_toplevel_set_title(window->role,std::string(title).c_str());
			// The desktop finds a window's icon and groups it on the taskbar by its app ID, through the menu entry of that name. A launcher
			// names its own program with RAVEN_APP_ID; without one every program is raven.native.
			const char *app_id=std::getenv("RAVEN_APP_ID");
			const auto embedder=embedders.find(handle);
			xdg_toplevel_set_app_id(window->role,embedder!=embedders.end() ? ("raven-embed-"+std::to_string(embedder->second)).c_str() :
				app_id && *app_id ? app_id : "raven.native");
			// A floating window starts at its requested size; a maximized one follows the compositor's work area.
			if (window->maximized) xdg_toplevel_set_maximized(window->role);
			else if (window->full_screen) xdg_toplevel_set_fullscreen(window->role,window->asked=full_screen_output(handle));
			else {
				const auto across=std::max(zoomed(int32_t(width),window->zoom),1),down=std::max(zoomed(int32_t(height),window->zoom),1);
				xdg_toplevel_set_min_size(window->role,across,down);
				xdg_toplevel_set_max_size(window->role,across,down);
			}
			wl_surface_commit(window->proxy);
			const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(2);
			while (!window->configured && !window->closed && !window->resized && std::chrono::steady_clock::now()<end) events(std::chrono::milliseconds(20));
			if (!window->maximized) window->resized=false;
			window->first_frame=!window->maximized;
			if (!window->configured || window->closed) throw std::runtime_error("Wayland window configuration failed");
			found=surfaces.emplace(handle,std::move(window)).first;
		}
		auto &window=*found->second;
		xdg_toplevel_set_title(window.role,std::string(title).c_str());
		// A size the compositor refused to configure (a window larger than the output) is shown clipped rather than failing the frame.
		// A frame of another size is the guest's answer to a resize: the surface follows it.
		// The compositor's close is a request: once the program has it (WM_CLOSE), a window it keeps, asking to save its work for
		// instance, goes on showing its frames.
		if (window.closed && window.close_posted) {
			window.closed=false;
			window.close_posted=false;
		}
		if (window.closed) throw std::runtime_error("Wayland surface cannot accept this frame");
		if (window.maximized && window.pending_width && window.pending_height &&
			(window.pending_width!=shown_width || window.pending_height!=shown_height)) return;
		if (window.pending_width==shown_width && window.pending_height==shown_height) window.resized=false;
		window.width=shown_width; window.height=shown_height;
		window.geometry_x=part[0]; window.geometry_y=part[1];
		// shortcut: the frame outside the geometry still shows, and takes input, where nothing else covers it: on an output beside this one,
		// or in a strip the compositor keeps free for a panel. Crop it with a viewport when that shows.
		auto seen_width=width,seen_height=height;
		window.density=density_of(handle);
		const auto zoom=window.zoom;
		fill_screen(window,seen_width,seen_height);
		if (window.zoom!=zoom && !window.first_frame) apply_limits(handle,window);
		if (window.zoom==1) xdg_surface_set_window_geometry(window.shell,part[0],part[1],int32_t(shown_width),int32_t(shown_height));
		else if (window.zoom==1/window.density) xdg_surface_set_window_geometry(window.shell,zoomed(part[0],window.zoom),zoomed(part[1],window.zoom),
			std::max(zoomed(int32_t(shown_width),window.zoom),1),std::max(zoomed(int32_t(shown_height),window.zoom),1));
		else xdg_surface_set_window_geometry(window.shell,0,0,std::max(zoomed(int32_t(seen_width),window.zoom),1),std::max(zoomed(int32_t(seen_height),window.zoom),1));
		window.alpha=translucent.contains(handle);
		attach_frame(window,width,height,pixels,area ? &area.mapped() : nullptr);
		if (window.first_frame) {
			window.first_frame=false;
			apply_limits(handle,window);
			wl_surface_commit(window.proxy);
		}
		if (!window.mapped) {
			// Its first frame maps it: it takes its owner now, and the windows it owns that were shown before it take it.
			window.mapped=true;
			apply_owner(handle);
			for (const auto &[child,owner] : owners)
				if (owner==handle) apply_owner(child);
			wl_display_flush(display);
		}
	}
};

WaylandPresentation::WaylandPresentation() : state(std::make_unique<State>()) {}
WaylandPresentation::~WaylandPresentation()=default;

DesktopPresentation WaylandPresentation::callbacks()
{
	DesktopPresentation result{[this](uint64_t handle,std::string_view title,uint32_t width,uint32_t height,std::span<const uint8_t> pixels) {
		state->present(handle,title,width,height,pixels);
	},[this](uint64_t handle) {
		state->maximized.erase(handle);
		state->full_screens.erase(handle);
		state->full_screen_places.erase(handle);
		state->densities.erase(handle);
		state->on_screen.erase(handle);
		state->owners.erase(handle);
		state->embedders.erase(handle);
		state->translucent.erase(handle);
		if (state->pointer_window==handle) state->pointer_window=0;
		if (state->keyboard_window==handle) state->keyboard_window=0;
		std::erase_if(state->pending,[&](const DesktopEvent &event) { return event.window==handle; });
		if (state->constrained_window==handle) state->confine(handle,std::nullopt);
		std::erase_if(state->overlays,[&](const auto &entry) { return entry.second->root==handle; });
		if (state->surfaces.erase(handle) && state->display) state->sync();
	},
	[this](std::chrono::milliseconds budget) {
		std::vector<DesktopEvent> events;
		if (!state->display) { if (budget.count()>0) ::poll(nullptr,0,int(budget.count())); return events; }
		state->events(budget);
		events.swap(state->pending);
		for (auto &[handle,surface] : state->surfaces) {
			if (const auto *output=state->new_output(*surface)) {
				surface->told=output->proxy;
				for (const auto &monitor : state->monitors())
					if (monitor.output->current.x==output->current.x && monitor.output->current.y==output->current.y)
						events.push_back({handle,0,0,0,DesktopEventKind::moved,monitor.area.left,monitor.area.top});
				// A size still to be told is for the frames drawn for this output.
				if (const auto dense=state->density_on(*output); state->by_output && surface->density!=dense) {
					surface->pending_width=uint32_t(std::lround(surface->pending_width*dense/surface->density));
					surface->pending_height=uint32_t(std::lround(surface->pending_height*dense/surface->density));
					surface->density=dense;
				}
			}
			// The compositor maximized or restored the window itself, with a shortcut or a move holding its modifier: the program gets
			// the system command Windows sends when the shell changes a window's state, once, so its style, caption and frame follow.
			// The configures before the state Raven asked for are not such a change.
			if (!surface->is_popup && surface->shown_maximized==surface->maximized) surface->state_asked=surface->state_reported=false;
			else if (!surface->is_popup && !surface->state_asked && !surface->state_reported) {
				surface->state_reported=true;
				events.push_back({handle,0x112,surface->shown_maximized ? 0xf030U : 0xf120U});
			}
			// The size that comes with such a state waits until the program has followed it, so the window it remembers to restore
			// is the one it had, not the compositor's maximized size.
			// A window that fills the size the program gave the screen keeps it, whatever the output's own is.
			if (surface->resized && surface->full_screen && state->mode) surface->resized=false;
			if (surface->resized && !surface->is_popup && !surface->state_reported) {
				events.push_back({handle,0,surface->shown_maximized,0,DesktopEventKind::resize,int32_t(surface->pending_width),
					int32_t(surface->pending_height)});
				surface->resized=false;
			}
			if (surface->closed && !surface->close_posted) {
				if (surface->is_popup) events.push_back({handle,0,0,0,DesktopEventKind::popup_done});
				else events.push_back({handle,0x10});
				surface->close_posted=true;
			}
		}
		return events;
	},[this](uint64_t handle,uint64_t parent,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels) {
		state->popup_surface(handle,parent,x,y,width,height,pixels);
	},[this](uint64_t handle,uint32_t action) {
		const auto found=state->surfaces.find(handle);
		if (found==state->surfaces.end() || !state->seat || found->second->is_popup || !found->second->role) return;
		if (action==0 && !state->buttons_down) state->pending_move=handle;
		else if (action==0) xdg_toplevel_move(found->second->role,state->seat,state->last_serial);
		else xdg_toplevel_resize(found->second->role,state->seat,state->last_serial,action);
		wl_display_flush(state->display);
	},[this](const std::vector<std::string> &forms) { state->publish_selection(forms); },
	[this](uint64_t request,std::string_view data) { state->answer_selection(request,data); },
	[this]() { return state->offered_selection(); },
	[this](const std::vector<std::string> &forms) { return state->fetch_selection(forms); },
	[this](uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,bool shown) {
		return state->host_surface(handle,window,x,y,width,height,shown);
	},
	[this](uint64_t window) {
		if (!state->hosted.erase(window)) return;
		if (state->display) wl_display_flush(state->display);
	},
	[this](uint64_t handle,std::optional<std::array<int32_t,4>> rectangle) { state->confine(handle,rectangle); },
	[this](uint64_t handle,uint64_t owner,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels) {
		state->popup_surface(handle,owner,x,y,width,height,pixels,false);
	},
	[this] { return state->display ? wl_display_get_fd(state->display) : -1; },
	[this]() -> void * { state->connect(); return state->display; },
	[this] { state->connect(); return state->screen_size(); },
	[this](uint64_t handle,bool maximized) { state->maximize(handle,maximized); },
	[this](uint32_t shape,std::shared_ptr<const CursorPicture> picture) {
		if (state->cursor==shape && state->cursor_picture==picture) return;
		state->cursor=shape;
		state->cursor_picture=std::move(picture);
		state->show_cursor();
	},
	[this](uint64_t handle,uint64_t window,int32_t x,int32_t y,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,size_t stride) {
		state->overlay(handle,window,x,y,width,height,pixels,stride);
	}};
	result.transient_for=[this](uint64_t handle,uint64_t owner) { state->transient_for(handle,owner); };
	result.embed=[this](uint64_t handle,uint64_t host) { state->embed(handle,host); };
	result.limits=[this](uint64_t handle,std::array<int32_t,4> sizes) { state->limit(handle,sizes); };
	result.full_screen=[this](uint64_t handle,bool wanted) { state->full_screen(handle,wanted); };
	result.resolution=[this](uint32_t awareness) { return state->draw_for(awareness); };
	result.resolutions=[this] { return state->resolutions(); };
	result.drawn_at=[this](uint64_t handle,uint32_t dpi) { state->drawn_at(handle,dpi); };
	result.other_screens=[this] { return state->other_screens(); };
	result.full_screen_on=[this](uint64_t handle,int32_t x,int32_t y) { state->full_screen_places[handle]={x,y}; };
	result.screen_mode=[this](std::optional<std::pair<int32_t,int32_t>> mode) { state->mode=mode; };
	result.shared_frames=wayland_shared_frames;
	result.quiet=[this] { return state->quiet(); };
	result.unread=[watched=state->watched] {
		const std::lock_guard turn(watched->lock);
		if (!watched->display) return true;
		// A read can be prepared only once the events of the runtime's own queue are dispatched.
		if (wl_display_prepare_read(watched->display)!=0) return true;
		wl_display_cancel_read(watched->display);
		return false;
	};
	result.text_input=[this](const std::optional<TextPlace> &place,bool restart) {
		state->text_input->place(place ? std::optional(place->area) : std::nullopt,restart);
		if (state->display) wl_display_flush(state->display);
	};
	result.minimize=[this](uint64_t handle) { state->minimize(handle); };
#ifdef RAVEN_WAYLAND_TABLET
	result.tablets=[this] { return state->tablets->names(); };
#endif
	result.changed_within=[this](uint64_t handle,std::array<int32_t,4> area) { state->within[handle]=area; };
	result.shown_within=[this](uint64_t handle,std::array<int32_t,4> area) { state->on_screen[handle]=area; };
	result.translucent=[this](uint64_t handle,bool alpha) {
		if (alpha) state->translucent.insert(handle);
		else state->translucent.erase(handle);
	};
	return result;
}

}
