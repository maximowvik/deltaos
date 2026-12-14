/* Compact backtracking ERE engine for GNU nano on DeltaOS.
 * Supports groups/captures, alternation, greedy/lazy quantifiers,
 * intervals, classes + POSIX character classes, anchors, REG_ICASE,
 * REG_NEWLINE, REG_NOTBOL/NOTEOL, REG_STARTEND, GNU escapes
 * (\b \B \< \> \w \W \s \S \d \D) and backreferences \1..\9. */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <regex.h>

enum { N_EMPTY, N_CHAR, N_ANY, N_CLASS, N_ANCHOR, N_GROUP, N_SEQ, N_ALT, N_REPEAT, N_BACKREF };
enum { ANCHOR_BOL, ANCHOR_EOL, ANCHOR_WB, ANCHOR_NWB, ANCHOR_BOW, ANCHOR_EOW };

typedef struct node {
    int type;
    int c;
    unsigned char bits[32];
    int group;
    int anchor;
    int backref;
    int min, max, greedy;
    struct node **child;
    int nchild, capchild;
} node_t;

typedef struct { unsigned char bits[32]; } class_t;
enum { I_CHAR, I_ANY, I_CLASS, I_MATCH, I_JMP, I_SPLIT, I_SAVE, I_ASSERT, I_BACKREF };
typedef struct { int op, c, cls, x, y, slot, anchor, backref; } instr_t;
typedef struct {
    instr_t *code; int ncode, capcode;
    class_t *classes; int nclass, capclass;
    int ngroups, cflags;
} compiled_t;

typedef struct {
    const char *p;
    int err, ngroups;
} parser_t;

static void bit_set(unsigned char *bits, int c) { bits[(c >> 3) & 31] |= (unsigned char)(1u << (c & 7)); }
static int bit_get(const unsigned char *bits, int c) { return (bits[(c >> 3) & 31] >> (c & 7)) & 1; }
static int is_word_char(int c) { return isalnum((unsigned char)c) || c == '_'; }
static int fold(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static node_t *new_node(int type) {
    node_t *n = calloc(1, sizeof(*n));
    if (n) n->type = type;
    return n;
}
static int node_add(node_t *p, node_t *c) {
    if (p->nchild >= p->capchild) {
        int nc = p->capchild ? p->capchild * 2 : 4;
        node_t **arr = realloc(p->child, (size_t)nc * sizeof(node_t *));
        if (!arr) return -1;
        p->child = arr; p->capchild = nc;
    }
    p->child[p->nchild++] = c;
    return 0;
}
static void node_free(node_t *n) {
    int i;
    if (!n) return;
    for (i = 0; i < n->nchild; i++) node_free(n->child[i]);
    free(n->child);
    free(n);
}
static void class_pred(unsigned char *bits, int kind) {
    int c;
    memset(bits, 0, 32);
    for (c = 1; c < 256; c++) {
        int ok = 0;
        switch (kind) {
            case 'd': ok = isdigit(c); break;
            case 's': ok = isspace(c); break;
            case 'w': ok = is_word_char(c); break;
            case 'a': ok = isalpha(c); break;
            case 'l': ok = islower(c); break;
            case 'u': ok = isupper(c); break;
            case 'x': ok = isxdigit(c); break;
            case 'p': ok = ispunct(c); break;
            case 'g': ok = isgraph(c); break;
            case 'c': ok = iscntrl(c); break;
            case 'n': ok = isalnum(c); break;
            case ' ': ok = (c == ' '); break;
            default: ok = 0; break;
        }
        if (ok) bit_set(bits, c);
    }
}
static void class_invert(unsigned char *bits) {
    int i;
    for (i = 0; i < 32; i++) bits[i] = (unsigned char)~bits[i];
    bits[0] &= (unsigned char)~1u; /* NUL never matches a char */
}
static node_t *make_class_node(const unsigned char *bits) {
    node_t *n = new_node(N_CLASS);
    if (n) memcpy(n->bits, bits, 32);
    return n;
}
static int esc_char(int c) {
    switch (c) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case 'f': return '\f';
        case 'v': return '\v';
        case 'a': return '\a';
        case 'b': return '\b';
        default: return c;
    }
}
static node_t *parse_alt(parser_t *ps);

