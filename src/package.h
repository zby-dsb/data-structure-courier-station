/* ===========================================================================
 * package.h —— 功能1：包裹入库管理
 *
 * 数据结构（对应报告 §2.2「线性表 / 哈希表 / 队列」三节）：
 *   PackageList  顺序表（动态指针数组）—— 主存储，随机访问 O(1)
 *   IdHash       链地址法哈希表 —— 单号 -> 包裹记录指针，查找 O(1) 均摊
 *   OpQueue      循环队列 —— 入库流水 / 操作流水，FIFO
 *
 * 选型依据见 DECISIONS.md 的 D1 / D7 / D8。
 * =========================================================================== */

#ifndef CD_PACKAGE_H
#define CD_PACKAGE_H

#include "common.h"

#define PKG_ID_LEN       24
#define PKG_CODE_LEN     12
#define PKG_NAME_LEN     32
#define PKG_BLDG_LEN     32
#define PKG_SLOT_LEN     16
#define PKG_TIME_LEN     13

/* 重量合理上限（kg）。单件快递不可能超过 1 吨，超过即视为录入错误。
 * 2026-12-07 实测：不加此限时 1e308 会被接受，打印 "%.2f" 会输出 300 位数字，
 * 表格整行被顶歪、摘要里的平均重量也跟着变成天文数字。 */
#define PKG_WEIGHT_MAX   1000.0

/* 包裹状态 */
typedef enum {
    PKG_IN_STOCK = 0,   /* 在库（可能已上架） */
    PKG_PICKED   = 1,   /* 已取件 */
    PKG_REMOVED  = 2    /* 已删除（仅作标记，正常不会留在表中） */
} PkgStatus;

const char *pkg_status_text(PkgStatus s);

typedef struct {
    char      id[PKG_ID_LEN];        /* 单号（主键） */
    char      pickCode[PKG_CODE_LEN];/* 取件码，来自数据文件，不得改写 */
    char      receiver[PKG_NAME_LEN];/* 收件人 */
    char      building[PKG_BLDG_LEN];/* 宿舍楼 */
    double    weight;                /* 重量 kg */
    int       urgent;                /* 0 普通 / 1 加急 */
    char      inTime[PKG_TIME_LEN];  /* 入库时间 YYYYMMDDHHMM */
    char      slot[PKG_SLOT_LEN];    /* 货架位编码，"-" 表示未上架 */
    PkgStatus status;
} Package;

/* ---------------------- 顺序表（动态指针数组） ---------------------- */
typedef struct {
    Package **items;
    int       count;      /* 有效记录数 */
    int       capacity;   /* 已分配槽位数 */
    int       holes;      /* 已置空（删除后留下的空位）数 */
} PackageList;

/* --------------------------- 链地址哈希 ---------------------------- */
/* 同一套链地址法实现两个索引（DECISIONS D7）：
 *   keyKind = 0  → 键是单号 id，用于主键查找 / 判重
 *   keyKind = 1  → 键是取件码 pickCode，用于「取件码 → 货架位」映射
 * 两者共用散列函数、扩容策略与 ASL 统计，只是取键字段不同。 */
#define HASH_KEY_ID     0
#define HASH_KEY_CODE   1

typedef struct IdNode {
    Package       *pkg;
    struct IdNode *next;
} IdNode;

typedef struct {
    IdNode **buckets;
    int      bucketCount;
    int      size;
    int      keyKind;    /* HASH_KEY_ID / HASH_KEY_CODE */
    /* 统计量，供报告里的 ASL 实测使用；成功与失败分开统计 */
    long     succLookups;
    long     succProbes;
    long     failLookups;
    long     failProbes;
} IdHash;

/* ---------------------------- 操作流水 ---------------------------- */
typedef enum {
    OP_INBOUND = 0,   /* 入库 */
    OP_SHELVE,        /* 上架 */
    OP_PICK,          /* 取件 */
    OP_UNDO,          /* 撤销取件（T4） */
    OP_DELETE,        /* 删除 */
    OP_MODIFY,        /* 修改 */
    OP_OFFSHELF       /* 下架 */
} OpKind;

