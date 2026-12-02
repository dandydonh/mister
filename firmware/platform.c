#include "platform.h"
#include "storage.h"
#include "screen.h"
#include "unicode.h"
#include "ps2.h"
#ifndef REG
#define REG(n) (*(volatile uint32_t *)(0x20000000U+(n)))
#endif
#ifndef TEXT
#define TEXT ((volatile uint32_t *)0x10000000U)
#endif
static unsigned row=1,column=0;
#define GRAM ((volatile uint32_t *)0x10020000U)   /* glyph-cache RAM: one 16-bit glyph row per word, index (slot<<5)|row */
#define FONT ((volatile uint32_t *)0x30300000U)   /* font file (tools/gen_font_file.py) loaded into SDRAM */
/* Text-RAM cell: bit7 = inverse, bits 6:0 = g[6:0], bit8 = g[7], bits 11:9 = g[10:8] (11-bit glyph index g).
 * g<256 = ROM glyph: 0..127 ASCII; 128..223 = U+00A0..U+00FF; 224..234 = oe, OE, quotes, dashes, ellipsis, bullet, euro
 * (tools/gen_font_latin1.py). g = 0x400|slot = glyph-cache slot (1024 slots), filled on demand from the font file. */
#define CSLOTS 1024
static uint32_t slot_cp[CSLOTS];   /* code point held by each cache slot, 0 = free */
static uint16_t slot_hint[256];    /* cp&255 -> slot+1 (verified against slot_cp) */
static unsigned slot_next;
static int font_state=-1;          /* -1 unknown, 0 absent/invalid, 1 usable */
static unsigned slot_alloc(void) {
  for(int pass=0;pass<2;pass++) {
    for(unsigned k=0;k<CSLOTS;k++){unsigned s=(slot_next+k)%CSLOTS;if(!slot_cp[s]){slot_next=s+1;return s+1;}}
    if(pass)break;
    /* Full: free every slot that no on-screen cell references. */
    uint8_t used[CSLOTS/8];for(unsigned i=0;i<CSLOTS/8;i++)used[i]=0;
    for(unsigned i=0;i<2560;i++){
      unsigned c=TEXT[i];
      if(c&0x800){unsigned s=((c&127)|((c>>1)&128)|(((c>>9)&3)<<8));used[s>>3]|=1U<<(s&7);}
    }
    for(unsigned s=0;s<CSLOTS;s++)if(!(used[s>>3]&(1U<<(s&7))))slot_cp[s]=0;
  }
  return 0;
}
static unsigned cache_glyph(unsigned cp) {
  if(cp>0xffffU||font_state==0)return 0;
  if(font_state<0){
    uint32_t len=REG(56);
    font_state=(len>=32&&FONT[0]==0x544e465aU&&FONT[1]==1&&FONT[3]+4*FONT[2]<=len)?1:0;
    if(!font_state)return 0;
  }
  unsigned h=slot_hint[cp&255];
  if(h&&slot_cp[h-1]==cp)return 0x400|(h-1);
  for(unsigned s=0;s<CSLOTS;s++)if(slot_cp[s]==cp){slot_hint[cp&255]=s+1;return 0x400|s;}
  uint32_t n=FONT[2],io=FONT[3]/4,dof=FONT[4]/4;
  unsigned lo=0,hi=n;
  while(lo<hi){
    unsigned mid=(lo+hi)/2;uint32_t v=FONT[io+mid]&0xffffffU;
    if(v==cp){
      unsigned s=slot_alloc();if(!s)return 0;s--;
      for(unsigned k=0;k<11;k++){uint32_t w=FONT[dof+mid*11+k];GRAM[(s<<5)+2*k]=w&0xffff;GRAM[(s<<5)+2*k+1]=w>>16;}
      slot_cp[s]=cp;slot_hint[cp&255]=s+1;return 0x400|s;
    }
    if(v<cp)lo=mid+1;else hi=mid;
  }
  return 0;
}
static unsigned glyph_cell(unsigned ch) {
  unsigned g;
  if(ch<128)g=ch;
  else if(ch>=0xa0&&ch<=0xff)g=128+ch-0xa0;
  else switch(ch){
    case 0x152:g=224;break;case 0x153:g=225;break;case 0x2018:g=226;break;case 0x2019:g=227;break;
    case 0x201c:g=228;break;case 0x201d:g=229;break;case 0x2013:g=230;break;case 0x2014:g=231;break;
    case 0x2026:g=232;break;case 0x2022:g=233;break;case 0x20ac:g=234;break;
    default:g=cache_glyph(ch);if(!g)g='?';
  }
  return (g&127)|((g&128)<<1)|((g>>8)<<9);
}
static uint8_t pending_keys[64],report_bytes[16];
static unsigned pending_count,pending_read,report_length,report_state,report_rows,report_columns;
static unsigned report_received;
static unsigned terminal_rows=18,terminal_columns=80;
static void terminal_size(void);
static char status_line[80];
static void serial_string(const char *s){while(*s)REG(20)=*s++;}
void console_clear(void) {
  for(unsigned i=0;i<2560;i++)TEXT[i]=' ';
  row=1;column=0;
  serial_string("\033[0m\033[2J\033[2;1H");
}
static void newline(void) {
  column=0;if(++row<32)return;row=31;
  for(unsigned i=80;i<2480;i++)TEXT[i]=TEXT[i+80];
  for(unsigned i=2480;i<2560;i++)TEXT[i]=' ';
}
void console_emit(int c) {
  if(c=='\n'){newline();return;}
  if(c==8){if(column){column--;TEXT[row*80+column]=' ';}return;}
  if(c<32||c>126)return;
  TEXT[row*80+column]=c;
  column++;
}
int console_previous_line(void) {
  if(row<=1)return 0;
  row--;column=CONSOLE_COLUMNS-1;
  return 1;
}
void status_put(unsigned col,int c){if(col<80){TEXT[col]=c|128;status_line[col]=c;}}
void status_flush(unsigned right_start){
  unsigned left_end=right_start;
  while(left_end&&status_line[left_end-1]==' ')left_end--;
  // Save the input cursor, update the reserved first row, then restore it.
  serial_string("\0337\033[1;1H\033[2K");
  for(unsigned i=0;i<left_end;i++)REG(20)=status_line[i];
  // Clamp to the actual terminal's right edge, leaving one blank column.
  serial_string("\033[999C\033[");
  unsigned width=80-right_start,k=0;char digits[3];
  do{digits[k++]='0'+width%10;width/=10;}while(width);
  while(k)REG(20)=digits[--k];
  REG(20)='D';
  for(unsigned i=right_start;i<80;i++)REG(20)=status_line[i];
  serial_string("\0338");
}
/* V4/V5 reserve the top text row for a title bar: game row r is screen row r+display_bar. */
unsigned display_bar;
static unsigned display_row=99,display_col=99,display_inverse=99;
static void serial_number(unsigned n) { if(n>=10)serial_number(n/10);REG(20)='0'+n%10; }
void display_move(unsigned r,unsigned c) {
  serial_string("\033[");serial_number(r+1+display_bar);REG(20)=';';serial_number(c+1);REG(20)='H';
  display_row=r;display_col=c;row=r+display_bar;column=c;
}
void display_cell(unsigned r,unsigned c,int ch,unsigned inverse) {
  unsigned width=unicode_columns(ch);
  if(r+display_bar>=32||c>79)return;
  if(display_row!=r||display_col!=c)display_move(r,c);
  if(display_inverse!=inverse){serial_string(inverse?"\033[7m":"\033[0m");display_inverse=inverse;}
  if(width)TEXT[(r+display_bar)*80+c]=glyph_cell(ch)|(inverse?128:0);
  if(width==2&&c+1<80)TEXT[(r+display_bar)*80+c+1]=' '|(inverse?128:0);
  uint8_t bytes[4];unsigned count=unicode_encode(ch,bytes);
  for(unsigned i=0;i<count;i++)REG(20)=bytes[i];
  display_col=c+width;column=c+width;
}
void display_clear(unsigned first,unsigned last) {
  if(last>32-display_bar)last=32-display_bar;
  for(unsigned r=first;r<last;r++){
    display_move(r,0);serial_string("\033[0m\033[2K");
    for(unsigned c=0;c<80;c++)TEXT[(r+display_bar)*80+c]=' ';
  }
  display_inverse=0;display_row=display_col=99;
}
/* Text runs past column 'last' (it would lie under a border picture): move the block of such rows left, as far as the overflow, when the space to its left is empty. */
void display_pull_in(unsigned last) {
  unsigned lo[32],hi[32],shift=0,start=80;
  for(unsigned r=0;r<32;r++){lo[r]=80;hi[r]=0;
    for(unsigned c=0;c<80;c++)if((TEXT[r*80+c]&~128U)!=' '){if(lo[r]==80)lo[r]=c;hi[r]=c;}
    if(lo[r]<80&&hi[r]>last){if(hi[r]-last>shift)shift=hi[r]-last;if(lo[r]<start)start=lo[r];}}
  if(!shift||start<shift)return;
  for(unsigned r=0;r<32;r++)if(lo[r]<80&&lo[r]>=start){
    for(unsigned c=lo[r];c<=hi[r];c++){TEXT[r*80+c-shift]=TEXT[r*80+c];TEXT[r*80+c]=' ';}}
  display_row=display_col=99;
}
/* Copy 'n' whole text rows out of / back into the text layer (menu overlay). */
void display_save(unsigned r,unsigned n,uint32_t *buf){for(unsigned i=0;i<n*80&&r*80+i<2560;i++)buf[i]=TEXT[r*80+i];}
void display_restore(unsigned r,unsigned n,const uint32_t *buf){for(unsigned i=0;i<n*80&&r*80+i<2560;i++)TEXT[r*80+i]=buf[i];display_row=display_col=99;}
void display_clear_rect(unsigned top,unsigned left,unsigned height,unsigned width) {
  for(unsigned r=top;r<top+height&&r<32;r++)for(unsigned c=left;c<left+width&&c<80;c++)TEXT[r*80+c]=' ';
  display_row=display_col=99;
}
/* Scroll a character rectangle: lines>0 moves text up, <0 down; vacated rows are blanked. Serial terminals are not redrawn (V6 is HDMI-only). */
void display_scroll_rect(unsigned top,unsigned left,unsigned height,unsigned width,int lines) {
  unsigned n=lines<0?-lines:lines;
  if(!n||top>=32||left>=80)return;
  if(top+height>32)height=32-top;if(left+width>80)width=80-left;
  if(n>=height){display_clear_rect(top,left,height,width);return;}
  for(unsigned i=0;i<height-n;i++){
    unsigned dst=lines>0?top+i:top+height-1-i,src=lines>0?dst+n:dst-n;
    for(unsigned c=left;c<left+width;c++)TEXT[dst*80+c]=TEXT[src*80+c];
  }
  for(unsigned i=0;i<n;i++){unsigned r=lines>0?top+height-1-i:top+i;for(unsigned c=left;c<left+width;c++)TEXT[r*80+c]=' ';}
  display_row=display_col=99;
}
void display_scroll(unsigned top) {
  for(unsigned i=(top+display_bar)*80;i<2480;i++)TEXT[i]=TEXT[i+80];
  for(unsigned i=2480;i<2560;i++)TEXT[i]=' ';
  serial_string("\033[0m\033[");serial_number(top+1+display_bar);serial_string(";32r\033[32;1H\r\n");
  display_inverse=0;
  display_row=31-display_bar;display_col=0;row=31;column=0;
}
/* Only a complete cursor report is consumed. Arrow keys and ordinary input
 * survive a probe, and a delayed reply cannot become a game command. */
