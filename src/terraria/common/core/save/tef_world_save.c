/*******************************************************************************
 * tefkernel - tef_world_save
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
 * Created: 2026/10/28
 *******************************************************************************/

#include "internal/terraria/core/save/tef_world_save.h"
#include "internal/terraria/core/item_instance_data.h"

#include <stdlib.h>
#include <stdio.h>

#include "internal/log.h"
#include "internal/terraria/wrapper/item_manager.h"
#include "internal/terraria/wrapper/prefix_manager.h"
#include "internal/terraria/core/save/tef_save_game_handles.h"
#include "internal/terraria/core/save/tef_npc_save.h"
#include "internal/terraria/core/save/tef_save_format.h"
#include "internal/terraria/core/save/tef_tile_save.h"
#include "patchlib/field.h"
#include "patchlib/method.h"
#include "patchlib/struct/array.h"
#include <string.h>

/* ================================================================
 * 写入
 * ================================================================ */
static char *world_tef_save_base(void) {
  const tef_save_game_handles_t *h = tef_save_game_handles();
  if (!patchlib_is_valid(h->f_main_active_world)) return NULL;
  patch_handle_t wfd = PATCH_NULL;
  patchlib_field_get_value(h->f_main_active_world, PATCH_NULL, &wfd);
  if (!patchlib_is_valid(wfd)) return NULL;
  char *p = tef_save_invoke_get_str(h->m_file_get_path, wfd);
  patchlib_free(wfd);
  return p;
}

char *tef_world_save_base_path(void) {
  return world_tef_save_base();
}

bool tef_world_save_current_revision(uint32_t *revision) {
    patch_handle_t main = patchlib_type_get_type("Terraria", "Main");
    if (!main) return false;
    patch_handle_t metadata_field = patchlib_type_get_field(main, "WorldFileMetadata");
    patch_handle_t klass = patchlib_type_get_type("Terraria.IO", "FileMetadata");
    patch_handle_t field = patchlib_is_valid(klass)
            ? patchlib_type_get_field(klass, "Revision") : PATCH_NULL;
    patch_handle_t metadata = PATCH_NULL;
    if (patchlib_is_valid(metadata_field))
        patchlib_field_get_value(metadata_field, PATCH_NULL, &metadata);
    const bool ok = patchlib_is_valid(metadata) && patchlib_is_valid(field);
    if (ok) patchlib_field_get_value(field, metadata, revision);
    patchlib_free(metadata);
    patchlib_free(field);
    patchlib_free(klass);
    patchlib_free(metadata_field);
    patchlib_free(main);
    return ok;
}

