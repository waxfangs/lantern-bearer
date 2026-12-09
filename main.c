/* Lantern Bearer - milestone 1: connection test.
 * Two Bricks on the same Wi-Fi find each other, then both players walk one
 * crypt room together. The Lantern sees faint shapes and eyes in the dark;
 * the Sword sees only what the light touches.
 * The world is drawn in software at 512x384 and scaled up; text and HUD are
 * drawn by SDL at 1024x768. */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include "font_data.h"

#define VERSION "0.3-online"
#define W 512
#define H 384
#define TILE 32
#define MW 16
#define MH 12
#define PORT 47474
#define MAGIC 0x42544E4Cu
#define PROTO 3
#define RGB(c) (0xFF000000u | (uint32_t)(c))

enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y, B_L1, B_R1, B_START, B_SELECT, B_MENU, B_COUNT };
static const char *BNAME[B_COUNT] = { "up","down","left","right","a","b","x","y","l1","r1","start","select","menu" };
enum { LANTERN = 0, SWORD = 1 };
enum { M_TITLE, M_HOSTING, M_SEARCH, M_JOINING, M_PLAY, M_ADDR };

static volatile int running = 1;
static int held[B_COUNT], nintendo_labels = 1, raw_btn[B_COUNT];
static float stick_x, stick_y;
static Uint64 perf0;
static double now_s(void) { return (double)(SDL_GetPerformanceCounter() - perf0) / (double)SDL_GetPerformanceFrequency(); }
static uint32_t now_ms(void) { return (uint32_t)(now_s() * 1000.0); }

/* ---------------- the floor: rooms on a grid ----------------
 * Each room is one screen (16x12 tiles). A floor is 6-9 rooms joined by doors,
 * laid out from a seed so both Bricks build exactly the same floor. */

#define GRID 4
#define MAXR 10
#define ROOM_PW (MW * TILE)
#define ROOM_PH (MH * TILE)
enum { RT_START, RT_FIGHT, RT_QUIET, RT_STAIRS };
enum { D_UP = 1, D_RIGHT = 2, D_DOWN = 4, D_LEFT = 8 };
typedef struct { int gx, gy, type, doors, dist; char t[MH][MW + 1]; } Room;
static Room rooms[MAXR];
static int nrooms, room_at[GRID][GRID], start_room, stairs_room;
static uint32_t built_seed;
static int built_floor = -1;

/* the brazier sits in the start room; these are its spot inside the room */
static const float BRAZ_X = 4.5f * TILE, BRAZ_Y = 2.5f * TILE;
static const float EYES[3][2] = { { 52, 330 }, { 470, 150 }, { 440, 336 } };

static const char *TEMPLATES[4][MH] = {
    { "################", "################", "#..............#", "#..P........P..#", "#..............#", "#.....,........#",
      "#..........,...#", "#..............#", "#..P........P..#", "#.c.........u..#", "#..............#", "################" },
    { "################", "################", "#..............#", "#..............#", "#..P.P....P.P..#", "#..............#",
      "#.........,....#", "#..............#", "#..............#", "#..P.P....P.P..#", "#..............#", "################" },
    { "################", "################", "#..............#", "#.u.P......P.u.#", "#.........,....#", "#..............#",
      "#..............#", "#....,.........#", "#..............#", "#...P......P...#", "#..............#", "################" },
    { "################", "################", "#..............#", "#....P....P....#", "#............,.#", "#..............#",
      "#.,............#", "#..............#", "#....P....P....#", "#............c.#", "#..............#", "################" },
};

static uint32_t grng;
static float grand(void) { grng ^= grng << 13; grng ^= grng >> 17; grng ^= grng << 5; return (grng & 0xFFFFFF) / 16777216.0f; }

static int room_of(float x, float y)
{
    if (x < 0 || y < 0) return -1;
    int gx = (int)(x / ROOM_PW), gy = (int)(y / ROOM_PH);
    if (gx >= GRID || gy >= GRID) return -1;
    return room_at[gy][gx];
}
static float room_ox(int r) { return (float)(rooms[r].gx * ROOM_PW); }
static float room_oy(int r) { return (float)(rooms[r].gy * ROOM_PH); }

static int solid_at(float x, float y)
{
    int r = room_of(x, y);
    if (r < 0) return 1;
    int tx = ((int)x % ROOM_PW) / TILE, ty = ((int)y % ROOM_PH) / TILE;
    return strchr("#PBcu", rooms[r].t[ty][tx]) != NULL;
}

static void build_room_bg(int r);

static void gen_floor(uint32_t seed, int floor)
{
    grng = (seed * 2654435761u) ^ (uint32_t)(floor * 40503) ^ 0x5bd1e995u;
    if (!grng) grng = 1;
    for (int i = 0; i < 8; i++) grand();
    memset(room_at, -1, sizeof(room_at));
    int target = 5 + floor; if (target > 9) target = 9;
    int par[MAXR], pdir[MAXR];
    nrooms = 0;
    rooms[0].gx = 1 + (int)(grand() * 2); rooms[0].gy = 1 + (int)(grand() * 2);
    room_at[rooms[0].gy][rooms[0].gx] = 0; par[0] = -1; nrooms = 1;
    static const int DX[4] = { 0, 1, 0, -1 }, DY[4] = { -1, 0, 1, 0 };
    for (int guard = 0; nrooms < target && guard < 2000; guard++) {
        int p = (int)(grand() * nrooms), d = (int)(grand() * 4);
        int nx = rooms[p].gx + DX[d], ny = rooms[p].gy + DY[d];
        if (nx < 0 || ny < 0 || nx >= GRID || ny >= GRID || room_at[ny][nx] >= 0) continue;
        int nb = 0;
        for (int k = 0; k < 4; k++) { int ax = nx + DX[k], ay = ny + DY[k]; if (ax >= 0 && ay >= 0 && ax < GRID && ay < GRID && room_at[ay][ax] >= 0) nb++; }
        if (nb > 1 && grand() < 0.75f) continue;   /* prefer branches over blobs */
        rooms[nrooms].gx = nx; rooms[nrooms].gy = ny;
        room_at[ny][nx] = nrooms; par[nrooms] = p; pdir[nrooms] = d;
        nrooms++;
    }
    for (int r = 0; r < nrooms; r++) rooms[r].doors = 0;
    static const int BIT[4] = { D_UP, D_RIGHT, D_DOWN, D_LEFT };
    for (int r = 1; r < nrooms; r++) { rooms[r].doors |= BIT[(pdir[r] + 2) % 4]; rooms[par[r]].doors |= BIT[pdir[r]]; }
    /* stairs go in the room furthest from the start */
    start_room = 0;
    int far = 0;
    rooms[0].dist = 0;
    for (int r = 1; r < nrooms; r++) { rooms[r].dist = rooms[par[r]].dist + 1; if (rooms[r].dist > rooms[far].dist) far = r; }
    stairs_room = far;
    for (int r = 0; r < nrooms; r++) {
        Room *rm = &rooms[r];
        rm->type = r == start_room ? RT_START : r == stairs_room ? RT_STAIRS : grand() < 0.22f ? RT_QUIET : RT_FIGHT;
        int tpl = r == start_room ? 0 : (int)(grand() * 4);
        for (int y = 0; y < MH; y++) memcpy(rm->t[y], TEMPLATES[tpl][y], MW + 1);
        if (rm->type == RT_START) { rm->t[2][4] = 'B'; rm->t[5][6] = '.'; rm->t[6][11] = '.'; }
        if (rm->type == RT_STAIRS) { rm->t[5][7] = rm->t[5][8] = rm->t[6][7] = rm->t[6][8] = 'S'; }
        if (rm->doors & D_UP) { rm->t[0][7] = rm->t[0][8] = rm->t[1][7] = rm->t[1][8] = 'd'; }
        if (rm->doors & D_DOWN) { rm->t[11][7] = rm->t[11][8] = 'd'; }
        if (rm->doors & D_LEFT) { rm->t[5][0] = rm->t[6][0] = 'd'; }
        if (rm->doors & D_RIGHT) { rm->t[5][15] = rm->t[6][15] = 'd'; }
    }
    for (int r = 0; r < nrooms; r++) build_room_bg(r);
    built_seed = seed; built_floor = floor;
    printf("floor %d: %d rooms, stairs in room %d\n", floor, nrooms, stairs_room);
}

/* ---------------- shared game state (host owns it) ---------------- */

typedef struct __attribute__((packed)) { float x, y, face, swing; } NP;
#define MAXM 12
enum { MT_NONE, MT_HOLLOW, MT_SKITTER };
enum { MS_WALK, MS_WINDUP, MS_LUNGE, MS_RECOVER, MS_DYING, MS_LURK, MS_FLEE };
typedef struct __attribute__((packed)) { float x, y, t; uint8_t type, hp, st, flash; } Mon;
enum { PH_FIGHT, PH_REST, PH_OVER, PH_DESCEND };
typedef struct __attribute__((packed)) { uint32_t magic; uint8_t proto, type; } Hdr;
enum { P_ANNOUNCE = 1, P_PROBE, P_HELLO, P_WELCOME, P_INPUT, P_STATE, P_BYE };
typedef struct __attribute__((packed)) { Hdr h; char name[24]; uint8_t host_role, busy; } Announce;
typedef struct __attribute__((packed)) { Hdr h; char name[24]; } Hello;
typedef struct __attribute__((packed)) { Hdr h; uint8_t your_role; char name[24]; } Welcome;
typedef struct __attribute__((packed)) { Hdr h; uint32_t seq, t_ms; uint16_t btn; int8_t sx, sy; } Input;
typedef struct __attribute__((packed)) {
    Hdr h; uint32_t seq, echo_ms; uint8_t host_role, brazier, wave, phase;
    NP p[2]; float oil, radius, ping_x, ping_y, ping_t, call_x, call_y, call_t;
    uint8_t hp[2], down[2], shield[2], blocks, pad;
    float bleed[2], revive[2], inv[2], phase_t;
    uint32_t seed; uint16_t visited, pad2;
    Mon m[MAXM];
} State;

static State G;            /* host: the truth; joiner: the latest copy received */
static int mode = M_TITLE, menu_sel = 0, is_host = 0, my_role = LANTERN, host_pick = LANTERN;
static int lost = 0;
static NP pred, other_disp;   /* joiner: predicted self, smoothed partner */
static int have_state = 0;
static int prime_sound = 0;

static char toast[64];
static float toast_t;
static void say(const char *s) { snprintf(toast, sizeof(toast), "%s", s); toast_t = 2.5f; }

static int role_of(int i) { return i == 0 ? G.host_role : 1 - G.host_role; }
static int max_hp(int i) { return role_of(i) == LANTERN ? 3 : 4; }
static uint32_t rng = 0x12345678u;
static float frand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (rng & 0xFFFFFF) / 16777216.0f; }

/* host-only monster bookkeeping */
static float m_dx[MAXM], m_dy[MAXM], m_ang[MAXM];

/* put both players at the start of the current floor */
static void place_players(void)
{
    float ox = room_ox(start_room), oy = room_oy(start_room);
    G.p[0].x = ox + 7.0f * TILE; G.p[0].y = oy + 7.5f * TILE; G.p[0].face = -1.57f; G.p[0].swing = 0;
    G.p[1].x = ox + 9.0f * TILE; G.p[1].y = oy + 7.5f * TILE; G.p[1].face = -1.57f; G.p[1].swing = 0;
    G.visited = (uint16_t)(1u << start_room);
    G.brazier = 0;
    memset(G.m, 0, sizeof(G.m));
    pred = G.p[1]; other_disp = G.p[0];
}

static void new_floor(int floor)
{
    G.wave = (uint8_t)floor;
    rng += 0x9E3779B9u;
    G.seed = (uint32_t)SDL_GetPerformanceCounter() ^ rng;
    gen_floor(G.seed, floor);
    place_players();
}

static void reset_game(void)
{
    uint8_t hr = G.host_role;
    memset(&G, 0, sizeof(G));
    G.host_role = hr;
    G.oil = 1.0f; G.radius = 96.0f;
    for (int i = 0; i < 2; i++) G.hp[i] = (uint8_t)max_hp(i);
    G.phase = PH_FIGHT;
    new_floor(1);
}

static int move_r(float *x, float *y, float dx, float dy, float R)
{
    int moved = 0;
    float nx = *x + dx, ny = *y + dy;
    if (!solid_at(nx - R, *y - R) && !solid_at(nx + R, *y - R) && !solid_at(nx - R, *y + R) && !solid_at(nx + R, *y + R)) { *x = nx; moved |= dx != 0; }
    if (!solid_at(*x - R, ny - R) && !solid_at(*x + R, ny - R) && !solid_at(*x - R, ny + R) && !solid_at(*x + R, ny + R)) { *y = ny; moved |= dy != 0; }
    return moved;
}
/* packed structs: move a local copy, never point into them */
#define MOVE(o, dx, dy, R) ({ float _x = (o)->x, _y = (o)->y; int _m = move_r(&_x, &_y, (dx), (dy), (R)); (o)->x = _x; (o)->y = _y; _m; })
static void move_p(NP *p, float dx, float dy) { MOVE(p, dx, dy, 9.0f); }

