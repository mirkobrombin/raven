/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: pages of HTML as objects for programs and scripts. What an object has is written once, as members that take and give
 * variants; the interfaces, which make_faces.py writes from the tool chain's headers, only lead there. All of a page lives on one thread. */
#ifndef RAVEN_MSHTML_PAGE_H
#define RAVEN_MSHTML_PAGE_H

#ifndef UNICODE
#define UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <olectl.h>
#include <dispex.h>
#include <activscp.h>
#include <mshtml.h>
#include <mshtmdid.h>
#include <mshtmhst.h>
#include <mshtmcid.h>
#include <shlguid.h>
#include <urlmon.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <exdisp.h>
#include <shellapi.h>
#include <commctrl.h>
#include <mlang.h>
#include "../raven-html/html.h"
#include "members.h"

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

typedef struct object object;
typedef struct node node;
typedef struct document document;
typedef struct window window;
typedef struct script_engine script_engine;

/* ---- objects ---- */

typedef HRESULT (*get_member)(object *self, VARIANT *out);
typedef HRESULT (*put_member)(object *self, VARIANT *value);
typedef HRESULT (*call_member)(object *self, VARIANT *args, int count, VARIANT *out);

/* How an attribute of the markup reads as a property. */
enum { AS_NOTHING, AS_TEXT, AS_VALUE, AS_NUMBER, AS_FLAG, AS_ADDRESS };

typedef struct {
	const WCHAR *name;
	get_member get;
	put_member put;
	call_member call;
	/* A member that is no more than an attribute has its name and kind here in place of functions, and the number when it is missing. */
	const WCHAR *attribute;
	int kind, otherwise;
} member;

enum { FACE_GET = 1, FACE_PUT = 2, FACE_CALL = 4 };

typedef struct {
	DISPID id;
	short member, flags;
} face_member;

typedef struct {
	const IID *iid;
	const void *methods;
	const face_member *members;
	int count;
} face;
#include "faces.h"

typedef struct class_info {
	/* The faces an object shows; the first is its IDispatch. */
	const face *const *faces;
	/* Tables of members, each ended by a row without a name; what an earlier one has hides the same in a later one. */
	const member *const *members;
	void (*destroy)(object *self);
	/* Names that come from the page, such as the elements of a form; TRUE with the value when there is one. */
	BOOL (*find)(object *self, const WCHAR *name, VARIANT *out);
	/* An assignment to a name no table has; S_FALSE leaves it to the object's own list. */
	HRESULT (*store)(object *self, const WCHAR *name, VARIANT *value);
	/* The interfaces programs may listen on, ended by NULL; without them the object fires nothing. */
	const IID *const *events;
	BOOL hears;
	/* Members of the interfaces that are no rows of a table but one of many alike, such as the properties of a style. */
	HRESULT (*read_any)(object *self, const WCHAR *name, VARIANT *out);
	HRESULT (*write_any)(object *self, const WCHAR *name, VARIANT *value);
	/* Called before a member is used, so that the page may catch up with what was written into it. */
	void (*prepare)(object *self, int index);
	/* Whether find would have a name and what a call of one does, for names that must not be read for that, such as the functions of a script.
	 * S_FALSE from the call leaves it to the value. */
	BOOL (*has)(object *self, const WCHAR *name);
	HRESULT (*call)(object *self, const WCHAR *name, WORD flags, VARIANT *args, int count, VARIANT *out);
	const member **map;
} class_info;

typedef struct {
	const void *methods;
	object *owner;
} slot;

typedef struct {
	WCHAR *name;
	VARIANT value;
	/* A name the page answers for; the value is asked each time. */
	BOOL found;
} extra;

typedef struct listener {
	struct listener *next;
	WCHAR *type;
	IDispatch *call;
	/* The one an "on" property holds, as opposed to those attached. */
	BOOL property;
} listener;

typedef struct sink {
	struct sink *next;
	IID iid;
	IUnknown *call;
	DWORD cookie;
} sink;

