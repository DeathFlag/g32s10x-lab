#include "cpr_draw.h"
static const char *const tabs[] = {"勇者", "装备", "天赋", "城镇", "模式"};
static const char *const slots[] = {"武器", "防具", "戒指", "圣物"};
static const char *const ranks[] = {"精良", "稀有", "史诗", "神话", "传说"};
static const char *const modes[] = {"冒险远征", "首领挑战", "无尽爬塔", "纯推币"};
static const char *const branches[] = {"推币工坊", "冒险团编队", "BD 专精", "大奖爆发"};

static void toggle(int tab) {
    U.tab = U.tab == tab ? 0 : tab;
    if (U.tab == 2)
        U.new_gear = 0;
    U.held = 0;
    U.drag = 0;
    U.target = P.challenge;
    U.position = P.stage;
}
void cpr_game_key(int key) {
    if (key == 'p') {
        U.paused = !U.paused;
        U.held = 0;
        return;
    }
    if (U.paused)
        return;
    if (key >= '1' && key <= '5') {
        toggle(key - '0');
        return;
    }
    switch (key) {
    case 'm':
        cpr_mode((P.mode + 1) % 4, P.mode == ADVENTURE ? P.challenge : P.stage);
        break;
    case 'a':
        if (P.talent[AUTO] || P.mode == ARCADE)
            M.automatic = !M.automatic;
        else {
            U.tab = 3;
            U.branch = 0;
            cpr_note("点自动巡航解锁");
        }
        break;
    case 's':
        if (!M.quake) {
            cpr_shake(&D);
            U.quake_total = M.quake = 540 - 90 * P.talent[QUAKE];
            U.shake = 18;
        }
        break;
    case 'w':
        if (!M.cooldown) {
            cpr_reward(GUARD);
            M.cooldown = 1200;
        }
        break;
    case ' ':
        cpr_shoot();
        break;
    case 'x':
        M.multi = (M.multi + 1) % 4;
        break;
    }
}
static int owned(int id) {
    if (P.hero[id].star)
        return 1;
    cpr_note("请先招募勇者");
    return 0;
}
static void drawer_touch(int x, int y) {
    if (y < 384) {
        if (x > 412)
            toggle(U.tab);
        return;
    }
    int id = U.selected, cell = x / 80 + (y >= 443 ? 6 : 0), row = y >= 659;
    switch (U.tab) {
    case 1:
        if (y < 502)
            U.selected = cell;
        else if (y >= 600 && !row) {
            if (x < 160)
                cpr_recruit(id);
            else if (x < 320) {
                if (owned(id))
                    cpr_origin(id);
            } else if (owned(id))
                cpr_best(id);
        } else if (row) {
            int pos = x / 80;
            if (pos >= cpr_limit_party())
                cpr_note("天赋中研究扩编席位");
            else if (owned(id))
                cpr_swap(id, pos);
        }
        break;
    case 2:
        if (y < 502)
            U.item = U.page * 12 + cell;
        else if (y >= 600 && !row) {
            if (x < 96) {
                if (owned(id))
                    cpr_equip(id, U.item);
            } else
                cpr_forge(U.item, x / 96 - 1);
        } else if (row) {
            if (x < 96)
                U.page = (U.page + 3) % 4;
            else if (x < 192)
                U.page = (U.page + 1) % 4;
            else if (x < 336)
                P.recycle = (P.recycle + 1) % 5;
            else if (owned(id))
                cpr_best(id);
            U.item = U.page * 12 + U.item % 12;
        }
        break;
    case 3:
        if (y < 440)
            U.branch = x / 120;
        else if (y < 710)
            cpr_study(U.branch * 6 + (y - 440) / 90 * 2 + x / 240);
        break;
    case 4:
        if (y < 714)
            cpr_build((y - 384) / 110 * 2 + x / 240);
        break;
    case 5:
        if (y < 584) {
            int mode = (y - 384) / 50;
            cpr_mode(mode, mode == CHALLENGE ? U.target : U.position);
        } else if (y < 650)
            U.target = x / 120;
        else if (x < 120)
            U.position = cpr_limit(U.position - 1, 0, 24);
        else if (x >= 360)
            U.position = cpr_limit(U.position + 1, 0, cpr_limit(P.cleared, 0, 24));
        else
            cpr_mode(ADVENTURE, U.position);
        break;
    }
}
void cpr_game_touch(int event, int x, int y) {
    x = cpr_limit(x, 0, 479);
    y = cpr_limit(y, 0, 853);
    if (event == UP) {
        U.held = U.drag = 0;
        return;
    }
    if (event == MOVE) {
        if (U.drag)
            M.aim = cpr_limit(180 + (x - 240) * 10 / 9, 22, 338);
        return;
    }
    if (y < 35) {
        if (x >= 440)
            cpr_game_key('5');
        else if (x >= 402)
            cpr_game_key('p');
        else if (x >= 364)
            M.muted = !M.muted;
        return;
    }
    if (U.paused) {
        cpr_game_key('p');
        return;
    }
    if (y >= 789)
        toggle(1 + x / 96);
    else if (y >= 724 && x >= 96)
        cpr_game_key(" xasw"[x / 96]);
    else if (U.tab && y >= 334 && y < 724)
        drawer_touch(x, y);
    else if (y >= 248) {
        U.held = 1;
        U.drag = y < 724;
        if (U.drag)
            M.aim = cpr_limit(180 + (x - 240) * 10 / 9, 22, 338);
        cpr_shoot();
        U.repeat = 15;
    }
}

