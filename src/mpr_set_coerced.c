#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <mapper/mapper.h>
#include "mpr_type.h"

static int get_bool_from_str(const char *str)
{
    int tempb = -1;
    if (str && *str) {
        if (isdigit(str[0]))
            tempb = atoi(str) != 0;
        else {
            if (str[0] == 'T' || str[0] == 't') {
                if (0 == str[1] || !strcmp(str+1, "rue") || !strcmp(str+1, "RUE"))
                    tempb = 1;
            }
            else if (str[0] == 'F' || str[0] == 'f') {
                if (0 == str[1] || !strcmp(str+1, "alse") || !strcmp(str+1, "ALSE"))
                    tempb = 0;
            }
        }
    }
    return tempb;
}

/* Helper for setting property value from different data types */
int mpr_set_coerced(int src_len, mpr_type src_type, const void *src_val,
                    int dst_len, mpr_type dst_type, void *dst_val)
{
    int i, j, min_len = src_len < dst_len ? src_len : dst_len, modified = 0;

    if (src_type == dst_type) {
        int size = mpr_type_get_size(src_type);
        do {
            if (memcmp(dst_val, src_val, size * min_len)) {
                memcpy(dst_val, src_val, size * min_len);
                modified = 1;
            }
            dst_len -= min_len;
            dst_val = (void*)((char*)dst_val + size * min_len);
            if (dst_len < min_len)
                min_len = dst_len;
        } while (dst_len > 0);
        return !modified;
    }

    switch (dst_type) {
        case MPR_FLT:{
            float *dstf = (float*)dst_val, tempf;
            switch (src_type) {
                case MPR_BOOL:
                case MPR_INT32: {
                    int *srci = (int*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempf = (float)srci[j];
                        if (tempf != dstf[i]) {
                            modified = 1;
                            dstf[i] = tempf;
                        }
                    }
                    break;
                }
                case MPR_DBL: {
                    double *srcd = (double*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempf = (float)srcd[j];
                        if (tempf != dstf[i]) {
                            dstf[i] = tempf;
                            modified = 1;
                        }
                    }
                    break;
                }
                default:
                    return -1;
            }
            break;
        }
        case MPR_INT32: {
            int *dsti = (int*)dst_val, tempi;
            switch (src_type) {
                case MPR_FLT: {
                    float *srcf = (float*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempi = (int)srcf[j];
                        if (tempi != dsti[i]) {
                            dsti[i] = tempi;
                            modified = 1;
                        }
                    }
                    break;
                }
                case MPR_DBL: {
                    double *srcd = (double*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempi = (int)srcd[j];
                        if (tempi != dsti[i]) {
                            dsti[i] = tempi;
                            modified = 1;
                        }
                    }
                    break;
                }
                default:
                    return -1;
            }
            break;
        }
        case MPR_DBL: {
            double *dstd = (double*)dst_val, tempd;
            switch (src_type) {
                case MPR_INT32: {
                    int *srci = (int*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempd = (float)srci[j];
                        if (tempd != dstd[i]) {
                            dstd[i] = tempd;
                            modified = 1;
                        }
                    }
                    break;
                }
                case MPR_FLT: {
                    float *srcf = (float*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempd = (double)srcf[j];
                        if (tempd != dstd[i]) {
                            dstd[i] = tempd;
                            modified = 1;
                        }
                    }
                    break;
                }
                default:
                    return -1;
            }
            break;
        }
        case MPR_BOOL: {
            int *dstb = (int*)dst_val, tempb;
            switch (src_type) {
                case MPR_INT32: {
                    int *srci = (int*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempb = srci[j] != 0;
                        if (tempb != dstb[i]) {
                            dstb[i] = tempb;
                            modified = 1;
                        }
                    }
                    break;
                }
                case MPR_FLT: {
                    float *srcf = (float*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempb = (int)srcf[j] != 0;
                        if (tempb != dstb[i]) {
                            dstb[i] = tempb;
                            modified = 1;
                        }
                    }
                    break;
                }
                case MPR_DBL: {
                    double *srcd = (double*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        tempb = (int)srcd[j] != 0;
                        if (tempb != dstb[i]) {
                            dstb[i] = tempb;
                            modified = 1;
                        }
                    }
                    break;
                }
                case MPR_STR: {
                    if (src_len == 1) {
                        const char *srcs = (const char*)src_val;
                        tempb = get_bool_from_str(srcs);
                        if (tempb != -1) {
                            for (i = 0; i < dst_len; i++) {
                                if (tempb != dstb[i]) {
                                    dstb[i] = tempb;
                                    modified = 1;
                                }
                            }
                        }
                    }
                    else {
                        const char **srcs = (const char**)src_val;
                        for (i = 0, j = 0; i < dst_len; i++, j++) {
                            if (j >= src_len)
                                j = 0;
                            tempb = get_bool_from_str(srcs[j]);
                            if (tempb!= -1 && tempb != dstb[i]) {
                                dstb[i] = tempb;
                                modified = 1;
                            }
                        }
                    }
                    break;
                }
                default:
                    return -1;
            }
            break;
        }
        case MPR_TIME: {
            mpr_time *dstt = (mpr_time*)dst_val, tempt = {0, 0};
            switch (src_type) {
                case MPR_INT32: {
                    int *srci = (int*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        if (srci[j] < 0)
                            continue;
                        /* only set seconds */
                        tempt.sec = srci[j];
                        if (mpr_time_cmp(tempt, dstt[i])) {
                            modified = 1;
                            mpr_time_set(&dstt[i], tempt);
                        }
                    }
                    break;
                }
                case MPR_INT64: {
                    int64_t *srci = (int64_t*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        if (srci[j] < 0)
                            continue;
                        /* only set seconds */
                        tempt.sec = srci[j];
                        if (mpr_time_cmp(tempt, dstt[i])) {
                            modified = 1;
                            mpr_time_set(&dstt[i], tempt);
                        }
                    }
                    break;
                }
                case MPR_FLT: {
                    float *srcf = (float*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        mpr_time_set_dbl(&tempt, srcf[j]);
                        if (mpr_time_cmp(tempt, dstt[i])) {
                            modified = 1;
                            mpr_time_set(&dstt[i], tempt);
                        }
                    }
                    break;
                }
                case MPR_DBL: {
                    double *srcd = (double*)src_val;
                    for (i = 0, j = 0; i < dst_len; i++, j++) {
                        if (j >= src_len)
                            j = 0;
                        mpr_time_set_dbl(&tempt, srcd[j]);
                        if (mpr_time_cmp(tempt, dstt[i])) {
                            modified = 1;
                            mpr_time_set(&dstt[i], tempt);
                        }
                    }
                    break;
                }
            }
            break;
        }
        default:
            return -1;
    }
    return !modified;
}
