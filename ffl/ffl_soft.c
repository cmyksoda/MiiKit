/*
 * ffl_soft.c - drawing on the CPU: texture sampling, FFL's modulate modes,
 * the 2D compositing of the face and skin textures, and the 3D renderer.
 * CC0 1.0; see miiffl.h.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "miiffl.h"
#include "ffl_internal.h"

#define PI_F 3.14159265358979f

static float clamp01(float f) {
	return f < 0 ? 0 : f > 1 ? 1 : f;
}

/* ---- Sampling ----------------------------------------------------------------
 * Bilinear, texel centres at half steps, as the GPU samples. */

static int wrap_coord(int i, int n, int wrap) {
	if (wrap == FFL_WRAP_MIRROR) {
		int p = 2 * n;
		i %= p;
		if (i < 0)
			i += p;
		return i < n ? i : p - 1 - i;
	}
	return i < 0 ? 0 : i >= n ? n - 1 : i;
}

void ffl_sample(const ffl_tex *t, float u, float v, int wrap, float out[4]) {
	if (!t || !t->rgba || t->width <= 0 || t->height <= 0) {
		out[0] = out[1] = out[2] = out[3] = 1;
		return;
	}
	float fx = u * t->width - 0.5f, fy = v * t->height - 0.5f;
	int x0 = (int) floorf(fx), y0 = (int) floorf(fy);
	float ax = fx - x0, ay = fy - y0;
	int xs[2] = { wrap_coord(x0, t->width, wrap), wrap_coord(x0 + 1, t->width, wrap) };
	int ys[2] = { wrap_coord(y0, t->height, wrap), wrap_coord(y0 + 1, t->height, wrap) };
	float w[4] = { (1 - ax) * (1 - ay), ax * (1 - ay), (1 - ax) * ay, ax * ay };
	for (int c = 0; c < 4; c++)
		out[c] = 0;
	for (int k = 0; k < 4; k++) {
		const uint8_t *p = t->rgba + ((size_t) ys[k >> 1] * t->width + xs[k & 1]) * 4;
		for (int c = 0; c < 4; c++)
			out[c] += w[k] * p[c] * (1.0f / 255);
	}
}

/* FFL's modulate modes. col holds the R, G and B colour slots. */
void ffl_modulate(int mode, const float col[3][3], const float t[4], float out[4]) {
	switch (mode) {
	case 0:     /* a colour */
		out[0] = col[0][0], out[1] = col[0][1], out[2] = col[0][2], out[3] = 1;
		break;
	case 1:     /* the texture as is */
		out[0] = t[0], out[1] = t[1], out[2] = t[2], out[3] = t[3];
		break;
	case 2:     /* three colours mixed by the texture's channels */
		for (int c = 0; c < 3; c++)
			out[c] = col[0][c] * t[0] + col[1][c] * t[1] + col[2][c] * t[2];
		out[3] = t[3];
		break;
	case 3:     /* one colour, red as its alpha */
		out[0] = col[0][0] * t[0], out[1] = col[0][1] * t[0], out[2] = col[0][2] * t[0];
		out[3] = t[0];
		break;
	case 4:     /* one colour shaded by green, red as its alpha */
		out[0] = col[0][0] * t[1], out[1] = col[0][1] * t[1], out[2] = col[0][2] * t[1];
		out[3] = t[0];
		break;
	default:    /* 5: one colour shaded by red, opaque */
		out[0] = col[0][0] * t[0], out[1] = col[0][1] * t[0], out[2] = col[0][2] * t[0];
		out[3] = 1;
		break;
	}
	for (int c = 0; c < 4; c++)
		out[c] = clamp01(out[c]);
}

/* ---- 2D compositing ------------------------------------------------------------ */

static void blend_px(float *d, const float s[4], int blend) {
	switch (blend) {
	case FFL_BLEND_OVER:
		for (int c = 0; c < 3; c++)
			d[c] = s[c] * s[3] + d[c] * (1 - s[3]);
		if (s[3] > d[3])
			d[3] = s[3];
		break;
	case FFL_BLEND_MASK_RGB:
		/* What's already drawn keeps its place: the mustache over the
		 * mouth, the eyebrows over the eyes. */
		if (s[3] <= 0)
			return;
		for (int c = 0; c < 3; c++)
			d[c] = s[c] * (1 - d[3]) + d[c] * d[3];
		if (s[3] > d[3])
			d[3] = s[3];
		break;
	default:    /* FFL_BLEND_MASK_ALPHA */
		if (s[3] <= 0)
			return;
		d[3] = clamp01(d[3] + s[3] * s[3]);
		break;
	}
}

