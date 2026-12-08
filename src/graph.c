/* ===========================================================================
 * graph.c —— 功能3：校园派送路径规划（邻接矩阵 + Dijkstra + Prim + 改边重算）
 *
 * 本文件按小步写成，最终一次性包含：
 *   1) 存储层：建/毁图、矩阵 2 倍扩容（16→…→512）、顶点线性映射、边的读写
 *   2) 文件载入：整行解析（行尾取权值）、6 类异常逐行报错、整体重建保证原子性
 *   3) 输出：规模摘要 / 顶点表 / 邻接矩阵（大图自动截断）
 *   4) 算法：Dijkstra（含路径回溯与每轮统计）、Prim（全图 / 诱导子图 / 森林）
 *   5) 改边与回滚：记录被改那一条边的原值，支持精确回滚
 * =========================================================================== */

#include "graph.h"
#include <ctype.h>

/* ---------------------------- 内部小工具 ---------------------------- */
static char *dup_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

/* 保证矩阵阶数 ≥ need。按 2 倍增长（16 -> 32 -> ... -> 512），
 * 扩容后是"新的连续块 + 重排行指针 + 拷回旧 V×V 权值"：
 * 行跨度随阶数变化，不能原地 realloc，必须整块重建。 */
static ErrorCode graph_ensure(Graph *g, int need)
{
    int newMax, i, j;
    int **rows;
    int *cells;
    char **names;

    if (need <= g->maxV) return ERR_OK;
    if (need > GRAPH_V_MAX) return ERR_GRAPH_LIMIT;

    newMax = (g->maxV > 0) ? g->maxV : 16;
    while (newMax < need) {
        if (newMax > GRAPH_V_MAX / 2) { newMax = GRAPH_V_MAX; break; }
        newMax *= 2;
    }
    if (newMax < need) return ERR_GRAPH_LIMIT;      /* 双保险（例如上限被改小） */

    rows  = (int **)malloc((size_t)newMax * sizeof(int *));
    cells = (int *)malloc((size_t)newMax * (size_t)newMax * sizeof(int));
    names = (char **)malloc((size_t)newMax * sizeof(char *));
    if (!rows || !cells || !names) {
        free(rows); free(cells); free(names);
        return ERR_NO_MEMORY;                        /* 图保持原状，不留半个顶点 */
    }

    for (i = 0; i < newMax; i++) rows[i] = cells + (size_t)i * newMax;
    for (i = 0; i < newMax * newMax; i++) cells[i] = GRAPH_INF;
    for (i = 0; i < newMax; i++) names[i] = NULL;

    /* 旧图的权值与"名字指针"搬过来（名字本体不复制，所有权直接转移） */
    if (g->w) {
        for (i = 0; i < g->V; i++)
            for (j = 0; j < g->V; j++)
                rows[i][j] = g->w[i][j];
    }
    if (g->names) {
        for (i = 0; i < g->V; i++) names[i] = g->names[i];
    }

    if (g->w) { free(g->w[0]); free(g->w); }         /* 只释放容器，名字指针已转移 */
    free(g->names);

    g->w = rows;
    g->names = names;
    g->maxV = newMax;
    return ERR_OK;
}

/* ------------------------------ 生命周期 ------------------------------ */
void graph_init(Graph *g)
{
    if (!g) return;
    g->V = 0;
    g->E = 0;
    g->maxV = 0;
    g->w = NULL;
    g->names = NULL;
}

void graph_free(Graph *g)
{
    int i;
    if (!g) return;
    if (g->names) {
        for (i = 0; i < g->V; i++) free(g->names[i]);
        free(g->names);
    }
    if (g->w) {
        free(g->w[0]);
        free(g->w);
    }
    graph_init(g);
}

/* ------------------------------- 顶点 -------------------------------- */
int graph_vertex_lookup(const Graph *g, const char *name)
{
    int v;
    if (!g || !g->names || !name) return -1;
    /* 线性查找 O(V)：V=11 时平均 5.5 次比较，整张图建完约 600 次字符串比较，
     * 相对读文件与 GBK 转换的开销可以忽略；换来的是顶点名与编号零额外结构。 */
    for (v = 0; v < g->V; v++) {
        if (g->names[v] && strcmp(g->names[v], name) == 0) return v;
    }
    return -1;
}

ErrorCode graph_vertex_add(Graph *g, const char *name, int *outIndex)
{
    int idx, v;
    char *copy;
    ErrorCode ec;

    if (outIndex) *outIndex = -1;
    if (!g || !name) return ERR_STATE;
    if (name[0] == '\0') return ERR_FIELD_LONG;      /* 空楼名无法映射 */
    if (strlen(name) >= GRAPH_NAME_LEN) return ERR_FIELD_LONG;

    idx = graph_vertex_lookup(g, name);
    if (idx >= 0) { if (outIndex) *outIndex = idx; return ERR_OK; }   /* 已存在，不重复建 */

    if (g->V >= GRAPH_V_MAX) return ERR_GRAPH_LIMIT;
    ec = graph_ensure(g, g->V + 1);
    if (ec != ERR_OK) return ec;

    copy = dup_str(name);
    if (!copy) return ERR_NO_MEMORY;

    v = g->V;
    g->names[v] = copy;
    g->V++;
    if (outIndex) *outIndex = v;
    return ERR_OK;
}

