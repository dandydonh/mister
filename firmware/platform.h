#ifndef PLATFORM_H
#define PLATFORM_H
#include <stdint.h>
/* Key events must not overlap Unicode scalar values such as U+0100. */
enum { KEY_UP=0x110000, KEY_DOWN=0x110001, KEY_TIMEOUT=0x110002, KEY_CLICK=0x110003, KEY_LEFT=0x110004, KEY_RIGHT=0x110005, KEY_MENU=0x110006 };   /* LEFT/RIGHT/MENU (F10) only when ps2_menu_enable(1) */
/* Mouse (rtl/mouse.v): enable shows the pointer and makes left clicks arrive as KEY_CLICK. Positions are pixels in the 1280x704 text area. */
void platform_mouse_enable(int on);
void platform_mouse_pos(unsigned *x,unsigned *y,unsigned *buttons);
void platform_mouse_click(unsigned *x,unsigned *y);
unsigned platform_mouse_click_button(void);
/* Millisecond counter; console_key_deadline(1,at) makes key reads return KEY_TIMEOUT once platform_ms() passes 'at'. */
uint32_t platform_ms(void);
void console_key_deadline(int enable,uint32_t at);
/* Complete PS/2 characters (including ASCII) are distinct from UART bytes. */
#define KEY_UNICODE_BASE 0x200000U
static inline int key_is_unicode(unsigned event) {
  return event>=KEY_UNICODE_BASE&&event<=KEY_UNICODE_BASE+0x10ffff;
}
static inline int key_plain(unsigned event) {
  return key_is_unicode(event)?event-KEY_UNICODE_BASE:event;
}
#define CONSOLE_COLUMNS 80U
void console_reset(void);
/* Usable serial columns, excluding the physical terminal's right margin. */
void console_width(unsigned columns);
void console_input_begin(void);
void console_serial_emit(int c);
void console_serial_previous(unsigned width);
void console_put(int c);
void console_story_put(int c);
void console_story_flush(void);
void console_edit_begin(unsigned initial_cells);
void console_edit_clear(void);
void console_edit_end(void);
/* Count completed lower-window lines; input starts a fresh page. Height zero
 * disables paging for noninteractive native tests. */
void console_page_height(unsigned rows);
void console_page_reset(void);
unsigned console_menu_rows(void);
unsigned console_menu_columns(void);
void console_menu_reset(void);
void console_clear(void);
void console_page(unsigned top);
void console_more(void);
void console_more_column(unsigned col);
/* HDMI backend: emit one unwrapped character or move to the previous
 * transcript line's last used column. Serial has a separate sink above. */
void console_emit(int c);
int console_previous_line(void);
int console_get(void);
/* Source-aware input for UTF-8 decoding: UART bytes or atomic PS/2 events. */
int console_event_get(void);
void status_put(unsigned col, int c);
void status_flush(unsigned right_start);
void platform_init(void);
unsigned platform_story_length(void);
void fatal(const char *message);
#endif
