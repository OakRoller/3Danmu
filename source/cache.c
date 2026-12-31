#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>

#include "cache.h"
#include "bili.h"
#include "net.h"
#include "danmaku.h"
#include "thread_util.h"

static CacheItem s_items[CACHE_MAX_ITEMS];
static LightLock s_lock;
static volatile int s_worker_quit = 0;
static Thread s_worker = NULL;

static void path_join(const char *bvid, const char *name, char *out, size_t n) {
	snprintf(out, n, CACHE_DIR "/%s/%s", bvid, name);
}
static void dir_path(const char *bvid, char *out, size_t n) {
	snprintf(out, n, CACHE_DIR "/%s", bvid);
}
void cache_video_path(const char *bvid, char *out, size_t n) {
	path_join(bvid, "video.mp4", out, n);
}
void cache_danmaku_path(const char *bvid, char *out, size_t n) {
	path_join(bvid, "danmaku.xml", out, n);
}
void cache_cover_path(const char *bvid, char *out, size_t n) {
	path_join(bvid, "cover.jpg", out, n);
}
void cache_meta_path(const char *bvid, char *out, size_t n) {
	path_join(bvid, "meta.txt", out, n);
}

static void i64str(int64_t v, char *out) {
	char tmp[24]; int i = 0, o = 0;
	uint64_t u = (v < 0) ? (uint64_t)(-v) : (uint64_t)v;
	do { tmp[i++] = (char)('0' + u % 10); u /= 10; } while (u);
	if (v < 0) out[o++] = '-';
	while (i) out[o++] = tmp[--i];
	out[o] = 0;
}

static int64_t parse_i64(const char *s) {
	int neg = 0; uint64_t v = 0;
	if (!s) return 0;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '-') { neg = 1; s++; }
	while (*s >= '0' && *s <= '9') { v = v * 10 + (uint64_t)(*s - '0'); s++; }
	return neg ? -(int64_t)v : (int64_t)v;
}

static void sanitize(char *dst, size_t n, const char *src) {
	size_t o = 0;
	if (!src) src = "";
	for (; *src && o + 1 < n; src++)
		dst[o++] = (*src == '\n' || *src == '\r') ? ' ' : *src;
	dst[o] = 0;
}

static void write_meta(const CacheItem *it, int complete) {
	char dir[128], path[160], tmp[200];
	dir_path(it->bvid, dir, sizeof(dir));
	mkdir(dir, 0777);
	cache_meta_path(it->bvid, path, sizeof(path));
	FILE *f = fopen(path, "w");
	if (!f) return;
	fprintf(f, "bvid=%s\n", it->bvid);
	sanitize(tmp, sizeof(tmp), it->title);
	fprintf(f, "title=%s\n", tmp);
	sanitize(tmp, sizeof(tmp), it->up_name);
	fprintf(f, "up_name=%s\n", tmp);
	char num[32];
	i64str(it->up_mid, num); fprintf(f, "up_mid=%s\n", num);
	i64str(it->aid, num); fprintf(f, "aid=%s\n", num);
	i64str(it->cid, num); fprintf(f, "cid=%s\n", num);
	fprintf(f, "pic=%s\n", it->pic);
	fprintf(f, "duration=%d\n", it->duration);
	fprintf(f, "qn=%d\n", it->qn);
	fprintf(f, "complete=%d\n", complete ? 1 : 0);
	fclose(f);
}

static bool read_meta(const char *dir, CacheItem *it) {
	char path[400];
	snprintf(path, sizeof(path), "%s/meta.txt", dir);
	FILE *f = fopen(path, "r");
	if (!f) return false;
	memset(it, 0, sizeof(*it));
	char line[320];
	int complete = 0;
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		char *val = eq + 1;
		size_t vl = strlen(val);
		while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r'))
			val[--vl] = 0;
		if (!strcmp(line, "bvid")) snprintf(it->bvid, sizeof(it->bvid), "%s", val);
		else if (!strcmp(line, "title")) snprintf(it->title, sizeof(it->title), "%s", val);
		else if (!strcmp(line, "up_name")) snprintf(it->up_name, sizeof(it->up_name), "%s", val);
		else if (!strcmp(line, "up_mid")) it->up_mid = parse_i64(val);
		else if (!strcmp(line, "aid")) it->aid = parse_i64(val);
		else if (!strcmp(line, "cid")) it->cid = parse_i64(val);
		else if (!strcmp(line, "pic")) snprintf(it->pic, sizeof(it->pic), "%s", val);
		else if (!strcmp(line, "duration")) it->duration = atoi(val);
		else if (!strcmp(line, "qn")) it->qn = atoi(val);
		else if (!strcmp(line, "complete")) complete = atoi(val);
	}
	fclose(f);
	if (!it->bvid[0]) return false;
	it->state = complete ? 3 : 1;
	it->done = it->total = it->speed = 0;
	it->cancel = 0;
	return true;
}