struct object {
	class_info *kind;
	LONG references;
	slot *slots;
	extra *extras;
	int extra_count;
	listener *listeners;
	sink *sinks;
};

/* The object behind any of its interfaces. */
static inline object *owner_of(const void *face) { return ((const slot *)face)->owner; }

void *object_create(class_info *kind, size_t size);
void object_add(object *self);
void object_drop(object *self);
HRESULT object_query(object *self, REFIID riid, void **out);
/* The first interface of an object, without another reference. */
IDispatch *object_dispatch(object *self);
/* The object of this library behind an interface of any caller, or NULL. */
object *object_from(IUnknown *any);
HRESULT object_read(object *self, int index, VARIANT *out);
HRESULT object_write(object *self, int index, VARIANT *value);
HRESULT object_call(object *self, int index, VARIANT *args, int count, VARIANT *out);
/* The member of this name, or -1. */
int member_index(const WCHAR *name, BOOL exact);
HRESULT object_read_name(object *self, const WCHAR *name, VARIANT *out);
HRESULT object_write_name(object *self, const WCHAR *name, VARIANT *value);
/* A name only this object has, given to it by a script. */
BOOL object_own(object *self, const WCHAR *name, VARIANT *out);
extern const WCHAR *const member_names[];

/* What the generated interfaces call. */
HRESULT WINAPI face_QueryInterface(void *face, REFIID riid, void **out);
ULONG WINAPI face_AddRef(void *face);
ULONG WINAPI face_Release(void *face);
HRESULT WINAPI face_GetTypeInfoCount(void *face, UINT *count);
HRESULT WINAPI face_GetTypeInfo(void *face, UINT index, LCID locale, ITypeInfo **out);
HRESULT WINAPI face_GetIDsOfNames(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids);
HRESULT WINAPI face_Invoke(void *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong);
HRESULT face_get(void *face, int member, VARTYPE type, const IID *iid, void *out);
HRESULT face_put(void *face, int member, VARIANT *values);
HRESULT face_call(void *face, int member, VARIANT *values, int count, VARTYPE type, const IID *iid, void *out);

extern const face face_dispatch;

/* ---- values ---- */

void *allocate(size_t size);
void *resize(void *block, size_t size);
void release_memory(void *block);
WCHAR *copy_text(const WCHAR *from);
WCHAR *copy_part(const WCHAR *from, int length);
char *narrow(const WCHAR *text, int length);
WCHAR *widen(const char *text, int length, UINT page);

typedef struct {
	WCHAR *text;
	int length, room;
} builder;

void add_text(builder *into, const WCHAR *text);
void add_part(builder *into, const WCHAR *text, int length);
void add_char(builder *into, WCHAR one);
/* Takes the text out as a string and leaves the builder empty. */
BSTR take_string(builder *from);

HRESULT give_text(VARIANT *out, const WCHAR *text);
HRESULT give_number(VARIANT *out, LONG value);
HRESULT give_flag(VARIANT *out, BOOL value);
/* Gives an object and with it the caller's reference; without an object it gives null. */
HRESULT give_object(VARIANT *out, object *made);
HRESULT give_shared(VARIANT *out, object *kept);
/* Reads of arguments that never fail: what cannot be converted reads as empty. The text is freed with SysFreeString. */
BSTR text_of(const VARIANT *value);
LONG number_of(const VARIANT *value, LONG otherwise);
BOOL flag_of(const VARIANT *value);
IDispatch *dispatch_of(const VARIANT *value);
BOOL is_missing(const VARIANT *args, int count, int index);

/* ---- the tree ---- */

/* What a tag means to the page. */
enum { TAG_VOID = 1, TAG_BLOCK = 2, TAG_RAW = 4, TAG_FIELD = 8 };

typedef struct {
	const WCHAR *name;
	class_info *kind;
	int flags;
} tag_info;

typedef struct {
	WCHAR *name, *value;
} attribute;

