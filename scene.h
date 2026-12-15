/* SPDX-License-Identifier: Apache-2.0 */
/* scene.h: the room, painted by the watch itself into one RGB565 picture (256 x 300): sky, city, window sill, desk, the light of the lamp, then the sprites of lofi_art.h.
 * No floats, no 64-bit maths. Repainted only when the phase changes or a new window lights up in the city. */
#ifndef LOFI_SCENE_H
#define LOFI_SCENE_H
#define SC_W 256
#define SC_H 300
#define SC_BYTES (SC_W * SC_H * 2)
#define GLASS_H 230                                                      /* the window glass: rows 0..229 */
#define DESK_Y 268
enum { MOOD_IDLE, MOOD_FOCUS, MOOD_PICKUP, MOOD_SHORT, MOOD_LONG, MOOD_PAUSE, NMOOD };
#define N_LIGHTS 16

typedef struct { u8 top[3], mid[3], low[3], amb[3], lamp, city; } Mood;   /* sky colours, ambient light (per channel, 255 = full), strength of the lamp, all city lights on */
H const Mood MOODS[NMOOD] = {
    { {12,13,32}, {34,33,74}, {84,74,128},   {150,150,185}, 150, 0 },
    { { 8, 9,24}, {25,26,60}, {62,58,108},   {128,130,170}, 205, 0 },
    { {14,12,30}, {44,36,74}, {112,82,120},  {160,150,170}, 235, 0 },
    { {38,32,74}, {92,76,134}, {206,154,176}, {225,212,228}, 255, 1 },
    { {44,28,62}, {128,74,104}, {240,164,124}, {232,208,206}, 255, 1 },
    { {10,10,18}, {24,24,38}, {46,44,62},    { 92, 94,122},   0, 0 },
};
/* buildings: x, width, height above the bottom of the glass; the far row first */
H const u8 FAR_B[][3] = { {0,38,62}, {38,34,46}, {72,44,58}, {116,32,48}, {148,36,60}, {184,36,50}, {220,36,72} };
H const u8 NEAR_B[][3] = { {0,26,34}, {30,34,40}, {70,30,26}, {104,36,42}, {144,30,30}, {178,40,38}, {222,34,34} };
/* lights: x, height above the bottom, radius, 0 cream / 1 peach */
H const u8 LIGHTS[N_LIGHTS][4] = { {84,47,3,0}, {118,32,3,0}, {160,49,3,1}, {128,18,3,1}, {102,48,2,0}, {46,30,3,0}, {237,60,3,0}, {172,42,2,0}, {82,16,3,1}, {112,10,2,0}, {154,18,3,0}, {196,28,3,1}, {93,34,2,1}, {140,40,2,0}, {13,50,3,0}, {170,12,2,1} };

H u32 u8mix(u32 a, u32 b, u32 t) { return (a * (255u - t) + b * t + 127u) / 255u; }
H i32 iabs(i32 v) { return v < 0 ? -v : v; }
/* 8 x 8 ordered dither, 0..63 */
H u32 bayer(u32 x, u32 y) {
    u32 q = x ^ y;
    return (q & 1u) << 5 | (y & 1u) << 4 | (q & 2u) << 2 | (y & 2u) << 1 | (q & 4u) >> 1 | (y & 4u) >> 2;
}
H u16 pack565(const u32 *c, u32 x, u32 y) {
    u32 t = bayer(x, y), r = c[0] + (t >> 3), g = c[1] + (t >> 4), b = c[2] + (t >> 3);
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (u16)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
}
H void unpack565(u16 v, u32 *c) { c[0] = (u32)(v >> 11) * 255u / 31u; c[1] = (u32)(v >> 5 & 63u) * 255u / 63u; c[2] = (u32)(v & 31u) * 255u / 31u; }

/* the cone of the lamp, 0..255: its mouth is at (200, 197) and looks down and to the left */
H u32 lamp_light(i32 x, i32 y) {
    i32 dx = x - 200, dy = y - 194, dot = (dy * 243 - dx * 78) / 256;
    if (dot <= 0) return 0;
    i32 ax = iabs(dx), ay = iabs(dy), d = (ax > ay ? ax + ay * 3 / 8 : ay + ax * 3 / 8);
    if (d >= 168) return 0;
    i32 f = 255 - d * 255 / 168, e = dot * 256 / (d + 1) - 118;           /* e: how far inside the cone */
    if (e <= 0) return 0;
    if (e < 90) f = f * e / 90;
    return (u32)f;
}

