/*******************************************************************************
 * File: item_manager
 * Project: tefkernel
 * Created: 2026/8/26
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

#ifndef TEFKERNEL_ITEM_MANAGER_H
#define TEFKERNEL_ITEM_MANAGER_H

#include <stdbool.h>

#include "../core/item_manager.h"
#include "../../tef_api.h"
#include "../../patchlib/type.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct terraria_item_handle_t terraria_item_handle_t;

/* PE 自定义物品实例的伴生数据。读取传 NULL 查询长度，否则复制到调用方缓冲区；size 为 0 时清空。 */
enum { TEF_ITEM_INSTANCE_DATA_MAX = 1024 * 1024 };
DEFINE_FUNCTION(size_t, terraria_item_instance_data_limit, void)
DEFINE_FUNCTION(bool, terraria_item_instance_data_available, void)
DEFINE_FUNCTION(size_t, terraria_item_instance_data_read, patch_handle_t item, void *data, size_t capacity)
DEFINE_FUNCTION(bool, terraria_item_instance_data_write, patch_handle_t item, const void *data, size_t size)
DEFINE_FUNCTION(size_t, terraria_vanilla_item_instance_data_read, patch_handle_t item, void *data, size_t capacity)
DEFINE_FUNCTION(bool, terraria_vanilla_item_instance_data_write, patch_handle_t item, const void *data, size_t size)
DEFINE_FUNCTION(bool, terraria_chest_slot_copy_instance_data, patch_handle_t source, patch_handle_t destination, int slot)
DEFINE_FUNCTION(size_t, terraria_chest_slot_read_instance_data, patch_handle_t chest, int slot, void *data, size_t capacity)
DEFINE_FUNCTION(bool, terraria_chest_slot_write_instance_data, patch_handle_t chest, int slot, const void *data, size_t size)

typedef struct terraria_item_ops_t {
    /**
     * @brief 最早初始化，用于注册回调等前置操作
     * @param current 当前物品句柄
     * @note 此回调在 init_static 之前调用，仅执行一次
     */
    void(*early_init)(terraria_item_handle_t* current);
    
    /**
     * @brief 静态初始化
     * @param current 当前物品句柄
     */
    void(*init_static)(terraria_item_handle_t* current);

    /**
     * @brief 属性设置
     * @param current 当前物品句柄
     * @param instance 当前物品实例
     * @warning 这里的实例会由hook管理器释放
     */
    void(*set_defaults)(terraria_item_handle_t* current, patch_handle_t instance);
    
    /*
     * @brief 使用条件
     * @param current 当前物品句柄
     * @param player_instance 当前人物实例
     * @param item_instance 当前物品实例
     * @warning 这里的实例会由hook管理器释放
     */
    bool(*can_use)(terraria_item_handle_t* current, patch_handle_t player_instance, patch_handle_t item_instance, bool ignore_cursed);

    /**
     * @brief 物品被真正使用时回调（每次使用一次，不是每帧）
     * @param current 当前物品句柄
     * @param player_instance 玩家实例（hook 期间有效）
     * @param item_instance   物品实例（hook 期间有效）
     */
    void(*use)(terraria_item_handle_t* current, patch_handle_t player_instance, patch_handle_t item_instance);

    /**
     * @brief 获取纹理实例(Asset<Texture2d>)
     * @param current 当前物品句柄
     * @return Asset<Texture2d>
     * @warning 不要管理，内核会在加载后自动卸载
     */
    patch_handle_t(*get_texture)(terraria_item_handle_t* current);
} terraria_item_ops_t;

// 不兼容terraria_entity_handle_t
typedef struct terraria_item_handle_t {
    const char* parent_modloader_id; //<< 所属modloader id
    const char* parent_id; //<< 所属mod id
    const char* internal_name; //<< 内部名称
    bool has_tooltip; //<< 是否存在物品介绍
    int sacrifice_count; //<< 研究所需数量
    int runtime_id;  //<< 由内核分配
    int anim_ticks;  //<< 帧动画：每帧 tick 数（0 = 不动画）
    int anim_frames; //<< 帧动画：帧数（竖向帧图）
    bool anim_registered; //<< 内部：已向游戏注册动画

    terraria_item_ops_t item_ops; //<< 内部逻辑
} terraria_item_handle_t;

/**
 * @brief 注册物品
 * @param item_handle 物品句柄
 * @return 注册结果
 * @warning 内核只会分配runtime_id以及初始化材质资源但不会管理，你需要手动实现注销逻辑
 */


