# Firmware Notes: BLE Music Remote, Background Soft-Timers & PSRAM Heap (`R390XXU0AZA3`)

Reverse-engineering notes gathered while building Lofi Pomodoro for the Samsung Galaxy Fit3 (`SM-R390`, firmware `R390XXU0AZA3`, main image base `0x2c080000`).

Tags: `[code]` = verified in disassembly; `[watch]` = verified on a live Galaxy Fit3.

---

## 1. Phone Music Remote over BLE `[code]`

Found via the stock media-control window (`0x2c1d8efc`) and test commands (`0x2c142220`):

| Action | Firmware call |
|---|---|
| Play / Pause (**toggle!**) | `0x2c1410b2(2)` (key down), then `0x2c1410b2(1)` (key up) |
| Previous track | `0x2c14109c(2)`, then `0x2c14109c(1)` |
| Next track | `0x2c1410ce(2)`, then `0x2c1410ce(1)` |
| Volume up / down | `0x2c1410e4(2, 1)` up, `0x2c1410e4(3, 1)` down |
| Read cached player state | `0x2c141054(buf)` — `buf` must be `0x250` bytes (**allocate via `app_malloc`, never on stack!**); byte `+0x00` = `PlaybackState` (`3` = `STATE_PLAYING`), `+0x08` duration ms (`u64`), `+0x10` position ms (`u64`), `+0xa4` volume |
| Request fresh state from phone | `0x2c1410fc()` (state), `0x2c14110a()` (capabilities), `0x2c141118()` (volume) |
| Subscribe to player updates | `0x2c114c70(1)` on app open, `0x2c114c70(0)` on app close |
| Check phone BLE link | `0x2c0e6ef4()` (`0` = disconnected, non-zero = connected) |

Because `0x2c1410b2` is a toggle, always query and check `buf[0] == 3` (`STATE_PLAYING`) before toggling so you never accidentally resume music when trying to pause it.

---

## 2. Background Software Timers (Surviving Screen-Off & App Close) `[code, watch]`

- **Start:** `0x2c14ae34(u32 ms, void (*cb)(void), u32 mode, u32 restart, u32 align)`
  - Uses the 30-slot firmware timer table at `0x2010cbb0` (stride `0x18`, callback at `+0x14`, 64-bit deadline ms at `+0x08`).
  - The callback pointer `cb` is the lookup key. `mode == 0` is one-shot; non-zero repeats. Stopping a timer from inside its own callback is safe (dispatcher `0x2c14aca4`).
- **Stop:** `0x2c14aee4(void (*cb)(void))`
- **64-bit monotonic clock (ms):** `0x2c14abbc()`
- **RTC wall clock:** `0x2c0cb8f4(int out[9])` (`[1]` sec, `[2]` min, `[3]` hour, `[4]` day, `[5]` month, `[6]` year, `[7]` weekday)
- **Wake LCD:** `msg_post(0x502, 0, 0, 0)` (`0x2c0c4ff8`) — same event sent by the side key (`0x2c14e9a8`). Verified waking the watch screen from sleep `[watch]`.

### The Heap-Resident Pattern (Avoiding Use-After-Free)

When a `.f3x` app closes (including a short press of the side key back to the watch face), the hub frees the entire `.f3x` code block. Any firmware timer still pointing into the `.f3x` image will jump into freed memory and reboot the watch.

To run a background timer safely across app close/reopen without globals:
1. Allocate a dedicated `ResBlock` via `app_malloc` containing:
   - Two magic words (`"LOFI"`, `"RES2"`),
   - A 4-halfword Thumb-2 trampoline (`subw r0, pc, #12; nop; nop`) that loads `r0 = ResBlock*` and falls straight into:
   - A position-independent copy of `res_entry(ResBlock *r)` (`<= 1024 B`, all firmware calls made through function pointers stored inside `ResBlock` — zero external relocations),
   - Timer state, seqlock `seq`, and `busy` flag.
2. Register `cb = (void*)((u32)&r->tramp[0] | 1)` with `soft_timer_start`.
3. On subsequent app open, scan the 30-slot table at `0x2010cbb0` for a callback whose preceding magic words match `"LOFI"/"RES2"` and reattach to the exact same live `ResBlock`.

---

## 3. Critical Real-Hardware Gotcha: `app_malloc` Lives in PSRAM `[code, watch]`

`app_malloc` (`heap[2]`, heap table copied from flash `0x2c3b25d0` to RAM `0x200f98b4`) allocates from **PSRAM (`0x3cd0e4e4..0x3ce4e5e4`, 1,280 KB)** on a real Galaxy Fit3 — whereas `fit3-toolkit`'s default Unicorn rig (`src/emu/rig.py`) allocates from SRAM (`0x20600000`).

Any address-range check on `app_malloc` pointers (like `find_resident()` validating timer callbacks in `0x2010cbb0`) **must accept PSRAM (`0x3c001000..0x3cf00000`)** on real hardware, not just SRAM. Checking only SRAM passes in the default emulator but fails to find the live resident on a real watch.

Because PSRAM is large (stock code allocates 205 KB–1.3 MB buffers), `.f3x` apps can stay well under the 32 KB file limit while rendering rich full-screen `256x300` RGB565 scenes directly into an `app_malloc` framebuffer at runtime.
