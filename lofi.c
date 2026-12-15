/* SPDX-License-Identifier: Apache-2.0 */
/* Lofi Pomodoro for Samsung Galaxy Fit3 (SM-R390, R390XXU0AZA3).
 * Timer & BLE phone music control: core.h. Procedural room renderer: scene.h. Here: UI, buttons & animations.
 * Full-screen night window: focus = deep night, break = warm pink dusk with notes above headphones,
 * pause = lamp off. City windows light up progressively as focus continues. */
#include "ui.h"
#include "lofi_art.h"
#include "lofi_fonts.h"
#include "core.h"
#include "scene.h"

#define lv_obj_invalidate(o)  F(0x2c2782a8, void, (lv_obj_t *))(o)
#define set_text_opa(o, v)    F(0x2c27d6ba, void, (lv_obj_t *, u32, u32))(o, v, 0)
typedef short i16;
#define RGB(r, g, b)  ((u16)((((r) & 0xf8u) << 8) | (((g) & 0xfcu) << 3) | ((b) >> 3)))
#define C_FLOOR   RGB(11, 9, 15)         /* under the desk: near-black area for buttons */
#define C_SIDE    RGB(40, 34, 50)
#define C_CREAM   RGB(250, 240, 226)
#define C_SOFT    RGB(206, 196, 206)
#define C_DARK    RGB(36, 24, 32)
#define C_LILAC   RGB(198, 190, 244)
#define C_AMBER   RGB(246, 196, 134)
#define C_PEACH   RGB(250, 178, 146)
#define C_ASH     RGB(150, 144, 164)
#define C_CORAL   RGB(238, 122, 104)
#define C_LEAF    RGB(134, 168, 122)
#define C_EDGE    RGB(40, 28, 32)
#define C_RAIN    RGB(196, 200, 240)

#define N_DROPS 9
#define N_NOTES 2
#define MAX_DOTS 6
#define BAR_X 24
#define BAR_W 208
#define BAR_Y 292
#define LTXT 40
enum { L_PHASE, L_TIME, L_SUB, L_POMO, L_PLAY, L_V0, L_V1, L_V2, L_V3, NLAB };

typedef struct {
    ResBlock *res;
    u16 *px; Icon pic;                                                   /* room framebuffer: 256 x 300 RGB565; NULL if OOM */
    lv_obj_t *root, *img, *ov, *bar, *fly, *drop[N_DROPS], *note[N_NOTES], *dot[MAX_DOTS];
    lv_obj_t *b_play, *b_reset, *b_skip, *b_gear, *b_done, *minus[4], *plus[4], *lab[NLAB];
    lv_timer_t *timer, *anim;
    char txt[NLAB][LTXT];
    u64 dirty_ms, armed_ms;
    i32 mood, lit, bar_w, dots_key, look;
    i16 dy[N_DROPS]; u8 dirty, armed, ov_shown, step, note_t[N_NOTES];
} State;

static void mark_dirty(State *s) { s->dirty = 1u; s->dirty_ms = soft_now_ms(); }
static void flush_save(State *s) {
    if (s->dirty || s->res->dirty_save) { s->dirty = 0u; s->res->dirty_save = 0u; save_to_disk(s->res); }
}
static void set_l(State *s, int id, const char *t) {                     /* touch LVGL label only when text changes */
    char *c = s->txt[id]; int i = 0; while (t[i] && c[i] == t[i]) i++;
    if (c[i] == t[i]) return;
    for (i = 0; i < LTXT - 1 && t[i]; i++) c[i] = t[i];
    c[i] = 0; lv_label_set_text(s->lab[id], c);
}
static lv_obj_t *text(lv_obj_t *p, i32 x, i32 y, i32 w, const lv_font_t *f, u16 c, u32 al, const char *t) {
    lv_obj_t *l = lv_label_create(p); lv_obj_set_pos(l, x, y); lv_obj_set_width(l, w); set_text_color(l, c); set_text_align(l, al); lv_label_set_text(l, t); set_text_font(l, f); return l;
}
static void show(lv_obj_t *o, int on) { if (on) lv_obj_clear_flag(o, FL_HIDDEN); else lv_obj_add_flag(o, FL_HIDDEN); }

