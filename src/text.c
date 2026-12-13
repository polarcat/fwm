#include "text.h"
#include "misc.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <freetype/ftadvanc.h>
#include <freetype/ftsnames.h>
#include <freetype/tttables.h>
#include <freetype/ftglyph.h>
#include <xcb/xcb_image.h>

#ifndef MAX_PATH
#define MAX_PATH 128U
#endif

#define MAX_FONT_SIZE UINT8_MAX
#define MAX_FONT_SIZES (MAX_FONT_SIZE + 1)

#if 0
#define FT_LOAD_DEFAULT                      0x0
#define FT_LOAD_NO_SCALE                     ( 1L << 0 )
#define FT_LOAD_NO_HINTING                   ( 1L << 1 )
#define FT_LOAD_RENDER                       ( 1L << 2 )
#define FT_LOAD_NO_BITMAP                    ( 1L << 3 )
#define FT_LOAD_VERTICAL_LAYOUT              ( 1L << 4 )
#define FT_LOAD_FORCE_AUTOHINT               ( 1L << 5 )
#define FT_LOAD_CROP_BITMAP                  ( 1L << 6 )
#define FT_LOAD_PEDANTIC                     ( 1L << 7 )
#define FT_LOAD_IGNORE_GLOBAL_ADVANCE_WIDTH  ( 1L << 9 )
#define FT_LOAD_NO_RECURSE                   ( 1L << 10 )
#define FT_LOAD_IGNORE_TRANSFORM             ( 1L << 11 )
#define FT_LOAD_MONOCHROME                   ( 1L << 12 )
#define FT_LOAD_LINEAR_DESIGN                ( 1L << 13 )
#define FT_LOAD_NO_AUTOHINT                  ( 1L << 15 )
	/* Bits 16-19 are used by `FT_LOAD_TARGET_` */
#define FT_LOAD_COLOR                        ( 1L << 20 )
#define FT_LOAD_COMPUTE_METRICS              ( 1L << 21 )
#define FT_LOAD_BITMAP_METRICS_ONLY          ( 1L << 22 )
#endif

union rgb {
	uint32_t data;
	struct {
		uint8_t b;
		uint8_t g;
		uint8_t r;
	};
};

struct bmp {
	uint16_t w;
	uint16_t h;
	uint8_t *data;
};

struct text {
	/* requested values */
	fontid_t font_id;
	float font_size;
	const char *str;
	uint16_t len;
	int16_t x; /* relative to window's left edge */
	int16_t y; /* top of the line box, i.e. baseline is at y + ascent */
	union rgb fg;
	union rgb bg;
	union rgb hole; /* bg of enclosed empty areas, see set_text_hole_color() */
	uint8_t hole_set:1;

	/* returned values */
	uint8_t measured:1;
	uint16_t w;
	uint16_t h; /* ink height: ink_top - ink_bottom */
	int16_t ink_top; /* ink extents relative to baseline, y axis up */
	int16_t ink_bottom;
	uint16_t fade_idx; /* start from a glyph at given index */
	uint8_t fade_step;
	uint8_t fade;
};

struct glyph {
	FT_BitmapGlyph bmp;
	int16_t y_min; /* bitmap bottom relative to baseline, y axis up */
	int16_t y_max; /* bitmap top relative to baseline, y axis up */
	uint8_t x_adv;
};

/* per font size line metrics, in pixels */
struct line_metrics {
	int16_t ascent; /* above baseline */
	int16_t descent; /* below baseline, positive */
	int16_t cap; /* height of capital letters */
	int16_t asc_ink; /* top of ascenders, e.g. 'l', above baseline */
	int16_t desc_ink; /* bottom of descenders, e.g. 'g', below baseline */
};

struct glyphs_cache {
	uint32_t glyphs_num;
	struct glyph *glyphs;
	float font_size;
	struct line_metrics lm;
};

struct font {
	uint32_t font_hash;
	FT_Face face;
	uint8_t glyphs_num; /* as many as font sizes in use */
	struct glyphs_cache *glyphs_cache;
	uint8_t kerning:1;
	const FT_Byte *font_data;
	uint8_t refs; /* open_font() calls minus close_font() calls */
	uint16_t hdpi;
	uint16_t vdpi;
	struct bmp bmp; /* pre-allocated storage for rasterized glyph */
	FT_Int32 load_flags;
};

struct draw {
	struct xcb *xcb;
	uint32_t depth;
	struct glyph *glyph;
	int16_t x;
	int16_t baseline;
	struct text *text;
	struct font *font;
#ifdef DRAW_BY_PIXEL
	uint32_t px;
	xcb_point_t pt;
#endif
};

struct font_buf {
	uint8_t *data;
	uint32_t size;
};

static FT_Library fontlib_;
static struct font fontcache_[MAX_FONTS];

static inline uint32_t hash32(char const *s, size_t n)
{
	return n ? (hash32(s, n - 1) ^ s[n - 1]) * 16777619U : 2166136261U;
}

