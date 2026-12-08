/* ===========================================================================
 * common.c —— 公共基础层实现
 * =========================================================================== */

#include "common.h"
#include <ctype.h>
#include <errno.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#endif

/* ============================ 错误码文案 ============================ */
const char *err_text(ErrorCode ec)
{
    switch (ec) {
    case ERR_OK:            return "成功";
    case ERR_FILE_OPEN:     return "文件不存在或无权限";
    case ERR_FIELD_MISSING: return "字段数不足";
    case ERR_FIELD_EXTRA:   return "字段数过多";
    case ERR_FIELD_LONG:    return "字段过长";
    case ERR_NUM_FORMAT:    return "数字格式非法";
    case ERR_NUM_RANGE:     return "数值超出合理范围";
    case ERR_TIME_FORMAT:   return "时间格式非法(应为YYYYMMDDHHMM)";
    case ERR_FLAG_FORMAT:   return "加急标志非法(应为0或1)";
    case ERR_DUP_KEY:       return "单号重复";
    case ERR_DUP_SLOT:      return "货架位重复";
    case ERR_OCC_FLAG:      return "占用标志非法(应为0或1)";
    case ERR_EMPTY_KEY:     return "单号为空";
    case ERR_NO_MEMORY:     return "内存不足";
    case ERR_NOT_FOUND:     return "记录不存在";
    case ERR_BUSY:          return "目标位置已被占用";
    case ERR_STATE:         return "当前状态不允许该操作";
    case ERR_SELF_LOOP:     return "自环边(两端是同一楼栋)";
    case ERR_GRAPH_LIMIT:   return "顶点数超过上限";
    case ERR_EMPTY_NAME:    return "楼栋名为空";
    case ERR_EMPTY_STACK:   return "撤销栈为空，没有可撤销的取件";
    case ERR_NOT_IMPL:      return "该功能将在后续步骤实现";
    default:                return "未知错误";
    }
}

void load_stats_init(LoadStats *st)
{
    if (!st) return;
    st->scanned = st->loaded = st->skipped = st->warned = st->comments = 0;
}

/* 统一异常提示： [跳过] 第12行: 单号重复（YT20260001 已存在）
 * 这是报告 §4.2"程序表现"栏的直接证据来源。 */
void report_line(const char *file, int lineNo, ErrorCode ec,
                 const char *detail, LoadStats *st)
{
    printf("  [跳过] %s 第%d行: %s", file ? file : "数据", lineNo, err_text(ec));
    if (detail && detail[0]) printf("（%s）", detail);
    printf("\n");
    if (st) st->skipped++;
}

void load_stats_report(const char *what, const LoadStats *st)
{
    if (!st) return;
    printf("  ------------------------------------------------------------\n");
    printf("  载入结果（%s）：成功 %d 条，跳过 %d 行，告警 %d 条，注释/空行 %d 行\n",
           what ? what : "数据", st->loaded, st->skipped, st->warned, st->comments);
    printf("  ------------------------------------------------------------\n");
}

/* ========================== 文件与编码 ============================= */

/* UTF-8 合法性校验：拒绝过长编码、代理区、超出 U+10FFFF */
static int is_valid_utf8(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        int extra;
        unsigned int cp;
        if (c < 0x80) { i++; continue; }
        else if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07; }
        else return 0;

        if (i + (size_t)extra >= n) return 0;
        for (int k = 1; k <= extra; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        /* 过长编码与非法码位 */
        if (extra == 1 && cp < 0x80) return 0;
        if (extra == 2 && cp < 0x800) return 0;
        if (extra == 3 && cp < 0x10000) return 0;
        if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
        if (cp > 0x10FFFF) return 0;
        i += (size_t)extra + 1;
    }
    return 1;
}

#ifdef _WIN32
/* GBK(CP_ACP) -> UTF-8；失败返回 NULL */
static char *gbk_to_utf8(const char *src, size_t n, size_t *outLen)
{
    int wlen = MultiByteToWideChar(CP_ACP, 0, src, (int)n, NULL, 0);
    wchar_t *wbuf;
    char *ubuf;
    int ulen;
    if (wlen <= 0) return NULL;
    wbuf = (wchar_t *)malloc(((size_t)wlen + 1) * sizeof(wchar_t));
    if (!wbuf) return NULL;
    if (MultiByteToWideChar(CP_ACP, 0, src, (int)n, wbuf, wlen) != wlen) {
        free(wbuf);
        return NULL;
    }
    wbuf[wlen] = L'\0';
    ulen = WideCharToMultiByte(CP_UTF8, 0, wbuf, wlen, NULL, 0, NULL, NULL);
    if (ulen <= 0) { free(wbuf); return NULL; }
    ubuf = (char *)malloc((size_t)ulen + 1);
    if (!ubuf) { free(wbuf); return NULL; }
    WideCharToMultiByte(CP_UTF8, 0, wbuf, wlen, ubuf, ulen, NULL, NULL);
    ubuf[ulen] = '\0';
    free(wbuf);
    if (outLen) *outLen = (size_t)ulen;
    return ubuf;
}

