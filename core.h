#ifndef LOFI_CORE_H
#define LOFI_CORE_H
/* SPDX-License-Identifier: Apache-2.0 */
/* core.h: the timer that outlives the screen and the app (written by Gemini, reviewed and fixed by Claude 2026-12-14).
 * Lofi Pomodoro for Samsung Galaxy Fit3 (SM-R390, firmware R390XXU0AZA3).
 *
 * Cozy Pomodoro timer that controls the phone's music player over BLE:
 *   Focus = silence, Break = lofi plays (checks player state before toggling play/pause).
 *   7 s before focus ends: "take headphones" vibration + pre-query player state.
 *   Timer runs by deadline (soft_now_ms) with a self-contained heap resident block (ResBlock),
 *   so transitions, music control, and vibrations continue with the screen off and even after
 *   the app is closed back to the watch face.
 *
 * Freestanding C: no globals, no libc/libgcc (no 64-bit division), rare small save (< 64 B). */

typedef unsigned long long u64;

/* ---- Verified R390XXU0AZA3 firmware functions (outside ui.h) ---- */
#define soft_now_ms()                    F(0x2c14abbc, u64, (void))()
#define soft_timer_start(ms, cb, m, r, a) F(0x2c14ae34, u32, (u32, void (*)(void), u32, u32, u32))(ms, cb, m, r, a)
#define soft_timer_stop(cb)              F(0x2c14aee4, u32, (void (*)(void)))(cb)
#define rtc_get_time(out)                F(0x2c0cb8f4, void, (i32 *))(out)
#define msg_post(id, a1, a2, a3)         F(0x2c0c4ff8, i32, (u32, u32, u32, u32))(id, a1, a2, a3)
#define ble_connected()                  F(0x2c0e6ef4, u32, (void))()
#define music_subscribe(on)              F(0x2c114c70, void, (u32))(on)
#define music_get_state(buf)             F(0x2c141054, u32, (void *))(buf)
#define music_req_state()                F(0x2c1410fc, void, (void))()
#define music_playpause(ev)              F(0x2c1410b2, void, (u32))(ev)

/* LVGL 8.3 arc & extra style setters (verified in disassembly / symbols.csv) */
#define lv_arc_create(p)                 F(0x2c294ea8, lv_obj_t *, (lv_obj_t *))(p)
#define lv_arc_set_angles(o, s, e)       F(0x2c294ff8, void, (lv_obj_t *, u16, u16))(o, s, e)
#define lv_arc_set_bg_angles(o, s, e)    F(0x2c29521c, void, (lv_obj_t *, u16, u16))(o, s, e)
#define lv_arc_set_rotation(o, r)        F(0x2c295234, void, (lv_obj_t *, u16))(o, r)
#define lv_arc_set_value(o, v)           F(0x2c295260, void, (lv_obj_t *, i32))(o, v)
#define lv_arc_set_range(o, mn, mx)      F(0x2c2952a8, void, (lv_obj_t *, i32, i32))(o, mn, mx)
#define lv_obj_remove_style(o, st, sel)  F(0x2c27aa08, void, (lv_obj_t *, void *, u32))(o, st, sel)
#define set_arc_width(o, v, sel)         F(0x2c27d65c, void, (lv_obj_t *, i32, u32))(o, v, sel)
#define set_arc_rounded(o, v, sel)       F(0x2c27d666, void, (lv_obj_t *, u32, u32))(o, v, sel)
#define set_arc_color(o, c, sel)         F(0x2c27d670, void, (lv_obj_t *, u16, u32))(o, c, sel)
#define set_img_opa(o, v)                F(0x2c27d600, void, (lv_obj_t *, u32, u32))(o, v, 0)
#define set_border_color(o, c)           F(0x2c27d584, void, (lv_obj_t *, u16, u32))(o, c, 0)
#define set_text_letter_space(o, v)      F(0x2c27d6ce, void, (lv_obj_t *, i32, u32))(o, v, 0)