static void write_vanilla_chest_data(tef_save_wbuf_t *seg) {
  const size_t arr = tef_save_wb_begin_array(seg, TEF_SAVE_CHESTS_VANILLA_DATA_ARRAY);
  const tef_save_game_handles_t *h = tef_save_game_handles();
  patch_handle_t chest_type = patchlib_type_get_type("Terraria", "Chest");
  patch_handle_t field_x = patchlib_type_get_field(chest_type, "x");
  patch_handle_t field_y = patchlib_type_get_field(chest_type, "y");
  patch_handle_t chests = PATCH_NULL;
  if (patchlib_is_valid(h->f_main_chest) && patchlib_is_valid(h->f_chest_item)
      && patchlib_is_valid(field_x) && patchlib_is_valid(field_y))
    patchlib_field_get_value(h->f_main_chest, PATCH_NULL, &chests);
  const int base = terraria_item_id_get_count();
  const size_t count = patchlib_is_valid(chests) ? patchlib_array_length(chests) : 0;
  for (size_t ci = 0; ci < count; ++ci) {
    patch_handle_t chest = PATCH_NULL, items = PATCH_NULL;
    if (!patchlib_array_at(chests, ci, &chest) || !patchlib_is_valid(chest)) continue;
    patchlib_field_get_value(h->f_chest_item, chest, &items);
    if (patchlib_is_valid(items) && patchlib_array_element_size(items) == 6) {
      int x = -1, y = -1;
      patchlib_field_get_value(field_x, chest, &x);
      patchlib_field_get_value(field_y, chest, &y);
      const size_t slots = x >= 0 && y >= 0 ? patchlib_array_length(items) : 0;
      for (size_t slot = 0; slot < slots; ++slot) {
        int16_t cell[3];
        if (!patchlib_array_at(items, slot, cell) || cell[0] <= 0 || cell[0] >= base || cell[1] != 1) continue;
        size_t size;
        unsigned char *data = tef_instance_snapshot(chest, (int)slot, cell[0], 0, &size);
        if (size && !data) seg->ok = false;
        if (!data) continue;
        const size_t e = tef_save_wb_begin_elem(seg);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_X, (uint32_t)x);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_Y, (uint32_t)y);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_SLOT, (uint32_t)slot);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_ORIGINAL_ID, (uint32_t)cell[0]);
        tef_save_wb_tlv_u8(seg, TEF_SAVE_CHEST_PREFIX, (uint8_t)cell[2]);
        if ((uint8_t)cell[2] >= terraria_prefix_id_get_count()) {
          const terraria_prefix_handle_t *prefix = terraria_prefix_manager_get_prefix((uint8_t)cell[2]);
          if (prefix) {
            tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_LOADER, prefix->parent_modloader_id ? prefix->parent_modloader_id : "");
            tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_MOD, prefix->parent_id ? prefix->parent_id : "");
            tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_NAME, prefix->internal_name ? prefix->internal_name : "");
          }
        }
        tef_save_wb_tlv_blob(seg, TEF_SAVE_CHEST_INSTANCE_DATA, data, (uint32_t)size);
        free(data);
        tef_save_wb_end(seg, e);
      }
    }
    patchlib_free(items);
    patchlib_free(chest);
  }
  patchlib_free(chests);
  patchlib_free(field_x);
  patchlib_free(field_y);
  patchlib_free(chest_type);
  tef_save_wb_end_array(seg, arr);
}

