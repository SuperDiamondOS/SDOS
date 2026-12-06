"""Build an RX port and bounded TX gain setup from pinned Broadcom LCN code.

Only the named initialization/tuning/gain roots and local dependencies are
included. No calibration tone, TX sample playback, or Linux networking code is
linked. TX gain setup is explicitly invoked by CONNECT, never by SCAN.
Upstream source files remain unchanged.
"""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parents[1] / "upstream" / "phy"
out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
source = (root / "phy_lcn.c").read_text()
# RX-only: omit TX gain/power tables and forced transmit-power selection.
# These blocks do not initialize receiver gain, channel, or RF switch tables.
for old in ["\tif (!(pi->sh->boardflags & BFL_FEM))\n\t\twlc_lcnphy_set_tx_pwr_by_index(pi, 52);",
            "\twlc_lcnphy_load_rfpower(pi);",
            "\tif (CHSPEC_IS2G(pi->radio_chanspec)) {\n\t\tif (pi->sh->boardflags & BFL_FEM)\n\t\t\twlc_lcnphy_load_tx_gain_table(\n\t\t\t\tpi,\n\t\t\t\tdot11lcnphy_2GHz_extPA_gaintable_rev0);\n\t\telse\n\t\t\twlc_lcnphy_load_tx_gain_table(\n\t\t\t\tpi,\n\t\t\t\tdot11lcnphy_2GHz_gaintable_rev0);\n\t}"]:
    if source.count(old) != 1:
        raise ValueError("Pinned LCN source changed: RX-only adaptation needs review")
    source = source.replace(old, "/* SDOS RX-only: transmit power setup omitted. */")
pattern = re.compile(r"^(?:(?:static\s+)?(?:inline\s+)?(?:void|bool|int|u8|s8|u16|s16|u32|s32)\s+)(\w+)\s*\([^;{}]*\)\s*\{", re.M)
functions = {}
for match in pattern.finditer(source):
    level, end = 1, match.end()
    while level:
        level += (source[end] == "{") - (source[end] == "}")
        end += 1
    functions[match[1]] = (source[match.start():end], match.start())
roots = ["wlc_lcnphy_baseband_init", "wlc_lcnphy_radio_init",
         "wlc_lcnphy_afe_clk_init", "wlc_lcnphy_set_chanspec_tweaks",
         "wlc_lcnphy_radio_2064_channel_tune_4313",
         "wlc_lcnphy_toggle_afe_pwdn", "wlc_lcnphy_load_tx_iir_filter",
         "wlc_lcnphy_load_tx_gain_table", "wlc_lcnphy_set_tx_gain",
         "wlc_lcnphy_set_tx_gain_override", "wlc_lcnphy_set_pa_gain",
         "wlc_lcnphy_set_bbmult"]
selected = set()
pending = roots[:]
while pending:
    name = pending.pop()
    if name in selected:
        continue
    if name not in functions:
        raise ValueError("Missing LCN function: " + name)
    selected.add(name)
    pending += [n for n in re.findall(r"\b(\w+)\s*\(", functions[name][0])
                if n in functions and n not in selected]
for name in selected:
    if any(word in name for word in ("tone", "samples", "calib", "papd_cal")):
        raise ValueError("Transmit calibration reached from RX-only roots: " + name)
ordered = sorted(selected, key=lambda n: functions[n][1])
strip_includes = lambda s: re.sub(r"^#include[^\n]*\n", "", s, flags=re.M)
prefix = strip_includes(source[:min(v[1] for v in functions.values())])
body = prefix + "\n" + "\n".join(functions[n][0].split("{")[0].strip()+";" for n in ordered)
body += "\n" + "\n\n".join(functions[n][0] for n in ordered)
# The upstream expression left-shifts a negative integer (undefined in C).
body = body.replace("-9 << 8", "-(9 << 8)")
body = body.replace("for (idx = 0; idx < l; idx++)", "for (idx = 0; idx < (uint)l; idx++)")
(out / "lcn_rx.inc").write_text(body)
(out / "lcn_tables.inc").write_text(strip_includes((root / "phytbl_lcn.c").read_text()))
(out / "lcn_tables_decl.inc").write_text(strip_includes((root / "phytbl_lcn.h").read_text()))
(out / "lcn_state.inc").write_text(strip_includes((root / "phy_lcn.h").read_text()))
(out / "lcn_radio.inc").write_text(strip_includes((root / "phy_radio.h").read_text()))
print("LCN RX / low-gain TX port:", len(selected), "upstream functions")
print(" ".join(ordered))
