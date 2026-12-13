#include "clima_card.h"
#include "clima_logic.h"
#include "esphome/core/hal.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace esphome::clima_card {

using tessera::Font;
namespace ui = tessera::ui;

constexpr uint32_t DEBOUNCE_MS = 600;   // after the last tap on - or +
constexpr uint32_t CONFIRM_MS = 5000;   // how long Home Assistant has to report the target we sent

// Tessera's verified icon set (components/smart_display/tile_icon_names.h & screen_manager/app/tile_icons.py).
constexpr uint32_t ICON_FIRE = 0xF0238;
constexpr uint32_t ICON_SNOWFLAKE = 0xF0717;
constexpr uint32_t ICON_POWER = 0xF0425;
constexpr uint32_t ICON_SLEEP = 0xF04B2;
constexpr uint32_t ICON_FAN = 0xF0210;
constexpr uint32_t ICON_WATER_PERCENT = 0xF058E;
constexpr uint32_t ICON_SUN_SNOWFLAKE = 0xF1A79;
constexpr uint32_t ICON_THERMOSTAT_AUTO = 0xF1B17;
constexpr uint32_t ICON_THERMOMETER = 0xF050F;
constexpr uint32_t ICON_WINDOW_OPEN = 0xF05B1;
constexpr uint32_t ICON_WINDOW_CLOSED = 0xF05AE;
constexpr uint32_t ICON_DOOR_OPEN = 0xF081C;
constexpr uint32_t ICON_DOOR_CLOSED = 0xF081B;
constexpr uint32_t ICON_ALERT_CIRCLE = 0xF05D6;

static uint32_t glyph_code(Glyph glyph) {
  switch (glyph) {
    case Glyph::FIRE: return ICON_FIRE;
    case Glyph::SNOWFLAKE: return ICON_SNOWFLAKE;
    case Glyph::POWER: return ICON_POWER;
    case Glyph::SLEEP: return ICON_SLEEP;
    default: return 0;
  }
}

static uint32_t mode_code(const std::string &mode) {
  switch (mode_icon_of(mode)) {
    case ModeIcon::POWER: return ICON_POWER;
    case ModeIcon::HEAT: return ICON_FIRE;
    case ModeIcon::COOL: return ICON_SNOWFLAKE;
    case ModeIcon::AUTO: return ICON_THERMOSTAT_AUTO;
    case ModeIcon::HEAT_COOL: return ICON_SUN_SNOWFLAKE;
    case ModeIcon::DRY: return ICON_WATER_PERCENT;
    case ModeIcon::FAN: return ICON_FAN;
    default: return ICON_THERMOMETER;
  }
}

static uint32_t contact_code(const ContactReading &contact) {
  switch (contact.state) {
    case ContactState::OPEN: return contact.kind == ContactKind::DOOR ? ICON_DOOR_OPEN : ICON_WINDOW_OPEN;
    case ContactState::CLOSED: return contact.kind == ContactKind::DOOR ? ICON_DOOR_CLOSED : ICON_WINDOW_CLOSED;
    case ContactState::UNKNOWN: return ICON_ALERT_CIRCLE;
    default: return 0;
  }
}

static tessera::Tone contact_tone(ContactState state) {
  switch (state) {
    case ContactState::OPEN: return tessera::Tone::ALERT;
    case ContactState::CLOSED: return tessera::Tone::NORMAL;
    case ContactState::UNKNOWN: return tessera::Tone::NORMAL;
    default: return tessera::Tone::NORMAL;
  }
}

static std::string contact_word(const tessera::Plugin *plugin, ContactState state) {
  switch (state) {
    case ContactState::OPEN: return plugin->text("contact_open");
    case ContactState::CLOSED: return plugin->text("contact_closed");
    case ContactState::UNKNOWN: return plugin->text("contact_unknown");
    default: return "";
  }
}

static std::string mood_word(const tessera::Plugin *plugin, Mood mood) {
  switch (mood) {
    case Mood::HEATING: return plugin->text("heating");
    case Mood::COOLING: return plugin->text("cooling");
    case Mood::OFF: return plugin->text("off");
    case Mood::UNAVAILABLE: return plugin->text("unavailable");
    default: return plugin->text("idle");
  }
}

static std::string mode_text(const tessera::Plugin *plugin, const std::string &mode) {
  if (mode.empty()) return "";
  const std::string key = "m_" + mode;
  const char *word = plugin->text(key.c_str());
  return *word ? word : mode;
}

static tessera::Tone mood_tone(Mood mood) {
  switch (mood) {
    case Mood::HEATING: return tessera::Tone::BUSY;
    case Mood::COOLING: return tessera::Tone::ACCENT;
    default: return tessera::Tone::NORMAL;
  }
}

static char decimal_of(const tessera::Plugin *plugin) {
  const char *separator = plugin->text("decimal");
  return *separator ? *separator : '.';
}

static bool send_temperature_action(const tessera::Text &entity, int value, bool allowed) {
  // Defence in depth at the dispatch site: only a confirmed single-temperature capability may ever
  // produce climate.set_temperature with the single "temperature" field.
  if (!allowed || entity.empty() || value == NO_VALUE) return false;
  JsonDocument fields;
  fields["temperature"] = value / 10.0;
  return tessera::action("climate.set_temperature", roomy::plain(entity), fields);
}

static bool send_mode_action(const tessera::Text &entity, const std::string &mode) {
  if (entity.empty() || mode_icon_of(mode) == ModeIcon::OTHER) return false;
  JsonDocument fields;
  fields["hvac_mode"] = mode;
  return tessera::action("climate.set_hvac_mode", roomy::plain(entity), fields);
}

// ArduinoJson strings can contain embedded NUL. Use the full value for the exact wire-token comparisons.
static std::string json_text(JsonVariantConst field) {
  const auto text = field.as<JsonString>();
  return text.isNull() ? std::string() : std::string(text.c_str(), text.size());
}

// Parsed climate entity + optional door/window contact entity.
struct Reading {
  Range range;
  Mood mood = Mood::UNAVAILABLE;
  int reported = NO_VALUE, current = NO_VALUE;
  tessera::Text state_word;
  tessera::List<tessera::Text> modes;
  ContactReading contact;
  // True only for a Home-Assistant-confirmed single setpoint: supported_features present with
  // TARGET_TEMPERATURE (bit 0), a tenths-exact reported temperature and min/max/step, and a mode
  // that takes one temperature. Never true in heat_cool (dual low/high setpoint, see read()).
  bool single_temp_ok = false;

  static int number(JsonVariantConst v) {
    if (!v.is<float>() && !v.is<int>()) return NO_VALUE;
    const double d = v.as<double>();
    return std::isfinite(d) ? tenths(d) : NO_VALUE;
  }

  std::vector<std::string> plain_modes() const {
    std::vector<std::string> out;
    out.reserve(modes.size());
    for (const tessera::Text &m : modes) out.push_back(roomy::plain(m));
    return out;
  }