void ffl_canvas_quad(ffl_canvas *c, const float m[6], float x0, float ua, float ub,
	const ffl_tex *tex, int mode, const float col[3][3], int blend) {
	/* Corners on the canvas, for the pixels to visit. */
	float lx[4] = { x0, x0 + 1, x0 + 1, x0 }, ly[4] = { -0.5f, -0.5f, 0.5f, 0.5f };
	float minx = 1e30f, miny = 1e30f, maxx = -1e30f, maxy = -1e30f;
	for (int k = 0; k < 4; k++) {
		float px = m[0] * lx[k] + m[1] * ly[k] + m[2];
		float py = m[3] * lx[k] + m[4] * ly[k] + m[5];
		minx = fminf(minx, px), maxx = fmaxf(maxx, px);
		miny = fminf(miny, py), maxy = fmaxf(maxy, py);
	}
	float det = m[0] * m[4] - m[1] * m[3];
	if (fabsf(det) < 1e-9f)
		return;
	/* The inverse map: canvas pixel to the quad's own coordinates. */
	float i0 = m[4] / det, i1 = -m[1] / det, i3 = -m[3] / det, i4 = m[0] / det;
	int xa = (int) floorf(minx), xb = (int) ceilf(maxx);
	int ya = (int) floorf(miny), yb = (int) ceilf(maxy);
	if (xa < 0) xa = 0;
	if (ya < 0) ya = 0;
	if (xb > c->w) xb = c->w;
	if (yb > c->h) yb = c->h;
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float dx = x + 0.5f - m[2], dy = y + 0.5f - m[5];
			float qx = i0 * dx + i1 * dy, qy = i3 * dx + i4 * dy;
			if (qx < x0 || qx >= x0 + 1 || qy < -0.5f || qy >= 0.5f)
				continue;
			float t[4], s[4];
			ffl_sample(tex, ua * qx + ub, qy + 0.5f, FFL_WRAP_CLAMP, t);
			ffl_modulate(mode, col, t, s);
			blend_px(c->px + ((size_t) y * c->w + x) * 4, s, blend);
		}
}

void ffl_canvas_full(ffl_canvas *c, const ffl_tex *tex, int mode, const float col[3][3], int blend) {
	for (int y = 0; y < c->h; y++)
		for (int x = 0; x < c->w; x++) {
			float t[4], s[4];
			ffl_sample(tex, (x + 0.5f) / c->w, (y + 0.5f) / c->h, FFL_WRAP_CLAMP, t);
			ffl_modulate(mode, col, t, s);
			blend_px(c->px + ((size_t) y * c->w + x) * 4, s, blend);
		}
}

/* ---- 3D --------------------------------------------------------------------------
 * A plain perspective rasteriser: z-buffer, perspective-correct texture
 * coordinates, back or front faces culled as FFL culls them, opaque parts
 * first and the see-through ones blended over them. Lighting is one
 * directional light and an ambient term, near FFL's default look but not
 * its shader. */

typedef struct {
	float x, y, z, w;   /* screen x, y; depth; 1/w */
	float u, v;         /* divided by w */
	float n[3];         /* divided by w */
} svert;

typedef struct {
	int w, h;
	float *rgba;        /* premultiplied */
	float *depth;
} target;

static const float LIGHT[3] = { -0.4531539f, 0.4226183f, 0.7848858f };
#define AMBIENT 0.62f
#define DIFFUSE 0.48f

