#include "cpr_game.h"
// Explicit little-endian wire layout. No ABI padding, pointers or native floats.
// Header: CPR1, version, length, CRC32. Body includes 220 fixed 12-byte slots.
enum { HEADER = 12, VERSION = 1, SAVE_CAP = 4095 };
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
#define FIELD(v, b, max)                                                                               \
    do {                                                                                               \
        uint32_t raw = field(s, (v), (b), (max));                                                      \
        if (s->in)                                                                                     \
            (v) = raw;                                                                                 \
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
        BYTE(g->slot, 3);
        BYTE(g->grade, 5);
        BYTE(g->level, 10);
        BYTE(g->owner, HEROES);
        for (int j = 0; j < 3; j++)
            BYTE(g->affix[j], AFFIXES);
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
    for (int i = 0; i < 3; i++)
        BYTE(m->slots[i], 5);
    BYTE(m->spinning, 42);
    BYTE(m->spins, 50);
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
    WORD(d->phase, 719);
    WORD(d->gate_phase, 359);
    WORD(d->rail, 1000);
    int count = d->count;
    BYTE(count, CPR_MAX);
    if (s->in)
        d->count = 0;
    for (int i = 0; i < CPR_MAX; i++) {
        Coin empty = {0};
        Coin *a = i < count ? &d->coins[i] : &empty;
        int k = a->kind + a->bonus * KINDS, t = a->tier, spin = a->spin;
        BYTE(k, 2 * KINDS - 1);
        BYTE(t, 10);
        BYTE(spin, 255);
        float x = field(s, (uint32_t)(a->x * 32 + .5f), 2, 11520) / 32.f;
        float y = field(s, (uint32_t)(a->y * 32 + .5f), 2, 11520) / 32.f;
        float z = field(s, (uint32_t)(a->z * 32 + .5f), 2, 65535) / 32.f;
        float vx = (int)transfer(s, (uint32_t)cpr_clip(a->vx * 12 + 128.5f, 0, 255), 1) - 128;
        float vy = (int)transfer(s, (uint32_t)cpr_clip(a->vy * 12 + 128.5f, 0, 255), 1) - 128;
        float vz = (int)transfer(s, (uint32_t)cpr_clip(a->vz * 12 + 128.5f, 0, 255), 1) - 128;
        if (s->in && i < count) {
            if (!t)
                s->bad = 1;
            cpr_add(d, k % KINDS, t, x, y, z);
            a->bonus = k / KINDS;
            a->spin = spin;
            a->vx = vx / 12;
            a->vy = vy / 12;
            a->vz = vz / 12;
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
    transfer(&s, VERSION, 2);
    transfer(&s, (uint32_t)length, 2);
    transfer(&s, crc32(buf + HEADER, length - HEADER), 4);
    return length;
}
int cpr_game_save_decode(const uint8_t *buf, size_t len) {
    if (buf && len >= HEADER && len <= SAVE_CAP) {
        Stream s = {0, buf, 0, len, 0};
        if (transfer(&s, 0, 4) == 0x31525043 && transfer(&s, 0, 2) == VERSION &&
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
