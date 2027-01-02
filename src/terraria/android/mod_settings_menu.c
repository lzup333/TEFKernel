#include "internal/terraria/gui.h"
#include "internal/terraria/mod_settings.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal/log.h"
#include "terraria/wrapper/language_manager.h"
#include "internal/terraria/wrapper/language_manager.h"
#include "terraria/mod_settings.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/android/private.h"
#include "patchlib/il2cpp_api.h"
#include "patchlib/struct/array.h"
#include "patchlib/struct/list.h"
#include "patchlib/struct/string.h"
#include "patchlib/scope.h"

/* 仅用于 PE 1.4.6 的原版常规设置列表，不占原版分类或布局槽。 */
enum { MOD_SETTINGS_ID = 0x544546, GENERAL_CATEGORY = 0 };
enum { ROW_BACK, ROW_MOD, ROW_FIRST = ROW_MOD + TERRARIA_MOD_SETTINGS_MAX_PAGES,
       ROW_PULLDOWN = ROW_FIRST + TERRARIA_MOD_SETTINGS_MAX_ROWS,
       ROW_TOGGLE = ROW_PULLDOWN + TERRARIA_MOD_SETTINGS_MAX_ROWS,
       ROW_LIMIT = ROW_TOGGLE + TERRARIA_MOD_SETTINGS_MAX_ROWS };
enum menu_page { PAGE_VANILLA, PAGE_MODS, PAGE_CATEGORIES, PAGE_OPTIONS };
static patch_handle_t button_type, button_ctor, all_settings, entry_id, entry_order, entry_category;
static patch_handle_t text_value, category_settings, select_category, selected_field;
static patch_handle_t pulldown_type, pulldown_ctor, pulldown_close, pulldown_open, overlay_entry;
static patch_handle_t toggle_type, toggle_ctor;
static patch_handle_t scroll_offset, input_read, input_clear, input_close, input_enter, input_escape;
static patch_handle_t popup_layout, panel_draw, string_draw, button_draw, pick_region;
struct popup_layout_fields {
    patch_handle_t control, anchor, location, size, size_override;
};
static struct popup_layout_fields dialog_panel, dialog_label, dialog_button;
enum { POPUP_GREY, POPUP_BACK, POPUP_DIVIDER, POPUP_TITLE, POPUP_MESSAGE,
       POPUP_EDIT, POPUP_CANCEL, POPUP_OK, POPUP_FIELDS };
static patch_handle_t popup_fields[POPUP_FIELDS];
static bool modal_ready;
static char draft[24];
static bool bad_input;
static enum menu_page page;
static size_t selected_mod = TERRARIA_MOD_SETTINGS_MAX_PAGES, registry_revision;
static size_t parent_mod = TERRARIA_MOD_SETTINGS_MAX_PAGES;
static int input = -1;
static bool refresh_category, reset_scroll;

static void close_input(void) {
    if (input >= 0) patchlib_method_invoke_args(input_close, PATCH_NULL, NULL, NULL);
    input = -1;
    bad_input = modal_ready = false;
}

static void navigate(enum menu_page next) {
    close_input();
    page = next;
    if (next == PAGE_VANILLA || next == PAGE_MODS) parent_mod = TERRARIA_MOD_SETTINGS_MAX_PAGES;
    if (next != PAGE_OPTIONS) selected_mod = TERRARIA_MOD_SETTINGS_MAX_PAGES;
    refresh_category = reset_scroll = true;
}
#define provider (terraria_mod_settings_page_at(selected_mod))

static patch_handle_t menu_text(const char *key, const char *fallback) {
    patch_handle_t text = terraria_language_manager_get_localized_text(key);
    patch_handle_t value = PATCH_NULL;
    if (patchlib_is_valid(text) && patchlib_is_valid(text_value) &&
        patchlib_method_invoke_args(text_value, text, &value, NULL) && patchlib_is_valid(value)) {
        char *utf8 = patchlib_string_cstr(value);
        const bool translated = utf8 && strcmp(utf8, key) != 0;
        free(utf8);
        if (translated) return value;
    }
    return patchlib_string_create(fallback);
}

static patch_handle_t named_text(const char *key) {
    const char *translated = terraria_language_manager_ui_text(key);
    if (translated) return patchlib_string_create(translated);
    const char *suffix = strrchr(key, '.');
    return menu_text(key, suffix ? suffix + 1 : key);
}

static int row_index(patch_handle_t entry) {
    int id = 0;
    if (patchlib_is_valid(entry)) patchlib_field_get_value(entry_id, entry, &id);
    return id >= MOD_SETTINGS_ID && id < MOD_SETTINGS_ID + ROW_LIMIT ? id - MOD_SETTINGS_ID : -1;
}

static bool is_toggle(const terraria_mod_setting_t *row) {
    return row->choices && row->min == 0 && row->max == 1 &&
           strcmp(row->choices[0], "TEFModSettings.Off") == 0;
}

static int setting_row(size_t index) {
    const terraria_mod_setting_t *row = &provider->settings[index];
    return (is_toggle(row) ? ROW_TOGGLE : row->choices ? ROW_PULLDOWN : ROW_FIRST) + (int)index;
}

