/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "terraria/wrapper/content_defaults.h"
#include "terraria/wrapper/audio_manager.h"

#include <string.h>
#include <stdlib.h>

#include "internal/log.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/type.h"
#include "terraria/core/npc_manager.h"
#include "terraria/wrapper/npc_manager.h"

void terraria_content_write_default(patch_handle_t instance, patch_handle_t field,
                                    patch_type_t type, const void *value) {
    if (!patchlib_is_valid(field) || !instance || !value)
        return;
#if defined(__ANDROID__)
    const size_t size = get_size_from_patch_type(type);
    void *address = size ? patchlib_field_get_pointer(field, instance) : NULL;
    if (address)
        memcpy(address, value, size);
#else
    (void)type;
    patchlib_field_set_value(field, instance, (void *)value);
#endif
}

int terraria_content_difficulty_tier(float difficulty) {
    if (difficulty >= 4.0f)
        return 4;
    if (difficulty >= 3.0f)
        return 3;
    if (difficulty >= 2.0f)
        return 2;
    return difficulty >= 1.0f ? 1 : 0;
}

typedef struct default_value {
    terraria_content_kind_t kind;
    void *content;
    char *name;
    patch_handle_t field;
    patch_type_t type;
    size_t size;
    char *reference;
    terraria_content_kind_t target_kind;
    int fallback;
    _Alignas(uint64_t) unsigned char value[sizeof(double) > sizeof(uint64_t) ? sizeof(double) : sizeof(uint64_t)];
    struct default_value *next;
} default_value_t;

#define DEFAULT_BUCKETS 256
static default_value_t *defaults[DEFAULT_BUCKETS];

typedef struct vanilla_sound {
    terraria_content_kind_t kind;
    void *content;
    char *field, *name;
    patch_handle_t target, style;
    struct vanilla_sound *next;
} vanilla_sound_t;
static vanilla_sound_t *vanilla_sounds;
typedef struct sound_binding {
    terraria_content_kind_t kind;
    void *content;
    terraria_content_sound_event_t event;
    terraria_audio_t *audio;
    struct sound_binding *next;
} sound_binding_t;
static sound_binding_t *sounds;
static patch_handle_t content_field(const char *class_name, const char *field_name);
static const char *content_class(terraria_content_kind_t kind);

typedef struct object_default {
    terraria_content_kind_t kind;
    void *content;
    patch_handle_t field, value;
    patch_type_t type;
    char *name;
    void *root;
    struct object_default *next;
} object_default_t;
static object_default_t *object_defaults;

static void free_object_default(object_default_t *entry) {
#ifdef __ANDROID__
    if (entry->root) patchlib_object_unroot(entry->root);
#else
    if (entry->type == PATCH_OBJECT) patchlib_free(entry->value);
#endif
    patchlib_free(entry->field);
    free(entry->name);
    free(entry);
}

bool terraria_content_set_object_default(terraria_content_kind_t kind, void *content,
                                          const char *name, patch_handle_t value) {
    const char *cls_name = content_class(kind);
    if (!cls_name || !content || !name) return false;
    patch_handle_t cls = patchlib_type_get_type("Terraria", cls_name);
    patch_handle_t field = patchlib_is_valid(cls) ? patchlib_type_get_field(cls, name) : PATCH_NULL;
    patch_type_t type = patchlib_is_valid(field) ? patchlib_field_get_type(field) : PATCH_VOID;
    if (!patchlib_is_valid(field) || (type != PATCH_OBJECT && type != PATCH_POINTER)) {
        patchlib_free(field); patchlib_free(cls); return false;
    }
    object_default_t *entry = calloc(1, sizeof(*entry));
    if (!entry) { patchlib_free(field); patchlib_free(cls); return false; }
    entry->kind = kind; entry->content = content; entry->field = field; entry->type = type;
    entry->name = strdup(name);
    if (!entry->name) { patchlib_free(field); patchlib_free(cls); free(entry); return false; }
    if (type == PATCH_POINTER) {
        entry->value = value;
    } else {
#ifdef __ANDROID__
    entry->value = value;
    entry->root = value ? patchlib_object_root(value) : NULL;
    if (value && !entry->root) { patchlib_free(field); patchlib_free(cls); free(entry->name); free(entry); return false; }
#else
    entry->value = value ? patchlib_handle_copy(value) : PATCH_NULL;
    if (value && !entry->value) { patchlib_free(field); patchlib_free(cls); free(entry->name); free(entry); return false; }
#endif
    }
    patchlib_free(cls);
    for (object_default_t **link = &object_defaults; *link; link = &(*link)->next) {
        object_default_t *old = *link;
        if (old->kind == kind && old->content == content &&
            strcmp(old->name, name) == 0) {
            *link = old->next;
            free_object_default(old);
            break;
        }
    }
    entry->next = object_defaults; object_defaults = entry;
    return true;
}

