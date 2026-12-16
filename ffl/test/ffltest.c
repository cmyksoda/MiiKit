/*
 * ffltest.c - checks for ffl/ that need no Nintendo data: the detiling,
 * a small made-up resource read back, the Mii conversions, the face
 * texture, and a render. CC0 1.0; see ../miiffl.h.
 *
 *   make -C ffl test   (or see ffl/Makefile)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <zlib.h>
#include "miiffl.h"
#include "ffl_internal.h"
#include "mii.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

/* ---- Detiling: every pixel lands on its own bytes, inside the surface ---- */

static void test_detile(void) {
	static const int sizes[][2] = { { 256, 256 }, { 128, 64 }, { 64, 128 }, { 8, 8 }, { 16, 4 }, { 100, 37 }, { 512, 256 } };
	for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++)
		for (int bpp = 8; bpp <= 32; bpp *= 2) {
			ffl_gx2_surface s;
			ffl_gx2_layout(sizes[si][0], sizes[si][1], bpp, &s);
			uint8_t *seen = calloc(s.size, 1);
			int ok = 1;
			for (unsigned y = 0; y < s.height && ok; y++)
				for (unsigned x = 0; x < s.pitch && ok; x++) {
					uint32_t a = ffl_gx2_addr(&s, x, y);
					for (int b = 0; b < bpp / 8; b++) {
						if (a + b >= s.size || seen[a + b]) {
							printf("  %dx%d %dbpp: (%u,%u) -> %u clashes or overflows\n",
								sizes[si][0], sizes[si][1], bpp, x, y, a);
							ok = 0;
							break;
						}
						seen[a + b] = 1;
					}
				}
			CHECK(ok);
			free(seen);
		}
	/* Hand-worked addresses, 32 bpp, 2D thin1, 64 wide. */
	ffl_gx2_surface s;
	ffl_gx2_layout(64, 64, 32, &s);
	CHECK(s.tile_mode == 4 && s.pitch == 64 && s.height == 64);
	CHECK(ffl_gx2_addr(&s, 0, 0) == 0);
	CHECK(ffl_gx2_addr(&s, 1, 0) == 4);      /* pixel 1 of the micro tile */
	CHECK(ffl_gx2_addr(&s, 0, 1) == 16);     /* 32 bpp: y0 is pixel bit 2 */
	CHECK(ffl_gx2_addr(&s, 8, 0) == 768);    /* pipe 1, bank 1 */
	CHECK(ffl_gx2_addr(&s, 0, 8) == 256);    /* pipe 1, bank 0 */
	CHECK(ffl_gx2_addr(&s, 16, 0) == 1024);  /* bank 2 */
	CHECK(ffl_gx2_addr(&s, 0, 16) == 5120);  /* bank 2, the next row of macro tiles */
	ffl_gx2_layout(8, 8, 8, &s);
	CHECK(s.tile_mode == 2 && s.pitch == 32 && s.height == 8);
	CHECK(ffl_gx2_addr(&s, 0, 1) == 16);     /* 8 bpp: y0 is pixel bit 4 */
	CHECK(ffl_gx2_addr(&s, 0, 2) == 8);      /* y1 is bit 3 */
}

/* ---- A made-up resource ------------------------------------------------------ */

typedef struct {
	uint8_t *d;
	size_t n, cap;
} buf;

static void put(buf *b, const void *p, size_t n) {
	if (b->n + n > b->cap) {
		b->cap = (b->n + n) * 2;
		b->d = realloc(b->d, b->cap);
	}
	memcpy(b->d + b->n, p, n);
	b->n += n;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v; }
static void be16(uint8_t *p, unsigned v) { p[0] = v >> 8, p[1] = v; }
static void bef(uint8_t *p, float f) { uint32_t u; memcpy(&u, &f, 4); be32(p, u); }

#define TEX_INFO(t, i)   (0x14 + 4 * FFL_TEX_COUNT + 16 * (tex_base[t] + (i)))
#define SHAPE_INFO(t, i) (0x1410 + 4 * FFL_SHAPE_COUNT + 16 * (shape_base[t] + (i)))
static int tex_base[FFL_TEX_COUNT], shape_base[FFL_SHAPE_COUNT];

