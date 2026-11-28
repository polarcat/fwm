#include "misc.h"

#include <stdio.h>
#include <stdlib.h>
#include <xcb/xcb.h>
#include <xcb/xkb.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-x11.h>

static void print_layout(struct xkb_keymap *keymap, xkb_layout_index_t group)
{
	const char *name = xkb_keymap_layout_get_name(keymap, group);

	if (name == NULL) {
		printf("??\n");
	} else {
		printf("%c%c\n", name[0], name[1]);
	}

	fflush(stdout);
}

int main(void)
{
	uint16_t major;
	uint16_t minor;
	uint8_t base_event;
	uint8_t base_error;
	int rc;
	int scr;
	int32_t dev;
	struct xkb_context *ctx = NULL;
	struct xkb_keymap *keymap = NULL;
	struct xkb_state *state = NULL;
	xcb_void_cookie_t select_cookie;
	xcb_generic_error_t *err;
	xkb_layout_index_t group;
	xcb_connection_t *conn = xcb_connect(NULL, &scr);

	if (conn == NULL || xcb_connection_has_error(conn)) {
		ee("cannot connect to the x server\n");
		if (conn != NULL) {
			xcb_disconnect(conn);
		}
		return 1;
	}

	rc = xkb_x11_setup_xkb_extension(
		conn,
		XKB_X11_MIN_MAJOR_XKB_VERSION,
		XKB_X11_MIN_MINOR_XKB_VERSION,
		XKB_X11_SETUP_XKB_EXTENSION_NO_FLAGS,
		&major,
		&minor,
		&base_event,
		&base_error
		);
	if (rc == 0) {
		ee("xkb extension unavailable\n");
		xcb_disconnect(conn);
		return 1;
	}

	dev = xkb_x11_get_core_keyboard_device_id(conn);
	ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	rc = 1;

	if (dev < 0 || ctx == NULL) {
		ee("cannot get keyboard device or create xkb context\n");
		xkb_context_unref(ctx);
		xcb_disconnect(conn);
		goto out;
	}

	keymap = xkb_x11_keymap_new_from_device(ctx, conn, dev,
		XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (keymap == NULL) {
		state = NULL;
	} else {
		state = xkb_x11_state_new_from_device(keymap, conn, dev);
	}

	if (keymap == NULL || state == NULL) {
		ee("cannot read keyboard map/state\n");
		xkb_state_unref(state);
		xkb_keymap_unref(keymap);
		goto out;
	}

	select_cookie = xcb_xkb_select_events(
		conn,
		XCB_XKB_ID_USE_CORE_KBD,
		XCB_XKB_EVENT_TYPE_STATE_NOTIFY, // affectWhich
		0, // clear
		XCB_XKB_EVENT_TYPE_STATE_NOTIFY, // selectAll
		0, // affectMap
		0, // map
		NULL // details
		);

	err = xcb_request_check(conn, select_cookie);
	if (err != NULL) {
		ee("could not select xkb events, err=%u\n", err->error_code);
		free(err);
		goto out;
	}

	group = xkb_state_serialize_layout(state, XKB_STATE_LAYOUT_EFFECTIVE);
	print_layout(keymap, group);

	for (;;) {
		xcb_xkb_state_notify_event_t *e = (xcb_xkb_state_notify_event_t *)
			xcb_wait_for_event(conn);
		if (e == NULL) {
			break;
		}

		if ((e->response_type & 0x7f) == base_event) {
			if (e->xkbType == XCB_XKB_STATE_NOTIFY
				&& e->deviceID == (uint8_t) dev
				&& e->group != group
			) {
				group = e->group;
				print_layout(keymap, group);
			}
		}

		free(e);
	}

	rc = 0;

out:
	xkb_state_unref(state);
	xkb_keymap_unref(keymap);
	xkb_context_unref(ctx);
	xcb_disconnect(conn);
	return rc;
}