bool terraria_content_bind_vanilla_sound(terraria_content_kind_t kind, void *content,
                                        const char *field, const char *sound_id) {
    if (!content || !field || !sound_id) return false;
    patch_handle_t style = terraria_audio_manager_get_vanilla(sound_id);
    if (!patchlib_is_valid(style)) {
        TEKLOG_ERROR("content sound: SoundID.%s is missing or uninitialized", sound_id);
        return false;
    }
    const char *class_name = content_class(kind);
    /* 弹幕销毁音效由内核播放，原版 Projectile 没有 KillSound 字段。 */
    bool projectile_death = kind == TERRARIA_CONTENT_PROJECTILE && !strcmp(field, "KillSound");
    patch_handle_t target = !projectile_death && class_name ? content_field(class_name, field) : PATCH_NULL;
    if (!projectile_death && !patchlib_is_valid(target)) {
        TEKLOG_ERROR("content sound: Terraria.%s.%s was not found",
                     class_name ? class_name : "(unknown)", field);
        patchlib_free(style);
        return false;
    }
    vanilla_sound_t *s = calloc(1, sizeof(*s));
    if (!s) { patchlib_free(target); patchlib_free(style); return false; }
    s->field = strdup(field);
    s->name = strdup(sound_id);
    if (!s->field || !s->name) {
        free(s->field); free(s->name); free(s);
        patchlib_free(target); patchlib_free(style); return false;
    }
    s->target = target; s->style = style;
    s->kind = kind; s->content = content;
    s->next = vanilla_sounds; vanilla_sounds = s;
    return true;
}

typedef struct difficulty_value {
    void *npc;
    int tier;
    char *name;
    patch_handle_t field;
    patch_type_t type;
    _Alignas(uint64_t) unsigned char value[sizeof(uint64_t)];
    struct difficulty_value *next;
} difficulty_value_t;

static difficulty_value_t *difficulty_values;

static size_t default_bucket(void *content) {
    uintptr_t address = (uintptr_t)content;
    return (address >> 4) % DEFAULT_BUCKETS;
}

static const char *content_class(terraria_content_kind_t kind) {
    switch (kind) {
        case TERRARIA_CONTENT_ITEM: return "Item";
        case TERRARIA_CONTENT_PROJECTILE: return "Projectile";
        case TERRARIA_CONTENT_NPC: return "NPC";
        default: return NULL;
    }
}

bool terraria_content_set_default(terraria_content_kind_t kind, void *content,
                                  const char *name, patch_type_t type, const void *value) {
    const char *class_name = content_class(kind);
    if (!class_name || !content || !name || !value ||
        !((type >= PATCH_INT8 && type <= PATCH_DOUBLE) || type == PATCH_CHAR))
        return false;
    // 原生 Mod 统一传 int，手机版 Item.useStyle 的实际字段只有一个字节。
#if defined(__ANDROID__)
    uint8_t style;
    if (kind == TERRARIA_CONTENT_ITEM && type == PATCH_INT32 && !strcmp(name, "useStyle")) {
        int32_t input;
        memcpy(&input, value, sizeof(input));
        if (input < 0 || input > UINT8_MAX)
            return false;
        style = (uint8_t)input;
        type = PATCH_UINT8;
        value = &style;
    }
#endif
    size_t size = get_size_from_patch_type(type);
    if (!size || size > sizeof(((default_value_t *)0)->value))
        return false;
    size_t bucket = default_bucket(content);
    for (default_value_t *d = defaults[bucket]; d; d = d->next) {
        if (d->kind == kind && d->content == content && strcmp(d->name, name) == 0) {
            if (d->type != type)
                return false;
            free(d->reference);
            d->reference = NULL;
            memcpy(d->value, value, size);
            return true;
        }
    }
    patch_handle_t cls = patchlib_type_get_type("Terraria", class_name);
    patch_handle_t field = patchlib_is_valid(cls) ? patchlib_type_get_field(cls, name) : PATCH_NULL;
    patchlib_free(cls);
    if (!patchlib_is_valid(field))
        return false;
    if (patchlib_field_get_type(field) != type) {
        patchlib_free(field);
        return false;
    }
    default_value_t *d = calloc(1, sizeof(*d));
    size_t length = strlen(name) + 1;
    char *copy = malloc(length);
    if (!d || !copy) {
        free(d);
        free(copy);
        patchlib_free(field);
        return false;
    }
    memcpy(copy, name, length);
    d->kind = kind;
    d->content = content;
    d->name = copy;
    d->field = field;
    d->type = type;
    d->size = size;
    memcpy(d->value, value, size);
    d->next = defaults[bucket];
    defaults[bucket] = d;
    return true;
}

