/* ===========================================================================
 * common.h —— 公共基础层
 *
 * 职责（对应报告 §2.2 中"公共工具"部分）：
 *   1) 统一错误码与错误提示格式
 *   2) 文件读入与编码探测（UTF-8 / GBK 自动识别，内部统一 UTF-8）
 *   3) 数据文件路径定位（当前目录 -> ./data/ -> 可执行文件同级 data/）
 *   4) 严格数值 / 时间格式校验
 *   5) 控制台初始化（UTF-8 代码页）、中文宽度对齐打印
 *   6) 载入统计（扫描行数 / 成功 / 跳过 / 告警）
 *
 * 说明：本文件不含任何业务数据结构，业务模块统一依赖本层。
 * =========================================================================== */

#ifndef CD_COMMON_H
#define CD_COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CD_VERSION  "1.0"
#define CD_BUILD    "2026-12-07"

/* ---------------------------- 错误码 ---------------------------- */
typedef enum {
    ERR_OK = 0,
    ERR_FILE_OPEN,      /* 文件打不开 / 不存在 */
    ERR_FIELD_MISSING,  /* 字段数不足 */
    ERR_FIELD_EXTRA,    /* 字段数过多（已合并容错时作告警） */
    ERR_FIELD_LONG,     /* 单个字段超出结构体容量 */
    ERR_NUM_FORMAT,     /* 数字格式非法 */
    ERR_NUM_RANGE,      /* 数字越界（如重量 <= 0） */
    ERR_TIME_FORMAT,    /* 时间格式非法 */
    ERR_FLAG_FORMAT,    /* 加急标志不是 0/1 */
    ERR_DUP_KEY,        /* 主键重复 */
    ERR_DUP_SLOT,       /* 货架位重复（同一编码写了两遍） */
    ERR_OCC_FLAG,       /* 货架占用标志不是 0/1 */
    ERR_EMPTY_KEY,      /* 主键为空 */
    ERR_NO_MEMORY,      /* 内存分配失败 */
    ERR_NOT_FOUND,      /* 未找到 */
    ERR_BUSY,           /* 目标位置已被占用 */
    ERR_STATE,          /* 当前状态不允许该操作 */
    ERR_SELF_LOOP,      /* 自环边（两端是同一个顶点） */
    ERR_GRAPH_LIMIT,    /* 图顶点数超过上限 */
    ERR_EMPTY_NAME,     /* 楼栋名为空 */
    ERR_EMPTY_STACK,    /* 撤销栈为空（没有可撤销的取件） */
    ERR_NOT_IMPL        /* 该步骤尚未实现 */
} ErrorCode;

const char *err_text(ErrorCode ec);

/* ------------------------- 载入统计 ---------------------------- */
typedef struct {
    int scanned;    /* 非空、非注释行数 */
    int loaded;     /* 成功载入条数 */
    int skipped;    /* 跳过条数（拒绝） */
    int warned;     /* 告警条数（容错接受） */
    int comments;   /* 注释 / 空行数 */
} LoadStats;

void load_stats_init(LoadStats *st);
void load_stats_report(const char *what, const LoadStats *st);
void report_line(const char *file, int lineNo, ErrorCode ec, const char *detail, LoadStats *st);

/* --------------------- 文件读取与编码 -------------------------- */
/* 读入整个文件到内存，统一转成 UTF-8（自动识别 BOM / 校验 UTF-8 / 必要时按 GBK 转换）
 * 返回 0 成功，-1 失败；成功时 *outText 为 malloc 缓冲，调用方 free()。 */
int cd_file_to_text(const char *path, char **outText);

/* 以 UTF-8 路径打开文件（Windows 下内部转 UTF-16 调 _wfopen，
 * 否则含中文的路径/文件名会打不开）。mode 只支持 "rb"/"wb" 这类短字符串。 */
FILE *cd_fopen(const char *path, const char *mode);

/* 清洗用户输入的路径：去首尾空白、去成对引号、去末尾多余分隔符。
 * 2026-12-07 现场实测：资源管理器「复制为路径」生成 "C:\...\x.txt"，
 * 引号会被当成文件名的一部分，导致必然报“文件不存在”。 */
void cd_clean_path(const char *in, char *out, size_t cap);

/* 原地按行切分（\r\n 与 \n 均支持），返回 malloc 的指针数组，调用方 free()。 */
char **cd_split_lines(char *text, int *outCount);

/* 依次尝试：原路径 -> ./data/<name> -> 可执行文件同级 data/<name>
 * 返回 0 表示找到，out 里是可用路径。 */
int cd_locate_file(const char *fileName, char *out, size_t cap);

/* --------------------------- 字符串 ---------------------------- */
void cd_trim(char *s);
int  cd_streq(const char *a, const char *b);
int  cd_strieq(const char *a, const char *b);
int  cd_parse_double(const char *s, double *out);  /* 整串必须是合法实数 */
int  cd_parse_int(const char *s, int *out);
int  cd_parse_time12(const char *s);               /* YYYYMMDDHHMM 合法性 */

/* 按空白切分（连续空白视作一个分隔符），返回字段数 */
int cd_split(char *line, char *fields[], int maxFields);

/* ------------------------- 显示与对齐 -------------------------- */
int  cd_disp_width(const char *s);                 /* 按"中文占 2 列"计算显示宽度 */
void cd_print_pad(const char *s, int width);       /* 左对齐补空格 */
void cd_print_pad_r(const char *s, int width);     /* 右对齐 */
void cd_rule(int width, char ch);
void cd_title(const char *text);

void cd_console_init(void);   /* 控制台切 UTF-8 代码页 */
void cd_clear(void);
void cd_pause(void);          /* 等待回车 */

#endif /* CD_COMMON_H */
