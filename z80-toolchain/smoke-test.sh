#!/usr/bin/env bash
set -euo pipefail

export PATH="$HOME/.local/bin:$PATH"

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
EXAMPLE_ASM="$SCRIPT_DIR/examples/hello.asm"

if ! command -v spasm >/dev/null 2>&1; then
  echo "ERROR: 'spasm' not found on PATH ($PATH)." >&2
  echo "See $SCRIPT_DIR/README.md for build and install instructions." >&2
  exit 1
fi

if ! command -v rabbitsign >/dev/null 2>&1; then
  echo "ERROR: 'rabbitsign' not found on PATH ($PATH)." >&2
  echo "Install with: sudo apt-get install rabbitsign" >&2
  exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
  echo "ERROR: 'python3' not found on PATH." >&2
  exit 1
fi

if [[ ! -f "$EXAMPLE_ASM" ]]; then
  echo "ERROR: Example source not found: $EXAMPLE_ASM" >&2
  exit 1
fi

echo "==> Checking rabbitsign"
rabbitsign --version | head -n 1

WORK_DIR="$(mktemp -d)"
trap 'rm -rf "$WORK_DIR"' EXIT

OUT_8XP="$WORK_DIR/hello.8xp"

echo "==> Assembling $EXAMPLE_ASM -> $OUT_8XP"
spasm -N -T "$EXAMPLE_ASM" "$OUT_8XP"

if [[ ! -s "$OUT_8XP" ]]; then
  echo "ERROR: spasm did not produce a non-empty .8xp file." >&2
  exit 1
fi

echo "==> Validating .8xp header, BB 6D prefix, and 16-bit checksum"
python3 - "$OUT_8XP" <<'EOF'
import struct
import sys

path = sys.argv[1]
with open(path, "rb") as fh:
    data = fh.read()

# Standard TI-83+/84+ .8xp layout:
#   0..7   : "**TI83F*" signature (8 bytes)
#   8..10  : further signature 0x1A, 0x0A, 0x00 (3 bytes)
#   11..52 : comment field (42 bytes)
#   53..54 : length of data section (uint16 LE)
#   55..-3 : variable entry/entries
#   -2..-1 : 16-bit checksum = sum(data[55:-2]) & 0xFFFF (uint16 LE)
if len(data) < 57 + 19:
    sys.exit(f"ERROR: .8xp file too short ({len(data)} bytes)")

magic = data[0:8]
if magic != b"**TI83F*":
    sys.exit(f"ERROR: bad magic bytes: {magic!r} (expected b'**TI83F*')")

sig2 = data[8:11]
if sig2 != b"\x1a\x0a\x00":
    sys.exit(f"ERROR: bad secondary signature: {sig2.hex()} (expected 1a0a00)")

data_len = struct.unpack_from("<H", data, 53)[0]
expected_data_len = len(data) - 57
if data_len != expected_data_len:
    sys.exit(f"ERROR: data length mismatch: header={data_len}, actual={expected_data_len}")

# Variable entry header (starting at offset 55):
#   0..1  : header length (0x000D for TI-83+/84+ or 0x000B for older TI-83)
#   2..3  : variable data length (uint16 LE)
#   4     : type ID (0x05 = program, 0x06 = protected program)
#   5..12 : 8-byte null-padded variable name
entry_off = 55
entry_hdr_len, var_data_len, var_type = struct.unpack_from("<HHB", data, entry_off)
if var_type not in (0x05, 0x06):
    sys.exit(f"ERROR: unexpected variable type 0x{var_type:02x} (expected 0x05 or 0x06)")

var_name = data[entry_off + 5 : entry_off + 13].split(b"\x00", 1)[0].decode("ascii", errors="replace")

# Variable data starts after (2 + entry_hdr_len + 2) bytes:
#   2 bytes entry_hdr_len field + entry_hdr_len bytes header + 2 bytes duplicate length word
# For TI-83+/84+ programs, the first 2 bytes of variable data are the little-endian
# program body size word, followed by the BB 6D asm token header and machine code.
var_data_off = entry_off + 2 + entry_hdr_len + 2
var_data = data[var_data_off : len(data) - 2]
if len(var_data) != var_data_len:
    sys.exit(f"ERROR: variable data length mismatch: var_header={var_data_len}, actual={len(var_data)}")

prog_size = struct.unpack_from("<H", var_data, 0)[0]
payload = var_data[2:]
if prog_size != len(payload):
    sys.exit(f"ERROR: program size word mismatch: word={prog_size}, actual={len(payload)}")

if payload[:2] != b"\xbb\x6d":
    sys.exit(f"ERROR: missing BB 6D asm token header (got {payload[:2].hex()})")

stored_checksum = struct.unpack_from("<H", data, len(data) - 2)[0]
calc_checksum = sum(data[55:-2]) & 0xFFFF
if stored_checksum != calc_checksum:
    sys.exit(
        f"ERROR: checksum mismatch: stored=0x{stored_checksum:04x}, calculated=0x{calc_checksum:04x}"
    )

print(f"OK: {path} ({len(data)} bytes)")
print(f"    signature : {magic.decode('ascii')} ({sig2.hex()})")
print(f"    program   : {var_name!r} (type=0x{var_type:02x}, payload={len(payload)} bytes)")
print(f"    asm header: {payload[:2].hex().upper()}")
print(f"    checksum  : 0x{stored_checksum:04X} (verified)")
EOF

echo "==> Smoke test PASSED"
