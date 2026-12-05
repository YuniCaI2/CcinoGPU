#pragma once
#include "RG/Viewer.h"

namespace RC::Tracing {
    using Ccino::IVec2;
    using Ccino::Vec2;
    using Ccino::Vec3;
    using Ccino::Vec4;
    using ReadImage = Ccino::Viewer<TextureAccessFlagBits::StorageRead, Ccino::ViewType::Float>;

    inline bool InBounds(IVec2 cell, IVec2 size) {
        return cell.x >= 0 && cell.y >= 0 && cell.x < size.x && cell.y < size.y;
    }

    // 坐标以像素边缘为整数；若恰好在边界，选射线即将进入的格子。
    inline IVec2 RayCell(Vec2 p, Vec2 dir) {
        IVec2 cell(Ccino::Floor(p));
        if (dir.x < 0.0f && p.x == float(cell.x)) cell.x -= 1;
        if (dir.y < 0.0f && p.y == float(cell.y)) cell.y -= 1;
        return cell;
    }

    // 只追踪 [start, end)，返回 (预乘 radiance, 剩余透射率)。画布外为无光的真空。
    inline Vec4 TraceInterval(ReadImage distances, ReadImage materials, IVec2 size,
                              Vec2 origin, Vec2 dir, float start, float end) {
        Vec3 light(0.0f);
        float trans = 1.0f;
        float t = start;
        Vec2 p = origin + t * dir;
        IVec2 cell = RayCell(p, dir);
        Vec4 previous(0.0f);
        if (start > 0.0f) {
            // 区间若从半透明材质内部开始，不把上一段已穿过的入口再算一次。
            IVec2 before = RayCell(p, -dir);
            if (InBounds(before, size)) previous = materials.Load(before);
        }
        int sx = dir.x < 0.0f ? -1 : 1;
        int sy = dir.y < 0.0f ? -1 : 1;
        while (t < end && InBounds(cell, size)) {
            // SDF 采在格心，物质覆盖整个 texel。减去两个半对角线，避免大步跳过擦边的像素。
            float skip = distances.Load(cell).x - 1.415f;
            if (skip > 1.0f) {
                if (skip >= end - t) break;
                previous = Vec4(0.0f);
                t += skip;
                cell = RayCell(origin + t * dir, dir);
                continue;
            }

            Vec4 material = materials.Load(cell);
            if (material.w > 0.0f && (material != previous || material.w >= 1.0f)) {
                light += trans * Vec3(material); // UpdateSDF 已预乘；黑色笔刷只遮光
                trans *= 1.0f - material.w;
                if (trans == 0.0f) break;
            }
            previous = material;

            // 表面附近和材质内部用网格 DDA，不会跳过半透明笔迹内的不透明像素。
            float tx = dir.x == 0.0f ? end : (float(cell.x + (sx > 0 ? 1 : 0)) - origin.x) / dir.x;
            float ty = dir.y == 0.0f ? end : (float(cell.y + (sy > 0 ? 1 : 0)) - origin.y) / dir.y;
            t = Ccino::Min(tx, ty);
            if (tx <= ty) cell.x += sx;
            if (ty <= tx) cell.y += sy;
        }
        return Vec4(light, trans);
    }

    // 同一扇区的四个方向等权平均，四个邻近探针按位置双线性插值。
    // atlas 中相邻 texel 不一定是相邻探针，不能直接对 atlas UV 做硬件线性采样。
    inline Vec4 GatherCone(ReadImage atlas, Vec2 uv, IVec2 grid, int tile, int firstDir) {
        Vec2 gridPos = uv * Vec2(grid) - 0.5f;
        IVec2 base(Ccino::Floor(gridPos));
        Vec2 f = Ccino::Fract(gridPos);
        Vec4 result(0.0f);
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                IVec2 probe = Ccino::Clamp(base + IVec2(x, y), IVec2(0), grid - 1);
                float weight = (x == 0 ? 1.0f - f.x : f.x) * (y == 0 ? 1.0f - f.y : f.y);
                for (int i = 0; i < 4; ++i) {
                    int k = firstDir + i;
                    result += (0.25f * weight) * atlas.Load(probe * tile + IVec2(k / tile, k % tile));
                }
            }
        }
        return result;
    }
}
