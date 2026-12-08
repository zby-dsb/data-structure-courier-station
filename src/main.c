/* ===========================================================================
 * main.c —— 菜单主循环与命令分发
 *
 * 已完成：功能1（包裹入库管理）、功能2（货架树）、功能3（派送路径规划）、
 *         T4（取件与误取撤销）、--demo 一键演示模式。
 * 主菜单 0–14；13 进功能3 二级菜单（0–10），14 进 T4 二级菜单（0–4）。
 * =========================================================================== */

#include "common.h"
#include "package.h"
#include "shelf.h"
#include "graph.h"

/* ------------------------------ 输入辅助 ------------------------------ */
static int read_input(char *buf, size_t cap)
{
    if (!fgets(buf, (int)cap, stdin)) return 0;
    /* 一行没读完（缓冲区塞满且看不到换行）时必须把剩下的字符吃掉，
     * 否则残留内容会被当成下一条输入，现场表现为“菜单乱跳”。
     * 返回 2 表示“过长已截断”，调用方按有效输入处理即可。 */
    if (strchr(buf, '\n') == NULL) {
        int c;
        while ((c = getchar()) != '\n' && c != EOF) { /* 丢弃 */ }
        cd_trim(buf);
        printf(" [提示] 输入过长（上限 %d 字节），多余部分已丢弃。\n", (int)cap - 1);
        return 2;
    }
    cd_trim(buf);
    return 1;
}

static void banner(void)
{
    cd_clear();
    printf("\n");
    cd_rule(66, '=');
    printf("   校园快递驿站智能管理与派送优化系统  v%s (build %s)\n", CD_VERSION, CD_BUILD);
    cd_rule(66, '=');
    printf("   数据结构课程设计    425109111013 张博源\n");
    printf("   功能1 包裹入库 | 功能2 货架位 | 功能3 路径规划 | T4 误取撤销\n");
    cd_rule(66, '=');
    printf("\n");
}

static void menu_show(const PkgSystem *sys, const Graph *road, int roadModified)
{
    int i, shelved = 0;
    int freeSlots = 0, slots = 0;
    for (i = 0; i < sys->list.capacity; i++) {
        if (sys->list.items[i] && strcmp(sys->list.items[i]->slot, "-") != 0) shelved++;
    }
    if (sys->shelf) {
        slots = sys->shelf->slotCount;
        freeSlots = sys->shelf->freeCount;
    }
    printf("\n");
    cd_rule(66, '-');
    printf(" 当前状态：包裹 %d 条 | 已上架 %d 条 | 货架位 %d（空 %d） | 流水 %d 条 | 图 %d 点 %d 边%s\n",
           sys->list.count, shelved, slots, freeSlots, sys->ops.count,
           road->V, road->E, roadModified ? "（已修改）" : "");
    cd_rule(66, '-');
    printf("  【功能1 包裹入库管理】\n");
    printf("   1. 载入默认数据（data/packages_init.txt）   2. 载入数据（指定路径）\n");
    printf("   3. 按单号查询          4. 按单号修改        5. 按单号删除\n");
    printf("   6. 手工录入包裹        7. 查看全部包裹\n");
    printf("  【流水与统计】\n");
    printf("   8. 入库流水   9. 操作流水   10. 数据规模摘要   11. 清空重置\n");
    printf("  【功能2 货架位管理】\n");
    printf("   12. 进入货架位管理（树 / 遍历 / 空位 / 上下架 / 统计）\n");
    printf("  【功能3 派送路径规划】\n");
    printf("   13. 进入派送路径规划（Dijkstra / Prim / 改边重算）\n");
    printf("  【T4 取件与误取撤销】\n");
    printf("   14. 取件办理（取件 / 撤销 / 撤销栈 / 一致性自检）\n");
    printf("  【其他】  0. 退出\n");
    cd_rule(66, '-');
    printf(" 请选择 > ");
}

/* ------------------------------ 业务操作 ------------------------------ */
static void do_load(PkgSystem *sys, const char *fileName, int askPath)
{
    char path[512];
    char real[512];
    LoadStats st;
    ErrorCode ec;

    load_stats_init(&st);

    if (askPath) {
        printf(" 请输入数据文件路径（可直接回车使用默认 data/%s）：", fileName);
        if (!read_input(path, sizeof(path)) || path[0] == '\0') {
            snprintf(path, sizeof(path), "%s", fileName);
        }
    } else {
        snprintf(path, sizeof(path), "%s", fileName);
    }

    /* 粘贴来的路径常带引号（资源管理器「复制为路径」）与前后空格，先洗掉，
     * 这样下面的回显和“文件不存在”提示显示的都是干净路径。 */
    {
        char clean[512];
        cd_clean_path(path, clean, sizeof(clean));
        snprintf(path, sizeof(path), "%s", clean);
    }

    if (path[0] == '\0') {
        printf(" [警告] 路径为空。\n");
        return;
    }

    if (cd_locate_file(path, real, sizeof(real)) != 0) {
        printf(" [警告] 文件不存在或无权限：%s\n", path);
        printf("         提示：路径可用相对或绝对形式；若用了引号，程序已自动去掉。\n");
        printf("         程序进入空数据模式，可继续手工录入或重新载入。\n");
        return;
    }

    printf("\n 正在载入：%s\n", real);
    ec = pkg_load_file(sys, real, &st);
    if (ec != ERR_OK) {
        printf(" [失败] %s：%s\n", real, err_text(ec));
        return;
    }
    load_stats_report("包裹清单", &st);
    /* 一行都没解析出来又没有任何报错，说明文件不是预期的文本数据
     * （空文件、只有注释、或误指了二进制文件），必须明确提示，
     * 否则现场看着“成功 0 条”会误以为程序坏了。 */
    if (st.loaded == 0 && st.skipped == 0) {
        printf(" [提示] 文件中没有可解析的数据行（可能是空文件、只有注释，或并非文本数据）。\n");
    }
    printf(" 本次载入 %d 条，现有累计 %d 条（载入不会清掉已有数据；要换成一套新数据请先用 11 清空）。\n",
           st.loaded, sys->list.count);
}

static void do_query(PkgSystem *sys)
{
    char id[64];
    Package *p;
    PkgCols cols;
    printf(" 请输入单号 > ");
    if (!read_input(id, sizeof(id)) || id[0] == '\0') return;
    p = pkg_find(sys, id);
    if (!p) {
        printf(" [未找到] 单号 %s 不存在。\n", id);
        return;
    }
    pkg_cols_init(&cols, sys);
    printf("\n 查询结果：\n");
    pkg_print_header(&cols);
    pkg_print_one(p, 1, &cols);
}

static void do_modify(PkgSystem *sys)
{
    char id[64], val[128];
    char msg[128];
    int field;
    Package *p;
    PkgCols cols;
    ErrorCode ec;

    printf(" 请输入单号 > ");
    if (!read_input(id, sizeof(id)) || id[0] == '\0') return;
    p = pkg_find(sys, id);
    if (!p) { printf(" [未找到] 单号 %s 不存在。\n", id); return; }

    pkg_cols_init(&cols, sys);
    printf("\n 当前记录：\n");
    pkg_print_header(&cols);
    pkg_print_one(p, 1, &cols);

    printf("\n 可修改字段：1 收件人  2 宿舍楼  3 重量  4 加急标志\n 请选择 > ");
    if (!read_input(val, sizeof(val)) || !cd_parse_int(val, &field)) return;
    if (field < 1 || field > 4) { printf(" [拒绝] 字段编号无效。\n"); return; }

    printf(" 请输入新值 > ");
    if (!read_input(val, sizeof(val))) return;

    ec = pkg_modify_field(sys, id, field, val, msg, sizeof(msg));
    if (ec != ERR_OK) {
        printf(" [拒绝] 修改失败：%s\n", err_text(ec));
        return;
    }
    printf(" [成功] 修改完成（%s）\n", msg);

    p = pkg_find(sys, id);
    if (p) { printf("\n 修改后：\n"); pkg_print_header(&cols); pkg_print_one(p, 1, &cols); }
}

/* 货架位状态对比的两个小工具定义在功能2 段落，功能1 的删除也会用到 */
static int  slot_to_shelf(const char *slotCode, char *out, size_t cap);
static void print_slot_change(const char *what, const char *slotCode,
                              int occBefore, int freeBefore,
                              int shelfUsedBefore, int shelfFreeBefore,
                              const ShelfTree *t);

static void do_delete(PkgSystem *sys)
{
    char id[64], confirm[16];
    char slotBefore[PKG_SLOT_LEN] = "-";
    char shelfCode[SLOT_CODE_LEN] = "";
    Package backup;
    Package *p;
    ErrorCode ec;
    int occBefore = 0, freeBefore = 0, shelfUsedBefore = 0, shelfFreeBefore = 0, sSlots = 0;

    printf(" 请输入要删除的单号 > ");
    if (!read_input(id, sizeof(id)) || id[0] == '\0') return;
    p = pkg_find(sys, id);
    if (!p) { printf(" [未找到] 单号 %s 不存在。\n", id); return; }

    printf(" 确认删除 %s ？(y/N) > ", id);
    if (!read_input(confirm, sizeof(confirm))) return;
    if (!(confirm[0] == 'y' || confirm[0] == 'Y')) { printf(" 已取消。\n"); return; }

    /* 删除会连带释放货架位，先把"删除前"的占用状态存下来，删完才能打印对比 */
    snprintf(slotBefore, sizeof(slotBefore), "%s", p->slot);
    if (sys->shelf) {
        occBefore = sys->shelf->occupiedCount;
        freeBefore = sys->shelf->freeCount;
        if (strcmp(slotBefore, "-") != 0 &&
            slot_to_shelf(slotBefore, shelfCode, sizeof(shelfCode))) {
            shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &shelfUsedBefore, &shelfFreeBefore);
        }
    }

    ec = pkg_remove(sys, id, &backup);
    if (ec == ERR_STATE) {
        printf(" [拒绝] 该包裹已取件，不允许删除。\n");
        return;
    }
    if (ec != ERR_OK) { printf(" [失败] %s\n", err_text(ec)); return; }

    op_queue_push(&sys->ops, OP_DELETE, backup.id, backup.slot, "按单号删除");
    printf(" [成功] 已删除 %s（%s / %s）\n", backup.id, backup.receiver, backup.building);
    if (sys->shelf && strcmp(slotBefore, "-") != 0) {
        print_slot_change("删除并释放货架位", slotBefore,
                          occBefore, freeBefore, shelfUsedBefore, shelfFreeBefore, sys->shelf);
    }
    printf(" 当前剩余 %d 条记录。\n", sys->list.count);
}

