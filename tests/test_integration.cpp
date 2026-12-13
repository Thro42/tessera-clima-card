// Production integration test: compiles the real components/clima_card/clima_card.cpp verbatim against real
// ArduinoJson + real Tessera roomy.h + minimal LVGL/Tessera test doubles, verifying:
// 1. Debounce cancellation when entity becomes unavailable/unknown before timeout (no delayed action sent)
// 2. Drag cancellation when entity becomes unavailable mid-drag
// 3. Multi-instance tile-to-card isolation (same climate entity with different layout/contact options)
// 4. Contact sensor status contract (on=open, off=closed, unknown/unavailable/missing=unknown, never closed)
// 5. Verbatim official HVAC modes with malformed, unsupported and redundant mode actions rejected
// 6. Only climate.set_temperature and climate.set_hvac_mode are ever dispatched (no history/chart commands)
#include <ArduinoJson.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

// ---- Minimal ESPHome / LVGL / Tessera doubles so production clima_card.cpp compiles unmodified ----
static uint32_t g_now_ms = 1000;
namespace esphome {
inline uint32_t millis() { return g_now_ms; }
namespace setup_priority {
constexpr float LATE = -100.0f;
}
class Component {
 public:
  virtual ~Component() = default;
  virtual void setup() {}
  virtual float get_setup_priority() const { return 0; }
};
}  // namespace esphome
#define ESP_LOGW(tag, ...) ((void)0)
#define ESP_LOGI(tag, ...) ((void)0)

// Minimal LVGL stub capturing geometry, visibility, text, colors, and arc events.
using lv_part_t = uint32_t;
using lv_coord_t = int32_t;
using lv_opa_t = uint8_t;
struct lv_color_t { uint32_t v = 0; };
constexpr lv_part_t LV_PART_MAIN = 0, LV_PART_INDICATOR = 1, LV_PART_KNOB = 2;
constexpr lv_opa_t LV_OPA_COVER = 255, LV_OPA_TRANSP = 0;
constexpr uint32_t LV_OBJ_FLAG_HIDDEN = 1u << 0;
constexpr uint32_t LV_OBJ_FLAG_CLICKABLE = 1u << 1;
constexpr uint32_t LV_OBJ_FLAG_ADV_HITTEST = 1u << 2;
constexpr uint32_t LV_STATE_DISABLED = 1u << 0;
constexpr int LV_RADIUS_CIRCLE = 0x7FFF;
constexpr int LV_SIZE_CONTENT = -1;
constexpr int LV_TEXT_ALIGN_CENTER = 1;
enum lv_event_code_t { LV_EVENT_VALUE_CHANGED = 1, LV_EVENT_RELEASED = 2, LV_EVENT_PRESS_LOST = 3 };

struct lv_obj_t;
struct lv_event_t {
  lv_event_code_t code;
  void *user_data;
  lv_obj_t *target;
};
using lv_event_cb_t = void (*)(lv_event_t *);

struct lv_obj_t {
  lv_obj_t *parent = nullptr;
  std::vector<std::unique_ptr<lv_obj_t>> children;
  int x = 0, y = 0, w = 0, h = 0;
  uint32_t flags = 0, state = 0;
  std::string text;
  int arc_min = 0, arc_max = 100, arc_val = 0;
  bool is_block = false;
  int tone = 0;
  int fill_role = 0;
  std::vector<std::pair<lv_event_code_t, std::pair<lv_event_cb_t, void *>>> cbs;
};

static lv_obj_t *lv_make(lv_obj_t *p) {
  auto o = std::make_unique<lv_obj_t>();
  o->parent = p;
  lv_obj_t *raw = o.get();
  if (p) p->children.push_back(std::move(o));
  return raw;
}
static lv_obj_t *lv_arc_create(lv_obj_t *p) { return lv_make(p); }
static void lv_obj_remove_style_all(lv_obj_t *) {}
static void lv_obj_set_size(lv_obj_t *o, int w, int h) { o->w = w; o->h = h; }
static void lv_obj_set_width(lv_obj_t *o, int w) { o->w = w; }
static void lv_obj_set_pos(lv_obj_t *o, int x, int y) { o->x = x; o->y = y; }
static void lv_obj_center(lv_obj_t *) {}
static void lv_obj_add_flag(lv_obj_t *o, uint32_t f) { o->flags |= f; }
static void lv_obj_remove_flag(lv_obj_t *o, uint32_t f) { o->flags &= ~f; }
static bool lv_obj_has_flag(const lv_obj_t *o, uint32_t f) { return (o->flags & f) != 0; }
static void lv_obj_add_state(lv_obj_t *o, uint32_t s) { o->state |= s; }
static void lv_obj_remove_state(lv_obj_t *o, uint32_t s) { o->state &= ~s; }
static void lv_obj_set_ext_click_area(lv_obj_t *, int) {}
static void lv_obj_set_style_text_align(lv_obj_t *, int, uint32_t) {}
static void lv_obj_set_style_radius(lv_obj_t *, int, uint32_t) {}
static void lv_obj_set_style_arc_width(lv_obj_t *, int, uint32_t) {}
static void lv_obj_set_style_arc_rounded(lv_obj_t *, bool, uint32_t) {}
static void lv_obj_set_style_arc_color(lv_obj_t *, lv_color_t, uint32_t) {}
static void lv_obj_set_style_bg_color(lv_obj_t *, lv_color_t, uint32_t) {}
static void lv_obj_set_style_bg_opa(lv_obj_t *, lv_opa_t, uint32_t) {}
static void lv_obj_set_style_pad_all(lv_obj_t *, int, uint32_t) {}
static void lv_arc_set_rotation(lv_obj_t *, int) {}
static void lv_arc_set_bg_angles(lv_obj_t *, int, int) {}
static void lv_arc_set_range(lv_obj_t *o, int lo, int hi) { o->arc_min = lo; o->arc_max = hi; }
static void lv_arc_set_value(lv_obj_t *o, int v) { o->arc_val = v; }
static int lv_arc_get_value(const lv_obj_t *o) { return o->arc_val; }
static void lv_obj_add_event_cb(lv_obj_t *o, lv_event_cb_t cb, lv_event_code_t code, void *ud) {
  o->cbs.push_back({code, {cb, ud}});
}
static lv_event_code_t lv_event_get_code(lv_event_t *e) { return e->code; }
static void *lv_event_get_user_data(lv_event_t *e) { return e->user_data; }