H void blend_px(u16 *px, i32 x, i32 y, const u32 *c, u32 a) {
    if (x < 0 || y < 0 || x >= SC_W || y >= SC_H) return;
    u32 o[3]; u16 *p = px + y * SC_W + x;
    unpack565(*p, o);
    for (int i = 0; i < 3; i++) o[i] = u8mix(o[i], c[i], a);
    *p = pack565(o, (u32)x, (u32)y);
}

H void scene_light(u16 *px, int i, u32 a) {
    const u8 *l = LIGHTS[i]; i32 r = l[2], cx = l[0], cy = GLASS_H - 1 - l[1];
    u32 c[3] = { 255, l[3] ? 176u : 222u, l[3] ? 140u : 176u };
    for (i32 y = -r - 2; y <= r + 2; y++) for (i32 x = -r - 2; x <= r + 2; x++) {   /* a blurred spot, like a lit window behind wet glass */
        i32 d2 = x * x + y * y, R = (r + 2) * (r + 2); if (d2 >= R) continue;
        u32 f = (u32)((R - d2) * 2 * 255 / R); if (f > 255u) f = 255u;
        blend_px(px, cx + x, cy + y, c, f * a / 255u);
    }
}

H void scene_sprite(u16 *px, const u8 *rle, const u8 (*pal)[4], i32 w, i32 h, i32 X, i32 Y, const u32 *tint) {
    for (i32 i = 0, end = w * h; i < end;) {
        u32 b = *rle++, n = (b >> 5) + 1u, k = b & 31u; if (n == 8u) n += *rle++;
        for (; n; n--, i++) {
            if (!k) continue;
            const u8 *p = pal[k - 1u]; u32 c[3];
            for (int j = 0; j < 3; j++) c[j] = (u32)p[j] * tint[j] / 255u;
            blend_px(px, X + i % w, Y + i / w, c, p[3]);
        }
    }
}