static int parse_class_char(parser_t *ps, int *out) {
    unsigned char c = (unsigned char)*ps->p;
    if (!c) return -1;
    ps->p++;
    if (c == '\\') {
        unsigned char e = (unsigned char)*ps->p;
        if (!e) return -1;
        ps->p++;
        *out = esc_char(e);
        return 0;
    }
    *out = c;
    return 0;
}

static node_t *parse_class(parser_t *ps) {
    unsigned char bits[32];
    int negate = 0, first = 1;
    node_t *n;
    memset(bits, 0, sizeof(bits));
    ps->p++; /* '[' */
    if (*ps->p == '^') { negate = 1; ps->p++; }
    if (*ps->p == ']') { bit_set(bits, ']'); ps->p++; first = 0; }
    for (;;) {
        int lo;
        if (*ps->p == '\0') { ps->err = REG_EBRACK; return NULL; }
        if (*ps->p == ']' && !first) { ps->p++; break; }
        first = 0;
        /* POSIX [:class:] */
        if (ps->p[0] == '[' && ps->p[1] == ':') {
            const char *end = strstr(ps->p + 2, ":]");
            if (end) {
                char name[32]; size_t nl = (size_t)(end - (ps->p + 2));
                unsigned char cb[32]; int i;
                if (nl >= sizeof(name)) nl = sizeof(name) - 1;
                memcpy(name, ps->p + 2, nl); name[nl] = '\0';
                {
                    int kind = 0;
                    if (!strcmp(name, "alpha")) kind = 'a';
                    else if (!strcmp(name, "digit")) kind = 'd';
                    else if (!strcmp(name, "alnum")) kind = 'n';
                    else if (!strcmp(name, "space")) kind = 's';
                    else if (!strcmp(name, "word")) kind = 'w';
                    else if (!strcmp(name, "lower")) kind = 'l';
                    else if (!strcmp(name, "upper")) kind = 'u';
                    else if (!strcmp(name, "xdigit")) kind = 'x';
                    else if (!strcmp(name, "punct")) kind = 'p';
                    else if (!strcmp(name, "graph")) kind = 'g';
                    else if (!strcmp(name, "cntrl")) kind = 'c';
                    else if (!strcmp(name, "blank")) kind = ' ';
                    else if (!strcmp(name, "print")) kind = 'g';
                    if (!kind) { ps->err = REG_ECTYPE; return NULL; }
                    class_pred(cb, kind);
                    if (kind == ' ') { memset(cb, 0, 32); bit_set(cb, ' '); bit_set(cb, '\t'); }
                    if (!strcmp(name, "print")) { memset(cb, 0, 32); for (i = 32; i < 127; i++) bit_set(cb, i); }
                    for (i = 0; i < 32; i++) bits[i] |= cb[i];
                }
                ps->p = end + 2;
                continue;
            }
        }
        /* class escapes \d \s \w etc. */
        if (ps->p[0] == '\\' && strchr("dswDW", ps->p[1])) {
            unsigned char cb[32]; int k = ps->p[1], i;
            class_pred(cb, fold(k));
            if (k >= 'A' && k <= 'Z') class_invert(cb);
            for (i = 0; i < 32; i++) bits[i] |= cb[i];
            ps->p += 2;
            continue;
        }
        if (parse_class_char(ps, &lo) < 0) { ps->err = REG_EBRACK; return NULL; }
        if (*ps->p == '-' && ps->p[1] != '\0' && ps->p[1] != ']') {
            int hi, c;
            ps->p++;
            if (parse_class_char(ps, &hi) < 0) { ps->err = REG_EBRACK; return NULL; }
            if (hi < lo) { ps->err = REG_ERANGE; return NULL; }
            for (c = lo; c <= hi && c < 256; c++) bit_set(bits, c);
        } else {
            bit_set(bits, lo & 255);
        }
    }
    if (negate) class_invert(bits);
    n = make_class_node(bits);
    return n;
}

