#pragma once
#include <pebble.h>

typedef struct {
  GColor bg, fg, dim;
  GColor line;
  GColor ramp[5];  // terrain gradient, top (warm / surface) to bottom (dark)
  uint8_t ramp_n;
  GColor sky_night, sky_twilight, sky_day;
  uint8_t sky_dither;  // B&W only: how many of 16 pixels light up in a daytime sky
  GColor cloud, rain, snow, storm, wind;
  bool landscape;  // terrain colored by surface (snow / grass / sand), shaded by depth below the line
} Palette;

const Palette *graph_palette(void);

// Draws the whole face (graph, labels, header/center) into `bounds` of the canvas layer.
void graph_draw(GContext *ctx, GRect bounds, GRect unobstructed, time_t now, bool show_detail,
                bool bt_connected, BatteryChargeState battery);
void graph_init(void);
void graph_deinit(void);
