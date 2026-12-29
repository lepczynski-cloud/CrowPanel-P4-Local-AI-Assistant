"""Disable only hardware debuggers in the disposable, pinned build SDK."""
import json
from pathlib import Path
import sys

SKIP = {'openocd-esp32', 'riscv32-esp-elf-gdb'}

def configure(path):
    path = Path(path)
    data = json.loads(path.read_text())
    found = {tool['name'] for tool in data['tools']}
    if not SKIP <= found or not {'riscv32-esp-elf', 'esp-rom-elfs'} <= found:
        raise ValueError('Unexpected ESP-IDF tool manifest; review build-only policy')
    for tool in data['tools']:
        if tool['name'] in SKIP:
            tool['install'] = 'never'
            for override in tool.get('platform_overrides', []):
                if 'install' in override:
                    override['install'] = 'never'
    path.write_text(json.dumps(data, indent=2) + '\n')

if __name__ == '__main__':
    configure(sys.argv[1])
    print('Build-only SDK: skipped OpenOCD and RISC-V GDB; compiler and ROM ELF tools retained.')
