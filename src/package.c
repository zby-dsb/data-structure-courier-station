/* ===========================================================================
 * package.c —— 功能1：包裹入库管理（顺序表 + 单号哈希 + 流水队列）
 * =========================================================================== */

#include "package.h"
#include "shelf.h"   /* 功能2：入库时自动分配货架位、删除时回收 */
#include <ctype.h>

/* ============================== 文案 ============================== */
const char *pkg_status_text(PkgStatus s)
{
    switch (s) {
    case PKG_IN_STOCK: return "在库";
    case PKG_PICKED:   return "已取件";
    case PKG_REMOVED:  return "已删除";
    default:           return "未知";
    }
}

const char *op_kind_text(OpKind k)
{
    switch (k) {
    case OP_INBOUND:  return "入库";
    case OP_SHELVE:   return "上架";
    case OP_PICK:     return "取件";
    case OP_UNDO:     return "撤销";
    case OP_DELETE:   return "删除";
    case OP_MODIFY:   return "修改";
    case OP_OFFSHELF: return "下架";
    default:          return "其他";
    }
}

/* ============================ 生命周期 ============================ */
void pkg_system_init(PkgSystem *sys)
{
    sys->list.items = NULL;
    sys->list.count = 0;
    sys->list.capacity = 0;
    sys->list.holes = 0;
    id_hash_init(&sys->hash, 31);
    code_hash_init(&sys->codeHash, 31);   /* 取件码索引，桶数与单号索引相同 */
    op_queue_init(&sys->ops);
    pick_stack_init(&sys->picks);          /* T4：取件撤销栈 */
    sys->shelf = NULL;   /* 由 main 在载入货架树后挂上 */
}

void pkg_system_free(PkgSystem *sys)
{
    int i;
    for (i = 0; i < sys->list.capacity; i++) {
        if (sys->list.items[i]) {
            free(sys->list.items[i]);
            sys->list.items[i] = NULL;
        }
    }
    free(sys->list.items);
    sys->list.items = NULL;
    sys->list.count = sys->list.capacity = sys->list.holes = 0;
    id_hash_free(&sys->hash);
    id_hash_free(&sys->codeHash);
    op_queue_free(&sys->ops);
    pick_stack_free(&sys->picks);
}

/* ============================ 顺序表 ============================== */
/* 扩容策略：1.5 倍（DECISIONS D1） */
int pkg_list_push(PackageList *pl, Package *p)
{
    if (pl->count + pl->holes >= pl->capacity) {
        int oldCap = pl->capacity;
        int newCap = (oldCap == 0) ? 16 : oldCap + oldCap / 2;
        Package **tmp = (Package **)realloc(pl->items, (size_t)newCap * sizeof(Package *));
        if (!tmp) return 0;
        /* 新增槽位必须清零：否则遍历 i < capacity 时会读到野指针
         * （2026-12-07 实测：清空重建后载入数据即段错误，根因在此） */
        memset(tmp + oldCap, 0, (size_t)(newCap - oldCap) * sizeof(Package *));
        pl->items = tmp;
        pl->capacity = newCap;
    }
    /* 优先填洞，保持紧凑 */
    if (pl->holes > 0) {
        int i;
        for (i = 0; i < pl->capacity; i++) {
            if (pl->items[i] == NULL) {
                pl->items[i] = p;
                pl->holes--;
                pl->count++;
                return 1;
            }
        }
    }
    pl->items[pl->count + pl->holes] = p;
    pl->count++;
    return 1;
}

/* 删除留下的空位超过一半时压缩，避免遍历时空转 */
int pkg_list_compact(PackageList *pl)
{
    int i, w = 0;
    if (pl->holes == 0) return 0;
    for (i = 0; i < pl->capacity; i++) {
        if (pl->items[i]) pl->items[w++] = pl->items[i];
    }
    for (i = w; i < pl->capacity; i++) pl->items[i] = NULL;
    pl->holes = 0;
    return w;
}

/* ============================= 哈希表 ============================= */
static const int kPrimes[] = { 31, 61, 127, 257, 521, 1031, 2053, 4099, 8209, 16411 };
static const int kPrimeCount = (int)(sizeof(kPrimes) / sizeof(kPrimes[0]));

/* 散列函数：把键各位字符与位置混合，减小定长前缀（如 YT）造成的聚集 */
static unsigned int id_hash_func(const char *id, int bucketCount)
{
    unsigned int h = 5381u;
    int i = 0;
    while (id[i]) {
        h = h * 33u + (unsigned char)id[i];
        h ^= (unsigned int)(i + 1) * 31u;
        i++;
    }
    return h % (unsigned int)bucketCount;
}

/* 取键：同一个结构体按 keyKind 决定用单号还是取件码作键 */
static const char *hash_key(const IdHash *h, const Package *p)
{
    return (h->keyKind == HASH_KEY_CODE) ? p->pickCode : p->id;
}

int id_hash_init(IdHash *h, int bucketCount)
{
    h->bucketCount = bucketCount;
    h->buckets = (IdNode **)calloc((size_t)bucketCount, sizeof(IdNode *));
    h->size = 0;
    h->keyKind = HASH_KEY_ID;
    h->succLookups = h->succProbes = 0;
    h->failLookups = h->failProbes = 0;
    return h->buckets != NULL;
}

/* 取件码索引：桶数与单号索引一致，键换成 pickCode */
int code_hash_init(IdHash *h, int bucketCount)
{
    int ok = id_hash_init(h, bucketCount);
    h->keyKind = HASH_KEY_CODE;
    return ok;
}

void id_hash_free(IdHash *h)
{
    int i;
    if (!h->buckets) return;
    for (i = 0; i < h->bucketCount; i++) {
        IdNode *p = h->buckets[i];
        while (p) {
            IdNode *nx = p->next;
            free(p);
            p = nx;
        }
        h->buckets[i] = NULL;
    }
    free(h->buckets);
    h->buckets = NULL;
    h->bucketCount = h->size = 0;
}

