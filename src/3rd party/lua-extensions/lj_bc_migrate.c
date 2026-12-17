/*
** Legacy LuaJIT 2.0 (BCDUMP_VERSION=1) & LuaJIT 2.1 non-FR2 (non-GC64)
** bytecode-to-Lua-source lifter for seamless Stage H4 GC64 save migration.
*/

#include "lj_bc_migrate.h"
#include <lauxlib.h>

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIG_HEAD1 0x1b
#define MIG_HEAD2 0x4c /* 'L' */
#define MIG_HEAD3 0x4a /* 'J' */

#define MIG_F_BE    0x01
#define MIG_F_STRIP 0x02
#define MIG_F_FFI   0x04
#define MIG_F_FR2   0x08

#define MIG_PROTO_CHILD  0x01
#define MIG_PROTO_VARARG 0x02
#define MIG_PROTO_UV_LOCAL 0x8000

#define MIG_KGC_CHILD   0
#define MIG_KGC_TAB     1
#define MIG_KGC_I64     2
#define MIG_KGC_U64     3
#define MIG_KGC_COMPLEX 4
#define MIG_KGC_STR     5

#define MIG_KTAB_NIL   0
#define MIG_KTAB_FALSE 1
#define MIG_KTAB_TRUE  2
#define MIG_KTAB_INT   3
#define MIG_KTAB_NUM   4
#define MIG_KTAB_STR   5

#define MIG_BCBIAS_J 0x8000

/* Normalized opcode enum shared across LJ 2.0 and LJ 2.1 non-FR2. */
typedef enum {
    MOP_ISLT, MOP_ISGE, MOP_ISLE, MOP_ISGT,
    MOP_ISEQV, MOP_ISNEV, MOP_ISEQS, MOP_ISNES,
    MOP_ISEQN, MOP_ISNEN, MOP_ISEQP, MOP_ISNEP,
    MOP_ISTC, MOP_ISFC, MOP_IST, MOP_ISF,
    MOP_ISTYPE, MOP_ISNUM,
    MOP_MOV, MOP_NOT, MOP_UNM, MOP_LEN,
    MOP_ADDVN, MOP_SUBVN, MOP_MULVN, MOP_DIVVN, MOP_MODVN,
    MOP_ADDNV, MOP_SUBNV, MOP_MULNV, MOP_DIVNV, MOP_MODNV,
    MOP_ADDVV, MOP_SUBVV, MOP_MULVV, MOP_DIVVV, MOP_MODVV,
    MOP_POW, MOP_CAT,
    MOP_KSTR, MOP_KCDATA, MOP_KSHORT, MOP_KNUM, MOP_KPRI, MOP_KNIL,
    MOP_UGET, MOP_USETV, MOP_USETS, MOP_USETN, MOP_USETP, MOP_UCLO, MOP_FNEW,
    MOP_TNEW, MOP_TDUP, MOP_GGET, MOP_GSET,
    MOP_TGETV, MOP_TGETS, MOP_TGETB, MOP_TGETR,
    MOP_TSETV, MOP_TSETS, MOP_TSETB, MOP_TSETM, MOP_TSETR,
    MOP_CALLM, MOP_CALL, MOP_CALLMT, MOP_CALLT,
    MOP_ITERC, MOP_ITERN, MOP_VARG, MOP_ISNEXT,
    MOP_RETM, MOP_RET, MOP_RET0, MOP_RET1,
    MOP_FORI, MOP_JFORI,
    MOP_FORL, MOP_IFORL, MOP_JFORL,
    MOP_ITERL, MOP_IITERL, MOP_JITERL,
    MOP_LOOP, MOP_ILOOP, MOP_JLOOP,
    MOP_JMP,
    MOP_UNKNOWN
} mig_op;

/* Map raw LJ 2.0 opcode number to normalized mig_op. */
static mig_op map_op_v1(uint8_t op)
{
    static const mig_op tbl[] = {
        MOP_ISLT, MOP_ISGE, MOP_ISLE, MOP_ISGT,
        MOP_ISEQV, MOP_ISNEV, MOP_ISEQS, MOP_ISNES,
        MOP_ISEQN, MOP_ISNEN, MOP_ISEQP, MOP_ISNEP,
        MOP_ISTC, MOP_ISFC, MOP_IST, MOP_ISF,
        MOP_MOV, MOP_NOT, MOP_UNM, MOP_LEN,
        MOP_ADDVN, MOP_SUBVN, MOP_MULVN, MOP_DIVVN, MOP_MODVN,
        MOP_ADDNV, MOP_SUBNV, MOP_MULNV, MOP_DIVNV, MOP_MODNV,
        MOP_ADDVV, MOP_SUBVV, MOP_MULVV, MOP_DIVVV, MOP_MODVV,
        MOP_POW, MOP_CAT,
        MOP_KSTR, MOP_KCDATA, MOP_KSHORT, MOP_KNUM, MOP_KPRI, MOP_KNIL,
        MOP_UGET, MOP_USETV, MOP_USETS, MOP_USETN, MOP_USETP, MOP_UCLO, MOP_FNEW,
        MOP_TNEW, MOP_TDUP, MOP_GGET, MOP_GSET,
        MOP_TGETV, MOP_TGETS, MOP_TGETB,
        MOP_TSETV, MOP_TSETS, MOP_TSETB, MOP_TSETM,
        MOP_CALLM, MOP_CALL, MOP_CALLMT, MOP_CALLT,
        MOP_ITERC, MOP_ITERN, MOP_VARG, MOP_ISNEXT,
        MOP_RETM, MOP_RET, MOP_RET0, MOP_RET1,
        MOP_FORI, MOP_JFORI,
        MOP_FORL, MOP_IFORL, MOP_JFORL,
        MOP_ITERL, MOP_IITERL, MOP_JITERL,
        MOP_LOOP, MOP_ILOOP, MOP_JLOOP,
        MOP_JMP
    };
    if (op < sizeof(tbl) / sizeof(tbl[0])) return tbl[op];
    return MOP_UNKNOWN;
}

/* Map raw LJ 2.1 non-FR2 opcode number to normalized mig_op. */
static mig_op map_op_v2(uint8_t op)
{
    if (op <= MOP_JMP) return (mig_op)op;
    return MOP_UNKNOWN;
}

