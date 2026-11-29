#pragma once
// T-Deck Plus UI, modelled on the MeshCrossway Android app: card home, left
// navigation rail, chats with Direct/Channels tabs and filters, contacts with
// age, distance and bearing, local GPS and clock. Two independent BLE radios
// (Meshtastic PhoneAPI + MeshCore Companion). Everything runs on the LVGL task.
#include <algorithm>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "meshcrossway_ble.h"
#include "meshcrossway_clock_runtime.h"
#include "meshcrossway_gnss.h"
#include "meshcrossway_home_status.h"
#include "meshcrossway_node_age.h"
#include "tdeck_board.h"

#ifndef MCX_TDECK_VERSION
#define MCX_TDECK_VERSION "dev"
#endif

namespace tdui {
using meshble::Radio;
enum Screen { HOME, RADIOS, RADIO, CHATS, CONTACTS, CONVERSATION, GPS };

// Colours follow the Android app: Meshtastic orange, MeshCore blue.
static const lv_color_t BG = lv_color_hex(0x0b0f14), RAIL = lv_color_hex(0x121820),
                        CARD = lv_color_hex(0x19212b), CARD_EDGE = lv_color_hex(0x2a3542),
                        FOCUS = lv_color_hex(0x3a2614), ORANGE = lv_color_hex(0xff8a24),
                        TEXT = lv_color_hex(0xf1f5f9), MUTED = lv_color_hex(0x94a3b4),
                        MT_COLOR = lv_color_hex(0xff9d3b), MC_COLOR = lv_color_hex(0x58b8ff),
                        GOOD = lv_color_hex(0x6fe0a0), BAD = lv_color_hex(0xff6b6b);
static const lv_font_t *const SMALL = &lv_font_montserrat_12, *const BODY = &lv_font_montserrat_14,
                              *const LARGE = &lv_font_montserrat_16;
constexpr int TOP = 24, RAIL_W = 44, CONTENT_W = tdeck::WIDTH - RAIL_W, CONTENT_H = tdeck::HEIGHT - TOP;

struct Target {
  Radio radio = meshble::UNKNOWN;
  bool channel = false;
  uint16_t index = 0;   // MeshCore channel slot/contact index, Meshtastic channel.
  uint32_t node = 0;    // Meshtastic destination (BROADCAST for channels).
  uint8_t key[6] = {};  // MeshCore contact key prefix, stable across list changes.
  char title[56] = {};
};

static Screen screen = HOME;
static Radio radio_screen = meshble::MESHTASTIC;
static Radio filter = meshble::UNKNOWN; // Chats/contacts: UNKNOWN shows both networks.
static Target target;
static lv_obj_t *content = nullptr, *battery_label = nullptr, *badges = nullptr;
static lv_obj_t *radio_status = nullptr, *messages = nullptr, *composer = nullptr, *send_feedback = nullptr;
static lv_obj_t *pin_area = nullptr, *gps_text = nullptr;
struct HomeCard { lv_obj_t *box = nullptr, *value = nullptr, *detail = nullptr, *dot = nullptr; };
static HomeCard home_cards[10];
static lv_obj_t *rail_box = nullptr, *active_rail = nullptr, *last_content = nullptr;
static uint32_t drawn_signature = 0, last_draw_ms = 0;
// List state (Android-style filters). Survives screen rebuilds.
static bool chat_channels = false, unread_only = false;
static uint8_t sort_mode = 0, kind_filter = 0; // Contacts: recent/distance/name; all/people/repeaters/rooms.
static char query[24] = {};
static int refocus_chip = -1;

static uint32_t now_ms() { return uint32_t(esp_timer_get_time() / 1000); }
static void show(Screen next);
static void show_now(Screen next);
static void key_cb(lv_event_t *e);

// The built-in Montserrat fonts cover ASCII plus LVGL symbols only. Map Latin
// accents to their base letter (a, c, e...) and drop other glyphs such as emoji,
// so names and messages never show empty boxes.
static void clean_text(const char *in, char *out, size_t size) {
  static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
  size_t o = 0;
  const auto *s = (const uint8_t *)(in ? in : "");
  while (*s && o + 1 < size) {
    const uint8_t c = *s;
    if (c < 0x80) { out[o++] = char(c); ++s; continue; }
    const int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    int n = 1;
    while (n < len && (s[n] & 0xC0) == 0x80) ++n;
    if (n != len) { ++s; continue; } // Malformed byte: skip it.
    if (len == 2) {
      const unsigned cp = ((c & 0x1F) << 6) | (s[1] & 0x3F);
      if (cp >= 0xC0 && cp <= 0xFF) out[o++] = latin[cp - 0xC0];
    } else if (len == 3) {
      const unsigned cp = ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
      if (cp >= 0xF000 && cp <= 0xF8FF && o + 4 < size) { // LVGL symbol font range.
        memcpy(out + o, s, 3);
        o += 3;
      }
    }
    s += len;
  }
  // Collapse the double space left where an emoji was removed.
  out[o] = 0;
  size_t w = 0;
  for (size_t r = 0; r < o; ++r)
    if (!(out[r] == ' ' && w && out[w - 1] == ' ')) out[w++] = out[r];
  while (w && out[w - 1] == ' ') --w;
  out[w] = 0;
  size_t lead = 0;
  while (out[lead] == ' ') ++lead;
  if (lead) memmove(out, out + lead, w - lead + 1);
}
static void set_text(lv_obj_t *label, const char *text) {
  if (!label) return;
  char buffer[512];
  clean_text(text, buffer, sizeof(buffer));
  if (strcmp(lv_label_get_text(label), buffer)) lv_label_set_text(label, buffer);
}
static void set_color(lv_obj_t *obj, lv_color_t color) {
  if (obj && lv_obj_get_style_text_color(obj, 0).full != color.full) lv_obj_set_style_text_color(obj, color, 0);
}

// ---------- time and position ----------
// GNSS UTC (via mcxclock) when available, else the MeshCore radio clock.
static uint32_t epoch_now() {
  const time_t t = time(nullptr);
  if (t >= time_t(mcxnodeage::VALID_TIME)) return uint32_t(t);
  if (auto *c = meshmc::client; c && c->clock >= mcxnodeage::VALID_TIME) return c->timestamp();
  return 0;
}
static void age_text(uint32_t heard, uint32_t now, char *out, size_t size) {
  if (heard < mcxnodeage::VALID_TIME || !now || heard > now + 120) { snprintf(out, size, "never heard"); return; }
  const uint32_t a = now > heard ? now - heard : 0;
  if (a < 60) snprintf(out, size, "heard now");
  else if (a < 3600) snprintf(out, size, "heard %lum ago", (unsigned long)(a / 60));
  else if (a < 86400) snprintf(out, size, "heard %luh ago", (unsigned long)(a / 3600));
  else snprintf(out, size, "heard %lud ago", (unsigned long)(a / 86400));
}
// Local time for a list row: "14:05" today, "11/26" otherwise.
static void when_text(uint32_t when, char *out, size_t size) {
  out[0] = 0;
  const uint32_t now = epoch_now();
  if (when < mcxnodeage::VALID_TIME || !now) return;
  time_t a = time_t(when), b = time_t(now);
  struct tm x = {}, y = {};
  localtime_r(&a, &x);
  localtime_r(&b, &y);
  if (x.tm_yday == y.tm_yday && x.tm_year == y.tm_year) strftime(out, size, "%H:%M", &x);
  else strftime(out, size, "%m/%d", &x);
}
struct Position { bool valid = false; double lat = 0, lon = 0; const char *source = ""; };
// Own position: T-Deck GNSS first, then the position the radios report for themselves.
static Position own_position() {
  Position p;
  const auto fix = mcxgnss::snapshot();
  if (fix.valid) return Position{true, fix.latitude, fix.longitude, "T-Deck GPS"};
  if (auto *c = meshmc::client; c && (c->latitude || c->longitude))
    return Position{true, c->latitude / 1e6, c->longitude / 1e6, "MeshCore radio"};
  if (auto *c = meshmt::client)
    if (auto *n = c->node(c->data.my_num); n && n->has_lat && n->has_lon && (n->latitude || n->longitude))
      return Position{true, n->latitude / 1e7, n->longitude / 1e7, "Meshtastic radio"};
  return p;
}
static double distance_km(double lat1, double lon1, double lat2, double lon2, double &bearing) {
  const double r = M_PI / 180, p1 = lat1 * r, p2 = lat2 * r, dp = (lat2 - lat1) * r, dl = (lon2 - lon1) * r;
  const double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
  bearing = fmod(atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) / r + 360, 360);
  return 6371.0 * 2 * atan2(sqrt(a), sqrt(1 - a));
}
static const char *compass(double bearing) {
  static const char *const d[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  return d[int((bearing + 22.5) / 45) % 8];
}
static bool matches(const char *a, const char *b = nullptr) {
  if (!query[0]) return true;
  auto has = [](const char *s) {
    if (!s) return false;
    for (; *s; ++s) {
      size_t i = 0;
      while (query[i] && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)query[i])) ++i;
      if (!query[i]) return true;
    }
    return false;
  };
  return has(a) || has(b);
}
// ---------- network state ----------
static bool ble_off() {
  return meshble::snapshot(meshble::MESHTASTIC).phase == meshble::OFF &&
         meshble::snapshot(meshble::MESHCORE).phase == meshble::OFF;
}
static bool mc_ready() {
  auto *c = meshmc::client;
  return c && c->connected && c->initialized && !c->fault;
}
// Same presentation model as the Waveshare home (mcxhome), so states read alike.
static mcxhome::Network network(Radio r) {
  mcxhome::Network n;
  const uint32_t now = epoch_now();
  if (r == meshble::MESHCORE) {
    auto *c = meshmc::client;
    if (!c) return n;
    n.nodes = c->contact_count;
    n.known = c->initialized || c->contact_count || c->message_count;
    n.connected = meshmc::link.load() && c->connected;
    n.initialized = c->initialized;
    n.history = c->history_ready;
    n.fault = c->fault;
    for (unsigned i = 0; now && i < c->contact_count; ++i) {
      const auto &node = c->contacts[i];
      n.recent += mcxhome::recently_heard(node.lastmod > node.advert ? node.lastmod : node.advert, now);
    }
    for (const auto &m : c->messages)
      if (m.id && !m.outgoing && !m.read) ++n.unread;
  } else {
    auto *c = meshmt::client;
    if (!c) return n;
    n.nodes = c->data.node_count;
    n.known = c->initialized || c->data.node_count || c->data.message_count;
    n.connected = meshmt::link.load() && c->connected;
    n.initialized = c->initialized;
    n.history = c->history_ready;
    n.fault = c->fault;
    for (unsigned i = 0; now && i < c->data.node_count; ++i)
      n.recent += mcxhome::recently_heard(c->data.nodes[i].last_heard, now);
    for (const auto &m : c->data.messages)
      if (m.seq && !m.outgoing && !m.read) ++n.unread;
  }
  return n;
}
// One short word for a card; the radio screen keeps the long description.
static const char *short_state(const mcxhome::Network &n, const meshble::Snapshot &s, Radio r, bool &online,
                               bool &working) {
  const auto card = mcxhome::radio(n, r, mcxhome::Phase(s.phase), r, s.pin_required || s.confirm_required);
  online = card.online;
  working = card.working;
  switch (s.phase) {
  case meshble::OFF: return "Off";
  case meshble::STARTING: return "Starting";
  case meshble::IDLE: return "Offline";
  case meshble::SCANNING: return "Searching";
  case meshble::CONNECTING:
  case meshble::VERIFYING: return "Connecting";
  case meshble::PAIRING: return s.pin_required ? "Enter PIN" : "Pairing";
  case meshble::FAILED: return "Failed";
  case meshble::READY:
    if (n.fault) return "Error";
    if (!n.connected || !n.initialized) return "Syncing";
    if (!n.history) return "Restoring";
    return "Ready";
  }
  return "--";
}
static const char *mt_sender(uint32_t num) {
  static char fallback[16];
  if (auto *c = meshmt::client)
    if (auto *n = c->node(num)) {
      if (n->short_name[0]) return n->short_name;
      if (n->name[0]) return n->name;
    }
  snprintf(fallback, sizeof(fallback), "!%08lx", (unsigned long)num);
  return fallback;
}
static const char *mc_contact_name(const uint8_t key[6]) {
  if (auto *c = meshmc::client)
    for (unsigned i = 0; i < c->contact_count && i < meshmc::MAX_CONTACTS; ++i)
      if (!memcmp(c->contacts[i].key, key, 6)) return c->contacts[i].name;
  return "Direct";
}
// Latest incoming message of a network, as "sender: text".
static void latest(Radio r, char *out, size_t size) {
  out[0] = 0;
  if (r == meshble::MESHTASTIC) {
    auto *c = meshmt::client;
    if (!c) return;
    const meshmt::Message *best = nullptr;
    for (const auto &m : c->data.messages)
      if (m.seq && !m.outgoing && (!best || m.seq > best->seq)) best = &m;
    if (best) snprintf(out, size, "%s: %s", mt_sender(best->from), best->text);
  } else {
    auto *c = meshmc::client;
    if (!c) return;
    const meshmc::Message *best = nullptr;
    for (const auto &m : c->messages)
      if (m.id && !m.outgoing && (!best || m.id > best->id)) best = &m;
    if (!best) return;
    if (best->channel) snprintf(out, size, "%s", best->text); // Channel text carries "name: ".
    else snprintf(out, size, "%s: %s", mc_contact_name(best->key), best->text);
  }
}

