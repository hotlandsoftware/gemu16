/*
 * The NES front end: the window and its input bindings, battery and FDS
 * save files, Game Genie codes, media changes, savevm/loadvm, and the run
 * loop with its pacing.  The console itself is machine_nes.c, used through
 * nes.h.
 *
 * (GEMU's nes_frontend.c.  GEMU16: not yet the -device crt picture, the
 * Debug menu's hex editor, Game Genie and cartridge pin windows, R.O.B.'s
 * window, Lua or netplay - nothing is in a netplay game here; the battery
 * question is a message box; save states are files.)
 */
#include "nes_frontend.h"
#include "gemu/dev/screen.h"
#include "gemu/util.h"
#include "fds.h"
#include "gemu/screendump.h"
#include "gemu/gemu_display.h"
#include "gemu/audio_out.h"
#include "gemu/console.h"
#include "gemu/memory.h"
#include "gemu/gemu.h"
#include "nes_cheats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <inttypes.h>
#include <strings.h>

/* One NES per process: the front end's state is file-scope. */
static GemuDisplay *g_display;      /* display+input handle (NULL if headless) */
static bool         g_battery_autosave;   /* user opted in to save SRAM on exit */
static char         g_sav_path[512];      /* <config>/<game>.sav */

/* (GEMU16) No netplay here: never in a game. */
static bool nes_np_active(void) { return false; }

/* ── NES controller action table ─────────────────────────────────────────── */
/* GEMU_ACTION(n) = 1u<<n; NES_BTN_* happen to match, so ctrl_state[0] = held & 0xFF */
#define NES_2P_N_ACTIONS 16

#define NES_FC2MIC_N_ACTIONS 15
static const GemuActionDef nes_fc2mic_actions[NES_FC2MIC_N_ACTIONS] = {
    /* nes-controller page (P1: full controller with Select + Start) */
    { "A",         GEMU_ACTION(0),  "z"           },
    { "B",         GEMU_ACTION(1),  "x"           },
    { "Select",    GEMU_ACTION(2),  "Right Shift" },
    { "Start",     GEMU_ACTION(3),  "Return"      },
    { "Up",        GEMU_ACTION(4),  "Up"          },
    { "Down",      GEMU_ACTION(5),  "Down"        },
    { "Left",      GEMU_ACTION(6),  "Left"        },
    { "Right",     GEMU_ACTION(7),  "Right"       },
    /* famicom-mic page (P2: no Select/Start on FC2 hardware) */
    { "P2 A",      GEMU_ACTION(8),  "a"           },
    { "P2 B",      GEMU_ACTION(9),  "s"           },
    { "P2 Up",     GEMU_ACTION(12), "i"           },
    { "P2 Down",   GEMU_ACTION(13), "k"           },
    { "P2 Left",   GEMU_ACTION(14), "j"           },
    { "P2 Right",  GEMU_ACTION(15), "l"           },
    { "Send Mic",  GEMU_ACTION(16), "m"           },
};

/* The Family BASIC keyboard's 72 keys on the host's, by position where the
 * layouts agree (the Famicom's is Japanese: @ [ ] after P, : ] after ;),
 * the rest where they're handy.  Row, column, $4017 bit (1-4), host keys
 * (SDL key names, either one). */
static const struct { uint8_t row, col, bit; const char *key, *alt; } nes_kb_map[] = {
    {0,0,1,"F8"},     {0,0,2,"Return"}, {0,0,3,"]"},  {0,0,4,"\\"},          /* F8 RETURN [ ] */
    {0,1,1,"Right Alt"}, {0,1,2,"Right Shift"}, {0,1,3,"`"}, {0,1,4,"End","Pause"}, /* KANA RSHIFT YEN STOP */
    {1,0,1,"F7"},     {1,0,2,"["},      {1,0,3,"'"},  {1,0,4,";"},           /* F7 @ : ; */
    {1,1,1,"PageDown"}, {1,1,2,"/"},    {1,1,3,"-"},  {1,1,4,"="},           /* _ / - ^ */
    {2,0,1,"F6"}, {2,0,2,"O"}, {2,0,3,"L"}, {2,0,4,"K"},
    {2,1,1,"."},  {2,1,2,","}, {2,1,3,"P"}, {2,1,4,"0"},
    {3,0,1,"F5"}, {3,0,2,"I"}, {3,0,3,"U"}, {3,0,4,"J"},
    {3,1,1,"M"},  {3,1,2,"N"}, {3,1,3,"9"}, {3,1,4,"8"},
    {4,0,1,"F4"}, {4,0,2,"Y"}, {4,0,3,"G"}, {4,0,4,"H"},
    {4,1,1,"B"},  {4,1,2,"V"}, {4,1,3,"7"}, {4,1,4,"6"},
    {5,0,1,"F3"}, {5,0,2,"T"}, {5,0,3,"R"}, {5,0,4,"D"},
    {5,1,1,"F"},  {5,1,2,"C"}, {5,1,3,"5"}, {5,1,4,"4"},
    {6,0,1,"F2"}, {6,0,2,"W"}, {6,0,3,"S"}, {6,0,4,"A"},
    {6,1,1,"X"},  {6,1,2,"Z"}, {6,1,3,"E"}, {6,1,4,"3"},
    {7,0,1,"F1"}, {7,0,2,"Escape"}, {7,0,3,"Q"}, {7,0,4,"Left Ctrl","Tab"},  /* F1 ESC Q CTR */
    {7,1,1,"Left Shift"}, {7,1,2,"Left Alt"}, {7,1,3,"1"}, {7,1,4,"2"},     /* LSHIFT GRPH 1 2 */
    {8,0,1,"Home"}, {8,0,2,"Up"}, {8,0,3,"Right"}, {8,0,4,"Left"},           /* CLR/HOME, cursor */
    {8,1,1,"Down"}, {8,1,2,"Space"}, {8,1,3,"Backspace","Delete"}, {8,1,4,"Insert"}, /* DEL INS */
};

/* The keyboard's keys from the host's, each frame. */
static void nes_kb_poll(NesState *s) {
    memset(s->kb_keys, 0, sizeof s->kb_keys);
    if (!g_display) return;
    for (size_t i = 0; i < sizeof nes_kb_map / sizeof nes_kb_map[0]; i++) {
        bool held = gemu_display_is_key_held(g_display, nes_kb_map[i].key) ||
                    (nes_kb_map[i].alt && gemu_display_is_key_held(g_display, nes_kb_map[i].alt));
        if (held) s->kb_keys[nes_kb_map[i].row][nes_kb_map[i].col] |= (uint8_t)(1u << nes_kb_map[i].bit);
    }
}