/* ---- scene & UI rendering ---- */
static void paint_room(State *s, i32 mood, i32 lit) {
    if (!s->px) return;
    if (mood != s->mood || lit < s->lit) scene_render(s->px, mood, lit);
    else if (lit > s->lit) for (i32 i = s->lit; i < lit; i++) scene_light(s->px, i, 200u);      /* light one more city window */
    else return;
    s->mood = mood; s->lit = lit; lv_obj_invalidate(s->img);
}

static void render(State *s) {
    ResBlock *r = s->res; u8 ph = 0, run = 0, cyc = 1, cycs = 4, wm = 25, sm = 5, lm = 15; u16 pomo = 0; u64 end = 0; u32 rem = 0;
    for (int tries = 0; tries < 4; tries++) {                            /* lock-free consistent snapshot from resident */
        u32 q = r->seq;
        ph = r->phase; run = r->running; cyc = r->cycle; cycs = r->cycles; wm = r->work_min; sm = r->short_min; lm = r->long_min; pomo = r->today_pomo; end = r->end_ms; rem = r->remaining_ms;
        if (!(q & 1u) && q == r->seq) break;
    }
    u64 now = soft_now_ms(); int brk = is_break_phase(ph); char b[LTXT], *p;
    if (run) rem = end > now ? (u32)(end - now) : 0u; else if (ph == PH_IDLE) rem = wm * 60000u;
    u32 total = (ph == PH_SHORT ? sm : ph == PH_LONG ? lm : wm) * 60000u; if (rem > total) rem = total;

    i32 mood = ph == PH_IDLE ? MOOD_IDLE : !run ? MOOD_PAUSE : ph == PH_PICKUP ? MOOD_PICKUP : ph == PH_SHORT ? MOOD_SHORT : ph == PH_LONG ? MOOD_LONG : MOOD_FOCUS;
    i32 lit = brk ? N_LIGHTS : ph == PH_IDLE ? 4 : 2 + (i32)((total - rem) / (total / (N_LIGHTS - 2)));
    if (lit > N_LIGHTS) lit = N_LIGHTS;
    paint_room(s, mood, lit);

    u32 conn = ble_connected(); i32 look = mood | (conn ? 0 : 16) | (s->armed ? 32 : 0);
    if (look != s->look) {                                               /* colors and phase title update only on state changes */
        static const u16 ACC[NMOOD] = { C_AMBER, C_LILAC, C_AMBER, C_AMBER, C_PEACH, C_ASH };
        static const char *const NAME[NMOOD] = { "Ready?", "Focus", "Headphones", "Break", "Long Break", "Paused" };
        u16 a = ACC[mood]; s->look = look;
        set_text_color(s->lab[L_PHASE], mood == MOOD_PAUSE ? C_SOFT : a); set_l(s, L_PHASE, NAME[mood]);
        set_bg_color(s->b_play, mood == MOOD_PAUSE ? C_AMBER : a); set_bg_color(s->bar, a); set_bg_color(s->fly, mood == MOOD_PAUSE ? a : C_CREAM);
        set_bg_color(s->b_reset, s->armed ? C_CORAL : C_SIDE);
        set_text_color(s->lab[L_TIME], mood == MOOD_PAUSE ? C_SOFT : C_CREAM);
        set_text_color(s->lab[L_SUB], s->armed || (!conn && run) ? C_CORAL : brk && run ? C_CREAM : C_SOFT);
        for (int i = 0; i < N_NOTES; i++) show(s->note[i], brk && run);
        for (int i = 0; i < N_DROPS; i++) show(s->drop[i], !brk || (i & 1));                     /* lighter rain during break */
        s->dots_key = -1;
    }
    u32 sec = (rem + 999u) / 1000u; p = putn(b, sec / 60u, 2); p = put(p, ":"); putn(p, sec % 60u, 2); set_l(s, L_TIME, b);
    set_l(s, L_PLAY, run ? "\xef\xa2\xae" : "\xef\x96\xb0");             /* pause, play */
    if (s->armed) set_l(s, L_SUB, "reset?");
    else if (!conn && run) set_l(s, L_SUB, "no phone");
    else if (ph == PH_PICKUP && run) set_l(s, L_SUB, "lofi soon");
    else if (brk) set_l(s, L_SUB, run ? "lofi playing" : "break");
    else { p = put(b, "round "); p = putn(p, cyc, 1); p = put(p, " of "); putn(p, cycs, 1); set_l(s, L_SUB, b); }
    putn(b, pomo, 1); set_l(s, L_POMO, b);

    i32 bw = (i32)(rem / 100u * BAR_W / (total / 100u)); if (bw < 4) bw = 4;
    if (bw != s->bar_w) { s->bar_w = bw; lv_obj_set_width(s->bar, bw); lv_obj_set_pos(s->fly, BAR_X + bw - 5, BAR_Y - 3); }

    i32 key = cyc | cycs << 4 | brk << 8 | (ph == PH_LONG) << 9;
    if (key != s->dots_key) {                                            /* rounds indicator: done = bright, current = pill, ahead = dim */
        i32 x = 128 - (cycs * 16 - 8 + (brk ? 0 : 10)) / 2; s->dots_key = key;
        for (i32 i = 0; i < MAX_DOTS; i++) {
            show(s->dot[i], i < cycs); if (i >= cycs) continue;
            int cur = i + 1 == cyc && !brk, done = i + 1 < cyc || ph == PH_LONG;
            lv_obj_set_size(s->dot[i], cur ? 18 : 8, 8); lv_obj_set_pos(s->dot[i], x, 30); x += cur ? 26 : 16;
            set_bg_color(s->dot[i], C_CREAM); set_bg_opa(s->dot[i], cur ? 255 : done ? 190 : 70);
        }
    }
    if (s->ov_shown) {
        u8 v[4] = { wm, sm, lm, cycs };
        for (int i = 0; i < 4; i++) { p = putn(b, v[i], 1); if (i < 3) put(p, " min"); set_l(s, L_V0 + i, b); }
    }
}

