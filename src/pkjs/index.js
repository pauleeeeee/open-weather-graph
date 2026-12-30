// Open Weather Graph, phone side.
//
// Fetches 7 days of hourly weather from Open-Meteo (no API key), quantizes it to bytes and sends it
// to the watch, which does all the drawing. Settings live here (localStorage) and are pushed to the
// watch. The settings page is bundled in the pbw (package.json "configPage") and talks to this script
// live via `configmessage`; older phone apps get the same page as a data: URL (showConfiguration).
//
// ES5 only: this also runs in the legacy Pebble app and Gadgetbridge.

var PAST_HOURS = 24;       // so the one-day dial can start at midnight
var HOURS = PAST_HOURS + 168;
var DAYS = 8;
var TEMP_BIAS = 100;
var MISSING = 255;
var CACHE_MS = 10 * 60 * 1000;

// Mirrors the LAYER_* flags in src/c/data.h.
var LAYER = {
  wind: 1, clouds: 2, precip: 4, dayLabels: 8, hilo: 16, moon: 32, battery: 64, daylight: 128,  // 128: retired
  btVibe: 256, leadingZero: 512, nowTemp: 1024, dayMarks: 2048, dailyHilo: 4096, dayFirst: 8192,
  simpleClouds: 16384
};
// Wind, clouds, rain & snow, day names, sun & moon, battery, current temperature, day marks.
var LAYERS_DEFAULT = 1 | 2 | 4 | 8 | 32 | 64 | 1024 | 2048;
var THEMES = { light: 0, dark: 1 };
var VIEWS = { classic: 0, day: 1, arc: 2 };
var SETTINGS_VERSION = 2;

var DEFAULTS = {
  v: SETTINGS_VERSION,
  units: 'auto',          // 'auto' | 'F' | 'C'
  dateOrder: 'auto',      // 'auto' | 'md' (12/28) | 'dm' (28/12)
  horizon: 2,             // days in one lap / screen width
  theme: 'light',         // 'light' | 'dark'
  layers: LAYERS_DEFAULT,
  refresh: 30,            // minutes
  view: 'classic',        // round watches: 'classic' | 'day' | 'arc'
  location: { mode: 'pebble', id: null, name: '', lat: null, lon: null }  // mode: pebble | gps | custom
};

var places = [];          // weather locations saved in the Pebble app (plugin API), in the user's order
var preferredUnit = null; // from the Pebble app's preferences, '°F' / '°C'
var fetching = false;

// ------------------------------------------------------------------------------- utilities

function log(msg) {
  console.log('[owg] ' + msg);
}

// A corrupt or truncated stored value must not stop the forecast: drop it and carry on.
function readJSON(key) {
  var raw = localStorage.getItem(key);
  if (!raw) return null;
  try {
    return JSON.parse(raw);
  } catch (e) {
    log('discarding unreadable ' + key);
    localStorage.removeItem(key);
    return null;
  }
}

function clone(o) {
  return JSON.parse(JSON.stringify(o));
}

function settings() {
  var s = clone(DEFAULTS);
  try {
    var saved = readJSON('settings');
    if (saved) {
      for (var k in saved) if (saved.hasOwnProperty(k) && DEFAULTS.hasOwnProperty(k)) s[k] = saved[k];
      // v2: the daylight sky became faint marks that start off.
      if (saved.v !== SETTINGS_VERSION) {
        s.layers = s.layers & ~LAYER.daylight;
        s.v = SETTINGS_VERSION;
      }
    }
  } catch (e) {
    log('bad saved settings: ' + e);
  }
  return s;
}

function saveSettings(s) {
  localStorage.setItem('settings', JSON.stringify(s));
}

function watchInfo() {
  var platform = 'basalt';
  try {
    platform = Pebble.getActiveWatchInfo().platform || platform;
  } catch (e) {}
  return {
    platform: platform,
    color: ['aplite', 'diorite', 'flint'].indexOf(platform) < 0,
    round: ['chalk', 'gabbro'].indexOf(platform) >= 0
  };
}

