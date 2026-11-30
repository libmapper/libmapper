#ifndef __MPR_EXPR_STACK_H__
#define __MPR_EXPR_STACK_H__

#include <assert.h>
#include "expr_token.h"

#define ESTACK_TOP -1

typedef struct _estack
{
    etoken_t *tokens;
    uint8_t *subexpr_starts;
    uint8_t *subexpr_lens;
    uint8_t init_offset;
    uint8_t num_tokens;
    uint8_t num_subexpr;
    uint8_t size;
    uint8_t vec_len;
    uint8_t initialized;
} estack_t, *estack;

#if TRACE_PARSE
static void estack_print(const char *s, estack stk, expr_var_t *vars, int show_init_line);
#endif

estack estack_new(uint8_t num_tokens)
{
    estack stk = calloc(1, sizeof(estack_t));
    if (num_tokens) {
        stk->size = num_tokens;
        stk->tokens = calloc(1, num_tokens * sizeof(etoken_t));
        stk->subexpr_starts = calloc(1, sizeof(uint8_t));
        stk->subexpr_lens = calloc(1, sizeof(uint8_t));
    }
    return stk;
}

static void estack_move_subexpr(estack stk, int from, int to)
{
    int from_idx = stk->subexpr_starts[from],
        to_idx = stk->subexpr_starts[to],
        num_tokens = stk->subexpr_lens[from];
    etoken_t *temp;

    RETURN_UNLESS(from != to);

    temp = malloc(num_tokens * TOKEN_SIZE);
    memcpy(temp, stk->tokens + from_idx, num_tokens * TOKEN_SIZE);

    if (from > to) {
        /* shift (from_idx - to_idx) tokens num_tokens to the right */
        int i;
        for (i = from_idx - 1; i >= to_idx; i--) {
            etoken_cpy(&stk->tokens[i + num_tokens], &stk->tokens[i]);
        }
        /* we also need to update the `subexpr_starts` and `subexpr_lens` arrays */
        for (i = from; i > to; i--) {
            stk->subexpr_starts[i] = stk->subexpr_starts[i - 1] + num_tokens;
            stk->subexpr_lens[i] = stk->subexpr_lens[i - 1];
        }
        stk->subexpr_starts[to] = to_idx;
        stk->subexpr_lens[to] = num_tokens;
    }
    else { /* (from < to) */
        /* shift (from_idx - to_idx) tokens num_tokens to the left */
        int i;
        for (i = from_idx + num_tokens; i < to_idx + stk->subexpr_lens[to]; i++) {
            etoken_cpy(&stk->tokens[i - num_tokens], &stk->tokens[i]);
        }
        /* we also need to update the `subexpr_starts` and `subexpr_lens` arrays */
        for (i = from; i < to; i++) {
            stk->subexpr_starts[i] = stk->subexpr_starts[i + 1] - num_tokens;
            stk->subexpr_lens[i] = stk->subexpr_lens[i + 1];
        }
        stk->subexpr_starts[to] = to_idx;
        stk->subexpr_lens[to] = num_tokens;
    }

    memcpy(stk->tokens + to_idx, temp, num_tokens * TOKEN_SIZE);
    free(temp);
}

/* Where possible, shuffle initialization subexpressions and constant assignments to the start of
 * the stack. During evaluation these tokens can be skipped after the first evaluation. */
/* Subexpressions may be moved to the start unless:
 * - they include non-historical assignments AND
 * - use input variables, input-dependent variables, or variables with multiple assignments
 */
static int estack_sort(estack stk)
{
    int i, initializing, init_offset = 0;
    mpr_bitflags move = mpr_bitflags_new(stk->num_subexpr);

#if TRACE_PARSE
    printf("sorting subexpressions...\n");
#endif

    /* if user variable is assigned constant before read -> move to start */
    /* TODO: also consider variable instancing when finding init offset(s) */

    for (i = 0; i < stk->num_subexpr; i++) {
        int j, end_idx = stk->subexpr_starts[i] + stk->subexpr_lens[i], var_referenced = 0;
        mpr_bitflags_set(move, i);
        for (j = stk->subexpr_starts[i]; j < end_idx; j++) {
            etoken t = &stk->tokens[j];
            int toktype = t->toktype & TOKEN_MASK;
            if (TOK_VAR == toktype || TOK_TT == toktype) {
                if (t->var.idx >= N_USER_VARS) {
                    var_referenced = 1;
                }
                else {
                    /* Check if variable is assigned elsewhere outside of initialization statements.
                     * If the assignment is not constant or there are multiple assignments to this
                     * variable, disallow moving or skipping this subexpression */
                    int k, assigned = 0;
                    for (k = 0; k < stk->num_tokens; k++) {
                        etoken t2 = &stk->tokens[k];
                        if (    (TOK_ASSIGN & t2->toktype)
                            &&  (t2->var.idx == t->var.idx)
                            && !(t2->gen.flags & VAR_HIST_IDX)) {
                            if (assigned || !(ASSIGN_CONSTANT & t2->toktype)) {
                                var_referenced = 1;
                                break;
                            }
                            assigned = 1;
                        }
                    }
                }
            }
            else if (TOK_ASSIGN == toktype || TOK_ASSIGN_TT == toktype) {
                if ((var_referenced || t->var.idx >= N_USER_VARS) && !(VAR_HIST_IDX & t->gen.flags)) {
                    mpr_bitflags_unset(move, i);
                    break;
                }
                if (t->var.idx < N_USER_VARS) {
                    /* count assignments of this variable */
                    int k, breaking = 0, assigned = 0;
                    for (k = 0; k < stk->num_tokens; k++) {
                        etoken t2 = &stk->tokens[k];
                        if (    (TOK_ASSIGN & t2->toktype)
                            &&  (t2->var.idx == t->var.idx)) {
                            if (!(VAR_HIST_IDX & t->gen.flags) && assigned) {
                                mpr_bitflags_unset(move, i);
                                breaking = 1;
                                break;
                            }
                            assigned = 1;
                        }
                    }
                    if (breaking)
                        break;
                }
                var_referenced = 0;
            }
        }
#if TRACE_PARSE
        printf("%d\n", mpr_bitflags_get(move, i));
#endif
    }

    if (!(mpr_bitflags_get_sum(move))) {
        /* no expressions to move */
        goto done;
    }

    initializing = 1;
    for (i = 0; i < stk->num_subexpr; i++) {
        if (mpr_bitflags_get(move, i)) {
            if (!initializing) {
                estack_move_subexpr(stk, i, init_offset);
            }
            ++init_offset;
        }
        else {
            initializing = 0;
        }
    }

done:
    mpr_bitflags_free(move);
    stk->init_offset = stk->subexpr_starts[init_offset];
    return init_offset;
}