/* 26.6 fixed point to integer pixels, rounded */
static inline int32_t fp26(int32_t val)
{
	return (val + 32) >> 6;
}

static inline uint32_t getc_utf8(const char *str, uint16_t len, uint16_t at)
{
	uint16_t pos = 0;
	uint32_t ret = 0;
	uint8_t bytes = 0;
	uint32_t mask = 0xff;

	if (!len || at > len) {
		return 0;
	}

	do {
		uint8_t c = (uint8_t) *str;

		if ((c & 0x80) == 0) {
			if (c == 0) {
				return 0;
			}
			str++;
			bytes = 1;
			mask = 0x7f;
		} else if ((c & 0x20) == 0) {
			str += 2;
			bytes = 2;
			mask = 0x07ff;
		} else if ((c & 0x10) == 0) {
			str += 3;
			bytes = 3;
			mask = 0xffff;
		} else {
			str += 4;
			bytes = 4;
			mask = 0x1fffff;
		}

		if (pos == at) {
			if (bytes == 0 || bytes == 1) {
				return c & mask;
			}

			str -= bytes;

			for (; bytes > 0; --bytes) {
				ret = (ret << 6) | (*str++ & 0x3f);
			}

			return ret & mask;
		}

		pos++;
	} while (pos < len);

	return 0;
}

static int8_t calc_kerning(struct font *font, uint32_t prev_glyph_idx,
	uint32_t glyph_idx)
{
	FT_Vector delta;

	FT_Get_Kerning(font->face, prev_glyph_idx, glyph_idx,
		FT_KERNING_UNFITTED, &delta);

	return fp26(delta.x);
}

/* rasterize chars in [first, last] range and return highest bitmap top and
 * lowest bottom relative to baseline (y axis up), 0 if font has none */
static uint8_t char_extents(struct font *font, uint8_t first, uint8_t last,
	int16_t *top, int16_t *bottom)
{
	FT_Face face = font->face;
	FT_UInt idx;
	uint8_t found = 0;

	for (uint16_t c = first; c <= last; ++c) {
		if (!(idx = FT_Get_Char_Index(face, c))
			|| FT_Load_Glyph(face, idx, font->load_flags)
			|| face->glyph->format != FT_GLYPH_FORMAT_BITMAP
			|| !face->glyph->bitmap.rows) {
			continue;
		}

		if (!found || *top < face->glyph->bitmap_top) {
			*top = face->glyph->bitmap_top;
		}
		if (!found || *bottom > face->glyph->bitmap_top -
			(int16_t) face->glyph->bitmap.rows) {
			*bottom = face->glyph->bitmap_top
				- face->glyph->bitmap.rows;
		}
		found = 1;
	}

	return found;
}

static void calc_line_metrics(struct font *font, struct glyphs_cache *cache)
{
	FT_Face face = font->face;
	FT_Size_Metrics *m;
	struct line_metrics *lm = &cache->lm;
	TT_OS2 *os2;
	int16_t top;
	int16_t bottom;

	if (FT_Set_Char_Size(face, 0, cache->font_size * 64, font->hdpi,
		font->vdpi)) {
		ee("failed set char size for font hash %x\n", font->font_hash);
		return;
	}

	m = &face->size->metrics;
	lm->ascent = (m->ascender + 63) >> 6;
	lm->descent = (-m->descender + 63) >> 6;
	lm->cap = 0;

	/* prefer real rasterized 'H' since hinting may shift it by a pixel */
	if (char_extents(font, 'H', 'H', &top, &bottom)) {
		lm->cap = top;
	} else if ((os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2)) &&
	 os2->version >= 2 && os2->sCapHeight > 0) {
		lm->cap = fp26(FT_MulFix(os2->sCapHeight, m->y_scale));
	}

	/* e.g. icon fonts: glyphs normally sit between baseline and ascent */
	if (lm->cap <= 0 || lm->cap > lm->ascent) {
		lm->cap = lm->ascent;
	}

	/* printable ASCII, e.g. '|', brackets or 'g' reach these */
	if (char_extents(font, '!', '~', &top, &bottom)) {
		lm->asc_ink = top;
		lm->desc_ink = -bottom;
	} else {
		lm->asc_ink = lm->cap;
		lm->desc_ink = lm->descent;
	}

	dd("font hash %x size %.02f ascent %d descent %d cap %d ink %d %d\n",
		font->font_hash, cache->font_size, lm->ascent, lm->descent,
		lm->cap, lm->asc_ink, lm->desc_ink);
}

