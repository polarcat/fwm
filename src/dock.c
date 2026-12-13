/* dock.c: run command by clicking icon
 *
 * Copyright (c) 2017, Aliaksei Katovich <aliaksei.katovich at gmail.com>
 *
 * Released under the GNU General Public License, version 2
 */

#include "fwm.h"
#include "misc.h"
#include "text.h"

#include <stdio.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <poll.h>
#include <limits.h>

#include <errno.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>

#include <xcb/xcb.h>
#include <xcb/xcb_util.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#define DEFAULT_FONT_SIZE 10.5
#define DEFAULT_DPI 96
#define TEXT_MAXLEN 16

#define FWM_DOCKS_DIR FWM_SHARED_DIR "/docks"

struct text_info {
	fontid_t font_id;
	struct text *txt;
	char *str;
	uint8_t len;
	uint16_t x;
	enum text_valign valign;
};

struct ctx {
	uint8_t screen;
	const char *gravity;
	const char *control;
	int pipe[2]; // pipefd[0] = read end, pipefd[1] = write end.
	xcb_connection_t *dpy;
	xcb_screen_t *scr;
	pid_t pid;
	const char *name;
	const char *cmd;
	xcb_drawable_t win;
	xcb_gcontext_t gc;
	uint16_t w; /* current window size */
	uint16_t h;
	uint32_t want_w; /* width published in FWM_DOCK_WIDTH */
	xcb_atom_t a_width;
	uint16_t space; /* gap between icon and text */
	uint32_t fg;
	uint32_t bg;
	bool done;
	float font_size;
	uint16_t hdpi;
	uint16_t vdpi;
	const char *text_font;
	const char *icon_font;
	const char *script;
};

static struct ctx ctx_;
/* text shares baseline with other panel text, icons are centred by ink */
static struct text_info text_ = {
	.font_id = INVALID_FONT_ID,
	.valign = TEXT_VALIGN_CAP,
};
static struct text_info icon_ = {
	.font_id = INVALID_FONT_ID,
	.valign = TEXT_VALIGN_INK,
};

static uint8_t update_text(struct text_info *text)
{
	if (text->len == 0) {
		return 0;
	}

	set_text_color(text->txt, ctx_.fg, ctx_.bg);
	set_text_str(text->txt, text->str, text->len);
	set_text_pos(text->txt, text->x,
	 get_text_valign(text->txt, ctx_.h, text->valign));
	return 1;
}

static inline void clear(void)
{
	xcb_rectangle_t rect = { 0, 0, ctx_.w, ctx_.h, };
	xcb_change_gc(ctx_.dpy, ctx_.gc, XCB_GC_FOREGROUND, &ctx_.bg);
	xcb_poly_fill_rectangle(ctx_.dpy, ctx_.win, ctx_.gc, 1, &rect);
}

static void show(void)
{
	struct xcb xcb = { ctx_.dpy, ctx_.win, ctx_.gc };

	clear();

	if (icon_.len > 0 && update_text(&icon_)) {
		draw_text_xcb(&xcb, icon_.txt);
	}

	if (text_.len > 0 && update_text(&text_)) {
		draw_text_xcb(&xcb, text_.txt);
	}
}

static uint16_t measure(struct text_info *text)
{
	uint16_t w = 0;
	uint16_t h = 0;

	if (text->len > 0 && text->txt) {
		set_text_str(text->txt, text->str, text->len);
		get_text_size(text->txt, &w, &h);
	}

	return w;
}

/* place icon and text for their current strings, returns window width
 * they need, 0 if there is nothing to show */
static uint16_t layout(void)
{
	uint16_t icon_w = measure(&icon_);
	uint16_t text_w = measure(&text_);

	icon_.x = 0;
	text_.x = (icon_w && text_w) ? icon_w + ctx_.space : 0;

	if (text_w)
		return text_.x + text_w;

	return icon_w;
}

