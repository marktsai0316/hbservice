/* 小型 JSON 讀取：先檢查整份格式，之後直接在原文上取值，不建立樹狀結構。
 * 傳入的文字必須以 '\0' 結尾。 */
#include "common.h"
#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 64

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

static BOOL is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int hex_value(char c)
{
    if (is_digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 以下 skip_* 傳回該值之後的位置，格式錯誤時傳回 NULL */
static const char *skip_string(const char *p)
{
    int i;
    if (*p++ != '"')
        return NULL;
    while (*p != '"') {
        if ((unsigned char)*p < 0x20)
            return NULL;    /* 包含文字提早結束 */
        if (*p++ != '\\')
            continue;
        if (*p == 'u') {
            for (i = 1; i <= 4; i++)
                if (hex_value(p[i]) < 0)
                    return NULL;
            p += 5;
        } else if (*p != '\0' && strchr("\"\\/bfnrt", *p)) {
            p++;
        } else {
            return NULL;
        }
    }
    return p + 1;
}

static const char *skip_digits(const char *p)
{
    if (!is_digit(*p))
        return NULL;
    while (is_digit(*p))
        p++;
    return p;
}

static const char *skip_number(const char *p)
{
    if (*p == '-')
        p++;
    p = *p == '0' ? p + 1 : skip_digits(p);
    if (p && *p == '.')
        p = skip_digits(p + 1);
    if (p && (*p == 'e' || *p == 'E')) {
        p++;
        if (*p == '+' || *p == '-')
            p++;
        p = skip_digits(p);
    }
    return p;
}

static const char *skip_value(const char *p, int depth)
{
    static const char *words[] = { "true", "false", "null" };
    char close;
    int i;

    if (*p == '"')
        return skip_string(p);
    if (*p == '-' || is_digit(*p))
        return skip_number(p);
    for (i = 0; i < 3; i++)
        if (strncmp(p, words[i], strlen(words[i])) == 0)
            return p + strlen(words[i]);
    if ((*p != '{' && *p != '[') || depth >= MAX_DEPTH)
        return NULL;

    close = *p == '{' ? '}' : ']';
    p = skip_ws(p + 1);
    if (*p == close)
        return p + 1;
    for (;;) {
        if (close == '}') {
            if ((p = skip_string(p)) == NULL)
                return NULL;
            p = skip_ws(p);
            if (*p != ':')
                return NULL;
            p = skip_ws(p + 1);
        }
        if ((p = skip_value(p, depth + 1)) == NULL)
            return NULL;
        p = skip_ws(p);
        if (*p == close)
            return p + 1;
        if (*p != ',')
            return NULL;
        p = skip_ws(p + 1);
    }
}

BOOL json_parse(const char *text, size_t len, Json *v)
{
    const char *end;
    v->p = skip_ws(text);
    end = skip_value(v->p, 0);
    if (end == NULL)
        return FALSE;
    v->n = (size_t)(end - v->p);
    return skip_ws(end) == text + len;
}

BOOL json_string(Json v, char *buf, size_t cch)
{
    const char *p = v.p + 1, *end = v.p + v.n - 1;
    size_t n = 0;

    if (*v.p != '"')
        return FALSE;
    while (p < end) {
        char c = *p++;
        if (c == '\\') {
            c = *p++;
            switch (c) {
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                int code = hex_value(p[0]) << 12 | hex_value(p[1]) << 8 |
                           hex_value(p[2]) << 4 | hex_value(p[3]);
                /* 只用來比對 ASCII 名稱，其他字元不需要還原 */
                c = code > 0 && code < 0x80 ? (char)code : '?';
                p += 4;
                break;
            }
            }
        }
        if (n + 1 >= cch)
            return FALSE;
        buf[n++] = c;
    }
    buf[n] = '\0';
    return TRUE;
}

BOOL json_get(Json object, const char *key, Json *v)
{
    const char *p = object.p;
    char name[64];

    if (*p != '{')
        return FALSE;
    p = skip_ws(p + 1);
    while (*p != '}') {
        Json k = { p, 0 };
        p = skip_string(p);
        k.n = (size_t)(p - k.p);
        v->p = skip_ws(skip_ws(p) + 1);     /* 跳過冒號 */
        p = skip_value(v->p, 0);
        v->n = (size_t)(p - v->p);
        if (json_string(k, name, sizeof name) && strcmp(name, key) == 0)
            return TRUE;
        p = skip_ws(p);
        if (*p == ',')
            p = skip_ws(p + 1);
    }
    return FALSE;
}

BOOL json_bool(Json v, BOOL *value)
{
    *value = *v.p == 't';
    return *v.p == 't' || *v.p == 'f';
}

/* 20.0 也算整數，與 JSON Schema 相同 */
BOOL json_integer(Json v, long lo, long hi, long *value)
{
    double d;
    if (*v.p != '-' && !is_digit(*v.p))
        return FALSE;
    d = strtod(v.p, NULL);
    if (!(d >= lo && d <= hi) || d != (double)(long)d)
        return FALSE;
    *value = (long)d;
    return TRUE;
}
