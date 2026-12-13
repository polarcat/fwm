/* fwm.c: flatter window manager
 *
 * Copyright (c) 2015, Aliaksei Katovich <aliaksei.katovich at gmail.com>
 *
 * Released under the GNU General Public License, version 2
 */

#define USE_CRC32 /* use crc32 function from misc header */

#include "misc.h"
#include "fwm.h"
#include "list.h"
#include "text.h"

#ifdef __GLIBC__
#include <execinfo.h> // backtrace()
#endif

#include <sys/syscall.h> // SYS_gettid
#include <sys/types.h> // gettid()

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <signal.h>
#include <fcntl.h>
#include <time.h>
#include <poll.h>
#include <sys/wait.h>

#include <sys/types.h>
#include <dirent.h>

#include <xcb/xcb.h>
#include <xcb/randr.h>
#include <xcb/xproto.h>
#include <xcb/xcb_keysyms.h>
#include <xcb/xcb_atom.h>
#include <xcb/xcb_icccm.h>
#include <xcb/xcb_util.h>

#include <X11/keysym.h>

/* defines */

#ifndef bool
typedef uint8_t bool;
#endif

#ifndef true
#define true 1
#endif

#ifndef false
#define false 0
#endif

#ifndef DEFAULT_FONT_SIZE
#define DEFAULT_FONT_SIZE 10.5f
#endif

#define MENU_ICON_HOME ""
#define MENU_ICON_DEF "="
#define DIV_ICON "::"

#ifndef MAX_PATH
#define MAX_PATH 255
#endif

#ifndef UCHAR_MAX
#define UCHAR_MAX 255
#endif

#ifndef UINT_MAX
#define UINT_MAX UINT32_MAX
#endif

#ifndef MAX_OUTPUT_NAME
#define MAX_OUTPUT_NAME 32
#endif

#ifndef TAG_LONG_PRESS
#define TAG_LONG_PRESS  300 /* ms */
#endif

#ifndef _NET_WM_OPAQUE_REGION
#define _NET_WM_OPAQUE_REGION 355
#endif

#define slen(str) (sizeof(str) - 1)

typedef uint8_t strlen_t;

#define PANEL_SCREEN_GAP 0
#define ITEM_V_MARGIN 2

/* margin above and below panel content, percent of font size */
#ifndef PANEL_PAD_PCT
#define PANEL_PAD_PCT 5
#endif
#define ITEM_H_MARGIN 2

#define BORDER_WIDTH 2
#define WINDOW_PAD 0
#define TOOLBOX_OFFSET 2

#define WIN_DELAY_US 10000

#ifndef MIN_WIN_WIDTH
#define MIN_WIN_WIDTH 4
#endif

#ifndef MIN_WIN_HEIGHT
#define MIN_WIN_HEIGHT 4
#endif

#define WIN_FLG_SCAN (1 << 0)
#define WIN_FLG_TRAY (1 << 1)
#define WIN_FLG_USER (1 << 2)

#define CLI_FLG_DOCK (1 << 0)
#define CLI_FLG_TRAY (1 << 1)
#define CLI_FLG_BORDER (1 << 2)
#define CLI_FLG_CENTER (1 << 3)
#define CLI_FLG_TOPLEFT (1 << 4)
#define CLI_FLG_TOPRIGHT (1 << 5)
#define CLI_FLG_BOTLEFT (1 << 6)
#define CLI_FLG_BOTRIGHT (1 << 7)
#define CLI_FLG_EXCLUSIVE (1 << 8)
#define CLI_FLG_MOVE (1 << 9)
#define CLI_FLG_FULLSCREEN (1 << 10)
#define CLI_FLG_POPUP (1 << 11)
#define CLI_FLG_TINY (1 << 16)
#define CLI_FLG_TOP (1 << 17)

#define CLI_FLG_PANEL (CLI_FLG_DOCK | CLI_FLG_TRAY)

#define SCR_FLG_SWITCH_WINDOW (1 << 1)
#define SCR_FLG_SWITCH_WINDOW_NOWARP (1 << 2)
#define SCR_FLG_CLIENT_RETAG (1 << 3)

#define TAG_NAME_MAX 32

#define ALT XCB_MOD_MASK_1
#ifndef MOD
#define MOD XCB_MOD_MASK_1
#endif
#define SHIFT XCB_MOD_MASK_SHIFT
#define CTRL XCB_MOD_MASK_CONTROL

#define ITEM_FLG_NORMAL (1 << 0)
#define ITEM_FLG_FOCUSED (1 << 1)
#define ITEM_FLG_ACTIVE (1 << 2)
#define ITEM_FLG_ALERT (1 << 3)
#define ITEM_FLG_LOCKED (1 << 4)

/* data structures */

struct sprop { /* string property */
	char *str;
	strlen_t len;
	xcb_get_property_reply_t *ptr; /* to free */
};

enum panel_area { /* in order of appearance */
	PANEL_AREA_MENU,
	PANEL_AREA_TAGS,
	PANEL_AREA_DIV,
	PANEL_AREA_TITLE,
	PANEL_AREA_DOCK,
	PANEL_AREA_MAX,
};

struct panel_item {
	int16_t x;
	uint16_t w;
	void (*action)(void *);
	void *arg;
};

struct panel {
	int16_t y;
	xcb_gcontext_t gc;
	xcb_drawable_t win;
	struct text *text;
	struct text *tag_text;
	uint8_t visibility_state;
	uint8_t refresh;
};

#define BTN_MOVE ""
#define BTN_FLAG ""
#define BTN_TOOLS ""

enum {
	TOP_LEFT,
	TOP_RIGHT,
	BOTTOM_LEFT,
	BOTTOM_RIGHT,
};

struct toolbox {
	xcb_drawable_t win;
	xcb_gcontext_t gc;
	struct text *text;
	struct client *cli;
	uint8_t size;
	uint8_t visible;
	uint16_t x;
	uint16_t y;
};

static struct toolbox toolbox;

struct rect {
	int16_t x;
	int16_t y;
	uint16_t w;
	uint16_t h;
};

struct area {
	xcb_rectangle_t rect;
	uint32_t color;
};

struct screen { /* per output abstraction */
	uint8_t id;
	xcb_randr_output_t out;
	xcb_randr_crtc_t crtc;
	char *name;

	struct list_head head;
	struct list_head tags;
	struct list_head dock;

	struct tag *tag; /* current tag */

	int16_t top; /* y position relative to panel */
	int16_t x, y;
	uint16_t w, h;
	uint16_t hdpi;
	uint16_t vdpi;

	uint8_t flags; /* SCR_FLG */

	struct panel panel; /* screen panel */
	struct panel_item items[PANEL_AREA_MAX];
};

struct output {
	uint8_t id;
	xcb_timestamp_t cfg_ts;
	xcb_randr_output_t handle;
	xcb_randr_get_output_info_reply_t *info;
	xcb_randr_get_crtc_info_reply_t *crtc;
	char name[MAX_OUTPUT_NAME];
};

#define list2screen(item) list_entry(item, struct screen, head)

struct list_head screens;
struct screen *curscr;
struct screen *defscr;
static xcb_screen_t *rootscr; /* root window details */

/* While the screen is locked (screen-locked request, see lock-dock.lua) all
 * windows are hidden and a black window covers the root, so nothing but the
 * locker is visible even if something exposes what is behind it. */
#define LOCK_DEFERRED_MAX 32
static bool screen_locked_;
static xcb_window_t lock_cover_ = XCB_WINDOW_NONE;
static xcb_window_t lock_deferred_[LOCK_DEFERRED_MAX]; /* to map on unlock */
static uint8_t lock_deferred_num_;
static bool fresh_start;
static uint16_t root_w;
static uint16_t root_h;
static uint8_t focus_root_;
static int16_t motion_init_x;
static int16_t motion_init_y;
static bool motion;
static bool motion_menu;
static int16_t save_x_;
static int16_t save_y_;

struct wininfo {
	uint8_t scr_id;
	uint8_t tag_id;
	int16_t x;
	int16_t y;
} __attribute__((__packed__));

struct tag {
	struct list_head head;
	struct list_head clients;
	struct client *prev; /* prev focused client */
	struct client *pinned; /* pinned client */
	uint8_t id;
	int16_t x;
	uint16_t w;
	char *name; /* visible name */
	strlen_t nlen; /* name length */
	struct rect space;
	uint8_t grid2v; /* toggle vertical/horizontal split of 2-cells grid */
	struct client *anchor;
	uint8_t flags;
	xcb_window_t pointer_win;
};

#define list2tag(item) list_entry(item, struct tag, head)

#ifndef WIN_INC_STEP
#define WIN_INC_STEP 20
#endif

#ifndef POS_DIV_MAX
#define POS_DIV_MAX 16
#endif

#define GROW_STEP .1
#define GROW_STEP_GLOW 1.2
#define GROW_STEP_MIN 1.1

struct output_info {
	uint8_t id;
	int16_t x;
	int16_t y;
};

struct client {
	struct list_head head; /* local list */
	struct list_head list; /* global list */
	struct output_info output;
	int16_t x, y;
	uint16_t w, h;
	float div; /* for position calculation */
	uint16_t inc; /* window size increment */
	xcb_window_t win;
	xcb_window_t leader;
	pid_t pid;
	struct screen *scr;
	struct tag *tag;
	uint32_t flags;
	uint32_t crc; /* based on class name */
	uint8_t busy;
	uint8_t pos; /* enum winpos */
	uint64_t ts; /* raise timestamp */
	uint32_t focus_seq;
	uint32_t dock_crc[2]; /* crc of dock's WM_CLASS instance and WM_NAME */
	uint16_t dock_rank; /* position from left, see arrange_dock() */
	uint32_t dock_seq; /* order of appearance */
};

uint32_t focus_seq;

#define list2cli(item) list_entry(item, struct client, head)
#define glob2client(item) list_entry(item, struct client, list)

struct list_head clients; /* keep track of all clients */

struct config {
	xcb_window_t win;
	struct list_head head;
};

#define list2cfg(item) list_entry(item, struct config, head)

struct list_head configs; /* keep track of configured but not mapped windows */

/* config */

enum winpos {
	WIN_POS_FILL = 1,
	WIN_POS_CENTER,
	WIN_POS_TOP_LEFT,
	WIN_POS_TOP_RIGHT,
	WIN_POS_BOTTOM_LEFT,
	WIN_POS_BOTTOM_RIGHT,
	WIN_POS_LEFT_FILL,
	WIN_POS_RIGHT_FILL,
	WIN_POS_TOP_FILL,
	WIN_POS_BOTTOM_FILL,
	WIN_POS_PRESERVE,
};

static uint8_t last_winpos;

enum dir {
	DIR_NEXT = 1,
	DIR_PREV,
};

struct arg {
	struct screen *scr;
	struct client *cli;
	struct keymap *kmap;
	uint32_t data;
};

static void walk_tags(struct arg *);
static void retag_client(struct arg *);
static void next_window(struct arg *);
static void prev_window(struct arg *);
static void raise_client(struct arg *);
static void place_window(struct arg *);
static void grow_window(struct arg *);
static void make_grid(struct arg *);
static void show_window_menu(struct arg *arg);
static void flag_window(struct arg *);
static void pin_window(struct arg *);

struct keymap {
	uint16_t mod;
	xcb_keysym_t sym;
	xcb_keycode_t key;
	char *keyname;
	const char *actname;
	void (*action)(struct arg *);
	uint32_t arg;
	struct list_head head;
	bool allocated;
};

/* built-in default actions */
static struct keymap kmap_def[] = {
	{ MOD, XK_Tab, 0, "mod_tab", "next window",
	  next_window, },
	{ MOD, XK_BackSpace, 0, "mod_backspace", "prev window",
	  prev_window, },
	{ MOD, XK_Return, 0, "mod_return", "raise client",
	  raise_client, 1, },
	{ MOD, XK_u, 0, "mod_u", "retag next",
	  retag_client, DIR_NEXT, },
	{ MOD, XK_y, 0, "mod_y", "retag prev",
	  retag_client, DIR_PREV, },
	{ MOD, XK_o, 0, "mod_o", "next tag",
	  walk_tags, DIR_NEXT, },
	{ MOD, XK_i, 0, "mod_i", "prev tag",
	  walk_tags, DIR_PREV, },
	{ SHIFT, XK_F5, 0, "shift_f5", "top-left",
	  place_window, WIN_POS_TOP_LEFT, },
	{ SHIFT, XK_F6, 0, "shift_f6", "top-right",
	  place_window, WIN_POS_TOP_RIGHT, },
	{ SHIFT, XK_F7, 0, "shift_f7", "bottom-left",
	  place_window, WIN_POS_BOTTOM_LEFT, },
	{ SHIFT, XK_F8, 0, "shift_f8", "bottom-right",
	  place_window, WIN_POS_BOTTOM_RIGHT, },
	{ SHIFT, XK_F10, 0, "shift_f10", "center",
	  place_window, WIN_POS_CENTER, },
	{ MOD, XK_F1, 0, "mod_f1", "grow",
	  grow_window, WIN_POS_PRESERVE, },
	{ MOD, XK_F5, 0, "mod_f5", "fill left",
	  place_window, WIN_POS_LEFT_FILL, },
	{ MOD, XK_F6, 0, "mod_f6", "fill right",
	  place_window, WIN_POS_RIGHT_FILL, },
	{ MOD, XK_F7, 0, "mod_f7", "fill top",
	  place_window, WIN_POS_TOP_FILL, },
	{ MOD, XK_F8, 0, "mod_f8", "fill bottom",
	  place_window, WIN_POS_BOTTOM_FILL, },
	{ MOD, XK_F9, 0, "mod_f9", "full screen",
	  place_window, WIN_POS_FILL, },
	{ MOD, XK_F10, 0, "mod_f10", "top window",
	  pin_window, },
	{ MOD, XK_F3, 0, "mod_f3", "make grid",
	  make_grid, },
	{ MOD, XK_F4, 0, "mod_f4", "show window menu",
	  show_window_menu, },
	{ MOD, XK_w, 0, "mod_w", "show window menu",
	  show_window_menu, },
	{ MOD, XK_F2, 0, "mod_f2", "flag window",
	  flag_window, },
	{ SHIFT, XK_Delete, 0, "shift_delete", "raise client",
	  raise_client, 1, },
};

#define list2keymap(item) list_entry(item, struct keymap, head)

static struct list_head keymap;

/* defaults */

enum coloridx {
	// Indexed colors.
	COLOR_0,
	COLOR_1,
	// These should follow indexed colors.
	NORMAL_FG,
	NORMAL_BG,
	ACTIVE_FG,
	ACTIVE_BG,
	ALERT_FG,
	ALERT_BG,
	NOTICE_FG,
	NOTICE_BG,
	BORDER_FG,
	FOCUS_FG,
	TITLE_FG,
	TOOLBOX_FG,
	TOOLBOX_BG,
	POPUP_BC,
	// Keep it last.
	MAX_COLORS,
};

struct color {
	const char *fname;
	uint32_t val;
	uint32_t def;
};

static struct color defcolors[] = {
	{ "color0", 0, 0xa0a0a0 },
	{ "color1", 0, 0x90ae2b },
	{ "normal-fg", 0, 0xa0a0a0 },
	{ "normal-bg", 0, 0x202020 },
	{ "active-fg", 0, 0xc0c0c0 },
	{ "active-bg", 0, 0x41749c },
	{ "alert-fg", 0, 0xc32d2d },
	{ "alert-bg", 0, 0x90ae2b },
	{ "notice-fg", 0, 0x101010 },
	{ "notice-bg", 0, 0x90ae2b },
	{ "border-fg", 0, 0x444444 },
	{ "focus-fg", 0, 0x41749c },
	{ "title-fg", 0, 0x90ae2b },
	{ "toolbox-fg", 0, 0x000000 },
	{ "toolbox-bg", 0, 0x90ae2b },
	{ "popup-bc", 0, 0x41749c },
	{ NULL, 0, 0 },
};

static uint16_t menu_w;
static uint16_t menu_h;
static struct text *menu_text;

static const char *div_icon = DIV_ICON;
static uint16_t div_icon_len = sizeof(DIV_ICON) - 1;
static uint16_t div_w;
static uint16_t div_h;
static struct text *div_text;

static uint16_t font_size = DEFAULT_FONT_SIZE;
static fontid_t text_font = INVALID_FONT_ID;
static fontid_t icon_font = INVALID_FONT_ID;

static char *menu_icon;
static uint8_t menu_icon_len;
static uint16_t panel_height;
static uint16_t panel_space;
static int16_t panel_text_y;
static uint8_t panel_top;
static uint8_t tag_rect_y;
static uint8_t tag_rect_h;
static uint8_t tag_text_margin = 2;
static xcb_timestamp_t tag_time;
static xcb_timestamp_t toolbox_time;

/* globals */

enum winstatus {
	WIN_STATUS_UNKNOWN,
	WIN_STATUS_HIDDEN,
	WIN_STATUS_VISIBLE,
	WIN_STATUS_MAX,
};

static xcb_connection_t *dpy;
static uint8_t disp;
static bool shutdown;

static xcb_atom_t a_state;
static xcb_atom_t a_client_list;
static xcb_atom_t a_systray;
static xcb_atom_t a_active_win;
static xcb_atom_t a_has_vt;
static xcb_atom_t a_embed_info;
static xcb_atom_t a_net_wm_name;
static xcb_atom_t a_net_wm_pid;
static xcb_atom_t a_leader;
static xcb_atom_t a_protocols;
static xcb_atom_t a_delete_win;
static xcb_atom_t a_maximize_win;
static xcb_atom_t a_net_wm_state;
static xcb_atom_t a_fullscreen;
static xcb_atom_t a_hidden;
static xcb_atom_t a_usertime;
static xcb_atom_t a_ping;
static xcb_atom_t a_fwm_window_bc;
static xcb_atom_t a_fwm_window_flags;
static xcb_atom_t a_fwm_dock_width; /* width fwm-dock wants, see dock.c */

static strlen_t actname_max = UCHAR_MAX - 1;

static const char *homedir;
static uint8_t homelen;

static uint8_t randrbase;

static void scan_clients(bool rescan);
static void focus_tag(struct screen *scr, struct tag *tag);

/* ... and the mess begins */

static inline long get_thread_id(void)
{
#ifdef SYS_gettid
	return syscall(SYS_gettid);
#else
	return (long)gettid();
#endif
}

static inline uint32_t get_color(uint8_t idx)
{
	if (idx >= MAX_COLORS) {
		return defcolors[0].val;
	} else {
		return defcolors[idx].val;
	}
}

static void set_window_property(xcb_window_t win, xcb_atom_t atom, uint32_t val)
{
	xcb_change_property(
		dpy,
		XCB_PROP_MODE_REPLACE,
		win,
		atom,
		XCB_ATOM_CARDINAL,
		32, // format: 32-bit items
		1, // item count
		&val
		);
}

static uint32_t get_window_property(xcb_window_t win, xcb_atom_t atom)
{
	uint32_t val;
	xcb_get_property_cookie_t c = xcb_get_property(
				dpy,
				0, // delete: don't delete it.
				win,
				atom,
				XCB_ATOM_CARDINAL, // expected type.
				0, // offset, in 32-bit units.
				1 // length, in 32-bit units.
				);
	xcb_get_property_reply_t *r = xcb_get_property_reply(dpy, c, NULL);

	if (r == NULL) {
		return 0;
	} else if (r->type != XCB_ATOM_CARDINAL || r->format != 32 ||
	 xcb_get_property_value_length(r) != (int)sizeof(uint32_t)) {
		free(r); /* e.g. property is not set */
		return 0;
	}

	memcpy(&val, xcb_get_property_value(r), sizeof(val));
	free(r);
	return val;
}

static inline void set_window_bc(xcb_window_t win, uint32_t val)
{
	set_window_property(win, a_fwm_window_bc, val);
}

static inline uint32_t get_window_bc(xcb_window_t win)
{
	return get_window_property(win, a_fwm_window_bc);
}

static inline void set_window_flags(xcb_window_t win, uint32_t val)
{
	set_window_property(win, a_fwm_window_flags, val);
}

static inline uint32_t get_window_flags(xcb_window_t win)
{
	return get_window_property(win, a_fwm_window_flags);
}

// Suppress bad window error for operations on a non-existing windows
// where returned error value is "BadWindow".
//
#define xcb_check2(xcb_fn) {\
	xcb_void_cookie_t cookie__ = xcb_fn;\
	xcb_generic_error_t *error__;\
	if ((error__ = xcb_request_check(dpy, cookie__)) != NULL) {\
		free(error__);\
	}\
}

#define xcb_check(xcb_fn) { xcb_fn; }

static void crash_handler(int sig)
{
#ifdef __GLIBC__
	const char msg[] = "Fatal signal; stack trace:\n";
	write(STDERR_FILENO, msg, sizeof msg - 1);

	void *frames[64];
	int count = backtrace(frames, 64);
	backtrace_symbols_fd(frames, count, STDERR_FILENO);

	_exit(128 + sig);
#else
	(void)sig;
#endif
}

static void setvar(const char *var, const char *val)
{
	FILE *f;
	char *path;
	size_t size = sizeof(FWM_SHARED_DIR "/") + strlen(var);

	if ((path = calloc(1, size)) == NULL) {
		ee("failed to allocate %zu bytes for shmvar, %s\n", size,
			strerror(errno));
		return;
	}

	snprintf(path, size, FWM_SHARED_DIR "/%s", var);
	if ((f = fopen(path, "w")) == NULL) {
		ee("failed to open file '%s', %s\n", path, strerror(errno));
		goto out;
	}

	if (fputs(val, f) < 0) {
		ee("failed to set '%s', %s\n", var, strerror(errno));
	}
	dd("set '%s' to '%s'\n", path, val);

out:
	free(path);
	fclose(f);
}

static void get_sprop(struct sprop *ret, xcb_window_t win,
		      enum xcb_atom_enum_t atom, uint32_t len)
{
	xcb_get_property_cookie_t c;

	c = xcb_get_property(dpy, 0, win, atom, XCB_GET_PROPERTY_TYPE_ANY, 0, len);
	ret->ptr = xcb_get_property_reply(dpy, c, NULL);
	if (!ret->ptr) {
		ret->str = NULL;
		ret->len = 0;
	} else {
		ret->str = xcb_get_property_value(ret->ptr);
		ret->len = xcb_get_property_value_length(ret->ptr);
	}
}

struct gamma_info {
	size_t size;

	uint16_t *r;
	uint16_t *g;
	uint16_t *b;

	float red;
	float green;
	float blue;

	void *data;
};

/**
 * Inspired by xrandr/xrandr.c implementation
 */
static uint16_t find_last_non_clamped(uint16_t *array, size_t size)
{
	size_t i;

	for (i = size - 1; i > 0; i--) {
		if (array[i] < 0xffff) {
			return i;
		}
	}
	return 0;
}

static inline
double calc_gamma_brightness(double i1, double v1, double i2, double v2)
{
	if (i1 == 0 || v1 == 0 || i2 == 0 || v2 == 0)
		return 0;

	return exp((log(v2) * log(i1) - log(v1) * log(i2)) / log(i1 / i2));
}

static inline
double calc_gamma_color(double c, double last_c, double brightness, double size)
{
	if (c == 0 || brightness == 0 || size == 0)
		return 0;

	return log(c / brightness / 65535.) / log((last_c / 2. + 1.) / size);
}

static size_t get_crtc_gamma_size(xcb_randr_crtc_t crtc)
{
	size_t size = 0;
	xcb_randr_get_crtc_gamma_size_reply_t *r;
	xcb_randr_get_crtc_gamma_size_cookie_t c;

	c = xcb_randr_get_crtc_gamma_size_unchecked(dpy, crtc);
	r = xcb_randr_get_crtc_gamma_size_reply(dpy, c, NULL);

	if (!r) {
		ww("--> Gamma correction table is not available\n");
		return 0;
	} else if (r->size == 0) {
		ww("--> Gamma correction table is 0\n");
		goto out;
	} else if (r->size > 0xffff) {
		ww("--> Gamma correction table is too large\n");
		goto out;
	}

	size = r->size;
out:
	free(r);
	return size;
}

static void get_crtc_gamma(xcb_randr_crtc_t crtc, struct gamma_info *gamma)
{
	xcb_generic_error_t *e;
	xcb_randr_get_crtc_gamma_reply_t *r;
	xcb_randr_get_crtc_gamma_cookie_t c;

	gamma->data = NULL;
	errno = 0;
	c = xcb_randr_get_crtc_gamma(dpy, crtc);
	r = xcb_randr_get_crtc_gamma_reply(dpy, c, &e);
	if (e != NULL) {
		ee("get crtc %u gamma err %d\n", crtc, e->error_code);
		free(r);
		return;
	}

	gamma->r = xcb_randr_get_crtc_gamma_red(r);
	gamma->g = xcb_randr_get_crtc_gamma_green(r);
	gamma->b = xcb_randr_get_crtc_gamma_blue(r);
	gamma->data = r;
}

static bool init_gamma(xcb_randr_crtc_t crtc, struct gamma_info *gamma)
{
	float i1;
	float v1;
	float i2;
	float v2;
	int middle;
	uint16_t last_best;
	uint16_t last_red;
	uint16_t last_green;
	uint16_t last_blue;
	uint16_t *best_array;

	gamma->r = NULL;
	gamma->g = NULL;
	gamma->b = NULL;
	gamma->data = NULL;

	gamma->size = get_crtc_gamma_size(crtc);
	if (gamma->size == 0) {
		return false;
	}

	get_crtc_gamma(crtc, gamma);
	if (gamma->r == NULL || gamma->g == NULL || gamma->b == NULL) {
		return false;
	}

	if (gamma->red == 0) {
	    gamma->red = 1.f;
	}
	if (gamma->green == 0) {
	    gamma->green = 1.f;
	}
	if (gamma->blue == 0) {
	    gamma->blue = 1.f;
	}

	last_red = find_last_non_clamped(gamma->r, gamma->size);
	last_green = find_last_non_clamped(gamma->g, gamma->size);
	last_blue = find_last_non_clamped(gamma->b, gamma->size);
	best_array = gamma->r;
	last_best = last_red;

	if (last_green > last_best) {
		last_best = last_green;
		best_array = gamma->g;
	}

	if (last_blue > last_best) {
		last_best = last_blue;
		best_array = gamma->b;
	}

	if (last_best == 0) {
		last_best = 1;
	}

	middle = last_best / 2;
	i1 = (middle + 1.f) / gamma->size;
	v1 = best_array[middle] / 65535.f;
	i2 = (last_best + 1.f) / gamma->size;
	v2 = best_array[last_best] / 65535.f;

	if (v2 < .0001f) { /* The screen is black */
		gamma->red = 1.f;
		gamma->green = 1.f;
		gamma->blue = 1.f;
	} else {
		float brightness;
		if ((last_best + 1) == gamma->size) {
			brightness = v2;
		} else {
			brightness = calc_gamma_brightness(i1, v1, i2, v2);
		}

		gamma->red = calc_gamma_color(gamma->r[last_red / 2],
			last_red, brightness, gamma->size);

		gamma->green = calc_gamma_color(gamma->g[last_green / 2],
			last_green, brightness, gamma->size);

		gamma->blue = calc_gamma_color(gamma->b[last_blue / 2],
			last_blue, brightness, gamma->size);
	}

	return true;
}

static inline
uint16_t calc_gamma(float c, float brightness, size_t i, float k)
{
	return fmin(pow(i / k, c) * brightness, 1.f) * k;
}

static void set_crtc_brightness(xcb_randr_crtc_t crtc, float brightness)
{
	struct gamma_info gamma;
	float red;
	float green;
	float blue;
	float k;
	int shift;
	xcb_generic_error_t *e;
	xcb_void_cookie_t c;
	size_t i;

	if (!init_gamma(crtc, &gamma)) {
		return;
	}

	red = 1.f / gamma.red;
	green = 1.f / gamma.green;
	blue = 1.f / gamma.blue;
	k = gamma.size - 1.f;
	shift = 16 - (ffs(gamma.size) - 1);

	for (i = 0; i < gamma.size; i++) {
		if (red == 1.f && brightness == 1.f) {
			gamma.r[i] = i;
		} else {
			gamma.r[i] = calc_gamma(red, brightness, i, k);
		}

		if (green == 1.f && brightness == 1.f) {
			gamma.g[i] = i;
		} else {
			gamma.g[i] = calc_gamma(green, brightness, i, k);
		}

		if (blue == 1.f && brightness == 1.f) {
			gamma.b[i] = i;
		} else {
			gamma.b[i] = calc_gamma(blue, brightness, i, k);
		}

		gamma.r[i] <<= shift;
		gamma.g[i] <<= shift;
		gamma.b[i] <<= shift;
	}

	c = xcb_randr_set_crtc_gamma(dpy, crtc, gamma.size,
		gamma.r, gamma.g, gamma.b);

	e = xcb_request_check(dpy, c);
	if (e) {
		ee("set crtc %u gamma err %d\n", crtc, e->error_code);
	}

	free(gamma.data);
}

static void set_root_brightness(float brightness)
{
	struct list_head *cur;
	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		tt("--> set brightness %f\n", brightness);
		set_crtc_brightness(scr->crtc, brightness);
	}
}

