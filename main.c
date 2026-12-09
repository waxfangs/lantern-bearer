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

#define VERSION "0.1"
#define W 512
#define H 384
#define TILE 32
#define MW 16
#define MH 12
#define PORT 47474
#define MAGIC 0x42544E4Cu
#define PROTO 1
#define RGB(c) (0xFF000000u | (uint32_t)(c))

enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_X, B_Y, B_L1, B_R1, B_START, B_SELECT, B_MENU, B_COUNT };
static const char *BNAME[B_COUNT] = { "up","down","left","right","a","b","x","y","l1","r1","start","select","menu" };
enum { LANTERN = 0, SWORD = 1 };
enum { M_TITLE, M_HOSTING, M_SEARCH, M_JOINING, M_PLAY };

static volatile int running = 1;
static int held[B_COUNT], nintendo_labels = 1, raw_btn[B_COUNT];
static float stick_x, stick_y;
static Uint64 perf0;
static double now_s(void) { return (double)(SDL_GetPerformanceCounter() - perf0) / (double)SDL_GetPerformanceFrequency(); }
static uint32_t now_ms(void) { return (uint32_t)(now_s() * 1000.0); }

/* ---------------- the room ---------------- */

static const char *MAP[MH] = {
    "################",
    "################",
    "#......B.......#",
    "#..P........P..#",
    "#..............#",
    "#.....,........#",
    "#..........,...#",
    "#..P........P..#",
    "#..............#",
    "#.c.........u..#",
    "#..............#",
    "################",
};
static const float BRAZ_X = 7.5f * TILE, BRAZ_Y = 2.5f * TILE;
static const float EYES[3][2] = { { 52, 330 }, { 470, 150 }, { 440, 336 } };

static int solid_at(float x, float y)
{
    int tx = (int)(x / TILE), ty = (int)(y / TILE);
    if (x < 0 || y < 0 || tx >= MW || ty >= MH) return 1;
    return strchr("#PBcu", MAP[ty][tx]) != NULL;
}

/* ---------------- shared game state (host owns it) ---------------- */

typedef struct __attribute__((packed)) { float x, y, face, swing; } NP;
typedef struct __attribute__((packed)) { uint32_t magic; uint8_t proto, type; } Hdr;
enum { P_ANNOUNCE = 1, P_PROBE, P_HELLO, P_WELCOME, P_INPUT, P_STATE, P_BYE };
typedef struct __attribute__((packed)) { Hdr h; char name[24]; uint8_t host_role, busy; } Announce;
typedef struct __attribute__((packed)) { Hdr h; char name[24]; } Hello;
typedef struct __attribute__((packed)) { Hdr h; uint8_t your_role; char name[24]; } Welcome;
typedef struct __attribute__((packed)) { Hdr h; uint32_t seq, t_ms; uint16_t btn; int8_t sx, sy; } Input;
typedef struct __attribute__((packed)) {
    Hdr h; uint32_t seq, echo_ms; uint8_t host_role, brazier, pad1, pad2;
    NP p[2]; float oil, radius, ping_x, ping_y, ping_t, call_x, call_y, call_t;
} State;

static State G;            /* host: the truth; joiner: the latest copy received */
static int mode = M_TITLE, menu_sel = 0, is_host = 0, my_role = LANTERN, host_pick = LANTERN;
static int lost = 0;
static NP pred, other_disp;   /* joiner: predicted self, smoothed partner */
static int have_state = 0;

static void reset_game(void)
{
    memset(&G, 0, sizeof(G));
    G.p[0].x = 7.0f * TILE; G.p[0].y = 6.5f * TILE; G.p[0].face = -1.57f;
    G.p[1].x = 9.0f * TILE; G.p[1].y = 6.5f * TILE; G.p[1].face = -1.57f;
    G.oil = 1.0f; G.radius = 96.0f;
    pred = G.p[1]; other_disp = G.p[0];
}

static void move_p(NP *p, float dx, float dy)
{
    const float R = 9.0f;
    float nx = p->x + dx, ny = p->y + dy;
    if (!solid_at(nx - R, p->y - R) && !solid_at(nx + R, p->y - R) && !solid_at(nx - R, p->y + R) && !solid_at(nx + R, p->y + R)) p->x = nx;
    if (!solid_at(p->x - R, ny - R) && !solid_at(p->x + R, ny - R) && !solid_at(p->x - R, ny + R) && !solid_at(p->x + R, ny + R)) p->y = ny;
}