#define LV_PART_MAIN      0x00000u
#define LV_PART_INDICATOR 0x20000u
#define LV_PART_KNOB      0x30000u

/* Firmware software timer table: 30 entries at 0x2010cbb0, stride 0x18, cb at +0x14 */
#define SOFT_TMR_TABLE    0x2010cbb0u
#define SOFT_TMR_SLOTS    30
#define SOFT_TMR_STRIDE   0x18u
#define SOFT_TMR_MAX_STEP 600000u         /* wake at least every 10 min as safety against HW timer limits */

/* Android PlaybackState.STATE_PLAYING == 3 (verified at 0x2c1d8150, 0x2c1d9afe, 0x2c140f64) */
#define MUSIC_PLAYING     3u
#define MUSIC_BUF_SIZE    0x250u

/* Vibration pattern IDs from 0x2c2e8b74 */
#define MOT_CLICK         1u              /* [80] soft click */
#define MOT_RESET         4u              /* [100, 100, 100] double pulse */
#define MOT_BREAK_END     8u              /* [500] single long calm pulse: break over -> focus */
#define MOT_PICKUP        103u            /* [175, 100, 175, 100, 175] triple pulse: take headphones */

/* Phases */
enum { PH_IDLE = 0, PH_FOCUS = 1, PH_PICKUP = 2, PH_SHORT = 3, PH_LONG = 4 };

#define PICKUP_SEC_DEF    7u
#define PRE_REQ_MS        5000u
#define SAVE_PATH         "/user/lofi.sav"
#define SAVE_MAGIC        0x4C4F4631u     /* "LOF1" */
#define RES_MAGIC1        0x4C4F4649u     /* "LOFI" */
#define RES_MAGIC2_OLD    0x52455331u     /* "RES1" (v2; cleaned up if still active in RAM) */
#define RES_MAGIC2        0x52455332u     /* "RES2" */
#define RES_CODE_CAP      1024u           /* room for res_entry machine code; lofi_create refuses to start if it does not fit */

/* ---- Self-contained heap resident block (survives .f3x unload while timer is running) ---- */
typedef struct ResBlock ResBlock;
struct ResBlock {
    u32 magic1;                           /* +0x00 */
    u32 magic2;                           /* +0x04 */
    u16 tramp[4];                         /* +0x08: subw r0, pc, #12; nop; nop -> falls into code[] with r0 = this */
    u8  code[RES_CODE_CAP];               /* +0x10: position-independent copy of res_entry(ResBlock *r) */
    /* Firmware function pointers (no literals or relocations inside code[]) */
    u64  (*fn_now_ms)(void);
    u32  (*fn_tmr_start)(u32 ms, void (*cb)(void), u32 mode, u32 restart, u32 align);
    u32  (*fn_tmr_stop)(void (*cb)(void));
    u32  (*fn_motor)(u32 id, i32 flag);
    u32  (*fn_ble_conn)(void);
    u32  (*fn_music_get)(void *buf);
    void (*fn_music_req)(void);
    void (*fn_music_pp)(u32 ev);
    i32  (*fn_msg_post)(u32 id, u32 a1, u32 a2, u32 a3);
    void (*fn_rtc_get)(i32 out[9]);
    /* Timer state */
    u64 end_ms;                           /* deadline in soft_now_ms() */
    u64 last_cmd_ms;                      /* last play/pause toggle time */
    u32 remaining_ms;                     /* saved remaining ms when paused / idle */
    u32 today_ymd;                        /* YYYYMMDD for today_pomo */
    u16 today_pomo;                       /* completed focus sessions today */
    u16 sets;                             /* completed full cycles */
    u8  phase;                            /* PH_* */
    u8  running;                          /* 0 or 1 */
    u8  cycle;                            /* 1..cycles */
    u8  pre_req_done;                     /* 1 once we pre-queried music state 5s before break end */
    u8  work_min;                         /* 1..90, default 25 */
    u8  short_min;                        /* 1..30, default 5 */
    u8  long_min;                         /* 1..60, default 15 */
    u8  cycles;                           /* 2..6, default 4 */
    u8  pickup_sec;                       /* 7 */
    u8  last_cmd_want;                    /* 0 or 1 */
    u8  dirty_save;                       /* set by resident on phase change; flushed by UI */
    u8  ui_open;                          /* 1 while UI is attached */
    volatile u8 busy;                     /* 1 while res_entry runs (timer thread): the UI must not free the block then */
    volatile u32 seq;                     /* seqlock version incremented by resident */
    u8  music_buf[MUSIC_BUF_SIZE];        /* 0x250-byte buffer for 0x2c141054 (never on stack!) */
};

