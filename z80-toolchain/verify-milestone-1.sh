#!/usr/bin/env bash
set -euo pipefail

export PATH="$HOME/.local/node22/bin:$HOME/.local/bin:$PATH"

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
INC_DIR="$SCRIPT_DIR/inc"
COUNTER_ASM="$SCRIPT_DIR/examples/counter.asm"
TI84_ROM="${TI84_ROM:-$HOME/.local/share/ti84emu/ti84plus.rom}"

if [[ -n "${TI84EMU:-}" ]]; then
  EMU_BIN="$TI84EMU"
elif [[ -x "$REPO_ROOT/build/ti84emu/ti84emu" ]]; then
  EMU_BIN="$REPO_ROOT/build/ti84emu/ti84emu"
else
  EMU_BIN="ti84emu"
fi

for cmd in spasm "$EMU_BIN" python3; do
  if ! command -v "$cmd" >/dev/null 2>&1; then
    echo "ERROR: '$cmd' not found on PATH ($PATH)." >&2
    exit 1
  fi
done

if [[ ! -f "$COUNTER_ASM" ]]; then
  echo "ERROR: counter.asm not found: $COUNTER_ASM" >&2
  exit 1
fi

if [[ ! -d "$INC_DIR" ]]; then
  echo "ERROR: include directory not found: $INC_DIR" >&2
  exit 1
fi

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

OUT_8XP="$WORK_DIR/counter.8xp"
OUT_LST="$WORK_DIR/counter.lst"
OUT_PNG="$WORK_DIR/checkpoint1.png"

echo "==> [1/2] Assembling $COUNTER_ASM -> $OUT_8XP"
spasm -I "$INC_DIR" -T "$COUNTER_ASM" "$OUT_8XP"

if [[ ! -s "$OUT_8XP" ]]; then
  echo "ERROR: spasm did not produce a non-empty .8xp file." >&2
  exit 1
fi

python3 - "$OUT_8XP" "$OUT_LST" <<'EOF'
import re
import struct
import sys

xp_path, lst_path = sys.argv[1], sys.argv[2]
with open(xp_path, "rb") as fh:
    data = fh.read()

if len(data) < 76:
    sys.exit(f"ERROR: .8xp too short ({len(data)} bytes)")
if data[:11] != b"**TI83F*\x1a\x0a\x00":
    sys.exit(f"ERROR: bad TI83F signature: {data[:11]!r}")

data_len = struct.unpack_from("<H", data, 53)[0]
if data_len != len(data) - 57:
    sys.exit(f"ERROR: data length mismatch (header={data_len}, actual={len(data) - 57})")

entry_hdr_len, var_data_len, var_type = struct.unpack_from("<HHB", data, 55)
if var_type not in (0x05, 0x06):
    sys.exit(f"ERROR: unexpected var_type 0x{var_type:02X}")

var_name = data[60:68].split(b"\x00", 1)[0].decode("ascii", errors="replace")
var_data_off = 55 + 2 + entry_hdr_len + 2
var_data = data[var_data_off:-2]
if len(var_data) != var_data_len:
    sys.exit(f"ERROR: var_data length mismatch (header={var_data_len}, actual={len(var_data)})")

prog_size = struct.unpack_from("<H", var_data, 0)[0]
payload = var_data[2:]
if prog_size != len(payload):
    sys.exit(f"ERROR: prog_size mismatch (word={prog_size}, actual={len(payload)})")
if payload[:2] != b"\xbb\x6d":
    sys.exit(f"ERROR: missing BB 6D prefix (got {payload[:2].hex()})")

stored_csum = struct.unpack_from("<H", data, len(data) - 2)[0]
calc_csum = sum(data[55:-2]) & 0xFFFF
if stored_csum != calc_csum:
    sys.exit(f"ERROR: checksum mismatch (stored=0x{stored_csum:04X}, actual=0x{calc_csum:04X})")

# Verify listing shows BB 6D at $9D93 and first instruction at $9D95.
with open(lst_path, "r", encoding="utf-8", errors="replace") as fh:
    lst = fh.read()

if not re.search(r"00:9D93\s+BB 6D", lst):
    sys.exit("ERROR: listing missing BB 6D at 00:9D93")
if not re.search(r"00:9D95\s+FD CB 0D CE", lst):
    sys.exit("ERROR: listing missing expected first opcode (set appTextSave, (iy+appFlags)) at 00:9D95")

print(f"OK: {var_name}.8xp ({len(data)} bytes, type=0x{var_type:02X}, payload={len(payload)}B, csum=0x{stored_csum:04X}, entry=$9D95)")
EOF

if [[ ! -f "$TI84_ROM" ]]; then
  echo "SKIP: TI-84+ ROM not found at $TI84_ROM (set TI84_ROM to run live checkpoints)."
  exit 0
fi

echo "==> [2/2] Running live TI-84+ OS 2.55MP end-to-end checkpoints via Silent Link"
JSON_OUT="$WORK_DIR/run.json"