/* fwm watches this property and gives dock window requested width */
static void publish_width(uint16_t w)
{
	uint32_t val = w;

	if (val == ctx_.want_w || ctx_.a_width == XCB_ATOM_NONE)
		return;

	ctx_.want_w = val;
	xcb_change_property(ctx_.dpy, XCB_PROP_MODE_REPLACE, ctx_.win,
	 ctx_.a_width, XCB_ATOM_CARDINAL, 32, 1, &val);
	dd("win %#x wants width %u\n", ctx_.win, w);
}

static void *run_script(void *arg)
{
	(void)arg;
	lua_State *lua;

	dd("Run Lua script '%s'\n", ctx_.script);

	if ((lua = luaL_newstate()) == NULL) {
		ee("Failed to create Lua state\n");
		return NULL;
	}
	luaL_openlibs(lua);

	if (luaL_dofile(lua, ctx_.script) != LUA_OK) {
		ee("Lua script error: %s\n", lua_tostring(lua, -1));
		goto out;
	}

	lua_getglobal(lua, "start");
	if (!lua_isfunction(lua, -1)) {
		ee("Lua start() function not found\n");
		goto out;
	}

	lua_pushinteger(lua, ctx_.pipe[1]);
	if (lua_pcall(lua, 1, 0, 0) != LUA_OK) {
		ee("Lua start() call failed: %s\n", lua_tostring(lua, -1));
		goto out;
	}

out:
	lua_close(lua);
	return NULL;
}

static void spawn(const char *cmd)
{
	lua_State *lua;

	dd("Run Lua script '%s'\n", ctx_.script);

	if ((lua = luaL_newstate()) == NULL) {
		ee("Failed to create Lua state\n");
		return;
	}
	luaL_openlibs(lua);

	if (luaL_dofile(lua, ctx_.script) != LUA_OK) {
		ee("Lua script error: %s\n", lua_tostring(lua, -1));
		goto out;
	}

	lua_getglobal(lua, "spawn");
	if (!lua_isfunction(lua, -1)) {
		goto out;
	}

	lua_pushstring(lua, cmd);
	if (lua_pcall(lua, 1, 0, 0) != LUA_OK) {
		ee("Lua spawn() call failed: %s\n", lua_tostring(lua, -1));
		goto out;
	}

out:
	lua_close(lua);
	return;
}

static char *lua_field_string(lua_State *lua, char const *key)
{
	char *ret;

	lua_getfield(lua, -1, key);
	ret = lua_isstring(lua, -1) != 0
		? strdup(lua_tostring(lua, -1))
		: strdup("");
	lua_pop(lua, 1);

	return ret;
}

static int lua_field_int(lua_State *lua, char const *key)
{
	int ret = 0;

	lua_getfield(lua, -1, key);
	ret = luaL_checkinteger(lua, -1);
	lua_pop(lua, 1);

	return ret;
}

static inline double lua_field_number(lua_State *lua, char const *key)
{
	double ret;

	lua_getfield(lua, -1, key);
	ret = lua_tonumber(lua, -1);
	lua_pop(lua, 1);

	return ret;
}

static inline bool lua_field_bool(lua_State *lua, char const *key)
{
	bool ret;

	lua_getfield(lua, -1, key);
	ret = lua_toboolean(lua, -1) != 0;
	lua_pop(lua, 1);

	return ret;
}

static bool install_dock(uint8_t screen, const char *name, const char *gravity)
{
	int file_mode = S_IRUSR | S_IWUSR;
	const char *home = getenv("FWM_HOME");
	char path[PATH_MAX];
	int fd;

	if (home == NULL) {
		ee("FWM_HOME is not set, dock won't start\n");
		return false;
	}

	snprintf(path, sizeof(path), "%s/screens/%u", home, screen);
	if (mkdir(path, S_IRWXU) < 0 && errno != EEXIST) {
		ee("Failed to create '%s'\n", path);
		return false;
	}

	snprintf(path, sizeof(path), "%s/screens/%u/dock", home, screen);
	if (mkdir(path, S_IRWXU) < 0 && errno != EEXIST) {
		ee("Failed to create '%s'\n", path);
		return false;
	}

	if (gravity == NULL) {
		gravity = "left-gravity";
	}

	snprintf(path, sizeof(path), "%s/screens/%u/dock/%s", home, screen,
		gravity);
	if (mkdir(path, S_IRWXU) < 0 && errno != EEXIST) {
		ee("Failed to create '%s'\n", path);
		return false;
	}

	snprintf(path, sizeof(path), "%s/screens/%u/dock/%s/%s", home, screen,
		gravity, name);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_EXCL, file_mode)) < 0) {
		if (errno != EEXIST) {
			ee("Failed to install '%s'\n", path);
			return false;
		}
	}
	if (fd >= 0) {
		close(fd);
	}

	ii("Installed at '%s'\n", path);
	return true;
}

