#pragma once
#include "region.h"

namespace raven {

struct DesktopMetrics {
	int32_t border_x=1,border_y=1,dialog_x=3,dialog_y=3,frame_x=4,frame_y=4;
	int32_t caption=26,small_caption=18,menu=19;
	int32_t button_x=18,button_y=25,small_button_x=17,small_button_y=17;
	// Default screen size for backends without output geometry.
	int32_t screen_x=1920,screen_y=1080;
	// The size of the work area a maximized window fills, which the host gave the last maximized window: its panels lie outside. 0 is
	// the screen's size.
	int32_t work_x=0,work_y=0;
	// The thickness of a scroll bar and the length of its arrows, the width of the buttons in a menu bar and the distance of icons.
	int32_t scroll_width=17,scroll_height=17,menu_button=17,icon_spacing_x=75,icon_spacing_y=75;
	// How far the presses of a double click, and the pointer before a drag begins, may be apart, and where minimized windows go.
	int32_t double_click_x=4,double_click_y=4,drag_x=4,drag_y=4,arrange=8;
	bool swapped_buttons=false,menus_to_the_left=false,show_sounds=false;
	int32_t get(int32_t index) const;
	DesktopRect work_area() const { return {0,0,work_x ? work_x : screen_x,work_y ? work_y : screen_y}; }
};

// What GetSystemMetrics answers for an index.
uint32_t system_metric(const DesktopMetrics &screen, int32_t index);

DesktopRect adjust_window_rect(const DesktopMetrics &metrics,DesktopRect rect,uint32_t style,bool menu,uint32_t ex_style);

}