"$EMU_BIN" --quiet --json --rom "$TI84_ROM" \
  --run-ms 1000 --key ON --run-ms 2500 --key CLEAR --run-ms 1000 \
  --load-mode link --load "$OUT_8XP" \
  --run-ms 400 \
  --key 2ND --run-ms 200 --key 0 --run-ms 500 \
  --key DOWN --run-ms 200 \
  --key DOWN --run-ms 200 \
  --key DOWN --run-ms 200 \
  --key DOWN --run-ms 200 \
  --key DOWN --run-ms 200 \
  --key DOWN --run-ms 200 \
  --key ENTER --run-ms 400 \
  --key PRGM --run-ms 500 \
  --key ENTER --run-ms 500 \
  --key ENTER --run-ms 800 \
  --screen-png "$OUT_PNG" \
  --screen-text --mem 9872:1 \
  --key UP --run-ms 400 \
  --key UP --run-ms 400 \
  --screen-text --mem 9872:1 \
  --key DOWN --run-ms 400 \
  --screen-text --mem 9872:1 \
  --key CLEAR --run-ms 600 \
  --screen-text --regs >"$JSON_OUT"

python3 - "$JSON_OUT" "$OUT_PNG" <<'EOF'
import json
import struct
import sys
import zlib

json_path, png_path = sys.argv[1], sys.argv[2]
with open(json_path, "r", encoding="utf-8") as fh:
    events = json.load(fh)["results"]

# Check PNG exists, is valid 96x64 PNG, and contains non-uniform pixels (non-blank).
with open(png_path, "rb") as fh:
    png = fh.read()
if len(png) < 64 or png[:8] != b"\x89PNG\r\n\x1a\n":
    sys.exit("ERROR: invalid or missing PNG screenshot")
ihdr_w, ihdr_h = struct.unpack_from(">II", png, 16)
if (ihdr_w, ihdr_h) != (96, 64):
    sys.exit(f"ERROR: PNG dimensions {ihdr_w}x{ihdr_h} != 96x64")

idat = bytearray()
pos = 8
while pos + 8 <= len(png):
    clen, ctype = struct.unpack_from(">I4s", png, pos)
    if ctype == b"IDAT":
        idat.extend(png[pos + 8 : pos + 8 + clen])
    pos += 12 + clen
raw_rows = zlib.decompress(bytes(idat))
if len(set(raw_rows)) <= 2:
    sys.exit("ERROR: PNG screenshot appears blank (uniform pixel data)")

screens = [e for e in events if e.get("type") == "screen_text"]
mems = [e for e in events if e.get("type") == "mem"]
regs = [e for e in events if e.get("type") == "regs"]
loads = [e for e in events if e.get("type") == "load"]

if len(loads) != 1 or not loads[0].get("ok") or loads[0].get("var_name") != "COUNTER":
    sys.exit(f"ERROR: unexpected load result: {loads!r}")
if len(screens) != 4:
    sys.exit(f"ERROR: expected 4 screen_text snapshots, got {len(screens)}")
if len(mems) != 3:
    sys.exit(f"ERROR: expected 3 mem dumps, got {len(mems)}")
if len(regs) != 1:
    sys.exit(f"ERROR: expected 1 regs snapshot, got {len(regs)}")

def check_rows(idx, label, expected_row1):
    rows = [r.rstrip() for r in screens[idx]["rows"]]
    if rows[0] != "HI TI-84+" or rows[1] != expected_row1 or rows[2] != "UP/DN CLEAR":
        sys.exit(f"ERROR: {label} screen mismatch: {rows[:3]!r}")

def mem_byte(idx):
    hex_str = mems[idx]["hex"].strip()
    return int(hex_str, 16)

# Checkpoint 1: Initial launch (COUNT: 0, $9872 == 0x00, non-blank 96x64 PNG)
check_rows(0, "Checkpoint 1", "COUNT: 0")
if mem_byte(0) != 0x00:
    sys.exit(f"ERROR: Checkpoint 1 $9872 = 0x{mem_byte(0):02X} (expected 0x00)")
print("PASS [1/4] Initial launch: HI TI-84+ / COUNT: 0 / UP/DN CLEAR, $9872=0x00, PNG=96x64 (non-blank)")

# Checkpoint 2: UP, UP -> COUNT: 2, $9872 == 0x02
check_rows(1, "Checkpoint 2", "COUNT: 2")
if mem_byte(1) != 0x02:
    sys.exit(f"ERROR: Checkpoint 2 $9872 = 0x{mem_byte(1):02X} (expected 0x02)")
print("PASS [2/4] UP x2: COUNT: 2, $9872=0x02")

# Checkpoint 3: DOWN -> COUNT: 1, $9872 == 0x01
check_rows(2, "Checkpoint 3", "COUNT: 1")
if mem_byte(2) != 0x01:
    sys.exit(f"ERROR: Checkpoint 3 $9872 = 0x{mem_byte(2):02X} (expected 0x01)")
print("PASS [3/4] DOWN x1: COUNT: 1, $9872=0x01")

# Checkpoint 4: CLEAR -> clean return to TI-OS (IY=89F0 intact, SP=FFE5 balanced, no ERR: on screen)
r = regs[0]
screen_joined = "\n".join(screens[3]["rows"])
if "ERR:" in screen_joined:
    sys.exit(f"ERROR: Checkpoint 4 ERR: found on screen:\n{screen_joined}")
if int(r["IY"], 16) != 0x89F0:
    sys.exit(f"ERROR: Checkpoint 4 IY corrupted: 0x{r['IY']} (expected 89F0)")
if int(r["SP"], 16) != 0xFFE5:
    sys.exit(f"ERROR: Checkpoint 4 SP unexpected: 0x{r['SP']} (expected FFE5)")
print(f"PASS [4/4] CLEAR exit: PC={r['PC']} SP={r['SP']} IY={r['IY']} (clean TI-OS return, no ERR:)")
EOF

echo "==> Milestone 1 verification PASSED"
