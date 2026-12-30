#include "terrarium.h"
#include "data.h"

// ---------------------------------------------------------------------------------------------
// Terrarium: the next days of hourly weather as a small world, in ink on paper (black on white,
// or white on black in the dark theme).
//
// The world is rasterized straight into the frame buffer. Every pixel is classified (sky, cloud,
// ground, rain...) from the forecast at that pixel's column (rectangular screens) or angle (round),
// so the drawing is the data at the screen's own resolution:
//
//   144 px wide, 6 days   one column = one hour (24 px a day)
//   200 px wide (emery)   every day gets the same whole number of columns (33)
//   round                 a few angular slots per hour, about one pixel apart mid-ring
//
// Heights are whole pixels: clouds stand on a flat base, one pixel per 10% cover (5% on emery);
// the ground rises a whole number of pixels per degree whenever the week's range allows it.
// Textures (soil, rain, snow, wind) are patterns on the screen's pixel grid, never scattered.
// Labels, dots, glyphs and type are drawn on top with the usual graphics calls.
// ---------------------------------------------------------------------------------------------

#if defined(PBL_ROUND)
#define MAX_SLOTS 640
#else
#define MAX_SLOTS PBL_DISPLAY_WIDTH  // one slot per column at most
#endif
#define MAX_W PBL_DISPLAY_WIDTH
#define FIX 16  // vector positions along the forecast are in 1/16 slot

static GColor s_ink, s_paper;
#define INK s_ink
#define PAPER s_paper

// ------------------------------------------------------------------------------------ geometry

typedef struct {
  bool round, small;
  int view;          // round: VIEW_CLASSIC, VIEW_DAY or VIEW_ARC (rect: always classic)
  int32_t sweep;     // round: the angle the whole graph covers, clockwise from 12 o'clock
  int W, H;
  GPoint c;          // round: centre
  int R, core;       // round: screen radius, core radius (the world's baseline)
  int x0, top, base; // rect: first graph column, strip's top row, baseline row (the rule under it)
  int P;             // world depth: rows (rect) or rings (round) above the baseline
  // Heights above the baseline, in px.
  int lo, hi;                // coldest and warmest ground
  int cloud_base, cloud_max; // the cloud band: low clouds stand on its floor, high ones hang from
                             // its ceiling (cloud_base + cloud_max), each up to half its height
  int wind, wind_amp;        // wind line's rest height and its largest swing either side (4 levels)
  int slots;                 // samples along the forecast (columns, or angular slots)
  int per_hour;              // slots per hour (rounded on emery)
  int puff;                  // cloud puff width, px
  int cloud_px16;            // px per slot along the cloud band, in 1/16 px
  int cols;                  // round: angular columns for the rain/snow patterns (~1 px apart)
  int hours;
} Geo;

__attribute__((noinline)) static void layout(Geo *out, GRect bounds, GRect unob) {
  Geo g = {0};
  g.W = bounds.size.w;
  g.H = bounds.size.h;
  g.hours = g_settings.horizon_days * 24;
#if defined(PBL_ROUND)
  (void)unob;
  g.round = true;
  g.view = g_settings.view;
  g.R = (g.W < g.H ? g.W : g.H) / 2;
  g.small = g.R < 100;
  g.c = GPoint(g.W / 2, g.H / 2);
  bool arc = g.view == VIEW_ARC;
  if (g.view == VIEW_DAY) g.hours = 24;  // midnight to midnight
  g.sweep = arc ? TRIG_MAX_ANGLE * 3 / 4 : TRIG_MAX_ANGLE;
  // Classic and one-day: the core holds the time (chalk: just wide enough). Arc: the time moves to
  // the top-left quarter, leaving a small hub, so the world gets deeper and the clouds more room.
  g.core = g.R * (arc ? 10 : g.small ? 42 : 37) / 100;
  g.P = g.R - g.core;
  g.wind_amp = g.small ? 2 : 4;
  g.wind = g.P - 4 - g.wind_amp;  // clear of the bezel's edge
  g.cloud_max = arc ? (g.small ? 10 : 16) : (g.small ? 6 : 10);
  g.cloud_base = g.wind - g.wind_amp - 2 - g.cloud_max;
  g.hi = g.cloud_base - 2 - (g.small ? 11 : 13);
  g.lo = arc ? (g.small ? 6 : 11) : (g.small ? 3 : 11);
  // About one slot per pixel at mid-ring, and a whole number of slots per hour.
  int mid = (g.core + g.R) / 2;
  int along = (int)((int64_t)2 * 314 * mid / 100 * g.sweep / TRIG_MAX_ANGLE);  // mid-ring length
  int per_hour = (along + g.hours / 2) / g.hours;
  if (per_hour < 1) per_hour = 1;
  while (per_hour * g.hours > MAX_SLOTS) per_hour--;
  g.per_hour = per_hour;
  g.slots = per_hour * g.hours;
  int rc = g.core + g.cloud_base + g.cloud_max / 2;
  g.cloud_px16 = (int)((int64_t)2 * 314 * rc * 16 / 100 * g.sweep / TRIG_MAX_ANGLE / g.slots);
  g.puff = g.small ? 9 : 11;
  g.cols = 2 * 314 * (g.core + g.cloud_base / 2) / 100;
#else
  bool big = g.W >= 180;
  g.small = !big;
  int label_h = big ? 18 : 14;
  g.top = big ? 72 : 52;
  g.base = unob.size.h - label_h - 1;
  if (g.base - g.top < 48) g.top = g.base - 48;  // Timeline Quick View: keep the world, lose header
  g.P = g.base - g.top;
  // Every day gets the same whole number of columns; the remainder is split into side margins.
  int per_day = g.W / g_settings.horizon_days;
  g.slots = per_day * g_settings.horizon_days;
  g.per_hour = (per_day + 12) / 24;
  if (g.per_hour < 1) g.per_hour = 1;
  g.x0 = (g.W - g.slots) / 2;
  g.wind_amp = big ? 8 : 4;
  g.wind = g.P - 2 - g.wind_amp;  // one blank row under the header's rule
  g.cloud_max = big ? 20 : 10;
  g.cloud_base = g.wind - g.wind_amp - 2 - g.cloud_max;
  g.hi = g.cloud_base - 2 - (big ? 14 : 12);
  g.lo = big ? 14 : 12;
  if (g.hi - g.lo < 16) {  // squeezed: give up the low label's room
    g.lo = 2;
  }
  g.cloud_px16 = 16;
  g.puff = big ? 13 : 11;
#endif
  *out = g;
}

// ------------------------------------------------------------------------------------ samples

// One entry per slot. Slot 0 starts at the top of the current hour.
static int16_t s_gh[MAX_SLOTS];  // ground height px, -1 = no data
static int16_t s_t[MAX_SLOTS];   // temperature, tenths of a degree in display units
static uint8_t s_pt[MAX_SLOTS], s_pp[MAX_SLOTS], s_wa[MAX_SLOTS];
static uint8_t s_cl[MAX_SLOTS], s_cm[MAX_SLOTS], s_cu[MAX_SLOTS];  // low, mid, high cloud: px
static uint8_t s_mid[MAX_SLOTS]; // 1 where a midnight falls in or next to the slot
static uint8_t s_cud[MAX_SLOTS]; // high cloud: slots to the nearer end of its run (0 at the ends)
static uint8_t s_tmp[MAX_SLOTS];
static time_t s_t0;              // time at slot 0
static int32_t s_span;           // seconds covered by all slots
static int s_frost = -1000;      // height of the freezing point
static int s_hot = 1000;         // height of the hot line (90°F / 30°C)
static uint16_t s_layers;
static int s_tmin, s_tmax;
static int32_t s_mid_angle[8];   // round: exact angle of each midnight on the dial
static int s_nmid;

// Round: the angle (clockwise from 12 o'clock) of a position along the graph, in 1/16 slots.
static int32_t pos_angle(const Geo *g, int32_t pos16) {
  return (int32_t)((int64_t)pos16 * g->sweep / ((int64_t)g->slots * FIX));
}

static time_t slot_time(const Geo *g, int32_t pos16) {
  return s_t0 + (time_t)((int64_t)pos16 * s_span / ((int64_t)g->slots * FIX));
}

// pos16 for a time (1/16 slots from slot 0).
static int32_t slot_pos(const Geo *g, time_t t) {
  return (int32_t)((int64_t)(t - s_t0) * g->slots * FIX / s_span);
}

