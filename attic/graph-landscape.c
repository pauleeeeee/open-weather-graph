#include "graph.h"
#include "data.h"

// ---------------------------------------------------------------------------------------------
// The face is a landscape. Temperature is terrain height, lit from above by a gradient that fades
// into the ground. Clouds bank above a baseline, rain and snow fall from them onto the terrain, and
// wind streaks across the top of the sky as a zigzag whose amplitude is the gust speed.
//
// Rectangular screens read left to right; on a 144 px screen the default 6-day forecast is exactly
// one hour per pixel column and (when the week's range fits) one degree per pixel row.
// Round screens wrap the same landscape around a little planet: "now" at 12 o'clock, one lap
// clockwise = the whole forecast, terrain rising outward from the core where the time lives.
// ---------------------------------------------------------------------------------------------

#define MAX_SAMPLES PBL_IF_ROUND_ELSE(720, 200)
#define SAMPLE_FIX 16  // sub-sample precision for positions between samples

typedef struct {
  bool round;
  GPoint c;          // round: centre
  int16_t outer;     // round: outer radius painted; rect: top y of the graph area
  int16_t base;      // round: baseline radius; rect: baseline y
  int16_t inner;     // round: radius where the ground fades out; rect: bottom y of the fill
  int16_t x0, w;     // rect: horizontal extent
  int16_t wind_off, wind_amp;
  int16_t cloud_len;
  int16_t temp_top, temp_bot;  // depth below the baseline of the warmest / coldest point
  int16_t label_depth;
  int n;
} Geom;

// Per-sample values for the visible window, recomputed each draw.
static int16_t s_depth[MAX_SAMPLES];  // temperature line depth below baseline, px; -1 = no data
static int8_t s_temp[MAX_SAMPLES];
static uint8_t s_cloud[MAX_SAMPLES], s_pop[MAX_SAMPLES], s_ptype[MAX_SAMPLES], s_gust[MAX_SAMPLES];
static uint8_t s_sky[MAX_SAMPLES];      // 0 night, 1 twilight, 2 day
// Surface material as a blend: 0 snow .. 16 grass .. 32 sand, dithered across the transitions so
// the snowline and the desert edge fade in rather than cutting hard radial wedges.
static uint8_t s_surface[MAX_SAMPLES];

static GFont s_font_tiny;

enum { SKY_NIGHT = 0, SKY_TWILIGHT = 1, SKY_DAY = 2 };
#define SURF_BLEND_DEG 3  // degrees either side of freezing / hot over which materials blend

static uint8_t surface_level(int t, int freezing, int hot) {
  int lo = freezing - SURF_BLEND_DEG, hi = freezing + SURF_BLEND_DEG;
  if (t <= lo) return 0;
  if (t < hi) return (t - lo) * 16 / (hi - lo);
  lo = hot - SURF_BLEND_DEG;
  hi = hot + SURF_BLEND_DEG;
  if (t <= lo) return 16;
  if (t < hi) return 16 + (t - lo) * 16 / (hi - lo);
  return 32;
}

// ------------------------------------------------------------------------------------ palettes

static const Palette PAL_CLASSIC = {
  .bg = {GColorBlackARGB8}, .fg = {GColorWhiteARGB8},
  .dim = {PBL_IF_COLOR_ELSE(GColorLightGrayARGB8, GColorWhiteARGB8)},
  .line = {GColorWhiteARGB8},
#if defined(PBL_COLOR)
  .ramp = {{GColorWhiteARGB8}, {GColorLightGrayARGB8}, {GColorDarkGrayARGB8}, {GColorBlackARGB8}}, .ramp_n = 4,
  .sky_night = {GColorBlackARGB8}, .sky_twilight = {GColorBlackARGB8}, .sky_day = {GColorBlackARGB8},
#else
  .ramp = {{GColorWhiteARGB8}, {GColorBlackARGB8}}, .ramp_n = 2,
  .sky_night = {GColorBlackARGB8}, .sky_twilight = {GColorBlackARGB8}, .sky_day = {GColorWhiteARGB8},
#endif
  .sky_dither = 1,
  .cloud = {GColorWhiteARGB8}, .rain = {GColorWhiteARGB8}, .snow = {GColorWhiteARGB8},
  .storm = {GColorWhiteARGB8}, .wind = {GColorWhiteARGB8},
};

static const Palette PAL_PAPER = {
  .bg = {GColorWhiteARGB8}, .fg = {GColorBlackARGB8},
  .dim = {PBL_IF_COLOR_ELSE(GColorDarkGrayARGB8, GColorBlackARGB8)},
  .line = {GColorBlackARGB8},
#if defined(PBL_COLOR)
  .ramp = {{GColorBlackARGB8}, {GColorDarkGrayARGB8}, {GColorLightGrayARGB8}, {GColorWhiteARGB8}}, .ramp_n = 4,
  .sky_night = {GColorWhiteARGB8}, .sky_twilight = {GColorWhiteARGB8}, .sky_day = {GColorWhiteARGB8},
#else
  .ramp = {{GColorBlackARGB8}, {GColorWhiteARGB8}}, .ramp_n = 2,
  .sky_night = {GColorWhiteARGB8}, .sky_twilight = {GColorWhiteARGB8}, .sky_day = {GColorBlackARGB8},
#endif
  .sky_dither = 1,
  .cloud = {GColorBlackARGB8}, .rain = {GColorBlackARGB8}, .snow = {GColorBlackARGB8},
  .storm = {GColorBlackARGB8}, .wind = {GColorBlackARGB8},
};

