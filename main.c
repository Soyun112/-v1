// AI 사용 quota(세션·주간 한도)를 보고 과제 작업을 여러 AI에 나눠 맡기는 배분 프로그램
// real 모드(현실 모드): 여러 AI, quota 두 종류, 정수 단위로 urgent 작업을 먼저 고르는 greedy heuristic
// basic 모드(기본 모드): AI 하나·자원 하나에 대한 fractional knapsack (efficiency순, 마지막만 소수 배분)
// 검증: brute force·DP 비교, tie-break, 반례, 실행 시간 (seed 고정 xorshift32)
// 계산 함수는 콘솔(VS)·웹(emcc) 공용, 웹 진입점은 파일 끝 web_*

#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _MSC_VER
#pragma execution_character_set("utf-8")
#endif

#define MAX_AI 16
#define MAX_TASK 50
#define MAX_TYPE 8
#define MAX_ASSIGN 1024
#define N_TEST 100
#define MAX_FIELD 32
#define LINE_LEN 1024
#define PATH_LEN 300
// 시각 없음(CSV의 -1)을 나타내는 값
#define TIME_NONE INT_MIN
#define DEFAULT_NOW "2026-12-01 14:00"
#define DEFAULT_DIR "data"
// 실수 비교 허용 오차
#define EPS 1e-9
// ratio가 0일 때의 efficiency (무한대 취급)
#define EFF_INF 1e18
// 선택 설명 버퍼: 웹은 모든 단계를 기록해 크게, 콘솔은 처음 두 단계만이라 작게
#ifdef __EMSCRIPTEN__
#define EXPLAIN_LEN (1 << 20)
#else
#define EXPLAIN_LEN 8192
#endif

// 후보 제외 이유이자 미배분 이유
enum { R_NONE, R_NO_AI, R_QUOTA, R_UNKNOWN, R_PAST };
enum { MODE_BASIC, MODE_REAL };
// cost 상태: 사용 가능 / 모름(-1 또는 0) / 불가(-2)
enum { COST_OK, COST_UNKNOWN, COST_UNABLE };
// quota 종류 비트: 세션(short)=1, 주간(long)=2
enum { SIDE_NONE = 0, SIDE_S = 1, SIDE_L = 2, SIDE_BOTH = 3 };

// AI 계정 하나: 고정 정보(한도·주기) + 현재 잔여·reset 시각 (분, 기준 시각 = 0)
typedef struct {
    char id[32];
    char service[32];
    char plan[32];
    char model[48];
    char measure[32];
    char unit[24];
    char sWindow[16];
    char lWindow[16];
    char sResetStr[24];
    char lResetStr[24];
    char note[128];
    double sLimit, sLeft, lLimit, lLeft;
    int sReset, lReset;
    // 배분 전 잔여
    double sLeft0, lLeft0;
} AI;

// 작업 유형 (types.csv 한 행)
typedef struct {
    int id;
    char code[16];
    char name[48];
    char unit[32];
} TaskType;

// 유형×AI 조합: grade(2 추천, 1 가능, 0 불가)와 단위당 cost (-1 모름, -2 불가)
typedef struct {
    int grade;
    char label[16];
    double sCost, lCost;
} Profile;

// 작업 하나: value = 단위당 가치(중요도), left = 아직 배분 안 된 단위
typedef struct {
    char id[16];
    char name[96];
    char subject[48];
    char typeCode[16];
    char deadlineStr[24];
    int typeIdx;
    int units;
    int deadline;
    double value;
    double left;
    int urgent;
    int reason;
} Task;

// 배분 입력 전체 (AI, 유형, profile, 작업, 기준 시각)
typedef struct {
    AI ai[MAX_AI];
    int nAi;
    TaskType type[MAX_TYPE];
    int nType;
    Profile prof[MAX_TYPE][MAX_AI];
    int nProf;
    Task task[MAX_TASK];
    int nTask;
    int now;
} Instance;

// 배분 기록 한 줄 (선택 시점의 ratio·efficiency 포함)
typedef struct {
    int taskIdx, aiIdx;
    double amount, sAfter, lAfter;
    double ratio, eff;
    int urgent;
} Assign;

// 배분 결과 + 1단위도 못 받아 제외된 (작업, AI) 목록
typedef struct {
    Assign a[MAX_ASSIGN];
    int n;
    double totalValue;
    int mode;
    int fixedAi;
    int blockT[MAX_TASK * MAX_AI];
    int blockA[MAX_TASK * MAX_AI];
    int nBlock;
} Result;

// 1단위도 못 받아 제외된 (작업, AI) 표시
typedef unsigned char Blocked[MAX_TASK][MAX_AI];

// 무작위 비교 한 회의 결과
typedef struct {
    int no;
    double greedy, ignore, best, rate, rateIgnore;
} Verify;

// CSV 파일을 헤더 이름으로 읽는 reader
typedef struct {
    FILE *fp;
    char path[PATH_LEN];
    char line[LINE_LEN];
    char *f[MAX_FIELD];
    int nf;
    int lineNo;
    int col[MAX_FIELD];
    int nCol;
} CsvReader;

static Instance g_data;
static Instance g_work;
static Instance g_tmp;
static Result g_result;
static Verify g_verify[N_TEST];
static int g_nVerify;
static double g_matchRate, g_avgRate;
static char g_counterText[1024];
static int g_loaded, g_assigned, g_verified, g_quotaSet;
static long long g_baseAbs;
static char g_nowStr[24];
static char g_dataDir[PATH_LEN] = DEFAULT_DIR;
static int g_warn;
static Blocked g_blocked;
static char g_explain[EXPLAIN_LEN];

// CSV 열 이름 ('?'는 선택 열), ai.csv의 잔여·reset 열은 읽지 않고 입력으로 받음
static const char *AI_COLS[] = { "ai_id", "service", "plan", "model", "measure_type", "unit",
    "short_limit", "?short_left", "short_window", "?short_reset",
    "long_limit", "?long_left", "long_window", "?long_reset", "?note" };
static const char *TYPE_COLS[] = { "type_id", "type_code", "name", "unit" };
static const char *PROF_COLS[] = { "type_code", "ai_id", "grade", "?grade_label", "short_cost", "long_cost",
    "?measured", "?target", "?source" };
static const char *TASK_COLS[] = { "task_id", "name", "subject", "type_code", "units", "value", "deadline" };

// 크기 제한 복사, UTF-8 글자 중간에서 잘리지 않게 끝을 맞춤
static void copyStr(char *dst, size_t size, const char *src)
{
    size_t n;
    if (src == NULL) src = "";
    strncpy(dst, src, size - 1);
    dst[size - 1] = '\0';
    n = strlen(dst);
    if (src[n] != '\0') {
        // 잘린 위치가 continuation byte(10xxxxxx)면 글자 시작까지 뒤로
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
        dst[n] = '\0';
    }
}

// 앞뒤 공백·개행 제거
static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    *e = '\0';
    return s;
}

// UTF-8 BOM(EF BB BF) 건너뜀
static char *skipBom(char *s)
{
    if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) return s + 3;
    return s;
}

// 한 줄 읽기, 버퍼보다 긴 줄은 나머지를 버리고 2 반환
static int readLine(FILE *fp, char *buf, int size)
{
    size_t len;
    int cut = 0;
    if (fgets(buf, size, fp) == NULL) return 0;
    len = strlen(buf);
    if (len > 0 && buf[len - 1] != '\n' && !feof(fp)) {
        int c;
        cut = 1;
        while ((c = fgetc(fp)) != '\n' && c != EOF) {
        }
    }
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
    return cut ? 2 : 1;
}

// CSV 한 줄을 필드로 분리 (따옴표 안 쉼표, "" 이스케이프 처리)
static int splitCsv(char *line, char **f, int max)
{
    int n = 0;
    char *p = line;
    while (n < max) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '"') {
            char *start, *out;
            int more;
            p++;
            start = out = p;
            while (*p) {
                if (*p == '"') {
                    if (p[1] == '"') {
                        *out++ = '"';
                        p += 2;
                    } else {
                        p++;
                        break;
                    }
                } else {
                    *out++ = *p++;
                }
            }
            while (*p && *p != ',') p++;
            more = (*p == ',');
            *out = '\0';
            f[n++] = trim(start);
            if (!more) break;
            p++;
        } else {
            char *start = p;
            while (*p && *p != ',') p++;
            if (*p == ',') {
                *p = '\0';
                p++;
                f[n++] = trim(start);
            } else {
                f[n++] = trim(start);
                break;
            }
        }
    }
    return n;
}

// 문자열 전체가 숫자일 때만 성공
static int parseNum(const char *s, double *out)
{
    char *end;
    double v;
    if (s == NULL || *s == '\0') return 0;
    v = strtod(s, &end);
    if (end == s || *end != '\0') return 0;
    if (!(v > -1e12 && v < 1e12)) return 0;
    *out = v;
    return 1;
}

// 정수만 허용
static int parseInt(const char *s, int *out)
{
    double v;
    if (!parseNum(s, &v)) return 0;
    if (v != (double)(long long)v || v > INT_MAX || v < INT_MIN) return 0;
    *out = (int)v;
    return 1;
}

// 0 이상 또는 -1(모름/없음), -2(불가)만 허용
static int parseQuota(const char *s, double *out)
{
    double v;
    if (!parseNum(s, &v)) return 0;
    if (v < 0 && v != -1.0 && v != -2.0) return 0;
    *out = v;
    return 1;
}

// 윤년 판정
static int isLeap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

// 월별 일수
static int daysInMonth(int y, int m)
{
    static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 2 && isLeap(y)) return 29;
    return d[m - 1];
}

// 그레고리력 날짜 → 1970-01-01 기준 일수
static long long daysFromCivil(int y, int m, int d)
{
    long long yy = y - (m <= 2 ? 1 : 0);
    long long era = (yy >= 0 ? yy : yy - 399) / 400;
    long long yoe = yy - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// "YYYY-MM-DD HH:MM" → 절대 분
static int parseAbsTime(const char *s, long long *out)
{
    int y, mo, d, h, mi, n = 0;
    if (s == NULL) return 0;
    if (sscanf(s, "%4d-%2d-%2d %2d:%2d%n", &y, &mo, &d, &h, &mi, &n) != 5) return 0;
    if (s[n] != '\0') return 0;
    if (y < 1900 || y > 2999 || mo < 1 || mo > 12) return 0;
    if (d < 1 || d > daysInMonth(y, mo)) return 0;
    if (h < 0 || h > 23 || mi < 0 || mi > 59) return 0;
    *out = daysFromCivil(y, mo, d) * 1440 + h * 60 + mi;
    return 1;
}

// 기준 시각부터의 상대 분, "-1"이면 TIME_NONE
static int parseTime(const char *s, int *out)
{
    long long a, r;
    if (s != NULL && strcmp(s, "-1") == 0) {
        *out = TIME_NONE;
        return 1;
    }
    if (!parseAbsTime(s, &a)) return 0;
    r = a - g_baseAbs;
    if (r >= INT_MAX || r <= INT_MIN) return 0;
    *out = (int)r;
    return 1;
}

// 남은 시간 표시 (N일 N시간 / N시간 N분)
static void fmtRemain(int rel, char *buf, size_t n)
{
    int d, h, m;
    if (rel == TIME_NONE) {
        copyStr(buf, n, "없음");
        return;
    }
    if (rel <= 0) {
        copyStr(buf, n, "지남");
        return;
    }
    d = rel / 1440;
    h = (rel % 1440) / 60;
    m = rel % 60;
    if (d > 0) snprintf(buf, n, "%d일 %d시간", d, h);
    else if (h > 0) snprintf(buf, n, "%d시간 %d분", h, m);
    else snprintf(buf, n, "%d분", m);
}

// reset 시각 표시용 "MM-DD HH:MM"
static void fmtShortTime(const char *raw, int rel, char *buf, size_t n)
{
    if (rel == TIME_NONE) {
        copyStr(buf, n, "모름");
        return;
    }
    if (strlen(raw) == 16) copyStr(buf, n, raw + 5);
    else copyStr(buf, n, raw);
}

// 수치 표시: -1 → 모름, -2 → 불가
static void fmtNum(double v, char *buf, size_t n)
{
    if (v == -1.0) copyStr(buf, n, "모름");
    else if (v == -2.0) copyStr(buf, n, "불가");
    else snprintf(buf, n, "%g", v);
}

// 한도 표시: -1 → 없음
static void fmtLimit(double limit, char *buf, size_t n)
{
    if (limit == -1.0) copyStr(buf, n, "없음");
    else fmtNum(limit, buf, n);
}

// 잔여 표시: 그 쪽 한도가 없으면 -
static void fmtLeft(double limit, double left, char *buf, size_t n)
{
    if (limit == -1.0) copyStr(buf, n, "-");
    else fmtNum(left, buf, n);
}

// UTF-8 한 글자 디코드, 바이트 수 반환
static int utf8Next(const unsigned char *s, int *cp)
{
    if (s[0] < 0x80) {
        *cp = s[0];
        return 1;
    }
    if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        *cp = ((s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        return 2;
    }
    if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        *cp = ((s[0] & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        return 3;
    }
    if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        *cp = ((s[0] & 0x07) << 18) | ((s[1] & 0x3F) << 12) | ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return 4;
    }
    *cp = '?';
    return 1;
}

// 한글·CJK·전각 문자는 화면 폭 2
static int charWidth(int cp)
{
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFF60) || cp >= 0x1F300) return 2;
    return 1;
}

// 화면 폭 기준으로 자르고 공백을 채워 표 칸 출력
static void printCell(const char *s, int w, int right)
{
    const unsigned char *p = (const unsigned char *)s;
    int used = 0, bytes = 0, cp, k, len, cw, i;
    while (p[bytes]) {
        k = utf8Next(p + bytes, &cp);
        cw = charWidth(cp);
        if (used + cw > w) break;
        used += cw;
        bytes += k;
    }
    len = bytes;
    if (right) for (i = used; i < w; i++) putchar(' ');
    fwrite(s, 1, (size_t)len, stdout);
    if (!right) for (i = used; i < w; i++) putchar(' ');
    putchar(' ');
}

// 표 구분선
static void printRule(int w)
{
    int i;
    for (i = 0; i < w; i++) putchar('-');
    putchar('\n');
}

// ai_id → 인덱스
static int findAi(const Instance *in, const char *id)
{
    int i;
    for (i = 0; i < in->nAi; i++)
        if (strcmp(in->ai[i].id, id) == 0) return i;
    return -1;
}

// type_code → 인덱스
static int findType(const Instance *in, const char *code)
{
    int i;
    for (i = 0; i < in->nType; i++)
        if (strcmp(in->type[i].code, code) == 0) return i;
    return -1;
}

// mask에 세션이 포함되고 세션 한도가 있을 때만 세션 quota 사용
static int useS(const AI *a, int mask)
{
    return (mask & SIDE_S) && a->sLimit != -1.0;
}

// mask에 주간이 포함되고 주간 한도가 있을 때만 주간 quota 사용
static int useL(const AI *a, int mask)
{
    return (mask & SIDE_L) && a->lLimit != -1.0;
}

// 사용하는 quota 쪽 cost 상태: -2 하나라도 있으면 불가, -1 또는 0이면 모름
static int costStateM(const AI *a, const Profile *p, int mask)
{
    int st = COST_OK;
    if (useS(a, mask)) {
        if (p->sCost == -2.0) return COST_UNABLE;
        if (p->sCost == -1.0 || p->sCost == 0.0) st = COST_UNKNOWN;
    }
    if (useL(a, mask)) {
        if (p->lCost == -2.0) return COST_UNABLE;
        if (p->lCost == -1.0 || p->lCost == 0.0) st = COST_UNKNOWN;
    }
    return st;
}

// 세션·주간 모두 보는 cost 상태
static int costState(const AI *a, const Profile *p)
{
    return costStateM(a, p, SIDE_BOTH);
}

// CSV 경고 출력, 그 행은 건너뜀
static void warnRow(const CsvReader *r, const char *msg, const char *val)
{
    g_warn++;
    printf("  [경고] %s %d행: %s", r->path, r->lineNo, msg);
    if (val != NULL) printf(" (값: \"%s\")", val);
    printf(" -> 이 행은 건너뜁니다\n");
}

// CSV 경고만 출력, 행은 사용
static void warnInfo(const CsvReader *r, const char *msg, const char *val)
{
    g_warn++;
    printf("  [경고] %s %d행: %s", r->path, r->lineNo, msg);
    if (val != NULL) printf(" (값: \"%s\")", val);
    printf("\n");
}

// 헤더에서 필요한 열 위치를 찾음, '?'로 시작하는 열은 선택 열
static int csvOpen(CsvReader *r, const char *dir, const char *name, const char **cols, int nCols)
{
    char *h[MAX_FIELD];
    int nh, i, j, rc;
    memset(r, 0, sizeof(*r));
    snprintf(r->path, sizeof(r->path), "%s/%s", dir, name);
    r->fp = fopen(r->path, "rb");
    if (r->fp == NULL) {
        printf("  [오류] 파일을 열 수 없습니다: %s\n", r->path);
        return 0;
    }
    rc = readLine(r->fp, r->line, LINE_LEN);
    r->lineNo = 1;
    if (rc == 0) {
        printf("  [오류] 빈 파일입니다: %s\n", r->path);
        fclose(r->fp);
        r->fp = NULL;
        return 0;
    }
    nh = splitCsv(skipBom(r->line), h, MAX_FIELD);
    r->nCol = nCols;
    for (i = 0; i < nCols; i++) {
        const char *want = cols[i];
        int optional = 0;
        if (want[0] == '?') {
            optional = 1;
            want++;
        }
        r->col[i] = -1;
        for (j = 0; j < nh; j++)
            if (strcmp(trim(h[j]), want) == 0) {
                r->col[i] = j;
                break;
            }
        if (r->col[i] < 0 && !optional) {
            printf("  [오류] %s: 헤더에 '%s' 열이 없습니다\n", r->path, want);
            fclose(r->fp);
            r->fp = NULL;
            return 0;
        }
    }
    return 1;
}

// 다음 데이터 행 (빈 줄·너무 긴 줄 건너뜀)
static int csvNext(CsvReader *r)
{
    int rc;
    while ((rc = readLine(r->fp, r->line, LINE_LEN)) != 0) {
        r->lineNo++;
        if (rc == 2) {
            warnRow(r, "줄이 너무 깁니다", NULL);
            continue;
        }
        if (trim(r->line)[0] == '\0') continue;
        r->nf = splitCsv(r->line, r->f, MAX_FIELD);
        return 1;
    }
    return 0;
}

// 요청한 k번째 열 값, 열이 없으면 ""
static const char *csvGet(const CsvReader *r, int k)
{
    int c = r->col[k];
    if (c < 0 || c >= r->nf) return "";
    return r->f[c];
}

// 파일 닫기
static void csvClose(CsvReader *r)
{
    if (r->fp != NULL) fclose(r->fp);
    r->fp = NULL;
}

static void civilFromDays(long long z, int *y, int *m, int *d);
static void fmtAbsTime(int rel, char *buf, size_t n);

// 주기 문자열 4h/5h/1d/1w/1mo → 분, mo는 개월 수로
static int parseWindow(const char *w, int *num, int *month)
{
    char *end;
    long v;
    if (w == NULL || *w == '\0') return 0;
    v = strtol(w, &end, 10);
    if (end == w || v < 1 || v > 1000) return 0;
    *month = 0;
    if (strcmp(end, "h") == 0) *num = (int)v * 60;
    else if (strcmp(end, "d") == 0) *num = (int)v * 1440;
    else if (strcmp(end, "w") == 0) *num = (int)v * 10080;
    else if (strcmp(end, "mo") == 0) {
        *num = (int)v;
        *month = 1;
    } else return 0;
    return 1;
}

// 기본 reset = 기준 시각 + 주기 (상대 분), rel이 NULL이면 형식 검사만
static int windowEnd(const char *w, int *rel)
{
    int num, month, y, m, d;
    long long days, mins, abs;
    if (!parseWindow(w, &num, &month)) return 0;
    if (rel == NULL) return 1;
    if (!month) {
        *rel = num;
        return 1;
    }
    days = g_baseAbs >= 0 ? g_baseAbs / 1440 : -((-g_baseAbs + 1439) / 1440);
    mins = g_baseAbs - days * 1440;
    civilFromDays(days, &y, &m, &d);
    // 개월 단위는 달력으로 더하고, 그 달에 없는 날이면 말일로
    m += num;
    y += (m - 1) / 12;
    m = (m - 1) % 12 + 1;
    if (d > daysInMonth(y, m)) d = daysInMonth(y, m);
    abs = daysFromCivil(y, m, d) * 1440 + mins;
    *rel = (int)(abs - g_baseAbs);
    return 1;
}

// 세션은 short_window, 주간은 long_window로 기본 reset 계산
static int defaultReset(const AI *a, int longSide)
{
    int rel;
    if (!windowEnd(longSide ? a->lWindow : a->sWindow, &rel)) return TIME_NONE;
    return rel;
}

// 한쪽 quota의 잔여·reset 지정, 배분 전 잔여(left0)도 같이 맞춤
static void setQuota(AI *a, int longSide, double left, int rel)
{
    char buf[24];
    fmtAbsTime(rel, buf, sizeof(buf));
    if (longSide) {
        a->lLeft = a->lLeft0 = left;
        a->lReset = rel;
        copyStr(a->lResetStr, sizeof(a->lResetStr), buf);
    } else {
        a->sLeft = a->sLeft0 = left;
        a->sReset = rel;
        copyStr(a->sResetStr, sizeof(a->sResetStr), buf);
    }
}

// 한도가 있는 쪽은 잔여 = 한도, reset = 기본값
static void setQuotaMax(AI *a)
{
    if (a->sLimit == -1.0) setQuota(a, 0, -1.0, TIME_NONE);
    else setQuota(a, 0, a->sLimit, defaultReset(a, 0));
    if (a->lLimit == -1.0) setQuota(a, 1, -1.0, TIME_NONE);
    else setQuota(a, 1, a->lLimit, defaultReset(a, 1));
}

// ai.csv 읽기: 한도·주기 같은 고정 정보만 사용, 잔여는 최대치로 시작
static int loadAi(const char *dir, Instance *in)
{
    CsvReader r;
    if (!csvOpen(&r, dir, "ai.csv", AI_COLS, 15)) return -1;
    while (csvNext(&r)) {
        AI a;
        const char *id = csvGet(&r, 0);
        memset(&a, 0, sizeof(a));
        if (id[0] == '\0') {
            warnRow(&r, "ai_id가 비어 있습니다", NULL);
            continue;
        }
        if (findAi(in, id) >= 0) {
            warnRow(&r, "ai_id가 중복됩니다", id);
            continue;
        }
        if (in->nAi >= MAX_AI) {
            warnRow(&r, "AI는 최대 16개까지입니다", id);
            continue;
        }
        copyStr(a.id, sizeof(a.id), id);
        copyStr(a.service, sizeof(a.service), csvGet(&r, 1));
        copyStr(a.plan, sizeof(a.plan), csvGet(&r, 2));
        copyStr(a.model, sizeof(a.model), csvGet(&r, 3));
        copyStr(a.measure, sizeof(a.measure), csvGet(&r, 4));
        copyStr(a.unit, sizeof(a.unit), csvGet(&r, 5));
        if (!parseQuota(csvGet(&r, 6), &a.sLimit)) { warnRow(&r, "short_limit 형식 오류", csvGet(&r, 6)); continue; }
        copyStr(a.sWindow, sizeof(a.sWindow), csvGet(&r, 8));
        if (!parseQuota(csvGet(&r, 10), &a.lLimit)) { warnRow(&r, "long_limit 형식 오류", csvGet(&r, 10)); continue; }
        copyStr(a.lWindow, sizeof(a.lWindow), csvGet(&r, 12));
        copyStr(a.note, sizeof(a.note), csvGet(&r, 14));
        if (a.sLimit >= 0 && !windowEnd(a.sWindow, NULL))
            warnInfo(&r, "short_window 형식 오류 (예: 4h, 5h, 1d, 1w, 1mo), 세션 재설정은 모름으로 처리합니다", a.sWindow);
        if (a.lLimit >= 0 && !windowEnd(a.lWindow, NULL))
            warnInfo(&r, "long_window 형식 오류 (예: 4h, 5h, 1d, 1w, 1mo), 주간 재설정은 모름으로 처리합니다", a.lWindow);
        setQuotaMax(&a);
        in->ai[in->nAi++] = a;
    }
    csvClose(&r);
    return in->nAi;
}

// types.csv 읽기
static int loadTypes(const char *dir, Instance *in)
{
    CsvReader r;
    if (!csvOpen(&r, dir, "types.csv", TYPE_COLS, 4)) return -1;
    while (csvNext(&r)) {
        TaskType t;
        const char *code = csvGet(&r, 1);
        memset(&t, 0, sizeof(t));
        if (!parseInt(csvGet(&r, 0), &t.id)) { warnRow(&r, "type_id 형식 오류", csvGet(&r, 0)); continue; }
        if (code[0] == '\0') { warnRow(&r, "type_code가 비어 있습니다", NULL); continue; }
        if (findType(in, code) >= 0) { warnRow(&r, "type_code가 중복됩니다", code); continue; }
        if (in->nType >= MAX_TYPE) { warnRow(&r, "유형은 최대 8개까지입니다", code); continue; }
        copyStr(t.code, sizeof(t.code), code);
        copyStr(t.name, sizeof(t.name), csvGet(&r, 2));
        copyStr(t.unit, sizeof(t.unit), csvGet(&r, 3));
        in->type[in->nType++] = t;
    }
    csvClose(&r);
    return in->nType;
}

// profiles.csv 읽기: 유형×AI의 grade와 단위당 cost (소수 허용)
static int loadProfiles(const char *dir, Instance *in)
{
    CsvReader r;
    if (!csvOpen(&r, dir, "profiles.csv", PROF_COLS, 9)) return -1;
    while (csvNext(&r)) {
        Profile p;
        int ti = findType(in, csvGet(&r, 0));
        int ai = findAi(in, csvGet(&r, 1));
        memset(&p, 0, sizeof(p));
        if (ti < 0) { warnRow(&r, "types.csv에 없는 type_code", csvGet(&r, 0)); continue; }
        if (ai < 0) { warnRow(&r, "ai.csv에 없는 ai_id", csvGet(&r, 1)); continue; }
        if (!parseInt(csvGet(&r, 2), &p.grade) || p.grade < 0 || p.grade > 2) {
            warnRow(&r, "grade는 0, 1, 2 중 하나여야 합니다", csvGet(&r, 2));
            continue;
        }
        if (!parseQuota(csvGet(&r, 4), &p.sCost)) { warnRow(&r, "short_cost 형식 오류", csvGet(&r, 4)); continue; }
        if (!parseQuota(csvGet(&r, 5), &p.lCost)) { warnRow(&r, "long_cost 형식 오류", csvGet(&r, 5)); continue; }
        copyStr(p.label, sizeof(p.label), csvGet(&r, 3));
        if (in->prof[ti][ai].grade >= 0) {
            warnInfo(&r, "같은 유형·AI 조합이 다시 나와 뒤의 값으로 덮어씁니다", csvGet(&r, 1));
            in->nProf--;
        }
        in->prof[ti][ai] = p;
        in->nProf++;
    }
    csvClose(&r);
    return in->nProf;
}