/*
 * y = .5 / (sin(x) * sin(x)) - .5
 */
static void root_fade_in(uint32_t speed, struct screen *scr)
{
	float x = 2.f;
	float y = 0;
	do {
		if (scr)
			set_crtc_brightness(scr->crtc, y);
		else
			set_root_brightness(y);

		usleep(speed);
		y = .5f / (sin(x) * sin(x)) - .5f;
		x += .05f;
	} while (y < 1.f);

	if (scr)
		set_crtc_brightness(scr->crtc, 1.f);
	else
		set_root_brightness(1.f);
}

static void select_default_screen(void)
{
	struct list_head *cur;
	xcb_randr_get_output_primary_reply_t *r;
	xcb_randr_get_output_primary_cookie_t c;

	c = xcb_randr_get_output_primary_unchecked(dpy, rootscr->root);
	r = xcb_randr_get_output_primary_reply(dpy, c, NULL);

	if (!r)
		return;

	defscr = NULL;
	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->out == r->output) {
			ii("default screen %u '%s'\n", scr->id, scr->name);
			defscr = scr;
			break;
		}
	}

	if (!defscr)
		defscr = list2screen(screens.next); /* use very first one */

	free(r);
}

static pid_t win2pid(xcb_window_t win)
{
	pid_t pid;
	struct sprop prop;

	get_sprop(&prop, win, a_net_wm_pid, 1);
	if (!prop.ptr)
		return 0;

	pid = 0;
	if (prop.ptr->type == XCB_ATOM_CARDINAL && prop.ptr->format == 32)
		pid = *((pid_t *) xcb_get_property_value(prop.ptr));

	free(prop.ptr);
	return pid;
}

static struct client *win2cli(xcb_window_t win)
{
	struct list_head *cur;

	list_walk(cur, &clients) {
		struct client *cli = glob2client(cur);
		if (cli->win == win) {
			return cli;
		}
	}

	return NULL;
}

static uint64_t time_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC_COARSE, &t);
	return (t.tv_sec * 1000000000 + t.tv_nsec) / 1000; /* us */
}

static enum winstatus window_status(xcb_window_t win)
{
	enum winstatus status;
	xcb_get_window_attributes_cookie_t c;
	xcb_get_window_attributes_reply_t *a;

	if (win == XCB_WINDOW_NONE)
		return WIN_STATUS_UNKNOWN;

	c = xcb_get_window_attributes(dpy, win);
	a = xcb_get_window_attributes_reply(dpy, c, NULL);
	if (!a)
		status = WIN_STATUS_UNKNOWN;
	else if (a->map_state != XCB_MAP_STATE_VIEWABLE)
		status = WIN_STATUS_HIDDEN;
	else
		status = WIN_STATUS_VISIBLE;

	free(a);

	if (status != WIN_STATUS_UNKNOWN) { /* do some sanity check */
		xcb_get_geometry_cookie_t c = xcb_get_geometry(dpy, win);
		xcb_get_geometry_reply_t *g;
		g = xcb_get_geometry_reply(dpy, c, NULL);
		if (!g)
			status = WIN_STATUS_UNKNOWN;
		free(g);
	}

	return status;
}

static struct client *front_client(struct tag *tag)
{
	if (tag == NULL || list_empty(&tag->clients))
		return NULL;
	else
		return list2cli(tag->clients.prev);
}

#ifndef TRACE
#define trace_tag_windows(tag) ;
#else
#define trace_tag_windows(tag) {\
	struct list_head *cur__;\
	struct client *front__ = front_client(tag);\
	ii("tag %s, clients %p | %s\n", tag->name, &tag->clients, __func__);\
	if (front__) {\
		list_walk(cur__, &tag->clients) {\
			struct client *tmp__ = list2cli(cur__);\
			if (tmp__ == front__) {\
				ii(" cli %p win %#x *\n", tmp__, tmp__->win);\
			} else {\
				ii(" cli %p win %#x\n", tmp__, tmp__->win);\
			}\
		}\
	}\
}
#endif

static void clear_area(xcb_window_t win, xcb_gcontext_t gc, struct area *area)
{
	xcb_change_gc(dpy, gc, XCB_GC_FOREGROUND, &area->color);
	xcb_poly_fill_rectangle(dpy, win, gc, 1, &area->rect);
}

static void draw_panel_text(struct panel *panel, struct text *text)
{
	struct xcb xcb;

	if (!text || panel->win == XCB_WINDOW_NONE || panel->gc == XCB_NONE)
		return;

	xcb.dpy = dpy;
	xcb.win = panel->win;
	xcb.gc = panel->gc;

	draw_text_xcb(&xcb, text);
}

static inline void free_window_title(struct sprop *title)
{
	free(title->ptr);
	title->ptr = NULL;
	title->len = 0;
}

static uint8_t get_window_title(xcb_window_t win, struct sprop *title)
{
	get_sprop(title, win, a_net_wm_name, UINT8_MAX);
	if (!title->ptr || !title->len) {
		get_sprop(title, win, XCB_ATOM_WM_NAME, UCHAR_MAX);
		if (!title->ptr || !title->len)
			return 0;
	}

	return 1;
}

static void print_title(struct screen *scr, xcb_window_t win)
{
	struct sprop title;
	int16_t x;
	uint16_t w, h;
	struct area area;

	if (fresh_start)
		return;
	else if (scr->panel.win == XCB_WINDOW_NONE || scr->panel.gc == XCB_NONE)
		return; /* nothing to do here */

	area.color = get_color(NORMAL_BG);
	area.rect.x = scr->items[PANEL_AREA_TITLE].x;
	area.rect.y = 0;
	area.rect.width = scr->items[PANEL_AREA_DOCK].x;
	area.rect.height = panel_height;
	clear_area(scr->panel.win, scr->panel.gc, &area);

	if (win == XCB_WINDOW_NONE)
		return;

	get_sprop(&title, win, a_net_wm_name, UINT_MAX);
	if (!title.ptr || !title.len) {
		get_sprop(&title, win, XCB_ATOM_WM_NAME, UCHAR_MAX);
		if (!title.ptr || !title.len)
			goto out;
	}

	set_text_str(scr->panel.text, title.str, title.len);
	get_text_size(scr->panel.text, &w, &h);

	if (w <= scr->items[PANEL_AREA_TITLE].w) {
		set_text_fade(scr->panel.text, 0);
	} else {
		do {
			set_text_str(scr->panel.text, title.str, title.len--);
			get_text_size(scr->panel.text, &w, &h);
		} while (w > scr->items[PANEL_AREA_TITLE].w);

		set_text_fade(scr->panel.text, title.len / 3);
	}

	x = scr->items[PANEL_AREA_TITLE].x + panel_space;
	set_text_pos(scr->panel.text, x, panel_text_y);
	set_text_color(scr->panel.text, get_color(TITLE_FG), area.color);
	draw_panel_text(&scr->panel, scr->panel.text);

out:
	set_text_str(scr->panel.text, NULL, 0);
	free(title.ptr);
}

static xcb_window_t window_leader(xcb_window_t win)
{
	xcb_window_t ret = XCB_WINDOW_NONE;
	xcb_get_property_cookie_t c;
	xcb_get_property_reply_t *r;

	c = xcb_get_property(dpy, 0, win, a_leader, XCB_ATOM_WINDOW, 0, 1);
	r = xcb_get_property_reply(dpy, c, NULL);
	if (r && r->length != 0) {
		ret = *(xcb_window_t *) xcb_get_property_value(r);
		if (ret == win)
			ret = XCB_WINDOW_NONE;
	}

	free(r);
	return ret;
}

static void border_color(xcb_window_t win, uint32_t color)
{
	uint32_t val[1] = { color, };
	uint16_t mask = XCB_CW_BORDER_PIXEL;
	xcb_change_window_attributes(dpy, win, mask, val);
}

static void border_width(xcb_window_t win, uint16_t width)
{
	uint32_t val[1] = { width, };
	uint16_t mask = XCB_CONFIG_WINDOW_BORDER_WIDTH;
	xcb_configure_window(dpy, win, mask, val);
}

static void update_head(struct client *cli)
{
	list_del(&cli->head);
	list_add(&cli->tag->clients, &cli->head);
}

static void init_motion(xcb_window_t win)
{
	motion = true;
	xcb_grab_pointer(dpy, 0, rootscr->root,
			 XCB_EVENT_MASK_POINTER_MOTION |
			 XCB_EVENT_MASK_BUTTON_RELEASE,
			 XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
			 win, XCB_NONE, XCB_CURRENT_TIME);
}

static struct screen *coord2scr(int16_t x, int16_t y)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (scr->x <= x && x <= (scr->x + scr->w - 1) &&
		    scr->y <= y && y <= (scr->y + scr->h + panel_height)) {
			return scr;
		}
	}

	return defscr;
}

static bool pointer2coord(int16_t *x, int16_t *y, xcb_window_t *win)
{
	xcb_query_pointer_cookie_t c;
	xcb_query_pointer_reply_t *r;
	xcb_window_t child;

	c = xcb_query_pointer(dpy, rootscr->root);
	r = xcb_query_pointer_reply(dpy, c, NULL);

	if (!r) {
		*win = XCB_WINDOW_NONE;
		return false;
	}

	*x = r->root_x;
	*y = r->root_y;
	child = r->child;
	free(r);

	if (win) {
		if (child == XCB_WINDOW_NONE) {
			return false;
		} else if (window_status(child) != WIN_STATUS_VISIBLE) {
			ww("ignore win %#x @%d,%d\n", child, *x, *y);
			*win = XCB_WINDOW_NONE;
		} else {
			dd("child win %#x @%d,%d\n", child, *x, *y);
			*win = child;
		}
	}

	return true;
}

static struct screen *pointer2scr(void)
{
	int16_t x;
	int16_t y;

	if (!pointer2coord(&x, &y, NULL)) {
		curscr = defscr;
	} else {
		curscr = coord2scr(x, y);
	}

	return curscr;
}

static struct screen *get_current_screen(void)
{
	return pointer2scr();
}

static xcb_window_t pointer2win(void)
{
	int16_t x;
	int16_t y;
	xcb_window_t win;

	if (!pointer2coord(&x, &y, &win)) {
		return XCB_WINDOW_NONE;
	}

	curscr = coord2scr(x, y);
	return win;
}

static void warp_pointer(xcb_window_t win, int16_t x, int16_t y)
{
	/* generates enter notify event */
	xcb_warp_pointer(dpy, XCB_NONE, win, 0, 0, 0, 0, x, y);
}

static void center_pointer(struct client *cli)
{
	int16_t x;
	int16_t y;
	uint8_t offset;

	if (cli->flags & CLI_FLG_POPUP) {
		return;
	}

	offset = BORDER_WIDTH * 2;
	x = (cli->w / 2 + offset) - MIN_WIN_WIDTH;
	y = (cli->h / 2 + offset) - MIN_WIN_WIDTH;
	warp_pointer(cli->win, x, y);
}

static void restore_window(xcb_window_t win, struct screen **scr,
	struct tag **tag, int16_t *x, int16_t *y)
{
	struct list_head *cur;
	FILE *f;
	char path[homelen + sizeof("/.session/0xffffffffffffffff")];
	struct wininfo info;

	*scr = NULL;
	*tag = NULL;
	sprintf(path, "%s/.session/%#x", homedir, win);

	if (!(f = fopen(path, "r"))) {
		tt("skip restore win %#x, %s\n", win, strerror(errno));
		return;
	}

	memset(&info, 0, sizeof(info));
	fread(&info, sizeof(info), 1, f); /* continue with 0,0 upon failure */
	fclose(f);

	list_walk(cur, &screens) {
		struct screen *tmp = list2screen(cur);
		if (info.scr_id == tmp->id) {
			*scr = tmp;
			break;
		}
	}

	if (!*scr)
		return;

	list_walk(cur, &(*scr)->tags) {
		struct tag *tmp = list2tag(cur);
		if (info.tag_id == tmp->id) {
			*tag = tmp;
			*x = (*scr)->x + info.x;
			*y = (*scr)->y + info.y;

			tt("restore win %#x (%d %d) scr %d (%d %d) tag %d '%s'\n",
			   win, info.x, info.y,
			   (*scr)->id, (*scr)->x, (*scr)->y,
			   (*tag)->id, (*tag)->name);
			return;
		}
	}
}

static void store_window(xcb_window_t win, struct wininfo *info)
{
	FILE *f;
	char path[homelen + sizeof("/.session/0xffffffffffffffff")];

	sprintf(path, "%s/.session/%#x", homedir, win);

	if (info == NULL) {
		errno = 0;
		unlink(path);
		tt("clean %s, errno=%d\n", path, errno);
		return;
	}

	if (!(f = fopen(path, "w+"))) {
		ee("fopen(%s) failed, %s\n", path, strerror(errno));
		return;
	}

	errno = 0;
	fwrite((void *)info, sizeof(*info), 1, f); /* ignore errors */
	fclose(f);
}

static void store_client(struct client *cli, uint8_t clean)
{
	struct wininfo info;

	if (window_status(cli->win) == WIN_STATUS_UNKNOWN) { /* gone */
		clean = 1;
	} else if (!cli->scr || !cli->tag) {
		clean = 1;
	} else if (cli->flags & CLI_FLG_POPUP) {
		return;
	}

	if (clean) {
		store_window(cli->win, NULL);
		tt("clean win %#x\n", cli->win);
	} else {
		info.scr_id = cli->scr->id;
		info.tag_id = cli->tag->id;
		info.x = cli->x - cli->scr->x;
		info.y = cli->y - cli->scr->y;
		store_window(cli->win, &info);
		tt("store win %#x (%d %d) scr %d (%d %d) tag %d '%s'\n",
		   cli->win, info.x, info.y,
		   cli->scr->id, cli->scr->x, cli->scr->y,
		   cli->tag->id, cli->tag->name);
	}
}

static void store_clients()
{
	struct list_head *scr_head;
	struct list_head *cli_head;

	list_walk(scr_head, &screens) {
		struct screen *scr = list2screen(scr_head);
		list_walk(cli_head, &scr->tag->clients) {
			store_client(list2cli(cli_head), 0);
		}
	}
}

static void space_halfh(struct screen *scr, uint16_t y, float div)
{
	scr->tag->space.x = scr->x;
	scr->tag->space.y = y;
	scr->tag->space.w = scr->w;
	scr->tag->space.h = scr->h - scr->h / div;
}

static void space_halfw(struct screen *scr, uint16_t x, float div)
{
	scr->tag->space.x = x;
	scr->tag->space.y = scr->top;
	scr->tag->space.w = scr->w - scr->w / div;
	scr->tag->space.h = scr->h;
}

static void space_fullscr(struct screen *scr)
{
	scr->tag->space.x = scr->x;
	scr->tag->space.y = scr->top;
	scr->tag->space.w = scr->w;
	scr->tag->space.h = scr->h;
}

static void forget_client(struct tag *tag, struct client *cli)
{
	if (cli == tag->anchor) {
		tag->anchor = NULL;
		space_fullscr(curscr);
	}
}

static void release_client(struct client **cli)
{
	store_client(*cli, 1);
	list_del(&(*cli)->head);
	list_del(&(*cli)->list);
	free(*cli);
	*cli = NULL;
}

static void free_client(struct client **ptr)
{
	struct client *cli = *ptr;
	struct list_head *cur;

	dd("free cli %p win %#x | prev %p next %p\n", cli, cli->win,
	   cli->head.prev, cli->head.next);

	list_walk(cur, &curscr->tags) {
		struct tag *tag = list2tag(cur);
		forget_client(tag, cli);
	}

	release_client(ptr);
}

#if 0
static void ping_window(xcb_window_t win, xcb_timestamp_t time)
{
	xcb_client_message_event_t e = { 0 };

	e.response_type = XCB_CLIENT_MESSAGE;
	e.window = win;
	e.type = a_protocols;
	e.format = 32;
	e.data.data32[0] = a_ping;
	e.data.data32[1] = time;
	e.data.data32[2] = win;

	ii("> ping win %#x time %u (%d)\n", win, time, a_ping);
	xcb_send_event(dpy, 0, win, XCB_EVENT_MASK_NO_EVENT, (const char *) &e);
	xcb_flush(dpy);
}
#endif

static struct client *pid2cli(pid_t pid)
{
	struct list_head *cur;

	list_walk(cur, &clients) {
		struct client *cli = glob2client(cur);

		if (cli->pid == pid)
			return cli;
	}

	return NULL;
}

#ifndef VERBOSE
#define trace_screen_metrics(scr) do {} while(0)
#else
#define trace_screen_metrics(scr)\
	ii("%s: screen %d geo %dx%d+%d+%d\n", __func__, scr->id, scr->w,\
	   scr->h, scr->x, scr->y)
#endif

static struct client *dock2cli(struct screen *scr, xcb_window_t win)
{
	struct list_head *cur;

	list_walk(cur, &scr->dock) {
		struct client *cli = list2cli(cur);

		if (cli->win == win)
			return cli;
	}

	return NULL;
}

static struct client *tag2cli(struct tag *tag, xcb_window_t win)
{
	struct list_head *cur;

	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);

		if (cli->win == win)
			return cli;
	}

	return NULL;
}

static struct tag *find_last_tag(struct screen *scr)
{
	struct list_head *cur;
	struct tag *tag;

	if (list_empty(&scr->tags)) {
		return NULL;
	}

	list_walk(cur, &scr->tags) {
		tag = list2tag(cur);
	}

	return tag;
}

static struct client *pointer2cli(void)
{
	struct list_head *head;
	xcb_window_t win = pointer2win();

	if (curscr->tag == NULL) {
		if ((curscr->tag = find_last_tag(curscr)) == NULL) {
			return NULL;
		}
		focus_tag(curscr, curscr->tag);
	}

	list_walk(head, &curscr->tag->clients) {
		struct client *cli = list2cli(head);
		if (cli == NULL || cli->flags & CLI_FLG_POPUP) {
			return NULL;
		} else if (cli->win == win) {
			return cli;
		}
	}

        return NULL;
}

static void unfocus_window(xcb_window_t win)
{
	if (win == XCB_WINDOW_NONE) {
		return;
	}

	border_color(win, get_color(BORDER_FG));
	xcb_flush(dpy);
}

static void focus_window(xcb_window_t win)
{
	if (fresh_start) {
		return;
	}

	border_color(win, get_color(FOCUS_FG));
	xcb_change_property(dpy, XCB_PROP_MODE_REPLACE, rootscr->root,
		a_active_win, XCB_ATOM_WINDOW, 32, 1, &win);
	xcb_set_input_focus(dpy, XCB_NONE, win, XCB_CURRENT_TIME);
	print_title(curscr, win);
}

static void focus_client(struct client *cli)
{
	cli->focus_seq = focus_seq++;
	focus_window(cli->win);
}

static xcb_window_t last_focused_window(struct tag *tag)
{
	uint32_t seq = 0;
	xcb_window_t win = XCB_WINDOW_NONE;
	struct list_head *cur;

	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);
		if (seq < cli->focus_seq) {
			seq = cli->focus_seq;
			win = cli->win;
		}
	}

	return win;
}

static void raise_window(xcb_window_t win)
{
	if (!fresh_start) {
		uint32_t val[1] = { XCB_STACK_MODE_ABOVE, };
		uint16_t mask = XCB_CONFIG_WINDOW_STACK_MODE;
		xcb_configure_window(dpy, win, mask, val);
	}
}

static void center_window_pointer(xcb_window_t win)
{
	int16_t x;
	int16_t y;
	uint8_t offset;
	xcb_get_geometry_reply_t *g;

	g = xcb_get_geometry_reply(dpy, xcb_get_geometry(dpy, win), NULL);
	if (g == NULL) {
		return;
	}

	offset = BORDER_WIDTH * 2;
	x = (g->width / 2 + offset) - MIN_WIN_WIDTH;
	y = (g->height / 2 + offset) - MIN_WIN_WIDTH;
	warp_pointer(win, x, y);
	focus_window(win);
	free(g);
}

static void pin_window(struct arg *arg)
{
	if (arg == NULL || arg->cli == NULL) {
		return;
	}
	if (curscr != NULL && curscr->tag != NULL) {
		curscr->tag->prev = arg->cli;
	}
}

static void print_menu(struct screen *scr)
{
	uint16_t x = scr->items[PANEL_AREA_MENU].x + tag_text_margin;
	int16_t y = get_text_valign(menu_text, panel_height, TEXT_VALIGN_INK);

	set_text_pos(menu_text, x, y);
	draw_panel_text(&scr->panel, menu_text);
}

static void print_tag(struct screen *scr, struct tag *tag, uint8_t flag)
{
	uint32_t fg;
	struct area area;

	if (flag == ITEM_FLG_ACTIVE) {
		fg = get_color(ACTIVE_FG);
		area.color = get_color(ACTIVE_BG);
		tag->flags &= ~(ITEM_FLG_FOCUSED | ITEM_FLG_NORMAL);
	} else if (flag == ITEM_FLG_FOCUSED) {
		fg = get_color(NOTICE_FG);
		area.color = get_color(NOTICE_BG);
		tag->flags &= ~(ITEM_FLG_ACTIVE | ITEM_FLG_NORMAL);
	} else {
		fg = get_color(NORMAL_FG);
		area.color = get_color(NORMAL_BG);
		tag->flags &= ~(ITEM_FLG_FOCUSED | ITEM_FLG_ACTIVE);
	}

	tag->flags |= flag;

	area.rect.x = tag->x;
	area.rect.y = tag_rect_y;
	area.rect.width = tag->w;
	area.rect.height = tag_rect_h;
	clear_area(scr->panel.win, scr->panel.gc, &area);

	set_text_str(scr->panel.tag_text, tag->name, tag->nlen);
	set_text_pos(scr->panel.tag_text, tag->x + tag_text_margin,
	 panel_text_y);
	set_text_color(scr->panel.tag_text, fg, area.color);
	draw_panel_text(&scr->panel, scr->panel.tag_text);
}

static void print_div(struct screen *scr)
{
	uint16_t x = scr->items[PANEL_AREA_DIV].x + tag_text_margin;

	set_text_pos(div_text, x, panel_text_y);
	draw_panel_text(&scr->panel, div_text);
}

static void raise_panel(struct screen *scr)
{
	struct list_head *cur;

	if (scr && scr->panel.win) {
		raise_window(scr->panel.win);

		list_walk(cur, &scr->dock) {
			raise_window((list2cli(cur))->win);
		}
	}
}

static void raise_all_panels(void)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		raise_panel(list2screen(cur));
	}
}

static void redraw_panel(struct screen *scr, struct client *cli, uint8_t raise)
{
	struct area area;
	struct list_head *cur;

	if (scr->panel.gc == XCB_NONE)
		return;

	area.color = get_color(NORMAL_BG);
	area.rect.x = scr->x;
	area.rect.y = 0;
	area.rect.width = scr->w;
	area.rect.height = panel_height;
	clear_area(scr->panel.win, scr->panel.gc, &area);

	print_menu(scr);

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);
		print_tag(scr, tag, tag->flags);
	}

	print_div(scr);

	if (cli)
		print_title(scr, cli->win);

	if (raise)
		raise_panel(scr);
}

static int16_t adjust_x(struct screen *scr, int16_t x, uint16_t w)
{
	if (x < scr->x || x > scr->x + scr->w || x + w > scr->x + scr->w) {
		scr->panel.refresh = 1;
		return scr->x;
	}
	return x;
}

static int16_t adjust_y(struct screen *scr, int16_t y, uint16_t h)
{
	if (y < scr->top || y > scr->top + scr->h || y + h > scr->top + scr->h) {
		scr->panel.refresh = 1;
		return scr->top;
	}
	return y;
}

static uint16_t adjust_w(struct screen *scr, uint16_t w)
{
	if (w > scr->w) {
		scr->panel.refresh = 1;
		return scr->w - 2 * BORDER_WIDTH;
	} else if (w < MIN_WIN_WIDTH) {
		return scr->w / 2 - 2 * BORDER_WIDTH;
	}
	return w;
}

static uint16_t adjust_h(struct screen *scr, uint16_t h)
{
	if (h > scr->h) {
		scr->panel.refresh = 1;
		return scr->h - 2 * BORDER_WIDTH;
	} else if (h < MIN_WIN_HEIGHT) {
		return scr->h / 2 - 2 * BORDER_WIDTH;
	}
	return h;
}

static inline void recalc_client_pos(struct client *cli)
{
	uint32_t val[2];
	uint16_t mask;

	if (cli->output.x < cli->scr->x)
		cli->x += cli->scr->x;
	else if (cli->output.x > cli->scr->x)
		cli->x -= cli->output.x;

	cli->output.x = cli->scr->x;

	if (cli->output.y < cli->scr->y)
		cli->y += cli->scr->y;
	else if (cli->output.y > cli->scr->y)
		cli->y -= cli->output.y;

	cli->output.y = cli->scr->y;

	val[0] = cli->x;
	val[1] = cli->y;
	mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
	xcb_configure_window(dpy, cli->win, mask, val);
}

static void window_moveresize(xcb_window_t win, int16_t x, int16_t y,
 uint16_t w, uint16_t h)
{
	uint32_t val[4];
	uint16_t mask;

	val[0] = x;
	val[1] = y;
	val[2] = w;
	val[3] = h;
	mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
	mask |= XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT;
	xcb_configure_window(dpy, win, mask, val);
}

static void adjust_window_geom(xcb_window_t win, int16_t x, int16_t y,
 uint16_t w, uint16_t h)
{
	if (!curscr)
		return;

	x = adjust_x(curscr, x, w);
	y = adjust_y(curscr, y, h);
	w = adjust_w(curscr, w);
	h = adjust_h(curscr, h);
	window_moveresize(win, x, y, w, h);
}

static void client_moveresize(struct client *cli, int16_t x, int16_t y,
			      uint16_t w, uint16_t h)
{
	if (!(cli->flags & CLI_FLG_DOCK)) {
		/* fit into monitor space */
		x = adjust_x(cli->scr, x, w);
		y = adjust_y(cli->scr, y, h);
		w = adjust_w(cli->scr, w);
		h = adjust_h(cli->scr, h);
	}

	cli->x = x;
	cli->y = y;
	cli->w = w;
	cli->h = h;

	window_moveresize(cli->win, x, y, w, h);

	dd("win %#x new geo %ux%u+%d+%d scr %d cli %p\n", cli->win, cli->w,
	   cli->h, cli->x, cli->y, cli->scr->id, cli);
}

static int toolbox_obscured(struct client *cli, int16_t x, int16_t y)
{
	struct list_head *cur;
	uint16_t d = toolbox.size - 2 * BORDER_WIDTH;

	list_walk(cur, &curscr->tag->clients) {
		struct client *it = list2cli(cur);
		int16_t xx;
		int16_t yy;
		uint16_t ww;
		uint16_t hh;

		if (it == cli)
			continue;

		(it->x < 0) ? (xx = curscr->x) : (xx = it->x);
		(it->y < 0) ? (yy = curscr->y) : (yy = it->y);

		ww = xx + it->w;
		hh = yy + it->h;

		if (cli->ts < it->ts &&
		    x >= xx && x + d <= ww && y >= yy && y + d <= hh) {
			return 1;
		}
	}

	return 0;
}

static bool find_toolbox(struct client *cli)
{
	uint16_t box_size = toolbox.size + TOOLBOX_OFFSET * 2 + BORDER_WIDTH;

	if (!toolbox_obscured(cli, cli->x + cli->w - box_size, cli->y)) {
		toolbox.x = cli->w - box_size;
		toolbox.y = TOOLBOX_OFFSET;
		dd("TOP RIGHT win %#x at (%d %d)\n", cli->win, toolbox.x,
			toolbox.y);
	} else if (!toolbox_obscured(cli, cli->x, cli->y)) {
		toolbox.x = TOOLBOX_OFFSET;
		toolbox.y = TOOLBOX_OFFSET;
		dd("TOP LEFT win %#x at (%d %d)\n", cli->win, toolbox.x,
			toolbox.y);
	} else if (!toolbox_obscured(cli, cli->x + cli->w - box_size,
			cli->y + cli->h - box_size)) {
		toolbox.x = cli->w - box_size;
		toolbox.y = cli->h - box_size;
		dd("BOTTOM RIGHT win %#x at (%d %d)\n", cli->win, toolbox.x,
			toolbox.y);
	} else if (!toolbox_obscured(cli, cli->x,
		cli->y + cli->h - box_size)) {
		toolbox.x = cli->w - box_size;
		toolbox.y = cli->h - box_size;
		dd("BOTTOM LEFT win %#x at (%d %d)\n", cli->win, toolbox.x,
			toolbox.y);
	} else {
		ww("no toolbox for %#x geo (%u %u) (+%d +%d) scr %u tag '%s'\n",
			cli->win, cli->x, cli->y, cli->w, cli->h, cli->scr->id,
			cli->scr->tag->name);
		return false;
	}

	return true;
}

