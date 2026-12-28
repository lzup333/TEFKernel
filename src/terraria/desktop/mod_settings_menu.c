#include "internal/terraria/mod_settings.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal/log.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/struct/string.h"
#include "patchlib/struct/array.h"
#include "patchlib/scope.h"
#include "mod_settings_assembly.h"
#include "terraria/gui.h"

/* PatchLib GUI 颜色按 RGBA 内存顺序打包；半透明面板沿用原版预乘色。 */
#define RGBA(r, g, b, a) ((unsigned)(r) | ((unsigned)(g) << 8) | ((unsigned)(b) << 16) | ((unsigned)(a) << 24))
#define MENU_BACK RGBA(22, 10, 62, 174)     /* IngameOptions 外框，乘 0.685 */
#define MENU_PANEL RGBA(49, 51, 118, 200)   /* Utils.DrawInvBG 默认底板，乘 0.785 */
#define MENU_HOVER RGBA(64, 70, 163, 220)
#define MENU_INPUT RGBA(22, 24, 65, 230)
#define MENU_WHITE RGBA(255, 255, 255, 255)
#define MENU_GOLD RGBA(255, 231, 69, 255)
#define MENU_MUTED RGBA(166, 171, 200, 255)
#define MENU_ERROR RGBA(255, 171, 148, 255)
#define MENU_SHADE RGBA(0, 0, 0, 128)

/* 标题与暂停菜单分别接入，页面状态与配置注册共用。 */
enum { TITLE_SETTINGS_MODE = 11 };
enum source { NONE, TITLE, PAUSE };
enum page { MODS, OPTIONS };
struct rect { float x, y, w, h; };
struct frame { int w, h, x, y; bool click; };

static patch_handle_t width, height, mouse_x, mouse_y, mouse_left, mouse_release;
static patch_handle_t mode, sprite_batch, selected_menu, magic_pixel, asset_value;
static patch_handle_t shade_texture;
static patch_handle_t language_text, input_text, input_clear, input_enter, input_escape;
static patch_handle_t main_instance, handle_ime;
static patch_handle_t writing_text, get_player, mouse_interface, draw_thick_cursor, draw_native_cursor;
static size_t selected_mod, registry_revision;
static enum source source;
static enum page page;
static struct frame title_frame, pause_frame;
static bool in_title, owns_text;
static int item = -1, offset;
static char edit[48];
static bool invalid;

static int get_int(patch_handle_t field) {
    int value = 0;
    patchlib_field_get_value(field, PATCH_NULL, &value);
    return value;
}

static bool get_bool(patch_handle_t field) {
    bool value = false;
    patchlib_field_get_value(field, PATCH_NULL, &value);
    return value;
}

static void consume_click(void) {
    bool release = false;
    patchlib_field_set_value(mouse_release, PATCH_NULL, &release);
}

static void use_mouse(void) {
    patch_handle_t player = PATCH_NULL;
    if (get_player && mouse_interface && patchlib_method_invoke_args(get_player, PATCH_NULL, &player, NULL) && player) {
        bool yes = true;
        patchlib_field_set_value(mouse_interface, player, &yes);
        patchlib_free(player);
    }
}

static struct frame read_frame(void) {
    return (struct frame){get_int(width), get_int(height), get_int(mouse_x), get_int(mouse_y),
                          get_bool(mouse_left) && get_bool(mouse_release)};
}

static bool contains(struct rect r, struct frame f) {
    return f.x >= r.x && f.x < r.x + r.w && f.y >= r.y && f.y < r.y + r.h;
}

static bool button(struct rect r, struct frame *f, const char *label, bool enabled) {
    const bool over = enabled && contains(r, *f);
    terraria_gui_rect(r.x, r.y, r.w, r.h, over ? MENU_HOVER : MENU_PANEL);
    terraria_gui_text(label, r.x + 9, r.y + 5, 0.8f,
                      !enabled ? MENU_MUTED : over ? MENU_GOLD : MENU_WHITE);
    if (!over || !f->click) return false;
    f->click = false;
    consume_click();
    return true;
}