static void scan_cache(void) {
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/3danmu", 0777);
	mkdir(CACHE_DIR, 0777);
	DIR *d = opendir(CACHE_DIR);
	if (!d) return;
	struct dirent *e;
	int slot = 0;
	while ((e = readdir(d)) && slot < CACHE_MAX_ITEMS) {
		if (e->d_name[0] == '.') continue;
		char dir[320];
		snprintf(dir, sizeof(dir), CACHE_DIR "/%.255s", e->d_name);
		CacheItem tmp;
		if (read_meta(dir, &tmp) && !strcmp(tmp.bvid, e->d_name)) {
			memcpy(&s_items[slot], &tmp, sizeof(tmp));
			slot++;
		}
	}
	closedir(d);
}

static void download_item(CacheItem *it) {
	char dir[128], vpath[160], dpath[160], cpath[160];
	dir_path(it->bvid, dir, sizeof(dir));
	mkdir(dir, 0777);
	cache_video_path(it->bvid, vpath, sizeof(vpath));
	cache_danmaku_path(it->bvid, dpath, sizeof(dpath));
	cache_cover_path(it->bvid, cpath, sizeof(cpath));
	write_meta(it, 0);

	/* 封面 */
	if (it->pic[0] && !it->cancel) {
		HttpResponse res;
		if (net_get_img(it->pic, &res) == 0) {
			if (res.status == 200 && res.data && res.len > 4) {
				FILE *f = fopen(cpath, "wb");
				if (f) { fwrite(res.data, 1, res.len, f); fclose(f); }
			}
			net_response_free(&res);
		}
	}
	/* 弹幕 */
	if (it->cid > 0 && !it->cancel) dm_save_xml(it->cid, dpath);
	if (it->cancel) { it->state = 0; return; }

	/* 取直链并流式写盘 */
	char url[2048];
	if (bili_get_play_url(it->bvid, it->cid, it->qn, url, sizeof(url)) != 0) {
		it->state = it->cancel ? 0 : 4;
		return;
	}
	NetStream ns;
	if (ns_open(&ns, url, 0) != 0) {
		it->state = it->cancel ? 0 : 4;
		return;
	}
	u64 total = ns.size;
	if (total) it->total = (u32)total;
	FILE *f = fopen(vpath, "wb");
	if (!f) { ns_close(&ns); it->state = it->cancel ? 0 : 4; return; }
	u8 *buf = (u8 *)malloc(32 * 1024);
	if (!buf) { fclose(f); ns_close(&ns); it->state = it->cancel ? 0 : 4; return; }

	u64 done = 0, t_speed = osGetTime();
	u32 acc = 0;
	int retry = 0;
	bool eof = false;
	while (!s_worker_quit && !it->cancel) {
		long n = ns_read(&ns, buf, 32 * 1024);
		if (n > 0) {
			if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) break;
			done += (u64)n;
			it->done = (u32)done;
			acc += (u32)n;
			retry = 0;
			u64 now = osGetTime();
			if (now - t_speed >= 1000) {
				it->speed = acc;
				acc = 0;
				t_speed = now;
			}
			/* 已收满 Content-Length 就直接结束,不再多读一次:
			 * CDN 在最后一段后常直接断开,ns_read 会返回错误码而不是 0,
			 * 旧逻辑会因此把已经完整下好的文件判成失败 */
			if (total && done >= total) { eof = true; break; }
		} else if (n == 0) {
			eof = true;
			break;
		} else {
			if (total && done >= total) { eof = true; break; }
			if (++retry > 4) break;
			if (ns_seek(&ns, done) != 0) {
				svcSleepThread(300 * 1000 * 1000LL);
				continue;
			}
		}
	}
	free(buf);
	fclose(f);
	ns_close(&ns);
	if (it->cancel) { it->state = 0; return; }
	bool ok = total ? (done >= total) : eof;
	if (ok) {
		write_meta(it, 1);
		it->speed = 0;
		it->state = 3;
	} else {
		it->speed = 0;
		it->state = 4;
	}
}

static void cache_worker(void *arg) {
	(void)arg;
	while (!s_worker_quit) {
		int slot = -1;
		LightLock_Lock(&s_lock);
		for (int i = 0; i < CACHE_MAX_ITEMS; i++) {
			if (s_items[i].state == 1) {
				s_items[i].state = 2;
				s_items[i].cancel = 0;
				slot = i;
				break;
			}
		}
		LightLock_Unlock(&s_lock);
		if (slot < 0) {
			svcSleepThread(100 * 1000 * 1000LL);
			continue;
		}
		download_item(&s_items[slot]);
	}
}

