/*
 * 地下迷宮 ─ 1行入力で遊ぶローグ風ダンジョン探索
 *
 * 操作 (1行にまとめて入力して Enter):
 *   w a s d … 上 左 下 右 へ1歩 (例: "ddd" で右へ3歩、"5d" でも同じ)
 *   r       … その場で休む (少し回復)
 *   >       … 階段 ( > ) の上で下の階へ
 *   m       … 地図を再表示      h … ヘルプ      q … やめる
 *   敵のいる方向へ進むと攻撃します。何か起きると連続移動は止まります。
 *
 * 目的: 地下5階の「竜」を倒すこと。金貨 $ を集めるとスコアが増えます。
 *
 * ビルド (端末上): mkexe -t splibic -o app_fd246083 main.c
 * 確認用 (Linux):  gcc -std=c99 -Wall -O2 main.c -lm -lpthread
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 40
#define H 15
#define MAXMON 24
#define MAXITEM 16
#define LAST_FLOOR 5
#define VIEW 6

/* ------------------------------------------------------------ 乱数 */
static unsigned long long rng_state = 88172645463325252ULL;
static unsigned int rnd32(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (unsigned int)(rng_state >> 16);
}
static int rnd(int n) { return n <= 0 ? 0 : (int)(rnd32() % (unsigned int)n); }
static int rrange(int a, int b) { return a + rnd(b - a + 1); }

/* ------------------------------------------------------------ データ */
typedef struct { const char *name; int ch, hp, atk, def, xp, minfloor; } MonType;
static const MonType montypes[] = {
    {"ネズミ",     'r',  4, 2, 0,  2, 1},
    {"コウモリ",   'b',  5, 3, 0,  3, 1},
    {"ゴブリン",   'g',  9, 4, 1,  6, 1},
    {"オオカミ",   'w', 12, 5, 1,  9, 2},
    {"ガイコツ兵", 'z', 16, 6, 2, 14, 3},
    {"オーガ",     'O', 26, 8, 3, 25, 4},
};
#define NMONTYPES ((int)(sizeof(montypes) / sizeof(montypes[0])))
static const MonType dragon = {"竜", 'D', 60, 11, 4, 100, LAST_FLOOR};

typedef struct { int x, y, hp, alive; const MonType *t; int awake; } Mon;
enum { IT_POTION = 1, IT_SWORD, IT_ARMOR, IT_GOLD };
typedef struct { int x, y, kind, value, alive; } Item;

static char map[H][W + 1];
static unsigned char seen[H][W];
static Mon mons[MAXMON];
static int nmons;
static Item items[MAXITEM];
static int nitems;
static int stairs_x, stairs_y;

static struct {
    int x, y, hp, maxhp, atk, def, lv, xp, next, gold, floor, turns, kills;
} pl;

static char msgbuf[2048];
static int interrupted; /* 何か起きたら連続移動を止める */
static int game_over, won, quit;

static void msg(const char *fmt, const char *a, int n) {
    char line[256];
    if (a) snprintf(line, sizeof line, fmt, a, n);
    else snprintf(line, sizeof line, fmt, n);
    if (strlen(msgbuf) + strlen(line) + 2 < sizeof msgbuf) {
        strcat(msgbuf, line);
        strcat(msgbuf, "\n");
    }
    interrupted = 1;
}

/* ------------------------------------------------------------ 迷宮生成 */
typedef struct { int x, y, w, h; } Room;

static void carve_h(int x1, int x2, int y) {
    int x, a = x1 < x2 ? x1 : x2, b = x1 < x2 ? x2 : x1;
    for (x = a; x <= b; x++) map[y][x] = '.';
}
static void carve_v(int y1, int y2, int x) {
    int y, a = y1 < y2 ? y1 : y2, b = y1 < y2 ? y2 : y1;
    for (y = a; y <= b; y++) map[y][x] = '.';
}

static int free_cell(int x, int y) {
    int i;
    if (map[y][x] != '.') return 0;
    if (x == pl.x && y == pl.y) return 0;
    if (x == stairs_x && y == stairs_y) return 0;
    for (i = 0; i < nmons; i++) if (mons[i].alive && mons[i].x == x && mons[i].y == y) return 0;
    for (i = 0; i < nitems; i++) if (items[i].alive && items[i].x == x && items[i].y == y) return 0;
    return 1;
}