/**
 * @brief 通过运行时 ID 注销物品
 * @param runtime_id 要注销的物品运行时 ID
 * @return 是否成功
 */


/**
 * @brief 通过句柄指针注销物品（支持尚未分配 runtime_id 的物品）
 * @param item_handle 注册时传入的物品句柄
 * @return 是否成功
 */


/**
 * @brief 通过运行时 ID 获取物品句柄
 * @param runtime_id 物品运行时 ID
 * @return 物品句柄指针，不存在返回 NULL
 */


/**
 * @brief 获取所有自定义物品
 * @return 自定义物品数组
 * @warning 不要写或释放该数组
 */


/**
 * @brief 启动时给所有自定义物品归类"可重铸类别"（哥布林工匠可重铸）
 * @note 由内核在 Main.Initialize 之后自动调用一次
 */
DEFINE_FUNCTION(void, terraria_item_manager_apply_prefix_classes, void)

/**
 * @brief 声明某个自定义物品可重铸，并指定词缀池
 * @param item_handle 注册时传给内核的物品句柄
 * @param prefix_class 0=不可重铸 1=剑/斧/镐 2=长矛 3=枪/弓 4=魔法 5=召唤 6=回旋镖 7=饰品
 * @note **不声明即不可重铸**（内核不做任何推断，尊重作者意图）
 */
DEFINE_FUNCTION(void, terraria_item_manager_set_prefix_class, terraria_item_handle_t* item_handle, int prefix_class)

/**
 * @brief 预留一个外观饰品槽位
 * @param slot "back"/"front"/"neck"/"face"/"handOn"/"handOff"/"waist"/"shield"
 * @return 新槽位索引（ArmorIDs.<X> 的 Count 之后），失败 -1
 */
DEFINE_FUNCTION(int, terraria_item_manager_reserve_accessory_slot, const char *slot)

/* 仅修改原版每帧重置的玩家属性；传 NULL 移除回调。句柄仅在回调期间有效。 */
typedef void (*terraria_equip_effect_fn)(patch_handle_t player, patch_handle_t item);
typedef bool (*terraria_item_consume_fn)(patch_handle_t player, patch_handle_t item);
/* 常用使用事件；对象句柄仅在回调期间有效。 */
typedef struct terraria_item_events_t {
    bool (*alt_use)(patch_handle_t player, patch_handle_t item);
    bool (*consume_ammo)(patch_handle_t player, patch_handle_t item, patch_handle_t ammo);
    void (*modify_melee_hit)(patch_handle_t player, patch_handle_t item,
                             patch_handle_t npc, int *damage, float *knockback);
    void (*on_melee_hit)(patch_handle_t player, patch_handle_t item,
                         patch_handle_t npc, int damage);
    void (*pre_reforge)(patch_handle_t item);
    void (*post_reforge)(patch_handle_t item);
} terraria_item_events_t;
DEFINE_FUNCTION(bool, terraria_item_manager_set_events,
                terraria_item_handle_t *item, const terraria_item_events_t *events)
/* 在原版允许合并后进一步限制同类物品堆叠。 */
typedef bool (*terraria_item_stack_fn)(patch_handle_t destination, patch_handle_t source);
typedef bool (*terraria_item_pickup_fn)(patch_handle_t player, patch_handle_t item);
/* 宝藏袋打开时发放内容，由回调决定是否消耗袋子。 */
typedef bool (*terraria_item_bag_fn)(patch_handle_t player, patch_handle_t item);
DEFINE_FUNCTION(bool, terraria_item_manager_set_bag_callback,
                terraria_item_handle_t *item, terraria_item_bag_fn callback)
/* 每次显示提示时返回附加文字，空指针表示不添加。 */
typedef const char *(*terraria_item_tooltip_fn)(patch_handle_t item);
typedef void (*terraria_item_tooltip_append_fn)(void *context, const char *line);
typedef void (*terraria_item_tooltip_provider_fn)(patch_handle_t item,
    terraria_item_tooltip_append_fn append, void *context);
// 提供者可为任意物品追加临时说明。传 NULL 注销。
DEFINE_FUNCTION(bool, terraria_item_manager_set_tooltip_provider,
    terraria_item_tooltip_provider_fn provider);

DEFINE_FUNCTION(bool, terraria_item_manager_set_tooltip_callback,
                terraria_item_handle_t *item, terraria_item_tooltip_fn callback)