/* Adds a part, packed or stored as is, and fills in its PartsInfo. */
static void add_part(buf *b, uint32_t info, const uint8_t *data, uint32_t size, int packed) {
	uint8_t *pi = b->d + info;
	be32(pi, (uint32_t) b->n);
	be32(pi + 4, size);
	if (packed) {
		uLongf cs = compressBound(size);
		uint8_t *c = malloc(cs);
		compress2(c, &cs, data, size, 6);
		be32(pi + 8, (uint32_t) cs);
		pi[12] = 6, pi[13] = 7, pi[14] = 8, pi[15] = 0;
		put(b, c, cs);
		free(c);
	} else {
		be32(pi + 8, size);
		pi[15] = 5;
		put(b, data, size);
	}
}

/* A texture part: tiled with the reader's own tiling (so this checks the
 * container, not the tiling), with the 12-byte footer. */
static void add_tex(buf *b, int type, int index, int w, int h, int fmt, void (*fill)(int, int, uint8_t *), int packed) {
	int bytes = fmt == 0 ? 1 : fmt == 1 ? 2 : 4;
	ffl_gx2_surface s;
	ffl_gx2_layout(w, h, bytes * 8, &s);
	uint32_t n = s.size + 12;
	uint8_t *d = calloc(n, 1);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			uint8_t px[4];
			fill(x, y, px);
			memcpy(d + ffl_gx2_addr(&s, x, y), px, bytes);
		}
	uint8_t *f = d + s.size;
	be32(f, 0);
	be16(f + 4, w);
	be16(f + 6, h);
	f[8] = 1;
	f[9] = fmt;
	add_part(b, TEX_INFO(type, index), d, n, packed);
	free(d);
}

/* A shape part: a rectangle in x/y at depth z, facing +z, uv over it. */
static void add_rect(buf *b, int type, int index, float x0, float y0, float x1, float y1, float z,
	const float *xform, int packed) {
	uint32_t pos = 0x90, nrm = pos + 4 * 16, uv = nrm + 4 * 4, idx = uv + 4 * 8;
	uint32_t n = idx + 6 * 2;
	uint8_t *d = calloc(n, 1);
	uint32_t ep[6] = { pos, nrm, uv, 0, 0, idx }, es[6] = { 64, 16, 32, 0, 0, 6 };
	for (int i = 0; i < 6; i++) {
		be32(d + 4 * i, ep[i]);
		be32(d + 0x18 + 4 * i, es[i]);
	}
	float bb[6] = { x0, y0, z, x1, y1, z };
	for (int i = 0; i < 6; i++)
		bef(d + 0x30 + 4 * i, bb[i]);
	for (int i = 0; i < 18 && xform; i++)
		bef(d + 0x48 + 4 * i, xform[i]);
	float vx[4] = { x0, x1, x1, x0 }, vy[4] = { y1, y1, y0, y0 };
	float vu[4] = { 0, 1, 1, 0 }, vv[4] = { 0, 0, 1, 1 };
	for (int v = 0; v < 4; v++) {
		bef(d + pos + 16 * v, vx[v]);
		bef(d + pos + 16 * v + 4, vy[v]);
		bef(d + pos + 16 * v + 8, z);
		be32(d + nrm + 4 * v, 511u << 20);          /* (0, 0, 1) */
		bef(d + uv + 8 * v, vu[v]);
		bef(d + uv + 8 * v + 4, vv[v]);
	}
	/* Counter-clockwise from the front, as GL takes front faces. */
	static const uint16_t tri[6] = { 0, 3, 2, 0, 2, 1 };
	for (int i = 0; i < 6; i++)
		be16(d + idx + 2 * i, tri[i]);
	add_part(b, SHAPE_INFO(type, index), d, n, packed);
	free(d);
}

static void fill_eye(int x, int y, uint8_t *p) {
	/* RGBA: red channel a ring (the eye's color R slot), green the white,
	 * blue the iris; alpha inside a circle. */
	float dx = (x + 0.5f) / 16 - 1, dy = (y + 0.5f) / 16 - 1, r = sqrtf(dx * dx + dy * dy);
	p[0] = 0;
	p[1] = r < 0.9f && r > 0.45f ? 255 : 0;
	p[2] = r <= 0.45f ? 255 : 0;
	p[3] = r < 0.9f ? 255 : 0;
}
static void fill_gradient(int x, int y, uint8_t *p) { p[0] = x * 8, p[1] = y * 8, p[2] = 99, p[3] = 255; }
static void fill_line(int x, int y, uint8_t *p) { (void) x; p[0] = y > 12 && y < 20 ? 255 : 0; p[1] = 255; p[2] = p[3] = 0; }
static void fill_full(int x, int y, uint8_t *p) { (void) x, (void) y; p[0] = p[1] = p[2] = p[3] = 255; }