static void write_chests_seg(tef_save_wbuf_t *seg) {
  const size_t arr = tef_save_wb_begin_array(seg, TEF_SAVE_CHESTS_ARRAY);

  const tef_save_game_handles_t *h = tef_save_game_handles();
  if (!patchlib_is_valid(h->f_main_chest) || !patchlib_is_valid(h->f_chest_item)) {
    tef_save_wb_end_array(seg, arr);
    return;
  }

  patch_handle_t chests = PATCH_NULL;
  patchlib_field_get_value(h->f_main_chest, PATCH_NULL, &chests);
  if (!patchlib_is_valid(chests)) { tef_save_wb_end_array(seg, arr); return; }

  const int base = terraria_item_id_get_count();
  const size_t chest_count = patchlib_array_length(chests);

  for (size_t ci = 0; ci < chest_count; ++ci) {
    patch_handle_t chest = PATCH_NULL;
    if (!patchlib_array_at(chests, ci, &chest) || !patchlib_is_valid(chest)) continue;

    int max_items = 0;
    if (patchlib_is_valid(h->f_chest_max_items))
      patchlib_field_get_value(h->f_chest_max_items, chest, &max_items);

    patch_handle_t items = PATCH_NULL;
    patchlib_field_get_value(h->f_chest_item, chest, &items);
    if (patchlib_is_valid(items)) {
      size_t lim = patchlib_array_length(items);
      if (max_items > 0 && (size_t)max_items < lim) lim = (size_t)max_items;

      for (size_t si = 0; si < lim; ++si) {
        int type = 0, stack = 0;
        unsigned char prefix = 0;
#if defined(__ANDROID__)
        int16_t cell[3];
        if (patchlib_array_element_size(items) != sizeof cell || !patchlib_array_at(items, si, cell)) continue;
        type = cell[0];
        stack = cell[1];
        prefix = (uint8_t)cell[2];
        if (stack <= 0 || type <= 0) continue;
        patch_handle_t item = PATCH_NULL;
#else
        patch_handle_t item = tef_save_container_get_item(items, si, true);
        if (!patchlib_is_valid(item)) continue;

        patchlib_field_get_value(h->ops.f_type,  item, &type);
        patchlib_field_get_value(h->ops.f_stack, item, &stack);
        if (stack <= 0 || type <= 0) { patchlib_free(item); continue; }   /* 空槽跳过 */

        if (patchlib_is_valid(h->ops.f_item_prefix))
          patchlib_field_get_value(h->ops.f_item_prefix, item, &prefix);
#endif

        /* 过滤：
         *   - 自定义物品（type >= base）：无论有无前缀都存；
         *   - 原版物品（type < base）：只有带自定义前缀（prefix >= PrefixID.Count）才存；
         *   - 原版物品 + 原版前缀 / 无前缀：跳过（原版存档已覆盖）。 */
        const bool is_custom_item = (type >= base);
        const bool has_custom_prefix = (int) prefix >= terraria_prefix_id_get_count();
        if (!is_custom_item && !has_custom_prefix) { patchlib_free(item); continue; }

        /* 自定义物品（type >= base）：用 registry 的 (loader, mod, name) 作为稳定身份；
         * 原版物品（type < base）：三个字符串写空串。 */
        const char *loader = "";
        const char *mod    = "";
        const char *name   = "";
        if (type >= base) {
          const int nid = type - base;
          const size_t custom = tefstd_vector_size(&g_terraria_item_registry);
          if (nid >= 0 && nid < (int)custom) {
            terraria_item_handle_t **pp = tefstd_vector_at(&g_terraria_item_registry, nid);
            if (pp && *pp) {
              loader = (*pp)->parent_modloader_id ? (*pp)->parent_modloader_id : "";
              mod    = (*pp)->parent_id           ? (*pp)->parent_id           : "";
              name   = (*pp)->internal_name       ? (*pp)->internal_name       : "";
            }
          } else {
            TEKLOG_WARN("tef_save_world_save: custom item id=%d out of registry, store as-is", type);
          }
        }

        /* 自定义前缀身份：prefix >= PrefixID.Count 时填 (loader, mod, name)。 */
        const char *p_loader = "";
        const char *p_mod    = "";
        const char *p_name   = "";
        if ((int) prefix >= terraria_prefix_id_get_count()) {
          const terraria_prefix_handle_t *ph = terraria_prefix_manager_get_prefix(prefix);
          if (ph) {
            p_loader = ph->parent_modloader_id ? ph->parent_modloader_id : "";
            p_mod    = ph->parent_id           ? ph->parent_id           : "";
            p_name   = ph->internal_name       ? ph->internal_name       : "";
          } else {
            TEKLOG_WARN("tef_save_world_save: unknown custom prefix id=%d, store empty",
                        (int) prefix);
          }
        }

        const size_t e = tef_save_wb_begin_elem(seg);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_INDEX,       (uint32_t)ci);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_SLOT,        (uint32_t)si);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_ORIGINAL_ID, (uint32_t)type);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_LOADER,      loader);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_MOD,         mod);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_NAME,        name);
        tef_save_wb_tlv_u32(seg, TEF_SAVE_CHEST_STACK,       (uint32_t)stack);
        tef_save_wb_tlv_u8 (seg, TEF_SAVE_CHEST_PREFIX,      prefix);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_LOADER, p_loader);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_MOD,    p_mod);
        tef_save_wb_tlv_str(seg, TEF_SAVE_CHEST_PREFIX_NAME,   p_name);
        if (is_custom_item) {
          size_t data_size;
          unsigned char *data = tef_instance_snapshot(chest, (int)si, type, 0, &data_size);
          if (data_size && !data) seg->ok = false;
          if (data) tef_save_wb_tlv_blob(seg, TEF_SAVE_CHEST_INSTANCE_DATA, data, (uint32_t)data_size);
          free(data);
        }
        tef_save_wb_end(seg, e);

        patchlib_free(item);
      }
      patchlib_free(items);
    }
    patchlib_free(chest);
  }
  patchlib_free(chests);
  tef_save_wb_end_array(seg, arr);
}


