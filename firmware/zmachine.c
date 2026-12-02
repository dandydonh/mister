/* Version 3/5 Z-machine interpreter. All story addresses are byte addresses. */
#include "platform.h"
#include "storage.h"
#include "screen.h"
#include "gfx.h"
#include "unicode.h"
#include "fastcopy.h"
#include "ps2.h"
#define STACK_MAX 2048
#define FRAME_MAX 96
#define V5P (version>=5) /* V5, V6: header extension, custom alphabet, aread/EXT opcodes, stored read result */
#define SCR (version>=4) /* V4 and V5 share the windowed screen model, V4+ object/property/dictionary layout */
#define SAVE_MAGIC (SCR?0x36564d5aU:STORAGE_SAVE_MAGIC)
struct frame { uint32_t pc; uint16_t base; uint8_t result, pad; uint16_t locals[15]; };
struct machine {
  uint32_t pc, random;
  uint16_t sp, depth;
  uint16_t stack[STACK_MAX];
  struct frame frames[FRAME_MAX];
};
/* PERF: VM state lives in firmware block RAM (was SDRAM 0x30062000). The struct layout is the save format and is unchanged. */
static struct machine vm;
typedef char vm_region_fits[sizeof(struct machine)<=0x2000?1:-1];
/* Optional snapshot trailer keeps ordinary ZMV5 snapshots byte-compatible. */
struct output_streams {
  uint16_t table[16], length[16];
  uint8_t depth, screen;
  uint16_t reserved;
};
static struct output_streams streams;
/* V6 formatted stream 3 (output_stream 3 table width): lines of (count word, chars) ended by a zero word; per-level state not in the snapshot trailer */
static uint16_t fmt_chars[16],fmt_line[16],fmt_max[16];
static struct v6win *V6W(uint16_t w);
typedef char snapshot_fits_bank[(sizeof(struct machine)+sizeof(streams)+sizeof(struct screen_state)+V3_DYNAMIC_MAX+511)/512+1<=STORAGE_BANK_SECTORS?1:-1];
#ifdef HOST
uint8_t story_image[Z_STORY_MAX];static uint8_t dynamic_memory[65536];
#else
/* Pristine image retained for restart/verify; mutable image in a separate region. */
#define story_image ((volatile uint8_t *)0x30000000U)
#define dynamic_memory ((volatile uint8_t *)0x31000000U)
#endif
/* PERF: sector scratch in firmware block RAM (was SDRAM 0x30064000). */
static uint8_t sector_buf[512] __attribute__((aligned(4)));
static uint16_t dynamic_size, objects, globals, dictionary, abbreviations;
static int stopped, output_window, split_lines;
static unsigned version;
#define UNDO_LEVELS 8U   /* multi-level undo (not required by the spec; Praxix 'multiundo'): ring of snapshots, undo_size = how many are stored */
static unsigned undo_size,undo_head,undo_len[UNDO_LEVELS];
#ifdef HOST
static uint8_t undo_image[STORAGE_BANK_BYTES*UNDO_LEVELS];
#else
#define undo_image ((volatile uint8_t *)0x31010000U)
#endif
static void nl_interrupt(unsigned routine);
static uint32_t packed(unsigned p) { return (SCR?4U:2U)*p; }
static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ \n0123456789.,!?_#'\"/\\-:()";
static void ui_put(int c) { if(SCR)screen_put(c);else console_put(c); }
static void say(const char *s) { while (*s) ui_put(*s++); }
void fatal(const char *s) { console_story_flush();if(SCR)screen_flush();say("\nCORE ERROR: "); say(s); say("\n"); stopped=1;
#ifdef HOST
  extern void exit(int); exit(2);
#else
  for (;;) {}
#endif
}
static uint32_t story_size; /* PERF: cached storage_story_size() (set once in main) */
static uint8_t story(uint32_t a) {
  if(a >= story_size) { fatal("story address"); return 0; }
  return story_image[a];
}
static uint8_t rb(uint32_t a) { return a<dynamic_size ? dynamic_memory[a] : story(a); }
static uint16_t rw(uint32_t a) { return (rb(a)<<8)|rb(a+1); }
static void wb(uint32_t a,uint16_t v) {
  if(a>=dynamic_size)fatal("write outside dynamic memory");
  if(a==17)v&=~1; /* Transcript requests cannot enable an unavailable file backend. */
  dynamic_memory[a]=(uint8_t)v;
}
static void ww(uint32_t a,uint16_t v) { wb(a,v>>8);wb(a+1,v); }
/* V6 packed addresses: routines add 8*header[0x28], strings add 8*header[0x2A]. */
static uint32_t routine_off,string_off;
static uint32_t packed_r(unsigned p) { return packed(p)+routine_off; }
static uint32_t packed_s(unsigned p) { return packed(p)+string_off; }
static uint8_t fetch(void) { return rb(vm.pc++); }
static uint16_t fetchw(void) { uint16_t v=fetch();return (v<<8)|fetch(); }
static void push(uint16_t v) { if(vm.sp==STACK_MAX) fatal("stack overflow");vm.stack[vm.sp++]=v; }
static uint16_t pop(void) { if(vm.sp<=vm.frames[vm.depth].base) fatal("stack underflow");return vm.stack[--vm.sp]; }
static uint16_t variable(unsigned n,int indirect) {
  if(!n) { if(indirect) { if(vm.sp<=vm.frames[vm.depth].base) fatal("empty stack variable");return vm.stack[vm.sp-1]; } return pop(); }
  if(n<16) return vm.frames[vm.depth].locals[n-1];
  return rw(globals+2*(n-16));
}
static void setvar(unsigned n,uint16_t v,int indirect) {
  if(!n) { if(indirect) { if(vm.sp<=vm.frames[vm.depth].base) fatal("empty stack variable");vm.stack[vm.sp-1]=v; } else push(v); }
  else if(n<16) vm.frames[vm.depth].locals[n-1]=v;
  else ww(globals+2*(n-16),v);
}
static void store(uint16_t v) { setvar(fetch(),v,0); }
static unsigned timer_result;
static void ret(uint16_t v) {
  if(!vm.depth) { stopped=1;return; }
  struct frame *f=&vm.frames[vm.depth];
  vm.sp=f->base;vm.pc=f->pc;unsigned dest=f->result,discard=f->pad&128;if(f->pad&64){timer_result=v;discard=128;}vm.depth--;if(!discard)setvar(dest,v,0);
}
static void branch(int condition) {
  unsigned b=fetch();int offset=b&63;
  if(!(b&64)) {offset=(offset<<8)|fetch();if(offset&8192)offset-=16384;}
  if(!!condition == !!(b&128)) { if(offset<2 && offset>=0)ret(offset);else vm.pc+=offset-2; }
}
static uint32_t obj(unsigned n) {
  if(!n||(version<=3&&n>255))fatal("object number");
  uint32_t at=objects+(SCR?126U:62U)+(SCR?14U:9U)*(n-1);
  if(at+(SCR?14U:9U)>dynamic_size)fatal("object outside dynamic memory");return at;
}
static unsigned relation(unsigned n,unsigned field) { if(!n)return 0;uint32_t at=obj(n)+(SCR?6+2*field:4+field);return SCR?rw(at):rb(at); }
static void set_relation(unsigned n,unsigned field,unsigned value) { uint32_t at=obj(n)+(SCR?6+2*field:4+field);if(SCR)ww(at,value);else wb(at,value); }
static unsigned parent(unsigned n) { return relation(n,0); }
static unsigned sibling(unsigned n) { return relation(n,1); }
static unsigned child(unsigned n) { return relation(n,2); }
static void remove_obj(unsigned n) {
  unsigned p=parent(n);if(!p)return;
  unsigned c=child(p);
  if(c==n)set_relation(p,2,sibling(n));
  else { while(c&&sibling(c)!=n)c=sibling(c);if(!c)fatal("broken object tree");set_relation(c,1,sibling(n)); }
  set_relation(n,0,0);set_relation(n,1,0);
}
static uint32_t prop_table(unsigned n) { return rw(obj(n)+(SCR?12:7)); }
static uint32_t prop_start(unsigned n) { uint32_t a=prop_table(n);return a+1+2*rb(a); }
static unsigned prop_number(uint32_t p) { return rb(p)&(SCR?63:31); }
static unsigned prop_header(uint32_t p) { return SCR&&(rb(p)&128)?2:1; }
static unsigned prop_length(uint32_t p) { if(version<=3)return 1+(rb(p)>>5);if(rb(p)&128){unsigned n=rb(p+1)&63;return n?n:64;}return rb(p)&64?2:1; }
static uint32_t prop_next(uint32_t p) { return p+prop_header(p)+prop_length(p); }
static uint32_t prop_find(unsigned n,unsigned p) {
  uint32_t a=prop_start(n);while(rb(a)&&prop_number(a)>p)a=prop_next(a);
  return prop_number(a)==p?a:0;
}
static void reset_streams(void) {
  for(unsigned i=0;i<sizeof(streams);i++)((uint8_t*)&streams)[i]=0;
  streams.screen=1;
}
static const uint16_t default_unicode[]={
  0xe4,0xf6,0xfc,0xc4,0xd6,0xdc,0xdf,0xbb,0xab,0xeb,0xef,0xff,0xcb,0xcf,
  0xe1,0xe9,0xed,0xf3,0xfa,0xfd,0xc1,0xc9,0xcd,0xd3,0xda,0xdd,
  0xe0,0xe8,0xec,0xf2,0xf9,0xc0,0xc8,0xcc,0xd2,0xd9,
  0xe2,0xea,0xee,0xf4,0xfb,0xc2,0xca,0xce,0xd4,0xdb,
  0xe5,0xc5,0xf8,0xd8,0xe3,0xf1,0xf5,0xc3,0xd1,0xd5,
  0xe6,0xc6,0xe7,0xc7,0xfe,0xf0,0xde,0xd0,0xa3,0x153,0x152,0xa1,0xbf
};
/* Read the live story table: it may reside in mutable dynamic memory. */
static unsigned unicode_table(unsigned *count) {
  unsigned extension=V5P?rw(54):0,table=0;
  if(extension) {
    if(extension+2>storage_story_size())fatal("Unicode header extension");
    if(rw(extension)>=3) {
      if(extension+8>storage_story_size())fatal("Unicode header extension");
      table=rw(extension+6);
    }
  }
  *count=sizeof(default_unicode)/sizeof(default_unicode[0]);
  if(table) {
    if(table>=storage_story_size())fatal("Unicode table address");
    *count=rb(table);
    if(*count>97||table+1+2U**count>storage_story_size())fatal("Unicode table length");
  }
  return table;
}
static unsigned zscii_unicode(unsigned c) {
  if(c==13||c=='\n')return '\n';
  if(c==9||c==11)return ' ';
  if(c>=32&&c<=126)return c;
  if(c>=155&&c<=251) {
    unsigned count,table=unicode_table(&count),i=c-155;
    if(i<count){unsigned u=table?rw(table+1+2*i):default_unicode[i];return unicode_printable(u)?u:'?';}
  }
  return c>=127?'?':0;
}
static unsigned unicode_zscii(unsigned c) {
  if(c>=32&&c<=126)return c;
  if(c>0xffff||!unicode_printable(c))return 0;
  unsigned count,table=unicode_table(&count);
  for(unsigned i=0;i<count;i++)if(c==(table?rw(table+1+2*i):default_unicode[i]))return i+155;
  return 0;
}
/* ---- Story title: games do not tell us their file name, so take it from the opening banner. The title is the last
 * non-blank line printed before the first line containing a banner marker (Copyright, Release/Serial number, ...).
 * Capture runs from (re)start until the first input request; a title found earlier is kept if a restart shows none. ---- */