static bool close_pulldown(patch_handle_t overlay) {
    patch_handle_t entry = PATCH_NULL;
    patchlib_field_get_value(overlay_entry, overlay, &entry);
    const int index = row_index(entry);
    if (index >= ROW_PULLDOWN && index < ROW_TOGGLE) {
        bool was_open = false;
        patchlib_field_get_value(pulldown_open, entry, &was_open);
        patchlib_method_invoke_args(pulldown_close, entry, NULL, NULL);
        patch_handle_t none = PATCH_NULL;
        patchlib_field_set_value(overlay_entry, overlay, &none);
        return was_open;
    }
    return false;
}

static bool add_entry(patch_handle_t overlay, void **args,
                      const patch_method_signature_t *sig, void *result) {
    (void)sig;
    (void)result;
    if (!args || !args[0]) return false;
    close_pulldown(overlay);
    if (*(int *)args[0] != GENERAL_CATEGORY) {
        if (page != PAGE_VANILLA) navigate(PAGE_VANILLA);
        return false;
    }
    patch_scope {
        patch_own(list, PATCH_NULL);
        patchlib_field_get_value(all_settings, overlay, &list);
        if (!patchlib_is_valid(list)) break;
        patch_own(array, patchlib_list_get_array(list));
        patch_own(size_field, patchlib_type_get_field(il2cpp_object_get_class(list), "_size"));
        if (!patchlib_is_valid(array) || !patchlib_is_valid(size_field)) break;
        int count = -1;
        patchlib_field_get_value(size_field, list, &count);
        if (count < 0 || (size_t)count > patchlib_array_length(array)) break;
        bool exists[ROW_LIMIT] = {false};
        for (int i = 0; i < count; ++i) {
            patch_handle_t entry = PATCH_NULL;
            if (!patchlib_array_at(array, (size_t)i, &entry)) continue;
            const int index = row_index(entry);
            if (index >= 0) exists[index] = true;
        }
        const int rows = provider ? (int)provider->count + ROW_FIRST : ROW_FIRST;
        for (int i = 0; i < rows; ++i) {
            const int index = i < ROW_FIRST ? i : setting_row((size_t)(i - ROW_FIRST));
            if (exists[index] || (index >= ROW_MOD && index < ROW_FIRST &&
                                  !terraria_mod_settings_page_at((size_t)(index - ROW_MOD)))) continue;
            const bool toggle = index >= ROW_TOGGLE;
            const bool pulldown = !toggle && index >= ROW_PULLDOWN;
            patch_handle_t type = toggle ? toggle_type : pulldown ? pulldown_type : button_type;
            patch_handle_t ctor = toggle ? toggle_ctor : pulldown ? pulldown_ctor : button_ctor;
            patch_handle_t entry = patchlib_type_new_instance(type);
            void *root = patchlib_is_valid(entry) ? patchlib_object_root(entry) : NULL;
            if (!root) break;
            int id = MOD_SETTINGS_ID + index, order = -1, category = GENERAL_CATEGORY;
            /* 空委托走原版设置页的浮层与控制器回调。 */
            patch_handle_t no_callback = PATCH_NULL;
            void *ctor_args[] = { &id, &no_callback, &no_callback, &no_callback };
            if (!patchlib_method_invoke_args(ctor, entry, NULL, ctor_args)) {
                patchlib_object_unroot(root);
                break;
            }
            patchlib_field_set_value(entry_order, entry, &order);
            patchlib_field_set_value(entry_category, entry, &category);
            const bool added = patchlib_list_add(list, &entry);
            int new_count = -1;
            patchlib_field_get_value(size_field, list, &new_count);
            patch_handle_t updated = patchlib_list_get_array(list), stored = PATCH_NULL;
            const bool verified = added && new_count == count + 1 && patchlib_is_valid(updated) &&
                patchlib_array_at(updated, (size_t)count, &stored) && stored == entry;
            if (!verified && new_count != count) patchlib_field_set_value(size_field, list, &count);
            patchlib_object_unroot(root);
            if (!verified) {
                TEKLOG_WARN("PE mod settings: native menu row rejected (reference mismatch)");
                break;
            }
            ++count;
            TEKLOG_DEBUG("PE mod settings: native menu row %d added (reference verified)", index);
        }
    }
    return false;
}

static bool hide_setting(patch_handle_t overlay, void **args,
                         const patch_method_signature_t *sig, void *result) {
    (void)overlay;
    (void)sig;
    if (!args || !args[0] || !result) return false;
    const int id = *(int *)args[0];
    const int index = id >= MOD_SETTINGS_ID && id < MOD_SETTINGS_ID + ROW_LIMIT
        ? id - MOD_SETTINGS_ID : -1;
    if (index < 0 && page == PAGE_VANILLA) return false;
    bool visible = (index == ROW_BACK && page == PAGE_VANILLA) ||
                   (index >= ROW_MOD && index < ROW_FIRST && (page == PAGE_MODS || page == PAGE_CATEGORIES) &&
                    terraria_mod_settings_visible((size_t)(index - ROW_MOD), parent_mod));
    if (provider && page == PAGE_OPTIONS && index >= ROW_FIRST) {
        const size_t i = (size_t)(index - (index >= ROW_TOGGLE ? ROW_TOGGLE :
                                         index >= ROW_PULLDOWN ? ROW_PULLDOWN : ROW_FIRST));
        visible = i < provider->count && index == setting_row(i);
    }
    *(bool *)result = !visible;
    return true;
}