static node_t *parse_atom(parser_t *ps, int at_start) {
    unsigned char c = (unsigned char)*ps->p;
    node_t *n;
    if (c == '\0') { ps->err = REG_EBRACE; return NULL; }
    if (c == '(') {
        int g = ++ps->ngroups;
        node_t *inner;
        ps->p++;
        inner = parse_alt(ps);
        if (ps->err) return NULL;
        if (*ps->p != ')') { ps->err = REG_EPAREN; node_free(inner); return NULL; }
        ps->p++;
        n = new_node(N_GROUP);
        if (!n) { ps->err = REG_ESPACE; node_free(inner); return NULL; }
        n->group = g;
        node_add(n, inner);
        return n;
    }
    if (c == '[') return parse_class(ps);
    if (c == '.') { ps->p++; return new_node(N_ANY); }
    if (c == '^' && at_start) {
        ps->p++;
        n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_BOL; return n;
    }
    if (c == '$' && (ps->p[1] == '\0' || ps->p[1] == ')' || ps->p[1] == '|')) {
        ps->p++;
        n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_EOL; return n;
    }
    if (c == '*' || c == '+' || c == '?') { ps->err = REG_BADRPT; return NULL; }
    if (c == '\\') {
        unsigned char e;
        ps->p++;
        e = (unsigned char)*ps->p;
        if (!e) { ps->err = REG_EESCAPE; return NULL; }
        ps->p++;
        switch (e) {
            case 'b': n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_WB; return n;
            case 'B': n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_NWB; return n;
            case '<': n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_BOW; return n;
            case '>': n = new_node(N_ANCHOR); if (n) n->anchor = ANCHOR_EOW; return n;
            case 'd': case 'D': case 's': case 'S': case 'w': case 'W': {
                unsigned char cb[32];
                class_pred(cb, fold(e));
                if (e >= 'A' && e <= 'Z') class_invert(cb);
                return make_class_node(cb);
            }
            default:
                if (e >= '1' && e <= '9') {
                    n = new_node(N_BACKREF);
                    if (n) n->backref = e - '0';
                    return n;
                }
                n = new_node(N_CHAR);
                if (n) n->c = esc_char(e);
                return n;
        }
    }
    ps->p++;
    n = new_node(N_CHAR);
    if (n) n->c = c;
    return n;
}

static int parse_interval(parser_t *ps, int *mn, int *mx) {
    const char *p = ps->p; /* at '{' */
    long a = 0, b = -2;
    int na = 0;
    p++;
    if (!isdigit((unsigned char)*p)) return -1;
    while (isdigit((unsigned char)*p)) { a = a * 10 + (*p++ - '0'); na = 1; if (a > 100000) return -1; }
    if (!na) return -1;
    if (*p == '}') { b = a; p++; }
    else if (*p == ',') {
        p++;
        if (*p == '}') { b = -1; p++; }
        else {
            long v = 0; int nv = 0;
            while (isdigit((unsigned char)*p)) { v = v * 10 + (*p++ - '0'); nv = 1; if (v > 100000) return -1; }
            if (!nv || *p != '}') return -1;
            b = v; p++;
        }
    } else return -1;
    if (b >= 0 && b < a) return -1;
    *mn = (int)a; *mx = (int)b;
    ps->p = p;
    return 0;
}

static node_t *parse_seq(parser_t *ps) {
    node_t *seq = new_node(N_SEQ);
    int first = 1;
    if (!seq) { ps->err = REG_ESPACE; return NULL; }
    while (*ps->p && *ps->p != ')' && *ps->p != '|') {
        node_t *atom = parse_atom(ps, first);
        first = 0;
        if (ps->err) { node_free(seq); return NULL; }
        if (!atom) { node_free(seq); return NULL; }
        for (;;) {
            char q = *ps->p;
            int mn, mx, have = 0;
            if (q == '*') { mn = 0; mx = -1; have = 1; ps->p++; }
            else if (q == '+') { mn = 1; mx = -1; have = 1; ps->p++; }
            else if (q == '?') { mn = 0; mx = 1; have = 1; ps->p++; }
            else if (q == '{') {
                int save_err = ps->err;
                const char *savep = ps->p;
                if (parse_interval(ps, &mn, &mx) == 0) have = 1;
                else { ps->p = savep; ps->err = save_err; break; }
            } else break;
            if (have) {
                node_t *rep = new_node(N_REPEAT);
                if (!rep) { ps->err = REG_ESPACE; node_free(atom); node_free(seq); return NULL; }
                rep->min = mn; rep->max = mx; rep->greedy = 1;
                if (*ps->p == '?') { rep->greedy = 0; ps->p++; }
                else if (*ps->p == '+') { ps->p++; }
                node_add(rep, atom);
                atom = rep;
            }
        }
        if (node_add(seq, atom) < 0) { ps->err = REG_ESPACE; node_free(atom); node_free(seq); return NULL; }
    }
    if (seq->nchild == 1) {
        node_t *only = seq->child[0];
        seq->nchild = 0;
        free(seq->child); free(seq);
        return only;
    }
    return seq;
}

