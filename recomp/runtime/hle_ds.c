/* HLE importation DS (.sav / .dsv) : lit une sauvegarde Nintendo DS Génération 4 (Pokémon Diamant, Perle,
 * Platine, Or HeartGold, Argent SoulSilver — 512 Ko) et la présente directement au menu authentique
 * « Copier les Pokémon » du jeu via l'interface virtuelle pseudo:savedata (PLAYER_DATA, TEMOTI_POKE,
 * TEMOTI_ITEM, BOXDATA). Le jeu exécute ses propres fonctions de conversion (TrainerInfo_FromDS,
 * Party_FromDS, Bag_FromDS, PCStorage_FromDS) et enregistre le tout dans PbrSaveData.
 *
 * Actif uniquement si --ds-save <chemin.sav> ou PBR_DS_SAVE est défini ; totalement transparent sinon. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hle.h"

const char* g_ds_save_path = "";   /* fixé par --ds-save (boot.c) ou PBR_DS_SAVE */

#define DS_PLAYER_LEN  0x24u       /* 4 octets en-tête + TrainerInfo (0x20) */
#define DS_PARTY_LEN   0x590u      /* capacity (4) + currentCount (4) + 6 * DSPokemon (0xEC) */
#define DS_BAG_LEN     0x774u      /* Bag Gen 4 */
#define DS_BOXDATA_LEN 0x121C8u    /* currentBox (4) + 18*30*0x88 + 18*20*2 + 18 wallpapers + 2 pad */

#define DS_FD_BASE     0x4001u
#define DS_FD_PLAYER   0x4001u
#define DS_FD_PARTY    0x4002u
#define DS_FD_ITEM     0x4003u
#define DS_FD_BOXDATA  0x4004u

static const uint8_t DS_MAC[6] = { 0x00, 0x1B, 0xEA, 0x50, 0x42, 0x52 };

typedef struct {
    int      tried;
    int      loaded;
    char     game_label[24];
    uint8_t  player_data[DS_PLAYER_LEN];
    uint8_t  party_data[DS_PARTY_LEN];
    uint8_t  bag_data[DS_BAG_LEN];
    uint8_t  box_data[DS_BOXDATA_LEN];

    /* État du lien virtuel WiFiMPDL (mode 4) -> WiFiMP (mode 2) */
    int      dl_ticks;
    int      dl_connected;
    uint32_t dl_chg;
    int      dl_done;

    int      mp_ticks;
    int      mp_connected;

    /* Descripteurs ouverts */
    uint32_t fd_size[4];
} ds_state_t;

static ds_state_t g_ds;

static uint16_t rd16le(const uint8_t* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd32le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr32le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu); p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu); p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* Assemble une structure DSParty (capacity=6, currentCount=0..6, 6 * DSPokemon de 0xEC o) depuis le bloc général Gen 4.
 * DP & HGSS : PartyCount à +0x94, Party à +0x98. Platine : PartyCount à +0x9C, Party à +0xA0. */
static void ds_build_party(uint8_t* dst, const uint8_t* gen, uint32_t party_off) {
    uint32_t cnt = rd32le(gen + party_off - 4u);
    if (cnt > 6u) {
        /* Tolérance pour d'anciennes sauvegardes de test synthétiques (count placé à +0x98). */
        uint32_t alt = rd32le(gen + party_off);
        if (alt <= 6u) { cnt = alt; party_off += 4u; }
        else cnt = 6u;
    }
    wr32le(dst + 0u, 6u);
    wr32le(dst + 4u, cnt);
    memcpy(dst + 8u, gen + party_off, 6u * 0xECu);
}

