#!/bin/sh
# run_dos.sh DOSBOX-X PROGRAM.EXE [ARGS]: runs a DOS test program without a window,
# in a directory of its own with tests/data/chip8; prints its output, and
# fails unless the last line says "checks passed".
set -e
dosbox=$1
exe=$(realpath "$2")
shift 2
args=$*
here=$(dirname "$(realpath "$0")")
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cp "$exe" "$dir/TEST.EXE"                  # DOS takes 8 letters
cp "$here"/data/chip8/* "$dir"
cat > "$dir/test.conf" <<EOF
[dosbox]
quit warning=false
[cpu]
cycles=max
[autoexec]
@ECHO OFF
MOUNT C $dir
C:
TEST $args > OUT.TXT
EXIT
EOF
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout -s KILL 60 \
    "$dosbox" -conf "$dir/test.conf" -nogui -nomenu -fastlaunch > "$dir/dosbox.log" 2>&1 || true
out=$(find "$dir" -iname out.txt)
[ -n "$out" ] || { echo "no output; DOSBox-X said:"; tail -5 "$dir/dosbox.log"; exit 1; }
tr -d '\r' < "$out"
tail -n 1 "$out" | grep -q 'checks passed'