/* Small persistence blob (48 bytes <= 128 B limit, written rarely) */
typedef struct {
    u32 magic;
    u32 version;
    u64 end_ms;
    u64 save_ms;
    u32 remaining_ms;
    u32 today_ymd;
    u16 today_pomo;
    u16 sets;
    u8  phase, running, cycle, pre_req_done;
    u8  work_min, short_min, long_min, cycles;
    u32 save_day_sec;                     /* seconds since midnight of today_ymd (RTC fallback after reboot) */
} SaveFile;

/* ---- Position-independent resident timer callback (copied into ResBlock.code[]) ----
 * Rules for this function:
 *  - Placed in ".text.res_blob" right before res_entry_end() so its exact byte size is known.
 *  - Calls ONLY r->fn_*() pointers; zero calls to .f3x functions, zero strings, zero .rodata, zero relocations!
 *  - Uses mode=1 (periodic) to reschedule, and switches to mode=0 when stopping itself from inside cb,
 *    because the firmware dispatcher (0x2c14aca4) clears slot+0x14 AFTER cb returns if mode==0. */
static void __attribute__((section(".text.res_blob"), noinline, used)) res_entry(ResBlock *r) {
    void (*self_cb)(void) = (void (*)(void))((u32)&r->tramp[0] | 1u);
    r->busy = 1u;
    if (!r->running) goto stop;

    u64 now = r->fn_now_ms();
    u32 pms = (u32)r->pickup_sec * 1000u;

    /* 1. Focus -> Pickup ("take headphones" 7 s before focus ends) */
    if (r->phase == PH_FOCUS) {
        if (now >= r->end_ms || (r->end_ms - now) <= (u64)pms + 250u) {
            r->seq++;
            r->phase = PH_PICKUP;
            r->fn_motor(MOT_PICKUP, 1);
            if (r->fn_ble_conn()) r->fn_music_req();
            r->fn_msg_post(0x502u, 0u, 0u, 0u);
            r->dirty_save = 1u;
            r->seq++;
        }
    }

    /* 2. Deadline reached -> advance phase (loop in case device woke up late, max 4 steps) */
    for (int guard = 0; guard < 4 && now >= r->end_ms; guard++) {
        if (r->phase == PH_FOCUS || r->phase == PH_PICKUP) {
            /* Update today's date & increment completed pomodoros */
            i32 rtc[9];
            for (int i = 0; i < 9; i++) rtc[i] = 0;
            r->fn_rtc_get(rtc);
            if (rtc[6] >= 2020 && rtc[5] >= 1 && rtc[5] <= 12 && rtc[4] >= 1 && rtc[4] <= 31) {
                u32 ymd = (u32)rtc[6] * 10000u + (u32)rtc[5] * 100u + (u32)rtc[4];
                if (ymd != r->today_ymd) { r->today_ymd = ymd; r->today_pomo = 0u; }
            }
            r->seq++;
            if (r->today_pomo < 999u) r->today_pomo++;
            u32 dur;
            if (r->cycle >= r->cycles) {
                r->phase = PH_LONG;
                r->sets++;
                dur = (u32)r->long_min * 60000u;
            } else {
                r->phase = PH_SHORT;
                r->cycle++;
                dur = (u32)r->short_min * 60000u;
            }
            r->end_ms = now + (u64)dur;
            r->remaining_ms = dur;
            r->pre_req_done = 0u;
            /* Start music on phone ONLY if connected and not already playing */
            if (r->fn_ble_conn()) {
                r->music_buf[0] = 0u;
                r->fn_music_get(r->music_buf);
                if (r->music_buf[0] != MUSIC_PLAYING) {
                    r->fn_music_pp(2u);
                    r->fn_music_pp(1u);
                    r->last_cmd_ms = now;
                    r->last_cmd_want = 1u;
                }
            }
            r->fn_msg_post(0x502u, 0u, 0u, 0u);
            r->dirty_save = 1u;
            r->seq++;
        } else if (r->phase == PH_SHORT || r->phase == PH_LONG) {
            r->seq++;
            /* Stop music on phone ONLY if connected and currently playing */
            if (r->fn_ble_conn()) {
                r->music_buf[0] = 0u;
                r->fn_music_get(r->music_buf);
                if (r->music_buf[0] == MUSIC_PLAYING) {
                    r->fn_music_pp(2u);
                    r->fn_music_pp(1u);
                    r->last_cmd_ms = now;
                    r->last_cmd_want = 0u;
                }
            }
            r->fn_motor(MOT_BREAK_END, 1);
            r->fn_msg_post(0x502u, 0u, 0u, 0u);
            if (r->phase == PH_LONG) r->cycle = 1u;
            r->phase = PH_FOCUS;
            u32 dur = (u32)r->work_min * 60000u;
            r->end_ms = now + (u64)dur;
            r->remaining_ms = dur;
            r->pre_req_done = 0u;
            r->dirty_save = 1u;
            r->seq++;
        } else {
            r->running = 0u;
            goto stop;
        }
    }

    /* 3. Quietly refresh music state 5 s before break ends so playstate is fresh */
    if ((r->phase == PH_SHORT || r->phase == PH_LONG) && !r->pre_req_done) {
        if (r->end_ms > now && (r->end_ms - now) <= (u64)(PRE_REQ_MS + 250u)) {
            r->pre_req_done = 1u;
            if (r->fn_ble_conn()) r->fn_music_req();
        }
    }

    /* 4. Schedule next exact wake-up (mode=1 so dispatcher sets deadline = now + delay) */
    u64 target = r->end_ms;
    if (r->phase == PH_FOCUS) {
        if (r->end_ms > (u64)pms && r->end_ms - (u64)pms > now) target = r->end_ms - (u64)pms;
    } else if ((r->phase == PH_SHORT || r->phase == PH_LONG) && !r->pre_req_done) {
        if (r->end_ms > (u64)PRE_REQ_MS && r->end_ms - (u64)PRE_REQ_MS > now) target = r->end_ms - (u64)PRE_REQ_MS;
    }
    u32 delay = 50u;
    if (target > now) {
        u64 diff = target - now;
        delay = (diff > (u64)SOFT_TMR_MAX_STEP) ? SOFT_TMR_MAX_STEP : (u32)diff;
        if (delay < 50u) delay = 50u;
    }
    if (!r->running) goto stop;             /* the UI paused or closed meanwhile: do not arm the timer again */
    r->fn_tmr_start(delay, self_cb, 1u, 1u, 0u);
    r->busy = 0u;
    return;
stop:
    r->fn_tmr_stop(self_cb);
    r->busy = 0u;
}