bool terraria_content_set_reference(terraria_content_kind_t kind, void *content,
        const char *name, terraria_content_kind_t target_kind, const char *reference, int fallback) {
    if (!reference || !reference[0])
        return false;
    size_t length = strlen(reference) + 1;
    char *copy = malloc(length);
    if (!copy)
        return false;
    memcpy(copy, reference, length);
    if (!terraria_content_set_default(kind, content, name, PATCH_INT32, &fallback)) {
        free(copy);
        return false;
    }
    for (default_value_t *d = defaults[default_bucket(content)]; d; d = d->next) {
        if (d->kind == kind && d->content == content && strcmp(d->name, name) == 0) {
            d->reference = copy;
            d->target_kind = target_kind;
            d->fallback = fallback;
            return true;
        }
    }
    free(copy);
    return false;
}

bool terraria_content_get_default(terraria_content_kind_t kind, void *content,
                                  const char *name, patch_type_t type,
                                  void *value, size_t size) {
    if (!name || !value)
        return false;
    for (default_value_t *d = defaults[default_bucket(content)]; d; d = d->next) {
        if (d->kind == kind && d->content == content && d->type == type &&
            size >= d->size && strcmp(d->name, name) == 0) {
            memcpy(value, d->value, d->size);
            return true;
        }
    }
    return false;
}

void terraria_content_apply_defaults(terraria_content_kind_t kind, void *content,
                                     patch_handle_t instance) {
    for (object_default_t *o = object_defaults; o; o = o->next)
        if (o->kind == kind && o->content == content)
            terraria_content_write_default(instance, o->field, o->type, &o->value);
    /* 自带音频由内核播放，清空原版音效避免重复。 */
    for (sound_binding_t *s = sounds; s; s = s->next) {
        if (s->kind != kind || s->content != content) continue;
        const char *name = kind == TERRARIA_CONTENT_ITEM ? "UseSound" :
                kind == TERRARIA_CONTENT_NPC && s->event == TERRARIA_SOUND_HIT ? "HitSound" :
                kind == TERRARIA_CONTENT_NPC && s->event == TERRARIA_SOUND_DEATH ? "DeathSound" : NULL;
        if (name) {
            patch_handle_t field = content_field(content_class(kind), name), none = PATCH_NULL;
            if (patchlib_is_valid(field)) patchlib_field_set_value(field, instance, &none);
            patchlib_free(field);
        }
    }
    for (vanilla_sound_t *s = vanilla_sounds; s; s = s->next)
        if (s->kind == kind && s->content == content && s->target)
            patchlib_field_set_value(s->target, instance, &s->style);
    for (default_value_t *d = defaults[default_bucket(content)]; d; d = d->next) {
        if (d->kind != kind || d->content != content)
            continue;
        if (d->reference) {
            int id = terraria_content_resolve(d->target_kind, d->reference);
            int value = id >= 0 ? id : d->fallback;
            terraria_content_write_default(instance, d->field, PATCH_INT32, &value);
        } else {
            terraria_content_write_default(instance, d->field, d->type, d->value);
        }
    }
}