static void draw_toolbox(const char *str, uint8_t len)
{
	struct xcb xcb;
	struct area area;
	uint16_t x;
	int16_t y;
	uint16_t w;
	uint16_t h;

	area.color = get_color(TOOLBOX_BG);
	area.rect.x = 1;
	area.rect.y = 1;
	area.rect.width = toolbox.size - ITEM_V_MARGIN;
	area.rect.height = toolbox.size - ITEM_V_MARGIN;
	clear_area(toolbox.win, toolbox.gc, &area);

	set_text_str(toolbox.text, str, len);
	get_text_size(toolbox.text, &w, &h);

	x = toolbox.size - w;
	if (x % 2)
		x++;
	x /= 2;

	y = get_text_valign(toolbox.text, toolbox.size, TEXT_VALIGN_INK);
	set_text_pos(toolbox.text, x, y);

	xcb.dpy = dpy;
	xcb.win = toolbox.win;
	xcb.gc = toolbox.gc;

	draw_text_xcb(&xcb, toolbox.text);
}

static void destroy_toolbox(void)
{
	if (toolbox.win != XCB_WINDOW_NONE) {
		xcb_destroy_window(dpy, toolbox.win);
		toolbox.cli = NULL;
		toolbox.win = XCB_WINDOW_NONE;
		if (toolbox.gc != XCB_NONE) {
			xcb_free_gc(dpy, toolbox.gc);
			toolbox.gc = XCB_NONE;
		}
	}
}

static void create_toolbox(void)
{
	uint32_t val[2];
	uint32_t mask;

	toolbox.size = panel_height;
	toolbox.win = xcb_generate_id(dpy);
	mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
	val[0] = get_color(TOOLBOX_BG);
	val[1] = XCB_EVENT_MASK_BUTTON_PRESS;
	val[1] |= XCB_EVENT_MASK_BUTTON_RELEASE;
	val[1] |= XCB_EVENT_MASK_LEAVE_WINDOW;
	val[1] |= XCB_EVENT_MASK_KEY_PRESS;
	val[1] |= XCB_EVENT_MASK_KEY_RELEASE;

	xcb_create_window(dpy, XCB_COPY_FROM_PARENT, toolbox.win,
			  rootscr->root, 0, 0, toolbox.size, toolbox.size, 0,
			  XCB_WINDOW_CLASS_INPUT_OUTPUT, rootscr->root_visual,
			  mask, val);

	border_color(toolbox.win, get_color(TOOLBOX_BG));
	border_width(toolbox.win, BORDER_WIDTH);

	mask = XCB_GC_FOREGROUND | XCB_GC_BACKGROUND;
	val[0] = val[1] = get_color(TOOLBOX_FG);
	toolbox.gc = xcb_generate_id(dpy);
	xcb_create_gc(dpy, toolbox.gc, toolbox.win, mask, val);
}

static void show_toolbox(struct client *cli)
{
	const char *str;
	uint8_t len;

	if (!cli || (cli && cli->flags & (CLI_FLG_POPUP | CLI_FLG_EXCLUSIVE))) {
		return;
	}

	destroy_toolbox();

	if (!find_toolbox(cli)) {
		return;
	}

	create_toolbox();
	xcb_reparent_window(dpy, toolbox.win, cli->win, toolbox.x, toolbox.y);

	if (motion) {
		str = BTN_MOVE;
		len = slen(BTN_MOVE);
	} else if (curscr->tag->anchor == cli) {
		str = BTN_FLAG;
		len = slen(BTN_FLAG);
	} else {
		str = BTN_TOOLS;
		len = slen(BTN_TOOLS);
	}

	toolbox.cli = cli;

	raise_window(toolbox.win);
	xcb_map_window(dpy, toolbox.win);
	draw_toolbox(str, len); /* should be called after mapping */
	xcb_flush(dpy);
}

static void focus_root(void)
{
	print_title(curscr, XCB_WINDOW_NONE);
	xcb_set_input_focus(dpy, XCB_NONE, rootscr->root, XCB_CURRENT_TIME);
}

static void focus_any(pid_t pid)
{
	struct arg arg;

	curscr = pointer2scr();

	if (focus_root_) {
		focus_root_ = 0;
		focus_root();
		return;
	}

	arg.cli = NULL;
	arg.kmap = NULL;

	if (pid)
		arg.cli = pid2cli(pid);

	if (arg.cli)
		ii("pid %d win %#x\n", pid, arg.cli->win);
	else if (!arg.cli && !(arg.cli = front_client(curscr->tag)))
		arg.cli = pointer2cli();

	if (arg.cli) {
		if (window_status(arg.cli->win) != WIN_STATUS_VISIBLE) {
			ww("invisible front win %#x\n", arg.cli->win);
			arg.cli = NULL;
		} else {
			dd("front win %#x\n", arg.cli->win);
			raise_client(&arg);
			center_pointer(arg.cli);
			return;
		}
	}

	focus_root();
	warp_pointer(rootscr->root, curscr->x + curscr->w / 2,
		     curscr->top + curscr->h / 2);
}

static void close_client(struct client **ptr)
{
	struct client *cli = *ptr;

	ii("terminate pid %d cli %p win %#x\n", cli->pid, cli, cli->win);

	if (cli->pid)
		kill(cli->pid, SIGTERM);

	free_client(ptr);
}

static void close_window(xcb_window_t win)
{
	uint8_t i;
	struct timespec ts = { 0, 10000000 };
	struct client *cli;
	xcb_client_message_event_t e = { 0 };

	if (win == XCB_WINDOW_NONE) {
		return;
	}

	/* try to close gracefully */

	e.response_type = XCB_CLIENT_MESSAGE;
	e.window = win;
	e.type = a_protocols;
	e.format = 32;
	e.data.data32[0] = a_delete_win;
	e.data.data32[1] = XCB_CURRENT_TIME;

	xcb_send_event(dpy, 0, win, XCB_EVENT_MASK_NO_EVENT, (const char *) &e);
	xcb_flush(dpy);

	if (!(cli = win2cli(win)))
		goto out;

	cli->busy++; /* give client a chance to exit gracefully */

	for (i = 0; i < 50; ++i) { /* wait for 500 ms max */
		if (window_status(win) != WIN_STATUS_VISIBLE) {
			cli->busy = 0;
			break;
		}

		ww("%u: window %#x still open (%u)\n", i, win, cli->busy);
		nanosleep(&ts, NULL);
	}

	if (cli->busy > 2) {
		cli->busy = 0;
		close_client(&cli);
	} else if (!cli->busy) {
		free_client(&cli);
	}

	if (!cli) { /* client closed */
		focus_any(0);
	}

out:
	xcb_flush(dpy);
}

static struct screen *cli2scr(struct client *cli)
{
#if 1
	return cli->scr;
#else
	struct list_head *scr_head;
	struct list_head *cli_head;

	list_walk(scr_head, &screens) {
		struct screen *scr = list2screen(scr_head);
		list_walk(cli_head, &scr->tag->clients) {
			if (cli == list2cli(cli_head))
				return scr;
		}
	}
	return NULL;
#endif
}

static void *task(void *arg)
{
	system((const char *) arg);
	free(arg);
	return NULL;
}

static void run(const char *cmd)
{
	if (!cmd)
		return;

	const char *userhome = getenv("HOME");
	pthread_t t;

	if (userhome) {
		chdir(userhome);
	}

	pthread_create(&t, NULL, task, (void *) cmd);
}

static void spawn_cleanup(int sig)
{
	while (waitpid(-1, NULL, WNOHANG) < 0) {
		if (errno != EINTR)
			break;
	}
}

static void shutdown_wm(int sig)
{
	shutdown = 1;
}

static void spawn(struct arg *arg)
{
	uint16_t len = homelen + sizeof("/keys/ &") + UCHAR_MAX;
	char *cmd;

	if ((cmd = calloc(1, len)) == NULL) {
		return;
	}

	snprintf(cmd, len, "%s/keys/%s &", homedir, arg->kmap->keyname);
	run(cmd);
}

static void autostart(void)
{
	uint16_t len = homelen + sizeof("etc/autostart &");
	char *cmd;

	if ((cmd = calloc(1, len)) == NULL) {
		return;
	}

	snprintf(cmd, len, "%s/etc/autostart &", homedir);
	run(cmd);
}

static void update_current_window_var(xcb_window_t win)
{
	char val[sizeof("4294967295")];

	snprintf(val, sizeof(val), "%u", win);
	setvar("current-window", val);
}

/* run $FWM_HOME/panel/<name> launcher script, see configure.sh */
static void run_panel_script(const char *name)
{
	size_t len = homelen + sizeof("/panel/") + strlen(name);
	char *cmd;

	if (!(cmd = calloc(1, len)))
		return;

	snprintf(cmd, len, "%s/panel/%s", homedir, name);
	run(cmd); /* in its own thread, frees cmd */
}

static void show_window_menu(struct arg *arg)
{
	if (arg->cli == NULL || arg->cli->win == XCB_WINDOW_NONE) {
		return;
	}

	update_current_window_var(arg->cli->win);

	raise_window(arg->cli->win);
	focus_client(arg->cli);

	run_panel_script("window-menu");
}

static void show_main_menu(void)
{
	run_panel_script("main-menu");
}

static void show_tags_menu(void)
{
	run_panel_script("panel-menu");
}

static void clean(void)
{
	xcb_disconnect(dpy);
}

#define panic(fmt, ...) {\
	int errno_save__ = errno;\
	fprintf(stderr, "(ee) %s[%d]:%s: " fmt, __FILE__, __LINE__,\
		__func__, ##__VA_ARGS__);\
	if (errno_save__ != 0)\
		fprintf(stderr, "(ee) %s: %s, errno=%d\n", __func__,\
		     strerror(errno_save__), errno_save__);\
	clean();\
	exit(errno_save__);\
}

#define xcb_eval(cookie, func) {\
	cookie = func;\
	xcb_generic_error_t *error__ = xcb_request_check(dpy, cookie);\
        if (error__)\
		ee("%s, err=%d\n", #func, error__->error_code);\
}

static xcb_atom_t make_atom(const char *name)
{
	xcb_atom_t a;
	xcb_intern_atom_cookie_t c = xcb_intern_atom(dpy, 0, strlen(name), name);
	xcb_generic_error_t *e = NULL;
	xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(dpy, c, &e);

	if (e != NULL) {
		ee("Failed to create atom '%s', error %u\n", name,
			e->error_code);
		free(e);

		if (r != NULL) {
			free(r);
		}

		return XCB_ATOM_NONE;
	}

	if (r == NULL) {
		return XCB_ATOM_NONE;
	}

	a = r->atom;
	free(r);
	return a;
}

static xcb_atom_t get_atom_by_name(const char *str, strlen_t len)
{
	xcb_intern_atom_cookie_t c;
	xcb_intern_atom_reply_t *r;
	xcb_atom_t a;

	c = xcb_intern_atom(dpy, 0, len, str);
	r = xcb_intern_atom_reply(dpy, c, NULL);
	if (!r) {
		ee("xcb_intern_atom(%s) failed\n", str);
		return (XCB_ATOM_NONE);
	}

	a = r->atom;
	free(r);
	return a;
}

#define atom_by_name(name) get_atom_by_name(name, sizeof(name) - 1)

#ifndef TRACE_ATOM
#define print_atom_name(a) do {} while(0)
#else
#define print_atom_name(atom) {\
	strlen_t len__;\
	char *name__, *tmp__;\
	xcb_get_atom_name_reply_t *r__;\
	xcb_get_atom_name_cookie_t c__;\
	if (atom == _NET_WM_OPAQUE_REGION) {\
		ii("atom %d, name _NET_WM_OPAQUE_REGION | %s:%d\n", atom,\
		   __func__, __LINE__);\
		return;\
	}\
	c__ = xcb_get_atom_name(dpy, atom);\
	r__ = xcb_get_atom_name_reply(dpy, c__, NULL);\
	if (r__) {\
		len__ = xcb_get_atom_name_name_length(r__);\
		if (len__ > 0) {\
			name__ = xcb_get_atom_name_name(r__);\
			tmp__ = strndup(name__, len__);\
			ii("atom %d, name %s, len %d | %s:%d\n", atom, tmp__,\
			   len__, __func__, __LINE__);\
			free(tmp__);\
		}\
		free(r__);\
	}\
}
#endif /* TRACE */

#ifndef VERBOSE
#define panel_items_stat(scr) ;
#else
static void panel_items_stat(struct screen *scr)
{
	const char *name;
	int i;

	for (i = 0; i < PANEL_AREA_MAX; i++) {
		switch (i) {
		case PANEL_AREA_TAGS:
			name = "PANEL_AREA_TAGS";
			break;
		case PANEL_AREA_MENU:
			name = "PANEL_AREA_MENU";
			break;
		case PANEL_AREA_TITLE:
			name = "PANEL_AREA_TITLE";
			break;
		case PANEL_AREA_DOCK:
			name = "PANEL_AREA_DOCK";
			break;
		}

		ii("%s: %d,%d (%d)\n", name, scr->items[i].x,
		   scr->items[i].x + scr->items[i].w,
		   scr->items[i].w);
	}
}
#endif

static void update_client_list(void)
{
	struct list_head *cur;

	xcb_delete_property(dpy, rootscr->root, a_client_list);
	list_walk(cur, &clients) {
		struct client *cli = glob2client(cur);
		if (window_status(cli->win) == WIN_STATUS_UNKNOWN)
			continue;
		tt("append window %#x\n", cli->win);
		xcb_change_property(dpy, XCB_PROP_MODE_APPEND, rootscr->root,
				    a_client_list, XCB_ATOM_WINDOW, 32, 1,
				    &cli->win);
	}
}

#if 0
static uint8_t tray_window(xcb_window_t win)
{
	uint8_t ret;
	xcb_get_property_cookie_t c;
	xcb_get_property_reply_t *r;

	c = xcb_get_property(dpy, 0, win, a_embed_info,
			     XCB_GET_PROPERTY_TYPE_ANY, 0, 2 * 32);
	r = xcb_get_property_reply(dpy, c, NULL);
	if (!r || r->length == 0) {
		tt("_XEMBED_INFO (%d) is not available\n", a_embed_info);
		ret = 0;
	} else {
#ifdef TRACE
		uint32_t *val = xcb_get_property_value(r);
		ii("fmt %u, len %u, ver %u, flg %x\n", r->format, r->length,
		   val[0], val[1]);
#endif
		ret = 1;
	}

	free(r);
	return ret;
}
#endif

/* dock order: $FWM_HOME/screens/<n>/dock/.order lists dock names (WM_CLASS
 * instance or WM_NAME) one per line from left to right; empty lines and
 * lines starting with '#' are ignored */

#define DOCK_ORDER_MAX 128

/* reads crc of each listed name to crc[], returns number of names */
static uint16_t read_dock_order(uint8_t scr, uint32_t *crc, uint16_t max)
{
	char path[PATH_MAX];
	char line[256];
	uint16_t n = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/screens/%u/dock/.order", homedir, scr);
	if (!(f = fopen(path, "r")))
		return 0;

	while (n < max && fgets(line, sizeof(line), f)) {
		char *beg = line;
		char *end;

		while (*beg == ' ' || *beg == '\t')
			beg++;

		end = beg + strlen(beg);
		while (end > beg && (end[-1] == '\n' || end[-1] == '\r' ||
		 end[-1] == ' ' || end[-1] == '\t'))
			end--;

		if (end == beg || *beg == '#')
			continue;

		crc[n++] = crc32(beg, end - beg);
	}

	fclose(f);
	return n;
}

static bool dock_listed(uint8_t scr, const char *name)
{
	uint32_t crc[DOCK_ORDER_MAX];
	uint32_t name_crc = crc32((char *)name, strlen(name));
	uint16_t n = read_dock_order(scr, crc, DOCK_ORDER_MAX);

	while (n-- > 0) {
		if (crc[n] == name_crc)
			return true;
	}

	return false;
}

/* installed by fwm-dock: $FWM_HOME/screens/<n>/dock/<name> */
static bool dock_installed(uint8_t scr, const char *name)
{
	const char *home = getenv("FWM_HOME");
	char path[PATH_MAX];
	struct stat st = {0};

	if (name[0] == '.') { /* e.g. .order */
		return false;
	}

	snprintf(path, sizeof(path), "%s/screens/%u/dock/%s", home, scr, name);

	return (stat(path, &st) == 0 && S_ISREG(st.st_mode));
}

static uint32_t dock_flags(uint8_t scr, const char *name, uint8_t len)
{
	uint32_t flags = 0;
	char *buf = NULL;

	if (name[len] != '\0') {
		if (!(buf = calloc(1, len + 1)))
			return 0;
		strncpy(buf, name, len);
		name = buf;
	}

	if (dock_listed(scr, name)) {
		ii("'%s' is listed in dock order\n", name);
		flags = CLI_FLG_DOCK;
	} else if (dock_installed(scr, name)) {
		ii("'%s' is installed dock\n", name);
		flags = CLI_FLG_DOCK;
	}

	free(buf);
	return flags;
}

static uint32_t dock_window(char *path, const char *name, uint8_t len)
{
	struct list_head *cur;

	if (name[0] == '\0' || !len) {
		return 0;
	}

	list_walk(cur, &screens) {
		uint32_t flags;
		struct screen *scr = list2screen(cur);

		if ((flags = dock_flags(scr->id, name, len))) {
			return flags;
		}
	}

	return 0;
}

/* special windows
 *
 * 1) only single instance of given window will be allowed:
 *
 *    /<homedir>/exclusive/{<winclass1>,<winclassN>}
 *
 * 2) force window location:
 *
 *    /<homedir>/<sub-dirs>/{<winclass1>,<winclassN>}
 *
 *    sub-dirs: {center,top-left,top-right,bottom-left,bottom-right}
 *
 * 3) dock windows:
 *
 *    /<homedir>/screens/<screen>/dock/{<winclass1>,<winclassN>}
 *
 */

static uint32_t specialcrc(xcb_window_t win, const char *dir, uint8_t len,
			   uint32_t *crc)
{
	struct sprop class;
	char path[MAX_PATH];
	struct stat st;
	xcb_atom_t atom;
	uint8_t count;
	uint32_t flags;

	atom = XCB_ATOM_WM_CLASS;
	count = 0;
more:
	flags = 0;
	get_sprop(&class, win, atom, UCHAR_MAX);

	if (!class.ptr) {
		ww("unable to detect window class\n");
		return 0;
	}

	memset(path, 0, sizeof(path));

	if (dir[0] == 'd' && dir[1] == 'o' && dir[2] == 'c' && dir[3] == 'k') {
		flags = dock_window(path, class.str, class.len);
		count++; /* do dock check only once */
	} else {
		uint8_t n = snprintf(path, MAX_PATH, "%s/%s/", homedir, dir);

		if ((MAX_PATH - n - 1) < len) {
			flags = 0;
		} else {
			strncat(&path[n], class.str, class.len);
			flags = (class.str[0] && (stat(path, &st) == 0) &&
				 S_ISREG(st.st_mode));
		}
	}

	if (flags && crc) {
		*crc = crc32(class.str, class.len);
		dd("special win %#x, path %s, crc %#x\n", win, path, *crc);
	} else if (++count < 2) {
		free(class.ptr);
		atom = XCB_ATOM_WM_NAME;
		goto more;
	}

	free(class.ptr);
	return flags;
}

static uint32_t special(xcb_window_t win, const char *dir, uint8_t len)
{
	return specialcrc(win, dir, len, NULL);
}

static int panel_window(xcb_window_t win)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->panel.win == win) {
			return 1;
		}
	}
	return 0;
}

static void window_state(xcb_window_t win, uint8_t state)
{
	uint32_t data[] = { state, XCB_NONE };
	xcb_change_property(dpy, XCB_PROP_MODE_REPLACE, win, a_state, a_state,
		32, 2, data);
}

static struct client *prev_client(struct client *cli)
{
	struct list_head *cur;

	list_back(cur, &cli->head) {
		cli = list2cli(cur);
		if (window_status(cli->win) == WIN_STATUS_VISIBLE) {
			return cli;
		}
	}

	return NULL;
}

static struct client *next_client(struct client *cli)
{
	struct list_head *cur;

	if (!cli) {
		ww("client has gone\n");
		return NULL;
	}

	list_walk(cur, &cli->head) {
		struct client *ret = list2cli(cur);

		if (window_status(ret->win) == WIN_STATUS_VISIBLE) {
			dd("ret %p %s:%d\n", ret, __func__, __LINE__);
			return ret;
		}
	}

	ww("no next valid window after %#x\n", cli->win);
	return cli;
}

static struct client *switch_window(struct screen *scr, enum dir dir)
{
	struct arg arg;

	if ((arg.cli = pointer2cli())) {
		tt("scr %u tag '%s' prev cli %p, win %#x (pointer)\n",
		   scr->id, scr->tag->name, arg.cli, arg.cli->win);
	} else if ((arg.cli = front_client(scr->tag))) {
		tt("scr %u tag '%s' prev cli %p, win %#x\n",
		   scr->id, scr->tag->name, arg.cli, arg.cli->win);
	} else {
		ee("no front windows found\n");
		return NULL;
	}

	if (arg.cli->scr) {
		curscr = arg.cli->scr;
		scr = curscr;
	}

	trace_tag_windows(curscr->tag);

	scr->flags |= SCR_FLG_SWITCH_WINDOW;

	if (dir == DIR_NEXT)
		arg.cli = next_client(arg.cli);
	else
		arg.cli = prev_client(arg.cli);

	if (!arg.cli) {
		return NULL;
	}

	tt("scr %u tag '%s' next cli %p, win %#x\n",
	   scr->id, scr->tag->name, arg.cli, arg.cli->win);

	arg.kmap = NULL;
	raise_client(&arg);

	if (!(scr->flags & SCR_FLG_SWITCH_WINDOW_NOWARP)) {
		center_pointer(arg.cli);
	}

	scr->flags &= ~SCR_FLG_SWITCH_WINDOW_NOWARP;
	xcb_flush(dpy);

	return arg.cli;
}

#define GRIDCELL_MIN_WIDTH 100

static uint8_t cell_size(uint16_t n, uint16_t *w, uint16_t *h)
{
	uint16_t i;

	for (i = 1; i < curscr->tag->space.w / GRIDCELL_MIN_WIDTH; i++) {
		if (i * i >= n) {
			*w = curscr->tag->space.w / i;
			*h = curscr->tag->space.h / i;
			return 1;
		} else if (i * (i + 1) >= n) {
			*w = curscr->tag->space.w / (i + 1);
			*h = curscr->tag->space.h / i;
			return 1;
		}
	}

	ww("failed to calculate cell size for screen %d\n", curscr->id);
	return 0;
}

static void recalc_space(struct screen *scr, enum winpos pos)
{
	struct client *cli = scr->tag->anchor;

	if (!cli)
		space_fullscr(scr);
	else if (pos == WIN_POS_LEFT_FILL)
		space_halfw(scr, scr->x + cli->w + 2 * BORDER_WIDTH, cli->div);
	else if (pos == WIN_POS_RIGHT_FILL)
		space_halfw(scr, scr->x, cli->div);
	else if (pos == WIN_POS_TOP_FILL)
		space_halfh(scr, scr->top + cli->h + 2 * BORDER_WIDTH, cli->div);
	else if (pos == WIN_POS_BOTTOM_FILL)
		space_halfh(scr, scr->top, cli->div);
	else
		space_fullscr(scr);

	tt("screen %u '%s' pos %d tag '%s' space geo %ux%u%+d%+d\n", scr->id,
	   scr->name, pos, scr->tag->name,
	   scr->tag->space.w, scr->tag->space.h, scr->tag->space.x,
	   scr->tag->space.y);

	return;
}

static void make_grid(struct arg *arg)
{
	struct tag *tag = curscr->tag;
	struct list_head *cur;
	uint16_t i;
	uint16_t n = 0;
	uint16_t cw, ch; /* cell size */
	int16_t x, y;
	uint64_t ts;

	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);

		if (tag->anchor == cli) {
			continue;
		} else if (cli->flags & CLI_FLG_POPUP) {
			continue;
		} else if ((cli->flags & CLI_FLG_FULLSCREEN)
			|| cli->pos == WIN_POS_FILL) {
			continue;
		} else if (window_status(cli->win) == WIN_STATUS_VISIBLE) {
			n++;
		}
	}

	if (n == 0) {
		return;
	} else if (n == 1 && !tag->anchor) {
		return;
	} else if (n == 1 && tag->anchor) {
		tag->grid2v = (tag->anchor->h > tag->anchor->w);

		if (tag->grid2v) { /* vertical split */
			tag->space.w = curscr->w - tag->anchor->w;
			tag->space.w -= 2 * BORDER_WIDTH;
			cw = tag->space.w;
			ch = tag->space.h;
		} else { /* horizontal split */
			tag->space.h = curscr->h - tag->anchor->h;
			tag->space.h -= 2 * BORDER_WIDTH;
			cw = tag->space.w;
			ch = tag->space.h;
		}
	} else if (n == 2) {
		if (!arg->data) { /* only toggle via shortcut */
			if (tag->grid2v)
				tag->grid2v = 0;
			else
				tag->grid2v = 1;
		}

		if (tag->grid2v) { /* vertical split */
			cw = tag->space.w / 2;
			ch = tag->space.h;
		} else { /* horizontal split */
			cw = tag->space.w;
			ch = tag->space.h / 2;
		}
	} else if (!cell_size(n, &cw, &ch)) {
		return;
	}

	ii("%d cells size of (%u,%u)\n", n, cw, ch);
	i = x = y = 0;
	ts = 0;

	list_walk(cur, &tag->clients) {
		int16_t yy;
		int16_t xx;
		uint16_t hh;
		uint16_t ww;
		struct client *cli = list2cli(cur);

		if ((cli->flags & CLI_FLG_FULLSCREEN)
			|| cli->pos == WIN_POS_FILL) {
			continue;
		}

		if (ts) { /* equalize timestamps so toolbox will not be hidden */
			cli->ts = ts;
		} else {
			cli->ts = time_us();
			ts = cli->ts;
		}

		if (tag->anchor == cli) {
			continue;
		} else if (cli->flags & CLI_FLG_POPUP) {
			continue;
		}

		if (window_status(cli->win) != WIN_STATUS_VISIBLE) {
			continue;
		}

		xx = tag->space.x + x;
		ww = (tag->space.x + tag->space.w) - (xx + cw);
		(ww > 2 * BORDER_WIDTH) ? (ww = cw) : (ww += cw);
		ww -= 2 * BORDER_WIDTH - WINDOW_PAD;

		yy = tag->space.y + y;
		hh = (tag->space.y + tag->space.h) - (yy + ch);
		(hh > 2 * BORDER_WIDTH) ? (hh = ch) : (hh += ch);
		hh -= 2 * BORDER_WIDTH - WINDOW_PAD;

		if (++i >= n && n != 2) { /* last window occupies remaining space */
			ww = tag->space.w - 2 * BORDER_WIDTH;
			ww -= xx - tag->space.x;
		}

		client_moveresize(cli, xx, yy, ww, hh);
		x += cw;

		if (x > tag->space.w - cw) {
			x = 0;
			y += ch;
		}

		unfocus_window(cli->win);
	}

	focus_any(0);
	xcb_flush(dpy);
}

static void flag_window(struct arg *arg)
{
	if (curscr->tag->anchor != NULL) {
		border_color(curscr->tag->anchor->win, get_color(ACTIVE_BG));
	}

	if (arg->cli != NULL && arg->cli == curscr->tag->anchor) {
		curscr->tag->anchor = NULL;
		curscr->tag->space.x = curscr->x;
		curscr->tag->space.y = curscr->top;
		curscr->tag->space.w = curscr->w;
		curscr->tag->space.h = curscr->h;
	} else if ((curscr->tag->anchor = pointer2cli()) != NULL) {
		curscr->tag->anchor->div = POS_DIV_MAX - 1;

		if (arg->cli == curscr->tag->anchor) {
			switch (arg->cli->pos) {
			case WIN_POS_LEFT_FILL:
			case WIN_POS_RIGHT_FILL:
			case WIN_POS_TOP_FILL:
			case WIN_POS_BOTTOM_FILL:
				break;
			default:
				arg->cli->pos = WIN_POS_BOTTOM_FILL;
			}

			border_color(arg->cli->win, get_color(NOTICE_BG));
		}

		last_winpos = arg->cli->pos; /* to avoid div reset */
		arg->kmap = NULL;
		arg->scr = curscr;
		place_window(arg);
	}

	xcb_flush(dpy);
	show_toolbox(arg->cli);
}

static void window_halfh(uint16_t *w, uint16_t *h, float div)
{
	*w = curscr->w - 2 * BORDER_WIDTH;
	*h = curscr->h / div - 2 * BORDER_WIDTH - WINDOW_PAD;

	if (div == 2 && curscr->h % (uint8_t) div)
		(*h)++;
}

static void window_halfw(uint16_t *w, uint16_t *h, float div)
{
	*w = curscr->w / div - 2 * BORDER_WIDTH;
	*h = curscr->h - 2 * BORDER_WIDTH;
}

static void window_halfwh(uint16_t *w, uint16_t *h, uint8_t div)
{
	*w = curscr->w / div - 2 * BORDER_WIDTH - WINDOW_PAD;
	*h = curscr->h / div - 2 * BORDER_WIDTH - WINDOW_PAD;

	if (curscr->h % 2)
		(*h)++;
}