static const GemuActionDef nes_2p_actions[NES_2P_N_ACTIONS] = {
    { "A",        GEMU_ACTION(0),  "z"           },
    { "B",        GEMU_ACTION(1),  "x"           },
    { "Select",   GEMU_ACTION(2),  "Right Shift" },
    { "Start",    GEMU_ACTION(3),  "Return"      },
    { "Up",       GEMU_ACTION(4),  "Up"          },
    { "Down",     GEMU_ACTION(5),  "Down"        },
    { "Left",     GEMU_ACTION(6),  "Left"        },
    { "Right",    GEMU_ACTION(7),  "Right"       },
    { "P2 A",      GEMU_ACTION(8),  "" },
    { "P2 B",      GEMU_ACTION(9),  "" },
    { "P2 Select", GEMU_ACTION(10), "" },
    { "P2 Start",  GEMU_ACTION(11), "" },
    { "P2 Up",     GEMU_ACTION(12), "" },
    { "P2 Down",   GEMU_ACTION(13), "" },
    { "P2 Left",   GEMU_ACTION(14), "" },
    { "P2 Right",  GEMU_ACTION(15), "" },
};

/* A Super NES controller (snes-controller) in port 1 or 2: its first eight
 * buttons in that port's NES bits (SNES B and Y where NES A and B are), its
 * A X L R in bits 20-23 (port 1) or 24-27 (port 2).  Names of their own, so
 * they keep their keys apart from an NES pad's in [nes-controller]. */
#define SNES_EXT_SHIFT(port) ((port) ? 24 : 20)
static const GemuActionDef snes_pad_actions[2][12] = {
    {
        { "SNES B",      GEMU_ACTION(0),  "z"           },
        { "SNES Y",      GEMU_ACTION(1),  "a"           },
        { "SNES Select", GEMU_ACTION(2),  "Right Shift" },
        { "SNES Start",  GEMU_ACTION(3),  "Return"      },
        { "SNES Up",     GEMU_ACTION(4),  "Up"          },
        { "SNES Down",   GEMU_ACTION(5),  "Down"        },
        { "SNES Left",   GEMU_ACTION(6),  "Left"        },
        { "SNES Right",  GEMU_ACTION(7),  "Right"       },
        { "SNES A",      GEMU_ACTION(20), "x"           },
        { "SNES X",      GEMU_ACTION(21), "s"           },
        { "SNES L",      GEMU_ACTION(22), "q"           },
        { "SNES R",      GEMU_ACTION(23), "w"           },
    }, {
        { "P2 SNES B",      GEMU_ACTION(8),  "" },
        { "P2 SNES Y",      GEMU_ACTION(9),  "" },
        { "P2 SNES Select", GEMU_ACTION(10), "" },
        { "P2 SNES Start",  GEMU_ACTION(11), "" },
        { "P2 SNES Up",     GEMU_ACTION(12), "" },
        { "P2 SNES Down",   GEMU_ACTION(13), "" },
        { "P2 SNES Left",   GEMU_ACTION(14), "" },
        { "P2 SNES Right",  GEMU_ACTION(15), "" },
        { "P2 SNES A",      GEMU_ACTION(24), "" },
        { "P2 SNES X",      GEMU_ACTION(25), "" },
        { "P2 SNES L",      GEMU_ACTION(26), "" },
        { "P2 SNES R",      GEMU_ACTION(27), "" },
    },
};

/* ── VS. System arcade actions ────────────────────────────────────────────── */
/* VS wiring: bit 2 is the cabinet Select/Start button, not NES Start (bit 3). */
#define VS_BTN_START NES_BTN_SELECT

/* Bit layout: 0-7 = P1 VS_UNI_JOYSTICK bits, 8-15 = P2, 16 = Coin1, 17 = Coin2, 18 = Svc */
#define VS_NES_N_ACTIONS 19
static const GemuActionDef vs_nes_actions[VS_NES_N_ACTIONS] = {
    { "P1 A",     GEMU_ACTION(8),  "z"      },
    { "P1 B",     GEMU_ACTION(9),  "x"      },
    { "P1 Start", GEMU_ACTION(10), "Return" },
    { "P1 Up",    GEMU_ACTION(12), "Up"     },
    { "P1 Down",  GEMU_ACTION(13), "Down"   },
    { "P1 Left",  GEMU_ACTION(14), "Left"   },
    { "P1 Right", GEMU_ACTION(15), "Right"  },
    { "P2 A",     GEMU_ACTION(0),  "d"      },
    { "P2 B",     GEMU_ACTION(1),  "f"      },
    { "P2 Start", GEMU_ACTION(2),  "g"      },
    { "P2 Up",    GEMU_ACTION(4),  "r"      },
    { "P2 Down",  GEMU_ACTION(5),  "v"      },
    { "P2 Left",  GEMU_ACTION(6),  "c"      },
    { "P2 Right", GEMU_ACTION(7),  "b"      },
    { "Coin 1",   GEMU_ACTION(16), "5"      },
    { "Coin 2",   GEMU_ACTION(17), "6"      },
    { "Service",  GEMU_ACTION(18), "F2"     },
};


/* (GEMU16 real mode: what doesn't run with every frame - saves, cheats, the
 * media, input settings, setting up - is a code segment of its own,
 * nes_frontend_COLD, that Windows needn't keep while the console runs) */
#ifdef GEMU_CODESEG
#pragma code_seg("nes_frontend_COLD", "CODE")
#endif

/* ── Battery-backed SRAM persistence ────────────────────────────────────── */

void nes_ui_game_name(const char *path, char *out, size_t len) {
    /* "dir/Game (U) [!].nes": "Game (U) [!]" (GEMU16: no archives) */
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    const char *dot = strrchr(name, '.');
    size_t n = dot ? (size_t)(dot - name) : strlen(name);
    if (n >= len) n = len - 1;
    memcpy(out, name, n);
    out[n] = '\0';
}

static void nes_build_sav_path(const char *game, char *out, size_t len) {
    char file[300];
    snprintf(file, sizeof(file), "%s.sav", game);
    gemu_config_path(out, len, file);
}

static void nes_build_fds_sav_path(const char *game, char *out, size_t len) {
    char file[300];
    snprintf(file, sizeof(file), "%s.fds.sav", game);
    gemu_config_path(out, len, file);
}

static bool nes_battery_prompt(void) {
    return gemu_ask_yes_no("Battery-backed Save",
                           "This game has a battery.\n"
                           "Do you want GEMU to save data automatically?");
}