void terraria_content_forget_defaults(terraria_content_kind_t kind, void *content) {
    for (object_default_t **link = &object_defaults; *link;) {
        object_default_t *o = *link;
        if (o->kind != kind || o->content != content) { link = &o->next; continue; }
        *link = o->next;
        free_object_default(o);
    }
    for (vanilla_sound_t **link = &vanilla_sounds; *link;) {
        vanilla_sound_t *s = *link;
        if (s->kind == kind && s->content == content) {
            *link = s->next;
            patchlib_free(s->target); patchlib_free(s->style);
            free(s->field); free(s->name); free(s);
        } else link = &s->next;
    }
    for (default_value_t **link = &defaults[default_bucket(content)]; *link;) {
        default_value_t *d = *link;
        if (d->kind != kind || d->content != content) {
            link = &d->next;
            continue;
        }
        *link = d->next;
        patchlib_free(d->field);
        free(d->name);
        free(d->reference);
        free(d);
    }
    if (kind != TERRARIA_CONTENT_NPC)
        return;
    for (difficulty_value_t **link = &difficulty_values; *link;) {
        difficulty_value_t *d = *link;
        if (d->npc != content) {
            link = &d->next;
            continue;
        }
        *link = d->next;
        patchlib_free(d->field);
        free(d->name);
        free(d);
    }
}

static void apply_npc_difficulty_defaults(terraria_npc_handle_t *npc,
                                           patch_handle_t instance, float difficulty) {
    int tier = terraria_content_difficulty_tier(difficulty);
    bool has_legendary = false;
    if (tier == 4) {
        for (difficulty_value_t *d = difficulty_values; d; d = d->next)
            has_legendary |= d->npc == npc && d->tier == 4;
        if (!has_legendary)
            tier = 3;
    }
    for (difficulty_value_t *d = difficulty_values; d; d = d->next)
        if (d->npc == npc && d->tier == tier)
            terraria_content_write_default(instance, d->field, d->type, d->value);
}

bool terraria_content_set_npc_difficulty_default(void *npc, int tier, const char *name,
                                                  patch_type_t type, const void *value) {
    if (!npc || tier < 0 || tier > 4 || !name || !value ||
        type < PATCH_INT8 || type > PATCH_DOUBLE)
        return false;
    size_t size = get_size_from_patch_type(type);
    if (!size || size > sizeof(((difficulty_value_t *)0)->value))
        return false;
    patch_handle_t cls = patchlib_type_get_type("Terraria", "NPC");
    patch_handle_t field = patchlib_is_valid(cls) ? patchlib_type_get_field(cls, name) : PATCH_NULL;
    patchlib_free(cls);
    if (!patchlib_is_valid(field) || patchlib_field_get_type(field) != type) {
        patchlib_free(field);
        return false;
    }
    for (difficulty_value_t *d = difficulty_values; d; d = d->next) {
        if (d->npc == npc && d->tier == tier && strcmp(d->name, name) == 0) {
            patchlib_free(field);
            if (d->type != type)
                return false;
            memcpy(d->value, value, size);
            return true;
        }
    }
    difficulty_value_t *d = calloc(1, sizeof(*d));
    size_t length = strlen(name) + 1;
    char *copy = malloc(length);
    if (!d || !copy || !terraria_npc_manager_set_difficulty_stats(npc, apply_npc_difficulty_defaults)) {
        free(d);
        free(copy);
        patchlib_free(field);
        return false;
    }
    memcpy(copy, name, length);
    d->npc = npc;
    d->tier = tier;
    d->name = copy;
    d->field = field;
    d->type = type;
    memcpy(d->value, value, size);
    d->next = difficulty_values;
    difficulty_values = d;
    return true;
}

bool terraria_content_set_vanilla_sound(patch_handle_t instance,
        const char *entity_class, const char *field, const char *sound_id) {
    patch_handle_t sounds = patchlib_type_get_type("Terraria.ID", "SoundID");
    patch_handle_t type = patchlib_type_get_type("Terraria", entity_class);
    patch_handle_t sound = PATCH_NULL, target = PATCH_NULL, style = PATCH_NULL;
    if (patchlib_is_valid(sounds))
        sound = patchlib_type_get_field(sounds, sound_id);
    if (patchlib_is_valid(type))
        target = patchlib_type_get_field(type, field);
    bool ok = false;
    if (instance && patchlib_is_valid(sound) && patchlib_is_valid(target)) {
        patchlib_field_get_value(sound, PATCH_NULL, &style);
        if (patchlib_is_valid(style)) {
            patchlib_field_set_value(target, instance, &style);
            ok = true;
        }
    }
    patchlib_free(style);
    patchlib_free(target);
    patchlib_free(sound);
    patchlib_free(type);
    patchlib_free(sounds);
    return ok;
}

