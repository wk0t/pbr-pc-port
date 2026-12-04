/* HLE DWC (Wi-Fi PC-à-PC en UDP) : remplace les serveurs Nintendo WFC fermés par un transport UDP direct
 * (découverte LAN en broadcast + boucle locale multi-instances 127.0.0.1 + pair distant --net-peer IP[:PORT]).
 * Actif uniquement sous --net ou PBR_NET=1 ; sans cela, NetConnTest échoue (-0x4C) comme sur une Wii hors ligne. */
#define _CRT_SECURE_NO_WARNINGS
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET pbr_sock_t;
#define PBR_BAD_SOCK INVALID_SOCKET
#define pbr_close_sock closesocket
typedef int pbr_socklen_t;
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
typedef int pbr_sock_t;
#define PBR_BAD_SOCK (-1)
#define pbr_close_sock close
typedef socklen_t pbr_socklen_t;
#endif
#include "pal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

extern int netemu_on(void);

int g_net_port = 27900;           /* --net-port PORT ou PBR_NET_PORT (plage d'écoute 27900..27907) */
const char* g_net_peer = "";      /* --net-peer IP[:PORT] ou PBR_NET_PEER (unicast LAN/VPN/Internet) */

#define DWC_PORT_SPAN 8
#define DWC_MAX_AIDS  32
#define DWC_MAX_KEYS  8
#define DWC_MAX_DATA  1400

enum {
    DWC_ST_INIT       = 0,
    DWC_ST_CONNECTING = 1,
    DWC_ST_ONLINE     = 3,
    DWC_ST_MATCHING   = 4,
    DWC_ST_CONNECTED  = 5
};

enum {
    MATCH_NONE    = 0,
    MATCH_ANYBODY = 1,
    MATCH_SERVER  = 2,
    MATCH_CLIENT  = 3
};

enum {
    PKT_HELLO  = 1,
    PKT_ACCEPT = 2,
    PKT_ACK    = 3,
    PKT_DATA   = 4,
    PKT_PING   = 5,
    PKT_PONG   = 6,
    PKT_CLOSE  = 7
};

#pragma pack(push, 1)
typedef struct {
    char     magic[4];    /* "PBRW" */
    uint8_t  ver;         /* 1 */
    uint8_t  type;        /* PKT_* */
    uint8_t  mode;        /* MATCH_* */
    uint8_t  src_aid;     /* AID de l'émetteur */
    uint64_t session_id;  /* identifiant unique de l'instance */
    uint32_t profile_id;  /* identifiant profil local */
    int32_t  keys[4];     /* clés de matchmaking entières (règles solo/double, niveau...) */
    uint32_t ts_ms;       /* horodatage ms (PING/PONG) */
    uint16_t data_len;    /* longueur de la charge utile (PKT_DATA) */
    uint16_t reserved;
} dwc_hdr_t;
#pragma pack(pop)

typedef struct {
    int      inited;
    int      state;
    int      match_mode;
    int      connected;
    int      is_server;
    uint8_t  my_aid;
    uint8_t  peer_aid;

    pbr_sock_t sock;
    int      base_port;
    int      bound_port;
    uint64_t session_id;
    uint32_t profile_id;

    int      have_peer_cfg;
    struct sockaddr_in cfg_peer_addr;

    int      have_peer;
    uint64_t peer_session_id;
    uint32_t peer_profile_id;
    int32_t  peer_keys[4];
    struct sockaddr_in peer_addr;

    /* Clés de règles enregistrées par DWC_AddMatchKeyInt */
    struct { int used; char name[32]; int32_t val; } mkeys[DWC_MAX_KEYS];

    /* Rappels en attente (exécutés sur le thread du jeu dans DWC_ProcessFriendsMatch) */
    int      login_pending;
    uint64_t login_due_us;
    uint32_t login_cb, login_param;

    int      update_pending;
    uint64_t update_due_us;
    uint32_t update_cb, update_param;

    /* Rappels persistants */
    uint32_t buddy_cb, buddy_param;
    uint32_t closed_cb, closed_param;
    uint32_t match_cb, match_param;
    uint32_t eval_cb, eval_param;
    uint32_t new_client_cb, new_client_param;
    uint32_t send_cb, recv_cb, ping_cb;

    /* Tampons de réception fournis par le jeu (DWC_SetRecvBuffer) */
    uint32_t recv_buf[DWC_MAX_AIDS];
    uint32_t recv_sz[DWC_MAX_AIDS];

    uint64_t last_beacon_us;
    uint64_t last_rx_us;
    uint32_t pkts_tx, pkts_rx;
    uint8_t  status_data[256];
    int      status_len;
} dwc_ctx_t;

static dwc_ctx_t g_dwc = { .sock = PBR_BAD_SOCK };
#ifdef _WIN32
static int g_wsa_ready;
#endif

