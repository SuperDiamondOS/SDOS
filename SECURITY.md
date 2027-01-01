# Security policy

## Reporting a vulnerability

Please **do not open a public issue, discussion or pull request** for a security problem. Report it privately with
GitHub's Private Vulnerability Reporting:

1. Open the [Security tab](https://github.com/SuperDiamondOS/SDOS/security) of this repository.
2. Choose **Report a vulnerability**, or go straight to the
   [form](https://github.com/SuperDiamondOS/SDOS/security/advisories/new).

Only the maintainers and you can see the report. You need a GitHub account.

It helps to include:

- what an attacker can do, and what they need for it (a program running on SDOS, a file, a device, the network);
- the steps or a small program that shows it;
- the platform (`x86_64`, `i686` or `arm32`), the commit, and whether it was QEMU or a real computer;
- the crash screen or a log, if there is one. Remove passwords and other private data first.

SDOS is a hobby project, so there is no promised response time and no reward for reports. Please give us time to fix
the problem before you publish it.

## Supported versions

Only the newest state of the `master` branch gets fixes.

## What is known already

SDOS does not yet hold every program that attacks it on purpose: only on x86_64 and i686 (with PAE, in processors since 1995) programs cannot reach each other's memory
or that of the kernel, and ring 0 programs can do everything. The section on what is still open in `docs/appdev/rings.html` lists the known gaps.
A report is still welcome when it shows a gap that is not on that list, or a way to fix one that is.

Of particular interest is everything that works **without** a hostile program already running: over the network (TLS,
HTTP, SSH, FTP, Wi-Fi), from a file, a web page, a disk or a USB device, or past the login screen.

## Code from other projects

If the problem is in a project in `vendor/` and is there without SDOS too, please report it to that project. Tell us as
well if SDOS needs a newer version of it.
