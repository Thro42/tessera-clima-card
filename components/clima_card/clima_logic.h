#pragma once
// Pure logic for Tessera Clima-Card: zero ESPHome or LVGL dependencies, so host unit tests run directly on a PC.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace esphome::clima_card {

constexpr int NO_VALUE = INT_MIN;

// Tenths of a degree: the arc works on integers and Home Assistant speaks degrees with one decimal place.
struct Range {
  int lo = 70, hi = 350, step = 5;
  // False when lo/hi/step cannot be represented exactly on the tenths grid (e.g. a 0.25 step or a
  // 16.25 minimum). Such a range must never be "approximately" sent: temperature editing is disabled.
  bool usable = true;
};

inline int tenths(double degrees) {
  // Refuse an invalid payload before converting to the LVGL integer representation.
  return std::isfinite(degrees) && std::abs(degrees) <= 10000 ? static_cast<int>(std::lround(degrees * 10.0)) : NO_VALUE;
}

// True only when `degrees` lands exactly on the tenths grid (within float representation noise).
inline bool is_tenths_exact(double degrees) {
  if (!std::isfinite(degrees) || std::abs(degrees) > 10000) return false;
  const double scaled = degrees * 10.0;
  return std::abs(scaled - std::round(scaled)) < 1e-6;
}

// From entity attributes (min_temp, max_temp, target_temp_step). Fail closed: inverted/equal or invalid
// bounds, a non-positive or non-finite step, and any value that is not exactly representable in tenths
// (e.g. a 0.25 step) mark the range unusable. There is deliberately NO fallback to 7..35 / 0.5 that
// would then release temperature actions on invented limits.
inline Range make_range(double lo, double hi, double step) {
  Range r;
  const int low = tenths(lo), high = tenths(hi);
  if (low != NO_VALUE && high != NO_VALUE) {
    r.lo = low;
    r.hi = high;
  }
  const int s = std::isfinite(step) ? tenths(step) : 0;
  r.step = s;
  if (low == NO_VALUE || high == NO_VALUE || high <= low || !std::isfinite(step) || s <= 0 ||
      !is_tenths_exact(lo) || !is_tenths_exact(hi) || !is_tenths_exact(step))
    r.usable = false;
  return r;
}

inline int steps(const Range &r) { return r.usable && r.step > 0 ? (r.hi - r.lo) / r.step : 0; }

inline int to_step(int t, const Range &r) {
  if (!r.usable || r.step <= 0) return 0;
  const int clamped = std::min(std::max(t, r.lo), r.hi);
  return std::min((clamped - r.lo + r.step / 2) / r.step, steps(r));
}

inline int from_step(int n, const Range &r) {
  if (!r.usable || r.step <= 0) return r.lo;
  return r.lo + std::min(std::max(n, 0), steps(r)) * r.step;
}

// "21.5" or "21,5": separator follows the screen language (display only; Home Assistant always receives a number).
inline std::string format(int t, char separator) {
  if (t == NO_VALUE) return "-";
  char buf[24];
  const int a = t < 0 ? -t : t;
  std::snprintf(buf, sizeof buf, "%s%d%c%d", t < 0 ? "-" : "", a / 10, separator, a % 10);
  return buf;
}

// Elapsed time check safe across uint32_t millisecond wrap-around.
inline bool expired(uint32_t now, uint32_t since, uint32_t limit) { return static_cast<uint32_t>(now - since) >= limit; }

enum class Mood : uint8_t { HEATING, COOLING, IDLE, OFF, UNAVAILABLE };

// From HA climate `state` and `hvac_action`. When `hvac_action` is absent, infer from `state`.
inline Mood mood_of(const std::string &state, const std::string &action) {
  if (state.empty() || state == "unavailable" || state == "unknown") return Mood::UNAVAILABLE;
  if (state == "off") return Mood::OFF;
  if (action == "heating" || action == "preheating") return Mood::HEATING;
  if (action == "cooling") return Mood::COOLING;
  if (action.empty()) {
    if (state == "heat") return Mood::HEATING;
    if (state == "cool") return Mood::COOLING;
  }
  return Mood::IDLE;
}

enum class Glyph : uint8_t { FIRE, SNOWFLAKE, POWER, SLEEP, NONE };

inline Glyph glyph_of(Mood mood) {
  switch (mood) {
    case Mood::HEATING: return Glyph::FIRE;
    case Mood::COOLING: return Glyph::SNOWFLAKE;
    case Mood::OFF: return Glyph::POWER;
    case Mood::IDLE: return Glyph::SLEEP;
    default: return Glyph::NONE;
  }
}