/* ---- rain behind the glass, notes above the headphones ---- */
static const u8 DROP_X[N_DROPS] = { 22, 47, 78, 97, 118, 139, 160, 196, 238 };
static const u8 DROP_V[N_DROPS] = { 9, 7, 10, 8, 11, 7, 9, 8, 10 };
static i32 drop_floor(int i) { i32 x = DROP_X[i]; return x < 70 ? 182 : x > 172 ? 136 : GLASS_H - 14; }
static void on_anim(lv_timer_t *t) {
    State *s = (State *)timer_user_data(t); s->step++;
    if (s->ov_shown || s->mood == MOOD_PAUSE) return;
    int brk = s->mood == MOOD_SHORT || s->mood == MOOD_LONG;
    for (int i = 0; i < N_DROPS; i++) {
        if (brk && !(i & 1)) continue;
        s->dy[i] = (i16)(s->dy[i] + DROP_V[i]);
        if (s->dy[i] > drop_floor(i)) s->dy[i] = (i16)(-14 - (i32)((s->step * 37u + (u32)i * 53u) % 90u));
        lv_obj_set_pos(s->drop[i], DROP_X[i], s->dy[i]);
    }
    if (brk && !(s->step & 1u)) for (int i = 0; i < N_NOTES; i++) {
        u32 k = ++s->note_t[i]; if (k >= 64u) k = s->note_t[i] = 0u;
        i32 sway = (i32)(k & 31u); sway = sway < 16 ? sway : 31 - sway;
        lv_obj_set_pos(s->note[i], 100 + i * 34 + sway / 2, 250 - (i32)k);
        set_text_opa(s->note[i], k < 12u ? k * 20u : k > 40u ? (63u - k) * 10u : 235u);
    }
}