static char title[64],title_line[80],title_prev[64];
static unsigned title_len,title_prevlen,title_have,title_found,title_capturing;
static int has_text(const char *h,const char *n){for(;*h;h++){const char *a=h,*b=n;while(*a&&*b&&*a==*b){a++;b++;}if(!*b)return 1;}return 0;}
static void title_line_end(void){
  unsigned s=0,e=title_len;while(s<e&&title_line[s]==' ')s++;while(e>s&&title_line[e-1]==' ')e--;
  char t[80];unsigned n=e-s;
  for(unsigned i=0;i<n;i++)t[i]=title_line[s+i];
  t[n]=0;
  if(n&&!title_found){
    if(has_text(t,"Copyright")||has_text(t,"(c) ")||has_text(t,"nteractive fiction")||has_text(t,"nteractive Fiction")||has_text(t,"Serial number")||has_text(t,"Release ")){
      if(title_prevlen){for(unsigned i=0;i<=title_prevlen;i++)title[i]=title_prev[i];title_have=1;}
      title_found=1;
    } else if(n<sizeof title_prev){for(unsigned i=0;i<=n;i++)title_prev[i]=t[i];title_prevlen=n;}
    else title_prevlen=0; /* too long to be a title (story prose) */
  }
  title_len=0;
}
static void title_feed(unsigned c){
  if(!title_capturing)return;
  if(c=='\n'||c==13){title_line_end();return;}
  if(title_len<sizeof title_line-1)title_line[title_len++]=c<128?c:'?';
}
static void title_restart(void){title_capturing=1;title_found=0;title_len=0;title_prevlen=0;}
static void title_stop(void){if(title_capturing){title_line_end();title_capturing=0;}}
/* No banner marker (e.g. Madman opens straight into the story): name it from the header serial number if known, else
 * show "Release N / Serial S" so the bar is never just a generic placeholder. */
static const struct {char serial[7];const char *name;} known_titles[]={
  {"851218","Ballyhoo"},{"831005","Deadline"},{"860820","Enchanter"},{"830916","Infidel"},{"870506","The Lurking Horror"},{"250121","Mars 2049 AD"},{"871119","Hitchhiker's Guide"},{"871221","Beyond Zork"},{"870602","Bureaucracy"},{"870722","Nord and Bert"},{"870918","The Lurking Horror"},
  {"260719","Madman"},{"861022","Moonmist"},{"851003","Planetfall"},{"851108","Sorcerer"},{"860904","Spellbreaker"},
  {"821021","Starcross"},{"870430","Stationfall"},{"841005","Suspect"},{"840521","Suspended"},{"840924","The Witness"},
  {"840726","Zork I"},{"840904","Zork II"},{"840727","Zork III"}};