enum class ModeIcon : uint8_t { POWER, HEAT, COOL, AUTO, HEAT_COOL, DRY, FAN, OTHER };

inline ModeIcon mode_icon_of(std::string_view mode) {
  if (mode == "off") return ModeIcon::POWER;
  if (mode == "heat") return ModeIcon::HEAT;
  if (mode == "cool") return ModeIcon::COOL;
  if (mode == "auto") return ModeIcon::AUTO;
  if (mode == "heat_cool") return ModeIcon::HEAT_COOL;
  if (mode == "dry") return ModeIcon::DRY;
  if (mode == "fan_only") return ModeIcon::FAN;
  return ModeIcon::OTHER;
}

enum class LayoutMode : uint8_t { CLIMATE, HEATING };

inline LayoutMode parse_layout_mode(std::string_view value) {
  if (value == "heating") return LayoutMode::HEATING;
  return LayoutMode::CLIMATE;
}

// Optional door/window binary_sensor status.
// Contract: on = OPEN, off = CLOSED, unknown/unavailable/missing/wait (when configured) = UNKNOWN, never CLOSED.
enum class ContactState : uint8_t { NONE, OPEN, CLOSED, UNKNOWN };
enum class ContactKind : uint8_t { WINDOW, DOOR };

struct ContactReading {
  ContactState state = ContactState::NONE;
  ContactKind kind = ContactKind::WINDOW;
};

inline ContactReading parse_contact(bool configured, bool present, const std::string &state, const std::string &wait,
                                    const std::string &device_class) {
  ContactReading out;
  if (device_class == "door" || device_class == "garage_door") out.kind = ContactKind::DOOR;
  if (!configured) {
    out.state = ContactState::NONE;
    return out;
  }
  if (!present || !wait.empty()) {
    out.state = ContactState::UNKNOWN;
    return out;
  }
  if (state == "on") {
    out.state = ContactState::OPEN;
  } else if (state == "off") {
    out.state = ContactState::CLOSED;
  } else {
    out.state = ContactState::UNKNOWN;
  }
  return out;
}

// Keep full verbatim HVAC mode strings reported by the device in original order, dropping duplicates and anything outside the Home Assistant HVACMode enum. Tessera's wire format
// caps each attribute string; accepting only the seven complete tokens prevents dispatch of clipped vendor data.
inline std::vector<std::string> normalize_modes(const std::vector<std::string> &raw) {
  std::vector<std::string> out;
  out.reserve(raw.size());
  for (const std::string &m : raw) {
    if (mode_icon_of(m) == ModeIcon::OTHER) continue;
    if (std::find(out.begin(), out.end(), m) == out.end()) out.push_back(m);
  }
  return out;
}

inline bool is_supported_mode(const std::vector<std::string> &modes, const std::string &mode) {
  return mode_icon_of(mode) != ModeIcon::OTHER && std::find(modes.begin(), modes.end(), mode) != modes.end();
}

// Direct selection (Climate layout): only returns a non-empty verbatim mode when entity is available, the requested
// mode is supported by the device, and it actually differs from the current state.
inline std::string select_mode(const std::vector<std::string> &modes, const std::string &current,
                               const std::string &requested, bool available) {
  if (!available || requested.empty() || requested == current) return "";
  return is_supported_mode(modes, requested) ? requested : "";
}

// Cycling selection (Heating layout & tile middle key): next verbatim supported mode, or "" when unavailable or < 2 modes.
inline std::string next_mode(const std::vector<std::string> &modes, const std::string &current, bool available = true) {
  if (!available) return "";
  const std::vector<std::string> unique = normalize_modes(modes);
  if (unique.size() < 2) return "";
  const auto it = std::find(unique.begin(), unique.end(), current);
  const size_t i = it == unique.end() ? 0 : (static_cast<size_t>(it - unique.begin()) + 1) % unique.size();
  return unique[i];
}

struct ModeRequest {
  bool waiting = false;
  uint32_t sent_at = 0;

  void on_state(bool available, bool state_changed) {
    if (!available || state_changed) waiting = false;
  }
  // Retry of the mode action itself may be allowed after a timeout (ready()), but temperature
  // interaction stays blocked until Home Assistant actually confirms (or the entity drops out):
  // a timeout is not a confirmation.
  bool awaiting_confirmation() const { return waiting; }
  bool ready(uint32_t now) const { return !waiting || expired(now, sent_at, 1500); }
  void sent(uint32_t now) { waiting = true; sent_at = now; }
};