static void update_client_geometry(struct arg *arg, int16_t x, int16_t y,
	uint16_t w, uint16_t h, enum winpos pos)
{
	raise_client(arg);
	client_moveresize(arg->cli, x, y, w, h);

	if (curscr->tag->anchor == arg->cli) {
		recalc_space(curscr, pos);
		arg->data = 1; /* disable vert/horiz toggle */
		make_grid(arg);
	}

	center_pointer(arg->cli);

	if (arg->cli->div == POS_DIV_MAX || arg->cli->div <= GROW_STEP_GLOW) {
		border_color(arg->cli->win, get_color(ALERT_BG));
	}

	if (!(arg->cli->flags & CLI_FLG_CENTER)) {
		arg->cli->inc = 0;
	}

	store_client(arg->cli, 0);
	xcb_flush(dpy);
}

static void grow_window(struct arg *arg)
{
	int16_t x, y;
	uint16_t w, h;

	if ((arg->cli->flags & CLI_FLG_CENTER)
		|| (arg->cli->flags & CLI_FLG_FULLSCREEN)) {
		return; /* ignore */
	}

	if (!arg->cli && curscr->tag->anchor)
		arg->cli = curscr->tag->anchor;
	else if (!arg->cli && !(arg->cli = pointer2cli()))
		return;

	switch (last_winpos) {
	case WIN_POS_LEFT_FILL:
		arg->cli->div -= GROW_STEP;
		if (arg->cli->div < GROW_STEP_MIN)
			arg->cli->div = 2;

		x = curscr->x;
		y = curscr->top;
		window_halfw(&w, &h, arg->cli->div);
		break;
	case WIN_POS_RIGHT_FILL:
		arg->cli->div -= GROW_STEP;
		if (arg->cli->div < GROW_STEP_MIN)
			arg->cli->div = 2;

		x = curscr->x + curscr->w - curscr->w / arg->cli->div;
		y = curscr->x;
		window_halfw(&w, &h, arg->cli->div);
		break;
	case WIN_POS_TOP_FILL:
		arg->cli->div -= GROW_STEP;
		if (arg->cli->div < GROW_STEP_MIN)
			arg->cli->div = 2;

		x = curscr->x;
		y = curscr->top;
		window_halfh(&w, &h, arg->cli->div);
		break;
	case WIN_POS_BOTTOM_FILL:
		arg->cli->div -= GROW_STEP;
		if (arg->cli->div < GROW_STEP_MIN)
			arg->cli->div = 2;

		x = curscr->x;
		y = curscr->top + curscr->h - curscr->h / arg->cli->div;
		window_halfh(&w, &h, arg->cli->div);
		break;
	default:
		return;
	}

	update_client_geometry(arg, x, y, w, h, last_winpos);
}

static void place_window(struct arg *arg)
{
	int16_t x, y;
	uint16_t w, h;
	enum winpos pos;
	uint8_t border;
	struct screen *scr = arg->scr;
	struct client *cli = arg->cli;

	if (arg->scr != NULL) {
		scr = arg->scr;
	} else {
		scr = arg->cli->scr;
	}

	if (scr == NULL) {
		return;
	}

	if (cli == NULL && scr->tag->anchor != NULL) {
		arg->cli = curscr->tag->anchor;
	}

	if (arg->kmap != NULL) {
		pos = (enum winpos) arg->kmap->arg;
	} else {
		pos = (enum winpos) arg->cli->pos;
	}

	tt("scr %d, win %#x, where %d, div %f\n", scr->id, arg->cli->win, pos,
		arg->cli->div);

	arg->cli->flags &= ~CLI_FLG_CENTER;
	arg->cli->flags &= ~CLI_FLG_FULLSCREEN;

	border = BORDER_WIDTH;
	switch (pos) {
	case WIN_POS_FILL:
		tt("WIN_POS_FILL\n");
		arg->cli->flags |= CLI_FLG_FULLSCREEN;
		set_window_flags(arg->cli->win, arg->cli->flags);
		x = scr->x;
		border = 0;
		if (scr->panel.win == XCB_NONE) {
			y = scr->y;
			w = scr->w;
			h = scr->h;
			border = 0;
		} else {
			y = scr->top;
			w = scr->w - 2 * border;
			h = scr->h - 2 * border;
		}
		scr->tag->anchor = NULL;
		break;
	case WIN_POS_CENTER:
		scr->tag->anchor = NULL;
		arg->cli->flags |= CLI_FLG_CENTER;
		x = scr->x + scr->w / 2 - scr->w / 4;
		y = scr->top + scr->h / 2 - scr->h / 4;
		window_halfwh(&w, &h, 2);
		x -= arg->cli->inc;
		y -= arg->cli->inc;
		w += 2 * arg->cli->inc;
		h += 2 * arg->cli->inc;

		if (w > arg->cli->scr->w || h > arg->cli->scr->h)
			arg->cli->inc = 0;
		else
			arg->cli->inc += WIN_INC_STEP;

		break;
	case WIN_POS_LEFT_FILL:
		tt("WIN_POS_LEFT_FILL\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		x = scr->x;
		y = scr->top;
		window_halfw(&w, &h, arg->cli->div);
		break;
	case WIN_POS_RIGHT_FILL:
		tt("WIN_POS_RIGHT_FILL\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		x = scr->x + scr->w - scr->w / arg->cli->div;
		y = scr->x;
		window_halfw(&w, &h, arg->cli->div);
		break;
	case WIN_POS_TOP_FILL:
		tt("WIN_POS_TOP_FILL\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		x = scr->x;
		y = scr->top;
		window_halfh(&w, &h, arg->cli->div);
		break;
	case WIN_POS_BOTTOM_FILL:
		tt("WIN_POS_BOTTOM_FILL\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		x = scr->x;
		y = scr->top + scr->h - scr->h / arg->cli->div;
		window_halfh(&w, &h, arg->cli->div);
		break;
	case WIN_POS_TOP_LEFT:
		tt("WIN_POS_TOP_LEFT\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		x = scr->x;
		y = scr->top;
		window_halfwh(&w, &h, arg->cli->div);
		break;
	case WIN_POS_TOP_RIGHT:
		tt("WIN_POS_TOP_RIGHT\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		window_halfwh(&w, &h, arg->cli->div);
		x = scr->x + scr->w - w - BORDER_WIDTH * 2;
		y = scr->top;
		break;
	case WIN_POS_BOTTOM_LEFT:
		tt("WIN_POS_BOTTOM_LEFT\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		window_halfwh(&w, &h, arg->cli->div);
		x = scr->x;
		y = scr->top + scr->h - h - BORDER_WIDTH * 2;
		break;
	case WIN_POS_BOTTOM_RIGHT:
		tt("WIN_POS_BOTTOM_RIGHT\n");

		if (last_winpos != pos || ++arg->cli->div > POS_DIV_MAX)
			arg->cli->div = 2;

		window_halfwh(&w, &h, arg->cli->div);
		x = scr->x + scr->w - w - BORDER_WIDTH * 2;
		y = scr->top + scr->h - h - BORDER_WIDTH * 2;
		break;
	default:
		return;
	}

	border_width(arg->cli->win, border);
	last_winpos = pos;
	update_client_geometry(arg, x, y, w, h, pos);
}

static void next_window(unused(struct arg *arg))
{
	switch_window(curscr, DIR_NEXT);
}

static void prev_window(struct arg *arg)
{
#if 0
	switch_window(curscr, DIR_PREV);
#else
	if (curscr && curscr->tag) {
		if (curscr->tag->prev) {
			struct client *cli = curscr->tag->prev;
			curscr->tag->prev = NULL;
			raise_window(cli->win);
			focus_client(cli);
			center_pointer(cli);
			// Also make it head in the client's list.
			list_del(&cli->head);
			list_add(&cli->tag->clients, &cli->head);
		}
	}
#endif
}

static void show_windows(struct tag *tag, uint8_t focus)
{
	struct arg arg = {0};
	struct list_head *cur;

	if (screen_locked_)
		return; /* unlock_screen() shows them */

	print_title(curscr, XCB_WINDOW_NONE); /* empty titlebar */

	if (list_empty(&tag->clients)) {
		focus_root();
		return;
	}

	arg.cli = front_client(tag);
	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);
		window_state(cli->win, XCB_ICCCM_WM_STATE_NORMAL);
		xcb_map_window(dpy, cli->win);
		if (!arg.cli) {
			arg.cli = cli;
		}
	}

	if (!focus || !arg.cli ||
	    window_status(arg.cli->win) == WIN_STATUS_UNKNOWN) {
		focus_root();
		return;
	}

	raise_client(&arg);
}

static void hide_windows(struct tag *tag)
{
	struct list_head *cur;

	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);
		window_state(cli->win, XCB_ICCCM_WM_STATE_ICONIC);
		xcb_unmap_window(dpy, cli->win);
	}
}

static void update_current_tag_var(struct screen *scr)
{
	struct list_head *cur;
	uint16_t count;
	char val[sizeof("255 255") + TAG_NAME_MAX];

	count = 0;
	list_walk(cur, &scr->tag->clients) {
		count++;
	}

	snprintf(val, sizeof(val), "%u %u %u %s", scr->id,
		scr->tag->id, count, scr->tag->name);
	setvar("current-tag", val);
}

static void focus_tag(struct screen *scr, struct tag *tag)
{
	/* save current tag window under pointer */
	scr->tag->pointer_win = pointer2win();

	if (tag == NULL) {
		if ((tag = find_last_tag(scr)) == NULL) {
			return;
		}
	}

	if (scr->tag) {
		print_tag(scr, scr->tag, ITEM_FLG_NORMAL);
		hide_windows(scr->tag);
	}

	scr->tag = tag;
	print_tag(scr, scr->tag, ITEM_FLG_ACTIVE);

	if (!(scr->flags & SCR_FLG_CLIENT_RETAG)) {
		show_windows(tag, 1);
	}

	update_current_tag_var(scr);

	if (tag->pointer_win != XCB_WINDOW_NONE) {
		center_window_pointer(tag->pointer_win);
	}
}

static void switch_tag(struct screen *scr, enum dir dir)
{
	struct tag *tag;

	if (dir == DIR_NEXT) {
		if (scr->tag->head.next == &scr->tags) /* end of list */
			tag = list2tag(scr->tags.next);
		else
			tag = list2tag(scr->tag->head.next);
	} else if (scr->tag) {
		if (scr->tag->head.prev == &scr->tags) /* head of list */
			tag = list2tag(scr->tags.prev);
		else
			tag = list2tag(scr->tag->head.prev);
	}

	focus_tag(scr, tag);
}

static void walk_tags(struct arg *arg)
{
	if (list_single(&curscr->tags))
		return;

	switch_tag(curscr, (enum dir) arg->kmap->arg);
	xcb_flush(dpy);
}

static void retag_client(struct arg *arg)
{
	struct tag *tag;
	struct list_head *cur;

	if (list_single(&curscr->tags))
		return;
	else if (!arg->cli && !(arg->cli = pointer2cli()))
		return;

	tag = arg->cli->tag;
	list_del(&arg->cli->head); /* remove from current tag */
	walk_tags(arg); /* switch to next tag */
	list_add(&curscr->tag->clients, &arg->cli->head); /* re-tag */
	arg->cli->scr = curscr;
	arg->cli->tag = curscr->tag;
	center_pointer(arg->cli);
	raise_client(arg);
	xcb_flush(dpy);

	if (!tag)
		return;

	list_walk(cur, &tag->clients) {
		struct client *cli = list2cli(cur);

		if (cli->win == XCB_WINDOW_NONE)
			continue;

		return;
	}
}

#if 0
static void resize_window(xcb_window_t win, uint16_t w, uint16_t h)
{
	int val[2], mask;

	mask = XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT;
	val[0] = w;
	val[1] = h;
	xcb_configure_window(dpy, win, mask, val);
	xcb_flush(dpy);
}

static void move_window(xcb_window_t win, int16_t x, int16_t y)
{
	int val[2], mask;

	mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
	val[0] = x;
	val[1] = y;
	xcb_configure_window(dpy, win, mask, val);
	xcb_flush(dpy);
	ii("window %p moved to %d,%d\n", win, x, y);
}
#endif

static struct tag *lookup_tag(struct screen *scr, xcb_window_t win)
{
	struct sprop class;
	char *path;
	struct stat st;
	struct list_head *cur;
	struct tag *tag;

	get_sprop(&class, win, XCB_ATOM_WM_CLASS, UCHAR_MAX);
	if (!class.ptr) {
		ww("unable to detect window class\n");
		return NULL;
	}

	tt("scr %d win %#x class '%s'\n", scr->id, win, class.str);

	tag = NULL;
	class.len += homelen + sizeof("/screens/255/tags/255/");
	path = calloc(1, class.len);

	if (!path)
		goto out;

	list_walk(cur, &scr->tags) {
		tag = list2tag(cur);
		snprintf(path, class.len, "%s/screens/%d/tags/%d/%s", homedir,
			 scr->id, tag->id, class.str);

		if (stat(path, &st) < 0)
			continue;

		return tag;
	}

out:
	free(class.ptr);
	free(path);
	return NULL;
}

static struct tag *configured_tag(xcb_window_t win)
{
	struct tag *tag;
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if ((tag = lookup_tag(scr, win)))
			return tag;
	}

	return NULL;
}

static void store_current_tag(time_t now_time)
{
	FILE *f;
	char path[homelen + sizeof("/screens/255/tags/255/time")];

	snprintf(path, sizeof(path), "%s/screens/%u/tags/%u/time", homedir,
		defscr->id, defscr->tag->id);
	if ((f = fopen(path, "w+")) == NULL) {
		ww("failed to open '%s'\n", path);
	} else {
		fprintf(f, "0x%lx", now_time);
		fclose(f);
	}
}

static void restore_current_tag()
{
	DIR *d;
	int fd;
	struct dirent *ent;
	struct list_head *cur;
	char path[homelen + sizeof("/screens/255/tags/255/time")];
	char tag_time[sizeof("0xffffffff")];
	uint8_t tag_id;
	time_t max_time;
	time_t now_time;

	snprintf(path, sizeof(path), "%s/screens/%u/tags", homedir, defscr->id);

	if ((d = opendir(path)) == NULL) {
		ee("failed to open '%s'\n", path);
		return;
	}

	chdir(path);

	tag_id = 0;
	max_time = 0;
	while ((ent = readdir(d)) != NULL) {
		if (ent->d_name[0] == '.') {
			continue;
		}

		snprintf(path, sizeof(path), "%s/time", ent->d_name);

		if ((fd = open(path, O_RDONLY)) < 0) {
			tt("failed to open '%s'\n", path);
			continue;
		} else {
			read(fd, tag_time, sizeof(tag_time));
			close(fd);

			now_time = strtol(tag_time, NULL, 16);
			if (now_time > max_time) {
				max_time = now_time;
				tag_id = atoi(ent->d_name);
			}
		}
	}

	list_walk(cur, &defscr->tags) {
		struct tag *tag = list2tag(cur);
		if (tag->id == tag_id) {
			ii("restore tag '%s'\n", tag->name);
			focus_tag(defscr, tag);
			break;
		}
	}

	chdir(homedir);
	closedir(d);
}

static xcb_window_t window_parent(xcb_window_t win)
{
	xcb_window_t parent = XCB_WINDOW_NONE;
	xcb_query_tree_reply_t *r;

	r = xcb_query_tree_reply(dpy, xcb_query_tree(dpy, win), NULL);
	if (r) {
		parent = r->parent;
		free(r);
	}

	return parent;
}

/* rank is position from left: not listed docks in order file come first,
 * then listed ones in listed order; equal ranks keep order of appearance */
static uint16_t dock_rank(struct client *cli, uint32_t *crc, uint16_t n)
{
	uint16_t i;

	for (i = 0; i < n; i++) {
		if (crc[i] == cli->dock_crc[0] || crc[i] == cli->dock_crc[1])
			return i + 1;
	}

	return 0;
}

/* dock list is kept from right to left, i.e. first one is rightmost */
static void sort_docks(struct screen *scr)
{
	uint32_t crc[DOCK_ORDER_MAX];
	uint16_t n = read_dock_order(scr->id, crc, DOCK_ORDER_MAX);
	struct list_head sorted;
	struct list_head *cur, *tmp;

	list_init(&sorted);

	list_walk_safe(cur, tmp, &scr->dock) {
		struct client *cli = list2cli(cur);
		struct list_head *pos;

		cli->dock_rank = dock_rank(cli, crc, n);
		list_del(&cli->head);

		/* later one with equal rank goes to the right */
		list_walk(pos, &sorted) {
			struct client *c = list2cli(pos);

			if (c->dock_rank < cli->dock_rank ||
			 (c->dock_rank == cli->dock_rank &&
			  c->dock_seq < cli->dock_seq))
				break;
		}

		list_add(pos, &cli->head); /* i.e. insert before pos */
	}

	list_walk_safe(cur, tmp, &sorted) {
		list_del(cur);
		list_add(&scr->dock, cur);
	}
}

static void arrange_dock(struct screen *scr)
{
	struct list_head *cur, *tmp;
	int16_t x;
	struct client *rightmost = NULL;

	scr->items[PANEL_AREA_DOCK].x = scr->w;
	scr->items[PANEL_AREA_DOCK].w = 0;

	x = scr->items[PANEL_AREA_DOCK].x;

	list_walk_safe(cur, tmp, &scr->dock) {
		struct client *cli = list2cli(cur);

		if (window_status(cli->win) == WIN_STATUS_UNKNOWN) { /* gone */
			list_del(&cli->head);
			list_del(&cli->list);
			free(cli);
		}
	}

	sort_docks(scr);

	list_walk(cur, &scr->dock) {
		struct client *cli = list2cli(cur);
		uint16_t w;

		if (!rightmost) { /* only screen edge on its right */
			rightmost = cli;
			w = cli->w + tag_text_margin + BORDER_WIDTH;
		} else {
			w = cli->w + tag_text_margin * 3;
		}

		x -= w;
		scr->items[PANEL_AREA_DOCK].w += w;

		/* reparenting unmaps and maps window again, i.e. it flickers,
		 * avoid that since docks are re-arranged when width changes */
		if (window_parent(cli->win) != cli->scr->panel.win) {
			xcb_reparent_window(dpy, cli->win, cli->scr->panel.win,
			 x, ITEM_V_MARGIN);
		}

		/* add_dock() made it panel_height - 2 * ITEM_V_MARGIN tall,
		 * keep it vertically centred, i.e. aligned with tags */
		client_moveresize(cli, x, ITEM_V_MARGIN, cli->w, cli->h);
	}

	scr->items[PANEL_AREA_DOCK].x = x;
	x = scr->w - scr->items[PANEL_AREA_DOCK].w;
	scr->items[PANEL_AREA_TITLE].w = x - scr->items[PANEL_AREA_TITLE].x;
	print_title(scr, XCB_WINDOW_NONE);
}

static void del_dock(struct client *cli)
{
	list_del(&cli->head);
	list_del(&cli->list);
	arrange_dock(cli->scr);
}

/* the same names as matched in specialcrc(): WM_CLASS instance, WM_NAME */
static void dock_names_crc(struct client *cli)
{
	xcb_atom_t atoms[] = { XCB_ATOM_WM_CLASS, XCB_ATOM_WM_NAME };
	uint8_t i;

	for (i = 0; i < ARRAY_SIZE(atoms); i++) {
		struct sprop prop;

		cli->dock_crc[i] = 0;
		get_sprop(&prop, cli->win, atoms[i], UCHAR_MAX);

		if (prop.ptr && prop.str && prop.len > 0)
			cli->dock_crc[i] = crc32(prop.str,
			 strnlen(prop.str, prop.len));

		free(prop.ptr);
	}
}

static void add_dock(struct client *cli, uint8_t bw)
{
	uint16_t h;

	static uint32_t seq;

	cli->scr = defscr;
	cli->dock_seq = seq++;
	dock_names_crc(cli);
	list_add(&cli->scr->dock, &cli->head); /* arrange_dock() sorts it */

	list_add(&clients, &cli->list);

	cli->flags |= CLI_FLG_DOCK;

	h = panel_height - ITEM_V_MARGIN * 2 - bw * 2;

	if (cli->flags & CLI_FLG_TRAY) {
		cli->w = h;
	} else if (cli->h > panel_height) { /* adjust width and height */
		cli->w = panel_height + panel_height / 3;
	}
	/* else: client respects panel height so respect client's width
	 * in return; this allows to dock e.g. xclock application
	 */

	cli->h = h;

	if (cli->flags & CLI_FLG_TRAY) {
		window_state(cli->win, XCB_ICCCM_WM_STATE_NORMAL);
	} else { /* docks may ask for another width, e.g. when text changes */
		uint32_t val = XCB_EVENT_MASK_PROPERTY_CHANGE;
		uint32_t w = get_window_property(cli->win, a_fwm_dock_width);

		xcb_change_window_attributes(dpy, cli->win, XCB_CW_EVENT_MASK,
		 &val);
		if (w > 0 && w <= cli->scr->w / 2)
			cli->w = w;
	}

	if (bw > 0) { /* adjust width if client desires to have a border */
		border_width(cli->win, BORDER_WIDTH);
		border_color(cli->win, get_color(BORDER_FG));
		cli->flags |= CLI_FLG_BORDER;
	}

	arrange_dock(cli->scr);
	raise_window(cli->win);
	xcb_map_window(dpy, cli->win);
	xcb_flush(dpy);
}

static bool rescan_;

static void del_window(xcb_window_t win)
{
	struct screen *scr;
	struct client *cli;

	dd("delete win %#x\n", win);

	if (curscr->tag->prev != NULL && curscr->tag->prev->win == win) {
		curscr->tag->prev = NULL;
	}

	scr = curscr;
	scr->panel.refresh = 1;

	if (!(cli = win2cli(win))) {
		tt("deleted unmanaged win %#x\n", win);
		xcb_unmap_subwindows(dpy, win);
		if (scr->tag != NULL && scr->tag->pointer_win != win) {
			center_window_pointer(scr->tag->pointer_win);
		}
		goto flush;
	}

	if (cli->flags & CLI_FLG_DOCK) {
		del_dock(cli);
		goto out;
	}

	if (cli->leader != XCB_WINDOW_NONE) {
		rescan_ = 1;
	}

	scr = cli2scr(cli); /* do it before client is freed */
	free_client(&cli);
	tt("deleted win %#x\n", win);

	if (scr != NULL) {
		print_title(scr, XCB_WINDOW_NONE);
	}

out:
	if (scr->tag != NULL
		&& (win = last_focused_window(scr->tag)) != XCB_WINDOW_NONE) {
		focus_window(win);
	} else {
		focus_window(rootscr->root);
		warp_pointer(rootscr->root, save_x_, save_y_);
	}

flush:
	update_client_list();
	xcb_flush(dpy);
}

static uint32_t window_exclusive(xcb_window_t win)
{
	uint32_t crc = 0;
	struct client *cli;
	struct list_head *cur, *tmp;

	specialcrc(win, "exclusive", sizeof("exclusive"), &crc);

	list_walk_safe(cur, tmp, &clients) {
		cli = glob2client(cur);

		if (cli->win == win) {
			tt("cleanup cli %p win %#x\n", cli, win);
			free_client(&cli);
		} else if (crc && cli->crc == crc && cli->win != win) {
			xcb_window_t old = cli->win;
			close_client(&cli);
			del_window(old);
			ii("exclusive win %#x crc %#x\n", win, crc);
		}
	}

	return crc;
}

static void map_window(xcb_window_t win, bool focus)
{
	xcb_get_geometry_reply_t *g;

	if (screen_locked_) { /* do not show anything over the locker */
		if (lock_deferred_num_ < LOCK_DEFERRED_MAX)
			lock_deferred_[lock_deferred_num_++] = win;
		else
			ww("too many windows while locked, win %#x\n", win);
		return;
	}

	g = xcb_get_geometry_reply(dpy, xcb_get_geometry(dpy, win), NULL);

	if (g && focus) {
		warp_pointer(win, g->width / 2, g->height / 2);
		tt("map win %#x geo %ux%u+%d+%d\n", win, g->width, g->height,
		   g->x, g->y);
		free(g);
	}

	xcb_map_window(dpy, win);
	raise_window(win);
	if (focus) {
		focus_window(win);
	}
	xcb_flush(dpy);
}

static void handle_popup_window(struct screen *scr, xcb_window_t win,
	xcb_get_geometry_reply_t *g, bool centered)
{
	uint32_t val[1];
	val[0] = XCB_EVENT_MASK_ENTER_WINDOW;
	val[0] |= XCB_EVENT_MASK_PROPERTY_CHANGE;
	val[0] |= XCB_EVENT_MASK_STRUCTURE_NOTIFY;
	val[0] |= XCB_EVENT_MASK_LEAVE_WINDOW;

	val[0] |= XCB_EVENT_MASK_EXPOSURE;
	val[0] |= XCB_EVENT_MASK_VISIBILITY_CHANGE;

	xcb_change_window_attributes(dpy, win, XCB_CW_EVENT_MASK, val);

	if (!centered && toolbox.cli != NULL) {
		g->x = toolbox.cli->x + toolbox.cli->w / 2 - g->width / 2;
		g->y = toolbox.cli->y + toolbox.cli->h / 2 - g->height / 2;
	} else {
		g->x = scr->x + scr->w / 2 - g->width / 2;
		g->y = scr->top + scr->h / 2 - g->height / 2;
	}

	window_moveresize(win, g->x, g->y, g->width, g->height);
	border_width(win, BORDER_WIDTH);
	map_window(win, false);
}

static uint8_t ignore_window(xcb_window_t win)
{
	struct stat st;
	char path[1024];
	struct sprop title;

	if (get_window_title(win, &title)) {
		snprintf(path, sizeof(path), "%s/ignore/%s",
		  homedir, title.str);
		free_window_title(&title);
		if (stat(path, &st) == 0) {
			ww("ignore user defined win %#x %s\n", win,
			  path);
			map_window(win, false);
			return 1;
		}
	}

	return 0;
}

#if 0
static uint8_t ignore_systray(xcb_window_t win)
{
	struct stat st;
	char path[1024];
	struct sprop title;

	if (get_window_title(win, &title)) {
		char str[title.len + 1];
		memset(str, 0, title.len + 1);
		memcpy(str, title.str, title.len);
		free_window_title(&title);
		snprintf(path, sizeof(path), "%s/nosystray/%s",
		  homedir, str);
		ww("check nosystray for user defined win %#x %s\n", win, path);
		if (stat(path, &st) == 0) {
			ww("skip systray for user defined win %#x %s\n", win,
			  path);
			return 1;
		}
	}

	return 0;
}
#endif

static bool is_inside_screen(struct screen *scr, int x, int y, int w, int h)
{
	return (x >= scr->x && x < (scr->x + scr->w) &&
		y >= scr->y && y < (scr->y + scr->h));
}

static struct screen *find_screen_by_geom(int x, int y, int w, int h)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (is_inside_screen(scr, x, y, w, h)) {
			return scr;
		}
	}

	return NULL;
}

static struct client *add_window(xcb_window_t win, uint8_t winflags)
{
	struct screen *tmp_scr;
	struct list_head *cur, *tmp;
	uint32_t flags;
	struct tag *tag;
	struct screen *scr;
	struct client *cli;
	uint32_t val[1];
	uint32_t crc;
	uint32_t grav;
	uint8_t border_w;
	xcb_window_t leader;
	xcb_get_geometry_reply_t *g;
	xcb_get_window_attributes_cookie_t c;
	xcb_get_window_attributes_reply_t *a;

	/* save current pointer coords */
	pointer2coord(&save_x_, &save_y_, NULL);

	if (win == rootscr->root || win == toolbox.win || panel_window(win)) {
		return NULL;
	}

	flags = get_window_flags(win);
	scr = NULL;
	cli = NULL;
	a = NULL;
	g = xcb_get_geometry_reply(dpy, xcb_get_geometry(dpy, win), NULL);

	if (!g) {
		if (errno != ENOENT) {
			ee("failed to get geometry for win %#x\n", win);
		}
		store_window(win, NULL);
		goto out;
	}

	c = xcb_get_window_attributes(dpy, win);
	a = xcb_get_window_attributes_reply(dpy, c, NULL);

	if (!a) {
		ee("xcb_get_window_attributes() failed\n");
		store_window(win, NULL);
		goto out;
	}

	leader = window_leader(win);

	if (!g->depth && !a->colormap) {
		tt("win %#x, root %#x, colormap=%#x, class=%u, depth=%u\n", win,
		   g->root, a->colormap, a->_class, g->depth);
		store_window(win, NULL);
		tt("ignore window %#x with unknown colormap\n", win);
		goto out;
	}

	if (ignore_window(win))
		goto out;
	else if ((grav = special(win, "dock", sizeof("dock"))))
		flags |= grav;
	else if (special(win, "center", sizeof("center")))
		flags |= CLI_FLG_CENTER;
	else if (special(win, "top-left", sizeof("top-left")))
		flags |= CLI_FLG_TOPLEFT;
	else if (special(win, "top-right", sizeof("top-right")))
		flags |= CLI_FLG_TOPRIGHT;
	else if (special(win, "bottom-left", sizeof("bottom-left")))
		flags |= CLI_FLG_BOTLEFT;
	else if (special(win, "bottom-right", sizeof("bottom-right")))
		flags |= CLI_FLG_BOTRIGHT;

#if 0
	if (!ignore_systray(win) &&
	  (tray_window(win) || winflags & WIN_FLG_TRAY)) {
		ii("win %#x provides embed info\n", win);
		flags |= CLI_FLG_TRAY;
	}
#else
	if (winflags & WIN_FLG_TRAY) {
		ii("win %#x has tray flag set\n", win);
		flags |= CLI_FLG_TRAY;
	}
#endif

