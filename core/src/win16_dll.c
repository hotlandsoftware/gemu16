/*
 * MMSYSTEM.DLL and COMMDLG.DLL, when Windows has them: see win16_dll.h.
 *
 * The functions below have the DLLs' names, so the rest of GEMU16 calls
 * them as it would the DLLs'.  The DLL is looked for once: loaded already
 * (Windows 3.1 loads MMSYSTEM as it starts), or as a file where Windows
 * would find it - LoadLibrary isn't tried on a file that isn't there, as
 * Windows 3.0 then asks the user to put in a disk.
 */
#include "win16_dll.h"
#include "file_chooser.h"
#include "list_dialog_win16.h"
#include <windows.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <conio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ── Loading ─────────────────────────────────────────────────────────────── */

typedef struct {
    const char *file, *module;
    HINSTANCE   h;
    bool        tried;
} Dll;

static Dll mmsystem = { "MMSYSTEM.DLL", "MMSYSTEM" };
static Dll commdlg  = { "COMMDLG.DLL",  "COMMDLG" };

static void free_dlls(void) {
    /* a Win16 program's LoadLibrary isn't undone when it ends */
    if (mmsystem.h) FreeLibrary(mmsystem.h);
    if (commdlg.h)  FreeLibrary(commdlg.h);
    mmsystem.h = commdlg.h = 0;
}

static HINSTANCE load(Dll *d) {
    if (d->tried) return d->h;
    d->tried = true;
#ifdef GEMU_WIN2
    return 0;                   /* (both came with Windows 3.0 or later) */
#endif
    OFSTRUCT of;
    if (!GetModuleHandle(d->module) && OpenFile(d->file, &of, OF_EXIST) == HFILE_ERROR)
        return 0;
    HINSTANCE h = LoadLibrary(d->file);
    if ((UINT)h < 32) return 0;                     /* (an error number) */
    static bool registered;
    if (!registered) registered = atexit(free_dlls) == 0;
    d->h = h;
    return h;
}

static FARPROC proc(Dll *d, const char *name) {
    HINSTANCE h = load(d);
    return h ? GetProcAddress(h, name) : NULL;
}

bool gemu_win16_has_mmsystem(void) { return load(&mmsystem) != 0; }
bool gemu_win16_has_commdlg(void)  { return load(&commdlg) != 0; }

/* MMSYSTEM's function `name`, looked up once, as p */
typedef DWORD (WINAPI *MmDword)(void);
typedef UINT  (WINAPI *MmUint)(UINT);
typedef UINT  (WINAPI *MmOpen)(HWAVEOUT FAR *, UINT, const WAVEFORMAT FAR *, DWORD, DWORD, DWORD);
typedef UINT  (WINAPI *MmWo)(HWAVEOUT);
typedef UINT  (WINAPI *MmHdr)(HWAVEOUT, WAVEHDR FAR *, UINT);
typedef BOOL  (WINAPI *CdOpen)(LPOPENFILENAME);
#define MM(name, type) \
    static type p = NULL; static bool looked; \
    if (!looked) { p = (type)proc(&mmsystem, name); looked = true; }

/* ── The clock without MMSYSTEM ──────────────────────────────────────────── */

/* The timer chip's channel 0: its count, latched (Windows' 386 enhanced
 * mode passes it on from its own timer) */
static unsigned pit_count(void) {
    outp(0x43, 0x00);
    unsigned lo = inp(0x40);
    return lo | inp(0x40) << 8;
}

/* What GetTickCount says, to the millisecond (Windows 3.0's timer device
 * has no clock for programs, as MMSYSTEM's TIMER.DRV is): how far the chip has counted
 * down since the last call (once around between two of Windows' ticks;
 * twice, by twos, in the BIOS's mode 3: found by comparing the two), kept
 * within a tick of GetTickCount - which catches up after a long wait. */
