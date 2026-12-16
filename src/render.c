#include "render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "logo_data.h"

#define PI 3.14159265358979f
#define TAU (2.0f * PI)

#define PARTICLES 260
#define INTRO_END 2.1

/* Design sizes, in pixels of a 1920x1080 screen. */
#define LOGO_WIDTH 172.0f
#define OUTER_RADIUS 134.0f
#define INNER_RADIUS 119.0f
#define GLOW_RADIUS 390.0f
#define BAR_OFFSET 196.0f
#define BAR_WIDTH 240.0f
#define FIELD_OFFSET 178.0f
#define FIELD_WIDTH 320.0f
#define FIELD_HEIGHT 48.0f

typedef struct {
        uint8_t r, g, b;
} rgb_t;

static const rgb_t BLUE = { 0x2d, 0x85, 0xc6 };
static const rgb_t CYAN = { 0x04, 0xba, 0xcc };
static const rgb_t WHITE = { 0xff, 0xff, 0xff };
static const rgb_t AMBER = { 0xff, 0xb8, 0x3d };

/* One antialiased pixel of an orbit, with its polar angle precomputed. */
typedef struct {
        int16_t  dx, dy;
        uint16_t angle; /* full turn = 65536 */
        uint8_t  coverage;
} orbit_pixel_t;

typedef struct {
        orbit_pixel_t *pixels;
        int            count;
        float          radius, half_width;
} orbit_t;

typedef struct {
        float sx, sy, tx, ty;
        float delay, duration, wave, size;
        rgb_t color;
} particle_t;

struct scene {
        int        width, height;
        int        cx, cy;
        float      unit;

        uint8_t   *logo;        /* coverage mask */
        int        logo_x, logo_y, logo_w, logo_h;

        uint32_t  *glow;        /* prerendered background around the logo */
        rect_t     glow_rect;

        orbit_t    outer, inner;
        particle_t particles[PARTICLES];
};

/* ------------------------------------------------------------------ math -- */

static inline float
clampf (float v, float lo, float hi)
{
        return v < lo ? lo : v > hi ? hi : v;
}

static inline float
smooth (float from, float to, float v)
{
        float t = clampf ((v - from) / (to - from), 0.0f, 1.0f);

        return t * t * (3.0f - 2.0f * t);
}

static inline rgb_t
mix (rgb_t a, rgb_t b, float t)
{
        int k = (int) (clampf (t, 0.0f, 1.0f) * 256.0f);

        return (rgb_t) {
                a.r + (((b.r - a.r) * k) >> 8),
                a.g + (((b.g - a.g) * k) >> 8),
                a.b + (((b.b - a.b) * k) >> 8),
        };
}

/* Blend over an opaque pixel; alpha is 0..255. */
static inline void
blend (uint32_t *dst, rgb_t c, unsigned alpha)
{
        uint32_t d = *dst;
        unsigned a = alpha + (alpha >> 7), na = 256 - a;
        uint32_t rb = (((d & 0x00ff00ff) * na + (((uint32_t) c.r << 16) | c.b) * a) >> 8) & 0x00ff00ff;
        uint32_t g = (((d & 0x0000ff00) * na + ((uint32_t) c.g << 8) * a) >> 8) & 0x0000ff00;

        *dst = 0xff000000 | rb | g;
}

/* Deterministic pseudo random numbers: every boot looks the same. */
static float
frand (uint32_t *state)
{
        *state ^= *state << 13;
        *state ^= *state >> 17;
        *state ^= *state << 5;
        return (*state >> 8) / 16777216.0f;
}

rect_t
rect_union (rect_t a, rect_t b)
{
        if (a.width <= 0 || a.height <= 0)
                return b;
        if (b.width <= 0 || b.height <= 0)
                return a;

        int x0 = a.x < b.x ? a.x : b.x;
        int y0 = a.y < b.y ? a.y : b.y;
        int x1 = a.x + a.width > b.x + b.width ? a.x + a.width : b.x + b.width;
        int y1 = a.y + a.height > b.y + b.height ? a.y + a.height : b.y + b.height;

        return (rect_t) { x0, y0, x1 - x0, y1 - y0 };
}

