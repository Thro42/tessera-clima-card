#include "../components/clima_card/clima_logic.h"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using namespace esphome::clima_card;

static void test_tenths_exactness_fail_closed() {
  assert(is_tenths_exact(21.5) && is_tenths_exact(0.5) && is_tenths_exact(16.0));
  assert(!is_tenths_exact(0.25) && !is_tenths_exact(16.25) && !is_tenths_exact(21.05));

  // A 0.25 step used to be lround()ed to 0.3 and sent inaccurately. Now: unusable, no steps.
  const Range quarter = make_range(16, 30, 0.25);
  assert(!quarter.usable && steps(quarter) == 0);
  // A non-tenths minimum must not be shifted to the nearest tenth either.
  const Range shifted_min = make_range(16.25, 30, 0.5);
  assert(!shifted_min.usable && steps(shifted_min) == 0);
  const Range shifted_max = make_range(16, 30.25, 0.5);
  assert(!shifted_max.usable && steps(shifted_max) == 0);
  // Exactly representable steps/limits keep working unchanged.
  const Range tenth = make_range(16, 30, 0.1);
  assert(tenth.usable && tenth.step == 1 && steps(tenth) == 140 && from_step(55, tenth) == 215);
  assert(make_range(7, 35, 0.5).usable && make_range(16, 30, 1).usable);
  // Non-finite / out-of-range inputs are invalid, not defaults.
  assert(!make_range(1.0 / 0.0, 35, 0.5).usable);
  assert(!make_range(7, 35, 1.0 / 0.0).usable);
  assert(!make_range(20000, 30000, 0.5).usable);
}

static void test_mode_confirmation_lock() {
  // ModeRequest: the 1500 ms retry timeout is NOT a confirmation for temperature.
  ModeRequest req;
  req.sent(1000);
  assert(req.awaiting_confirmation());
  assert(!req.ready(2499) && req.ready(2500));          // mode retry allowed after timeout ...
  assert(req.awaiting_confirmation());                   // ... but temperature still blocked
  req.on_state(true, false);                             // HA echoes the old mode: not a confirmation
  assert(req.awaiting_confirmation());
  req.on_state(true, true);                              // HA reports the changed mode: confirmed
  assert(!req.awaiting_confirmation());

  // SetpointController: locking cancels a queued tap and an active drag, blocks new input and
  // delayed sends, and only a later unlock (confirmed state) re-enables editing.
  const Range r = make_range(7, 35, 0.5);
  SetpointController sc;
  sc.on_state(true, 210);
  int send_now = NO_VALUE, to_send = NO_VALUE;
  assert(sc.bump(1, r, 1000, true, send_now) && sc.debounce_on);
  sc.set_locked(true);
  assert(sc.locked && !sc.debounce_on && !sc.pending_active);
  assert(!sc.tick(5000, 600, 5000, true, to_send) && to_send == NO_VALUE);  // no delayed send
  assert(!sc.bump(1, r, 5100, true, send_now) && send_now == NO_VALUE && sc.shown == 210);
  sc.begin_drag(240);
  assert(!sc.dragging && sc.end_drag(5200, true) == NO_VALUE);
  assert(sc.prepare_send(220, 5200, true) == NO_VALUE);
  // Drag that was already in progress when the mode action was sent dies with the lock.
  sc.set_locked(false);
  sc.begin_drag(240);
  assert(sc.dragging);
  sc.set_locked(true);
  assert(!sc.dragging && sc.end_drag(5300, true) == NO_VALUE);
  assert(!sc.tick(9000, 600, 5000, true, to_send) && to_send == NO_VALUE);
  // After HA confirmation (unlock + fresh reported state) editing works again, on the new value.
  sc.set_locked(false);
  sc.on_state(true, 200);
  assert(sc.bump(1, r, 10000, true, send_now) && sc.shown == 205);
  sc.tick(10600, 600, 5000, true, to_send);
  assert(to_send == 205);
}

static void test_range_and_format() {
  Range r = make_range(7, 35, 0.5);
  assert(r.lo == 70 && r.hi == 350 && r.step == 5);
  assert(steps(r) == 56);
  assert(to_step(215, r) == 29);
  assert(from_step(29, r) == 215);
  assert(to_step(0, r) == 0);
  assert(to_step(999, r) == 56);
  assert(to_step(212, r) == 28);
  assert(from_step(-4, r) == 70 && from_step(900, r) == 350);

  Range whole = make_range(16, 30, 1);
  assert(steps(whole) == 14 && from_step(5, whole) == 210);

  // Invalid bounds / step: fail closed, never a 7..35 / 0.5 fallback that would release actions.
  assert(!make_range(7, 35, 0).usable && steps(make_range(7, 35, 0)) == 0);
  assert(!make_range(7, 35, -1).usable && steps(make_range(7, 35, -1)) == 0);
  Range bad = make_range(30, 10, 0.5);
  assert(!bad.usable && steps(bad) == 0);
  assert(!make_range(20, 20, 0.5).usable && steps(make_range(20, 20, 0.5)) == 0);   // min == max
  assert(!make_range(7, 35, -0.5).usable);
  assert(!make_range(7, 7.04, 0.5).usable);                                        // collapses on the grid

  assert(format(215, '.') == "21.5");
  assert(format(215, ',') == "21,5");
  assert(format(-30, '.') == "-3.0");
  assert(format(70, ',') == "7,0");
}