static uint32_t pit_ms(void) {
    static bool started;
    static unsigned last;
    static uint32_t ms, frac, start_tick, counted, per_ms = 1193;
    DWORD t = GetTickCount();
#ifdef GEMU_WIN2
    /* (Windows 1.0x's GetTickCount counts the timer's ticks, 18.2 a
     * second, not milliseconds: 65536 / 1193182 s each) */
    static int ticks_only = -1;
    if (ticks_only < 0) ticks_only = LOBYTE(LOWORD(GetVersion())) < 2;
    if (ticks_only) t = (DWORD)((uint64_t)t * 65536000UL / 1193182UL);
#endif
    unsigned c = pit_count();
    if (!started) {
        started = true;
        last = c;
        ms = start_tick = t;
        return ms;
    }
    uint32_t d;
    if (c <= last) d = last - c;
    else if (c - last < 4096) d = 0;                /* a count misread: not going back */
    else d = (uint32_t)last + 65536 - c;            /* around once more */
    if (d || c < last) last = c;
    counted += d;
    if (per_ms == 1193 && t - start_tick >= 1100 && counted / (t - start_tick) > 1900)
        per_ms = 2386;                              /* counting by twos */
    frac += d;
    ms += frac / per_ms;
    frac %= per_ms;
    if ((long)(t - ms) > 55) ms = t;                /* (a long wait: caught up) */
    if ((long)(ms - t) > 55) ms = t + 55;
    return ms;
}

#ifdef GEMU_REALMODE
/* (real mode: the DLLs' names have their headers' calling convention, not
 * codeseg.h's loadds, whose frame keeps the caller's DS at [bp-2]; Windows
 * needs it there when a call into the DLL - its code loading - discards
 * the code it returns to) */
#pragma aux (__pascal) timeGetTime loadds
#pragma aux (__pascal) timeBeginPeriod loadds
#pragma aux (__pascal) timeEndPeriod loadds
#pragma aux (__pascal) waveOutOpen loadds
#pragma aux (__pascal) waveOutClose loadds
#pragma aux (__pascal) waveOutPrepareHeader loadds
#pragma aux (__pascal) waveOutUnprepareHeader loadds
#pragma aux (__pascal) waveOutWrite loadds
#pragma aux (__pascal) waveOutReset loadds
#pragma aux (__pascal) GetOpenFileName loadds
#endif

/* ── MMSYSTEM ────────────────────────────────────────────────────────────── */

DWORD WINAPI timeGetTime(void) {
    MM("TIMEGETTIME", MmDword)
    return p ? p() : pit_ms();
}

UINT WINAPI timeBeginPeriod(UINT ms) {
    MM("TIMEBEGINPERIOD", MmUint)
    return p ? p(ms) : 0;
}

UINT WINAPI timeEndPeriod(UINT ms) {
    MM("TIMEENDPERIOD", MmUint)
    return p ? p(ms) : 0;
}

UINT WINAPI waveOutOpen(HWAVEOUT FAR *wo, UINT dev, const WAVEFORMAT FAR *f,
                        DWORD cb, DWORD inst, DWORD flags) {
    MM("WAVEOUTOPEN", MmOpen)
    return p ? p(wo, dev, f, cb, inst, flags) : MMSYSERR_NODRIVER;
}

UINT WINAPI waveOutClose(HWAVEOUT wo) {
    MM("WAVEOUTCLOSE", MmWo)
    return p ? p(wo) : MMSYSERR_NODRIVER;
}

UINT WINAPI waveOutPrepareHeader(HWAVEOUT wo, WAVEHDR FAR *h, UINT n) {
    MM("WAVEOUTPREPAREHEADER", MmHdr)
    return p ? p(wo, h, n) : MMSYSERR_NODRIVER;
}

UINT WINAPI waveOutUnprepareHeader(HWAVEOUT wo, WAVEHDR FAR *h, UINT n) {
    MM("WAVEOUTUNPREPAREHEADER", MmHdr)
    return p ? p(wo, h, n) : MMSYSERR_NODRIVER;
}

UINT WINAPI waveOutWrite(HWAVEOUT wo, WAVEHDR FAR *h, UINT n) {
    MM("WAVEOUTWRITE", MmHdr)
    return p ? p(wo, h, n) : MMSYSERR_NODRIVER;
}