static void terminal_byte(unsigned c) {
  if(report_length==sizeof(report_bytes)){
    for(unsigned i=0;i<report_length;i++)pending_keys[pending_count++]=report_bytes[i];
    report_length=0;
  }
  if(!report_length&&c!=27){pending_keys[pending_count++]=c;return;}
  report_bytes[report_length++]=c;
  if(report_length==1){report_state=1;report_rows=report_columns=0;return;}
  if(report_state==1&&c=='['){report_state=2;return;}
  if(report_state==2&&c>='0'&&c<='9'&&report_rows<100){report_rows=report_rows*10+c-'0';return;}
  if(report_state==2&&c==';'&&report_length>3){report_state=3;return;}
  if(report_state==3&&c>='0'&&c<='9'&&report_columns<100){report_columns=report_columns*10+c-'0';return;}
  if(report_state==3&&c=='R'&&report_rows>=4&&report_columns>=8){
    terminal_rows=report_rows;terminal_columns=report_columns;report_received=1;
  }else for(unsigned i=0;i<report_length;i++)pending_keys[pending_count++]=report_bytes[i];
  report_length=0;
}
uint32_t platform_ms(void){return REG(60);}
static int key_wait;static uint32_t key_at;static int mouse_on;static unsigned click_btn;
void platform_mouse_enable(int on){mouse_on=on;REG(96)=0;REG(104)=on?1:0;}
void platform_mouse_pos(unsigned *x,unsigned *y,unsigned *b){uint32_t p=REG(92);*x=p&0x7ff;*y=(p>>16)&0x7ff;*b=REG(96)&7;}
void platform_mouse_click(unsigned *x,unsigned *y){uint32_t p=REG(100);*x=p&0x7ff;*y=(p>>16)&0x7ff;}
unsigned platform_mouse_click_button(void){return click_btn;}   /* button of the last KEY_CLICK: 1 left, 2 right */
void console_key_deadline(int enable,uint32_t at){key_wait=enable;key_at=at;}
static int raw_console_event_get(void) {
  static unsigned previous_cr;
  for(;;) {
    uint32_t v;
    if(mouse_on&&(REG(96)&256)){click_btn=(REG(96)>>13)&3;REG(96)=0;return KEY_CLICK;}
    if(pending_read<pending_count){v=pending_keys[pending_read++]|256;if(pending_read==pending_count)pending_read=pending_count=0;}
    else {v=REG(0);if(v&256){terminal_byte(v&255);continue;}}
    if(v&256){int c=v&255;if(c==10&&previous_cr){previous_cr=0;continue;}previous_cr=c==13;return c;}
    v=REG(16);if(!(v&256)){if(key_wait&&(int32_t)(REG(60)-key_at)>=0)return KEY_TIMEOUT;continue;}
    int key=ps2_key(v&255);if(key)return key;
  }
}
static int raw_console_get(void){return key_plain(raw_console_event_get());}
int console_event_get(void) {
  screen_flush();console_story_flush();console_page_reset();
  return raw_console_event_get();
}
int console_get(void){return key_plain(console_event_get());}
static unsigned more_col;
void console_more_column(unsigned col){more_col=col<74?col:0;}
void console_more(void) {
  // Called at column zero after a newline. Preserve cells under the prompt,
  // and read keys without recursively flushing the active output word.
  unsigned saved[6];
  unsigned mc=more_col;more_col=0;
  for(unsigned i=0;i<6;i++)saved[i]=TEXT[row*80+mc+i];
  serial_string("\033[0m[MORE]");
  for(unsigned i=0;i<6;i++)TEXT[row*80+mc+i]="[MORE]"[i];
  int c;do{c=raw_console_get();}while(c!=' '&&c!='\r'&&c!='\n');
  serial_string("\b\b\b\b\b\b");
  for(unsigned i=0;i<6;i++){
    TEXT[row*80+mc+i]=saved[i];serial_string(saved[i]&128?"\033[7m":"\033[0m");REG(20)=screen.font?(saved[i]&127):' ';
  }
  serial_string("\b\b\b\b\b\b");display_row=display_col=display_inverse=99;
  terminal_size();
}
/* Save/restore the cursor so probing never moves an in-progress prompt.
 * Failed probes retain the last known dimensions and preserve typed input. */
