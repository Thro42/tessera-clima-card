#!/usr/bin/env python3
"""Run the native Clima-Card tests (C++17, ArduinoJson 7, Tessera roomy.h).

Usage: python3 tests/run.py --arduinojson <ArduinoJson/src> [--core ../homeassistant_espscreen]
This runs the real plugin implementation with LVGL/Tessera doubles, not the firmware bench.
"""

import argparse
import hashlib
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arduinojson', type=Path, required=True, help='directory containing ArduinoJson.h')
    parser.add_argument('--core', type=Path, default=ROOT.parent / 'homeassistant_espscreen')
    parser.add_argument('--cxx', default=os.environ.get('CXX', 'g++'))
    args = parser.parse_args()
    core_include = args.core.resolve() / 'components' / 'smart_display'
    arduinojson = args.arduinojson.resolve()
    for required in (arduinojson / 'ArduinoJson.h', core_include / 'roomy.h'):
        if not required.is_file():
            parser.error(f'not found: {required}')

    with TemporaryDirectory(prefix='clima-card-tests-') as tmp:
        out = Path(tmp)
        stubs = out / 'stubs'
        for header in ('core/component.h', 'core/hal.h', 'components/smart_display/plugin_api.h'):
            stub = stubs / 'esphome' / header
            stub.parent.mkdir(parents=True, exist_ok=True)
            stub.touch()
        for filename in ('clima_card.cpp', 'clima_card.h', 'clima_logic.h'):
            content = (ROOT / 'components' / 'clima_card' / filename).read_bytes()
            print(hashlib.sha256(content).hexdigest(), filename, flush=True)
        for name in ('test_logic', 'test_integration'):
            binary = out / name
            subprocess.run([
                args.cxx, '-std=c++17', '-Wall', '-Wextra', '-Werror',
                '-I', str(stubs), '-I', str(arduinojson), '-I', str(core_include),
                str(ROOT / 'tests' / f'{name}.cpp'), '-o', str(binary),
            ], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