static void fire_arc(lv_obj_t *arc, lv_event_code_t code, int val) {
  arc->arc_val = val;
  for (auto &entry : arc->cbs) {
    if (entry.first == code) {
      lv_event_t ev{code, entry.second.second, arc};
      entry.second.first(&ev);
    }
  }
}

// Include REAL roomy.h from local Tessera core
#include "roomy.h"

namespace theme {
enum Role : uint8_t { INK, MUTED, TRACK, ACCENT, ON_ACCENT, CARD, PAGE };
}

struct RecordedAction {
  std::string service;
  std::string entity;
  std::string fields_json;
};
struct OpenedCard {
  std::string plugin_id, card_id, entity;
  int tile = -1;
};
static std::vector<RecordedAction> g_actions;
static std::vector<OpenedCard> g_opened;

namespace tessera {
using Text = roomy::Text;
template <class T> using List = roomy::List<T>;
enum class Font : uint8_t { VALUE, HEADLINE, TITLE, BODY_LARGE, BODY, ICON, ICON_SMALL, DIGITS };
enum class Tone : uint8_t { NORMAL, ACCENT, BUSY, ALERT, GOOD };
struct Point { int x = -1, y = -1; };
static Point g_tap{-1, -1};
inline Point tap_point() { return g_tap; }

struct TileContext {
  lv_obj_t *parent;
  int width, height, columns, rows;
  const char *name;
  const char *entity;
  int tile;
  JsonObjectConst options;
};
struct CardContext {
  lv_obj_t *parent;
  int width, height;
  const char *entity;
  int tile;
};

class Tile {
 public:
  virtual ~Tile() = default;
  virtual void create(const TileContext &) = 0;
  virtual void on_state(JsonObjectConst) {}
  virtual void on_tick(uint32_t) {}
  virtual void on_theme() {}
  virtual void on_tap() {}
};

class Card {
 public:
  virtual ~Card() = default;
  virtual void open(const CardContext &) = 0;
  virtual void on_state(JsonObjectConst) {}
  virtual void on_tick(uint32_t) {}
  virtual void on_theme() {}
  virtual void on_tap() {}
  virtual bool on_back() { return false; }
};

class Plugin {
 public:
  virtual ~Plugin() = default;
  virtual void on_interval(uint32_t) {}
  const char *plugin_id() const { return "clima_card"; }
  const char *text(const char *key) const {
    static const std::map<std::string, std::string> k = {
        {"decimal", "."},    {"now", "Now {n}"},    {"heating", "Heating"}, {"cooling", "Cooling"},
        {"idle", "Idle"},    {"off", "Off"},        {"unavailable", "Unavailable"}, {"mode", "Mode"},
        {"m_off", "Off"},    {"m_heat", "Heat"},    {"m_cool", "Cool"},     {"m_auto", "Auto"},
        {"m_heat_cool", "Heat/Cool"}, {"m_dry", "Dry"}, {"m_fan_only", "Fan"},
        {"contact_open", "Open"}, {"contact_closed", "Closed"}, {"contact_unknown", "Unknown"},
    };
    auto it = k.find(key ? key : "");
    return it == k.end() ? "" : it->second.c_str();
  }
  void add_tile(const char *id, std::function<Tile *()> make) { tile_makers[id] = std::move(make); }
  void add_card(const char *id, std::function<Card *()> make, bool = false) { card_makers[id] = std::move(make); }
  std::map<std::string, std::function<Tile *()>> tile_makers;
  std::map<std::string, std::function<Card *()>> card_makers;
};

inline bool action(const char *service, const std::string &entity, JsonVariantConst fields = JsonVariantConst()) {
  std::string out;
  if (!fields.isNull()) serializeJson(fields, out);
  g_actions.push_back({service ? service : "", entity, out});
  return true;
}

inline bool open_card(const char *plugin_id, const char *card, const std::string &entity = "", int tile = -1,
                      const char * = nullptr) {
  g_opened.push_back({plugin_id ? plugin_id : "", card ? card : "", entity, tile});
  return true;
}

inline std::string fill(const char *tpl, const char *name, const std::string &val) {
  std::string s = tpl ? tpl : "";
  std::string tok = std::string("{") + name + "}";
  size_t pos = s.find(tok);
  if (pos != std::string::npos) s.replace(pos, tok.size(), val);
  return s;
}

namespace ui {
inline int mm(double n) { return static_cast<int>(n * 6.7); }
inline int px(int n) { return n; }
inline int line_height(Font f) {
  switch (f) {
    case Font::DIGITS: return 64;
    case Font::VALUE: return 36;
    case Font::BODY_LARGE: return 22;
    case Font::ICON: return 28;
    case Font::ICON_SMALL: return 20;
    default: return 18;
  }
}
inline int text_width(const std::string &s, Font f) {
  if (f == Font::ICON) return 26;
  if (f == Font::ICON_SMALL) return 18;
  if (f == Font::DIGITS) return static_cast<int>(s.size()) * 32;
  if (f == Font::VALUE) return static_cast<int>(s.size()) * 16;
  return static_cast<int>(s.size()) * 9;
}
inline lv_color_t color(theme::Role r) { return {static_cast<uint32_t>(r)}; }
inline lv_color_t tone_color(Tone t, theme::Role r) { return {static_cast<uint32_t>(t) * 100 + static_cast<uint32_t>(r)}; }
inline lv_obj_t *label(lv_obj_t *p, Font f, theme::Role) {
  lv_obj_t *o = lv_make(p);
  o->h = line_height(f);
  return o;
}
inline lv_obj_t *block(lv_obj_t *p, theme::Role r) {
  lv_obj_t *o = lv_make(p);
  o->is_block = true;
  o->fill_role = static_cast<int>(r);
  return o;
}
inline void set_text(lv_obj_t *o, const std::string &t) { o->text = t; }
inline void set_font(lv_obj_t *o, Font f) { o->h = line_height(f); }
inline void set_color(lv_obj_t *, theme::Role) {}
inline void set_tone(lv_obj_t *o, Tone t, theme::Role) { o->tone = static_cast<int>(t); }
inline void set_fill(lv_obj_t *o, Tone, theme::Role r) { o->fill_role = static_cast<int>(r); }
inline std::string icon(uint32_t cp) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "U+%X", cp);
  return buf;
}
}  // namespace ui
}  // namespace tessera

