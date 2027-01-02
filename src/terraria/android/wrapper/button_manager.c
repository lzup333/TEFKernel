#include "terraria/wrapper/button_manager.h"

#include <errno.h>
#include <unistd.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal/terraria/wrapper/button_images.h"
#include "internal/terraria/wrapper/button_log.h"
#include "internal/terraria/wrapper/button_profile_cache.h"
#include "internal/terraria/wrapper/button_scroll.h"
#include "internal/terraria/core/button_manager.h"
#include "internal/terraria/wrapper/language_manager.h"
#include "internal/kernel_state.h"
#include "patchlib/field.h"
#include "patchlib/il2cpp_api.h"
#include "patchlib/method.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/string.h"
#include "patchlib/type.h"
#include "terraria/texture2d.h"

#include "internal/terraria/wrapper/button_hook_args.h"

void *button_hook_group_cursor_argument(void **arguments) {
    if (!arguments || !arguments[0]) return NULL;
    return *(void **)arguments[0];
}

/* 当前方案缓存 */

void button_profile_cache_init(button_profile_cache_t *cache) {
    if (!cache) return;
    memset(cache, 0, sizeof(*cache));
}

void button_profile_cache_invalidate(button_profile_cache_t *cache) {
    if (cache) cache->valid = false;
}

void button_profile_cache_get(button_profile_cache_t *cache,
                              unsigned long long tick,
                              button_profile_provider_t provider, void *user,
                              char *output, size_t size) {
    if (!cache || !provider || !output || size == 0) return;
    if (!cache->valid || cache->tick != tick) {
        provider(cache->value, sizeof(cache->value), user);
        cache->tick = tick;
        cache->valid = true;
    }
    snprintf(output, size, "%s", cache->value);
}

/* 滚动手势 */

static int round_float(float value) {
    return (int)(value >= 0.0f ? value + 0.5f : value - 0.5f);
}

static float absolute_float(float value) {
    return value < 0.0f ? -value : value;
}

static int clamp_int(int value, int minimum, int maximum) {
    if (value < minimum) return minimum;
    if (value > maximum) return maximum;
    return value;
}

void button_scroll_window_init(button_scroll_window_t *window) {
    if (!window) return;
    window->columns = 3;
    window->rows = 9;
    window->total = 0;
    window->row = 0;
    window->horizontal = false;
}

void button_scroll_window_configure(button_scroll_window_t *window, int columns,
                                    int rows, bool horizontal) {
    if (!window) return;
    window->columns = clamp_int(columns, 1, 27);
    window->rows = clamp_int(rows, 1, 27 / window->columns);
    window->horizontal = horizontal;
    button_scroll_window_clamp(window);
}

int button_scroll_window_capacity(const button_scroll_window_t *window) {
    if (!window) return 0;
    return window->columns * window->rows;
}

int button_scroll_window_max_row(const button_scroll_window_t *window) {
    if (!window || window->columns <= 0) return 0;
    const int logical_rows = (window->total + window->columns - 1) /
                             window->columns;
    return logical_rows > window->rows ? logical_rows - window->rows : 0;
}

void button_scroll_window_clamp(button_scroll_window_t *window) {
    if (!window) return;
    window->row = clamp_int(window->row, 0,
                            button_scroll_window_max_row(window));
}

void button_scroll_window_set_row(button_scroll_window_t *window, int row) {
    if (!window) return;
    window->row = row;
    button_scroll_window_clamp(window);
}

void button_scroll_window_set_fraction(button_scroll_window_t *window,
                                       float value) {
    if (!window) return;
    if (value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;
    button_scroll_window_set_row(
        window, round_float(value * (float)button_scroll_window_max_row(window)));
}

int button_scroll_window_source(const button_scroll_window_t *window, int cell) {
    if (!window || cell < 0 ||
        cell >= button_scroll_window_capacity(window)) {
        return -1;
    }

    const int column = window->horizontal ? cell % window->columns
                                          : cell / window->rows;
    const int line = (window->horizontal ? cell / window->columns
                                         : cell % window->rows) +
                     window->row;
    int index;
    if (line < window->rows) {
        index = window->horizontal ? line * window->columns + column
                                   : column * window->rows + line;
    } else {
        index = button_scroll_window_capacity(window) +
                (line - window->rows) * window->columns + column;
    }
    return index < window->total ? index : -1;
}

int button_scroll_window_thumb_size(const button_scroll_window_t *window,
                                    int height) {
    if (!window || height <= 0) return 0;
    const int max_row = button_scroll_window_max_row(window);
    if (max_row == 0) return height;

    int thumb = height * window->rows / (window->rows + max_row);
    if (thumb < 24) thumb = 24;
    return thumb < height ? thumb : height;
}

void button_scroll_gesture_init(button_scroll_gesture_t *gesture) {
    if (!gesture) return;
    gesture->cursor = -1;
    gesture->start_row = 0;
    gesture->target_row = 0;
    gesture->cell = -1;
    gesture->start_y = 0.0f;
    gesture->grab = 0.0f;
    gesture->rail = false;
    gesture->dragging = false;
}

bool button_scroll_gesture_active(const button_scroll_gesture_t *gesture) {
    return gesture && gesture->cursor != -1;
}

bool button_scroll_gesture_begin(button_scroll_gesture_t *gesture, int cursor,
                                 float y, int row, bool on_rail,
                                 int selected_cell, float thumb_grab) {
    if (!gesture || button_scroll_gesture_active(gesture)) return false;
    gesture->cursor = cursor;
    gesture->start_y = y;
    gesture->start_row = row;
    gesture->target_row = row;
    gesture->rail = on_rail;
    gesture->dragging = on_rail;
    gesture->cell = selected_cell;
    gesture->grab = thumb_grab;
    return true;
}

bool button_scroll_gesture_move(button_scroll_gesture_t *gesture, int cursor,
                                float y, float pitch, float threshold) {
    if (!gesture || cursor != gesture->cursor || gesture->rail || pitch <= 0.0f) {
        return false;
    }

    const float delta = gesture->start_y - y;
    if (absolute_float(delta) >= threshold) gesture->dragging = true;
    if (!gesture->dragging) return false;
    gesture->target_row =
        gesture->start_row + round_float(delta / pitch);
    return true;
}

bool button_scroll_gesture_release(button_scroll_gesture_t *gesture,
                                   int cursor) {
    if (!gesture || cursor != gesture->cursor) return false;
    const bool tap = !gesture->dragging && !gesture->rail;
    button_scroll_gesture_cancel(gesture);
    return tap;
}

void button_scroll_gesture_cancel(button_scroll_gesture_t *gesture) {
    if (!gesture) return;
    gesture->cursor = -1;
    gesture->dragging = false;
    gesture->rail = false;
    gesture->cell = -1;
}

/* 按键图标 */

#define BUTTON_IMAGE_MAX 256
#define BUTTON_IMAGE_MAX_BYTES (24u * 1024u * 1024u)

typedef struct button_image_vec2_t {
    float x;
    float y;
} button_image_vec2_t;

typedef struct button_image_rect_t {
    int x;
    int y;
    int width;
    int height;
} button_image_rect_t;

typedef struct button_image_color_t {
    unsigned char a;
    unsigned char b;
    unsigned char g;
    unsigned char r;
} button_image_color_t;

typedef struct button_image_entry_t {
    char id[768];
    unsigned char *pixels;
    int pixel_width;
    int pixel_height;
    size_t pixel_bytes;
    patch_handle_t texture;
    void *pin;
    int width;
    int height;
    size_t bytes;
    unsigned long long last_use;
    int state;
} button_image_entry_t;

static button_image_entry_t images[BUTTON_IMAGE_MAX];
static size_t image_count;
static size_t texture_bytes;
static size_t pixel_bytes;
static unsigned long long frame_number;
static patch_handle_t draw_method;
static void *native_draw;
static bool draw_resolved;
static patch_handle_t cached_dispose;

static void copy_image_text(char *destination, size_t size, const char *source) {
    if (!destination || size == 0) return;
    if (!source) source = "";
    snprintf(destination, size, "%s", source);
}

static button_image_entry_t *find_image(const char *id) {
    if (!id) return NULL;
    for (size_t i = 0; i < image_count; ++i) {
        if (strcmp(images[i].id, id) == 0) return &images[i];
    }
    return NULL;
}

static void resolve_draw(void) {
    if (draw_resolved) return;
    draw_resolved = true;

    patch_handle_t sprite_batch =
        patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "SpriteBatch");
    patch_handle_t texture =
        patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "Texture2D");
    patch_handle_t rectangle =
        patchlib_type_get_type("Microsoft.Xna.Framework", "Rectangle");
    patch_handle_t color =
        patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "Color");
    patch_handle_t vector =
        patchlib_type_get_type("Microsoft.Xna.Framework", "Vector2");
    patch_handle_t single = patchlib_type_get_type("System", "Single");
    patch_handle_t effects = patchlib_type_get_type(
        "Microsoft.Xna.Framework.Graphics", "SpriteEffects");

    patch_handle_t types[] = {texture, vector, rectangle, color, single, vector,
                              vector, effects, single};
    /* Match the ref Rectangle overload, not Nullable<Rectangle> sourceRectangle.
     * Its native ARM64 ABI takes Rectangle*, which draw_part supplies below. */
    const char *names[] = {"texture", "position", "srcRect", "color",
                           "rotation", "origin", "scale", "effects",
                           "layerDepth"};
    draw_method = patchlib_type_get_method_by_signature(sprite_batch, "Draw", 9,
                                                        types, names);
    if (draw_method) {
        for (unsigned i = 0; i < 9; ++i) {
            void *parameter = il2cpp_method_get_param(draw_method, i);
            if (!parameter || il2cpp_type_is_byref(parameter) != (i == 2)) {
                draw_method = PATCH_NULL;
                return;
            }
        }
        native_draw = patchlib_method_get_pointer(draw_method);
        if (native_draw) {
            BUTTON_LOG_INFO("[button-image] Draw(ref Rectangle) resolved");
        }
    }
}

static patch_handle_t dispose_method(void) {
    if (cached_dispose) return cached_dispose;
    patch_handle_t type =
        patchlib_type_get_type("Microsoft.Xna.Framework.Graphics", "Texture2D");
    for (int i = 0; type && i < 8; ++i) {
        patch_handle_t method =
            patchlib_type_get_method_by_param_count(type, "Dispose", 0);
        if (method) {
            cached_dispose = method;
            return method;
        }
        type = patchlib_type_get_parent(type);
    }
    return PATCH_NULL;
}

static void destroy_texture(patch_handle_t texture) {
    if (!texture) return;
    patch_handle_t dispose = dispose_method();
    if (dispose) {
        patchlib_method_invoke_args(dispose, texture, NULL, NULL);
    }
}

static void unload_image(button_image_entry_t *entry) {
    if (!entry) return;
    destroy_texture(entry->texture);
    if (entry->pin && il2cpp_gchandle_free) il2cpp_gchandle_free(entry->pin);
    if (texture_bytes >= entry->bytes) texture_bytes -= entry->bytes;
    entry->texture = PATCH_NULL;
    entry->pin = NULL;
    entry->width = 0;
    entry->height = 0;
    entry->bytes = 0;
    entry->state = 0;
}

static bool make_room(size_t bytes, button_image_entry_t *protect) {
    if (bytes > BUTTON_IMAGE_MAX_BYTES) return false;
    while (texture_bytes + bytes > BUTTON_IMAGE_MAX_BYTES) {
        button_image_entry_t *oldest = NULL;
        for (size_t i = 0; i < image_count; ++i) {
            button_image_entry_t *entry = &images[i];
            if (entry == protect || !entry->texture ||
                strcmp(entry->id, "@builtin-white") == 0 ||
                entry->last_use + 2 >= frame_number) {
                continue;
            }
            if (!oldest || entry->last_use < oldest->last_use) oldest = entry;
        }
        if (!oldest) return false;
        unload_image(oldest);
    }
    return true;
}

static bool load_image(button_image_entry_t *entry) {
    if (!entry) return false;
    if (entry->state == 1) return true;
    if (entry->state == -1) return false;

    resolve_draw();
    if (!native_draw) {
        entry->state = -1;
        BUTTON_LOG_WARN("[button-image] drawing or texture API unavailable");
        return false;
    }

    unsigned char white[4] = {255, 255, 255, 255};
    const bool builtin = strcmp(entry->id, "@builtin-white") == 0;
    const int width = builtin ? 1 : entry->pixel_width;
    const int height = builtin ? 1 : entry->pixel_height;
    const size_t bytes = builtin ? 4 : entry->pixel_bytes;
    if (!make_room(bytes, entry)) return false;
    patch_handle_t texture = terraria_texture2d_create(
        width, height, TEXTURE_FORMAT_RGBA32,
        builtin ? white : entry->pixels, bytes);
    if (!texture || !il2cpp_gchandle_new) {
        destroy_texture(texture);
        entry->state = -1;
        BUTTON_LOG_WARN("[button-image] texture upload failed: %s", entry->id);
        return false;
    }

    void *pin = il2cpp_gchandle_new(texture, false);
    if (!pin) {
        destroy_texture(texture);
        entry->state = -1;
        return false;
    }
    entry->texture = texture;
    entry->pin = pin;
    entry->width = width;
    entry->height = height;
    entry->bytes = bytes;
    entry->state = 1;
    texture_bytes += bytes;
    return true;
}

static void draw_part(void *sprite_batch, button_image_entry_t *entry, float x,
                      float y, float width, float height,
                      const button_image_color_t *color, button_image_rect_t source) {
    if (!sprite_batch || !entry || !entry->texture || !color || !native_draw || width <= 0.0f ||
        height <= 0.0f || source.width <= 0 || source.height <= 0) {
        return;
    }

    button_image_color_t tint = *color;
    tint.b = (unsigned char)((tint.b * tint.a + 127) / 255);
    tint.g = (unsigned char)((tint.g * tint.a + 127) / 255);
    tint.r = (unsigned char)((tint.r * tint.a + 127) / 255);
    uint32_t packed;
    memcpy(&packed, &tint, sizeof(packed));
    typedef void (*draw_fn_t)(void *, patch_handle_t, button_image_vec2_t,
                              button_image_rect_t *, uint32_t, float, button_image_vec2_t,
                              button_image_vec2_t, int, float, const void *);
    draw_fn_t draw = (draw_fn_t)native_draw;
    draw(sprite_batch, entry->texture, (button_image_vec2_t){x, y}, &source, packed,
         0.0f, (button_image_vec2_t){0.0f, 0.0f},
         (button_image_vec2_t){width / source.width, height / source.height}, 0, 0.0f,
         NULL);
}

