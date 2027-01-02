/*******************************************************************************
 * tefkernel - language_manager
 * Copyright (C) 2026 eternalfuture-e38299
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 *
 * Author: eternalfuture-e38299
 * GitHub: https://github.com/eternalfuture-e38299
 * Created: 2026/9/16
 *******************************************************************************/

#include "internal/terraria/wrapper/language_manager.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/struct/string.h"
#include "tefstd/vector.h"
#include "terraria/wrapper/buff_manager.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct language_entry {
    const void *owner;
    int culture;
    char *category, *key, *text;
    struct language_entry *next;
    struct language_entry *hash_next;
} language_entry_t;

static language_entry_t *texts;
#define LANGUAGE_BUCKETS 4096
static language_entry_t *text_buckets[LANGUAGE_BUCKETS];
static char *text_json[13];
static bool text_callback_registered;
static bool text_dirty = true;
static int last_text_culture;
static const char ui_category[] = "TEFModUI";

language_culture_t terraria_language_manager_get_current_culture(void) {
    return last_text_culture >= LANGUAGE_ENGLISH && last_text_culture <= LANGUAGE_CHINESE_TRADITIONAL
        ? (language_culture_t)last_text_culture : LANGUAGE_UNKNOWN;
}

/* 注册时按所有者和文本键查找，避免大量 NPC 心情反复扫描整张表。 */
static size_t text_bucket(const void *owner, int culture, const char *category, const char *key) {
    uintptr_t hash = (!strcmp(category, ui_category) ? 0 : (uintptr_t)owner) ^ (unsigned)culture;
    for (const unsigned char *p = (const unsigned char *)category; *p; ++p)
        hash = (hash ^ *p) * 16777619u;
    hash = (hash ^ 0xffu) * 16777619u;
    for (const unsigned char *p = (const unsigned char *)key; *p; ++p)
        hash = (hash ^ *p) * 16777619u;
    return (size_t)hash & (LANGUAGE_BUCKETS - 1);
}

static const char *find_ui_text(const char *key, int culture) {
    const size_t bucket = text_bucket(NULL, culture, ui_category, key);
    for (const language_entry_t *e = text_buckets[bucket]; e; e = e->hash_next)
        if (e->culture == culture && !strcmp(e->category, ui_category) && !strcmp(e->key, key))
            return e->text;
    return NULL;
}

const char *terraria_language_manager_ui_text(const char *key) {
    const size_t prefix = sizeof(ui_category) - 1;
    if (!key || strncmp(key, ui_category, prefix) || key[prefix] != '.') return NULL;
    key += prefix + 1;
    const char *text = find_ui_text(key, terraria_language_manager_get_current_culture());
    return text ? text : find_ui_text(key, LANGUAGE_ENGLISH);
}

static char *copy_text(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* JSON 字符串中的控制字符需要转义。 */
static size_t escaped_size(const char *s) {
    size_t n = 2;
    for (; *s; ++s) n += (unsigned char)*s < 32 ? 6 : (*s == '"' || *s == '\\') ? 2 : 1;
    return n;
}

static char *escape_text(char *out, const char *s) {
    static const char hex[] = "0123456789abcdef";
    *out++ = '"';
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c < 32) {
            *out++ = '\\'; *out++ = 'u'; *out++ = '0'; *out++ = '0';
            *out++ = hex[c >> 4]; *out++ = hex[c & 15];
        } else {
            if (c == '"' || c == '\\') *out++ = '\\';
            *out++ = (char)c;
        }
    }
    *out++ = '"';
    return out;
}

static void rebuild_text_json(void);
static const char *localized_entries(language_culture_t culture) {
    if (text_dirty) rebuild_text_json();
    return culture > 0 && culture < 13 ? text_json[culture] : NULL;
}

typedef struct {
    const language_entry_t *entry;
    size_t order;
} language_sort_entry_t;

static int compare_language_entries(const void *left, const void *right) {
    const language_sort_entry_t *a = left, *b = right;
    int category = strcmp(a->entry->category, b->entry->category);
    if (category) return category;
    return (a->order > b->order) - (a->order < b->order);
}

