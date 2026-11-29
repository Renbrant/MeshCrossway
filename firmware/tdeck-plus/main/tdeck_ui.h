#pragma once
// T-Deck Plus UI: card home screen and a left navigation rail, modelled on the
// MeshCrossway Android app and the Waveshare field console, for two independent
// BLE radios (Meshtastic PhoneAPI + MeshCore Companion). Everything here runs on
// the LVGL task, like the protocol polls.
#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "meshcrossway_ble.h"
#include "meshcrossway_home_status.h"
#include "tdeck_board.h"

#ifndef MCX_TDECK_VERSION
#define MCX_TDECK_VERSION "dev"
#endif

namespace tdui {
using meshble::Radio;
enum Screen { HOME, RADIOS, RADIO, CHATS, CONTACTS, CONVERSATION };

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
static lv_obj_t *pin_area = nullptr;
struct HomeCard { lv_obj_t *box = nullptr, *value = nullptr, *detail = nullptr, *dot = nullptr; };
static HomeCard home_cards[6];
static uint32_t drawn_signature = 0, last_draw_ms = 0;

static uint32_t now_ms() { return uint32_t(esp_timer_get_time() / 1000); }
static void show(Screen next);
static void show_now(Screen next);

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

// ---------- network state ----------
static bool ble_off() {
  return meshble::snapshot(meshble::MESHTASTIC).phase == meshble::OFF &&
         meshble::snapshot(meshble::MESHCORE).phase == meshble::OFF;
}
static bool mc_ready() {
  auto *c = meshmc::client;
  return c && c->connected && c->initialized && !c->fault;
}
static uint32_t epoch_now() {
  const time_t t = time(nullptr);
  return t > 1600000000 ? uint32_t(t) : 0; // No GNSS/clock sync yet: "recent" stays unknown.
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
  show(next);
}
static Screen rail_section(Screen s) {
  return s == RADIO ? RADIOS : s == CONVERSATION ? (target.channel ? CHATS : CONTACTS) : s;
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
  radio_status = messages = composer = send_feedback = pin_area = nullptr;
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
  auto *rail = lv_obj_create(lv_scr_act());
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
enum CardId { MT_RADIO, MC_RADIO, MT_CHATS, MC_CHATS, MT_NODES, MC_NODES };
static void card_cb(lv_event_t *e) {
  const auto id = CardId((intptr_t)lv_event_get_user_data(e));
  const Radio r = (id % 2) == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
  filter = r;
  if (id <= MC_RADIO) {
    radio_screen = r;
    show(RADIO);
  } else show(id <= MC_CHATS ? CHATS : CONTACTS);
}
static void refresh_home() {
  if (!home_cards[0].box) return;
  char value[48], detail[200];
  for (unsigned i = 0; i < 2; ++i) {
    const Radio r = i == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
    const auto s = meshble::snapshot(r);
    const auto n = network(r);
    bool online = false, working = false;
    const char *state = short_state(n, s, r, online, working);
    auto &radio = home_cards[i];
    set_text(radio.value, state);
    set_color(radio.value, online ? TEXT : working ? ORANGE : MUTED);
    lv_obj_set_style_bg_color(radio.dot, online ? GOOD : working ? ORANGE : MUTED, 0);
    lv_obj_set_style_border_color(radio.box, online ? (r == meshble::MESHCORE ? MC_COLOR : MT_COLOR) : CARD_EDGE, 0);
    if (s.active_name[0]) set_text(radio.detail, s.active_name);
    else set_text(radio.detail, s.phase == meshble::OFF ? "Bluetooth is off" : "Select to pair");

    auto &chats = home_cards[2 + i];
    if (n.unread) snprintf(value, sizeof(value), "%u unread", n.unread);
    else snprintf(value, sizeof(value), "%s", n.known ? "No unread" : "--");
    set_text(chats.value, value);
    set_color(chats.value, n.unread ? ORANGE : TEXT);
    latest(r, detail, sizeof(detail));
    set_text(chats.detail, detail[0] ? detail : "No messages yet");

    auto &nodes = home_cards[4 + i];
    if (n.known) snprintf(value, sizeof(value), "%u", n.nodes);
    else snprintf(value, sizeof(value), "--");
    set_text(nodes.value, value);
    if (!n.known) set_text(nodes.detail, "Connect the radio");
    else if (epoch_now()) {
      snprintf(detail, sizeof(detail), "%u heard in 15 min", n.recent);
      set_text(nodes.detail, detail);
    } else set_text(nodes.detail, r == meshble::MESHCORE ? "Saved contacts" : "Saved nodes");
  }
}
static void draw_home() {
  auto *c = frame(nullptr, false);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(c, 6, 0);
  lv_obj_set_style_pad_row(c, 6, 0);
  lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(c, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_ACTIVE);
  static const char *const titles[] = {"MESHTASTIC", "MESHCORE", "MT CHATS", "MC CHATS", "MT NODES", "MC CONTACTS"};
  const lv_coord_t w = (CONTENT_W - 10 - 6) / 2, h = 97;
  for (unsigned i = 0; i < 6; ++i) {
    const Radio r = i % 2 == 0 ? meshble::MESHTASTIC : meshble::MESHCORE;
    auto &card = home_cards[i];
    card.box = tile(c, w, h, CARD_EDGE);
    lv_obj_add_event_cb(card.box, card_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    auto *head = line(card.box, titles[i], r == meshble::MESHCORE ? MC_COLOR : MT_COLOR, SMALL, w - 30);
    lv_obj_set_pos(head, 0, 0);
    auto *arrow = label(card.box, LV_SYMBOL_RIGHT, MUTED, SMALL);
    lv_obj_align(arrow, LV_ALIGN_TOP_RIGHT, 0, 0);
    card.value = line(card.box, "--", TEXT, LARGE, w - 12);
    lv_obj_set_pos(card.value, 0, 20);
    if (i < 2) { // Radio cards: status dot before the device name.
      card.dot = lv_obj_create(card.box); // Status light: green ready, orange working.
      lv_obj_remove_style_all(card.dot);
      lv_obj_set_size(card.dot, 9, 9);
      lv_obj_set_style_radius(card.dot, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_opa(card.dot, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(card.dot, MUTED, 0);
      lv_obj_set_pos(card.dot, 1, 53);
      card.detail = label(card.box, "", MUTED, SMALL);
      lv_obj_set_size(card.detail, w - 26, 2 * lv_font_get_line_height(SMALL));
      lv_label_set_long_mode(card.detail, LV_LABEL_LONG_DOT);
      lv_obj_set_pos(card.detail, 14, 50);
    } else {
      card.detail = label(card.box, "", MUTED, SMALL);
      lv_obj_set_size(card.detail, w - 12, 2 * lv_font_get_line_height(SMALL));
      lv_label_set_long_mode(card.detail, LV_LABEL_LONG_DOT);
      lv_obj_set_pos(card.detail, 0, 50);
    }
  }
  refresh_home();
  focus_first(home_cards[0].box);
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

// ---------- chats / contacts ----------
static void open_mt_channel(lv_event_t *e) {
  const unsigned ch = unsigned((intptr_t)lv_event_get_user_data(e));
  auto *c = meshmt::client;
  if (!c || ch >= meshmt::MAX_CHANNELS) return;
  target = Target{};
  target.radio = meshble::MESHTASTIC;
  target.channel = true;
  target.index = uint16_t(ch);
  target.node = meshmt::BROADCAST;
  snprintf(target.title, sizeof(target.title), "# %s", c->data.channels[ch].name[0] ? c->data.channels[ch].name : "Primary");
  show(CONVERSATION);
}
static void open_mc_channel(lv_event_t *e) {
  const unsigned ch = unsigned((intptr_t)lv_event_get_user_data(e));
  auto *c = meshmc::client;
  if (!c || ch >= c->channel_count) return;
  target = Target{};
  target.radio = meshble::MESHCORE;
  target.channel = true;
  target.index = uint16_t(ch);
  snprintf(target.title, sizeof(target.title), "%s%s", c->channels[ch].name[0] == '#' ? "" : "# ", c->channels[ch].name);
  show(CONVERSATION);
}
static void open_mt_node(lv_event_t *e) {
  const uint32_t num = uint32_t((uintptr_t)lv_event_get_user_data(e));
  auto *c = meshmt::client;
  if (!c) return;
  target = Target{};
  target.radio = meshble::MESHTASTIC;
  target.node = num;
  auto *n = c->node(num);
  if (n && n->name[0]) snprintf(target.title, sizeof(target.title), "%s", n->name);
  else snprintf(target.title, sizeof(target.title), "!%08lx", (unsigned long)num);
  show(CONVERSATION);
}
static void open_mc_contact(lv_event_t *e) {
  const unsigned i = unsigned((intptr_t)lv_event_get_user_data(e));
  auto *c = meshmc::client;
  if (!c || i >= c->contact_count) return;
  target = Target{};
  target.radio = meshble::MESHCORE;
  target.index = uint16_t(i);
  memcpy(target.key, c->contacts[i].key, 6);
  snprintf(target.title, sizeof(target.title), "%s", c->contacts[i].name);
  show(CONVERSATION);
}
// Unread count and newest text for one conversation.
static unsigned mt_thread(uint32_t peer, unsigned ch, bool channel, char *preview, size_t size) {
  unsigned unread = 0;
  uint32_t best = 0;
  preview[0] = 0;
  if (auto *c = meshmt::client)
    for (const auto &m : c->data.messages) {
      if (!m.seq) continue;
      const bool match = channel ? (m.to == meshmt::BROADCAST && m.channel == ch)
                                 : (m.to != meshmt::BROADCAST && (m.from == peer || m.to == peer));
      if (!match) continue;
      if (!m.outgoing && !m.read) ++unread;
      if (m.seq > best) {
        best = m.seq;
        if (m.outgoing) snprintf(preview, size, "You: %s", m.text);
        else snprintf(preview, size, "%s: %s", mt_sender(m.from), m.text);
      }
    }
  return unread;
}
static unsigned mc_thread(bool channel, unsigned slot, const uint8_t *key, char *preview, size_t size) {
  unsigned unread = 0;
  uint32_t best = 0;
  preview[0] = 0;
  if (auto *c = meshmc::client)
    for (const auto &m : c->messages) {
      if (!m.id || m.channel != channel) continue;
      if (channel ? m.slot != slot : memcmp(m.key, key, 6) != 0) continue;
      if (!m.outgoing && !m.read) ++unread;
      if (m.id > best) {
        best = m.id;
        snprintf(preview, size, "%s%s", m.outgoing ? "You: " : "", m.text);
      }
    }
  return unread;
}
static void draw_chats() {
  auto *c = frame(filter == meshble::MESHTASTIC ? "Meshtastic chats"
                  : filter == meshble::MESHCORE ? "MeshCore chats"
                                                : "Chats",
                  false);
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  char title[64], preview[200], badge[12];
  if (auto *mt = meshmt::client; mt && filter != meshble::MESHCORE)
    for (unsigned i = 0; i < meshmt::MAX_CHANNELS; ++i) {
      const auto &ch = mt->data.channels[i];
      if (!ch.loaded || !ch.role) continue;
      const unsigned unread = mt_thread(0, i, true, preview, sizeof(preview));
      snprintf(title, sizeof(title), "# %s", ch.name[0] ? ch.name : "Primary");
      if (unread) snprintf(badge, sizeof(badge), "%u", unread);
      else badge[0] = 0;
      auto *b = row(l, meshble::MESHTASTIC, title, preview[0] ? preview : "No messages yet", badge, TEXT, open_mt_channel,
                    intptr_t(i));
      if (!first) first = b;
    }
  if (auto *mc = meshmc::client; mc && filter != meshble::MESHTASTIC)
    for (unsigned i = 0; i < mc->channel_count && i < meshmc::MAX_CHANNELS; ++i) {
      const auto &ch = mc->channels[i];
      if (!ch.loaded || !ch.name[0]) continue;
      const unsigned unread = mc_thread(true, i, nullptr, preview, sizeof(preview));
      snprintf(title, sizeof(title), "%s%s", ch.name[0] == '#' ? "" : "# ", ch.name);
      if (unread) snprintf(badge, sizeof(badge), "%u", unread);
      else badge[0] = 0;
      auto *b = row(l, meshble::MESHCORE, title, preview[0] ? preview : "No messages yet", badge, TEXT, open_mc_channel,
                    intptr_t(i));
      if (!first) first = b;
    }
  if (!first) empty(l, "No channels yet. Connect a radio under " LV_SYMBOL_BLUETOOTH " Radios.");
  focus_first(first);
}
static void draw_contacts() {
  auto *c = frame(filter == meshble::MESHTASTIC ? "Meshtastic nodes"
                  : filter == meshble::MESHCORE ? "MeshCore contacts"
                                                : "Contacts & nodes",
                  false);
  auto *l = scroller(c);
  lv_obj_t *first = nullptr;
  char title[64], sub[200], badge[12];
  static constexpr unsigned LIMIT = 40;
  if (auto *mt = meshmt::client; mt && filter != meshble::MESHCORE) {
    static uint16_t order[meshmt::MAX_NODES];
    unsigned n = 0;
    for (unsigned i = 0; i < mt->data.node_count && i < meshmt::MAX_NODES; ++i)
      if (mt->data.nodes[i].num && mt->data.nodes[i].num != mt->data.my_num) order[n++] = uint16_t(i);
    std::sort(order, order + n, [mt](uint16_t a, uint16_t b) { return mt->data.nodes[a].last_heard > mt->data.nodes[b].last_heard; });
    for (unsigned k = 0; k < n && k < LIMIT; ++k) {
      const auto &node = mt->data.nodes[order[k]];
      if (node.name[0]) snprintf(title, sizeof(title), "%s", node.name);
      else snprintf(title, sizeof(title), "!%08lx", (unsigned long)node.num);
      const unsigned unread = mt_thread(node.num, 0, false, sub, sizeof(sub));
      if (!sub[0]) snprintf(sub, sizeof(sub), "%s  !%08lx", node.short_name, (unsigned long)node.num);
      if (unread) snprintf(badge, sizeof(badge), "%u", unread);
      else badge[0] = 0;
      auto *b = row(l, meshble::MESHTASTIC, title, sub, badge, TEXT, open_mt_node, intptr_t(node.num));
      if (!first) first = b;
    }
  }
  if (auto *mc = meshmc::client; mc && filter != meshble::MESHTASTIC) {
    static uint16_t order[meshmc::MAX_CONTACTS];
    unsigned n = 0;
    for (unsigned i = 0; i < mc->contact_count && i < meshmc::MAX_CONTACTS; ++i) order[n++] = uint16_t(i);
    std::sort(order, order + n, [mc](uint16_t a, uint16_t b) { return mc->contacts[a].lastmod > mc->contacts[b].lastmod; });
    for (unsigned k = 0; k < n && k < LIMIT; ++k) {
      const auto &contact = mc->contacts[order[k]];
      const char *kind = contact.type == 2 ? "Repeater" : contact.type == 3 ? "Room" : contact.type == 4 ? "Sensor" : "Companion";
      const unsigned unread = mc_thread(false, 0, contact.key, sub, sizeof(sub));
      if (!sub[0]) snprintf(sub, sizeof(sub), "%s", kind);
      if (unread) snprintf(badge, sizeof(badge), "%u", unread);
      else badge[0] = 0;
      auto *b = row(l, meshble::MESHCORE, contact.name[0] ? contact.name : "(unnamed)", sub, badge, TEXT,
                    open_mc_contact, intptr_t(order[k]));
      if (!first) first = b;
    }
  }
  if (!first) empty(l, "No contacts yet. Connect a radio under " LV_SYMBOL_BLUETOOTH " Radios.");
  focus_first(first);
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
static uint32_t conversation_generation() {
  if (target.radio == meshble::MESHTASTIC) return meshmt::client ? meshmt::client->generation : 0;
  return meshmc::client ? meshmc::client->generation : 0;
}
static void render_messages() {
  if (!messages) return;
  lv_obj_clean(messages);
  static constexpr unsigned SHOW = 30;
  unsigned shown = 0;
  const lv_color_t color = target.radio == meshble::MESHCORE ? MC_COLOR : MT_COLOR;
  if (target.radio == meshble::MESHTASTIC) {
    auto *c = meshmt::client;
    if (c) {
      const auto t = c->target(target.node, uint8_t(target.index));
      static uint16_t order[meshmt::MAX_MESSAGES];
      unsigned n = 0;
      for (unsigned i = 0; i < meshmt::MAX_MESSAGES; ++i)
        if (meshmt::message_belongs(c->data.messages[i], t, c->data.my_num)) order[n++] = uint16_t(i);
      std::sort(order, order + n, [c](uint16_t a, uint16_t b) { return c->data.messages[a].seq < c->data.messages[b].seq; });
      for (unsigned k = n > SHOW ? n - SHOW : 0; k < n; ++k) {
        auto &m = c->data.messages[order[k]];
        bubble(m.outgoing ? nullptr : mt_sender(m.from), m.text, m.outgoing ? meshmt::delivery_name(m.delivery) : nullptr,
               m.outgoing, color);
        m.read = true;
        ++shown;
      }
    }
  } else if (auto *c = meshmc::client) {
    uint16_t index = 0;
    if (mc_target_index(index)) {
      static uint16_t order[meshmc::MAX_MESSAGES];
      unsigned n = 0;
      for (unsigned i = 0; i < meshmc::MAX_MESSAGES; ++i) {
        const auto &m = c->messages[i];
        if (!m.id || m.channel != target.channel) continue;
        if (target.channel ? m.slot == index : !memcmp(m.key, target.key, 6)) order[n++] = uint16_t(i);
      }
      std::sort(order, order + n, [c](uint16_t a, uint16_t b) { return c->messages[a].id < c->messages[b].id; });
      for (unsigned k = n > SHOW ? n - SHOW : 0; k < n; ++k) {
        auto &m = c->messages[order[k]];
        // Channel text already carries "name: " from MeshCore.
        bubble(m.outgoing || target.channel ? nullptr : c->contacts[index].name, m.text,
               m.outgoing ? mc_delivery(m.delivery) : nullptr, m.outgoing, color);
        m.read = true;
        ++shown;
      }
    }
  }
  if (!shown) empty(messages, "No messages yet. Type below and press Enter.");
  lv_obj_update_layout(messages);
  lv_obj_scroll_to_y(messages, LV_COORD_MAX, LV_ANIM_OFF);
  drawn_signature = conversation_generation() + 1;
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
  render_messages();
  focus_first(composer);
}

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
  }
  last_draw_ms = now_ms();
}

// ---------- periodic work (LVGL task) ----------
static void poll(lv_timer_t *) {
  meshmc::poll();
  meshmt::poll();
  const uint32_t now = now_ms();
  if (now - last_draw_ms < 500) return;
  last_draw_ms = now;
  refresh_top();
  switch (screen) {
  case HOME: refresh_home(); break;
  case RADIO:
    if (radio_signature() != drawn_signature) show_now(RADIO);
    else if (radio_status) {
      char text[200];
      radio_text(text, sizeof(text));
      set_text(radio_status, text);
    }
    break;
  case CONVERSATION:
    if (conversation_generation() + 1 != drawn_signature) render_messages();
    break;
  default: break; // Lists rebuild when reopened; avoids moving focus under the user.
  }
}

static void init() {
  lv_group_t *group = lv_group_create();
  lv_group_set_default(group);
  lv_group_set_wrap(group, true);
  show_now(HOME);
  lv_timer_create(poll, 50, nullptr);
}
} // namespace tdui