/* Appelle un rappel guest sur le thread courant en préservant les registres volatiles de l'appelant HLE. */
static uint32_t dwc_call_guest(ppc_ctx* c, uint32_t fn, int nargs,
                               uint32_t a0, uint32_t a1, uint32_t a2,
                               uint32_t a3, uint32_t a4, uint32_t a5) {
    if (fn < 0x80000000u || fn >= 0x94000000u) return 0;
    uint32_t sv_r0 = c->r[0], sv_lr = c->lr, sv_ctr = c->ctr;
    uint8_t  sv_so = c->xer_so, sv_ov = c->xer_ov, sv_ca = c->xer_ca, sv_bc = c->xer_bc;
    uint32_t sv_r[10]; memcpy(sv_r, &c->r[3], sizeof sv_r);
    uint8_t  sv_cr[32]; memcpy(sv_cr, c->cr, sizeof sv_cr);
    ppc_fpr  sv_f[14]; memcpy(sv_f, &c->f[0], sizeof sv_f);
    double   sv_p[14]; memcpy(sv_p, &c->ps1[0], sizeof sv_p);

    if (nargs > 0) c->r[3] = a0;
    if (nargs > 1) c->r[4] = a1;
    if (nargs > 2) c->r[5] = a2;
    if (nargs > 3) c->r[6] = a3;
    if (nargs > 4) c->r[7] = a4;
    if (nargs > 5) c->r[8] = a5;
    ppc_call_addr(c, fn);
    uint32_t ret = c->r[3];

    c->r[0] = sv_r0; c->lr = sv_lr; c->ctr = sv_ctr;
    c->xer_so = sv_so; c->xer_ov = sv_ov; c->xer_ca = sv_ca; c->xer_bc = sv_bc;
    memcpy(&c->r[3], sv_r, sizeof sv_r);
    memcpy(c->cr, sv_cr, sizeof sv_cr);
    memcpy(&c->f[0], sv_f, sizeof sv_f);
    memcpy(&c->ps1[0], sv_p, sizeof sv_p);
    return ret;
}

static void read_guest_str(uint32_t addr, char* out, size_t cap) {
    size_t i = 0;
    if (addr >= 0x80000000u && addr < 0x94000000u) {
        while (i + 1 < cap) {
            uint8_t ch = rd8(addr + (uint32_t)i);
            if (!ch) break;
            out[i++] = (char)ch;
        }
    }
    out[i] = 0;
}

static uint32_t now_ms(void) { return (uint32_t)(host_now_us() / 1000u); }

static void dwc_parse_peer_cfg(void) {
    g_dwc.have_peer_cfg = 0;
    const char* s = (g_net_peer && g_net_peer[0]) ? g_net_peer : getenv("PBR_NET_PEER");
    if (!s || !s[0]) return;
    char host[128];
    int port = g_dwc.base_port;
    const char* colon = strrchr(s, ':');
    if (colon) {
        size_t n = (size_t)(colon - s);
        if (n >= sizeof host) n = sizeof host - 1;
        memcpy(host, s, n); host[n] = 0;
        int p = atoi(colon + 1);
        if (p > 0 && p <= 65535) port = p;
    } else {
        strncpy(host, s, sizeof host - 1); host[sizeof host - 1] = 0;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) == 0 && res) {
        memcpy(&g_dwc.cfg_peer_addr, res->ai_addr, sizeof(struct sockaddr_in));
        g_dwc.cfg_peer_addr.sin_port = htons((uint16_t)port);
        g_dwc.have_peer_cfg = 1;
        char ipbuf[32];
        strncpy(ipbuf, inet_ntoa(g_dwc.cfg_peer_addr.sin_addr), sizeof ipbuf - 1);
        ipbuf[sizeof ipbuf - 1] = 0;
        hle_log("[dwc] pair distant configure : %s:%d\n", ipbuf, port);
        freeaddrinfo(res);
    } else {
        hle_log("[dwc] impossible de resoudre --net-peer '%s'\n", s);
    }
}

static int dwc_open_socket(void) {
#ifdef _WIN32
    if (!g_wsa_ready) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            hle_log("[dwc] WSAStartup echoue\n");
            return 0;
        }
        g_wsa_ready = 1;
    }
#endif
    if (g_dwc.sock != PBR_BAD_SOCK) return 1;

    const char* pe = getenv("PBR_NET_PORT");
    int base = (pe && atoi(pe) > 0) ? atoi(pe) : g_net_port;
    if (base < 1024 || base > 65000) base = 27900;
    g_dwc.base_port = base;

    pbr_sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == PBR_BAD_SOCK) {
        hle_log("[dwc] socket() echoue\n");
        return 0;
    }
    int bcast = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&bcast, sizeof bcast);
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
#else
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif

    int bound = 0;
    for (int off = 0; off < DWC_PORT_SPAN; off++) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
        sa.sin_port = htons((uint16_t)(base + off));
        if (bind(s, (struct sockaddr*)&sa, sizeof sa) == 0) {
            g_dwc.bound_port = base + off;
            bound = 1;
            break;
        }
    }
    if (!bound) {
        hle_log("[dwc] impossible de lier un port UDP dans %d..%d\n", base, base + DWC_PORT_SPAN - 1);
        pbr_close_sock(s);
        return 0;
    }
    g_dwc.sock = s;
    dwc_parse_peer_cfg();
    hle_log("[dwc] socket UDP pret sur le port %d (session=%016llX profile=%u)\n",
            g_dwc.bound_port, (unsigned long long)g_dwc.session_id, g_dwc.profile_id);
    return 1;
}