static void walk(NP *p, uint16_t btn, float sx, float sy, float dt, float speed)
{
    float dx = (float)(!!(btn & (1 << B_RIGHT)) - !!(btn & (1 << B_LEFT)));
    float dy = (float)(!!(btn & (1 << B_DOWN)) - !!(btn & (1 << B_UP)));
    if (fabsf(sx) > 0.3f || fabsf(sy) > 0.3f) { dx = sx; dy = sy; }
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f) return;
    if (len > 1) { dx /= len; dy /= len; }
    p->face = atan2f(dy, dx);
    move_p(p, dx * 95.0f * speed * dt, dy * 95.0f * speed * dt);
}

/* where the lantern's light sits */
static void lantern_pos(NP *lan, float *x, float *y) { *x = lan->x + cosf(lan->face) * 10; *y = lan->y - 2 + sinf(lan->face) * 6; }

/* a monster reaches a player; returns 1 if the shield blocked it */
static int hurt(int i, float fx, float fy)
{
    if (G.down[i] || G.inv[i] > 0 || G.phase != PH_FIGHT) return 0;
    NP *p = &G.p[i];
    float dx = p->x - fx, dy = p->y - fy, d = sqrtf(dx * dx + dy * dy) + 0.001f;
    if (G.shield[i] && (cosf(p->face) * -dx + sinf(p->face) * -dy) / d > 0.2f) { G.blocks++; return 1; }
    G.hp[i]--; G.inv[i] = 1.0f;
    move_p(p, dx / d * 10, dy / d * 10);
    if (G.hp[i] == 0) { G.down[i] = 1; G.bleed[i] = role_of(i) == LANTERN ? 15.0f : 20.0f; G.revive[i] = 0; }
    return 0;
}

static void knock(Mon *m, float dx, float dy, float dist)
{
    float d = sqrtf(dx * dx + dy * dy) + 0.001f;
    for (int s = 0; s < 4; s++) MOVE(m, dx / d * dist / 4, dy / d * dist / 4, 8.0f);
}

static int spawn(int type, int r)
{
    int k;
    for (k = 0; k < MAXM; k++) if (!G.m[k].type) break;
    if (k == MAXM) return 0;
    float ox = room_ox(r), oy = room_oy(r);
    for (int tries = 0; tries < 50; tries++) {
        float x = ox + (2 + (int)(frand() * 12)) * TILE + 16.0f, y = oy + (3 + (int)(frand() * 7)) * TILE + 16.0f;
        if (solid_at(x, y)) continue;
        int ok = 1;
        for (int i = 0; i < 2; i++) {
            float dx = G.p[i].x - x, dy = G.p[i].y - y;
            if (dx * dx + dy * dy < 160 * 160) ok = 0;
        }
        if (!ok && tries < 45) continue;
        Mon *m = &G.m[k];
        memset(m, 0, sizeof(*m));
        m->x = x; m->y = y; m->type = (uint8_t)type;
        m->hp = type == MT_HOLLOW ? 3 : 2;
        if (type == MT_HOLLOW) { m->st = MS_RECOVER; m->t = 1.0f + frand(); }   /* a moment to notice them */
        else { m->st = MS_LURK; m->t = 2.5f + frand() * 2.0f; }
        m_ang[k] = frand() * 6.283f;
        return 1;
    }
    return 0;
}

/* the first time anyone steps into a room, whatever lives there wakes */
static void wake_room(int r)
{
    int f = G.wave, h = 0, sk = 0;
    if (rooms[r].type == RT_FIGHT) {
        h = 1 + (int)(frand() * 2) + f / 2;
        sk = f >= 2 ? (int)(frand() * 2) + (f >= 4) : frand() < 0.3f;
    } else if (rooms[r].type == RT_STAIRS) { h = 2 + f / 2; sk = f >= 2; }
    else if (rooms[r].type == RT_QUIET && f >= 3 && frand() < 0.5f) sk = 1;
    if (h > 5) h = 5;
    if (sk > 3) sk = 3;
    for (int i = 0; i < h; i++) spawn(MT_HOLLOW, r);
    for (int i = 0; i < sk; i++) spawn(MT_SKITTER, r);
}

static void sword_strike(int i)
{
    NP *p = &G.p[i];
    float fx = cosf(p->face), fy = sinf(p->face);
    for (int k = 0; k < MAXM; k++) {
        Mon *m = &G.m[k];
        if (!m->type || m->st == MS_DYING) continue;
        float dx = m->x - p->x, dy = m->y - p->y, d = sqrtf(dx * dx + dy * dy) + 0.001f;
        if (d > 40 || (dx * fx + dy * fy) / d < 0.15f) continue;
        m->hp--; m->flash = 8;
        knock(m, dx, dy, 24);
        if (m->hp == 0) { m->st = MS_DYING; m->t = 0.6f; }
        else if (m->type == MT_SKITTER) { m->st = MS_RECOVER; m->t = 0.6f; m_dx[k] = dx / d; m_dy[k] = dy / d; }
        else if (m->st == MS_WINDUP) { m->st = MS_RECOVER; m->t = 0.7f; }
    }
}

static void monsters_step(float dt)
{
    int li = G.host_role == LANTERN ? 0 : 1;
    float lx, ly; lantern_pos(&G.p[li], &lx, &ly);
    float hspeed = fminf(30.0f + G.wave * 2.0f, 46.0f);
    for (int k = 0; k < MAXM; k++) {
        Mon *m = &G.m[k];
        if (!m->type) continue;
        if (m->flash) m->flash--;
        m->t -= dt;
        if (m->st == MS_DYING) { if (m->t <= 0) m->type = MT_NONE; continue; }
        int tg = -1, mr = room_of(m->x, m->y); float best = 1e9f;
        for (int i = 0; i < 2; i++) {
            if (G.down[i] || room_of(G.p[i].x, G.p[i].y) != mr) continue;   /* they only hunt in their own room */
            float dx = G.p[i].x - m->x, dy = G.p[i].y - m->y, d2 = dx * dx + dy * dy;
            if (m->type == MT_SKITTER && i == li) d2 *= 0.5f;   /* skitterers want the light-bearer */
            if (d2 < best) { best = d2; tg = i; }
        }
        if (tg < 0) continue;
        NP *p = &G.p[tg];
        float dx = p->x - m->x, dy = p->y - m->y, d = sqrtf(dx * dx + dy * dy) + 0.001f, ux = dx / d, uy = dy / d;
        float ldx = m->x - lx, ldy = m->y - ly, ld = sqrtf(ldx * ldx + ldy * ldy) + 0.001f;
        if (m->type == MT_HOLLOW) {
            if (m->st == MS_WALK) {
                if (d > 17) {
                    if (!MOVE(m, ux * hspeed * dt, uy * hspeed * dt, 8.0f))
                        MOVE(m, -uy * hspeed * dt, ux * hspeed * dt, 8.0f);   /* slide round pillars */
                } else { m->st = MS_WINDUP; m->t = 0.6f; }
            } else if (m->st == MS_WINDUP && m->t <= 0) {
                if (d < 27 && hurt(tg, m->x, m->y)) knock(m, -dx, -dy, 22);
                m->st = MS_RECOVER; m->t = 0.9f;
            } else if (m->st == MS_RECOVER && m->t <= 0) m->st = MS_WALK;
        } else {
            int lit_here = room_of(G.p[li].x, G.p[li].y) == mr;
            if (!lit_here) { lx = p->x; ly = p->y; ldx = m->x - lx; ldy = m->y - ly; ld = sqrtf(ldx * ldx + ldy * ldy) + 0.001f; }
            int raised = G.radius > 125 && !G.down[li] && lit_here;
            if (raised && ld < G.radius + 10 && m->st != MS_LUNGE && m->st != MS_FLEE) { m->st = MS_FLEE; m->t = 1.2f; }
            if (m->st == MS_LURK) {   /* circle just beyond the edge of the light */
                m_ang[k] += 0.7f * dt;
                float R = lit_here ? G.radius + 24 : 70;
                float tx = lx + cosf(m_ang[k]) * R - m->x, ty = ly + sinf(m_ang[k]) * R - m->y, td = sqrtf(tx * tx + ty * ty) + 0.001f;
                if (td > 4) MOVE(m, tx / td * 90 * dt, ty / td * 90 * dt, 7.0f);
                if (m->t <= 0 && d < 210) { m->st = MS_WINDUP; m->t = 0.4f; }
            } else if (m->st == MS_WINDUP) {
                if (m->t <= 0) { m->st = MS_LUNGE; m->t = 0.45f; m_dx[k] = ux; m_dy[k] = uy; }
            } else if (m->st == MS_LUNGE) {
                MOVE(m, m_dx[k] * 230 * dt, m_dy[k] * 230 * dt, 7.0f);
                for (int i = 0; i < 2; i++) {
                    float px = G.p[i].x - m->x, py = G.p[i].y - m->y;
                    if (!G.down[i] && px * px + py * py < 16 * 16) {
                        hurt(i, m->x, m->y);
                        m->st = MS_RECOVER; m->t = 0.8f; m_dx[k] = -m_dx[k]; m_dy[k] = -m_dy[k];
                        break;
                    }
                }
                if (m->st == MS_LUNGE && m->t <= 0) { m->st = MS_RECOVER; m->t = 0.6f; m_dx[k] = -m_dx[k]; m_dy[k] = -m_dy[k]; }
            } else if (m->st == MS_RECOVER) {
                MOVE(m, m_dx[k] * 110 * dt, m_dy[k] * 110 * dt, 7.0f);
                if (m->t <= 0) { m->st = MS_LURK; m->t = 2.5f + frand() * 2.0f; m_ang[k] = atan2f(m->y - ly, m->x - lx); }
            } else if (m->st == MS_FLEE) {
                MOVE(m, ldx / ld * 140 * dt, ldy / ld * 140 * dt, 7.0f);
                if (m->t <= 0) { m->st = MS_LURK; m->t = 2.0f + frand() * 2.0f; m_ang[k] = atan2f(m->y - ly, m->x - lx); }
            }
        }
        for (int j = 0; j < MAXM; j++) {   /* don't stack up */
            Mon *o = &G.m[j];
            if (j == k || !o->type || o->st == MS_DYING) continue;
            float ox = m->x - o->x, oy = m->y - o->y, o2 = ox * ox + oy * oy;
            if (o2 < 16 * 16 && o2 > 0.01f) { float od = sqrtf(o2); MOVE(m, ox / od * 0.8f, oy / od * 0.8f, 8.0f); }
        }
    }
}