bool button_image_request(const char *id, const unsigned char *rgba, size_t size,
                          int width, int height) {
    if (!id || !*id || strlen(id) >= sizeof(images[0].id) ||
        !rgba || width <= 0 || height <= 0 || width > 2048 || height > 2048 ||
        size != (size_t)width * (size_t)height * 4 ||
        size > BUTTON_IMAGE_MAX_BYTES - pixel_bytes ||
        find_image(id) || image_count >= BUTTON_IMAGE_MAX) return false;
    unsigned char *pixels = malloc(size);
    if (!pixels) return false;
    /* Match Texture2D's existing upload orientation and premultiplied alpha. */
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const unsigned char *src = rgba + ((size_t)y * width + x) * 4;
            unsigned char *dst = pixels + ((size_t)(height - y - 1) * width + x) * 4;
            for (int c = 0; c < 3; ++c)
                dst[c] = (unsigned char)((src[c] * src[3] + 127) / 255);
            dst[3] = src[3];
        }
    }
    button_image_entry_t *entry = &images[image_count++];
    memset(entry, 0, sizeof(*entry));
    copy_image_text(entry->id, sizeof(entry->id), id);
    entry->pixels = pixels;
    entry->pixel_width = width;
    entry->pixel_height = height;
    entry->pixel_bytes = size;
    pixel_bytes += size;
    return true;
}

bool button_image_ready(const char *id, int *width, int *height) {
    button_image_entry_t *entry = find_image(id);
    if (!entry) return false;
    if (entry->state == 0) load_image(entry);
    if (width) *width = entry->width;
    if (height) *height = entry->height;
    return entry->state == 1;
}

patch_handle_t button_image_texture(const char *id, int *width, int *height) {
    button_image_entry_t *entry = find_image(id);
    if (!entry && id && strcmp(id, "@builtin-white") == 0) {
        if (image_count >= BUTTON_IMAGE_MAX) return PATCH_NULL;
        entry = &images[image_count++];
        memset(entry, 0, sizeof(*entry));
        copy_image_text(entry->id, sizeof(entry->id), id);
    }
    if (!entry) return PATCH_NULL;
    entry->last_use = frame_number;
    if (!load_image(entry)) return PATCH_NULL;
    if (width) *width = entry->width;
    if (height) *height = entry->height;
    return entry->texture;
}

void button_image_draw(void *sprite_batch, const char *id, float x, float y,
                       float width, float height, const void *color) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) ||
        !isfinite(height) || width <= 0.0f || height <= 0.0f || !color) {
        return;
    }
    button_image_entry_t *entry = find_image(id);
    if (!entry || !sprite_batch) return;
    entry->last_use = frame_number;
    if (!load_image(entry)) return;
    draw_part(sprite_batch, entry, x, y, width, height,
              (const button_image_color_t *)color,
              (button_image_rect_t){0, 0, entry->width, entry->height});
}

void button_image_release(const char *id) {
    button_image_entry_t *entry = find_image(id);
    if (!entry) return;
    unload_image(entry);
    free(entry->pixels);
    pixel_bytes -= entry->pixel_bytes;
    const size_t index = (size_t)(entry - images);
    if (index + 1 < image_count) {
        memmove(&images[index], &images[index + 1],
                (image_count - index - 1) * sizeof(images[0]));
    }
    --image_count;
    memset(&images[image_count], 0, sizeof(images[0]));
}

void button_image_begin_frame(void) {
    ++frame_number;
}

void button_image_clear(void) {
    for (size_t i = 0; i < image_count; ++i) {
        unload_image(&images[i]);
        free(images[i].pixels);
    }
    pixel_bytes = 0;
    memset(images, 0, sizeof(images));
    image_count = 0;
    texture_bytes = 0;
    frame_number = 0;
    draw_method = PATCH_NULL;
    native_draw = NULL;
    draw_resolved = false;
    cached_dispose = PATCH_NULL;
}

#define BUTTON_MAX_HOOKS 40
#define BUTTON_MAX_DRAW_STACK 16
#define BUTTON_MAX_NATIVE_OPTIONS 32
#define BUTTON_MAX_NATIVE_CELLS 512
#define BUTTON_MAX_SCROLL_CLAIMS 32
#define BUTTON_MAX_CHANGES 16

typedef struct button_vec2_t {
    float x;
    float y;
} button_vec2_t;

typedef struct button_rect_t {
    int x;
    int y;
    int width;
    int height;
} button_rect_t;

typedef struct button_color_t {
    unsigned char a;
    unsigned char b;
    unsigned char g;
    unsigned char r;
} button_color_t;

typedef struct button_api_t {
    patch_handle_t main;
    patch_handle_t styles;
    patch_handle_t binding;
    patch_handle_t slot;
    patch_handle_t slot_type;
    patch_handle_t panel;
    patch_handle_t setting;
    patch_handle_t quick;
    patch_handle_t quick_force;
    patch_handle_t quick_state;
    patch_handle_t editor;
    patch_handle_t interface_edit;
    patch_handle_t cursor;
    patch_handle_t manager;
    patch_handle_t batch;
    patch_handle_t width;
    patch_handle_t menu;
    patch_handle_t menu_getter;
    patch_handle_t styles_instance;
    patch_handle_t active_profile;
    patch_handle_t profiles;
    patch_handle_t profile_id;
    patch_handle_t profile_controls;
    patch_handle_t profile_hardware;
    patch_handle_t hardware_slots;
    patch_handle_t binding_slot;
    patch_handle_t binding_action;
    patch_handle_t binding_groups;
    patch_handle_t slot_id;
    patch_handle_t slot_style;
    patch_handle_t slot_kind;
    patch_handle_t active_control;
    patch_handle_t action_binding;
    patch_handle_t display_options;
    patch_handle_t selected_position;
    patch_handle_t gui_active;
    patch_handle_t gui_edit;
    patch_handle_t edit_enabled;
    patch_handle_t gui_runtime;
    patch_handle_t ui_open;
    patch_handle_t manager_instance;
    patch_handle_t cursor_id;
    patch_handle_t cursor_pos;
    patch_handle_t cursor_down;
    patch_handle_t cursor_old;
    patch_handle_t cursor_ignore;
    patch_handle_t cursor_world;
    patch_handle_t button_styles;
    patch_handle_t button_config_type;
    patch_handle_t controller_type;
    patch_handle_t quick_actions;
    patch_handle_t control_types;
    patch_handle_t pressed;
    patch_handle_t was_pressed;
    patch_handle_t scale;
    patch_handle_t group_states;
    patch_handle_t group_pressed_index;
    patch_handle_t group_lookup;
    patch_handle_t button_config;
    patch_handle_t green_layout;
    patch_handle_t slot_anchor;
    patch_handle_t slot_location;
    patch_handle_t layout_anchor;
    patch_handle_t layout_location;
    patch_handle_t slot_multi;
    patch_handle_t hit_test;
    patch_handle_t rect;
    patch_handle_t text;
    patch_handle_t get_region;
    patch_handle_t draw_frame;
    patch_handle_t transaction_region;
    patch_handle_t grid_horizontal;
    patch_handle_t grid_line_count;
    patch_handle_t adjust;
    patch_handle_t count;
    patch_handle_t at;
    patch_handle_t update_value;
    patch_handle_t close_options;
    patch_handle_t is_over_options;
    patch_handle_t add_undo;
    patch_handle_t has_undo;
    patch_handle_t has_redo;
    patch_handle_t control_options;
} button_api_t;

typedef struct button_native_options_t {
    bool used;
    patch_handle_t setting;
    patch_handle_t original;
    patch_handle_t expanded;
    void *setting_pin;
    void *original_pin;
    void *expanded_pin;
    button_scroll_window_t window;
    button_scroll_gesture_t gesture;
    int built_row;
    int built_columns;
    int built_rows;
    int built_total;
    int built_generation;
    bool built_horizontal;
    button_rect_t cells[BUTTON_MAX_NATIVE_CELLS];
    int cell_ids[BUTTON_MAX_NATIVE_CELLS];
    size_t cell_count;
    button_rect_t bounds;
    button_rect_t rail;
    float pitch;
    unsigned long long last_draw;
    unsigned long long block_until;
    char pressed_slot[1024];
    char pressed_profile[1024];
} button_native_options_t;

typedef struct button_native_action_draw_t {
    patch_handle_t setting;
    int cell;
} button_native_action_draw_t;

typedef struct button_quick_draw_t {
    int action_id;
    bool state_forced;
    bool old_force;
    int old_state;
} button_quick_draw_t;

typedef struct button_scroll_claim_t {
    int cursor;
    patch_handle_t setting;
} button_scroll_claim_t;

typedef struct button_change_t {
    char profile[1024];
    char slot[1024];
} button_change_t;

static button_api_t api;
static button_state_t state;
static patch_hook_id_t hooks[BUTTON_MAX_HOOKS];
static size_t hook_count;
static bool ready;
static char reason[256] = "native touch bindings require Android arm64";
/* 原版布局持有会话编号；伴生文件用稳定的 Mod 操作 ID 跨会话恢复。 */
static bool store_loaded;
static bool bindings_dirty;
static unsigned long long image_serial;
static unsigned long long tick;
static int action_generation;
static button_profile_cache_t profile_cache;

static button_quick_draw_t quick_drawing[BUTTON_MAX_DRAW_STACK];
static size_t quick_drawing_count;
static patch_handle_t runtime_controls;
static patch_handle_t runtime_slots;
static bool native_tables_ready;
static bool input_updates;
static button_native_options_t native_options[BUTTON_MAX_NATIVE_OPTIONS];
static button_native_action_draw_t native_action_draws[BUTTON_MAX_DRAW_STACK];
static size_t native_action_draw_count;
static button_scroll_claim_t scroll_claims[BUTTON_MAX_SCROLL_CLAIMS];
static size_t scroll_claim_count;
static bool history_transition;
static button_change_t changes[BUTTON_MAX_CHANGES];
static size_t change_count;

static const int unbound_action = 28;
static const int legacy_carrier_action = 27;
static const int empty_option = -1;

/* PE 1.4.6 的三套枚举不同，分别为布局动作、图标和实际输入状态。 */
enum { PE_LAYOUT_BASE = 29, PE_QUICK_BASE = 36, PE_CONTROL_BASE = 33 };

static patch_handle_t need_handle(patch_handle_t handle, const char *name) {
    if (!handle || !patchlib_is_valid(handle)) {
        snprintf(reason, sizeof(reason), "missing %s", name ? name : "handle");
        return PATCH_NULL;
    }
    return handle;
}

static patch_handle_t type_handle(const char *name, const char *namespace_name) {
    return need_handle(patchlib_type_get_type(namespace_name, name), name);
}

static patch_handle_t field_handle(patch_handle_t type, const char *name) {
    return need_handle(patchlib_type_get_field(type, name), name);
}

static patch_handle_t method_handle(patch_handle_t type, const char *name,
                                    int parameter_count) {
    return need_handle(
        patchlib_type_get_method_by_param_count(type, name, parameter_count),
        name);
}

static void copy_text(char *destination, size_t size, const char *source) {
    if (!destination || size == 0) return;
    if (!source) source = "";
    snprintf(destination, size, "%s", source);
}

static bool field_read(patch_handle_t field, patch_handle_t object, void *value,
                       size_t size) {
    if (!field || !value || size == 0) return false;
    void *pointer = patchlib_field_get_pointer(field, object);
    if (!pointer) return false;
    memcpy(value, pointer, size);
    return true;
}

static patch_handle_t field_read_handle(patch_handle_t field,
                                        patch_handle_t object) {
    patch_handle_t value = PATCH_NULL;
    field_read(field, object, &value, sizeof(value));
    return value;
}

static bool field_read_bool(patch_handle_t field, patch_handle_t object) {
    bool value = false;
    field_read(field, object, &value, sizeof(value));
    return value;
}

static int field_read_int(patch_handle_t field, patch_handle_t object) {
    int value = 0;
    field_read(field, object, &value, sizeof(value));
    return value;
}

static bool field_write(patch_handle_t field, patch_handle_t object,
                        const void *value, size_t size) {
    if (!field || !value || size == 0) return false;
    void *pointer = patchlib_field_get_pointer(field, object);
    if (!pointer) return false;
    memcpy(pointer, value, size);
    return true;
}

static bool invoke_value(patch_handle_t method, patch_handle_t object,
                         void *result, size_t result_size, void **arguments) {
    uintptr_t storage[16];
    memset(storage, 0, sizeof(storage));
    if (!method || !patchlib_method_invoke_args(method, object, storage,
                                                arguments)) {
        return false;
    }
    if (result && result_size) memcpy(result, storage, result_size);
    return true;
}

static patch_handle_t invoke_handle(patch_handle_t method, patch_handle_t object,
                                    void **arguments) {
    patch_handle_t result = PATCH_NULL;
    invoke_value(method, object, &result, sizeof(result), arguments);
    return result;
}

static int invoke_int(patch_handle_t method, patch_handle_t object,
                      void **arguments) {
    uintptr_t result = 0;
    invoke_value(method, object, &result, sizeof(result), arguments);
    return (int)result;
}

static bool invoke_bool(patch_handle_t method, patch_handle_t object,
                        void **arguments) {
    uintptr_t result = 0;
    invoke_value(method, object, &result, sizeof(result), arguments);
    return result != 0;
}

static void invoke_void(patch_handle_t method, patch_handle_t object,
                        void **arguments) {
    invoke_value(method, object, NULL, 0, arguments);
}

static char *managed_string(patch_handle_t string) {
    if (!string) return NULL;
    return patchlib_string_cstr(string);
}

static void copy_managed_string(char *destination, size_t size,
                                patch_handle_t string) {
    char *value = managed_string(string);
    copy_text(destination, size, value ? value : "");
    free(value);
}

