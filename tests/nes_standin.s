; The stand-in NES program of tests/nes_script.inc (ca65; made into
; nes_standin.inc by tests/nes_standin.sh).  Not a game: it works the PPU
; (palette, both nametables, attributes, 64 sprites by OAM DMA, sprite 0
; hit and a mid-frame scroll split, CHR RAM when there is some), the APU
; (both pulses, triangle, noise, the DMC from $D000, the frame IRQ), the
; controller ports and the mappers' registers (MMC1's serial port, MMC3's
; banks and scanline IRQ: on NROM, writes to ROM).
;
; Built twice: for a cartridge (code at $C000, vectors at $FFFA) and, with
; FDS defined, for the Famicom Disk System (the same code, its vectors at
; $DFFA as the BIOS uses them, no mapper writes - $8000-$DFFF is RAM - and
; the disk drive's sound instead of the frame IRQ).

frame   = $00       ; NMIs taken
nmi_ok  = $01       ; set by the NMI
pad1    = $02
pad2    = $03
spr_x   = $04
spr_y   = $05
scroll  = $06
irqs    = $07       ; IRQs taken
apu_irq = $08       ; ... with the APU's frame flag
s0hits  = $09       ; sprite 0 hits seen
tmp     = $0A
period  = $0B
chrbank = $0C
oam     = $0200

.segment "CODE"

reset:
        sei
        cld
        ldx #$40
        stx $4017           ; frame IRQ off
        ldx #$FF
        txs
        inx
        stx $2000
        stx $2001
        stx $4010
        bit $2002
@vb1:   bit $2002
        bpl @vb1
        txa
@clr:   sta $000,x
        sta $100,x
        sta $300,x
        sta $400,x
        sta $500,x
        sta $600,x
        sta $700,x
        inx
        bne @clr
@vb2:   bit $2002
        bpl @vb2

        ; CHR RAM (on CHR ROM: ignored): a pattern of its own
        lda #$00
        sta $2006
        sta $2006
        ldy #$20
@chr:   txa
        eor tmp
        asl a
        adc tmp
        sta $2007
        inx
        bne @chr
        inc tmp
        dey
        bne @chr

        ; the palette
        lda #$3F
        sta $2006
        ldx #$00
        stx $2006
@pal:   lda palette,x
        sta $2007
        inx
        cpx #32
        bne @pal

        ; nametable 0: tile (i * 3 + row) & $7F; nametable 1: (i * 5) & $FF
        lda #$20
        sta $2006
        lda #$00
        sta $2006
        tax
        ldy #4
@nt0:   txa
        asl a
        adc tmp
        and #$7F
        sta $2007
        inc tmp
        inx
        bne @nt0
        dey
        bne @nt0
        lda #$20            ; (the last 64 written were nametable 0's
        sta $2006           ; attributes: these instead)
        lda #$C0
        sta $2006
        ldx #0
@at0:   txa
        eor #$E4
        sta $2007
        inx
        cpx #64
        bne @at0
        lda #$24
        sta $2006
        lda #$00
        sta $2006
        tax
        ldy #4
@nt1:   stx tmp
        txa
        asl a
        asl a
        adc tmp
        sta $2007
        inx
        bne @nt1
        dey
        bne @nt1

        ; the sprites: 64 of them, sprite 0 where the background shows
        ldx #0
@spr:   txa
        asl a
        asl a
        tay
        txa
        asl a
        asl a
        asl a
        adc #24
        sta oam,y           ; Y
        txa
        sta oam+1,y         ; tile
        and #$C3
        sta oam+2,y         ; attributes: palette, flips
        txa
        asl a
        asl a
        asl a
        asl a
        adc #8
        sta oam+3,y         ; X
        inx
        cpx #64
        bne @spr
        lda #40
        sta oam
        sta spr_y
        lda #64
        sta oam+3
        sta spr_x
        lda #$01
        sta oam+1

        ; the APU: every channel
        lda #$0F
        sta $4015
        lda #$BF
        sta $4000
        lda #$00
        sta $4001
        lda #$80
        sta $4002
        sta period
        lda #$01
        sta $4003
        lda #$7A
        sta $4004
        lda #$89
        sta $4005
        lda #$40
        sta $4006
        lda #$09
        sta $4007
        lda #$81
        sta $4008
        lda #$80
        sta $400A
        lda #$08
        sta $400B
        lda #$3C
        sta $400C
        lda #$05
        sta $400E
        lda #$08
        sta $400F
        jsr dmc_start

