#pragma once
#include <array>
#include "CcinoContext.h"
#include "RenderGraph.h"
#include "Texture2D.h"
#include "Utils/RefCounted.hpp"

namespace RC {

    struct SceneCreateInfo {
        uint32_t width = 1024;
        uint32_t height = 1024;
    };

    class Scene {
    public:
        Scene() = default;
        void Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo);
        void AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder);
        void Destroy();
    private:

        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_scene;
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_altas;
    };
}