/* A self-flashing board's save is its PRG image; anything else's, PRG-RAM.
 * (GEMU16: the PRG image is huge memory, read and written in pieces.) */
static void nes_sav_load(NesState *s) {
    FILE *f = fopen(g_sav_path, "rb");
    if (!f) return;
    if (s->cart.prg_flash) {
        uint32_t size = nes_cart_prg_size(&s->cart);
        /* GEMU reads size + 1 bytes: the file must be exactly the image */
        long have = -1;
        if (fseek(f, 0, SEEK_END) == 0) have = ftell(f);
        rewind(f);
        bool ok = have >= 0 && (uint32_t)have == size;
        uint8_t __huge *img = ok ? gemu_huge_alloc(size) : NULL;
        for (uint32_t at = 0; img && ok && at < size; at += 0x4000u) {
            size_t k = (size_t)(size - at < 0x4000u ? size - at : 0x4000u);
            ok = fread((uint8_t *)(img + at), 1, k, f) == k;
        }
        fclose(f);
        if (img && ok) {
            for (uint32_t at = 0; at < size; at += 0x4000u)
                memcpy((uint8_t *)(s->cart.prg + at), (uint8_t *)(img + at),
                       (size_t)(size - at < 0x4000u ? size - at : 0x4000u));
            gemu_log("nes: loaded flash '%s'\n", g_sav_path);
        } else {
            gemu_err("nes: '%s' isn't this cartridge's flash; ignored\n", g_sav_path);
        }
        gemu_huge_free(img);
        return;
    }
    fread(s->cart.prg_ram, 1, sizeof(s->cart.prg_ram), f);
    nes_cart_restore_trainer(&s->cart);
    fclose(f);
    gemu_log("nes: loaded save '%s'\n", g_sav_path);
}

static void nes_sav_save(NesState *s) {
    if (!g_battery_autosave || !g_sav_path[0]) return;
    if (s->cart.prg_flash && !s->cart.flash_dirty) return;
    gemu_ensure_parent_dir(g_sav_path);
    FILE *f = fopen(g_sav_path, "wb");
    if (!f) { gemu_err("nes: cannot write save '%s'\n", g_sav_path); return; }
    if (s->cart.prg_flash) {
        uint32_t size = nes_cart_prg_size(&s->cart);
        for (uint32_t at = 0; at < size; at += 0x4000u)
            fwrite((uint8_t *)(s->cart.prg + at), 1,
                   (size_t)(size - at < 0x4000u ? size - at : 0x4000u), f);
    } else {
        fwrite(s->cart.prg_ram, 1, sizeof(s->cart.prg_ram), f);
    }
    fclose(f);
    gemu_log("nes: saved to '%s'\n", g_sav_path);
}

static void nes_fds_save(NesState *s) {
    if (!s->fds_enabled || !s->fds.dirty || !g_sav_path[0])
        return;
    gemu_ensure_parent_dir(g_sav_path);
    if (!fds_disk_save(&s->fds, g_sav_path))
        gemu_err("fds: cannot write save '%s'\n", g_sav_path);
}

static void nes_fds_save_setup(NesState *s, const char *disk_path) {
    if (!disk_path || !disk_path[0]) return;
    char game[256];
    nes_ui_game_name(disk_path, game, sizeof(game));
    nes_build_fds_sav_path(game, g_sav_path, sizeof(g_sav_path));
    fds_disk_load_save(&s->fds, g_sav_path);
}

void nes_ui_save_persistent(NesState *s) {
    if (s->fds_enabled)
        nes_fds_save(s);
    else
        nes_sav_save(s);
}

static void nes_battery_setup(NesState *s) {
    if (!s->cart.info.has_battery && !s->cart.prg_flash) return;
    char game[256];
    nes_ui_game_name(s->cart_path_buf, game, sizeof(game));
    nes_build_sav_path(game, g_sav_path, sizeof(g_sav_path));
    if (s->cart.prg_flash) {     /* flash keeps itself: saved once written */
        g_battery_autosave = true;
        nes_sav_load(s);
        return;
    }
    FILE *existing = fopen(g_sav_path, "rb");
    if (existing) {
        fclose(existing);
        g_battery_autosave = true;
        nes_sav_load(s);
    } else {
        g_battery_autosave = nes_battery_prompt();
    }
}


/* ── Game Genie ──────────────────────────────────────────────────────────── *
 *
 * The cheat list (the monitor's "gamegenie") lives outside NesState -
 * cheats are the player's settings rather than machine state, as in FCE
 * Ultra.  The ROM patches the CPU applies (gg_patches) are rebuilt from its
 * enabled codes.  One NES per process, so file-scope state is fine. */

static NesCheats    g_cheats;


static void nes_cheats_apply(void *ud) {
    NesState *s = ud;
    s->gg_count = 0;
    nes_gg_changed(s);
    if (nes_np_active()) return;   /* codes would change one player's game only */
    for (int i = 0; i < g_cheats.n && s->gg_count < NES_GG_MAX; i++) {
        if (!g_cheats.list[i].enabled) continue;
        NesGgPatch *g = &s->gg_patches[s->gg_count];
        if (!nes_gg_decode(g_cheats.list[i].code, &g->addr, &g->val, &g->cmp, &g->has_cmp)) continue;
        snprintf(g->code, sizeof(g->code), "%s", g_cheats.list[i].code);
        s->gg_count++;
    }
    nes_gg_changed(s);
}

/* This cartridge's codes, from <config>/<game>.cht. */
static void nes_cheats_load(NesState *s) {
    char path[512] = "";
    if (s->cart_path_buf[0] && !s->cfg->is_arcade) {
        char game[256], file[300];
        nes_ui_game_name(s->cart_path_buf, game, sizeof(game));
        snprintf(file, sizeof(file), "%s.cht", game);
        gemu_config_path(path, sizeof(path), file);
    }
    nes_cheats_init(&g_cheats, path, nes_cheats_apply, s);
    nes_cheats_apply(s);
    if (g_cheats.n)
        gemu_log("nes: %d Game Genie code%s from %s\n", g_cheats.n, g_cheats.n == 1 ? "" : "s", path);
}


