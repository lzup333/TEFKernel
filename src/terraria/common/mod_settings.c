#include "internal/terraria/mod_settings.h"

#include <stdint.h>

static const terraria_mod_settings_t *pages[TERRARIA_MOD_SETTINGS_MAX_PAGES];
static const void *groups[TERRARIA_MOD_SETTINGS_MAX_PAGES];
static const char *titles[TERRARIA_MOD_SETTINGS_MAX_PAGES];
static size_t revision;

static bool register_page(const void *group, const char *title, const terraria_mod_settings_t *settings) {
    if (!settings || !settings->title || !settings->settings ||
        !settings->get || !settings->set || !settings->count ||
        settings->count > TERRARIA_MOD_SETTINGS_MAX_ROWS) return false;
    for (size_t i = 0; i < settings->count; ++i) {
        const terraria_mod_setting_t *row = &settings->settings[i];
        if (group && row->label && !row->choices && !row->step && !row->min && !row->max) continue;
        if (!row->label || row->min > row->max || row->step <= 0 ||
            (row->choices && (int64_t)row->max - row->min >= 12)) return false;
        if (row->choices) {
            for (int64_t j = 0; j <= (int64_t)row->max - row->min; ++j)
                if (!row->choices[j]) return false;
        }
    }
    size_t slot = TERRARIA_MOD_SETTINGS_MAX_PAGES;
    for (size_t i = 0; i < TERRARIA_MOD_SETTINGS_MAX_PAGES; ++i) {
        if (pages[i] == settings) return false;
        if (!pages[i] && slot == TERRARIA_MOD_SETTINGS_MAX_PAGES) slot = i;
    }
    if (slot == TERRARIA_MOD_SETTINGS_MAX_PAGES) return false;
    pages[slot] = settings;
    groups[slot] = group;
    titles[slot] = title;
    ++revision;
    return true;
}

bool terraria_mod_settings_register_page(const terraria_mod_settings_t *settings) {
    return register_page(NULL, NULL, settings);
}

bool terraria_mod_settings_register_category(const void *group, const char *title,
                                            const terraria_mod_settings_t *settings) {
    return group && title && *title && register_page(group, title, settings);
}

const char *terraria_mod_settings_group_title(size_t slot) {
    return slot < TERRARIA_MOD_SETTINGS_MAX_PAGES ? titles[slot] : NULL;
}

bool terraria_mod_settings_visible(size_t slot, size_t parent) {
    if (!terraria_mod_settings_page_at(slot)) return false;
    if (parent < TERRARIA_MOD_SETTINGS_MAX_PAGES)
        return groups[parent] && groups[parent] == groups[slot];
    // 根目录只展示每组的首个页面，注销后自动由下一个分类接替。
    if (groups[slot])
        for (size_t i = 0; i < slot; ++i)
            if (groups[i] == groups[slot]) return false;
    return true;
}

void terraria_mod_settings_unregister_page(const terraria_mod_settings_t *settings) {
    if (!settings) return;
    for (size_t i = 0; i < TERRARIA_MOD_SETTINGS_MAX_PAGES; ++i) {
        if (pages[i] != settings) continue;
        pages[i] = NULL;
        groups[i] = NULL;
        titles[i] = NULL;
        ++revision;
        return;
    }
}

const terraria_mod_settings_t *terraria_mod_settings_page_at(size_t slot) {
    return slot < TERRARIA_MOD_SETTINGS_MAX_PAGES ? pages[slot] : NULL;
}

size_t terraria_mod_settings_revision(void) { return revision; }

const char *terraria_mod_settings_language(language_culture_t culture) {
    switch (culture) {
        case LANGUAGE_CHINESE_SIMPLIFIED:
            return "{\"TEFModSettings\":{\"Title\":\"模组设置\",\"View\":\"查看\",\"Back\":\"返回\","
                   "\"Empty\":\"暂无支持配置的模组\",\"On\":\"开启\",\"Off\":\"关闭\",\"CustomOnly\":\"仅自定义档\","
                   "\"EnterNumber\":\"请输入整数\",\"InvalidNumber\":\"请输入范围内的整数\",\"Min\":\"最小值\",\"Max\":\"最大值\","
                   "\"Cancel\":\"取消\",\"Confirm\":\"确认\"}}";
        case LANGUAGE_CHINESE_TRADITIONAL:
            return "{\"TEFModSettings\":{\"Title\":\"模組設定\",\"View\":\"查看\",\"Back\":\"返回\","
                   "\"Empty\":\"暫無支援設定的模組\",\"On\":\"開啟\",\"Off\":\"關閉\",\"CustomOnly\":\"僅自訂檔\","
                   "\"EnterNumber\":\"請輸入整數\",\"InvalidNumber\":\"請輸入範圍內的整數\",\"Min\":\"最小值\",\"Max\":\"最大值\","
                   "\"Cancel\":\"取消\",\"Confirm\":\"確認\"}}";
        default:
            return "{\"TEFModSettings\":{\"Title\":\"Mod Settings\",\"View\":\"View\","
                   "\"Back\":\"Back\",\"Empty\":\"No compatible mods\",\"On\":\"On\",\"Off\":\"Off\"}}";
    }
}