/* --- Dynamic string builder --- */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} str_buf;

static void sb_init(str_buf *sb)
{
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    sb->oom = 0;
}

static void sb_free(str_buf *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static int sb_reserve(str_buf *sb, size_t extra)
{
    if (sb->oom) return 0;
    if (sb->len + extra + 1 <= sb->cap) return 1;
    size_t ncap = sb->cap ? sb->cap * 2 : 512;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    char *nd = (char *)realloc(sb->data, ncap);
    if (!nd) {
        sb->oom = 1;
        return 0;
    }
    sb->data = nd;
    sb->cap = ncap;
    return 1;
}

static void sb_append_mem(str_buf *sb, const char *s, size_t n)
{
    if (!sb_reserve(sb, n)) return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(str_buf *sb, const char *s)
{
    sb_append_mem(sb, s, strlen(s));
}

static void sb_printf(str_buf *sb, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof(tmp)) {
        sb_append_mem(sb, tmp, (size_t)n);
        return;
    }
    if (!sb_reserve(sb, (size_t)n)) return;
    va_start(ap, fmt);
    vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb->len += (size_t)n;
}

static void sb_append_lua_str(str_buf *sb, const char *s, size_t n)
{
    sb_append_mem(sb, "\"", 1);
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\') sb_append_mem(sb, "\\\\", 2);
        else if (c == '"') sb_append_mem(sb, "\\\"", 2);
        else if (c == '\n') sb_append_mem(sb, "\\n", 2);
        else if (c == '\r') sb_append_mem(sb, "\\r", 2);
        else if (c == '\t') sb_append_mem(sb, "\\t", 2);
        else if (c >= 32 && c < 127) {
            char ch = (char)c;
            sb_append_mem(sb, &ch, 1);
        } else {
            sb_printf(sb, "\\%03u", (unsigned)c);
        }
    }
    sb_append_mem(sb, "\"", 1);
}

static void sb_append_lua_num(str_buf *sb, double d)
{
    if (isnan(d)) {
        sb_append(sb, "(0/0)");
    } else if (isinf(d)) {
        sb_append(sb, d < 0 ? "(-1/0)" : "(1/0)");
    } else {
        sb_printf(sb, "%.17g", d);
    }
}

/* --- Bytecode reader --- */
typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    int is_be;
    uint8_t version;
} bc_reader;

static int rd_byte(bc_reader *r, uint8_t *out)
{
    if (r->pos >= r->len) return 0;
    *out = r->data[r->pos++];
    return 1;
}

static int rd_u16(bc_reader *r, uint16_t *out)
{
    if (r->pos + 2 > r->len) return 0;
    if (r->is_be) {
        *out = (uint16_t)(((uint16_t)r->data[r->pos] << 8) | r->data[r->pos + 1]);
    } else {
        *out = (uint16_t)((uint16_t)r->data[r->pos] | ((uint16_t)r->data[r->pos + 1] << 8));
    }
    r->pos += 2;
    return 1;
}

static int rd_u32(bc_reader *r, uint32_t *out)
{
    if (r->pos + 4 > r->len) return 0;
    if (r->is_be) {
        *out = ((uint32_t)r->data[r->pos] << 24) |
               ((uint32_t)r->data[r->pos + 1] << 16) |
               ((uint32_t)r->data[r->pos + 2] << 8) |
               ((uint32_t)r->data[r->pos + 3]);
    } else {
        *out = ((uint32_t)r->data[r->pos]) |
               ((uint32_t)r->data[r->pos + 1] << 8) |
               ((uint32_t)r->data[r->pos + 2] << 16) |
               ((uint32_t)r->data[r->pos + 3] << 24);
    }
    r->pos += 4;
    return 1;
}

static int rd_uleb128(bc_reader *r, uint32_t *out)
{
    uint32_t v = 0;
    int shift = 0;
    for (;;) {
        if (r->pos >= r->len) return 0;
        uint8_t b = r->data[r->pos++];
        v |= (uint32_t)(b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) break;
        shift += 7;
        if (shift > 28) return 0;
    }
    *out = v;
    return 1;
}

static int rd_uleb128_33(bc_reader *r, uint32_t *out, int *out_isnum)
{
    if (r->pos >= r->len) return 0;
    uint8_t b0 = r->data[r->pos++];
    *out_isnum = (int)(b0 & 1u);
    uint32_t v = (uint32_t)(b0 >> 1);
    if (v >= 0x40u) {
        int sh = -1;
        v &= 0x3fu;
        for (;;) {
            if (r->pos >= r->len) return 0;
            uint8_t b = r->data[r->pos++];
            sh += 7;
            if (sh > 31) return 0;
            v |= (uint32_t)(b & 0x7fu) << sh;
            if (b < 0x80u) break;
        }
    }
    *out = v;
    return 1;
}

/* --- Parsed prototype structures --- */
typedef struct mig_ktabk {
    int type; /* MIG_KTAB_* */
    double num;
    char *str;
    size_t slen;
} mig_ktabk;

typedef struct mig_ktab {
    uint32_t narray;
    uint32_t nhash;
    mig_ktabk *arr;
    mig_ktabk *hkeys;
    mig_ktabk *hvals;
} mig_ktab;

typedef struct mig_proto mig_proto;

typedef struct mig_kgc {
    int type; /* MIG_KGC_* */
    char *str;
    size_t slen;
    mig_ktab *tab;
    mig_proto *child;
    uint64_t u64;
    int64_t i64;
} mig_kgc;

struct mig_proto {
    uint8_t flags;
    uint8_t numparams;
    uint8_t framesize;
    uint8_t sizeuv;
    uint32_t sizekgc;
    uint32_t sizekn;
    uint32_t sizebc;
    uint32_t *bc;
    uint16_t *uv;
    mig_kgc *kgc; /* indexed directly as in bytecode: idx d -> kgc[sizekgc - 1 - d] */
    double *knum;
};

static void free_ktabk(mig_ktabk *k)
{
    free(k->str);
    k->str = NULL;
}

