#!/usr/bin/env python3
"""Generate tiny synthetic open-source TI-84+ Z80 test ROMs and a test .8xp file.

These ROMs contain zero proprietary TI code. They are strictly minimal Z80
instruction sequences used to verify ti84emu in automated CI tests.
"""

from pathlib import Path
import struct

ROM_SIZE = 1024 * 1024  # 1 MiB (64 x 16 KiB Flash pages, TI-84+ size)


class Z80Emitter:
    def __init__(self, base: int = 0) -> None:
        self.base = base
        self.buf = bytearray()
        self.labels: dict[str, int] = {}
        self.fixups: list[tuple[int, str, str]] = []

    def pc(self) -> int:
        return self.base + len(self.buf)

    def label(self, name: str) -> None:
        self.labels[name] = self.pc()

    def emit(self, *bs: int) -> None:
        self.buf.extend(bs)

    def emit_bytes(self, data: bytes) -> None:
        self.buf.extend(data)

    def di(self) -> None:
        self.emit(0xF3)

    def ld_a_n(self, n: int) -> None:
        self.emit(0x3E, n & 0xFF)

    def ld_b_n(self, n: int) -> None:
        self.emit(0x06, n & 0xFF)

    def ld_bc_nn(self, nn: int) -> None:
        self.emit(0x01, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_de_nn(self, nn: int) -> None:
        self.emit(0x11, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_hl_nn(self, nn: int) -> None:
        self.emit(0x21, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_sp_nn(self, nn: int) -> None:
        self.emit(0x31, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_ix_nn(self, nn: int) -> None:
        self.emit(0xDD, 0x21, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_iy_nn(self, nn: int) -> None:
        self.emit(0xFD, 0x21, nn & 0xFF, (nn >> 8) & 0xFF)

    def ld_hl_label(self, name: str) -> None:
        self.emit(0x21)
        self.fixups.append((len(self.buf), name, "abs16"))
        self.emit(0x00, 0x00)

    def ld_mem_a(self, addr: int) -> None:
        self.emit(0x32, addr & 0xFF, (addr >> 8) & 0xFF)

    def out_n_a(self, port: int) -> None:
        self.emit(0xD3, port & 0xFF)

    def in_a_n(self, port: int) -> None:
        self.emit(0xDB, port & 0xFF)

    def ldir(self) -> None:
        self.emit(0xED, 0xB0)

    def bit_b_a(self, b: int) -> None:
        self.emit(0xCB, 0x47 + (b << 3))

    def jr(self, name: str) -> None:
        self.emit(0x18)
        self.fixups.append((len(self.buf), name, "rel8"))
        self.emit(0x00)

    def jr_z(self, name: str) -> None:
        self.emit(0x28)
        self.fixups.append((len(self.buf), name, "rel8"))
        self.emit(0x00)

    def jr_nz(self, name: str) -> None:
        self.emit(0x20)
        self.fixups.append((len(self.buf), name, "rel8"))
        self.emit(0x00)

    def jp_abs(self, addr: int) -> None:
        self.emit(0xC3, addr & 0xFF, (addr >> 8) & 0xFF)

    def djnz(self, name: str) -> None:
        self.emit(0x10)
        self.fixups.append((len(self.buf), name, "rel8"))
        self.emit(0x00)

    def pad_to(self, addr: int, fill: int = 0x00) -> None:
        assert addr >= self.pc(), f"cannot pad backwards: {addr:#x} < {self.pc():#x}"
        self.buf.extend([fill] * (addr - self.pc()))

    def finish(self) -> bytes:
        for off, name, kind in self.fixups:
            target = self.labels[name]
            if kind == "abs16":
                self.buf[off] = target & 0xFF
                self.buf[off + 1] = (target >> 8) & 0xFF
            elif kind == "rel8":
                rel = target - (self.base + off + 1)
                assert -128 <= rel <= 127, f"rel8 out of range for {name}: {rel}"
                self.buf[off] = rel & 0xFF
            else:
                raise ValueError(f"unknown fixup kind: {kind}")
        return bytes(self.buf)


def write_boot_trampoline(rom: bytearray) -> None:
    """TI-84+ resets with PC=$8000 mapped to Flash boot page 0x3F.
    Jump straight to OS entry $0000 (Flash page 0x00)."""
    boot_off = 0x3F * 0x4000
    rom[boot_off:boot_off + 3] = bytes([0xC3, 0x00, 0x00])  # JP $0000


def emit_ram_map(e: Z80Emitter) -> None:
    """Select memory map mode 0 (port $04), then map RAM page 1 to $8000-$BFFF
    (port $07 = $81) and RAM page 0 to $C000-$FFFF (port $05 = $00)."""
    e.ld_a_n(0x00)
    e.out_n_a(0x04)  # port 4: memory map mode 0
    e.out_n_a(0x05)  # port 5: RAM page 0 at $C000
    e.ld_a_n(0x81)
    e.out_n_a(0x07)  # port 7: RAM page 1 at $8000-$BFFF
    e.ld_a_n(0x01)
    e.out_n_a(0x06)  # port 6: Flash page 1 at $4000-$7FFF


def build_basic_test_rom(out_path: Path) -> None:
    """Synthetic ROM testing CPU regs, RAM, textShadow ($8508), LCD ports ($10/$11),
    breakpoints ($0080), and Flash/RAM byte search markers."""
    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xC000)

    # Turn on LCD, 8-bit mode, X-increment (auto-advance down rows), set contrast
    e.ld_a_n(0x03)
    e.out_n_a(0x10)
    e.ld_a_n(0x01)
    e.out_n_a(0x10)
    e.ld_a_n(0x05)
    e.out_n_a(0x10)
    e.ld_a_n(0xD8)
    e.out_n_a(0x10)

    # Draw a crisp 96x64 checkerboard/stripe block on columns 0..1 (16 px wide) x rows 0..31
    e.ld_a_n(0x80)  # row 0
    e.out_n_a(0x10)
    e.ld_a_n(0x20)  # col 0
    e.out_n_a(0x10)
    e.ld_b_n(16)
    e.label("lcd_loop")
    e.ld_a_n(0xAA)
    e.out_n_a(0x11)
    e.ld_a_n(0x55)
    e.out_n_a(0x11)
    e.djnz("lcd_loop")

    # Copy "HELLO TI-84+!" to textShadow row 0 ($8508)
    row0 = b"HELLO TI-84+!"
    e.ld_hl_label("str_row0")
    e.ld_de_nn(0x8508)
    e.ld_bc_nn(len(row0))
    e.ldir()

    # Copy "ROW 2 OK" to textShadow row 1 ($8518)
    row1 = b"ROW 2 OK"
    e.ld_hl_label("str_row1")
    e.ld_de_nn(0x8518)
    e.ld_bc_nn(len(row1))
    e.ldir()

    # Copy "RAM_MARK_42" to RAM at $C100 (for --search testing in RAM)
    ram_mark = b"RAM_MARK_42"
    e.ld_hl_label("str_ram")
    e.ld_de_nn(0xC100)
    e.ld_bc_nn(len(ram_mark))
    e.ldir()

    # Load recognizable register values before hitting breakpoint loop at $0080
    e.ld_bc_nn(0x1234)
    e.ld_de_nn(0x5678)
    e.ld_hl_nn(0x9ABC)
    e.ld_ix_nn(0xBEEF)
    e.ld_iy_nn(0xCAFE)
    e.ld_a_n(0x42)

    e.jp_abs(0x0080)

    e.pad_to(0x0080)
    e.label("halt_loop")
    e.jr("halt_loop")

    e.label("str_row0")
    e.emit_bytes(row0)
    e.label("str_row1")
    e.emit_bytes(row1)
    e.label("str_ram")
    e.emit_bytes(ram_mark)

    code = e.finish()
    rom[0:len(code)] = code

    # Place search markers on Flash page 0x02 (+0x0100) and page 0x03 (+0x0200)
    p2_off = 0x02 * 0x4000 + 0x0100
    rom[p2_off:p2_off + 13] = b"FLASH_MARK_P2"
    p3_off = 0x03 * 0x4000 + 0x0200
    rom[p3_off:p3_off + 4] = bytes([0xDE, 0xAD, 0xBE, 0xEF])

    out_path.write_bytes(rom)


def build_keypad_test_rom(out_path: Path) -> None:
    """Synthetic ROM polling hardware keypad port $01 continuously.

    Group $FE (arrow keys): writes raw port $01 value to $8000, and sets
      $8508 = 'U' / '.', $8509 = 'D' / '.', $850A = 'L' / '.', $850B = 'R' / '.'.
    Group $BF (2ND key = bit 5): writes raw port $01 value to $8001, and sets
      $850C = '2' / '.'.
    """
    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xC000)

    e.label("poll_loop")
    # --- Arrow group ($FE) ---
    e.ld_a_n(0xFE)
    e.out_n_a(0x01)
    e.in_a_n(0x01)
    e.ld_mem_a(0x8000)

    # Save port $01 value in B
    e.emit(0x47)  # LD B, A

    def emit_key_check(bit: int, addr: int, ch: str, tag: str) -> None:
        e.emit(0x78)  # LD A, B
        e.bit_b_a(bit)
        e.jr_z(f"{tag}_dn")
        e.ld_a_n(ord("."))
        e.jr(f"{tag}_st")
        e.label(f"{tag}_dn")
        e.ld_a_n(ord(ch))
        e.label(f"{tag}_st")
        e.ld_mem_a(addr)

    emit_key_check(3, 0x8508, "U", "up")
    emit_key_check(0, 0x8509, "D", "dn")
    emit_key_check(1, 0x850A, "L", "lt")
    emit_key_check(2, 0x850B, "R", "rt")

    # --- 2ND group ($BF, bit 5) ---
    e.ld_a_n(0xBF)
    e.out_n_a(0x01)
    e.in_a_n(0x01)
    e.ld_mem_a(0x8001)
    e.emit(0x47)  # LD B, A
    emit_key_check(5, 0x850C, "2", "sec")

    e.jr("poll_loop")

    code = e.finish()
    rom[0:len(code)] = code
    out_path.write_bytes(rom)


def build_test_8xp(out_path: Path) -> None:
    """Build a valid TI-83F .8xp file with AsmPrgm (BB 6D) + tiny Z80 stub."""
    asm_payload = bytes([0xBB, 0x6D, 0x3E, 0x99, 0xD3, 0x00, 0xC9])
    var_data = struct.pack("<H", len(asm_payload)) + asm_payload

    name = b"TSTPRG\x00\x00"  # 8 bytes
    entry = (
        struct.pack("<HHB", 0x000D, len(var_data), 0x06)  # flag=0x0D, data_len, type=PROTPRGM
        + name
        + struct.pack("<BBH", 0x00, 0x00, len(var_data))  # ver, archived, data_len copy
        + var_data
    )

    comment = b"ti84emu synthetic test program".ljust(42, b"\x00")[:42]
    header = (
        b"**TI83F*"
        + bytes([0x1A, 0x0A, 0x00])
        + comment
        + struct.pack("<H", len(entry))
    )
    checksum = sum(entry) & 0xFFFF
    out_path.write_bytes(header + entry + struct.pack("<H", checksum))


def build_halted_test_rom(out_path: Path) -> None:
    """Synthetic ROM that sets registers/RAM markers and executes DI + HALT."""
    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xC000)
    e.ld_a_n(0x5A)
    e.ld_mem_a(0xC200)
    e.ld_bc_nn(0x3344)
    e.label("halt_loop")
    e.emit(0x76)  # HALT (stays halted with DI; loop back if timer wakes HALT)
    e.jr("halt_loop")

    code = e.finish()
    rom[0:len(code)] = code
    out_path.write_bytes(rom)


def build_ocr_test_rom(out_path: Path) -> None:
    """Synthetic ROM drawing normal & inverted 5x7 glyphs plus a solid cursor block
    directly to the 96x64 LCD framebuffer via ports $10/$11, then halting."""
    # Clean-room 5x7 bitmaps matching ti84emu/src/screen.c
    glyphs = {
        "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
        "B": [0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E],
        "C": [0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E],
        "D": [0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E],
        "W": [0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A],
        "1": [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E],
        ":": [0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00],
        "²": [0x0C, 0x02, 0x04, 0x08, 0x0E, 0x00, 0x00],
        "³": [0x0C, 0x02, 0x04, 0x02, 0x0C, 0x00, 0x00],
        "√": [0x07, 0x04, 0x04, 0x04, 0x14, 0x0C, 0x04],
        "π": [0x00, 0x00, 0x1F, 0x0A, 0x0A, 0x0A, 0x13],
        "≤": [0x01, 0x06, 0x18, 0x06, 0x01, 0x00, 0x1F],
        "≠": [0x02, 0x02, 0x1F, 0x04, 0x1F, 0x08, 0x08],
        "→": [0x00, 0x04, 0x02, 0x1F, 0x02, 0x04, 0x00],
        "₁": [0x00, 0x00, 0x04, 0x0C, 0x04, 0x04, 0x04],
        "[": [0x06, 0x04, 0x04, 0x04, 0x04, 0x04, 0x06],
        "]": [0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0C],
        "Σ": [0x1F, 0x08, 0x04, 0x02, 0x04, 0x08, 0x1F],
        "σ": [0x00, 0x00, 0x0F, 0x12, 0x12, 0x12, 0x0C],
    }
    fb = [[0] * 12 for _ in range(64)]

    def set_px(x: int, y: int, val: int) -> None:
        if 0 <= x < 96 and 0 <= y < 64 and val:
            fb[y][x >> 3] |= 0x80 >> (x & 7)

    def draw_cell(row: int, col: int, ch: str, inverted: bool = False) -> None:
        pat = glyphs.get(ch, [0] * 7)
        x0, y0 = col * 6, row * 8
        for dy in range(8):
            for dx in range(6):
                if dy < 7 and dx < 5:
                    on = (pat[dy] >> (4 - dx)) & 1
                    set_px(x0 + dx, y0 + dy, 0 if (inverted and on) else (1 if (inverted or on) else 0))
                elif inverted:
                    set_px(x0 + dx, y0 + dy, 1)

    # Row 0: normal "AB", 1px left padding bar on col 2 (x=17), inverted "CD" at col 3..4
    draw_cell(0, 0, "A", False)
    draw_cell(0, 1, "B", False)
    for dy in range(8):
        set_px(2 * 6 + 5, dy, 1)
    draw_cell(0, 3, "C", True)
    draw_cell(0, 4, "D", True)

    # Row 1: inverted "1:" at col 0..1, standalone solid black cursor at col 5 (must NOT highlight)
    draw_cell(1, 0, "1", True)
    draw_cell(1, 1, ":", True)
    for dy in range(8):
        for dx in range(6):
            set_px(5 * 6 + dx, 8 + dy, 1)

    # Row 2: inverted "A B" (tests solid-black space bridging inside a highlighted title bar)
    draw_cell(2, 0, "A", True)
    draw_cell(2, 1, " ", True)
    draw_cell(2, 2, "B", True)

    # Row 3: "W" at col 0, 1px-left-shifted "D" at col 4 (x=23, simulating right-aligned OS text),
    # and an unrecognized inverted mini-badge at col 6 (must decode as '?' with no false highlight).
    draw_cell(3, 0, "W", False)
    pat_d = glyphs["D"]
    for dy in range(7):
        for dx in range(5):
            if (pat_d[dy] >> (4 - dx)) & 1:
                set_px(4 * 6 - 1 + dx, 3 * 8 + dy, 1)
    badge = [0x1F, 0x1B, 0x15, 0x11, 0x15, 0x15, 0x1F]
    for dy in range(7):
        for dx in range(5):
            if (badge[dy] >> (4 - dx)) & 1:
                set_px(6 * 6 + dx, 3 * 8 + dy, 1)

    # Row 4: TI-84+ math/keyboard UTF-8 symbols and brackets (1 display column each)
    for col_idx, sym in enumerate(["²", "³", "√", "π", "≤", "≠", "→", "₁", "[", "]", "Σ", "σ"]):
        draw_cell(4, col_idx, sym, False)

    # Pack column-major (12 cols x 64 rows = 768 bytes) for LCD X-increment mode
    lcd_bytes = bytearray()
    for col_byte in range(12):
        for y in range(64):
            lcd_bytes.append(fb[y][col_byte])

    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xC000)

    # LCD ON, 8-bit mode, X-increment, contrast (wait briefly between commands)
    def emit_lcd_delay() -> None:
        e.emit(0x16, 0x18)  # LD D, 24 (~380 T-states)
        lbl = f"d_{len(e.buf)}"
        e.label(lbl)
        e.emit(0x15)        # DEC D
        e.jr_nz(lbl)

    for cmd in (0x03, 0x01, 0x05, 0xD8):
        e.ld_a_n(cmd)
        e.out_n_a(0x10)
        emit_lcd_delay()

    # Loop over 12 columns (0x20..0x2B), writing 64 bytes each
    e.ld_hl_label("lcd_data")
    e.emit(0x0E, 0x0C)  # LD C, 12
    e.label("col_loop")
    e.ld_a_n(0x80)      # row 0
    e.out_n_a(0x10)
    emit_lcd_delay()
    e.emit(0x3E, 0x2C)  # LD A, 0x2C
    e.emit(0x91)        # SUB C  -> 0x20..0x2B
    e.out_n_a(0x10)
    emit_lcd_delay()
    e.ld_b_n(64)
    e.label("row_loop")
    e.emit(0x7E)        # LD A, (HL)
    e.out_n_a(0x11)
    emit_lcd_delay()
    e.emit(0x23)        # INC HL
    e.djnz("row_loop")
    e.emit(0x0D)        # DEC C
    e.jr_nz("col_loop")

    e.label("halt_loop")
    e.emit(0x00)        # NOP (keep CPU unhalted like basic_test.rom so LCD stays active)
    e.jr("halt_loop")

    e.label("lcd_data")
    e.emit_bytes(bytes(lcd_bytes))

    code = e.finish()
    rom[0:len(code)] = code
    out_path.write_bytes(rom)


def build_crash_exc_test_rom(out_path: Path) -> None:
    """Synthetic ROM that loads recognizable registers and jumps into protected
    RAM page 0 at $C000, triggering TILEM_EXC_RAM_EXEC immediately."""
    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xBF00)
    e.ld_bc_nn(0xDEAD)
    e.ld_de_nn(0xBEEF)
    e.ld_a_n(0x77)
    e.jp_abs(0xC000)  # RAM page 0 offset 0x0000 -> restricted RAM exec exception

    code = e.finish()
    rom[0:len(code)] = code
    out_path.write_bytes(rom)


