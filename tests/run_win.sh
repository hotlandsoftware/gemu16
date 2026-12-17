#!/bin/sh
# run_win.sh DOSBOX-X WIN31DIR PROGRAM.EXE: runs a Windows 3.1 test program
# without a window: Windows (WIN31DIR/WINDOWS, copied) in DOSBox-X, starting
# the program, in a directory of its own; it writes OUT.TXT and ends
# Windows.  Prints its output, and fails unless the last line says "checks
# passed".  (For what the 640K of DOS can't hold.)
# (Killed after 15 minutes: check-nes takes about 6.)
set -e
dosbox=$1
win=$(realpath "$2")
exe=$(realpath "$3")
[ -f "$win/WINDOWS/WIN.COM" ] || { echo "no Windows 3.1 in $win (WIN31=...)"; exit 1; }
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
cp -r "$win/WINDOWS" "$dir/WINDOWS"
mkdir -p "$dir/WINDOWS/TEMP"
cp "$exe" "$dir/TEST.EXE"
cat > "$dir/test.conf" <<EOF
[dosbox]
quit warning=false
memsize=64
[cpu]
cputype=pentium
core=normal
cycles=max
[autoexec]
@ECHO OFF
MOUNT C $dir
C:
SET PATH=C:\\WINDOWS;
SET TEMP=C:\\WINDOWS\\TEMP
C:\\WINDOWS\\WIN.COM C:\\TEST.EXE
EXIT
EOF
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout -s KILL 900 \
    "$dosbox" -conf "$dir/test.conf" -nogui -nomenu -fastlaunch > "$dir/dosbox.log" 2>&1 || true
out=$(find "$dir" -maxdepth 1 -iname out.txt)
[ -n "$out" ] || { echo "no output; DOSBox-X said:"; tail -5 "$dir/dosbox.log"; exit 1; }
tr -d '\r' < "$out"
tr -d '\r' < "$out" | tail -1 | grep -q "checks passed"