/* 装填因子超过 0.7 时扩容重散列（DECISIONS D7） */
static int id_hash_grow(IdHash *h)
{
    int i, newCount = h->bucketCount;
    IdNode **newBuckets;

    for (i = 0; i < kPrimeCount; i++) {
        if (kPrimes[i] > h->bucketCount) { newCount = kPrimes[i]; break; }
    }
    if (newCount == h->bucketCount) return 1;   /* 已到最大，接受更长链 */

    newBuckets = (IdNode **)calloc((size_t)newCount, sizeof(IdNode *));
    if (!newBuckets) return 0;

    for (i = 0; i < h->bucketCount; i++) {
        IdNode *p = h->buckets[i];
        while (p) {
            IdNode *nx = p->next;
            unsigned int b = id_hash_func(hash_key(h, p->pkg), newCount);
            p->next = newBuckets[b];
            newBuckets[b] = p;
            p = nx;
        }
    }
    free(h->buckets);
    h->buckets = newBuckets;
    h->bucketCount = newCount;
    return 1;
}

int id_hash_insert(IdHash *h, Package *p)
{
    unsigned int b;
    IdNode *node;
    if (h->size * 10 >= h->bucketCount * 7) {
        if (!id_hash_grow(h)) return 0;
    }
    node = (IdNode *)malloc(sizeof(IdNode));
    if (!node) return 0;
    b = id_hash_func(hash_key(h, p), h->bucketCount);
    node->pkg = p;
    node->next = h->buckets[b];
    h->buckets[b] = node;
    h->size++;
    return 1;
}

/* 查找内核：countStat=1 时记入 ASL 统计 */
static Package *hash_find_impl(IdHash *h, const char *key, int countStat)
{
    unsigned int b;
    IdNode *p;
    long probed = 0;
    if (!h->buckets || !key) return NULL;
    b = id_hash_func(key, h->bucketCount);
    for (p = h->buckets[b]; p; p = p->next) {
        probed++;
        if (strcmp(hash_key(h, p->pkg), key) == 0) {
            if (countStat) { h->succLookups++; h->succProbes += probed; }
            return p->pkg;
        }
    }
    if (countStat) { h->failLookups++; h->failProbes += probed; }
    return NULL;
}

Package *id_hash_find(IdHash *h, const char *id)
{
    return hash_find_impl(h, id, 1);
}

Package *id_hash_peek(IdHash *h, const char *id)
{
    return hash_find_impl(h, id, 0);
}

int id_hash_remove(IdHash *h, const char *key)
{
    unsigned int b;
    IdNode *p, *prev = NULL;
    if (!h->buckets || !key) return 0;
    b = id_hash_func(key, h->bucketCount);
    for (p = h->buckets[b]; p; prev = p, p = p->next) {
        if (strcmp(hash_key(h, p->pkg), key) == 0) {
            if (prev) prev->next = p->next;
            else h->buckets[b] = p->next;
            free(p);
            h->size--;
            return 1;
        }
    }
    return 0;
}

/* -------- 取件码索引：与单号索引共用上面的实现，只是换个键字段 -------- */
Package *code_hash_find(IdHash *h, const char *pickCode)
{
    return hash_find_impl(h, pickCode, 1);
}

Package *code_hash_peek(IdHash *h, const char *pickCode)
{
    return hash_find_impl(h, pickCode, 0);
}

int code_hash_remove(IdHash *h, const char *pickCode)
{
    return id_hash_remove(h, pickCode);
}

/* 按记录指针摘节点：取件码重复时，按键删可能删掉链上另一条同名记录，
 * 留下指向已释放内存的节点（下次查询就踩野指针）。 */
int code_hash_remove_pkg(IdHash *h, Package *p)
{
    unsigned int b;
    IdNode *n, *prev = NULL;

    if (!h->buckets || !p || p->pickCode[0] == '\0') return 0;
    b = id_hash_func(p->pickCode, h->bucketCount);
    for (n = h->buckets[b]; n; prev = n, n = n->next) {
        if (n->pkg == p) {
            if (prev) prev->next = n->next;
            else h->buckets[b] = n->next;
            free(n);
            h->size--;
            return 1;
        }
    }
    return 0;
}

/* ============================ 操作流水 ============================ */
void op_queue_init(OpQueue *q)
{
    q->items = NULL;
    q->head = q->tail = q->count = q->capacity = 0;
    q->seqGen = 0;
}

void op_queue_free(OpQueue *q)
{
    free(q->items);
    q->items = NULL;
    q->head = q->tail = q->count = q->capacity = 0;
}

static int op_queue_grow(OpQueue *q)
{
    int newCap = (q->capacity == 0) ? 32 : q->capacity * 2;
    Operation *tmp = (Operation *)malloc((size_t)newCap * sizeof(Operation));
    int i;
    if (!tmp) return 0;
    for (i = 0; i < q->count; i++) {
        tmp[i] = q->items[(q->head + i) % q->capacity];
    }
    free(q->items);
    q->items = tmp;
    q->capacity = newCap;
    q->head = 0;
    q->tail = q->count;
    return 1;
}

int op_queue_push(OpQueue *q, OpKind kind, const char *id,
                  const char *slot, const char *note)
{
    Operation *op;
    if (q->count == q->capacity) {
        if (!op_queue_grow(q)) return 0;
    }
    op = &q->items[q->tail];
    q->seqGen++;
    op->seq = q->seqGen;
    op->kind = kind;
    snprintf(op->id, sizeof(op->id), "%s", id ? id : "-");
    snprintf(op->slot, sizeof(op->slot), "%s", (slot && slot[0]) ? slot : "-");
    snprintf(op->note, sizeof(op->note), "%s", note ? note : "");
    q->tail = (q->tail + 1) % q->capacity;
    q->count++;
    return 1;
}

