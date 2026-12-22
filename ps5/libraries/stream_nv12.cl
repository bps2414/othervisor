/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compute shader of the conversion. The build compiles it for the PS5 GPU (gfx1013) and keeps the
 * code and the registers in stream_nv12_code.h. Groups of 8x8 blocks of 4x2 pixels. */
#define GLOBAL global
#include "stream_nv12.h"

__attribute__((reqd_work_group_size(8, 8, 1)))
kernel void nv12(nv12_args args)
{
    uint x = (__builtin_amdgcn_workgroup_id_x() * 8 + __builtin_amdgcn_workitem_id_x()) * 4;
    uint y = (__builtin_amdgcn_workgroup_id_y() * 8 + __builtin_amdgcn_workitem_id_y()) * 2;
    if (x < args.width && y < args.height)
        nv12_block(&args, (global const uint *)args.columns, (global const uint *)args.rows,
                   (global const uchar *)args.source, (global uint *)args.luma,
                   (global uint *)args.chroma, x, y);
}