/* one host simulation step; btn/prev for both players */
static void sim_step(float dt, uint16_t btn[2], uint16_t prev[2], float sx[2], float sy[2])
{
    for (int i = 0; i < 2; i++) {
        NP *p = &G.p[i];
        uint16_t b = btn[i], pressed = b & ~prev[i];
        int role = role_of(i), j = 1 - i;
        if (p->swing > 0) p->swing -= dt;
        if (G.inv[i] > 0) G.inv[i] -= dt;
        if (G.down[i]) { G.shield[i] = 0; if (G.phase == PH_FIGHT) G.bleed[i] -= dt; continue; }
        G.shield[i] = role == SWORD && (b & (1 << B_B));
        walk(p, b, sx[i], sy[i], dt, G.shield[i] ? 0.5f : 1.0f);
        if (G.down[j]) {   /* revive: stand by your partner and hold X */
            float rx = G.p[j].x - p->x, ry = G.p[j].y - p->y;
            if ((b & (1 << B_X)) && rx * rx + ry * ry < 34 * 34) {
                G.revive[j] += dt / 3.0f;
                if (G.revive[j] >= 1) { G.down[j] = 0; G.hp[j] = 2; G.inv[j] = 2; G.revive[j] = 0; }
            } else if (G.revive[j] > 0) G.revive[j] = fmaxf(0, G.revive[j] - dt);
        }
        if (role == LANTERN) {
            int raised = !!(b & (1 << B_A)), dim = !!(b & (1 << B_R1));
            float target = G.oil <= 0 ? 34 : dim ? 52 : raised ? 150 : 96;
            G.radius += (target - G.radius) * fminf(1.0f, dt * 6.0f);
            float drain = dim ? 0.4f : raised ? 3.0f : 1.0f;
            G.oil -= drain * dt / 240.0f;
            if (G.oil < 0) G.oil = 0;
            if (pressed & (1 << B_Y)) {   /* ping: the nearest monster, else straight ahead */
                float best = 300 * 300; G.ping_x = p->x + cosf(p->face) * 120; G.ping_y = p->y + sinf(p->face) * 120;
                for (int k = 0; k < MAXM; k++) {
                    Mon *m = &G.m[k];
                    if (!m->type || m->st == MS_DYING) continue;
                    float ex = m->x - p->x, ey = m->y - p->y, d = ex * ex + ey * ey;
                    if (d < best) { best = d; G.ping_x = m->x; G.ping_y = m->y; }
                }
                G.ping_t = 3.0f;
            }
            if (pressed & (1 << B_X)) {
                float bx = p->x - (room_ox(start_room) + BRAZ_X), by = p->y - (room_oy(start_room) + BRAZ_Y);
                if (bx * bx + by * by < 50 * 50) {
                    if (!G.brazier) { G.brazier = 1; if (is_host) say("The brazier is lit"); }
                    G.oil = 1.0f;
                }
            }
        } else {
            if ((pressed & (1 << B_A)) && !G.shield[i]) { p->swing = 0.28f; sword_strike(i); }
            if (pressed & (1 << B_Y)) { G.call_x = p->x; G.call_y = p->y; G.call_t = 1.5f; }
        }
    }
    if (G.down[G.host_role == LANTERN ? 0 : 1]) G.radius += (30 - G.radius) * fminf(1.0f, dt * 3.0f);   /* the light gutters */
    if (G.ping_t > 0) G.ping_t -= dt;
    if (G.call_t > 0) G.call_t -= dt;

    if (G.phase == PH_FIGHT) {
        monsters_step(dt);
        for (int i = 0; i < 2; i++) {   /* stepping into a new room wakes it */
            int r = room_of(G.p[i].x, G.p[i].y);
            if (r >= 0 && !(G.visited & (1u << r))) { G.visited |= (uint16_t)(1u << r); wake_room(r); }
        }
        /* both on the stairs: down we go */
        float sx0 = room_ox(stairs_room) + 8.0f * TILE, sy0 = room_oy(stairs_room) + 6.0f * TILE;
        int on = 0;
        for (int i = 0; i < 2; i++) {
            float dx = G.p[i].x - sx0, dy = G.p[i].y - sy0;
            if (!G.down[i] && dx * dx + dy * dy < 44 * 44) on++;
        }
        if (on == 2) { G.phase = PH_DESCEND; G.phase_t = 2.5f; }
        int over = G.down[0] && G.down[1];
        for (int i = 0; i < 2; i++) if (G.down[i] && G.bleed[i] <= 0) over = 1;
        if (over) { G.phase = PH_OVER; G.phase_t = 6.0f; memset(G.m, 0, sizeof(G.m)); }
    } else {
        G.phase_t -= dt;
        if (G.phase_t <= 0) {
            if (G.phase == PH_OVER) reset_game();
            else if (G.phase == PH_DESCEND) {
                for (int i = 0; i < 2; i++) if (G.hp[i] < max_hp(i)) G.hp[i]++;   /* a breath on the stairs */
                new_floor(G.wave + 1);
                G.phase = PH_FIGHT;
            } else G.phase = PH_FIGHT;
        }
    }
}

/* ---------------- network ---------------- */

static int sock = -1;
static uint32_t my_ip, my_bcast;   /* network byte order */
static char my_ip_str[32] = "no Wi-Fi", my_name[24] = "Brick";
static uint32_t peer_ip;
static double last_rx, last_announce, last_probe, last_hello, last_ipcheck = -10;
static uint32_t in_seq, out_seq, rtt_ms;
static int rx_count, rx_rate;
static double rate_t;
static uint16_t peer_btn, peer_prev;
static float peer_sx, peer_sy;
static uint32_t peer_tms;

typedef struct { uint32_t ip; char name[24]; int role, busy; double seen; } Found;
static Found found[6];
static int nfound;

static void net_find_ip(void)
{
    struct ifaddrs *ifs, *a;
    my_ip = 0;
    if (getifaddrs(&ifs) != 0) return;
    for (a = ifs; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || (a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP)) continue;
        my_ip = ((struct sockaddr_in *)a->ifa_addr)->sin_addr.s_addr;
        uint32_t mask = a->ifa_netmask ? ((struct sockaddr_in *)a->ifa_netmask)->sin_addr.s_addr : htonl(0xFFFFFF00u);
        my_bcast = (a->ifa_flags & IFF_BROADCAST) && a->ifa_broadaddr
                 ? ((struct sockaddr_in *)a->ifa_broadaddr)->sin_addr.s_addr : (my_ip | ~mask);
        break;
    }
    freeifaddrs(ifs);
    if (my_ip) {
        struct in_addr ia = { my_ip };
        snprintf(my_ip_str, sizeof(my_ip_str), "%s", inet_ntoa(ia));
        snprintf(my_name, sizeof(my_name), "Brick %u", (unsigned)(ntohl(my_ip) & 0xFF));
    } else snprintf(my_ip_str, sizeof(my_ip_str), "no Wi-Fi");
}

static void net_open(void)
{
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { printf("socket failed\n"); return; }
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&a, sizeof(a)) != 0) printf("bind failed on port %d\n", PORT);
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);
}

static int addr[4] = { 0, 0, 0, 0 }, addr_sel = 0;
static double join_t;
static uint16_t peer_port;   /* network order; over the internet the other side's port can differ */
static void net_send_p(uint32_t ip, uint16_t port, void *buf, int n, int type)
{
    if (sock < 0 || !ip) return;
    Hdr *h = (Hdr *)buf;
    h->magic = MAGIC; h->proto = PROTO; h->type = (uint8_t)type;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET; a.sin_port = port ? port : htons(PORT); a.sin_addr.s_addr = ip;
    sendto(sock, buf, (size_t)n, 0, (struct sockaddr *)&a, sizeof(a));
}

static void net_send(uint32_t ip, void *buf, int n, int type) { net_send_p(ip, 0, buf, n, type); }
static void peer_send(void *buf, int n, int type) { net_send_p(peer_ip, peer_port, buf, n, type); }

static void send_announce(uint32_t ip)
{
    Announce p; memset(&p, 0, sizeof(p));
    snprintf(p.name, sizeof(p.name), "%s", my_name);
    p.host_role = (uint8_t)host_pick; p.busy = mode == M_PLAY && !lost;
    net_send(ip, &p, sizeof(p), P_ANNOUNCE);
}

static void start_play(int role)
{
    my_role = role; mode = M_PLAY; lost = 0; last_rx = now_s(); have_state = 0; prime_sound = 1;
    say(role == LANTERN ? "You carry the lantern" : "You carry the sword");
}

