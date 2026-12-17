#pragma once
/*
 * Key codes (core/src/keys.c): a printable key is the character it types
 * unshifted, any other GEMU_KEY_VK + its Windows virtual key code, with
 * GEMU_KEY_EXT for the right-hand Ctrl and Alt and Keypad Enter.  Names are
 * SDL2's, as in GEMU, so a key name in a machine's action table or in
 * GEMU.INI means the same key in both.  0: no such key.
 *
 * DOS has no virtual key codes: its keyboard (dos_hw.c) turns scan codes
 * into Windows', these, so a key is the same key in either.
 */
#include <stdbool.h>
#include <stdint.h>

typedef uint16_t GemuKey;
#define GEMU_KEY_VK   0x100
#define GEMU_KEY_EXT  0x200

GemuKey gemu_key_from_name(const char *name);
/* A key's name ("Z", "Return"), or ""; good until the next call. */
const char *gemu_key_name(GemuKey key);
/* The key for virtual key code vk, as WM_KEYDOWN / WM_KEYUP report it: lp
 * is their lParam (bits 16-23 the scan code, bit 24 an extended key). */
GemuKey gemu_key_from_vk(unsigned vk, uint32_t lp);

#ifndef VK_RETURN    /* (DOS: Windows' codes, those keys.c names) */
#define VK_BACK      0x08
#define VK_TAB       0x09
#define VK_RETURN    0x0D
#define VK_SHIFT     0x10
#define VK_CONTROL   0x11
#define VK_MENU      0x12
#define VK_PAUSE     0x13
#define VK_CAPITAL   0x14
#define VK_ESCAPE    0x1B
#define VK_SPACE     0x20
#define VK_PRIOR     0x21
#define VK_NEXT      0x22
#define VK_END       0x23
#define VK_HOME      0x24
#define VK_LEFT      0x25
#define VK_UP        0x26
#define VK_RIGHT     0x27
#define VK_DOWN      0x28
#define VK_INSERT    0x2D
#define VK_DELETE    0x2E
#define VK_NUMPAD0   0x60
#define VK_NUMPAD1   0x61
#define VK_NUMPAD2   0x62
#define VK_NUMPAD3   0x63
#define VK_NUMPAD4   0x64
#define VK_NUMPAD5   0x65
#define VK_NUMPAD6   0x66
#define VK_NUMPAD7   0x67
#define VK_NUMPAD8   0x68
#define VK_NUMPAD9   0x69
#define VK_MULTIPLY  0x6A
#define VK_ADD       0x6B
#define VK_SUBTRACT  0x6D
#define VK_DECIMAL   0x6E
#define VK_DIVIDE    0x6F
#define VK_F1        0x70
#define VK_F2        0x71
#define VK_F3        0x72
#define VK_F4        0x73
#define VK_F5        0x74
#define VK_F6        0x75
#define VK_F7        0x76
#define VK_F8        0x77
#define VK_F9        0x78
#define VK_F10       0x79
#define VK_F11       0x7A
#define VK_F12       0x7B
#define VK_NUMLOCK   0x90
#define VK_SCROLL    0x91
#endif