const char *op_kind_text(OpKind k);

typedef struct {
    int     seq;
    OpKind  kind;
    char    id[PKG_ID_LEN];
    char    slot[PKG_SLOT_LEN];
    char    note[64];
} Operation;

typedef struct {
    Operation *items;
    int        head;
    int        tail;
    int        count;
    int        capacity;
    int        seqGen;
} OpQueue;

/* ------------------------- 撤销栈（T4 误取撤销） ---------------------- */
/* 数据结构（对应报告 §2.2「栈」一节）：
 *   顺序栈 PickStack —— 一段连续数组 + 栈顶下标，容量不足时 2 倍扩容
 *
 * 为什么这里必须用栈，而不是"按单号回查再还原"：
 *   取件是破坏性操作 —— 状态改成「已取件」、货架位被摘掉、原编码从记录里清空。
 *   要能退回，就得在动作发生前把"还原所需的最小信息"保存下来：
 *       单号 + 原货架编码 + 原状态
 *   多次取件后，正确的回退顺序必然是"后取的先退"（LIFO）：
 *   若按下标/单号随便挑一条撤销，就会出现"先退 A（A 回原位）再退 B
 *   （B 的原位恰好被 A 占了）"这种互相挡路的情况。
 *   任务书要求"误取撤销"，本质就是要求这个后进先出语义。
 *   选型理由见 DECISIONS.md 的 D16。
 *
 * 容量增长：初始 8，满则 ×2（栈的入栈是 O(1) 均摊，无需预知总深度）。
 * 每次成功的取件压入一条、成功的撤销弹出同一条，二者严格配对。 */
#define PICK_STACK_INIT 8

typedef struct {
    char      id[PKG_ID_LEN];       /* 被取走的包裹单号 */
    char      slot[PKG_SLOT_LEN];   /* 取件前的货架位；"-" 表示原本未上架 */
    PkgStatus status;               /* 取件前的状态（正常为 PKG_IN_STOCK） */
} PickRecord;

typedef struct {
    PickRecord *items;
    int         depth;      /* 当前元素个数；items[depth-1] 就是栈顶 */
    int         cap;
    int         peak;       /* 历史最大深度（报告里画"栈的变化过程"用） */
    long        pushes;     /* 累计压入次数 */
    long        pops;       /* 累计弹出次数 */
} PickStack;

void pick_stack_init(PickStack *s);
void pick_stack_free(PickStack *s);
int  pick_stack_push(PickStack *s, const PickRecord *r);      /* 0 = 内存不足 */
int  pick_stack_pop(PickStack *s, PickRecord *out);           /* 0 = 空栈；out 可为 NULL */
int  pick_stack_peek(const PickStack *s, PickRecord *out);    /* 0 = 空栈；out 可为 NULL */
int  pick_stack_depth(const PickStack *s);
void pick_stack_print(const PickStack *s, const char *title);

/* ------------------------- 功能1 总控结构 ------------------------- */
/* 货架树由功能2 的 shelf.h 定义。这里只放一个指针，避免两个模块互相包含：
 * package.h 不 include shelf.h，只做前置声明；由 main 在启动时把树挂上来。 */
struct ShelfTree;

typedef struct {
    PackageList list;
    IdHash      hash;       /* 单号 -> 包裹 */
    IdHash      codeHash;   /* 取件码 -> 包裹（进而得到货架位） */
    OpQueue     ops;
    PickStack   picks;      /* T4：取件撤销栈（LIFO） */
    struct ShelfTree *shelf;   /* 功能2 货架树；NULL 表示未启用（不自动上架） */
} PkgSystem;

/* 生命周期 */
void pkg_system_init(PkgSystem *sys);
void pkg_system_free(PkgSystem *sys);

/* 顺序表操作 */
int  pkg_list_push(PackageList *pl, Package *p);
int  pkg_list_compact(PackageList *pl);