static void do_manual_entry(PkgSystem *sys)
{
    Package pkg;
    char buf[128];
    ErrorCode ec;

    memset(&pkg, 0, sizeof(pkg));
    printf("\n 手工录入包裹（直接回车放弃录入）\n");

    printf(" 单号        > ");
    if (!read_input(buf, sizeof(buf)) || buf[0] == '\0') return;
    if (strlen(buf) >= PKG_ID_LEN) {
        printf(" [拒绝] 单号过长（最多 %d 字节，一个汉字算 3 字节）。\n", PKG_ID_LEN - 1);
        return;
    }
    snprintf(pkg.id, sizeof(pkg.id), "%.*s", (int)sizeof(pkg.id) - 1, buf);

    printf(" 取件码      > ");
    if (!read_input(buf, sizeof(buf)) || buf[0] == '\0') { printf(" [拒绝] 取件码不能为空。\n"); return; }
    if (strlen(buf) >= PKG_CODE_LEN) {
        printf(" [拒绝] 取件码过长（最多 %d 字节）。\n", PKG_CODE_LEN - 1);
        return;
    }
    snprintf(pkg.pickCode, sizeof(pkg.pickCode), "%.*s", (int)sizeof(pkg.pickCode) - 1, buf);

    printf(" 收件人      > ");
    if (!read_input(buf, sizeof(buf)) || buf[0] == '\0') { printf(" [拒绝] 收件人不能为空。\n"); return; }
    if (strlen(buf) >= PKG_NAME_LEN) {
        printf(" [拒绝] 收件人过长（最多 %d 字节）。\n", PKG_NAME_LEN - 1);
        return;
    }
    snprintf(pkg.receiver, sizeof(pkg.receiver), "%.*s", (int)sizeof(pkg.receiver) - 1, buf);

    printf(" 宿舍楼      > ");
    if (!read_input(buf, sizeof(buf)) || buf[0] == '\0') { printf(" [拒绝] 宿舍楼不能为空。\n"); return; }
    if (strlen(buf) >= PKG_BLDG_LEN) {
        printf(" [拒绝] 宿舍楼名过长（最多 %d 字节）。\n", PKG_BLDG_LEN - 1);
        return;
    }
    snprintf(pkg.building, sizeof(pkg.building), "%.*s", (int)sizeof(pkg.building) - 1, buf);

    printf(" 重量(kg)    > ");
    if (!read_input(buf, sizeof(buf))) return;
    if (!cd_parse_double(buf, &pkg.weight) || pkg.weight <= 0.0 || pkg.weight > PKG_WEIGHT_MAX) {
        printf(" [拒绝] 重量必须是正实数且不超过 %.0f kg。\n", PKG_WEIGHT_MAX);
        return;
    }

    printf(" 加急(0/1)   > ");
    if (!read_input(buf, sizeof(buf))) return;
    if (!cd_parse_int(buf, &pkg.urgent) || (pkg.urgent != 0 && pkg.urgent != 1)) {
        printf(" [拒绝] 加急标志只能是 0 或 1。\n");
        return;
    }

    printf(" 入库时间(12位 YYYYMMDDHHMM) > ");
    if (!read_input(buf, sizeof(buf))) return;
    if (!cd_parse_time12(buf)) { printf(" [拒绝] 时间格式非法。\n"); return; }
    snprintf(pkg.inTime, sizeof(pkg.inTime), "%.*s", (int)sizeof(pkg.inTime) - 1, buf);

    snprintf(pkg.slot, sizeof(pkg.slot), "-");
    pkg.status = PKG_IN_STOCK;

    ec = pkg_add(sys, &pkg);
    if (ec == ERR_DUP_KEY) {
        printf(" [拒绝] 单号 %s 已存在，录入被拒绝。\n", pkg.id);
        return;
    }
    if (ec != ERR_OK) { printf(" [失败] %s\n", err_text(ec)); return; }

    op_queue_push(&sys->ops, OP_INBOUND, pkg.id, pkg.slot, pkg.building);
    printf(" [成功] 已录入 %s（%s / %s / %.2fkg%s）\n", pkg.id, pkg.receiver,
           pkg.building, pkg.weight, pkg.urgent ? " / 加急" : "");
    if (strcmp(pkg.slot, "-") == 0) {
        printf(" [提示] 货架位不足，该包裹状态为「待上架」，可用菜单 12 指定货架位。\n");
    } else {
        printf(" 自动分配货架位：%s\n", pkg.slot);
    }
    printf(" 当前共 %d 条记录。\n", sys->list.count);
}

/* ------------------------------ 功能2：货架 ------------------------------ */

static void do_load_shelf(ShelfTree *t, const char *fileName, int askPath)
{
    char path[512];
    char real[512];
    LoadStats st;
    ErrorCode ec;

    load_stats_init(&st);

    if (askPath) {
        printf(" 请输入货架数据文件路径（可直接回车使用默认 data/%s）：", fileName);
        if (!read_input(path, sizeof(path)) || path[0] == '\0') {
            snprintf(path, sizeof(path), "%s", fileName);
        }
    } else {
        snprintf(path, sizeof(path), "%s", fileName);
    }
    {
        char clean[512];
        cd_clean_path(path, clean, sizeof(clean));
        snprintf(path, sizeof(path), "%s", clean);
    }

    if (path[0] == '\0') { printf(" [警告] 路径为空。\n"); return; }

    if (cd_locate_file(path, real, sizeof(real)) != 0) {
        printf(" [警告] 货架文件不存在或无权限：%s\n", path);
        printf("         货架树为空，包裹入库后会保持「待上架」状态。\n");
        return;
    }

    printf("\n 正在载入货架数据：%s\n", real);
    ec = shelf_load_file(t, real, &st);
    if (ec != ERR_OK) {
        printf(" [失败] %s：%s\n", real, err_text(ec));
        return;
    }
    load_stats_report("货架位", &st);
    if (st.loaded == 0 && st.skipped == 0) {
        printf(" [提示] 文件中没有可解析的货架行（可能是空文件或只有注释）。\n");
    }
    printf(" 货架结构：%d 区 / %d 架 / %d 层节点 / %d 位（已占 %d，空 %d）\n",
           t->zoneCount, t->shelfCount, t->levelCount, t->slotCount,
           t->occupiedCount, t->freeCount);
    if (t->occupiedCount > 0) {
        printf(" 其中 %d 个货架位在文件里已带单号；随后载入包裹清单时，同单号会沿用这些位置。\n",
               t->occupiedCount);
    }
}

/* 货架位编码 "A-01-1-01" → 所在架 "A-01"；编码非法时返回 0 */
static int slot_to_shelf(const char *slotCode, char *out, size_t cap)
{
    const char *d1 = strchr(slotCode, '-');
    const char *d2;
    size_t len;
    if (!d1) return 0;
    d2 = strchr(d1 + 1, '-');
    if (!d2) return 0;
    len = (size_t)(d2 - slotCode);
    if (len == 0 || len >= cap) return 0;
    memcpy(out, slotCode, len);
    out[len] = '\0';
    return 1;
}

/* 上架 / 下架 / 删除后的"状态变化"记录（任务书功能2 交付项） */
static void print_slot_change(const char *what, const char *slotCode,
                              int occBefore, int freeBefore,
                              int shelfUsedBefore, int shelfFreeBefore,
                              const ShelfTree *t)
{
    char shelfCode[SLOT_CODE_LEN] = "";
    int slots = 0, used = 0, freeN = 0;

    printf(" [状态变化] %s：全库 已占 %d → %d，空 %d → %d\n",
           what, occBefore, t->occupiedCount, freeBefore, t->freeCount);
    if (slot_to_shelf(slotCode, shelfCode, sizeof(shelfCode)) &&
        shelf_shelf_slots(t, shelfCode, &slots, &used, &freeN)) {
        printf("            %s 架：已占 %d → %d / %d 位，空 %d → %d\n",
               shelfCode, shelfUsedBefore, used, slots, shelfFreeBefore, freeN);
    }
}

static void do_shelf_attach(PkgSystem *sys)
{
    char id[64], code[SLOT_CODE_LEN];
    char shelfCode[SLOT_CODE_LEN];
    char already[SLOT_CODE_LEN];
    Package *p;
    SNode *slot;
    ErrorCode ec;
    int occBefore, freeBefore, shelfUsedBefore = 0, shelfFreeBefore = 0, sSlots = 0;

    printf(" 请输入要上架的单号 > ");
    if (!read_input(id, sizeof(id)) || id[0] == '\0') return;
    p = pkg_find(sys, id);
    if (!p) { printf(" [未找到] 单号 %s 不存在。\n", id); return; }
    if (p->status == PKG_PICKED) { printf(" [拒绝] 该包裹已取件，不能再上架。\n"); return; }
    if (strcmp(p->slot, "-") != 0) {
        printf(" [拒绝] 该包裹已经在货架位 %s，请先下架再改位。\n", p->slot);
        return;
    }
    /* 防"同一单号挂两处"：记录里的货架位是 "-"，但树里可能还挂着（手工改过数据才会出现），
     * 不查就会让同一单号在两个位上各挂一次。 */
    if (shelf_find_by_pkg(sys->shelf, p->id, already, sizeof(already))) {
        printf(" [拒绝] 单号 %s 已挂在货架位 %s，与包裹记录的「未上架」不一致，请先核对数据。\n",
               p->id, already);
        return;
    }

    printf(" 目标货架位（例 A-03-2-05）> ");
    if (!read_input(code, sizeof(code)) || code[0] == '\0') return;
    slot = shelf_find_slot(sys->shelf, code);
    if (!slot) { printf(" [未找到] 货架位 %s 不存在，请检查编码格式「区-架号-层号-位号」。\n", code); return; }
    if (slot->occupied) {
        printf(" [拒绝] 货架位 %s 已被 %s 占用。\n", code, slot->pkgId);
        return;
    }

    occBefore = sys->shelf->occupiedCount;
    freeBefore = sys->shelf->freeCount;
    if (slot_to_shelf(code, shelfCode, sizeof(shelfCode))) {
        shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &shelfUsedBefore, &shelfFreeBefore);
    }

    ec = shelf_attach(sys->shelf, code, p->id);
    if (ec != ERR_OK) { printf(" [失败] %s\n", err_text(ec)); return; }
    snprintf(p->slot, sizeof(p->slot), "%s", code);
    op_queue_push(&sys->ops, OP_SHELVE, p->id, p->slot, "指定货架位上架");
    printf(" [成功] %s 已上架到 %s。\n", p->id, p->slot);
    print_slot_change("上架", code, occBefore, freeBefore, shelfUsedBefore, shelfFreeBefore, sys->shelf);
}

static void do_shelf_detach(PkgSystem *sys)
{
    char id[64], old[SLOT_CODE_LEN];
    char shelfCode[SLOT_CODE_LEN];
    Package *p;
    ErrorCode ec;
    int occBefore, freeBefore, shelfUsedBefore = 0, shelfFreeBefore = 0, sSlots = 0;

    printf(" 请输入要下架的单号 > ");
    if (!read_input(id, sizeof(id)) || id[0] == '\0') return;
    p = pkg_find(sys, id);
    if (!p) { printf(" [未找到] 单号 %s 不存在。\n", id); return; }
    if (strcmp(p->slot, "-") == 0) { printf(" [拒绝] 该包裹当前未上架，无需下架。\n"); return; }

    snprintf(old, sizeof(old), "%s", p->slot);
    occBefore = sys->shelf->occupiedCount;
    freeBefore = sys->shelf->freeCount;
    if (slot_to_shelf(old, shelfCode, sizeof(shelfCode))) {
        shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &shelfUsedBefore, &shelfFreeBefore);
    }

    ec = shelf_detach(sys->shelf, old, NULL, 0);
    if (ec != ERR_OK) { printf(" [失败] 释放货架位 %s 失败：%s\n", old, err_text(ec)); return; }
    snprintf(p->slot, sizeof(p->slot), "-");
    op_queue_push(&sys->ops, OP_OFFSHELF, p->id, old, "按单号下架");
    printf(" [成功] %s 已下架，释放货架位 %s（包裹仍在库，记录货架位为「-」）。\n", p->id, old);
    print_slot_change("下架", old, occBefore, freeBefore, shelfUsedBefore, shelfFreeBefore, sys->shelf);
}