static bool read_params(void)
{
	uint8_t screen;
	char *gravity;
	lua_State *lua;
	bool ret = false;

	dd("Run Lua script '%s'\n", ctx_.script);

	if ((lua = luaL_newstate()) == NULL) {
		ee("Failed to create Lua state\n");
		return false;
	}
	luaL_openlibs(lua);

	if (luaL_dofile(lua, ctx_.script) != LUA_OK) {
		ee("Lua script error: %s\n", lua_tostring(lua, -1));
		goto out;
	}

	lua_getglobal(lua, "get_params");
	if (!lua_isfunction(lua, -1)) {
                ee("Lua function get_params() not found\n");
		goto out;
	}

	if (lua_pcall(lua, 0, 1, 0) != LUA_OK) {
		ee("Lua get_params() call failed: %s\n", lua_tostring(lua, -1));
		goto out;
	}

	if (!lua_istable(lua, -1)) {
		ee("Lua get_params() did not return a table\n");
		goto out;
	}

	icon_.str = lua_field_string(lua, "icon");
	icon_.len = strlen(icon_.str);

	text_.str = lua_field_string(lua, "text");
	text_.len = strlen(text_.str);

	ctx_.name = lua_field_string(lua, "name");
	ctx_.cmd = lua_field_string(lua, "cmd");
	ctx_.bg = lua_field_int(lua, "bg");
	ctx_.fg = lua_field_int(lua, "fg");

	ctx_.control = lua_field_string(lua, "control");

	screen = atoi(lua_field_string(lua, "screen"));
	gravity = lua_field_string(lua, "gravity");

	if (gravity[0] == '\0') {
		free(gravity);
		gravity = strdup("left-gravity");
	}

	ret = install_dock(screen, ctx_.name, gravity);
	free(gravity);

out:
	lua_close(lua);
	return ret;
}

static xcb_atom_t getatom(const char *str, uint8_t len)
{
	xcb_intern_atom_cookie_t c;
	xcb_intern_atom_reply_t *r;
	xcb_atom_t a;

	c = xcb_intern_atom(ctx_.dpy, 0, len, str);
	r = xcb_intern_atom_reply(ctx_.dpy, c, NULL);

	if (!r) {
		ee("xcb_intern_atom(%s) failed\n", str);
		return (XCB_ATOM_NONE);
	}

	a = r->atom;
	free(r);
	return a;
}

// WM_CLASS is two null-terminated strings: instance and class.
//
static void set_window_class(void)
{
	size_t name_len = strlen(ctx_.name);
	size_t class_len = strlen(ctx_.name) + sizeof("dock") + 1;
	char *class = calloc(1, class_len);

	if (class == NULL) {
		class = (char *)ctx_.name;
	} else {
		memcpy(class, ctx_.name, name_len);
		*(class + name_len) = '\0';
		memcpy(class + name_len + 1, "dock", sizeof("dock"));
	}

	xcb_change_property(ctx_.dpy, XCB_PROP_MODE_REPLACE, ctx_.win,
	 XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, class_len, class);

	if (class != ctx_.name) {
		free(class);
	}
}

