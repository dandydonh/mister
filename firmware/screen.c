#include "screen.h"
#include "unicode.h"
#include "gfx.h"
struct screen_state screen;
static unsigned edit_column,edit_lines,edit_initial;
static unsigned editing;
struct v6win v6w[8];
unsigned v6cur;
static unsigned screen_v6;
static struct v6win *CW(void) { return &v6w[v6cur]; }
/* V6 units: 1 unit = 1/4 of a native picture pixel; a text cell is UW x UH = 16 x 25 units, the screen is 1280 x 800 units (80 x 32 cells).
 * The header reports these units, so games lay out windows, margins and pictures in them exactly as on a pixel display. */
#define UW 16U
#define UH 25U
static unsigned v6_usable(const struct v6win *w) { return w->p[3]>w->p[6]+w->p[7]?w->p[3]-w->p[6]-w->p[7]:1; }
static unsigned line_cells(void) { return screen_v6?v6_usable(CW())/UW:CONSOLE_COLUMNS; }
/* text row = nearest to the unit y (1-based absolute), column = rounded up so text never starts under something to its left */
static unsigned cell_row(unsigned y) { unsigned r=(y-1+UH/2)/UH;return r>31?31:r; }
static unsigned cell_col(unsigned x) { unsigned c=(x-1+UW-1)/UW;return c>79?79:c; }
static unsigned cursor_row(const struct v6win *w) { return cell_row(w->p[0]+w->p[4]-1); }
static unsigned cursor_col(const struct v6win *w) { return cell_col(w->p[1]+w->p[5]-1); }
/* cells covered by a window rectangle (floor start, inclusive end) */
static void win_cells(const struct v6win *w,unsigned *top,unsigned *left,unsigned *rows,unsigned *cols) {
  unsigned t=(w->p[0]-1)/UH,l=(w->p[1]-1)/UW,b=(w->p[0]-1+w->p[2]-1)/UH,r=(w->p[1]-1+w->p[3]-1)/UW;
  if(b>31)b=31;if(r>79)r=79;if(t>b)t=b;if(l>r)l=r;
  *top=t;*left=l;*rows=b-t+1;*cols=r-l+1;
}
static void v6_sync(unsigned move) {
  const struct v6win *w=CW();unsigned r=cursor_row(w),c=cursor_col(w);
  screen.window=0;screen.row[0]=r;screen.col[0]=c;if(move)display_move(r,c);
}
/* All windows start as the full screen; window 0 is the buffered, scrolling, wrapping main text window. */
void v6_reset(void) {
  for(unsigned i=0;i<8;i++){struct v6win *w=&v6w[i];for(unsigned k=0;k<18;k++)w->p[k]=0;
    w->wrap=1;w->p[0]=w->p[1]=1;w->p[2]=800;w->p[3]=1280;w->p[4]=w->p[5]=1;w->p[11]=0x0209;w->p[12]=1;w->p[13]=(UH<<8)|UW;w->p[14]=i?0:15;}
  v6cur=0;screen_v6=1;v6_sync(1);
}
void v6_select(void) { screen_flush();v6_sync(1); }
void v6_cursor(unsigned window,unsigned row,unsigned col) {
  screen_flush();struct v6win *w=window>7?CW():&v6w[window];
  if(!row)row=w->p[4];if(!col)col=w->p[5];
  if(col<=w->p[6]||col>(unsigned)(w->p[3]-w->p[7]))col=w->p[6]+1;
  w->p[4]=row;w->p[5]=col;w->wrap=col;if(w==CW())v6_sync(1);
}
/* After a window is erased: text in cells not fully inside any window the game has positioned (title-screen text that ran under the border pictures) is stale. */
void v6_trim_outside(void) {
  unsigned minc=80,maxc=0,defined=0;
  for(unsigned i=0;i<7;i++){const struct v6win *w=&v6w[i];
    if((w->p[1]==1&&w->p[3]==1280)||w->p[3]<2*UW||w->p[2]<UH)continue;
    unsigned l=(w->p[1]-1+UW-1)/UW,e=(w->p[1]-1+w->p[3])/UW;   /* first cell fully inside, end (exclusive) of the last fully inside */
    if(e<=l)continue;defined=1;if(l<minc)minc=l;if(e-1>maxc)maxc=e-1;}
  if(!defined)return;
  if(minc>0)display_clear_rect(0,0,32,minc);
  if(maxc<79){display_pull_in(maxc);display_clear_rect(0,maxc+1,32,79-maxc);}
}
void v6_cover(unsigned y,unsigned x,unsigned hu,unsigned wu) {
  unsigned c0=(x-1+UW-1)/UW,c1=(x-1+wu)/UW,r0=(y-1+UH-1)/UH,r1=(y-1+hu)/UH;
  if(c1>80)c1=80;if(r1>32)r1=32;if(c0>=c1||r0>=r1)return;
  display_clear_rect(r0,c0,r1-r0,c1-c0);
}
/* scroll a window by whole text rows (>0 up) */
void v6_scroll(unsigned window,int rows) {
  screen_flush();if(window>7)return;const struct v6win *w=&v6w[window];
  unsigned t,l,r,c;win_cells(w,&t,&l,&r,&c);
  display_scroll_rect(t,l,r,c,rows);gfx_scroll(window,w->p[0],w->p[1],w->p[2],w->p[3],rows*(int)UH);v6_sync(1);
}
unsigned screen_col_get(void) { return screen_v6?CW()->p[5]-1:screen.col[screen.window]; }
void screen_col_set(unsigned col) { if(screen_v6){CW()->p[5]=col+1;v6_sync(0);}else screen.col[screen.window]=col; }
void (*v6_nl_hook)(unsigned routine);
static unsigned nl_pending,nl_busy;
static void v6_newline(struct v6win *w) {
  w->p[5]=w->p[6]+1;
  /* Countdown moves toward zero from either side (Zork Zero arms it with -1 = 'next newline'); the routine fires when it reaches 0. */
  if(w->p[9]){if(w->p[9]&0x8000)w->p[9]++;else w->p[9]--;if(!w->p[9]&&w->p[8])nl_pending=w->p[8];}
  /* as Frotz: if another line does not fit, scroll the window (or wrap to the top when scrolling is off) */
  if(w->p[4]+2*UH-1>w->p[2]) {
    if(w->p[14]&2) {
      unsigned t,l,r,c;win_cells(w,&t,&l,&r,&c);
      display_scroll_rect(t,l,r,c,1);gfx_scroll(v6cur,w->p[0],w->p[1],w->p[2],w->p[3],(int)UH);
      w->p[15]++;
    } else w->p[4]=1;
  } else w->p[4]+=UH;
  /* [MORE]: as Frotz, count every line (not only scrolls) of the main scrolling window since the last input/erase, so a long opening
   * page pauses before its first lines scroll off the top. The prompt sits at the window's left edge. */
  if(v6cur==0&&!editing&&(w->p[14]&2)){unsigned t,l,r,c;win_cells(w,&t,&l,&r,&c);v6_sync(1);console_more_column((w->p[1]-1+UW-1)/UW);console_page(t);}
}
/* Font 3 (Infocom's character-graphics font, Z-spec 16.1) drawn with Unicode box-drawing / block / arrow glyphs from the glyph cache. Entries are for
 * ASCII 33..126; 0 = leave the character alone. 97..122 are the Anglian runes a..z. */
