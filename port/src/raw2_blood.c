/**
 * Blood (docs/blood.md): [game] blood, off as the game shipped.
 *
 * The game still has a whole blood system: drops that fly, slow down, fall and leave a stain on a layer over the mat, and
 * a page for it in its developer menu ("BloodEffect"). Only the code that starts a spray was taken out. This is that code:
 * a hard hit to the head may cut a wrestler, which puts a splash in the game's own list; a cut one drips for a while.
 * Moving, drawing, the stains and clearing them for the next match are the game's.
 *
 * A splash (14 bytes): [0] how many drops, +4 the drops, +8 colour r g b (0..1). A drop (20): [0] alive, +4 where, +10 speed, +1C strength.
 * A wrestler (393758 + 5F0 n): [66] FF: nobody, +74 the model, +11C condition, 10000 fresh to -10000.
 * The model: its body part n at +1690 + 34 n, where it is in the arena: 1, 2 feet, 3, 4 hands, 15 head.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "recomp_types.h"
#include "raw2.h"
#include "raw2_settings.h"
#include "raw2_menu_priv.h"

void sub_000BE200_orig(void);           /* a hit's harm: ecx who is hit, (who hits or 0, the move, the weapon or 0) */
void sub_00169570_orig(void);           /* a step of the arena's effects: (time) */
void sub_00170470_orig(void);           /* a step of a splash: ecx it, (time) */
void sub_0018D270(void);                /* new (bytes) */
void realloc_0018FA20(void);                /* realloc (memory, bytes) */

#define WRESTLER(n)  (0x393758u + 0x5F0u * (uint32_t)(n))
#define SPLASHES     0x3AAF30u          /* the game's list of splashes, and how many */
#define SPLASHES_N   0x3AAFB0u
#define MAT_Y        11.5f              /* the mat's height, and half its width */
#define MAT_HALF     31.0f
#define HEAD 15

typedef struct { float x, y, z; } vec;
static struct { int left, next; } s_cut[6];     /* frames a wrestler still bleeds, and until the next drops */

static float rf(uint32_t va) { float f; uint32_t u = MEM32(va); memcpy(&f, &u, 4); return f; }
static void  wf(uint32_t va, float f) { uint32_t u; memcpy(&u, &f, 4); MEM32(va) = u; }
static float rnd(float lo, float hi)            /* (not the game's own: its matches must stay the same with this off or on) */
{
    static uint32_t s = 0x2545F491u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return lo + (hi - lo) * (float)(s >> 8) / 16777216.0f;
}

static int blood_on(void)
{
    static int test = -1;                       /* (testing) RAW2_BLOOD=1 */
    if (test < 0) test = getenv("RAW2_BLOOD") ? atoi(getenv("RAW2_BLOOD")) : 0;
    return test > 0 || raw2_setting_int("game", "blood", 0) > 0;
}

static int part(uint32_t w, int i, vec *v)
{
    uint32_t m = w ? MEM32(w + 0x74) : 0;
    if (m < 0x10000u || m >= 0x04000000u - 0x2000u) return 0;
    m += 0x1690u + 0x34u * (uint32_t)i;
    v->x = rf(m); v->y = rf(m + 4); v->z = rf(m + 8);
    return fabsf(v->x) < 200 && fabsf(v->y) < 200 && fabsf(v->z) < 200;
}

static float apart(vec a, vec b) { a.x -= b.x; a.y -= b.y; a.z -= b.z; return sqrtf(a.x * a.x + a.y * a.y + a.z * a.z); }

static void spray(vec at, vec dir, int n, float speed)
{
    uint32_t o, d, l;
    int i;
    if (n > 40) n = 40;
    if (MEM32(SPLASHES_N) >= 24) return;
    o = menu_call(sub_0018D270, 0, 1, 0x14u + 0x20u * (uint32_t)n);      /* in one piece: the game only gives the first back */
    if (!o) return;
    l = menu_call(realloc_0018FA20, 0, 2, MEM32(SPLASHES), 4 * MEM32(SPLASHES_N) + 4);
    if (!l) return;
    MEM32(o) = (uint32_t)n; MEM32(o + 4) = o + 0x14;
    wf(o + 8, 0.45f); wf(o + 12, 0.0f); wf(o + 16, 0.0f);
    for (i = 0, d = o + 0x14; i < n; i++, d += 0x20) {
        MEM32(d) = 1;
        wf(d + 4, at.x + rnd(-0.5f, 0.5f)); wf(d + 8, at.y + rnd(-0.5f, 0.5f)); wf(d + 12, at.z + rnd(-0.5f, 0.5f));
        wf(d + 16, (dir.x * rnd(0.3f, 1) + rnd(-0.5f, 0.5f)) * speed);
        wf(d + 20, (dir.y * rnd(0.3f, 1) + rnd(-0.3f, 0.9f)) * speed);
        wf(d + 24, (dir.z * rnd(0.3f, 1) + rnd(-0.5f, 0.5f)) * speed);
        wf(d + 28, rnd(0.6f, 1.0f));
    }
    MEM32(SPLASHES) = l;
    MEM32(l + 4 * MEM32(SPLASHES_N)) = o;
    MEM32(SPLASHES_N)++;
}