void estack_cpy(estack to, estack from)
{
    to->num_tokens = from->num_tokens;
    to->num_subexpr = from->num_subexpr;
    to->vec_len = from->vec_len;
    to->init_offset = from->init_offset;
    to->initialized = from->initialized;

    to->tokens = malloc(sizeof(etoken_t) * (size_t)from->num_tokens);
    memcpy(to->tokens, from->tokens, sizeof(etoken_t) * (size_t)from->num_tokens);

    to->subexpr_starts = malloc(sizeof(uint8_t) * from->num_subexpr);
    memcpy(to->subexpr_starts, from->subexpr_starts, sizeof(uint8_t) * (size_t)from->num_subexpr);

#if TRACE_PARSE
    printf("copied %d tokens to expression\n", from->num_tokens);
    estack_print(NULL, to, NULL, 0);
    printf("copied vec_len %d\n", to->vec_len);
#endif
}

void estack_free(estack stk, int free_token_mem)
{
    if (free_token_mem) {
        int i;
        for (i = 0; i < stk->num_tokens; i++)
            etoken_free(&stk->tokens[i]);
    }
    FUNC_IF(free, stk->tokens);
    FUNC_IF(free, stk->subexpr_starts);
    FUNC_IF(free, stk->subexpr_lens);
    free(stk);
}

#define ESTACK_PREPEND 0
#define ESTACK_APPEND  1

static int estack_get_subexpr(estack stk, int token_idx, int affinity)
{
    int i;
    for (i = 0; i < stk->num_subexpr; i++) {
        token_idx -= stk->subexpr_lens[i];
        if (token_idx < (0 + affinity)) {
            break;
        }
    }
    return i;
}

static int estack_replace_special_constants(estack stk)
{
    int i = stk->num_tokens;
    while (--i >= 0) {
        if (etoken_replace_special_constants(&stk->tokens[i]))
            return -1;
    }
    return 0;
}

static void estack_new_subexpr(estack stk)
{
    ++stk->num_subexpr;
    stk->subexpr_starts = realloc(stk->subexpr_starts, (stk->num_subexpr + 1) * sizeof(int));
    stk->subexpr_starts[stk->num_subexpr] = stk->num_tokens;

    stk->subexpr_lens = realloc(stk->subexpr_lens, (stk->num_subexpr) * sizeof(int));
    if (stk->num_subexpr > 1) {
        int last_subexpr = stk->num_subexpr - 1;
        stk->subexpr_lens[last_subexpr] = stk->num_tokens - stk->subexpr_starts[last_subexpr];
    }
    else {
        stk->subexpr_lens[0] = stk->num_tokens;
    }
}

static etoken estack_push(estack stk, etoken tok)
{
    if (stk->num_tokens >= stk->size)
        return 0;
    memcpy(stk->tokens + stk->num_tokens, tok, sizeof(etoken_t));
    ++stk->num_tokens;
    return &stk->tokens[stk->num_tokens - 1];
}

static void estack_push_int(estack stk, int val, int vec_len, uint8_t flags)
{
    etoken_t tok;
    etoken_set_int32(&tok, val);
    tok.gen.casttype = 0;
    tok.gen.vec_len = vec_len;
    tok.gen.flags = flags;
    estack_push(stk, &tok);
}

static etoken estack_pop(estack stk)
{
    if (stk->num_tokens) {
        etoken tok = &stk->tokens[stk->num_tokens - 1];
        --stk->num_tokens;
        return tok;
    }
    return 0;
}

static etoken estack_peek(estack stk, int idx)
{
    if (stk->num_tokens) {
        while (idx < 0)
            idx += stk->num_tokens;
        if (idx >= 0 && idx < stk->num_tokens)
            return &stk->tokens[idx];
    }
    return 0;
}