	if (window_status(win) == WIN_STATUS_UNKNOWN) {
		ww("attempted to add invalid win %#x | %d\n", win, __LINE__);
		goto out;
	}

	if (!(flags & CLI_FLG_PANEL)) {
		crc = window_exclusive(win);
	} else {
		crc = 0;
	}

	if (!(flags & CLI_FLG_TRAY) && !(flags & CLI_FLG_DOCK)) {
		if (g->width <= MIN_WIN_WIDTH || g->height <= MIN_WIN_HEIGHT) {
			/* FIXME: current assumption is that window is not
			 * supposed to be shown
			 */
			tt("ignore tiny window %#x geo %ux%u%+d%+d\n", win,
				g->width, g->height, g->x, g->y);
			xcb_change_property(dpy, XCB_PROP_MODE_APPEND,
				rootscr->root, a_client_list, XCB_ATOM_WINDOW,
				32, 1, &win);
			xcb_flush(dpy);
			flags |= CLI_FLG_TINY;
			goto out;
		}
	}

	if (leader != XCB_WINDOW_NONE && !win2cli(leader)) {
		tt("ignore win %#x with hidden leader %#x\n", win, leader);
		map_window(win, true);
	}

	tag = NULL;

	if ((winflags & WIN_FLG_SCAN) && !(flags & CLI_FLG_PANEL))
		restore_window(win, &scr, &tag, &g->x, &g->y);

	if (scr && (!scr->panel.win || !scr->panel.gc)) {
		scr = defscr;
	}

	if (!scr && flags == 0) {
		tmp_scr = find_screen_by_geom(g->x, g->y, g->width, g->height);
		if (tmp_scr) {
			scr = tmp_scr;
		}
	}

	if (!scr && !(scr = pointer2scr())) {
		scr = defscr;
	}

	if (scr->tag) {
		scr->tag->pointer_win = pointer2win();
	}

	if (special(win, "popup", sizeof("popup"))) {
		flags &= ~CLI_FLG_PANEL;
		flags |= CLI_FLG_POPUP;
		handle_popup_window(defscr, win, g, true);
		goto out;
	}

	if (special(win, "window", sizeof("window"))) {
		flags &= ~CLI_FLG_PANEL;
		flags |= CLI_FLG_POPUP;
		handle_popup_window(defscr, win, g, false);
		goto out;
	}

	if ((cli = win2cli(win))) {
		ii("win %#x already on clients list\n", win);
		list_del(&cli->head);
		list_del(&cli->list);
	} else if ((cli = dock2cli(scr, win))) {
		dd("destroy dock win %#x\n", win);
		close_client(&cli);
	} else if ((cli = tag2cli(scr->tag, win))) {
		ii("win %#x already on [%s] list\n", win, scr->tag->name);
		list_del(&cli->head);
		list_del(&cli->list);
	}

	tt("screen %d geo %ux%u+%d+%d, win %#x, geo %ux%u+%d+%d\n",
		scr->id, scr->w, scr->h, scr->x, scr->y,
		win, g->width, g->height, g->x, g->y);
	if (g->width >= scr->w || g->height >= scr->h) {
		flags |= CLI_FLG_FULLSCREEN;
	} else if (cli != NULL) {
		cli->flags &= ~CLI_FLG_FULLSCREEN;
	} else {
		flags &= ~CLI_FLG_FULLSCREEN;
	}

	scr->flags &= ~SCR_FLG_SWITCH_WINDOW;

	if (!(flags & CLI_FLG_TRAY) && a->override_redirect) {
		tt("ignore redirected window %#x\n", win);
		xcb_flush(dpy);
		goto out;
	}

	/* tell x server to restore window upon our sudden exit */
	xcb_change_save_set(dpy, XCB_SET_MODE_INSERT, win);

	if (!cli) {
		cli = calloc(1, sizeof(*cli));
		if (!cli) {
			ee("calloc(%lu) failed\n", sizeof(*cli));
			goto out;
		}
	}

	set_window_flags(win, flags);

	cli->div = 1;
	cli->inc = 0;
	cli->scr = scr;
	cli->win = win;
	cli->leader = leader;
	cli->crc = crc;
	cli->flags = flags;
	cli->pid = win2pid(win);
	cli->output.id = scr->id;
	cli->output.x = scr->x;
	cli->output.y = scr->y;

#define DONT_CENTER (\
	CLI_FLG_FULLSCREEN |\
	CLI_FLG_TOPLEFT |\
	CLI_FLG_TOPRIGHT |\
	CLI_FLG_BOTLEFT |\
	CLI_FLG_BOTRIGHT |\
	CLI_FLG_TRAY |\
	CLI_FLG_DOCK\
	)

	if (!(winflags & WIN_FLG_SCAN) &&
	    g->width < scr->w / 2 && g->height < scr->h / 2 &&
	    !(flags & DONT_CENTER)) {
		cli->flags |= CLI_FLG_CENTER; /* show such windows in center */
	}

	if (cli->flags & CLI_FLG_CENTER && !(winflags & WIN_FLG_SCAN)) {
		g->x = scr->x + scr->w / 2 - g->width / 2;
		g->y = scr->top + scr->h / 2 - g->height / 2;
	} else if (cli->flags & CLI_FLG_TOPLEFT) {
		g->x = 0;
		g->y = 0;
	} else if (cli->flags & CLI_FLG_TOPRIGHT) {
		g->x = scr->w - g->width - 2 * BORDER_WIDTH;
		g->y = 0;
	} else if (cli->flags & CLI_FLG_BOTLEFT) {
		g->x = 0;
		g->y = scr->h - g->height - 2 * BORDER_WIDTH - 1;
	} else if (cli->flags & CLI_FLG_BOTRIGHT) {
		g->x = scr->w - g->width - 2 * BORDER_WIDTH;
		g->y = scr->h - g->height - 2 * BORDER_WIDTH - 1;
	} else if (cli->flags & CLI_FLG_TRAY || cli->flags & CLI_FLG_DOCK) {
		cli->w = g->width;
		cli->h = g->height;
		tt("add dock win %#x pid %u\n", cli->win, cli->pid);
		add_dock(cli, g->border_width);
		goto out;
	} else if (!(winflags & WIN_FLG_SCAN)) {
		g->x += scr->x;
		g->y += scr->y;
	}

	if (!(cli->flags & CLI_FLG_PANEL))
		cli->tag = configured_tag(win); /* read tag from configuration */

	if (!cli->tag && tag) /* not configured, restore from last session */
		cli->tag = tag;
	if (!cli->tag) /* nothing worked, map to current tag */
		cli->tag = scr->tag;

	/* subscribe events */
	val[0] = XCB_EVENT_MASK_ENTER_WINDOW;
	val[0] |= XCB_EVENT_MASK_PROPERTY_CHANGE;
	val[0] |= XCB_EVENT_MASK_STRUCTURE_NOTIFY;
	val[0] |= XCB_EVENT_MASK_FOCUS_CHANGE;

	if (cli->flags & CLI_FLG_POPUP) {
		val[0] |= XCB_EVENT_MASK_LEAVE_WINDOW;
	}

	xcb_change_window_attributes(dpy, win, XCB_CW_EVENT_MASK, val);
	list_add(&cli->tag->clients, &cli->head);
	list_add(&clients, &cli->list); /* also add to global list of clients */

	if (cli->flags & CLI_FLG_FULLSCREEN
		&& curscr->panel.win == XCB_WINDOW_NONE) {
		client_moveresize(cli, scr->x, scr->y, scr->w, scr->h);
	} else {
		client_moveresize(cli, g->x, g->y, g->width, g->height);
	}

	if (cli->flags & CLI_FLG_FULLSCREEN) {
		border_w = 0;
	} else {
		border_w = BORDER_WIDTH;
	}

	border_width(cli->win, border_w);

	if (scr->tag != cli->tag || screen_locked_) { /* see unlock_screen() */
		window_state(cli->win, XCB_ICCCM_WM_STATE_ICONIC);
		xcb_unmap_window(dpy, cli->win);
	} else {
		window_state(cli->win, XCB_ICCCM_WM_STATE_NORMAL);
		xcb_map_window(dpy, cli->win);
		center_pointer(cli);
	}

	list_walk_safe(cur, tmp, &configs) {
		struct config *cfg = list2cfg(cur);

		if (!cfg || !cfg->win || cfg->win != cli->win)
			continue;

		tt("remove win %#x from config list\n", cli->win);
		list_del(&cfg->head);
		free(cfg);
	}

	tt("added win %#x scr %d tag '%s' pid %d geo %ux%u%+d%+d cli %p leader %#x\n",
	   cli->win, scr->id, cli->tag->name, cli->pid, cli->w, cli->h,
	   cli->x, cli->y, cli, cli->leader);
	if (winflags & WIN_FLG_SCAN) {
		cli->ts = time_us();
	} else if (!(flags & CLI_FLG_PANEL) &&
		   !(winflags & WIN_FLG_SCAN) && !screen_locked_) {
		struct arg arg = { .cli = cli, .kmap = NULL, };
		arg.data = 1; /* do not update saved pointer coords */
		raise_client(&arg);
	}

	update_client_list();
	xcb_flush(dpy);

	/* workaround for some windows being not mapped at once */
	if (!cli->pid && !screen_locked_) {
		ww("== remap win %#x ==\n", cli->win);
		xcb_map_window(dpy, cli->win);
		raise_window(cli->win);
		focus_client(cli);
		xcb_flush(dpy);
	}

out:
	if (!cli && g && !(flags & CLI_FLG_TINY)) {
		/* Do not let any window to overlay panel */
		adjust_window_geom(win, g->x, g->y, g->width, g->height);
	}

	if (!cli || (cli && (!(cli->flags & CLI_FLG_PANEL)))) {
		if (scr && !rescan_)
			scr->panel.refresh = 1;
	}

	free(a);
	free(g);
	return cli;
}

static void raise_client(struct arg *arg)
{
	if (fresh_start) {
		return;
	} else if (!arg->cli && arg->kmap) {
		xcb_window_t win = pointer2win();
		if (win) {
			add_window(win, WIN_FLG_USER);
		}
		return;
	} else if (!arg->cli) {
		if ((arg->cli = front_client(curscr->tag))) {
			unfocus_window(arg->cli->win);
		}
		if (!(arg->cli = pointer2cli())) {
			return;
		}
	}

	update_head(arg->cli);
	destroy_toolbox();
	raise_window(arg->cli->win);
	focus_client(arg->cli);
	arg->cli->ts = time_us();
	store_client(arg->cli, 0);

	if (!arg->data) {
		pointer2coord(&save_x_, &save_y_, NULL);
	}
}

static int screen_panel(xcb_window_t win)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->panel.win == win) {
			return 1;
		}
	}
	return 0;
}

static void hide_leader(xcb_window_t win)
{
	xcb_window_t leader = window_leader(win);

	if (leader != XCB_WINDOW_NONE) {
		struct client *cli = win2cli(leader);
		if (cli) {
			free_client(&cli);
		}
		xcb_unmap_window(dpy, leader);
	}
}

static void scan_clients(bool rescan)
{
	int i, n, nn;
	xcb_query_tree_cookie_t c;
	xcb_query_tree_reply_t *tree;
	xcb_window_t *wins;
	struct client *cli;
	uint8_t flags;

	/* walk through windows tree */
	c = xcb_query_tree(dpy, rootscr->root);
	if (!(tree = xcb_query_tree_reply(dpy, c, 0))) {
		ee("xcb_query_tree_reply(...) failed\n");
		goto out;
	}

	nn = xcb_query_tree_children_length(tree);
	if (!(wins = xcb_query_tree_children(tree))) {
		n = 0;
		ee("xcb_query_tree_children(...) failed\n");
		goto out;
	}

	if (rescan)
		flags = WIN_FLG_USER;
	else
		flags = WIN_FLG_SCAN | WIN_FLG_USER;

	/* map clients onto the current screen */

	for (i = 0, n = 0; i < nn; i++) {
		if (screen_panel(wins[i])) {
			continue;
		} else if (wins[i] == toolbox.win) {
			continue;
		} else if (rescan && win2cli(wins[i])) {
			continue;
		}

		add_window(wins[i], flags);
		n++;

		if (rescan) {
			continue;
		}

		/* gotta do this otherwise empty windows are being shown
		 * in certain situations e.g. when adding systray clients
		 */
		hide_leader(wins[i]);
	}

out:
	ii("%d/%d windows added\n", n, nn);

	if (!rescan && (cli = front_client(curscr->tag))) {
		struct arg arg = { .cli = cli, .kmap = NULL, };
		raise_client(&arg);
		center_pointer(cli);
	}

	free(tree);
	xcb_flush(dpy);
}

static int tag_pointed(struct tag *tag, int16_t x, int16_t y)
{
	if (tag && 0 <= y && y <= curscr->panel.y + panel_height &&
	    x >= tag->x && x <= tag->x + tag->w + panel_space) {
		return 1;
	}

	return 0;
}

static inline void do_retag(struct screen *scr, struct tag *tag,
	struct client *cli)
{
	set_crtc_brightness(scr->crtc, 0);

	window_state(cli->win, XCB_ICCCM_WM_STATE_ICONIC);
	xcb_unmap_window(dpy, cli->win);
	xcb_flush(dpy);

	list_del(&cli->head);
	list_add(&tag->clients, &cli->head); /* re-tag window */

	cli->scr = scr;
	cli->tag = tag;
	store_client(cli, 0);
	print_tag(scr, tag, ITEM_FLG_FOCUSED);

	xcb_unmap_window(dpy, cli->win);

	root_fade_in(0, scr);
}

static void select_tag(struct screen *scr, int16_t x, int16_t y)
{
	struct list_head *cur;
	struct tag *prev;

	if (scr->tag && tag_pointed(scr->tag, x, y)) {
		curscr->flags |= SCR_FLG_SWITCH_WINDOW_NOWARP;
		switch_window(curscr, DIR_NEXT);
		return;
	} else if (scr->tag) { /* deselect current tag instantly */
		print_tag(scr, scr->tag, ITEM_FLG_NORMAL);
	}

	prev = scr->tag;

	list_walk(cur, &scr->tags) { /* refresh labels */
		struct tag *tag = list2tag(cur);

		if (tag == prev) {
			print_tag(scr, tag, ITEM_FLG_NORMAL);
		} else if (tag_pointed(tag, x, y)) {
			print_tag(scr, tag, ITEM_FLG_ACTIVE);
			scr->tag = tag;
			break;
		}
	}

	if (scr->tag && scr->tag != prev) {
		if (prev)
			hide_windows(prev);

		show_windows(scr->tag, 0);
	}
	update_current_tag_var(scr);

	if (scr->panel.win == XCB_WINDOW_NONE)
		return;

	xcb_set_input_focus(dpy, XCB_NONE, scr->panel.win, XCB_CURRENT_TIME);
}

static void clear_tag_area(struct screen *scr, struct tag *tag)
{
	if (scr->panel.win != XCB_WINDOW_NONE && scr->panel.gc != XCB_NONE) {
		struct area area;

		area.color = get_color(NORMAL_BG);
		area.rect.x = tag->x;
		area.rect.y = 0;
		area.rect.width = tag->w;
		area.rect.height = panel_height;
		clear_area(scr->panel.win, scr->panel.gc, &area);
	}
}

static struct tag *get_tag(struct screen *scr, const char *name, uint8_t id)
{
	struct list_head *cur;
	struct tag *tag;

	list_walk(cur, &scr->tags) {
		tag = list2tag(cur);
		if (tag->id == id) {
			if (tag->name && strcmp(tag->name, name) == 0)
				return tag;
			else if (tag->name)
				free(tag->name);

			clear_tag_area(scr, tag);

			tag->nlen = strlen(name);
			tag->name = strdup(name);
			return tag;
		}
	}

	tag = calloc(1, sizeof(*tag));
	if (!tag) {
		ee("calloc() failed\n");
		return NULL;
	}

	tag->id = id;
	tag->nlen = strlen(name);
	tag->name = strdup(name);
	if (!tag->name) {
		ee("strdup(%s) failed\n", name);
		free(tag);
		return NULL;
	}

	list_init(&tag->clients);
	list_add(&scr->tags, &tag->head);

	struct tag *tmp = scr->tag;
	scr->tag = tag; /* this is temporary for space calculations */
	recalc_space(scr, 0);
	scr->tag = tmp;

	return tag;
}

static int add_tag(struct screen *scr, const char *name, uint8_t id,
 uint8_t active)
{
	struct tag *tag;
	uint16_t h;

	tag = get_tag(scr, name, id);
	if (!tag)
		return 0;

	set_text_str(scr->panel.tag_text, name, tag->nlen);
	get_text_size(scr->panel.tag_text, &tag->w, &h);

	if (active == ITEM_FLG_ACTIVE)
		scr->tag = tag;

	tag->w += tag_text_margin * 2;
	tag->flags = 0;

	ii("screen %u '%s' tag '%s' len %u width %u\n", scr->id, scr->name, name,
	 tag->nlen, tag->w);

	return 1;
}

/*
 * Tags order on the panel:
 *
 * /<homedir>/screens/<screennumber>/tags/.order
 *
 * lists tag numbers from left to right, one per line; tags which are not
 * listed follow in numeric order. Tag number stays tag's identity (windows,
 * per-tag config, focus-tag command), the file only sets position.
 */

static uint16_t read_tag_order(uint8_t scr, uint8_t *ids, uint16_t max)
{
	char path[PATH_MAX];
	char line[32];
	uint16_t n = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/screens/%u/tags/.order", homedir, scr);
	if (!(f = fopen(path, "r")))
		return 0;

	while (n < max && fgets(line, sizeof(line), f)) {
		char *end;
		long id = strtol(line, &end, 10);
		uint16_t i;

		if (end == line || id < 0 || id >= UCHAR_MAX)
			continue; /* empty line, comment or garbage */

		for (i = 0; i < n && ids[i] != id; i++)
			;

		if (i == n) /* skip duplicates */
			ids[n++] = id;
	}

	fclose(f);
	return n;
}

static void write_tag_order(struct screen *scr)
{
	char path[PATH_MAX - sizeof(".tmp")];
	char tmp[PATH_MAX];
	struct list_head *cur;
	FILE *f;

	snprintf(path, sizeof(path), "%s/screens/%u/tags/.order", homedir,
	 scr->id);
	snprintf(tmp, sizeof(tmp), "%s/screens/%u/tags/.order.tmp", homedir,
	 scr->id);

	if (!(f = fopen(tmp, "w"))) {
		ee("failed to write '%s', %s\n", tmp, strerror(errno));
		return;
	}

	list_walk(cur, &scr->tags) {
		fprintf(f, "%u\n", list2tag(cur)->id);
	}

	if (fclose(f) != 0 || rename(tmp, path) < 0) {
		ee("failed to write '%s', %s\n", path, strerror(errno));
		unlink(tmp);
	}
}

static uint16_t tag_rank(struct tag *tag, uint8_t *ids, uint16_t n)
{
	uint16_t i;

	for (i = 0; i < n; i++) {
		if (ids[i] == tag->id)
			return i;
	}

	return n + tag->id;
}

/* keep tags list in panel order, i.e. walking tags follows it too */
static void sort_tags(struct screen *scr)
{
	uint8_t ids[UCHAR_MAX];
	uint16_t n = read_tag_order(scr->id, ids, UCHAR_MAX);
	struct list_head sorted;
	struct list_head *cur, *tmp;

	list_init(&sorted);

	list_walk_safe(cur, tmp, &scr->tags) {
		struct tag *tag = list2tag(cur);
		uint16_t rank = tag_rank(tag, ids, n);
		struct list_head *pos;

		list_del(&tag->head);

		list_walk(pos, &sorted) {
			if (tag_rank(list2tag(pos), ids, n) > rank)
				break;
		}

		list_add(pos, &tag->head); /* i.e. insert before pos */
	}

	list_walk_safe(cur, tmp, &sorted) {
		list_del(cur);
		list_add(&scr->tags, cur);
	}
}

static int layout_tags(struct screen *scr, int16_t pos)
{
	struct list_head *cur;

	sort_tags(scr);

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);

		tag->x = pos;
		print_tag(scr, tag, tag == scr->tag ?
		 ITEM_FLG_ACTIVE : ITEM_FLG_NORMAL);
		pos += tag->w + panel_space;
	}

	return pos;
}

static int del_tag(struct screen *scr, uint8_t id)
{
	struct list_head *cur;

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag->id != id)
			continue;
		else if (scr->tag && scr->tag->id == tag->id)
			scr->tag = NULL;

		if (!list_empty(&tag->clients))
			return 0; /* do not delete non-empty tag */

		list_del(&tag->head);

		if (tag->name)
			free(tag->name);

		free(tag);
		return 1;
	}

	return 1; /* not found */
}

/*
 * Tags dir structure:
 *
 * /<homedir>/screens/<screennumber>/tags/<tagnumber>/{name,<winclass1>,<winclassN>}
 */

static int init_tags(struct screen *scr)
{
	uint16_t added = 0;
	uint8_t i;
	strlen_t len = homelen + sizeof("/screens/255/tags/255/name");
	char path[len];
	char name[TAG_NAME_MAX + 1] = "0";
	int fd;
	struct stat st;
	uint8_t delete;
	uint8_t cur_id;
	uint8_t active;

	scr->tag ? (cur_id = scr->tag->id) : (cur_id = 0);

	for (i = 0; i < UCHAR_MAX; i++ ) {
		delete = 0;
		st.st_mode = 0;
		sprintf(path, "%s/screens/%d/tags/%d", homedir, scr->id, i);

		if (stat(path, &st) < 0)
			delete = 1;
		if ((st.st_mode & S_IFMT) != S_IFDIR)
			delete = 1;

		if (delete && del_tag(scr, i))
			continue;

		sprintf(path, "%s/screens/%d/tags/%d/name", homedir, scr->id, i);
		fd = open(path, O_RDONLY);
		if (fd > 0) {
			read(fd, name, sizeof(name) - 1);
			close(fd);
		}

		if (name[0] == '\0')
			snprintf(name, sizeof(name), "%d", i);
		else if (name[strlen(name) - 1] == '\n')
			name[strlen(name) - 1] = '\0';

		tt("screen %d tag %d name %s\n", scr->id, i, name);

		cur_id == i ? (active = ITEM_FLG_ACTIVE) : (active = ITEM_FLG_NORMAL);
		added += add_tag(scr, name, i, active);
		memset(name, 0, TAG_NAME_MAX);
	}

	if (!added) /* none found, add default */
		add_tag(scr, scr->name, 0, ITEM_FLG_ACTIVE);

	return layout_tags(scr, scr->items[PANEL_AREA_TAGS].x);
}

static void move_panel(struct screen *scr)
{
	uint32_t val[3];
	uint16_t mask;

	if (scr->panel.win == XCB_NONE)
		return;

	val[0] = scr->x;

	if (panel_top)
		val[1] = scr->y;
	else
		val[1] = scr->h + scr->y;

	val[2] = scr->w;

	mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
	mask |= XCB_CONFIG_WINDOW_WIDTH;
	xcb_configure_window(dpy, scr->panel.win, mask, val);
	redraw_panel(scr, NULL, 1);
	xcb_flush(dpy);
}

static inline void clear_panel_area(struct screen *scr)
{
	if (scr->panel.gc != XCB_NONE) {
		struct area area;

		area.color = get_color(NORMAL_BG);
		area.rect.x = 0;
		area.rect.y = 0;
		area.rect.width = scr->w;
		area.rect.height = panel_height;
		clear_area(scr->panel.win, scr->panel.gc, &area);
	}
}

static void reset_screen_panel(struct screen *scr)
{
	struct list_head *cur;
	struct list_head *tmp;

	list_walk_safe(cur, tmp, &scr->tags) { /* reset tag list */
		struct tag *tag = list2tag(cur);
		list_del(&tag->head);
		free(tag->name);
		free(tag);
	}

	list_init(&scr->tags);
	list_init(&scr->dock);
	list_init(&configs);
}

static void reinit_panel(struct screen *scr)
{
	int16_t x = 0;
	uint16_t w = div_w + tag_text_margin * 2;

	clear_panel_area(scr);

	scr->items[PANEL_AREA_MENU].x = 0;
	scr->items[PANEL_AREA_MENU].w = menu_w + tag_text_margin * 2;
	x += scr->items[PANEL_AREA_MENU].w + panel_space;
	print_menu(scr);

	/* .w is width: match_area() relies on it */
	scr->items[PANEL_AREA_TAGS].x = x;
	scr->items[PANEL_AREA_TAGS].w = init_tags(scr) - x; /* returns end */

	scr->items[PANEL_AREA_DIV].x = x + scr->items[PANEL_AREA_TAGS].w;
	scr->items[PANEL_AREA_DIV].w = w;
	print_div(scr);

	scr->items[PANEL_AREA_TITLE].x = scr->items[PANEL_AREA_DIV].x;
	scr->items[PANEL_AREA_TITLE].x += panel_space + w;

	arrange_dock(scr);
	move_panel(scr);
}

static void refresh_panel(uint8_t id)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->id != id)
			continue;

		ii("scr %u tag '%s'\n", id, scr->tag ? scr->tag->name : "nil");
		if (scr->tag == NULL) {
			continue;
		}
		print_tag(scr, scr->tag, ITEM_FLG_NORMAL);
		reinit_panel(scr);
		break;
	}
}