// Fail-safe setpoint controller shared by both tile and detail card.
// Crucially, transitioning to unavailable/unknown cancels any pending debounced tap, active drag, or confirmation wait,
// guaranteeing that a delayed temperature action is never dispatched after an entity goes unavailable.
struct SetpointController {
  int reported = NO_VALUE;
  int shown = NO_VALUE;
  int pending = NO_VALUE;
  bool available = false;
  bool pending_active = false;
  bool dragging = false;
  bool debounce_on = false;
  bool confirm_on = false;
  // Set while a mode action awaits Home Assistant confirmation: cancels queued/drag edits and
  // blocks every new or delayed temperature send until the confirmed state arrives.
  bool locked = false;
  uint32_t debounce_since = 0;
  uint32_t confirm_since = 0;

  void set_locked(bool lock) {
    locked = lock;
    if (locked) cancel_edit();  // also reverts the display to the last HA-reported value
  }

  void settle() {
    pending_active = false;
    pending = NO_VALUE;
    confirm_on = false;
  }

  void cancel_all() {
    settle();
    debounce_on = false;
    dragging = false;
  }

  void on_state(bool now_available, int now_reported) {
    available = now_available;
    if (!available) {
      reported = NO_VALUE;
      shown = NO_VALUE;
      cancel_all();
      return;
    }
    reported = now_reported;
    // If HA removed the target temperature (e.g. switched off without a setpoint) while a debounced edit was queued,
    // cancel the stale edit instead of sending a blind change later.
    if (reported == NO_VALUE) {
      cancel_all();
      shown = NO_VALUE;
      return;
    }
    if (pending_active && reported == pending) cancel_all();
    if (!dragging && !pending_active) shown = reported;
  }

  // Returns true if UI should repaint; `send_now` is set to the tenths value to dispatch immediately when `!can_debounce`.
  bool bump(int direction, const Range &range, uint32_t now_ms, bool can_debounce, int &send_now) {
    send_now = NO_VALUE;
    if (locked || !available || reported == NO_VALUE || steps(range) < 1) return false;
    const int base = shown != NO_VALUE ? shown : reported;
    if (base == NO_VALUE) return false;
    const int value = from_step(to_step(base, range) + direction, range);
    if (value == shown) return false;
    shown = pending = value;
    pending_active = true;
    if (can_debounce) {
      debounce_on = true;
      debounce_since = now_ms;
      confirm_on = false;
    } else {
      debounce_on = false;
      send_now = prepare_send(shown, now_ms, false);
    }
    return true;
  }

  void begin_drag(int value) {
    if (locked || !available || reported == NO_VALUE || value == NO_VALUE) return;
    if (!dragging) settle();   // an acknowledgement of an older edit must not cancel this gesture
    dragging = true;
    debounce_on = false;
    shown = value;
  }

  int end_drag(uint32_t now_ms, bool can_confirm) {
    if (!dragging) return NO_VALUE;
    dragging = false;
    return prepare_send(shown, now_ms, can_confirm);
  }

  void cancel_edit() {
    cancel_all();
    shown = reported;
  }

  void queue_drag(uint32_t now_ms) {
    if (!dragging) return;
    dragging = false;
    pending = shown;
    pending_active = true;
    confirm_on = false;
    debounce_on = true;
    debounce_since = now_ms;
  }

  // Validate and arm confirmation for sending `value`; returns NO_VALUE when nothing should be sent to HA.
  int prepare_send(int value, uint32_t now_ms, bool can_confirm) {
    if (locked || !available || reported == NO_VALUE || value == NO_VALUE || value == reported) {
      settle();
      shown = available ? reported : NO_VALUE;
      return NO_VALUE;
    }
    pending = value;
    pending_active = true;
    confirm_on = can_confirm;
    confirm_since = now_ms;
    return value;
  }

  // Advance timers; returns true if UI should repaint, and sets `to_send` if a debounced command is ready to dispatch.
  bool tick(uint32_t now_ms, uint32_t debounce_ms, uint32_t confirm_ms, bool can_confirm, int &to_send) {
    to_send = NO_VALUE;
    if (locked) {
      if (debounce_on || confirm_on || pending_active || dragging) {
        cancel_edit();
        return true;
      }
      return false;
    }
    if (!available) {
      if (debounce_on || confirm_on || pending_active || dragging) {
        cancel_all();
        shown = NO_VALUE;
        return true;
      }
      return false;
    }
    bool changed = false;
    if (debounce_on && expired(now_ms, debounce_since, debounce_ms)) {
      debounce_on = false;
      // Hidden tiles do not tick; an edit from a previous page must not send long after the tap.
      to_send = prepare_send(expired(now_ms, debounce_since, 2200) ? NO_VALUE : shown, now_ms, can_confirm);
      if (to_send == NO_VALUE) changed = true;
    }
    if (confirm_on && expired(now_ms, confirm_since, confirm_ms)) {
      settle();
      shown = reported;
      changed = true;
    }
    return changed;
  }
};