rect_t
rect_clip (rect_t r, int width, int height)
{
        int x0 = r.x > 0 ? r.x : 0;
        int y0 = r.y > 0 ? r.y : 0;
        int x1 = r.x + r.width < width ? r.x + r.width : width;
        int y1 = r.y + r.height < height ? r.y + r.height : height;

        if (x1 <= x0 || y1 <= y0)
                return (rect_t) { 0, 0, 0, 0 };

        return (rect_t) { x0, y0, x1 - x0, y1 - y0 };
}

/* ------------------------------------------------------------------ logo -- */

#define SUBROWS 8
#define CURVE_STEPS 20

typedef struct {
        float x0, y0, x1, y1;
} edge_t;

typedef struct {
        float x;
        int   dir;
} hit_t;

static int
compare_hits (const void *a, const void *b)
{
        float d = ((const hit_t *) a)->x - ((const hit_t *) b)->x;

        return d < 0 ? -1 : d > 0;
}

/* Point `step` of CURVE_STEPS along a cubic; axis 0 is x, 1 is y. */
static inline float
curve_at (const float *p, int step, int axis)
{
        float t = (float) step / CURVE_STEPS, m = 1 - t;

        return m * m * m * p[axis] + 3 * m * m * t * p[2 + axis] +
               3 * m * t * t * p[4 + axis] + t * t * t * p[6 + axis];
}

/* Accumulate the horizontal coverage of [from, to) over one subrow. */
static void
add_span (float *row, int width, float from, float to)
{
        from = clampf (from, 0, width);
        to = clampf (to, 0, width);
        if (to <= from)
                return;

        int first = (int) from, last = (int) to;
        float weight = 1.0f / SUBROWS;

        if (first == last) {
                row[first] += (to - from) * weight;
                return;
        }

        row[first] += (first + 1 - from) * weight;
        for (int x = first + 1; x < last; x++)
                row[x] += weight;
        if (last < width)
                row[last] += (to - last) * weight;
}

/* Scanline fill of the Bezier outlines, done once per screen. */
static bool
rasterize_logo (uint8_t *mask, int width, int height, float scale)
{
        int total = 0, first = 0;

        for (int s = 0; s < LOGO_SHAPES; s++)
                total += logo_shape_segments[s];

        edge_t *edges = malloc (sizeof(*edges) * total * CURVE_STEPS);
        hit_t *hits = malloc (sizeof(*hits) * total * CURVE_STEPS);
        float *row = malloc (sizeof(*row) * width);

        if (!edges || !hits || !row) {
                free (edges);
                free (hits);
                free (row);
                return false;
        }

        for (int s = 0; s < LOGO_SHAPES; s++) {
                int n_edges = 0;

                for (int i = 0; i < logo_shape_segments[s]; i++) {
                        const float *p = logo_segments[first + i];

                        /* Each edge computes both ends on its own: carrying the
                         * previous point across iterations was miscompiled by
                         * the GCC 13 vectorizer. */
                        for (int k = 0; k < CURVE_STEPS; k++)
                                edges[n_edges++] = (edge_t) {
                                        curve_at (p, k, 0) * scale, curve_at (p, k, 1) * scale,
                                        curve_at (p, k + 1, 0) * scale, curve_at (p, k + 1, 1) * scale,
                                };
                }
                first += logo_shape_segments[s];

                for (int y = 0; y < height; y++) {
                        memset (row, 0, sizeof(*row) * width);
                        for (int sub = 0; sub < SUBROWS; sub++) {
                                float sy = y + (sub + 0.5f) / SUBROWS;
                                int n_hits = 0, winding = 0;

                                for (int e = 0; e < n_edges; e++) {
                                        edge_t g = edges[e];

                                        if ((g.y0 <= sy) == (g.y1 <= sy))
                                                continue;
                                        hits[n_hits++] = (hit_t) {
                                                g.x0 + (sy - g.y0) * (g.x1 - g.x0) / (g.y1 - g.y0),
                                                g.y1 > g.y0 ? 1 : -1,
                                        };
                                }
                                qsort (hits, n_hits, sizeof(*hits), compare_hits);
                                for (int h = 0; h + 1 < n_hits; h++) {
                                        winding += hits[h].dir;
                                        if (winding != 0)
                                                add_span (row, width, hits[h].x, hits[h + 1].x);
                                }
                        }
                        for (int x = 0; x < width; x++) {
                                int v = mask[y * width + x] + (int) (clampf (row[x], 0, 1) * 255.0f + 0.5f);

                                mask[y * width + x] = v > 255 ? 255 : v;
                        }
                }
        }

        free (edges);
        free (hits);
        free (row);
        return true;
}