static const char *story_title(void){
  static char fb[40];
  unsigned k;
  for(unsigned t=0;t<sizeof known_titles/sizeof known_titles[0];t++){
    k=0;while(k<6&&story(18+k)==(unsigned)known_titles[t].serial[k])k++;
    if(k==6)return known_titles[t].name;
  }
  if(title_have)return title;
  const char *p="Release ";unsigned n=0;while(*p)fb[n++]=*p++;
  unsigned r=(story(2)<<8)|story(3);char d[6];unsigned m=0;do{d[m++]='0'+r%10;r/=10;}while(r);while(m)fb[n++]=d[--m];
  p=" / Serial ";while(*p)fb[n++]=*p++;
  for(k=0;k<6;k++){unsigned c=story(18+k);fb[n++]=(c>='0'&&c<='9')?c:'?';}
  fb[n]=0;return fb;
}
static void screen_unicode(unsigned c) {
  if(!streams.screen||!c)return;
  if(!output_window)title_feed(c);
  if(SCR)screen_unicode_put(c);
  else if(!output_window)console_story_put(c);
}
static void zout(int c) {
  if(!c)return; /* ZSCII null has no effect. */
  if(streams.depth&&fmt_chars[streams.depth-1]) {
    unsigned i=streams.depth-1;uint32_t la=fmt_line[i];unsigned cnt=rw(la);
    if(la+4U+cnt+2>=dynamic_size)fatal("memory stream outside dynamic memory");
    if(c=='\n'||c==13){if(cnt>fmt_max[i])fmt_max[i]=cnt;fmt_line[i]=la+2+cnt;ww(fmt_line[i],0);return;}
    if(cnt>=fmt_chars[i]) {
      unsigned s=cnt;while(s>0&&rb(la+2+s-1)!=' ')s--;
      if(s>1){ /* break at the last space (index s-1): the tail moves one byte up to make room for the new count word */
        unsigned keep=s-1,tail=cnt-s;uint32_t nl=la+2+keep;
        for(unsigned k=tail;k>0;k--)wb(nl+2+k-1,rb(la+2+s+k-1));
        ww(la,keep);ww(nl,tail);if(keep>fmt_max[i])fmt_max[i]=keep;la=nl;cnt=tail;
      } else {if(cnt>fmt_max[i])fmt_max[i]=cnt;la=la+2+cnt;ww(la,0);cnt=0;}
      fmt_line[i]=la;
    }
    wb(la+2+cnt,c);ww(la,cnt+1);
  } else if(streams.depth) {
    unsigned i=streams.depth-1;
    uint32_t at=(uint32_t)streams.table[i]+2+streams.length[i];
    if(at>=dynamic_size)fatal("memory stream outside dynamic memory");
    wb(at,c=='\n'?13:c);streams.length[i]++;
  } else if(SCR&&screen.pc_graphics&&(c==24||c==25||(c>=179&&c<=218))) {
    if(streams.screen)screen_put(c);
  } else screen_unicode(zscii_unicode(c));
}
static void unicode_out(unsigned c) {
  if(!unicode_printable(c)||c>0xffff)return;
  if(streams.depth){unsigned z=unicode_zscii(c);zout(z?z:'?');}
  else screen_unicode(c);
}
static void output_stream(int16_t number,unsigned table,unsigned operands,unsigned width) {
  /* Flush at the selection boundary, before changing the screen route. */
  console_story_flush();if(SCR)screen_flush();
  switch(number) {
    case 1:streams.screen=1;break;
    case -1:streams.screen=0;break;
    case 3:
      if(operands<2)fatal("memory stream requires table");
      if(streams.depth==16)fatal("memory stream nesting exceeds 16");
      if((uint32_t)table+2>dynamic_size)fatal("memory stream outside dynamic memory");
      fmt_chars[streams.depth]=0;
      if(version==6&&operands>2){int16_t wv=(int16_t)width;unsigned units;
        if(wv<0)units=-wv;else{const struct v6win *w=V6W(width);units=w->p[3]>w->p[6]+w->p[7]?w->p[3]-w->p[6]-w->p[7]:0;}
        fmt_chars[streams.depth]=units/16?units/16:1;fmt_line[streams.depth]=table;fmt_max[streams.depth]=0;ww(table,0);}
      streams.table[streams.depth]=table;streams.length[streams.depth++]=0;break;
    case -3:
      if(streams.depth){unsigned i=--streams.depth;
        if(fmt_chars[i]){uint32_t la=fmt_line[i];unsigned cnt=rw(la);if(cnt>fmt_max[i])fmt_max[i]=cnt;if(cnt)ww(la+2+cnt,0);ww(0x30,fmt_max[i]*16);fmt_chars[i]=0;}
        else ww(streams.table[i],streams.length[i]);}
      break;
    case 2:case 4:
      say("\nTranscript/command file output is unavailable.\n");
      /* A failed transcript selection must not claim success in Flags 2. */
      wb(17,rb(17)&~1);break;
    case -2:wb(17,rb(17)&~1);break;
    case -4:break;
    default:fatal("invalid output stream");
  }
}
static uint32_t ztext(uint32_t a,unsigned depth) {
  if(depth>8)fatal("abbreviation recursion");
  int shift=0,abbrev=0,escape=0,lock=0;unsigned high=0;   /* lock: V1/V2 shift-lock alphabet (Z-spec 3.2.2); V3+ has none, so lock stays 0 */
  for(;;) {
    unsigned w=rw(a);a+=2;
    for(int i=10;i>=0;i-=5) {
      unsigned z=(w>>i)&31;
      if(abbrev) { ztext(2U*rw(abbreviations+2*(32*(abbrev-1)+z)),depth+1);abbrev=0;shift=lock;continue; }
      if(escape) { if(escape==1){high=z;escape=2;}else{zout((high<<5)|z);escape=0;shift=lock;}continue; }
      if(z==0){zout(' ');shift=lock;}
      else if(version<3&&z<6) {
        if(z==1){if(version==1){zout('\n');shift=lock;}else abbrev=1;}   /* V1: newline; V2: the 32 abbreviations */
        else if(z<4)shift=(lock+z-1)%3;                                  /* single shift */
        else{lock=(lock+z-3)%3;shift=lock;}                               /* shift lock */
      }
      else if(z<4)abbrev=z;
      else if(z<6)shift=z-3;
      else if(shift==2&&z==6&&version!=1)escape=1;
      else { zout(V5P&&rw(52)?rb(rw(52)+shift*26+z-6):(version==1&&shift==2)?"0123456789.,!?_#'\"/\\<-:()"[z-6]:alphabet[shift*26+z-6]);shift=lock; }
    }
    if(w&0x8000)return a;
  }
}
static void number(int16_t n) {
  unsigned v=n<0 ? -(int)n : n;char b[6];unsigned len=0;
  if(n<0)zout('-');do{b[len++]='0'+v%10;v/=10;}while(v);while(len)zout(b[--len]);
}
static void encode_word(uint32_t a,unsigned len,uint8_t *encoded) {
  unsigned z[9],count=0,limit=SCR?9:6;
  if(version<3) {   /* V1/V2 (Z-spec 3.7.1): single shifts 2/3, or shift locks 4/5 when the next character is in the same alphabet */
    int lk=0;
    for(unsigned i=0;i<len&&count<limit;i++) {
      int c=rb(a+i);unsigned index=78;
      for(unsigned j=0;j<78;j++)if((version==1&&j>=52?"0123456789.,!?_#'\"/\\<-:()"[j-52]:alphabet[j])==c){index=j;break;}
      if(index<78) {
        int al=index/26;unsigned nxt=78;
        if(i+1<len){int nc=rb(a+i+1);for(unsigned j=0;j<78;j++)if((version==1&&j>=52?"0123456789.,!?_#'\"/\\<-:()"[j-52]:alphabet[j])==nc){nxt=j;break;}}
        if(al!=lk){unsigned d=(al-lk+3)%3;
          if(nxt<78&&(int)(nxt/26)==al){z[count++]=d==1?4:5;lk=al;}else z[count++]=d==1?2:3;}
        if(count<limit)z[count++]=index%26+6;
      } else if(version==2) {
        unsigned d=(2-lk+3)%3;if(d)z[count++]=d==1?2:3;
        if(count<limit)z[count++]=6;if(count<limit)z[count++]=c>>5;if(count<limit)z[count++]=c&31;
      }
    }
    while(count<limit)z[count++]=5;
    for(unsigned i=0;i<limit;i+=3){unsigned w=(z[i]<<10)|(z[i+1]<<5)|z[i+2];if(i+3==limit)w|=0x8000;encoded[2*i/3]=w>>8;encoded[2*i/3+1]=w;}
    return;
  }
  for(unsigned i=0;i<len&&count<limit;i++) {
    int c=rb(a+i);unsigned index=78;
    for(unsigned j=0;j<78;j++)if((V5P&&rw(52)?rb(rw(52)+j):alphabet[j])==c){index=j;break;}
    if(index<26)z[count++]=index+6;
    else if(index<78){z[count++]=index<52?4:5;if(count<limit)z[count++]=index%26+6;}
    else {z[count++]=5;if(count<limit)z[count++]=6;if(count<limit)z[count++]=c>>5;if(count<limit)z[count++]=c&31;}
  }
  while(count<limit)z[count++]=5;
  for(unsigned i=0;i<limit;i+=3){unsigned w=(z[i]<<10)|(z[i+1]<<5)|z[i+2];if(i+3==limit)w|=0x8000;encoded[2*i/3]=w>>8;encoded[2*i/3+1]=w;}
}
static int separator(int c,unsigned dict) { for(unsigned i=0;i<rb(dict);i++)if(rb(dict+1+i)==c)return 1;return 0; }
static void tokenize(unsigned text,unsigned parse,unsigned dict,int skip_unknown) {
  if(!parse)return;
  unsigned offset=V5P?2:1,a=text+offset,count=0,limit=rb(parse),end=V5P?a+rb(text+1):0;
  unsigned d=dict+1+rb(dict),entrylen=rb(d),start=d+3;int entries=(int16_t)rw(d+1),sorted=entries>=0;if(entries<0)entries=-entries;
  unsigned keylen=SCR?6:4;
  while((V5P?a<end:rb(a)!=0)&&count<limit) {
    if(rb(a)==' '){a++;continue;}
    unsigned word=a;int sep=separator(rb(a++),dict);
    if(!sep)while((V5P?a<end:rb(a)!=0)&&rb(a)!=' '&&!separator(rb(a),dict))a++;
    unsigned len=a-word;uint8_t key[6];encode_word(word,len,key);
    int lo=0,hi=entries-1;unsigned found=0;
    while(lo<=hi){int mid=sorted?(lo+hi)/2:lo;unsigned at=start+mid*entrylen;int cmp=0;
      for(unsigned k=0;k<keylen;k++){cmp=(int)key[k]-rb(at+k);if(cmp)break;}
      if(!cmp){found=at;break;}if(!sorted||cmp>0)lo=mid+1;else hi=mid-1;
    }
    unsigned p=parse+2+4*count++;if(!skip_unknown||found){ww(p,found);wb(p+2,len);wb(p+3,word-text);}
  }
  wb(parse+1,count);
}
/* V4/V5: the game owns every row except the reserved top one, which carries the story title (as the V3 bar does). */
static void title_bar(void){
  for(unsigned i=0;i<80;i++)status_put(i,' ');
  const char *s=story_title();unsigned i=0;while(*s&&i<76)status_put(i++,*s++);
}
static void status(void) {
  console_story_flush();if(SCR)screen_flush();
  /* V3 status is separate from the scrolling transcript. */
  for(unsigned i=0;i<80;i++)status_put(i,' ');
  const char *s=story_title();unsigned i=0;
  while(*s&&i<50)status_put(i++,*s++);
  char right[32];unsigned length=0;
  if(rb(1)&2) {
    s="Time: ";while(*s)right[length++]=*s++;
    unsigned hour=rw(globals+2)%24,minute=rw(globals+4)%60;
    right[length++]='0'+hour/10;right[length++]='0'+hour%10;right[length++]=':';
    right[length++]='0'+minute/10;right[length++]='0'+minute%10;
  } else {
  s="Score: ";while(*s)right[length++]=*s++;
  for(unsigned g=0;g<2;g++) {
    int n=(int16_t)rw(globals+2+2*g);char b[8];unsigned k=0,v=n<0?-n:n;
    if(n<0)right[length++]='-';do{b[k++]='0'+v%10;v/=10;}while(v);
    while(k)right[length++]=b[--k];if(!g){s="   Moves: ";while(*s)right[length++]=*s++;}
  }
  }
  unsigned right_start=80-length;
  for(i=0;i<length;i++)status_put(right_start+i,right[i]);
  status_flush(right_start);
}
static char last_command[256];
static unsigned last_length;
static void input_echo(int c) {
  if(streams.screen&&!streams.depth){
    unsigned u=c==8?8:zscii_unicode((uint8_t)c);
    if(SCR)screen_unicode_put(u);else console_put(u);
  }
}
static void clear_story_input(void) {
  if(streams.screen&&!streams.depth){if(SCR)screen_edit_clear();else console_edit_clear();}
}
/* Decode complete UTF-8 input events without leaking malformed continuations
 * into ZSCII buffers. Preserve a following ASCII key/Enter on resynchronizing. */