static patch_handle_t profile_handle(void) {
    patch_handle_t styles = field_read_handle(api.styles_instance, PATCH_NULL);
    return styles ? invoke_handle(api.active_profile, styles, NULL) : PATCH_NULL;
}

static void sync_profiles(patch_handle_t styles, bool for_save);
static void sync_active_profile(void);

static void profile_key_provider(char *output, size_t size, void *user) {
    (void)user;
    copy_text(output, size, "");
    patch_handle_t profile = profile_handle();
    if (profile) copy_managed_string(output, size,
                                     field_read_handle(api.profile_id, profile));
}

static void profile_key(char *output, size_t size) {
    button_profile_cache_get(&profile_cache, tick, profile_key_provider, NULL,
                             output, size);
}

static patch_handle_t gui_object(void) {
    return field_read_handle(api.gui_active, PATCH_NULL);
}

static patch_handle_t edit_object(void) {
    patch_handle_t gui = gui_object();
    return gui ? field_read_handle(api.gui_edit, gui) : PATCH_NULL;
}

static bool in_menu(void) {
    if (api.menu && patchlib_is_valid(api.menu)) {
        return field_read_bool(api.menu, PATCH_NULL);
    }
    return api.menu_getter && invoke_bool(api.menu_getter, PATCH_NULL, NULL);
}

static bool editing(void) {
    patch_handle_t edit = edit_object();
    return edit && field_read_bool(api.edit_enabled, edit);
}

static bool ui_blocked(void) {
    patch_handle_t gui = gui_object();
    patch_handle_t controller =
        gui ? field_read_handle(api.gui_runtime, gui) : PATCH_NULL;
    return !controller || invoke_bool(api.ui_open, controller, NULL);
}

/* 内核自己决定存档位置：工作目录下的 controls_bindings.dat，
 * 与桌面端键位存档同一个约定，Mod 和加载器都不用操心。 */
static const char *storage_root(void) {
    return (tefkernel_working_dir && tefkernel_working_dir[0])
               ? tefkernel_working_dir
               : "";
}

/* 启动时读一次。工作目录由库构造器在 il2cpp_init 之前发布，
 * 万一还没就绪就先返回，下一帧再试。 */
static void load_store(void) {
    if (store_loaded) return;
    const char *root = storage_root();
    if (!root[0]) return;
    store_loaded = true;
    if (!button_store_load(&state, root)) {
        BUTTON_LOG_WARN("[button-manager] binding configuration ignored");
        return;
    }
    BUTTON_LOG_INFO("[button-manager] store '%s': %zu bindings loaded", root,
                    state.bindings.count);
    sync_profiles(PATCH_NULL, false);
}

/* 编辑后落盘：安卓直接杀进程时游戏不会走保存回调，
 * 所以不等 VirtualControlsStyles_Layout.SaveConfiguration，每帧最多写一次。 */
static void save_store(void) {
    if (!bindings_dirty) return;
    load_store();
    const char *root = storage_root();
    if (!root[0]) return; /* 目录还没就绪，保留脏标记下次再写 */
    if (!button_store_save(&state, root)) {
        BUTTON_LOG_WARN("[button-manager] binding save failed");
        return;
    }
    bindings_dirty = false;
}

/* 只在数量真的变了时打一行，方便发现"谁把映射抹了"。 */
static void report_binding_delta(const char *what, size_t before) {
    if (state.bindings.count == before) return;
    BUTTON_LOG_INFO("[button-manager] %s: %zu -> %zu bindings", what, before,
                    state.bindings.count);
}

static bool contains(button_rect_t rect, float x, float y) {
    return rect.width > 0 && rect.height > 0 && x >= (float)rect.x &&
           y >= (float)rect.y && x < (float)(rect.x + rect.width) &&
           y < (float)(rect.y + rect.height);
}

static button_color_t make_color(int red, int green, int blue, int alpha) {
    button_color_t color;
    color.a = (unsigned char)alpha;
    color.b = (unsigned char)blue;
    color.g = (unsigned char)green;
    color.r = (unsigned char)red;
    return color;
}

static void group_slot(const char *slot, int index, char *output, size_t size) {
    snprintf(output, size, "%s::group:%d", slot ? slot : "", index);
}

static bool is_extension_action(int id) {
    return id >= PE_LAYOUT_BASE && id < PE_LAYOUT_BASE + BUTTON_STATE_MAX_ACTIONS;
}

static int setting_index(patch_handle_t setting) {
    const int kind = field_read_int(api.action_binding, setting);
    if (kind == 1) return -1;
    if (kind >= 2 && kind <= 5) return kind - 2;
    return -2;
}

static button_action_t *action_from_slot(int slot) {
    if (slot < 0 || slot >= BUTTON_STATE_MAX_ACTIONS) return NULL;
    for (size_t i = 0; i < state.action_count; ++i) {
        if (state.actions[i].native_slot == slot) return &state.actions[i];
    }
    return NULL;
}

static button_action_t *action_from_native_id(int id) {
    return is_extension_action(id) ? action_from_slot(id - PE_LAYOUT_BASE) : NULL;
}

static void custom_binding(patch_handle_t binding, int group_index, char *output,
                           size_t size) {
    copy_text(output, size, "");
    if (!binding) return;
    char slot[1024];
    copy_managed_string(slot, sizeof(slot),
                        field_read_handle(api.binding_slot, binding));
    if (slot[0] == '\0') return;

    int action = unbound_action;
    char lookup_slot[1024];
    if (group_index >= 0) {
        patch_handle_t groups =
            field_read_handle(api.binding_groups, binding);
        if (!groups || group_index >= 4 ||
            (size_t)group_index >= patchlib_array_length(groups) ||
            !patchlib_array_at(groups, (size_t)group_index, &action)) {
            return;
        }
        group_slot(slot, (group_index + 3) % 4, lookup_slot, sizeof(lookup_slot));
    } else {
        action = field_read_int(api.binding_action, binding);
        copy_text(lookup_slot, sizeof(lookup_slot), slot);
    }

    if (action != unbound_action && action != legacy_carrier_action &&
        !is_extension_action(action)) return;
    char profile[1024];
    profile_key(profile, sizeof(profile));
    const char *key = button_state_get_binding(&state, profile, lookup_slot);
    /* 旧版存盘残留的 27 仅在存在伴生绑定时识别为 Mod 动作。 */
    copy_text(output, size, key);
}


static int binding_index(int index) {
    /* 原版面板的四个选项依次写 GroupActions[1, 2, 3, 0]。 */
    return index < 0 ? index : (index + 1) % 4;
}

static patch_handle_t active_control(void) {
    return field_read_handle(api.active_control, PATCH_NULL);
}

static void active_slot(char *output, size_t size) {
    patch_handle_t binding = active_control();
    copy_text(output, size, "");
    if (binding) {
        copy_managed_string(output, size,
                            field_read_handle(api.binding_slot, binding));
    }
}

static void active_key(patch_handle_t setting, char *output, size_t size) {
    const int index = setting ? setting_index(setting) : -1;
    if (index == -2) {
        copy_text(output, size, "");
        return;
    }
    custom_binding(active_control(), binding_index(index), output, size);
}

static void setting_slot(patch_handle_t setting, char *output, size_t size) {
    char slot[1024];
    active_slot(slot, sizeof(slot));
    const int index = setting_index(setting);
    if (index >= 0 && slot[0] != '\0') {
        group_slot(slot, index, output, size);
    } else {
        copy_text(output, size, slot);
    }
}

/* 空壳诊断：编辑菜单打开时，把当前 profile 的原生槽位（SlotId + 动作值 + 命中
 * 到的映射）和已注册动作 key 打一次日志。用来区分三种情况：
 *   1. 存档没读到（看 store 那行的条数）；
 *   2. profile Id / SlotId 重启后变了（对比 mapped 与 slot 两行的字符串）；
 *   3. 槽位动作值被游戏改写（action 不是 28/27）。
 * 每个 profile 只打一次，正常游玩不会刷屏。 */
static char reported_profile[1024];

static void report_layout_once(void) {
    char profile[1024];
    profile_key(profile, sizeof(profile));
    if (profile[0] == '\0' || strcmp(profile, reported_profile) == 0) return;
    patch_handle_t handle = profile_handle();
    patch_handle_t controls =
        handle ? field_read_handle(api.profile_controls, handle) : PATCH_NULL;
    if (!controls) return;
    copy_text(reported_profile, sizeof(reported_profile), profile);

    const size_t count = patchlib_array_length(controls);
    size_t mapped = 0;
    for (size_t i = 0; i < state.bindings.count; ++i) {
        if (strcmp(state.bindings.items[i].profile, profile) == 0) ++mapped;
    }
    BUTTON_LOG_INFO(
        "[button-manager] profile '%s': %zu slots, %zu mappings, %zu actions",
        profile, count, mapped, state.action_count);

    for (size_t i = 0; i < count && i < 16; ++i) {
        patch_handle_t binding = PATCH_NULL;
        if (!patchlib_array_at(controls, i, &binding) || !binding) continue;
        const int action = field_read_int(api.binding_action, binding);
        if (action != unbound_action && action != legacy_carrier_action) continue;
        char slot[1024];
        copy_managed_string(slot, sizeof(slot),
                            field_read_handle(api.binding_slot, binding));
        char key[513];
        custom_binding(binding, -1, key, sizeof(key));
        BUTTON_LOG_INFO("[button-manager]   slot '%s' action %d -> '%s'", slot,
                        action, key);
    }
    for (size_t i = 0, shown = 0;
         i < state.bindings.count && shown < 16; ++i) {
        if (strcmp(state.bindings.items[i].profile, profile) != 0) continue;
        BUTTON_LOG_INFO("[button-manager]   mapped '%s' -> '%s'",
                        state.bindings.items[i].slot,
                        state.bindings.items[i].key);
        ++shown;
    }
    for (size_t i = 0; i < state.action_count && i < 16; ++i) {
        BUTTON_LOG_INFO("[button-manager]   action '%s'", state.actions[i].key);
    }
}

static bool extend_native_array(patch_handle_t field, patch_handle_t object,
                                size_t base, size_t element_size) {
    patch_handle_t array = field_read_handle(field, object);
    if (!array) return false;
    const size_t count = patchlib_array_length(array);
    const size_t target = (object ? PE_CONTROL_BASE : PE_LAYOUT_BASE) + BUTTON_STATE_MAX_ACTIONS;
    if ((count != base && count != target) ||
        patchlib_array_element_size(array) != element_size) return false;
    if (count == target) return true;
    patch_handle_t expanded = patchlib_array_resize(array, target, NULL);
    if (!expanded) return false;

    /* 每个新增布局动作都有独立的图标、输入编号和按钮样式。 */
    if (!object) {
        for (int i = 0; i < BUTTON_STATE_MAX_ACTIONS; ++i) {
            int value = field == api.quick_actions ? PE_QUICK_BASE + i :
                        field == api.control_types ? PE_CONTROL_BASE + i : 1;
            if (!patchlib_array_set(expanded, PE_LAYOUT_BASE + i, &value)) return false;
        }
    }
    void **destination = patchlib_field_get_pointer(field, object);
    if (!destination) return false;
    il2cpp_gc_wbarrier_set_field(object, destination, expanded);
    return true;
}

static bool prepare_native_tables(void) {
    if (!native_tables_ready) {
        il2cpp_runtime_class_init(api.controller_type);
        il2cpp_runtime_class_init(api.button_config_type);
        native_tables_ready =
            extend_native_array(api.button_styles, PATCH_NULL, PE_LAYOUT_BASE, sizeof(int)) &&
            extend_native_array(api.quick_actions, PATCH_NULL, PE_LAYOUT_BASE, sizeof(int)) &&
            extend_native_array(api.control_types, PATCH_NULL, PE_LAYOUT_BASE - 1, sizeof(int));
        if (native_tables_ready) BUTTON_LOG_INFO("[button-manager] native touch tables extended");
    }
    return native_tables_ready;
}

static bool prepare_native_controller(patch_handle_t controller) {
    return controller && prepare_native_tables() &&
        extend_native_array(api.was_pressed, controller, PE_CONTROL_BASE, sizeof(bool)) &&
        extend_native_array(api.scale, controller, PE_CONTROL_BASE, sizeof(float)) &&
        extend_native_array(api.pressed, controller, PE_CONTROL_BASE, sizeof(bool));
}

static bool rebound_prefix(patch_handle_t binding, void **arguments,
                           const patch_method_signature_t *signature, void *result) {
    (void)arguments;
    (void)signature;
    if (!binding || !result) return false;
    int id = field_read_int(api.binding_action, binding);
    if (!is_extension_action(id)) return false;
    button_action_t *action = action_from_native_id(id);
    /* 原版重映射表只认识内置动作。编辑器仍保留隐藏动作的绑定。 */
    *(int *)result = action && (action->visible || editing()) ? id : unbound_action;
    return true;
}

static void clear_native_slot(patch_handle_t controller, int slot) {
    if (!controller) return;
    const size_t index = PE_CONTROL_BASE + slot;
    const patch_handle_t fields[] = {api.pressed, api.was_pressed};
    bool off = false;
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        patch_handle_t array = field_read_handle(fields[i], controller);
        if (array && index < patchlib_array_length(array)) patchlib_array_set(array, index, &off);
    }
}

static patch_handle_t runtime_controller(void) {
    patch_handle_t gui = gui_object();
    return gui ? field_read_handle(api.gui_runtime, gui) : PATCH_NULL;
}

static void clear_input(void) {
    patch_handle_t controller = runtime_controller();
    for (size_t i = 0; i < state.action_count; ++i) {
        clear_native_slot(controller, state.actions[i].native_slot);
    }
    button_state_reset_input(&state);
}

static patch_handle_t sprite_batch(void) {
    return field_read_handle(api.batch, PATCH_NULL);
}

static void draw_rectangle(button_rect_t rect, button_color_t color) {
    patch_handle_t batch = sprite_batch();
    if (!batch || rect.width <= 0 || rect.height <= 0) return;
    typedef void (*draw_rect_fn_t)(void *, button_rect_t, button_color_t);
    draw_rect_fn_t draw =
        (draw_rect_fn_t)patchlib_method_get_pointer(api.rect);
    if (draw) draw(batch, rect, color);
}

