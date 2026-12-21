#!/usr/bin/env python3
"""Generate the Odin bring-up .config from arm64 defconfig + overlay list."""
import sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent
ker = root / 'kernel/linux-7.3.10'
overlay = root / 'scripts/odin-bringup.config'
out = Path(sys.argv[1]) if len(sys.argv) > 1 else ker / '.config'

values = {}
def load(p):
    for line in p.read_text().splitlines():
        if line.startswith('CONFIG_') and '=' in line:
            k, v = line.split('=', 1)
            values[k] = v
        elif line.startswith('# CONFIG_') and line.endswith(' is not set'):
            values[line[2:-11]] = 'n'

load(ker / 'arch/arm64/configs/defconfig')
load(overlay)
out.write_text('\n'.join(f'{k}={values[k]}' for k in sorted(values)) + '\n')
print(f'wrote {out} with {len(values)} symbols')