/* Diagonal blue -> cyan gradient of the brand. */
static rgb_t
logo_color (const scene_t *s, float x, float y)
{
        return mix (BLUE, CYAN, ((x - s->logo_x) + (y - s->logo_y)) / (float) (s->logo_w + s->logo_h));
}

/* ----------------------------------------------------------------- setup -- */

static bool
orbit_init (orbit_t *orbit, float radius, float half_width)
{
        int reach = (int) (radius + half_width) + 2;
        int cap = (int) (TAU * radius * (2 * half_width + 3)) + 64;

        orbit->radius = radius;
        orbit->half_width = half_width;
        orbit->pixels = malloc (sizeof(*orbit->pixels) * cap);
        if (!orbit->pixels)
                return false;

        for (int dy = -reach; dy <= reach; dy++) {
                for (int dx = -reach; dx <= reach; dx++) {
                        float d = hypotf (dx + 0.5f, dy + 0.5f);
                        float cov = clampf (half_width + 0.5f - fabsf (d - radius), 0, 1);

                        if (cov <= 0 || orbit->count >= cap)
                                continue;

                        float a = atan2f (dy + 0.5f, dx + 0.5f);

                        if (a < 0)
                                a += TAU;
                        orbit->pixels[orbit->count++] = (orbit_pixel_t) {
                                dx, dy, (uint16_t) (a / TAU * 65535.0f), (uint8_t) (cov * 255),
                        };
                }
        }
        return true;
}

static bool
glow_init (scene_t *s)
{
        int r = (int) (GLOW_RADIUS * s->unit);

        s->glow_rect = rect_clip ((rect_t) { s->cx - r, s->cy - r, 2 * r, 2 * r }, s->width, s->height);
        s->glow = malloc (sizeof(uint32_t) * s->glow_rect.width * s->glow_rect.height);
        if (!s->glow)
                return false;

        uint32_t seed = 0x9e3779b9;

        for (int y = 0; y < s->glow_rect.height; y++) {
                for (int x = 0; x < s->glow_rect.width; x++) {
                        float dx = s->glow_rect.x + x - s->cx, dy = s->glow_rect.y + y - s->cy;
                        float k = 1.0f - (dx * dx + dy * dy) / ((float) r * r);

                        k = k > 0 ? k * k * k : 0;

                        /* dithering avoids visible bands in the dark gradient */
                        float noise = frand (&seed) - 0.5f;
                        int red = (int) (clampf (7.0f * k + noise * (k > 0), 0, 255) + 0.5f);
                        int green = (int) (clampf (27.0f * k + noise * (k > 0), 0, 255) + 0.5f);
                        int blue = (int) (clampf (44.0f * k + noise * (k > 0), 0, 255) + 0.5f);

                        s->glow[y * s->glow_rect.width + x] =
                                0xff000000 | (red << 16) | (green << 8) | blue;
                }
        }
        return true;
}