/* CRC-16-CCITT utilisé par les blocs de sauvegarde Pokémon Génération 4 (polynôme 0x1021, init 0xFFFF). */
static uint16_t ds_crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000u) crc = (uint16_t)((crc << 1) ^ 0x1021u);
            else crc = (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static int check_dp_pt_block(const uint8_t* blk, uint32_t blk_sz, uint32_t* out_count) {
    uint32_t ftr = blk_sz - 0x14u;
    uint32_t sz  = rd32le(blk + ftr + 0x08u);
    uint32_t mag = rd32le(blk + ftr + 0x0Cu);
    uint16_t crc = rd16le(blk + ftr + 0x12u);
    if (sz != blk_sz || mag != 0x20060623u) return 0;
    if (ds_crc16(blk, ftr) != crc) return 0;
    *out_count = rd32le(blk + ftr + 0x04u);
    return 1;
}

static int check_hgss_block(const uint8_t* blk, uint32_t blk_sz, uint32_t* out_count) {
    uint32_t ftr = blk_sz - 0x10u;
    uint32_t sz  = rd32le(blk + ftr + 0x04u);
    uint16_t crc = rd16le(blk + ftr + 0x0Eu);
    if (sz != blk_sz) return 0;
    if (ds_crc16(blk, ftr) != crc) return 0;
    *out_count = rd32le(blk + ftr + 0x00u);
    return 1;
}

/* Choisit le slot actif (0 = 0x00000, 1 = 0x40000) selon la validité CRC et le compteur de sauvegarde. */
static int pick_slot(int ok0, uint32_t c0, int ok1, uint32_t c1) {
    if (ok0 && ok1) return ((int32_t)(c1 - c0) > 0) ? 1 : 0;
    if (ok1) return 1;
    if (ok0) return 0;
    return -1;
}

static unsigned count_box_mons(const uint8_t* boxdata) {
    unsigned n = 0;
    for (unsigned i = 0; i < 18u * 30u; i++) {
        const uint8_t* m = boxdata + 4u + i * 0x88u;
        uint32_t pid = rd32le(m);
        uint16_t chk = rd16le(m + 6u);
        if (pid != 0 || chk != 0) n++;
    }
    return n;
}

static int ds_load_sav(const char* path) {
    FILE* f = pbr_fopen(path, "rb");
    if (!f) { hle_log("[ds] fichier introuvable : %s\n", path); return 0; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz < 0x80000L) {
        hle_log("[ds] taille insuffisante (%ld octets, 524288 attendus) : %s\n", fsz, path);
        fclose(f);
        return 0;
    }
    uint8_t* raw = (uint8_t*)malloc(0x80000u);
    if (!raw) { fclose(f); return 0; }
    size_t got = fread(raw, 1, 0x80000u, f);
    fclose(f);
    if (got != 0x80000u) { free(raw); return 0; }

    memset(g_ds.player_data, 0, sizeof g_ds.player_data);
    memset(g_ds.party_data,  0, sizeof g_ds.party_data);
    memset(g_ds.bag_data,    0, sizeof g_ds.bag_data);
    memset(g_ds.box_data,    0, sizeof g_ds.box_data);

    uint32_t gc0 = 0, gc1 = 0, sc0 = 0, sc1 = 0;
    int g0, g1, s0, s1, gs, ss;

    /* 1. Diamant / Perle : général 0xC100 @ 0x00000/0x40000, stockage 0x121E0 @ 0x0C100/0x4C100 */
    g0 = check_dp_pt_block(raw + 0x00000u, 0xC100u, &gc0);
    g1 = check_dp_pt_block(raw + 0x40000u, 0xC100u, &gc1);
    gs = pick_slot(g0, gc0, g1, gc1);
    if (gs >= 0) {
        s0 = check_dp_pt_block(raw + 0x0C100u, 0x121E0u, &sc0);
        s1 = check_dp_pt_block(raw + 0x4C100u, 0x121E0u, &sc1);
        ss = pick_slot(s0, sc0, s1, sc1);
        if (ss < 0) ss = gs;
        const uint8_t* gen = raw + (gs ? 0x40000u : 0x00000u);
        const uint8_t* sto = raw + (ss ? 0x4C100u : 0x0C100u);
        memcpy(g_ds.player_data, gen + 0x0060u, DS_PLAYER_LEN);
        ds_build_party(g_ds.party_data, gen, 0x0098u);
        memcpy(g_ds.bag_data,    gen + 0x0624u, DS_BAG_LEN);
        memcpy(g_ds.box_data,    sto,           DS_BOXDATA_LEN);
        uint8_t gc = g_ds.player_data[4u + 0x1Cu];
        snprintf(g_ds.game_label, sizeof g_ds.game_label, "%s", gc == 11 ? "Perle" : "Diamant");
        hle_log("[ds] sauvegarde %s chargee : %s (slotG=%c slotS=%c, dresseurID=%u, equipe=%u, boites=%u)\n",
                g_ds.game_label, path, gs ? 'B' : 'A', ss ? 'B' : 'A',
                rd32le(g_ds.player_data + 4u + 0x10u), rd32le(g_ds.party_data + 4u), count_box_mons(g_ds.box_data));
        free(raw);
        return 1;
    }

    /* 2. Platine : général 0xCF2C @ 0x00000/0x40000, stockage 0x121E4 @ 0x0CF2C/0x4CF2C */
    g0 = check_dp_pt_block(raw + 0x00000u, 0xCF2Cu, &gc0);
    g1 = check_dp_pt_block(raw + 0x40000u, 0xCF2Cu, &gc1);
    gs = pick_slot(g0, gc0, g1, gc1);
    if (gs >= 0) {
        s0 = check_dp_pt_block(raw + 0x0CF2Cu, 0x121E4u, &sc0);
        s1 = check_dp_pt_block(raw + 0x4CF2Cu, 0x121E4u, &sc1);
        ss = pick_slot(s0, sc0, s1, sc1);
        if (ss < 0) ss = gs;
        const uint8_t* gen = raw + (gs ? 0x40000u : 0x00000u);
        const uint8_t* sto = raw + (ss ? 0x4CF2Cu : 0x0CF2Cu);
        memcpy(g_ds.player_data, gen + 0x0064u, DS_PLAYER_LEN);
        ds_build_party(g_ds.party_data, gen, 0x00A0u);
        memcpy(g_ds.bag_data,    gen + 0x0630u, DS_BAG_LEN);
        memcpy(g_ds.box_data,    sto,           DS_BOXDATA_LEN);
        snprintf(g_ds.game_label, sizeof g_ds.game_label, "Platine");
        hle_log("[ds] sauvegarde Platine chargee : %s (slotG=%c slotS=%c, dresseurID=%u, equipe=%u, boites=%u)\n",
                path, gs ? 'B' : 'A', ss ? 'B' : 'A',
                rd32le(g_ds.player_data + 4u + 0x10u), rd32le(g_ds.party_data + 4u), count_box_mons(g_ds.box_data));
        free(raw);
        return 1;
    }

    /* 3. Or HeartGold / Argent SoulSilver : général 0xF628 @ 0x00000/0x40000, stockage @ 0x0F700/0x4F700 */
    g0 = check_hgss_block(raw + 0x00000u, 0xF628u, &gc0);
    g1 = check_hgss_block(raw + 0x40000u, 0xF628u, &gc1);
    gs = pick_slot(g0, gc0, g1, gc1);
    if (gs >= 0) {
        s0 = check_hgss_block(raw + 0x0F700u, 0x12310u, &sc0);
        s1 = check_hgss_block(raw + 0x4F700u, 0x12310u, &sc1);
        ss = pick_slot(s0, sc0, s1, sc1);
        if (ss < 0) ss = gs;
        const uint8_t* gen = raw + (gs ? 0x40000u : 0x00000u);
        const uint8_t* sto = raw + (ss ? 0x4F700u : 0x0F700u);
        memcpy(g_ds.player_data, gen + 0x0060u, DS_PLAYER_LEN);
        ds_build_party(g_ds.party_data, gen, 0x0098u);
        /* Stockage HGSS : currentBox à +0x12300, 18 boîtes de 0xFF0 octets espacées de 0x1000, noms à +0x12000 -> empaquetage contigu DP/Pt */
        wr32le(g_ds.box_data, (uint32_t)(sto[0x12300u] < 18u ? sto[0x12300u] : 0u));
        for (unsigned b = 0; b < 18u; b++) {
            memcpy(g_ds.box_data + 4u + b * 0xFF0u, sto + b * 0x1000u, 0xFF0u);
        }
        memcpy(g_ds.box_data + 0x11EE4u, sto + 0x12000u, 18u * 40u);
        uint8_t gc = g_ds.player_data[4u + 0x1Cu];
        snprintf(g_ds.game_label, sizeof g_ds.game_label, "%s", gc == 8 ? "SoulSilver" : "HeartGold");
        hle_log("[ds] sauvegarde %s chargee : %s (slotG=%c slotS=%c, dresseurID=%u, equipe=%u, boites=%u)\n",
                g_ds.game_label, path, gs ? 'B' : 'A', ss ? 'B' : 'A',
                rd32le(g_ds.player_data + 4u + 0x10u), rd32le(g_ds.party_data + 4u), count_box_mons(g_ds.box_data));
        free(raw);
        return 1;
    }

    hle_log("[ds] format non reconnu ou CRC invalide (Diamant/Perle/Platine/HG/SS 512 Ko attendu) : %s\n", path);
    free(raw);
    return 0;
}

static int ds_active(void) {
    if (!g_ds.tried) {
        g_ds.tried = 1;
        const char* p = (g_ds_save_path && g_ds_save_path[0]) ? g_ds_save_path : getenv("PBR_DS_SAVE");
        if (p && p[0]) g_ds.loaded = ds_load_sav(p);
    }
    return g_ds.loaded;
}

static int ds_is_copy_mode(ppc_ctx* c) {
    if (c->r[13] < 0x80000000u || c->r[13] >= 0x94000000u) return 0;
    uint32_t req    = rd32(c->r[13] + 0xFFFF9D88u);
    uint32_t active = rd32(c->r[13] + 0xFFFF9D8Cu);
    uint32_t next   = rd32(c->r[13] + 0xFFFF9D90u);
    return (req == 4u && next == 2u) || (req == 2u) || (active == 2u) || (active == 4u && next == 2u);
}

/* --- Entry-hooks WiFiMPDL (mode 4 : téléchargement virtuel child0.srl) --- */

/* entry-hook: 0x80263060 (WiFiMPDL::Update) */
int ds_mpdl_update(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    uint32_t self = ARG(0);
    uint32_t running = rd32(self + 0xF0Cu);
    uint32_t prev = rd32(self + 0xF04u);
    if (!running && g_ds.dl_ticks == 0) {
        wr32(self + 0xF00u, 0u);
        if (prev != 0u) {
            wr32(self + 0xF04u, 0u);
            wr32(self + 0xF28u, rd32(self + 0xF28u) + 1u);
            RET(1u);
        } else {
            RET(0u);
        }
        return 1;
    }

    uint32_t new_st = 2u;
    g_ds.dl_ticks++;
    if (g_ds.dl_ticks <= 10) {
        wr32(self + 0xF00u, 2u);   /* MPDL_STATE_RUNNING */
        wr32(self + 0xF0Cu, 1u);   /* IsRunning = 1 */
        if (!g_ds.dl_connected) {
            g_ds.dl_connected = 1;
            g_ds.dl_chg++;
            hle_log("[ds] WiFiMPDL : DS virtuelle connectee (AID 1)\n");
        }
    } else {
        /* Enregistre la MAC dans 0x8041F1A8[0] (downloaded=1, aid=0xFFFF) puis termine WiFiMPDL -> transition mode 2 */
        uint32_t tab = 0x8041F1A8u;
        wr16(tab + 0u, 0xFFFFu);
        for (int i = 0; i < 6; i++) wr8(tab + 2u + (uint32_t)i, DS_MAC[i]);
        wr8(tab + 8u, 1u);
        new_st = 0u;
        wr32(self + 0xF00u, 0u);
        wr32(self + 0xF0Cu, 0u);
        g_ds.dl_connected = 0;
        g_ds.dl_done = 1;
        g_ds.dl_ticks = 0;
        g_ds.mp_ticks = 0;
        g_ds.mp_connected = 0;
        hle_log("[ds] WiFiMPDL : telechargement virtuel termine -> passage en mode copie MPNetwork\n");
    }
    if (prev != new_st) {
        wr32(self + 0xF04u, new_st);
        wr32(self + 0xF28u, rd32(self + 0xF28u) + 1u);
        RET(1u);
    } else {
        RET(0u);
    }
    return 1;
}

/* entry-hook: 0x80263870 (WiFiMPDL::GetChangeCounter) */
int ds_mpdl_chgcnt(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    RET(g_ds.dl_chg);
    return 1;
}

/* entry-hook: 0x80262FEC (WiFiMPDL::IsAidConnected) */
int ds_mpdl_isconn(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    uint32_t aid = ARG(1);
    RET((aid == 1u && g_ds.dl_connected) ? 1u : 0u);
    return 1;
}

/* entry-hook: 0x80262F94 (WiFiMPDL::GetMacAddress) */
int ds_mpdl_getmac(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    uint32_t aid = ARG(1), dst = ARG(2);
    if (aid == 1u && g_ds.dl_connected && dst >= 0x80000000u && dst + 6u <= 0x94000000u) {
        memcpy(PPC_MEM(dst), DS_MAC, 6u);
        RET(0);
    } else {
        RET(0xFFFFFFFFu);
    }
    return 1;
}

/* entry-hook: 0x80263674 (WiFiMPDL::ElapsedSinceEnd) */
int ds_mpdl_elapsed(ppc_ctx* c) {
    if (!ds_active() || !g_ds.dl_done) return 0;
    RET(0u);   /* < 30 s : laisse fn_80164DA8 attendre proprement la reconnexion sur MPNetwork */
    return 1;
}

/* --- Entry-hooks WiFiMP (mode 2 : copie des Pokémon) --- */

/* entry-hook: 0x802625E4 (WiFiMP::Update) */
int ds_mp_update(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    uint32_t self = ARG(0);
    uint32_t running = rd32(self + 0xFC4u);
    uint32_t prev = rd32(self + 0xFB0u);
    if (!running) {
        wr32(self + 0xFACu, 0u);
        wr16(self + 0xF0Au, 0u);
        g_ds.mp_ticks = 0;
        g_ds.mp_connected = 0;
        if (prev != 0u) {
            wr32(self + 0xFB0u, 0u);
            wr32(self + 0xF04u, rd32(self + 0xF04u) + 1u);
            RET(1u);
        } else {
            RET(0u);
        }
        return 1;
    }
    wr32(self + 0xFACu, 6u);   /* MP_STATE_RUNNING */
    g_ds.mp_ticks++;
    /* Laisse 5 trames avec 0 client pour que part_020.c avance Etape 1 -> Etape 2, puis reconnecte AID 1. */
    if (g_ds.mp_ticks == 6 && !g_ds.mp_connected) {
        for (int i = 0; i < 6; i++) wr8(self + 0xF0Cu + 6u + (uint32_t)i, DS_MAC[i]);
        wr16(self + 0xF0Au, 0x0002u);   /* bit 1 = AID 1 connecté */
        wr32(self + 0xF04u, rd32(self + 0xF04u) + 1u);
        g_ds.mp_connected = 1;
        hle_log("[ds] WiFiMP : DS virtuelle reconnectee (AID 1) -> transfert pseudo:savedata/*\n");
    }
    if (prev != 6u) {
        wr32(self + 0xFB0u, 6u);
        wr32(self + 0xF04u, rd32(self + 0xF04u) + 1u);
        RET(1u);
    } else {
        RET(0u);
    }
    return 1;
}

/* entry-hook: 0x80262984 (WiFiMP::DisconnectAid) */
int ds_mp_disconn(ppc_ctx* c) {
    if (!ds_active() || !ds_is_copy_mode(c)) return 0;
    uint32_t self = ARG(0), aid = ARG(1);
    if (aid == 1u) {
        uint16_t bm = rd16(self + 0xF0Au);
        wr16(self + 0xF0Au, (uint16_t)(bm & ~0x0002u));
        wr32(self + 0xF04u, rd32(self + 0xF04u) + 1u);
        g_ds.mp_connected = 0;
        hle_log("[ds] WiFiMP : DS virtuelle deconnectee (fin de copie)\n");
    }
    RET(0);
    return 1;
}

/* --- Entry-hooks fichiers virtuels pseudo:savedata --- */

/* entry-hook: 0x802604FC (DSFile_OpenRead(mp, aid, path)) */
int ds_file_open_r(ppc_ctx* c) {
    if (!ds_active()) return 0;
    uint32_t paddr = ARG(2);
    if (paddr < 0x80000000u || paddr >= 0x94000000u) return 0;
    char path[96];
    size_t i = 0;
    while (i + 1 < sizeof path) {
        uint8_t ch = rd8(paddr + (uint32_t)i);
        if (!ch) break;
        path[i++] = (char)ch;
    }
    path[i] = 0;
    uint32_t fd = 0;
    if (strcmp(path, "pseudo:savedata/PLAYER_DATA") == 0)      fd = DS_FD_PLAYER;
    else if (strcmp(path, "pseudo:savedata/TEMOTI_POKE") == 0) fd = DS_FD_PARTY;
    else if (strcmp(path, "pseudo:savedata/TEMOTI_ITEM") == 0) fd = DS_FD_ITEM;
    else if (strcmp(path, "pseudo:savedata/BOXDATA") == 0)     fd = DS_FD_BOXDATA;
    else return 0;

    g_ds.fd_size[fd - DS_FD_BASE] = 0;
    hle_log("[ds] OpenRead('%s') -> fd=0x%X\n", path, fd);
    RET(fd);
    return 1;
}

static int is_ds_fd(uint32_t fd) { return fd >= DS_FD_BASE && fd < DS_FD_BASE + 4u; }

/* entry-hook: 0x80260580 (DSFile_ReadAsync(mp, fd, dst, maxlen)) */
int ds_file_read(ppc_ctx* c) {
    if (!ds_active()) return 0;
    uint32_t fd = ARG(1) & 0xFFFFu, dst = ARG(2), maxlen = ARG(3);
    if (!is_ds_fd(fd)) return 0;
    if (dst < 0x80000000u || dst + maxlen > 0x94000000u) { RET(0xFFFFFFFFu); return 1; }

    const uint8_t* src = NULL;
    uint32_t slen = 0;
    switch (fd) {
    case DS_FD_PLAYER:  src = g_ds.player_data; slen = DS_PLAYER_LEN;  break;
    case DS_FD_PARTY:   src = g_ds.party_data;  slen = DS_PARTY_LEN;   break;
    case DS_FD_ITEM:    src = g_ds.bag_data;    slen = DS_BAG_LEN;     break;
    case DS_FD_BOXDATA: src = g_ds.box_data;    slen = DS_BOXDATA_LEN; break;
    }
    if (slen > maxlen) slen = maxlen;
    memcpy(PPC_MEM(dst), src, slen);
    g_ds.fd_size[fd - DS_FD_BASE] = slen;
    hle_log("[ds] ReadAsync(fd=0x%X dst=%08X max=%u) -> %u octets\n", fd, dst, maxlen, slen);
    RET(0);
    return 1;
}

/* entry-hook: 0x80260458 (DSFile_IsBusy(mp, fd)) -> 0 = terminé */
int ds_file_busy(ppc_ctx* c) {
    if (!ds_active()) return 0;
    uint32_t fd = ARG(1) & 0xFFFFu;
    if (!is_ds_fd(fd)) return 0;
    RET(0u);
    return 1;
}

/* entry-hook: 0x8026049C (DSFile_GetReadSize(mp, fd)) */
int ds_file_size(ppc_ctx* c) {
    if (!ds_active()) return 0;
    uint32_t fd = ARG(1) & 0xFFFFu;
    if (!is_ds_fd(fd)) return 0;
    RET(g_ds.fd_size[fd - DS_FD_BASE]);
    return 1;
}

/* entry-hook: 0x802604F8 (DSFile_Close(mp, fd)) */
int ds_file_close(ppc_ctx* c) {
    if (!ds_active()) return 0;
    uint32_t fd = ARG(1) & 0xFFFFu;
    if (!is_ds_fd(fd)) return 0;
    g_ds.fd_size[fd - DS_FD_BASE] = 0;
    RET(0u);
    return 1;
}
