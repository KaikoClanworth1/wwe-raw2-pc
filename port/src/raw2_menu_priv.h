/* raw2_menu_priv - inside the Menu area only: guest calls, the game's text, the table rows, the plate. */
#ifndef RAW2_MENU_PRIV_H
#define RAW2_MENU_PRIV_H
#include <stdint.h>

/* Call a function of the game: `ecx` is its object (0 for none), then its arguments. Returns eax. */
uint32_t menu_call(void (*fn)(void), uint32_t ecx, int n, ...);

/* ASCII to what the game's fonts hold: letters and digits as they are, spaces and marks in their two-byte form
 * (a mark the fonts lack becomes a space). */
void menu_text(char *out, int size, const char *ascii);

/* A wrapper's own copy of a string in guest memory, good until the same slot is used again (0..15, 255 bytes). */
uint32_t menu_guest_text(int slot, const char *bytes);

/* raw2_menu_tables.c: ids of our dialogs */
#define MSG_QUIT     "pcq"
#define MSG_DEFAULTS "pcd"
#define MSG_CAPTURE  "pcc"
#define MSG_TYPE     "pct"
#define MSG_SAVED    "pcs"
#define MSG_INFO     "pci"
#define MSG_WAIT     "pcw"
/* Give the n-th changeable line (0..) of one of our dialogs its words, before it is opened. */
void menu_message_line(const char *id, int n, const char *ascii);

int menu_off(void);                     /* a test with the menus untouched */

/* raw2_menu_plate.c: around the drawing of the main menu's plates */
void menu_plates_begin(void);
void menu_plates_end(void);
/* a texture is being set during it: the texture object to use instead */
uint32_t menu_plate_texture(uint32_t texture, uint32_t stage);
/* raw2_menu_credit.c: who made the port, drawn as the last thing of the main menu page (ecx) */
void menu_credit_draw(void);
#define MAIN_ENTRIES 13                 /* the game's twelve and EXIT */

#endif