// Hourly series value at hour index idx + fr/16, or -1 if missing.
static int lerp8(const uint8_t *a, int idx, int fr) {
  if (idx < 0 || idx >= WX_HOURS) return -1;
  uint8_t v0 = a[idx], v1 = (idx + 1 < WX_HOURS) ? a[idx + 1] : WX_MISSING;
  if (v0 == WX_MISSING) return (fr >= 8 && v1 != WX_MISSING) ? v1 : -1;
  if (v1 == WX_MISSING || fr == 0) return v0;
  return v0 + ((v1 - v0) * fr + (v1 > v0 ? 8 : -8)) / 16;
}

// a / b rounded to the nearest whole number (b > 0).
static int div_round(int32_t a, int32_t b) {
  return a >= 0 ? (a + b / 2) / b : -((-a + b / 2) / b);
}

// Temperature (tenths) -> height. The week's range is stretched over the temperature band, but never
// less than MIN_SPAN: a steady week still gets some landscape, without blowing a degree of
// forecast noise up into a cliff. A wild week is squeezed to fit, so it never leaves the band.
#define MIN_SPAN_F 200  // tenths of a degree: 20°F, 11°C
#define MIN_SPAN_C 110
static int s_band, s_span10, s_off, s_mid10;
static int height_of(int t10) {
  return s_off + div_round((int32_t)(t10 - s_mid10) * s_band, s_span10);
}

// Whole degrees from tenths, for labels.
static int whole(int t10) {
  return div_round(t10, 10);
}

// One cloud layer, in place: the cover (%) smoothed over about an hour either side (triangular
// weights), hidden below 10%, and turned into px of thickness (`most` px at 100%). Its
// free edge is scalloped into puffs a few px wide, anchored to the clock so they don't drift as
// the hours pass: at each puff's edge the cloud thins by up to 2 px (never more than a third).
static void shape_layer(const Geo *g, uint8_t *layer, int most) {
  memcpy(s_tmp, layer, g->slots);
  int k = g->per_hour;
  int32_t puff_s = (int32_t)((int64_t)g->puff * 16 * s_span / ((int64_t)g->cloud_px16 * g->slots));
  if (puff_s < 1) puff_s = 1;
  for (int s = 0; s < g->slots; s++) {
    int sum = 0, wsum = 0;
    for (int i = -k; i <= k; i++) {
      int j = s + i;
      if (j < 0 || j >= g->slots) continue;
      int w = k + 1 - (i < 0 ? -i : i);
      sum += s_tmp[j] * w;
      wsum += w;
    }
    int cover = (sum + wsum / 2) / wsum;
    if (cover < 10) {
      layer[s] = 0;
      continue;
    }
    int px = (cover * most + 50) / 100;
    if (px < 1) px = 1;
    time_t t = slot_time(g, s * FIX + FIX / 2);
    int ph = (int)((t % puff_s) * g->puff / puff_s);  // px into this slot's puff
    int edge = ph < g->puff - 1 - ph ? ph : g->puff - 1 - ph;
    int dip = edge == 0 ? 2 : edge == 1 ? 1 : 0;
    if (dip > (px - 1) / 3) dip = (px - 1) / 3;
    layer[s] = px - dip;
  }
}

__attribute__((noinline)) static bool sample(const Geo *g, time_t now) {
  if (g->view == VIEW_DAY) {
    // Today, from the forecast location's midnight.
    s_t0 = g_wx.day0 + (now < g_wx.day0 ? 0 : (now - g_wx.day0) / 86400 * 86400);
  } else {
    s_t0 = now - (now - g_wx.start) % 3600;
    if (now < g_wx.start) s_t0 = g_wx.start;
  }
  s_span = g->hours * 3600;
  int tmin = 32767, tmax = -32768;
  for (int s = 0; s < g->slots; s++) {
    time_t t = slot_time(g, s * FIX);
    s_gh[s] = -1;
    s_cl[s] = s_cm[s] = s_cu[s] = s_pt[s] = s_pp[s] = s_wa[s] = s_mid[s] = 0;
    if (t < g_wx.start) continue;  // before the forecast's first hour
    int32_t q = (t - g_wx.start) / 225;  // 1/16 hours
    int idx = q / 16, fr = q % 16;
    int tv = lerp8(g_wx.temp, idx, fr);
    if (tv < 0) continue;
    s_t[s] = g_wx.temp_base * 10 + div_round(tv * 10, g_wx.temp_q);
    s_gh[s] = 0;
    int cl = lerp8(g_wx.cloud_lo, idx, fr), cm = lerp8(g_wx.cloud_mid, idx, fr);
    int cu = lerp8(g_wx.cloud_hi, idx, fr);
    s_cl[s] = cl < 0 ? 0 : cl;
    s_cm[s] = cm < 0 ? 0 : cm;
    s_cu[s] = cu < 0 ? 0 : cu;
    int p = lerp8(g_wx.pop, idx, fr), w = lerp8(g_wx.gust, idx, fr);
    s_pp[s] = p < 0 ? 0 : p;
    // Wind, chunked as in the original: gusts rounded to the nearest 10 mph, capped at 4 levels
    // (35 mph and up), so the line only swings its widest in the strongest gusts. 10 mph = 16 km/h.
    int level = w < 0 ? 0 : (w * 62 + 500) / 1000;
    if (level > 4) level = 4;
    s_wa[s] = (level * g->wind_amp + 3) / 4;  // px either side
    uint8_t pt = g_wx.ptype[(fr < 8 || idx + 1 >= WX_HOURS) ? idx : idx + 1];
    s_pt[s] = pt == WX_MISSING ? 0 : pt;
    if (s_t[s] < tmin) tmin = s_t[s];
    if (s_t[s] > tmax) tmax = s_t[s];
  }
  if (tmax < tmin) return false;
  if (s_layers & LAYER_SIMPLE_CLOUDS) {
    // Simple clouds: the total cover as one cloud standing on the band's floor, the full band at
    // 100%. The layers are taken to overlap at random: total = 1 - (1 - low)(1 - mid)(1 - high).
    for (int s = 0; s < g->slots; s++) {
      s_cl[s] = 100 - (100 - s_cl[s]) * (100 - s_cm[s]) * (100 - s_cu[s]) / 10000;
      s_cm[s] = s_cu[s] = 0;
    }
    shape_layer(g, s_cl, g->cloud_max);
  } else {
    // Detailed clouds: each layer up to half the band.
    shape_layer(g, s_cl, g->cloud_max / 2);
    shape_layer(g, s_cm, g->cloud_max / 2);
    shape_layer(g, s_cu, g->cloud_max / 2);
  }
  // How far each slot of high cloud is from the nearer end of its run, for rounding its top. A
  // run cut off by the edge of the graph is taken to carry on past it.
  for (int s = 0; s < g->slots; s++) {
    s_cud[s] = !s_cu[s] ? 0 : s == 0 ? 3 : s_cu[s - 1] ? (s_cud[s - 1] < 9 ? s_cud[s - 1] + 1 : 9) : 0;
  }
  for (int s = g->slots - 1, back = 3; s >= 0; s--) {
    if (!s_cu[s]) continue;
    back = (s == g->slots - 1) ? 3 : s_cu[s + 1] ? (back < 9 ? back + 1 : 9) : 0;
    if (back < s_cud[s]) s_cud[s] = back;
  }
  s_tmin = tmin;
  s_tmax = tmax;
  bool c = g_wx.unit == 'C';
  int min_span = c ? MIN_SPAN_C : MIN_SPAN_F;
  s_band = g->hi - g->lo;
  s_span10 = tmax - tmin < min_span ? min_span : tmax - tmin;
  s_mid10 = tmin + (tmax - tmin) / 2;
  s_off = g->lo + s_band / 2;
  for (int s = 0; s < g->slots; s++) {
    if (s_gh[s] < 0) continue;
    s_gh[s] = height_of(s_t[s]) + 1;  // +1: the ground's top row is its edge
  }
  s_frost = height_of(c ? 0 : 320);
  s_hot = height_of(c ? 300 : 900);

  // Midnights: the slot that starts at each one (rect), or every slot within one of it (round,
  // where the exact angle is then tested per pixel).
  s_nmid = 0;
  time_t end = s_t0 + s_span;
  int first = s_t0 < g_wx.day0 ? 0 : (s_t0 - g_wx.day0) / 86400 + 1;
  for (int d = first; d < first + 8 && s_nmid < (int)ARRAY_LENGTH(s_mid_angle); d++) {
    time_t m = g_wx.day0 + d * 86400;
    if (m <= s_t0 || m >= end) continue;
    int32_t pos = slot_pos(g, m);
    int s = pos / FIX;
    if (g->round) {
      s_mid_angle[s_nmid++] = pos_angle(g, pos);
      for (int i = -1; i <= 1; i++) if (s + i >= 0 && s + i < g->slots) s_mid[s + i] = 1;
    } else if (s < g->slots) {
      s_mid[s] = 1;
    }
  }
  return true;
}

