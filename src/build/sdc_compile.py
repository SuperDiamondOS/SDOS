#!/usr/bin/env python3
"""Runs one SDC compile (sdcasm or sdcc) for the SDC toolchain (the default).

Usage: sdc_compile.py STATUS STRICT -- SDC_COMMAND... -- FALLBACK_COMMAND...

If the SDC command fails and STRICT is 0, the fallback (NASM, gcc or clang) builds
the object instead. STATUS receives "sdc" or "fallback<TAB>first error",
which build.py gathers into sdc-report.txt.
"""
import subprocess
import sys


def main():
    status, strict, separator, *rest = sys.argv[1:]
    if separator != '--' or '--' not in rest:
        raise SystemExit('usage: sdc_compile.py STATUS STRICT -- SDC... -- FALLBACK...')
    split = rest.index('--')
    sdc, fallback = rest[:split], rest[split + 1:]
    result = subprocess.run(sdc, capture_output=True, text=True, errors='replace')
    messages = (result.stderr + result.stdout).strip().splitlines()
    if result.returncode == 0:
        with open(status, 'w') as stream:
            stream.write('sdc\n')
        return 0
    first = next((m for m in messages if 'error' in m.lower()), messages[0] if messages else f'exit {result.returncode}')
    if strict == '1':
        sys.stderr.write('\n'.join(messages[:20]) + '\n')
        return 1
    code = subprocess.call(fallback)
    if code == 0:
        with open(status, 'w') as stream:
            stream.write('fallback\t' + first.replace('\t', ' ') + '\n')
    return code


if __name__ == '__main__':
    sys.exit(main())