static node_t *parse_alt(parser_t *ps) {
    node_t *first = parse_seq(ps);
    node_t *alt;
    if (ps->err || !first) return NULL;
    if (*ps->p != '|') return first;
    alt = new_node(N_ALT);
    if (!alt) { ps->err = REG_ESPACE; node_free(first); return NULL; }
    node_add(alt, first);
    while (*ps->p == '|') {
        node_t *br;
        ps->p++;
        br = parse_seq(ps);
        if (ps->err || !br) { node_free(alt); return NULL; }
        node_add(alt, br);
    }
    return alt;
}

/* ===== compiler to VM instructions ===== */
static int emit(compiled_t *co, instr_t in) {
    if (co->ncode >= co->capcode) {
        int nc = co->capcode ? co->capcode * 2 : 32;
        instr_t *arr = realloc(co->code, (size_t)nc * sizeof(instr_t));
        if (!arr) return -1;
        co->code = arr; co->capcode = nc;
    }
    co->code[co->ncode] = in;
    return co->ncode++;
}
static int emit_op(compiled_t *co, int op) {
    instr_t in; memset(&in, 0, sizeof(in)); in.op = op;
    return emit(co, in);
}
static int compile_node(compiled_t *co, const node_t *n);

static int compile_repeat(compiled_t *co, const node_t *n) {
    const node_t *child = n->child[0];
    int mn = n->min, mx = n->max, i;
    if (mx > 1000) mx = 1000;
    for (i = 0; i < mn; i++) if (compile_node(co, child) < 0) return -1;
    if (mx < 0) {
        int split = emit_op(co, I_SPLIT);
        int body, after, jmp;
        if (split < 0) return -1;
        body = co->ncode;
        if (compile_node(co, child) < 0) return -1;
        jmp = emit_op(co, I_JMP);
        if (jmp < 0) return -1;
        co->code[jmp].x = split;
        after = co->ncode;
        co->code[split].x = n->greedy ? body : after;
        co->code[split].y = n->greedy ? after : body;
        return 0;
    }
    {
        int opt = mx - mn, *splits = NULL, *bodies = NULL;
        if (opt > 0) {
            splits = malloc(sizeof(int) * (size_t)opt);
            bodies = malloc(sizeof(int) * (size_t)opt);
            if (!splits || !bodies) { free(splits); free(bodies); return -1; }
        }
        for (i = 0; i < opt; i++) {
            int sp = emit_op(co, I_SPLIT);
            if (sp < 0) { free(splits); free(bodies); return -1; }
            splits[i] = sp;
            bodies[i] = co->ncode;
            if (compile_node(co, child) < 0) { free(splits); free(bodies); return -1; }
        }
        {
            int after = co->ncode;
            for (i = 0; i < opt; i++) {
                co->code[splits[i]].x = n->greedy ? bodies[i] : after;
                co->code[splits[i]].y = n->greedy ? after : bodies[i];
            }
        }
        free(splits); free(bodies);
        return 0;
    }
}