void op_queue_print(const OpQueue *q, const char *title, int inboundOnly)
{
    int i, shown = 0;
    int wSeq = 7, wKind = 9, wId = 15, wSlot = 13, wNote = 22;

    /* 先扫一遍算列宽，避免备注（楼栋名）一长就顶歪整行 */
    for (i = 0; i < q->count; i++) {
        const Operation *op = &q->items[(q->head + i) % q->capacity];
        int w;
        if (inboundOnly && op->kind != OP_INBOUND) continue;
        w = cd_disp_width(op->id);   if (w + 1 > wId)   wId = w + 1;
        w = cd_disp_width(op->slot); if (w + 1 > wSlot) wSlot = w + 1;
        w = cd_disp_width(op->note); if (w + 1 > wNote) wNote = w + 1;
    }

    printf("\n%s（共 %d 条%s）：\n", title ? title : "操作流水", q->count,
           inboundOnly ? "，仅列入库" : "");
    printf("  ");
    cd_print_pad("序号", wSeq);
    cd_print_pad("类型", wKind);
    cd_print_pad("单号", wId);
    cd_print_pad("货架位", wSlot);
    cd_print_pad("备注", wNote);
    printf("\n");
    printf("  ");
    cd_rule(wSeq + wKind + wId + wSlot + wNote, '-');
    for (i = 0; i < q->count; i++) {
        const Operation *op = &q->items[(q->head + i) % q->capacity];
        char seqBuf[16];
        if (inboundOnly && op->kind != OP_INBOUND) continue;
        snprintf(seqBuf, sizeof(seqBuf), "#%03d", op->seq);
        printf("  ");
        cd_print_pad(seqBuf, wSeq);
        cd_print_pad(op_kind_text(op->kind), wKind);
        cd_print_pad(op->id, wId);
        cd_print_pad(op->slot, wSlot);
        cd_print_pad(op->note, wNote);
        printf("\n");
        shown++;
    }
    if (shown == 0) printf("  （无记录）\n");
}

/* ============================ 撤销栈（T4） ============================ */
/* 顺序栈：栈顶就是 items[depth-1]。所有操作 O(1)，满时 2 倍扩容。 */

void pick_stack_init(PickStack *s)
{
    s->items = NULL;
    s->depth = 0;
    s->cap = 0;
    s->peak = 0;
    s->pushes = 0;
    s->pops = 0;
}

void pick_stack_free(PickStack *s)
{
    free(s->items);
    s->items = NULL;
    s->depth = 0;
    s->cap = 0;
}

static int pick_stack_grow(PickStack *s)
{
    int newCap = (s->cap == 0) ? PICK_STACK_INIT : s->cap * 2;
    PickRecord *p;
    if (newCap <= s->cap) return 0;
    p = (PickRecord *)realloc(s->items, (size_t)newCap * sizeof(PickRecord));
    if (!p) return 0;
    s->items = p;
    s->cap = newCap;
    return 1;
}

int pick_stack_push(PickStack *s, const PickRecord *r)
{
    if (!s || !r) return 0;
    if (s->depth >= s->cap && !pick_stack_grow(s)) return 0;
    s->items[s->depth++] = *r;
    s->pushes++;
    if (s->depth > s->peak) s->peak = s->depth;
    return 1;
}

int pick_stack_pop(PickStack *s, PickRecord *out)
{
    if (!s || s->depth == 0) return 0;
    s->depth--;
    if (out) *out = s->items[s->depth];
    s->pops++;
    return 1;
}

int pick_stack_peek(const PickStack *s, PickRecord *out)
{
    if (!s || s->depth == 0) return 0;
    if (out) *out = s->items[s->depth - 1];
    return 1;
}

int pick_stack_depth(const PickStack *s)
{
    return s ? s->depth : 0;
}

void pick_stack_print(const PickStack *s, const char *title)
{
    int i;
    if (title) cd_title(title);
    printf(" 栈深 %d（历史峰值 %d，累计压入 %ld / 弹出 %ld）\n",
           s->depth, s->peak, s->pushes, s->pops);
    if (s->depth == 0) {
        printf("  （空栈：没有可取件后待撤销的记录）\n");
        return;
    }
    for (i = s->depth - 1; i >= 0; i--) {
        const PickRecord *r = &s->items[i];
        printf("  %s[%d] ", (i == s->depth - 1) ? "栈顶→" : "     ", s->depth - i);
        cd_print_pad(r->id, 14);
        printf(" 原货架位 ");
        cd_print_pad(strcmp(r->slot, "-") == 0 ? "-" : r->slot, 12);
        printf(" 原状态 %s\n", pkg_status_text(r->status));
    }
    printf("   栈底\n");
}

/* ============================ 业务操作 ============================ */
/* 把指针从顺序表里摘掉（只在入库失败回滚时用；删除走 pkg_remove 的完整流程） */
static void list_drop_ptr(PkgSystem *sys, Package *p)
{
    int i;
    for (i = 0; i < sys->list.capacity; i++) {
        if (sys->list.items[i] == p) { sys->list.items[i] = NULL; sys->list.holes++; break; }
    }
    sys->list.count--;
}

