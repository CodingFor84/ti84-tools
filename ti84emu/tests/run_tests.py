#!/usr/bin/env python3
"""Cross-platform automated test suite for ti84emu (Linux, macOS, Windows).

Ports all 8 tests from the legacy run-tests.sh into pure Python 3 stdlib so
CTest runs identically across OSes with zero pip dependencies.
"""

from __future__ import annotations

import json
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def run_emu(emu: Path, args: list[str], *, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(emu), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=check,
    )


def paeth_predictor(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode_grayscale_png(png_bytes: bytes) -> tuple[int, int, int, int, bytes]:
    """Parse a non-interlaced 8-bit grayscale PNG using stdlib only."""
    if png_bytes[:8] != b"\x89PNG\r\n\x1a\n":
        raise AssertionError("bad PNG signature")

    pos = 8
    ihdr = None
    idat = bytearray()
    while pos + 8 <= len(png_bytes):
        length, ctype = struct.unpack_from(">I4s", png_bytes, pos)
        data = png_bytes[pos + 8 : pos + 8 + length]
        if ctype == b"IHDR":
            ihdr = struct.unpack(">IIBBBBB", data)
        elif ctype == b"IDAT":
            idat.extend(data)
        elif ctype == b"IEND":
            break
        pos += 12 + length

    if ihdr is None:
        raise AssertionError("missing PNG IHDR chunk")
    w, h, bit_depth, color_type, compression, flt, interlace = ihdr
    if (compression, flt, interlace) != (0, 0, 0):
        raise AssertionError(f"unexpected PNG flags: {(compression, flt, interlace)}")
    if (bit_depth, color_type) != (8, 0):
        raise AssertionError(f"expected 8-bit grayscale PNG, got bit_depth={bit_depth}, color_type={color_type}")

    raw = zlib.decompress(bytes(idat))
    stride = w  # 1 byte per pixel for 8-bit grayscale
    expected_len = h * (1 + stride)
    if len(raw) != expected_len:
        raise AssertionError(f"unexpected PNG raw length: {len(raw)} != {expected_len}")

    pixels = bytearray(w * h)
    in_pos = 0
    for y in range(h):
        ftype = raw[in_pos]
        in_pos += 1
        row_out = y * stride
        prev_out = (y - 1) * stride
        for x in range(stride):
            val = raw[in_pos]
            in_pos += 1
            a = pixels[row_out + x - 1] if x > 0 else 0
            b = pixels[prev_out + x] if y > 0 else 0
            c = pixels[prev_out + x - 1] if (x > 0 and y > 0) else 0
            if ftype == 0:
                recon = val
            elif ftype == 1:
                recon = (val + a) & 0xFF
            elif ftype == 2:
                recon = (val + b) & 0xFF
            elif ftype == 3:
                recon = (val + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                recon = (val + paeth_predictor(a, b, c)) & 0xFF
            else:
                raise AssertionError(f"unsupported PNG filter type {ftype}")
            pixels[row_out + x] = recon

    return w, h, bit_depth, color_type, bytes(pixels)


def is_clean_error_rc(rc: int) -> bool:
    """Reject 0, POSIX signal crashes (< 0 or 128+), and Windows NTSTATUS crashes."""
    return 0 < rc < 128


def main() -> int:
    script_dir = Path(__file__).resolve().parent
    if len(sys.argv) >= 2:
        emu = Path(sys.argv[1]).resolve()
    else:
        exe_name = "ti84emu.exe" if os.name == "nt" else "ti84emu"
        emu = script_dir.parent.parent / "build" / "ti84emu" / exe_name

    if not emu.is_file():
        print(f"ERROR: ti84emu binary not found at {emu}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="ti84emu_tests_") as td:
        tmp = Path(td)
        # Keep generated files inside a temporary directory so running CTest leaves no artifacts.
        print("[1/8] Generating synthetic open-source Z80 test ROMs and .8xp...")
        # gen_test_roms.py writes relative to its own directory; copy and run it in tmp.
        gen_src = (script_dir / "gen_test_roms.py").read_text(encoding="utf-8")
        gen_tmp = tmp / "gen_test_roms.py"
        gen_tmp.write_text(gen_src, encoding="utf-8")
        subprocess.run([sys.executable, str(gen_tmp)], check=True, cwd=str(tmp))

        basic_rom = tmp / "basic_test.rom"
        keypad_rom = tmp / "keypad_test.rom"
        halted_rom = tmp / "halted_test.rom"
        ocr_rom = tmp / "ocr_test.rom"
        crash_exc_rom = tmp / "crash_exc_test.rom"
        ram_cleared_rom = tmp / "ram_cleared_test.rom"
        test_8xp = tmp / "test_prog.8xp"
        out_pbm = tmp / "out_screen.pbm"
        out_png = tmp / "out_screen.png"
        out_sav = tmp / "test_state.sav"

        print("[2/8] Testing --list-keys and --help...")
        help_res = run_emu(emu, ["--help"])
        assert "ti84emu" in help_res.stdout, f"unexpected --help output: {help_res.stdout!r}"
        keys_res = run_emu(emu, ["--list-keys", "--json"])
        keys_data = json.loads(keys_res.stdout)
        names = {k["name"] for k in keys_data["keys"]}
        for req in ("UP", "DOWN", "LEFT", "RIGHT", "ENTER", "2ND", "CLEAR", "ON"):
            assert req in names, f"missing key {req}"
        print(f"  OK: {len(names)} hardware keys listed")

        print("[3/8] Testing CPU execution, breakpoint halt, regs, textShadow ($8508), PBM/PNG capture...")
        run_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--break", "0080",
                "--run-cycles", "50000",
                "--regs",
                "--screen-text",
                "--screen-pbm", str(out_pbm),
                "--screen-png", str(out_png),
                "--mem", "C100:10",
                "--json",
            ],
        )
        doc = json.loads(run_res.stdout)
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

        print("[4/8] Verifying 96x64 PBM and PNG headers, pixel values, and polarity...")
        pbm = out_pbm.read_bytes()
        header_end = pbm.find(b"\n", pbm.find(b"\n") + 1) + 1
        header = pbm[:header_end].decode("ascii")
        assert header == "P4\n96 64\n", f"bad PBM header: {header!r}"
        pbm_pixels = pbm[header_end:]
        assert len(pbm_pixels) == (96 // 8) * 64, f"bad PBM size: {len(pbm_pixels)}"
        assert any(b != 0 for b in pbm_pixels), "PBM image is completely blank!"

        png = out_png.read_bytes()
        w, h, bit_depth, color_type, png_pixels = decode_grayscale_png(png)
        assert (w, h, bit_depth, color_type) == (96, 64, 8, 0), f"bad PNG IHDR: {(w, h, bit_depth, color_type)}"
        # Verify exact visual polarity match against PBM (set bit -> black 0, clear bit -> white 255).
        for y in range(64):
            for x in range(96):
                pbm_set = (pbm_pixels[y * 12 + (x >> 3)] & (0x80 >> (x & 7))) != 0
                expected_gray = 0 if pbm_set else 255
                actual_gray = png_pixels[y * 96 + x]
                assert actual_gray == expected_gray, (
                    f"PNG/PBM polarity mismatch at ({x},{y}): got {actual_gray}, expected {expected_gray}"
                )
        black_count = sum(1 for p in png_pixels if p == 0)
        white_count = sum(1 for p in png_pixels if p == 255)
        assert black_count > 0 and white_count > 0, (
            f"PNG lacks contrast: black={black_count}, white={white_count}"
        )
        print(
            f"  OK: PBM P4 96x64 ({len(pbm_pixels)}B) & PNG 96x64 8-bit gray ({len(png)}B, "
            f"black={black_count}, white={white_count}, exact PBM match)"
        )

        print("[5/8] Testing Flash & RAM byte/ASCII search...")
        search_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--run-cycles", "50000",
                "--search", "FLASH_MARK_P2",
                "--search-hex", "DEADBEEF",
                "--search", "RAM_MARK_42",
                "--json",
            ],
        )
        s_doc = json.loads(search_res.stdout)
        searches = [r for r in s_doc["results"] if r["type"] == "search"]
        assert len(searches) == 3

        s_flash = searches[0]
        assert any(
            m["kind"] == "flash" and m["page"] == "02" and m["offset"] == "0100"
            for m in s_flash["matches"]
        ), s_flash

        s_hex = searches[1]
        assert any(
            m["kind"] == "flash" and m["page"] == "03" and m["offset"] == "0200"
            for m in s_hex["matches"]
        ), s_hex

        s_ram = searches[2]
        assert any(
            m["kind"] == "ram" and m["offset"] == "0100"
            for m in s_ram["matches"]
        ), s_ram
        print("  OK: Flash page 02/03 ASCII & hex search + RAM marker search verified")

        print("[6/8] Testing hardware keypad port $01 (single press, release, simultaneous chord)...")
        kp_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(keypad_rom),
                "--run-cycles", "10000",
                "--screen-text",
                "--key-down", "UP",
                "--run-cycles", "10000",
                "--screen-text",
                "--key-down", "2ND",
                "--run-cycles", "10000",
                "--screen-text",
                "--key-up", "UP",
                "--key-up", "2ND",
                "--run-cycles", "10000",
                "--screen-text",
                "--json",
            ],
        )
        kp_doc = json.loads(kp_res.stdout)
        screens = [r["rows"][0][:5] for r in kp_doc["results"] if r["type"] == "screen_text"]
        assert screens == [".....", "U....", "U...2", "....."], f"unexpected key sequence screens: {screens}"
        print(f"  OK: keypad port $01 sequence verified: {screens}")

        print("[7/8] Testing .8xp loading (pure-C TI-83F parser -> $9D95 userMem)...")
        ld_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--load", str(test_8xp),
                "--mem", "9D95:5",
                "--json",
            ],
        )
        ld_doc = json.loads(ld_res.stdout)
        ld_map = {r["type"]: r for r in ld_doc["results"] if "type" in r}
        ld = ld_map["load"]
        assert ld["ok"] is True and ld["is_asm"] is True and ld["load_addr"] == "9D95", ld
        ld_mem = ld_map["mem"]
        assert ld_mem["hex"] == "3E99D300C9", f"unexpected userMem payload: {ld_mem}"
        print("  OK: .8xp AsmPrgm parsed and loaded to $9D95 (3E99D300C9)")

        print("[8/8] Testing malformed files, directories, error handling & valid JSON regressions...")

        def expect_clean_json_error(args: list[str], desc: str) -> None:
            proc = run_emu(emu, ["--quiet", "--rom", str(basic_rom), *args, "--json"], check=False)
            assert is_clean_error_rc(proc.returncode), f"{desc}: unexpected/crash rc={proc.returncode}"
            err_doc = json.loads(proc.stdout)
            assert err_doc.get("ok") is False, f"{desc}: expected ok=false, got {err_doc}"
            print(f"  OK: {desc} (rc={proc.returncode}, valid JSON)")

        expect_clean_json_error(["--load", str(tmp / "nonexistent_dir" / "foo.8xp")], "missing .8xp")
        expect_clean_json_error(["--load", str(tmp / "nonexistent_dir" / "foo.8xk")], "missing .8xk")
        expect_clean_json_error(["--run-cycles", "100", "--break", "ZZZ"], "invalid --break after --run-cycles")
        expect_clean_json_error(["--search", ""], "empty --search")
        expect_clean_json_error(["--run-cycles", "-5"], "negative --run-cycles")
        expect_clean_json_error(["--mem", "0:20000"], "oversized --mem (>65536)")

        for ext in ("8xp", "8xk"):
            empty = tmp / f"empty.{ext}"
            empty.write_bytes(b"")
            expect_clean_json_error(["--load", str(empty)], f"0-byte .{ext}")

            garbage = tmp / f"garbage.{ext}"
            garbage.write_bytes(os.urandom(120))
            expect_clean_json_error(["--load", str(garbage)], f"120-byte garbage .{ext}")

            d = tmp / f"adir.{ext}"
            d.mkdir()
            expect_clean_json_error(["--load", str(d)], f"directory .{ext}")

        trunc_8xp = tmp / "trunc.8xp"
        trunc_8xp.write_bytes(b"**TI83F*\x1a\x0a\x00" + b"X" * 30)
        expect_clean_json_error(["--load", str(trunc_8xp)], "truncated header .8xp")

        trunc_8xk = tmp / "trunc.8xk"
        trunc_8xk.write_bytes(b"**TIFL**" + b"X" * 20)
        expect_clean_json_error(["--load", str(trunc_8xk)], "truncated header .8xk")

        expect_clean_json_error(["--wait-idle", "0"], "--wait-idle 0")
        expect_clean_json_error(["--wait-idle", "-5"], "--wait-idle -5")
        expect_clean_json_error(["--wait-idle", "abc"], "--wait-idle abc")
        expect_clean_json_error(
            ["--save-state", str(tmp / "nonexistent_dir" / "state.sav")],
            "--save-state unwritable path",
        )

        print("[9/11] Testing --wait-idle (early idle halt, busy-loop timeout, breakpoint stop)...")
        wi_idle_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(halted_rom),
                "--wait-idle", "2000",
                "--json",
            ],
        )
        wi_idle_doc = json.loads(wi_idle_res.stdout)
        assert wi_idle_doc["ok"] is True
        wi_idle = wi_idle_doc["results"][0]
        assert wi_idle["type"] == "wait_idle", wi_idle
        assert wi_idle["stop"] == "idle", wi_idle
        assert wi_idle["max_ms"] == 2000, wi_idle
        assert 0 < wi_idle["elapsed_ms"] < 2000, wi_idle
        assert wi_idle["elapsed_ms"] == 60, f"expected 3x20ms=60ms, got {wi_idle}"

        wi_to_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--wait-idle", "100",
                "--json",
            ],
        )
        wi_to_doc = json.loads(wi_to_res.stdout)
        assert wi_to_doc["ok"] is True
        wi_to = wi_to_doc["results"][0]
        assert wi_to["stop"] == "timeout", wi_to
        assert wi_to["elapsed_ms"] == 100, wi_to

        wi_bp_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--break", "0080",
                "--wait-idle", "1000",
                "--json",
            ],
        )
        wi_bp_doc = json.loads(wi_bp_res.stdout)
        assert wi_bp_doc["ok"] is True
        wi_bp = {r["type"]: r for r in wi_bp_doc["results"]}["wait_idle"]
        assert wi_bp["stop"] == "breakpoint" and wi_bp["PC"] == "0080", wi_bp
        assert wi_bp["elapsed_ms"] < 1000, wi_bp
        print(
            f"  OK: idle={wi_idle['elapsed_ms']}ms, timeout={wi_to['elapsed_ms']}ms, "
            f"breakpoint={wi_bp['elapsed_ms']}ms @ PC={wi_bp['PC']}"
        )

        print("[10/11] Testing --auto-wait with --key and --keys...")
        aw_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(halted_rom),
                "--auto-wait",
                "--key", "ENTER",
                "--keys", "UP,DOWN",
                "--json",
            ],
        )
        aw_doc = json.loads(aw_res.stdout)
        assert aw_doc["ok"] is True
        aw_key = aw_doc["results"][0]
        aw_keys = aw_doc["results"][1]
        assert aw_key["type"] == "key" and aw_key["wait_stop"] == "idle", aw_key
        assert aw_keys["type"] == "keys" and aw_keys["wait_stop"] == "idle", aw_keys
        print(f"  OK: --auto-wait --key ({aw_key['wait_ms']}ms) & --keys ({aw_keys['wait_ms']}ms) verified")

        print("[11/11] Testing --save-state and --sav round-trip (RAM & CPU state preserved)...")
        save_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(halted_rom),
                "--wait-idle", "1000",
                "--load", str(test_8xp),
                "--save-state", str(out_sav),
                "--json",
            ],
        )
        save_doc = json.loads(save_res.stdout)
        assert save_doc["ok"] is True
        save_item = {r["type"]: r for r in save_doc["results"]}["save_state"]
        assert save_item["ok"] is True and out_sav.is_file(), save_item

        # Restore into a fresh invocation with zero execution steps; verify modified RAM and CPU regs persisted.
        restore_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(halted_rom),
                "--sav", str(out_sav),
                "--regs",
                "--mem", "C200:1",
                "--mem", "9D95:5",
                "--json",
            ],
        )
        restore_doc = json.loads(restore_res.stdout)
        assert restore_doc["ok"] is True
        r_regs = [r for r in restore_doc["results"] if r["type"] == "regs"][0]
        r_mems = [r for r in restore_doc["results"] if r["type"] == "mem"]
        assert r_regs["BC"] == "3344", r_regs
        assert r_regs["AF"][:2] == "5A", r_regs
        assert r_regs["halted"] == 1, r_regs
        assert r_mems[0]["hex"] == "5A", r_mems[0]
        assert r_mems[1]["hex"] == "3E99D300C9", r_mems[1]
        print("  OK: --save-state / --sav preserved BC=3344, A=5A, HALT=1, $C200=5A, $9D95=3E99D300C9")

        print("[12/12] Testing --screen-ocr (6x8 fixed grid, inverted highlights, solid cursor, space bridging)...")
        ocr_json_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ocr_rom),
                "--run-cycles", "500000",
                "--screen-ocr",
                "--json",
            ],
        )
        ocr_doc = json.loads(ocr_json_res.stdout)
        assert ocr_doc["ok"] is True
        ocr = {r["type"]: r for r in ocr_doc["results"]}["screen_ocr"]
        assert len(ocr["rows"]) == 8 and all(len(r) == 16 for r in ocr["rows"]), ocr["rows"]
        assert ocr["rows"][0] == "AB CD           ", repr(ocr["rows"][0])
        assert ocr["rows"][1] == "1:              ", repr(ocr["rows"][1])
        assert ocr["rows"][2] == "A B             ", repr(ocr["rows"][2])
        assert ocr["rows"][3] == "W   D ?         ", repr(ocr["rows"][3])
        assert ocr["rows"][4] == "²³√π≤≠→₁[]Σσ    ", repr(ocr["rows"][4])
        assert ocr["highlighted"] == [
            {"row": 0, "col": 3, "text": "CD"},
            {"row": 1, "col": 0, "text": "1:"},
            {"row": 2, "col": 0, "text": "A B"},
        ], ocr["highlighted"]

        ocr_txt_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ocr_rom),
                "--run-cycles", "500000",
                "--screen-ocr",
            ],
        )
        for expected in (
            "Screen LCD OCR (96x64 -> 16x8):",
            "  +----------------+",
            "  |AB CD           |",
            "  |1:              |",
            "  |A B             |",
            "  |W   D ?         |",
            "  |²³√π≤≠→₁[]Σσ    |",
            "Highlighted:",
            '  row 0 col 3: "CD"',
            '  row 1 col 0: "1:"',
            '  row 2 col 0: "A B"',
        ):
            assert expected in ocr_txt_res.stdout, f"missing {expected!r} in:\n{ocr_txt_res.stdout}"
        print("  OK: --screen-ocr text and JSON verified (normal, inverted, left-pad bar, solid cursor, bridged title)")

        print("[13/14] Testing hardware exception crash detection, forensics preservation & --allow-crash...")
        exc_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(crash_exc_rom),
                "--run-cycles", "50000",
                "--run-cycles", "50000",  # must be skipped after crash
                "--regs",                 # must still execute for forensics
                "--json",
            ],
            check=False,
        )
        assert exc_res.returncode == 3, f"expected rc=3, got {exc_res.returncode}\nstderr={exc_res.stderr}"
        assert "ti84emu: CRASH DETECTED (exception:ram_exec" in exc_res.stderr, exc_res.stderr
        exc_doc = json.loads(exc_res.stdout)
        assert exc_doc["crash"] is True, exc_doc
        assert exc_doc["crash_reason"] == "exception:ram_exec", exc_doc
        assert exc_doc["ram_reset"] is False, exc_doc
        assert exc_doc["ok"] is False, exc_doc
        exc_runs = [r for r in exc_doc["results"] if r["type"] == "run"]
        assert len(exc_runs) == 1, f"trailing --run-cycles should be skipped after crash: {exc_doc['results']}"
        assert exc_runs[0]["stop"] == "exception:ram_exec", exc_runs[0]
        exc_regs = [r for r in exc_doc["results"] if r["type"] == "regs"]
        assert len(exc_regs) == 1, f"trailing --regs should still run for forensics: {exc_doc['results']}"
        assert exc_regs[0]["BC"] == "DEAD", exc_regs[0]
        assert exc_regs[0]["DE"] == "BEEF", exc_regs[0]
        assert exc_regs[0]["AF"][:2] == "77", exc_regs[0]

        # --allow-crash keeps exit code 0 and ok=true while still reporting crash=true and stderr banner.
        allow_res = run_emu(
            emu,
            [
                "--quiet",
                "--allow-crash",
                "--rom", str(crash_exc_rom),
                "--run-cycles", "50000",
                "--json",
            ],
            check=False,
        )
        assert allow_res.returncode == 0, f"expected rc=0 with --allow-crash, got {allow_res.returncode}"
        assert "ti84emu: CRASH DETECTED (exception:ram_exec" in allow_res.stderr, allow_res.stderr
        allow_doc = json.loads(allow_res.stdout)
        assert allow_doc["crash"] is True and allow_doc["ok"] is True, allow_doc
        print("  OK: exception:ram_exec -> rc=3, regs preserved (BC=DEAD, DE=BEEF, A=77), --allow-crash -> rc=0")

        print("[14/14] Testing silent 'RAM cleared' detection (cold-boot guard vs --load / --sav)...")
        # Cold boot (no --sav, no --load): must NOT false-fail.
        cold_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ram_cleared_rom),
                "--run-cycles", "500000",
                "--screen-ocr",
                "--json",
            ],
            check=False,
        )
        assert cold_res.returncode == 0, f"cold boot false-failed with rc={cold_res.returncode}\nstderr={cold_res.stderr}"
        cold_doc = json.loads(cold_res.stdout)
        assert cold_doc["crash"] is False and cold_doc["ram_reset"] is False and cold_doc["ok"] is True, cold_doc
        cold_ocr = [r for r in cold_doc["results"] if r["type"] == "screen_ocr"][0]
        assert "RAM cleared" in cold_ocr["rows"][3], cold_ocr["rows"]

        # After --load: must flag crash=true, ram_reset=true, exit code 3, trailing --regs still emitted.
        load_rc_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ram_cleared_rom),
                "--load", str(test_8xp),
                "--run-cycles", "500000",
                "--run-cycles", "1000",  # must be skipped after crash
                "--regs",
                "--json",
            ],
            check=False,
        )
        assert load_rc_res.returncode == 3, f"expected rc=3 after --load RAM cleared, got {load_rc_res.returncode}"
        assert "ti84emu: CRASH DETECTED (ram_reset" in load_rc_res.stderr, load_rc_res.stderr
        load_rc_doc = json.loads(load_rc_res.stdout)
        assert load_rc_doc["crash"] is True, load_rc_doc
        assert load_rc_doc["ram_reset"] is True, load_rc_doc
        assert load_rc_doc["crash_reason"] == "ram_reset", load_rc_doc
        assert load_rc_doc["ok"] is False, load_rc_doc
        assert len([r for r in load_rc_doc["results"] if r["type"] == "run"]) == 1, load_rc_doc["results"]
        assert len([r for r in load_rc_doc["results"] if r["type"] == "regs"]) == 1, load_rc_doc["results"]

        # After --sav: save a clean state, then boot ram_cleared_rom from it -> must flag ram_reset.
        rc_sav = tmp / "ram_cleared_boot.sav"
        run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ram_cleared_rom),
                "--save-state", str(rc_sav),
                "--json",
            ],
        )
        sav_rc_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(ram_cleared_rom),
                "--sav", str(rc_sav),
                "--run-cycles", "500000",
                "--json",
            ],
            check=False,
        )
        assert sav_rc_res.returncode == 3, f"expected rc=3 after --sav RAM cleared, got {sav_rc_res.returncode}"
        sav_rc_doc = json.loads(sav_rc_res.stdout)
        assert sav_rc_doc["crash"] is True and sav_rc_doc["ram_reset"] is True, sav_rc_doc
        assert sav_rc_doc["crash_reason"] == "ram_reset" and sav_rc_doc["ok"] is False, sav_rc_doc
        print("  OK: cold-boot allowed (rc=0); --load & --sav 'RAM cleared' flagged (rc=3, ram_reset=true)")

        print("[15/15] Testing .8xk Flash App Intel HEX parsing & direct-Flash installation...")
        # Build a valid single-page TI-83+/84+ .8xk file with a recognizable header at $4000.
        app_payload = bytearray(b"\x80\x0F\x00\x00\x00\x20\x80\x48TESTAPP \x80\x81\x01\x80\x12\x01\x04")
        app_payload += b"\xC9" * (32 - len(app_payload))  # pad to 32 bytes

        def ihex_rec(addr: int, rtype: int, data: bytes) -> str:
            raw = bytes([len(data), (addr >> 8) & 0xFF, addr & 0xFF, rtype]) + data
            csum = (-sum(raw)) & 0xFF
            return ":" + raw.hex().upper() + f"{csum:02X}\r\n"

        ihex = (
            ihex_rec(0, 2, b"\x00\x00")
            + ihex_rec(0x4000, 0, bytes(app_payload[:16]))
            + ihex_rec(0x4010, 0, bytes(app_payload[16:32]))
            + ihex_rec(0, 1, b"")
        ).encode("ascii")

        tifl_hdr = bytearray(78)
        tifl_hdr[0:8] = b"**TIFL**"
        tifl_hdr[8] = 1   # major
        tifl_hdr[9] = 0   # minor
        tifl_hdr[10] = 1  # flags (binary/hex)
        tifl_hdr[11] = 0x88  # object type
        tifl_hdr[16] = 0x08  # name length
        tifl_hdr[17:25] = b"TESTAPP "
        tifl_hdr[48] = 0x73  # device type (TI-83+/84+)
        tifl_hdr[49] = 0x24  # data type (Flash App)
        struct.pack_into("<I", tifl_hdr, 74, len(ihex))
        test_8xk = tmp / "test_app.8xk"
        test_8xk.write_bytes(bytes(tifl_hdr) + ihex)

        # Ensure basic_test.rom has erased (0xFF) Flash App page 0x29 so direct install lands there.
        app_rom = tmp / "app_test.rom"
        rom_bytes = bytearray(basic_rom.read_bytes())
        rom_bytes[0x29 * 0x4000 : 0x2A * 0x4000] = b"\xFF" * 0x4000
        app_rom.write_bytes(bytes(rom_bytes))

        load_8xk_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(app_rom),
                "--load", str(test_8xk),
                "--search", "TESTAPP ",
                "--json",
            ],
        )
        load_8xk_doc = json.loads(load_8xk_res.stdout)
        assert load_8xk_doc["ok"] is True, load_8xk_doc
        load_entry = [r for r in load_8xk_doc["results"] if r.get("type") == "load"][0]
        assert load_entry["format"] == "8xk", load_entry
        assert load_entry["var_name"] == "TESTAPP ", load_entry
        find_entry = [r for r in load_8xk_doc["results"] if r.get("type") == "search"][0]
        assert len(find_entry["matches"]) >= 1, find_entry
        assert any(m["kind"] == "flash" and m["page"] == "29" and m["offset"] == "0008" for m in find_entry["matches"]), find_entry
        print("  OK: .8xk Intel HEX decoded and installed into Flash App page 0x29 @ $4000")

        print("[16/19] Testing --sym, --disasm, --disasm-page, --stack, and enhanced --regs...")
        sym_file = tmp / "test.lab"
        sym_file.write_text("BootStart = $0000\nLoopEntry = $8003\n", encoding="utf-8")
        inc_file = tmp / "mini.inc"
        inc_file.write_text("_PutS equ 450Ah\nOP1 equ 8478h\n", encoding="utf-8")

        dis_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(app_rom),
                "--sym", str(inc_file),
                "--sym", str(sym_file),
                "--disasm", "BootStart:4",
                "--disasm-page", "29:4000:4",
                "--stack", "4",
                "--regs",
                "--json",
            ],
        )
        dis_doc = json.loads(dis_res.stdout)
        assert dis_doc["ok"] is True, dis_doc
        d_live = [r for r in dis_doc["results"] if r.get("type") == "disasm"][0]
        assert len(d_live["instructions"]) == 4, d_live
        assert d_live["instructions"][0].get("label") == "BootStart", d_live
        d_page = [r for r in dis_doc["results"] if r.get("type") == "disasm_page"][0]
        assert d_page["page"] == "29" and len(d_page["instructions"]) == 4, d_page
        stk = [r for r in dis_doc["results"] if r.get("type") == "stack"][0]
        assert len(stk["words"]) == 4, stk
        regs = [r for r in dis_doc["results"] if r.get("type") == "regs"][0]
        assert "pc_page" in regs and "pc_insn" in regs and regs["pc_insn"], regs
        print("  OK: --sym, --disasm, --disasm-page, --stack, and --regs pc_insn verified")

        print("[17/19] Testing --trace circular ring buffer, --dump-trace & crash auto-dump...")
        trace_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(basic_rom),
                "--sym", str(sym_file),
                "--trace", "8",
                "--run-cycles", "500",
                "--dump-trace", "5",
                "--json",
            ],
        )
        trace_doc = json.loads(trace_res.stdout)
        assert trace_doc["ok"] is True, trace_doc
        tr = [r for r in trace_doc["results"] if r.get("type") == "trace"][0]
        assert tr["count"] == 5 and tr["total_steps"] >= 8, tr
        assert all("pc" in e and "insn" in e and "page" in e for e in tr["entries"]), tr

        # Crash auto-dump: --trace automatically emits trace on crash (rc=3)
        crash_trace_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(crash_exc_rom),
                "--trace", "16",
                "--run-cycles", "50000",
                "--json",
            ],
            check=False,
        )
        assert crash_trace_res.returncode == 3, crash_trace_res.returncode
        ct_doc = json.loads(crash_trace_res.stdout)
        assert ct_doc["crash"] is True and ct_doc["ok"] is False, ct_doc
        ct_traces = [r for r in ct_doc["results"] if r.get("type") == "trace"]
        assert len(ct_traces) == 1 and ct_traces[0]["count"] >= 1, ct_doc

        # Crash + explicit trailing --dump-trace must NOT duplicate the trace block
        crash_dedup_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(crash_exc_rom),
                "--trace", "16",
                "--run-cycles", "50000",
                "--dump-trace", "3",
                "--json",
            ],
            check=False,
        )
        assert crash_dedup_res.returncode == 3, crash_dedup_res.returncode
        cd_doc = json.loads(crash_dedup_res.stdout)
        cd_traces = [r for r in cd_doc["results"] if r.get("type") == "trace"]
        assert len(cd_traces) == 1 and cd_traces[0]["count"] == 3, cd_doc
        print("  OK: --trace wrap-around, --dump-trace, crash auto-dump, and deduplication verified")

        print("[18/19] Testing --break-log, --clear-breaks, symbolic --break / --mem & error cases...")
        # Build a tiny 1 MiB TI-84+ ROM that loops at $8003 (NOP; JR -3) after LD SP,$C000
        # TI-84+ boots on page 0x3F mapped at $8000 (mirroring on page 0x00 too).
        loop_rom = tmp / "loop.rom"
        lbytes = bytearray(1024 * 1024)
        loop_code = bytes([0x31, 0x00, 0xC0, 0x00, 0x18, 0xFD])
        lbytes[0:6] = loop_code
        lbytes[0x3F * 0x4000 : 0x3F * 0x4000 + 6] = loop_code
        loop_rom.write_bytes(bytes(lbytes))

        bl_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(loop_rom),
                "--sym", str(sym_file),
                "--break-log", "LoopEntry:4",
                "--run-cycles", "300",
                "--mem", "BootStart:6",
                "--json",
            ],
        )
        bl_doc = json.loads(bl_res.stdout)
        assert bl_doc["ok"] is True, bl_doc
        bl = [r for r in bl_doc["results"] if r.get("type") == "break_log"][0]
        assert bl["count"] == 4 and bl["total_hits"] >= 4, bl
        assert all(h["pc"] == "8003" and h.get("sym") == "LoopEntry" for h in bl["hits"]), bl
        mem = [r for r in bl_doc["results"] if r.get("type") == "mem"][0]
        assert mem["addr"] == "0000" and mem["hex"] == "3100C00018FD", mem

        # Symbolic --break halts at LoopEntry ($8003)
        sb_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(loop_rom),
                "--sym", str(sym_file),
                "--break", "LoopEntry",
                "--run-cycles", "300",
                "--json",
            ],
        )
        sb_doc = json.loads(sb_res.stdout)
        sb_run = [r for r in sb_doc["results"] if r.get("type") == "run"][0]
        assert sb_run["stop"] == "breakpoint" and sb_run["PC"] == "8003", sb_run

        # --clear-breaks removes --break-log without disabling --trace
        cb_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(loop_rom),
                "--sym", str(sym_file),
                "--trace", "8",
                "--break-log", "LoopEntry:4",
                "--clear-breaks",
                "--run-cycles", "100",
                "--dump-trace", "4",
                "--json",
            ],
        )
        cb_doc = json.loads(cb_res.stdout)
        cb_bl = [r for r in cb_doc["results"] if r.get("type") == "break_log"][0]
        cb_tr = [r for r in cb_doc["results"] if r.get("type") == "trace"][0]
        assert cb_bl["count"] == 0 and cb_bl["total_hits"] == 0, cb_bl
        assert cb_tr["count"] == 4 and cb_tr["total_steps"] >= 4, cb_tr

        # Invalid --break-log max_hits exits 2 with valid JSON
        bad_bl = run_emu(
            emu,
            ["--quiet", "--rom", str(loop_rom), "--break-log", "8003:0", "--json"],
            check=False,
        )
        assert bad_bl.returncode == 2 and json.loads(bad_bl.stdout)["ok"] is False, bad_bl.stdout
        print("  OK: --break-log, symbolic --break, --clear-breaks, and invalid --break-log verified")

        print("[19/19] Testing ordered --load-mode switching...")
        lm_res = run_emu(
            emu,
            [
                "--quiet",
                "--rom", str(app_rom),
                "--load-mode", "ram",
                "--load", str(test_8xk),
                "--load-mode", "link",
                "--regs",
                "--json",
            ],
        )
        lm_doc = json.loads(lm_res.stdout)
        assert lm_doc["ok"] is True, lm_doc
        lm_load = [r for r in lm_doc["results"] if r.get("type") == "load"][0]
        assert lm_load["mode"] == "ram", lm_load
        print("  OK: ordered --load-mode preserved per-action mode")

    print("ALL 19 TESTS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
