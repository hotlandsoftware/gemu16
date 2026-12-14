/*
 * win16_keys.c - SDL2's key names for the keys the window reports: see
 * gemu/video_win16.h.  GEMU's win32_keys.c, without SDL's key codes.
 */
#include "gemu/video_win16.h"
#include <string.h>

#define VK(v)  (GEMU_KEY_VK + (v))
#define EXT(v) (GEMU_KEY_VK + GEMU_KEY_EXT + (v))

static const struct { GemuKey key; const char *name; } key_names[] = {
    { VK(VK_RETURN), "Return" },      { VK(VK_ESCAPE), "Escape" },
    { VK(VK_BACK), "Backspace" },     { VK(VK_TAB), "Tab" },
    { ' ', "Space" },                 { VK(VK_DELETE), "Delete" },
    { VK(VK_CAPITAL), "CapsLock" },
    { VK(VK_F1), "F1" },   { VK(VK_F2), "F2" },   { VK(VK_F3), "F3" },   { VK(VK_F4), "F4" },
    { VK(VK_F5), "F5" },   { VK(VK_F6), "F6" },   { VK(VK_F7), "F7" },   { VK(VK_F8), "F8" },
    { VK(VK_F9), "F9" },   { VK(VK_F10), "F10" }, { VK(VK_F11), "F11" }, { VK(VK_F12), "F12" },
    { VK(VK_SCROLL), "ScrollLock" },  { VK(VK_PAUSE), "Pause" },
    { VK(VK_INSERT), "Insert" },      { VK(VK_HOME), "Home" },
    { VK(VK_PRIOR), "PageUp" },       { VK(VK_END), "End" },
    { VK(VK_NEXT), "PageDown" },      { VK(VK_RIGHT), "Right" },
    { VK(VK_LEFT), "Left" },          { VK(VK_DOWN), "Down" },
    { VK(VK_UP), "Up" },              { VK(VK_NUMLOCK), "Numlock" },
    { VK(VK_DIVIDE), "Keypad /" },    { VK(VK_MULTIPLY), "Keypad *" },
    { VK(VK_SUBTRACT), "Keypad -" },  { VK(VK_ADD), "Keypad +" },
    { EXT(VK_RETURN), "Keypad Enter" },
    { VK(VK_NUMPAD1), "Keypad 1" }, { VK(VK_NUMPAD2), "Keypad 2" }, { VK(VK_NUMPAD3), "Keypad 3" },
    { VK(VK_NUMPAD4), "Keypad 4" }, { VK(VK_NUMPAD5), "Keypad 5" }, { VK(VK_NUMPAD6), "Keypad 6" },
    { VK(VK_NUMPAD7), "Keypad 7" }, { VK(VK_NUMPAD8), "Keypad 8" }, { VK(VK_NUMPAD9), "Keypad 9" },
    { VK(VK_NUMPAD0), "Keypad 0" }, { VK(VK_DECIMAL), "Keypad ." },
    { VK(VK_CONTROL), "Left Ctrl" },  { VK(VK_SHIFT), "Left Shift" },
    { VK(VK_MENU), "Left Alt" },      { EXT(VK_CONTROL), "Right Ctrl" },
    { EXT(VK_SHIFT), "Right Shift" }, { EXT(VK_MENU), "Right Alt" },
};

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

GemuKey gemu_win16_key_from_name(const char *name) {
    if (!name || !*name) return 0;
    for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++)
        if (stricmp(name, key_names[i].name) == 0) return key_names[i].key;
    /* one printable character: the key that types it (letters lower case) */
    if (!name[1] && (unsigned char)name[0] >= 0x20 && (unsigned char)name[0] < 0x7F)
        return (GemuKey)lower((unsigned char)name[0]);
    return 0;
}

const char *gemu_win16_key_name(GemuKey key) {
    static char one[2];
    for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++)
        if (key_names[i].key == key) return key_names[i].name;
    if (key > 0x20 && key < 0x7F) {
        one[0] = (char)(key >= 'a' && key <= 'z' ? key - 'a' + 'A' : key);
        return one;
    }
    return "";
}

GemuKey gemu_win16_key_from_vk(WPARAM vk, LPARAM lp) {
    bool ext = (lp >> 24) & 1;   /* extended key: the right-hand Ctrl/Alt, Keypad Enter */
    if (vk >= 'A' && vk <= 'Z') return (GemuKey)(vk - 'A' + 'a');
    if ((vk >= '0' && vk <= '9') || vk == VK_SPACE) return (GemuKey)vk;
    switch (vk) {
    case VK_RETURN: case VK_CONTROL: case VK_MENU:
        return ext ? EXT(vk) : VK(vk);
    case VK_SHIFT:
        return ((lp >> 16) & 0xFF) == 0x36 ? EXT(vk) : VK(vk);
    /* punctuation (VK_OEM_*): the 3.1 headers have no names for these */
    case 0xBA: return ';';
    case 0xBB: return '=';
    case 0xBC: return ',';
    case 0xBD: return '-';
    case 0xBE: return '.';
    case 0xBF: return '/';
    case 0xC0: return '`';
    case 0xDB: return '[';
    case 0xDC: return '\\';
    case 0xDD: return ']';
    case 0xDE: return '\'';
    }
    for (size_t i = 0; i < sizeof key_names / sizeof *key_names; i++)
        if (key_names[i].key == VK(vk)) return key_names[i].key;
    return 0;
}
