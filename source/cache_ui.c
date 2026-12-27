#include <3ds.h>
#include <stdio.h>
#include <string.h>

#include "cache_ui.h"
#include "cache.h"
#include "bili.h"
#include "net.h"
#include "thumb.h"
#include "ui.h"
#include "keymap.h"

#define CP_ROW_H 70.0f
#define CP_MAX CACHE_MAX_ITEMS

static BiliVideo s_thumbs[CP_MAX];
static int s_thumbs_n = 0;

static int s_sel = 0;
static float s_scroll = 0.0f, s_scroll_t = 0.0f;
static bool s_sel_mode = false;
static char s_marked[CP_MAX][16];
static int s_nmarked = 0;
static char s_toast[96] = "";
static u64 s_toast_until = 0;

static void set_toast(const char *msg) {
	snprintf(s_toast, sizeof(s_toast), "%s", msg ? msg : "");
	s_toast_until = osGetTime() + 2500;
}

static bool is_marked(const char *bvid) {
	for (int i = 0; i < s_nmarked; i++)
		if (!strcmp(s_marked[i], bvid)) return true;
	return false;
}
static void mark_clear(void) { s_nmarked = 0; }
static void mark_add(const char *bvid) {
	if (is_marked(bvid) || s_nmarked >= CP_MAX) return;
	snprintf(s_marked[s_nmarked++], sizeof(s_marked[0]), "%s", bvid);
}
static void mark_remove(const char *bvid) {
	for (int i = 0; i < s_nmarked; i++) {
		if (!strcmp(s_marked[i], bvid)) {
			memmove(s_marked[i], s_marked[i + 1],
			        (size_t)(s_nmarked - i - 1) * sizeof(s_marked[0]));
			s_nmarked--;
			return;
		}
	}
}
static void mark_toggle(const char *bvid) {
	if (is_marked(bvid)) mark_remove(bvid);
	else mark_add(bvid);
}

static void build_thumbs(void) {
	int n = cache_count();
	if (n > CP_MAX) n = CP_MAX;
	for (int i = 0; i < n; i++) {
		const CacheItem *it = cache_get(i);
		BiliVideo *v = &s_thumbs[i];
		memset(v, 0, sizeof(*v));
		v->views = -1;
		if (it) {
			snprintf(v->bvid, sizeof(v->bvid), "%s", it->bvid);
			snprintf(v->title, sizeof(v->title), "%s", it->title);
			snprintf(v->author, sizeof(v->author), "%s", it->up_name);
			snprintf(v->pic, sizeof(v->pic), "%s", it->pic);
			v->duration = it->duration;
		}
	}
	s_thumbs_n = n;
	if (n > 0) thumb_start(s_thumbs, n);
	else thumb_stop();
}

static void fmt_speed(u32 bps, char *out, size_t n) {
	if (bps >= 1024u * 1024u)
		snprintf(out, n, "%.1f mb/s", (double)bps / (1024.0 * 1024.0));
	else if (bps >= 1024u)
		snprintf(out, n, "%.1f kb/s", (double)bps / 1024.0);
	else
		snprintf(out, n, "%lu b/s", (unsigned long)bps);
}

static void clamp_scroll(void) {
	int n = cache_count();
	float maxs = (float)n * CP_ROW_H - 240.0f;
	if (maxs < 0) maxs = 0;
	if (s_scroll_t < 0) s_scroll_t = 0;
	if (s_scroll_t > maxs) s_scroll_t = maxs;
}

static void ensure_sel_visible(void) {
	float y = (float)s_sel * CP_ROW_H;
	if (y < s_scroll_t) s_scroll_t = y;
	else if (y + CP_ROW_H > s_scroll_t + 240.0f)
		s_scroll_t = y + CP_ROW_H - 240.0f;
	clamp_scroll();
}