static int estack_promote_tokens(estack stk, int idx, mpr_type type, int vec_len)
{
    etoken_t *tokens = stk->tokens;
    etoken_t *tok;
    int modified = 0;

    /* don't promote type of variable indices */
    if (tokens[idx].gen.datatype == type && tokens[idx].gen.casttype == MPR_INT32)
        goto done;

    while (TOK_COPY_FROM == tokens[idx].toktype) {
        int offset = tokens[idx].ctl.cache_offset + 1;
        tokens[idx].gen.datatype = type;
        if (!(tokens[idx].gen.flags & VEC_LEN_LOCKED) && tokens[idx].gen.vec_len < vec_len)
            tokens[idx].gen.vec_len = vec_len;
        while (offset > 0 && idx > 0) {
            --idx;
            if (TOK_LOOP_START == tokens[idx].toktype || TOK_SP_ADD == tokens[idx].toktype)
                offset -= etoken_get_arity(&tokens[idx]);
            else if (TOK_LOOP_END == tokens[idx].toktype)
                offset += etoken_get_arity(&tokens[idx]);
            else if (tokens[idx].toktype <= TOK_MOVE)
                offset += etoken_get_arity(&tokens[idx]) - 1;
        }
        assert(idx >= 0);
    }
    tok = &tokens[idx];

    if (tok->toktype > TOK_MOVE && type != tok->gen.datatype) {
        if (tok->toktype != TOK_LOOP_END) {
            tok->gen.datatype = type;
            modified = 1;
        }
        else if (tok->gen.casttype != type) {
            tok->gen.casttype = type;
            modified = 1;
        }
        goto done;
    }

    tok->gen.casttype = 0;

    if (!(tok->gen.flags & VEC_LEN_LOCKED) && tok->gen.vec_len < vec_len) {
        tok->gen.vec_len = vec_len;
        modified = 1;
    }

    if (tok->gen.datatype == type)
        goto done;

    if (tok->toktype >= TOK_ASSIGN) {
        if (tok->var.idx < N_USER_VARS) {
            /* user-defined variable, can typecast */
            tok->var.casttype = type;
            modified = 1;
        }
    }
    else if (TOK_LITERAL == tok->toktype) {
        if (!(tok->gen.flags & TYPE_LOCKED)) {
            /* constants can be cast immediately */
            if (MPR_INT32 == tok->lit.datatype) {
                if (MPR_FLT == type) {
                    tok->lit.val.f = (float)tok->lit.val.i;
                    tok->lit.datatype = type;
                }
                else if (MPR_DBL == type) {
                    tok->lit.val.d = (double)tok->lit.val.i;
                    tok->lit.datatype = type;
                }
            }
            else if (MPR_FLT == tok->lit.datatype) {
                if (MPR_DBL == type) {
                    tok->lit.val.d = (double)tok->lit.val.f;
                    tok->lit.datatype = type;
                }
                else if (MPR_INT32 == type)
                    tok->lit.casttype = type;
            }
            else
                tok->lit.casttype = type;
            modified = 1;
        }
    }
    else if (TOK_VLITERAL == tok->toktype) {
        if (!(tok->gen.flags & TYPE_LOCKED)) {
            /* constants can be cast immediately */
            if (MPR_INT32 == tok->lit.datatype) {
                if (MPR_FLT == type) {
                    float *tmp = malloc((int)tok->lit.vec_len * sizeof(float));
                    int i;
                    for (i = 0; i < tok->lit.vec_len; i++)
                        tmp[i] = (float)tok->lit.val.ip[i];
                    free(tok->lit.val.ip);
                    tok->lit.val.fp = tmp;
                    tok->lit.datatype = type;
                }
                else if (MPR_DBL == type) {
                    double *tmp = malloc((int)tok->lit.vec_len * sizeof(double));
                    int i;
                    for (i = 0; i < tok->lit.vec_len; i++)
                        tmp[i] = (double)tok->lit.val.ip[i];
                    free(tok->lit.val.ip);
                    tok->lit.val.dp = tmp;
                    tok->lit.datatype = type;
                }
            }
            else if (MPR_FLT == tok->lit.datatype) {
                if (MPR_DBL == type) {
                    double *tmp = malloc((int)tok->lit.vec_len * sizeof(double));
                    int i;
                    for (i = 0; i < tok->lit.vec_len; i++)
                        tmp[i] = (double)tok->lit.val.fp[i];
                    free(tok->lit.val.fp);
                    tok->lit.val.dp = tmp;
                    tok->lit.datatype = type;
                }
            }
            else
                tok->lit.casttype = type;
            modified = 1;
        }
    }
    else if (TOK_VAR == tok->toktype || TOK_VAR_NUM_INST == tok->toktype || TOK_RFN == tok->toktype) {
        /* we need to cast at runtime */
        tok->gen.casttype = type;
        modified = 1;
    }
    else {
        if (!(tok->gen.flags & TYPE_LOCKED) && (MPR_INT32 == tok->gen.datatype || MPR_DBL == type)) {
            tok->gen.datatype = type;
        }
        else {
            tok->gen.casttype = type;
        }
        modified = 1;
    }
done:
    return modified;
}

static int precompute(estack stk, uint8_t num_tokens_to_compute)
{
    mpr_expr_eval_buffer buff;
    etoken tok = estack_peek(stk, ESTACK_TOP);
    mpr_type type = tok->gen.datatype;
    mpr_expr expr;
    mpr_value val;
    int i, ret = 0, vec_len = tok->gen.vec_len;

    if (estack_replace_special_constants(stk))
        return 1;

    /* temporarily set the stk 'offset' variable */
    stk->init_offset = stk->num_tokens - num_tokens_to_compute;
    stk->initialized = 1;
    stk->vec_len = vec_len;
    expr = mpr_expr_new(0, 0, stk);
    buff = mpr_expr_new_eval_buffer(expr);
    val = mpr_value_new(vec_len, type, 1, 1);
    mpr_value_incr_idx(val, 0, MPR_NOW);

    if (!(mpr_expr_eval(expr, buff, 0, 0, val, 0, 0, 0) & 1)) {
        ret = 1;
        goto done;
    }

    /* TODO: should we also do this for TOK_RFN? */
    if (tok->toktype == TOK_VFN && vfn_tbl[tok->fn.idx].reduce) {
        vec_len = 1;
    }
    for (i = 0; i < num_tokens_to_compute; i++) {
        tok = estack_peek(stk, ESTACK_TOP - i);
        if (TOK_VLITERAL == tok->toktype)
            free(tok->lit.val.ip);
    }
    /* tok is now at stk->init_offset */

    switch (type) {
#define TYPED_CASE(MTYPE, TYPE, T)                                  \
        case MTYPE: {                                               \
            TYPE *a = (TYPE*)mpr_value_get_value(val, 0, 0);        \
            if (vec_len > 1) {                                      \
                int i;                                              \
                tok->toktype = TOK_VLITERAL;                        \
                tok->lit.val.T##p = malloc(vec_len * sizeof(TYPE)); \
                for (i = 0; i < vec_len; i++)                       \
                    tok->lit.val.T##p[i] = ((TYPE*)a)[i];           \
            }                                                       \
            else {                                                  \
                tok->toktype = TOK_LITERAL;                         \
                tok->lit.val.T = ((TYPE*)a)[0];                     \
            }                                                       \
            break;                                                  \
        }
        TYPED_CASE(MPR_INT32, int, i)
        TYPED_CASE(MPR_FLT, float, f)
        TYPED_CASE(MPR_DBL, double, d)
#undef TYPED_CASE
        default:
            ret = 1;
            goto done;
    }
    tok->gen.flags &= ~CONST_SPECIAL;
    tok->gen.datatype = type;
    tok->gen.vec_len = vec_len;
    stk->num_tokens = stk->init_offset + 1;

done:
    mpr_value_free(val);
    mpr_expr_free(expr);
    mpr_expr_free_eval_buffer(buff);
    stk->init_offset = 0;
    stk->initialized = 0;
    return ret;
}