static uint8_t resize_glyphs_cache(struct font *font, float font_size)
{
	size_t mem_size;
	size_t cur_size;
	uint8_t *ptr;
	void *new_glyphs_cache;

	if (font->glyphs_num >= MAX_FONT_SIZES) {
		ee("too many font sizes %u\n", font->glyphs_num);
		return 0;
	}

	cur_size = font->glyphs_num * sizeof(*font->glyphs_cache);
	mem_size = ++font->glyphs_num * sizeof(struct glyphs_cache);
	new_glyphs_cache = realloc(font->glyphs_cache, mem_size);
	if (!new_glyphs_cache) {
		ee("failed to allocate %zu bytes\n", mem_size);
		return 0;
	}

	font->glyphs_cache = new_glyphs_cache;
	ptr = (uint8_t *) font->glyphs_cache + cur_size;
	dd("memset %p sizeof %zu bytes (%zu)\n", ptr, mem_size - cur_size,
		cur_size);
	memset(ptr, 0, mem_size - cur_size);
	font->glyphs_cache[font->glyphs_num - 1].font_size = font_size;
	calc_line_metrics(font, &font->glyphs_cache[font->glyphs_num - 1]);
	return 1;
}

static uint8_t resize_glyphs_array(struct glyphs_cache *glyphs_cache,
	uint32_t idx)
{
	size_t mem_size;
	size_t cur_size;
	uint8_t *ptr;
	void *new_glyphs;

	mem_size = ++idx * sizeof(*glyphs_cache->glyphs);
	new_glyphs = realloc(glyphs_cache->glyphs, mem_size);
	if (!new_glyphs) {
		ee("failed to allocate %zu bytes\n", mem_size);
		return 0;
	}

	glyphs_cache->glyphs = new_glyphs;
	cur_size = glyphs_cache->glyphs_num * sizeof(*glyphs_cache->glyphs);
	ptr = (uint8_t *) glyphs_cache->glyphs + cur_size;
	dd("memset %p sizeof %zu bytes (%zu)\n", ptr, mem_size - cur_size,
		cur_size);
	memset(ptr, 0, mem_size - cur_size);
	glyphs_cache->glyphs_num = idx;
	return 1;
}

static uint8_t make_glyph(struct font *font, struct glyphs_cache *glyphs_cache,
	uint32_t idx)
{
	struct glyph *glyph;
	FT_Glyph bmp;
	uint32_t flags;
	FT_Face face = font->face;
	float font_size = glyphs_cache->font_size;
	uint8_t realloc_bmp;

	dd("make glyph %u cache size %u font size %.02f\n", idx,
		glyphs_cache->glyphs_num, glyphs_cache->font_size);

	if (FT_Set_Char_Size(face, 0, font_size * 64, font->hdpi, font->vdpi)) {
		ee("failed set char size for font hash %x\n", font->font_hash);
		return 0;
	}

	flags = font->load_flags;
	if (FT_Load_Glyph(face, idx, flags)) {
		return 0;
	}

	if (FT_Get_Glyph(face->glyph, &bmp)) {
		return 0;
	}

	/* sanity check */
	if (bmp->format != FT_GLYPH_FORMAT_BITMAP) {
		FT_Done_Glyph(bmp);
		return 0;
	}

	glyph = &glyphs_cache->glyphs[idx];
	glyph->bmp = (FT_BitmapGlyph) bmp;
	glyph->y_max = glyph->bmp->top;
	glyph->y_min = glyph->bmp->top - (int16_t) glyph->bmp->bitmap.rows;

	/* always advance with bigger value */
	if (fp26(face->glyph->advance.x) < (int32_t) glyph->bmp->bitmap.width) {
		glyph->x_adv = glyph->bmp->bitmap.width;
	} else {
		glyph->x_adv = fp26(face->glyph->advance.x);
	}

	realloc_bmp = 0;
	if (font->bmp.w < glyph->bmp->bitmap.width) {
		font->bmp.w = glyph->bmp->bitmap.width;
		realloc_bmp = 1;
	}

	if (font->bmp.h < glyph->bmp->bitmap.rows) {
		font->bmp.h = glyph->bmp->bitmap.rows;
		realloc_bmp = 1;
	}

	if (realloc_bmp) {
		uint16_t size = font->bmp.w * font->bmp.h * 4;
		if (!(font->bmp.data = realloc(font->bmp.data, size))) {
			ee("failed to allocate %u bytes\n", size);
			return 0;
		}
	}

	return 1;
}

static struct glyphs_cache *find_glyphs_cache(struct font *font,
	float font_size)
{
	for (uint8_t i = 0; i < font->glyphs_num; ++i) {
		if (font->glyphs_cache[i].font_size == font_size) {
			return &font->glyphs_cache[i];
		}
	}

	return NULL;
}

static uint8_t cache_glyph(struct font *font, float font_size, uint32_t idx)
{
	struct glyphs_cache *glyphs_cache;

	/* init cache line with given font size */
	if (!font->glyphs_num && !resize_glyphs_cache(font, font_size)) {
		return 0;
	}

	/* find cache entry with given font size ... */
	glyphs_cache = find_glyphs_cache(font, font_size);

	/* ... if not found create new cache entry with given font size */
	if (!glyphs_cache && !resize_glyphs_cache(font, font_size)) {
		return 0;
	}

	glyphs_cache = &font->glyphs_cache[font->glyphs_num - 1];
	dd("cache glyph %u cache size %u font size %.02f\n", idx,
		glyphs_cache->glyphs_num, glyphs_cache->font_size);
	if (glyphs_cache->glyphs_num <= idx) {
		if (!resize_glyphs_array(glyphs_cache, idx)) {
			return 0;
		}
	}

	return make_glyph(font, glyphs_cache, idx);
}

