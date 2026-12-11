/* ===========================================================================
 * graph.h —— 功能3：校园派送路径规划
 *
 * 职责：
 *   1) 读 roads 文件建无向带权图（功能3 数据层）
 *   2) 顶点映射：楼栋名 -> 编号（编号即矩阵下标）
 *   3) 单源最短路：Dijkstra（含路径回溯）
 *   4) 最小生成树：Prim（全图 / 派送楼栋诱导子图）
 *   5) 改边重算：改/加一条边后重算并对比，可回滚到原图
 *
 * ============================ 数据结构 =====================================
 * （报告 §2.2「图」一节直接搬此块）
 *
 *   图 Graph —— 无向带权图的【邻接矩阵】表示
 *
 *   | 字段          | 含义                                                        |
 *   |---------------|-------------------------------------------------------------|
 *   | V, E          | 当前顶点数 / 无向边条数（矩阵中存 2E 个对称权值单元）        |
 *   | maxV          | 矩阵已分配的阶数（2 倍扩容，硬上限 GRAPH_V_MAX = 512）      |
 *   | w[u][v]       | 顶点 u 到 v 的边权（米）；GRAPH_INF 表示两点之间没有道路     |
 *   | names[v]      | 顶点 v 的楼栋名（动态分配，UTF-8；与矩阵下标一一对应）      |
 *
 *   存储要点：
 *     · w 是"行指针 + 一整块连续单元"——w[0] 指向 maxV×maxV 的 int 数组，
 *       w[i] = w[0] + i*maxV，因此既能写 w[u][v]，内存又是连续的（缓存友好）；
 *     · 无向图只存一份对称值：set 时同时写 w[u][v] 与 w[v][u]，读任一方向都可；
 *     · 不用 [N][N] 写死：顶点数按实际数据增长（当前验收数据 22 顶点）。
 *
 * ============================== 选型理由 ===================================
 * （DECISIONS.md D3，数据支撑）
 *   验收数据 V = 22、E = 230，完全图边数 V(V-1)/2 = 231 → 稠密度 99.6%、平均度 20.91。
 *   · 邻接矩阵：按 maxV² 分配（当前 32×32 = 1024 单元 × 4 字节 = 4096 字节）；
 *   · 邻接表：V 个头结点 + 2E = 460 个边结点，每结点含 next 指针与权值，
 *     32 位下约 8~12 字节 → 3680~5520 字节，反而更占空间，且判邻接要 O(deg)。
 *   → 近完全图上"只存非零边"的优势消失，教科书"稀疏图用邻接表"的结论在这里不适用。
 *
 * ============================== 顶点映射 ===================================
 *   楼栋名 → 编号用【线性查找】（graph_vertex_lookup，O(V)），没有另建哈希表：
 *   建图时每条边要查两次名字，共 2E = 460 次查找；V = 22 时平均 11 次字符串比较，
 *   合计约 600 次比较，远小于读文件与编码转换的开销；
 *   即使按上限 V = 512 估算，最坏 460 × 512 ≈ 23.5 万次比较也是毫秒级。
 *   而 IdHash 的键绑定 Package 记录指针，复用要给图再造一套结点类型，得不偿失。
 *
 * ============================== 操作与复杂度 ===============================
 *   （V 顶点、E 边）
 *   建图/毁图        graph_init / graph_free                        O(V²)
 *   顶点映射         graph_vertex_lookup O(V) / graph_vertex_add O(V)
 *   查邻接/边权      graph_weight / graph_has_edge                  O(1)
 *   加边/改边/删边   graph_add_edge / graph_update_edge / ...       O(1)
 *   某点所有邻边     graph_degree（Dijkstra、Prim 内部按行扫描）    O(V)
 *   文件载入         graph_load_file                                O(V² + 行数×V)
 *   单源最短路       graph_dijkstra                                 O(V²)
 *   最小生成树       graph_prim                                     O(V²)
 *   空间             O(V²)（512 阶时约 1 MB）
 *
 * ============================== 算法选型 ===================================
 *   Dijkstra（D4）：需求是单源（驿站 → 各楼栋），O(V²) 松弛级；
 *                   Floyd 是全源算法，O(V³) 且要存 V² 前驱矩阵，本题浪费。
 *                   本题数据存在"绕路比直达短"（教一楼→校史馆 经教二楼 336 < 直达 400），
 *                   必须完整松弛，不能贪心取直达边。
 *   Prim（D5）：稠密图 Prim O(V²) 优于 Kruskal O(E log E)，且邻接矩阵天然契合 Prim
 *               的低权值数组；Kruskal 要额外边集数组 + 并查集。
 * =========================================================================== */

#ifndef CD_GRAPH_H
#define CD_GRAPH_H

#include "common.h"