static void test_mood_and_icons() {
  assert(mood_of("heat", "heating") == Mood::HEATING);
  assert(mood_of("heat", "preheating") == Mood::HEATING);
  assert(mood_of("cool", "cooling") == Mood::COOLING);
  assert(mood_of("heat", "idle") == Mood::IDLE);
  assert(mood_of("heat", "") == Mood::HEATING);
  assert(mood_of("cool", "") == Mood::COOLING);
  assert(mood_of("auto", "") == Mood::IDLE);
  assert(mood_of("dry", "drying") == Mood::IDLE);
  assert(mood_of("off", "off") == Mood::OFF);
  assert(mood_of("unavailable", "") == Mood::UNAVAILABLE);
  assert(mood_of("unknown", "") == Mood::UNAVAILABLE);
  assert(mood_of("", "") == Mood::UNAVAILABLE);

  assert(glyph_of(Mood::HEATING) == Glyph::FIRE);
  assert(glyph_of(Mood::COOLING) == Glyph::SNOWFLAKE);
  assert(glyph_of(Mood::OFF) == Glyph::POWER);
  assert(glyph_of(Mood::IDLE) == Glyph::SLEEP);
  assert(glyph_of(Mood::UNAVAILABLE) == Glyph::NONE);

  assert(mode_icon_of("off") == ModeIcon::POWER);
  assert(mode_icon_of("heat") == ModeIcon::HEAT);
  assert(mode_icon_of("cool") == ModeIcon::COOL);
  assert(mode_icon_of("auto") == ModeIcon::AUTO);
  assert(mode_icon_of("heat_cool") == ModeIcon::HEAT_COOL);
  assert(mode_icon_of("dry") == ModeIcon::DRY);
  assert(mode_icon_of("fan_only") == ModeIcon::FAN);
  assert(mode_icon_of("custom_vendor_mode") == ModeIcon::OTHER);

  assert(parse_layout_mode("climate") == LayoutMode::CLIMATE);
  assert(parse_layout_mode("heating") == LayoutMode::HEATING);
  assert(parse_layout_mode("") == LayoutMode::CLIMATE);
}

static void test_contact_contract() {
  // Unconfigured and absent -> NONE
  auto none = parse_contact(false, false, "", "", "");
  assert(none.state == ContactState::NONE);

  // Configured: on -> OPEN, off -> CLOSED
  auto win_open = parse_contact(true, true, "on", "", "window");
  assert(win_open.state == ContactState::OPEN && win_open.kind == ContactKind::WINDOW);

  auto door_closed = parse_contact(true, true, "off", "", "door");
  assert(door_closed.state == ContactState::CLOSED && door_closed.kind == ContactKind::DOOR);

  auto garage_open = parse_contact(true, true, "on", "", "garage_door");
  assert(garage_open.state == ContactState::OPEN && garage_open.kind == ContactKind::DOOR);

  // Unknown / unavailable / empty / missing / wait MUST NEVER become CLOSED!
  assert(parse_contact(true, true, "unknown", "", "window").state == ContactState::UNKNOWN);
  assert(parse_contact(true, true, "unavailable", "", "door").state == ContactState::UNKNOWN);
  assert(parse_contact(true, true, "", "", "window").state == ContactState::UNKNOWN);
  assert(parse_contact(true, false, "", "", "").state == ContactState::UNKNOWN);
  assert(parse_contact(true, true, "off", "too_large", "window").state == ContactState::UNKNOWN);
  assert(parse_contact(true, true, "off", "wrong_entity", "window").state == ContactState::UNKNOWN);
  assert(parse_contact(true, true, "weird_state", "", "window").state == ContactState::UNKNOWN);
}

