#ifndef GFX_H
#define GFX_H
#include <stdint.h>
/* V6 picture layer: PNG pictures from the picture Blorb are decoded in firmware and drawn into the 320x200 8bpp framebuffer (0x10040000).
 * All positions are V6 screen units (1 unit = 1/4 native pixel; 1280x800 units; text cell 16x25), 1-based like the Z-machine. */
void gfx_init(void);                 /* enable the plane iff pictures are loaded; clear everything */
int gfx_active(void);
void gfx_clear_all(void);
void gfx_draw(unsigned pic,int y,int x,unsigned win,int scrolls);   /* scrolls: the window scrolls, so keep the decoded picture for fast redraws */
void gfx_erase_picture(unsigned pic,int y,int x);
void gfx_clear_units(unsigned y,unsigned x,unsigned height,unsigned width,int win);   /* erase_window rectangle; win<0: no owner */
void gfx_scroll(unsigned win,unsigned y,unsigned x,unsigned height,unsigned width,int lines);   /* lines in units, >0 = up */
#endif
