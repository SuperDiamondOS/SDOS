# BATTERY.LIB

Real AML-backed ACPI battery snapshots, not a table-signature heuristic or a
hardcoded Lenovo EC register map. Exports `battery_api()` (ABI 1) and
`battery_read(api, index, out, sizeof(*out))`. Close the library after a read;
all interpreter allocations and namespace objects are released per query.

`BATTERY [INFO] [0-9] [-o /battery.txt]` reports percentage relative to last
full capacity, charging/discharging/critical flags, AC-online state, capacity,
rate, voltage, cycles, model, serial, chemistry and manufacturer. Unknown ACPI
values remain unknown. A zero charging flag is not proof of a full battery.

The first backend discovers the BIOS RSDP, evaluates DSDT/SSDT with uACPI 3.0.0,
and queries PNP0C0A / ACPI0003 devices. PNP0C09 ECs are found by their declared
I/O resources and served with bounded polled byte transactions. No SCI is
installed and no global `_INI`, sleep, charge-threshold or charge-control
operation is requested. AML can perform the accesses needed by firmware's
read methods. ECs requiring a global-lock/SCI handshake are explicitly refused
for now. EFI-only RSDP handoff and SMBus/GenericSerialBus OpRegions are not yet
implemented. These are reported as unsupported, not fabricated battery data.

The library also has `acpi_power_off(api, why, size)`, used by `POWER SHUTDOWN` and
the desktop's Shut down: `\_PTS(5)`, then `\_S5` into the PM1 control registers. It
runs all `_INI` methods and enters ACPI mode first, as any ACPI system does at boot.
It needs a BIOS start; after EFI boots the kernel shows its old message.

QEMU normally has no battery. `tests/battery_fixture.asl` supplies synthetic
ACPI devices to test both `_BIX` and `_BIF`, charging, unknown values and an
empty bay. Physical Lenovo EC operation still requires laptop verification.