static int unicode_key(void) {
  static unsigned pending,value,remaining,length;
  for(;;) {
    unsigned c=pending?pending-1:(unsigned)console_event_get();pending=0;
    /* PS/2 key completion does not disturb an incomplete UART character. */
    if(key_is_unicode(c))return c-KEY_UNICODE_BASE;
    if(c>=0x110000)return c;
    if(remaining) {
      if(c<0x80||c>0xbf){remaining=0;pending=c+1;continue;}
      value=(value<<6)|(c&63);if(--remaining)continue;
      if((length==1&&value<0x80)||(length==2&&value<0x800)||(length==3&&value<0x10000)||
          value>0x10ffff||(value>=0xd800&&value<=0xdfff))continue;
      return value;
    }
    if(c<128)return c;
    if(c>=0xc2&&c<=0xdf){value=c&31;remaining=length=1;}
    else if(c>=0xe0&&c<=0xef){value=c&15;remaining=length=2;}
    else if(c>=0xf0&&c<=0xf4){value=c&7;remaining=length=3;}
  }
}
static void erase_input(unsigned len) {
  while(len--){ui_put(8);ui_put(' ');ui_put(8);}
}
static void execute(void);
static void call(uint16_t *args,unsigned count,int discard);
/* Single call site of execute(): keeps it inlined here (firmware RAM is tight). */
static unsigned snd_routine,snd_seen,snd_test_once;static void snd_poll(void);
__attribute__((noinline)) static void run_until(int depth) { while(!stopped&&(depth<0||(int)vm.depth>depth)){execute();if(snd_routine)snd_poll();} }
/* Run a story timer routine to completion (nested); returns its result. */
__attribute__((noinline)) static unsigned run_timer(unsigned routine) {
  unsigned depth=vm.depth;uint16_t args[1]={routine};
  call(args,1,1);if(vm.depth==depth)return 0;
  vm.frames[vm.depth].pad|=64;timer_result=0;
  run_until(depth);
  screen_flush();return timer_result;
}
/* ---- mouse (V6): clicks arrive as KEY_CLICK; terminate read/read_char with 254 when valid ---- */
static int mouse_win=-1,mouse_req;
static void mouse_units(unsigned px,unsigned py,unsigned *ux,unsigned *uy){*ux=px+1;*uy=(py*25)/22+1;}
/* Frotz validate_click(): inside the mouse window (or the screen); sets header extension words 1 (x) and 2 (y), window-relative, 1-based. */
static int click_accept(void){
  unsigned px,py,ux,uy;platform_mouse_click(&px,&py);mouse_units(px,py,&ux,&uy);
  if(ux>1280)ux=1280;if(uy>800)uy=800;
  if(mouse_win>=0){
    const struct v6win *w=&v6w[mouse_win];
    if(uy<w->p[0]||uy>=(unsigned)w->p[0]+w->p[2]||ux<w->p[1]||ux>=(unsigned)w->p[1]+w->p[3])return 0;
    ux=ux-w->p[1]+1;uy=uy-w->p[0]+1;
  }
  unsigned ext=rw(54);
  if(ext&&ext+6<=storage_story_size()&&rw(ext)>=2){ww(ext+2,ux);ww(ext+4,uy);}
  return 1;
}
/* A click ends input only if the story's terminating-characters table (header 0x2E) lists 254 (or 255 = any). */
static int term_has(unsigned code){
  unsigned t=rw(46);if(!t)return 0;
  for(unsigned i=0;t+i<storage_story_size()&&i<64;i++){unsigned c=rb(t+i);if(!c)break;if(c==code||c==255)return 1;}
  return 0;
}
static int click_terminates(void){return term_has(254);}
/* Character code for an accepted click: 254 single; 253 for a second left click within 500 ms and 24 px of the previous one when the story lists 253
   (otherwise it is just another single click). A right click is a single click (read_mouse reports the right button bit). */
static int click_code(void){
  static uint32_t last_ms;static unsigned lx,ly;static int have;
  unsigned x,y;platform_mouse_click(&x,&y);uint32_t now=platform_ms();
  if(platform_mouse_click_button()!=1){have=0;return 254;}
  int dbl=have&&(now-last_ms)<500&&(x>lx?x-lx:lx-x)<=24&&(y>ly?y-ly:ly-y)<=24;
  if(dbl&&term_has(253)){have=0;return 253;}
  have=1;last_ms=now;lx=x;ly=y;return 254;
}
/* ---- V6 menus: make_menu (EXT 27) defines menus 3..6; F10 or a right click opens them, a choice is delivered as key code 252 and
 * read_mouse's menu word = (menu number << 8) | item number. Drawn over the top text rows, which are restored afterwards. ---- */