static void do_shelf_rebuild(PkgSystem *sys, ShelfTree *t)
{
    char line[64];
    int choice, nz = 2, ns = 3, nl = 2, np = 5;
    ShelfTree tmp;

    if (sys->list.count > 0) {
        printf(" [拒绝] 当前还有 %d 条包裹占用货架位，重建会让它们全部失去货架位。\n",
               sys->list.count);
        printf("         请先用主菜单 11「清空并重置数据」再重建。\n");
        return;
    }

    printf(" 1. 从文件重载（默认 data/shelf_init.txt）\n");
    printf(" 2. 按参数生成（现场没有货架文件时用）\n");
    printf(" 0. 取消\n 请选择 > ");
    if (!read_input(line, sizeof(line)) || line[0] == '\0') return;
    if (!cd_parse_int(line, &choice)) { printf(" 无效输入。\n"); return; }
    if (choice == 0) { printf(" 已取消，原货架树保持不变。\n"); return; }
    if (choice != 1 && choice != 2) { printf(" 无效选项：%d，原货架树保持不变。\n", choice); return; }

    /* 关键改动：先在临时树上建，建成功再整体替换。
     * 2026-12-07 复查发现：原实现先把 t 清空再去读文件/校验参数，
     * 只要路径敲错或参数越界，原来的货架树就没了（虽然还能重新载入，但演示时会很尴尬）。 */
    if (choice == 1) {
        shelf_tree_init(&tmp);
        do_load_shelf(&tmp, "shelf_init.txt", 1);
        if (tmp.slotCount == 0) {
            shelf_tree_free(&tmp);
            printf(" [已取消] 没有载入任何货架位（文件不存在/为空/只有注释），原货架树保持不变。\n");
            return;
        }
        shelf_tree_free(t);
        *t = tmp;
        printf(" [已替换] 货架树已换成新载入的结构：%d 区 / %d 架 / %d 位。\n",
               t->zoneCount, t->shelfCount, t->slotCount);
        return;
    }

    printf(" 区数（默认 2）> ");
    if (read_input(line, sizeof(line)) && line[0]) { if (!cd_parse_int(line, &nz)) { printf(" [拒绝] 须为整数，原货架树保持不变。\n"); return; } }
    printf(" 每区架数（默认 3）> ");
    if (read_input(line, sizeof(line)) && line[0]) { if (!cd_parse_int(line, &ns)) { printf(" [拒绝] 须为整数，原货架树保持不变。\n"); return; } }
    printf(" 每架层数（默认 2）> ");
    if (read_input(line, sizeof(line)) && line[0]) { if (!cd_parse_int(line, &nl)) { printf(" [拒绝] 须为整数，原货架树保持不变。\n"); return; } }
    printf(" 每层位数（默认 5）> ");
    if (read_input(line, sizeof(line)) && line[0]) { if (!cd_parse_int(line, &np)) { printf(" [拒绝] 须为整数，原货架树保持不变。\n"); return; } }

    shelf_tree_init(&tmp);
    {
        ErrorCode ec = shelf_build(&tmp, nz, ns, nl, np);
        if (ec != ERR_OK) {
            shelf_tree_free(&tmp);
            printf(" [拒绝] 建树失败：%s\n", err_text(ec));
            printf("         允许范围：区数 1~26，每区架数 1~999，每架层数 1~99，每层位数 1~999，\n");
            printf("         且 四者相乘 ≤ %d 位（防止误输入把内存和运行时间撑爆）。原货架树保持不变。\n",
                   SHELF_SLOT_MAX);
            return;
        }
    }
    shelf_tree_free(t);
    *t = tmp;
    printf(" [成功] 已生成货架树：%d 区 / %d 架 / %d 层节点 / %d 位（全空）\n",
           t->zoneCount, t->shelfCount, t->levelCount, t->slotCount);
}

/* 任务书功能2 要求的「取件码 → 货架位映射」：键是取件码的链地址法哈希表，
 * 查到包裹记录后直接拿 p->slot 就是货架位，全程 O(1)，不需要遍历货架树。 */
static void do_lookup_by_code(PkgSystem *sys)
{
    char code[PKG_CODE_LEN];
    Package *p;
    SNode *slot;
    long sP, fP;

    printf(" 请输入取件码 > ");
    if (!read_input(code, sizeof(code)) || code[0] == '\0') return;

    sP = sys->codeHash.succProbes;
    fP = sys->codeHash.failProbes;
    p = pkg_find_by_code(sys, code);
    if (!p) {
        printf(" [未找到] 没有取件码为 %s 的包裹（哈希探测 %ld 次，可直接判定不存在）。\n",
               code, sys->codeHash.failProbes - fP);
        return;
    }

    printf(" [命中] 取件码 %s → 单号 %s（%s / %s，%.2f kg%s）\n",
           code, p->id, p->receiver, p->building, p->weight, p->urgent ? " / 加急" : "");
    printf("        哈希探测 %ld 次；对照：顺序查找平均要比较 %.1f 条记录\n",
           sys->codeHash.succProbes - sP, (double)(sys->list.count + 1) / 2.0);

    if (strcmp(p->slot, "-") == 0) {
        printf("        货架位：未上架（待上架，可用 8 指定货架位）\n");
        return;
    }
    slot = shelf_find_slot(sys->shelf, p->slot);
    printf("        货架位：%s", p->slot);
    if (slot && slot->parent && slot->parent->parent && slot->parent->parent->parent) {
        printf("（%s 区 / %s 架 / 第 %s 层 / %s 号位）",
               slot->parent->parent->parent->name,
               slot->parent->parent->name,
               slot->parent->name,
               slot->name);
    }
    printf("\n");
}

static void shelf_menu(PkgSystem *sys, ShelfTree *t)
{
    char line[64];
    int choice, running = 1;

    while (running) {
        cd_clear();
        printf("\n");
        cd_rule(66, '=');
        printf("   功能2：货架位管理（孩子表示法的树 + 非递归层序遍历）\n");
        cd_rule(66, '=');
        printf("   规模：%d 区 / %d 架 / %d 层节点 / %d 位（已占 %d，空 %d）\n",
               t->zoneCount, t->shelfCount, t->levelCount, t->slotCount,
               t->occupiedCount, t->freeCount);
        cd_rule(66, '-');
        printf("   1. 货架树层级结构（缩进树）        2. 货架占用表（每架网格）\n");
        printf("   3. 前序遍历 / 后序遍历             4. 层序遍历（含队列峰值）\n");
        printf("   5. 按区遍历                        6. 按架遍历\n");
        printf("   7. 空位查询（全部 / 按区 / 按架）   8. 指定货架位上架\n");
        printf("   9. 按单号下架                     10. 货架统计（含峰值估算）\n");
        printf("  11. 重建货架（按参数 / 从文件）\n");
        printf("  12. 按取件码查货架位（取件码哈希映射）\n");
        printf("   0. 返回主菜单\n");
        cd_rule(66, '-');
        printf(" 请选择 > ");

        if (!read_input(line, sizeof(line))) return;
        if (line[0] == '\0') continue;
        if (!cd_parse_int(line, &choice)) { printf(" 无效输入，请输入数字编号。\n"); cd_pause(); continue; }

        switch (choice) {
        case 1:
            shelf_print_tree(t);
            break;
        case 2:
            shelf_print_grid(t);
            break;
        case 3:
            shelf_print_preorder(t);
            shelf_print_postorder(t);
            break;
        case 4:
            shelf_print_levelorder(t);
            break;
        case 5: {
            char zone[SNODE_NAME_LEN];
            printf(" 请输入区名（如 A，直接回车=全部区）> ");
            if (!read_input(zone, sizeof(zone))) break;
            shelf_print_by_zone(t, zone[0] ? zone : NULL);
            break;
        }
        case 6: {
            char sc[SLOT_CODE_LEN];
            printf(" 请输入货架编码（如 A-01，直接回车=全部架）> ");
            if (!read_input(sc, sizeof(sc))) break;
            shelf_print_by_shelf(t, sc[0] ? sc : NULL);
            break;
        }
        case 7: {
            char sub[16], scope[SLOT_CODE_LEN];
            printf(" 1. 全部空位   2. 按区   3. 按架   0. 取消 > ");
            if (!read_input(sub, sizeof(sub)) || sub[0] == '\0') break;
            scope[0] = '\0';
            if (strcmp(sub, "2") == 0) {
                printf(" 区名（如 A）> ");
                if (!read_input(scope, sizeof(scope)) || scope[0] == '\0') break;
            } else if (strcmp(sub, "3") == 0) {
                printf(" 货架编码（如 A-01）> ");
                if (!read_input(scope, sizeof(scope)) || scope[0] == '\0') break;
            } else if (strcmp(sub, "1") != 0) {
                break;
            }
            shelf_print_free(t, scope[0] ? scope : NULL);
            break;
        }
        case 8:
            do_shelf_attach(sys);
            break;
        case 9:
            do_shelf_detach(sys);
            break;
        case 10:
            shelf_print_stats(t);
            break;
        case 11:
            do_shelf_rebuild(sys, t);
            break;
        case 12:
            do_lookup_by_code(sys);
            break;
        case 0:
            running = 0;
            continue;
        default:
            printf(" 无效选项：%d\n", choice);
            break;
        }
        cd_pause();
    }
}

/* ------------------------------ T4：取件与误取撤销 ------------------------------ */
/* 任务书第 4 项「误取撤销」的落地。
 * 业务规则（状态校验、摘链、压栈、还原）在 package.c 的 pkg_pick / pkg_undo_pick；
 * 这里只负责交互和展示：确认、打印前后状态、把失败原因说清楚。 */

static void do_pick(PkgSystem *sys)
{
    char key[64], confirm[16], msg[192];
    char old[PKG_SLOT_LEN] = "-";
    char shelfCode[SLOT_CODE_LEN] = "";
    Package *p;
    PickRecord rec;
    PkgCols cols;
    ErrorCode ec;
    int byCode = 0;
    int occBefore = 0, freeBefore = 0, shelfUsedBefore = 0, shelfFreeBefore = 0, sSlots = 0;

    printf(" 请输入单号或取件码 > ");
    if (!read_input(key, sizeof(key)) || key[0] == '\0') return;

    /* 先按单号精确查，查不到再按取件码查：现场取件通常报的是取件码 */
    p = pkg_find(sys, key);
    if (!p) {
        p = pkg_find_by_code(sys, key);
        byCode = (p != NULL);
    }
    if (!p) {
        printf(" [未找到] 单号/取件码 %s 都不存在。\n", key);
        return;
    }
    if (byCode) printf(" [提示] %s 是取件码，对应单号 %s\n", key, p->id);

    pkg_cols_init(&cols, sys);
    printf("\n 待取件记录：\n");
    pkg_print_header(&cols);
    pkg_print_one(p, 1, &cols);

    if (p->status != PKG_IN_STOCK) {
        printf(" [拒绝] 该包裹当前状态为「%s」，不能取件。\n", pkg_status_text(p->status));
        return;
    }

    printf("\n 确认办理取件？(y/N) > ");
    if (!read_input(confirm, sizeof(confirm))) return;
    if (!(confirm[0] == 'y' || confirm[0] == 'Y')) {
        printf(" 已取消，未做任何修改。\n");
        return;
    }

    snprintf(old, sizeof(old), "%s", p->slot);
    if (sys->shelf) {
        occBefore = sys->shelf->occupiedCount;
        freeBefore = sys->shelf->freeCount;
        if (strcmp(old, "-") != 0 && slot_to_shelf(old, shelfCode, sizeof(shelfCode))) {
            shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &shelfUsedBefore, &shelfFreeBefore);
        }
    }

    msg[0] = '\0';
    ec = pkg_pick(sys, p->id, &rec, msg, sizeof(msg));
    if (ec != ERR_OK) {
        /* 失败时 pkg_pick 会把具体原因写进 msg（货架位不一致 ≠ 单号不存在） */
        printf(" [拒绝] 取件失败：%s\n", msg[0] ? msg : err_text(ec));
        return;
    }
    printf(" [成功] %s\n", msg);
    if (sys->shelf && strcmp(old, "-") != 0) {
        print_slot_change("取件", old, occBefore, freeBefore,
                          shelfUsedBefore, shelfFreeBefore, sys->shelf);
    }
    printf(" 已压入撤销栈（当前 %d 层），可用「撤销最近一次取件」原样退回。\n",
           pick_stack_depth(&sys->picks));
}

