/* SPDX-License-Identifier: MIT */
#ifndef TEFKERNEL_CONTENT_API_H
#define TEFKERNEL_CONTENT_API_H

#include "../../tef_api.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TERRARIA_CONTENT_ITEM,
    TERRARIA_CONTENT_PROJECTILE,
    TERRARIA_CONTENT_TILE,
    TERRARIA_CONTENT_BUFF,
    TERRARIA_CONTENT_NPC,
    TERRARIA_CONTENT_PREFIX,
} terraria_content_kind_t;

/* 字符串由内容注册者持有，注销后失效。跨帧保存时请复制内容。 */
typedef struct {
    const char *loader_id;
    const char *mod_id;
    const char *internal_name;
    int runtime_id;
} terraria_content_info_t;

/* 按内部名查询。loader_id 为 NULL 时跨加载器查找，重名返回 false。
 * 已注册但尚未分配 ID 时仍返回 true，runtime_id 为负数。
 * 查询须在游戏线程执行。失败时不写 out。 */
DEFINE_FUNCTION(bool, terraria_content_find, terraria_content_kind_t kind,
                const char *loader_id, const char *mod_id, const char *internal_name,
                terraria_content_info_t *out)

/* 按内容类型及已分配 ID 反查身份，仅查询自定义内容。 */
DEFINE_FUNCTION(bool, terraria_content_get, terraria_content_kind_t kind, int runtime_id,
                terraria_content_info_t *out)

/* 解析 loader_id:mod_id:name；未分配或不存在时返回 -1。 */
DEFINE_FUNCTION(int, terraria_content_resolve, terraria_content_kind_t kind,
                const char *reference)

#ifdef __cplusplus
}
#endif

#endif
