#include "cpr_game.h"
#define P cpr.p
#define B cpr.b
#define T cpr.p.talent
const char *const hero_names[HEROES] = {"铁盾卫士", "狂战斧手", "圣光牧师", "烈焰魔导",
                                        "剧毒游侠", "招财兔侠", "雷霆枪兵", "暗影刺客",
                                        "机械工匠", "冰霜圣女", "黄金骑士", "龙裔剑圣"};
const char *const skills[HEROES] = {"全团护盾",   "破甲暴击",   "群疗转盾", "群体灼烧",
                                    "叠毒穿甲",   "偷金币掉宝", "雷枪连击", "首领斩杀",
                                    "加速造巨币", "冰封狂暴",   "金币增伤", "暴击返薪"};
const int rarity[HEROES] = {0, 1, 0, 1, 2, 2, 1, 3, 2, 3, 3, 4};
const char *const backgrounds[6] = {"吝啬鬼", "赏金猎人", "偷币贼", "赌徒", "幸运星", "铁壁"};
const char *const traits[6] = {"薪资-3", "首领+40%", "攻击偷币", "暴击+20%", "掉宝+5%", "护盾+30%"};
const char *const affixes[AFFIXES] = {"攻击", "减薪", "暴击", "爆伤", "毒伤",
                                      "掉宝", "护盾", "币值", "猎首"};
const char *const towns[BUILDINGS] = {"市政厅",     "铁匠铺",   "魔法塔",
                                      "冒险者酒馆", "金库银行", "幸运赌场"};
const char *const passives[BUILDINGS] = {"全员生命 +10%", "装备主属性 +20%", "全员攻击 +10%",
                                         "每次发薪 +1",   "币值 +10%",       "中奖率 +3%"};
const char *const talents[NODES] = {
    "快速补弹", "推板提速", "护栏延时", "震台冷却", "连发提速", "巨币投放", "扩编席位", "减少薪资",
    "全团攻击", "全团生命", "护盾共鸣", "战地治疗", "精准暴击", "暴击威力", "剧毒侵袭", "寻宝大师",
    "首领追猎", "铸币增值", "感应扩容", "连线加成", "星珠转盘", "奖池充能", "瀑布增量", "狂暴延时"};
const char *const regions[5] = {"浮空林地", "炽岩熔窟", "极光雪原", "幽影古堡", "星穹王座"};
const char *const bosses[9] = {"苔冠树王", "熔炉巨像", "晶霜蝎皇", "夜翼女王",  "蚀星魔神",
                               "石像巨魔", "恶魔领主", "贪婪金龙", "虚空九头蛇"};

int cpr_limit_party(void) { return 3 + T[ROSTER]; }
int cpr_in_team(int id) {
    for (int i = 0; i < cpr_limit_party(); i++)
        if (P.team[i] == id)
            return i;
    return -1;
}
static int spend(int gold, int gems, int tickets, int dust) {
    if (P.gold < gold || P.gems < gems || P.tickets < tickets || P.dust < dust) {
        cpr_note("资源不足");
        return 0;
    }
    P.gold -= gold;
    P.gems -= gems;
    P.tickets -= tickets;
    P.dust -= dust;
    return 1;
}
int cpr_recruit(int id) {
    if ((unsigned)id >= HEROES)
        return 0;
    Hero *h = P.hero + id;
    if (h->star >= 5 || !spend(100 * (1 + h->star), 0, 1 + rarity[id], 0))
        return 0;
    if (!h->star)
        h->trait = cpr_roll(6);
    h->star++;
    h->hp = cpr_hp(id);
    cpr_note(h->star == 1 ? "招募成功" : "升星成功");
    return 1;
}
int cpr_swap(int id, int pos) {
    if ((unsigned)id >= HEROES || (unsigned)pos >= (unsigned)cpr_limit_party() || !P.hero[id].star)
        return 0;
    int prev = cpr_in_team(id);
    if (prev >= 0)
        P.team[prev] = P.team[pos];
    P.team[pos] = id;
    cpr_note("编队已更新");
    return 1;
}
int cpr_origin(int id) {
    if ((unsigned)id >= HEROES || !P.hero[id].star || !spend(0, 3, 0, 0))
        return 0;
    Hero *h = P.hero + id;
    h->trait = (h->trait + 1 + cpr_roll(5)) % 6;
    cpr_note("背景已重洗");
    return 1;
}

