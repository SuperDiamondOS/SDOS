#!/usr/bin/env python3
"""Automated tests of SDOS: builds it with SDC, starts it in QEMU and uses it like a person would.

python3 tests/automated/main.py                     everything, one after the other
python3 tests/automated/main.py build               only the build
python3 tests/automated/main.py test sdfs           one variation of the finished build
python3 tests/automated/main.py list                the variations as JSON (for the GitHub workflow)
python3 tests/automated/main.py test sdfs --live    watch it at http://127.0.0.1:8765/ while it runs

Results: build/automated/NAME/results.json, with a picture of the screen for every failure, and replay.zip with a video,
the log and a page that plays both.
KVM is used if it works; ACCEL=tcg turns it off. See README.md in this folder.
"""
import argparse
import json
import shutil
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import build_image                                                          # noqa: E402
from report import Report, Stop                                             # noqa: E402
from settings import ROOT, VARIANTS, Accounts                               # noqa: E402


def do_build(output):
    report = Report(output / 'build', 'build', 'Build')
    report.section('Build')
    try:
        report.check('Tools are installed', build_image.tools, report.log, build_image.BUILD_TOOLS, required=True)
        report.check('Build SDOS with SDC', build_image.build, report.log, required=True)
        report.check('Compiled by SDC', build_image.compiled_by_sdc, report.log)
    except Stop as stop:
        report.skip(stop)
    return report.finish()


def start_watch(report, title, options):
    """The live view and the replay. The tests also run without them."""
    if options.no_replay and options.live is None and not options.trycloudflare:
        return None
    try:
        from watch import Watch
        return Watch(report, 'SDOS tests: ' + title, replay=not options.no_replay, live=options.live, tunnel=options.trycloudflare)
    except Exception as error:
        report.watch = None
        report.log('No live view and no replay: %s' % error)
        return None


def do_test(output, name, journals, options):
    title, settings = VARIANTS[name]
    folder = output / name
    if folder.exists():
        shutil.rmtree(folder)
    report = Report(folder, name, title)
    watch = start_watch(report, title, options)
    try:
        return run_tests(report, folder, title, settings, journals)
    finally:
        if watch:
            watch.close()


def run_tests(report, folder, title, settings, journals):
    # Only here: the build job does not need numpy.
    import test_desktop
    import test_grub
    import test_hardware
    import test_installer
    import test_network
    import test_partitions
    import test_setup
    import test_storage
    import test_system
    from session import Session

    for journal in journals:
        kind = 'with journal' if journal else 'without journal'
        report.log('\n' + '#' * 70 + '\n# %s, %s' % (title, kind))
        accounts = Accounts()
        report.log('Passwords of this temporary image:\n  ' + '\n  '.join(accounts.describe()))
        place = folder / ('journal' if journal else 'no-journal')
        image = place / 'os.img'
        session = Session(image, place, accounts, report, 'SDFS_ENCRYPTION' in settings)
        section = report.section
        report.section = lambda text, kind=kind, section=section: section('%s (%s)' % (text, kind))
        try:
            report.section('Disk image')
            report.check('Tools are installed', build_image.tools, report.log, build_image.TEST_TOOLS, required=True)
            report.check('Make the disk image', build_image.package, {**settings, 'SDFS_JOURNAL': str(int(journal))},
                         image, report.log, required=True)
            test_setup.run(session, report)
            for part in (lambda: test_desktop.run(session, report), lambda: test_system.run(session, report),
                         lambda: test_network.run(session, report),
                         lambda: test_storage.run(session, report, journal),
                         lambda: (test_hardware.run if journal else test_hardware.run_old_usb)(session, report),
                         # The installed system is the same for all variations.
                         lambda: test_installer.run(session, report) if journal and report.name == 'sdfs' else None,
                         lambda: test_grub.run(session, report) if journal and report.name == 'sdfs' else None,
                         lambda: test_partitions.run(session, report) if journal and report.name == 'sdfs' else None):
                try:
                    part()
                except Stop as stop:
                    report.skip(stop)
        except Stop as stop:
            report.skip(stop)
        finally:
            session.close()
            report.machine = None
            report.section = section
            for large in (*place.glob('*.img'), *place.glob('*/*.ppm'), *place.glob('*/qmp'), *place.glob('*/watch')):
                large.unlink()
    return report.finish()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('action', nargs='?', default='all', choices=['all', 'build', 'test', 'list'])
    parser.add_argument('variants', nargs='*', metavar='variation', help=', '.join(VARIANTS))
    parser.add_argument('--journal', choices=['both', 'on', 'off'], default='both')
    parser.add_argument('--live', nargs='?', type=int, const=8765, metavar='PORT',
                        help='show the screen and the log while the tests run, on this computer only (port 8765)')
    parser.add_argument('--trycloudflare', action='store_true',
                        help='make the live view public, at a random address of trycloudflare.com; needs cloudflared')
    parser.add_argument('--no-replay', action='store_true', help='no video, no replay.zip')
    parser.add_argument('--output', type=Path, default=ROOT / 'build' / 'automated')
    options = parser.parse_args()
    unknown = set(options.variants) - set(VARIANTS)
    if unknown:
        parser.error('unknown variation: %s (there are: %s)' % (', '.join(sorted(unknown)), ', '.join(VARIANTS)))
    if options.action == 'list':
        print(json.dumps(list(VARIANTS)))
        return 0
    good = True
    if options.action in ('all', 'build'):
        good = do_build(options.output)
    if options.action in ('all', 'test') and (good or options.action == 'test'):
        journals = {'both': [False, True], 'on': [True], 'off': [False]}[options.journal]
        for name in options.variants or VARIANTS:
            good = do_test(options.output, name, journals, options) and good
    return 0 if good else 1


if __name__ == '__main__':
    sys.exit(main())