/* returns cached glyph, rasterizes it if needed */
static struct glyph *get_glyph(struct font *font, float font_size, uint32_t idx)
{
	struct glyphs_cache *cache = find_glyphs_cache(font, font_size);

	if (!cache || cache->glyphs_num <= idx || !cache->glyphs[idx].bmp) {
		if (!cache_glyph(font, font_size, idx)) {
			return NULL;
		}
		/* cache may have been reallocated */
		cache = find_glyphs_cache(font, font_size);
	}

	return cache ? &cache->glyphs[idx] : NULL;
}

static struct glyphs_cache *get_glyphs_cache(struct font *font, float size)
{
	struct glyphs_cache *cache = find_glyphs_cache(font, size);

	if (!cache && resize_glyphs_cache(font, size)) {
		cache = find_glyphs_cache(font, size);
	}

	return cache;
}

static void measure_text(struct text *text)
{
	uint16_t prev_w_inc = 0;
	uint16_t prev_bmp_w = 0;
	uint32_t c;
	uint32_t prev_idx = 0;
	struct font *font = &fontcache_[text->font_id];

	text->w = 0;
	text->h = 0;
	text->ink_top = INT16_MIN;
	text->ink_bottom = INT16_MAX;
	text->measured = 1;

	/* NOTE: risky assumption here is that FT_Get_Char_Index always returns
	 * values that are within face->num_glyphs range */
	for (uint16_t i = 0; (c = getc_utf8(text->str, text->len, i)); ++i) {
		int8_t kerning;
		struct glyph *glyph;
		uint32_t idx = FT_Get_Char_Index(font->face, c);

		/* NOTE: unlike draw_text_xcb() don't skip idx 0 (not in font):
		 * callers rely on e.g. trailing '\t' adding .notdef width as a
		 * gap between columns, see menu.c */
		if (!(glyph = get_glyph(font, text->font_size, idx))) {
			ee("failed to cache glyph U+%04X idx %u\n", c, idx);
			continue;
		}

		dd("glyph U+%04X idx %u yyx (%d %d %u)\n", c, idx, glyph->y_min,
			glyph->y_max, glyph->x_adv);

		if (font->kerning && prev_idx) {
			kerning = calc_kerning(font, prev_idx, idx);
		} else {
			kerning = 0;
		}

		if (glyph->bmp->bitmap.rows) { /* skip blank glyphs, e.g. space */
			if (text->ink_top < glyph->y_max) {
				text->ink_top = glyph->y_max;
			}
			if (text->ink_bottom > glyph->y_min) {
				text->ink_bottom = glyph->y_min;
			}
		}

		prev_bmp_w = glyph->bmp->bitmap.width;
		prev_w_inc = glyph->x_adv + kerning;
		text->w += prev_w_inc;
		prev_idx = idx;
	}

	if (text->w >= prev_w_inc) {
		text->w -= prev_w_inc;
		text->w += prev_bmp_w;
	}

	if (text->ink_top < text->ink_bottom) { /* nothing visible */
		text->ink_top = 0;
		text->ink_bottom = 0;
	}

	text->h = text->ink_top - text->ink_bottom;
}

static uint8_t read_font_file(const char *path, struct font_buf *buf)
{
	FILE *f = fopen(path, "r");

	if (!f) {
		ee("failed to open file '%s'\n", path);
		return 0;
	}

	buf->data = NULL;
	fseek(f, 0L, SEEK_END);
	if ((buf->size = ftell(f)) <= 0) {
		ee("bad file size %u\n", buf->size);
		goto err;
	}
	fseek(f, 0L, SEEK_SET);

	if (!(buf->data = (uint8_t *) malloc(buf->size))) {
		ee("failed to allocate %u bytes\n", buf->size);
		goto err;
	}

	if (fread(buf->data, 1, buf->size, f) != buf->size) {
		ee("failed to read %u bytes\n", buf->size);
		goto err;
	}

	fclose(f);
	return 1;
err:
	fclose(f);
	free(buf->data);
	buf->data = NULL;
	return 0;
}

