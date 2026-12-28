/*******************************************************************************
 * File: npc_manager
 * Project: tefkernel
 * Created: 2026/10/29
 * Author: eternalfuture-e38299
 * Github: https://github.com/eternalfuture-e38299
 *
 * MIT License
 *
 * Copyright (c) 2026 eternalfuture-e38299
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *******************************************************************************/

/*******************************************************************************
 * tefkernel - npc_manager
 *
 * 自定义 NPC 管理：注册 / ID 分配 / 贴图 / SetDefaults / AI 分发。
 * 结构与 projectile_manager 同构。
 *******************************************************************************/
#ifndef TEFFKERNEL_TERRARIA_NPC_MANAGER_H
#define TEFFKERNEL_TERRARIA_NPC_MANAGER_H

#include "../core/npc_manager.h"
#include "../../tef_api.h"
#include "../../patchlib/type.h"
#include "../../tefstd/vector.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_npc_handle_t terraria_npc_handle_t;

/* pre_ai 返回 false 时跳过原版与自定义 AI，post_ai 仍会调用。
 * NPC 实例句柄仅在回调期间有效。 */
typedef bool (*terraria_npc_pre_ai_fn)(terraria_npc_handle_t *, patch_handle_t);
typedef void (*terraria_npc_post_ai_fn)(terraria_npc_handle_t *, patch_handle_t);
DEFINE_FUNCTION(bool, terraria_npc_manager_set_ai_callbacks,
                terraria_npc_handle_t *npc, terraria_npc_pre_ai_fn pre_ai,
                terraria_npc_post_ai_fn post_ai)

/* 原版和内核的 NPC 帧处理完成后调用。height 为单帧高度。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_frame_callback,
                terraria_npc_handle_t *npc,
                void (*callback)(terraria_npc_handle_t *, patch_handle_t, int))

DEFINE_FUNCTION(bool, terraria_npc_manager_set_draw_callbacks,
                terraria_npc_handle_t *npc,
                terraria_npc_pre_ai_fn pre_draw, terraria_npc_post_ai_fn post_draw)

/* 原版 NPC.OnSpawn 完成后调用，source 可能为空，两个句柄仅在回调期间有效。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_spawn_callback,
                terraria_npc_handle_t *npc,
                void (*callback)(terraria_npc_handle_t *, patch_handle_t, patch_handle_t))

typedef struct terraria_npc_ops_t {
    /**
     * @brief 最早初始化（注册回调等前置操作），仅执行一次
     */
    void (*early_init)(terraria_npc_handle_t *current);

    /**
     * @brief 静态初始化（ID 分配完成后调用）
     */
    void (*init_static)(terraria_npc_handle_t *current);

    /**
     * @brief 属性设置：每次创建该 NPC 实例时调用，给 instance 写字段
     * @warning instance 由 hook 管理器释放，不要持有
     */
    void (*set_defaults)(terraria_npc_handle_t *current, patch_handle_t instance);

    /**
     * @brief 每帧 AI。
     *
     * 默认（ai_after_vanilla = false）：调用后内核会跳过原版 NPC.AI()，
     * 仅替换 AI；UpdateNPC 的位移、重力、帧动画和网络更新仍由原版执行。
     *
     * ai_after_vanilla = true 时：先让原版 AI（按 aiStyle）执行，再回调。
     * 回调在服务端和客户端都会执行。注册了 AI 的自定义 NPC 由内核自动
     * 同步：服务端回调后若 position/velocity/life/active 发生变化，内核会
     * 按原版语义设置 netUpdate，发包仍由原版完成；Mod 不需要自己设置。
     * 客机上的位移以原版同步包为准。
     * @warning instance 由 hook 管理器释放，不要持有
     */
    void (*ai)(terraria_npc_handle_t *current, patch_handle_t instance);

    /**
     * @brief 获取纹理实例（Asset<Texture2D>），为 NULL 时用占位图
     */
    patch_handle_t (*get_texture)(terraria_npc_handle_t *current);

    /**
     * @brief 获取 Boss 头像 Asset<Texture2D>（仅 boss=true 用），为 NULL 时用默认头像
     */
    patch_handle_t (*get_boss_head)(terraria_npc_handle_t *current);

    /**
     * @brief NPC 死亡掉落时回调（NPC.NPCLoot 后置）
     * @warning instance 由 hook 管理器释放，不要持有
     */
    void (*on_death)(terraria_npc_handle_t *current, patch_handle_t instance);

    /**
     * @brief 自然生成的额外条件；在内置时间/深度/群系条件通过后调用
     * @param player 当前刷怪中心玩家
     * @return false 时本次不进入生成池
     * @warning 只在单人模式或多人服务端调用；instance 由 hook 管理器释放，不要持有
     */
    bool (*can_spawn)(terraria_npc_handle_t *current, patch_handle_t player);
} terraria_npc_ops_t;