// ------------------------------------------------------------------------------------ raster

// Each cloud layer keeps its own outline where it overlaps another (lower clouds in front);
// 0 merges all three into one shape with a single outline.
#define CLOUD_LAYER_EDGES 1

// Pixel classes. The ground group (ground, frozen and hot ground, and the core / floor under the
// world) and the clouds get a 1 px ink edge wherever they meet anything else.
enum { K_OUT, K_SKY, K_INK, K_CLOUD, K_CMID, K_CHI, K_GROUND, K_FROZEN, K_HOT, K_FLOOR };

// Edge groups: 1 ground, 2.. clouds from the front (low) to the back (high).
static int group(uint8_t k) {
  if (k >= K_GROUND) return 1;
  if (k == K_CLOUD) return 2;
  if (k == K_CMID) return CLOUD_LAYER_EDGES ? 3 : 2;
  if (k == K_CHI) return CLOUD_LAYER_EDGES ? 4 : 2;
  return 0;
}

// Rain and snow are fixed dithers; the chance is how far they fall, not how dense they are.
// (c, r): pattern column and row. On rect these are x and y; on round, an angular column (about
// one px apart mid-ring) and the height, so rain falls straight toward the core.
// Rain: 2 px dashes falling straight down every other column, staggered.
static bool rain_px(int c, int r) {
  return !(c & 1) && ((r + (c & 2)) & 3) < 2;
}

// Snow: single-pixel flakes, staggered: one in eight.
static bool snow_px(int c, int r) {
  return !(r & 1) && !((c + r) & 3);
}

// Mixed: rain and snow in alternate columns.
static bool mix_px(int c, int r) {
  if ((c & 3) == 0) return ((r + (c & 4) / 2) & 3) < 2;
  if ((c & 3) == 2) return !(r & 3);
  return false;
}

// Storm: rain in longer 3 px dashes.
static bool storm_px(int c, int r) {
  return !(c & 1) && ((r + (c & 2)) & 3) < 3;
}

static bool s_dark;

// The lowest cloud pixel in a slot (whether or not clouds are shown), or -1 for a clear sky.
static int cloud_bottom(const Geo *g, int s) {
  int cb = g->cloud_base, mc = cb + g->cloud_max / 2;
  if (s_cl[s]) return cb;
  if (s_cm[s]) return mc - (s_cm[s] + 1) / 2;
  if (s_cu[s]) return cb + g->cloud_max - s_cu[s];
  return -1;
}

// s: slot, h: px above the baseline, (c, r): pattern column and row (see rain_px), mid: the pixel
// is on a midnight line.
static uint8_t classify(const Geo *g, int s, int h, int c, int r, bool mid) {
  int gh = s_gh[s];
  if (gh > 0 && h < gh) {
    // Day marks cut through the ground as a clear line, leaving its edge whole.
    if (mid && h < gh - 1) return K_FLOOR;
    return h < s_frost ? K_FROZEN : h >= s_hot ? K_HOT : K_GROUND;
  }
  int cb = g->cloud_base, ct = cb + g->cloud_max;
  if ((s_layers & LAYER_CLOUDS) && h >= cb && h < ct) {
    // Low cloud stands on the band's floor, high cloud hangs from its ceiling, mid-level cloud
    // floats in the middle with no flat side. Where layers overlap, the lower one is in front.
    int mc = cb + g->cloud_max / 2, m = s_cm[s], u = s_cu[s];
    if (h < cb + s_cl[s]) return K_CLOUD;
    if (m && h >= mc - (m + 1) / 2 && h < mc + m / 2) return K_CMID;
    if (h >= ct - u) {
      // A single pixel of high cloud is a wisp of cirrus: dotted, so it doesn't read as a rule.
      if (u == 1) return (c & 1) ? K_SKY : K_INK;
      // High cloud's top corners are tucked in (3 px on the ceiling row, then 2, then 1),
      // so its top is narrower than its widest part and it never reads upside down.
      int row = ct - 1 - h, inset = 3 - row;
      if (s_cud[s] >= inset) return K_CHI;
    }
  }
  int bottom = cloud_bottom(g, s);
  if (mid) {
    // Day marks: a solid line through the sky from just above the ground to just under the cloud
    // (or the wind line), a pixel clear of both so neither outline is disturbed.
    int top = (bottom >= 0 && (s_layers & LAYER_CLOUDS)) ? bottom : g->wind - g->wind_amp;
    return (h >= gh + 1 && h <= top - 2) ? K_INK : K_SKY;
  }
  // Rain and snow only fall from cloud: a chance of rain under a clear sky is forecast noise.
  if ((s_layers & LAYER_PRECIP) && bottom >= 0 && s_pt[s] && s_pp[s] >= 5) {
    // It falls from 2 px under the cloud toward the ground, stopping 2 px above it at 100%; at
    // 50% it gets halfway.
    int from = bottom - 2;
    int floor_h = gh + 1;
    int reach = ((from - floor_h + 1) * s_pp[s] + 50) / 100;
    if (h <= from && h > from - reach) {
      bool on;
      switch (s_pt[s]) {
        case PRECIP_SNOW: on = snow_px(c, r); break;
        case PRECIP_MIX: on = mix_px(c, r); break;
        case PRECIP_STORM: on = storm_px(c, r); break;
        default: on = rain_px(c, r); break;
      }
      if (on) return K_INK;
    }
  }
  return K_SKY;
}

#if defined(PBL_ROUND)
// r = floor(distance from centre), carried from pixel to pixel along a row.
static int s_r;
static uint8_t classify_round(const Geo *g, int x, int y) {
  int dx2 = 2 * x + 1 - g->W, dy2 = 2 * y + 1 - g->H;
  int32_t d2 = dx2 * dx2 + dy2 * dy2;  // (2 * distance)^2
  while (s_r > 0 && 4 * s_r * s_r > d2) s_r--;
  while (4 * (s_r + 1) * (s_r + 1) <= d2) s_r++;
  if (s_r < g->core) return K_FLOOR;
  if (s_r >= g->R) return K_OUT;
  int32_t a = atan2_lookup(dx2, -dy2);  // clockwise from 12 o'clock
  a %= TRIG_MAX_ANGLE;
  if (a < 0) a += TRIG_MAX_ANGLE;
  if (a >= g->sweep) return K_OUT;  // arc: the top-left quarter belongs to the time
  int s = (int)((int64_t)a * g->slots / g->sweep);
  if (s >= g->slots) s = g->slots - 1;
  bool mid = false;
  if ((s_layers & LAYER_DAY_MARKS) && s_mid[s]) {
    for (int i = 0; i < s_nmid; i++) {
      int32_t da = a - s_mid_angle[i];
      if (da < 0) da = -da;
      // Within half a pixel of the midnight's radius line.
      if (da > TRIG_MAX_ANGLE / 2) da = TRIG_MAX_ANGLE - da;
      if ((da >> 4) * s_r * 1608 < (1 << 19)) mid = true;
    }
  }
  int col = (int)((a * g->cols) >> 16);  // angular column, ~1 px apart mid-ring
  return classify(g, s, s_r - g->core, col, s_r, mid);
}
#endif

static uint8_t classify_px(const Geo *g, int x, int y) {
#if defined(PBL_ROUND)
  return classify_round(g, x, y);
#else
  if (y >= g->base) return K_FLOOR;
  if (y < g->top) return K_OUT;
  int s = x - g->x0;
  if (s < 0 || s >= g->slots) return K_OUT;
  bool mid = (s_layers & LAYER_DAY_MARKS) && s_mid[s];
  return classify(g, s, g->base - 1 - y, x, y, mid);
#endif
}

static uint8_t s_rows[3][MAX_W];

static void fill_row(const Geo *g, uint8_t *row, int y) {
#if defined(PBL_ROUND)
  s_r = 0;
#endif
  for (int x = 0; x < g->W; x++) row[x] = classify_px(g, x, y);
}