#ifdef DRAW_BY_PIXEL
static inline void draw_pixel(struct draw *d)
{
	xcb_change_gc(d->xcb->dpy, d->xcb->gc, XCB_GC_FOREGROUND, &d->px);
	xcb_poly_point(d->xcb->dpy, XCB_COORD_MODE_ORIGIN, d->xcb->win,
		d->xcb->gc, 1, &d->pt);
}
#else
static inline void draw_bmp(struct draw *d, struct bmp *bmp, uint16_t y)
{
	xcb_image_t *img;
	xcb_pixmap_t pix = xcb_generate_id(d->xcb->dpy);

	if (!pix) {
		ee("failed to create pixmap from bmp %p wh (%u %u)\n",
			bmp->data, bmp->w, bmp->h);
		return;
	}

	xcb_create_pixmap(d->xcb->dpy, d->depth, pix, d->xcb->win, bmp->w,
		bmp->h);
	img = xcb_image_create_native(d->xcb->dpy, bmp->w, bmp->h,
		XCB_IMAGE_FORMAT_Z_PIXMAP, d->depth, bmp->data,
		bmp->w * bmp->h * 4, bmp->data);

	if (!img) {
		ee("failed to create image from bmp %p wh (%u %u)\n",
			bmp->data, bmp->w, bmp->h);
	} else {
		xcb_image_put(d->xcb->dpy, pix, d->xcb->gc, img, 0, 0, 0);
		xcb_copy_area(d->xcb->dpy, pix, d->xcb->win, d->xcb->gc, 0, 0,
			d->x, y, bmp->w, bmp->h);
		img->base = NULL; /* allow to reuse bmp memory */
		xcb_image_destroy(img);
	}

	xcb_free_pixmap(d->xcb->dpy, pix);
}
#endif

/* Glyph pixels for hole colour: 0 outside, 1 hole. Empty pixels (coverage
 * below half) connected to the bitmap edge are outside, enclosed ones are
 * holes, e.g. the X cut out of a solid square; inked pixels take the side
 * they touch so their edges blend towards the right colour. Returns NULL if
 * glyph has no holes or on error, i.e. everything is outside. */
#define HOLE_EMPTY 128

static uint8_t *glyph_holes(FT_Bitmap *bmp)
{
	uint16_t w = bmp->width;
	uint16_t h = bmp->rows;
	uint32_t n = (uint32_t) w * h;
	uint8_t *cov = bmp->buffer; /* same layout as in draw_glyph() */
	uint8_t *side; /* 0 unknown, 1 outside, 2 hole */
	uint32_t *stack;
	uint32_t top = 0;
	bool holes = false;

	if (n == 0 || !(side = calloc(n, 1))) {
		return NULL;
	} else if (!(stack = malloc(n * sizeof(*stack)))) {
		free(side);
		return NULL;
	}

	for (uint32_t i = 0; i < n; i++) { /* seed: empty edge pixels */
		uint16_t x = i % w;
		uint16_t y = i / w;

		if ((x == 0 || y == 0 || x == w - 1 || y == h - 1)
			&& cov[i] < HOLE_EMPTY) {
			side[i] = 1;
			stack[top++] = i;
		}
	}

	while (top > 0) { /* flood empty pixels from the edge */
		uint32_t i = stack[--top];
		uint16_t x = i % w;
		uint32_t nb[4];
		uint8_t k = 0;

		if (x > 0) nb[k++] = i - 1;
		if (x < w - 1) nb[k++] = i + 1;
		if (i >= w) nb[k++] = i - w;
		if (i + w < n) nb[k++] = i + w;

		while (k-- > 0) {
			if (!side[nb[k]] && cov[nb[k]] < HOLE_EMPTY) {
				side[nb[k]] = 1;
				stack[top++] = nb[k];
			}
		}
	}

	for (uint32_t i = 0; i < n; i++) { /* the rest of empty ones: holes */
		if (!side[i] && cov[i] < HOLE_EMPTY) {
			side[i] = 2;
			holes = true;
		}
	}

	free(stack);

	if (!holes) {
		free(side);
		return NULL;
	}

	for (uint32_t i = 0; i < n; i++) { /* inked: side of a neighbour */
		uint16_t x = i % w;

		if (side[i]) {
			continue;
		} else if ((x > 0 && side[i - 1] == 2)
			|| (x < w - 1 && side[i + 1] == 2)
			|| (i >= w && side[i - w] == 2)
			|| (i + w < n && side[i + w] == 2)) {
			side[i] = 3; /* hole edge; 3: not to spread further */
		}
	}

	for (uint32_t i = 0; i < n; i++) {
		side[i] = (side[i] >= 2);
	}

	return side;
}

/* mix fg over bg by glyph coverage c (0..255), per channel, rounded */
static inline uint8_t blend(uint8_t fg, uint8_t bg, uint8_t c)
{
	int32_t d = ((int32_t) fg - bg) * c;

	return bg + (d >= 0 ? d + 127 : d - 127) / 255;
}