static void random_spot(const Room *rooms, int nrooms, int skip_first, int *ox, int *oy) {
    int tries;
    for (tries = 0; tries < 500; tries++) {
        const Room *r = &rooms[skip_first && nrooms > 1 ? 1 + rnd(nrooms - 1) : rnd(nrooms)];
        int x = rrange(r->x, r->x + r->w - 1), y = rrange(r->y, r->y + r->h - 1);
        if (free_cell(x, y)) { *ox = x; *oy = y; return; }
    }
    *ox = rooms[0].x; *oy = rooms[0].y;
}

static void add_mon(const MonType *t, const Room *rooms, int nrooms) {
    Mon *m;
    if (nmons >= MAXMON) return;
    m = &mons[nmons++];
    random_spot(rooms, nrooms, 1, &m->x, &m->y);
    m->t = t;
    m->hp = t->hp + (pl.floor - t->minfloor) * 2;
    m->alive = 1;
    m->awake = 0;
}

static void add_item(int kind, int value, const Room *rooms, int nrooms) {
    Item *it;
    if (nitems >= MAXITEM) return;
    it = &items[nitems++];
    random_spot(rooms, nrooms, 0, &it->x, &it->y);
    it->kind = kind;
    it->value = value;
    it->alive = 1;
}

static void make_floor(void) {
    Room rooms[9];
    int nrooms = 0, tries, i, y, x;

    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) { map[y][x] = '#'; seen[y][x] = 0; }
        map[y][W] = '\0';
    }
    for (tries = 0; tries < 200 && nrooms < 9; tries++) {
        Room r;
        int ok = 1, j;
        r.w = rrange(4, 9); r.h = rrange(3, 5);
        r.x = rrange(1, W - r.w - 2); r.y = rrange(1, H - r.h - 2);
        for (j = 0; j < nrooms; j++) {
            if (r.x <= rooms[j].x + rooms[j].w + 1 && rooms[j].x <= r.x + r.w + 1 &&
                r.y <= rooms[j].y + rooms[j].h + 1 && rooms[j].y <= r.y + r.h + 1) { ok = 0; break; }
        }
        if (!ok) continue;
        for (y = r.y; y < r.y + r.h; y++)
            for (x = r.x; x < r.x + r.w; x++) map[y][x] = '.';
        if (nrooms > 0) { /* 1つ前の部屋と L 字の通路でつなぐ */
            int ax = rooms[nrooms - 1].x + rooms[nrooms - 1].w / 2, ay = rooms[nrooms - 1].y + rooms[nrooms - 1].h / 2;
            int bx = r.x + r.w / 2, by = r.y + r.h / 2;
            if (rnd(2)) { carve_h(ax, bx, ay); carve_v(ay, by, bx); }
            else { carve_v(ay, by, ax); carve_h(ax, bx, by); }
        }
        rooms[nrooms++] = r;
    }

    nmons = 0; nitems = 0;
    pl.x = rooms[0].x + rooms[0].w / 2;
    pl.y = rooms[0].y + rooms[0].h / 2;
    stairs_x = stairs_y = -1;
    if (pl.floor < LAST_FLOOR) {
        const Room *r = &rooms[nrooms - 1];
        stairs_x = r->x + r->w / 2;
        stairs_y = r->y + r->h / 2;
    }

    {
        int count = 3 + pl.floor * 2;
        for (i = 0; i < count; i++) {
            const MonType *t;
            int k, tries2 = 0;
            do { k = rnd(NMONTYPES); tries2++; }
            while ((montypes[k].minfloor > pl.floor || montypes[k].minfloor < pl.floor - 2) && tries2 < 50);
            t = &montypes[k];
            add_mon(t, rooms, nrooms);
        }
        if (pl.floor == LAST_FLOOR) add_mon(&dragon, rooms, nrooms);
    }
    add_item(IT_POTION, 0, rooms, nrooms);
    if (rnd(2)) add_item(IT_POTION, 0, rooms, nrooms);
    if (rnd(3) == 0 || pl.floor == 2) add_item(IT_SWORD, 0, rooms, nrooms);
    if (rnd(3) == 0 || pl.floor == 3) add_item(IT_ARMOR, 0, rooms, nrooms);
    for (i = 0; i < 3 + rnd(3); i++) add_item(IT_GOLD, rrange(5, 15) * pl.floor, rooms, nrooms);
}