static void rebuild_text_json(void) {
    text_dirty = false;
    for (int c = 1; c < 13; ++c) {
        size_t size = 4, count = 0;
        for (language_entry_t *e = texts; e; e = e->next)
            if (e->culture == c) {
                size += escaped_size(e->category) + escaped_size(e->key) + escaped_size(e->text) + 6;
                ++count;
            }
        language_sort_entry_t *entries = count ? malloc(count * sizeof(*entries)) : NULL;
        if (count && !entries) { text_dirty = true; continue; }
        size_t index = 0;
        for (language_entry_t *e = texts; e; e = e->next)
            if (e->culture == c) {
                entries[index].entry = e;
                entries[index].order = index;
                ++index;
            }
        if (count > 1) qsort(entries, count, sizeof(*entries), compare_language_entries);
        char *json = malloc(size);
        if (!json) { free(entries); text_dirty = true; continue; }
        char *p = json;
        *p++ = '{';
        bool first = true;
        /* 排序后连续输出同一分类，避免逐项扫描整张表。 */
        for (size_t i = 0; i < count; ++i) {
            const language_entry_t *e = entries[i].entry;
            bool new_category = i == 0 || strcmp(entries[i - 1].entry->category, e->category);
            if (new_category) {
                if (i) *p++ = '}';
                if (!first) *p++ = ',';
                first = false;
                p = escape_text(p, e->category); *p++ = ':'; *p++ = '{';
            } else {
                *p++ = ',';
            }
            p = escape_text(p, e->key); *p++ = ':'; p = escape_text(p, e->text);
        }
        if (count) *p++ = '}';
        *p++ = '}'; *p = 0;
        free(entries);
        free(text_json[c]);
        text_json[c] = json;
    }
}

static void free_text_entry(language_entry_t *e) {
    free(e->category); free(e->key); free(e->text); free(e);
}

bool terraria_language_manager_set_text(const void *owner, language_culture_t culture,
                                       const char *category, const char *key, const char *text) {
    if (!owner || culture < 1 || culture > 12 || !category || !key || !text) return false;
    char *value = copy_text(text);
    if (!value) return false;
    size_t bucket = text_bucket(owner, culture, category, key);
    for (language_entry_t *e = text_buckets[bucket]; e; e = e->hash_next) {
        if (e->owner == owner && e->culture == culture && !strcmp(e->category, category) && !strcmp(e->key, key)) {
            free(e->text); e->text = value; text_dirty = true; return true;
        }
    }
    language_entry_t *e = calloc(1, sizeof(*e));
    if (!e) { free(value); return false; }
    e->owner = owner; e->culture = culture; e->text = value;
    e->category = copy_text(category); e->key = copy_text(key);
    if (!e->category || !e->key) { free_text_entry(e); return false; }
    e->next = texts; texts = e;
    e->hash_next = text_buckets[bucket]; text_buckets[bucket] = e;
    if (!text_callback_registered) {
        terraria_language_manager_register_callback(localized_entries);
        text_callback_registered = true;
    }
    text_dirty = true;
    return true;
}

void terraria_language_manager_remove_texts(const void *owner) {
    for (language_entry_t **link = &texts; *link;) {
        language_entry_t *e = *link;
        if (e->owner != owner) { link = &e->next; continue; }
        size_t bucket = text_bucket(e->owner, e->culture, e->category, e->key);
        language_entry_t **hash_link = &text_buckets[bucket];
        while (*hash_link != e) hash_link = &(*hash_link)->hash_next;
        *hash_link = e->hash_next;
        *link = e->next; free_text_entry(e);
    }
    text_dirty = true;
}

