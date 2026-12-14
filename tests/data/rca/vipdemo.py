#!/usr/bin/env python3
"""Writes VIPDEMO.BIN, a demo for the COSMAC VIP, loaded at 0000:

    GEMU -M vip -device vip-keypad -rom VIPDEMO.BIN

A key on the hex keypad is drawn large, and beeps (Q) while it's held; a line
of text goes round below.  The picture is 64x128, one byte row a line: the
interrupt routine only points R0 at the frame and counts the frames in R9.

  0000  the program     0400  the picture (128 rows of 8 bytes)
  03FF  the stack       0800  the keys' digits, 16x32, 64 bytes each
"""
import os
import sys

FONT = {  # 5x7, a row a number, the leftmost dot the highest of 5 bits
    ' ': (0, 0, 0, 0, 0, 0, 0),
    '0': (14, 17, 19, 21, 25, 17, 14), '1': (4, 12, 4, 4, 4, 4, 14),
    '2': (14, 17, 1, 2, 4, 8, 31),     '3': (31, 2, 4, 2, 1, 17, 14),
    '4': (2, 6, 10, 18, 31, 2, 2),     '5': (31, 16, 30, 1, 1, 17, 14),
    '6': (6, 8, 16, 30, 17, 17, 14),   '7': (31, 1, 2, 4, 8, 8, 8),
    '8': (14, 17, 17, 14, 17, 17, 14), '9': (14, 17, 17, 15, 1, 2, 12),
    'A': (14, 17, 17, 31, 17, 17, 17), 'B': (30, 17, 17, 30, 17, 17, 30),
    'C': (14, 17, 16, 16, 16, 17, 14), 'D': (30, 17, 17, 17, 17, 17, 30),
    'E': (31, 16, 16, 30, 16, 16, 31), 'F': (31, 16, 16, 30, 16, 16, 16),
    'G': (14, 17, 16, 23, 17, 17, 15), 'I': (14, 4, 4, 4, 4, 4, 14),
    'K': (17, 18, 20, 24, 20, 18, 17), 'M': (17, 27, 21, 21, 17, 17, 17),
    'O': (14, 17, 17, 17, 17, 17, 14), 'P': (30, 17, 17, 30, 16, 16, 16),
    'R': (30, 17, 17, 30, 20, 18, 17), 'S': (15, 16, 16, 14, 1, 1, 30),
    'U': (17, 17, 17, 17, 17, 17, 14), 'V': (17, 17, 17, 17, 17, 10, 4),
    'Y': (17, 17, 10, 4, 4, 4, 4),
}
KEY_ROW, KEY_BYTE, TEXT_ROW = 64, 3, 112

PROGRAM = """
        LDI 0  ; PHI 1 ; PHI 3 ; LDI int ; PLO 1
        LDI 3  ; PHI 2 ; LDI 255 ; PLO 2       # R2 = 03FF, X: the stack
        LDI main ; PLO 3 ; SEP 3

intret: LDXA ; RET
int:    DEC 2 ; SAV ; DEC 2 ; STR 2
        LDI 4 ; PHI 0 ; LDI 0 ; PLO 0          # DMA from 0400
        INC 9 ; BR intret

main:   SEX 2 ; INP 1                          # the display on
        GLO 9 ; PLO 8
frame:  GLO 8 ; STR 2 ; GLO 9 ; XOR ; BZ frame # until R9 counts
        GLO 9 ; PLO 8
start:  B1 start                               # EF1: the picture's first lines,
end:    BN1 end                                # and its last

        INP 1 ; PLO 12 ; XRI 255 ; BNZ key     # the key held, or FF
        REQ ; BR text
key:    SEQ
        GLO 12 ; SHR ; SHR ; ADI 8 ; PHI 11    # RB = 0800 + key * 64
        GLO 12 ; SHL ; SHL ; SHL ; SHL ; SHL ; SHL ; PLO 11
        LDI keyhi ; PHI 10 ; LDI keylo ; PLO 10
        LDI 32 ; PLO 13
row:    LDA 11 ; STR 10 ; INC 10 ; LDA 11 ; STR 10
        GLO 10 ; ADI 7 ; PLO 10 ; GHI 10 ; ADCI 0 ; PHI 10
        DEC 13 ; GLO 13 ; BNZ row

text:   LDI texthi ; PHI 10 ; LDI textlo ; PLO 10
        LDI 7 ; PLO 13
line:   GLO 10 ; ADI 7 ; PLO 11 ; GHI 10 ; PHI 11
        LDN 11 ; SHR                           # the dot that comes round
        LDI 8 ; PLO 14
shift:  LDN 10 ; SHRC ; STR 10 ; INC 10
        DEC 14 ; GLO 14 ; BNZ shift
        DEC 13 ; GLO 13 ; BNZ line
        BR frame
"""