static void draw_cache_top(void) {
	ui_begin();
	thumb_new_frame(1);
	int n = cache_count();
	ui_clip(0, 0, 400, 240);
	if (n == 0) {
		ui_text(140, 112, UI_SHARP, UI_COL_DIM, "暂无缓存");
	}
	for (int i = 0; i < n; i++) {
		float y = (float)i * CP_ROW_H - s_scroll;
		if (y > 240.0f || y + CP_ROW_H < 0.0f) continue;
		const CacheItem *it = cache_get(i);
		if (!it) continue;
		if (i == s_sel)
			ui_rect_z(0, y, 0.15f, 400, CP_ROW_H - 4, UI_COL_SEL);
		if (s_sel_mode && is_marked(it->bvid))
			ui_rect_z(392, y, 0.30f, 8, CP_ROW_H - 4,
			          C2D_Color32(0x3B, 0x82, 0xF6, 0xFF));
		const C2D_Image *im = thumb_get(i);
		if (im) {
			C2D_DrawImageAt(*im, 6, y + 2, 0.2f, NULL, 1.0f, 1.0f);
		} else {
			ui_rect_z(6, y + 2, 0.18f, THUMB_W, THUMB_H,
			          C2D_Color32(0x30, 0x30, 0x3C, 0xFF));
			ui_text(6 + 38, y + 24, 0.45f, UI_COL_DIM, "…");
		}
		ui_text_clipped(110, y + 2, UI_SHARP,
		                i == s_sel ? UI_COL_WHITE : UI_COL_TEXT,
		                it->title, 280);
		char meta[160];
		if (it->duration > 0)
			snprintf(meta, sizeof(meta), "%s  %d:%02d",
			         it->up_name, it->duration / 60, it->duration % 60);
		else
			snprintf(meta, sizeof(meta), "%s", it->up_name);
		ui_text_clipped(110, y + 24, UI_SHARP, UI_COL_DIM, meta, 280);

		if (it->state != 3) {
			if (it->state == 4) {
				ui_text(300, y + 44, UI_SHARP, UI_COL_ACCENT, "缓存失败");
			} else {
				char sp[32];
				fmt_speed(it->speed, sp, sizeof(sp));
				float sw = ui_text_width(sp, UI_SHARP);
				ui_text(394 - sw, y + 44, UI_SHARP, UI_COL_WHITE, sp);
				float ratio = 0.0f;
				if (it->total > 0)
					ratio = (float)it->done / (float)it->total;
				if (ratio < 0) ratio = 0;
				if (ratio > 1) ratio = 1;
				ui_rect(6, y + 62, 388, 4, C2D_Color32(0x30, 0x30, 0x3C, 0xFF));
				ui_rect(6, y + 62, 388 * ratio, 4, UI_COL_ACCENT);
			}
		}
	}
	ui_unclip();

	float maxs = (float)n * CP_ROW_H - 240.0f;
	if (maxs > 0) {
		float bh = 240.0f * 240.0f / ((float)n * CP_ROW_H);
		if (bh < 16.0f) bh = 16.0f;
		ui_rect(396, (240.0f - bh) * (s_scroll / maxs), 3, bh,
		        UI_COL_ACCENT);
	}
}

static void draw_cache_bottom(void) {
	ui_begin_bottom();
	int n = cache_count();
	ui_text(10, 8, UI_SHARP, UI_COL_WHITE, "缓存队列");
	char line[128];
	snprintf(line, sizeof(line), "共 %d 个缓存", n);
	ui_text(10, 32, UI_SHARP, UI_COL_DIM, line);
	if (s_sel_mode) {
		snprintf(line, sizeof(line), "选择模式: 已选 %d 个", s_nmarked);
		ui_text(10, 56, UI_SHARP, UI_COL_ACCENT, line);
	}

	snprintf(line, sizeof(line), "%s 选择  %s 删除",
	         keymap_label(KM_SELECT), keymap_label(KM_DELETE));
	ui_text_clipped(10, 96, UI_SHARP, UI_COL_DIM, line, 300);
	snprintf(line, sizeof(line), "%s 播放  %s 返回",
	         keymap_label(KM_PLAY), keymap_label(KM_BACK));
	ui_text_clipped(10, 120, UI_SHARP, UI_COL_DIM, line, 300);
	snprintf(line, sizeof(line), "%s/%s 选择视频  摇杆滚动",
	         keymap_label(KM_UP), keymap_label(KM_DOWN));
	ui_text_clipped(10, 144, UI_SHARP, UI_COL_DIM, line, 300);

	if (s_toast[0] && osGetTime() < s_toast_until) {
		float tw = ui_text_width(s_toast, UI_SHARP);
		if (tw > 280.0f) tw = 280.0f;
		float bx = 160.0f - tw / 2.0f;
		ui_rect_z(bx - 10, 186, 0.6f, tw + 20, 28,
		          C2D_Color32(0, 0, 0, 0xD0));
		ui_text_clipped_z(bx, 190, 0.7f, UI_SHARP, UI_COL_WHITE,
		                  s_toast, 280.0f);
	}
}