void terraria_language_manager_npc_moods(const void *owner, const char *loader,
                                          const char *mod, const char *name) {
    if (!owner || !loader || !mod || !name) return;
    size_t n = strlen(loader) + strlen(mod) + strlen(name) + 24;
    char *category = malloc(n);
    if (!category) return;
    snprintf(category, n, "TownNPCMood_TEF.NPC/%s/%s/%s", loader, mod, name);
    static const char *keys[] = {"FarFromHome", "LoveBiome", "LikeBiome", "DislikeBiome",
        "HateBiome", "HateCrowded", "DislikeCrowded", "LoveSpace", "LikeNPC_Princess", "Content"};
    static const char *en[] = {"I'm too far from home.", "I love {BiomeName}.", "I like {BiomeName}.",
        "I dislike {BiomeName}.", "I can't stand this place.", "It's far too crowded here!",
        "It's a little crowded here.", "I love having so much space.", "I like having the Princess nearby.",
        "I'm comfortable here."};
    static const char *zh[] = {"我离家太远了。", "我特别喜欢{BiomeName}。", "我喜欢{BiomeName}。",
        "我不喜欢{BiomeName}。", "我受不了这里的环境。", "这里实在太挤了！", "这里有点挤。",
        "我喜欢这里的宽敞。", "我喜欢和公主做邻居。", "我在这里住得挺舒服。"};
    for (int c = 1; c <= 12; ++c)
        for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i)
            terraria_language_manager_set_text(owner, (language_culture_t)c, category, keys[i],
                c == LANGUAGE_CHINESE_SIMPLIFIED || c == LANGUAGE_CHINESE_TRADITIONAL ? zh[i] : en[i]);
    free(category);
}

static tefstd_vector_t g_callback;

static patch_handle_t localized_text_ctor =
    PATCH_NULL; // LocalizedText(string key, string text)
static patch_handle_t localized_text_type = PATCH_NULL;

static patch_handle_t language_get_text =
    PATCH_NULL; // static LocalizedText GetText(string key)

static patch_handle_t load_text_json =
    PATCH_NULL; // void LoadLanguageFromFileText(string fileText)
// void LoadLanguageFromFileTextJson(string fileText, bool canCreateCategories)

static patch_handle_t process_copy_commands_in_texts =
    PATCH_NULL; // void ProcessCopyCommandsInTexts()

static patch_handle_t legacy_id_f = PATCH_NULL;

static void load_language_postfix(patch_handle_t instance, void **args,
                                  void *result,
                                  const patch_method_signature_t *sig_info) {
  if (!instance || !args[0])
    return;

  if (!patchlib_is_valid(*(patch_handle_t *)args[0]))
    return;

  int legacy_id = 0;
  patchlib_field_get_value(legacy_id_f, *(patch_handle_t *)args[0], &legacy_id);
  const bool culture_changed = legacy_id != last_text_culture;
  last_text_culture = legacy_id;

  for (int i = 0; i < tefstd_vector_size(&g_callback); ++i) {
    terraria_languager_manager_get_localized_text_t callback =
        *(terraria_languager_manager_get_localized_text_t *)tefstd_vector_at(
            &g_callback, i);

    const char *callback_text = callback((language_culture_t)legacy_id);
#if __ANDROID__
    if (callback_text) {
      void (*load_content)(void *, void *) = ((
          void (*)(void *, void *))patchlib_method_get_pointer(load_text_json));
      load_content(instance, patchlib_string_create(callback_text));
    }
#else
    if (callback_text) {
      patch_handle_t content =
          patchlib_string_create(callback((language_culture_t)legacy_id));
      bool can_create_categories = true;
      void *iargs[2] = {&content, &can_create_categories};
      patchlib_method_invoke_args(load_text_json, instance, NULL, iargs);

      patchlib_free(content);
    }
#endif
  }

#if __ANDROID__
  ((void (*)(void *))patchlib_method_get_pointer(
      process_copy_commands_in_texts))(instance);
#else
  patchlib_method_invoke_args(process_copy_commands_in_texts, instance, NULL,
                              NULL);
#endif
  if (culture_changed) {
    terraria_buff_manager_refresh_display_text(NULL);
  }
}

// LocalizedText.Empty 与 LanguageManager.Instance 存在静态初始化顺序问题：
// 如果先触碰 LocalizedText.Empty，LanguageManager 的静态构造函数会把尚未
// 赋值的 LocalizedText.Empty（null）写进 _localizedTexts，随后游戏调用
// SetAllTextValuesToKeys() 时就会 NRE。这里通过读取静态字段 Instance
// 强制 LanguageManager 先完成初始化。
void terraria_language_manager_ensure_initialized() {
  patch_handle_t language_manager_type =
      patchlib_type_get_type("Terraria.Localization", "LanguageManager");
  if (!patchlib_is_valid(language_manager_type))
    return;

  patch_handle_t instance_field =
      patchlib_type_get_field(language_manager_type, "Instance");
  if (patchlib_is_valid(instance_field)) {
    patch_handle_t instance = PATCH_NULL;
    patchlib_field_get_value(instance_field, PATCH_NULL, &instance);
    if (patchlib_is_valid(instance))
      patchlib_free(instance);
    patchlib_free(instance_field);
  }

  patchlib_free(language_manager_type);
}