static void text_for(const char *key, const char *fallback, char *buf, size_t size) {
    snprintf(buf, size, "%s", fallback);
    patch_handle_t k = patchlib_string_create(key), value = PATCH_NULL;
    if (k) {
        void *args[] = { &k };
        if (patchlib_method_invoke_args(language_text, PATCH_NULL, &value, args) && value) {
            char *text = patchlib_string_cstr(value);
            if (text && *text && strcmp(key, text)) snprintf(buf, size, "%s", text);
            free(text);
            patchlib_free(value);
        }
        patchlib_free(k);
    }
}

static void localized(struct rect r, const char *key, const char *fallback, float scale) {
    char text[144];
    text_for(key, fallback, text, sizeof(text));
    terraria_gui_text(text, r.x, r.y, scale, MENU_WHITE);
}

static bool local_button(struct rect r, struct frame *f, const char *key, const char *fallback, bool enabled) {
    char text[144];
    text_for(key, fallback, text, sizeof(text));
    return button(r, f, text, enabled);
}

static const char *key_suffix(const char *key) {
    const char *suffix = strrchr(key, '.');
    return suffix ? suffix + 1 : key;
}

static bool number_is_active(const terraria_mod_settings_t *p) {
    return p && item >= 0 && (size_t)item < p->count && !p->settings[item].choices;
}

static void set_text_input(bool active) {
    patchlib_field_set_value(writing_text, PATCH_NULL, &active);
    patch_scope {
        patch_own(main, PATCH_NULL);
        patchlib_field_get_value(main_instance, PATCH_NULL, &main);
        if (main) patchlib_method_invoke_args(handle_ime, main, NULL, NULL);
    }
}

static void reset_item(void) {
    if (owns_text) set_text_input(false);
    owns_text = false;
    item = -1;
    invalid = false;
}

static void close_page(void) {
    reset_item();
    source = NONE;
    page = MODS;
    offset = 0;
}

/* 托管插项调用此动作，不把页面状态交给托管组件。 */
static int API_CALL open_from_native_menu(int origin) {
    if (source != NONE || (origin != TITLE && origin != PAUSE)) return 0;
    consume_click();
    title_frame.click = false;
    registry_revision = terraria_mod_settings_revision();
    source = (enum source)origin;
    page = MODS;
    offset = 0;
    return 1;
}

static void capture_number(const terraria_mod_settings_t *p) {
    snprintf(edit, sizeof(edit), "%d", p->get((size_t)item));
    owns_text = true;
    patchlib_method_invoke_args(input_clear, PATCH_NULL, NULL, NULL);
    set_text_input(true);
}

static void update_number(void) {
    bool no = false;
    set_text_input(true);
    patch_handle_t old = patchlib_string_create(edit), value = PATCH_NULL;
    if (!old) return;
    void *args[] = { &old, &no };
    if (patchlib_method_invoke_args(input_text, PATCH_NULL, &value, args) && value) {
        if (patchlib_string_length(value) == 0) {
            if (edit[0]) invalid = false;
            edit[0] = '\0';
        } else {
            char *text = patchlib_string_cstr(value);
            if (text) {
                if (strcmp(edit, text)) invalid = false;
                snprintf(edit, sizeof(edit), "%s", text);
                free(text);
            }
        }
        patchlib_free(value);
    }
    patchlib_free(old);
}

static void draw_shade(struct frame f) {
    if (!shade_texture && magic_pixel) {
        patch_handle_t asset = PATCH_NULL;
        patchlib_field_get_value(magic_pixel, PATCH_NULL, &asset);
        if (asset) {
            if (!asset_value) {
                patch_handle_t type = patchlib_field_get_type_handle(magic_pixel);
                if (type) {
                    asset_value = patchlib_type_get_method_by_param_count(type, "get_Value", 0);
                    patchlib_free(type);
                }
            }
            if (asset_value) patchlib_method_invoke_args(asset_value, asset, &shade_texture, NULL);
            patchlib_free(asset);
        }
    }
    if (shade_texture) terraria_gui_image(shade_texture, 0, 0, f.w, f.h, MENU_SHADE);
}

