/* space: UP 主个人空间页面(资料 + 代表作 + 投稿视频分页) */
#ifndef SPACE_H
#define SPACE_H

#include <stdint.h>
#include "bili.h"

/* 打开个人空间。返回 1 表示用户选中了一个视频(写入 *picked),
 * 返回 0 表示返回/退出。同一 mid 再次进入会复用已加载的数据。 */
int space_open(int64_t mid, const char *name_hint, BiliVideo *picked);
/* 播放加载阶段沿用个人空间画面(替代主页列表) */
void space_draw_busy(const char *msg);

#endif