  void read(JsonObjectConst data, bool contact_configured) {
    const std::string state = json_text(data["state"]);
    JsonObjectConst a = data["attributes"];
    range = make_range(a["min_temp"] | 7.0, a["max_temp"] | 35.0, a["target_temp_step"] | 0.5);
    reported = number(a["temperature"]);
    current = number(a["current_temperature"]);
    mood = data["wait"].isNull() && mode_icon_of(state) != ModeIcon::OTHER
               ? mood_of(state, json_text(a["hvac_action"])) : Mood::UNAVAILABLE;
    // Fail closed on anything unconfirmed. LIMITATION (explicit): this card has no
    // target_temp_low/target_temp_high (range) control, so in heat_cool -- a dual-setpoint mode --
    // it must never send climate.set_temperature with the single "temperature" field, not even
    // when supported_features=3 advertises TARGET_TEMPERATURE|TARGET_TEMPERATURE_RANGE.
    // Temperature editing likewise requires: supported_features present (unknown is not support)
    // with TARGET_TEMPERATURE (bit 0), and min_temp/max_temp/target_temp_step plus the reported
    // temperature all present and exactly representable in tenths (a 0.25 step is not rounded).
    const auto features = a["supported_features"];
    const bool features_known = features.is<int>() || features.is<unsigned>() || features.is<long>() ||
                                 features.is<unsigned long>() || features.is<long long>() ||
                                 features.is<unsigned long long>();
    const bool attrs_known = number(a["min_temp"]) != NO_VALUE && number(a["max_temp"]) != NO_VALUE &&
                             number(a["target_temp_step"]) != NO_VALUE && is_tenths_exact(a["min_temp"] | 0.0) &&
                             is_tenths_exact(a["max_temp"] | 0.0) && is_tenths_exact(a["target_temp_step"] | 0.0) &&
                             number(a["temperature"]) != NO_VALUE &&
                             (!a["temperature"].is<float>() && !a["temperature"].is<int>() ? false
                                                                                          : is_tenths_exact(a["temperature"].as<double>()));
    single_temp_ok = state != "heat_cool" && features_known && (features.as<unsigned>() & 1u) != 0 && attrs_known &&
                     range.usable && steps(range) >= 1;
    if (!single_temp_ok) reported = NO_VALUE;
    state_word = roomy::text(state);

    std::vector<std::string> raw;
    if (mood != Mood::UNAVAILABLE) {
      for (JsonVariantConst m : a["hvac_modes"].as<JsonArrayConst>()) raw.push_back(json_text(m));
    }
    modes.clear();
    for (const std::string &m : normalize_modes(raw)) modes.push_back(roomy::text(m));

    JsonVariantConst contact_var = data["entities"]["contact"];
    const bool present = !contact_var.isNull() && contact_var.is<JsonObjectConst>();
    JsonObjectConst c = present ? contact_var.as<JsonObjectConst>() : JsonObjectConst();
    contact = parse_contact(contact_configured, present, json_text(c["state"]), json_text(c["wait"]),
                            json_text(c["attributes"]["device_class"]));
  }
};

// ---- The tile: target temperature, current temp + status, optional door/window contact status, and - / mode / + keys.
// A tap outside the keys opens the detail dial card for this exact tile instance. ----
class DialTile : public tessera::Tile {
 public:
  explicit DialTile(ClimaCard *plugin) : plugin_(plugin) {}

  void create(const tessera::TileContext &c) override {
    entity_ = roomy::text(std::string(c.entity ? c.entity : ""));
    tile_name_ = roomy::text(std::string(c.name ? c.name : ""));
    w_ = c.width;
    h_ = c.height;
    tile_ = c.tile;
    columns_ = c.columns;
    layout_mode_ = parse_layout_mode(c.options["layout"] | "climate");
    const char *contact_id = c.options["contact"] | "";
    has_contact_ = contact_id && *contact_id;
    plugin_->remember_tile(tile_, entity_.c_str(), layout_mode_, has_contact_);
    decimal_ = decimal_of(plugin_);

    const int key_h = ui::mm(9), gap = ui::px(4);
    layout_ = layout(w_, h_, c.columns, c.rows, key_h, ui::mm(3) + ui::px(6), true, false);
    const int body_h = ui::line_height(Font::BODY), value_h = ui::line_height(Font::VALUE);
    const int icon_h = ui::line_height(Font::ICON_SMALL);
    const int top_h = has_contact_ ? std::max(body_h, icon_h) : body_h;
    const int info_h = std::max(body_h, icon_h);

    // Wide and one cell high: - and + at the sides, the number and info row between them.
    side_ = side_layout(w_, h_, c.columns, c.rows, ui::mm(12), ui::mm(14), gap);
    if (side_.on) {
      layout_.keys = false;
      layout_.key_h = 0;
    }
    if (layout_.keys && (top_h + value_h + 3 * gap + key_h > h_ || (w_ - gap) / 2 < ui::mm(7))) {
      layout_.keys = false;
      layout_.key_h = 0;
    }
    keys_on_ = layout_.keys || side_.on;

    name_fits_ = has_contact_ || !side_.on || h_ >= top_h + value_h + 2 * gap + info_h;
    top_h_ = name_fits_ ? top_h : 0;
    const int top = top_h_, bottom = layout_.keys ? layout_.keys_y : h_;
    region_x_ = side_.on ? side_.mid_x : 0;
    region_w_ = side_.on ? side_.mid_w : w_;
    show_info_ = bottom - top >= value_h + gap + info_h;
    const int block = value_h + (show_info_ ? gap + info_h : 0);
    const int y0 = top + std::max(0, (bottom - top - block) / 2);
    info_y_ = y0 + value_h + gap;
    info_h_ = info_h;

    name_ = ui::label(c.parent, Font::BODY, theme::MUTED);
    ui::set_text(name_, roomy::plain(tile_name_));
    lv_obj_set_width(name_, region_w_);
    lv_obj_set_pos(name_, region_x_, (top_h - body_h) / 2);
    if (side_.on && !has_contact_) lv_obj_set_style_text_align(name_, LV_TEXT_ALIGN_CENTER, 0);
    if (!name_fits_) lv_obj_add_flag(name_, LV_OBJ_FLAG_HIDDEN);

    contact_icon_ = ui::label(c.parent, Font::ICON_SMALL, theme::MUTED);
    contact_text_ = ui::label(c.parent, Font::BODY, theme::MUTED);
    lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);

    center_ = ui::label(c.parent, Font::VALUE, theme::INK);
    lv_obj_set_width(center_, region_w_);
    lv_obj_set_style_text_align(center_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(center_, region_x_, y0);
    if (show_info_) {
      now_ = ui::label(c.parent, Font::BODY, theme::MUTED);
      glyph_ = ui::label(c.parent, Font::ICON_SMALL, theme::INK);
    }
    if (keys_on_) make_keys(c);
    apply();
  }