static void order_entries(patch_handle_t overlay, void **args, void *result,
                          const patch_method_signature_t *sig) {
    (void)result;
    (void)sig;
    if (!args || !args[0] || *(int *)args[0] != GENERAL_CATEGORY) return;
    patch_scope {
        patch_own(list, PATCH_NULL);
        patchlib_field_get_value(category_settings, overlay, &list);
        if (!patchlib_is_valid(list)) break;
        patch_own(array, patchlib_list_get_array(list));
        patch_own(size_field, patchlib_type_get_field(il2cpp_object_get_class(list), "_size"));
        if (!patchlib_is_valid(array) || !patchlib_is_valid(size_field)) break;
        int count = 0;
        patchlib_field_get_value(size_field, list, &count);
        if (count <= 0 || (size_t)count > patchlib_array_length(array)) break;
        size_t front = 0;
        int order[ROW_LIMIT], used = 0;
        order[used++] = ROW_BACK;
        if (page == PAGE_MODS || page == PAGE_CATEGORIES)
            for (size_t i = 0; i < TERRARIA_MOD_SETTINGS_MAX_PAGES; ++i)
                if (terraria_mod_settings_visible(i, parent_mod)) order[used++] = ROW_MOD + (int)i;
        if (page == PAGE_OPTIONS && provider)
            for (size_t i = 0; i < provider->count; ++i) order[used++] = setting_row(i);
        for (int k = 0; k < used && front < (size_t)count; ++k) {
            const int index = order[k];
            for (size_t i = front; i < (size_t)count; ++i) {
                patch_handle_t entry = PATCH_NULL;
                if (!patchlib_array_at(array, i, &entry) || row_index(entry) != index) continue;
                /* 行对象在 _allSettings 中仍有引用，可安全移动，不改变原版行的相对顺序。 */
                for (size_t j = i; j > front; --j) {
                    patch_handle_t previous = PATCH_NULL;
                    patchlib_array_at(array, j - 1, &previous);
                    patchlib_array_set(array, j, &previous);
                }
                patchlib_array_set(array, front++, &entry);
                break;
            }
        }
    }
}

static void set_value(size_t index, int value) {
    if (!provider->set(index, value)) TEKLOG_WARN("PE mod settings: value update rejected");
}

static bool input_flag(patch_handle_t method) {
    bool value = false;
    patchlib_method_invoke_args(method, PATCH_NULL, &value, NULL);
    return value;
}

static bool native_call(patch_handle_t method, patch_handle_t instance, void **args, void **result) {
    void *exception = NULL;
    void *value = il2cpp_runtime_invoke(method, instance, args, &exception);
    if (result) *result = value;
    return exception == NULL;
}

static void begin_input(int index) {
    close_input();
    if (!patchlib_method_invoke_args(input_clear, PATCH_NULL, NULL, NULL)) return;
    snprintf(draft, sizeof(draft), "%d", provider->get((size_t)index));
    input = index;
}

static bool read_draft(patch_handle_t option) {
    void *region_args[] = { option }, *boxed = NULL;
    if (!native_call(pick_region, PATCH_NULL, region_args, &boxed) || !boxed) return false;
    const int32_t *region = il2cpp_object_unbox(boxed);
    if (!region) return false;
    int32_t rect[4];
    memcpy(rect, region, sizeof(rect));
    patch_handle_t old = patchlib_string_create(draft);
    int limit = 11;
    bool no = false, yes = true;
    void *input_args[] = { old, rect, &limit, &no, &no, &no, &yes };
    void *text = NULL;
    if (!old || !native_call(input_read, PATCH_NULL, input_args, &text) || !text) return false;
    char *utf8 = patchlib_string_cstr(text);
    if (utf8) {
        if (strcmp(draft, utf8) != 0) bad_input = false;
        snprintf(draft, sizeof(draft), "%s", utf8);
        free(utf8);
    }
    return true;
}

static void apply_draft(void) {
    const terraria_mod_setting_t *row = &provider->settings[input];
    char *end;
    errno = 0;
    const long value = strtol(draft, &end, 10);
    if (!errno && end != draft && !*end && value >= row->min && value <= row->max &&
        provider->set((size_t)input, (int)value)) close_input();
    else bad_input = true;
}

static void draw_popup_panel(patch_handle_t panel) {
    bool no = false;
    uint64_t empty_color = 0;
    void *args[] = { panel, &no, &empty_color, &empty_color, &empty_color };
    native_call(panel_draw, PATCH_NULL, args, NULL);
}

static void draw_popup_text(patch_handle_t layout, patch_handle_t text) {
    float scale = 1.0f;
    bool no = false, yes = true;
    void *args[] = { layout, text, &scale, &no, &yes };
    native_call(string_draw, PATCH_NULL, args, NULL);
}