// Older versions stored paper / night / classic; night was the dark one.
function themeFor(s) {
  return s.theme === 'dark' || s.theme === 'night' ? THEMES.dark : THEMES.light;
}

function phoneLanguage() {
  return (typeof navigator !== 'undefined' && navigator.language) || 'en-US';
}

// Month first only where that's the custom (and for a bare "en").
function dayFirstFor(s) {
  if (s.dateOrder === 'md' || s.dateOrder === 'dm') return s.dateOrder === 'dm';
  return !/^en(-(US|PH))?$/i.test(phoneLanguage());
}

function unitFor(s) {
  if (s.units === 'F' || s.units === 'C') return s.units;
  if (preferredUnit) return preferredUnit.indexOf('F') >= 0 ? 'F' : 'C';
  var lang = phoneLanguage();
  return /^en-(US|LR)|^my/.test(lang) ? 'F' : 'C';
}

// ------------------------------------------------------------------------------- watch messaging

// AppMessages must go one at a time; queue them.
var queue = [];
var sending = false;

function send(msg, label) {
  queue.push({ msg: msg, label: label, tries: 0 });
  pump();
}

function pump() {
  if (sending || !queue.length) return;
  sending = true;
  var item = queue[0];
  Pebble.sendAppMessage(item.msg, function () {
    queue.shift();
    sending = false;
    pump();
  }, function (e) {
    sending = false;
    item.tries++;
    if (item.tries >= 3) {
      log('giving up sending ' + item.label);
      queue.shift();
    }
    setTimeout(pump, 1000 * item.tries);
  });
}

function sendSettings(s) {
  send({
    CFG_HORIZON: s.horizon,
    CFG_THEME: themeFor(s),
    CFG_LAYERS: (s.layers & ~LAYER.dayFirst) | (dayFirstFor(s) ? LAYER.dayFirst : 0),
    CFG_REFRESH: s.refresh,
    CFG_VIEW: VIEWS.hasOwnProperty(s.view) ? VIEWS[s.view] : 0
  }, 'settings');
}

function sendStatus(text) {
  log('status: ' + text);
  send({ WX_STATUS: text }, 'status');
}

// ------------------------------------------------------------------------------- plugins

function hasPlugins() {
  return typeof Pebble.subscribeToSource === 'function';
}

function subscribePreferences() {
  if (!hasPlugins()) return;
  try {
    Pebble.subscribeToSource({
      category: 'preferences',
      item: 'weather_location',
      onData: function (env) {
        places = (env.instances || []).map(function (inst) {
          var p = inst.properties || {};
          return {
            id: inst.instanceId,
            name: p.name && p.name.shortText ? p.name.shortText.text : '',
            lat: p.latitude && p.latitude.numericValue ? p.latitude.numericValue.value : null,
            lon: p.longitude && p.longitude.numericValue ? p.longitude.numericValue.value : null,
            current: !!(p.current && p.current.boolean && p.current.boolean.value)
          };
        });
        log('pebble places: ' + places.map(function (p) { return p.name || p.id; }).join(', '));
      },
      onError: function (err) { log('weather_location: ' + err.code); }
    });
    Pebble.subscribeToSource({
      category: 'preferences',
      item: 'units',
      onData: function (env) {
        var inst = env.instances && env.instances[0];
        var t = inst && inst.properties && inst.properties.temperature;
        var unit = t && t.shortText ? t.shortText.text : null;
        if (unit && unit !== preferredUnit) {
          var first = preferredUnit === null;
          preferredUnit = unit;
          if (!first && settings().units === 'auto') fetchWeather(true);
        }
      },
      onError: function (err) { log('units: ' + err.code); }
    });
  } catch (e) {
    log('plugin subscribe failed: ' + e);
  }
}

// ------------------------------------------------------------------------------- location