static void __attribute__((section(".text.res_blob"), noinline, used)) res_entry_end(void) {
    __asm__ volatile ("");
}

/* ---- Helpers for resident management & logic ---- */
H void (*res_cb_ptr(ResBlock *r))(void) {
    return (void (*)(void))((u32)&r->tramp[0] | 1u);
}

H int is_break_phase(u8 ph) {
    return ph == PH_SHORT || ph == PH_LONG;
}

H u32 phase_total_ms(const ResBlock *r, u8 ph) {
    if (ph == PH_PICKUP) return (u32)r->work_min * 60000u;
    if (ph == PH_SHORT) return (u32)r->short_min * 60000u;
    if (ph == PH_LONG) return (u32)r->long_min * 60000u;
    return (u32)r->work_min * 60000u;
}

H void get_rtc_ymd_sec(u32 *ymd_out, u32 *sec_out) {
    i32 rtc[9];
    fill8(rtc, 0, sizeof rtc);
    rtc_get_time(rtc);
    if (rtc[6] >= 2020 && rtc[5] >= 1 && rtc[5] <= 12 && rtc[4] >= 1 && rtc[4] <= 31) {
        *ymd_out = (u32)rtc[6] * 10000u + (u32)rtc[5] * 100u + (u32)rtc[4];
        u32 h = (rtc[3] >= 0 && rtc[3] < 24) ? (u32)rtc[3] : 0u;
        u32 m = (rtc[2] >= 0 && rtc[2] < 60) ? (u32)rtc[2] : 0u;
        u32 s = (rtc[1] >= 0 && rtc[1] < 60) ? (u32)rtc[1] : 0u;
        *sec_out = h * 3600u + m * 60u + s;
    } else {
        *ymd_out = 0u;
        *sec_out = 0u;
    }
}

