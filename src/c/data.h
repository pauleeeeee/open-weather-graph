#pragma once
#include <pebble.h>

// One forecast = the last 24 hours (so a one-day dial can start at midnight) and the next 7 days of
// hourly samples, so the 6-day graph can keep sliding forward for a full day after the last
// successful fetch.
#define WX_PAST_HOURS 24
#define WX_HOURS (WX_PAST_HOURS + 168)
#define WX_DAYS 8
// Daily temperatures travel as uint8 (degrees + WX_TEMP_BIAS) in the user's units; this marks a gap.
// Hourly temperatures are finer: degrees = temp_base + byte / temp_q (temp_q steps per degree).
#define WX_TEMP_BIAS 100
#define WX_MISSING 255

typedef enum {
  PRECIP_NONE = 0,
  PRECIP_RAIN = 1,
  PRECIP_SNOW = 2,
  PRECIP_MIX = 3,
  PRECIP_STORM = 4,
} PrecipType;

// Black ink on white, or white ink on black.
typedef enum {
  THEME_LIGHT = 0,
  THEME_DARK = 1,
  THEME_COUNT
} Theme;

// Bit flags for Settings.layers (shared with src/pkjs/index.js).
enum {
  LAYER_WIND = 1 << 0,
  LAYER_CLOUDS = 1 << 1,
  LAYER_PRECIP = 1 << 2,
  LAYER_DAY_LABELS = 1 << 3,
  LAYER_HILO = 1 << 4,
  LAYER_MOON = 1 << 5,
  LAYER_BATTERY = 1 << 6,
  LAYER_RETIRED_7 = 1 << 7,  // was night marks
  LAYER_BT_VIBE = 1 << 8,
  LAYER_LEADING_ZERO = 1 << 9,
  LAYER_NOW_TEMP = 1 << 10,
  LAYER_DAY_MARKS = 1 << 11,   // a line at each midnight
  LAYER_DAILY_HILO = 1 << 12,  // each day's high/low, on the graph
  LAYER_DAY_FIRST = 1 << 13,   // dates as 28/12 rather than 12/28
  LAYER_SIMPLE_CLOUDS = 1 << 14,  // total cover as one cloud, rather than low / mid / high layers
};
#define LAYERS_DEFAULT (LAYER_WIND | LAYER_CLOUDS | LAYER_PRECIP | LAYER_DAY_LABELS | LAYER_MOON | \
                        LAYER_BATTERY | LAYER_NOW_TEMP | LAYER_DAY_MARKS)

typedef struct {
  int32_t start;    // unix time of hourly sample 0
  int32_t fetched;  // unix time the phone fetched this forecast
  int32_t day0;     // unix time of local midnight that starts daily sample 0 (forecast location's zone)
  int32_t utc_off;  // the forecast location's UTC offset, seconds (its days are the graph's days)
  int16_t temp_base;  // hourly temperatures: degrees = temp_base + temp[i] / temp_q
  uint8_t temp_q;
  int8_t now_temp;  // current temperature, display units
  char unit;        // 'F' or 'C'
  bool south;       // southern hemisphere (moon is drawn mirrored)
  bool valid;
  uint8_t temp[WX_HOURS];
  // Cloud cover by layer, %: low (up to ~3 km, incl. fog), mid (~3-8 km), high (above ~8 km).
  uint8_t cloud_lo[WX_HOURS];
  uint8_t cloud_mid[WX_HOURS];
  uint8_t cloud_hi[WX_HOURS];
  uint8_t pop[WX_HOURS];    // precipitation probability %
  uint8_t ptype[WX_HOURS];  // PrecipType
  uint8_t gust[WX_HOURS];   // km/h
  uint8_t hi[WX_DAYS];
  uint8_t lo[WX_DAYS];
  uint16_t sunrise[WX_DAYS];  // minutes after that day's local midnight
  uint16_t sunset[WX_DAYS];
  char place[32];
} WxData;

// Round watches only: how the dial is laid out.
typedef enum {
  VIEW_CLASSIC = 0,  // one lap is the forecast, the time in the core
  VIEW_DAY = 1,      // one lap is today, midnight to midnight, with an hour hand
  VIEW_ARC = 2,      // the forecast on three quarters of the dial, the time in the top-left quarter
  VIEW_COUNT
} View;

typedef struct {
  uint8_t horizon_days;  // 1..6, one full lap / screen width
  uint8_t theme;
  uint16_t layers;
  uint8_t refresh_min;
  uint8_t view;
} Settings;

extern WxData g_wx;
extern Settings g_settings;

void data_load(void);
void data_save_weather(void);
void data_save_settings(void);
// Fills g_wx / g_settings from an inbox message. Returns which parts changed.
typedef enum { DATA_NONE = 0, DATA_WEATHER = 1, DATA_SETTINGS = 2, DATA_STATUS = 4 } DataChange;
int data_apply_message(DictionaryIterator *iter);
const char *data_status(void);