/* ------------------------------------------------------------ 表示 */
static int dist2(int x1, int y1, int x2, int y2) { return (x1 - x2) * (x1 - x2) + (y1 - y2) * (y1 - y2); }

static void update_seen(void) {
    int y, x;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            if (dist2(x, y, pl.x, pl.y) <= VIEW * VIEW) seen[y][x] = 1;
}

static int item_char(int kind) {
    switch (kind) {
    case IT_POTION: return '!';
    case IT_SWORD:  return '/';
    case IT_ARMOR:  return '[';
    default:        return '$';
    }
}

static void draw(void) {
    int y, x, i;
    char row[W + 1];
    printf("\n=== 地下%d階 ===  HP %d/%d  Lv%d  攻%d 守%d  金貨%d  経験 %d/%d\n",
           pl.floor, pl.hp, pl.maxhp, pl.lv, pl.atk, pl.def, pl.gold, pl.xp, pl.next);
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            int near = dist2(x, y, pl.x, pl.y) <= VIEW * VIEW;
            char c = seen[y][x] ? map[y][x] : ' ';
            if (seen[y][x] && x == stairs_x && y == stairs_y) c = '>';
            if (near) {
                for (i = 0; i < nitems; i++)
                    if (items[i].alive && items[i].x == x && items[i].y == y) c = (char)item_char(items[i].kind);
                for (i = 0; i < nmons; i++)
                    if (mons[i].alive && mons[i].x == x && mons[i].y == y) c = (char)mons[i].t->ch;
            }
            if (x == pl.x && y == pl.y) c = '@';
            row[x] = c;
        }
        row[W] = '\0';
        printf("%s\n", row);
    }
    if (msgbuf[0]) { printf("%s", msgbuf); msgbuf[0] = '\0'; }
}

static void help(void) {
    printf("\n【操作】 1行にまとめて入力して Enter\n"
           "  w a s d : 上 左 下 右   (\"ddd\" や \"5d\" で続けて移動)\n"
           "  r : 休む   > : 階段を下りる   m : 地図   h : ヘルプ   q : やめる\n"
           "【記号】 @ あなた  > 階段  ! 薬  / 剣  [ 鎧  $ 金貨\n"
           "        r ネズミ  b コウモリ  g ゴブリン  w オオカミ  z ガイコツ兵  O オーガ  D 竜\n"
           "  敵の方へ進むと攻撃。地下%d階の竜を倒せば勝ちです。\n", LAST_FLOOR);
}

/* ------------------------------------------------------------ 戦闘 */
static int mon_at(int x, int y) {
    int i;
    for (i = 0; i < nmons; i++) if (mons[i].alive && mons[i].x == x && mons[i].y == y) return i;
    return -1;
}

static void gain_xp(int n) {
    pl.xp += n;
    while (pl.xp >= pl.next) {
        pl.xp -= pl.next;
        pl.lv++;
        pl.next = pl.next * 3 / 2 + 5;
        pl.maxhp += 6;
        pl.hp = pl.maxhp;
        pl.atk += 1;
        if (pl.lv % 2 == 0) pl.def += 1;
        msg("レベルが %d に上がった！ (HP全回復)", NULL, pl.lv);
    }
}

static void attack_mon(int i) {
    Mon *m = &mons[i];
    int dmg = pl.atk + rnd(3) - m->t->def;
    if (dmg < 1) dmg = 1;
    if (rnd(10) == 0) { msg("%sに攻撃… 外れた。%.0d", m->t->name, 0); return; }
    m->hp -= dmg;
    m->awake = 1;
    if (m->hp <= 0) {
        m->alive = 0;
        pl.kills++;
        msg("%sを倒した！ (経験+%d)", m->t->name, m->t->xp);
        gain_xp(m->t->xp);
        if (m->t == &dragon) { won = 1; game_over = 1; }
    } else {
        msg("%sに %d のダメージ", m->t->name, dmg);
    }
}