static int utf8_length(const char *text) {
    int count = 0;
    for (const unsigned char *p = (const unsigned char *)text; p && *p; ++p) {
        if ((*p & 0xc0) != 0x80) ++count;
    }
    return count;
}

static void draw_text(const char *value, button_rect_t rect,
                      button_color_t color, bool center) {
    patch_handle_t batch = sprite_batch();
    if (!batch || !value || *value == '\0') return;
    const int characters = utf8_length(value);
    float scale = (float)(rect.width - 12) /
                  (float)((characters > 1 ? characters : 1) * 26);
    if (scale > 0.85f) scale = 0.85f;
    if (scale < 0.15f) scale = 0.15f;
    float x = (float)(rect.x + 8);
    if (center) {
        x = (float)rect.x + (float)rect.width / 2.0f -
            (float)characters * 26.0f * scale / 2.0f;
    }
    button_vec2_t position = {
        x, (float)rect.y + ((float)rect.height - 28.0f * scale) / 2.0f};
    patch_handle_t string = patchlib_string_create(value);
    if (!string) return;
    typedef button_vec2_t (*draw_text_fn_t)(void *, void *, button_vec2_t,
                                            button_color_t, float, float, float,
                                            int);
    draw_text_fn_t draw =
        (draw_text_fn_t)patchlib_method_get_pointer(api.text);
    if (draw) {
        draw(batch, string, position, color, scale, 0.0f, 0.0f, -1);
    }
    patchlib_free(string);
}

static bool draw_action_icon(const button_action_t *action,
                             button_rect_t rect) {
    if (!action || !action->icon_id[0] || rect.width <= 0 || rect.height <= 0) {
        return false;
    }
    patch_handle_t batch = sprite_batch();
    if (!batch) return false;
    const button_color_t tint =
        action->enabled ? make_color(255, 255, 255, 255)
                        : make_color(130, 135, 150, 255);
    button_image_draw(batch, action->icon_id, (float)rect.x, (float)rect.y,
                      (float)rect.width, (float)rect.height, &tint);
    int width = 0;
    int height = 0;
    return button_image_ready(action->icon_id, &width, &height);
}

static button_rect_t region_from_layout(patch_handle_t layout) {
    button_rect_t result = {0, 0, 0, 0};
    if (!layout || !api.get_region) return result;
    typedef button_rect_t (*region_fn_t)(void *);
    region_fn_t get =
        (region_fn_t)patchlib_method_get_pointer(api.get_region);
    if (get) result = get(layout);
    return result;
}

static button_rect_t transaction_region(patch_handle_t layout) {
    button_rect_t result = {0, 0, 0, 0};
    if (!layout || !api.transaction_region) return result;
    typedef button_rect_t (*region_fn_t)(void *);
    region_fn_t get =
        (region_fn_t)patchlib_method_get_pointer(api.transaction_region);
    if (get) result = get(layout);
    return result;
}

static button_native_options_t *native_options_find(patch_handle_t setting,
                                                    bool create) {
    for (size_t i = 0; i < BUTTON_MAX_NATIVE_OPTIONS; ++i) {
        if (native_options[i].used && native_options[i].setting == setting) {
            return &native_options[i];
        }
    }
    if (!create) return NULL;
    for (size_t i = 0; i < BUTTON_MAX_NATIVE_OPTIONS; ++i) {
        if (!native_options[i].used) {
            memset(&native_options[i], 0, sizeof(native_options[i]));
            native_options[i].used = true;
            native_options[i].setting = setting;
            button_scroll_window_init(&native_options[i].window);
            button_scroll_gesture_init(&native_options[i].gesture);
            return &native_options[i];
        }
    }
    return NULL;
}

static void release_native_option(button_native_options_t *entry) {
    if (!entry) return;
    if (entry->setting_pin && il2cpp_gchandle_free) {
        il2cpp_gchandle_free(entry->setting_pin);
    }
    if (entry->original_pin && il2cpp_gchandle_free) {
        il2cpp_gchandle_free(entry->original_pin);
    }
    if (entry->expanded_pin && il2cpp_gchandle_free) {
        il2cpp_gchandle_free(entry->expanded_pin);
    }
    memset(entry, 0, sizeof(*entry));
}

static void restore_native_options(void) {
    for (size_t i = 0; i < BUTTON_MAX_NATIVE_OPTIONS; ++i) {
        button_native_options_t *entry = &native_options[i];
        if (!entry->used) continue;
        if (entry->original) {
            field_write(api.control_options, entry->setting, &entry->original,
                        sizeof(entry->original));
        }
        release_native_option(entry);
    }
    scroll_claim_count = 0;
}

static void refresh_modules(void) {
    ++action_generation;
    restore_native_options();
    sync_profiles(PATCH_NULL, false);
}

static bool native_overlay_prefix(patch_handle_t setting, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result);
static bool native_option_prefix(patch_handle_t setting, void **arguments,
                                 const patch_method_signature_t *signature,
                                 void *result);
static void native_option_postfix(patch_handle_t setting, void **arguments,
                                  void *result,
                                  const patch_method_signature_t *signature);
static bool native_transaction_prefix(patch_handle_t instance, void **arguments,
                                      const patch_method_signature_t *signature,
                                      void *result);
static void native_transaction_postfix(patch_handle_t instance, void **arguments,
                                       void *result,
                                       const patch_method_signature_t *signature);
static bool scroll_overlay_prefix(patch_handle_t setting, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result);
static void scroll_overlay_postfix(patch_handle_t setting, void **arguments,
                                   void *result,
                                   const patch_method_signature_t *signature);
static bool scroll_over_prefix(patch_handle_t setting, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result);
static const char *action_label(const button_action_t *action) {
    const char *translated = terraria_language_manager_ui_text(action->name);
    return translated ? translated : action->name;
}

static bool native_name_prefix(patch_handle_t instance, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result);
static bool native_style_prefix(patch_handle_t instance, void **arguments,
                                const patch_method_signature_t *signature,
                                void *result);
static bool native_texture_prefix(patch_handle_t instance, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result);
static bool value_prefix(patch_handle_t setting, void **arguments,
                         const patch_method_signature_t *signature,
                         void *result);
static bool quick_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature,
                         void *result);
static void quick_postfix(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature);
static void profile_postfix(patch_handle_t instance, void **arguments, void *result,
                            const patch_method_signature_t *signature);
static bool share_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature, void *result);
static void share_postfix(patch_handle_t instance, void **arguments, void *result,
                          const patch_method_signature_t *signature);
static bool input_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature, void *result);
static void input_postfix(patch_handle_t instance, void **arguments, void *result,
                          const patch_method_signature_t *signature);
static bool touch_down_prefix(patch_handle_t instance, void **arguments,
                              const patch_method_signature_t *signature, void *result);
static void tick_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature);
static void poll_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature);
static bool dispatch_prefix(patch_handle_t instance, void **arguments,
                            const patch_method_signature_t *signature,
                            void *result);
static bool update_prefix(patch_handle_t setting, void **arguments,
                          const patch_method_signature_t *signature,
                          void *result);
static void change_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature);
static bool remove_slot_prefix(patch_handle_t instance, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result);
static void undo_snapshot(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature);
static bool undo_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result);
static bool redo_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result);
static void history_done(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature);
static void redo_clear(patch_handle_t instance, void **arguments, void *result,
                       const patch_method_signature_t *signature);
static void backup_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature);
static void cancel_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature);
static void history_postfix(patch_handle_t instance, void **arguments,
                            void *result,
                            const patch_method_signature_t *signature);
static bool save_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result);
static void save_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature);
static void reset_postfix(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature);
static void copy_postfix(patch_handle_t instance, void **arguments,
                         void *result,
                         const patch_method_signature_t *signature);
static void paste_postfix(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature);
static void default_postfix(patch_handle_t instance, void **arguments,
                            void *result,
                            const patch_method_signature_t *signature);

static bool add_hook(patch_handle_t target, prefix_callback_t prefix,
                     postfix_callback_t postfix) {
    if (!target || hook_count >= BUTTON_MAX_HOOKS) {
        copy_text(reason, sizeof(reason), "native hook capacity exhausted");
        return false;
    }
    patch_hook_id_t hook =
        patchlib_install_prepost_hook(target, prefix, postfix);
    if (hook == PATCH_HOOK_INVALID_ID) {
        copy_text(reason, sizeof(reason), "native control hook install failed");
        return false;
    }
    hooks[hook_count++] = hook;
    return true;
}

static bool resolve_api(void) {
    memset(&api, 0, sizeof(api));
    api.main = type_handle("Main", "Terraria");
    api.styles = type_handle("VirtualControlsStyles_Layout", "");
    api.binding = type_handle("VirtualControlsBinding_Layout", "");
    api.slot = type_handle("VirtualControlsHardwareConfigurationMapping_Layout",
                           "");
    api.slot_type = type_handle("VirtualControlsSlotTypeMapping_Layout", "");
    api.panel = type_handle("GUIVirtualInputControllerEdit_ControlPanel", "");
    api.setting =
        need_handle(patchlib_type_get_inner_type(api.panel,
                                                 "ControlPanelActionSetting"),
                    "ControlPanelActionSetting");
    api.quick = type_handle("GUIQuickActionButton", "");
    api.editor = type_handle("GUIVirtualInputControllerEdit", "");
    api.interface_edit = type_handle("GUIInterfaceEdit", "");
    api.cursor = type_handle("Cursor", "");
    api.manager = type_handle("CursorManager", "");

    if (!api.main || !api.styles || !api.binding || !api.slot || !api.slot_type ||
        !api.panel || !api.setting || !api.quick || !api.editor ||
        !api.interface_edit || !api.cursor || !api.manager) {
        return false;
    }

    api.batch = field_handle(api.main, "spriteBatch");
    api.width = method_handle(api.main, "get_screenWidth", 0);
    api.menu = patchlib_type_get_field(api.main, "gameMenu");
    if (!api.menu || !patchlib_is_valid(api.menu)) {
        api.menu = PATCH_NULL;
        api.menu_getter = method_handle(api.main, "get_gameMenu", 0);
    }
    if (!api.batch || !api.width || (!api.menu && !api.menu_getter)) {
        return false;
    }
    api.styles_instance = field_handle(api.styles, "Instance");
    api.active_profile = method_handle(api.styles, "get_ActiveProfile", 0);
    api.profiles = field_handle(api.styles, "Profiles");
    patch_handle_t profile = type_handle("VirtualControlsProfile_Layout", "");
    if (!profile) return false;
    api.profile_id = field_handle(profile, "Id");
    api.profile_controls = field_handle(profile, "Controls");
    api.profile_hardware = method_handle(profile, "get_HardwareConfig", 0);
    api.hardware_slots = field_handle(type_handle("VirtualControlsHardwareConfiguration_Layout", ""), "Slots");
    api.binding_slot = field_handle(api.binding, "SlotId");
    api.binding_action = field_handle(api.binding, "Action");
    api.binding_groups = field_handle(api.binding, "GroupActions");
    api.slot_id = field_handle(api.slot, "SlotId");
    api.slot_style = field_handle(api.slot, "Style");
    api.slot_kind = field_handle(api.slot_type, "ControlType");
    api.active_control = field_handle(api.panel, "ActiveControl");
    api.action_binding = field_handle(api.setting, "ActionBinding");
    api.control_options = field_handle(api.setting, "controlOptions");

    patch_handle_t pull_down = type_handle("GUIPulldownSetting", "");
    if (!pull_down) return false;
    api.selected_position = field_handle(pull_down, "selectedPosition");
    api.display_options = field_handle(pull_down, "displayOptions");
    patch_handle_t gui = type_handle("GUIInstance", "");
    if (!gui) return false;
    api.gui_active = field_handle(gui, "Active");
    api.gui_edit = field_handle(gui, "GUIInterfaceEdit");
    api.edit_enabled = field_handle(api.interface_edit, "Enabled");
    api.gui_runtime = field_handle(gui, "GUIVirtualInputController");
    patch_handle_t controller = type_handle("GUIVirtualInputController", "");
    if (!controller) return false;
    api.controller_type = controller;
    api.ui_open = method_handle(controller, "get_InGameUIOpen", 0);
    api.button_config_type = type_handle("VirtualControlsButtonConfiguration_Layout", "");
    api.button_styles = field_handle(api.button_config_type, "ButtonStyles");
    api.button_config = method_handle(api.slot_type, "get_ButtonConfiguration", 0);
    api.green_layout = field_handle(api.button_config_type, "GreenLayout");
    patch_handle_t button_layout = type_handle("Button_Layout", "");
    api.slot_anchor = field_handle(api.slot, "AnchorControl");
    api.slot_location = field_handle(api.slot, "Location");
    api.layout_anchor = field_handle(button_layout, "AnchorControl");
    api.layout_location = field_handle(button_layout, "Location");
    api.slot_multi = field_handle(api.slot, "MultiTouch");
    api.hit_test = method_handle(api.quick, "IsCursorOver", 2);
    api.quick_actions = field_handle(controller, "QuickActionControlFromLayoutControl");
    api.control_types = field_handle(controller, "ButtonControlFromLayoutControl");
    api.pressed = field_handle(controller, "Pressed");
    api.was_pressed = field_handle(controller, "WasPressed");
    api.scale = field_handle(controller, "Scale");
    api.group_states = field_handle(controller, "GroupStates");
    api.group_pressed_index = field_handle(
        need_handle(patchlib_type_get_inner_type(controller, "GroupControlState"),
                    "GroupControlState"), "pressedIndex");
    api.group_lookup = method_handle(patchlib_field_get_type_handle(api.group_states),
                                     "TryGetValue", 2);

    api.manager_instance = field_handle(api.manager, "Instance");
    api.cursor_id = field_handle(api.cursor, "Id");
    api.cursor_pos = field_handle(api.cursor, "Position");
    api.cursor_down = field_handle(api.cursor, "Down");
    api.cursor_old = field_handle(api.cursor, "WasDown");
    api.cursor_ignore = field_handle(api.cursor, "Ignore");
    api.cursor_world = field_handle(api.cursor, "IgnoreForWorld");

    patch_handle_t utils = type_handle("Utils", "Terraria");
    if (!utils) return false;
    api.rect = method_handle(utils, "DrawInvBG", 3);
    api.text = method_handle(utils, "DrawBorderString", 8);
    api.get_region = method_handle(api.quick, "GetRegionWithoutPicking", 1);
    api.draw_frame = method_handle(api.quick, "DrawFrame", 5);
    /* 原生按钮的按下/禁用外观由静态强制状态驱动 */
    api.quick_force = field_handle(api.quick, "ForceOverrideState");
    api.quick_state = field_handle(api.quick, "ForcedState");
    patch_handle_t transaction = type_handle("GUITransactionButton", "");
    if (!transaction) return false;
    api.transaction_region = method_handle(transaction, "GetRegion", 1);
    patch_handle_t grid = type_handle("ItemGrid_Layout", "");
    if (!grid) return false;
    api.grid_horizontal = field_handle(grid, "Horizontal");
    api.grid_line_count = field_handle(grid, "ItemLineCount");
    patch_handle_t xna_runner = type_handle("XNAUnityRunner", "");
    if (!xna_runner) return false;
    api.adjust = method_handle(xna_runner, "AdjustRealScreenForUI", 1);
    api.count = method_handle(api.manager, "GetNumCursors", 0);
    api.at = method_handle(api.manager, "GetCursor", 1);
    api.update_value = method_handle(api.setting, "UpdateValue", 1);
    api.close_options = method_handle(pull_down, "CloseOptions", 0);
    api.is_over_options = method_handle(api.setting, "IsOverOptions", 1);
    api.add_undo = method_handle(api.interface_edit, "AddControlUndo", 0);
    api.has_undo = method_handle(api.interface_edit, "HasUndo", 0);
    api.has_redo = method_handle(api.interface_edit, "HasRedo", 0);

    return reason[0] == '\0' || strcmp(reason, "native touch bindings require Android arm64") == 0;
}