static void free_ktab(mig_ktab *t)
{
    if (!t) return;
    if (t->arr) {
        for (uint32_t i = 0; i < t->narray; ++i) free_ktabk(&t->arr[i]);
        free(t->arr);
    }
    if (t->hkeys) {
        for (uint32_t i = 0; i < t->nhash; ++i) free_ktabk(&t->hkeys[i]);
        free(t->hkeys);
    }
    if (t->hvals) {
        for (uint32_t i = 0; i < t->nhash; ++i) free_ktabk(&t->hvals[i]);
        free(t->hvals);
    }
    free(t);
}

static void free_proto(mig_proto *p)
{
    if (!p) return;
    free(p->bc);
    free(p->uv);
    if (p->kgc) {
        for (uint32_t i = 0; i < p->sizekgc; ++i) {
            free(p->kgc[i].str);
            free_ktab(p->kgc[i].tab);
            free_proto(p->kgc[i].child);
        }
        free(p->kgc);
    }
    free(p->knum);
    free(p);
}

static int parse_ktabk(bc_reader *r, mig_ktabk *out)
{
    memset(out, 0, sizeof(*out));
    uint32_t tp = 0;
    if (!rd_uleb128(r, &tp)) return 0;
    if (tp >= MIG_KTAB_STR) {
        uint32_t slen = tp - MIG_KTAB_STR;
        if (r->pos + slen > r->len) return 0;
        out->type = MIG_KTAB_STR;
        out->slen = slen;
        out->str = (char *)malloc(slen + 1);
        if (!out->str) return 0;
        if (slen) memcpy(out->str, r->data + r->pos, slen);
        out->str[slen] = '\0';
        r->pos += slen;
        return 1;
    } else if (tp == MIG_KTAB_INT) {
        uint32_t iv = 0;
        if (!rd_uleb128(r, &iv)) return 0;
        out->type = MIG_KTAB_INT;
        out->num = (double)(int32_t)iv;
        return 1;
    } else if (tp == MIG_KTAB_NUM) {
        uint32_t lo = 0, hi = 0;
        if (!rd_uleb128(r, &lo) || !rd_uleb128(r, &hi)) return 0;
        uint64_t bits = ((uint64_t)hi << 32) | (uint64_t)lo;
        double d = 0.0;
        memcpy(&d, &bits, sizeof(d));
        out->type = MIG_KTAB_NUM;
        out->num = d;
        return 1;
    } else if (tp <= MIG_KTAB_TRUE) {
        out->type = (int)tp;
        return 1;
    }
    return 0;
}

static mig_ktab *parse_ktab(bc_reader *r)
{
    uint32_t narray = 0, nhash = 0;
    if (!rd_uleb128(r, &narray) || !rd_uleb128(r, &nhash)) return NULL;
    if (narray > 65536 || nhash > 65536) return NULL;
    mig_ktab *t = (mig_ktab *)calloc(1, sizeof(mig_ktab));
    if (!t) return NULL;
    t->narray = narray;
    t->nhash = nhash;
    if (narray) {
        t->arr = (mig_ktabk *)calloc(narray, sizeof(mig_ktabk));
        if (!t->arr) { free_ktab(t); return NULL; }
        for (uint32_t i = 0; i < narray; ++i) {
            if (!parse_ktabk(r, &t->arr[i])) { free_ktab(t); return NULL; }
        }
    }
    if (nhash) {
        t->hkeys = (mig_ktabk *)calloc(nhash, sizeof(mig_ktabk));
        t->hvals = (mig_ktabk *)calloc(nhash, sizeof(mig_ktabk));
        if (!t->hkeys || !t->hvals) { free_ktab(t); return NULL; }
        for (uint32_t i = 0; i < nhash; ++i) {
            if (!parse_ktabk(r, &t->hkeys[i]) || !parse_ktabk(r, &t->hvals[i])) {
                free_ktab(t);
                return NULL;
            }
        }
    }
    return t;
}

static void emit_ktabk(str_buf *sb, const mig_ktabk *k)
{
    switch (k->type) {
    case MIG_KTAB_NIL: sb_append(sb, "nil"); break;
    case MIG_KTAB_FALSE: sb_append(sb, "false"); break;
    case MIG_KTAB_TRUE: sb_append(sb, "true"); break;
    case MIG_KTAB_INT:
    case MIG_KTAB_NUM: sb_append_lua_num(sb, k->num); break;
    case MIG_KTAB_STR: sb_append_lua_str(sb, k->str, k->slen); break;
    default: sb_append(sb, "nil"); break;
    }
}

static void emit_ktab(str_buf *sb, const mig_ktab *t)
{
    sb_append(sb, "{");
    int first = 1;
    for (uint32_t i = 0; i < t->narray; ++i) {
        if (t->arr[i].type == MIG_KTAB_NIL) continue;
        if (!first) sb_append(sb, ",");
        first = 0;
        sb_printf(sb, "[%u]=", (unsigned)i);
        emit_ktabk(sb, &t->arr[i]);
    }
    for (uint32_t i = 0; i < t->nhash; ++i) {
        if (t->hvals[i].type == MIG_KTAB_NIL) continue;
        if (!first) sb_append(sb, ",");
        first = 0;
        sb_append(sb, "[");
        emit_ktabk(sb, &t->hkeys[i]);
        sb_append(sb, "]=");
        emit_ktabk(sb, &t->hvals[i]);
    }
    sb_append(sb, "}");
}

static const mig_kgc *get_kgc(const mig_proto *p, uint32_t d)
{
    if (d >= p->sizekgc) return NULL;
    return &p->kgc[p->sizekgc - 1 - d];
}

static void emit_pri(str_buf *sb, uint32_t d)
{
    if (d == 0) sb_append(sb, "nil");
    else if (d == 1) sb_append(sb, "false");
    else sb_append(sb, "true");
}