static bool draw_popup_button(patch_handle_t layout, patch_handle_t text, bool edit) {
    float scale = 1.0f;
    bool no = false, focus = !edit;
    void *args[] = { layout, NULL, text, &no, &scale, &no, &focus, &no, &edit };
    void *boxed = NULL;
    if (!native_call(button_draw, PATCH_NULL, args, &boxed) || !boxed) return false;
    const int *state = il2cpp_object_unbox(boxed);
    return state && *state == 0;
}

struct popup_geometry {
    const struct popup_layout_fields *fields;
    float x, y, width, height;
};

struct popup_saved_layout {
    int control, anchor;
    float location[2], size[2];
    bool size_override;
};

static void set_popup_geometry(patch_handle_t part, const struct popup_geometry *geometry,
                               struct popup_saved_layout *saved) {
    const struct popup_layout_fields *fields = geometry->fields;
    int screen = 0, centre = 18;
    /* 事务按钮以左上角定位；面板和文字布局以中心定位。 */
    const bool button = fields == &dialog_button;
    float position[] = { geometry->x - (button ? geometry->width * 0.5f : 0),
                         geometry->y - (button ? geometry->height * 0.5f : 0) };
    float size[] = { geometry->width, geometry->height };
    patchlib_field_get_value(fields->control, part, &saved->control);
    patchlib_field_get_value(fields->anchor, part, &saved->anchor);
    patchlib_field_get_value(fields->location, part, saved->location);
    patchlib_field_get_value(fields->size, part, saved->size);
    patchlib_field_set_value(fields->control, part, &screen);
    patchlib_field_set_value(fields->anchor, part, &centre);
    patchlib_field_set_value(fields->location, part, position);
    patchlib_field_set_value(fields->size, part, size);
    if (fields->size_override) {
        bool override = fields == &dialog_button;
        patchlib_field_get_value(fields->size_override, part, &saved->size_override);
        patchlib_field_set_value(fields->size_override, part, &override);
    }
}

static void restore_popup_geometry(patch_handle_t part, const struct popup_geometry *geometry,
                                   struct popup_saved_layout *saved) {
    const struct popup_layout_fields *fields = geometry->fields;
    patchlib_field_set_value(fields->control, part, &saved->control);
    patchlib_field_set_value(fields->anchor, part, &saved->anchor);
    patchlib_field_set_value(fields->location, part, saved->location);
    patchlib_field_set_value(fields->size, part, saved->size);
    if (fields->size_override) patchlib_field_set_value(fields->size_override, part, &saved->size_override);
}

static bool draw_number_popup(patch_handle_t overlay, void **args,
                               const patch_method_signature_t *sig, void *result) {
    (void)overlay;
    (void)args;
    (void)sig;
    (void)result;
    if (!modal_ready || input < 0 || !provider) return false;
    patch_handle_t layout = PATCH_NULL, parts[POPUP_FIELDS] = {0};
    patchlib_field_get_value(popup_layout, PATCH_NULL, &layout);
    if (!layout) { close_input(); return false; }
    for (size_t i = 0; i < POPUP_FIELDS; ++i) {
        patchlib_field_get_value(popup_fields[i], layout, &parts[i]);
        if (!parts[i]) { close_input(); return false; }
    }
    const terraria_mod_setting_t *row = &provider->settings[input];
    patch_handle_t title = named_text(row->label);
    patch_handle_t prompt = menu_text(bad_input ? "TEFModSettings.InvalidNumber" : "TEFModSettings.EnterNumber",
                                     bad_input ? "Enter a valid integer" : "Enter an integer");
    char *utf8 = patchlib_string_cstr(prompt);
    char *min_label = patchlib_string_cstr(menu_text("TEFModSettings.Min", "Min"));
    char *max_label = patchlib_string_cstr(menu_text("TEFModSettings.Max", "Max"));
    char message[160];
    snprintf(message, sizeof(message), "%s (%s: %d, %s: %d)", utf8 ? utf8 : "",
             min_label ? min_label : "Min", row->min, max_label ? max_label : "Max", row->max);
    free(utf8);
    free(min_label);
    free(max_label);
    patch_handle_t hint = patchlib_string_create(message);
    patch_handle_t cancel_text = menu_text("TEFModSettings.Cancel", "Cancel");
    patch_handle_t confirm_text = menu_text("TEFModSettings.Confirm", "Confirm");
    /* 布局单位由原版 UI 缩放；不按文字改变大小，也不污染联机弹窗共用的布局。 */
    const struct popup_geometry geometry[POPUP_FIELDS] = {
        [POPUP_BACK] = { &dialog_panel, 0, 0, 408, 154 },
        [POPUP_DIVIDER] = { &dialog_panel, 0, 28, 384, 2 },
        [POPUP_TITLE] = { &dialog_label, 0, -76, 320, 34 },
        [POPUP_MESSAGE] = { &dialog_label, 0, -40, 388, 28 },
        [POPUP_EDIT] = { &dialog_button, 0, -5, 230, 32 },
        [POPUP_CANCEL] = { &dialog_button, -85, 52, 130, 36 },
        [POPUP_OK] = { &dialog_button, 85, 52, 130, 36 },
    };
    struct popup_saved_layout saved[POPUP_FIELDS] = {0};
    for (size_t i = POPUP_BACK; i < POPUP_FIELDS; ++i) set_popup_geometry(parts[i], &geometry[i], &saved[i]);
    const bool read_ok = read_draft(parts[POPUP_EDIT]);
    draw_popup_panel(parts[POPUP_GREY]);
    draw_popup_panel(parts[POPUP_BACK]);
    draw_popup_panel(parts[POPUP_DIVIDER]);
    draw_popup_text(parts[POPUP_TITLE], title);
    char content[32];
    snprintf(content, sizeof(content), "%s|", draft);
    draw_popup_button(parts[POPUP_EDIT], patchlib_string_create(content), true);
    draw_popup_text(parts[POPUP_MESSAGE], hint);
    const bool canceled = draw_popup_button(parts[POPUP_CANCEL], cancel_text, false);
    const bool accepted = draw_popup_button(parts[POPUP_OK], confirm_text, false);
    for (size_t i = POPUP_BACK; i < POPUP_FIELDS; ++i) restore_popup_geometry(parts[i], &geometry[i], &saved[i]);
    if (!read_ok || canceled || input_flag(input_escape)) close_input();
    else if (accepted || input_flag(input_enter)) apply_draft();
    return true;
}

