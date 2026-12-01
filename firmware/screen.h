#ifndef SCREEN_H
#define SCREEN_H
#include "platform.h"
/* V5 owns the complete 79 by 32 character screen, including its status area. */
struct screen_state { uint16_t row[2],col[2],split,window,style,font,buffer,word_length,pc_graphics; char word[80]; };
extern struct screen_state screen;
/* V6 window model (Frotz property numbering, units = character cells): p[0..1] y,x of top-left (1-based), p[2..3] height,width,
 * p[4..5] cursor y,x (1-based, window relative), p[6..7] left,right margin, p[8..9] newline interrupt routine/count, p[10] style,
 * p[11] colours, p[12] font, p[13] font size, p[14] attributes (1 wrap, 2 scroll, 4 transcript, 8 buffer), p[15] line count, p[16..17] true colours. */
struct v6win { uint16_t p[18];uint16_t wrap; };   /* wrap: x (unit, 1-based) an auto-wrapped line returns to = where the line was positioned by set_cursor, else the left margin */
extern struct v6win v6w[8];
extern unsigned v6cur;
extern void (*v6_nl_hook)(unsigned routine);
void v6_reset(void);
void v6_select(void);
void v6_cursor(unsigned window,unsigned row,unsigned col);
void v6_trim_outside(void);
void v6_cover(unsigned y,unsigned x,unsigned height,unsigned width);   /* a picture was drawn here (units): remove the text cells it fully covers */
void v6_scroll(unsigned window,int lines);
unsigned screen_col_get(void);
void screen_col_set(unsigned col);
void screen_reset(void);
void screen_put(int c);
/* Unicode scalars after the interpreter translates ZSCII. */
void screen_unicode_put(unsigned c);
void screen_name_put(unsigned c);
void screen_edit_begin(unsigned initial_cells);
void screen_edit_clear(void);
void screen_edit_end(void);
void screen_flush(void);
void screen_split(unsigned lines);
void screen_window(unsigned window);
void screen_cursor(unsigned row,unsigned col);
void screen_erase(int window);
void screen_erase_line(void);
void screen_style(unsigned style);
extern unsigned display_bar;   /* 1 when row 0 is reserved for the V4/V5 title bar (games then see 31 rows) */
#define GAME_ROWS (32U-display_bar)
void display_cell(unsigned row,unsigned col,int c,unsigned inverse);
void display_scroll(unsigned top);
void display_clear(unsigned first,unsigned last);
void display_move(unsigned row,unsigned col);
void display_pull_in(unsigned last);
void display_save(unsigned r,unsigned n,uint32_t *buf);
void display_restore(unsigned r,unsigned n,const uint32_t *buf);
void display_clear_rect(unsigned top,unsigned left,unsigned height,unsigned width);
void display_scroll_rect(unsigned top,unsigned left,unsigned height,unsigned width,int lines);
#endif
