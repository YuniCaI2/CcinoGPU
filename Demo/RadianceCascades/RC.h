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

    //每帧得到的笔刷信息用来更新
    struct BrushInfo {
        glm::vec2 position{};
        glm::vec3 color {};
        float radius {};
        bool isValid = false;
    };

    class Scene {
    public:
        Scene() = default;
        void Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo);
        void AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const BrushInfo& brushInfo, const uint64_t& frameCount);
        void Destroy();
    private:
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_scenes;
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_altas;
        uint32_t m_width{};
        uint32_t m_height{};
        uint32_t cascadesNum = 6;
        float m_l0 = 0;
    };
}