/* Particles fly in from both sides and land on random points of the logo. */
static void
particles_init (scene_t *s)
{
        uint32_t seed = 0x2b16b00b;
        float u = s->unit;

        for (int i = 0; i < PARTICLES; i++) {
                particle_t *p = &s->particles[i];
                int x = 0, y = 0;

                for (int tries = 0; tries < 200; tries++) {
                        x = (int) (frand (&seed) * s->logo_w);
                        y = (int) (frand (&seed) * s->logo_h);
                        if (s->logo[y * s->logo_w + x] > 200)
                                break;
                }
                p->tx = s->logo_x + x;
                p->ty = s->logo_y + y;

                float side = i % 2 ? 1.0f : -1.0f;

                p->sx = s->cx + side * (240 + 300 * frand (&seed)) * u;
                p->sy = s->cy + (-side * 46 + (frand (&seed) - 0.5f) * 90) * u;
                p->delay = 0.5f * frand (&seed);
                p->duration = 0.75f + 0.35f * frand (&seed);
                p->wave = side * (30 + 34 * frand (&seed)) * u;
                p->size = (1.6f + 4.6f * frand (&seed) * frand (&seed)) * u;
                p->color = mix (BLUE, CYAN, (x + y) / (float) (s->logo_w + s->logo_h));
        }
}

scene_t *
scene_new (int width, int height)
{
        scene_t *s = calloc (1, sizeof(*s));

        if (!s || width <= 0 || height <= 0) {
                free (s);
                return NULL;
        }

        s->width = width;
        s->height = height;
        /* the floor keeps the logo readable on 768p and smaller panels */
        s->unit = clampf (fminf (height / 1080.0f, width / 1280.0f), 0.8f, 3.0f);
        s->cx = width / 2;
        s->cy = (int) (height * 0.46f);
        s->logo_w = (int) (LOGO_WIDTH * s->unit);
        s->logo_h = (int) (s->logo_w * LOGO_ASPECT) + 1;
        s->logo_x = s->cx - s->logo_w / 2;
        s->logo_y = s->cy - s->logo_h / 2;
        s->logo = calloc (s->logo_w, s->logo_h);

        if (!s->logo ||
            !rasterize_logo (s->logo, s->logo_w, s->logo_h, s->logo_w) ||
            !glow_init (s) ||
            !orbit_init (&s->outer, OUTER_RADIUS * s->unit, 1.6f * s->unit) ||
            !orbit_init (&s->inner, INNER_RADIUS * s->unit, 1.0f * s->unit)) {
                scene_free (s);
                return NULL;
        }

        particles_init (s);
        return s;
}

void
scene_free (scene_t *s)
{
        if (!s)
                return;

        free (s->logo);
        free (s->glow);
        free (s->outer.pixels);
        free (s->inner.pixels);
        free (s);
}

/* ---------------------------------------------------------------- layout -- */

float
scene_unit (const scene_t *s)
{
        return s->unit;
}

rect_t
scene_field (const scene_t *s)
{
        int w = (int) (FIELD_WIDTH * s->unit), h = (int) (FIELD_HEIGHT * s->unit);

        return (rect_t) { s->cx - w / 2, s->cy + (int) (FIELD_OFFSET * s->unit) - h / 2, w, h };
}

int
scene_prompt_y (const scene_t *s)
{
        rect_t f = scene_field (s);

        return f.y + f.height + (int) (16 * s->unit);
}

int
scene_percent_y (const scene_t *s)
{
        return s->cy + (int) ((BAR_OFFSET + 18) * s->unit);
}

int
scene_message_y (const scene_t *s)
{
        int y = (int) (s->height * 0.76f);
        int min = s->cy + (int) ((BAR_OFFSET + 60) * s->unit);

        return y > min ? y : min;
}

/* --------------------------------------------------------------- drawing -- */

static void
put (rect_t area, uint32_t *pixels, int x, int y, rgb_t color, float alpha)
{
        x -= area.x;
        y -= area.y;
        if (x < 0 || y < 0 || x >= area.width || y >= area.height || alpha <= 0)
                return;

        blend (&pixels[y * area.width + x], color, (unsigned) (clampf (alpha, 0, 1) * 255));
}

