#include "cpr_game.h"
// Explicit little-endian wire layout. No ABI padding, pointers or native floats.
// Header: CPR1, version, length, CRC32. Body includes 288 fixed 12-byte slots.
enum { HEADER = 12, SAVE_CAP = 4095 };
typedef struct {
    uint8_t *out;
    const uint8_t *in;
    size_t pos, end;
    int bad;
} Stream;
static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int j = 0; j < 8; j++)
            c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
    }
    return ~c;
}
static uint32_t transfer(Stream *s, uint32_t n, int bytes) {
    if (s->pos + bytes > s->end) {
        s->bad = 1;
        return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < bytes; i++) {
        if (s->in)
            v |= (uint32_t)s->in[s->pos] << (8 * i);
        else
            s->out[s->pos] = (uint8_t)(n >> (8 * i));
        s->pos++;
    }
    return s->in ? v : n;
}
static uint32_t field(Stream *s, uint32_t n, int bytes, uint32_t limit) {
    uint32_t v = transfer(s, n, bytes);
    if (v > limit) {
        s->bad = 1;
        return 0;
    }
    return v;
}
#define FIELD(v, b, max)                                                                           \
    do {                                                                                           \
        uint32_t raw = field(s, (v), (b), (max));                                                  \
        if (s->in)                                                                                 \
            (v) = raw;                                                                             \
    } while (0)