static void test_verbatim_hvac_modes() {
  const std::string long_mode = "custom_extra_long_hvac_mode_identifier_1234567890";
  const std::vector<std::string> raw = {"off", "", "heat", long_mode, "heat", "heat_cool", "fan_onl", "cool"};
  const std::vector<std::string> modes = normalize_modes(raw);
  assert((modes == std::vector<std::string>{"off", "heat", "heat_cool", "cool"}));
  assert(select_mode(modes, "off", "heat_cool", true) == "heat_cool");
  assert(select_mode(modes, "off", "off", true).empty());
  assert(select_mode(modes, "off", "dry", true).empty());
  assert(select_mode(raw, "off", "fan_onl", true).empty());
  assert(select_mode(raw, "off", long_mode, true).empty());
  assert(select_mode(modes, "off", "heat", false).empty());
  assert(next_mode(raw, "off") == "heat");
  assert(next_mode(raw, "heat") == "heat_cool");
  assert(next_mode(raw, "heat_cool") == "cool");
  assert(next_mode(raw, "cool") == "off");
  assert(next_mode(raw, "dry") == "off");
  assert(next_mode(raw, "off", false).empty());
  assert(next_mode({"heat", "heat"}, "heat").empty());
  assert(next_mode({}, "heat").empty());
}

static void test_setpoint_controller_failsafe() {
  const Range r = make_range(7, 35, 0.5);
  SetpointController sc;

  // Initial available state: 21.0°
  sc.on_state(true, 210);
  assert(sc.available && sc.shown == 210 && !sc.debounce_on && !sc.pending_active);

  // User taps + twice at t=1000 and t=1200 -> shown=22.0°, debounced
  int send_now = NO_VALUE;
  assert(sc.bump(1, r, 1000, true, send_now) && send_now == NO_VALUE && sc.shown == 215);
  assert(sc.bump(1, r, 1200, true, send_now) && send_now == NO_VALUE && sc.shown == 220);
  assert(sc.debounce_on && sc.pending_active);

  // Critical regression: entity goes unavailable at t=1400 BEFORE 600ms debounce expires!
  sc.on_state(false, NO_VALUE);
  assert(!sc.available && !sc.debounce_on && !sc.pending_active && !sc.confirm_on && sc.shown == NO_VALUE);

  // Ticks at t=1800 and t=2500 MUST NOT emit any delayed temperature command!
  int to_send = NO_VALUE;
  assert(!sc.tick(1800, 600, 5000, true, to_send) && to_send == NO_VALUE);
  assert(!sc.tick(2500, 600, 5000, true, to_send) && to_send == NO_VALUE);

  // Even if entity recovers BEFORE old debounce would have fired, cancelled tap never resurrects!
  sc.on_state(true, 210);
  assert(sc.bump(1, r, 3000, true, send_now) && sc.debounce_on);
  sc.on_state(false, NO_VALUE);
  sc.on_state(true, 210);
  assert(!sc.debounce_on && !sc.pending_active && sc.shown == 210);
  assert(!sc.tick(3700, 600, 5000, true, to_send) && to_send == NO_VALUE);

  // Normal debounce flow: tap + at t=4000, fires at t=4600, confirms or reverts at t=9600
  assert(sc.bump(1, r, 4000, true, send_now) && sc.shown == 215);
  assert(!sc.tick(4500, 600, 5000, true, to_send) && to_send == NO_VALUE);
  sc.tick(4600, 600, 5000, true, to_send);
  assert(to_send == 215 && sc.confirm_on && sc.pending_active);
  // HA never confirms within 5000ms -> reverts to reported 21.0°
  assert(sc.tick(9600, 600, 5000, true, to_send) && to_send == NO_VALUE && sc.shown == 210 && !sc.pending_active);

  // Tap + then - back to reported before debounce expires -> sends NOTHING
  assert(sc.bump(1, r, 10000, true, send_now) && sc.shown == 215);
  assert(sc.bump(-1, r, 10100, true, send_now) && sc.shown == 210);
  sc.tick(10800, 600, 5000, true, to_send);
  assert(to_send == NO_VALUE && !sc.pending_active);

  // A tile which was invisible for several seconds cannot send an expired queued edit on return.
  assert(sc.bump(1, r, 10900, true, send_now));
  assert(sc.tick(14000, 600, 5000, true, to_send) && to_send == NO_VALUE);

  // Drag interrupted by unavailable -> end_drag sends NOTHING
  sc.begin_drag(235);
  assert(sc.dragging && sc.shown == 235);
  sc.on_state(false, NO_VALUE);
  assert(!sc.dragging && sc.end_drag(12000, true) == NO_VALUE);

  // Entity drops target temperature (e.g. turned off without temperature) mid-debounce -> cancels!
  sc.on_state(true, 210);
  assert(sc.bump(1, r, 13000, true, send_now) && sc.debounce_on);
  sc.on_state(true, NO_VALUE);
  assert(!sc.debounce_on && !sc.pending_active && sc.shown == NO_VALUE);
  assert(!sc.tick(14000, 600, 5000, true, to_send) && to_send == NO_VALUE);
}