/* Note: this function may return an incorrect length if it is run on an expression stack that has
 * already undergone expansion of postfix increment/decrement operators, since the stack may
 * contain extra assignment tokens. */
static int estack_get_substack_len(estack stk, int end_idx)
{
    int idx, arity = 0;
    etoken_t *tokens = stk->tokens;

    if (end_idx < 0)
        end_idx += stk->num_tokens;
    assert(end_idx >= 0 && end_idx < stk->num_tokens);
    idx = end_idx;

    do {
        if ((tokens[idx].toktype & TOKEN_MASK) < TOK_LOOP_START)
            --arity;
        arity += etoken_get_arity(&tokens[idx]);
        --idx;
    } while (arity >= 0 && idx >= 0);
    return end_idx - idx;
}

static int estack_get_reduce_types(estack stk)
{
    uint8_t i, flags = 0;
    etoken_t *tokens = stk->tokens;
    for (i = 0; i < stk->num_tokens; i++) {
        if (TOK_REDUCING == tokens[i].toktype) {
            flags |= tokens[i].ctl.flags;
        }
    }
    return flags;
}

static void estack_cpy_tok(estack stk, int dst_idx, int src_idx)
{
    if (src_idx < 0)
        src_idx += stk->num_tokens;
    if (dst_idx < 0)
        dst_idx += stk->num_tokens;
    assert(src_idx >= 0 && src_idx < stk->num_tokens);
    assert(dst_idx >= 0 && dst_idx < stk->num_tokens);

    etoken_cpy(&stk->tokens[dst_idx], &stk->tokens[src_idx]);
}

static etoken estack_insert(estack stk, int idx, int num_tokens, etoken_t *src, int affinity)
{
    int i;
    if (!src || num_tokens <= 0 || stk->num_tokens + num_tokens > stk->size)
        return 0;

    if (idx < 0)
        idx += stk->num_tokens;
    assert(idx >= 0 && idx < stk->num_tokens);

    /* cache src tokens */
    etoken_t *cache = malloc(num_tokens * sizeof(etoken_t));
    memcpy(cache, src, num_tokens * sizeof(etoken_t));

    /* move tokens starting at idx num_tokens to the right */
    for (i = stk->num_tokens - 1; i >= idx; i--) {
        etoken_cpy(&stk->tokens[i + num_tokens], &stk->tokens[i]);
    }

    /* copy tokens from src cache to stk */
    for (i = 0; i < num_tokens; i++) {
        etoken_cpy(&stk->tokens[idx + i], &cache[i]);
    }
    stk->num_tokens += num_tokens;
    free(cache);

    /* update `subexpr_starts` and `subexpr_lens` arrays */
    i = estack_get_subexpr(stk, idx, affinity);
    stk->subexpr_lens[i] += num_tokens;
    for (++i; i < stk->num_subexpr; i++) {
        stk->subexpr_starts[i] += num_tokens;
    }

    return &stk->tokens[idx + num_tokens - 1];
}

MPR_INLINE static int estack_squash(estack stk)
{
    int idx = stk->num_tokens - 1;
    etoken_t *tokens = stk->tokens;

    assert(stk->num_tokens >= 2);

    if (etoken_squash(&tokens[idx-1], &tokens[idx])) {
        --stk->num_tokens;
        return 1;
    }
    return 0;
}

