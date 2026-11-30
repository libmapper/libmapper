
#ifndef __MPR_VALUE_H__
#define __MPR_VALUE_H__

#include <string.h>
#include "table.h"
#include "mpr_inline.h"
#include "mpr_type.h"
#include "bitflags.h"

#define MPR_MAX_VECTOR_LEN 128

/*! A structure that stores the current and historical values of a signal. The
 *  size of the history array is determined by the needs of mapping expressions.
 *  @ingroup signals */

typedef struct _mpr_value *mpr_value;

mpr_value mpr_value_new(unsigned int vlen, mpr_type type, unsigned int mlen, unsigned int num_inst);

/*! Reallocate the internal memory for a `mpr_value` structure based on datatype, vector length,
 *  number of historical samples to store, and number of instances.
 *  \param val      A previously-allocated `mpr_value`, or NULL for fresh allocation.
 *  \param vec_len  Vector length of the values to store
 *  \param type     Data type of the values to store
 *  \param mem_len  Number of historical values to store
 *  \param num_inst Number of value instances to store
 *  \param reset    Pass a non-zero argument to reset the internal memory to zero
 *  \return         The reallocated object. */
mpr_value mpr_value_realloc(mpr_value val, unsigned int vec_len, mpr_type type,
                            unsigned int mem_len, unsigned int num_inst, int reset);

void mpr_value_reset_inst(mpr_value v, unsigned int inst_idx, mpr_time t);

int mpr_value_remove_inst(mpr_value v, unsigned int inst_idx);

int mpr_value_get_latest_idx(mpr_value v);

void* mpr_value_get_value(mpr_value v, unsigned int inst_idx, int hist_idx);

int mpr_value_get_has_value(mpr_value v, unsigned int inst_idx);

mpr_time mpr_value_get_lowest_time(mpr_value v);

int mpr_value_set_next(mpr_value v, unsigned int inst_idx, const void *s, mpr_time t);

void mpr_value_cpy_next(mpr_value v, unsigned int inst_idx, mpr_time t);

/*! Set a single element of an instance value vector.
 *  \param v        The value to modify.
 *  \param inst_idx Index of the value instance to modify.
 *  \param el_idx   Index of the element to modify.
 *  \param new      Pointer to the new value. Should match the internal datatype.
 *  \return         1 if the value was modified, 0 otherwise. */
int mpr_value_set_element(mpr_value v, unsigned int inst_idx, int el_idx, void *new);

mpr_bitflags mpr_value_get_elements_known(mpr_value v, unsigned int inst_idx);

void mpr_value_set_elements_known(mpr_value v, unsigned int inst_idx, int start, int num);

int mpr_value_set_next_coerced(mpr_value v, unsigned int inst_idx, unsigned int len,
                               mpr_type type, const void *s, mpr_time t);

mpr_time mpr_value_get_time(mpr_value v, unsigned int inst_idx, int hist_idx);

int mpr_value_get_updated(mpr_value v, unsigned int inst_idx, mpr_time then);

void mpr_value_set_time(mpr_value v, unsigned int inst_idx, int hist_idx, mpr_time t);

mpr_time mpr_value_get_start(mpr_value v, unsigned int inst_idx);

void mpr_value_get_timing_stats(mpr_value v, float *period, float *jitter);

void mpr_value_incr_idx(mpr_value v, unsigned int inst_idx, mpr_time t);

void mpr_value_decr_idx(mpr_value v, unsigned int inst_idx);

unsigned int mpr_value_get_num_samps(mpr_value v, unsigned int inst_idx);

void mpr_value_free(mpr_value v);

unsigned int mpr_value_get_vlen(mpr_value v);
unsigned int mpr_value_get_mlen(mpr_value v);
unsigned int mpr_value_get_num_inst(mpr_value v);
unsigned int mpr_value_get_num_active_inst(mpr_value v);
mpr_type mpr_value_get_type(mpr_value v);

int mpr_value_cmp(mpr_value v, unsigned int inst_idx, int hist_idx, const void *ptr);

void mpr_value_add_to_msg(mpr_value val, unsigned int inst_idx, lo_message msg);

void mpr_value_link_to_tbl(mpr_value val, mpr_tbl tbl);

#ifdef DEBUG
void mpr_value_print(mpr_value v);
int mpr_value_print_inst(mpr_value v, unsigned int inst_idx);
int mpr_value_print_inst_hist(mpr_value v, unsigned int inst_idx);
#endif

#endif /* __MPR_VALUE_H__ */
