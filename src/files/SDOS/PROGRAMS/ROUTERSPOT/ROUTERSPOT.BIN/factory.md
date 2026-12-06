# ROUTERSPOT Factory Settings

## Build Contract

`build.conf` selects the unit-owned `build/factory.py` through the generic
`SDOS_GENERATOR` hook. `Builder.unit()` evaluates the hook after linking, even
when all compiled objects are cached. Full and focused unit builds both register
stock in `builder.installed` and the label in `builder.artifact_outputs`, so the
updated `tests/ezboot_build.py --unit ... --install` flow installs both through
its shared artifact-install step. `--plan` and `--kernel-only` do not generate credentials.
Nothing is added to generic volume-layout code, and this hook never writes a
physical device. Package the staged filesystem using the normal image tools.

For profile `<arch>` or `arm32/<board>`, the build produces:

- `dist/<profile>/filesystem/home/_system/AppData/routerspot/stock_settings.json`
- `dist/<profile>/artifacts/routerspot/factory-label.txt`

The label uses a dedicated non-filesystem `artifact_outputs` staging map.
`Builder.install_artifacts()` is shared by the full and focused installers.
Artifacts do not clutter bootloader output and are not included in images.

Only stock settings enter the filesystem install manifest. The hook never
creates, reads, replaces, or deletes runtime `config.json`, its recovery files,
or remembered-device state. Normal rebuilds preserve these unmanaged files.
The app owns copying stock to runtime on first use and restoring it on reset.
Stock credentials are generated at build time, not at boot or reset.

## Persistent Credentials

The persistent cache is **outside `build` and `dist`**, at:

```text
<project>/.factory-cache/<profile>/<selection>/SDOS/PROGRAMS/ROUTERSPOT/ROUTERSPOT.BIN/<identity>/
  stock_settings.json
  factory-label.txt
```

`<selection>` is `base`, or `expansions-<SHA256 of ordered expansion names joined
by semicolons>`. `<identity>` is `default`, or `custom-<SHA256 of the resolved
factory input path>`. The project root is `SDOS_PROJECT_ROOT` for source-overlay
builds, not the disposable source view. Architecture, ARM board, expansion
selection, and distinct factory input paths therefore have distinct caches.

The cache is ignored by Git. Preserve it and back it up securely: deleting
`build` or `dist` does not change credentials, but deleting this cache does.
For portable, reproducible manufacturing across hosts or renamed input paths,
save the full generated stock JSON securely and provide it as an explicit input,
including its password. Moving a custom input path selects a new identity.

Missing passwords are generated once using `secrets.token_hex(12)` (24 lowercase
hex characters, 96 random bits). Rebuilds reuse the cached password, even after
noncredential input fields change. An explicit new password intentionally
replaces it; later omission keeps that replacement. SSID defaults to `SDOS Router`
and is never randomized. Other omitted fields take the defaults below, not
previous overrides. Corrupt or incomplete caches fail closed without rotation.

Writes use atomic replacement. A per-identity exclusive lock prevents concurrent
generation from choosing two initial passwords. After a crashed generator, remove
its `.generation.lock` only after confirming no generator is still running.
New cache identity directories use POSIX mode `0700`, and cache files use `0600`.
On Windows, restrict the cache, inputs, image staging, and labels with appropriate
NTFS ACLs (or protected storage); POSIX bits do not establish Windows ACLs.
Do not publish these files or include real credentials in source control.

**Identical flashed copies of one image share the same stock password.** This
generator does not personalize devices at boot. For per-device manufacturing,
use a distinct factory JSON path per serial number and archive its generated
stock JSON and label with the corresponding image. Prefer explicit per-device
SSID/password values when images must be reproducible on another build host.
Finish each image/label pair before staging the next device in the same profile.

## Factory Input

Set `ROUTERSPOT_FACTORY_SETTINGS` to a JSON file. Relative paths resolve against
the project root, including with source expansions. An explicit missing or
invalid input fails the build; it does not fall back to defaults. UTF-8 with or
without a BOM is accepted, including PowerShell-produced files. Unknown keys,
duplicate keys, nonobjects, JSON booleans in numeric fields, and invalid types
are rejected. Inputs are never modified.

Example partial input for a locked, Ethernet-only router, with port 1 as input
and port 2 as output (omit the password to generate and cache one):

```json
{
  "ssid": "SDOS Appliance 001",
  "router_mode": "ROUTER",
  "mode_locked": 1,
  "ethernet_locked": 1,
  "wan_port": 1,
  "lan_ports": 2,
  "wifi_enabled": 0
}
```

From the project root in the build's POSIX environment:

```sh
ROUTERSPOT_FACTORY_SETTINGS=/secure/manufacturing/device-001.json sh build.sh --arch i686
```