static void save_world_chests(void) {
  char *wld = world_tef_save_base();
  if (!wld || !wld[0]) return;
  char path[1400];
  if (!tef_save_make_path(wld, path, sizeof path)) return;

  tef_save_wbuf_t chests = { .ok = true };
  tef_save_wbuf_t res    = { .ok = true };
  tef_save_wbuf_t tiles  = { .ok = true };

  tef_save_wbuf_t npcs   = { .ok = true };

  write_chests_seg(&chests);
  write_vanilla_chest_data(&chests);
  tef_tile_save_write_seg(&tiles);

  tef_npc_save_write_seg(&npcs);

  const tef_save_seg_out_t segs[4] = {
    {.id = TEF_SAVE_SEG_CHESTS,   .data = chests.data, .len = (uint32_t)chests.len },
    {.id = TEF_SAVE_SEG_TILES,    .data = tiles.data,  .len = (uint32_t)tiles.len  },
    {.id = TEF_SAVE_SEG_RESEARCH, .data = res.data,    .len = (uint32_t)res.len    },
    {.id = TEF_SAVE_SEG_NPCS,     .data = npcs.data,   .len = (uint32_t)npcs.len   },
  };
  if (chests.ok && res.ok && tiles.ok && npcs.ok &&
      tef_save_file_write(path, TEF_SAVE_KIND_WORLD, segs, 4))
    TEKLOG_DEBUG("tef_save_world_save: saved to %s", path);

  tef_save_wb_free(&chests);
  tef_save_wb_free(&res);
  tef_save_wb_free(&tiles);
  tef_save_wb_free(&npcs);
}

/* ================================================================
 * 读取
 * ================================================================ */
/* 解析自定义前缀身份：prefix >= base 时按 (loader, mod, name) 查找并覆盖，否则原样返回。 */
static int resolve_prefix(const uint8_t prefix,
                          const char *p_loader, const char *p_mod, const char *p_name) {
  int final_prefix = prefix;
  const int base = terraria_prefix_id_get_count();
  if ((int) prefix >= base) {
    const terraria_prefix_handle_t *ph = NULL;
    if (p_loader && p_loader[0] && p_mod && p_mod[0] && p_name && p_name[0])
      ph = terraria_prefix_manager_find_prefix(p_loader, p_mod, p_name);
    if (ph && ph->runtime_id >= 0) {
      final_prefix = ph->runtime_id;
    } else {
      TEKLOG_DEBUG("tef_save_world_save: prefix %s.%s.%s not found, drop",
                  p_loader ? p_loader : "?", p_mod ? p_mod : "?", p_name ? p_name : "?");
      final_prefix = 0;
    }
  }
  return final_prefix;
}

/* 解析物品身份（与重构前的伴生存档保持一致）：
 *   1) 有 (loader, mod, name) 稳定身份 → 只按名字查找（模组未加载则 UNKNOWN 占位）；
 *   2) 无身份字符串且是原版 id → 直接用原版 id；
 *   3) 无身份字符串但 id >= base（旧版存档）→ 仅当该 id 当前仍指向同一注册项时使用；
 *   4) 都不行 → unknown 占位。
 * 绝不把存档里的旧自定义 ID 当作新 ID 直接用：运行时 ID 会随模组加载顺序变化，
 * 旧 ID 可能已经被另一个模组的物品占用，导致背包/箱子里的物品串位。 */
static int resolve_item_type(const uint32_t original_id,
                             const char *loader, const char *mod, const char *name) {
  const int base = terraria_item_id_get_count();

  /* 1) 自定义物品：只认字符串身份，绝不用旧数字 ID 直接命中。 */
  if (loader && loader[0] && mod && mod[0] && name && name[0]) {
    const terraria_item_handle_t *h =
        terraria_item_manager_find_item(loader, mod, name);
    if (h && h->runtime_id >= 0)
      return h->runtime_id;
    const terraria_item_handle_t *unk = terraria_item_manager_unknown_item();
    return unk ? unk->runtime_id : -1;
  }

  /* 2) 无身份字符串：原版物品直接用原版 id。 */
  if ((int) original_id > 0 && (int) original_id < base)
    return (int) original_id;

  /* 3) 旧版本写入的、没有身份串的自定义 id：仅当当前仍指向同一注册项时才用。 */
  if ((int) original_id >= base) {
    const terraria_item_handle_t *h =
        terraria_item_manager_get_item((int) original_id);
    if (h && h->runtime_id == (int) original_id)
      return (int) original_id;
  }

  const terraria_item_handle_t *unk = terraria_item_manager_unknown_item();
  return unk ? unk->runtime_id : -1;
}


