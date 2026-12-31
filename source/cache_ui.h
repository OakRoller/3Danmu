/* cache_ui: 缓存队列页面(浏览/播放/选择/删除) */
#ifndef CACHE_UI_H
#define CACHE_UI_H

#include "cache.h"

/* 返回 1 表示选中了已缓存完成的视频(写入 *picked),0 返回/退出 */
int cache_page_open(CacheItem *picked);

#endif