static void mon_attack(Mon *m) {
    int dmg = m->t->atk + rnd(3) - pl.def;
    if (dmg < 1) dmg = 1;
    if (rnd(8) == 0) { msg("%sの攻撃をかわした。%.0d", m->t->name, 0); return; }
    pl.hp -= dmg;
    msg("%sの攻撃！ %d のダメージ", m->t->name, dmg);
    if (pl.hp <= 0) { pl.hp = 0; game_over = 1; }
}

static void monsters_act(void) {
    int i;
    for (i = 0; i < nmons && !game_over; i++) {
        Mon *m = &mons[i];
        int dx, dy, nx, ny, d;
        if (!m->alive) continue;
        d = dist2(m->x, m->y, pl.x, pl.y);
        if (d <= VIEW * VIEW) {
            if (!m->awake) { m->awake = 1; msg("%sがこちらに気づいた！%.0d", m->t->name, 0); }
        }
        if (abs(m->x - pl.x) + abs(m->y - pl.y) == 1) { mon_attack(m); continue; }
        if (m->awake) { /* プレイヤーへ近づく (縦横のうち遠い方から) */
            dx = (pl.x > m->x) - (pl.x < m->x);
            dy = (pl.y > m->y) - (pl.y < m->y);
            if (abs(pl.x - m->x) >= abs(pl.y - m->y)) {
                if (dx && free_cell(m->x + dx, m->y)) { m->x += dx; continue; }
                if (dy && free_cell(m->x, m->y + dy)) { m->y += dy; continue; }
            } else {
                if (dy && free_cell(m->x, m->y + dy)) { m->y += dy; continue; }
                if (dx && free_cell(m->x + dx, m->y)) { m->x += dx; continue; }
            }
        } else if (rnd(3) == 0) { /* うろうろ */
            static const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            int k = rnd(4);
            nx = m->x + dirs[k][0]; ny = m->y + dirs[k][1];
            if (free_cell(nx, ny)) { m->x = nx; m->y = ny; }
        }
    }
}

/* ------------------------------------------------------------ 行動 */
static void pick_up(void) {
    int i;
    for (i = 0; i < nitems; i++) {
        Item *it = &items[i];
        if (!it->alive || it->x != pl.x || it->y != pl.y) continue;
        it->alive = 0;
        switch (it->kind) {
        case IT_POTION: {
            int heal = pl.maxhp / 2 + 5, before = pl.hp;
            pl.hp += heal; if (pl.hp > pl.maxhp) pl.hp = pl.maxhp;
            msg("薬を飲んだ。HPが %d 回復", NULL, pl.hp - before);
            break; }
        case IT_SWORD:  pl.atk += 2; msg("剣を拾った。攻撃力が %d になった", NULL, pl.atk); break;
        case IT_ARMOR:  pl.def += 1; msg("鎧を拾った。守備力が %d になった", NULL, pl.def); break;
        default:        pl.gold += it->value; msg("金貨を %d 枚拾った", NULL, it->value); break;
        }
    }
}

static void step(int dx, int dy) {
    int nx = pl.x + dx, ny = pl.y + dy, i;
    if (nx < 0 || ny < 0 || nx >= W || ny >= H || map[ny][nx] == '#') { interrupted = 1; return; }
    i = mon_at(nx, ny);
    if (i >= 0) attack_mon(i);
    else { pl.x = nx; pl.y = ny; pick_up(); }
    if (pl.x == stairs_x && pl.y == stairs_y) msg("階段がある。「>」で下りられます。%.0d", NULL, 0);
    pl.turns++;
    if (!game_over) monsters_act();
    update_seen();
}

static void rest(void) {
    if (pl.hp < pl.maxhp) pl.hp += 1 + pl.maxhp / 20;
    if (pl.hp > pl.maxhp) pl.hp = pl.maxhp;
    pl.turns++;
    monsters_act();
    update_seen();
}

