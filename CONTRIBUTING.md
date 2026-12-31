# Contributing to SDOS

Bug reports, fixes, drivers, programs and better documentation are all welcome. SDOS is a hobby project, so an answer can
take a while. Please follow the [code of conduct](CODE_OF_CONDUCT.md).

**Found a security problem?** Do not open an issue. Report it privately, as [SECURITY.md](SECURITY.md) says.

## Reporting a bug

Look through the [issues](https://github.com/SuperDiamondOS/SDOS/issues) first, then use the bug report form. The most
useful things are the steps that cause it, the platform, the commit, and whether it was QEMU or a real computer. If the
system crashes, add a photo or screenshot of the crash screen. Remove passwords and other private data first.

## Changing something

For anything large, such as a new driver, a new system call or a change of a file format, open an issue first, so that
nobody works for nothing. Small fixes can go straight to a pull request.

1. Fork the repository and make a branch from `master`.
2. Build it: [BUILD.MD](BUILD.MD) explains how. `docs/index.html` in your clone explains how the system works.
3. Make the change. Keep it to one topic.
4. Test it (see below).
5. Open a pull request against `master` and fill in the template.

## Testing

- Build and start the image in QEMU, and try what you changed. `x86_64` is the most important platform.
- Changes in code that the platforms share, such as most of `src/kernel/core`, should also build for `i686`, and for
  `arm32` if you can.
- The `.sh` files in `tests/` run parts of the system on Linux, for example `sh tests/disk_lazy_test.sh`. Run those that
  belong to what you changed, and add a test where it makes sense.
- GitHub builds every pull request, uses it in QEMU and comments the results. To run the same tests yourself, or to add
  one, see [tests/automated/README.md](tests/automated/README.md).
- Say which real hardware you used, if any. "Only in QEMU" is fine, but please say so.

Try changes to disks, file systems and boot loaders in QEMU first. A mistake there can destroy the data on a real disk.

## Code

- Write like the code around it: the same indentation, names and line endings.
- SDOS is built with its own compiler, SDC. If SDC cannot compile your file, the build uses gcc for it and says so in
  `build/obj/<arch>/sdc-report.txt`. That is allowed; code that SDC can compile is better.
- Update the pages in `docs/` when something they describe changes.
- Do not commit what the build makes (`build/`, `dist/`), disk images, or passwords and keys.
- Commit messages say what changed and where, for example `Desktop: windows remember their size`.

## Code from others

Only add code that you may add, with a license that fits the GPL version 3. Code from other projects goes into its own
folder in `vendor/`, with a `vendor.json` and its license texts in `licenses/`; look at an existing folder there. Never add
proprietary files, such as firmware, fonts, games or programs whose license does not allow it.

Your contribution is published under the [GNU General Public License v3.0](LICENSE), like the rest of SDOS.

## Expansions

Python, Java and the other expansions have their own repositories, named `src-expansion-...`, at
<https://github.com/SuperDiamondOS>. Problems that only concern an expansion belong there.