static bool block_for_popup(patch_handle_t overlay, void **args,
                            const patch_method_signature_t *sig, void *result) {
    (void)overlay;
    (void)args;
    (void)sig;
    (void)result;
    return modal_ready && input >= 0;
}

static bool close_page(patch_handle_t overlay, void **args,
                       const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    if (page == PAGE_VANILLA) return false;
    if (input >= 0) { close_input(); return true; }
    if (!close_pulldown(overlay)) {
        if (page == PAGE_OPTIONS && parent_mod < TERRARIA_MOD_SETTINGS_MAX_PAGES) navigate(PAGE_CATEGORIES);
        else navigate(page == PAGE_MODS ? PAGE_VANILLA : PAGE_MODS);
    }
    return true;
}

static bool shutdown_page(patch_handle_t overlay, void **args,
                          const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    close_pulldown(overlay);
    navigate(PAGE_VANILLA);
    return false;
}

static bool refresh_before_draw(patch_handle_t overlay, void **args,
                                const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    if (registry_revision != terraria_mod_settings_revision()) {
        registry_revision = terraria_mod_settings_revision();
        navigate(page == PAGE_VANILLA ? PAGE_VANILLA : PAGE_MODS);
    }
    modal_ready = input >= 0;
    if (!refresh_category) return false;
    refresh_category = false;
    int category = -1;
    patchlib_field_get_value(selected_field, overlay, &category);
    if (category == GENERAL_CATEGORY) {
        void *argv[] = { &category };
        patchlib_method_invoke_args(select_category, overlay, NULL, argv);
        if (reset_scroll) {
            float top = 0;
            patchlib_field_set_value(scroll_offset, overlay, &top);
        }
    }
    reset_scroll = false;
    return false;
}

static bool editable(size_t index) {
    return !provider->editable || provider->editable(index);
}

static bool option_text(patch_handle_t entry, void **args,
                        const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = row_index(entry);
    if (!result || index < 0) return false;
    patch_handle_t text = PATCH_NULL;
    if (index == ROW_BACK)
        text = menu_text("TEFModSettings.Title", "Mod Settings");
    else if (index >= ROW_MOD && index < ROW_FIRST) {
        const terraria_mod_settings_t *mod = terraria_mod_settings_page_at((size_t)(index - ROW_MOD));
        const char *group = page == PAGE_MODS ? terraria_mod_settings_group_title((size_t)(index - ROW_MOD)) : NULL;
        text = mod ? named_text(group ? group : mod->title)
            : menu_text("TEFModSettings.Empty", "No compatible mods");
    } else if (provider && index < ROW_PULLDOWN && (size_t)(index - ROW_FIRST) < provider->count)
        text = named_text(provider->settings[index - ROW_FIRST].label);
    *(patch_handle_t *)result = text ? text : patchlib_string_create("");
    return true;
}

static bool button_text(patch_handle_t entry, void **args,
                        const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = row_index(entry);
    if (!result || index < 0) return false;
    patch_handle_t value = PATCH_NULL;
    if (index == ROW_BACK)
        value = menu_text("TEFModSettings.View", "View");
    else if (index >= ROW_MOD && index < ROW_FIRST &&
             terraria_mod_settings_page_at((size_t)(index - ROW_MOD)))
        value = menu_text("TEFModSettings.View", "View");
    else if (provider && index >= ROW_FIRST && index < ROW_PULLDOWN &&
             (size_t)(index - ROW_FIRST) < provider->count) {
        const size_t i = (size_t)(index - ROW_FIRST);
        const terraria_mod_setting_t *row = &provider->settings[i];
        const int current = provider->get(i);
        if (!editable(i)) value = menu_text("TEFModSettings.CustomOnly", "Custom only");
        else if (!row->step) value = menu_text("TEFModSettings.Confirm", "Confirm");
        else if (row->choices && current >= row->min && current <= row->max)
            value = named_text(row->choices[current - row->min]);
        else {
            char number[48];
            snprintf(number, sizeof(number), "[ %d ]", current);
            value = patchlib_string_create(number);
        }
    }
    *(patch_handle_t *)result = value ? value : patchlib_string_create("");
    return true;
}