// tasks.csv 읽기 (예시 작업)
static int loadTasks(const char *dir, Instance *in)
{
    CsvReader r;
    int i;
    if (!csvOpen(&r, dir, "tasks.csv", TASK_COLS, 7)) return -1;
    while (csvNext(&r)) {
        Task t;
        const char *id = csvGet(&r, 0);
        int dup = 0;
        memset(&t, 0, sizeof(t));
        if (id[0] == '\0') { warnRow(&r, "task_id가 비어 있습니다", NULL); continue; }
        for (i = 0; i < in->nTask; i++)
            if (strcmp(in->task[i].id, id) == 0) dup = 1;
        if (dup) { warnRow(&r, "task_id가 중복됩니다", id); continue; }
        if (in->nTask >= MAX_TASK) { warnRow(&r, "작업은 최대 50개까지입니다", id); continue; }
        t.typeIdx = findType(in, csvGet(&r, 3));
        if (t.typeIdx < 0) { warnRow(&r, "types.csv에 없는 type_code", csvGet(&r, 3)); continue; }
        if (!parseInt(csvGet(&r, 4), &t.units) || t.units < 1) {
            warnRow(&r, "units는 1 이상의 정수여야 합니다", csvGet(&r, 4));
            continue;
        }
        if (!parseNum(csvGet(&r, 5), &t.value) || t.value < 1 || t.value > 5) {
            warnRow(&r, "value는 1~5여야 합니다", csvGet(&r, 5));
            continue;
        }
        if (!parseTime(csvGet(&r, 6), &t.deadline)) {
            warnRow(&r, "deadline 형식 오류 (예: 2026-12-01 14:00)", csvGet(&r, 6));
            continue;
        }
        copyStr(t.id, sizeof(t.id), id);
        copyStr(t.name, sizeof(t.name), csvGet(&r, 1));
        copyStr(t.subject, sizeof(t.subject), csvGet(&r, 2));
        copyStr(t.typeCode, sizeof(t.typeCode), csvGet(&r, 3));
        copyStr(t.deadlineStr, sizeof(t.deadlineStr), csvGet(&r, 6));
        t.left = t.units;
        t.reason = R_NONE;
        in->task[in->nTask++] = t;
    }
    csvClose(&r);
    return in->nTask;
}

// AI·유형·profile을 임시로 읽고 모두 성공할 때만 반영, 작업 목록은 비움
static int loadAll(const char *dir)
{
    Instance *in = &g_tmp;
    int i, j, nA, nT, nP;
    memset(in, 0, sizeof(*in));
    // profile이 없는 조합은 grade -1, cost -2(불가)
    for (i = 0; i < MAX_TYPE; i++)
        for (j = 0; j < MAX_AI; j++) {
            in->prof[i][j].grade = -1;
            in->prof[i][j].sCost = -2.0;
            in->prof[i][j].lCost = -2.0;
        }
    g_warn = 0;
    printf("\n'%s' 폴더에서 불러오는 중...\n", dir);
    nA = loadAi(dir, in);
    nT = loadTypes(dir, in);
    nP = (nA >= 0 && nT >= 0) ? loadProfiles(dir, in) : -1;
    if (nA < 0 || nT < 0 || nP < 0) {
        printf("불러오기 실패: 파일을 확인하세요. 이전 데이터는 그대로 유지합니다.\n");
        return 0;
    }
    if (nA == 0 || nT == 0) {
        printf("불러오기 실패: 유효한 AI와 유형이 각각 1개 이상 있어야 합니다.\n");
        return 0;
    }
    if (nP == 0) {
        printf("  [경고] profiles.csv에 유효한 행이 없습니다. 모든 작업이 '가능한 AI 없음'이 됩니다.\n");
        g_warn++;
    }
    in->now = 0;
    in->nTask = 0;
    g_data = *in;
    g_loaded = 1;
    g_assigned = 0;
    g_quotaSet = 0;
    printf("불러오기 완료: AI %d개, 유형 %d개, 프로필 %d개 (경고 %d건)\n", nA, nT, nP, g_warn);
    printf("잔여량은 최대치, 재설정은 기준 시각 + 주기로 두었습니다. 작업 목록은 비어 있습니다 (메뉴 2, 3에서 입력).\n");
    return 1;
}

// AI 계정 표
static void printAiTable(const Instance *in)
{
    int i;
    char b[11][48];
    printf("\n[AI 계정] 현재 시각 %s\n", g_nowStr);
    printRule(116);
    printCell("#", 2, 1);
    printCell("ai_id", 15, 0);
    printCell("서비스", 10, 0);
    printCell("플랜", 9, 0);
    printCell("단위", 6, 0);
    printCell("세션한도", 8, 1);
    printCell("세션잔여", 8, 1);
    printCell("주기", 4, 0);
    printCell("세션리셋", 11, 0);
    printCell("주간한도", 8, 1);
    printCell("주간잔여", 8, 1);
    printCell("주기", 7, 0);
    printCell("주간리셋", 11, 0);
    putchar('\n');
    printRule(116);
    for (i = 0; i < in->nAi; i++) {
        const AI *a = &in->ai[i];
        snprintf(b[0], 48, "%d", i + 1);
        fmtLimit(a->sLimit, b[1], 48);
        fmtLeft(a->sLimit, a->sLeft, b[2], 48);
        fmtShortTime(a->sResetStr, a->sReset, b[3], 48);
        fmtLimit(a->lLimit, b[4], 48);
        fmtLeft(a->lLimit, a->lLeft, b[5], 48);
        fmtShortTime(a->lResetStr, a->lReset, b[6], 48);
        printCell(b[0], 2, 1);
        printCell(a->id, 15, 0);
        printCell(a->service, 10, 0);
        printCell(a->plan, 9, 0);
        printCell(a->unit, 6, 0);
        printCell(b[1], 8, 1);
        printCell(b[2], 8, 1);
        printCell(a->sLimit == -1.0 ? "-" : a->sWindow, 4, 0);
        printCell(a->sLimit == -1.0 ? "-" : b[3], 11, 0);
        printCell(b[4], 8, 1);
        printCell(b[5], 8, 1);
        printCell(a->lLimit == -1.0 ? "-" : a->lWindow, 7, 0);
        printCell(a->lLimit == -1.0 ? "-" : b[6], 11, 0);
        putchar('\n');
    }
    printRule(116);
    printf("세션 = 짧은 주기 한도, 주간 = 긴 주기 한도. '없음' = 그 쪽 한도 없음(-1), '모름' = 알 수 없음(-1)\n");
}

// 작업 유형 표
static void printTypeTable(const Instance *in)
{
    int i;
    char b[16];
    printf("\n[작업 유형]\n");
    printRule(54);
    printCell("id", 3, 1);
    printCell("type_code", 10, 0);
    printCell("이름", 14, 0);
    printCell("단위", 22, 0);
    putchar('\n');
    printRule(54);
    for (i = 0; i < in->nType; i++) {
        snprintf(b, sizeof(b), "%d", in->type[i].id);
        printCell(b, 3, 1);
        printCell(in->type[i].code, 10, 0);
        printCell(in->type[i].name, 14, 0);
        printCell(in->type[i].unit, 22, 0);
        putchar('\n');
    }
    printRule(54);
}

// 유형×AI grade 표와 cost 상세
static void printProfileTable(const Instance *in)
{
    int i, j, nUnknown = 0;
    char b[32];
    printf("\n[유형별 AI 등급] 추천=2, 가능=1, 불가=0, ?=필요한 소모량 모름, x=처리 불가(-2), 공란=프로필 없음\n");
    printRule(11 + in->nAi * 7);
    printCell("유형", 10, 0);
    for (j = 0; j < in->nAi; j++) {
        snprintf(b, sizeof(b), "A%d", j + 1);
        printCell(b, 6, 0);
    }
    putchar('\n');
    printRule(11 + in->nAi * 7);
    for (i = 0; i < in->nType; i++) {
        printCell(in->type[i].code, 10, 0);
        for (j = 0; j < in->nAi; j++) {
            const Profile *p = &in->prof[i][j];
            int st;
            if (p->grade < 0) {
                printCell("", 6, 0);
                continue;
            }
            st = costState(&in->ai[j], p);
            snprintf(b, sizeof(b), "%s%s", p->grade == 2 ? "추천" : p->grade == 1 ? "가능" : "불가",
                     p->grade == 0 ? "" : st == COST_UNKNOWN ? "?" : st == COST_UNABLE ? "x" : "");
            printCell(b, 6, 0);
        }
        putchar('\n');
    }
    printRule(11 + in->nAi * 7);
    for (j = 0; j < in->nAi; j++) printf("A%d=%s%s", j + 1, in->ai[j].id, (j % 5 == 4 || j == in->nAi - 1) ? "\n" : "  ");
    printf("\n[소모량 상세] 등급 1 이상인 조합만 (세션 소모 / 주간 소모, 한도 없는 쪽은 -)\n");
    for (i = 0; i < in->nType; i++) {
        printf("  %-9s", in->type[i].code);
        for (j = 0; j < in->nAi; j++) {
            const Profile *p = &in->prof[i][j];
            char s[16], l[16];
            if (p->grade < 1) continue;
            if (in->ai[j].sLimit == -1.0) copyStr(s, sizeof(s), "-");
            else fmtNum(p->sCost, s, sizeof(s));
            if (in->ai[j].lLimit == -1.0) copyStr(l, sizeof(l), "-");
            else fmtNum(p->lCost, l, sizeof(l));
            printf(" A%d(%s/%s)", j + 1, s, l);
            if (costState(&in->ai[j], p) != COST_OK) nUnknown++;
        }
        putchar('\n');
    }
    printf("필요한 소모량이 모름·불가·0이라 후보에서 빠질 조합: %d개\n", nUnknown);
}

// 작업 목록 표
static void printTaskTable(const Instance *in)
{
    int i;
    char b[3][32];
    printf("\n[작업 목록]\n");
    printRule(100);
    printCell("#", 2, 1);
    printCell("id", 4, 0);
    printCell("작업명", 28, 0);
    printCell("과목", 12, 0);
    printCell("유형", 8, 0);
    printCell("단위", 4, 1);
    printCell("가치", 4, 1);
    printCell("마감", 16, 0);
    printCell("남은 시간", 12, 0);
    putchar('\n');
    printRule(100);
    for (i = 0; i < in->nTask; i++) {
        const Task *t = &in->task[i];
        snprintf(b[0], 32, "%d", i + 1);
        snprintf(b[1], 32, "%d", t->units);
        snprintf(b[2], 32, "%g", t->value);
        printCell(b[0], 2, 1);
        printCell(t->id, 4, 0);
        printCell(t->name, 28, 0);
        printCell(t->subject, 12, 0);
        printCell(t->typeCode, 8, 0);
        printCell(b[1], 4, 1);
        printCell(b[2], 4, 1);
        printCell(t->deadline == TIME_NONE ? "없음" : t->deadlineStr, 16, 0);
        {
            char rem[32];
            fmtRemain(t->deadline, rem, sizeof(rem));
            printCell(rem, 12, 0);
        }
        putchar('\n');
    }
    printRule(100);
}

// 버퍼 끝에 이어서 printf
static void appendf(char *buf, size_t size, const char *fmt, ...)
{
    size_t len = strlen(buf);
    va_list ap;
    if (len + 1 >= size) return;
    va_start(ap, fmt);
    vsnprintf(buf + len, size - len, fmt, ap);
    va_end(ap);
}

// 부동소수 오차로 생긴 0 근처 값을 0으로
static double cleanZero(double v)
{
    return fabs(v) < EPS ? 0.0 : v;
}

// 남은 단위가 있고 마감이 지나지 않은 작업 (마감 지남은 여기서 먼저 걸러짐)
static int isActive(const Instance *in, int t)
{
    const Task *tk = &in->task[t];
    if (tk->left <= EPS) return 0;
    if (tk->deadline != TIME_NONE && tk->deadline <= in->now) return 0;
    return 1;
}

// (작업, AI) 후보 제외 이유, mask = 볼 quota 쪽 (기본 모드는 한쪽만)
// 순서: grade 0 → 한도·cost -2(불가) → cost -1(모름) → 잔여 -2/-1/0 → 이미 막힌 쌍
static int candReasonM(const Instance *in, Blocked bl, int t, int a, int mask)
{
    const AI *ai = &in->ai[a];
    const Profile *p = &in->prof[in->task[t].typeIdx][a];
    int st;
    if (p->grade < 1) return R_NO_AI;
    if (ai->sLimit == -2.0 || ai->lLimit == -2.0) return R_NO_AI;
    st = costStateM(ai, p, mask);
    if (st == COST_UNABLE) return R_NO_AI;
    if (st == COST_UNKNOWN) return R_UNKNOWN;
    if (useS(ai, mask)) {
        if (ai->sLeft == -2.0) return R_NO_AI;
        if (ai->sLeft == -1.0) return R_UNKNOWN;
        if (ai->sLeft <= EPS) return R_QUOTA;
    }
    if (useL(ai, mask)) {
        if (ai->lLeft == -2.0) return R_NO_AI;
        if (ai->lLeft == -1.0) return R_UNKNOWN;
        if (ai->lLeft <= EPS) return R_QUOTA;
    }
    if (bl != NULL && bl[t][a]) return R_QUOTA;
    return R_NONE;
}

static double amountOf(const Instance *in, int t, int a, int mask, int integer);

// 현실 모드 후보 판정 (세션·주간 모두). 전체 제외 순서:
// 마감 지남(isActive) → grade 0·cost -2 → cost -1 → 잔여 부족 → 1단위도 못 받음
static int candReason(const Instance *in, Blocked bl, int t, int a)
{
    int r = candReasonM(in, bl, t, a, SIDE_BOTH);
    // floor(min(남은 단위, left/cost)) < 1 이면 "남은 한도 부족"으로 제외
    if (r == R_NONE && amountOf(in, t, a, SIDE_BOTH, 1) < 1.0) return R_QUOTA;
    return r;
}

// ratio = max(short_cost/short_left, long_cost/long_left)
// 한 단위가 잔여 quota의 몇 %를 쓰는지, 두 쪽 중 더 빠듯한 쪽이 기준
static double ratioOfM(const Instance *in, int t, int a, int mask)
{
    const AI *ai = &in->ai[a];
    const Profile *p = &in->prof[in->task[t].typeIdx][a];
    double r = 0.0, x;
    if (useS(ai, mask)) {
        // 세션 쪽 비율
        x = p->sCost / ai->sLeft;
        if (x > r) r = x;
    }
    if (useL(ai, mask)) {
        // 주간 쪽 비율
        x = p->lCost / ai->lLeft;
        if (x > r) r = x;
    }
    return r;
}

// 현실 모드 ratio (세션·주간 모두)
static double ratioOf(const Instance *in, int t, int a)
{
    return ratioOfM(in, t, a, SIDE_BOTH);
}

// efficiency = value / ratio (단위당 가치를 quota 소모 비율로 나눔)
static double effOf(const Instance *in, int t, double ratio)
{
    if (ratio <= EPS) return EFF_INF;
    return in->task[t].value / ratio;
}

// tie-break용 단독 부담: AI a만 처리할 수 있는 다른 작업들의 (남은 단위 × ratio) 합
// 값이 크면 그 AI를 아껴야 하므로 동률일 때 덜 쓰임
static double exclusiveLoad(const Instance *in, Blocked bl, int a, int except)
{
    double sum = 0.0;
    int u, b, n, only;
    for (u = 0; u < in->nTask; u++) {
        if (u == except || !isActive(in, u)) continue;
        n = 0;
        only = -1;
        for (b = 0; b < in->nAi; b++)
            if (candReason(in, bl, u, b) == R_NONE) {
                n++;
                only = b;
            }
        // 후보가 a 하나뿐인 작업만 합산
        if (n == 1 && only == a) sum += in->task[u].left * ratioOf(in, u, a);
    }
    return sum;
}

// 작업 t에 배정할 AI 선택: grade 2(추천) 먼저, 후보가 없을 때만 grade 1(가능)
// 같은 grade 안에서 ratio 최소, tie-break는 exclusiveLoad 작은 쪽 → 그래도 같으면 입력 순서
static int chooseAi(const Instance *in, Blocked bl, int t, double *ratio)
{
    int g, a, best;
    double br = 0.0, bload = -1.0, r, l;
    for (g = 2; g >= 1; g--) {
        best = -1;
        for (a = 0; a < in->nAi; a++) {
            if (in->prof[in->task[t].typeIdx][a].grade != g) continue;
            if (candReason(in, bl, t, a) != R_NONE) continue;
            r = ratioOf(in, t, a);
            // ratio가 더 작으면 교체
            if (best < 0 || r < br - EPS) {
                best = a;
                br = r;
                bload = -1.0;
            } else if (fabs(r - br) <= EPS) {
                // ratio 동률: 단독 부담이 더 작을 때만 교체 (같으면 먼저 나온 AI 유지)
                if (bload < 0) bload = exclusiveLoad(in, bl, best, t);
                l = exclusiveLoad(in, bl, a, t);
                if (l < bload - EPS) {
                    best = a;
                    br = r;
                    bload = l;
                }
            }
        }
        // 이 grade에서 찾으면 아래 grade는 보지 않음
        if (best >= 0) {
            if (ratio != NULL) *ratio = br;
            return best;
        }
    }
    return -1;
}

// 현재 후보 AI들의 가장 이른 reset 시각
static int nextReset(const Instance *in, Blocked bl, int t)
{
    int a, best = TIME_NONE;
    for (a = 0; a < in->nAi; a++) {
        const AI *ai = &in->ai[a];
        if (candReason(in, bl, t, a) != R_NONE) continue;
        if (ai->sLimit != -1.0 && ai->sReset != TIME_NONE && (best == TIME_NONE || ai->sReset < best)) best = ai->sReset;
        if (ai->lLimit != -1.0 && ai->lReset != TIME_NONE && (best == TIME_NONE || ai->lReset < best)) best = ai->lReset;
    }
    return best;
}

// urgent = deadline < 후보 AI의 가장 이른 reset (quota가 다시 차기 전에 마감)
static int isUrgent(const Instance *in, Blocked bl, int t)
{
    int r = nextReset(in, bl, t);
    // 마감이나 reset을 모르면 urgent 아님
    if (in->task[t].deadline == TIME_NONE || r == TIME_NONE) return 0;
    return in->task[t].deadline < r;
}

// 배분 가능 단위 = min(남은 단위, 잔여/cost), integer면 floor
static double amountOf(const Instance *in, int t, int a, int mask, int integer)
{
    const AI *ai = &in->ai[a];
    const Profile *p = &in->prof[in->task[t].typeIdx][a];
    double m = in->task[t].left, q;
    if (useS(ai, mask)) {
        q = ai->sLeft / p->sCost;
        if (q < m) m = q;
    }
    if (useL(ai, mask)) {
        q = ai->lLeft / p->lCost;
        if (q < m) m = q;
    }
    if (integer) m = floor(m + EPS);
    return m < EPS ? 0.0 : m;
}

// 현실 모드 배분량 = floor(min(남은 단위, left/cost)), 세션·주간 모두 적용
static int amountReal(const Instance *in, int t, int a)
{
    return (int)amountOf(in, t, a, SIDE_BOTH, 1);
}

// 미배분 이유: 마감 지남 → 가능한 AI 없음 → cost 모름 → 한도 부족
static int finalReason(const Instance *in, int t)
{
    const Task *tk = &in->task[t];
    int a, r, graded = 0, known = 0;
    if (tk->deadline != TIME_NONE && tk->deadline <= in->now) return R_PAST;
    for (a = 0; a < in->nAi; a++) {
        r = candReason(in, NULL, t, a);
        if (r == R_NO_AI) continue;
        graded = 1;
        if (r != R_UNKNOWN) known = 1;
    }
    if (!graded) return R_NO_AI;
    if (!known) return R_UNKNOWN;
    return R_QUOTA;
}

// 미배분 이유 문구
static const char *reasonText(int r)
{
    switch (r) {
    case R_NO_AI: return "가능한 AI 없음";
    case R_QUOTA: return "한도 부족";
    case R_UNKNOWN: return "소모량 알 수 없음";
    case R_PAST: return "마감 지남";
    default: return "";
    }
}

// 후보 제외 이유 문구
static const char *candText(int r)
{
    switch (r) {
    case R_NO_AI: return "등급 0 또는 처리 불가";
    case R_QUOTA: return "남은 한도 부족";
    case R_UNKNOWN: return "소모량 모름";
    default: return "";
    }
}

// efficiency 표시 (무한대는 "무한")
static void fmtEff(double e, char *buf, size_t n)
{
    if (e >= EFF_INF) copyStr(buf, n, "무한");
    else snprintf(buf, n, "%.2f", e);
}

// "cost/잔여=비율" 표시
static void fmtSide(double limit, double cost, double left, char *buf, size_t n)
{
    if (limit == -1.0) copyStr(buf, n, "-");
    else snprintf(buf, n, "%g/%g=%.4f", cost, left, cost / left);
}

// 한 번의 선택 과정을 글로 기록: 작업 비교 → AI 후보 비교 → 배분량
static void explainStep(const Instance *in, Blocked bl, int bt, int ba, int k, char *buf, size_t size)
{
    int t, a, nUrg = 0, g, nTie = 0;
    double br = 0.0;
    char e[32], s[48], l[48];
    const Task *tk = &in->task[bt];
    const AI *ai = &in->ai[ba];
    const Profile *p = &in->prof[tk->typeIdx][ba];
    appendf(buf, size, "\n[선택 %d] (이 시점 기준) 남은 작업 비교 (마감 임박 우선, 그 안에서 효율 높은 순)\n", k);
    for (t = 0; t < in->nTask; t++) {
        double r;
        int c;
        if (!isActive(in, t)) continue;
        c = chooseAi(in, bl, t, &r);
        if (c < 0) {
            appendf(buf, size, "   %-4s 후보 AI 없음\n", in->task[t].id);
            continue;
        }
        if (isUrgent(in, bl, t)) nUrg++;
        fmtEff(effOf(in, t, r), e, sizeof(e));
        appendf(buf, size, "   %-4s 마감임박=%s  AI=%-15s 소모비율=%.4f  효율=%g/%.4f=%s%s\n", in->task[t].id,
                isUrgent(in, bl, t) ? "예    " : "아니오", in->ai[c].id, r, in->task[t].value, r, e, t == bt ? "  <- 선택" : "");
    }
    fmtEff(effOf(in, bt, ratioOf(in, bt, ba)), e, sizeof(e));
    if (isUrgent(in, bl, bt))
        appendf(buf, size, " -> %s(%s) 선택: 마감 임박 작업 %d개 중 효율 최고 (%s)\n", tk->id, tk->name, nUrg, e);
    else
        appendf(buf, size, " -> %s(%s) 선택: 마감 임박 작업이 없어 전체 중 효율 최고 (%s)\n", tk->id, tk->name, e);
    {
        int nr = nextReset(in, bl, bt);
        if (nr != TIME_NONE && tk->deadline != TIME_NONE)
            appendf(buf, size, "    마감까지 %d분, 후보 AI의 가장 이른 재설정까지 %d분\n", tk->deadline, nr);
    }
    appendf(buf, size, "  %s(%s)의 AI 후보 (소모 비율 = max(세션 소모/세션 잔여, 주간 소모/주간 잔여))\n", tk->id, tk->typeCode);
    g = p->grade;
    for (a = 0; a < in->nAi; a++) {
        const Profile *q = &in->prof[tk->typeIdx][a];
        int cr = candReason(in, bl, bt, a);
        if (q->grade < 1) continue;
        if (cr != R_NONE) {
            appendf(buf, size, "   %-15s %s  제외: %s\n", in->ai[a].id, q->grade == 2 ? "추천" : "가능", candText(cr));
            continue;
        }
        fmtSide(in->ai[a].sLimit, q->sCost, in->ai[a].sLeft, s, sizeof(s));
        fmtSide(in->ai[a].lLimit, q->lCost, in->ai[a].lLeft, l, sizeof(l));
        appendf(buf, size, "   %-15s %s  세션 %-18s 주간 %-18s -> 비율 %.4f%s\n", in->ai[a].id, q->grade == 2 ? "추천" : "가능",
                s, l, ratioOf(in, bt, a), a == ba ? "  <- 선택" : "");
    }
    br = ratioOf(in, bt, ba);
    for (a = 0; a < in->nAi; a++)
        if (in->prof[tk->typeIdx][a].grade == g && candReason(in, bl, bt, a) == R_NONE && fabs(ratioOf(in, bt, a) - br) <= EPS) nTie++;
    if (nTie > 1) {
        appendf(buf, size, " -> %s 후보 중 소모 비율 %.4f 동률 %d개, 단독 부담(그 AI만 할 수 있는 남은 작업의 단위 x 비율 합) 비교:\n",
                g == 2 ? "추천" : "가능", br, nTie);
        for (a = 0; a < in->nAi; a++)
            if (in->prof[tk->typeIdx][a].grade == g && candReason(in, bl, bt, a) == R_NONE && fabs(ratioOf(in, bt, a) - br) <= EPS)
                appendf(buf, size, "    %-15s 단독 부담 %.4f%s\n", in->ai[a].id, exclusiveLoad(in, bl, a, bt), a == ba ? "  <- 선택" : "");
    } else {
        appendf(buf, size, " -> %s 선택: %s 후보 중 소모 비율 최소 (%.4f)%s\n", ai->id, g == 2 ? "추천" : "가능", br,
                g == 1 ? " (사용 가능한 추천 후보가 없어 가능 후보에서 선택)" : "");
    }
    appendf(buf, size, "  배분량 = min(남은 %g", tk->left);
    if (ai->sLimit != -1.0) appendf(buf, size, ", 세션 %g/%g=%.2f", ai->sLeft, p->sCost, ai->sLeft / p->sCost);
    if (ai->lLimit != -1.0) appendf(buf, size, ", 주간 %g/%g=%.2f", ai->lLeft, p->lCost, ai->lLeft / p->lCost);
    appendf(buf, size, ") 내림 = %d단위\n", amountReal(in, bt, ba));
}

// 현실 모드 greedy: 매 선택마다 남은 모든 작업의 AI·ratio·efficiency를 다시 계산해 하나 고름
// useUrgent = 0이면 urgent 우선을 끈 비교용 greedy
static void runRealEx(Instance *in, Result *res, int nExplain, int useUrgent)
{
    int t, a;
    memset(g_blocked, 0, sizeof(g_blocked));
    res->n = 0;
    res->nBlock = 0;
    res->totalValue = 0.0;
    res->mode = MODE_REAL;
    res->fixedAi = -1;
    g_explain[0] = '\0';
    for (t = 0; t < in->nTask; t++) {
        in->task[t].reason = R_NONE;
        in->task[t].urgent = isActive(in, t) ? isUrgent(in, g_blocked, t) : 0;
    }
    for (;;) {
        int best = -1, bestAi = -1, bu = 0, u, amt;
        double be = 0.0, br = 0.0, r, e;
        for (t = 0; t < in->nTask; t++) {
            if (!isActive(in, t)) continue;
            a = chooseAi(in, g_blocked, t, &r);
            if (a < 0) continue;
            // 지금 잔여 기준으로 urgent 다시 판정
            u = useUrgent ? isUrgent(in, g_blocked, t) : 0;
            e = effOf(in, t, r);
            // urgent 작업 먼저, 그 안에서 efficiency 최대 (동률이면 앞 작업)
            if (best < 0 || u > bu || (u == bu && e > be + EPS)) {
                best = t;
                bestAi = a;
                bu = u;
                be = e;
                br = r;
            }
        }
        if (best < 0) break;
        amt = amountReal(in, best, bestAi);
        // 1단위도 못 받으면 이 (작업, AI)만 막고 다시 고름
        if (amt < 1) {
            g_blocked[best][bestAi] = 1;
            res->blockT[res->nBlock] = best;
            res->blockA[res->nBlock] = bestAi;
            res->nBlock++;
            continue;
        }
        if (res->n < nExplain) explainStep(in, g_blocked, best, bestAi, res->n + 1, g_explain, sizeof(g_explain));
        {
            AI *ai = &in->ai[bestAi];
            const Profile *p = &in->prof[in->task[best].typeIdx][bestAi];
            Assign *as = &res->a[res->n++];
            // 배분한 만큼 세션·주간 잔여 차감
            if (ai->sLimit != -1.0) ai->sLeft = cleanZero(ai->sLeft - amt * p->sCost);
            if (ai->lLimit != -1.0) ai->lLeft = cleanZero(ai->lLeft - amt * p->lCost);
            in->task[best].left = cleanZero(in->task[best].left - amt);
            as->taskIdx = best;
            as->aiIdx = bestAi;
            as->amount = amt;
            as->sAfter = ai->sLeft;
            as->lAfter = ai->lLeft;
            as->ratio = br;
            as->eff = be;
            as->urgent = bu;
            res->totalValue += amt * in->task[best].value;
        }
        if (res->n >= MAX_ASSIGN) break;
    }
    // 끝까지 남은 작업의 미배분 이유 기록
    for (t = 0; t < in->nTask; t++)
        if (in->task[t].left > EPS) in->task[t].reason = finalReason(in, t);
}