void terraria_language_manager_init() {
  tefstd_vector_init(&g_callback,
                     sizeof(terraria_languager_manager_get_localized_text_t));

  localized_text_type =
      patchlib_type_get_type("Terraria.Localization", "LocalizedText");
  localized_text_ctor =
      patchlib_type_get_method_by_param_count(localized_text_type, ".ctor", 2);

  patch_handle_t language_type =
      patchlib_type_get_type("Terraria.Localization", "Language");
  language_get_text =
      patchlib_type_get_method_by_param_count(language_type, "GetText", 1);

  patch_handle_t language_manager_type =
      patchlib_type_get_type("Terraria.Localization", "LanguageManager");

  load_text_json =
#if __ANDROID__
      patchlib_type_get_method_by_param_count(language_manager_type,
                                              "LoadLanguageFromFileText", 1);
#else
      patchlib_type_get_method_by_param_count(
          language_manager_type, "LoadLanguageFromFileTextJson", 2);
#endif
  process_copy_commands_in_texts = patchlib_type_get_method_by_param_count(
      language_manager_type, "ProcessCopyCommandsInTexts", 0);

  patch_handle_t load_language =
      patchlib_type_get_method(language_manager_type, "LoadLanguage");
  patchlib_install_prepost_hook(load_language, NULL, load_language_postfix);

  patch_handle_t game_culture =
      patchlib_type_get_type("Terraria.Localization", "GameCulture");
  legacy_id_f = patchlib_type_get_field(game_culture, "LegacyId");

  patchlib_free(game_culture);
  patchlib_free(localized_text_type);
  patchlib_free(language_type);
  patchlib_free(language_manager_type);
  patchlib_free(load_language);
}

patch_handle_t
terraria_language_manager_create_localized_text(const char *key,
                                                const char *value) {

#if __ANDROID__
  patch_handle_t localized_text =
      patchlib_type_new_instance(localized_text_type);
  ((void (*)(void *, void *, void *))patchlib_method_get_pointer(
      localized_text_ctor))(localized_text, patchlib_string_create(key),
                            patchlib_string_create(value));
  return localized_text;
#else

  patch_handle_t localized_text = PATCH_NULL;
  patch_handle_t nkey = patchlib_string_create(key);
  patch_handle_t nvalue = patchlib_string_create(value);
  void *args[2] = {&nkey, &nvalue};
  patchlib_constructor_invoke(localized_text_ctor, &localized_text, args);

  patchlib_free(nkey);
  patchlib_free(nvalue);

  return localized_text;
#endif
}

patch_handle_t terraria_language_manager_get_localized_text(const char *key) {
#if __ANDROID__
  return ((void *(*)(void *))patchlib_method_get_pointer(language_get_text))(
      patchlib_string_create(key));
#else
  patch_handle_t nkey = patchlib_string_create(key);
  patch_handle_t localized_text = PATCH_NULL;
  void *args[1] = {&nkey};

patchlib_method_invoke_args(language_get_text, NULL,
                                                      &localized_text, args);
  patchlib_free(nkey);
  return localized_text;
#endif
}

void terraria_language_manager_register_callback(
    terraria_languager_manager_get_localized_text_t callback) {
  tefstd_vector_push_back(&g_callback, &callback);
}

bool terraria_language_manager_unregister_callback(
    terraria_languager_manager_get_localized_text_t callback) {
  if (!callback)
    return false;
  const size_t n = tefstd_vector_size(&g_callback);
  for (size_t i = 0; i < n; ++i) {
    terraria_languager_manager_get_localized_text_t *p =
        tefstd_vector_at(&g_callback, i);
    if (p && *p == callback)
      return tefstd_vector_erase(&g_callback, i, NULL);
  }
  return false;
}