ErrorCode pkg_add(PkgSystem *sys, Package *pkg)
{
    Package *p;
    if (!pkg || pkg->id[0] == '\0') return ERR_EMPTY_KEY;
    if (id_hash_peek(&sys->hash, pkg->id)) return ERR_DUP_KEY;

    p = (Package *)malloc(sizeof(Package));
    if (!p) return ERR_NO_MEMORY;
    *p = *pkg;

    if (!pkg_list_push(&sys->list, p)) { free(p); return ERR_NO_MEMORY; }
    if (!id_hash_insert(&sys->hash, p)) {
        list_drop_ptr(sys, p);
        free(p);
        return ERR_NO_MEMORY;
    }
    /* 取件码索引：任务书功能2 要求「取件码 → 货架位」用哈希表映射。
     * 取件码由文件给定、不允许程序改写，所以入库时建索引即可，无需再同步。
     * 取件码为空时不建索引（避免空键把查询搅乱）。 */
    if (p->pickCode[0] != '\0' && !id_hash_insert(&sys->codeHash, p)) {
        id_hash_remove(&sys->hash, p->id);
        list_drop_ptr(sys, p);
        free(p);
        return ERR_NO_MEMORY;
    }

    /* 功能2 接入点：入库即上架。
     * 1) 货架文件里如果已经把这个单号挂在某个位上（运营中数据），沿用它；
     * 2) 否则按"前序第一个空位"分配（首次适应）；
     * 3) 没挂货架树或已满，则保持 "-" 待上架，由调用方提示。 */
    if (sys->shelf && strcmp(p->slot, "-") == 0) {
        char code[SLOT_CODE_LEN];
        int placed = 0;
        if (shelf_find_by_pkg(sys->shelf, p->id, code, sizeof(code))) {
            placed = 1;
        } else if (shelf_place_first(sys->shelf, p->id, code, sizeof(code))) {
            placed = 1;
        }
        if (placed) {
            snprintf(p->slot, sizeof(p->slot), "%s", code);
            snprintf(pkg->slot, sizeof(pkg->slot), "%s", code);   /* 回填给调用方，流水要用 */
        }
    }
    return ERR_OK;
}

Package *pkg_find(PkgSystem *sys, const char *id)
{
    return id_hash_find(&sys->hash, id);
}

Package *pkg_find_by_code(PkgSystem *sys, const char *pickCode)
{
    return code_hash_find(&sys->codeHash, pickCode);
}

ErrorCode pkg_remove(PkgSystem *sys, const char *id, Package *backup)
{
    Package *p = id_hash_find(&sys->hash, id);
    int i;
    if (!p) return ERR_NOT_FOUND;
    if (p->status == PKG_PICKED) return ERR_STATE;   /* 已取件不允许直接删除 */

    if (backup) *backup = *p;

    /* 功能2：删除包裹必须同时释放货架位，否则树里留着一个指向已删记录的"幽灵单号" */
    if (sys->shelf && strcmp(p->slot, "-") != 0) {
        shelf_detach(sys->shelf, p->slot, NULL, 0);
    }

    id_hash_remove(&sys->hash, id);
    if (p->pickCode[0] != '\0') code_hash_remove_pkg(&sys->codeHash, p);
    for (i = 0; i < sys->list.capacity; i++) {
        if (sys->list.items[i] == p) {
            sys->list.items[i] = NULL;
            sys->list.holes++;
            sys->list.count--;
            break;
        }
    }
    free(p);
    if (sys->list.holes > 16 && sys->list.holes * 2 > sys->list.capacity) {
        pkg_list_compact(&sys->list);
    }
    return ERR_OK;
}

/* field: 1 收件人  2 宿舍楼  3 重量  4 加急标志 */
ErrorCode pkg_modify_field(PkgSystem *sys, const char *id, int field,
                           const char *newValue, char *msg, size_t msgCap)
{
    Package *p = id_hash_find(&sys->hash, id);
    char oldv[64] = "";
    if (!p) return ERR_NOT_FOUND;
    if (p->status != PKG_IN_STOCK) return ERR_STATE;

    switch (field) {
    case 1:
        if (!newValue || !newValue[0]) return ERR_FIELD_MISSING;
        /* 不长度校验就会 snprintf 硬截断；截到汉字中间会切出非法 UTF-8 字节，
         * 控制台显示乱码、列宽计算跟着错（2026-12-07 实测，见 DEBUG_LOG 第 5 条） */
        if (strlen(newValue) >= sizeof(p->receiver)) return ERR_FIELD_LONG;
        snprintf(oldv, sizeof(oldv), "%s", p->receiver);
        snprintf(p->receiver, sizeof(p->receiver), "%s", newValue);
        break;
    case 2:
        if (!newValue || !newValue[0]) return ERR_FIELD_MISSING;
        if (strlen(newValue) >= sizeof(p->building)) return ERR_FIELD_LONG;
        snprintf(oldv, sizeof(oldv), "%s", p->building);
        snprintf(p->building, sizeof(p->building), "%s", newValue);
        break;
    case 3: {
        double w;
        if (!cd_parse_double(newValue, &w)) return ERR_NUM_FORMAT;
        if (w <= 0.0 || w > PKG_WEIGHT_MAX) return ERR_NUM_RANGE;
        snprintf(oldv, sizeof(oldv), "%.2f", p->weight);
        p->weight = w;
        break;
    }
    case 4: {
        int u;
        if (!cd_parse_int(newValue, &u)) return ERR_FLAG_FORMAT;
        if (u != 0 && u != 1) return ERR_FLAG_FORMAT;
        snprintf(oldv, sizeof(oldv), "%d", p->urgent);
        p->urgent = u;
        break;
    }
    default:
        return ERR_NUM_RANGE;
    }
    if (msg) snprintf(msg, msgCap, "字段%d: %s -> %s", field, oldv, newValue ? newValue : "");
    op_queue_push(&sys->ops, OP_MODIFY, p->id, p->slot, "按单号修改");
    return ERR_OK;
}