struct node {
	object base;
	document *page;
	int type;
	const tag_info *tag;
	/* The tag in small letters, or the text of what is no element. */
	WCHAR *text;
	node *parent, *first, *last, *next, *previous;
	attribute *attributes;
	int attribute_count;
	/* The number the layout knows the element by. */
	int number;
	/* What the user or a script made of a field, apart from its markup. */
	WCHAR *value;
	BOOL changed, checked, checked_set, ready;
	int chosen;
	HWND control;
	/* A frame's document, or the object an element holds. */
	document *content;
	IUnknown *held;
	void *held_site;
	struct picture *picture;
};

extern class_info document_class, text_class, comment_class, fragment_class, attribute_class;
const tag_info *find_tag(const WCHAR *name);

node *node_create(document *page, int type, const WCHAR *text);
void destroy_node(object *self);
/* The nodes of a page go with it; one that left the tree goes when nobody holds it. */
void node_release_tree(node *top);
void node_insert(node *parent, node *child, node *before);
void node_remove(node *child);
node *node_copy(node *from, BOOL deep);
/* The next node of a subtree in the order of the markup. */
node *node_after(node *at, const node *top);
node *node_skip(node *at, const node *top);
BOOL node_within(const node *one, const node *top);
BOOL is_tag(const node *one, const WCHAR *name);
const WCHAR *attribute_of(const node *one, const WCHAR *name);
void set_attribute(node *one, const WCHAR *name, const WCHAR *value);
void drop_attribute(node *one, const WCHAR *name);
/* Parses markup and puts what it holds into a node before another. */
BOOL parse_into(node *parent, node *before, const WCHAR *markup, BOOL whole);
void write_markup(const node *one, BOOL outer, builder *into);
/* The markup the layout gets, with the numbers of the elements. */
void write_layout(document *page, builder *into);
void write_text(const node *one, builder *into);
node *find_by_id(document *page, const WCHAR *id, BOOL names_too);
HRESULT reflect_get(node *self, const member *how, VARIANT *out);
HRESULT reflect_put(node *self, const member *how, VARIANT *value);
void page_changed(document *page);

extern const member node_members[], element_members[];
HRESULT give_node(VARIANT *out, node *one);
/* The node behind an argument, or NULL. */
node *node_of(const VARIANT *value);

/* fields.c */
WCHAR *field_value(node *field);
void set_field_value(node *field, const WCHAR *value);
BOOL field_checked(node *field);
void set_field_checked(node *field, BOOL checked);
int select_index(node *list);
void set_select_index(node *list, int index);
node *select_option(const node *list, int index);
int select_length(const node *list);
void option_text(const node *option, builder *into);
node *form_of(node *field);
void reset_form(node *form);
void submit_form(node *form, node *by);
BOOL is_disabled(const node *field);
const WCHAR *input_type(const node *field);
void field_size(node *field, SIZE *size);
void draw_field(node *field, HDC dc, const RECT *box);
/* Whether an option of a list is chosen, and choosing it. */
BOOL option_chosen(node *option);
void choose_option(node *option, BOOL chosen);
/* The field that has the focus gets a window to type into, which goes when the focus does. */
void open_field(node *field);
void close_field(node *field);
/* Puts the windows of the field, the frames and the objects of a page where they lie now. */
void place_fields(document *page);
void field_command(document *page, HWND control, UINT code);
void close_fields(document *page);
/* What a click does to a field after its handlers let it. */
void click_field(node *field);
/* Fields of a form and options of a list by their names or places. */
BOOL find_form_field(object *self, const WCHAR *name, VARIANT *out);
BOOL find_option(object *self, const WCHAR *name, VARIANT *out);
extern const member form_members[], input_members[], select_members[], option_members[], textarea_members[], button_members[], label_members[];

/* style.c */
HRESULT give_style(VARIANT *out, node *element);
HRESULT give_current_style(VARIANT *out, node *element);
HRESULT give_sheets(VARIANT *out, document *page);
HRESULT give_sheet(VARIANT *out, node *owner);
HRESULT add_sheet(document *page, const WCHAR *address, int index, VARIANT *out);
/* The value a list of declarations has for a property, or NULL; freed with release_memory. */
WCHAR *style_value(const WCHAR *declarations, const WCHAR *property);
BOOL is_sheet(const node *one);