static etoken estack_check_type(estack stk, expr_var_t *vars, int enable_optimize)
{
    /* TODO: enable precomputation of const-only vectors */
    int i, sp = stk->num_tokens - 1, arity, can_precompute = 1, optimize = NONE;
    etoken_t *tokens = stk->tokens;
    mpr_type type = tokens[sp].gen.datatype;
    uint8_t vec_len = tokens[sp].gen.vec_len;

    switch (tokens[sp].toktype & TOKEN_MASK) {
        case TOK_OP:
            if (tokens[sp].op.idx == OP_IF) {
#if TRACE_PARSE
                printf("ternary operator is missing operand\n");
#endif
                return 0;
            }
            if (tokens[sp].gen.flags & TYPE_LOCKED) {
                /* check preceding token for type match */
                if (tokens[sp].gen.datatype != tokens[sp - 1].gen.datatype) {
#if TRACE_PARSE
                    printf("operator requires argument type '%c'\n", tokens[sp].gen.datatype);
#endif
                    return 0;
                }
            }
            arity = op_tbl[tokens[sp].op.idx].arity;
            break;
        case TOK_FN:
            arity = tokens[sp].fn.arity;
            if (tokens[sp].fn.idx >= FN_DEL_IDX)
                can_precompute = 0;
            break;
        case TOK_VFN:
            if (VFN_CONCAT == tokens[sp].fn.idx || VFN_LENGTH == tokens[sp].fn.idx)
                return &tokens[sp];
            arity = tokens[sp].fn.arity;
            break;
        case TOK_VECTORIZE:
            arity = tokens[sp].fn.arity;
            can_precompute = 0;
            break;
        case TOK_ASSIGN:
        case TOK_ASSIGN_TT:
            arity = NUM_VAR_IDXS(tokens[sp].gen.flags) + 1;
            can_precompute = 0;
            break;
        case TOK_COPY_FROM:
        case TOK_MOVE:
            arity = 1;
            break;
        default:
            return &tokens[sp];
    }

    if (arity) {
        /* find operator or function inputs */
        uint8_t tskip = 0, vskip = 0;
        uint8_t depth = arity;
        uint8_t operand = 0;
        uint8_t vec_reduce = 0;
        i = sp;

        /* Walk down stk distance of arity, checking types. */
        while (--i >= 0) {
            if (tokens[i].toktype >= TOK_LOOP_START) {
                can_precompute = enable_optimize = 0;
                if (tokens[i].toktype == TOK_LOOP_END)
                    i -= (tokens[i].ctl.branch_offset - tokens[i].ctl.cache_offset);
                continue;
            }

            if (tokens[i].toktype == TOK_FN) {
                if (tokens[i].fn.arity) {
                    can_precompute = 0;
                }
            }
            else if (tokens[i].toktype > TOK_VLITERAL) {
                can_precompute = 0;
            }

            if (vskip == 0) {
                int j;
                if (enable_optimize && tokens[i].toktype == TOK_LITERAL && tokens[sp].toktype == TOK_OP
                    && depth <= op_tbl[tokens[sp].op.idx].arity) {
                    if (etoken_get_is_0(&tokens[i])) {
                        /* mask and bitshift, depth == 1 or 2 */
                        optimize = (op_tbl[tokens[sp].op.idx].optimize_const_ops >> (depth - 1) * 4) & 0xF;
                    }
                    else if (etoken_get_is_1(&tokens[i])) {
                        optimize = (op_tbl[tokens[sp].op.idx].optimize_const_ops >> (depth + 1) * 4) & 0xF;
                    }
                    if (optimize == GET_OPER) {
                        if (i == sp - 1) {
                            /* optimize immediately without moving other operand */
                            stk->num_tokens -= 2;
                            return &tokens[sp - 2];
                        }
                        else {
                            /* store position of non-zero operand */
                            operand = sp - 1;
                        }
                    }
                }
                j = i;
                do {
                    type = etoken_cmp_datatype(&tokens[j], type);
                    if (tokens[j].gen.vec_len > vec_len) {
                        vec_len = tokens[j].gen.vec_len;
                    }
                    if (TOK_COPY_FROM == tokens[j].toktype) {
                        uint8_t offset = tokens[j].ctl.cache_offset + 1;
                        uint8_t vec_reduce = 0;
                        while (offset > 0 && j > 0) {
                            --j;
                            if (TOK_SP_ADD == tokens[j].toktype)
                                offset -= tokens[j].lit.val.i;
                            else if (TOK_LOOP_START == tokens[j].toktype) {
                                if (tokens[j].ctl.flags & RT_INSTANCE)
                                    --offset;
                                else if (tokens[j].ctl.flags & RT_VECTOR)
                                    ++vec_reduce;
                            }
                            else if (TOK_LOOP_END == tokens[j].toktype) {
                                if (tokens[j].ctl.flags & RT_INSTANCE)
                                    ++offset;
                                else if (tokens[j].ctl.flags & RT_VECTOR)
                                    --vec_reduce;
                            }
                            else if (tokens[j].toktype <= TOK_MOVE)
                                offset += etoken_get_arity(&tokens[j]) - 1;
                            type = etoken_cmp_datatype(&tokens[j], type);
                            if (vec_reduce <= 0 && tokens[j].gen.vec_len > vec_len) {
                                vec_len = tokens[j].gen.vec_len;
                            }
                        }
                        assert(j >= 0);
                    }
                } while (TOK_COPY_FROM == tokens[j].toktype);
                --depth;
                if (depth == 0)
                    break;
            }
            else
                --vskip;

            vskip += etoken_get_arity(&tokens[i]);
            if (TOK_VFN == tokens[i].toktype && (   VFN_MAXMIN == tokens[i].fn.idx
                                                 || VFN_SUMNUM == tokens[i].fn.idx
                                                 || VFN_CONCAT == tokens[i].fn.idx
                                                 || VFN_EMD == tokens[i].fn.idx)) {
                /* these functions have 2 outputs */
                --vskip;
            }
        }

        if (depth)
            return 0;

        if (enable_optimize && !can_precompute) {
            switch (optimize) {
                case BAD_EXPR:
#if TRACE_PARSE
                    printf("operator '%s' cannot have zero operand\n", op_tbl[tokens[sp].op.idx].name);
#endif
                    return 0;
                case GET_ZERO:
                case GET_ONE: {
                    /* finish walking down compound arity */
                    int _arity = 0;
                    while ((_arity += etoken_get_arity(&tokens[i])) && i >= 0) {
                        --_arity;
                        --i;
                    }
                    etoken_set_int32(&tokens[i], (optimize == GET_ZERO) ? 0 : 1);
                    /* clear locks and casttype */
                    tokens[i].gen.flags &= ~(VEC_LEN_LOCKED | TYPE_LOCKED);
                    tokens[i].gen.casttype = 0;
                    stk->num_tokens = i + 1;
                    return &tokens[i];
                }
                case GET_OPER:
                    /* copy tokens for non-zero operand */
                    for (; i < operand; i++)
                        memcpy(tokens + i, tokens + i + 1, TOKEN_SIZE);
                    stk->num_tokens = i + 1;
                    return &tokens[i];
                default:
                    break;
            }
        }

        /* walk down stk distance of arity again, promoting types
         * this time we will also touch sub-arguments */
        i = sp;
        tskip = vskip = 0;
        switch (tokens[sp].toktype & TOKEN_MASK) {
            case TOK_VECTORIZE:
                vskip = tokens[sp].fn.arity;
                depth = 0;
                break;
            case TOK_VAR:
                tskip = vskip = NUM_VAR_IDXS(tokens[sp].gen.flags);
                depth = 0;
                break;
            case TOK_ASSIGN:
                if (ASSIGN_KEEP_ARG & tokens[sp].toktype) {
                    vskip = 1;
                    depth = 0;
                    break;
                }
            default:
                vskip = 0;
                depth = arity;
                break;
        }
        estack_promote_tokens(stk, i, type, vec_len);
        while (--i >= 0) {
            int j = i;
            if (TOK_LOOP_END == tokens[i].toktype && tokens[i].ctl.flags & RT_VECTOR)
                vec_reduce = 1;
            else if (TOK_LOOP_START == tokens[i].toktype && tokens[i].ctl.flags & RT_VECTOR)
                vec_reduce = 0;
            if (tokens[i].toktype >= TOK_LOOP_START)
                continue;

            /* promote types within range of compound arity */
            do {
                if (vskip <= 0) {
                    estack_promote_tokens(stk, j, type, vec_reduce ? 0 : vec_len);
                    --depth;
                    if (!vec_reduce && !(tokens[j].gen.flags & VEC_LEN_LOCKED)) {
                        tokens[j].var.vec_len = vec_len;
                        if (TOK_VAR == tokens[j].toktype && tokens[j].var.idx < N_USER_VARS)
                            vars[tokens[j].var.idx].vec_len = vec_len;
                    }
                }
                else if (tskip <= 0) {
                    estack_promote_tokens(stk, j, type, 0);
                }

                if (TOK_COPY_FROM == tokens[j].toktype) {
                    int offset = tokens[j].ctl.cache_offset + 1;
                    while (offset > 0 && j > 0) {
                        --j;
                        if (TOK_SP_ADD == tokens[j].toktype)
                            offset -= tokens[j].lit.val.i;
                        else if (TOK_LOOP_START == tokens[j].toktype && tokens[j].ctl.flags & RT_INSTANCE)
                            --offset;
                        else if (TOK_LOOP_END == tokens[j].toktype && tokens[j].ctl.flags & RT_INSTANCE)
                            ++offset;
                        else if (tokens[j].toktype <= TOK_MOVE)
                            offset += etoken_get_arity(&tokens[j]) - 1;
                        estack_promote_tokens(stk, j, type, 0);
                    }
                    assert(j >= 0);
                }
            } while (TOK_COPY_FROM == tokens[j].toktype);

            if (TOK_VAR == tokens[i].toktype) {
                /* dont need to promote vector/signal/history/instance indices */
                int var_idxs = NUM_VAR_IDXS(tokens[i].gen.flags);
                if (var_idxs) {
                    tskip += var_idxs + 1;
                    vskip += var_idxs + 1;
                }
            }
            else if (TOK_ASSIGN & tokens[i].toktype) {
                int _arity = etoken_get_arity(&tokens[i]) + 1;
                if (ASSIGN_KEEP_ARG & tokens[i].toktype)
                    ++_arity;
                vskip += _arity;
                if (tskip > 0)
                    tskip += _arity;
            }
            else if (TOK_VECTORIZE == tokens[i].toktype || TOK_VFN == tokens[i].toktype) {
                int _arity = etoken_get_arity(&tokens[i]) + 1;
                vskip += _arity;
                if (tskip > 0)
                    tskip += _arity;
            }
            else if (tskip > 0) {
                int _arity = etoken_get_arity(&tokens[i]);
                tskip += _arity;
                vskip += _arity;
            }
            else if (vskip > 0) {
                vskip += etoken_get_arity(&tokens[i]);
            }
            else {
                depth += etoken_get_arity(&tokens[i]);
            }

            if (tskip > 0)
                --tskip;
            if (vskip > 0)
                --vskip;
            if (depth <= 0 && vskip <= 0)
                break;
        }
    }

    /* TODO: fix ordering of these VFN exceptions for more efficient check */
    if (!(tokens[sp].gen.flags & VEC_LEN_LOCKED)) {
        if (   tokens[sp].toktype != TOK_VFN
            || VFN_REVERSE == tokens[sp].fn.idx
            || VFN_SORT == tokens[sp].fn.idx
            || VFN_EMA == tokens[sp].fn.idx
            || VFN_EMD == tokens[sp].fn.idx
            || VFN_SCHMITT == tokens[sp].fn.idx)
            tokens[sp].gen.vec_len = vec_len;
    }

    /* if stk within bounds of arity was only constants, we're ok to compute */
    if (enable_optimize && can_precompute) {
#if TRACE_PARSE
        printf("precomputing tokens[%d:%d]\n", sp - arity, sp);
#endif
        if (precompute(stk, arity + 1)) {
#if TRACE_PARSE
            printf("error precomputing subexpression\n");
#endif
            return 0;
        }
    }
    return &tokens[stk->num_tokens-1];
}