static void apply_world_item(patch_handle_t chests, const uint32_t ci, const uint32_t slot,
                             const uint32_t original_id,
                             const char *loader, const char *mod, const char *name,
                             const uint32_t stack, const uint8_t prefix,
                             const char *p_loader, const char *p_mod, const char *p_name,
                             const void *data, uint32_t data_size) {
  const tef_save_game_handles_t *h = tef_save_game_handles();
  if (ci >= patchlib_array_length(chests)) return;
  patch_handle_t chest = PATCH_NULL;
  if (!patchlib_array_at(chests, ci, &chest) || !patchlib_is_valid(chest)) return;

  patch_handle_t items = PATCH_NULL;
  patchlib_field_get_value(h->f_chest_item, chest, &items);
  if (!patchlib_is_valid(items) || slot >= patchlib_array_length(items)) {
    if (patchlib_is_valid(items)) patchlib_free(items);
    patchlib_free(chest);
    return;
  }

  const int type = resolve_item_type(original_id, loader, mod, name);
  if (type <= 0) {
    patchlib_free(items);
    patchlib_free(chest);
    return;
  }

  const int final_prefix = resolve_prefix(prefix, p_loader, p_mod, p_name);
#if defined(__ANDROID__)
  /* PE箱格就是6字节的ChestItem，附件属于箱格，不依赖展开出的临时Item。 */
  if (type <= INT16_MAX && stack > 0 && stack <= INT16_MAX &&
      patchlib_array_element_size(items) == 6) {
    int16_t cell[3] = { (int16_t)type, (int16_t)stack, (uint8_t)final_prefix };
    int16_t actual[3];
    if (patchlib_array_set(items, slot, cell) && patchlib_array_at(items, slot, actual) &&
        memcmp(cell, actual, sizeof cell) == 0 && type >= terraria_item_id_get_count())
      tef_chest_slot_data_set(chest, (int)slot, type, data, data_size);
  }
#else
  tef_save_container_set_custom(items, slot, true, type, (int) stack, final_prefix, 0);
  if (type >= terraria_item_id_get_count()) {
    patch_handle_t item = tef_save_container_get_item(items, slot, true);
    if (patchlib_is_valid(item)) {
      int actual_type = 0;
      patchlib_field_get_value(h->ops.f_type, item, &actual_type);
      if (actual_type == type) tef_chest_slot_data_set(chest, (int)slot, type, data, data_size);
      patchlib_free(item);
    }
  }
#endif

  patchlib_free(items);
  patchlib_free(chest);
}

static void load_vanilla_chest_data(const tef_save_tlv_t *array, patch_handle_t chests) {
  tef_save_rd_t elems;
  uint32_t count;
  if (!tef_save_rd_array_begin(array, &elems, &count)) return;
  const tef_save_game_handles_t *h = tef_save_game_handles();
  patch_handle_t chest_type = patchlib_type_get_type("Terraria", "Chest");
  patch_handle_t find = patchlib_type_get_method_by_param_count(chest_type, "FindChest", 2);
  const int base = terraria_item_id_get_count();
  for (uint32_t i = 0; patchlib_is_valid(find) && i < count; ++i) {
    tef_save_tlv_t obj, field;
    if (!tef_save_rd_next(&elems, &obj)) break;
    if (obj.type != TEF_SAVE_T_OBJECT) continue;
    tef_save_rd_t object;
    tef_save_rd_enter(&obj, &object);
    uint32_t x = UINT32_MAX, y = UINT32_MAX, slot = UINT32_MAX, type = 0, size = 0;
    uint8_t prefix = 0;
    const void *data = NULL;
    const char *prefix_loader = NULL, *prefix_mod = NULL, *prefix_name = NULL;
    while (tef_save_rd_next(&object, &field)) {
      switch (field.tag) {
        case TEF_SAVE_CHEST_X: x = tef_save_rd_u32(&field); break;
        case TEF_SAVE_CHEST_Y: y = tef_save_rd_u32(&field); break;
        case TEF_SAVE_CHEST_SLOT: slot = tef_save_rd_u32(&field); break;
        case TEF_SAVE_CHEST_ORIGINAL_ID: type = tef_save_rd_u32(&field); break;
        case TEF_SAVE_CHEST_PREFIX: prefix = tef_save_rd_u8(&field); break;
        case TEF_SAVE_CHEST_PREFIX_LOADER: prefix_loader = tef_save_rd_str(&field); break;
        case TEF_SAVE_CHEST_PREFIX_MOD: prefix_mod = tef_save_rd_str(&field); break;
        case TEF_SAVE_CHEST_PREFIX_NAME: prefix_name = tef_save_rd_str(&field); break;
        case TEF_SAVE_CHEST_INSTANCE_DATA:
          if (field.type == TEF_SAVE_T_BLOB) data = tef_save_rd_blob(&field, &size);
          break;
        default: break;
      }
    }
    if (base <= 0 || x > UINT16_MAX || y > UINT16_MAX || slot > UINT16_MAX
        || type == 0 || type >= (uint32_t)base || !data || !size || size > TEF_ITEM_INSTANCE_DATA_MAX) continue;
    int cx = (int)x, cy = (int)y, ci = -1;
    void *args[] = { &cx, &cy };
    if (!patchlib_method_invoke_args(find, PATCH_NULL, &ci, args) || ci < 0
        || (size_t)ci >= patchlib_array_length(chests)) continue;
    patch_handle_t chest = PATCH_NULL, items = PATCH_NULL;
    if (!patchlib_array_at(chests, (size_t)ci, &chest) || !patchlib_is_valid(chest)) continue;
    patchlib_field_get_value(h->f_chest_item, chest, &items);
    int16_t cell[3];
    const int expected_prefix = resolve_prefix(prefix, prefix_loader, prefix_mod, prefix_name);
    /* 通过世界坐标重新定位箱子；只恢复原版档中已存在且吻合的物品。 */
    if (patchlib_is_valid(items) && patchlib_array_element_size(items) == 6 && slot < patchlib_array_length(items)
        && patchlib_array_at(items, slot, cell) && cell[0] == (int)type && cell[1] == 1
        && (uint8_t)cell[2] == expected_prefix)
      tef_chest_slot_data_set(chest, (int)slot, (int)type, data, size);
    patchlib_free(items);
    patchlib_free(chest);
  }
  patchlib_free(find);
  patchlib_free(chest_type);
}