static void walk(NP *p, uint16_t btn, float sx, float sy, float dt)
{
    float dx = (float)(!!(btn & (1 << B_RIGHT)) - !!(btn & (1 << B_LEFT)));
    float dy = (float)(!!(btn & (1 << B_DOWN)) - !!(btn & (1 << B_UP)));
    if (fabsf(sx) > 0.3f || fabsf(sy) > 0.3f) { dx = sx; dy = sy; }
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f) return;
    if (len > 1) { dx /= len; dy /= len; }
    p->face = atan2f(dy, dx);
    move_p(p, dx * 95.0f * dt, dy * 95.0f * dt);
}

static char toast[64];
static float toast_t;
static void say(const char *s) { snprintf(toast, sizeof(toast), "%s", s); toast_t = 2.5f; }

/* one host simulation step; btn/prev for both players */
static void sim_step(float dt, uint16_t btn[2], uint16_t prev[2], float sx[2], float sy[2])
{
    for (int i = 0; i < 2; i++) {
        NP *p = &G.p[i];
        uint16_t b = btn[i], pressed = b & ~prev[i];
        int role = i == 0 ? G.host_role : 1 - G.host_role;
        walk(p, b, sx[i], sy[i], dt);
        if (p->swing > 0) p->swing -= dt;
        if (role == LANTERN) {
            int raised = !!(b & (1 << B_A)), dim = !!(b & (1 << B_R1));
            float target = G.oil <= 0 ? 34 : dim ? 52 : raised ? 150 : 96;
            G.radius += (target - G.radius) * fminf(1.0f, dt * 6.0f);
            float drain = dim ? 0.4f : raised ? 3.0f : 1.0f;
            G.oil -= drain * dt / 240.0f;
            if (G.oil < 0) G.oil = 0;
            if (pressed & (1 << B_Y)) {   /* ping: the nearest lurking thing, else straight ahead */
                float best = 260 * 260; G.ping_x = p->x + cosf(p->face) * 120; G.ping_y = p->y + sinf(p->face) * 120;
                for (int e = 0; e < 3; e++) {
                    float ex = EYES[e][0] - p->x, ey = EYES[e][1] - p->y, d = ex * ex + ey * ey;
                    if (d < best) { best = d; G.ping_x = EYES[e][0]; G.ping_y = EYES[e][1]; }
                }
                G.ping_t = 3.0f;
            }
            if (pressed & (1 << B_X)) {
                float bx = p->x - BRAZ_X, by = p->y - BRAZ_Y;
                if (bx * bx + by * by < 50 * 50) {
                    if (!G.brazier) { G.brazier = 1; if (is_host) say("The brazier is lit"); }
                    G.oil = 1.0f;
                }
            }
        } else {
            if (pressed & (1 << B_A)) p->swing = 0.28f;
            if (pressed & (1 << B_Y)) { G.call_x = p->x; G.call_y = p->y; G.call_t = 1.5f; }
        }
    }
    if (G.ping_t > 0) G.ping_t -= dt;
    if (G.call_t > 0) G.call_t -= dt;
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

static void net_send(uint32_t ip, void *buf, int n, int type)
{
    if (sock < 0 || !ip) return;
    Hdr *h = (Hdr *)buf;
    h->magic = MAGIC; h->proto = PROTO; h->type = (uint8_t)type;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = ip;
    sendto(sock, buf, (size_t)n, 0, (struct sockaddr *)&a, sizeof(a));
}

static void send_announce(uint32_t ip)
{
    Announce p; memset(&p, 0, sizeof(p));
    snprintf(p.name, sizeof(p.name), "%s", my_name);
    p.host_role = (uint8_t)host_pick; p.busy = mode == M_PLAY && !lost;
    net_send(ip, &p, sizeof(p), P_ANNOUNCE);
}

static void start_play(int role)
{
    my_role = role; mode = M_PLAY; lost = 0; last_rx = now_s(); have_state = 0;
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
                net_send(ip, &w, sizeof(w), P_WELCOME);
                if (mode == M_HOSTING) { reset_game(); G.host_role = (uint8_t)host_pick; start_play(host_pick); say("Your partner has joined"); }
                else if (lost || ip != peer_ip) say("Your partner is back");
                peer_ip = ip; lost = 0; last_rx = t; in_seq = 0; peer_btn = peer_prev = 0;
                printf("partner joined from %s\n", inet_ntoa(from.sin_addr));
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
        net_send(peer_ip, &hl, sizeof(hl), P_HELLO);
    }
    if (mode == M_PLAY) {
        if (!lost && t - last_rx > 3.0) { lost = 1; say(is_host ? "Lost your partner" : "Lost the host"); }
        if (is_host) {
            if (lost) peer_btn = 0, peer_sx = peer_sy = 0;
            static double last_state;
            if (!lost && t - last_state >= 1.0 / 30.0) {
                last_state = t;
                G.seq = ++out_seq; G.echo_ms = peer_tms;
                net_send(peer_ip, &G, sizeof(G), P_STATE);
            }
        } else {
            Input in; memset(&in, 0, sizeof(in));
            in.seq = ++out_seq; in.t_ms = now_ms(); in.btn = my_btn;
            in.sx = (int8_t)(stick_x * 127); in.sy = (int8_t)(stick_y * 127);
            net_send(peer_ip, &in, sizeof(in), P_INPUT);
            if (lost && t - last_hello > 1.0) {
                last_hello = t;
                Hello hl; memset(&hl, 0, sizeof(hl)); snprintf(hl.name, sizeof(hl.name), "%s", my_name);
                net_send(peer_ip, &hl, sizeof(hl), P_HELLO);
            }
        }
    }
}