REG = {'INC': 0x10, 'DEC': 0x20, 'LDA': 0x40, 'STR': 0x50, 'GLO': 0x80, 'GHI': 0x90,
       'PLO': 0xA0, 'PHI': 0xB0, 'SEP': 0xD0, 'SEX': 0xE0, 'LDN': 0x00, 'INP': 0x68}
IMM = {'LDI': 0xF8, 'XRI': 0xFB, 'ADI': 0xFC, 'ADCI': 0x7C, 'BR': 0x30, 'BZ': 0x32, 'BNZ': 0x3A,
       'B1': 0x34, 'BN1': 0x3C}
ONE = {'RET': 0x70, 'LDXA': 0x72, 'SHRC': 0x76, 'SAV': 0x78, 'REQ': 0x7A, 'SEQ': 0x7B,
       'XOR': 0xF3, 'SHR': 0xF6, 'SHL': 0xFE}


def assemble(source, names):
    code, uses = bytearray(), []
    for text in source.splitlines():
        text = text.split('#')[0]
        if ':' in text:
            label, text = text.split(':')
            names[label.strip()] = len(code)
        for insn in filter(None, (i.split() for i in text.split(';'))):
            op = insn[0]
            if op in ONE:
                code.append(ONE[op])
            elif op in REG:
                code.append(REG[op] + int(insn[1]))
            else:
                code.append(IMM[op])
                uses.append((len(code), insn[1]))
                code.append(0)
    for at, name in uses:
        code[at] = names[name] if name in names else int(name)
    assert len(code) <= 256, 'branches stay in their page'
    return code


def draw(frame, text, x, row, wide, tall, width=64):
    """text in dots of wide x tall at (x, row) of a bitmap width across"""
    for char in text:
        for r, bits in enumerate(FONT[char]):
            for c in range(5):
                if not bits >> (4 - c) & 1:
                    continue
                for dy in range(tall):
                    for dx in range(wide):
                        px = x + c * wide + dx
                        frame[(row + r * tall + dy) * (width // 8) + px // 8] |= 0x80 >> (px % 8)
        x += 6 * wide


def build():
    picture = bytearray(1024)
    draw(picture, 'COSMAC', 14, 6, 1, 2)
    draw(picture, 'VIP', 5, 24, 3, 3)
    draw(picture, 'PRESS KEY', 5, 50, 1, 1)
    draw(picture, 'GEMU16', 14, TEXT_ROW, 1, 1)
    for row in (0, 1, 126, 127):
        picture[row * 8:row * 8 + 8] = b'\xff' * 8
    digits = bytearray()
    for char in '0123456789ABCDEF':
        digit = bytearray(64)
        draw(digit, char, 1, 2, 3, 4, width=16)
        digits += digit
    key, text = 0x400 + KEY_ROW * 8 + KEY_BYTE, 0x400 + TEXT_ROW * 8
    code = assemble(PROGRAM, {'keyhi': key >> 8, 'keylo': key & 255,
                              'texthi': text >> 8, 'textlo': text & 255})
    return bytes(code.ljust(0x400, b'\0') + picture + digits)


if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), 'VIPDEMO.BIN')
    with open(out, 'wb') as f:
        f.write(build())