const char *graph_vertex_name(const Graph *g, int v)
{
    if (!g || !g->names || v < 0 || v >= g->V) return "-";
    return g->names[v] ? g->names[v] : "-";
}

/* ------------------------------- 边 ---------------------------------- */
int graph_weight(const Graph *g, int u, int v)
{
    if (!g || !g->w || u < 0 || v < 0 || u >= g->V || v >= g->V) return GRAPH_INF;
    return g->w[u][v];
}

int graph_has_edge(const Graph *g, int u, int v)
{
    return graph_weight(g, u, v) != GRAPH_INF;
}

int graph_degree(const Graph *g, int v)
{
    int u, d = 0;
    if (!g || v < 0 || v >= g->V) return 0;
    for (u = 0; u < g->V; u++) {
        if (u != v && g->w[v][u] != GRAPH_INF) d++;
    }
    return d;
}

/* 自环 / 权值 / 顶点越界三种校验，加边与改边共用（口径统一，避免两处判定不一致） */
static ErrorCode edge_check(const Graph *g, int u, int v, int w)
{
    if (!g || !g->w) return ERR_STATE;
    if (u < 0 || v < 0 || u >= g->V || v >= g->V) return ERR_NOT_FOUND;
    if (u == v) return ERR_SELF_LOOP;
    if (w <= 0) return ERR_NUM_RANGE;
    if (w > GRAPH_W_MAX) return ERR_NUM_RANGE;
    return ERR_OK;
}

ErrorCode graph_add_edge(Graph *g, int u, int v, int w, EdgeSetInfo *info)
{
    EdgeSetInfo tmp;
    ErrorCode ec;

    if (!info) info = &tmp;
    info->existed = 0;
    info->oldWeight = GRAPH_INF;
    info->applied = 0;

    ec = edge_check(g, u, v, w);
    if (ec != ERR_OK) return ec;

    if (g->w[u][v] != GRAPH_INF) {
        /* 重边：DECISIONS D12「道路取最优」——保留较小权值并回填 existed，
         * 由调用方打印 [警告]，绝不静默取一条。 */
        info->existed = 1;
        info->oldWeight = g->w[u][v];
        if (w < g->w[u][v]) {
            g->w[u][v] = w;
            g->w[v][u] = w;
            info->applied = 1;
        }
        return ERR_OK;
    }

    g->w[u][v] = w;
    g->w[v][u] = w;
    g->E++;
    info->applied = 1;
    return ERR_OK;
}

ErrorCode graph_update_edge(Graph *g, int u, int v, int w)
{
    ErrorCode ec = edge_check(g, u, v, w);
    if (ec != ERR_OK) return ec;

    if (g->w[u][v] == GRAPH_INF) g->E++;             /* 新边 */
    g->w[u][v] = w;
    g->w[v][u] = w;
    return ERR_OK;
}

ErrorCode graph_remove_edge(Graph *g, int u, int v)
{
    if (!g || !g->w || u < 0 || v < 0 || u >= g->V || v >= g->V) return ERR_NOT_FOUND;
    if (u == v) return ERR_SELF_LOOP;
    if (g->w[u][v] == GRAPH_INF) return ERR_NOT_FOUND;
    g->w[u][v] = GRAPH_INF;
    g->w[v][u] = GRAPH_INF;
    g->E--;
    return ERR_OK;
}

/* ---------------------------- 改边与回滚 ---------------------------- */
ErrorCode graph_apply_edit(Graph *g, int u, int v, int w, GraphEdit *undo)
{
    ErrorCode ec;

    if (undo) {
        undo->u = u;
        undo->v = v;
        undo->oldWeight = GRAPH_INF;
        undo->existed = 0;
    }

    ec = edge_check(g, u, v, w);
    if (ec != ERR_OK) return ec;

    if (undo) {
        undo->existed = (g->w[u][v] != GRAPH_INF);
        undo->oldWeight = g->w[u][v];
    }
    return graph_update_edge(g, u, v, w);
}

ErrorCode graph_revert_edit(Graph *g, const GraphEdit *undo)
{
    if (!g || !undo) return ERR_STATE;
    if (undo->existed) return graph_update_edge(g, undo->u, undo->v, undo->oldWeight);
    return graph_remove_edge(g, undo->u, undo->v);
}

/* ============================ 文件载入 ============================= */

