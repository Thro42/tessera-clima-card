# Changelog

## 0.1.0
- Initial independent fork of `tessera-thermo-dial` as **Tessera Clima-Card** (`clima_card`) without chart/history commands.
- Added selectable detail card appearance: **Climate** (direct row of device-supported HVAC mode buttons) and **Heating** (single cycling mode button).
- Added optional door/window `binary_sensor` contact status on both the tile and detail card (`on` = open, `off` = closed, `unknown`/`unavailable` = unknown).
- Hardened fail-safe handling for `unavailable`/`unknown` climate states (cancels pending debounced/dragged edits) and verbatim HVAC mode dispatching strictly limited to supported modes.
- Added translations for English, German, Portuguese, and Dutch.