static patch_hook_id_t npc_hit_hook = PATCH_HOOK_INVALID_ID;
static patch_hook_id_t npc_death_hook = PATCH_HOOK_INVALID_ID;
static patch_handle_t npc_type, npc_life, npc_active, npc_position;
static patch_handle_t player_position, projectile_position, dedicated;
static bool dedicated_resolved;

static void release_field(patch_handle_t *field) {
    patchlib_free(*field);
    *field = PATCH_NULL;
}

static patch_handle_t content_field(const char *class_name, const char *field_name) {
    patch_handle_t type = patchlib_type_get_type("Terraria", class_name);
    patch_handle_t field = patchlib_is_valid(type)
                           ? patchlib_type_get_field(type, field_name) : PATCH_NULL;
    patchlib_free(type);
    return field;
}

void terraria_content_play_sound(terraria_content_kind_t kind, void *content,
                                terraria_content_sound_event_t event, float x, float y) {
    for (sound_binding_t *s = sounds; s; s = s->next) {
        if (s->kind != kind || s->content != content || s->event != event)
            continue;
        if (!dedicated_resolved) {
            dedicated = content_field("Main", "dedServ");
            dedicated_resolved = true;
        }
        bool server = false;
        if (patchlib_is_valid(dedicated))
            patchlib_field_get_value(dedicated, PATCH_NULL, &server);
        if (!server)
            terraria_audio_manager_play_at(s->audio, 1.0f, 1.0f, x, y);
        return;
    }
}

void terraria_content_play_entity_sound(terraria_content_kind_t kind, void *content,
                                       terraria_content_sound_event_t event,
                                       const char *entity_class, patch_handle_t instance) {
    if (!instance)
        return;
    if (kind == TERRARIA_CONTENT_PROJECTILE && event == TERRARIA_SOUND_DEATH) {
        for (vanilla_sound_t *sound = vanilla_sounds; sound; sound = sound->next) {
            if (sound->kind != kind || sound->content != content || strcmp(sound->field, "KillSound")) continue;
            patch_handle_t position = content_field(entity_class, "position");
            if (patchlib_is_valid(position)) {
                float xy[2] = {0};
                patchlib_field_get_value(position, instance, xy);
                terraria_audio_manager_play_vanilla(sound->name, (int)xy[0], (int)xy[1], 0, 1);
                patchlib_free(position);
            }
            break;
        }
    }
    /* 没有绑定时不查游戏字段。 */
    sound_binding_t *s = sounds;
    while (s && (s->kind != kind || s->content != content || s->event != event))
        s = s->next;
    if (!s)
        return;
    patch_handle_t *position = kind == TERRARIA_CONTENT_ITEM ? &player_position :
            kind == TERRARIA_CONTENT_PROJECTILE ? &projectile_position : &npc_position;
    if (!patchlib_is_valid(*position))
        *position = content_field(entity_class, "position");
    if (patchlib_is_valid(*position)) {
        float xy[2] = {0};
        patchlib_field_get_value(*position, instance, xy);
        terraria_content_play_sound(kind, content, event, xy[0], xy[1]);
    }
}

static terraria_npc_handle_t *sound_npc(patch_handle_t instance) {
    if (!instance || !patchlib_is_valid(npc_type))
        return NULL;
    int type = -1;
    patchlib_field_get_value(npc_type, instance, &type);
    return terraria_npc_manager_get_npc(type);
}

static void npc_sound_hit(patch_handle_t instance, void **args, void *result,
                          const patch_method_signature_t *signature) {
    (void)args;
    (void)signature;
    if (result && *(int *)result > 0) {
        terraria_npc_handle_t *npc = sound_npc(instance);
        if (npc)
            terraria_content_play_entity_sound(TERRARIA_CONTENT_NPC, npc,
                    TERRARIA_SOUND_HIT, "NPC", instance);
    }
}

static bool npc_sound_death(patch_handle_t instance, void **args,
                            const patch_method_signature_t *signature, void *result) {
    (void)args;
    (void)signature;
    (void)result;
    terraria_npc_handle_t *npc = sound_npc(instance);
    if (npc) {
        bool active = false;
        int life = 0;
        patchlib_field_get_value(npc_active, instance, &active);
        patchlib_field_get_value(npc_life, instance, &life);
        if (active && life <= 0)
            terraria_content_play_entity_sound(TERRARIA_CONTENT_NPC, npc,
                    TERRARIA_SOUND_DEATH, "NPC", instance);
    }
    return false;
}