static int main_stat(int slot) {
    const int base[] = {ATK, BARRIER, CRIT, VALUE};
    return base[slot];
}
int cpr_stat(int id, int stat) {
    int n = 0;
    for (int i = 0; i < BAG; i++) {
        Gear *g = P.bag + i;
        if (!g->grade || g->owner != id + 1)
            continue;
        if (main_stat(g->slot) == stat)
            n += (2 * g->grade + g->level) * (5 + P.town[1]) / 5;
        for (int j = 0; j < 3; j++)
            if (g->affix[j] == stat + 1)
                n += g->grade;
    }
    return n;
}
int cpr_hp(int id) {
    return (90 + P.hero[id].star * 36 + ((id == 0 || id == 10) ? 90 : 0)) *
           (10 + P.town[0] + 2 * T[HEALTH]) / 10;
}
int cpr_wage(int id) {
    return cpr_limit((id == 6 ? 3 : 6) + rarity[id] - (P.hero[id].trait == 0 ? 3 : 0) - T[WAGES] -
                         cpr_stat(id, DISCOUNT) / 3,
                     2, 12);
}
static void reroll(Gear *g) {
    for (int i = 0; i < 3; i++)
        g->affix[i] = i < 1 + g->grade / 2 ? 1 + cpr_roll(AFFIXES) : 0;
}
static int score(const Gear *g) { return g->grade * 10 + g->level * 2; }
int cpr_drop(int grade) {
    grade = cpr_limit(grade, 1, 5);
    int weak = -1;
    for (int i = 0; i < BAG; i++) {
        Gear *g = P.bag + i;
        if (!g->grade) {
            weak = i;
            break;
        }
        if (!g->owner && (weak < 0 || score(g) < score(P.bag + weak)))
            weak = i;
    }
    if (grade <= P.recycle || weak < 0 || score(P.bag + weak) >= grade * 10) {
        cpr_gain(&P.dust, grade * 4);
        return -1;
    }
    Gear *g = P.bag + weak;
    cpr_gain(&P.dust, g->grade * 4);
    *g = (Gear){.grade = grade, .slot = cpr_roll(4)};
    reroll(g);
    cpr_note(grade == 5 ? "传说装备入袋" : "获得新装备");
    cpr.ui.new_gear = 1;
    return weak;
}
int cpr_equip(int id, int item) {
    if ((unsigned)id >= HEROES || !P.hero[id].star || (unsigned)item >= BAG || !P.bag[item].grade)
        return 0;
    Gear *g = P.bag + item;
    int remove = g->owner == id + 1;
    for (int i = 0; i < BAG; i++)
        if (P.bag[i].owner == id + 1 && P.bag[i].slot == g->slot)
            P.bag[i].owner = 0;
    g->owner = remove ? 0 : id + 1;
    return 1;
}
int cpr_best(int id) {
    if ((unsigned)id >= HEROES || !P.hero[id].star)
        return 0;
    for (int slot = 0; slot < 4; slot++) {
        int best = -1;
        for (int i = 0; i < BAG; i++) {
            Gear *g = P.bag + i;
            if (g->grade && g->slot == slot && (!g->owner || g->owner == id + 1) &&
                (best < 0 || score(g) > score(P.bag + best)))
                best = i;
        }
        if (best >= 0 && !P.bag[best].owner)
            cpr_equip(id, best);
    }
    cpr_note("已穿戴最优装备");
    return 1;
}
// 0 strengthen, 1 reforge, 2 fuse two loose pieces into selected, 3 salvage.
int cpr_forge(int item, int action) {
    if ((unsigned)item >= BAG || !P.bag[item].grade)
        return 0;
    Gear *g = P.bag + item;
    if (action == 0) {
        if (g->level >= 10 || !spend(50, 0, 0, 5 + g->level))
            return 0;
        g->level++;
    } else if (action == 1) {
        if (!spend(0, 2, 0, 0))
            return 0;
        int old = g->affix[0];
        reroll(g);
        if (old == g->affix[0])
            g->affix[0] = old % AFFIXES + 1;
    } else if (action == 2) {
        int a = -1, b = -1;
        if (g->grade == 5)
            return 0;
        for (int i = 0; i < BAG; i++)
            if (i != item && !P.bag[i].owner && P.bag[i].grade == g->grade) {
                if (a < 0)
                    a = i;
                else {
                    b = i;
                    break;
                }
            }
        if (b < 0) {
            cpr_note("还需两件同品质闲装");
            return 0;
        }
        P.bag[a] = P.bag[b] = (Gear){0};
        g->grade++;
        reroll(g);
    } else if (action == 3 && !g->owner) {
        cpr_gain(&P.dust, g->grade * 4);
        *g = (Gear){0};
    } else
        return 0;
    cpr_note("工坊操作完成");
    return 1;
}
int cpr_study(int node) {
    if ((unsigned)node >= NODES)
        return 0;
    int lv = T[node];
    if (lv >= (node == AUTO ? 1 : 3) || !spend(150 * (lv + 1), lv, 0, 0))
        return 0;
    T[node]++;
    cpr_note("研究完成");
    return 1;
}
int cpr_build(int town) {
    if ((unsigned)town >= BUILDINGS)
        return 0;
    int lv = P.town[town];
    if (lv >= 10 || !spend(250 * (lv + 1), lv + 1, 0, 0))
        return 0;
    P.town[town]++;
    cpr_note("建筑已升级");
    return 1;
}
int cpr_boss(void) {
    if (P.mode == CHALLENGE)
        return 5 + P.challenge;
    if (P.mode == TOWER)
        return (P.floor - 1) % 5;
    if (P.mode == ADVENTURE && P.stage % 5 == 4 && B.wave == 2)
        return P.stage / 5;
    return -1;
}
int cpr_enemy_count(void) {
    int n = 0;
    for (int i = 0; i < MONSTERS; i++)
        n += B.hp[i] > 0;
    return n;
}
static int depth(void) {
    return P.mode == TOWER ? cpr_limit(P.floor, 1, 1000000) : P.mode == CHALLENGE ? 24 : P.stage;
}
void cpr_encounter(void) {
    int w = B.wave;
    B = (Battle){.wave = w};
    if (P.mode == ARCADE)
        return;
    int d = depth(), boss = cpr_boss();
    B.max = P.mode == CHALLENGE ? 12500 + P.challenge * 2800
            : P.mode == TOWER   ? 900 + d * 350
                                : (130 + d * 47 + d * d * 9) * (boss >= 0 ? 5 : 1);
    for (int i = 0; i < (boss >= 0 ? 1 : MONSTERS); i++)
        B.hp[i] = B.max;
    for (int i = 0; i < HEROES; i++) {
        Hero *h = P.hero + i;
        if (!h->star)
            continue;
        if (!w) {
            h->hp = cpr_hp(i);
            h->shield = 0;
        } else if (!h->hp)
            h->hp = cpr_hp(i) / 2;
    }
}
void cpr_mode(int mode, int index) {
    if ((unsigned)mode > ARCADE)
        return;
    if (mode == CHALLENGE)
        P.challenge = cpr_limit(index, 0, 3);
    if (mode == ADVENTURE)
        P.stage = cpr_limit(index, 0, cpr_limit(P.cleared, 0, 24));
    if ((mode == ARCADE) != (P.mode == ARCADE)) {
        cpr_setup_table(mode == ARCADE);
    }
    cpr.ui.held = cpr.ui.drag = 0;
    P.mode = mode;
    B.wave = 0;
    cpr_encounter();
    cpr.ui.tab = 0;
    cpr.ui.banner = 0;
    for (int i = 0; i < 24; i++)
        cpr.ui.fx[i].life = 0;
    for (int i = 0; i < CPR_MAX; i++)
        cpr.ui.flights[i].life = 0;
    for (int i = 0; i < HEROES; i++)
        cpr.ui.hit[i] = cpr.ui.heal[i] = 0;
    for (int i = 0; i < MONSTERS; i++)
        cpr.ui.enemy_hit[i] = 0;
    cpr.ui.flashing = 0;
}
static int first(void) {
    for (int i = 0; i < MONSTERS; i++)
        if (B.hp[i] > 0)
            return i;
    return -1;
}
static void damage(int i, int amount) {
    if (i >= 0 && B.hp[i] > 0) {
        B.hp[i] = cpr_limit(B.hp[i] - amount, 0, B.max);
        cpr.ui.enemy_hit[i] = 4;
    }
}
void cpr_clear_wave(void) {
    if (P.mode == ARCADE || B.rest)
        return;
    for (int i = 0; i < MONSTERS; i++)
        damage(i, cpr_boss() < 0 ? B.max : B.max / (P.mode == CHALLENGE ? 10 : 4) + 1);
}
static void shield(int id, int amount) {
    Hero *h = P.hero + id;
    int bonus = 100 + 10 * T[ARMOR] + (h->trait == 5 ? 30 : 0) + 3 * cpr_stat(id, BARRIER);
    h->shield = cpr_limit(h->shield + amount * bonus / 100, 0, cpr_hp(id));
}
static void attack(int id, int target) {
    Hero *h = P.hero + id;
    cpr_gain(&cpr.m.combo, 1);
    cpr.m.combo_time = 90;
    int boss = cpr_boss(), ult = ++h->combo == 4;
    if (ult)
        h->combo = 0;
    int chance = 10 + 5 * T[PRECISION] + cpr_stat(id, CRIT) + (h->trait == 3 ? 20 : 0);
    if (id == 7 && boss >= 0 && B.hp[target] < B.max / 3)
        chance = 100;
    int crit = cpr_roll(100) < chance;
    int dmg = (13 + h->star * 8 + rarity[id] * 6 + cpr_stat(id, ATK) * 2) *
              (10 + P.town[2] + 2 * T[MIGHT]) / 10;
    if (boss >= 0)
        dmg =
            dmg * (100 + 15 * T[BOUNTY] + (h->trait == 1 ? 40 : 0) + 4 * cpr_stat(id, HUNT)) / 100;
    if (ult)
        dmg *= 3;
    if (id == 10) {
        dmg += cpr_limit(P.gold / 150, 0, 150);
        shield(id, 8);
    }
    if (cpr.m.rage)
        dmg += dmg / 2;
    if (crit) {
        dmg = dmg * (180 + 30 * T[BRUTAL] + 5 * cpr_stat(id, POWER) + (id == 1 ? 130 : 0)) / 100;
        if (id == 11)
            h->pay += cpr_wage(id) / 2;
    }
    if (id == 1)
        dmg += dmg / 3;
    if (id == 7 && boss >= 0 && crit)
        dmg *= 2;
    if (id == 11)
        dmg *= 2;
    if (id == 6)
        dmg += dmg / 2;
    if (id == 4)
        B.poison = cpr_limit(B.poison + 1 + T[TOXIN] + cpr_stat(id, VENOM) / 3 + ult * 3, 0, 24);
    if (id == 3)
        B.burn = 120 + ult * 120;
    if (id == 9)
        B.frost = 90 + ult * 150;
    if (id == 5 || h->trait == 2)
        cpr_gain(&P.gold, ult ? 24 : 6);
    if (id == 8 && (ult || cpr_roll(4) == 0))
        cpr_giant_prize();
    if (id == 0 || id == 2) {
        for (int j = 0; j < PARTY; j++) {
            int k = P.team[j];
            if (k == HEROES)
                continue;
            Hero *ally = P.hero + k;
            if (!ally->hp)
                continue;
            if (id == 0)
                shield(k, ult ? 26 : 6);
            else {
                int hp = ally->hp + (ult ? 35 : 9) + 4 * T[MEDIC];
                if (hp > cpr_hp(k))
                    shield(k, hp - cpr_hp(k));
                int actual = cpr_limit(hp, 0, cpr_hp(k)) - ally->hp;
                if (actual > 0) {
                    cpr.ui.healed[k] = actual + (cpr.ui.heal[k] ? cpr.ui.healed[k] : 0);
                    cpr.ui.heal[k] = 32;
                }
                ally->hp += actual;
            }
        }
    }
    if (boss == 5)
        dmg = dmg / (id == 1 ? 3 : 8) + 1;
    damage(target, dmg);
    if (id == 3 || (ult && id == 11))
        for (int j = 0; j < MONSTERS; j++)
            if (j != target)
                damage(j, dmg);
    cpr.ui.next = (cpr.ui.next + 1) % 24;
    // Reserve the caption through impact and fade. Expiration of an older hit
    // must not move a still-visible number to a different row.
    unsigned used = 0;
    for (int i = 0; i < 24; i++)
        if (i != cpr.ui.next && cpr.ui.fx[i].life)
            used |= 1u << cpr.ui.fx[i].cell;
    int cell = cpr_in_team(id);
    while (used & (1u << cell))
        cell = (cell + 1) % 24;
    cpr.ui.fx[cpr.ui.next] = (Effect){id, target, dmg, 32, crit, ult, cell};
    cpr.ui.sound |= S_HIT | (crit ? S_CRIT : 0);
}
static void payroll(int amount, int x, int material) {
    if (P.mode == ARCADE || B.rest || first() < 0)
        return;
    int recipients[PARTY], count = 0;
    for (int i = 0; i < cpr_limit_party(); i++) {
        int id = P.team[i];
        if (id == HEROES)
            continue;
        Hero *h = P.hero + id;
        if (!h->hp)
            continue;
        // Slots repeat copper, silver, gold. If a slot group is empty,
        // fall back to paying the surviving party.
        if (material >= 0 && i % 3 != material)
            continue;
        recipients[count++] = id;
        int wage = cpr_wage(id);
        h->pay = cpr_limit(h->pay + (amount + P.town[3]) * (cpr.m.rage ? 2 : 1), 0, wage * 3);
        while (h->pay >= wage && first() >= 0) {
            h->pay -= wage;
            attack(id, first());
        }
    }
    if (!count && material >= 0) {
        payroll(amount, x, -1);
        return;
    }
    if (count) {
        Interface *ui = &cpr.ui;
        int n = ui->flight;
        ui->flight = (n + 1) % CPR_MAX;
        ui->flights[n].x = x;
        ui->flights[n].life = 28;
        ui->flights[n].id[0] = recipients[ui->recipient % count];
        ui->flights[n].id[1] = count > 1 ? recipients[(ui->recipient + 1) % count] : HEROES;
        ui->recipient = (ui->recipient + 1) % count;
    }
}