static void grab_key(xcb_key_symbols_t *syms, struct keymap *kmap)
{
	xcb_void_cookie_t c;
	xcb_generic_error_t *e;
	xcb_keycode_t *key;

	key = xcb_key_symbols_get_keycode(syms, kmap->sym);
	if (!key) {
		ee("xcb_key_symbols_get_keycode(sym=%#x) failed\n", kmap->sym);
		return;
	}

	kmap->key = *key;
	free(key);

	c = xcb_grab_key(dpy, 1, rootscr->root, kmap->mod, kmap->key,
		XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
	e = xcb_request_check(dpy, c);
        if (e) {
		ee("xcb_grab_key() failed, err=%d\n", e->error_code);
		kmap->key = 0;
	}

#ifdef TRACE
	if (!e) {
		ii("grab mod %#x + key %#x (sym=%#x name='%s')\n", kmap->mod,
			kmap->key, kmap->sym, kmap->keyname);
	}
#endif
}

static void map_key(const char *path, xcb_key_symbols_t *syms, uint16_t mod,
		    xcb_keysym_t sym, char *action, const char *keyname)
{
	int fd, n;
	struct keymap *kmap;
	struct list_head *cur;

	fd = open(path, O_RDONLY);
	if (!fd) {
		ee("open(%s) failed\n", path);
		return;
	}

	n = read(fd, action, actname_max);
	if (n < 0) {
		ee("read(%s) failed\n", path);
		goto out;
	} else if (n < 1) {
		ww("%s: zero bytes read, no action\n", path);
		goto out;
	}
	action[n] = '\0';

	/* first check if we just re-bind existing action */
	list_walk(cur, &keymap) {
		kmap = list2keymap(cur);
		if (strcmp(kmap->actname, action) != 0) {
			continue;
		}

		kmap->mod = mod;
		kmap->sym = sym;

		grab_key(syms, kmap);
		if (!kmap->key) {
			ww("nack re-map %s to %s\n", kmap->actname, keyname);
		} else {
			if (kmap->allocated) {
				free(kmap->keyname);
			}
			kmap->allocated = true;
			kmap->keyname = strdup(keyname);
			dd("re-map '%s' to '%s' kmap %p\n", kmap->actname,
				keyname, kmap);
		}
		goto out;
	}

	/* not really, add new spawn binding */
	kmap = calloc(1, sizeof(*kmap));
	if (!kmap)
		goto out;

	kmap->mod = mod;
	kmap->sym = sym;

	grab_key(syms, kmap);
	if (!kmap->key) {
		free(kmap);
	} else {
		kmap->allocated = true;
		kmap->keyname = strdup(keyname);
		kmap->actname = "spawn";
		kmap->action = spawn;
		list_add(&keymap, &kmap->head);
		tt("map %s to %s\n", kmap->actname, keyname);
	}
out:
	close(fd);
}

static void init_keys(void)
{
	int tmp;
	uint16_t len = homelen + sizeof("/keys/") + UCHAR_MAX;
	char path[len], *ptr;
	char buf[actname_max];
	struct stat st;
	xcb_key_symbols_t *syms;
	uint8_t i;

	syms = xcb_key_symbols_alloc(dpy);
	if (!syms) {
		ee("xcb_key_symbols_alloc() failed\n");
		return;
	}

	snprintf(path, len, "%s/keys/", homedir);
	tmp = strlen(path);
	ptr = path + tmp;
	len -= tmp;

	for (i = 33; i < 127; i++) {
		snprintf(ptr, len, "mod_%c", i);
		if (stat(path, &st) < 0) {
			continue;
		}
		map_key(path, syms, MOD, i, buf, ptr);
	}

	for (i = 1; i < 13; i++) {
		snprintf(ptr, len, "mod_f%u", i);
		if (stat(path, &st) < 0) {
			continue;
		}
		map_key(path, syms, MOD, XK_F1 + (i - 1), buf, ptr);
	}

	for (i = 1; i < 13; i++) {
		snprintf(ptr, len, "shift_f%u", i);
		if (stat(path, &st) < 0) {
			continue;
		}
		map_key(path, syms, SHIFT, XK_F1 + (i - 1), buf, ptr);
	}

	snprintf(ptr, len, "%s", "ctrl_alt_delete");
	if (stat(path, &st) == 0) {
		map_key(path, syms, CTRL | ALT, XK_Delete, buf, ptr);
	}

	xcb_key_symbols_free(syms);
}

static void destroy_panel(struct screen *scr)
{
	if (scr->panel.gc != XCB_NONE) {
		xcb_free_gc(dpy, scr->panel.gc);
		scr->panel.gc = XCB_NONE;
	}

	if (scr->panel.win != XCB_WINDOW_NONE) {
		xcb_destroy_window(dpy, scr->panel.win);
		scr->panel.win = XCB_WINDOW_NONE;
	}

	if (scr->panel.text) {
		destroy_text(&scr->panel.text);
		scr->panel.text = NULL;
	}

	if (scr->panel.tag_text) {
		destroy_text(&scr->panel.tag_text);
		scr->panel.tag_text = NULL;
	}
}

static bool skip_panel(struct screen *scr)
{
	struct stat st;
	char path[256] = {0};

	snprintf(path, sizeof(path) - 1, "panel/skip/%s", scr->name);
	return (stat(path, &st) == 0);
}

static bool create_panel(struct screen *scr)
{
	uint32_t val[2], mask;
	uint16_t h;

	destroy_panel(scr); /* clean up previous setup */

	if (skip_panel(scr)) {
		ii("skip panel for '%s'\n", scr->name);
		return false;
	}

	if (!(scr->panel.text = create_text())) {
		ww("failed to allocate panel text\n");
		h = 20;
		panel_space = 4;
	} else {
		set_text_font(scr->panel.text, text_font, font_size);
		set_text_str(scr->panel.text, "|", 1);
		get_text_size(scr->panel.text, &panel_space, &h);
		panel_space *= 4;
		set_text_str(scr->panel.text, NULL, 0);
	}

	if (!(scr->panel.tag_text = create_text())) {
		ww("failed to allocate tag text\n");
	} else {
		set_text_font(scr->panel.tag_text, text_font, font_size);
	}

	tag_text_margin = h / 3;
	if (scr->panel.text) {
		/* fit any text glyph and the menu icon with margin */
		panel_height = get_text_row_height(scr->panel.text, menu_text,
		 PANEL_PAD_PCT);
	} else {
		panel_height = h + tag_text_margin;
	}

	/* same baseline for all panel text: centre capitals in the panel */
	panel_text_y = get_text_valign(scr->panel.text, panel_height,
	 TEXT_VALIGN_CAP);
	tag_rect_h = panel_height - 4;
	tag_rect_y = 2;

	scr->panel.win = xcb_generate_id(dpy);

	mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
	val[0] = get_color(NORMAL_BG);
	val[1] = XCB_EVENT_MASK_BUTTON_PRESS;
	val[1] |= XCB_EVENT_MASK_BUTTON_RELEASE;
	val[1] |= XCB_EVENT_MASK_POINTER_MOTION;
	val[1] |= XCB_EVENT_MASK_VISIBILITY_CHANGE;
	val[1] |= XCB_EVENT_MASK_EXPOSURE;

	if (panel_top) {
		scr->panel.y = scr->y;
		scr->top = scr->panel.y + panel_height + PANEL_SCREEN_GAP;
	} else {
		scr->panel.y = (scr->h + scr->y) - panel_height;
		scr->top = scr->y;
	}

	xcb_create_window(dpy, XCB_COPY_FROM_PARENT, scr->panel.win,
			  rootscr->root,
			  scr->x, scr->panel.y, scr->w, panel_height, 0,
			  XCB_WINDOW_CLASS_INPUT_OUTPUT,
			  rootscr->root_visual, mask, val);
	xcb_flush(dpy); /* flush this operation otherwise panel will be
			   misplaced in multiscreen setup */

	xcb_change_property(dpy, XCB_PROP_MODE_REPLACE, scr->panel.win,
			    XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
			    sizeof("panel") - 1, "panel");

	xcb_change_property(dpy, XCB_PROP_MODE_REPLACE, scr->panel.win,
			    XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8,
			    sizeof("panel") - 1, "panel");

	scr->panel.gc = xcb_generate_id(dpy);
	mask = XCB_GC_FOREGROUND | XCB_GC_BACKGROUND;
	val[0] = val[1] = get_color(NORMAL_BG);
	xcb_create_gc(dpy, scr->panel.gc, scr->panel.win, mask, val);

	xcb_map_window(dpy, scr->panel.win);

	ii("screen %d, panel %#x geo %ux%u+%d+%d\n", scr->id, scr->panel.win,
	   scr->w, panel_height, scr->x, scr->panel.y);

	return true;
}

static void tray_notify(xcb_atom_t atom)
{
	xcb_client_message_event_t e = { 0 };

	e.response_type = XCB_CLIENT_MESSAGE;
	e.window = rootscr->root;
	e.type = XCB_ATOM_RESOURCE_MANAGER;
	e.format = 32;
	e.data.data32[0] = XCB_CURRENT_TIME;
	e.data.data32[1] = atom;
	e.data.data32[2] = defscr->panel.win;

	xcb_send_event(dpy, 0, rootscr->root, 0xffffff, (void *) &e);
}

static void init_tray(void)
{
	xcb_get_selection_owner_cookie_t c;
	xcb_get_selection_owner_reply_t *r;
	xcb_atom_t a_tray;
	char *name = xcb_atom_name_by_screen("_NET_SYSTEM_TRAY", defscr->id);

	if (!name) {
		ee("failed to get systray atom name\n");
		return;
	}

	a_tray = get_atom_by_name(name, strlen(name));

	ii("tray atom %d\n", a_tray);
	print_atom_name(a_tray);
	xcb_set_selection_owner(dpy, defscr->panel.win, a_tray,
				XCB_CURRENT_TIME);

	/* verify selection */
	c = xcb_get_selection_owner(dpy, a_tray);
	r = xcb_get_selection_owner_reply(dpy, c, NULL);
	if (!r) {
		ee("xcb_get_selection_owner(%s) failed\n", name);
	} else {
		if (r->owner != defscr->panel.win) {
			ww("systray owned by win %#x scr %d\n", r->owner,
			   defscr->id);
		} else {
			tray_notify(a_tray);
		}

		free(r);
	}

	free(name);
}

static void init_fonts(void)
{
	const char *font_size_str;
	const char *icons;
	const char *font;

	if (!(font = getenv("FWM_FONT"))) {
		ww("FWM_FONT variable is not set\n");
	} else {
		text_font = open_font(font, defscr->hdpi, defscr->vdpi);
		if (invalid_font_id(text_font)) {
			ww("FWM_FONT points to unusable font file '%s'\n",
			 font);
		}
	}

	if (!(icons = getenv("FWM_ICONS"))) {
		ww("FWM_ICONS variable is not set\n");
	} else {
		icon_font = open_font(icons, defscr->hdpi, defscr->vdpi);
		if (invalid_font_id(icon_font)) {
			ww("FWM_ICONS points to unusable font file '%s'\n",
			 icons);
		}
	}

	if (!invalid_font_id(icon_font)) {
		menu_icon = MENU_ICON_HOME;
		menu_icon_len = sizeof(MENU_ICON_HOME) - 1;
	} else {
		icon_font = text_font;
		menu_icon = MENU_ICON_DEF;
		menu_icon_len = sizeof(MENU_ICON_DEF) - 1;
	}

	if (!(font_size_str = getenv("FWM_FONT_SIZE"))) {
		ww("FWM_FONT_SIZE variable is not set\n");
	} else if ((font_size = strtof(font_size_str, NULL)) == 0) {
		font_size = DEFAULT_FONT_SIZE;
	}

	if (!(menu_text = create_text())) {
		ww("failed to allocate menu text\n");
	} else {
		set_text_font(menu_text, icon_font, font_size);
		set_text_str(menu_text, menu_icon, menu_icon_len);
		set_text_color(menu_text, get_color(NORMAL_FG),
			get_color(NORMAL_BG));
		get_text_size(menu_text, &menu_w, &menu_h);
	}

	if (!(div_text = create_text())) {
		ww("failed to allocate divider text\n");
	} else {
		set_text_font(div_text, text_font, font_size);
		set_text_str(div_text, div_icon, div_icon_len);
		set_text_color(div_text, get_color(NORMAL_FG),
			get_color(NORMAL_BG));
		get_text_size(div_text, &div_w, &div_h);
	}

	if (!(toolbox.text = create_text())) {
		ww("failed to allocate toolbox text\n");
	} else {
		set_text_font(toolbox.text, icon_font, font_size);
		set_text_color(toolbox.text, get_color(TOOLBOX_FG),
			get_color(TOOLBOX_BG));
	}
}

static void add_screen(struct screen *scr)
{
	list_init(&scr->dock);
	list_init(&scr->tags);

	if (!list_empty(&scr->tags)) {
		ii("current tag %p %s\n", list2tag(scr->tags.next),
			(list2tag(scr->tags.next))->name);
	}

	list_add(&screens, &scr->head);

	ii("add screen %d size (%u %u) pos (%d %d) dpi (%u %u)\n",
	 scr->id, scr->w, scr->h, scr->x, scr->y, scr->hdpi, scr->vdpi);
}

static void calc_screen_dpi(struct output *out, struct screen *scr)
{
	char dpi_str[sizeof("65535")];
	const char *dpi_env;

	if ((dpi_env = getenv("FWM_HDPI")) == NULL) {
		scr->hdpi = out->crtc->width / (out->info->mm_width / 25.4f);
	} else {
		scr->hdpi = atoi(dpi_env);
	}

	if ((dpi_env = getenv("FWM_VDPI")) == NULL) {
		scr->vdpi = out->crtc->height / (out->info->mm_height / 25.4f);
	} else {
		scr->vdpi = atoi(dpi_env);
	}

	if (scr->hdpi == 0) {
		scr->hdpi = 96;
	}

	if (scr->vdpi == 0) {
		scr->vdpi = 96;
	}

	snprintf(dpi_str, sizeof(dpi_str), "%u", scr->hdpi);
	setenv("FWM_HDPI", dpi_str, 1);

	snprintf(dpi_str, sizeof(dpi_str), "%u", scr->vdpi);
	setenv("FWM_VDPI", dpi_str, 1);
}

static void init_screen(struct output *out)
{
	struct screen *scr = calloc(1, sizeof(*scr));

	if (!scr)
		panic("calloc(%lu) failed\n", sizeof(*scr));

	scr->id = out->id;
	scr->out = out->handle;
	scr->x = out->crtc->x;
	scr->y = out->crtc->y;
	scr->w = out->crtc->width;
	scr->h = out->crtc->height;
	scr->name = strdup(out->name);
	scr->crtc = out->info->crtc;

	calc_screen_dpi(out, scr);
	add_screen(scr);
}

static void init_default_screen(void)
{
	struct screen *scr = calloc(1, sizeof(*scr));

	if (!scr)
		panic("calloc(%lu) failed\n", sizeof(*scr));

	scr->id = 0;
	scr->out = 0;
	scr->x = 0;
	scr->y = 0;
	scr->w = rootscr->width_in_pixels;
	scr->h = rootscr->height_in_pixels;
	scr->name = strdup("0");
	scr->hdpi = 96;
	scr->vdpi = 96;

	add_screen(scr);
}

static inline void reinit_screen(struct output *out, struct screen *scr)
{
	scr->x = out->crtc->x;
	scr->y = out->crtc->y;
	scr->w = out->crtc->width;
	scr->h = out->crtc->height;

	calc_screen_dpi(out, scr);

	ii("re-init screen %d '%s' geo %ux%u+%d+%d\n", scr->id, scr->name,
	 scr->w, scr->h + panel_height, scr->x, scr->y);

	if (scr->panel.gc == XCB_NONE || scr->panel.win == XCB_WINDOW_NONE)
		create_panel(scr);
}

static void update_clients(struct screen *scr)
{
	struct list_head *cur;
	list_walk(cur, &clients) {
		struct client *cli = glob2client(cur);
		if (cli->scr == scr)
			cli->scr = defscr;

	}
}

static inline uint8_t is_screen_clone(struct output *o, struct screen *s)
{
	return (o->crtc->width == s->w &&
	 o->crtc->height == s->h + panel_height &&
	 o->crtc->x == s->x &&
	 o->crtc->y == s->y);
}

static void init_crtc(struct output *out)
{
	struct list_head *cur;
	xcb_randr_get_crtc_info_cookie_t c;

	c = xcb_randr_get_crtc_info(dpy, out->info->crtc, out->cfg_ts);
	out->crtc = xcb_randr_get_crtc_info_reply(dpy, c, NULL);
	if (!out->crtc) { /* unused out */
		struct list_head *tmp;
		list_walk_safe(cur, tmp, &screens) {
			struct screen *scr = list2screen(cur);
			if (scr->out == out->handle) {
				update_clients(scr);
				list_del(&scr->head);
				free(scr->name);
				free(scr);
			}
		}
		return;
	}

	ii("crtc%d geo %ux%u%+d%+d\n", out->id, out->crtc->width,
	 out->crtc->height, out->crtc->x, out->crtc->y);

	/* find a screen that matches new geometry so we can re-use it */
	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (is_screen_clone(out, scr)) {
			ii("crtc%d is a clone of screen %d\n", out->id,
			 scr->id);
			free(scr->name);
			scr->name = strdup(out->name);
			goto out;
		}
	}

	/* adapt request screen geometry if none found */
	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->out == out->handle) {
			free(scr->name);
			scr->name = strdup(out->name);
			reinit_screen(out, scr);
			goto out;
		}
	}

	/* one screen per out; share same root window via common
	 * xcb_screen_t structure
	 */
	init_screen(out);

out:
	free(out->crtc);
	out->crtc = NULL;
}

static void init_output(struct output *out)
{
	strlen_t len;
	xcb_randr_get_output_info_cookie_t c;

	c = xcb_randr_get_output_info(dpy, out->handle, out->cfg_ts);
	out->info = xcb_randr_get_output_info_reply(dpy, c, NULL);
	if (!out->info)
		return;

	len = xcb_randr_get_output_info_name_length(out->info) + 1;
	if (len > sizeof(out->name))
		len = sizeof(out->name);
	snprintf(out->name, len, "%s",
	 xcb_randr_get_output_info_name(out->info));

	ii("out %s size %ux%u\n", out->name, out->info->mm_width,
	 out->info->mm_height);

	if (out->info->connection != XCB_RANDR_CONNECTION_CONNECTED) {
		ii("out %s not connected\n", out->name);
	} else {
		init_crtc(out);
	}

	free(out->info);
	out->info = NULL;
}

static void init_outputs(void)
{
	struct stat st;
	struct screen *scr;
	struct list_head *cur;
	xcb_randr_get_screen_resources_current_cookie_t c;
	xcb_randr_get_screen_resources_current_reply_t *r;
	xcb_randr_output_t *out;
	int len;
	struct output output;

	c = xcb_randr_get_screen_resources_current(dpy, rootscr->root);
	r = xcb_randr_get_screen_resources_current_reply(dpy, c, NULL);
	if (!r) {
		ii("RandR extension is not present\n");
		return;
	}

	len = xcb_randr_get_screen_resources_current_outputs_length(r);
	out = xcb_randr_get_screen_resources_current_outputs(r);
	ii("found %d screens\n", len);

	chdir(homedir);

	if (stat("panel/top", &st) == 0)
		panel_top = 1;
	else
		panel_top = 0;

	/* reset geometry of previously found screens */
	list_walk(cur, &screens) {
		scr = list2screen(cur);
		scr->x = scr->y = scr->w = scr->h = 0;
	}

	memset(&output, 0, sizeof(output));
	for (output.id = 0; output.id < len; output.id++) {
		output.cfg_ts = r->config_timestamp;
		output.handle = out[output.id];
		init_output(&output);
	}

	free(r);

	if (list_empty(&screens)) /* randr failed or not supported */
		init_default_screen();

	select_default_screen();

	if (!curscr)
		curscr = defscr;

	init_fonts();

	list_walk(cur, &screens) {
		scr = list2screen(cur);
		if (create_panel(scr))
			scr->h -= panel_height + PANEL_SCREEN_GAP;

		struct list_head *c;
		list_walk(c, &clients) {
			struct client *cli = glob2client(c);
			if (cli->scr == scr)
				recalc_client_pos(cli);
		}

		reset_screen_panel(scr);
		reinit_panel(scr); /* force reinit panel */
	}

	list_init(&clients); /* now can safely reset client's list */

	init_tray();
	focus_root();
	scan_clients(false);

	list_walk(cur, &screens) {
		scr = list2screen(cur);
		/* redraw panel to remove visual artefacts */
		redraw_panel(scr, NULL, 0);

		ii("screen %d geo %ux%u+%d+%d size (%d %d)\n", scr->id, scr->w,
		 scr->h, scr->x, scr->y, scr->x + scr->w, scr->y + scr->h);
	}

	restore_current_tag();
}

static void load_color(const char *path, struct color *color)
{
	uint8_t buf[sizeof("0xffffff")];
	uint32_t tmp;
	int fd;
	FILE *f;

	color->val = color->def;

	fd = open(path, O_RDONLY);
	if (fd < 3) {
		if ((f = fopen(path, "w"))) {
			fprintf(f, "%#x", color->val);
			fclose(f);
		}
	} else { /* at least 0x0 */
		memset(buf, 0, sizeof(buf));
		read(fd, buf, sizeof(buf));
		close(fd);
		errno = 0;
		tmp = strtol((const char *) buf, NULL, 16);
		if (errno == 0) {
			color->val = tmp;
		}
	}
}

static void init_colors(void)
{
	uint16_t len = homelen + sizeof("/colors/") + UCHAR_MAX;
	char path[len];
	struct color *ptr = defcolors;

	while (ptr->fname) {
		snprintf(path, len, "%s/colors/%s", homedir, ptr->fname);
		load_color(path, ptr++);
	}
}

static void focus_screen(uint8_t id)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->id == id) {
			dd("focus screen %u tag %s\n", id, scr->tag->name);
			focus_tag(scr, scr->tag);
			curscr = scr;
			warp_pointer(rootscr->root, curscr->x + curscr->w / 2,
				     curscr->top + curscr->h / 2);
			return;
		}
	}
}

static void focus_tag_by_id(uint8_t id)
{
	struct list_head *curscr;

	list_walk(curscr, &screens) {
		struct screen *scr = list2screen(curscr);
		struct list_head *curtag;

		list_walk(curtag, &scr->tags) {
			struct tag *tag = list2tag(curtag);
			if (tag && tag->id == id) {
				focus_tag(scr, tag);
				return;
			}
		}
	}
}

static void focus_window_request(xcb_window_t win)
{
	if (win != XCB_WINDOW_NONE) {
		raise_window(win);
		center_window_pointer(win);
	}
}

static void move_window_request(xcb_window_t win)
{
	struct client *cli;

	if (win == XCB_WINDOW_NONE) {
		return;
	} else if ((cli = win2cli(win)) == NULL) {
		return;
	}

	cli->flags |= CLI_FLG_MOVE;

	center_pointer(cli);
	raise_window(win);
	init_motion(win);

	motion_menu = true;
}

static void place_window_request(xcb_window_t win, enum winpos pos)
{
	struct arg arg = {0};

	if (win == XCB_WINDOW_NONE) {
		return;
	} else if ((arg.cli = win2cli(win)) == NULL) {
		return;
	}

	arg.scr = get_current_screen();
	arg.cli->pos = pos;
	place_window(&arg);
}

static void pin_window_request(xcb_window_t win)
{
	struct arg arg = {0};

	if (win == XCB_WINDOW_NONE) {
		return;
	}
	if ((arg.cli = win2cli(win)) == NULL) {
		return;
	}

	pin_window(&arg);
}

static void retag_window_request(xcb_window_t win, uint8_t tag_id)
{
	struct list_head *scr_it;

	if (win == XCB_WINDOW_NONE) {
		return;
	}

	list_walk(scr_it, &screens) {
		struct screen *scr = list2screen(scr_it);
		struct list_head *tag_it;
		list_walk(tag_it, &scr->tags) {
			struct tag *tag = list2tag(tag_it);
			if (tag != NULL && tag->id == tag_id) {
				struct client *cli = win2cli(win);
				if (cli != NULL) {
					do_retag(scr, tag, cli);
					return;
				}
			}
		}
	}
}

/* move tag one position left (dir < 0) or right on the panel */
static void move_tag_request(uint8_t scr_id, uint8_t tag_id, int dir)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		struct list_head *it;

		if (scr->id != scr_id)
			continue;

		list_walk(it, &scr->tags) {
			struct tag *tag = list2tag(it);
			struct list_head *nb;

			if (tag->id != tag_id)
				continue;

			nb = dir < 0 ? tag->head.prev : tag->head.next;
			if (nb == &scr->tags)
				return; /* already first or last */

			list_del(&tag->head);

			if (dir < 0)
				list_add(nb, &tag->head); /* before neighbour */
			else
				list_top(nb, &tag->head); /* after neighbour */

			write_tag_order(scr);
			refresh_panel(scr->id);
			return;
		}
	}
}

static void lock_screen(void)
{
	struct list_head *cur;
	uint32_t val[2];

	if (screen_locked_)
		return;

	screen_locked_ = true;
	lock_deferred_num_ = 0;
	destroy_toolbox();

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (scr->panel.win != XCB_WINDOW_NONE)
			xcb_unmap_window(dpy, scr->panel.win);
		if (scr->tag)
			hide_windows(scr->tag); /* others are hidden already */
	}

	/* black cover at the bottom of the stack: above root background but
	 * below the locker; max size so it stays big enough when outputs
	 * change while locked */
	lock_cover_ = xcb_generate_id(dpy);
	val[0] = 0x000000;
	val[1] = 1; /* override redirect: not managed */
	xcb_create_window(dpy, XCB_COPY_FROM_PARENT, lock_cover_,
	 rootscr->root, 0, 0, INT16_MAX, INT16_MAX, 0,
	 XCB_WINDOW_CLASS_INPUT_OUTPUT, rootscr->root_visual,
	 XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, val);
	val[0] = XCB_STACK_MODE_BELOW; /* restack first, then map: no flash */
	xcb_configure_window(dpy, lock_cover_, XCB_CONFIG_WINDOW_STACK_MODE,
	 val);
	xcb_map_window(dpy, lock_cover_);
	xcb_flush(dpy);

	ii("screen locked, windows hidden\n");
}

static void unlock_screen(void)
{
	struct list_head *cur;
	uint8_t i;

	/* also called on unblank without lock, then just show panels */
	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (scr->panel.win != XCB_WINDOW_NONE) {
			/* unmapped panel lost its content: redraw all of it on
			 * expose, its visibility state may look unchanged */
			scr->panel.refresh = 1;
			xcb_map_window(dpy, scr->panel.win);
		}
	}

	if (!screen_locked_)
		return;

	screen_locked_ = false;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (scr->tag && scr != curscr)
			show_windows(scr->tag, 0);
	}

	if (curscr && curscr->tag) /* last: it gets focus */
		show_windows(curscr->tag, 1);

	for (i = 0; i < lock_deferred_num_; i++) {
		if (window_status(lock_deferred_[i]) != WIN_STATUS_UNKNOWN)
			map_window(lock_deferred_[i], false);
	}

	lock_deferred_num_ = 0;

	if (lock_cover_ != XCB_WINDOW_NONE) {
		xcb_destroy_window(dpy, lock_cover_);
		lock_cover_ = XCB_WINDOW_NONE;
	}

	xcb_flush(dpy);
	ii("screen unlocked\n");
}

#define match(str0, str1) strncmp(str0, str1, sizeof(str1) - 1) == 0

static void handle_user_request(int fd)
{
	char req[64] = {0};
	struct sprop name;

	if (fd < 0) {
		get_sprop(&name, rootscr->root, XCB_ATOM_WM_NAME, UCHAR_MAX);
		if (!name.ptr) {
			get_sprop(&name, rootscr->root, a_net_wm_name, UINT_MAX);
			if (!name.ptr)
				return;
		}
	} else {
		if ((name.len = read(fd, req, sizeof(req))) < 1) {
			ee("read(%d) failed, %s\n", fd, strerror(errno));
			return;
		}

		req[name.len] = '\0';
		name.str = req;
		name.ptr = NULL;
	}

	ii("handle request '%s' len %u\n", name.str, name.len);

	if (match(name.str, "reload-keys")) {
		init_keys();
	} else if (match(name.str, "screen-locked")) {
		lock_screen();
	} else if (match(name.str, "screen-unlocked")) {
		unlock_screen();
	} else if (match(name.str, "refresh-panel")) {
		const char *arg = &name.str[sizeof("refresh-panel")];
		if (arg != NULL) {
			refresh_panel(atoi(arg));
		}
	} else if (match(name.str, "focus-screen")) {
		const char *arg = &name.str[sizeof("focus-screen")];
		if (arg != NULL) {
			focus_screen(atoi(arg));
		}
	} else if (match(name.str, "focus-tag")) {
		const char *arg = &name.str[sizeof("focus-tag")];
		if (arg != NULL) {
			focus_tag_by_id(atoi(arg));
		}
	} else if (match(name.str, "move-tag")) { /* <screen> <tag> left|right */
		unsigned scr_id;
		unsigned tag_id;
		char dir[8];

		if (sscanf(&name.str[sizeof("move-tag") - 1], "%u %u %7s",
		 &scr_id, &tag_id, dir) == 3 && scr_id < UCHAR_MAX &&
		 tag_id < UCHAR_MAX) {
			if (strcmp(dir, "left") == 0)
				move_tag_request(scr_id, tag_id, -1);
			else if (strcmp(dir, "right") == 0)
				move_tag_request(scr_id, tag_id, 1);
		}
	} else if (match(name.str, "move-window")) {
		const char *arg = &name.str[sizeof("move-window")];
		if (arg != NULL) {
			move_window_request(atoi(arg));
		}
	} else if (match(name.str, "retag-window")) {
		const char *arg = &name.str[sizeof("retag-window")];
		if (arg != NULL) {
			const char *arg2 = strchr(arg, ' ');
			if (arg2 != NULL) {
				retag_window_request(atoi(arg), atoi(arg2));
			}
		}
	} else if (match(name.str, "pin-window")) {
		const char *arg = &name.str[sizeof("pin-window")];
		if (arg != NULL) {
			pin_window_request(atoi(arg));
		}
	} else if (match(name.str, "expand-window")) {
		const char *arg = &name.str[sizeof("expand-window")];
		if (arg != NULL) {
			place_window_request(atoi(arg), WIN_POS_FILL);
		}
	} else if (match(name.str, "center-window")) {
		const char *arg = &name.str[sizeof("center-window")];
		if (arg != NULL) {
			place_window_request(atoi(arg), WIN_POS_CENTER);
		}
	} else if (match(name.str, "close-window")) {
		const char *arg = &name.str[sizeof("close-window")];
		if (arg != NULL) {
			close_window(atoi(arg));
		}
	} else if (match(name.str, "focus-window")) {
		const char *arg = &name.str[sizeof("focus-window")];
		if (arg != NULL) {
			focus_window_request(atoi(arg));
		}
	} else if (match(name.str, "flag-window")) {
		const char *win = &name.str[sizeof("flag-window")];
		if (win != NULL) {
			struct arg arg = { .cli = win2cli(atoi(win)) };
			flag_window(&arg);
		}
	} else if (match(name.str, "make-grid")) {
		struct arg arg = { .data = 0, };
		make_grid(&arg);
	} else if (match(name.str, "reload-colors")) {
		struct list_head *cur;

		init_colors();

		list_walk(cur, &screens) {
			redraw_panel(list2screen(cur), NULL, 1);
		}
	}

	free(name.ptr);
	xcb_flush(dpy);
}

#undef match

static bool match_area(struct screen *scr, enum panel_area area, int16_t x)
{
	int x1 = scr->items[area].x + scr->x;
	int x2 = x1 + scr->items[area].w;
	return (x >= x1 && x < x2); /* areas are adjacent, do not overlap */
}

#ifdef VERBOSE
#define dump_coords(scr, x) ;
#else
#define dump_coords(scr, ex) {\
	int i;\
	for (i = 0; i < PANEL_AREA_MAX; i++) {\
		ii("%d: %d <= %d <= %d (w = %d)\n", i, scr->items[i].x, ex,\
		   scr->items[i + 1].x, scr->items[i].w);\
		if (match_area(scr, i, ex))\
			ii("inside element %d\n", i);\
	}\
}
#endif

