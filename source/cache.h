/* cache: 离线缓存队列(下载/扫描/删除/进度) */
#ifndef CACHE_H
#define CACHE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define CACHE_DIR "sdmc:/3ds/3danmu/cache"
#define CACHE_MAX_ITEMS 32

/* state: 0=空槽 1=排队 2=下载中 3=已完成 4=失败 */
typedef struct {
	char bvid[16];
	char title[200];
	char up_name[64];
	int64_t up_mid;
	int64_t aid, cid;
	char pic[192];
	int duration;
	int qn;
	volatile int state;
	volatile u32 done;
	volatile u32 total;
	volatile u32 speed;     /* bytes/s */
	volatile int cancel;
} CacheItem;

void cache_init(void);
void cache_exit(void);

int cache_count(void);
const CacheItem *cache_get(int idx);       /* 按活动条目下标取 */
int cache_find(const char *bvid);          /* 活动下标,-1 无 */
bool cache_has_complete(const char *bvid);
bool cache_is_queued(const char *bvid);

/* 加入缓存队列;目录在调用时立即创建。已存在返回 0(不重复入队) */
int cache_enqueue(const char *bvid, const char *title, const char *up_name,
                  int64_t up_mid, int64_t aid, int64_t cid, int duration,
                  int qn, const char *pic);
int cache_delete(const char *bvid);

void cache_video_path(const char *bvid, char *out, size_t n);
void cache_danmaku_path(const char *bvid, char *out, size_t n);
void cache_cover_path(const char *bvid, char *out, size_t n);
void cache_meta_path(const char *bvid, char *out, size_t n);

#endif
