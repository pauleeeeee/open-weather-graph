#pragma once
#include <pebble.h>

// Draws the face: the hourly forecast as a small world (see DESIGN.md).
void terrarium_draw(GContext *ctx, GRect bounds, GRect unobstructed, time_t now, bool detail,
                    bool bt_connected, BatteryChargeState battery);

void terrarium_init(void);
void terrarium_deinit(void);