#ifndef GEMU_LITE   /* (GEMU Lite: no monitor commands but the menus' - core/src/lite.c) */
static void gg_print(NesState *s, const NesCheat *e) {
    uint16_t a; uint8_t v, k; bool h;
    if (!nes_gg_decode(e->code, &a, &v, &k, &h)) return;
    uint8_t rom = s->cart.prg && a >= 0x8000 ? nes_cart_prg(&s->cart, a) : 0;
    const char *state = !e->enabled ? "off" : (h && rom != k) ? "on, compare mismatch" : "on";
    if (h)
        gemu_monitor_printf(s->monitor, "  %-8s  $%04X = $%02X  (if $%02X)  ROM=$%02X [%s]  %s\n",
                            e->code, a, v, k, rom, state, e->name);
    else
        gemu_monitor_printf(s->monitor, "  %-8s  $%04X = $%02X  ROM=$%02X [%s]  %s\n",
                            e->code, a, v, rom, state, e->name);
}

/* line = arguments after "gamegenie":
 *   list [code] | add <code> [name] | delete <code> | on <code> | off <code> */
static void nes_gamegenie_cmd(NesState *s, const char *line) {
    while (*line && isspace((unsigned char)*line)) line++;
    char sub[32] = {0}, code[32] = {0};
    int si = 0;
    while (*line && !isspace((unsigned char)*line) && si < 31)
        sub[si++] = (char)tolower((unsigned char)*line++);
    while (*line && isspace((unsigned char)*line)) line++;
    si = 0;
    while (*line && !isspace((unsigned char)*line) && si < 31) code[si++] = *line++;
    while (*line && isspace((unsigned char)*line)) line++;
    char name[64];
    snprintf(name, sizeof(name), "%s", line);
    for (int i = (int)strlen(name) - 1; i >= 0 && isspace((unsigned char)name[i]); i--) name[i] = '\0';
    char err[160];

    if (strcmp(sub, "list") == 0) {
        if (code[0]) {
            int i = nes_cheats_find(&g_cheats, code);
            if (i < 0) gemu_monitor_printf(s->monitor, "gamegenie: code '%s' not found\n", code);
            else gg_print(s, &g_cheats.list[i]);
            return;
        }
        if (g_cheats.n == 0) { gemu_monitor_printf(s->monitor, "gamegenie: no codes\n"); return; }
        gemu_monitor_printf(s->monitor, "Game Genie codes:\n");
        for (int i = 0; i < g_cheats.n; i++) gg_print(s, &g_cheats.list[i]);
        return;
    }
    if (strcmp(sub, "add") == 0) {
        if (!code[0]) { gemu_monitor_printf(s->monitor, "usage: gamegenie add <code> [name]\n"); return; }
        if (!nes_cheats_add(&g_cheats, code, name, true, err, sizeof(err))) {
            gemu_monitor_printf(s->monitor, "gamegenie: %s\n", err);
            return;
        }
        gemu_monitor_printf(s->monitor, "gamegenie: added\n");
        gg_print(s, &g_cheats.list[g_cheats.n - 1]);
        return;
    }
    int i = code[0] ? nes_cheats_find(&g_cheats, code) : -1;
    if (strcmp(sub, "delete") == 0 || strcmp(sub, "remove") == 0 ||
        strcmp(sub, "on") == 0 || strcmp(sub, "off") == 0) {
        if (i < 0) {
            gemu_monitor_printf(s->monitor, code[0] ? "gamegenie: code '%s' not found\n"
                                                    : "usage: gamegenie %s <code>\n", code[0] ? code : sub);
            return;
        }
        if (sub[0] == 'o') {
            nes_cheats_set_enabled(&g_cheats, i, sub[1] == 'n');
            gemu_monitor_printf(s->monitor, "gamegenie: %s %s\n", g_cheats.list[i].code, sub[1] == 'n' ? "on" : "off");
        } else {
            gemu_monitor_printf(s->monitor, "gamegenie: removed %s\n", g_cheats.list[i].code);
            nes_cheats_remove(&g_cheats, i);
        }
        return;
    }
    gemu_monitor_printf(s->monitor, "gamegenie list [code] | add <code> [name] | delete <code> | on <code> | off <code>\n"
                                    "(Debug > Game Genie in the window does the same)\n");
}
#endif

/* ── FDS media device ────────────────────────────────────────────────────── */

static GemuMediaResult fds_media_change(void *ud, const char *arg,
                                         char *err, size_t err_len) {
    NesState *s = ud;
    if (!arg || !arg[0]) { snprintf(err, err_len, "missing disk path"); return GEMU_MEDIA_ERR; }
    nes_fds_save(s);
    g_sav_path[0] = '\0';
    fds_disk_eject(&s->fds);
    if (!fds_disk_load(&s->fds, arg)) {
        snprintf(err, err_len, "failed to load '%s'", arg);
        return GEMU_MEDIA_ERR;
    }
    nes_fds_save_setup(s, arg);
    nes_fds_disk_inserted(s);
    return GEMU_MEDIA_OK;
}

static GemuMediaResult fds_media_eject(void *ud, char *err, size_t err_len) {
    (void)err; (void)err_len;
    NesState *s = ud;
    nes_fds_save(s);
    g_sav_path[0] = '\0';
    fds_disk_eject(&s->fds);
    return GEMU_MEDIA_OK;
}

static GemuMediaResult fds_media_flip(void *ud, char *err, size_t err_len) {
    NesState *s = ud;
    if (!s->fds.disk_inserted) {
        snprintf(err, err_len, "no disk inserted");
        return GEMU_MEDIA_ERR;
    }
    if (s->fds.disk_sides < 2) {
        snprintf(err, err_len, "disk has only one side");
        return GEMU_MEDIA_ERR;
    }
    return fds_disk_flip(&s->fds) ? GEMU_MEDIA_OK : GEMU_MEDIA_ERR;
}

static void fds_media_status(void *ud, char *buf, size_t buf_len) {
    const NesState *s = ud;
    if (!s->fds.disk_inserted)
        snprintf(buf, buf_len, "no disk");
    else if (s->fds.disk_change_cycles > 0)
        snprintf(buf, buf_len, "changing disk, side %c (%u/%u)",
                 (char)('A' + s->fds.cur_side),
                 (unsigned)s->fds.cur_side + 1u,
                 (unsigned)s->fds.disk_sides);
    else
        snprintf(buf, buf_len, "disk inserted, side %c (%u/%u)",
                 (char)('A' + s->fds.cur_side),
                 (unsigned)s->fds.cur_side + 1u,
                 (unsigned)s->fds.disk_sides);
}


