/* MiSTer storage: the HPS loader writes the story straight into story RAM
 * (0x30000000). The SD card is never touched directly: MiSTer's Main mounts
 * saves/Zork/<story>.sav as a virtual disk and the core reads/writes 512-byte
 * blocks of it. Layout: bank A = sectors 0..255, bank B = sectors 256..511.
 * Main only creates the file when sector 0 is written first and only lets the
 * file grow contiguously, so writes past the current end fill the gap first. */
#include "storage.h"
#include "platform.h"
#define REG(n) (*(volatile uint32_t *)(0x20000000U+(n)))
#define BUF ((volatile uint32_t *)0x20000200U)
#define BANK_SECTORS 256U
static unsigned file_sectors,saves_checked;
static int saves_ok(void){return REG(36)&1;}
static int wait_idle(void){
  for(unsigned i=0;i<4000000;i++){uint32_t s=REG(36);if(!(s&2))return !(s&4);}
  return 0;
}
static int raw_read(uint32_t lba,uint8_t *data){
  if(!saves_ok())return 0;
  REG(44)=lba;REG(48)=1;
  if(!wait_idle())return 0;
  /* PERF: callers pass the 4-byte-aligned sector buffer; copy whole words (same little-endian byte image). */
  uint32_t *dw=(uint32_t *)data;for(unsigned i=0;i<128;i++)dw[i]=BUF[i];
  return 1;
}
static int raw_write(uint32_t lba,const uint8_t *data){
  if(!saves_ok())return 0;
  const uint32_t *sw=(const uint32_t *)data;for(unsigned i=0;i<128;i++)BUF[i]=sw[i];
  REG(44)=lba;REG(48)=2;
  if(!wait_idle())return 0;
  if(lba>=file_sectors)file_sectors=lba+1;
  return 1;
}
static int blank_write(uint32_t lba){
  for(unsigned i=0;i<128;i++)BUF[i]=0xffffffffU;
  REG(44)=lba;REG(48)=2;
  if(!wait_idle())return 0;
  if(lba>=file_sectors)file_sectors=lba+1;
  return 1;
}
#define STORY ((volatile uint8_t *)0x30000000U)
static uint32_t length;
static uint8_t id[STORAGE_ID_BYTES];
static char name[]="story";
int storage_init(void) {
  length=platform_story_length();
  file_sectors=REG(40);saves_checked=1;(void)saves_checked;
  if(length<64||length>Z_STORY_MAX)return 0;
  unsigned v=STORY[0];
  if(v!=3&&v!=5)return 0;
  /* Files are often padded (e.g. to whole sectors). Use the length declared in the header
   * (word at 0x1a: x2 for V3, x4 for V5) when it is plausible; padding after it is ignored. */
  uint32_t declared=(((uint32_t)STORY[26]<<8)|STORY[27])*(v==3?2U:4U);
  if(declared>=64&&declared<=length)length=declared;
  if(v==3&&length>V3_STORY_MAX)return 0;
  for(unsigned i=0;i<STORAGE_ID_BYTES;i++)id[i]=0;
  id[0]=STORY[2];id[1]=STORY[3];id[2]=STORY[28];id[3]=STORY[29];
  for(unsigned i=0;i<6;i++)id[4+i]=STORY[18+i];
  return 1;
}
int storage_read(unsigned file,unsigned sector,uint8_t *data){
  if(file==STORAGE_STORY||sector>=BANK_SECTORS)return 0;
  return raw_read((file-STORAGE_SAVE_A)*BANK_SECTORS+sector,data);
}
int storage_write(unsigned bank,unsigned sector,const uint8_t *data){
  /* Unlike storage_read, the first argument is the bank number (0 = A, 1 = B). */
  if(bank>1||sector>=BANK_SECTORS)return 0;
  uint32_t lba=bank*BANK_SECTORS+sector;
  while(file_sectors<lba)if(!blank_write(file_sectors))return 0;
  return raw_write(lba,data);
}
int storage_writable(uint32_t sector){(void)sector;return saves_ok();}
uint32_t storage_story_size(void){return length;}
const char *storage_story_name(void){return name;}
const uint8_t *storage_story_id(void){return id;}
int storage_saves_available(void){return saves_ok();}
unsigned storage_game_slots(void){return saves_ok()?1:0;}
int storage_select_save(unsigned slot){(void)slot;return saves_ok();}