static void dwc_close_socket(void) {
    if (g_dwc.sock != PBR_BAD_SOCK) {
        pbr_close_sock(g_dwc.sock);
        g_dwc.sock = PBR_BAD_SOCK;
    }
}

static void dwc_fill_hdr(dwc_hdr_t* h, uint8_t type, uint16_t data_len) {
    memset(h, 0, sizeof *h);
    memcpy(h->magic, "PBRW", 4);
    h->ver = 1;
    h->type = type;
    h->mode = (uint8_t)g_dwc.match_mode;
    h->src_aid = g_dwc.my_aid;
    h->session_id = g_dwc.session_id;
    h->profile_id = g_dwc.profile_id;
    for (int i = 0; i < 4; i++) h->keys[i] = g_dwc.mkeys[i].used ? g_dwc.mkeys[i].val : 0;
    h->ts_ms = now_ms();
    h->data_len = data_len;
}

static void dwc_send_pkt(const struct sockaddr_in* dst, uint8_t type, const void* payload, uint16_t len, uint32_t ts_override) {
    if (g_dwc.sock == PBR_BAD_SOCK || !dst) return;
    uint8_t buf[sizeof(dwc_hdr_t) + DWC_MAX_DATA];
    if (len > DWC_MAX_DATA) len = DWC_MAX_DATA;
    dwc_hdr_t h;
    dwc_fill_hdr(&h, type, len);
    if (ts_override) h.ts_ms = ts_override;
    memcpy(buf, &h, sizeof h);
    if (len && payload) memcpy(buf + sizeof h, payload, len);
    sendto(g_dwc.sock, (const char*)buf, (int)(sizeof h + len), 0, (const struct sockaddr*)dst, sizeof *dst);
}

static void dwc_broadcast_hello(void) {
    if (g_dwc.sock == PBR_BAD_SOCK) return;
    /* 1. Pair direct configuré (--net-peer IP[:PORT]) */
    if (g_dwc.have_peer_cfg) {
        dwc_send_pkt(&g_dwc.cfg_peer_addr, PKT_HELLO, NULL, 0, 0);
    }
    /* 2. Boucle locale 127.0.0.1 sur les ports voisins (2 instances sur le même PC) */
    struct sockaddr_in lo;
    memset(&lo, 0, sizeof lo);
    lo.sin_family = AF_INET;
    lo.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int off = 0; off < DWC_PORT_SPAN; off++) {
        int port = g_dwc.base_port + off;
        if (port == g_dwc.bound_port) continue;
        lo.sin_port = htons((uint16_t)port);
        dwc_send_pkt(&lo, PKT_HELLO, NULL, 0, 0);
    }
    /* 3. Diffusion LAN 255.255.255.255 (autres PC sur le réseau local) */
    struct sockaddr_in bc;
    memset(&bc, 0, sizeof bc);
    bc.sin_family = AF_INET;
    bc.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    for (int off = 0; off < 4; off++) {
        bc.sin_port = htons((uint16_t)(g_dwc.base_port + off));
        dwc_send_pkt(&bc, PKT_HELLO, NULL, 0, 0);
    }
}

static void dwc_fire_matched(ppc_ctx* c, int cancel) {
    uint32_t cb = g_dwc.match_cb, param = g_dwc.match_param;
    int mode = g_dwc.match_mode;
    g_dwc.match_cb = 0;
    if (!cb) return;
    if (mode == MATCH_ANYBODY) {
        /* fn_80266464(error=0, cancel, param) */
        hle_log("[dwc] match callback (anybody) cancel=%d aid=%u peer=%u\n", cancel, g_dwc.my_aid, g_dwc.peer_aid);
        dwc_call_guest(c, cb, 3, 0, (uint32_t)cancel, param, 0, 0, 0);
    } else {
        /* fn_802661D0(error=0, cancel, self=1, isServer, index=-1, param) */
        hle_log("[dwc] match callback (server/client) cancel=%d isServer=%d aid=%u\n", cancel, g_dwc.is_server, g_dwc.my_aid);
        dwc_call_guest(c, cb, 6, 0, (uint32_t)cancel, 1, (uint32_t)g_dwc.is_server, 0xFFFFFFFFu, param);
    }
}

static int dwc_keys_compatible(const dwc_hdr_t* h) {
    if (g_dwc.match_mode == MATCH_ANYBODY) {
        if (h->mode != MATCH_ANYBODY) return 0;
        /* Les deux premières clés de PBR codent la version/mode de combat (solo/double) et la règle. */
        if (g_dwc.mkeys[0].used && h->keys[0] != g_dwc.mkeys[0].val) return 0;
        if (g_dwc.mkeys[1].used && h->keys[1] != g_dwc.mkeys[1].val) return 0;
        return 1;
    }
    if (g_dwc.match_mode == MATCH_SERVER && h->mode == MATCH_CLIENT) return 1;
    if (g_dwc.match_mode == MATCH_CLIENT && h->mode == MATCH_SERVER) return 1;
    return 0;
}