static void draw_number(struct frame f, const terraria_mod_settings_t *p) {
    const terraria_mod_setting_t *setting = &p->settings[item];
    const float w = f.w < 476 ? f.w - 16.0f : 460.0f;
    const float x = (f.w - w) * 0.5f, y = f.h * 0.5f - 78.0f;
    update_number();
    draw_shade(f);
    terraria_gui_rect(x, y, w, 156, MENU_PANEL);
    localized((struct rect){x + 12, y + 9, 0, 0}, setting->label, key_suffix(setting->label), 0.95f);
    char min[28], max[28], hint[100], text[110];
    text_for("TEFModSettings.Min", "Min", min, sizeof(min));
    text_for("TEFModSettings.Max", "Max", max, sizeof(max));
    text_for(invalid ? "TEFModSettings.InvalidNumber" : "TEFModSettings.EnterNumber",
             invalid ? "Enter a valid integer" : "Enter an integer", hint, sizeof(hint));
    snprintf(text, sizeof(text), "%s: %s %d / %s %d", hint, min, setting->min, max, setting->max);
    terraria_gui_text(text, x + 12, y + 35, 0.75f, invalid ? MENU_ERROR : MENU_WHITE);
    terraria_gui_rect(x + 12, y + 65, w - 24, 34, MENU_INPUT);
    snprintf(text, sizeof(text), "%s|", edit);
    terraria_gui_text(text, x + 20, y + 70, 0.85f, MENU_WHITE);
    if (local_button((struct rect){x + 12, y + 113, 120, 30}, &f, "TEFModSettings.Cancel", "Cancel", true) || get_bool(input_escape)) {
        reset_item();
    } else if (local_button((struct rect){x + w - 132, y + 113, 120, 30}, &f, "TEFModSettings.Confirm", "Confirm", true) || get_bool(input_enter)) {
        char *end;
        errno = 0;
        long value = strtol(edit, &end, 10);
        if (!errno && end != edit && !*end && value >= setting->min && value <= setting->max &&
            p->set((size_t)item, (int)value)) reset_item();
        else invalid = true;
    }
}

static void draw_choices(struct frame f, const terraria_mod_settings_t *p) {
    const terraria_mod_setting_t *setting = &p->settings[item];
    const int count = setting->max - setting->min + 1;
    const int columns = count > 8 ? 2 : 1, rows = (count + columns - 1) / columns;
    const float w = f.w < 408 ? f.w - 16.0f : 392.0f;
    const float x = (f.w - w) * 0.5f, y = (f.h - (rows * 30 + 80)) * 0.5f;
    draw_shade(f);
    terraria_gui_rect(x, y, w, rows * 30 + 80, MENU_PANEL);
    localized((struct rect){x + 12, y + 8, 0, 0}, setting->label, key_suffix(setting->label), 0.95f);
    for (int i = 0; i < count; ++i) {
        const char *key = setting->choices[i];
        const float column = (w - 24) / columns;
        struct rect r = {x + 12 + (i / rows) * column, y + 34 + (i % rows) * 30, column - 3, 28};
        if (local_button(r, &f, key, key_suffix(key), true)) {
            if (p->set((size_t)item, setting->min + i)) reset_item();
            return;
        }
    }
    if (local_button((struct rect){x + 12, y + 40 + rows * 30, 120, 30}, &f,
                     "TEFModSettings.Cancel", "Cancel", true)) reset_item();
}