/* ---------------------- T4：取件 / 撤销取件 ---------------------- */
ErrorCode pkg_pick(PkgSystem *sys, const char *id, PickRecord *rec,
                   char *msg, size_t msgCap)
{
    Package *p;
    PickRecord r;
    SNode *sn;

    if (!sys || !id || id[0] == '\0') return ERR_EMPTY_KEY;
    if (msg && msgCap > 0) msg[0] = '\0';
    p = id_hash_find(&sys->hash, id);
    if (!p) return ERR_NOT_FOUND;
    if (p->status != PKG_IN_STOCK) {
        if (msg) snprintf(msg, msgCap, "该包裹当前状态为「%s」，只有「在库」才能取件",
                          pkg_status_text(p->status));
        return ERR_STATE;
    }

    /* 摘链前的校验：这个位必须确实挂着本单号。
     * 若表与树本来就不一致（例如外部改过数据），这里宁可报错，
     * 也不"凭空摘掉一个位"，把错误留在原处等自检命令暴露出来。 */
    if (sys->shelf && strcmp(p->slot, "-") != 0) {
        sn = shelf_find_slot(sys->shelf, p->slot);
        if (!sn) {
            if (msg) snprintf(msg, msgCap,
                              "记录的货架位 %s 在货架树中不存在，无法摘链（请先运行一致性自检）",
                              p->slot);
            return ERR_NOT_FOUND;
        }
        if (!sn->occupied || strcmp(sn->pkgId, p->id) != 0) {
            if (msg) snprintf(msg, msgCap,
                              "货架位 %s 挂的是「%s」，与该包裹记录不一致，无法摘链（请先运行一致性自检）",
                              p->slot, sn->occupied ? sn->pkgId : "空");
            return ERR_STATE;
        }
    }

    /* 先压栈再动数据：压栈失败时数据一个字节都没改，不需要回滚 */
    snprintf(r.id, sizeof(r.id), "%.*s", (int)sizeof(r.id) - 1, p->id);
    snprintf(r.slot, sizeof(r.slot), "%.*s", (int)sizeof(r.slot) - 1, p->slot);
    r.status = p->status;
    if (!pick_stack_push(&sys->picks, &r)) return ERR_NO_MEMORY;

    if (sys->shelf && strcmp(p->slot, "-") != 0) {
        if (shelf_detach(sys->shelf, p->slot, NULL, 0) != ERR_OK) {
            pick_stack_pop(&sys->picks, NULL);   /* 退回刚压的那条，保持栈与数据同步 */
            return ERR_STATE;
        }
    }

    p->status = PKG_PICKED;
    snprintf(p->slot, sizeof(p->slot), "-");     /* 位已释放，记录里不再挂着它 */
    /* 流水里仍记原货架位：事后查"这个件原来放哪儿"要靠它，撤销栈里的同名字段
     * 只服务于"退出栈后立刻还原"，两者不要混为一谈 */
    op_queue_push(&sys->ops, OP_PICK, p->id, r.slot, "取件（可撤销）");

    if (rec) *rec = r;
    if (msg) {
        if (strcmp(r.slot, "-") == 0)
            snprintf(msg, msgCap, "单号 %s 已取件（原本未上架，撤销后状态回「%s」）",
                     p->id, pkg_status_text(r.status));
        else
            snprintf(msg, msgCap, "单号 %s 已取件，原货架位 %s 已释放（撤销可原样挂回）",
                     p->id, r.slot);
    }
    return ERR_OK;
}

ErrorCode pkg_undo_pick(PkgSystem *sys, PickRecord *rec, char *msg, size_t msgCap)
{
    PickRecord r;
    Package *p;
    SNode *sn;
    int hasSlot;

    if (!sys) return ERR_STATE;
    if (msg && msgCap > 0) msg[0] = '\0';
    /* 只"看"栈顶不动栈：后面任何一步校验不过都原样返回，让用户先处理占位再重试。
     * 若先弹出再校验，失败后就得把记录塞回去，一旦塞回顺序出错，
     * 撤销顺序（LIFO）就乱了。 */
    if (!pick_stack_peek(&sys->picks, &r)) return ERR_EMPTY_STACK;

    p = id_hash_find(&sys->hash, r.id);
    if (!p) {
        if (msg) snprintf(msg, msgCap, "单号 %s 已不在包裹表中（悬空记录）", r.id);
        return ERR_NOT_FOUND;              /* 记录已不在（删除有状态保护，这里兜底） */
    }
    if (p->status != PKG_PICKED) {
        if (msg) snprintf(msg, msgCap, "单号 %s 当前状态为「%s」，不是「已取件」",
                          r.id, pkg_status_text(p->status));
        return ERR_STATE;
    }

    hasSlot = (strcmp(r.slot, "-") != 0);
    if (hasSlot) {
        if (!sys->shelf) {
            if (msg) snprintf(msg, msgCap, "货架树未挂载，无法还原货架位 %s", r.slot);
            return ERR_STATE;
        }
        sn = shelf_find_slot(sys->shelf, r.slot);
        if (!sn) {
            if (msg) snprintf(msg, msgCap, "原货架位 %s 在货架树中已不存在", r.slot);
            return ERR_NOT_FOUND;
        }
        if (sn->occupied) {                /* 已被别人占：不覆盖，栈不弹 */
            if (msg) snprintf(msg, msgCap, "原货架位 %s 已被 %s 占用，不覆盖别人的件",
                              r.slot, sn->pkgId);
            return ERR_BUSY;
        }
    }

    if (hasSlot && shelf_attach(sys->shelf, r.slot, r.id) != ERR_OK) {
        if (msg) snprintf(msg, msgCap, "把单号 %s 挂回货架位 %s 失败", r.id, r.slot);
        return ERR_BUSY;
    }

    p->status = r.status;
    snprintf(p->slot, sizeof(p->slot), "%.*s", (int)sizeof(p->slot) - 1, r.slot);
    pick_stack_pop(&sys->picks, NULL);
    op_queue_push(&sys->ops, OP_UNDO, p->id, r.slot, "撤销取件");

    if (rec) *rec = r;
    if (msg) {
        if (hasSlot)
            snprintf(msg, msgCap, "单号 %s 已恢复为「%s」，并挂回原货架位 %s",
                     p->id, pkg_status_text(r.status), r.slot);
        else
            snprintf(msg, msgCap, "单号 %s 已恢复为「%s」（原本未上架，货架位仍为「-」）",
                     p->id, pkg_status_text(r.status));
    }
    return ERR_OK;
}