/* 把一行拆成 楼栋A / 楼栋B / 权值字符串。
 * 规则（DECISIONS D10）：权值在行尾，先倒着取权值；剩余部分按【首个空白】
 * 切两个楼名 —— 所以第二个楼名可以含空格，第一个不行（没有分隔符时无法唯一还原）。
 * 权值合法性交给 parse_weight_token 判定，这样报错时能把原始 token 带进提示。
 * 返回 1 成功；0 失败并回填 ec，由调用方 report_line 统一打印。 */
static int split_road_line(char *line, char *nameA, size_t capA,
                           char *nameB, size_t capB, const char **outWTok,
                           ErrorCode *ec)
{
    size_t len;
    char *p, *q, *sp;

    *ec = ERR_OK;
    if (outWTok) *outWTok = NULL;
    len = strlen(line);
    p = line + len;
    while (p > line && !isspace((unsigned char)p[-1])) p--;   /* p = 权值首字符 */
    if (p == line) { *ec = ERR_FIELD_MISSING; return 0; }     /* 只有一列，连权值都没有 */

    q = p;
    while (q > line && isspace((unsigned char)q[-1])) q--;    /* 回退过权值前的空白 */
    if (q == line) { *ec = ERR_FIELD_MISSING; return 0; }     /* 只有权值、没有楼名 */
    *q = 0;                                                   /* 截掉权值，留下"楼名部分" */

    cd_trim(line);
    if (line[0] == 0) { *ec = ERR_FIELD_MISSING; return 0; }

    sp = line;
    while (*sp && !isspace((unsigned char)*sp)) sp++;
    if (*sp == 0) { *ec = ERR_FIELD_MISSING; return 0; }      /* 只有一个楼名 */
    *sp = 0;
    sp++;
    cd_trim(sp);

    if (line[0] == 0 || sp[0] == 0) { *ec = ERR_EMPTY_NAME; return 0; }
    if (strlen(line) >= capA || strlen(sp) >= capB) { *ec = ERR_FIELD_LONG; return 0; }
    snprintf(nameA, capA, "%s", line);
    snprintf(nameB, capB, "%s", sp);
    if (outWTok) *outWTok = p;
    return 1;
}

/* 权值 token：允许前导 '-'（把"负权"报成数值越界而不是格式错），
 * 其余必须是纯十进制数字；不接受 +、小数点、指数写法（防止 1e9 绕过范围校验）。 */
static int parse_weight_token(const char *tok, int *outW)
{
    int i = 0, w = 0;
    if (!tok || tok[0] == 0) return 0;
    if (tok[0] == '-') i = 1;
    if (tok[i] == 0) return 0;
    for (; tok[i] != 0; i++) {
        if (!isdigit((unsigned char)tok[i])) return 0;
    }
    if (!cd_parse_int(tok, &w)) return 0;
    *outW = w;
    return 1;
}

ErrorCode graph_load_file(Graph *g, const char *path, LoadStats *st)
{
    char *text = NULL;
    char **lines;
    int lineCount = 0, i;
    Graph tmp;

    if (!g || !path) return ERR_STATE;
    if (cd_file_to_text(path, &text) != 0) return ERR_FILE_OPEN;   /* 原图保持不变 */
    lines = cd_split_lines(text, &lineCount);
    if (!lines) { free(text); return ERR_NO_MEMORY; }

    graph_init(&tmp);                       /* 先在临时图上建，成功才替换（原子性） */
    for (i = 0; i < lineCount; i++) {
        char *line = lines[i];
        char nameA[GRAPH_NAME_LEN], nameB[GRAPH_NAME_LEN];
        const char *wtok = NULL;
        int w = 0, ia, ib, need;
        ErrorCode ec;
        EdgeSetInfo info;

        cd_trim(line);
        if (line[0] == '\0' || line[0] == '#') { if (st) st->comments++; continue; }
        if (st) st->scanned++;

        if (!split_road_line(line, nameA, sizeof(nameA), nameB, sizeof(nameB), &wtok, &ec)) {
            const char *det = NULL;
            if (ec == ERR_FIELD_LONG) det = "楼名超过 31 字节（UTF-8 约 10 个汉字）";
            else if (ec == ERR_FIELD_MISSING) det = "每行需「楼栋A 楼栋B 距离」三段";
            report_line(path, i + 1, ec, det, st);
            continue;
        }
        if (!parse_weight_token(wtok, &w)) {
            report_line(path, i + 1, ERR_NUM_FORMAT, wtok, st);
            continue;
        }
        if (w <= 0 || w > GRAPH_W_MAX) {
            char det[80];
            snprintf(det, sizeof(det), "权值 %s，须为 1~%d 米", wtok, GRAPH_W_MAX);
            report_line(path, i + 1, ERR_NUM_RANGE, det, st);
            continue;
        }
        if (strcmp(nameA, nameB) == 0) {
            report_line(path, i + 1, ERR_SELF_LOOP, nameA, st);
            continue;
        }

        /* 顶点由边端点隐式产生：先查后建，并提前判上限，
         * 避免"只建成了一个端点"的半条边留下孤立顶点。 */
        ia = graph_vertex_lookup(&tmp, nameA);
        ib = graph_vertex_lookup(&tmp, nameB);
        need = (ia < 0) + (ib < 0);
        if (tmp.V + need > GRAPH_V_MAX) {
            report_line(path, i + 1, ERR_GRAPH_LIMIT, "已达 512 个顶点上限", st);
            continue;
        }
        ec = graph_vertex_add(&tmp, nameA, &ia);
        if (ec == ERR_OK) ec = graph_vertex_add(&tmp, nameB, &ib);
        if (ec != ERR_OK) { report_line(path, i + 1, ec, NULL, st); continue; }

        ec = graph_add_edge(&tmp, ia, ib, w, &info);
        if (ec != ERR_OK) { report_line(path, i + 1, ec, NULL, st); continue; }

        if (info.existed) {
            printf("  [警告] 第%d行: 重边 %s - %s 原 %d m / 新 %d m，%s\n",
                   i + 1, nameA, nameB, info.oldWeight, w,
                   info.applied ? "取较小值"
                                : (info.oldWeight == w ? "新旧权值相同，保留原值" : "保留较小值"));
            if (st) st->warned++;
        }
        if (st) st->loaded++;
    }

    free(lines);
    free(text);
    graph_free(g);
    *g = tmp;
    return ERR_OK;
}