// ---- Tile layout geometry ----

struct Layout {
  bool dial = false, keys = false;
  int d = 0, x = 0, y = 0;
  int keys_y = 0, key_h = 0;
};

inline Layout layout(int w, int h, int columns, int rows, int key_h, int margin, bool allow_keys = true, bool arc = true) {
  Layout l;
  l.dial = arc && columns >= 2 && rows >= 2;
  if (l.dial) {
    l.keys = allow_keys && h >= 3 * key_h + 2 * margin;
    l.key_h = l.keys ? key_h : 0;
    l.d = std::max(1, std::min(w - 2 * margin, h - l.key_h - 2 * margin));
    l.x = (w - l.d) / 2;
    l.y = margin;
    l.keys_y = l.keys ? l.y + l.d + margin : 0;
  } else {
    l.keys = (columns >= 2 || rows >= 2) && h >= 2 * key_h;
    l.key_h = l.keys ? key_h : 0;
    l.keys_y = h - l.key_h;
  }
  return l;
}

struct SideLayout {
  bool on = false;
  int key_w = 0, key_h = 0, key_y = 0;
  int left_x = 0, right_x = 0;
  int mid_x = 0, mid_w = 0;
};

inline SideLayout side_layout(int w, int h, int columns, int rows, int key_w, int key_h_max, int gap) {
  SideLayout s;
  if (columns < 2 || rows != 1 || key_w <= 0 || h <= 0) return s;
  if (w < 3 * key_w + 2 * gap) return s;
  s.on = true;
  s.key_w = key_w;
  s.key_h = std::min(key_h_max, h);
  s.key_y = (h - s.key_h) / 2;
  s.left_x = 0;
  s.right_x = w - key_w;
  s.mid_x = key_w + gap;
  s.mid_w = w - 2 * (key_w + gap);
  return s;
}

// ---- Detail card layout geometry ----

inline constexpr int MAX_MODES = 7;