static void draw_page(struct frame f) {
    if (registry_revision != terraria_mod_settings_revision()) {
        registry_revision = terraria_mod_settings_revision();
        reset_item();
        page = MODS;
        offset = 0;
    }
    const terraria_mod_settings_t *p = page == OPTIONS ? terraria_mod_settings_page_at(selected_mod) : NULL;
    const bool has_selection = p && item >= 0;
    struct frame under = f;
    if (has_selection) under.click = false;
    const float w = f.w < 640 ? f.w - 20.0f : 620.0f;
    const float h = f.h < 480 ? f.h - 20.0f : 460.0f;
    if (w < 250 || h < 150) return;
    const float x = (f.w - w) * 0.5f, y = (f.h - h) * 0.5f;
    draw_shade(f);
    terraria_gui_rect(x, y, w, h, MENU_BACK);
    terraria_gui_rect(x + 8, y + 42, w - 16, h - 94, MENU_PANEL);
    const char *title = page == OPTIONS && p ? p->title : "TEFModSettings.Title";
    localized((struct rect){x + 18, y + 10, 0, 0}, title, page == OPTIONS ? key_suffix(title) : "Mod Settings", 1.1f);
    if (local_button((struct rect){x + 16, y + h - 45, 128, 30}, &under, "TEFModSettings.Back", "Back", true)) {
        if (page == OPTIONS) { page = MODS; offset = 0; }
        else close_page();
        return;
    }
    size_t slots[TERRARIA_MOD_SETTINGS_MAX_PAGES];
    int count = 0;
    if (p) count = (int)p->count;
    else {
        for (size_t i = 0; i < TERRARIA_MOD_SETTINGS_MAX_PAGES; ++i)
            if (terraria_mod_settings_page_at(i)) slots[count++] = i;
        if (!count) localized((struct rect){x + 18, y + 60, 0, 0}, "TEFModSettings.Empty", "No compatible mods", 0.85f);
    }
    const int visible = (int)((h - 102) / 35);
    if (offset > 0 && button((struct rect){x + w - 110, y + h - 45, 42, 30}, &under, "<", true))
        offset = offset > visible ? offset - visible : 0;
    if (offset + visible < count && button((struct rect){x + w - 60, y + h - 45, 42, 30}, &under, ">", true))
        offset += visible;
    for (int i = offset; i < count && i - offset < visible; ++i) {
        const float row_y = y + 52 + (i - offset) * 35;
        if (!p) {
            const terraria_mod_settings_t *mod = terraria_mod_settings_page_at(slots[i]);
            if (local_button((struct rect){x + 16, row_y, w - 32, 30}, &under,
                             mod->title, key_suffix(mod->title), true)) {
                selected_mod = slots[i];
                page = OPTIONS;
                offset = 0;
                return;
            }
            continue;
        }
        const terraria_mod_setting_t *setting = &p->settings[i];
        const int value = p->get((size_t)i);
        const bool enabled = !p->editable || p->editable((size_t)i);
        float value_w = w > 380 ? 170 : 108;
        localized((struct rect){x + 18, row_y + 4, 0, 0}, setting->label, key_suffix(setting->label), 0.8f);
        struct rect r = {x + w - value_w - 16, row_y, value_w, 30};
        char number[32] = {0};
        bool change;
        if (!enabled) change = local_button(r, &under, "TEFModSettings.CustomOnly", "Custom only", false);
        else if (setting->choices && value >= setting->min && value <= setting->max) {
            const char *key = setting->choices[value - setting->min];
            change = local_button(r, &under, key, key_suffix(key), true);
        } else {
            snprintf(number, sizeof(number), "[ %d ]", value);
            change = button(r, &under, number, true);
        }
        if (!change) continue;
        if (setting->choices && setting->min == 0 && setting->max == 1 &&
            !strcmp(setting->choices[0], "TEFModSettings.Off")) p->set((size_t)i, !value);
        else {
            item = i;
            if (!setting->choices) capture_number(p);
        }
    }
    if (has_selection) {
        if (number_is_active(p)) draw_number(f, p);
        else draw_choices(f, p);
    }
}

static void render(patch_handle_t sb, struct frame f, enum source origin) {
    if (!sb) return;
    terraria_gui_begin_external(sb);
    if (source == origin) draw_page(f);
    terraria_gui_end_external();
}

static bool title_begin(patch_handle_t instance, void **args, const patch_method_signature_t *sig, void *result) {
    (void)args; (void)sig; (void)result;
    in_title = get_int(mode) == TITLE_SETTINGS_MODE;
    if (source == PAUSE || (!in_title && source == TITLE)) close_page();
    if (!in_title) return false;
    title_frame = read_frame();
    if (source == TITLE) {
        if (title_frame.click) consume_click();
        int none = -1;
        patchlib_field_set_value(selected_menu, instance, &none);
    }
    return false;
}

static bool menu_cursor(patch_handle_t instance, void **args, const patch_method_signature_t *sig, void *result) {
    (void)instance; (void)args; (void)sig; (void)result;
    if (in_title && source == TITLE && get_int(mode) == TITLE_SETTINGS_MODE) {
        patch_handle_t sb = PATCH_NULL;
        patchlib_field_get_value(sprite_batch, PATCH_NULL, &sb);
        render(sb, title_frame, TITLE);
        if (sb) patchlib_free(sb);
    }
    return false;
}