void cpr_pay(int amount, int x) { payroll(amount, x, -1); }
void cpr_pay_material(int kind, int tier, int x) {
    payroll(tier, x, kind <= GOLD ? kind : -1);
}

static void victory(void) {
    int boss = cpr_boss();
    cpr_gain(&P.gold, boss < 0 ? 40 : 200);
    if (P.mode == TOWER) {
        P.best = P.floor;
        cpr_gain(&P.floor, 1);
        cpr_drop(3 + cpr_roll(3));
        cpr_gain(&P.tickets, 2);
        cpr_note("登塔成功  获得装备与扭蛋币");
    } else if (P.mode == CHALLENGE) {
        P.trophies |= 1 << P.challenge;
        cpr_gain(&P.gems, 10);
        cpr_drop(5);
        cpr_note("挑战成功  传说战利品");
    } else if (++B.wave == 3) {
        B.wave = 0;
        if (P.stage >= P.cleared) {
            P.cleared = P.stage + 1;
            if (boss >= 0) {
                cpr_gain(&P.gems, 10);
                cpr_gain(&P.tickets, 5);
                cpr_drop(3 + cpr_roll(3));
            }
            const char *unlocks[] = {"解锁巨币连发", "解锁宝箱双掉", "红宝石额外加一",
                                     "扭蛋币额外加一", "全章通关  法球触发转盘"};
            cpr_note(boss >= 0 ? unlocks[boss] : "通关  已解锁下一关");
        }
        if (P.stage < 24)
            P.stage++;
    }
    B.rest = 55;
}
void cpr_battle(void) {
    if (P.mode == ARCADE)
        return;
    if (B.rest) {
        if (--B.rest == 0)
            cpr_encounter();
        return;
    }
    if (!cpr_enemy_count()) {
        victory();
        return;
    }
    if (B.frost)
        B.frost--;
    if (B.burn)
        B.burn--;
    if (cpr.frame % 30 == 0) {
        if (B.burn)
            for (int i = 0; i < MONSTERS; i++)
                damage(i, 10 + T[MIGHT] * 4);
        if (B.poison)
            damage(first(), (B.max / 800 + 1) * B.poison);
    }
    if (!cpr_enemy_count()) {
        victory();
        return;
    }
    int boss = cpr_boss();
    if (boss == 6 && !B.frost && B.hp[0] < B.max / 2)
        B.angry = 1;
    B.charge += B.frost ? 1 : B.angry ? 5 : 2;
    if (B.charge < 300)
        return;
    B.charge = 0;
    B.turn++;
    int hit = 10 + depth() * 2 + (boss >= 0 ? 18 : 0);
    if (B.angry && !B.frost)
        hit *= 2;
    if (boss == 7) {
        int drain = cpr_limit(P.gold / 12, 0, 250);
        P.gold -= drain;
        B.hp[0] = cpr_limit(B.hp[0] + drain, 0, B.max);
    }
    if (boss == 8 && !B.poison)
        B.hp[0] = cpr_limit(B.hp[0] + B.max / 6, 0, B.max);
    int alive = 0;
    for (int i = 0; i < PARTY; i++) {
        int id = P.team[i];
        if (id == HEROES)
            continue;
        Hero *h = P.hero + id;
        if (!h->hp)
            continue;
        if (!alive || boss == 8 || (boss >= 0 && B.turn % 3 == 0)) {
            int n = (id == 0 || id == 10) ? hit * 2 / 3 : hit;
            int absorb = cpr_limit(n, 0, h->shield);
            cpr.ui.hit[id] = 6;
            h->shield -= absorb;
            h->hp = cpr_limit(h->hp - n + absorb, 0, cpr_hp(id));
        }
        alive += h->hp > 0;
    }
    cpr.ui.flashing = 12;
    if (!alive) {
        B.rest = 100;
        B.wave = 0;
        cpr_note("全队休整  即将重新出击");
    }
}