static void draw_confirm(int n) {
	ui_begin();
	ui_rect_z(0, 0, 0.8f, 400, 240, C2D_Color32(0, 0, 0, 0xC0));
	char msg[96];
	snprintf(msg, sizeof(msg), "确认删除 %d 个缓存视频?", n);
	float tw = ui_text_width(msg, UI_SHARP);
	ui_text_z(200 - tw / 2, 96, 0.85f, UI_SHARP, UI_COL_WHITE, msg);
	char hint[64];
	snprintf(hint, sizeof(hint), "%s 是    %s 否",
	         keymap_label(KM_PLAY), keymap_label(KM_BACK));
	tw = ui_text_width(hint, UI_SHARP);
	ui_text_z(200 - tw / 2, 132, 0.85f, UI_SHARP, UI_COL_DIM, hint);
	ui_begin_bottom();
	ui_text_clipped(10, 100, UI_SHARP, UI_COL_DIM, msg, 300);
	ui_text_clipped(10, 130, UI_SHARP, UI_COL_DIM, hint, 300);
}

int cache_page_open(CacheItem *picked) {
	s_sel = 0;
	s_scroll = s_scroll_t = 0.0f;
	s_sel_mode = false;
	mark_clear();
	s_toast[0] = 0;
	build_thumbs();

	static u64 hold_t0 = 0, last_step = 0;
	bool confirming = false;
	int confirm_n = 0;
	while (aptMainLoop()) {
		hidScanInput();
		u32 kDown = hidKeysDown();
		u32 kHeld = hidKeysHeld();
		int n = cache_count();

		if (confirming) {
			if (keymap_pressed(KM_PLAY, kDown, kHeld)) {
				int del = 0;
				for (int i = 0; i < s_nmarked; i++)
					if (cache_delete(s_marked[i]) == 0) del++;
				mark_clear();
				s_sel_mode = false;
				s_sel = 0;
				s_scroll = s_scroll_t = 0.0f;
				build_thumbs();
				char m[64];
				snprintf(m, sizeof(m), "已删除 %d 个缓存", del);
				set_toast(m);
				confirming = false;
			} else if (keymap_pressed(KM_BACK, kDown, kHeld)) {
				confirming = false;
			}
			draw_confirm(confirm_n);
			ui_end();
			continue;
		}

		if (keymap_pressed(KM_BACK, kDown, kHeld)) {
			thumb_stop();
			return 0;
		}

		u64 now = osGetTime();
		int move = 0;
		if (keymap_pressed(KM_UP, kDown, kHeld)) {
			move = -1; hold_t0 = last_step = now;
		} else if (keymap_pressed(KM_DOWN, kDown, kHeld)) {
			move = 1; hold_t0 = last_step = now;
		} else if (now - hold_t0 > 300 && now - last_step > 90) {
			if (keymap_held(KM_DOWN, kHeld)) { move = 1; last_step = now; }
			else if (keymap_held(KM_UP, kHeld)) { move = -1; last_step = now; }
		}
		if (move && n > 0) {
			s_sel += move;
			if (s_sel < 0) s_sel = 0;
			if (s_sel >= n) s_sel = n - 1;
			ensure_sel_visible();
		}

		if (keymap_pressed(KM_SELECT, kDown, kHeld)) {
			if (!s_sel_mode) {
				s_sel_mode = true;
				const CacheItem *it = cache_get(s_sel);
				if (it) mark_add(it->bvid);
			} else {
				s_sel_mode = false;
				mark_clear();
			}
		}

		if (keymap_pressed(KM_DELETE, kDown, kHeld) && s_sel_mode) {
			if (s_nmarked > 0) {
				confirming = true;
				confirm_n = s_nmarked;
			} else {
				set_toast("未选择视频");
			}
		}

		if (keymap_pressed(KM_PLAY, kDown, kHeld) && n > 0) {
			const CacheItem *it = cache_get(s_sel);
			if (it) {
				if (s_sel_mode) {
					mark_toggle(it->bvid);
				} else if (it->state == 3) {
					if (picked) memcpy(picked, (const void *)it, sizeof(*picked));
					thumb_stop();
					return 1;
				} else if (it->state == 4) {
					set_toast("缓存失败");
				} else {
					set_toast("请等待缓存完毕");
				}
			}
		}

		circlePosition cp;
		hidCircleRead(&cp);
		if (cp.dy > 24 || cp.dy < -24)
			s_scroll_t -= (float)cp.dy * 0.055f;
		clamp_scroll();
		s_scroll += (s_scroll_t - s_scroll) * 0.35f;
		if (s_scroll - s_scroll_t < 0.5f && s_scroll_t - s_scroll < 0.5f)
			s_scroll = s_scroll_t;

		draw_cache_top();
		draw_cache_bottom();
		ui_end();
		if (net_is_shutting_down() || aptShouldClose()) break;
	}
	thumb_stop();
	return 0;
}