static void shade(const ffl_part *p, const svert *a, const svert *b, const svert *c,
	float l0, float l1, float l2, int see_through, target *t, int x, int y, float z) {
	float iw = l0 * a->w + l1 * b->w + l2 * c->w;
	float u = (l0 * a->u + l1 * b->u + l2 * c->u) / iw;
	float v = (l0 * a->v + l1 * b->v + l2 * c->v) / iw;
	float n[3];
	for (int k = 0; k < 3; k++)
		n[k] = (l0 * a->n[k] + l1 * b->n[k] + l2 * c->n[k]) / iw;
	float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
	float d = nl > 1e-6f ? (n[0] * LIGHT[0] + n[1] * LIGHT[1] + n[2] * LIGHT[2]) / nl : 1;
	float light = AMBIENT + DIFFUSE * (d > 0 ? d : 0);

	float tx[4] = { 1, 1, 1, 1 }, s[4];
	/* Mirrored, as FFL samples: the skin and glass textures are half of
	 * the face, mapped from 0 to 2 across it. */
	if (p->tex)
		ffl_sample(p->tex, u, v, FFL_WRAP_MIRROR, tx);
	ffl_modulate(p->mode, (const float (*)[3]) p->color, tx, s);
	size_t i = (size_t) y * t->w + x;
	float *o = t->rgba + 4 * i;
	if (!see_through) {
		for (int k = 0; k < 3; k++)
			o[k] = clamp01(s[k] * light);
		o[3] = 1;
		t->depth[i] = z;
		return;
	}
	if (s[3] <= 0)
		return;
	for (int k = 0; k < 3; k++)
		o[k] = clamp01(s[k] * light) * s[3] + o[k] * (1 - s[3]);
	o[3] = s[3] + o[3] * (1 - s[3]);
}

static void draw_tri(const ffl_part *p, svert *a, svert *b, svert *c, int see_through, target *t) {
	float area = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
	if (fabsf(area) < 1e-12f)
		return;
	/* Screen y runs down, so a triangle counter-clockwise on screen as
	 * GL sees it (y up) has a negative area here. */
	int front = area < 0;
	if ((p->cull == 1 && !front) || (p->cull == 2 && front))
		return;
	int xa = (int) floorf(fminf(a->x, fminf(b->x, c->x)));
	int xb = (int) ceilf(fmaxf(a->x, fmaxf(b->x, c->x)));
	int ya = (int) floorf(fminf(a->y, fminf(b->y, c->y)));
	int yb = (int) ceilf(fmaxf(a->y, fmaxf(b->y, c->y)));
	if (xa < 0) xa = 0;
	if (ya < 0) ya = 0;
	if (xb > t->w) xb = t->w;
	if (yb > t->h) yb = t->h;
	float inv = 1 / area;
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float px = x + 0.5f, py = y + 0.5f;
			float w0 = ((b->x - px) * (c->y - py) - (b->y - py) * (c->x - px)) * inv;
			float w1 = ((c->x - px) * (a->y - py) - (c->y - py) * (a->x - px)) * inv;
			float w2 = 1 - w0 - w1;
			if (w0 < 0 || w1 < 0 || w2 < 0)
				continue;
			float z = w0 * a->z + w1 * b->z + w2 * c->z;
			size_t i = (size_t) y * t->w + x;
			if (z < 0 || z > 1)
				continue;
			/* See-through parts lie on the face: let them win ties. */
			if (see_through ? z > t->depth[i] + 1e-4f : z >= t->depth[i])
				continue;
			shade(p, a, b, c, w0, w1, w2, see_through, t, x, y, z);
		}
}

static void mat_rot(float m[9], float yaw, float pitch) {
	float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
	/* pitch about x after yaw about y */
	m[0] = cy, m[1] = 0, m[2] = sy;
	m[3] = sp * sy, m[4] = cp, m[5] = -sp * cy;
	m[6] = -cp * sy, m[7] = sp, m[8] = cp * cy;
}