UINT WINAPI waveOutReset(HWAVEOUT wo) {
    MM("WAVEOUTRESET", MmWo)
    return p ? p(wo) : MMSYSERR_NODRIVER;
}

/* ── The PC speaker ──────────────────────────────────────────────────────────
 * SOUND.DRV's, opened (so no other program has it) - and in 386 enhanced
 * mode played through it too.  In standard and real mode its notes, as
 * measured, last nearly 3 times as long as in 386 enhanced mode and stop
 * up to a second after StopSound: there the speaker is played directly, as
 * the DOS programs do (tone_out_dos.c), the PIT's counter 2 making the
 * square wave, and a timer ending it - only 386 enhanced mode keeps the
 * ports for itself. */

typedef int (WINAPI *SndVoid)(void);
typedef int (WINAPI *SndVoice)(int voice, DWORD freq, int duration);
static SndVoid  snd_open, snd_close, snd_start, snd_stop;
static SndVoice snd_voice;
static bool     snd_opened, spk_direct;
static UINT     spk_timer;

static void spk_off(void) {
    if (spk_timer) { KillTimer(0, spk_timer); spk_timer = 0; }
    outp(0x61, inp(0x61) & 0xFC);
}

void CALLBACK __export gemu_win16_speaker_timer(HWND hwnd, UINT msg, UINT id, DWORD now) {
    (void)hwnd; (void)msg; (void)id; (void)now;
    spk_off();
}

bool gemu_win16_speaker_open(void) {
    if (snd_opened) return true;
#ifdef GEMU_WIN2
    spk_direct = true;          /* (no GetWinFlags; and no enhanced mode) */
#else
    spk_direct = !(GetWinFlags() & WF_ENHANCED);
#endif
    if (spk_direct) {
        /* (not SOUND.DRV's OpenSound() even: it sets the PIT's counter 0
           going faster, for its notes, and that's GEMU's clock here) */
        snd_opened = true;
        return true;
    }
    HINSTANCE h = GetModuleHandle("SOUND");     /* loaded with Windows */
    if (!h) return false;
    snd_open  = (SndVoid)GetProcAddress(h, "OPENSOUND");
    snd_close = (SndVoid)GetProcAddress(h, "CLOSESOUND");
    snd_start = (SndVoid)GetProcAddress(h, "STARTSOUND");
    snd_stop  = (SndVoid)GetProcAddress(h, "STOPSOUND");
    snd_voice = (SndVoice)GetProcAddress(h, "SETVOICESOUND");
    if (!snd_open || !snd_close || !snd_start || !snd_stop || !snd_voice) return false;
    snd_opened = snd_open() > 0;                /* (voices; < 0: in use) */
    return snd_opened;
}

void gemu_win16_speaker_play(unsigned hz, unsigned ms) {
    if (!snd_opened) return;
    if (spk_direct) {
        unsigned divisor = hz < 19 ? 0xFFFFu : (unsigned)(1193182uL / hz);
        if (spk_timer) KillTimer(0, spk_timer);
        spk_timer = SetTimer(0, 0, ms ? ms : 1, (TIMERPROC)gemu_win16_speaker_timer);
        if (!spk_timer) { spk_off(); return; }  /* (no timer to end it: no note) */
        outp(0x43, 0xB6);                       /* counter 2, square wave */
        outp(0x42, divisor & 0xFF);
        outp(0x42, divisor >> 8);
        outp(0x61, inp(0x61) | 3);              /* the speaker on, from the counter */
        return;
    }
    snd_stop();                                 /* (empties the queue) */
    /* the frequency in its high word; the length in 192ths of a quarter note
     * at the default 120 a minute: 2.6 ms (measured on Windows 3.0) */
    uint32_t units = ((uint32_t)ms * 96 + 249) / 250;
    snd_voice(1, (DWORD)hz << 16, units < 1 ? 1 : units > 32767 ? 32767 : (int)units);
    snd_start();
}

void gemu_win16_speaker_stop(void) {
    if (!snd_opened) return;
    if (spk_direct) spk_off();
    else snd_stop();
}