static void terminal_size(void) {
  /* MiSTer: fixed 80x32 text screen, no serial terminal to probe. */
  console_width(CONSOLE_COLUMNS);
  console_page_height(32-display_bar);
}
void console_input_begin(void) {
  screen_flush();console_story_flush();terminal_size();console_page_reset();
}
void console_serial_emit(int c) { if(c=='\n')REG(20)='\r';REG(20)=c; }
void console_serial_previous(unsigned width) {
  serial_string("\033[1A\033[");serial_number(width-1);REG(20)='C';
}
/* ---- SDRAM self-test: writes a pattern to a scratch area (0x30380000), then reads it back with each
 * read-capture setting (REG 52) and keeps the middle of the passing range. Result is printed on screen. ---- */
static void p_str(const char *s){while(*s)console_emit(*s++);}
static void p_hex(uint32_t v,unsigned d){while(d--)console_emit("0123456789abcdef"[(v>>(4*d))&15]);}
static uint32_t test_pat(unsigned i){return (0x9e3779b1U*(i+1))^(0x01010101U<<(i&7));}
static void sdram_calibrate(void){
  volatile uint32_t *t=(volatile uint32_t*)0x30380000U;
  uint32_t bad_got=0,bad_exp=0;unsigned bad_i=0,have_bad=0,start=0,len=0,best_start=0,best_len=0;unsigned ok[14];
  for(unsigned i=0;i<64;i++)t[i]=test_pat(i);
  /* Sample points in time order: step s on the rising edge, then step s on the falling edge (10 ns apart). */
  for(unsigned idx=0;idx<14;idx++){
    unsigned s=4+idx/2,neg=idx&1;REG(52)=s|(neg<<4);ok[idx]=1;
    for(unsigned i=0;i<64;i++){uint32_t g=t[i];if(g!=test_pat(i)){ok[idx]=0;if(!have_bad){have_bad=1;bad_got=g;bad_exp=test_pat(i);bad_i=i;}}}
    if(ok[idx]){if(!len)start=idx;len++;if(len>best_len){best_len=len;best_start=start;}}else len=0;
  }
  if(best_len){unsigned idx=best_start+(best_len-1)/2;unsigned s=4+idx/2,neg=idx&1;REG(52)=s|(neg<<4);}
  else{REG(52)=7;p_str("SDRAM TEST FAILED: word ");p_hex(bad_i,2);p_str(" read ");p_hex(bad_got,8);p_str(" expected ");p_hex(bad_exp,8);p_str("\n");}
}
/* Address-line check for the 4 MB window: one probe word per SDRAM byte-address bit 9..21 (the 13 row bits) plus the base.
 * Any two aliasing probes mean a row bit does not reach the chip. Non-destructive: originals are saved and restored. */
