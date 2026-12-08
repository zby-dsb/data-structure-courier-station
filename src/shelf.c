/* ===========================================================================
 * shelf.c —— 功能2：货架位管理（孩子表示法的树 + 非递归层序遍历）
 *
 * 实现要点：
 *   1) 建树完全由数据推导，不写死 "2 区 5 架 2 层 5 位"，
 *      现场换成 3 区 8 架、每层 6 位也能建（只要编码长度不超限）。
 *   2) 每个节点的孩子存在动态数组里（孩子表示法），
 *      各区/架/层/位的孩子数都很少，数组比链表省指针且可下标访问。
 *   3) 层序遍历必须非递归 —— 借循环队列实现，并记录队列峰值，
 *      这个峰值就是任务书要求交的"层序遍历队列最大长度"实测值。
 * =========================================================================== */

#include "shelf.h"

/* ============================ 基础工具 ============================ */

const char *snode_kind_text(SNodeKind k)
{
    switch (k) {
    case SN_ROOT:  return "货架区";
    case SN_ZONE:  return "区";
    case SN_SHELF: return "架";
    case SN_LEVEL: return "层";
    case SN_SLOT:  return "位";
    default:       return "?";
    }
}

static const char *kind_layer_name(SNodeKind k)
{
    switch (k) {
    case SN_ROOT:  return "根";
    case SN_ZONE:  return "区";
    case SN_SHELF: return "架";
    case SN_LEVEL: return "层";
    case SN_SLOT:  return "位";
    default:       return "?";
    }
}