static GemuMediaResult nes_media_change(void *ud, const char *arg,
                                         char *err, size_t err_len) {
    NesState *s = ud;
    if (!arg || !arg[0]) {
        snprintf(err, err_len, "missing cartridge path");
        return GEMU_MEDIA_ERR;
    }
    if (nes_np_active()) {
        snprintf(err, err_len, "can't change the cartridge during a netplay game");
        return GEMU_MEDIA_ERR;
    }
    nes_sav_save(s);
    g_battery_autosave = false;
    g_sav_path[0] = '\0';
    nes_eject_cartridge(s);
    if (!nes_insert_cartridge(s, arg)) {
        snprintf(err, err_len, "failed to load '%s'", arg);
        return GEMU_MEDIA_ERR;
    }
    nes_battery_setup(s);
    nes_cheats_load(s);         /* this cartridge's Game Genie codes */
    return GEMU_MEDIA_OK_RESET;
}

static GemuMediaResult nes_media_eject(void *ud, char *err, size_t err_len) {
    (void)err; (void)err_len;
    NesState *s = ud;
    nes_sav_save(s);
    g_battery_autosave = false;
    g_sav_path[0] = '\0';
    nes_eject_cartridge(s);
    gemu_log("cartridge: ejected\n");
    return GEMU_MEDIA_OK;
}

static void nes_media_status(void *ud, char *buf, size_t buf_len) {
    const NesState *s = ud;
    snprintf(buf, buf_len, "%s",
             s->cart_path_buf[0] ? s->cart_path_buf : "no cartridge");
}


#ifdef GEMU_CODESEG
#pragma code_seg(GEMU_CODESEG, "CODE")
#endif

/* ── Controller input ────────────────────────────────────────────────────── */

/* held: bitmask returned by gemu_display_poll() this frame (0 if headless) */
static void nes_handle_keys(NesState *s, uint32_t held) {
    if (s->cfg->is_arcade) {
        /* VS. arcade: bits 0-7 = P1, 8-15 = P2, 16 = Coin1, 17 = Coin2, 18 = Service */
        if (g_display) {
            s->ctrl_state[0] = (uint8_t)(held & 0xFFu);
            s->ctrl_state[1] = (uint8_t)((held >> 8) & 0xFFu);
            bool coin1 = (held >> 16) & 1;
            bool coin2 = (held >> 17) & 1;
            s->vs_service = (held >> 18) & 1;
            if (coin1 && !s->vs_coin_prev[0]) s->vs_coin_latch[0] = 15;
            if (coin2 && !s->vs_coin_prev[1]) s->vs_coin_latch[1] = 15;
            s->vs_coin_prev[0] = coin1;
            s->vs_coin_prev[1] = coin2;
        }
        if (s->ctrl_inject_frames > 0) {
            s->ctrl_state[0] |= s->ctrl_inject_mask;
            s->ctrl_inject_frames--;
        }
        return;
    }

    if (s->cfg->famicom_keyboard) nes_kb_poll(s);
    if (!g_display) {
        /* Headless: no input source */
        s->ctrl_state[0] = 0; s->ctrl_state[1] = 0;
        s->ctrl_ext[0] = 0; s->ctrl_ext[1] = 0;
    } else {
        /* Action bits 0-7 and 8-15 map directly to NES_BTN_* for ports 1/2
         * (a Super NES pad's first eight too; its others: snes_pad_actions). */
        bool snes0 = s->cfg->ports[0] == NES_DEVICE_SNES_CONTROLLER;
        bool snes1 = s->cfg->ports[1] == NES_DEVICE_SNES_CONTROLLER;
        if (s->cfg->ports[0] == NES_DEVICE_CONTROLLER || snes0)
            s->ctrl_state[0] = (uint8_t)(held & 0xFFu);
        else
            s->ctrl_state[0] = 0;
        if (s->cfg->ports[1] == NES_DEVICE_CONTROLLER || snes1 ||
            s->cfg->ports[1] == NES_DEVICE_FC2_MIC)
            s->ctrl_state[1] = (uint8_t)((held >> 8) & 0xFFu);
        else if (!nes_device_is_rob(s->cfg->ports[1]))
            s->ctrl_state[1] = 0;
        s->ctrl_ext[0] = snes0 ? (uint8_t)((held >> SNES_EXT_SHIFT(0)) & 0x0Fu) : 0;
        s->ctrl_ext[1] = snes1 ? (uint8_t)((held >> SNES_EXT_SHIFT(1)) & 0x0Fu) : 0;
        if (s->cfg->ports[1] == NES_DEVICE_FC2_MIC)
            s->mic_noise = (held & GEMU_ACTION(16)) != 0;
        /* Track host pointer position unconditionally (not just when a real
         * NES Zapper is attached) so Lua scripts using input.get()/
         * zapper.read() for mouse-driven GUIs (drag-and-drop tools, etc.)
         * see live coordinates even on a plain controller-only setup. */
        GemuPointerState ptr = gemu_display_get_pointer(g_display);
        s->zapper_x = ptr.x;
        s->zapper_y = ptr.y;
        if (s->cfg->ports[0] == NES_DEVICE_ZAPPER || s->cfg->ports[1] == NES_DEVICE_ZAPPER) {
            /* Real light-gun games need the trigger held "on" for a short
             * pulse for the CRT light-sensing to register - a single-frame
             * click would be invisible to the game's polling loop. */
            if (ptr.button && s->zapper_trigger_ttl == 0)
                s->zapper_trigger_ttl = 10; /* 10-frame trigger pulse */
            if (s->zapper_trigger_ttl > 0)
                s->zapper_trigger_ttl--;
        }
    }

    /* Monitor key injection */
    if (s->ctrl_inject_frames > 0) {
        s->ctrl_state[0] |= s->ctrl_inject_mask;
        s->ctrl_ext[0]   |= s->ctrl_inject_ext;
        s->ctrl_inject_frames--;
    }
}

#ifdef GEMU_CODESEG
#pragma code_seg("nes_frontend_COLD", "CODE")
#endif

/* ── Input: the window's actions and Input pages for what's plugged in ──── */

/* The bindings for the devices in cfg's ports: player 1's controller (bits
 * 0-7), player 2's (8-15) or the Famicom's microphone controller (8-16), the
 * Family BASIC keyboard listed first (its keys aren't bindings: nes_kb_map).
 * All in [nes-controller], so a pad keeps its keys when another comes and
 * goes.  Sets in's actions, n_actions, ini_section, pages and n_pages. */