// TODO: merge with _check_type()
static int estack_check_assign_type_and_len(estack stk, expr_var_t *vars)
{
    int sp = stk->num_tokens - 1, i = sp, j, expr_len = 0, vec_len = 0;
    etoken_t *tokens = stk->tokens;
    int8_t var = tokens[sp].var.idx;

    while (i >= 0 && (tokens[i].toktype & TOK_ASSIGN) && (tokens[i].var.idx == var)) {
        int num_var_idx = NUM_VAR_IDXS(tokens[i].gen.flags);
        --i;
        for (j = 0; j < num_var_idx; j++)
            i -= estack_get_substack_len(stk, i - j);
    }

    j = i;
    while (j < sp && !(tokens[j].toktype & TOK_ASSIGN))
        ++j;

    expr_len = sp - j;
    expr_len += estack_get_substack_len(stk, j);

    if (expr_len > sp + 1) {
#if TRACE_PARSE
        printf("error calculating subexpression length for type check\n");
#endif
        return -1;
    }

    /* if the subexpr contains uniform(), should pass assignment vec_len rather than 0 */
    for (--j; j > sp - expr_len; j--) {
        if (TOK_FN == tokens[j].toktype && FN_UNIFORM == tokens[j].fn.idx) {
            vec_len = tokens[sp].gen.vec_len;
        }
        if (ASSIGN_CONSTANT & tokens[sp].toktype && TOK_VAR == tokens[j].toktype) {
            if (tokens[j].var.idx == tokens[sp].var.idx) {
                tokens[sp].toktype &= ~ASSIGN_CONSTANT;
            }
            else {
                /* need to check if this variable has had a non-constant assignment earlier */
                int k;
                for (k = j-1; k >= 0; k--) {
                    if (   (tokens[k].toktype & TOK_ASSIGN)
                        && (!(ASSIGN_CONSTANT & tokens[k].toktype))
                        && (tokens[k].var.idx == tokens[sp].var.idx)) {
                        tokens[sp].toktype &= ~ASSIGN_CONSTANT;
                        break;
                    }
                }
            }
        }
    }

    estack_promote_tokens(stk, i, tokens[sp].gen.datatype, vec_len);

    /* cache num_tokens and set stack top to i */
    uint8_t tmp = stk->num_tokens;
    stk->num_tokens = i + 1;

    if (!estack_check_type(stk, vars, 1))
        return -1;

    estack_promote_tokens(stk, i, tokens[sp].gen.datatype, 0);

    /* restore num_tokens */
    stk->num_tokens = tmp;

    if (tokens[sp].var.idx < N_USER_VARS) {
        /* Check if this expression assignment is instance-reducing */
        int reducing = 1, skipping = 0;
        for (i = 0; i < expr_len; i++) {
            switch (tokens[sp - i].toktype) {
                case TOK_LOOP_START:
                    skipping = 0;
                    break;
                case TOK_LOOP_END:
                    skipping = 1;
                    reducing *= 2;
                    break;
                case TOK_VAR:
                    if (!skipping && tokens[sp - i].var.idx >= VAR_X_NEWEST)
                        reducing = 0;
                    break;
                default:
                    break;
            }
        }
        if (reducing > 1 && (vars[tokens[sp].var.idx].flags & VAR_INSTANCED))
            vars[tokens[sp].var.idx].flags &= ~VAR_INSTANCED;
    }
    return 0;
}