static bool native_overlay_prefix(patch_handle_t setting, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result) {
    (void)arguments;
    (void)signature;
    if (!ready || setting_index(setting) == -2) return false;
    patch_handle_t options =
        field_read_handle(api.control_options, setting);
    if (!options) return false;

    button_native_options_t *entry = native_options_find(setting, true);
    if (!entry) return false;
    if (!entry->setting_pin) {
        entry->setting_pin = il2cpp_gchandle_new(setting, false);
        entry->original_pin = il2cpp_gchandle_new(options, false);
        if (!entry->setting_pin || !entry->original_pin) return false;
        entry->original = options;
    }

    if (options != entry->original && options != entry->expanded) {
        if (entry->original_pin && il2cpp_gchandle_free) {
            il2cpp_gchandle_free(entry->original_pin);
        }
        entry->original = options;
        entry->original_pin = il2cpp_gchandle_new(options, false);
        if (!entry->original_pin) return false;
        entry->cell_count = 0;
        button_scroll_gesture_cancel(&entry->gesture);
        entry->last_draw = 0;
    }

    const size_t original_count = patchlib_array_length(entry->original);
    entry->window.total = (int)original_count + (int)state.action_count;
    button_scroll_window_clamp(&entry->window);

    if (entry->expanded && entry->built_row == entry->window.row &&
        entry->built_columns == entry->window.columns &&
        entry->built_rows == entry->window.rows &&
        entry->built_total == entry->window.total &&
        entry->built_generation == action_generation &&
        entry->built_horizontal == entry->window.horizontal) {
        field_write(api.control_options, setting, &entry->expanded,
                    sizeof(entry->expanded));
        char key[513];
        active_key(setting, key, sizeof(key));
        button_action_t *action = button_state_find_action_by_key(&state, key);
        if (action && result) {
            *(int *)result = PE_LAYOUT_BASE + action->native_slot;
            return true;
        }
        return false;
    }

    int length = button_scroll_window_capacity(&entry->window);
    if (length > entry->window.total) length = entry->window.total;
    patch_handle_t expanded =
        patchlib_array_resize(entry->original, (size_t)length, NULL);
    if (!expanded) return false;

    for (int cell = 0; cell < length; ++cell) {
        const int source = button_scroll_window_source(&entry->window, cell);
        int value = empty_option;
        if (source >= 0 && (size_t)source < original_count) {
            if (!patchlib_array_at(entry->original, (size_t)source, &value)) {
                return false;
            }
        } else if (source >= 0 &&
                   (size_t)(source - (int)original_count) < state.action_count) {
            value = PE_LAYOUT_BASE + state.actions[source - (int)original_count].native_slot;
        }
        if (!patchlib_array_set(expanded, (size_t)cell, &value)) return false;
    }

    void *pin = il2cpp_gchandle_new(expanded, false);
    if (!pin) return false;
    if (entry->expanded_pin && il2cpp_gchandle_free) {
        il2cpp_gchandle_free(entry->expanded_pin);
    }
    entry->expanded = expanded;
    entry->expanded_pin = pin;
    entry->built_row = entry->window.row;
    entry->built_columns = entry->window.columns;
    entry->built_rows = entry->window.rows;
    entry->built_total = entry->window.total;
    entry->built_generation = action_generation;
    entry->built_horizontal = entry->window.horizontal;
    field_write(api.control_options, setting, &expanded, sizeof(expanded));

    char key[513];
    active_key(setting, key, sizeof(key));
    button_action_t *action = button_state_find_action_by_key(&state, key);
    if (action && result) {
        *(int *)result = PE_LAYOUT_BASE + action->native_slot;
        return true;
    }
    return false;
}

static void push_change(const char *profile, const char *slot) {
    if (change_count >= BUTTON_MAX_CHANGES) {
        memmove(&changes[0], &changes[1],
                (BUTTON_MAX_CHANGES - 1) * sizeof(changes[0]));
        --change_count;
    }
    button_change_t *change = &changes[change_count++];
    copy_text(change->profile, sizeof(change->profile), profile);
    copy_text(change->slot, sizeof(change->slot), slot);
}

/* 读原生槽位当前的动作值，用来判断 UpdateValue 是真的改键，
 * 还是游戏把现有值重新写一遍。 */
static int current_native_value(int index) {
    patch_handle_t binding = active_control();
    if (!binding) return empty_option;
    if (index >= 0) {
        patch_handle_t groups =
            field_read_handle(api.binding_groups, binding);
        int value = unbound_action;
        if (!groups || index >= 4 ||
            (size_t)index >= patchlib_array_length(groups) ||
            !patchlib_array_at(groups, (size_t)binding_index(index), &value)) {
            return empty_option;
        }
        return value;
    }
    return field_read_int(api.binding_action, binding);
}

static bool update_prefix(patch_handle_t setting, void **arguments,
                          const patch_method_signature_t *signature,
                          void *result) {
    (void)signature;
    (void)result;
    push_change("", ""); /* UpdateValue 和 RemoveSlot 共用后置。 */
    if (!arguments || !arguments[0]) return false;
    const int requested = *(int *)arguments[0];
    const int index = setting_index(setting);
    button_action_t *action = action_from_native_id(requested);
    if (requested == empty_option ||
        (is_extension_action(requested) && (!action || index == -2 || !prepare_native_tables()))) {
        return true;
    }
    if (index != -2 && requested != current_native_value(index)) {
        char profile[1024];
        char slot[1024];
        profile_key(profile, sizeof(profile));
        setting_slot(setting, slot, sizeof(slot));
        if (profile[0] && slot[0]) {
            if (action) {
                if (!button_state_set_binding(&state, profile, slot, action->key)) return true;
            } else {
                button_state_erase_binding(&state, profile, slot);
            }
            bindings_dirty = true;
        } else if (action) {
            return true;
        }
    }
    /* 由原版写 Action / GroupActions，并记录原版撤销快照。 */
    return false;
}

static void change_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    if (change_count == 0) return;
    const button_change_t change = changes[--change_count];
    if (change.profile[0] == '\0') return;
    const bool had_mapping =
        button_state_get_binding(&state, change.profile, change.slot)[0] != '\0';
    button_state_erase_binding(&state, change.profile, change.slot);
    for (int i = 0; i < 4; ++i) {
        char slot[1024];
        group_slot(change.slot, i, slot, sizeof(slot));
        button_state_erase_binding(&state, change.profile, slot);
    }
    if (had_mapping) {
        BUTTON_LOG_INFO("[button-manager] unbind '%s' slot '%s'",
                        change.profile, change.slot);
    }
    bindings_dirty = true;
}

static bool remove_slot_prefix(patch_handle_t instance, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    char slot[1024] = "";
    if (arguments && arguments[0]) {
        const int index = *(int *)arguments[0];
        patch_handle_t profile = profile_handle();
        patch_handle_t controls =
            profile ? field_read_handle(api.profile_controls, profile)
                    : PATCH_NULL;
        if (controls && index >= 0 &&
            (size_t)index < patchlib_array_length(controls)) {
            patch_handle_t binding = PATCH_NULL;
            patchlib_array_at(controls, (size_t)index, &binding);
            if (binding) {
                copy_managed_string(
                    slot, sizeof(slot),
                    field_read_handle(api.binding_slot, binding));
            }
        }
    }
    if (slot[0] != '\0') {
        char profile[1024];
        profile_key(profile, sizeof(profile));
        push_change(profile, slot);
    } else {
        push_change("", "");
    }
    return false;
}

static void undo_snapshot(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    if (!history_transition) button_state_snapshot(&state);
}

static bool undo_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result) {
    (void)arguments;
    (void)signature;
    (void)result;
    history_transition = true;
    const size_t before = state.bindings.count;
    if (invoke_bool(api.has_undo, instance, NULL)) button_state_undo(&state);
    report_binding_delta("undo", before);
    return false;
}

static bool redo_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result) {
    (void)arguments;
    (void)signature;
    (void)result;
    history_transition = true;
    const size_t before = state.bindings.count;
    if (invoke_bool(api.has_redo, instance, NULL)) button_state_redo(&state);
    report_binding_delta("redo", before);
    return false;
}

static void history_done(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    history_transition = false;
    bindings_dirty = true;
    sync_active_profile();
}

static void redo_clear(patch_handle_t instance, void **arguments, void *result,
                       const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    if (!history_transition) button_state_clear_redo(&state);
}

static void backup_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    button_state_begin_edit(&state);
    clear_input();
}

static void cancel_postfix(patch_handle_t instance, void **arguments,
                           void *result,
                           const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    const size_t before = state.bindings.count;
    button_state_cancel_edit(&state);
    sync_profiles(PATCH_NULL, false);
    clear_input();
    bindings_dirty = true;
    report_binding_delta("cancel edit", before);
}

static void history_postfix(patch_handle_t instance, void **arguments,
                            void *result,
                            const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    button_state_clear_history(&state);
}

static bool save_prefix(patch_handle_t instance, void **arguments,
                        const patch_method_signature_t *signature, void *result) {
    (void)arguments;
    (void)signature;
    (void)result;
    sync_profiles(instance, true);
    return false;
}

static void save_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    bindings_dirty = true;
    save_store();
    sync_profiles(instance, false);
    button_profile_cache_invalidate(&profile_cache);
}

/* 游戏每次启动都会自己调用 SetAllConfigurationsToDefault 重建内置默认配置，
 * 那不是玩家操作，所以这里不能动 Mod 的槽位映射 —— 否则每次启动都会把映射抹掉。
 * 玩家真正能清掉映射的路径是：编辑器里的 RestoreDefaults（default_postfix）、
 * 删除槽位（remove_slot_prefix）、给槽位改绑原生动作（change_postfix）。 */
static void reset_postfix(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    if (editing()) {
        BUTTON_LOG_INFO(
            "[button-manager] layout reset while editing, bindings kept");
    }
    clear_input();
    button_profile_cache_invalidate(&profile_cache);
    sync_profiles(instance, false);
}

static void copy_postfix(patch_handle_t instance, void **arguments,
                         void *result,
                         const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    char profile[1024];
    profile_key(profile, sizeof(profile));
    button_state_copy_profile(&state, profile);
}

static void paste_postfix(patch_handle_t instance, void **arguments,
                          void *result,
                          const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    char profile[1024];
    profile_key(profile, sizeof(profile));
    const size_t before = state.bindings.count;
    button_state_paste_profile(&state, profile);
    sync_active_profile();
    clear_input();
    bindings_dirty = true;
    report_binding_delta("paste profile", before);
    button_profile_cache_invalidate(&profile_cache);
}

static void default_postfix(patch_handle_t instance, void **arguments,
                            void *result,
                            const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    char profile[1024];
    profile_key(profile, sizeof(profile));
    const size_t before = state.bindings.count;
    button_state_clear_profile(&state, profile);
    sync_active_profile();
    clear_input();
    bindings_dirty = true;
    report_binding_delta("restore defaults", before);
    button_profile_cache_invalidate(&profile_cache);
}

static void uninstall_hooks(void) {
    while (hook_count > 0) {
        patchlib_uninstall_hook(hooks[--hook_count]);
    }
}