static inline void draw_glyph(struct draw *d)
{
	int16_t y_offs = d->baseline - d->glyph->y_max;
	FT_Bitmap *bmp = &d->glyph->bmp->bitmap;
	uint8_t *holes = d->text->hole_set ? glyph_holes(bmp) : NULL;
#ifndef SLOW_DRAW
	uint8_t *rgba_ptr = d->font->bmp.data;
	struct bmp buf;

	buf.w = bmp->width;
	buf.h = bmp->rows;
	buf.data = rgba_ptr;
#endif

	for (uint16_t row = 0; row < bmp->rows; ++row) {
		for(uint16_t col = 0; col < bmp->width; ++col) {
			uint32_t offset = row * bmp->width + col;
			uint8_t c = *((uint8_t *) bmp->buffer + offset);
			union rgb rgb;

			if (d->text->fade) {
				int16_t cc = (int16_t) c - d->text->fade;
				(cc < 0) ? (c = 0) : (c = cc);
			}

			/* plain alpha blending: edges must mix fg and bg, otherwise
			 * they get off colour halos on e.g. saturated bg */
			union rgb *bg = (holes && holes[offset]) ?
				&d->text->hole : &d->text->bg;

			rgb.data = 0;
			rgb.r = blend(d->text->fg.r, bg->r, c);
			rgb.g = blend(d->text->fg.g, bg->g, c);
			rgb.b = blend(d->text->fg.b, bg->b, c);
#ifdef DRAW_BY_PIXEL
			d->px = rgb.r << 16 | rgb.g << 8 | rgb.b;
#endif

//#define PRINT_GLYPHS
#ifdef PRINT_GLYPHS
			if (c != 0) {
				fprintf(stderr, "%02x", c);
			} else {
				fprintf(stderr, "..");
			}
#endif

#ifdef DRAW_BY_PIXEL
			d->pt.x = col + d->x;
			d->pt.y = row + y_offs;
			draw_pixel(d);
#else
			if (buf.data) {
				*rgba_ptr++ = rgb.b;
				*rgba_ptr++ = rgb.g;
				*rgba_ptr++ = rgb.r;
				*rgba_ptr++ = 0;
			}
#endif
		}
#ifdef PRINT_GLYPHS
		fprintf(stderr,
			"| bmp_wh (%u %u) y_minmax (%d %d) x_adv=%u text_h=%u\n",
			bmp->width, bmp->rows, d->glyph->y_min, d->glyph->y_max,
			d->glyph->x_adv, d->text->h);
#endif
	}
	free(holes);
#ifndef DRAW_BY_PIXEL
	draw_bmp(d, &buf, y_offs);
#endif
}

void draw_text_xcb(struct xcb *xcb, struct text *text)
{
	xcb_screen_t *scr;
	uint32_t c;
	struct font *font;
	struct glyphs_cache *glyphs_cache;
	struct draw draw;
	uint32_t prev_idx = 0;

	/* sanity checks */
	if (!text || !text->str) {
		return;
	} else if (invalid_font_id(text->font_id)) {
		return;
	} else if (text->font_size > MAX_FONT_SIZE) {
		return;
	} else if (!text->measured) {
		measure_text(text);
	}

	font = &fontcache_[text->font_id];
	if (!(glyphs_cache = get_glyphs_cache(font, text->font_size))) {
		return;
	}

	draw.x = text->x;
	draw.baseline = text->y + glyphs_cache->lm.ascent;
	draw.text = text;
	draw.xcb = xcb;
	scr = xcb_setup_roots_iterator(xcb_get_setup(xcb->dpy)).data;
	if (!scr) {
		ee("failed to get screen\n");
		return;
	}
	draw.depth = scr->root_depth;
	draw.font = font;

	for (uint16_t i = 0; (c = getc_utf8(text->str, text->len, i)); ++i) {
		int8_t kerning;
		uint32_t idx = FT_Get_Char_Index(font->face, c);

		dd("'%c' glyph U+%04X idx %u\n", c & 0xff, c, idx);
		if (idx == 0) {
			continue;
		}

		if (!(draw.glyph = get_glyph(font, text->font_size, idx))) {
			continue;
		}

		if (font->kerning && prev_idx) {
			kerning = calc_kerning(font, prev_idx, idx);
		} else {
			kerning = 0;
		}

		dd("[%u] glyph %u '%c' bmp %p yyx (%d %d %u) font size %.02f\n",
			i, idx, c & 0xff,
			draw.glyph->bmp, draw.glyph->y_min, draw.glyph->y_max,
			draw.glyph->x_adv, text->font_size);

		if (text->fade_idx && i > text->fade_idx) {
			text->fade += text->fade_step;
		}

		draw_glyph(&draw);
		draw.x += draw.glyph->x_adv + kerning;
		prev_idx = idx;
	}

	text->fade = 0;
	xcb_flush(xcb->dpy);
}

void set_text_fade(struct text *text, uint16_t glyph_idx)
{
	text->fade_idx = glyph_idx;

	if (text->len && text->len > glyph_idx) {
		text->fade_step = 255 / (text->len - glyph_idx);
	}
}

void set_text_font(struct text *text, fontid_t font_id, float font_size)
{
	if (text) {
		text->font_id = font_id;
		text->font_size = font_size;
		text->measured = 0; /* reset measurements */
	}
}

void set_text_str(struct text *text, const char *str, uint16_t len)
{
	if (text) {
		text->str = str;
		text->len = len;
		text->measured = 0; /* reset measurements */

		if (text->fade_idx && text->len > text->fade_idx) {
			text->fade_step = 255 / (text->len - text->fade_idx);
		}
	}
}

