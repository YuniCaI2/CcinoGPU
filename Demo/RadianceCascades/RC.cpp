#include "Demo/RadianceCascades/RC.h"
#include "RenderGraph.h"
#include "ShaderStruct/ShaderCommon.h"
#include "Texture.h"
#include "Texture2D.h"
#include "Utils/CcinoType.h"
#include "Viewer.h"
#include <cstdint>

namespace RC {
    void Scene::Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo) {
        m_l0 = 2;
        m_l0 = fmax(m_l0, 8 / 3.1415926);
        //创建资源
        //Scene
        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA16_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;

            //创建一个RGB
            for (auto& s : m_scenes) {
                s = context.CreateTexture2D(createArgs);
                //这里需要Copy下值
                auto staging = context.CreateBuffer({
                    .size = 4,
                    .usage = Ccino::BufferUsage::Storage,
                    .hostAccess = Ccino::RHI::HostAccess::Write,
                });

                auto& rhi = context.GetRHIContext();
                VkClearColorValue clearValue;
                clearValue.float32[0] = 0.3f;
                clearValue.float32[1] = 0.3f;
                clearValue.float32[2] = 0.3f;
                clearValue.float32[3] = 1.0f;
                rhi.ClearTextureToColor(s->GetRHI(), clearValue);
            }

        }

        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA16_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;

            for (auto& a : m_altas) {
                a = context.CreateTexture2D(createArgs);
            }
        }
    }

    void Scene::AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const BrushInfo& brushInfo, const uint64_t& frameCount) {
        //处理RG资源

        Ccino::Texture2D::CreateArgs renderTargetCreateInfo = {};
        renderTargetCreateInfo.format = Ccino::TextureFormat::RGBA16_Float;
        renderTargetCreateInfo.width = m_width;
        renderTargetCreateInfo.height = m_height;
        renderTargetCreateInfo.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled | Ccino::TextureUsage::ColorAttachment;
        auto renderTargetRID = rgBuilder.CreateTransientTexture2D(renderTargetCreateInfo);
        auto sceneRID = rgBuilder.CreateExternalTexture2D(m_scenes[frameCount % 2]);
        auto atlasRID = rgBuilder.CreateExternalTexture2D(m_altas[frameCount % 2]);

        //编排RG Pass
        //后续使用JFA加速
        // rgBuilder.AddPass<"GenerateSDFPass">([](Ccino::RGBuilder& builder, RID pass){
        //
        // });

        //使用最简单的RayMarching算法实现
        for (int cascadesLevel = 0; cascadesLevel < cascadesNum; cascadesLevel++) {
            rgBuilder.AddPass<"RayMarchingPass">([&](Ccino::RGBuilder& builder, RID pass){
                Ccino::WorkGroupSize workGroupSize{};
                workGroupSize.x = (m_width + 7) / 8;
                workGroupSize.y = (m_height + 7) / 8;
                workGroupSize.z = 1;
                uint32_t width = m_width;
                uint32_t height = m_height;
                float l0 = m_l0;
                auto sceneView = rgBuilder.LoadStoreUAV<Ccino::ViewType::Float>(sceneRID, pass);
                builder.AddCS<{8, 8, 1}>([=](){
                    float PI = 3.1415926;
                    float STRIDE = 0.01;
                    if (width < Ccino::ComputeGlobalID.x - 1 || height < Ccino::ComputeGlobalID.y) return;
                    auto cascadesLen = (int)Ccino::Pow(2, cascadesLevel+ 1);
                    auto pixelPos = Ccino::IVec2(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y) / cascadesLen;
                    auto pixelOffset = Ccino::IVec2(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y) % cascadesLen;
                    //朝右是正，也就是X
                    auto angle = 2 * PI * (pixelOffset.x * cascadesLen + pixelOffset.y) / (cascadesLen * cascadesLen);
                    auto dir = Ccino::Vec2(Ccino::Cos(angle), Ccino::Sin(angle));
                    Ccino::Vec2 origin = Ccino::Vec2(pixelPos.x * cascadesLen * 1.0f / width, pixelPos.y * cascadesLen * 1.0f / height);

                    //cast
                    float start = cascadesLevel == 0 ? 0.0 : l0 * Ccino::Pow(2, cascadesLevel - 1);
                    origin.x  += start * dir.x / width;
                    origin.y  += start * dir.y / height;
                    float end = Ccino::Pow(2, cascadesLevel) * l0;

                    int step = 0;
                    while (step * STRIDE + start < end) {
                        Ccino::Vec2 point = Ccino::Vec2(origin.x + (step * STRIDE) * dir.x, origin.y + (step * STRIDE) * dir.y);
                        auto color = sceneView.Load(Ccino::IVec2(point.x * width, point.y * height));

                        //墙 / 普通表面 / 光源
                        if (color == Ccino::Vec4(0,0,0,1)) {

                        } else if (color == Ccino::Vec4(0.3, 0.3, 0.3 ,1.0)) {

                        } else {

                        }
                    }
                }, workGroupSize);
            });

            rgBuilder.AddPass<"BlendingPass">([](Ccino::RGBuilder& builder, RID pass){

            });
        }
    }

    void Scene::Destroy() {
        for (auto& scene : m_scenes) {
            scene.Reset();
        }
        for (auto& alta : m_altas) {
            alta.Reset();
        }
    }
}
