#pragma once

#include <xcb/xcb.h>
#include <stdint.h>

typedef int8_t fontid_t;

#ifndef MAX_FONTS
#define MAX_FONTS 2U
#endif

enum font_constants {
	INVALID_FONT_ID = -1,
};

struct text;

/* font line metrics in pixels for text's font and size */
struct text_metrics {
	int16_t ascent; /* baseline is at set_text_pos() y + ascent */
	int16_t descent; /* below baseline, positive */
	int16_t cap; /* capital letters height */
	int16_t asc_ink; /* highest ink of printable ASCII above baseline */
	int16_t desc_ink; /* lowest ink of printable ASCII below baseline */
	int16_t em; /* font size in vertical pixels: size * vdpi / 72 */
};

/* how get_text_valign() centres text vertically in a box */
enum text_valign {
	TEXT_VALIGN_CAP, /* baseline..cap height, same for any string */
	TEXT_VALIGN_INK, /* actual ink of the current string, e.g. icons */
	TEXT_VALIGN_LINE, /* full line box: ascent..descent */
	TEXT_VALIGN_ASC_DESC, /* highest..lowest ink of printable ASCII */
};

struct xcb {
	xcb_connection_t *dpy;
	xcb_drawable_t win;
	xcb_gcontext_t gc;
};

static inline uint8_t invalid_font_id(fontid_t font_id)
{
	return (font_id == INVALID_FONT_ID || font_id >= MAX_FONTS);
}

void close_font(fontid_t font_id);
fontid_t open_font(const char *path, uint16_t hdpi, uint16_t vdpi);

struct text *create_text(void);
void destroy_text(struct text **);
void set_text_font(struct text *, fontid_t, float font_size);
/* x is the left edge, y is the top of the line box: baseline = y + ascent */
void set_text_pos(struct text *, int16_t x, int16_t y);
void set_text_str(struct text *, const char *, uint16_t len);
void set_text_color(struct text *, uint32_t fg, uint32_t bg);
/* colour for enclosed empty areas of glyphs, e.g. the X cut out of a solid
 * square icon, instead of bg; outside of glyphs bg stays; < 0 unsets */
void set_text_hole_color(struct text *, int32_t rgb);
/* w is ink width, h is ink height of the current string */
void get_text_size(struct text *, uint16_t *w, uint16_t *h);
void get_text_metrics(struct text *, struct text_metrics *);
/* ink extents of the current string relative to baseline, y axis up, i.e.
 * ink is drawn from baseline - top to baseline - bottom */
void get_text_ink(struct text *, int16_t *top, int16_t *bottom);
/* height of a row (e.g. menu item) where text is centred with
 * TEXT_VALIGN_CAP and icons (optional) with TEXT_VALIGN_INK around the same
 * line, so that any glyph of either font fits with a margin of pad_pct
 * percent of text's em size (at least 1 pixel) above and below */
uint16_t get_text_row_height(struct text *text, struct text *icon,
	uint8_t pad_pct);
/* returns y to pass to set_text_pos() to centre text in box_h pixels */
int16_t get_text_valign(struct text *, uint16_t box_h, enum text_valign);
void set_text_fade(struct text *, uint16_t glyph_idx);
void draw_text_xcb(struct xcb *xcb, struct text *text);