static void install_manager(void) {
#if !defined(__aarch64__)
    copy_text(reason, sizeof(reason),
              "native touch bindings require Android arm64");
    return;
#else
    if (ready) return;
    reason[0] = '\0';
    button_profile_cache_init(&profile_cache);
    if (!il2cpp_gchandle_new || !il2cpp_gchandle_free || !il2cpp_runtime_class_init ||
        !il2cpp_gc_wbarrier_set_field) {
        copy_text(reason, sizeof(reason),
                  "IL2CPP GC retention API unavailable");
        return;
    }
    if (!resolve_api()) {
        if (reason[0] == '\0') {
            copy_text(reason, sizeof(reason), "native control API unavailable");
        }
        return;
    }

    patch_handle_t setting_type = api.setting;
    patch_handle_t transaction = type_handle("GUITransactionButton", "");
    patch_handle_t editor = api.editor;
    patch_handle_t controller = type_handle("GUIVirtualInputController", "");
    patch_handle_t cursor_layer = type_handle("CursorInputLayer", "");
    if (!transaction || !controller || !cursor_layer) {
        uninstall_hooks();
        return;
    }

    bool ok =
        add_hook(method_handle(setting_type, "GetControlType", 0),
                 native_overlay_prefix, NULL) &&
        add_hook(method_handle(setting_type, "PulldownOptionDraw", 4),
                 native_option_prefix, native_option_postfix) &&
        add_hook(method_handle(transaction, "Draw", 9),
                 native_transaction_prefix, native_transaction_postfix) &&
        add_hook(method_handle(setting_type, "DrawOverlay", 0),
                 scroll_overlay_prefix, scroll_overlay_postfix) &&
        add_hook(api.is_over_options, scroll_over_prefix, NULL) &&
        add_hook(method_handle(editor, "GetControlName", 1),
                 native_name_prefix, NULL) &&
        add_hook(method_handle(editor, "GetButtonControlSubStyle", 1),
                 native_style_prefix, NULL) &&
        add_hook(method_handle(editor, "GetControlTextureFrame", 3),
                 native_texture_prefix, NULL) &&
        add_hook(method_handle(setting_type, "GetValue", 0), value_prefix,
                 NULL) &&
        add_hook(api.update_value, update_prefix, change_postfix) &&
        add_hook(method_handle(editor, "RemoveSlot", 1), remove_slot_prefix,
                 change_postfix) &&
        add_hook(method_handle(api.styles, "SetActiveProfile", 1), NULL, profile_postfix) &&
        add_hook(method_handle(api.styles, "LoadConfiguration", 1), NULL, profile_postfix) &&
        add_hook(method_handle(api.styles, "GetShareCode", 1), share_prefix, share_postfix) &&
        add_hook(method_handle(controller, "Update", 1), input_prefix, input_postfix) &&
        add_hook(method_handle(controller, "HandleTouchCursorDown", 3), touch_down_prefix, NULL) &&
        add_hook(method_handle(api.binding, "get_ReboundAction", 0), rebound_prefix, NULL) &&
        add_hook(method_handle(api.quick, "Draw", 6), quick_prefix,
                 quick_postfix) &&
        add_hook(method_handle(api.manager, "UpdateCursorList", 0), NULL,
                 poll_postfix) &&
        add_hook(method_handle(cursor_layer, "UpdateCursor", 1),
                 dispatch_prefix, NULL) &&
        add_hook(method_handle(api.main, "Update", 1), NULL, tick_postfix) &&
        add_hook(api.add_undo, NULL, undo_snapshot) &&
        add_hook(method_handle(api.interface_edit, "ControlUndo", 0),
                 undo_prefix, history_done) &&
        add_hook(method_handle(api.interface_edit, "ControlRedo", 0),
                 redo_prefix, history_done) &&
        add_hook(method_handle(api.interface_edit, "Backup", 0), NULL,
                 backup_postfix) &&
        add_hook(method_handle(api.interface_edit, "CancelChanges", 0), NULL,
                 cancel_postfix) &&
        add_hook(method_handle(api.interface_edit, "ClearControlUndoRedo", 0),
                 NULL, history_postfix) &&
        add_hook(method_handle(api.interface_edit, "ClearControlRedo", 0), NULL,
                 redo_clear) &&
        add_hook(method_handle(api.interface_edit, "RestoreBackup", 0), NULL,
                 cancel_postfix) &&
        add_hook(method_handle(api.interface_edit, "CopyProfile", 0), NULL,
                 copy_postfix) &&
        add_hook(method_handle(api.interface_edit, "PasteProfile", 0), NULL,
                 paste_postfix) &&
        add_hook(method_handle(api.interface_edit, "RestoreDefaults", 0), NULL,
                 default_postfix) &&
        add_hook(method_handle(api.styles, "SaveConfiguration", 1), save_prefix,
                 save_postfix) &&
        add_hook(method_handle(api.styles, "SetAllConfigurationsToDefault", 0),
                 NULL, reset_postfix);

    if (!ok) {
        uninstall_hooks();
        clear_input();
        button_image_clear();
        return;
    }
    ready = true;
    reason[0] = '\0';
    load_store();
    BUTTON_LOG_INFO("[button-manager] installed %zu native hooks", hook_count);
#endif
}

static void shutdown_manager(void) {
    sync_profiles(PATCH_NULL, true);
    uninstall_hooks();
    ready = false;
    restore_native_options();
    clear_input();
    quick_drawing_count = 0;
    native_action_draw_count = 0;
    change_count = 0;
    native_tables_ready = false;
    input_updates = false;
    history_transition = false;
    save_store();
    button_profile_cache_invalidate(&profile_cache);
    button_image_clear();
    reason[0] = '\0';
    copy_text(reason, sizeof(reason), "native touch bindings are shut down");
    store_loaded = false;
    bindings_dirty = false;
    reported_profile[0] = '\0';
    button_state_destroy(&state);
    button_state_init(&state);
}

/* 存档位置由内核统一管理（工作目录），这里保留入口只是为了让既有加载器的
 * 接口探测不失败；传入的目录会被忽略，绑定的生命周期不归 Mod 管。 */
static void configure_storage(const char *directory) {
    (void)directory;
    static bool reported;
    if (reported) return;
    reported = true;
    BUTTON_LOG_INFO(
        "[button-manager] storage is managed by the kernel; directory ignored");
}

bool terraria_button_manager_available(void) {
    return ready;
}

const char *terraria_button_manager_error(void) {
    return reason;
}

void terraria_button_manager_configure_storage(const char *directory) {
    configure_storage(directory);
}

void terraria_button_manager_install(void) {
    install_manager();
}

void terraria_button_manager_shutdown(void) {
    shutdown_manager();
}

/* Colon cannot occur in either validated component, so scopes cannot alias. */
static bool button_scope_key(const terraria_button_scope_t *scope, char output[130]) {
    if (!scope || !button_state_valid_id(scope->modloader_id) ||
        !button_state_valid_id(scope->mod_id)) return false;
    snprintf(output, 130, "%s:%s", scope->modloader_id, scope->mod_id);
    return true;
}

bool terraria_button_manager_register(const terraria_button_desc_t *desc) {
    char owner[130];
    if (!desc || !button_scope_key(&desc->scope, owner)) return false;
    if (!ready || !desc->id || !desc->name ||
        !button_state_valid_id(desc->id) ||
        button_state_find_action(&state, owner, desc->id)) {
        return false;
    }
    if (!prepare_native_tables()) {
        copy_text(reason, sizeof(reason), "native touch table expansion failed");
        return false;
    }

    char icon_id[768] = "";
    if (desc->icon) {
        snprintf(icon_id, sizeof(icon_id), "%s@buttons.%s.%llu", owner,
                 desc->id, ++image_serial);
        if (!button_image_request(icon_id, desc->icon->rgba, desc->icon->size,
                                  desc->icon->width, desc->icon->height)) {
            copy_text(reason, sizeof(reason), "invalid or full button icon cache");
            return false;
        }
    }

    if (!button_state_register_action(&state, owner, desc->id,
                                      desc->name, "", icon_id,
                                      desc->show_label)) {
        if (icon_id[0]) button_image_release(icon_id);
        return false;
    }
    button_action_t *registered = button_state_find_action(&state, owner, desc->id);
    copy_text(registered->modloader_id, sizeof(registered->modloader_id), desc->scope.modloader_id);
    copy_text(registered->mod_id, sizeof(registered->mod_id), desc->scope.mod_id);
    refresh_modules();
    return true;
}

bool terraria_button_manager_register_control(const terraria_button_control_desc_t *desc) {
    if (!desc || !terraria_button_manager_register(&desc->button)) return false;
    char owner[130];
    button_scope_key(&desc->button.scope, owner);
    button_action_t *action = button_state_find_action(&state, owner, desc->button.id);
    action->on_press = desc->on_press;
    action->on_release = desc->on_release;
    action->user = desc->user;
    return true;
}

bool terraria_button_manager_unregister(const terraria_button_scope_t *scope, const char *id) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    if (!id) return false;
    button_action_t *action = button_state_find_action(&state, owner, id);
    if (!action) return false;
    if (action->icon_id[0]) button_image_release(action->icon_id);
    clear_native_slot(runtime_controller(), action->native_slot);
    if (!button_state_unregister_action(&state, owner, id)) return false;
    refresh_modules();
    return true;
}

void terraria_button_manager_unregister_owner(const terraria_button_scope_t *scope) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return;
    for (size_t i = 0; i < state.action_count;) {
        if (strcmp(state.actions[i].owner, owner) == 0) {
            char id[65];
            copy_text(id, sizeof(id), state.actions[i].id);
            terraria_button_manager_unregister(scope, id);
        } else {
            ++i;
        }
    }
}

bool terraria_button_manager_down(const terraria_button_scope_t *scope, const char *id) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    if (!ready) return false;
    return button_state_is_held(
        button_state_find_action(&state, owner, id));
}

bool terraria_button_manager_pressed(const terraria_button_scope_t *scope, const char *id) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    if (!ready) return false;
    return button_state_consume_pressed(
        button_state_find_action(&state, owner, id));
}

bool terraria_button_manager_released(const terraria_button_scope_t *scope, const char *id) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    if (!ready) return false;
    return button_state_consume_released(
        button_state_find_action(&state, owner, id));
}

bool terraria_button_manager_set_enabled(const terraria_button_scope_t *scope, const char *id,
                                         bool value) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    button_action_t *action = button_state_find_action(&state, owner, id);
    if (!button_state_set_action_enabled(action, value)) return false;
    if (!value) clear_native_slot(runtime_controller(), action->native_slot);
    return true;
}

bool terraria_button_manager_set_visible(const terraria_button_scope_t *scope, const char *id,
                                         bool value) {
    char owner[130];
    if (!button_scope_key(scope, owner)) return false;
    button_action_t *action = button_state_find_action(&state, owner, id);
    if (!button_state_set_action_visible(action, value)) return false;
    if (!value) clear_native_slot(runtime_controller(), action->native_slot);
    return true;
}

static bool native_option_prefix(patch_handle_t setting, void **arguments,
                                 const patch_method_signature_t *signature,
                                 void *result) {
    (void)signature;
    (void)result;
    const int cell = arguments && arguments[1] ? *(int *)arguments[1] : -1;
    if (native_action_draw_count < BUTTON_MAX_DRAW_STACK) {
        native_action_draws[native_action_draw_count++] =
            (button_native_action_draw_t){setting, cell};
    }
    button_native_options_t *entry = native_options_find(setting, false);
    if (!entry || cell < 0) return false;

    patch_handle_t grid =
        arguments && arguments[0] ? *(patch_handle_t *)arguments[0] : PATCH_NULL;
    if (grid && cell == 0) {
        const bool horizontal = field_read_bool(api.grid_horizontal, grid);
        int lines = field_read_int(api.grid_line_count, grid);
        if (lines < 1) lines = 1;
        if (lines > 27) lines = 27;
        const int columns = horizontal ? lines : (27 / lines > 0 ? 27 / lines : 1);
        const int rows = horizontal ? (27 / lines > 0 ? 27 / lines : 1) : lines;
        if (columns != entry->window.columns || rows != entry->window.rows ||
            horizontal != entry->window.horizontal) {
            button_scroll_window_configure(&entry->window, columns, rows,
                                           horizontal);
            button_scroll_gesture_cancel(&entry->gesture);
            entry->last_draw = 0;
        }
    }

    int action = empty_option;
    patch_handle_t array =
        field_read_handle(api.control_options, setting);
    if (array && (size_t)cell < patchlib_array_length(array)) {
        patchlib_array_at(array, (size_t)cell, &action);
    }
    if ((size_t)cell >= BUTTON_MAX_NATIVE_CELLS) return false;
    if ((size_t)cell >= entry->cell_count) {
        memset(&entry->cells[entry->cell_count], 0,
               ((size_t)cell + 1 - entry->cell_count) * sizeof(entry->cells[0]));
        for (size_t i = entry->cell_count; i <= (size_t)cell; ++i) {
            entry->cell_ids[i] = empty_option;
        }
        entry->cell_count = (size_t)cell + 1;
    }
    entry->cell_ids[cell] = action;
    return action == empty_option;
}

static void native_option_postfix(patch_handle_t setting, void **arguments,
                                  void *result,
                                  const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    if (native_action_draw_count == 0) return;
    button_native_action_draw_t draw =
        native_action_draws[--native_action_draw_count];
    button_native_options_t *entry = native_options_find(draw.setting, false);
    if (entry && entry->block_until >= tick) {
        const int selected = 0;
        field_write(api.selected_position, draw.setting, &selected,
                    sizeof(selected));
    }
    (void)setting;
}

static bool native_transaction_prefix(patch_handle_t instance, void **arguments,
                                      const patch_method_signature_t *signature,
                                      void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (native_action_draw_count == 0 || !arguments || !arguments[0]) {
        return false;
    }
    button_native_action_draw_t draw =
        native_action_draws[native_action_draw_count - 1];
    button_native_options_t *entry = native_options_find(draw.setting, false);
    if (!entry || draw.cell < 0 ||
        (size_t)draw.cell >= entry->cell_count) {
        return false;
    }
    patch_handle_t layout = *(patch_handle_t *)arguments[0];
    entry->cells[draw.cell] = transaction_region(layout);
    return false;
}

static void native_transaction_postfix(patch_handle_t instance, void **arguments,
                                       void *result,
                                       const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)signature;
    if (!result || native_action_draw_count == 0) return;
    button_native_action_draw_t draw =
        native_action_draws[native_action_draw_count - 1];
    button_native_options_t *entry = native_options_find(draw.setting, false);
    if (entry && entry->block_until >= tick) *(int *)result = 1;
}

static bool scroll_overlay_prefix(patch_handle_t setting, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result) {
    (void)arguments;
    (void)signature;
    (void)result;
    button_native_options_t *entry = native_options_find(setting, false);
    if (entry) {
        entry->cell_count = 0;
        if (!field_read_bool(api.display_options, setting)) {
            button_scroll_gesture_cancel(&entry->gesture);
            entry->last_draw = 0;
        }
    }
    return false;
}