static void do_undo_pick(PkgSystem *sys)
{
    char confirm[16], msg[192];
    char shelfCode[SLOT_CODE_LEN] = "";
    Package *p;
    PickRecord top, rec;
    SNode *sn;
    ErrorCode ec;
    int occBefore = 0, freeBefore = 0, shelfUsedBefore = 0, shelfFreeBefore = 0, sSlots = 0;

    if (pick_stack_depth(&sys->picks) == 0) {
        printf(" [提示] 撤销栈为空：还没有「取件后待撤销」的记录。\n");
        return;
    }

    pick_stack_peek(&sys->picks, &top);
    printf("\n 栈顶记录（本次撤销针对它）：\n");
    printf("   单号       %s\n", top.id);
    printf("   原货架位   %s\n", strcmp(top.slot, "-") == 0 ? "-（原本未上架）" : top.slot);
    printf("   原状态     %s\n", pkg_status_text(top.status));

    /* 提前把"会被拒绝"的原因讲清楚，别等用户答完 y 才说不行 */
    p = pkg_find(sys, top.id);
    if (!p) {
        printf("   [注意] 该单号已不在包裹表中，撤销会被拒绝（栈不会弹出）。\n");
    } else {
        printf("   当前状态   %s\n", pkg_status_text(p->status));
        if (p->status != PKG_PICKED) {
            printf("   [注意] 当前状态不是「已取件」，撤销会被拒绝（栈不会弹出）。\n");
        }
        if (strcmp(top.slot, "-") != 0 && sys->shelf) {
            sn = shelf_find_slot(sys->shelf, top.slot);
            if (!sn) {
                printf("   [注意] 原货架位 %s 在货架树中已不存在，撤销会被拒绝。\n", top.slot);
            } else if (sn->occupied && strcmp(sn->pkgId, top.id) != 0) {
                printf("   [注意] 原货架位 %s 目前被 %s 占用，撤销会被拒绝（不会覆盖别人的件）。\n",
                       top.slot, sn->pkgId);
            }
        }
    }

    printf("\n 确认撤销这次取件？(y/N) > ");
    if (!read_input(confirm, sizeof(confirm))) return;
    if (!(confirm[0] == 'y' || confirm[0] == 'Y')) {
        printf(" 已取消，撤销栈保持不变。\n");
        return;
    }

    if (sys->shelf) {
        occBefore = sys->shelf->occupiedCount;
        freeBefore = sys->shelf->freeCount;
        if (strcmp(top.slot, "-") != 0 && slot_to_shelf(top.slot, shelfCode, sizeof(shelfCode))) {
            shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &shelfUsedBefore, &shelfFreeBefore);
        }
    }

    msg[0] = '\0';
    ec = pkg_undo_pick(sys, &rec, msg, sizeof(msg));
    if (ec != ERR_OK) {
        printf(" [拒绝] 撤销失败：%s\n", msg[0] ? msg : err_text(ec));
        printf("         撤销栈未弹出（仍为 %d 层）；先处理占位/状态后可重试。\n",
               pick_stack_depth(&sys->picks));
        return;
    }
    printf(" [已撤销] %s\n", msg);
    if (sys->shelf && strcmp(top.slot, "-") != 0) {
        print_slot_change("撤销取件", top.slot, occBefore, freeBefore,
                          shelfUsedBefore, shelfFreeBefore, sys->shelf);
    }
    printf(" 撤销栈剩余 %d 层。\n", pick_stack_depth(&sys->picks));
}

/* 自检用的遍历上下文：数一遍树里的位，顺手核对每个占用的位 */
typedef struct {
    PkgSystem *sys;
    int        errors;
    int        slots;
    int        occupied;
} CheckCtx;

static void check_slot_visitor(const SNode *n, void *vctx)
{
    CheckCtx *c = (CheckCtx *)vctx;
    Package *p;

    if (n->kind != SN_SLOT) return;
    c->slots++;
    if (!n->occupied) return;
    c->occupied++;

    if (n->pkgId[0] == '\0') {
        printf("   [差异] 货架位 %s 标记为占用，但单号是空的\n", n->code);
        c->errors++;
        return;
    }
    p = id_hash_peek(&c->sys->hash, n->pkgId);
    if (!p) {
        printf("   [差异] 货架位 %s 挂着 %s，但包裹表里没有这个单号（幽灵单号）\n",
               n->code, n->pkgId);
        c->errors++;
        return;
    }
    if (strcmp(p->slot, n->code) != 0) {
        printf("   [差异] 货架位 %s 挂着 %s，但该包裹记录的货架位写的是「%s」\n",
               n->code, n->pkgId, p->slot);
        c->errors++;
    }
}

/* 四条交叉核对：表↔哈希、表→树、树→表、栈↔表。
 * 任何一处对不上都逐条打印，最后给总数；0 处才算通过。 */
static void do_consistency_check(PkgSystem *sys)
{
    CheckCtx ctx;
    char code[SLOT_CODE_LEN];
    int i, shelved = 0, inStock = 0, picked = 0, errBase;

    cd_title("一致性自检：包裹表 ↔ 单号哈希 ↔ 货架树 ↔ 撤销栈");
    ctx.sys = sys;
    ctx.errors = 0;
    ctx.slots = 0;
    ctx.occupied = 0;

    printf(" [1/4] 包裹表 ↔ 单号哈希（每条记录都能被哈希找回）\n");
    errBase = ctx.errors;
    for (i = 0; i < sys->list.capacity; i++) {
        Package *p = sys->list.items[i];
        if (!p) continue;
        if (id_hash_peek(&sys->hash, p->id) != p) {
            printf("   [差异] 包裹 %s 在顺序表里，但哈希查不到它\n", p->id);
            ctx.errors++;
        }
    }
    if (sys->hash.size != sys->list.count) {
        printf("   [差异] 哈希节点数 %d ≠ 表内记录数 %d\n", sys->hash.size, sys->list.count);
        ctx.errors++;
    }
    if (ctx.errors == errBase) {
        printf("   一致（%d 条记录 / 哈希 %d 个节点）\n", sys->list.count, sys->hash.size);
    }

    printf(" [2/4] 包裹表 → 货架树（记录里写的位是否真的挂着它）\n");
    errBase = ctx.errors;
    for (i = 0; i < sys->list.capacity; i++) {
        Package *p = sys->list.items[i];
        SNode *sn;
        if (!p) continue;
        if (p->status == PKG_IN_STOCK) inStock++;
        else if (p->status == PKG_PICKED) picked++;

        if (strcmp(p->slot, "-") == 0) {
            if (sys->shelf && shelf_find_by_pkg(sys->shelf, p->id, code, sizeof(code))) {
                printf("   [差异] 包裹 %s 记录为未上架（-），但树里在 %s 挂着它\n", p->id, code);
                ctx.errors++;
            }
            continue;
        }
        shelved++;
        if (!sys->shelf) {
            printf("   [差异] 包裹 %s 记录货架位 %s，但货架树未挂载\n", p->id, p->slot);
            ctx.errors++;
            continue;
        }
        sn = shelf_find_slot(sys->shelf, p->slot);
        if (!sn) {
            printf("   [差异] 包裹 %s 记录货架位 %s，树里没有这个位\n", p->id, p->slot);
            ctx.errors++;
        } else if (!sn->occupied) {
            printf("   [差异] 包裹 %s 记录货架位 %s，但该位在树里是空的\n", p->id, p->slot);
            ctx.errors++;
        } else if (strcmp(sn->pkgId, p->id) != 0) {
            printf("   [差异] 包裹 %s 记录货架位 %s，但该位在树里挂的是 %s\n",
                   p->id, p->slot, sn->pkgId);
            ctx.errors++;
        }
    }
    if (ctx.errors == errBase) printf("   一致（已上架 %d 条）\n", shelved);

    printf(" [3/4] 货架树 → 包裹表（每个占用的位都有对应记录）\n");
    errBase = ctx.errors;
    if (sys->shelf) {
        shelf_preorder(sys->shelf, check_slot_visitor, &ctx);
    } else {
        printf("   （未挂货架树，跳过）\n");
    }
    if (ctx.errors == errBase) {
        printf("   一致（货架位 %d 个，已占 %d 个）\n", ctx.slots, ctx.occupied);
    }

    printf(" [4/4] 撤销栈 ↔ 包裹表（栈里每条都能还原回去）\n");
    errBase = ctx.errors;
    if (sys->picks.depth == 0) printf("   （空栈，无待撤销记录）\n");
    for (i = 0; i < sys->picks.depth; i++) {
        const PickRecord *r = &sys->picks.items[i];
        Package *p = id_hash_peek(&sys->hash, r->id);
        if (!p) {
            printf("   [差异] 栈内记录 %s 在包裹表中已不存在（悬空记录）\n", r->id);
            ctx.errors++;
            continue;
        }
        if (p->status != PKG_PICKED) {
            printf("   [差异] 栈内 %s 当前状态是「%s」，应为「已取件」\n",
                   r->id, pkg_status_text(p->status));
            ctx.errors++;
        }
        if (strcmp(p->slot, "-") != 0) {
            printf("   [差异] 栈内 %s 取件后货架位应为「-」，实际是 %s\n", r->id, p->slot);
            ctx.errors++;
        }
        if (sys->shelf && strcmp(r->slot, "-") != 0 && !shelf_find_slot(sys->shelf, r->slot)) {
            printf("   [差异] 栈内 %s 的原货架位 %s 在货架树中不存在\n", r->id, r->slot);
            ctx.errors++;
        }
    }
    if (ctx.errors == errBase) printf("   一致（栈深 %d）\n", sys->picks.depth);

    printf("\n");
    if (ctx.errors == 0) {
        printf(" ✓ 自检通过：四条交叉核对 0 处差异（已上架 %d 条 / 在库 %d 条 / 已取件 %d 条）\n",
               shelved, inStock, picked);
    } else {
        printf(" ✗ 自检发现 %d 处差异，见上面的 [差异] 行。\n", ctx.errors);
    }
}

static void pick_menu(PkgSystem *sys)
{
    char line[64];
    int choice, running = 1, i, taken;

    while (running) {
        /* 已取件数直接数记录状态，不拿 pushes-pops 反推：
         * 两者正常情况下相等，但直接数状态更贴近"用户看到的表"，
         * 万一哪天状态被别人改过，这里的数字也不会跟着骗人。 */
        taken = 0;
        for (i = 0; i < sys->list.capacity; i++) {
            if (sys->list.items[i] && sys->list.items[i]->status == PKG_PICKED) taken++;
        }
        cd_clear();
        printf("\n");
        cd_rule(66, '=');
        printf("   T4：取件办理与误取撤销（后进先出的撤销栈）\n");
        cd_rule(66, '=');
        printf("   撤销栈：当前 %d 层（历史峰值 %d，累计压入 %ld / 弹出 %ld）\n",
               sys->picks.depth, sys->picks.peak, sys->picks.pushes, sys->picks.pops);
        printf("   包裹 %d 条 | 已取件 %d 条\n", sys->list.count, taken);
        cd_rule(66, '-');
        printf("   1. 取件办理（按单号或取件码）\n");
        printf("   2. 撤销最近一次取件（出栈还原货架位与状态）\n");
        printf("   3. 查看撤销栈内容\n");
        printf("   4. 一致性自检（包裹表 ↔ 货架树 ↔ 撤销栈）\n");
        printf("   0. 返回主菜单\n");
        cd_rule(66, '-');
        printf(" 请选择 > ");

        if (!read_input(line, sizeof(line))) return;
        if (line[0] == '\0') continue;
        if (!cd_parse_int(line, &choice)) { printf(" 无效输入，请输入数字编号。\n"); cd_pause(); continue; }

        switch (choice) {
        case 1: do_pick(sys); break;
        case 2: do_undo_pick(sys); break;
        case 3:
            pick_stack_print(&sys->picks, "撤销栈内容（栈顶 = 下一次撤销的对象）");
            break;
        case 4: do_consistency_check(sys); break;
        case 0:
            running = 0;
            continue;
        default:
            printf(" 无效选项：%d\n", choice);
            break;
        }
        cd_pause();
    }
}

/* ------------------------------ 功能3：路径规划 ------------------------------ */

#define URGENT_BLDG_MAX 128      /* 加急件楼栋去重后的上限（现场规模远小于此） */
#define ZHAN_MAX        4        /* 驿站顶点上限（教师数据 2 个） */

/* 改边前后的快照：源点最短路 + 全图 MST + 派送楼栋 MST。
 * 任务书要求"改边后重算并对比"，对比必须有"变更前"这一侧的数据。 */
typedef struct {
    int            src;
    int            hasDijkstra;
    DijkstraResult d;
    int            hasFull;
    MstResult      full;
    int            hasSub;
    MstResult      sub;
} RoadSnap;

