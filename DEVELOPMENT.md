# Development handoff

## Final verification (2026-12-13)

- Production `clima_card.cpp` SHA-256: `289dd1db3c58e57d5822f12cf118fa9e0572660476e639f947d5b5b0534bfcc3`.
- `tests/run.py` with ArduinoJson 7 and the local Tessera `roomy.h`: `test_logic: ok`, `test_integration: ok`. The integration tests compile the real plugin with LVGL and transport doubles. Coverage includes unavailable states, unsupported targets, compact mode controls and per-entity mode-confirmation locks across views.
- `tests/test_fixtures.py`: `ok (5 previews + 3 wire cases; Tessera tile_message)`; fixtures are synthetic.
- `tools/preview.py --strict` with local Tessera core: **4/4** host firmware screens (CYD, Guition, Waveshare 4.3 portrait, JC8012P4A1), **0 warnings**, 12 informational grid-size findings. Host output: `~/.cache/tessera-plugins/clima-final-20261213/` in WSL. No host harness modification was needed for this local core.
- `tools/store_image.py ... --from <host-output>` produced the English `store.png`; the final `tools/check.py` returned `ok`, `needs: ok`, `plugin API 0.29: 1 checked`.
- These are not a physical-board build, real touch test or live Home Assistant integration test. See README for operational limits.

## Initial implementation handoff (historical)

The following notes and checks describe the earlier handoff before final fixes and host rendering; its source hash and missing-store note are historical.

## Implementation

- Independent MIT fork of the local `tessera-thermo-dial` at `4ade665`, scaffolded as `clima_card` before merging. No `clima_card` ID/namespace match in Tessera core at `38608f9f`.
- Tile retains temperature controls. Tap the tile to open its dial with the **Climate** layout (direct mode keys, wrapped when needed) or **Heating** layout (one cycling key). Both use only modes from the seven standard HA HVAC tokens actually advertised in `hvac_modes`; active state comes from HA, not the last tap. HVAC changes cancel queued temperature changes in the same view. The dial is for a single target; a range-only device still has mode controls but no single-temperature edit.
- The optional per-tile `binary_sensor` is passed by Tessera under `entities.contact`. Only `off` means closed; missing, unknown or unavailable data for a selected contact displays unknown. The detail card matches the invoking tile by index and climate entity, so two tiles for the same climate entity can have different layouts and contacts.
- `unknown` and `unavailable` climate states clear debounce, drag and confirmation state, while allowing contact status to remain visible. The debounced actions are dispatched from the view ticks, not a global callback that reads hidden tiles with old state. Only `climate.set_temperature` and `climate.set_hvac_mode` are declared; no data fetch, history, chart or HA command.

## Files

- `AGENTS.md`, `CLAUDE.md`, `plugin.yaml`: standalone scaffold.
- `tessera-plugin.yaml`, `CHANGELOG.md`: version, permissions, layout/contact options and release notes.
- `components/clima_card/{__init__.py,clima_card.h,clima_card.cpp,clima_logic.h}`: code generation, firmware UI and state/control logic.
- `translations/{en,de,pt,nl}.json`: labels for the editor and screen.
- `preview.yaml`: five fixtures covering both layouts, open/closed/unknown/no contact, all seven standard modes, a single advertised mode and an unavailable thermostat.
- `tests/{run.py,test_logic.cpp,test_integration.cpp,test_fixtures.py}` and this handoff. README, LICENSE, store image and `konzept/` were not edited as part of implementation.

## Executed checks

Local core `38608f9f`, app plugin API 0.29:

| Check | Observed result |
| --- | --- |
| `tessera-plugins/tools/check.py tessera-clima-card`, with `TESSERA_MANIFEST` and `TESSERA_BOARDS` from the local core | Exit 0, `tessera-clima-card: ok`, `needs: ok`, `plugin API 0.29: 1 checked`; expected missing `store.png` note |
| `python3 tests/run.py --arduinojson <cached CYD ArduinoJson/src>` | Exit 0, `test_logic: ok`, `test_integration: ok` (GCC 11.4, real ArduinoJson 7.4.3 and Tessera `roomy.h`, production C++ with screen/transport doubles) |
| `python tests/test_fixtures.py` in the bench venv | Exit 0, `test_fixtures: ok (5 previews + 3 wire cases; Tessera tile_message)` |
| `g++ -fsyntax-only` using local Tessera 0.29 headers and cached CYD host ESPHome/LVGL/ArduinoJson headers | Exit 0, `API 0.29 C++ syntax: ok`; no link or firmware run |

C++ source SHA-256 at these checks: `58925a615652d954a426ad726070b1839a8efd657d758577b8b2b0aaad324918` (`clima_card.cpp`). No preview bench, live HA service calls or physical-board build in this handoff. Bench and store artwork are separate from these checks.