static void scroll_overlay_postfix(patch_handle_t setting, void **arguments,
                                   void *result,
                                   const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    button_native_options_t *entry = native_options_find(setting, false);
    if (!entry) return;
    if (!field_read_bool(api.display_options, setting) ||
        entry->cell_count == 0) {
        button_scroll_gesture_cancel(&entry->gesture);
        entry->last_draw = 0;
        return;
    }

    button_rect_t bounds = {0, 0, 0, 0};
    for (size_t i = 0; i < entry->cell_count; ++i) {
        const button_rect_t cell = entry->cells[i];
        if (cell.width <= 0 || cell.height <= 0) continue;
        if (bounds.width == 0) {
            bounds = cell;
        } else {
            const int right =
                bounds.x + bounds.width > cell.x + cell.width
                    ? bounds.x + bounds.width
                    : cell.x + cell.width;
            const int bottom =
                bounds.y + bounds.height > cell.y + cell.height
                    ? bounds.y + bounds.height
                    : cell.y + cell.height;
            bounds.x = bounds.x < cell.x ? bounds.x : cell.x;
            bounds.y = bounds.y < cell.y ? bounds.y : cell.y;
            bounds.width = right - bounds.x;
            bounds.height = bottom - bounds.y;
        }
    }
    if (bounds.width <= 0 || bounds.height <= 0) {
        entry->last_draw = 0;
        return;
    }

    entry->bounds = bounds;
    entry->last_draw = tick;
    entry->pitch = (float)bounds.height / (float)entry->window.rows;
    for (size_t i = 1; i < entry->cell_count; ++i) {
        if (entry->cells[i].y > entry->cells[0].y &&
            entry->cells[i].x == entry->cells[0].x) {
            entry->pitch =
                (float)(entry->cells[i].y - entry->cells[0].y);
            break;
        }
    }
    if (button_scroll_window_max_row(&entry->window) == 0) {
        memset(&entry->rail, 0, sizeof(entry->rail));
        return;
    }

    int width = bounds.height / entry->window.rows / 5;
    if (width < 8) width = 8;
    if (width > 16) width = 16;
    const int screen = invoke_int(api.width, PATCH_NULL, NULL);
    int rail_x = bounds.x + bounds.width + 4;
    if (rail_x < 0) rail_x = 0;
    if (rail_x > screen - width && screen > width) rail_x = screen - width;
    entry->rail = (button_rect_t){rail_x, bounds.y, width, bounds.height};
    draw_rectangle(entry->rail, make_color(28, 38, 68, 235));

    const int thumb =
        button_scroll_window_thumb_size(&entry->window, entry->rail.height);
    const int travel = entry->rail.height - thumb;
    const int max_row = button_scroll_window_max_row(&entry->window);
    const int y =
        entry->rail.y +
        (int)lroundf((float)travel * (float)entry->window.row / (float)max_row);
    const button_color_t thumb_color =
        button_scroll_gesture_active(&entry->gesture)
            ? make_color(149, 198, 245, 255)
            : make_color(99, 146, 207, 255);
    draw_rectangle(
        (button_rect_t){entry->rail.x + 1, y, width > 2 ? width - 2 : 1, thumb},
        thumb_color);
}

static bool scroll_over_prefix(patch_handle_t setting, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result) {
    (void)signature;
    button_native_options_t *entry = native_options_find(setting, false);
    if (!entry || !result || entry->last_draw == 0 ||
        tick - entry->last_draw > 2 ||
        button_scroll_window_max_row(&entry->window) == 0 ||
        !field_read_bool(api.display_options, setting)) {
        return false;
    }

    bool over = entry->block_until >= tick;
    if (arguments && arguments[0]) {
        const button_vec2_t position = *(button_vec2_t *)arguments[0];
        over = over || contains(entry->rail, position.x, position.y);
    }
    if (!over) return false;
    *(bool *)result = true;
    return true;
}

static button_native_options_t *scroll_options_on_rail(
    button_vec2_t position, bool *on_rail, int *cell, float *grab) {
    for (size_t i = 0; i < BUTTON_MAX_NATIVE_OPTIONS; ++i) {
        button_native_options_t *entry = &native_options[i];
        if (!entry->used || !entry->last_draw || tick - entry->last_draw > 2 ||
            !field_read_bool(api.display_options, entry->setting) ||
            button_scroll_window_max_row(&entry->window) == 0) {
            continue;
        }
        const bool rail = contains(entry->rail, position.x, position.y);
        if (!rail && !contains(entry->bounds, position.x, position.y)) continue;
        int selected = -1;
        for (size_t j = 0; j < entry->cell_count; ++j) {
            if (contains(entry->cells[j], position.x, position.y)) {
                selected = (int)j;
                break;
            }
        }
        const int thumb =
            button_scroll_window_thumb_size(&entry->window, entry->rail.height);
        const float top =
            entry->rail.y + (float)(entry->rail.height - thumb) *
                                (float)entry->window.row /
                                (float)button_scroll_window_max_row(&entry->window);
        *on_rail = rail;
        *cell = selected;
        *grab = rail && position.y >= top &&
                        position.y < top + (float)thumb
                    ? position.y - top
                    : (float)thumb / 2.0f;
        return entry;
    }
    return NULL;
}

static void poll_native_scroll(void) {
    patch_handle_t manager =
        field_read_handle(api.manager_instance, PATCH_NULL);
    if (!manager) return;
    typedef button_vec2_t (*adjust_fn_t)(button_vec2_t);
    adjust_fn_t adjust =
        (adjust_fn_t)patchlib_method_get_pointer(api.adjust);
    int count = invoke_int(api.count, manager, NULL);
    if (count < 0) count = 0;
    if (count > 32) count = 32;
    bool live[BUTTON_MAX_SCROLL_CLAIMS];
    memset(live, 0, sizeof(live));

    for (int index = 0; index < count; ++index) {
        void *argument = &index;
        patch_handle_t cursor = invoke_handle(api.at, manager, &argument);
        if (!cursor) continue;
        const int cursor_id = field_read_int(api.cursor_id, cursor);
        button_vec2_t position = {0.0f, 0.0f};
        field_read(api.cursor_pos, cursor, &position, sizeof(position));
        if (adjust) position = adjust(position);
        const bool down = field_read_bool(api.cursor_down, cursor);
        const bool old = field_read_bool(api.cursor_old, cursor);

        size_t claim_index = BUTTON_MAX_SCROLL_CLAIMS;
        for (size_t i = 0; i < scroll_claim_count; ++i) {
            if (scroll_claims[i].cursor == cursor_id) {
                claim_index = i;
                live[i] = true;
                break;
            }
        }

        if (claim_index == BUTTON_MAX_SCROLL_CLAIMS && down && !old &&
            editing() && !in_menu()) {
            bool on_rail = false;
            int cell = -1;
            float grab = 0.0f;
            button_native_options_t *entry =
                scroll_options_on_rail(position, &on_rail, &cell, &grab);
            if (entry && scroll_claim_count < BUTTON_MAX_SCROLL_CLAIMS &&
                button_scroll_gesture_begin(
                    &entry->gesture, cursor_id, position.y, entry->window.row,
                    on_rail, cell, grab)) {
                setting_slot(entry->setting, entry->pressed_slot,
                             sizeof(entry->pressed_slot));
                profile_key(entry->pressed_profile,
                            sizeof(entry->pressed_profile));
                scroll_claims[scroll_claim_count++] =
                    (button_scroll_claim_t){cursor_id, entry->setting};
                claim_index = scroll_claim_count - 1;
                live[claim_index] = true;
            }
        }
        if (claim_index == BUTTON_MAX_SCROLL_CLAIMS) continue;

        field_write(api.cursor_ignore, cursor, &(bool){true}, sizeof(bool));
        field_write(api.cursor_world, cursor, &(bool){true}, sizeof(bool));
        button_native_options_t *entry =
            native_options_find(scroll_claims[claim_index].setting, false);
        if (entry) {
            entry->block_until = tick + 1;
            char current_slot[1024];
            char current_profile[1024];
            setting_slot(entry->setting, current_slot, sizeof(current_slot));
            profile_key(current_profile, sizeof(current_profile));
            const bool valid =
                editing() && !in_menu() &&
                field_read_bool(api.display_options, entry->setting) &&
                tick - entry->last_draw <= 2 &&
                strcmp(current_slot, entry->pressed_slot) == 0 &&
                strcmp(current_profile, entry->pressed_profile) == 0;
            if (!valid) button_scroll_gesture_cancel(&entry->gesture);
            if (entry->gesture.cursor == cursor_id) {
                if (entry->gesture.rail) {
                    const int thumb = button_scroll_window_thumb_size(
                        &entry->window, entry->rail.height);
                    const int travel = entry->rail.height - thumb;
                    if (travel > 0) {
                        button_scroll_window_set_fraction(
                            &entry->window,
                            (position.y - entry->rail.y -
                             entry->gesture.grab) /
                                (float)travel);
                    }
                } else if (button_scroll_gesture_move(
                               &entry->gesture, cursor_id, position.y,
                               entry->pitch,
                               entry->pitch * 0.15f > 8.0f
                                   ? entry->pitch * 0.15f
                                   : 8.0f)) {
                    button_scroll_window_set_row(&entry->window,
                                                 entry->gesture.target_row);
                }
                if (!down) {
                    const int cell = entry->gesture.cell;
                    const bool tap =
                        button_scroll_gesture_release(&entry->gesture, cursor_id);
                    if (tap && cell >= 0 &&
                        (size_t)cell < entry->cell_count &&
                        contains(entry->cells[cell], position.x, position.y)) {
                        int action = entry->cell_ids[cell];
                        if (action != empty_option &&
                            (!is_extension_action(action) || action_from_native_id(action))) {
                            void *argument = &action;
                            invoke_void(api.update_value, entry->setting,
                                        &argument);
                            invoke_void(api.close_options, entry->setting,
                                        NULL);
                            entry->last_draw = 0;
                        }
                    }
                }
            }
        }
        if (!down) {
            if (claim_index + 1 < scroll_claim_count) {
                scroll_claims[claim_index] =
                    scroll_claims[--scroll_claim_count];
            } else {
                --scroll_claim_count;
            }
        }
    }
    for (size_t i = 0; i < scroll_claim_count;) {
        if (!live[i]) {
            scroll_claims[i] = scroll_claims[--scroll_claim_count];
        } else {
            ++i;
        }
    }
}

static bool native_name_prefix(patch_handle_t instance, void **arguments,
                               const patch_method_signature_t *signature,
                               void *result) {
    (void)instance;
    (void)signature;
    if (!arguments || !arguments[0] || !result) return false;
    const int id = *(int *)arguments[0];
    if (id == empty_option) {
        *(patch_handle_t *)result = patchlib_string_create("");
        return true;
    }
    button_action_t *action = action_from_native_id(id);
    if (!action) return false;
    *(patch_handle_t *)result = patchlib_string_create(action_label(action));
    return true;
}

static bool native_style_prefix(patch_handle_t instance, void **arguments,
                                const patch_method_signature_t *signature,
                                void *result) {
    (void)instance;
    (void)signature;
    if (!arguments || !arguments[0] || !result) return false;
    const int id = *(int *)arguments[0];
    if (id != empty_option && !action_from_native_id(id)) return false;
    *(int *)result = 1;
    return true;
}

static bool native_texture_prefix(patch_handle_t instance, void **arguments,
                                  const patch_method_signature_t *signature,
                                  void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (!arguments || !arguments[0] || !arguments[1] || !arguments[2]) {
        return false;
    }
    int id = *(int *)arguments[0];
    if (id == empty_option) {
        *(int *)arguments[0] = unbound_action;
        return false;
    }
    button_action_t *action = action_from_native_id(id);
    if (!action) return false;

    patch_handle_t *out_texture = *(patch_handle_t **)arguments[1];
    button_rect_t *out_rect = *(button_rect_t **)arguments[2];
    if (!action->icon_id[0]) {
        *(int *)arguments[0] = legacy_carrier_action;
        return false;
    }
    int width = 0;
    int height = 0;
    patch_handle_t texture =
        button_image_texture(action->icon_id, &width, &height);
    if (!texture) {
        texture = button_image_texture("@builtin-white", &width, &height);
    }
    /* The original icon drawing path dereferences the texture without checking
     * it. If both uploads fail, let GetControlTextureFrame resolve a built-in
     * icon instead of claiming that we supplied a valid custom texture. */
    if (!texture || width <= 0 || height <= 0 || !out_texture || !out_rect) {
        *(int *)arguments[0] = legacy_carrier_action;
        return false;
    }
    if (out_texture) *out_texture = texture;
    if (out_rect) *out_rect = (button_rect_t){0, 0, width, height};
    return true;
}

static bool value_prefix(patch_handle_t setting, void **arguments,
                         const patch_method_signature_t *signature,
                         void *result) {
    (void)arguments;
    (void)signature;
    if (!result || setting_index(setting) == -2) return false;
    char key[513];
    active_key(setting, key, sizeof(key));
    button_action_t *action = button_state_find_action_by_key(&state, key);
    if (!action) return false;
    *(patch_handle_t *)result = patchlib_string_create(action_label(action));
    return true;
}

/* 画一颗 Mod 按钮的图标/文字。必须在批处理有效期间调用
 * （GUIQuickActionButton.Draw 内部），否则画不进去。 */
static void draw_mod_button_face(const button_action_t *action,
                                 button_rect_t bounds) {
    if (!action || bounds.width <= 0 || bounds.height <= 0) return;
    patch_handle_t batch = sprite_batch();
    if (!batch) return;

    const int size = bounds.width < bounds.height ? bounds.width : bounds.height;
    const int icon_size = size * 3 / 4;
    const button_rect_t icon = {
        bounds.x + (bounds.width - icon_size) / 2,
        bounds.y + (bounds.height - icon_size) / 2, icon_size, icon_size};
    const bool has_icon = draw_action_icon(action, icon);
    if (!has_icon && action->show_label) {
        draw_text(action_label(action), bounds,
                  action->enabled ? make_color(245, 247, 255, 255)
                                  : make_color(130, 135, 150, 255),
                  true);
    }
}

/* 让原生按钮按我们按键的状态来画：按下 -> Pressed，禁用 -> Disabled，其余 Normal。
 * InteractionState 枚举顺序是 Disabled=0, Pressed=1, Normal=2。
 * 值保存在 draw->old_* 里，postfix 立刻恢复，原生按钮不受影响。 */
static void force_draw_state(button_quick_draw_t *draw,
                             const button_action_t *action, bool pressed) {
    if (!api.quick_force || !api.quick_state) return;
    draw->old_force = field_read_bool(api.quick_force, PATCH_NULL);
    draw->old_state = field_read_int(api.quick_state, PATCH_NULL);
    const int forced = !action->enabled ? 0 : (pressed ? 1 : 2);
    const bool enable = true;
    if (!field_write(api.quick_force, PATCH_NULL, &enable, sizeof(enable)) ||
        !field_write(api.quick_state, PATCH_NULL, &forced, sizeof(forced))) {
        field_write(api.quick_force, PATCH_NULL, &draw->old_force,
                    sizeof(draw->old_force));
        field_write(api.quick_state, PATCH_NULL, &draw->old_state,
                    sizeof(draw->old_state));
        return;
    }
    draw->state_forced = true;
}