// ---------- building blocks ----------
static lv_obj_t *label(lv_obj_t *parent, const char *text, lv_color_t color, const lv_font_t *font = BODY) {
  auto *l = lv_label_create(parent);
  lv_label_set_text(l, "");
  set_text(l, text);
  lv_obj_set_style_text_color(l, color, 0);
  lv_obj_set_style_text_font(l, font, 0);
  return l;
}
// A label that never wraps: fixed one-line height, "..." when too long.
static lv_obj_t *line(lv_obj_t *parent, const char *text, lv_color_t color, const lv_font_t *font, lv_coord_t width) {
  auto *l = label(parent, text, color, font);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_size(l, width, lv_font_get_line_height(font));
  return l;
}
static void focus_style(lv_obj_t *obj) {
  for (lv_state_t state : {LV_STATE_FOCUSED, LV_STATE_FOCUS_KEY}) {
    lv_obj_set_style_bg_color(obj, FOCUS, state);
    lv_obj_set_style_border_color(obj, ORANGE, state);
    lv_obj_set_style_border_width(obj, 2, state);
  }
  lv_obj_set_style_outline_width(obj, 0, LV_STATE_FOCUS_KEY); // No theme outline.
  lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
}
static lv_obj_t *tile(lv_obj_t *parent, lv_coord_t w, lv_coord_t h, lv_color_t edge) {
  auto *b = lv_btn_create(parent); // Buttons join the keypad group automatically.
  lv_obj_remove_style_all(b);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, CARD, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_border_color(b, edge, 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_pad_all(b, 6, 0);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
  focus_style(b);
  lv_obj_add_event_cb(b, key_cb, LV_EVENT_KEY, nullptr); // Type-to-search, Backspace = back.
  return b;
}
static lv_obj_t *tag(lv_obj_t *parent, Radio r) {
  auto *t = label(parent, r == meshble::MESHCORE ? "MC" : "MT", BG, SMALL);
  lv_obj_set_style_bg_color(t, r == meshble::MESHCORE ? MC_COLOR : MT_COLOR, 0);
  lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(t, 4, 0);
  lv_obj_set_style_pad_hor(t, 4, 0);
  return t;
}
// Two-line list row: network tag, title, subtitle and an optional right badge.
static lv_obj_t *row(lv_obj_t *parent, Radio r, const char *title, const char *subtitle, const char *right,
                     lv_color_t title_color, lv_event_cb_t cb, intptr_t data) {
  const bool two = subtitle && subtitle[0];
  auto *b = tile(parent, LV_PCT(100), two ? 40 : 30, CARD_EDGE);
  lv_obj_set_style_pad_ver(b, 3, 0);
  lv_coord_t x = 0;
  if (r != meshble::UNKNOWN) {
    auto *t = tag(b, r);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 0, 0);
    x = 32;
  }
  const lv_coord_t right_w = right && right[0] ? 30 : 0, text_w = CONTENT_W - 26 - x - right_w;
  auto *t = line(b, title, title_color, BODY, text_w);
  lv_obj_set_pos(t, x, two ? 0 : 3);
  if (two) {
    auto *s = line(b, subtitle, MUTED, SMALL, text_w);
    lv_obj_set_pos(s, x, 18);
  }
  if (right_w) {
    auto *badge = label(b, right, BG, SMALL);
    lv_obj_set_style_bg_color(badge, ORANGE, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(badge, 8, 0);
    lv_obj_set_style_pad_hor(badge, 5, 0);
    lv_obj_align(badge, LV_ALIGN_RIGHT_MID, 0, 0);
  }
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)data);
  return b;
}
static lv_obj_t *scroller(lv_obj_t *parent) {
  auto *l = lv_obj_create(parent);
  lv_obj_remove_style_all(l);
  lv_obj_set_width(l, LV_PCT(100));
  lv_obj_set_flex_grow(l, 1);
  lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(l, 4, 0);
  lv_obj_set_style_pad_right(l, 2, 0);
  lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_ACTIVE);
  return l;
}
static void focus_first(lv_obj_t *obj) {
  if (obj) lv_group_focus_obj(obj);
}
static void empty(lv_obj_t *parent, const char *text) {
  auto *l = label(parent, text, MUTED, SMALL);
  lv_obj_set_width(l, LV_PCT(100));
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

// ---------- frame: top bar + left rail + content ----------
static void rail_cb(lv_event_t *e) {
  const Screen next = Screen((intptr_t)lv_event_get_user_data(e));
  filter = meshble::UNKNOWN;
  query[0] = 0;
  refocus_chip = -1;
  show(next);
}
static Screen rail_section(Screen s) {
  return s == RADIO ? RADIOS : s == GPS ? HOME : s == CONVERSATION ? (target.channel ? CHATS : CONTACTS) : s;
}
static void refresh_top() {
  char text[48];
  const int pct = tdeck::battery_percent(tdeck::battery_mv());
  const char *icon = pct > 80 ? LV_SYMBOL_BATTERY_FULL : pct > 55 ? LV_SYMBOL_BATTERY_3
                     : pct > 30 ? LV_SYMBOL_BATTERY_2 : pct > 10 ? LV_SYMBOL_BATTERY_1 : LV_SYMBOL_BATTERY_EMPTY;
  if (pct >= 0) snprintf(text, sizeof(text), "%s %d%%", icon, pct);
  else text[0] = 0;
  set_text(battery_label, text);
  const unsigned mt = network(meshble::MESHTASTIC).unread, mc = network(meshble::MESHCORE).unread;
  char counts[64] = "";
  if (mt && mc) snprintf(counts, sizeof(counts), "#ff9d3b MT %u#  #58b8ff MC %u#", mt, mc);
  else if (mt) snprintf(counts, sizeof(counts), "#ff9d3b MT %u#", mt);
  else if (mc) snprintf(counts, sizeof(counts), "#58b8ff MC %u#", mc);
  set_text(badges, counts);
}
static void back_cb(lv_event_t *) {
  show(screen == CONVERSATION ? (target.channel ? CHATS : CONTACTS) : screen == RADIO ? RADIOS : HOME);
}
static lv_obj_t *frame(const char *title, bool back) {
  lv_obj_clean(lv_scr_act());
  lv_obj_set_style_bg_color(lv_scr_act(), BG, 0);
  lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
  radio_status = messages = composer = send_feedback = pin_area = gps_text = nullptr;
  rail_box = active_rail = last_content = nullptr;
  for (auto &c : home_cards) c = HomeCard{};

  // Top bar: logo left, unread counts and battery right.
  auto *bar = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(bar);
  lv_obj_set_size(bar, tdeck::WIDTH, TOP);
  lv_obj_set_style_bg_color(bar, RAIL, 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  auto *logo = lv_label_create(bar);
  lv_label_set_recolor(logo, true);
  lv_label_set_text(logo, "#f1f5f9 Mesh##ff8a24 Crossway#");
  lv_obj_set_style_text_font(logo, LARGE, 0);
  lv_obj_align(logo, LV_ALIGN_LEFT_MID, 8, 0);
  battery_label = label(bar, "", MUTED, SMALL);
  lv_obj_align(battery_label, LV_ALIGN_RIGHT_MID, -6, 0);
  badges = label(bar, "", MUTED, SMALL);
  lv_label_set_recolor(badges, true);
  lv_obj_align(badges, LV_ALIGN_RIGHT_MID, -62, 0);

  // Left rail: one icon per section; the active one is highlighted.
  auto *rail = rail_box = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(rail);
  lv_obj_set_pos(rail, 0, TOP);
  lv_obj_set_size(rail, RAIL_W, CONTENT_H);
  lv_obj_set_style_bg_color(rail, RAIL, 0);
  lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, 0);
  lv_obj_clear_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(rail, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(rail, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_top(rail, 6, 0);
  lv_obj_set_style_pad_row(rail, 8, 0);
  static const struct { const char *icon; Screen screen; } items[] = {
      {LV_SYMBOL_HOME, HOME}, {LV_SYMBOL_ENVELOPE, CHATS}, {LV_SYMBOL_LIST, CONTACTS}, {LV_SYMBOL_BLUETOOTH, RADIOS}};
  const Screen active = rail_section(screen);
  for (const auto &it : items) {
    const bool on = it.screen == active;
    auto *b = tile(rail, 34, 34, on ? ORANGE : RAIL);
    lv_obj_set_style_bg_color(b, on ? FOCUS : RAIL, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    auto *icon = label(b, it.icon, on ? ORANGE : MUTED, LARGE);
    lv_obj_center(icon);
    lv_obj_add_event_cb(b, rail_cb, LV_EVENT_CLICKED, (void *)(intptr_t)it.screen);
    if (on) active_rail = b;
  }

  // Content column.
  content = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(content);
  lv_obj_set_pos(content, RAIL_W, TOP);
  lv_obj_set_size(content, CONTENT_W, CONTENT_H);
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(content, 5, 0);
  lv_obj_set_style_pad_row(content, 4, 0);
  lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);
  if (title) {
    auto *head = lv_obj_create(content);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_PCT(100), 22);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 6, 0);
    if (back) {
      auto *b = tile(head, 30, 22, CARD_EDGE);
      lv_obj_set_style_pad_all(b, 0, 0);
      lv_obj_center(label(b, LV_SYMBOL_LEFT, ORANGE, SMALL));
      lv_obj_add_event_cb(b, back_cb, LV_EVENT_CLICKED, nullptr);
    }
    line(head, title, TEXT, LARGE, CONTENT_W - 12 - (back ? 36 : 0));
  }
  refresh_top();
  return content;
}

// ---------- home ----------
// Same order as the Android home: radios, nodes, chats, channels, GPS + clock.
enum CardId { MT_RADIO, MC_RADIO, MT_NODES, MC_NODES, MT_CHATS, MC_CHATS, MT_CHANNELS, MC_CHANNELS, GPS_CARD, CLOCK_CARD };
static void card_cb(lv_event_t *e) {
  const auto id = CardId((intptr_t)lv_event_get_user_data(e));
  if (id >= GPS_CARD) { show(GPS); return; }
  const Radio r = (id % 2) == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
  filter = r;
  query[0] = 0;
  refocus_chip = -1;
  if (id <= MC_RADIO) {
    radio_screen = r;
    show(RADIO);
  } else if (id <= MC_NODES) show(CONTACTS);
  else {
    chat_channels = id >= MT_CHANNELS;
    unread_only = false;
    show(CHATS);
  }
}
static unsigned channel_count(Radio r) {
  unsigned n = 0;
  if (r == meshble::MESHTASTIC) {
    if (auto *c = meshmt::client)
      for (const auto &ch : c->data.channels) n += ch.loaded && ch.role;
  } else if (auto *c = meshmc::client)
    for (unsigned i = 0; i < c->channel_count && i < meshmc::MAX_CHANNELS; ++i) n += c->channels[i].loaded && c->channels[i].name[0];
  return n;
}
static void refresh_home() {
  if (!home_cards[0].box) return;
  char value[48], detail[200];
  const uint32_t now = epoch_now();
  for (unsigned i = 0; i < 2; ++i) {
    const Radio r = i == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
    const auto s = meshble::snapshot(r);
    const auto n = network(r);
    bool online = false, working = false;
    const char *state = short_state(n, s, r, online, working);
    auto &radio = home_cards[MT_RADIO + i];
    set_text(radio.value, state);
    set_color(radio.value, online ? TEXT : working ? ORANGE : MUTED);
    lv_obj_set_style_bg_color(radio.dot, online ? GOOD : working ? ORANGE : MUTED, 0);
    lv_obj_set_style_border_color(radio.box, online ? (r == meshble::MESHCORE ? MC_COLOR : MT_COLOR) : CARD_EDGE, 0);
    if (s.active_name[0]) set_text(radio.detail, s.active_name);
    else set_text(radio.detail, s.phase == meshble::OFF ? "Bluetooth is off" : "Select to connect");

    auto &nodes = home_cards[MT_NODES + i];
    if (n.known) snprintf(value, sizeof(value), "%u", n.nodes);
    else snprintf(value, sizeof(value), "--");
    set_text(nodes.value, value);
    if (!n.known) set_text(nodes.detail, "Connect the radio");
    else {
      // Recount "recent" with the best clock we have (GPS or MeshCore radio).
      unsigned recent = 0;
      if (now && r == meshble::MESHTASTIC) {
        if (auto *c = meshmt::client)
          for (unsigned k = 0; k < c->data.node_count; ++k) recent += mcxhome::recently_heard(c->data.nodes[k].last_heard, now);
      } else if (now) {
        if (auto *c = meshmc::client)
          for (unsigned k = 0; k < c->contact_count; ++k) {
            const auto &ct = c->contacts[k];
            recent += mcxhome::recently_heard(ct.lastmod > ct.advert ? ct.lastmod : ct.advert, now);
          }
      }
      if (now) snprintf(detail, sizeof(detail), "%u heard in the last 15 min%s", recent, online ? "" : " - radio offline");
      else snprintf(detail, sizeof(detail), "Saved %s - waiting for clock", r == meshble::MESHCORE ? "contacts" : "nodes");
      set_text(nodes.detail, detail);
    }

    auto &chats = home_cards[MT_CHATS + i];
    if (n.unread) snprintf(value, sizeof(value), "%u unread", n.unread);
    else snprintf(value, sizeof(value), "%s", n.known ? "No unread" : "--");
    set_text(chats.value, value);
    set_color(chats.value, n.unread ? ORANGE : TEXT);
    latest(r, detail, sizeof(detail));
    set_text(chats.detail, detail[0] ? detail : "No messages yet");

    auto &channels = home_cards[MT_CHANNELS + i];
    if (n.known) snprintf(value, sizeof(value), "%u", channel_count(r));
    else snprintf(value, sizeof(value), "--");
    set_text(channels.value, value);
    set_text(channels.detail, "Configured channels");
  }
  const auto fix = mcxgnss::snapshot();
  auto &gps = home_cards[GPS_CARD];
  if (fix.valid) {
    if (fix.have_accuracy) snprintf(value, sizeof(value), "+/-%.0f m", fix.horizontal_accuracy);
    else if (fix.have_satellites) snprintf(value, sizeof(value), "Fix - %u sats", fix.satellites);
    else snprintf(value, sizeof(value), "Fix");
    snprintf(detail, sizeof(detail), "%.4f, %.4f", fix.latitude, fix.longitude);
  } else {
    snprintf(value, sizeof(value), "%s", fix.frames ? "Searching" : "Waiting");
    snprintf(detail, sizeof(detail), "%s", fix.frames ? (fix.have_satellites ? "No fix yet - satellites in view" : "No fix yet") : "No GPS data yet");
  }
  set_text(gps.value, value);
  set_color(gps.value, fix.valid ? TEXT : MUTED);
  set_text(gps.detail, detail);
  auto &clock = home_cards[CLOCK_CARD];
  mcxclock::label(value, sizeof(value));
  if (!mcxclock::state.synced && now) {
    const time_t t = time_t(now);
    struct tm local = {};
    localtime_r(&t, &local);
    strftime(value, sizeof(value), "%H:%M", &local);
  }
  set_text(clock.value, now ? value : "--:--");
  set_text(clock.detail, mcxclock::state.synced ? "GPS time" : now ? "MeshCore radio time" : "Waiting for GPS or radio");
}
static void draw_home() {
  auto *c = frame(nullptr, false);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(c, 6, 0);
  lv_obj_set_style_pad_row(c, 6, 0);
  lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(c, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_ACTIVE);
  static const char *const titles[] = {"MESHTASTIC", "MESHCORE", "MT NODES", "MC NODES", "MT CHATS",
                                       "MC CHATS", "MT CHANNELS", "MC CHANNELS", "LOCAL GPS", "CLOCK"};
  const lv_coord_t w = (CONTENT_W - 10 - 6) / 2;
  for (unsigned i = 0; i < 10; ++i) {
    const bool radio = i < 2, extra = i >= GPS_CARD;
    const lv_color_t color = extra ? (i == GPS_CARD ? GOOD : ORANGE) : i % 2 == 0 ? MT_COLOR : MC_COLOR;
    const lv_coord_t h = radio ? 92 : 80;
    auto &card = home_cards[i];
    card.box = tile(c, w, h, CARD_EDGE);
    lv_obj_add_event_cb(card.box, card_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    auto *head = line(card.box, titles[i], color, SMALL, w - 24);
    lv_obj_set_pos(head, 0, 0);
    auto *arrow = label(card.box, LV_SYMBOL_RIGHT, MUTED, SMALL);
    lv_obj_align(arrow, LV_ALIGN_TOP_RIGHT, 0, 0);
    card.value = line(card.box, "--", TEXT, LARGE, w - 12);
    lv_obj_set_pos(card.value, 0, 18);
    card.detail = label(card.box, "", MUTED, SMALL);
    lv_label_set_long_mode(card.detail, LV_LABEL_LONG_DOT);
    if (radio) { // Status light: green ready, orange working, grey offline.
      card.dot = lv_obj_create(card.box);
      lv_obj_remove_style_all(card.dot);
      lv_obj_set_size(card.dot, 9, 9);
      lv_obj_set_style_radius(card.dot, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_opa(card.dot, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(card.dot, MUTED, 0);
      lv_obj_set_pos(card.dot, 1, 49);
      lv_obj_set_size(card.detail, w - 26, 2 * lv_font_get_line_height(SMALL));
      lv_obj_set_pos(card.detail, 14, 45);
    } else {
      lv_obj_set_size(card.detail, w - 12, 2 * lv_font_get_line_height(SMALL));
      lv_obj_set_pos(card.detail, 0, 40);
    }
  }
  refresh_home();
  focus_first(home_cards[0].box);
}

// ---------- local GPS ----------
static void gps_details(char *out, size_t size) {
  const auto fix = mcxgnss::snapshot();
  const auto diag = mcxgnss::status();
  char clock[8];
  mcxclock::label(clock, sizeof(clock));
  int n = 0;
  if (fix.valid) {
    n += snprintf(out + n, size - n, "Position  %.6f, %.6f\n", fix.latitude, fix.longitude);
    if (fix.have_accuracy) n += snprintf(out + n, size - n, "Accuracy  +/- %.1f m\n", fix.horizontal_accuracy);
    if (fix.have_altitude) n += snprintf(out + n, size - n, "Altitude  %.0f m\n", fix.altitude);
    if (fix.have_speed) n += snprintf(out + n, size - n, "Speed  %.1f km/h\n", fix.speed_kmh);
  } else n += snprintf(out + n, size - n, "%s\n", fix.frames ? "Searching for a fix. Go outside or near a window." : "No data from the GPS module yet.");
  if (fix.have_satellites) n += snprintf(out + n, size - n, "Satellites  %u\n", fix.satellites);
  if (fix.have_hdop) n += snprintf(out + n, size - n, "HDOP  %.1f\n", fix.hdop);
  n += snprintf(out + n, size - n, "Time  %s  %s\n", clock, mcxclock::state.synced ? "(GPS UTC)" : "(not synced)");
  n += snprintf(out + n, size - n, "Zone  %s\n", mcxclock::zone_name());
  snprintf(out + n, size - n, "Module  %u baud, %lu bytes, %lu sentences", diag.baud, (unsigned long)diag.bytes, (unsigned long)fix.frames);
}
static void draw_gps() {
  auto *c = frame("Local GPS", true);
  char text[400];
  gps_details(text, sizeof(text));
  gps_text = label(c, text, TEXT, SMALL);
  lv_obj_set_width(gps_text, LV_PCT(100));
  lv_label_set_long_mode(gps_text, LV_LABEL_LONG_WRAP);
  empty(c, "T-Deck Plus built-in GNSS. It sets the clock (for \"heard\" ages) and the distance and bearing to contacts.");
  focus_first(lv_obj_get_child(lv_obj_get_child(c, 0), 0)); // Back button.
}
// ---------- list filters (chips) and type-to-search ----------
enum ChipId { CHIP_DIRECT, CHIP_CHANNELS, CHIP_NETWORK, CHIP_UNREAD, CHIP_SORT, CHIP_KIND };
static void chip_cb(lv_event_t *e) {
  const auto id = ChipId((intptr_t)lv_event_get_user_data(e));
  switch (id) {
  case CHIP_DIRECT: chat_channels = false; break;
  case CHIP_CHANNELS: chat_channels = true; break;
  case CHIP_NETWORK:
    filter = filter == meshble::UNKNOWN ? meshble::MESHTASTIC : filter == meshble::MESHTASTIC ? meshble::MESHCORE : meshble::UNKNOWN;
    break;
  case CHIP_UNREAD: unread_only = !unread_only; break;
  case CHIP_SORT: sort_mode = uint8_t((sort_mode + 1) % 3); break;
  case CHIP_KIND: kind_filter = uint8_t((kind_filter + 1) % 4); break;
  }
  refocus_chip = id;
  show(screen);
}
static lv_obj_t *chip(lv_obj_t *parent, ChipId id, const char *text, bool active) {
  auto *b = tile(parent, LV_SIZE_CONTENT, 22, active ? ORANGE : CARD_EDGE);
  lv_obj_set_style_pad_hor(b, 7, 0);
  lv_obj_set_style_pad_ver(b, 0, 0);
  lv_obj_set_style_radius(b, 11, 0);
  if (active) lv_obj_set_style_bg_color(b, FOCUS, 0);
  auto *l = label(b, text, active ? ORANGE : TEXT, SMALL);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)id);
  if (refocus_chip == int(id)) lv_group_focus_obj(b);
  return b;
}
static lv_obj_t *chip_row(lv_obj_t *parent) {
  auto *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, LV_PCT(100), 22);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(r, 4, 0);
  return r;
}
static const char *network_chip() {
  return filter == meshble::MESHTASTIC ? "MT" : filter == meshble::MESHCORE ? "MC" : "All";
}
static void search_line(lv_obj_t *parent, unsigned shown, unsigned total) {
  char text[80];
  if (query[0]) snprintf(text, sizeof(text), LV_SYMBOL_EDIT " \"%s\"  %u of %u  (Backspace clears)", query, shown, total);
  else snprintf(text, sizeof(text), LV_SYMBOL_EDIT " Type to search  -  %u shown", shown);
  line(parent, text, query[0] ? ORANGE : MUTED, SMALL, CONTENT_W - 10);
}
// Keys on any list item: letters search, Backspace edits the search or goes back.
static void key_cb(lv_event_t *e) {
  const uint32_t key = lv_event_get_key(e);
  if (screen == CHATS || screen == CONTACTS) {
    const size_t n = strlen(query);
    if (key >= 32 && key < 127 && n + 1 < sizeof(query)) {
      query[n] = char(key);
      query[n + 1] = 0;
    } else if (key == LV_KEY_BACKSPACE && n) {
      query[n - 1] = 0;
    } else return;
    refocus_chip = -1;
    show(screen);
    return;
  }
  if (key == LV_KEY_BACKSPACE && screen != HOME) {
    show(screen == CONVERSATION ? (target.channel ? CHATS : CONTACTS) : screen == RADIO ? RADIOS : HOME);
  }
}

// ---------- chats: Direct / Channels, like the Android Chats tab ----------
struct Thread {
  Target target;
  char preview[100];
  uint32_t when;
  unsigned unread;
};
static Thread *threads = nullptr;
static constexpr unsigned MAX_THREADS = meshmt::MAX_CHANNELS + meshmc::MAX_CHANNELS + 96;
static unsigned thread_count = 0;
static Thread *thread_for(Radio r, bool channel, uint16_t index, uint32_t node, const uint8_t *key) {
  for (unsigned i = 0; i < thread_count; ++i) {
    auto &t = threads[i].target;
    if (t.radio == r && t.channel == channel && t.index == index && t.node == node && (!key || !memcmp(t.key, key, 6)))
      return &threads[i];
  }
  if (thread_count >= MAX_THREADS) return nullptr;
  auto &t = threads[thread_count++];
  t = Thread{};
  t.target.radio = r;
  t.target.channel = channel;
  t.target.index = index;
  t.target.node = node;
  if (key) memcpy(t.target.key, key, 6);
  return &t;
}
static void note(Thread *t, uint32_t when, bool unread, bool outgoing, const char *sender, const char *text, uint32_t order) {
  if (!t) return;
  if (unread) ++t->unread;
  const uint32_t key = when >= mcxnodeage::VALID_TIME ? when : order; // Fall back to arrival order.
  if (key >= t->when) {
    t->when = key;
    if (outgoing) snprintf(t->preview, sizeof(t->preview), "You: %s", text);
    else if (sender && sender[0]) snprintf(t->preview, sizeof(t->preview), "%s: %s", sender, text);
    else snprintf(t->preview, sizeof(t->preview), "%s", text);
  }
}
static void collect_threads() {
  if (!threads) threads = (Thread *)lv_mem_alloc(sizeof(Thread) * MAX_THREADS); // PSRAM via LVGL allocator.
  thread_count = 0;
  if (!threads) return;
  if (auto *c = meshmt::client; c && filter != meshble::MESHCORE) {
    if (chat_channels)
      for (unsigned i = 0; i < meshmt::MAX_CHANNELS; ++i) {
        const auto &ch = c->data.channels[i];
        if (!ch.loaded || !ch.role) continue;
        auto *t = thread_for(meshble::MESHTASTIC, true, uint16_t(i), meshmt::BROADCAST, nullptr);
        if (t) snprintf(t->target.title, sizeof(t->target.title), "# %s", ch.name[0] ? ch.name : "Primary");
      }
    for (const auto &m : c->data.messages) {
      if (!m.seq || (m.to == meshmt::BROADCAST) != chat_channels) continue;
      Thread *t = nullptr;
      if (chat_channels) t = thread_for(meshble::MESHTASTIC, true, m.channel, meshmt::BROADCAST, nullptr);
      else {
        const uint32_t peer = m.outgoing ? m.to : m.from;
        t = thread_for(meshble::MESHTASTIC, false, 0, peer, nullptr);
        if (t && !t->target.title[0]) {
          auto *n = c->node(peer);
          if (n && n->name[0]) snprintf(t->target.title, sizeof(t->target.title), "%s", n->name);
          else snprintf(t->target.title, sizeof(t->target.title), "!%08lx", (unsigned long)peer);
        }
      }
      note(t, m.time, !m.outgoing && !m.read, m.outgoing, mt_sender(m.from), m.text, m.seq);
    }
  }
  if (auto *c = meshmc::client; c && filter != meshble::MESHTASTIC) {
    if (chat_channels)
      for (unsigned i = 0; i < c->channel_count && i < meshmc::MAX_CHANNELS; ++i) {
        const auto &ch = c->channels[i];
        if (!ch.loaded || !ch.name[0]) continue;
        auto *t = thread_for(meshble::MESHCORE, true, uint16_t(i), 0, nullptr);
        if (t) snprintf(t->target.title, sizeof(t->target.title), "%s%s", ch.name[0] == '#' ? "" : "# ", ch.name);
      }
    for (const auto &m : c->messages) {
      if (!m.id || m.channel != chat_channels) continue;
      Thread *t = nullptr;
      if (chat_channels) {
        if (m.slot >= c->channel_count) continue;
        t = thread_for(meshble::MESHCORE, true, m.slot, 0, nullptr);
      } else {
        t = thread_for(meshble::MESHCORE, false, 0, 0, m.key);
        if (t && !t->target.title[0]) snprintf(t->target.title, sizeof(t->target.title), "%s", mc_contact_name(m.key));
      }
      note(t, m.observed_at ? m.observed_at : m.timestamp, !m.outgoing && !m.read, m.outgoing, nullptr, m.text, m.id);
    }
  }
  std::sort(threads, threads + thread_count, [](const Thread &a, const Thread &b) {
    if ((a.unread > 0) != (b.unread > 0)) return a.unread > 0;
    return a.when > b.when;
  });
}
static void open_thread(lv_event_t *e) {
  const unsigned i = unsigned((intptr_t)lv_event_get_user_data(e));
  if (!threads || i >= thread_count) return;
  target = threads[i].target;
  if (target.radio == meshble::MESHCORE && !target.channel) { // Resolve the contact index for sending.
    if (auto *c = meshmc::client)
      for (unsigned k = 0; k < c->contact_count; ++k)
        if (!memcmp(c->contacts[k].key, target.key, 6)) target.index = uint16_t(k);
  }
  show(CONVERSATION);
}
// Thread row: tag, title, preview; right side shows time and the unread badge.
static lv_obj_t *thread_row(lv_obj_t *parent, const Thread &t, intptr_t index) {
  auto *b = tile(parent, LV_PCT(100), 40, CARD_EDGE);
  lv_obj_set_style_pad_ver(b, 3, 0);
  auto *tg = tag(b, t.target.radio);
  lv_obj_align(tg, LV_ALIGN_LEFT_MID, 0, 0);
  const lv_coord_t text_w = CONTENT_W - 26 - 32 - 40;
  line(b, t.target.title, t.unread ? TEXT : TEXT, BODY, text_w);
  lv_obj_set_pos(lv_obj_get_child(b, -1), 32, 0);
  line(b, t.preview[0] ? t.preview : "No messages yet", MUTED, SMALL, text_w);
  lv_obj_set_pos(lv_obj_get_child(b, -1), 32, 18);
  char when[8];
  when_text(t.when, when, sizeof(when));
  if (when[0]) {
    auto *w = label(b, when, MUTED, SMALL);
    lv_obj_align(w, LV_ALIGN_TOP_RIGHT, 0, 0);
  }
  if (t.unread) {
    char n[8];
    snprintf(n, sizeof(n), "%u", t.unread > 99 ? 99 : t.unread);
    auto *badge = label(b, n, BG, SMALL);
    lv_obj_set_style_bg_color(badge, ORANGE, 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(badge, 8, 0);
    lv_obj_set_style_pad_hor(badge, 5, 0);
    lv_obj_align(badge, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  }
  lv_obj_add_event_cb(b, open_thread, LV_EVENT_CLICKED, (void *)index);
  return b;
}
static void draw_chats() {
  auto *c = frame(nullptr, false);
  auto *r1 = chip_row(c);
  chip(r1, CHIP_DIRECT, "Direct", !chat_channels);
  chip(r1, CHIP_CHANNELS, "Channels", chat_channels);
  chip(r1, CHIP_UNREAD, "Unread", unread_only);
  chip(r1, CHIP_NETWORK, network_chip(), filter != meshble::UNKNOWN);
  collect_threads();
  unsigned shown = 0;
  for (unsigned i = 0; i < thread_count; ++i)
    shown += (!unread_only || threads[i].unread) && matches(threads[i].target.title, threads[i].preview);
  search_line(c, shown, thread_count);
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  for (unsigned i = 0; i < thread_count; ++i) {
    const auto &t = threads[i];
    if ((unread_only && !t.unread) || !matches(t.target.title, t.preview)) continue;
    auto *b = thread_row(l, t, intptr_t(i));
    if (!first) first = b;
  }
  if (!first)
    empty(l, thread_count ? "Nothing matches these filters." : chat_channels ? "No channels yet. Connect a radio under " LV_SYMBOL_BLUETOOTH " Radios."
                                                                           : "No direct messages yet. Open a contact to start one.");
  if (refocus_chip < 0) focus_first(first ? first : lv_obj_get_child(r1, 0));
}

// ---------- contacts: like the Android Contacts tab ----------
struct Peer {
  Radio radio;
  uint16_t index;   // MeshCore contact index or Meshtastic node index.
  uint8_t type;     // MeshCore: 1 companion, 2 repeater, 3 room, 4 sensor; Meshtastic: 1.
  bool has_pos;
  uint32_t heard;
  float km, bearing;
};
static Peer *peers = nullptr;
static unsigned peer_count = 0;
static const char *kind_name(uint8_t type) {
  return type == 2 ? "Repeater" : type == 3 ? "Room" : type == 4 ? "Sensor" : "Companion";
}
static bool kind_ok(uint8_t type) {
  return kind_filter == 0 || (kind_filter == 1 && type <= 1) || (kind_filter == 2 && type == 2) ||
         (kind_filter == 3 && type >= 3);
}
static const char *peer_name(const Peer &p) {
  static char buf[16];
  if (p.radio == meshble::MESHCORE) return meshmc::client->contacts[p.index].name;
  const auto &n = meshmt::client->data.nodes[p.index];
  if (n.name[0]) return n.name;
  snprintf(buf, sizeof(buf), "!%08lx", (unsigned long)n.num);
  return buf;
}
static void collect_peers() {
  if (!peers) peers = (Peer *)lv_mem_alloc(sizeof(Peer) * (meshmt::MAX_NODES + meshmc::MAX_CONTACTS));
  peer_count = 0;
  if (!peers) return;
  const Position me = own_position();
  auto place = [&](Peer &p, double lat, double lon) {
    if (!me.valid || (!lat && !lon)) return;
    double b = 0;
    p.km = float(distance_km(me.lat, me.lon, lat, lon, b));
    p.bearing = float(b);
    p.has_pos = true;
  };
  if (auto *c = meshmt::client; c && filter != meshble::MESHCORE && kind_ok(1))
    for (unsigned i = 0; i < c->data.node_count && i < meshmt::MAX_NODES; ++i) {
      const auto &n = c->data.nodes[i];
      if (!n.num || n.num == c->data.my_num) continue;
      Peer p{meshble::MESHTASTIC, uint16_t(i), 1, false, n.last_heard, 0, 0};
      if (n.has_lat && n.has_lon) place(p, n.latitude / 1e7, n.longitude / 1e7);
      peers[peer_count++] = p;
    }
  if (auto *c = meshmc::client; c && filter != meshble::MESHTASTIC)
    for (unsigned i = 0; i < c->contact_count && i < meshmc::MAX_CONTACTS; ++i) {
      const auto &ct = c->contacts[i];
      if (!kind_ok(ct.type)) continue;
      Peer p{meshble::MESHCORE, uint16_t(i), ct.type, false, ct.lastmod > ct.advert ? ct.lastmod : ct.advert, 0, 0};
      place(p, ct.lat / 1e6, ct.lon / 1e6);
      peers[peer_count++] = p;
    }
  std::sort(peers, peers + peer_count, [](const Peer &a, const Peer &b) {
    if (sort_mode == 1 && a.has_pos != b.has_pos) return a.has_pos;
    if (sort_mode == 1 && a.has_pos) return a.km < b.km;
    if (sort_mode == 2) return strcasecmp(peer_name(a), peer_name(b)) < 0;
    return a.heard > b.heard;
  });
}
static void open_peer(lv_event_t *e) {
  const unsigned i = unsigned((intptr_t)lv_event_get_user_data(e));
  if (!peers || i >= peer_count) return;
  const auto &p = peers[i];
  target = Target{};
  target.radio = p.radio;
  if (p.radio == meshble::MESHCORE) {
    const auto &ct = meshmc::client->contacts[p.index];
    target.index = p.index;
    memcpy(target.key, ct.key, 6);
    snprintf(target.title, sizeof(target.title), "%s", ct.name);
  } else {
    const auto &n = meshmt::client->data.nodes[p.index];
    target.node = n.num;
    snprintf(target.title, sizeof(target.title), "%s", peer_name(p));
  }
  show(CONVERSATION);
}
static void contact_action(lv_event_t *e) {
  auto *c = meshmc::client;
  if (!c || !mc_ready()) return;
  if ((intptr_t)lv_event_get_user_data(e) == 0) c->simple(7, 1); // Flood advert: "announce my presence".
  else c->simple(4);                                             // Refresh contacts from the radio.
  show(CONTACTS);
}
static void draw_contacts() {
  auto *c = frame(nullptr, false);
  auto *r1 = chip_row(c);
  chip(r1, CHIP_NETWORK, network_chip(), filter != meshble::UNKNOWN);
  static const char *const sorts[] = {"Sort: Recent", "Sort: Distance", "Sort: Name"};
  chip(r1, CHIP_SORT, sorts[sort_mode], sort_mode != 0);
  static const char *const kinds[] = {"All types", "Companions", "Repeaters", "Rooms"};
  chip(r1, CHIP_KIND, kinds[kind_filter], kind_filter != 0);
  collect_peers();
  unsigned shown = 0;
  for (unsigned i = 0; i < peer_count; ++i) shown += matches(peer_name(peers[i]));
  search_line(c, shown, peer_count);
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  if (mc_ready() && filter != meshble::MESHTASTIC && !query[0]) {
    row(l, meshble::UNKNOWN, LV_SYMBOL_GPS "  Announce my presence", "Help other MeshCore devices discover your radio",
        nullptr, MC_COLOR, contact_action, 0);
    row(l, meshble::UNKNOWN, LV_SYMBOL_REFRESH "  Refresh radio contacts", "Reload the contact list from the radio",
        nullptr, MC_COLOR, contact_action, 1);
  }
  const uint32_t now = epoch_now();
  static constexpr unsigned LIMIT = 60;
  unsigned listed = 0;
  char sub[120], age[24], where[32];
  for (unsigned i = 0; i < peer_count && listed < LIMIT; ++i) {
    const auto &p = peers[i];
    const char *name = peer_name(p);
    if (!matches(name)) continue;
    age_text(p.heard, now, age, sizeof(age));
    where[0] = 0;
    if (p.has_pos) snprintf(where, sizeof(where), "  %.1f km %s", p.km, compass(p.bearing));
    snprintf(sub, sizeof(sub), "%s - %s%s", p.radio == meshble::MESHCORE ? kind_name(p.type) : "Node", age, where);
    auto *b = row(l, p.radio, name[0] ? name : "(unnamed)", sub, nullptr, TEXT, open_peer, intptr_t(i));
    if (!first) first = b;
    ++listed;
  }
  if (shown > listed) {
    char more[64];
    snprintf(more, sizeof(more), "%u more - type to search", shown - listed);
    empty(l, more);
  }
  if (!listed) empty(l, peer_count ? "Nothing matches these filters." : "No contacts yet. Connect a radio under " LV_SYMBOL_BLUETOOTH " Radios.");
  if (refocus_chip < 0) focus_first(first ? first : lv_obj_get_child(r1, 0));
}

// ---------- radios ----------
static void radios_cb(lv_event_t *e) {
  const intptr_t v = (intptr_t)lv_event_get_user_data(e);
  if (v == 2) {
    if (ble_off()) (void)meshble::request_start();
    else (void)meshble::request_stop();
    show(RADIOS);
    return;
  }
  radio_screen = v == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
  show(RADIO);
}
static void draw_radios() {
  auto *c = frame("Radios", false);
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  for (unsigned i = 0; i < 2; ++i) {
    const Radio r = i == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
    const auto s = meshble::snapshot(r);
    const auto n = network(r);
    const auto card = mcxhome::radio(n, r, mcxhome::Phase(s.phase), r, s.pin_required || s.confirm_required);
    char sub[96];
    snprintf(sub, sizeof(sub), "%s%s%s", card.state, s.active_name[0] ? " - " : "", s.active_name);
    auto *b = row(l, r, r == meshble::MESHCORE ? "MeshCore radio" : "Meshtastic radio", sub, nullptr, TEXT, radios_cb,
                  intptr_t(i));
    if (!first) first = b;
  }
  row(l, meshble::UNKNOWN, ble_off() ? LV_SYMBOL_POWER "  Turn Bluetooth on" : LV_SYMBOL_POWER "  Turn Bluetooth off",
      "Disconnects both radios", nullptr, ble_off() ? ORANGE : MUTED, radios_cb, 2);
  char about[96];
  snprintf(about, sizeof(about), "T-Deck Plus %s. Networks stay separate: no forwarding between them.",
           MCX_TDECK_VERSION);
  empty(l, about);
  focus_first(first);
}
static void radio_cb(lv_event_t *e) {
  const intptr_t v = (intptr_t)lv_event_get_user_data(e);
  meshble::select(radio_screen);
  if (v == -1) (void)meshble::request_start();
  else if (v == -2) meshble::scan(false);
  else if (v == -3) meshble::disconnect(radio_screen);
  else if (v == -4) (void)meshble::confirm_number(radio_screen, true);
  else if (v == -5) (void)meshble::confirm_number(radio_screen, false);
  else if (v >= 0) meshble::connect(int(v));
  drawn_signature = 0; // Rebuild with the new phase.
}
static void pin_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_READY && lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  if (!pin_area) return;
  const char *text = lv_textarea_get_text(pin_area);
  const uint32_t pin = uint32_t(strtoul(text, nullptr, 10));
  if (strlen(text) == 6) (void)meshble::submit_pin(radio_screen, pin);
  drawn_signature = 0;
}
static uint32_t radio_signature() {
  auto s = meshble::snapshot(radio_screen);
  return 1 + uint32_t(s.phase) * 7919u + s.count * 131u + (s.pin_required ? 17u : 0) +
         (s.confirm_required ? 29u : 0) + s.compare_number;
}
static void radio_text(char *out, size_t size) {
  const auto s = meshble::snapshot(radio_screen);
  const auto n = network(radio_screen);
  const auto card =
      mcxhome::radio(n, radio_screen, mcxhome::Phase(s.phase), radio_screen, s.pin_required || s.confirm_required);
  snprintf(out, size, "%s%s%s\n%s", card.state, s.active_name[0] ? " - " : "", s.active_name, s.status);
}
static void draw_radio() {
  const bool mt = radio_screen == meshble::MESHTASTIC;
  meshble::select(radio_screen);
  auto *c = frame(mt ? "Meshtastic radio" : "MeshCore radio", true);
  auto s = meshble::snapshot(radio_screen);
  char text[200];
  radio_text(text, sizeof(text));
  radio_status = label(c, text, mt ? MT_COLOR : MC_COLOR, SMALL);
  lv_obj_set_width(radio_status, LV_PCT(100));
  lv_label_set_long_mode(radio_status, LV_LABEL_LONG_WRAP);
  if (s.pin_required) {
    empty(c, "Enter the 6-digit PIN shown on the radio, then press Enter:");
    pin_area = lv_textarea_create(c);
    lv_textarea_set_one_line(pin_area, true);
    lv_textarea_set_accepted_chars(pin_area, "0123456789");
    lv_textarea_set_max_length(pin_area, 6);
    lv_obj_set_width(pin_area, LV_PCT(100));
    lv_obj_add_event_cb(pin_area, pin_cb, LV_EVENT_READY, nullptr);
    focus_first(pin_area);
    drawn_signature = radio_signature();
    return;
  }
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  if (s.confirm_required) {
    snprintf(text, sizeof(text), LV_SYMBOL_OK "  Confirm %06u", unsigned(s.compare_number));
    first = row(l, meshble::UNKNOWN, text, "Only if the radio shows the same number", nullptr, ORANGE, radio_cb, -4);
    row(l, meshble::UNKNOWN, LV_SYMBOL_CLOSE "  Reject", nullptr, nullptr, BAD, radio_cb, -5);
  } else if (s.phase == meshble::OFF) {
    first = row(l, meshble::UNKNOWN, LV_SYMBOL_POWER "  Turn Bluetooth on", nullptr, nullptr, ORANGE, radio_cb, -1);
  } else {
    if (s.phase == meshble::READY)
      first = row(l, meshble::UNKNOWN, LV_SYMBOL_CLOSE "  Disconnect", nullptr, nullptr, BAD, radio_cb, -3);
    auto *scan = row(l, meshble::UNKNOWN,
                     s.phase == meshble::SCANNING ? LV_SYMBOL_REFRESH "  Scanning..." : LV_SYMBOL_REFRESH "  Scan for radios",
                     nullptr, nullptr, ORANGE, radio_cb, -2);
    if (!first) first = scan;
    for (unsigned i = 0; i < s.count && i < 8; ++i) {
      const auto &p = s.peers[i];
      const bool match = p.advertised == radio_screen || p.advertised == meshble::UNKNOWN;
      char sub[48], dbm[16];
      snprintf(sub, sizeof(sub), "%d dBm  %s", int(p.rssi), match ? "Select to connect" : "Other network");
      dbm[0] = 0;
      row(l, p.advertised, p.name[0] ? p.name : "(unnamed)", sub, dbm, match ? TEXT : MUTED, radio_cb, intptr_t(i));
    }
  }
  focus_first(first);
  drawn_signature = radio_signature();
}

// ---------- conversation ----------
static bool mc_target_index(uint16_t &index) {
  auto *c = meshmc::client;
  if (!c) return false;
  if (target.channel) {
    index = target.index;
    return index < c->channel_count;
  }
  for (unsigned i = 0; i < c->contact_count && i < meshmc::MAX_CONTACTS; ++i)
    if (!memcmp(c->contacts[i].key, target.key, 6)) {
      index = uint16_t(i);
      return true;
    }
  return false;
}
static const char *mc_delivery(meshmc::Delivery d) {
  switch (d) {
  case meshmc::QUEUED: return "queued";
  case meshmc::ACCEPTED: return "sent";
  case meshmc::DELIVERED: return "delivered";
  case meshmc::REJECTED: return "failed";
  case meshmc::UNCERTAIN: return "unconfirmed";
  default: return "";
  }
}
// Chat bubble: incoming on the left in a card, outgoing on the right in orange.
static void bubble(const char *sender, const char *text, const char *status, bool outgoing, lv_color_t color) {
  auto *holder = lv_obj_create(messages);
  lv_obj_remove_style_all(holder);
  lv_obj_set_size(holder, LV_PCT(100), LV_SIZE_CONTENT);
  auto *b = lv_obj_create(holder);
  lv_obj_remove_style_all(b);
  lv_obj_set_width(b, LV_PCT(88));
  lv_obj_set_height(b, LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(b, outgoing ? FOCUS : CARD, 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(b, 8, 0);
  lv_obj_set_style_pad_all(b, 5, 0);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(b, 1, 0);
  lv_obj_align(b, outgoing ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, 0, 0);
  if (sender && sender[0]) label(b, sender, color, SMALL);
  auto *body = label(b, text, TEXT, SMALL);
  lv_obj_set_width(body, LV_PCT(100));
  lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
  if (status && status[0]) {
    auto *s = label(b, status, outgoing ? ORANGE : MUTED, SMALL);
    lv_obj_set_width(s, LV_PCT(100));
    lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_RIGHT, 0);
  }
}
// Messages of the open conversation, oldest first. key = Meshtastic seq or
// MeshCore id (arrival order on this device).
struct ConvItem { uint16_t index; uint32_t key; };
static ConvItem conv_items[meshmt::MAX_MESSAGES > meshmc::MAX_MESSAGES ? meshmt::MAX_MESSAGES : meshmc::MAX_MESSAGES];
static unsigned conv_count = 0, conv_unread = 0, new_below = 0;
static uint32_t conv_sig = 0, first_unread_key = 0, last_key = 0;
static bool conv_fresh = true;
static lv_obj_t *divider = nullptr;
static void collect_conversation() {
  conv_count = 0;
  if (target.radio == meshble::MESHTASTIC) {
    auto *c = meshmt::client;
    if (!c) return;
    const auto t = c->target(target.node, uint8_t(target.index));
    for (unsigned i = 0; i < meshmt::MAX_MESSAGES; ++i)
      if (meshmt::message_belongs(c->data.messages[i], t, c->data.my_num))
        conv_items[conv_count++] = ConvItem{uint16_t(i), c->data.messages[i].seq};
  } else if (auto *c = meshmc::client) {
    uint16_t index = 0;
    if (!mc_target_index(index)) return;
    for (unsigned i = 0; i < meshmc::MAX_MESSAGES; ++i) {
      const auto &m = c->messages[i];
      if (!m.id || m.channel != target.channel) continue;
      if (target.channel ? m.slot == index : !memcmp(m.key, target.key, 6)) conv_items[conv_count++] = ConvItem{uint16_t(i), m.id};
    }
  }
  std::sort(conv_items, conv_items + conv_count, [](const ConvItem &a, const ConvItem &b) { return a.key < b.key; });
}
static bool item_outgoing(const ConvItem &it) {
  return target.radio == meshble::MESHTASTIC ? meshmt::client->data.messages[it.index].outgoing
                                             : meshmc::client->messages[it.index].outgoing;
}
static bool item_read(const ConvItem &it) {
  return target.radio == meshble::MESHTASTIC ? meshmt::client->data.messages[it.index].read
                                             : meshmc::client->messages[it.index].read;
}
// Changes only when this conversation gains a message or a delivery state moves,
// not on every radio status update (which made the chat jump to the end).
static uint32_t conversation_signature() {
  collect_conversation();
  uint32_t h = 2166136261u ^ conv_count;
  for (unsigned i = 0; i < conv_count; ++i) {
    const auto &it = conv_items[i];
    const uint32_t d = target.radio == meshble::MESHTASTIC ? uint32_t(meshmt::client->data.messages[it.index].delivery)
                                                           : uint32_t(meshmc::client->messages[it.index].delivery);
    h = (h ^ it.key ^ (d << 24)) * 16777619u;
  }
  return h;
}
static void scroll_feedback() {
  if (!send_feedback) return;
  char text[64];
  if (new_below) snprintf(text, sizeof(text), LV_SYMBOL_DOWN " %u new below - roll down", new_below);
  else snprintf(text, sizeof(text), "%s", target.radio == meshble::MESHTASTIC ? "Enter sends to Meshtastic" : "Enter sends to MeshCore");
  set_text(send_feedback, text);
  set_color(send_feedback, new_below ? ORANGE : MUTED);
}
static void messages_scrolled(lv_event_t *) {
  if (new_below && lv_obj_get_scroll_bottom(messages) <= 12) {
    new_below = 0;
    scroll_feedback();
  }
}
static void render_messages() {
  if (!messages) return;
  const bool at_bottom = lv_obj_get_scroll_bottom(messages) <= 12;
  const lv_coord_t old_y = lv_obj_get_scroll_y(messages);
  conv_sig = conversation_signature();
  lv_obj_clean(messages);
  divider = nullptr;
  static constexpr unsigned SHOW = 60;
  const lv_color_t color = target.radio == meshble::MESHCORE ? MC_COLOR : MT_COLOR;
  unsigned arrived = 0;
  uint16_t mc_index = 0;
  if (target.radio == meshble::MESHCORE) mc_target_index(mc_index);
  for (unsigned k = conv_count > SHOW ? conv_count - SHOW : 0; k < conv_count; ++k) {
    const auto &it = conv_items[k];
    if (first_unread_key && it.key == first_unread_key) { // "N new" marker before the first unread message.
      char text[40];
      snprintf(text, sizeof(text), "- - -  %u new  - - -", conv_unread);
      divider = label(messages, text, ORANGE, SMALL);
      lv_obj_set_width(divider, LV_PCT(100));
      lv_obj_set_style_text_align(divider, LV_TEXT_ALIGN_CENTER, 0);
    }
    if (!conv_fresh && it.key > last_key && !item_outgoing(it)) ++arrived;
    if (target.radio == meshble::MESHTASTIC) {
      auto &m = meshmt::client->data.messages[it.index];
      bubble(m.outgoing ? nullptr : mt_sender(m.from), m.text, m.outgoing ? meshmt::delivery_name(m.delivery) : nullptr,
             m.outgoing, color);
      m.read = true;
    } else {
      auto &m = meshmc::client->messages[it.index];
      // Channel text already carries "name: " from MeshCore.
      bubble(m.outgoing || target.channel ? nullptr : meshmc::client->contacts[mc_index].name, m.text,
             m.outgoing ? mc_delivery(m.delivery) : nullptr, m.outgoing, color);
      m.read = true;
    }
  }
  if (conv_count) last_key = conv_items[conv_count - 1].key;
  if (!conv_count) empty(messages, "No messages yet. Type below and press Enter.");
  lv_obj_update_layout(messages);
  if (conv_fresh) { // Opening: start at the first unread message, else at the newest.
    if (divider) lv_obj_scroll_to_y(messages, lv_obj_get_y(divider) - 4, LV_ANIM_OFF);
    else lv_obj_scroll_to_y(messages, LV_COORD_MAX, LV_ANIM_OFF);
    conv_fresh = false;
  } else if (at_bottom) { // Following the conversation: stay at the newest message.
    lv_obj_scroll_to_y(messages, LV_COORD_MAX, LV_ANIM_OFF);
    new_below = 0;
  } else { // Reading older messages: keep the place and say what arrived.
    lv_obj_scroll_to_y(messages, old_y, LV_ANIM_OFF);
    new_below += arrived;
  }
  scroll_feedback();
  last_draw_ms = now_ms();
}
static void send_cb(lv_event_t *) {
  if (!composer) return;
  const char *text = lv_textarea_get_text(composer);
  if (!text[0]) return;
  const char *problem = nullptr;
  bool ok = false;
  if (target.radio == meshble::MESHTASTIC) {
    auto *c = meshmt::client;
    if (!c) problem = "Meshtastic radio not connected.";
    else {
      const auto t = c->target(target.node, uint8_t(target.index));
      problem = c->send_problem(t, text);
      if (!problem) ok = c->send_text(t, text, esp_random() | 1u, now_ms());
    }
  } else {
    auto *c = meshmc::client;
    uint16_t index = 0;
    if (!c || !mc_ready()) problem = "MeshCore radio not ready.";
    else if (!mc_target_index(index)) problem = "Contact or channel is no longer listed.";
    else if (strlen(text) > c->text_limit(target.channel)) problem = "Message too long for MeshCore.";
    else ok = c->send_text(target.channel, index, text);
  }
  if (ok) {
    lv_textarea_set_text(composer, "");
    set_text(send_feedback, "Queued for the radio.");
    render_messages();
  } else {
    set_text(send_feedback, problem ? problem : "Could not send. Check the radio.");
  }
}
static void draw_conversation() {
  auto *c = frame(target.title, true);
  messages = lv_obj_create(c);
  lv_obj_remove_style_all(messages);
  lv_obj_set_width(messages, LV_PCT(100));
  lv_obj_set_flex_grow(messages, 1);
  lv_obj_set_flex_flow(messages, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(messages, 4, 0);
  lv_obj_set_scrollbar_mode(messages, LV_SCROLLBAR_MODE_ACTIVE);
  lv_group_remove_obj(messages);
  send_feedback = line(c, target.radio == meshble::MESHTASTIC ? "Enter sends to Meshtastic" : "Enter sends to MeshCore",
                       MUTED, SMALL, CONTENT_W - 10);
  composer = lv_textarea_create(c);
  lv_textarea_set_one_line(composer, true);
  lv_textarea_set_max_length(composer, target.radio == meshble::MESHTASTIC ? meshmt::MAX_TEXT : meshmc::MAX_TEXT);
  lv_textarea_set_placeholder_text(composer, "Message");
  lv_obj_set_width(composer, LV_PCT(100));
  lv_obj_set_style_bg_color(composer, CARD, 0);
  lv_obj_set_style_text_color(composer, TEXT, 0);
  lv_obj_set_style_border_color(composer, CARD_EDGE, 0);
  lv_obj_set_style_border_color(composer, ORANGE, LV_STATE_FOCUSED);
  lv_obj_set_style_outline_width(composer, 0, LV_STATE_FOCUS_KEY);
  lv_obj_set_style_text_font(composer, BODY, 0);
  lv_obj_set_style_pad_ver(composer, 5, 0);
  lv_obj_add_event_cb(composer, send_cb, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(messages, messages_scrolled, LV_EVENT_SCROLL_END, nullptr);
  // Remember where the unread messages start before rendering marks them read.
  collect_conversation();
  first_unread_key = 0;
  conv_unread = 0;
  for (unsigned i = 0; i < conv_count; ++i)
    if (!item_outgoing(conv_items[i]) && !item_read(conv_items[i])) {
      if (!first_unread_key) first_unread_key = conv_items[i].key;
      ++conv_unread;
    }
  conv_fresh = true;
  new_below = 0;
  last_key = 0;
  render_messages();
  focus_first(composer);
}

// Screens are rebuilt outside the input event that requested them, so the
// Screens are rebuilt outside the input event that requested them, so the
// clicked object is never deleted while LVGL is still delivering its event.
static void show_async(void *next) { show_now(Screen((intptr_t)next)); }
static void show(Screen next) { lv_async_call(show_async, (void *)(intptr_t)next); }
static void show_now(Screen next) {
  screen = next;
  drawn_signature = 0;
  switch (next) {
  case HOME: draw_home(); break;
  case RADIOS: draw_radios(); break;
  case RADIO: draw_radio(); break;
  case CHATS: draw_chats(); break;
  case CONTACTS: draw_contacts(); break;
  case CONVERSATION: draw_conversation(); break;
  case GPS: draw_gps(); break;
  }
  refocus_chip = -1;
  last_draw_ms = now_ms();
}

// ---------- periodic work (LVGL task) ----------
static void poll(lv_timer_t *) {
  meshmc::poll();
  meshmt::poll();
  const uint32_t now = now_ms();
  static uint32_t clock_at = 0;
  if (now - clock_at >= 1000) { // GNSS sets the system clock; node ages share it.
    clock_at = now;
    mcxclock::poll(mcxgnss::snapshot(), mcxgnss::configuration());
    mcxnodeage::epoch.store(epoch_now());
  }
  if (now - last_draw_ms < 500) return;
  last_draw_ms = now;
  refresh_top();
  switch (screen) {
  case HOME: refresh_home(); break;
  case GPS:
    if (gps_text) {
      char text[400];
      gps_details(text, sizeof(text));
      set_text(gps_text, text);
    }
    break;
  case RADIO:
    if (radio_signature() != drawn_signature) show_now(RADIO);
    else if (radio_status) {
      char text[200];
      radio_text(text, sizeof(text));
      set_text(radio_status, text);
    }
    break;
  case CONVERSATION:
    if (conversation_signature() != conv_sig) render_messages();
    break;
  default: break; // Lists rebuild when reopened; avoids moving focus under the user.
  }
}
// ---------- trackball: spatial navigation ----------
// Rolling moves focus to the nearest item in that direction: down goes to the
// card below, right to the card beside it. Up/down never leave the current
// column region (rail or content); left from the leftmost content item enters
// the rail at the current section, and right from the rail returns to the item
// that was focused before.
static bool in_rail(lv_obj_t *obj) { return rail_box && obj && lv_obj_get_parent(obj) == rail_box; }
static void center(lv_obj_t *obj, lv_coord_t &x, lv_coord_t &y) {
  lv_area_t a;
  lv_obj_get_coords(obj, &a);
  x = (a.x1 + a.x2) / 2;
  y = (a.y1 + a.y2) / 2;
}
static lv_obj_t *nearest(lv_obj_t *from, int dx, int dy, bool rail) {
  lv_group_t *g = lv_group_get_default();
  lv_coord_t cx = 0, cy = 0;
  if (from) center(from, cx, cy);
  lv_obj_t *best = nullptr;
  int32_t best_score = INT32_MAX;
  for (void *node = _lv_ll_get_head(&g->obj_ll); node; node = _lv_ll_get_next(&g->obj_ll, node)) {
    lv_obj_t *o = *static_cast<lv_obj_t **>(node);
    if (o == from || in_rail(o) != rail || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) continue;
    lv_coord_t ox, oy;
    center(o, ox, oy);
    const int32_t ddx = ox - cx, ddy = oy - cy;
    if (from) {
      if ((dy > 0 && ddy <= 3) || (dy < 0 && ddy >= -3) || (dx > 0 && ddx <= 3) || (dx < 0 && ddx >= -3)) continue;
    }
    const int32_t along = dy ? LV_ABS(ddy) : LV_ABS(ddx), across = dy ? LV_ABS(ddx) : LV_ABS(ddy);
    const int32_t score = along + 2 * across;
    if (score < best_score) { best_score = score; best = o; }
  }
  return best;
}
static void navigate(int dx, int dy) {
  lv_group_t *g = lv_group_get_default();
  lv_obj_t *cur = g ? lv_group_get_focused(g) : nullptr;
  if (!cur) return;
  // Typing a message: up/down scroll the conversation instead of leaving the field.
  if (cur == composer && messages && dy) {
    lv_obj_scroll_by_bounded(messages, 0, dy > 0 ? -36 : 36, LV_ANIM_ON);
    return;
  }
  lv_obj_t *next = nullptr;
  if (in_rail(cur) && dx > 0) {
    next = last_content && lv_obj_is_valid(last_content) ? last_content : nullptr;
    if (!next) next = nearest(cur, 1, 0, false);
  } else {
    next = nearest(cur, dx, dy, in_rail(cur));
    if (!next && dx < 0 && !in_rail(cur)) {
      last_content = cur;
      next = active_rail;
    }
  }
  if (next) lv_group_focus_obj(next);
}
static void trackball(lv_timer_t *) {
  constexpr int STEP = 2; // Pulses per move; the ball is very sensitive.
  const int v = tdeck::ball_vertical.load(), h = tdeck::ball_horizontal.load();
  if (LV_ABS(v) < STEP && LV_ABS(h) < STEP) return;
  // Follow the dominant axis and drop the other one, so a slightly diagonal
  // roll does not also move sideways.
  tdeck::ball_vertical.store(0);
  tdeck::ball_horizontal.store(0);
  if (LV_ABS(v) >= LV_ABS(h)) navigate(0, v > 0 ? 1 : -1);
  else navigate(h > 0 ? 1 : -1, 0);
}

static void init() {
  lv_group_t *group = lv_group_create();
  lv_group_set_default(group);
  lv_group_set_wrap(group, true);
  show_now(HOME);
  lv_timer_create(poll, 50, nullptr);
  lv_timer_create(trackball, 25, nullptr);
}
} // namespace tdui
