/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compute shader that writes the sampling tables, one entry per item (see stream_nv12.cl). */
#define GLOBAL global
#include "stream_lens.h"

__attribute__((reqd_work_group_size(8, 8, 1)))
kernel void lens(lens_args args)
{
    /* Through the pointer: "args.axis[n]" would copy it all to scratch memory, which the game's list has not. */
    constant const lens_args *job = (constant const lens_args *)__builtin_amdgcn_kernarg_segment_ptr();
    uint i = __builtin_amdgcn_workgroup_id_x() * 8 + __builtin_amdgcn_workitem_id_x() +
             (__builtin_amdgcn_workgroup_id_y() * 8 + __builtin_amdgcn_workitem_id_y()) * job->line;
    for (uint n = 0; n < LENS_AXES && n < job->axes; n++) {
        lens_axis axis = job->axis[n];
        if (i < axis.count) {
            lens_entry(&axis, i);
            return;
        }
        i -= axis.count;
    }
}
