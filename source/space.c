#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "space.h"
#include "bili.h"
#include "net.h"
#include "thumb.h"
#include "ui.h"
#include "keymap.h"
#include "thread_util.h"

#define SP_VID_MAX 20
#define SP_MP_MAX  3
#define SP_COMB_MAX (SP_MP_MAX + SP_VID_MAX)
#define SP_HDR_H 24.0f
#define SP_ROW_H 66.0f
#define SP_CARD_MIN_H 82.0f
#define SP_CARD_GAP   6.0f
#define SP_CARD_W     304.0f
#define SP_CARD_LINE_H 18.0f
#define SP_CARD_MAX_LINES 14

static char s_toast[96] = "";
static u64 s_toast_until = 0;

static void set_toast(const char *msg) {
	snprintf(s_toast, sizeof(s_toast), "%s", msg ? msg : "");
	s_toast_until = osGetTime() + 2500;
}

static int64_t s_mid = 0;
static char s_name_hint[64] = "";
static BiliUserInfo s_user;
static BiliVideo s_mp[SP_MP_MAX];
static int s_nmp = 0;
static BiliVideo s_vid[SP_VID_MAX];
static int s_nvid = 0;
static BiliVideo s_comb[SP_COMB_MAX];
static int s_ncomb = 0;
static int s_page = 1;
static int s_total = 0;
static bool s_has_more = false;
static bool s_loaded = false;
static int s_sel = -1;
static float s_scroll = 0.0f, s_scroll_t = 0.0f;
static char s_err[128] = "";
static int s_req_page = 1;
static char s_card_lines[SP_CARD_MAX_LINES][256];
static int s_card_nlines = 0;
static float s_card_h = SP_CARD_MIN_H;
static float s_card_line_h = SP_CARD_LINE_H;

static volatile int s_job_done = 0;
static volatile int s_job_ret = -1;

/* ---------- 数字格式化 ---------- */
static void fmt_i64(int64_t v, char *out, size_t n) {
	char tmp[24];
	int i = 0, o = 0;
	uint64_t u = (v < 0) ? (uint64_t)(-v) : (uint64_t)v;
	do { tmp[i++] = (char)('0' + (u % 10)); u /= 10; } while (u);
	if (v < 0) out[o++] = '-';
	while (i && (size_t)o + 1 < n) out[o++] = tmp[--i];
	out[o] = 0;
}

static void fmt_count(int64_t v, char *out, size_t n) {
	if (v < 0) { snprintf(out, n, "-"); return; }
	if (v >= 100000000)
		snprintf(out, n, "%ld.%ld亿", (long)(v / 100000000),
		         (long)((v % 100000000) / 10000000));
	else if (v >= 10000)
		snprintf(out, n, "%ld.%ld万", (long)(v / 10000),
		         (long)((v % 10000) / 1000));
	else
		fmt_i64(v, out, n);
}

static void fmt_meta(const BiliVideo *v, char *out, size_t n) {
	char views[32] = "-";
	if (v->views >= 0) fmt_count(v->views, views, sizeof(views));
	char dur[24] = "";
	if (v->duration > 0)
		snprintf(dur, sizeof(dur), "  %d:%02d", v->duration / 60,
		         v->duration % 60);
	snprintf(out, n, "%s  %s播放%s", v->author, views, dur);
}

/* ---------- 布局 ---------- */
static float mp_header_y(void) { return s_card_h + SP_CARD_GAP; }
static float mp_row_y(int i) { return mp_header_y() + SP_HDR_H + i * SP_ROW_H; }
static float vid_header_y(void) {
	return mp_header_y() + SP_HDR_H +
	       (s_nmp > 0 ? s_nmp * SP_ROW_H : 30.0f);
}
static float vid_row_y(int i) { return vid_header_y() + SP_HDR_H + i * SP_ROW_H; }
static float total_h(void) {
	return vid_header_y() + SP_HDR_H +
	       (s_nvid > 0 ? s_nvid * SP_ROW_H : 30.0f);
}
static float comb_y(int idx) {
	return (idx < s_nmp) ? mp_row_y(idx) : vid_row_y(idx - s_nmp);
}

