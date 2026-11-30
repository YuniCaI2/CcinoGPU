#pragma once
#include "RG/RenderGraph.h"

namespace Ccino::Pass {
    //需要在AddPass中执行
    inline constexpr auto FullSreenVS = [](Ccino::Vec2& uv) {
        Ccino::Vec2 pos(-1.0f, -1.0f);
        uv = Ccino::Vec2(0.0f, 0.0f);
        if (Ccino::VertexIndex == 1) {
            pos = Ccino::Vec2(3.0f, -1.0f);
            uv = Ccino::Vec2(2.0f, 0.0f);
        }
        if (Ccino::VertexIndex == 2) {
            pos = Ccino::Vec2(-1.0f, 3.0f);
            uv = Ccino::Vec2(0.0f, 2.0f);
        }
        Ccino::Position = Ccino::Vec4(pos, 0.0f, 1.0f);
    };

    inline constexpr Ccino::GraphicsSetting FullScreenSetting(
        Ccino::BlendMode blend = Ccino::BlendMode::None) {
        return Ccino::GraphicsSetting{.drawCounts = 3, .blendMode = blend};
    }
}