function gps(cb) {
  navigator.geolocation.getCurrentPosition(function (pos) {
    var loc = { lat: pos.coords.latitude, lon: pos.coords.longitude, name: '' };
    localStorage.setItem('lastGps', JSON.stringify(loc));
    cb(null, loc);
  }, function (err) {
    var last = readJSON('lastGps');
    if (last) return cb(null, last);
    cb('Location unavailable');
  }, { enableHighAccuracy: false, timeout: 15000, maximumAge: 30 * 60 * 1000 });
}

function resolveLocation(s, cb) {
  var L = s.location || DEFAULTS.location;
  if (L.mode === 'custom' && L.lat !== null && L.lon !== null) {
    return cb(null, { lat: L.lat, lon: L.lon, name: L.name || 'Custom location' });
  }
  if (L.mode === 'pebble' && places.length) {
    var place = null;
    for (var i = 0; i < places.length; i++) if (places[i].id === L.id) place = places[i];
    place = place || places[0];
    if (place.lat !== null && place.lon !== null) {
      return cb(null, { lat: place.lat, lon: place.lon, name: place.name });
    }
    // The "current location" entry carries no coordinates: use the phone's position.
    return gps(function (err, loc) {
      if (loc) loc.name = place.name || 'Current location';
      cb(err, loc);
    });
  }
  gps(function (err, loc) {
    if (loc && !loc.name) loc.name = 'Current location';
    cb(err, loc);
  });
}

// ------------------------------------------------------------------------------- forecast

// Open-Meteo WMO weather codes -> PrecipType (src/c/data.h).
function precipType(code, temp, unit) {
  if (code >= 95) return 4;
  if ((code >= 71 && code <= 77) || code === 85 || code === 86) return 2;
  if (code === 56 || code === 57 || code === 66 || code === 67) return 3;
  if ((code >= 51 && code <= 65) || (code >= 80 && code <= 82)) return 1;
  return temp <= (unit === 'C' ? 0 : 32) ? 2 : 1;  // a chance of precip in an otherwise dry hour
}

function tempByte(t) {
  if (t === null || t === undefined || isNaN(t)) return MISSING;
  return Math.max(0, Math.min(254, Math.round(t) + TEMP_BIAS));
}

function pctByte(v) {
  if (v === null || v === undefined || isNaN(v)) return 0;
  return Math.max(0, Math.min(100, Math.round(v)));
}

function valid(t) {
  return t !== null && t !== undefined && !isNaN(t);
}

// Hourly temperatures go as bytes: degrees = base + byte / q, with q (steps per degree) as fine as
// the week's range allows: tenths for any range under 25 degrees.
function tempScale(series) {
  var min = Infinity, max = -Infinity;
  for (var i = 0; i < HOURS; i++) {
    if (!valid(series[i])) continue;
    min = Math.min(min, series[i]);
    max = Math.max(max, series[i]);
  }
  if (min > max) return { base: 0, q: 1 };
  var base = Math.floor(min);
  var steps = [10, 5, 4, 2, 1];
  for (var k = 0; k < steps.length; k++) {
    if (Math.round((max - base) * steps[k]) <= 254) return { base: base, q: steps[k] };
  }
  return { base: base, q: 1 };
}