/* ---------------- software drawing (world, 512x384) ---------------- */

static uint32_t bg[W * H], fb[W * H];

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

static void build_room(void)
{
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
                col = shade(0x1E1B18, (int)(hv % 7) - 3 + (int)(hash((uint32_t)((x0 + x) * 7 + (y0 + y) * 1013)) % 5 == 0 ? -2 : 0));
                if (gx < 2 || gy < 2) col = 0x15120F;
                if (ty == 2 && y < 8) col = shade(col, -(8 - y) * 2);   /* shadow under the wall */
            }
            bg[(y0 + y) * W + x0 + x] = RGB(col);
        }
    }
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
        } else if (c == 'B') {
            ellipse(bg, cx, cy + 12, 14, 5, 0x000000, 150);
            rect(bg, (int)cx - 3, (int)cy, 6, 12, 0x3A332C);
            ellipse(bg, cx, cy, 13, 5, 0x4A4038, 256);
            ellipse(bg, cx, cy - 1, 10, 3, 0x1A1512, 256);
        }
    }
}

static void draw_player(NP *p, int role, int me, double t)
{
    float x = p->x, y = p->y, fx = cosf(p->face), fy = sinf(p->face);
    uint32_t edge = me ? 0xE9E1CF : 0xB9AF9C;
    ellipse(fb, x, y + 12, 12, 4, 0x000000, 150);
    if (role == LANTERN) {
        tri(fb, x - 13, y + 13, x + 13, y + 13, x, y - 17, edge);
        tri(fb, x - 11, y + 12, x + 11, y + 12, x, y - 15, 0x3A3530);
        disc(fb, x, y - 9, 7, edge, 256); disc(fb, x, y - 9, 6, 0x3A3530, 256);
        disc(fb, x + fx * 2, y - 8 + fy * 2, 3.5f, 0x0E0D0C, 256);
        float lx = x + fx * 13 + (fy != 0 ? 0 : 0), ly = y - 2 + fy * 9;
        line(fb, x + fx * 6, y, lx, ly - 4, 0.8f, 0xC9BFA9);
        float fl = 0.8f + 0.2f * sinf((float)t * 17.0f);
        rect(fb, (int)lx - 3, (int)ly - 4, 7, 8, 0x6A5230);
        disc(fb, lx + 0.5f, ly, 2.6f * fl + 0.6f, 0xFFD98A, 256);
    } else {
        rect(fb, (int)x - 8, (int)y - 6, 16, 18, edge);
        rect(fb, (int)x - 7, (int)y - 5, 14, 16, 0x5B5F66);
        disc(fb, x, y - 11, 7.5f, edge, 256); disc(fb, x, y - 11, 6.5f, 0x6B7078, 256);
        rect(fb, (int)(x - 4 + fx * 2), (int)(y - 12 + fy), 8, 2, 0x0E0D0C);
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

static void draw_world(double t, NP *pa, NP *pb, int view_role, int my_index)
{
    memcpy(fb, bg, sizeof(fb));
    if (G.brazier) {   /* flame */
        for (int i = 0; i < 3; i++) {
            float fl = sinf((float)t * (11 + i * 3) + i) * 2;
            tri(fb, BRAZ_X - 7 + i * 4, BRAZ_Y - 2, BRAZ_X - 1 + i * 4, BRAZ_Y - 2, BRAZ_X - 4 + i * 4 + fl, BRAZ_Y - 14 - (i == 1 ? 6 : 0), i == 1 ? 0xFFD98A : 0xE8A64A);
        }
    }
    NP *pl[2] = { pa, pb };
    int lantern_idx = G.host_role == LANTERN ? 0 : 1;
    int order0 = pa->y <= pb->y ? 0 : 1;
    for (int k = 0; k < 2; k++) {
        int i = k == 0 ? order0 : 1 - order0;
        draw_player(pl[i], i == lantern_idx ? LANTERN : SWORD, i == my_index, t);
    }
    NP *lan = pl[lantern_idx];
    float flick = 1.0f + 0.025f * sinf((float)t * 13.0f) + 0.015f * sinf((float)t * 31.0f);
    float lx = lan->x + cosf(lan->face) * 10, ly = lan->y - 2 + sinf(lan->face) * 6;
    light_pass(lx, ly, G.radius * flick, G.brazier, view_role == LANTERN ? 30 : 0, t);

    if (view_role == LANTERN) {   /* eyes only the lantern can see */
        for (int e = 0; e < 3; e++) {
            double ph = fmod(t * 0.37 + e * 1.7, 5.0);
            if (ph < 0.15) continue;   /* blink */
            float ex = EYES[e][0] + 5 * sinf((float)t * 0.4f + e), ey = EYES[e][1] + 3 * sinf((float)t * 0.3f + e * 2);
            for (int s = -1; s <= 1; s += 2) {
                disc(fb, ex + s * 6, ey, 4.5f, 0x9FF0DA, 60);
                disc(fb, ex + s * 6, ey, 2.0f, 0x9FF0DA, 256);
            }
        }
    }
    if (G.ping_t > 0) {
        int a = G.ping_t > 0.6f ? 220 : (int)(G.ping_t / 0.6f * 220);
        if (view_role == LANTERN) ring(fb, G.ping_x, G.ping_y, 26 + 4 * sinf((float)t * 8), 1.5f, 0x9FF0DA, a, 1);
        else {
            NP *me = pl[my_index];
            float dx = G.ping_x - me->x, dy = G.ping_y - me->y, d = sqrtf(dx * dx + dy * dy);
            if (d > 1) {
                dx /= d; dy /= d;
                float ax = me->x + dx * 50, ay = me->y + dy * 50;
                tri(fb, ax + dx * 12, ay + dy * 12, ax - dy * 8, ay + dx * 8, ax + dy * 8, ay - dx * 8, 0x9FF0DA);
            }
        }
    }
    if (G.call_t > 0) {
        float k = 1.5f - G.call_t;
        ring(fb, G.call_x, G.call_y, 14 + k * 40, 1.5f, 0xE9E1CF, (int)(G.call_t / 1.5f * 220), 0);
    }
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

static void draw_hud(double t, int my_index)
{
    int lantern = my_role == LANTERN;
    text(&F_HEAD, 28, 18, 0, lantern ? AMBER : BONE, 255, lantern ? "THE LANTERN" : "THE SWORD");
    if (lantern) {
        text(&F_SMALL, 28, 62, 0, AMBER, 230, "OIL");
        box(72, 64, 204, 18, 0x2A2621, 230);
        box(74, 66, (int)(200 * G.oil), 14, G.oil < 0.25f && fmod(t, 0.6) < 0.3 ? 0x8A4A2A : AMBER, 255);
    } else {
        for (int i = 0; i < 4; i++) box(28 + i * 30, 64, 22, 22, BONE, 230);
    }
    char s[64];
    if (lost) snprintf(s, sizeof(s), "NO SIGNAL");
    else if (is_host) snprintf(s, sizeof(s), "HOST  %d/s", rx_rate);
    else snprintf(s, sizeof(s), "LINK %u ms  %d/s", rtt_ms, rx_rate);
    text(&F_SMALL, 996, 24, 2, lost ? 0xD07050 : DIM, 230, s);
    text(&F_SMALL, 996, 48, 2, DIM, 160, my_ip_str);

    if (!lantern && G.ping_t > 0) text(&F_UI, 512, 640, 1, TEAL, 255, "DANGER - FOLLOW THE ARROW");
    if (lantern && G.call_t > 0) text(&F_UI, 512, 640, 1, BONE, 255, "THE SWORD CALLS FOR LIGHT");

    box(0, 722, 1024, 46, 0x000000, 170);
    text(&F_SMALL, 512, 734, 1, DIM, 230, lantern
        ? "A raise lantern    R dim    Y ping danger    X light / refill at brazier    Select+Start quit"
        : "A strike    Y call for light    stay in the light    Select+Start quit");
    if (lost) {
        box(262, 330, 500, 100, 0x000000, 200);
        text(&F_UI, 512, 352, 1, BONE, 255, is_host ? "Waiting for your partner..." : "Reconnecting to the host...");
        text(&F_SMALL, 512, 392, 1, DIM, 220, "Make sure both Bricks are on the same Wi-Fi");
    }
    (void)my_index;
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
    text(&F_SMALL, 512, 196, 1, DIM, 220, "connection test  v" VERSION);
    if (mode == M_TITLE) {
        const char *items[2] = { "Host a game", "Join a game" };
        for (int i = 0; i < 2; i++) {
            if (i == menu_sel) box(352, 300 + i * 64, 320, 50, AMBER, 40);
            text(&F_HEAD, 512, 306 + i * 64, 1, i == menu_sel ? AMBER : DIM, 255, items[i]);
        }
        text(&F_SMALL, 512, 470, 1, DIM, 200, "One Brick hosts, the other joins. Both on the same Wi-Fi.");
    } else if (mode == M_HOSTING) {
        text(&F_HEAD, 512, 280, 1, BONE, 255, "Waiting for your partner");
        for (int i = 0; i < (int)(fmod(t, 1.2) / 0.3); i++) box(488 + i * 16, 328, 8, 8, AMBER, 255);
        snprintf(s, sizeof(s), "You will carry:   <  %s  >", host_pick == LANTERN ? "THE LANTERN" : "THE SWORD");
        text(&F_UI, 512, 380, 1, host_pick == LANTERN ? AMBER : BONE, 255, s);
        snprintf(s, sizeof(s), "This Brick: %s  (%s)", my_name, my_ip_str);
        text(&F_SMALL, 512, 440, 1, DIM, 220, s);
        text(&F_SMALL, 512, 470, 1, DIM, 180, "Left / Right to choose your role.  B to go back.");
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
        text(&F_SMALL, 512, 360, 1, DIM, 200, "B to cancel");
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

static void menu_press(int b)
{
    double t = now_s();
    if (mode == M_TITLE) {
        if (b == B_UP || b == B_DOWN) menu_sel ^= 1;
        else if (b == B_A) {
            if (!my_ip) { net_find_ip(); if (!my_ip) { say("Connect this Brick to Wi-Fi first"); return; } }
            if (menu_sel == 0) { is_host = 1; mode = M_HOSTING; last_announce = 0; }
            else { is_host = 0; mode = M_SEARCH; nfound = 0; menu_sel = 0; last_probe = t - 10; }
        }
    } else if (mode == M_HOSTING) {
        if (b == B_LEFT || b == B_RIGHT) host_pick = 1 - host_pick;
        else if (b == B_B) { mode = M_TITLE; menu_sel = 0; }
    } else if (mode == M_SEARCH) {
        if (b == B_UP && menu_sel > 0) menu_sel--;
        else if (b == B_DOWN && menu_sel < nfound - 1) menu_sel++;
        else if (b == B_A && nfound > 0) { peer_ip = found[menu_sel].ip; mode = M_JOINING; last_hello = 0; in_seq = 0; }
        else if (b == B_B) { mode = M_TITLE; menu_sel = 1; }
    } else if (mode == M_JOINING) {
        if (b == B_B) { mode = M_SEARCH; nfound = 0; menu_sel = 0; }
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

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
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

    build_lut();
    build_room();
    reset_game();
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
        net_tick(t, mine);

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
                    walk(&pred, mine, stick_x, stick_y, 1.0f / 60.0f);   /* feel your own steps at once */
                    if ((mine & ~prev_mine & (1 << B_A)) && my_role == SWORD) pred.swing = 0.28f;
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
            draw_world(t, &a, &b, my_role, my_index);
            SDL_UpdateTexture(tex, NULL, fb, W * 4);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            draw_hud(t, my_index);
        } else {
            /* menus: the room glimmers behind, lit by a wandering lantern */
            NP a = { 256 + 60 * sinf((float)t * 0.3f), 210 + 30 * sinf((float)t * 0.21f), (float)t * 0.2f, 0 };
            NP b = { -100, -100, 0, 0 };
            G.radius = 110; G.brazier = 0; G.host_role = LANTERN; G.ping_t = G.call_t = 0;
            draw_world(t, &a, &b, LANTERN, 1);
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

    if (mode == M_PLAY && peer_ip) { Hdr bye; net_send(peer_ip, &bye, sizeof(bye), P_BYE); }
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