/* ---- actions ---- */
static void after(State *s) { s->armed = 0u; mark_dirty(s); render(s); }
static void do_play(State *s) {
    ResBlock *r = s->res; u64 now = soft_now_ms(); refresh_today_date(r);
    if (r->running) {
        r->running = 0u; soft_timer_stop(res_cb_ptr(r));
        r->remaining_ms = r->end_ms > now ? (u32)(r->end_ms - now) : 0u;
        if (is_break_phase(r->phase)) ensure_music_ui(r, 0u);
    } else {
        soft_timer_stop(res_cb_ptr(r));
        if (r->phase == PH_IDLE) { r->phase = PH_FOCUS; r->cycle = 1u; r->remaining_ms = r->work_min * 60000u; r->pre_req_done = 0u; ensure_music_ui(r, 0u); }
        if (r->remaining_ms < 250u) r->remaining_ms = 250u;
        r->end_ms = now + r->remaining_ms; r->running = 1u;
        if (is_break_phase(r->phase)) ensure_music_ui(r, 1u);
        res_schedule_from_ui(r);
    }
    after(s);
}
static void do_skip(State *s) {
    ResBlock *r = s->res; if (r->phase == PH_IDLE) return;
    soft_timer_stop(res_cb_ptr(r)); int brk = is_break_phase(r->phase);
    if (!brk) {
        if (r->cycle >= r->cycles) { r->phase = PH_LONG; r->sets++; r->remaining_ms = r->long_min * 60000u; }
        else { r->phase = PH_SHORT; r->cycle++; r->remaining_ms = r->short_min * 60000u; }
    } else { if (r->phase == PH_LONG) r->cycle = 1u; r->phase = PH_FOCUS; r->remaining_ms = r->work_min * 60000u; }
    r->pre_req_done = 0u;
    if (brk || r->running) ensure_music_ui(r, !brk);
    if (r->running) { r->end_ms = soft_now_ms() + r->remaining_ms; res_schedule_from_ui(r); }
    after(s);
}
static void do_reset(State *s) {
    ResBlock *r = s->res; if (r->phase == PH_IDLE) return;
    if (!s->armed) { s->armed = 1u; s->armed_ms = soft_now_ms(); render(s); return; }
    int was_run = r->running;
    r->running = 0u; soft_timer_stop(res_cb_ptr(r));
    if (is_break_phase(r->phase) && was_run) ensure_music_ui(r, 0u);
    r->phase = PH_IDLE; r->cycle = 1u; r->sets = 0u; r->pre_req_done = 0u; r->remaining_ms = r->work_min * 60000u; r->end_ms = 0u;
    after(s);
}
static void build_settings(State *s);
static void settings(State *s, int on) { if (on && !s->ov) build_settings(s); s->ov_shown = (u8)on; s->armed = 0u; show(s->ov, on); render(s); }

/* Subscribe only to EV_CLICKED: on window destroy the hub frees app code before LVGL deletes child widgets. */
static void on_btn(lv_event_t *e) {
    State *s = (State *)lv_event_get_user_data(e); lv_obj_t *t = lv_event_get_target(e); ResBlock *r = s->res;
    if (r->busy) return;
    if (t == s->b_play) { do_play(s); return; }
    if (t == s->b_skip) { do_skip(s); return; }
    if (t == s->b_reset) { do_reset(s); return; }
    if (t == s->b_gear || t == s->b_done) { settings(s, t == s->b_gear); return; }
    for (int i = 0; i < 4; i++) {
        int d = t == s->plus[i] ? 1 : t == s->minus[i] ? -1 : 0; if (!d) continue;
        static const u8 HI[4] = { 90, 30, 60, 6 }; u8 *v = i == 0 ? &r->work_min : i == 1 ? &r->short_min : i == 2 ? &r->long_min : &r->cycles;
        i32 n = *v, st = i < 3 && (d > 0 ? n >= 10 : n > 10) ? 5 : 1; n += d * st; if (n < (i == 3 ? 2 : 1)) n = i == 3 ? 2 : 1; if (n > HI[i]) n = HI[i];
        *v = (u8)n; if (r->cycle > r->cycles) r->cycle = r->cycles;
        if (r->phase == PH_IDLE) r->remaining_ms = r->work_min * 60000u;
        mark_dirty(s); render(s); return;
    }
}
static void on_tick(lv_timer_t *t) {
    State *s = (State *)timer_user_data(t); u64 now = soft_now_ms();
    if (s->armed && now - s->armed_ms > 2500u) s->armed = 0u;
    if (s->res->dirty_save && !s->dirty) mark_dirty(s);
    if (s->dirty && now - s->dirty_ms > 3000u) flush_save(s);
    render(s);
}