function buildMessage(json, unit, loc) {
  var h = json.hourly, d = json.daily;
  var temp = [], cloudLo = [], cloudMid = [], cloudHi = [], pop = [], ptype = [], gust = [];
  var scale = tempScale(h.temperature_2m);
  for (var i = 0; i < HOURS; i++) {
    var t = h.temperature_2m[i];
    temp.push(valid(t) ? Math.max(0, Math.min(254, Math.round((t - scale.base) * scale.q))) : MISSING);
    cloudLo.push(pctByte(h.cloud_cover_low[i]));
    cloudMid.push(pctByte(h.cloud_cover_mid[i]));
    cloudHi.push(pctByte(h.cloud_cover_high[i]));
    var p = pctByte(h.precipitation_probability[i]);
    pop.push(p);
    ptype.push(p > 0 ? precipType(h.weather_code[i], t, unit) : 0);
    var g = h.wind_gusts_10m[i];
    gust.push(g === null || g === undefined ? 0 : Math.max(0, Math.min(254, Math.round(g))));
  }
  var hi = [], lo = [], sun = [];
  for (var k = 0; k < DAYS; k++) {
    hi.push(tempByte(d.temperature_2m_max[k]));
    lo.push(tempByte(d.temperature_2m_min[k]));
  }
  // WX_SUN: 8 sunrises then 8 sunsets, minutes after local midnight, uint16 little-endian.
  ['sunrise', 'sunset'].forEach(function (key) {
    for (var k = 0; k < DAYS; k++) {
      var m = d[key] && d[key][k] ? Math.round((d[key][k] - d.time[k]) / 60) : 0;
      m = Math.max(0, Math.min(1440, m));
      sun.push(m & 255, (m >> 8) & 255);
    }
  });
  return {
    WX_START: h.time[0],
    WX_FETCHED: Math.round(Date.now() / 1000),
    WX_DAY0: d.time[0],
    WX_UTC_OFF: json.utc_offset_seconds || 0,
    WX_TEMP_BASE: scale.base,
    WX_TEMP_Q: scale.q,
    WX_NOW: Math.round(json.current.temperature_2m),
    WX_UNIT: unit,
    WX_SOUTH: loc.lat < 0 ? 1 : 0,
    WX_PLACE: (loc.name || '').substring(0, 30),
    WX_TEMP: temp, WX_CLOUD_LO: cloudLo, WX_CLOUD_MID: cloudMid, WX_CLOUD_HI: cloudHi,
    WX_POP: pop, WX_PTYPE: ptype, WX_GUST: gust,
    WX_HI: hi, WX_LO: lo, WX_SUN: sun
  };
}

function httpGet(url, cb) {
  var req = new XMLHttpRequest();
  req.open('GET', url, true);
  req.timeout = 20000;
  req.onload = function () {
    if (req.status === 200) {
      try {
        return cb(null, JSON.parse(req.responseText));
      } catch (e) {
        return cb('Bad response');
      }
    }
    cb('HTTP ' + req.status);
  };
  req.onerror = function () { cb('Network error'); };
  req.ontimeout = function () { cb('Timed out'); };
  req.send();
}

function fetchWeather(force) {
  if (fetching) return;
  fetching = true;
  var s = settings();
  var unit = unitFor(s);
  resolveLocation(s, function (err, loc) {
    if (err) {
      fetching = false;
      return sendStatus(err);
    }
    // A recent forecast for (roughly) the same place and units is reused; moving ~10 km refetches.
    var key = 'v5,' + loc.lat.toFixed(1) + ',' + loc.lon.toFixed(1) + ',' + unit;  // v5: the last 24 hours too
    var cached = readJSON('lastMessage');
    var cachedAt = parseInt(localStorage.getItem('lastFetch') || '0', 10);
    if (!force && cached && localStorage.getItem('lastKey') === key && Date.now() - cachedAt < CACHE_MS) {
      fetching = false;
      log('using cached forecast');
      send(cached, 'weather (cached)');
      return;
    }
    var url = 'https://api.open-meteo.com/v1/forecast' +
      '?latitude=' + loc.lat.toFixed(3) + '&longitude=' + loc.lon.toFixed(3) +
      '&hourly=temperature_2m,cloud_cover_low,cloud_cover_mid,cloud_cover_high,precipitation_probability,' +
      'weather_code,wind_gusts_10m' +
      '&daily=temperature_2m_max,temperature_2m_min,sunrise,sunset' +
      '&current=temperature_2m' +
      '&past_hours=' + PAST_HOURS + '&forecast_hours=' + (HOURS - PAST_HOURS) + '&forecast_days=' + DAYS +
      '&timeformat=unixtime&timezone=auto&wind_speed_unit=kmh' +
      '&temperature_unit=' + (unit === 'C' ? 'celsius' : 'fahrenheit');
    log('fetching ' + (loc.name || '') + ' ' + loc.lat.toFixed(2) + ',' + loc.lon.toFixed(2) + ' in ' + unit);
    httpGet(url, function (err2, json) {
      fetching = false;
      if (err2) return sendStatus('Forecast: ' + err2);
      var msg;
      try {
        msg = buildMessage(json, unit, loc);
      } catch (e) {
        return sendStatus('Forecast: unexpected data');
      }
      localStorage.setItem('lastMessage', JSON.stringify(msg));
      localStorage.setItem('lastFetch', String(Date.now()));
      localStorage.setItem('lastKey', key);
      localStorage.setItem('lastPlace', loc.name || '');
      send(msg, 'weather');
    });
  });
}

