/* GEMU's ROM database, for the RCA machines (romdb_rca.inc): see romdb.h.
 * A directory is listed with DOS's find first / find next; there's no
 * libzip, so no zip files, as in a GEMU built without it. */
#include "romdb.h"
#include "gemu/console.h"
#include "gemu/sha256.h"
#include <dos.h>
#include <stdio.h>
#include <string.h>

static const RomDbEntry rom_db[] = {
#include "romdb_rca.inc"
#include "romdb_mos.inc"
    { NULL, 0, NULL, NULL, NULL, 0, 0 }
};

/* CRC-32 (IEEE 802.3, the zip one) of a small file. */
static bool file_crc32(const char *path, uint32_t *crc_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint32_t crc = 0xFFFFFFFFUL;
    int c;
    while ((c = fgetc(f)) != EOF) {
        crc ^= (uint8_t)c;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1u)));
    }
    fclose(f);
    *crc_out = ~crc;
    return true;
}

const RomDbEntry *romdb_lookup(const char *sha256_hex) {
    for (int i = 0; rom_db[i].sha256; i++)
        if (strcmp(rom_db[i].sha256, sha256_hex) == 0)
            return &rom_db[i];
    return NULL;
}

void romdb_print_needed(const char *machine_alias) {
    gemu_err("gemu: no ROMs provided for '%s'\n", machine_alias);
    gemu_err("  Known ROMs (identified by SHA-256, or CRC-32 and size; order doesn't matter):\n");
    bool found = false;
    for (int i = 0; rom_db[i].sha256; i++) {
        if (strcmp(rom_db[i].machine, machine_alias) != 0) continue;
        if (rom_db[i].sha256[0])
            gemu_err("    %-32s  %-8s  0x%04X  sha256=%s\n",
                     rom_db[i].label, rom_db[i].region ? rom_db[i].region : "",
                     (unsigned)rom_db[i].addr, rom_db[i].sha256);
        else
            gemu_err("    %-32s  %-8s  0x%04X  crc32=%08lx, %lu bytes\n",
                     rom_db[i].label, rom_db[i].region ? rom_db[i].region : "",
                     (unsigned)rom_db[i].addr, (unsigned long)rom_db[i].crc32,
                     (unsigned long)rom_db[i].size);
        found = true;
    }
    if (!found)
        gemu_err("    (no entries in database - use -rom ADDR:FILE)\n");
    gemu_err("  Or point at a directory:  -rom C:\\PATH\\TO\\ROMS\\\n");
}

bool romdb_is_zip(const char *path) {
    (void)path;
    return false;
}

/* No ROM in the database comes near this; anything bigger sharing the
 * folder is skipped without being read. */
#define ROMDB_MAX_ROM_SIZE (64UL << 20)

int romdb_load_dir(const char *dir, const char *machine, RomDbAddFn fn, void *ud) {
    char pattern[144];
    size_t len = strlen(dir);
    const char *sep = len && (dir[len - 1] == '\\' || dir[len - 1] == '/' || dir[len - 1] == ':')
                      ? "" : "\\";
    if (len + 5 >= sizeof pattern) {
        gemu_err("gemu: cannot open rom dir '%s'\n", dir);
        return -1;
    }
    snprintf(pattern, sizeof pattern, "%s%s*.*", dir, sep);

    struct find_t ent;
    if (_dos_findfirst(pattern, _A_NORMAL | _A_RDONLY | _A_ARCH | _A_HIDDEN | _A_SYSTEM, &ent) != 0)
        return 0;                                      /* (an empty directory) */
    int loaded = 0;
    do {
        if (ent.name[0] == '.' || (ent.attrib & _A_SUBDIR) || ent.size > ROMDB_MAX_ROM_SIZE)
            continue;

        /* (kept for the machine to read: the caller's fn copies it) */
        char path[160];
        snprintf(path, sizeof path, "%s%s%s", dir, sep, ent.name);

        uint8_t digest[GEMU_SHA256_DIGEST_LEN];
        if (!gemu_sha256_file(path, digest)) {
            gemu_err("gemu: cannot read '%s'\n", path);
            continue;
        }
        char hex[65];
        gemu_sha256_hex(digest, hex);

        const RomDbEntry *e = NULL;
        for (int j = 0; rom_db[j].sha256; j++) {
            if (strcmp(rom_db[j].sha256, hex) == 0 &&
                strcmp(rom_db[j].machine, machine) == 0) {
                e = &rom_db[j];
                break;
            }
        }
        uint32_t crc;
        for (int j = 0; !e && rom_db[j].sha256; j++) {
            if (!rom_db[j].sha256[0] && rom_db[j].size == ent.size &&
                strcmp(rom_db[j].machine, machine) == 0 && file_crc32(path, &crc) &&
                crc == rom_db[j].crc32)
                e = &rom_db[j];
        }
        if (!e) {
            if (!romdb_lookup(hex))
                gemu_err("gemu: unknown ROM '%s' (sha256=%s)\n", ent.name, hex);
            continue;
        }

        gemu_log("gemu: romdb matched %s (%s) -> %s:0x%04X\n",
                 ent.name, e->label, e->region ? e->region : "", (unsigned)e->addr);
        if (!fn(path, e->region, e->addr, ud))
            break;
        loaded++;
    } while (_dos_findnext(&ent) == 0);
    _dos_findclose(&ent);
    return loaded;
}
