#ifndef __MPR_EXPR_EVALUATOR_H__
#define __MPR_EXPR_EVALUATOR_H__

#include <fenv.h>
#include <math.h>
#include <errno.h>
#include "expr_buffer.h"
#include "expr_struct.h"
#include "expr_token.h"
#include <mapper/mapper.h>

#define UNARY_OP_CASE(OP, SYM, T)               \
    case OP: {                                  \
        int i;                                  \
        for (i = sp; i < sp + lens[dp]; i++)    \
            vals[i].T SYM vals[i].T;            \
        break;                                  \
    }

#define BINARY_OP_CASE(OP, SYM, T)                                  \
    case OP: {                                                      \
        int i, j;                                                   \
        for (i = 0, j = sp; i < lens[dp]; i++, j++)                 \
            vals[j].T = vals[j].T SYM vals[sp + vlen + i % rlen].T; \
        break;                                                      \
    }

#define CONDITIONAL_CASES(T)                                        \
    case OP_IF_ELSE: {                                              \
        int i, j;                                                   \
        for (i = 0, j = sp; i < lens[dp]; i++, j++) {               \
            if (!vals[j].T)                                         \
                vals[j].T = vals[sp + vlen + i % rlen].T;           \
        }                                                           \
        break;                                                      \
    }                                                               \
    case OP_IF_THEN_ELSE: {                                         \
        int i, j;                                                   \
        for (i = 0, j = sp; i < lens[dp]; i++, j++) {               \
            if (vals[j].T)                                          \
                vals[j].T = vals[sp + vlen + i % rlen].T;           \
            else                                                    \
                vals[j].T = vals[sp + 2 * vlen + i % lens[dp + 2]].T;\
        }                                                           \
        break;                                                      \
    }

#define NULL_COALESCE_CASE(T)                                       \
    case OP_NULL_COALESCE: {                                        \
        if (found_null) {                                           \
            int i, j;                                               \
            for (i = 0, j = sp; i < lens[dp]; i++, j++)             \
                vals[j].T = vals[sp + vlen + i % rlen].T;           \
            found_null = 0;                                         \
            break;                                                  \
        }                                                           \
        break;                                                      \
    }

#define OP_CASES_META(EL)                                   \
    BINARY_OP_CASE(OP_ADD, +, EL);                          \
    BINARY_OP_CASE(OP_SUBTRACT, -, EL);                     \
    BINARY_OP_CASE(OP_MULTIPLY, *, EL);                     \
    BINARY_OP_CASE(OP_IS_EQUAL, ==, EL);                    \
    BINARY_OP_CASE(OP_IS_NOT_EQUAL, !=, EL);                \
    BINARY_OP_CASE(OP_IS_LESS_THAN, <, EL);                 \
    BINARY_OP_CASE(OP_IS_LESS_THAN_OR_EQUAL, <=, EL);       \
    BINARY_OP_CASE(OP_IS_GREATER_THAN, >, EL);              \
    BINARY_OP_CASE(OP_IS_GREATER_THAN_OR_EQUAL, >=, EL);    \
    BINARY_OP_CASE(OP_LOGICAL_AND, &&, EL);                 \
    BINARY_OP_CASE(OP_LOGICAL_OR, ||, EL);                  \
    UNARY_OP_CASE(OP_LOGICAL_NOT, =!, EL);                  \
    CONDITIONAL_CASES(EL);                                  \
    NULL_COALESCE_CASE(EL);

MPR_INLINE static int _max(int a, int b)
{
    return a > b ? a : b;
}

#define SET_STACK_PTR(ADDEND)           \
    dp = ADDEND;                        \
    assert(dp >= 0 || dp < buff->size); \
    sp = dp * vlen;

#define INCR_STACK_PTR(ADDEND)          \
    dp += ADDEND;                       \
    assert(dp >= 0 && dp < buff->size); \
    sp = dp * vlen;

#define SET_TYPE(TYPE)  \
    types[dp] = TYPE;

#define SET_LEN(LEN)    \
    lens[dp] = LEN;

#if TRACE_EVAL
#define TYPE_ERROR(TYPE)                                \
{                                                       \
    printf("     illegal type %d/'%c'\n", TYPE, TYPE);  \
    goto error;                                         \
}
#define OP_ERROR(OP)                    \
{                                       \
    printf("     illegal op %d\n", OP); \
    goto error;                         \
}
#define VAR_IDX_ERROR(IDX)                          \
{                                                   \
    printf("     illegal variable idx %d\n", IDX);  \
    goto error;                                     \
}
#else
#define TYPE_ERROR(TYPE)    \
{                           \
    goto error;             \
}
#define OP_ERROR(OP)        \
{                           \
    goto error;             \
}
#define VAR_IDX_ERROR(IDX)  \
{                           \
    goto error;             \
}
#endif

MPR_INLINE static int _newest_val_idx(mpr_value *vals, int num_vals, int inst_idx)
{
    int i, newest_idx = 0;
    mpr_time newest = mpr_value_get_time(vals[0], inst_idx, 0);
    for (i = 1; i < num_vals; i++) {
        mpr_time t = mpr_value_get_time(vals[i], inst_idx, 0);
        int res = mpr_time_cmp(newest, t);
#if TRACE_EVAL
        mpr_time_print(mpr_value_get_time(vals[newest_idx], inst_idx, 0));
        if (res < 0)
            printf(" < ");
        else if (res > 0)
            printf(" > ");
        else
            printf(" = ");
        mpr_time_print(mpr_value_get_time(vals[i], inst_idx, 0));
        printf("\n");
#endif
        if (res < 0) {
            newest_idx = i;
            newest = t;
        }
    }
    return newest_idx;
}

#define BAIL_UNLESS(X)  \
    if (!X) goto bail;