/* 顶点名上限。必须 ≥ PKG_BLDG_LEN（32）：功能3 要拿包裹记录里的"宿舍楼"
 * 直接到图里查顶点，字段容量比包裹侧小就会出现"包裹有楼名、图里却查不到"。
 * 32 字节可容纳 10 个汉字（UTF-8 每字 3 字节）。 */
#define GRAPH_NAME_LEN   32

/* 顶点数硬上限：矩阵 V² 个 int，512 阶 = 262144×4 ≈ 1 MB，远超课程规模（教师 11 个）。
 * 设上限是为了挡住畸形文件（几万个顶点名会把内存和时间拖死）。 */
#define GRAPH_V_MAX      512

/* 边权上限（米）：1 000 000 m = 1000 km，校园里两个楼栋不可能更远。
 * 与功能1 的 PKG_WEIGHT_MAX 同理：没有上限时 999999999 之类会把表格列宽撑爆，
 * 也可能在 Dijkstra 里与 INF 相加时溢出。 */
#define GRAPH_W_MAX      1000000

/* 不可达哨兵。取 0x3FFFFFFF 而不是 INT_MAX 的原因：
 * Dijkstra 里要算 dist + w，用 INT_MAX 会整型溢出成负数（经典 bug），
 * 这个值加上任意合法权值（≤ GRAPH_W_MAX）仍远小于 INT_MAX。 */
#define GRAPH_INF        0x3FFFFFFF

/* ---------------------------- 图（邻接矩阵） ---------------------------- */
typedef struct Graph {
    int    V;        /* 当前顶点数 */
    int    E;        /* 当前无向边数（矩阵里存 2E 个对称单元） */
    int    maxV;     /* 矩阵阶数（已分配容量） */
    int  **w;        /* w[u][v] = 边权；GRAPH_INF = 无边。w[0] 是连续块 */
    char **names;    /* names[v] = 楼栋名（malloc，graph_free 释放） */
} Graph;

/* ------------------------------ 生命周期 ------------------------------ */
void graph_init(Graph *g);
void graph_free(Graph *g);

/* ------------------------------- 顶点 -------------------------------- */
/* 楼栋名 -> 编号；不存在返回 -1。O(V)，理由见文件头「顶点映射」。 */
int graph_vertex_lookup(const Graph *g, const char *name);
/* 首次出现即分配编号：已存在则直接返回原编号（不重复建顶点）。
 * 失败返回错误码并把 *outIndex 置 -1：
 *   ERR_FIELD_LONG  名字为空或超出 GRAPH_NAME_LEN
 *   ERR_GRAPH_LIMIT 顶点数已达 GRAPH_V_MAX
 *   ERR_NO_MEMORY   分配失败（此时图保持原状，不做"半个顶点"） */
ErrorCode graph_vertex_add(Graph *g, const char *name, int *outIndex);

/* 顶点名；下标越界返回 "-" */
const char *graph_vertex_name(const Graph *g, int v);

/* ------------------------------- 边 ---------------------------------- */
int graph_weight(const Graph *g, int u, int v);   /* 无边返回 GRAPH_INF */
int graph_has_edge(const Graph *g, int u, int v);
int graph_degree(const Graph *g, int v);          /* 该点邻边条数 O(V) */

/* 载入侧加边：重边取较小权值（DECISIONS D12「道路取最优」），不静默忽略。
 * info 回填本次到底发生了什么，调用方据此打印 [警告]：
 *   existed   1 = 该边原本已存在（重边）
 *   oldWeight 原权值（existed 时有效）
 *   applied   1 = 本次权值已生效；0 = 原权值更小，本次被忽略
 * 自环 / 权值非法 / 顶点越界：返回错误码且不修改图。 */
typedef struct {
    int existed;
    int oldWeight;
    int applied;
} EdgeSetInfo;

ErrorCode graph_add_edge(Graph *g, int u, int v, int w, EdgeSetInfo *info);

/* 用户显式修改一条边（菜单「改边」）：不论新值大小都覆盖。
 * 边不存在则新增（任务书"新增或修改一条边"）。 */
ErrorCode graph_update_edge(Graph *g, int u, int v, int w);

/* 删除一条边（"撤销新增边"用）：不存在返回 ERR_NOT_FOUND。 */
ErrorCode graph_remove_edge(Graph *g, int u, int v);

/* ------------------------------ 文件载入 ------------------------------ */
/* 每行：楼栋A 楼栋B 距离(米)；# 注释、空行跳过；从行尾取权值（第二个楼名可含空格）。
 * 异常 6 类：权值非数字 / 权值 ≤0 或超上限 / 自环 / 重边 / 顶点数超上限 / 楼名为空或超长。
 * 说明：顶点由边端点隐式定义（首次出现即分配编号），所以文件里不存在"边指向未定义顶点"，
 *       该类异常只在"手工加边"入口出现（那里拒绝未知楼名，不自动建点）。
 * 载入 = 重建：先在本函数内的临时图上建，成功后整体替换原图；
 * 文件打不开时原图保持不变（与货架重建同一条教训，DEBUG_LOG #25）。 */