def build_ram_cleared_test_rom(out_path: Path) -> None:
    """Synthetic ROM drawing 'RAM cleared' on LCD row 3 via ports $10/$11."""
    glyphs = {
        "R": [0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11],
        "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
        "M": [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11],
        "c": [0x00, 0x00, 0x0E, 0x10, 0x10, 0x11, 0x0E],
        "l": [0x0C, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
        "e": [0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E],
        "a": [0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F],
        "r": [0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10],
        "d": [0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F],
    }
    fb = [[0] * 12 for _ in range(64)]

    def set_px(x: int, y: int) -> None:
        if 0 <= x < 96 and 0 <= y < 64:
            fb[y][x >> 3] |= 0x80 >> (x & 7)

    msg = "  RAM cleared   "
    for col, ch in enumerate(msg):
        pat = glyphs.get(ch)
        if not pat:
            continue
        x0, y0 = col * 6, 3 * 8
        for dy in range(7):
            for dx in range(5):
                if (pat[dy] >> (4 - dx)) & 1:
                    set_px(x0 + dx, y0 + dy)

    lcd_bytes = bytearray()
    for col_byte in range(12):
        for y in range(64):
            lcd_bytes.append(fb[y][col_byte])

    rom = bytearray([0x00] * ROM_SIZE)
    write_boot_trampoline(rom)

    e = Z80Emitter(0x0000)
    e.di()
    emit_ram_map(e)
    e.ld_sp_nn(0xC000)

    def emit_lcd_delay() -> None:
        e.emit(0x16, 0x18)  # LD D, 24
        lbl = f"d_{len(e.buf)}"
        e.label(lbl)
        e.emit(0x15)        # DEC D
        e.jr_nz(lbl)

    for cmd in (0x03, 0x01, 0x05, 0xD8):
        e.ld_a_n(cmd)
        e.out_n_a(0x10)
        emit_lcd_delay()

    e.ld_hl_label("lcd_data")
    e.emit(0x0E, 0x0C)  # LD C, 12
    e.label("col_loop")
    e.ld_a_n(0x80)
    e.out_n_a(0x10)
    emit_lcd_delay()
    e.emit(0x3E, 0x2C)
    e.emit(0x91)
    e.out_n_a(0x10)
    emit_lcd_delay()
    e.ld_b_n(64)
    e.label("row_loop")
    e.emit(0x7E)
    e.out_n_a(0x11)
    emit_lcd_delay()
    e.emit(0x23)
    e.djnz("row_loop")
    e.emit(0x0D)
    e.jr_nz("col_loop")

    e.label("halt_loop")
    e.emit(0x00)
    e.jr("halt_loop")

    e.label("lcd_data")
    e.emit_bytes(bytes(lcd_bytes))

    code = e.finish()
    rom[0:len(code)] = code
    out_path.write_bytes(rom)


def main() -> None:
    here = Path(__file__).resolve().parent
    build_basic_test_rom(here / "basic_test.rom")
    build_keypad_test_rom(here / "keypad_test.rom")
    build_halted_test_rom(here / "halted_test.rom")
    build_ocr_test_rom(here / "ocr_test.rom")
    build_crash_exc_test_rom(here / "crash_exc_test.rom")
    build_ram_cleared_test_rom(here / "ram_cleared_test.rom")
    build_test_8xp(here / "test_prog.8xp")
    print(f"Generated synthetic test ROMs and test_prog.8xp in {here}")


if __name__ == "__main__":
    main()
