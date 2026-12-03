#include "Demo/RadianceCascades/RC.h"
#include "Texture.h"
#include "Texture2D.h"

namespace RC {
    void Scene::Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo) {
        //创建资源
        //Scene
        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA16_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;

        }

        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA16_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;


        }
    }

    void Scene::AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder) {

    }

    void Scene::Destroy() {
        for (auto& scene : m_scene) {
            scene.Reset();
        }
        for (auto& alta : m_altas) {
            alta.Reset();
        }
    }
}
