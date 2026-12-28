; Minimal monochrome TI-84+ / TI-83+ Hello World program.
; Uses only numeric OS entry-point equates (no TI-copyrighted ti83plus.inc).

#define bcall(addr) rst 28h \ .dw addr

_ClrLCDFull = $4540
_HomeUp     = $4558
_PutS       = $450A
_NewLine    = $452E
userMem     = $9D95

.org userMem - 2
.db $BB, $6D

    bcall(_ClrLCDFull)
    bcall(_HomeUp)
    ld hl, message
    bcall(_PutS)
    bcall(_NewLine)
    ret

message:
    .db "Hello, TI-84+!", 0