static void nes_input_cfg(const MosConfig *cfg, GemuDisplayConfig *in) {
    static GemuInputPage pages[4];
    int n = 0;
    in->ini_section = "nes-controller";
    in->no_menu = cfg->famicom_keyboard;      /* (its Esc, and every key, the guest's) */
    if (cfg->is_arcade) {
        in->actions     = vs_nes_actions;
        in->n_actions   = VS_NES_N_ACTIONS;
        in->ini_section = "vssmb";
        in->pages       = NULL;
        in->n_pages     = 0;
        return;
    }
    static GemuActionDef actions[32];
    int na = 0;
    NesDeviceType one = cfg->n_ports > 0 ? cfg->ports[0] : NES_DEVICE_NONE;
    NesDeviceType two = cfg->n_ports > 1 ? cfg->ports[1] : NES_DEVICE_NONE;
    bool p1 = one == NES_DEVICE_CONTROLLER;
    if (cfg->famicom_keyboard) {   /* (GEMU16: no compound literals) */
        pages[n].name = "famicom-keyboard";
        pages[n++].n_actions = 0;
    }
    /* each port's page: its actions appended (nes_2p_actions: P1's 8, then
     * P2's; nes_fc2mic_actions: P1's 8, then the mic pad's 7) */
    for (int port = 0; port < 2; port++) {
        NesDeviceType t = port ? two : one;
        const GemuActionDef *src = NULL;
        int count = 0;
        const char *page = "nes-controller";
        if (t == NES_DEVICE_CONTROLLER) {
            src = nes_2p_actions + 8 * port; count = 8;
        } else if (t == NES_DEVICE_SNES_CONTROLLER) {
            src = snes_pad_actions[port]; count = 12; page = "snes-controller";
        } else if (t == NES_DEVICE_FC2_MIC && port == 1) {
            src = nes_fc2mic_actions + 8; count = NES_FC2MIC_N_ACTIONS - 8; page = "famicom-mic";
        }
        if (!count) continue;
        memcpy(actions + na, src, (size_t)count * sizeof *src);
        na += count;
        pages[n].name = page;
        pages[n++].n_actions = count;
    }
    in->actions   = na ? actions : NULL;
    in->n_actions = na;
    /* one controller alone has the whole page: no page list, as before */
    bool single = n == 1 && p1;
    in->pages   = single ? NULL : pages;
    in->n_pages = single ? 0 : n;
}

/* ── Input ports: device_add / device_del and Input > Port N ──────────────
 * Port 1 takes a controller or the Zapper, port 2 those or the Famicom's
 * microphone controller; the Famicom's expansion port the Family BASIC
 * keyboard.  The machine reads its ports as it runs (cfg->ports,
 * cfg->famicom_keyboard), so changing them is all a plug takes, with the
 * window's bindings to match.  (GEMU16: no R.O.B. yet - GEMU's builds
 * without its 3D window have none either.) */

enum { NES_PORT1, NES_PORT2, NES_EXPANSION };

static const struct { const char *name; NesDeviceType type; } nes_port_devs[] = {
    { "nes-controller", NES_DEVICE_CONTROLLER },
    { "zapper",         NES_DEVICE_ZAPPER },
    { "famicom-mic",    NES_DEVICE_FC2_MIC },
    { "rob",            NES_DEVICE_ROB },
    { "rob-famicom",    NES_DEVICE_ROB_FAMICOM },
    { "mouse",          NES_DEVICE_MOUSE },
    { "snes-controller", NES_DEVICE_SNES_CONTROLLER },
};

static const char *nes_dev_name(NesDeviceType t) {
    for (size_t i = 0; i < sizeof nes_port_devs / sizeof nes_port_devs[0]; i++)
        if (nes_port_devs[i].type == t) return nes_port_devs[i].name;
    return "";
}

static NesDeviceType nes_dev_type(const char *name) {
    for (size_t i = 0; i < sizeof nes_port_devs / sizeof nes_port_devs[0]; i++)
        if (strcmp(nes_port_devs[i].name, name) == 0) return nes_port_devs[i].type;
    return NES_DEVICE_NONE;
}

/* (GEMU16: the drivers with their descriptions, GEMU's device XML's) */
static const GemuDevDesc nes_port1_devs[] = {
    { "nes-controller", "NES/Famicom Standard Controller" },
    { "snes-controller", "Super NES/Famicom Controller" },
    { "zapper", "NES Zapper (light gun)" },
    { NULL, NULL },
};
static const GemuDevDesc nes_port2_devs[] = {
    { "nes-controller", "NES/Famicom Standard Controller" },
    { "snes-controller", "Super NES/Famicom Controller" },
    { "zapper", "NES Zapper (light gun)" },
    { "famicom-mic", "Famicom Microphone Controller" },
    { NULL, NULL },
};
#define fc_port2_devs nes_port2_devs   /* (the Famicom's adds rob-famicom, with R.O.B.) */
static const GemuDevDesc fc_expansion_devs[] = {
    { "famicom-keyboard", "72-key Famicom Computer Keyboard" },
    { NULL, NULL },
};

static void nes_input_changed(NesState *s) {
    if (!g_display) return;
    GemuDisplayConfig in;
    memset(&in, 0, sizeof in);
    nes_input_cfg(s->cfg, &in);
    gemu_display_set_input(g_display, &in);
}

static bool nes_port_plug(void *ud, int port, const char *driver, char *err, size_t err_len) {
    NesState *s = ud;
    if (nes_np_active()) {
        snprintf(err, err_len, "can't change controllers during a netplay game");
        return false;
    }
    /* the setup's configuration, not a constant: only read elsewhere */
    MosConfig *cfg = (MosConfig *)s->cfg;
    if (port == NES_EXPANSION) {
        cfg->famicom_keyboard = driver != NULL;
        memset(s->kb_keys, 0, sizeof s->kb_keys);
        nes_input_changed(s);
        return true;
    }
    NesDeviceType now = driver ? nes_dev_type(driver) : NES_DEVICE_NONE;
    cfg->ports[port] = now;
    if (cfg->n_ports < port + 1) cfg->n_ports = port + 1;
    s->ctrl_state[port] = 0;
    s->ctrl_ext[port] = 0;
    s->zapper_trigger_ttl = 0;
    if (port == NES_PORT2) s->mic_noise = false;
    nes_input_changed(s);
    return true;
}