static int all_digits(const char *s)
{
    int i;
    if (!s || !s[0]) return 0;
    for (i = 0; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

/* 架号/位号统一补零到 2 位、层号去掉前导零。
 * 不这么做的话，同一行数据里写 “1” 与 “01” 会被当成两个不同的架/位：
 * 2026-12-07 复查实测，文件里 A 1 1 01 与 A 01 1 02 会建出 A-1、A-01 两个架，
 * 位数和空位数全部翻倍，现场给的表格只要少补一个零就中招。
 * 数字本身不超过 3 位（前面已校验），这里用 long 累加不会有溢出。 */
static void canon_num(const char *in, char *out, size_t cap, int minWidth)
{
    long v = 0;
    int i;
    for (i = 0; in[i]; i++) v = v * 10 + (in[i] - '0');
    if (v < 100 && minWidth > 1) snprintf(out, cap, "%0*ld", minWidth, v);
    else                         snprintf(out, cap, "%ld", v);
}

/* ============================== 队列 ============================== */

void squeue_init(SQueue *q)
{
    q->items = NULL;
    q->head = q->tail = q->count = q->cap = 0;
    q->peak = 0;
}

void squeue_free(SQueue *q)
{
    free(q->items);
    squeue_init(q);
}

int squeue_push(SQueue *q, SNode *n)
{
    if (q->count == q->cap) {
        int newCap = (q->cap == 0) ? 32 : q->cap * 2;
        SNode **tmp = (SNode **)malloc((size_t)newCap * sizeof(SNode *));
        int i;
        if (!tmp) return 0;
        for (i = 0; i < q->count; i++) {
            tmp[i] = q->items[(q->head + i) % q->cap];
        }
        free(q->items);
        q->items = tmp;
        q->cap = newCap;
        q->head = 0;
        q->tail = q->count;
    }
    q->items[q->tail] = n;
    q->tail = (q->tail + 1) % q->cap;
    q->count++;
    if (q->count > q->peak) q->peak = q->count;   /* 记录历史最大长度 */
    return 1;
}

SNode *squeue_pop(SQueue *q)
{
    SNode *n;
    if (q->count == 0) return NULL;
    n = q->items[q->head];
    q->head = (q->head + 1) % q->cap;
    q->count--;
    return n;
}

/* ============================== 建树 ============================== */

static SNode *node_new(SNodeKind kind, const char *name, const char *code, SNode *parent)
{
    SNode *n = (SNode *)malloc(sizeof(SNode));
    if (!n) return NULL;
    memset(n, 0, sizeof(SNode));
    n->kind = kind;
    snprintf(n->name, sizeof(n->name), "%s", name);
    snprintf(n->code, sizeof(n->code), "%s", code);
    n->parent = parent;
    n->depth = parent ? parent->depth + 1 : 0;
    return n;
}

static int node_add_child(SNode *parent, SNode *child)
{
    if (parent->childCount == parent->childCap) {
        int newCap = (parent->childCap == 0) ? 4 : parent->childCap * 2;
        SNode **tmp = (SNode **)realloc(parent->child, (size_t)newCap * sizeof(SNode *));
        if (!tmp) return 0;
        parent->child = tmp;
        parent->childCap = newCap;
    }
    parent->child[parent->childCount++] = child;
    child->parent = parent;
    child->depth = parent->depth + 1;
    return 1;
}

static SNode *child_find(const SNode *p, const char *name)
{
    int i;
    for (i = 0; i < p->childCount; i++) {
        if (strcmp(p->child[i]->name, name) == 0) return p->child[i];
    }
    return NULL;
}

static SNode *child_get_or_create(SNode *parent, SNodeKind kind,
                                  const char *name, const char *parentCode)
{
    SNode *n = child_find(parent, name);
    char code[SLOT_CODE_LEN];
    if (n) return (n->kind == kind) ? n : NULL;
    if (parentCode && parentCode[0]) snprintf(code, sizeof(code), "%s-%s", parentCode, name);
    else snprintf(code, sizeof(code), "%s", name);
    n = node_new(kind, name, code, parent);
    if (!n) return NULL;
    if (!node_add_child(parent, n)) { free(n); return NULL; }
    return n;
}

static void node_free_rec(SNode *n)
{
    int i;
    if (!n) return;
    for (i = 0; i < n->childCount; i++) node_free_rec(n->child[i]);
    free(n->child);
    free(n);
}

void shelf_tree_init(ShelfTree *t)
{
    memset(t, 0, sizeof(ShelfTree));
    t->root = node_new(SN_ROOT, "货架区", "ROOT", NULL);
}

void shelf_tree_free(ShelfTree *t)
{
    node_free_rec(t->root);
    memset(t, 0, sizeof(ShelfTree));
}

/* ============================ 统计刷新 ============================ */

static void refresh_rec(SNode *n, ShelfTree *t)
{
    int i;
    t->nodeCount++;
    if (n->depth > t->maxDepth) t->maxDepth = n->depth;
    switch (n->kind) {
    case SN_ZONE:  t->zoneCount++;  break;
    case SN_SHELF: t->shelfCount++; break;
    case SN_LEVEL: t->levelCount++; break;
    case SN_SLOT:
        t->slotCount++;
        if (n->occupied) t->occupiedCount++;
        else             t->freeCount++;
        break;
    default: break;
    }
    for (i = 0; i < n->childCount; i++) refresh_rec(n->child[i], t);
}

void shelf_refresh(ShelfTree *t)
{
    t->zoneCount = t->shelfCount = t->levelCount = 0;
    t->slotCount = t->occupiedCount = t->freeCount = 0;
    t->maxDepth = 0;
    t->nodeCount = 0;
    if (t->root) refresh_rec(t->root, t);
}

/* ============================== 载入 ============================== */

/* 每行：区 架号 层号 位号 占用标记 包裹单号 */
ErrorCode shelf_load_file(ShelfTree *t, const char *path, LoadStats *st)
{
    char *text = NULL;
    char **lines;
    int lineCount = 0, i;
    char realPath[512];

    if (!t || !t->root) return ERR_STATE;
    if (cd_file_to_text(path, &text) != 0) return ERR_FILE_OPEN;
    snprintf(realPath, sizeof(realPath), "%s", path);
    lines = cd_split_lines(text, &lineCount);
    if (!lines) { free(text); return ERR_NO_MEMORY; }

    for (i = 0; i < lineCount; i++) {
        char *line = lines[i];
        char *f[16];
        int n, occ = 0, occupied = 0, hasId = 0;
        char shelfNo[8], levelNo[8], posNo[8];
        char shelfName[SNODE_NAME_LEN];
        char code[SLOT_CODE_LEN];
        SNode *zone, *shelf, *level, *slot;

        cd_trim(line);
        if (line[0] == '\0' || line[0] == '#') { if (st) st->comments++; continue; }
        if (st) st->scanned++;

        n = cd_split(line, f, 16);
        if (n < 6) {
            report_line(realPath, i + 1, ERR_FIELD_MISSING, NULL, st);
            continue;
        }
        if (n > 6 && st) {
            printf("  [警告] 第%d行: 字段数 %d > 6，多余段已忽略\n", i + 1, n);
            st->warned++;
        }

        /* 四个层级字段的长度必须受控，否则四级编码会超 PKG_SLOT_LEN（16 字节），
         * 上架时 snprintf 截断会让货架位码变成"半个汉字"或错码。 */
        if (f[0][0] == '\0' || strlen(f[0]) > 2) {
            report_line(realPath, i + 1, ERR_FIELD_LONG, "区名须为 1~2 字节", st);
            continue;
        }
        if (strlen(f[1]) > 3 || !all_digits(f[1])) {
            report_line(realPath, i + 1, ERR_NUM_FORMAT, "架号须为 1~3 位数字", st);
            continue;
        }
        if (strlen(f[2]) > 2 || !all_digits(f[2])) {
            report_line(realPath, i + 1, ERR_NUM_FORMAT, "层号须为 1~2 位数字", st);
            continue;
        }
        if (strlen(f[3]) > 3 || !all_digits(f[3])) {
            report_line(realPath, i + 1, ERR_NUM_FORMAT, "位号须为 1~3 位数字", st);
            continue;
        }
        if (!cd_parse_int(f[4], &occ) || (occ != 0 && occ != 1)) {
            report_line(realPath, i + 1, ERR_OCC_FLAG, f[4], st);
            continue;
        }

        hasId = (strcmp(f[5], "-") != 0 && f[5][0] != '\0');
        if (hasId && strlen(f[5]) >= PKG_ID_LEN) {
            report_line(realPath, i + 1, ERR_FIELD_LONG, "包裹单号过长", st);
            continue;
        }

        canon_num(f[1], shelfNo, sizeof(shelfNo), 2);
        canon_num(f[2], levelNo, sizeof(levelNo), 1);
        canon_num(f[3], posNo,   sizeof(posNo),   2);

        /* 建树：区 -> 架 -> 层 -> 位 */
        zone = child_get_or_create(t->root, SN_ZONE, f[0], "");
        if (!zone) { report_line(realPath, i + 1, ERR_NO_MEMORY, NULL, st); continue; }
        snprintf(shelfName, sizeof(shelfName), "%s-%s", f[0], shelfNo);
        shelf = child_get_or_create(zone, SN_SHELF, shelfName, "");   /* 架名已含区前缀，编码即架名 */
        if (!shelf) { report_line(realPath, i + 1, ERR_NO_MEMORY, NULL, st); continue; }
        level = child_get_or_create(shelf, SN_LEVEL, levelNo, shelf->code);
        if (!level) { report_line(realPath, i + 1, ERR_NO_MEMORY, NULL, st); continue; }

        snprintf(code, sizeof(code), "%.11s-%.3s", level->code, posNo);
        if (child_find(level, posNo)) {
            report_line(realPath, i + 1, ERR_DUP_SLOT, code, st);   /* 同一货架位写了两遍 */
            continue;
        }
        slot = child_get_or_create(level, SN_SLOT, posNo, level->code);
        if (!slot) { report_line(realPath, i + 1, ERR_NO_MEMORY, NULL, st); continue; }

        /* 占用状态以"单号是否为空"为准，标记与单号矛盾时告警并按单号处理，
         * 这样现场给的"运营中"数据（部分已占）不会被误读成空架。 */
        if (occ == 1 && !hasId) {
            printf("  [警告] 第%d行: %s 标记为占用但单号为 '-'，按空位处理\n", i + 1, code);
            if (st) st->warned++;
            occupied = 0;
        } else if (occ == 0 && hasId) {
            printf("  [警告] 第%d行: %s 标记为空但填了单号 %s，按占用处理\n", i + 1, code, f[5]);
            if (st) st->warned++;
            occupied = 1;
        } else {
            occupied = (occ == 1);
        }

        if (occupied) {
            char other[SLOT_CODE_LEN];
            if (shelf_find_by_pkg(t, f[5], other, sizeof(other))) {
                printf("  [跳过] 第%d行: 单号 %s 已挂在货架位 %s\n", i + 1, f[5], other);
                if (st) st->skipped++;
                continue;
            }
            slot->occupied = 1;
            snprintf(slot->pkgId, sizeof(slot->pkgId), "%s", f[5]);
        } else {
            slot->occupied = 0;
            slot->pkgId[0] = '\0';
        }
        if (st) st->loaded++;
    }

    free(lines);
    free(text);
    shelf_refresh(t);
    return ERR_OK;
}

/* 现场没有货架文件时按参数生成：区 A/B/C…，架 01..n，层 1..n，位 01..n */
ErrorCode shelf_build(ShelfTree *t, int zoneCnt, int shelfPerZone,
                      int levelCnt, int posPerLevel)
{
    int zi, si, li, pi;

    if (!t || !t->root) return ERR_STATE;
    if (zoneCnt <= 0 || zoneCnt > 26 ||
        shelfPerZone <= 0 || shelfPerZone > 999 ||
        levelCnt <= 0 || levelCnt > 99 ||
        posPerLevel <= 0 || posPerLevel > 999) {
        return ERR_NUM_RANGE;
    }
    /* 单项都在范围内，但乘积可能大到不可接受（25 亿个节点能把内存吃光、程序像卡死）。
     * 用 double 算总位数：32 位构建下 long 只有 31 位，26×999×99×999 ≈ 25.7 亿会溢出成负数，
     * 校验就失效了；这些量级 double 能精确表示。 */
    {
        double total = (double)zoneCnt * (double)shelfPerZone
                     * (double)levelCnt * (double)posPerLevel;
        if (total > (double)SHELF_SLOT_MAX) return ERR_NUM_RANGE;
    }

    for (zi = 0; zi < zoneCnt; zi++) {
        char zoneName[8];
        SNode *zone;
        snprintf(zoneName, sizeof(zoneName), "%c", (char)('A' + zi));
        zone = child_get_or_create(t->root, SN_ZONE, zoneName, "");
        if (!zone) return ERR_NO_MEMORY;

        for (si = 1; si <= shelfPerZone; si++) {
            char shelfNo[16], shelfName[32];
            SNode *shelf;
            snprintf(shelfNo, sizeof(shelfNo), "%02d", si);
            snprintf(shelfName, sizeof(shelfName), "%s-%s", zoneName, shelfNo);
            shelf = child_get_or_create(zone, SN_SHELF, shelfName, "");   /* 架名已含区前缀，编码即架名 */
            if (!shelf) return ERR_NO_MEMORY;

            for (li = 1; li <= levelCnt; li++) {
                char levelName[16];
                SNode *level;
                snprintf(levelName, sizeof(levelName), "%d", li);
                level = child_get_or_create(shelf, SN_LEVEL, levelName, shelf->code);
                if (!level) return ERR_NO_MEMORY;

                for (pi = 1; pi <= posPerLevel; pi++) {
                    char posName[16];
                    snprintf(posName, sizeof(posName), "%02d", pi);
                    if (!child_get_or_create(level, SN_SLOT, posName, level->code)) {
                        return ERR_NO_MEMORY;
                    }
                }
            }
        }
    }
    shelf_refresh(t);
    return ERR_OK;
}

/* ============================== 查找 ============================== */

/* 把 "A-01-1-01" 拆成 4 段；段数不是 4 或任一段过长都算非法编码 */
static int split_slot_code(const char *code, char parts[4][SNODE_NAME_LEN])
{
    char buf[SLOT_CODE_LEN];
    char *p, *q;
    int k = 0;

    if (!code || strlen(code) >= sizeof(buf)) return 0;
    snprintf(buf, sizeof(buf), "%s", code);
    p = buf;
    while (k < 4 && p && p[0]) {
        q = strchr(p, '-');
        if (q) *q = '\0';
        if (strlen(p) >= SNODE_NAME_LEN) return 0;
        snprintf(parts[k], SNODE_NAME_LEN, "%s", p);
        k++;
        if (!q) { p = NULL; break; }   /* 最后一段，已全部取完 */
        p = q + 1;
    }
    /* 2026-12-07 复查发现：A-01-1-01-05 这种多一段的编码，循环数到 4 段就退出，
     * 剩下 "-05" 被静默丢掉，于是它会被当成 A-01-1-01 接受，上架落到别的位上。
     * 必须确认没有剩余段（正常走完最后一段时 p 已置 NULL）。 */
    if (p && p[0]) return 0;
    return (k == 4);
}

SNode *shelf_find_zone(const ShelfTree *t, const char *zone)
{
    if (!t || !t->root || !zone || !zone[0]) return NULL;
    return child_find(t->root, zone);
}

SNode *shelf_find_shelf(const ShelfTree *t, const char *shelfCode)
{
    char zoneName[SNODE_NAME_LEN];
    const char *dash;
    size_t len;
    SNode *zone;

    if (!t || !t->root || !shelfCode) return NULL;
    dash = strchr(shelfCode, '-');
    if (!dash || strchr(dash + 1, '-')) return NULL;   /* 架编码必须是 "区-架号" 两段 */
    len = (size_t)(dash - shelfCode);
    if (len == 0 || len >= sizeof(zoneName)) return NULL;
    memcpy(zoneName, shelfCode, len);
    zoneName[len] = '\0';
    zone = child_find(t->root, zoneName);
    if (!zone) return NULL;
    return child_find(zone, shelfCode);
}

SNode *shelf_find_slot(const ShelfTree *t, const char *slotCode)
{
    char parts[4][SNODE_NAME_LEN];
    char shelfName[SNODE_NAME_LEN * 2 + 2];   /* 两段名字拼接，留足容量 */
    SNode *zone, *shelf, *level;

    if (!t || !t->root || !slotCode) return NULL;
    if (!split_slot_code(slotCode, parts)) return NULL;

    zone = child_find(t->root, parts[0]);
    if (!zone) return NULL;
    snprintf(shelfName, sizeof(shelfName), "%s-%s", parts[0], parts[1]);
    shelf = child_find(zone, shelfName);
    if (!shelf) return NULL;
    level = child_find(shelf, parts[2]);
    if (!level) return NULL;
    return child_find(level, parts[3]);
}

static int find_pkg_rec(const SNode *n, const char *pkgId, char *out, size_t cap)
{
    int i;
    if (n->kind == SN_SLOT && n->occupied && strcmp(n->pkgId, pkgId) == 0) {
        if (out) snprintf(out, cap, "%s", n->code);
        return 1;
    }
    for (i = 0; i < n->childCount; i++) {
        if (find_pkg_rec(n->child[i], pkgId, out, cap)) return 1;
    }
    return 0;
}

int shelf_find_by_pkg(const ShelfTree *t, const char *pkgId, char *outCode, size_t cap)
{
    if (!t || !t->root || !pkgId || !pkgId[0]) return 0;
    return find_pkg_rec(t->root, pkgId, outCode, cap);
}

static void count_free_rec(const SNode *n, int *slots, int *freeSlots)
{
    int i;
    if (n->kind == SN_SLOT) {
        (*slots)++;
        if (!n->occupied) (*freeSlots)++;
    }
    for (i = 0; i < n->childCount; i++) count_free_rec(n->child[i], slots, freeSlots);
}

/* 定义在后面的输出段，这里先声明（统计某架明细时要用） */
static void count_desc(const SNode *n, int *shelves, int *slots, int *freeSlots);

int shelf_shelf_slots(const ShelfTree *t, const char *shelfCode,
                      int *slots, int *used, int *freeSlots)
{
    SNode *s = shelf_find_shelf(t, shelfCode);
    int total = 0, freeN = 0;
    if (!s) return 0;
    count_desc(s, NULL, &total, &freeN);
    if (slots)     *slots = total;
    if (freeSlots) *freeSlots = freeN;
    if (used)      *used = total - freeN;
    return 1;
}

int shelf_free_in_zone(const ShelfTree *t, const char *zone)
{
    SNode *z = shelf_find_zone(t, zone);
    int slots = 0, freeSlots = 0;
    if (!z) return -1;
    count_free_rec(z, &slots, &freeSlots);
    return freeSlots;
}

int shelf_free_in_shelf(const ShelfTree *t, const char *shelfCode)
{
    SNode *s = shelf_find_shelf(t, shelfCode);
    int slots = 0, freeSlots = 0;
    if (!s) return -1;
    count_free_rec(s, &slots, &freeSlots);
    return freeSlots;
}

/* ============================== 存取 ============================== */

ErrorCode shelf_attach(ShelfTree *t, const char *slotCode, const char *pkgId)
{
    SNode *slot = shelf_find_slot(t, slotCode);
    if (!slot) return ERR_NOT_FOUND;
    if (!pkgId || !pkgId[0]) return ERR_EMPTY_KEY;
    if (slot->occupied) return ERR_BUSY;
    slot->occupied = 1;
    snprintf(slot->pkgId, sizeof(slot->pkgId), "%s", pkgId);
    shelf_refresh(t);
    return ERR_OK;
}

ErrorCode shelf_detach(ShelfTree *t, const char *slotCode, char *outPkgId, size_t cap)
{
    SNode *slot = shelf_find_slot(t, slotCode);
    if (!slot) return ERR_NOT_FOUND;
    if (!slot->occupied) return ERR_STATE;
    if (outPkgId) snprintf(outPkgId, cap, "%s", slot->pkgId);
    slot->occupied = 0;
    slot->pkgId[0] = '\0';
    shelf_refresh(t);
    return ERR_OK;
}

static SNode *first_free_rec(SNode *n)
{
    int i;
    if (n->kind == SN_SLOT) return n->occupied ? NULL : n;
    for (i = 0; i < n->childCount; i++) {
        SNode *r = first_free_rec(n->child[i]);
        if (r) return r;
    }
    return NULL;
}

int shelf_place_first(ShelfTree *t, const char *pkgId, char *outCode, size_t cap)
{
    SNode *slot;
    if (!t || !t->root || !pkgId || !pkgId[0]) return 0;
    slot = first_free_rec(t->root);
    if (!slot) return 0;
    slot->occupied = 1;
    snprintf(slot->pkgId, sizeof(slot->pkgId), "%s", pkgId);
    if (outCode) snprintf(outCode, cap, "%s", slot->code);
    shelf_refresh(t);
    return 1;
}

/* ============================== 遍历 ============================== */

static void pre_rec(const SNode *n, SNodeVisitor v, void *ctx)
{
    int i;
    if (v) v(n, ctx);
    for (i = 0; i < n->childCount; i++) pre_rec(n->child[i], v, ctx);
}

static void post_rec(const SNode *n, SNodeVisitor v, void *ctx)
{
    int i;
    for (i = 0; i < n->childCount; i++) post_rec(n->child[i], v, ctx);
    if (v) v(n, ctx);
}

void shelf_preorder(const ShelfTree *t, SNodeVisitor v, void *ctx)
{
    if (t && t->root) pre_rec(t->root, v, ctx);
}

void shelf_postorder(const ShelfTree *t, SNodeVisitor v, void *ctx)
{
    if (t && t->root) post_rec(t->root, v, ctx);
}

/* 非递归层序遍历：借队列逐层推进，返回队列峰值 */
int shelf_levelorder(const ShelfTree *t, SNodeVisitor v, void *ctx)
{
    SQueue q;
    if (!t || !t->root) return 0;
    squeue_init(&q);
    squeue_push(&q, t->root);
    while (q.count > 0) {
        SNode *n = squeue_pop(&q);
        int i;
        if (v) v(n, ctx);
        for (i = 0; i < n->childCount; i++) squeue_push(&q, n->child[i]);
    }
    {
        int peak = q.peak;
        squeue_free(&q);
        return peak;
    }
}

/* ============================== 输出 ============================== */

static void node_label(const SNode *n, char *buf, size_t cap)
{
    switch (n->kind) {
    case SN_ROOT:  snprintf(buf, cap, "货架区"); break;
    case SN_ZONE:  snprintf(buf, cap, "%s 区", n->name); break;
    case SN_SHELF: snprintf(buf, cap, "%s 架", n->name); break;
    case SN_LEVEL: snprintf(buf, cap, "第 %s 层", n->name); break;
    case SN_SLOT:
        if (n->occupied) snprintf(buf, cap, "%s  %s", n->code, n->pkgId);
        else             snprintf(buf, cap, "%s  空", n->code);
        break;
    default: snprintf(buf, cap, "?"); break;
    }
}

/* 某节点子树内的架数 / 位数 / 空位数；不需要的计数可传 NULL */
static void count_desc(const SNode *n, int *shelves, int *slots, int *freeSlots)
{
    int i;
    if (n->kind == SN_SHELF && shelves) (*shelves)++;
    if (n->kind == SN_SLOT) {
        if (slots) (*slots)++;
        if (!n->occupied && freeSlots) (*freeSlots)++;
    }
    for (i = 0; i < n->childCount; i++) count_desc(n->child[i], shelves, slots, freeSlots);
}

/* 孩子数组容量之和，用于精确估算内存 */
static int sum_child_cap(const SNode *n)
{
    int i, total = n->childCap;
    for (i = 0; i < n->childCount; i++) total += sum_child_cap(n->child[i]);
    return total;
}

/* 树形输出时给非叶节点带上下属规模，便于一眼看出哪架空得多 */
static void node_label_ex(const SNode *n, char *buf, size_t cap)
{
    int shelves = 0, slots = 0, freeSlots = 0;
    count_desc(n, &shelves, &slots, &freeSlots);
    switch (n->kind) {
    case SN_ROOT:
        snprintf(buf, cap, "货架区");
        break;
    case SN_ZONE:
        snprintf(buf, cap, "%s 区（%d 架 / %d 位，空 %d）", n->name, shelves, slots, freeSlots);
        break;
    case SN_SHELF:
        snprintf(buf, cap, "%s 架（%d 位，空 %d）", n->name, slots, freeSlots);
        break;
    case SN_LEVEL:
        snprintf(buf, cap, "第 %s 层（%d 位，空 %d）", n->name, slots, freeSlots);
        break;
    default:
        node_label(n, buf, cap);
        break;
    }
}

static void dump_sub(const SNode *n, const char *prefix, int isLast, int isRoot)
{
    char label[128];
    char childPrefix[160];
    int i;

    if (isRoot) {
        /* 根的规模另算：直接由 tree 汇总打印更准确 */
        snprintf(label, sizeof(label), "货架区");
    } else {
        node_label_ex(n, label, sizeof(label));
    }

    if (isRoot) printf("%s\n", label);
    else printf("%s%s%s\n", prefix, isLast ? "\\-- " : "+-- ", label);

    if (isRoot) snprintf(childPrefix, sizeof(childPrefix), "%s", "");
    else snprintf(childPrefix, sizeof(childPrefix), "%s%s", prefix, isLast ? "    " : "|   ");

    for (i = 0; i < n->childCount; i++) {
        dump_sub(n->child[i], childPrefix, i == n->childCount - 1, 0);
    }
}

void shelf_print_tree(const ShelfTree *t)
{
    printf("\n【货架树层级结构】（孩子表示法：区 -> 架 -> 层 -> 位）\n");
    if (!t || !t->root || t->slotCount == 0) {
        printf("  （货架树为空，请先载入货架数据）\n");
        return;
    }
    dump_sub(t->root, "", 1, 1);
    printf("  合计：%d 区 / %d 架 / %d 层节点 / %d 位（已占 %d，空 %d）\n",
           t->zoneCount, t->shelfCount, t->levelCount, t->slotCount,
           t->occupiedCount, t->freeCount);
}

/* ---------------------- 序列输出（前序/后序共用） ---------------------- */

typedef struct {
    char buf[512];
    int  len;
    int  count;
} SeqBuf;

static void seq_flush(SeqBuf *sb)
{
    if (sb->len > 0) {
        printf("  %s\n", sb->buf);
        sb->len = 0;
        sb->buf[0] = '\0';
    }
}

static void seq_push(SeqBuf *sb, const char *text)
{
    int w = cd_disp_width(text);
    size_t cur;

    if (sb->len > 0 && sb->len + w + 2 > 104) seq_flush(sb);
    cur = strlen(sb->buf);
    if (sb->len > 0 && cur + 3 < sizeof(sb->buf)) {
        sb->buf[cur] = ' ';
        sb->buf[cur + 1] = ' ';
        sb->buf[cur + 2] = '\0';
        sb->len += 2;
        cur += 2;
    }
    if (cur + strlen(text) + 1 < sizeof(sb->buf)) {
        memcpy(sb->buf + cur, text, strlen(text) + 1);
        sb->len += w;
    }
}

static void visit_seq(const SNode *n, void *ctx)
{
    SeqBuf *sb = (SeqBuf *)ctx;
    char label[96], item[120];
    node_label(n, label, sizeof(label));
    sb->count++;
    snprintf(item, sizeof(item), "[%02d]%s", sb->count, label);
    seq_push(sb, item);
}

void shelf_print_preorder(const ShelfTree *t)
{
    SeqBuf sb;
    memset(&sb, 0, sizeof(sb));
    printf("\n【前序遍历（根 → 孩子，递归实现）】\n");
    printf("  顺序：区 → 架 → 层 → 位\n");
    if (!t || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }
    shelf_preorder(t, visit_seq, &sb);
    seq_flush(&sb);
    printf("  共访问 %d 个节点（含虚拟根）\n", sb.count);
}

void shelf_print_postorder(const ShelfTree *t)
{
    SeqBuf sb;
    memset(&sb, 0, sizeof(sb));
    printf("\n【后序遍历（孩子 → 根，递归实现）】\n");
    printf("  顺序：位 → 层 → 架 → 区，最后回到虚拟根\n");
    if (!t || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }
    shelf_postorder(t, visit_seq, &sb);
    seq_flush(&sb);
    printf("  共访问 %d 个节点（最后一个必为虚拟根）\n", sb.count);
}

/* --------------------------- 层序遍历输出 --------------------------- */

typedef struct {
    int curDepth;      /* -1 表示还没开始 */
    int lineLen;
    int perDepth[16];
    int total;
} LevelCtx;

static void visit_level(const SNode *n, void *ctx)
{
    LevelCtx *c = (LevelCtx *)ctx;
    char label[96];
    int w;

    node_label(n, label, sizeof(label));
    w = cd_disp_width(label);

    if (n->depth != c->curDepth) {
        if (c->curDepth >= 0) printf("\n");
        printf("  深度 %d（%s）: ", n->depth, kind_layer_name(n->kind));
        c->curDepth = n->depth;
        c->lineLen = 0;
        if (n->depth < 16) c->perDepth[n->depth] = 0;
    } else {
        if (c->lineLen + w + 3 > 100) {
            printf("\n              ");
            c->lineLen = 0;
        } else {
            printf("  |  ");
            c->lineLen += 3;
        }
    }
    printf("%s", label);
    c->lineLen += w;
    if (n->depth < 16) c->perDepth[n->depth]++;
    c->total++;
}

void shelf_print_levelorder(const ShelfTree *t)
{
    LevelCtx c;
    int peak, widest = 0, widestDepth = 0, d;

    memset(&c, 0, sizeof(c));
    c.curDepth = -1;
    printf("\n【层序遍历（非递归，借循环队列）】\n");
    if (!t || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }
    peak = shelf_levelorder(t, visit_level, &c);
    printf("\n");
    for (d = 0; d < 16; d++) {
        if (c.perDepth[d] > widest) { widest = c.perDepth[d]; widestDepth = d; }
    }
    printf("  共访问 %d 个节点；队列实测峰值 %d，最宽层（深度 %d）节点数 %d\n",
           c.total, peak, widestDepth, widest);
    if (peak == widest) {
        printf("  结论：实测峰值 = 最宽层节点数，符合层序遍历队列长度的理论上界\n");
    } else {
        printf("  注意：实测峰值与最宽层节点数不一致，需检查入队顺序\n");
    }
}

/* --------------------------- 占用网格输出 --------------------------- */

static void grid_one_shelf(const SNode *shelf)
{
    int li, pi;
    int slots = 0, freeSlots = 0;
    count_desc(shelf, NULL, &slots, &freeSlots);
    printf("   %s 架（%d 位，空 %d）\n", shelf->name, slots, freeSlots);
    for (li = 0; li < shelf->childCount; li++) {
        const SNode *level = shelf->child[li];
        printf("     第 %s 层: ", level->name);
        for (pi = 0; pi < level->childCount; pi++) {
            const SNode *slot = level->child[pi];
            char cell[64];
            if (slot->occupied) {
                snprintf(cell, sizeof(cell), "%s:%s", slot->name, slot->pkgId);
            } else {
                snprintf(cell, sizeof(cell), "%s:空", slot->name);
            }
            cd_print_pad(cell, 16);
        }
        printf("\n");
    }
}

void shelf_print_grid(const ShelfTree *t)
{
    int zi, si;
    printf("\n【货架占用表】（每架按 层 × 位 展开，格式 位号:单号）\n");
    if (!t || !t->root || t->slotCount == 0) {
        printf("  （货架树为空，请先载入货架数据）\n");
        return;
    }
    printf("  总计 %d 位：已占 %d，空 %d，占用率 %.1f%%\n",
           t->slotCount, t->occupiedCount, t->freeCount,
           (double)t->occupiedCount * 100.0 / t->slotCount);
    for (zi = 0; zi < t->root->childCount; zi++) {
        const SNode *zone = t->root->child[zi];
        int zslots = 0, zfree = 0;
        count_desc(zone, NULL, &zslots, &zfree);
        printf("\n %s 区：%d 架 / %d 位（空 %d）\n", zone->name, zone->childCount, zslots, zfree);
        for (si = 0; si < zone->childCount; si++) grid_one_shelf(zone->child[si]);
    }
}

/* --------------------------- 按区 / 按架 --------------------------- */

void shelf_print_by_zone(const ShelfTree *t, const char *zone)
{
    int zi, si;
    printf("\n【按区遍历】%s\n", (zone && zone[0]) ? zone : "（全部区）");
    if (!t || !t->root || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }

    for (zi = 0; zi < t->root->childCount; zi++) {
        const SNode *z = t->root->child[zi];
        int slots = 0, freeSlots = 0;
        if (zone && zone[0] && strcmp(z->name, zone) != 0) continue;
        count_desc(z, NULL, &slots, &freeSlots);
        printf("  %s 区：%d 架 / %d 位，已占 %d，空 %d（占用率 %.1f%%）\n",
               z->name, z->childCount, slots, slots - freeSlots, freeSlots,
               slots > 0 ? (double)(slots - freeSlots) * 100.0 / slots : 0.0);
        for (si = 0; si < z->childCount; si++) {
            const SNode *s = z->child[si];
            int sslots = 0, sfree = 0;
            count_desc(s, NULL, &sslots, &sfree);
            printf("     %s 架：%d 位，已占 %d，空 %d\n",
                   s->name, sslots, sslots - sfree, sfree);
        }
    }
    if (zone && zone[0] && !shelf_find_zone(t, zone)) {
        printf("  [未找到] 没有名为 %s 的区。\n", zone);
    }
}

void shelf_print_by_shelf(const ShelfTree *t, const char *shelfCode)
{
    int zi, si, found = 0;
    printf("\n【按架遍历】%s\n", (shelfCode && shelfCode[0]) ? shelfCode : "（全部架）");
    if (!t || !t->root || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }

    for (zi = 0; zi < t->root->childCount; zi++) {
        const SNode *zone = t->root->child[zi];
        for (si = 0; si < zone->childCount; si++) {
            const SNode *s = zone->child[si];
            if (shelfCode && shelfCode[0] && strcmp(s->name, shelfCode) != 0) continue;
            grid_one_shelf(s);
            found++;
        }
    }
    if (shelfCode && shelfCode[0] && found == 0) {
        printf("  [未找到] 没有编码为 %s 的货架。\n", shelfCode);
    }
}

/* ----------------------------- 空位查询 ----------------------------- */

typedef struct {
    const char *scope;
    int         count;
    SeqBuf      sb;
} FreeCtx;

/* scope 为空=全部；"A"=某区；"A-01"=某架 */
static int slot_in_scope(const SNode *slot, const char *scope)
{
    const SNode *p;
    if (!scope || !scope[0]) return 1;
    for (p = slot; p; p = p->parent) {
        if (p->kind == SN_ZONE && strcmp(p->name, scope) == 0) return 1;
        if (p->kind == SN_SHELF && strcmp(p->name, scope) == 0) return 1;
    }
    return 0;
}

static void visit_free_count(const SNode *n, void *ctx)
{
    FreeCtx *c = (FreeCtx *)ctx;
    if (n->kind != SN_SLOT || n->occupied) return;
    if (!slot_in_scope(n, c->scope)) return;
    c->count++;
}

static void visit_free(const SNode *n, void *ctx)
{
    FreeCtx *c = (FreeCtx *)ctx;
    if (n->kind != SN_SLOT || n->occupied) return;
    if (!slot_in_scope(n, c->scope)) return;
    seq_push(&c->sb, n->code);
}

void shelf_print_free(const ShelfTree *t, const char *scope)
{
    FreeCtx c;
    int total;

    memset(&c, 0, sizeof(c));
    c.scope = scope;

    if (scope && scope[0]) printf("\n【空位查询】范围：%s\n", scope);
    else                   printf("\n【空位查询】范围：全部货架\n");
    if (!t || !t->root || t->slotCount == 0) { printf("  （货架树为空）\n"); return; }

    if (scope && scope[0] && !shelf_find_zone(t, scope) && !shelf_find_shelf(t, scope)) {
        printf("  [未找到] 没有这个区或货架：%s\n", scope);
        return;
    }

    /* 先数一遍再打印，否则输出顺序会变成"编码在前、共 N 个在后" */
    shelf_preorder(t, visit_free_count, &c);
    total = c.count;
    if (total == 0) {
        printf("  该范围内没有空位（已全部占用）。\n");
        return;
    }
    printf("  共 %d 个空位：\n", total);
    c.count = 0;
    shelf_preorder(t, visit_free, &c);
    seq_flush(&c.sb);

    if (scope && scope[0] && strchr(scope, '-') == NULL) {
        printf("  （%s 区空位 %d 个，占全部空位的 %.1f%%）\n",
               scope, total,
               t->freeCount > 0 ? (double)total * 100.0 / t->freeCount : 0.0);
    }
}

/* ------------------------------ 统计 ------------------------------ */

/* 是否所有架都是同一布局（每架层数相同、每层位数相同）。
 * 2026-12-07 复查发现：原来直接拿"第一个架"当代表去做乘法，遇到
 * 各架层数/位数不一致（异常数据、只写了一半的文件）就会打印出自相矛盾的式子，
 * 例如 "每架 1 层，每层 4 位（2 架 × 1 层 × 4 位 = 5 位）"。 */
static int uniform_layout(const ShelfTree *t, int *layers, int *posPerLayer)
{
    int zi, si, li, found = 0, l0 = 0, p0 = 0;
    for (zi = 0; zi < t->root->childCount; zi++) {
        const SNode *zone = t->root->child[zi];
        for (si = 0; si < zone->childCount; si++) {
            const SNode *s = zone->child[si];
            int levels = s->childCount, pos;
            if (levels == 0) return 0;
            pos = s->child[0]->childCount;
            for (li = 1; li < levels; li++) {
                if (s->child[li]->childCount != pos) return 0;
            }
            if (!found) { l0 = levels; p0 = pos; found = 1; }
            else if (levels != l0 || pos != p0) return 0;
        }
    }
    if (!found) return 0;
    *layers = l0;
    *posPerLayer = p0;
    return 1;
}

void shelf_print_stats(const ShelfTree *t)
{
    int zi, peak;
    int memNodes, memChild, childCapSum;

    printf("\n【货架统计】\n");
    if (!t || !t->root || t->slotCount == 0) {
        printf("  （货架树为空，请先载入货架数据）\n");
        return;
    }

    printf("  规模        : %d 区 / %d 架 / %d 层节点 / %d 位\n",
           t->zoneCount, t->shelfCount, t->levelCount, t->slotCount);
    /* 各架布局一般一致，取代表架说明"每架几层、每层几位"，
     * 否则"10 层节点"容易被误读成"每架 10 层"；不一致时只报总数，不硬凑公式。 */
    {
        int layers = 0, pos = 0;
        if (uniform_layout(t, &layers, &pos) &&
            (double)layers * (double)pos * (double)t->shelfCount == (double)t->slotCount) {
            printf("  布局        : 每架 %d 层，每层 %d 位（%d 架 × %d 层 × %d 位 = %d 位）\n",
                   layers, pos, t->shelfCount, layers, pos, t->slotCount);
        } else {
            printf("  布局        : 各架层数/位数不一致（%d 架共 %d 位，逐架明细见「货架树层级结构」）\n",
                   t->shelfCount, t->slotCount);
        }
    }
    printf("  占用情况    : 已占 %d，空 %d，占用率 %.1f%%\n",
           t->occupiedCount, t->freeCount,
           (double)t->occupiedCount * 100.0 / t->slotCount);
    printf("  树节点      : %d 个（含虚拟根），树深 %d（区→架→层→位）\n",
           t->nodeCount, t->maxDepth);

    /* 内存估算：节点本体 + 孩子指针数组（按实际容量算，不猜） */
    childCapSum = sum_child_cap(t->root);
    memNodes = t->nodeCount * (int)sizeof(SNode);
    memChild = childCapSum * (int)sizeof(SNode *);
    printf("  节点内存    : sizeof(SNode)=%d 字节/节点；总计约 %d 字节"
           "（节点 %d + 孩子数组容量 %d × 指针 %d）\n",
           (int)sizeof(SNode), memNodes + memChild, memNodes,
           childCapSum, (int)sizeof(SNode *));

    peak = shelf_levelorder(t, NULL, NULL);
    printf("  层序队列峰值: %d（实测）\n", peak);
    printf("  峰值估算说明: 非递归层序遍历的队列长度不会超过「最宽一层」的节点数。\n");
    printf("                本数据最宽层是「位」层，共 %d 个节点，故峰值 = %d，\n",
           t->slotCount, t->slotCount);
    printf("                队列只需 %d 字节（%d × %d 字节指针）。\n",
           peak * (int)sizeof(SNode *), peak, (int)sizeof(SNode *));
    printf("                一般式：若 z 区、每区 s 架、每架 l 层、每层 p 位，则\n");
    printf("                最宽层 = z·s·l·p（即全部货架位数），峰值不会超过它。\n");

    printf("\n  按区明细：\n");
    printf("    ");
    cd_print_pad("区", 8);
    cd_print_pad("架数", 8);
    cd_print_pad("位数", 8);
    cd_print_pad("已占", 8);
    cd_print_pad("空位", 8);
    printf("占用率\n");
    printf("    ");
    cd_rule(8 + 8 + 8 + 8 + 8 + 10, '-');
    for (zi = 0; zi < t->root->childCount; zi++) {
        const SNode *z = t->root->child[zi];
        int slots = 0, freeSlots = 0;
        char buf[32];
        count_desc(z, NULL, &slots, &freeSlots);
        printf("    ");
        cd_print_pad(z->name, 8);
        snprintf(buf, sizeof(buf), "%d", z->childCount);
        cd_print_pad(buf, 8);
        snprintf(buf, sizeof(buf), "%d", slots);
        cd_print_pad(buf, 8);
        snprintf(buf, sizeof(buf), "%d", slots - freeSlots);
        cd_print_pad(buf, 8);
        snprintf(buf, sizeof(buf), "%d", freeSlots);
        cd_print_pad(buf, 8);
        snprintf(buf, sizeof(buf), "%.1f%%",
                 slots > 0 ? (double)(slots - freeSlots) * 100.0 / slots : 0.0);
        printf("%s\n", buf);
    }
}