// ------------------------------------------------------------------------------- settings

function applySettings(patch) {
  var before = settings();
  var s = settings();
  for (var k in patch) if (patch.hasOwnProperty(k) && DEFAULTS.hasOwnProperty(k)) s[k] = patch[k];
  saveSettings(s);
  sendSettings(s);
  var refetch = JSON.stringify(before.location) !== JSON.stringify(s.location) || before.units !== s.units;
  if (refetch) fetchWeather(true);
  return s;
}

function pageState() {
  var info = watchInfo();
  return {
    settings: settings(),
    places: places.map(function (p) { return { id: p.id, name: p.name || (p.current ? 'Current location' : p.id) }; }),
    color: info.color,
    round: info.round,
    platform: info.platform,
    unit: unitFor(settings()),
    place: localStorage.getItem('lastPlace') || '',
    fetched: parseInt(localStorage.getItem('lastFetch') || '0', 10)
  };
}

// ------------------------------------------------------------------------------- fixtures

// Made-up weeks for testing the drawing against extremes, sent in place of the forecast until the
// next refresh. From the settings page: Pebble.sendMessage('pkjs', {type: 'fixture', name: 'desert'}).
var FIXTURES = {
  constant: function () { return 60; },                              // not a degree of change
  flat: function (hd) { return 72 + Math.sin((hd - 9) * Math.PI / 12); },  // 2°F all week
  tropical: function (hd, day) { return 84 + 5 * Math.sin((hd - 9) * Math.PI / 12) + (day === 3 || day === 4 ? 3 : 0); },
  desert: function (hd, day) { return 76 + 30 * Math.sin((hd - 9) * Math.PI / 12) + 5 * Math.sin(day); },
  arctic: function (hd, day) { return -25 + 6 * Math.sin((hd - 9) * Math.PI / 12) - 3 * day; },
  front: function (hd, day, i) {  // a mild spell, then a cold front drops it 40°F in six hours
    var swing = Math.sin((hd - 9) * Math.PI / 12);
    var k = Math.max(0, Math.min(1, (i - 60) / 6));
    return (65 + 8 * swing) * (1 - k) + (25 + 6 * swing) * k;
  }
};