// Mirror the workshop rules without mutating the profile or spending currency.
unsigned cpr_hints(void) {
    unsigned result = 0;
    int best[4] = {0}, worn[HEROES][4] = {{0}};
    int loose[6] = {0}, total[6] = {0};
    for (int i = 0; i < BAG; i++) {
        const Gear *g = &P.bag[i];
        if (!g->grade)
            continue;
        total[g->grade]++;
        if (g->owner)
            worn[g->owner - 1][g->slot] = score(g);
        else {
            loose[g->grade]++;
            if (best[g->slot] < score(g))
                best[g->slot] = score(g);
        }
        if (g->level < 10 && P.gold >= 50 && P.dust >= 5 + g->level)
            result |= 2;
    }
    // The selected item may be worn. Both consumed pieces must be loose.
    for (int i = 1; i < 5; i++)
        if (loose[i] >= 2 && total[i] >= 3)
            result |= 2;
    for (int i = 0; i < HEROES; i++) {
        int star = P.hero[i].star;
        if (star < 5 && P.gold >= 100 * (1 + star) && P.tickets >= 1 + rarity[i])
            result |= 1;
        if (star)
            for (int j = 0; j < 4; j++)
                if (best[j] > worn[i][j])
                    result |= 2;
    }
    for (int i = 0; i < NODES; i++) {
        int lv = T[i];
        if (lv < (i == AUTO ? 1 : 3) && P.gold >= 150 * (lv + 1) && P.gems >= lv)
            result |= 4;
    }
    for (int i = 0; i < BUILDINGS; i++) {
        int lv = P.town[i];
        if (lv < 10 && P.gold >= 250 * (lv + 1) && P.gems >= lv + 1)
            result |= 8;
    }
    return result;
}