/* collection.c: lists of nodes, which look at the page each time. */
typedef BOOL (*matches)(const node *one, const WCHAR *what);
HRESULT give_matches(VARIANT *out, node *top, matches test, const WCHAR *what, BOOL deep);
HRESULT give_children(VARIANT *out, node *top);
HRESULT give_nodes(VARIANT *out, node **nodes, int count);
HRESULT give_attributes(VARIANT *out, node *element);
HRESULT give_enumerator(VARIANT *out, VARIANT *values, int count);
BOOL match_tag(const node *one, const WCHAR *what);
BOOL match_all(const node *one, const WCHAR *what);
BOOL match_class(const node *one, const WCHAR *what);
/* Whether a selector of style sheets names a node. */
BOOL match_selector(const node *one, const WCHAR *what);
node *collection_item(object *self, int index);
int collection_length(object *self);

/* events.c */
typedef struct {
	const WCHAR *type;
	DISPID id;
} event_number;

extern const event_number event_numbers[];

typedef struct {
	const WCHAR *type;
	/* The place of the pointer in the window, the button, the key and the keys held down. */
	int x, y, button, key;
	BOOL shift, control, alt;
	node *from, *to;
	/* What became of it. */
	BOOL cancelled;
} happening;

/* Sends an event through its handlers; FALSE when one of them kept its usual effect from happening. */
BOOL fire(object *target, happening *what);
BOOL fire_simple(object *target, const WCHAR *type);
HRESULT event_get(object *self, const WCHAR *name, VARIANT *out);
HRESULT event_put(object *self, const WCHAR *name, VARIANT *value);
HRESULT attach_event(object *self, VARIANT *args, int count, VARIANT *out);
HRESULT detach_event(object *self, VARIANT *args, int count, VARIANT *out);
void drop_listeners(object *self);
HRESULT connections_query(object *self, REFIID riid, void **out);
/* Tells those who watch the object's properties that one changed. */
void notify_property(object *self, DISPID id);
HRESULT current_event(window *view, VARIANT *out);
HRESULT blank_event(window *view, VARIANT *out);
/* Has a function called for an event, as attachEvent does. */
void add_listener(object *self, const WCHAR *type, IDispatch *call);
/* The function an attribute of a node held is made anew after the attribute changed. */
void forget_handler(object *self, const WCHAR *name);

/* script.c */
struct script_engine {
	script_engine *next;
	WCHAR *language;
	IActiveScript *engine;
	IActiveScriptParse *parser;
	struct script_site *site;
	BOOL visual;
	int handlers;
};

BOOL run_script(document *page, const WCHAR *language, const WCHAR *text, ULONG line);
HRESULT evaluate(document *page, const WCHAR *language, const WCHAR *text, VARIANT *out);
/* Makes a function of the text of a handler. */
IDispatch *compile_handler(document *page, node *element, const WCHAR *language, const WCHAR *text);
BOOL script_find(document *page, const WCHAR *name, VARIANT *out);
BOOL script_has(document *page, const WCHAR *name);
/* Calls a procedure of VBScript; S_FALSE when the name is none. */
HRESULT script_call(document *page, const WCHAR *name, WORD flags, VARIANT *args, int count, VARIANT *out);
HRESULT script_store(document *page, const WCHAR *name, VARIANT *value);
/* Calls the procedure VBScript binds to an event by its name, such as button_onclick; FALSE when there is none. */
BOOL call_named(document *page, const WCHAR *owner, const WCHAR *event, VARIANT *out);
HRESULT call_function(IDispatch *function, IDispatch *self, VARIANT *args, int count, VARIANT *out);
void close_scripts(document *page);
/* Binds the scripts that name an element and an event, which may come before the element. */
void bind_scripts(document *page);
/* Runs the scripts of a subtree that did not run yet, in their order. */
void run_scripts(document *page, node *top);

