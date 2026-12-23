/* Controls: the controllers that are plugged in, and which player has which.
 *
 * [controls] p1_device .. p4_device say what each player wants:
 *   auto      the next controller nobody else has asked for; player 1 also has the keyboard
 *   none      nothing
 *   keyboard  keyboard and mouse (one player at a time)
 *   an id     that controller ("045e:0b12", "054c:0ce6:1a2b3c4d", a second equal one "...#2")
 * A controller keeps its player while it is plugged in, and gets the same player again when it comes back. One
 * that is plugged in at any moment joins at once; whether the window has focus has no part in who is connected. */
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include "raw2.h"
#include "raw2_input_priv.h"

int raw2_native_in_match(void);

static in_dev s_dev[IN_DEV_MAX];
static uint32_t s_order;
static char s_want[RAW2_PORTS][40];             /* pN_device */
static char s_last_auto[RAW2_PORTS][40];        /* the controller an "auto" player had last */
static int s_kb_port;
static int s_started, s_sdl, s_test, s_dirty = 1;
static double s_blip[RAW2_PORTS];               /* until then the game is told the port is empty */
static uint16_t s_rumble[RAW2_PORTS][2];
static int s_rumble_on;

in_dev *in_dev_at(int i) { return i >= 0 && i < IN_DEV_MAX && s_dev[i].api ? &s_dev[i] : NULL; }
int in_dev_keyboard_port(void) { return s_kb_port; }
int in_dev_test(void) { return s_test; }

in_dev *in_dev_of(int port)
{
    int i;
    for (i = 0; i < IN_DEV_MAX; i++)
        if (s_dev[i].api && s_dev[i].port == port)
            return &s_dev[i];
    return NULL;
}

void in_dev_settings(void)
{
    int p;
    char key[16];
    for (p = 0; p < RAW2_PORTS; p++) {
        sprintf_s(key, sizeof key, "p%d_device", p + 1);
        strncpy_s(s_want[p], sizeof s_want[p], raw2_setting_str("controls", key, "auto"), _TRUNCATE);
        if (!s_want[p][0])
            strcpy_s(s_want[p], sizeof s_want[p], "auto");
    }
    s_dirty = 1;
}

static int is_word(const char *w) { return !_stricmp(w, "auto") || !_stricmp(w, "none") || !_stricmp(w, "keyboard"); }

/* the same make and model: a pad that has moved to another USB socket */
static int same_model(const char *a, const char *b) { return strlen(a) >= 9 && !_strnicmp(a, b, 9); }

static void give(in_dev *d, int p)
{
    d->port = p;
    if (!_stricmp(s_want[p], "auto"))
        strcpy_s(s_last_auto[p], sizeof s_last_auto[p], d->id);
}