static const uint16_t font3_tab[94]={
 0x2190,0x2192,0x2571,0x2572,0x0020,0x2500,0x2500,0x2502,0x2502,0x2534,0x252C,0x251C,0x2524,0x2514,0x250C,0x2510,   /* 33..48 */
 0x2518,0x2514,0x250C,0x2510,0x2518,0x2588,0x2580,0x2584,0x258C,0x2590,0x2584,0x2580,0x258C,0x2590,0x259D,0x2597,   /* 49..64 */
 0x2596,0x2598,0x259D,0x2597,0x2596,0x2598,0x00B7,0x00B7,0x00B7,0x00B7,0x2594,0x2581,0x258F,0x2595,0x2550,0x258F,   /* 65..80 */
 0x258E,0x258D,0x258C,0x258B,0x258A,0x2589,0x2588,0x2502,0x2502,0x2573,0x253C,0x2191,0x2193,0x2191,0x25A1,0,       /* 81..96 */
 0x16AA,0x16D2,0x16C7,0x16DE,0x16D6,0x16A0,0x16B7,0x16BB,0x16C1,0x16C4,0x16E3,0x16DA,0x16D7,0x16BE,0x16A9,0x16C8,0x16B3,0x16B1,0x16CB,0x16CF,0x16A2,0x16E0,0x16B9,0x16C9,0x16A3,0x16DF,   /* 97..122: Anglian runes a..z (Z-spec 16.1 Remarks; boot3.rom carries U+16A0.. from FreeMono) */
 0x2592,0x2593,0x2592,0x2593                                                                                  /* 123..126 */
};
/* does a glyph of 'width' cells at the cursor overflow the window? by units, and by whole cells (units can allow one more than the rounded-up cell grid) */
static int v6_over(const struct v6win *w,unsigned width) {
  if(w->p[5]+UW*width-1>(unsigned)(w->p[3]-w->p[7]))return 1;
  unsigned lastc=w->p[3]>=2*UW?(w->p[1]-1+w->p[3]-w->p[7])/UW:0;
  return lastc&&(w->p[14]&1)&&cursor_col(w)+width>lastc;
}
static void v6_glyph(int c,unsigned width) {
  struct v6win *w=CW();
  if(c==8){if(w->p[5]>w->p[6]+1)w->p[5]-=UW;if(w->p[5]<w->p[6]+1)w->p[5]=w->p[6]+1;v6_sync(1);return;}
  if(c==13)c='\n';
  if(c=='\n'||v6_over(w,width)) {
    int nl=c=='\n'||(w->p[14]&1);
    if(nl){edit_lines++;v6_newline(w);
      if(c=='\n')w->wrap=w->p[5];else if(w->wrap>w->p[5]&&w->wrap<=(unsigned)(w->p[3]-w->p[7]))w->p[5]=w->wrap;   /* wrapped line returns to where the line was positioned */
      v6_sync(1);
      if(nl_pending&&v6_nl_hook&&!nl_busy){unsigned r=nl_pending;nl_pending=0;nl_busy=1;v6_nl_hook(r);nl_busy=0;v6_sync(1);}
      if(c=='\n'||(c==' '&&!editing))return;}
  }
  if(w->p[4]>=1&&w->p[4]+UH-1<=w->p[2]&&w->p[5]>=1&&w->p[5]<=w->p[3]){unsigned col=cursor_col(w);
    /* text positioned past the window's right edge (Shogun right-aligns its status numbers at the edge) lands in the last cell that fits, not over the border */
    if(w->p[3]>=2*UW){unsigned last=(w->p[1]-1+w->p[3]-w->p[7])/UW;if(last&&col>=last)col=last-1;}
    int g=c;if(w->p[12]==3&&c>32&&c<127&&font3_tab[c-33])g=font3_tab[c-33];
    display_cell(cursor_row(w),col,g,screen.style&1);}
  w->p[5]+=UW*width;v6_sync(0);
}
void screen_reset(void) {
  editing=0;screen_v6=0;
  for(unsigned i=0;i<sizeof(screen);i++)((uint8_t*)&screen)[i]=0;
  screen.font=1;screen.buffer=1;
  display_clear(0,32);display_move(0,0);
}
void screen_split(unsigned lines) {
  if(screen_v6)return;
  screen_flush();if(lines>GAME_ROWS-1)lines=GAME_ROWS-1;screen.split=lines;
  if(screen.row[0]<lines)screen.row[0]=lines;
  if(screen.row[1]>=lines)screen.row[1]=0;
}
void screen_window(unsigned window) {
  screen_flush();if(window>1)fatal("invalid window");screen.window=window;
  if(window)screen.row[1]=screen.col[1]=0;
  display_move(screen.row[window],screen.col[window]);
}
void screen_cursor(unsigned row,unsigned col) {
  if(screen_v6){v6_cursor(8,row,col);return;}
  if(!screen.window)return;
  screen_flush();if(!row||!col||col>CONSOLE_COLUMNS||row>GAME_ROWS)fatal("invalid cursor");
  unsigned w=screen.window;
  if(w&&row>screen.split)screen_split(row);
  screen.row[w]=row-1;screen.col[w]=col-1;display_move(row-1,col-1);
}
static void screen_glyph(int c,unsigned width) {
  if(screen_v6){v6_glyph(c,width);return;}
  unsigned w=screen.window,r=screen.row[w],col=screen.col[w];
  if(c==8){if(col)col--;else if(!w&&r>screen.split){r--;col=CONSOLE_COLUMNS-1;}screen.row[w]=r;screen.col[w]=col;display_move(r,col);return;}
  if(c==13)c='\n';
  if(c=='\n'||col+width>CONSOLE_COLUMNS) {
    edit_lines++;
    col=0;r++;
    if(w){if(r>=screen.split)r=0;}
    else if(r==GAME_ROWS){display_scroll(screen.split);r=GAME_ROWS-1;}
    display_move(r,col);
    if(!w&&!editing)console_page(screen.split);
    /* A space that only wraps is dropped (as Frotz does), so wrapped lines never start with a stray space. Typed input keeps it
     * (the edit-cell bookkeeping counts every typed character). */
    if(c=='\n'||(c==' '&&!editing)){screen.row[w]=r;screen.col[w]=col;return;}
  }
  if(!w||screen.split)display_cell(r,col,c,screen.style&1);
  screen.row[w]=r;screen.col[w]=col+width;
}
static void screen_char(int c) {
  if(c==13)c='\n';
  if(screen.pc_graphics){if(c>=179&&c<=218)c=c==179?'|':c==186?'#':c==196?'-':c==205?'=':'+';else if(c==24)c='^';else if(c==25)c='v';}
  if(c!='\n'&&c!=8&&(c<32||c>126)){if(c==9||c==11)c=' ';else if(c>=155)c='?';else return;}
  screen_glyph(c,1);
}
void screen_name_put(unsigned c) {
  screen_flush();screen_glyph(c,unicode_columns(c));
}
void screen_flush(void) {
  unsigned len=screen.word_length;if(!len)return;
  if(len>sizeof(screen.word))fatal("invalid screen word length");
  char word[81];for(unsigned i=0;i<len;i++)word[i]=screen.word[i];word[len]=0;
  screen.word_length=0;
  unsigned width=0;const char *p=word;
  while(*p)width+=unicode_columns(unicode_utf8(&p));
  if(screen_v6){const struct v6win *w=CW();if((w->p[14]&1)&&w->p[5]>w->p[6]+1&&v6_over(w,width))screen_char('\n');}
  else if(screen.col[0]&&screen.col[0]+width>CONSOLE_COLUMNS)screen_char('\n');
  p=word;while(*p){unsigned c=unicode_utf8(&p);screen_glyph(c,unicode_columns(c));}
}
void screen_unicode_put(unsigned c) {
  if(c==13)c='\n';
  if(c==9||c==11)c=' ';
  if(c!='\n'&&c!=8&&!unicode_printable(c))return;
  if(screen.buffer&&!screen.window&&c>32&&(!screen_v6||(CW()->p[14]&8))){
    uint8_t bytes[4];unsigned count=unicode_encode(c,bytes);
    if(screen.word_length+count>sizeof(screen.word))screen_flush();
    for(unsigned i=0;i<count;i++)screen.word[screen.word_length++]=bytes[i];
    return;
  }
  screen_flush();screen_glyph(c,c=='\n'||c==8?1:unicode_columns(c));
}
void screen_put(int c) {
  if(screen.pc_graphics){if(c>=179&&c<=218)c=c==179?'|':c==186?'#':c==196?'-':c==205?'=':'+';else if(c==24)c='^';else if(c==25)c='v';}
  if(c>=155)c='?';
  screen_unicode_put(c);
}
void screen_edit_begin(unsigned initial_cells) {
  screen_flush();
  edit_column=screen.col[screen.window];edit_lines=0;edit_initial=initial_cells;
  editing=1;
}
void screen_edit_end(void){screen_flush();editing=0;}
void screen_edit_clear(void) {
  screen_flush();unsigned cells=edit_initial+edit_lines*line_cells()+screen.col[screen.window]-edit_column;
  while(cells--){screen_glyph(8,1);screen_glyph(' ',1);screen_glyph(8,1);}
  screen_edit_begin(0);
}
void screen_erase(int window) {
  screen_flush();
  if(screen_v6&&window==-3)window=(int)v6cur;   /* V6: window -3 = the current window (as Frotz winarg0) */
  if(screen_v6) {
    if(window==-1||window==-2){console_page_reset();display_clear(0,32);gfx_clear_all();if(window==-1)for(unsigned i=0;i<8;i++)v6w[i].p[4]=v6w[i].p[5]=1;}
    else if(window>=0&&window<=7){struct v6win *w=&v6w[window];unsigned t,l,r,c;win_cells(w,&t,&l,&r,&c);display_clear_rect(t,l,r,c);gfx_clear_units(w->p[0],w->p[1],w->p[2],w->p[3],window);w->p[4]=1;w->p[5]=w->p[6]+1;w->wrap=w->p[5];w->p[15]=0;if(window==0)console_page_reset();if(window<7)v6_trim_outside();}
    else fatal("invalid erase window");
    if(window==-1)CW()->p[4]=CW()->p[5]=1;
    v6_sync(1);return;
  }
  if(window==-1){screen_split(0);screen.window=0;display_clear(0,32);screen.row[0]=0;screen.col[0]=0;}
  else if(window==-2)display_clear(0,32);
  else if(window==0){display_clear(screen.split,32);screen.row[0]=screen.split;screen.col[0]=0;}
  else if(window==1){display_clear(0,screen.split);screen.row[1]=screen.col[1]=0;}
  else fatal("invalid erase window");
  display_move(screen.row[screen.window],screen.col[screen.window]);
}
void screen_erase_line(void) {
  screen_flush();
  if(screen_v6){const struct v6win *w=CW();unsigned t,l,r,c;win_cells(w,&t,&l,&r,&c);unsigned cc=cursor_col(w);if(w->p[4]>=1&&w->p[4]+UH-1<=w->p[2]&&cc<l+c)display_clear_rect(cursor_row(w),cc,1,l+c-cc);v6_sync(1);return;}
  unsigned w=screen.window;
  for(unsigned c=screen.col[w];c<CONSOLE_COLUMNS;c++)display_cell(screen.row[w],c,' ',0);
  display_move(screen.row[w],screen.col[w]);
}
void screen_style(unsigned style) { screen_flush();screen.style=style?screen.style|style:0; }