static void prepare_motion(struct client *cli)
{
	if (cli == NULL) {
		return;
	}

	cli->flags |= CLI_FLG_MOVE;
	raise_window(cli->win);
	center_pointer(cli);
	init_motion(cli->win);
	raise_all_panels();
	redraw_panel(cli->scr, NULL, 0);
	xcb_flush(dpy);
}

/* Tag drag and drop: press a tag and hold it for TAG_LONG_PRESS ms, then
 * move the pointer. The tag box follows the pointer horizontally only and
 * stays within tags area; other tags make room for it and the order is
 * saved on release. A short click works as before. */

#define TAG_DRAG_MIN_MOVE 2 /* px, ignore jitter */

static struct {
	struct screen *scr;
	struct tag *tag; /* pressed tag */
	xcb_timestamp_t time; /* press time */
	int16_t press_x; /* panel coordinates */
	int16_t dx; /* pointer offset inside dragged box */
	int16_t x; /* dragged box position */
	int16_t min; /* range of box position, fixed when drag starts */
	int16_t max;
	uint8_t drop; /* position among other tags where it goes */
	bool armed; /* button is held on a tag */
	bool active; /* dragging */
	bool cycle; /* pressed current tag: cycle windows on click */
} tag_drag;

static int16_t tags_start(struct screen *scr)
{
	return scr->items[PANEL_AREA_TAGS].x;
}

static int16_t tags_end(struct screen *scr)
{
	struct tag *last = list2tag(scr->tags.prev);
	return last->x + last->w; /* layout_tags() keeps list in panel order */
}

/* Dropped tag goes to the slot closest to the box: slot k is where the box
 * would be with k other tags in front of it. Ends of the range are exactly
 * the first and the last slot, so the box can always get there, and it does
 * not depend on current layout, i.e. nothing flip-flops. */
static void update_tag_drop(void)
{
	struct list_head *cur;
	int16_t slot = tag_drag.min;
	int best = abs(tag_drag.x - slot);
	uint8_t idx = 0;

	tag_drag.drop = 0;

	list_walk(cur, &tag_drag.scr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag == tag_drag.tag)
			continue;

		slot += tag->w + panel_space;
		idx++;

		if (abs(tag_drag.x - slot) < best) {
			best = abs(tag_drag.x - slot);
			tag_drag.drop = idx;
		}
	}
}

static void draw_tag_drag(void)
{
	struct screen *scr = tag_drag.scr;
	struct list_head *cur;
	struct area area;
	int16_t x = tags_start(scr);
	uint8_t drop;
	uint8_t idx = 0;

	update_tag_drop();
	drop = tag_drag.drop;

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag == tag_drag.tag)
			continue;

		if (idx++ == drop) /* room for dragged tag */
			x += tag_drag.tag->w + panel_space;

		tag->x = x;
		x += tag->w + panel_space;
	}

	area.color = get_color(NORMAL_BG);
	area.rect.x = tags_start(scr);
	area.rect.y = tag_rect_y;
	area.rect.width = tag_drag.max + tag_drag.tag->w - tags_start(scr);
	area.rect.height = tag_rect_h;
	clear_area(scr->panel.win, scr->panel.gc, &area);

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag == tag_drag.tag)
			continue;

		print_tag(scr, tag, tag == scr->tag ?
		 ITEM_FLG_ACTIVE : ITEM_FLG_NORMAL);
	}

	tag_drag.tag->x = tag_drag.x; /* on top of others */
	print_tag(scr, tag_drag.tag, ITEM_FLG_FOCUSED);
	xcb_flush(dpy);
}

static void tag_drag_press(struct screen *scr, int16_t x, int16_t y,
 xcb_timestamp_t time)
{
	struct list_head *cur;

	memset(&tag_drag, 0, sizeof(tag_drag));

	list_walk(cur, &scr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag_pointed(tag, x, y)) {
			tag_drag.tag = tag;
			break;
		}
	}

	if (!tag_drag.tag)
		return;

	tag_drag.scr = scr;
	tag_drag.time = time;
	tag_drag.press_x = x;
	tag_drag.armed = true;
	tag_drag.cycle = (tag_drag.tag == scr->tag);
}

static void tag_drag_motion(int16_t x, xcb_timestamp_t time)
{
	if (!tag_drag.active) {
		if (list_single(&tag_drag.scr->tags))
			return; /* nowhere to move */
		else if ((xcb_timestamp_t)(time - tag_drag.time) < TAG_LONG_PRESS)
			return; /* not a long press (yet) */
		else if (abs(x - tag_drag.press_x) < TAG_DRAG_MIN_MOVE)
			return;

		tag_drag.active = true;
		tag_drag.dx = tag_drag.press_x - tag_drag.tag->x;
		/* layout is still the normal one here */
		tag_drag.min = tags_start(tag_drag.scr);
		tag_drag.max = tags_end(tag_drag.scr) - tag_drag.tag->w;
	}

	/* strictly horizontal, within tags area */
	tag_drag.x = x - tag_drag.dx;

	if (tag_drag.x < tag_drag.min)
		tag_drag.x = tag_drag.min;
	else if (tag_drag.x > tag_drag.max)
		tag_drag.x = tag_drag.max;

	draw_tag_drag();
}

static void tag_drag_release(int16_t y)
{
	struct screen *scr = tag_drag.scr;

	if (tag_drag.active) {
		struct list_head *cur;
		uint8_t drop = tag_drag.drop;
		uint8_t idx = 0;

		list_del(&tag_drag.tag->head);

		list_walk(cur, &scr->tags) {
			if (idx++ == drop)
				break;
		}

		list_add(cur, &tag_drag.tag->head); /* before cur or at end */
		write_tag_order(scr);
		refresh_panel(scr->id); /* redraws tags at their places */
	} else if (tag_drag.cycle) { /* click on current tag */
		select_tag(scr, tag_drag.press_x, y);
	}

	memset(&tag_drag, 0, sizeof(tag_drag));
	xcb_flush(dpy);
}

static bool match_screen(xcb_button_press_event_t *e, struct screen *scr)
{
	if (match_area(scr, PANEL_AREA_TAGS, e->root_x)) {
		dd("panel press time %u\n", e->time);
		tag_time = e->time;
		tag_drag_press(scr, e->event_x, e->root_y, e->time);

		/* other tag is selected at once, it can be dragged right
		 * away; current one cycles its windows on click only, i.e.
		 * not when it is dragged */
		if (!tag_drag.cycle)
			select_tag(scr, e->event_x, e->root_y);

		xcb_flush(dpy);
	} else if (match_area(scr, PANEL_AREA_TITLE, e->root_x)) {
		scr->flags |= SCR_FLG_SWITCH_WINDOW_NOWARP;
		switch_window(scr, DIR_NEXT);
	} else if (match_area(scr, PANEL_AREA_DOCK, e->root_x)) {
		return true;
	} else if (match_area(scr, PANEL_AREA_DIV, e->root_x)) {
		redraw_panel(scr, front_client(scr->tag), 0);
	} else {
		dd("event is outside of screen '%s'\n", scr->name);
		return false;
	}

	return true;
}

static void panel_button_press(xcb_button_press_event_t *e)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (match_screen(e, scr)) {
			return;
		}
	}
}

static void handle_button_release(xcb_button_release_event_t *e)
{
	struct client *cli;

	te("XCB_BUTTON_RELEASE: pos %d,%d, event %#x, child %#x\n",
		e->root_x, e->root_y, e->event, e->child);

	if (tag_drag.armed) { /* press was on a tag */
		tag_drag_release(e->root_y);
		return;
	}

	if (motion_menu) {
		motion_menu = false;
	} else {
		if (motion) {
			motion = false;
			xcb_ungrab_pointer(dpy, XCB_CURRENT_TIME);
		}
	}

	if (toolbox.win != XCB_WINDOW_NONE) {
		if (e->event == toolbox.win || e->child == toolbox.win) {
			if (e->time - toolbox_time < TAG_LONG_PRESS) {
				struct arg arg = { .cli = toolbox.cli, };
				show_window_menu(&arg);
			} else if (toolbox.cli) {
				prepare_motion(toolbox.cli);
			}
			return;
		}
	}

	cli = win2cli(e->child);
	if (cli != NULL && cli->flags & CLI_FLG_MOVE) {
		cli->flags &= ~CLI_FLG_MOVE;
		return;
	}

	curscr = coord2scr(e->root_x, e->root_y);
	if (curscr->panel.win == e->event || curscr->panel.win == e->child) {
		// show menus on button release otherwise app will fail to grab
		// pointer.
		if (match_area(curscr, PANEL_AREA_MENU, e->root_x)) {
			show_main_menu();
		} else if (match_area(curscr, PANEL_AREA_DIV, e->root_x)) {
			show_tags_menu(); // panel is redrawn on press
		}
	} else if (cli && cli->pos) {
		struct arg arg = {0};

		arg.scr = get_current_screen();
		arg.cli = cli;
		place_window(&arg);
	}

	xcb_flush(dpy);
}

static void handle_button_press(xcb_button_press_event_t *e)
{
	struct client *cli;

	te("XCB_BUTTON_PRESS: root %#x, pos %d,%d; event %#x, pos %d,%d; "
	   "child %#x, detail %d\n", e->root, e->root_x, e->root_y, e->event,
	   e->event_x, e->event_y, e->child, e->detail);

	if (toolbox.win != XCB_WINDOW_NONE) {
		if (toolbox.win == e->event || toolbox.win == e->child) {
			ii("toolbox %#x press time %u\n", toolbox.win, e->time);
			toolbox_time = e->time;
			if (toolbox.cli) {
				raise_window(toolbox.cli->win);
			}
			return;
		}
	}

	curscr = coord2scr(e->root_x, e->root_y);
	trace_screen_metrics(curscr);

	switch (e->detail) {
	case MOUSE_BTN_LEFT:
		if (curscr->panel.win == e->event) {
			panel_button_press(e);
			return;
		} else if ((cli = win2cli(e->child)) != NULL) {
			raise_window(e->child);
			center_window_pointer(e->child);
		}
		break;
	case MOUSE_BTN_MID:
		break;
	case MOUSE_BTN_RIGHT:
		panel_items_stat(curscr);
		break;
	default:
		break;
	}

	/* pressed with modifier */

	if (e->event != e->root || e->child == XCB_WINDOW_NONE) {
		return;
	}

	/* prepare for motion event */

	if (!(cli = tag2cli(curscr->tag, e->child))) {
		raise_window(e->child);
	} else {
		struct arg arg = { .cli = cli, .kmap = NULL, };
		raise_client(&arg);
	}

	raise_panel(curscr);

	/* subscribe to motion events */
	xcb_grab_pointer(dpy, 0, e->root,
			 XCB_EVENT_MASK_BUTTON_MOTION |
			 XCB_EVENT_MASK_BUTTON_RELEASE,
			 XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC,
			 e->child, XCB_NONE, XCB_CURRENT_TIME);
	xcb_flush(dpy);

	motion_init_x = motion_init_y = 0;
	motion = true;
}

static void handle_panel_motion(int16_t x, int16_t y)
{
	struct list_head *cur;

	list_walk(cur, &curscr->tags) {
		struct tag *tag = list2tag(cur);

		if (tag == curscr->tag) {
			continue;
		} else if (!tag_pointed(tag, x, y)) {
			if (tag->flags & ITEM_FLG_FOCUSED)
				print_tag(curscr, tag, ITEM_FLG_NORMAL);
		} else if (tag_pointed(tag, x, y)) {
			if (!(tag->flags & ITEM_FLG_FOCUSED))
				print_tag(curscr, tag, ITEM_FLG_FOCUSED);
		}
	}
}

#define MOTION_ZONE_DIV 7
#define MOTION_ZONE_MUL 3

static void motion_place(struct client *cli, int16_t x, int16_t y)
{
	uint32_t color = get_color(NOTICE_BG);
	uint16_t dw = curscr->w / MOTION_ZONE_DIV;
	uint16_t dh = curscr->h / MOTION_ZONE_DIV;
	uint16_t sw = curscr->x + curscr->w;
	uint16_t sh = curscr->y + curscr->h + panel_height;
	int16_t sx = curscr->x;
	int16_t sy = curscr->y;
	uint16_t dw2 = dw * MOTION_ZONE_MUL;
	uint16_t dh2 = dh * MOTION_ZONE_MUL;

	if (x >= sx  && x < sx + dw && y >= sy && y < sy + dh) {
		cli->pos = WIN_POS_TOP_LEFT;
	} else if (x >= sx && x < sx + dw && y > sh - dh && y <= sh) {
		cli->pos = WIN_POS_BOTTOM_LEFT;
	} else if (x > sw - dw && x <= sw && y >= sy && y < sy + dh) {
		cli->pos = WIN_POS_TOP_RIGHT;
	} else if (x > sw - dw && x <= sw && y > sh - dh && y <= sh) {
		cli->pos = WIN_POS_BOTTOM_RIGHT;
	} else if (x > sx + dw2 && x <= sw - dw2 && y > sy && y < sy + dh) {
		cli->pos = WIN_POS_TOP_FILL;
	} else if (x > sx + dw2 && x <= sw - dw2 && y > sh - dh && y <= sh) {
		cli->pos = WIN_POS_BOTTOM_FILL;
	} else if (x >= sx && x <= sx + dw && y > sy + dh2 && y <= sh - dh2) {
		cli->pos = WIN_POS_LEFT_FILL;
	} else if (x > sw - dw && x <= sw && y > sy + dh2 && y < sh - dh2) {
		cli->pos = WIN_POS_RIGHT_FILL;
	} else {
		cli->pos = 0;
		color = get_color(ACTIVE_BG);
	}

	cli->div = 1;
	border_color(cli->win, color);
}

static void handle_motion_notify(xcb_motion_notify_event_t *e)
{
	uint16_t mask;
	uint32_t val[2];
	struct client *cli;

	te("XCB_MOTION_NOTIFY: root %+d%+d, event %#x %+d%+d, child %#x\n",
	   e->root_x, e->root_y, e->event, e->event_x, e->event_y, e->child);

	if (tag_drag.armed) { /* button is held on a tag, see tag_drag */
		tag_drag_motion(e->root_x - tag_drag.scr->x, e->time);
		return;
	}

	motion_menu = false;
	if (toolbox.win != XCB_WINDOW_NONE && e->child == toolbox.win) {
		return;
	}

	if ((curscr = coord2scr(e->root_x, e->root_y)) == NULL) {
		return;
	}

	trace_screen_metrics(curscr);
	cli = win2cli(e->child); /* window is being moved so search in global list */

	if (cli && cli->flags & CLI_FLG_PANEL) {
		dd("win %#x is not moveable\n", cli->win);
		return;
	} else if (curscr && curscr->panel.win == e->child) {
		/* panel window is a child in motion with modifier key */
		handle_panel_motion(e->event_x, e->event_y);
		return;
	} else if (!e->child || !cli) {
		if (e->child)
			ww("win %#x is not managed\n", e->child);
		return;
	}

	motion_place(cli, e->root_x, e->root_y);

	/* save initial coords on the first move */

	if (!motion_init_x)
		motion_init_x = cli->x;

	if (!motion_init_y)
		motion_init_y = cli->y;

	cli->x = e->root_x - cli->w / 2 - BORDER_WIDTH;
	cli->y = e->root_y - cli->h / 2 - BORDER_WIDTH;

	mask = XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y;
	val[0] = cli->x;
	val[1] = cli->y;
	xcb_configure_window(dpy, cli->win, mask, val);
	cli->ts = time_us();

	if (cli->scr != curscr && !(cli->flags & CLI_FLG_DOCK)) { /* retag */
		list_del(&cli->head);
		list_add(&curscr->tag->clients, &cli->head);
		cli->tag = curscr->tag;
		cli->scr = curscr;
		ii("win %#x now on tag %s screen %d\n", e->child,
		   curscr->tag->name, curscr->id);
		store_client(cli, 0);
	}

	xcb_flush(dpy);
}

static void handle_key_release(xcb_key_release_event_t *e)
{
	te("XCB_KEY_RELEASE: root %#x, win %#x, child %#x, key %d\n",
	  e->root, e->event, e->child, e->detail);

	curscr->flags &= ~SCR_FLG_SWITCH_WINDOW;

	if (curscr->flags & SCR_FLG_CLIENT_RETAG) {
		curscr->flags &= ~SCR_FLG_CLIENT_RETAG;
		show_windows(curscr->tag, 1);
	}
}

static void handle_key_press(xcb_key_press_event_t *e)
{
	struct list_head *cur;

	te("screen %d, event %#x, child %#x, key %#x, state %#x, pos %d,%d\n",
	   curscr->id, e->event, e->child,
	   e->detail, e->state, e->root_x, e->root_y);

	if (e->event == rootscr->root) {
		e->event = e->child;
	}

	list_walk(cur, &keymap) {
		struct keymap *kmap = list2keymap(cur);

		if (kmap->key == e->detail && kmap->mod == e->state) {
			struct arg arg = {
				.kmap = kmap,
				.data = 0,
				.cli = win2cli(e->event),
			};

			update_current_window_var(e->event);

			curscr = coord2scr(e->root_x, e->root_y);
			if (kmap->action == retag_client) {
				curscr->flags |= SCR_FLG_CLIENT_RETAG;
			} else if (kmap->action == show_window_menu) {
				raise_window(e->event);
				focus_window(e->event);
			}

			arg.scr = curscr;
			kmap->action(&arg);
			return;
		}
	}
}

static inline const char *visibilty_state_str(uint8_t state)
{
	switch (state) {
	case XCB_VISIBILITY_UNOBSCURED:
		return "XCB_VISIBILITY_UNOBSCURED";
	case XCB_VISIBILITY_PARTIALLY_OBSCURED:
		return "XCB_VISIBILITY_PARTIALLY_OBSCURED";
	case XCB_VISIBILITY_FULLY_OBSCURED:
		return "XCB_VISIBILITY_FULLY_OBSCURED";
	default:
		return "UNKNOWN_XCB_VISIBILITY_STATE";
	}
}

static void handle_visibility(xcb_visibility_notify_event_t *e)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);
		if (scr->panel.win == e->window) {
			dd("panel visibility: %s\n",
				visibilty_state_str(e->state));
			if (scr->panel.visibility_state != e->state) {
				scr->panel.refresh = 1;
				scr->panel.visibility_state = e->state;
			}

			if (e->state == XCB_VISIBILITY_UNOBSCURED) {
				return;
			}
			break;
		}
	}

	if (toolbox.win != XCB_WINDOW_NONE && toolbox.win == e->window) {
		ii("toolbox visibility: %s\n", visibilty_state_str(e->state));
	}

	// Keep unmanaged windows on top, but never above the locker.
	if (win2cli(e->window) == NULL && !screen_locked_) {
		raise_window(e->window);
		focus_window(e->window);
	}
}

static void handle_exposure(xcb_expose_event_t *e)
{
	struct list_head *cur;

	list_walk(cur, &screens) {
		struct screen *scr = list2screen(cur);

		if (scr->panel.win != e->window) {
			continue;
		} else if (scr->panel.refresh) {
			struct client *cli = pointer2cli();
			if (cli) {
				focus_client(cli);
			}

			redraw_panel(scr, front_client(scr->tag), 0);
			scr->panel.refresh = 0;
		}
		break;
	}
}

static void handle_unmap_notify(xcb_unmap_notify_event_t *e)
{
	struct list_head *cur;
	xcb_window_t leader;

	if (window_status(e->window) == WIN_STATUS_UNKNOWN) {
		tt("window %#x gone\n", e->window);
		del_window(e->window);
		return;
	}

	if (!(leader = window_leader(e->window)))
		return;

	list_walk(cur, &configs) {
		struct config *cfg = list2cfg(cur);

		if (!cfg || !cfg->win || window_leader(cfg->win) != leader)
			continue;

		add_window(cfg->win, WIN_FLG_USER);
		break;
	}
}

static void handle_focus_in_notify(xcb_focus_in_event_t *e)
{
	if (toolbox.win != XCB_WINDOW_NONE && e->event == toolbox.win) {
		return;
	}

	// NOTE: do whatever here but do not try to focus window here beause it
	// will create recursive focus in event.
}

static void handle_focus_out_notify(xcb_focus_out_event_t *e)
{
	if (toolbox.win != XCB_WINDOW_NONE && e->event == toolbox.win) {
		return;
	}

	unfocus_window(e->event);
}

static void handle_enter_notify(xcb_enter_notify_event_t *e)
{
	struct client *cli;

	te("XCB_ENTER_NOTIFY: root %#x, event %#x, child %#x\n", e->root,
		e->event, e->child);
	te("detail %#x, state %#x, mode %#x\n", e->detail, e->state, e->mode);
	te("at root %d,%d event %d,%d\n", e->root_x, e->root_y, e->event_x,
		e->event_y);

	if (toolbox.win != XCB_WINDOW_NONE && e->event == toolbox.win) {
		return;
	} else if (curscr && curscr->panel.win == e->event) {
		return;
	} else if (!(cli = pointer2cli())) {
		if (!(cli = win2cli(e->event))) {
			uint8_t color_idx = get_window_bc(e->event);

			dd("enter unmanaged window %#x\n", e->event);
			focus_window(e->event);
			if (color_idx == 0) {
				border_color(e->event, get_color(POPUP_BC));
			} else {
				border_color(e->event, get_color(color_idx));
			}
			xcb_flush(dpy);
			return;
		}
	}

	if (e->mode == MOD) {
		raise_window(e->event);
	}

	show_toolbox(cli);
	focus_client(cli);
	xcb_flush(dpy);
}

static void handle_leave_notify(xcb_leave_notify_event_t *e)
{
	struct client *cli;

	if (toolbox.win != XCB_WINDOW_NONE && e->event == toolbox.win) {
		return;
	}

	if ((cli = win2cli(e->event)) && cli->flags & CLI_FLG_POPUP) {
		close_client(&cli);
		focus_root_ = 1;
	}
}

static void handle_wmname_cli(struct client *cli)
{
	struct area area;

	area.color = get_color(ALERT_BG);
	area.rect.x = cli->tag->x;
	area.rect.y = tag_rect_y;
	area.rect.width = cli->tag->w;
	area.rect.height = tag_rect_h;
	clear_area(cli->scr->panel.win, cli->scr->panel.gc, &area);

	set_text_str(cli->scr->panel.text, cli->tag->name, cli->tag->nlen);
	set_text_pos(cli->scr->panel.text, cli->tag->x + tag_text_margin,
	 panel_text_y);
	set_text_color(cli->scr->panel.text, get_color(NOTICE_FG), area.color);
	draw_panel_text(&cli->scr->panel, cli->scr->panel.text);
}

static void handle_wmname(xcb_property_notify_event_t *e)
{
	struct client *cli = win2cli(e->window);

/* FIXME: sometimes event window contains wrong title
 * Reproduce:
 * 1. Run terminal on another tag
 * 2. In shell: cd; sleep 5; cd /usr/share/icons/gnome/scalable/places/
 * 3. Switch to another tag
 * 4. See current window gets title of window from another tag
 */
	if (cli && cli->tag == curscr->tag) {
		print_title(cli->scr, e->window);
		xcb_flush(dpy);
	} else if (cli) {
		handle_wmname_cli(cli);
		xcb_flush(dpy);
	}
}

/* fwm-dock changed its content and wants another width */
static void handle_dock_width(xcb_window_t win)
{
	struct client *cli = win2cli(win);
	uint32_t w;

	if (!cli || !(cli->flags & CLI_FLG_DOCK) || cli->flags & CLI_FLG_TRAY)
		return;

	w = get_window_property(win, a_fwm_dock_width);
	if (w == 0 || w == cli->w || w > cli->scr->w / 2) /* sanity check */
		return;

	dd("dock win %#x width %u --> %u\n", win, cli->w, w);
	cli->w = w;
	arrange_dock(cli->scr);
	xcb_flush(dpy);
}

static void handle_property_notify(xcb_property_notify_event_t *e)
{
	print_atom_name(e->atom);

	if (e->atom == a_fwm_dock_width) {
		handle_dock_width(e->window);
		return;
	}

	if (e->atom == XCB_ATOM_WM_NAME) {
		if (e->window == rootscr->root) {
			handle_user_request(-1);
		} else if (curscr) {
			handle_wmname(e);
		}
	} else if (e->atom == a_usertime) {
		if (!e->time)
			dd("_NET_WM_USER_TIME from win %#x time %u state %u\n",
			   e->window, e->time, e->state);
	} else if (e->atom == a_has_vt) {
		struct list_head *cur;

		list_walk(cur, &screens) {
			redraw_panel(list2screen(cur), NULL, 1);
		}

		xcb_flush(dpy);
	}
}

#ifndef VERBOSE
#define print_configure_notify(e) ;
#else
static void print_configure_notify(xcb_configure_notify_event_t *e)
{
	ii("prop:\n"
	   " response_type=%u\n"
	   " sequence=%u\n"
	   " event=%#x\n"
	   " window=%#x\n"
	   " above_sibling=%#x\n"
	   " x=%d\n"
	   " y=%d\n"
	   " width=%u\n"
	   " height=%u\n"
	   " border_width=%u\n"
	   " override_redirect=%u\n",
	   e->response_type,
	   e->sequence,
	   e->event,
	   e->window,
	   e->above_sibling,
	   e->x,
	   e->y,
	   e->width,
	   e->height,
	   e->border_width,
	   e->override_redirect);
}
#endif

static void handle_configure_notify(xcb_configure_notify_event_t *e)
{
	print_configure_notify(e);

	if (e->event == rootscr->root && e->window == rootscr->root) {
		if (root_w != e->width || root_h != e->height) {
			set_root_brightness(0);
			root_w = e->width;
			root_h = e->height;
			shutdown = true;
			ii("default screen wh (%u, %u)\n", defscr->w,
				defscr->h);
			ii("root size changed wh (%u, %u)\n", e->width,
				e->height);
			store_current_tag(time(NULL));
		}
	}
}

static void tray_add(xcb_window_t win)
{
	struct client *cli;

	ii("\033[1;32madd tray win %#x\033[0m\n", win);

	if (!(cli = win2cli(win))) {
		add_window(win, WIN_FLG_TRAY);
	}
}

static void toggle_fullscreen(struct client *cli, uint32_t state_action)
{
	switch (state_action) {
	case 0: /* _NET_WM_STATE_REMOVE */
		dd("remove fullscreen win %#x \n", cli->win);
		cli->pos = WIN_POS_CENTER;
		break;
	case 1: /* _NET_WM_STATE_ADD */
		dd("add fullscreen win %#x \n", cli->win);
		cli->pos = WIN_POS_FILL;
		break;
	case 2: /* _NET_WM_STATE_TOGGLE */
		dd("toggle fullscreen win %#x \n", cli->win);
		if (cli->flags & CLI_FLG_FULLSCREEN) {
			cli->pos = WIN_POS_CENTER;
		} else {
			cli->pos = WIN_POS_FILL;
		}
		break;
	default:
		break;
	}
}

#define SYSTEM_TRAY_REQUEST_DOCK 0
#define SYSTEM_TRAY_BEGIN_MESSAGE 1
#define SYSTEM_TRAY_CANCEL_MESSAGE 2

static void handle_client_message(xcb_client_message_event_t *e)
{
	struct arg arg = {0};

	te("XCB_CLIENT_MESSAGE: win %#x, type %d\n", e->window, e->type);

	print_atom_name(e->type);
	tt("win %#x data[] = { %u, %u, %u, ... }, format %d type %d\n",
	   e->window, e->data.data32[0], e->data.data32[1], e->data.data32[2],
	   e->format, e->type);
	print_atom_name(e->data.data32[0]);
	print_atom_name(e->data.data32[1]);

	if (e->format != 32) {
		return;
	}

	if (e->type == a_net_wm_state) {
		if (e->data.data32[1] == a_maximize_win) {
			tt("maximize win %#x\n", e->window);
			if ((arg.cli = win2cli(e->window))) {
				arg.cli->pos = WIN_POS_FILL;
				place_window(&arg);
			}
		} else if (e->data.data32[1] == a_fullscreen
			|| e->data.data32[2] == a_fullscreen) {
			if ((arg.cli = win2cli(e->window)) != NULL) {
				toggle_fullscreen(arg.cli, e->data.data32[0]);
				place_window(&arg);
			}
		} else if (e->data.data32[1] == a_hidden) {
			tt("_NET_WM_STATE_HIDDEN from win %#x\n", e->window);
		}
	} else if (e->type == a_protocols) {
		if (e->data.data32[0] == a_ping) {
			tt("pong win %#x time %u\n", e->data.data32[2],
				e->data.data32[1]);
		}
	} else if (e->type == a_systray) {
		if (e->data.data32[1] == SYSTEM_TRAY_REQUEST_DOCK) {
			tray_add(e->data.data32[2]);
		}
	} else if (e->type == a_active_win) {
		if (e->window == toolbox.win) {
			ii("---> HANDLE TOOLBOX %#x\n", toolbox.win);
		}
		arg.cli = win2cli(e->window);

		if (!arg.cli || (arg.cli->flags & CLI_FLG_DOCK)) {
			return;
		}

		focus_tag(arg.cli->scr, arg.cli->tag);
		xcb_flush(dpy);
	}
}