static int compile_node(compiled_t *co, const node_t *n) {
    int i;
    instr_t in;
    switch (n->type) {
        case N_EMPTY: return 0;
        case N_CHAR:
            memset(&in, 0, sizeof(in)); in.op = I_CHAR; in.c = n->c;
            return emit(co, in) < 0 ? -1 : 0;
        case N_ANY: return emit_op(co, I_ANY) < 0 ? -1 : 0;
        case N_CLASS: {
            int idx;
            if (co->nclass >= co->capclass) {
                int nc = co->capclass ? co->capclass * 2 : 8;
                class_t *arr = realloc(co->classes, (size_t)nc * sizeof(class_t));
                if (!arr) return -1;
                co->classes = arr; co->capclass = nc;
            }
            idx = co->nclass++;
            memcpy(co->classes[idx].bits, n->bits, 32);
            memset(&in, 0, sizeof(in)); in.op = I_CLASS; in.cls = idx;
            return emit(co, in) < 0 ? -1 : 0;
        }
        case N_ANCHOR:
            memset(&in, 0, sizeof(in)); in.op = I_ASSERT; in.anchor = n->anchor;
            return emit(co, in) < 0 ? -1 : 0;
        case N_BACKREF:
            memset(&in, 0, sizeof(in)); in.op = I_BACKREF; in.backref = n->backref;
            return emit(co, in) < 0 ? -1 : 0;
        case N_GROUP: {
            int s1 = emit_op(co, I_SAVE), s2;
            if (s1 < 0) return -1;
            co->code[s1].slot = 2 * n->group;
            if (compile_node(co, n->child[0]) < 0) return -1;
            s2 = emit_op(co, I_SAVE);
            if (s2 < 0) return -1;
            co->code[s2].slot = 2 * n->group + 1;
            return 0;
        }
        case N_SEQ:
            for (i = 0; i < n->nchild; i++) if (compile_node(co, n->child[i]) < 0) return -1;
            return 0;
        case N_ALT: {
            int *jmps = NULL, nj = 0;
            if (n->nchild > 1) {
                jmps = malloc(sizeof(int) * (size_t)(n->nchild - 1));
                if (!jmps) return -1;
            }
            for (i = 0; i < n->nchild; i++) {
                if (i + 1 < n->nchild) {
                    int sp = emit_op(co, I_SPLIT);
                    int body, j;
                    if (sp < 0) { free(jmps); return -1; }
                    body = co->ncode;
                    co->code[sp].x = body;
                    if (compile_node(co, n->child[i]) < 0) { free(jmps); return -1; }
                    j = emit_op(co, I_JMP);
                    if (j < 0) { free(jmps); return -1; }
                    jmps[nj++] = j;
                    co->code[sp].y = co->ncode;
                } else {
                    if (compile_node(co, n->child[i]) < 0) { free(jmps); return -1; }
                }
            }
            {
                int after = co->ncode, k;
                for (k = 0; k < nj; k++) co->code[jmps[k]].x = after;
            }
            free(jmps);
            return 0;
        }
        case N_REPEAT:
            return compile_repeat(co, n);
        default:
            return 0;
    }
}

/* ===== VM ===== */
typedef struct {
    const char *s;
    long lo, hi;
    int cflags;
    long caps[64];
    long steps;
    int active_pc[512];
    long active_pos[512];
    int nactive;
    long match_end;
} vmctx_t;

static int char_eq(int a, int b, int icase) {
    if (a == b) return 1;
    return icase && fold(a) == fold(b);
}
static int class_match(vmctx_t *ctx, const class_t *cl, int c) {
    if (bit_get(cl->bits, c & 255)) return 1;
    if (ctx->cflags & REG_ICASE) {
        if (c >= 'a' && c <= 'z' && bit_get(cl->bits, c - 32)) return 1;
        if (c >= 'A' && c <= 'Z' && bit_get(cl->bits, c + 32)) return 1;
    }
    return 0;
}
static int at_word(vmctx_t *ctx, long pos) {
    return pos > ctx->lo && pos < ctx->hi && is_word_char((unsigned char)ctx->s[pos]);
}
static int assert_ok(vmctx_t *ctx, int anchor, long pos) {
    int flags = ctx->cflags, newline = (flags & REG_NEWLINE) != 0;
    int prev_word = at_word(ctx, pos - 1);
    int next_word = at_word(ctx, pos);
    switch (anchor) {
        case ANCHOR_BOL:
            if (pos == ctx->lo) return !(flags & REG_NOTBOL);
            return newline && ctx->s[pos - 1] == '\n';
        case ANCHOR_EOL:
            if (pos == ctx->hi) return !(flags & REG_NOTEOL);
            return newline && ctx->s[pos] == '\n';
        case ANCHOR_WB: return prev_word != next_word;
        case ANCHOR_NWB: return prev_word == next_word;
        case ANCHOR_BOW: return !prev_word && next_word;
        case ANCHOR_EOW: return prev_word && !next_word;
        default: return 1;
    }
}
static int vm_is_active(vmctx_t *ctx, int pc, long pos) {
    int i;
    for (i = 0; i < ctx->nactive; i++)
        if (ctx->active_pc[i] == pc && ctx->active_pos[i] == pos) return 1;
    return 0;
}
static void vm_push(vmctx_t *ctx, int pc, long pos) {
    if (ctx->nactive < 512) {
        ctx->active_pc[ctx->nactive] = pc;
        ctx->active_pos[ctx->nactive] = pos;
        ctx->nactive++;
    }
}
static void vm_pop(vmctx_t *ctx) { if (ctx->nactive > 0) ctx->nactive--; }

