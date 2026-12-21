#include "internal/terraria/mod_settings.h"

#include <stdint.h>

static const terraria_mod_settings_t *pages[TERRARIA_MOD_SETTINGS_MAX_PAGES];
static size_t revision;

bool terraria_mod_settings_register_page(const terraria_mod_settings_t *settings) {
    if (!settings || !settings->title || !settings->settings ||
        !settings->get || !settings->set || !settings->count ||
        settings->count > TERRARIA_MOD_SETTINGS_MAX_ROWS) return false;
    for (size_t i = 0; i < settings->count; ++i) {
        const terraria_mod_setting_t *row = &settings->settings[i];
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
    ++revision;
    return true;
}

void terraria_mod_settings_unregister_page(const terraria_mod_settings_t *settings) {
    if (!settings) return;
    for (size_t i = 0; i < TERRARIA_MOD_SETTINGS_MAX_PAGES; ++i) {
        if (pages[i] != settings) continue;
        pages[i] = NULL;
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