#if defined(PBL_COLOR)
static const Palette PAL_LANDSCAPE = {
  .bg = {GColorBlackARGB8}, .fg = {GColorWhiteARGB8}, .dim = {GColorLightGrayARGB8},
  .line = {GColorWhiteARGB8},
  .ramp = {{GColorIslamicGreenARGB8}, {GColorDarkGreenARGB8}, {GColorBlackARGB8}}, .ramp_n = 3,
  .sky_night = {GColorOxfordBlueARGB8}, .sky_twilight = {GColorImperialPurpleARGB8},
  .sky_day = {GColorCobaltBlueARGB8},
  .cloud = {GColorWhiteARGB8}, .rain = {GColorCelesteARGB8}, .snow = {GColorWhiteARGB8},
  .storm = {GColorYellowARGB8}, .wind = {GColorLightGrayARGB8},
  .landscape = true,
};

static const Palette PAL_EMBER = {
  .bg = {GColorBlackARGB8}, .fg = {GColorWhiteARGB8}, .dim = {GColorRajahARGB8},
  .line = {GColorPastelYellowARGB8},
  .ramp = {{GColorChromeYellowARGB8}, {GColorOrangeARGB8}, {GColorRedARGB8}, {GColorBulgarianRoseARGB8},
           {GColorBlackARGB8}}, .ramp_n = 5,
  .sky_night = {GColorBlackARGB8}, .sky_twilight = {GColorImperialPurpleARGB8},
  .sky_day = {GColorBulgarianRoseARGB8},
  .cloud = {GColorMelonARGB8}, .rain = {GColorPictonBlueARGB8}, .snow = {GColorWhiteARGB8},
  .storm = {GColorYellowARGB8}, .wind = {GColorRajahARGB8},
};

static const Palette PAL_OCEAN = {
  .bg = {GColorBlackARGB8}, .fg = {GColorWhiteARGB8}, .dim = {GColorCelesteARGB8},
  .line = {GColorCelesteARGB8},
  .ramp = {{GColorCelesteARGB8}, {GColorPictonBlueARGB8}, {GColorCobaltBlueARGB8}, {GColorOxfordBlueARGB8},
           {GColorBlackARGB8}}, .ramp_n = 5,
  .sky_night = {GColorBlackARGB8}, .sky_twilight = {GColorImperialPurpleARGB8},
  .sky_day = {GColorOxfordBlueARGB8},
  .cloud = {GColorWhiteARGB8}, .rain = {GColorElectricBlueARGB8}, .snow = {GColorWhiteARGB8},
  .storm = {GColorYellowARGB8}, .wind = {GColorCelesteARGB8},
};

// Landscape terrain: the surface material decides the strata colors.
static const GColor LAND_SNOW[] = {{GColorWhiteARGB8}, {GColorLightGrayARGB8}, {GColorDarkGrayARGB8},
                                   {GColorBlackARGB8}};
static const GColor LAND_GRASS[] = {{GColorGreenARGB8}, {GColorIslamicGreenARGB8}, {GColorDarkGreenARGB8},
                                    {GColorBlackARGB8}};
static const GColor LAND_SAND[] = {{GColorChromeYellowARGB8}, {GColorWindsorTanARGB8},
                                   {GColorBulgarianRoseARGB8}, {GColorBlackARGB8}};
#endif

const Palette *graph_palette(void) {
  switch (g_settings.theme) {
    case THEME_PAPER: return &PAL_PAPER;
#if defined(PBL_COLOR)
    case THEME_LANDSCAPE: return &PAL_LANDSCAPE;
    case THEME_EMBER: return &PAL_EMBER;
    case THEME_OCEAN: return &PAL_OCEAN;
#endif
    default: return &PAL_CLASSIC;
  }
}

// ------------------------------------------------------------------------------------ dithering

static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

static inline GColor mix(GColor a, GColor b, int t16, int x, int y) {
  return t16 > BAYER[y & 3][x & 3] ? b : a;
}

// t in 0..256 along a ramp of n colors.
static inline GColor ramp_at(const GColor *ramp, int n, int t, int x, int y) {
  if (t <= 0) return ramp[0];
  int span = (n - 1) * 16;
  int pos = t * span / 256;
  if (pos >= span) return ramp[n - 1];
  return mix(ramp[pos / 16], ramp[pos / 16 + 1], pos % 16, x, y);
}

static inline void fb_put(GBitmapDataRowInfo *row, int x, GColor c) {
  if (x < row->min_x || x > row->max_x) return;
#if defined(PBL_COLOR)
  row->data[x] = c.argb;
#else
  uint8_t bit = 1 << (x & 7);
  if (gcolor_equal(c, GColorWhite)) row->data[x >> 3] |= bit;
  else row->data[x >> 3] &= ~bit;
#endif
}

static int32_t isqrt(int32_t n) {
  if (n < 2) return n < 0 ? 0 : n;
  int32_t x = n, y = (x + 1) / 2;
  while (y < x) {
    x = y;
    y = (x + n / x) / 2;
  }
  return x;
}

// ------------------------------------------------------------------------------------ geometry

