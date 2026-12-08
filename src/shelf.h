/* ===========================================================================
 * shelf.h —— 功能2：货架位管理
 *
 * 数据结构（对应报告 §2.2「树」一节）：
 *   货架树 ShelfTree —— 孩子表示法（每个节点的孩子存在动态数组里）
 *     root(虚拟根)
 *       └ 区 A/B
 *           └ 架 A-01/A-02/A-03…
 *               └ 层 1/2
 *                   └ 位 01..05        <- 叶子，四级编码 A-01-1-05
 *
 *   选型理由见 DECISIONS.md 的 D2：
 *     本树是"定长多叉树"，各层孩子数固定且很小（区 ≤5、架 ≤5、层 ≤4、位 ≤9），
 *     用孩子动态数组比"孩子链表"少一半指针、且能按下标随机访问，
 *     遍历 50 个叶子时没有链表那种指针追逐。
 *
 *   队列 SQueue —— 层序遍历用（循环队列，动态扩容，记录峰值）
 *     层序遍历必须"非递归"，队列是它的必要辅助结构。
 *
 * 编码规则（四级，与任务书一致）：
 *     区-架号-层号-位号   例：A-03-2-05
 *     区 1~2 字节、架号 ≤3、层号 ≤2、位号 ≤3，保证整串 ≤15 字节（PKG_SLOT_LEN=16）。
 * =========================================================================== */

#ifndef CD_SHELF_H
#define CD_SHELF_H

#include "common.h"
#include "package.h"

#define SLOT_CODE_LEN   16       /* 与 PKG_SLOT_LEN 对齐，A-01-1-01 共 9 字节 */
#define SNODE_NAME_LEN  16

/* 一棵货架树最多多少位。单项参数（区/架/层/位）各有上限，但四者相乘会失控：
 * 26 区 × 999 架 × 99 层 × 999 位 ≈ 25 亿个节点，现场误敲一个 999 就要等很久甚至吃光内存。
 * 20 万位已经远超课程规模（教师数据 50 位），超出直接拒绝。 */
#define SHELF_SLOT_MAX  200000

typedef enum {
    SN_ROOT = 0,   /* 虚拟根，不对应实际货架 */
    SN_ZONE,       /* 区   name="A"        code="A" */
    SN_SHELF,      /* 架   name="A-01"     code="A-01" */
    SN_LEVEL,      /* 层   name="1"        code="A-01-1" */
    SN_SLOT        /* 位   name="01"       code="A-01-1-01" */
} SNodeKind;

const char *snode_kind_text(SNodeKind k);

/* ---------------------- 孩子表示法的树节点 ---------------------- */
typedef struct SNode {
    SNodeKind      kind;
    char           name[SNODE_NAME_LEN];   /* 本层名字（区="A"、架="A-01"…） */
    char           code[SLOT_CODE_LEN];    /* 从根到本节点的完整编码 */
    struct SNode **child;                  /* 孩子动态数组 */
    int            childCount;
    int            childCap;
    struct SNode  *parent;
    int            depth;                  /* 根=0，区=1，架=2，层=3，位=4 */
    /* 以下仅位节点（叶子）使用 */
    int            occupied;               /* 0 空 / 1 已占用 */
    char           pkgId[PKG_ID_LEN];      /* 占用时的包裹单号，空串表示无 */
} SNode;

typedef struct ShelfTree {
    SNode *root;
    int    zoneCount;
    int    shelfCount;
    int    levelCount;
    int    slotCount;
    int    occupiedCount;
    int    freeCount;
    int    maxDepth;
    int    nodeCount;      /* 含虚拟根 */
} ShelfTree;

/* --------------------------- 循环队列 --------------------------- */
typedef struct {
    SNode **items;
    int     head, tail, count, cap;
    int     peak;          /* 历史最大长度（层序遍历队列峰值） */
} SQueue;

void  squeue_init(SQueue *q);
void  squeue_free(SQueue *q);
int   squeue_push(SQueue *q, SNode *n);
SNode *squeue_pop(SQueue *q);

/* ---------------------------- 建树 ---------------------------- */
void shelf_tree_init(ShelfTree *t);
void shelf_tree_free(ShelfTree *t);

/* 从货架模板文件建树。每行：区 架号 层号 位号 占用标记 包裹单号
 * 规模完全由文件内容推导（不写死 2 区 5 架），支持乱序、重复、部分占用。 */
ErrorCode shelf_load_file(ShelfTree *t, const char *path, LoadStats *st);

/* 现场没有货架文件时按参数生成：区数/每区架数/每架层数/每层位数 */
ErrorCode shelf_build(ShelfTree *t, int zoneCnt, int shelfPerZone,
                      int levelCnt, int posPerLevel);

/* ---------------------------- 查找 ---------------------------- */
SNode *shelf_find_zone(const ShelfTree *t, const char *zone);
SNode *shelf_find_shelf(const ShelfTree *t, const char *shelfCode);   /* "A-01" */
SNode *shelf_find_slot(const ShelfTree *t, const char *slotCode);    /* "A-01-1-01" */
int    shelf_find_by_pkg(const ShelfTree *t, const char *pkgId,
                         char *outCode, size_t cap);
int    shelf_free_in_zone(const ShelfTree *t, const char *zone);
int    shelf_free_in_shelf(const ShelfTree *t, const char *shelfCode);
/* 某架（或某区）的位数明细：slots 总位 / used 已占 / freeSlots 空。
 * 用于上架、下架后打印"状态变化"对比，返回 0 表示没找到该架。 */
int    shelf_shelf_slots(const ShelfTree *t, const char *shelfCode,
                         int *slots, int *used, int *freeSlots);

/* ---------------------------- 存取 ---------------------------- */
ErrorCode shelf_attach(ShelfTree *t, const char *slotCode, const char *pkgId);
ErrorCode shelf_detach(ShelfTree *t, const char *slotCode, char *outPkgId, size_t cap);
/* 首次适应（前序第一个空位）分配，成功返回 1 并回填编码 */
int       shelf_place_first(ShelfTree *t, const char *pkgId, char *outCode, size_t cap);
void      shelf_refresh(ShelfTree *t);

/* ---------------------------- 遍历 ---------------------------- */
typedef void (*SNodeVisitor)(const SNode *n, void *ctx);

void shelf_preorder(const ShelfTree *t, SNodeVisitor v, void *ctx);
void shelf_postorder(const ShelfTree *t, SNodeVisitor v, void *ctx);
/* 非递归层序遍历，返回队列峰值（本次实际最大长度） */
int  shelf_levelorder(const ShelfTree *t, SNodeVisitor v, void *ctx);

/* ---------------------------- 输出 ---------------------------- */
void shelf_print_tree(const ShelfTree *t);            /* 树形层级结构（缩进） */
void shelf_print_grid(const ShelfTree *t);            /* 每架 层×位 占用网格 */
void shelf_print_preorder(const ShelfTree *t);
void shelf_print_postorder(const ShelfTree *t);
void shelf_print_levelorder(const ShelfTree *t);       /* 含队列峰值 */
void shelf_print_by_zone(const ShelfTree *t, const char *zone);   /* zone=NULL 表示全部 */
void shelf_print_by_shelf(const ShelfTree *t, const char *shelfCode);
void shelf_print_free(const ShelfTree *t, const char *scope);     /* NULL/"A"/"A-01" */
void shelf_print_stats(const ShelfTree *t);            /* 含队列最大长度估算说明 */

#endif /* CD_SHELF_H */