static void title_end(patch_handle_t o, void **args, void *result, const patch_method_signature_t *sig) {
    (void)o; (void)args; (void)result; (void)sig;
    in_title = false;
    if (source == TITLE && get_int(mode) != TITLE_SETTINGS_MODE) close_page();
}

static bool pause_begin(patch_handle_t o, void **args, const patch_method_signature_t *sig, void *result) {
    (void)o; (void)sig; (void)result;
    if (source == TITLE) close_page();
    pause_frame = read_frame();
    if (source != PAUSE) return false;
    if (pause_frame.click) consume_click();
    use_mouse();
    if (args && args[1]) render(*(patch_handle_t *)args[1], pause_frame, PAUSE);
    bool smart = false;
    float bonus[2] = {0};
    void *thick_args[] = { &smart };
    void *cursor_args[] = { bonus, &smart };
    if (patchlib_method_invoke_args(draw_thick_cursor, PATCH_NULL, bonus, thick_args))
        patchlib_method_invoke_args(draw_native_cursor, PATCH_NULL, NULL, cursor_args);
    return true;
}

static void reset_pause(patch_handle_t o, void **args, void *result, const patch_method_signature_t *sig) {
    (void)o; (void)args; (void)result; (void)sig;
    if (source == PAUSE) close_page();
}

static bool install_native_entries(patch_handle_t draw_title, patch_handle_t draw_pause) {
    bool ok = false;
    patch_scope {
        patch_own(assembly_type, patchlib_type_get_type("System.Reflection", "Assembly"));
        patch_own(byte_type, patchlib_type_get_type("System", "Byte"));
        if (!assembly_type || !byte_type) break;
        const char *load_params[] = { "rawAssembly" };
        patch_own(load, patchlib_type_get_method_by_param_names(assembly_type, "Load", 1, load_params));
        patch_own(get_type, patchlib_type_get_method_by_param_count(assembly_type, "GetType", 1));
        if (!load || !get_type) break;
        patch_own(bytes, patchlib_array_create(sizeof(mod_settings_menu_assembly), byte_type));
        if (!bytes || !patchlib_array_copy_from_c(bytes, mod_settings_menu_assembly,
                                                  sizeof(mod_settings_menu_assembly))) break;
        patch_own(assembly, PATCH_NULL);
        void *load_args[] = { &bytes };
        if (!patchlib_method_invoke_args(load, PATCH_NULL, &assembly, load_args) || !assembly) break;
        patch_own(name, patchlib_string_create("TefKernel.Desktop.PcModSettingsMenu"));
        patch_own(type, PATCH_NULL);
        void *type_args[] = { &name };
        if (!name || !patchlib_method_invoke_args(get_type, assembly, &type, type_args) || !type) break;
        patch_own(bind, patchlib_type_get_method_by_param_count(type, "BindOpenCallback", 1));
        patch_own(title, patchlib_type_get_method_by_param_count(type, "Title", 1));
        patch_own(pause, patchlib_type_get_method_by_param_count(type, "Pause", 2));
        if (!bind || !title || !pause) break;
        int (API_CALL *callback)(int) = open_from_native_menu;
        void *bind_args[] = { &callback };
        bool bound = false;
        if (!patchlib_method_invoke_args(bind, PATCH_NULL, &bound, bind_args) || !bound) break;
        const int title_id = patchlib_install_managed_transpiler(draw_title, title);
        const int pause_id = patchlib_install_managed_transpiler(draw_pause, pause);
        if (title_id) TEKLOG_DEBUG("PC mod settings: native entry installed in Main.DrawMenu");
        if (pause_id) TEKLOG_DEBUG("PC mod settings: native entry installed in IngameOptions.Draw");
        ok = title_id || pause_id;
    }
    return ok;
}