void cache_init(void) {
	LightLock_Init(&s_lock);
	memset(s_items, 0, sizeof(s_items));
	scan_cache();
	s_worker_quit = 0;
	static const int cores[] = { 2, 3, -2 };
	for (int i = 0; i < 3 && !s_worker; i++)
		s_worker = threadCreate(cache_worker, NULL, 96 * 1024, 0x31,
		                        cores[i], false);
}

void cache_exit(void) {
	s_worker_quit = 1;
	for (int i = 0; i < CACHE_MAX_ITEMS; i++)
		if (s_items[i].state == 2) s_items[i].cancel = 1;
	if (s_worker) thread_reap(&s_worker, 5000000000ULL, "cache worker");
}

int cache_count(void) {
	int n = 0;
	for (int i = 0; i < CACHE_MAX_ITEMS; i++)
		if (s_items[i].state != 0) n++;
	return n;
}

const CacheItem *cache_get(int idx) {
	if (idx < 0) return NULL;
	for (int i = 0; i < CACHE_MAX_ITEMS; i++) {
		if (s_items[i].state == 0) continue;
		if (idx-- == 0) return &s_items[i];
	}
	return NULL;
}

static int find_slot(const char *bvid) {
	for (int i = 0; i < CACHE_MAX_ITEMS; i++)
		if (s_items[i].state != 0 && !strcmp(s_items[i].bvid, bvid)) return i;
	return -1;
}

int cache_find(const char *bvid) {
	int slot = find_slot(bvid);
	if (slot < 0) return -1;
	int idx = 0;
	for (int i = 0; i < slot; i++)
		if (s_items[i].state != 0) idx++;
	return idx;
}

bool cache_has_complete(const char *bvid) {
	int slot = find_slot(bvid);
	return slot >= 0 && s_items[slot].state == 3;
}

bool cache_is_queued(const char *bvid) {
	int slot = find_slot(bvid);
	return slot >= 0 && (s_items[slot].state == 1 || s_items[slot].state == 2);
}

int cache_enqueue(const char *bvid, const char *title, const char *up_name,
                  int64_t up_mid, int64_t aid, int64_t cid, int duration,
                  int qn, const char *pic) {
	if (!bvid || !bvid[0]) return -1;
	if (find_slot(bvid) >= 0) return 0;
	int slot = -1;
	for (int i = 0; i < CACHE_MAX_ITEMS; i++)
		if (s_items[i].state == 0) { slot = i; break; }
	if (slot < 0) return -1;
	CacheItem *it = &s_items[slot];
	memset(it, 0, sizeof(*it));
	snprintf(it->bvid, sizeof(it->bvid), "%s", bvid);
	sanitize(it->title, sizeof(it->title), title);
	sanitize(it->up_name, sizeof(it->up_name), up_name);
	it->up_mid = up_mid;
	it->aid = aid;
	it->cid = cid;
	snprintf(it->pic, sizeof(it->pic), "%s", pic ? pic : "");
	it->duration = duration;
	it->qn = qn;
	char dir[128];
	dir_path(bvid, dir, sizeof(dir));
	mkdir(CACHE_DIR, 0777);
	mkdir(dir, 0777);
	write_meta(it, 0);
	it->state = 1;
	__dmb();
	return 0;
}

int cache_delete(const char *bvid) {
	LightLock_Lock(&s_lock);
	int slot = find_slot(bvid);
	if (slot < 0) { LightLock_Unlock(&s_lock); return -1; }
	CacheItem *it = &s_items[slot];
	if (it->state == 1) {
		it->state = 0;
		LightLock_Unlock(&s_lock);
	} else {
		it->cancel = 1;
		LightLock_Unlock(&s_lock);
		if (it->state == 2) {
			for (int i = 0; i < 30 && it->state == 2; i++)
				svcSleepThread(100 * 1000 * 1000LL);
		}
	}
	char dir[128], p[160];
	dir_path(bvid, dir, sizeof(dir));
	cache_video_path(bvid, p, sizeof(p)); remove(p);
	cache_danmaku_path(bvid, p, sizeof(p)); remove(p);
	cache_cover_path(bvid, p, sizeof(p)); remove(p);
	cache_meta_path(bvid, p, sizeof(p)); remove(p);
	rmdir(dir);
	LightLock_Lock(&s_lock);
	it->state = 0;
	LightLock_Unlock(&s_lock);
	return 0;
}