static buf make_res(void) {
	buf b = { 0 };
	int k = 0;
	for (int t = 0; t < FFL_TEX_COUNT; t++)
		tex_base[t] = k, k += ffl_res_tex_count(t);
	k = 0;
	for (int t = 0; t < FFL_SHAPE_COUNT; t++)
		shape_base[t] = k, k += ffl_res_shape_count(t);
	uint8_t *h = calloc(0x4A00, 1);
	memcpy(h, "FFRA", 4);
	be32(h + 4, 0x00070000);
	put(&b, h, 0x4A00);
	free(h);

	add_tex(&b, FFL_TEX_EYE, 0, 32, 32, 2, fill_eye, 1);
	add_tex(&b, FFL_TEX_EYE, 60, 32, 32, 2, fill_eye, 0);
	add_tex(&b, FFL_TEX_EYEBROW, 0, 32, 32, 1, fill_line, 1);
	add_tex(&b, FFL_TEX_MOUTH, 0, 32, 32, 2, fill_eye, 1);
	add_tex(&b, FFL_TEX_MUSTACHE, 1, 16, 32, 1, fill_line, 1);
	add_tex(&b, FFL_TEX_MOLE, 1, 8, 8, 0, fill_full, 0);
	add_tex(&b, FFL_TEX_MAKEUP, 2, 32, 64, 2, fill_gradient, 1);
	add_tex(&b, FFL_TEX_NOSELINE, 3, 16, 16, 1, fill_line, 1);
	add_tex(&b, FFL_TEX_GLASS, 1, 64, 32, 1, fill_line, 1);

	/* Faceline: hair at (0, 30, 0), face center (0, 10, 5), beard (0, -5, 0). */
	float fx[18] = { 0, 30, 0, 0, 10, 5, 0, -5, 0 };
	add_rect(&b, FFL_SHAPE_FACELINE, 0, -16, -12, 16, 32, 0, fx, 1);
	add_rect(&b, FFL_SHAPE_MASK, 0, -16, -12, 16, 32, 0.5f, NULL, 1);
	add_rect(&b, FFL_SHAPE_HAIR1, 5, -18, -6, -2, 14, -1, NULL, 1);   /* moved up by 30 */
	add_rect(&b, FFL_SHAPE_NOSE, 3, -2, -2, 2, 2, 3, NULL, 0);
	add_rect(&b, FFL_SHAPE_NOSELINE, 3, -2, -2, 2, 2, 3.2f, NULL, 1);
	add_rect(&b, FFL_SHAPE_GLASS, 0, -12, -4, 12, 4, 1, NULL, 1);
	return b;
}

static void test_res(void) {
	buf b = make_res();
	ffl_res *res;
	/* Kept for trying fflrender without a real resource. */
	FILE *f = fopen("ffltest-res.dat", "wb");
	if (f) {
		fwrite(b.d, 1, b.n, f);
		fclose(f);
	}
	CHECK(ffl_res_open_mem(&res, b.d, b.n) == FFL_OK);
	if (!res)
		return;

	ffl_tex t;
	CHECK(ffl_res_tex(res, FFL_TEX_MAKEUP, 2, &t) == FFL_OK);
	CHECK(t.width == 32 && t.height == 64 && t.format == 2);
	int ok = 1;
	for (int y = 0; y < 64; y++)
		for (int x = 0; x < 32; x++) {
			uint8_t e[4];
			fill_gradient(x, y, e);
			ok &= !memcmp(t.rgba + 4 * (y * 32 + x), e, 4);
		}
	CHECK(ok);
	ffl_tex_free(&t);
	CHECK(ffl_res_tex(res, FFL_TEX_MOLE, 1, &t) == FFL_OK);      /* stored, R8, 1D tiled */
	CHECK(t.width == 8 && t.rgba && t.rgba[0] == 255 && t.rgba[1] == 0 && t.rgba[3] == 255);
	ffl_tex_free(&t);
	CHECK(ffl_res_tex(res, FFL_TEX_EYE, 5, &t) == FFL_OK && t.rgba == NULL);   /* empty */
	CHECK(ffl_res_tex(res, FFL_TEX_EYE, 62, &t) == FFL_E_ARG);

	ffl_shape s;
	CHECK(ffl_res_shape(res, FFL_SHAPE_FACELINE, 0, &s) == FFL_OK);
	CHECK(s.nvert == 4 && s.nidx == 6 && s.uv && !s.color);
	CHECK(s.pos[0] == -16 && s.pos[1] == 32 && fabsf(s.nrm[2] - 1) < 1e-6f);
	CHECK(s.xform[4] == 10 && s.xform[7] == -5);
	ffl_shape_free(&s);

	/* A broken part: corrupt the packed bytes of the faceline. */
	ffl_res_close(res);
	b.d[ffl_be32(b.d + SHAPE_INFO(FFL_SHAPE_FACELINE, 0)) + 4] ^= 0x55;
	CHECK(ffl_res_open_mem(&res, b.d, b.n) == FFL_OK);
	CHECK(ffl_res_shape(res, FFL_SHAPE_FACELINE, 0, &s) == FFL_E_ZLIB);
	ffl_res_close(res);
	b.d[0] = 'X';
	CHECK(ffl_res_open_mem(&res, b.d, b.n) == FFL_E_FORMAT);
	free(b.d);
}