static int vm_run(compiled_t *co, vmctx_t *ctx, int pc, long pos) {
    instr_t *in;
    if (--ctx->steps < 0) return 0;
    if (vm_is_active(ctx, pc, pos)) return 0;
    in = &co->code[pc];
    switch (in->op) {
        case I_MATCH:
            ctx->match_end = pos;
            return 1;
        case I_CHAR: {
            int c;
            if (pos >= ctx->hi) return 0;
            c = (unsigned char)ctx->s[pos];
            if (!char_eq(c, in->c, (ctx->cflags & REG_ICASE) != 0)) return 0;
            return vm_run(co, ctx, pc + 1, pos + 1);
        }
        case I_ANY: {
            int c;
            if (pos >= ctx->hi) return 0;
            c = (unsigned char)ctx->s[pos];
            if ((ctx->cflags & REG_NEWLINE) && c == '\n') return 0;
            return vm_run(co, ctx, pc + 1, pos + 1);
        }
        case I_CLASS: {
            int c;
            if (pos >= ctx->hi) return 0;
            c = (unsigned char)ctx->s[pos];
            if (!class_match(ctx, &co->classes[in->cls], c)) return 0;
            return vm_run(co, ctx, pc + 1, pos + 1);
        }
        case I_BACKREF: {
            long so = ctx->caps[2 * in->backref], eo = ctx->caps[2 * in->backref + 1];
            long i, len;
            if (so < 0 || eo < so) return 0;
            len = eo - so;
            if (pos + len > ctx->hi) return 0;
            for (i = 0; i < len; i++)
                if (!char_eq((unsigned char)ctx->s[pos + i], (unsigned char)ctx->s[so + i],
                             (ctx->cflags & REG_ICASE) != 0)) return 0;
            return vm_run(co, ctx, pc + 1, pos + len);
        }
        case I_ASSERT:
            if (!assert_ok(ctx, in->anchor, pos)) return 0;
            vm_push(ctx, pc, pos);
            { int r = vm_run(co, ctx, pc + 1, pos); vm_pop(ctx); return r; }
        case I_JMP:
            vm_push(ctx, pc, pos);
            { int r = vm_run(co, ctx, in->x, pos); vm_pop(ctx); return r; }
        case I_SAVE: {
            long old;
            int r;
            if (in->slot < 0 || in->slot >= 64) return vm_run(co, ctx, pc + 1, pos);
            vm_push(ctx, pc, pos);
            old = ctx->caps[in->slot];
            ctx->caps[in->slot] = pos;
            r = vm_run(co, ctx, pc + 1, pos);
            vm_pop(ctx);
            if (!r) ctx->caps[in->slot] = old;
            return r;
        }
        case I_SPLIT: {
            long snap[64];
            int r;
            vm_push(ctx, pc, pos);
            memcpy(snap, ctx->caps, sizeof(snap));
            r = vm_run(co, ctx, in->x, pos);
            if (r) { vm_pop(ctx); return 1; }
            memcpy(ctx->caps, snap, sizeof(snap));
            vm_pop(ctx);
            return vm_run(co, ctx, in->y, pos);
        }
        default:
            return 0;
    }
}

static void compiled_free(compiled_t *co) {
    if (!co) return;
    free(co->code);
    free(co->classes);
    free(co);
}

int regcomp(regex_t *preg, const char *regex, int cflags) {
    parser_t ps;
    node_t *root;
    compiled_t *co;
    int s0, s1, sm;
    if (!preg) return REG_BADPAT;
    preg->re_nsub = 0;
    preg->delta_internal = NULL;
    if (!regex) return REG_BADPAT;
    if (!(cflags & REG_EXTENDED)) return REG_BADPAT;
    ps.p = regex; ps.err = 0; ps.ngroups = 0;
    root = parse_alt(&ps);
    if (ps.err) { node_free(root); return ps.err; }
    if (!root) return REG_BADPAT;
    if (*ps.p != '\0') { node_free(root); return REG_EPAREN; }
    co = calloc(1, sizeof(*co));
    if (!co) { node_free(root); return REG_ESPACE; }
    co->cflags = cflags;
    co->ngroups = ps.ngroups;
    s0 = emit_op(co, I_SAVE); co->code[s0].slot = 0;
    if (compile_node(co, root) < 0) { node_free(root); compiled_free(co); return REG_ESPACE; }
    s1 = emit_op(co, I_SAVE); co->code[s1].slot = 1;
    sm = emit_op(co, I_MATCH);
    (void)sm;
    node_free(root);
    preg->delta_internal = co;
    preg->re_nsub = (cflags & REG_NOSUB) ? 0 : ps.ngroups;
    return 0;
}