static int emit_proto_body(
    str_buf *sb,
    const mig_proto *p,
    uint8_t bc_version,
    int depth,
    char *errbuf,
    size_t errbuf_sz)
{
    if (depth > 32) {
        if (errbuf) snprintf(errbuf, errbuf_sz, "nested prototype depth exceeded");
        return 0;
    }

    /* Identify jump target PCs so we only emit ::_L<pc>:: where needed. */
    uint8_t *is_target = (uint8_t *)calloc(p->sizebc + 1, 1);
    if (!is_target) return 0;

    for (uint32_t pc = 0; pc < p->sizebc; ++pc) {
        uint32_t ins = p->bc[pc];
        uint8_t raw_op = (uint8_t)(ins & 0xffu);
        mig_op op = (bc_version == 1) ? map_op_v1(raw_op) : map_op_v2(raw_op);
        uint32_t d = ins >> 16;
        if (op == MOP_JMP || op == MOP_UCLO || op == MOP_LOOP || op == MOP_ILOOP ||
            op == MOP_FORI || op == MOP_JFORI || op == MOP_FORL || op == MOP_IFORL ||
            op == MOP_ITERL || op == MOP_IITERL || op == MOP_ISNEXT) {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            if (target >= 0 && (uint32_t)target <= p->sizebc) {
                is_target[target] = 1;
            }
        }
    }

    /* Function header */
    sb_append(sb, "function(");
    for (uint32_t i = 0; i < p->numparams; ++i) {
        if (i > 0) sb_append(sb, ",");
        sb_printf(sb, "_p%u", (unsigned)i);
    }
    if (p->flags & MIG_PROTO_VARARG) {
        if (p->numparams > 0) sb_append(sb, ",");
        sb_append(sb, "...");
    }
    sb_append(sb, ")\n");

    /*
    ** Force exact upvalue slot ordering (1..sizeuv) when depth == 0 so
    ** lmarshal's lua_setupvalue(L, -3, i) binds each upvalue to the right slot.
    */
    if (depth == 0 && p->sizeuv > 0) {
        sb_append(sb, "  if false then local _ = ");
        for (uint32_t i = 0; i < p->sizeuv; ++i) {
            if (i > 0) sb_append(sb, ",");
            sb_printf(sb, "_u%u", (unsigned)i);
        }
        sb_append(sb, " end\n");
    }

    /* Declare register locals _r0.._r(framesize-1). */
    uint32_t nregs = p->framesize > p->numparams ? p->framesize : p->numparams;
    if (nregs < 1) nregs = 1;
    sb_append(sb, "  local _m,_mn");
    if (p->flags & MIG_PROTO_VARARG) {
        sb_append(sb, ",_va,_van");
    }
    sb_append(sb, "\n");
    if (p->flags & MIG_PROTO_VARARG) {
        sb_append(sb, "  _va={...}; _van=select('#',...)\n");
    }
    /* Declare registers in chunks of 32 to avoid Lua parser limits on single local stmt. */
    for (uint32_t base = 0; base < nregs; base += 32) {
        uint32_t end = base + 32 < nregs ? base + 32 : nregs;
        sb_append(sb, "  local ");
        for (uint32_t r = base; r < end; ++r) {
            if (r > base) sb_append(sb, ",");
            sb_printf(sb, "_r%u", (unsigned)r);
        }
        sb_append(sb, "\n");
    }
    for (uint32_t i = 0; i < p->numparams; ++i) {
        sb_printf(sb, "  _r%u=_p%u\n", (unsigned)i, (unsigned)i);
    }

    int ok = 1;
    for (uint32_t pc = 0; pc < p->sizebc && ok; ++pc) {
        if (is_target[pc]) {
            sb_printf(sb, "  ::_L%u::\n", (unsigned)pc);
        }

        uint32_t ins = p->bc[pc];
        uint8_t raw_op = (uint8_t)(ins & 0xffu);
        uint32_t a = (ins >> 8) & 0xffu;
        uint32_t c = (ins >> 16) & 0xffu;
        uint32_t b = (ins >> 24) & 0xffu;
        uint32_t d = (ins >> 16) & 0xffffu;
        mig_op op = (bc_version == 1) ? map_op_v1(raw_op) : map_op_v2(raw_op);

        /* Handle conditional ops (always followed by JMP at pc+1). */
        if (op <= MOP_ISF) {
            if (pc + 1 >= p->sizebc) {
                if (errbuf) snprintf(errbuf, errbuf_sz, "truncated conditional at pc %u", (unsigned)pc);
                ok = 0;
                break;
            }
            uint32_t jmp_ins = p->bc[pc + 1];
            uint32_t jd = jmp_ins >> 16;
            int32_t target = (int32_t)(pc + 1) + 1 + ((int32_t)jd - MIG_BCBIAS_J);
            if (target < 0 || (uint32_t)target > p->sizebc) {
                if (errbuf) snprintf(errbuf, errbuf_sz, "bad jump target %d", (int)target);
                ok = 0;
                break;
            }
            sb_append(sb, "  if ");
            switch (op) {
            case MOP_ISLT: sb_printf(sb, "(_r%u < _r%u)", a, d); break;
            case MOP_ISGE: sb_printf(sb, "not (_r%u < _r%u)", a, d); break;
            case MOP_ISLE: sb_printf(sb, "(_r%u <= _r%u)", a, d); break;
            case MOP_ISGT: sb_printf(sb, "not (_r%u <= _r%u)", a, d); break;
            case MOP_ISEQV: sb_printf(sb, "(_r%u == _r%u)", a, d); break;
            case MOP_ISNEV: sb_printf(sb, "(_r%u ~= _r%u)", a, d); break;
            case MOP_ISEQS:
            case MOP_ISNES: {
                const mig_kgc *k = get_kgc(p, d);
                if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
                sb_printf(sb, "(_r%u %s ", a, op == MOP_ISEQS ? "==" : "~=");
                sb_append_lua_str(sb, k->str, k->slen);
                sb_append(sb, ")");
                break;
            }
            case MOP_ISEQN:
            case MOP_ISNEN:
                if (d >= p->sizekn) { ok = 0; break; }
                sb_printf(sb, "(_r%u %s ", a, op == MOP_ISEQN ? "==" : "~=");
                sb_append_lua_num(sb, p->knum[d]);
                sb_append(sb, ")");
                break;
            case MOP_ISEQP:
            case MOP_ISNEP:
                sb_printf(sb, "(_r%u %s ", a, op == MOP_ISEQP ? "==" : "~=");
                emit_pri(sb, d);
                sb_append(sb, ")");
                break;
            case MOP_ISTC:
                sb_printf(sb, "_r%u then _r%u=_r%u; goto _L%d end\n", d, a, d, (int)target);
                pc++; /* skip paired JMP */
                continue;
            case MOP_ISFC:
                sb_printf(sb, "not _r%u then _r%u=_r%u; goto _L%d end\n", d, a, d, (int)target);
                pc++; /* skip paired JMP */
                continue;
            case MOP_IST:
                sb_printf(sb, "_r%u", d);
                break;
            case MOP_ISF:
                sb_printf(sb, "not _r%u", d);
                break;
            default:
                ok = 0;
                break;
            }
            if (!ok) break;
            sb_printf(sb, " then goto _L%d end\n", (int)target);
            pc++; /* skip paired JMP */
            continue;
        }

        switch (op) {
        case MOP_MOV:
            sb_printf(sb, "  _r%u=_r%u\n", a, d);
            break;
        case MOP_NOT:
            sb_printf(sb, "  _r%u=not _r%u\n", a, d);
            break;
        case MOP_UNM:
            sb_printf(sb, "  _r%u=-_r%u\n", a, d);
            break;
        case MOP_LEN:
            sb_printf(sb, "  _r%u=#_r%u\n", a, d);
            break;
        case MOP_ADDVN: case MOP_SUBVN: case MOP_MULVN: case MOP_DIVVN: case MOP_MODVN: {
            if (c >= p->sizekn) { ok = 0; break; }
            const char *sym = op == MOP_ADDVN ? "+" : op == MOP_SUBVN ? "-" :
                              op == MOP_MULVN ? "*" : op == MOP_DIVVN ? "/" : "%";
            sb_printf(sb, "  _r%u=_r%u %s ", a, b, sym);
            sb_append_lua_num(sb, p->knum[c]);
            sb_append(sb, "\n");
            break;
        }
        case MOP_ADDNV: case MOP_SUBNV: case MOP_MULNV: case MOP_DIVNV: case MOP_MODNV: {
            if (c >= p->sizekn) { ok = 0; break; }
            const char *sym = op == MOP_ADDNV ? "+" : op == MOP_SUBNV ? "-" :
                              op == MOP_MULNV ? "*" : op == MOP_DIVNV ? "/" : "%";
            sb_printf(sb, "  _r%u=", a);
            sb_append_lua_num(sb, p->knum[c]);
            sb_printf(sb, " %s _r%u\n", sym, b);
            break;
        }
        case MOP_ADDVV: case MOP_SUBVV: case MOP_MULVV: case MOP_DIVVV: case MOP_MODVV: {
            const char *sym = op == MOP_ADDVV ? "+" : op == MOP_SUBVV ? "-" :
                              op == MOP_MULVV ? "*" : op == MOP_DIVVV ? "/" : "%";
            sb_printf(sb, "  _r%u=_r%u %s _r%u\n", a, b, sym, c);
            break;
        }
        case MOP_POW:
            sb_printf(sb, "  _r%u=_r%u ^ _r%u\n", a, b, c);
            break;
        case MOP_CAT:
            sb_printf(sb, "  _r%u=", a);
            for (uint32_t r = b; r <= c; ++r) {
                if (r > b) sb_append(sb, "..");
                sb_printf(sb, "_r%u", r);
            }
            sb_append(sb, "\n");
            break;
        case MOP_KSTR: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_printf(sb, "  _r%u=", a);
            sb_append_lua_str(sb, k->str, k->slen);
            sb_append(sb, "\n");
            break;
        }
        case MOP_KCDATA: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k) { ok = 0; break; }
            if (k->type == MIG_KGC_I64) {
                sb_printf(sb, "  _r%u=%lldLL\n", a, (long long)k->i64);
            } else if (k->type == MIG_KGC_U64) {
                sb_printf(sb, "  _r%u=%lluULL\n", a, (unsigned long long)k->u64);
            } else {
                sb_printf(sb, "  _r%u=nil\n", a);
            }
            break;
        }
        case MOP_KSHORT:
            sb_printf(sb, "  _r%u=%d\n", a, (int)(int16_t)d);
            break;
        case MOP_KNUM:
            if (d >= p->sizekn) { ok = 0; break; }
            sb_printf(sb, "  _r%u=", a);
            sb_append_lua_num(sb, p->knum[d]);
            sb_append(sb, "\n");
            break;
        case MOP_KPRI:
            sb_printf(sb, "  _r%u=", a);
            emit_pri(sb, d);
            sb_append(sb, "\n");
            break;
        case MOP_KNIL:
            for (uint32_t r = a; r <= d; ++r) {
                sb_printf(sb, "  _r%u=nil\n", r);
            }
            break;
        case MOP_UGET:
            sb_printf(sb, "  _r%u=_u%u\n", a, d);
            break;
        case MOP_USETV:
            sb_printf(sb, "  _u%u=_r%u\n", a, d);
            break;
        case MOP_USETS: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_printf(sb, "  _u%u=", a);
            sb_append_lua_str(sb, k->str, k->slen);
            sb_append(sb, "\n");
            break;
        }
        case MOP_USETN:
            if (d >= p->sizekn) { ok = 0; break; }
            sb_printf(sb, "  _u%u=", a);
            sb_append_lua_num(sb, p->knum[d]);
            sb_append(sb, "\n");
            break;
        case MOP_USETP:
            sb_printf(sb, "  _u%u=", a);
            emit_pri(sb, d);
            sb_append(sb, "\n");
            break;
        case MOP_UCLO: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            if (target != (int32_t)(pc + 1)) {
                sb_printf(sb, "  goto _L%d\n", (int)target);
            }
            break;
        }
        case MOP_FNEW: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_CHILD || !k->child) { ok = 0; break; }
            const mig_proto *cp = k->child;
            sb_printf(sb, "  _r%u=(function(", a);
            for (uint32_t i = 0; i < cp->sizeuv; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_u%u", (unsigned)i);
            }
            sb_append(sb, ") return ");
            if (!emit_proto_body(sb, cp, bc_version, depth + 1, errbuf, errbuf_sz)) {
                ok = 0;
                break;
            }
            sb_append(sb, " end)(");
            for (uint32_t i = 0; i < cp->sizeuv; ++i) {
                if (i > 0) sb_append(sb, ",");
                uint16_t uv = cp->uv[i];
                if (uv & MIG_PROTO_UV_LOCAL) {
                    sb_printf(sb, "_r%u", (unsigned)(uv & 0xffu));
                } else {
                    sb_printf(sb, "_u%u", (unsigned)(uv & 0xffu));
                }
            }
            sb_append(sb, ")\n");
            break;
        }
        case MOP_TNEW:
            sb_printf(sb, "  _r%u={}\n", a);
            break;
        case MOP_TDUP: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_TAB || !k->tab) { ok = 0; break; }
            sb_printf(sb, "  _r%u=", a);
            emit_ktab(sb, k->tab);
            sb_append(sb, "\n");
            break;
        }
        case MOP_GGET: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_printf(sb, "  _r%u=_G[", a);
            sb_append_lua_str(sb, k->str, k->slen);
            sb_append(sb, "]\n");
            break;
        }
        case MOP_GSET: {
            const mig_kgc *k = get_kgc(p, d);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_append(sb, "  _G[");
            sb_append_lua_str(sb, k->str, k->slen);
            sb_printf(sb, "]=_r%u\n", a);
            break;
        }
        case MOP_TGETV:
        case MOP_TGETR:
            sb_printf(sb, "  _r%u=_r%u[_r%u]\n", a, b, c);
            break;
        case MOP_TGETS: {
            const mig_kgc *k = get_kgc(p, c);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_printf(sb, "  _r%u=_r%u[", a, b);
            sb_append_lua_str(sb, k->str, k->slen);
            sb_append(sb, "]\n");
            break;
        }
        case MOP_TGETB:
            sb_printf(sb, "  _r%u=_r%u[%u]\n", a, b, c);
            break;
        case MOP_TSETV:
        case MOP_TSETR:
            sb_printf(sb, "  _r%u[_r%u]=_r%u\n", b, c, a);
            break;
        case MOP_TSETS: {
            const mig_kgc *k = get_kgc(p, c);
            if (!k || k->type != MIG_KGC_STR) { ok = 0; break; }
            sb_printf(sb, "  _r%u[", b);
            sb_append_lua_str(sb, k->str, k->slen);
            sb_printf(sb, "]=_r%u\n", a);
            break;
        }
        case MOP_TSETB:
            sb_printf(sb, "  _r%u[%u]=_r%u\n", b, c, a);
            break;
        case MOP_TSETM: {
            if (d >= p->sizekn) { ok = 0; break; }
            /* Low 32 bits of knum[d] hold the starting integer array index. */
            uint64_t bits = 0;
            memcpy(&bits, &p->knum[d], sizeof(bits));
            uint32_t start_idx = (uint32_t)(bits & 0xffffffffu);
            sb_printf(sb, "  for _i=1,_mn do _r%u[%u+_i-1]=_m[_i] end\n", a - 1, start_idx);
            break;
        }
        case MOP_CALL: {
            uint32_t nargs = c > 0 ? c - 1 : 0;
            if (b == 0) {
                /* Multiple return values stored into _m / _mn (and _rA for convenience). */
                sb_printf(sb, "  _m={_r%u(", a);
                for (uint32_t i = 0; i < nargs; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + 1 + i);
                }
                sb_printf(sb, ")}; _mn=#_m; _r%u=_m[1]\n", a);
            } else if (b == 1) {
                sb_printf(sb, "  _r%u(", a);
                for (uint32_t i = 0; i < nargs; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + 1 + i);
                }
                sb_append(sb, ")\n");
            } else {
                uint32_t nres = b - 1;
                sb_append(sb, "  ");
                for (uint32_t i = 0; i < nres; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + i);
                }
                sb_printf(sb, "=_r%u(", a);
                for (uint32_t i = 0; i < nargs; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + 1 + i);
                }
                sb_append(sb, ")\n");
            }
            break;
        }
        case MOP_CALLM: {
            uint32_t nfixed = c;
            if (b == 0) {
                sb_printf(sb, "  _m={_r%u(", a);
            } else if (b == 1) {
                sb_printf(sb, "  _r%u(", a);
            } else {
                sb_append(sb, "  ");
                for (uint32_t i = 0; i < b - 1; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + i);
                }
                sb_printf(sb, "=_r%u(", a);
            }
            for (uint32_t i = 0; i < nfixed; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_r%u", a + 1 + i);
            }
            if (nfixed > 0) sb_append(sb, ",");
            sb_append(sb, "unpack(_m,1,_mn))");
            if (b == 0) sb_printf(sb, "}; _mn=#_m; _r%u=_m[1]", a);
            sb_append(sb, "\n");
            break;
        }
        case MOP_CALLT: {
            uint32_t nargs = d > 0 ? d - 1 : 0;
            sb_printf(sb, "  do return _r%u(", a);
            for (uint32_t i = 0; i < nargs; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_r%u", a + 1 + i);
            }
            sb_append(sb, ") end\n");
            break;
        }
        case MOP_CALLMT: {
            sb_printf(sb, "  do return _r%u(", a);
            for (uint32_t i = 0; i < d; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_r%u", a + 1 + i);
            }
            if (d > 0) sb_append(sb, ",");
            sb_append(sb, "unpack(_m,1,_mn)) end\n");
            break;
        }
        case MOP_VARG: {
            if (b == 0) {
                sb_append(sb, "  _m=_va; _mn=_van\n");
            } else {
                for (uint32_t i = 0; i < b - 1; ++i) {
                    sb_printf(sb, "  _r%u=_va[%u]\n", a + i, i + 1);
                }
            }
            break;
        }
        case MOP_ITERC:
        case MOP_ITERN: {
            uint32_t nres = b > 0 ? b - 1 : 0;
            if (nres > 0) {
                sb_append(sb, "  ");
                for (uint32_t i = 0; i < nres; ++i) {
                    if (i > 0) sb_append(sb, ",");
                    sb_printf(sb, "_r%u", a + i);
                }
                sb_printf(sb, "=_r%u(_r%u,_r%u)\n", a - 3, a - 2, a - 1);
            }
            break;
        }
        case MOP_ISNEXT: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            sb_printf(sb, "  goto _L%d\n", (int)target);
            break;
        }
        case MOP_RET0:
            sb_append(sb, "  do return end\n");
            break;
        case MOP_RET1:
            sb_printf(sb, "  do return _r%u end\n", a);
            break;
        case MOP_RET: {
            uint32_t nres = d > 0 ? d - 1 : 0;
            sb_append(sb, "  do return ");
            for (uint32_t i = 0; i < nres; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_r%u", a + i);
            }
            sb_append(sb, " end\n");
            break;
        }
        case MOP_RETM: {
            sb_append(sb, "  do return ");
            for (uint32_t i = 0; i < d; ++i) {
                if (i > 0) sb_append(sb, ",");
                sb_printf(sb, "_r%u", a + i);
            }
            if (d > 0) sb_append(sb, ",");
            sb_append(sb, "unpack(_m,1,_mn) end\n");
            break;
        }
        case MOP_FORI:
        case MOP_JFORI: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            sb_printf(sb, "  _r%u=tonumber(_r%u); _r%u=tonumber(_r%u); _r%u=tonumber(_r%u)\n",
                      a, a, a + 1, a + 1, a + 2, a + 2);
            sb_printf(sb, "  if (_r%u>=0 and _r%u>_r%u) or (_r%u<0 and _r%u<_r%u) then goto _L%d end\n",
                      a + 2, a, a + 1, a + 2, a, a + 1, (int)target);
            sb_printf(sb, "  _r%u=_r%u\n", a + 3, a);
            break;
        }
        case MOP_FORL:
        case MOP_IFORL: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            sb_printf(sb, "  _r%u=_r%u+_r%u\n", a, a, a + 2);
            sb_printf(sb, "  if (_r%u>=0 and _r%u<=_r%u) or (_r%u<0 and _r%u>=_r%u) then _r%u=_r%u; goto _L%d end\n",
                      a + 2, a, a + 1, a + 2, a, a + 1, a + 3, a, (int)target);
            break;
        }
        case MOP_ITERL:
        case MOP_IITERL: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            sb_printf(sb, "  if _r%u~=nil then _r%u=_r%u; goto _L%d end\n", a, a - 1, a, (int)target);
            break;
        }
        case MOP_LOOP:
        case MOP_ILOOP:
            /* Loop hint no-op in source form */
            break;
        case MOP_JMP: {
            int32_t target = (int32_t)pc + 1 + ((int32_t)d - MIG_BCBIAS_J);
            sb_printf(sb, "  goto _L%d\n", (int)target);
            break;
        }
        default:
            if (errbuf) snprintf(errbuf, errbuf_sz, "unsupported legacy opcode %u at pc %u", (unsigned)raw_op, (unsigned)pc);
            ok = 0;
            break;
        }
    }

    if (ok && is_target[p->sizebc]) {
        sb_printf(sb, "  ::_L%u::\n", (unsigned)p->sizebc);
    }
    sb_append(sb, "end");
    free(is_target);
    return ok && !sb->oom;
}