/* Rounded rectangle; a circle is the case radius == half of both sides. */
static void
draw_round_rect (rect_t area, uint32_t *pixels,
                 float x, float y, float w, float h, float radius,
                 rgb_t color, float alpha, float stroke)
{
        int x0 = (int) floorf (x) - 1, x1 = (int) ceilf (x + w) + 1;
        int y0 = (int) floorf (y) - 1, y1 = (int) ceilf (y + h) + 1;
        float cx = x + w / 2, cy = y + h / 2;
        float ix = w / 2 - radius, iy = h / 2 - radius;

        if (x1 < area.x || y1 < area.y || x0 > area.x + area.width || y0 > area.y + area.height)
                return;

        for (int py = y0; py < y1; py++) {
                for (int px = x0; px < x1; px++) {
                        float dx = fabsf (px + 0.5f - cx) - ix, dy = fabsf (py + 0.5f - cy) - iy;
                        float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0;
                        float inside = fminf (fmaxf (dx, dy), 0);
                        float dist = sqrtf (ox * ox + oy * oy) + inside - radius;
                        float cov = clampf (0.5f - dist, 0, 1);

                        if (stroke > 0)
                                cov *= clampf (dist + stroke + 0.5f, 0, 1);
                        put (area, pixels, px, py, color, cov * alpha);
                }
        }
}

static void
draw_disc (rect_t area, uint32_t *pixels, float x, float y, float r, rgb_t color, float alpha)
{
        draw_round_rect (area, pixels, x - r, y - r, 2 * r, 2 * r, r, color, alpha, 0);
}

static void
draw_background (const scene_t *s, rect_t area, uint32_t *pixels)
{
        rect_t g = s->glow_rect;

        for (int y = 0; y < area.height; y++) {
                uint32_t *row = pixels + (size_t) y * area.width;
                int sy = area.y + y;

                for (int x = 0; x < area.width; x++)
                        row[x] = 0xff000000;

                if (sy < g.y || sy >= g.y + g.height)
                        continue;

                int from = area.x > g.x ? area.x : g.x;
                int to = area.x + area.width < g.x + g.width ? area.x + area.width : g.x + g.width;

                if (to > from)
                        memcpy (row + (from - area.x),
                                s->glow + (size_t) (sy - g.y) * g.width + (from - g.x),
                                (size_t) (to - from) * sizeof(uint32_t));
        }
}

static void
particle_position (const particle_t *p, double time, float *x, float *y, float *t)
{
        float k = clampf ((float) (time - p->delay) / p->duration, 0, 1);
        float e = 1 - (1 - k) * (1 - k) * (1 - k);

        *x = p->sx + (p->tx - p->sx) * e;
        *y = p->sy + (p->ty - p->sy) * e + sinf (e * PI) * p->wave;
        *t = k;
}

static void
draw_particles (const scene_t *s, const frame_t *f, rect_t area, uint32_t *pixels)
{
        float fade = 1.0f - smooth (1.35f, 1.9f, (float) f->time);

        if (fade <= 0)
                return;

        for (int i = 0; i < PARTICLES; i++) {
                const particle_t *p = &s->particles[i];
                float x, y, t;

                particle_position (p, f->time, &x, &y, &t);
                if (t <= 0)
                        continue;

                float size = p->size + (2.0f * s->unit - p->size) * smooth (0.7f, 1.0f, t);
                float alpha = fade * smooth (0.0f, 0.25f, t) * (0.55f + 0.45f * (p->size / (6.2f * s->unit)));

                draw_disc (area, pixels, x, y, size, mix (WHITE, p->color, smooth (0.35f, 0.9f, t)), alpha);
        }
}

