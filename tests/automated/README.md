# Automated tests

`main.py` builds SDOS with SDC, starts it in QEMU and uses it like a person: it types, moves the mouse and reads the
screen. GitHub runs it for every pull request and every push to `master`, and comments the results.

```sh
sudo apt install gcc-multilib nasm dosfstools mtools qemu-system-x86 python3-numpy ffmpeg \
    grub-common grub-pc-bin grub-efi-amd64-bin e2fsprogs fdisk
python3 tests/automated/main.py                        # build and all variations
python3 tests/automated/main.py build                  # only the build
python3 tests/automated/main.py test sdfs-encrypted    # one variation of the finished build
python3 tests/automated/main.py test sdfs --journal on
python3 tests/automated/main.py test sdfs --live       # watch it at http://127.0.0.1:8765/
ARCH=i686 python3 tests/automated/main.py              # the 32-bit system (GitHub only tests x86_64)
```

`test` packages new images from `dist/x86_64`. Your own `dist/x86_64/os.img` stays as it is.
The tests use KVM if `/dev/kvm` works, and otherwise TCG, the slower emulator of QEMU. The log says which one and why.
`ACCEL=tcg` or `ACCEL=kvm` decides it by hand. With KVM the real processor runs SDOS, so a problem may appear only on
Intel or only on AMD: the log names the processor.

## What is tested

The variations are `sdfs`, `sdfs-encrypted`, `sdfs-compressed` and `sdfs-encrypted-compressed`, each without and with a
journal.

| File | Tests |
|---|---|
| `test_setup.py` | first start, new data key (DAK reset) of encrypted images, accounts `automated` and `tester` |
| `test_desktop.py` | sign in, start menu, apps, example.com in the browser, text mode |
| `test_system.py` | commands, Bash, Python, Node, compilers, crashes, users and rights |
| `test_network.py` | ping, DNS, HTTP, HTTPS, downloads |
| `test_storage.py` | files of many sizes, restart, wrong data password, power cut while writing (journal) |
| `test_hardware.py` | soft restart, shutdown, IDE, USB 1/2/3, sound, USB keyboard and mouse, second disk, three USB sticks with plugging in and out (journal) |
| `test_installer.py` | the installer: a used SATA disk gets SDOS and starts by itself, then again as NVMe with UEFI; the graphical one with mouse and keyboard on two screens, to an encrypted disk; the `.iso` as CD and as USB stick, with BIOS and UEFI (only `sdfs`, journal) |
| `test_grub.py` | SDOS beside a Linux: the installer uses only free space, and a real GRUB starts SDOS, on MBR, GPT and from another disk (only `sdfs`, journal) |
| `test_partitions.py` | moving and resizing partitions with files in them: FAT32 and SDFS in both installers, `DISKCLI` in SDOS; `fsck.fat` and a start of SDOS check the result (only `sdfs`, journal) |

All passwords are random for every image and are in the log. The images are deleted after the test.

A crash report or a kernel exception on the screen is a failure, whatever is being tested at that moment. So is a
restart that nobody asked for.

Results are in `build/automated/NAME/`: `results.json`, and a picture and the text of the screen for every failure.

## Watching and replaying

`watch.py` looks at the screen through a second connection to QEMU. It never types, and if it fails, the tests go on.

After the tests `build/automated/NAME/replay.zip` has:

- `replay.html`: the screen and the log together, with a time slider and a list of the tests. Unpack all files first.
- `replay.mp4`: the screen in real time, 10 pictures a second (needs `ffmpeg`).
- `log.log`: the log, each line with the time of day and the seconds since the start, which are also the time in the video.

`--no-replay` leaves it out.

`--live [PORT]` shows the screen and the log in the browser while the tests run, on this computer only.
`--trycloudflare` also makes that page public, at a random address of `trycloudflare.com` that is written to the log and
ends with the tests. It needs `cloudflared` in the `PATH` or in `CLOUDFLARED`, but no account. Everyone who knows the address
can watch. Nobody can type or click: the server only answers `GET` for the page, the screen and the log.

## Reading the screen

In text mode the characters come from the video memory. In graphics mode `screen.py` compares the pixels with the font
of SDOS (`SDOS/FONTS/GUI.FNT`), in normal and double size. If the font changes, the tests use the new one by themselves.

## Adding a test

Write a function that gets the session `s` and raises `Failure` when something is wrong, and add it to `run` in its file:

```python
def clock(s):
    s.command('CLOCK -h', 'text that must be in the output', seconds=30)

r.check('Clock', clock, s)
```

A new variation goes into `settings.py`; GitHub then makes a job for it by itself.

## On GitHub

- `.github/workflows/automated-tests.yml` runs the tests. It runs the code of the pull request, so its token can only read.
- The live view is on there. The step *Test* of each job writes its address at the start (`LIVE VIEW`). The replay is the
  artifact `replay-NAME`, kept for 7 days. `cloudflared` is a fixed version with a fixed checksum: change both together.
- `.github/workflows/automated-tests-comment.yml` writes the comments. It always comes from `master` and never runs
  anything from the pull request. For a pull request its token can only comment. For a push to `master` it needs
  `contents: write`, because GitHub has no smaller permission for comments on commits.

If a pull request changes this folder, a comment says so before the results come: the tests may have been changed to pass.