static void clamp_scroll(void) {
	float maxs = total_h() - 240.0f;
	if (maxs < 0) maxs = 0;
	if (s_scroll_t < 0) s_scroll_t = 0;
	if (s_scroll_t > maxs) s_scroll_t = maxs;
}

static float sel_y(int sel) {
	return (sel <= 0) ? 0.0f : comb_y(sel - 1);
}

static void ensure_sel_visible(void) {
	if (s_sel < 0 || s_sel > s_ncomb) return;
	if (s_sel == 0) {
		if (s_scroll_t > 0.0f) s_scroll_t = 0.0f;
		return;
	}
	float y = sel_y(s_sel);
	if (y < s_scroll_t) s_scroll_t = y;
	else if (y + SP_ROW_H > s_scroll_t + 240.0f)
		s_scroll_t = y + SP_ROW_H - 240.0f;
	clamp_scroll();
}

/* ---------- 后台加载 ---------- */
static void space_job_thread(void *arg) {
	int kind = (int)(intptr_t)arg;
	if (kind == 0) {
		int r = bili_space_info(s_mid, &s_user);
		int nmp = 0;
		bili_space_masterpiece(s_mid, s_mp, SP_MP_MAX, &nmp);
		s_nmp = nmp;
		for (int i = 0; i < s_nmp; i++) {
			if (!s_mp[i].mid) s_mp[i].mid = s_mid;
			if (!s_mp[i].author[0])
				snprintf(s_mp[i].author, sizeof(s_mp[i].author), "%s",
				         s_user.name[0] ? s_user.name : s_name_hint);
		}
		if (!s_user.name[0] && s_name_hint[0])
			snprintf(s_user.name, sizeof(s_user.name), "%s", s_name_hint);
		if (s_user.face[0]) thumb_avatar_prepare(s_user.face);
		s_job_ret = r;
	} else {
		int cnt = 0, total = 0;
		int r = bili_space_videos(s_mid, s_req_page, s_vid, SP_VID_MAX,
		                          &cnt, &total);
		if (r == 0) {
			s_nvid = cnt;
			s_total = total;
		}
		s_job_ret = r;
	}
	__dmb();
	s_job_done = 1;
}

static void draw_loading(const char *msg) {
	ui_begin();
	float tw = ui_text_width(msg, UI_SHARP);
	ui_text(200.0f - tw / 2.0f, 112, UI_SHARP, UI_COL_TEXT, msg);
	ui_begin_bottom();
	ui_text_clipped(10, 110, UI_SHARP, UI_COL_DIM, msg, 300);
	ui_end();
}

static int run_job(int kind, const char *msg) {
	s_job_done = 0;
	s_job_ret = -1;
	Thread th = NULL;
	static const int cores[] = { 2, 3, -2 };
	for (int i = 0; i < 3 && !th; i++)
		th = threadCreate(space_job_thread, (void *)(intptr_t)kind,
		                  128 * 1024, 0x31, cores[i], false);
	if (!th) {
		space_job_thread((void *)(intptr_t)kind);
		return s_job_ret;
	}
	static const char *dots[4] = { "", ".", "..", "..." };
	while (!s_job_done && aptMainLoop()) {
		char m[96];
		snprintf(m, sizeof(m), "%s%s", msg,
		         dots[(osGetTime() / 300) % 4]);
		draw_loading(m);
		if (net_is_shutting_down() || aptShouldClose()) break;
	}
	thread_reap(&th, 15000000000ULL, "space job");
	return s_job_ret;
}

static void rebuild_comb(void) {
	s_ncomb = 0;
	for (int i = 0; i < s_nmp && s_ncomb < SP_COMB_MAX; i++)
		s_comb[s_ncomb++] = s_mp[i];
	for (int i = 0; i < s_nvid && s_ncomb < SP_COMB_MAX; i++)
		s_comb[s_ncomb++] = s_vid[i];
	for (int i = 0; i < s_ncomb; i++) {
		if (!s_comb[i].mid) s_comb[i].mid = s_mid;
		if (!s_comb[i].author[0])
			snprintf(s_comb[i].author, sizeof(s_comb[i].author), "%s",
			         s_user.name[0] ? s_user.name : s_name_hint);
	}
}