H void scene_render(u16 *px, int mood, int lit) {
    const Mood *m = &MOODS[mood];
    for (i32 y = 0; y < SC_H; y++) {
        u32 sky[3], half = GLASS_H * 5 / 9, base[3], k;
        for (int i = 0; i < 3; i++) {
            if (y < (i32)half) sky[i] = u8mix(m->top[i], m->mid[i], (u32)y * 255u / half);
            else { k = ((u32)y - half) * 255u / (GLASS_H - half); sky[i] = u8mix(m->mid[i], m->low[i], k > 255u ? 255u : k); }
        }
        for (i32 x = 0; x < SC_W; x++) {
            u32 c[3], L = lamp_light(x, y) * m->lamp / 255u, gain;
            if (y < GLASS_H) {                                          /* glass: sky, two rows of houses */
                i32 up = GLASS_H - 1 - y; u32 a = 0;
                for (int i = 0; i < 3; i++) c[i] = sky[i];
                if (up < 98) {
                    for (u32 j = 0; j < sizeof FAR_B / 3; j++) if (x >= FAR_B[j][0] && x < FAR_B[j][0] + FAR_B[j][1] && up < FAR_B[j][2]) a = 1;
                    for (u32 j = 0; j < sizeof NEAR_B / 3; j++) if (x >= NEAR_B[j][0] && x < NEAR_B[j][0] + NEAR_B[j][1] && up < NEAR_B[j][2]) a = 2;
                    /* the houses take the colour of the sky in the middle, darker and bluer; mist near the ground */
                    u32 mist = up < 50 ? (50u - (u32)up) * 2u : 0u, s = a == 2 ? 150u : 205u;
                    if (a) for (int i = 0; i < 3; i++) c[i] = u8mix((u32)m->mid[i] * s / 255u + (i == 2 ? 10u : 0u), m->low[i], mist / (a == 2 ? 2u : 1u));
                }
                gain = L / 5u;                                          /* the lamp hardly lights the street: a reflection in the glass */
                c[0] += 150u * gain / 255u; c[1] += 100u * gain / 255u; c[2] += 50u * gain / 255u;
            } else {
                u32 w[3] = { 255, 196, 128 };
                if (y < GLASS_H + 5)       { base[0] = 34;  base[1] = 34;  base[2] = 48; }      /* frame */
                else if (y < GLASS_H + 10) { base[0] = 132; base[1] = 122; base[2] = 142; }     /* sill, upper side */
                else if (y < GLASS_H + 19) { base[0] = 96;  base[1] = 88;  base[2] = 104; }     /* sill, front */
                else if (y < DESK_Y)       { base[0] = 44;  base[1] = 44;  base[2] = 58; }      /* wall */
                else if (y < SC_H - 10) {                                                       /* desk: wood with long fibres */
                    u32 g = ((u32)(y * 7 + x / 37) * 2654435u >> 12) & 15u; i32 wave = (x + y * 5) % 64; g += (u32)(wave < 32 ? wave : 63 - wave) / 6u;
                    base[0] = 150u + g; base[1] = 102u + g * 3u / 4u; base[2] = 78u + g / 2u;
                } else                     { base[0] = 74;  base[1] = 48;  base[2] = 42; }      /* edge of the desk */
                if (y == DESK_Y || y == GLASS_H + 5) for (int i = 0; i < 3; i++) base[i] += 24u;
                u32 sh = 255u;                                                                  /* soft shadows under the pot, the headphones and the lamp */
                static const u8 SH[3][4] = { {42,30,7,0}, {140,32,7,0}, {220,42,6,0} };
                if (y >= DESK_Y && y < SC_H - 10) for (int j = 0; j < 3; j++) {
                    i32 ex = (x - SH[j][0]) * 64 / SH[j][1], ey = (y - 285) * 64 / SH[j][2], e = ex * ex + ey * ey;
                    if (e < 4096) { u32 q = 110u + (u32)e * 145u / 4096u; if (q < sh) sh = q; }
                }
                if (y >= SC_H - 10) L = L * 2u / 5u;
                for (int i = 0; i < 3; i++) {
                    u32 l = (u32)m->amb[i] * 150u / 255u + w[i] * L / 150u;
                    c[i] = base[i] * l / 255u * sh / 255u; if (c[i] > 255u) c[i] = 255u;
                }
            }
            for (int i = 0; i < 3; i++) if (c[i] > 255u) c[i] = 255u;
            px[y * SC_W + x] = pack565(c, (u32)x, (u32)y);
        }
    }
    for (int i = 0; i < N_LIGHTS; i++) scene_light(px, i, m->city || i < lit ? (mood == MOOD_PAUSE ? 90u : 225u) : 26u);
    if (mood == MOOD_PICKUP) {                                          /* the headphones are asked for: a warm halo */
        u32 w[3] = { 255, 206, 140 };
        for (i32 y = -34; y < 30; y++) for (i32 x = -58; x < 58; x++) { i32 d = x * x * 64 / (58 * 58) + y * y * 64 / (34 * 34); if (d < 64) blend_px(px, 138 + x, 276 + y, w, (u32)(64 - d) * 2u); }
    }
    u32 t[3], on = m->lamp;
    for (int i = 0; i < 3; i++) t[i] = (u32)m->amb[i];
    scene_sprite(px, PLANT_RLE, PLANT_PAL, PLANT_W, PLANT_H, 6, 194, t);
    for (int i = 0; i < 3; i++) t[i] = u8mix(m->amb[i], 255u, mood == MOOD_PICKUP ? 255u : on / 2u);
    scene_sprite(px, PHONES_RLE, PHONES_PAL, PHONES_W, PHONES_H, 112, 264, t);
    for (int i = 0; i < 3; i++) t[i] = u8mix((u32)m->amb[i] * 3u / 4u, 255u, on ? 155u + on * 100u / 255u : 0u);
    scene_sprite(px, LAMP_RLE, LAMP_PAL, LAMP_W, LAMP_H, SC_W - LAMP_W, 149, t);
}
#endif
