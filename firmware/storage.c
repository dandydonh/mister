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
/* The HPS loader writes the picked file (plain story or Z-code Blorb .zlb) into the container at 0x30100000. After
 * validation the story proper (the whole file, or the Blorb's Exec/ZCOD chunk) is copied to the story window at
 * 0x30000000, so the interpreter's hot path always reads a fixed, word-aligned story image. Pictures stay in the container. */
#define CONT ((volatile uint8_t *)0x30100000U)
#define CONT_W ((volatile uint32_t *)0x30100000U)
#define STORY ((volatile uint8_t *)0x30000000U)
#define STORY_W ((volatile uint32_t *)0x30000000U)
static uint32_t length,container_length,story_offset;
static uint8_t id[STORAGE_ID_BYTES];
static char name[]="story";
static uint32_t be32(uint32_t o){return ((uint32_t)CONT[o]<<24)|((uint32_t)CONT[o+1]<<16)|((uint32_t)CONT[o+2]<<8)|CONT[o+3];}
/* Z-code Blorb: FORM/IFRS, RIdx entry 'Exec' 0 -> ZCOD chunk. Returns 1 and sets off and len, or 0. */
static int blorb_exec(uint32_t total,uint32_t *off,uint32_t *len){
  if(total<32||be32(0)!=0x464f524dU||be32(8)!=0x49465253U)return 0;
  for(uint32_t pos=12;pos+8<=total;){
    uint32_t t=be32(pos),n=be32(pos+4);
    if(t==0x52496478U){ /* RIdx */
      uint32_t count=be32(pos+8);
      if(count>4096||pos+12+12*count>total)return 0;
      for(uint32_t i=0;i<count;i++){
        uint32_t e=pos+12+12*i;
        if(be32(e)==0x45786563U&&be32(e+4)==0){ /* Exec 0 */
          uint32_t s=be32(e+8);
          if(s+8>total||be32(s)!=0x5a434f44U)return 0; /* ZCOD */
          uint32_t l=be32(s+4);
          if(l<64||s+8+l>total)return 0;
          *off=s+8;*len=l;return 1;
        }
      }
      return 0;
    }
    if(n>total)return 0;
    pos+=8+n+(n&1);
  }
  return 0;
}
static void pictures_init(void);
int storage_init(void) {
  container_length=platform_story_length();
  file_sectors=REG(40);saves_checked=1;(void)saves_checked;
  if(container_length<64||container_length>0x100000U)return 0;
  uint32_t off=0,len=container_length;
  if(!blorb_exec(container_length,&off,&len)){off=0;len=container_length;}
  if(len>Z_STORY_MAX)return 0;
  unsigned v=CONT[off];
  if(v<3||v>6)return 0;
  /* Files are often padded (e.g. to whole sectors). Use the length declared in the header
   * (word at 0x1a: x2 for V3, x4 for V4/V5) when it is plausible; padding after it is ignored. */
  uint32_t declared=(((uint32_t)CONT[off+26]<<8)|CONT[off+27])*(v==3?2U:v==6?8U:4U);
  if(declared>=64&&declared<=len)len=declared;
  if(v==3&&len>V3_STORY_MAX)return 0;
  /* Copy story -> 0x30000000 as whole words (the SDRAM module ignores byte masks on writes). */
  uint32_t words=(len+3)/4,sh=(off&3)*8;const volatile uint32_t *src=CONT_W+(off>>2);
  uint32_t cur=src[0];
  for(uint32_t i=0;i<words;i++){
    if(sh){uint32_t nx=src[i+1];STORY_W[i]=(cur>>sh)|(nx<<(32-sh));cur=nx;}
    else STORY_W[i]=src[i];
  }
  story_offset=off;length=len;pictures_init();
  for(unsigned i=0;i<STORAGE_ID_BYTES;i++)id[i]=0;
  id[0]=STORY[2];id[1]=STORY[3];id[2]=STORY[28];id[3]=STORY[29];
  for(unsigned i=0;i<6;i++)id[4+i]=STORY[18+i];
  return 1;
}
/* ---- pictures ---- */
static const volatile uint8_t *pb;static uint32_t plen,pict_count;
static uint32_t pbe(uint32_t o){return ((uint32_t)pb[o]<<24)|((uint32_t)pb[o+1]<<16)|((uint32_t)pb[o+2]<<8)|pb[o+3];}
/* Locate a top-level chunk by tag; returns its file offset or 0. */
static uint32_t find_chunk(uint32_t tag){
  if(plen<32||pbe(0)!=0x464f524dU||pbe(8)!=0x49465253U)return 0;
  for(uint32_t pos=12;pos+8<=plen;){
    uint32_t t=pbe(pos),n=pbe(pos+4);
    if(t==tag)return pos;
    if(n>plen)return 0;
    pos+=8+n+(n&1);
  }
  return 0;
}
static uint32_t pict_index(void){return find_chunk(0x52496478U);}   /* RIdx */
/* APal: the pictures whose palette is 'adaptive': their own PLTE is only a placeholder, the colours come from the screen's shared palette. */
int storage_picture_adaptive(unsigned n){
  uint32_t a=find_chunk(0x4150616cU);   /* APal */
  if(!a)return 0;
  uint32_t cnt=pbe(a+4)/4;
  for(uint32_t i=0;i<cnt&&a+8+4*i+4<=plen;i++)if(pbe(a+8+4*i)==n)return 1;
  return 0;
}
static void pictures_init(void){
  uint32_t l=REG(64);pict_count=0;
  if(l>=32&&l<=0x100000U){pb=(const volatile uint8_t *)0x30200000U;plen=l;}
  else{pb=CONT;plen=container_length;}
  uint32_t ri=pict_index();if(!ri)return;
  uint32_t count=pbe(ri+8);if(count>4096||ri+12+12*count>plen)return;
  for(uint32_t i=0;i<count;i++)if(pbe(ri+12+12*i)==0x50696374U)pict_count++;
}
unsigned storage_pictures(void){return pict_count;}
int storage_picture_png(unsigned n,const volatile uint8_t **data,uint32_t *length){
  if(!pict_count)return 0;
  uint32_t ri=pict_index();if(!ri)return 0;
  uint32_t count=pbe(ri+8);if(count>4096||ri+12+12*count>plen)return 0;
  for(uint32_t i=0;i<count;i++){
    uint32_t e=ri+12+12*i;
    if(pbe(e)!=0x50696374U||pbe(e+4)!=n)continue;
    uint32_t s=pbe(e+8);if(s+32>plen||pbe(s)!=0x504e4720U)return 0;
    uint32_t l=pbe(s+4);if(s+8+l>plen)return 0;
    *data=pb+s+8;*length=l;return 1;
  }
  return 0;
}
int storage_picture_size(unsigned n,unsigned *width,unsigned *height){
  if(!pict_count)return 0;
  uint32_t ri=pict_index();if(!ri)return 0;
  uint32_t count=pbe(ri+8);if(count>4096||ri+12+12*count>plen)return 0;
  for(uint32_t i=0;i<count;i++){
    uint32_t e=ri+12+12*i;
    if(pbe(e)!=0x50696374U||pbe(e+4)!=n)continue;
    uint32_t s=pbe(e+8);if(s+32>plen)return 0;
    uint32_t t=pbe(s);
    if(t==0x504e4720U){*width=pbe(s+24);*height=pbe(s+28);return 1;} /* PNG chunk = signature(8) + IHDR chunk (len,'IHDR') + width,height */
    if(t==0x52656374U){*width=pbe(s+8);*height=pbe(s+12);return 1;} /* Rect placeholder */
    return 0;
  }
  return 0;
}
/* Sound n -> SDRAM byte address (relative to 0x30000000) of an AIFF mono 8/16-bit sample, frame count and rate; 0 if absent/unsupported. */
static unsigned pbe16(uint32_t o){return ((unsigned)pb[o]<<8)|pb[o+1];}
int storage_sound(unsigned n,uint32_t *addr,uint32_t *frames,uint32_t *rate,unsigned *bits){
  uint32_t ri=pict_index();if(!ri)return 0;
  uint32_t count=pbe(ri+8);if(count>4096||ri+12+12*count>plen)return 0;
  for(uint32_t i=0;i<count;i++){
    uint32_t e=ri+12+12*i;
    if(pbe(e)!=0x536e6420U||pbe(e+4)!=n)continue;   /* 'Snd ' */
    uint32_t s=pbe(e+8);if(s+12>plen||pbe(s)!=0x464f524dU||pbe(s+8)!=0x41494646U)return 0;   /* FORM....AIFF */
    uint32_t end=s+8+pbe(s+4);if(end>plen)end=plen;
    unsigned ch=0,b=0;uint32_t fr=0,rt=0;
    for(uint32_t p=s+12;p+8<=end;){
      uint32_t t=pbe(p),l=pbe(p+4);
      if(t==0x434f4d4dU&&p+26<=end){ /* COMM */
        ch=pbe16(p+8);fr=pbe(p+10);b=pbe16(p+14);
        unsigned ex=pbe16(p+16);uint32_t m=pbe(p+18);
        if(ex>=16383+10&&ex<=16383+31)rt=m>>(16383+31-ex);else rt=0;
      }else if(t==0x53534e44U&&p+16<=end){ /* SSND */
        uint32_t off=pbe(p+8),d=p+16+off;
        if(ch!=1||(b!=8&&b!=16)||!rt||d>end)return 0;
        uint32_t room=(end-d)/(b/8);if(fr>room)fr=room;
        *addr=(uint32_t)(pb-(const volatile uint8_t *)0x30000000U)+d;*frames=fr;*rate=rt;*bits=b;return fr!=0;
      }
      p+=8+l+(l&1);
    }
    return 0;
  }
  return 0;
}
/* Blorb 'Loop' chunk (V3 has no repeat operand): pairs (sound, repeats); returns the repeat count (0 = forever) or -1 if sound n does not loop. */
int storage_sound_loops(unsigned n){
  uint32_t a=find_chunk(0x4c6f6f70U);   /* Loop */
  if(!a)return -1;
  uint32_t cnt=pbe(a+4)/8;
  for(uint32_t i=0;i<cnt&&a+8+8*i+8<=plen;i++)if(pbe(a+8+8*i)==n)return (int)pbe(a+12+8*i);
  return -1;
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