typedef struct {
    Graph road;        /* 当前图（可被改边） */
    Graph base;        /* 载入时的原图，供「恢复原图」 */
    int   loaded;
    int   modified;    /* 1 = 改过边，680 m 校核不再适用 */
    int   hasBase;     /* 1 = base 是有效副本（区分"从未载入"与"载入过空文件"） */
} RoadCtx;

/* 加急件楼栋：每次从包裹记录实时去重（不写死 6 个楼栋，PROJECT_BRIEF §5） */
static int collect_urgent_buildings(const PkgSystem *sys,
                                    char list[][GRAPH_NAME_LEN], int max)
{
    int i, n = 0, k;
    for (i = 0; i < sys->list.capacity; i++) {
        Package *p = sys->list.items[i];
        if (!p || !p->urgent || p->status == PKG_REMOVED) continue;
        for (k = 0; k < n; k++) {
            if (strcmp(list[k], p->building) == 0) break;
        }
        if (k == n && n < max) {
            snprintf(list[n], GRAPH_NAME_LEN, "%s", p->building);
            n++;
        }
    }
    return n;
}

/* 名字里含"驿站"的顶点（不写死"驿站1/驿站2"） */
/* 收集名字含"驿站"的顶点：最多填 max 个，*outTotal 回填实际找到的总数
 * （总数 > max 时由调用方提示"只取前 max 个"，不静默截断，DEBUG_LOG #40）。 */
static int collect_zhan(const Graph *g, int *out, int max, int *outTotal)
{
    int v, n = 0, total = 0;
    for (v = 0; v < g->V; v++) {
        if (!strstr(graph_vertex_name(g, v), "驿站")) continue;
        total++;
        if (n < max) out[n++] = v;
    }
    if (outTotal) *outTotal = total;
    return n;
}

static void road_headline(const RoadCtx *c)
{
    long full;
    double density = 0.0;
    const Graph *g = &c->road;

    if (!c->loaded || g->V == 0) {
        printf(" 图：尚未载入（主菜单 13 → 3 可指定路径载入）\n");
        return;
    }
    full = (long)g->V * (g->V - 1) / 2;
    if (full > 0) density = 100.0 * (double)g->E / (double)full;
    printf(" 图：%d 顶点 / %d 条无向边，稠密度 %.1f%%%s\n",
           g->V, g->E, density,
           c->modified ? "（已修改，680 m 参考值不适用）" : "");
}

static void road_ctx_init(RoadCtx *c)
{
    graph_init(&c->road);
    graph_init(&c->base);
    c->loaded = 0;
    c->modified = 0;
    c->hasBase = 0;
}

static void road_ctx_free(RoadCtx *c)
{
    graph_free(&c->road);
    graph_free(&c->base);
}

/* 启动时自动载入教师道路数据（与包裹/货架一致：启动即可演示） */
static void road_boot(RoadCtx *c)
{
    char real[512];
    LoadStats st;
    ErrorCode ec;

    road_ctx_init(c);
    if (cd_locate_file("roads_init.txt", real, sizeof(real)) != 0) {
        printf(" [警告] 道路数据 roads_init.txt 未找到，功能3 暂无可用的图；\n");
        printf("         可用主菜单 13 → 3 指定路径载入，或手工录入数据文件后重载。\n");
        return;
    }
    load_stats_init(&st);
    ec = graph_load_file(&c->road, real, &st);
    if (ec != ERR_OK) {
        printf(" [失败] 载入道路数据：%s\n", err_text(ec));
        return;
    }
    c->loaded = 1;
    if (graph_clone(&c->base, &c->road) != ERR_OK) {
        printf(" [警告] 原图副本保存失败，「恢复原图」将不可用。\n");
    } else {
        c->hasBase = 1;      /* 空图也算有效副本：恢复后应回到"空图"而不是报"没有副本" */
    }
    load_stats_report("道路图", &st);
    if (st.loaded == 0 && st.skipped == 0) {
        printf(" [提示] 文件中没有可解析的道路行（可能是空文件、只有注释，或并非文本数据）。\n");
    }
    road_headline(c);
}

static int choose_source(const Graph *g, int *outSrc)
{
    int zhan[ZHAN_MAX], nz, i, sel, total = 0;
    char line[64];

    nz = collect_zhan(g, zhan, ZHAN_MAX, &total);
    if (nz == 0) {
        printf(" 图中没有名字含「驿站」的顶点，请输入源点楼栋名 > ");
        if (!read_input(line, sizeof(line)) || line[0] == '\0') return 0;
        i = graph_vertex_lookup(g, line);
        if (i < 0) { printf(" [未找到] 图中没有楼栋 %s。\n", line); return 0; }
        *outSrc = i;
        return 1;
    }
    if (nz == 1) { *outSrc = zhan[0]; return 1; }

    if (total > nz) {
        printf(" [提示] 图中含「驿站」的顶点共 %d 个，超过上限 %d，仅列出前 %d 个。\n",
               total, ZHAN_MAX, nz);
    }
    printf(" 源点候选：\n");
    for (i = 0; i < nz; i++) {
        printf("   %d. %s（编号 %d）\n", i + 1,
               graph_vertex_name(g, zhan[i]), zhan[i]);
    }
    printf(" 请选择（直接回车默认 1）> ");
    if (!read_input(line, sizeof(line))) return 0;
    if (line[0] == '\0') { *outSrc = zhan[0]; return 1; }
    if (!cd_parse_int(line, &sel) || sel < 1 || sel > nz) {
        printf(" [拒绝] 无效选择。\n");
        return 0;
    }
    *outSrc = zhan[sel - 1];
    return 1;
}

static void snap_init(RoadSnap *s)
{
    memset(s, 0, sizeof(*s));
    s->src = -1;
    dijkstra_result_init(&s->d);
    mst_result_init(&s->full);
    mst_result_init(&s->sub);
}

static void snap_free(RoadSnap *s)
{
    dijkstra_result_free(&s->d);
    mst_result_free(&s->full);
    mst_result_free(&s->sub);
}

/* 抓一份快照：默认源点 = 第一个驿站（教师数据即 驿站1） */
static void snap_capture(RoadCtx *c, PkgSystem *sys, RoadSnap *s)
{
    int zhan[ZHAN_MAX], nz, i, nsub = 0, n;
    int sub[URGENT_BLDG_MAX + ZHAN_MAX];
    char names[URGENT_BLDG_MAX][GRAPH_NAME_LEN];

    snap_init(s);

    nz = collect_zhan(&c->road, zhan, ZHAN_MAX, NULL);
    if (nz > 0) {
        s->src = zhan[0];
        if (graph_dijkstra(&c->road, s->src, &s->d) == ERR_OK) s->hasDijkstra = 1;
    }
    if (graph_prim(&c->road, NULL, 0, &s->full) == ERR_OK) s->hasFull = 1;

    n = collect_urgent_buildings(sys, names, URGENT_BLDG_MAX);
    for (i = 0; i < n; i++) {
        int v = graph_vertex_lookup(&c->road, names[i]);
        if (v >= 0) sub[nsub++] = v;
    }
    if (nsub > 0 && graph_prim(&c->road, sub, nsub, &s->sub) == ERR_OK) s->hasSub = 1;
}

static int mst_find_edge(const MstResult *r, int u, int v)
{
    int i;
    for (i = 0; i < r->count; i++) {
        if ((r->edges[i].u == u && r->edges[i].v == v) ||
            (r->edges[i].u == v && r->edges[i].v == u)) return i;
    }
    return -1;
}

/* "变更前 / 变更后 / 差异" 的 MST 部分：按边集做差 */
static void mst_diff_print(const Graph *g, const char *label,
                           const MstResult *b, const MstResult *a)
{
    int i, k, changed = 0;

    printf("\n【%s】\n", label);
    printf("   变更前 %d 条边 / %ld m     变更后 %d 条边 / %ld m     差异 %+ld m\n",
           b->count, b->weight, a->count, a->weight, a->weight - b->weight);
    for (i = 0; i < b->count; i++) {
        k = mst_find_edge(a, b->edges[i].u, b->edges[i].v);
        if (k < 0) {
            printf("     - 移除  %s - %s（%d m）\n",
                   graph_vertex_name(g, b->edges[i].u),
                   graph_vertex_name(g, b->edges[i].v), b->edges[i].w);
            changed++;
        } else if (a->edges[k].w != b->edges[i].w) {
            printf("     ~ 权值  %s - %s：%d → %d m\n",
                   graph_vertex_name(g, b->edges[i].u),
                   graph_vertex_name(g, b->edges[i].v),
                   b->edges[i].w, a->edges[k].w);
            changed++;
        }
    }
    for (i = 0; i < a->count; i++) {
        if (mst_find_edge(b, a->edges[i].u, a->edges[i].v) < 0) {
            printf("     + 新增  %s - %s（%d m）\n",
                   graph_vertex_name(g, a->edges[i].u),
                   graph_vertex_name(g, a->edges[i].v), a->edges[i].w);
            changed++;
        }
    }
    if (changed == 0) printf("     边集与各边权值均未变化\n");
}

static void dijkstra_diff_print(const Graph *g, const DijkstraResult *b,
                                const DijkstraResult *a)
{
    int i, changed = 0, same = 0, pathShown = 0;
    char pb[1024], pa[1024];

    printf("\n【最短路径（源点 %s）】\n", graph_vertex_name(g, a->src));
    {
        int nameW = 6;
        for (i = 0; i < g->V; i++) {
            int wd = cd_disp_width(graph_vertex_name(g, i));
            if (wd > nameW) nameW = wd;
        }
        printf("   ");
        cd_print_pad("楼栋", nameW + 2);
        printf("  ");
        cd_print_pad_r("变更前", 6);
        printf("  ");
        cd_print_pad_r("变更后", 6);
        printf("   差异\n");

        for (i = 0; i < g->V; i++) {
            int db, da;
            char b1[24], b2[24], diff[24];
            if (i == a->src) continue;
            db = b->dist[i];
            da = a->dist[i];
            if (db == da) { same++; continue; }

            /* 距离变了才打印；三行合起来读，避免"先写空串再覆盖"的死代码（DEBUG_LOG #39） */
            if (db == GRAPH_INF) snprintf(b1, sizeof(b1), "不可达");
            else snprintf(b1, sizeof(b1), "%d", db);
            if (da == GRAPH_INF) snprintf(b2, sizeof(b2), "不可达");
            else snprintf(b2, sizeof(b2), "%d", da);
            if (db == GRAPH_INF) snprintf(diff, sizeof(diff), "变为可达");
            else if (da == GRAPH_INF) snprintf(diff, sizeof(diff), "变为不可达");
            else snprintf(diff, sizeof(diff), "%+d", da - db);

            printf("   ");
            cd_print_pad(graph_vertex_name(g, i), nameW + 2);
            printf("  ");
            cd_print_pad_r(b1, 6);
            printf("  ");
            cd_print_pad_r(b2, 6);
            printf("   %s\n", diff);
            changed++;
        }
        if (changed == 0) printf("     所有楼栋的最短距离均未变化（%d 个）\n", same);

        /* 距离不变但路径改走别的楼栋，也算"变"，单独列出（最多 10 条） */
        for (i = 0; i < g->V && pathShown < 10; i++) {
            if (i == a->src) continue;
            if (b->dist[i] != a->dist[i]) continue;
            if (b->dist[i] == GRAPH_INF) continue;
            if (!graph_path_string(g, b, i, pb, sizeof(pb))) continue;
            if (!graph_path_string(g, a, i, pa, sizeof(pa))) continue;
            if (strcmp(pb, pa) == 0) continue;
            if (pathShown == 0) printf("   路径变化（距离不变）：\n");
            printf("     %s\n       旧：%s\n       新：%s\n",
                   graph_vertex_name(g, i), pb, pa);
            pathShown++;
        }
    }
}