static int create_window(void)
{
	uint32_t mask;
	uint32_t val[2];
	uint8_t name_len;
	xcb_atom_t atom;

	ctx_.win = xcb_generate_id(ctx_.dpy);
	ctx_.gc = xcb_generate_id(ctx_.dpy);

	mask = XCB_GC_FOREGROUND;
	val[0] = ctx_.fg;
	mask |= XCB_GC_GRAPHICS_EXPOSURES;
	val[1] = 0;
	xcb_create_gc(ctx_.dpy, ctx_.gc, ctx_.scr->root, mask, val);

	mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
	val[0] = ctx_.bg;
	val[1] = XCB_EVENT_MASK_EXPOSURE;
	val[1] |= XCB_EVENT_MASK_VISIBILITY_CHANGE;
	val[1] |= XCB_EVENT_MASK_KEY_PRESS;
	val[1] |= XCB_EVENT_MASK_BUTTON_PRESS;
	val[1] |= XCB_EVENT_MASK_STRUCTURE_NOTIFY; /* size set by fwm */

	xcb_create_window(ctx_.dpy, XCB_COPY_FROM_PARENT, ctx_.win,
	 ctx_.scr->root, 0, 0, ctx_.w, ctx_.h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
	 ctx_.scr->root_visual, mask, val);

	name_len = strlen(ctx_.name);

	xcb_change_property(ctx_.dpy, XCB_PROP_MODE_REPLACE, ctx_.win,
	 XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, name_len, ctx_.name);

	set_window_class();

	atom = getatom("_NET_WM_PID", sizeof("_NET_WM_PID") - 1);
	if (atom != XCB_ATOM_NONE) {
		ctx_.pid = getpid();
		xcb_change_property(ctx_.dpy, XCB_PROP_MODE_REPLACE, ctx_.win,
		 atom, XCB_ATOM_CARDINAL, 32, 1, &ctx_.pid);
		dd("pid %u win 0x%x\n", ctx_.pid, ctx_.win);
	}

	ctx_.a_width = getatom("FWM_DOCK_WIDTH", sizeof("FWM_DOCK_WIDTH") - 1);
	publish_width(ctx_.w);

	xcb_map_window(ctx_.dpy, ctx_.win);
	xcb_flush(ctx_.dpy);

	dd("win %#x wh (%u %u)\n", ctx_.win, ctx_.w, ctx_.h);
	return 0;
}

static int handle_events(void)
{
	uint8_t type;
	xcb_generic_event_t *e = xcb_poll_for_event(ctx_.dpy);

	if (e == NULL) {
		return 0;
	}

	type = XCB_EVENT_RESPONSE_TYPE(e);
	switch (type) {
	case XCB_VISIBILITY_NOTIFY:
		switch (((xcb_visibility_notify_event_t *) e)->state) {
		case XCB_VISIBILITY_PARTIALLY_OBSCURED: /* fall through */
		case XCB_VISIBILITY_UNOBSCURED:
			dd("XCB_VISIBILITY_UNOBSCURED\n");
			show();
			break;
		}
		break;
	case XCB_EXPOSE:
		dd("XCB_EXPOSE\n");
		show();
		break;
	case XCB_KEY_PRESS:
		if (((xcb_key_press_event_t *)e)->detail == 9) {
			ctx_.done = true;
		}
		break;
	case XCB_BUTTON_PRESS:
		if (ctx_.cmd != NULL && ctx_.cmd[0] != '\0') {
			spawn(ctx_.cmd);
		}
		break;
	case XCB_CONFIGURE_NOTIFY: { /* fwm resized or moved us */
		xcb_configure_notify_event_t *ce = (void *) e;

		if (ce->window == ctx_.win &&
		 (ce->width != ctx_.w || ce->height != ctx_.h)) {
			dd("win %#x wh (%u %u) --> (%u %u)\n", ce->window,
			 ctx_.w, ctx_.h, ce->width, ce->height);
			ctx_.w = ce->width;
			ctx_.h = ce->height;
			show(); /* no expose when shrinking */
		}
		break;
	}
	default:
		dd("got message type %d\n", type);
	}

	xcb_flush(ctx_.dpy);
	free(e);
	return 1;
}