static bool load_page(int page, bool jump_to_videos) {
	s_req_page = page;
	int r = run_job(1, page == 1 ? "加载视频" : "加载中");
	if (r != 0) {
		snprintf(s_err, sizeof(s_err), "视频加载失败:%s", bili_last_error());
		/* 即使投稿视频接口失败,代表作仍要重建组合列表并启动封面加载;
		 * 否则 s_ncomb 为 0,上下键无法选中代表作,缩略图也会残留旧槽位 */
		rebuild_comb();
		if (s_ncomb > 0) thumb_start(s_comb, s_ncomb);
		else thumb_stop();
		if (jump_to_videos) {
			s_sel = (s_nvid > 0) ? (1 + s_nmp) : (s_ncomb > 0 ? 1 : 0);
			s_scroll_t = (s_nvid > 0) ? vid_header_y() : 0;
			clamp_scroll();
			s_scroll = s_scroll_t;
		} else if (s_sel < 0) {
			s_sel = 0;
			s_scroll_t = 0;
			clamp_scroll();
			s_scroll = s_scroll_t;
		}
		return false;
	}
	s_page = page;
	s_has_more = (s_total > 0) ? (page * SP_VID_MAX < s_total)
	                           : (s_nvid >= SP_VID_MAX);
	s_err[0] = 0;
	rebuild_comb();
	if (s_ncomb > 0) thumb_start(s_comb, s_ncomb);
	else thumb_stop();
	if (jump_to_videos) {
		s_sel = (s_nvid > 0) ? (1 + s_nmp) : (s_ncomb > 0 ? 1 : 0);
		s_scroll_t = vid_header_y();
	} else if (s_sel < 0) {
		s_sel = 0;
		s_scroll_t = 0;
	}
	clamp_scroll();
	s_scroll = s_scroll_t;
	return true;
}

/* ---------- 绘制 ---------- */
static int utf8_char_len(unsigned char c) {
	if (c < 0x80) return 1;
	if ((c & 0xE0) == 0xC0) return 2;
	if ((c & 0xF0) == 0xE0) return 3;
	if ((c & 0xF8) == 0xF0) return 4;
	return 1;
}

static void wrap_card_line(const char *text, int *line_idx) {
	const char *p = text;
	while (*p && *line_idx < SP_CARD_MAX_LINES) {
		while (*p == '\n' || *p == '\r') p++;
		if (!*p) break;
		char buf[256];
		size_t len = 0;
		while (*p && *p != '\n' && *p != '\r') {
			int cl = utf8_char_len((unsigned char)*p);
			if (len + (size_t)cl >= sizeof(buf)) break;
			memcpy(buf + len, p, (size_t)cl);
			buf[len + (size_t)cl] = 0;
			if (ui_text_width(buf, UI_SHARP) > SP_CARD_W && len > 0) {
				buf[len] = 0;
				break;
			}
			len += (size_t)cl;
			p += cl;
		}
		if (*p == '\n' || *p == '\r') p++;
		while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '\t'))
			buf[--len] = 0;
		if (len == 0) continue;
		snprintf(s_card_lines[*line_idx], sizeof(s_card_lines[0]), "%s", buf);
		(*line_idx)++;
	}
}

static void compute_card_layout(void) {
	s_card_nlines = 0;
	char line[320];
	if (s_user.birthday[0]) {
		snprintf(line, sizeof(line), "生日: %s", s_user.birthday);
		wrap_card_line(line, &s_card_nlines);
	}
	if (s_user.official[0]) {
		snprintf(line, sizeof(line), "认证: %s", s_user.official);
		wrap_card_line(line, &s_card_nlines);
	}
	if (s_user.sign[0]) {
		snprintf(line, sizeof(line), "签名: %s", s_user.sign);
		wrap_card_line(line, &s_card_nlines);
	}
	float th = ui_text_height(UI_SHARP);
	s_card_line_h = (th > 14.0f ? th : 14.0f) + 3.0f;
	float h = 46.0f + s_card_nlines * s_card_line_h + 8.0f;
	s_card_h = h > SP_CARD_MIN_H ? h : SP_CARD_MIN_H;
	clamp_scroll();
}