void set_text_pos(struct text *text, int16_t x, int16_t y)
{
	if (text) {
		text->x = x;
		text->y = y;
	}
}

void set_text_color(struct text *text, uint32_t fg, uint32_t bg)
{
	if (text) {
		text->fg.data = fg;
		text->bg.data = bg;
	}
}

void set_text_hole_color(struct text *text, int32_t rgb)
{
	if (text) {
		text->hole_set = (rgb >= 0);
		text->hole.data = rgb >= 0 ? (uint32_t) rgb : 0;
	}
}

void get_text_ink(struct text *text, int16_t *top, int16_t *bottom)
{
	*top = 0;
	*bottom = 0;

	if (!text || !text->str || invalid_font_id(text->font_id)) {
		return;
	}

	measure_text(text);
	*top = text->ink_top;
	*bottom = text->ink_bottom;
}

void get_text_size(struct text *text, uint16_t *w, uint16_t *h)
{
	if (text && w && h) {
		if (!text->str) {
			return;
		} else if (invalid_font_id(text->font_id)) {
			ee("invalid font id (%d)\n", text->font_id);
		} else if (text->font_size > MAX_FONT_SIZE) {
			ee("font %d size %.02f is out of %u range\n",
			 text->font_id, text->font_size, MAX_FONT_SIZE);
		} else if (text->str) {
			measure_text(text);
			*w = text->w;
			*h = text->h;
		}
	}
}

/* pct percent of font size in vertical pixels, rounded */
static int16_t em_pixels(struct font *font, struct glyphs_cache *cache,
	uint16_t pct)
{
	return cache->font_size * font->vdpi / 72.0f * pct / 100.0f + 0.5f;
}

void get_text_metrics(struct text *text, struct text_metrics *m)
{
	struct glyphs_cache *cache;

	memset(m, 0, sizeof(*m));

	if (!text
		|| invalid_font_id(text->font_id)
		|| text->font_size > MAX_FONT_SIZE) {
		return;
	}

	cache = get_glyphs_cache(&fontcache_[text->font_id], text->font_size);
	if (cache) {
		m->ascent = cache->lm.ascent;
		m->descent = cache->lm.descent;
		m->cap = cache->lm.cap;
		m->asc_ink = cache->lm.asc_ink;
		m->desc_ink = cache->lm.desc_ink;
		m->em = em_pixels(&fontcache_[text->font_id], cache, 100);
	}
}

uint16_t get_text_row_height(struct text *text, struct text *icon,
	uint8_t pad_pct)
{
	struct text_metrics tm;
	struct text_metrics im;
	struct glyphs_cache *cache;
	int16_t pad = 1;
	int16_t above2; /* doubled to keep half pixels */
	int16_t below2;
	int16_t icon2;
	uint16_t h;

	get_text_metrics(text, &tm);
	get_text_metrics(icon, &im);

	if (text
		&& !invalid_font_id(text->font_id)
		&& (cache = find_glyphs_cache(&fontcache_[text->font_id],
			text->font_size))) {
		pad = em_pixels(&fontcache_[text->font_id], cache, pad_pct);
		if (pad < 1) {
			pad = 1;
		}
	}

	/* cap centre is the centre line, measure both sides of it */
	above2 = 2 * tm.asc_ink - tm.cap;
	below2 = 2 * tm.desc_ink + tm.cap;
	icon2 = im.ascent + im.descent; /* icons are ink centred on the line */

	h = above2 > below2 ? above2 : below2;
	if (h < icon2) {
		h = icon2;
	}

	h += 2 * pad;

	/* centre capitals exactly, no half pixel */
	if ((h + tm.cap) % 2) {
		h++;
	}

	return h;
}

int16_t get_text_valign(struct text *text, uint16_t box_h,
	enum text_valign mode)
{
	struct glyphs_cache *cache;
	struct line_metrics *lm;
	int16_t baseline;

	if (!text
		|| invalid_font_id(text->font_id)
		|| text->font_size > MAX_FONT_SIZE) {
		return 0;
	}

	cache = get_glyphs_cache(&fontcache_[text->font_id], text->font_size);
	if (!cache) {
		return 0;
	}

	lm = &cache->lm;

	switch (mode) {
	case TEXT_VALIGN_INK:
		if (text->str && !text->measured) {
			measure_text(text);
		}
		if (text->str && text->h) {
			/* centre (ink_bottom, ink_top) range */
			baseline = (box_h + text->ink_top + text->ink_bottom) / 2;
			break;
		}
		/* nothing to measure */
		/* fall through */
	case TEXT_VALIGN_CAP:
		/* centre (baseline, cap) range, round towards the top since
		 * descenders add some visual weight below baseline */
		baseline = (box_h + lm->cap) / 2;
		break;
	case TEXT_VALIGN_ASC_DESC:
		baseline = (box_h + lm->asc_ink - lm->desc_ink) / 2;
		break;
	case TEXT_VALIGN_LINE:
	default:
		baseline = (box_h + lm->ascent - lm->descent) / 2;
		break;
	}