static inline void handle_server_event(struct pollfd *pfd)
{
	if (pfd->revents & POLLIN) {
		while (handle_events()) {} /* read all events */
	}

	pfd->revents = 0;
}

static void handle_user_request(int fd)
{
	char str[PATH_MAX] = {0};
	char *ptr;
	char *msg[3] = {0};
	int i = 0;
	uint16_t w;

	errno = 0;
	if (read(fd, str, sizeof(str) - 1) < 1) {
		ee("Failed to read %zu bytes from %d\n", sizeof(str) - 1, fd);
		return;
	}

	if (strncmp(str, "exit", sizeof("exit") - 1) == 0) {
		ctx_.done = true;
		return;
	}

	msg[i] = str;
	ptr = str;

	while (*ptr != '\0') {
		if (*ptr == '\n') {
			*ptr = '\0';
			break;
		} else if (*ptr == '\t') {
			*ptr = '\0';
			msg[++i] = ptr + 1;
		}

		ptr++;
	}

	if (msg[0] && icon_.txt) {
		free(icon_.str);
		icon_.str = strdup(msg[0]);
		icon_.len = strlen(icon_.str);
		dd("ico '%s' len %u\n", icon_.str, icon_.len);
	}

	if (msg[1]) {
		ctx_.fg = strtol(msg[1], NULL, 16);
		dd("rgb '%s' len %zu\n", msg[1], strlen(msg[1]));
	}

	if (msg[2]) {
		if (text_.str != NULL) {
			free(text_.str);
		}
		text_.str = strdup(msg[2]);
		text_.len = strlen(text_.str);
		dd("txt '%s' len %u\n", text_.str, text_.len);
	}

	w = layout();

	if (ctx_.win == XCB_WINDOW_NONE) { /* had nothing to show so far */
		if (w > 0) {
			ctx_.w = w;
			create_window(); /* drawn on expose */
		}
		return;
	}

	/* fwm resizes window if width changes, draw now anyway: text may be
	 * clipped until then but this way nothing stale stays visible */
	publish_width(w > 0 ? w : 1); /* zero width is not allowed in X */
	show();
	xcb_flush(ctx_.dpy);
}

static inline void handle_control_event2(struct pollfd *pfd)
{
	if (pfd->revents & POLLIN) {
		handle_user_request(pfd->fd);
		pfd->fd = open_fifo(ctx_.control, pfd->fd);
	}

	pfd->revents = 0;
}

static inline void handle_control_event(struct pollfd *pfd)
{
	if (pfd->revents & POLLIN) {
		handle_user_request(pfd->fd);
	}

	pfd->revents = 0;
}

static uint16_t get_space_width(fontid_t font_id)
{
	uint16_t w;
	uint16_t h;
	struct text *text = create_text();

	if (text == NULL) {
		return ctx_.font_size;
	}

	set_text_font(text, font_id, ctx_.font_size);
	set_text_str(text, "=", sizeof("="));
	get_text_size(text, &w, &h);
	destroy_text(&text);
	return w;
}

static uint8_t init_text(struct text_info *text)
{
	uint16_t w;
	uint16_t h;

	if ((text->txt = create_text()) == NULL) {
		return 0;
	}

	set_text_font(text->txt, text->font_id, ctx_.font_size);
	set_text_color(text->txt, ctx_.fg, ctx_.bg);

	if (text->len > 0) { /* initial height only, fwm sets real one */
		set_text_str(text->txt, text->str, text->len);
		get_text_size(text->txt, &w, &h);
		if (ctx_.h < h)
			ctx_.h = h;
	}

	return 1;
}

static int opt(const char *arg, const char *args, const char *argl)
{
	return (strcmp(arg, args) == 0 || strcmp(arg, argl) == 0);
}

