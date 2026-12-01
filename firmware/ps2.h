#ifndef PS2_H
#define PS2_H
/* Feed raw set-2 bytes. Zero means no completed input event. */
void ps2_reset(void);
int ps2_key(unsigned scan);
void ps2_menu_enable(int on);   /* V6 menus: F10 = KEY_MENU, left/right arrows = KEY_LEFT/KEY_RIGHT */
#endif