static void draw_video_row(const BiliVideo *v, int comb_idx, float y, bool sel) {
	if (y > 240.0f || y + SP_ROW_H < 0.0f) return;
	if (sel) {
		ui_rect_z(0, y, 0.15f, 400, SP_ROW_H - 4, UI_COL_SEL);
		ui_rect_z(0, y, 0.19f, 4, SP_ROW_H - 4, UI_COL_ACCENT);
	}
	const C2D_Image *im = thumb_get(comb_idx);
	if (im) {
		C2D_DrawImageAt(*im, 6, y + 2, 0.2f, NULL, 1.0f, 1.0f);
	} else {
		ui_rect_z(6, y + 2, 0.18f, THUMB_W, THUMB_H,
		          C2D_Color32(0x30, 0x30, 0x3C, 0xFF));
		ui_text(6 + 38, y + 24, 0.45f, UI_COL_DIM, "…");
	}
	ui_text_clipped(110, y + 2, UI_SHARP,
	                sel ? UI_COL_WHITE : UI_COL_TEXT, v->title, 286);
	char meta[160];
	fmt_meta(v, meta, sizeof(meta));
	ui_text_clipped(110, y + 42, UI_SHARP, UI_COL_DIM, meta, 286);
}

static void draw_space_card(float y0) {
	if (y0 > 240.0f || y0 + s_card_h < 0.0f) return;
	bool sel = (s_sel == 0);
	ui_rect_z(6, y0, 0.2f, 388, s_card_h,
	          sel ? UI_COL_SEL : C2D_Color32(0x22, 0x22, 0x2C, 0xFF));
	ui_rect_z(6, y0, 0.25f, 388, 2, UI_COL_ACCENT);

	const C2D_Image *av = thumb_avatar_get();
	if (av) {
		C2D_DrawImageAt(*av, 10, y0 + 10, 0.3f, NULL, 1.0f, 1.0f);
	} else {
		ui_rect_z(10, y0 + 10, 0.28f, 64, 64, UI_COL_SEL);
		ui_text_z(32, y0 + 32, 0.4f, UI_SHARP, UI_COL_DIM, "头像");
	}

	ui_text_clipped_z(80, y0 + 6, 0.4f, UI_SHARP, UI_COL_WHITE,
	                  s_user.name[0] ? s_user.name : "未知UP主", 304);

	char line[160], idbuf[32];
	fmt_i64(s_user.mid, idbuf, sizeof(idbuf));
	snprintf(line, sizeof(line), "UID: %s  Lv.%d", idbuf, s_user.level);
	ui_text_clipped_z(80, y0 + 24, 0.4f, UI_SHARP, UI_COL_DIM, line, 304);

	for (int i = 0; i < s_card_nlines; i++)
		ui_text_clipped_z(80, y0 + 46 + i * s_card_line_h, 0.4f, UI_SHARP,
		                  UI_COL_DIM, s_card_lines[i], 304);
}

static void draw_space_top(void) {
	ui_begin();
	thumb_new_frame(1);
	ui_clip(0, 0, 400, 240);
	float base = -s_scroll;
	draw_space_card(base);

	float hy = base + mp_header_y();
	if (hy < 240.0f && hy + SP_HDR_H > 0.0f)
		ui_text(8, hy + 4, UI_SHARP, UI_COL_ACCENT, "代表作");
	if (s_nmp == 0) {
		float y = base + mp_header_y() + SP_HDR_H;
		if (y < 240.0f && y + 30.0f > 0.0f)
			ui_text(8, y + 4, UI_SHARP, UI_COL_DIM, "暂无代表作");
	} else {
		for (int i = 0; i < s_nmp; i++)
			draw_video_row(&s_mp[i], i, base + mp_row_y(i), s_sel == i + 1);
	}

	float vy = base + vid_header_y();
	if (vy < 240.0f && vy + SP_HDR_H > 0.0f)
		ui_text(8, vy + 4, UI_SHARP, UI_COL_ACCENT, "视频");
	if (s_nvid == 0) {
		float y = base + vid_header_y() + SP_HDR_H;
		if (y < 240.0f && y + 30.0f > 0.0f)
			ui_text(8, y + 4, UI_SHARP, UI_COL_DIM, "暂无视频");
	} else {
		for (int i = 0; i < s_nvid; i++)
			draw_video_row(&s_vid[i], s_nmp + i,
			               base + vid_row_y(i), s_sel == s_nmp + 1 + i);
	}
	ui_unclip();
}