static void load_chests_seg(tef_save_rd_t *seg) {
  const tef_save_game_handles_t *h = tef_save_game_handles();
  if (!patchlib_is_valid(h->f_main_chest) || !patchlib_is_valid(h->f_chest_item)) return;

  tef_save_tlv_t t;
  while (tef_save_rd_next(seg, &t)) {
    if (t.tag == TEF_SAVE_CHESTS_VANILLA_DATA_ARRAY) {
      patch_handle_t chests = PATCH_NULL;
      patchlib_field_get_value(h->f_main_chest, PATCH_NULL, &chests);
      if (patchlib_is_valid(chests)) load_vanilla_chest_data(&t, chests);
      patchlib_free(chests);
      continue;
    }
    if (t.tag != TEF_SAVE_CHESTS_ARRAY) continue;
    tef_save_rd_t elems; uint32_t count;
    if (!tef_save_rd_array_begin(&t, &elems, &count)) continue;

    patch_handle_t chests = PATCH_NULL;
    patchlib_field_get_value(h->f_main_chest, PATCH_NULL, &chests);
    if (!patchlib_is_valid(chests)) return;

    for (uint32_t i = 0; i < count; ++i) {
      tef_save_tlv_t obj;
      if (!tef_save_rd_next(&elems, &obj)) break;
      if (obj.type != TEF_SAVE_T_OBJECT) continue;

      tef_save_rd_t os; tef_save_rd_enter(&obj, &os);
      uint32_t ci = 0, slot = 0, stack = 0, original_id = 0;
      uint32_t data_size = 0;
      const void *data = NULL;
      uint8_t prefix = 0;
      const char *loader = NULL, *mod = NULL, *name = NULL;
      const char *p_loader = NULL, *p_mod = NULL, *p_name = NULL;

      tef_save_tlv_t f;
      while (tef_save_rd_next(&os, &f)) {
        switch (f.tag) {
          case TEF_SAVE_CHEST_INDEX:           ci          = tef_save_rd_u32(&f); break;
          case TEF_SAVE_CHEST_SLOT:            slot        = tef_save_rd_u32(&f); break;
          case TEF_SAVE_CHEST_ORIGINAL_ID:     original_id = tef_save_rd_u32(&f); break;
          case TEF_SAVE_CHEST_LOADER:          loader      = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_MOD:             mod         = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_NAME:            name        = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_STACK:           stack       = tef_save_rd_u32(&f); break;
          case TEF_SAVE_CHEST_PREFIX:          prefix      = tef_save_rd_u8(&f);  break;
          case TEF_SAVE_CHEST_PREFIX_LOADER:   p_loader    = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_PREFIX_MOD:      p_mod       = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_PREFIX_NAME:     p_name      = tef_save_rd_str(&f); break;
          case TEF_SAVE_CHEST_INSTANCE_DATA:
            if (f.type == TEF_SAVE_T_BLOB) data = tef_save_rd_blob(&f, &data_size);
            break;
          default: break;
        }
      }
      if (stack > 0)
        apply_world_item(chests, ci, slot, original_id, loader, mod, name,
                         stack, prefix, p_loader, p_mod, p_name, data, data_size);
    }
    patchlib_free(chests);
  }
}

