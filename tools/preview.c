/*
 * Renders the splash without Plymouth.
 *
 *   preview WIDTH HEIGHT          raw BGRA frames of a demo boot on stdout (30 fps)
 *   preview WIDTH HEIGHT --bench  time spent per frame
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/render.h"

#define FPS 30
#define SECONDS 10

static frame_t
demo_frame (double t)
{
        frame_t f = { .time = t, .intro = true, .progress = -1 };

        if (t > 2.2 && t < 6.0)
                f.progress = (float) ((t - 2.2) / 6.0);
        if (t >= 6.0 && t < 8.6) {
                f.prompt = PROMPT_PASSWORD;
                f.bullets = t < 6.6 ? 0 : (int) ((t - 6.6) * 7);
                if (f.bullets > 10)
                        f.bullets = 10;
                f.capslock = t > 7.4 && t < 8.2;
        }
        if (t >= 8.6)
                f.progress = (float) (0.64 + (t - 8.6) * 0.25);
        return f;
}

static double
now (void)
{
        struct timespec ts;

        clock_gettime (CLOCK_MONOTONIC, &ts);
        return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int
main (int argc, char **argv)
{
        if (argc < 3)
                return 2;

        int width = atoi (argv[1]), height = atoi (argv[2]);
        int bench = argc > 3 && !strcmp (argv[3], "--bench");
        double start = now ();
        scene_t *scene = scene_new (width, height);

        if (!scene)
                return 1;

        double setup = now () - start;
        uint32_t *screen = calloc ((size_t) width * height, 4);
        uint32_t *part = malloc ((size_t) width * height * 4);
        rect_t previous = { 0, 0, width, height };
        double intro = 0, loop = 0, worst = 0;
        int n_intro = 0, n_loop = 0;

        for (int i = 0; i < SECONDS * FPS; i++) {
                frame_t f = demo_frame ((double) i / FPS);
                rect_t bounds = scene_bounds (scene, &f);
                rect_t area = i ? rect_union (previous, bounds) : previous;

                previous = bounds;
                start = now ();
                scene_render (scene, &f, area, part);
                double spent = now () - start;

                if (i && spent > worst)
                        worst = spent;
                if (f.time < 2.1) {
                        intro += spent;
                        n_intro++;
                } else {
                        loop += spent;
                        n_loop++;
                }
                for (int y = 0; y < area.height; y++)
                        memcpy (screen + (size_t) (area.y + y) * width + area.x,
                                part + (size_t) y * area.width, (size_t) area.width * 4);
                if (!bench)
                        fwrite (screen, 4, (size_t) width * height, stdout);
        }

        if (bench)
                printf ("%dx%d setup %.1f ms | intro %.2f ms/frame | loop %.2f ms/frame | worst %.2f ms"
                        " | loop load at 30 fps %.1f%% of one core\n",
                        width, height, setup * 1e3, intro / n_intro * 1e3, loop / n_loop * 1e3,
                        worst * 1e3, loop / n_loop * FPS * 100);
        free (screen);
        free (part);
        scene_free (scene);
        return 0;
}
