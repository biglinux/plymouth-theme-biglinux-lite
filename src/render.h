/*
 * Procedural renderer for the biglinux-lite splash. It knows nothing about
 * Plymouth: it turns a frame description into opaque ARGB32 pixels, so the
 * same code runs inside plymouthd and in tools/preview.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct scene scene_t;

typedef struct {
        int x, y, width, height;
} rect_t;

typedef enum {
        PROMPT_NONE,
        PROMPT_PASSWORD,
        PROMPT_QUESTION,
} prompt_t;

typedef struct {
        double   time;      /* seconds since the splash appeared */
        bool     intro;     /* particles assembling the logo (boot only) */
        bool     settled;   /* final still frame: logo only */
        float    progress;  /* 0..1, negative hides the bar */
        prompt_t prompt;
        int      bullets;
        bool     capslock;
} frame_t;

/* Sizes are in device pixels. Returns NULL if memory cannot be allocated. */
scene_t *scene_new (int width, int height);
void scene_free (scene_t *scene);

/* Smallest rectangle holding everything that differs from the background. */
rect_t scene_bounds (const scene_t *scene, const frame_t *frame);

/* Draw `area` of the frame into `pixels` (area.width * area.height words). */
void scene_render (const scene_t *scene, const frame_t *frame, rect_t area, uint32_t *pixels);

/* Layout anchors for the text the caller draws on top (device pixels). */
float scene_unit (const scene_t *scene);
rect_t scene_field (const scene_t *scene);
int scene_prompt_y (const scene_t *scene);
int scene_percent_y (const scene_t *scene);
int scene_message_y (const scene_t *scene);

rect_t rect_union (rect_t a, rect_t b);
rect_t rect_clip (rect_t r, int width, int height);
