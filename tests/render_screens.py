# -*- coding: utf-8 -*-
# SPDX-License-Identifier: Apache-2.0
"""render_screens.py: Render real LVGL screenshots of lofi-pomodoro.f3x using the Fit3 firmware's own software renderer in Unicorn."""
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

from unicorn.arm_const import UC_ARM_REG_R1
from screenshot import Screen, children
from probe_lvgl import A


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
OUT_DIR = os.path.join(LOFI_DIR, "screens")
REC = 0x200fb4e4 + 0x10 * 0x30
SOFT_TMR_TABLE = 0x2010cbb0


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    s = Screen(IMG, os.path.join(LOFI_DIR, "no_watch_fonts"))
    e = s.e
    s.seed_txt()

    now_ms = [1_000_000]
    ble_on = [1]
    playstate = [2]
    rtc = [0, 0, 15, 21, 14, 12, 2026, 1, 0]

    # Fake FS for hub's /user/hub/a00.f3x and /user/lofi.sav
    files = {"/user/hub/a00.f3x": open(F3X_PATH, "rb").read()}
    fstate = {"mode": None, "path": None, "buf": b"", "pos": 0}

    def fopen(em):
        path = e.cstr(em.arg(0)); mode = e.cstr(em.arg(1))
        fstate["path"] = path
        if mode == "r":
            if path not in files: return 0xfffffffe
            fstate["mode"] = "r"; fstate["buf"] = files[path]; fstate["pos"] = 0; return 7
        fstate["mode"] = "w"; fstate["buf"] = b""; return 7
    def fread(em):
        n = min(em.arg(2), len(fstate["buf"]) - fstate["pos"])
        e.write(em.arg(1), fstate["buf"][fstate["pos"]:fstate["pos"] + n])
        fstate["pos"] += n; return n
    def fwrite(em):
        fstate["buf"] += e.read(em.arg(1), em.arg(2)); return em.arg(2)
    def fclose(em):
        if fstate["mode"] == "w": files[fstate["path"]] = fstate["buf"]
        return 0

    e.hook(0x2c0c575c, fopen); e.hook(0x2c142dcc, fread); e.hook(0x2c142ee0, fwrite); e.hook(0x2c142c24, fclose)
    e.hook(0x2c1435e0, lambda em: 0)  # mkdir_p

    # Hook BES1502x ROM libc memset (0x2c2bd8f8) & memcpy (0x2c2be678, 0x2c2bd9e8) which live in unmapped boot ROM!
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

    # Zero soft timer table & hook RTOS primitives
    e.write(SOFT_TMR_TABLE, bytes(30 * 0x18))
    e.w32(0x2010ce80, 0x20001234); e.w32(0x2010ce84, 0)
    def soft_now(em):
        em.uc.reg_write(UC_ARM_REG_R1, (now_ms[0] >> 32) & 0xffffffff)
        return now_ms[0] & 0xffffffff
    e.hook(0x2c14abbc, soft_now)
    e.hook(0x2c2bd928, lambda em: 0); e.hook(0x2c2be458, lambda em: 0)
    def rtc_get(em):
        for i, v in enumerate(rtc): e.w32(em.arg(0) + 4 * i, v)
        return 0
    e.hook(0x2c0cb8f4, rtc_get)
    e.hook(0x2c0c4ff8, lambda em: 1)
    e.hook(0x2c0e6ef4, lambda em: ble_on[0])
    e.hook(0x2c114c70, lambda em: 0)
    def music_get(em):
        e.write(em.arg(0), bytes([playstate[0]]) + bytes(0x24f)); return 1
    e.hook(0x2c141054, music_get)
    e.hook(0x2c1410fc, lambda em: 0)
    def music_pp(em):
        if em.arg(0) == 1 and ble_on[0]: playstate[0] = 2 if playstate[0] == 3 else 3
        return 0
    e.hook(0x2c1410b2, music_pp)

    # 1. Open hub once so host_register() fills window 0x10 record
    hub_scr = e.call(0x2c1ecc64, 0, 0, max_insns=50_000_000)
    create_fn = e.u32(REC + 0x1c) & ~1
    e.call(A["obj_del"], hub_scr, max_insns=50_000_000)

    # 2. Open lofi.f3x from slot 0 via real hub loader
    scr = e.call(create_fn, 0x100, max_insns=50_000_000)
    s.show(scr)

    def utf8_text(o):
        p = e.u32(o + 0x2c)
        return e.read(p, 256).split(b"\0")[0].decode("utf-8", "replace")
    def labels_of(o):
        out = []
        for c in children(e, o):
            if e.u32(c) == A["label_class"]: out.append(c)
            out += labels_of(c)
        return out
    def find_btn(txt):
        for o in children(e, scr):
            for l in labels_of(o):
                if utf8_text(l) == txt: return o
        raise AssertionError(f"Button {txt!r} not found")
    def click(o):
        e.call(A["event_send"], o, 7, 0, max_insns=400_000_000)
    def fire_soft():
        e.call(0x2c14aca4, max_insns=20_000_000)
    def shot(name):
        s.tick += 260
        e.call(0x2c28a46c, max_insns=4_000_000_000)  # run LVGL timers (animates room & refreshes)
        e.call(0x2c2782a8, scr)                       # invalidate full screen
        s.tick += 30
        e.call(0x2c28a46c, max_insns=4_000_000_000)   # flush full framebuffer
        path = os.path.join(OUT_DIR, name + ".png")
        s.png(path, scale=2)
        print("wrote", path, f"(flushes={s.flushes})")

    ico = lambda cp: chr(cp)
    PLAY, PAUSE, SKIP, GEAR = ico(0xf5b0), ico(0xf8ae), ico(0xe893), ico(0xe713)
    shot("1_idle")
    click(find_btn(PLAY)); now_ms[0] += 60 * 1000; shot("2_focus_start")
    now_ms[0] += 24 * 60 * 1000; fire_soft(); now_ms[0] += 5 * 60 * 1000; fire_soft()
    now_ms[0] += (17 * 60 + 18) * 1000; shot("3_focus")
    now_ms[0] += (7 * 60 + 37) * 1000; fire_soft(); shot("4_pickup")
    now_ms[0] += 5000; fire_soft(); now_ms[0] += 45 * 1000
    for _ in range(40): s.tick += 80; e.call(0x2c28a46c, max_insns=4_000_000_000)
    shot("5_break")
    click(find_btn(PAUSE)); shot("6_pause"); click(find_btn(PLAY)); ble_on[0] = 0; click(find_btn(SKIP)); shot("7_no_phone"); ble_on[0] = 1
    for _ in range(3): click(find_btn(SKIP))
    now_ms[0] += 200 * 1000; shot("8_long")
    click(find_btn(GEAR)); shot("9_settings")


if __name__ == "__main__":
    main()