static void dwc_poll_udp(ppc_ctx* c) {
    if (g_dwc.sock == PBR_BAD_SOCK) return;
    uint64_t now = host_now_us();

    if (g_dwc.state == DWC_ST_MATCHING && now - g_dwc.last_beacon_us >= 150000) {
        g_dwc.last_beacon_us = now;
        dwc_broadcast_hello();
    }
    if (g_dwc.state == DWC_ST_CONNECTED && g_dwc.connected && g_dwc.have_peer) {
        if (now - g_dwc.last_beacon_us >= 1500000) {
            g_dwc.last_beacon_us = now;
            dwc_send_pkt(&g_dwc.peer_addr, PKT_PING, NULL, 0, now_ms());
        }
        if (g_dwc.last_rx_us && now - g_dwc.last_rx_us >= 12000000) {
            hle_log("[dwc] delai depasse (12 s sans reponse du pair aid=%u) : fermeture propre\n", g_dwc.peer_aid);
            uint8_t paid = g_dwc.peer_aid;
            int is_srv = g_dwc.is_server;
            g_dwc.connected = 0;
            g_dwc.have_peer = 0;
            g_dwc.state = DWC_ST_ONLINE;
            if (g_dwc.closed_cb) {
                dwc_call_guest(c, g_dwc.closed_cb, 6, 0, 0, (uint32_t)is_srv, paid, 0xFFFFFFFFu, g_dwc.closed_param);
            }
            return;
        }
    }

    uint8_t buf[sizeof(dwc_hdr_t) + DWC_MAX_DATA];
    for (int iter = 0; iter < 64; iter++) {
        struct sockaddr_in from;
        pbr_socklen_t flen = (pbr_socklen_t)sizeof from;
        int n = (int)recvfrom(g_dwc.sock, (char*)buf, (int)sizeof buf, 0, (struct sockaddr*)&from, &flen);
        if (n < (int)sizeof(dwc_hdr_t)) break;

        dwc_hdr_t h;
        memcpy(&h, buf, sizeof h);
        if (memcmp(h.magic, "PBRW", 4) != 0 || h.ver != 1) continue;
        if (h.session_id == g_dwc.session_id) continue;   /* ignorer notre propre broadcast */
        if ((size_t)n < sizeof(dwc_hdr_t) + h.data_len) continue;

        if (g_dwc.state == DWC_ST_MATCHING) {
            if (h.type == PKT_HELLO && dwc_keys_compatible(&h)) {
                int i_am_host = 0;
                if (g_dwc.match_mode == MATCH_SERVER) i_am_host = 1;
                else if (g_dwc.match_mode == MATCH_CLIENT) i_am_host = 0;
                else i_am_host = (g_dwc.session_id < h.session_id);

                if (i_am_host) {
                    g_dwc.have_peer = 1;
                    g_dwc.is_server = 1;
                    g_dwc.my_aid = 0;
                    g_dwc.peer_aid = 1;
                    g_dwc.peer_session_id = h.session_id;
                    g_dwc.peer_profile_id = h.profile_id;
                    memcpy(g_dwc.peer_keys, h.keys, sizeof g_dwc.peer_keys);
                    g_dwc.peer_addr = from;
                    dwc_send_pkt(&from, PKT_ACCEPT, NULL, 0, 0);
                }
            } else if (h.type == PKT_ACCEPT && dwc_keys_compatible(&h)) {
                /* Le pair hôte (AID 0) nous accepte comme invité (AID 1). */
                g_dwc.have_peer = 1;
                g_dwc.is_server = 0;
                g_dwc.my_aid = 1;
                g_dwc.peer_aid = 0;
                g_dwc.peer_session_id = h.session_id;
                g_dwc.peer_profile_id = h.profile_id;
                memcpy(g_dwc.peer_keys, h.keys, sizeof g_dwc.peer_keys);
                g_dwc.peer_addr = from;
                g_dwc.connected = 1;
                g_dwc.state = DWC_ST_CONNECTED;
                g_dwc.last_rx_us = now;
                dwc_send_pkt(&from, PKT_ACK, NULL, 0, 0);
                hle_log("[dwc] connecte en tant qu'invite (AID 1) au pair %s:%u (session=%016llX)\n",
                        inet_ntoa(from.sin_addr), (unsigned)ntohs(from.sin_port), (unsigned long long)h.session_id);
                dwc_fire_matched(c, 0);
            } else if (h.type == PKT_ACK && g_dwc.have_peer && g_dwc.is_server && h.session_id == g_dwc.peer_session_id) {
                /* L'invité (AID 1) confirme la connexion. */
                g_dwc.peer_addr = from;
                g_dwc.connected = 1;
                g_dwc.state = DWC_ST_CONNECTED;
                g_dwc.last_rx_us = now;
                hle_log("[dwc] connecte en tant qu'hote (AID 0) avec le pair %s:%u (session=%016llX)\n",
                        inet_ntoa(from.sin_addr), (unsigned)ntohs(from.sin_port), (unsigned long long)h.session_id);
                dwc_fire_matched(c, 0);
            }
        } else if (g_dwc.state == DWC_ST_CONNECTED && g_dwc.connected && h.session_id == g_dwc.peer_session_id) {
            g_dwc.last_rx_us = now;
            if (h.type == PKT_ACCEPT && !g_dwc.is_server) {
                /* Renvoyer ACK si le premier a été perdu. */
                dwc_send_pkt(&g_dwc.peer_addr, PKT_ACK, NULL, 0, 0);
            } else if (h.type == PKT_DATA) {
                uint8_t aid = g_dwc.peer_aid;
                uint32_t rbuf = (aid < DWC_MAX_AIDS) ? g_dwc.recv_buf[aid] : 0;
                uint32_t rsz  = (aid < DWC_MAX_AIDS) ? g_dwc.recv_sz[aid] : 0;
                uint16_t dlen = h.data_len;
                if (rbuf >= 0x80000000u && rbuf + dlen <= 0x94000000u && dlen <= rsz) {
                    memcpy(PPC_MEM(rbuf), buf + sizeof(dwc_hdr_t), dlen);
                    g_dwc.pkts_rx++;
                    if (g_dwc.pkts_rx <= 8 || (g_dwc.pkts_rx % 200) == 0)
                        hle_log("[dwc] RX #%u aid=%u len=%u\n", g_dwc.pkts_rx, aid, (unsigned)dlen);
                    if (g_dwc.recv_cb) {
                        /* fn_80265F6C(u8 aid, u8* buf, u32 size) */
                        dwc_call_guest(c, g_dwc.recv_cb, 3, aid, rbuf, dlen, 0, 0, 0);
                    }
                }
            } else if (h.type == PKT_PING) {
                dwc_send_pkt(&g_dwc.peer_addr, PKT_PONG, NULL, 0, h.ts_ms);
            } else if (h.type == PKT_PONG) {
                uint32_t rtt = now_ms() - h.ts_ms;
                if (rtt == 0) rtt = 1;
                if (rtt > 9999) rtt = 9999;
                if (g_dwc.ping_cb) {
                    /* fn_80266000(s32 msec, u8 aid) */
                    dwc_call_guest(c, g_dwc.ping_cb, 2, rtt, g_dwc.peer_aid, 0, 0, 0, 0);
                }
            } else if (h.type == PKT_CLOSE) {
                hle_log("[dwc] fermeture recue du pair (aid=%u)\n", g_dwc.peer_aid);
                uint8_t paid = g_dwc.peer_aid;
                int is_srv = g_dwc.is_server;
                g_dwc.connected = 0;
                g_dwc.have_peer = 0;
                g_dwc.state = DWC_ST_ONLINE;
                if (g_dwc.closed_cb) {
                    /* fn_8026560C(error=0, isLocal=0, isServer, aid, index=-1, param) */
                    dwc_call_guest(c, g_dwc.closed_cb, 6, 0, 0, (uint32_t)is_srv, paid, 0xFFFFFFFFu, g_dwc.closed_param);
                }
            }
        }
    }
}

