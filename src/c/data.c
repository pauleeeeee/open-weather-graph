#include "data.h"

WxData g_wx;
Settings g_settings;
static char s_status[48];

// Persist keys. Each persisted blob must stay <= PERSIST_DATA_MAX_LENGTH (256 bytes),
// so the hourly series are stored one per key.
enum {
  P_VERSION = 1,
  P_HEADER,
  P_TEMP,
  P_CLOUD_LO,
  P_POP,
  P_PTYPE,
  P_GUST,
  P_DAILY,
  P_PLACE,
  P_SETTINGS,
  P_CLOUD_MID,
  P_CLOUD_HI,
};
#define DATA_VERSION 5  // 3: cloud cover by layer; 4: finer hourly temperatures, UTC offset;
                        // 5: the last 24 hours too, round view

typedef struct {
  int32_t start, fetched, day0, utc_off;
  int16_t temp_base;
  uint8_t temp_q;
  int8_t now_temp;
  char unit;
  bool south;
} PersistHeader;

typedef struct {
  uint8_t hi[WX_DAYS], lo[WX_DAYS];
  uint16_t sunrise[WX_DAYS], sunset[WX_DAYS];
} PersistDaily;

static void settings_defaults(void) {
  g_settings = (Settings){
    .horizon_days = 2,
    .theme = THEME_LIGHT,
    .layers = LAYERS_DEFAULT,
    .refresh_min = 30,
    .view = VIEW_CLASSIC,
  };
}

static void settings_sanitize(void) {
  if (g_settings.horizon_days < 1 || g_settings.horizon_days > 6) g_settings.horizon_days = 2;
  if (g_settings.theme >= THEME_COUNT) g_settings.theme = THEME_LIGHT;  // incl. the retired Classic
  if (g_settings.refresh_min < 10) g_settings.refresh_min = 30;
  if (g_settings.view >= VIEW_COUNT) g_settings.view = VIEW_CLASSIC;
}

void data_load(void) {
  settings_defaults();
  memset(&g_wx, 0, sizeof(g_wx));
  if (persist_read_int(P_VERSION) != DATA_VERSION) {
    // Data from v1.x (different keys and pixel-space values) is not reusable.
    return;
  }
  if (persist_exists(P_SETTINGS)) {
    persist_read_data(P_SETTINGS, &g_settings, sizeof(g_settings));
  }
  settings_sanitize();

  PersistHeader h;
  if (persist_read_data(P_HEADER, &h, sizeof(h)) != (int)sizeof(h)) return;
  g_wx.start = h.start;
  g_wx.fetched = h.fetched;
  g_wx.day0 = h.day0;
  g_wx.utc_off = h.utc_off;
  g_wx.temp_base = h.temp_base;
  g_wx.temp_q = h.temp_q ? h.temp_q : 1;
  g_wx.now_temp = h.now_temp;
  g_wx.unit = h.unit;
  g_wx.south = h.south;
  persist_read_data(P_TEMP, g_wx.temp, WX_HOURS);
  persist_read_data(P_CLOUD_LO, g_wx.cloud_lo, WX_HOURS);
  persist_read_data(P_CLOUD_MID, g_wx.cloud_mid, WX_HOURS);
  persist_read_data(P_CLOUD_HI, g_wx.cloud_hi, WX_HOURS);
  persist_read_data(P_POP, g_wx.pop, WX_HOURS);
  persist_read_data(P_PTYPE, g_wx.ptype, WX_HOURS);
  persist_read_data(P_GUST, g_wx.gust, WX_HOURS);
  PersistDaily d;
  if (persist_read_data(P_DAILY, &d, sizeof(d)) == (int)sizeof(d)) {
    memcpy(g_wx.hi, d.hi, sizeof(d.hi));
    memcpy(g_wx.lo, d.lo, sizeof(d.lo));
    memcpy(g_wx.sunrise, d.sunrise, sizeof(d.sunrise));
    memcpy(g_wx.sunset, d.sunset, sizeof(d.sunset));
  }
  persist_read_string(P_PLACE, g_wx.place, sizeof(g_wx.place));
  g_wx.valid = true;
}

void data_save_weather(void) {
  persist_write_int(P_VERSION, DATA_VERSION);
  PersistHeader h = {
    .start = g_wx.start, .fetched = g_wx.fetched, .day0 = g_wx.day0, .utc_off = g_wx.utc_off,
    .temp_base = g_wx.temp_base, .temp_q = g_wx.temp_q,
    .now_temp = g_wx.now_temp, .unit = g_wx.unit, .south = g_wx.south,
  };
  persist_write_data(P_HEADER, &h, sizeof(h));
  persist_write_data(P_TEMP, g_wx.temp, WX_HOURS);
  persist_write_data(P_CLOUD_LO, g_wx.cloud_lo, WX_HOURS);
  persist_write_data(P_CLOUD_MID, g_wx.cloud_mid, WX_HOURS);
  persist_write_data(P_CLOUD_HI, g_wx.cloud_hi, WX_HOURS);
  persist_write_data(P_POP, g_wx.pop, WX_HOURS);
  persist_write_data(P_PTYPE, g_wx.ptype, WX_HOURS);
  persist_write_data(P_GUST, g_wx.gust, WX_HOURS);
  PersistDaily d;
  memcpy(d.hi, g_wx.hi, sizeof(d.hi));
  memcpy(d.lo, g_wx.lo, sizeof(d.lo));
  memcpy(d.sunrise, g_wx.sunrise, sizeof(d.sunrise));
  memcpy(d.sunset, g_wx.sunset, sizeof(d.sunset));
  persist_write_data(P_DAILY, &d, sizeof(d));
  persist_write_string(P_PLACE, g_wx.place);
}