static void restore_draw_state(const button_quick_draw_t *draw) {
    if (!draw->state_forced || !api.quick_force || !api.quick_state) return;
    field_write(api.quick_force, PATCH_NULL, &draw->old_force,
                sizeof(draw->old_force));
    field_write(api.quick_state, PATCH_NULL, &draw->old_state,
                sizeof(draw->old_state));
}

static bool quick_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature, void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (quick_drawing_count++ >= BUTTON_MAX_DRAW_STACK) return false;
    button_quick_draw_t *draw = &quick_drawing[quick_drawing_count - 1];
    *draw = (button_quick_draw_t){0};
    if (!ready || !arguments || !arguments[0]) return false;
    const int id = *(int *)arguments[0];
    button_action_t *action = action_from_slot(id - PE_QUICK_BASE);
    if (!action) return false;
    if (!action->visible && !editing()) return true;
    /* 普通按钮与轮盘都由原版 DrawFrame 放置图标；轮盘使用自己的缩放和坐标系。 */
    if (action->icon_id[0] && arguments[1] && arguments[3]) {
        int width = 0, height = 0;
        patch_handle_t layout = *(patch_handle_t *)arguments[1];
        float *scale = *(float **)arguments[3];
        patch_handle_t texture = button_image_texture(action->icon_id, &width, &height);
        typedef void (*draw_frame_fn_t)(patch_handle_t, patch_handle_t, button_rect_t,
                                        int, float *, patch_handle_t);
        draw_frame_fn_t frame = (draw_frame_fn_t)patchlib_method_get_pointer(api.draw_frame);
        if (frame && layout && scale && texture && width > 0 && height > 0) {
            const bool pressed = arguments[2] && *(bool *)arguments[2];
            const int interaction = !action->enabled ? 0 : pressed ? 1 : 2;
            force_draw_state(draw, action, pressed);
            frame(layout, texture, (button_rect_t){0, 0, width, height},
                  interaction, scale, api.draw_frame);
            return true;
        }
    }
    draw->action_id = id;
    /* 自定义图标编号走原版通用按钮背景，再绘制 Mod 图标。 */
    if (arguments[4]) *(bool *)arguments[4] = true;
    if (arguments[5]) *(bool *)arguments[5] = true;
    force_draw_state(draw, action, arguments[2] && *(bool *)arguments[2]);
    return false;
}

static void quick_postfix(patch_handle_t instance, void **arguments, void *result,
                          const patch_method_signature_t *signature) {
    (void)instance;
    (void)result;
    (void)signature;
    if (!quick_drawing_count || --quick_drawing_count >= BUTTON_MAX_DRAW_STACK) return;
    const button_quick_draw_t *draw = &quick_drawing[quick_drawing_count];
    restore_draw_state(draw);
    button_action_t *action = action_from_slot(draw->action_id - PE_QUICK_BASE);
    if (action && action->visible && arguments && arguments[1]) {
        draw_mod_button_face(action, region_from_layout(*(patch_handle_t *)arguments[1]));
    }
}

static void sync_layout_slot(patch_handle_t binding, patch_handle_t groups, int index,
                             const char *profile, const char *slot, bool for_save) {
    int old;
    if (index < 0) {
        old = field_read_int(api.binding_action, binding);
    } else if (!groups || (size_t)index >= patchlib_array_length(groups) ||
               !patchlib_array_at(groups, (size_t)index, &old)) {
        return;
    }
    if (old != unbound_action && old != legacy_carrier_action && !is_extension_action(old)) return;
    const char *key = button_state_get_binding(&state, profile, slot);
    if (old == legacy_carrier_action && !key[0]) return;
    button_action_t *action = !for_save && native_tables_ready
        ? button_state_find_action_by_key(&state, key) : NULL;
    int value = action ? PE_LAYOUT_BASE + action->native_slot : unbound_action;
    if (old == value) return;
    if (index < 0) field_write(api.binding_action, binding, &value, sizeof(value));
    else patchlib_array_set(groups, (size_t)index, &value);
}

/* 动作编号常驻原版布局；只有存档 / 分享时才去掉会话编号。 */
static void sync_profile(patch_handle_t profile, bool for_save) {
    if (!profile) return;
    patch_handle_t controls = field_read_handle(api.profile_controls, profile);
    if (!controls) return;
    char id[1024];
    copy_managed_string(id, sizeof(id), field_read_handle(api.profile_id, profile));
    const size_t count = patchlib_array_length(controls);
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t binding = PATCH_NULL;
        if (!patchlib_array_at(controls, i, &binding) || !binding) continue;
        char slot[1024];
        copy_managed_string(slot, sizeof(slot), field_read_handle(api.binding_slot, binding));
        if (!slot[0]) continue;
        sync_layout_slot(binding, PATCH_NULL, -1, id, slot, for_save);
        patch_handle_t groups = field_read_handle(api.binding_groups, binding);
        for (int j = 0; groups && j < 4; ++j) {
            char child[1024];
            group_slot(slot, j, child, sizeof(child));
            sync_layout_slot(binding, groups, binding_index(j), id, child, for_save);
        }
    }
}

static void sync_profiles(patch_handle_t styles, bool for_save) {
    if (!ready) return;
    if (!styles) styles = field_read_handle(api.styles_instance, PATCH_NULL);
    if (!styles) return;
    if (!for_save && state.action_count) {
        patch_handle_t controller = runtime_controller();
        if (controller && !prepare_native_controller(controller)) return;
    }
    patch_handle_t profiles = field_read_handle(api.profiles, styles);
    const size_t count = profiles ? patchlib_array_length(profiles) : 0;
    for (size_t i = 0; i < count; ++i) {
        patch_handle_t profile = PATCH_NULL;
        if (patchlib_array_at(profiles, i, &profile)) sync_profile(profile, for_save);
    }
}

static void sync_active_profile(void) {
    if (ready) sync_profile(profile_handle(), false);
}

static void profile_postfix(patch_handle_t instance, void **arguments, void *result,
                            const patch_method_signature_t *signature) {
    (void)arguments;
    (void)result;
    (void)signature;
    button_profile_cache_invalidate(&profile_cache);
    sync_profiles(instance, false);
    clear_input();
}

static bool share_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature, void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (ready && arguments && arguments[0]) sync_profile(*(patch_handle_t *)arguments[0], true);
    return false;
}

static void share_postfix(patch_handle_t instance, void **arguments, void *result,
                          const patch_method_signature_t *signature) {
    (void)instance;
    (void)result;
    (void)signature;
    if (ready && arguments && arguments[0]) sync_profile(*(patch_handle_t *)arguments[0], false);
}

static int radial_selection(patch_handle_t controller, patch_handle_t slot) {
    patch_handle_t groups = field_read_handle(api.group_states, controller);
    patch_handle_t key = field_read_handle(api.slot_id, slot);
    if (!groups || !key) return -1;
    patch_handle_t group = PATCH_NULL;
    patch_handle_t out = &group;
    void *args[] = {&key, &out};
    if (!invoke_bool(api.group_lookup, groups, args) || !group) return -1;
    return field_read_int(api.group_pressed_index, group);
}

static bool touch_down_prefix(patch_handle_t controller, void **arguments,
                              const patch_method_signature_t *signature, void *result) {
    (void)signature;
    (void)result;
    if (!input_updates || !runtime_controls || !runtime_slots || !arguments ||
        !arguments[0] || !arguments[1] || !arguments[2]) return false;
    int index = *(int *)arguments[0];
    patch_handle_t binding = PATCH_NULL, slot = PATCH_NULL;
    if (index < 0 || (size_t)index >= patchlib_array_length(runtime_controls) ||
        (size_t)index >= patchlib_array_length(runtime_slots) ||
        !patchlib_array_at(runtime_controls, (size_t)index, &binding) || !binding ||
        !patchlib_array_at(runtime_slots, (size_t)index, &slot) || !slot) return false;
    patch_handle_t style = field_read_handle(api.slot_style, slot);
    if (!style) return false;
    const int kind = field_read_int(api.slot_kind, style);
    int id = unbound_action;
    if (kind == 1) {
        id = field_read_int(api.binding_action, binding);
    } else if (kind == 2) {
        int selected = radial_selection(controller, slot);
        if (selected < 0 || selected >= 4) return false;
        patch_handle_t groups = field_read_handle(api.binding_groups, binding);
        if (!groups || (size_t)selected >= patchlib_array_length(groups) ||
            !patchlib_array_at(groups, (size_t)selected, &id)) return false;
    }
    button_action_t *action = action_from_slot(id - PE_LAYOUT_BASE);
    if (!action) return false;
    patch_handle_t cursor = *(patch_handle_t *)arguments[2];
    if (cursor) field_write(api.cursor_world, cursor, &(bool){true}, sizeof(bool));
    if (!action->enabled || !action->visible) return true;
    if (kind == 1 && !field_read_bool(api.slot_multi, slot)) {
        /* 普通按钮让拖出命中范围的手指松开，判定使用原版布局和命中函数。 */
        patch_handle_t config = invoke_handle(api.button_config, style, NULL);
        patch_handle_t layout = config ? field_read_handle(api.green_layout, config) : PATCH_NULL;
        uint64_t anchor;
        button_vec2_t location;
        if (!layout || !field_read(api.slot_anchor, slot, &anchor, sizeof(anchor)) ||
            !field_read(api.slot_location, slot, &location, sizeof(location))) return true;
        field_write(api.layout_anchor, layout, &anchor, sizeof(anchor));
        field_write(api.layout_location, layout, &location, sizeof(location));
        typedef bool (*hit_fn_t)(button_vec2_t, patch_handle_t, patch_handle_t);
        hit_fn_t hit = (hit_fn_t)patchlib_method_get_pointer(api.hit_test);
        if (!hit || !hit(*(button_vec2_t *)arguments[1], layout, api.hit_test)) return true;
    }
    patchlib_array_set(field_read_handle(api.pressed, controller),
                       PE_CONTROL_BASE + action->native_slot, &(bool){true});
    return true;
}

static bool input_prefix(patch_handle_t instance, void **arguments,
                         const patch_method_signature_t *signature, void *result) {
    (void)arguments;
    (void)signature;
    (void)result;
    if (!ready || !state.action_count || !prepare_native_controller(instance) ||
        in_menu() || editing() || ui_blocked()) return false;
    patch_handle_t profile = profile_handle();
    patch_handle_t hardware = profile ? invoke_handle(api.profile_hardware, profile, NULL) : PATCH_NULL;
    if (!hardware) return false;
    runtime_controls = field_read_handle(api.profile_controls, profile);
    runtime_slots = field_read_handle(api.hardware_slots, hardware);
    input_updates = runtime_controls && runtime_slots;
    return false;
}

static void sync_control_input(const bool *held) {
    bool previous[BUTTON_STATE_MAX_ACTIONS] = {false};
    for (size_t i = 0; i < state.action_count; ++i)
        previous[i] = state.actions[i].held;
    button_state_sync_input(&state, held);
    /* 回调可能注销按钮，先记录身份，再逐个查找当前条目。 */
    struct { char loader[65], mod[65], id[65]; bool pressed; } events[BUTTON_STATE_MAX_ACTIONS];
    size_t count = 0;
    for (size_t i = 0; i < state.action_count; ++i) {
        button_action_t *action = &state.actions[i];
        if (previous[i] == action->held || !(action->held ? action->on_press : action->on_release)) continue;
        copy_text(events[count].loader, sizeof(events[count].loader), action->modloader_id);
        copy_text(events[count].mod, sizeof(events[count].mod), action->mod_id);
        copy_text(events[count].id, sizeof(events[count].id), action->id);
        events[count++].pressed = action->held;
    }
    for (size_t i = 0; i < count; ++i) {
        terraria_button_scope_t scope = {events[i].loader, events[i].mod};
        char owner[130];
        if (!button_scope_key(&scope, owner)) continue;
        button_action_t *action = button_state_find_action(&state, owner, events[i].id);
        if (!action) continue;
        terraria_button_callback_t callback = events[i].pressed ? action->on_press : action->on_release;
        if (callback) callback(&scope, events[i].id, action->user);
    }
}

static void input_postfix(patch_handle_t instance, void **arguments, void *result,
                          const patch_method_signature_t *signature) {
    bool held[BUTTON_STATE_MAX_ACTIONS] = {false};
    if (input_updates) {
        patch_handle_t pressed = field_read_handle(api.pressed, instance);
        size_t count = pressed ? patchlib_array_length(pressed) : 0;
        for (size_t i = 0; i < state.action_count; ++i) {
            size_t index = PE_CONTROL_BASE + state.actions[i].native_slot;
            if (index < count) patchlib_array_at(pressed, index, &held[i]);
        }
    }
    input_updates = false;
    runtime_controls = runtime_slots = PATCH_NULL;
    sync_control_input(held);
    (void)arguments;
    (void)result;
    (void)signature;
}

static void tick_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    ++tick;
    load_store();
    save_store();
    button_image_begin_frame();
    if (editing()) report_layout_once();
    if (in_menu() || editing() || ui_blocked()) sync_control_input(NULL);
}

static void poll_postfix(patch_handle_t instance, void **arguments, void *result,
                         const patch_method_signature_t *signature) {
    (void)instance;
    (void)arguments;
    (void)result;
    (void)signature;
    poll_native_scroll();
}

static bool dispatch_prefix(patch_handle_t instance, void **arguments,
                            const patch_method_signature_t *signature,
                            void *result) {
    (void)instance;
    (void)signature;
    (void)result;
    if (!arguments || !arguments[0]) return false;
    patch_handle_t cursor = *(patch_handle_t *)arguments[0];
    if (!cursor) return false;
    const int cursor_id = field_read_int(api.cursor_id, cursor);
    for (size_t i = 0; i < scroll_claim_count; ++i) {
        if (scroll_claims[i].cursor == cursor_id) return true;
    }
    return false;
}