/* --- Fonctions DWC HLE (enregistrées dans recomp/hle.txt) --- */

/* 0x80321BFC : DWC_InitFriendsMatch(work, userData, productID, gameName, secretKey, sendBuf, recvBuf, friendList, friendListLen) */
HLE(DWC_InitFriendsMatch) {
    dwc_close_socket();
    memset(&g_dwc, 0, sizeof g_dwc);
    g_dwc.sock = PBR_BAD_SOCK;
    g_dwc.inited = 1;
    g_dwc.state = DWC_ST_INIT;

#ifdef _WIN32
    uint64_t seed = ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)GetTickCount64() ^ pbr_rdtsc();
#else
    uint64_t seed = ((uint64_t)getpid() << 32) ^ host_now_us() ^ pbr_rdtsc();
#endif
    seed ^= seed >> 33; seed *= 0xff51afd7ed558ccduLL; seed ^= seed >> 33;
    if (!seed) seed = 0x5042525700000001uLL;
    g_dwc.session_id = seed;

    uint32_t pid = (uint32_t)(seed & 0x7FFFFFFFu);
    if (pid < 100000u) pid += 100000u;
    g_dwc.profile_id = pid;

    /* Efface l'erreur DWC globale (r13 - 0x4FF0 / -0x4FEC) */
    if (c->r[13] >= 0x80000000u && c->r[13] < 0x94000000u) {
        wr32(c->r[13] + 0xFFFFB010u, 0);
        wr32(c->r[13] + 0xFFFFB014u, 0);
    }
    if (netemu_on()) dwc_open_socket();
    hle_log("[dwc] InitFriendsMatch(work=%08X userData=%08X prod=%u)\n", ARG(0), ARG(1), ARG(2));
}

/* 0x80321E84 : DWC_ShutdownFriendsMatch() */
HLE(DWC_ShutdownFriendsMatch) {
    if (g_dwc.connected && g_dwc.have_peer) dwc_send_pkt(&g_dwc.peer_addr, PKT_CLOSE, NULL, 0, 0);
    dwc_close_socket();
    g_dwc.inited = 0;
    g_dwc.connected = 0;
    g_dwc.have_peer = 0;
    g_dwc.state = DWC_ST_INIT;
    hle_log("[dwc] ShutdownFriendsMatch\n");
}