DEFINE_FUNCTION(bool, terraria_item_manager_set_pickup_callback,
                terraria_item_handle_t *item, terraria_item_pickup_fn callback)
DEFINE_FUNCTION(bool, terraria_item_manager_set_stack_callback,
                terraria_item_handle_t *item, terraria_item_stack_fn callback)
DEFINE_FUNCTION(bool, terraria_item_manager_set_consume_callback,
                terraria_item_handle_t *item, terraria_item_consume_fn callback)
/* 每次进入物品射击流程时调用，返回 false 跳过本次射击。 */
typedef bool (*terraria_item_shoot_fn)(patch_handle_t player, patch_handle_t item, int damage);
DEFINE_FUNCTION(bool, terraria_item_manager_set_shoot_callback,
                terraria_item_handle_t *item, terraria_item_shoot_fn callback)
/* 射击参数使用世界坐标；修改后用于本次生成的弹幕。 */
typedef struct terraria_shoot_vector {
    float x, y;
} terraria_shoot_vector_t;

typedef struct terraria_item_shoot_stats {
    terraria_shoot_vector_t position, velocity;
    int type, damage;
    float knockback;
} terraria_item_shoot_stats_t;

typedef void (*terraria_item_shoot_stats_fn)(patch_handle_t player, patch_handle_t item,
                                            terraria_item_shoot_stats_t *stats);
DEFINE_FUNCTION(bool, terraria_item_manager_set_shoot_stats_callback,
                terraria_item_handle_t *item, terraria_item_shoot_stats_fn callback)
/* 返回微光转化目标物品 ID，返回 0 时沿用原版结果。 */
typedef int (*terraria_item_shimmer_fn)(terraria_item_handle_t *item);
DEFINE_FUNCTION(bool, terraria_item_manager_set_shimmer,
                terraria_item_handle_t *item, terraria_item_shimmer_fn target)
/* 微光转化目标可填写完整物品名称或原版 ID。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_shimmer_target,
                terraria_item_handle_t *item, const char *name, int id)
/* 每次玩家更新手持物品姿势时调用。句柄仅在回调期间有效。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_hold_callback,
                terraria_item_handle_t *item, terraria_equip_effect_fn callback)
/* 玩家更新信息饰品时为背包中的物品调用，句柄仅在回调期间有效。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_inventory_callback,
                terraria_item_handle_t *item, terraria_equip_effect_fn callback)
DEFINE_FUNCTION(bool, terraria_item_manager_set_equip_effect,
                terraria_item_handle_t *item, terraria_equip_effect_fn effect)
/* 按物品匹配功能栏三件套，不读取时装。三件须保持注册直到移除此规则。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_armor_effect,
                terraria_item_handle_t *head, terraria_item_handle_t *body,
                terraria_item_handle_t *legs, terraria_equip_effect_fn effect)
/* 注册效果和套装提示；内核复制 UTF-8 描述。描述为 NULL 时等同于旧接口。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_armor_effect_with_tooltip,
                terraria_item_handle_t *head, terraria_item_handle_t *body,
                terraria_item_handle_t *legs, terraria_equip_effect_fn effect,
                const char *description)
DEFINE_FUNCTION(bool, terraria_item_manager_set_equip_flag,
                const char *slot, int index, const char *flag, bool value)

/**
 * @brief 设置外观饰品槽位的贴图 Asset<Texture2D>
 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_accessory_texture,
                const char *slot, int index, patch_handle_t asset)

/* 配置外观贴图；内核负责延迟加载、托管引用和实例槽位写入。 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_equipment,
                terraria_item_handle_t *item, const char *slot, int index,
                const char *path, int frames)

/** 撤销尚未写入贴图数组的外观资源；返回是否移除了待处理项 */
DEFINE_FUNCTION(bool, terraria_item_manager_cancel_accessory_texture,
                patch_handle_t asset)

/** 外观槽位贴图是否已经写入 TextureAssets（未完成前不要把 Item.<slot>Slot 指过去） */
DEFINE_FUNCTION(bool, terraria_item_manager_accessory_texture_ready,
                const char *slot, int index)

/**
 * @brief 设置自定义翅膀的 WingStats
 * @param index ArmorIDs.Wing 槽位
 */
DEFINE_FUNCTION(bool, terraria_item_manager_set_wing_stats, int index,
                int fly_time, float fly_speed, float acceleration, bool hover,
                float hover_speed, float hover_acceleration)

#ifdef __cplusplus
}
#endif
#endif //TEFKERNEL_ITEM_MANAGER_H
