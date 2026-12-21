#pragma once
/*
 * MMSYSTEM.DLL and COMMDLG.DLL, when Windows has them (win16_dll.c).
 *
 * Windows 3.1 has both; Windows 3.0 only with its Multimedia Extensions.
 * GEMU16 doesn't link them, so it starts without them: win16_dll.c has the
 * functions of theirs it calls, which load the DLL the first time and pass
 * the call on, or, when it isn't there, do without:
 *   - timeGetTime: a clock of its own, to the millisecond (GetTickCount
 *     moves in 55 ms steps), from the PC's timer chip;
 *   - waveOut*: no device (MMSYSERR_NODRIVER); the beeper machines' tone
 *     plays on the PC speaker instead (gemu_win16_speaker_*);
 *   - GetOpenFileName: a list of the directory's files (file_chooser.h).
 */
#include <stdbool.h>

bool gemu_win16_has_mmsystem(void);
bool gemu_win16_has_commdlg(void);

/* SOUND.DRV's voice, every Windows 3.x's: a tone of hz for ms, from now
 * (again: instead of what was playing); stop: silent.  open false: no
 * speaker (another program has it). */
bool gemu_win16_speaker_open(void);
void gemu_win16_speaker_play(unsigned hz, unsigned ms);
void gemu_win16_speaker_stop(void);
void gemu_win16_speaker_close(void);

/* The dialog base units: the system font's average character width and
 * height, which dialogs are laid out in (GetDialogBaseUnits(), which
 * Windows 2 hasn't got, measures the font there). */
void gemu_win16_dialog_units(int *cw, int *ch);

#ifdef GEMU_WIN2
#include <windows.h>
/* (Windows 2 build) USER's functions that came with Windows 2, which the
 * same program on Windows 1.0x does without: SetWindowPos (a window's size,
 * where it is, here: MoveWindow there) and IsZoomed (false there: no
 * zooming windows). */
void gemu_win16_set_window_size(HWND hwnd, int w, int h);
bool gemu_win16_is_zoomed(HWND hwnd);
#endif