static void help(const char *prog)
{
	printf("Usage: %s <options>\n"
	 "\nOptions:\n"
	 "  -s, --script <path>       path to Lua script (optional)\n"
	 "  -n, --name <str>          window name\n"
	 "  -i, --icon <glyph>        icon to display\n"
	 "  -t, --text <str>          text next to icon (%u chars)\n"
	 "  -c, --cmd <str>           command to run on mouse click\n"
	 "\n"
	 "  -bg, --bgcolor <hex>      rgb color, default 0x%x\n"
	 "  -fg, --fgcolor <hex>      rgb color, default 0x%x\n"
	 "\nEnvironment:\n"
	 "  FWM_ICONS=%s\n"
	 "  FWM_FONT=%s\n"
	 "  FWM_FONT_SIZE=%f\n"
	 "  FWM_HDPI=%u\n"
	 "  FWM_VDPI=%u\n\n"
	 "  FWM_DEBUG=%s\n",
	 prog, TEXT_MAXLEN, ctx_.bg, ctx_.fg, ctx_.icon_font,
	 ctx_.text_font, ctx_.font_size, ctx_.hdpi, ctx_.vdpi,
	 getenv("FWM_DEBUG"));
}

static int run(int argc, char *argv[])
{
	struct pollfd pfds[3];
	const char *hdpi_str;
	const char *vdpi_str;
	const char *font_size_str;
	const char *arg;
	pthread_t thread;

	if (mkdir(FWM_DOCKS_DIR, S_IRWXU) < 0 && errno != EEXIST) {
		ee("mkdir(" FWM_DOCKS_DIR ") failed, controls disabled\n");
	}

	if (pipe(ctx_.pipe) < 0) {
		ee("Failed to create pipe");
		return EXIT_FAILURE;
	}

	 /* init these defaults before checking args */

	ctx_.fg = 0x808080;
	ctx_.bg = 0x202020;

	if ((hdpi_str = getenv("FWM_HDPI"))) {
		ctx_.hdpi = atoi(hdpi_str);
	}
	if (ctx_.hdpi == 0) {
		ctx_.hdpi = DEFAULT_DPI;
	}

	if ((vdpi_str = getenv("FWM_VDPI"))) {
		ctx_.vdpi = atoi(vdpi_str);
	}
	if (ctx_.vdpi == 0) {
		ctx_.vdpi = DEFAULT_DPI;
	}

	if ((font_size_str = getenv("FWM_FONT_SIZE"))) {
		ctx_.font_size = strtof(font_size_str, NULL);
	} else {
		ctx_.font_size = DEFAULT_FONT_SIZE;
	}

	ctx_.icon_font = getenv("FWM_ICONS");
	ctx_.text_font = getenv("FWM_FONT");

	if (argc < 2) {
		help(argv[0]);
		return EXIT_SUCCESS;
	}

	while (argc > 1) {
		arg = argv[--argc];
		if (opt(arg, "-i", "--icon")) {
			icon_.str = strdup(argv[argc + 1]);
			icon_.len = strlen(icon_.str);
		} else if (opt(arg, "-t", "--text")) {
			text_.str = strdup(argv[argc + 1]);
			text_.len = strlen(text_.str);
		} else if (opt(arg, "-c", "--cmd")) {
			ctx_.cmd = argv[argc + 1];
		} else if (opt(arg, "-s", "--script")) {
			ctx_.script = argv[argc + 1];
		} else if (opt(arg, "-bg", "--bgcolor")) {
			ctx_.bg = strtol(argv[argc + 1], NULL, 16);
		} else if (opt(arg, "-fg", "--fgcolor")) {
			ctx_.fg = strtol(argv[argc + 1], NULL, 16);
		} else if (opt(arg, "-n", "--name")) {
			ctx_.name = argv[argc + 1];
		}
	}

	if (ctx_.script) {
		/* Overrides all command line argument */
		if (!read_params()) {
			exit(EXIT_FAILURE);
		}
	}

	if (ctx_.name == NULL) {
		ee("\nWindow name is not set\n\n");
		return EXIT_FAILURE;
	}

	if (!icon_.str && !text_.str) {
		ww("missing text or icon\n");
		text_.str = strdup("error"); /* freed on update */
		text_.len = strlen(text_.str);
	}

	/* open both fonts if possible: script may show icon or text later
	 * even if it starts without; fail only for what is shown now */
	if (icon_.len > 0 || ctx_.icon_font) {
		icon_.font_id = open_font(ctx_.icon_font, ctx_.hdpi, ctx_.vdpi);
		if (invalid_font_id(icon_.font_id)) {
			if (icon_.len > 0)
				return EXIT_FAILURE;
		} else if (!init_text(&icon_)) {
			return EXIT_FAILURE;
		}
	}

	if (text_.len > 0 || ctx_.text_font) {
		text_.font_id = open_font(ctx_.text_font, ctx_.hdpi, ctx_.vdpi);
		if (invalid_font_id(text_.font_id)) {
			if (text_.len > 0)
				return EXIT_FAILURE;
		} else if (!init_text(&text_)) {
			return EXIT_FAILURE;
		} else {
			ctx_.space = get_space_width(text_.font_id);
		}
	}

	ctx_.w = layout();
	if (ctx_.h == 0)
		ctx_.h = 1;

	ctx_.dpy = xcb_connect(NULL, NULL);
	if (!ctx_.dpy) {
		ee("xcb_connect() failed\n");
		return EXIT_FAILURE;
	}

	ctx_.scr = xcb_setup_roots_iterator(xcb_get_setup(ctx_.dpy)).data;

	/* nothing to show, e.g. script only launches another dock program
	 * (see cpu-dock.lua): no window, otherwise it takes that dock's place
	 * in the panel; window is created once there is something to show */
	if (ctx_.w == 0) {
		ii("'%s' has nothing to show, no window\n", ctx_.name);
	} else if (create_window() < 0) {
		return EXIT_FAILURE;
	}

	pfds[0].fd = xcb_get_file_descriptor(ctx_.dpy);
	pfds[0].events = POLLIN;
	pfds[0].revents = 0;

	pfds[1].fd = ctx_.pipe[0];
	pfds[1].events = POLLIN;
	pfds[1].revents = 0;

	if (ctx_.control[0] == '\0') {
		pfds[2].fd = -1;
	} else {
		ii("Open control file '%s'\n", ctx_.control);
		pfds[2].fd = open_fifo(ctx_.control, -1);
		pfds[2].events = POLLIN;
		pfds[2].revents = 0;
	}

	if (ctx_.script != NULL) {
		// This should start after control file is created.
		pthread_create(&thread, NULL, run_script, (void *) arg);
	}

	while (!ctx_.done) {
		int rc = poll(pfds, ARRAY_SIZE(pfds), -1);
		if (rc == 0) { /* timeout */
			/* TODO: some user-defined periodic task */
		} else if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			/* something weird happened, but relax and try again */
			sleep(1);
			continue;
		}

		handle_server_event(&pfds[0]);
		handle_control_event(&pfds[1]);
		handle_control_event2(&pfds[2]);
	}

	free(icon_.str);
	free(text_.str);
	destroy_text(&icon_.txt);
	destroy_text(&text_.txt);
	if (ctx_.win != XCB_WINDOW_NONE)
		xcb_destroy_window(ctx_.dpy, ctx_.win);
	xcb_disconnect(ctx_.dpy);
	close_font(icon_.font_id);
	close_font(text_.font_id);
	return EXIT_SUCCESS;
}

int main(int argc, char *argv[])
{
	if (getenv("FWM_DEBUG")) {
		return run(argc, argv);
	}

	pid_t pid = fork();

	if (pid < 0) {
		ee("Failed to fork");
		return EXIT_FAILURE;
	}

	if (pid == 0) {
		/* Child process */
		dd("Child=%ld, parent=%ld\n", (long)getpid(), (long)getppid());
		run(argc, argv);
		return EXIT_SUCCESS;
	}

	/* Parent process */
	dd("Parent=%ld, child=%ld\n", (long)getpid(), (long)pid);
	return EXIT_SUCCESS;
}