static void assign_all(void)
{
    int was[IN_DEV_MAX], i, p, kb = s_kb_port;
    s_dirty = 0;
    for (i = 0; i < IN_DEV_MAX; i++) {
        was[i] = s_dev[i].port;
        s_dev[i].port = -1;
    }
    for (p = 0; p < RAW2_PORTS; p++)            /* a chosen controller */
        for (i = 0; i < IN_DEV_MAX && !is_word(s_want[p]); i++)
            if (s_dev[i].api && s_dev[i].port < 0 && !_stricmp(s_dev[i].id, s_want[p])) {
                give(&s_dev[i], p);
                break;
            }
    for (p = 0; p < RAW2_PORTS; p++)            /* or one just like it */
        for (i = 0; i < IN_DEV_MAX && !is_word(s_want[p]) && !in_dev_of(p); i++)
            if (s_dev[i].api && s_dev[i].port < 0 && same_model(s_dev[i].id, s_want[p]))
                give(&s_dev[i], p);
    for (p = 0; p < RAW2_PORTS; p++)            /* automatic: the one it has, then the one it had */
        for (i = 0; i < IN_DEV_MAX && !_stricmp(s_want[p], "auto"); i++)
            if (s_dev[i].api && s_dev[i].port < 0 && was[i] == p) {
                give(&s_dev[i], p);
                break;
            }
    for (p = 0; p < RAW2_PORTS; p++)
        for (i = 0; i < IN_DEV_MAX && !_stricmp(s_want[p], "auto") && !in_dev_of(p); i++)
            if (s_dev[i].api && s_dev[i].port < 0 && s_dev[i].id[0] && !strcmp(s_dev[i].id, s_last_auto[p]))
                give(&s_dev[i], p);
    for (p = 0; p < RAW2_PORTS; p++) {          /* then whatever is free, oldest first */
        in_dev *best = NULL;
        if (_stricmp(s_want[p], "auto") || in_dev_of(p))
            continue;
        for (i = 0; i < IN_DEV_MAX; i++)        /* (a stick of an unknown kind only once it has been touched) */
            if (s_dev[i].api && s_dev[i].port < 0 && (s_dev[i].mapped || s_dev[i].touched) && (!best || s_dev[i].order < best->order))
                best = &s_dev[i];
        if (best)
            give(best, p);
    }
    s_kb_port = 0;
    for (p = RAW2_PORTS - 1; p >= 0; p--)
        if (!_stricmp(s_want[p], "keyboard"))
            s_kb_port = p;
    for (i = 0; i < IN_DEV_MAX; i++)
        if (s_dev[i].api && s_dev[i].port != was[i]) {
            if (s_dev[i].port >= 0)
                IN_LOG("player %d: %s (%s)", s_dev[i].port + 1, s_dev[i].name, s_dev[i].id);
            else
                IN_LOG("%s (%s) is nobody's", s_dev[i].name, s_dev[i].id);
        }
    if (kb != s_kb_port)
        IN_LOG("player %d: keyboard and mouse", s_kb_port + 1);
}

/* The game pauses the match and asks for the controller when a port goes empty. Player 1 never is (the keyboard),
 * so when the controller in their hands is pulled out in a match, the port is empty for a moment. */
static void gone(in_dev *d)
{
    int p = d->port;
    if (p >= 0) {
        IN_LOG("player %d: %s is gone", p + 1, d->name);
        if (p == s_kb_port && in_bind_in_use_pad(p) && raw2_native_in_match())
            s_blip[p] = in_now() + 150.0;
        in_bind_unplugged(p);
    }
    memset(d, 0, sizeof *d);
    d->port = -1;
    s_dirty = 1;
}

static uint32_t s_seen;                         /* a bit for each s_dev found at this look */

static void seen(int api, const in_sdl_dev *n)
{
    int i, free_i = -1, copies = 0;
    for (i = 0; i < IN_DEV_MAX; i++) {
        if (s_dev[i].api == api && s_dev[i].handle == n->handle)
            break;
        if (!s_dev[i].api && free_i < 0)
            free_i = i;
    }
    if (i == IN_DEV_MAX) {
        in_dev *d;
        int j, k;
        if (free_i < 0)
            return;
        i = free_i;
        d = &s_dev[i];
        memset(d, 0, sizeof *d);
        strcpy_s(d->id, sizeof d->id, n->id);
        for (k = 2; k < IN_DEV_MAX; k++) {      /* equal ones: the lowest free number */
            for (j = 0; j < IN_DEV_MAX && !(s_dev[j].api && j != i && !strcmp(s_dev[j].id, d->id)); j++)
                ;
            if (j == IN_DEV_MAX)
                break;
            sprintf_s(d->id, sizeof d->id, "%s#%d", n->id, k);
            copies = k;
        }
        d->api = api;
        d->handle = n->handle;
        d->port = -1;
        d->order = ++s_order;
        d->family = n->family;
        d->mapped = n->mapped;
        if (copies)
            sprintf_s(d->name, sizeof d->name, "%.56s (%d)", n->name, copies);
        else
            strcpy_s(d->name, sizeof d->name, n->name);
        s_dirty = 1;
    }
    s_seen |= 1u << i;
    s_dev[i].pad = n->pad;
    if (n->pad.buttons && !s_dev[i].touched) {
        s_dev[i].touched = 1;
        if (!s_dev[i].mapped)
            s_dirty = 1;
    }
}