#define MENUS 4
#define MENU_ITEMS 8
#define MENU_LEN 24
#define MENU_ITEM_BASE 1
struct gmenu { uint8_t used,count;char title[MENU_LEN+1];char item[MENU_ITEMS][MENU_LEN+1]; };
static struct gmenu gm[MENUS];static unsigned menu_word;static uint32_t menu_save[80*(MENU_ITEMS+1)];
static unsigned menus_in_use(void){unsigned n=0;for(unsigned i=0;i<MENUS;i++)n+=gm[i].used;return n;}
static void menu_text(unsigned addr,char *dst){unsigned n=rb(addr),i;if(n>MENU_LEN)n=MENU_LEN;for(i=0;i<n;i++){unsigned c=rb(addr+1+i);dst[i]=(c>=32&&c<127)?c:'?';}dst[i]=0;}
static unsigned slen(const char *s){unsigned n=0;while(s[n])n++;return n;}
static int make_menu(unsigned num,unsigned tbl){
  if(num<3||num>=3+MENUS)return 0;
  struct gmenu *m=&gm[num-3];
  if(!tbl){m->used=0;return 1;}
  unsigned cnt=rw(tbl);if(cnt<1||cnt>MENU_ITEMS+1)return 0;
  menu_text(rw(tbl+2),m->title);
  for(unsigned i=1;i<cnt;i++)menu_text(rw(tbl+2+2*i),m->item[i-1]);
  m->count=cnt-1;m->used=1;return 1;
}
static void menu_put(unsigned r,unsigned c,const char *s,unsigned inv){for(;*s&&c<80;s++,c++)display_cell(r,c,*s,inv);}
static int menu_open(void) {
  unsigned order[MENUS],nm=0,cur=0,sel=0,tcol[MENUS],dc=0,dw=0;int result=0;
  for(unsigned i=0;i<MENUS;i++)if(gm[i].used)order[nm++]=i;
  if(!nm)return 0;
  screen_flush();console_key_deadline(0,0);   /* the game's input timer is paused while the menu is open */
  display_save(0,MENU_ITEMS+1,menu_save);
  for(;;) {
    display_restore(0,MENU_ITEMS+1,menu_save);
    for(unsigned c=0;c<80;c++)display_cell(0,c,' ',1);
    unsigned col=1;
    for(unsigned k=0;k<nm;k++){tcol[k]=col;menu_put(0,col,gm[order[k]].title,k==cur?0:1);col+=slen(gm[order[k]].title)+2;}
    const struct gmenu *m=&gm[order[cur]];
    dw=0;for(unsigned i=0;i<m->count;i++){unsigned l=slen(m->item[i]);if(l>dw)dw=l;}
    dw+=4;dc=tcol[cur]>0?tcol[cur]-1:0;if(dc+dw>80)dc=80-dw;
    for(unsigned i=0;i<m->count;i++){
      for(unsigned c=dc;c<dc+dw;c++)display_cell(i+1,c,' ',i==sel?0:1);
      if(i==sel)display_cell(i+1,dc+1,'>',0);
      menu_put(i+1,dc+2,m->item[i],i==sel?0:1);
    }
    int k=unicode_key();
    while(k==KEY_TIMEOUT)k=unicode_key();
    if(k==KEY_UP){sel=sel?sel-1:m->count-1;}
    else if(k==KEY_DOWN){sel=sel+1<m->count?sel+1:0;}
    else if(k==KEY_LEFT){cur=cur?cur-1:nm-1;sel=0;}
    else if(k==KEY_RIGHT){cur=cur+1<nm?cur+1:0;sel=0;}
    else if(k==13||k=='\n'){menu_word=((order[cur]+3)<<8)|(sel+MENU_ITEM_BASE);result=1;break;}
    else if(k==KEY_MENU||k==8||k==27)break;
    else if(k==KEY_CLICK){
      unsigned x,y;platform_mouse_click(&x,&y);unsigned col2=x/16,row=y/22;
      if(platform_mouse_click_button()!=1)break;
      if(row>=1&&row<=m->count&&col2>=dc&&col2<dc+dw){menu_word=((order[cur]+3)<<8)|(row-1+MENU_ITEM_BASE);result=1;break;}
      int hit=-1;for(unsigned t=0;t<nm;t++)if(row==0&&col2+1>=tcol[t]&&col2<tcol[t]+slen(gm[order[t]].title)+1)hit=t;
      if(hit>=0){cur=hit;sel=0;continue;}
      break;
    }
  }
  display_restore(0,MENU_ITEMS+1,menu_save);
  v6_select();
  return result;
}
/* the keys that open the menu: F10, or the right button while menus exist */
static int menu_trigger(int key){return version==6&&menus_in_use()&&(key==KEY_MENU||(key==KEY_CLICK&&platform_mouse_click_button()==2));}
/* ---- sound: RTL audio block at I/O 72..88 (square beeper + PCM from SDRAM) ---- */
#ifndef AREG
#define AREG(n) (*(volatile uint32_t *)(0x20000000U+(n)))
#else
extern uint32_t host_areg[64];   /* host build: audio registers are plain memory */
#endif
static unsigned snd_inc(unsigned hz){return hz*85U+(hz*8993U)/10000U;}   /* hz*2^32/50e6 */
static void snd_stop(void){AREG(72)=2;snd_routine=0;}
static void snd_poll(void){
  unsigned f=(AREG(72)>>8)&255;
  if(f!=snd_seen){snd_seen=f;unsigned r=snd_routine;snd_routine=0;run_timer(r);}
}
static void snd_effect(unsigned num,unsigned eff,unsigned vol,unsigned routine,unsigned n){
  if(n==0||num==1||num==2){ /* bleeps */
    AREG(72)=2;AREG(76)=snd_inc(num==2?400:1000);AREG(84)=200;AREG(88)=1;AREG(72)=1|(8<<8);snd_routine=0;return;}
  if(eff==3){if(AREG(72)&1)snd_stop();return;}
  if(eff!=2)return;
  unsigned reps=V5P?vol>>8:1;vol&=255;if(vol==0||vol>8)vol=8;if(!reps)reps=1;if(reps==255)reps=0;
  if(!V5P){int lp=storage_sound_loops(num);if(lp>=0)reps=lp;}
  if(snd_test_once)reps=1;   /* V3/V4: repeats come from the Blorb Loop chunk (0 = forever) */
  uint32_t addr,frames,rate;unsigned bits;
  snd_stop();
  if(!storage_sound(num,&addr,&frames,&rate,&bits))return;
  if(rate>48000)rate=48000;
  AREG(76)=snd_inc(rate);AREG(80)=addr;AREG(84)=frames;AREG(88)=reps;
  snd_seen=(AREG(72)>>8)&255;snd_routine=V5P?routine:0;
  AREG(72)=1|((bits==16?2U:1U)<<2)|(vol<<8);
}
/* Ctrl+Shift+S (ps2.c): audition the Blorb sounds 3..18 one at a time (once each, no game involved); Ctrl+Shift+X stops. */
static unsigned snd_test_n=2;
void snd_test_next(void){
  for(unsigned t=0;t<17;t++){
    snd_test_n=snd_test_n>=18?3:snd_test_n+1;
    uint32_t a,f,r;unsigned b;
    if(storage_sound(snd_test_n,&a,&f,&r,&b)){snd_test_once=1;snd_effect(snd_test_n,2,8,0,2);snd_test_once=0;return;}
  }
}
void snd_test_stop(void){snd_stop();}
static int read_line(unsigned text,unsigned parse,unsigned time,unsigned routine) {
  unsigned interval=routine?time*100:0;int aborted=0,click_done=0;
  console_input_begin();title_stop();if(version==3)status();else if(display_bar)title_bar();unsigned len=0,max=rb(text),escape=0,draft_length=0,recalled=0;
  unsigned offset=V5P?2:1;
  if(V5P){max++;len=rb(text+1);if(len>=max)fatal("input preload length");}
  char draft[256];
  if(version<=3&&max>120)max=120;
  unsigned initial_cells=0;
  for(unsigned i=0;i<len;i++)initial_cells+=unicode_columns(zscii_unicode(rb(text+offset+i)));
  if(SCR)screen_edit_begin(initial_cells);else console_edit_begin(initial_cells);
  while(1) {
    if(interval)console_key_deadline(1,platform_ms()+interval);else console_key_deadline(0,0);
    int c=unicode_key();
    if(c==KEY_TIMEOUT){
      console_key_deadline(0,0);screen_flush();
      unsigned r0=screen.row[screen.window],c0=screen.col[screen.window];
      if(run_timer(routine)){aborted=1;break;}
      if(screen.row[screen.window]!=r0||screen.col[screen.window]!=c0){ /* routine printed: redraw the input line */
        screen_edit_begin(0);for(unsigned i=0;i<len;i++)input_echo(rb(text+offset+i));
      }
      continue;
    }
    // Decode terminal CSI and SS3 keys, consuming unsupported sequences whole.
    if(escape==1){escape=(c=='['||c=='O')?2:0;continue;}
    if(escape==2){
      if(c>=0x40&&c<=0x7e){escape=0;if(c=='A')c=KEY_UP;else if(c=='B')c=KEY_DOWN;else continue;}
      else {if(c<0x20||c>0x3f)escape=0;continue;}
    }
    if(c==27){escape=1;continue;}
    if(c==KEY_UP||c==KEY_DOWN){
      if(c==KEY_UP){
        if(recalled||!last_length)continue;
        draft_length=len;for(unsigned i=0;i<len;i++)draft[i]=rb(text+offset+i);
      }else if(!recalled)continue;
      clear_story_input();
      const char *source=c==KEY_UP?last_command:draft;
      len=c==KEY_UP?last_length:draft_length;
      if(len>=max)len=max?max-1:0;
      for(unsigned i=0;i<len;i++){wb(text+offset+i,(uint8_t)source[i]);input_echo((uint8_t)source[i]);}
      recalled=c==KEY_UP;continue;
    }
    if(menu_trigger(c)){if(menu_open()&&term_has(252)){click_done=252;break;}continue;}
    if(c==KEY_LEFT||c==KEY_RIGHT||c==KEY_MENU)continue;
    if(c==KEY_CLICK){if(version==6&&click_terminates()&&click_accept()){click_done=click_code();break;}continue;}
    if(c=='\r'||c=='\n')break;
    if(c==8||c==127){if(len){len--;clear_story_input();for(unsigned i=0;i<len;i++)input_echo(rb(text+offset+i));}continue;}
    unsigned z=unicode_zscii(unicode_lower(c));if(!z)z=unicode_zscii(c);
    if(z&&len+1<max&&(len||unicode_columns(c))){wb(text+offset+len++,z);input_echo(z);}
  }
  console_key_deadline(0,0);
  if(click_done){screen_edit_end();wb(text+1,len);return click_done;}
  if(aborted){screen_edit_end();wb(text+1,len);return 0;}
  if(len){last_length=len;for(unsigned i=0;i<len;i++)last_command[i]=rb(text+offset+i);}
  if(SCR)screen_edit_end();else console_edit_end();
  input_echo('\n');if(V5P)wb(text+1,len);else wb(text+offset+len,0);tokenize(text,parse,dictionary,0);
  return 13;
}
static uint32_t get32(const uint8_t *p) { return p[0]|(p[1]<<8)|(p[2]<<16)|((uint32_t)p[3]<<24); }
static void put32(uint8_t *p,uint32_t n) { for(unsigned i=0;i<4;i++)p[i]=n>>(8*i); }
static unsigned snapshot_base_size(void) { return sizeof(vm)+dynamic_size; }
static unsigned snapshot_size(void) { return snapshot_base_size()+(SCR?sizeof(streams)+sizeof(screen):((streams.depth||!streams.screen)?sizeof(streams):0)); }
/* Snapshot layout (unchanged): vm | dynamic memory | streams | screen (V5). */
static void snapshot_read(unsigned off,uint8_t *dst,unsigned n) {
  unsigned base=snapshot_base_size();
  while(n) {
    unsigned k;const volatile uint8_t *src;
    if(off<sizeof(vm)){k=sizeof(vm)-off;src=(const uint8_t*)&vm+off;}
    else if(off<base){k=base-off;src=dynamic_memory+(off-sizeof(vm));}
    else if(SCR&&off>=base+sizeof(streams)){k=n;src=(const uint8_t*)&screen+(off-base-sizeof(streams));}
    else {k=SCR?base+sizeof(streams)-off:n;src=(const uint8_t*)&streams+(off-base);}
    if(k>n)k=n;
    copy_out(dst,src,k);dst+=k;off+=k;n-=k;
  }
}
static void snapshot_write(unsigned off,const uint8_t *src,unsigned n) {
  unsigned base=snapshot_base_size();
  while(n) {
    unsigned k;volatile uint8_t *dst;
    if(off<sizeof(vm)){k=sizeof(vm)-off;dst=(uint8_t*)&vm+off;}
    else if(off<base){k=base-off;dst=dynamic_memory+(off-sizeof(vm));}
    else if(SCR&&off>=base+sizeof(streams)){k=n;dst=(uint8_t*)&screen+(off-base-sizeof(streams));}
    else {k=SCR?base+sizeof(streams)-off:n;dst=(uint8_t*)&streams+(off-base);}
    if(k>n)k=n;
    copy_in(dst,src,k);src+=k;off+=k;n-=k;
  }
}
static int save_header(unsigned bank,uint32_t *generation,uint32_t *hash) {
  if(!storage_read(STORAGE_SAVE_A+bank,0,sector_buf))return 0;
  unsigned size=get32(sector_buf+8);
  if(get32(sector_buf)!=SAVE_MAGIC||(SCR?size!=snapshot_base_size()+sizeof(streams)+sizeof(screen):(size!=snapshot_base_size()&&size!=snapshot_base_size()+sizeof(streams))))return 0;
  for(unsigned i=0;i<STORAGE_ID_BYTES;i++)if(sector_buf[16+i]!=storage_story_id()[i])return 0;
  *generation=get32(sector_buf+4);*hash=get32(sector_buf+12);return 1;
}
/* Slot menus live outside the VM/parser state and command history. */
static int menu_line(char *text,unsigned capacity) {
  unsigned len=0,escape=0,overflow=0;
  for(;;) {
    int c=console_get();
    if(escape){if(escape==1&&(c=='['||c=='O'))escape=2;else if(c>=0x40&&c<=0x7e)escape=0;continue;}
    if(c==27){escape=1;continue;}
    if(c=='\r'||c=='\n'){ui_put('\n');text[len]=0;return !overflow;}
    if(c==8||c==127){if(overflow)overflow--;else if(len){len--;erase_input(1);}continue;}
    if(c>=32&&c<127){if(len+1<capacity&&!overflow){text[len++]=(char)c;ui_put(c);}else overflow++;}
  }
}
static void menu_number(unsigned n) { if(n>=10)menu_number(n/10);ui_put('0'+n%10); }
static int choose_save_slot_inner(int saving) {
  unsigned count=storage_game_slots();if(!count)return 0;
  if(count==1)return storage_select_save(0); /* Existing cards keep their flow. */
  console_story_flush();if(SCR)screen_flush();say(saving?"\nSave slots for ":"\nRestore slots for ");
  const char *name=story_title();
  while(*name){unsigned c=unicode_utf8(&name);if(SCR)screen_name_put(c);else console_put(c);}
  say(":\n");
  unsigned occupied=0;
  for(unsigned slot=0;slot<count;slot++) {
    if(!storage_select_save(slot))return 0;
    uint32_t generation,hash;int used=save_header(0,&generation,&hash)|save_header(1,&generation,&hash);
    if(used)occupied|=1U<<slot;
    menu_number(slot+1);say(used?". Saved\n":". Empty\n");
  }
  for(;;) {
    say("Slot number [Enter=1, 0=cancel]: ");char line[16];
    if(!menu_line(line,sizeof(line))){say("Invalid slot number.\n");continue;}
    if((line[0]=='0'||line[0]=='q'||line[0]=='Q')&&!line[1]){say("Cancelled.\n");return 0;}
    unsigned slot=0,valid=1;
    for(unsigned i=0;line[i];i++){if(line[i]<'0'||line[i]>'9'){valid=0;break;}slot=slot*10+line[i]-'0';if(slot>count){valid=0;break;}}
    if(!line[0])slot=1;
    if(!valid||!slot||slot>count){say("Invalid slot number.\n");continue;}
    slot--;
    if(!saving&&!(occupied&(1U<<slot))){say("Slot is empty. Choose a saved slot or cancel.\n");continue;}
    if(saving&&(occupied&(1U<<slot))) {
      say("Overwrite slot ");menu_number(slot+1);say("? [y/N]: ");
      int valid_line=menu_line(line,sizeof(line));
      if(!valid_line||!((line[0]=='y'||line[0]=='Y')&&!line[1])){say("Overwrite cancelled.\n");continue;}
    }
    return storage_select_save(slot);
  }
}
static int choose_save_slot(int saving) {
  if(version!=5||storage_game_slots()==1)return choose_save_slot_inner(saving);
  unsigned old_window=screen.window;screen_flush();screen.window=0;
  int result=choose_save_slot_inner(saving);screen_flush();screen.window=old_window;
  display_move(screen.row[old_window],screen.col[old_window]);return result;
}
static int save_game(void) {
  console_story_flush();if(SCR)screen_flush();
  if(!choose_save_slot(1))return 0;
  uint32_t gen[2]={0,0},h;int ok[2];for(unsigned i=0;i<2;i++)ok[i]=save_header(i,&gen[i],&h);
  unsigned newest=ok[1]&&(!ok[0]||(int32_t)(gen[1]-gen[0])>0);unsigned target=(ok[0]||ok[1])?newest^1:0;
  uint32_t hash=2166136261U;unsigned size=snapshot_size();
  for(unsigned offset=0;offset<size;offset+=512) {
    unsigned n=size-offset;if(n>512)n=512;
    snapshot_read(offset,sector_buf,n);for(unsigned j=n;j<512;j++)sector_buf[j]=0;
    hash=hash_bytes(hash,sector_buf,n);
    if(!storage_write(target,1+offset/512,sector_buf))return 0;
  }
  for(unsigned i=0;i<512;i++)sector_buf[i]=0;
  put32(sector_buf,SAVE_MAGIC);put32(sector_buf+4,gen[newest]+1);put32(sector_buf+8,size);
  put32(sector_buf+12,hash);
  for(unsigned i=0;i<STORAGE_ID_BYTES;i++)sector_buf[16+i]=storage_story_id()[i];
  return storage_write(target,0,sector_buf);
}
static int restore_game(void) {
  console_story_flush();if(SCR)screen_flush();
  if(!choose_save_slot(0))return 0;
  uint32_t gen[2]={0,0},hash[2];int ok[2];for(unsigned i=0;i<2;i++)ok[i]=save_header(i,&gen[i],&hash[i]);
  unsigned newest=ok[1]&&(!ok[0]||(int32_t)(gen[1]-gen[0])>0);
  for(unsigned pass=0;pass<2;pass++) {
    unsigned bank=newest^pass;if(!ok[bank])continue;
    uint32_t sum=2166136261U;
    /* Check entire snapshot before changing the live VM. */
    if(!storage_read(STORAGE_SAVE_A+bank,0,sector_buf))continue;
    unsigned size=get32(sector_buf+8);
    int valid=1;for(unsigned off=0;off<size;off+=512){if(!storage_read(STORAGE_SAVE_A+bank,1+off/512,sector_buf)){valid=0;break;}
      unsigned n=size-off;if(n>512)n=512;sum=hash_bytes(sum,sector_buf,n);}
    if(!valid||sum!=hash[bank])continue;
    reset_streams();
    for(unsigned off=0;off<size;off+=512){if(!storage_read(STORAGE_SAVE_A+bank,1+off/512,sector_buf))fatal("restore SD read");
      {unsigned n=size-off;if(n>512)n=512;snapshot_write(off,sector_buf,n);}}
    if(streams.depth>16||streams.screen>1)fatal("invalid saved output streams");
    dynamic_memory[17]&=~1;
    undo_size=0;output_window=0;if(SCR){if(screen.window>1||screen.split>31||screen.row[0]>31||screen.row[1]>31||screen.col[0]>80||screen.col[1]>80)fatal("invalid saved screen");display_move(screen.row[screen.window],screen.col[screen.window]);}return 1;
  }
  return 0;
}
static void restart(void) {
  for(unsigned i=0;i<sizeof(vm);i++)((uint8_t*)&vm)[i]=0;
  dynamic_size=0;dynamic_size=(story(14)<<8)|story(15);
  version=story(0);if(dynamic_size<64||(version<1||version>6))fatal("incompatible story memory");
  {unsigned i=0;for(;i+4<=dynamic_size;i+=4)*(volatile uint32_t*)(dynamic_memory+i)=*(volatile const uint32_t*)(story_image+i);for(;i<dynamic_size;i++)dynamic_memory[i]=story(i);}
  objects=rw(10);globals=rw(12);dictionary=rw(8);abbreviations=rw(24);vm.pc=rw(6);vm.random=0x12345678;
  routine_off=version==6?8U*rw(40):0;string_off=version==6?8U*rw(42):0;
  if(version==6){vm.pc=packed_r(rw(6))+1;} /* start = packed main routine: skip its locals count (locals start at 0, a return from main stops) */
  dynamic_memory[1]=SCR?0xb0:(dynamic_memory[1]&~0x70); /* + sound effects available */ /* status available, split unavailable, variable pitch unavailable */
  dynamic_memory[17]&=~1; /* No transcript file backend. */
  reset_streams();snd_stop();
  {unsigned wm=version==6&&(rb(16)&1);for(unsigned i=0;i<MENUS;i++)gm[i].used=0;menu_word=0;ps2_menu_enable(wm);}   /* a story that wants menus is told it runs on a Macintosh (interpreter 3), as its menu code expects */
  if(SCR){wb(30,(version==6&&(rb(16)&1))?3:6);wb(31,'A');wb(32,32-((SCR&&version!=6)?1:0));wb(33,80);if(V5P){ww(34,version==6?1280:80);ww(36,version==6?800:31);wb(38,version==6?25:1);wb(39,version==6?16:1);wb(44,2);wb(45,9);ww(50,0x0101);mouse_req=version==6&&(rb(17)&0x20)!=0;mouse_win=-1;platform_mouse_enable(mouse_req);wb(17,(rb(17)&~(mouse_req?0x48:0x68))|16|(version==6&&storage_pictures()?8:0));}}
  title_restart();output_window=0;split_lines=0;stopped=0;undo_size=0;display_bar=(SCR&&version!=6)?1:0;if(SCR){screen_reset();if(display_bar)title_bar();if(version==6){v6_nl_hook=nl_interrupt;v6_reset();}
  if(version==6)gfx_init();screen.pc_graphics=story(2)==0&&story(3)==57&&story(18)=='8'&&story(19)=='7'&&story(20)=='1'&&story(21)=='2'&&story(22)=='2'&&story(23)=='1'&&story(28)==0xc5&&story(29)==0xad;}
}
static uint16_t operand(unsigned type) { if(type==0)return fetchw();unsigned b=fetch();return type==2?variable(b,0):b; }
static void call(uint16_t *args,unsigned count,int discard) {
  unsigned dest=discard?0:fetch(),x=args[0];if(!x){if(!discard)setvar(dest,0,0);return;}
  if(vm.depth+1==FRAME_MAX)fatal("call depth");struct frame *f=&vm.frames[++vm.depth];
  f->pc=vm.pc;f->base=vm.sp;f->result=dest;f->pad=(discard?128:0)|(count-1);vm.pc=packed_r(x);
  unsigned locals=fetch();if(locals>15)fatal("local count");
  for(unsigned i=0;i<15;i++)f->locals[i]=i<locals&&version<5?fetchw():0;
  for(unsigned i=1;i<count&&i<=locals;i++)f->locals[i-1]=args[i];
}
static void nl_interrupt(unsigned routine) { run_timer(routine); }
/* ---- V6 windows: property table (Frotz numbering) lives in screen.c with the window drawing code. ---- */
static struct v6win *V6W(uint16_t w) { if(w==0xFFFD)w=v6cur;if(w>7){fatal("invalid V6 window");w=0;}return &v6w[w]; }
static void bad_op(unsigned group,unsigned op);
static void execute(void) {
  uint16_t a[8]={0};unsigned n=0,op=fetch(),group;
  if(op==190&&V5P){group=4;op=fetch();unsigned types=fetch();for(int i=6;i>=0;i-=2){unsigned t=(types>>i)&3;if(t==3)break;a[n++]=operand(t);}}
  else if(op<128){group=2;a[n++]=operand(op&64?2:1);a[n++]=operand(op&32?2:1);op&=31;}
  else if(op<176){group=1;a[n++]=operand((op>>4)&3);op&=15;}
  else if(op<192){group=0;op&=15;}
  else {group=op<224?2:3;op&=31;unsigned types=fetch(),second=255;if(group==3&&(op==12||op==26))second=fetch();unsigned all=(types<<8)|second;for(int i=14;i>=0;i-=2){unsigned t=(all>>i)&3;if(t==3)break;a[n++]=operand(t);}}
  uint16_t x=a[0],y=a[1];int16_t sx=x,sy=y;uint32_t p;unsigned v;
  if(group==0)switch(op) {
    case 0:ret(1);break;case 1:ret(0);break;
    case 2:vm.pc=ztext(vm.pc,0);break;case 3:vm.pc=ztext(vm.pc,0);zout('\n');ret(1);break;
    case 4:break;case 5:if(version==4){v=save_game();store(v);}else branch(save_game());break;case 6:if(version==4){if(restore_game())store(2);else store(0);}else if(restore_game())branch(1);else branch(0);break;
    case 7:restart();break;case 8:ret(pop());break;case 9:if(V5P)store(vm.depth);else pop();break;case 10:stopped=1;break;
    case 11:zout('\n');break;case 12:if(version==3)status();break;
    case 13:{unsigned sum=0;for(unsigned i=64;i<(rw(26)?(version==6?8U*rw(26):packed(rw(26))):storage_story_size());i++)sum+=story(i);branch((uint16_t)sum==rw(28));break;}
    case 15:branch(1);break;default:bad_op(0,op);
  }
  else if(group==1)switch(op) {
    case 0:branch(!x);break;case 1:v=sibling(x);store(v);branch(v);break;case 2:v=child(x);store(v);branch(v);break;
    case 3:store(parent(x));break;case 4:store(!x?0:version<=3?1+(rb(x-1)>>5):(rb(x-1)&128)?((rb(x-1)&63)?rb(x-1)&63:64):((rb(x-1)&64)?2:1));break;
    case 5:setvar(x,variable(x,1)+1,1);break;case 6:setvar(x,variable(x,1)-1,1);break;
    case 7:ztext(x,0);break;case 8:call(a,n,0);break;case 9:if(x)remove_obj(x);break;case 10:if(x&&rb(prop_table(x)))ztext(prop_table(x)+1,0);break;
    case 11:ret(x);break;case 12:vm.pc+=sx-2;break;case 13:ztext(packed_s(x),0);break;
    case 14:store(variable(x,1));break;case 15:if(V5P)call(a,n,1);else store(~x);break;default:bad_op(1,op);
  }
  else if(group==2)switch(op) {
    case 1:v=0;for(unsigned i=1;i<n;i++)v|=x==a[i];branch(v);break;
    case 2:branch(sx<sy);break;case 3:branch(sx>sy);break;
    case 4:v=variable(x,1)-1;setvar(x,v,1);branch((int16_t)v<sy);break;
    case 5:v=variable(x,1)+1;setvar(x,v,1);branch((int16_t)v>sy);break;
    case 6:branch(parent(x)==y);break;case 7:branch((x&y)==y);break;case 8:store(x|y);break;case 9:store(x&y);break;
    case 10:branch(x&&(rb(obj(x)+y/8)&(128>>(y&7))));break;   /* object 0 is tolerated everywhere below (returns 0 / does nothing), as the Infocom interpreters and Frotz do */
    case 11:if(x){p=obj(x)+y/8;wb(p,rb(p)|(128>>(y&7)));}break;case 12:if(x){p=obj(x)+y/8;wb(p,rb(p)&~(128>>(y&7)));}break;
    case 13:setvar(x,y,1);break;case 14:if(x&&y){remove_obj(x);set_relation(x,0,y);set_relation(x,1,child(y));set_relation(y,2,x);}break;
    case 15:store(rw((uint16_t)(x+2*sy)));break;case 16:store(rb((uint16_t)(x+sy)));break;   /* array index is signed, address wraps at 16 bits (Praxix) */
    case 17:if(!x){store(0);break;}p=prop_find(x,y);store(p?(prop_length(p)==1?rb(p+prop_header(p)):rw(p+prop_header(p))):rw(objects+2*(y-1)));break;
    case 18:p=x?prop_find(x,y):0;store(p?p+prop_header(p):0);break;
    case 19:if(!x){store(0);break;}p=y?prop_find(x,y):0;if(y&&!p)fatal("next property missing");p=y?prop_next(p):prop_start(x);store(prop_number(p));break;
    case 20:store(x+y);break;case 21:store(x-y);break;case 22:store(sx*sy);break;
    case 23:if(!y)fatal("division by zero");store(sx/sy);break;case 24:if(!y)fatal("division by zero");store(sx%sy);break;
    case 25:call(a,n,0);break;case 26:call(a,n,1);break;case 27:if(SCR)screen_flush();break;
    case 28:if(y>vm.depth)fatal("invalid catch frame");vm.depth=y;ret(x);break;
    default:bad_op(2,op);
  }
  else if(group==3)switch(op) {
    case 0:case 12:call(a,n,0);break;
    case 1:ww((uint16_t)(x+2*sy),a[2]);break;case 2:wb((uint16_t)(x+sy),a[2]);break;
    case 3:if(!x)break;p=prop_find(x,y);if(!p)fatal("put missing property");if(prop_length(p)==1)wb(p+prop_header(p),a[2]);else ww(p+prop_header(p),a[2]);break;
    case 4:v=read_line(x,y,n>2?a[2]:0,n>3?a[3]:0);if(V5P)store(v);break;case 5:zout(x);break;case 6:number(sx);break;
    case 7:if(sx<=0){vm.random=sx?-(int)sx:0x12345678;store(0);}else{vm.random^=vm.random<<13;vm.random^=vm.random>>17;vm.random^=vm.random<<5;store(vm.random%x+1);}break;
    case 8:push(x);break;case 9:if(version==6){if(n){unsigned size=rw(x)+1;ww(x,size);v=rw(x+2U*size);}else v=pop();store(v);}else setvar(x,pop(),1);break;
    case 10:console_story_flush();if(SCR)screen_flush();split_lines=x;if(SCR&&version!=6)screen_split(x);break;case 11:{unsigned sw=x;if(version==6){if(x!=0xFFFD)v6cur=x>7?0:x;console_story_flush();screen_flush();output_window=0;v6_select();break;}console_story_flush();if(SCR)screen_flush();output_window=sw&&split_lines;if(SCR)screen_window(sw);break;}
    case 19:output_stream(sx,y,n,n>2?a[2]:0);break;
    case 13:screen_erase(sx);break;case 14:if(x==1)screen_erase_line();break;case 15:if(version==6){if(sx<0)break;v6_cursor(n>2?a[2]:8,x,y);}else screen_cursor(x,y);break; /* V6: y -1/-2 = cursor off/on (ignored); positions clamp to the 80x32 grid */
    case 16:screen_flush();if(version==6){const struct v6win *w=V6W(0xFFFD);ww(x,w->p[4]);ww(x+2,w->p[5]);}else{ww(x,screen.row[screen.window]+1);ww(x+2,screen.col[screen.window]+1);}break;
    case 17:screen_style(x);break;case 18:screen_flush();screen.buffer=x!=0;break;case 20:break;
    case 21:snd_effect(n?x:0,n>1?y:2,n>2?a[2]:8,n>3?a[3]:0,n);break;
    case 22:{
      unsigned iv=n>2?a[1]*100:0,rt=n>2?a[2]:0;if(!rt)iv=0;
      for(;;) {
        if(iv)console_key_deadline(1,platform_ms()+iv);
        unsigned key=unicode_key();
        if(key==KEY_TIMEOUT){console_key_deadline(0,0);if(run_timer(rt)){v=0;break;}continue;}
        if(menu_trigger(key)){if(menu_open()){v=252;break;}continue;}
        if(key==KEY_LEFT||key==KEY_RIGHT||key==KEY_MENU)continue;
        if(key==KEY_CLICK){if(version==6&&click_accept()){v=click_code();break;}continue;}
        if(key==27){unsigned c=unicode_key();v=27;if(c=='['||c=='O'){do{c=unicode_key();}while(c>=0x30&&c<0x40);v=c=='A'?129:c=='B'?130:c=='D'?131:c=='C'?132:27;}break;}
        if(key==10||key==13){v=13;break;}
        if(key==8||key==127){v=8;break;}
        if(key==KEY_UP||key==KEY_DOWN){v=key==KEY_UP?129:130;break;}
        v=unicode_zscii(key);if(v)break;
      }
      console_key_deadline(0,0);store(v);break;}
    case 23:{unsigned form=n>3?a[3]:0x82;v=0;for(unsigned i=0;i<a[2];i++){p=y+i*(form&127);if((form&128?rw(p):rb(p))==x){v=p;break;}}store(v);branch(v);break;}
    case 24:store(~x);break;case 25:case 26:call(a,n,1);break;
    case 27:tokenize(x,y,n>2&&a[2]?a[2]:dictionary,n>3?a[3]:0);break;
    case 28:{uint8_t key[6];encode_word(x+a[2],y,key);for(unsigned i=0;i<6;i++)wb(a[3]+i,key[i]);break;}
    case 29:{int size=(int16_t)a[2];unsigned len=size<0?-size:size;if(!y){for(unsigned i=0;i<len;i++)wb(x+i,0);}else if(size>=0&&y>x){while(len){len--;wb(y+len,rb(x+len));}}else for(unsigned i=0;i<len;i++)wb(y+i,rb(x+i));break;}
    case 30:{unsigned height=n>2?a[2]:1,skip=n>3?a[3]:0;screen_flush();unsigned start_col=screen_col_get();for(unsigned r=0;r<height;r++){if(r){zout('\n');screen_flush();screen_col_set(start_col);}for(unsigned c=0;c<y;c++)zout(rb(x+r*(y+skip)+c));}break;}
    case 31:branch((vm.frames[vm.depth].pad&63)>=x);break;
    default:bad_op(3,op);
  }
  else switch(op) {
    case 0:if(n){store(0);break;}v=save_game();store(v);break;
    case 1:if(n){store(0);break;}if(restore_game())store(2);else store(0);break;
    case 2:store(sy>=0?(y<16?x<<y:0):(sy>-16?x>>-sy:0));break;
    case 3:store(sy>=0?(y<16?x<<y:0):(sy>-16?sx>>-sy:(sx<0?65535:0)));break;
    case 4:screen_flush();if(version==6){struct v6win *w=V6W(0xFFFD);v=w->p[12];if(!x)store(v);else if(x==1||x==3||x==4){w->p[12]=x;store(v);}else store(0);break;}   /* V6: font is a window property; font 3 = character graphics */
      v=screen.font;if(x==1||x==4){screen.font=x;store(v);}else store(x?0:v);break;
    case 9:{unsigned slot=undo_head,len=snapshot_size();undo_head=(undo_head+1)%UNDO_LEVELS;if(undo_size<UNDO_LEVELS)undo_size++;undo_len[slot]=len;
      for(unsigned i=0;i<len;i+=512){unsigned k=len-i;if(k>512)k=512;snapshot_read(i,sector_buf,k);copy_in(undo_image+(uint32_t)slot*STORAGE_BANK_BYTES+i,sector_buf,k);}store(1);break;}
    case 10:{if(!undo_size){store(0);break;}unsigned slot=(undo_head+UNDO_LEVELS-1)%UNDO_LEVELS,len=undo_len[slot];undo_head=slot;undo_size--;
      for(unsigned i=0;i<len;i+=512){unsigned k=len-i;if(k>512)k=512;copy_out(sector_buf,undo_image+(uint32_t)slot*STORAGE_BANK_BYTES+i,k);snapshot_write(i,sector_buf,k);}
      /* snapshot_write restored the machine; the undo stack itself is firmware state, kept (minus the level just used) */
      store(2);display_move(screen.row[screen.window],screen.col[screen.window]);break;}
    case 11:unicode_out(x);break;case 12:store(unicode_printable(x)?1|(unicode_zscii(x)?2:0):0);break;
    case 5:case 7:{ /* draw_picture / erase_picture: y,x are window-relative cells (0 = cursor position) */
      const struct v6win *w=V6W(0xFFFD);unsigned py=n>1?y:0,px=n>2?a[2]:0;
      if(!py)py=w->p[4];if(!px)px=w->p[5];
      if(op==5){gfx_draw(x,w->p[0]-1+py,w->p[1]-1+px,v6cur,(w->p[14]&2)!=0);{unsigned pw,ph;if(storage_picture_size(x,&pw,&ph))v6_cover(w->p[0]-1+py,w->p[1]-1+px,ph*4,pw*4);}}else gfx_erase_picture(x,w->p[0]-1+py,w->p[1]-1+px);
      break;}
    case 20:v6_scroll(x,sy>=0?(sy+12)/25:-((-sy+12)/25));break; /* scroll_window: units -> whole text rows */
    case 6:{ /* picture_data: sizes in character cells (the 320x200 picture screen maps onto the 80x32 grid) */
      unsigned pw,ph;
      if(!x){unsigned c=storage_pictures();if(c){ww(y,c);ww(y+2,0);}branch(c!=0);}
      else if(storage_picture_size(x,&pw,&ph)){{unsigned hc=ph*4,wc=pw*4; /* V6 units: 4 per native pixel */ ww(y,hc?hc:1);ww(y+2,wc?wc:1);
}branch(1);}
      else branch(0);
      break;}
    case 8:{struct v6win *w=V6W(n>2?a[2]:0xFFFD);screen_flush();w->p[6]=x;w->p[7]=y;if(w->p[5]<=x||w->p[5]>(unsigned)(w->p[3]-y)){w->p[5]=x+1;if(w==&v6w[v6cur])v6_cursor(v6cur,w->p[4],w->p[5]);}break;} /* set_margins (cursor protected as in Frotz) */
    case 16:{struct v6win *w=V6W(x);w->p[0]=y;w->p[1]=a[2];break;} /* move_window */
    case 17:{struct v6win *w=V6W(x);w->p[2]=y;w->p[3]=a[2];break;} /* window_size */
    case 18:{struct v6win *w=V6W(x);unsigned f=y,m=n>2?a[2]:0;w->p[14]=m==0?f:m==1?(w->p[14]|f):m==2?(w->p[14]&~f):(w->p[14]^f);break;} /* window_style */
    case 19:{struct v6win *w=V6W(x);store(y<18?w->p[y]:0);
break;} /* get_wind_prop */
    case 25:{struct v6win *w=V6W(x);if(y<18)w->p[y]=a[2];break;} /* put_wind_prop */
    case 21:if(n>1){unsigned size=rw(y)+x;ww(y,size);}else{if(vm.sp<x)fatal("stack underflow");vm.sp-=x;}break; /* pop_stack */
    case 24:{unsigned size=rw(y);if(size){ww(y+2U*size,x);ww(y,size-1);}branch(size!=0);break;} /* push_stack */
    case 22:{unsigned px,py,b,ux,uy;platform_mouse_pos(&px,&py,&b);mouse_units(px,py,&ux,&uy);ww(x,uy);ww(x+2,ux);ww(x+4,b);ww(x+6,menu_word);break;} /* read_mouse: y, x, buttons, menu word */
    case 23:mouse_win=(x==0xFFFF)?-1:(int)(V6W(x)-v6w);break; /* mouse_window */
    case 28:break; /* picture_table */
    case 27:branch(make_menu(x,y));break; /* make_menu number table */
    case 13:{ /* set_true_colour fg bg: 15-bit colours (or -1 current / -2 default); no colour display, only recorded in the V6 window properties */
      if(version==6){struct v6win *w=V6W(0xFFFD);if(x<0x8000)w->p[16]=x;if(y<0x8000)w->p[17]=y;}
      break;}
    case 29:{ /* buffer_screen mode -> previous mode (V6): -1 only queries */
      screen_flush();store(screen.buffer?1:0);if(x!=0xFFFF)screen.buffer=x!=0;break;}
    case 26:{ /* print_form: table of (length word, ZSCII chars) lines ended by a zero length; each line starts at the column of the first */
      uint32_t ta=x;unsigned col=SCR?screen_col_get():0,first=1;
      for(;;){unsigned cnt=rw(ta);ta+=2;if(!cnt)break;
        if(!first){zout('\n');if(SCR){screen_flush();screen_col_set(col);}}
        while(cnt--)zout(rb(ta++));
        first=0;}
      break;}
    default:bad_op(4,op);
  }
}
static void say_num(unsigned v){char b[12],o[12];int n=0,i;do{b[n++]='0'+v%10;v/=10;}while(v);for(i=0;i<n;i++)o[i]=b[n-1-i];o[n]=0;say(o);}
static void bad_op(unsigned group,unsigned op){
  static const char *g[]={"0OP","1OP","2OP","VAR","EXT"};
  console_story_flush();if(SCR)screen_flush();say("\nCORE ERROR: unknown ");say(g[group]);say(" opcode ");say_num(op);say(" at pc ");say_num(vm.pc);say("\n");stopped=1;
}
static void say_hex2(unsigned v){char o[4];o[0]="0123456789abcdef"[(v>>4)&15];o[1]="0123456789abcdef"[v&15];o[2]=' ';o[3]=0;say(o);}
int main(void) {
  platform_init();say("Z-machine for MiSTer\n\n");
  while(!platform_story_length()){}
  if(!storage_init()){
    say("Story check failed. Length ");say_num(platform_story_length());say(" bytes, first bytes in SDRAM:\n");
    for(unsigned i=0;i<16;i++)say_hex2(*(volatile uint8_t*)(0x30100000U+i));
    say("\n");
    fatal("story must be Z-machine V3, V4 or V5 (V6 not supported yet)");
  }
  story_size=storage_story_size();
  restart();run_until(-1);console_story_flush();if(SCR)screen_flush();say("\nGame stopped. Press reset to play again.\n");return 0;
}