static void estack_update_vec_len(estack stk, unsigned int vec_len)
{
    if (vec_len > stk->vec_len)
        stk->vec_len = vec_len;
}

static void estack_lock_vec_len(estack stk)
{
    int arity = 1, idx = stk->num_tokens - 1;
    while ((idx >= 0) && arity--) {
        etoken tok = &stk->tokens[idx];
        tok->gen.flags |= VEC_LEN_LOCKED;
        // TODO: try etoken_get_arity() instead
        switch (tok->toktype) {
            case TOK_OP:        arity += op_tbl[tok->op.idx].arity; break;
            case TOK_FN:
            case TOK_VECTORIZE: arity += tok->fn.arity;             break;
            default:                                                break;
        }
        --idx;
    }
}

static int estack_get_eval_buffer_size(estack stk)
{
    int i = 0, sp = 0, eval_buffer_len = 0;
    etoken_t *tok = stk->tokens;
    while (i < stk->num_tokens && tok->toktype != TOK_END) {
        switch (tok->toktype & TOKEN_MASK) {
            case TOK_LITERAL:
            case TOK_VAR:
            case TOK_TT:
            case TOK_COPY_FROM:
            case TOK_OP:
            case TOK_FN:
            case TOK_VFN:
            case TOK_VECTORIZE:
            case TOK_MOVE:
                /* keep one stack element for the result */
                ++sp;
                /* continue... */
                /* consume operands/arguments but keep one stack element for the result */
                sp -= etoken_get_arity(tok);
                break;

            case TOK_ASSIGN:
            case TOK_ASSIGN_TT:
                sp -= etoken_get_arity(tok);
                if (ASSIGN_KEEP_ARG & tok->toktype)
                    ++sp;
            case TOK_LOOP_START:
                /* may need to cache instance */
            case TOK_SP_ADD:
                sp += etoken_get_arity(tok);
                break;
            case TOK_LOOP_END:
                /* may need to uncache instance */
                sp -= etoken_get_arity(tok);
                break;
            default:
                return -1;
        }
        if (sp > eval_buffer_len)
            eval_buffer_len = sp;
        ++tok;
        ++i;
    }
    return eval_buffer_len;
}

/* Calculate bitflags representing which source variables are required to evaluate a subexpression.
 * Runs recursively to handle nested null-coalesce operators. */
int find_req_src(estack stk, int first, int last)
{
    int i, src_req = 0;
    for (i = last; i >= first; i--) {
        etoken t = &stk->tokens[i];
        switch (t->toktype) {
            case TOK_VAR:
            case TOK_VAR_NUM_INST:
            case TOK_TT: {
                if (t->var.idx >= VAR_X_NEWEST) {
                    /* include flag for VAR_X_NEWEST */
                    src_req |= (0x1 << (t->var.idx - VAR_X_NEWEST));
                }
                break;
            }
            case TOK_OP: {
                if (OP_NULL_COALESCE == t->op.idx) {
                    --i;
                    int j = estack_get_substack_len(stk, i);
                    /* scan rh argument */
                    src_req |= find_req_src(stk, i - j + 1, i);
                    /* skip lh argument */
                    i -= j + estack_get_substack_len(stk, i - j);
                }
            }
            default:
                break;
        }
    }
    if (src_req & ~0x1)
        src_req &= ~0x1;
    return src_req;
}

/* Check each subexpression and insert conditional evaluation tokens as necessary to enable
 * skipping evaluation if criteria are not met.
 * Don't bother inserting conditional execution tokens for:
 * - initialization expressions
 * - expressions with one source and no self-timing
 * - subexpressions using VAR_X_NEWEST
 * - subexpressions using signal reduce
 * - subexpressions that are otherwise affected by all inputs
 */