  void on_state(JsonObjectConst data) override {
    const tessera::Text previous_mode = reading_.state_word;
    const Range previous_range = reading_.range;
    reading_.read(data, has_contact_);
    const bool available = reading_.mood != Mood::UNAVAILABLE;
    const bool mode_changed = previous_mode != reading_.state_word;
    mode_request_.on_state(available, mode_changed);
    plugin_->note_mode_state(entity_.c_str(), available, mode_changed, roomy::plain(reading_.state_word));
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));
    if (mode_changed || previous_range.lo != reading_.range.lo || previous_range.hi != reading_.range.hi ||
        previous_range.step != reading_.range.step) setpoint_.cancel_edit();
    setpoint_.on_state(available, reading_.reported);
    apply();
  }

  void on_theme() override { apply(); }

  void on_tap() override {
    if (entity_.empty()) return;
    const tessera::Point at = tessera::tap_point();
    if (keys_on_ && reading_.mood != Mood::UNAVAILABLE) {
      for (int i = 0; i < 3; ++i) {
        if (key_shown(i) && at.x >= key_x_[i] && at.x < key_x_[i] + key_w_ && at.y >= key_y_ &&
            at.y < key_y_ + key_h_) {
          press_key(i);
          return;
        }
      }
    }
    if (tile_ < 0) return;
    setpoint_.cancel_edit();
    apply();
    plugin_->remember_tile(tile_, entity_.c_str(), layout_mode_, has_contact_);
    tessera::open_card(plugin_->plugin_id(), "dial", roomy::plain(entity_), tile_);
  }

  // Core delivers a changed tile state before ticking it. Do not send from Plugin::on_interval:
  // that callback also sees tiles on hidden pages whose on_state may not have run yet.
  void on_tick(uint32_t) override {
    const uint32_t now = millis();
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));  // shared across Tile/Card per entity
    int to_send = NO_VALUE;
    bool changed = setpoint_.tick(now, DEBOUNCE_MS, CONFIRM_MS, true, to_send);
    if (to_send != NO_VALUE && (reading_.mood == Mood::UNAVAILABLE || !send_temperature_action(entity_, to_send, reading_.single_temp_ok))) {
      setpoint_.cancel_edit();
      changed = true;
    }
    if (changed) apply();
  }

 private:
  void make_keys(const tessera::TileContext &c) {
    for (int i = 0; i < 3; ++i) {
      keys_[i] = ui::block(c.parent, theme::TRACK);
      key_labels_[i] = ui::label(keys_[i], Font::BODY_LARGE, theme::INK);
      lv_obj_center(key_labels_[i]);
    }
    ui::set_text(key_labels_[0], "-");
    ui::set_text(key_labels_[2], "+");
  }

  bool key_shown(int i) const { return keys_[i] && !lv_obj_has_flag(keys_[i], LV_OBJ_FLAG_HIDDEN); }

  void place_keys() {
    if (side_.on) {
      key_w_ = side_.key_w;
      key_h_ = side_.key_h;
      key_y_ = side_.key_y;
      key_x_[0] = side_.left_x;
      key_x_[2] = side_.right_x;
      lv_obj_add_flag(keys_[1], LV_OBJ_FLAG_HIDDEN);
      for (int i = 0; i < 3; i += 2) {
        lv_obj_remove_flag(keys_[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(keys_[i], key_w_, key_h_);
        lv_obj_set_pos(keys_[i], key_x_[i], key_y_);
      }
      return;
    }
    key_h_ = layout_.key_h;
    key_y_ = layout_.keys_y;
    const int gap = ui::px(4);
    const int count = reading_.modes.size() >= 2 && columns_ >= 2 && (w_ - 2 * gap) / 3 >= ui::mm(7) ? 3 : 2;
    key_w_ = (w_ - gap * (count - 1)) / count;
    int slot = 0;
    for (int i = 0; i < 3; ++i) {
      if (i == 1 && count == 2) {
        lv_obj_add_flag(keys_[i], LV_OBJ_FLAG_HIDDEN);
        continue;
      }
      lv_obj_remove_flag(keys_[i], LV_OBJ_FLAG_HIDDEN);
      key_x_[i] = slot++ * (key_w_ + gap);
      lv_obj_set_size(keys_[i], key_w_, key_h_);
      lv_obj_set_pos(keys_[i], key_x_[i], key_y_);
    }
  }

  void place_top_contact() {
    const uint32_t code = contact_code(reading_.contact);
    contact_in_top_ = false;
    if (!code || !name_fits_) {
      lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      if (name_fits_) {
        lv_obj_set_width(name_, region_w_);
        lv_obj_set_pos(name_, region_x_, 0);
      }
      return;
    }
    const std::string icon = ui::icon(code);
    const std::string word = contact_word(plugin_, reading_.contact.state);
    const tessera::Tone tone = contact_tone(reading_.contact.state);
    const int iw = ui::text_width(icon, Font::ICON_SMALL);
    const int tw = word.empty() ? 0 : ui::text_width(word, Font::BODY);
    const int nw = tile_name_.empty() ? 0 : ui::text_width(roomy::plain(tile_name_), Font::BODY);
    const int gap = ui::px(4);
    const int tgap = ui::px(3);
    // Keep the tile name uncut on tiny 1x1 tiles: if name + contact icon won't fit together on the top row
    // and we have an info row below, move the contact icon to the info row instead of ellipsizing the name.
    if (show_info_ && nw + gap + iw + ui::px(2) > region_w_) {
      lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_set_width(name_, region_w_);
      lv_obj_set_pos(name_, region_x_, (top_h_ - ui::line_height(Font::BODY)) / 2);
      return;
    }
    contact_in_top_ = true;
    const bool show_word = !word.empty() && (nw + gap + iw + tgap + tw + ui::px(2) <= region_w_);
    const int badge_w = iw + (show_word ? tgap + tw + ui::px(2) : 0);
    const int name_w = std::max(1, region_w_ - badge_w - gap);
    const int badge_x = region_x_ + region_w_ - badge_w;
    const int body_h = ui::line_height(Font::BODY);
    const int icon_h = ui::line_height(Font::ICON_SMALL);

    lv_obj_set_width(name_, name_w);
    lv_obj_set_pos(name_, region_x_, (top_h_ - body_h) / 2);

    lv_obj_remove_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
    ui::set_text(contact_icon_, icon);
    ui::set_tone(contact_icon_, tone, theme::MUTED);
    lv_obj_set_width(contact_icon_, std::max(1, iw));
    lv_obj_set_pos(contact_icon_, badge_x, (top_h_ - icon_h) / 2);

    if (show_word) {
      lv_obj_remove_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      ui::set_text(contact_text_, word);
      ui::set_tone(contact_text_, tone, theme::MUTED);
      lv_obj_set_width(contact_text_, tw + ui::px(2));
      lv_obj_set_pos(contact_text_, badge_x + iw + tgap, (top_h_ - body_h) / 2);
    } else {
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void apply() {
    const bool offline = reading_.mood == Mood::UNAVAILABLE;
    const bool has_value = setpoint_.shown != NO_VALUE && !offline;
    ui::set_text(center_, has_value ? format(setpoint_.shown, decimal_) + "\xC2\xB0" : std::string("-"));
    // The coloured ring conveys HVAC activity; use theme ink for text contrast in both looks.
    ui::set_color(center_, offline ? theme::MUTED : theme::INK);
    ui::set_color(name_, theme::MUTED);
    place_top_contact();
    if (show_info_) place_info(offline);
    if (keys_on_) {
      place_keys();
      for (int i = 0; i < 3; ++i) {
        ui::set_fill(keys_[i], tessera::Tone::NORMAL, theme::TRACK);
        ui::set_color(key_labels_[i], offline ? theme::MUTED : theme::INK);
      }
      if (key_shown(1)) {
        const std::string word = mode_text(plugin_, roomy::plain(reading_.state_word));
        const int pad = ui::px(6);
        const int avail = std::max(1, key_w_ - 2 * pad);
        if (!word.empty() && ui::text_width(word, Font::BODY_LARGE) <= avail) {
          ui::set_font(key_labels_[1], Font::BODY_LARGE);
          ui::set_text(key_labels_[1], word);
        } else if (!word.empty() && ui::text_width(word, Font::BODY) <= avail) {
          ui::set_font(key_labels_[1], Font::BODY);
          ui::set_text(key_labels_[1], word);
        } else {
          ui::set_font(key_labels_[1], Font::ICON_SMALL);
          ui::set_text(key_labels_[1], ui::icon(mode_code(roomy::plain(reading_.state_word))));
        }
        lv_obj_set_width(key_labels_[1], LV_SIZE_CONTENT);
        lv_obj_center(key_labels_[1]);
      }
    }
  }

  void place_info(bool offline) {
    std::string now;
    if (!offline && reading_.current != NO_VALUE) {
      now = tessera::fill(plugin_->text("now"), "n", format(reading_.current, decimal_) + "\xC2\xB0");
    }
    if (offline) now = plugin_->text("unavailable");
    const uint32_t code = offline ? ICON_ALERT_CIRCLE : glyph_code(glyph_of(reading_.mood));
    std::string icon = code ? ui::icon(code) : "";
    const uint32_t c_code = !contact_in_top_ ? contact_code(reading_.contact) : 0;
    const std::string c_icon = c_code ? ui::icon(c_code) : "";

    const int gap = ui::px(6);
    int iw = icon.empty() ? 0 : ui::text_width(icon, Font::ICON_SMALL);
    const int ciw = c_icon.empty() ? 0 : ui::text_width(c_icon, Font::ICON_SMALL);
    int nw = now.empty() ? 0 : ui::text_width(now, Font::BODY);
    const int extra = (iw ? iw + (nw ? gap : 0) : 0) + (ciw ? ciw + ((nw || iw) ? gap : 0) : 0);
    // Avoid ellipsizing "Now 19.8°" on narrow 1x1 tiles by stepping down to "19.8°".
    if (!now.empty() && nw + extra + ui::px(2) > region_w_) {
      now = offline ? "" : format(reading_.current, decimal_) + "\xC2\xB0";
      nw = ui::text_width(now, Font::BODY);
      if (nw + extra + ui::px(2) > region_w_) {
        icon.clear();
        iw = 0;
      }
    }

    if (nw + iw + ciw + 2 * gap > region_w_ && ciw) {
      if (iw && nw) { icon.clear(); iw = 0; }
      if (nw + ciw + gap > region_w_) { now.clear(); nw = 0; }
    }
    if (nw + iw + gap > region_w_) { icon.clear(); iw = 0; }
    ui::set_text(now_, now);
    ui::set_text(glyph_, icon);
    ui::set_color(now_, theme::MUTED);
    ui::set_color(glyph_, theme::INK);
    const int g1 = (nw && iw) ? gap : 0;
    const int g2 = ((nw || iw) && ciw) ? gap : 0;
    const int total = nw + g1 + iw + g2 + ciw;
    int x = region_x_ + std::max(0, (region_w_ - total) / 2);
    lv_obj_set_width(now_, std::max(1, std::min(region_w_, nw + ui::px(2))));
    lv_obj_set_pos(now_, x, info_y_ + (info_h_ - ui::line_height(Font::BODY)) / 2);
    x += nw + g1;
    lv_obj_set_width(glyph_, std::max(1, iw));
    lv_obj_set_pos(glyph_, x, info_y_ + (info_h_ - ui::line_height(Font::ICON_SMALL)) / 2);
    x += iw + g2;

    if (!contact_in_top_ && ciw > 0) {
      lv_obj_remove_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      ui::set_text(contact_icon_, c_icon);
      ui::set_tone(contact_icon_, contact_tone(reading_.contact.state), theme::MUTED);
      lv_obj_set_width(contact_icon_, std::max(1, ciw));
      lv_obj_set_pos(contact_icon_, x, info_y_ + (info_h_ - ui::line_height(Font::ICON_SMALL)) / 2);
    }
  }

  void change_mode() {
    if (reading_.mood == Mood::UNAVAILABLE || entity_.empty()) return;
    const std::string next = next_mode(reading_.plain_modes(), roomy::plain(reading_.state_word), true);
    if (next.empty()) return;
    const uint32_t now = millis();
    if (mode_request_.ready(now) && send_mode_action(entity_, next)) {
      mode_request_.sent(now);
      plugin_->note_mode_sent(entity_.c_str(), next);
      setpoint_.set_locked(true);  // queued/drag edits die here; temperature waits for HA's confirmed mode

      apply();
    }
  }

  void bump(int direction) {
    // Ask the shared registry at tap time, not only in on_state: a Tile tapped right after its
    // Card sent a mode action (and closed) may not have seen a state update in between.
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));
    if (setpoint_.locked) return;
    int send_now = NO_VALUE;
    if (!setpoint_.bump(direction, reading_.range, millis(), true, send_now)) return;
    apply();
    if (send_now != NO_VALUE) send_temperature_action(entity_, send_now, reading_.single_temp_ok);
  }

  void press_key(int index) {
    if (index == 1) {
      change_mode();
    } else {
      bump(index == 0 ? -1 : 1);
    }
  }

  ClimaCard *plugin_;
  tessera::Text entity_;
  tessera::Text tile_name_;
  Reading reading_;
  SetpointController setpoint_;
  ModeRequest mode_request_;
  LayoutMode layout_mode_ = LayoutMode::CLIMATE;
  bool has_contact_ = false;
  int w_ = 0, h_ = 0, tile_ = -1, top_h_ = 0;
  int key_w_ = 0, key_h_ = 0, key_y_ = 0;
  int region_x_ = 0, region_w_ = 0, info_y_ = 0, info_h_ = 0;
  int columns_ = 1;
  bool name_fits_ = true, contact_in_top_ = false, show_info_ = false, keys_on_ = false;
  int key_x_[3]{};
  Layout layout_;
  SideLayout side_;
  char decimal_ = '.';
  lv_obj_t *name_{}, *center_{}, *now_{}, *glyph_{};
  lv_obj_t *contact_icon_{}, *contact_text_{};
  lv_obj_t *keys_[3]{}, *key_labels_[3]{};
};

// ---- The detail card: draggable dial, -/+ buttons, optional door/window contact status, and selectable
// Climate (direct supported HVAC mode bar) or Heating (single cycling mode pill) controls. ----
class DialCard : public tessera::Card {
 public:
  explicit DialCard(ClimaCard *plugin) : plugin_(plugin) {}

  void open(const tessera::CardContext &c) override {
    entity_ = roomy::text(std::string(c.entity ? c.entity : ""));
    w_ = c.width;
    h_ = c.height;
    TileConfig cfg;
    if (plugin_->config_of(c.tile, entity_.c_str(), cfg)) {
      layout_mode_ = cfg.layout;
      has_contact_ = cfg.has_contact;
    } else {
      layout_mode_ = LayoutMode::CLIMATE;
      has_contact_ = false;
    }
    decimal_ = decimal_of(plugin_);

    const int gap = ui::px(6);
    const int mode_columns_fit = mode_columns(w_, ui::mm(7), ui::px(4));
    const int mode_row_count = std::max(1, mode_rows(layout_mode_ == LayoutMode::HEATING ? 1 : MAX_MODES, mode_columns_fit));
    // Leave space for a possible contact band. On small displays the full-height two-row mode bar
    // otherwise exceeded card_layout's half-height limit and silently disappeared altogether.
    const int contact_reserve = has_contact_ ? std::max(ui::line_height(Font::BODY), ui::line_height(Font::ICON_SMALL)) + gap : 0;
    const int mode_budget = std::max(1, (h_ - contact_reserve) / 2);
    mode_height_ = std::max(1, std::min(ui::mm(8), (mode_budget - (mode_row_count - 1) * ui::px(4)) / mode_row_count));
    const int mode_pref = mode_row_count * mode_height_ + (mode_row_count - 1) * ui::px(4);
    const int step_pref = ui::mm(8);
    const int min_ring = ui::mm(4);
    const int margin = ui::mm(2) + ui::px(4);
    cl_ = card_layout(w_, h_, mode_pref, step_pref, min_ring, margin, gap);
    if (has_contact_) {
      const int badge_h = std::max(ui::line_height(Font::BODY), ui::line_height(Font::ICON_SMALL));
      const int icon_w = ui::text_width(ui::icon(ICON_WINDOW_CLOSED), Font::ICON_SMALL);
      const int right = w_ - dial_right_edge_at(cl_, badge_h);
      if (cl_.y < badge_h + gap && (right < icon_w + gap ||
          (cl_.step_place == StepPlace::FLANKING && cl_.step_y < badge_h + gap))) {
        cl_ = card_layout(w_, h_, mode_pref, step_pref, min_ring, margin, gap, badge_h + gap);
      }
    }

    arc_ = lv_arc_create(c.parent);
    lv_obj_remove_style_all(arc_);
    lv_obj_set_size(arc_, cl_.d, cl_.d);
    lv_obj_set_pos(arc_, cl_.x, cl_.y);
    lv_arc_set_rotation(arc_, 135);
    lv_arc_set_bg_angles(arc_, 0, 270);
    lv_arc_set_range(arc_, 0, 56);
    // Advanced hit test: only the drawn 270-degree ring captures drags; taps inside the center, in the bottom gap
    // (-/+ keys), or below the ring (mode buttons) fall through cleanly to Card::on_tap().
    lv_obj_add_flag(arc_, LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_set_ext_click_area(arc_, ui::px(4));
    for (lv_part_t part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
      lv_obj_set_style_arc_width(arc_, cl_.ring, part);
      lv_obj_set_style_arc_rounded(arc_, true, part);
    }
    lv_obj_set_style_bg_opa(arc_, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(arc_, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(arc_, ui::px(2), LV_PART_KNOB);
    lv_obj_add_event_cb(arc_, &DialCard::arc_event, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(arc_, &DialCard::arc_event, LV_EVENT_RELEASED, this);
    lv_obj_add_event_cb(arc_, &DialCard::arc_event, LV_EVENT_PRESS_LOST, this);

    make_middle(c.parent);
    make_step_keys(c.parent);
    make_contact(c.parent);
    make_mode_controls(c.parent);
    apply();
  }

  void on_state(JsonObjectConst data) override {
    const tessera::Text previous_mode = reading_.state_word;
    const Range previous_range = reading_.range;
    reading_.read(data, has_contact_);
    const bool available = reading_.mood != Mood::UNAVAILABLE;
    const bool mode_changed = previous_mode != reading_.state_word;
    mode_request_.on_state(available, mode_changed);
    plugin_->note_mode_state(entity_.c_str(), available, mode_changed, roomy::plain(reading_.state_word));
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));
    if (mode_changed || previous_range.lo != reading_.range.lo || previous_range.hi != reading_.range.hi ||
        previous_range.step != reading_.range.step) setpoint_.cancel_edit();
    setpoint_.on_state(available, reading_.reported);
    if (!setpoint_.dragging) apply();
    else place_contact();
  }

  // This follows Card::on_state when the tile has a newer payload. Both drag releases and +/- taps use it.
  void on_tick(uint32_t) override {
    const uint32_t now_ms = millis();
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));  // shared across Tile/Card per entity
    int to_send = NO_VALUE;
    bool changed = setpoint_.tick(now_ms, DEBOUNCE_MS, CONFIRM_MS, true, to_send);
    if (to_send != NO_VALUE && (reading_.mood == Mood::UNAVAILABLE || !send_temperature_action(entity_, to_send, reading_.single_temp_ok))) {
      setpoint_.cancel_edit();
      changed = true;
    }
    if (changed && !setpoint_.dragging) apply();
  }

  void on_theme() override { apply(); }

  void on_tap() override {
    if (reading_.mood == Mood::UNAVAILABLE || entity_.empty()) return;
    const tessera::Point at = tessera::tap_point();
    if (at.x < 0 || at.y < 0) return;

    // 1. - / + buttons
    if (cl_.step_place != StepPlace::NONE && at.y >= cl_.step_y && at.y < cl_.step_y + cl_.step_h) {
      if (at.x >= cl_.minus_x && at.x < cl_.minus_x + cl_.step_w) {
        bump(-1);
        return;
      }
      if (at.x >= cl_.plus_x && at.x < cl_.plus_x + cl_.step_w) {
        bump(1);
        return;
      }
    }

    // 2. Mode controls: direct buttons or the single heating key, never an LVGL click callback.
    if (layout_mode_ == LayoutMode::CLIMATE) {
      for (int i = 0; i < mode_btn_count_; ++i) {
        if (!mode_boxes_[i].contains(at.x, at.y)) continue;
        const std::string chosen = select_mode(reading_.plain_modes(), roomy::plain(reading_.state_word),
                                               roomy::plain(reading_.modes[i]), true);
        if (!chosen.empty()) change_mode(chosen);
        return;
      }
    } else if (heat_btn_shown_ && heat_box_.contains(at.x, at.y)) {
      const std::string next = next_mode(reading_.plain_modes(), roomy::plain(reading_.state_word), true);
      if (!next.empty()) change_mode(next);
    }
  }

 private:
  void make_step_keys(lv_obj_t *parent) {
    if (cl_.step_place == StepPlace::NONE) return;
    for (int i = 0; i < 2; ++i) {
      step_keys_[i] = ui::block(parent, theme::TRACK);
      lv_obj_set_style_radius(step_keys_[i], LV_RADIUS_CIRCLE, 0);
      lv_obj_set_size(step_keys_[i], cl_.step_w, cl_.step_h);
      lv_obj_set_pos(step_keys_[i], i == 0 ? cl_.minus_x : cl_.plus_x, cl_.step_y);
      step_labels_[i] = ui::label(step_keys_[i], Font::BODY_LARGE, theme::INK);
      ui::set_text(step_labels_[i], i == 0 ? "-" : "+");
      lv_obj_set_width(step_labels_[i], LV_SIZE_CONTENT);
      lv_obj_center(step_labels_[i]);
    }
  }

  void make_contact(lv_obj_t *parent) {
    contact_icon_ = ui::label(parent, Font::ICON_SMALL, theme::MUTED);
    contact_text_ = ui::label(parent, Font::BODY, theme::MUTED);
    lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
  }

  void make_mode_controls(lv_obj_t *parent) {
    for (int i = 0; i < MAX_MODES; ++i) {
      mode_btns_[i] = ui::block(parent, theme::TRACK);
      mode_icons_[i] = ui::label(mode_btns_[i], Font::ICON_SMALL, theme::INK);
      lv_obj_set_width(mode_icons_[i], LV_SIZE_CONTENT);
      lv_obj_center(mode_icons_[i]);
      lv_obj_add_flag(mode_btns_[i], LV_OBJ_FLAG_HIDDEN);
    }
    heat_btn_ = ui::block(parent, theme::TRACK);
    heat_icon_ = ui::label(heat_btn_, Font::ICON_SMALL, theme::INK);
    heat_label_ = ui::label(heat_btn_, Font::BODY_LARGE, theme::INK);
    unavailable_ = ui::label(parent, Font::BODY, theme::MUTED);
    ui::set_text(unavailable_, plugin_->text("unavailable"));
    lv_obj_set_width(unavailable_, w_);
    lv_obj_set_style_text_align(unavailable_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(unavailable_, 0, h_ - mode_height_ + (mode_height_ - ui::line_height(Font::BODY)) / 2);
    lv_obj_add_flag(unavailable_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(heat_btn_, LV_OBJ_FLAG_HIDDEN);
  }

  void make_middle(lv_obj_t *parent) {
    struct Pass {
      Font face, now_face;
      bool state, now;
    };
    static const Pass passes[] = {
        {Font::DIGITS, Font::BODY_LARGE, true, true},  {Font::VALUE, Font::BODY_LARGE, true, true},
        {Font::VALUE, Font::BODY, true, true},         {Font::VALUE, Font::BODY_LARGE, false, true},
        {Font::VALUE, Font::BODY, false, true},        {Font::VALUE, Font::BODY, false, false},
        {Font::BODY_LARGE, Font::BODY, false, true},   {Font::BODY_LARGE, Font::BODY, false, false},
    };
    const int gap = ui::px(3);
    const int hs = std::max(ui::line_height(Font::BODY), ui::line_height(Font::ICON_SMALL));
    const int inner_top = cl_.y + cl_.ring + ui::px(2);
    const int inner_bot = cl_.inner_bottom;
    const int mid_y = (inner_top + inner_bot) / 2;

    int widest = 0;
    for (const char *key : {"heating", "cooling", "idle", "off", "unavailable"})
      widest = std::max(widest, ui::text_width(plugin_->text(key), Font::BODY));
    widest += ui::px(6) + ui::text_width(ui::icon(ICON_FIRE), Font::ICON_SMALL);
    const std::string sample = tessera::fill(plugin_->text("now"), "n", "88.8\xC2\xB0");

    for (const Pass &pass : passes) {
      const int hd = ui::line_height(pass.face), hn = ui::line_height(pass.now_face);
      const int total = (pass.state ? hs + gap : 0) + hd + (pass.now ? gap + hn : 0);
      int y = mid_y - total / 2;
      bool fits = y >= inner_top && (y + total <= inner_bot);
      if (pass.state) {
        fits = fits && inside(y, hs, widest);
        y += hs + gap;
      }
      fits = fits && inside(y, hd, ui::text_width("88.8\xC2\xB0", pass.face));
      y += hd + gap;
      if (pass.now) {
        fits = fits && inside(y, hn, ui::text_width(sample, pass.now_face));
      }
      if (fits || &pass == &passes[7]) {
        face_ = pass.face;
        now_face_ = pass.now_face;
        show_state_ = pass.state;
        show_now_ = pass.now;
        break;
      }
    }

    const int hd = ui::line_height(face_), hn = ui::line_height(now_face_);
    const int total = (show_state_ ? hs + gap : 0) + hd + (show_now_ ? gap + hn : 0);
    int y = mid_y - total / 2;
    if (show_state_) {
      row_y_ = y;
      row_h_ = hs;
      glyph_ = ui::label(parent, Font::ICON_SMALL, theme::INK);
      state_ = ui::label(parent, Font::BODY, theme::MUTED);
      y += hs + gap;
    }
    center_ = ui::label(parent, face_, theme::INK);
    centre_in_chord(center_, y, hd);
    y += hd + gap;
    if (show_now_) {
      now_ = ui::label(parent, now_face_, theme::MUTED);
      centre_in_chord(now_, y, hn);
    }
  }

  int chord_width(int top, int h) const {
    const int cy = cl_.y + cl_.d / 2;
    const int radius = std::max(1, cl_.d / 2 - cl_.ring - ui::px(3));
    const int far = std::max(std::abs(top - cy), std::abs(top + h - cy));
    if (far >= radius) return 0;
    const int half = static_cast<int>(std::sqrt(static_cast<double>(radius) * radius - static_cast<double>(far) * far));
    return 2 * half;
  }

  bool inside(int top, int h, int width) const {
    if (top + h > cl_.inner_bottom) return false;
    return width <= chord_width(top, h);
  }

  void centre_in_chord(lv_obj_t *label, int y, int h) {
    const int cw = std::max(1, std::min(cl_.d - 2 * cl_.ring, chord_width(y, h)));
    const int cx = cl_.x + cl_.d / 2;
    lv_obj_set_width(label, cw);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(label, cx - cw / 2, y);
  }

  void place_contact() {
    const uint32_t code = contact_code(reading_.contact);
    if (!code) {
      lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      return;
    }
    const std::string icon = ui::icon(code);
    const std::string word = contact_word(plugin_, reading_.contact.state);
    const tessera::Tone tone = contact_tone(reading_.contact.state);
    const int icon_h = ui::line_height(Font::ICON_SMALL);
    const int body_h = ui::line_height(Font::BODY);
    const int row_h = std::max(icon_h, body_h);
    const int iw = ui::text_width(icon, Font::ICON_SMALL);
    const int tw = word.empty() ? 0 : ui::text_width(word, Font::BODY);
    const int tgap = ui::px(4);

    // Tall portrait: plenty of clean room centered above the dial. Otherwise: top-right outside the circular arc.
    const bool above_dial = cl_.y >= row_h + ui::px(4);
    const int avail_w = above_dial ? w_ : std::max(0, w_ - dial_right_edge_at(cl_, row_h) - ui::px(4));
    const bool show_word = !word.empty() && (iw + tgap + tw + ui::px(2) <= avail_w);
    const int total_w = iw + (show_word ? tgap + tw + ui::px(2) : 0);
    if (total_w > w_ ||
        (!above_dial && cl_.step_place == StepPlace::FLANKING && row_h + ui::px(2) > cl_.step_y)) {
      lv_obj_add_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      return;
    }
    const int bx = above_dial ? (w_ - total_w) / 2 : std::max(0, w_ - total_w);
    const int by = above_dial ? std::max(0, (cl_.y - row_h) / 2) : 0;

    lv_obj_remove_flag(contact_icon_, LV_OBJ_FLAG_HIDDEN);
    ui::set_text(contact_icon_, icon);
    ui::set_tone(contact_icon_, tone, theme::MUTED);
    lv_obj_set_width(contact_icon_, std::max(1, iw));
    lv_obj_set_pos(contact_icon_, bx, by + (row_h - icon_h) / 2);

    if (show_word) {
      lv_obj_remove_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
      ui::set_text(contact_text_, word);
      ui::set_tone(contact_text_, tone, theme::MUTED);
      lv_obj_set_width(contact_text_, tw + ui::px(2));
      lv_obj_set_pos(contact_text_, bx + iw + tgap, by + (row_h - body_h) / 2);
    } else {
      lv_obj_add_flag(contact_text_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void place_mode_controls(bool offline) {
    const int n = static_cast<int>(reading_.modes.size());
    const int gap = ui::px(4);
    const int min_btn_w = ui::mm(7);
    mode_btn_count_ = 0;
    heat_btn_shown_ = false;
    lv_obj_add_flag(heat_btn_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(unavailable_, LV_OBJ_FLAG_HIDDEN);
    for (auto *button : mode_btns_) lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
    if (cl_.mode_h <= 0) return;

    if (layout_mode_ == LayoutMode::CLIMATE) {
      if (offline) {
        ui::set_color(unavailable_, theme::MUTED);
        lv_obj_remove_flag(unavailable_, LV_OBJ_FLAG_HIDDEN);
        return;
      }
      mode_btn_count_ = n;
      for (int i = 0; i < n; ++i) {
        const HitBox box = mode_box(i, n, w_, h_, mode_height_, min_btn_w, ui::mm(14), gap);
        mode_boxes_[i] = box;
        const bool active = !offline && roomy::same(reading_.modes[i], reading_.state_word);
        const bool big_icon = box.w >= ui::line_height(Font::ICON) + ui::px(6) &&
                              box.h >= ui::line_height(Font::ICON) + ui::px(6);
        lv_obj_remove_flag(mode_btns_[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(mode_btns_[i], box.w, box.h);
        lv_obj_set_pos(mode_btns_[i], box.x, box.y);
        ui::set_fill(mode_btns_[i], tessera::Tone::NORMAL, active ? theme::ACCENT : theme::TRACK);
        ui::set_font(mode_icons_[i], big_icon ? Font::ICON : Font::ICON_SMALL);
        ui::set_text(mode_icons_[i], ui::icon(mode_code(roomy::plain(reading_.modes[i]))));
        ui::set_color(mode_icons_[i], active ? theme::ON_ACCENT : theme::INK);
        lv_obj_set_width(mode_icons_[i], LV_SIZE_CONTENT);
        lv_obj_center(mode_icons_[i]);
      }
      return;
    }

    // Heating layout: one centered key showing the mode Home Assistant actually reports.
    if (n == 0 && reading_.state_word.empty()) return;
    const std::string cur = roomy::plain(reading_.state_word);
    const std::string mword = offline ? plugin_->text("unavailable") : mode_text(plugin_, cur);
    const std::string full_word =
        !offline && !mword.empty() ? std::string(plugin_->text("mode")) + ": " + mword : mword;
    const std::string icon = ui::icon(offline ? ICON_POWER : mode_code(cur));
    const int iw = ui::text_width(icon, Font::ICON_SMALL);
    const int pad_x = ui::px(12);
    const int igap = ui::px(8);

    std::string chosen_word;
    Font chosen_font = Font::BODY_LARGE;
    int tw = 0;
    const int max_text_w = std::max(0, w_ - 2 * pad_x - iw - igap - ui::px(2));
    if (!full_word.empty() && ui::text_width(full_word, Font::BODY_LARGE) <= max_text_w) {
      chosen_word = full_word;
      chosen_font = Font::BODY_LARGE;
      tw = ui::text_width(chosen_word, chosen_font);
    } else if (!full_word.empty() && ui::text_width(full_word, Font::BODY) <= max_text_w) {
      chosen_word = full_word;
      chosen_font = Font::BODY;
      tw = ui::text_width(chosen_word, chosen_font);
    } else if (!mword.empty() && ui::text_width(mword, Font::BODY_LARGE) <= max_text_w) {
      chosen_word = mword;
      chosen_font = Font::BODY_LARGE;
      tw = ui::text_width(chosen_word, chosen_font);
    } else if (!mword.empty() && ui::text_width(mword, Font::BODY) <= max_text_w) {
      chosen_word = mword;
      chosen_font = Font::BODY;
      tw = ui::text_width(chosen_word, chosen_font);
    }

    const int content_w = iw + (chosen_word.empty() ? 0 : igap + tw + ui::px(2));
    const int min_pill_w = std::min(w_, ui::mm(26));
    const int bw = std::min(w_, std::max(min_pill_w, content_w + 2 * pad_x));
    heat_box_ = {(w_ - bw) / 2, cl_.mode_y, bw, cl_.mode_h};
    heat_btn_shown_ = true;

    lv_obj_remove_flag(heat_btn_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(heat_btn_, heat_box_.w, heat_box_.h);
    lv_obj_set_pos(heat_btn_, heat_box_.x, heat_box_.y);
    ui::set_fill(heat_btn_, tessera::Tone::NORMAL, theme::TRACK);

    const int cx0 = (heat_box_.w - content_w) / 2;
    ui::set_text(heat_icon_, icon);
    ui::set_color(heat_icon_, offline ? theme::MUTED : theme::INK);
    lv_obj_set_width(heat_icon_, std::max(1, iw));
    lv_obj_set_pos(heat_icon_, cx0, (cl_.mode_h - ui::line_height(Font::ICON_SMALL)) / 2);

    if (!chosen_word.empty()) {
      lv_obj_remove_flag(heat_label_, LV_OBJ_FLAG_HIDDEN);
      ui::set_font(heat_label_, chosen_font);
      ui::set_text(heat_label_, chosen_word);
      ui::set_color(heat_label_, offline || n < 2 ? theme::MUTED : theme::INK);
      lv_obj_set_width(heat_label_, tw + ui::px(2));
      lv_obj_set_pos(heat_label_, cx0 + iw + igap, (cl_.mode_h - ui::line_height(chosen_font)) / 2);
    } else {
      lv_obj_add_flag(heat_label_, LV_OBJ_FLAG_HIDDEN);
    }
  }

  void apply() {
    const bool offline = reading_.mood == Mood::UNAVAILABLE;
    const bool has_value = setpoint_.shown != NO_VALUE && !offline;
    ui::set_text(center_, has_value ? format(setpoint_.shown, decimal_) + "\xC2\xB0" : std::string("-"));
    ui::set_color(center_, offline ? theme::MUTED : theme::INK);
    if (now_) {
      ui::set_text(now_, reading_.current != NO_VALUE && !offline
                             ? tessera::fill(plugin_->text("now"), "n", format(reading_.current, decimal_) + "\xC2\xB0")
                             : "");
      ui::set_color(now_, theme::MUTED);
    }
    if (state_) place_state();
    place_contact();

    if (cl_.step_place != StepPlace::NONE) {
      const bool can_step = !offline && setpoint_.shown != NO_VALUE;
      for (int i = 0; i < 2; ++i) {
        ui::set_fill(step_keys_[i], tessera::Tone::NORMAL, theme::TRACK);
        ui::set_color(step_labels_[i], can_step ? theme::INK : theme::MUTED);
      }
    }

    place_mode_controls(offline);

    lv_arc_set_range(arc_, 0, std::max(1, steps(reading_.range)));
    lv_arc_set_value(arc_, has_value ? to_step(setpoint_.shown, reading_.range) : 0);
    const bool quiet = offline || reading_.mood == Mood::OFF;
    lv_obj_set_style_arc_color(arc_, ui::color(theme::TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc_,
                               quiet ? ui::color(theme::TRACK) : ui::tone_color(mood_tone(reading_.mood), theme::MUTED),
                               LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(arc_, quiet ? ui::color(theme::MUTED) : ui::color(theme::INK), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(arc_, offline || !has_value ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_KNOB);
    if (offline || !has_value) {
      lv_obj_add_state(arc_, LV_STATE_DISABLED);
      lv_obj_remove_flag(arc_, LV_OBJ_FLAG_CLICKABLE);
    } else {
      lv_obj_remove_state(arc_, LV_STATE_DISABLED);
      lv_obj_add_flag(arc_, LV_OBJ_FLAG_CLICKABLE);
    }
  }

  void place_state() {
    const std::string word = mood_word(plugin_, reading_.mood);
    const uint32_t code = glyph_code(glyph_of(reading_.mood));
    const std::string icon = code ? ui::icon(code) : "";
    ui::set_text(glyph_, icon);
    ui::set_text(state_, word);
    ui::set_color(glyph_, theme::INK);
    ui::set_color(state_, theme::MUTED);
    const int gap = icon.empty() ? 0 : ui::px(6);
    const int iw = icon.empty() ? 0 : ui::text_width(icon, Font::ICON_SMALL);
    const int tw = ui::text_width(word, Font::BODY);
    const int cx = cl_.x + cl_.d / 2;
    const int x = cx - (iw + gap + tw) / 2;
    lv_obj_set_width(glyph_, std::max(1, iw));
    lv_obj_set_pos(glyph_, x, row_y_ + (row_h_ - ui::line_height(Font::ICON_SMALL)) / 2);
    lv_obj_set_width(state_, tw + ui::px(2));
    lv_obj_set_pos(state_, x + iw + gap, row_y_ + (row_h_ - ui::line_height(Font::BODY)) / 2);
  }

  void bump(int direction) {
    // Ask the shared registry at tap time, not only in on_state: a Tile tapped right after its
    // Card sent a mode action (and closed) may not have seen a state update in between.
    setpoint_.set_locked(plugin_->mode_pending(entity_.c_str()));
    if (setpoint_.locked) return;
    int send_now = NO_VALUE;
    if (!setpoint_.bump(direction, reading_.range, millis(), true, send_now)) return;
    apply();
    if (send_now != NO_VALUE) send_temperature_action(entity_, send_now, reading_.single_temp_ok);
  }

  void change_mode(const std::string &mode) {
    const uint32_t now = millis();
    if (!mode_request_.ready(now) || !send_mode_action(entity_, mode)) return;
    mode_request_.sent(now);
    plugin_->note_mode_sent(entity_.c_str(), mode);
    setpoint_.set_locked(true);  // queued/drag edits die here; temperature waits for HA's confirmed mode

    apply();
  }

  static void arc_event(lv_event_t *e) {
    auto *self = static_cast<DialCard *>(lv_event_get_user_data(e));
    self->setpoint_.set_locked(self->plugin_->mode_pending(self->entity_.c_str()));
    if (self->setpoint_.locked) return;
    if (self->reading_.mood == Mood::UNAVAILABLE) {
      self->setpoint_.cancel_all();
      return;
    }
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
      self->setpoint_.begin_drag(from_step(lv_arc_get_value(self->arc_), self->reading_.range));
      ui::set_text(self->center_, format(self->setpoint_.shown, self->decimal_) + "\xC2\xB0");
    } else if (self->setpoint_.dragging) {
      if (lv_event_get_code(e) == LV_EVENT_RELEASED) self->setpoint_.queue_drag(millis());
      else self->setpoint_.cancel_edit();
      self->apply();
    }
  }

  ClimaCard *plugin_;
  tessera::Text entity_;
  Reading reading_;
  SetpointController setpoint_;
  ModeRequest mode_request_;
  LayoutMode layout_mode_ = LayoutMode::CLIMATE;
  bool has_contact_ = false;
  int w_ = 0, h_ = 0, row_y_ = 0, row_h_ = 0;
  CardLayout cl_;
  Font face_ = Font::VALUE, now_face_ = Font::BODY_LARGE;
  bool show_now_ = false, show_state_ = false;
  char decimal_ = '.';
  lv_obj_t *arc_{}, *center_{}, *now_{}, *state_{}, *glyph_{};
  lv_obj_t *step_keys_[2]{}, *step_labels_[2]{};
  lv_obj_t *contact_icon_{}, *contact_text_{};
  lv_obj_t *mode_btns_[MAX_MODES]{}, *mode_icons_[MAX_MODES]{};
  HitBox mode_boxes_[MAX_MODES]{};
  int mode_height_ = 0, mode_btn_count_ = 0;
  lv_obj_t *heat_btn_{}, *heat_icon_{}, *heat_label_{}, *unavailable_{};
  HitBox heat_box_;
  bool heat_btn_shown_ = false;
};

void ClimaCard::setup() {
  add_tile("dial", [this]() { return new DialTile(this); });
  add_card("dial", [this]() { return new DialCard(this); });
}

void ClimaCard::remember_tile(int tile, const char *entity, LayoutMode layout, bool has_contact) {
  if (tile < 0) return;
  const std::string ent = entity ? entity : "";
  for (TileConfig &cfg : configs_) {
    if (cfg.tile == tile) {
      cfg.entity = roomy::text(ent);
      cfg.layout = layout;
      cfg.has_contact = has_contact;
      return;
    }
  }
  TileConfig cfg;
  cfg.tile = tile;
  cfg.entity = roomy::text(ent);
  cfg.layout = layout;
  cfg.has_contact = has_contact;
  configs_.push_back(std::move(cfg));
}

bool ClimaCard::config_of(int tile, const char *entity, TileConfig &out) const {
  if (tile < 0) return false;
  const std::string ent = entity ? entity : "";
  for (const TileConfig &cfg : configs_) {
    if (cfg.tile == tile && roomy::same(cfg.entity, ent)) {
      out = cfg;
      return true;
    }
  }
  return false;
}

void ClimaCard::note_mode_sent(const char *entity, const std::string &mode) {
  if (!entity || !*entity || mode.empty()) return;
  const std::string ent(entity);
  for (PendingMode &pending : pending_modes_) {
    if (roomy::same(pending.entity, ent)) {
      pending.requested = mode;  // a newer mode action supersedes the unconfirmed one
      return;
    }
  }
  PendingMode pending;
  pending.entity = roomy::text(ent);
  pending.requested = mode;
  pending_modes_.push_back(std::move(pending));
}

bool ClimaCard::mode_pending(const char *entity) const {
  if (!entity || !*entity) return false;
  const std::string ent(entity);
  for (const PendingMode &pending : pending_modes_)
    if (roomy::same(pending.entity, ent)) return true;
  return false;
}

void ClimaCard::note_mode_state(const char *entity, bool available, bool state_changed, const std::string &mode) {
  if (!entity || !*entity) return;
  const std::string ent(entity);
  for (auto it = pending_modes_.begin(); it != pending_modes_.end(); ++it) {
    if (!roomy::same(it->entity, ent)) continue;
    // Only a genuine observed change to exactly the requested mode confirms. A repeated report
    // of the old mode (stale/echo), any other mode, and the passage of time all leave the wait
    // in place; if confirmation never arrives the entity stays temperature-locked (fail closed)
    // until a new mode action supersedes it or the entity drops out and is reported afresh.
    if (!available || (state_changed && it->requested == mode)) pending_modes_.erase(it);
    return;
  }
}

}  // namespace esphome::clima_card