/* UTF-8 -> UTF-16；失败返回 NULL */
static wchar_t *utf8_to_wide(const char *s)
{
    int n;
    wchar_t *w;
    if (!s) return NULL;
    n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) <= 0) { free(w); return NULL; }
    return w;
}
#endif

/* 清洗用户输入的路径（现场验收高频场景）：
 *   1) 去首尾空白 —— 粘贴路径常带前后空格；
 *   2) 去成对引号 —— 资源管理器「复制为路径」生成 "C:\...\x.txt"，
 *      引号若不去掉，_wfopen 会把它当成文件名首字符，必然“文件不存在”；
 *   3) 去末尾多余的分隔符 —— "C:\a\b\" 与 "C:\a\b" 视为同一文件
 *      （"C:\" 和 "/" 除外）。
 * 只处理首尾，路径内部的引号原样保留（Windows 文件名本身不允许引号）。 */
void cd_clean_path(const char *in, char *out, size_t cap)
{
    size_t len;
    int round;

    if (!out || cap == 0) return;
    if (!in) { out[0] = '\0'; return; }

    len = strlen(in);
    if (len >= cap) len = cap - 1;
    memcpy(out, in, len);
    out[len] = '\0';

    /* 引号与空白可能交替出现（" ' x.txt ' "），循环剥几轮 */
    for (round = 0; round < 4; round++) {
        size_t a = 0;
        unsigned char first, last;

        while (out[a] && isspace((unsigned char)out[a])) a++;
        if (a > 0) memmove(out, out + a, strlen(out + a) + 1);

        len = strlen(out);
        while (len > 0 && isspace((unsigned char)out[len - 1])) out[--len] = '\0';

        if (len < 2) break;
        first = (unsigned char)out[0];
        last  = (unsigned char)out[len - 1];
        if (first == last && (first == '"' || first == '\'' || first == '`')) {
            memmove(out, out + 1, len - 1);   /* 连带尾部引号一起去掉 */
            out[len - 2] = '\0';
            continue;                          /* 再去一轮空白 */
        }
        break;
    }

    len = strlen(out);
    if (len >= 2 && (out[len - 1] == '/' || out[len - 1] == '\\')) {
        unsigned char prev = (unsigned char)out[len - 2];
        if (prev != ':' && prev != '/' && prev != '\\') out[len - 1] = '\0';
    }
}

/* 以 UTF-8 路径打开文件。
 * 2026-12-07 实测缺陷：直接用 fopen 时，路径里只要有一个汉字（如 data/测试包裹.txt）
 * 就必然打不开——MSVCRT 的 fopen 按 ANSI 解释字节，而程序内部的路径统一是 UTF-8。
 * 现场验收时老师给的文件名极可能含中文，所以这里必须走宽字符接口。 */
FILE *cd_fopen(const char *path, const char *mode)
{
    char clean[1024];

    if (!path) return NULL;
    cd_clean_path(path, clean, sizeof(clean));
    path = clean;
#ifdef _WIN32
    wchar_t *wp;
    wchar_t wmode[8];
    FILE *fp;
    int i;
    wp = utf8_to_wide(path);
    if (!wp) return NULL;
    for (i = 0; i < 7 && mode[i]; i++) wmode[i] = (wchar_t)(unsigned char)mode[i];
    wmode[i] = L'\0';
    fp = _wfopen(wp, wmode);
    free(wp);
    return fp;
#else
    return fopen(path, mode);
#endif
}

int cd_file_to_text(const char *path, char **outText)
{
    FILE *fp;
    long size;
    char *buf;
    size_t n;

    if (!path || !outText) return -1;
    *outText = NULL;

    fp = cd_fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    size = ftell(fp);
    if (size < 0) { fclose(fp); return -1; }
    rewind(fp);

    buf = (char *)malloc((size_t)size + 1);
    if (!buf) { fclose(fp); return -1; }
    n = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    buf[n] = '\0';

    /* 去 UTF-8 BOM */
    if (n >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, n - 2);
        n -= 3;
    }

    /* 非 UTF-8 则按 GBK(CP_ACP) 转换 —— 教师用记事本保存的数据可能是 ANSI */
    if (n > 0 && !is_valid_utf8((const unsigned char *)buf, n)) {
#ifdef _WIN32
        size_t ulen = 0;
        char *conv = gbk_to_utf8(buf, n, &ulen);
        if (conv) {
            free(buf);
            *outText = conv;
            return 0;
        }
        /* 转换失败则原样返回，避免直接失败 */
#endif
    }

    *outText = buf;
    return 0;
}