static bool open_settings(patch_handle_t entry, void **args,
                          const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    const int index = row_index(entry);
    if (index < 0) return false;
    if (index == ROW_BACK && page == PAGE_VANILLA) {
        navigate(PAGE_MODS);
    } else if (index >= ROW_MOD && index < ROW_FIRST && (page == PAGE_MODS || page == PAGE_CATEGORIES) &&
               terraria_mod_settings_visible((size_t)(index - ROW_MOD), parent_mod)) {
        const size_t slot = (size_t)(index - ROW_MOD);
        if (page == PAGE_MODS && terraria_mod_settings_group_title(slot)) {
            parent_mod = slot;
            navigate(PAGE_CATEGORIES);
        } else {
            selected_mod = slot;
            navigate(PAGE_OPTIONS);
        }
    } else if (page == PAGE_OPTIONS && provider && index >= ROW_FIRST && index < ROW_PULLDOWN &&
               (size_t)(index - ROW_FIRST) < provider->count) {
        const size_t i = (size_t)(index - ROW_FIRST);
        const terraria_mod_setting_t *row = &provider->settings[i];
        if (!editable(i)) return true;
        if (!row->step) set_value(i, 0);
        else if (!row->choices && input != (int)i) begin_input((int)i);
    }
    return true;
}

static int pulldown_index(patch_handle_t entry) {
    const int index = row_index(entry) - ROW_PULLDOWN;
    return provider && index >= 0 && (size_t)index < provider->count &&
           setting_row((size_t)index) == ROW_PULLDOWN + index ? index : -1;
}

static bool pulldown_title(patch_handle_t entry, void **args,
                           const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = pulldown_index(entry);
    if (index < 0 || !result) return false;
    *(patch_handle_t *)result = named_text(provider->settings[index].label);
    return true;
}

static bool pulldown_count(patch_handle_t entry, void **args,
                           const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = pulldown_index(entry);
    if (index < 0 || !result) return false;
    const terraria_mod_setting_t *row = &provider->settings[index];
    *(int *)result = row->max - row->min + 1;
    return true;
}

static bool pulldown_label(patch_handle_t entry, void **args,
                           const patch_method_signature_t *sig, void *result) {
    (void)sig;
    const int index = pulldown_index(entry);
    if (index < 0 || !result) return false;
    const terraria_mod_setting_t *row = &provider->settings[index];
    const int offset = args && args[0] ? *(int *)args[0] : provider->get((size_t)index) - row->min;
    *(patch_handle_t *)result = offset >= 0 && offset <= row->max - row->min
        ? named_text(row->choices[offset]) : patchlib_string_create("");
    return true;
}

static bool pulldown_value(patch_handle_t entry, void **args,
                           const patch_method_signature_t *sig, void *result) {
    (void)args;
    return pulldown_label(entry, NULL, sig, result);
}

static bool pulldown_choose(patch_handle_t entry, void **args,
                            const patch_method_signature_t *sig, void *result) {
    (void)sig;
    (void)result;
    const int index = pulldown_index(entry);
    if (index < 0) return false;
    if (!args || !args[0] || page != PAGE_OPTIONS || !editable((size_t)index)) return true;
    const terraria_mod_setting_t *row = &provider->settings[index];
    const int offset = *(int *)args[0];
    if (offset >= 0 && offset <= row->max - row->min) set_value((size_t)index, row->min + offset);
    return true;
}

static bool pulldown_disabled(patch_handle_t entry, void **args,
                              const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = pulldown_index(entry);
    if (index < 0 || !result) return false;
    *(bool *)result = !editable((size_t)index);
    return true;
}

static int toggle_index(patch_handle_t entry) {
    const int index = row_index(entry) - ROW_TOGGLE;
    return provider && index >= 0 && (size_t)index < provider->count &&
           setting_row((size_t)index) == ROW_TOGGLE + index ? index : -1;
}

static bool toggle_title(patch_handle_t entry, void **args,
                         const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = toggle_index(entry);
    if (index < 0 || !result) return false;
    *(patch_handle_t *)result = named_text(provider->settings[index].label);
    return true;
}

static bool toggle_on(patch_handle_t entry, void **args,
                      const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    if (toggle_index(entry) < 0 || !result) return false;
    *(patch_handle_t *)result = menu_text("TEFModSettings.On", "On");
    return true;
}

static bool toggle_off(patch_handle_t entry, void **args,
                       const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    if (toggle_index(entry) < 0 || !result) return false;
    *(patch_handle_t *)result = menu_text("TEFModSettings.Off", "Off");
    return true;
}

static bool toggle_value(patch_handle_t entry, void **args,
                         const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    const int index = toggle_index(entry);
    if (index < 0 || !result) return false;
    *(bool *)result = provider->get((size_t)index) != 0;
    return true;
}