int mpr_expr_eval(mpr_expr expr, ebuffer buff, mpr_value *v_in, mpr_value *v_vars,
                  mpr_value v_out, mpr_time *time, mpr_value v_next, int inst_idx)
{
#if TRACE_EVAL
    printf("evaluating expression with instance index %d at time %f\n",
           inst_idx, time ? mpr_time_as_dbl(*time) : -1);
#endif
    estack stk = expr->stack;
    etoken_t *tok = stk->tokens, *end = tok + stk->num_tokens, *init = tok + stk->init_offset;
    int dp = -1, sp = -stk->vec_len, status = 1 | EXPR_EVAL_DONE;
    /* Note: signal, history, and vector reduce are currently limited to 255 tokens here */
    uint8_t alive = 1, muted = 0, found_null = 0, reducing_inst = 0, vlen = stk->vec_len;
    uint8_t hist_offset = 0, sig_offset = 0, vec_offset = 0;
    mpr_value x = NULL;
    mpr_time then;

    evalue vals = buff->vals;
    mpr_time *times = buff->times;
    uint8_t *lens = buff->lens, src_updated = 0;
    mpr_type *types = buff->types;

    if (v_out) {
        if (stk->initialized) {
#if TRACE_EVAL
            printf("advancing start token to %d\n", stk->init_offset);
#endif
            tok = init;
        }
        else {
#if TRACE_EVAL
            printf("initializing from token 0\n");
#endif
            stk->initialized = 1;
        }
    }

    if (v_vars) {
        if (expr->inst_ctl >= 0 && expr->inst_ctl < expr->num_vars) {
            /* recover instance state */
            mpr_value v = v_vars[expr->inst_ctl];
            int *vi = mpr_value_get_value(v, inst_idx, 0);
            alive = (0 != vi[0]);
        }
        if (expr->mute_ctl >= 0 && expr->mute_ctl < expr->num_vars) {
            /* recover mute state */
            mpr_value v = v_vars[expr->mute_ctl];
            int *vi = mpr_value_get_value(v, inst_idx, 0);
            muted = (0 != vi[0]);
        }
    }

    if (v_out) {
        /* Increment index position of output data structure.
         * Also copy last value in case only certain elements are set in this update. */
        then = mpr_value_get_time(v_out, inst_idx, 0);
        mpr_value_cpy_next(v_out, inst_idx, time ? *time : MPR_NOW);
    }

    /* choose one input to represent active instances
     * for now we will choose the input with the highest instance count
     * TODO: consider alternatives */
    if (v_in) {
        int i;
        x = v_in[0];
        for (i = 1; i < expr->num_src; i++) {
            if (mpr_value_get_num_inst(v_in[i]) > mpr_value_get_num_inst(x))
                x = v_in[i];
        }
    }

#if TRACE_EVAL
    printf("instruction\targuments\t\tresult\n");

#endif

    while (tok < end) {
  repeat:
#if TRACE_EVAL
        printf(" %2ld: ", (tok - stk->tokens));
        etoken_print(tok, expr->vars, 0);
        printf("\r\t\t\t\t\t");
#endif

        /* Clear error flags */
        feclearexcept(FE_ALL_EXCEPT);
        errno = 0;

        switch (tok->toktype & TOKEN_MASK) {
        case TOK_COND_EVAL: {
#if TRACE_EVAL
            printf("COND EVAL\n");
#endif
            if (v_in && v_out) {
                /* calculate bitflags for updated sources */
                // TODO: skip this calculation for subsequent conditional evaluation tokens
                int i;
                for (i = 0; i < expr->num_src; i++) {
                    if (mpr_value_get_updated(v_in[i], inst_idx, then))
                        src_updated |= 0x1 << i;
                }
            }
            // TODO: find more efficient way of indicating that this eval was called by next?
            if (  !(tok->cnd.eval_flags & src_updated)
                && (mpr_time_get_diff(mpr_value_get_time(v_next, inst_idx, 0), *time) > 0.001)) {
                tok += tok->cnd.jump_offset;
#if TRACE_EVAL
                printf("condition not met – skipping %d tokens to next subexpression.\n",
                       tok->cnd.jump_offset);
#endif
            }
            break;
        }
        case TOK_LITERAL:
        case TOK_VLITERAL:
            INCR_STACK_PTR(1);
            SET_TYPE(tok->gen.datatype);
            SET_LEN(tok->gen.vec_len);
            /* TODO: remove vector building? */
            switch (types[dp]) {
#define TYPED_CASE(MTYPE, T)                                            \
                case MTYPE:                                             \
                    if (TOK_LITERAL == tok->toktype) {                  \
                        int i;                                          \
                        for (i = sp; i < sp + lens[dp]; i++)            \
                            vals[i].T = tok->lit.val.T;                 \
                    }                                                   \
                    else {                                              \
                        int i, j;                                       \
                        for (i = sp, j = 0; i < sp + lens[dp]; i++, j++)\
                            vals[i].T = tok->lit.val.T##p[j];           \
                    }                                                   \
                    break;
                TYPED_CASE(MPR_INT32, i)
                TYPED_CASE(MPR_FLT, f)
                TYPED_CASE(MPR_DBL, d)
#undef TYPED_CASE
                default: {
                    TYPE_ERROR(types[dp]);
                }
            }
            mpr_time_set(&times[dp], MPR_TIME_0);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        case TOK_VAR:
        case TOK_TT: {
            mpr_value v;
            int hidx = -hist_offset, vidx, idxp = dp;
            float hwt = 0.f, vwt = 0.f;
#if TRACE_EVAL
            printf("\n\t\t%s", TOK_VAR == tok->toktype ? "var" : "tt");
#endif

            if (VAR_Y == tok->var.idx) {
                BAIL_UNLESS(v_out);
                v = v_out;
#if TRACE_EVAL
                printf("[y]");
#endif
            }
            else if (VAR_NOW == tok->var.idx) {
                int i;
                double t_d;
                BAIL_UNLESS(time);
#if TRACE_EVAL
                printf("[now]");
#endif
                SET_STACK_PTR(idxp + 1);
                t_d = mpr_time_as_dbl(*time);
                for (i = sp; i < sp + tok->gen.vec_len; i++)
                    vals[i].d = t_d;
                SET_TYPE(MPR_DBL);
                SET_LEN(tok->gen.vec_len);
                mpr_time_set(&times[dp], *time);
#if TRACE_EVAL
                printf("\r\t\t\t\t\t");
                evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
                break;
            }
            else if (VAR_NEXT == tok->var.idx) {
                BAIL_UNLESS(v_next);
                v = v_next;
#if TRACE_EVAL
                printf("[next]");
#endif
            }
            else if (tok->var.idx >= VAR_X_NEWEST) {
                BAIL_UNLESS(v_in);
                if (VAR_X_NEWEST == tok->var.idx) {
                    /* Find most recently-updated source signal */
                    int newest_idx = _newest_val_idx(v_in, expr->num_src, inst_idx);
                    v = v_in[newest_idx];
#if TRACE_EVAL
                    printf("[x$%d/%d]", newest_idx, expr->num_src);
#endif
                }
                else if (!(tok->gen.flags & VAR_SIG_IDX)) {
                    v = v_in[tok->var.idx - VAR_X + sig_offset];
#if TRACE_EVAL
                    printf("[x$%d]", tok->var.idx - VAR_X + sig_offset);
#endif
                }
                else {
                    assert(idxp >= 0);
                    if (MPR_INT32 == types[idxp]) {
                        int sidx = vals[sp].i % expr->num_src;
                        if (sidx < 0)
                            sidx += expr->num_src;
                        v = v_in[sidx];
                        --idxp;
#if TRACE_EVAL
                        printf("[x$%d]", sidx);
#endif
                    }
                    else {
                        TYPE_ERROR(types[idxp]);
                    }
                }

                /* This reference to the variable x is non-reducing and mpr_expr_eval() should be
                 * called again for each instance. Thus we remove the EVAL_DONE flag from status. */
                if (!reducing_inst)
                    status &= ~EXPR_EVAL_DONE;
            }
            else if (tok->var.idx >= 0 && tok->var.idx < expr->num_vars) {
                BAIL_UNLESS(v_vars);
                v = v_vars[tok->var.idx];
#if TRACE_EVAL
                if (expr->vars && expr->vars[tok->var.idx].name)
                    printf("[%d:%s]", tok->var.idx, expr->vars[tok->var.idx].name);
                else
                    printf("[%d]", tok->var.idx);
#endif
            }
            else {
                VAR_IDX_ERROR(tok->var.idx);
            }

            if (mpr_value_get_num_samps(v, inst_idx) <= 0) {
                if (    tok->var.idx >= VAR_X_NEWEST
                    && !(expr->src_req & (0x1 << (tok->var.idx - VAR_X_NEWEST)))) {
#if TRACE_EVAL
                    printf("\r\t\t\t\t\tno values but source is not required! continuing...\n");
#endif
                    found_null = 1;

                }
                else {
#if TRACE_EVAL
                    printf("\r\t\t\t\t\tno values! exiting...\n");
#endif
                    return 0;
                }
            }

            if (tok->gen.flags & VAR_HIST_IDX) {
                double intpart;
                int i = idxp * vlen;
                assert(idxp >= 0);
                switch (types[idxp]) {
                    case MPR_INT32: hidx = vals[i].i;                                       break;
                    case MPR_FLT:   hwt = -modf(vals[i].f, &intpart); hidx = (int)intpart;  break;
                    case MPR_DBL:   hwt = -modf(vals[i].d, &intpart); hidx = (int)intpart;  break;
                    default:        { TYPE_ERROR(types[idxp]); }
                }
                --idxp;
            }
#if TRACE_EVAL
            if (hwt)
                printf("{%g/%d}", hidx + -hwt, mpr_value_get_mlen(v));
            else
                printf("{%d/%d}", hidx, mpr_value_get_mlen(v));
#endif

            if (tok->gen.flags & VAR_VEC_IDX) {
                double intpart;
                int i = idxp * vlen;
                assert(idxp >= 0);
                switch (types[idxp]) {
                    case MPR_INT32: vidx = vals[i].i;                                       break;
                    case MPR_FLT:   vwt = modf(vals[i].f, &intpart); vidx = (int)intpart;   break;
                    case MPR_DBL:   vwt = modf(vals[i].d, &intpart); vidx = (int)intpart;   break;
                    default:        { TYPE_ERROR(types[idxp]); }
                }
                if (vwt < 0) {
                    --vidx;
                    vwt *= -1;
                }
                else if (vwt)
                    vwt = 1 - vwt;
                --idxp;
            }
            else
                vidx = tok->var.vec_idx + vec_offset;
#if TRACE_EVAL
            if (TOK_VAR == tok->toktype) {
                if (vwt)
                    printf("[%g]\r\t\t\t\t\t", vidx + 1 - vwt);
                else
                    printf("[%d]\r\t\t\t\t\t", vidx);
            }
            else {
                printf("\r\t\t\t\t\t");
            }
#endif

            /* STUB: instance indexing will go here */
            /* if (tok->gen.flags & VAR_INST_IDX) {
                ...
            } */

            SET_STACK_PTR(idxp + 1);

            mpr_time_set(&times[dp], mpr_value_get_time(v, inst_idx, hidx));
            if (0 == mpr_time_cmp(times[dp], MPR_TIME_0)) {
                mpr_time_set(&times[dp], mpr_value_get_start(v, inst_idx));
            }
            if (hwt) {
                mpr_time then = mpr_value_get_time(v, inst_idx, hidx - 1);
                if (0 == mpr_time_cmp(then, MPR_TIME_0)) {
                    then = mpr_value_get_start(v, inst_idx);
                }
                mpr_time_add_dbl(&times[dp], mpr_time_get_diff(times[dp], then) * -hwt);
            }

            if (TOK_VAR == tok->toktype) {
                SET_TYPE(mpr_value_get_type(v));
                SET_LEN(tok->gen.vec_len ? tok->gen.vec_len : mpr_value_get_vlen(v));
                switch (mpr_value_get_type(v)) {
#define COPY_TYPED(MTYPE, TYPE, T)                                                      \
                    case MTYPE: {                                                       \
                        int i, j, vlen = mpr_value_get_vlen(v);                         \
                        TYPE *a = (TYPE*)mpr_value_get_value(v, inst_idx, hidx);        \
                        if (!a)                                                         \
                            break;                                                      \
                        if (vwt) {                                                      \
                            register TYPE temp;                                         \
                            register float ivwt = 1 - vwt;                              \
                            for (i = 0, j = sp; i < lens[dp]; i++, j++) {               \
                                int vec_idx = (i + vidx) % vlen;                        \
                                if (vec_idx < 0) vec_idx += vlen;                       \
                                temp = a[vec_idx] * vwt;                                \
                                vec_idx = (vec_idx + 1) % vlen;                         \
                                temp += a[vec_idx] * ivwt;                              \
                                vals[j].T = temp;                                       \
                            }                                                           \
                        }                                                               \
                        else {                                                          \
                            for (i = 0, j = sp; i < lens[dp]; i++, j++) {               \
                                int vec_idx = (i + vidx) % vlen;                        \
                                if (vec_idx < 0) vec_idx += vlen;                       \
                                vals[j].T = a[vec_idx];                                 \
                            }                                                           \
                        }                                                               \
                        if (hwt) {                                                      \
                            register float ihwt = 1 - hwt;                              \
                            a = (TYPE*)mpr_value_get_value(v, inst_idx, hidx - 1);      \
                            if (vwt) {                                                  \
                                register TYPE temp;                                     \
                                register float ivwt = 1 - vwt;                          \
                                for (i = 0, j = sp; i < lens[dp]; i++, j++) {           \
                                    int vec_idx = (i + vidx) % vlen;                    \
                                    if (vec_idx < 0) vec_idx += vlen;                   \
                                    temp = a[vec_idx] * vwt;                            \
                                    vec_idx = (vec_idx + 1) % vlen;                     \
                                    temp += a[vec_idx] * ivwt;                          \
                                    vals[j].T = vals[j].T * hwt + temp * ihwt;          \
                                }                                                       \
                            }                                                           \
                            else {                                                      \
                                for (i = 0, j = sp; i < lens[dp]; i++, j++) {           \
                                    int vec_idx = (i + vidx) % vlen;                    \
                                    if (vec_idx < 0) vec_idx += vlen;                   \
                                    vals[i].T = vals[i].T * hwt + a[vec_idx] * (1 - hwt);\
                                }                                                       \
                            }                                                           \
                        }                                                               \
                        break;                                                          \
                    }
                    COPY_TYPED(MPR_INT32, int, i)
                    COPY_TYPED(MPR_FLT, float, f)
                    COPY_TYPED(MPR_DBL, double, d)
#undef COPY_TYPED
                    default: {
                        TYPE_ERROR(mpr_value_get_type(v));
                    }
                }
            }
            else {
                /* (TOK_TT == tok->toktype) */
                int i;
                double t_d = mpr_time_as_dbl(times[dp]);
                for (i = sp; i < sp + tok->gen.vec_len; i++)
                    vals[i].d = t_d;
                SET_TYPE(MPR_DBL);
                SET_LEN(tok->gen.vec_len);
            }
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_VAR_NUM_INST: {
            int i;
            INCR_STACK_PTR(1);
            SET_TYPE(MPR_INT32);
            SET_LEN(tok->gen.vec_len);
            if (VAR_Y == tok->var.idx) {
                BAIL_UNLESS(v_out);
                vals[sp].i = mpr_value_get_num_active_inst(v_out);
            }
            else if (tok->var.idx >= VAR_X_NEWEST) {
                BAIL_UNLESS(v_in);
                if (VAR_X_NEWEST == tok->var.idx) {
                    int newest_idx = _newest_val_idx(v_in, expr->num_src, inst_idx);
                    vals[sp].i = mpr_value_get_num_active_inst(v_in[newest_idx]);
                }
                else
                    vals[sp].i = mpr_value_get_num_active_inst(v_in[tok->var.idx - VAR_X]);
            }
            else if (tok->var.idx >= 0 && tok->var.idx < expr->num_vars) {
                BAIL_UNLESS(v_vars);
                vals[sp].i = mpr_value_get_num_active_inst(v_vars[tok->var.idx]);
            }
            else {
                VAR_IDX_ERROR(tok->var.idx);
            }

            for (i = 1; i < tok->gen.vec_len; i++)
                vals[sp + i].i = vals[sp].i;

            /* TODO: perhaps we should load most recent timestamp from active instance? */
            mpr_time_set(&times[dp], *time);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_VAR_INST_IDX: {
            int i;
            INCR_STACK_PTR(1);
            SET_TYPE(MPR_INT32);
            SET_LEN(tok->gen.vec_len);
            for (i = 0; i < tok->gen.vec_len; i++)
                vals[sp + i].i = inst_idx;
            times[dp] = MPR_TIME_0;
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_OP: {
            // use most recent timestamp in args
            uint8_t i, max_len, rlen, arity = tok->op.arity;
            INCR_STACK_PTR(1 - arity);
            /* first copy vals[sp] elements if necessary */
            max_len = lens[dp];
            for (i = 1; i < arity; i++) {
                max_len = _max(max_len, lens[dp + i]);

                /* use most recent timestamp within operator arity */
                if (0 > mpr_time_cmp(times[dp], times[dp + i])) {
                    mpr_time_set(&times[dp], times[dp + i]);
                }
            }
            for (i = 0; i < arity; i++) {
                int diff = max_len - lens[dp];
                while (diff > 0) {
                    int min_diff = lens[dp] > diff ? diff : lens[dp];
                    evalue_cpy(&vals[sp + lens[dp]], &vals[sp], min_diff);
                    lens[dp] += min_diff;
                    diff -= min_diff;
                }
            }
            rlen = lens[dp + arity - 1];
            switch (types[dp]) {
                case MPR_INT32: {
                    switch (tok->op.idx) {
                        OP_CASES_META(i);
                        case OP_DIVIDE: {
                            /* Check for divide-by-zero */
                            int i, j;
                            for (i = 0, j = 0; i < max_len; i++, j = (j + 1) % rlen) {
                                if (vals[sp + vlen + j].i)
                                    vals[sp + i].i /= vals[sp + vlen + j].i;
                                else {
#if TRACE_EVAL
                                    printf("... integer divide-by-zero detected, skipping assignment.\n");
#endif
                                    goto skip_assignment_with_error;
                                }
                            }
                            break;
                        }
                        BINARY_OP_CASE(OP_MODULO, %, i);
                        BINARY_OP_CASE(OP_LEFT_BIT_SHIFT, <<, i);
                        BINARY_OP_CASE(OP_RIGHT_BIT_SHIFT, >>, i);
                        BINARY_OP_CASE(OP_BITWISE_AND, &, i);
                        BINARY_OP_CASE(OP_BITWISE_OR, |, i);
                        BINARY_OP_CASE(OP_BITWISE_XOR, ^, i);
                        default: {
                            OP_ERROR(tok->op.idx);
                        }
                    }
                    break;
                }
                case MPR_FLT: {
                    switch (tok->op.idx) {
                        OP_CASES_META(f);
                        BINARY_OP_CASE(OP_DIVIDE, /, f);
                        case OP_MODULO: {
                            int i;
                            for (i = 0; i < max_len; i++)
                                vals[sp + i].f = fmodf(vals[sp + i].f, vals[sp + vlen + i % rlen].f);
                            break;
                        }
                        default: {
                            OP_ERROR(tok->op.idx);
                        }
                    }
                    break;
                }
                case MPR_DBL: {
                    switch (tok->op.idx) {
                        OP_CASES_META(d);
                        BINARY_OP_CASE(OP_DIVIDE, /, d);
                        case OP_MODULO: {
                            int i;
                            for (i = 0; i < max_len; i++)
                                vals[sp + i].d = fmod(vals[sp + i].d, vals[sp + vlen + i % rlen].d);
                            break;
                        }
                        default: {
                            OP_ERROR(tok->op.idx);
                        }
                    }
                    break;
                }
                default: {
                    TYPE_ERROR(types[dp]);
                }
            }
            SET_TYPE(tok->gen.datatype);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            if (errno || fetestexcept(FE_DIVBYZERO | FE_INVALID))
                goto skip_assignment_with_error;
            break;
        }
        case TOK_FN: {
            int diff;
            uint8_t i, max_len, llen, rlen = 0, arity = tok->fn.arity;
            INCR_STACK_PTR(1 - arity);
            /* TODO: use preprocessor macro or inline func here */
            /* first copy vals[sp] elements if necessary */
            max_len = lens[dp];
            for (i = 1; i < arity; i++) {
                max_len = _max(max_len, lens[dp + i]);

                /* use most recent timestamp within operator arity */
                if (0 > mpr_time_cmp(times[dp], times[dp + i])) {
                    mpr_time_set(&times[dp], times[dp + i]);
                }
            }
            diff = max_len - lens[dp];
            while (diff > 0) {
                int min_diff = lens[dp] > diff ? diff : lens[dp];
                evalue_cpy(&vals[sp + lens[dp]], &vals[sp], min_diff);
                lens[dp] += min_diff;
                diff -= min_diff;
            }
            llen = lens[dp];
            if (arity > 1)
                rlen = lens[dp + 1];
            SET_TYPE(tok->gen.datatype);
            switch (types[dp]) {
#define TYPED_CASE(MTYPE, FN, T)                                                                \
                case MTYPE:                                                                     \
                    switch (arity) {                                                            \
                        case 0:                                                                 \
                            for (i = 0; i < llen; i++)                                          \
                                vals[sp + i].T = ((FN##_arity0*)fn_tbl[tok->fn.idx].FN)();      \
                            break;                                                              \
                        case 1:                                                                 \
                            for (i = 0; i < llen; i++)                                          \
                                vals[sp + i].T = (((FN##_arity1*)fn_tbl[tok->fn.idx].FN)        \
                                                  (vals[sp + i].T));                            \
                            break;                                                              \
                        case 2:                                                                 \
                            for (i = 0; i < llen; i++)                                          \
                                vals[sp + i].T = (((FN##_arity2*)fn_tbl[tok->fn.idx].FN)        \
                                                  (vals[sp + i].T, vals[sp + vlen + i % rlen].T));\
                            break;                                                              \
                        case 3:                                                                 \
                            for (i = 0; i < llen; i++)                                          \
                                vals[sp + i].T = (((FN##_arity3*)fn_tbl[tok->fn.idx].FN)        \
                                                  (vals[sp + i].T, vals[sp + vlen + i % rlen].T,\
                                                   vals[sp + 2 * vlen + i % lens[dp + 2]].T));  \
                            break;                                                              \
                        case 4:                                                                 \
                            for (i = 0; i < llen; i++)                                          \
                                vals[sp + i].T = (((FN##_arity4*)fn_tbl[tok->fn.idx].FN)        \
                                                  (vals[sp + i].T, vals[sp + vlen + i % rlen].T,\
                                                   vals[sp + 2 * vlen + i % lens[dp + 2]].T,    \
                                                   vals[sp + 3 * vlen + i % lens[dp + 3]].T));  \
                            break;                                                              \
                        default: goto error;                                                    \
                    }                                                                           \
                break;
                TYPED_CASE(MPR_INT32, fn_int, i)
                TYPED_CASE(MPR_FLT, fn_flt, f)
                TYPED_CASE(MPR_DBL, fn_dbl, d)
#undef TYPED_CASE
                default: {
                    TYPE_ERROR(types[dp]);
                }
            }
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            if (errno || fetestexcept(FE_DIVBYZERO | FE_INVALID))
                goto skip_assignment_with_error;
            break;
        }
        case TOK_VFN: {
            uint8_t i, arity = tok->fn.arity;
            INCR_STACK_PTR(1 - arity);

            /* use most recent timestamp within operator arity */
            for (i = 1; i < arity; i++) {
                if (0 > mpr_time_cmp(times[dp], times[dp + i])) {
                    mpr_time_set(&times[dp], times[dp + i]);
                }
            }

            if (VFN_CONCAT != tok->fn.idx && (arity > 1 || VFN_DOT == tok->fn.idx)) {
                int max_len = tok->gen.vec_len;
                for (i = 0; i < arity; i++)
                    max_len = max_len > lens[dp + i] ? max_len : lens[dp + i];
                for (i = 0; i < arity; i++) {
                    /* we need to ensure the vector lengths are equal */
                    while (lens[dp + i] < max_len) {
                        int diff = max_len - lens[dp + i];
                        diff = diff < lens[dp + i] ? diff : lens[dp + i];
                        evalue_cpy(&vals[sp + lens[dp + i]], &vals[sp], diff);
                        lens[dp + i] += diff;
                    }
                    sp += vlen;
                }
                sp = dp * vlen;
            }
            SET_TYPE(tok->gen.datatype);
            switch (types[dp]) {
#define TYPED_CASE(MTYPE, FN)                                                               \
                case MTYPE:                                                                 \
                    (((vfn_template*)vfn_tbl[tok->fn.idx].FN)(vals + sp, lens + dp, vlen)); \
                    break;
                TYPED_CASE(MPR_INT32, fn_int)
                TYPED_CASE(MPR_FLT, fn_flt)
                TYPED_CASE(MPR_DBL, fn_dbl)
#undef TYPED_CASE
                default:
                    break;
            }

            if (vfn_tbl[tok->fn.idx].reduce) {
                for (i = 1; i < tok->gen.vec_len; i++)
                    vals[sp + i].d = vals[sp].d;
                SET_LEN(tok->gen.vec_len);
            }
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
            if (   VFN_MAXMIN == tok->fn.idx
                || VFN_SUMNUM == tok->fn.idx
                || VFN_CONCAT == tok->fn.idx) {
                printf("\t\t\t\t\t");
                evalue_print(vals + sp + vlen, times[dp], types[dp + 1], lens[dp + 1], dp + 1);
            }
#endif
            if (errno == EDOM || fetestexcept(FE_DIVBYZERO | FE_INVALID))
                goto skip_assignment_with_error;
            break;
        }
        case TOK_LOOP_START:
#if TRACE_EVAL
            switch (tok->ctl.flags & REDUCE_TYPE_MASK) {
                case RT_HISTORY:
                    printf("History idx = -%d.\n", tok->ctl.reduce_start);
                    break;
                case RT_INSTANCE:
                    printf("Instance idx = %d.\n", inst_idx);
                    break;
                case RT_SIGNAL:
                    printf("Signal idx = 0.\n");
                    break;
                case RT_VECTOR:
                    printf("Vector idx = 0.\n");
                    break;
                default:
                    printf("Illegal reduce type\n");
                    goto error;
            }
#endif
            switch (tok->ctl.flags & REDUCE_TYPE_MASK) {
                case RT_HISTORY:
                    /* Set history start sample */
                    hist_offset = tok->ctl.reduce_start;
                    break;
                case RT_INSTANCE:
                    /* cache previous instance idx */
                    INCR_STACK_PTR(1);
                    vals[sp].i = inst_idx;
                    ++reducing_inst;
#if TRACE_EVAL
                    printf("Caching instance idx %d on the eval stack: ", inst_idx);
                    evalue_print(vals + sp, times[dp], MPR_INT32, 1, dp);
#endif
                    if (x) {
                        int i;
                        /* find first active instance idx */
                        for (i = 0; i < mpr_value_get_num_inst(x); i++) {
                            if (mpr_value_get_num_samps(x, i) >= expr->max_src_mlen)
                                break;
                        }
                        if (i >= mpr_value_get_num_inst(x)) {
                            /* no instances available */
#if TRACE_EVAL
                            printf("No instances available for instance reduce.\n");
#endif
                            if (alive) {
                                if (status & EXPR_UPDATE)
                                    status |= EXPR_RELEASE_AFTER_UPDATE;
                                else
                                    status |= EXPR_RELEASE_BEFORE_UPDATE;
                            }
                            /* advance to next subexpression */
                            goto skip_assignment;
                        }
                        inst_idx = i;
                    }
                    break;
                case RT_VECTOR:
                    /* Set vector start index */
                    vec_offset = tok->ctl.reduce_start;
                    break;
                default:
                    break;
            }
            break;
        case TOK_SP_ADD:
            INCR_STACK_PTR(tok->lit.val.i);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
            printf("\n");
#endif
            break;
        case TOK_LOOP_END:
            switch (tok->ctl.flags & REDUCE_TYPE_MASK) {
                case RT_HISTORY:
                    if (hist_offset > tok->ctl.reduce_stop) {
                        --hist_offset;
#if TRACE_EVAL
                        printf("History idx = -%d\n", hist_offset);
#endif
                        tok -= tok->ctl.branch_offset;
                        goto repeat;
                    }
                    else {
                        hist_offset = 0;
#if TRACE_EVAL
                        printf("History loop done.\n");
#endif
                    }
                    break;
                case RT_INSTANCE: {
                    /* increment instance idx */
                    int i;
                    if (x) {
                        for (i = inst_idx + 1; i < mpr_value_get_num_inst(x); i++) {
                            if (mpr_value_get_num_samps(x, i) >= expr->max_src_mlen)
                                break;
                        }
                    }
                    if (x && i < mpr_value_get_num_inst(x)) {
#if TRACE_EVAL
                        printf("Instance idx = %d\n", i);
#endif
                        inst_idx = i;
                        tok -= tok->ctl.branch_offset;
                        goto repeat;
                    }
                    else {
#if TRACE_EVAL
                        printf("Instance loop done; restoring instance idx from offset %d: ",
                               tok->ctl.cache_offset * -1);
                        evalue_print(vals + sp - tok->ctl.cache_offset * vlen,
                                     times[dp - tok->ctl.cache_offset], MPR_INT32, 1,
                                     dp - tok->ctl.cache_offset);
#endif
                        inst_idx = vals[sp - tok->ctl.cache_offset * vlen].i;
                        if (x && inst_idx >= mpr_value_get_num_inst(x)) {
#if TRACE_EVAL
                            printf("Instance index %d/%d is out of bounds\n",
                                   inst_idx, mpr_value_get_num_inst(x));
#endif
                            goto error;
                        }
                        if (tok->ctl.cache_offset > 0) {
                            int dp_temp = dp - tok->ctl.cache_offset;
                            for (dp_temp = dp - tok->ctl.cache_offset; dp_temp < dp; dp_temp++) {
                                int sp_temp = dp_temp * vlen;
                                evalue_cpy(vals + sp_temp, vals + sp_temp + vlen, vlen);
                                lens[dp_temp] = lens[dp_temp + 1];
                                types[dp_temp] = types[dp_temp + 1];
                            }
                            INCR_STACK_PTR(-1);
                        }
                        --reducing_inst;
                    }
                    break;
                }
                case RT_SIGNAL:
                    ++sig_offset;
                    if (sig_offset < expr->num_src) {
#if TRACE_EVAL
                        printf("Signal idx = %d\n", sig_offset);
#endif
                        tok -= tok->ctl.branch_offset;
                        goto repeat;
                    }
                    else {
                        sig_offset = 0;
#if TRACE_EVAL
                        printf("Signal loop done.\n");
#endif
                    }
                    break;
                case RT_VECTOR:
                    BAIL_UNLESS(v_in);
                    ++vec_offset;
                    if (USE_VAR_LEN & tok->ctl.flags) {
                        if (vec_offset < mpr_value_get_vlen(v_in[sig_offset])) {
#if TRACE_EVAL
                            printf("Vector idx = %d of %d\n", vec_offset,
                                   mpr_value_get_vlen(v_in[sig_offset]));
#endif
                            tok -= tok->ctl.branch_offset;
                            goto repeat;
                        }
                        else {
                            vec_offset = 0;
#if TRACE_EVAL
                            printf("Vector loop done.\n");
#endif
                        }
                        break;
                    }
                    if (vec_offset < tok->ctl.reduce_stop) {
#if TRACE_EVAL
                        printf("Vector idx = %d of %d\n", vec_offset, tok->ctl.reduce_stop);
#endif
                        tok -= tok->ctl.branch_offset;
                        goto repeat;
                    }
                    else {
                        vec_offset = 0;
#if TRACE_EVAL
                        printf("Vector loop done.\n");
#endif
                    }
                    break;
                default:
#if TRACE_EVAL
                    printf("Illegal reduce type.\n");
#endif
                    goto error;
            }
            break;
        case TOK_COPY_FROM: {
            int dp_from = dp - tok->ctl.cache_offset;
            int sp_from = dp_from * vlen;
            assert(dp_from >= 0 && dp_from < buff->size);
            INCR_STACK_PTR(1);
            SET_TYPE(tok->gen.datatype);
            SET_LEN(tok->gen.vec_len);
            if (lens[dp] < lens[dp_from])
                evalue_cpy(&vals[sp], &vals[sp_from + vec_offset], tok->gen.vec_len);
            else
                evalue_cpy(&vals[sp], &vals[sp_from], tok->gen.vec_len);
            mpr_time_set(&times[dp], times[dp_from]);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_MOVE: {
            int dp_from = dp;
            int sp_from = sp;
            INCR_STACK_PTR(-tok->ctl.cache_offset);
            evalue_cpy(&vals[sp], &vals[sp_from], vlen);
            SET_TYPE(types[dp_from]);
            SET_LEN(lens[dp_from]);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_VECTORIZE: {
            uint8_t i, arity = tok->fn.arity;
            int j;
            /* don't need to copy vector elements from first token */
            INCR_STACK_PTR(1 - arity);
            for (i = 1, j = lens[dp]; i < arity; i++) {
                evalue_cpy(&vals[sp + j], &vals[sp + i * vlen], lens[dp + i]);
                j += lens[dp + i];

                /* use most recent timestamp within operator arity */
                if (0 > mpr_time_cmp(times[dp], times[dp + i])) {
                    mpr_time_set(&times[dp], times[dp + i]);
                }
            }
            SET_TYPE(tok->gen.datatype);
            SET_LEN(j);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
            break;
        }
        case TOK_ASSIGN: {
            mpr_value v;
            /* currently only history and vector indices are supported for assignment */
            int idxp, hidx = tok->gen.flags & VAR_HIST_IDX, vidx = tok->gen.flags & VAR_VEC_IDX;
            int num_flags = NUM_VAR_IDXS(tok->gen.flags);
            if (num_flags) {
                INCR_STACK_PTR(-num_flags);
            }
            idxp = dp + 1;

            if (VAR_Y == tok->var.idx) {
                if (!alive) {
#if TRACE_EVAL
                    printf("<skipped> (alive=0)\n");
#endif
                    goto assign_done;
                }
                status |= muted ? EXPR_MUTED_UPDATE : EXPR_UPDATE;
                BAIL_UNLESS(v_out);
                v = v_out;
            }
            else if (tok->var.idx >= 0 && tok->var.idx < expr->num_vars) {
                uint8_t flags = expr->vars[tok->var.idx].flags;
                if (flags & VAR_SET_EXTERN) {
#if TRACE_EVAL
                    printf("<skipped> (set externally)\n");
#endif
                    goto assign_done;
                }
                BAIL_UNLESS(v_vars);
                v = v_vars[tok->var.idx];
            }
            else {
                VAR_IDX_ERROR(tok->var.idx);
            }

            if (vidx) {
                switch (types[idxp]) {
                    case MPR_INT32: vidx = vals[sp + vlen].i;       break;
                    case MPR_FLT:   vidx = (int)vals[sp + vlen].f;  break;
                    case MPR_DBL:   vidx = (int)vals[sp + vlen].d;  break;
                    default: { TYPE_ERROR(types[idxp]); }
                }
                ++idxp;
            }
            else
                vidx = tok->var.vec_idx;
            while (vidx < 0)
                vidx += mpr_value_get_vlen(v);
            vidx = vidx % (int)mpr_value_get_vlen(v);
            if (hidx) {
                if (MPR_INT32 != types[idxp]) {
                    TYPE_ERROR(types[idxp]);
                }
                hidx = vals[idxp * vlen].i;
                if (hidx > 0 || hidx < -mpr_value_get_mlen(v_out))
                    goto error;
                /* TODO: enable full history assignment with user variables */
                if (VAR_Y != tok->var.idx)
                    hidx = 0;
                ++idxp;
            }
#if TRACE_EVAL
            if (VAR_Y == tok->var.idx)
                printf("\n\t\tvar[y]");
            else if (expr->vars && expr->vars[tok->var.idx].name)
                printf("\n\t\tvar[%d:%s]", tok->var.idx, expr->vars[tok->var.idx].name);
            else
                printf("\n\t\tvar[%d]", tok->var.idx);
            printf("{%s%d}", tok->gen.flags & VAR_HIST_IDX ? "N=" : "", hidx);
            printf("[%s%d]", tok->gen.flags & VAR_VEC_IDX ? "N=" : "", vidx);
            printf(" (%c%u)\t", types[dp], tok->gen.vec_len);
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif

            /* Copy time from stack (VAR_Y time already set) */
            /* TODO: isn't it enough to set some of output mpr_value sample? */
            if (time && (0 == mpr_time_cmp(times[dp], MPR_TIME_0)))
                mpr_value_set_time(v, inst_idx, hidx, *time);
            else
                mpr_value_set_time(v, inst_idx, hidx, times[dp]);

            switch (mpr_value_get_type(v)) {
#define TYPED_CASE(MTYPE, TYPE, T)                                                              \
                case MTYPE: {                                                                   \
                    int i, j;                                                                   \
                    TYPE *a = (TYPE*)mpr_value_get_value(v, inst_idx, hidx);                    \
                    for (i = vidx, j = tok->var.offset; i < tok->gen.vec_len + vidx; i++, j++) {\
                        if (j >= lens[dp]) j = 0;                                               \
                        a[i] = vals[sp + j].T;                                                  \
                    }                                                                           \
                    break;                                                                      \
                }
                TYPED_CASE(MPR_INT32, int, i);
                TYPED_CASE(MPR_FLT, float, f);
                TYPED_CASE(MPR_DBL, double, d);
#undef TYPED_CASE
                default: {
                    TYPE_ERROR(mpr_value_get_type(v));
                }
            }

#if TRACE_EVAL
#if DEBUG
            mpr_value_print_inst_hist(v, inst_idx % mpr_value_get_num_inst(v));
#endif /* DEBUG */
            printf("\n");
#endif /* TRACE_EVAL */

            if (tok->var.idx == expr->inst_ctl) {
                if (alive && vals[sp].i == 0) {
                    if (status & EXPR_UPDATE)
                        status |= EXPR_RELEASE_AFTER_UPDATE;
                    else
                        status |= EXPR_RELEASE_BEFORE_UPDATE;
                }
                alive = vals[sp].i != 0;
            }
            else if (tok->var.idx == expr->mute_ctl) {
                muted = vals[sp].i != 0;
            }
            else if (VAR_Y >= tok->var.idx && !hidx) {
                /* inform value struct that it has value */
                mpr_value_set_elements_known(v, inst_idx, vidx, tok->gen.vec_len);
            }

        assign_done:
            if (tok->gen.flags & CLEAR_STACK)
                dp = -1;
            else if (dp && !(tok->toktype & ASSIGN_KEEP_ARG))
                --dp;
            sp = dp * vlen;
            break;
        }
        case TOK_ASSIGN_TT: {
            mpr_value v = 0;
            int vidx = 0, hidx = tok->gen.flags & VAR_HIST_IDX;
            mpr_time t;

            if (VAR_Y == tok->var.idx) {
#if TRACE_EVAL
                printf("\n\t\ttt[y]");
#endif
                BAIL_UNLESS((tok->gen.flags & VAR_HIST_IDX));
                v = v_out;
            }
            else if (VAR_NEXT == tok->var.idx) {
#if TRACE_EVAL
                printf("\n\t\ttt[next]");
#endif
                v = v_next;
            }
            else if (tok->var.idx >= 0 && tok->var.idx < expr->num_vars) {
#if TRACE_EVAL
                if (expr->vars && expr->vars[tok->var.idx].name)
                    printf("\n\t\ttt[%d:%s]", tok->var.idx, expr->vars[tok->var.idx].name);
                else
                    printf("\n\t\ttt[%d]", tok->var.idx);
#endif
                BAIL_UNLESS(v_vars);
                v = v_vars[tok->var.idx];
            }
            else {
                VAR_IDX_ERROR(tok->var.idx);
            }

            if (hidx) {
                assert(types[dp] == MPR_INT32 && types[dp - 1] == MPR_DBL);
                hidx = vals[sp].i;
                INCR_STACK_PTR(-1);
#if TRACE_EVAL
                printf("{N=%d}", hidx);
#endif
            }

            BAIL_UNLESS(v);

            if (VAR_NEXT == tok->var.idx && lens[dp] > 1) {
                /* use the minimum */
                int i;
                for (i = 1; i < lens[dp]; i++) {
                    if (vals[sp + i].d < vals[sp + i - 1].d)
                        vidx = i;
                }
            }

#if TRACE_EVAL
            printf("\t\t");
            evalue_print(vals + sp + vidx, times[dp], MPR_DBL, 1, dp);
            printf("\n");
#endif

            mpr_time_set_dbl(&t, vals[sp + vidx].d);
            mpr_value_set_time(v, inst_idx, hidx, t);

            if (tok->gen.flags & CLEAR_STACK)
                dp = -1;
            else {
                INCR_STACK_PTR(-1);
            }
            break;
        }
        default:
#if TRACE_EVAL
    trace("Unexpected token in expression.");
#endif
            goto error;
        }
        if (tok->gen.casttype) {
            assert(dp >= 0);
#if TRACE_EVAL
            printf("     cast\t%c->%c\t\t\t", types[dp], tok->gen.casttype);
#endif
            /* need to cast to a different type */
            switch (types[dp]) {
#define TYPED_CASE(MTYPE0, T0, MTYPE1, TYPE1, T1, MTYPE2, TYPE2, T2)\
                case MTYPE0:                                        \
                    switch (tok->gen.casttype) {                    \
                        case MTYPE1: {                              \
                            int i;                                  \
                            for (i = sp; i < sp + lens[dp]; i++)    \
                                vals[i].T1 = (TYPE1)vals[i].T0;     \
                            break;                                  \
                        }                                           \
                        case MTYPE2: {                              \
                            int i;                                  \
                            for (i = sp; i < sp + lens[dp]; i++)    \
                                vals[i].T2 = (TYPE2)vals[i].T0;     \
                            break;                                  \
                        }                                           \
                        default:                                    \
                            break;                                  \
                    }                                               \
                    break;
                TYPED_CASE(MPR_INT32, i, MPR_FLT, float, f, MPR_DBL, double, d)
                TYPED_CASE(MPR_FLT, f, MPR_INT32, int, i, MPR_DBL, double, d)
                TYPED_CASE(MPR_DBL, d, MPR_INT32, int, i, MPR_FLT, float, f)
#undef TYPED_CASE
            }
            SET_TYPE(tok->gen.casttype);
#if TRACE_EVAL
            evalue_print(vals + sp, times[dp], types[dp], lens[dp], dp);
#endif
        }
        ++tok;
    }

    BAIL_UNLESS(v_out);

    if (!time) {
        /* Internal evaluation during parsing doesn't contain assignment token,
         * so we need to copy to output here. */
        void *v = mpr_value_get_value(v_out, inst_idx, 0);
        switch (mpr_value_get_type(v_out)) {
#define TYPED_CASE(MTYPE, TYPE, T)                                          \
            case MTYPE: {                                                   \
                int i, j;                                                   \
                for (i = 0, j = sp; i < mpr_value_get_vlen(v_out); i++, j++)\
                    ((TYPE*)v)[i] = vals[j].T;                              \
                break;                                                      \
            }
            TYPED_CASE(MPR_INT32, int, i)
            TYPED_CASE(MPR_FLT, float, f)
            TYPED_CASE(MPR_DBL, double, d)
#undef TYPED_CASE
            default: {
                TYPE_ERROR(mpr_value_get_type(v_out));
            }
        }
    }
    else if (!(status & (EXPR_UPDATE | EXPR_MUTED_UPDATE))) {
        /* Undo position increment if nothing was updated. */
        mpr_value_decr_idx(v_out, inst_idx);
    }

    return status;

  bail:
    if (tok < init) {
        status &= ~EXPR_EVAL_DONE;
    }
#if TRACE_EVAL
            printf("     bailing with status %d\n", status);
#endif
    return status;

  skip_assignment_with_error:
    if (0 == stk->num_subexpr) {
        /* this evaluation run is a precomputation during parsing and should fail */
#if TRACE_EVAL
    printf("     precomputation failed\n");
#endif
        goto error;
    }
    /* else continue... */
  skip_assignment:
    /* skip to after this assignment */
#if TRACE_EVAL
    printf("     skipping assignment\n");
#endif
    while (tok < end && !((++tok)->toktype & TOK_ASSIGN)) {}
    while (tok < end && (tok)->toktype & TOK_ASSIGN) {
        if (tok->gen.flags & CLEAR_STACK) {
            dp = -1;
            sp = dp * vlen;
        }
        ++tok;
    }
    if (tok >= end)
        return status;
    else
        goto repeat;

  error:
    return 0;
}

#endif /* __MPR_EXPR_EVALUATOR_H__ */