char **cd_split_lines(char *text, int *outCount)
{
    char **lines;
    int count = 0, cap = 256, i = 0;
    if (!text) { if (outCount) *outCount = 0; return NULL; }

    lines = (char **)malloc((size_t)cap * sizeof(char *));
    if (!lines) { if (outCount) *outCount = 0; return NULL; }

    lines[count++] = text;
    while (text[i] != '\0') {
        if (text[i] == '\r') {
            text[i] = '\0';
            if (text[i + 1] == '\n') {
                i++;
                if (count >= cap) {
                    char **tmp;
                    cap *= 2;
                    tmp = (char **)realloc(lines, (size_t)cap * sizeof(char *));
                    if (!tmp) { free(lines); if (outCount) *outCount = 0; return NULL; }
                    lines = tmp;
                }
                lines[count++] = &text[i + 1];
            } else {
                if (count >= cap) {
                    char **tmp;
                    cap *= 2;
                    tmp = (char **)realloc(lines, (size_t)cap * sizeof(char *));
                    if (!tmp) { free(lines); if (outCount) *outCount = 0; return NULL; }
                    lines = tmp;
                }
                lines[count++] = &text[i + 1];
            }
        } else if (text[i] == '\n') {
            text[i] = '\0';
            if (count >= cap) {
                char **tmp;
                cap *= 2;
                tmp = (char **)realloc(lines, (size_t)cap * sizeof(char *));
                if (!tmp) { free(lines); if (outCount) *outCount = 0; return NULL; }
                lines = tmp;
            }
            lines[count++] = &text[i + 1];
        }
        i++;
    }
    if (outCount) *outCount = count;
    return lines;
}

int cd_locate_file(const char *fileName, char *out, size_t cap)
{
    char cand[2048];
    char clean[512];
    FILE *fp;

    if (!fileName || !out) return -1;
    /* 先清洗：去掉粘贴路径时带进来的引号/空格，否则下面所有尝试都注定失败 */
    cd_clean_path(fileName, clean, sizeof(clean));
    fileName = clean;

    /* 1) 原样（绝对路径或相对当前目录） */
    snprintf(cand, sizeof(cand), "%s", fileName);
    fp = cd_fopen(cand, "rb");
    if (fp) { fclose(fp); snprintf(out, cap, "%s", cand); return 0; }

    /* 2) ./data/<name> */
    snprintf(cand, sizeof(cand), "data/%s", fileName);
    fp = cd_fopen(cand, "rb");
    if (fp) { fclose(fp); snprintf(out, cap, "%s", cand); return 0; }

#ifdef _WIN32
    /* 3) 可执行文件同级 data/<name>（用宽字符接口取路径，避免中文目录被 ANI 转换破坏） */
    {
        wchar_t wexe[512];
        char exePath[1024];
        DWORD n = GetModuleFileNameW(NULL, wexe, (DWORD)(sizeof(wexe) / sizeof(wexe[0])));
        if (n > 0 && n < sizeof(wexe) / sizeof(wexe[0])) {
            int bytes = WideCharToMultiByte(CP_UTF8, 0, wexe, (int)n, NULL, 0, NULL, NULL);
            if (bytes > 0 && (size_t)bytes < sizeof(exePath)) {
                WideCharToMultiByte(CP_UTF8, 0, wexe, (int)n, exePath, bytes, NULL, NULL);
                exePath[bytes] = '\0';
                {
                    char *p = strrchr(exePath, '\\');
                    if (!p) p = strrchr(exePath, '/');
                    if (p) {
                        *p = '\0';
                        snprintf(cand, sizeof(cand), "%s/data/%s", exePath, fileName);
                        fp = cd_fopen(cand, "rb");
                        if (fp) { fclose(fp); snprintf(out, cap, "%s", cand); return 0; }
                        /* 再退一级（bin/ 的上一级） */
                        {
                            char *p2 = strrchr(exePath, '\\');
                            if (!p2) p2 = strrchr(exePath, '/');
                            if (p2) {
                                *p2 = '\0';
                                snprintf(cand, sizeof(cand), "%s/data/%s", exePath, fileName);
                                fp = cd_fopen(cand, "rb");
                                if (fp) { fclose(fp); snprintf(out, cap, "%s", cand); return 0; }
                            }
                        }
                    }
                }
            }
        }
    }
#endif

    snprintf(out, cap, "%s", fileName);
    return -1;
}

/* ============================ 字符串 ============================== */
void cd_trim(char *s)
{
    char *p;
    size_t len;
    if (!s) return;
    p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
}

int cd_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    return strcmp(a, b) == 0;
}

int cd_strieq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

