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
static float mp_row_y(int i) { return SP_HDR_H + i * SP_ROW_H; }
static float vid_header_y(void) {
	return SP_HDR_H + (s_nmp > 0 ? s_nmp * SP_ROW_H : 30.0f);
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

static void ensure_sel_visible(void) {
	if (s_sel < 0 || s_sel >= s_ncomb) return;
	float y = comb_y(s_sel);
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
		s_sel = (s_nvid > 0) ? s_nmp : (s_ncomb > 0 ? 0 : -1);
		s_scroll_t = vid_header_y();
	} else if (s_sel < 0 && s_ncomb > 0) {
		s_sel = 0;
		s_scroll_t = 0;
	}
	clamp_scroll();
	s_scroll = s_scroll_t;
	return true;
}

/* ---------- 绘制 ---------- */
static void draw_video_row(const BiliVideo *v, int comb_idx, float y, bool sel) {
	if (y > 240.0f || y + SP_ROW_H < 0.0f) return;
	if (sel) ui_rect_z(0, y, 0.15f, 400, SP_ROW_H - 4, UI_COL_SEL);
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

static void draw_space_top(void) {
	ui_begin();
	thumb_new_frame(1);
	ui_clip(0, 0, 400, 240);

	float hy = -s_scroll;
	if (hy < 240.0f && hy + SP_HDR_H > 0.0f)
		ui_text(8, hy + 4, UI_SHARP, UI_COL_ACCENT, "代表作");
	if (s_nmp == 0) {
		float y = SP_HDR_H - s_scroll;
		if (y < 240.0f && y + 30.0f > 0.0f)
			ui_text(8, y + 4, UI_SHARP, UI_COL_DIM, "暂无代表作");
	} else {
		for (int i = 0; i < s_nmp; i++) {
			float y = mp_row_y(i) - s_scroll;
			draw_video_row(&s_mp[i], i, y, s_sel == i);
		}
	}

	float vy = vid_header_y() - s_scroll;
	if (vy < 240.0f && vy + SP_HDR_H > 0.0f)
		ui_text(8, vy + 4, UI_SHARP, UI_COL_ACCENT, "视频");
	if (s_nvid == 0) {
		float y = vid_header_y() + SP_HDR_H - s_scroll;
		if (y < 240.0f && y + 30.0f > 0.0f)
			ui_text(8, y + 4, UI_SHARP, UI_COL_DIM, "暂无视频");
	} else {
		for (int i = 0; i < s_nvid; i++) {
			float y = vid_row_y(i) - s_scroll;
			draw_video_row(&s_vid[i], s_nmp + i, y,
			               s_sel == s_nmp + i);
		}
	}
	ui_unclip();
}

static void draw_space_bottom(bool touched, float tx, float ty,
                              int *want_prev, int *want_next, int *want_back) {
	ui_begin_bottom();
	const C2D_Image *av = thumb_avatar_get();
	if (av) {
		C2D_DrawImageAt(*av, 8, 8, 0.2f, NULL, 1.0f, 1.0f);
	} else {
		ui_rect(8, 8, 64, 64, UI_COL_SEL);
		ui_text(30, 30, UI_SHARP, UI_COL_DIM, "头像");
	}

	ui_text_clipped(80, 6, UI_SHARP, UI_COL_WHITE,
	                s_user.name[0] ? s_user.name : "未知UP主", 232);

	char line[160], a[32], b[32], idbuf[32];
	fmt_i64(s_user.mid, idbuf, sizeof(idbuf));
	snprintf(line, sizeof(line), "UID: %s  Lv.%d", idbuf, s_user.level);
	ui_text_clipped(80, 24, UI_SHARP, UI_COL_DIM, line, 232);

	snprintf(line, sizeof(line), "生日: %s",
	         s_user.birthday[0] ? s_user.birthday : "未公开");
	ui_text_clipped(80, 42, UI_SHARP, UI_COL_DIM, line, 232);

	fmt_count(s_user.following, a, sizeof(a));
	fmt_count(s_user.follower, b, sizeof(b));
	snprintf(line, sizeof(line), "关注: %s   粉丝: %s", a, b);
	ui_text_clipped(80, 60, UI_SHARP, UI_COL_TEXT, line, 232);

	fmt_count(s_user.views, a, sizeof(a));
	fmt_count(s_user.likes, b, sizeof(b));
	snprintf(line, sizeof(line), "播放: %s   获赞: %s", a, b);
	ui_text_clipped(80, 78, UI_SHARP, UI_COL_TEXT, line, 232);

	if (s_user.official[0]) {
		snprintf(line, sizeof(line), "认证: %s", s_user.official);
		ui_text_clipped(8, 98, UI_SHARP, UI_COL_ACCENT, line, 304);
	}
	if (s_user.sign[0]) {
		snprintf(line, sizeof(line), "签名: %s", s_user.sign);
		ui_text_clipped(8, 116, UI_SHARP, UI_COL_DIM, line, 304);
	}

	if (s_err[0]) {
		ui_text_clipped(8, 138, UI_SHARP, UI_COL_ACCENT, s_err, 304);
	} else {
		if (s_total > 0)
			snprintf(line, sizeof(line), "视频 第 %d 页 / 共 %d 个",
			         s_page, s_total);
		else
			snprintf(line, sizeof(line), "视频 第 %d 页", s_page);
		ui_text_clipped(8, 138, UI_SHARP, UI_COL_DIM, line, 304);
	}

	if (ui_button(10, 164, 96, 38, "上一页", UI_COL_SEL,
	              touched, tx, ty) && s_page > 1)
		*want_prev = 1;
	if (ui_button(112, 164, 96, 38, "下一页", UI_COL_SEL,
	              touched, tx, ty) && s_has_more)
		*want_next = 1;
	if (ui_button(214, 164, 96, 38, "返回", UI_COL_SEL,
	              touched, tx, ty))
		*want_back = 1;

	char hint[96];
	snprintf(hint, sizeof(hint), "%s/%s选择  %s播放  %s返回",
	         keymap_label(KM_UP), keymap_label(KM_DOWN),
	         keymap_label(KM_PLAY), keymap_label(KM_BACK));
	ui_text_clipped(8, 214, UI_SHARP, UI_COL_DIM, hint, 304);
}

/* ---------- 对外 ---------- */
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
	}

	if (!s_loaded) {
		int r = run_job(0, "加载个人空间");
		if (r != 0 && !s_user.name[0]) {
			if (s_name_hint[0])
				snprintf(s_user.name, sizeof(s_user.name), "%s", s_name_hint);
			snprintf(s_err, sizeof(s_err), "用户信息加载失败:%s",
			         bili_last_error());
		}
		s_loaded = true;
		load_page(1, false);
	} else if (s_ncomb > 0) {
		thumb_start(s_comb, s_ncomb);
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
		if (move && s_ncomb > 0) {
			int ns = s_sel + move;
			if (ns < 0) ns = 0;
			if (ns >= s_ncomb) ns = s_ncomb - 1;
			s_sel = ns;
			ensure_sel_visible();
		}

		if (keymap_pressed(KM_PLAY, kDown, kHeld) &&
		    s_sel >= 0 && s_sel < s_ncomb) {
			if (picked) *picked = s_comb[s_sel];
			thumb_stop();
			return 1;
		}

		s_scroll += (s_scroll_t - s_scroll) * 0.35f;
		if (s_scroll - s_scroll_t < 0.5f && s_scroll_t - s_scroll < 0.5f)
			s_scroll = s_scroll_t;

		int want_prev = 0, want_next = 0, want_back = 0;
		draw_space_top();
		draw_space_bottom(touched, tp.px, tp.py,
		                  &want_prev, &want_next, &want_back);
		ui_end();

		if (want_back) { thumb_stop(); return 0; }
		if (want_prev || (keymap_pressed(KM_PREV, kDown, kHeld) && s_page > 1)) {
			if (s_page > 1) load_page(s_page - 1, true);
		} else if (want_next || keymap_pressed(KM_NEXT, kDown, kHeld)) {
			if (s_has_more) load_page(s_page + 1, true);
		}
		if (net_is_shutting_down() || aptShouldClose()) break;
	}
	thumb_stop();
	return 0;
}