// Include the production source verbatim. The runner supplies placeholder ESPHome forwarding headers for the
// doubles above, leaving the production code and ArduinoJson untouched.
#include "../components/clima_card/clima_card.cpp"

static JsonDocument parse(const char *json) {
  JsonDocument doc;
  auto err = deserializeJson(doc, json);
  assert(!err);
  return doc;
}

static bool has_visible_text(const lv_obj_t *root, const std::string &needle) {
  if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return false;
  if (root->text == needle) return true;
  for (const auto &c : root->children)
    if (has_visible_text(c.get(), needle)) return true;
  return false;
}

static const lv_obj_t *find_visible_block_with_child_text(const lv_obj_t *root, const std::string &needle) {
  if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  for (const auto &c : root->children) {
    if (root->is_block && !lv_obj_has_flag(c.get(), LV_OBJ_FLAG_HIDDEN) && c->text == needle) return root;
    if (const lv_obj_t *found = find_visible_block_with_child_text(c.get(), needle)) return found;
  }
  return nullptr;
}

int main() {
  using namespace esphome::clima_card;
  ClimaCard plugin;
  plugin.setup();
  assert(plugin.tile_makers.count("dial") == 1);
  assert(plugin.card_makers.count("dial") == 1);

  const std::string mode = "heat_cool";

  // ---- Test 1: Multi-instance isolation (3 tiles for SAME climate.living entity, different layout & contact!) ----
  auto opts0 = parse(R"({"layout":"climate","contact":"binary_sensor.win_open"})");
  auto opts1 = parse(R"({"layout":"heating","contact":""})");
  auto opts2 = parse(R"({"layout":"climate","contact":"binary_sensor.win_unknown"})");

  lv_obj_t root0, root1, root2;
  std::unique_ptr<tessera::Tile> t0(plugin.tile_makers["dial"]());
  std::unique_ptr<tessera::Tile> t1(plugin.tile_makers["dial"]());
  std::unique_ptr<tessera::Tile> t2(plugin.tile_makers["dial"]());

  t0->create({&root0, 260, 240, 2, 2, "Living", "climate.living", 0, opts0.as<JsonObjectConst>()});
  t1->create({&root1, 260, 240, 2, 2, "Living", "climate.living", 1, opts1.as<JsonObjectConst>()});
  t2->create({&root2, 260, 240, 2, 2, "Living", "climate.living", 2, opts2.as<JsonObjectConst>()});

  std::string state0_json = R"({"state":"heat","attributes":{"temperature":21.0,"current_temperature":19.5,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_action":"heating","hvac_modes":["off","heat",")" +
                            mode + R"(","cool","fan_onl","fan_only\u0000not_a_mode",42,"this_identifier_exceeds_valid_hvac_enum_lengths"]},"entities":{"contact":{"state":"on","attributes":{"device_class":"window"}}}})";
  std::string state1_json = R"({"state":"heat","attributes":{"temperature":21.0,"current_temperature":19.5,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_action":"heating","hvac_modes":["off","heat",")" +
                            mode + R"("]}})";
  std::string state2_json = R"({"state":"heat","attributes":{"temperature":21.0,"current_temperature":19.5,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_action":"heating","hvac_modes":["off","heat"]},"entities":{"contact":{"state":"unknown","attributes":{"device_class":"window"}}}})";

  auto s0 = parse(state0_json.c_str());
  auto s1 = parse(state1_json.c_str());
  auto s2 = parse(state2_json.c_str());
  t0->on_state(s0.as<JsonObjectConst>());
  t1->on_state(s1.as<JsonObjectConst>());
  t2->on_state(s2.as<JsonObjectConst>());

  // Tile 0 shows OPEN window icon, Tile 1 shows NO contact icon, Tile 2 shows UNKNOWN alert icon (NEVER closed!)
  assert(has_visible_text(&root0, "U+F05B1"));
  assert(!has_visible_text(&root1, "U+F05B1") && !has_visible_text(&root1, "U+F05AE") && !has_visible_text(&root1, "U+F05D6"));
  assert(has_visible_text(&root2, "U+F05D6"));
  assert(!has_visible_text(&root2, "U+F05AE") && !has_visible_text(&root2, "Closed"));

  // ---- Test 2: Critical regression — Tile debounce cancelled when entity becomes unavailable ----
  g_actions.clear();
  const lv_obj_t *plus0 = find_visible_block_with_child_text(&root0, "+");
  assert(plus0 != nullptr);
  g_now_ms = 2000;
  tessera::g_tap = {plus0->x + plus0->w / 2, plus0->y + plus0->h / 2};
  t0->on_tap();
  assert(has_visible_text(&root0, "21.5\xC2\xB0"));
  assert(g_actions.empty());  // debounced, not yet sent

  // Entity goes unavailable at t=2300 (before 600ms debounce expires!)
  g_now_ms = 2300;
  auto s_unavail = parse(R"({"state":"unavailable","attributes":{},"entities":{"contact":{"state":"on","attributes":{"device_class":"window"}}}})");
  t0->on_state(s_unavail.as<JsonObjectConst>());
  assert(has_visible_text(&root0, "-"));

  // Advance past debounce window -> ZERO actions sent!
  g_now_ms = 2800;
  t0->on_tick(0);
  assert(g_actions.empty());

  // Entity recovers to 21.0° -> cancelled edit stays dead!
  g_now_ms = 2900;
  t0->on_state(s0.as<JsonObjectConst>());
  g_now_ms = 3600;
  t0->on_tick(0);
  assert(g_actions.empty());

  // ---- Test 3: Card opened from Tile 0 (Climate layout + OPEN contact) & verbatim long mode selection ----
  g_opened.clear();
  tessera::g_tap = {130, 100};  // center of tile 0 -> open_card
  t0->on_tap();
  assert(g_opened.size() == 1 && g_opened[0].tile == 0 && g_opened[0].entity == "climate.living");

  lv_obj_t card_root0;
  std::unique_ptr<tessera::Card> c0(plugin.card_makers["dial"]());
  c0->open({&card_root0, 456, 404, "climate.living", 0});
  c0->on_state(s0.as<JsonObjectConst>());

  // Contact OPEN shown on card
  assert(has_visible_text(&card_root0, "U+F05B1"));
  assert(has_visible_text(&card_root0, "Open"));
  assert(!has_visible_text(&card_root0, "U+F050F"));  // no button for malformed strings
  assert(!has_visible_text(&card_root0, "U+F0210"));  // no button for truncated or embedded-NUL fan_only
  assert(!has_visible_text(&card_root0, "U+F058E"));  // dry absent from hvac_modes

  // Active mode ("heat") has ACCENT fill; tapping active mode sends NOTHING!
  const lv_obj_t *heat_btn = find_visible_block_with_child_text(&card_root0, "U+F0238");
  assert(heat_btn != nullptr && heat_btn->fill_role == static_cast<int>(theme::ACCENT));
  tessera::g_tap = {heat_btn->x + heat_btn->w / 2, heat_btn->y + heat_btn->h / 2};
  c0->on_tap();
  assert(g_actions.empty());

  // Tap the supported heat_cool button; HA gets the exact full wire token.
  const lv_obj_t *custom_btn = find_visible_block_with_child_text(&card_root0, "U+F1A79");
  assert(custom_btn != nullptr);
  tessera::g_tap = {custom_btn->x + custom_btn->w / 2, custom_btn->y + custom_btn->h / 2};
  c0->on_tap();
  assert(g_actions.size() == 1);
  assert(g_actions[0].service == "climate.set_hvac_mode");
  assert(g_actions[0].entity == "climate.living");
  assert(g_actions[0].fields_json == ("{\"hvac_mode\":\"" + mode + "\"}"));
  c0->on_tap();
  assert(g_actions.size() == 1);  // the same mode was already requested and HA has not answered
  assert(heat_btn->fill_role == static_cast<int>(theme::ACCENT));  // selection is HA state, not the tap

  // Critical regression: Card arc drag interrupted by unavailable -> ZERO temperature action on release!
  g_actions.clear();
  lv_obj_t *arc0 = card_root0.children[0].get();
  assert(lv_obj_has_flag(arc0, LV_OBJ_FLAG_ADV_HITTEST));
  fire_arc(arc0, LV_EVENT_VALUE_CHANGED, 35);
  c0->on_state(s_unavail.as<JsonObjectConst>());
  fire_arc(arc0, LV_EVENT_RELEASED, 35);
  g_now_ms += 700;
  c0->on_tick(0);
  assert(g_actions.empty());

  // A release queued before an unknown state is cancelled too; recover only on a new user gesture.
  c0->on_state(s0.as<JsonObjectConst>());
  fire_arc(arc0, LV_EVENT_VALUE_CHANGED, 35);
  fire_arc(arc0, LV_EVENT_RELEASED, 35);
  auto unknown = parse(R"({"state":"unknown","attributes":{"temperature":21,"hvac_modes":["off","heat"]}})");
  c0->on_state(unknown.as<JsonObjectConst>());
  g_now_ms += 700;
  c0->on_tick(0);
  assert(g_actions.empty());
  c0->on_state(s0.as<JsonObjectConst>());
  fire_arc(arc0, LV_EVENT_VALUE_CHANGED, 35);
  fire_arc(arc0, LV_EVENT_RELEASED, 35);
  g_now_ms += 700;
  c0->on_tick(0);
  assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_temperature");
  auto fields = parse(g_actions[0].fields_json.c_str());
  assert(fields["temperature"].as<double>() == 24.5);
  g_actions.clear();
  c0.reset();

  // Regression: seven-mode reservation on a short CYD-sized card used to exceed half the
  // available height and hide the entire direct mode bar, even when only four modes arrived.
  {
    lv_obj_t compact_root;
    std::unique_ptr<tessera::Card> compact(plugin.card_makers["dial"]());
    compact->open({&compact_root, 304, 178, "climate.living", 0});
    compact->on_state(s0.as<JsonObjectConst>());
    const lv_obj_t *compact_mode = find_visible_block_with_child_text(&compact_root, "U+F1A79");
    assert(compact_mode != nullptr);
    assert(compact_mode->w > 0 && compact_mode->h > 0);
    tessera::g_tap = {compact_mode->x + compact_mode->w / 2, compact_mode->y + compact_mode->h / 2};
    g_actions.clear();
    compact->on_tap();
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode");
    assert(g_actions[0].fields_json == "{\"hvac_mode\":\"heat_cool\"}");
    g_actions.clear();
  }

  // ---- Test 4: Card opened from Tile 1 (Heating layout, NO contact) while Tile 0 & Tile 2 still exist! ----
  lv_obj_t card_root1;
  std::unique_ptr<tessera::Card> c1(plugin.card_makers["dial"]());
  c1->open({&card_root1, 456, 404, "climate.living", 1});
  c1->on_state(s1.as<JsonObjectConst>());
  // Must NOT inherit Tile 0's or Tile 2's contact!
  assert(!has_visible_text(&card_root1, "U+F05B1") && !has_visible_text(&card_root1, "U+F05AE") &&
         !has_visible_text(&card_root1, "U+F05D6"));
  // Heating layout shows single cycling button "Mode: Heat"; tapping sends next verbatim mode (mode)!
  const lv_obj_t *mode_pill = find_visible_block_with_child_text(&card_root1, "Mode: Heat");
  assert(mode_pill != nullptr);
  g_actions.clear();
  tessera::g_tap = {mode_pill->x + mode_pill->w / 2, mode_pill->y + mode_pill->h / 2};
  c1->on_tap();
  assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode");
  assert(g_actions[0].fields_json == ("{\"hvac_mode\":\"" + mode + "\"}"));

  // Single-mode thermostat in Heating layout: tapping mode pill sends ZERO actions!
  g_actions.clear();
  auto s_single = parse(R"({"state":"heat","attributes":{"temperature":22.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["heat"]}})");
  c1->on_state(s_single.as<JsonObjectConst>());
  mode_pill = find_visible_block_with_child_text(&card_root1, "Mode: Heat");
  assert(mode_pill != nullptr);
  tessera::g_tap = {mode_pill->x + mode_pill->w / 2, mode_pill->y + mode_pill->h / 2};
  c1->on_tap();
  assert(g_actions.empty());
  c1.reset();

  // ---- Test 5: Card opened from Tile 2 (unknown contact -> UNKNOWN, never CLOSED; missing contact -> UNKNOWN!) ----
  lv_obj_t card_root2;
  std::unique_ptr<tessera::Card> c2(plugin.card_makers["dial"]());
  c2->open({&card_root2, 456, 404, "climate.living", 2});
  c2->on_state(s2.as<JsonObjectConst>());
  assert(has_visible_text(&card_root2, "U+F05D6") && has_visible_text(&card_root2, "Unknown"));
  assert(!has_visible_text(&card_root2, "U+F05AE") && !has_visible_text(&card_root2, "Closed"));
  // A real closed state may replace unknown, but if that part then disappears it must be unknown again.
  auto closed = parse(R"({"state":"heat","attributes":{"hvac_modes":["off","heat"]},"entities":{"contact":{"state":"off","attributes":{"device_class":"door"}}}})");
  c2->on_state(closed.as<JsonObjectConst>());
  assert(has_visible_text(&card_root2, "U+F081B") && has_visible_text(&card_root2, "Closed"));
  c2->on_state(s1.as<JsonObjectConst>());
  assert(has_visible_text(&card_root2, "U+F05D6") && has_visible_text(&card_root2, "Unknown"));
  assert(!has_visible_text(&card_root2, "Closed"));
  c2.reset();

  // ---- Test 6: fail-closed temperature safety ----
  // 6a. heat_cool with supported_features=3 (TARGET_TEMPERATURE|TARGET_TEMPERATURE_RANGE) and even a
  //     reported single temperature + low/high pair: NEVER a single-"temperature" action, on the
  //     tile or the card, and no fictitious target_temp_low/high range action either (no range UI).
  {
    auto opts_plain = parse(R"({"layout":"climate","contact":""})");
    lv_obj_t dual_root;
    std::unique_ptr<tessera::Tile> tdual(plugin.tile_makers["dial"]());
    tdual->create({&dual_root, 260, 240, 2, 2, "Dual", "climate.dual", 7, opts_plain.as<JsonObjectConst>()});
    auto dual = parse(R"({"state":"heat_cool","attributes":{"temperature":21.0,"target_temp_low":20.0,"target_temp_high":24.0,"current_temperature":19.5,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":3,"hvac_modes":["off","heat","heat_cool"]}})");
    auto single = parse(R"({"state":"heat","attributes":{"temperature":21.0,"current_temperature":19.5,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":3,"hvac_modes":["off","heat","heat_cool"]}})");
    g_actions.clear();
    g_now_ms = 50000;
    tdual->on_state(dual.as<JsonObjectConst>());
    assert(has_visible_text(&dual_root, "-"));  // no single setpoint is offered in heat_cool
    const lv_obj_t *dual_plus = find_visible_block_with_child_text(&dual_root, "+");
    assert(dual_plus != nullptr);
    tessera::g_tap = {dual_plus->x + dual_plus->w / 2, dual_plus->y + dual_plus->h / 2};
    tdual->on_tap();
    g_now_ms += 1000;
    tdual->on_tick(0);
    assert(g_actions.empty());

    lv_obj_t dual_card_root;
    std::unique_ptr<tessera::Card> cdual(plugin.card_makers["dial"]());
    cdual->open({&dual_card_root, 456, 404, "climate.dual", 7});
    cdual->on_state(dual.as<JsonObjectConst>());
    lv_obj_t *dual_arc = dual_card_root.children[0].get();
    fire_arc(dual_arc, LV_EVENT_VALUE_CHANGED, 35);
    fire_arc(dual_arc, LV_EVENT_RELEASED, 35);
    const lv_obj_t *dual_card_plus = find_visible_block_with_child_text(&dual_card_root, "+");
    assert(dual_card_plus != nullptr);
    tessera::g_tap = {dual_card_plus->x + dual_card_plus->w / 2, dual_card_plus->y + dual_card_plus->h / 2};
    cdual->on_tap();
    g_now_ms += 1000;
    cdual->on_tick(0);
    assert(g_actions.empty());  // in particular: no "temperature", no invented "target_temp_low/high"

    // Control: the same entity/features in a single-setpoint mode edits normally (21.0 -> 21.5).
    cdual->on_state(single.as<JsonObjectConst>());
    tessera::g_tap = {dual_card_plus->x + dual_card_plus->w / 2, dual_card_plus->y + dual_card_plus->h / 2};
    cdual->on_tap();
    g_now_ms += 700;
    cdual->on_tick(0);
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_temperature");
    auto f = parse(g_actions[0].fields_json.c_str());
    assert(f["temperature"].as<double>() == 21.5 && f["target_temp_low"].isNull());
    g_actions.clear();
  }

  // 6b. Inexact / unknown / unsupported temperature capability: nothing is sent, ever (tile +/-).
  {
    auto opts_plain = parse(R"({"layout":"climate","contact":""})");
    const char *variants[] = {
        // 0.25 step (used to be rounded to 0.3)
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":16,"max_temp":30,"target_temp_step":0.25,"supported_features":1,"hvac_modes":["off","heat"]}})",
        // minimum that is not on the tenths grid
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":16.25,"max_temp":30,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat"]}})",
        // reported temperature that is not on the tenths grid
        R"({"state":"heat","attributes":{"temperature":21.25,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat"]}})",
        // supported_features unknown (absent)
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"hvac_modes":["off","heat"]}})",
        // supported_features unsupported: none, and range-only
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":0,"hvac_modes":["off","heat"]}})",
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":2,"hvac_modes":["off","heat"]}})",
        // target_temp_step unknown (absent): no assumed 0.5 grid
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"supported_features":1,"hvac_modes":["off","heat"]}})",
        // invalid limits / step: no 7..35 or 0.5 fallback may release temperature actions
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":35,"max_temp":7,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat"]}})",
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":21,"max_temp":21,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat"]}})",
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0,"supported_features":1,"hvac_modes":["off","heat"]}})",
        R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":-0.5,"supported_features":1,"hvac_modes":["off","heat"]}})",
    };
    int tile_no = 20;
    for (const char *json : variants) {
      lv_obj_t root;
      std::unique_ptr<tessera::Tile> t(plugin.tile_makers["dial"]());
      t->create({&root, 260, 240, 2, 2, "Var", "climate.var", tile_no++, opts_plain.as<JsonObjectConst>()});
      auto st = parse(json);
      t->on_state(st.as<JsonObjectConst>());
      assert(has_visible_text(&root, "-"));
      const lv_obj_t *plus = find_visible_block_with_child_text(&root, "+");
      assert(plus != nullptr);
      g_actions.clear();
      tessera::g_tap = {plus->x + plus->w / 2, plus->y + plus->h / 2};
      t->on_tap();
      g_now_ms += 1000;
      t->on_tick(0);
      assert(g_actions.empty());
    }
  }

  // 6c. Tile: a mode action cancels a queued temperature tap, then blocks all temperature input
  //     (including after the 1500 ms mode-retry timeout and a stale old-mode echo) until HA
  //     confirms the new mode. Only then does +/- send again, using the confirmed state.
  {
    auto opts_plain = parse(R"({"layout":"climate","contact":""})");
    lv_obj_t root;
    std::unique_ptr<tessera::Tile> t(plugin.tile_makers["dial"]());
    t->create({&root, 260, 240, 2, 2, "Mode", "climate.modec", 8, opts_plain.as<JsonObjectConst>()});
    auto heat = parse(R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    auto cool = parse(R"({"state":"cool","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    g_actions.clear();
    g_now_ms = 60000;
    t->on_state(heat.as<JsonObjectConst>());
    const lv_obj_t *plus = find_visible_block_with_child_text(&root, "+");
    const lv_obj_t *mode_key = find_visible_block_with_child_text(&root, "Heat");
    assert(plus != nullptr && mode_key != nullptr);
    auto tap = [&](const lv_obj_t *b) {
      tessera::g_tap = {b->x + b->w / 2, b->y + b->h / 2};
      t->on_tap();
    };
    tap(plus);  // queued (debounced) temperature edit ...
    tap(mode_key);  // ... immediately superseded by a mode action: queue must die
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode");
    assert(g_actions[0].fields_json == "{\"hvac_mode\":\"cool\"}");
    g_now_ms += 1000;
    t->on_tick(0);
    assert(g_actions.size() == 1);  // no delayed temperature send
    tap(plus);
    g_now_ms += 1000;
    t->on_tick(0);
    assert(g_actions.size() == 1);  // blocked while unconfirmed
    t->on_state(heat.as<JsonObjectConst>());  // stale echo of the old mode is not a confirmation
    tap(plus);
    g_now_ms += 2000;  // past the mode-retry timeout: still not a confirmation
    t->on_tick(0);
    tap(plus);
    g_now_ms += 1000;
    t->on_tick(0);
    assert(g_actions.size() == 1);
    t->on_state(cool.as<JsonObjectConst>());  // HA confirms the new mode
    tap(plus);
    g_now_ms += 700;
    t->on_tick(0);
    assert(g_actions.size() == 2 && g_actions[1].service == "climate.set_temperature");
    auto f = parse(g_actions[1].fields_json.c_str());
    assert(f["temperature"].as<double>() == 21.5);
    g_actions.clear();
  }

  // 6d. Card: same confirmation gate, and a drag in progress when the mode action is sent is
  //     cancelled (its release sends nothing).
  {
    lv_obj_t root;
    std::unique_ptr<tessera::Card> c(plugin.card_makers["dial"]());
    c->open({&root, 456, 404, "climate.modec", 8});
    auto heat = parse(R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    auto cool = parse(R"({"state":"cool","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    g_actions.clear();
    g_now_ms = 80000;
    c->on_state(heat.as<JsonObjectConst>());
    lv_obj_t *arc = root.children[0].get();
    const lv_obj_t *cool_btn = find_visible_block_with_child_text(&root, "U+F0717");
    const lv_obj_t *plus = find_visible_block_with_child_text(&root, "+");
    assert(cool_btn != nullptr && plus != nullptr);
    fire_arc(arc, LV_EVENT_VALUE_CHANGED, 35);  // drag in progress ...
    tessera::g_tap = {cool_btn->x + cool_btn->w / 2, cool_btn->y + cool_btn->h / 2};
    c->on_tap();  // ... mode action sent mid-drag: drag must be cancelled
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode");
    fire_arc(arc, LV_EVENT_RELEASED, 35);
    g_now_ms += 1000;
    c->on_tick(0);
    assert(g_actions.size() == 1);  // release of the cancelled drag sends nothing
    fire_arc(arc, LV_EVENT_VALUE_CHANGED, 35);  // new drag attempt while unconfirmed: blocked
    fire_arc(arc, LV_EVENT_RELEASED, 35);
    tessera::g_tap = {plus->x + plus->w / 2, plus->y + plus->h / 2};
    c->on_tap();  // +/- while unconfirmed: blocked
    g_now_ms += 2000;
    c->on_tick(0);
    assert(g_actions.size() == 1);
    c->on_state(heat.as<JsonObjectConst>());  // stale old-mode echo: still blocked
    tessera::g_tap = {plus->x + plus->w / 2, plus->y + plus->h / 2};
    c->on_tap();
    g_now_ms += 1000;
    c->on_tick(0);
    assert(g_actions.size() == 1);
    c->on_state(cool.as<JsonObjectConst>());  // HA confirms
    tessera::g_tap = {plus->x + plus->w / 2, plus->y + plus->h / 2};
    c->on_tap();
    g_now_ms += 700;
    c->on_tick(0);
    assert(g_actions.size() == 2 && g_actions[1].service == "climate.set_temperature");
    auto f = parse(g_actions[1].fields_json.c_str());
    assert(f["temperature"].as<double>() == 21.5);
    g_actions.clear();
  }

  // ---- Test 7: shared entity-bound mode pending across views and tiles ----
  // 7a. Mode tap on the Card, Card closed, then +/- on two Tiles of the SAME entity is blocked
  //     (without either tile seeing a state update first), a Tile of ANOTHER entity is unaffected,
  //     stale echoes and pure time never confirm, a fresh mode tap may supersede, and only an
  //     observed change to the requested mode (delivered to any one view) releases the entity.
  {
    auto opts_plain = parse(R"({"layout":"climate","contact":""})");
    auto heat_s = parse(R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    auto cool_s = parse(R"({"state":"cool","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    lv_obj_t root_a, root_b, root_o;
    std::unique_ptr<tessera::Tile> ta(plugin.tile_makers["dial"]());
    std::unique_ptr<tessera::Tile> tb(plugin.tile_makers["dial"]());
    std::unique_ptr<tessera::Tile> to(plugin.tile_makers["dial"]());
    ta->create({&root_a, 260, 240, 2, 2, "A", "climate.shared", 10, opts_plain.as<JsonObjectConst>()});
    tb->create({&root_b, 260, 240, 2, 2, "B", "climate.shared", 11, opts_plain.as<JsonObjectConst>()});
    to->create({&root_o, 260, 240, 2, 2, "O", "climate.other", 12, opts_plain.as<JsonObjectConst>()});
    ta->on_state(heat_s.as<JsonObjectConst>());
    tb->on_state(heat_s.as<JsonObjectConst>());
    to->on_state(heat_s.as<JsonObjectConst>());
    auto plus_of = [](const lv_obj_t &root) { return find_visible_block_with_child_text(&root, "+"); };
    auto tap_tile = [](tessera::Tile *t, const lv_obj_t *b) {
      tessera::g_tap = {b->x + b->w / 2, b->y + b->h / 2};
      t->on_tap();
    };

    lv_obj_t card_root;
    std::unique_ptr<tessera::Card> card(plugin.card_makers["dial"]());
    card->open({&card_root, 456, 404, "climate.shared", 10});
    card->on_state(heat_s.as<JsonObjectConst>());
    g_actions.clear();
    g_now_ms = 100000;
    const lv_obj_t *cool_btn = find_visible_block_with_child_text(&card_root, "U+F0717");
    assert(cool_btn != nullptr);
    tessera::g_tap = {cool_btn->x + cool_btn->w / 2, cool_btn->y + cool_btn->h / 2};
    card->on_tap();
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode" &&
           g_actions[0].entity == "climate.shared");
    card.reset();  // card closed; neither tile has seen any state since the mode tap

    tap_tile(ta.get(), plus_of(root_a));
    tap_tile(tb.get(), plus_of(root_b));
    g_now_ms += 1000;
    ta->on_tick(0);
    tb->on_tick(0);
    assert(g_actions.size() == 1);  // both same-entity tiles blocked via the shared registry

    tap_tile(to.get(), plus_of(root_o));  // different entity: never blocked by climate.shared
    g_now_ms += 700;
    to->on_tick(0);
    assert(g_actions.size() == 2 && g_actions[1].service == "climate.set_temperature" &&
           g_actions[1].entity == "climate.other");

    ta->on_state(heat_s.as<JsonObjectConst>());  // stale echo of the old mode on one tile
    tap_tile(ta.get(), plus_of(root_a));
    g_now_ms += 10000;  // confirmation never arrives: time alone must not release anything
    ta->on_tick(0);
    tap_tile(ta.get(), plus_of(root_a));
    g_now_ms += 1000;
    ta->on_tick(0);
    assert(g_actions.size() == 2);

    // Escape hatch is a mode action, not temperature: Tile B re-taps the mode (supersede).
    const lv_obj_t *mode_b = find_visible_block_with_child_text(&root_b, "Heat");
    assert(mode_b != nullptr);
    tap_tile(tb.get(), mode_b);
    assert(g_actions.size() == 3 && g_actions[2].service == "climate.set_hvac_mode" &&
           g_actions[2].entity == "climate.shared");
    tap_tile(ta.get(), plus_of(root_a));
    g_now_ms += 1000;
    ta->on_tick(0);
    assert(g_actions.size() == 3);  // superseding did not unblock temperature either

    tb->on_state(cool_s.as<JsonObjectConst>());  // HA confirms, observed by Tile B only ...
    tap_tile(ta.get(), plus_of(root_a));         // ... and Tile A may edit again immediately
    g_now_ms += 700;
    ta->on_tick(0);
    assert(g_actions.size() == 4 && g_actions[3].service == "climate.set_temperature" &&
           g_actions[3].entity == "climate.shared");
    auto f7 = parse(g_actions[3].fields_json.c_str());
    assert(f7["temperature"].as<double>() == 21.5);
    g_actions.clear();
  }

  // 7b. Reverse direction: mode tap on a Tile blocks the already-open Card of the same entity
  //     (+/- and arc drag) until the Card itself observes HA reporting the requested mode.
  {
    auto opts_plain = parse(R"({"layout":"climate","contact":""})");
    auto heat_s = parse(R"({"state":"heat","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    auto cool_s = parse(R"({"state":"cool","attributes":{"temperature":21.0,"min_temp":7,"max_temp":35,"target_temp_step":0.5,"supported_features":1,"hvac_modes":["off","heat","cool"]}})");
    lv_obj_t root_t, root_c;
    std::unique_ptr<tessera::Tile> t(plugin.tile_makers["dial"]());
    t->create({&root_t, 260, 240, 2, 2, "T", "climate.shared2", 13, opts_plain.as<JsonObjectConst>()});
    t->on_state(heat_s.as<JsonObjectConst>());
    std::unique_ptr<tessera::Card> c(plugin.card_makers["dial"]());
    c->open({&root_c, 456, 404, "climate.shared2", 13});
    c->on_state(heat_s.as<JsonObjectConst>());
    g_actions.clear();
    g_now_ms = 200000;
    const lv_obj_t *mode_t = find_visible_block_with_child_text(&root_t, "Heat");
    assert(mode_t != nullptr);
    tessera::g_tap = {mode_t->x + mode_t->w / 2, mode_t->y + mode_t->h / 2};
    t->on_tap();
    assert(g_actions.size() == 1 && g_actions[0].service == "climate.set_hvac_mode" &&
           g_actions[0].fields_json == "{\"hvac_mode\":\"cool\"}");
    const lv_obj_t *plus_c = find_visible_block_with_child_text(&root_c, "+");
    assert(plus_c != nullptr);
    tessera::g_tap = {plus_c->x + plus_c->w / 2, plus_c->y + plus_c->h / 2};
    c->on_tap();
    lv_obj_t *arc_c = root_c.children[0].get();
    fire_arc(arc_c, LV_EVENT_VALUE_CHANGED, 35);
    fire_arc(arc_c, LV_EVENT_RELEASED, 35);
    g_now_ms += 1000;
    c->on_tick(0);
    assert(g_actions.size() == 1);  // card +/- and drag blocked by the tile's mode action
    c->on_state(heat_s.as<JsonObjectConst>());  // stale echo does not release the card
    tessera::g_tap = {plus_c->x + plus_c->w / 2, plus_c->y + plus_c->h / 2};
    c->on_tap();
    g_now_ms += 1000;
    c->on_tick(0);
    assert(g_actions.size() == 1);
    c->on_state(cool_s.as<JsonObjectConst>());  // HA confirms to the card
    tessera::g_tap = {plus_c->x + plus_c->w / 2, plus_c->y + plus_c->h / 2};
    c->on_tap();
    g_now_ms += 700;
    c->on_tick(0);
    assert(g_actions.size() == 2 && g_actions[1].service == "climate.set_temperature");
    auto f7 = parse(g_actions[1].fields_json.c_str());
    assert(f7["temperature"].as<double>() == 21.5);
    g_actions.clear();
  }

  std::puts("test_integration: ok");
  return 0;
}
