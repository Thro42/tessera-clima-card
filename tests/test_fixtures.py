#!/usr/bin/env python3
"""Check the fixtures through Tessera's real app-side tile_message, without launching the bench.

Run using the bench venv: python tests/test_fixtures.py [--core ../homeassistant_espscreen]
                                                       [--tools ../tessera-plugins]
"""
import argparse
import asyncio
from copy import deepcopy
import json
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]


async def check(bench):
    entry = bench.app_plugins.read_folder(ROOT)
    assert entry.id == 'clima_card'
    assert entry.manifest['permissions']['ha_commands'] == []
    assert set(entry.manifest['permissions']['home_assistant_actions']) == {
        'climate.set_temperature', 'climate.set_hvac_mode',
    }
    assert bench.adds(entry, ROOT)['mismatches'] == []
    spec = bench.read_preview(ROOT)
    assert not spec.get('commands')
    app = bench.PreviewApp(entry, spec['states'], False, {}, 'UTC')

    async def message(index, example):
        return await app.tile_message(index, {
            'entity': 'plugin:clima_card.dial', 'name': example['name'],
            'options': {'plugin_entity': example['entity'], 'plugin': example.get('options', {})},
        }, ask=False)

    expected = [
        ('climate', 'cool', ('on', 'window')),
        ('heating', 'heat', ('off', 'door')),
        ('climate', 'off', ('unknown', 'window')),
        ('heating', 'heat', None),
        ('climate', 'unavailable', None),
    ]
    assert len(spec['tiles']) == len(expected)
    for i, (example, (layout, state, contact)) in enumerate(zip(spec['tiles'], expected)):
        result = await message(i, example)
        assert result['o']['pe'] == example['entity']
        assert result['o']['plugin']['layout'] == layout
        payload = result['x']
        assert payload['state'] == state
        if state != 'unavailable':
            # Every real single-setpoint preview fixture must advertise TARGET_TEMPERATURE (1);
            # without it the card fail-closes and would only render "-".
            assert payload['attributes']['supported_features'] == 1
            assert spec['states'][example['entity']]['attributes']['supported_features'] == 1
            modes = payload['attributes']['hvac_modes']
            assert modes == spec['states'][example['entity']]['attributes']['hvac_modes']
            assert all(type(m) is str for m in modes)  # In YAML, unquoted `off` becomes False.
        selected = payload.get('entities', {}).get('contact')
        if contact is None:
            assert selected is None
        else:
            assert (selected['state'], selected['attributes']['device_class']) == contact

    # Same climate entity, two instances with independent options and contact states.
    first = spec['tiles'][0]
    second = deepcopy(first)
    second['options'] = spec['tiles'][1]['options']
    x0, x1 = [(await message(i, e))['x'] for i, e in enumerate([first, second])]
    assert x0['state'] == x1['state'] == 'cool'
    assert x0['entities']['contact']['state'] == 'on'
    assert x1['entities']['contact']['state'] == 'off'
    second['options'] = {'contact': 'binary_sensor.deleted'}
    assert (await message(2, second))['x']['entities']['contact']['state'] == 'unavailable'
    print('test_fixtures: ok (5 previews + 3 wire cases; Tessera tile_message)')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--core', type=Path, default=ROOT.parent / 'homeassistant_espscreen')
    parser.add_argument('--tools', type=Path, default=ROOT.parent / 'tessera-plugins')
    args = parser.parse_args()
    os.environ['TESSERA_TREE'] = str(args.core.resolve())
    sys.path.insert(0, str(args.tools.resolve() / 'tools'))
    import bench

    translations = [json.loads((ROOT / 'translations' / f'{lang}.json').read_text(encoding='utf-8'))
                    for lang in ('en', 'de', 'pt', 'nl')]
    for group in ('app', 'screen'):
        expected = set(translations[0][group])
        assert all(set(trans[group]) == expected and all(trans[group].values()) for trans in translations)
    assert all(trans['screen']['now'].count('{n}') == 1 for trans in translations)
    asyncio.run(check(bench))


if __name__ == '__main__':
    main()