/* 0x80322260 : BOOL DWC_LoginAsync(ingamesn, reserved, callback, param) */
HLE(DWC_LoginAsync) {
    if (!netemu_on() || !dwc_open_socket()) { RET(0); return; }
    g_dwc.login_cb = ARG(2);
    g_dwc.login_param = ARG(3);
    g_dwc.login_pending = 1;
    g_dwc.login_due_us = host_now_us() + 20000;
    g_dwc.state = DWC_ST_CONNECTING;
    hle_log("[dwc] LoginAsync cb=%08X param=%08X -> TRUE (local UDP port %d)\n",
            g_dwc.login_cb, g_dwc.login_param, g_dwc.bound_port);
    RET(1);   /* BOOL TRUE = requête lancée */
}

/* 0x803223C4 : BOOL DWC_UpdateServersAsync(playerName, updateCb, updateParam, statusCb, statusParam, deleteCb, deleteParam) */
HLE(DWC_UpdateServersAsync) {
    if (!netemu_on()) { RET(0); return; }
    g_dwc.update_cb = ARG(1);
    g_dwc.update_param = ARG(2);
    g_dwc.update_pending = 1;
    g_dwc.update_due_us = host_now_us() + 20000;
    hle_log("[dwc] UpdateServersAsync cb=%08X param=%08X -> TRUE\n", g_dwc.update_cb, g_dwc.update_param);
    RET(1);   /* BOOL TRUE */
}

/* 0x80321FEC : void DWC_ProcessFriendsMatch() */
HLE(DWC_ProcessFriendsMatch) {
    if (!netemu_on()) return;
    uint64_t now = host_now_us();
    if (g_dwc.login_pending && now >= g_dwc.login_due_us) {
        g_dwc.login_pending = 0;
        g_dwc.state = DWC_ST_ONLINE;
        uint32_t cb = g_dwc.login_cb, param = g_dwc.login_param;
        hle_log("[dwc] -> loginCb(%08X, err=0, pid=%u, self=%08X)\n", cb, g_dwc.profile_id, param);
        dwc_call_guest(c, cb, 3, 0, g_dwc.profile_id, param, 0, 0, 0);
    }
    if (g_dwc.update_pending && now >= g_dwc.update_due_us) {
        g_dwc.update_pending = 0;
        g_dwc.state = DWC_ST_ONLINE;
        uint32_t cb = g_dwc.update_cb, param = g_dwc.update_param;
        hle_log("[dwc] -> updateCb(%08X, err=0, isChanged=0, self=%08X)\n", cb, param);
        dwc_call_guest(c, cb, 3, 0, 0, param, 0, 0, 0);
    }
    dwc_poll_udp(c);
}

/* 0x8031F484 : BOOL DWC_SetBuddyFriendCallback(cb, param) */
HLE(DWC_SetBuddyFriendCallback) {
    g_dwc.buddy_cb = ARG(0);
    g_dwc.buddy_param = ARG(1);
    RET(1);
}

/* 0x8031F2E4 : BOOL DWC_SetOwnStatusData(buf, len) */
HLE(DWC_SetOwnStatusData) {
    uint32_t a = ARG(0), len = ARG(1);
    if (len > sizeof g_dwc.status_data) len = sizeof g_dwc.status_data;
    if (a >= 0x80000000u && a + len <= 0x94000000u && len) {
        memcpy(g_dwc.status_data, PPC_MEM(a), len);
        g_dwc.status_len = (int)len;
    }
    RET(1);
}

/* 0x8031F198 : u8 DWC_GetFriendStatusDataSC(...) */
HLE(DWC_GetFriendStatusDataSC) { RET(0); }

/* 0x80322950 : BOOL DWC_SetConnectionClosedCallback(cb, param) */
HLE(DWC_SetConnectionClosedCallback) {
    g_dwc.closed_cb = ARG(0);
    g_dwc.closed_param = ARG(1);
    RET(1);
}

/* 0x80330F94 : BOOL DWC_SetUserSendCallback(cb) */
HLE(DWC_SetUserSendCallback) { g_dwc.send_cb = ARG(0); RET(1); }

/* 0x80330FB4 : BOOL DWC_SetUserRecvCallback(cb) */
HLE(DWC_SetUserRecvCallback) { g_dwc.recv_cb = ARG(0); RET(1); }

/* 0x80330FD4 : BOOL DWC_SetUserPingCallback(cb) */
HLE(DWC_SetUserPingCallback) { g_dwc.ping_cb = ARG(0); RET(1); }

/* 0x80330E7C : BOOL DWC_SetRecvBuffer(aid, buf, size) */
HLE(DWC_SetRecvBuffer) {
    uint32_t aid = ARG(0), buf = ARG(1), sz = ARG(2);
    if (aid < DWC_MAX_AIDS) { g_dwc.recv_buf[aid] = buf; g_dwc.recv_sz[aid] = sz; }
    RET(1);
}