ErrorCode graph_clone(Graph *dst, const Graph *src)
{
    Graph tmp;
    int i, j, idx;
    ErrorCode ec;

    if (!dst || !src) return ERR_STATE;
    graph_init(&tmp);
    for (i = 0; i < src->V; i++) {
        ec = graph_vertex_add(&tmp, src->names[i], &idx);
        if (ec != ERR_OK) { graph_free(&tmp); return ec; }
    }
    for (i = 0; i < src->V; i++)
        for (j = 0; j < src->V; j++)
            tmp.w[i][j] = src->w[i][j];
    tmp.E = src->E;

    graph_free(dst);          /* 目标图原先的内容由调用方决定是否需要，这里直接替换 */
    *dst = tmp;
    return ERR_OK;
}

int graph_component_count(const Graph *g)
{
    int *seen, *stack;
    int V, comps = 0, i, top;

    if (!g || g->V <= 0) return 0;
    V = g->V;
    seen = (int *)calloc((size_t)V, sizeof(int));
    stack = (int *)malloc((size_t)V * sizeof(int));
    if (!seen || !stack) { free(seen); free(stack); return -1; }

    for (i = 0; i < V; i++) {
        if (seen[i]) continue;
        comps++;
        seen[i] = 1;
        top = 0;
        stack[top++] = i;
        while (top > 0) {
            int u = stack[--top], v;
            for (v = 0; v < V; v++) {
                if (!seen[v] && g->w[u][v] != GRAPH_INF) {
                    seen[v] = 1;
                    stack[top++] = v;    /* 每个顶点只入栈一次，V 大小足够 */
                }
            }
        }
    }
    free(seen);
    free(stack);
    return comps;
}

int graph_find_vertex_contains(const Graph *g, const char *sub)
{
    int v;
    if (!g || !sub || sub[0] == '\0') return -1;
    for (v = 0; v < g->V; v++) {
        if (g->names[v] && strstr(g->names[v], sub)) return v;
    }
    return -1;
}