/* ============================== 载入 ============================== */
/* 字段顺序：单号 取件码 收件人 宿舍楼 重量 加急标志 入库时间
 * 容错：字段数 > 7 时，把第 3 段到倒数第 5 段合并为收件人（容许名字含空格） */
ErrorCode pkg_load_file(PkgSystem *sys, const char *path, LoadStats *st)
{
    char *text = NULL;
    char **lines;
    int lineCount = 0, i;
    int unshelved = 0;
    char realPath[512];

    if (cd_file_to_text(path, &text) != 0) return ERR_FILE_OPEN;
    snprintf(realPath, sizeof(realPath), "%s", path);
    lines = cd_split_lines(text, &lineCount);
    if (!lines) { free(text); return ERR_NO_MEMORY; }

    for (i = 0; i < lineCount; i++) {
        char *line = lines[i];
        char *fields[40];
        int n;
        Package pkg;

        cd_trim(line);
        if (line[0] == '\0' || line[0] == '#') { if (st) st->comments++; continue; }
        if (st) st->scanned++;

        n = cd_split(line, fields, 40);
        if (n < 7) {
            report_line(realPath, i + 1, ERR_FIELD_MISSING, NULL, st);
            continue;
        }

        memset(&pkg, 0, sizeof(pkg));

        /* 头部固定 2 段 */
        if (strlen(fields[0]) >= PKG_ID_LEN || strlen(fields[1]) >= PKG_CODE_LEN) {
            report_line(realPath, i + 1, ERR_FIELD_LONG, "单号或取件码过长", st);
            continue;
        }
        snprintf(pkg.id, sizeof(pkg.id), "%s", fields[0]);
        snprintf(pkg.pickCode, sizeof(pkg.pickCode), "%s", fields[1]);
        if (pkg.pickCode[0] == '\0') {
            report_line(realPath, i + 1, ERR_EMPTY_KEY, "取件码为空", st);
            continue;
        }

        /* 尾部固定 3 段：重量 / 加急 / 时间 */
        snprintf(pkg.inTime, sizeof(pkg.inTime), "%s", fields[n - 1]);

        if (!cd_parse_double(fields[n - 3], &pkg.weight)) {
            report_line(realPath, i + 1, ERR_NUM_FORMAT, fields[n - 3], st);
            continue;
        }
        if (pkg.weight <= 0.0 || pkg.weight > PKG_WEIGHT_MAX) {
            report_line(realPath, i + 1, ERR_NUM_RANGE, "重量须在 0~1000 kg 内", st);
            continue;
        }
        if (!cd_parse_int(fields[n - 2], &pkg.urgent) ||
            (pkg.urgent != 0 && pkg.urgent != 1)) {
            report_line(realPath, i + 1, ERR_FLAG_FORMAT, fields[n - 2], st);
            continue;
        }
        if (!cd_parse_time12(pkg.inTime)) {
            report_line(realPath, i + 1, ERR_TIME_FORMAT, pkg.inTime, st);
            continue;
        }

        /* 楼栋：倒数第 4 段 */
        if (strlen(fields[n - 4]) >= PKG_BLDG_LEN) {
            report_line(realPath, i + 1, ERR_FIELD_LONG, "宿舍楼名过长", st);
            continue;
        }
        snprintf(pkg.building, sizeof(pkg.building), "%s", fields[n - 4]);

        /* 收件人：第 3 段 .. 倒数第 5 段（可能多段，合并） */
        {
            char nameBuf[128] = "";
            int k;
            size_t used = 0;
            for (k = 2; k <= n - 5; k++) {
                size_t need = strlen(fields[k]);
                if (used + need + 2 >= sizeof(nameBuf)) break;
                if (used) { nameBuf[used++] = ' '; nameBuf[used] = '\0'; }
                memcpy(nameBuf + used, fields[k], need + 1);
                used += need;
            }
            if (nameBuf[0] == '\0') {
                report_line(realPath, i + 1, ERR_FIELD_MISSING, "收件人为空", st);
                continue;
            }
            if (strlen(nameBuf) >= PKG_NAME_LEN) {
                report_line(realPath, i + 1, ERR_FIELD_LONG, "收件人过长", st);
                continue;
            }
            snprintf(pkg.receiver, sizeof(pkg.receiver), "%.*s", (int)sizeof(pkg.receiver) - 1, nameBuf);
            if (n > 7 && st) {
                printf("  [警告] 第%d行: 字段数 %d > 7，已把多余段并入收件人（%s）\n",
                       i + 1, n, nameBuf);
                st->warned++;
            }
        }

        if (pkg.id[0] == '\0') {
            report_line(realPath, i + 1, ERR_EMPTY_KEY, NULL, st);
            continue;
        }

        snprintf(pkg.slot, sizeof(pkg.slot), "-");      /* 待上架，由功能2 分配 */
        pkg.status = PKG_IN_STOCK;

        {
            ErrorCode ec;
            /* 取件码重复不拒绝入库（业务上仍可能发生），但要提示：按取件码
             * 查货架位时只能命中先入库的那一条，现场核对时要知道。 */
            if (code_hash_peek(&sys->codeHash, pkg.pickCode)) {
                printf("  [警告] 第%d行: 取件码 %s 与已有包裹重复，按取件码查询只会命中先入库的一条\n",
                       i + 1, pkg.pickCode);
                if (st) st->warned++;
            }
            ec = pkg_add(sys, &pkg);
            if (ec == ERR_DUP_KEY) {
                report_line(realPath, i + 1, ERR_DUP_KEY, pkg.id, st);
                continue;
            }
            if (ec != ERR_OK) {
                report_line(realPath, i + 1, ec, NULL, st);
                continue;
            }
        }

        if (st) st->loaded++;
        if (strcmp(pkg.slot, "-") == 0) unshelved++;
        op_queue_push(&sys->ops, OP_INBOUND, pkg.id, pkg.slot, pkg.building);
    }

    free(lines);
    free(text);
    if (unshelved > 0) {
        printf("  [警告] %d 条包裹未能分配货架位（货架已满或尚未载入货架数据），状态为待上架。\n",
               unshelved);
    }
    return ERR_OK;
}