H void refresh_today_date(ResBlock *r) {
    u32 ymd = 0, sec = 0;
    get_rtc_ymd_sec(&ymd, &sec);
    if (ymd && ymd != r->today_ymd) {
        r->today_ymd = ymd;
        r->today_pomo = 0u;
    }
}

/* Verify that a timer callback address lies in the same heap segment as our own app_malloc allocations:
 * real watch heap[2] lives in PSRAM (0x3cd0e4e4..0x3ce4e5e4, all heaps in 0x3c001000..0x3cf00000);
 * emulator allocates from SRAM (0x20010000..0x207ff000). */
H int res_addr_ok(u32 addr, u32 ref) {
    if ((addr & 3u) != 0u) return 0;
    u32 seg = ref >> 24;
    if (seg == 0x3cu) return addr >= 0x3c001000u && addr < 0x3cf00000u;
    if (seg == 0x20u) return addr >= 0x20010000u && addr < 0x207ff000u;
    return 0;
}

/* Scan firmware soft-timer table 0x2010cbb0 for an active ResBlock left by a previous session.
 * Also stops any orphaned v2 ("RES1") ghost timers or accidental duplicates. */
H ResBlock *find_resident(const void *heap_ref) {
    ResBlock *found = 0;
    u32 ref = (u32)heap_ref;
    for (int i = 0; i < SOFT_TMR_SLOTS; i++) {
        u32 cb = *(volatile u32 *)(SOFT_TMR_TABLE + (u32)i * SOFT_TMR_STRIDE + 0x14u);
        if ((cb & 1u) == 0u) continue;
        u32 addr = cb & ~1u;
        if (!res_addr_ok(addr, ref)) continue;
        ResBlock *cand = (ResBlock *)(addr - 8u);
        if (cand->magic1 != RES_MAGIC1) continue;
        if (cand->magic2 == RES_MAGIC2_OLD) {
            cand->running = 0u;
            soft_timer_stop((void (*)(void))cb);
            cand->magic1 = 0u;
            cand->magic2 = 0u;
            continue;
        }
        if (cand->magic2 == RES_MAGIC2) {
            if (!found) {
                found = cand;
            } else {
                cand->running = 0u;
                soft_timer_stop((void (*)(void))cb);
                cand->magic1 = 0u;
                cand->magic2 = 0u;
                if (!cand->busy) app_free(cand);
            }
        }
    }
    return found;
}