/* -------------------------------- 输出 -------------------------------- */
void graph_print_summary(const Graph *g)
{
    int V, i, minDeg = 0, maxDeg = 0, comps;
    long full;
    double density = 0.0, avg = 0.0;

    printf("\n");
    cd_rule(66, '=');
    printf(" 图结构摘要（邻接矩阵）\n");
    cd_rule(66, '=');
    if (!g || g->V == 0) {
        printf(" 图中还没有顶点（道路数据未载入，可用菜单 3 载入）。\n");
        cd_rule(66, '=');
        return;
    }
    V = g->V;
    full = (long)V * (V - 1) / 2;

    printf(" 顶点数 V = %d        无向边数 E = %d\n", V, g->E);
    printf(" 完全图边数 V(V-1)/2 = %ld", full);
    if (full > 0) {
        density = 100.0 * (double)g->E / (double)full;
        printf("        稠密度 = %d/%ld = %.2f%%\n", g->E, full, density);
    } else {
        printf("        稠密度 = —（顶点不足 2 个）\n");
    }

    for (i = 0; i < V; i++) {
        int d = graph_degree(g, i);
        if (i == 0 || d < minDeg) minDeg = d;
        if (i == 0 || d > maxDeg) maxDeg = d;
    }
    avg = 2.0 * (double)g->E / (double)V;
    printf(" 平均度 2E/V = %.2f    最大度 %d    最小度 %d\n", avg, maxDeg, minDeg);

    comps = graph_component_count(g);
    printf(" 连通分量 = %d  %s\n", comps,
           comps == 1 ? "（全连通）" : (comps > 1 ? "（图不连通，MST 将输出最小生成森林）" : ""));

    printf(" 存储：已分配矩阵 %d×%d（实际使用 %d×%d），%d 个单元 × %d 字节 = %lu 字节\n",
           g->maxV, g->maxV, V, V, g->maxV * g->maxV, (int)sizeof(int),
           (unsigned long)((size_t)g->maxV * (size_t)g->maxV * sizeof(int)));

    if (density >= 50.0) {
        printf(" 判定：稠密度 %.1f%% 属稠密图 → 邻接矩阵优于邻接表（DECISIONS D3）\n", density);
    } else {
        printf(" 判定：稠密度 %.1f%% 偏稀疏 → 理论上邻接表更省空间（本题选矩阵的代价）\n", density);
    }
    cd_rule(66, '=');
}

void graph_print_vertex_table(const Graph *g)
{
    int i, nameW = 6;

    if (!g || g->V == 0) { printf(" [提示] 图中还没有顶点。\n"); return; }
    for (i = 0; i < g->V; i++) {
        int wd = cd_disp_width(graph_vertex_name(g, i));
        if (wd > nameW) nameW = wd;
    }

    printf("\n 顶点表（编号即矩阵下标；楼栋名 -> 编号为线性查找，DECISIONS D13）\n");
    printf("   ");
    cd_print_pad_r("编号", 6);
    printf("  ");
    cd_print_pad("楼栋名", nameW + 2);
    printf("  ");
    cd_print_pad_r("度数", 4);
    printf("  备注\n");
    for (i = 0; i < g->V; i++) {
        char num[16], deg[16];
        const char *nm = graph_vertex_name(g, i);
        snprintf(num, sizeof(num), "%d", i);
        snprintf(deg, sizeof(deg), "%d", graph_degree(g, i));
        printf("   ");
        cd_print_pad_r(num, 6);
        printf("  ");
        cd_print_pad(nm, nameW + 2);
        printf("  ");
        cd_print_pad_r(deg, 4);
        printf("  ");
        if (strstr(nm, "驿站")) printf("驿站（Dijkstra 源点候选）");
        else if (graph_degree(g, i) == g->V - 1) printf("与其余所有顶点相邻");
        printf("\n");
    }
}

void graph_print_matrix(const Graph *g, int maxRows)
{
    int V, i, j, maxDigits = 1, cw, nameW = 4, rows, cols;

    if (!g || g->V == 0) { printf(" [提示] 图中还没有顶点。\n"); return; }
    V = g->V;
    for (i = 0; i < V; i++) {
        for (j = 0; j < V; j++) {
            int w = g->w[i][j];
            if (w != GRAPH_INF) {
                char b[24];
                int d;
                snprintf(b, sizeof(b), "%d", w);
                d = (int)strlen(b);
                if (d > maxDigits) maxDigits = d;
            }
        }
    }
    cw = maxDigits + 1;                         /* 每列至少留 1 个空格间隔 */
    for (i = 0; i < V; i++) {
        int wd = cd_disp_width(graph_vertex_name(g, i));
        if (wd > nameW) nameW = wd;
    }
    rows = (maxRows <= 0 || maxRows > V) ? V : maxRows;
    cols = (V > 20) ? 20 : V;

    printf("\n 邻接矩阵（行 = 起点，列 = 终点；'.' = 无边，对角线 0；行列编号见顶点表）\n");
    printf("   ");
    cd_print_pad("行\\列", nameW + 2);
    for (j = 0; j < cols; j++) {
        char b[8];
        snprintf(b, sizeof(b), "%d", j);
        cd_print_pad_r(b, cw);
    }
    if (cols < V) printf(" …");
    printf("\n");

    for (i = 0; i < rows; i++) {
        const char *nm = graph_vertex_name(g, i);
        printf("   ");
        cd_print_pad(nm, nameW + 2);
        for (j = 0; j < cols; j++) {
            char b[24];
            int w = g->w[i][j];
            if (i == j) snprintf(b, sizeof(b), "0");
            else if (w == GRAPH_INF) snprintf(b, sizeof(b), ".");
            else snprintf(b, sizeof(b), "%d", w);
            cd_print_pad_r(b, cw);
        }
        if (cols < V) printf(" …");
        printf("\n");
    }
    if (rows < V || cols < V) {
        printf("   ……（共 %d 行 %d 列；为免刷屏只显示前 %d 行、前 %d 列）\n",
               V, V, rows, cols);
    }
}

