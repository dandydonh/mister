#ifndef STORAGE_H
#define STORAGE_H
#include <stdint.h>
#define V3_DYNAMIC_MAX 65535U
#define V3_STORY_MAX 131072U
#define Z_STORY_MAX 524288U   /* story window (V6 limit) */
/* Bound physical allocation traversal, including trailing legacy padding. */
#define V3_FILE_MAX 1048576U
#define STORAGE_SAVE_MAGIC 0x35564d5aU
#define STORAGE_ID_BYTES 16U
#define STORAGE_STORY_LIMIT 1000U
/* Maximum positions accepted by the indexed snapshot format. */
#define STORAGE_GAME_SLOTS 20U
#define STORAGE_BANK_BYTES 131072U
#define STORAGE_BANK_SECTORS (STORAGE_BANK_BYTES/512U)
/* Indexed format v1; automatic sidecars use one owner and five positions. */
#define STORAGE_INDEX_GAMES 1000U
#define STORAGE_INDEX_RECORD_BYTES 32U
#define STORAGE_INDEX_EXTENTS 4096U
enum { STORAGE_STORY, STORAGE_SAVE_A, STORAGE_SAVE_B };
int storage_init(void);
/* Pictures: resource lookup in the picture Blorb (OSD 'Load Pictures' file, or the story container when it is a Blorb with Pict resources).
 * storage_pictures() returns the number of Pict resources (0 = none); storage_picture_size() gets pixel width/height of picture n. */
unsigned storage_pictures(void);
/* Raw PNG chunk payload of picture n (signature first). Returns 0 if absent or not a PNG. */
int storage_picture_png(unsigned n,const volatile uint8_t **data,uint32_t *length);
/* 1 if picture n is in the Blorb's APal (adaptive palette) list. */
int storage_picture_adaptive(unsigned n);
int storage_picture_size(unsigned n,unsigned *width,unsigned *height);
int storage_sound_loops(unsigned n);
int storage_sound(unsigned n,uint32_t *addr,uint32_t *frames,uint32_t *rate,unsigned *bits);
int storage_read(unsigned file, unsigned sector, uint8_t *data);
int storage_write(unsigned bank, unsigned sector, const uint8_t *data);
int storage_writable(uint32_t sector);
uint32_t storage_story_size(void);
const char *storage_story_name(void);
const uint8_t *storage_story_id(void);
int storage_saves_available(void);
unsigned storage_game_slots(void);
int storage_select_save(unsigned slot);
#endif
