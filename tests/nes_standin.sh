#!/bin/sh
# Makes tests/nes_standin.inc from tests/nes_standin.s (ca65 and ld65, of
# cc65): the stand-in program's code and vectors, for a cartridge and for
# the FDS.  Run from the repository's top.
set -e
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for kind in cart fds; do
    if [ $kind = cart ]; then def=; vec=FFFA; else def="-D FDS"; vec=DFFA; fi
    cat > "$t/$kind.cfg" <<CFG
MEMORY { C: start = \$C000, size = \$1000, file = "$t/$kind.code";
         V: start = \$$vec, size = 6, file = "$t/$kind.vec"; }
SEGMENTS { CODE: load = C, type = ro; VECTORS: load = V, type = ro; }
CFG
    ca65 $def -o "$t/$kind.o" tests/nes_standin.s
    ld65 -C "$t/$kind.cfg" "$t/$kind.o"
done
{
    echo "/* The stand-in NES program (tests/nes_standin.s, by nes_standin.sh):"
    echo " * its code, at \$C000, and its vectors - a cartridge's at \$FFFA, the"
    echo " * FDS's at \$DFFA.  Generated, do not edit. */"
    for kind in cart fds; do
        for part in code vec; do
            echo "static const unsigned char nes_standin_${kind}_${part}[] = {"
            od -An -v -tx1 "$t/$kind.$part" | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1, /g; s/^/   /; s/ *$//'
            echo "};"
        done
    done
} > tests/nes_standin.inc