/* ---- Mii conversions ------------------------------------------------------------ */

static void test_charinfo(void) {
	mii m;
	uint8_t raw[MII_SIZE];
	ffl_charinfo ci;
	uint32_t seed = 12345;

	for (int i = 0; i < 200; i++) {
		mii_random(&m, i & 1, -1, &seed);
		mii_pack(&m, raw);
		CHECK(ffl_charinfo_from_rfl(raw, &ci) == FFL_OK);
		CHECK(ci.hair_type == m.hair_type && ci.eye_type == m.eye_type && ci.brow_y == m.brow_y);
		CHECK(ci.mouth_color == m.mouth_color && ci.mole_x == m.mole_x && ci.glass_y == m.glass_y);
		CHECK(ci.mustache_type == m.mustache && ci.mustache_scale == m.beard_scale);
		CHECK(ci.eye_scale_y == 3 && ci.brow_scale_y == 3 && ci.mouth_scale_y == 3);
	}
	m.face_tex = 3;
	mii_pack(&m, raw);
	ffl_charinfo_from_rfl(raw, &ci);
	CHECK(ci.face_line == 0 && ci.face_makeup == 9);

	/* A Wii U Mii, written by hand: eye type 33, color 4, scale 6,
	 * scale y 2, rotate 5, x 7, y 12; hair 99, color 7, flipped. */
	uint8_t r[FFL_VER3_SIZE] = { 0 }, be[FFL_VER3_SIZE];
	r[0x18] = 1 | 3 << 1;           /* female, March */
	r[0x30] = 5 << 1 | 2 << 5;      /* face 5, color 2 */
	r[0x31] = 4 | 7 << 4;           /* wrinkles 4, makeup 7 */
	r[0x32] = 99;
	r[0x33] = 7 | 1 << 3;
	uint32_t e = 33 | 4 << 6 | 6 << 9 | 2 << 13 | 5 << 16 | 7 << 21 | 12u << 25;
	for (int i = 0; i < 4; i++)
		r[0x34 + i] = e >> 8 * i;
	uint32_t br = 3u << 25;         /* brow y 3 */
	for (int i = 0; i < 4; i++)
		r[0x38 + i] = br >> 8 * i;
	r[0x46] = 1 | 4 << 1;           /* mole, scale 4 */
	CHECK(ffl_charinfo_from_ver3(r, sizeof(r), 1, &ci) == FFL_OK);
	CHECK(ci.sex == 1 && ci.face_type == 5 && ci.face_color == 2 && ci.face_line == 4 && ci.face_makeup == 7);
	CHECK(ci.hair_type == 99 && ci.hair_color == 7 && ci.hair_flip == 1);
	CHECK(ci.eye_type == 33 && ci.eye_color == 4 && ci.eye_scale == 6 && ci.eye_scale_y == 2);
	CHECK(ci.eye_rotate == 5 && ci.eye_x == 7 && ci.eye_y == 12 && ci.mole_type == 1 && ci.mole_scale == 4);
	/* The same Mii as FFL_ODB.dat keeps it. */
	memcpy(be, r, sizeof(r));
	for (int i = 0x18; i < 0x2E; i += 2)
		be[i] = r[i + 1], be[i + 1] = r[i];
	for (int i = 0x30; i < 0x48; i += 2)
		be[i] = r[i + 1], be[i + 1] = r[i];
	ffl_charinfo c2;
	CHECK(ffl_charinfo_from_ver3(be, sizeof(be), 0, &c2) == FFL_OK && !memcmp(&ci, &c2, sizeof(ci)));
	r[0x32] = 140;
	const char *field = NULL;
	CHECK(ffl_charinfo_from_ver3(r, sizeof(r), 1, &ci) == FFL_E_RANGE);
	CHECK(ffl_charinfo_check(&ci, &field) == FFL_E_RANGE && field && !strcmp(field, "hair_type"));
}