int lj_bc_needs_migration(const char *data, size_t len)
{
    if (!data || len < 5) return 0;
    if ((uint8_t)data[0] != MIG_HEAD1 ||
        (uint8_t)data[1] != MIG_HEAD2 ||
        (uint8_t)data[2] != MIG_HEAD3) {
        return 0;
    }
    uint8_t version = (uint8_t)data[3];
    uint8_t flags = (uint8_t)data[4];
    if (version == 1) return 1;
    if (version == 2 && (flags & MIG_F_FR2) == 0) return 1;
    return 0;
}

int lj_bc_migrate_to_lua_source(
    const char *data,
    size_t len,
    char **out_src,
    size_t *out_len,
    char *errbuf,
    size_t errbuf_sz)
{
    if (out_src) *out_src = NULL;
    if (out_len) *out_len = 0;
    if (!lj_bc_needs_migration(data, len)) {
        if (errbuf) snprintf(errbuf, errbuf_sz, "input is not legacy LuaJIT bytecode");
        return -1;
    }

    bc_reader r;
    r.data = (const uint8_t *)data;
    r.len = len;
    r.pos = 3;
    r.version = r.data[r.pos++];

    uint32_t hdr_flags = 0;
    if (!rd_uleb128(&r, &hdr_flags)) {
        if (errbuf) snprintf(errbuf, errbuf_sz, "truncated bytecode header flags");
        return -1;
    }
    r.is_be = (hdr_flags & MIG_F_BE) != 0;

    /* Optional chunkname when not stripped. */
    if ((hdr_flags & MIG_F_STRIP) == 0) {
        uint32_t namelen = 0;
        if (!rd_uleb128(&r, &namelen) || r.pos + namelen > r.len) {
            if (errbuf) snprintf(errbuf, errbuf_sz, "truncated bytecode chunkname");
            return -1;
        }
        r.pos += namelen;
    }

    /* Prototype stack for nested child protos. */
    mig_proto *pstack[128];
    int ptop = 0;

    for (;;) {
        uint32_t plen = 0;
        if (!rd_uleb128(&r, &plen)) {
            if (errbuf) snprintf(errbuf, errbuf_sz, "truncated prototype length");
            goto fail;
        }
        if (plen == 0) break;
        if (r.pos + plen > r.len) {
            if (errbuf) snprintf(errbuf, errbuf_sz, "prototype exceeds buffer");
            goto fail;
        }
        size_t proto_end = r.pos + plen;

        mig_proto *p = (mig_proto *)calloc(1, sizeof(mig_proto));
        if (!p) goto fail;

        uint32_t sizedbg = 0, firstline = 0, numline = 0;
        if (!rd_byte(&r, &p->flags) ||
            !rd_byte(&r, &p->numparams) ||
            !rd_byte(&r, &p->framesize) ||
            !rd_byte(&r, &p->sizeuv) ||
            !rd_uleb128(&r, &p->sizekgc) ||
            !rd_uleb128(&r, &p->sizekn) ||
            !rd_uleb128(&r, &p->sizebc)) {
            free_proto(p);
            if (errbuf) snprintf(errbuf, errbuf_sz, "truncated prototype header");
            goto fail;
        }
        if ((hdr_flags & MIG_F_STRIP) == 0) {
            if (!rd_uleb128(&r, &sizedbg)) {
                free_proto(p);
                goto fail;
            }
            if (sizedbg) {
                if (!rd_uleb128(&r, &firstline) || !rd_uleb128(&r, &numline)) {
                    free_proto(p);
                    goto fail;
                }
            }
        }

        if (p->sizebc > 0) {
            p->bc = (uint32_t *)calloc(p->sizebc, sizeof(uint32_t));
            if (!p->bc) { free_proto(p); goto fail; }
            for (uint32_t i = 0; i < p->sizebc; ++i) {
                if (!rd_u32(&r, &p->bc[i])) { free_proto(p); goto fail; }
            }
        }
        if (p->sizeuv > 0) {
            p->uv = (uint16_t *)calloc(p->sizeuv, sizeof(uint16_t));
            if (!p->uv) { free_proto(p); goto fail; }
            for (uint32_t i = 0; i < p->sizeuv; ++i) {
                if (!rd_u16(&r, &p->uv[i])) { free_proto(p); goto fail; }
            }
        }
        if (p->sizekgc > 0) {
            p->kgc = (mig_kgc *)calloc(p->sizekgc, sizeof(mig_kgc));
            if (!p->kgc) { free_proto(p); goto fail; }
            for (uint32_t i = 0; i < p->sizekgc; ++i) {
                uint32_t tp = 0;
                if (!rd_uleb128(&r, &tp)) { free_proto(p); goto fail; }
                if (tp >= MIG_KGC_STR) {
                    uint32_t slen = tp - MIG_KGC_STR;
                    if (r.pos + slen > proto_end) { free_proto(p); goto fail; }
                    p->kgc[i].type = MIG_KGC_STR;
                    p->kgc[i].slen = slen;
                    p->kgc[i].str = (char *)malloc(slen + 1);
                    if (!p->kgc[i].str) { free_proto(p); goto fail; }
                    if (slen) memcpy(p->kgc[i].str, r.data + r.pos, slen);
                    p->kgc[i].str[slen] = '\0';
                    r.pos += slen;
                } else if (tp == MIG_KGC_TAB) {
                    p->kgc[i].type = MIG_KGC_TAB;
                    p->kgc[i].tab = parse_ktab(&r);
                    if (!p->kgc[i].tab) { free_proto(p); goto fail; }
                } else if (tp == MIG_KGC_I64 || tp == MIG_KGC_U64) {
                    uint32_t lo = 0, hi = 0;
                    if (!rd_uleb128(&r, &lo) || !rd_uleb128(&r, &hi)) { free_proto(p); goto fail; }
                    p->kgc[i].type = (int)tp;
                    p->kgc[i].u64 = ((uint64_t)hi << 32) | lo;
                    p->kgc[i].i64 = (int64_t)p->kgc[i].u64;
                } else if (tp == MIG_KGC_COMPLEX) {
                    uint32_t d1, d2, d3, d4;
                    if (!rd_uleb128(&r, &d1) || !rd_uleb128(&r, &d2) ||
                        !rd_uleb128(&r, &d3) || !rd_uleb128(&r, &d4)) {
                        free_proto(p);
                        goto fail;
                    }
                    p->kgc[i].type = MIG_KGC_COMPLEX;
                } else if (tp == MIG_KGC_CHILD) {
                    if (ptop <= 0) { free_proto(p); goto fail; }
                    p->kgc[i].type = MIG_KGC_CHILD;
                    p->kgc[i].child = pstack[--ptop];
                } else {
                    free_proto(p);
                    goto fail;
                }
            }
        }
        if (p->sizekn > 0) {
            p->knum = (double *)calloc(p->sizekn, sizeof(double));
            if (!p->knum) { free_proto(p); goto fail; }
            for (uint32_t i = 0; i < p->sizekn; ++i) {
                uint32_t lo = 0;
                int isnum = 0;
                if (!rd_uleb128_33(&r, &lo, &isnum)) { free_proto(p); goto fail; }
                if (isnum) {
                    uint32_t hi = 0;
                    if (!rd_uleb128(&r, &hi)) { free_proto(p); goto fail; }
                    uint64_t bits = ((uint64_t)hi << 32) | (uint64_t)lo;
                    memcpy(&p->knum[i], &bits, sizeof(double));
                } else {
                    p->knum[i] = (double)(int32_t)lo;
                }
            }
        }

        /* Skip remaining debug info inside this prototype. */
        r.pos = proto_end;

        if (ptop >= (int)(sizeof(pstack) / sizeof(pstack[0]))) {
            free_proto(p);
            if (errbuf) snprintf(errbuf, errbuf_sz, "prototype stack overflow");
            goto fail;
        }
        pstack[ptop++] = p;
    }

    if (ptop != 1) {
        if (errbuf) snprintf(errbuf, errbuf_sz, "unexpected prototype stack depth %d", ptop);
        goto fail;
    }

    mig_proto *root = pstack[0];
    str_buf sb;
    sb_init(&sb);

    if (root->sizeuv > 0) {
        sb_append(&sb, "local ");
        for (uint32_t i = 0; i < root->sizeuv; ++i) {
            if (i > 0) sb_append(&sb, ",");
            sb_printf(&sb, "_u%u", (unsigned)i);
        }
        sb_append(&sb, "\n");
    }
    sb_append(&sb, "return ");

    int emitted = emit_proto_body(&sb, root, r.version, 0, errbuf, errbuf_sz);
    free_proto(root);
    pstack[0] = NULL;
    ptop = 0;

    if (!emitted || sb.oom || !sb.data) {
        sb_free(&sb);
        return -1;
    }

    if (out_src) *out_src = sb.data;
    else free(sb.data);
    if (out_len) *out_len = sb.len;
    return 0;

fail:
    while (ptop > 0) {
        free_proto(pstack[--ptop]);
    }
    return -1;
}

int lj_bc_load_migrated(
    lua_State *L,
    const char *data,
    size_t len,
    const char *chunkname)
{
    char *src = NULL;
    size_t src_len = 0;
    char errbuf[256] = {0};

    if (lj_bc_migrate_to_lua_source(data, len, &src, &src_len, errbuf, sizeof(errbuf)) != 0) {
        lua_pushfstring(L, "legacy bytecode migration failed: %s", errbuf[0] ? errbuf : "unknown error");
        return LUA_ERRSYNTAX;
    }

    int load_rc = luaL_loadbuffer(L, src, src_len, chunkname ? chunkname : "=marshal_migrated");
    free(src);
    if (load_rc != 0) {
        return load_rc;
    }

    /* Call the outer factory chunk to obtain the inner closure with exact upvalue slots. */
    int call_rc = lua_pcall(L, 0, 1, 0);
    if (call_rc != 0) {
        return call_rc;
    }
    return 0;
}