/* load.c */
HRESULT load_address(document *page, const WCHAR *address, IBindCtx *context);
HRESULT load_moniker(document *page, IMoniker *moniker, IBindCtx *context);
HRESULT load_stream(document *page, IStream *stream);
/* Has the page start anew from text, as after document.open. */
void load_text(document *page, const WCHAR *markup, const WCHAR *address);
WCHAR *join_address(document *page, const WCHAR *address);
/* The bytes at an address, or NULL; freed with release_memory. */
BYTE *fetch(const WCHAR *address, DWORD *size, WCHAR **kind);
WCHAR *decode_text(const BYTE *bytes, DWORD size, const WCHAR *kind, UINT *page);
/* Makes the documents of frames and the objects of a subtree that have none yet. */
void start_parts(document *page, node *top);
/* Goes to an address as a click on a link does: through the program, where one shows the page. */
void navigate(document *page, const WCHAR *address, const WCHAR *target);
/* The same with the body of a request that posts it. */
void post(document *page, const WCHAR *address, const WCHAR *target, const char *body);
void finish_loading(document *page);
void set_ready_state(document *page, int state);
/* Empties a page; its scripts stay when they are what empties it. */
void clear_page(document *page, BOOL keep_scripts);
/* Reads into the page what programs wrote into it since. */
void settle(document *page);
/* Has work done from the thread's message loop. The page stays until then, and the text is freed after it. */
typedef void (*later)(document *page, WCHAR *text);
void do_later(document *page, later work, WCHAR *text);

/* picture.c */
typedef struct picture {
	struct picture *next;
	WCHAR *address;
	HBITMAP bitmap;
	SIZE size;
	BOOL has_alpha, failed;
} picture;

picture *find_picture(document *page, const WCHAR *address);
void draw_picture(const picture *one, HDC dc, const RECT *box);
void close_pictures(document *page);

/* holder.c: the object of an element that holds one, from its class and its parameters. */
void start_object(node *holder);
void move_object(node *holder);
void stop_object(node *holder);

/* view.c */
BOOL register_views(void);
HRESULT show_view(document *page, HWND parent, const RECT *box);
void hide_view(document *page);
void refresh_view(document *page);
/* Lays the page out again if it changed. */
BOOL update_layout(document *page);
BOOL element_box(node *element, BOOL inner, RECT *box);
void scroll_view_to(document *page, int x, int y);
void scroll_into_view(node *element, BOOL top);
void set_focus(document *page, node *element);
void draw_page(document *page, HDC dc, const RECT *box, const RECT *clip);
node *element_at(document *page, int x, int y);
/* A click as a script makes it: the event and then its effect. */
void click_element(node *element, happening *what);
BOOL translate_key(document *page, MSG *message);
BOOL takes_focus(const node *one);
BOOL is_shown(node *one);
/* What the pointer does over the page, whichever window it is told to. */
BOOL hear_pointer(document *page, UINT message, int x, int y, WPARAM keys);
HWND messages_of(document *page);
/* The size the page is laid out for. */
void view_size(document *page, SIZE *size);

/* range.c */
HRESULT give_range(VARIANT *out, node *top);
HRESULT give_selection(VARIANT *out, document *page);
void copy_selection(document *page);
void select_page(document *page);
void drop_selection(document *page);