/* 哈希操作 */
int  id_hash_init(IdHash *h, int bucketCount);
void id_hash_free(IdHash *h);
int  id_hash_insert(IdHash *h, Package *p);
Package *id_hash_find(IdHash *h, const char *id);          /* 计入 ASL 统计 */
Package *id_hash_peek(IdHash *h, const char *id);          /* 不计统计（判重用） */
int  id_hash_remove(IdHash *h, const char *id);

/* 取件码索引：与单号索引用同一套链地址法，键换成 pickCode */
int  code_hash_init(IdHash *h, int bucketCount);
Package *code_hash_find(IdHash *h, const char *pickCode);  /* 计入 ASL 统计 */
Package *code_hash_peek(IdHash *h, const char *pickCode);  /* 不计统计（判重用） */
int  code_hash_remove(IdHash *h, const char *pickCode);
/* 按记录指针摘除取件码索引节点，删除包裹时用它：
 * 取件码允许重复（只告警不拒绝），按键删会摘错那一条，留下指向已释放记录的悬空节点。 */
int  code_hash_remove_pkg(IdHash *h, Package *p);

/* 流水操作 */
void op_queue_init(OpQueue *q);
void op_queue_free(OpQueue *q);
int  op_queue_push(OpQueue *q, OpKind kind, const char *id,
                   const char *slot, const char *note);
void op_queue_print(const OpQueue *q, const char *title, int inboundOnly);

/* 业务操作 */
/* 入库：写顺序表 + 单号哈希；若 sys->shelf 已挂上货架树，则自动分配一个空位
 * 并把编码回填到 pkg->slot（pkg 必须可写）。货架位满时保持 "-"（待上架）。 */
ErrorCode pkg_add(PkgSystem *sys, Package *pkg);
Package  *pkg_find(PkgSystem *sys, const char *id);
/* 取件码 → 包裹记录（含货架位）：O(1) 均摊，任务书功能2 要求的映射
 * 取件码重复时返回最近入库的一条，调用方按 p->slot 得到货架位 */
Package  *pkg_find_by_code(PkgSystem *sys, const char *pickCode);
ErrorCode pkg_remove(PkgSystem *sys, const char *id, Package *backup);
ErrorCode pkg_modify_field(PkgSystem *sys, const char *id, int field,
                           const char *newValue, char *msg, size_t msgCap);

/* 载入 */
ErrorCode pkg_load_file(PkgSystem *sys, const char *path, LoadStats *st);

/* ---------------------- T4：取件与误取撤销 ---------------------- */
/* 取件：状态 → 已取件、从货架摘链、把还原信息压栈。
 * 失败时**不改变任何状态**（先校验、先压栈，再动数据）。
 * rec 回填本次压栈的记录（可为 NULL）；msg 给出人类可读的说明（可为 NULL）。 */
ErrorCode pkg_pick(PkgSystem *sys, const char *id, PickRecord *rec,
                   char *msg, size_t msgCap);
/* 撤销最近一次取件：出栈 → 挂回原货架位 → 状态还原。
 * 关键约束：原货架位若已被别人占用，**不覆盖**，直接返回 ERR_BUSY 且
 * 栈不弹出 —— 让用户先处理占位包裹再重试，避免"撤销把别人的件挤掉"。 */
ErrorCode pkg_undo_pick(PkgSystem *sys, PickRecord *rec, char *msg, size_t msgCap);

/* 输出 */
/* 表格列宽：按当前数据实际最大显示宽度自适应，
 * 否则单号/收件人一长就把整行顶歪（固定列宽时 16 字符以上的单号即错位）。 */
typedef struct {
    int idx, id, code, name, bldg, weight, urgent, time, slot, status;
} PkgCols;

void pkg_cols_init(PkgCols *c, const PkgSystem *sys);
void pkg_print_header(const PkgCols *c);
void pkg_print_one(const Package *p, int index, const PkgCols *c);
void pkg_print_all(const PkgSystem *sys);
void pkg_print_summary(const PkgSystem *sys);
void pkg_print_hash_perf(PkgSystem *sys);   /* 哈希表性能自测：实测 ASL 与最长链 */

#endif /* CD_PACKAGE_H */