static Geom layout(GRect bounds, GRect unob) {
  Geom g = {0};
#if defined(PBL_ROUND)
  int R = bounds.size.w < bounds.size.h ? bounds.size.w / 2 : bounds.size.h / 2;
  g.round = true;
  g.c = grect_center_point(&bounds);
  g.outer = R;
  // From the bezel inward: day labels, wind, cloud bank, baseline, terrain, the core.
  g.base = R * 76 / 100;
  g.wind_off = R * 10 / 100;
  g.wind_amp = R * 4 / 100;
  g.cloud_len = R * 8 / 100;
  g.temp_top = R * 3 / 100;
  g.temp_bot = R * 33 / 100;
  g.inner = R * 40 / 100;
  g.label_depth = -(R - 8 - g.base);  // negative depth = above the baseline, on the bezel
  // One sample per pixel of baseline circumference (2*pi*r ~= 710/113 * r).
  g.n = g.base * 710 / 113;
  if (g.n > MAX_SAMPLES) g.n = MAX_SAMPLES;
  (void)unob;
#else
  // Proportions of the original 144x168 layout: graph area starts at y=50 and is 118 px tall.
  int H = bounds.size.h;
  int top = H * 50 / 168;
  int G = unob.size.h - top;
  if (G < 60) G = 60;
  g.x0 = bounds.origin.x;
  g.w = bounds.size.w;
  g.outer = top;
  g.base = top + G * 30 / 118;
  g.wind_off = G * 21 / 118;
  g.wind_amp = G * 8 / 118;
  g.cloud_len = G * 10 / 118;
  g.temp_top = G * 10 / 118;
  g.temp_bot = G * 65 / 118;
  g.inner = g.base + g.temp_bot;
  g.label_depth = G * 60 / 118;
  g.n = g.w > MAX_SAMPLES ? MAX_SAMPLES : g.w;
#endif
  return g;
}

// Sample position (in 1/SAMPLE_FIX samples) + height above baseline -> screen point.
static GPoint proj(const Geom *g, int32_t pos, int h) {
  if (g->round) {
    int32_t a = pos * (TRIG_MAX_ANGLE / SAMPLE_FIX) / g->n;
    int r = g->base + h;
    return GPoint(g->c.x + sin_lookup(a) * r / TRIG_MAX_RATIO, g->c.y - cos_lookup(a) * r / TRIG_MAX_RATIO);
  }
  return GPoint(g->x0 + pos * g->w / (g->n * SAMPLE_FIX), g->base - h);
}

// ------------------------------------------------------------------------------------ sampling

static int lerp8(const uint8_t *a, int i, int fr) {
  uint8_t v0 = a[i], v1 = (i + 1 < WX_HOURS) ? a[i + 1] : WX_MISSING;
  if (v0 == WX_MISSING) return v1 == WX_MISSING ? -1 : v1;
  if (v1 == WX_MISSING) return v0;
  return v0 + ((v1 - v0) * fr) / 16;
}

static int sky_at(time_t t) {
  int32_t since = t - g_wx.day0;
  if (since < 0) return SKY_DAY;
  int d = since / 86400;
  if (d >= WX_DAYS) return SKY_DAY;
  int minute = (since % 86400) / 60;
  int sr = g_wx.sunrise[d], ss = g_wx.sunset[d];
  if (sr == 0 && ss == 0) return SKY_DAY;
  if ((minute > sr - 30 && minute < sr + 30) || (minute > ss - 30 && minute < ss + 30)) return SKY_TWILIGHT;
  return (minute > sr && minute < ss) ? SKY_DAY : SKY_NIGHT;
}

// Fills the s_* arrays for the window [now, now + horizon). Returns false if nothing is drawable.
static bool sample(const Geom *g, time_t now, int *tmin_out, int *tmax_out) {
  int32_t span = g_settings.horizon_days * 86400;
  int tmin = 1000, tmax = -1000;
  int freezing = g_wx.unit == 'C' ? 0 : 32, hot = g_wx.unit == 'C' ? 30 : 86;
  for (int i = 0; i < g->n; i++) {
    time_t t = now + (int32_t)((int64_t)span * i / g->n);
    int32_t hf = (t - g_wx.start) * 16 / 3600;  // 1/16 hour units
    if (hf < 0) hf = 0;
    int idx = hf / 16, fr = hf % 16;
    s_depth[i] = -1;
    s_cloud[i] = s_pop[i] = s_ptype[i] = s_gust[i] = 0;
    s_sky[i] = sky_at(t);
    if (idx >= WX_HOURS) continue;
    int tv = lerp8(g_wx.temp, idx, fr);
    if (tv < 0) continue;
    s_temp[i] = tv - WX_TEMP_BIAS;
    s_depth[i] = 0;  // real value computed once the range is known
    int c = lerp8(g_wx.cloud, idx, fr), p = lerp8(g_wx.pop, idx, fr), w = lerp8(g_wx.gust, idx, fr);
    s_cloud[i] = c < 0 ? 0 : c;
    s_pop[i] = p < 0 ? 0 : p;
    s_gust[i] = w < 0 ? 0 : w;
    uint8_t pt = g_wx.ptype[fr < 8 || idx + 1 >= WX_HOURS ? idx : idx + 1];
    s_ptype[i] = pt == WX_MISSING ? 0 : pt;
    s_surface[i] = surface_level(s_temp[i], freezing, hot);
    if (s_temp[i] < tmin) tmin = s_temp[i];
    if (s_temp[i] > tmax) tmax = s_temp[i];
  }
  if (tmax < tmin) return false;

  // One pixel per degree F (1.8 px per degree C) when the range fits, centred in the band;
  // otherwise squeeze the whole range into the band.
  int band = g->temp_bot - g->temp_top;
  int range = tmax - tmin;
  // The original's 55 px band is the reference for "one pixel per degree F"; a mild week may
  // stretch up to twice that so the terrain still has some relief.
  int unit16 = (g_wx.unit == 'C' ? 29 : 16) * band / 55;
  if (unit16 < 8) unit16 = 8;
  int ppd16 = range > 0 ? band * 16 / range : unit16;
  if (ppd16 > unit16 * 2) ppd16 = unit16 * 2;
  int pad = (band - range * ppd16 / 16) / 2;
  for (int i = 0; i < g->n; i++) {
    if (s_depth[i] < 0) continue;
    s_depth[i] = g->temp_top + pad + (tmax - s_temp[i]) * ppd16 / 16;
  }
  *tmin_out = tmin;
  *tmax_out = tmax;
  return true;
}