static bool draw_follow_button(bool followed, bool touched, float tx, float ty) {
	const float x = 10.0f, y = 164.0f, w = 145.0f, h = 38.0f;
	bool hit = touched && tx >= x && tx < x + w && ty >= y && ty < y + h;
	uint32_t bg = followed ? C2D_Color32(0x88, 0x88, 0x90, 0xFF)
	                       : UI_COL_ACCENT;
	uint32_t fg = followed ? UI_COL_BLACK : UI_COL_WHITE;
	ui_rect(x, y, w, h, bg);
	if (hit) {
		ui_rect(x, y, w, 2, UI_COL_WHITE);
		ui_rect(x, y + h - 2, w, 2, UI_COL_WHITE);
		ui_rect(x, y, 2, h, UI_COL_WHITE);
		ui_rect(x + w - 2, y, 2, h, UI_COL_WHITE);
	}
	ui_rect(x, y + h - 2, w, 2, C2D_Color32(0, 0, 0, 0x60));
	const char *label = followed ? "取消关注" : "关注";
	float tw = ui_text_width(label, UI_SHARP);
	float th = ui_text_height(UI_SHARP);
	ui_text(x + (w - tw) / 2.0f, y + (h - th) / 2.0f, UI_SHARP, fg, label);
	return hit;
}

static void draw_space_bottom(bool touched, float tx, float ty,
                              int *want_follow, int *want_back) {
	ui_begin_bottom();
	char line[160], a[32], b[32];

	fmt_count(s_user.following, a, sizeof(a));
	fmt_count(s_user.follower, b, sizeof(b));
	snprintf(line, sizeof(line), "关注数: %s   粉丝数: %s", a, b);
	ui_text_clipped(8, 18, UI_SHARP, UI_COL_TEXT, line, 304);

	fmt_count(s_user.views, a, sizeof(a));
	fmt_count(s_user.likes, b, sizeof(b));
	snprintf(line, sizeof(line), "播放数: %s   获赞数: %s", a, b);
	ui_text_clipped(8, 44, UI_SHARP, UI_COL_TEXT, line, 304);

	if (s_err[0]) {
		ui_text_clipped(8, 78, UI_SHARP, UI_COL_ACCENT, s_err, 304);
	} else {
		if (s_total > 0)
			snprintf(line, sizeof(line), "视频 第 %d 页 / 共 %d 个",
			         s_page, s_total);
		else
			snprintf(line, sizeof(line), "视频 第 %d 页", s_page);
		ui_text_clipped(8, 78, UI_SHARP, UI_COL_DIM, line, 304);
	}

	if (s_toast[0] && osGetTime() < s_toast_until) {
		float tw = ui_text_width(s_toast, UI_SHARP);
		if (tw > 280.0f) tw = 280.0f;
		float bx = 160.0f - tw / 2.0f;
		ui_rect_z(bx - 10, 108, 0.6f, tw + 20, 28,
		          C2D_Color32(0, 0, 0, 0xD0));
		ui_text_clipped_z(bx, 112, 0.7f, UI_SHARP, UI_COL_WHITE,
		                  s_toast, 280.0f);
	}

	if (draw_follow_button(s_user.followed, touched, tx, ty))
		*want_follow = 1;
	if (ui_button(165, 164, 145, 38, "返回", UI_COL_SEL,
	              touched, tx, ty))
		*want_back = 1;

	char hint[96];
	snprintf(hint, sizeof(hint), "%s/%s翻页  %s/%s选择  %s播放",
	         keymap_label(KM_PREV), keymap_label(KM_NEXT),
	         keymap_label(KM_UP), keymap_label(KM_DOWN),
	         keymap_label(KM_PLAY));
	ui_text_clipped(8, 210, UI_SHARP, UI_COL_DIM, hint, 304);
}

/* ---------- 对外 ---------- */
void space_draw_busy(const char *msg) {
	draw_space_top();
	if (msg && msg[0]) {
		float tw = ui_text_width(msg, UI_SHARP);
		if (tw > 340.0f) tw = 340.0f;
		ui_rect_z(200.0f - tw / 2.0f - 12, 104, 0.75f, tw + 24, 32,
		          C2D_Color32(0, 0, 0, 0xD0));
		ui_text_clipped_z(200.0f - tw / 2.0f, 110, 0.85f, UI_SHARP,
		                  UI_COL_WHITE, msg, 340.0f);
	}
	int wf = 0, wb = 0;
	draw_space_bottom(false, 0, 0, &wf, &wb);
	ui_end();
}