void in_dev_start_test(void)
{
    if (s_started || !in_test_run())
        return;
    s_started = s_test = 1;
    s_sdl = in_sdl_start(1);
}

/* Once for the four ports of a frame. */
void in_dev_refresh(void)
{
    static double last = -1000.0;
    double t = in_now();
    in_sdl_dev sd[IN_SDL_MAX];
    int i, n = 0;
    if (t - last < 2.0 && t >= last)
        return;
    last = t;
    if (in_test_run() && !s_test) {
        if (s_dirty)
            assign_all();
        return;
    }
    if (!s_started) {
        const char *b = raw2_setting_str("controls", "backend", "auto");
        s_started = 1;
        if (_stricmp(b, "none"))
            s_sdl = _stricmp(b, "xinput") ? in_sdl_start(0) : 0;
        else
            s_sdl = -1;
    }
    s_seen = 0;
    if (s_sdl > 0) {
        n = in_sdl_snapshot(sd, IN_SDL_MAX);
        for (i = 0; i < n; i++)
            seen(1, &sd[i]);
    }
    if (!s_test && s_sdl >= 0 && (!s_sdl || (!n && in_sdl_missed())))
        for (i = 0; i < 4; i++) {
            in_sdl_dev x;
            memset(&x, 0, sizeof x);
            if (!in_xi_read(i, &x.pad))
                continue;
            x.handle = (uint32_t)i + 1;
            x.mapped = 1;
            strcpy_s(x.name, sizeof x.name, "Xbox controller");
            strcpy_s(x.id, sizeof x.id, "xinput");
            seen(2, &x);
        }
    for (i = 0; i < IN_DEV_MAX; i++)
        if (s_dev[i].api && !(s_seen >> i & 1))
            gone(&s_dev[i]);
    if (s_dirty)
        assign_all();
}

/* ── for the game: which ports have a pad ── */

uint32_t in_dev_mask(void)
{
    uint32_t m = 0;
    int p;
    for (p = 0; p < RAW2_PORTS; p++)
        if (in_dev_of(p) || p == s_kb_port)
            m |= 1u << p;
    for (p = 0; p < RAW2_PORTS; p++)
        if (s_blip[p] > 0.0) {
            if (in_now() < s_blip[p]) m &= ~(1u << p);
            else s_blip[p] = 0.0;
        }
    return m;
}

/* ── for the menu ── */

static const char *const k_kind[] = { "xbox", "playstation", "switch", "other" };

int raw2_input_devices(raw2_input_device *out, int max)
{
    int i, k, p, n = 0;
    in_lock();
    in_bind_load();
    in_dev_refresh();
#define PUT(ID, NAME, KIND, CONN, PL) do { if (n < max) { memset(&out[n], 0, sizeof out[n]); \
        strncpy_s(out[n].id, sizeof out[n].id, ID, _TRUNCATE); strncpy_s(out[n].name, sizeof out[n].name, NAME, _TRUNCATE); \
        strncpy_s(out[n].kind, sizeof out[n].kind, KIND, _TRUNCATE); out[n].connected = CONN; out[n].player = PL; } n++; } while (0)
    PUT("keyboard", "Keyboard and mouse", "keyboard", 1, s_kb_port + 1);
    for (k = 1; k <= (int)s_order; k++)         /* in the order they came */
        for (i = 0; i < IN_DEV_MAX; i++)
            if (s_dev[i].api && (int)s_dev[i].order == k)
                PUT(s_dev[i].id, s_dev[i].name, k_kind[s_dev[i].family], 1, s_dev[i].port + 1);
    for (p = 0; p < RAW2_PORTS; p++) {          /* chosen, but not here now */
        char key[24];
        if (is_word(s_want[p]) || in_dev_of(p))
            continue;
        sprintf_s(key, sizeof key, "p%d_device_name", p + 1);
        PUT(s_want[p], raw2_setting_str("controls", key, "Controller"), "other", 0, p + 1);
    }