static void hit(uint32_t v, uint32_t a, uint32_t move, uint32_t weapon, float harm)
{
    static int always = -1;
    vec head, p, dir = { 0, 0, 0 };
    float near_ = 99, d, left = rf(v + 0x11C), chance;
    int i, n = (int)((v - WRESTLER(0)) / 0x5F0u), kind = MEM8(move + 5), at_head, cut;
    if (always < 0) always = getenv("RAW2_BLOOD_ALWAYS") != NULL;
    if (n < 0 || n > 5 || !part(v, HEAD, &head)) return;
    for (i = 1; i <= 4; i++) if (part(a, i, &p) && (d = apart(p, head)) < near_) near_ = d;
    at_head = weapon ? near_ < 14 : kind == 1 ? near_ < 5 : head.y < MAT_Y + 5;       /* a throw: the head at the mat */
    /* a jab never cuts; a hard hit may, the more so the more worn out he is; a cut opens again easily */
    chance = !at_head || (harm < 250 && s_cut[n].left <= 0) ? 0 : harm / (weapon ? 600.0f : 2500.0f) * (1.2f - left / 10000.0f) * 0.3f;
    if (s_cut[n].left > 0) chance *= 3;
    cut = always || rnd(0, 1) < chance;
    if (cut || getenv("RAW2_BLOOD")) raw2_log("blood", "%shit %d kind %d weapon %d harm %.0f left %.0f, hand or foot %.1f from the head, head at %.1f: chance %.2f",
             cut ? "cut: " : "", n, kind, weapon != 0, harm, left, near_, head.y, chance);
    if (!cut) return;
    if (a && part(a, 13, &p)) {                                         /* away from who hits */
        dir.x = head.x - p.x; dir.z = head.z - p.z;
        d = sqrtf(dir.x * dir.x + dir.z * dir.z);
        if (d > 0.01f) { dir.x /= d; dir.z /= d; }
    }
    spray(head, dir, weapon ? 30 : 10 + (int)(harm / 60), 0.6f);
    s_cut[n].left += weapon ? 2400 : 1200;
    if (s_cut[n].left > 5400) s_cut[n].left = 5400;
}

void sub_000BE200(void)
{
    uint32_t v = g_ecx, a = MEM32(g_esp + 4), m = MEM32(g_esp + 8), w = MEM32(g_esp + 12);
    float before;
    if (!blood_on()) { sub_000BE200_orig(); return; }
    before = rf(v + 0x11C);
    sub_000BE200_orig();
    if (before > rf(v + 0x11C)) {
        uint32_t ecx = g_ecx, eax = g_eax, edx = g_edx, ebx = g_ebx, esi = g_esi, edi = g_edi;
        hit(v, a, m, w, before - rf(v + 0x11C));
        g_ecx = ecx; g_eax = eax; g_edx = edx; g_ebx = ebx; g_esi = esi; g_edi = edi;
    }
}

void sub_00169570(void)
{
    if (blood_on() && MEM32(0x271F84u) == 1) {
        uint32_t ecx = g_ecx, eax = g_eax, edx = g_edx, ebx = g_ebx, esi = g_esi, edi = g_edi;
        const vec down = { 0, -0.5f, 0 };
        vec head;
        int n;
        for (n = 0; n < 6; n++) {
            if (s_cut[n].left <= 0) continue;
            s_cut[n].left--;
            if (--s_cut[n].next > 0) continue;
            s_cut[n].next = (int)rnd(12, 60);
            if (MEM8(WRESTLER(n) + 0x66) != 0xFF && part(WRESTLER(n), HEAD, &head)) spray(head, down, 1 + (int)rnd(0, 2.5f), 0.08f);
        }
        g_ecx = ecx; g_eax = eax; g_edx = edx; g_ebx = ebx; g_esi = esi; g_edi = edi;
    } else if (MEM32(0x271F84u) != 1) memset(s_cut, 0, sizeof s_cut);
    sub_00169570_orig();
}

/* The game lets drops fall to 0, the arena's floor, where the ring is 11.5 high: over the mat they end there. */
void sub_00170470(void)
{
    uint32_t d = MEM32(g_ecx + 4);
    int i, n = MEM8(g_ecx);
    for (i = 0; i < n; i++, d += 0x20) {
        float y = rf(d + 8), vy = rf(d + 20);
        if (MEM8(d) && y > MAT_Y - 2 && y + vy <= MAT_Y && fabsf(rf(d + 4)) < MAT_HALF && fabsf(rf(d + 12)) < MAT_HALF) wf(d + 8, -vy - 0.01f);
    }
    sub_00170470_orig();
}