#ifndef VERBOSE
#define print_configure_request(e) ;
#else
static void print_configure_mask(uint32_t mask)
{
	if (mask & XCB_CONFIG_WINDOW_X)
		printf("XCB_CONFIG_WINDOW_X | ");
	if (mask & XCB_CONFIG_WINDOW_Y)
		printf("XCB_CONFIG_WINDOW_Y | ");
	if (mask & XCB_CONFIG_WINDOW_WIDTH)
		printf("XCB_CONFIG_WINDOW_WIDTH | ");
	if (mask & XCB_CONFIG_WINDOW_HEIGHT)
		printf("XCB_CONFIG_WINDOW_HEIGHT | ");
	if (mask & XCB_CONFIG_WINDOW_BORDER_WIDTH)
		printf("XCB_CONFIG_WINDOW_BORDER_WIDTH | ");
	if (mask & XCB_CONFIG_WINDOW_SIBLING)
		printf("XCB_CONFIG_WINDOW_SIBLING | ");
	if (mask & XCB_CONFIG_WINDOW_STACK_MODE)
		printf("XCB_CONFIG_WINDOW_STACK_MODE | ");
}

static void print_configure_request(xcb_configure_request_event_t *e)
{
	ii("prop:\n"
	   " response_type=%u\n"
	   " stack_mode=%u\n"
	   " sequence=%u\n"
	   " parent=%#x\n"
	   " window=%#x\n"
	   " sibling=%#x\n"
	   " x=%d\n"
	   " y=%d\n"
	   " width=%u\n"
	   " height=%u\n"
	   " border_width=%u\n"
	   " value_mask=%u ",
	   e->response_type,
	   e->stack_mode,
	   e->sequence,
	   e->parent,
	   e->window,
	   e->sibling,
	   e->x,
	   e->y,
	   e->width,
	   e->height,
	   e->border_width,
	   e->value_mask);
	print_configure_mask(e->value_mask);
	printf("\n");
}
#endif

static void handle_configure_request(xcb_configure_request_event_t *e)
{
	struct config *cfg;
	struct list_head *cur;
	struct client *cli = NULL;
	uint32_t val[7] = { 0 };
	int i = 0;
	uint16_t w, h, mask = 0;
	int16_t x, y;

	list_walk(cur, &defscr->dock) {
		cli = list2cli(cur);
		if (cli->flags & CLI_FLG_TRAY && cli->win == e->window)
			break;
		cli = NULL;
	}

	/* check if window is placed within screen boundaries */
	if (!cli) { /* excluding tray windows */
		x = adjust_x(curscr, e->x, e->width);
		y = adjust_y(curscr, e->y, e->height);
		w = adjust_w(curscr, e->width);
		h = adjust_h(curscr, e->height);
	} else {
		x = cli->x;
		y = cli->y;
		w = cli->w;
		h = cli->h;
	}

	/* the order has to correspond to the order value_mask bits */
	if (e->value_mask & XCB_CONFIG_WINDOW_X || e->x != x) {
		val[i++] = x;
		mask |= XCB_CONFIG_WINDOW_X;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_Y || e->y != y) {
		val[i++] = y;
		mask |= XCB_CONFIG_WINDOW_Y;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_WIDTH || e->width != w) {
		val[i++] = w;
		mask |= XCB_CONFIG_WINDOW_WIDTH;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT || e->height != h) {
		val[i++] = h;
		mask |= XCB_CONFIG_WINDOW_HEIGHT;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_BORDER_WIDTH) {
		uint8_t color_idx = e->border_width >> 8;
		if (color_idx > 0) {
			set_window_bc(e->window, color_idx);
			val[i++] = BORDER_WIDTH;
		}

		if (e->border_width > 1) {
			val[i++] = BORDER_WIDTH;
		} else {
			val[i++] = e->border_width;
		}
		mask |= XCB_CONFIG_WINDOW_BORDER_WIDTH;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_SIBLING) {
		val[i++] = e->sibling;
		mask |= XCB_CONFIG_WINDOW_SIBLING;
	}
	if (e->value_mask & XCB_CONFIG_WINDOW_STACK_MODE) {
		usleep(WIN_DELAY_US);
		add_window(e->window, WIN_FLG_USER);
		return;
	}

	if (!(cfg = calloc(1, sizeof(*cfg)))) {
		ee("failed to track win %#x\n", e->window);
	} else {
		cfg->win = e->window;
		list_add(&configs, &cfg->head);
	}

	tt("config win %#x geo orig %ux%u+%d+%d ? new %ux%u+%d+%d\n",
	   e->window,
	   e->width, e->height, e->x, e->y,
	   w, h, x, y);
	xcb_configure_window(dpy, e->window, mask, val);
	xcb_flush(dpy);
}

static void handle_randr_notify(xcb_randr_screen_change_notify_event_t *e)
{
	ii("root %#x, win %#x, sizeID %u, w %u, h %u, mw %u, mh %u\n",
	   e->root, e->request_window, e->sizeID, e->width, e->height,
	   e->mwidth, e->mheight);
}

static bool randr_dirty_; /* outputs or CRTCs changed since last refresh */

static xcb_randr_mode_info_t *find_mode(
 xcb_randr_get_screen_resources_current_reply_t *r, xcb_randr_mode_t id)
{
	xcb_randr_mode_info_t *modes;
	int len;
	int i;

	modes = xcb_randr_get_screen_resources_current_modes(r);
	len = xcb_randr_get_screen_resources_current_modes_length(r);
	for (i = 0; i < len; i++) {
		if (modes[i].id == id) {
			return &modes[i];
		}
	}

	return NULL;
}

/* Grows the root window to hold w x h if it is smaller. */
static bool fit_root(uint16_t w, uint16_t h)
{
	xcb_get_geometry_cookie_t gc;
	xcb_get_geometry_reply_t *g;
	xcb_void_cookie_t c;
	xcb_generic_error_t *err;
	uint16_t rw;
	uint16_t rh;

	gc = xcb_get_geometry(dpy, rootscr->root);
	if (!(g = xcb_get_geometry_reply(dpy, gc, NULL))) {
		return false;
	}

	rw = g->width > w ? g->width : w;
	rh = g->height > h ? g->height : h;
	if (rw == g->width && rh == g->height) {
		free(g);
		return true;
	}
	free(g);

	c = xcb_randr_set_screen_size_checked(dpy, rootscr->root, rw, rh,
					      rw * 25.4f / 96, rh * 25.4f / 96);
	if ((err = xcb_request_check(dpy, c))) {
		ww("failed to grow root to %ux%u\n", rw, rh);
		free(err);
		return false;
	}

	ii("root grown to %ux%u\n", rw, rh);
	return true;
}

/* Puts a connected output whose CRTC runs a mode the output no longer
 * offers (glasses switched to another resolution, say) on its preferred
 * mode, as xrandr --auto does; true if it did. */
static bool fix_output_mode(xcb_randr_get_screen_resources_current_reply_t *r,
 xcb_randr_output_t handle)
{
	xcb_randr_get_output_info_cookie_t oc;
	xcb_randr_get_output_info_reply_t *info;
	xcb_randr_get_crtc_info_cookie_t cc;
	xcb_randr_get_crtc_info_reply_t *crtc = NULL;
	xcb_randr_set_crtc_config_cookie_t sc;
	xcb_randr_set_crtc_config_reply_t *set;
	xcb_randr_mode_t *modes;
	xcb_randr_mode_info_t *mode;
	bool changed = false;
	int i;

	oc = xcb_randr_get_output_info(dpy, handle, r->config_timestamp);
	if (!(info = xcb_randr_get_output_info_reply(dpy, oc, NULL))) {
		return false;
	}

	if (info->connection != XCB_RANDR_CONNECTION_CONNECTED ||
	    info->crtc == XCB_NONE || info->num_modes == 0) {
		goto out;
	}

	cc = xcb_randr_get_crtc_info(dpy, info->crtc, r->config_timestamp);
	crtc = xcb_randr_get_crtc_info_reply(dpy, cc, NULL);
	if (!crtc || crtc->mode == XCB_NONE) {
		goto out;
	}

	modes = xcb_randr_get_output_info_modes(info);
	for (i = 0; i < info->num_modes; i++) {
		if (modes[i] == crtc->mode) {
			goto out; /* still offered */
		}
	}

	/* the preferred modes come first */
	if (!(mode = find_mode(r, modes[0]))) {
		goto out;
	}

	if (!fit_root(crtc->x + mode->width, crtc->y + mode->height)) {
		goto out;
	}

	sc = xcb_randr_set_crtc_config(dpy, info->crtc, XCB_CURRENT_TIME,
		r->config_timestamp, crtc->x, crtc->y, modes[0], crtc->rotation,
		xcb_randr_get_crtc_info_outputs_length(crtc),
		xcb_randr_get_crtc_info_outputs(crtc));
	set = xcb_randr_set_crtc_config_reply(dpy, sc, NULL);
	if (set && set->status == XCB_RANDR_SET_CONFIG_SUCCESS) {
		ii("crtc %#x set to %ux%u, the mode it ran went away\n",
		   info->crtc, mode->width, mode->height);
		changed = true;
	} else {
		ww("crtc %#x: failed to set %ux%u\n", info->crtc, mode->width,
		   mode->height);
	}
	free(set);

out:
	free(crtc);
	free(info);
	return changed;
}

// Fits a screen, its panel and its windows to its CRTC's geometry.
//
static void fit_screen(struct screen *scr, xcb_randr_get_crtc_info_reply_t *crtc)
{
	struct list_head *cur;
	struct arg arg = {0};
	uint16_t bar = 0;

	if (scr->panel.win != XCB_WINDOW_NONE) {
		bar = panel_height + PANEL_SCREEN_GAP;
	}

#define match_crtc() (\
	scr->x == crtc->x\
	&& scr->y == crtc->y\
	&& scr->w == crtc->width\
	&& scr->h + bar == crtc->height\
	)

	if (crtc->width == 0 || crtc->height <= bar || match_crtc()) {
		return;
	}

#undef match_crtc

	scr->x = crtc->x;
	scr->y = crtc->y;
	scr->w = crtc->width;
	scr->h = crtc->height - bar;
	scr->top = scr->y;
	if (bar && panel_top) {
		scr->panel.y = scr->y;
		scr->top = scr->y + bar;
	} else if (bar) {
		scr->panel.y = scr->y + scr->h;
	}

	ii("screen %d '%s' now %ux%u%+d%+d\n", scr->id, scr->name, crtc->width,
		crtc->height, scr->x, scr->y);

	if (bar) {
		reinit_panel(scr);
	}

	list_walk(cur, &clients) {
		struct client *cli = glob2client(cur);

		if (cli->scr != scr) {
			continue;
		}

		if ((cli->flags & CLI_FLG_FULLSCREEN) && scr->tag) {
			arg.scr = scr;
			arg.cli = cli;
			place_window(&arg);
		} else {
			recalc_client_pos(cli);
		}
	}
}

// Fit each screen to its CRTC after output mode change.
//
static void refresh_outputs(void)
{
	xcb_randr_get_screen_resources_current_cookie_t c;
	xcb_randr_get_screen_resources_current_reply_t *r;
	xcb_randr_get_crtc_info_cookie_t cc;
	xcb_randr_get_crtc_info_reply_t *crtc;
	xcb_randr_output_t *outs;
	struct list_head *cur;
	bool changed = false;
	int len;
	int i;

	c = xcb_randr_get_screen_resources_current(dpy, rootscr->root);
	r = xcb_randr_get_screen_resources_current_reply(dpy, c, NULL);
	if (r == NULL) {
		return;
	}

	outs = xcb_randr_get_screen_resources_current_outputs(r);
	len = xcb_randr_get_screen_resources_current_outputs_length(r);
	for (i = 0; i < len; i++) {
		if (fix_output_mode(r, outs[i])) {
			changed = true;
		}
	}

	// Output mode has not been fixed check if there is any event generated
	// by mode change.
	if (!changed) {
		list_walk(cur, &screens) {
			struct screen *scr = list2screen(cur);

			if (scr->crtc == XCB_NONE) {
				continue;
			}

			cc = xcb_randr_get_crtc_info(dpy, scr->crtc,
				r->config_timestamp);
			crtc = xcb_randr_get_crtc_info_reply(dpy, cc, NULL);
			if (crtc) {
				fit_screen(scr, crtc);
				free(crtc);
			}
		}
	}

	free(r);
	xcb_flush(dpy);
}

static int handle_events(void)
{
	xcb_generic_event_t *e;
	uint8_t type;

	e = xcb_poll_for_event(dpy);

	if (xcb_connection_has_error(dpy))
		panic("failed to get event\n");

	if (!e)
		return 0;

	type = XCB_EVENT_RESPONSE_TYPE(e);
	dd("got event %d (%d)\n", e->response_type, type);

	switch (type) {
	case 0: break; /* NO EVENT */
	case XCB_VISIBILITY_NOTIFY:
		handle_visibility((xcb_visibility_notify_event_t *) e);
		break;
	case XCB_EXPOSE:
		handle_exposure((xcb_expose_event_t *) e);
		break;
	case XCB_BUTTON_PRESS:
		handle_button_press((xcb_button_press_event_t *) e);
		break;
	case XCB_BUTTON_RELEASE:
		handle_button_release((xcb_button_release_event_t *) e);
		break;
	case XCB_MOTION_NOTIFY:
		handle_motion_notify((xcb_motion_notify_event_t *) e);
		break;
	case XCB_CONFIGURE_REQUEST:
		te("XCB_CONFIGURE_REQUEST: win %#x\n",
		   ((xcb_configure_request_event_t *) e)->window);
		print_configure_request((xcb_configure_request_event_t *) e);
		handle_configure_request((xcb_configure_request_event_t *) e);
		break;
	case XCB_DESTROY_NOTIFY:
		te("XCB_DESTROY_NOTIFY: event %#x, win %#x\n",
		   ((xcb_destroy_notify_event_t *) e)->event,
		   ((xcb_destroy_notify_event_t *) e)->window);
		del_window(((xcb_destroy_notify_event_t *) e)->window);
		break;
	case XCB_ENTER_NOTIFY:
		handle_enter_notify((xcb_enter_notify_event_t *) e);
		break;
	case XCB_LEAVE_NOTIFY:
		handle_leave_notify((xcb_leave_notify_event_t *) e);
		break;
	case XCB_KEY_PRESS:
		te("XCB_KEY_PRESS: root %#x, win %#x, child %#x, key %d\n",
		   ((xcb_key_press_event_t *) e)->root,
		   ((xcb_key_press_event_t *) e)->event,
		   ((xcb_key_press_event_t *) e)->child,
		   ((xcb_key_press_event_t *) e)->detail);
		handle_key_press((xcb_key_press_event_t *) e);
		break;
	case XCB_KEY_RELEASE:
		handle_key_release((xcb_key_release_event_t *) e);
		break;
	case XCB_CREATE_NOTIFY:
		te("XCB_CREATE_NOTIFY: parent %#x, window %#x, "
		   "geo %ux%u+%d+%d, border %u, override-redirect %u\n",
		   ((xcb_create_notify_event_t *) e)->parent,
		   ((xcb_create_notify_event_t *) e)->window,
		   ((xcb_create_notify_event_t *) e)->width,
		   ((xcb_create_notify_event_t *) e)->height,
		   ((xcb_create_notify_event_t *) e)->x,
		   ((xcb_create_notify_event_t *) e)->y,
		   ((xcb_create_notify_event_t *) e)->border_width,
		   ((xcb_create_notify_event_t *) e)->override_redirect);
		break;
	case XCB_MAP_NOTIFY:
		te("XCB_MAP_NOTIFY: event %#x, win %#x, redirect %u\n",
		   ((xcb_map_notify_event_t *) e)->event,
		   ((xcb_map_notify_event_t *) e)->window,
		   ((xcb_map_notify_event_t *) e)->override_redirect);
		break;
	case XCB_MAP_REQUEST:
		te("XCB_MAP_REQUEST: parent %#x, win %#x\n",
		   ((xcb_map_request_event_t *) e)->parent,
		   ((xcb_map_request_event_t *) e)->window);
		usleep(WIN_DELAY_US);
		add_window(((xcb_map_notify_event_t *) e)->window, 0);
		break;
	case XCB_PROPERTY_NOTIFY:
		te("XCB_PROPERTY_NOTIFY: win %#x, atom %d\n",
		   ((xcb_property_notify_event_t *) e)->window,
		   ((xcb_property_notify_event_t *) e)->atom);
		handle_property_notify((xcb_property_notify_event_t *) e);
		break;
	case XCB_UNMAP_NOTIFY:
		te("XCB_UNMAP_NOTIFY: event %#x, window %#x\n",
		   ((xcb_unmap_notify_event_t *) e)->event,
		   ((xcb_unmap_notify_event_t *) e)->window);
		handle_unmap_notify((xcb_unmap_notify_event_t *) e);
		break;
	case XCB_CLIENT_MESSAGE:
		handle_client_message((xcb_client_message_event_t *) e);
		break;
	case XCB_CONFIGURE_NOTIFY:
		te("XCB_CONFIGURE_NOTIFY: event %#x, window %#x, above %#x\n",
		   ((xcb_configure_notify_event_t *) e)->event,
		   ((xcb_configure_notify_event_t *) e)->window,
		   ((xcb_configure_notify_event_t *) e)->above_sibling);
		handle_configure_notify((xcb_configure_notify_event_t *) e);
		break;
	case XCB_FOCUS_OUT:
		handle_focus_out_notify((xcb_focus_out_event_t *) e);
		break;
	case XCB_FOCUS_IN:
		handle_focus_in_notify((xcb_focus_in_event_t *) e);
		break;
	default:
		te("unhandled event type %d\n", type);
		break;
	}

        if (type - randrbase == XCB_RANDR_SCREEN_CHANGE_NOTIFY) {
		ii("XCB_RANDR_SCREEN_CHANGE_NOTIFY\n");
		handle_randr_notify((xcb_randr_screen_change_notify_event_t *) e);
	}

#define randr_notify() (\
	type - randrbase == XCB_RANDR_SCREEN_CHANGE_NOTIFY\
	|| type - randrbase == XCB_RANDR_NOTIFY\
	)

	if (randrbase != 0 && randr_notify()) {
		randr_dirty_ = true;
	}
#undef randr_notify

	free(e);
	return 1;
}

static void init_keys_def(void)
{
	strlen_t tmp;
	uint8_t i;
	char path[homelen + sizeof("/keys/") + UCHAR_MAX];
	FILE *f;
	xcb_key_symbols_t *syms;

	list_init(&keymap);

	xcb_ungrab_key(dpy, XCB_GRAB_ANY, rootscr->root, XCB_MOD_MASK_ANY);

	syms = xcb_key_symbols_alloc(dpy);
	if (!syms) {
		ee("xcb_key_symbols_alloc() failed\n");
		return;
	}

	for (i = 0; i < ARRAY_SIZE(kmap_def); i++) {
		struct keymap *kmap = &kmap_def[i];

		grab_key(syms, kmap);
		if (!kmap->key) {
			ww("nack map %s to %s\n", kmap->actname, kmap->keyname);
			continue;
		}

		ii("map '%s' to '%s' kmap %p\n", kmap->actname, kmap->keyname,
			kmap);
		list_add(&keymap, &kmap->head);

		tmp = strlen(kmap->actname);
		if (tmp > actname_max)
			actname_max = tmp;

		sprintf(path, "%s/keys/%s", homedir, kmap->keyname);

		if ((f = fopen(path, "w"))) {
			tt("write '%s'\n", kmap->actname);
			fprintf(f, "%s", kmap->actname);
			fclose(f);
		}
	}

	actname_max++;
}

static void init_randr(void)
{
	const xcb_query_extension_reply_t *ext;

	ext = xcb_get_extension_data(dpy, &xcb_randr_id);
	if (!ext || !ext->present) {
		ii("RandR extension is not present\n");
		return;
	}

	randrbase = ext->first_event;
	xcb_randr_select_input(dpy, rootscr->root,
			       XCB_RANDR_NOTIFY_MASK_SCREEN_CHANGE |
			       XCB_RANDR_NOTIFY_MASK_OUTPUT_CHANGE |
			       XCB_RANDR_NOTIFY_MASK_CRTC_CHANGE |
			       XCB_RANDR_NOTIFY_MASK_OUTPUT_PROPERTY);
}

#define support_atom(a)\
	xcb_change_property(dpy, XCB_PROP_MODE_APPEND, rootscr->root,\
			    a_supported, XCB_ATOM_ATOM, 32, 1, a)

static void init_rootwin(void)
{
	xcb_atom_t a_supported;
	xcb_window_t win = rootscr->root;
	xcb_void_cookie_t c;
	uint32_t val = XCB_EVENT_MASK_BUTTON_PRESS;

	xcb_eval(c, xcb_grab_button(dpy, 0, win, val, XCB_GRAB_MODE_ASYNC,
		 XCB_GRAB_MODE_ASYNC, win, XCB_NONE, MOUSE_BTN_LEFT, MOD));
	xcb_eval(c, xcb_grab_button(dpy, 0, win, val, XCB_GRAB_MODE_ASYNC,
		 XCB_GRAB_MODE_ASYNC, win, XCB_NONE, MOUSE_BTN_MID, MOD));
	xcb_eval(c, xcb_grab_button(dpy, 0, win, val, XCB_GRAB_MODE_ASYNC,
		 XCB_GRAB_MODE_ASYNC, win, XCB_NONE, MOUSE_BTN_RIGHT, MOD));

	/* subscribe events */
	val = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT;
	val |= XCB_EVENT_MASK_STRUCTURE_NOTIFY;
	val |= XCB_EVENT_MASK_PROPERTY_CHANGE;
	xcb_change_window_attributes(dpy, win, XCB_CW_EVENT_MASK, &val);

	a_embed_info = atom_by_name("_XEMBED_INFO");
	a_state = atom_by_name("WM_STATE");
	a_client_list = atom_by_name("_NET_CLIENT_LIST");
	a_systray = atom_by_name("_NET_SYSTEM_TRAY_OPCODE");
	a_active_win = atom_by_name("_NET_ACTIVE_WINDOW");
	a_has_vt = atom_by_name("XFree86_has_VT");
	a_supported = atom_by_name("_NET_SUPPORTED");
	a_net_wm_name = atom_by_name("_NET_WM_NAME");
	a_net_wm_pid = atom_by_name("_NET_WM_PID");
	a_leader = atom_by_name("WM_CLIENT_LEADER");
	a_protocols = atom_by_name("WM_PROTOCOLS");
	a_delete_win = atom_by_name("WM_DELETE_WINDOW");
	a_maximize_win = atom_by_name("_NET_WM_STATE_MAXIMIZED_VERT");
	a_net_wm_state = atom_by_name("_NET_WM_STATE");
	a_fullscreen = atom_by_name("_NET_WM_STATE_FULLSCREEN");
	a_hidden = atom_by_name("_NET_WM_STATE_HIDDEN");
	a_usertime = atom_by_name("_NET_WM_USER_TIME");
	a_ping = atom_by_name("_NET_WM_PING");
	a_fwm_window_bc = make_atom("FWM_WINDOW_BC");
	a_fwm_window_flags = make_atom("FWM_WINDOW_FLAGS");
	a_fwm_dock_width = make_atom("FWM_DOCK_WIDTH");

	xcb_delete_property(dpy, win, a_supported);
	support_atom(&a_active_win);

	xcb_flush(dpy);
}

static void init_homedir(void)
{
	int mode = S_IRWXU;

	if (!(homedir = getenv("FWM_HOME")))
		homedir = ".";

	homelen = strlen(homedir);

	if (chdir(homedir) < 0)
		ee("chdir(%s) failed\n", homedir);

	if (mkdir(".session", mode) < 0 && errno != EEXIST)
		ee("mkdir(%s.session) failed\n", homedir);

	if (mkdir("screens", mode) < 0 && errno != EEXIST)
		ee("mkdir(%sscreens) failed\n", homedir);

	if (mkdir("panel", mode) < 0 && errno != EEXIST)
		ee("mkdir(%spanel) failed\n", homedir);

	if (mkdir("keys", mode) < 0 && errno != EEXIST)
		ee("mkdir(%skeys) failed\n", homedir);

	if (mkdir("colors", mode) < 0 && errno != EEXIST)
		ee("mkdir(%scolors) failed\n", homedir);

	if (mkdir(FWM_SHARED_DIR, mode) < 0 && errno != EEXIST) {
		ee("mkdir(" FWM_SHARED_DIR ") failed\n");
	} else {
		setenv("FWM_ENV", FWM_SHARED_DIR, 1);
		setenv("FWM_CTL", FWM_SHARED_DIR "/.control", 1);
	}
}

enum fdtypes {
	FD_SRV,
	FD_CTL,
	FD_MAX,
};

static int open_control(int fd)
{
	char path[MAX_PATH];

	snprintf(path, sizeof(path), FWM_SHARED_DIR "/.control");
	dd("open control %s\n", path);
	return open_fifo(path, fd);
}

static inline void handle_server_event(struct pollfd *pfd)
{
	if (pfd->revents & POLLIN)
		while (handle_events()) {} /* read all events */

	/* once per batch: RandR sends several events for one change */
	if (randr_dirty_) {
		randr_dirty_ = false;
		refresh_outputs();
	}

	pfd->revents = 0;
}

static inline void handle_control_event(struct pollfd *pfd)
{
	if (pfd->revents & POLLIN) {
		handle_user_request(pfd->fd);
		pfd->fd = open_control(pfd->fd); /* and reset pipe */
	}

	pfd->revents = 0;
}

static uint8_t getdisplay(void)
{
	char *str = getenv("DISPLAY");

	if (!str) {
		ee("DISPLAY variable is not set\n");
		return 0;
	}

	return atoi(str + 1); /* skip ':' */
}

int main()
{
	struct sigaction sa = {0};
	struct pollfd pfds[FD_MAX];
	const char *logfile;

	if (getpgrp() != getpid()) {
		if (setsid() < 0) {
			ee("setsid failed\n");
			return 1;
		}
	}

	close(STDIN_FILENO);
	logfile = getenv("FWM_LOG");

	if (logfile) {
		close(STDOUT_FILENO);
		close(STDERR_FILENO);

		if (!freopen(logfile, "a+", stdout)) {
			ee("failed to reopen %s as stdout\n", logfile);
		} else {
			if (!freopen(logfile, "a+", stderr)) {
				ee("failed to reopen %s as stderr\n", logfile);
			}
		}

		time_t t = time(NULL);
		ii("logfile %s, session %s", logfile, asctime(localtime(&t)));
	}

	sa.sa_handler = crash_handler;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESETHAND;

	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);
	sigaction(SIGFPE, &sa, NULL);

	init_homedir();

	if (signal(SIGCHLD, spawn_cleanup) == SIG_ERR)
		panic("SIGCHLD handler failed\n");

	if (signal(SIGTERM, shutdown_wm) == SIG_ERR)
		panic("SIGTERM handler failed\n");

	disp = getdisplay();
	init_colors();
	dpy = xcb_connect(NULL, NULL);
	if (!dpy) {
		ee("xcb_connect() failed\n");
		return 1;
	}

	fresh_start = true;
	rootscr = xcb_setup_roots_iterator(xcb_get_setup(dpy)).data;
	if (!rootscr)
		panic("no screens found\n");

	ii("root %#x, size %dx%d\n", rootscr->root, rootscr->width_in_pixels,
	   rootscr->height_in_pixels);
	root_w = rootscr->width_in_pixels;
	root_h = rootscr->height_in_pixels;

	list_init(&screens);
	list_init(&clients);

	init_keys_def();
	init_keys();
	init_rootwin();
	init_randr();
	init_outputs();
	xcb_flush(dpy);

	autostart();

	pfds[FD_SRV].fd = xcb_get_file_descriptor(dpy);
	pfds[FD_SRV].events = POLLIN;
	pfds[FD_SRV].revents = 0;

	pfds[FD_CTL].fd = open_control(-1);
	pfds[FD_CTL].events = POLLIN;
	pfds[FD_CTL].revents = 0;

	root_fade_in(1000, NULL);
	fresh_start = false;

	ii("defscr %d curscr %d display %u\n", defscr->id, curscr->id, disp);
	ii("enter events loop\n");

	while (!shutdown) {
		errno = 0;
		int rc = poll(pfds, ARRAY_SIZE(pfds), -1);
		if (rc == 0) { /* timeout */
			/* TODO: some user-defined periodic task */
		} else if (rc < 0) {
			if (errno == EINTR)
				continue;
			/* something weird happened, but relax and try again */
			sleep(1);
			continue;
		}

		handle_server_event(&pfds[FD_SRV]);
		handle_control_event(&pfds[FD_CTL]);

		if (logfile) {
			fflush(stdout);
			fflush(stderr);
		}

		/* FIXME: since ICCCM is not supported by intention this HACK
		 * allows to discover clients that were created by group leaders;
		 * for some reason xcb does not catch such events explicitly */

		if (rescan_) {
			scan_clients(true);
			rescan_ = 0;
		}
	}

	store_current_tag(time(NULL));
	store_clients();

	xcb_set_input_focus(dpy, XCB_NONE, XCB_INPUT_FOCUS_POINTER_ROOT,
			    XCB_CURRENT_TIME);
	xcb_flush(dpy);

	clean();
	ii("exit\n");
	return 0;
}