static bool install_npc_sound_hook(terraria_content_sound_event_t event) {
    patch_handle_t type = patchlib_type_get_type("Terraria", "NPC");
    if (!patchlib_is_valid(type))
        return false;
    if (!patchlib_is_valid(npc_type))
        npc_type = patchlib_type_get_field(type, "type");
    if (event == TERRARIA_SOUND_DEATH && !patchlib_is_valid(npc_life)) {
        npc_life = patchlib_type_get_field(type, "life");
        npc_active = patchlib_type_get_field(type, "active");
    }
    patch_hook_id_t *hook = event == TERRARIA_SOUND_HIT ? &npc_hit_hook : &npc_death_hook;
    if (*hook == PATCH_HOOK_INVALID_ID && patchlib_is_valid(npc_type) &&
        (event == TERRARIA_SOUND_HIT ||
         (patchlib_is_valid(npc_life) && patchlib_is_valid(npc_active)))) {
        patch_handle_t method = patchlib_type_get_method_by_param_count(type,
                event == TERRARIA_SOUND_HIT ? "StrikeNPC_Inner" : "checkDead",
                event == TERRARIA_SOUND_HIT ? 6 : 0);
        if (patchlib_is_valid(method))
            *hook = patchlib_install_prepost_hook(method,
                    event == TERRARIA_SOUND_DEATH ? npc_sound_death : NULL,
                    event == TERRARIA_SOUND_HIT ? npc_sound_hit : NULL);
        patchlib_free(method);
    }
    patchlib_free(type);
    return *hook != PATCH_HOOK_INVALID_ID;
}

/* 没有音效绑定时释放对应的游戏钩子和字段。 */
static void release_unused_sound_hooks(void) {
    bool npc_sounds = false;
    for (sound_binding_t *s = sounds; s; s = s->next)
        npc_sounds |= s->kind == TERRARIA_CONTENT_NPC;
    if (!npc_sounds) {
        if (npc_hit_hook != PATCH_HOOK_INVALID_ID)
            patchlib_uninstall_hook(npc_hit_hook);
        if (npc_death_hook != PATCH_HOOK_INVALID_ID)
            patchlib_uninstall_hook(npc_death_hook);
        npc_hit_hook = npc_death_hook = PATCH_HOOK_INVALID_ID;
        release_field(&npc_type);
        release_field(&npc_life);
        release_field(&npc_active);
        release_field(&npc_position);
    }
    if (!sounds) {
        release_field(&player_position);
        release_field(&projectile_position);
        release_field(&dedicated);
        dedicated_resolved = false;
    }
}

bool terraria_content_bind_sound(terraria_content_kind_t kind, void *content,
                                 terraria_content_sound_event_t event, terraria_audio_t *audio) {
    if (!content || !((kind == TERRARIA_CONTENT_ITEM && event == TERRARIA_SOUND_USE) ||
                      (kind == TERRARIA_CONTENT_NPC && (event == TERRARIA_SOUND_HIT || event == TERRARIA_SOUND_DEATH)) ||
                      (kind == TERRARIA_CONTENT_PROJECTILE && event == TERRARIA_SOUND_DEATH) ||
                      (kind == TERRARIA_CONTENT_TILE && event == TERRARIA_SOUND_INTERACT)))
        return false;
    if (audio && kind == TERRARIA_CONTENT_NPC && !install_npc_sound_hook(event))
        return false;
    for (sound_binding_t **link = &sounds; *link; link = &(*link)->next) {
        sound_binding_t *s = *link;
        if (s->kind == kind && s->content == content && s->event == event) {
            if (audio)
                s->audio = audio;
            else {
                *link = s->next;
                free(s);
                release_unused_sound_hooks();
            }
            return true;
        }
    }
    if (!audio)
        return true;
    sound_binding_t *s = malloc(sizeof(*s));
    if (!s)
        return false;
    *s = (sound_binding_t){kind, content, event, audio, sounds};
    sounds = s;
    return true;
}

void terraria_content_forget_sound(terraria_content_kind_t kind, void *content) {
    for (sound_binding_t **link = &sounds; *link;) {
        sound_binding_t *s = *link;
        if (s->kind == kind && s->content == content) {
            *link = s->next;
            free(s);
        } else {
            link = &s->next;
        }
    }
    release_unused_sound_hooks();
}
