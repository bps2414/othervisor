/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compute shader of the TV picture, in groups of 8x8 pixels (see stream_nv12.cl). */
#define GLOBAL global
#include "stream_tv.h"

__attribute__((reqd_work_group_size(8, 8, 1)))
kernel void tv(tv_args args)
{
    uint x = __builtin_amdgcn_workgroup_id_x() * 8 + __builtin_amdgcn_workitem_id_x();
    uint y = __builtin_amdgcn_workgroup_id_y() * 8 + __builtin_amdgcn_workitem_id_y();
    if (x < args.width && y < args.height)
        tv_pixel(&args, (global const uint *)args.columns, (global const uint *)args.rows,
                 (global const uchar *)args.source, (global uchar *)args.target, x, y);
}