static void descend(void) {
    if (pl.x != stairs_x || pl.y != stairs_y) { msg("ここに階段はありません。%.0d", NULL, 0); return; }
    pl.floor++;
    make_floor();
    update_seen();
    if (pl.floor == LAST_FLOOR) msg("地下%d階… 奥から竜のうなり声が聞こえる！", NULL, pl.floor);
    else msg("地下%d階へ下りた", NULL, pl.floor);
}

/* ------------------------------------------------------------ スコア */
static int score(void) { return pl.gold + pl.kills * 5 + (pl.floor - 1) * 50 + (won ? 500 : 0); }

static void score_path(char *buf, size_t n) {
    const char *home = getenv("HOME");
    snprintf(buf, n, "%s/.app_fd246083_best", home && home[0] ? home : ".");
}

static int load_best(void) {
    char path[512];
    int best = 0;
    FILE *f;
    score_path(path, sizeof path);
    f = fopen(path, "r");
    if (f) { if (fscanf(f, "%d", &best) != 1) best = 0; fclose(f); }
    return best;
}

static void save_best(int s) {
    char path[512];
    FILE *f;
    score_path(path, sizeof path);
    f = fopen(path, "w");
    if (f) { fprintf(f, "%d\n", s); fclose(f); }
}

/* ------------------------------------------------------------ メイン */
static int handle_line(const char *line) {
    int i, rep = 0, acted = 0;
    interrupted = 0;
    for (i = 0; line[i] && !game_over && !quit; i++) {
        int c = (unsigned char)line[i], n, k;
        if (c >= '0' && c <= '9') { rep = rep * 10 + (c - '0'); if (rep > 99) rep = 99; continue; }
        n = rep > 0 ? rep : 1;
        rep = 0;
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        switch (c) {
        case 'w': case 'a': case 's': case 'd': {
            int dx = c == 'd' ? 1 : c == 'a' ? -1 : 0, dy = c == 's' ? 1 : c == 'w' ? -1 : 0;
            for (k = 0; k < n && !game_over; k++) {
                interrupted = 0;
                step(dx, dy);
                acted = 1;
                if (interrupted) break;
            }
            if (interrupted) return acted; /* 何か起きたら残りの入力は捨てる */
            break;
        }
        case 'r':
            for (k = 0; k < n && !game_over; k++) { interrupted = 0; rest(); acted = 1; if (interrupted) return acted; }
            break;
        case '>': descend(); acted = 1; return acted;
        case 'm': acted = 1; break;
        case 'h': case '?': help(); break;
        case 'q': quit = 1; break;
        case ' ': case '\t': case '\r': case '\n': break;
        default: msg("「h」でヘルプを表示します。%.0d", NULL, 0); return 1;
        }
    }
    return acted;
}

int main(void) {
    char line[256];
    int best;

    rng_state ^= (unsigned long long)time(NULL) * 2654435761ULL;
    if (rng_state == 0) rng_state = 1;
    rnd32(); rnd32();

    memset(&pl, 0, sizeof pl);
    pl.maxhp = pl.hp = 30;
    pl.atk = 5; pl.def = 1; pl.lv = 1; pl.next = 10; pl.floor = 1;
    best = load_best();

    printf("★ 地下迷宮 ★\n地下%d階に住む竜を倒してください。", LAST_FLOOR);
    if (best > 0) printf(" (これまでの最高スコア: %d)", best);
    printf("\n");
    help();
    make_floor();
    update_seen();
    draw();

    while (!game_over && !quit) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) break;
        if (handle_line(line) || msgbuf[0]) draw();
    }

    if (msgbuf[0]) { printf("%s", msgbuf); msgbuf[0] = '\0'; }
    printf("\n");
    if (won) printf("🎉 竜を倒しました！ 迷宮を制覇しました！\n");
    else if (game_over) printf("力尽きてしまった… (地下%d階)\n", pl.floor);
    else printf("冒険を中断しました。\n");
    {
        int s = score();
        printf("スコア: %d  (金貨%d・倒した敵%d・到達 地下%d階・%dターン)\n", s, pl.gold, pl.kills, pl.floor, pl.turns);
        if (s > best) { printf("最高スコアを更新しました！\n"); save_best(s); }
    }
    fflush(stdout);
    return 0;
}