H void res_init_code(ResBlock *r) {
    r->magic1 = RES_MAGIC1;
    r->magic2 = RES_MAGIC2;
    /* Thumb-2 trampoline at +0x08 (4-byte aligned):
     *   +0x08: f2af 000c  subw r0, pc, #12  (Align(PC+4,4) = base+0x0c -> r0 = base)
     *   +0x0c: bf00       nop
     *   +0x0e: bf00       nop
     *   +0x10: res_entry(ResBlock *r) */
    r->tramp[0] = 0xf2afu;
    r->tramp[1] = 0x000cu;
    r->tramp[2] = 0xbf00u;
    r->tramp[3] = 0xbf00u;

    u32 src = (u32)res_entry & ~1u;
    u32 end = (u32)res_entry_end & ~1u;
    u32 len = (end > src && (end - src) <= RES_CODE_CAP) ? (end - src) : RES_CODE_CAP;
    mcopy(r->code, (const void *)src, len);

    r->fn_now_ms    = F(0x2c14abbc, u64, (void));
    r->fn_tmr_start = F(0x2c14ae34, u32, (u32, void (*)(void), u32, u32, u32));
    r->fn_tmr_stop  = F(0x2c14aee4, u32, (void (*)(void)));
    r->fn_motor     = F(0x2c1423f8, u32, (u32, i32));
    r->fn_ble_conn  = F(0x2c0e6ef4, u32, (void));
    r->fn_music_get = F(0x2c141054, u32, (void *));
    r->fn_music_req = F(0x2c1410fc, void, (void));
    r->fn_music_pp  = F(0x2c1410b2, void, (u32));
    r->fn_msg_post  = F(0x2c0c4ff8, i32, (u32, u32, u32, u32));
    r->fn_rtc_get   = F(0x2c0cb8f4, void, (i32 *));
}

H void res_set_defaults(ResBlock *r) {
    r->work_min = 25u;
    r->short_min = 5u;
    r->long_min = 15u;
    r->cycles = 4u;
    r->pickup_sec = PICKUP_SEC_DEF;
    r->phase = PH_IDLE;
    r->running = 0u;
    r->cycle = 1u;
    r->remaining_ms = 25u * 60000u;
    refresh_today_date(r);
}

H void res_schedule_from_ui(ResBlock *r) {
    void (*cb)(void) = res_cb_ptr(r);
    if (!r->running) {
        soft_timer_stop(cb);
        return;
    }
    u64 now = soft_now_ms();
    u64 target = r->end_ms;
    u64 pms = (u64)r->pickup_sec * 1000u;
    if (r->phase == PH_FOCUS) {
        if (r->end_ms > pms && r->end_ms - pms > now) target = r->end_ms - pms;
        else target = now + 50u;
    } else if (is_break_phase(r->phase) && !r->pre_req_done) {
        if (r->end_ms > (u64)PRE_REQ_MS && r->end_ms - (u64)PRE_REQ_MS > now) target = r->end_ms - (u64)PRE_REQ_MS;
    }
    u32 delay = 50u;
    if (target > now) {
        u64 diff = target - now;
        delay = (diff > (u64)SOFT_TMR_MAX_STEP) ? SOFT_TMR_MAX_STEP : (u32)diff;
        if (delay < 50u) delay = 50u;
    }
    soft_timer_start(delay, cb, 1u, 1u, 0u);
}

H void ensure_music_ui(ResBlock *r, u8 want_playing) {
    if (!ble_connected()) return;
    u64 now = soft_now_ms();
    /* Guard against double-toggling before BLE status echo returns (< 1.2 s) */
    if (r->last_cmd_ms && now >= r->last_cmd_ms && (now - r->last_cmd_ms) < 1200u && r->last_cmd_want == want_playing) {
        return;
    }
    r->music_buf[0] = 0u;
    music_get_state(r->music_buf);
    u8 playing = (r->music_buf[0] == MUSIC_PLAYING) ? 1u : 0u;
    if (playing != want_playing) {
        music_playpause(2u);
        music_playpause(1u);
        r->last_cmd_ms = now;
        r->last_cmd_want = want_playing;
    }
}

