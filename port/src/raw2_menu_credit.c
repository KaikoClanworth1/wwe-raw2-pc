/**
 * "By Kaiko Clanworth", small, at the bottom right of the main menu (docs/menu.md), as in the owner's other ports.
 *
 * It is a text object of the game's own, made as the game makes the words of a dialog's button (sub_00107450) and
 * drawn by its own drawing, so the letters are the game's. It is no line of the menu: nothing can select it.
 *
 * The object (150 bytes): +80 its parts (one here). A part (1A8 bytes), as far as it is used:
 *   +74 flags: 1 middle, 2 middle of the height, 4 right  +78/+7C the box's left and top  +80/+84 its width and height
 *   +88/+8C width and height of a letter  +90 space between letters  +C0/+C4/+C8 where the part is in the object
 * Measures are those of a 640x480 picture with 0,0 in the middle, y upwards.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "raw2.h"
#include "raw2_menu_priv.h"

void sub_0018D270(void);                /* new (bytes) */
void sub_00141700(void);                /* text object: made */
void sub_00141A50(void);                /* text object: (words, colour, font, &width, &height) */
void sub_00141F30(void);                /* text object: these words */
void sub_00140780(void);                /* text object: where (&x y z) */
void sub_00143C10(void);                /* a part: drawn */

static uint32_t s_text;                 /* the game's heap lasts as long as the program: made once */

static void put(uint32_t va, float f) { uint32_t u; memcpy(&u, &f, 4); MEM32(va) = u; }

static uint32_t part_of(uint32_t text) { return MEM32(text + 0x80) ? MEM32(MEM32(text + 0x80)) : 0; }

static void make(void)
{
    char words[64];
    float at[5] = { 275, -205, 13, 14, -1.0f };             /* right end, top, letter's width and height, space */
    uint32_t v, part;
    static int tried;
    if (tried) return;
    tried = 1;
    if (getenv("RAW2_MENU_CREDIT"))                         /* (trying places: x,y,w,h,space) */
        sscanf_s(getenv("RAW2_MENU_CREDIT"), "%f,%f,%f,%f,%f", &at[0], &at[1], &at[2], &at[3], &at[4]);
    v = menu_guest_text(8, "............");                 /* room for three numbers */
    s_text = menu_call(sub_0018D270, 0, 1, 0x150u);
    if (!s_text) return;
    menu_call(sub_00141700, s_text, 0);
    put(v, 300); put(v + 4, 24);
    menu_text(words, sizeof words, "By Kaiko Clanworth");
    menu_call(sub_00141A50, s_text, 5, menu_guest_text(9, words), menu_guest_text(10, "255|255|255"), menu_guest_text(11, "Type3"), v, v + 4);
    part = part_of(s_text);
    if (!part) { raw2_log("menu", "the credit could not be made"); s_text = 0; return; }
    put(v, at[0]); put(v + 4, at[1]); put(v + 8, 0);
    menu_call(sub_00140780, s_text, 1, v);
    put(part + 0xC0, 0); put(part + 0xC4, 0); put(part + 0xC8, 0);
    MEM32(part + 0x74) = 4;
    put(part + 0x78, -300); put(part + 0x7C, 0);
    put(part + 0x80, 300);  put(part + 0x84, 24);
    put(part + 0x88, at[2]); put(part + 0x8C, at[3]); put(part + 0x90, at[4]);
    raw2_log("menu", "the credit is made");
}

void menu_credit_draw(void)
{
    if (!menu_off()) {
        uint32_t ecx = g_ecx, eax = g_eax, edx = g_edx, ebx = g_ebx, esi = g_esi, edi = g_edi;
        if (!s_text) make();
        if (s_text) menu_call(sub_00143C10, part_of(s_text), 0);
        g_ecx = ecx; g_eax = eax; g_edx = edx; g_ebx = ebx; g_esi = esi; g_edi = edi;
    }
    g_esp += 4;                                             /* the empty method's return */
}
