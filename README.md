# Tessera Clima-Card

A Tessera tile and thermostat card for Home Assistant climate entities, derived from [Thermo dial](https://github.com/alexcoscia/tessera-thermo-dial) by Alex Coscia. It adds mode controls and an optional door/window contact; the history chart is not included.

## Set up

1. Copy the plugin files into `/config/tessera-plugins/clima_card/` in Home Assistant's configuration, or, after publishing, add the GitHub repository under **Plugins → Add with a link**. The folder is not created automatically.
2. In Tessera, select **Tessera Clima-Card**, select the screens on which to install it, and build the screen firmware.
3. Add the Clima-Card tile in the layout editor and choose a `climate.*` entity. Select the desired appearance and, optionally, a door/window `binary_sensor` in the tile settings.
4. Allow the ESPHome device to perform Home Assistant actions in the Home Assistant ESPHome integration. The plugin uses `climate.set_temperature` and `climate.set_hvac_mode`.
5. Select the desired Tessera app and screen language. A screen-language change can require rebuilding its firmware.

The GitHub repository is `https://github.com/Thro42/tessera-clima-card`. Local changes are not available from that URL until they have been published. The plugin's display and application texts are provided in English, German, Portuguese and Dutch.

## Controls and limits

- The tile can adjust the setpoint and opens a detail card with a draggable dial and temperature buttons. A change is sent through `climate.set_temperature`.
- Choose **Climate** for direct mode buttons or **Heating** for a single cycling mode button. Both only offer supported standard Home Assistant HVAC modes (`off`, `heat`, `cool`, `heat_cool`, `auto`, `dry`, `fan_only`) reported by the entity. The selected mode reflects the state reported by Home Assistant.
- **Range mode:** this card has no `target_temp_low`/`target_temp_high` controls. In `heat_cool`, temperature adjustment is disabled even if the entity also supports a single target.
- **Temperature requirements:** Home Assistant must report single-target support (`supported_features` bit 0), a target, valid minimum, maximum and step; all must be representable to tenths of a degree. For example, a 0.25° step is not rounded or sent. Unsupported targets appear as a dash.
- **Mode confirmation:** after changing modes, temperature edits are blocked across every tile and card of that entity until the requested mode is reported by Home Assistant. A timeout does not confirm it. If confirmation never arrives, select another mode; an unavailable state also ends the wait. Other entities are unaffected.
- **Small screens:** on CYD the seven-mode bar uses smaller touch targets, potentially under 7 mm with a contact configured; current temperature and action may be omitted to fit. Use a larger screen for easier operation.
- Changes are debounced. A pending temperature edit can be discarded if its view is closed or changed before dispatch; verify the value reported by Home Assistant.
- The optional contact is selected per tile. `on` means open, `off` means closed; unknown or unavailable is shown as unknown. It is informational: it does not stop heating or cooling and is not a safety interlock.
- An unavailable climate entity cannot be controlled. Screen displays depend on received state and may be stale during a connection interruption; they are not a substitute for a safety system.

## Verification

On 2026-12-13 the Tessera host firmware bench passed in strict mode for CYD, Guition, Waveshare 4.3 portrait and JC8012P4A1: 4/4 screens, zero warnings. The English `store.png` was generated from those host renders. C++ logic/integration tests and the app-side fixture tests also passed; the integration tests use the production C++ with LVGL/transport doubles. See [DEVELOPMENT.md](DEVELOPMENT.md) for commands and scope.

These checks used synthetic data. They do **not** constitute a physical ESP32 build, device/touch test or live Home Assistant integration test. Nothing has been installed or published.

## Attribution and licence

Derived from [tessera-thermo-dial](https://github.com/alexcoscia/tessera-thermo-dial), copyright Alex Coscia. This project is MIT licensed; see [LICENSE](LICENSE). AI assistance was used in its development.