void data_save_settings(void) {
  persist_write_int(P_VERSION, DATA_VERSION);
  persist_write_data(P_SETTINGS, &g_settings, sizeof(g_settings));
}

static bool copy_series(DictionaryIterator *iter, uint32_t key, uint8_t *dst, size_t len) {
  Tuple *t = dict_find(iter, key);
  if (!t || t->type != TUPLE_BYTE_ARRAY) return false;
  size_t n = t->length < len ? t->length : len;
  memcpy(dst, t->value->data, n);
  if (n < len) memset(dst + n, WX_MISSING, len - n);
  return true;
}

int data_apply_message(DictionaryIterator *iter) {
  int changed = DATA_NONE;
  Tuple *t;

  if ((t = dict_find(iter, MESSAGE_KEY_CFG_HORIZON))) {
    g_settings.horizon_days = (uint8_t)t->value->int32;
    changed |= DATA_SETTINGS;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CFG_THEME))) {
    g_settings.theme = (uint8_t)t->value->int32;
    changed |= DATA_SETTINGS;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CFG_LAYERS))) {
    g_settings.layers = (uint16_t)t->value->int32;
    changed |= DATA_SETTINGS;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CFG_REFRESH))) {
    g_settings.refresh_min = (uint8_t)t->value->int32;
    changed |= DATA_SETTINGS;
  }
  if ((t = dict_find(iter, MESSAGE_KEY_CFG_VIEW))) {
    g_settings.view = (uint8_t)t->value->int32;
    changed |= DATA_SETTINGS;
  }
  if (changed & DATA_SETTINGS) {
    settings_sanitize();
    data_save_settings();
  }

  if ((t = dict_find(iter, MESSAGE_KEY_WX_STATUS))) {
    strncpy(s_status, t->value->cstring, sizeof(s_status) - 1);
    s_status[sizeof(s_status) - 1] = '\0';
    changed |= DATA_STATUS;
  }

  if ((t = dict_find(iter, MESSAGE_KEY_WX_START))) {
    g_wx.start = t->value->int32;
    if ((t = dict_find(iter, MESSAGE_KEY_WX_FETCHED))) g_wx.fetched = t->value->int32;
    if ((t = dict_find(iter, MESSAGE_KEY_WX_DAY0))) g_wx.day0 = t->value->int32;
    g_wx.utc_off = (t = dict_find(iter, MESSAGE_KEY_WX_UTC_OFF)) ? t->value->int32 : 0;
    g_wx.temp_base = (t = dict_find(iter, MESSAGE_KEY_WX_TEMP_BASE)) ? (int16_t)t->value->int32 : -WX_TEMP_BIAS;
    g_wx.temp_q = (t = dict_find(iter, MESSAGE_KEY_WX_TEMP_Q)) && t->value->int32 > 0 ? (uint8_t)t->value->int32 : 1;
    if ((t = dict_find(iter, MESSAGE_KEY_WX_NOW))) g_wx.now_temp = (int8_t)t->value->int32;
    if ((t = dict_find(iter, MESSAGE_KEY_WX_UNIT))) { const char *u = t->value->cstring; g_wx.unit = u[0]; }
    if ((t = dict_find(iter, MESSAGE_KEY_WX_SOUTH))) g_wx.south = t->value->int32 != 0;
    if ((t = dict_find(iter, MESSAGE_KEY_WX_PLACE))) {
      strncpy(g_wx.place, t->value->cstring, sizeof(g_wx.place) - 1);
      g_wx.place[sizeof(g_wx.place) - 1] = '\0';
    }
    copy_series(iter, MESSAGE_KEY_WX_TEMP, g_wx.temp, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_CLOUD_LO, g_wx.cloud_lo, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_CLOUD_MID, g_wx.cloud_mid, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_CLOUD_HI, g_wx.cloud_hi, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_POP, g_wx.pop, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_PTYPE, g_wx.ptype, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_GUST, g_wx.gust, WX_HOURS);
    copy_series(iter, MESSAGE_KEY_WX_HI, g_wx.hi, WX_DAYS);
    copy_series(iter, MESSAGE_KEY_WX_LO, g_wx.lo, WX_DAYS);
    // Sunrise/sunset arrive as one byte array: WX_DAYS little-endian uint16 sunrises, then sunsets.
    if ((t = dict_find(iter, MESSAGE_KEY_WX_SUN)) && t->length >= WX_DAYS * 4) {
      const uint8_t *b = t->value->data;
      for (int i = 0; i < WX_DAYS; i++) {
        g_wx.sunrise[i] = b[i * 2] | (b[i * 2 + 1] << 8);
        g_wx.sunset[i] = b[WX_DAYS * 2 + i * 2] | (b[WX_DAYS * 2 + i * 2 + 1] << 8);
      }
    }
    g_wx.valid = true;
    s_status[0] = '\0';
    data_save_weather();
    changed |= DATA_WEATHER;
  }
  return changed;
}

const char *data_status(void) {
  return s_status;
}