/* 0x80324440 : u8 DWC_AddMatchKeyInt(keyId, keyStr, valPtr) */
HLE(DWC_AddMatchKeyInt) {
    uint32_t kid = ARG(0), kstr = ARG(1), vptr = ARG(2);
    char name[32]; read_guest_str(kstr, name, sizeof name);
    int32_t val = (vptr >= 0x80000000u && vptr + 4 <= 0x94000000u) ? (int32_t)rd32(vptr) : 0;
    int slot = -1;
    for (int i = 0; i < DWC_MAX_KEYS; i++) {
        if (g_dwc.mkeys[i].used && strcmp(g_dwc.mkeys[i].name, name) == 0) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < DWC_MAX_KEYS; i++) if (!g_dwc.mkeys[i].used) { slot = i; break; }
    }
    if (slot >= 0) {
        g_dwc.mkeys[slot].used = 1;
        strncpy(g_dwc.mkeys[slot].name, name, sizeof g_dwc.mkeys[slot].name - 1);
        g_dwc.mkeys[slot].name[sizeof g_dwc.mkeys[slot].name - 1] = 0;
        g_dwc.mkeys[slot].val = val;
        hle_log("[dwc] MatchKey[%d] '%s' = %d\n", slot, name, val);
        RET((uint32_t)(0x64u + (uint32_t)slot));
        return;
    }
    RET(kid ? kid : 0x64u);
}

/* 0x80324800 : s32 DWC_GetMatchIntValue(index, keyStr, defaultVal) */
HLE(DWC_GetMatchIntValue) {
    char name[32]; read_guest_str(ARG(1), name, sizeof name);
    int32_t defv = (int32_t)ARG(2);
    for (int i = 0; i < 4; i++) {
        if (g_dwc.mkeys[i].used && strcmp(g_dwc.mkeys[i].name, name) == 0) {
            RET((uint32_t)g_dwc.peer_keys[i]);
            return;
        }
    }
    RET((uint32_t)defv);
}

/* 0x8032488C : s32 DWC_SetMatchingOption(optType, optVal, optLen) */
HLE(DWC_SetMatchingOption) { RET(0); }

/* 0x803224B0 : BOOL DWC_ConnectToAnybodyAsync(numEntry, addFilter, matchedCb, matchedParam, evalCb, evalParam) */
HLE(DWC_ConnectToAnybodyAsync) {
    if (!netemu_on() || !dwc_open_socket()) { RET(0); return; }
    g_dwc.match_mode = MATCH_ANYBODY;
    g_dwc.match_cb = ARG(2);
    g_dwc.match_param = ARG(3);
    g_dwc.eval_cb = ARG(4);
    g_dwc.eval_param = ARG(5);
    g_dwc.connected = 0;
    g_dwc.have_peer = 0;
    g_dwc.state = DWC_ST_MATCHING;
    g_dwc.last_beacon_us = 0;
    hle_log("[dwc] ConnectToAnybodyAsync(num=%u cb=%08X param=%08X) -> recherche UDP port %d\n",
            ARG(0), g_dwc.match_cb, g_dwc.match_param, g_dwc.bound_port);
    dwc_broadcast_hello();
    RET(1);
}

/* 0x803225B8 : BOOL DWC_SetupGameServer(maxEntry, matchedCb, matchedParam, newClientCb, newClientParam) */
HLE(DWC_SetupGameServer) {
    if (!netemu_on() || !dwc_open_socket()) { RET(0); return; }
    g_dwc.match_mode = MATCH_SERVER;
    g_dwc.match_cb = ARG(1);
    g_dwc.match_param = ARG(2);
    g_dwc.new_client_cb = ARG(3);
    g_dwc.new_client_param = ARG(4);
    g_dwc.connected = 0;
    g_dwc.have_peer = 0;
    g_dwc.is_server = 1;
    g_dwc.my_aid = 0;
    g_dwc.state = DWC_ST_MATCHING;
    g_dwc.last_beacon_us = 0;
    hle_log("[dwc] SetupGameServer(max=%u cb=%08X) -> attente client UDP port %d\n", ARG(0), g_dwc.match_cb, g_dwc.bound_port);
    dwc_broadcast_hello();
    RET(1);
}

/* 0x803226C4 : BOOL DWC_ConnectToGameServerAsync(serverIdx, matchedCb, matchedParam, newClientCb, newClientParam) */
HLE(DWC_ConnectToGameServerAsync) {
    if (!netemu_on() || !dwc_open_socket()) { RET(0); return; }
    g_dwc.match_mode = MATCH_CLIENT;
    g_dwc.match_cb = ARG(1);
    g_dwc.match_param = ARG(2);
    g_dwc.new_client_cb = ARG(3);
    g_dwc.new_client_param = ARG(4);
    g_dwc.connected = 0;
    g_dwc.have_peer = 0;
    g_dwc.is_server = 0;
    g_dwc.my_aid = 1;
    g_dwc.state = DWC_ST_MATCHING;
    g_dwc.last_beacon_us = 0;
    hle_log("[dwc] ConnectToGameServerAsync(idx=%d cb=%08X) -> recherche hote UDP port %d\n", (int)ARG(0), g_dwc.match_cb, g_dwc.bound_port);
    dwc_broadcast_hello();
    RET(1);
}

