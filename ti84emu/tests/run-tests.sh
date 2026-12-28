#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
EMU="${EMU:-$SCRIPT_DIR/../build/ti84emu}"

if [[ ! -x "$EMU" ]]; then
  echo "ERROR: ti84emu binary not found at $EMU" >&2
  exit 1
fi

echo "[1/8] Generating synthetic open-source Z80 test ROMs and .8xp..."
python3 "$SCRIPT_DIR/gen_test_roms.py"

BASIC_ROM="$SCRIPT_DIR/basic_test.rom"
KEYPAD_ROM="$SCRIPT_DIR/keypad_test.rom"
TEST_8XP="$SCRIPT_DIR/test_prog.8xp"
OUT_PBM="$SCRIPT_DIR/out_screen.pbm"
OUT_PNG="$SCRIPT_DIR/out_screen.png"

echo "[2/8] Testing --list-keys and --help..."
"$EMU" --help | grep -q "ti84emu"
"$EMU" --list-keys --json | python3 -c '
import json, sys
data = json.load(sys.stdin)
names = {k["name"] for k in data["keys"]}
for req in ("UP", "DOWN", "LEFT", "RIGHT", "ENTER", "2ND", "CLEAR", "ON"):
    assert req in names, f"missing key {req}"
print(f"  OK: {len(names)} hardware keys listed")
'

echo "[3/8] Testing CPU execution, breakpoint halt, regs, textShadow (\$8508), PBM/PNG capture..."
"$EMU" --quiet --rom "$BASIC_ROM" \
  --break 0080 \
  --run-cycles 50000 \
  --regs \
  --screen-text \
  --screen-pbm "$OUT_PBM" \
  --screen-png "$OUT_PNG" \
  --mem C100:10 \
  --json | python3 -c '
import json, sys
doc = json.load(sys.stdin)
assert doc["ok"] is True
res = {r["type"]: r for r in doc["results"] if "type" in r}
run = res["run"]
assert run["stop"] == "breakpoint", f"expected breakpoint stop, got {run}"
assert run["PC"] == "0080", f"expected PC=0080, got {run}"

regs = res["regs"]
assert regs["BC"] == "1234", regs
assert regs["DE"] == "5678", regs
assert regs["HL"] == "9ABC", regs
assert regs["IX"] == "BEEF", regs
assert regs["IY"] == "CAFE", regs
assert regs["AF"][:2] == "42", regs

scr = res["screen_text"]
assert scr["addr"] == "8508", scr
assert scr["rows"][0].startswith("HELLO TI-84+!"), scr["rows"]
assert scr["rows"][1].startswith("ROW 2 OK"), scr["rows"]

mem = res["mem"]
assert "RAM_MARK_42" in mem["ascii"], mem
print("  OK: breakpoint @ 0080, regs exact, textShadow $8508 rows verified, RAM dump verified")
'

echo "[4/8] Verifying 96x64 PBM and PNG image headers and non-blank pixels..."
python3 - "$OUT_PBM" "$OUT_PNG" << 'EOF'
import struct, sys
from pathlib import Path