int space_open(int64_t mid, const char *name_hint, BiliVideo *picked) {
	if (mid <= 0) return 0;
	bool new_mid = (mid != s_mid);
	if (new_mid) {
		s_mid = mid;
		thumb_avatar_reset();
		snprintf(s_name_hint, sizeof(s_name_hint), "%s",
		         name_hint ? name_hint : "");
		memset(&s_user, 0, sizeof(s_user));
		s_user.mid = mid;
		s_user.following = s_user.follower = -1;
		s_user.views = s_user.likes = -1;
		s_nmp = s_nvid = s_ncomb = 0;
		s_page = 1;
		s_total = 0;
		s_has_more = false;
		s_loaded = false;
		s_sel = -1;
		s_scroll = s_scroll_t = 0.0f;
		s_err[0] = 0;
		s_toast[0] = 0;
		s_toast_until = 0;
		s_card_nlines = 0;
		s_card_h = SP_CARD_MIN_H;
		s_card_line_h = SP_CARD_LINE_H;
	}

	if (!s_loaded) {
		int r = run_job(0, "加载个人空间");
		if (r != 0 && !s_user.name[0]) {
			if (s_name_hint[0])
				snprintf(s_user.name, sizeof(s_user.name), "%s", s_name_hint);
			snprintf(s_err, sizeof(s_err), "用户信息加载失败:%s",
			         bili_last_error());
		}
		compute_card_layout();
		s_loaded = true;
		load_page(1, false);
	} else if (s_ncomb > 0) {
		thumb_start(s_comb, s_ncomb);
	} else {
		thumb_stop();
	}

	static u64 hold_t0 = 0, last_step = 0;
	while (aptMainLoop()) {
		hidScanInput();
		u32 kDown = hidKeysDown();
		u32 kHeld = hidKeysHeld();
		touchPosition tp = { 0, 0 };
		bool touched = (kDown & KEY_TOUCH) != 0;
		if (touched) hidTouchRead(&tp);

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
		if (move) {
			int ns = s_sel + move;
			if (ns < 0) ns = 0;
			if (ns > s_ncomb) ns = s_ncomb;
			s_sel = ns;
			ensure_sel_visible();
		}

		if (keymap_pressed(KM_PLAY, kDown, kHeld) &&
		    s_sel > 0 && s_sel <= s_ncomb) {
			if (picked) *picked = s_comb[s_sel - 1];
			thumb_stop();
			return 1;
		}

		/* 左摇杆:像推荐页一样平滑滚动,不改变选中项 */
		circlePosition cp;
		hidCircleRead(&cp);
		if (cp.dy > 24 || cp.dy < -24)
			s_scroll_t -= (float)cp.dy * 0.055f;
		clamp_scroll();

		s_scroll += (s_scroll_t - s_scroll) * 0.35f;
		if (s_scroll - s_scroll_t < 0.5f && s_scroll_t - s_scroll < 0.5f)
			s_scroll = s_scroll_t;

		int want_follow = 0, want_back = 0;
		draw_space_top();
		draw_space_bottom(touched, tp.px, tp.py, &want_follow, &want_back);
		ui_end();

		if (want_back) { thumb_stop(); return 0; }
		if (want_follow) {
			if (!bili_logged_in()) {
				set_toast("请登录");
			} else {
				bool want = !s_user.followed;
				if (bili_follow(s_mid, want) == 0) {
					if (s_user.follower >= 0)
						s_user.follower += want ? 1 : -1;
					s_user.followed = want;
					set_toast(want ? "关注成功" : "已取消关注");
				} else {
					char msg[96];
					snprintf(msg, sizeof(msg), "操作失败:%s",
					         bili_last_error());
					set_toast(msg);
				}
			}
		}
		if (keymap_pressed(KM_PREV, kDown, kHeld) && s_page > 1)
			load_page(s_page - 1, true);
		else if (keymap_pressed(KM_NEXT, kDown, kHeld) && s_has_more)
			load_page(s_page + 1, true);
		if (net_is_shutting_down() || aptShouldClose()) break;
	}
	thumb_stop();
	return 0;
}