// ------------------------------------------------------------------------------------ fill pass

static inline GColor sky_color(const Palette *p, int sky, int x, int y) {
#if defined(PBL_COLOR)
  (void)x; (void)y;
  return sky == SKY_DAY ? p->sky_day : sky == SKY_TWILIGHT ? p->sky_twilight : p->sky_night;
#else
  // B&W: daylight is a sparse sprinkle of lit pixels (1 in 16), twilight half that.
  if (sky == SKY_NIGHT || p->sky_dither == 0) return p->bg;
  bool lit = (y & 3) == 0 && ((x + ((y >> 2) & 1) * 2) & 3) == 0;
  if (sky == SKY_TWILIGHT) lit = lit && (((x >> 2) + (y >> 2)) & 1) == 0;
  return lit ? p->sky_day : p->bg;
#endif
}

// Color of a terrain pixel. `t` runs 0..256 from the warmest point of the band to where the ground
// fades out (absolute gradient: warm peaks glow), `depth` = px below the terrain line (landscape strata).
static inline GColor ground_color(const Palette *p, const Geom *g, int s, int t, int depth, int x, int y) {
#if defined(PBL_COLOR)
  if (p->landscape) {
    int v = s_surface[s];
    const GColor *strata = v < 16 ? (v > BAYER[y & 3][x & 3] ? LAND_GRASS : LAND_SNOW)
                                  : (v - 16 > BAYER[y & 3][x & 3] ? LAND_SAND : LAND_GRASS);
    int fade = g->temp_bot - g->temp_top;
    return ramp_at(strata, 4, depth * 256 / (fade > 0 ? fade : 1), x, y);
  }
#endif
  (void)g; (void)s; (void)depth;
  return ramp_at(p->ramp, p->ramp_n, t, x, y);
}

static void fill_round(GContext *ctx, const Geom *g, const Palette *p, bool daylight) {
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) return;
  GRect fbb = gbitmap_get_bounds(fb);
  int r_out = g->outer, r_in = g->inner;
  int warm_r = g->base - g->temp_top;
  int span = warm_r - r_in > 0 ? warm_r - r_in : 1;
  for (int y = g->c.y - r_out; y <= g->c.y + r_out; y++) {
    if (y < fbb.origin.y || y >= fbb.origin.y + fbb.size.h) continue;
    GBitmapDataRowInfo row = gbitmap_get_data_row_info(fb, y);
    int dy = y - g->c.y;
    int half = isqrt(r_out * r_out - dy * dy);
    int x_start = g->c.x - half, x_end = g->c.x + half;
    if (x_start < row.min_x) x_start = row.min_x;
    if (x_end > row.max_x) x_end = row.max_x;
    int r = isqrt((x_start - g->c.x) * (x_start - g->c.x) + dy * dy);
    for (int x = x_start; x <= x_end; x++) {
      int dx = x - g->c.x;
      int d2 = dx * dx + dy * dy;
      // Radius changes by at most one per step along a row, so track it instead of a sqrt per pixel.
      while ((r + 1) * (r + 1) <= d2) r++;
      while (r > 0 && r * r > d2) r--;
      if (r < r_in || r > r_out) continue;
      int32_t a = atan2_lookup(dx, -dy);  // 0 at 12 o'clock, increasing clockwise
      int s = (int)(((int64_t)a * g->n) / TRIG_MAX_ANGLE);
      if (s >= g->n) s = g->n - 1;
      int line_r = s_depth[s] < 0 ? -1 : g->base - s_depth[s];
      if (r > line_r) {
        if (daylight) fb_put(&row, x, sky_color(p, s_sky[s], x, y));
      } else {
        fb_put(&row, x, ground_color(p, g, s, (warm_r - r) * 256 / span, line_r - r, x, y));
      }
    }
  }
  graphics_release_frame_buffer(ctx, fb);
}