pbm = Path(sys.argv[1]).read_bytes()
header_end = pbm.find(b"\n", pbm.find(b"\n") + 1) + 1
header = pbm[:header_end].decode("ascii")
assert header == "P4\n96 64\n", f"bad PBM header: {header!r}"
pixels = pbm[header_end:]
assert len(pixels) == (96 // 8) * 64, f"bad PBM size: {len(pixels)}"
assert any(b != 0 for b in pixels), "PBM image is completely blank!"

png = Path(sys.argv[2]).read_bytes()
assert png[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
w, h, bit_depth, color_type = struct.unpack(">IIBB", png[16:26])
assert (w, h, bit_depth, color_type) == (96, 64, 8, 0), f"bad PNG IHDR: {(w, h, bit_depth, color_type)}"
print(f"  OK: PBM P4 96x64 ({len(pixels)}B, non-blank) and PNG 96x64 8-bit gray ({len(png)}B)")
EOF

echo "[5/8] Testing Flash & RAM byte/ASCII search..."
"$EMU" --quiet --rom "$BASIC_ROM" \
  --run-cycles 50000 \
  --search "FLASH_MARK_P2" \
  --search-hex "DEADBEEF" \
  --search "RAM_MARK_42" \
  --json | python3 -c '
import json, sys
doc = json.load(sys.stdin)
searches = [r for r in doc["results"] if r["type"] == "search"]
assert len(searches) == 3

s_flash = searches[0]
assert any(m["kind"] == "flash" and m["page"] == "02" and m["offset"] == "0100" for m in s_flash["matches"]), s_flash

s_hex = searches[1]
assert any(m["kind"] == "flash" and m["page"] == "03" and m["offset"] == "0200" for m in s_hex["matches"]), s_hex

s_ram = searches[2]
assert any(m["kind"] == "ram" and m["offset"] == "0100" for m in s_ram["matches"]), s_ram
print("  OK: Flash page 02/03 ASCII & hex search + RAM marker search verified")
'

echo "[6/8] Testing hardware keypad port \$01 (single press, release, simultaneous chord)..."
"$EMU" --quiet --rom "$KEYPAD_ROM" \
  --run-cycles 10000 \
  --screen-text \
  --key-down UP \
  --run-cycles 10000 \
  --screen-text \
  --key-down 2ND \
  --run-cycles 10000 \
  --screen-text \
  --key-up UP \
  --key-up 2ND \
  --run-cycles 10000 \
  --screen-text \
  --json | python3 -c '
import json, sys
doc = json.load(sys.stdin)
screens = [r["rows"][0][:5] for r in doc["results"] if r["type"] == "screen_text"]
assert screens == [".....", "U....", "U...2", "....."], f"unexpected key sequence screens: {screens}"
print(f"  OK: keypad port $01 sequence verified: {screens}")
'

echo "[7/8] Testing .8xp loading (pure-C TI-83F parser -> \$9D95 userMem)..."
"$EMU" --quiet --rom "$BASIC_ROM" \
  --load "$TEST_8XP" \
  --mem 9D95:5 \
  --json | python3 -c '
import json, sys
doc = json.load(sys.stdin)
res = {r["type"]: r for r in doc["results"] if "type" in r}
ld = res["load"]
assert ld["ok"] is True and ld["is_asm"] is True and ld["load_addr"] == "9D95", ld
mem = res["mem"]
assert mem["hex"] == "3E99D300C9", f"unexpected userMem payload: {mem}"
print("  OK: .8xp AsmPrgm parsed and loaded to $9D95 (3E99D300C9)")
'

echo "[8/8] Testing malformed files, directories, error handling & valid JSON regressions..."
python3 - "$EMU" "$BASIC_ROM" << 'EOF'
import json, os, subprocess, sys, tempfile
from pathlib import Path

emu, rom = sys.argv[1], sys.argv[2]

def expect_clean_json_error(args, desc):
    proc = subprocess.run([emu, "--quiet", "--rom", rom, *args, "--json"],
                          capture_output=True, text=True)
    assert proc.returncode != 0, f"{desc}: expected non-zero rc, got 0"
    assert proc.returncode not in (134, -6) and proc.returncode > 0, f"{desc}: crashed with rc={proc.returncode}"
    doc = json.loads(proc.stdout)
    assert doc.get("ok") is False, f"{desc}: expected ok=false, got {doc}"
    print(f"  OK: {desc} (rc={proc.returncode}, valid JSON)")

expect_clean_json_error(["--load", "/nonexistent/foo.8xp"], "missing .8xp")
expect_clean_json_error(["--load", "/nonexistent/foo.8xk"], "missing .8xk")
expect_clean_json_error(["--run-cycles", "100", "--break", "ZZZ"], "invalid --break after --run-cycles")
expect_clean_json_error(["--search", ""], "empty --search")
expect_clean_json_error(["--run-cycles", "-5"], "negative --run-cycles")
expect_clean_json_error(["--mem", "0:20000"], "oversized --mem (>65536)")

with tempfile.TemporaryDirectory() as td:
    p = Path(td)
    for ext in ("8xp", "8xk"):
        empty = p / f"empty.{ext}"
        empty.write_bytes(b"")
        expect_clean_json_error(["--load", str(empty)], f"0-byte .{ext}")

        garbage = p / f"garbage.{ext}"
        garbage.write_bytes(os.urandom(120))
        expect_clean_json_error(["--load", str(garbage)], f"120-byte garbage .{ext}")

        d = p / f"adir.{ext}"
        d.mkdir()
        expect_clean_json_error(["--load", str(d)], f"directory .{ext}")

    trunc_8xp = p / "trunc.8xp"
    trunc_8xp.write_bytes(b"**TI83F*\x1a\x0a\x00" + b"X" * 30)
    expect_clean_json_error(["--load", str(trunc_8xp)], "truncated header .8xp")

    trunc_8xk = p / "trunc.8xk"
    trunc_8xk.write_bytes(b"**TIFL**" + b"X" * 20)
    expect_clean_json_error(["--load", str(trunc_8xk)], "truncated header .8xk")
EOF

echo "ALL 8 TESTS PASSED!"
