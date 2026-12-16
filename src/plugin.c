/*
 * biglinux-lite: a Plymouth splash plugin drawn entirely in code.
 *
 * Only the rectangle that changed is redrawn, at 30 frames per second; text
 * comes from Plymouth's own label control (label-freetype in the initramfs).
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ply-boot-splash-plugin.h"
#include "ply-event-loop.h"
#include "ply-key-file.h"
#include "ply-keyboard.h"
#include "ply-label.h"
#include "ply-list.h"
#include "ply-pixel-buffer.h"
#include "ply-pixel-display.h"
#include "ply-trigger.h"

#include "render.h"

#define FPS 30
/* Rows drawn per pass. A multiple of every device scale from 1 to 6. */
#define BAND 60
#define MAX_MESSAGES 8
#define SECTION "biglinux-lite"

typedef struct {
        ply_boot_splash_plugin_t *plugin;
        ply_pixel_display_t      *display;
        scene_t                  *scene;
        uint32_t                 *band;
        int                       width, height, scale; /* device pixels */
        rect_t                    previous;
        ply_label_t              *prompt_label;
        ply_label_t              *entry_label;
        ply_label_t              *percent_label;
        ply_label_t              *message_labels[MAX_MESSAGES];
} view_t;

struct _ply_boot_splash_plugin {
        ply_event_loop_t      *loop;
        ply_keyboard_t        *keyboard;
        ply_list_t            *views;
        ply_boot_splash_mode_t mode;

        char                  *font;
        int                    message_lines;
        char                  *messages[MAX_MESSAGES];
        int                    n_messages;

        double                 start;
        double                 progress_target;
        frame_t                frame;
        char                  *prompt;
        char                  *entry;
        bool                   visible;
        bool                   animating;
        ply_trigger_t         *idle_trigger;
};

static void on_timeout (void             *user_data,
                        ply_event_loop_t *loop);