.ifndef FDS
        ; MMC3: vertical, the scanline IRQ every 32 lines; CHR banks
        lda #$00
        sta $A000
        lda #$20
        sta $C000
        sta $C001
        sta $E001
        ; the APU's frame IRQ
        lda #$00
        sta $4017
.else
        ; the drive's sound: a wave, a pitch, its volume
        lda #$83
        sta $4023
        lda #$80
        sta $4089
        ldx #0
@wave:  txa
        asl a
        and #$3F
        sta $4040,x
        inx
        cpx #64
        bne @wave
        lda #$00
        sta $4089
        lda #$A0
        sta $4080
        lda #$40
        sta $4082
        lda #$02
        sta $4083
.endif
        cli

        lda #$88
        sta $2000
        lda #$1E
        sta $2001

main:   lda nmi_ok
        beq main
        lda #0
        sta nmi_ok

        ; the pads
        lda #$01
        sta $4016
        lda #$00
        sta $4016
        ldx #8
@pad:   lda $4016
        lsr a
        rol pad1
        lda $4017
        lsr a
        rol pad2
        dex
        bne @pad

        ; the sprite follows pad 1
        lda pad1
        and #$01            ; right
        beq :+
        inc spr_x
:       lda pad1
        and #$02            ; left
        beq :+
        dec spr_x
:       lda pad1
        and #$04            ; down
        beq :+
        inc spr_y
:       lda pad1
        and #$08            ; up
        beq :+
        dec spr_y
:       lda spr_x
        sta oam+7
        lda spr_y
        sta oam+4
        lda pad1
        and #$80            ; A: the pulse's duty
        beq :+
        lda #$7F
        sta $4000
:       lda pad1
        eor pad2
        sta oam+9           ; sprite 2's tile: the pads

        ; the pulse's pitch slides
        lda period
        clc
        adc #3
        sta period
        sta $4002

.ifndef FDS
        ; MMC3's CHR banks: R2 the frame's
        lda #$02
        sta $8000
        lda frame
        and #$07
        sta $8001
.endif

        ; sprite 0: wait for its hit (not past the frame), then split
        ldx #0
        ldy #24
@s0a:   bit $2002
        bvc @s0b
        dex
        bne @s0a
        dey
        bne @s0a
@s0b:   ldx #0
        ldy #24
@s0c:   bit $2002
        bvs @hit
        dex
        bne @s0c
        dey
        bne @s0c
        jmp main
@hit:   inc s0hits
        lda frame
        asl a
        sta $2005
        lda #0
        sta $2005
        jmp main

nmi:    pha
        txa
        pha
        tya
        pha
        lda #$02
        sta $4014           ; OAM DMA
        lda #$20            ; the frame's number, a tile on row 2
        sta $2006
        lda frame
        and #$1F
        ora #$40
        sta $2006
        lda frame
        sta $2007
        lda #$3F            ; palette entry 1 cycles
        sta $2006
        lda #$01
        sta $2006
        lda frame
        lsr a
        lsr a
        and #$3F
        sta $2007
        inc scroll
        lda scroll
        sta $2005
        lda #0
        sta $2005
        lda frame
        lsr a
        lsr a
        lsr a
        lsr a
        and #$01
        ora #$88            ; the nametable: every 16 frames the other
        sta $2000
        lda frame
        and #$40            ; greyscale, now and then
        lsr a
        lsr a
        lsr a
        lsr a
        lsr a
        lsr a
        ora #$1E
        sta $2001
        lda frame
        and #$1F
        bne :+
        jsr dmc_start
:       inc frame
        lda #1
        sta nmi_ok
        pla
        tay
        pla
        tax
        pla
        rti

irq:    pha
        inc irqs
        lda $4015           ; (acknowledges the APU's frame flag)
        and #$40
        beq :+
        inc apu_irq
:
.ifndef FDS
        sta $E000           ; MMC3: acknowledge, on again
        sta $E001
        lda #$00            ; R0 the IRQ count's
        sta $8000
        lda irqs
        and #$06
        sta $8001
.else
        lda $4030           ; the drive's
.endif
        pla
        rti

dmc_start:
        lda #$0E
        sta $4010
        lda #$40
        sta $4011
        lda #<(($D000 - $C000) / 64)
        sta $4012
        lda #$10
        sta $4013
        lda #$1F
        sta $4015
        rts

palette:
        .byte $0F, $16, $27, $18, $0F, $1A, $2A, $3A, $0F, $11, $21, $31, $0F, $05, $15, $25
        .byte $0F, $14, $24, $34, $0F, $0B, $1B, $2B, $0F, $06, $26, $36, $0F, $09, $19, $29

.segment "VECTORS"
        .word nmi, reset, irq
