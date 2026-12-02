#ifndef FXP_MANIFEST_H
#define FXP_MANIFEST_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FXP_MAGIC          0x32505846u /* "FXP2" */
#define FXP_FORMAT_VERSION 3u

enum fxp_category {
    FXP_CAT_MODEM    = 0,
    FXP_CAT_DECODER  = 1,
    FXP_CAT_ANALYZER = 2,
    FXP_CAT_LOGGER   = 3,
    FXP_CAT_UTILITY  = 4,
};

/* Fixed 512-byte (one SD sector) header at offset 0 of every V2.0 .FXP file. */
struct fxp_manifest {
    uint32_t magic;                /* 0x000: FXP_MAGIC ("FXP2") */
    uint16_t format_version;       /* 0x004: 3 */
    uint16_t target_abi;           /* 0x006: FXP_ABI_VERSION (0x0201) */
    char     plugin_id[20];        /* 0x008: unique lowercase slug */
    char     title[28];            /* 0x01C: Launcher display title */
    char     author[16];           /* 0x038 */
    char     version[12];          /* 0x048 */
    char     summary[52];          /* 0x054 */
    uint16_t category;             /* 0x088: enum fxp_category */
    uint16_t reserved0;            /* 0x08A */
    uint32_t load_base;            /* 0x08C: 0x60100000 */
    uint32_t entry_offset;         /* 0x090: offset relative to load_base */
    uint32_t code_offset;          /* 0x094: file offset of loadable ARM image (512) */
    uint32_t code_size;            /* 0x098 */
    uint32_t bss_size;             /* 0x09C: used for 4 KiB elastic slot sizing */
    uint16_t icon_palette[16];     /* 0x0A0: 16 RGB565 palette entries */
    uint8_t  icon_24x24_4bpp[288]; /* 0x0C0: 24x24 packed 4bpp */
    uint32_t reserved[6];          /* 0x1E0 */
    uint32_t payload_crc32;        /* 0x1F8: ~crc32(~0, file[0x200..eof)) */
    uint32_t header_crc32;         /* 0x1FC: ~crc32(~0, file[0x000..0x1FC)) */
};
_Static_assert(sizeof(struct fxp_manifest) == 512, "fxp_manifest must be exactly 512 bytes");

#ifdef __cplusplus
}
#endif

#endif /* FXP_MANIFEST_H */