static void fill_rect(GContext *ctx, const Geom *g, const Palette *p, bool daylight) {
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) return;
  GRect fbb = gbitmap_get_bounds(fb);
  int top = g->outer, bottom = g->inner;
  int warm_y = g->base + g->temp_top;
  int span = bottom - warm_y > 0 ? bottom - warm_y : 1;
  for (int y = top; y <= bottom; y++) {
    if (y < fbb.origin.y || y >= fbb.origin.y + fbb.size.h) continue;
    GBitmapDataRowInfo row = gbitmap_get_data_row_info(fb, y);
    for (int x = g->x0; x < g->x0 + g->w; x++) {
      int s = (x - g->x0) * g->n / g->w;
      int line_y = s_depth[s] < 0 ? bottom + 1 : g->base + s_depth[s];
      if (y < line_y) {
        if (daylight) fb_put(&row, x, sky_color(p, s_sky[s], x, y));
      } else {
        fb_put(&row, x, ground_color(p, g, s, (y - warm_y) * 256 / span, y - line_y, x, y));
      }
    }
  }
  graphics_release_frame_buffer(ctx, fb);
}

// ------------------------------------------------------------------------------------ strokes

static void draw_clouds(GContext *ctx, const Geom *g, const Palette *p) {
  graphics_context_set_stroke_color(ctx, p->cloud);
  graphics_context_set_stroke_width(ctx, 1);
  for (int i = 0; i < g->n; i++) {
    if (s_depth[i] < 0 || s_cloud[i] < 5) continue;
    int len = (s_cloud[i] * g->cloud_len + 50) / 100;
    if (len < 1) continue;
    graphics_draw_line(ctx, proj(g, i * SAMPLE_FIX, 1), proj(g, i * SAMPLE_FIX, len));
  }
}

// Rain falls from the cloud base to the terrain as dashes (2 on, 2 off), snow as dots. The chance
// of precipitation is how many streaks fall: 30% is a sparse drizzle, 100% a solid curtain.
static void draw_precip(GContext *ctx, const Geom *g, const Palette *p) {
  for (int i = 0; i < g->n; i++) {
    if (s_depth[i] < 0 || s_ptype[i] == PRECIP_NONE || s_pop[i] == 0) continue;
    if ((i * 73 + 17) % 100 >= s_pop[i]) continue;
    int period, on;
    GColor c;
    switch (s_ptype[i]) {
      case PRECIP_SNOW: period = 2; on = 1; c = p->snow; break;
      case PRECIP_MIX: period = 3; on = 1; c = p->snow; break;
      case PRECIP_STORM: period = 4; on = 3; c = p->storm; break;
      default: period = 4; on = 2; c = p->rain; break;
    }
    graphics_context_set_stroke_color(ctx, c);
    int len = s_depth[i] - 2;
    for (int k = 2; k <= len; k++) {
      if ((k + i) % period < on) graphics_draw_pixel(ctx, proj(g, i * SAMPLE_FIX, -k));
    }
  }
}

static void draw_wind(GContext *ctx, const Geom *g, const Palette *p) {
  graphics_context_set_stroke_color(ctx, p->wind);
  graphics_context_set_stroke_width(ctx, 1);
  GPoint prev = GPointZero;
  bool have_prev = false;
  for (int i = 0; i < g->n; i++) {
    if (s_depth[i] < 0) {
      have_prev = false;
      continue;
    }
    // Calm (< 10 km/h) is a flat line; the zigzag reaches full height at 80 km/h gusts.
    int gust = s_gust[i] > 80 ? 80 : s_gust[i];
    int a = gust < 10 ? 0 : (gust * g->wind_amp + 40) / 80;
    GPoint pt = proj(g, i * SAMPLE_FIX, g->wind_off + ((i & 1) ? a : -a));
    if (have_prev) graphics_draw_line(ctx, prev, pt);
    prev = pt;
    have_prev = true;
  }
}

static GColor surface_line_color(const Palette *p, int s) {
#if defined(PBL_COLOR)
  if (p->landscape) {
    return s_surface[s] < 8 ? GColorWhite : s_surface[s] > 24 ? GColorYellow : GColorGreen;
  }
#endif
  (void)s;
  return p->line;
}

static void draw_temp_line(GContext *ctx, const Geom *g, const Palette *p) {
  graphics_context_set_stroke_width(ctx, 1);
  for (int i = 0; i + 1 < g->n; i++) {
    if (s_depth[i] < 0 || s_depth[i + 1] < 0) continue;
    graphics_context_set_stroke_color(ctx, surface_line_color(p, i));
    graphics_draw_line(ctx, proj(g, i * SAMPLE_FIX, -s_depth[i]), proj(g, (i + 1) * SAMPLE_FIX, -s_depth[i + 1]));
  }
  if (g->round && s_depth[g->n - 1] >= 0 && s_depth[0] >= 0) {
    // The lap's seam at 12 o'clock: the far end of the forecast meets "now".
    graphics_context_set_stroke_color(ctx, p->dim);
    graphics_draw_line(ctx, proj(g, 0, -s_depth[0]), proj(g, 0, -s_depth[g->n - 1]));
  }
}

static const char *const DAY_LETTERS[] = {"S", "M", "T", "W", "T", "F", "S"};