#undef PUT
    in_unlock();
    return n < max ? n : max;
}

const char *raw2_input_assigned(int player)
{
    static char out[RAW2_PORTS][40];
    if (player < 1 || player > RAW2_PORTS)
        return "none";
    in_lock();
    in_bind_load();
    strcpy_s(out[player - 1], sizeof out[0], s_want[player - 1]);
    in_unlock();
    return out[player - 1];
}

/* A device has one player: whoever had it goes back to automatic. */
void raw2_input_assign(int player, const char *id)
{
    char want[RAW2_PORTS][40], name[64] = "", key[24];
    int p, i;
    if (player < 1 || player > RAW2_PORTS || !id || !*id)
        return;
    in_lock();
    in_bind_load();
    memcpy(want, s_want, sizeof want);
    for (i = 0; i < IN_DEV_MAX; i++)
        if (s_dev[i].api && !_stricmp(s_dev[i].id, id))
            strcpy_s(name, sizeof name, s_dev[i].name);
    in_unlock();
    for (p = 0; p < RAW2_PORTS; p++) {
        const char *v = p == player - 1 ? id : want[p];
        if (p != player - 1 && _stricmp(id, "auto") && _stricmp(id, "none") && !_stricmp(want[p], id))
            v = "auto";
        if (_stricmp(v, want[p])) {
            sprintf_s(key, sizeof key, "p%d_device", p + 1);
            raw2_setting_set_str("controls", key, v);
        }
    }
    if (name[0]) {
        sprintf_s(key, sizeof key, "p%d_device_name", player);
        raw2_setting_set_str("controls", key, name);
    }
    raw2_settings_save();
    IN_LOG("player %d is given: %s", player, id);
}

const char *raw2_input_device_name(int player)
{
    static char out[RAW2_PORTS][64];
    in_dev *d;
    if (player < 1 || player > RAW2_PORTS)
        return "";
    in_lock();
    in_bind_load();
    in_dev_refresh();
    d = in_dev_of(player - 1);
    strcpy_s(out[player - 1], sizeof out[0], d ? d->name : player - 1 == s_kb_port ? "Keyboard and mouse" : "");
    in_unlock();
    return out[player - 1];
}

/* ── rumble ── */

static void send_rumble(in_dev *d, uint16_t l, uint16_t r)
{
    if (d->sent_l == l && d->sent_r == r)
        return;
    d->sent_l = l; d->sent_r = r;
    if (d->api == 1) in_sdl_rumble(d->handle, l, r);
    else in_xi_rumble((int)d->handle - 1, l, r);
}

void in_dev_rumble_apply(int on)
{
    int i;
    s_rumble_on = on;
    for (i = 0; i < IN_DEV_MAX; i++) {
        in_dev *d = &s_dev[i];
        uint32_t k;
        if (!d->api)
            continue;
        /* (a player who is on the keyboard just now does not want the pad on the table to buzz) */
        k = on && d->port >= 0 && in_bind_in_use_pad(d->port) ? (uint32_t)in_bind_rumble(d->port) : 0;
        send_rumble(d, d->port < 0 ? 0 : (uint16_t)(s_rumble[d->port][0] * k / 100), d->port < 0 ? 0 : (uint16_t)(s_rumble[d->port][1] * k / 100));
    }
}

void in_dev_rumble_stop(void)
{
    memset(s_rumble, 0, sizeof s_rumble);
    in_dev_rumble_apply(0);
}

void raw2_input_rumble(int port, uint16_t left, uint16_t right)
{
    if (port < 0 || port >= RAW2_PORTS)
        return;
    in_lock();
    s_rumble[port][0] = left;
    s_rumble[port][1] = right;
    in_dev_rumble_apply(s_rumble_on);
    in_unlock();
}