static bool toggle_click(patch_handle_t entry, void **args,
                         const patch_method_signature_t *sig, void *result) {
    (void)args;
    (void)sig;
    (void)result;
    const int index = toggle_index(entry);
    if (index < 0) return false;
    if (page == PAGE_OPTIONS && editable((size_t)index)) set_value((size_t)index, !provider->get((size_t)index));
    return true;
}

static bool find_popup_geometry(struct popup_layout_fields *fields, patch_handle_t type,
                                const char *size, const char *size_override) {
    fields->control = patchlib_type_get_field(type, "AnchorControl");
    fields->anchor = patchlib_type_get_field(type, "Anchor");
    fields->location = patchlib_type_get_field(type, "Location");
    fields->size = size ? patchlib_type_get_field(type, size) : PATCH_NULL;
    fields->size_override = size_override ? patchlib_type_get_field(type, size_override) : PATCH_NULL;
    return fields->control && fields->anchor && fields->location && (!size || fields->size) &&
           (!size_override || fields->size_override);
}

void terraria_mod_settings_menu_install(void) {
    patch_handle_t overlay = patchlib_type_get_type("", "GUISettingsOverlay");
    patch_handle_t base = patchlib_type_get_type("", "GUISettingEntry");
    button_type = patchlib_type_get_type("", "GUIOpenUIButtonSetting");
    pulldown_type = patchlib_type_get_type("", "GUIPulldownSetting");
    toggle_type = patchlib_type_get_type("", "GUIToggleSetting");
    if (!overlay || !base || !button_type || !pulldown_type || !toggle_type) return;
    toggle_ctor = patchlib_type_get_method_by_param_count(toggle_type, ".ctor", 1);
    if (!toggle_ctor) return;
    pulldown_ctor = patchlib_type_get_method_by_param_count(pulldown_type, ".ctor", 4);
    pulldown_close = patchlib_type_get_method_by_param_count(pulldown_type, "CloseOptions", 0);
    pulldown_open = patchlib_type_get_field(pulldown_type, "displayOptions");
    overlay_entry = patchlib_type_get_field(overlay, "overlayEntry");
    if (!pulldown_ctor || !pulldown_close || !pulldown_open || !overlay_entry) return;
    all_settings = patchlib_type_get_field(overlay, "_allSettings");
    category_settings = patchlib_type_get_field(overlay, "_categorySettings");
    selected_field = patchlib_type_get_field(overlay, "Selected");
    scroll_offset = patchlib_type_get_field(overlay, "ScrollOffset");
    patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
    patch_handle_t transaction = patchlib_type_get_type("", "GUITransactionButton");
    patch_handle_t generic = patchlib_type_get_type("", "GenericPopup_Layout");
    patch_handle_t panel = patchlib_type_get_type("", "GUIPanel");
    patch_handle_t string_button = patchlib_type_get_type("", "GUIStringButton");
    patch_handle_t panel_layout = patchlib_type_get_type("", "Panel_Layout");
    patch_handle_t string_layout = patchlib_type_get_type("", "StringButton_Layout");
    patch_handle_t tx_layout = patchlib_type_get_type("", "TransactionButton_Layout");
    patch_handle_t base_layout = patchlib_type_get_type("", "Button_Layout");
    if (!main || !transaction || !generic || !panel || !string_button || !panel_layout ||
        !string_layout || !tx_layout || !base_layout) return;
    if (!find_popup_geometry(&dialog_panel, panel_layout, "Size", "AnchorForSize") ||
        !find_popup_geometry(&dialog_label, string_layout, "Size", NULL) ||
        !find_popup_geometry(&dialog_button, base_layout, NULL, NULL)) return;
    dialog_button.size = patchlib_type_get_field(tx_layout, "overloadedSize");
    dialog_button.size_override = patchlib_type_get_field(tx_layout, "overloadSize");
    if (!dialog_button.size || !dialog_button.size_override) return;
    input_read = patchlib_type_get_method_by_param_count(main, "GetInputText", 7);
    input_clear = patchlib_type_get_method_by_param_count(main, "clrInput", 0);
    input_close = patchlib_type_get_method_by_param_count(main, "CloseKeyboard", 0);
    input_enter = patchlib_type_get_method_by_param_count(main, "get_inputTextEnter", 0);
    input_escape = patchlib_type_get_method_by_param_count(main, "get_inputTextEscape", 0);
    popup_layout = patchlib_type_get_field(generic, "Instance");
    const char *const names[POPUP_FIELDS] = {
        "Greyout", "Backing", "MenuDivider", "Title", "Message", "EditBacking", "ButtonA", "ButtonC",
    };
    for (size_t i = 0; i < POPUP_FIELDS; ++i) {
        popup_fields[i] = patchlib_type_get_field(generic, names[i]);
        if (!popup_fields[i]) return;
    }
    panel_draw = patchlib_type_get_method_by_param_count(panel, "Draw", 5);
    string_draw = patchlib_type_get_method_by_param_count(string_button, "DrawButton", 5);
    button_draw = patchlib_type_get_method_by_param_count(transaction, "Draw", 9);
    pick_region = patchlib_type_get_method_by_param_count(transaction, "GetPickRegion", 1);
    if (!input_read || !input_clear || !input_close || !input_enter || !input_escape ||
        !popup_layout || !panel_draw || !string_draw || !button_draw || !pick_region) return;
    select_category = patchlib_type_get_method_by_param_count(overlay, "SetCategory", 1);
    entry_id = patchlib_type_get_field(base, "_id");
    entry_order = patchlib_type_get_field(base, "_sortId");
    entry_category = patchlib_type_get_field(base, "_category");
    button_ctor = patchlib_type_get_method_by_param_count(button_type, ".ctor", 1);
    if (!all_settings || !category_settings || !selected_field || !scroll_offset || !select_category ||
        !entry_id || !entry_order || !entry_category || !button_ctor) return;

    /* 先装文字和点击处理，任一失败都不插入设置项。 */
    patch_scope {
        patch_own(title_draw, patchlib_type_get_method_by_param_count(overlay, "DrawTitle", 0));
        patch_own(backing_draw, patchlib_type_get_method_by_param_count(overlay, "DrawBacking", 0));
        patch_own(category_draw, patchlib_type_get_method_by_param_count(overlay, "DrawCategories", 0));
        patch_own(options_draw, patchlib_type_get_method_by_param_count(overlay, "DrawCategoryOptions", 0));
        patch_own(main_buttons, patchlib_type_get_method_by_param_count(overlay, "DrawMainButtons", 0));
        patch_own(option, patchlib_type_get_method_by_param_count(button_type, "GetOption", 0));
        patch_own(caption, patchlib_type_get_method_by_param_count(button_type, "GetButtonCaption", 0));
        patch_own(open, patchlib_type_get_method_by_param_count(button_type, "OpenUI", 0));
        patch_own(hidden, patchlib_type_get_method_by_param_count(overlay, "IsHidden", 1));
        patch_own(draw, patchlib_type_get_method_by_param_count(overlay, "Draw", 0));
        patch_own(shutdown, patchlib_type_get_method_by_param_count(overlay, "Shutdown", 0));
        patch_own(close, patchlib_type_get_method_by_param_count(overlay, "Close", 0));
        patch_own(pd_title, patchlib_type_get_method_by_param_count(pulldown_type, "GetTitle", 0));
        patch_own(pd_count, patchlib_type_get_method_by_param_count(pulldown_type, "GetNumberOfOptions", 0));
        patch_own(pd_label, patchlib_type_get_method_by_param_count(pulldown_type, "GetOption", 1));
        patch_own(pd_value, patchlib_type_get_method_by_param_count(pulldown_type, "GetValue", 0));
        patch_own(pd_choose, patchlib_type_get_method_by_param_count(pulldown_type, "SetOption", 1));
        patch_own(pd_disabled, patchlib_type_get_method_by_param_count(pulldown_type, "OptionDisabled", 1));
        patch_own(toggle_label, patchlib_type_get_method_by_param_count(toggle_type, "GetOption", 0));
        patch_own(toggle_state, patchlib_type_get_method_by_param_count(toggle_type, "GetSelected", 0));
        patch_own(toggle_apply, patchlib_type_get_method_by_param_count(toggle_type, "Toggle", 0));
        patch_own(toggle_on_label, patchlib_type_get_method_by_param_count(toggle_type, "GetOptionOn", 0));
        patch_own(toggle_off_label, patchlib_type_get_method_by_param_count(toggle_type, "GetOptionOff", 0));
        if (!toggle_on_label || !toggle_off_label || !toggle_label || !toggle_state || !toggle_apply ||
            !title_draw || !backing_draw || !category_draw || !options_draw || !main_buttons || !option ||
            !caption || !open || !hidden || !draw || !shutdown || !close ||
            !pd_title || !pd_count || !pd_label || !pd_value || !pd_choose || !pd_disabled) break;
        if (patchlib_install_prepost_hook(toggle_on_label, toggle_on, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(toggle_off_label, toggle_off, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(toggle_label, toggle_title, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(toggle_state, toggle_value, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(toggle_apply, toggle_click, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_title, pulldown_title, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_count, pulldown_count, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_label, pulldown_label, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_value, pulldown_value, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_choose, pulldown_choose, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(pd_disabled, pulldown_disabled, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(title_draw, draw_number_popup, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(backing_draw, block_for_popup, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(category_draw, block_for_popup, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(options_draw, block_for_popup, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(main_buttons, block_for_popup, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(option, option_text, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(caption, button_text, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(open, open_settings, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(hidden, hide_setting, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(draw, refresh_before_draw, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(shutdown, shutdown_page, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(close, close_page, NULL) == PATCH_HOOK_INVALID_ID ||
            patchlib_install_prepost_hook(select_category, add_entry, order_entries) == PATCH_HOOK_INVALID_ID) {
            TEKLOG_WARN("PE mod settings: menu hook unavailable");
            break;
        }
        patch_own(text_type, patchlib_type_get_type("Terraria.Localization", "LocalizedText"));
        if (patchlib_is_valid(text_type))
            text_value = patchlib_type_get_method_by_param_count(text_type, "get_Value", 0);
        terraria_language_manager_register_callback(terraria_mod_settings_language);
        TEKLOG_DEBUG("PE mod settings: menu hooks installed");
    }
}