/* spawn_time / spawn_depth / spawn_biomes 均为位掩码，0 表示不限制。 */
enum {
    TEF_NPC_SPAWN_DAY = 1u << 0,
    TEF_NPC_SPAWN_NIGHT = 1u << 1,
};
enum {
    TEF_NPC_SPAWN_SURFACE = 1u << 0,
    TEF_NPC_SPAWN_UNDERGROUND = 1u << 1,
    TEF_NPC_SPAWN_CAVERN = 1u << 2,
    TEF_NPC_SPAWN_UNDERWORLD = 1u << 3,
};
enum {
    TEF_NPC_SPAWN_FOREST = 1u << 0,
    TEF_NPC_SPAWN_DESERT = 1u << 1,
    TEF_NPC_SPAWN_SNOW = 1u << 2,
    TEF_NPC_SPAWN_JUNGLE = 1u << 3,
    TEF_NPC_SPAWN_OCEAN = 1u << 4,
    TEF_NPC_SPAWN_MUSHROOM = 1u << 5,
    TEF_NPC_SPAWN_HALLOW = 1u << 6,
    TEF_NPC_SPAWN_CORRUPTION = 1u << 7,
    TEF_NPC_SPAWN_CRIMSON = 1u << 8,
    TEF_NPC_SPAWN_METEOR = 1u << 9,
    TEF_NPC_SPAWN_DUNGEON = 1u << 10,
};

typedef struct terraria_npc_handle_t {
    const char *parent_modloader_id;   /*<< 所属 modloader id */
    const char *parent_id;             /*<< 所属 mod id */
    const char *internal_name;         /*<< 内部名称 */
    int runtime_id;                    /*<< 由内核分配 */
    int frames;                        /*<< 竖向帧数（Main.npcFrameCount[type]），0 = 1 */
    bool ai_after_vanilla;             /*<< true = 原版 AI 先跑，再调用 ai */
    bool auto_facing;                  /*<< true = 内核在 FindFrame 后自动把
                                        *   spriteDirection 同步为 direction；
                                        *   aiStyle == 7 的城镇 NPC 恒自动处理 */
    terraria_npc_ops_t npc_ops;
    float spawn_weight;                  /*<< 自然生成权重；<= 0 禁止自然生成 */
    uint32_t spawn_time;                 /*<< TEF_NPC_SPAWN_DAY / NIGHT，0 = 不限 */
    uint32_t spawn_depth;                /*<< SURFACE / UNDERGROUND / CAVERN / UNDERWORLD */
    uint32_t spawn_biomes;               /*<< 群系位掩码，满足任意一项即可 */
} terraria_npc_handle_t;

/**
 * @brief 注册自定义 NPC
 * @warning 需在 Main.Initialize 之前调用
 */












/** 原版 NPCID.Count（自定义 id 从它开始） */
DEFINE_FUNCTION(int, terraria_npc_id_get_count)

/**
 * @brief 在指定世界坐标生成一个自定义 NPC
 * @return 成功返回 Main.npc 下标，失败返回 -1
 */
DEFINE_FUNCTION(int, terraria_npc_manager_spawn, int runtime_id, float x, float y)

/** 城镇 NPC 商店的基础价格，单位为铜币。 */
typedef struct terraria_npc_shop_offer_t {
    int item_id;
    int copper;
} terraria_npc_shop_offer_t;

/* 商品名称由内核复制；条件回调返回 false 时隐藏商品。 */
typedef struct terraria_npc_named_offer_t {
    const char *item_name;
    int item_id;
    int copper;
    int moon_phase; /* -1 不限制。 */
    int hardmode, daytime, blood_moon; /* -1 不限制，0/1 为所需状态。 */
} terraria_npc_named_offer_t;

