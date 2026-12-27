#include <3ds.h>
#include <stdio.h>
#include <string.h>

#include "keymap.h"
#include "settings.h"

#define KEYMAP_ALLOWED (KEY_A | KEY_B | KEY_SELECT | KEY_START | \
                        KEY_RIGHT | KEY_LEFT | KEY_UP | KEY_DOWN | \
                        KEY_R | KEY_L | KEY_X | KEY_Y | KEY_ZL | KEY_ZR)

static const struct { u32 bit; const char *name; } KEY_TABLE[] = {
	{ KEY_A,      "A"      },
	{ KEY_B,      "B"      },
	{ KEY_X,      "X"      },
	{ KEY_Y,      "Y"      },
	{ KEY_L,      "L"      },
	{ KEY_R,      "R"      },
	{ KEY_ZL,     "ZL"     },
	{ KEY_ZR,     "ZR"     },
	{ KEY_SELECT, "SELECT" },
	{ KEY_START,  "START"  },
	{ KEY_UP,     "上"     },
	{ KEY_DOWN,   "下"     },
	{ KEY_LEFT,   "左"     },
	{ KEY_RIGHT,  "右"     },
};

static const char *const ACTION_NAMES[KM_COUNT] = {
	"上移选择", "下移选择", "播放/暂停", "返回/取消",
	"搜索", "登录/注销", "上一页", "下一页",
	"上一频道", "下一频道", "退出程序", "同步模式", "输入确认",
	"选择", "删除",
};

static const char *const SETTING_KEYS[KM_COUNT] = {
	"key_up", "key_down", "key_play", "key_back",
	"key_search", "key_login", "key_prev", "key_next",
	"key_ch_prev", "key_ch_next", "key_exit", "key_sync", "key_confirm",
	"key_select", "key_delete",
};

/* 每个动作默认绑定单个按键;组合键由用户自行录制 */
static const u32 DEFAULTS[KM_COUNT] = {
	KEY_UP, KEY_DOWN, KEY_A, KEY_B,
	KEY_Y, KEY_X, KEY_L, KEY_R,
	KEY_ZL, KEY_ZR, KEY_START, KEY_X, KEY_START,
	KEY_X, KEY_Y,
};

static u32 s_keys[KM_COUNT];
static char s_labels[KM_COUNT][64];

void keymap_format(u32 key, char *out, size_t n) {
	size_t pos = 0;
	if (!n) return;
	out[0] = 0;
	for (size_t i = 0; i < sizeof(KEY_TABLE) / sizeof(KEY_TABLE[0]); i++) {
		if (!(key & KEY_TABLE[i].bit)) continue;
		int w = snprintf(out + pos, n - pos, "%s%s",
		                 pos ? "+" : "", KEY_TABLE[i].name);
		if (w < 0 || (size_t)w >= n - pos) break;
		pos += (size_t)w;
	}
	if (!out[0]) snprintf(out, n, "?");
}

static void refresh_label(int action) {
	keymap_format(s_keys[action], s_labels[action], sizeof(s_labels[action]));
}

void keymap_init(void) {
	for (int i = 0; i < KM_COUNT; i++) {
		int v = settings_get(SETTING_KEYS[i], (int)DEFAULTS[i]);
		u32 k = (u32)v;
		if (!keymap_valid_combo(k)) k = DEFAULTS[i];
		s_keys[i] = k;
		refresh_label(i);
	}
}

u32 keymap_key(int action) {
	return (action >= 0 && action < KM_COUNT) ? s_keys[action] : 0;
}

const char *keymap_label(int action) {
	return (action >= 0 && action < KM_COUNT) ? s_labels[action] : "?";
}

const char *keymap_action_name(int action) {
	return (action >= 0 && action < KM_COUNT) ? ACTION_NAMES[action] : "?";
}

u32 keymap_allowed_mask(void) { return KEYMAP_ALLOWED; }

bool keymap_valid_combo(u32 key) {
	return key != 0 && (key & ~KEYMAP_ALLOWED) == 0;
}

bool keymap_pressed(int action, u32 kDown, u32 kHeld) {
	u32 m = keymap_key(action);
	return m != 0 && (kHeld & m) == m && (kDown & m) != 0;
}

bool keymap_held(int action, u32 kHeld) {
	u32 m = keymap_key(action);
	return m != 0 && (kHeld & m) == m;
}

void keymap_set(int action, u32 key) {
	if (action < 0 || action >= KM_COUNT || !keymap_valid_combo(key)) return;
	s_keys[action] = key;
	refresh_label(action);
	settings_set(SETTING_KEYS[action], (int)key);
}

void keymap_reset_action(int action) {
	if (action < 0 || action >= KM_COUNT) return;
	s_keys[action] = DEFAULTS[action];
	refresh_label(action);
	settings_set(SETTING_KEYS[action], (int)DEFAULTS[action]);
}

void keymap_reset(void) {
	for (int i = 0; i < KM_COUNT; i++)
		keymap_reset_action(i);
}