// 현실 모드 (urgent 우선 켬)
static void runReal(Instance *in, Result *res, int nExplain)
{
    runRealEx(in, res, nExplain, 1);
}

// 처리 순서 표 (선택 시점의 ratio·efficiency)
static void printOrderTable(const Instance *in, const Result *res)
{
    int i;
    char b[5][128];
    printf("\n[1. 처리 순서]\n");
    printRule(102);
    printCell("순서", 4, 1);
    printCell("작업", 34, 0);
    printCell("마감임박", 8, 0);
    printCell("소모비율", 8, 1);
    printCell("선택시점효율", 12, 1);
    printCell("배정AI", 15, 0);
    printCell("단위", 4, 1);
    putchar('\n');
    printRule(102);
    for (i = 0; i < res->n; i++) {
        const Assign *as = &res->a[i];
        const Task *t = &in->task[as->taskIdx];
        snprintf(b[0], 128, "%d", i + 1);
        snprintf(b[1], 128, "%s %s", t->id, t->name);
        snprintf(b[2], 128, "%.4f", as->ratio);
        fmtEff(as->eff, b[3], 128);
        snprintf(b[4], 128, "%g", as->amount);
        printCell(b[0], 4, 1);
        printCell(b[1], 34, 0);
        printCell(as->urgent ? "예" : "아니오", 8, 0);
        printCell(b[2], 8, 1);
        printCell(b[3], 12, 1);
        printCell(in->ai[as->aiIdx].id, 15, 0);
        printCell(b[4], 4, 1);
        putchar('\n');
    }
    printRule(102);
    printf("  매 선택마다 잔여량을 반영해 효율을 다시 계산하므로 전체 순서는 내림차순이 아닐 수 있음\n");
    for (i = 0; i < res->nBlock; i++)
        printf("  * %s: %s의 남은 한도로는 1단위도 배분할 수 없어 이 작업의 후보에서 제외\n", in->task[res->blockT[i]].id,
               in->ai[res->blockA[i]].id);
}

// 배분 결과 표
static void printAssignTable(const Instance *in, const Result *res)
{
    int i;
    char b[3][32];
    printf("\n[2. 배분 결과] 총가치 = %g\n", res->totalValue);
    printRule(90);
    printCell("작업", 34, 0);
    printCell("배정AI", 15, 0);
    printCell("배분단위", 8, 1);
    printCell("배분후세션잔여", 14, 1);
    printCell("배분후주간잔여", 14, 1);
    putchar('\n');
    printRule(90);
    for (i = 0; i < res->n; i++) {
        const Assign *as = &res->a[i];
        const Task *t = &in->task[as->taskIdx];
        const AI *ai = &in->ai[as->aiIdx];
        char nm[128];
        snprintf(nm, sizeof(nm), "%s %s", t->id, t->name);
        snprintf(b[0], 32, "%g", as->amount);
        fmtLeft(ai->sLimit, as->sAfter, b[1], 32);
        fmtLeft(ai->lLimit, as->lAfter, b[2], 32);
        printCell(nm, 34, 0);
        printCell(ai->id, 15, 0);
        printCell(b[0], 8, 1);
        printCell(b[1], 14, 1);
        printCell(b[2], 14, 1);
        putchar('\n');
    }
    printRule(90);
}

// 미배분 작업 표
static void printUnassignedTable(const Instance *in)
{
    int t, n = 0;
    char b[32], nm[128];
    printf("\n[3. 처리하지 못한 작업]\n");
    printRule(66);
    printCell("작업", 34, 0);
    printCell("남은단위", 8, 1);
    printCell("이유", 20, 0);
    putchar('\n');
    printRule(66);
    for (t = 0; t < in->nTask; t++) {
        const Task *tk = &in->task[t];
        if (tk->left <= EPS) continue;
        snprintf(nm, sizeof(nm), "%s %s", tk->id, tk->name);
        snprintf(b, sizeof(b), "%g/%d", tk->left, tk->units);
        printCell(nm, 34, 0);
        printCell(b, 8, 1);
        printCell(reasonText(tk->reason), 20, 0);
        putchar('\n');
        n++;
    }
    if (n == 0) printf("  (없음)\n");
    printRule(66);
}

// AI별 배분 전/후 잔여 표
static void printQuotaTable(const Instance *in)
{
    int i;
    char b[4][32];
    printf("\n[4. AI별 배분 전/후 잔여]\n");
    printRule(84);
    printCell("ai_id", 15, 0);
    printCell("배분전세션잔여", 14, 1);
    printCell("배분후세션잔여", 14, 1);
    printCell("배분전주간잔여", 14, 1);
    printCell("배분후주간잔여", 14, 1);
    printCell("사용", 4, 0);
    putchar('\n');
    printRule(84);
    for (i = 0; i < in->nAi; i++) {
        const AI *a = &in->ai[i];
        int used = (a->sLimit != -1.0 && a->sLeft != a->sLeft0) || (a->lLimit != -1.0 && a->lLeft != a->lLeft0);
        fmtLeft(a->sLimit, a->sLeft0, b[0], 32);
        fmtLeft(a->sLimit, a->sLeft, b[1], 32);
        fmtLeft(a->lLimit, a->lLeft0, b[2], 32);
        fmtLeft(a->lLimit, a->lLeft, b[3], 32);
        printCell(a->id, 15, 0);
        printCell(b[0], 14, 1);
        printCell(b[1], 14, 1);
        printCell(b[2], 14, 1);
        printCell(b[3], 14, 1);
        printCell(used ? "O" : "", 4, 0);
        putchar('\n');
    }
    printRule(84);
}

// 메뉴 4: 입력 복사본으로 현실 모드 실행 후 결과 표 출력
static void menuReal(void)
{
    if (!g_loaded) {
        printf("먼저 1번으로 데이터를 불러오세요.\n");
        return;
    }
    if (g_data.nTask == 0) {
        printf("작업이 없습니다. 먼저 3번에서 작업을 입력하세요.\n");
        return;
    }
    g_work = g_data;
    runReal(&g_work, &g_result, 2);
    g_assigned = 1;
    printf("\n===== 현실 모드 배분 (기준 시각 %s, 현재 한도만 사용) =====\n", g_nowStr);
    if (!g_quotaSet) printf("(잔여량을 입력하지 않아 모든 AI를 최대치로 계산합니다)\n");
    printOrderTable(&g_work, &g_result);
    printAssignTable(&g_work, &g_result);
    printUnassignedTable(&g_work);
    printQuotaTable(&g_work);
    printf("\n[5. 처음 두 번의 선택 설명]");
    if (g_explain[0] == '\0') printf("\n  배정된 작업이 없습니다.\n");
    else printf("%s", g_explain);
}

// 기본 모드 계산 과정 (efficiency 정렬 순서, 단계별 배분량·남은 자원)
typedef struct {
    int ai;
    int side;
    double total;
    double used;
    int n;
    int order[MAX_TASK];
    double cost[MAX_TASK];
    double eff[MAX_TASK];
    double amt[MAX_TASK];
    double gain[MAX_TASK];
    double resAfter[MAX_TASK];
} BasicView;

static BasicView g_basic;
static Instance g_exIn;
static Result g_exRes;
static BasicView g_exView;

// 기본 모드 자원: 주간 한도가 있으면 주간, 없으면 세션
static int sideOf(const AI *a)
{
    if (a->lLimit != -1.0) return SIDE_L;
    if (a->sLimit != -1.0) return SIDE_S;
    return SIDE_NONE;
}

// 해당 쪽 잔여
static double sideLeft(const AI *a, int side)
{
    if (side == SIDE_L) return a->lLeft;
    if (side == SIDE_S) return a->sLeft;
    return -1.0;
}

// 해당 쪽 단위당 cost
static double sideCost(const Profile *p, int side)
{
    if (side == SIDE_L) return p->lCost;
    if (side == SIDE_S) return p->sCost;
    return 0.0;
}

// 자원 이름
static const char *sideName(int side)
{
    if (side == SIDE_L) return "주간 잔여";
    if (side == SIDE_S) return "세션 잔여";
    return "한도 없음";
}

// 기본 모드 = fractional knapsack (AI 하나, 자원 하나)
// efficiency(value/cost) 내림차순 정렬 후 앞에서부터 통째로, 자원이 모자라는 마지막 하나만 소수 배분
static void runBasic(Instance *in, int a, Result *res, BasicView *v)
{
    AI *ai = &in->ai[a];
    int side = sideOf(ai), t, i, j, r;
    memset(v, 0, sizeof(*v));
    v->ai = a;
    v->side = side;
    v->total = sideLeft(ai, side);
    res->n = 0;
    res->nBlock = 0;
    res->totalValue = 0.0;
    res->mode = MODE_BASIC;
    res->fixedAi = a;
    for (t = 0; t < in->nTask; t++) {
        Task *tk = &in->task[t];
        tk->left = tk->units;
        tk->reason = R_NONE;
        tk->urgent = 0;
        if (!isActive(in, t)) {
            tk->reason = R_PAST;
            continue;
        }
        r = candReasonM(in, NULL, t, a, side);
        if (r != R_NONE) {
            tk->reason = r;
            continue;
        }
        v->order[v->n] = t;
        v->cost[v->n] = sideCost(&in->prof[tk->typeIdx][a], side);
        v->eff[v->n] = v->cost[v->n] > EPS ? tk->value / v->cost[v->n] : EFF_INF;
        v->n++;
    }
    // efficiency 내림차순 insertion sort (동률은 입력 순서 유지)
    for (i = 1; i < v->n; i++) {
        int ko = v->order[i];
        double kc = v->cost[i], ke = v->eff[i];
        for (j = i - 1; j >= 0 && v->eff[j] < ke - EPS; j--) {
            v->order[j + 1] = v->order[j];
            v->cost[j + 1] = v->cost[j];
            v->eff[j + 1] = v->eff[j];
        }
        v->order[j + 1] = ko;
        v->cost[j + 1] = kc;
        v->eff[j + 1] = ke;
    }
    for (i = 0; i < v->n; i++) {
        Task *tk;
        double amt;
        t = v->order[i];
        tk = &in->task[t];
        // min(남은 단위, 남은 자원/cost), 내림 없음 → 마지막 작업은 소수 단위
        amt = amountOf(in, t, a, side, 0);
        if (amt > EPS) {
            Assign *as = &res->a[res->n++];
            if (side == SIDE_L) ai->lLeft = cleanZero(ai->lLeft - amt * v->cost[i]);
            if (side == SIDE_S) ai->sLeft = cleanZero(ai->sLeft - amt * v->cost[i]);
            tk->left = cleanZero(tk->left - amt);
            as->taskIdx = t;
            as->aiIdx = a;
            as->amount = amt;
            as->sAfter = ai->sLeft;
            as->lAfter = ai->lLeft;
            as->ratio = v->cost[i];
            as->eff = v->eff[i];
            as->urgent = 0;
            res->totalValue += amt * tk->value;
        }
        v->amt[i] = amt;
        v->gain[i] = amt * tk->value;
        v->resAfter[i] = sideLeft(ai, side);
        if (tk->left > EPS) tk->reason = R_QUOTA;
    }
    v->used = side == SIDE_NONE ? 0.0 : v->total - sideLeft(ai, side);
}

// 남은 자원 표시 (한도 없으면 무한)
static void fmtRes(int side, double v, char *buf, size_t n)
{
    if (side == SIDE_NONE) copyStr(buf, n, "무한");
    else snprintf(buf, n, "%.2f", v);
}

// 기본 모드 결과 표
static void printBasic(const Instance *in, const Result *res, const BasicView *v)
{
    int i, t, nEx = 0;
    char b[5][128];
    const AI *ai = &in->ai[v->ai];
    printf("\n[1. 대상 작업] 효율 = 단위당 가치 / 단위당 소모, 높은 순\n");
    printRule(80);
    printCell("순위", 4, 1);
    printCell("작업", 34, 0);
    printCell("단위", 4, 1);
    printCell("단위당가치", 10, 1);
    printCell("단위당소모", 10, 1);
    printCell("효율", 10, 1);
    putchar('\n');
    printRule(80);
    for (i = 0; i < v->n; i++) {
        const Task *tk = &in->task[v->order[i]];
        snprintf(b[0], 128, "%d", i + 1);
        snprintf(b[1], 128, "%s %s", tk->id, tk->name);
        snprintf(b[2], 128, "%d", tk->units);
        snprintf(b[3], 128, "%g", tk->value);
        snprintf(b[4], 128, "%g", v->cost[i]);
        printCell(b[0], 4, 1);
        printCell(b[1], 34, 0);
        printCell(b[2], 4, 1);
        printCell(b[3], 10, 1);
        printCell(b[4], 10, 1);
        fmtEff(v->eff[i], b[0], 128);
        printCell(b[0], 10, 1);
        putchar('\n');
    }
    if (v->n == 0) printf("  (대상 작업 없음)\n");
    printRule(80);
    printf("\n[2. 배분 결과] 앞에서부터 통째로 넣고, 마지막은 남은 자원만큼 소수 단위로\n");
    printRule(80);
    printCell("작업", 34, 0);
    printCell("배분단위", 10, 1);
    printCell("얻은가치", 10, 1);
    printCell("남은자원", 10, 1);
    printCell("비고", 10, 0);
    putchar('\n');
    printRule(80);
    for (i = 0; i < v->n; i++) {
        const Task *tk = &in->task[v->order[i]];
        snprintf(b[0], 128, "%s %s", tk->id, tk->name);
        snprintf(b[1], 128, "%.2f", v->amt[i]);
        snprintf(b[2], 128, "%.2f", v->gain[i]);
        fmtRes(v->side, v->resAfter[i], b[3], 128);
        printCell(b[0], 34, 0);
        printCell(b[1], 10, 1);
        printCell(b[2], 10, 1);
        printCell(b[3], 10, 1);
        printCell(v->amt[i] <= EPS ? "자원 없음" : v->amt[i] < tk->units - EPS ? "일부 배분" : "전부", 10, 0);
        putchar('\n');
    }
    printRule(80);
    printf("\n[3. 합계] AI %s, 자원 = %s\n", ai->id, sideName(v->side));
    printf("  총가치 = %.2f\n", res->totalValue);
    if (v->side == SIDE_NONE) printf("  사용 자원: 한도 없음 (모든 대상 작업을 전부 배분)\n");
    else printf("  사용 자원 = %.2f / %.2f (%.1f%%)\n", v->used, v->total, v->total > EPS ? v->used * 100.0 / v->total : 0.0);
    printf("\n[4. 대상에서 빠진 작업]\n");
    printRule(64);
    printCell("작업", 34, 0);
    printCell("이유", 26, 0);
    putchar('\n');
    printRule(64);
    for (t = 0; t < in->nTask; t++) {
        int inTarget = 0;
        for (i = 0; i < v->n; i++)
            if (v->order[i] == t) inTarget = 1;
        if (inTarget) continue;
        snprintf(b[0], 128, "%s %s", in->task[t].id, in->task[t].name);
        printCell(b[0], 34, 0);
        if (in->task[t].reason == R_NO_AI)
            printCell(in->prof[in->task[t].typeIdx][v->ai].grade < 1 ? "이 AI로 처리 불가 (등급 0)" : "이 AI로 처리 불가 (소모량 -2)", 26, 0);
        else
            printCell(reasonText(in->task[t].reason), 26, 0);
        putchar('\n');
        nEx++;
    }
    if (nEx == 0) printf("  (없음)\n");
    printRule(64);
}

// 손 계산 확인용 고정 예제: 자원 10, 작업 A·B·C
static void buildKnapsackExample(Instance *in)
{
    static const char *ids[3] = { "A", "B", "C" };
    static const int units[3] = { 3, 4, 2 };
    static const double value[3] = { 6, 4, 3 };
    static const double cost[3] = { 2, 2, 3 };
    int i, j;
    memset(in, 0, sizeof(*in));
    for (i = 0; i < MAX_TYPE; i++)
        for (j = 0; j < MAX_AI; j++) {
            in->prof[i][j].grade = -1;
            in->prof[i][j].sCost = -2.0;
            in->prof[i][j].lCost = -2.0;
        }
    copyStr(in->ai[0].id, sizeof(in->ai[0].id), "example_ai");
    copyStr(in->ai[0].service, sizeof(in->ai[0].service), "예제");
    in->ai[0].sLimit = -1.0;
    in->ai[0].sLeft = -1.0;
    in->ai[0].lLimit = 10.0;
    in->ai[0].lLeft = 10.0;
    in->ai[0].sReset = TIME_NONE;
    in->ai[0].lReset = TIME_NONE;
    in->ai[0].sLeft0 = -1.0;
    in->ai[0].lLeft0 = 10.0;
    in->nAi = 1;
    for (i = 0; i < 3; i++) {
        TaskType *ty = &in->type[i];
        Task *tk = &in->task[i];
        ty->id = i + 1;
        snprintf(ty->code, sizeof(ty->code), "ex_%s", ids[i]);
        in->prof[i][0].grade = 2;
        in->prof[i][0].sCost = -1.0;
        in->prof[i][0].lCost = cost[i];
        copyStr(tk->id, sizeof(tk->id), ids[i]);
        snprintf(tk->name, sizeof(tk->name), "예제 작업 %s", ids[i]);
        copyStr(tk->typeCode, sizeof(tk->typeCode), ty->code);
        tk->typeIdx = i;
        tk->units = units[i];
        tk->value = value[i];
        tk->deadline = TIME_NONE;
        tk->left = units[i];
    }
    in->nType = 3;
    in->nTask = 3;
    in->now = 0;
}

// 손 계산 비교 표 한 줄
static void printCompareRow(const char *step, const char *hand, const char *prog, int ok)
{
    printCell(step, 8, 0);
    printCell(hand, 56, 0);
    printCell(prog, 34, 0);
    printCell(ok < 0 ? "일치" : ok ? "O" : "X", 4, 0);
    putchar('\n');
}

// 예제를 기본 모드로 풀고 손 계산 값과 단계별 비교
static void runExample(void)
{
    static const char *expId[3] = { "A", "B", "C" };
    static const double expEff[3] = { 3.0, 2.0, 1.0 };
    static const double expAmt[3] = { 3.0, 2.0, 0.0 };
    static const double expGain[3] = { 18.0, 8.0, 0.0 };
    static const double expRes[3] = { 4.0, 0.0, 0.0 };
    static const char *handStep[3] = {
        "A: 3단위 통째로, 소모 3x2=6, 가치 3x6=18, 남은 10-6=4",
        "B: 필요 4x2=8 > 남은 4 -> 4/2=2단위, 가치 2x4=8, 남은 0",
        "C: 남은 자원 0 -> 0단위, 가치 0"
    };
    const Instance *in = &g_exIn;
    const BasicView *v = &g_exView;
    char prog[128], stepName[16];
    int i, okAll = 1, ok;
    buildKnapsackExample(&g_exIn);
    printf("\n===== 기본 모드 예제 (분할 배낭, 고정 입력) =====\n");
    printf("자원 10, A(단위 3, 가치 6, 소모 2), B(단위 4, 가치 4, 소모 2), C(단위 2, 가치 3, 소모 3)\n");
    runBasic(&g_exIn, 0, &g_exRes, &g_exView);
    printBasic(&g_exIn, &g_exRes, &g_exView);
    printf("\n[손 계산 vs 프로그램]\n");
    printRule(106);
    printCompareRow("단계", "손 계산", "프로그램", -1);
    printRule(106);
    ok = v->n == 3;
    for (i = 0; ok && i < 3; i++)
        if (fabs(v->eff[i] - expEff[i]) > 1e-6 || strcmp(in->task[v->order[i]].id, expId[i]) != 0) ok = 0;
    if (v->n == 3)
        snprintf(prog, sizeof(prog), "%s %.2f, %s %.2f, %s %.2f", in->task[v->order[0]].id, v->eff[0], in->task[v->order[1]].id, v->eff[1],
                 in->task[v->order[2]].id, v->eff[2]);
    else
        snprintf(prog, sizeof(prog), "대상 작업 %d개", v->n);
    printCompareRow("효율", "A 6/2=3, B 4/2=2, C 3/3=1", prog, ok);
    okAll &= ok;
    if (v->n == 3)
        snprintf(prog, sizeof(prog), "%s > %s > %s", in->task[v->order[0]].id, in->task[v->order[1]].id, in->task[v->order[2]].id);
    printCompareRow("정렬", "A > B > C", prog, ok);
    for (i = 0; i < 3 && i < v->n; i++) {
        ok = strcmp(in->task[v->order[i]].id, expId[i]) == 0 && fabs(v->amt[i] - expAmt[i]) < 1e-6 &&
             fabs(v->gain[i] - expGain[i]) < 1e-6 && fabs(v->resAfter[i] - expRes[i]) < 1e-6;
        snprintf(stepName, sizeof(stepName), "%d단계", i + 1);
        snprintf(prog, sizeof(prog), "%s: %.2f단위, 가치 %.2f, 남은 %.2f", in->task[v->order[i]].id, v->amt[i], v->gain[i], v->resAfter[i]);
        printCompareRow(stepName, handStep[i], prog, ok);
        okAll &= ok;
    }
    ok = fabs(g_exRes.totalValue - 26.0) < 1e-6 && fabs(v->used - 10.0) < 1e-6;
    snprintf(prog, sizeof(prog), "%.2f, 사용 %.2f/%.2f", g_exRes.totalValue, v->used, v->total);
    printCompareRow("총가치", "18 + 8 + 0 = 26, 사용 10/10", prog, ok);
    okAll &= ok;
    printRule(106);
    printf("결과: %s\n", okAll ? "손 계산과 프로그램 출력이 모두 일치합니다." : "일치하지 않는 단계가 있습니다.");
}

// 한 줄 입력 (앞뒤 공백 제거), EOF면 0
static int readInput(const char *prompt, char *buf, int size)
{
    int rc;
    printf("%s", prompt);
    fflush(stdout);
    rc = readLine(stdin, buf, size);
    if (rc == 0) return 0;
    copyStr(buf, (size_t)size, trim(skipBom(buf)));
    return 1;
}

// 기준 시각 입력, 이후 모든 시각은 이 시각부터의 분
static int inputNow(void)
{
    char buf[64];
    long long abs;
    for (;;) {
        if (!readInput("현재 시각을 입력하세요 (예: 2026-12-01 14:00, Enter = " DEFAULT_NOW "): ", buf, sizeof(buf))) return 0;
        if (buf[0] == '\0') copyStr(buf, sizeof(buf), DEFAULT_NOW);
        if (parseAbsTime(buf, &abs)) {
            g_baseAbs = abs;
            copyStr(g_nowStr, sizeof(g_nowStr), buf);
            printf("기준 시각: %s (이후 모든 시각은 이 시각부터의 분으로 계산합니다)\n", g_nowStr);
            return 1;
        }
        printf("형식이 올바르지 않습니다. YYYY-MM-DD HH:MM 형식으로 입력하세요.\n");
    }
}

// 메뉴 1: 데이터 불러오기
static void menuLoad(void)
{
    char buf[PATH_LEN];
    if (!readInput("불러올 폴더 (Enter = " DEFAULT_DIR "): ", buf, sizeof(buf))) return;
    if (buf[0] == '\0') copyStr(buf, sizeof(buf), DEFAULT_DIR);
    if (loadAll(buf)) {
        copyStr(g_dataDir, sizeof(g_dataDir), buf);
        printAiTable(&g_data);
        printTypeTable(&g_data);
        printProfileTable(&g_data);
    }
}

#define VERIFY_SEED 20261201
#define MAX_PAIR (MAX_TASK * MAX_AI)

// brute force 상태: 후보 (작업, AI) 쌍 목록과 쌍별 배분량, 최고값
static const Instance *g_bfIn;
static int g_bfN;
static int g_bfT[MAX_PAIR], g_bfA[MAX_PAIR];
static int g_bfX[MAX_PAIR], g_bfBestX[MAX_PAIR];
static int g_bfRem[MAX_TASK], g_bfLast[MAX_TASK];
static double g_bfS[MAX_AI], g_bfL[MAX_AI];
static double g_bfBest;
static long long g_bfNodes;
static int g_bfAbort;
static clock_t g_bfLimit;

static Instance g_vIn, g_vRun, g_vRed, g_vFail, g_vP2;
static Result g_vRes, g_vRes2;
static BasicView g_vView;
static double g_minRate, g_avgIgn, g_minIgn;
static int g_n100, g_nOver, g_basicViol, g_failNo;
static int g_n100Ign, g_nOverIgn, g_causeDl, g_causeInt, g_causeEtc;
static int g_tieOk[2], g_counterOk;
static int g_randDone, g_tieDone, g_counterDone;
static double g_cntReal[3], g_cntIgn[3];
static int g_cntMissReal, g_cntMissIgn;

static unsigned int g_rng = 1;

// 난수 seed 설정 (0이면 xorshift가 멈추므로 1로)
static void rngSeed(unsigned int seed)
{
    g_rng = seed ? seed : 1u;
}

