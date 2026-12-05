#pragma once
#include <array>
#include "CcinoContext.h"
#include "RenderGraph.h"
#include "Texture2D.h"
#include "Utils/CcinoType.h"
#include "Utils/RefCounted.hpp"

namespace RC {
    //\Delta p_0 为 pixel的间隔
    //\Delta \omega_0 为 pi / 4
    //\Detla \omega_min 也就时是最小光源，这里设置为1 px
    struct SceneCreateInfo {
        uint32_t width = 1024;
        uint32_t height = 1024;
    };

    //每帧得到的笔刷信息用来更新,其实这种笔刷就可以实现一个SDF场，我需要一个纹理来存储信息
    struct BrushInfo {
        Ccino::IVec2 position{};
        Ccino::Vec4 color {}; // 未预乘 RGB，w 为遮挡率（0 透明，1 不透明）
        float radius {};      // 像素单位
        bool isValid = false;
    };

    class Scene {
    public:
        Scene() = default;
        void Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo);
        // LoopRun 每帧重录：brushInfo 和逐帧递增的 frameCount 需在图运行期间保持有效。
        // 返回本帧的 scene + C0 合成图，可直接传给 LoopRun。
        RID AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const BrushInfo& brushInfo, const uint64_t& frameCount);
        void Destroy();
    private:
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_scenes;
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_distances; // 笔刷并集的有符号距离，圆内为负
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_colors;    // 实际覆盖材质：预乘 RGB + 累积遮挡率
        uint32_t m_width{};
        uint32_t m_height{};
        uint32_t cascadesNum = 6;
        float m_l0 = 0;
    };
}
