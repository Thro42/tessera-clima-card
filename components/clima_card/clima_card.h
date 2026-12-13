#pragma once
#include "clima_logic.h"
#include "esphome/core/component.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome::clima_card {

struct TileConfig {
  int tile = -1;
  tessera::Text entity;
  LayoutMode layout = LayoutMode::CLIMATE;
  bool has_contact = false;
};

// A mode action that Home Assistant has not yet confirmed, keyed by climate entity (not by view):
// a mode tap on a card must also block temperature input on every tile of the same entity, and a
// tile of another entity must never be affected.
struct PendingMode {
  tessera::Text entity;
  std::string requested;
};

// The plugin: an ESPHome component and a tessera::Plugin. Registers its tile and detail card in setup(), drives
// debounced/confirmation waits in the view ticks, and remembers per-tile options (layout and whether a contact sensor
// is configured) keyed strictly by (tile index, climate entity) so multiple tiles never cross-contaminate.
class ClimaCard : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

  void remember_tile(int tile, const char *entity, LayoutMode layout, bool has_contact);
  bool config_of(int tile, const char *entity, TileConfig &out) const;

  // Shared, entity-bound mode-confirmation state (Tile and Card instances of one entity share it).
  void note_mode_sent(const char *entity, const std::string &mode);
  bool mode_pending(const char *entity) const;
  // Feed every observed state into the shared state. Confirmation is only a state this instance
  // actually saw change to the requested mode; an unchanged (stale/echo) report never confirms,
  // and no timeout ever confirms. An unavailable report ends the wait: the next available report
  // is then read as Home Assistant's current mode on its own merits.
  void note_mode_state(const char *entity, bool available, bool state_changed, const std::string &mode);

 private:
  tessera::List<TileConfig> configs_;
  tessera::List<PendingMode> pending_modes_;
};

}  // namespace esphome::clima_card