In PowerShell, use `$env:ROUTERSPOT_FACTORY_SETTINGS = 'E:\secure\device-001.json'`
for the standalone Windows Python generator. If invoking a WSL build, supply a
Linux-visible path in the WSL process environment; Windows environment variables
and drive paths are not automatically suitable for that process.

For a headless, generator-only staging pass on Windows (no compiler or WSL):

```powershell
py -3.13 -B src/files/SDOS/PROGRAMS/ROUTERSPOT/ROUTERSPOT.BIN/build/factory.py `
  --cache-dir .factory-cache/i686/base/SDOS/PROGRAMS/ROUTERSPOT/ROUTERSPOT.BIN `
  --dist dist/i686
```

This uses the same base/i686 cache as the full build. For another profile or
expansion selection, use its corresponding cache and staging paths. The CLI
prints output paths only, never passwords. It does not compile or package an OS,
and it does not update the full build's filesystem manifest.

## Schema And Validation

The output retains all 16 version-1 fields, plus numeric `mode_locked` and
`ethernet_locked`. The app parser must accept both optional flags, defaulting
missing flags to zero for legacy files. The generator always writes both.

| Field | Default |
| --- | --- |
| `version` | `1` |
| `setup_complete` | `0` |
| `kdf_rounds` | `600000` |
| `device_epoch` | `1` |
| `router_mode` | `"ROUTER"` |
| `wan_port` | `4294967295` (AUTO) |
| `lan_ports` | `0` |
| `wifi_enabled` | `1` |
| `address` | `"192.168.8.1"` |
| `ssid` | `"SDOS Router"` |
| `wifi_password` | Generated 24-character hex password |
| `wifi_mode` | `1` (PASSWORD) |
| `channel` | `0` (automatic) |
| `admin_salt` | 32 zero hex characters |
| `admin_pbkdf2_sha256` | 64 zero hex characters |
| `port_macs` | 96 zero hex characters |
| `mode_locked` | `0` |
| `ethernet_locked` | `0` |

Version, setup state, KDF rounds, epoch, and admin salt/verifier must retain their
factory defaults. No root admin password/hash or setup secret is provisioned.
The label is for stock network access, not authentication to the admin UI.
It includes SSID, password, enabled/security mode, router mode, configured address,
lock flags, and a SHA-256 of the exact stock JSON so manufacturing can pair them.
For OPEN/OTP modes a printed stored password is not necessarily the active
connection method; check the mode and enabled fields. Runtime setup requirements
remain the app's responsibility; the label does not bypass them.

`wan_port` is NONE=0, AUTO=4294967295, or discovery ID 1-8. `lan_ports` is an
8-bit mask, where bit 0 is port 1. An explicit input port cannot also be an
output. `wifi_enabled=0` requires `lan_ports>0`. NODE requires Wi-Fi enabled,
no LAN outputs, and a nonzero input selection. AUTO input selection is resolved
by the runtime; the generator cannot know the hardware inventory.

`port_macs` is eight concatenated six-byte MAC slots. Zero slots are preserved
for the app's first-load binding of selected discovery IDs to available MACs;
the app commits bound stock before runtime config and does not rebind later.
The generator never detects hardware or changes a password during MAC binding.
If manufacturing supplies MACs, it must ensure they match the target device.

SSID is 1-32 printable ASCII characters. Passwords are 8-63 printable ASCII
characters or exactly 64 hex digits; empty is allowed only for OPEN=0 or OTP=2.
PASSWORD=1 requires a valid password even when Wi-Fi is disabled. Channel is
0-11. ROUTER addresses must be RFC1918, exclude host octets 0/255 and the DHCP
range 100-163, and obey the same IPv4 host limits as the runtime validator.
Lock flags are exactly 0/1; enforcement belongs to the app, not the build hook.

## Hook And Tests

`SDOS_GENERATOR` names a Python hook relative to its owning unit. The hook exports
`generate(cache_dir, env)` returning `filesystem` and `artifacts` mappings of
relative POSIX destinations to existing files inside that unit's cache. The
generic dispatcher validates paths and duplicate generated destinations; only
selected units participate. Filesystem output uses the existing installer, while
artifacts use the dedicated `artifact_outputs` map outside the filesystem.
This makes the contract usable by other units without hardcoding their paths.

```powershell
py -3.13 -B src/build/tests/test_factory_settings.py
```

These tests exercise the actual generation hook and filesystem installer with
compilation stubbed out, plus validation, stable rebuilds, deletion of disposable
build/output trees, profile isolation, atomic-write failure, preserved runtime
files, and the standalone CLI. They do not touch production caches or devices.

The app-parser fixture is
`src/build/tests/fixtures/routerspot_stock_settings.json`: all 18 fields, both
locks enabled, Ethernet-only ROUTER, port 1 input/port 2 output, zero MAC slots,
and a deliberately public test-only password. **Never use this fixture for a
production image.** C app/parser changes and their tests are separate work.