static void do_road_load(RoadCtx *c)
{
    char path[512], real[512];
    LoadStats st;
    ErrorCode ec;

    printf(" 请输入道路数据文件路径（可直接回车使用默认 data/roads_init.txt）：");
    if (!read_input(path, sizeof(path)) || path[0] == '\0') {
        snprintf(path, sizeof(path), "%s", "roads_init.txt");
    }
    {
        char clean[512];
        cd_clean_path(path, clean, sizeof(clean));
        snprintf(path, sizeof(path), "%s", clean);
    }
    if (path[0] == '\0') { printf(" [警告] 路径为空。\n"); return; }

    if (cd_locate_file(path, real, sizeof(real)) != 0) {
        printf(" [警告] 文件不存在或无权限：%s（原图保持不变）\n", path);
        return;
    }
    printf("\n 正在载入道路数据：%s\n", real);
    load_stats_init(&st);
    ec = graph_load_file(&c->road, real, &st);
    if (ec != ERR_OK) {
        printf(" [失败] %s：%s（原图保持不变）\n", real, err_text(ec));
        return;
    }
    load_stats_report("道路图", &st);
    if (st.loaded == 0 && st.skipped == 0) {
        printf(" [提示] 文件中没有可解析的道路行。\n");
    }
    c->loaded = (c->road.V > 0);
    c->modified = 0;
    if (graph_clone(&c->base, &c->road) != ERR_OK) {
        printf(" [警告] 原图副本保存失败，「恢复原图」将不可用。\n");
        c->hasBase = 0;
    } else {
        c->hasBase = 1;
    }
    printf(" 载入完成：%d 顶点 / %d 条无向边（作为新的「原图」）\n", c->road.V, c->road.E);
}

static void do_road_dijkstra(RoadCtx *c)
{
    int src;
    DijkstraResult r;
    ErrorCode ec;

    if (c->road.V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }
    if (!choose_source(&c->road, &src)) return;

    dijkstra_result_init(&r);
    ec = graph_dijkstra(&c->road, src, &r);
    if (ec != ERR_OK) {
        printf(" [失败] %s\n", err_text(ec));
        dijkstra_result_free(&r);
        return;
    }
    graph_dijkstra_print(&c->road, &r, "单源最短路径（Dijkstra，含每轮选择明细）", 1);
    dijkstra_result_free(&r);
}

static void do_road_compare_zhan(RoadCtx *c)
{
    const Graph *g = &c->road;
    int zhan[ZHAN_MAX], nz, i, v, nameW = 6, total = 0;
    DijkstraResult rs[ZHAN_MAX];

    if (g->V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }
    nz = collect_zhan(g, zhan, ZHAN_MAX, &total);
    if (nz == 0) {
        printf(" [提示] 图中没有名字含「驿站」的顶点，无法做驿站对比（可用菜单 4 指定源点）。\n");
        return;
    }
    if (total > nz) {
        printf(" [提示] 图中含「驿站」的顶点共 %d 个，超过上限 %d，对比表只含前 %d 个。\n",
               total, ZHAN_MAX, nz);
    }

    for (i = 0; i < nz; i++) {
        char title[128];
        dijkstra_result_init(&rs[i]);
        if (graph_dijkstra(g, zhan[i], &rs[i]) != ERR_OK) {
            dijkstra_result_free(&rs[i]);
            printf(" [失败] 以 %s 为源点的 Dijkstra 失败。\n", graph_vertex_name(g, zhan[i]));
            nz = i;
            break;
        }
        snprintf(title, sizeof(title), "%d 个驿站之一：%s 的单源最短路径",
                 nz, graph_vertex_name(g, zhan[i]));
        graph_dijkstra_print(g, &rs[i], title, 0);
    }
    if (nz < 2) {
        for (i = 0; i < nz; i++) dijkstra_result_free(&rs[i]);
        printf(" [提示] 可对比的驿站不足 2 个。\n");
        return;
    }

    for (v = 0; v < g->V; v++) {
        int wd = cd_disp_width(graph_vertex_name(g, v));
        if (wd > nameW) nameW = wd;
    }
    printf("\n");
    cd_rule(66, '=');
    printf(" 驿站对比表（同一楼栋到各驿站的最短距离，单位 m）\n");
    cd_rule(66, '=');
    printf("   ");
    cd_print_pad("楼栋", nameW + 2);
    for (i = 0; i < nz; i++) {
        printf("  ");
        cd_print_pad_r(graph_vertex_name(g, zhan[i]), 9);
    }
    printf("   较近的驿站\n");

    for (v = 0; v < g->V; v++) {
        int best = -1, tie = 0;
        printf("   ");
        cd_print_pad(graph_vertex_name(g, v), nameW + 2);
        for (i = 0; i < nz; i++) {
            char b[24];
            int d = rs[i].dist[v];
            if (d == GRAPH_INF) snprintf(b, sizeof(b), "不可达");
            else snprintf(b, sizeof(b), "%d", d);
            printf("  ");
            cd_print_pad_r(b, 9);
            if (d != GRAPH_INF && (best < 0 || d < rs[best].dist[v])) { best = i; tie = 0; }
            else if (d != GRAPH_INF && best >= 0 && d == rs[best].dist[v]) tie = 1;
        }
        if (best < 0) printf("   —（均不可达）");
        else if (tie) printf("   %s（并列）", graph_vertex_name(g, zhan[best]));
        else printf("   %s（近 %d m）", graph_vertex_name(g, zhan[best]),
                    rs[best].dist[v]);
        printf("\n");
    }
    cd_rule(66, '=');
    printf(" 说明：两驿站互查得到对称距离（驿站1 ↔ 驿站2 = %d m），可作为 Dijkstra 正确性交叉验证。\n",
           rs[0].dist[zhan[nz - 1]]);

    for (i = 0; i < nz; i++) dijkstra_result_free(&rs[i]);
}

static void do_road_mst_full(RoadCtx *c)
{
    MstResult m;
    ErrorCode ec;

    if (c->road.V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }
    mst_result_init(&m);
    ec = graph_prim(&c->road, NULL, 0, &m);
    if (ec != ERR_OK) {
        printf(" [失败] Prim 计算失败：%s\n", err_text(ec));
        mst_result_free(&m);
        return;
    }
    graph_mst_print(&c->road, &m,
                    "全图最小生成树（Prim，lowcost/closest 数组）");
    if (c->modified) {
        printf(" 校核：当前图已被修改，教师给的参考值（10 条边 / 680 m）不适用；\n");
        printf("       可用菜单 10「恢复原图」回到原始道路数据后复核。\n");
    } else if (m.count == 10 && m.weight == 680) {
        printf(" 校核：与教师给的 Kruskal 参考值一致（10 条边 / 680 m）✓\n");
    } else {
        printf(" 校核：与参考值（10 条边 / 680 m）不同 —— 若换了数据集属正常；\n");
        printf("       若仍是 roads_init.txt，请检查数据是否被改动。\n");
    }
    mst_result_free(&m);
}

static void do_road_mst_urgent(RoadCtx *c, PkgSystem *sys)
{
    const Graph *g = &c->road;
    char names[URGENT_BLDG_MAX][GRAPH_NAME_LEN];
    int sub[URGENT_BLDG_MAX + ZHAN_MAX];
    int nsub = 0, n = 0, i, v, nz, missing = 0;
    MstResult m;

    if (g->V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }
    n = collect_urgent_buildings(sys, names, URGENT_BLDG_MAX);
    if (n == 0) {
        printf(" [提示] 当前没有加急件（或包裹清单未载入），无法生成派送楼栋集合。\n");
        printf("         任务书要求「派送楼栋集合取自加急件宿舍楼去重」，请先载入包裹数据。\n");
        return;
    }
    printf("\n 加急件楼栋（实时去重，共 %d 个）：", n);
    for (i = 0; i < n; i++) printf("%s%s", i ? "、" : "", names[i]);
    printf("\n");

    for (i = 0; i < n; i++) {
        v = graph_vertex_lookup(g, names[i]);
        if (v < 0) {
            printf(" [警告] 图中没有楼栋 %s，已从派送集合中排除。\n", names[i]);
            missing++;
            continue;
        }
        sub[nsub++] = v;
    }
    if (nsub == 0) {
        printf(" [失败] 加急件楼栋在图中一个都没有，无法求 MST。\n");
        return;
    }
    if (missing > 0) printf("（%d 个楼栋不在图中，下面结果基于剩下 %d 个楼栋）\n", missing, nsub);

    mst_result_init(&m);
    if (graph_prim(g, sub, nsub, &m) == ERR_OK) {
        graph_mst_print(g, &m, "方案A：派送楼栋诱导子图 MST（主结果，不含驿站）");
    } else {
        printf(" [失败] Prim 计算失败。\n");
    }
    mst_result_free(&m);

    /* 方案B：楼栋 + 全部驿站（任务书没写死是否含驿站，两种都出） */
    {
        int ztotal = 0;
        nz = collect_zhan(g, sub + nsub, ZHAN_MAX, &ztotal);
        if (ztotal > nz) {
            printf(" [提示] 图中含「驿站」的顶点共 %d 个，方案B 只并入前 %d 个（上限 %d）。\n",
                   ztotal, nz, ZHAN_MAX);
        }
    }
    if (nz > 0) {
        int total = nsub;
        for (i = 0; i < nz; i++) {
            int dup = 0, k;
            for (k = 0; k < nsub; k++) if (sub[k] == sub[nsub + i]) dup = 1;
            if (!dup) sub[total++] = sub[nsub + i];
        }
        mst_result_init(&m);
        if (graph_prim(g, sub, total, &m) == ERR_OK) {
            graph_mst_print(g, &m, "方案B：派送楼栋 + 驿站 诱导子图 MST（便于从驿站出发覆盖）");
        }
        mst_result_free(&m);
    }

    printf(" 说明：任务书未规定 MST 是否包含驿站，故两种都输出；\n");
    printf("       报告主结果用方案A（纯楼栋诱导子图），方案B 说明「从驿站出发覆盖」的连通代价。\n");
}

static void do_road_restore(RoadCtx *c)
{
    if (!c->hasBase) {
        printf(" [提示] 没有可用的原图副本（道路数据未成功载入过）。\n");
        return;
    }
    if (graph_clone(&c->road, &c->base) != ERR_OK) {
        printf(" [失败] 恢复失败（内存不足）。\n");
        return;
    }
    c->modified = 0;
    if (c->road.V == 0) {
        printf(" [已恢复] 图已回到载入时的原状：0 顶点 / 0 条边（原图就是空图）。\n");
        return;
    }
    printf(" [已恢复] 图已回到载入时的原状：%d 顶点 / %d 条边，全图 MST 参考值 680 m 重新适用。\n",
           c->road.V, c->road.E);
}

