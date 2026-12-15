# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""test_lofi.py: Full emulator verification of lofi-pomodoro.f3x inside the Fit3 hub
with real firmware LVGL, real firmware soft-timer table/dispatcher (0x2c14ae34 / 0x2c14aee4 / 0x2c14aca4),
and strict Unicorn memory/execution traps on freed .f3x code & State blocks to prove resident safety."""
import os
import struct
import sys
import tempfile

LOFI_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def _find_toolkit():
    for c in (
        os.environ.get("FIT3_TOOLKIT", ""),
        os.path.join(os.path.dirname(LOFI_DIR), "fit3-toolkit"),
        os.path.join(os.path.dirname(LOFI_DIR), "toolkit"),
        os.path.join(os.path.dirname(os.path.dirname(LOFI_DIR)), "fit3-toolkit"),
        os.path.join(os.path.dirname(os.path.dirname(LOFI_DIR)), "toolkit"),
    ):
        if c and os.path.isdir(os.path.join(c, "src", "emu")):
            return c
    raise SystemExit("Set FIT3_TOOLKIT=/path/to/fit3-toolkit")


TK_DIR = _find_toolkit()
sys.path.insert(0, os.path.join(TK_DIR, "src", "emu"))
sys.path.insert(0, os.path.join(TK_DIR, "src", "firmware"))

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1
from rig import Rig as _Rig, A, BACK


def _find_hub_main():
    for c in (
        os.environ.get("FIT3_HUB_MAIN", ""),
        os.path.join(os.path.dirname(LOFI_DIR), "fit3-modcore", "build", "main-hub.bin"),
    ):
        if c and os.path.isfile(c):
            return c
    pkg = os.environ.get("FIT3_HUB_PKG", "")
    if not pkg:
        for cand in (
            os.path.join(LOFI_DIR, "local", "hub.bin"),
            os.path.join(os.path.dirname(os.path.dirname(LOFI_DIR)), "firmware", "hub.bin"),
        ):
            if os.path.isfile(cand):
                pkg = cand
                break
    if pkg and os.path.isfile(pkg):
        import fwd
        out = os.path.join(tempfile.gettempdir(), "fit3_lofi_hub_main.bin")
        open(out, "wb").write(fwd.Package.load(pkg).raw(fwd.MAIN))
        return out
    raise SystemExit("Set FIT3_HUB_PKG=/path/to/hub.bin or FIT3_HUB_MAIN=/path/to/main-hub.bin")


IMG = _find_hub_main()
F3X_PATH = os.path.join(LOFI_DIR, "lofi-pomodoro.f3x")
REC = 0x200fb4e4 + 0x10 * 0x30
SOFT_TMR_TABLE = 0x2010cbb0
SOFT_TMR_SLOTS = 30
SOFT_TMR_STRIDE = 0x18


SEQ_OFF, BUSY_OFF = 0x464, 0x460          # offsetof(ResBlock, seq / busy)
PLAY, PAUSE, SKIP, RESET, GEAR = "\uf5b0", "\uf8ae", "\ue893", "\ue72c", "\ue713"


class LofiRig(_Rig):
    def __init__(self, use_psram=True):
        super().__init__(IMG)
        e = self.e
        self.use_psram = use_psram
        if use_psram:
            # Match real Galaxy Fit3 heap[2] (app_malloc) in PSRAM: 0x3cd0e4e4..0x3ce4e5e4 (8-byte aligned blocks)
            e.uc.mem_map(0x3c000000, 0x01000000)
            self.heap_next = 0x3cd0e500
        self.now_ms = 1_000_000  # 64-bit firmware soft-timer clock (ms)
        self.rtc = [0, 30, 15, 21, 14, 12, 2026, 1, 0]  # [ms, s, m, h, day, mon, year, wday, 0]
        self.ble_on = 1
        self.playstate = 2  # 2 = PAUSED, 3 = PLAYING
        self.music_log = []
        self.msg_log = []
        self.hw_timer_ms = None
        self.uaf_violations = []
        self.dead_ranges = []
        self.dead_hooks = []

        # Zero out firmware soft-timer table & static handles
        e.write(SOFT_TMR_TABLE, bytes(SOFT_TMR_SLOTS * SOFT_TMR_STRIDE))
        e.w32(0x2010ce80, 0x20001234)  # _g_staticTimerID != 0 so 0x2c14ac1c schedules HW timer
        e.w32(0x2010ce84, 0)           # g_TIMERMutex = NULL (lock/unlock become safe no-ops)

        # Hook ONLY RTOS primitives beneath the REAL firmware timer code (0x2c14ae34, 0x2c14aee4, 0x2c14aca4, 0x2c14ac1c):
        e.hook(0x2c14abbc, self._soft_now_ms)
        e.hook(0x2c2bd928, self._hw_tmr_stop)
        e.hook(0x2c2be458, self._hw_tmr_start)

        # Hook RTC, wake msg_post, BLE connection, and music remote APIs:
        e.hook(0x2c0cb8f4, self._rtc_get)
        e.hook(0x2c0c4ff8, self._msg_post)
        e.hook(0x2c0e6ef4, lambda em: self.ble_on)
        e.hook(0x2c114c70, self._music_sub)
        e.hook(0x2c141054, self._music_get)
        e.hook(0x2c1410fc, self._music_req)
        e.hook(0x2c1410b2, self._music_pp)

        # Wrap app_free so we can poison & trap freed blocks (especially .f3x code & State)
        e.hook(0x2c0eb018, self._free)

        # Hook BES1502x ROM memset/memcpy (not in flash dump)
        def rom_memset(em):
            dst, val, n = em.arg(0), em.arg(1) & 0xff, em.arg(2)
            if n: e.write(dst, bytes([val]) * n)
            return dst
        def rom_memcpy(em):
            dst, src, n = em.arg(0), em.arg(1), em.arg(2)
            if n: e.write(dst, e.read(src, n))
            return dst
        e.hook(0x2c2bd8f8, rom_memset)
        e.hook(0x2c2be678, rom_memcpy)
        e.hook(0x2c2bd9e8, rom_memcpy)

    def _soft_now_ms(self, em):
        # u64 return in r0 (low) and r1 (high)
        lo = self.now_ms & 0xFFFFFFFF
        hi = (self.now_ms >> 32) & 0xFFFFFFFF
        em.uc.reg_write(UC_ARM_REG_R1, hi)
        return lo

    def _hw_tmr_stop(self, em):
        self.hw_timer_ms = None
        return 0

    def _hw_tmr_start(self, em):
        self.hw_timer_ms = em.arg(1)
        return 0

    def _rtc_get(self, em):
        out = em.arg(0)
        for i, v in enumerate(self.rtc):
            em.w32(out + 4 * i, v)
        return 0

    def _msg_post(self, em):
        self.msg_log.append((em.arg(0), em.arg(1), em.arg(2), em.arg(3)))
        return 1

    def _music_sub(self, em):
        self.music_log.append(("sub", em.arg(0)))
        return 0

    def _music_get(self, em):
        buf = em.arg(0)
        ok_addr = (0x3c000000 <= buf < 0x3d000000) if self.use_psram else (0x20000000 <= buf < 0x207f0000)
        assert ok_addr, f"music_get buf looks like stack/bad addr: {hex(buf)}"
        em.write(buf, bytes([self.playstate]) + bytes(0x250 - 1))
        self.music_log.append(("get", self.playstate))
        return 1

    def _music_req(self, em):
        self.music_log.append(("req",))
        return 0

    def _music_pp(self, em):
        ev = em.arg(0)
        self.music_log.append(("pp", ev))
        # Realistic phone behavior: toggle playstate on key release (ev == 1) when BLE is connected
        if ev == 1 and self.ble_on:
            self.playstate = 2 if self.playstate == 3 else 3
        return 0

    def _free(self, em):
        ptr = em.arg(0)
        self.freed.append(ptr)
        if ptr in self.sizes:
            sz = self.sizes[ptr]
            # Poison freed memory with 0xDE and flush Unicorn TB cache
            em.write_code(ptr, bytes([0xDE]) * sz)
            # Install strict execution & data access traps on freed memory
            def on_uaf_code(uc, addr, size, _):
                self.uaf_violations.append(("EXEC", hex(addr), hex(ptr)))
            def on_uaf_mem(uc, access, addr, size, val, _):
                kind = "READ" if access == UC_HOOK_MEM_READ else "WRITE"
                self.uaf_violations.append((kind, hex(addr), hex(ptr)))
            h1 = em.uc.hook_add(UC_HOOK_CODE, on_uaf_code, begin=ptr, end=ptr + sz - 1)
            h2 = em.uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, on_uaf_mem, begin=ptr, end=ptr + sz - 1)
            self.dead_ranges.append((ptr, sz))
            self.dead_hooks.extend((h1, h2))
        return 0

    def utf8_text(self, o):
        p = self.e.u32(o + 0x2c)
        raw = self.e.read(p, 256).split(b"\0")[0]
        return raw.decode("utf-8", "replace")

    def all_utf8(self, o):
        return [self.utf8_text(l) for l in self.labels(o)]

    def open_hub(self):
        scr = super().create()
        self.hub = (scr, self.win)
        self.rows = self.children(self.children(scr)[1])
        return scr

    def open_lofi_from_hub(self, slot=0):
        """Open installed .f3x via the real hub's host_create(0x100 + slot)."""
        create_fn = self.e.u32(REC + 0x1c) & ~1
        scr = self.e.call(create_fn, 0x100 + slot, max_insns=50_000_000)
        self.e.w32(REC + 0x10, scr)
        self.e.call(self.e.u32(REC + 0x24) & ~1, 0, 0, 0)
        self.scr = scr
        self.win = self.e.u32(scr + 0x10)
        self.state = self.e.u32(self.win + 16)
        self.f3x_blk = self.e.u32(self.win + 20)
        assert self.state != 0, "lofi_create failed!"
        assert self.f3x_blk != 0, "f3x block not loaded!"
        return scr

    def click(self, o):
        self.e.call(A["event_send"], o, 7, 0, max_insns=200_000_000)

    def find_timer(self):
        st = self.e.u32(self.win + 16)
        for off in range(0, self.sizes[st], 4):
            v = self.e.u32(st + off)
            if 0x20000000 <= v < 0x20800000 and v % 4 == 0:
                try:
                    cb = self.e.u32(v + 8)
                    in_code = (0x2c3a0524 <= (cb & ~1) < 0x2c3b0000 or 0x20000000 <= cb < 0x20800000 or 0x3c000000 <= cb < 0x3d000000)
                    if in_code and self.e.u32(v + 12) == st: return v
                except Exception: pass
        raise AssertionError("timer not found")

    def timer_cb(self):
        t = self.find_timer(); self.e.call(self.e.u32(t + 8), t, max_insns=200_000_000)

    def gesture(self, d):
        self.gest = d; self.e.call(A["event_send"], self.scr, 12, 0, max_insns=200_000_000)

    def close_lofi(self):
        """Simulate closing the app window (e.g. side key to watch face or back gesture)."""
        self.freed.clear()
        self.e.call(A["obj_del"], self.scr, max_insns=50_000_000)
        self.e.w32(REC + 0x10, 0)

    def fire_soft_timers(self):
        """Run the REAL firmware soft-timer dispatcher 0x2c14aca4!"""
        self.e.call(0x2c14aca4, max_insns=10_000_000)

    def active_soft_timers(self):
        out = []
        for i in range(SOFT_TMR_SLOTS):
            base = SOFT_TMR_TABLE + i * SOFT_TMR_STRIDE
            cb = self.e.u32(base + 0x14)
            if cb:
                mode = self.e.u8(base)
                dl = struct.unpack("<Q", self.e.read(base + 8, 8))[0]
                per = self.e.u32(base + 0x10)
                out.append((i, hex(cb), mode, dl, per))
        return out

    def find_btn(self, label_text):
        """Find the button box whose child label has the given UTF-8 text."""
        for obj in self.children(self.scr):
            for l in self.labels(obj):
                if self.utf8_text(l) == label_text:
                    return obj
        raise AssertionError(f"Button {label_text!r} not found in {self.all_utf8(self.scr)}")

    def find_overlay_children(self):
        # Overlay is the last box child of root/scr
        kids = self.children(self.scr)
        ov = kids[-1]
        return ov, self.children(ov)

    def lofi_tick(self):
        """Run the app's LVGL 250ms timer callback."""
        self.tick += 250
        self.timer_cb()


