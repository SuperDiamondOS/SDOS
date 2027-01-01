"""Builds SDOS with its own compiler and packages the disk images."""
import json
import os
import re
import shutil
import subprocess
import time

from settings import ARCH, DATA_MB, DIST, ROOT, SYSTEM_MB
import machine


def run(arguments, log, extra=None, quiet=None):
    """Runs a program and shows its output while it runs; quiet: only if it fails."""
    environment = {**os.environ, 'ARCH': ARCH, **(extra or {})}
    environment.pop('SDOS_REMOTE_DEBUG', None)      # never in a test image
    process = subprocess.Popen(arguments, cwd=ROOT, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors='replace')
    lines = []
    for line in process.stdout:
        line = line.rstrip('\n')
        lines.append(line)
        if not quiet:
            log(line)
    if process.wait():
        if quiet:
            log('\n'.join(lines))
        errors = [l for l in lines if re.search(r'\berror\b|failed', l, re.I)]
        raise machine.Failure('%s ended with %d. %s' % (' '.join(arguments), process.returncode,
                                                       ' | '.join((errors or lines)[-3:])))
    return lines


BUILD_TOOLS = ('gcc', 'nasm', 'mkfs.fat', 'mcopy', 'mmd')
TEST_TOOLS = ('gcc', 'mkfs.fat', 'mcopy', 'mmd', 'qemu-system-x86_64')


def tools(log, names):
    missing = machine.tools_missing(names)
    if missing:
        raise machine.Failure('Not installed: %s. See BUILD.MD.' % ', '.join(missing))
    for name in names:
        if name in ('gcc', 'nasm', 'qemu-system-x86_64'):
            log('    ' + run([name, '--version'], log, quiet=True)[0])
    if 'qemu-system-x86_64' in names:
        machine.accelerator(log)


def build(log):
    run(['sh', 'build.sh'], log, {'TOOLCHAIN': 'sdc'})


def compiled_by_sdc(log):
    """The image must come from SDC, not from the fallback to gcc."""
    report = ROOT / 'build' / 'obj' / ARCH / 'sdc-report.txt'
    if not report.is_file():
        raise machine.Failure('There is no %s: this was not an SDC build.' % report.relative_to(ROOT))
    text = report.read_text(errors='replace')
    log(text)
    counts = re.findall(r'^(asm|c): (\d+)/(\d+) by SDC', text, re.M)
    if len(counts) != 2:
        raise machine.Failure('The numbers in the report of SDC are missing.')
    for language, done, total in counts:
        # In December 2026: asm 147 of 150, C 253 of 295. Much less means that SDC broke and gcc took over.
        if int(done) * 100 < int(total) * 75:
            raise machine.Failure('SDC compiled only %s of %s %s files.' % (done, total, language))


def package_installer(target, log, media_type='img'):
    """The medium that installs SDOS on a disk."""
    package({}, target, log, 'installer.' + media_type, ['package_installer.sh', 'MEDIA_TYPE=' + media_type])


def package(settings, target, log, name='os.img', script=('package.sh', '--mbr-img')):
    """Makes an image with these settings and moves it to target."""
    started = time.time()
    # An image that is already there belongs to the person who made it: it comes back afterwards.
    image, aside = DIST / name, DIST / (name + '.before-tests')
    if image.exists():
        image.replace(aside)
    try:
        sizes = {} if name.startswith('installer.') else {'SDOS_FS_SIZE_MB': str(SYSTEM_MB), 'SDOS_DATA_SIZE_MB': str(DATA_MB)}
        run(['sh', *script], log, {'SDOS_DATA_FS': 'sdfs', **sizes, **settings}, quiet=True)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.move(str(image), str(target))
    finally:
        if aside.exists():
            aside.replace(image)
    log('    %s: %s in %.0f s' % (target.name, json.dumps(settings), time.time() - started))