int cd_parse_double(const char *s, double *out)
{
    char *end = NULL;
    double v;
    if (!s || !out) return 0;
    errno = 0;
    v = strtod(s, &end);
    if (end == s || errno == ERANGE) return 0;
    while (end && *end && isspace((unsigned char)*end)) end++;
    if (end && *end != '\0') return 0;          /* 尾部有垃圾字符 */
    if (v != v) return 0;                       /* NaN */
    *out = v;
    return 1;
}

int cd_parse_int(const char *s, int *out)
{
    char *end = NULL;
    long v;
    if (!s || !out) return 0;
    errno = 0;
    v = strtol(s, &end, 10);
    if (end == s || errno == ERANGE) return 0;
    while (end && *end && isspace((unsigned char)*end)) end++;
    if (end && *end != '\0') return 0;
    *out = (int)v;
    return 1;
}

int cd_parse_time12(const char *s)
{
    int y, mo, d, h, mi, i;
    if (!s) return 0;
    if (strlen(s) != 12) return 0;
    for (i = 0; i < 12; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    y  = (s[0]-'0')*1000 + (s[1]-'0')*100 + (s[2]-'0')*10 + (s[3]-'0');
    mo = (s[4]-'0')*10 + (s[5]-'0');
    d  = (s[6]-'0')*10 + (s[7]-'0');
    h  = (s[8]-'0')*10 + (s[9]-'0');
    mi = (s[10]-'0')*10 + (s[11]-'0');
    if (y < 1000 || y > 9999) return 0;
    if (mo < 1 || mo > 12) return 0;
    if (d < 1 || d > 31) return 0;
    if (h > 23 || mi > 59) return 0;
    return 1;
}

int cd_split(char *line, char *fields[], int maxFields)
{
    int n = 0;
    char *p = line;
    if (!line || !fields) return 0;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (n >= maxFields) break;
        fields[n++] = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
    }
    return n;
}

/* ========================== 显示与对齐 ============================ */

/* 解码一个 UTF-8 字符，返回消耗字节数；*cp 为码位 */
static int utf8_next(const char *s, unsigned int *cp)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) { *cp = u[0]; return 1; }
    if ((u[0] & 0xE0) == 0xC0 && u[1]) { *cp = ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu); return 2; }
    if ((u[0] & 0xF0) == 0xE0 && u[1] && u[2]) {
        *cp = ((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu);
        return 3;
    }
    if ((u[0] & 0xF8) == 0xF0 && u[1] && u[2] && u[3]) {
        *cp = ((u[0] & 0x07u) << 18) | ((u[1] & 0x3Fu) << 12) |
              ((u[2] & 0x3Fu) << 6) | (u[3] & 0x3Fu);
        return 4;
    }
    *cp = '?';
    return 1;
}

static int cp_width(unsigned int cp)
{
    /* 粗略判定东亚宽字符（中文、全角标点、箭头等）占 2 列 */
    if (cp < 0x80) return 1;
    if (cp >= 0x1100 && cp <= 0x115F) return 2;
    if (cp >= 0x2E80 && cp <= 0xA4CF) return 2;
    if (cp >= 0xA960 && cp <= 0xA97F) return 2;
    if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;
    if (cp >= 0xF900 && cp <= 0xFAFF) return 2;
    if (cp >= 0xFE30 && cp <= 0xFE6F) return 2;
    if (cp >= 0xFF00 && cp <= 0xFF60) return 2;
    if (cp >= 0xFFE0 && cp <= 0xFFE6) return 2;
    if (cp >= 0x20000 && cp <= 0x3FFFD) return 2;
    if (cp == 0x2192 || cp == 0x2190) return 2;   /* → ← */
    return 1;
}

int cd_disp_width(const char *s)
{
    int w = 0;
    if (!s) return 0;
    while (*s) {
        unsigned int cp;
        int bytes = utf8_next(s, &cp);
        w += cp_width(cp);
        s += bytes;
    }
    return w;
}

void cd_print_pad(const char *s, int width)
{
    int w = cd_disp_width(s);
    printf("%s", s ? s : "");
    while (w++ < width) putchar(' ');
}

void cd_print_pad_r(const char *s, int width)
{
    int w = cd_disp_width(s);
    while (w++ < width) putchar(' ');
    printf("%s", s ? s : "");
}

void cd_rule(int width, char ch)
{
    int i;
    for (i = 0; i < width; i++) putchar(ch);
    putchar('\n');
}

void cd_title(const char *text)
{
    printf("\n");
    cd_rule(66, '=');
    printf("%s\n", text ? text : "");
    cd_rule(66, '=');
}

/* ========================== 控制台 ================================ */
void cd_console_init(void)
{
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
#endif
}

void cd_clear(void)
{
#ifdef _WIN32
    system("cls");
#else
    system("clear");
#endif
}

void cd_pause(void)
{
    int c;
    printf("\n按回车键继续……");
    fflush(stdout);
    while ((c = getchar()) != '\n' && c != EOF) { /* 吃掉多余字符 */ }
}