/* ------------------------------ Dijkstra ------------------------------ */
void dijkstra_result_init(DijkstraResult *r)
{
    if (!r) return;
    r->src = -1;
    r->dist = NULL;
    r->prev = NULL;
    r->order = NULL;
    r->roundRelax = NULL;
    r->reached = 0;
    r->compares = r->relaxTry = r->relaxOk = 0;
}

void dijkstra_result_free(DijkstraResult *r)
{
    if (!r) return;
    free(r->dist);
    free(r->prev);
    free(r->order);
    free(r->roundRelax);
    dijkstra_result_init(r);
}

ErrorCode graph_dijkstra(const Graph *g, int src, DijkstraResult *r)
{
    int V, i, v, round, best;
    int *visited;
    DijkstraResult tmp;

    if (!g || !r) return ERR_STATE;
    if (g->V <= 0 || !g->w) return ERR_STATE;
    if (src < 0 || src >= g->V) return ERR_NOT_FOUND;

    V = g->V;
    dijkstra_result_init(&tmp);
    tmp.src = src;
    tmp.dist = (int *)malloc((size_t)V * sizeof(int));
    tmp.prev = (int *)malloc((size_t)V * sizeof(int));
    tmp.order = (int *)malloc((size_t)V * sizeof(int));
    tmp.roundRelax = (int *)malloc((size_t)V * sizeof(int));
    visited = (int *)calloc((size_t)V, sizeof(int));
    if (!tmp.dist || !tmp.prev || !tmp.order || !tmp.roundRelax || !visited) {
        dijkstra_result_free(&tmp);
        free(visited);
        return ERR_NO_MEMORY;
    }
    for (i = 0; i < V; i++) {
        tmp.dist[i] = GRAPH_INF;
        tmp.prev[i] = -1;
        tmp.order[i] = -1;
        tmp.roundRelax[i] = 0;
    }
    tmp.dist[src] = 0;

    /* V 轮：每轮在未确定集合里选 dist 最小者（V 个顶点，无需堆；D4） */
    for (round = 0; round < V; round++) {
        best = -1;
        for (v = 0; v < V; v++) {
            if (visited[v]) continue;
            tmp.compares++;
            if (best < 0 || tmp.dist[v] < tmp.dist[best]) best = v;
        }
        if (best < 0 || tmp.dist[best] == GRAPH_INF) break;   /* 剩余顶点都不可达 */

        visited[best] = 1;
        tmp.order[best] = round;
        tmp.reached++;

        for (v = 0; v < V; v++) {
            int w = g->w[best][v];
            if (visited[v] || w == GRAPH_INF) continue;
            tmp.relaxTry++;
            /* dist[best] 已确定 ≤ GRAPH_INF；加上 w ≤ GRAPH_W_MAX 不会溢出 INT */
            if (tmp.dist[best] + w < tmp.dist[v]) {
                tmp.dist[v] = tmp.dist[best] + w;
                tmp.prev[v] = best;
                tmp.relaxOk++;
                tmp.roundRelax[round]++;
            }
        }
    }
    free(visited);

    dijkstra_result_free(r);
    *r = tmp;
    return ERR_OK;
}

int graph_path_string(const Graph *g, const DijkstraResult *r, int dst,
                      char *buf, size_t cap)
{
    int path[GRAPH_V_MAX];
    int n = 0, c, i;
    size_t used = 0;

    if (!g || !r || !buf || cap == 0) return 0;
    if (dst < 0 || dst >= g->V) return 0;
    if (!r->dist || r->dist[dst] == GRAPH_INF) { buf[0] = '\0'; return 0; }

    c = dst;
    while (c >= 0) {
        if (n >= GRAPH_V_MAX) { buf[0] = '\0'; return 0; }     /* 防御：前驱成环 */
        path[n++] = c;
        if (c == r->src) break;
        c = r->prev[c];
    }
    if (c != r->src) { buf[0] = '\0'; return 0; }

    buf[0] = '\0';
    for (i = n - 1; i >= 0; i--) {
        int len;
        len = snprintf(buf + used, cap - used, "%s%s",
                       (used == 0) ? "" : " -> ", graph_vertex_name(g, path[i]));
        if (len < 0) return 0;
        if ((size_t)len >= cap - used) {                       /* 截断：补省略号并收尾 */
            if (cap > 4) {
                buf[cap - 4] = '\0';
                strncat(buf, "…", cap - strlen(buf) - 1);
            }
            return 1;
        }
        used += (size_t)len;
    }
    return 1;
}

