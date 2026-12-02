/* Host-side (PC) platform for the Z-machine core: runs firmware/zmachine.c, output.c, screen.c, unicode.c unchanged against a story file,
 * simulates the 80x32 text layer, logs picture/sound calls and plays keys from a script, then dumps the final screen.
 *   zhost STORY [KEYS] [BLORB]     env ZVER (log), ZSNAP=n (also dump the screen after the n-th key prompt)
 * KEYS: text; \n = Enter, \xHH = byte. When the keys run out the screen is dumped and the run ends (exit 0). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../firmware/platform.h"
#include "../firmware/storage.h"
#include "../firmware/screen.h"
#include "../firmware/gfx.h"
#include "../firmware/ps2.h"
#include "../firmware/fastcopy.h"
extern uint8_t story_image[];
uint32_t host_areg[64];
static uint32_t TEXT[2560];
static unsigned row=1,column=0;
unsigned display_bar;
static unsigned more_col;
static uint8_t *story_buf;static unsigned story_len;
static uint8_t *blb;static unsigned blb_len;
static const char *keys;static unsigned keypos,nkeys,nprompts,snap_every;
static uint32_t ms;
static int verbose,dumped;
static void dump(const char *title);
/* ---- platform ---- */
void platform_init(void){
  console_page_height(32);
  for(unsigned i=0;i<2560;i++)TEXT[i]=' ';
  verbose=getenv("ZVERBOSE")!=NULL;
}
unsigned platform_story_length(void){return story_len;}
uint32_t platform_ms(void){ms+=100;return ms;}
void console_key_deadline(int e,uint32_t at){(void)e;(void)at;}
void platform_mouse_enable(int on){(void)on;}
void platform_mouse_pos(unsigned *x,unsigned *y,unsigned *b){*x=*y=*b=0;}
void platform_mouse_click(unsigned *x,unsigned *y){*x=*y=0;}
unsigned platform_mouse_click_button(void){return 1;}
void ps2_menu_enable(int on){(void)on;}
void ps2_reset(void){}
int ps2_key(unsigned s){(void)s;return 0;}
/* ---- keys ---- */
static int next_key(void){
  nprompts++;
  if(keypos>=nkeys){dump("final screen");exit(0);}
  int c=(unsigned char)keys[keypos++];
  if(c=='\\'&&keypos<nkeys){
    int d=keys[keypos++];
    if(d=='n')c=13;else if(d=='x'&&keypos+1<nkeys){char h[3]={keys[keypos],keys[keypos+1],0};keypos+=2;c=(int)strtol(h,0,16);}
    else c=d;
  }
  if(snap_every&&nprompts%snap_every==0){char t[40];snprintf(t,sizeof t,"after key %u",nprompts);dump(t);}
  return c;
}
int console_event_get(void){screen_flush();console_story_flush();console_page_reset();return next_key();}
int console_get(void){return key_plain(console_event_get());}
void console_input_begin(void){screen_flush();console_story_flush();console_page_height(32-display_bar);console_page_reset();}
void console_more(void){fprintf(stderr,"[MORE] at row %u col %u\n",row,more_col);more_col=0;next_key();}
void console_more_column(unsigned c){more_col=c;}
void console_serial_emit(int c){(void)c;}
void console_serial_previous(unsigned w){(void)w;}
/* ---- console (V3 scrolling model) ---- */
static void newline(void){column=0;if(++row<32)return;row=31;memmove(TEXT+80,TEXT+160,sizeof(uint32_t)*80*30);for(unsigned i=2480;i<2560;i++)TEXT[i]=' ';}
void console_clear(void){for(unsigned i=0;i<2560;i++)TEXT[i]=' ';row=1;column=0;}
void console_emit(int c){
  if(c=='\n'){newline();return;}
  if(c==8){if(column){column--;TEXT[row*80+column]=' ';}return;}
  if(c<32||c>126)return;
  TEXT[row*80+column]=c;column++;
}
int console_previous_line(void){if(row<=1)return 0;row--;column=CONSOLE_COLUMNS-1;return 1;}
static char status_line[80];
void status_put(unsigned col,int c){if(col<80){TEXT[col]=(uint32_t)c|0x80000000u;status_line[col]=c;}}
void status_flush(unsigned right_start){(void)right_start;}
/* ---- display (text layer) ---- */
void display_move(unsigned r,unsigned c){row=r+display_bar;column=c;}
void display_cell(unsigned r,unsigned c,int ch,unsigned inv){
  if(r+display_bar>=32||c>79)return;
  TEXT[(r+display_bar)*80+c]=(uint32_t)ch|(inv?0x80000000u:0);column=c+1;row=r+display_bar;
}
void display_clear(unsigned first,unsigned last){
  if(last>32-display_bar)last=32-display_bar;
  for(unsigned r=first;r<last;r++)for(unsigned c=0;c<80;c++)TEXT[(r+display_bar)*80+c]=' ';
}
void display_pull_in(unsigned last){(void)last;}
void display_save(unsigned r,unsigned n,uint32_t *b){for(unsigned i=0;i<n*80&&r*80+i<2560;i++)b[i]=TEXT[r*80+i];}
void display_restore(unsigned r,unsigned n,const uint32_t *b){for(unsigned i=0;i<n*80&&r*80+i<2560;i++)TEXT[r*80+i]=b[i];}
void display_clear_rect(unsigned t,unsigned l,unsigned h,unsigned w){for(unsigned r=t;r<t+h&&r<32;r++)for(unsigned c=l;c<l+w&&c<80;c++)TEXT[r*80+c]=' ';}
void display_scroll_rect(unsigned top,unsigned left,unsigned height,unsigned width,int lines){
  unsigned n=lines<0?-lines:lines;if(!n||top>=32||left>=80)return;
  if(top+height>32)height=32-top;if(left+width>80)width=80-left;
  if(n>=height){display_clear_rect(top,left,height,width);return;}
  for(unsigned i=0;i<height-n;i++){unsigned dst=lines>0?top+i:top+height-1-i,src=lines>0?dst+n:dst-n;for(unsigned c=left;c<left+width;c++)TEXT[dst*80+c]=TEXT[src*80+c];}
  for(unsigned i=0;i<n;i++){unsigned r=lines>0?top+height-1-i:top+i;for(unsigned c=left;c<left+width;c++)TEXT[r*80+c]=' ';}
}
void display_scroll(unsigned top){
  for(unsigned i=(top+display_bar)*80;i<2480;i++)TEXT[i]=TEXT[i+80];
  for(unsigned i=2480;i<2560;i++)TEXT[i]=' ';
  row=31;column=0;
}
/* ---- gfx (log only) ---- */
static int gfx_on;
void gfx_init(void){gfx_on=blb!=NULL;}
int gfx_active(void){return gfx_on;}
void gfx_clear_all(void){if(verbose)fprintf(stderr,"gfx clear all\n");}
void gfx_draw(unsigned pic,int y,int x,unsigned win,int s){(void)s;fprintf(stderr,"PIC draw %u at y=%d x=%d (units) win=%u\n",pic,y,x,win);}
void gfx_erase_picture(unsigned pic,int y,int x){fprintf(stderr,"PIC erase %u at y=%d x=%d\n",pic,y,x);}
void gfx_clear_units(unsigned y,unsigned x,unsigned h,unsigned w,int win){if(verbose)fprintf(stderr,"gfx clear units y=%u x=%u h=%u w=%u win=%d\n",y,x,h,w,win);}
void gfx_scroll(unsigned win,unsigned y,unsigned x,unsigned h,unsigned w,int l){(void)win;(void)y;(void)x;(void)h;(void)w;(void)l;}
/* ---- storage ---- */
static uint32_t be(const uint8_t *p){return (p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3];}
int storage_init(void){if(story_len<64)return 0;memcpy(story_image,story_buf,story_len);return 1;}
uint32_t storage_story_size(void){return story_len;}
const char *storage_story_name(void){return "story";}
static uint8_t story_id[16];
const uint8_t *storage_story_id(void){memcpy(story_id,story_buf+18,6);return story_id;}
int storage_saves_available(void){return 0;}
unsigned storage_game_slots(void){return 1;}
int storage_select_save(unsigned slot){(void)slot;return 1;}
int storage_read(unsigned f,unsigned s,uint8_t *d){(void)f;(void)s;(void)d;return 0;}
int storage_write(unsigned b,unsigned s,const uint8_t *d){(void)b;(void)s;(void)d;return 0;}
int storage_writable(uint32_t s){(void)s;return 0;}
static const uint8_t *pict_find(uint32_t type,unsigned n){
  if(!blb||blb_len<24)return 0;uint32_t cnt=be(blb+20);
  for(uint32_t i=0;i<cnt;i++){const uint8_t *e=blb+24+12*i;if(be(e)==type&&be(e+4)==n){uint32_t off=be(e+8);return off+8<=blb_len?blb+off:0;}}
  return 0;
}
unsigned storage_pictures(void){
  if(!blb||blb_len<24)return 0;uint32_t cnt=be(blb+20),k=0;
  for(uint32_t i=0;i<cnt;i++)if(be(blb+24+12*i)==0x50696374u)k++;
  return k;
}
int storage_picture_size(unsigned n,unsigned *w,unsigned *h){
  const uint8_t *c=pict_find(0x50696374u,n);if(verbose)fprintf(stderr,"picture_data %u -> %s\n",n,c?"yes":"no");if(!c)return 0;
  if(be(c)==0x504e4720u){*w=be(c+24);*h=be(c+28);return 1;}
  if(be(c)==0x52656374u){*w=be(c+8);*h=be(c+12);return 1;}
  return 0;
}
int storage_picture_png(unsigned n,const volatile uint8_t **d,uint32_t *l){(void)n;(void)d;(void)l;return 0;}
int storage_picture_adaptive(unsigned n){(void)n;return 0;}
int storage_sound_loops(unsigned n){(void)n;return 0;}
int storage_sound(unsigned n,uint32_t *a,uint32_t *f,uint32_t *r,unsigned *b){(void)a;(void)f;(void)r;(void)b;fprintf(stderr,"SOUND effect %u\n",n);return 0;}
/* ---- fastcopy ---- */
void copy_out(uint8_t *d,const volatile uint8_t *s,unsigned n){memcpy(d,(const void*)s,n);}
void copy_in(volatile uint8_t *d,const uint8_t *s,unsigned n){memcpy((void*)d,s,n);}
uint32_t hash_bytes(uint32_t h,const uint8_t *p,unsigned n){while(n--)h=h*31+*p++;return h;}
/* ---- driver ---- */
static void put_utf8(uint32_t c){
  if(c<0x80)putchar(c);else if(c<0x800){putchar(0xc0|c>>6);putchar(0x80|(c&63));}
  else if(c<0x10000){putchar(0xe0|c>>12);putchar(0x80|((c>>6)&63));putchar(0x80|(c&63));}
  else{putchar(0xf0|c>>18);putchar(0x80|((c>>12)&63));putchar(0x80|((c>>6)&63));putchar(0x80|(c&63));}
}
static void dump(const char *title){
  dumped=1;
  printf("==== %s (80x32 text layer; | = rows' edge) ====\n",title);
  for(unsigned r=0;r<32;r++){
    unsigned last=80;while(last&&((TEXT[r*80+last-1]&0x7fffffffu)==' '))last--;
    printf("%2u|",r);for(unsigned c=0;c<last;c++){uint32_t v=TEXT[r*80+c];put_utf8(v&0x7fffffffu?v&0x7fffffffu:' ');}printf("\n");
  }
  fflush(stdout);
}
static uint8_t *slurp(const char *f,unsigned *n){FILE *fp=fopen(f,"rb");if(!fp){perror(f);exit(1);}fseek(fp,0,SEEK_END);long l=ftell(fp);fseek(fp,0,SEEK_SET);uint8_t *b=malloc(l+1);if(fread(b,1,l,fp)!=(size_t)l)exit(1);fclose(fp);*n=l;return b;}
static void at_exit_dump(void){if(!dumped)dump("screen at exit");}
__attribute__((constructor)) static void host_ctor(int argc,char **argv,char **envp){
  (void)envp;
  if(argc<2){fprintf(stderr,"usage: zhost STORY [KEYS] [BLORB]\n");exit(1);}
  story_buf=slurp(argv[1],&story_len);
  keys=argc>2?argv[2]:"";nkeys=strlen(keys);
  if(argc>3)blb=slurp(argv[3],&blb_len);
  if(getenv("ZSNAP"))snap_every=atoi(getenv("ZSNAP"));
  atexit(at_exit_dump);
}