/* ---- screen layout ---- */
static lv_obj_t *button(State *s, lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, u16 bg, u16 fg, const lv_font_t *f, const char *t, lv_obj_t **lab) {
    lv_obj_t *b = mk_box(p, x, y, w, h, h / 2, bg), *l = text(b, 0, (h - f->line_height) / 2, w, f, fg, ALIGN_CENTER, t);
    if (lab) *lab = l;
    lv_obj_add_event_cb(b, on_btn, EV_CLICKED, s); return b;
}
static void build_settings(State *s) {
    static const char *const N[4] = { "Focus", "Break", "Long break", "Rounds" };
    lv_obj_t *ov = s->ov = mk_box(s->root, 0, 0, SCREEN_W, SCREEN_H, 0, C_FLOOR);
    for (int i = 0; i < 4; i++) {
        i32 y = 12 + i * 79;
        text(ov, 0, y, SCREEN_W, &FONT_LOFI_TXT, C_SOFT, ALIGN_CENTER, N[i]);
        s->minus[i] = button(s, ov, 20, y + 29, 64, 44, C_SIDE, C_CREAM, &FONT_LOFI_ICO, "\xee\x9c\xb8", 0);
        s->plus[i] = button(s, ov, 172, y + 29, 64, 44, C_SIDE, C_CREAM, &FONT_LOFI_ICO, "\xee\x9c\x90", 0);
        s->lab[L_V0 + i] = text(ov, 84, y + 37, 88, &FONT_LOFI_TXT, C_AMBER, ALIGN_CENTER, "");
    }
    s->b_done = button(s, ov, 52, 336, 152, 50, C_AMBER, C_DARK, &FONT_LOFI_TXT, "Done", 0);
}

