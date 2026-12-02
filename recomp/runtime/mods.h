/* Mods : textures de remplacement au format des packs Dolphin (voir mods.c). */
#ifndef PBR_MODS_H
#define PBR_MODS_H
#include <stddef.h>
#include <stdint.h>
uint64_t mods_xxh64(const void* data, size_t len, uint64_t seed);
int mods_active(void);
int mods_save_png(const char* path, const uint8_t* rgba, int w, int h);
/* Image de remplacement (RGBA, à libérer par free) ou NULL. decoded : texture d'origine décodée (pour le vidage PBR_TEXDUMP_PNG). */
uint8_t* mods_texture(const uint8_t* src, size_t nbytes, int w, int h, int fmt, const uint16_t* pal, int pal_entries, const uint8_t* decoded, int* ow, int* oh);
#endif