/* ---- Persistence (/user/lofi.sav, 48 bytes) ---- */
H void save_to_disk(const ResBlock *r) {
    SaveFile f;
    fill8(&f, 0, sizeof f);
    f.magic = SAVE_MAGIC;
    f.version = 1u;
    f.end_ms = r->end_ms;
    f.save_ms = soft_now_ms();
    f.remaining_ms = r->remaining_ms;
    f.today_ymd = r->today_ymd;
    f.today_pomo = r->today_pomo;
    f.sets = r->sets;
    f.phase = r->phase;
    f.running = r->running;
    f.cycle = r->cycle;
    f.pre_req_done = r->pre_req_done;
    f.work_min = r->work_min;
    f.short_min = r->short_min;
    f.long_min = r->long_min;
    f.cycles = r->cycles;
    u32 ymd = 0, sec = 0;
    get_rtc_ymd_sec(&ymd, &sec);
    if (ymd) { f.today_ymd = ymd; f.save_day_sec = sec; }
    blob_save(SAVE_PATH, &f, sizeof f);
}

H int load_from_disk(ResBlock *r) {
    SaveFile f;
    if (!blob_load(SAVE_PATH, &f, sizeof f) || f.magic != SAVE_MAGIC || f.version != 1u) return 0;
    if (f.work_min < 1 || f.work_min > 90 || f.short_min < 1 || f.short_min > 30 ||
        f.long_min < 1 || f.long_min > 60 || f.cycles < 2 || f.cycles > 6 ||
        f.phase > PH_LONG || f.cycle < 1 || f.cycle > f.cycles || f.today_pomo > 999) {
        return 0;
    }
    r->work_min = f.work_min;
    r->short_min = f.short_min;
    r->long_min = f.long_min;
    r->cycles = f.cycles;
    r->pickup_sec = PICKUP_SEC_DEF;
    r->today_ymd = f.today_ymd;
    r->today_pomo = f.today_pomo;
    r->sets = f.sets;
    r->phase = f.phase;
    r->cycle = f.cycle;
    r->pre_req_done = f.pre_req_done;
    r->remaining_ms = f.remaining_ms;
    r->running = f.running ? 1u : 0u;
    r->end_ms = f.end_ms;
    refresh_today_date(r);

    /* If we loaded a running timer without an active resident (e.g. cold restore), catch up by deadline */
    if (r->running) {
        u64 now = soft_now_ms();
        if (now >= f.save_ms && r->end_ms >= f.save_ms) {
            /* Same boot session: advance any missed phases up to now */
            for (int guard = 0; guard < 16 && now >= r->end_ms; guard++) {
                if (r->phase == PH_FOCUS || r->phase == PH_PICKUP) {
                    if (r->today_pomo < 999u) r->today_pomo++;
                    if (r->cycle >= r->cycles) {
                        r->phase = PH_LONG; r->sets++;
                        r->end_ms += (u64)r->long_min * 60000u;
                    } else {
                        r->phase = PH_SHORT; r->cycle++;
                        r->end_ms += (u64)r->short_min * 60000u;
                    }
                    r->pre_req_done = 0u;
                } else if (is_break_phase(r->phase)) {
                    if (r->phase == PH_LONG) r->cycle = 1u;
                    r->phase = PH_FOCUS;
                    r->end_ms += (u64)r->work_min * 60000u;
                    r->pre_req_done = 0u;
                } else {
                    r->running = 0u;
                    break;
                }
            }
            if (r->running && r->phase == PH_FOCUS && r->end_ms > now && (r->end_ms - now) <= (u64)r->pickup_sec * 1000u) {
                r->phase = PH_PICKUP;
            }
            r->remaining_ms = (r->end_ms > now) ? (u32)(r->end_ms - now) : 0u;
        } else {
            /* Watch rebooted (soft_now_ms reset): pause gracefully at saved remaining time */
            r->running = 0u;
            u32 max_ms = phase_total_ms(r, r->phase);
            if (r->remaining_ms > max_ms) r->remaining_ms = max_ms;
        }
    }
    return 1;
}

#endif