static void *lofi_create(lv_obj_t *root) {
    if ((((u32)res_entry_end & ~1u) - ((u32)res_entry & ~1u)) > RES_CODE_CAP) return 0;
    State *s = (State *)app_malloc(sizeof(State)); if (!s) return 0;
    fill8(s, 0, sizeof(State)); s->root = root; s->mood = s->look = s->bar_w = s->dots_key = -1;
    ResBlock *r = find_resident(s);                                      /* reattach to running background timer if present */
    if (r) { if (!r->running) soft_timer_stop(res_cb_ptr(r)); if (r->dirty_save) mark_dirty(s); }
    else {
        r = (ResBlock *)app_malloc(sizeof(ResBlock)); if (!r) { app_free(s); return 0; }
        fill8(r, 0, sizeof(ResBlock)); res_init_code(r); res_set_defaults(r); load_from_disk(r); if (r->running) res_schedule_from_ui(r);
    }
    r->ui_open = 1u; s->res = r;
    if (ble_connected()) { music_subscribe(1u); music_req_state(); }

    set_bg_color(root, C_FLOOR);
    s->px = (u16 *)app_malloc(SC_BYTES);
    if (s->px) {
        s->pic.hdr = 4u | (u32)SC_W << 10 | (u32)SC_H << 21; s->pic.data_size = SC_BYTES; s->pic.data = s->px;
        fill8(s->px, 0, SC_BYTES); s->img = lv_img_create(root); lv_img_set_src(s->img, &s->pic); lv_obj_set_pos(s->img, 0, 0);
    }
    for (int i = 0; i < N_DROPS; i++) { s->dy[i] = (i16)((i * 61) % 130); s->drop[i] = mk_box(root, DROP_X[i], s->dy[i], 2, 12, 1, C_RAIN); set_bg_opa(s->drop[i], 60u + (u32)(i % 3) * 20u); }
    for (int i = 0; i < N_NOTES; i++) { s->note_t[i] = (u8)(i * 30); s->note[i] = text(root, 100 + i * 34, 250, 34, &FONT_LOFI_ICO, C_CREAM, ALIGN_CENTER, "\xee\xb1\x8f"); set_text_opa(s->note[i], 0); }

    for (int i = 0; i < MAX_DOTS; i++) s->dot[i] = mk_box(root, 100 + i * 16, 30, 8, 8, 4, C_CREAM);
    mk_box(root, 24, 27, 15, 14, 7, C_CORAL); mk_box(root, 29, 23, 6, 5, 2, C_LEAF);             /* tomato icon */
    s->lab[L_POMO] = text(root, 45, 21, 44, &FONT_LOFI_TXT, C_CREAM, ALIGN_LEFT, "");
    s->b_gear = mk_box(root, 190, 0, 66, 64, 0, C_FLOOR); set_bg_opa(s->b_gear, 0);
    set_text_opa(text(s->b_gear, 8, 19, 40, &FONT_LOFI_ICO, C_CREAM, ALIGN_CENTER, "\xee\x9c\x93"), 170); lv_obj_add_event_cb(s->b_gear, on_btn, EV_CLICKED, s);

    s->lab[L_PHASE] = text(root, 0, 56, SCREEN_W, &FONT_LOFI_TXT, C_LILAC, ALIGN_CENTER, "");
    s->lab[L_TIME] = text(root, 0, 72, SCREEN_W, &FONT_LOFI_NUM, C_CREAM, ALIGN_CENTER, "");
    s->lab[L_SUB] = text(root, 0, 142, SCREEN_W, &FONT_LOFI_TXT, C_SOFT, ALIGN_CENTER, "");

    mk_box(root, BAR_X, BAR_Y, BAR_W, 4, 2, C_EDGE);
    s->bar = mk_box(root, BAR_X, BAR_Y, BAR_W, 4, 2, C_LILAC); s->fly = mk_box(root, BAR_X + BAR_W - 5, BAR_Y - 3, 10, 10, 5, C_CREAM);

    s->b_play = button(s, root, 90, 312, 76, 76, C_LILAC, C_DARK, &FONT_LOFI_ICO, "", &s->lab[L_PLAY]);
    s->b_reset = button(s, root, 18, 322, 56, 56, C_SIDE, C_CREAM, &FONT_LOFI_ICO, "\xee\x9c\xac", 0);
    s->b_skip = button(s, root, 182, 322, 56, 56, C_SIDE, C_CREAM, &FONT_LOFI_ICO, "\xee\xa2\x93", 0);
    render(s);
    s->timer = lv_timer_create(on_tick, 250u, s); s->anim = lv_timer_create(on_anim, 70u, s);
    return s;
}
static int lofi_back(void *st) { State *s = (State *)st; if (!s->ov_shown) return 0; settings(s, 0); return 1; }
static void lofi_destroy(void *st) {
    State *s = (State *)st; ResBlock *r = s->res;
    lv_timer_del(s->timer); lv_timer_del(s->anim); music_subscribe(0u); flush_save(s); r->ui_open = 0u;
    if (!r->running) {                                                   /* active timer keeps its resident block alive */
        soft_timer_stop(res_cb_ptr(r)); r->magic1 = r->magic2 = 0u;
        if (!r->busy) app_free(r);
    }
    if (s->px) app_free(s->px);
    app_free(s);
}
APP_EXPORT(lofi, "Lofi Pomodoro", 0, lofi_create, lofi_back, lofi_destroy)
