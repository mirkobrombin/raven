#include "nonclient.h"

#include <algorithm>

namespace raven {

int32_t DesktopMetrics::get(int32_t index) const
{
	switch (index) {
	case 0: return screen_x;
	case 1: return screen_y;
	case 5: return border_x;
	case 6: return border_y;
	case 7: return dialog_x;
	case 8: return dialog_y;
	case 32: return frame_x;
	case 33: return frame_y;
	case 4: return caption;
	case 51: return small_caption;
	case 15: return menu;
	case 30: return button_x;
	case 31: return button_y;
	case 52: return small_button_x;
	case 53: return small_button_y;
	default: throw uint32_t(120);
	}
}

DesktopMonitor DesktopMetrics::monitor(size_t index) const
{
	return index && index<=other_count ? others[index-1] : DesktopMonitor{{0,0,screen_x,screen_y},work_area(),primary_dpi ? primary_dpi : dpi};
}

size_t DesktopMetrics::nearest_monitor(const DesktopRect &rect) const
{
	size_t chosen=0;
	int64_t most=0;
	uint64_t least=UINT64_MAX;
	for (size_t index=0;index<monitor_count();++index) {
		const auto area=monitor(index).area;
		// How far the two overlap across and down, or how far apart they are where that is negative. A point overlaps by its one pixel.
		const int64_t right=std::max<int64_t>(rect.right,int64_t(rect.left)+1),bottom=std::max<int64_t>(rect.bottom,int64_t(rect.top)+1);
		const int64_t across=std::min<int64_t>(right,area.right)-std::max(rect.left,area.left);
		const int64_t down=std::min<int64_t>(bottom,area.bottom)-std::max(rect.top,area.top);
		if (across>0 && down>0) {
			if (across*down>most) { most=across*down; chosen=index; }
		} else if (!most) {
			const auto x=uint64_t(std::max<int64_t>(1-across,0)),y=uint64_t(std::max<int64_t>(1-down,0));
			if (x*x+y*y<least) { least=x*x+y*y; chosen=index; }
		}
	}
	return chosen;
}

bool DesktopMetrics::on_a_monitor(const DesktopRect &rect) const
{
	const auto area=monitor(nearest_monitor(rect)).area;
	return rect.left<area.right && rect.top<area.bottom && std::max<int64_t>(rect.right,int64_t(rect.left)+1)>area.left &&
		std::max<int64_t>(rect.bottom,int64_t(rect.top)+1)>area.top;
}

DesktopRect DesktopMetrics::virtual_screen() const
{
	DesktopRect all{0,0,screen_x,screen_y};
	for (size_t index=1;index<monitor_count();++index) {
		const auto area=monitor(index).area;
		all={std::min(all.left,area.left),std::min(all.top,area.top),std::max(all.right,area.right),std::max(all.bottom,area.bottom)};
	}
	return all;
}

// How many border widths the frame around the client area takes: a raised edge is two, a static edge one, a window with any caption bit adds
// the line of its border, and a client edge two more. A minimized window's frame does not resize, so the sizing part is left out.
DesktopRect adjust_window_rect(const DesktopMetrics &metrics,DesktopRect rect,uint32_t style,bool menu,uint32_t ex_style)
{
	constexpr uint32_t minimized=0x20000000,sizing=0x40000,dialog_frame=0x400000,caption_bits=0xc00000;
	constexpr uint32_t modal_frame=1,client_edge=0x200,tool_window=0x80,static_edge=0x20000;
	const bool raised=(style&minimized) || (ex_style&modal_frame) || (!(ex_style&static_edge) && (style&(sizing|dialog_frame)));
	int64_t lines=raised ? 2 : (ex_style&static_edge) ? 1 : 0;
	if (ex_style&client_edge)
		lines+=2;
	if ((style&caption_bits) || (ex_style&modal_frame))
		++lines;
	int64_t across=lines,down=lines;
	if ((style&sizing) && !(style&minimized)) {
		across+=int64_t(metrics.get(32))-metrics.get(7);
		down+=int64_t(metrics.get(33))-metrics.get(8);
	}
	// The frame is scaled as a whole: its lines alone would round away from it.
	across=metrics.scaled(across*metrics.get(5));
	down=metrics.scaled(down*metrics.get(6));
	// Wide intermediates avoid signed overflow; the public RECT is serialized modulo 32 bits.
	int64_t top=rect.top;
	if (menu)
		top-=metrics.scaled(metrics.get(15));
	if ((style&caption_bits)==caption_bits)
		top-=metrics.scaled(metrics.get((ex_style&tool_window) ? 51 : 4));
	return {int32_t(uint32_t(rect.left-across)),int32_t(uint32_t(top-down)),int32_t(uint32_t(rect.right+across)),int32_t(uint32_t(rect.bottom+down))};
}

}
