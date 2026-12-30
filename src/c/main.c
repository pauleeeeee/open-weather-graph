#include <pebble.h>
#include "data.h"
#include "terrarium.h"

static Window *s_window;
static Layer *s_canvas;
static AppTimer *s_detail_timer;
static bool s_detail;
static bool s_bt_connected = true;
static time_t s_last_request;

#define DETAIL_MS 5000
#define MIN_REQUEST_GAP_S (5 * 60)

static void canvas_update(Layer *layer, GContext *ctx) {
  terrarium_draw(ctx, layer_get_bounds(layer), layer_get_unobstructed_bounds(layer), time(NULL), s_detail,
             s_bt_connected, battery_state_service_peek());
}

static void request_weather(bool force) {
  time_t now = time(NULL);
  if (!force && now - s_last_request < MIN_REQUEST_GAP_S) return;
  if (!s_bt_connected) return;
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) return;
  dict_write_uint8(iter, MESSAGE_KEY_REQUEST, 1);
  if (app_message_outbox_send() == APP_MSG_OK) s_last_request = now;
}

static void maybe_refresh(void) {
  time_t now = time(NULL);
  if (!g_wx.valid || now - g_wx.fetched >= g_settings.refresh_min * 60) request_weather(false);
}

static void tick_handler(struct tm *tick_time, TimeUnits changed) {
  layer_mark_dirty(s_canvas);
  maybe_refresh();
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  int changed = data_apply_message(iter);
  if (changed != DATA_NONE) layer_mark_dirty(s_canvas);
}

static void inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_WARNING, "inbox dropped: %d", (int)reason);
}

static void ready_timer(void *data) {
  request_weather(true);
}

static void detail_timeout(void *data) {
  s_detail_timer = NULL;
  s_detail = false;
  layer_mark_dirty(s_canvas);
}

// Flick the wrist to see where the forecast is for and how old it is.
static void tap_handler(AccelAxisType axis, int32_t direction) {
  s_detail = true;
  if (s_detail_timer) app_timer_reschedule(s_detail_timer, DETAIL_MS);
  else s_detail_timer = app_timer_register(DETAIL_MS, detail_timeout, NULL);
  layer_mark_dirty(s_canvas);
}

static void connection_handler(bool connected) {
  bool was = s_bt_connected;
  s_bt_connected = connected;
  if (was && !connected && (g_settings.layers & LAYER_BT_VIBE)) vibes_double_pulse();
  if (!was && connected) maybe_refresh();
  layer_mark_dirty(s_canvas);
}

static void battery_handler(BatteryChargeState state) {
  layer_mark_dirty(s_canvas);
}

// Unused on aplite, where the unobstructed area service compiles away.
__attribute__((unused)) static void unobstructed_change(AnimationProgress progress, void *context) {
  layer_mark_dirty(s_canvas);
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, canvas_update);
  layer_add_child(root, s_canvas);
}

static void window_unload(Window *window) {
  layer_destroy(s_canvas);
}

static void init(void) {
  data_load();
  terrarium_init();

  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers){.load = window_load, .unload = window_unload});
  window_stack_push(s_window, true);

  app_message_register_inbox_received(inbox_received);
  app_message_register_inbox_dropped(inbox_dropped);
  // A forecast message is ~1.6 KB: seven 192-hour series plus daily values.
  // On aplite this needs ~2 KB of a 24 KB app: if the face grows, this is what fails first, and then
  // no message (forecast or settings) ever arrives.
  if (app_message_open(2048, 64) != APP_MSG_OK) APP_LOG(APP_LOG_LEVEL_ERROR, "app_message_open failed: out of memory?");

  s_bt_connected = connection_service_peek_pebble_app_connection();
  connection_service_subscribe((ConnectionHandlers){.pebble_app_connection_handler = connection_handler});
  battery_state_service_subscribe(battery_handler);
  accel_tap_service_subscribe(tap_handler);
  // Timeline Quick View: the rectangular layout squeezes the graph to stay visible.
  unobstructed_area_service_subscribe((UnobstructedAreaHandlers){.change = unobstructed_change}, NULL);
  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);

  // Give PebbleKit JS a moment to start before asking for fresh data.
  app_timer_register(1500, ready_timer, NULL);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  unobstructed_area_service_unsubscribe();
  accel_tap_service_unsubscribe();
  battery_state_service_unsubscribe();
  connection_service_unsubscribe();
  window_destroy(s_window);
  terrarium_deinit();
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