static void sdram_alias_test(void){
  const uint32_t base=0x30380010U;volatile uint32_t *p[14];uint32_t save[14];unsigned bad=0;
  p[0]=(volatile uint32_t*)base;
  for(unsigned b=0;b<13;b++)p[b+1]=(volatile uint32_t*)(base^(1U<<(9+b)));
  for(unsigned i=0;i<14;i++)save[i]=*p[i];
  for(unsigned i=0;i<14;i++)*p[i]=0xa5000000U+i*0x010101U;
  for(unsigned i=0;i<14;i++)if(*p[i]!=0xa5000000U+i*0x010101U)bad|=1U<<i;
  for(unsigned i=0;i<14;i++)*p[i]=save[i];
  if(bad){p_str("SDRAM ADDRESS TEST FAILED: ");p_hex(bad,4);p_str("\n");}
  else p_str("SDRAM 4 MB ok\n");
}
void platform_init(void){
  ps2_reset();
  row=1;column=0;
  console_reset();
  terminal_rows=32;terminal_columns=80;pending_count=pending_read=report_length=0;terminal_size();
  for(unsigned i=0;i<2560;i++)TEXT[i]=' ';
  sdram_calibrate();
  sdram_alias_test();
}
/* Story length in bytes written by the HPS loader; zero until a story is loaded. */
unsigned platform_story_length(void){return REG(28);}
/* Freestanding compiler helpers. */
void *memcpy(void *d,const void *s,unsigned n){uint8_t *a=d;const uint8_t *b=s;while(n--)*a++=*b++;return d;}
void *memset(void *d,int v,unsigned n){uint8_t *a=d;while(n--)*a++=v;return d;}