int estack_update_eval_flags(estack stk, int num_inputs)
{
    int i, src_req = 0;

#if TRACE_PARSE
    printf("updating evaluation flags for %d subexpressions\n", stk->num_subexpr);
#endif

    /* TODO: refactor - merge this loop with below */
    /* TODO: could allow parts of expression to be evaluated even if other parts are waiting for input */
    src_req = find_req_src(stk, 0, stk->num_tokens - 1);

    if (1 == stk->num_subexpr) {
        /* conditional evaluation can be handled at map-level */
        return src_req;
    }
    if (1 == num_inputs) {
        /* check if expression includes self-timing tokens */
        int i;
        etoken_t *tok = stk->tokens;
        for (i = 0; i < stk->num_tokens; i++) {
            if (TOK_ASSIGN_TT == tok[i].toktype && VAR_NEXT == tok[i].var.idx)
                break;
        }
        if (i >= stk->num_tokens) {
            /* no need for conditional evaluation tokens */
            /* TODO: remove this if future development includes support for multiple output vars */
            return src_req;
        }
    }

    /* if no inputs cause evaluation conditional evaluation can be handled at map-level */
    for (i = 0; i < stk->num_tokens; i++) {
        etoken_t *tok = stk->tokens;
        if (   (TOK_VAR & tok[i].toktype || TOK_TT == tok[i].toktype)
            && tok[i].var.idx >= VAR_X_NEWEST
            && !(tok->gen.flags & VAR_MUTED))
            break;
    }
    if (i >= stk->num_tokens) {
        return src_req;
    }

    /* create a conditional expression token for each subexpr */
    etoken_t *newtoks = calloc(1, stk->num_subexpr * sizeof(etoken_t));
    for (i = 0; i < stk->num_subexpr; i++) {
        newtoks[i].toktype = TOK_COND_EVAL;
    }

    for (i = 0; i < num_inputs; i++) {
        /* calculate which subexpressions are affected directly or indirectly by this input */
        unsigned long int subexprs_implicated = 0;
        unsigned int vars_implicated = 0x1 << (i + VAR_X);
        unsigned int updated = 1;
        int s;
        while (updated) {
            int s;
            updated = 0;
            for (s = 0; s < stk->num_subexpr; s++) {
                int j, first = stk->subexpr_starts[s], last = first + stk->subexpr_lens[s] - 1;
                if ((subexprs_implicated >> s) & 0x1) {
                    continue;
                }
                for (j = first; j <= last; j++) {
                    etoken t = &stk->tokens[j];
                    int implicated = 0, toktype = t->toktype & TOKEN_MASK;
                    if (j < stk->init_offset) {
                        continue;
                    }
                    switch (toktype) {
                        case TOK_VAR:
                        case TOK_VAR_NUM_INST:
                        case TOK_TT:
                            if (   !(t->gen.flags & VAR_MUTED)
                                && (   VAR_X_NEWEST == t->var.idx
                                    || (vars_implicated >> t->var.idx) & 0x1)) {
                                implicated = 1;
                            }
                            break;
                        case TOK_LOOP_START:
                            if (RT_SIGNAL == (t->ctl.flags & REDUCE_TYPE_MASK))
                                implicated = 1;
                            break;
                        default:
                            break;
                    }
                    if (implicated) {
                        updated = 1;
                        subexprs_implicated |= (0x1 << s);
                        vars_implicated |= (0x1 << stk->tokens[last].var.idx);
                    }
                }
            }
        }
        for (s = 0; s < stk->num_subexpr; s++) {
            if ((subexprs_implicated >> s) & 0x1) {
                newtoks[s].cnd.eval_flags |= (0x1 << i);
            }
        }
    }

    uint8_t all_inputs = 0x1, last_flags;
    for (i = 1; i < num_inputs; i++) {
        all_inputs |= (0x1 << i);
    }
    last_flags = all_inputs;

    etoken last_cond_eval_tok = NULL;
    int j = 0;
    for (i = 0; i < stk->num_subexpr; i++) {
        uint8_t flags = newtoks[i].cnd.eval_flags;
        j += stk->subexpr_lens[i];
        if (j <= stk->init_offset) {
            /* by definition initialization subexpression do not depend on inputs */
            continue;
        }
        if (flags == last_flags) {
            /* go back and adjust jump for last cond eval token (if any) */
            if (last_cond_eval_tok) {
                last_cond_eval_tok->cnd.jump_offset += stk->subexpr_lens[i];
            }
            continue;
        }
        last_flags = flags;
        if (flags == all_inputs) {
            /* no need for conditional evaluation token */
            continue;
        }
        /* insert a conditional evaluation token */
#if TRACE_PARSE
        printf("inserting a conditional evaluation token before subexpression %d\n", i);
#endif
        newtoks[i].cnd.jump_offset = stk->subexpr_lens[i];
        last_cond_eval_tok = estack_insert(stk, stk->subexpr_starts[i], 1,
                                           &newtoks[i], ESTACK_PREPEND);
    }
    free(newtoks);
    return src_req;
}

/* checks if the stack contains references to input variables that do not occur within a reduce
 * sub-expression */
static int estack_get_reduces_inst(estack stk)
{
    int i, reducing = 0, input_found = 0;
    for (i = 0; i < stk->num_tokens; i++) {
        etoken tok = &stk->tokens[i];
        switch (tok->toktype) {
            case TOK_LOOP_START:
                if (tok->ctl.flags & RT_INSTANCE)
                    reducing = 1;
                break;
            case TOK_LOOP_END:
                if (tok->ctl.flags & RT_INSTANCE)
                    reducing = 0;
            case TOK_VAR:
                if (tok->var.idx >= VAR_X_NEWEST) {
                    if (!reducing)
                        return 0;
                    input_found = 1;
                }
                break;
            default:
                break;
        }
    }
    return input_found;
}

#if TRACE_PARSE
static void estack_print(const char *s, estack stk, expr_var_t *vars, int show_init_line)
{
    int i;
    etoken_t *tokens = stk->tokens;
    if (s)
        printf("%s:\n", s);
    if (stk->num_tokens) {
        for (i = 0; i < stk->num_tokens; i++) {
            if (i && show_init_line && i == stk->init_offset)
                printf("  --- <INITIALISATION DONE> ---\n");
            printf(" %2d: ", i);
            etoken_print(&tokens[i], vars, 1);
            printf("\n");
        }
    }
    else {
        printf("  --- <EMPTY> ---\n");
    }
}
#endif /* TRACE_PARSE */

#endif /* __MPR_EXPR_STACK_H__ */