def main():
    assert os.path.exists(IMG), f"Missing {IMG}"
    assert os.path.exists(F3X_PATH), f"Missing {F3X_PATH}"

    res = []
    def ok(name, cond, obs=""):
        res.append(bool(cond))
        print(f"{'PASS' if cond else 'FAIL'} {name}" + (f" -> {obs}" if obs != "" else ""))
        if not cond:
            print("  !!! CHECK FAILED !!!")

    r = LofiRig(use_psram=True)
    r.files["/user/hub/a00.f3x"] = open(F3X_PATH, "rb").read()

    # ---- 0. Inject an orphaned v2 ("RES1") ghost timer in PSRAM and verify v3 kills it on open ----
    ghost_addr = 0x3ce00000
    r.e.write(ghost_addr, struct.pack("<II", 0x4C4F4649, 0x52455331))   # "LOFI", "RES1"
    r.e.write(ghost_addr + 0x455, b"\x01")                              # running = 1
    r.e.w32(SOFT_TMR_TABLE + 5 * SOFT_TMR_STRIDE + 0x14, (ghost_addr + 8) | 1)
    r.e.write(SOFT_TMR_TABLE + 5 * SOFT_TMR_STRIDE + 8, struct.pack("<Q", r.now_ms + 5000))

    # ---- 1. Hub scan & launch of lofi.f3x ----
    r.open_hub()
    hub_names = [r.all_utf8(row) for row in r.rows]
    ok("Hub recognizes installed lofi.f3x", ["Lofi Pomodoro"] in hub_names, hub_names)

    r.music_log.clear()
    r.open_lofi_from_hub(0)
    ok("PSRAM heap active (0x3cd...) and orphaned v2 RES1 ghost timer cleaned up on open",
       0x3cd00000 <= r.state < 0x3cf00000 and len(r.active_soft_timers()) == 0
       and r.e.u32(ghost_addr) == 0 and r.e.u8(ghost_addr + 0x455) == 0,
       (hex(r.state), r.active_soft_timers(), hex(r.e.u32(ghost_addr))))
    txts = r.all_utf8(r.scr)
    ok("lofi-pomodoro.f3x loads, relocates, creates UI (25:00, Ready?, 0 pomo, round 1 of 4)",
       "25:00" in txts and "Ready?" in txts and "0" in txts and "round 1 of 4" in txts and PLAY in txts, txts[:10])
    ok("Subscribed to phone music updates and queried state on open",
       ("sub", 1) in r.music_log and ("req",) in r.music_log, r.music_log)

    # ---- 2. Start focus & deadline-based clock (survives screen-off jump) ----
    r.calls.clear(); r.music_log.clear()
    r.click(r.find_btn(PLAY))
    txts = r.all_utf8(r.scr)
    ok("Start launches focus without button vibration: button becomes Pause, round 1/4, soft timer armed",
       PAUSE in txts and "Focus" in txts and "round 1 of 4" in txts and len(r.active_soft_timers()) == 1
       and not any(c[0] == "motor" for c in r.calls), (r.active_soft_timers(), r.calls))

    # Simulate screen off for 10 minutes (no LVGL ticks at all, just soft_now_ms advancing)
    r.now_ms += 10 * 60 * 1000
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("Time counts by deadline (10 min jump -> 15:00)", "15:00" in txts, txts[:8])

    # ---- 3. 7 s before focus end: pickup vibration + music state pre-query + wake screen ----
    r.calls.clear(); r.music_log.clear(); r.msg_log.clear()
    # Jump to 24:53 (7s remaining)
    r.now_ms += (15 * 60 - 7) * 1000
    r.fire_soft_timers()
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("7s before focus end: phase Headphones, triple vibration (103), req state, wake LCD (0x502)",
       "Headphones" in txts and "00:07" in txts and ("motor", 103, 1) in r.calls
       and ("req",) in r.music_log and (0x502, 0, 0, 0) in r.msg_log,
       (txts[:8], r.calls, r.music_log, r.msg_log))
    ok("Music NOT toggled yet during 7s pickup", not any(x[0] == "pp" for x in r.music_log), r.music_log)

    # ---- 4. Focus ends -> Short break, +1 pomo, music starts (was PAUSED=2 -> toggle!) ----
    r.calls.clear(); r.music_log.clear(); r.msg_log.clear()
    r.playstate = 2  # phone paused
    r.now_ms += 7000
    r.fire_soft_timers()
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("Focus ends -> Break 05:00, 1 pomo, lofi playing, music started (pp 2 then 1)",
       "Break" in txts and "05:00" in txts and "1" in txts and "lofi playing" in txts
       and r.playstate == 3 and ("pp", 2) in r.music_log and ("pp", 1) in r.music_log,
       (txts[:8], r.playstate, r.music_log))

    # ---- 5. Break ends -> Focus 2/4, music stopped (was PLAYING=3 -> toggle!), DIFFERENT vibration (8) ----
    r.calls.clear(); r.music_log.clear(); r.msg_log.clear()
    # First 5s before break ends -> quiet pre-query
    r.now_ms += (5 * 60 - 5) * 1000
    r.fire_soft_timers()
    ok("5s before break end: quiet music state pre-query, no vibration",
       ("req",) in r.music_log and len(r.calls) == 0, (r.music_log, r.calls))
    r.music_log.clear()
    r.now_ms += 5000
    r.fire_soft_timers()
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("Break ends -> Focus 25:00 (round 2/4), music stopped, distinct vibration (8)",
       "Focus" in txts and "25:00" in txts and "round 2 of 4" in txts
       and r.playstate == 2 and ("pp", 2) in r.music_log and ("pp", 1) in r.music_log
       and ("motor", 8, 1) in r.calls,
       (txts[:8], r.playstate, r.music_log, r.calls))

    # ---- 6. Music ALREADY PLAYING when break starts -> MUST NOT toggle! ----
    r.music_log.clear()
    r.playstate = 3  # already playing!
    r.click(r.find_btn(SKIP))  # skip focus -> short break
    ok("Music ALREADY playing on break start -> play/pause NOT sent",
       not any(x[0] == "pp" for x in r.music_log) and r.playstate == 3 and "Break" in r.all_utf8(r.scr),
       r.music_log)

    # ---- 7. Music ALREADY PAUSED when break ends -> MUST NOT toggle! ----
    r.music_log.clear(); r.calls.clear()
    r.playstate = 2  # user already paused phone!
    r.now_ms += 5 * 60 * 1000
    r.fire_soft_timers()
    r.lofi_tick()
    ok("Music ALREADY paused on break end -> play/pause NOT sent, vibration still fires",
       not any(x[0] == "pp" for x in r.music_log) and r.playstate == 2 and ("motor", 8, 1) in r.calls,
       (r.music_log, r.calls))

    # ---- 8. Phone disconnected -> UI shows 'no phone', timer keeps transitioning without BLE commands ----
    r.ble_on = 0
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("No phone link -> badge 'no phone' appears", "no phone" in txts, txts[:8])
    r.music_log.clear(); r.calls.clear()
    r.now_ms += (25 * 60 - 7) * 1000
    r.fire_soft_timers()
    r.now_ms += 7000
    r.fire_soft_timers()
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    ok("Offline timer still transitions Focus -> Break, vibrates, credits pomo (2), sends NO music cmds",
       "Break" in txts and "2" in txts and ("motor", 103, 1) in r.calls and len(r.music_log) == 0,
       (txts[:8], r.calls, r.music_log))
    r.ble_on = 1  # reconnect phone

    # ---- 9. CRITICAL TEST: Close app mid-focus -> Resident runs on watch face with POISONED & TRAPPED freed .f3x & State! ----
    # Skip break to enter Focus 4/4 (so next break will also test Long Break 15:00!)
    r.click(r.find_btn(SKIP))
    ok("Now in Focus round 4/4 before closing app", "Focus" in r.all_utf8(r.scr) and "round 4 of 4" in r.all_utf8(r.scr), r.all_utf8(r.scr)[:8])

    old_blk = r.f3x_blk
    old_state = r.state
    r.uaf_violations.clear()
    r.music_log.clear()
    r.close_lofi()
    ok("Closing app frees State and .f3x code block, unsubscribes music (0), keeps 1 resident timer",
       old_state in r.freed and old_blk in r.freed and ("sub", 0) in r.music_log and len(r.active_soft_timers()) == 1,
       ([hex(x) for x in r.freed], r.active_soft_timers()))

    # Advance while CLOSED (all of old .f3x and State are filled with 0xDE and trapped!):
    # Step A: 7s before end of 4th focus -> pickup vibration!
    r.calls.clear(); r.music_log.clear(); r.msg_log.clear()
    r.playstate = 2
    r.now_ms += (25 * 60 - 7) * 1000
    r.fire_soft_timers()
    ok("CLOSED app: resident fires 7s pickup alert (103), pre-queries music, wakes LCD, ZERO UAF!",
       ("motor", 103, 1) in r.calls and ("req",) in r.music_log and (0x502, 0, 0, 0) in r.msg_log and len(r.uaf_violations) == 0,
       (r.calls, r.music_log, r.uaf_violations))

    # Step B: 7s later -> 4th focus ends -> LONG BREAK (15 min), music starts, 3rd pomo!
    r.calls.clear(); r.music_log.clear(); r.msg_log.clear()
    r.now_ms += 7000
    r.fire_soft_timers()
    ok("CLOSED app: resident transitions to Long Break, starts phone music (pp 2,1), ZERO UAF!",
       r.playstate == 3 and ("pp", 2) in r.music_log and ("pp", 1) in r.music_log and len(r.uaf_violations) == 0,
       (r.playstate, r.music_log, r.uaf_violations))

    # Step C: Reopen app 3 min into Long Break (loads .f3x at a NEW heap address!), close & reopen again!
    orig_res = r.active_soft_timers()[0][1]
    r.now_ms += 3 * 60 * 1000
    r.open_lofi_from_hub(0)
    reattached_res = r.e.u32(r.state)
    txts = r.all_utf8(r.scr)
    ok("Reopened app reattaches to SAME PSRAM resident (strictly 1 timer): Long Break 12:00, 3 pomo, lofi playing, ZERO UAF!",
       "Long Break" in txts and "12:00" in txts and "3" in txts and "lofi playing" in txts
       and r.f3x_blk != old_blk and len(r.active_soft_timers()) == 1
       and hex((reattached_res + 8) | 1) == orig_res and len(r.uaf_violations) == 0,
       (txts[:8], hex(r.f3x_blk), hex(old_blk), hex(reattached_res), orig_res, r.active_soft_timers(), r.uaf_violations))

    # Close and reopen one more time mid-break, then let break end -> MUST send play/pause EXACTLY ONCE (not twice!)
    r.close_lofi()
    r.open_lofi_from_hub(0)
    ok("Second close/reopen keeps strictly 1 resident timer (no duplicate ghost!)",
       len(r.active_soft_timers()) == 1 and r.e.u32(r.state) == reattached_res,
       (r.active_soft_timers(), hex(r.e.u32(r.state)), hex(reattached_res)))

    # Step D: Finish Long Break -> cycle resets to 1/4, play/pause sent EXACTLY ONCE!
    r.calls.clear(); r.music_log.clear()
    r.now_ms += 12 * 60 * 1000
    r.fire_soft_timers()
    r.lofi_tick()
    txts = r.all_utf8(r.scr)
    pp_cmds = [x for x in r.music_log if x[0] == "pp"]
    ok("Long break ends -> back to Focus round 1/4, music paused with SINGLE pp (2,1), vibration (8)",
       "Focus" in txts and "round 1 of 4" in txts and r.playstate == 2
       and pp_cmds == [("pp", 2), ("pp", 1)] and ("motor", 8, 1) in r.calls,
       (txts[:8], r.playstate, pp_cmds, r.calls))

    # Step E: Close while running, reopen, Pause -> 0 soft timers remain; advancing time NEVER wakes screen!
    r.close_lofi()
    r.open_lofi_from_hub(0)
    r.click(r.find_btn(PAUSE))
    r.close_lofi()
    r.calls.clear(); r.msg_log.clear(); r.music_log.clear()
    r.now_ms += 60 * 60 * 1000
    r.fire_soft_timers()
    ok("Close -> reopen -> Pause -> close leaves 0 soft timers and NEVER wakes watch later",
       len(r.active_soft_timers()) == 0 and len(r.msg_log) == 0 and len(r.calls) == 0,
       (r.active_soft_timers(), r.msg_log, r.calls))
    r.open_lofi_from_hub(0)
    r.click(r.find_btn(PLAY))

    # ---- 10. Pause & Resume during break toggles music properly ----
    r.click(r.find_btn(SKIP))  # jump to Short Break (music starts -> playstate 3)
    ok("Skip to break starts music", r.playstate == 3)
    r.now_ms += 2000  # past 1.2s debounce
    r.music_log.clear()
    r.click(r.find_btn(PAUSE))
    ok("Pause during break pauses phone music & stops soft timer",
       "Paused" in r.all_utf8(r.scr) and r.playstate == 2 and len(r.active_soft_timers()) == 0,
       (r.all_utf8(r.scr)[:8], r.playstate, r.active_soft_timers()))
    r.now_ms += 2000
    r.click(r.find_btn(PLAY))
    ok("Resume during break resumes phone music & re-arms soft timer",
       "Break" in r.all_utf8(r.scr) and r.playstate == 3 and len(r.active_soft_timers()) == 1,
       (r.all_utf8(r.scr)[:8], r.playstate))

    # ---- 11. Reset with two-step confirmation ----
    r.click(r.find_btn(RESET))
    ok("Reset asks first ('reset?') without resetting",
       "reset?" in r.all_utf8(r.scr) and "Break" in r.all_utf8(r.scr), r.all_utf8(r.scr)[:12])
    r.now_ms += 3000
    r.lofi_tick()
    ok("Confirmation expires after 2.5 s", "reset?" not in r.all_utf8(r.scr))
    r.now_ms += 2000
    r.click(r.find_btn(RESET))
    r.click(r.find_btn(RESET))
    txts = r.all_utf8(r.scr)
    ok("Second tap resets to IDLE (25:00, Ready?), stops music, keeps today's 3 pomo",
       "25:00" in txts and "Ready?" in txts and "3" in txts and r.playstate == 2 and len(r.active_soft_timers()) == 0,
       (txts[:10], r.playstate))

    # ---- 12. Settings overlay, changing durations, back gesture, rare small save ----
    r.calls.clear()
    r.click(r.find_btn(GEAR))
    ov, ov_kids = r.find_overlay_children()
    ok("Settings overlay opens silently", not r.hidden(ov) and "Done" in r.all_utf8(ov) and not any(c[0] == "motor" for c in r.calls), (r.all_utf8(ov), r.calls))
    # Row 0 (Focus): minus button is child index 2 (title=0, row0_bg=1, minus0=2, plus0=3, name0=4, val0=5)
    r.click(ov_kids[2])  # Focus 25 -> 30
    r.click(ov_kids[2 + 4])  # Short 5 -> 6
    r.click(ov_kids[1 + 8])  # Long 15 -> 10
    r.click(ov_kids[1 + 12])  # Cycles 4 -> 3
    ov_t = r.all_utf8(ov)
    ok("Settings updated silently: 30 min, 6 min, 10 min, 3",
       "30 min" in ov_t and "6 min" in ov_t and "10 min" in ov_t and "3" in ov_t and not any(c[0] == "motor" for c in r.calls), (ov_t, r.calls))
    # Back gesture closes settings first (does not leave app)
    r.calls.clear()
    r.gesture(2)
    ok("Back gesture closes settings overlay without leaving app",
       r.hidden(ov) and not any(c[0] == "wm_open" for c in r.calls) and "30:00" in r.all_utf8(r.scr),
       (r.hidden(ov), r.calls, r.all_utf8(r.scr)[:8]))

    # Check debounced save: write happens after 3s, size <= 128 B
    nw = len(r.writes)
    r.now_ms += 4000
    r.lofi_tick()
    sv = r.files.get("/user/lofi.sav")
    ok("Save file written after 3s, small size (<= 128 B)",
       sv is not None and len(r.writes) == nw + 1 and len(sv) <= 128,
       f"len={len(sv) if sv else None} B, writes_delta={len(r.writes) - nw}")

    # ---- 12b. Focus means silence: music that already plays is paused at the start ----
    r.playstate = 3; r.now_ms += 5000; r.music_log.clear()
    r.click(r.find_btn(PLAY))
    ok("Starting a focus while music plays pauses it", r.playstate == 2 and "Focus" in r.all_utf8(r.scr), r.music_log)
    r.click(r.find_btn(PAUSE)); r.click(r.find_btn(RESET)); r.click(r.find_btn(RESET))
    # ---- 12c. The interface never waits for the timer thread (seq left odd = the thread was pre-empted in the middle) ----
    res_blk = r.e.u32(r.state); raw = r.e.read(res_blk, 0x700); seq_at = None
    r.click(r.find_btn(PLAY))
    blk = r.e.u32(r.state); mb = blk + SEQ_OFF
    old = r.e.u32(mb); r.e.w32(mb, old | 1)
    try: r.lofi_tick(); fine = True
    except Exception as ex: fine = repr(ex)
    r.e.w32(mb, old)
    ok("Interface does not hang when the timer thread is interrupted half-way", fine is True, fine)
    # ---- 12d. Closed from the interface while the timer code runs: its block is not freed ----
    r.click(r.find_btn(PAUSE)); r.e.write(blk + BUSY_OFF, b"\1"); r.close_lofi()
    ok("Block of a running timer callback is never freed", blk not in r.freed, [hex(x) for x in r.freed])
    r.open_lofi_from_hub(0); r.click(r.find_btn(RESET)); r.click(r.find_btn(RESET))

    # ---- 13. Closing while IDLE frees ResBlock too, and new day resets today_pomo ----
    r.close_lofi()
    ok("Closing while IDLE frees ResBlock and leaves 0 soft timers",
       len(r.active_soft_timers()) == 0 and len(r.freed) >= 5,
       (len(r.active_soft_timers()), len(r.freed)))

    # Reopen on same day -> settings (30:00) and 3 pomo restored from /user/lofi.sav
    r.open_lofi_from_hub(0)
    txts = r.all_utf8(r.scr)
    ok("Reopen restores saved settings (30:00) and today's 3 pomo",
       "30:00" in txts and "3" in txts, txts[:10])
    r.close_lofi()

    # Reopen next day (2026-12-15) -> settings kept (30:00), today_pomo resets to 0!
    r.rtc[4] = 15
    r.open_lofi_from_hub(0)
    txts = r.all_utf8(r.scr)
    ok("Next day in RTC resets today's counter to 0 while keeping settings (30:00)",
       "30:00" in txts and "0" in txts, txts[:10])
    r.close_lofi()

    ok("ZERO use-after-free accesses across the entire test run", len(r.uaf_violations) == 0, r.uaf_violations)

    # ---- 14. Quick SRAM emulator-mode sanity check (0x20600000 heap) ----
    rs = LofiRig(use_psram=False)
    rs.files["/user/hub/a00.f3x"] = open(F3X_PATH, "rb").read()
    rs.open_hub(); rs.open_lofi_from_hub(0); rs.click(rs.find_btn(PLAY))
    s_res = rs.e.u32(rs.state); rs.close_lofi(); rs.open_lofi_from_hub(0)
    ok("Default SRAM emulator heap also reattaches cleanly to resident",
       rs.e.u32(rs.state) == s_res and len(rs.active_soft_timers()) == 1,
       (hex(rs.e.u32(rs.state)), hex(s_res), rs.active_soft_timers()))

    passed = sum(res)
    print(f"\n=== RESULT: {passed}/{len(res)} PASSED ===")
    return 0 if all(res) else 1


if __name__ == "__main__":
    sys.exit(main())