/* The page and its window. */
struct document {
	node base;
	window *view;
	/* Numbered elements of the last layout. */
	html_page *layout;
	node **numbered;
	int number_count, number_room;
	BOOL stale, laying;
	int laid_width, laid_height;
	SIZE extent;
	int scroll_x, scroll_y;
	picture *pictures;
	script_engine *engines;
	WCHAR *address, *base_address, *charset, *title, *domain, *cookie;
	UINT code_page;
	int ready;
	/* Text a running script writes, and the place it goes to. */
	builder written;
	node *writing;
	BOOL trusted, unparsed, opened, loading, closing, quirks, design, silent;
	node *active, *hovered, *pressed, *selected_from;
	/* What the field with the focus held when it got it. */
	WCHAR *before;
	/* A frame's page is within another. */
	document *outer;
	node *frame;
	/* Where a program shows it. */
	HWND window, tip;
	RECT box;
	/* A window nobody sees, for the work and the timers of the page. */
	HWND messages;
	IOleClientSite *site;
	IDocHostUIHandler *host_ui;
	IOleAdviseHolder *advise;
	IAdviseSink *view_sink;
	IOleInPlaceSite *place;
	IOleInPlaceFrame *place_frame;
	IOleInPlaceUIWindow *place_window;
	IOleInPlaceActiveObject *held_active;
	IMoniker *moniker;
	BOOL in_place, ui_active, dirty;
	DWORD safety;
	/* A list of its nodes that are out of the tree is not kept: those go with the last who holds them. */
	int modal;
	/* What an application was started with, which its element gives as commandLine. */
	const WCHAR *command_line;
	LONG ids;
	/* What the user or a script chose of the text. */
	object *selection;
	/* How many scripts are running, one started from the other. */
	int running;
	BOOL finding;
};

struct window {
	object base;
	document *page;
	object *location, *history, *navigator, *screen;
	object *event_object;
	WCHAR *name, *status;
	struct timer *timers;
	UINT_PTR next_timer;
	VARIANT dialog_arguments, result;
	BOOL closed;
	HWND dialog;
};

document *document_create(document *outer, node *frame);
HRESULT create_document(IUnknown *outer, REFIID riid, void **out);
window *window_create(document *page);
void run_timer(window *view, UINT_PTR id);
void close_timers(window *view);
/* A part of an address, by the name location has for it: href, protocol, host, hostname, port, pathname, search or hash. */
HRESULT give_address_part(VARIANT *out, const WCHAR *address, const WCHAR *part);
/* The object of a window's location, which documents give too. */
HRESULT give_location(VARIANT *out, window *view);
/* The page a node goes to when its own does not have it any more. */
document *nowhere(void);
/* Ends a dialog or an application, or asks the program to close. */
void close_window(window *view);
/* The interfaces a document has for the programs that show it. */
extern const face face_ole_object, face_ole_document, face_ole_document_view, face_ole_window, face_ole_in_place, face_ole_active, face_command_target,
	face_persist_moniker, face_persist_file, face_persist_stream, face_persist_history, face_view_object, face_ole_control, face_object_safety,
	face_service_provider, face_ole_container, face_object_site, face_custom_doc;
/* The program lets the page's window take the keys. */
void ole_activate(document *page);
void show_status(document *page, const WCHAR *text);
void ole_ready(document *page);
void ole_navigated(document *page);
void close_ole(document *page);
HRESULT site_service(document *page, REFGUID service, REFIID riid, void **out);
/* Asks the program for a window.external. */
HRESULT give_external(VARIANT *out, document *page);

/* dialogs.c */
/* Asks for a file; what is chosen is freed with release_memory. */
WCHAR *ask_file(document *page);
void show_message(document *page, const WCHAR *text);
BOOL ask_question(document *page, const WCHAR *text);
BSTR ask_text(document *page, const WCHAR *text, const WCHAR *otherwise);
HRESULT show_dialog(HWND parent, const WCHAR *address, IMoniker *moniker, VARIANT *arguments, const WCHAR *options, VARIANT *result, BOOL modal, window **made);

/* safety.c */
/* A page of the machine itself, or of a program that vouches for it, may do what programs do. */
BOOL is_trusted(document *page);
/* Whether a page may have an object of a class, and then the object itself. */
BOOL may_create(document *page, const CLSID *clsid);
BOOL may_use(document *page, const CLSID *clsid, IUnknown *made);
HRESULT host_manager_create(document *page, REFIID riid, void **out);

/* Shows the page a command line names as a program of its own, until its window closes. */
int run_application(const WCHAR *line, int show);

/* protocol.c */
HRESULT create_protocol(IUnknown *outer, REFIID riid, void **out);

extern HINSTANCE module;
extern LONG objects;

#endif