static void nes_ports_register(NesState *s) {
    const MosConfig *cfg = s->cfg;
    bool famicom = cfg->machine_name && strcmp(cfg->machine_name, "famicom") == 0;
    GemuInputPort port;
    memset(&port, 0, sizeof port);
    port.ud = s;
    port.plug = nes_port_plug;

    port.name = "port1"; port.label = "Port 1"; port.arg = NES_PORT1;
    port.drivers = nes_port1_devs;
    snprintf(port.driver, sizeof port.driver, "%s",
             cfg->n_ports > 0 ? nes_dev_name(cfg->ports[0]) : "");
    gemu_monitor_register_input_port(s->monitor, &port);

    port.name = "port2"; port.label = "Port 2"; port.arg = NES_PORT2;
    port.drivers = famicom ? fc_port2_devs : nes_port2_devs;
    snprintf(port.driver, sizeof port.driver, "%s",
             cfg->n_ports > 1 ? nes_dev_name(cfg->ports[1]) : "");
    gemu_monitor_register_input_port(s->monitor, &port);

    if (famicom || cfg->famicom_keyboard) {
        port.name = "expansion"; port.label = "Expansion port"; port.arg = NES_EXPANSION;
        port.drivers = fc_expansion_devs;
        snprintf(port.driver, sizeof port.driver, "%s",
                 cfg->famicom_keyboard ? "famicom-keyboard" : "");
        gemu_monitor_register_input_port(s->monitor, &port);
    }
}

/* ── Screendump ──────────────────────────────────────────────────────────── */

static bool nes_screendump(void *ud, const char *path) {
    NesState *s = ud;
    const uint32_t *palette = s->ppu.alt_palette_rgb ? s->ppu.alt_palette_rgb
                                                     : rp2c02_palette_rgb;
    return gemu_screendump_indexed(path, s->ppu.pixels, palette, 0x3Fu,
                                   RP2C02_WIDTH, RP2C02_HEIGHT);
}


static void nes_monitor_setup(NesState *s);

NesState *nes_create(const MosConfig *cfg) {
    NesState *s = nes_core_create(cfg);
    if (!s) return NULL;
    if (s->fds_enabled && cfg->fda_path) {
        nes_fds_save_setup(s, cfg->fda_path);   /* the disk's save data, then the boot */
        nes_fds_disk_inserted(s);
    }

    nes_monitor_setup(s);
    gemu_monitor_set_screendump_cb(s->monitor, nes_screendump, s);
    if (s->fds_enabled) {
        GemuMediaDevice floppy_dev;   /* (GEMU16: no compound literals) */
        memset(&floppy_dev, 0, sizeof floppy_dev);
        floppy_dev.name   = "floppy";
        floppy_dev.kind   = "floppy";
        floppy_dev.ud     = s;
        floppy_dev.change = fds_media_change;
        floppy_dev.eject  = fds_media_eject;
        floppy_dev.flip   = fds_media_flip;
        floppy_dev.status = fds_media_status;
        if (cfg->fda_path)
            snprintf(floppy_dev.file, sizeof(floppy_dev.file), "%s", cfg->fda_path);
        gemu_monitor_register_media(s->monitor, &floppy_dev);
    } else {
        GemuMediaDevice cart_dev;
        memset(&cart_dev, 0, sizeof cart_dev);
        cart_dev.name   = "cartridge";
        cart_dev.kind   = "cartridge";
        cart_dev.ud     = s;
        cart_dev.change = nes_media_change;
        cart_dev.eject  = nes_media_eject;
        cart_dev.status = nes_media_status;
        if (s->cart_path_buf[0])
            snprintf(cart_dev.file, sizeof(cart_dev.file), "%s", s->cart_path_buf);
        gemu_monitor_register_media(s->monitor, &cart_dev);
    }

    {   /* (GEMU16: the window is the one display there is) */
        GemuDisplayConfig in;
        memset(&in, 0, sizeof in);
        nes_input_cfg(cfg, &in);
        in.fb_width  = RP2C02_WIDTH;
        in.fb_height = RP2C02_HEIGHT;
        in.scale     = cfg->display_scale;
        g_display = gemu_display_create(cfg->display_type, &in);
        if (!g_display)
            gemu_err("nes: failed to create display window\n");
        else {
            gemu_display_set_monitor(g_display, s->monitor);
            gemu_monitor_set_input_reset_cb(s->monitor,
                                            gemu_display_reset_input_bindings_ud,
                                            g_display);
        }
    }

    if (!cfg->is_arcade)
        nes_ports_register(s);

    if (!s->fds_enabled)
        nes_battery_setup(s);
    nes_cheats_load(s);

    for (int p = 0; p < cfg->n_ports; p++)
        if (nes_device_is_rob(cfg->ports[p])) {
            gemu_err("gemu: R.O.B. needs the 3D window, which this build lacks "
                     "(install assimp, then re-run configure)\n");
            break;
        }

    nes_reset(s);

    return s;
}

void nes_destroy(NesState *s) {
    nes_ui_save_persistent(s);
    nes_core_destroy(s);
    gemu_display_destroy(g_display);
    g_display = NULL;
}


bool nes_ui_load_file(NesState *s, const char *path) {
    if (!nes_snapshot_load_file(s, path)) return false;
    nes_cheats_apply(s);    /* the codes that are on now, not the snapshot's */
    return true;
}


#ifndef GEMU_LITE   /* (GEMU Lite: no monitor commands but the menus' - core/src/lite.c) */
static GemuMonCmd nes_cmd_savevm(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    char vm_path[256];
    if (sscanf(args, "%255s", vm_path) != 1) {
        gemu_monitor_printf(mon, "usage: savevm <file>\n");
        return GEMU_MON_NONE;
    }
    if (nes_snapshot_save_file(s, vm_path))
        gemu_monitor_printf(mon, "saved snapshot to %s (frame=%" PRIu64 ")\n",
                            vm_path, s->ppu.frame);
    else
        gemu_monitor_printf(mon, "failed to save snapshot to %s\n", vm_path);
    return GEMU_MON_NONE;
}

static GemuMonCmd nes_cmd_loadvm(GemuMonitor *mon, const char *args, void *ud) {
    NesState *s = ud;
    char vm_path[256];
    if (sscanf(args, "%255s", vm_path) != 1) {
        gemu_monitor_printf(mon, "usage: loadvm <file>\n");
        return GEMU_MON_NONE;
    }
    if (nes_np_active()) {
        gemu_monitor_printf(mon, "loadvm: not during a netplay game\n");
        return GEMU_MON_NONE;
    }
    if (nes_ui_load_file(s, vm_path))
        gemu_monitor_printf(mon, "loaded snapshot from %s (frame=%" PRIu64 ")\n",
                            vm_path, s->ppu.frame);
    else
        gemu_monitor_printf(mon, "failed to load snapshot from %s\n", vm_path);
    return GEMU_MON_NONE;
}