/* ============================== 输出 ============================== */
#define COL_IDX_MIN     7
#define COL_ID_MIN      15
#define COL_CODE_MIN    9
#define COL_NAME_MIN    12
#define COL_BLDG_MIN    12
#define COL_WEIGHT      8    /* 数字右对齐，固定 */
#define COL_URGENT_MIN  6
#define COL_TIME        15   /* YYYYMMDDHHMM 定长 12，留 3 列余量 */
#define COL_SLOT_MIN    13
#define COL_STATUS_MIN  9

void pkg_cols_init(PkgCols *c, const PkgSystem *sys)
{
    int i;
    if (!c) return;
    c->idx = COL_IDX_MIN;   c->id = COL_ID_MIN;     c->code = COL_CODE_MIN;
    c->name = COL_NAME_MIN; c->bldg = COL_BLDG_MIN; c->weight = COL_WEIGHT;
    c->urgent = COL_URGENT_MIN; c->time = COL_TIME;
    c->slot = COL_SLOT_MIN; c->status = COL_STATUS_MIN;
    if (!sys) return;

    for (i = 0; i < sys->list.capacity; i++) {
        const Package *p = sys->list.items[i];
        int w;
        if (!p) continue;
        /* 列宽 = max(表头/最小值, 本批最长内容 + 1)，多的这 1 列是列间距，
         * 否则最长的那条记录会和右邻列贴在一起 */
        w = cd_disp_width(p->id);       if (w + 1 > c->id)     c->id = w + 1;
        w = cd_disp_width(p->pickCode); if (w + 1 > c->code)   c->code = w + 1;
        w = cd_disp_width(p->receiver); if (w + 1 > c->name)   c->name = w + 1;
        w = cd_disp_width(p->building); if (w + 1 > c->bldg)   c->bldg = w + 1;
        w = cd_disp_width(strcmp(p->slot, "-") == 0 ? "待上架" : p->slot);
        if (w + 1 > c->slot) c->slot = w + 1;
        w = cd_disp_width(pkg_status_text(p->status));
        if (w > c->status) c->status = w;
    }
}

void pkg_print_header(const PkgCols *c)
{
    printf("  ");
    cd_print_pad("序号", c->idx);
    cd_print_pad("单号", c->id);
    cd_print_pad("取件码", c->code);
    cd_print_pad("收件人", c->name);
    cd_print_pad("宿舍楼", c->bldg);
    cd_print_pad_r("重量", c->weight);
    printf(" ");
    cd_print_pad("加急", c->urgent);
    cd_print_pad("入库时间", c->time);
    cd_print_pad("货架位", c->slot);
    cd_print_pad("状态", c->status);
    printf("\n  ");
    /* 上面的 "  " 已占 2 列，所以分隔线长度 = 各列宽度之和 */
    cd_rule(c->idx + c->id + c->code + c->name + c->bldg + c->weight
            + 1 + c->urgent + c->time + c->slot + c->status, '-');
}

void pkg_print_one(const Package *p, int index, const PkgCols *c)
{
    char buf[32];
    printf("  ");
    snprintf(buf, sizeof(buf), "%d", index);
    cd_print_pad(buf, c->idx);
    cd_print_pad(p->id, c->id);
    cd_print_pad(p->pickCode, c->code);
    cd_print_pad(p->receiver, c->name);
    cd_print_pad(p->building, c->bldg);
    snprintf(buf, sizeof(buf), "%.2f", p->weight);
    cd_print_pad_r(buf, c->weight);
    printf(" ");
    cd_print_pad(p->urgent ? "是" : "否", c->urgent);
    cd_print_pad(p->inTime, c->time);
    cd_print_pad(strcmp(p->slot, "-") == 0 ? "待上架" : p->slot, c->slot);
    cd_print_pad(pkg_status_text(p->status), c->status);
    printf("\n");
}

void pkg_print_all(const PkgSystem *sys)
{
    int i, shown = 0;
    PkgCols cols;
    pkg_cols_init(&cols, sys);
    printf("\n包裹清单（共 %d 条）：\n", sys->list.count);
    pkg_print_header(&cols);
    for (i = 0; i < sys->list.capacity; i++) {
        if (sys->list.items[i]) {
            pkg_print_one(sys->list.items[i], ++shown, &cols);
        }
    }
    if (shown == 0) printf("  （暂无包裹记录）\n");
}

/* 单个索引的 ASL 实测：对全部记录各查一次（成功），再对 4000 个不存在的键各查一次（失败）。
 * codeMode=1 时键是取件码，探针用 "Z"+4 位数字（4 位纯数字的取件码不可能与之相同），
 * 并用 peek 先排除"恰好命中真实键"的探针，避免把成功查找混进失败统计。 */