static void net_poll(void)
{
    unsigned char buf[512];
    struct sockaddr_in from; socklen_t fl;
    for (;;) {
        fl = sizeof(from);
        int n = (int)recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
        if (n < (int)sizeof(Hdr)) break;
        Hdr *h = (Hdr *)buf;
        uint32_t ip = from.sin_addr.s_addr;
        if (h->magic != MAGIC || h->proto != PROTO || ip == my_ip) continue;
        double t = now_s();
        if (is_host) {
            if (h->type == P_PROBE && (mode == M_HOSTING || mode == M_PLAY)) send_announce(ip);
            else if (h->type == P_HELLO && (mode == M_HOSTING || mode == M_PLAY)) {
                Welcome w; memset(&w, 0, sizeof(w));
                w.your_role = (uint8_t)(1 - host_pick);
                snprintf(w.name, sizeof(w.name), "%s", my_name);
                net_send_p(ip, from.sin_port, &w, sizeof(w), P_WELCOME);
                if (mode == M_HOSTING) { G.host_role = (uint8_t)host_pick; reset_game(); start_play(host_pick); say("Your partner has joined"); }
                else if (lost || ip != peer_ip) say("Your partner is back");
                peer_ip = ip; peer_port = from.sin_port; lost = 0; last_rx = t; in_seq = 0; peer_btn = peer_prev = 0;
                printf("partner joined from %s:%d\n", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
            } else if (h->type == P_INPUT && ip == peer_ip && n >= (int)sizeof(Input)) {
                Input *in = (Input *)buf;
                last_rx = t; rx_count++;
                if (in->seq > in_seq || in->seq + 1000 < in_seq) {
                    in_seq = in->seq; peer_btn = in->btn;
                    peer_sx = in->sx / 127.0f; peer_sy = in->sy / 127.0f; peer_tms = in->t_ms;
                }
            } else if (h->type == P_BYE && ip == peer_ip) { lost = 1; say("Your partner left"); }
        } else {
            if (h->type == P_ANNOUNCE && mode == M_SEARCH && n >= (int)sizeof(Announce)) {
                Announce *a = (Announce *)buf;
                int i;
                for (i = 0; i < nfound; i++) if (found[i].ip == ip) break;
                if (i == nfound && nfound < 6) nfound++;
                if (i < 6) {
                    found[i].ip = ip; found[i].role = a->host_role; found[i].busy = a->busy; found[i].seen = t;
                    memcpy(found[i].name, a->name, 23); found[i].name[23] = 0;
                }
            } else if (h->type == P_WELCOME && ip == peer_ip && n >= (int)sizeof(Welcome)) {
                Welcome *w = (Welcome *)buf;
                last_rx = t;
                if (mode == M_JOINING) { start_play(w->your_role); say("Joined. Find each other in the dark"); }
                else if (lost) { lost = 0; say("Connection back"); }
            } else if (h->type == P_STATE && ip == peer_ip && mode == M_PLAY && n >= (int)sizeof(State)) {
                State *s = (State *)buf;
                last_rx = t; rx_count++;
                if (s->seq > in_seq || s->seq + 1000 < in_seq) {
                    in_seq = s->seq;
                    G = *s;
                    uint32_t rt = now_ms() - s->echo_ms;
                    if (rt < 5000) rtt_ms = (rtt_ms * 7 + rt) / 8;
                    if (!have_state) { pred = G.p[1]; other_disp = G.p[0]; have_state = 1; }
                    float ex = G.p[1].x - pred.x, ey = G.p[1].y - pred.y, e2 = ex * ex + ey * ey;
                    if (e2 > 28 * 28) { pred.x = G.p[1].x; pred.y = G.p[1].y; }
                    else if (e2 > 10 * 10) { pred.x += ex * 0.1f; pred.y += ey * 0.1f; }
                    if (lost) { lost = 0; say("Connection back"); }
                }
            } else if (h->type == P_BYE && ip == peer_ip) { lost = 1; say("The host left"); }
        }
    }
}

static void net_tick(double t, uint16_t my_btn)
{
    if (t - last_ipcheck > 3.0 && (mode != M_PLAY || !my_ip)) { last_ipcheck = t; net_find_ip(); }
    net_poll();
    if (t - rate_t >= 1.0) { rx_rate = rx_count; rx_count = 0; rate_t = t; }
    if (is_host && (mode == M_HOSTING || mode == M_PLAY) && t - last_announce > 0.5) {
        last_announce = t;
        send_announce(my_bcast);
        send_announce(htonl(INADDR_BROADCAST));
    }
    if (mode == M_SEARCH && my_ip && t - last_probe > 2.0) {   /* in case the router blocks broadcasts */
        last_probe = t;
        uint32_t base = ntohl(my_ip) & 0xFFFFFF00u;
        Hdr p;
        for (uint32_t i = 1; i < 255; i++) net_send(htonl(base | i), &p, sizeof(p), P_PROBE);
        for (int i = 0; i < nfound; i++)
            if (t - found[i].seen > 6.0) { found[i] = found[--nfound]; i--; }
        if (menu_sel >= nfound) menu_sel = nfound ? nfound - 1 : 0;
    }
    if (mode == M_JOINING && t - last_hello > 0.5) {
        last_hello = t;
        Hello hl; memset(&hl, 0, sizeof(hl)); snprintf(hl.name, sizeof(hl.name), "%s", my_name);
        peer_send(&hl, sizeof(hl), P_HELLO);
    }
    if (mode == M_PLAY) {
        if (!lost && t - last_rx > 3.0) { lost = 1; say(is_host ? "Lost your partner" : "Lost the host"); }
        if (is_host) {
            if (lost) peer_btn = 0, peer_sx = peer_sy = 0;
            static double last_state;
            if (!lost && t - last_state >= 1.0 / 30.0) {
                last_state = t;
                G.seq = ++out_seq; G.echo_ms = peer_tms;
                peer_send(&G, sizeof(G), P_STATE);
            }
        } else {
            Input in; memset(&in, 0, sizeof(in));
            in.seq = ++out_seq; in.t_ms = now_ms(); in.btn = my_btn;
            in.sx = (int8_t)(stick_x * 127); in.sy = (int8_t)(stick_y * 127);
            peer_send(&in, sizeof(in), P_INPUT);
            if (lost && t - last_hello > 1.0) {
                last_hello = t;
                Hello hl; memset(&hl, 0, sizeof(hl)); snprintf(hl.name, sizeof(hl.name), "%s", my_name);
                peer_send(&hl, sizeof(hl), P_HELLO);
            }
        }
    }
}

/* ---------------- software drawing (world, 512x384) ---------------- */

static uint32_t room_bgs[MAXR][W * H], fb[W * H];
static uint32_t *bg = room_bgs[0];

static uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
static uint32_t shade(uint32_t c, int d)
{
    int r = (int)((c >> 16) & 255) + d, g = (int)((c >> 8) & 255) + d, b = (int)(c & 255) + d;
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return RGB((r << 16) | (g << 8) | b);
}
static uint32_t mix(uint32_t a, uint32_t b, int t)   /* t 0..256 toward b */
{
    uint32_t r = (((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    uint32_t g = (((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    uint32_t bl = ((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return RGB((r << 16) | (g << 8) | bl);
}

static void rect(uint32_t *d, int x, int y, int w, int h, uint32_t c)
{
    for (int j = y; j < y + h; j++) if (j >= 0 && j < H)
        for (int i = x; i < x + w; i++) if (i >= 0 && i < W) d[j * W + i] = RGB(c);
}
static void disc(uint32_t *d, float cx, float cy, float r, uint32_t c, int alpha)
{
    int x0 = (int)(cx - r - 1), x1 = (int)(cx + r + 1), y0 = (int)(cy - r - 1), y1 = (int)(cy + r + 1);
    for (int y = y0; y <= y1; y++) {
        if (y < 0 || y >= H) continue;
        for (int x = x0; x <= x1; x++) {
            if (x < 0 || x >= W) continue;
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, e = r - sqrtf(dx * dx + dy * dy);
            if (e <= 0) continue;
            int a = e >= 1 ? alpha : (int)(alpha * e);
            d[y * W + x] = a >= 256 ? RGB(c) : mix(d[y * W + x], c, a);
        }
    }
}
static void ellipse(uint32_t *d, float cx, float cy, float rx, float ry, uint32_t c, int alpha)
{
    for (int y = (int)(cy - ry); y <= (int)(cy + ry); y++) {
        if (y < 0 || y >= H) continue;
        for (int x = (int)(cx - rx); x <= (int)(cx + rx); x++) {
            if (x < 0 || x >= W) continue;
            float dx = (x + 0.5f - cx) / rx, dy = (y + 0.5f - cy) / ry;
            if (dx * dx + dy * dy <= 1) d[y * W + x] = mix(d[y * W + x], c, alpha);
        }
    }
}
static void ring(uint32_t *d, float cx, float cy, float r, float th, uint32_t c, int alpha, int dashed)
{
    int x0 = (int)(cx - r - th - 1), x1 = (int)(cx + r + th + 1), y0 = (int)(cy - r - th - 1), y1 = (int)(cy + r + th + 1);
    for (int y = y0; y <= y1; y++) {
        if (y < 0 || y >= H) continue;
        for (int x = x0; x <= x1; x++) {
            if (x < 0 || x >= W) continue;
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, e = fabsf(sqrtf(dx * dx + dy * dy) - r);
            if (e > th) continue;
            if (dashed && ((int)((atan2f(dy, dx) + 3.1416f) * r / 6.0f) & 1)) continue;
            d[y * W + x] = mix(d[y * W + x], c, alpha);
        }
    }
}
static void line(uint32_t *d, float x0, float y0, float x1, float y1, float th, uint32_t c)
{
    float len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
    int n = (int)(len * 2) + 1;
    for (int i = 0; i <= n; i++) { float t = (float)i / n; disc(d, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, th, c, 256); }
}
static void tri(uint32_t *d, float ax, float ay, float bx, float by, float cx, float cy, uint32_t c)
{
    int x0 = (int)fminf(ax, fminf(bx, cx)), x1 = (int)fmaxf(ax, fmaxf(bx, cx));
    int y0 = (int)fminf(ay, fminf(by, cy)), y1 = (int)fmaxf(ay, fmaxf(by, cy));
    float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (fabsf(area) < 0.01f) return;
    for (int y = y0; y <= y1; y++) {
        if (y < 0 || y >= H) continue;
        for (int x = x0; x <= x1; x++) {
            if (x < 0 || x >= W) continue;
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
            float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
            if (w0 >= 0 && w1 >= 0 && w0 + w1 <= 1) d[y * W + x] = RGB(c);
        }
    }
}

static void build_room_bg(int r)
{
    bg = room_bgs[r];
    const char (*MAP)[MW + 1] = rooms[r].t;
    for (int ty = 0; ty < MH; ty++) for (int tx = 0; tx < MW; tx++) {
        char c = MAP[ty][tx];
        int x0 = tx * TILE, y0 = ty * TILE;
        uint32_t hv = hash((uint32_t)(tx * 73 + ty * 151));
        for (int y = 0; y < TILE; y++) for (int x = 0; x < TILE; x++) {
            uint32_t col;
            if (c == '#') {
                int wall_top = ty <= 1;
                int row = (y0 + y) / 12, off = (row & 1) ? 12 : 0, bx = (x0 + x + off) % 24, by = (y0 + y) % 12;
                uint32_t bh = hash((uint32_t)(((x0 + x + off) / 24) * 31 + row * 977));
                col = wall_top ? 0x2B2622 : 0x221E1B;
                col = shade(col, (int)(bh % 9) - 4);
                if (bx == 0 || by == 0) col = 0x171412;
                if (wall_top && ty == 1 && y >= TILE - 6) col = shade(col, -(y - (TILE - 7)) * 3);
            } else {
                int gx = (x0 + x) % TILE, gy = (y0 + y) % TILE;
                int px = x0 + x, py = y0 + y;
                col = shade(0x1E1B18, (int)(hv % 7) - 3 + (int)(hash((uint32_t)((x0 + x) * 7 + (y0 + y) * 1013)) % 5 == 0 ? -2 : 0));
                if (gx < 2 || gy < 2) col = 0x15120F;
                if (ty == 2 && y < 8) col = shade(col, -(8 - y) * 2);   /* shadow under the wall */
                if (c == 'd') {   /* doorway: darkens toward the next room */
                    int e = py; if (H - py < e) e = H - py; if (px < e) e = px; if (W - px < e) e = W - px;
                    if (e < 64) col = shade(col, -(64 - e) / 3);
                }
            }
            bg[(y0 + y) * W + x0 + x] = RGB(col);
        }
    }
    int dr = rooms[r].doors;   /* stone jambs either side of each doorway */
    if (dr & D_UP) { rect(bg, 7 * TILE - 6, 0, 6, 2 * TILE, 0x3F3832); rect(bg, 9 * TILE, 0, 6, 2 * TILE, 0x3F3832); }
    if (dr & D_DOWN) { rect(bg, 7 * TILE - 6, 11 * TILE, 6, TILE, 0x3F3832); rect(bg, 9 * TILE, 11 * TILE, 6, TILE, 0x3F3832); }
    if (dr & D_LEFT) { rect(bg, 0, 5 * TILE - 6, TILE, 6, 0x3F3832); rect(bg, 0, 7 * TILE, TILE, 6, 0x3F3832); }
    if (dr & D_RIGHT) { rect(bg, 15 * TILE, 5 * TILE - 6, TILE, 6, 0x3F3832); rect(bg, 15 * TILE, 7 * TILE, TILE, 6, 0x3F3832); }
    for (int ty = 0; ty < MH; ty++) for (int tx = 0; tx < MW; tx++) {
        char c = MAP[ty][tx];
        float cx = tx * TILE + 16.0f, cy = ty * TILE + 16.0f;
        if (c == 'P') {
            ellipse(bg, cx + 3, cy + 14, 16, 6, 0x000000, 140);
            rect(bg, tx * TILE + 5, ty * TILE - 14, 22, 44, 0x35302A);
            rect(bg, tx * TILE + 5, ty * TILE - 14, 3, 44, 0x48403A);
            rect(bg, tx * TILE + 2, ty * TILE - 18, 28, 7, 0x3F3832);
            rect(bg, tx * TILE + 2, ty * TILE + 26, 28, 6, 0x2A2621);
        } else if (c == 'c') {
            ellipse(bg, cx, cy + 12, 16, 5, 0x000000, 140);
            rect(bg, tx * TILE + 3, ty * TILE + 8, 26, 18, 0x4A3421);
            rect(bg, tx * TILE + 3, ty * TILE + 12, 26, 3, 0xC9BFA9);
            rect(bg, tx * TILE + 14, ty * TILE + 13, 4, 6, 0xC9BFA9);
        } else if (c == 'u') {
            ellipse(bg, cx, cy + 12, 12, 4, 0x000000, 140);
            ellipse(bg, cx, cy + 2, 10, 12, 0x5A4433, 256);
            rect(bg, (int)cx - 5, ty * TILE - 2, 10, 5, 0x5A4433);
        } else if (c == ',') {
            disc(bg, cx - 4, cy, 3.5f, 0xD8CFBC, 256); disc(bg, cx + 3, cy + 3, 3, 0xCFC5B0, 256);
            rect(bg, (int)cx - 8, (int)cy + 6, 14, 2, 0xCFC5B0);
        } else if (c == 'S' && MAP[ty - 1][tx] != 'S' && MAP[ty][tx - 1] != 'S') {   /* stairs down, 2x2 tiles */
            int x0 = tx * TILE, y0 = ty * TILE;
            rect(bg, x0 - 3, y0 - 3, 70, 70, 0x3F3832);
            for (int i = 0; i < 6; i++) {
                rect(bg, x0 + i * 2, y0 + i * 11, 64 - i * 4, 11, shade(0x2E2823, -i * 7));
                rect(bg, x0 + i * 2, y0 + i * 11, 64 - i * 4, 2, shade(0x4A4239, -i * 6));
            }
        } else if (c == 'B') {
            ellipse(bg, cx, cy + 12, 14, 5, 0x000000, 150);
            rect(bg, (int)cx - 3, (int)cy, 6, 12, 0x3A332C);
            ellipse(bg, cx, cy, 13, 5, 0x4A4038, 256);
            ellipse(bg, cx, cy - 1, 10, 3, 0x1A1512, 256);
        }
    }
}

static void arc(uint32_t *d, float cx, float cy, float r, float th, float frac, uint32_t c)
{
    for (int y = (int)(cy - r - th - 1); y <= (int)(cy + r + th + 1); y++) {
        if (y < 0 || y >= H) continue;
        for (int x = (int)(cx - r - th - 1); x <= (int)(cx + r + th + 1); x++) {
            if (x < 0 || x >= W) continue;
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            if (fabsf(sqrtf(dx * dx + dy * dy) - r) > th) continue;
            float a = atan2f(dx, -dy); if (a < 0) a += 6.2832f;
            if (a <= frac * 6.2832f) d[y * W + x] = RGB(c);
        }
    }
}

static void draw_player(NP *p, int role, int me, double t, int i)
{
    float x = p->x, y = p->y, fx = cosf(p->face), fy = sinf(p->face);
    uint32_t edge = me ? 0xE9E1CF : 0xB9AF9C;
    if (G.down[i]) {
        ellipse(fb, x, y + 8, 15, 5, 0x000000, 150);
        if (role == LANTERN) {
            ellipse(fb, x, y + 4, 14, 6, edge, 256); ellipse(fb, x, y + 4, 13, 5, 0x3A3530, 256);
            disc(fb, x - 12, y + 2, 5.5f, 0x3A3530, 256);
            rect(fb, (int)x + 14, (int)y + 2, 6, 7, 0x6A5230);
            disc(fb, x + 17, y + 5, 1.6f + 0.6f * sinf((float)t * 23), 0xFFD98A, 256);
        } else {
            ellipse(fb, x, y + 4, 13, 6, edge, 256); ellipse(fb, x, y + 4, 12, 5, 0x5B5F66, 256);
            disc(fb, x - 12, y + 3, 6, 0x6B7078, 256);
            line(fb, x + 4, y + 11, x + 24, y + 9, 1.0f, 0xC9BFA9);
        }
        if (G.revive[i] > 0) arc(fb, x, y - 4, 20, 1.6f, G.revive[i], 0xE9E1CF);
        return;
    }
    if (G.inv[i] > 0 && fmod(t, 0.16) < 0.08) return;   /* just hit: flicker */
    ellipse(fb, x, y + 12, 12, 4, 0x000000, 150);
    if (role == LANTERN) {
        tri(fb, x - 13, y + 13, x + 13, y + 13, x, y - 17, edge);
        tri(fb, x - 11, y + 12, x + 11, y + 12, x, y - 15, 0x3A3530);
        disc(fb, x, y - 9, 7, edge, 256); disc(fb, x, y - 9, 6, 0x3A3530, 256);
        disc(fb, x + fx * 2, y - 8 + fy * 2, 3.5f, 0x0E0D0C, 256);
        float lx = x + fx * 13, ly = y - 2 + fy * 9;
        line(fb, x + fx * 6, y, lx, ly - 4, 0.8f, 0xC9BFA9);
        float fl = 0.8f + 0.2f * sinf((float)t * 17.0f);
        rect(fb, (int)lx - 3, (int)ly - 4, 7, 8, 0x6A5230);
        disc(fb, lx + 0.5f, ly, 2.6f * fl + 0.6f, 0xFFD98A, 256);
    } else {
        rect(fb, (int)x - 8, (int)y - 6, 16, 18, edge);
        rect(fb, (int)x - 7, (int)y - 5, 14, 16, 0x5B5F66);
        disc(fb, x, y - 11, 7.5f, edge, 256); disc(fb, x, y - 11, 6.5f, 0x6B7078, 256);
        rect(fb, (int)(x - 4 + fx * 2), (int)(y - 12 + fy), 8, 2, 0x0E0D0C);
        if (G.shield[i]) {   /* shield raised in front */
            disc(fb, x + fx * 11, y + 1 + fy * 7, 8.5f, edge, 256);
            disc(fb, x + fx * 11, y + 1 + fy * 7, 7.5f, 0x4A4E55, 256);
            disc(fb, x + fx * 11, y + 1 + fy * 7, 2.0f, 0xC9BFA9, 256);
            return;
        }
        disc(fb, x - fx * 9 - fy * 6, y + 2 - fy * 4, 6, edge, 256);
        disc(fb, x - fx * 9 - fy * 6, y + 2 - fy * 4, 5, 0x4A4E55, 256);
        float a = p->face;
        if (p->swing > 0) a += (p->swing / 0.28f - 0.5f) * 2.6f;
        float hx = x + cosf(a) * 9, hy = y + sinf(a) * 9;
        line(fb, hx, hy, hx + cosf(a) * 20, hy + sinf(a) * 20, 1.2f, 0xE9E1CF);
        line(fb, hx - sinf(a) * 4, hy + cosf(a) * 4, hx + sinf(a) * 4, hy - cosf(a) * 4, 1.0f, 0x8A6A3A);
        if (p->swing > 0) ring(fb, x, y, 30, 1.2f, 0xE9E1CF, (int)(p->swing / 0.28f * 160), 0);
    }
}

static Mon mview[MAXM];   /* what to draw: the host's monsters, smoothed on the joining Brick */

static void mon_eyes(Mon *m, float *ex, float *ey, float *gap, double t, int k)
{
    if (m->type == MT_HOLLOW) { *ex = m->x; *ey = m->y - 12 + sinf((float)t * 3 + k) * 1.5f; *gap = 3.0f; }
    else { *ex = m->x; *ey = m->y - 3; *gap = 2.5f; }
}

static void draw_mon(Mon *m, double t, int k)
{
    float x = m->x, y = m->y;
    int dying = m->st == MS_DYING;
    float sink = dying ? (0.6f - m->t) * 18 : 0;
    uint32_t body = m->flash ? 0xE9E1CF : m->type == MT_HOLLOW ? 0x3E4A47 : 0x2F3A38;
    uint32_t rim = 0x141817;
    if (dying) body = mix(body, 0x0E0D0C, (int)((0.6f - m->t) / 0.6f * 256));
    ellipse(fb, x, y + 11, 11, 4, 0x000000, 140);
    if (m->type == MT_HOLLOW) {
        float bob = sinf((float)t * 3 + k) * 1.5f;
        int up = m->st == MS_WINDUP;
        ellipse(fb, x, y + 2 + sink, 10, 13 - sink * 0.5f, rim, 256);
        ellipse(fb, x, y + 2 + sink, 9, 12 - sink * 0.5f, body, 256);
        if (!dying) {
            disc(fb, x, y - 11 + bob, 7.5f, rim, 256); disc(fb, x, y - 11 + bob, 6.5f, body, 256);
            for (int s = -1; s <= 1; s += 2) {
                if (up) line(fb, x + s * 8, y - 4, x + s * 13, y - 19, 1.4f, body);
                else line(fb, x + s * 8, y - 2, x + s * 11, y + 10 + bob, 1.4f, body);
            }
            disc(fb, x - 3, y - 12 + bob, 1.4f, 0x9FF0DA, 256); disc(fb, x + 3, y - 12 + bob, 1.4f, 0x9FF0DA, 256);
        }
    } else {
        float st = m->st == MS_LUNGE ? 1.3f : m->st == MS_WINDUP ? 0.8f : 1.0f;
        for (int l = 0; l < 3; l++) for (int s = -1; s <= 1; s += 2) {
            float ph = sinf((float)t * 18 + l * 2.1f + s) * 3;
            float lx0 = x + s * 6, ly0 = y - 2 + l * 4;
            line(fb, lx0, ly0, lx0 + s * (11 + ph), ly0 + (l - 1) * 7 + 4, 0.9f, body);
        }
        ellipse(fb, x, y + sink, 12 * st, 8 / st, rim, 256);
        ellipse(fb, x, y + sink, 11 * st, 7 / st, body, 256);
        if (!dying) { disc(fb, x - 2.5f, y - 3, 1.3f, 0x9FF0DA, 256); disc(fb, x + 2.5f, y - 3, 1.3f, 0x9FF0DA, 256); }
    }
}

/* the light: lantern circle, plus the brazier if it's lit */
static uint16_t lut[1025];
static void build_lut(void)
{
    for (int i = 0; i <= 1024; i++) {
        float t = sqrtf(i / 1024.0f), v;
        if (t < 0.45f) v = 1; else { float u = (t - 0.45f) / 0.55f; v = 1 - u * u * (3 - 2 * u); }
        lut[i] = (uint16_t)(v * 256);
    }
}
static void light_pass(float lx, float ly, float lr, int braz, int amb, double t)
{
    float br = 74 + 4 * sinf((float)t * 9.0f);
    int r2 = (int)(lr * lr), b2 = (int)(br * br);
    int inv = (1024 << 16) / (r2 > 0 ? r2 : 1), binv = (1024 << 16) / b2;
    int ilx = (int)lx, ily = (int)ly, ibx = (int)BRAZ_X, iby = (int)BRAZ_Y;
    for (int y = 0; y < H; y++) {
        int dy = y - ily, dy2 = dy * dy, by = y - iby, by2 = by * by;
        uint32_t *row = fb + y * W;
        if (dy2 >= r2 && (!braz || by2 >= b2)) {
            if (amb == 0) { for (int x = 0; x < W; x++) row[x] = 0xFF000000u; continue; }
            for (int x = 0; x < W; x++) {
                uint32_t c = row[x];
                row[x] = 0xFF000000u | ((((c >> 16) & 255) * amb >> 8) << 16) | ((((c >> 8) & 255) * amb >> 8) << 8) | ((c & 255) * amb >> 8);
            }
            continue;
        }
        for (int x = 0; x < W; x++) {
            int dx = x - ilx, d2 = dx * dx + dy2, f = 0;
            if (d2 < r2) f = lut[(d2 * inv) >> 16];
            if (braz) { int bx = x - ibx, e2 = bx * bx + by2; if (e2 < b2) { int g = lut[(e2 * binv) >> 16] * 3 / 4; if (g > f) f = g; } }
            uint32_t c = row[x];
            int k = amb + ((256 - amb) * f >> 8);
            int r = (int)(((c >> 16) & 255) * k >> 8) + (f * 20 >> 8);
            int g = (int)(((c >> 8) & 255) * k >> 8) + (f * 9 >> 8);
            int b = (int)((c & 255) * k >> 8);
            row[x] = 0xFF000000u | ((uint32_t)(r > 255 ? 255 : r) << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
}

static void arrow(float fromx, float fromy, float tox, float toy, float dist, uint32_t c)
{
    float dx = tox - fromx, dy = toy - fromy, d = sqrtf(dx * dx + dy * dy);
    if (d < dist + 10) return;
    dx /= d; dy /= d;
    float ax = fromx + dx * dist, ay = fromy + dy * dist;
    tri(fb, ax + dx * 12, ay + dy * 12, ax - dy * 8, ay + dx * 8, ax + dy * 8, ay - dx * 8, c);
}

/* draws the room this Brick's player stands in (vr); everything else stays unseen */
static void draw_world(double t, NP *pa, NP *pb, int view_role, int my_index, int menu, int vr)
{
    float ox = room_ox(vr), oy = room_oy(vr);
    bg = room_bgs[vr];
    memcpy(fb, bg, sizeof(fb));
    int braz_here = G.brazier && vr == start_room;
    if (braz_here) {   /* flame */
        for (int i = 0; i < 3; i++) {
            float fl = sinf((float)t * (11 + i * 3) + i) * 2;
            tri(fb, BRAZ_X - 7 + i * 4, BRAZ_Y - 2, BRAZ_X - 1 + i * 4, BRAZ_Y - 2, BRAZ_X - 4 + i * 4 + fl, BRAZ_Y - 14 - (i == 1 ? 6 : 0), i == 1 ? 0xFFD98A : 0xE8A64A);
        }
    }
    NP lp[2] = { *pa, *pb };   /* local, room-relative copies */
    int inroom[2];
    for (int i = 0; i < 2; i++) { inroom[i] = menu ? i == 0 : room_of(lp[i].x, lp[i].y) == vr; lp[i].x -= ox; lp[i].y -= oy; }
    static Mon lm[MAXM];
    int lantern_idx = G.host_role == LANTERN ? 0 : 1;
    int ord[2 + MAXM], n = 0;
    float ys[2 + MAXM];
    for (int i = 0; i < 2; i++) if (inroom[i]) { ord[n] = i; ys[n++] = lp[i].y + (G.down[i] ? -6 : 0); }
    if (!menu) for (int k = 0; k < MAXM; k++) {
        lm[k] = mview[k];
        if (!lm[k].type || room_of(lm[k].x, lm[k].y) != vr) { lm[k].type = 0; continue; }
        lm[k].x -= ox; lm[k].y -= oy;
        ord[n] = 2 + k; ys[n++] = lm[k].y;
    }
    for (int a = 1; a < n; a++) for (int b = a; b > 0 && ys[b] < ys[b - 1]; b--) {   /* back to front */
        float ty = ys[b]; ys[b] = ys[b - 1]; ys[b - 1] = ty;
        int to = ord[b]; ord[b] = ord[b - 1]; ord[b - 1] = to;
    }
    for (int q = 0; q < n; q++) {
        int i = ord[q];
        if (i < 2) draw_player(&lp[i], i == lantern_idx ? LANTERN : SWORD, i == my_index, t, i);
        else draw_mon(&lm[i - 2], t, i - 2);
    }
    NP *lan = &lp[lantern_idx];
    float flick = 1.0f + 0.025f * sinf((float)t * 13.0f) + 0.015f * sinf((float)t * 31.0f);
    float lx, ly; lantern_pos(lan, &lx, &ly);
    if (G.down[lantern_idx]) { lx = lan->x + 17; ly = lan->y + 5; }
    /* the Sword alone in the dark can just make out themselves */
    static uint32_t patch[56 * 56];
    int self_glow = !menu && view_role == SWORD && !inroom[lantern_idx] && inroom[my_index];
    int px0 = (int)lp[my_index].x - 28, py0 = (int)lp[my_index].y - 32;
    if (self_glow) for (int y = 0; y < 56; y++) for (int x = 0; x < 56; x++) {
        int X = px0 + x, Y = py0 + y;
        patch[y * 56 + x] = (X >= 0 && Y >= 0 && X < W && Y < H) ? fb[Y * W + X] : 0;
    }
    light_pass(lx, ly, inroom[lantern_idx] ? G.radius * flick : 0, braz_here, view_role == LANTERN ? 30 : 0, t);
    if (self_glow) for (int y = 0; y < 56; y++) for (int x = 0; x < 56; x++) {
        int X = px0 + x, Y = py0 + y;
        if (X < 0 || Y < 0 || X >= W || Y >= H) continue;
        float dx = x - 28.0f, dy = y - 30.0f, d = sqrtf(dx * dx + dy * dy) / 26.0f;
        if (d < 1) fb[Y * W + X] = mix(fb[Y * W + X], patch[y * 56 + x], (int)((1 - d) * 115));
    }

    if (view_role == LANTERN) {   /* eyes in the dark that only the lantern sees */
        if (menu) {
            for (int e = 0; e < 3; e++) {
                if (fmod(t * 0.37 + e * 1.7, 5.0) < 0.15) continue;
                float ex = EYES[e][0] + 5 * sinf((float)t * 0.4f + e), ey = EYES[e][1] + 3 * sinf((float)t * 0.3f + e * 2);
                for (int s = -1; s <= 1; s += 2) { disc(fb, ex + s * 6, ey, 4.5f, 0x9FF0DA, 60); disc(fb, ex + s * 6, ey, 2.0f, 0x9FF0DA, 256); }
            }
        } else for (int k = 0; k < MAXM; k++) {
            Mon *m = &lm[k];
            if (!m->type || m->st == MS_DYING) continue;
            float ex, ey, gap; mon_eyes(m, &ex, &ey, &gap, t, k);
            int hot = m->st == MS_WINDUP || m->st == MS_LUNGE;
            for (int s = -1; s <= 1; s += 2) {
                disc(fb, ex + s * gap, ey, hot ? 5.5f : 4.0f, hot ? 0xD8FFF4 : 0x9FF0DA, hot ? 90 : 55);
                disc(fb, ex + s * gap, ey, 1.6f, hot ? 0xFFFFFF : 0x9FF0DA, 256);
            }
        }
    }
    if (menu) return;
    NP *me = &lp[my_index];
    int pi = 1 - my_index;
    if (G.ping_t > 0) {
        int a = G.ping_t > 0.6f ? 220 : (int)(G.ping_t / 0.6f * 220);
        if (view_role == LANTERN) ring(fb, G.ping_x - ox, G.ping_y - oy, 26 + 4 * sinf((float)t * 8), 1.5f, 0x9FF0DA, a, 1);
        else arrow(me->x, me->y, G.ping_x - ox, G.ping_y - oy, 50, 0x9FF0DA);
    }
    if (G.call_t > 0 && room_of(G.call_x, G.call_y) == vr) {
        float k = 1.5f - G.call_t;
        ring(fb, G.call_x - ox, G.call_y - oy, 14 + k * 40, 1.5f, 0xE9E1CF, (int)(G.call_t / 1.5f * 220), 0);
    }
    if (G.down[pi] && !G.down[my_index]) {   /* partner down: show the way to them */
        if (fmod(t, 0.8) < 0.55) arrow(me->x, me->y, lp[pi].x, lp[pi].y, 40, 0xE8A64A);
        if (inroom[pi]) ring(fb, lp[pi].x, lp[pi].y - 4, 20, 1.0f, 0xE8A64A, 120 + (int)(80 * sinf((float)t * 6)), 1);
    } else if (!inroom[pi] && fmod(t, 1.2) < 0.8)   /* partner in another room: which way */
        arrow(me->x, me->y, lp[pi].x, lp[pi].y, 34, pi == lantern_idx ? 0xE8A64A : 0xB9AF9C);
}

/* ---------------- text and HUD (SDL, 1024x768) ---------------- */

static SDL_Renderer *ren;
typedef struct { const FontData *f; SDL_Texture *tex; } Font;
static Font F_TITLE, F_HEAD, F_UI, F_SMALL;

static void font_load(Font *fo, const FontData *f)
{
    fo->f = f;
    uint32_t *px = malloc((size_t)f->aw * f->ah * 4);
    for (int i = 0; i < f->aw * f->ah; i++) px[i] = ((uint32_t)f->px[i] << 24) | 0xFFFFFFu;
    fo->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, f->aw, f->ah);
    SDL_UpdateTexture(fo->tex, NULL, px, f->aw * 4);
    SDL_SetTextureBlendMode(fo->tex, SDL_BLENDMODE_BLEND);
    free(px);
}
static int text_w(Font *fo, const char *s)
{
    int w = 0;
    for (; *s; s++) if (*s >= 32 && *s <= 126) w += fo->f->g[*s - 32].adv;
    return w;
}
/* align: 0 left, 1 centre, 2 right; y is the top of the line */
static void text(Font *fo, int x, int y, int align, uint32_t col, int alpha, const char *s)
{
    if (align == 1) x -= text_w(fo, s) / 2; else if (align == 2) x -= text_w(fo, s);
    SDL_SetTextureColorMod(fo->tex, (col >> 16) & 255, (col >> 8) & 255, col & 255);
    SDL_SetTextureAlphaMod(fo->tex, (Uint8)alpha);
    for (; *s; s++) {
        if (*s < 32 || *s > 126) continue;
        const Glyph *g = &fo->f->g[*s - 32];
        SDL_Rect src = { g->x, g->y, g->w, g->h }, dst = { x + g->ox, y + g->oy, g->w, g->h };
        if (*s != ' ') SDL_RenderCopy(ren, fo->tex, &src, &dst);
        x += g->adv;
    }
}
static void box(int x, int y, int w, int h, uint32_t c, int a)
{
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, (c >> 16) & 255, (c >> 8) & 255, c & 255, (Uint8)a);
    SDL_Rect r = { x, y, w, h };
    SDL_RenderFillRect(ren, &r);
}

#define AMBER 0xE8A64A
#define BONE 0xE9E1CF
#define DIM 0xB9AF9C
#define TEAL 0x9FF0DA

static void pips(int x, int y, int n, int max, int sz, uint32_t c)
{
    for (int i = 0; i < max; i++) {
        box(x + i * (sz + 8), y, sz, sz, i < n ? c : 0x3A342E, i < n ? 235 : 200);
        if (i < n) box(x + i * (sz + 8) + sz / 4, y + sz / 4, sz / 2, sz / 2, 0x0E0D0C, 90);
    }
}

static void draw_hud(double t, int my_index)
{
    int lantern = my_role == LANTERN, pi = 1 - my_index;
    char s[96];
    text(&F_HEAD, 28, 18, 0, lantern ? AMBER : BONE, 255, lantern ? "THE LANTERN" : "THE SWORD");
    pips(28, 62, G.hp[my_index], max_hp(my_index), 20, lantern ? AMBER : BONE);
    if (lantern) {
        text(&F_SMALL, 28, 94, 0, AMBER, 230, "OIL");
        box(72, 96, 204, 16, 0x2A2621, 230);
        box(74, 98, (int)(200 * G.oil), 12, G.oil < 0.25f && fmod(t, 0.6) < 0.3 ? 0x8A4A2A : AMBER, 255);
    }
    text(&F_SMALL, 28, lantern ? 122 : 94, 0, DIM, 200, lantern ? "SWORD" : "LANTERN");
    pips(lantern ? 112 : 128, lantern ? 126 : 98, G.hp[pi], max_hp(pi), 12, DIM);

    snprintf(s, sizeof(s), "FLOOR %d", G.wave);
    text(&F_HEAD, 512, 18, 1, BONE, 230, s);
    if (G.phase == PH_DESCEND) {
        box(0, 0, 1024, 768, 0x000000, (int)fminf(255, (2.5f - G.phase_t) * 160));
        snprintf(s, sizeof(s), "Descending to floor %d...", G.wave + 1);
        text(&F_HEAD, 512, 360, 1, AMBER, 255, s);
    }
    if (lantern) {   /* the Lantern's map of rooms found so far */
        int cs = 30, gp = 6, mx0 = 996 - GRID * (cs + gp), my0 = 80;
        for (int r = 0; r < nrooms; r++) {
            int seen = (G.visited >> r) & 1, near = 0;
            for (int q = 0; q < nrooms && !seen; q++) {
                if (!((G.visited >> q) & 1)) continue;
                int dx = rooms[r].gx - rooms[q].gx, dy = rooms[r].gy - rooms[q].gy;
                if ((dx == 1 && dy == 0 && (rooms[q].doors & D_RIGHT)) || (dx == -1 && dy == 0 && (rooms[q].doors & D_LEFT)) ||
                    (dy == 1 && dx == 0 && (rooms[q].doors & D_DOWN)) || (dy == -1 && dx == 0 && (rooms[q].doors & D_UP))) near = 1;
            }
            if (!seen && !near) continue;
            int x = mx0 + rooms[r].gx * (cs + gp), y = my0 + rooms[r].gy * (cs + gp) * 3 / 4;
            int h = cs * 3 / 4;
            if (seen) {
                box(x, y, cs, h, 0x3A342E, 220);
                if (rooms[r].doors & D_RIGHT) box(x + cs, y + h / 2 - 3, gp, 6, 0x3A342E, 220);
                if (rooms[r].doors & D_DOWN) box(x + cs / 2 - 3, y + h, 6, gp * 3 / 4 + 1, 0x3A342E, 220);
                if (r == stairs_room) box(x + cs / 2 - 5, y + h / 2 - 5, 10, 10, 0x0E0D0C, 255);
            } else box(x + 2, y + 2, cs - 4, h - 4, 0x2A2621, 150);
            for (int i = 0; i < 2; i++) if (room_of(G.p[i].x, G.p[i].y) == r)
                box(x + (i == my_index ? 6 : cs - 14), y + h / 2 - 4, 8, 8, i == my_index ? AMBER : BONE, 255);
        }
    }
    {   /* stairs hint */
        float sx0 = room_ox(stairs_room) + 8.0f * TILE, sy0 = room_oy(stairs_room) + 6.0f * TILE;
        int on = 0;
        for (int i = 0; i < 2; i++) { float dx = G.p[i].x - sx0, dy = G.p[i].y - sy0; if (dx * dx + dy * dy < 44 * 44) on++; }
        if (on == 1 && G.phase == PH_FIGHT) text(&F_UI, 512, 560, 1, BONE, 230, "Both stand on the stairs to go deeper");
    }

    if (lost) snprintf(s, sizeof(s), "NO SIGNAL");
    else if (is_host) snprintf(s, sizeof(s), "HOST  %d/s", rx_rate);
    else snprintf(s, sizeof(s), "LINK %u ms  %d/s", rtt_ms, rx_rate);
    text(&F_SMALL, 996, 24, 2, lost ? 0xD07050 : DIM, 230, s);
    text(&F_SMALL, 996, 48, 2, DIM, 160, my_ip_str);

    if (G.phase == PH_OVER) {
        box(212, 280, 600, 170, 0x000000, 210);
        text(&F_HEAD, 512, 300, 1, 0xD07050, 255, "THE DARK TAKES YOU");
        snprintf(s, sizeof(s), "You reached floor %d", G.wave);
        text(&F_UI, 512, 352, 1, BONE, 255, s);
        text(&F_SMALL, 512, 398, 1, DIM, 220, "A new descent begins...");
    } else if (G.down[my_index]) {
        box(232, 270, 560, 150, 0x000000, 190);
        text(&F_HEAD, 512, 288, 1, 0xD07050, 255, "YOU HAVE FALLEN");
        text(&F_SMALL, 512, 334, 1, BONE, 230, G.down[pi] ? "Both of you are down..." : "Your partner can lift you: they stand by you and hold X");
        box(362, 376, 300, 14, 0x2A2621, 230);
        float tot = lantern ? 15.0f : 20.0f;
        box(364, 378, (int)(296 * fmaxf(0, G.bleed[my_index]) / tot), 10, 0xD07050, 255);
    } else if (G.down[pi]) {
        text(&F_UI, 512, 600, 1, AMBER, (int)(200 + 55 * sinf((float)t * 6)), lantern
             ? "THE SWORD HAS FALLEN - go to them and hold X"
             : "THE LANTERN HAS FALLEN - go to them and hold X");
    } else if (!lantern && G.phase == PH_FIGHT && room_of(G.p[my_index].x, G.p[my_index].y) != room_of(G.p[pi].x, G.p[pi].y))
        text(&F_UI, 512, 640, 1, AMBER, 230, "TOO DARK - follow the arrow to the light");
    else if (!lantern && G.ping_t > 0) text(&F_UI, 512, 640, 1, TEAL, 255, "DANGER - FOLLOW THE ARROW");
    else if (lantern && G.call_t > 0) text(&F_UI, 512, 640, 1, BONE, 255, "THE SWORD CALLS FOR LIGHT");

    box(0, 722, 1024, 46, 0x000000, 170);
    text(&F_SMALL, 512, 734, 1, DIM, 230, lantern
        ? "A raise lantern   R dim   Y ping danger   X brazier / revive   Select+Start quit"
        : "A strike   B shield   Y call for light   X revive   Select+Start quit");
    if (lost) {
        box(262, 330, 500, 100, 0x000000, 200);
        text(&F_UI, 512, 352, 1, BONE, 255, is_host ? "Waiting for your partner..." : "Reconnecting to the host...");
        text(&F_SMALL, 512, 392, 1, DIM, 220, "Make sure both Bricks are on the same Wi-Fi");
    }
}

/* ---------------- sound (made by the game, no audio files) ---------------- */

enum { WV_SINE, WV_SQUARE, WV_NOISE };
typedef struct { int on, wave; float t, dur, f0, f1, vol, ph, lp, cut; uint32_t r; } Voice;
static Voice vox[16];
static SDL_AudioDeviceID adev;
static float amb_ph1, amb_ph2, amb_lp, amb_lfo;
#define SR 22050

static void audio_cb(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    int16_t *out = (int16_t *)stream;
    int n = len / 2;
    for (int s = 0; s < n; s++) {
        float mixv = 0;
        /* the room's low hum */
        amb_ph1 += 55.0f / SR; amb_ph2 += 82.4f / SR; amb_lfo += 0.07f / SR;
        if (amb_ph1 > 1) amb_ph1 -= 1;
        if (amb_ph2 > 1) amb_ph2 -= 1;
        if (amb_lfo > 1) amb_lfo -= 1;
        static uint32_t ar = 99;
        ar ^= ar << 13; ar ^= ar >> 17; ar ^= ar << 5;
        amb_lp += (((int)(ar & 0xFFFF) - 32768) / 32768.0f - amb_lp) * 0.01f;
        float sw = 0.6f + 0.4f * sinf(amb_lfo * 6.2832f);
        mixv += (sinf(amb_ph1 * 6.2832f) * 0.035f + sinf(amb_ph2 * 6.2832f) * 0.02f) * sw + amb_lp * 0.18f;
        for (int v = 0; v < 16; v++) {
            Voice *o = &vox[v];
            if (!o->on) continue;
            float u = o->t / o->dur;
            if (u >= 1) { o->on = 0; continue; }
            float f = o->f0 * powf(o->f1 / o->f0, u);
            float env = (o->t < 0.006f ? o->t / 0.006f : 1.0f) * (1 - u) * (1 - u);
            float x;
            o->ph += f / SR; if (o->ph > 1) o->ph -= 1;
            if (o->wave == WV_SINE) x = sinf(o->ph * 6.2832f);
            else if (o->wave == WV_SQUARE) x = (o->ph < 0.5f ? 0.6f : -0.6f);
            else {
                o->r ^= o->r << 13; o->r ^= o->r >> 17; o->r ^= o->r << 5;
                float nz = ((int)(o->r & 0xFFFF) - 32768) / 32768.0f;
                float c = fminf(1.0f, f / SR * 6.2832f);
                o->lp += (nz - o->lp) * c;
                x = o->lp * 1.6f;
            }
            mixv += x * env * o->vol;
            o->t += 1.0f / SR;
        }
        mixv = mixv > 1 ? 1 : mixv < -1 ? -1 : mixv;
        out[s] = (int16_t)(mixv * 26000);
    }
}

static void tone(int wave, float f0, float f1, float dur, float vol)
{
    if (!adev || vol <= 0.01f) return;
    SDL_LockAudioDevice(adev);
    int best = 0;
    for (int v = 0; v < 16; v++) { if (!vox[v].on) { best = v; break; } if (vox[v].t / vox[v].dur > vox[best].t / vox[best].dur) best = v; }
    Voice *o = &vox[best];
    memset(o, 0, sizeof(*o));
    o->on = 1; o->wave = wave; o->f0 = f0; o->f1 = f1; o->dur = dur; o->vol = vol; o->r = 0x9E3779B9u ^ (uint32_t)(f0 * 977);
    SDL_UnlockAudioDevice(adev);
}

static void audio_open(void)
{
    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq = SR; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 512; want.callback = audio_cb;
    adev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!adev) { printf("no audio: %s\n", SDL_GetError()); return; }
    SDL_PauseAudioDevice(adev, 0);
}

enum { S_SWOOSH, S_HIT, S_HURT, S_STING, S_BLOCK, S_DEATH, S_WAVE, S_REVIVE, S_DOWN, S_PING, S_CALL, S_LIGHT, S_OVER };
static void sfx(int s, float v)
{
    switch (s) {
    case S_SWOOSH: tone(WV_NOISE, 2400, 500, 0.18f, 0.35f * v); break;
    case S_HIT: tone(WV_SINE, 170, 55, 0.16f, 0.7f * v); tone(WV_NOISE, 1800, 300, 0.07f, 0.4f * v); break;
    case S_HURT: tone(WV_SINE, 120, 45, 0.32f, 0.8f * v); tone(WV_SQUARE, 210, 100, 0.14f, 0.18f * v); break;
    case S_STING: tone(WV_SINE, 740, 700, 0.55f, 0.16f * v); tone(WV_SINE, 784, 760, 0.55f, 0.14f * v); tone(WV_NOISE, 5000, 3000, 0.08f, 0.12f * v); break;
    case S_BLOCK: tone(WV_SQUARE, 980, 760, 0.09f, 0.25f * v); tone(WV_NOISE, 4000, 1200, 0.06f, 0.3f * v); break;
    case S_DEATH: tone(WV_NOISE, 900, 80, 0.6f, 0.35f * v); tone(WV_SINE, 160, 40, 0.5f, 0.3f * v); break;
    case S_WAVE: tone(WV_SINE, 75, 38, 0.7f, 0.9f * v); tone(WV_NOISE, 300, 60, 0.4f, 0.3f * v); break;
    case S_REVIVE: tone(WV_SINE, 523, 784, 0.6f, 0.3f * v); tone(WV_SINE, 659, 988, 0.6f, 0.2f * v); break;
    case S_DOWN: tone(WV_SINE, 330, 70, 1.1f, 0.5f * v); tone(WV_NOISE, 600, 100, 0.6f, 0.2f * v); break;
    case S_PING: tone(WV_SINE, 1320, 1320, 0.3f, 0.25f * v); tone(WV_SINE, 1980, 1980, 0.2f, 0.1f * v); break;
    case S_CALL: tone(WV_SINE, 440, 660, 0.35f, 0.3f * v); break;
    case S_LIGHT: tone(WV_NOISE, 500, 200, 0.7f, 0.4f * v); break;
    case S_OVER: tone(WV_SINE, 110, 36, 2.2f, 0.7f * v); tone(WV_SINE, 116, 38, 2.2f, 0.5f * v); break;
    }
}

/* sounds come from changes in the shared state, so both Bricks hear the same thing */
static State PG;
static double next_drip = 3;
static void sound_events(double t, int my_index, NP *me_pos)
{
    if (!have_state && !is_host) return;
    if (prime_sound) { PG = G; prime_sound = 0; return; }
    for (int k = 0; k < MAXM; k++) {
        Mon *a = &PG.m[k], *b = &G.m[k];
        if (!b->type) continue;
        float dx = b->x - me_pos->x, dy = b->y - me_pos->y;
        float v = fmaxf(0.25f, 1.0f - sqrtf(dx * dx + dy * dy) / 400.0f);
        if (a->type == b->type) {
            if (b->hp < a->hp) sfx(b->st == MS_DYING ? S_DEATH : S_HIT, v);
            if (b->st != a->st && (b->st == MS_WINDUP)) sfx(S_STING, v);
        }
    }
    for (int i = 0; i < 2; i++) {
        float v = i == my_index ? 1.0f : 0.6f;
        if (G.hp[i] < PG.hp[i] && G.phase == PH_FIGHT) sfx(S_HURT, v);
        if (G.down[i] && !PG.down[i]) sfx(S_DOWN, v);
        if (!G.down[i] && PG.down[i] && G.phase == PH_FIGHT) sfx(S_REVIVE, 1);
        int mine = !is_host && i == my_index;   /* the joining Brick plays its own swing at once */
        if (!mine && G.p[i].swing > 0.2f && PG.p[i].swing <= 0.2f) sfx(S_SWOOSH, v);
    }
    if (G.blocks != PG.blocks) sfx(S_BLOCK, 1);
    if (G.wave != PG.wave && G.phase == PH_FIGHT) sfx(S_WAVE, 1);
    if (G.phase == PH_OVER && PG.phase != PH_OVER) sfx(S_OVER, 1);
    if (G.ping_t > PG.ping_t + 0.5f) sfx(S_PING, 1);
    if (G.call_t > PG.call_t + 0.5f) sfx(S_CALL, 1);
    if (G.brazier && !PG.brazier) sfx(S_LIGHT, 1);
    if (t > next_drip) {   /* the crypt drips and creaks */
        next_drip = t + 3 + frand() * 6;
        if (frand() < 0.7f) tone(WV_SINE, 1500 + frand() * 600, 900, 0.09f, 0.12f);
        else tone(WV_SQUARE, 95, 70, 0.8f, 0.05f);
    }
    PG = G;
}

static void draw_toast(void)
{
    if (toast_t <= 0) return;
    int a = toast_t > 0.6f ? 255 : (int)(toast_t / 0.6f * 255);
    int w = text_w(&F_UI, toast) + 48;
    box(512 - w / 2, 572, w, 44, 0x000000, a * 3 / 4);
    text(&F_UI, 512, 580, 1, BONE, a, toast);
}

static void draw_menu(double t)
{
    char s[96];
    text(&F_TITLE, 512, 120, 1, AMBER, 255, "LANTERN BEARER");
    text(&F_SMALL, 512, 196, 1, DIM, 220, "v" VERSION);
    if (mode == M_TITLE) {
        const char *items[3] = { "Host a game", "Join on this Wi-Fi", "Join by address" };
        for (int i = 0; i < 3; i++) {
            if (i == menu_sel) box(352, 300 + i * 64, 320, 50, AMBER, 40);
            text(&F_HEAD, 512, 306 + i * 64, 1, i == menu_sel ? AMBER : DIM, 255, items[i]);
        }
        text(&F_SMALL, 512, 520, 1, DIM, 200, "Same Wi-Fi: host and join.  Far apart: host at home, join by address.");
    } else if (mode == M_HOSTING) {
        text(&F_HEAD, 512, 280, 1, BONE, 255, "Waiting for your partner");
        for (int i = 0; i < (int)(fmod(t, 1.2) / 0.3); i++) box(488 + i * 16, 328, 8, 8, AMBER, 255);
        snprintf(s, sizeof(s), "You will carry:   <  %s  >", host_pick == LANTERN ? "THE LANTERN" : "THE SWORD");
        text(&F_UI, 512, 380, 1, host_pick == LANTERN ? AMBER : BONE, 255, s);
        snprintf(s, sizeof(s), "This Brick: %s  (%s)", my_name, my_ip_str);
        text(&F_SMALL, 512, 440, 1, DIM, 220, s);
        text(&F_SMALL, 512, 470, 1, DIM, 180, "Left / Right to choose your role.  B to go back.");
        snprintf(s, sizeof(s), "Online: forward UDP port %d to %s on your router", PORT, my_ip_str);
        text(&F_SMALL, 512, 520, 1, AMBER, 200, s);
    } else if (mode == M_SEARCH) {
        text(&F_HEAD, 512, 250, 1, BONE, 255, nfound ? "Choose a game to join" : "Looking for a game...");
        for (int i = 0; i < nfound; i++) {
            if (i == menu_sel) box(272, 304 + i * 52, 480, 44, AMBER, 40);
            snprintf(s, sizeof(s), "%s%s", found[i].name, found[i].busy ? "  (playing)" : "");
            text(&F_UI, 300, 312 + i * 52, 0, i == menu_sel ? AMBER : BONE, 255, s);
            text(&F_SMALL, 724, 315 + i * 52, 2, DIM, 220, found[i].role == LANTERN ? "you'd carry the sword" : "you'd carry the lantern");
        }
        snprintf(s, sizeof(s), "This Brick: %s", my_ip_str);
        text(&F_SMALL, 512, 640, 1, DIM, 200, s);
        text(&F_SMALL, 512, 668, 1, DIM, 180, "A to join.  B to go back.");
    } else if (mode == M_JOINING) {
        text(&F_HEAD, 512, 300, 1, BONE, 255, "Joining...");
        if (peer_port && now_s() - join_t > 8) {
            text(&F_SMALL, 512, 350, 1, AMBER, 230, "No answer yet - still trying.");
            text(&F_SMALL, 512, 378, 1, DIM, 210, "Check the host is waiting, the address, and the port forward.");
        }
        text(&F_SMALL, 512, 420, 1, DIM, 200, "B to cancel");
    } else if (mode == M_ADDR) {
        text(&F_HEAD, 512, 250, 1, BONE, 255, "Join by address");
        text(&F_SMALL, 512, 296, 1, DIM, 210, "Your home's internet address (search 'what is my IP' at home)");
        for (int i = 0; i < 4; i++) {
            int x = 512 - 2 * 120 + i * 120 + 10;
            box(x, 340, 100, 64, i == addr_sel ? AMBER : 0x2A2621, i == addr_sel ? 70 : 200);
            snprintf(s, sizeof(s), "%d", addr[i]);
            text(&F_HEAD, x + 50, 352, 1, i == addr_sel ? AMBER : BONE, 255, s);
            if (i < 3) text(&F_HEAD, x + 110, 352, 1, DIM, 255, ".");
        }
        text(&F_SMALL, 512, 440, 1, DIM, 210, "Left/Right pick a number.  Up/Down change it (hold to run).  L/R by 10.");
        text(&F_SMALL, 512, 470, 1, DIM, 210, "A to join.  B to go back.");
    }
}

/* ---------------- input ---------------- */

static void load_config(void)
{
    int def[B_COUNT] = { -1, -1, -1, -1, 1, 0, 3, 2, 4, 5, 7, 6, 8 };
    memcpy(raw_btn, def, sizeof(def));
    FILE *f = fopen("controls.cfg", "r");
    if (!f) return;
    char ln[160];
    while (fgets(ln, sizeof(ln), f)) {
        char k[32], v[96];
        if (ln[0] == '#' || sscanf(ln, " %31[^= ] = %95[^\n]", k, v) != 2) continue;
        if (!strcmp(k, "labels")) nintendo_labels = !strncmp(v, "nintendo", 8);
        else if (!strncmp(k, "raw_", 4))
            for (int i = 0; i < B_COUNT; i++) if (!strcmp(k + 4, BNAME[i])) raw_btn[i] = atoi(v);
    }
    fclose(f);
}

static void load_addr(void)
{
    FILE *f = fopen("address.txt", "r");
    if (!f) return;
    int a, b, c, d;
    if (fscanf(f, "%d.%d.%d.%d", &a, &b, &c, &d) == 4) { addr[0] = a & 255; addr[1] = b & 255; addr[2] = c & 255; addr[3] = d & 255; }
    fclose(f);
}
static void save_addr(void)
{
    FILE *f = fopen("address.txt", "w");
    if (!f) return;
    fprintf(f, "%d.%d.%d.%d\n", addr[0], addr[1], addr[2], addr[3]);
    fclose(f);
}
static void addr_step(int b)
{
    int d = b == B_UP ? 1 : b == B_DOWN ? -1 : b == B_R1 ? 10 : b == B_L1 ? -10 : 0;
    if (d) addr[addr_sel] = (addr[addr_sel] + d + 256) % 256;
}

static void menu_press(int b)
{
    double t = now_s();
    if (mode == M_TITLE) {
        if (b == B_UP) menu_sel = (menu_sel + 2) % 3;
        else if (b == B_DOWN) menu_sel = (menu_sel + 1) % 3;
        else if (b == B_A) {
            if (!my_ip) { net_find_ip(); if (!my_ip) { say("Connect this Brick to Wi-Fi first"); return; } }
            if (menu_sel == 0) { is_host = 1; mode = M_HOSTING; last_announce = 0; }
            else if (menu_sel == 1) { is_host = 0; mode = M_SEARCH; nfound = 0; menu_sel = 0; last_probe = t - 10; }
            else { is_host = 0; mode = M_ADDR; addr_sel = 0; }
        }
    } else if (mode == M_ADDR) {
        if (b == B_LEFT) addr_sel = (addr_sel + 3) % 4;
        else if (b == B_RIGHT) addr_sel = (addr_sel + 1) % 4;
        else if (b == B_A) {
            save_addr();
            peer_ip = htonl(((uint32_t)addr[0] << 24) | ((uint32_t)addr[1] << 16) | ((uint32_t)addr[2] << 8) | (uint32_t)addr[3]);
            peer_port = htons(PORT); mode = M_JOINING; last_hello = 0; in_seq = 0; join_t = t;
        }
        else if (b == B_B) { mode = M_TITLE; menu_sel = 2; }
        else addr_step(b);
    } else if (mode == M_HOSTING) {
        if (b == B_LEFT || b == B_RIGHT) host_pick = 1 - host_pick;
        else if (b == B_B) { mode = M_TITLE; menu_sel = 0; }
    } else if (mode == M_SEARCH) {
        if (b == B_UP && menu_sel > 0) menu_sel--;
        else if (b == B_DOWN && menu_sel < nfound - 1) menu_sel++;
        else if (b == B_A && nfound > 0) { peer_ip = found[menu_sel].ip; peer_port = 0; mode = M_JOINING; join_t = t; last_hello = 0; in_seq = 0; }
        else if (b == B_B) { mode = M_TITLE; menu_sel = 1; }
    } else if (mode == M_JOINING) {
        if (b == B_B) { if (peer_port) mode = M_ADDR; else { mode = M_SEARCH; nfound = 0; menu_sel = 0; } }
    }
}

static void press(int b)
{
    if (b < 0 || b >= B_COUNT || held[b]) return;
    held[b] = 1;
    if (held[B_SELECT] && held[B_START]) { running = 0; return; }
    if (mode != M_PLAY) menu_press(b);
}
static void release(int b) { if (b >= 0 && b < B_COUNT) held[b] = 0; }
static int swap_label(int b)
{
    if (!nintendo_labels) return b;
    switch (b) { case B_A: return B_B; case B_B: return B_A; case B_X: return B_Y; case B_Y: return B_X; }
    return b;
}
static int key_to_btn(SDL_Keycode k)
{
    switch (k) {
    case SDLK_UP: return B_UP; case SDLK_DOWN: return B_DOWN; case SDLK_LEFT: return B_LEFT; case SDLK_RIGHT: return B_RIGHT;
    case SDLK_z: return B_A; case SDLK_x: return B_B; case SDLK_a: return B_X; case SDLK_s: return B_Y;
    case SDLK_q: return B_L1; case SDLK_w: return B_R1; case SDLK_RETURN: return B_START; case SDLK_BACKSPACE: return B_SELECT;
    case SDLK_ESCAPE: running = 0; return -1;
    }
    return -1;
}
static int cbutton_to_btn(int cb)
{
    switch (cb) {
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return B_UP;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return B_DOWN;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return B_LEFT;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return B_RIGHT;
    case SDL_CONTROLLER_BUTTON_A: return swap_label(B_A);
    case SDL_CONTROLLER_BUTTON_B: return swap_label(B_B);
    case SDL_CONTROLLER_BUTTON_X: return swap_label(B_X);
    case SDL_CONTROLLER_BUTTON_Y: return swap_label(B_Y);
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return B_L1;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return B_R1;
    case SDL_CONTROLLER_BUTTON_START: return B_START;
    case SDL_CONTROLLER_BUTTON_BACK: return B_SELECT;
    case SDL_CONTROLLER_BUTTON_GUIDE: return B_MENU;
    }
    return -1;
}
static uint16_t btn_mask(void) { uint16_t m = 0; for (int i = 0; i < B_COUNT; i++) if (held[i]) m |= (uint16_t)(1 << i); return m; }
static float axis(int v) { float f = v / 32767.0f; return fabsf(f) < 0.25f ? 0 : f > 1 ? 1 : f < -1 ? -1 : f; }

/* ---------------- main ---------------- */

static void on_signal(int s) { (void)s; running = 0; }

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("Lantern Bearer v%s (connection test)\n", VERSION);
    load_config();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK | SDL_INIT_AUDIO) != 0 &&
        SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    perf0 = SDL_GetPerformanceCounter();
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");
    SDL_Window *win = SDL_CreateWindow("Lantern Bearer", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 1024, 768, SDL_WINDOW_FULLSCREEN_DESKTOP);
    if (!win) win = SDL_CreateWindow("Lantern Bearer", 0, 0, 1024, 768, 0);
    if (!win) { printf("window failed: %s\n", SDL_GetError()); return 1; }
    SDL_ShowCursor(SDL_DISABLE);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { printf("renderer failed: %s\n", SDL_GetError()); return 1; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    SDL_RenderSetLogicalSize(ren, 1024, 768);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
    font_load(&F_TITLE, &FONT_TITLE); font_load(&F_HEAD, &FONT_HEAD);
    font_load(&F_UI, &FONT_UI); font_load(&F_SMALL, &FONT_SMALL);
    {
        int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
        printf("screen %dx%d\n", ow, oh);
    }

    SDL_GameController *pad = NULL;
    SDL_Joystick *joy = NULL;
    printf("joysticks: %d\n", SDL_NumJoysticks());
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        printf("  %d: %s (mapped: %s)\n", i, SDL_JoystickNameForIndex(i), SDL_IsGameController(i) ? "yes" : "no");
        if (!pad && !joy) { if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i); else joy = SDL_JoystickOpen(i); }
    }

    audio_open();
    build_lut();
    gen_floor(7, 1);   /* a floor for the menu backdrop */
    load_addr();
    net_open();
    net_find_ip();
    printf("this Brick: %s\n", my_ip_str);

    double last = now_s(), acc = 0;
    uint16_t prev_mine = 0, prev[2] = { 0, 0 };
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: running = 0; break;
            case SDL_KEYDOWN: if (!e.key.repeat) press(key_to_btn(e.key.keysym.sym)); break;
            case SDL_KEYUP: release(key_to_btn(e.key.keysym.sym)); break;
            case SDL_CONTROLLERBUTTONDOWN: press(cbutton_to_btn(e.cbutton.button)); break;
            case SDL_CONTROLLERBUTTONUP: release(cbutton_to_btn(e.cbutton.button)); break;
            case SDL_CONTROLLERAXISMOTION:
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) stick_x = axis(e.caxis.value);
                if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) stick_y = axis(e.caxis.value);
                break;
            case SDL_JOYBUTTONDOWN: case SDL_JOYBUTTONUP:
                if (pad) break;
                if (e.type == SDL_JOYBUTTONDOWN) printf("raw button %d down\n", e.jbutton.button);
                for (int b = 0; b < B_COUNT; b++)
                    if (raw_btn[b] == e.jbutton.button) { if (e.type == SDL_JOYBUTTONDOWN) press(b); else release(b); }
                break;
            case SDL_JOYHATMOTION:
                if (pad) break;
                {
                    Uint8 v = e.jhat.value;
                    int want[4] = { !!(v & SDL_HAT_UP), !!(v & SDL_HAT_DOWN), !!(v & SDL_HAT_LEFT), !!(v & SDL_HAT_RIGHT) };
                    for (int i = 0; i < 4; i++) { if (want[i] && !held[B_UP + i]) press(B_UP + i); if (!want[i] && held[B_UP + i]) release(B_UP + i); }
                }
                break;
            case SDL_JOYAXISMOTION:
                if (pad) break;
                if (e.jaxis.axis == 0) stick_x = axis(e.jaxis.value);
                if (e.jaxis.axis == 1) stick_y = axis(e.jaxis.value);
                break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!pad) { pad = SDL_GameControllerOpen(e.cdevice.which); if (pad && joy) { SDL_JoystickClose(joy); joy = NULL; } }
                break;
            }
        }

        double t = now_s(), dt = t - last;
        last = t;
        if (dt > 0.1) dt = 0.1;
        if (toast_t > 0) toast_t -= (float)dt;
        uint16_t mine = btn_mask();
        {   /* hold Up/Down on the address screen to run through numbers */
            static double rep_t;
            int hb = held[B_UP] ? B_UP : held[B_DOWN] ? B_DOWN : -1;
            if (mode != M_ADDR || hb < 0) rep_t = t + 0.4;
            else if (t > rep_t) { rep_t = t + 0.05; addr_step(hb); }
        }
        net_tick(t, mine);
        if (mode == M_PLAY && !is_host && have_state && (G.seed != built_seed || G.wave != built_floor)) gen_floor(G.seed, G.wave);

        if (mode == M_PLAY) {
            acc += dt;
            while (acc >= 1.0 / 60.0) {
                acc -= 1.0 / 60.0;
                if (is_host) {
                    uint16_t btn[2] = { mine, peer_btn };
                    float sx[2] = { stick_x, peer_sx }, sy[2] = { stick_y, peer_sy };
                    sim_step(1.0f / 60.0f, btn, prev, sx, sy);
                    prev[0] = mine; prev[1] = peer_btn;
                } else if (have_state) {
                    int shield = my_role == SWORD && (mine & (1 << B_B));
                    if (!G.down[1]) walk(&pred, mine, stick_x, stick_y, 1.0f / 60.0f, shield ? 0.5f : 1.0f);   /* feel your own steps at once */
                    if ((mine & ~prev_mine & (1 << B_A)) && my_role == SWORD && !shield && !G.down[1]) { pred.swing = 0.28f; sfx(S_SWOOSH, 1); }
                    if (pred.swing > 0) pred.swing -= 1.0f / 60.0f;
                    prev_mine = mine;
                }
            }
            NP a, b;
            int my_index = is_host ? 0 : 1;
            if (is_host) { a = G.p[0]; b = G.p[1]; }
            else {
                float k = fminf(1.0f, (float)dt * 15.0f);
                other_disp.x += (G.p[0].x - other_disp.x) * k;
                other_disp.y += (G.p[0].y - other_disp.y) * k;
                other_disp.face = G.p[0].face; other_disp.swing = G.p[0].swing;
                a = other_disp; b = pred;
                if (my_role == SWORD && G.p[1].swing > pred.swing) b.swing = G.p[1].swing;
            }
            for (int k = 0; k < MAXM; k++) {   /* monsters: exact on the host, smoothed on the joining Brick */
                Mon *src = &G.m[k], *dst = &mview[k];
                float ex = src->x - dst->x, ey = src->y - dst->y;
                if (is_host || dst->type != src->type || ex * ex + ey * ey > 60 * 60) *dst = *src;
                else {
                    float k2 = fminf(1.0f, (float)dt * 15.0f);
                    float nx = dst->x + ex * k2, ny = dst->y + ey * k2;
                    *dst = *src; dst->x = nx; dst->y = ny;
                }
            }
            sound_events(t, my_index, my_index == 0 ? &a : &b);
            NP *mp = my_index == 0 ? &a : &b;
            int vr = room_of(mp->x, mp->y);
            if (vr < 0) vr = start_room;
            draw_world(t, &a, &b, my_role, my_index, 0, vr);
            SDL_UpdateTexture(tex, NULL, fb, W * 4);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            draw_hud(t, my_index);
        } else {
            /* menus: the room glimmers behind, lit by a wandering lantern */
            NP a = { 256 + 60 * sinf((float)t * 0.3f), 210 + 30 * sinf((float)t * 0.21f), (float)t * 0.2f, 0 };
            NP b = { -100, -100, 0, 0 };
            memset(&G, 0, sizeof(G)); G.radius = 110;
            if (built_seed != 7) gen_floor(7, 1);
            a.x += room_ox(start_room); a.y += room_oy(start_room);
            draw_world(t, &a, &b, LANTERN, 1, 1, start_room);
            SDL_UpdateTexture(tex, NULL, fb, W * 4);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            box(0, 0, 1024, 768, 0x000000, 150);
            draw_menu(t);
        }
        draw_toast();
        SDL_RenderPresent(ren);
        double spent = now_s() - t;
        if (spent < 1.0 / 60.0) SDL_Delay((Uint32)((1.0 / 60.0 - spent) * 1000));
    }

    if (mode == M_PLAY && peer_ip) { Hdr bye; peer_send(&bye, sizeof(bye), P_BYE); }
    if (sock >= 0) close(sock);
    if (pad) SDL_GameControllerClose(pad);
    if (joy) SDL_JoystickClose(joy);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("bye\n");
    return 0;
}