static void
draw_logo (const scene_t *s, const frame_t *f, float opacity, rect_t area, uint32_t *pixels)
{
        rect_t r = rect_clip ((rect_t) { s->logo_x - area.x, s->logo_y - area.y, s->logo_w, s->logo_h },
                              area.width, area.height);

        if (opacity <= 0 || r.width == 0)
                return;

        /* A band of light crosses the logo every few seconds. */
        float span = (float) (s->logo_w + s->logo_h);
        float cycle = fmodf ((float) f->time + 0.9f, 3.6f) / 1.1f;
        float shine = -0.3f * span + cycle * 1.6f * span;
        float band = 0.16f * span;
        bool glint = !f->settled && f->time > 2.0 && cycle < 1.0f;
        int alpha = (int) (opacity * 256);

        for (int y = r.y; y < r.y + r.height; y++) {
                int ly = y + area.y - s->logo_y;

                for (int x = r.x; x < r.x + r.width; x++) {
                        int lx = x + area.x - s->logo_x;
                        unsigned cov = s->logo[ly * s->logo_w + lx];

                        if (!cov)
                                continue;

                        rgb_t c = logo_color (s, (float) (lx + s->logo_x), (float) (ly + s->logo_y));

                        if (glint) {
                                float d = fabsf (lx + ly - shine) / band;

                                if (d < 1)
                                        c = mix (c, WHITE, 0.55f * (1 - d) * (1 - d));
                        }
                        blend (&pixels[y * area.width + x], c, (cov * alpha) >> 8);
                }
        }
}

/* A comet: an arc whose tail fades out, with a round bright head. */
static void
draw_orbit (const scene_t *s, const orbit_t *o, float turns, float length, bool clockwise,
            float opacity, rect_t area, uint32_t *pixels)
{
        int head = (int) ((turns - floorf (turns)) * 65536.0f);
        int span = (int) (length * 65536.0f);

        for (int i = 0; i < o->count; i++) {
                const orbit_pixel_t *p = &o->pixels[i];
                int behind = (clockwise ? head - p->angle : p->angle - head) & 0xffff;

                if (behind >= span)
                        continue;

                float k = 1.0f - (float) behind / span;

                put (area, pixels, s->cx + p->dx, s->cy + p->dy, mix (BLUE, CYAN, k),
                     opacity * k * k * (p->coverage / 255.0f));
        }

        float a = head / 65536.0f * TAU;

        draw_disc (area, pixels, s->cx + cosf (a) * o->radius, s->cy + sinf (a) * o->radius,
                   o->half_width * 1.5f, mix (CYAN, WHITE, 0.35f), opacity);
}

static void
draw_progress (const scene_t *s, const frame_t *f, float opacity, rect_t area, uint32_t *pixels)
{
        float u = s->unit, w = BAR_WIDTH * u, h = fmaxf (4 * u, 3);
        float x = s->cx - w / 2, y = s->cy + BAR_OFFSET * u;
        float fill = h + (w - h) * clampf (f->progress, 0, 1);

        draw_round_rect (area, pixels, x, y, w, h, h / 2, WHITE, 0.13f * opacity, 0);
        draw_round_rect (area, pixels, x, y, fill, h, h / 2, mix (BLUE, CYAN, f->progress), opacity, 0);
}