// xorshift32: rand()는 MSVC와 Emscripten에서 수열이 달라 직접 만든 난수, 같은 seed면 콘솔·웹이 같은 수열
static unsigned int rngNext(void)
{
    unsigned int x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

// [lo, hi] 정수 난수
static int rnd(int lo, int hi)
{
    return lo + (int)(rngNext() % (unsigned int)(hi - lo + 1));
}

// 모든 조합을 profile 없음(grade -1, cost -2)으로
static void initProfiles(Instance *in)
{
    int i, j;
    for (i = 0; i < MAX_TYPE; i++)
        for (j = 0; j < MAX_AI; j++) {
            in->prof[i][j].grade = -1;
            in->prof[i][j].sCost = -2.0;
            in->prof[i][j].lCost = -2.0;
        }
}

// 테스트 입력용 AI 설정
static void setAi(AI *a, const char *id, double sLimit, double sLeft, int sReset, double lLimit, double lLeft, int lReset)
{
    memset(a, 0, sizeof(*a));
    copyStr(a->id, sizeof(a->id), id);
    a->sLimit = sLimit;
    a->sLeft = sLimit == -1.0 ? -1.0 : sLeft;
    a->sReset = sLimit == -1.0 ? TIME_NONE : sReset;
    a->lLimit = lLimit;
    a->lLeft = lLimit == -1.0 ? -1.0 : lLeft;
    a->lReset = lLimit == -1.0 ? TIME_NONE : lReset;
    a->sLeft0 = a->sLeft;
    a->lLeft0 = a->lLeft;
}

// 테스트 입력용 작업 설정
static void setTask(Instance *in, int t, const char *id, const char *name, int typeIdx, int units, double value, int deadline)
{
    Task *tk = &in->task[t];
    memset(tk, 0, sizeof(*tk));
    copyStr(tk->id, sizeof(tk->id), id);
    copyStr(tk->name, sizeof(tk->name), name);
    copyStr(tk->typeCode, sizeof(tk->typeCode), in->type[typeIdx].code);
    tk->typeIdx = typeIdx;
    tk->units = units;
    tk->value = value;
    tk->deadline = deadline;
    tk->left = units;
}

// 테스트 입력용 profile 설정
static void setProf(Instance *in, int ty, int a, int grade, double sCost, double lCost)
{
    in->prof[ty][a].grade = grade;
    in->prof[ty][a].sCost = sCost;
    in->prof[ty][a].lCost = lCost;
}

// 무작위 입력: AI 2~3개, 작업 4~6개, 단위 1~3, 일부 cost 모름·마감 지남 포함
// rnd 호출 순서를 고정해 콘솔·웹에서 같은 입력을 만듦
static void genRandom(Instance *in)
{
    int a, t;
    char id[16];
    memset(in, 0, sizeof(*in));
    initProfiles(in);
    in->nAi = rnd(2, 3);
    in->nTask = rnd(4, 6);
    in->nType = in->nTask;
    for (a = 0; a < in->nAi; a++) {
        double sL = -1.0, sLeft = -1.0, lL = -1.0, lLeft = -1.0;
        int sR = TIME_NONE, lR = TIME_NONE;
        if (rnd(1, 4) != 1) {
            sL = rnd(6, 15);
            sLeft = rnd(1, 10) == 1 ? 0 : rnd(1, (int)sL);
            if (rnd(1, 15) == 1) sLeft = -1.0;
            sR = rnd(1, 5) == 1 ? TIME_NONE : rnd(60, 600);
        }
        if (rnd(1, 3) != 1) {
            lL = rnd(10, 30);
            lLeft = rnd(3, (int)lL);
            lR = rnd(1440, 10080);
        }
        snprintf(id, sizeof(id), "ai%d", a + 1);
        setAi(&in->ai[a], id, sL, sLeft, sR, lL, lLeft, lR);
        if (sL != -1.0 && sLeft == -1.0) in->ai[a].sLeft = in->ai[a].sLeft0 = -1.0;
    }
    for (t = 0; t < in->nTask; t++) {
        int units, value, deadline;
        in->type[t].id = t + 1;
        snprintf(in->type[t].code, sizeof(in->type[t].code), "ty%d", t + 1);
        for (a = 0; a < in->nAi; a++) {
            int g = rnd(0, 2);
            double sc, lc;
            if (g == 0) setProf(in, t, a, 0, -2.0, -2.0);
            else {
                // 인자 안에서 rnd를 여러 번 부르면 컴파일러마다 순서가 달라 변수로 순서를 고정
                sc = rnd(1, 10) == 1 ? -1.0 : rnd(1, 5);
                lc = rnd(1, 10) == 1 ? -1.0 : rnd(1, 8);
                setProf(in, t, a, g, sc, lc);
            }
        }
        snprintf(id, sizeof(id), "T%d", t + 1);
        units = rnd(1, 3);
        value = rnd(1, 5);
        deadline = rnd(1, 10) == 1 ? -rnd(1, 300) : rnd(30, 3000);
        setTask(in, t, id, id, t, units, value, deadline);
    }
    in->now = 0;
}

// 가지치기 상한: k번째 쌍 이후에도 배정될 수 있는 작업의 (남은 단위 × value) 합
static double bfBound(int k)
{
    double s = 0.0;
    int t;
    for (t = 0; t < g_bfIn->nTask; t++)
        if (g_bfLast[t] >= k) s += g_bfRem[t] * g_bfIn->task[t].value;
    return s;
}

// brute force DFS: k번째 (작업, AI) 쌍에 0~최대 단위를 모두 시도해 정수 최적값을 찾음
static void bfDfs(int k, double cur)
{
    int t, a, x, mx;
    const AI *ai;
    const Profile *p;
    double q;
    g_bfNodes++;
    // 시간 초과 중단: 실행 시간 측정 중 g_bfLimit을 넘으면 g_bfAbort를 켜고 탐색 종료 (0이면 제한 없음)
    if (g_bfAbort) return;
    if (g_bfLimit != 0 && (g_bfNodes & 4095) == 0 && clock() > g_bfLimit) {
        g_bfAbort = 1;
        return;
    }
    if (k == g_bfN) {
        if (cur > g_bfBest + EPS) {
            g_bfBest = cur;
            memcpy(g_bfBestX, g_bfX, sizeof(int) * (size_t)g_bfN);
        }
        return;
    }
    // 가지치기: 지금 값 + 남은 상한이 현재 최고값 이하면 더 볼 필요 없음
    if (cur + bfBound(k) <= g_bfBest + EPS) return;
    t = g_bfT[k];
    a = g_bfA[k];
    ai = &g_bfIn->ai[a];
    p = &g_bfIn->prof[g_bfIn->task[t].typeIdx][a];
    // 이 쌍의 최대 단위 = floor(min(남은 단위, 잔여/cost))
    mx = g_bfRem[t];
    if (ai->sLimit != -1.0) {
        q = floor(g_bfS[a] / p->sCost + EPS);
        if (q < mx) mx = (int)q;
    }
    if (ai->lLimit != -1.0) {
        q = floor(g_bfL[a] / p->lCost + EPS);
        if (q < mx) mx = (int)q;
    }
    // 큰 배분부터 시도해 좋은 해를 빨리 찾음 (가지치기 효과)
    for (x = mx; x >= 0; x--) {
        g_bfRem[t] -= x;
        if (ai->sLimit != -1.0) g_bfS[a] -= x * p->sCost;
        if (ai->lLimit != -1.0) g_bfL[a] -= x * p->lCost;
        g_bfX[k] = x;
        bfDfs(k + 1, cur + x * g_bfIn->task[t].value);
        g_bfRem[t] += x;
        if (ai->sLimit != -1.0) g_bfS[a] += x * p->sCost;
        if (ai->lLimit != -1.0) g_bfL[a] += x * p->lCost;
    }
    g_bfX[k] = 0;
}

// 정수 최적값: 후보인 모든 (작업, AI) 쌍을 만들고 bfDfs 실행
static double bruteForce(const Instance *in)
{
    int t, a;
    g_bfIn = in;
    g_bfN = 0;
    g_bfNodes = 0;
    for (t = 0; t < in->nTask; t++) {
        g_bfRem[t] = 0;
        g_bfLast[t] = -1;
        if (!isActive(in, t)) continue;
        g_bfRem[t] = (int)floor(in->task[t].left + EPS);
        for (a = 0; a < in->nAi; a++)
            if (candReason(in, NULL, t, a) == R_NONE) {
                g_bfT[g_bfN] = t;
                g_bfA[g_bfN] = a;
                g_bfX[g_bfN] = 0;
                g_bfBestX[g_bfN] = 0;
                g_bfLast[t] = g_bfN;
                g_bfN++;
            }
    }
    for (a = 0; a < in->nAi; a++) {
        g_bfS[a] = in->ai[a].sLeft;
        g_bfL[a] = in->ai[a].lLeft;
    }
    g_bfBest = -1.0;
    bfDfs(0, 0.0);
    if (g_bfBest < 0) g_bfBest = 0.0;
    return g_bfBest;
}

// AI 하나·자원 하나 입력으로 축소 (기본 모드·DP 비교용)
static void reduceToOne(const Instance *src, int a, Instance *dst)
{
    int ty, side;
    *dst = *src;
    dst->nAi = 1;
    dst->ai[0] = src->ai[a];
    for (ty = 0; ty < MAX_TYPE; ty++) dst->prof[ty][0] = src->prof[ty][a];
    side = sideOf(&dst->ai[0]);
    if (side == SIDE_L) {
        dst->ai[0].sLimit = -1.0;
        dst->ai[0].sLeft = dst->ai[0].sLeft0 = -1.0;
        dst->ai[0].sReset = TIME_NONE;
    }
}

// 상대 마감 표시
static void fmtDeadline(int d, char *buf, size_t n)
{
    if (d == TIME_NONE) copyStr(buf, n, "없음");
    else if (d <= 0) snprintf(buf, n, "%d분(지남)", d);
    else snprintf(buf, n, "+%d분", d);
}

// 작은 무작위 입력을 읽기 쉽게 글로 만듦 (콘솔·웹 공용)
static void smallInstanceText(const Instance *in, char *buf, size_t n)
{
    int a, t;
    char s[32], l[32], d[32];
    appendf(buf, n, "  AI:\n");
    for (a = 0; a < in->nAi; a++) {
        const AI *x = &in->ai[a];
        if (x->sLimit == -1.0) copyStr(s, sizeof(s), "없음");
        else {
            fmtNum(x->sLeft, d, sizeof(d));
            snprintf(s, sizeof(s), "%s/%g", d, x->sLimit);
        }
        if (x->lLimit == -1.0) copyStr(l, sizeof(l), "없음");
        else snprintf(l, sizeof(l), "%g/%g", x->lLeft, x->lLimit);
        appendf(buf, n, "    %-4s 세션 잔여/한도 %-8s 세션리셋 ", x->id, s);
        if (x->sLimit == -1.0 || x->sReset == TIME_NONE) appendf(buf, n, "%-8s", "-");
        else appendf(buf, n, "+%-7d", x->sReset);
        appendf(buf, n, " 주간 잔여/한도 %-8s 주간리셋 ", l);
        if (x->lLimit == -1.0 || x->lReset == TIME_NONE) appendf(buf, n, "-\n");
        else appendf(buf, n, "+%d\n", x->lReset);
    }
    appendf(buf, n, "  작업 (가능 AI: 등급, 세션 소모/주간 소모, x = 후보 아님):\n");
    for (t = 0; t < in->nTask; t++) {
        const Task *tk = &in->task[t];
        fmtDeadline(tk->deadline, d, sizeof(d));
        appendf(buf, n, "    %-3s 단위 %d, 중요도 %g, 마감 %-12s:", tk->id, tk->units, tk->value, d);
        for (a = 0; a < in->nAi; a++) {
            const Profile *p = &in->prof[tk->typeIdx][a];
            if (p->grade < 1) continue;
            fmtNum(p->sCost, s, sizeof(s));
            fmtNum(p->lCost, l, sizeof(l));
            appendf(buf, n, " %s(%s, %s/%s)%s", in->ai[a].id, p->grade == 2 ? "추천" : "가능", in->ai[a].sLimit == -1.0 ? "-" : s,
                    in->ai[a].lLimit == -1.0 ? "-" : l, candReason(in, NULL, t, a) == R_NONE ? "" : "x");
        }
        appendf(buf, n, "\n");
    }
}

// 달성률 100% 판정
static int isFull(double rate)
{
    return fabs(rate - 1.0) < 1e-9;
}

// 미달 원인 분류: 마감무시 greedy가 100%면 urgent 우선 탓,
// 둘 다 미달이면 정수 단위·선택 순서(heuristic 한계)
static const char *causeText(const Verify *v)
{
    if (isFull(v->rate)) return "";
    if (isFull(v->rateIgnore)) return "마감 우선";
    if (v->rateIgnore < 1.0 - 1e-9) return "정수·순서";
    return "기타";
}

static char g_failText[8192];

// 배분 결과를 "작업->AI 단위" 목록으로 이어 붙임 (urgent면 (임박))
static void assignText(const Instance *in, const Result *res, char *buf, size_t n)
{
    int i;
    for (i = 0; i < res->n; i++)
        appendf(buf, n, " %s->%s %g단위%s", in->task[res->a[i].taskIdx].id, in->ai[res->a[i].aiIdx].id, res->a[i].amount,
                res->a[i].urgent ? "(임박)" : "");
    if (res->n == 0) appendf(buf, n, " 없음");
    appendf(buf, n, "\n");
}

// 그리디 최소 달성률 사례 상세: 입력, greedy·마감무시 greedy·brute force 배분, 원인 설명 (콘솔·웹 공용)
static void failDetailText(char *buf, size_t n)
{
    const Verify *v = &g_verify[g_failNo - 1];
    const char *cause = causeText(v);
    int i;
    buf[0] = '\0';
    appendf(buf, n, "\n[그리디 최소 달성률 사례 상세: 테스트 %d] 그리디 %g / 마감무시 %g / 완전탐색 %g, 달성률 %.1f%% / %.1f%%, 원인: %s\n",
            g_failNo, v->greedy, v->ignore, v->best, v->rate * 100.0, v->rateIgnore * 100.0, cause);
    smallInstanceText(&g_vFail, buf, n);
    g_vRun = g_vFail;
    runRealEx(&g_vRun, &g_vRes, 0, 1);
    appendf(buf, n, "  그리디 (총가치 %g):", g_vRes.totalValue);
    assignText(&g_vRun, &g_vRes, buf, n);
    g_vRun = g_vFail;
    runRealEx(&g_vRun, &g_vRes, 0, 0);
    appendf(buf, n, "  마감무시 그리디 (총가치 %g):", g_vRes.totalValue);
    assignText(&g_vRun, &g_vRes, buf, n);
    bruteForce(&g_vFail);
    appendf(buf, n, "  완전 탐색 (총가치 %g):", g_bfBest);
    for (i = 0; i < g_bfN; i++)
        if (g_bfBestX[i] > 0) appendf(buf, n, " %s->%s %d단위", g_vFail.task[g_bfT[i]].id, g_vFail.ai[g_bfA[i]].id, g_bfBestX[i]);
    appendf(buf, n, "\n");
    // 원인 설명은 causeText의 분류 기준과 같은 조건으로 씀
    if (strcmp(cause, "마감 우선") == 0)
        appendf(buf, n, "  원인 설명: 마감무시 그리디는 완전탐색과 같은 %g(100%%)를 얻음 -> 손해는 urgent(마감 임박) 작업을 먼저 넣는 규칙에서 생김\n",
                v->ignore);
    else if (strcmp(cause, "정수·순서") == 0)
        appendf(buf, n, "  원인 설명: 마감무시 그리디도 완전탐색보다 낮음(%.1f%%) -> 마감 규칙과 별개로 정수 단위·선택 순서(greedy heuristic)의 한계\n",
                v->rateIgnore * 100.0);
    else
        appendf(buf, n, "  원인 설명: 마감 우선·정수·순서 어느 분류에도 들지 않음\n");
}

// 무작위 100회: 현실 모드 greedy, urgent 끈 greedy, brute force 비교
static void verifyRandom(int showRows)
{
    int i, shown = 0;
    double sum = 0.0, sumIg = 0.0;
    char b[6][32];
    rngSeed(VERIFY_SEED);
    g_nVerify = 0;
    g_n100 = g_nOver = g_basicViol = 0;
    g_n100Ign = g_nOverIgn = 0;
    g_causeDl = g_causeInt = g_causeEtc = 0;
    g_minRate = 1e9;
    g_minIgn = 1e9;
    g_failNo = 0;
    printf("\n[1. 무작위 비교] seed %d (xorshift32), AI 2~3개, 작업 4~6개, 작업당 1~3단위, %d회\n", VERIFY_SEED, N_TEST);
    printf("  그리디 = 현실 모드, 마감무시 = 현실 모드에서 마감 임박 우선만 끈 것\n");
    printRule(84);
    printCell("테스트번호", 10, 1);
    printCell("그리디", 8, 1);
    printCell("마감무시", 8, 1);
    printCell("완전탐색", 8, 1);
    printCell("그리디달성률", 12, 1);
    printCell("마감무시달성률", 14, 1);
    printCell("원인", 10, 0);
    putchar('\n');
    printRule(84);
    for (i = 0; i < N_TEST; i++) {
        double g, ig, best, basic, bfOne;
        int a, bad;
        Verify *v = &g_verify[i];
        genRandom(&g_vIn);
        g_vRun = g_vIn;
        runReal(&g_vRun, &g_vRes, 0);
        g = g_vRes.totalValue;
        g_vRun = g_vIn;
        runRealEx(&g_vRun, &g_vRes, 0, 0);
        ig = g_vRes.totalValue;
        best = bruteForce(&g_vIn);
        v->no = i + 1;
        v->greedy = g;
        v->ignore = ig;
        v->best = best;
        v->rate = best > EPS ? g / best : 1.0;
        v->rateIgnore = best > EPS ? ig / best : 1.0;
        g_nVerify++;
        sum += v->rate;
        sumIg += v->rateIgnore;
        if (v->rate < g_minRate) g_minRate = v->rate;
        if (v->rateIgnore < g_minIgn) g_minIgn = v->rateIgnore;
        if (isFull(v->rate)) g_n100++;
        if (isFull(v->rateIgnore)) g_n100Ign++;
        if (g > best + EPS) g_nOver++;
        if (ig > best + EPS) g_nOverIgn++;
        // 미달 원인 집계
        if (!isFull(v->rate)) {
            const char *c = causeText(v);
            if (strcmp(c, "마감 우선") == 0) g_causeDl++;
            else if (strcmp(c, "정수·순서") == 0) g_causeInt++;
            else g_causeEtc++;
        }
        // 상세 사례 = 그리디 달성률이 가장 낮은 테스트 (같으면 먼저 나온 것)
        if (!isFull(v->rate) && (g_failNo == 0 || v->rate < g_verify[g_failNo - 1].rate - 1e-12)) {
            g_failNo = i + 1;
            g_vFail = g_vIn;
        }
        // 기본 모드 확인: 한 AI로 줄인 입력에서 fractional 값 >= 정수 최적값
        a = i % g_vIn.nAi;
        reduceToOne(&g_vIn, a, &g_vRed);
        bfOne = bruteForce(&g_vRed);
        g_vRun = g_vRed;
        runBasic(&g_vRun, 0, &g_vRes2, &g_vView);
        basic = g_vRes2.totalValue;
        if (basic < bfOne - 1e-6) g_basicViol++;
        bad = !isFull(v->rate) || !isFull(v->rateIgnore) || g > best + EPS || ig > best + EPS;
        if (i < showRows || bad) {
            if (i >= showRows && shown == 0) printf("  ... (%d번 이후는 어느 한쪽이라도 100%%가 아닌 행만 표시)\n", showRows + 1);
            if (i >= showRows) shown = 1;
            snprintf(b[0], 32, "%d", i + 1);
            snprintf(b[1], 32, "%g", g);
            snprintf(b[2], 32, "%g", ig);
            snprintf(b[3], 32, "%g", best);
            snprintf(b[4], 32, "%.1f%%", v->rate * 100.0);
            snprintf(b[5], 32, "%.1f%%", v->rateIgnore * 100.0);
            printCell(b[0], 10, 1);
            printCell(b[1], 8, 1);
            printCell(b[2], 8, 1);
            printCell(b[3], 8, 1);
            printCell(b[4], 12, 1);
            printCell(b[5], 14, 1);
            printCell(g > best + EPS || ig > best + EPS ? "오류" : causeText(v), 10, 0);
            putchar('\n');
        }
    }
    printRule(84);
    g_avgRate = sum / N_TEST;
    g_avgIgn = sumIg / N_TEST;
    g_matchRate = (double)g_n100 / N_TEST;
    printf("  테스트 입력 수 : %d\n", N_TEST);
    printf("                     그리디       마감무시\n");
    printf("  평균 달성률    : %7.2f%%       %7.2f%%\n", g_avgRate * 100.0, g_avgIgn * 100.0);
    printf("  최소 달성률    : %7.2f%%       %7.2f%%\n", g_minRate * 100.0, g_minIgn * 100.0);
    printf("  100%%인 개수    : %4d / %d     %4d / %d\n", g_n100, N_TEST, g_n100Ign, N_TEST);
    printf("  100%% 초과 개수 : %4d %s    %4d %s\n", g_nOver, g_nOver == 0 ? "(정상)" : "(오류)", g_nOverIgn,
           g_nOverIgn == 0 ? "(정상)" : "(오류)");
    printf("  그리디 미달 %d건의 원인: 마감 우선 %d건 (마감무시는 100%%), 정수·순서 %d건 (둘 다 미달), 기타 %d건\n", N_TEST - g_n100,
           g_causeDl, g_causeInt, g_causeEtc);
    printf("  기본 모드 확인 : AI 하나·자원 하나로 줄인 입력에서 소수 배분 총가치 >= 정수 완전탐색 최댓값\n");
    printf("                   위반 %d / %d %s\n", g_basicViol, N_TEST, g_basicViol == 0 ? "(정상)" : "<- 오류");
    g_randDone = 1;
    g_failText[0] = '\0';
    if (g_failNo > 0) {
        failDetailText(g_failText, sizeof(g_failText));
        printf("%s", g_failText);
    }
}

// tie-break 고정 입력: 두 AI의 T1 ratio 동률, 경우 A는 T2를 tie_x만 처리 가능
static void buildTieCase(Instance *in, int caseB)
{
    memset(in, 0, sizeof(*in));
    initProfiles(in);
    setAi(&in->ai[0], "tie_x", 10, 10, TIME_NONE, -1, -1, TIME_NONE);
    setAi(&in->ai[1], "tie_y", 10, 10, TIME_NONE, -1, -1, TIME_NONE);
    in->nAi = 2;
    copyStr(in->type[0].code, sizeof(in->type[0].code), "main");
    copyStr(in->type[1].code, sizeof(in->type[1].code), "other");
    in->nType = 2;
    setProf(in, 0, 0, 2, 2, -1);
    setProf(in, 0, 1, 2, 2, -1);
    setProf(in, 1, 0, 2, 2, -1);
    if (caseB) setProf(in, 1, 1, 2, 2, -1);
    else setProf(in, 1, 1, 0, -2, -2);
    setTask(in, 0, "T1", "동률 판정 대상", 0, 2, 3, 3000);
    setTask(in, 1, "T2", caseB ? "두 AI 모두 가능" : "tie_x만 가능", 1, 2, 3, 3000);
    in->nTask = 2;
    in->now = 0;
}

// ratio 동률이면 exclusiveLoad 작은 AI, 그것도 같으면 입력 순서를 고르는지 확인
static void verifyTie(void)
{
    int c;
    printf("\n[2. 동률 고정 테스트] 두 추천 AI의 T1 소모 비율이 같을 때\n");
    printRule(104);
    printCell("경우", 4, 0);
    printCell("설명", 40, 0);
    printCell("비율 x/y", 15, 0);
    printCell("단독부담 x/y", 15, 0);
    printCell("예상", 6, 0);
    printCell("실제", 6, 0);
    printCell("일치", 4, 0);
    putchar('\n');
    printRule(104);
    for (c = 0; c < 2; c++) {
        double r;
        int got, expect = c == 0 ? 1 : 0;
        char b[2][32];
        buildTieCase(&g_vIn, c);
        memset(g_blocked, 0, sizeof(g_blocked));
        got = chooseAi(&g_vIn, g_blocked, 0, &r);
        snprintf(b[0], 32, "%.2f/%.2f", ratioOf(&g_vIn, 0, 0), ratioOf(&g_vIn, 0, 1));
        snprintf(b[1], 32, "%.2f/%.2f", exclusiveLoad(&g_vIn, g_blocked, 0, 0), exclusiveLoad(&g_vIn, g_blocked, 1, 0));
        printCell(c == 0 ? "A" : "B", 4, 0);
        printCell(c == 0 ? "T2는 tie_x만 가능 -> 부담 작은 tie_y" : "T2도 둘 다 가능, 부담 같음 -> 입력 순서", 40, 0);
        printCell(b[0], 15, 0);
        printCell(b[1], 15, 0);
        printCell(g_vIn.ai[expect].id, 6, 0);
        printCell(got >= 0 ? g_vIn.ai[got].id : "없음", 6, 0);
        g_tieOk[c] = got == expect;
        printCell(g_tieOk[c] ? "O" : "X", 4, 0);
        putchar('\n');
    }
    printRule(104);
    g_tieDone = 1;
    printf("  단독 부담 = 그 AI만 처리할 수 있는 남은 작업의 (남은 단위 x 소모 비율) 합. 경우 A: tie_x = 2 x 2/10 = 0.40\n");
}

// 반례 입력: urgent U와 efficiency 높은 F 중 현재 quota로는 하나만 가능
static void buildCounterCase(Instance *in)
{
    memset(in, 0, sizeof(*in));
    initProfiles(in);
    setAi(&in->ai[0], "solo_ai", 10, 10, 120, -1, -1, TIME_NONE);
    copyStr(in->ai[0].sWindow, sizeof(in->ai[0].sWindow), "2h");
    in->nAi = 1;
    copyStr(in->type[0].code, sizeof(in->type[0].code), "u");
    copyStr(in->type[1].code, sizeof(in->type[1].code), "f");
    in->nType = 2;
    setProf(in, 0, 0, 2, 5, -1);
    setProf(in, 1, 0, 2, 5, -1);
    setTask(in, 0, "U", "마감 임박 작업", 0, 2, 2, 60);
    setTask(in, 1, "F", "마감 넉넉한 작업", 1, 2, 5, 3000);
    in->nTask = 2;
    in->now = 0;
}

// 배분 목록을 한 줄 문자열로
static void listAssign(const Instance *in, const Result *res, char *buf, size_t n)
{
    int i;
    buf[0] = '\0';
    for (i = 0; i < res->n; i++)
        appendf(buf, n, "%s%s %g단위", i ? ", " : "", in->task[res->a[i].taskIdx].id, res->a[i].amount);
    if (res->n == 0) copyStr(buf, n, "없음");
}

// 반례 2차 평가: 1차 = 현재 quota로 배분,
// 2차 = 가장 이른 reset에 quota가 한도로 다시 찬다고 보고 그 시각에 남은 작업 배분
static void evalTwoPhase(int useUrgent, double *v1, double *v2, int *missed, char *s1, char *s2, size_t n)
{
    int a, t, r = TIME_NONE;
    buildCounterCase(&g_vRun);
    runRealEx(&g_vRun, &g_vRes, 0, useUrgent);
    *v1 = g_vRes.totalValue;
    listAssign(&g_vRun, &g_vRes, s1, n);
    g_vP2 = g_vRun;
    for (a = 0; a < g_vP2.nAi; a++) {
        if (g_vP2.ai[a].sLimit != -1.0 && g_vP2.ai[a].sReset != TIME_NONE && (r == TIME_NONE || g_vP2.ai[a].sReset < r)) r = g_vP2.ai[a].sReset;
        if (g_vP2.ai[a].lLimit != -1.0 && g_vP2.ai[a].lReset != TIME_NONE && (r == TIME_NONE || g_vP2.ai[a].lReset < r)) r = g_vP2.ai[a].lReset;
    }
    *v2 = 0.0;
    copyStr(s2, n, "없음");
    if (r != TIME_NONE) {
        for (a = 0; a < g_vP2.nAi; a++) {
            AI *x = &g_vP2.ai[a];
            // 그 시각에 reset되는 쪽만 한도로 채움
            if (x->sLimit != -1.0 && x->sReset == r) {
                x->sLeft = x->sLimit;
                x->sReset = TIME_NONE;
            }
            if (x->lLimit != -1.0 && x->lReset == r) {
                x->lLeft = x->lLimit;
                x->lReset = TIME_NONE;
            }
        }
        // 기준 시각을 reset으로 옮김 → 그 전에 마감인 작업은 2차에서 제외
        g_vP2.now = r;
        runRealEx(&g_vP2, &g_vRes2, 0, useUrgent);
        *v2 = g_vRes2.totalValue;
        listAssign(&g_vP2, &g_vRes2, s2, n);
    }
    // 1차에서 urgent였는데 2차까지 끝나지 않은 작업 수
    *missed = 0;
    for (t = 0; t < g_vRun.nTask; t++)
        if (g_vRun.task[t].urgent && g_vP2.task[t].left > EPS) (*missed)++;
}

// urgent 우선 greedy가 마감 무시 greedy보다 나은 반례 확인
static void verifyCounter(void)
{
    double r1, r2, i1, i2;
    int rm, im, m;
    char rs1[128], rs2[128], is1[128], is2[128], b[5][32];
    printf("\n[3. 반례] 현실 모드 vs 마감 무시 그리디 (현실 모드에서 마감 임박 우선만 끔)\n");
    buildCounterCase(&g_vIn);
    printf("  AI solo_ai: 세션 잔여 10/10, %d분 뒤 재설정 (주간 한도 없음)\n", g_vIn.ai[0].sReset);
    printf("  U: 2단위, 중요도 2, 단위당 소모 5, 마감 +60분  -> 재설정(+120분) 전 마감 = 마감 임박, 효율 2/0.5=4\n");
    printf("  F: 2단위, 중요도 5, 단위당 소모 5, 마감 +3000분 -> 재설정 후에도 가능,         효율 5/0.5=10\n");
    printf("  현재 한도 10으로는 둘 중 하나(2단위 x 5 = 10)만 가능\n");
    printf("  평가: 1차 = 현재 한도로 배분, 2차 = 재설정 시각에 한도가 limit으로 다시 찬다고 보고 마감이 그 뒤인 남은 작업만 배분\n");
    evalTwoPhase(1, &r1, &r2, &rm, rs1, rs2, sizeof(rs1));
    evalTwoPhase(0, &i1, &i2, &im, is1, is2, sizeof(is1));
    printRule(96);
    printCell("방식", 16, 0);
    printCell("1차 처리", 12, 0);
    printCell("1차 가치", 8, 1);
    printCell("2차 처리", 12, 0);
    printCell("2차 가치", 8, 1);
    printCell("합계", 6, 1);
    printCell("놓친 마감임박", 13, 1);
    putchar('\n');
    printRule(96);
    for (m = 0; m < 2; m++) {
        snprintf(b[0], 32, "%g", m == 0 ? r1 : i1);
        snprintf(b[1], 32, "%g", m == 0 ? r2 : i2);
        snprintf(b[2], 32, "%g", m == 0 ? r1 + r2 : i1 + i2);
        snprintf(b[3], 32, "%d", m == 0 ? rm : im);
        printCell(m == 0 ? "현실 모드" : "마감 무시 그리디", 16, 0);
        printCell(m == 0 ? rs1 : is1, 12, 0);
        printCell(b[0], 8, 1);
        printCell(m == 0 ? rs2 : is2, 12, 0);
        printCell(b[1], 8, 1);
        printCell(b[2], 6, 1);
        printCell(b[3], 13, 1);
        putchar('\n');
    }
    printRule(96);
    g_counterOk = (r1 + r2 > i1 + i2 + EPS) && rm == 0 && im >= 1;
    g_counterDone = 1;
    g_cntReal[0] = r1;
    g_cntReal[1] = r2;
    g_cntReal[2] = r1 + r2;
    g_cntIgn[0] = i1;
    g_cntIgn[1] = i2;
    g_cntIgn[2] = i1 + i2;
    g_cntMissReal = rm;
    g_cntMissIgn = im;
    printf("  마감 무시 그리디는 효율 높은 F를 1차에 넣어 한도를 다 쓰고, U는 마감(+60분)이 재설정(+120분)보다 빨라 2차에도 못 넣음\n");
    printf("  현실 모드는 U를 1차에, F를 재설정 뒤 2차에 처리 -> 합계 %g > %g, 놓친 작업 %d개 vs %d개\n", r1 + r2, i1 + i2, rm, im);
    printf("  기대 결과와 %s\n", g_counterOk ? "일치 (O)" : "불일치 (X)");
    snprintf(g_counterText, sizeof(g_counterText),
             "U(중요도 2 x 2단위, 마감 +60분 임박)와 F(중요도 5 x 2단위, 마감 +3000분) 중 현재 한도로 하나만 가능. 현실 모드 1차 %g + 2차 %g = %g (놓친 임박 %d개) / 마감 무시 그리디 1차 %g + 2차 %g = %g (놓친 임박 %d개)",
             r1, r2, r1 + r2, rm, i1, i2, i1 + i2, im);
}

#define DP_SEED 20261202
#define TIME_SEED 20261203
#define DP_MAX_N MAX_TASK
#define DP_MAX_W 200
#define N_TIME 7
#define TIME_LIMIT_SEC 10
#define TIME_MIN_MS 200
#define TIME_CASES 5

// DP 표: dp[i][w] = 작업 i개까지, 자원 w로 얻는 최대 가치, take = 그때 고른 단위 수
typedef struct {
    int n, W;
    int task[DP_MAX_N];
    int units[DP_MAX_N];
    int cost[DP_MAX_N];
    double value[DP_MAX_N];
    double dp[DP_MAX_N + 1][DP_MAX_W + 1];
    int take[DP_MAX_N + 1][DP_MAX_W + 1];
    int x[DP_MAX_N];
    long long ops;
} DpTable;

// DP 비교 한 회의 결과
typedef struct {
    int no, n, W, ok;
    double frac, dp, intg, rate;
} DpRow;

// 실행 시간 측정 한 행 (state: 0 측정, 1 시간 초과, 2 건너뜀)
typedef struct {
    int n, state;
    double greedyMs, dpMs, bfMs, rate;
} TimeRow;

// 실행 시간 측정의 작업 수 n
static const int TIME_N[N_TIME] = { 4, 6, 8, 10, 12, 14, 16 };
static DpTable g_dpT;
static DpRow g_dpRows[N_TEST];
static TimeRow g_timeRows[N_TIME];
static Instance g_dpEx;
static Instance g_tIn[TIME_CASES], g_tRed[TIME_CASES];
static int g_nTime, g_dpDone, g_timeDone, g_dpViol, g_dpEqual, g_dpExNo;
static double g_dpAvg, g_dpMin;

// bounded knapsack DP (검증용, AI 하나 = ai[0], 자원 하나, 정수 단위)
// dp[i][w] = max_k(dp[i-1][w-k*c] + k*v), k = 0..min(u, w/c), 복잡도 O(n × U × W)
static double dpSolve(const Instance *in, DpTable *d)
{
    const AI *ai = &in->ai[0];
    int side = sideOf(ai), t, i, w, k;
    d->n = 0;
    d->ops = 0;
    // 자원 W = 잔여를 정수로 내림
    d->W = side == SIDE_NONE ? 0 : (int)floor(sideLeft(ai, side) + EPS);
    if (d->W < 0) d->W = 0;
    if (d->W > DP_MAX_W) d->W = DP_MAX_W;
    for (t = 0; t < in->nTask && d->n < DP_MAX_N; t++) {
        if (!isActive(in, t) || candReasonM(in, NULL, t, 0, side) != R_NONE) continue;
        d->task[d->n] = t;
        d->units[d->n] = (int)floor(in->task[t].left + EPS);
        // 검증 입력은 cost가 정수라 반올림해도 값 그대로
        d->cost[d->n] = (int)floor(sideCost(&in->prof[in->task[t].typeIdx][0], side) + 0.5);
        d->value[d->n] = in->task[t].value;
        d->n++;
    }
    // 작업 0개면 가치 0
    for (w = 0; w <= d->W; w++) {
        d->dp[0][w] = 0.0;
        d->take[0][w] = 0;
    }
    for (i = 1; i <= d->n; i++) {
        int u = d->units[i - 1], c = d->cost[i - 1];
        double v = d->value[i - 1];
        for (w = 0; w <= d->W; w++) {
            double best = d->dp[i - 1][w], cand;
            int bk = 0;
            // k = 0(best 초기값)부터 자원이 허용하는 만큼까지 비교
            for (k = 1; k <= u && k * c <= w; k++) {
                d->ops++;
                cand = d->dp[i - 1][w - k * c] + k * v;
                if (cand > best + EPS) {
                    best = cand;
                    bk = k;
                }
            }
            d->dp[i][w] = best;
            d->take[i][w] = bk;
        }
    }
    // 역추적: dp[n][W]에서 take만큼 고르고 w를 줄이며 i를 내려감
    w = d->W;
    for (i = d->n; i >= 1; i--) {
        d->x[i - 1] = d->take[i][w];
        w -= d->x[i - 1] * d->cost[i - 1];
    }
    return d->dp[d->n][d->W];
}

// 정수 greedy: efficiency순으로 floor(남은 자원/cost)만큼 넣고 다음으로 (되돌아가지 않음)
static double intGreedy(const Instance *in, const BasicView *v, int *x, double *rem)
{
    double r = v->total, sum = 0.0;
    int i, k;
    for (i = 0; i < v->n; i++) {
        const Task *tk = &in->task[v->order[i]];
        k = v->cost[i] > EPS ? (int)floor(r / v->cost[i] + EPS) : tk->units;
        if (k > tk->units) k = tk->units;
        if (k < 0) k = 0;
        x[i] = k;
        r = cleanZero(r - k * v->cost[i]);
        sum += k * tk->value;
    }
    if (rem != NULL) *rem = r;
    return sum;
}

// DP 비교용 무작위 입력: 작업 4~10개, 단위 1~5, value 1~5, 정수 cost 1~8, 자원 10~60
static void genDpCase(Instance *in)
{
    int t, ty, W, units, value;
    char id[16];
    memset(in, 0, sizeof(*in));
    initProfiles(in);
    W = rnd(10, 60);
    setAi(&in->ai[0], "dp_ai", -1, -1, TIME_NONE, W, W, TIME_NONE);
    in->nAi = 1;
    in->nTask = rnd(4, 10);
    in->nType = in->nTask < MAX_TYPE ? in->nTask : MAX_TYPE;
    for (ty = 0; ty < in->nType; ty++) {
        in->type[ty].id = ty + 1;
        snprintf(in->type[ty].code, sizeof(in->type[ty].code), "c%d", ty + 1);
        setProf(in, ty, 0, 2, -1.0, rnd(1, 8));
    }
    for (t = 0; t < in->nTask; t++) {
        ty = t < in->nType ? t : rnd(0, in->nType - 1);
        units = rnd(1, 5);
        value = rnd(1, 5);
        snprintf(id, sizeof(id), "T%d", t + 1);
        setTask(in, t, id, id, ty, units, value, TIME_NONE);
    }
    in->now = 0;
}

// 작업 인덱스 → DP 품목 번호
static int itemOf(const DpTable *d, int task)
{
    int j;
    for (j = 0; j < d->n; j++)
        if (d->task[j] == task) return j;
    return -1;
}

// 정수 greedy < DP 사례를 DP 표·역추적·단위 비교로 설명
static void printDpExample(void)
{
    const Instance *in = &g_dpEx;
    const DpTable *d = &g_dpT;
    int i, j, w, xg[MAX_TASK], usedD = 0, first = -1;
    double dv, ig, rg, fr;
    char b[6][32];
    dv = dpSolve(in, &g_dpT);
    g_vRun = *in;
    runBasic(&g_vRun, 0, &g_vRes2, &g_vView);
    fr = g_vRes2.totalValue;
    ig = intGreedy(in, &g_vView, xg, &rg);
    for (j = 0; j < d->n; j++) usedD += d->x[j] * d->cost[j];
    printf("\n[정수 그리디 < DP 사례: 테스트 %d] (해당 사례 중 자원이 가장 작은 것)\n", g_dpExNo);
    printf("  자원 W = %d, 작업 %d개\n", d->W, d->n);
    printRule(46);
    printCell("작업", 4, 0);
    printCell("단위u", 6, 1);
    printCell("중요도", 6, 1);
    printCell("소모c", 6, 1);
    printCell("효율v/c", 8, 1);
    printCell("효율순위", 8, 1);
    putchar('\n');
    printRule(46);
    for (j = 0; j < d->n; j++) {
        int rank = 0;
        for (i = 0; i < g_vView.n; i++)
            if (g_vView.order[i] == d->task[j]) rank = i + 1;
        snprintf(b[0], 32, "%d", d->units[j]);
        snprintf(b[1], 32, "%g", d->value[j]);
        snprintf(b[2], 32, "%d", d->cost[j]);
        snprintf(b[3], 32, "%.3f", d->value[j] / d->cost[j]);
        snprintf(b[4], 32, "%d", rank);
        printCell(in->task[d->task[j]].id, 4, 0);
        printCell(b[0], 6, 1);
        printCell(b[1], 6, 1);
        printCell(b[2], 6, 1);
        printCell(b[3], 8, 1);
        printCell(b[4], 8, 1);
        putchar('\n');
    }
    printRule(46);
    printf("\n  DP 표 dp[i][w] (행 i = 위 작업을 i번째까지 고려, 열 w = 쓸 수 있는 자원, 칸 = 최대 가치)\n");
    printf("  %-6s", "i \\ w");
    for (w = 0; w <= d->W; w++) printf("%4d", w);
    putchar('\n');
    for (i = 0; i <= d->n; i++) {
        snprintf(b[0], 32, "%d %s", i, i == 0 ? "-" : in->task[d->task[i - 1]].id);
        printf("  %-6s", b[0]);
        for (w = 0; w <= d->W; w++) printf("%4g", d->dp[i][w]);
        putchar('\n');
    }
    printf("  역추적: w = %d에서 시작해 i = %d..1 순으로 take[i][w]만큼 고르고 w -= 고른 단위 x c\n", d->W, d->n);
    w = d->W;
    printf("   ");
    for (i = d->n; i >= 1; i--) {
        printf(" %s: dp[%d][%d]에서 %d단위", in->task[d->task[i - 1]].id, i, w, d->x[i - 1]);
        w -= d->x[i - 1] * d->cost[i - 1];
        printf("%s", i > 1 ? " ->" : "\n");
    }
    printf("\n  [효율 순서로 비교]\n");
    printRule(54);
    printCell("작업", 4, 0);
    printCell("효율", 6, 1);
    printCell("정수그리디", 10, 1);
    printCell("DP", 6, 1);
    printCell("분할그리디", 10, 1);
    printCell("차이", 8, 0);
    putchar('\n');
    printRule(54);
    for (i = 0; i < g_vView.n; i++) {
        int t = g_vView.order[i], k = itemOf(d, t), xd = k >= 0 ? d->x[k] : 0;
        snprintf(b[0], 32, "%.3f", g_vView.eff[i]);
        snprintf(b[1], 32, "%d", xg[i]);
        snprintf(b[2], 32, "%d", xd);
        snprintf(b[3], 32, "%.2f", g_vView.amt[i]);
        printCell(in->task[t].id, 4, 0);
        printCell(b[0], 6, 1);
        printCell(b[1], 10, 1);
        printCell(b[2], 6, 1);
        printCell(b[3], 10, 1);
        printCell(xg[i] != xd ? "다름" : "", 8, 0);
        putchar('\n');
        if (xg[i] != xd && first < 0) first = i;
    }
    printRule(54);
    printf("  총가치: 분할 그리디 %g, DP %g, 정수 그리디 %g | 남은 자원: 정수 그리디 %g, DP %d\n", fr, dv, ig, rg, d->W - usedD);
    printf("\n  [왜 다른가]\n");
    printf("  - 정수 그리디는 효율 순서대로 넣을 수 있는 만큼 넣고 지나간다. 지나간 작업은 다시 보지 않는다.\n");
    printf("  - 그 결과 남은 자원은 %g인데, 아직 덜 넣은 작업은 모두 1단위 소모가 이보다 커서 더 넣을 수 없다.\n", rg);
    printf("    분할 그리디는 남은 자원 %g를 소수 단위로 채워 %g까지 가지만, 정수만 허용되면 이 몫이 버려진다.\n", rg, fr);
    if (first >= 0) {
        printf("  - DP는 모든 w에 대해 '이 작업을 k단위 넣으면' 을 다 비교하므로 단위 조합을 바꾼다:");
        for (i = 0; i < g_vView.n; i++) {
            int t = g_vView.order[i], k = itemOf(d, t), xd = k >= 0 ? d->x[k] : 0;
            if (xg[i] != xd) printf(" %s %d->%d", in->task[t].id, xg[i], xd);
        }
        printf("\n    남는 자원을 %g -> %d로 줄여 가치가 %g 더 크다 (%g vs %g).\n", rg, d->W - usedD, dv - ig, dv, ig);
    }
}

// 100회: fractional greedy >= DP >= 정수 greedy 확인, 정수 greedy/DP 달성률
static void verifyDp(int showRows)
{
    int i, bestW = INT_MAX, bestN = INT_MAX, xg[MAX_TASK], maxBound = 0, shown = 0;
    long long sumOps = 0, maxOps = 0;
    double sum = 0.0;
    char b[8][32];
    rngSeed(DP_SEED);
    g_dpViol = g_dpEqual = g_dpExNo = 0;
    g_dpMin = 1e9;
    printf("\n[5. DP 비교] AI 하나, 자원 하나, 정수 단위 = 유계 배낭\n");
    printf("  seed %d (xorshift32), %d회, 작업 4~10개, 단위 1~5, 중요도 1~5, 단위당 소모 1~8(정수), 자원 10~60\n", DP_SEED, N_TEST);
    printf("  분할 그리디 = 기본 모드(소수 배분) / DP = dp[i][w] 정수 최적 / 정수 그리디 = 효율순으로 넣되 정수 단위로 내림\n");
    printf("  점화식: dp[i][w] = max(k = 0..min(u_i, w / c_i)) { dp[i-1][w - k*c_i] + k*v_i },  dp[0][w] = 0\n");
    printRule(86);
    printCell("테스트", 6, 1);
    printCell("작업수", 6, 1);
    printCell("자원", 4, 1);
    printCell("분할그리디", 10, 1);
    printCell("DP최적", 8, 1);
    printCell("정수그리디", 10, 1);
    printCell("정수/DP", 8, 1);
    printCell("순서성립", 8, 0);
    putchar('\n');
    printRule(86);
    for (i = 0; i < N_TEST; i++) {
        DpRow *r = &g_dpRows[i];
        int j, maxU = 0, bound;
        genDpCase(&g_vIn);
        g_vRun = g_vIn;
        runBasic(&g_vRun, 0, &g_vRes2, &g_vView);
        r->frac = g_vRes2.totalValue;
        r->dp = dpSolve(&g_vIn, &g_dpT);
        r->intg = intGreedy(&g_vIn, &g_vView, xg, NULL);
        r->no = i + 1;
        r->n = g_vIn.nTask;
        r->W = g_dpT.W;
        r->rate = r->dp > EPS ? r->intg / r->dp : 1.0;
        // fractional은 상한, 정수 greedy는 실현 가능한 해 → 이 순서가 깨지면 오류
        r->ok = r->frac >= r->dp - 1e-6 && r->dp >= r->intg - 1e-6;
        for (j = 0; j < g_dpT.n; j++)
            if (g_dpT.units[j] > maxU) maxU = g_dpT.units[j];
        bound = g_dpT.n * maxU * g_dpT.W;
        if (bound > maxBound) maxBound = bound;
        sumOps += g_dpT.ops;
        if (g_dpT.ops > maxOps) maxOps = g_dpT.ops;
        if (!r->ok) g_dpViol++;
        if (fabs(r->intg - r->dp) < 1e-6) g_dpEqual++;
        sum += r->rate;
        if (r->rate < g_dpMin) g_dpMin = r->rate;
        // 설명용 사례: 정수 greedy < DP 중 자원이 가장 작은 것
        if (r->intg < r->dp - 1e-6 && (r->W < bestW || (r->W == bestW && r->n < bestN))) {
            bestW = r->W;
            bestN = r->n;
            g_dpExNo = i + 1;
            g_dpEx = g_vIn;
        }
        if (i < showRows || !r->ok) {
            if (i >= showRows && !shown) {
                printf("  ... (%d번 이후는 순서가 어긋난 행만 표시)\n", showRows + 1);
                shown = 1;
            }
            snprintf(b[0], 32, "%d", r->no);
            snprintf(b[1], 32, "%d", r->n);
            snprintf(b[2], 32, "%d", r->W);
            snprintf(b[3], 32, "%.2f", r->frac);
            snprintf(b[4], 32, "%g", r->dp);
            snprintf(b[5], 32, "%g", r->intg);
            snprintf(b[6], 32, "%.1f%%", r->rate * 100.0);
            printCell(b[0], 6, 1);
            printCell(b[1], 6, 1);
            printCell(b[2], 4, 1);
            printCell(b[3], 10, 1);
            printCell(b[4], 8, 1);
            printCell(b[5], 10, 1);
            printCell(b[6], 8, 1);
            printCell(r->ok ? "O" : "X", 8, 0);
            putchar('\n');
        }
    }
    if (!shown) printf("  ... (%d번 이후 %d행 모두 순서 성립, 표시 생략)\n", showRows + 1, N_TEST - showRows);
    printRule(86);
    g_dpAvg = sum / N_TEST;
    printf("  분할 그리디 >= DP >= 정수 그리디 위반 : %d / %d %s\n", g_dpViol, N_TEST, g_dpViol == 0 ? "(정상)" : "<- 오류");
    printf("  정수 그리디 / DP 평균 달성률         : %.2f%%\n", g_dpAvg * 100.0);
    printf("  정수 그리디 / DP 최소 달성률         : %.2f%%\n", g_dpMin * 100.0);
    printf("  정수 그리디가 DP와 같은 개수         : %d / %d\n", g_dpEqual, N_TEST);
    printf("  시간 복잡도: O(작업 수 x 최대 단위 x 자원) = O(n x U x W)\n");
    printf("    표 dp[i][w]는 (n+1) x (W+1)칸, 칸마다 k = 0..U를 비교. 이번 100회 n x U x W 최댓값 %d,\n", maxBound);
    printf("    실제 비교 횟수 평균 %.1f회, 최대 %lld회\n", (double)sumOps / N_TEST, maxOps);
    g_dpDone = 1;
    if (g_dpExNo > 0) printDpExample();
}

// 실행 시간 측정용 입력: AI 3개(주간만 / 둘 다 / 세션만), 작업 n개, 단위 1~3
static void genTimeCase(Instance *in, int n)
{
    int a, t, ty, g, sc, lc, units, value, dl;
    int l0, l0r, s1, s1r, l1, l1r, s2, s2r;
    char id[16];
    memset(in, 0, sizeof(*in));
    initProfiles(in);
    l0 = rnd(20, 40);
    l0r = rnd(1440, 10080);
    s1 = rnd(8, 15);
    s1r = rnd(60, 600);
    l1 = rnd(20, 40);
    l1r = rnd(1440, 10080);
    s2 = rnd(8, 15);
    s2r = rnd(60, 600);
    setAi(&in->ai[0], "ai1", -1, -1, TIME_NONE, l0, l0, l0r);
    setAi(&in->ai[1], "ai2", s1, s1, s1r, l1, l1, l1r);
    setAi(&in->ai[2], "ai3", s2, s2, s2r, -1, -1, TIME_NONE);
    in->nAi = 3;
    in->nType = n < MAX_TYPE ? n : MAX_TYPE;
    for (ty = 0; ty < in->nType; ty++) {
        in->type[ty].id = ty + 1;
        snprintf(in->type[ty].code, sizeof(in->type[ty].code), "ty%d", ty + 1);
        for (a = 0; a < in->nAi; a++) {
            g = rnd(0, 2);
            sc = rnd(1, 5);
            lc = rnd(1, 8);
            if (g == 0) setProf(in, ty, a, 0, -2.0, -2.0);
            else setProf(in, ty, a, g, sc, lc);
        }
    }
    for (t = 0; t < n; t++) {
        ty = t < in->nType ? t : rnd(0, in->nType - 1);
        units = rnd(1, 3);
        value = rnd(1, 5);
        dl = rnd(30, 3000);
        snprintf(id, sizeof(id), "T%d", t + 1);
        setTask(in, t, id, id, ty, units, value, dl);
    }
    in->nTask = n;
    in->now = 0;
}

// 반복 실행 시간 → 1회당 ms
static double msPer(clock_t el, int reps)
{
    return reps > 0 ? (double)el * 1000.0 / CLOCKS_PER_SEC / reps : 0.0;
}

// greedy·DP·brute force 실행 시간 측정 (짧으면 반복 평균, brute force 10초 제한)
static void verifyTime(void)
{
    int i, c, reps, over = 0;
    clock_t st, el = 0, minClk = (clock_t)(TIME_MIN_MS * CLOCKS_PER_SEC / 1000);
    double gv[TIME_CASES], bv[TIME_CASES], sumRate;
    char b[5][32];
    rngSeed(TIME_SEED);
    printf("\n[6. 실행 시간 측정] seed %d (xorshift32), AI 3개, 작업 n개(단위 1~3), n마다 무작위 입력 %d개, clock()으로 측정\n", TIME_SEED, TIME_CASES);
    printf("  입력 %d개를 한 묶음으로 실행하고, 묶음 실행이 %dms보다 짧으면 %dms가 넘을 때까지 반복해 입력 하나당 평균을 냄\n", TIME_CASES,
           TIME_MIN_MS, TIME_MIN_MS);
    printf("  DP는 같은 입력을 ai1 하나·주간 잔여 하나로 줄여 실행. 그리디 달성률 = 입력 %d개의 그리디 / 완전탐색 평균\n", TIME_CASES);
    printf("  완전탐색이 %d초를 넘으면 그 n부터 시간 초과로 표시하고 건너뜀\n", TIME_LIMIT_SEC);
    printRule(66);
    printCell("n", 4, 1);
    printCell("그리디 ms", 12, 1);
    printCell("DP ms", 12, 1);
    printCell("완전탐색 ms", 20, 1);
    printCell("그리디 달성률", 13, 1);
    putchar('\n');
    printRule(66);
    g_nTime = 0;
    for (i = 0; i < N_TIME; i++) {
        TimeRow *r = &g_timeRows[g_nTime++];
        r->n = TIME_N[i];
        for (c = 0; c < TIME_CASES; c++) {
            genTimeCase(&g_tIn[c], r->n);
            reduceToOne(&g_tIn[c], 0, &g_tRed[c]);
        }
        reps = 0;
        st = clock();
        do {
            for (c = 0; c < TIME_CASES; c++) {
                g_vRun = g_tIn[c];
                runReal(&g_vRun, &g_vRes, 0);
                if (reps == 0) gv[c] = g_vRes.totalValue;
            }
            reps++;
        } while ((el = clock() - st) < minClk);
        r->greedyMs = msPer(el, reps * TIME_CASES);
        reps = 0;
        st = clock();
        do {
            for (c = 0; c < TIME_CASES; c++) dpSolve(&g_tRed[c], &g_dpT);
            reps++;
        } while ((el = clock() - st) < minClk);
        r->dpMs = msPer(el, reps * TIME_CASES);
        r->bfMs = -1.0;
        r->rate = -1.0;
        r->state = over ? 2 : 0;
        if (!over) {
            reps = 0;
            g_bfAbort = 0;
            st = clock();
            // 이 시각을 넘으면 bfDfs 중단
            g_bfLimit = st + (clock_t)TIME_LIMIT_SEC * CLOCKS_PER_SEC;
            do {
                for (c = 0; c < TIME_CASES && !g_bfAbort; c++) {
                    double best = bruteForce(&g_tIn[c]);
                    if (reps == 0) bv[c] = best;
                }
                reps++;
            } while (!g_bfAbort && clock() - st < minClk);
            el = clock() - st;
            if (g_bfAbort) {
                over = 1;
                r->state = 1;
            } else {
                r->bfMs = msPer(el, reps * TIME_CASES);
                sumRate = 0.0;
                for (c = 0; c < TIME_CASES; c++) sumRate += bv[c] > EPS ? gv[c] / bv[c] : 1.0;
                r->rate = sumRate / TIME_CASES;
            }
            g_bfLimit = 0;
            g_bfAbort = 0;
        }
        snprintf(b[0], 32, "%d", r->n);
        snprintf(b[1], 32, "%.4f", r->greedyMs);
        snprintf(b[2], 32, "%.4f", r->dpMs);
        if (r->state == 1) snprintf(b[3], 32, "시간 초과(>%d초)", TIME_LIMIT_SEC);
        else if (r->state == 2) copyStr(b[3], 32, "시간 초과(건너뜀)");
        else snprintf(b[3], 32, "%.4f", r->bfMs);
        if (r->state) copyStr(b[4], 32, "-");
        else snprintf(b[4], 32, "%.1f%%", r->rate * 100.0);
        printCell(b[0], 4, 1);
        printCell(b[1], 12, 1);
        printCell(b[2], 12, 1);
        printCell(b[3], 20, 1);
        printCell(b[4], 13, 1);
        putchar('\n');
        fflush(stdout);
    }
    printRule(66);
    printf("  그리디: 한 번 고를 때 남은 작업 x AI를 훑고, 고르는 횟수는 총 단위 수 이하 -> 다항 시간\n");
    printf("  DP: O(n x U x W) -> n에 비례해 완만하게 증가\n");
    printf("  완전탐색: (작업, AI) 후보 쌍마다 0~단위 수를 모두 시도 -> 쌍이 늘면 지수적으로 증가\n");
    g_timeDone = 1;
}

// 메뉴 6: 검증 하위 메뉴
static void menuVerify(void)
{
    char buf[64];
    int c;
    printf("\n[검증]\n");
    printf("1. 무작위 비교 100회\n");
    printf("2. 동률 고정 테스트\n");
    printf("3. 반례\n");
    printf("4. 전부 실행\n");
    printf("5. DP 비교 (유계 배낭)\n");
    printf("6. 실행 시간 측정\n");
    printf("0. 돌아가기\n");
    if (!readInput("선택: ", buf, sizeof(buf))) return;
    if (!parseInt(buf, &c) || c < 0 || c > 6) {
        printf("0~6 사이의 숫자를 입력하세요.\n");
        return;
    }
    if (c == 1 || c == 4) verifyRandom(10);
    if (c == 2 || c == 4) verifyTie();
    if (c == 3 || c == 4) verifyCounter();
    if (c == 5 || c == 4) verifyDp(10);
    if (c == 6 || c == 4) verifyTime();
    if (c == 4) {
        int k, nOk = 0;
        for (k = 0; k < g_nTime; k++)
            if (g_timeRows[k].state == 0) nOk++;
        g_verified = 1;
        printf("\n[검증 요약] 무작위 평균 달성률 %.2f%%, 100%% 초과 %d건, 기본 모드 위반 %d건, 동률 A %s / B %s, 반례 %s\n", g_avgRate * 100.0,
               g_nOver, g_basicViol, g_tieOk[0] ? "O" : "X", g_tieOk[1] ? "O" : "X", g_counterOk ? "O" : "X");
        printf("            DP 순서 위반 %d건, 정수 그리디/DP 평균 %.2f%% (같음 %d/%d), 완전탐색 측정 n = 4~%d\n", g_dpViol, g_dpAvg * 100.0,
               g_dpEqual, N_TEST, nOk > 0 ? g_timeRows[nOk - 1].n : 0);
    } else if (c == 1) {
        g_verified = 1;
    }
}

// 메뉴 5: 기본 모드 (AI 하나 선택)
static void menuBasic(void)
{
    char buf[64], b[3][32];
    int c, i, t, n;
    printf("\n[기본 모드] 분할 배낭: AI 하나, 자원 하나, 소수 단위 배분\n");
    printf("1. 불러온 데이터로 실행 (AI 하나 선택)\n");
    printf("2. 예제로 실행 (손 계산 확인)\n");
    printf("0. 돌아가기\n");
    if (!readInput("선택: ", buf, sizeof(buf))) return;
    if (!parseInt(buf, &c) || c < 0 || c > 2) {
        printf("0~2 사이의 숫자를 입력하세요.\n");
        return;
    }
    if (c == 0) return;
    if (c == 2) {
        runExample();
        return;
    }
    if (!g_loaded) {
        printf("먼저 1번으로 데이터를 불러오세요.\n");
        return;
    }
    if (g_data.nTask == 0) {
        printf("작업이 없습니다. 먼저 3번에서 작업을 입력하세요.\n");
        return;
    }
    printf("\n[AI 선택] 자원은 주간 잔여 하나만 사용 (주간 한도가 없으면 세션 잔여)\n");
    printRule(60);
    printCell("#", 2, 1);
    printCell("ai_id", 15, 0);
    printCell("사용 자원", 10, 0);
    printCell("잔여", 8, 1);
    printCell("대상 작업 수", 12, 1);
    putchar('\n');
    printRule(60);
    for (i = 0; i < g_data.nAi; i++) {
        const AI *a = &g_data.ai[i];
        int side = sideOf(a);
        n = 0;
        for (t = 0; t < g_data.nTask; t++)
            if (isActive(&g_data, t) && candReasonM(&g_data, NULL, t, i, side) == R_NONE) n++;
        snprintf(b[0], 32, "%d", i + 1);
        fmtRes(side, sideLeft(a, side), b[1], 32);
        snprintf(b[2], 32, "%d", n);
        printCell(b[0], 2, 1);
        printCell(a->id, 15, 0);
        printCell(sideName(side), 10, 0);
        printCell(b[1], 8, 1);
        printCell(b[2], 12, 1);
        putchar('\n');
    }
    printRule(60);
    if (!readInput("AI 번호 (0 = 취소): ", buf, sizeof(buf))) return;
    if (!parseInt(buf, &c) || c < 0 || c > g_data.nAi) {
        printf("1~%d 사이의 번호를 입력하세요.\n", g_data.nAi);
        return;
    }
    if (c == 0) return;
    g_vRun = g_data;
    runBasic(&g_vRun, c - 1, &g_vRes, &g_basic);
    printf("\n===== 기본 모드 배분: %s (기준 시각 %s) =====\n", g_vRun.ai[c - 1].id, g_nowStr);
    printBasic(&g_vRun, &g_vRes, &g_basic);
    printf("\n(기본 모드는 비교용입니다. 7번 결과 저장에는 4번 현실 모드 결과가 저장됩니다.)\n");
}

// 1970-01-01 기준 일수 → 그레고리력 날짜 (daysFromCivil의 역)
static void civilFromDays(long long z, int *y, int *m, int *d)
{
    long long era, doe, yoe, doy, mp;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2 ? 1 : 0));
}

