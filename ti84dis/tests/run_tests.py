#!/usr/bin/env python3
"""Automated stdlib-only test suite for ti84dis."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile


def run_dis(bin_path, args):
    return subprocess.run(
        [bin_path] + args,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )


def make_8xp(var_name: str, payload: bytes) -> bytes:
    """Build a valid TI-83+/84+ .8xp file wrapping `payload`."""
    prog_data = struct.pack("<H", len(payload)) + payload
    var_len = len(prog_data)
    name_bytes = var_name.encode("ascii")[:8].ljust(8, b"\x00")
    entry_hdr = struct.pack("<HHB", 0x000D, var_len, 0x06) + name_bytes + bytes([0x00, 0x00])
    entry = entry_hdr + struct.pack("<H", var_len) + prog_data
    checksum = sum(entry) & 0xFFFF
    file_hdr = (
        b"**TI83F*\x1a\x0a\x00"
        + b"ti84dis unit test".ljust(42, b"\x00")
        + struct.pack("<H", len(entry))
    )
    return file_hdr + entry + struct.pack("<H", checksum)


def intel_hex_record(rec_type: int, addr: int, data: bytes) -> str:
    raw = bytes([len(data), (addr >> 8) & 0xFF, addr & 0xFF, rec_type]) + data
    chk = (-sum(raw)) & 0xFF
    return ":" + (raw + bytes([chk])).hex().upper() + "\r\n"


def make_8xk(page0_code: bytes) -> bytes:
    """Build a minimal TI-83+/84+ .8xk Intel HEX Flash App container."""
    hdr = b"**TIFL**\x01\x00\x01\x88" + b"\x00" * 66
    recs = [
        intel_hex_record(0x02, 0x0000, bytes([0x00, 0x00])),
        intel_hex_record(0x00, 0x4000, page0_code),
        intel_hex_record(0x01, 0x0000, b""),
    ]
    return hdr + "".join(recs).encode("ascii")


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: run_tests.py <path-to-ti84dis>", file=sys.stderr)
        return 2
    dis = sys.argv[1]

    with tempfile.TemporaryDirectory(prefix="ti84dis_test_") as tmp:
        # 1. Version & help
        r = run_dis(dis, ["--version"])
        assert r.returncode == 0 and "ti84dis" in r.stdout, r.stderr
        r = run_dis(dis, ["--help"])
        assert r.returncode == 0 and "--rom" in r.stdout, r.stderr
        print("[PASS] Test 1: --version and --help")

        # 2. Raw binary Z80 opcodes + bcall/bjump + --inc + --no-macros
        inc_path = os.path.join(tmp, "ti83plus.inc")
        with open(inc_path, "w", encoding="utf-8") as f:
            f.write(
                "_PutS equ 450Ah\n"
                "_JForceCmdNoChar equ 4027h\n"
                "OP1 equ 8478h\n"
                "LANG_NEUTRAL equ 0\n"
            )
        bin_path = os.path.join(tmp, "sample.bin")
        # 0000: EF 0A 45       bcall(_PutS)
        # 0003: CD 50 00 27 40 bjump(_JForceCmdNoChar)
        # 0008: 21 78 84       ld hl,$8478 ; OP1
        # 000B: DD 7E 05       ld a,(ix+$05)
        # 000E: FD CB FD D6    set 2,(iy-$03)
        # 0012: ED B0          ldir
        # 0014: C9             ret
        raw = bytes([
            0xEF, 0x0A, 0x45,
            0xCD, 0x50, 0x00, 0x27, 0x40,
            0x21, 0x78, 0x84,
            0xDD, 0x7E, 0x05,
            0xFD, 0xCB, 0xFD, 0xD6,
            0xED, 0xB0,
            0xC9,
        ])
        with open(bin_path, "wb") as f:
            f.write(raw)

        r = run_dis(dis, [bin_path, "--inc", inc_path])
        assert r.returncode == 0, r.stderr
        assert "bcall(_PutS)" in r.stdout, r.stdout
        assert "bjump(_JForceCmdNoChar)" in r.stdout, r.stdout
        assert "OP1" in r.stdout, r.stdout
        assert "ld a,(ix+$05)" in r.stdout, r.stdout
        assert "set 2,(iy-$03)" in r.stdout, r.stdout
        assert "ldir" in r.stdout, r.stdout
        assert "LANG_NEUTRAL" not in r.stdout, f"Unexpected .inc constant label: {r.stdout}"

        r2 = run_dis(dis, [bin_path, "--no-macros"])
        assert r2.returncode == 0, r2.stderr
        assert "rst $28" in r2.stdout and "bcall(" not in r2.stdout, r2.stdout
        print("[PASS] Test 2: raw Z80 opcodes, bcall/bjump, --inc, --no-macros")

        # 3. .8xp AsmPrgm + .lab symbols
        lab_path = os.path.join(tmp, "prog.lab")
        with open(lab_path, "w", encoding="utf-8") as f:
            f.write("MainEntry = $9D95\nDoneLoop = $9D98\n")
        xp_path = os.path.join(tmp, "HELLO.8xp")
        # BB 6D + EF 0A 45 (bcall _PutS @ 9D95) + C9 (ret @ 9D98)
        with open(xp_path, "wb") as f:
            f.write(make_8xp("HELLO", bytes([0xBB, 0x6D, 0xEF, 0x0A, 0x45, 0xC9])))

        r = run_dis(dis, [xp_path, "--inc", inc_path, "--sym", lab_path])
        assert r.returncode == 0, r.stderr
        assert "Program: HELLO" in r.stdout, r.stdout
        assert "MainEntry:" in r.stdout, r.stdout
        assert "9D95:" in r.stdout and "bcall(_PutS)" in r.stdout, r.stdout
        assert "DoneLoop:" in r.stdout and "9D98:" in r.stdout, r.stdout
        print("[PASS] Test 3: .8xp AsmPrgm name HELLO + .lab symbol annotations")

        # 4. .8xk Intel HEX Flash App + ZDS .sym
        sym_path = os.path.join(tmp, "app.sym")
        with open(sym_path, "w", encoding="utf-8") as f:
            f.write("AppStart X 00004000\n")
        xk_path = os.path.join(tmp, "TEST.8xk")
        with open(xk_path, "wb") as f:
            f.write(make_8xk(bytes([0x3E, 0x42, 0xEF, 0x0A, 0x45, 0xC9])))

        r = run_dis(dis, [xk_path, "--inc", inc_path, "--sym", sym_path])
        assert r.returncode == 0, r.stderr
        assert "AppStart:" in r.stdout, r.stdout
        assert "00:4000:" in r.stdout and "ld a,$42" in r.stdout, r.stdout
        assert "bcall(_PutS)" in r.stdout, r.stdout
        print("[PASS] Test 4: .8xk Intel HEX Flash App + ZDS .sym")

        # 5. Synthetic 32-page ROM with bcall jump table on page 0x1B
        rom_path = os.path.join(tmp, "synth.rom")
        rom = bytearray(b"\xFF" * (32 * 0x4000))
        # Page 0: small boot code
        rom[0:4] = bytes([0xF3, 0xAF, 0xD3, 0x00])
        # Page 1: routine at $4010
        rom[0x4000 + 0x10 : 0x4000 + 0x12] = bytes([0x3E, 0x99])
        # Page 0x1B: populate first 16 entries + _PutS ($450A -> offset 0x050A) -> page 0x01:$4010
        p1b = 0x1B * 0x4000
        for k in range(16):
            rom[p1b + k * 3 : p1b + k * 3 + 3] = bytes([0x00, 0x40, 0x01])
        puts_off = 0x450A - 0x4000
        rom[p1b + puts_off : p1b + puts_off + 3] = bytes([0x10, 0x40, 0x01])
        with open(rom_path, "wb") as f:
            f.write(rom)

        out_dir = os.path.join(tmp, "rom_out")
        r = run_dis(dis, ["--rom", rom_path, "--inc", inc_path, "--out", out_dir])
        assert r.returncode == 0, r.stderr
        assert os.path.isfile(os.path.join(out_dir, "INDEX.md")), "missing INDEX.md"
        assert os.path.isfile(os.path.join(out_dir, "bcall_table.txt")), "missing bcall_table.txt"
        assert os.path.isfile(os.path.join(out_dir, "page_01.asm")), "missing page_01.asm"
        assert not os.path.exists(os.path.join(out_dir, "page_02.asm")), "erased page should be skipped"

        with open(os.path.join(out_dir, "page_01.asm"), encoding="utf-8") as f:
            p1_txt = f.read()
        assert "bcall(_PutS)" in p1_txt and "ld a,$99" in p1_txt, p1_txt

        with open(os.path.join(out_dir, "bcall_table.txt"), encoding="utf-8") as f:
            bt_txt = f.read()
        assert "$450A  01:4010  _PutS" in bt_txt, bt_txt

        # Single-page --page mode
        r_pg = run_dis(dis, ["--rom", rom_path, "--inc", inc_path, "--page", "01"])
        assert r_pg.returncode == 0 and "bcall(_PutS)" in r_pg.stdout, r_pg.stdout
        print("[PASS] Test 5: full .rom disassembly, bcall jump table, and --page mode")

        # 6. --spasm safe fallback for rejected undocumented Z80 opcodes
        undoc_bin = os.path.join(tmp, "undoc.bin")
        # ED 70       -> .db $ED,$70 ; in (c)
        # ED 4E       -> .db $ED,$4E ; im 0/1
        # ED 6E       -> .db $ED,$6E ; im 0/1
        # DD CB 05 00 -> .db $DD,$CB,$05,$00 ; rlc (ix+$05),b
        # FD CB FD 97 -> .db $FD,$CB,$FD,$97 ; res 2,(iy-$03),a
        # FD CB 00 FC -> .db $FD,$CB,$00,$FC ; set 7,(iy+$00),h
        # DD 7C       -> ld a,ixh (spasm accepts)
        # CB 30       -> sll b    (spasm accepts)
        # ED 71       -> out (c),0 (spasm accepts)
        undoc_bytes = bytes([
            0xED, 0x70,
            0xED, 0x4E,
            0xED, 0x6E,
            0xDD, 0xCB, 0x05, 0x00,
            0xFD, 0xCB, 0xFD, 0x97,
            0xFD, 0xCB, 0x00, 0xFC,
            0xDD, 0x7C,
            0xCB, 0x30,
            0xED, 0x71,
        ])
        with open(undoc_bin, "wb") as f:
            f.write(undoc_bytes)

        r = run_dis(dis, [undoc_bin, "--spasm", "--org", "9D95"])
        assert r.returncode == 0, r.stderr
        assert ".db $ED,$70" in r.stdout and "in (c)" in r.stdout, r.stdout
        assert ".db $ED,$4E" in r.stdout and "im 0/1" in r.stdout, r.stdout
        assert ".db $ED,$6E" in r.stdout and "im 0/1" in r.stdout, r.stdout
        assert ".db $DD,$CB,$05,$00" in r.stdout and "rlc (ix+$05),b" in r.stdout, r.stdout
        assert ".db $FD,$CB,$FD,$97" in r.stdout and "res 2,(iy-$03),a" in r.stdout, r.stdout
        assert ".db $FD,$CB,$00,$FC" in r.stdout and "set 7,(iy+$00),h" in r.stdout, r.stdout
        assert "ld a,ixh" in r.stdout, r.stdout
        assert "sll b" in r.stdout, r.stdout
        assert "out (c),0" in r.stdout, r.stdout
        print("[PASS] Test 6: --spasm .db fallback for rejected undocumented opcodes")

        # 7. 2-pass auto-labels, mid-instruction target safety, userMem collision & --xref cap
        spasm_inc = os.path.join(tmp, "spasm_test.inc")
        with open(spasm_inc, "w", encoding="utf-8") as f:
            f.write(
                "_PutS .equ 450Ah\n"
                "_JForceCmdNoChar .equ 4027h\n"
                "userMem .equ 9D95h\n"
            )
        # Build a synthetic .8xp payload at $9D95:
        # 9D95: EF 0A 45       bcall(_PutS)
        # 9D98: 06 02          ld b,$02
        # 9D9A: 10 FE          djnz $9D9A        -> L_9D9A
        # 9D9C: 21 B1 9D       ld hl,$9DB1       -> L_9DB1 (data ref)
        # 9D9F: CD AD 9D       call $9DAD        -> L_9DAD
        # 9DA2: 18 02          jr $9DA6          -> L_9DA6
        # 9DA4: 28 00          jr z,$9DA6        -> L_9DA6
        # 9DA6: C3 AD 9D       jp $9DAD          -> L_9DAD
        # 9DA9: CA 96 9D       jp z,$9D96        -> MID-INSTRUCTION into bcall at 9D95 (must stay $9D96!)
        # 9DAC: C9             ret
        # 9DAD: ED 70          .db $ED,$70 ; in (c)
        # 9DAF: ED 4E          .db $ED,$4E ; im 0/1
        # 9DB1: 00             nop (target of ld hl,L_9DB1)
        # 9DB2: DD CB 05 00    .db $DD,$CB,$05,$00 ; rlc (ix+$05),b
        # 9DB6: DD 7C          ld a,ixh
        # 9DB8: CB 30          sll b
        # 9DBA: ED 71          out (c),0
        # 9DBC: CD 50 00 27 40 bjump(_JForceCmdNoChar)
        synth_code = bytes([
            0xEF, 0x0A, 0x45,
            0x06, 0x02,
            0x10, 0xFE,
            0x21, 0xB1, 0x9D,
            0xCD, 0xAD, 0x9D,
            0x18, 0x02,
            0x28, 0x00,
            0xC3, 0xAD, 0x9D,
            0xCA, 0x96, 0x9D,
            0xC9,
            0xED, 0x70,
            0xED, 0x4E,
            0x00,
            0xDD, 0xCB, 0x05, 0x00,
            0xDD, 0x7C,
            0xCB, 0x30,
            0xED, 0x71,
            0xCD, 0x50, 0x00, 0x27, 0x40,
        ])
        synth_8xp = os.path.join(tmp, "SYNTH.8xp")
        with open(synth_8xp, "wb") as f:
            f.write(make_8xp("SYNTH", b"\xBB\x6D" + synth_code))

        synth_asm = os.path.join(tmp, "synth_dis.asm")
        r = run_dis(dis, [synth_8xp, "--spasm", "--inc", spasm_inc, "--xref", "--out", synth_asm])
        assert r.returncode == 0, r.stderr
        with open(synth_asm, encoding="utf-8") as f:
            s_txt = f.read()
        assert "Program: SYNTH" in s_txt, s_txt
        assert f'#include "{spasm_inc}"' in s_txt, s_txt
        assert "#define bcall(addr) rst 28h \\ .dw addr" in s_txt, s_txt
        assert "#define bjump(addr) call $0050 \\ .dw addr" in s_txt, s_txt
        assert ".org $9D95" in s_txt, s_txt
        assert "userMem:" not in s_txt, f"Must not redefine .inc equate userMem:\n{s_txt}"
        assert "L_9D9A:" in s_txt and "djnz L_9D9A" in s_txt, s_txt
        assert "L_9DB1:" in s_txt and "ld hl,L_9DB1" in s_txt, s_txt
        assert "L_9DAD:" in s_txt and "call L_9DAD" in s_txt and "jp L_9DAD" in s_txt, s_txt
        assert "L_9D96:" not in s_txt and "jp z,$9D96" in s_txt, s_txt
        assert "; XREF:" in s_txt, s_txt

        # Also verify --xref capping (+N more) when > 8 callers reference the same label
        xref_bin = os.path.join(tmp, "xref_cap.bin")
        # 10 x call $9DB3 (30 bytes: 0x9D95..0x9DB2) + ret (at 0x9DB3)
        xref_code = bytes([0xCD, 0xB3, 0x9D]) * 10 + bytes([0xC9])
        with open(xref_bin, "wb") as f:
            f.write(xref_code)
        r_xr = run_dis(dis, [xref_bin, "--labels", "--xref", "--org", "9D95"])
        assert r_xr.returncode == 0, r_xr.stderr
        assert "(+2 more)" in r_xr.stdout, r_xr.stdout
        print("[PASS] Test 7: 2-pass auto-labels, mid-instruction safety, userMem guard, --xref cap")

        # 8. End-to-end byte-identical round-trip with spasm (if installed on PATH)
        spasm = shutil.which("spasm")
        if spasm:
            re_bin = os.path.join(tmp, "synth_re.bin")
            r_asm = subprocess.run(
                [spasm, synth_asm, re_bin],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                check=False,
            )
            assert r_asm.returncode == 0, f"spasm failed:\n{r_asm.stdout}\n{r_asm.stderr}"
            assert "error " not in r_asm.stdout.lower(), (
                f"spasm reported error(s) in stdout:\n{r_asm.stdout}"
            )
            with open(re_bin, "rb") as f:
                re_bytes = f.read()
            assert re_bytes == synth_code, (
                f"Round-trip mismatch: orig={synth_code.hex()} re={re_bytes.hex()}"
            )
            print("[PASS] Test 8: byte-identical ti84dis --spasm -> spasm round-trip")
        else:
            print("[SKIP] Test 8: spasm not found on PATH")

        # 9. Regression: --rom --page 1 --spasm where a local jp targets a bcall entry point
        bcall_rom_path = os.path.join(tmp, "bcall_ref.rom")
        bcall_rom = bytearray(b"\xFF" * (32 * 0x4000))
        # Page 1: at $4000, jp $4010 (C3 10 40); at $4010, ret (C9)
        bcall_rom[0x4000 : 0x4003] = bytes([0xC3, 0x10, 0x40])
        bcall_rom[0x4000 + 0x10] = 0xC9
        # Page 0x1B: valid jump table header + _PutS ($450A) -> page 0x01:$4010
        p1b = 0x1B * 0x4000
        for k in range(16):
            bcall_rom[p1b + k * 3 : p1b + k * 3 + 3] = bytes([0x00, 0x40, 0x01])
        puts_off = 0x450A - 0x4000
        bcall_rom[p1b + puts_off : p1b + puts_off + 3] = bytes([0x10, 0x40, 0x01])
        with open(bcall_rom_path, "wb") as f:
            f.write(bcall_rom)

        r_br = run_dis(
            dis,
            ["--rom", bcall_rom_path, "--page", "01", "--inc", spasm_inc, "--spasm"],
        )
        assert r_br.returncode == 0, r_br.stderr
        assert "jp L_4010" in r_br.stdout, r_br.stdout
        assert "L_4010:" in r_br.stdout, f"Referenced label L_4010 not defined:\n{r_br.stdout[:800]}"
        if spasm:
            br_asm = os.path.join(tmp, "bcall_ref_p1.asm")
            br_bin = os.path.join(tmp, "bcall_ref_p1.bin")
            with open(br_asm, "w", encoding="utf-8") as f:
                f.write(r_br.stdout)
            r_br_asm = subprocess.run(
                [spasm, br_asm, br_bin],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                check=False,
            )
            assert r_br_asm.returncode == 0, f"spasm failed:\n{r_br_asm.stdout}\n{r_br_asm.stderr}"
            assert "error " not in r_br_asm.stdout.lower(), (
                f"spasm reported error(s) in stdout:\n{r_br_asm.stdout}"
            )
        print("[PASS] Test 9: --rom --page 1 --spasm defines label referenced across bcall banner")

    print("All 9 ti84dis tests PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
