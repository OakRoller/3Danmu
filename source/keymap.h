/* keymap: 可配置的实体按键映射(持久化到 settings.txt)
 *
 * 每个动作绑定一个按键组合位掩码(单个按键也是组合的特例)。
 * 组合键要求所有位同时按住,并在其中某个键刚按下的那一帧触发。
 * 录制时累积按下过的按键,全部松开后确认。 */
#ifndef KEYMAP_H
#define KEYMAP_H

#include <3ds.h>
#include <stdbool.h>
#include <stddef.h>

enum {
	KM_UP = 0,      /* 上移选择 */
	KM_DOWN,        /* 下移选择 */
	KM_PLAY,        /* 播放 / 暂停 / 重试 */
	KM_BACK,        /* 返回 / 取消 / 退出播放 */
	KM_SEARCH,      /* 搜索 */
	KM_LOGIN,       /* 登录 / 注销 */
	KM_PREV,        /* 上一页 / 候选上一页 */
	KM_NEXT,        /* 下一页 / 候选下一页 */
	KM_CH_PREV,     /* 上一频道 */
	KM_CH_NEXT,     /* 下一频道 */
	KM_EXIT,        /* 退出程序 */
	KM_SYNC,        /* 软解同步/流畅切换 */
	KM_CONFIRM,     /* 输入法确认输入 */
	KM_SELECT,      /* 缓存页:进入/退出选择模式 */
	KM_DELETE,      /* 缓存页:删除选中 */
	KM_COUNT
};

void keymap_init(void);                         /* 开机读一次存档 */
u32  keymap_key(int action);                    /* 当前绑定的组合掩码 */
const char *keymap_label(int action);           /* 当前绑定按键的显示文本 */
const char *keymap_action_name(int action);     /* 动作名称 */
u32  keymap_allowed_mask(void);                 /* 允许录制的按键位 */
bool keymap_valid_combo(u32 key);               /* 非空且仅含允许按键 */
void keymap_format(u32 key, char *out, size_t n); /* 格式化按键组合文本 */
bool keymap_pressed(int action, u32 kDown, u32 kHeld); /* 本帧刚触发 */
bool keymap_held(int action, u32 kHeld);        /* 当前按住完整组合 */
void keymap_set(int action, u32 key);           /* 修改并落盘 */
void keymap_reset_action(int action);           /* 单项恢复默认并落盘 */
void keymap_reset(void);                        /* 全部恢复默认并落盘 */

#endif