int ffl_render(const ffl_model *model, const ffl_view *view, int w, int h, uint8_t *rgba) {
	ffl_view def = { 0, 0, 15, 1, 0 };
	target t;
	const float *bb;
	float bust[6];

	if (!model || !rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096)
		return FFL_E_ARG;
	if (!view)
		view = &def;
	float fovy = (view->fovy > 0 ? view->fovy : 15) * PI_F / 180;
	float zoom = view->zoom > 0 ? view->zoom : 1;

	/* What to frame: the head with its hair, or the face alone. */
	bb = model->bbox;
	if (view->bust && model->part[FFL_PART_FACELINE].present) {
		memcpy(bust, model->part[FFL_PART_FACELINE].shape.bbox, sizeof(bust));
		bb = bust;
	}
	float ctr[3] = { (bb[0] + bb[3]) / 2, (bb[1] + bb[4]) / 2, (bb[2] + bb[5]) / 2 };
	float ext[3] = { bb[3] - bb[0], bb[4] - bb[1], bb[5] - bb[2] };
	float aspect = (float) w / h;
	float half = fmaxf(ext[1] / 2, ext[0] / 2 / aspect) * 1.08f / zoom;
	float radius = sqrtf(ext[0] * ext[0] + ext[1] * ext[1] + ext[2] * ext[2]) / 2;
	if (half <= 0 || radius <= 0)
		return FFL_E_ARG;
	float dist = half / tanf(fovy / 2) + ext[2] / 2;
	float znear = fmaxf(dist - radius * 1.5f, dist * 0.05f), zfar = dist + radius * 1.5f;
	float f = 1 / tanf(fovy / 2);
	float rot[9];
	mat_rot(rot, view->yaw * PI_F / 180, view->pitch * PI_F / 180);

	t.w = w * 2;
	t.h = h * 2;
	t.rgba = calloc((size_t) t.w * t.h, 4 * sizeof(float));
	t.depth = malloc((size_t) t.w * t.h * sizeof(float));
	if (!t.rgba || !t.depth) {
		free(t.rgba);
		free(t.depth);
		return FFL_E_MEM;
	}
	for (size_t i = 0; i < (size_t) t.w * t.h; i++)
		t.depth[i] = 1;

	for (int pass = 0; pass < 2; pass++)
		for (int pi = 0; pi < FFL_PART_COUNT; pi++) {
			const ffl_part *p = &model->part[pi];
			int see_through = pi >= FFL_PART_MASK;
			if (!p->present || see_through != pass || p->shape.nvert == 0)
				continue;
			const ffl_shape *s = &p->shape;
			svert *sv = malloc(sizeof(svert) * s->nvert);
			if (!sv) {
				free(t.rgba);
				free(t.depth);
				return FFL_E_MEM;
			}
			for (int v = 0; v < s->nvert; v++) {
				float q[3] = { s->pos[3 * v] - ctr[0], s->pos[3 * v + 1] - ctr[1], s->pos[3 * v + 2] - ctr[2] };
				float r[3], n[3];
				for (int k = 0; k < 3; k++) {
					r[k] = rot[3 * k] * q[0] + rot[3 * k + 1] * q[1] + rot[3 * k + 2] * q[2];
					n[k] = rot[3 * k] * s->nrm[3 * v] + rot[3 * k + 1] * s->nrm[3 * v + 1] + rot[3 * k + 2] * s->nrm[3 * v + 2];
				}
				float ze = dist - r[2];              /* distance in front of the eye */
				if (ze < 1e-3f)
					ze = 1e-3f;
				float iw = 1 / ze;
				sv[v].x = (r[0] * f / aspect * iw + 1) * 0.5f * t.w;
				sv[v].y = (1 - r[1] * f * iw) * 0.5f * t.h;
				sv[v].z = (zfar * (ze - znear)) / (ze * (zfar - znear));
				sv[v].w = iw;
				sv[v].u = (s->uv ? s->uv[2 * v] : 0) * iw;
				sv[v].v = (s->uv ? s->uv[2 * v + 1] : 0) * iw;
				for (int k = 0; k < 3; k++)
					sv[v].n[k] = n[k] * iw;
			}
			for (int i = 0; i + 2 < s->nidx; i += 3)
				draw_tri(p, &sv[s->idx[i]], &sv[s->idx[i + 1]], &sv[s->idx[i + 2]], see_through, &t);
			free(sv);
		}

	/* 2x2 down to the picture, over what's already there. */
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			float acc[4] = { 0, 0, 0, 0 };
			for (int k = 0; k < 4; k++) {
				const float *s = t.rgba + (((size_t) (2 * y + (k >> 1)) * t.w) + 2 * x + (k & 1)) * 4;
				/* Stored premultiplied (opaque pixels have alpha 1). */
				for (int c = 0; c < 3; c++)
					acc[c] += s[c];
				acc[3] += s[3];
			}
			uint8_t *o = rgba + ((size_t) y * w + x) * 4;
			float a = acc[3] / 4;
			if (a <= 0)
				continue;
			float da = o[3] / 255.0f;
			float oa = a + da * (1 - a);
			for (int c = 0; c < 3; c++) {
				float col = acc[c] / 4 + (o[c] / 255.0f) * da * (1 - a);
				o[c] = (uint8_t) lrintf(clamp01(col / oa) * 255);
			}
			o[3] = (uint8_t) lrintf(clamp01(oa) * 255);
		}
	free(t.rgba);
	free(t.depth);
	return FFL_OK;
}