DEFINE_FUNCTION(bool, terraria_npc_manager_set_named_shop, terraria_npc_handle_t *npc,
                const terraria_npc_named_offer_t *offers, size_t count,
                bool (*condition)(terraria_npc_handle_t *, size_t))

/** 主动近战攻击。原版 AI 入口靠 NPCID.Sets 四张表（AttackType 等），
 * 执行段的伤害/判定矩形却按原版 type 硬编码——自定义 type 由内核
 * 在挥击中点代打一次命中，帧动画走 FindFrame 攻击分支。 */
typedef struct terraria_npc_town_attack_t {
    int damage;          /* 挥击基础伤害 */
    float knockback;     /* 击退 */
    int average_chance;  /* AttackAverageChance：越大越少触发（原版商人 300） */
    int attack_time;     /* AttackTime：单次挥击帧数 */
    int frame_count;     /* AttackFrameCount：贴图攻击帧数，>=4 播攻击帧 */
    int danger_range;    /* DangerDetectRange：感知敌怪距离，<=0 用原版默认 200 */
} terraria_npc_town_attack_t;

typedef struct terraria_npc_town_config_t {
    const char *const *dialogue;
    size_t dialogue_count;
    const terraria_npc_shop_offer_t *shop;
    size_t shop_count;
    /* 单人世界定期计算到访资格时调用。空回调表示不加入原版候选表。 */
    bool (*can_move_in)(terraria_npc_handle_t *npc);
    /* 可选：敌怪靠近时主动近战。has_attack 为 false 时忽略其余字段。 */
    bool has_attack;
    terraria_npc_town_attack_t attack;
} terraria_npc_town_config_t;

/* NPC 须已注册；配置引用的字符串和商品表须保留到注销。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_configure_town,
                terraria_npc_handle_t *npc, const terraria_npc_town_config_t *config)

/* 每次打开商店时解析商品 ID。返回 0 时跳过该商品。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_shop_resolver,
                terraria_npc_handle_t *npc, int (*filter)(terraria_npc_handle_t *, size_t))

/* 每次交谈时取得台词，返回值由回调方持有，内核会立即复制。NULL 使用原有台词。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_chat_callback,
                terraria_npc_handle_t *npc,
                const char *(*callback)(terraria_npc_handle_t *, patch_handle_t))

/* 打开商店时计算商品基础价格。返回正整数铜币；返回 0 则跳过商品。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_shop_price_callback,
                terraria_npc_handle_t *npc,
                int (*callback)(terraria_npc_handle_t *, size_t, int))

/* 设置原版群系偏好：level 为 100、50、-50 或 -100。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_set_biome_affection,
                terraria_npc_handle_t *npc, const char *biome, int level)

/* 配置城镇 NPC 后、首次绘制前设置头像。回调返回由内核释放的 Asset<Texture2D> 句柄。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_configure_town_head,
                terraria_npc_handle_t *npc,
                patch_handle_t (*get_head)(terraria_npc_handle_t *npc))

/** 在指定位置掉落一个物品（内核内部走 Item.NewItem） */
DEFINE_FUNCTION(int, terraria_npc_manager_drop_item, int item_id, float x, float y,
                int count)

/** 自定义 NPC 战利品的图鉴展示规则（不影响游戏内实际掉落）。 */
typedef struct terraria_npc_drop_info_t {
    int item_id;
    int chance_numerator;
    int chance_denominator;
    int min_stack;
    int max_stack;
} terraria_npc_drop_info_t;

/* 掉落规则使用完整物品名或原版 ID；条件在掉落时执行。 */
typedef struct terraria_npc_loot_t {
    const char *item_name;
    int item_id, chance_numerator, chance_denominator, min_stack, max_stack;
    bool (*condition)(terraria_npc_handle_t *, patch_handle_t, size_t);
} terraria_npc_loot_t;

DEFINE_FUNCTION(bool, terraria_npc_manager_set_loot, terraria_npc_handle_t *npc,
                const terraria_npc_loot_t *rules, size_t count)

