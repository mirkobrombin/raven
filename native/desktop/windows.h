#pragma once

#include "clipboard_host.h"
#include "system_parameters.h"
#include "clipboard_store.h"
#include "objects.h"
#include "foreign_surface.h"
#include "presentation.h"
#include "tray_link.h"
#include "keyboard.h"
#include <poll.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <set>
#include "nt/api.h"
#include "nt/environment.h"
#include "nt/raven_tablet.h"
#include "dpi_awareness.h"
#include <functional>
#include <deque>
#include <memory>
#include <x86intrin.h>
#include <mutex>
#include <optional>

namespace raven {

// A key's state as Windows keeps it, SHIFT, CONTROL and MENU with their left and right keys (windows.cpp).
void record_key(std::array<uint8_t,256> &state,uint32_t code,uint64_t lparam,bool down);

namespace paint { struct Canvas; }

// What GetMessageExtraInfo answers on this thread.
uint64_t &message_extra_info();

// The time that messages carry, in milliseconds.
inline uint32_t message_time()
{
	return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

class NativeWindows {
public:
	NativeWindows(NativeProcess &process, NativeEnvironment &environment, DesktopObjects &objects);
	void set_call(std::function<NativeResult(uint64_t,std::span<const uint64_t>)> invoke);
	void set_presentation(DesktopPresentation presentation);
	// A host surface over the client area of a window for a graphics driver to present into, and its release; null when the host shows no such window.
	// The surface a graphics driver renders to for the window; a hidden window gets one only when asked for (hidden), as an OpenGL
	// surface nothing shows would block the program's buffer swaps.
	std::optional<HostSurface> host_surface(uint64_t window,bool hidden=false);
	void release_host_surface(uint64_t window);
	// Images of a program to show in a host surface without a copy (DesktopPresentation::shared_frames); null where they cannot be.
	std::unique_ptr<SharedFrames> shared_frames(const HostSurface &surface,std::span<const SharedFrame> images,uint32_t width,uint32_t height,
		bool red_first) const {
		return presentation.shared_frames ? presentation.shared_frames(surface,images,width,height,red_first) : nullptr;
	}
	void *host_display() const { return presentation.host_display ? presentation.host_display() : nullptr; }
	HostPlatform host_platform() const { return presentation.platform; }
	void set_surface_cleanup(std::function<void(uint64_t)> cleanup) { surface_cleanup = std::move(cleanup); }
	// The client area of a window as its swap chains see it; empty for a window that does not exist.
	std::optional<std::pair<uint32_t,uint32_t>> client_size(uint64_t window);
	// Whether the window's top-level window is visible, so the host shows what is drawn in it.
	bool shown(uint64_t window);
	// Whether the window shows in one of another process, or as a popup of it: this process has no host window to draw it on.
	bool shown_by_holder(uint64_t window) const;
	void set_deadline(std::chrono::steady_clock::time_point deadline);
	// Parks a message waiter while other guest threads run, until input arrives or the next timer is due.
	void set_message_wait(std::function<void(std::function<bool()>,std::chrono::steady_clock::time_point)> wait)
	{
		message_wait = [wait = std::move(wait)](std::function<bool()> ready, std::chrono::steady_clock::time_point until) {
			wait(desktop_condition(std::move(ready)), until);
		};
	}
	// Told when a thread takes a message of the mouse or the keyboard from its queue, for the scheduler to favor that thread.
	void set_input_taken(std::function<void()> taken) { input_taken = std::move(taken); }
	// How a thread waiting for messages sleeps when every other thread waits too: until the time `until` allows for the other threads,
	// on their descriptors besides the display's, then `drain` takes back what woke it (see NativeThreads::idle_until).
	void set_idle_sources(std::function<std::chrono::steady_clock::time_point(std::chrono::steady_clock::time_point)> until,
		std::function<void(std::vector<pollfd> &)> descriptors, std::function<void()> drain)
	{
		idle_until = std::move(until);
		idle_descriptors = std::move(descriptors);
		idle_drain = std::move(drain);
	}
	// Blocks the calling guest thread until the condition holds while the others run (a message sent to another thread's window).
	// Waits, letting the other threads run, until ready answers true or, when given, the time comes.
	void set_block(std::function<void(std::function<bool()>, std::optional<std::chrono::steady_clock::time_point>)> block)
	{
		block_hook = [block = std::move(block)](std::function<bool()> ready, std::optional<std::chrono::steady_clock::time_point> wake) {
			block(desktop_condition(std::move(ready)), wake);
		};
	}
	// Wakes a guest thread whose wait for its messages, or for the answer to one it sent, may have ended: its queue changed, a window of
	// it needs painting, or its message was answered. Those waits look again only when told, or for input, timers and other processes.
	void set_tell(std::function<void(uint32_t)> tell)
	{
		tell_hook = std::move(tell);
		// A window that comes to need painting also ends what the guest answers alone for its thread's queue (see mark_quiet), from
		// whatever thread invalidated it.
		objects.invalidated = [this](uint32_t thread) {
			wake(thread);
			this->tell(thread);
		};
	}
	// Resolves the default menu of a window class (module, resource identifier) to a menu handle.
	// Guest global memory, for data that arrives from the host or from another process and for data that goes there. A movable block's
	// handle stays fixed while its bytes, which `data` finds, move; the size of what is not a block is UINT64_MAX.
	struct GlobalMemory {
		std::function<uint64_t(uint64_t)> allocate, data, size;
		std::function<bool(uint64_t)> release;
	};
	void set_global_memory(GlobalMemory memory) { global_memory = std::move(memory); }
	void set_clipboard_paths(ClipboardPaths paths) { clipboard_paths = std::move(paths); }
	void set_control_panel(ControlPanel panel);
	// The scaling context the program's manifest asks for, before the program runs.
	void start_process_context(std::optional<uint32_t> asked);
	static constexpr size_t process_context_at = 0x760;
	// After it, the context of a program aware of the system's resolution, which holds that resolution.
	static constexpr size_t system_context_at = 0x764;
	// The dots per inch every window is drawn at, zero where they are not all drawn at the same.
	static constexpr size_t window_dpi_at = 0x778;
	// The desktop's tray, which draws the menus the program opens for its icons there.
	void set_tray(TrayLink link) { tray = std::move(link); }
	// The picture of an icon, made smaller when a side has more pixels than `largest`.
	std::optional<IconBitmap> icon_picture(uint64_t icon, uint32_t largest) const;
	void set_menu_loader(std::function<uint64_t(uint64_t,uint64_t)> loader) { menu_loader = std::move(loader); }
	bool dispatch(std::string_view name);
	// Does what the call left for after the desktop lock, with the lock let go, before the call returns: unmapping the surfaces released
	// during the call (see release_surface) and writing the window directory other processes find windows in (see foreign_surface.h).
	void finish_call();
	// The served block where the screen context the guest's GetDC(NULL) takes is published (see the screen preludes), and the
	// offsets in it of the capability table, the context, and the word with the context below its state: 0 free, 1 taken, 2 changed.
	static constexpr size_t screen_caps = 0x400, screen_dc = 0x600, screen_dc_state = 0x608;
	void set_screen_block(uint64_t *block)
	{
		screen_block = reinterpret_cast<uint8_t *>(block);
		publish_process_context();
	}
	// A call the runtime serves with the published screen context as its first argument may change it: the guest's ReleaseDC then
	// leaves it to the runtime. Called before every served call, with its first argument.
	void screen_dc_use(std::string_view name, uint64_t first);
	// The same for a call served in the turn, whose first argument is read only when a context is published.
	void screen_dc_use(std::string_view name);
	// The window table the guest's window preludes read: a record of 256 bytes for each window, at its handle's low nine bits, and
	// the offsets in a record. The runtime brings the records of the windows it touched up to date before the guest runs again; a
	// window changed by a call stays touched until the outermost call in progress returns, as the call may change it after a callback.
	// The last eight bytes of a record hold the client area's origin on the screen.
	static constexpr size_t window_records=512, window_record=256, window_extra_bytes=72, window_context=232, window_owner=240, window_origin=248;
	// The focus window, published in the served block with the table: a flag, then the handle. The foreground window and the pointer's
	// screen position go beside it, under the same flag.
	static constexpr size_t focus_published=0x710, focus_window=0x718, foreground_window=0x798, cursor_position=0x7a0;
	void set_window_table(uint8_t *table);
	// The menu table the guest's menu preludes read: 1024 slots of 16 bytes (handle, block offset, item count) at the handle's low ten
	// bits, then the blocks: an item of 32 bytes each (type, state, identifier, text length, submenu, text offset) and their texts.
	static constexpr size_t menu_slots=1024, menu_blocks=0x4000, menu_area=512*1024;
	void set_menu_table(uint8_t *table);
	// The bitmap table GetObject reads for bitmaps: 1024 records of 48 bytes (handle, flags with 1 for a DIB section, BITMAP) at the
	// handle's low ten bits.
	static constexpr size_t bitmap_records=1024, bitmap_record=48;
	void set_bitmap_table(uint8_t *table);
	// GetSystemMetrics for indexes below 128, then GetSysColor for indexes below 64, as 32-bit values; both are fixed for the process.
	// At 1024 the accelerator tables: a count, then their handles.
	void set_system_table(uint8_t *table);
	static constexpr size_t keyboard_layout_at=0x300;
	// The device context attributes the guest sets and reads itself: a log of the contexts it changed (a count, then up to 64 handles),
	// then from 1024 the brushes of DesktopObjects::show_brush and from 4096 a slot of 32 bytes for each context at its handle's low ten bits (handle, text color, background color and mode,
	// text alignment). The runtime takes the log before it serves a call and writes the contexts it touched before the guest runs again.
	static constexpr size_t dc_slots=1024, dc_slot=32, dc_slots_at=4096, dc_table_size=dc_slots_at+dc_slots*dc_slot, brushes_at=1024;
	void set_dc_table(uint8_t *table);
	void apply_dc_log();
	// Whether the guest logged a change of a context that the runtime has not taken in yet.
	bool dc_logged() const { return dc_table && __atomic_load_n(reinterpret_cast<const uint32_t *>(dc_table), __ATOMIC_ACQUIRE) != 0; }
	// The screen's context the guest answers GetDC(NULL) with, 0 while none is published.
	uint64_t published_screen_dc() const;
	// Releases the guest answers itself and leaves for the runtime: a log page (a count, then from 16 up to 255 entries of a handle
	// and an operation) and the set of valid icons (a handle at each handle's low ten bits). The guest takes a handle out of its tables
	// as it logs it; the runtime carries the log out before it serves a call and does not publish logged handles again until then.
	static constexpr size_t deferred_entries=255, icon_slots=1024;
	void set_deferred_tables(uint8_t *log,uint8_t *icons);
	// The regions RectInRegion and GetRgnBox read: 256 records of 256 bytes at the handle's low eight bits (handle, rectangle count,
	// complexity, bounds, then up to 14 of the banded rectangles; a region with more carries a count above 14 and only its bounds).
	static constexpr size_t region_records=256, region_record=256, region_rectangles=14;
	void set_region_table(uint8_t *table);
	// The threads whose queue the guest may answer for as empty: 64 slots of 16 bytes at the thread id's low six bits, each the thread
	// id, the kinds of message its queue holds (QS_ flags) and the time stamp counter value until which GetInputState, GetQueueStatus and
	// PeekMessage return 0 without a call when the queue holds none they ask for. A poll that
	// found nothing at all sets it a moment ahead, no later than the next timer; any other call of the thread clears it, as it may post,
	// send or draw, and so does a message queued for it. Input arriving clears every slot (see watch_input).
	static constexpr size_t quiet_slots=64, quiet_slot=16;
	void set_quiet_table(uint8_t *table) { quiet_table=table; publish_hooks(); }
	// The page the key states GetKeyState answers from are published in, as the program reads them between its stops; from async_keys
	// on, the keys as they are now, for GetAsyncKeyState.
	static constexpr size_t async_keys=256;
	void set_key_table(uint8_t *table) { key_table=table; publish_keys(); }
	// After the slots, in the same page: the hook chain in calling order, a count (above hook_entries when it does not fit) and then
	// each hook's handle, kind and thread (0 for every thread), for CallNextHookEx to see in the guest that no hook follows.
	static constexpr size_t hook_table_at=quiet_slots*quiet_slot, hook_entries=64, hook_entry=16;
	void publish_hooks();
	void mark_quiet(uint32_t thread);
	// Input taken in by a host thread while no thread of the program reads it, as Windows' input thread does, and the descriptor it
	// arrives on (-1 without one): the key state moves, the messages wait in their threads' queues. A new screen size is left to the
	// threads' own polls (see the definition).
	void take_arriving_input();
	int input_descriptor() const { return presentation.descriptor ? presentation.descriptor() : -1; }
	// A PeekMessageW beside the turn, under the shared desktop lock: the calling thread's posted messages, its WM_QUIT and its windows'
	// WM_PAINT, while nothing of the whole desktop waits to be done first. None when something does (see the definition): the peek then
	// takes the lock whole and retrieve does it all.
	std::optional<uint64_t> peek_shared(std::span<const uint64_t> arguments,
		const std::function<void(uint64_t,std::span<const uint8_t>)> &write);
	void wake(uint32_t thread)
	{
		if (!quiet_table) return;
		auto *slot=quiet_table+(thread%quiet_slots)*quiet_slot;
		uint32_t occupant=0;
		std::memcpy(&occupant,slot,4);
		if (occupant==thread) __atomic_store_n(reinterpret_cast<uint64_t *>(slot+8),uint64_t(0),__ATOMIC_RELEASE);
	}
	void queue_changed(uint32_t thread,uint32_t kinds) { queues[thread].changed|=kinds; wake(thread); tell(thread); }
	// A thread that clears the quiet table whenever the display has events the runtime has not read, until it closes.
	void watch_input();
	bool input_watched=false;
	void take_deferred(const std::function<void(uint32_t,uint64_t)> &apply);
	// In the served block: bit 0 when the flags are published, bit 1 while a message filter hook is installed; then the desktop window.
	static constexpr size_t loop_flags=0x738, desktop_handle=0x740;
	// Counts the changes to the tables the guest reads, in the served block: odd while one is being made. The threads of a guest that
	// run while the runtime serves another read a table only between two looks at an even count that did not change.
	static constexpr size_t table_version=0x7b0;
	void publish_windows();
	// Writes the record of one window a call under the shared desktop lock changed (see DesktopLock), as publish_windows writes it,
	// while calls on other windows go on.
	void publish_window_alone(uint64_t handle);
	// The same for a device context such a call took or released.
	void publish_dc_alone(uint64_t handle);
	// Whether the guest logged drawing for the runtime to carry out, which it does without a call.
	bool drawing_logged() const
	{
		return deferred_log && __atomic_load_n(reinterpret_cast<const uint32_t *>(deferred_log), __ATOMIC_ACQUIRE) != 0;
	}
	void api_entered() { ++api_depth; }
	void api_left();
	// user32 entry points that follow the shared registry conventions; every handler runs on the calling guest thread.
	void register_api(ApiRegistry &registry);
	// PostMessage for the runtime's own work, such as the network events of WSAAsyncSelect; false when there is no such window or its
	// queue is full. The caller holds the desktop lock.
	bool post_message(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam);
	// Drawing marks the surface dirty; the next message retrieval presents it, so a burst of primitives costs one frame.
	void drawing(uint64_t window, const DesktopRect *area = nullptr);
	void present_drawn(uint64_t window);
	void flush_dirty(bool force = false);
	// Shows waiting frames on the calling thread. Returns when to look again, as often as message retrieval looks.
	std::chrono::steady_clock::time_point present_frames();
	// Whether a message, paint request or due timer waits for the guest; host input is delivered to the windows on the way, so this
	// runs only inside a call of the guest thread.
	bool input_ready();
	// Queue categories in the high word, new categories in the low word; safe in a waiting thread's condition.
	uint32_t queue_status(uint32_t thread,uint32_t mask,bool clear);
	// What queue_status answers from the queue as it is, without taking input in or posting timers first.
	uint32_t status_bits(uint32_t thread,uint32_t mask,bool clear);
	// Sets the thread's quiet slot (see set_quiet_table) for a queue holding the kinds `holds`.
	void quiet_until(uint32_t thread,uint32_t holds);
	// The peeks under the shared desktop lock take turns with this over the queue and the threads' status and paint cursor; everything
	// else changes those only under the whole lock.
	std::mutex queue_turn;
	void dump_windows();
	void shutdown();

private:
	// Takes in the screens the host has; `redraw` where something else about them changed.
	void refresh_screen(bool redraw=false);
	// Draws at the resolution the awareness of the process asks for.
	void take_resolution();
	// The host moved a window to the monitor whose corner is given.
	void follow_monitor(uint64_t window,int32_t x,int32_t y);
	// The dots per inch a window is drawn at, and the sizes of the parts of its frame, which only follow where the program lets them.
	uint32_t window_dpi(const DesktopWindow &window) const;
	DesktopMetrics metrics_of(const DesktopWindow &window) const;
	// Draws a top-level window at another resolution and tells it, with the place it had better take.
	void rescale_window(uint64_t handle,uint32_t dpi,DesktopRect place);
	// Does so when the window lies on a monitor of another resolution now. `foreign` leaves it to the window's thread.
	void follow_resolution(uint64_t handle,bool foreign);
	// The window whose resolution changes: where it goes meanwhile is its answer.
	uint64_t rescaling=0;
	std::vector<DesktopMonitor> other_screens() const;
	// The dots per inch of the primary output for a program that draws for each output, else 0.
	uint32_t primary_resolution() const;
	bool other_screens_changed() const;
	NativeProcess &process;
	NativeEnvironment &environment;
	DesktopObjects &objects;
	std::function<NativeResult(uint64_t,std::span<const uint64_t>)> invoke;
	DesktopPresentation presentation;
	std::function<void(uint64_t)> surface_cleanup;
	// Root windows that have a host window now.
	std::set<uint64_t> host_windows;
	// Top-level windows shown inside a window of another program on the host (RavenEmbedWindow).
	std::set<uint64_t> embedded;
	void remove_host_window(uint64_t handle);
	// A pen as one of its messages found it, on the screen, and all that a message stands for, the newest last (pen_input.cpp).
	struct PenSample {
		PenState state;
		uint32_t id=0,frame=0,flags=0,change=0,time=0,keys=0,button=0;
		uint64_t counter=0,target=0;
		double x=0,y=0;
	};
	using PenTrail=std::vector<PenSample>;
	struct Message {
		uint64_t window, wparam, lparam;
		uint32_t message, time;
		int32_t x=0,y=0;
		uint32_t character=0;
		// The guest thread whose queue holds the message; zero for one any thread may take.
		uint32_t thread=0;
		uint32_t kinds=0x108;
		// What GetMessageExtraInfo answers once the message was retrieved.
		uint64_t extra=0;
		std::shared_ptr<PenTrail> pen{};
	};
	// The posted messages of every guest thread, each marked with the thread that owns it; HWNDs and drawing resources stay in
	// DesktopObjects.
	std::deque<Message> messages;
	// Queues a message for the thread that owns its window (the calling thread for a message to no window).
	void queue(Message message,uint32_t kinds=0x108);
	void queue_wheel(const Message &message);
	struct QueueState {
		uint32_t current=0,changed=0;
		// The windows directory as the thread was last told of another process's messages in it (queue_status).
		uint64_t foreign_stamp=UINT64_MAX;
		std::map<uint64_t,uint64_t> paints;
	};
	std::map<uint32_t,QueueState> queues;
	uint32_t owner(uint64_t window) const;
	bool queued_for(uint32_t thread) const;
	// A message sent to a window of another thread waits here until that thread retrieves messages; the sender waits for the result.
	// A message sent with SendMessageCallbackW names its callback; once answered, an item marked as the answer brings the result back to
	// the sender's thread, which runs the callback when it next looks at its messages.
	struct SentMessage { uint64_t window; uint32_t message; uint64_t wparam, lparam, result=0; uint32_t thread; bool taken=false, done=false, activation=false;
		uint32_t from=0; uint64_t callback=0, data=0; bool answer=false; uint64_t release=0; bool replied=false; };
	std::deque<std::shared_ptr<SentMessage>> sent;
	// Runs the messages other threads sent to windows of the calling thread.
	void serve_sent();
public:
	// A thread ended: the messages sent to its windows that it never took are answered with 0, as Windows releases their senders.
	void thread_ended(uint32_t thread);
private:
	bool sent_for(uint32_t thread) const;
	std::function<void(std::function<bool()>, std::optional<std::chrono::steady_clock::time_point>)> block_hook;
	std::function<void(uint32_t)> tell_hook;
	void tell(uint32_t thread) { if (tell_hook && thread) tell_hook(thread); }
	// A window of the calling thread that needs painting, under the filter window when one is given.
	uint64_t invalid_owned(uint64_t filter,uint32_t thread=0) const;
	// The window the last WM_PAINT went to; the next search for one starts after it.
	uint64_t paint_cursor=0;
	// Device contexts over windows of other processes, and the frames other processes drew into this process's windows.
	struct ForeignTarget { std::shared_ptr<ForeignSurface> surface; uint64_t bitmap=0; };
	std::map<uint64_t,ForeignTarget> foreign_targets;
	uint64_t foreign_dc(uint64_t window);
	ForeignWindowTraits window_traits(const DesktopWindow &window) const;
	// Tells the other processes of the prefix what they may ask of a window: styles, parent, visibility, class and title.
	void publish_traits(uint64_t window);
	// A window of another process of the prefix in `parent` (0 for a top-level one) with this class (any when empty) and, when asked, this
	// title; 0 when none.
	uint64_t foreign_child(uint64_t parent, const std::u16string &class_name, bool titled, const std::u16string &title) const;
	std::map<uint64_t,uint32_t> foreign_frames;
	struct MenuPopup {
		uint64_t handle,menu,parent;
		int32_t x,y,width,height;
		std::vector<DesktopRect> items;
		std::optional<size_t> highlight;
		std::vector<uint8_t> pixels;
		uint32_t dpi=96;
	};
	// Windows of one process inside, or owned by, a window of another (guest_windows.cpp). In the guest's process: the windows of other
	// processes that hold its own, with what they were last told, and the popups they show for it.
	struct GuestPlace {
		uint64_t window=0;
		DesktopRect place{};
		bool operator==(const GuestPlace &) const=default;
	};
	struct Holder { std::vector<GuestPlace> told; std::shared_ptr<ForeignSurface> surface; };
	std::map<uint64_t,Holder> holders;
	struct LentPopup { std::shared_ptr<ForeignSurface> surface; uint64_t holder=0; DesktopRect place{}; bool clear=false; };
	std::map<uint64_t,LentPopup> lent_popups;
	// The drop-down menus of a guest, which the holder shows as it does its popups, and the holder of each.
	std::map<uint64_t,LentPopup> lent_menus;
	// The windows whose pixels carry their own alpha, as UpdateLayeredWindow gives them.
	std::set<uint64_t> clear_windows;
	// The guests whose holder was destroyed, for their threads to destroy.
	std::set<uint64_t> ended_guests;
	// The holder the pointer is over a guest of, what it was told of the pointer's shape, and of the guest that captured the pointer.
	uint64_t pointer_holder=0,told_capture=0,capture_holder=0;
	std::vector<uint8_t> told_cursor;
	// In the holder's process: the guests shown, inside the client area of `holder` or as popups at their place on the screen; what each
	// process drew over a holder, and where it was last told the holder is.
	// A drop-down menu is no window: its key here holds its process and its number there, `menu` is the guest it belongs to, which gets its
	// events, and it opens on the surface of `parent`.
	struct Guest { uint64_t holder; uint32_t process; DesktopRect place; bool popup=false; uint32_t seen=0; uint64_t menu=0,parent=0; bool recorded=false; };
	std::map<uint64_t,Guest> guests;
	struct GuestDrawing { uint32_t seen=0; DesktopRect told{}; bool shown=false; };
	std::map<std::pair<uint64_t,uint32_t>,GuestDrawing> guest_drawings;
	// The guests under the pointer, holding its buttons, that captured it, and that have the keyboard in the host window `guest_focus_root`.
	uint64_t guest_pointer=0,guest_pressed=0,guest_capture=0,guest_focus=0,guest_focus_root=0;
	uint32_t guest_buttons=0;
	// Where on the screen a process composes text in its guest, as it said last.
	struct GuestText { uint32_t process=0; std::array<int32_t,4> area{}; };
	std::optional<GuestText> guest_text;
	std::string host_keymap;
	std::optional<DesktopEvent> host_modifiers;
	std::chrono::steady_clock::time_point guests_checked{};
	// A window of this process, not one of another that stands in here.
	const DesktopWindow *own_window(uint64_t handle) const;
	uint64_t outer_root(uint64_t handle) const;
	// IsChild, for a window of another process too.
	bool inside_window(uint64_t parent,uint64_t handle) const;
	// Makes a window of another process stand in here, when there is one; false when there is no such window.
	bool stand_in_for(uint64_t handle);
	void drop_stand_in(uint64_t handle);
	void place_stand_in(uint64_t handle,const DesktopRect &place,bool shown);
	void present_stand_in(uint64_t handle);
	bool lend_frame(uint64_t handle,std::shared_ptr<ForeignSurface> &surface,uint32_t width,uint32_t height,std::span<const uint8_t> pixels,
		std::optional<DesktopRect> part);
	void present_guest_popup(uint64_t handle,uint64_t holder,const DesktopBitmap &bitmap,std::span<const uint8_t> pixels);
	void hide_guest_popup(uint64_t handle);
	// The holder that shows a menu opening on this window or on this menu; 0 where the menu is shown by this process.
	uint64_t menu_on_holder(uint64_t parent) const;
	// False for a menu, or the number of one, that no holder shows.
	bool lend_menu(const MenuPopup &popup);
	bool take_back_menu(uint64_t handle);
	void take_menu(uint64_t holder,uint32_t process_id,const std::vector<uint8_t> &data);
	void drop_guest_menus(uint64_t holder,uint32_t process_id);
	// The menu of a guest opened last, 0 with none open.
	uint64_t open_guest_menu() const;
	void tell_places(uint64_t handle,Holder &holder);
	bool tell_guest(uint64_t window,uint64_t news,const std::vector<uint8_t> &data);
	void tell_focus(uint64_t handle);
	void tell_cursor(uint32_t shape,const CursorPicture *picture);
	uint64_t guest_of(uint64_t handle) const;
	uint64_t holder_of(uint64_t guest) const;
	bool guest_keyboard(const DesktopEvent &event);
	void take_guest_event(uint64_t guest,const std::vector<uint8_t> &data);
	void lay_guest(uint64_t holder,const DesktopRect &place,const uint8_t *pixels,uint32_t width,uint32_t height);
	void import_guest_frames(bool poll);
	void take_places(uint64_t holder,uint32_t process_id,const std::vector<uint8_t> &data);
	void take_popup(uint64_t holder,uint32_t process_id,const std::vector<uint8_t> &data);
	void take_guest_cursor(uint32_t process_id,const std::vector<uint8_t> &data);
	void forget_guest(uint64_t handle);
	void drop_guests(uint64_t holder,uint32_t process_id);
	void end_guests(uint64_t holder);
	// Whether a message is one the processes send each other about guests, and what becomes of one sent or posted.
	static bool guest_question(uint32_t message);
	uint64_t answer_guest(uint64_t window,uint64_t news,uint64_t value);
	bool place_foreign(uint64_t handle,const DesktopRect &outer,uint64_t after,uint32_t flags);
	bool show_foreign(uint64_t handle,uint32_t command);
	uint64_t adopt_foreign(uint64_t handle,uint64_t parent);
	std::optional<DesktopRect> guest_place(uint64_t handle) const;
	// SetParent of a window of this process: the parent it had; throws the error it fails with.
	uint64_t set_parent(uint64_t handle,uint64_t parent);
	void take_guest_news(uint64_t window,uint64_t news,uint64_t sender,const std::vector<uint8_t> &data);
	void tend_guests();
	void tend_holders(bool look);
	// Windows of the calling thread whose holder is gone: they are destroyed as the thread reads its messages, in the turn, since their
	// procedures hear of it.
	bool guests_ended() const;
	void destroy_ended_guests();
	void trace_focus(const char *what,uint64_t window) const;
	void focus_guest(uint64_t holder,uint64_t guest);
	void tell_guest_text(uint64_t holder,const std::optional<TextPlace> &place,bool restart);
	void take_guest_text(uint32_t process_id,const std::vector<uint8_t> &data);
	// Where the guest with the keyboard composes text, in the frame of its holder's root.
	std::optional<TextPlace> guest_text_place() const;
	void give_guest_keyboard();
	void leave_guest_keyboard();
	void type_guest_key(uint32_t vk,uint32_t scan,uint32_t flags);
	bool guest_key(const DesktopEvent &event);
	bool guest_event(const DesktopEvent &event);
	uint64_t guest_at(uint64_t root,int32_t x,int32_t y);
	void send_guest_event(uint64_t guest,const DesktopEvent &event);
	// Windows that received a frame from another process with something other than black on it.
	std::set<uint64_t> foreign_content;
	// Since when each window has been receiving frames of plain black.
	std::map<uint64_t,std::chrono::steady_clock::time_point> foreign_black;
	std::chrono::steady_clock::time_point foreign_checked{};
	uint64_t foreign_stamp=UINT64_MAX;
	// The windows directory as it was when messages other processes posted were last taken in.
	uint64_t posts_stamp=UINT64_MAX,sends_stamp=UINT64_MAX,waiting_stamp=UINT64_MAX;
	// The windows of this process other processes sent (0x40) or posted (0x108) messages to that wait to be taken, as last read.
	std::vector<std::pair<uint64_t,uint32_t>> foreign_waiting;
	// The kinds of message (0x40 sent, 0x108 posted) other processes left for the thread's windows that wait to be taken.
	uint32_t foreign_kinds(uint32_t thread);
	void import_foreign_posts();
	// The top-level windows of the other processes of the prefix, which a broadcast reaches too.
	static std::vector<uint64_t> foreign_top_level_windows();
	// HWND_BROADCAST, in either width, or -1, which programs also use.
	static bool to_every_window(uint64_t window) { return window==0xffff || window==0xffffffffU || window==UINT64_MAX; }
	// Sends a message to every top-level window, waiting for each window of another process no longer than `timeout`; the last answer.
	uint64_t send_to_all(uint32_t message,uint64_t wparam,uint64_t lparam,std::chrono::milliseconds timeout);
	// The global memory a DDE message carries: the bytes that go to another process with it, and the message made whole again there.
	std::vector<uint8_t> pack_dde(uint32_t message,uint64_t &lparam);
	uint64_t unpack_dde(uint32_t message,uint64_t lparam,const std::vector<uint8_t> &data);
	// The memory of commands that came from other processes, by its handle here, with the handle the sender knows it by.
	std::map<uint64_t,uint64_t> dde_commands;
	void answer_foreign_sends();
	// A message to a window of another process: the owner's answer, or nothing when it gave none in time.
	std::optional<uint64_t> send_foreign(uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam,std::chrono::milliseconds timeout);
	void import_foreign_frames();
	void lay_foreign_frame(uint64_t handle,std::chrono::steady_clock::time_point now);
	// Lays the last frames other processes drew in the windows under `root` over it again.
	void lay_foreign_again(uint64_t root);
	// What flush_dirty shows, without the focus change it settles first.
	void present_dirty(bool force = false);
	// When to look again for frames of other processes: at `limit`, or 8 ms after the last look while one draws into a window.
	std::chrono::steady_clock::time_point foreign_look(std::chrono::steady_clock::time_point limit) const;
	uint8_t *screen_block=nullptr;
	// A table entry handed out while calls were in progress, with the depth of the outermost of them: it is compared again before the
	// guest runs until that call returns, as the call may change it through a pointer it took before a callback.
	template<class T> struct WatchedItem { uint64_t first; const T *second; unsigned depth; };
	// What each top-level window's frame was last drawn from (see paint_nonclient).
	std::map<uint64_t,std::u16string> painted_frames;
	uint8_t *window_table=nullptr;
	unsigned api_depth=0;
	// Whether what is written now is watched (see WatchedItem): not when written for a call that just returned.
	bool watching=true;
	void publish_window_record(uint64_t handle,const DesktopWindow *window);
	uint8_t *menu_table=nullptr;
	size_t menu_used=menu_blocks;
	// Where each menu's block was written and how much room it has there.
	std::map<uint64_t,std::pair<uint32_t,size_t>> menu_capacity;
	void publish_menu(uint64_t handle,const DesktopMenu *menu);
	bool menu_matches(uint64_t handle,const DesktopMenu &menu) const;
	void publish_menus();
	uint8_t *bitmap_table=nullptr;
	uint8_t *system_table=nullptr;
	uint8_t *dc_table=nullptr;
	// One writer at a time for the records the calls under the shared desktop lock publish (see publish_window_alone).
	std::mutex publishing_alone;
	uint8_t *deferred_log=nullptr,*icon_table=nullptr;
	std::vector<uint64_t> deferred_pending;
	bool deferred(uint64_t handle) const { return std::find(deferred_pending.begin(),deferred_pending.end(),handle)!=deferred_pending.end(); }
	void publish_icons();
	uint8_t *region_table=nullptr;
	uint8_t *quiet_table=nullptr;
	// The time stamp counter and the clock when the desktop of the process was made, which mark_quiet takes its rate against.
	const uint64_t made_ticks=__rdtsc();
	const std::chrono::steady_clock::time_point made_time=std::chrono::steady_clock::now();
	uint8_t *key_table=nullptr;
	void publish_keys() { if (key_table && std::memcmp(key_table,vk_state.data(),vk_state.size())) std::memcpy(key_table,vk_state.data(),vk_state.size()); publish_async_keys(); }
	// The keys as they are now, which GetAsyncKeyState answers from: published as input arrives, since a program that only polls them
	// may never stop for anything else.
	void publish_async_keys() { if (key_table && std::memcmp(key_table+async_keys,vk_async.data(),vk_async.size())) std::memcpy(key_table+async_keys,vk_async.data(),vk_async.size()); }
	void publish_region(uint64_t handle);
	void publish_regions();
	// The accelerator tables, the loop flags, the desktop and focus windows.
	void publish_words();
	uint64_t published_accelerators=UINT64_MAX;
	std::vector<WatchedItem<DesktopDC>> watched_dcs;
	void publish_dc(uint64_t handle,const DesktopDC *dc);
	void publish_dcs();
	std::vector<WatchedItem<DesktopBitmap>> watched_bitmaps;
	void publish_bitmap(uint64_t handle,const DesktopBitmap *bitmap,bool touched);
	void publish_bitmaps();
	std::vector<WatchedItem<DesktopWindow>> watched;
	// Publishes a free screen context over the desktop window when none is published.
	void publish_screen_dc(uint64_t desktop);
	uint64_t *screen_state() const { return reinterpret_cast<uint64_t *>(screen_block+screen_dc_state); }
	// Moves the published context from one state to another; false when it is in another state, or no longer the published one.
	bool move_screen_dc(uint64_t handle, uint64_t from, uint64_t to) const;
	// Withdraws the published context when the runtime releases it; false for any other context.
	bool withdraw_screen_dc(uint64_t handle);
	// Host input collected while threads waited, delivered by the next input_ready.
	std::deque<DesktopEvent> pending_events;
	void deliver_pending();
	// The thread a host event is for, whether any waits for a thread, and the taking in of what the host has.
	uint32_t input_thread(const DesktopEvent &event) const;
	bool pending_for(uint32_t thread) const;
	void collect_input(std::chrono::milliseconds budget);
	// PostQuitMessage codes by thread.
	std::map<uint32_t,uint32_t> quits;
	// The time and cursor position of the message each thread last took from its queue, which GetMessageTime and GetMessagePos answer.
	struct Retrieved { uint32_t time=0; int32_t x=0,y=0; };
	std::map<uint32_t,Retrieved> retrieved;
	std::set<uint64_t> dirty_roots;
	// What is known of a dirty root's changes: a rectangle of its surface that holds them all, while every drawing since its last frame
	// said where it could reach, or the root among those something changed without saying where. The rectangle of the frame being
	// presented, when it has one, and the frames of the windows whose frame shows through their client area, as they were presented.
	std::map<uint64_t, DesktopRect> dirty_areas;
	std::set<uint64_t> dirty_whole;
	std::optional<DesktopRect> presenting;
	std::map<uint64_t, std::vector<uint8_t>> glazed_frames;
	bool dumped=false;
	std::chrono::steady_clock::time_point started=std::chrono::steady_clock::now();
	std::chrono::steady_clock::time_point deadline;
	// The scheduler looks at a waiting thread's condition from the thread that holds the runtime, or from the waiting thread itself, after
	// it gave the desktop lock up, while calls beside the runtime change the desktop under the lock shared: a condition takes it again.
	static std::function<bool()> desktop_condition(std::function<bool()> ready);
	std::function<void(std::function<bool()>,std::chrono::steady_clock::time_point)> message_wait;
	std::function<void()> input_taken;
	std::function<std::chrono::steady_clock::time_point(std::chrono::steady_clock::time_point)> idle_until;
	std::function<void(std::vector<pollfd> &)> idle_descriptors;
	std::function<void()> idle_drain;
	// Sleeps until the display, another thread or the next timer, caret blink or scroll repeat needs this thread.
	void wait_idle(std::chrono::steady_clock::time_point deadline);
	std::function<uint64_t(uint64_t,uint64_t)> menu_loader;
	std::map<std::u16string,uint64_t> menu_names;
	uint32_t mouse_buttons=0;
	int32_t cursor_x=0,cursor_y=0;
	// The pointer left every window of this program for another program's.
	bool pointer_away=false;
	uint64_t focus=0,active=0;
	bool activating=false,has_queued_activation=false;
	uint64_t queued_activation=0;
	int focusing=0;
	bool keep_host_window=false;
	// A top-level window's surface released while it is resized, kept for the new size when it fits: making a surface maps fresh pages
	// into both processes.
	// client: where the client area lay in the pixels.
	struct SpareSurface { std::shared_ptr<SharedPixels> pixels; uint64_t address=0; size_t size=0; uint32_t width=0,height=0; DesktopRect client{}; };
	std::map<uint64_t,SpareSurface> spare_surfaces;
	bool resizing=false;
	// Windows that SetWindowPos is placing: their WM_MOVE and WM_SIZE come from the default answer to WM_WINDOWPOSCHANGED instead.
	std::set<uint64_t> placing;
	void drop_spare_surface(uint64_t handle);
	// The surfaces' pixels released under the desktop lock and not yet unmapped: unmapping a window's pixels takes far longer than
	// releasing its records, and every thread that draws or changes a window of its own would wait for it.
	std::vector<uint64_t> released_surfaces;
	// The window directory's files written or removed under the whole desktop lock, in order: they reach the disk, which every thread
	// that draws or changes a window of its own would wait for. A call that finishes takes the order before it lets the lock go, so the
	// files of a window made by one call and destroyed by a later one are written in that order.
	std::vector<std::function<void()>> directory_work;
	std::mutex directory_order;
	void directory(std::function<void()> work);
	bool dispatch_call(std::string_view name);
	// The compositor took the keyboard from the program's windows; applied once no window of the program receives it right after.
	bool focus_leaving=false;
	std::chrono::steady_clock::time_point focus_left{};
	void settle_focus_leave(bool now);
	// The windows whose surface was handed to a graphics driver, by the root they were last placed in, so that a frame moving or
	// resizing a client area, or showing or hiding a window, takes the surface along.
	std::map<uint64_t,uint64_t> hosted_windows;
	// Whether a window of the root carries a driver's surface: its host window must survive a resize.
	bool hosts_surface(uint64_t root) const;
	std::optional<HostSurface> place_hosted(uint64_t window);
	void place_host_surface(uint64_t root);
	// Child windows shown over the driver's surfaces of their root (see DesktopPresentation::overlay), with that root.
	std::map<uint64_t,uint64_t> overlay_windows;
	void place_overlays(uint64_t root,const DesktopBitmap &bitmap,std::span<const uint8_t> pixels);
	// Whether nothing has been drawn into the window's client area yet: its surface still holds only zeros or what erasing it left,
	// or there is none.
	bool blank_client(uint64_t handle) const;
	// The pixel a top-level window's surface holds where nothing was drawn yet (see surface_dc).
	uint32_t unpainted_pixel(const DesktopWindow &window) const;
	KeyboardMap keyboard_map;
	// What programs learn of the layout (keyboard_api.cpp).
	uint64_t keyboard_layout() const;
	void publish_keyboard_layout();
	void keyboard_layout_changed(uint32_t before);
	void register_keyboard_layouts(ApiRegistry &registry);
	std::array<bool,256> key_down{};
	// The key each held key went down as, so its release matches its press after a keymap change.
	std::array<KeyboardKey,256> key_pressed{};
	// The keys as the host reports them, kept as each event arrives, before any thread reads it, as Windows keeps the state
	// GetAsyncKeyState answers: with a keymap of their own, since the one above reads the events still queued with the layout they came
	// after.
	KeyboardMap arrival_map;
	std::array<bool,256> arrival_down{};
	std::array<KeyboardKey,256> arrival_pressed{};
	void note_arrival(const DesktopEvent &event);
	void arrival_key(uint32_t code,bool pressed);
	void deliver_key(const KeyboardKey &key,bool pressed,bool previous);
	// SendInput: keys and the mouse typed by the program (send_input.cpp).
	void register_input_api(ApiRegistry &registry);
	void register_pointer_api(ApiRegistry &registry);
	void write_pointer_info(ApiCall &call,uint64_t address);
	void write_pen_info(ApiCall &call,uint64_t address,const PenSample &sample,size_t history,bool whole);
	void write_pen_history(ApiCall &call,uint64_t address,const PenTrail &trail,size_t count,bool whole);
	std::shared_ptr<PenTrail> pen_trail(uint32_t id) const;
	size_t tablet_of(ApiCall &call) const;
	void register_pen_api(ApiRegistry &registry);
	void register_tablet_api(ApiRegistry &registry);
	void register_wintab_api(ApiRegistry &registry);
	void type_key(uint32_t vk,uint32_t scan,uint32_t flags);
	void type_mouse(int32_t dx,int32_t dy,uint32_t data,uint32_t flags);
	void type_pointer(DesktopEventKind kind,uint32_t message,uint64_t wparam);
	// The pen (pen_input.cpp): how it is, the window it is over, and the one its tip came down on, which hears of it until it goes up.
	struct Pen {
		PenState state;
		uint32_t id=1,frame=0,button=0;
		double x=0,y=0;
		uint64_t over=0,held=0,hit=1;
		// The press was one the window did not want to hear of, or one the program left to the default procedure.
		bool eaten=false,left_to_mouse=false;
	} pen;
	uint32_t arrival_pen_button=0;
	// The contexts of Wintab, the one on top first, and the samples of the pens each of them got (tablet_packets.cpp).
	struct TabletContext {
		uint32_t id=0,base=0,flags=0,cursor=0,tablet=0;
		uint64_t window=0;
		// The pen is near, as its window was told.
		bool reached=false;
	};
	std::vector<TabletContext> tablet_contexts;
	std::deque<std::pair<uint32_t,RavenTabletSample>> tablet_samples;
	RavenTabletSample tablet_last{};
	uint32_t tablet_serial=0;
	uint32_t tablet_index(uint32_t number) const;
	void pen_packet(const DesktopEvent &event,const PenState &before);
	// The newest message of the pen, and the last one each thread retrieved.
	std::shared_ptr<PenTrail> pen_last;
	std::map<uint32_t,std::shared_ptr<PenTrail>> pen_read;
	void note_pen(const PenState &state);
	void receive_pen(const DesktopEvent &event);
	void place_pen(const DesktopEvent &event,const PenState &before);
	bool pen_as_mouse(const DesktopEvent &event,bool tip_moved);
	std::shared_ptr<PenTrail> pen_sample(uint32_t flags,uint32_t change);
	void queue_pen(uint32_t message,uint32_t flags,uint32_t change);
	void pen_over(uint64_t window,bool arrives);
	void aim_pen(uint64_t root,bool arrives);
	void press_with_pen();
	bool pen_makes_mouse(uint32_t message,uint32_t id);
	bool pen_for_mouse_loop(uint64_t window,uint32_t minimum,uint32_t maximum,bool look_only);
	// Set while a host thread takes arriving input in, which leaves the screen as it is (see take_arriving_input).
	bool taking_arrivals=false;
	std::optional<Message> key_translation;
	void activate(uint64_t window);
	// Asks a window that a button was pressed on whether it becomes active (WM_MOUSEACTIVATE), and whether the press still reaches it.
	bool press_reaches(uint64_t window,uint16_t hit,uint32_t message);
	// A press is activating a window, which WM_ACTIVATE tells.
	bool pressing=false;
	void stack_window(uint64_t window,uint64_t after);
	bool owned_by(uint64_t window,uint64_t owner) const;
	uint64_t set_focus(uint64_t window);
	void receive(const DesktopEvent &event);
	// Takes the input the host has for the program: this thread's windows receive theirs, the rest waits for the threads that own them.
	void take_input();
	// Input that arrives while a pointer event is being placed in the queue (the program runs during its hit test, cursor request and
	// parent notifications and may pump): it is taken in after the event, so the program sees the input in the order it happened.
	bool placing_pointer=false;
	// A tool window shown as a popup of its owner is moved by the program's side, as the compositor moves only toplevels: the window
	// whose caption is being dragged, where the pointer started and where the window was then.
	struct FrameDrag { uint64_t window=0; int32_t start_x=0,start_y=0; DesktopRect origin{}; } frame_drag;
	// The last press in a client area, which the next press of the same button may turn into a double click.
	struct LastPress { uint64_t window=0; uint32_t message=0,time=0; int32_t x=0,y=0; } last_press;
	bool full_screen(const DesktopWindow &window) const;
	// True when the window appears as a popup of its owner's host window rather than as a host window of its own.
	bool shown_on_owner(const DesktopWindow &window) const;
	// The root whose host window shows a window placed by the program: its owner's, or the one a child moved to the desktop came from.
	uint64_t host_owner(const DesktopWindow &window) const;
	void place_pointer(const DesktopEvent &event,uint32_t message,uint32_t buttons,int64_t x,int64_t y);
	void release_held_input();
	std::deque<DesktopEvent> held_input;
	// `beside` writes the message for a PeekMessage served beside the turn (see register_api), which leaves to the turn whatever would run
	// a procedure of the guest.
	uint64_t retrieve(std::span<const uint64_t> arguments,bool blocking,
		const std::function<void(uint64_t,std::span<const uint8_t>)> *beside=nullptr);
	void post(uint64_t window,uint32_t message,uint64_t wparam,uint64_t lparam);
	uint64_t surface_dc(uint64_t window);
	// Makes the pixels of a top-level window's first surface with the desktop lock let go, for surface_dc to take as a spare: making and
	// mapping them takes far longer than anything else a first GetDC or BeginPaint does, and every other thread would wait for it.
	void prepare_surface(uint64_t window);
	bool tree_dispatch(std::string_view name);
	// Classic frame geometry in window-relative coordinates, derived from AdjustWindowRectEx rules.
	struct FrameLayout {
		int32_t border, caption_height, menu_height;
		bool edge;
		DesktopRect caption, menu_bar, close, maximize, minimize, icon;
	};
	FrameLayout frame_layout(const DesktopWindow &window) const;
	std::vector<DesktopRect> menu_bar_items(const DesktopWindow &window);
	void paint_nonclient(uint64_t window);
	// The menu bar as the program sizes and draws it (menu_bar.cpp).
	int32_t menu_bar_height(const DesktopWindow &window) const;
	template <typename Messages> void with_menu_bar(uint64_t handle,const Messages &messages);
	void measure_menu_bar(uint64_t handle);
	void draw_menu_bar(uint64_t handle);
	void default_menu_bar(uint64_t handle,uint32_t message);
	void paint_menu_item(uint64_t handle,const DesktopWindow &window,paint::Canvas &canvas,size_t index,const DesktopRect &rect);
	// The window whose bar the program drew itself and the item it is drawing, or whether it left the bar to the default procedure.
	struct DrawnBar {
		uint64_t window=0;
		size_t item=0;
		bool by_default=false;
	} drawn_bar;
	void paint_modern_frame(uint64_t handle,const DesktopWindow &window,const FrameLayout &layout,paint::Canvas &canvas,bool is_active,int32_t width,
		int32_t height);
	// The surface color of the Windows 11 caption, which also fills the frame a program extends into its client area.
	uint32_t caption_color(const DesktopWindow &window,bool is_active) const;
	void paint_caption_buttons(uint64_t handle,const DesktopWindow &window,const FrameLayout &layout,paint::Canvas &canvas,bool is_active);
	uint64_t nonclient_hit(const DesktopWindow &window,int32_t x,int32_t y) const;
	// Menu bar item currently shown as pressed, and the window that owns it.
	std::optional<size_t> open_menu_item;
	uint64_t open_menu_window=0;
	uint64_t pressed_frame_hit=0,pressed_frame_window=0;
	// The caption button under the pointer, which the Windows 11 frame lights up.
	uint64_t hovered_frame_hit=0,hovered_frame_window=0;
	void hover_frame(uint64_t window,uint64_t hit);
	// Open drop-downs, outermost first; handles live in their own range so they never collide with window handles.
	std::vector<MenuPopup> popups;
	uint64_t next_popup=0x7b000000;
	bool menu_active() const { return open_menu_item.has_value() || !popups.empty(); }
	bool menu_event(const DesktopEvent &event);
	void menu_typed(const KeyboardKey &key);
	void menu_right();
	void menu_left();
	void menu_letter(size_t level,uint32_t letter);
	std::optional<size_t> menu_bar_mnemonic(uint64_t window,uint32_t letter) const;
	void menu_open_bar(uint64_t window,size_t index);
	// The menu bar taken by the keyboard: an item is highlighted and nothing dropped down yet.
	void menu_enter_bar(uint64_t window);
	void menu_bar_highlight(size_t index);
	void menu_bar_typed(const KeyboardKey &key);
	void menu_open_popup(uint64_t menu,uint64_t parent,int32_t x,int32_t y);
	void menu_render(MenuPopup &popup);
	void menu_show_popup(const MenuPopup &popup);
	void menu_drop_popup();
	uint32_t menu_background(const DesktopMenu &menu,uint32_t usual) const;
	void menu_render_modern(MenuPopup &popup,const DesktopMenu &menu,paint::Canvas &canvas);
	void menu_highlight(size_t level,std::optional<size_t> index);
	void menu_select(size_t level,size_t index);
	void menu_close();
	// A menu TrackPopupMenu shows waits for its answer: the command chosen is kept here instead of being posted.
	bool menu_tracking=false;
	// An ALT that closed a menu and has not gone up yet.
	bool menu_key_spent=false;
	// ALT or F10, pressed with nothing after it yet, and the window it was pressed in: let go there, it leads to the menu bar.
	uint32_t menu_key=0;
	uint64_t menu_key_root=0;
	void default_key(uint64_t window,uint32_t message,uint64_t key,uint64_t lparam);
	uint64_t tracked_command=0;
	TrayLink tray;
	bool tray_tracking=false;
	uint64_t track_tray_menu(uint64_t menu,uint32_t flags,uint64_t window);
	void serve_menu_loop();
	uint64_t menu_answer(uint32_t flags,uint64_t command,uint64_t window);
	uint64_t track_popup_menu(uint64_t menu,uint32_t flags,int32_t x,int32_t y,uint64_t window);
	void nonclient_pointer(uint64_t window,uint64_t hit,uint32_t message,int32_t x,int32_t y);
	// The window menu GetSystemMenu answers, made on first use; it opens from the caption and Alt+Space, and its choices are WM_SYSCOMMAND.
	uint64_t system_menu(uint64_t window);
	void system_menu_open(uint64_t window,int32_t x,int32_t y);
	bool system_dispatch(std::string_view name);
	void register_message_api(ApiRegistry &registry);
	void register_manager_api(ApiRegistry &registry);
	void register_menu_api(ApiRegistry &registry);
	void register_ext_api(ApiRegistry &registry);
	void register_scroll_api(ApiRegistry &registry);
	void register_long_api(ApiRegistry &registry);
	void register_state_api(ApiRegistry &registry);
	void register_monitors(ApiRegistry &registry);
	// The name of the display of a monitor, and the number of the monitor a caller names; none for a name no monitor has.
	static std::string display_name(size_t monitor);
	std::optional<size_t> display_number(ApiCall &call, uint64_t name, bool ansi) const;
	void register_screen_modes(ApiRegistry &registry);
	struct ScreenMode { int32_t width, height, bits; };
	std::vector<ScreenMode> screen_modes() const;
	std::pair<int32_t, int32_t> own_screen() const;
	void tell_screen_mode(ApiCall &call, bool ansi);
	int32_t change_screen_mode(ApiCall &call, uint64_t name, uint64_t wanted, uint32_t flags, bool ansi);
	// The mode the program gave the screen, and the size the screen had before the first one where the host tells none.
	std::optional<ScreenMode> chosen_mode;
	std::optional<std::pair<int32_t, int32_t>> screen_before;
	void print_window(ApiCall &call,const ApiHandler &blit);
	void enumerate_properties(ApiCall &call,bool wide,bool extended);
	void broadcast(ApiCall &call);
	// The windows RegisterTouchWindow named with its flags, and the settings of the process that only its own questions read back.
	std::map<uint64_t,uint32_t> touch_windows;
	uint32_t default_layout=0,rotation_preferences=0;
	void register_ansi_api(ApiRegistry &registry);
	// The user32 component keeps narrow window procedures behind faces of its own (raven-user32/ansi_faces.c): whether a procedure is
	// such a face, and the wide procedure a face for narrow callers stands for.
	bool takes_narrow(uint64_t procedure) const;
	uint64_t wide_procedure(uint64_t procedure) const;
	static bool points_to_memory(uint32_t message);
	void register_theme_api(ApiRegistry &registry);
	void register_composition_api(ApiRegistry &registry);
	// The input methods of the host (composition.cpp). What one composed for a window waits here for TranslateMessage of the VK_PROCESSKEY
	// that announces it; imm32.dll, which lives in the guest, then turns it into messages with `translate`, and does what DefWindowProc
	// does with the messages of input methods with `fallback`.
	struct Composed {
		uint64_t window=0;
		uint32_t number=0;
		std::u16string committed,preedit;
		int32_t cursor_begin=-1,cursor_end=-1;
	};
	struct TextInput {
		uint64_t translate=0,fallback=0;
		uint32_t number=0;
		std::deque<Composed> waiting;
		// The window whose text is being composed.
		uint64_t composing=0;
		// The input context the program gave a window, 0 for none; the others have the default one of their thread.
		std::map<uint64_t,uint64_t> contexts;
		// Where the program put the text it composes, in client coordinates.
		std::map<uint64_t,std::array<int32_t,4>> places;
		std::set<uint32_t> disabled_threads;
		// The contexts whose input method is closed, by handle, or by thread for the default ones.
		std::set<uint64_t> closed;
		std::optional<TextPlace> told;
		// The window of another process that holds the window with the focus and was told where its text goes.
		uint64_t holder=0;
	} text_input;
	bool takes_composition(uint64_t window) const;
	void tell_text_place(bool restart=false);
	void receive_composition(const DesktopEvent &event);
	void translate_composition(const Message &key);
	// The focus moves: the text being composed for the window it leaves is settled there, and both windows hear of their contexts.
	void move_input_context(uint64_t previous,uint64_t next);
	void forget_input_context(uint64_t window);
	static bool composition_message(uint32_t message) { return (message>=0x10d && message<=0x10f) || (message>=0x281 && message<=0x291); }
	// Visual styles: on unless RAVEN_THEME=classic; the open theme handles with their class, those drawn with the dark palette, the
	// theme each window opened last, the windows SetWindowTheme took out of the styles, those it gave a dark variant and those it gave
	// any application name; the windows a program allowed dark mode and the app mode it prefers (0 default, 1 allow dark, 2 force dark,
	// 3 force light).
	bool themed() const;
	std::map<uint64_t, std::string> themes;
	std::set<uint64_t> dark_themes;
	std::map<uint64_t, uint64_t> window_themes;
	std::set<uint64_t> unthemed_windows, dark_windows, named_windows, dark_allowed_windows;
	uint32_t app_mode = 0;
	uint64_t next_theme = 0x7a000001;
	// Layout of one non-client scroll bar in screen coordinates.
	struct ScrollGeometry {
		DesktopRect bar{},up{},down{},track{},thumb{};
		bool present=false,vertical=false,has_thumb=false;
	};
	ScrollGeometry scroll_geometry(const DesktopWindow &window,int bar) const;
	int scroll_part_at(const DesktopWindow &window,int bar,int32_t x,int32_t y) const;
	uint64_t scroll_hit(const DesktopWindow &window,int32_t x,int32_t y) const;
	bool scroll_sync_visibility(uint64_t window,int bar,bool allow_disable);
	void refresh_frame(uint64_t window);
	void paint_scrollbars(uint64_t root);
	void paint_child_frames(uint64_t root);
	void scroll_notify(uint64_t window,int bar,uint32_t code,int32_t position);
	bool scroll_pointer(uint64_t window,uint64_t hit,uint32_t message,int32_t x,int32_t y);
	bool scroll_motion(uint32_t message,int32_t x,int32_t y);
	void scroll_idle();
	// The scroll bar being operated with the pointer: which part, and for the thumb where it was grabbed.
	struct ScrollDrag { uint64_t window=0; int bar=0; int part=0; int32_t grab=0; std::chrono::steady_clock::time_point next{}; };
	ScrollDrag scroll_drag;
	// Text caret of the input queue: one per thread in Windows, one here. Its rectangle is drawn by inverting pixels.
	struct Caret {
		uint64_t window=0;
		int32_t width=0,height=0,x=0,y=0;
		int hidden=1;
		bool drawn=false;
		// Shaped by a monochrome bitmap of zeros, which leaves every pixel as it is when the caret is inverted with it.
		bool blank=false;
		std::chrono::steady_clock::time_point next{};
	};
	std::optional<Caret> caret;
	void caret_sync();
	void caret_idle();
	// Hooks installed with SetWindowsHookEx, newest first; handles live in their own range.
	// A hook for one thread (thread non-zero) runs only for what happens on that thread.
	struct Hook { uint64_t handle; int32_t id; uint64_t procedure; uint32_t thread; };
	bool hook_applies(const Hook &hook) const;
	std::vector<Hook> hooks;
	uint64_t next_hook=0x7e000000;
	bool has_hook(int32_t id) const;
	// Whether any thread's hook sees sent messages, and the change of the windows' records that follows one coming or going.
	bool sends_hooked() const;
	void sent_hooks_changed(int32_t id);
	uint64_t call_hooks(int32_t id,int32_t code,uint64_t wparam,uint64_t lparam,uint64_t after=0);
	// The hook each thread is in, whose successor CallNextHookEx runs when a program names none.
	std::map<uint32_t,uint64_t> running_hooks;
	// Shows the hooks of sent messages one about to reach its window, and then what the window answered.
	void show_sent(int32_t id,uint64_t handle,uint32_t message,uint64_t wparam,uint64_t lparam,uint64_t result);
	// The next message sent is one DispatchMessage delivers, which those hooks do not see.
	bool dispatching=false;
	// The clipboard, and the selection of the host's desktop that was last looked at.
	ClipboardStore clipboard;
	ClipboardPaths clipboard_paths;
	// A thread of this process opened the clipboard at some time: until then none that ends can have left it open.
	std::atomic<bool> clipboard_opened = false;
	uint64_t host_selection=0;
	bool reachable(uint64_t window) const;
	void tell_clipboard_change();
	void draw_clipboard(uint64_t viewer);
	void close_clipboard();
	void clipboard_thread_ended(uint32_t thread);
	void release_clipboard(uint64_t window);
	void forget_clipboard_window(uint64_t window);
	void import_host_selection();
	void answer_host_selection(uint64_t request,const std::string &form);
	void register_clipboard_api(ApiRegistry &registry);
	void register_system_parameters(ApiRegistry &registry);
	void register_dpi_awareness(ApiRegistry &registry);
	// The scaling context of the thread that runs, zero when it has none of its own (see dpi_awareness.h), and the one that counts.
	uint64_t thread_context_address() const;
	uint32_t thread_context() const;
	void set_thread_context(uint32_t context);
	uint32_t current_context() const;
	uint32_t context_of_new_window() const;
	bool choose_process_context(uint32_t context);
	void publish_process_context();
	uint32_t process_context = dpi_context::unaware;
	bool process_context_chosen = false;
	// A window's procedure runs in the context of the window.
	class ContextScope {
	public:
		ContextScope(NativeWindows &windows, uint32_t context);
		~ContextScope();
		ContextScope(const ContextScope &) = delete;
		ContextScope &operator=(const ContextScope &) = delete;

	private:
		NativeWindows &windows;
		uint32_t previous = 0;
		bool changed = false;
	};
	// The values of the control panel: what this program set without keeping it, then the user's, then a new profile's.
	ControlPanelValue panel_value(const std::u16string &path,const std::u16string &name) const;
	void set_panel_value(ControlPanelValue value,bool keep);
	uint32_t panel_number(const SystemSetting &setting) const;
	int32_t panel_length(const std::u16string &name) const;
	void apply_panel();
	void tell_setting(uint32_t action,std::u16string_view part);
	ControlPanel control_panel;
	std::map<std::u16string,ControlPanelValue> panel_unsaved;
	uint32_t caret_blink=530;
	// The messages each thread is handling, the innermost last, with the one another thread sent; null for one of the thread's own.
	std::map<uint32_t,std::vector<std::shared_ptr<SentMessage>>> handled;
	std::shared_ptr<SentMessage> arriving;
	uint32_t sent_state(uint32_t thread) const;
	GlobalMemory global_memory;
	std::array<uint8_t,256> vk_state{},vk_async{};
	// The keys as the queue has had them: a modifier the keymap reports again is not announced to the program twice.
	std::array<uint8_t,256> vk_delivered{};
	// The mouse buttons count as keys too (VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1 and 2), from the MK_ flags of a pointer message.
	static void mouse_keys(std::array<uint8_t,256> &state,uint64_t buttons)
	{
		static constexpr std::pair<uint32_t,uint32_t> keys[]={{0x01,0x01},{0x02,0x02},{0x04,0x10},{0x05,0x20},{0x06,0x40}};
		for (const auto &[code,flag] : keys)
			state[code]=(buttons & flag) ? (state[code] | 0x80) : (state[code] & 0x7f);
	}
	std::map<uint64_t,uint64_t> system_menus;
	struct Tracking { uint64_t window=0; uint32_t flags=0; };
	Tracking tracking;
	void track_pointer(uint64_t window);
	// Persistent guest scratch memory for API handlers that need to pass structures to guest callbacks.
	uint64_t scratch_base=0;
	size_t scratch_used=0;
	// The empty high contrast scheme name SPI_GETHIGHCONTRAST points programs at; it stays valid for the life of the process.
	uint64_t high_contrast_scheme=0;
	// Whether the process takes the mouse as a pointer (EnableMouseInPointer), and whether it has chosen, which it does once.
	bool mouse_in_pointer=false,mouse_in_pointer_chosen=false;
	uint64_t scratch_allocate(size_t size);
	// Shows, hides, minimizes, maximizes or restores a window; returns whether it was visible before.
	// Returns whether the window was visible. A window maximized now goes back to `normal` afterwards, or to where it was.
	bool show_window(uint64_t window,uint32_t command,const DesktopRect *normal=nullptr);
	// How far the coordinates of a window's placement, which count from the work area of its monitor or from its parent, are from the screen's.
	std::pair<int32_t,int32_t> placement_origin(const DesktopWindow &window,const DesktopRect &rect) const;
	// Hides or shows again the windows a window owns, as it is minimized and restored.
	void show_owned(uint64_t owner,bool show);
	// The window that takes the activation meant for a window: one it owns that was active last, or itself.
	uint64_t last_active_popup(uint64_t window) const;
	// Moves and resizes a window (screen coordinates for the outer rectangle) with the WM_WINDOWPOSCHANGING/CHANGED protocol.
	void place_window(uint64_t window,DesktopRect outer,uint64_t insert_after,uint32_t flags);
	// The sizes a window may take, as it answers WM_GETMINMAXINFO. The host sizes a window over all its outputs: where it does, a window
	// that says nothing has no greatest size (`largest`).
	struct SizeLimits { int32_t least_x,least_y,most_x,most_y; };
	static constexpr int32_t largest=8192;
	static bool limited(uint32_t style) { return (style & 0x40000U) || !(style & 0xc0000000U); }
	SizeLimits size_limits(uint64_t window,bool by_host);
	void tell_limits(uint64_t window);
	void shift_window(uint64_t window,int32_t dx,int32_t dy);
	std::vector<uint64_t> top_level_windows() const;
	uint64_t window_at(int32_t x,int32_t y);
	bool enable_window(uint64_t window,bool enable);
	// Invalidates what a window going away or moving leaves uncovered: the screen area in the parent and in every other visible child of
	// it, with their own children, that lies under it.
	void expose(uint64_t parent,DesktopRect area,uint64_t leaving);
	// The window that becomes active when the active one closes or hides: its owner, when that can take the keyboard.
	uint64_t successor(uint64_t leaving) const;
	void invalidate_tree(uint64_t window,bool erase);
	// Window messages registered by name (RegisterWindowMessage); ids start at 0xc000 like atoms.
	std::map<std::u16string,uint32_t> registered_messages;
	uint32_t registered(const std::u16string &name);
	int32_t cursor_count=0;
	// Raw mouse input (RegisterRawInputDevices): the window that receives WM_INPUT, whether legacy mouse messages are left out, and the
	// reports waiting to be read by GetRawInputData under their handle values. Movement is the change of the host pointer position.
	struct RawMouse { bool registered=false,no_legacy=false,relative=false; uint64_t target=0; bool have_position=false; int64_t x=0,y=0; };
	RawMouse raw_mouse;
	// SetDoubleClickTime, in milliseconds.
	uint32_t double_click_time=500;
	// Raw keyboard input: the window that receives WM_INPUT and whether the ordinary key messages are left out (RIDEV_NOLEGACY). The keys
	// still reach GetAsyncKeyState and GetKeyState.
	struct RawKeyboard { bool registered=false,no_legacy=false; uint64_t target=0; };
	RawKeyboard raw_keyboard;
	// ClipCursor: the rectangle on the screen and the window whose host surface keeps the pointer in it.
	std::optional<std::array<int32_t,4>> clip_rect;
	uint64_t clip_window=0;
	// A program that hides the cursor and keeps putting it back inside its window steers by mouse movement alone; the host cannot move
	// its pointer, so the pointer is held on that window until the cursor shows again.
	uint64_t warp_lock_window=0;
	void update_warp_lock(bool warped);
	// Hands the cursor the program shows to the host pointer.
	void show_cursor();
	// A report waiting to be read: RIM_TYPEMOUSE (0) with the movement, the button flags and the wheel delta, or RIM_TYPEKEYBOARD (1)
	// with the scan code, the RI_KEY flags, the virtual key and the key message.
	struct RawReport { uint32_t type=0; std::array<int32_t,6> values{}; };
	std::map<uint64_t,RawReport> raw_reports;
	uint64_t next_raw_report=0x1000;
	void raw_mouse_input(int64_t dx,int64_t dy,uint32_t button_flags,int16_t wheel);
	void raw_keyboard_input(uint32_t scan,bool extended,bool pressed,uint32_t code,uint32_t message);
	void raw_report(uint64_t target,RawReport report);
	// DirectInput's view of the keyboard and the mouse (nt/raven_input.h, read with RavenInputRead): each key by its key code, the buttons,
	// the movement along each axis, and the last changes as numbered records. The pointer's movement counts until the host reports the
	// mouse's own.
	struct DirectInputJournal {
		uint32_t sequence=0,buttons=0;
		int64_t x=0,y=0,z=0;
		std::array<uint8_t,256> keys{};
		bool have_position=false;
		int64_t pointer_x=0,pointer_y=0;
		std::deque<std::array<uint32_t,5>> records;
	};
	DirectInputJournal direct_input;
	void direct_input_change(uint32_t kind,uint32_t code,int32_t value);
	// Every key and button still down goes up, as the program no longer has the keyboard.
	void direct_input_release();
	uint64_t current_cursor=desktop_stock_cursor;
	// The last cursor of the program that was shown and its picture, which stays while system cursors take turns with it.
	uint64_t pictured_cursor=0;
	std::shared_ptr<const CursorPicture> cursor_picture;
	// Mouse capture and timers belong to the initial guest thread's input state.
	uint64_t capture=0;
	struct Timer { uint64_t window,id,procedure; uint32_t interval; std::chrono::steady_clock::time_point due; bool system=false; uint32_t thread=0; };
	std::vector<Timer> timers;
	uint64_t next_timer_id=0x1000;
	void post_due_timers();
	// The previous client size, when the caller has already stored a provisional one, decides whether WM_SIZE is due.
	// Children keep their place in the client area: when its origin moves they move with it. origin is where they were laid out against,
	// the client origin before the call unless the caller already moved the window.
	void recalculate_client(uint64_t window,int32_t previous_width=-1,int32_t previous_height=-1,std::optional<std::pair<int32_t,int32_t>> origin={});
	void reshape(uint64_t window,DesktopRect outer);
	uint64_t desktop_window();
	uint64_t desktop=0;
	struct Modifiers { bool shift,control,alt; };
	Modifiers modifier_state() const;
	void parent_notify(uint64_t window,uint32_t message);
	void discard_tree(uint64_t window);
	void reject_tree(uint64_t window);
	// WM_PRINT with PRF_CHILDREN: each visible child draws itself where it lies in its parent, and no further.
	void print_children(uint64_t parent,uint64_t context,uint64_t flags);
	uint64_t pointer_child(uint64_t window,int32_t x,int32_t y);
	void present(uint64_t window, bool force = false);
	void release_surface(uint64_t window);
	bool erase_window(uint64_t window);
	DesktopRect update_rect(uint64_t window,uint64_t address);
	struct PaintStart { uint64_t dc; DesktopRect rect; bool erase; };
	PaintStart start_paint(uint64_t window);
	void finish_paint(uint64_t window);
	// WM_NCPAINT for a child with a border, and the window whose WM_NCPAINT is being sent, with whether it reached the default handling.
	void paint_frame(uint64_t window);
	uint64_t framing = 0;
	bool framed_by_default = false;
	std::string text(uint64_t address);
	std::u16string window_text(uint64_t address);
	uint64_t copy_window_text(uint64_t window,uint64_t output,uint64_t capacity);
	uint16_t atom(uint64_t name, uint64_t instance);
	uint64_t fill_class_info(uint16_t id,bool extended,std::span<const uint64_t> args);
	// The address of a class menu's name in the program's memory, where it stays while the program runs: a program keeps the pointer.
	uint64_t kept_menu_name(const std::u16string &name);
	uint64_t send(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam);
	// Activation and focus belong to each thread: the windows of the thread that loses them hear of it when that thread next takes
	// its messages, and the thread that takes them does not wait for the answer. A window of the calling thread gets the message at once.
	// A window of another thread is told without waiting; `release` is guest memory the message points into, freed once it was delivered.
	void notify(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam, uint64_t release=0);
	uint64_t create(std::span<const uint64_t> arguments);
	uint64_t map_points(uint64_t from,uint64_t to,uint64_t points,uint32_t count);
	bool destroy(uint64_t window);
	uint64_t default_message(std::span<const uint64_t> arguments);
	uint64_t long_value(std::string_view name,std::span<const uint64_t> arguments);
	uint64_t class_info(std::string_view name,std::span<const uint64_t> arguments);
};

}