/* 0x803243B0 : BOOL DWC_CancelMatching() */
HLE(DWC_CancelMatching) {
    if (g_dwc.state == DWC_ST_MATCHING) {
        g_dwc.state = DWC_ST_ONLINE;
        g_dwc.have_peer = 0;
        g_dwc.connected = 0;
        dwc_fire_matched(c, 1);
        RET(1);
        return;
    }
    RET(0);
}

/* 0x80322978 : s32 DWC_CloseAllConnectionsHard() */
HLE(DWC_CloseAllConnectionsHard) {
    if (g_dwc.connected && g_dwc.have_peer) {
        dwc_send_pkt(&g_dwc.peer_addr, PKT_CLOSE, NULL, 0, 0);
        uint8_t paid = g_dwc.peer_aid;
        int is_srv = g_dwc.is_server;
        g_dwc.connected = 0;
        g_dwc.have_peer = 0;
        g_dwc.state = DWC_ST_ONLINE;
        if (g_dwc.closed_cb) {
            dwc_call_guest(c, g_dwc.closed_cb, 6, 0, 1, (uint32_t)is_srv, paid, 0xFFFFFFFFu, g_dwc.closed_param);
        }
    }
    RET(0);
}

/* 0x80322A70 : s32 DWC_CloseConnectionHard(u8 aid) */
HLE(DWC_CloseConnectionHard) {
    uint8_t aid = (uint8_t)(ARG(0) & 0xFFu);
    if (g_dwc.connected && aid == g_dwc.peer_aid) {
        dwc_send_pkt(&g_dwc.peer_addr, PKT_CLOSE, NULL, 0, 0);
        int is_srv = g_dwc.is_server;
        g_dwc.connected = 0;
        g_dwc.have_peer = 0;
        g_dwc.state = DWC_ST_ONLINE;
        if (g_dwc.closed_cb) {
            dwc_call_guest(c, g_dwc.closed_cb, 6, 0, 1, (uint32_t)is_srv, aid, 0xFFFFFFFFu, g_dwc.closed_param);
        }
    }
    RET(0);
}

/* 0x80322E74 : DWCState DWC_GetState() */
HLE(DWC_GetState) { RET((uint32_t)g_dwc.state); }

/* 0x80322BF8 : u8 DWC_GetMyAID() */
HLE(DWC_GetMyAID) { RET((uint32_t)g_dwc.my_aid); }

/* 0x80322B9C : s32 DWC_GetNumConnectionHost() */
HLE(DWC_GetNumConnectionHost) { RET(g_dwc.connected ? 2u : 1u); }

/* 0x80322C58 : u32 DWC_GetAIDBitmap() */
HLE(DWC_GetAIDBitmap) { RET(g_dwc.connected ? 0x3u : (1u << g_dwc.my_aid)); }

/* 0x80322DC8 : BOOL DWC_IsValidAID(u8 aid) */
HLE(DWC_IsValidAID) {
    uint32_t aid = ARG(0) & 0xFFu;
    if (g_dwc.connected) RET((aid == 0 || aid == 1) ? 1u : 0u);
    else RET((aid == g_dwc.my_aid) ? 1u : 0u);
}

/* 0x80330D88 : BOOL DWC_SendUnreliable(u8 aid, const void* buf, s32 size) */
HLE(DWC_SendUnreliable) {
    uint8_t aid = (uint8_t)(ARG(0) & 0xFFu);
    uint32_t buf = ARG(1), sz = ARG(2);
    if (!g_dwc.connected || !g_dwc.have_peer || aid != g_dwc.peer_aid || sz > DWC_MAX_DATA) {
        RET(0);
        return;
    }
    if (buf < 0x80000000u || buf + sz > 0x94000000u) {
        RET(0);
        return;
    }
    dwc_send_pkt(&g_dwc.peer_addr, PKT_DATA, PPC_MEM(buf), (uint16_t)sz, 0);
    g_dwc.pkts_tx++;
    if (g_dwc.pkts_tx <= 8 || (g_dwc.pkts_tx % 200) == 0)
        hle_log("[dwc] TX #%u aid=%u len=%u\n", g_dwc.pkts_tx, aid, sz);
    if (g_dwc.send_cb) {
        /* fn_80265EF0(u32 size, u8 aid) */
        dwc_call_guest(c, g_dwc.send_cb, 2, sz, aid, 0, 0, 0, 0);
    }
    RET(1);
}

/* 0x80330EEC : BOOL DWC_Ping(u8 aid) */
HLE(DWC_Ping) {
    uint8_t aid = (uint8_t)(ARG(0) & 0xFFu);
    if (!g_dwc.connected || !g_dwc.have_peer || aid != g_dwc.peer_aid) {
        RET(0);
        return;
    }
    dwc_send_pkt(&g_dwc.peer_addr, PKT_PING, NULL, 0, now_ms());
    RET(1);
}