static inline void ink_px(GBitmapDataRowInfo *ri, int x) {
#if defined(PBL_BW)
  if (gcolor_equal(s_ink, GColorBlack)) ri->data[x >> 3] &= ~(1 << (x & 7));
  else ri->data[x >> 3] |= 1 << (x & 7);
#else
  ri->data[x] = s_ink.argb;
#endif
}

__attribute__((noinline)) static void raster(GContext *ctx, const Geo *g) {
  int y0 = g->round ? g->c.y - g->R : g->top;
  int y1 = g->round ? g->c.y + g->R : g->base;
  if (y0 < 0) y0 = 0;
  if (y1 > g->H) y1 = g->H;
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) return;
  uint8_t *above = s_rows[0], *row = s_rows[1], *below = s_rows[2];
  fill_row(g, above, y0 - 1);
  fill_row(g, row, y0);
  for (int y = y0; y < y1; y++) {
    fill_row(g, below, y + 1);
    GBitmapDataRowInfo ri = gbitmap_get_data_row_info(fb, y);
    int xa = ri.min_x, xb = ri.max_x;
    if (xb >= g->W) xb = g->W - 1;
    for (int x = xa; x <= xb; x++) {
      uint8_t k = row[x];
      if (k <= K_SKY || k == K_FLOOR) continue;
      if (k == K_INK) { ink_px(&ri, x); continue; }
      // An outer edge meets anything that isn't this shape. An inner edge is where a cloud in front
      // meets one behind it: an ink line, or a paper gap between the white clouds of the dark theme.
      int gr = group(k);
      uint8_t nb[4] = {above[x], below[x], x > 0 ? row[x - 1] : K_OUT, x + 1 < g->W ? row[x + 1] : K_OUT};
      bool edge = false, inner = false;
      for (int i = 0; i < 4; i++) {
        int g2 = group(nb[i]);
        if (g2 == gr) continue;
        if (gr >= 2 && g2 >= 2) inner |= g2 > gr;
        else edge = true;
      }
      bool on;
      switch (k) {
        case K_CLOUD: case K_CMID: case K_CHI:
          on = edge || (s_dark ? !inner : inner); break;          // dark theme: white clouds
        case K_GROUND: on = edge || !((x | y) & 1); break;       // 25% soil
        case K_FROZEN: on = edge || !((x + y) & 1); break;       // 50% frozen ground
        case K_HOT: on = edge || (!((x | y) & 1) && ((x ^ y) & 2)); break;  // 12.5% sun-baked ground
        default: on = false;
      }
      if (on) ink_px(&ri, x);
    }
    uint8_t *t = above;
    above = row;
    row = below;
    below = t;
  }
  graphics_release_frame_buffer(ctx, fb);
}

// ------------------------------------------------------------------------------------ vectors

// Position (1/16 slots) + height above the baseline -> the pixel there.
static GPoint proj(const Geo *g, int32_t pos16, int h) {
  if (g->round) {
    int32_t a = pos_angle(g, pos16);
    // Doubled coordinates: the centre of an even-sized screen falls between two pixels.
    int d = 2 * (g->core + h) + 1;
    return GPoint((g->W - 1 + sin_lookup(a) * d / TRIG_MAX_RATIO) / 2,
                  (g->H - 1 - cos_lookup(a) * d / TRIG_MAX_RATIO) / 2);
  }
  return GPoint(g->x0 + pos16 / FIX, g->base - 1 - h);
}

