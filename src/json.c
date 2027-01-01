#include "kimtop.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define JSON_MAX_DEPTH 32

typedef struct {
    const char *p;
    int         depth;
} jctx_t;

static void skip_ws(jctx_t *c) {
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n') {
        c->p++;
    }
}

static json_val_t *parse_val(jctx_t *c);

static json_val_t *new_val(json_type_t t) {
    json_val_t *v = calloc(1, sizeof(json_val_t));
    if (v) v->type = t;
    return v;
}

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static void sb_append(char **buf, size_t *len, size_t *cap, char ch) {
    if (*len + 2 >= *cap) {
        size_t ncap = (*cap == 0) ? 64 : (*cap * 2);
        char *nb = realloc(*buf, ncap);
        if (!nb) return;
        *buf = nb;
        *cap = ncap;
    }
    (*buf)[(*len)++] = ch;
    (*buf)[*len] = '\0';
}

static void append_utf8(char **buf, size_t *len, size_t *cap, uint32_t cp) {
    if (cp < 0x80) {
        sb_append(buf, len, cap, (char)cp);
    } else if (cp < 0x800) {
        sb_append(buf, len, cap, (char)(0xC0 | (cp >> 6)));
        sb_append(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        sb_append(buf, len, cap, (char)(0xE0 | (cp >> 12)));
        sb_append(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_append(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        sb_append(buf, len, cap, (char)(0xF0 | (cp >> 18)));
        sb_append(buf, len, cap, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_append(buf, len, cap, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_append(buf, len, cap, (char)(0x80 | (cp & 0x3F)));
    }
}

static bool parse_u4(const char **pp, uint32_t *out) {
    const char *p = *pp;
    uint32_t val = 0;
    for (int i = 0; i < 4; i++) {
        int d = hex_digit(p[i]);
        if (d < 0) return false;
        val = (val << 4) | (uint32_t)d;
    }
    *pp = p + 4;
    *out = val;
    return true;
}

static char *parse_string_raw(jctx_t *c) {
    if (*c->p != '"') return NULL;
    c->p++;
    char  *buf = calloc(1, 64);
    size_t len = 0, cap = 64;
    if (!buf) return NULL;

    while (*c->p && *c->p != '"') {
        unsigned char ch = (unsigned char)*c->p++;
        if (ch == '\\') {
            char esc = *c->p;
            if (!esc) break;
            c->p++;
            switch (esc) {
                case '"':  sb_append(&buf, &len, &cap, '"');  break;
                case '\\': sb_append(&buf, &len, &cap, '\\'); break;
                case '/':  sb_append(&buf, &len, &cap, '/');  break;
                case 'b':  sb_append(&buf, &len, &cap, '\b'); break;
                case 'f':  sb_append(&buf, &len, &cap, '\f'); break;
                case 'n':  sb_append(&buf, &len, &cap, '\n'); break;
                case 'r':  sb_append(&buf, &len, &cap, '\r'); break;
                case 't':  sb_append(&buf, &len, &cap, '\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (parse_u4(&c->p, &cp)) {
                        /* Handle UTF-16 surrogate pair */
                        if (cp >= 0xD800 && cp <= 0xDBFF && c->p[0] == '\\' && c->p[1] == 'u') {
                            const char *save = c->p;
                            c->p += 2;
                            uint32_t lo = 0;
                            if (parse_u4(&c->p, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                            } else {
                                c->p = save;
                            }
                        }
                        append_utf8(&buf, &len, &cap, cp);
                    }
                    break;
                }
                default:
                    sb_append(&buf, &len, &cap, esc);
                    break;
            }
        } else {
            sb_append(&buf, &len, &cap, (char)ch);
        }
    }
    if (*c->p == '"') c->p++;
    return buf;
}

static json_val_t *parse_array(jctx_t *c) {
    c->p++; /* '[' */
    json_val_t *v = new_val(JSON_ARR);
    if (!v) return NULL;
    skip_ws(c);
    if (*c->p == ']') {
        c->p++;
        return v;
    }
    while (*c->p) {
        skip_ws(c);
        json_val_t *item = parse_val(c);
        if (!item) {
            json_free(v);
            return NULL;
        }
        if (v->u.arr.len >= v->u.arr.cap) {
            size_t ncap = v->u.arr.cap ? v->u.arr.cap * 2 : 8;
            json_val_t **ni = realloc(v->u.arr.items, ncap * sizeof(*ni));
            if (!ni) {
                json_free(item);
                json_free(v);
                return NULL;
            }
            v->u.arr.items = ni;
            v->u.arr.cap = ncap;
        }
        v->u.arr.items[v->u.arr.len++] = item;
        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
        } else if (*c->p == ']') {
            c->p++;
            return v;
        } else {
            break;
        }
    }
    json_free(v);
    return NULL;
}

static json_val_t *parse_object(jctx_t *c) {
    c->p++; /* '{' */
    json_val_t *v = new_val(JSON_OBJ);
    if (!v) return NULL;
    skip_ws(c);
    if (*c->p == '}') {
        c->p++;
        return v;
    }
    while (*c->p) {
        skip_ws(c);
        char *key = parse_string_raw(c);
        if (!key) {
            json_free(v);
            return NULL;
        }
        skip_ws(c);
        if (*c->p != ':') {
            free(key);
            json_free(v);
            return NULL;
        }
        c->p++;
        skip_ws(c);
        json_val_t *val = parse_val(c);
        if (!val) {
            free(key);
            json_free(v);
            return NULL;
        }
        if (v->u.obj.len >= v->u.obj.cap) {
            size_t ncap = v->u.obj.cap ? v->u.obj.cap * 2 : 8;
            json_pair_t *np = realloc(v->u.obj.pairs, ncap * sizeof(*np));
            if (!np) {
                free(key);
                json_free(val);
                json_free(v);
                return NULL;
            }
            v->u.obj.pairs = np;
            v->u.obj.cap = ncap;
        }
        v->u.obj.pairs[v->u.obj.len].key = key;
        v->u.obj.pairs[v->u.obj.len].val = val;
        v->u.obj.len++;

        skip_ws(c);
        if (*c->p == ',') {
            c->p++;
        } else if (*c->p == '}') {
            c->p++;
            return v;
        } else {
            break;
        }
    }
    json_free(v);
    return NULL;
}

static json_val_t *parse_val(jctx_t *c) {
    skip_ws(c);
    if (!*c->p || c->depth >= JSON_MAX_DEPTH) return NULL;
    c->depth++;
    json_val_t *res = NULL;

    char ch = *c->p;
    if (ch == '"') {
        char *s = parse_string_raw(c);
        if (s) {
            res = new_val(JSON_STR);
            if (res) res->u.s = s;
            else free(s);
        }
    } else if (ch == '{') {
        res = parse_object(c);
    } else if (ch == '[') {
        res = parse_array(c);
    } else if (strncmp(c->p, "true", 4) == 0) {
        c->p += 4;
        res = new_val(JSON_BOOL);
        if (res) res->u.b = true;
    } else if (strncmp(c->p, "false", 5) == 0) {
        c->p += 5;
        res = new_val(JSON_BOOL);
        if (res) res->u.b = false;
    } else if (strncmp(c->p, "null", 4) == 0) {
        c->p += 4;
        res = new_val(JSON_NULL);
    } else if (ch == '-' || isdigit((unsigned char)ch)) {
        char *end = NULL;
        double num = strtod(c->p, &end);
        if (end && end != c->p) {
            c->p = end;
            res = new_val(JSON_NUM);
            if (res) res->u.n = num;
        }
    }

    c->depth--;
    return res;
}

json_val_t *json_parse(const char *src) {
    if (!src) return NULL;
    jctx_t c = { .p = src, .depth = 0 };
    return parse_val(&c);
}

void json_free(json_val_t *v) {
    if (!v) return;
    switch (v->type) {
        case JSON_STR:
            free(v->u.s);
            break;
        case JSON_ARR:
            for (size_t i = 0; i < v->u.arr.len; i++) {
                json_free(v->u.arr.items[i]);
            }
            free(v->u.arr.items);
            break;
        case JSON_OBJ:
            for (size_t i = 0; i < v->u.obj.len; i++) {
                free(v->u.obj.pairs[i].key);
                json_free(v->u.obj.pairs[i].val);
            }
            free(v->u.obj.pairs);
            break;
        default:
            break;
    }
    free(v);
}

const json_val_t *json_obj_get(const json_val_t *obj, const char *key) {
    if (!obj || obj->type != JSON_OBJ || !key) return NULL;
    for (size_t i = 0; i < obj->u.obj.len; i++) {
        if (strcmp(obj->u.obj.pairs[i].key, key) == 0) {
            return obj->u.obj.pairs[i].val;
        }
    }
    return NULL;
}

const char *json_as_str(const json_val_t *v, const char *def) {
    if (!v || v->type != JSON_STR || !v->u.s) return def;
    return v->u.s;
}

double json_as_num(const json_val_t *v, double def) {
    if (!v || v->type != JSON_NUM) return def;
    return v->u.n;
}

int64_t json_as_int(const json_val_t *v, int64_t def) {
    if (!v || v->type != JSON_NUM) return def;
    return (int64_t)v->u.n;
}

bool json_as_bool(const json_val_t *v, bool def) {
    if (!v || v->type != JSON_BOOL) return def;
    return v->u.b;
}