// 상대 분 → "YYYY-MM-DD HH:MM", TIME_NONE은 "-1"
static void fmtAbsTime(int rel, char *buf, size_t n)
{
    long long abs, days, mins;
    int y, m, d;
    if (rel == TIME_NONE) {
        copyStr(buf, n, "-1");
        return;
    }
    abs = g_baseAbs + rel;
    days = abs >= 0 ? abs / 1440 : -((-abs + 1439) / 1440);
    mins = abs - days * 1440;
    civilFromDays(days, &y, &m, &d);
    snprintf(buf, n, "%04d-%02d-%02d %02d:%02d", y, m, d, (int)(mins / 60), (int)(mins % 60));
}

// output 폴더에 UTF-8 BOM으로 새 CSV
static FILE *csvCreate(const char *name, char *path, size_t n)
{
    FILE *fp;
    snprintf(path, n, "output/%s", name);
    fp = fopen(path, "wb");
    if (fp != NULL) fputs("\xEF\xBB\xBF", fp);
    return fp;
}

// 쉼표·따옴표·개행이 있으면 따옴표로 감싸고 "는 ""로
static void csvField(FILE *fp, const char *s, int last)
{
    if (strpbrk(s, ",\"\r\n") != NULL) {
        fputc('"', fp);
        for (; *s; s++) {
            if (*s == '"') fputc('"', fp);
            fputc(*s, fp);
        }
        fputc('"', fp);
    } else {
        fputs(s, fp);
    }
    fputs(last ? "\r\n" : ",", fp);
}