static void draw_day_labels(GContext *ctx, const Geom *g, const Palette *p, time_t now, bool hilo) {
  int32_t span = g_settings.horizon_days * 86400;
  int first = (now - g_wx.day0) / 86400;
  if (now < g_wx.day0) first = -1;
  graphics_context_set_text_color(ctx, p->fg);
  graphics_context_set_stroke_color(ctx, p->dim);
  for (int d = first; d <= first + 7; d++) {
    time_t seg_start = g_wx.day0 + d * 86400, seg_end = seg_start + 86400;
    if (seg_start > now && seg_start < now + span) {
      // Midnight tick: on the bezel for round screens, on the baseline for rectangular ones.
      int32_t pos = (int32_t)((int64_t)(seg_start - now) * g->n * SAMPLE_FIX / span);
      if (g->round) graphics_draw_line(ctx, proj(g, pos, -g->label_depth - 4), proj(g, pos, -g->label_depth + 6));
      else graphics_draw_line(ctx, proj(g, pos, 3), proj(g, pos, -1));
    }
    time_t a = seg_start < now ? now : seg_start;
    time_t b = seg_end > now + span ? now + span : seg_end;
    if (b - a < 86400 / 3) continue;  // too little of this day showing to label it
    // (a + b) / 2 would overflow 32-bit time_t.
    int32_t mid = (int32_t)((int64_t)(a - now + (b - a) / 2) * g->n * SAMPLE_FIX / span);
    struct tm *tm = localtime(&seg_start);
    int wday = tm->tm_wday;
    static char buf[16];
    bool has_hilo = hilo && d >= 0 && d < WX_DAYS && g_wx.hi[d] != WX_MISSING;
    int hi = has_hilo ? g_wx.hi[d] - WX_TEMP_BIAS : 0, lo = has_hilo ? g_wx.lo[d] - WX_TEMP_BIAS : 0;
    GPoint c = proj(g, mid, -g->label_depth);
    GRect box;
    if (g->round) {
      // One line on the bezel, "T 15/10", on a chip of background color. Labels near 3 and 9
      // o'clock are pulled inward by half their width so the round screen edge doesn't clip them.
      if (has_hilo) snprintf(buf, sizeof(buf), "%s %d/%d", DAY_LETTERS[wday], hi, lo);
      else snprintf(buf, sizeof(buf), "%s", DAY_LETTERS[wday]);
      GSize ts = graphics_text_layout_get_content_size(buf, s_font_tiny, GRect(0, 0, 80, 12),
                                                       GTextOverflowModeWordWrap, GTextAlignmentCenter);
      int32_t ang = mid * (TRIG_MAX_ANGLE / SAMPLE_FIX) / g->n;
      int32_t sx = sin_lookup(ang);
      if (sx < 0) sx = -sx;
      int inset = (ts.w / 2 + 3) * sx / TRIG_MAX_RATIO;
      c = proj(g, mid, -g->label_depth - inset);
      GRect chip = GRect(c.x - ts.w / 2 - 3, c.y - 6, ts.w + 6, 12);
      graphics_context_set_fill_color(ctx, p->bg);
      graphics_fill_rect(ctx, chip, 3, GCornersAll);
      box = GRect(chip.origin.x, chip.origin.y + 1, chip.size.w, 12);
    } else {
      // The original's stacked column: letter, high, low.
      if (has_hilo) snprintf(buf, sizeof(buf), "%s\n%d\n%d", DAY_LETTERS[wday], hi, lo);
      else snprintf(buf, sizeof(buf), "%s", DAY_LETTERS[wday]);
      int lines = has_hilo ? 3 : 1;
      box = GRect(c.x - 12, c.y - 2, 24, lines * 9 + 4);
    }
    graphics_draw_text(ctx, buf, s_font_tiny, box, GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
  }
}

static void draw_now_marker(GContext *ctx, const Geom *g, const Palette *p, bool stale) {
  if (!g->round) return;
  GPoint tip = GPoint(g->c.x, g->c.y - g->outer + 7);
  GPathInfo info = {3, (GPoint[]){{tip.x - 4, tip.y - 6}, {tip.x + 4, tip.y - 6}, tip}};
  GPath *path = gpath_create(&info);
  if (stale) {
    graphics_context_set_stroke_color(ctx, p->fg);
    gpath_draw_outline(ctx, path);
  } else {
    graphics_context_set_fill_color(ctx, p->fg);
    gpath_draw_filled(ctx, path);
  }
  gpath_destroy(path);
}

// ------------------------------------------------------------------------------------ widgets

// The moon as seen from the forecast's hemisphere, lit portion drawn row by row.
static void draw_moon(GContext *ctx, GPoint c, int m, time_t now, const Palette *p) {
  const int32_t synodic = 2551443;  // 29.530589 days in seconds
  int32_t age = (now - 947182440) % synodic;  // seconds since the new moon of 2000-01-06 18:14 UTC
  if (age < 0) age += synodic;
  int32_t angle = (int32_t)((int64_t)age * TRIG_MAX_ANGLE / synodic);
  int32_t k = cos_lookup(angle);
  bool waxing = age < synodic / 2;
  graphics_context_set_fill_color(ctx, PBL_IF_COLOR_ELSE(GColorDarkGray, p->bg));
  graphics_fill_circle(ctx, c, m);
  graphics_context_set_stroke_color(ctx, p->fg);
  for (int yy = -m; yy <= m; yy++) {
    int w = isqrt(m * m - yy * yy);
    int term = w * k / TRIG_MAX_RATIO;
    int x1 = waxing ? term : -w, x2 = waxing ? w : -term;
    if (g_wx.south) {
      int t = -x1;
      x1 = -x2;
      x2 = t;
    }
    if (x2 > x1) graphics_draw_line(ctx, GPoint(c.x + x1, c.y + yy), GPoint(c.x + x2, c.y + yy));
  }
#if !defined(PBL_COLOR)
  graphics_draw_circle(ctx, c, m);
#endif
}

static void draw_battery(GContext *ctx, GRect r, BatteryChargeState b, const Palette *p) {
  graphics_context_set_stroke_color(ctx, p->dim);
  graphics_draw_rect(ctx, r);
  graphics_draw_line(ctx, GPoint(r.origin.x + r.size.w, r.origin.y + 1),
                     GPoint(r.origin.x + r.size.w, r.origin.y + r.size.h - 2));
  int w = (r.size.w - 2) * b.charge_percent / 100;
  graphics_context_set_fill_color(ctx, b.charge_percent <= 20 ? PBL_IF_COLOR_ELSE(GColorRed, p->fg) : p->fg);
  graphics_fill_rect(ctx, GRect(r.origin.x + 1, r.origin.y + 1, w, r.size.h - 2), 0, GCornerNone);
}

// Bluetooth rune with a strike-through, shown only while the phone is away.
static void draw_bt_off(GContext *ctx, GPoint o, const Palette *p) {
  graphics_context_set_stroke_color(ctx, p->fg);
  GPoint pts[] = {{0, 3}, {6, 9}, {3, 12}, {3, 0}, {6, 3}, {0, 9}};
  for (int i = 0; i + 1 < 6; i++) {
    graphics_draw_line(ctx, GPoint(o.x + pts[i].x, o.y + pts[i].y), GPoint(o.x + pts[i + 1].x, o.y + pts[i + 1].y));
  }
  graphics_context_set_stroke_color(ctx, PBL_IF_COLOR_ELSE(GColorRed, p->fg));
  graphics_draw_line(ctx, GPoint(o.x - 2, o.y + 12), GPoint(o.x + 8, o.y));
}

static void format_time(char *buf, size_t len, struct tm *tm) {
  bool lead = g_settings.layers & LAYER_LEADING_ZERO;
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

static int today_index(time_t now) {
  if (now < g_wx.day0) return -1;
  int d = (now - g_wx.day0) / 86400;
  return d < WX_DAYS ? d : -1;
}

static void draw_text(GContext *ctx, const char *s, const char *font_key, GRect r, GTextAlignment al) {
  graphics_draw_text(ctx, s, fonts_get_system_font(font_key), r, GTextOverflowModeTrailingEllipsis, al, NULL);
}

// Header / centre: time, date, current temperature, today's high/low, moon, battery, phone link.
static void draw_info(GContext *ctx, const Geom *g, GRect bounds, time_t now, bool detail, bool bt,
                      BatteryChargeState batt, const Palette *p, int tmin, int tmax) {
  struct tm *tm = localtime(&now);
  static char time_buf[8], date_buf[16], temp_buf[12], hilo_buf[16], age_buf[16];
  format_time(time_buf, sizeof(time_buf), tm);
  strftime(date_buf, sizeof(date_buf), "%a %m/%d", tm);
  int d = today_index(now);
  bool have = g_wx.valid;
  snprintf(temp_buf, sizeof(temp_buf), have ? "%d°" : "--°", g_wx.now_temp);
  if (have && d >= 0 && g_wx.hi[d] != WX_MISSING) {
    snprintf(hilo_buf, sizeof(hilo_buf), "%d°/%d°", g_wx.hi[d] - WX_TEMP_BIAS, g_wx.lo[d] - WX_TEMP_BIAS);
  } else {
    snprintf(hilo_buf, sizeof(hilo_buf), "--/--");
  }
  format_age(age_buf, sizeof(age_buf), now);
  bool show_temp = g_settings.layers & LAYER_NOW_TEMP;
  graphics_context_set_text_color(ctx, p->fg);

  if (g->round) {
    // Everything stacks inside the planet's core.
    int cx = g->c.x, cy = g->c.y, r = g->inner;
    bool big = r >= 50;
    const char *time_font = big ? FONT_KEY_BITHAM_42_LIGHT : FONT_KEY_LECO_28_LIGHT_NUMBERS;
    int time_h = big ? 42 : 28;
    int time_y = cy - time_h / 2 - (big ? 10 : 6);
    // The ground has faded to black near the core, so the time may spill a little past it.
    draw_text(ctx, time_buf, time_font, GRect(cx - r - 14, time_y, 2 * r + 28, time_h + 6), GTextAlignmentCenter);
    const char *small = big ? FONT_KEY_GOTHIC_18_BOLD : FONT_KEY_GOTHIC_14_BOLD;
    int small_h = big ? 18 : 14;
    if (detail) {
      graphics_context_set_text_color(ctx, p->dim);
      draw_text(ctx, have ? g_wx.place : "No forecast", FONT_KEY_GOTHIC_14, GRect(cx - r + 6, time_y - 16, 2 * r - 12, 16),
                GTextAlignmentCenter);
      graphics_context_set_text_color(ctx, p->fg);
    } else {
      draw_text(ctx, date_buf, small, GRect(cx - r, time_y - small_h + (big ? 2 : 0), 2 * r, small_h + 4),
                GTextAlignmentCenter);
    }
    int row_y = time_y + time_h + (big ? 4 : 1);
    if (detail) {
      static char line[48];
      snprintf(line, sizeof(line), have ? "%s  %d…%d°" : "%s", age_buf, tmin, tmax);
      draw_text(ctx, have ? line : data_status(), FONT_KEY_GOTHIC_14, GRect(cx - r, row_y, 2 * r, 16), GTextAlignmentCenter);
    } else {
      bool moon = g_settings.layers & LAYER_MOON;
      int m = big ? 6 : 4;
      if (show_temp) {
        draw_text(ctx, temp_buf, small, GRect(cx - r, row_y - 2, r - (moon ? m + 3 : 2), small_h + 4), GTextAlignmentRight);
      }
      if (g_settings.layers & LAYER_HILO) {
        draw_text(ctx, hilo_buf, big ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_09,
                  GRect(cx + (moon ? m + 3 : 2), row_y + (big ? 2 : 1), r, 16), GTextAlignmentLeft);
      }
      if (moon) draw_moon(ctx, GPoint(cx, row_y + small_h / 2 + 2), m, now, p);
    }
    int by = row_y + small_h + (big ? 6 : 3);
    if (g_settings.layers & LAYER_BATTERY) draw_battery(ctx, GRect(cx - 8, by, 15, 6), batt, p);
    if (!bt) draw_bt_off(ctx, GPoint(cx + 12, by - 4), p);
    return;
  }

  // Rectangular header, following the original layout: time and date on the right, current
  // temperature with today's high/low on the left, moon between, battery top-left.
  int W = bounds.size.w;
  int top = g->outer;
  int s = bounds.size.h >= 200 ? 1 : 0;  // emery gets a little more room
  draw_text(ctx, time_buf, FONT_KEY_BITHAM_42_LIGHT, GRect(0, -8 + s * 4, W - 4, 50), GTextAlignmentRight);
  if (detail) {
    graphics_context_set_text_color(ctx, p->dim);
    static char line[64];
    snprintf(line, sizeof(line), "%s · %s", have ? g_wx.place : data_status(), age_buf);
    draw_text(ctx, line, FONT_KEY_GOTHIC_14, GRect(2, top - 17, W - 6, 16), GTextAlignmentRight);
    graphics_context_set_text_color(ctx, p->fg);
  } else {
    draw_text(ctx, date_buf, FONT_KEY_GOTHIC_18, GRect(0, top - 18 + s * 2, W - 4, 22), GTextAlignmentRight);
  }
  int left_w = W / 3 + 4;
  if (show_temp) {
    draw_text(ctx, temp_buf, s ? FONT_KEY_GOTHIC_28_BOLD : FONT_KEY_GOTHIC_28, GRect(0, 10 + s * 6, left_w, 32),
              GTextAlignmentCenter);
  }
  if (g_settings.layers & LAYER_HILO) {
    draw_text(ctx, hilo_buf, FONT_KEY_GOTHIC_14, GRect(0, 38 + s * 10, left_w, 18), GTextAlignmentCenter);
  }
  if ((g_settings.layers & LAYER_MOON) && !detail) draw_moon(ctx, GPoint(W / 2 - 2, top - 6), 4 + s, now, p);
  if (g_settings.layers & LAYER_BATTERY) draw_battery(ctx, GRect(3, 3, 14, 6), batt, p);
  if (!bt) draw_bt_off(ctx, GPoint(W / 2 - 4, 2), p);
}

// ------------------------------------------------------------------------------------ entry

void graph_draw(GContext *ctx, GRect bounds, GRect unob, time_t now, bool detail, bool bt,
                BatteryChargeState batt) {
  const Palette *p = graph_palette();
  Geom g = layout(bounds, unob);
  graphics_context_set_fill_color(ctx, p->bg);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int tmin = 0, tmax = 0;
  bool have = g_wx.valid && sample(&g, now, &tmin, &tmax);
  if (have) {
    bool daylight = g_settings.layers & LAYER_DAYLIGHT;
    if (g.round) fill_round(ctx, &g, p, daylight);
    else fill_rect(ctx, &g, p, daylight);
    graphics_context_set_antialiased(ctx, false);
    if (g_settings.layers & LAYER_CLOUDS) draw_clouds(ctx, &g, p);
    if (g_settings.layers & LAYER_PRECIP) draw_precip(ctx, &g, p);
    if (g_settings.layers & LAYER_WIND) draw_wind(ctx, &g, p);
    draw_temp_line(ctx, &g, p);
    if (g_settings.layers & LAYER_DAY_LABELS) draw_day_labels(ctx, &g, p, now, g_settings.layers & LAYER_HILO);
  } else {
    // No forecast yet: a quiet baseline where the landscape will be.
    graphics_context_set_stroke_color(ctx, p->dim);
    if (g.round) graphics_draw_circle(ctx, g.c, g.base);
    else graphics_draw_line(ctx, GPoint(g.x0, g.base), GPoint(g.x0 + g.w, g.base));
  }
  bool stale = !g_wx.valid || now - g_wx.fetched > 3 * 3600;
  draw_now_marker(ctx, &g, p, stale);
  draw_info(ctx, &g, bounds, now, detail || !g_wx.valid, bt, batt, p, tmin, tmax);
}

void graph_init(void) {
  s_font_tiny = fonts_load_custom_font(resource_get_handle(RESOURCE_ID_FONT_TYPE_WRITER_8));
}

void graph_deinit(void) {
  fonts_unload_custom_font(s_font_tiny);
}