static void do_road_edit(RoadCtx *c, PkgSystem *sys)
{
    char na[GRAPH_NAME_LEN], nb[GRAPH_NAME_LEN], wbuf[64], confirm[16];
    int u, v, w, existed;
    ErrorCode ec;
    GraphEdit undo;
    RoadSnap before, after;

    if (c->road.V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }

    printf(" 楼栋A > ");
    if (!read_input(na, sizeof(na)) || na[0] == '\0') return;
    printf(" 楼栋B > ");
    if (!read_input(nb, sizeof(nb)) || nb[0] == '\0') return;
    printf(" 新距离（米，1~%d）> ", GRAPH_W_MAX);
    if (!read_input(wbuf, sizeof(wbuf))) return;
    if (!cd_parse_int(wbuf, &w)) {
        printf(" [拒绝] 距离必须是整数米（与教师数据「正整数」口径一致）。\n");
        return;
    }

    u = graph_vertex_lookup(&c->road, na);
    v = graph_vertex_lookup(&c->road, nb);
    if (u < 0 || v < 0) {
        printf(" [拒绝] 图中没有楼栋 %s。\n", u < 0 ? na : nb);
        printf("         本入口不会自动新建顶点（避免拼错楼名产生孤立顶点）；\n");
        printf("         若确实要加入新楼栋，请把完整数据写进文件后用菜单 3 重新载入。\n");
        return;
    }
    if (u == v) { printf(" [拒绝] %s\n", err_text(ERR_SELF_LOOP)); return; }
    if (w <= 0 || w > GRAPH_W_MAX) {
        printf(" [拒绝] 距离须为 1~%d 米（当前输入 %d）。\n", GRAPH_W_MAX, w);
        return;
    }

    existed = graph_has_edge(&c->road, u, v);
    printf("\n 变更前：%s - %s ", na, nb);
    if (existed) printf("= %d m\n", graph_weight(&c->road, u, v));
    else printf("不存在（本次为新增）\n");

    /* 新距离与原值相同：图根本没变。若继续走"对比 + 询问保留"，
     * 用户答 y 会把 modified 置 1，之后 680 m 校核被误标为"不适用"。
     * 所以这里提前收口（DEBUG_LOG #38）。 */
    if (existed && graph_weight(&c->road, u, v) == w) {
        printf(" 新距离与原值相同（= %d m），本次未对图做任何修改，也不会进入对比。\n", w);
        printf(" 如需观察「改边后重算」，请换一个不同的距离值。\n");
        return;
    }

    snap_capture(c, sys, &before);

    ec = graph_apply_edit(&c->road, u, v, w, &undo);
    if (ec != ERR_OK) {
        printf(" [失败] %s\n", err_text(ec));
        snap_free(&before);
        return;
    }
    snap_capture(c, sys, &after);

    printf(" 变更后：%s - %s = %d m（%s）\n", na, nb, w, existed ? "修改" : "新增");
    printf("\n");
    cd_rule(66, '=');
    printf(" 变更前 / 变更后 / 差异\n");
    cd_rule(66, '=');

    if (before.hasDijkstra && after.hasDijkstra) {
        dijkstra_diff_print(&c->road, &before.d, &after.d);
    } else {
        printf("\n【最短路径】\n   图里没有驿站顶点，本次不做最短路对比。\n");
    }
    if (before.hasFull && after.hasFull) {
        mst_diff_print(&c->road, "全图 MST", &before.full, &after.full);
    }
    if (before.hasSub && after.hasSub) {
        mst_diff_print(&c->road, "派送楼栋 MST（加急件楼栋诱导子图）", &before.sub, &after.sub);
    } else {
        printf("\n【派送楼栋 MST】\n   当前没有可用的加急件楼栋集合，本次不做对比。\n");
    }
    cd_rule(66, '=');

    printf("\n 是否保留本次修改？(y/N) > ");
    if (read_input(confirm, sizeof(confirm)) &&
        (confirm[0] == 'y' || confirm[0] == 'Y')) {
        c->modified = 1;
        printf(" [已保留] 当前图已被修改：全图 MST 的 680 m 参考值不再适用（菜单 10 可恢复原图）。\n");
    } else {
        graph_revert_edit(&c->road, &undo);
        if (undo.existed) {
            printf(" [已撤销] 边 %s - %s 已恢复为原值 %d m。\n", na, nb, undo.oldWeight);
        } else {
            printf(" [已撤销] 边 %s - %s 是本次新增的，已删除；图恢复原状。\n", na, nb);
        }
    }
    snap_free(&before);
    snap_free(&after);
}

/* 手工新增一条边：严格校验，只加不覆盖（"顶点未出现"异常就在这个入口测） */
static void do_road_manual_add(RoadCtx *c)
{
    char na[GRAPH_NAME_LEN], nb[GRAPH_NAME_LEN], wbuf[64];
    int u, v, w, e0;
    ErrorCode ec;

    if (c->road.V == 0) { printf(" [提示] 图中还没有顶点，请先用菜单 3 载入道路数据。\n"); return; }

    printf(" 提示：本入口只新增边、不修改已有边；两端楼栋必须已在图中（不自动建点）。\n");
    printf(" 楼栋A > ");
    if (!read_input(na, sizeof(na)) || na[0] == '\0') return;
    printf(" 楼栋B > ");
    if (!read_input(nb, sizeof(nb)) || nb[0] == '\0') return;
    printf(" 距离（米，1~%d）> ", GRAPH_W_MAX);
    if (!read_input(wbuf, sizeof(wbuf))) return;
    if (!cd_parse_int(wbuf, &w)) { printf(" [拒绝] 距离必须是整数米。\n"); return; }

    u = graph_vertex_lookup(&c->road, na);
    if (u < 0) {
        printf(" [拒绝] 顶点未出现：图中没有楼栋 %s。\n", na);
        printf("         请核对楼名（可用菜单 1 查看顶点表）；本入口不自动新建顶点。\n");
        return;
    }
    v = graph_vertex_lookup(&c->road, nb);
    if (v < 0) {
        printf(" [拒绝] 顶点未出现：图中没有楼栋 %s。\n", nb);
        printf("         请核对楼名（可用菜单 1 查看顶点表）；本入口不自动新建顶点。\n");
        return;
    }
    if (u == v) { printf(" [拒绝] %s\n", err_text(ERR_SELF_LOOP)); return; }
    if (w <= 0 || w > GRAPH_W_MAX) {
        printf(" [拒绝] 距离须为 1~%d 米。\n", GRAPH_W_MAX);
        return;
    }
    if (graph_has_edge(&c->road, u, v)) {
        printf(" [拒绝] 该边已存在（%s - %s = %d m），请用菜单 8 修改。\n",
               na, nb, graph_weight(&c->road, u, v));
        return;
    }

    e0 = c->road.E;
    ec = graph_update_edge(&c->road, u, v, w);
    if (ec != ERR_OK) { printf(" [失败] %s\n", err_text(ec)); return; }
    c->modified = 1;

    printf(" [成功] 已新增边 %s - %s = %d m\n", na, nb, w);
    printf(" [状态变化] 边数 %d → %d；稠密度 %.1f%% → %.1f%%\n",
           e0, c->road.E,
           100.0 * e0 / ((double)c->road.V * (c->road.V - 1) / 2.0),
           100.0 * c->road.E / ((double)c->road.V * (c->road.V - 1) / 2.0));
    printf(" 提示：图已被修改，全图 MST 的 680 m 参考值不再适用（菜单 10 可恢复原图）。\n");
}

static void road_menu(PkgSystem *sys, RoadCtx *c)
{
    char line[64];
    int choice, running = 1;

    while (running) {
        cd_clear();
        printf("\n");
        cd_rule(66, '=');
        printf("   功能3：派送路径规划（邻接矩阵 + Dijkstra + Prim + 改边重算）\n");
        cd_rule(66, '=');
        if (c->loaded && c->road.V > 0) {
            long full = (long)c->road.V * (c->road.V - 1) / 2;
            printf("   图：%d 顶点 / %d 条无向边，稠密度 %.1f%%   状态：%s\n",
                   c->road.V, c->road.E,
                   full > 0 ? 100.0 * c->road.E / (double)full : 0.0,
                   c->modified ? "已修改（680 m 校核不适用）" : "原始图");
        } else {
            printf("   图：尚未载入（用菜单 3 载入道路数据）\n");
        }
        cd_rule(66, '-');
        printf("   1. 图结构摘要（顶点表 / 稠密度 / 平均度 / 度数）\n");
        printf("   2. 邻接矩阵（INF 显示为 '.'）\n");
        printf("   3. 载入道路数据（默认 data/roads_init.txt）\n");
        printf("   4. 单源最短路（Dijkstra：每轮选择 + 路径回溯）\n");
        printf("   5. 两驿站对比（并排距离表）\n");
        printf("   6. 派送楼栋 MST（加急件楼栋；方案A 不含驿站 / 方案B 含驿站）\n");
        printf("   7. 全图 MST（校核 10 条边 / 680 m）\n");
        printf("   8. 修改 / 新增一条边（重算 + 变更前后对比）\n");
        printf("   9. 手工新增一条边（严格校验，不覆盖已有边）\n");
        printf("  10. 恢复原图（撤销全部改边）\n");
        printf("   0. 返回主菜单\n");
        cd_rule(66, '-');
        printf(" 请选择 > ");

        if (!read_input(line, sizeof(line))) return;
        if (line[0] == '\0') continue;
        if (!cd_parse_int(line, &choice)) { printf(" 无效输入，请输入数字编号。\n"); cd_pause(); continue; }

        switch (choice) {
        case 1:
            graph_print_summary(&c->road);
            graph_print_vertex_table(&c->road);
            break;
        case 2:
            graph_print_matrix(&c->road, 30);
            break;
        case 3:
            do_road_load(c);
            break;
        case 4:
            do_road_dijkstra(c);
            break;
        case 5:
            do_road_compare_zhan(c);
            break;
        case 6:
            do_road_mst_urgent(c, sys);
            break;
        case 7:
            do_road_mst_full(c);
            break;
        case 8:
            do_road_edit(c, sys);
            break;
        case 9:
            do_road_manual_add(c);
            break;
        case 10:
            do_road_restore(c);
            break;
        case 0:
            running = 0;
            continue;
        default:
            printf(" 无效选项：%d\n", choice);
            break;
        }
        cd_pause();
    }
}

/* --------------------------- 第 5 步：一键演示模式 --------------------------- */
/* 设计原则：只做「编排」，每一环节都调用前四步已有的函数，不新增业务逻辑。
 * 触发方式：courier.exe --demo（不带参数则走原来的交互菜单，行为完全不变）。
 * 数据安全：演示中的取件会立即撤销、改边会立即回滚，跑完后包裹 / 货架 / 图与启动时一致。 */

static void demo_section(int no, int total, const char *title)
{
    printf("\n");
    cd_rule(66, '=');
    printf(" [%d/%d] %s\n", no, total, title);
    cd_rule(66, '=');
}

/* 取件：编排顺序与 do_pick 完全相同，只省掉「输入单号」和「(y/N) 确认」两步 */
static int demo_pick(PkgSystem *sys, const char *key)
{
    char msg[192];
    char old[PKG_SLOT_LEN] = "-";
    char shelfCode[SLOT_CODE_LEN] = "";
    Package *p;
    PickRecord rec;
    ErrorCode ec;
    int occBefore = 0, freeBefore = 0, usedBefore = 0, freeShelfBefore = 0, sSlots = 0;

    p = pkg_find(sys, key);
    if (!p) { printf(" [未找到] 单号 %s\n", key); return 0; }
    printf(" 取件单号：%s    楼栋：%s    状态：%s\n",
           p->id, p->building, pkg_status_text(p->status));
    printf(" 原货架位：%s\n", strcmp(p->slot, "-") == 0 ? "-（原本未上架）" : p->slot);
    if (p->status != PKG_IN_STOCK) {
        printf(" [拒绝] 该包裹当前状态为「%s」，不能取件。\n", pkg_status_text(p->status));
        return 0;
    }

    snprintf(old, sizeof(old), "%s", p->slot);
    if (sys->shelf) {
        occBefore = sys->shelf->occupiedCount;
        freeBefore = sys->shelf->freeCount;
        if (strcmp(old, "-") != 0 && slot_to_shelf(old, shelfCode, sizeof(shelfCode))) {
            shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &usedBefore, &freeShelfBefore);
        }
    }

    msg[0] = '\0';
    ec = pkg_pick(sys, p->id, &rec, msg, sizeof(msg));
    if (ec != ERR_OK) {
        printf(" [拒绝] 取件失败：%s\n", msg[0] ? msg : err_text(ec));
        return 0;
    }
    printf(" [成功] %s\n", msg);
    if (sys->shelf && strcmp(old, "-") != 0) {
        print_slot_change("取件", old, occBefore, freeBefore,
                          usedBefore, freeShelfBefore, sys->shelf);
    }
    printf(" 已压入撤销栈（当前 %d 层）。\n", pick_stack_depth(&sys->picks));
    return 1;
}