static void draw_text(GContext *ctx, const char *s, GFont font, GRect r, GTextAlignment al) {
  graphics_draw_text(ctx, s, font, r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

static GSize text_size(const char *s, GFont font) {
  return graphics_text_layout_get_content_size(s, font, GRect(0, 0, 200, 40), GTextOverflowModeWordWrap,
                                               GTextAlignmentLeft);
}

// Labels placed so far this frame, so a later one that would overlap is left out.
static GRect s_placed[24];
static int s_nplaced;
static int s_nsky;  // round: how many of them are the sun and moon (placed first)

static bool place(GRect r) {
  for (int i = 0; i < s_nplaced; i++) {
    GRect o = s_placed[i];
    if (r.origin.x < o.origin.x + o.size.w && o.origin.x < r.origin.x + r.size.w &&
        r.origin.y < o.origin.y + o.size.h && o.origin.y < r.origin.y + r.size.h) {
      return false;
    }
  }
  if (s_nplaced < (int)ARRAY_LENGTH(s_placed)) s_placed[s_nplaced++] = r;
  return true;
}

// Text centred on (cx, glyph top gy) over a paper knockout. Gothic's glyphs start ~4 px into
// their box (cap height 10 at 14 pt), so the box is lifted to put the ink where it is asked.
// Returns false (drawing nothing) if it would overlap an earlier label.
static bool label(GContext *ctx, const char *s, GFont font, int cx, int gy, int cap) {
  GSize ts = text_size(s, font);
  GRect knock = GRect(cx - ts.w / 2 - 1, gy - 1, ts.w + 2, cap + 2);
  if (!place(knock)) return false;
  graphics_context_set_fill_color(ctx, PAPER);
  graphics_fill_rect(ctx, knock, 0, GCornerNone);
  graphics_context_set_text_color(ctx, INK);
  draw_text(ctx, s, font, GRect(cx - ts.w / 2 - 2, gy - (cap > 10 ? 6 : 4), ts.w + 4, cap + 10),
            GTextAlignmentCenter);
  return true;
}

static void dot(GContext *ctx, GPoint p) {
  graphics_context_set_fill_color(ctx, INK);
  graphics_fill_rect(ctx, GRect(p.x - 1, p.y - 1, 3, 3), 0, GCornerNone);
}

static const char *const DAYS3[] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
static const char *const DAYS1[] = {"S", "M", "T", "W", "T", "F", "S"};

// The warmest and the coldest hour on the whole graph: a dot on the ground's edge where each
// happens, the high written above it, the low written into the ground below it (above it if the
// ground is too thin there). A tie goes to the earliest hour, so each value appears once.
__attribute__((noinline)) static void draw_extremes(GContext *ctx, const Geo *g) {
  int smax = -1, smin = -1;
  for (int s = 0; s < g->slots; s++) {
    if (s_gh[s] <= 0) continue;
    if (smax < 0 || s_t[s] > s_t[smax]) smax = s;
    if (smin < 0 || s_t[s] < s_t[smin]) smin = s;
  }
  if (smax < 0) return;
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  static char buf[12];
  for (int k = 0; k < 2; k++) {
    int s = k == 0 ? smax : smin;
    if (k == 1 && whole(s_t[smin]) == whole(s_t[smax])) break;  // a flat week: one label says it all
    int32_t pos = s * FIX + FIX / 2;
    GPoint p = proj(g, pos, s_gh[s] - 1);
    snprintf(buf, sizeof(buf), "%d", whole(s_t[s]));
    GSize ts = text_size(buf, font);
    // The low goes into the ground below its dot if there's room (and no daily label is there),
    // otherwise above the ground like the high.
    for (int below = k == 1 && s_gh[s] - 3 - 5 - 6 >= 0; below >= 0; below--) {
      GPoint at = proj(g, pos, below ? s_gh[s] - 3 - 5 : s_gh[s] + 2 + 5);
      int cx = at.x;
      if (!g->round) {
        int half = ts.w / 2 + 1;
        if (cx < g->x0 + half) cx = g->x0 + half;
        if (cx > g->x0 + g->slots - 1 - half) cx = g->x0 + g->slots - 1 - half;
      }
      if (label(ctx, buf, font, cx, at.y - 5, 10)) break;
    }
    dot(ctx, p);
  }
}

// Wind, as in the original graph: a line along the top of the sky that shakes up and down from one
// slot to the next, swinging 1 px either side per 16 km/h of gust. Calm is a straight line.
__attribute__((noinline)) static void draw_wind(GContext *ctx, const Geo *g) {
  graphics_context_set_stroke_color(ctx, INK);
  GPoint prev = GPointZero, first = GPointZero;
  bool have_prev = false;
  // One swing per slot; slots on round are only ~1.3 px apart at the rim, so there every other.
  int step = g->round ? 2 : 1;
  for (int s = 0; s < g->slots; s += step) {
    if (s_gh[s] < 0) {
      have_prev = false;
      continue;
    }
    int a = s_wa[s];
    GPoint p = proj(g, s * FIX + FIX / 2, g->wind + (((s / step) & 1) ? -a : a));
    if (have_prev) graphics_draw_line(ctx, prev, p);
    else if (s == 0) first = p;
    prev = p;
    have_prev = true;
  }
  if (g->round && g->sweep == TRIG_MAX_ANGLE && have_prev && s_gh[0] >= 0) {
    graphics_draw_line(ctx, prev, first);  // close the lap
  }
}

// The weekday of the forecast's day d (0 = the day starting at day0), in the forecast location's
// own time zone: the graph's midnights are its midnights, whatever zone the watch is in.
static int forecast_wday(int d) {
  int32_t days = (g_wx.day0 + g_wx.utc_off) / 86400 + d;
  return (int)(((days + 4) % 7 + 7) % 7);  // 1 Jan 1970 was a Thursday
}

// Day names, midnight ticks and each day's high/low ("47,30"). Today is left out of both (the
// header or core already shows it), and so is a partial day too short to name. Rect: with names on,
// the high/low is knocked out of the bottom of the graph over its name, in a pass that runs before
// the graph's high and low (those can move out of the way); with names off it takes the name's
// place under the rule. Round: the high/low joins the name in its chip, which is placed last, so a
// chip that would cover a label is left out.
__attribute__((noinline)) static void draw_days(GContext *ctx, const Geo *g, bool hilo_pass) {
  bool names = s_layers & LAYER_DAY_LABELS, daily = s_layers & LAYER_DAILY_HILO;
  if (hilo_pass ? (g->round || !daily || !names) : !(names || daily)) return;
  GFont font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  time_t end = s_t0 + s_span;
  int first = s_t0 < g_wx.day0 ? -1 : (s_t0 - g_wx.day0) / 86400;  // today
  graphics_context_set_stroke_color(ctx, INK);
  for (int d = first; d <= first + 7; d++) {
    time_t seg_start = g_wx.day0 + d * 86400, seg_end = seg_start + 86400;
    time_t a = seg_start < s_t0 ? s_t0 : seg_start;
    time_t b = seg_end > end ? end : seg_end;
    if (b <= a) continue;
    int32_t pa = slot_pos(g, a), pb = slot_pos(g, b);
    if (!hilo_pass && seg_start > s_t0 && seg_start < end) {
      if (g->round) {
        if (names) graphics_draw_line(ctx, proj(g, pa, g->P - 4), proj(g, pa, g->P - 1));
      } else {
        int x = proj(g, pa, 0).x;
        graphics_draw_line(ctx, GPoint(x, g->base + 1), GPoint(x, g->base + 3));
      }
    }
    if (d == first || b - a < 86400 / 3) continue;  // today, or too little of the day to name
    int wday = forecast_wday(d);
    int32_t mid = pa + (pb - pa) / 2;
    const char *full = g->small ? DAYS1[wday] : DAYS3[wday];  // decides whether the day is named
    const char *name = names ? full : "";
    static char hl[12];
    hl[0] = '\0';
    if (daily && d >= 0 && d < WX_DAYS && g_wx.hi[d] != WX_MISSING && g_wx.lo[d] != WX_MISSING) {
      snprintf(hl, sizeof(hl), "%d,%d", g_wx.hi[d] - WX_TEMP_BIAS, g_wx.lo[d] - WX_TEMP_BIAS);
    }
#if defined(PBL_ROUND)
    if (g->round) {
      static char both[20];
      // On the rim, upright, only where the day's arc is long enough and nothing is in the way.
      // The high/low joins the name in its chip ("MON 47,30"), or is dropped if that won't fit.
      int r = g->core + g->P - 8;
      int arc = (int)((int64_t)(pb - pa) * 2 * 314 * r / 100 * g->sweep / TRIG_MAX_ANGLE / ((int64_t)g->slots * FIX));
      snprintf(both, sizeof(both), "%s%s%s", name, name[0] ? " " : "", hl);
      const char *text = hl[0] && text_size(both, font).w + 6 <= arc ? both : name;
      if (!text[0] || arc < text_size(full, font).w + 6) continue;
      GSize ts = text_size(text, font);
      if (arc < ts.w + 6) continue;
      int32_t sx = sin_lookup(pos_angle(g, mid));
      if (sx < 0) sx = -sx;
      GPoint c = proj(g, mid, g->P - 8 - (ts.w / 2 + 1) * sx / TRIG_MAX_RATIO);
      GRect chip = GRect(c.x - ts.w / 2 - 3, c.y - 6, ts.w + 6, 13);
      if (!place(chip)) continue;
      graphics_context_set_fill_color(ctx, PAPER);
      graphics_fill_rect(ctx, chip, 3, GCornersAll);
      graphics_draw_round_rect(ctx, chip, 3);
      graphics_context_set_text_color(ctx, INK);
      draw_text(ctx, text, font, GRect(chip.origin.x, chip.origin.y - 4, chip.size.w, 16), GTextAlignmentCenter);
      continue;
    }
#endif
    int span = (pb - pa) / FIX;
    if (span < text_size(full, font).w + 2) continue;
    GPoint c = proj(g, mid, 0);
    graphics_context_set_text_color(ctx, INK);
    if (!hilo_pass && names) {
      draw_text(ctx, name, font, GRect(c.x - 20, g->base - 2, 40, 16), GTextAlignmentCenter);
      continue;
    }
    // The high/low in the largest of Gothic 14 bold, 14 and 9 that fits the day (only 9 over the
    // name on 144 px screens).
    static const char *const keys[] = {FONT_KEY_GOTHIC_14_BOLD, FONT_KEY_GOTHIC_14, FONT_KEY_GOTHIC_09};
    for (int i = (g->small && names) ? 2 : 0; hl[0] && i < 3; i++) {
      GFont hf = fonts_get_system_font(keys[i]);
      int cap = i < 2 ? 10 : 6;
      if (text_size(hl, hf).w + 2 > span) continue;
      if (names) label(ctx, hl, hf, c.x, g->base - cap - 1, cap);
      else draw_text(ctx, hl, hf, GRect(c.x - 25, g->base - (i < 2 ? 2 : -2), 50, 16), GTextAlignmentCenter);
      break;
    }
  }
}

// Everything drawn over the raster, in order of priority for space: wind, the daily highs and lows
// (rect), the graph's high and low, then day names.
static void draw_world_marks(GContext *ctx, const Geo *g) {
  if (s_layers & LAYER_WIND) draw_wind(ctx, g);
  draw_days(ctx, g, true);
  if (s_layers & LAYER_HILO) draw_extremes(ctx, g);
  draw_days(ctx, g, false);
}

#define SYNODIC 2551443  // the moon's month: 29.530589 days in seconds

// Seconds since the last new moon (reference: 2000-01-06 18:14 UTC).
static int32_t moon_age(time_t now) {
  int32_t age = (now - 947182440) % SYNODIC;
  return age < 0 ? age + SYNODIC : age;
}

// The moon in its real phase as seen from the forecast's hemisphere: the lit part white, the dark
// part black, in either theme, inside an ink outline.
static void draw_moon(GContext *ctx, GPoint c, int m, time_t now) {
  int32_t age = moon_age(now);
  int32_t k = cos_lookup((int32_t)((int64_t)age * TRIG_MAX_ANGLE / SYNODIC));
  bool waxing = age < SYNODIC / 2;
  graphics_context_set_fill_color(ctx, PAPER);
  graphics_fill_circle(ctx, c, m + 2);
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_circle(ctx, c, m);
  graphics_context_set_stroke_color(ctx, GColorWhite);
  for (int yy = -m + 1; yy < m; yy++) {
    int w = 0;
    while ((w + 1) * (w + 1) + yy * yy <= (m - 1) * (m - 1)) w++;
    int term = w * k / TRIG_MAX_RATIO;
    int x1 = waxing ? term : -w, x2 = waxing ? w : -term;
    if (g_wx.south) {
      int t = -x1;
      x1 = -x2;
      x2 = t;
    }
    if (x2 >= x1) graphics_draw_line(ctx, GPoint(c.x + x1, c.y + yy), GPoint(c.x + x2, c.y + yy));
  }
  graphics_context_set_stroke_color(ctx, INK);
  graphics_draw_circle(ctx, c, m);
}

#if defined(PBL_ROUND)
// The sun: an ink ring with eight short rays, r = its outer radius.
static void draw_sun(GContext *ctx, GPoint c, int r) {
  graphics_context_set_fill_color(ctx, PAPER);
  graphics_fill_circle(ctx, c, r + 1);
  graphics_context_set_stroke_color(ctx, INK);
  int core = r - 3, d = r * 7 / 10, e = (r - 1) * 7 / 10;
  graphics_draw_circle(ctx, c, core);
  static const int8_t DIRS[8][2] = {{0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}};
  for (int i = 0; i < 8; i++) {
    int dx = DIRS[i][0], dy = DIRS[i][1];
    bool diag = dx && dy;
    int a = diag ? e : r - 1, b = diag ? d : r;
    graphics_draw_line(ctx, GPoint(c.x + dx * a, c.y + dy * a), GPoint(c.x + dx * b, c.y + dy * b));
  }
}

// Where the sun and moon are in the sky, as a position on a 12-hour dial seen facing north:
// rising at 3 o'clock (east), highest at 12, setting at 9 (west), lowest at 6. Returns an angle
// clockwise from 12 o'clock.
//
// The sun uses the day's real sunrise and sunset, so it crosses the 3-9 horizon exactly when it
// rises and sets: daylight spans the top half of the dial, night the bottom half.
static int32_t sun_angle(time_t now) {
  int32_t since = now - g_wx.day0;
  int d = since < 0 ? -1 : since / 86400;
  int32_t m = (since - d * 86400) / 60;  // minutes into the forecast's local day d
  int sr = (d >= 0 && d < WX_DAYS) ? g_wx.sunrise[d] : 0, ss = (d >= 0 && d < WX_DAYS) ? g_wx.sunset[d] : 0;
  const int32_t Q = TRIG_MAX_ANGLE / 4, HALF = TRIG_MAX_ANGLE / 2;
  int32_t a;
  if (sr == 0 && ss == 0) {
    a = -(m - 720) * TRIG_MAX_ANGLE / 1440;  // no sunrise data (or polar day/night): by the clock
  } else if (m >= sr && m < ss) {
    a = Q - HALF * (m - sr) / (ss - sr);
  } else {
    int32_t from, to;
    if (m >= ss) {
      from = ss;
      to = (d + 1 < WX_DAYS && g_wx.sunrise[d + 1]) ? g_wx.sunrise[d + 1] + 1440 : sr + 1440;
    } else {
      from = (d > 0 && g_wx.sunset[d - 1]) ? g_wx.sunset[d - 1] - 1440 : ss - 1440;
      to = sr;
    }
    a = 3 * Q - HALF * (m - from) / (to - from);
  }
  a %= TRIG_MAX_ANGLE;
  return a < 0 ? a + TRIG_MAX_ANGLE : a;
}

// The moon runs a lunar day (24 h 50 min) behind the sun by its phase: new, it crosses the sky
// with the sun; full, it is highest at midnight. Its rising and setting are taken as 6 h 12 min
// either side (the moon's declination is ignored, so this can be off by an hour or two).
static int32_t moon_angle(time_t now) {
  const int32_t lunar_day = 89428;
  int32_t since = now - g_wx.day0;
  int d = since < 0 ? 0 : since / 86400;
  int32_t noon = 720 * 60;  // solar noon, seconds into the day
  if (d < WX_DAYS && (g_wx.sunrise[d] || g_wx.sunset[d])) noon = (g_wx.sunrise[d] + g_wx.sunset[d]) * 30;
  int32_t transit = g_wx.day0 + d * 86400 + noon + (int32_t)((int64_t)moon_age(now) * 86400 / SYNODIC);
  int32_t hour_angle = (now - transit) % lunar_day;  // seconds since the moon was highest
  if (hour_angle < 0) hour_angle += lunar_day;
  int32_t a = -(int32_t)((int64_t)hour_angle * TRIG_MAX_ANGLE / lunar_day);
  return a < 0 ? a + TRIG_MAX_ANGLE : a;
}

#endif

static void draw_battery(GContext *ctx, GPoint o, BatteryChargeState b, GColor color) {
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_fill_color(ctx, color);
  graphics_draw_rect(ctx, GRect(o.x, o.y, 13, 7));
  graphics_fill_rect(ctx, GRect(o.x + 13, o.y + 2, 1, 3), 0, GCornerNone);
  int w = (9 * b.charge_percent + 50) / 100;
  if (b.charge_percent > 0 && w < 1) w = 1;
  graphics_fill_rect(ctx, GRect(o.x + 2, o.y + 2, w, 3), 0, GCornerNone);
}

// The Bluetooth rune, 5x9. Disconnected: struck through.
static void draw_bt(GContext *ctx, GPoint o, bool connected, GColor color) {
  static const char *const RUNE[] = {"..#..", "..##.", "#.#.#", ".###.", "..#..", ".###.", "#.#.#", "..##.", "..#.."};
  graphics_context_set_stroke_color(ctx, color);
  for (int y = 0; y < 9; y++) {
    for (int x = 0; x < 5; x++) {
      if (RUNE[y][x] == '#') graphics_draw_pixel(ctx, GPoint(o.x + x, o.y + y));
    }
  }
  if (!connected) {
    graphics_draw_line(ctx, GPoint(o.x - 1, o.y + 9), GPoint(o.x + 6, o.y - 1));
  }
}

// ------------------------------------------------------------------------------------ type

static void format_time(char *buf, size_t len, struct tm *tm) {
  bool lead = s_layers & LAYER_LEADING_ZERO;
  if (clock_is_24h_style()) strftime(buf, len, lead ? "%H:%M" : "%k:%M", tm);
  else strftime(buf, len, lead ? "%I:%M" : "%l:%M", tm);
  if (buf[0] == ' ') memmove(buf, buf + 1, strlen(buf));
}

static void format_age(char *buf, size_t len, time_t now) {
  int32_t mins = (now - g_wx.fetched) / 60;
  if (mins < 1) snprintf(buf, len, "just now");
  else if (mins < 60) snprintf(buf, len, "%dm ago", (int)mins);
  else if (mins < 48 * 60) snprintf(buf, len, "%dh ago", (int)(mins / 60));
  else snprintf(buf, len, "%dd ago", (int)(mins / 1440));
}

// The largest LECO numerals no taller than max_h that fit `width` (bold only: skips the thin 28).
static GFont time_font(const char *s, int width, int max_h, int *h_out, bool bold_only) {
  static const char *const keys[] = {FONT_KEY_LECO_42_NUMBERS, FONT_KEY_LECO_38_BOLD_NUMBERS,
                                     FONT_KEY_LECO_36_BOLD_NUMBERS, FONT_KEY_LECO_32_BOLD_NUMBERS,
                                     FONT_KEY_LECO_28_LIGHT_NUMBERS, FONT_KEY_LECO_26_BOLD_NUMBERS_AM_PM};
  static const int heights[] = {42, 38, 36, 32, 28, 26};
  for (unsigned i = 0; i < ARRAY_LENGTH(keys); i++) {
    if (heights[i] > max_h || (bold_only && heights[i] == 28)) continue;
    GFont f = fonts_get_system_font(keys[i]);
    if (text_size(s, f).w <= width) {
      *h_out = heights[i];
      return f;
    }
  }
  *h_out = 26;
  return fonts_get_system_font(FONT_KEY_LECO_26_BOLD_NUMBERS_AM_PM);
}

// Today's forecast high and low ("58°/34°"), from the daily forecast.
static void format_hilo(char *buf, size_t len, time_t now) {
  int d = now < g_wx.day0 ? 0 : (now - g_wx.day0) / 86400;
  if (!g_wx.valid || d >= WX_DAYS || g_wx.hi[d] == WX_MISSING || g_wx.lo[d] == WX_MISSING) {
    snprintf(buf, len, "--°/--°");
    return;
  }
  snprintf(buf, len, "%d°/%d°", g_wx.hi[d] - WX_TEMP_BIAS, g_wx.lo[d] - WX_TEMP_BIAS);
}

#if defined(PBL_ROUND)
// One-day dial: the hour hand, from the core to the rim at the time of day (midnight at 12 o'clock),
// in ink over a paper halo so it reads across every texture.
__attribute__((noinline)) static void draw_hand(GContext *ctx, const Geo *g, time_t now) {
  int32_t pos = slot_pos(g, now);
  if (pos < 0 || pos > g->slots * FIX) return;
  GPoint a = proj(g, pos, 0), b = proj(g, pos, g->P - 3);
  graphics_context_set_stroke_color(ctx, PAPER);
  graphics_context_set_stroke_width(ctx, 5);
  graphics_draw_line(ctx, a, b);
  graphics_context_set_stroke_color(ctx, INK);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_line(ctx, a, b);
  graphics_context_set_stroke_width(ctx, 1);
}

// Whether r touches the sun or moon on the rim (round: placed first, s_nsky of them).
static bool hits_sky(GRect r) {
  for (int i = 0; i < s_nsky; i++) {
    GRect o = s_placed[i];
    if (r.origin.x < o.origin.x + o.size.w && o.origin.x < r.origin.x + r.size.w &&
        r.origin.y < o.origin.y + o.size.h && o.origin.y < r.origin.y + r.size.h) return true;
  }
  return false;
}

static int isqrt(int v) {
  int r = 0;
  while ((r + 1) * (r + 1) <= v) r++;
  return r;
}

// Width left for a line that ends at x = xr and reaches dy rows above the centre, inside a circle
// of radius rin.
static int quarter_w(const Geo *g, int rin, int dy, int xr) {
  int half = dy < rin ? isqrt(rin * rin - dy * dy) : 0;
  return xr - (g->c.x - half) - 2;
}

// Arc: the top-left quarter holds what the core holds, right-aligned against the graph's 12 o'clock
// edge and stacked up from its 9 o'clock edge: today's weather (bottom, clear of the hub), the time,
// the date, then Bluetooth and battery. Each line gets the largest font that fits the quarter at its
// height (out to the rim, or inside the sun and moon where a line would touch one).
__attribute__((noinline)) static void draw_arc_cluster(GContext *ctx, const Geo *g, const char *time_s, const char *top,
                             const char *bottom, const char *shorter, bool bt, bool batt_on,
                             BatteryChargeState batt, int rim) {
  int cx = g->c.x, cy = g->c.y;
  // Lines may run out to the rim, except where the sun or moon sits there: a line that would touch
  // one is fitted again inside the radius they leave clear.
  int open = g->R - 4, clear = g->R - rim;
  // Clear of the graph's 12 o'clock and 9 o'clock edges by a few px; lines level with the hub end
  // short of it.
  int hub = g->core + 7;
  graphics_context_set_text_color(ctx, INK);
  // Today's weather: Gothic glyphs start ~4 px (14) / ~5 px (18) into their box.
  GFont f18 = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), f14 = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  int y = cy - 7;  // bottom of the ink so far
  const char *line = bottom;
  GFont bf = f14;
  int bh = 10;
  for (int pass = 0, rin = open; pass < 2; pass++, rin = clear) {
    line = bottom;
    bf = f14;
    bh = 10;
    if (!g->small && text_size(bottom, f18).w <= quarter_w(g, rin, cy - (y - 13), cx - hub)) {
      bf = f18;
      bh = 13;
    } else if (text_size(bottom, f14).w > quarter_w(g, rin, cy - (y - 10), cx - hub)) {
      line = shorter;
    }
    int lw = text_size(line, bf).w;
    if (!hits_sky(GRect(cx - hub - lw, y - bh, lw, bh))) break;
  }
  draw_text(ctx, line, bf, GRect(cx - hub - 120, y - bh - (bh > 10 ? 5 : 4), 120, bh + 10), GTextAlignmentRight);
  int line_left = cx - hub - text_size(line, bf).w, line_y = y - bh;  // for Bluetooth and battery below
  y -= bh + 4;
  // The time: the largest LECO that fits. Its glyphs sit ~3 px into the box.
  int xr = cx - 8, th;
  int max_h = g->small ? 28 : 38;
  GFont tf = NULL;
  for (int pass = 0, rin = open; pass < 2; pass++, rin = clear) {
    tf = time_font(time_s, quarter_w(g, rin, cy - (y - max_h), xr), max_h, &th, true);
    if (th < max_h) tf = time_font(time_s, quarter_w(g, rin, cy - (y - th), xr), th, &th, true);
    int tw = text_size(time_s, tf).w;
    if (!hits_sky(GRect(xr - tw, y - th, tw, th))) break;
  }
  draw_text(ctx, time_s, tf, GRect(xr - 140, y - th - 3, 140, th + 6), GTextAlignmentRight);
  y -= th + 4;
  // The date (or, on a flick, the place).
  GFont df = f14;
  int dh = 10;
  for (int pass = 0, rin = open; pass < 2; pass++, rin = clear) {
    df = g->small ? f14 : f18;
    dh = g->small ? 10 : 13;
    if (!g->small && text_size(top, f18).w > quarter_w(g, rin, cy - (y - dh), xr)) {
      df = f14;
      dh = 10;
    }
    int dw = text_size(top, df).w;
    if (!hits_sky(GRect(xr - dw, y - dh, dw, dh))) break;
  }
  draw_text(ctx, top, df, GRect(xr - 140, y - dh - (dh > 10 ? 5 : 4), 140, dh + 10), GTextAlignmentRight);
  y -= dh + 5;
  // Bluetooth and battery: above the date if the quarter is wide enough there (out to the rim when
  // the sun and moon aren't in the way), else at the start of the weather line.
  int w = 5 + (batt_on ? 4 + 14 : 0);
  GPoint at = GPoint(xr - w, y - 9);
  bool fits = quarter_w(g, open, cy - at.y, xr) >= w && !hits_sky(GRect(at.x - 1, at.y - 1, w + 2, 11));
  if (!fits) {
    at = GPoint(line_left - 4 - w, line_y);
    fits = at.x >= cx - isqrt(clear * clear - (cy - at.y) * (cy - at.y));
  }
  if (fits) {
    draw_bt(ctx, at, bt, INK);
    if (batt_on) draw_battery(ctx, GPoint(at.x + 9, at.y + 1), batt, INK);
  }
  // The hub: the end of the world's floor, an ink disc as the core is in the other views.
  graphics_context_set_fill_color(ctx, INK);
  graphics_fill_circle(ctx, g->c, g->core);
}

#endif

// ------------------------------------------------------------------------------------ entry

// The frame's text, shared by the drawers below.
static char time_buf[8], date_buf[16], temp_buf[8], hilo_buf[16], line_buf[64], age_buf[16];

__attribute__((noinline)) static void format_texts(time_t now, bool small_date, bool day_first) {
  struct tm *tm = localtime(&now);
  format_time(time_buf, sizeof(time_buf), tm);
  format_hilo(hilo_buf, sizeof(hilo_buf), now);
  snprintf(temp_buf, sizeof(temp_buf), g_wx.valid ? "%d°" : "--°", g_wx.now_temp);
  format_age(age_buf, sizeof(age_buf), now);
  strftime(date_buf, sizeof(date_buf), small_date ? "%a %d" : day_first ? "%a %d/%m" : "%a %m/%d", tm);
  for (char *c = date_buf; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
}

#if defined(PBL_ROUND)
// Round, before the labels: the seam, and the room the sun, moon and (arc) the time's quarter take.
__attribute__((noinline)) static void round_reserve(GContext *ctx, const Geo *g, GPoint sun, GPoint moon, int gr) {
  // The seam where the lap starts and ends: a dotted radius from the core to the rim. (On the arc,
  // the graph's own straight edges end it.)
  if (g->view != VIEW_ARC) {
    for (int y = g->c.y - g->core - 2; y > g->c.y - g->R + 3; y -= 2) graphics_draw_pixel(ctx, GPoint(g->c.x, y));
  }
  if (s_layers & LAYER_MOON) {
    place(GRect(sun.x - gr - 2, sun.y - gr - 2, 2 * gr + 5, 2 * gr + 5));
    place(GRect(moon.x - gr - 2, moon.y - gr - 2, 2 * gr + 5, 2 * gr + 5));
  }
  s_nsky = s_nplaced;
  if (g->view == VIEW_ARC) place(GRect(g->c.x - g->R, g->c.y - g->R, g->R, g->R));  // the time's quarter
}

// Round, after the labels: the sun and moon, then the core (or, on the arc, the top-left quarter).
__attribute__((noinline)) static void round_finish(GContext *ctx, const Geo *g, time_t now, bool detail, bool bt,
                                                   BatteryChargeState batt, GPoint sun, GPoint moon, int gr) {
  bool moon_on = s_layers & LAYER_MOON;
  GFont bold14 = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont bold18 = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  if (moon_on) {
    draw_sun(ctx, sun, gr);
    draw_moon(ctx, moon, gr - 1, now);
  }
  if (g->view == VIEW_ARC) {
    // Detail (a flick of the wrist) or no forecast: where it's for and how old, as in the core.
    const char *top = date_buf, *bottom = line_buf, *shorter = hilo_buf;
    if (detail || !g_wx.valid) {
      top = g_wx.valid ? g_wx.place : data_status();
      if (!top[0]) top = "No forecast";
      bottom = shorter = g_wx.valid ? age_buf : "";
    } else if (s_layers & LAYER_NOW_TEMP) {
      snprintf(line_buf, sizeof(line_buf), "%s %s", temp_buf, hilo_buf);
    } else {
      bottom = hilo_buf;
    }
    draw_arc_cluster(ctx, g, time_buf, top, bottom, shorter, bt, (s_layers & LAYER_BATTERY) && !detail, batt,
                     moon_on ? 2 * gr + 6 : 4);
    return;
  }
  // The core, inverted: date, time and today's weather in paper on an ink disc.
  GFont small = g->small ? bold14 : bold18;
  int sh = g->small ? 14 : 18;
  int r = g->core;
  graphics_context_set_fill_color(ctx, INK);
  graphics_fill_circle(ctx, g->c, r);
  graphics_context_set_text_color(ctx, PAPER);
  int th;
  GFont tf = time_font(time_buf, 2 * r - 6, g->small ? 28 : 36, &th, false);
  int ty = g->c.y - th / 2 - 3;
  draw_text(ctx, time_buf, tf, GRect(g->c.x - r, ty, 2 * r, th + 4), GTextAlignmentCenter);
  if (detail || !g_wx.valid) {
    snprintf(line_buf, sizeof(line_buf), "%s", g_wx.valid ? g_wx.place : data_status());
    draw_text(ctx, line_buf[0] ? line_buf : "No forecast", bold14, GRect(g->c.x - r + 8, ty - 15, 2 * r - 16, 16),
              GTextAlignmentCenter);
    draw_text(ctx, g_wx.valid ? age_buf : "", bold14, GRect(g->c.x - r, ty + th + 1, 2 * r, 16), GTextAlignmentCenter);
  } else {
    draw_text(ctx, date_buf, small, GRect(g->c.x - r, ty - sh + (g->small ? 1 : 0), 2 * r, sh + 4), GTextAlignmentCenter);
    if (s_layers & LAYER_NOW_TEMP) snprintf(line_buf, sizeof(line_buf), "%s %s", temp_buf, hilo_buf);
    else snprintf(line_buf, sizeof(line_buf), "%s", hilo_buf);
    draw_text(ctx, line_buf, bold14, GRect(g->c.x - r, ty + th - 1, 2 * r, 16), GTextAlignmentCenter);
  }
  // Status row along the bottom of the core: Bluetooth and battery.
  int sy = g->c.y + r - (g->small ? 11 : 13);
  bool batt_on = (s_layers & LAYER_BATTERY) && !detail;
  int w = 5 + (batt_on ? 4 + 14 : 0);
  int sx = g->c.x - w / 2;
  draw_bt(ctx, GPoint(sx, sy - 1), bt, PAPER);
  if (batt_on) draw_battery(ctx, GPoint(sx + 9, sy), batt, PAPER);
}

#endif

#if !defined(PBL_ROUND)
// Rectangular: a dense header in the original's arrangement over the world strip.
// Left: Bluetooth + battery, the temperature now, today's high/low. Right: time, moon, date.
__attribute__((noinline)) static void rect_header(GContext *ctx, const Geo *g, time_t now, bool detail, bool bt,
                                                  BatteryChargeState batt) {
  GFont bold14 = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
  GFont bold18 = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  bool moon_on = s_layers & LAYER_MOON;
  int W = g->W;
  bool big = !g->small;
  int hdr = g->top;  // header height; less under Timeline Quick View
  if (hdr >= 40) {
    int lw = big ? 70 : 54;  // left column
    draw_bt(ctx, GPoint(3, 3), bt, INK);
    if (s_layers & LAYER_BATTERY) draw_battery(ctx, GPoint(12, 4), batt, INK);
    GFont tempf = fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD);
    if (detail || !g_wx.valid) {
      snprintf(line_buf, sizeof(line_buf), "%s", g_wx.valid ? g_wx.place : data_status());
      draw_text(ctx, line_buf[0] ? line_buf : "No forecast", bold14, GRect(2, hdr - 38, W - 4, 16), GTextAlignmentLeft);
      draw_text(ctx, g_wx.valid ? age_buf : "", bold14, GRect(2, hdr - 22, W - 4, 16), GTextAlignmentLeft);
    } else {
      if (s_layers & LAYER_NOW_TEMP) {
        draw_text(ctx, temp_buf, tempf, GRect(0, big ? 10 : 7, lw, 32), GTextAlignmentCenter);
      }
      draw_text(ctx, hilo_buf, big ? bold18 : bold14, GRect(0, hdr - (big ? 26 : 20), lw, 20), GTextAlignmentCenter);
    }
    int th;
    GFont tf = time_font(time_buf, W - lw - 4, big ? 42 : 36, &th, false);
    draw_text(ctx, time_buf, tf, GRect(lw, big ? 2 : -1, W - lw - 3, th + 6), GTextAlignmentRight);
    if (!detail && g_wx.valid) {
      GFont df = big ? bold18 : bold14;
      int dy = hdr - (big ? 26 : 20);
      GSize ds = text_size(date_buf, df);
      draw_text(ctx, date_buf, df, GRect(lw, dy, W - lw - 3, 20), GTextAlignmentRight);
      if (moon_on) draw_moon(ctx, GPoint(W - 3 - ds.w - (big ? 11 : 9), dy + (big ? 11 : 9)), big ? 6 : 5, now);
    }
  } else if (s_layers & LAYER_BATTERY) {
    draw_battery(ctx, GPoint(3, 3), batt, INK);
  }
  graphics_context_set_stroke_color(ctx, INK);
  graphics_draw_line(ctx, GPoint(0, g->base), GPoint(W - 1, g->base));
}

#endif

// The geometry lives here rather than on the stack. The deepest path (labels, then the firmware's
// own text rendering) runs under terrarium_draw, and the app stack is small: overflowing it reboots
// the watch (it did on chalk). So the big drawers are noinline and never on the stack together.
static Geo s_geo;

void terrarium_draw(GContext *ctx, GRect bounds, GRect unob, time_t now, bool detail, bool bt,
                    BatteryChargeState batt) {
  layout(&s_geo, bounds, unob);
  const Geo *g = &s_geo;
  s_layers = g_settings.layers;
  // One-day dial: a single day, so no day names, daily highs & lows or midnight marks.
  if (g->view == VIEW_DAY) s_layers &= ~(LAYER_DAY_LABELS | LAYER_DAILY_HILO | LAYER_DAY_MARKS);
  bool dark = g_settings.theme == THEME_DARK;
  s_dark = dark;
  s_ink = dark ? GColorWhite : GColorBlack;
  s_paper = dark ? GColorBlack : GColorWhite;
  graphics_context_set_antialiased(ctx, false);
  graphics_context_set_fill_color(ctx, PAPER);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  bool have = g_wx.valid && sample(g, now);
  if (have) raster(ctx, g);

  format_texts(now, g->round && g->small, s_layers & LAYER_DAY_FIRST);
  graphics_context_set_stroke_color(ctx, INK);
  graphics_context_set_text_color(ctx, INK);
  s_nplaced = s_nsky = 0;
#if defined(PBL_ROUND)
  {
    // The sun and moon ride the rim where they are in the sky (see sun_angle).
    int gr = g->small ? 5 : 7;
    int rr = g->R - gr - 4;
    GRect ring = GRect(g->c.x - rr, g->c.y - rr, 2 * rr, 2 * rr);
    GPoint sun = gpoint_from_polar(ring, GOvalScaleModeFitCircle, sun_angle(now));
    GPoint moon = gpoint_from_polar(ring, GOvalScaleModeFitCircle, moon_angle(now));
    if (have) {
      round_reserve(ctx, g, sun, moon, gr);
      draw_world_marks(ctx, g);
      if (g->view == VIEW_DAY) draw_hand(ctx, g, now);
    }
    round_finish(ctx, g, now, detail, bt, batt, sun, moon, gr);
  }
#else
  rect_header(ctx, g, now, detail, bt, batt);
  if (have) draw_world_marks(ctx, g);
#endif
}

void terrarium_init(void) {
}

void terrarium_deinit(void) {
}