void gemu_win16_speaker_close(void) {
    if (!snd_opened) return;
    gemu_win16_speaker_stop();
    if (!spk_direct) snd_close();
    snd_opened = false;
}

/* ── COMMDLG ─────────────────────────────────────────────────────────────── */

static HWND chooser_owner;

static int chooser_list(const char *title, const char *prompt, const char *const *items,
                        int n, int sel) {
    return gemu_list_dialog_win16(chooser_owner, title, prompt, "Open", items, n, sel);
}

static bool chooser_line(const char *title, const char *prompt, char *buf, size_t len) {
    return gemu_line_dialog_win16(chooser_owner, title, prompt, buf, len);
}

BOOL WINAPI GetOpenFileName(LPOPENFILENAME ofn) {
    static CdOpen p;
    static bool looked;
    if (!looked) { p = (CdOpen)proc(&commdlg, "GETOPENFILENAME"); looked = true; }
    if (p) return p(ofn);

    /* no Open dialog: a list of the files of the filter's chosen type instead */
    static const GemuChooserUi ui = { chooser_list, chooser_line };
    char path[144], patterns[64];
    patterns[0] = 0;
    if (ofn->lpstrFilter) {             /* "name\0patterns\0" pairs, \0 at the end */
        LPCSTR f = ofn->lpstrFilter;
        DWORD want = ofn->nFilterIndex ? ofn->nFilterIndex : 1;
        for (DWORD i = 1; *f; i++) {
            f += _fstrlen(f) + 1;       /* the name */
            if (i == want) {
                if (_fstrlen(f) < sizeof(patterns)) _fstrcpy(patterns, f);
                break;
            }
            f += _fstrlen(f) + 1;       /* its patterns */
        }
    }
    chooser_owner = ofn->hwndOwner;
    if (!gemu_choose_file_matching(&ui, ofn->lpstrTitle ? ofn->lpstrTitle : "Open", patterns,
                                   path, sizeof(path)))
        return FALSE;
    if (strlen(path) >= ofn->nMaxFile) return FALSE;
    _fstrcpy(ofn->lpstrFile, path);
    return TRUE;
}

/* ── Dialog units ────────────────────────────────────────────────────────── */

void gemu_win16_dialog_units(int *cw, int *ch) {
#ifdef GEMU_WIN2
    TEXTMETRIC tm;
    HDC dc = GetDC(0);
    HFONT old = SelectObject(dc, GetStockObject(SYSTEM_FONT));
    GetTextMetrics(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(0, dc);
    *cw = tm.tmAveCharWidth;
    *ch = tm.tmHeight;
#else
    DWORD u = GetDialogBaseUnits();
    *cw = LOWORD(u);
    *ch = HIWORD(u);
#endif
}

#ifdef GEMU_WIN2
/* USER's function `name`, if this Windows has it (Windows 1.0x hasn't got
 * all of Windows 2's): looked up once.  Windows 1.0x hangs looking a name
 * up that USER hasn't got, so there it isn't asked at all. */
static FARPROC user_proc(const char *name) {
    if (LOBYTE(LOWORD(GetVersion())) < 2) return NULL;
    HINSTANCE h = GetModuleHandle("USER");
    return h ? GetProcAddress(h, name) : NULL;
}

typedef BOOL (WINAPI *SwpFn)(HWND, HWND, int, int, int, int, UINT);
typedef BOOL (WINAPI *HwndFn)(HWND);

void gemu_win16_set_window_size(HWND hwnd, int w, int h) {
    static SwpFn swp;
    static bool looked;
    if (!looked) { swp = (SwpFn)user_proc("SETWINDOWPOS"); looked = true; }
    if (swp) {
        swp(hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    RECT r;
    GetWindowRect(hwnd, &r);
    MoveWindow(hwnd, r.left, r.top, w, h, TRUE);
}

bool gemu_win16_is_zoomed(HWND hwnd) {
    static HwndFn zoomed;
    static bool looked;
    if (!looked) { zoomed = (HwndFn)user_proc("ISZOOMED"); looked = true; }
    return zoomed && zoomed(hwnd);
}
#endif