void terraria_mod_settings_menu_install(void) {
    patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t options = patchlib_type_get_type("Terraria", "IngameOptions");
    patch_handle_t language = patchlib_type_get_type("Terraria.Localization", "Language");
    patch_handle_t player_input = patchlib_type_get_type("Terraria.GameInput", "PlayerInput");
    patch_handle_t player = patchlib_type_get_type("Terraria", "Player");
    if (!main || !options || !language || !player_input || !player) return;
    width = patchlib_type_get_field(main, "screenWidth");
    height = patchlib_type_get_field(main, "screenHeight");
    mouse_x = patchlib_type_get_field(main, "mouseX");
    mouse_y = patchlib_type_get_field(main, "mouseY");
    mouse_left = patchlib_type_get_field(main, "mouseLeft");
    mouse_release = patchlib_type_get_field(main, "mouseLeftRelease");
    mode = patchlib_type_get_field(main, "menuMode");
    selected_menu = patchlib_type_get_field(main, "selectedMenu");
    sprite_batch = patchlib_type_get_field(main, "spriteBatch");
    input_enter = patchlib_type_get_field(main, "inputTextEnter");
    input_escape = patchlib_type_get_field(main, "inputTextEscape");
    writing_text = patchlib_type_get_field(player_input, "WritingText");
    mouse_interface = patchlib_type_get_field(player, "mouseInterface");
    patch_handle_t assets = patchlib_type_get_type("Terraria.GameContent", "TextureAssets");
    if (assets) {
        magic_pixel = patchlib_type_get_field(assets, "MagicPixel");
        patchlib_free(assets);
    }
    get_player = patchlib_type_get_method_by_param_count(main, "get_LocalPlayer", 0);
    main_instance = patchlib_type_get_field(main, "instance");
    handle_ime = patchlib_type_get_method_by_param_count(main, "HandleIME", 0);
    input_text = patchlib_type_get_method_by_param_count(main, "GetInputText", 2);
    input_clear = patchlib_type_get_method_by_param_count(main, "clrInput", 0);
    language_text = patchlib_type_get_method_by_param_count(language, "GetTextValue", 1);
    patch_handle_t draw_title = patchlib_type_get_method_by_param_count(main, "DrawMenu", 1);
    draw_native_cursor = patchlib_type_get_method_by_param_count(main, "DrawCursor", 2);
    draw_thick_cursor = patchlib_type_get_method_by_param_count(main, "DrawThickCursor", 1);
    patch_handle_t draw_pause = patchlib_type_get_method_by_param_count(options, "Draw", 2);
    patch_handle_t close = patchlib_type_get_method_by_param_count(options, "Close", 1);
    if (!width || !height || !mouse_x || !mouse_y || !mouse_left || !mouse_release || !mode || !selected_menu ||
        !sprite_batch || !input_enter || !input_escape || !writing_text || !input_text ||
        !input_clear || !main_instance || !handle_ime || !language_text || !draw_title ||
        !draw_native_cursor || !draw_thick_cursor || !draw_pause || !close) {
        TEKLOG_WARN("PC mod settings: menu API unavailable");
        return;
    }
    patch_hook_id_t hooks[] = {
        patchlib_install_prepost_hook(draw_title, title_begin, title_end),
        patchlib_install_prepost_hook(draw_native_cursor, menu_cursor, NULL),
        patchlib_install_prepost_hook(draw_pause, pause_begin, NULL),
        patchlib_install_prepost_hook(close, NULL, reset_pause),
    };
    bool installed = true;
    for (size_t i = 0; i < sizeof(hooks) / sizeof(*hooks); ++i)
        if (hooks[i] == PATCH_HOOK_INVALID_ID) installed = false;
    if (!installed) {
        for (size_t i = 0; i < sizeof(hooks) / sizeof(*hooks); ++i)
            if (hooks[i] != PATCH_HOOK_INVALID_ID) patchlib_uninstall_hook(hooks[i]);
        TEKLOG_WARN("PC mod settings: menu hooks unavailable");
        return;
    }
    if (!install_native_entries(draw_title, draw_pause)) {
        for (size_t i = 0; i < sizeof(hooks) / sizeof(*hooks); ++i) patchlib_uninstall_hook(hooks[i]);
        TEKLOG_WARN("PC mod settings: no native entry installed (managed transpiler API required)");
        return;
    }
    terraria_language_manager_register_callback(terraria_mod_settings_language);
    TEKLOG_DEBUG("PC mod settings: configuration page hooks installed");
}
