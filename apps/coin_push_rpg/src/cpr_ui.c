#include "cpr_draw.h"
static const char *const tabs[] = {"勇者", "装备", "天赋", "城镇", "模式"};
static const char *const slots[] = {"武器", "防具", "戒指", "圣物"};
static const char *const ranks[] = {"精良", "稀有", "史诗", "神话", "传说"};
static const char *const modes[] = {"冒险远征", "首领挑战", "无尽星塔", "纯推币"};
static const char *const branches[] = {"机台工坊", "远征编队", "战斗专精", "大奖爆发"};

static void toggle(int tab) {
    U.tab = U.tab == tab ? 0 : tab;
    U.held = U.drag = 0;
    if (U.tab == 2)
        U.new_gear = 0;
    U.target = P.challenge;
    U.position = P.stage;
}
void cpr_game_key(int key) {
    if (key == 'p') {
        U.paused = !U.paused;
        U.held = U.drag = 0;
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
        M.automatic = !M.automatic;
        break;
    case 'b':
        M.swing = !M.swing;
        break;
    case 'f':
        M.fast = !M.fast;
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
    case 'v':
    case 'V':
        if (P.mode == ARCADE)
            M.camera ^= 1;
        break;
    case 'x':
        if (P.mode != ARCADE)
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
enum { LEFT = 151, WIDTH = 552, TOP = 99 };
static void panel_touch(int x, int y) {
    if (x < 136 || x >= 718 || y < 55 || y >= 423 || (x >= 650 && y < TOP)) {
        toggle(U.tab);
        return;
    }
    x -= LEFT;
    if (x < 0 || x >= WIDTH || y < TOP || y >= 403)
        return;
    int id = U.selected, cell = (y - TOP) / 61 * 6 + x / 92;
    switch (U.tab) {
    case 1:
        if (y < 221)
            U.selected = cell;
        else if (y >= 288 && y < 338) {
            if (x < 184)
                cpr_recruit(id);
            else if (owned(id)) {
                if (x < 368)
                    cpr_origin(id);
                else
                    cpr_best(id);
            }
        } else if (y >= 351) {
            if (x / 92 >= cpr_limit_party())
                cpr_note("天赋中研究扩编席位");
            else if (owned(id))
                cpr_swap(id, x / 92);
        }
        break;
    case 2:
        if (y < 221)
            U.item = U.page * 12 + cell;
        else if (y >= 288 && y < 338) {
            int k = x / 110;
            if (!k) {
                if (owned(id))
                    cpr_equip(id, U.item);
            } else if (k < 5)
                cpr_forge(U.item, k - 1);
        } else if (y >= 351) {
            switch (x / 138) {
            case 0:
                U.page = (U.page + 3) % 4;
                break;
            case 1:
                U.page = (U.page + 1) % 4;
                break;
            case 2:
                P.recycle = (P.recycle + 1) % 5;
                break;
            case 3:
                if (owned(id))
                    cpr_best(id);
                break;
            }
            U.item = U.page * 12 + U.item % 12;
        }
        break;
    case 3:
        if (y < 151)
            U.branch = x / 138;
        else if (y < 397)
            cpr_study(U.branch * 6 + (y - 151) / 82 * 2 + x / 276);
        break;
    case 4:
        if (y < 399)
            cpr_build((y - TOP) / 100 * 2 + x / 276);
        break;
    case 5:
        if (y < 207) {
            int mode = (y - TOP) / 54 * 2 + x / 276;
            cpr_mode(mode, mode == CHALLENGE ? U.target : U.position);
        } else if (y >= 239 && y < 289)
            U.target = x / 138;
        else if (y >= 329 && y < 391) {
            if (x < 138)
                U.position = cpr_limit(U.position - 1, 0, 24);
            else if (x >= 414)
                U.position = cpr_limit(U.position + 1, 0, cpr_limit(P.cleared, 0, 24));
            else
                cpr_mode(ADVENTURE, U.position);
        }
    }
}
// Shared coordinates for rendering and hit testing. The upper part of
// the backboard stays playable between the two floating control groups.
enum {
    AUTO_X = 552,
    ARM_X = 631,
    FAST_X = 710,
    MENU_X = 762,
    PAUSE_X = 816,
    TAB_X = 192,
    TAB_W = 88,
    CAM_X = 768,
    CAM_Y = 43
};
static int badge_hit(int x, int y, int cx, int cy) {
    int dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= 27 * 27;
}
int cpr_drop_zone(int x, int y) {
    if (U.paused || U.tab || (unsigned)x >= CPR_W || (unsigned)y >= CPR_H)
        return 0;
    if (P.mode != ARCADE && badge_hit(x, y, 164, 451))
        return 1;
    if (y < 40 && (x < 279 || x >= AUTO_X))
        return 0;
    if (P.mode != ARCADE && y >= 398 && x >= 349 && x < 471)
        return 0;
    if (P.mode == ARCADE) {
        if ((x >= CAM_X && y < 100) || (x < 158 && y < 280))
            return 0;
        if (badge_hit(x, y, 801, 422))
            return 0;
        int half = 171 + M.view * 3 + y * (66 + M.view) / 480;
        return x >= 427 - half && x < 427 + half;
    }
    int half = 145 + y * 54 / 406;
    return y < 406 && x >= 427 - half && x < 427 + half;
}
void cpr_game_touch(int event, int x, int y) {
    if (event == UP) {
        U.held = U.drag = 0;
        return;
    }
    if (event == MOVE) {
        if (U.drag)
            M.aim = cpr_limit(180 + (x - 427) * 8 / 7, 25, 335);
        return;
    }
    if ((unsigned)x >= CPR_W || (unsigned)y >= CPR_H)
        return;
    if (U.paused) {
        cpr_game_key('p');
        return;
    }
    if (U.tab) {
        if (y < 50 && x >= TAB_X && x < TAB_X + 5 * TAB_W)
            toggle(1 + (x - TAB_X) / TAB_W);
        else if (y < 50 && x >= 638 && x < 734)
            M.muted = !M.muted;
        else
            panel_touch(x, y);
        return;
    }
    if (y < 40 && x >= AUTO_X) {
        if (x < MENU_X)
            cpr_game_key(x < ARM_X ? 'a' : x < FAST_X ? 'b' : 'f');
        else if (x < PAUSE_X)
            toggle(P.mode == ARCADE ? 5 : 1);
        else
            cpr_game_key('p');
    } else if (cpr_drop_zone(x, y)) {
        U.held = 1;
        U.drag = P.mode == ARCADE || y < 406;
        if (U.drag && !M.swing)
            M.aim = cpr_limit(180 + (x - 427) * 8 / 7, 25, 335);
        cpr_shoot();
    } else if (P.mode == ARCADE) {
        if (x >= CAM_X && y >= CAM_Y - 3 && y < 100)
            cpr_game_key('v');
        else if (badge_hit(x, y, 801, 422))
            cpr_game_key('w');
    } else if (x < 137 && y >= PARTY_Y && y < PARTY_Y + PARTY * CARD_H) {
        int id = P.team[(y - PARTY_Y) / CARD_H];
        if (id < HEROES)
            U.selected = id;
        toggle(1);
    } else if (badge_hit(x, y, 218, 451))
        cpr_game_key('x');
    else if (badge_hit(x, y, 630, 451))
        cpr_game_key('s');
    else if (badge_hit(x, y, 687, 451))
        cpr_game_key('w');
    else if (y >= 412 && y < 477 && x >= 733) {
        if (x < 792) {
            if (P.tickets > 0) {
                P.tickets--;
                cpr_drop(1 + cpr_roll(5));
                U.sound |= S_PRIZE;
            } else
                cpr_note("扭蛋币不足");
        } else
            toggle(2);
    }
}
static void button(int x, int y, int w, int h, const char *s, Color edge, int on) {
    Color c = on ? edge : mix(edge, 0x91472a, 120);
    plate(x + 2, y + 2, w - 4, h - 6, h < 44 ? 10 : 8, c, on ? edge : 0x643b34);
    center(x + w / 2, y + h / 2 - 8, s, on ? INK : WHITE);
}
static void cost(int x, int y, const char *what, int n, const char *unit) {
    x = label(x, y, what, MUTED);
    label(number(x + 4, y, n, AMBER) + 4, y, unit, WHITE);
}
static void roster(void) {
    int id = U.selected;
    for (int i = 0; i < HEROES; i++) {
        int x = LEFT + i % 6 * 92, y = TOP + i / 6 * 61;
        Color c = quality[rarity[i]];
        plate(x + 2, y + 2, 88, 54, 7, i == id ? WHITE : mix(c, INK, 87),
              i == id ? mix(c, INK, 176) : 0x382335);
        portrait(x + 46, y + 20, i);
        center(x + 46, y + 37, hero_names[i], P.hero[i].star ? WHITE : MUTED);
        int pos = cpr_in_team(i);
        if (pos >= 0)
            number(x + 9, y + 8, pos + 1, MINT);
    }
    Hero *h = P.hero + id;
    label(159, 231, ranks[rarity[id]], quality[rarity[id]]);
    cost(209, 231, hero_names[id], h->star, "星");
    label(330, 231, skills[id], WHITE);
    cost(454, 231, "发薪", cpr_wage(id), "币");
    if (h->star) {
        label(159, 258, backgrounds[h->trait], ICE);
        label(235, 258, traits[h->trait], WHITE);
    }
    if (h->star < 5) {
        cost(360, 258, "招募或升星", 100 * (h->star + 1), "金币");
        cost(539, 258, "+", rarity[id] + 1, "扭蛋币");
    }
    button(LEFT, 288, 184, 50, h->star ? "升星" : "招募", AMBER, 1);
    button(LEFT + 184, 288, 184, 50, "重洗背景 3 宝石", ICE, 0);
    button(LEFT + 368, 288, 184, 50, "一键穿戴", MINT, 0);
    for (int i = 0; i < PARTY; i++) {
        int k = P.team[i];
        button(LEFT + i * 92, 351, 92, 52,
               k != HEROES             ? hero_names[k]
               : i < cpr_limit_party() ? "空席"
                                       : "未解锁",
               MINT, k == id);
    }
}
static void workshop(void) {
    Gear *g = P.bag + U.item;
    for (int i = 0; i < 12; i++) {
        int k = U.page * 12 + i, x = LEFT + 92 * (i % 6), y = TOP + 61 * (i / 6);
        Gear *a = P.bag + k;
        Color c = a->grade ? quality[a->grade - 1] : STEEL;
        plate(x + 2, y + 2, 88, 54, 7, k == U.item ? WHITE : c,
              k == U.item ? mix(c, INK, 169) : 0x382335);
        if (!a->grade) {
            center(x + 46, y + 22, "-", STEEL);
            continue;
        }
        emblem(x + 19, y + 20, 4 + a->slot);
        label(x + 39, y + 11, slots[a->slot], c);
        if (a->owner)
            center(x + 46, y + 35, hero_names[a->owner - 1], MINT);
        else
            cost(x + 9, y + 35, ranks[a->grade - 1], a->level, "级");
    }
    label(159, 231, "穿戴目标", MUTED);
    label(235, 231, hero_names[U.selected], ICE);
    if (g->grade) {
        cost(339, 231, "强化", 5 + g->level, "星尘 + 50 金币");
        label(159, 258, ranks[g->grade - 1], quality[g->grade - 1]);
        label(201, 258, slots[g->slot], WHITE);
        for (int i = 0; i < 3; i++)
            if (g->affix[i])
                cost(283 + i * 114, 258, affixes[g->affix[i] - 1], g->grade, "");
    }
    cost(597, 231, "页", U.page + 1, "/4");
    const char *ops[] = {g->owner == U.selected + 1 ? "卸下" : "穿戴", "强化", "洗炼 2 钻",
                         "三合一", "分解"};
    for (int i = 0; i < 5; i++)
        button(LEFT + i * 110, 288, 110, 50, ops[i], i == 4 ? PINK : AMBER, !i);
    button(LEFT, 351, 138, 52, "上一页", ICE, 0);
    button(LEFT + 138, 351, 138, 52, "下一页", ICE, 0);
    button(LEFT + 276, 351, 138, 52, "", PINK, 0);
    center(496, 359, "自动分解", WHITE);
    center(496, 379, P.recycle ? ranks[P.recycle - 1] : "关", AMBER);
    button(LEFT + 414, 351, 138, 52, "一键穿戴", MINT, 0);
}
static void study(int town) {
    if (!town)
        for (int i = 0; i < 4; i++)
            button(LEFT + i * 138, TOP, 138, 52, branches[i], ICE, i == U.branch);
    for (int i = 0; i < 6; i++) {
        int k = town ? i : 6 * U.branch + i, lv = town ? P.town[k] : P.talent[k];
        int h = town ? 100 : 82, x = LEFT + i % 2 * 276, y = (town ? TOP : 151) + i / 2 * h;
        int limit = town ? 10 : k == AUTO ? 1 : 3;
        plate(x + 4, y + 4, 268, h - 10, 9, lv ? MINT : 0xbf7941, 0x402433);
        emblem(x + 27, y + 25, town ? 6 : i);
        label(x + 55, y + 16, town ? towns[k] : talents[k], WHITE);
        cost(x + 167, y + 16, "LV", lv, "");
        for (int j = 0; j < limit; j++)
            rect(x + 55 + j * 15, y + 36, 12, 4, j < lv ? MINT : STEEL);
        if (town)
            label(x + 55, y + 46, passives[k], ICE);
        if (lv < limit) {
            cost(x + 29, y + h - 30, "升级", (town ? 250 : 150) * (1 + lv), "金币");
            cost(x + 163, y + h - 30, "+", town + lv, "宝石");
        } else
            center(x + 138, y + h - 30, "已满级", AMBER);
    }
}
static void select_mode(void) {
    for (int i = 0; i < 4; i++)
        button(LEFT + i % 2 * 276, TOP + i / 2 * 54, 276, 54, modes[i], MINT, P.mode == i);
    center(427, 215, "选择首领后点击首领挑战", MUTED);
    for (int i = 0; i < 4; i++)
        button(LEFT + 138 * i, 239, 138, 50, bosses[i + 5], P.trophies & (1 << i) ? AMBER : PINK,
               U.target == i);
    cost(160, 301, "通关", P.cleared, "/25");
    cost(346, 301, "星塔纪录", P.best, "层");
    button(LEFT, 329, 138, 62, "上一关", ICE, 0);
    button(LEFT + 138, 329, 276, 62, "", AMBER, 0);
    label(320, 352, regions[U.position / 5], MINT);
    cost(404, 352, "出征", U.position + 1, "关");
    button(LEFT + 414, 329, 138, 62, "下一关", ICE, 0);
}
static void top_controls(void) {
    button(AUTO_X, 2, ARM_X - AUTO_X, 35, "自动投币", 0x53e7c4, M.automatic);
    button(ARM_X, 2, FAST_X - ARM_X, 35, "自动摆臂", 0x79c8ff, M.swing);
    button(FAST_X, 2, MENU_X - FAST_X, 35, "2x>>", AMBER, M.fast);
    button(MENU_X, 2, PAUSE_X - MENU_X, 35, P.mode == ARCADE ? "模式" : "养成", AMBER, 0);
    button(PAUSE_X, 2, 36, 35, "II", PINK, 0);
    if (P.mode != ARCADE && (U.new_gear || cpr_hints()))
        oval(PAUSE_X - 6, 8, 4, 4, U.new_gear ? PINK : AMBER);
}
static void badge(int x, int y, const char *name, Color c, int on) {
    oval(x, y + 3, 24, 24, 0x25192c);
    oval(x, y, 24, 24, mix(c, INK, 73));
    oval(x, y - 2, 23, 22, mix(c, WHITE, 95));
    oval(x, y, 21, 21, on ? c : mix(c, 0x1b1329, 155));
    oval(x, y + 3, 20, 17, on ? mix(c, WHITE, 57) : mix(c, 0x23182e, 185));
    if (name)
        center(x, y - 9, name, on ? INK : WHITE);
}
static void bottom_controls(void) {
    int arcade = P.mode == ARCADE, x = arcade ? 801 : 687, y = arcade ? 422 : 451;
    badge(x, y, "护栏", ICE, D.rail);
    bar(x - 16, y + 11, 33, 5, 1200 - M.cooldown, 1200, ICE);
    if (D.rail)
        bar(x - 16, y - 15, 33, 5, D.rail, U.rail_total ? U.rail_total : 480 + 120 * P.talent[RAIL],
            MINT);
    if (arcade)
        return;
    badge(164, 451, "投币", AMBER, 1);
    badge(218, 451, NULL, AMBER, 0);
    int v = multipliers[M.multi];
    number(label(v < 10 ? 209 : 205, 443, "x", WHITE), 443, v, AMBER);
    badge(630, 451, "震台", LILAC, U.shake);
    int total = 540 - 90 * P.talent[QUAKE];
    bar(614, 462, 33, 5, total - M.quake, total, LILAC);
}
void cpr_controls(void) {
    if (!U.tab) {
        if (cpr_paint & HUD_TOP)
            top_controls();
        if (cpr_paint & (P.mode == ARCADE ? HUD_BAG : HUD_BOTTOM))
            bottom_controls();
    }
    if (U.tab) {
        shade(0, CPR_H);
        unsigned hints = cpr_hints();
        for (int i = 0; i < 5; i++) {
            int x = TAB_X + i * TAB_W;
            button(x, 6, TAB_W, 40, tabs[i], AMBER, U.tab == i + 1);
            if ((hints & (1u << i)) || (i == 1 && U.new_gear))
                oval(x + TAB_W - 9, 13, 4, 4, i == 1 && U.new_gear ? PINK : AMBER);
        }
        button(638, 6, 96, 40, M.muted ? "声音 关" : "声音 开", ICE, !M.muted);
        plate(132, 52, 590, 374, 19, 0x6e372b, 0xa45931);
        plate(136, 55, 582, 366, 16, 0xffc26a, 0x542e26);
        for (int k = 0; k < 36; k++) {
            int y = 66 + k * 10;
            line(148 + (k * 37) % 118, y, 623 + k % 7 * 11, y - 3, 1, 0x6c3c29);
        }
        for (int i = 0; i < 4; i++)
            stud(i & 1 ? 707 : 146, i < 2 ? 68 : 407);
        label(159, 69, tabs[U.tab - 1], AMBER);
        const char *help[] = {"选择角色再点击下方站位", "同品质闲装三合一",
                              "研究所  /  点击节点升级", "点击建筑升级", "选择出征目标"};
        if (!U.banner || !U.notice || U.shock)
            center(427, 69, help[U.tab - 1], WHITE);
        plate(157, 432, 539, 36, 12, 0xb07a3e, 0x43202b);
        cost(172, 442, "金币", P.gold, "");
        cost(308, 442, "宝石", P.gems, "");
        cost(435, 442, "星尘", P.dust, "");
        cost(555, 442, "扭蛋币", P.tickets, "");
        button(650, 59, 60, 36, "关闭", PINK, 0);
        switch (U.tab) {
        case 1:
            roster();
            break;
        case 2:
            workshop();
            break;
        case 3:
            study(0);
            break;
        case 4:
            study(1);
            break;
        case 5:
            select_mode();
            break;
        }
    }
    if (U.banner && U.notice && !U.shock && (U.tab || U.notice != prizes[WHEEL])) {
        int y = U.tab ? 64 : P.mode == ARCADE ? 303 : 370;
        int x = U.tab ? 427 : P.mode == ARCADE ? 83 : 734;
        int width = P.mode == ARCADE && !U.tab ? 146 : 226;
        plate(x - width / 2, y, width, 25, 8, 0xc48341, 0x472437);
        center(x, y + 4, U.notice, AMBER);
    }
    if (U.paused) {
        shade(0, 480);
        big(427, 196, "已暂停", AMBER);
        center(427, 253, "点击继续", WHITE);
    }
}