	return baseline - lm->ascent;
}

void destroy_text(struct text **text)
{
	if (text) {
		free(*text);
		*text = NULL;
	}
}

struct text *create_text(void)
{
	struct text *text = calloc(1, sizeof(struct text));

	if (!text) {
		return NULL;
	}

	text->font_id = INVALID_FONT_ID;
	text->fade = 0;
	text->fade_idx = 0;
	return text;
}

void close_font(fontid_t font_id)
{
	struct font *font;

	if (invalid_font_id(font_id)) {
		return;
	}

	font = &fontcache_[font_id];
	if (!font->face) {/* not open */
		return;
	}
	if (font->refs > 1) { /* still used by another open_font() caller */
		font->refs--;
		return;
	}

	for (uint8_t i = 0; i < font->glyphs_num; ++i) {
		struct glyphs_cache *glyphs_cache = &font->glyphs_cache[i];

		for (uint32_t n = 0; n < glyphs_cache->glyphs_num; ++n) {
			struct glyph *glyph = &glyphs_cache->glyphs[n];

			if (glyph->bmp) {
				FT_Done_Glyph((FT_Glyph) glyph->bmp);
				glyph->bmp = NULL;
			}
		}

		free(glyphs_cache->glyphs);
	}

	free(font->bmp.data);
	font->bmp.data = NULL;
	free(font->glyphs_cache);

	/* face must go before its memory buffer */
	FT_Done_Face(font->face);
	free((void *) font->font_data);

	/* free the slot for another open_font() */
	memset(font, 0, sizeof(*font));
}

/* FWM_FONT_HINTING: auto (default), light, native or none */
static FT_Int32 font_load_flags(void)
{
	const char *str = getenv("FWM_FONT_HINTING");
	FT_Int32 flags = FT_LOAD_RENDER;

	if (!str || strcmp(str, "auto") == 0) {
		flags |= FT_LOAD_FORCE_AUTOHINT;
	} else if (strcmp(str, "light") == 0) {
		flags |= FT_LOAD_TARGET_LIGHT;
	} else if (strcmp(str, "none") == 0) {
		flags |= FT_LOAD_NO_HINTING;
	} else if (strcmp(str, "native") != 0) {
		ww("unknown FWM_FONT_HINTING '%s', using 'native'\n", str);
	}

	return flags;
}

fontid_t open_font(const char *path, uint16_t hdpi, uint16_t vdpi)
{
	uint32_t font_hash;
	fontid_t font_id;
	size_t path_len;
	struct font *font;
	FT_Error ft_err;
	struct font_buf font_buf;

	if (!path) {
		ee("font file path is not set\n");
		return INVALID_FONT_ID;
	} else if (!fontlib_) {
		if (FT_Init_FreeType(&fontlib_)) {
			ee("failed to init freetype library\n");
			return INVALID_FONT_ID;
		}
	}

	path_len = strnlen(path, MAX_PATH);
	if (path_len == MAX_PATH) {
		ee("path '%s' is too long, max %u\n", path, MAX_PATH);
		return INVALID_FONT_ID;
	}

	font_hash = hash32(path, path_len);
	font_id = INVALID_FONT_ID;
	for (uint8_t i = 0; i < MAX_FONTS; ++i) {
		if (!fontcache_[i].face) {
			font_id = i;
		} else if (fontcache_[i].font_hash == font_hash) {
			dd("font '%s' already registered\n", path);
			fontcache_[i].refs++;
			return i;
		}
	}

	if (font_id == INVALID_FONT_ID) {
		ww("only %u fonts can be registered\n", MAX_FONTS);
		return INVALID_FONT_ID;
	} else if (!read_font_file(path, &font_buf)) {
		return INVALID_FONT_ID;
	}

	font = &fontcache_[font_id];
	ft_err = FT_New_Memory_Face(fontlib_, (const FT_Byte*) font_buf.data,
		(FT_Long) font_buf.size, 0, &font->face);

	if (ft_err == FT_Err_Unknown_File_Format) {
		ee("failed to open '%s', unknown file format\n", path);
		goto err;
	} else if (ft_err) {
		ee("failed to use '%s'\n", path);
		goto err;
	} else if (font->face->num_glyphs <= 0) {
		ee("font '%s' has %ld glyphs\n", path, font->face->num_glyphs);
		goto err;
	}

	font->hdpi = hdpi;
	font->vdpi = vdpi;
	font->load_flags = font_load_flags();
	font->font_hash = font_hash;
	font->font_data = font_buf.data;
	font->refs = 1;
	font->kerning = FT_HAS_KERNING(font->face);

	dd("registered font %d '%s' hash %x with %ld glyphs, kerning %u\n",
		font_id, path, font->font_hash, font->face->num_glyphs,
		font->kerning);

	return font_id;

err: /* keep the slot free, otherwise it stays taken by a broken face */
	if (font->face) {
		FT_Done_Face(font->face);
	}
	font->face = NULL;
	free(font_buf.data);
	return INVALID_FONT_ID;
}