static GemuMonCmd nes_cmd_gamegenie(GemuMonitor *mon, const char *args, void *ud) {
    (void)mon;
    nes_gamegenie_cmd(ud, args);
    return GEMU_MON_NONE;
}


/* (GEMU16: no hex editor window yet, as GEMU with a display that has none) */
static GemuMonCmd nes_cmd_hexeditor(GemuMonitor *mon, const char *args, void *ud) {
    (void)args; (void)ud;
    gemu_monitor_printf(mon, "hexeditor: not available with this display\n");
    return GEMU_MON_NONE;
}
#endif

/* The front end's monitor commands (the console's: machine_nes.c) */
static void nes_monitor_setup(NesState *s) {
#ifdef GEMU_LITE
    (void)s;
#else
    GemuMonitor *mon = s->monitor;
    gemu_monitor_bind(mon, "savevm",     nes_cmd_savevm,     s);
    gemu_monitor_bind(mon, "loadvm",     nes_cmd_loadvm,     s);
    /* A Game Genie plugs into a home console's cartridge slot, not a VS. cabinet. */
    if (!s->cfg->is_arcade)
        gemu_monitor_bind(mon, "gamegenie", nes_cmd_gamegenie, s);
    gemu_monitor_bind(mon, "hexeditor",  nes_cmd_hexeditor,  s);
#endif
}


/* Show the PPU's picture: at the end of every frame, and after a monitor
 * "step" (mid-frame: the lines drawn so far over the last frame's), so the
 * window follows single-stepping while paused.  (GEMU16: always its
 * palette-index frame - GEMU's indexed path.) */
#ifdef GEMU_CODESEG
#pragma code_seg(GEMU_CODESEG, "CODE")
#endif

#ifdef GEMU_REALMODE
/* (GEMU16 real mode: the PPU keeps a band of lines, not the frame - each
 * band is drawn as the PPU finishes it (rp2c02.h's band_done); line y is
 * row y % RP2C02_BAND, g_band_rows[y]) */
static const uint8_t *g_band_rows[RP2C02_HEIGHT];

static void nes_band_done(void *ud, int first, int n) {
    NesState *s = ud;
    if (g_display)
        gemu_display_render_band(g_display, g_band_rows, rp2c02_rgb(&s->ppu), 0x3Fu,
                                 RP2C02_WIDTH, RP2C02_HEIGHT, first, n);
    if (first + n == RP2C02_HEIGHT)   /* the frame's last: is the next one shown? */
        s->ppu.no_pixels = g_display && !gemu_display_band_next(g_display);
}

static void nes_band_start(NesState *s) {
    for (int y = 0; y < RP2C02_HEIGHT; y++) g_band_rows[y] = RP2C02_ROW(&s->ppu, y);
    s->ppu.band_ud = s;
    s->ppu.band_done = nes_band_done;
}

static void nes_present_frame(NesState *s) { (void)s; }
#else
static void nes_present_frame(NesState *s) {
    if (g_display)
        gemu_display_render_indexed(g_display, s->ppu.pixels, rp2c02_rgb(&s->ppu), 0x3Fu,
                                    RP2C02_WIDTH, RP2C02_HEIGHT);
}
#endif

/* Audio queue threshold for sync: allow up to 3 frames of latency (~50 ms).
 * ~735 samples/frame * 3 frames * 4 bytes/float = 8820 bytes */
#define AUDIO_QUEUE_MAX  (3u * 735u * (unsigned)sizeof(float))

/* Reset: in a netplay game every machine resets together. */
static void nes_reset_or_np(NesState *s) {
    nes_ui_save_persistent(s);
    nes_reset(s);
}

void nes_run(NesState *s, const MosConfig *cfg) {
    gemu_monitor_start(s->monitor);
#ifdef GEMU_REALMODE
    nes_band_start(s);
#endif

    bool quit = false;
    while (!quit) {
        nes_apply_pins(s);

        /* Poll display: pump events, update held bitmask, check quit/reset */
        uint32_t held = 0;
        if (g_display) {
            held = gemu_display_poll(g_display);
            if (gemu_display_should_quit(g_display)) break;
            if (gemu_display_reset_requested(g_display)) {
                gemu_display_clear_flags(g_display);
                nes_reset_or_np(s);
            }
        }
        /* Monitor commands */
        GemuMonCmd cmd;
        while ((cmd = gemu_monitor_poll(s->monitor)) != GEMU_MON_NONE) {
            if      (cmd == GEMU_MON_QUIT)   { if (cfg->no_shutdown) gemu_monitor_shutdown_or_pause(s->monitor, true); else { quit = true; break; } }
            else if (cmd == GEMU_MON_RESET)  nes_reset_or_np(s);
            else if (cmd == GEMU_MON_STEP) {
                for (uint32_t n = gemu_monitor_step_count(s->monitor); n; n--)
                    nes_step_insn(s);
                nes_sync(s);                                  /* show the monitor the whole state */
                nes_present_frame(s);                         /* and the window */
            }
        }
        if (quit) break;
        if (g_display)
            gemu_display_set_paused(g_display, gemu_monitor_is_paused(s->monitor));

        /* Input: display action bits */
        nes_handle_keys(s, held);
        if (s->cfg->is_arcade) {
            if (s->vs_coin_latch[0] > 0) s->vs_coin_latch[0]--;
            if (s->vs_coin_latch[1] > 0) s->vs_coin_latch[1]--;
        }

        if (!gemu_monitor_is_paused(s->monitor)) {
            nes_run_frame(s);
            nes_present_frame(s);
        }

        /* Frame sync:
         * - Audio enabled: wait until the device has played enough samples
         *   so the queue stays at ~3 frames - emulation locked to the audio
         *   clock.
         * - Audio off / headless: the machine's time. */
#if APU2A03_SOUND
        if (s->apu.audio_dev) {
            while (gemu_audio_queued(s->apu.audio_dev) > AUDIO_QUEUE_MAX)
                gemu_sleep_ms(1);
        } else
#endif
        if (gemu_monitor_is_paused(s->monitor)) {
            if (g_display) gemu_display_wait(g_display);   /* (GEMU: 10 ms) */
            else gemu_sleep_ms(10);
            nes_pace(s, true);
        } else {
            /* the machine's time, at the CPU's clock (a changed M2 in
             * the cartridge pins lengthens or shortens the frame) */
            nes_pace(s, false);
        }
    }

    gemu_log("nes: %llu frames, %llu cpu cycles\n",
             (unsigned long long)s->ppu.frame,
             (unsigned long long)mos6502_cycles(&s->cpu));
    gemu_monitor_stop(s->monitor);
}
