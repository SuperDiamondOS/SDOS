# Automated tests

`main.py` builds SDOS with SDC, starts it in QEMU and uses it like a person: it types, moves the mouse and reads the
screen. GitHub runs it for every pull request and every push to `master`, and comments the results.

```sh
sudo apt install gcc-multilib nasm dosfstools mtools qemu-system-x86 python3-numpy
python3 tests/automated/main.py                        # build and all variations
python3 tests/automated/main.py build                  # only the build
python3 tests/automated/main.py test sdfs-encrypted    # one variation of the finished build
python3 tests/automated/main.py test sdfs --journal on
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

All passwords are random for every image and are in the log. The images are deleted after the test.

A crash report or a kernel exception on the screen is a failure, whatever is being tested at that moment. So is a
restart that nobody asked for.

Results are in `build/automated/NAME/`: `results.json`, and a picture and the text of the screen for every failure.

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
- `.github/workflows/automated-tests-comment.yml` writes the comments. It always comes from `master` and never runs
  anything from the pull request. For a pull request its token can only comment. For a push to `master` it needs
  `contents: write`, because GitHub has no smaller permission for comments on commits.

If a pull request changes this folder, a comment says so before the results come: the tests may have been changed to pass.