size_t regerror(int errcode, const regex_t *preg, char *errbuf, size_t errbuf_size) {
    const char *msg;
    size_t len;
    (void)preg;
    switch (errcode) {
        case REG_NOMATCH: msg = "No match"; break;
        case REG_BADPAT: msg = "Invalid regular expression"; break;
        case REG_ECOLLATE: msg = "Invalid collating element"; break;
        case REG_ECTYPE: msg = "Invalid character class"; break;
        case REG_EPAREN: msg = "Unmatched parenthesis"; break;
        case REG_ESUBREG: msg = "Invalid back reference"; break;
        case REG_EBRACK: msg = "Unmatched bracket"; break;
        case REG_ESPACE: msg = "Ran out of memory"; break;
        case REG_BADRPT: msg = "Invalid preceding regular expression"; break;
        case REG_EBRACE: msg = "Unmatched brace"; break;
        case REG_BADBR: msg = "Invalid content of interval"; break;
        case REG_ERANGE: msg = "Invalid range end"; break;
        case REG_ESUB: msg = "Invalid subexpression"; break;
        case REG_BADCHAR: msg = "Invalid use of a backslash in the pattern"; break;
        case REG_EASSERT: msg = "Assertion failed"; break;
        case REG_EESCAPE: msg = "Invalid escape at end of pattern"; break;
        default: msg = "Unknown error"; break;
    }
    len = strlen(msg) + 1;
    if (errbuf && errbuf_size) {
        size_t n = len - 1;
        if (n > errbuf_size - 1) n = errbuf_size - 1;
        memcpy(errbuf, msg, n);
        errbuf[n] = '\0';
    }
    return len;
}

int regexec(const regex_t *preg, const char *string, size_t nmatch,
            regmatch_t pmatch[], int eflags) {
    compiled_t *co;
    vmctx_t ctx;
    long lo = 0, hi, start;
    int i;
    if (!preg || !preg->delta_internal || !string) return REG_BADPAT;
    co = (compiled_t *)preg->delta_internal;
    hi = (long)strlen(string);
    if ((eflags & REG_STARTEND) && pmatch && nmatch > 0) {
        lo = pmatch[0].rm_so;
        hi = pmatch[0].rm_eo;
        if (lo < 0) lo = 0;
        if (hi < lo) hi = lo;
        if (hi > (long)strlen(string)) hi = (long)strlen(string);
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.s = string;
    ctx.lo = lo;
    ctx.hi = hi;
    ctx.cflags = co->cflags | (eflags & (REG_NOTBOL | REG_NOTEOL));
    for (start = lo; start <= hi; start++) {
        for (i = 0; i < 64; i++) ctx.caps[i] = -1;
        ctx.nactive = 0;
        ctx.steps = 4000000;
        ctx.match_end = -1;
        if (vm_run(co, &ctx, 0, start)) {
            if (pmatch && nmatch > 0) {
                size_t g;
                for (g = 0; g < nmatch; g++) {
                    int idx = (int)g;
                    if (idx == 0) {
                        pmatch[g].rm_so = (regoff_t)start;
                        pmatch[g].rm_eo = (regoff_t)ctx.match_end;
                    } else if (idx <= co->ngroups && !(co->cflags & REG_NOSUB)) {
                        pmatch[g].rm_so = (regoff_t)ctx.caps[2 * idx];
                        pmatch[g].rm_eo = (regoff_t)ctx.caps[2 * idx + 1];
                    } else {
                        pmatch[g].rm_so = -1;
                        pmatch[g].rm_eo = -1;
                    }
                }
            }
            return 0;
        }
    }
    if (pmatch && nmatch > 0) {
        size_t g;
        for (g = 0; g < nmatch; g++) { pmatch[g].rm_so = -1; pmatch[g].rm_eo = -1; }
    }
    return REG_NOMATCH;
}

void regfree(regex_t *preg) {
    if (!preg) return;
    compiled_free((compiled_t *)preg->delta_internal);
    preg->delta_internal = NULL;
    preg->re_nsub = 0;
}