/** 普通 NPC 的捕捉、微光、救援、图鉴、旗帜、智能交互和描边扩展配置。
 *  未使用的数值字段约定：catch_item/banner_item/rescue_to_npc 用 0 关闭；
 *  shimmer_to_npc / shimmer_to_item 用 -1 关闭。字符串与数组由调用方持有。 */
typedef struct terraria_npc_name_pool_t {
    int culture; /* GameCulture.LegacyId；0 表示通用池。 */
    const char *const *names;
    size_t count;
} terraria_npc_name_pool_t;

typedef struct terraria_npc_extra_config_t {
    int catch_item;              /* 捕捉后变成的物品 ID；>0 时绑定该物品的释放目标 */
    int shimmer_to_npc;          /* 微光变形为 NPC type（-1 关闭） */
    int shimmer_to_item;         /* 微光变形为物品 ID（<=0 关闭） */
    int rescue_to_npc;           /* 绑定形态被救援对话后变成的 NPC type（>0 启用救援） */
    bool rescue_once;            /* 每个世界只救援一次（随 TEF 世界伴生存档保存） */
    int banner_item;             /* 关联的旗帜物品 ID（>0 启用旗帜映射与击杀统计） */
    int kills_to_banner;         /* 每击杀多少次获得一面可领取旗帜，<=0 默认 50 */
    bool bestiary_exclude;       /* true 不加入图鉴条目（名称/样本字典仍会补齐） */
    int bestiary_kind;           /* 0 自动、1 敌怪、2 小动物、3 城镇 */
    int bestiary_stars;          /* 图鉴星级 1..5，0 自动计算 */
    bool bestiary_quick_unlock;  /* 击杀一次即显示完整图鉴信息 */
    bool bestiary_flavor_text;   /* 添加 npc_bestiary_<loader>_<mod>.<name> 简介 */
    const char *const *bestiary_tags; /* CommonTags.SpawnConditions 下的标签字段名 */
    size_t bestiary_tag_count;
    const terraria_npc_drop_info_t *bestiary_drops;
    size_t bestiary_drop_count;
    bool interactable;           /* 非城镇 NPC 也参与智能光标可交互候选 */
    bool outline;                /* 开启 NPC 高亮描边框 */
    bool outline_always;         /* true 常显；false 仅悬停或智能光标选中时显示 */
    uint8_t outline_r, outline_g, outline_b, outline_a;
    const terraria_npc_name_pool_t *town_name_pools;
    size_t town_name_pool_count;
    patch_handle_t (*get_shimmer_texture)(terraria_npc_handle_t *npc);
    patch_handle_t (*get_outline_texture)(terraria_npc_handle_t *npc, int frame);
    /* 对话目标选中后调用；非城镇 NPC 可要求收起空白对话框。 */
    void (*on_interact)(terraria_npc_handle_t *npc, patch_handle_t instance, patch_handle_t player);
    bool close_interaction_chat;
    const char *outline_texture_path; /* 纵向排列的描边 PNG，配置时复制路径。 */
} terraria_npc_extra_config_t;

/* 注册后、首次生成/初始化前配置；重复调用会覆盖旧配置并立即同步相关 Sets。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_configure_extra,
                terraria_npc_handle_t *npc, const terraria_npc_extra_config_t *config)

/* 在静态初始化时解析名称；图鉴掉落从 set_loot 的规则生成。 */
typedef struct {
    const char *catch_item, *shimmer_npc, *shimmer_item, *banner_item, *rescue_npc;
} terraria_npc_extra_refs_t;
DEFINE_FUNCTION(bool, terraria_npc_manager_configure_named_extra,
                terraria_npc_handle_t *npc, const terraria_npc_extra_config_t *config,
                const terraria_npc_extra_refs_t *refs)

/** 查询救援型自定义 NPC 当前世界是否已完成救援。 */
DEFINE_FUNCTION(bool, terraria_npc_manager_is_npc_rescued, int runtime_id)

DEFINE_FUNCTION(bool, terraria_npc_manager_set_difficulty_stats,
                terraria_npc_handle_t *npc,
                void (*callback)(terraria_npc_handle_t *, patch_handle_t, float))

DEFINE_FUNCTION(bool, terraria_npc_manager_enable_scaling, terraria_npc_handle_t *npc)

#ifdef __cplusplus
}
#endif
#endif /* TEFFKERNEL_TERRARIA_NPC_MANAGER_H */
