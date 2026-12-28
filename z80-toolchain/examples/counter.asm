; Interactive homescreen counter for monochrome TI-84+ / TI-83+ (OS 2.55MP)
; Assembles with: spasm -I tools/z80-toolchain/inc -T counter.asm counter.8xp
;
; Behavior:
;   - Displays:
;       Row 0: HI TI-84+
;       Row 1: COUNT: N   (N = '0'..'9', mirrors byte at appBackUpScreen $9872)
;       Row 2: UP/DN CLEAR
;   - UP    : increment counter (wraps 9 -> 0) and redraw
;   - DOWN  : decrement counter (wraps 0 -> 9) and redraw
;   - CLEAR / ENTER : exit cleanly to TI-OS via ret (SP balanced, IY untouched)
;   - Any other key : ignore and keep waiting

#include "ti83plus.inc"

counterVar = appBackUpScreen    ; $9872 (1-byte counter scratch state)

.org userMem - 2                ; $9D93
.db t2ByteTok, tasmCmp          ; $BB, $6D (AsmPrgm header)

Start:
    set appTextSave, (iy + appFlags)    ; mirror _PutS/_PutC to textShadow ($8508)
    xor a
    ld (counterVar), a                  ; initialize counter to 0

Redraw:
    bcall(_ClrLCDFull)
    bcall(_ClrTxtShd)

    ld hl, 0                    ; curRow = 0, curCol = 0
    ld (curRow), hl
    ld hl, msgTitle
    bcall(_PutS)

    ld hl, $0001                ; curRow = 1, curCol = 0 (LE: L=curRow, H=curCol)
    ld (curRow), hl
    ld hl, msgCount
    bcall(_PutS)

    ld a, (counterVar)
    add a, '0'
    bcall(_PutC)

    ld hl, $0002                ; curRow = 2, curCol = 0
    ld (curRow), hl
    ld hl, msgHint
    bcall(_PutS)

KeyLoop:
    bcall(_GetKey)

    cp kUp
    jr z, HandleUp

    cp kDown
    jr z, HandleDown

    cp kClear
    ret z

    cp kEnter
    ret z

    jr KeyLoop

HandleUp:
    ld a, (counterVar)
    inc a
    cp 10
    jr c, SaveAndRedraw
    xor a                       ; wrap 9 -> 0
    jr SaveAndRedraw

HandleDown:
    ld a, (counterVar)
    or a
    jr nz, DoDec
    ld a, 9                     ; wrap 0 -> 9
    jr SaveAndRedraw
DoDec:
    dec a

SaveAndRedraw:
    ld (counterVar), a
    jr Redraw

msgTitle:
    .db "HI TI-84+", 0
msgCount:
    .db "COUNT: ", 0
msgHint:
    .db "UP/DN CLEAR", 0