static double
now (void)
{
        struct timespec ts;

        clock_gettime (CLOCK_MONOTONIC, &ts);
        return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static bool
is_update_mode (ply_boot_splash_mode_t mode)
{
        return mode == PLY_BOOT_SPLASH_MODE_UPDATES ||
               mode == PLY_BOOT_SPLASH_MODE_SYSTEM_UPGRADE ||
               mode == PLY_BOOT_SPLASH_MODE_FIRMWARE_UPGRADE ||
               mode == PLY_BOOT_SPLASH_MODE_SYSTEM_RESET;
}

/* ------------------------------------------------------------- drawing -- */

static void
on_draw (void                *user_data,
         ply_pixel_buffer_t  *buffer,
         int                  x,
         int                  y,
         int                  width,
         int                  height,
         ply_pixel_display_t *display)
{
        view_t *view = user_data;
        ply_boot_splash_plugin_t *plugin = view->plugin;
        int scale = view->scale;
        rect_t area = rect_clip ((rect_t) { x * scale, y * scale, width * scale, height * scale },
                                 view->width, view->height);

        (void) display;

        for (int top = area.y; top < area.y + area.height; top += BAND) {
                int rows = area.y + area.height - top;
                rect_t band = { area.x, top, area.width, rows < BAND ? rows : BAND };
                ply_rectangle_t fill = { band.x, band.y, band.width, band.height };

                scene_render (view->scene, &plugin->frame, band, view->band);
                /* handles HiDPI and rotated panels, unlike writing to the buffer */
                ply_pixel_buffer_fill_with_argb32_data_at_opacity_with_clip_and_scale (
                        buffer, &fill, NULL, view->band, 1.0, scale);
        }

        ply_label_draw_area (view->prompt_label, buffer, x, y, width, height);
        ply_label_draw_area (view->entry_label, buffer, x, y, width, height);
        ply_label_draw_area (view->percent_label, buffer, x, y, width, height);
        for (int i = 0; i < plugin->message_lines; i++)
                ply_label_draw_area (view->message_labels[i], buffer, x, y, width, height);
}

static void
view_draw (view_t *view, rect_t area)
{
        int scale = view->scale;

        if (area.width <= 0 || area.height <= 0)
                return;

        /* device pixels to logical ones, rounding outwards */
        int x = area.x / scale, y = area.y / scale;

        ply_pixel_display_draw_area (view->display, x, y,
                                     (area.x + area.width + scale - 1) / scale - x,
                                     (area.y + area.height + scale - 1) / scale - y);
}

/* Redraw what is animated now plus whatever was there on the last frame. */
static void
view_update (view_t *view)
{
        rect_t bounds = scene_bounds (view->scene, &view->plugin->frame);
        rect_t dirty = rect_union (view->previous, bounds);

        view->previous = bounds;
        view_draw (view, dirty);
}

#define FOR_EACH_VIEW(plugin, view) \
        for (ply_list_node_t *node_ = ply_list_get_first_node ((plugin)->views); \
             node_ && ((view) = ply_list_node_get_data (node_)); \
             node_ = ply_list_get_next_node ((plugin)->views, node_))

static void
update_views (ply_boot_splash_plugin_t *plugin)
{
        view_t *view;

        if (!plugin->visible)
                return;

        FOR_EACH_VIEW (plugin, view)
        view_update (view);
}

/* ---------------------------------------------------------------- text -- */

/* Show `text` centred on a device-pixel position, or hide the label. */
static void
place_label (view_t *view, ply_label_t *label, const char *text, int center_x, int top, bool middle)
{
        if (!text || !*text) {
                if (!ply_label_is_hidden (label))
                        ply_label_hide (label);
                return;
        }

        ply_label_set_text (label, text);

        long width = ply_label_get_width (label);
        long x = center_x / view->scale - width / 2;
        long y = top / view->scale - (middle ? ply_label_get_height (label) / 2 : 0);

        ply_label_show (label, view->display, x > 0 ? x : 0, y);
}

static void
view_update_text (view_t *view)
{
        ply_boot_splash_plugin_t *plugin = view->plugin;
        bool prompting = plugin->frame.prompt != PROMPT_NONE;
        rect_t field = scene_field (view->scene);
        int center = view->width / 2;
        int line = (int) (24 * scene_unit (view->scene));
        char percent[16] = "";

        if (is_update_mode (plugin->mode) && !prompting && plugin->frame.progress >= 0)
                snprintf (percent, sizeof(percent), "%d%%", (int) (plugin->progress_target * 100 + 0.5));

        place_label (view, view->prompt_label, prompting ? plugin->prompt : NULL,
                     center, scene_prompt_y (view->scene), false);
        place_label (view, view->entry_label,
                     plugin->frame.prompt == PROMPT_QUESTION ? plugin->entry : NULL,
                     center, field.y + field.height / 2, true);
        place_label (view, view->percent_label, percent, center, scene_percent_y (view->scene), false);

        for (int i = 0; i < plugin->message_lines; i++)
                place_label (view, view->message_labels[i],
                             !prompting && i < plugin->n_messages ? plugin->messages[i] : NULL,
                             center, scene_message_y (view->scene) + i * line, false);

        /* A label repaints its old box before it moves, which leaves clipped
         * text behind: repaint the whole text band once everything is placed. */
        int top = field.y - line / 2;
        int bottom = scene_message_y (view->scene) + (plugin->message_lines + 1) * line;

        view_draw (view, rect_clip ((rect_t) { 0, top, view->width, bottom - top },
                                    view->width, view->height));
}

static void
update_text (ply_boot_splash_plugin_t *plugin)
{
        view_t *view;

        if (!plugin->visible)
                return;

        FOR_EACH_VIEW (plugin, view)
        view_update_text (view);
}

/* --------------------------------------------------------------- views -- */

static ply_label_t *
new_label (ply_boot_splash_plugin_t *plugin, float gray, float alpha)
{
        ply_label_t *label = ply_label_new ();

        ply_label_set_font (label, plugin->font);
        ply_label_set_color (label, gray, gray, gray, alpha);
        return label;
}

static void
view_free (view_t *view)
{
        if (!view)
                return;

        if (view->display)
                ply_pixel_display_set_draw_handler (view->display, NULL, NULL);
        /* detach first: freeing a label must not call back into a half view */
        ply_label_free (view->prompt_label);
        ply_label_free (view->entry_label);
        ply_label_free (view->percent_label);
        for (int i = 0; i < MAX_MESSAGES; i++)
                if (view->message_labels[i])
                        ply_label_free (view->message_labels[i]);
        scene_free (view->scene);
        free (view->band);
        free (view);
}

static view_t *
view_new (ply_boot_splash_plugin_t *plugin, ply_pixel_display_t *display)
{
        view_t *view = calloc (1, sizeof(*view));

        if (!view)
                return NULL;

        view->plugin = plugin;
        view->display = display;
        view->scale = ply_pixel_display_get_device_scale (display);
        if (view->scale < 1)
                view->scale = 1;
        view->width = ply_pixel_display_get_width (display) * view->scale;
        view->height = ply_pixel_display_get_height (display) * view->scale;
        view->scene = scene_new (view->width, view->height);
        view->band = malloc ((size_t) view->width * BAND * sizeof(uint32_t));

        view->prompt_label = new_label (plugin, 0.85f, 1.0f);
        view->entry_label = new_label (plugin, 1.0f, 1.0f);
        view->percent_label = new_label (plugin, 0.75f, 1.0f);
        /* older lines are dimmer */
        for (int i = 0; i < plugin->message_lines; i++)
                view->message_labels[i] =
                        new_label (plugin, 0.8f, 0.3f + 0.55f * (i + 1) / plugin->message_lines);

        if (!view->scene || !view->band) {
                view->display = NULL;
                view_free (view);
                return NULL;
        }
        return view;
}

/* Paint the whole screen once; later frames only touch what moves. */
static void
view_show (view_t *view)
{
        view->previous = scene_bounds (view->scene, &view->plugin->frame);
        view_draw (view, (rect_t) { 0, 0, view->width, view->height });
        view_update_text (view);
}

/* ----------------------------------------------------------- animation -- */

static void
stop_animation (ply_boot_splash_plugin_t *plugin)
{
        if (plugin->animating && plugin->loop)
                ply_event_loop_stop_watching_for_timeout (plugin->loop, on_timeout, plugin);
        plugin->animating = false;
}

static void
start_animation (ply_boot_splash_plugin_t *plugin)
{
        if (plugin->animating || !plugin->loop)
                return;

        plugin->animating = true;
        ply_event_loop_watch_for_timeout (plugin->loop, 1.0 / FPS, on_timeout, plugin);
}

static void
on_timeout (void *user_data, ply_event_loop_t *loop)
{
        ply_boot_splash_plugin_t *plugin = user_data;

        plugin->frame.time = now () - plugin->start;
        plugin->frame.capslock = plugin->frame.prompt == PROMPT_PASSWORD &&
                                 plugin->keyboard &&
                                 ply_keyboard_get_capslock_state (plugin->keyboard);

        /* the bar glides towards the last value reported by Plymouth */
        if (plugin->progress_target >= 0 && plugin->frame.time > 1.6) {
                if (plugin->frame.progress < 0)
                        plugin->frame.progress = 0;
                plugin->frame.progress +=
                        (float) (plugin->progress_target - plugin->frame.progress) * 0.12f;
        }

        update_views (plugin);
        ply_event_loop_watch_for_timeout (loop, 1.0 / FPS, on_timeout, plugin);
}

static void
detach_from_event_loop (void *user_data, int exit_code, ply_event_loop_t *loop)
{
        ply_boot_splash_plugin_t *plugin = user_data;

        (void) exit_code;
        (void) loop;
        plugin->loop = NULL;
        plugin->animating = false;
}

/* ------------------------------------------------------------ messages -- */

static void
remove_message (ply_boot_splash_plugin_t *plugin, int index)
{
        free (plugin->messages[index]);
        plugin->n_messages--;
        memmove (&plugin->messages[index], &plugin->messages[index + 1],
                 (plugin->n_messages - index) * sizeof(char *));
        plugin->messages[plugin->n_messages] = NULL;
}

static void
display_message (ply_boot_splash_plugin_t *plugin, const char *message)
{
        /* the still frame stays clean for the login screen */
        if (plugin->frame.settled)
                return;

        /* systemd-fsckd prefixes its key hints; show them as plain text */
        if (!strncmp (message, "fsckd-cancel-msg:", 17))
                message += 17;
        else if (!strncmp (message, "keys:", 5))
                message += 5;

        if (!*message || plugin->message_lines == 0)
                return;

        if (plugin->n_messages == plugin->message_lines)
                remove_message (plugin, 0);
        plugin->messages[plugin->n_messages++] = strdup (message);
        update_text (plugin);
}

static void
hide_message (ply_boot_splash_plugin_t *plugin, const char *message)
{
        for (int i = plugin->n_messages - 1; i >= 0; i--)
                if (plugin->messages[i] && !strcmp (plugin->messages[i], message))
                        remove_message (plugin, i);
        update_text (plugin);
}

/* ------------------------------------------------------------- prompts -- */

static void
set_string (char **slot, const char *value)
{
        free (*slot);
        *slot = value ? strdup (value) : NULL;
}

static void
show_prompt (ply_boot_splash_plugin_t *plugin,
             prompt_t                  kind,
             const char               *prompt,
             const char               *entry,
             int                       bullets)
{
        plugin->frame.prompt = kind;
        plugin->frame.bullets = bullets;
        set_string (&plugin->prompt, prompt);
        set_string (&plugin->entry, entry);
        if (plugin->visible)
                plugin->frame.time = now () - plugin->start;

        update_views (plugin);
        update_text (plugin);
}

static void
display_password (ply_boot_splash_plugin_t *plugin, const char *prompt, int bullets)
{
        show_prompt (plugin, PROMPT_PASSWORD, prompt, NULL, bullets);
}

static void
display_question (ply_boot_splash_plugin_t *plugin, const char *prompt, const char *entry_text)
{
        show_prompt (plugin, PROMPT_QUESTION, prompt, entry_text, 0);
}

static void
display_normal (ply_boot_splash_plugin_t *plugin)
{
        if (plugin->frame.prompt == PROMPT_NONE)
                return;

        show_prompt (plugin, PROMPT_NONE, NULL, NULL, 0);
}

/* ------------------------------------------------------------ progress -- */

static void
on_boot_progress (ply_boot_splash_plugin_t *plugin, double duration, double fraction_done)
{
        (void) duration;

        if (plugin->mode != PLY_BOOT_SPLASH_MODE_BOOT_UP || fraction_done <= 0.01)
                return;

        /* never let the bar walk backwards */
        if (fraction_done > plugin->progress_target)
                plugin->progress_target = fraction_done > 1 ? 1 : fraction_done;
}

static void
system_update (ply_boot_splash_plugin_t *plugin, int progress)
{
        if (!is_update_mode (plugin->mode))
                return;

        plugin->progress_target = progress < 0 ? 0 : progress > 100 ? 1 : progress / 100.0;
        update_text (plugin);
}

static void
update_status (ply_boot_splash_plugin_t *plugin, const char *status)
{
        (void) plugin;
        (void) status;
}

static void
on_root_mounted (ply_boot_splash_plugin_t *plugin)
{
        (void) plugin;
}

/* ----------------------------------------------------------- lifecycle -- */

static ply_boot_splash_plugin_t *
create_plugin (ply_key_file_t *key_file)
{
        ply_boot_splash_plugin_t *plugin = calloc (1, sizeof(*plugin));
        unsigned long lines = 4;
        char *value = NULL;

        if (!plugin)
                return NULL;

        if (key_file) {
                plugin->font = ply_key_file_get_value (key_file, SECTION, "Font");
                /* the typed getters differ between Plymouth releases */
                value = ply_key_file_get_value (key_file, SECTION, "MessageLines");
                if (value)
                        lines = strtoul (value, NULL, 10);
                free (value);
        }
        if (!plugin->font)
                plugin->font = strdup ("Sans 11");

        plugin->message_lines = lines > MAX_MESSAGES ? MAX_MESSAGES : (int) lines;
        plugin->views = ply_list_new ();
        return plugin;
}

static void
free_views (ply_boot_splash_plugin_t *plugin)
{
        ply_list_node_t *node;

        while ((node = ply_list_get_first_node (plugin->views))) {
                view_t *view = ply_list_node_get_data (node);

                ply_list_remove_node (plugin->views, node);
                view_free (view);
        }
}

static void
finish_idle (void             *user_data,
             ply_event_loop_t *loop)
{
        ply_boot_splash_plugin_t *plugin = user_data;
        ply_trigger_t *trigger = plugin->idle_trigger;

        (void) loop;
        plugin->idle_trigger = NULL;
        if (trigger)
                ply_trigger_pull (trigger, NULL);
}

static void
hide_splash_screen (ply_boot_splash_plugin_t *plugin, ply_event_loop_t *loop)
{
        (void) loop;

        stop_animation (plugin);
        if (plugin->loop && plugin->idle_trigger) {
                ply_event_loop_stop_watching_for_timeout (plugin->loop, finish_idle, plugin);
                finish_idle (plugin, plugin->loop);
        }
        if (plugin->loop) {
                ply_event_loop_stop_watching_for_exit (plugin->loop, detach_from_event_loop, plugin);
                plugin->loop = NULL;
        }
        plugin->visible = false;
}

static void
destroy_plugin (ply_boot_splash_plugin_t *plugin)
{
        if (!plugin)
                return;

        hide_splash_screen (plugin, plugin->loop);
        free_views (plugin);
        ply_list_free (plugin->views);
        while (plugin->n_messages > 0)
                remove_message (plugin, 0);
        free (plugin->prompt);
        free (plugin->entry);
        free (plugin->font);
        free (plugin);
}

static void
set_keyboard (ply_boot_splash_plugin_t *plugin, ply_keyboard_t *keyboard)
{
        plugin->keyboard = keyboard;
}

static void
unset_keyboard (ply_boot_splash_plugin_t *plugin, ply_keyboard_t *keyboard)
{
        (void) keyboard;
        plugin->keyboard = NULL;
}

static void
add_pixel_display (ply_boot_splash_plugin_t *plugin, ply_pixel_display_t *display)
{
        view_t *view = view_new (plugin, display);

        if (!view)
                return;

        ply_pixel_display_set_draw_handler (display, on_draw, view);
        ply_list_append_data (plugin->views, view);
        if (plugin->visible)
                view_show (view);
}

static void
remove_pixel_display (ply_boot_splash_plugin_t *plugin, ply_pixel_display_t *display)
{
        view_t *view;

        FOR_EACH_VIEW (plugin, view) {
                if (view->display == display) {
                        ply_list_remove_data (plugin->views, view);
                        view_free (view);
                        return;
                }
        }
}

static bool
show_splash_screen (ply_boot_splash_plugin_t *plugin,
                    ply_event_loop_t         *loop,
                    ply_buffer_t             *boot_buffer,
                    ply_boot_splash_mode_t    mode)
{
        view_t *view;

        (void) boot_buffer;

        /* fall back to the text splash when there is nothing to draw on */
        if (ply_list_get_length (plugin->views) == 0)
                return false;

        plugin->loop = loop;
        plugin->mode = mode;
        plugin->visible = true;
        plugin->start = now ();
        plugin->progress_target = is_update_mode (mode) ? 0 : -1;
        plugin->frame = (frame_t) {
                .intro = mode == PLY_BOOT_SPLASH_MODE_BOOT_UP,
                .progress = is_update_mode (mode) ? 0 : -1,
                .prompt = plugin->frame.prompt,
                .bullets = plugin->frame.bullets,
        };

        ply_event_loop_watch_for_exit (loop, detach_from_event_loop, plugin);

        FOR_EACH_VIEW (plugin, view)
        view_show (view);

        start_animation (plugin);
        return true;
}

/* Leave a clean still frame on screen for the display manager to replace: the
 * logo, with no arcs, bar or boot messages. */
static void
become_idle (ply_boot_splash_plugin_t *plugin, ply_trigger_t *idle_trigger)
{
        stop_animation (plugin);
        plugin->frame.settled = true;
        while (plugin->n_messages > 0)
                remove_message (plugin, 0);
        update_text (plugin);
        update_views (plugin);

        /* The core keeps the displays paused between its own frame ticks, so
         * what was just drawn reaches the screen on the next one. Plymouth
         * drops the display as soon as the trigger is pulled: wait first. */
        if (!plugin->loop) {
                ply_trigger_pull (idle_trigger, NULL);
                return;
        }
        plugin->idle_trigger = idle_trigger;
        ply_event_loop_watch_for_timeout (plugin->loop, 0.1, finish_idle, plugin);
}

/* the only symbol plymouthd looks up */
__attribute__((visibility ("default"))) ply_boot_splash_plugin_interface_t *
ply_boot_splash_plugin_get_interface (void)
{
        static ply_boot_splash_plugin_interface_t plugin_interface = {
                .create_plugin        = create_plugin,
                .destroy_plugin       = destroy_plugin,
                .set_keyboard         = set_keyboard,
                .unset_keyboard       = unset_keyboard,
                .add_pixel_display    = add_pixel_display,
                .remove_pixel_display = remove_pixel_display,
                .show_splash_screen   = show_splash_screen,
                .system_update        = system_update,
                .update_status        = update_status,
                .on_boot_progress     = on_boot_progress,
                .on_root_mounted      = on_root_mounted,
                .hide_splash_screen   = hide_splash_screen,
                .display_message      = display_message,
                .hide_message         = hide_message,
                .display_normal       = display_normal,
                .display_password     = display_password,
                .display_question     = display_question,
                .become_idle          = become_idle,
        };

        return &plugin_interface;
}