/* 撤销：编排顺序与 do_undo_pick 相同，只省掉确认；失败时栈不弹出（由 pkg_undo_pick 保证） */
static void demo_undo(PkgSystem *sys)
{
    char msg[192];
    char shelfCode[SLOT_CODE_LEN] = "";
    PickRecord top, rec;
    Package *p;
    SNode *sn;
    ErrorCode ec;
    int occBefore = 0, freeBefore = 0, usedBefore = 0, freeShelfBefore = 0, sSlots = 0;

    if (pick_stack_depth(&sys->picks) == 0) {
        printf(" [提示] 撤销栈为空，跳过。\n");
        return;
    }
    pick_stack_peek(&sys->picks, &top);
    printf("\n 栈顶记录：%s（原货架位 %s，原状态 %s）\n", top.id,
           strcmp(top.slot, "-") == 0 ? "-（原本未上架）" : top.slot,
           pkg_status_text(top.status));

    p = pkg_find(sys, top.id);
    if (p && sys->shelf && strcmp(top.slot, "-") != 0) {
        sn = shelf_find_slot(sys->shelf, top.slot);
        if (sn && sn->occupied && strcmp(sn->pkgId, top.id) != 0) {
            printf(" [注意] 原货架位 %s 已被 %s 占用，撤销会被拒绝（不会覆盖别人的件）。\n",
                   top.slot, sn->pkgId);
        }
    }

    if (sys->shelf) {
        occBefore = sys->shelf->occupiedCount;
        freeBefore = sys->shelf->freeCount;
        if (strcmp(top.slot, "-") != 0 && slot_to_shelf(top.slot, shelfCode, sizeof(shelfCode))) {
            shelf_shelf_slots(sys->shelf, shelfCode, &sSlots, &usedBefore, &freeShelfBefore);
        }
    }

    msg[0] = '\0';
    ec = pkg_undo_pick(sys, &rec, msg, sizeof(msg));
    if (ec != ERR_OK) {
        printf(" [拒绝] 撤销失败：%s（撤销栈未弹出，仍为 %d 层）\n",
               msg[0] ? msg : err_text(ec), pick_stack_depth(&sys->picks));
        return;
    }
    printf(" [已撤销] %s\n", msg);
    if (sys->shelf && strcmp(top.slot, "-") != 0) {
        print_slot_change("撤销取件", top.slot, occBefore, freeBefore,
                          usedBefore, freeShelfBefore, sys->shelf);
    }
    printf(" 撤销栈剩余 %d 层。\n", pick_stack_depth(&sys->picks));
}

/* 改边对比：用的是 do_road_edit 的同一批函数（snap_capture / graph_apply_edit / *_diff_print），
 * 区别只在「不询问是否保留」，改为对比完直接回滚，保证演示不动教师数据。 */
static void demo_edit(RoadCtx *c, PkgSystem *sys, const char *na, const char *nb, int w)
{
    int u, v;
    GraphEdit undo;
    RoadSnap before, after;
    ErrorCode ec;

    u = graph_vertex_lookup(&c->road, na);
    v = graph_vertex_lookup(&c->road, nb);
    if (u < 0 || v < 0) { printf(" [跳过] 图中没有楼栋 %s。\n", u < 0 ? na : nb); return; }

    if (graph_has_edge(&c->road, u, v)) {
        printf(" 变更前：%s - %s = %d m\n", na, nb, graph_weight(&c->road, u, v));
    } else {
        printf(" 变更前：%s - %s 不存在（本次为新增）\n", na, nb);
    }

    snap_capture(c, sys, &before);
    ec = graph_apply_edit(&c->road, u, v, w, &undo);
    if (ec != ERR_OK) { printf(" [失败] %s\n", err_text(ec)); snap_free(&before); return; }
    snap_capture(c, sys, &after);
    printf(" 变更后：%s - %s = %d m（修改）\n", na, nb, w);

    printf("\n");
    cd_rule(66, '=');
    printf(" 变更前 / 变更后 / 差异\n");
    cd_rule(66, '=');
    if (before.hasDijkstra && after.hasDijkstra) {
        dijkstra_diff_print(&c->road, &before.d, &after.d);
    }
    if (before.hasFull && after.hasFull) {
        mst_diff_print(&c->road, "全图 MST", &before.full, &after.full);
    }
    if (before.hasSub && after.hasSub) {
        mst_diff_print(&c->road, "派送楼栋 MST（加急件楼栋诱导子图）", &before.sub, &after.sub);
    }
    cd_rule(66, '=');

    graph_revert_edit(&c->road, &undo);
    /* 原边不存在时 oldWeight 是 GRAPH_INF 哨兵，直接打印会变成 1073741823 m */
    if (undo.existed) {
        printf(" [已回滚] 边 %s - %s 恢复为原值 %d m（演示不改动教师数据）。\n",
               na, nb, undo.oldWeight);
    } else {
        printf(" [已回滚] 边 %s - %s 是本次新增的，已删除（演示不改动教师数据）。\n", na, nb);
    }
    snap_free(&before);
    snap_free(&after);
}

static void run_demo(PkgSystem *sys, ShelfTree *shelf, RoadCtx *roads)
{
    const int total = 8;

    printf("\n 演示模式：按固定剧本依次展示 功能1 → 功能2 → 功能3 → T4，全程无需输入。\n");
    printf(" 演示中的取件会立即撤销、改边会立即回滚，结束后数据与启动时一致。\n");

    demo_section(1, total, "功能1：当日包裹与入库流水");
    pkg_print_summary(sys);
    op_queue_print(&sys->ops, "入库流水（按到达顺序）", 1);

    demo_section(2, total, "功能1：单号哈希表性能（实测 ASL / 最长链）");
    pkg_print_hash_perf(sys);

    demo_section(3, total, "功能2：货架树占用统计 + 单架明细（A-01）");
    shelf_print_stats(shelf);
    shelf_print_by_shelf(shelf, "A-01");

    demo_section(4, total, "功能3：图结构摘要 + 顶点表（邻接矩阵）");
    if (roads->road.V == 0) {
        printf(" [跳过] 道路图未载入。\n");
    } else {
        graph_print_summary(&roads->road);
        graph_print_vertex_table(&roads->road);
    }

    demo_section(5, total, "功能3：Dijkstra 单源最短路（源点 驿站1，含每轮选择）");
    if (roads->road.V == 0) {
        printf(" [跳过] 道路图未载入。\n");
    } else {
        int src = graph_vertex_lookup(&roads->road, "驿站1");
        if (src < 0) {
            printf(" [跳过] 图中没有楼栋 驿站1。\n");
        } else {
            DijkstraResult r;
            dijkstra_result_init(&r);
            if (graph_dijkstra(&roads->road, src, &r) == ERR_OK) {
                graph_dijkstra_print(&roads->road, &r,
                    "单源最短路径（Dijkstra，源点 驿站1）", 1);
            } else {
                printf(" [失败] Dijkstra 计算失败。\n");
            }
            dijkstra_result_free(&r);
        }
    }

    demo_section(6, total, "功能3：Prim 最小生成树（派送楼栋 / 全图 680 m 校核）");
    if (roads->road.V == 0) {
        printf(" [跳过] 道路图未载入。\n");
    } else {
        do_road_mst_urgent(roads, sys);
        do_road_mst_full(roads);
    }

    demo_section(7, total, "功能3：改边重算并对比，随后回滚（学1楼 - 学2楼 50 → 45 m）");
    if (roads->road.V == 0) {
        printf(" [跳过] 道路图未载入。\n");
    } else {
        demo_edit(roads, sys, "学1楼", "学2楼", 45);
    }

    demo_section(8, total, "T4：取件 → 撤销 → 一致性自检（撤销栈后进先出）");
    if (!demo_pick(sys, "YT20260001")) printf(" [跳过] 取件未执行。\n");
    demo_undo(sys);
    do_consistency_check(sys);

    printf("\n");
    cd_rule(66, '=');
    printf(" 演示结束：取件已撤销、改边已回滚，数据与启动时一致。\n");
    printf(" 如需手动操作，请不带参数重新启动：bin\\courier.exe\n");
    cd_rule(66, '=');
}

/* -------------------------------- 主流程 ------------------------------ */
int main(int argc, char *argv[])
{
    PkgSystem sys;
    ShelfTree shelf;
    RoadCtx   roads;
    char line[64];
    int choice;
    int running = 1;
    int demoMode = (argc > 1 && strcmp(argv[1], "--demo") == 0);

    cd_console_init();
    pkg_system_init(&sys);
    shelf_tree_init(&shelf);
    sys.shelf = &shelf;          /* 把货架树挂到功能1：入库即自动上架 */

    banner();

    /* 启动即建树 + 载入数据 + 输出入库流水（任务书要求） */
    printf(" 步骤1：载入货架结构（功能2 建树）\n");
    do_load_shelf(&shelf, "shelf_init.txt", 0);

    printf("\n 步骤2：载入当日包裹清单（功能1 入库，并自动分配货架位）\n");
    do_load(&sys, "packages_init.txt", 0);
    if (sys.list.count > 0) {
        op_queue_print(&sys.ops, "入库流水（按到达顺序）", 1);
    }
    if (shelf.slotCount > 0) {
        printf("\n 货架当前占用：%d 位已占 / %d 位空（共 %d 位）\n",
               shelf.occupiedCount, shelf.freeCount, shelf.slotCount);
    }

    printf("\n 步骤3：载入校园道路图（功能3 建图，邻接矩阵）\n");
    road_boot(&roads);

    /* 演示模式：跑完固定剧本直接退出，不进入菜单（避免演示时要按键） */
    if (demoMode) {
        run_demo(&sys, &shelf, &roads);
        pkg_system_free(&sys);
        shelf_tree_free(&shelf);      /* 树是独立资源，pkg_system_free 不管它 */
        road_ctx_free(&roads);
        return 0;
    }

    printf("\n 按回车键进入主菜单……");
    fflush(stdout);
    read_input(line, sizeof(line));

    while (running) {
        banner();
        menu_show(&sys, &roads.road, roads.modified);
        if (!read_input(line, sizeof(line))) break;
        if (line[0] == '\0') continue;
        if (!cd_parse_int(line, &choice)) { printf(" 无效输入，请输入数字编号。\n"); cd_pause(); continue; }

        switch (choice) {
        case 1:
            do_load(&sys, "packages_init.txt", 0);
            break;
        case 2:
            do_load(&sys, "packages_init.txt", 1);
            break;
        case 3:
            do_query(&sys);
            break;
        case 4:
            do_modify(&sys);
            break;
        case 5:
            do_delete(&sys);
            break;
        case 6:
            do_manual_entry(&sys);
            break;
        case 7:
            pkg_print_all(&sys);
            break;
        case 8:
            op_queue_print(&sys.ops, "入库流水", 1);
            break;
        case 9:
            op_queue_print(&sys.ops, "操作流水", 0);
            break;
        case 10:
            pkg_print_summary(&sys);
            pkg_print_hash_perf(&sys);
            break;
        case 11: {
            char confirm[16];
            printf(" 确认清空全部包裹记录与流水？(y/N) > ");
            if (read_input(confirm, sizeof(confirm)) &&
                (confirm[0] == 'y' || confirm[0] == 'Y')) {
                char real[512];
                pkg_system_free(&sys);
                pkg_system_init(&sys);
                sys.shelf = &shelf;          /* 重新挂上货架树 */
                /* 货架结构属于"配置"而不是"数据"，重置时一并重建并重新载入默认模板 */
                shelf_tree_free(&shelf);
                shelf_tree_init(&shelf);
                if (cd_locate_file("shelf_init.txt", real, sizeof(real)) == 0) {
                    shelf_load_file(&shelf, real, NULL);
                }
                printf(" [已重置] 包裹 0 条，流水 0 条，货架位 %d 个（空 %d）。\n",
                       shelf.slotCount, shelf.freeCount);
            } else {
                printf(" 已取消。\n");
            }
            break;
        }
        case 12:
            shelf_menu(&sys, &shelf);
            break;
        case 13:
            road_menu(&sys, &roads);
            break;
        case 14:
            pick_menu(&sys);
            break;
        case 0:
            running = 0;
            continue;
        default:
            printf(" 无效选项：%d\n", choice);
            break;
        }
        cd_pause();
    }

    printf("\n 感谢使用，再见。\n");
    pkg_system_free(&sys);
    shelf_tree_free(&shelf);          /* 树是独立资源，pkg_system_free 不管它 */
    road_ctx_free(&roads);
    return 0;
}