void graph_dijkstra_print(const Graph *g, const DijkstraResult *r,
                          const char *title, int verbose)
{
    int V, i, nameW = 6, round, unreachable;
    long bound;

    if (!g || !r || g->V == 0 || !r->dist) return;
    V = g->V;
    for (i = 0; i < V; i++) {
        int wd = cd_disp_width(graph_vertex_name(g, i));
        if (wd > nameW) nameW = wd;
    }

    printf("\n");
    cd_rule(66, '=');
    printf(" %s\n", title ? title : "单源最短路径（Dijkstra）");
    cd_rule(66, '=');
    printf(" 源点：%s    顶点 %d    边 %d\n", graph_vertex_name(g, r->src), V, g->E);
    printf("\n");
    printf("   ");
    cd_print_pad("楼栋", nameW + 2);
    printf("  ");
    cd_print_pad_r("距离(m)", 8);
    printf("  路径（前驱回溯）\n");

    for (i = 0; i < V; i++) {
        char distBuf[32], pathBuf[1024];
        if (i == r->src) continue;                 /* 源点到自己的 0 不占表 */
        printf("   ");
        cd_print_pad(graph_vertex_name(g, i), nameW + 2);
        printf("  ");
        if (r->dist[i] == GRAPH_INF) {
            cd_print_pad_r("不可达", 8);
            printf("  —（INF，图不连通）\n");
            continue;
        }
        snprintf(distBuf, sizeof(distBuf), "%d", r->dist[i]);
        cd_print_pad_r(distBuf, 8);
        printf("  ");
        if (graph_path_string(g, r, i, pathBuf, sizeof(pathBuf))) printf("%s\n", pathBuf);
        else printf("（路径回溯失败）\n");
    }

    unreachable = V - r->reached;
    printf("\n 可达 %d / %d 个顶点", r->reached, V);
    if (unreachable > 0) printf("（%d 个不可达）", unreachable);
    printf("\n");

    if (verbose) {
        printf("\n 每轮选择（按「确定为最短路」的先后；每轮都要扫一遍未确定的顶点找最小）：\n");
        for (round = 0; round < V; round++) {
            int vtx = -1;
            for (i = 0; i < V; i++) if (r->order[i] == round) { vtx = i; break; }
            if (vtx < 0) break;
            printf("   第%2d轮  选中 ", round + 1);
            cd_print_pad(graph_vertex_name(g, vtx), nameW + 2);
            printf("dist = %-6d 本轮松弛成功 %d 次\n",
                   r->dist[vtx], r->roundRelax[round]);
        }
    }

    bound = (long)V * (V + 1) / 2;
    printf("\n 统计：选最小值比较 %ld 次（累计上界 V(V+1)/2 = %ld）；"
           "松弛尝试 %ld 次，成功 %ld 次\n",
           r->compares, bound, r->relaxTry, r->relaxOk);
    printf("       时间复杂度 O(V²) = %d，空间 O(V)（dist/prev/order/visited 各 %d 项）\n",
           V * V, V);
    cd_rule(66, '=');
}

/* -------------------------------- Prim -------------------------------- */
void mst_result_init(MstResult *r)
{
    if (!r) return;
    r->edges = NULL;
    r->count = 0;
    r->cap = 0;
    r->weight = 0;
    r->vertices = 0;
    r->components = 0;
    r->inSet = NULL;
    r->compares = 0;
}

void mst_result_free(MstResult *r)
{
    if (!r) return;
    free(r->edges);
    free(r->inSet);
    mst_result_init(r);
}

static int mst_push(MstResult *r, int u, int v, int w)
{
    if (r->count >= r->cap) {
        int nc = r->cap ? r->cap * 2 : 8;
        MstEdge *p = (MstEdge *)realloc(r->edges, (size_t)nc * sizeof(MstEdge));
        if (!p) return 0;
        r->edges = p;
        r->cap = nc;
    }
    r->edges[r->count].u = u;
    r->edges[r->count].v = v;
    r->edges[r->count].w = w;
    r->count++;
    return 1;
}