static void test_layouts_all_screens() {
  // Tile layouts
  Layout tall = layout(240, 300, 1, 2, 40, 10, true, false);
  assert(!tall.dial && tall.keys && tall.keys_y == 260);
  assert(!layout(240, 150, 1, 1, 40, 10, true, false).keys);

  SideLayout side = side_layout(240, 100, 2, 1, 50, 60, 6);
  assert(side.on && side.left_x == 0 && side.right_x == 190 && side.mid_x == 56 && side.mid_w == 128);
  assert(!side_layout(140, 100, 2, 1, 50, 60, 6).on);

  // Detail card layouts across the 4 bench screens:
  // 1. CYD 2.8" landscape (~304x178, ~5.5px/mm)
  CardLayout cyd = card_layout(304, 178, 49, 44, 22, 15, 6);
  assert(cyd.d >= 100 && cyd.x >= 0 && cyd.y >= 0 && cyd.x + cyd.d <= 304);
  assert(cyd.mode_y + cyd.mode_h == 178 && cyd.y + cyd.d <= cyd.mode_y);
  assert(cyd.step_place == StepPlace::FLANKING);
  assert(cyd.minus_x >= 0 && cyd.minus_x + cyd.step_w <= cyd.x);
  assert(cyd.plus_x >= cyd.x + cyd.d && cyd.plus_x + cyd.step_w <= 304);

  // 2. Guition 4" square (~456x404, ~6.7px/mm)
  CardLayout guition = card_layout(456, 404, 60, 54, 27, 18, 6);
  assert(guition.d >= 280 && guition.step_place == StepPlace::BOTTOM_GAP);
  assert(guition.minus_x + guition.step_w < guition.plus_x);
  assert(guition.step_y + guition.step_h <= guition.mode_y);
  assert(guition.inner_bottom < guition.step_y);
  assert(dial_right_edge_at(guition, 26) < 456 - 80);   // ample top-right room for contact badge

  // 3. Waveshare 4.3" portrait (~456x720, ~8.5px/mm)
  CardLayout ws = card_layout(456, 720, 76, 68, 34, 20, 6);
  assert(ws.d >= 380 && ws.step_place == StepPlace::BOTTOM_GAP);
  assert(ws.y >= 60);                                  // clean room centered above dial for contact badge
  assert(ws.mode_y + ws.mode_h == 720);

  // 4. Guition 10.1" landscape (~1240x710, ~5.9px/mm)
  CardLayout tab = card_layout(1240, 710, 53, 47, 24, 16, 6);
  assert(tab.d >= 550 && tab.step_place == StepPlace::BOTTOM_GAP);
  assert(tab.mode_y + tab.mode_h == 710);

  // Every offered mode is directly hittable even when seven buttons must wrap on a narrow display.
  const int narrow = 200, min_key = 40, gap = 5, bottom = 320, height = 47;
  assert(mode_columns(narrow, min_key, gap) == 4 && mode_rows(7, 4) == 2);
  for (int i = 0; i < 7; ++i) {
    const HitBox b = mode_box(i, 7, narrow, bottom, height, min_key, 78, gap);
    assert(b.w >= min_key && b.h >= min_key);
    assert(b.x >= 0 && b.x + b.w <= narrow && b.y >= bottom - 2 * height - gap && b.y + b.h <= bottom);
    assert(b.contains(b.x, b.y) && !b.contains(b.x + b.w, b.y));
    for (int j = 0; j < i; ++j) {
      const HitBox o = mode_box(j, 7, narrow, bottom, height, min_key, 78, gap);
      assert(b.x >= o.x + o.w || o.x >= b.x + b.w || b.y >= o.y + o.h || o.y >= b.y + b.h);
    }
  }

  ModeRequest request;
  assert(request.ready(100));
  request.sent(100);
  request.on_state(true, false);
  assert(!request.ready(1599) && request.ready(1600));
  request.on_state(true, true);
  assert(request.ready(300));
  request.sent(600);
  request.on_state(false, false);
  assert(request.ready(700));

  // Wrap-around timer safety
  assert(!expired(1000, 500, 5000));
  assert(expired(5500, 500, 5000));
  assert(!expired(10, 0xFFFFFFF0u, 5000));
}

int main() {
  test_tenths_exactness_fail_closed();
  test_mode_confirmation_lock();
  test_range_and_format();
  test_mood_and_icons();
  test_contact_contract();
  test_verbatim_hvac_modes();
  test_setpoint_controller_failsafe();
  test_layouts_all_screens();
  std::puts("test_logic: ok");
  return 0;
}