function fixtureJSON(name, unit) {
  var f = FIXTURES[name];
  var now = Math.floor(Date.now() / 1000), hour = now - now % 3600, start = hour - PAST_HOURS * 3600;
  var off = -new Date().getTimezoneOffset() * 60;
  var day0 = hour - ((hour + off) % 86400 + 86400) % 86400;
  var conv = function (v) { return unit === 'C' ? (v - 32) * 5 / 9 : v; };
  var h = { time: [], temperature_2m: [], cloud_cover_low: [], cloud_cover_mid: [], cloud_cover_high: [],
            precipitation_probability: [], weather_code: [], wind_gusts_10m: [] };
  var hi = [], lo = [];
  for (var i = 0; i < HOURS; i++) {
    var t = h.time[i] = start + i * 3600;
    var day = Math.floor((t - day0) / 86400), hd = ((t - day0) % 86400) / 3600;
    var temp = f(hd, day, i);
    h.temperature_2m.push(Math.round(conv(temp) * 10) / 10);
    var clamp = function (v) { return Math.max(0, Math.min(100, Math.round(v))); };
    var low = clamp(130 * Math.sin(i / 7) - 40), mid = clamp(120 * Math.sin(i / 11 + 2) - 30);
    h.cloud_cover_low.push(low);
    h.cloud_cover_mid.push(mid);
    h.cloud_cover_high.push(clamp(110 * Math.sin(i / 13 + 4) - 20));
    h.precipitation_probability.push(low > 50 ? clamp(low - 20) : 0);
    h.weather_code.push(low > 50 ? (temp <= 32 ? 73 : 61) : 3);
    h.wind_gusts_10m.push(Math.round(10 + 50 * Math.abs(Math.sin(i / 20))));
    hi[day] = hi[day] === undefined ? conv(temp) : Math.max(hi[day], conv(temp));
    lo[day] = lo[day] === undefined ? conv(temp) : Math.min(lo[day], conv(temp));
  }
  var d = { time: [], temperature_2m_max: [], temperature_2m_min: [], sunrise: [], sunset: [] };
  for (var k = 0; k < DAYS; k++) {
    d.time.push(day0 + k * 86400);
    d.temperature_2m_max.push(hi[k] === undefined ? null : hi[k]);
    d.temperature_2m_min.push(lo[k] === undefined ? null : lo[k]);
    d.sunrise.push(day0 + k * 86400 + 7 * 3600);
    d.sunset.push(day0 + k * 86400 + 17 * 3600);
  }
  return { hourly: h, daily: d, current: { temperature_2m: h.temperature_2m[PAST_HOURS] }, utc_offset_seconds: off };
}

function sendFixture(name) {
  if (!FIXTURES[name]) return false;
  var unit = unitFor(settings());
  send(buildMessage(fixtureJSON(name, unit), unit, { lat: 40, lon: 0, name: 'Test: ' + name }), 'fixture ' + name);
  return true;
}

// Everything back to its default, except the location.
function resetSettings() {
  var s = clone(DEFAULTS);
  s.location = settings().location;
  saveSettings(s);
  sendSettings(s);
  fetchWeather(true);
}

// Bundled settings page (Core Pebble app): live messages while the page is open.
Pebble.addEventListener('configmessage', function (e) {
  var m = e.data || {};
  if (m.type === 'get') {
    e.respond(pageState());
  } else if (m.type === 'set') {
    applySettings(m.settings || {});
    e.respond({ ok: true });
  } else if (m.type === 'refresh') {
    fetchWeather(true);
    e.respond({ ok: true });
  } else if (m.type === 'reset') {
    resetSettings();
    e.respond(pageState());
  } else if (m.type === 'fixture') {
    e.respond(sendFixture(m.name) ? { ok: true } : { error: 'fixtures: ' + Object.keys(FIXTURES).join(', ') });
  } else {
    e.respond({ error: 'unknown message' });
  }
});

// Older phone apps: open the same page as a data: URL with the state baked in; it returns the
// settings by navigating to pebblejs://close#<json>.
Pebble.addEventListener('showConfiguration', function () {
  var html;
  try {
    html = require('./config_page.js');
  } catch (e) {
    log('settings page missing from build');
    return;
  }
  var state = JSON.stringify(pageState()).replace(/</g, '\\u003c');
  html = html.replace('/*__LEGACY_STATE__*/null', state);
  Pebble.openURL('data:text/html;charset=utf-8,' + encodeURIComponent(html));
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) return;
  var patch;
  try {
    patch = JSON.parse(e.response);
  } catch (err) {
    try {
      patch = JSON.parse(decodeURIComponent(e.response));
    } catch (err2) {
      return log('could not parse settings');
    }
  }
  applySettings(patch);
});

// ------------------------------------------------------------------------------- lifecycle

Pebble.addEventListener('ready', function () {
  log('ready on ' + watchInfo().platform + (hasPlugins() ? ' (plugins available)' : ''));
  subscribePreferences();
  sendSettings(settings());
});

Pebble.addEventListener('appmessage', function (e) {
  if (e.payload && e.payload.REQUEST !== undefined) {
    // Plugin data (saved places, units) arrives asynchronously after `ready`; give it a moment.
    setTimeout(function () { fetchWeather(false); }, hasPlugins() && !places.length ? 1500 : 0);
  }
});