ErrorCode graph_prim(const Graph *g, const int *subset, int subsetCount, MstResult *r)
{
    int V, i, v, inCount = 0;
    int *inTree, *low, *closest;

    if (!g || !r) return ERR_STATE;
    if (g->V <= 0 || !g->w) return ERR_STATE;
    V = g->V;

    mst_result_free(r);                       /* 允许复用同一个结果结构 */
    r->inSet = (int *)calloc((size_t)V, sizeof(int));
    inTree = (int *)calloc((size_t)V, sizeof(int));
    low = (int *)malloc((size_t)V * sizeof(int));
    closest = (int *)malloc((size_t)V * sizeof(int));
    if (!r->inSet || !inTree || !low || !closest) {
        free(inTree); free(low); free(closest);
        mst_result_free(r);
        return ERR_NO_MEMORY;
    }

    if (subset && subsetCount > 0) {
        for (i = 0; i < subsetCount; i++) {
            if (subset[i] >= 0 && subset[i] < V && !r->inSet[subset[i]]) {
                r->inSet[subset[i]] = 1;
                inCount++;
            }
        }
    } else {
        for (v = 0; v < V; v++) { r->inSet[v] = 1; inCount++; }
    }
    if (inCount == 0) {
        free(inTree); free(low); free(closest);
        mst_result_free(r);
        return ERR_NOT_FOUND;
    }
    r->vertices = inCount;

    /* 逐连通分量跑 Prim：矩阵里没有边就把它们分成多棵子树（最小生成森林） */
    while (1) {
        int s = -1;
        for (v = 0; v < V; v++) {
            if (r->inSet[v] && !inTree[v]) { s = v; break; }
        }
        if (s < 0) break;

        r->components++;
        for (v = 0; v < V; v++) {
            low[v] = GRAPH_INF;
            closest[v] = -1;
        }
        low[s] = 0;

        while (1) {
            int best = -1, bestW = GRAPH_INF;
            for (v = 0; v < V; v++) {
                if (!r->inSet[v] || inTree[v]) continue;
                r->compares++;
                if (low[v] < bestW) { bestW = low[v]; best = v; }
            }
            if (best < 0 || bestW == GRAPH_INF) break;   /* 本分量已扩展完 */

            inTree[best] = 1;
            if (closest[best] >= 0) {
                if (!mst_push(r, closest[best], best, bestW)) {
                    free(inTree); free(low); free(closest);
                    mst_result_free(r);
                    return ERR_NO_MEMORY;
                }
                r->weight += bestW;
            }
            /* 用新加入的点更新其余点的最小入边 */
            for (v = 0; v < V; v++) {
                int w;
                if (!r->inSet[v] || inTree[v]) continue;
                w = g->w[best][v];
                if (w != GRAPH_INF && w < low[v]) {
                    low[v] = w;
                    closest[v] = best;
                }
            }
        }
    }

    free(inTree);
    free(low);
    free(closest);
    return ERR_OK;
}

void graph_mst_print(const Graph *g, const MstResult *r, const char *title)
{
    int i, edgeW = 10, nameW = 6, total = 0;
    char tmp[128];

    if (!g || !r) return;
    for (i = 0; i < g->V; i++) {
        int wd = cd_disp_width(graph_vertex_name(g, i));
        if (wd > nameW) nameW = wd;
    }
    for (i = 0; i < r->count; i++) {
        snprintf(tmp, sizeof(tmp), "%s - %s",
                 graph_vertex_name(g, r->edges[i].u),
                 graph_vertex_name(g, r->edges[i].v));
        {
            int wd = cd_disp_width(tmp);
            if (wd + 2 > edgeW) edgeW = wd + 2;
        }
    }

    printf("\n");
    cd_rule(66, '=');
    printf(" %s\n", title ? title : "最小生成树（Prim）");
    cd_rule(66, '=');
    printf(" 参与顶点 %d 个，无向边 %d 条，连通分量 %d 个\n\n",
           r->vertices, r->count, r->components);

    if (r->count == 0) {
        printf(" 没有边可加入（各顶点彼此不连通或只有一个顶点）。\n");
    } else {
        printf("   ");
        cd_print_pad_r("序号", 6);
        printf("  ");
        cd_print_pad("边（楼栋 - 楼栋）", edgeW);
        printf("  ");
        cd_print_pad_r("权值(m)", 8);
        printf("  ");
        cd_print_pad_r("累计(m)", 8);
        printf("\n");
        for (i = 0; i < r->count; i++) {
            char idx[16], wbuf[16], acc[16];
            snprintf(tmp, sizeof(tmp), "%s - %s",
                     graph_vertex_name(g, r->edges[i].u),
                     graph_vertex_name(g, r->edges[i].v));
            total += r->edges[i].w;
            snprintf(idx, sizeof(idx), "%d", i + 1);
            snprintf(wbuf, sizeof(wbuf), "%d", r->edges[i].w);
            snprintf(acc, sizeof(acc), "%d", total);
            printf("   ");
            cd_print_pad_r(idx, 6);
            printf("  ");
            cd_print_pad(tmp, edgeW);
            printf("  ");
            cd_print_pad_r(wbuf, 8);
            printf("  ");
            cd_print_pad_r(acc, 8);
            printf("\n");
        }
    }

    printf("\n 合计：边 %d 条，总权值 %ld m，参与顶点 %d 个，连通分量 %d 个\n",
           r->count, r->weight, r->vertices, r->components);
    printf("       → %s\n", (r->components == 1)
           ? "图连通，得到最小生成树（边数 = 顶点数 - 1）"
           : "图不连通，得到最小生成森林（每个连通分量各成一棵树）");
    printf(" 统计：低权值数组选最小值的比较次数 = %ld（O(V²) = %d）\n",
           r->compares, r->vertices * r->vertices);
    cd_rule(66, '=');
}

