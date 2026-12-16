/*
 * fflrender.c - draw a Mii from your own Wii U's FFLResHigh.dat, on a PC.
 * CC0 1.0; see ../miiffl.h.
 *
 *   fflrender FFLResHigh.dat mii-file out.png [size] [expression] [yaw]
 *   fflrender FFLResHigh.dat --tex TYPE INDEX out.png
 *   fflrender FFLResHigh.dat --face mii-file out.png   (face texture only)
 *   fflrender FFLResHigh.dat --bust maleBody.brres mii-file out.png [size] [expression] [fast]
 *
 * mii-file: 74 bytes for a Wii Mii (.mii, .rcd's records, mii_pack's), or
 * 0x5C bytes or more for a Wii U / 3DS Mii (.ffsd, .cfsd, .3dsmii, little-
 * endian). Add --be before it for a record taken straight from the Wii U's
 * FFL_ODB.dat. TYPE: beard cap eye eyebrow faceline makeup glass mole mouth
 * mustache noseline. --tex is for checking that textures come out right.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "fflbust.h"

static int write_png(const char *path, int w, int h, const uint8_t *rgba) {
	size_t rawn = (size_t) h * (w * 4 + 1);
	uint8_t *raw = malloc(rawn);
	uLongf zn = compressBound(rawn);
	uint8_t *z = malloc(zn);
	FILE *f = fopen(path, "wb");
	if (!raw || !z || !f) {
		free(raw);
		free(z);
		if (f)
			fclose(f);
		return -1;
	}
	for (int y = 0; y < h; y++) {
		raw[y * (w * 4 + 1)] = 0;
		memcpy(raw + y * (w * 4 + 1) + 1, rgba + (size_t) y * w * 4, w * 4);
	}
	compress2(z, &zn, raw, rawn, 9);
	uint8_t ihdr[13] = { w >> 24, w >> 16, w >> 8, w, h >> 24, h >> 16, h >> 8, h, 8, 6, 0, 0, 0 };
	struct { const char *t; const uint8_t *d; uint32_t n; } ch[3] = {
		{ "IHDR", ihdr, 13 }, { "IDAT", z, (uint32_t) zn }, { "IEND", NULL, 0 } };
	fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
	for (int i = 0; i < 3; i++) {
		uint8_t len[4] = { ch[i].n >> 24, ch[i].n >> 16, ch[i].n >> 8, ch[i].n };
		uLong crc = crc32(0, (const Bytef *) ch[i].t, 4);
		if (ch[i].n)
			crc = crc32(crc, ch[i].d, ch[i].n);
		uint8_t c[4] = { crc >> 24, crc >> 16, crc >> 8, crc };
		fwrite(len, 1, 4, f);
		fwrite(ch[i].t, 1, 4, f);
		if (ch[i].n)
			fwrite(ch[i].d, 1, ch[i].n, f);
		fwrite(c, 1, 4, f);
	}
	free(raw);
	free(z);
	return fclose(f) ? -1 : 0;
}

static int load_mii(const char *path, int big_endian, ffl_charinfo *ci) {
	uint8_t buf[0x100];
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return -1;
	}
	size_t n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	int r;
	if (n == 74 && !big_endian)
		r = ffl_charinfo_from_rfl(buf, ci);
	else if (n >= FFL_VER3_SIZE)
		r = ffl_charinfo_from_ver3(buf, n, !big_endian, ci);
	else {
		fprintf(stderr, "%s: %zu bytes, not a Mii this knows\n", path, n);
		return -1;
	}
	if (r) {
		const char *field = "?";
		ffl_charinfo_check(ci, &field);
		fprintf(stderr, "%s: %s (%s)\n", path, ffl_strerror(r), field);
		return -1;
	}
	return 0;
}

int main(int argc, char **argv) {
	static const char *types[FFL_TEX_COUNT] = { "beard", "cap", "eye", "eyebrow", "faceline", "makeup",
		"glass", "mole", "mouth", "mustache", "noseline" };
	ffl_res *res;
	int r;

	if (argc < 4) {
		fprintf(stderr, "usage: %s FFLResHigh.dat [--be] mii-file out.png [size] [expression] [yaw]\n"
			"       %s FFLResHigh.dat --tex TYPE INDEX out.png\n"
			"       %s FFLResHigh.dat --face [--be] mii-file out.png\n"
			"       %s FFLResHigh.dat --bust body.brres [--be] mii-file out.png [size] [expression] [fast]\n",
			argv[0], argv[0], argv[0], argv[0]);
		return 2;
	}
	if ((r = ffl_res_open_file(&res, argv[1]))) {
		fprintf(stderr, "%s: %s\n", argv[1], ffl_strerror(r));
		return 1;
	}
	if (!strcmp(argv[2], "--tex")) {
		if (argc < 6)
			return 2;
		int t = -1;
		for (int i = 0; i < FFL_TEX_COUNT; i++)
			if (!strcmp(argv[3], types[i]))
				t = i;
		ffl_tex tex;
		if (t < 0 || (r = ffl_res_tex(res, t, atoi(argv[4]), &tex))) {
			fprintf(stderr, "%s %s: %s\n", argv[3], argv[4], t < 0 ? "no such type" : ffl_strerror(r));
			return 1;
		}
		if (!tex.rgba) {
			fprintf(stderr, "%s %s is empty\n", argv[3], argv[4]);
			return 1;
		}
		printf("%dx%d, format %d\n", tex.width, tex.height, tex.format);
		r = write_png(argv[5], tex.width, tex.height, tex.rgba);
		ffl_tex_free(&tex);
		ffl_res_close(res);
		return r ? 1 : 0;
	}

	int a = 2, face_only = 0, be = 0;
	const char *body_path = NULL;
	if (!strcmp(argv[a], "--face"))
		face_only = 1, a++;
	else if (!strcmp(argv[a], "--bust") && argc > a + 1)
		body_path = argv[a + 1], a += 2;
	if (a < argc && !strcmp(argv[a], "--be"))
		be = 1, a++;
	if (argc < a + 2)
		return 2;
	ffl_charinfo ci;
	if (load_mii(argv[a], be, &ci))
		return 1;
	const char *out = argv[a + 1];
	int size = argc > a + 2 ? atoi(argv[a + 2]) : 512;
	int expr = argc > a + 3 ? atoi(argv[a + 3]) : 0;
	float yaw = argc > a + 4 ? (float) atof(argv[a + 4]) : 0;   /* with --bust: fast */
	if (size < 16 || size > 4096 || expr < 0 || expr >= FFL_EXPR_COUNT)
		return 2;

	ffl_model m;
	if ((r = ffl_model_build(res, &ci, expr, 512, &m))) {
		fprintf(stderr, "building the Mii: %s\n", ffl_strerror(r));
		return 1;
	}
	if (face_only) {
		r = write_png(out, m.mask.width, m.mask.height, m.mask.rgba);
	} else if (body_path) {
		mii_body body;
		uint8_t *px = calloc((size_t) size * size, 4);
		if (mii_body_load(&body, body_path) != MII_OK) {
			fprintf(stderr, "%s: not a body this reads\n", body_path);
			return 1;
		}
		r = px ? ffl_render_bust(&m, &body, NULL, yaw != 0, size, size, px) : FFL_E_MEM;
		if (!r)
			r = write_png(out, size, size, px);
		free(px);
		mii_body_free(&body);
	} else {
		uint8_t *px = calloc((size_t) size * size, 4);
		ffl_view v = { yaw, 0, 15, 1, 0, 0 };
		r = px ? ffl_render(&m, &v, size, size, px) : FFL_E_MEM;
		if (!r)
			r = write_png(out, size, size, px);
		free(px);
	}
	ffl_model_free(&m);
	ffl_res_close(res);
	if (r) {
		fprintf(stderr, "%s: couldn't write it\n", out);
		return 1;
	}
	return 0;
}