#define BYTE(v, max) FIELD(v, 1, max)
#define WORD(v, max) FIELD(v, 2, max)
#define TOTAL(v) FIELD(v, 4, 99999999)
static void body(Stream *s) {
    Profile *p = &cpr.p;
    Battle *b = &cpr.b;
    Machine *m = &cpr.m;
    Pusher *d = &cpr.table;
    FIELD(cpr.rng, 4, UINT32_MAX);
    FIELD(cpr.frame, 4, UINT32_MAX);
    TOTAL(p->gold);
    TOTAL(p->gems);
    TOTAL(p->tickets);
    TOTAL(p->dust);
    BYTE(p->cleared, 25);
    BYTE(p->stage, 24);
    BYTE(p->challenge, 3);
    BYTE(p->trophies, 15);
    TOTAL(p->floor);
    TOTAL(p->best);
    BYTE(p->mode, 3);
    BYTE(p->recycle, 4);
    for (int i = 0; i < NODES; i++)
        BYTE(p->talent[i], i == AUTO ? 1 : 3);
    for (int i = 0; i < BUILDINGS; i++)
        BYTE(p->town[i], 10);
    for (int i = 0; i < HEROES; i++) {
        Hero *h = p->hero + i;
        BYTE(h->star, 5);
        BYTE(h->trait, 5);
        WORD(h->hp, 2000);
        WORD(h->shield, 2000);
        BYTE(h->pay, 120);
        BYTE(h->combo, 3);
    }
    int seen = 0;
    for (int i = 0; i < PARTY; i++) {
        BYTE(p->team[i], HEROES);
        int id = p->team[i];
        if (id == HEROES)
            continue;
        if (!p->hero[id].star || i >= cpr_limit_party() || (seen & (1 << id)))
            s->bad = 1;
        seen |= 1 << id;
    }
    if (!seen || !cpr.rng || !p->floor || p->stage > p->cleared)
        s->bad = 1;
    int slots[HEROES] = {0};
    for (int i = 0; i < BAG; i++) {
        Gear *g = p->bag + i;
        // Two nibbles per byte leave 144 bytes for the machine state.
        uint8_t *a = &g->affix[0];
        int desc = g->slot | (g->grade << 4), lv = g->level | (g->owner << 4);
        int mods = a[0] | (a[1] << 4);
        BYTE(desc, 255);
        BYTE(lv, 255);
        BYTE(mods, 255);
        BYTE(a[2], AFFIXES);
        if (s->in) {
            g->slot = desc & 15;
            g->grade = desc >> 4;
            g->level = lv & 15;
            g->owner = lv >> 4;
            a[0] = mods & 15;
            a[1] = mods >> 4;
        }
        if (g->slot >= 4 || g->grade > 5 || g->level > 10 || g->owner > HEROES || a[0] > AFFIXES ||
            a[1] > AFFIXES) {
            s->bad = 1;
            continue;
        }
        if (g->owner) {
            int id = g->owner - 1;
            if (!g->grade || !p->hero[id].star || (slots[id] & (1 << g->slot)))
                s->bad = 1;
            slots[id] |= 1 << g->slot;
        }
    }
    FIELD(b->max, 4, 400000000);
    for (int i = 0; i < MONSTERS; i++)
        FIELD(b->hp[i], 4, (uint32_t)b->max);
    WORD(b->charge, 300);
    BYTE(b->wave, 2);
    FIELD(b->turn, 4, INT32_MAX - 1);
    BYTE(b->poison, 24);
    WORD(b->burn, 240);
    BYTE(b->frost, 240);
    BYTE(b->angry, 1);
    BYTE(b->rest, 100);
    BYTE(m->jp, 99);
    for (int i = 0; i < 9; i++)
        BYTE(m->slots[i], 7);
    for (int i = 0; i < MAG; i++)
        BYTE(m->ammo[i], GOLD);
    for (int i = 0; i < 8; i++)
        BYTE(m->lanes[i], 99);
    BYTE(m->loaded, MAG);
    BYTE(m->reload, 16);
    BYTE(m->swing, 1);
    WORD(m->arm, 359);
    BYTE(m->fast, 1);
    BYTE(m->ticket, 9);
    TOTAL(m->issued);
    BYTE(m->lines, 255);
    BYTE(m->lamp, 3);
    BYTE(m->spin_index, 4);
    BYTE(m->stack, 2);
    TOTAL(m->bank);
    for (int i = 0; i < 4; i++)
        TOTAL(m->pools[i]);
    TOTAL(m->payout_queue);
    TOTAL(m->award_total);
    if (m->payout_queue < 16 * m->stack || m->payout_queue > m->award_total)
        s->bad = 1;
    BYTE(m->award, PAY_MULTI);
    BYTE(m->outlet, 7);
    BYTE(m->display_time, 40);
    BYTE(m->camera, 1);
    BYTE(m->view, 24);
    BYTE(m->game, MULTIPLIER);
    BYTE(m->round, 4);
    TOTAL(m->arcade_spins);
    BYTE(m->collection, 255);
    BYTE(m->trigger_lock, 14);
    BYTE(m->rescue, 240);
    BYTE(m->line_time, 24);
    BYTE(m->chase_prize, 7);
    BYTE(m->ball_lane, 2);
    WORD(m->ball_y, 384);
    int speed = m->ball_v + 8;
    BYTE(speed, 64);
    if (s->in)
        m->ball_v = speed - 8;
    BYTE(m->balls, 5);
    BYTE(m->get, 150);

    BYTE(cpr.ui.shock, 90);
    BYTE(cpr.ui.prize_time, 55);
    TOTAL(m->combo);
    BYTE(m->combo_time, 90);
    BYTE(m->spinning, p->mode == ARCADE ? 150 : 42);
    BYTE(m->spins, 99);
    BYTE(m->wheel, 140);
    BYTE(m->wheels, 32);
    BYTE(m->prize, 7);
    BYTE(m->rain, 180);
    BYTE(m->chests, 60);
    TOTAL(m->flood);
    WORD(m->rage, 1000);
    WORD(m->quake, 1200);
    WORD(m->cooldown, 1800);
    WORD(m->aim, 360);
    BYTE(m->multi, 3);
    BYTE(m->automatic, 1);
    BYTE(m->muted, 1);
    TOTAL(m->paid);
    TOTAL(m->record);
    BYTE(d->extension, 42);
    BYTE(d->blocked, 1);
    WORD(d->phase, 719);
    WORD(d->gate_phase, 359);
    WORD(d->rail, 1000);
    // Reserve the rest of the fixed NAND envelope, covered by CRC.
    enum { COIN_OFFSET = CPR_SAVE_BYTES - 12 * CPR_MAX - 2 };
    if (s->pos > COIN_OFFSET || s->end < COIN_OFFSET) {
        s->bad = 1;
        return;
    }
    while (s->pos < COIN_OFFSET)
        field(s, 0, 1, 0);
    int count = d->count;
    WORD(count, CPR_MAX);
    if (s->in) {
        d->count = 0;
        d->arcade = p->mode == ARCADE;
        cpr_restore_baffle();
    }
    for (int i = 0; i < CPR_MAX; i++) {
        Coin empty = {0};
        Coin *a = i < count ? &d->coins[i] : &empty;
        // Low 24 bits: kind+bonus (5), tier (7), tilt (7), state (2),
        // one-shot sensor or chute (2). The spare bit must remain clear.
        int sensor = a->state == STATE_DROPPING ? a->chute : a->crossed;
        int k = a->kind + a->bonus * KINDS;
        int code = k | (a->tier << 5) | (a->tilt << 12) | (a->state << 19) | (sensor << 21);
        FIELD(code, 3, 0x7fffff);
        int spin = a->spin;
        BYTE(spin, 255);
        // Two 13-bit positions and one 14-bit elevation, signed via bias.
        // Covers both side gutters and the full descent below the lip.
        int x = (int)(a->x * 16 + 1024.5f);
        int y = (int)(a->y * 16 + 512.5f);
        int z = (int)(a->z * 16 + 2048.5f);
        if (!s->in && ((unsigned)x > 8191 || (unsigned)y > 8191 || (unsigned)z > 16383))
            s->bad = 1;
        uint32_t xy = transfer(s, (unsigned)x | ((unsigned)y << 13) | ((unsigned)z << 26), 4);
        z = (int)((xy >> 26) | (transfer(s, (unsigned)z >> 6, 1) << 6));
        x = (int)(xy & 8191) - 1024;
        y = (int)((xy >> 13) & 8191) - 512;
        float vx = (int)transfer(s, (uint32_t)cpr_clip(a->vx * 12 + 128.5f, 0, 255), 1) - 128;
        float vy = (int)transfer(s, (uint32_t)cpr_clip(a->vy * 12 + 128.5f, 0, 255), 1) - 128;
        float vz = (int)transfer(s, (uint32_t)cpr_clip(a->vz * 6 + 128.5f, 0, 255), 1) - 128;
        if (s->in && i < count) {
            k = code & 31;
            int tier = (code >> 5) & 127, state = (code >> 19) & 3;
            int tilt = (code >> 12) & 127;
            sensor = code >> 21;
            if (!tier || k >= 2 * KINDS || state > STATE_DROPPING || tilt > 90 || sensor > 2 ||
                (state != STATE_DROPPING && (x < 0 || x > 5760 || y < 0 || y > 5760 || z < 2048)) ||
                (state == STATE_DECK && sensor) || (state == STATE_DROPPING && tilt > 85)) {
                s->bad = 1;
                return;
            }
            cpr_add(d, k % KINDS, tier, x / 16.f, y / 16.f, (z - 2048) / 16.f);
            a->bonus = k / KINDS;
            a->spin = spin;
            a->state = state;
            a->tilt = tilt;
            if (state == STATE_DROPPING)
                a->chute = sensor;
            else
                a->crossed = sensor;
            a->vx = vx / 12;
            a->vy = vy / 12;
            a->vz = vz / 6;
        }
    }
}
size_t cpr_game_save_encode(uint8_t *buf, size_t cap) {
    if (!buf || cap < HEADER)
        return 0;
    Stream s = {buf, 0, HEADER, cap < SAVE_CAP ? cap : SAVE_CAP, 0};
    body(&s);
    if (s.bad)
        return 0;
    size_t length = s.pos;
    s.pos = 0;
    transfer(&s, 0x31525043, 4);
    transfer(&s, CPR_SAVE_VERSION, 2);
    transfer(&s, (uint32_t)length, 2);
    transfer(&s, crc32(buf + HEADER, length - HEADER), 4);
    return length;
}
int cpr_game_save_decode(const uint8_t *buf, size_t len) {
    if (buf && len == CPR_SAVE_BYTES) {
        Stream s = {0, buf, 0, len, 0};
        if (transfer(&s, 0, 4) == 0x31525043 && transfer(&s, 0, 2) == CPR_SAVE_VERSION &&
            transfer(&s, 0, 2) == len && transfer(&s, 0, 4) == crc32(buf + HEADER, len - HEADER)) {
            cpr = (Game){0};
            body(&s);
            if (!s.bad && s.pos == len)
                return 1;
        }
    }
    cpr_game_init(0);
    return 0;
}