static void button(int x, int y, int w, int h, const char *s, Color edge, int on) {
    box(x + 2, y + 3, w - 4, h - 5, INK, INK);
    box(x + 3, y + 2, w - 6, h - 8, edge, on ? mix(edge, INK, 50) : NAVY);
    rect(x + 7, y + 5, w - 14, 2, on ? WHITE : mix(edge, NAVY, 175));
    center(x + w / 2, y + h / 2 - 9, s, on ? INK : WHITE);
}
static void cost(int x, int y, const char *s, int n, const char *unit) {
    int a = label(x, y, s, WHITE);
    a = number(a + 3, y, n, AMBER);
    label(a + 2, y, unit, MUTED);
}
static void heroes(void) {
    int id = U.selected;
    for (int i = 0; i < HEROES; i++) {
        int x = i % 6 * 80, y = 384 + i / 6 * 59;
        Color q = quality[rarity[i]];
        box(x + 3, y + 1, 74, 55, i == id ? WHITE : q, i == id ? mix(q, INK, 165) : NAVY);
        hero_sprite(x + 38, y + 19, i, 1);
        center(x + 40, y + 35, hero_names[i], P.hero[i].star ? WHITE : MUTED);
        int pos = cpr_in_team(i);
        if (pos >= 0)
            number(x + 8, y + 6, pos + 1, MINT);
    }
    Hero *h = P.hero + id;
    int a = label(14, 510, hero_names[id], quality[rarity[id]]);
    a = number(a + 6, 510, h->star, AMBER);
    label(a, 510, "星", AMBER);
    label(151, 510, skills[id], WHITE);
    cost(315, 510, "发薪", cpr_wage(id), "币");
    if (h->star) {
        label(14, 537, backgrounds[h->trait], ICE);
        label(95, 537, traits[h->trait], MINT);
        cost(254, 537, "生命", h->hp, "");
        number(label(369, 537, "盾", ICE), 537, h->shield, WHITE);
    } else
        label(14, 537, "招募后开启随机背景词条", MUTED);
    label(14, 569, "选择下方站位上阵或换位", MUTED);
    if (h->star < 5) {
        cost(230, 569, "花费", 100 * (1 + h->star), "金");
        cost(359, 569, "扭蛋", 1 + rarity[id], "枚");
    }
    button(0, 600, 160, 57,
           h->star == 5 ? "已满星"
           : h->star    ? "升星"
                        : "招募",
           AMBER, h->star < 5);
    button(160, 600, 160, 57, "重洗 3 宝石", ICE, 0);
    button(320, 600, 160, 57, "最优装备", MINT, 0);
    for (int i = 0; i < 6; i++) {
        int k = P.team[i], x = i * 80;
        button(x, 658, 80, 62, "", i < 3 ? PEACH : ICE, id == k);
        center(x + 40, 668, i < 3 ? "前排" : "后排", id == k ? INK : AMBER);
        center(x + 40, 690,
               i >= cpr_limit_party() ? "锁定"
               : k == HEROES          ? "空位"
                                      : hero_names[k],
               id == k ? INK : WHITE);
    }
}
static void equipment(void) {
    for (int i = 0; i < 12; i++) {
        int k = U.page * 12 + i, x = i % 6 * 80, y = 385 + i / 6 * 59;
        Gear *g = P.bag + k;
        Color q = g->grade ? quality[g->grade - 1] : STEEL;
        box(x + 3, y, 74, 54, k == U.item ? WHITE : q, k == U.item ? mix(q, INK, 165) : NAVY);
        if (g->grade) {
            center(x + 40, y + 8, slots[g->slot], WHITE);
            center(x + 40, y + 29, g->owner ? "穿戴中" : ranks[g->grade - 1], q);
        } else
            center(x + 40, y + 19, "-", STEEL);
    }
    Gear *g = P.bag + U.item;
    label(14, 510, "目标", MUTED);
    label(54, 510, hero_names[U.selected], MINT);
    cost(155, 510, "粉尘", P.dust, "");
    cost(350, 510, "页", U.page + 1, "/4");
    if (g->grade) {
        Color q = quality[g->grade - 1];
        label(14, 538, ranks[g->grade - 1], q);
        number(label(53, 538, "+", q), 538, g->level, q);
        const int main[] = {ATK, BARRIER, CRIT, VALUE};
        cost(103, 538, affixes[main[g->slot]], (2 * g->grade + g->level) * (5 + P.town[1]) / 5, "");
        for (int j = 0; j < 3; j++)
            if (g->affix[j])
                cost(199 + j * 89, 538, affixes[g->affix[j] - 1], g->grade, "");
        cost(14, 569, "强化 50 金", 5 + g->level, "粉尘");
        label(203, 569, "洗炼 2 宝石", ICE);
        if (g->owner)
            label(355, 569, hero_names[g->owner - 1], MINT);
    } else
        label(14, 548, "点选装备查看属性  同品质闲装三合一", MUTED);
    const char *act[] = {g->owner == U.selected + 1 ? "卸下" : "穿戴", "强化", "洗炼", "三合一",
                         "分解"};
    for (int i = 0; i < 5; i++)
        button(i * 96, 600, 96, 57, act[i], i == 4 ? PINK : AMBER, i == 0);
    button(0, 658, 96, 62, "上一页", ICE, 0);
    button(96, 658, 96, 62, "下一页", ICE, 0);
    button(192, 658, 144, 62, "", PINK, 0);
    center(264, 669, "自动分解", WHITE);
    center(264, 689, P.recycle ? ranks[P.recycle - 1] : "关闭",
           P.recycle ? quality[P.recycle - 1] : MUTED);
    button(336, 658, 144, 62, "最优装备", MINT, 0);
}
static void research(int town) {
    if (!town)
        for (int i = 0; i < 4; i++)
            button(i * 120, 384, 120, 54, branches[i], MINT, U.branch == i);
    for (int i = 0; i < 6; i++) {
        int n = town ? i : U.branch * 6 + i, lv = town ? P.town[i] : P.talent[n];
        int x = i % 2 * 240, y = town ? 384 + 110 * (i / 2) : 440 + 90 * (i / 2);
        int max = town ? 10 : n == AUTO ? 1 : 3;
        box(x + 5, y + 3, 230, town ? 102 : 83, lv == max ? AMBER : STEEL, NAVY);
        label(x + 17, y + 14, town ? towns[i] : talents[n], WHITE);
        cost(x + 155, y + 14, "Lv", lv, "");
        bar(x + 17, y + 38, 190, 7, lv, max, MINT);
        if (town)
            label(x + 17, y + 51, passives[i], ICE);
        int base = y + (town ? 76 : 55);
        if (lv == max)
            label(x + 17, base, "已满级", AMBER);
        else {
            cost(x + 17, base, "+", (lv + 1) * (town ? 250 : 150), "金");
            cost(x + 119, base, "", lv + town, "宝石");
        }
    }
}
static void modes_page(void) {
    const char *desc[] = {regions[U.position / 5], bosses[5 + U.target], "最高层",
                          "不限金币  街机加速"};
    for (int i = 0; i < 4; i++) {
        int y = 384 + i * 50;
        box(9, y, 462, 45, P.mode == i ? MINT : STEEL, P.mode == i ? 0x17505b : NAVY);
        label(26, y + 14, modes[i], WHITE);
        int x = label(152, y + 14, desc[i], ICE);
        if (i == TOWER)
            number(x + 8, y + 14, P.best, AMBER);
        label(403, y + 14, P.mode == i ? "重进" : "进入", AMBER);
    }
    for (int i = 0; i < 4; i++) {
        button(i * 120, 583, 120, 64, bosses[i + 5], (P.trophies & (1 << i)) ? AMBER : PINK,
               i == U.target);
    }
    button(0, 650, 120, 68, "上一关", ICE, 0);
    button(360, 650, 120, 68, "下一关", ICE, 0);
    button(120, 650, 240, 68, "", AMBER, 0);
    cost(142, 674, "出征", U.position + 1, "关");
    cost(254, 674, "通关", P.cleared, "/25");
}
static void tab_icon(int x, int y, int id, Color c) {
    if (id == 0) {
        rect(x - 8, y - 8, 16, 13, c);
        rect(x - 5, y + 4, 10, 4, c);
        rect(x - 5, y - 4, 10, 3, NAVY);
        rect(x - 1, y - 1, 3, 4, NAVY);
    } else if (id == 1) {
        line(x - 7, y + 7, x + 7, y - 7, 4, c);
        line(x - 7, y - 2, x + 2, y + 7, 3, c);
    } else if (id == 2) {
        line(x - 8, y + 5, x, y - 6, 2, c);
        line(x + 8, y + 5, x, y - 6, 2, c);
        oval(x, y - 6, 4, 4, c);
        oval(x - 8, y + 5, 3, 3, c);
        oval(x + 8, y + 5, 3, 3, c);
    } else if (id == 3) {
        rect(x - 9, y - 7, 5, 15, c);
        rect(x + 4, y - 7, 5, 15, c);
        rect(x - 4, y - 2, 8, 6, c);
        rect(x - 2, y - 9, 4, 9, c);
    } else {
        for (int i = 0; i < 4; i++)
            rect(x - 8 + i % 2 * 10, y - 8 + i / 2 * 10, 7, 7, c);
    }
}
void cpr_controls(void) {
    if (U.slide) {
        int y = 724 - U.slide;
        shade(y, U.slide);
        rect(0, y, 480, 47, NAVY);
        rect(0, y, 480, 3, MINT);
        if (U.tab) {
            label(18, y + 16, tabs[U.tab - 1], MINT);
            const char *help[] = {"勇者名册  /  选择角色再点站位", "勇者页选择目标  /  闲装三合一",
                                  "研究所  /  点击节点升级", "永久加成  /  点击建筑升级",
                                  "选择首领后点挑战  /  切换重置本波"};
            center(239, y + 16, help[U.tab - 1], MUTED);
            button(418, y + 3, 60, 44, "关闭", PINK, 0);
        }
        if (U.slide == 390)
            switch (U.tab) {
            case 1:
                heroes();
                break;
            case 2:
                equipment();
                break;
            case 3:
                research(0);
                break;
            case 4:
                research(1);
                break;
            case 5:
                modes_page();
                break;
            }
    }
    rect(0, 724, 480, 130, INK);
    unsigned hints = cpr_hints();
    const char *quick[] = {"投币", "倍率", "自动", "震台", "护栏"};
    const char *sub[] = {"长按连发",
                         M.multi == 0   ? "x1"
                         : M.multi == 1 ? "x3"
                         : M.multi == 2 ? "x5"
                                        : "x10",
                         M.automatic                          ? "开启"
                         : P.talent[AUTO] || P.mode == ARCADE ? "关闭"
                                                              : "研究解锁",
                         "防卡币", "防侧漏"};
    for (int i = 0; i < 5; i++) {
        int x = i * 96 + 48, cd = i == 3 ? M.quake : i == 4 ? M.cooldown : 0;
        Color color = i == 0 ? AMBER : i == 1 ? PEACH : i == 2 ? MINT : i == 3 ? LILAC : ICE;
        int on = !i || (i == 2 && M.automatic) || (i == 4 && D.rail);
        button(i * 96, 725, 96, 64, "", cd && !on ? STEEL : color, on);
        center(x, 735, quick[i], on ? INK : WHITE);
        if (cd) {
            int sec = (cd + 59) / 60;
            label(number(x - (sec > 9 ? 13 : 9), 754, sec, on ? INK : AMBER), 754, "s",
                  on ? INK : AMBER);
        } else
            center(x, 757, sub[i], on ? INK : color);
        if (i >= 3) {
            int duration =
                i == 3 ? (U.quake_total ? U.quake_total : 540 - 90 * P.talent[QUAKE]) : 1200;
            bar(x - 35, 775, 70, 5, duration - cd, duration, color);
            if (i == 4 && D.rail)
                bar(x - 35, 770, 70, 5, D.rail,
                    U.rail_total ? U.rail_total : 480 + 120 * P.talent[RAIL], MINT);
        }
        if (U.tab == i + 1) {
            rect(x - 46, 790, 92, 62, NAVY);
            rect(x - 44, 790, 88, 3, MINT);
        }
        if (i)
            rect(i * 96, 802, 1, 38, STEEL);
        if ((hints & (1u << i)) || (i == 1 && U.new_gear)) {
            int a = x + 29, b = 804;
            Color c = i == 1 && U.new_gear ? 0xff3954 : 0xffb71b;
            oval(a, b, 8, 8, mix(c, INK, G.frame % 60 < 30 ? 145 : 205));
            oval(a, b, 6, 6, WHITE);
            oval(a, b, 5, 5, c);
            rect(a - 2, b - 3, 3, 2, WHITE);
        }
        tab_icon(x, 808, i, color);
        center(x, 826, tabs[i], U.tab == i + 1 ? MINT : WHITE);
    }
    if (U.banner && U.notice && !U.shock) {
        int y = U.tab ? 294 : 654;
        box(85, y, 310, 34, AMBER, INK);
        center(240, y + 9, U.notice, AMBER);
    }
    if (U.paused) {
        shade(35, 819);
        big(240, 375, "已暂停", AMBER);
        center(240, 435, "点击继续", WHITE);
    }
}