// 수치 필드
static void csvNum(FILE *fp, double v, int last)
{
    char b[48];
    snprintf(b, sizeof(b), "%.10g", v);
    csvField(fp, b, last);
}

// 항목,값 한 행
static void csvRow2(FILE *fp, const char *k, const char *v)
{
    csvField(fp, k, 0);
    csvField(fp, v, 1);
}

// 한도 없는 쪽은 -1로 저장
static double leftOrNone(double limit, double left)
{
    return limit == -1.0 ? -1.0 : left;
}

// result_assign.csv
static int saveAssign(const Instance *in, const Result *res)
{
    char path[PATH_LEN];
    int i;
    FILE *fp = csvCreate("result_assign.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("작업명,배정AI,배분단위,배분후세션잔여,배분후주간잔여\r\n", fp);
    for (i = 0; i < res->n; i++) {
        const Assign *as = &res->a[i];
        const AI *ai = &in->ai[as->aiIdx];
        csvField(fp, in->task[as->taskIdx].name, 0);
        csvField(fp, ai->id, 0);
        csvNum(fp, as->amount, 0);
        csvNum(fp, leftOrNone(ai->sLimit, as->sAfter), 0);
        csvNum(fp, leftOrNone(ai->lLimit, as->lAfter), 1);
    }
    fclose(fp);
    return res->n;
}

// result_unassigned.csv
static int saveUnassigned(const Instance *in)
{
    char path[PATH_LEN];
    int t, n = 0;
    FILE *fp = csvCreate("result_unassigned.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("작업명,남은단위,이유\r\n", fp);
    for (t = 0; t < in->nTask; t++) {
        if (in->task[t].left <= EPS) continue;
        csvField(fp, in->task[t].name, 0);
        csvNum(fp, in->task[t].left, 0);
        csvField(fp, reasonText(in->task[t].reason), 1);
        n++;
    }
    fclose(fp);
    return n;
}

// result_tasks.csv
static int saveTasks(const Instance *in)
{
    char path[PATH_LEN], d[32];
    int t;
    FILE *fp = csvCreate("result_tasks.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("작업명,과목,유형,단위수,가치,마감,마감임박\r\n", fp);
    for (t = 0; t < in->nTask; t++) {
        const Task *tk = &in->task[t];
        fmtAbsTime(tk->deadline, d, sizeof(d));
        csvField(fp, tk->name, 0);
        csvField(fp, tk->subject, 0);
        csvField(fp, tk->typeCode, 0);
        csvNum(fp, tk->units, 0);
        csvNum(fp, tk->value, 0);
        csvField(fp, d, 0);
        csvField(fp, tk->urgent ? "예" : "아니오", 1);
    }
    fclose(fp);
    return in->nTask;
}

// result_quota.csv
static int saveQuota(const Instance *in)
{
    char path[PATH_LEN];
    int i;
    FILE *fp = csvCreate("result_quota.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("ai_id,배분전세션잔여,배분후세션잔여,배분전주간잔여,배분후주간잔여\r\n", fp);
    for (i = 0; i < in->nAi; i++) {
        const AI *a = &in->ai[i];
        csvField(fp, a->id, 0);
        csvNum(fp, leftOrNone(a->sLimit, a->sLeft0), 0);
        csvNum(fp, leftOrNone(a->sLimit, a->sLeft), 0);
        csvNum(fp, leftOrNone(a->lLimit, a->lLeft0), 0);
        csvNum(fp, leftOrNone(a->lLimit, a->lLeft), 1);
    }
    fclose(fp);
    return in->nAi;
}

// 백분율 문자열
static void fmtPct(double r, char *buf, size_t n)
{
    snprintf(buf, n, "%.2f%%", r * 100.0);
}

// result_verify.csv
static int saveVerify(void)
{
    char path[PATH_LEN], b[32];
    int i;
    FILE *fp = csvCreate("result_verify.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("테스트번호,그리디결과,마감무시결과,완전탐색결과,그리디달성률,마감무시달성률\r\n", fp);
    for (i = 0; i < g_nVerify; i++) {
        const Verify *v = &g_verify[i];
        csvNum(fp, v->no, 0);
        csvNum(fp, v->greedy, 0);
        csvNum(fp, v->ignore, 0);
        csvNum(fp, v->best, 0);
        fmtPct(v->rate, b, sizeof(b));
        csvField(fp, b, 0);
        fmtPct(v->rateIgnore, b, sizeof(b));
        csvField(fp, b, 1);
    }
    fclose(fp);
    return g_nVerify;
}

// result_summary.csv (배분 결과 + 검증 통계)
static int saveSummary(const Instance *in, const Result *res)
{
    char path[PATH_LEN], b[256];
    int i, t, nTaskAssigned = 0, nLeft = 0, nAiUsed = 0, rows = 0;
    FILE *fp = csvCreate("result_summary.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    for (t = 0; t < in->nTask; t++) {
        int hit = 0;
        for (i = 0; i < res->n; i++)
            if (res->a[i].taskIdx == t) hit = 1;
        nTaskAssigned += hit;
        if (in->task[t].left > EPS) nLeft++;
    }
    for (t = 0; t < in->nAi; t++) {
        int hit = 0;
        for (i = 0; i < res->n; i++)
            if (res->a[i].aiIdx == t) hit = 1;
        nAiUsed += hit;
    }
    fputs("항목,값\r\n", fp);
    csvRow2(fp, "기준 시각", g_nowStr), rows++;
    csvRow2(fp, "데이터 폴더", g_dataDir), rows++;
    snprintf(b, sizeof(b), "%.10g", res->totalValue);
    csvRow2(fp, "총가치", b), rows++;
    snprintf(b, sizeof(b), "%d", nTaskAssigned);
    csvRow2(fp, "배분 작업 수", b), rows++;
    snprintf(b, sizeof(b), "%d", nLeft);
    csvRow2(fp, "미처리 작업 수", b), rows++;
    snprintf(b, sizeof(b), "%d", nAiUsed);
    csvRow2(fp, "사용 AI 수", b), rows++;
    if (g_randDone) {
        snprintf(b, sizeof(b), "%d", g_nVerify);
        csvRow2(fp, "테스트 입력 수", b), rows++;
        fmtPct(g_avgRate, b, sizeof(b));
        csvRow2(fp, "무작위 평균 달성률(그리디)", b), rows++;
        fmtPct(g_avgIgn, b, sizeof(b));
        csvRow2(fp, "무작위 평균 달성률(마감무시)", b), rows++;
        fmtPct(g_minRate, b, sizeof(b));
        csvRow2(fp, "무작위 최소 달성률(그리디)", b), rows++;
        fmtPct(g_minIgn, b, sizeof(b));
        csvRow2(fp, "무작위 최소 달성률(마감무시)", b), rows++;
        fmtPct(g_matchRate, b, sizeof(b));
        csvRow2(fp, "일치율(그리디 100% 비율)", b), rows++;
        fmtPct((double)g_n100Ign / N_TEST, b, sizeof(b));
        csvRow2(fp, "일치율(마감무시 100% 비율)", b), rows++;
        snprintf(b, sizeof(b), "%d", g_nOver + g_nOverIgn);
        csvRow2(fp, "100% 초과 개수", b), rows++;
        snprintf(b, sizeof(b), "%d", g_basicViol);
        csvRow2(fp, "기본 모드 위반 수", b), rows++;
        snprintf(b, sizeof(b), "%d", g_causeDl);
        csvRow2(fp, "미달 원인: 마감 우선", b), rows++;
        snprintf(b, sizeof(b), "%d", g_causeInt);
        csvRow2(fp, "미달 원인: 정수·순서", b), rows++;
        snprintf(b, sizeof(b), "%d", g_causeEtc);
        csvRow2(fp, "미달 원인: 기타", b), rows++;
    } else {
        csvRow2(fp, "무작위 비교", "미실행"), rows++;
    }
    if (g_tieDone) {
        csvRow2(fp, "동률 A", g_tieOk[0] ? "O" : "X"), rows++;
        csvRow2(fp, "동률 B", g_tieOk[1] ? "O" : "X"), rows++;
    } else {
        csvRow2(fp, "동률 테스트", "미실행"), rows++;
    }
    if (g_counterDone) {
        snprintf(b, sizeof(b), "%s (현실 모드 합계 %g, 놓친 임박 %d / 마감 무시 합계 %g, 놓친 임박 %d)", g_counterOk ? "O" : "X", g_cntReal[2],
                 g_cntMissReal, g_cntIgn[2], g_cntMissIgn);
        csvRow2(fp, "반례 결과", b), rows++;
        csvRow2(fp, "반례 설명", g_counterText), rows++;
    } else {
        csvRow2(fp, "반례", "미실행"), rows++;
    }
    fclose(fp);
    return rows;
}

// input_quota.csv: 이번 배분에 쓴 잔여·reset (ai.csv 열 이름)
static int saveInputQuota(const Instance *in)
{
    char path[PATH_LEN], d[32];
    int i;
    FILE *fp = csvCreate("input_quota.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("ai_id,short_limit,short_left,short_window,short_reset,long_limit,long_left,long_window,long_reset\r\n", fp);
    for (i = 0; i < in->nAi; i++) {
        const AI *a = &in->ai[i];
        csvField(fp, a->id, 0);
        csvNum(fp, a->sLimit, 0);
        csvNum(fp, leftOrNone(a->sLimit, a->sLeft0), 0);
        csvField(fp, a->sLimit == -1.0 ? "-" : a->sWindow, 0);
        fmtAbsTime(a->sLimit == -1.0 ? TIME_NONE : a->sReset, d, sizeof(d));
        csvField(fp, d, 0);
        csvNum(fp, a->lLimit, 0);
        csvNum(fp, leftOrNone(a->lLimit, a->lLeft0), 0);
        csvField(fp, a->lLimit == -1.0 ? "-" : a->lWindow, 0);
        fmtAbsTime(a->lLimit == -1.0 ? TIME_NONE : a->lReset, d, sizeof(d));
        csvField(fp, d, 1);
    }
    fclose(fp);
    return in->nAi;
}

// input_tasks.csv: 이번 배분에 쓴 작업 (tasks.csv 형식)
static int saveInputTasks(const Instance *in)
{
    char path[PATH_LEN], d[32];
    int t;
    FILE *fp = csvCreate("input_tasks.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("task_id,name,subject,type_code,units,value,deadline\r\n", fp);
    for (t = 0; t < in->nTask; t++) {
        const Task *tk = &in->task[t];
        fmtAbsTime(tk->deadline, d, sizeof(d));
        csvField(fp, tk->id, 0);
        csvField(fp, tk->name, 0);
        csvField(fp, tk->subject, 0);
        csvField(fp, tk->typeCode, 0);
        csvNum(fp, tk->units, 0);
        csvNum(fp, tk->value, 0);
        csvField(fp, d, 1);
    }
    fclose(fp);
    return in->nTask;
}

// result_dp.csv
static int saveDp(void)
{
    char path[PATH_LEN], b[32];
    int i;
    FILE *fp = csvCreate("result_dp.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("테스트번호,작업수,자원,분할그리디,DP최적,정수그리디,정수그리디/DP,순서성립\r\n", fp);
    for (i = 0; i < N_TEST; i++) {
        const DpRow *r = &g_dpRows[i];
        csvNum(fp, r->no, 0);
        csvNum(fp, r->n, 0);
        csvNum(fp, r->W, 0);
        csvNum(fp, r->frac, 0);
        csvNum(fp, r->dp, 0);
        csvNum(fp, r->intg, 0);
        fmtPct(r->rate, b, sizeof(b));
        csvField(fp, b, 0);
        csvField(fp, r->ok ? "O" : "X", 1);
    }
    fclose(fp);
    return N_TEST;
}

// result_time.csv
static int saveTime(void)
{
    char path[PATH_LEN], b[32];
    int i;
    FILE *fp = csvCreate("result_time.csv", path, sizeof(path));
    if (fp == NULL) return -1;
    fputs("n,그리디ms,DPms,완전탐색ms,그리디달성률\r\n", fp);
    for (i = 0; i < g_nTime; i++) {
        const TimeRow *r = &g_timeRows[i];
        csvNum(fp, r->n, 0);
        csvNum(fp, r->greedyMs, 0);
        csvNum(fp, r->dpMs, 0);
        if (r->state) csvField(fp, "시간 초과", 0);
        else csvNum(fp, r->bfMs, 0);
        if (r->state) csvField(fp, "-", 1);
        else {
            fmtPct(r->rate, b, sizeof(b));
            csvField(fp, b, 1);
        }
    }
    fclose(fp);
    return g_nTime;
}

// 저장 결과 한 줄
static void reportSave(const char *name, int rows)
{
    printCell(name, 24, 0);
    if (rows < 0) printf("저장 실패 (output 폴더가 있는지 확인하세요)\n");
    else printf("%4d행 (헤더 제외)\n", rows);
}

// 메뉴 7: 결과·입력값·검증 CSV 저장
static void menuSave(void)
{
    if (!g_loaded) {
        printf("먼저 1번으로 데이터를 불러오세요.\n");
        return;
    }
    if (!g_assigned) {
        printf("먼저 4번으로 배분을 실행하세요. (입력을 바꾼 뒤에는 다시 실행해야 합니다)\n");
        return;
    }
    printf("\n[결과 저장] output 폴더, UTF-8 (BOM)\n");
    printRule(50);
    reportSave("result_assign.csv", saveAssign(&g_work, &g_result));
    reportSave("result_unassigned.csv", saveUnassigned(&g_work));
    reportSave("result_tasks.csv", saveTasks(&g_work));
    reportSave("result_quota.csv", saveQuota(&g_work));
    reportSave("input_quota.csv", saveInputQuota(&g_work));
    reportSave("input_tasks.csv", saveInputTasks(&g_work));
    if (g_randDone) reportSave("result_verify.csv", saveVerify());
    else {
        printCell("result_verify.csv", 24, 0);
        printf("건너뜀 (6번 검증의 무작위 비교를 아직 실행하지 않음)\n");
    }
    if (g_dpDone) reportSave("result_dp.csv", saveDp());
    else {
        printCell("result_dp.csv", 24, 0);
        printf("건너뜀 (6번 검증의 DP 비교를 아직 실행하지 않음)\n");
    }
    if (g_timeDone) reportSave("result_time.csv", saveTime());
    else {
        printCell("result_time.csv", 24, 0);
        printf("건너뜀 (6번 검증의 실행 시간 측정을 아직 실행하지 않음)\n");
    }
    reportSave("result_summary.csv", saveSummary(&g_work, &g_result));
    printRule(50);
}

#define MAX_UNITS 20

// y/n 입력, 틀리면 다시 물음
static int askYesNo(const char *prompt, int *yes)
{
    char buf[64];
    for (;;) {
        if (!readInput(prompt, buf, sizeof(buf))) return 0;
        if (strcmp(buf, "y") == 0 || strcmp(buf, "Y") == 0) {
            *yes = 1;
            return 1;
        }
        if (strcmp(buf, "n") == 0 || strcmp(buf, "N") == 0) {
            *yes = 0;
            return 1;
        }
        printf("  y 또는 n을 입력하세요.\n");
    }
}

// 숫자 입력: 범위·정수 검사, Enter면 기본값
static int askNumber(const char *prompt, double lo, double hi, int integer, int hasDef, double def, double *out)
{
    char buf[64];
    double v;
    for (;;) {
        if (!readInput(prompt, buf, sizeof(buf))) return 0;
        if (buf[0] == '\0' && hasDef) {
            *out = def;
            return 1;
        }
        if (!parseNum(buf, &v)) printf("  숫자를 입력하세요.\n");
        else if (integer && v != floor(v)) printf("  정수로 입력하세요.\n");
        else if (v < lo || v > hi) printf("  %g~%g 사이로 입력하세요.\n", lo, hi);
        else {
            *out = v;
            return 1;
        }
    }
}

// 시각 입력: 기준 시각 이후, hi가 있으면 기준 시각 + 주기 이하
static int askTime(const char *prompt, int hi, int hasDef, int def, int *out)
{
    char buf[64], lim[24];
    long long abs, rel;
    for (;;) {
        if (!readInput(prompt, buf, sizeof(buf))) return 0;
        if (buf[0] == '\0' && hasDef) {
            *out = def;
            return 1;
        }
        if (!parseAbsTime(buf, &abs)) {
            printf("  YYYY-MM-DD HH:MM 형식으로 입력하세요. (예: 2026-12-03 18:00)\n");
            continue;
        }
        rel = abs - g_baseAbs;
        if (rel <= 0) {
            printf("  기준 시각(%s)보다 뒤여야 합니다.\n", g_nowStr);
            continue;
        }
        if (hi != TIME_NONE && rel > hi) {
            fmtAbsTime(hi, lim, sizeof(lim));
            printf("  기준 시각 + 주기(%s)보다 늦을 수 없습니다.\n", lim);
            continue;
        }
        *out = (int)rel;
        return 1;
    }
}

// 비어 있지 않고 길이 제한 안의 문자열 입력
static int askText(const char *prompt, char *dst, size_t size)
{
    char buf[256];
    for (;;) {
        if (!readInput(prompt, buf, sizeof(buf))) return 0;
        if (buf[0] == '\0') printf("  비워 둘 수 없습니다.\n");
        else if (strlen(buf) >= size) printf("  너무 깁니다. 최대 %d바이트 (한글 1자 = 3바이트)\n", (int)size - 1);
        else {
            copyStr(dst, size, buf);
            return 1;
        }
    }
}

// 데모 잔여 한 줄 (-1 = 해당 없음)
typedef struct {
    const char *id;
    double s, l;
} DemoQuota;

// 발표용 데모: claude 세션·gemini 0, gpt 주간 4 → urgent와 quota 부족이 나오는 값
static const DemoQuota DEMO_QUOTA[] = {
    { "claude_paid", 0, 40 },
    { "gpt_paid", -1, 4 },
    { "gemini_school", 0, -1 },
    { "liner_free", -1, 0 },
    { "perplexity_free", 1, -1 },
    { "manus_free", 300, -1 },
    { "canva_free", -1, 15 },
};

// y(전부 최대치) / n(직접 입력) / d(데모 값) 선택
static int askQuotaMode(int *mode)
{
    char buf[64];
    for (;;) {
        if (!readInput("전부 최대치로 할까요? (y = 전부 최대치 / n = 직접 입력 / d = 데모 값): ", buf, sizeof(buf))) return 0;
        if (buf[0] != '\0' && buf[1] == '\0' && strchr("yYnNdD", buf[0]) != NULL) {
            *mode = buf[0] | 0x20;
            return 1;
        }
        printf("  y, n, d 중 하나를 입력하세요.\n");
    }
}

// 전부 최대치로 둔 뒤 데모 값 적용 (한도를 넘으면 한도로), reset은 기본값
static void applyDemoQuota(AI *list, int n)
{
    int i, k;
    for (i = 0; i < n; i++) {
        AI *a = &list[i];
        setQuotaMax(a);
        for (k = 0; k < (int)(sizeof(DEMO_QUOTA) / sizeof(DEMO_QUOTA[0])); k++) {
            const DemoQuota *d = &DEMO_QUOTA[k];
            if (strcmp(a->id, d->id) != 0) continue;
            if (a->sLimit >= 0 && d->s >= 0) setQuota(a, 0, d->s < a->sLimit ? d->s : a->sLimit, a->sReset);
            if (a->lLimit >= 0 && d->l >= 0) setQuota(a, 1, d->l < a->lLimit ? d->l : a->lLimit, a->lReset);
        }
    }
}

// 메뉴 2: 잔여·reset 입력 (복사본에 받고 끝까지 입력되면 반영)
static void menuQuota(void)
{
    static AI tmp[MAX_AI];
    char prompt[256], def[24];
    int i, side, mode, rel;
    double v;
    if (!g_loaded) {
        printf("먼저 1번으로 데이터를 불러오세요.\n");
        return;
    }
    if (!askQuotaMode(&mode)) return;
    memcpy(tmp, g_data.ai, sizeof(AI) * (size_t)g_data.nAi);
    if (mode == 'y') {
        for (i = 0; i < g_data.nAi; i++) setQuotaMax(&tmp[i]);
    } else if (mode == 'd') {
        applyDemoQuota(tmp, g_data.nAi);
        printf("데모 값을 넣었습니다. 재설정은 모두 기본값(기준 시각 + 주기)입니다.\n");
    } else {
        printf("한도가 있는 쪽만 묻습니다. Enter = 괄호 안 기본값\n");
        for (i = 0; i < g_data.nAi; i++) {
            AI *a = &tmp[i];
            // measure B(회 단위)는 잔여도 정수만 허용
            int integer = strcmp(a->measure, "B") == 0;
            for (side = 0; side < 2; side++) {
                double limit = side ? a->lLimit : a->sLimit;
                if (limit < 0) continue;
                snprintf(prompt, sizeof(prompt), "%s %s 잔여 (0~%g%s, Enter=%g): ", a->id, side ? "주간" : "세션", limit,
                         integer ? " 정수" : "", limit);
                // 잔여 검사: 0~한도, Enter면 한도
                if (!askNumber(prompt, 0, limit, integer, 1, limit, &v)) return;
                rel = defaultReset(a, side);
                if (rel == TIME_NONE) {
                    snprintf(prompt, sizeof(prompt), "  다음 재설정 (YYYY-MM-DD HH:MM, Enter=모름): ");
                } else {
                    fmtAbsTime(rel, def, sizeof(def));
                    snprintf(prompt, sizeof(prompt), "  다음 재설정 (YYYY-MM-DD HH:MM, Enter=기준시각+%s=%s): ", side ? a->lWindow : a->sWindow, def);
                }
                // reset 검사: 기준 시각 이후 ~ 기준 시각 + 주기, Enter면 기준 시각 + 주기
                if (!askTime(prompt, rel, 1, rel, &rel)) return;
                setQuota(a, side, v, rel);
            }
        }
    }
    memcpy(g_data.ai, tmp, sizeof(AI) * (size_t)g_data.nAi);
    g_quotaSet = 1;
    g_assigned = 0;
    printf("잔여량을 반영했습니다. (메모리에만 반영, data 폴더의 CSV는 그대로)\n");
    printAiTable(&g_data);
}

// 쓰이지 않은 가장 작은 T01, T02 ... id
static void nextTaskId(char *id, size_t n)
{
    int k, t, used;
    for (k = 1; k < 1000; k++) {
        snprintf(id, n, "T%02d", k);
        used = 0;
        for (t = 0; t < g_data.nTask; t++)
            if (strcmp(g_data.task[t].id, id) == 0) used = 1;
        if (!used) return;
    }
}

// tasks.csv의 예시 작업으로 목록 교체
static void loadExampleTasks(void)
{
    int yes, n;
    char prompt[160];
    if (g_data.nTask > 0) {
        snprintf(prompt, sizeof(prompt), "지금 작업 %d개를 지우고 예시 작업으로 바꿉니다. 계속할까요? (y/n): ", g_data.nTask);
        if (!askYesNo(prompt, &yes) || !yes) return;
    }
    g_tmp = g_data;
    g_tmp.nTask = 0;
    g_warn = 0;
    n = loadTasks(g_dataDir, &g_tmp);
    if (n < 0) {
        printf("불러오기 실패: 작업 목록은 그대로입니다.\n");
        return;
    }
    g_data = g_tmp;
    g_assigned = 0;
    printf("예시 작업 %d개를 불러왔습니다. (%s/tasks.csv, 경고 %d건)\n", n, g_dataDir, g_warn);
    printTaskTable(&g_data);
}

// 작업 직접 추가: 작업명 → 과목 → 유형 → 단위 수 → 중요도 → 마감
static void addTask(void)
{
    Task t;
    char prompt[160];
    double v;
    int i, rel;
    const TaskType *ty;
    if (g_data.nTask >= MAX_TASK) {
        printf("작업은 최대 %d개까지입니다.\n", MAX_TASK);
        return;
    }
    memset(&t, 0, sizeof(t));
    // 작업명·과목: 비어 있지 않고 구조체 크기 안 (한글 1자 = 3바이트)
    if (!askText("작업명: ", t.name, sizeof(t.name))) return;
    if (!askText("과목: ", t.subject, sizeof(t.subject))) return;
    printf("유형 (괄호 = 1단위 기준)\n");
    for (i = 0; i < g_data.nType; i++) printf("  %d %s (%s)\n", i + 1, g_data.type[i].name, g_data.type[i].unit);
    snprintf(prompt, sizeof(prompt), "유형 번호 (1~%d): ", g_data.nType);
    if (!askNumber(prompt, 1, g_data.nType, 1, 0, 0, &v)) return;
    t.typeIdx = (int)v - 1;
    ty = &g_data.type[t.typeIdx];
    copyStr(t.typeCode, sizeof(t.typeCode), ty->code);
    snprintf(prompt, sizeof(prompt), "단위 수 (1~%d, 1단위 = %s): ", MAX_UNITS, ty->unit);
    // 단위 수: 1~MAX_UNITS 정수
    if (!askNumber(prompt, 1, MAX_UNITS, 1, 0, 0, &v)) return;
    t.units = (int)v;
    // 중요도(value): 1~5 정수
    if (!askNumber("중요도 (1~5): ", 1, 5, 1, 0, 0, &v)) return;
    t.value = v;
    // 마감: 기준 시각 이후, 상한 없음
    if (!askTime("마감 (YYYY-MM-DD HH:MM): ", TIME_NONE, 0, 0, &rel)) return;
    t.deadline = rel;
    fmtAbsTime(rel, t.deadlineStr, sizeof(t.deadlineStr));
    nextTaskId(t.id, sizeof(t.id));
    t.left = t.units;
    t.reason = R_NONE;
    g_data.task[g_data.nTask++] = t;
    g_assigned = 0;
    printf("추가했습니다: %s %s (%s, %s %d단위, 중요도 %g, 마감 %s)\n", t.id, t.name, t.subject, ty->name, t.units, t.value, t.deadlineStr);
}

// 작업 하나 삭제
static void deleteTask(void)
{
    char prompt[64];
    double v;
    int i, k;
    if (g_data.nTask == 0) {
        printf("작업이 없습니다.\n");
        return;
    }
    printTaskTable(&g_data);
    snprintf(prompt, sizeof(prompt), "삭제할 번호 (1~%d, 0=취소): ", g_data.nTask);
    if (!askNumber(prompt, 0, g_data.nTask, 1, 0, 0, &v) || v == 0) return;
    k = (int)v - 1;
    printf("삭제했습니다: %s %s\n", g_data.task[k].id, g_data.task[k].name);
    for (i = k; i < g_data.nTask - 1; i++) g_data.task[i] = g_data.task[i + 1];
    g_data.nTask--;
    g_assigned = 0;
}

// 작업 전부 삭제
static void clearTasks(void)
{
    char prompt[64];
    int yes;
    if (g_data.nTask == 0) {
        printf("작업이 없습니다.\n");
        return;
    }
    snprintf(prompt, sizeof(prompt), "작업 %d개를 전부 지울까요? (y/n): ", g_data.nTask);
    if (!askYesNo(prompt, &yes) || !yes) return;
    g_data.nTask = 0;
    g_assigned = 0;
    printf("작업을 모두 지웠습니다.\n");
}

// 메뉴 3: 작업 입력 하위 메뉴
static void menuTasks(void)
{
    char buf[64];
    int c;
    if (!g_loaded) {
        printf("먼저 1번으로 데이터를 불러오세요.\n");
        return;
    }
    for (;;) {
        printf("\n[작업 입력] 현재 작업 %d개\n", g_data.nTask);
        printf("1) 예시 작업 불러오기 (tasks.csv)\n");
        printf("2) 직접 추가\n");
        printf("3) 목록 보기\n");
        printf("4) 하나 삭제\n");
        printf("5) 전부 지우기\n");
        printf("0) 돌아가기\n");
        if (!readInput("선택: ", buf, sizeof(buf))) return;
        if (!parseInt(buf, &c) || c < 0 || c > 5) {
            printf("0~5 사이의 숫자를 입력하세요.\n");
            continue;
        }
        switch (c) {
        case 0: return;
        case 1: loadExampleTasks(); break;
        case 2: addTask(); break;
        case 3:
            if (g_data.nTask == 0) printf("  (작업 없음)\n");
            else printTaskTable(&g_data);
            break;
        case 4: deleteTask(); break;
        default: clearTasks(); break;
        }
    }
}

// 메인 메뉴
static void printMenu(void)
{
    printf("\n===== AI 사용 한도 기반 과제 작업 배분 =====\n");
    printf("기준 시각: %s | 데이터: %s | 잔여량: %s | 작업: %d개\n", g_nowStr, g_loaded ? g_dataDir : "불러오지 않음",
           !g_loaded ? "-" : g_quotaSet ? "입력함" : "최대치(기본)", g_data.nTask);
    printf("1. 데이터 불러오기\n");
    printf("2. 잔여량 입력\n");
    printf("3. 작업 입력\n");
    printf("4. 배분 실행 (현실 모드)\n");
    printf("5. 기본 모드\n");
    printf("6. 검증\n");
    printf("7. 결과 저장\n");
    printf("0. 종료\n");
}

// 웹(WebAssembly) 전용 구역: emcc로 빌드할 때만 들어가고 VS 콘솔 빌드에서는 빠짐
// JS(ui/worker.js)가 web_* 함수를 문자열 인자로 부르고, malloc한 JSON 문자열을 받아 web_free로 해제
#ifdef __EMSCRIPTEN__
#include <emscripten.h>

// web_load가 CSV를 쓰는 메모리 파일 시스템 폴더
#define WEB_DIR "/tmp"
// 입력 JSON 객체 하나의 최대 키 수와 값 길이
#define WJ_KEYS 12
#define WJ_VAL 192

// 출력 JSON을 이어 붙이는 늘어나는 버퍼
typedef struct {
    char *p;
    size_t n, cap;
} JBuf;

// 입력 JSON 객체 하나 (키·값 문자열)
typedef struct {
    int n;
    char key[WJ_KEYS][24];
    char val[WJ_KEYS][WJ_VAL];
    int isStr[WJ_KEYS];
} WObj;

// 파싱한 잔여량·작업 입력, 마지막 web_run 성공 여부
static WObj g_wQuota[MAX_AI * 2];
static WObj g_wTask[MAX_TASK + 1];
static int g_wRun;

// 버퍼 끝에 printf, 모자라면 두 배로 늘림
static void jbf(JBuf *b, const char *fmt, ...)
{
    va_list ap;
    int len;
    va_start(ap, fmt);
    len = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (len < 0) return;
    if (b->n + (size_t)len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        char *np;
        while (b->n + (size_t)len + 1 > cap) cap *= 2;
        np = (char *)realloc(b->p, cap);
        if (np == NULL) return;
        b->p = np;
        b->cap = cap;
    }
    va_start(ap, fmt);
    vsnprintf(b->p + b->n, (size_t)len + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)len;
}

// JSON 문자열로 출력 (따옴표·역슬래시·제어 문자 escape)
static void jbStr(JBuf *b, const char *s)
{
    const char *run = s;
    jbf(b, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\' || c < 0x20) {
            if (s > run) jbf(b, "%.*s", (int)(s - run), run);
            if (c == '"') jbf(b, "\\\"");
            else if (c == '\\') jbf(b, "\\\\");
            else if (c == '\n') jbf(b, "\\n");
            else if (c == '\r') jbf(b, "\\r");
            else if (c == '\t') jbf(b, "\\t");
            else jbf(b, "\\u%04x", c);
            run = s + 1;
        }
    }
    if (s > run) jbf(b, "%.*s", (int)(s - run), run);
    jbf(b, "\"");
}

// "key": 출력, 첫 항목이 아니면 앞에 쉼표
static void jbKey(JBuf *b, int first, const char *key)
{
    if (!first) jbf(b, ",");
    jbStr(b, key);
    jbf(b, ":");
}

// 키 + 문자열 값
static void jbKS(JBuf *b, int first, const char *key, const char *val)
{
    jbKey(b, first, key);
    jbStr(b, val);
}

// 키 + 숫자 값 (%.10g)
static void jbKN(JBuf *b, int first, const char *key, double v)
{
    jbKey(b, first, key);
    jbf(b, "%.10g", v);
}

// 키 + true/false
static void jbKB(JBuf *b, int first, const char *key, int v)
{
    jbKey(b, first, key);
    jbf(b, v ? "true" : "false");
}

// 완성된 JSON 반환 (비었으면 {})
static char *jbDone(JBuf *b)
{
    if (b->p == NULL) {
        b->p = (char *)malloc(3);
        if (b->p != NULL) strcpy(b->p, "{}");
    }
    return b->p;
}

// {"ok":false,"message":...} 오류 JSON
static char *webError(const char *msg)
{
    JBuf b = { 0 };
    jbf(&b, "{");
    jbKB(&b, 1, "ok", 0);
    jbKS(&b, 0, "message", msg);
    jbf(&b, "}");
    return jbDone(&b);
}

// %g 문자열 (콘솔 표와 같은 표기), 순환 버퍼 16개
static const char *fmtG(double v)
{
    static char buf[16][48];
    static int k;
    k = (k + 1) % 16;
    snprintf(buf[k], sizeof(buf[k]), "%g", v);
    return buf[k];
}

// JSON 공백 건너뜀
static const char *wjSpace(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

// 코드포인트를 UTF-8로 써 넣음 (\uXXXX 처리용)
static int wjPut(char *out, size_t size, size_t *k, unsigned cp)
{
    unsigned char t[4];
    int n, i;
    if (cp < 0x80) {
        t[0] = (unsigned char)cp;
        n = 1;
    } else if (cp < 0x800) {
        t[0] = (unsigned char)(0xC0 | (cp >> 6));
        t[1] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 2;
    } else {
        t[0] = (unsigned char)(0xE0 | (cp >> 12));
        t[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        t[2] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 3;
    }
    if (*k + (size_t)n >= size) return 0;
    for (i = 0; i < n; i++) out[(*k)++] = (char)t[i];
    return 1;
}

// JSON 문자열 하나 읽기, 길이를 넘으면 실패(NULL)
static const char *wjString(const char *p, char *out, size_t size)
{
    size_t k = 0;
    if (*p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        unsigned cp = (unsigned char)*p++;
        if (cp == '\\') {
            char c = *p++;
            if (c == 'n') cp = '\n';
            else if (c == 't') cp = '\t';
            else if (c == 'r') cp = '\r';
            else if (c == 'b') cp = '\b';
            else if (c == 'f') cp = '\f';
            else if (c == 'u') {
                char hex[5];
                if (!p[0] || !p[1] || !p[2] || !p[3]) return NULL;
                memcpy(hex, p, 4);
                hex[4] = '\0';
                cp = (unsigned)strtoul(hex, NULL, 16);
                p += 4;
                if (!wjPut(out, size, &k, cp)) return NULL;
                continue;
            } else if (c == '\0') return NULL;
            else cp = (unsigned char)c;
        }
        if (k + 1 >= size) return NULL;
        out[k++] = (char)cp;
    }
    if (*p != '"') return NULL;
    out[k] = '\0';
    return p + 1;
}

// 입력 JSON 파싱: 평평한 객체의 배열 [{"키":값, ...}]만 지원
static int wjParse(const char *s, WObj *objs, int max, int *count)
{
    const char *p = wjSpace(s);
    *count = 0;
    if (*p != '[') return 0;
    p = wjSpace(p + 1);
    if (*p == ']') return 1;
    for (;;) {
        WObj *o;
        if (*count >= max || *p != '{') return 0;
        o = &objs[(*count)++];
        memset(o, 0, sizeof(*o));
        p = wjSpace(p + 1);
        while (*p != '}') {
            if (o->n >= WJ_KEYS) return 0;
            p = wjString(p, o->key[o->n], sizeof(o->key[0]));
            if (p == NULL) return 0;
            p = wjSpace(p);
            if (*p != ':') return 0;
            p = wjSpace(p + 1);
            if (*p == '"') {
                p = wjString(p, o->val[o->n], sizeof(o->val[0]));
                if (p == NULL) return 0;
                o->isStr[o->n] = 1;
            } else {
                size_t k = 0;
                while (*p && *p != ',' && *p != '}' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
                    if (k + 1 >= sizeof(o->val[0])) return 0;
                    o->val[o->n][k++] = *p++;
                }
                o->val[o->n][k] = '\0';
                if (k == 0) return 0;
            }
            o->n++;
            p = wjSpace(p);
            if (*p == ',') p = wjSpace(p + 1);
            else if (*p != '}') return 0;
        }
        p = wjSpace(p + 1);
        if (*p == ']') return 1;
        if (*p != ',') return 0;
        p = wjSpace(p + 1);
    }
}

// 키의 값, 없거나 null이면 NULL
static const char *wjGet(const WObj *o, const char *key)
{
    int i;
    for (i = 0; i < o->n; i++)
        if (strcmp(o->key[i], key) == 0) {
            if (!o->isStr[i] && strcmp(o->val[i], "null") == 0) return NULL;
            return o->val[i];
        }
    return NULL;
}

// CSV 문자열을 메모리 파일로 써서 콘솔과 같은 loadAll로 읽게 함
static int webWrite(const char *name, const char *text)
{
    char path[PATH_LEN];
    FILE *fp;
    snprintf(path, sizeof(path), "%s/%s", WEB_DIR, name);
    fp = fopen(path, "wb");
    if (fp == NULL) return 0;
    fputs(text, fp);
    fclose(fp);
    return 1;
}

// 입력 오류 하나 추가: scope(now/ai/task), id, field, message → 화면에서 그 칸 옆에 표시
static void webErr(JBuf *e, int *n, const char *scope, const char *id, const char *field, const char *msg)
{
    jbf(e, *n ? ",{" : "{");
    jbKS(e, 1, "scope", scope);
    jbKS(e, 0, "id", id);
    jbKS(e, 0, "field", field);
    jbKS(e, 0, "message", msg);
    jbf(e, "}");
    (*n)++;
}

// 웹 진입점: ai/types/profiles CSV 문자열 → 고정 데이터 불러오기
// 출력 JSON: ok, warnings, ai(한도·주기·데모 잔여), types, profiles
EMSCRIPTEN_KEEPALIVE char *web_load(const char *aiCsv, const char *typesCsv, const char *profilesCsv)
{
    JBuf b = { 0 };
    int i, j;
    if (g_baseAbs == 0 && parseAbsTime(DEFAULT_NOW, &g_baseAbs)) copyStr(g_nowStr, sizeof(g_nowStr), DEFAULT_NOW);
    if (!webWrite("ai.csv", aiCsv) || !webWrite("types.csv", typesCsv) || !webWrite("profiles.csv", profilesCsv))
        return webError("데이터를 메모리에 쓸 수 없습니다.");
    if (!loadAll(WEB_DIR)) return webError("불러오기 실패: CSV 형식을 확인하세요.");
    copyStr(g_dataDir, sizeof(g_dataDir), "ui/data");
    g_wRun = 0;
    jbf(&b, "{");
    jbKB(&b, 1, "ok", 1);
    jbKN(&b, 0, "warnings", g_warn);
    jbKey(&b, 0, "ai");
    jbf(&b, "[");
    for (i = 0; i < g_data.nAi; i++) {
        const AI *a = &g_data.ai[i];
        AI demo = *a;
        // 데모 값은 C의 DEMO_QUOTA를 그대로 화면에 넘김
        applyDemoQuota(&demo, 1);
        jbf(&b, i ? ",{" : "{");
        jbKS(&b, 1, "id", a->id);
        jbKS(&b, 0, "service", a->service);
        jbKS(&b, 0, "plan", a->plan);
        jbKS(&b, 0, "model", a->model);
        jbKS(&b, 0, "measure", a->measure);
        jbKS(&b, 0, "unit", a->unit);
        jbKS(&b, 0, "note", a->note);
        jbKN(&b, 0, "sLimit", a->sLimit);
        jbKN(&b, 0, "lLimit", a->lLimit);
        jbKS(&b, 0, "sWindow", a->sWindow);
        jbKS(&b, 0, "lWindow", a->lWindow);
        jbKN(&b, 0, "demoS", demo.sLeft);
        jbKN(&b, 0, "demoL", demo.lLeft);
        jbf(&b, "}");
    }
    jbf(&b, "]");
    jbKey(&b, 0, "types");
    jbf(&b, "[");
    for (i = 0; i < g_data.nType; i++) {
        jbf(&b, i ? ",{" : "{");
        jbKS(&b, 1, "code", g_data.type[i].code);
        jbKS(&b, 0, "name", g_data.type[i].name);
        jbKS(&b, 0, "unit", g_data.type[i].unit);
        jbf(&b, "}");
    }
    jbf(&b, "]");
    jbKey(&b, 0, "profiles");
    jbf(&b, "[");
    for (i = 0; i < g_data.nType; i++)
        for (j = 0; j < g_data.nAi; j++) {
            const Profile *p = &g_data.prof[i][j];
            if (p->grade < 0) continue;
            jbf(&b, b.p[b.n - 1] == '[' ? "{" : ",{");
            jbKS(&b, 1, "type", g_data.type[i].code);
            jbKS(&b, 0, "ai", g_data.ai[j].id);
            jbKN(&b, 0, "grade", p->grade);
            jbKN(&b, 0, "sCost", p->sCost);
            jbKN(&b, 0, "lCost", p->lCost);
            jbf(&b, "}");
        }
    jbf(&b, "]}");
    return jbDone(&b);
}

// 잔여량 입력 검사 후 반영: 잔여 0~한도 (measure B는 정수)
// reset은 기준 시각 이후 ~ 기준 시각 + 주기, 비우면 기준 시각 + 주기
static void webQuota(JBuf *e, int *ne, int nq)
{
    char msg[160];
    int q, side;
    for (q = 0; q < nq; q++) {
        const WObj *o = &g_wQuota[q];
        const char *id = wjGet(o, "id");
        int a = id != NULL ? findAi(&g_tmp, id) : -1;
        AI *ai;
        if (a < 0) {
            webErr(e, ne, "ai", id != NULL ? id : "", "id", "알 수 없는 ai_id");
            continue;
        }
        ai = &g_tmp.ai[a];
        for (side = 0; side < 2; side++) {
            double limit = side ? ai->lLimit : ai->sLimit, left = limit;
            const char *v = wjGet(o, side ? "l" : "s"), *r = wjGet(o, side ? "lr" : "sr");
            const char *fv = side ? "l" : "s", *fr = side ? "lr" : "sr";
            int rel, integer = strcmp(ai->measure, "B") == 0, bad = 0;
            long long abs;
            if (limit < 0) continue;
            if (v != NULL) {
                if (!parseNum(v, &left)) {
                    webErr(e, ne, "ai", ai->id, fv, "숫자를 입력하세요.");
                    bad = 1;
                } else if (left < 0 || left > limit) {
                    snprintf(msg, sizeof(msg), "0~%g 사이로 입력하세요.", limit);
                    webErr(e, ne, "ai", ai->id, fv, msg);
                    bad = 1;
                } else if (integer && left != floor(left)) {
                    webErr(e, ne, "ai", ai->id, fv, "정수로 입력하세요.");
                    bad = 1;
                }
            }
            rel = defaultReset(ai, side);
            if (r != NULL && r[0] != '\0') {
                if (!parseAbsTime(r, &abs)) {
                    webErr(e, ne, "ai", ai->id, fr, "YYYY-MM-DD HH:MM 형식이 아닙니다.");
                    bad = 1;
                } else if (abs - g_baseAbs <= 0) {
                    snprintf(msg, sizeof(msg), "기준 시각(%s)보다 뒤여야 합니다.", g_nowStr);
                    webErr(e, ne, "ai", ai->id, fr, msg);
                    bad = 1;
                } else if (rel != TIME_NONE && abs - g_baseAbs > rel) {
                    char lim[24];
                    fmtAbsTime(rel, lim, sizeof(lim));
                    snprintf(msg, sizeof(msg), "기준 시각 + 주기(%s)보다 늦을 수 없습니다.", lim);
                    webErr(e, ne, "ai", ai->id, fr, msg);
                    bad = 1;
                } else {
                    rel = (int)(abs - g_baseAbs);
                }
            }
            if (!bad) setQuota(ai, side, left, rel);
        }
    }
}

// 작업 입력 검사 후 반영: id 비어 있지 않고 중복 없음, 작업명·과목 길이, 유형, 단위 1~20, 중요도 1~5, 마감 형식
static void webTasks(JBuf *e, int *ne, int nt)
{
    char msg[160];
    int k, t;
    for (k = 0; k < nt; k++) {
        const WObj *o = &g_wTask[k];
        const char *id = wjGet(o, "id"), *name = wjGet(o, "name"), *subject = wjGet(o, "subject");
        const char *type = wjGet(o, "type"), *units = wjGet(o, "units"), *value = wjGet(o, "value");
        const char *deadline = wjGet(o, "deadline");
        const char *tid = id != NULL ? id : "";
        Task tk;
        int bad = 0;
        memset(&tk, 0, sizeof(tk));
        if (id == NULL || id[0] == '\0' || strlen(id) >= sizeof(tk.id)) {
            webErr(e, ne, "task", tid, "id", "작업 id가 비었거나 너무 깁니다.");
            bad = 1;
        } else {
            for (t = 0; t < g_tmp.nTask; t++)
                if (strcmp(g_tmp.task[t].id, id) == 0) {
                    webErr(e, ne, "task", tid, "id", "작업 id가 중복됩니다.");
                    bad = 1;
                }
        }
        if (name == NULL || name[0] == '\0' || strlen(name) >= sizeof(tk.name)) {
            snprintf(msg, sizeof(msg), "작업명은 1~%d바이트로 입력하세요.", (int)sizeof(tk.name) - 1);
            webErr(e, ne, "task", tid, "name", msg);
            bad = 1;
        }
        if (subject == NULL || subject[0] == '\0' || strlen(subject) >= sizeof(tk.subject)) {
            snprintf(msg, sizeof(msg), "과목은 1~%d바이트로 입력하세요.", (int)sizeof(tk.subject) - 1);
            webErr(e, ne, "task", tid, "subject", msg);
            bad = 1;
        }
        tk.typeIdx = type != NULL ? findType(&g_tmp, type) : -1;
        if (tk.typeIdx < 0) {
            webErr(e, ne, "task", tid, "type", "유형을 고르세요.");
            bad = 1;
        }
        if (units == NULL || !parseInt(units, &tk.units) || tk.units < 1 || tk.units > MAX_UNITS) {
            snprintf(msg, sizeof(msg), "단위 수는 1~%d 정수입니다.", MAX_UNITS);
            webErr(e, ne, "task", tid, "units", msg);
            bad = 1;
        }
        if (value == NULL || !parseNum(value, &tk.value) || tk.value < 1 || tk.value > 5) {
            webErr(e, ne, "task", tid, "value", "중요도는 1~5입니다.");
            bad = 1;
        }
        if (deadline == NULL || !parseTime(deadline, &tk.deadline)) {
            webErr(e, ne, "task", tid, "deadline", "마감은 YYYY-MM-DD HH:MM 형식입니다.");
            bad = 1;
        }
        if (bad || g_tmp.nTask >= MAX_TASK) continue;
        copyStr(tk.id, sizeof(tk.id), id);
        copyStr(tk.name, sizeof(tk.name), name);
        copyStr(tk.subject, sizeof(tk.subject), subject);
        copyStr(tk.typeCode, sizeof(tk.typeCode), g_tmp.type[tk.typeIdx].code);
        copyStr(tk.deadlineStr, sizeof(tk.deadlineStr), deadline);
        tk.left = tk.units;
        tk.reason = R_NONE;
        g_tmp.task[g_tmp.nTask++] = tk;
    }
}

// real 모드 결과 JSON: 처리 순서, 배분, 미배분(이유), AI별 전/후 잔여·reset, 단계별 설명(steps)
static void webRunJson(JBuf *b)
{
    const Instance *in = &g_work;
    const Result *res = &g_result;
    char s1[64], s2[64], s3[64], s4[64];
    int i, t, first, nTaskAssigned = 0, nLeft = 0, nAiUsed = 0;
    for (t = 0; t < in->nTask; t++) {
        int hit = 0;
        for (i = 0; i < res->n; i++)
            if (res->a[i].taskIdx == t) hit = 1;
        nTaskAssigned += hit;
        if (in->task[t].left > EPS) nLeft++;
    }
    for (t = 0; t < in->nAi; t++) {
        int hit = 0;
        for (i = 0; i < res->n; i++)
            if (res->a[i].aiIdx == t) hit = 1;
        nAiUsed += hit;
    }
    jbf(b, "{");
    jbKB(b, 1, "ok", 1);
    jbKS(b, 0, "now", g_nowStr);
    jbKS(b, 0, "total", fmtG(res->totalValue));
    jbKN(b, 0, "assignedTasks", nTaskAssigned);
    jbKN(b, 0, "unassignedTasks", nLeft);
    jbKN(b, 0, "aiUsed", nAiUsed);
    jbKey(b, 0, "order");
    jbf(b, "[");
    for (i = 0; i < res->n; i++) {
        const Assign *as = &res->a[i];
        snprintf(s1, sizeof(s1), "%.4f", as->ratio);
        fmtEff(as->eff, s2, sizeof(s2));
        jbf(b, i ? ",{" : "{");
        jbKN(b, 1, "no", i + 1);
        jbKS(b, 0, "id", in->task[as->taskIdx].id);
        jbKS(b, 0, "name", in->task[as->taskIdx].name);
        jbKB(b, 0, "urgent", as->urgent);
        jbKS(b, 0, "ratio", s1);
        jbKS(b, 0, "eff", s2);
        jbKS(b, 0, "ai", in->ai[as->aiIdx].id);
        jbKS(b, 0, "units", fmtG(as->amount));
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKey(b, 0, "blocked");
    jbf(b, "[");
    for (i = 0; i < res->nBlock; i++) {
        jbf(b, i ? ",{" : "{");
        jbKS(b, 1, "task", in->task[res->blockT[i]].id);
        jbKS(b, 0, "ai", in->ai[res->blockA[i]].id);
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKey(b, 0, "assign");
    jbf(b, "[");
    for (i = 0; i < res->n; i++) {
        const Assign *as = &res->a[i];
        const AI *ai = &in->ai[as->aiIdx];
        fmtLeft(ai->sLimit, as->sAfter, s1, sizeof(s1));
        fmtLeft(ai->lLimit, as->lAfter, s2, sizeof(s2));
        jbf(b, i ? ",{" : "{");
        jbKS(b, 1, "id", in->task[as->taskIdx].id);
        jbKS(b, 0, "name", in->task[as->taskIdx].name);
        jbKS(b, 0, "ai", ai->id);
        jbKS(b, 0, "units", fmtG(as->amount));
        jbKS(b, 0, "sAfter", s1);
        jbKS(b, 0, "lAfter", s2);
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKey(b, 0, "unassigned");
    jbf(b, "[");
    first = 1;
    for (t = 0; t < in->nTask; t++) {
        const Task *tk = &in->task[t];
        if (tk->left <= EPS) continue;
        snprintf(s1, sizeof(s1), "%g/%d", tk->left, tk->units);
        jbf(b, first ? "{" : ",{");
        jbKS(b, 1, "id", tk->id);
        jbKS(b, 0, "name", tk->name);
        jbKS(b, 0, "left", s1);
        jbKS(b, 0, "reason", reasonText(tk->reason));
        jbf(b, "}");
        first = 0;
    }
    jbf(b, "]");
    jbKey(b, 0, "quota");
    jbf(b, "[");
    for (i = 0; i < in->nAi; i++) {
        const AI *a = &in->ai[i];
        int used = (a->sLimit != -1.0 && a->sLeft != a->sLeft0) || (a->lLimit != -1.0 && a->lLeft != a->lLeft0);
        fmtLeft(a->sLimit, a->sLeft0, s1, sizeof(s1));
        fmtLeft(a->sLimit, a->sLeft, s2, sizeof(s2));
        fmtLeft(a->lLimit, a->lLeft0, s3, sizeof(s3));
        fmtLeft(a->lLimit, a->lLeft, s4, sizeof(s4));
        jbf(b, i ? ",{" : "{");
        jbKS(b, 1, "id", a->id);
        jbKS(b, 0, "sBefore", s1);
        jbKS(b, 0, "sAfter", s2);
        jbKS(b, 0, "lBefore", s3);
        jbKS(b, 0, "lAfter", s4);
        jbKN(b, 0, "sLimit", a->sLimit);
        jbKN(b, 0, "lLimit", a->lLimit);
        jbKN(b, 0, "sBeforeNum", a->sLeft0);
        jbKN(b, 0, "sAfterNum", a->sLeft);
        jbKN(b, 0, "lBeforeNum", a->lLeft0);
        jbKN(b, 0, "lAfterNum", a->lLeft);
        fmtAbsTime(a->sLimit == -1.0 ? TIME_NONE : a->sReset, s1, sizeof(s1));
        fmtAbsTime(a->lLimit == -1.0 ? TIME_NONE : a->lReset, s2, sizeof(s2));
        jbKS(b, 0, "sReset", s1);
        jbKS(b, 0, "lReset", s2);
        jbKB(b, 0, "used", used);
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKey(b, 0, "tasks");
    jbf(b, "[");
    for (t = 0; t < in->nTask; t++) {
        jbf(b, t ? ",{" : "{");
        jbKS(b, 1, "id", in->task[t].id);
        jbKB(b, 0, "urgent", in->task[t].urgent);
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKey(b, 0, "steps");
    jbf(b, "[");
    {
        // 설명 버퍼를 [선택 N] 단위로 잘라 처리 순서 행마다 하나씩
        const char *mark = "\n[선택 ";
        const char *p = strstr(g_explain, mark);
        first = 1;
        while (p != NULL) {
            const char *next = strstr(p + 1, mark);
            size_t len = next != NULL ? (size_t)(next - p - 1) : strlen(p + 1);
            char *one = (char *)malloc(len + 1);
            if (one == NULL) break;
            memcpy(one, p + 1, len);
            one[len] = '\0';
            jbf(b, first ? "" : ",");
            jbStr(b, one);
            free(one);
            first = 0;
            p = next;
        }
    }
    jbf(b, "]}");
}

// 웹 진입점: 기준 시각 + 잔여량 JSON [{id,s,l,sr,lr}] + 작업 JSON [{id,name,subject,type,units,value,deadline}]
// real 모드 실행 결과 JSON, 입력이 틀리면 ok=false와 errors 배열
EMSCRIPTEN_KEEPALIVE char *web_run(const char *now, const char *quotaJson, const char *tasksJson)
{
    JBuf b = { 0 }, e = { 0 };
    long long abs;
    int nq, nt, ne = 0, i;
    if (!g_loaded) return webError("고정 데이터를 먼저 불러오세요.");
    if (now == NULL || !parseAbsTime(now, &abs)) {
        jbf(&e, "[");
        webErr(&e, &ne, "now", "", "now", "기준 시각은 YYYY-MM-DD HH:MM 형식입니다.");
    } else {
        g_baseAbs = abs;
        copyStr(g_nowStr, sizeof(g_nowStr), now);
        jbf(&e, "[");
    }
    if (!wjParse(quotaJson, g_wQuota, MAX_AI * 2, &nq)) {
        free(e.p);
        return webError("잔여량 입력을 읽을 수 없습니다.");
    }
    if (!wjParse(tasksJson, g_wTask, MAX_TASK + 1, &nt)) {
        free(e.p);
        return webError("작업 입력을 읽을 수 없습니다.");
    }
    if (nt > MAX_TASK) {
        free(e.p);
        return webError("작업은 최대 50개까지입니다.");
    }
    if (ne == 0) {
        // 복사본에 검사·반영하고 오류가 없을 때만 g_data로 바꿈
        g_tmp = g_data;
        g_tmp.nTask = 0;
        for (i = 0; i < g_tmp.nAi; i++) setQuotaMax(&g_tmp.ai[i]);
        webQuota(&e, &ne, nq);
        webTasks(&e, &ne, nt);
    }
    if (ne > 0) {
        jbf(&e, "]");
        jbf(&b, "{");
        jbKB(&b, 1, "ok", 0);
        jbKS(&b, 0, "message", "입력을 확인하세요.");
        jbKey(&b, 0, "errors");
        jbf(&b, "%s}", e.p);
        free(e.p);
        return jbDone(&b);
    }
    free(e.p);
    g_data = g_tmp;
    g_quotaSet = 1;
    g_work = g_data;
    // 계산은 콘솔 메뉴 4와 같음, 설명만 모든 단계 기록
    runReal(&g_work, &g_result, MAX_ASSIGN);
    g_assigned = 1;
    g_wRun = 1;
    webRunJson(&b);
    return jbDone(&b);
}

// 웹 진입점: basic 모드 ("example" 또는 ai_id), 마지막 web_run의 잔여량·작업 사용
EMSCRIPTEN_KEEPALIVE char *web_basic(const char *arg)
{
    JBuf b = { 0 };
    char s[5][48];
    const Instance *in;
    const Result *res;
    const BasicView *v;
    int i, t, first;
    if (arg != NULL && strcmp(arg, "example") == 0) {
        buildKnapsackExample(&g_exIn);
        runBasic(&g_exIn, 0, &g_exRes, &g_exView);
        in = &g_exIn;
        res = &g_exRes;
        v = &g_exView;
    } else {
        int a;
        if (!g_wRun) return webError("먼저 배분 실행을 한 번 하세요. 기본 모드는 마지막 실행의 잔여량과 작업을 씁니다.");
        a = arg != NULL ? findAi(&g_data, arg) : -1;
        if (a < 0) return webError("알 수 없는 ai_id입니다.");
        g_vRun = g_data;
        runBasic(&g_vRun, a, &g_vRes, &g_basic);
        in = &g_vRun;
        res = &g_vRes;
        v = &g_basic;
    }
    jbf(&b, "{");
    jbKB(&b, 1, "ok", 1);
    jbKS(&b, 0, "ai", in->ai[v->ai].id);
    jbKS(&b, 0, "side", sideName(v->side));
    snprintf(s[0], 48, "%.2f", res->totalValue);
    jbKS(&b, 0, "total", s[0]);
    if (v->side == SIDE_NONE) copyStr(s[0], 48, "한도 없음");
    else snprintf(s[0], 48, "%.2f / %.2f (%.1f%%)", v->used, v->total, v->total > EPS ? v->used * 100.0 / v->total : 0.0);
    jbKS(&b, 0, "used", s[0]);
    jbKey(&b, 0, "order");
    jbf(&b, "[");
    for (i = 0; i < v->n; i++) {
        const Task *tk = &in->task[v->order[i]];
        fmtEff(v->eff[i], s[0], 48);
        snprintf(s[1], 48, "%.2f", v->amt[i]);
        snprintf(s[2], 48, "%.2f", v->gain[i]);
        fmtRes(v->side, v->resAfter[i], s[3], 48);
        jbf(&b, i ? ",{" : "{");
        jbKN(&b, 1, "rank", i + 1);
        jbKS(&b, 0, "id", tk->id);
        jbKS(&b, 0, "name", tk->name);
        jbKN(&b, 0, "units", tk->units);
        jbKS(&b, 0, "value", fmtG(tk->value));
        jbKS(&b, 0, "cost", fmtG(v->cost[i]));
        jbKS(&b, 0, "eff", s[0]);
        jbKS(&b, 0, "amount", s[1]);
        jbKS(&b, 0, "gain", s[2]);
        jbKS(&b, 0, "rest", s[3]);
        jbKS(&b, 0, "note", v->amt[i] <= EPS ? "자원 없음" : v->amt[i] < tk->units - EPS ? "일부 배분" : "전부");
        jbf(&b, "}");
    }
    jbf(&b, "]");
    jbKey(&b, 0, "excluded");
    jbf(&b, "[");
    first = 1;
    for (t = 0; t < in->nTask; t++) {
        int inTarget = 0;
        const char *why;
        for (i = 0; i < v->n; i++)
            if (v->order[i] == t) inTarget = 1;
        if (inTarget) continue;
        if (in->task[t].reason == R_NO_AI)
            why = in->prof[in->task[t].typeIdx][v->ai].grade < 1 ? "이 AI로 처리 불가 (등급 0)" : "이 AI로 처리 불가 (소모량 -2)";
        else
            why = reasonText(in->task[t].reason);
        jbf(&b, first ? "{" : ",{");
        jbKS(&b, 1, "id", in->task[t].id);
        jbKS(&b, 0, "name", in->task[t].name);
        jbKS(&b, 0, "reason", why);
        jbf(&b, "}");
        first = 0;
    }
    jbf(&b, "]}");
    return jbDone(&b);
}

// 무작위 비교 실행 후 통계와 100회 결과
static void webVerifyRandom(JBuf *b)
{
    int i;
    char s[2][32];
    verifyRandom(10);
    jbKey(b, 0, "random");
    jbf(b, "{");
    jbKN(b, 1, "tests", N_TEST);
    snprintf(s[0], 32, "%.2f%%", g_avgRate * 100.0);
    jbKS(b, 0, "avg", s[0]);
    snprintf(s[0], 32, "%.2f%%", g_avgIgn * 100.0);
    jbKS(b, 0, "avgIgnore", s[0]);
    snprintf(s[0], 32, "%.2f%%", g_minRate * 100.0);
    jbKS(b, 0, "min", s[0]);
    snprintf(s[0], 32, "%.2f%%", g_minIgn * 100.0);
    jbKS(b, 0, "minIgnore", s[0]);
    jbKN(b, 0, "full", g_n100);
    jbKN(b, 0, "fullIgnore", g_n100Ign);
    jbKN(b, 0, "over", g_nOver);
    jbKN(b, 0, "overIgnore", g_nOverIgn);
    jbKN(b, 0, "causeDeadline", g_causeDl);
    jbKN(b, 0, "causeInteger", g_causeInt);
    jbKN(b, 0, "causeOther", g_causeEtc);
    jbKN(b, 0, "basicViolations", g_basicViol);
    jbKN(b, 0, "failNo", g_failNo);
    jbKS(b, 0, "failDetail", g_failText[0] == '\n' ? g_failText + 1 : g_failText);
    jbKey(b, 0, "rows");
    jbf(b, "[");
    for (i = 0; i < g_nVerify; i++) {
        const Verify *v = &g_verify[i];
        snprintf(s[0], 32, "%.1f%%", v->rate * 100.0);
        snprintf(s[1], 32, "%.1f%%", v->rateIgnore * 100.0);
        jbf(b, i ? ",{" : "{");
        jbKN(b, 1, "no", v->no);
        jbKS(b, 0, "greedy", fmtG(v->greedy));
        jbKS(b, 0, "ignore", fmtG(v->ignore));
        jbKS(b, 0, "best", fmtG(v->best));
        jbKS(b, 0, "rate", s[0]);
        jbKS(b, 0, "rateIgnore", s[1]);
        jbKS(b, 0, "cause", v->greedy > v->best + EPS || v->ignore > v->best + EPS ? "오류" : causeText(v));
        jbKB(b, 0, "below", !isFull(v->rate) || !isFull(v->rateIgnore));
        jbf(b, "}");
    }
    jbf(b, "]}");
}

// tie-break 고정 테스트 실행 후 두 경우의 ratio·단독 부담·선택 AI
static void webVerifyTie(JBuf *b)
{
    static const char *desc[2] = { "T2는 tie_x만 가능 -> 부담 작은 tie_y", "T2도 둘 다 가능, 부담 같음 -> 입력 순서" };
    int c;
    char s[2][32];
    verifyTie();
    jbKey(b, 0, "tie");
    jbf(b, "[");
    for (c = 0; c < 2; c++) {
        double r;
        int got, expect = c == 0 ? 1 : 0;
        buildTieCase(&g_vIn, c);
        memset(g_blocked, 0, sizeof(g_blocked));
        got = chooseAi(&g_vIn, g_blocked, 0, &r);
        snprintf(s[0], 32, "%.2f/%.2f", ratioOf(&g_vIn, 0, 0), ratioOf(&g_vIn, 0, 1));
        snprintf(s[1], 32, "%.2f/%.2f", exclusiveLoad(&g_vIn, g_blocked, 0, 0), exclusiveLoad(&g_vIn, g_blocked, 1, 0));
        jbf(b, c ? ",{" : "{");
        jbKS(b, 1, "case", c == 0 ? "A" : "B");
        jbKS(b, 0, "desc", desc[c]);
        jbKS(b, 0, "ratio", s[0]);
        jbKS(b, 0, "load", s[1]);
        jbKS(b, 0, "expect", g_vIn.ai[expect].id);
        jbKS(b, 0, "got", got >= 0 ? g_vIn.ai[got].id : "없음");
        jbKB(b, 0, "ok", g_tieOk[c]);
        jbf(b, "}");
    }
    jbf(b, "]");
}

// 반례 실행 후 두 방식의 1차·2차 배분과 합계
static void webVerifyCounter(JBuf *b)
{
    double v1[2], v2[2];
    int miss[2], m;
    char s1[2][128], s2[2][128];
    verifyCounter();
    evalTwoPhase(1, &v1[0], &v2[0], &miss[0], s1[0], s2[0], sizeof(s1[0]));
    evalTwoPhase(0, &v1[1], &v2[1], &miss[1], s1[1], s2[1], sizeof(s1[1]));
    jbKey(b, 0, "counter");
    jbf(b, "{");
    jbKB(b, 1, "ok", g_counterOk);
    jbKS(b, 0, "text", g_counterText);
    jbKey(b, 0, "rows");
    jbf(b, "[");
    for (m = 0; m < 2; m++) {
        jbf(b, m ? ",{" : "{");
        jbKS(b, 1, "mode", m == 0 ? "현실 모드" : "마감 무시 그리디");
        jbKS(b, 0, "first", s1[m]);
        jbKS(b, 0, "firstValue", fmtG(v1[m]));
        jbKS(b, 0, "second", s2[m]);
        jbKS(b, 0, "secondValue", fmtG(v2[m]));
        jbKS(b, 0, "total", fmtG(v1[m] + v2[m]));
        jbKN(b, 0, "missed", miss[m]);
        jbf(b, "}");
    }
    jbf(b, "]}");
}

// DP 비교 실행 후 통계, 100회 결과, 정수 greedy < DP 사례(DP 표 포함)
static void webVerifyDp(JBuf *b)
{
    int i, j, w, xg[MAX_TASK], usedD = 0;
    double dv, ig, rg, fr;
    char s[4][32];
    verifyDp(10);
    jbKey(b, 0, "dp");
    jbf(b, "{");
    jbKN(b, 1, "tests", N_TEST);
    jbKN(b, 0, "violations", g_dpViol);
    snprintf(s[0], 32, "%.2f%%", g_dpAvg * 100.0);
    jbKS(b, 0, "avg", s[0]);
    snprintf(s[0], 32, "%.2f%%", g_dpMin * 100.0);
    jbKS(b, 0, "min", s[0]);
    jbKN(b, 0, "equal", g_dpEqual);
    jbKey(b, 0, "rows");
    jbf(b, "[");
    for (i = 0; i < N_TEST; i++) {
        const DpRow *r = &g_dpRows[i];
        snprintf(s[0], 32, "%.2f", r->frac);
        snprintf(s[1], 32, "%.1f%%", r->rate * 100.0);
        jbf(b, i ? ",{" : "{");
        jbKN(b, 1, "no", r->no);
        jbKN(b, 0, "n", r->n);
        jbKN(b, 0, "W", r->W);
        jbKS(b, 0, "frac", s[0]);
        jbKS(b, 0, "dp", fmtG(r->dp));
        jbKS(b, 0, "intGreedy", fmtG(r->intg));
        jbKS(b, 0, "rate", s[1]);
        jbKB(b, 0, "ok", r->ok);
        jbf(b, "}");
    }
    jbf(b, "]");
    jbKN(b, 0, "exampleNo", g_dpExNo);
    if (g_dpExNo > 0) {
        const DpTable *d = &g_dpT;
        dv = dpSolve(&g_dpEx, &g_dpT);
        g_vRun = g_dpEx;
        runBasic(&g_vRun, 0, &g_vRes2, &g_vView);
        fr = g_vRes2.totalValue;
        ig = intGreedy(&g_dpEx, &g_vView, xg, &rg);
        for (j = 0; j < d->n; j++) usedD += d->x[j] * d->cost[j];
        jbKey(b, 0, "example");
        jbf(b, "{");
        jbKN(b, 1, "W", d->W);
        jbKS(b, 0, "frac", fmtG(fr));
        jbKS(b, 0, "dp", fmtG(dv));
        jbKS(b, 0, "intGreedy", fmtG(ig));
        jbKS(b, 0, "restGreedy", fmtG(rg));
        jbKN(b, 0, "restDp", d->W - usedD);
        jbKey(b, 0, "items");
        jbf(b, "[");
        for (j = 0; j < d->n; j++) {
            snprintf(s[0], 32, "%.3f", d->value[j] / d->cost[j]);
            jbf(b, j ? ",{" : "{");
            jbKS(b, 1, "id", g_dpEx.task[d->task[j]].id);
            jbKN(b, 0, "units", d->units[j]);
            jbKS(b, 0, "value", fmtG(d->value[j]));
            jbKN(b, 0, "cost", d->cost[j]);
            jbKS(b, 0, "eff", s[0]);
            jbKN(b, 0, "dpUnits", d->x[j]);
            jbf(b, "}");
        }
        jbf(b, "]");
        jbKey(b, 0, "table");
        jbf(b, "[");
        for (i = 0; i <= d->n; i++) {
            jbf(b, i ? ",[" : "[");
            for (w = 0; w <= d->W; w++) jbf(b, w ? ",%.10g" : "%.10g", d->dp[i][w]);
            jbf(b, "]");
        }
        jbf(b, "]");
        jbKey(b, 0, "compare");
        jbf(b, "[");
        for (i = 0; i < g_vView.n; i++) {
            int t = g_vView.order[i], k = itemOf(d, t), xd = k >= 0 ? d->x[k] : 0;
            snprintf(s[0], 32, "%.3f", g_vView.eff[i]);
            snprintf(s[1], 32, "%.2f", g_vView.amt[i]);
            jbf(b, i ? ",{" : "{");
            jbKS(b, 1, "id", g_dpEx.task[t].id);
            jbKS(b, 0, "eff", s[0]);
            jbKN(b, 0, "intGreedy", xg[i]);
            jbKN(b, 0, "dp", xd);
            jbKS(b, 0, "frac", s[1]);
            jbf(b, "}");
        }
        jbf(b, "]}");
    }
    jbf(b, "}");
}

// 실행 시간 측정 (greedy·DP·brute force ms, 시간 초과 표시)
static void webVerifyTime(JBuf *b)
{
    int i;
    char s[4][32];
    verifyTime();
    jbKey(b, 0, "time");
    jbf(b, "[");
    for (i = 0; i < g_nTime; i++) {
        const TimeRow *r = &g_timeRows[i];
        snprintf(s[0], 32, "%.4f", r->greedyMs);
        snprintf(s[1], 32, "%.4f", r->dpMs);
        if (r->state == 1) snprintf(s[2], 32, "시간 초과(>%d초)", TIME_LIMIT_SEC);
        else if (r->state == 2) copyStr(s[2], 32, "시간 초과(건너뜀)");
        else snprintf(s[2], 32, "%.4f", r->bfMs);
        if (r->state) copyStr(s[3], 32, "-");
        else snprintf(s[3], 32, "%.1f%%", r->rate * 100.0);
        jbf(b, i ? ",{" : "{");
        jbKN(b, 1, "n", r->n);
        jbKS(b, 0, "greedy", s[0]);
        jbKS(b, 0, "dp", s[1]);
        jbKS(b, 0, "brute", s[2]);
        jbKS(b, 0, "rate", s[3]);
        jbKB(b, 0, "timeout", r->state != 0);
        jbf(b, "}");
    }
    jbf(b, "]");
}

// 웹 진입점: part = random / tie / counter / dp / time 중 하나 실행
EMSCRIPTEN_KEEPALIVE char *web_verify(const char *part)
{
    JBuf b = { 0 };
    if (part == NULL) return webError("검증 항목이 없습니다.");
    jbf(&b, "{");
    jbKB(&b, 1, "ok", 1);
    jbKS(&b, 0, "part", part);
    if (strcmp(part, "random") == 0) webVerifyRandom(&b);
    else if (strcmp(part, "tie") == 0) webVerifyTie(&b);
    else if (strcmp(part, "counter") == 0) webVerifyCounter(&b);
    else if (strcmp(part, "dp") == 0) webVerifyDp(&b);
    else if (strcmp(part, "time") == 0) webVerifyTime(&b);
    else {
        free(b.p);
        return webError("알 수 없는 검증 항목입니다.");
    }
    jbf(&b, "}");
    return jbDone(&b);
}

// web_* 가 돌려준 JSON 문자열 해제 (JS가 읽은 뒤 호출)
EMSCRIPTEN_KEEPALIVE void web_free(char *p)
{
    free(p);
}
#endif

// 콘솔 main()은 웹 빌드에서 제외
#ifndef __EMSCRIPTEN__
// 기준 시각 입력 후 메인 메뉴 반복
int main(void)
{
    char buf[64];
#ifdef _WIN32
    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
#endif
    if (!inputNow()) return 0;
    for (;;) {
        int choice;
        printMenu();
        if (!readInput("선택: ", buf, sizeof(buf))) break;
        if (!parseInt(buf, &choice)) {
            printf("0~7 사이의 숫자를 입력하세요.\n");
            continue;
        }
        if (choice == 0) break;
        switch (choice) {
        case 1: menuLoad(); break;
        case 2: menuQuota(); break;
        case 3: menuTasks(); break;
        case 4: menuReal(); break;
        case 5: menuBasic(); break;
        case 6: menuVerify(); break;
        case 7: menuSave(); break;
        default: printf("0~7 사이의 숫자를 입력하세요.\n"); break;
        }
    }
    printf("프로그램을 종료합니다.\n");
    return 0;
}
#endif