ErrorCode graph_load_file(Graph *g, const char *path, LoadStats *st);

/* 深拷贝（含顶点名与权值矩阵）。改边前用来保存"原图"，供「恢复原图」用。 */
ErrorCode graph_clone(Graph *dst, const Graph *src);

/* 连通分量数（O(V²) 的标记数组遍历）。1 = 全连通。 */
int graph_component_count(const Graph *g);

/* 是否含子串（用于识别名字里带"驿站"的顶点，避免写死"驿站1/驿站2"）。
 * 找到返回该顶点编号，-1 = 没有。 */
int graph_find_vertex_contains(const Graph *g, const char *sub);

/* -------------------------------- 输出 -------------------------------- */
void graph_print_summary(const Graph *g);              /* 规模摘要：V/E/稠密度/平均度/连通性 */
void graph_print_vertex_table(const Graph *g);         /* 编号 ↔ 楼名 ↔ 度数 */
/* 矩阵打印：maxRows ≤ 0 表示全部；大图只打印前 maxRows 行 + 汇总（埋点 §12.2） */
void graph_print_matrix(const Graph *g, int maxRows);

/* ------------------------------ Dijkstra ------------------------------ */
typedef struct {
    int  src;
    int *dist;        /* V 个：源点到各点最短距离，GRAPH_INF = 不可达 */
    int *prev;        /* V 个：前驱顶点编号，-1 = 无（源点或不可达） */
    int *order;       /* V 个：顶点被"确定"的先后次序（第几个被选中），-1 = 未确定 */
    int *roundRelax;  /* V 个：第 k 个被选中的顶点（order[k]）那一轮松弛成功了几次 */
    int  reached;     /* 可达顶点数（含源点） */
    long compares;    /* 选最小值时的比较次数（"总比较次数"，埋点要求打印） */
    long relaxTry;    /* 松弛尝试次数（扫到有边的邻接点） */
    long relaxOk;     /* 松弛成功次数（真正更新了 dist） */
} DijkstraResult;

void        dijkstra_result_init(DijkstraResult *r);
void        dijkstra_result_free(DijkstraResult *r);
ErrorCode   graph_dijkstra(const Graph *g, int src, DijkstraResult *r);

/* 打印结果表；verbose=1 时先打印每轮选中的顶点与松弛统计（埋点 §12.2 第 8 条）。 */
void graph_dijkstra_print(const Graph *g, const DijkstraResult *r,
                          const char *title, int verbose);

/* 路径回溯：把 src → dst 的完整路径写成 "驿站1 -> 教一楼 -> 教二楼"。
 * 返回 1 成功（含 dst == src 的单点路径），0 = 不可达。 */
int  graph_path_string(const Graph *g, const DijkstraResult *r, int dst,
                       char *buf, size_t cap);

/* -------------------------------- Prim -------------------------------- */
typedef struct {
    int u, v, w;      /* 边 (u,v) 与权值 */
} MstEdge;

typedef struct {
    MstEdge *edges;
    int      count;
    int      cap;
    long     weight;      /* 总权值 */
    int      vertices;    /* 参与计算的顶点数 */
    int      components;  /* 连通分量数：1 = 生成树；>1 = 最小生成森林 */
    int     *inSet;       /* 长度 V；NULL = 全图。子图模式下标出参与顶点 */
    long     compares;    /* 低权值数组选最小值的比较次数 */
} MstResult;

void      mst_result_init(MstResult *r);
void      mst_result_free(MstResult *r);
/* subset = 参与顶点编号数组，subsetCount 为个数；传 NULL/0 表示全图。
 * 子图模式等价于"派送楼栋诱导子图"：只用两端都在集合内的边。 */
ErrorCode graph_prim(const Graph *g, const int *subset, int subsetCount, MstResult *r);
void      graph_mst_print(const Graph *g, const MstResult *r, const char *title);

/* ---------------------------- 改边与回滚 ------------------------------
 * 任务书要求"新增/修改一条边后重算并对比"，且对比完要能恢复原图，
 * 否则后续测试全被污染。这里只记录"被改的那一条边"的原值，回滚精确且省内存。 */
typedef struct {
    int u, v;
    int oldWeight;
    int existed;      /* 1 = 改前该边已存在（回滚=写回旧权值）；0 = 新增（回滚=删边） */
} GraphEdit;

ErrorCode graph_apply_edit(Graph *g, int u, int v, int w, GraphEdit *undo);
ErrorCode graph_revert_edit(Graph *g, const GraphEdit *undo);

#endif /* CD_GRAPH_H */