/* FFL's alpha mode keeps its color whole: the texture is only the alpha. */
static void test_modulate(void) {
	const float col[3][3] = { { .5f, .25f, 1 }, { 0, 0, 0 }, { 0, 0, 0 } }, t[4] = { .5f, 0, 0, 1 };
	float out[4];
	ffl_modulate(3, col, t, out);
	CHECK(out[0] == .5f && out[1] == .25f && out[2] == 1 && out[3] == .5f);
}

/* ---- A model and a render ------------------------------------------------------- */

static void test_model(void) {
	buf b = make_res();
	ffl_res *res;
	ffl_model m;
	ffl_charinfo ci;

	CHECK(ffl_res_open_mem(&res, b.d, b.n) == FFL_OK);
	memset(&ci, 0, sizeof(ci));
	ci.hair_type = 5, ci.nose_type = 3, ci.face_makeup = 2, ci.mustache_type = 1;
	ci.mole_type = 1, ci.glass_type = 1, ci.brow_y = 10, ci.eye_y = 12, ci.eye_x = 2;
	ci.eye_scale = 4, ci.eye_scale_y = 3, ci.brow_scale = 4, ci.brow_scale_y = 3, ci.mouth_scale_y = 3;
	ci.mouth_scale = 4, ci.mouth_y = 13, ci.mustache_scale = 4, ci.mustache_y = 10;
	ci.eye_color = 4, ci.face_color = 1, ci.hair_color = 3, ci.mole_x = 2, ci.mole_y = 20;
	int r = ffl_model_build(res, &ci, FFL_EXPR_NORMAL, 128, &m);
	CHECK(r == FFL_OK);
	if (r) {
		printf("  model: %s\n", ffl_strerror(r));
		ffl_res_close(res);
		free(b.d);
		return;
	}
	CHECK(m.part[FFL_PART_FACELINE].present && m.part[FFL_PART_HAIR].present && m.part[FFL_PART_GLASS].present);
	CHECK(!m.part[FFL_PART_CAP].present && !m.part[FFL_PART_BEARD].present);
	/* Hair moved to the face's hair position; nose to the face center. */
	CHECK(fabsf(m.part[FFL_PART_HAIR].shape.bbox[1] - 24) < 1e-4f);
	CHECK(fabsf(m.part[FFL_PART_NOSE].shape.bbox[2] - (5 + 3 * 0.4f)) < 1e-4f);
	CHECK(m.bbox[4] >= 44 - 1e-4f);
	/* The skin: the skin color under the makeup's gradient. */
	CHECK(m.faceline.width == 64 && m.faceline.height == 128 && m.faceline.rgba[3] == 255);
	/* The face texture: something drawn, and empty corners. */
	int drawn = 0;
	for (int i = 0; i < 128 * 128; i++)
		drawn += m.mask.rgba[4 * i + 3] > 0;
	CHECK(drawn > 300 && drawn < 128 * 128 / 2);
	CHECK(m.mask.rgba[3] == 0);
	/* Both eyes drawn mirrored: the face is symmetric if the Mii is. */
	int asym = 0;
	for (int y = 0; y < 128; y++)
		for (int x = 0; x < 64; x++)
			asym += abs(m.mask.rgba[4 * (y * 128 + x) + 3] - m.mask.rgba[4 * (y * 128 + 127 - x) + 3]) > 40;
	printf("  face texture: %d pixels drawn, %d differ from their mirror (the mole)\n", drawn, asym);
	CHECK(asym < 60);

	uint8_t *px = calloc(96 * 96, 4);
	CHECK(ffl_render(&m, NULL, 96, 96, px) == FFL_OK);
	int cover = 0, hair = 0;
	for (int i = 0; i < 96 * 96; i++) {
		cover += px[4 * i + 3] > 0;
		/* hair color 3 is (.486, .227, .078), lit */
		hair += px[4 * i + 3] == 255 && px[4 * i] > px[4 * i + 1] + 30 && px[4 * i + 2] < 60;
	}
	printf("  render: %d of %d pixels covered, %d hair-colored\n", cover, 96 * 96, hair);
	CHECK(cover > 96 * 96 / 6 && hair > 50);
	FILE *f = fopen("ffltest-render.raw", "wb");
	if (f) {
		fwrite(px, 4, 96 * 96, f);
		fclose(f);
	}
	ffl_view v = { 30, -10, 15, 1, 1, 0 };
	memset(px, 0, 96 * 96 * 4);
	CHECK(ffl_render(&m, &v, 96, 96, px) == FFL_OK);

	/* The skin texture is half the face, mapped from 0 to 2 across it: the
	 * makeup's gradient must come out mirrored, not clamped. */
	ffl_part *fl = &m.part[FFL_PART_FACELINE];
	for (int i = 0; i < fl->shape.nvert; i++)
		fl->shape.uv[2 * i] *= 2;
	for (int i = 0; i < FFL_PART_COUNT; i++)
		m.part[i].present &= i == FFL_PART_FACELINE;
	ffl_view face = { 0, 0, 15, 1, 1, 0 };
	memset(px, 0, 96 * 96 * 4);
	CHECK(ffl_render(&m, &face, 96, 96, px) == FFL_OK);
	int worst = 0, pairs = 0;
	for (int y = 0; y < 96; y++)
		for (int x = 0; x < 48; x++) {
			const uint8_t *a = px + 4 * (y * 96 + x), *b = px + 4 * (y * 96 + 95 - x);
			if (a[3] < 255 || b[3] < 255)
				continue;
			pairs++;
			if (abs(a[0] - b[0]) > worst)
				worst = abs(a[0] - b[0]);
		}
	printf("  skin mirrored: %d pixel pairs, red differs by %d at most\n", pairs, worst);
	CHECK(pairs > 500 && worst < 16);
	free(px);

	/* A scene: the head moved by a matrix, and a green mesh in front of its
	 * right half, sharing the depth buffer. */
	ffl_model_free(&m);
	CHECK(ffl_model_build(res, &ci, 0, 64, &m) == FFL_OK);
	px = calloc(96 * 96, 4);
	ffl_camera cam = { { 0, 10, 0 }, 200, 30 * 3.14159265f / 180, { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, 60 };
	const float moved[3][4] = { { 1, 0, 0, 10 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
	double cx[2] = { 0, 0 };
	for (int k = 0; k < 2; k++) {
		int n = 0;
		memset(px, 0, 96 * 96 * 4);
		CHECK(ffl_draw_scene(&m, k ? moved : NULL, NULL, 0, &cam, 0, 96, 96, px) == FFL_OK);
		for (int i = 0; i < 96 * 96; i++)
			if (px[4 * i + 3] == 255)
				cx[k] += i % 96, n++;
		cx[k] /= n ? n : 1;
	}
	printf("  scene: the head's middle at x %.1f, moved 10 units to %.1f\n", cx[0], cx[1]);
	CHECK(cx[1] - cx[0] > 4);
	static const float qp[12] = { 0, -20, 20, 30, -20, 20, 30, 40, 20, 0, 40, 20 };
	static const float qn[12] = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 };
	static const uint16_t qt[6] = { 0, 1, 2, 0, 2, 3 };
	ffl_mesh green = { 4, 2, qp, qn, qt, { 0, 1, 0 }, 0 };
	memset(px, 0, 96 * 96 * 4);
	CHECK(ffl_draw_scene(&m, NULL, &green, 1, &cam, 1, 96, 96, px) == FFL_OK);
	const uint8_t *right = px + 4 * (48 * 96 + 56), *left = px + 4 * (48 * 96 + 36);
	printf("  scene: right of the middle %d,%d,%d, left %d,%d,%d\n", right[0], right[1], right[2], left[0], left[1],
		left[2]);
	CHECK(right[1] > right[0] + 60 && left[0] > left[1]);
	free(px);

	for (int e = 0; e < FFL_EXPR_COUNT; e++) {
		ffl_model m2;
		r = ffl_model_build(res, &ci, e, 64, &m2);
		CHECK(r == FFL_OK);
		ffl_model_free(&m2);
	}
	ffl_model_free(&m);
	ci.hair_flip = 1;
	CHECK(ffl_model_build(res, &ci, 0, 64, &m) == FFL_OK);
	CHECK(m.part[FFL_PART_HAIR].cull == 2 && m.part[FFL_PART_HAIR].shape.bbox[3] > 0);
	ffl_model_free(&m);
	ffl_res_close(res);
	free(b.d);
}

int main(void) {
	test_detile();
	test_res();
	test_charinfo();
	test_modulate();
	test_model();
	if (failures) {
		printf("%d check(s) failed\n", failures);
		return 1;
	}
	printf("all checks passed\n");
	return 0;
}