static void sanitize_world_chests(void) {
  const tef_save_game_handles_t *h = tef_save_game_handles();
  if (!patchlib_is_valid(h->f_main_chest)) return;

  patch_handle_t chests = PATCH_NULL;
  patchlib_field_get_value(h->f_main_chest, PATCH_NULL, &chests);
  if (!patchlib_is_valid(chests)) return;

  const int max_valid = terraria_item_manager_get_count();
  int changed = 0;
  const size_t count = patchlib_array_length(chests);
  for (size_t i = 0; i < count; ++i) {
    patch_handle_t c = PATCH_NULL;
    if (!patchlib_array_at(chests, i, &c) || !patchlib_is_valid(c)) continue;
    changed += tef_save_sanitize_chest(c, max_valid);
    patchlib_free(c);
  }
  patchlib_free(chests);
  if (changed > 0)
    TEKLOG_DEBUG("tef_save_world_save: replaced %d stale item(s) in world chests", changed);
}

static void load_world_chests(void) {
  char *wld = world_tef_save_base();
  if (!wld || !wld[0]) return;
  char path[1400];
  if (!tef_save_make_path(wld, path, sizeof path)) return;

  tef_save_file_t f;
  if (!tef_save_file_open(path, &f)) return;
  if (f.kind != TEF_SAVE_KIND_WORLD) { tef_save_file_close(&f); return; }

  for (int i = 0; i < f.seg_count; ++i) {
    tef_save_rd_t seg = tef_save_file_seg(&f, i);
    switch (f.segs[i].id) {
      case TEF_SAVE_SEG_CHESTS:   load_chests_seg(&seg);   break;
      default: break;
    }
  }
  tef_save_file_close(&f);
}

/* ================================================================
 * 钩子
 * ================================================================ */
static void chest_save_postfix(patch_handle_t this, void **args, void *result,
                               const patch_method_signature_t *sig) {
  (void)this; (void)args; (void)result; (void)sig;
  save_world_chests();
}

static void chest_load_postfix(patch_handle_t this, void **args, void *result,
                               const patch_method_signature_t *sig) {
  (void)this; (void)args; (void)result; (void)sig;
  load_world_chests();
  sanitize_world_chests();
}

/* ================================================================
 * 初始化
 * ================================================================ */
void tef_world_save_init(void) {
  tef_save_game_handles_init();
  tef_tile_save_init();

  patch_handle_t worldfile_class = patchlib_type_get_type("Terraria.IO", "WorldFile");
  if (!patchlib_is_valid(worldfile_class)) {
    TEKLOG_WARN("tef_save_world_save: Terraria.IO.WorldFile not found");
    return;
  }

  patch_handle_t save_chests = patchlib_type_get_method_by_param_count(worldfile_class, "SaveChests", 1);
  if (patchlib_is_valid(save_chests)) {
    patchlib_install_prepost_hook(save_chests, NULL, chest_save_postfix);
    TEKLOG_DEBUG("tef_save_world_save: hooked WorldFile.SaveChests");
    patchlib_free(save_chests);
  }
  patch_handle_t load_chests = patchlib_type_get_method_by_param_count(worldfile_class, "LoadChests", 1);
  if (patchlib_is_valid(load_chests)) {
    patchlib_install_prepost_hook(load_chests, NULL, chest_load_postfix);
    TEKLOG_DEBUG("tef_save_world_save: hooked WorldFile.LoadChests");
    patchlib_free(load_chests);
  }

  tef_npc_save_init(worldfile_class);
  patchlib_free(worldfile_class);
}