static void
draw_field (const scene_t *s, const frame_t *f, rect_t area, uint32_t *pixels)
{
        float u = s->unit;
        rect_t b = scene_field (s);
        float cy = b.y + b.height / 2.0f;

        draw_round_rect (area, pixels, b.x, b.y, b.width, b.height, 12 * u, WHITE, 0.07f, 0);
        draw_round_rect (area, pixels, b.x, b.y, b.width, b.height, 12 * u, CYAN, 0.75f,
                         fmaxf (1.5f * u, 1));

        if (f->prompt != PROMPT_PASSWORD)
                return;

        /* padlock: the shackle is the top half of a ring */
        float lx = b.x + 26 * u;
        for (int py = (int) (cy - 14 * u); py < (int) (cy - 2 * u) + 1; py++) {
                for (int px = (int) (lx - 9 * u); px <= (int) (lx + 9 * u); px++) {
                        float d = hypotf (px + 0.5f - lx, py + 0.5f - (cy - 5 * u));

                        put (area, pixels, px, py, WHITE,
                             0.8f * clampf (1.3f * u + 0.5f - fabsf (d - 5.5f * u), 0, 1));
                }
        }
        draw_round_rect (area, pixels, lx - 9 * u, cy - 4 * u, 18 * u, 14 * u, 3 * u, WHITE, 0.8f, 0);

        /* bullets; a very long password just keeps the row full */
        float first = b.x + 54 * u, step = 16 * u;
        int room = (int) ((b.width - 98 * u) / step) + 1;
        int n = f->bullets < room ? f->bullets : room;

        for (int i = 0; i < n; i++)
                draw_disc (area, pixels, first + i * step, cy, 4.6f * u, WHITE, 0.95f);

        if (f->bullets < room)
                draw_round_rect (area, pixels, first + n * step - 4 * u, cy - 11 * u,
                                 fmaxf (2 * u, 1), 22 * u, 0, CYAN,
                                 fmod (f->time, 1.0) < 0.55 ? 0.9f : 0.0f, 0);

        if (f->capslock) {
                /* arrow over a bar, the usual Caps Lock symbol */
                float ax = b.x + b.width - 24 * u;

                for (int row = 0; row < (int) (10 * u); row++) {
                        float half = (row + 1) * 0.95f;

                        draw_round_rect (area, pixels, ax - half, cy - 11 * u + row, 2 * half, 1, 0,
                                         AMBER, 1, 0);
                }
                draw_round_rect (area, pixels, ax - 4 * u, cy - 1 * u, 8 * u, 6 * u, 0, AMBER, 1, 0);
                draw_round_rect (area, pixels, ax - 4 * u, cy + 8 * u, 8 * u, 3 * u, 0, AMBER, 1, 0);
        }
}

/* ----------------------------------------------------------------- frame -- */

rect_t
scene_bounds (const scene_t *s, const frame_t *f)
{
        float u = s->unit;
        int reach = (int) ((OUTER_RADIUS + 6) * u) + 2;
        rect_t r = { s->cx - reach, s->cy - reach, 2 * reach, 2 * reach };

        if (f->prompt != PROMPT_NONE) {
                rect_t field = scene_field (s);

                r = rect_union (r, (rect_t) { field.x - 2, field.y - 2, field.width + 4, field.height + 4 });
        } else if (f->progress >= 0) {
                int w = (int) (BAR_WIDTH * u) + 4;

                r = rect_union (r, (rect_t) { s->cx - w / 2, s->cy + (int) (BAR_OFFSET * u) - 2,
                                              w, (int) (8 * u) + 4 });
        }

        if (f->intro && !f->settled && f->time < INTRO_END) {
                int half_w = (int) (556 * u), half_h = (int) (175 * u);

                r = rect_union (r, (rect_t) { s->cx - half_w, s->cy - half_h, 2 * half_w, 2 * half_h });
        }

        return rect_clip (r, s->width, s->height);
}

void
scene_render (const scene_t *s, const frame_t *f, rect_t area, uint32_t *pixels)
{
        float t = (float) f->time;
        float logo, orbit;

        draw_background (s, area, pixels);

        if (f->settled) {
                logo = 1;
                orbit = 0;
        } else if (f->intro) {
                logo = smooth (1.05f, 1.7f, t);
                orbit = smooth (1.5f, 2.1f, t);
        } else {
                logo = smooth (0.0f, 0.35f, t);
                orbit = smooth (0.15f, 0.6f, t);
        }

        if (f->prompt != PROMPT_NONE) {
                logo = 1;
                orbit = 0;
        }

        if (f->intro && !f->settled && f->prompt == PROMPT_NONE)
                draw_particles (s, f, area, pixels);

        draw_logo (s, f, logo, area, pixels);

        if (orbit > 0) {
                draw_orbit (s, &s->outer, t / 2.4f, 0.62f, true, orbit, area, pixels);
                draw_orbit (s, &s->inner, -t / 3.7f, 0.34f, false, orbit * 0.7f, area, pixels);
        }

        if (f->prompt != PROMPT_NONE)
                draw_field (s, f, area, pixels);
        else if (f->progress >= 0 && !f->settled)
                draw_progress (s, f, 1.0f, area, pixels);
}