struct HitBox {
  int x = 0, y = 0, w = 0, h = 0;
  bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// A single direct row when it fits; wrap on narrow screens rather than changing single-tap mode selection.
inline int mode_columns(int w, int min_key, int gap) { return (w + gap) / (min_key + gap); }
inline int mode_rows(int n, int cols) { return cols > 0 && n > 0 ? (n + cols - 1) / cols : 0; }

inline HitBox mode_box(int index, int n, int w, int bottom, int height, int min_key, int ideal_key, int gap) {
  const int cols = mode_columns(w, min_key, gap);
  if (cols < 1 || index < 0 || index >= n) return {};
  const int rows = mode_rows(n, cols);
  // Balance the wrapped rows so one supported mode does not sit alone whenever it can be avoided.
  int row = 0;
  const int base = n / rows, extras = n % rows;
  int count = base + (row < extras);
  while (index >= count) {
    index -= count;
    count = base + (++row < extras);
  }
  const int key = std::min(ideal_key, (w - (count - 1) * gap) / count);
  const int bar = count * key + (count - 1) * gap;
  return {(w - bar) / 2 + index * (key + gap),
          bottom - (rows - row) * (height + gap) + gap, key, height};
}

enum class StepPlace : uint8_t { NONE, BOTTOM_GAP, FLANKING, BELOW };

struct CardLayout {
  int d = 1, x = 0, y = 0, ring = 1;       // dial arc square and ring thickness
  int mode_y = 0, mode_h = 0;              // bottom mode bar / heating button zone
  int contact_h = 0;                       // extra status band if the corner beside the ring does not fit
  StepPlace step_place = StepPlace::NONE;
  int step_w = 0, step_h = 0, step_y = 0;
  int minus_x = 0, plus_x = 0;
  int inner_bottom = 0;                    // lowest y allowed for centered dial labels (above bottom-gap -/+ keys)
};

// Computes non-overlapping geometry for the detail card across landscape (CYD 320x240, 10" 1280x800),
// square (Guition 4" 480x480), and portrait (Waveshare 4.3" 480x800) screens.
inline CardLayout card_layout(int w, int h, int mode_h_pref, int step_pref, int min_ring, int margin, int gap, int contact_h = 0) {
  CardLayout c;
  if (w <= 0 || h <= 0) return c;
  // Reserve a comfortable bottom zone for the mode bar / heating button while keeping enough room for the dial.
  c.contact_h = contact_h;
  c.mode_h = mode_h_pref > 0 && mode_h_pref <= (h - contact_h) / 2 ? mode_h_pref : 0;
  c.mode_y = h - c.mode_h;
  const int dial_area_h = std::max(1, c.mode_y - gap - contact_h);
  const int eff_margin = std::min(margin, std::max(2, std::min(w, dial_area_h) / 14));
  c.d = std::max(1, std::min(w - 2 * eff_margin, dial_area_h - 2 * eff_margin));
  c.x = (w - c.d) / 2;
  c.y = contact_h + (dial_area_h - c.d) / 2;
  c.ring = std::max(1, std::min(std::max(min_ring, c.d / 9), std::max(1, c.d / 6)));

  const int step_s = std::max(1, std::min(step_pref, c.d / 3));
  const int inner_d = std::max(0, c.d - 2 * c.ring);
  const int gap_btn = std::max(gap, step_s / 4);
  // Bottom opening of the 270-degree arc (~90 degrees open at bottom): check if two buttons fit cleanly inside the gap
  // while leaving at least 55% of the inner circle height above them for temperature + current/state labels.
  const int bottom_gap_w = static_cast<int>(0.70 * inner_d);
  const int bottom_y = c.y + c.d - step_s;
  const int inner_top = c.y + c.ring;
  const bool fits_bottom_gap =
      step_s >= step_pref && (2 * step_s + gap_btn <= bottom_gap_w) && (bottom_y - gap - inner_top >= inner_d * 55 / 100);

  if (fits_bottom_gap) {
    c.step_place = StepPlace::BOTTOM_GAP;
    c.step_w = step_s;
    c.step_h = step_s;
    c.step_y = bottom_y;
    const int total = 2 * step_s + gap_btn;
    c.minus_x = c.x + (c.d - total) / 2;
    c.plus_x = c.minus_x + step_s + gap_btn;
    c.inner_bottom = c.step_y - gap;
  } else {
    // Landscape / compact screen (e.g. CYD 2.8"): place - and + flanking the dial on the left and right.
    const int flank_s = step_pref;
    const int side_avail = c.x - gap;
    if (side_avail >= flank_s && c.d >= flank_s) {
      c.step_place = StepPlace::FLANKING;
      c.step_w = flank_s;
      c.step_h = flank_s;
      c.step_y = c.y + (c.d - flank_s) / 2;
      const int flank_gap = std::min(gap * 2, std::max(gap, side_avail - flank_s));
      c.minus_x = std::max(0, c.x - flank_gap - flank_s);
      c.plus_x = std::min(w - flank_s, c.x + c.d + flank_gap);
    } else if (w >= 2 * step_pref + gap && dial_area_h >= 3 * step_pref + gap) {
      c.step_place = StepPlace::BELOW;
      c.step_w = c.step_h = step_pref;
      c.d = std::max(1, std::min(w - 2 * eff_margin, dial_area_h - step_pref - gap - 2 * eff_margin));
      c.ring = std::max(1, std::min(std::max(min_ring, c.d / 9), std::max(1, c.d / 6)));
      c.x = (w - c.d) / 2;
      c.y = contact_h + (dial_area_h - step_pref - gap - c.d) / 2;
      c.step_y = c.y + c.d + gap;
      c.minus_x = (w - 2 * step_pref - gap) / 2;
      c.plus_x = c.minus_x + step_pref + gap;
    }
    c.inner_bottom = c.y + c.d - c.ring;
  }
  return c;
}

// Compute horizontal bounds of the circle at vertical position `y_bottom` (used to keep the top-right contact badge
// cleanly outside the circular dial arc).
inline int dial_right_edge_at(const CardLayout &c, int y_bottom) {
  const int cx = c.x + c.d / 2;
  const int cy = c.y + c.d / 2;
  const int r = c.d / 2;
  if (y_bottom <= c.y) return c.x;
  const int dy = std::abs(y_bottom - cy);
  if (dy >= r) return cx;
  const int dx = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(r) * r - static_cast<double>(dy) * dy)));
  return cx + dx;
}

}  // namespace esphome::clima_card