static void hash_perf_one(IdHash *h, const PackageList *list, int codeMode)
{
    int i, b, maxChain = 0, emptyBuckets = 0;
    long sL0, sP0, fL0, fP0, failN;

    sL0 = h->succLookups; sP0 = h->succProbes;
    fL0 = h->failLookups; fP0 = h->failProbes;

    for (b = 0; b < h->bucketCount; b++) {
        int len = 0;
        IdNode *p = h->buckets[b];
        while (p) { len++; p = p->next; }
        if (len > maxChain) maxChain = len;
        if (len == 0) emptyBuckets++;
    }

    /* 成功查找：每条记录查一次 */
    for (i = 0; i < list->capacity; i++) {
        Package *p = list->items[i];
        if (!p) continue;
        if (codeMode) {
            if (p->pickCode[0]) code_hash_find(h, p->pickCode);
        } else {
            id_hash_find(h, p->id);
        }
    }

    /* 失败查找：4000 个伪随机键。
     * 2026-12-07 实测：原来固定用 "ZZ000000"~"ZZ000019" 这 20 个探针，它们会扎堆
     * 落到少数桶上（31 桶时平均命中链长 1.00，而理论值 α=0.65；换 61 桶又掉到 0.10），
     * 取样偏差让数据不可信。随机大样本才会收敛到装填因子 α。 */
    {
        unsigned int seed = 20261207u;
        for (i = 0; i < 4000; i++) {
            char probe[16];
            int k;
            if (codeMode) {
                probe[0] = 'Z';
                for (k = 0; k < 4; k++) {
                    seed = seed * 1103515245u + 12345u;
                    probe[1 + k] = (char)('0' + (int)((seed >> 16) % 10u));
                }
                probe[5] = '\0';
                if (code_hash_peek(h, probe)) continue;   /* 恰好是真实键，跳过 */
                code_hash_find(h, probe);
            } else {
                probe[0] = 'Z'; probe[1] = 'Z';
                for (k = 0; k < 10; k++) {
                    seed = seed * 1103515245u + 12345u;
                    probe[2 + k] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[(seed >> 16) % 36u];
                }
                probe[12] = '\0';
                if (id_hash_peek(h, probe)) continue;
                id_hash_find(h, probe);
            }
        }
    }

    failN = h->failLookups - fL0;
    printf("\n【%s性能自测】\n", codeMode ? "取件码哈希表（取件码 → 货架位）" : "单号哈希表");
    printf("  桶数            : %d（空桶 %d 个，最长链 %d）\n", h->bucketCount, emptyBuckets, maxChain);
    printf("  装填因子 α      : %.2f（%d / %d）\n",
           (double)h->size / h->bucketCount, h->size, h->bucketCount);
    if (h->succLookups > sL0) {
        printf("  成功查找 ASL    : %.2f（%ld 次查找，总比较 %ld 次）\n",
               (double)(h->succProbes - sP0) / (h->succLookups - sL0),
               h->succLookups - sL0, h->succProbes - sP0);
    }
    if (failN > 0) {
        printf("  失败查找 ASL    : %.2f（%ld 次随机探针，理论值约等于 α=%.2f）\n",
               (double)(h->failProbes - fP0) / (double)failN, failN,
               (double)h->size / h->bucketCount);
    }
}

/* 这是报告 §4.3「功能1 查找复杂度」与 §2.2「哈希表 ADT」的实测数据来源。 */
void pkg_print_hash_perf(PkgSystem *sys)
{
    hash_perf_one(&sys->hash, &sys->list, 0);
    hash_perf_one(&sys->codeHash, &sys->list, 1);
    printf("\n  对照：顺序查找   : 成功 ASL = (n+1)/2 = %.1f（n = %d）\n",
           (double)(sys->list.count + 1) / 2.0, sys->list.count);
}

void pkg_print_summary(const PkgSystem *sys)
{
    int i, urgent = 0, shelved = 0, picked = 0;
    double totalW = 0.0, maxW = 0.0;
    int  bldgCount = 0;
    char bldgs[64][PKG_BLDG_LEN];

    for (i = 0; i < sys->list.capacity; i++) {
        Package *p = sys->list.items[i];
        int k, found = 0;
        if (!p) continue;
        if (p->urgent) urgent++;
        if (p->status == PKG_PICKED) picked++;
        if (strcmp(p->slot, "-") != 0) shelved++;
        totalW += p->weight;
        if (p->weight > maxW) maxW = p->weight;
        for (k = 0; k < bldgCount; k++) {
            if (strcmp(bldgs[k], p->building) == 0) { found = 1; break; }
        }
        if (!found && bldgCount < 64) {
            snprintf(bldgs[bldgCount], PKG_BLDG_LEN, "%s", p->building);
            bldgCount++;
        }
    }

    printf("\n【数据规模摘要】\n");
    printf("  包裹总数      : %d 条\n", sys->list.count);
    printf("  加急件        : %d 条（普通件 %d 条）\n", urgent, sys->list.count - urgent);
    printf("  已上架        : %d 条（未上架 %d 条）\n", shelved, sys->list.count - shelved);
    printf("  已取件        : %d 条\n", picked);
    printf("  涉及宿舍楼    : %d 个\n", bldgCount);
    if (sys->list.count > 0) {
        printf("  平均重量      : %.2f kg（最大 %.2f kg）\n", totalW / sys->list.count, maxW);
    }
    printf("  单号哈希表    : 桶数 %d，记录 %d 条，装填因子 %.2f\n",
           sys->hash.bucketCount, sys->hash.size,
           sys->hash.bucketCount > 0 ? (double)sys->hash.size / sys->hash.bucketCount : 0.0);
    printf("  取件码哈希表  : 桶数 %d，记录 %d 条，装填因子 %.2f（取件码 → 货架位）\n",
           sys->codeHash.bucketCount, sys->codeHash.size,
           sys->codeHash.bucketCount > 0
               ? (double)sys->codeHash.size / sys->codeHash.bucketCount : 0.0);
    printf("  操作流水      : %d 条\n", sys->ops.count);
}
