#include "Demo/RadianceCascades/RC.h"
#include "Demo/RadianceCascades/Tracing.h"
#include "RenderGraph.h"
#include "ShaderStruct/ShaderCommon.h"
#include "Texture.h"
#include "Texture2D.h"
#include "Utils/CcinoType.h"
#include "Viewer.h"
#include <cstdint>
#include <limits>

namespace RC {
    void Scene::Init(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const SceneCreateInfo& createInfo) {
        m_width = createInfo.width;
        m_height = createInfo.height;
        m_l0 = 2;
        m_l0 = fmax(m_l0, 8 / 3.1415926);
        //创建资源
        //Scene
        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA16_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled | Ccino::TextureUsage::TransferDst;

            //创建一个RGB
            for (auto& s : m_scenes) {
                s = context.CreateTexture2D(createArgs);
                auto& rhi = context.GetRHIContext();
                VkClearColorValue clearValue;
                clearValue.float32[0] = 0.3f;
                clearValue.float32[1] = 0.3f;
                clearValue.float32[2] = 0.3f;
                clearValue.float32[3] = 1.0f;
                rhi.ClearTextureToColor(s->GetRHI(), clearValue);
            }

        }

        //Distance
        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::R32_Float;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled | Ccino::TextureUsage::TransferDst;

            for (auto& d : m_distances) {
                d = context.CreateTexture2D(createArgs);
                auto& rhi = context.GetRHIContext();
                VkClearColorValue clearValue{};
                clearValue.float32[0] = std::numeric_limits<float>::max(); // 空画布：没有最近的表面
                rhi.ClearTextureToColor(d->GetRHI(), clearValue);
            }

        }
        // 材质图：预乘 RGB，A 为遮挡率；未覆盖的 texel 为透明黑。
        {
            Ccino::Texture2D::CreateArgs createArgs = {};
            createArgs.format = Ccino::TextureFormat::RGBA8_UNorm;
            createArgs.width = createInfo.width;
            createArgs.height = createInfo.height;
            createArgs.usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled | Ccino::TextureUsage::TransferDst;

            for (auto& c : m_colors) {
                c = context.CreateTexture2D(createArgs);
                context.GetRHIContext().ClearTextureToColor(c->GetRHI(), VkClearColorValue{});
            }
        }
    }

    RID Scene::AddAllPass(Ccino::Context& context, Ccino::RGBuilder& rgBuilder, const BrushInfo& brushInfo, const uint64_t& frameCount) {
        const Ccino::IVec2 size(m_width, m_height);
        // 各探针完整占用 tile × tile 个方向 texel，即使画布尺寸不是 tile 的倍数。
        const int maxTile = 1 << cascadesNum;
        const Ccino::IVec2 atlasSize = ((size + maxTile - 1) / maxTile) * maxTile;
        Ccino::Texture2D::CreateArgs atlasArgs{
            .width = uint32_t(atlasSize.x), .height = uint32_t(atlasSize.y),
            .format = Ccino::TextureFormat::RGBA16_Float, .usage = Ccino::TextureUsage::Storage,
        };
        std::array atlasRIDs{rgBuilder.CreateTransientTexture2D(atlasArgs), rgBuilder.CreateTransientTexture2D(atlasArgs)};
        auto renderTargetRID = rgBuilder.CreateTransientTexture2D({
            .width = m_width, .height = m_height, .format = Ccino::TextureFormat::RGBA16_Float,
            .usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled | Ccino::TextureUsage::TransferSrc,
        });
        std::array sceneRIDs{rgBuilder.CreateExternalTexture2D(m_scenes[0]), rgBuilder.CreateExternalTexture2D(m_scenes[1])};
        std::array distanceRIDs{rgBuilder.CreateExternalTexture2D(m_distances[0]), rgBuilder.CreateExternalTexture2D(m_distances[1])};
        std::array colorRIDs{rgBuilder.CreateExternalTexture2D(m_colors[0]), rgBuilder.CreateExternalTexture2D(m_colors[1])};

        rgBuilder.AddPass<"UpdateSDF">([this, distanceRIDs, colorRIDs, &frameCount, &brushInfo](Ccino::RGBuilder& builder, RID& pass) mutable {
            const auto curr = frameCount % 2;
            const auto prev = 1 - curr;
            auto prevDistance = builder.Sample<Ccino::ViewType::Float>(distanceRIDs[prev], pass);
            auto prevColor = builder.Sample<Ccino::ViewType::Float>(colorRIDs[prev], pass);
            auto outDistance = builder.StoreUAV<Ccino::ViewType::Float>(distanceRIDs[curr], pass);
            auto outColor = builder.StoreUAV<Ccino::ViewType::Float>(colorRIDs[curr], pass);

            const uint32_t width = m_width;
            const uint32_t height = m_height;
            const Ccino::Vec2 center(brushInfo.position);
            const float radius = brushInfo.radius;
            const float opacity = Ccino::Clamp(brushInfo.color.w, 0.0f, 1.0f);
            const Ccino::Vec4 stamp(Ccino::Vec3(brushInfo.color) * opacity, opacity);
            const bool paint = brushInfo.isValid && radius > 0.0f && opacity > 0.0f;

            builder.AddCS<{8, 8, 1}>([=]() {
                if (Ccino::ComputeGlobalID.x >= width || Ccino::ComputeGlobalID.y >= height) return;
                Ccino::IVec2 pos(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y);
                // 在 texel 中心用 nearest 取上一帧；即使没有笔刷，也要把历史传给当前槽。
                Ccino::Vec2 uv = (Ccino::Vec2(pos) + 0.5f) / Ccino::Vec2(width, height);
                float sdf = prevDistance.Sample(uv, Ccino::SamplerType::NEAREST_CLAMP_TO_EDGE, 0.0f).x;
                Ccino::Vec4 material = prevColor.Sample(uv, Ccino::SamplerType::NEAREST_CLAMP_TO_EDGE, 0.0f);
                if (paint) {
                    float d = Ccino::Length(Ccino::Vec2(pos) - center) - radius;
                    sdf = Ccino::Min(sdf, d);
                    // 材质只在圆覆盖的像素内叠加，不受哪支笔刷的距离更小影响。
                    if (d <= 0.0f) {
                        material = stamp + material * (1.0f - stamp.w);
                    }
                }
                outDistance.Store(pos, Ccino::Vec4(sdf, 0.0f, 0.0f, 0.0f));
                outColor.Store(pos, material);
            }, Ccino::WorkGroupSize{(width + 7) / 8, (height + 7) / 8, 1});
        });

        // 每层只读已合并的远层，写入另一张 atlas。C0 的结果总在槽 0。
        for (int level = int(cascadesNum) - 1; level >= 0; --level) {
            const int tile = 2 << level;
            const Ccino::IVec2 grid = (size + tile - 1) / tile;
            const Ccino::IVec2 extent = grid * tile;
            const int farTile = tile * 2;
            const Ccino::IVec2 farGrid = (size + farTile - 1) / farTile;
            const bool hasFar = level + 1 < int(cascadesNum);
            const float end = m_l0 * float(1 << level);
            const float start = level == 0 ? 0.0f : end * 0.5f;
            rgBuilder.AddPass<"RayMarchingPass">([=, &frameCount](Ccino::RGBuilder& builder, RID& pass) mutable {
                const auto curr = frameCount % 2;
                auto distances = builder.LoadUAV<Ccino::ViewType::Float>(distanceRIDs[curr], pass);
                auto materials = builder.LoadUAV<Ccino::ViewType::Float>(colorRIDs[curr], pass);
                // 顶层不采样远层；复用有效的描述符，不给未写过的 atlas 建读依赖。
                auto farAtlas = hasFar ? builder.LoadUAV<Ccino::ViewType::Float>(atlasRIDs[(level + 1) % 2], pass) : materials;
                auto outAtlas = builder.StoreUAV<Ccino::ViewType::Float>(atlasRIDs[level % 2], pass);
                builder.AddCS<{8, 8, 1}>([=]() {
                    Ccino::IVec2 id(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y);
                    if (!Tracing::InBounds(id, extent)) return;
                    Ccino::IVec2 probe = id / tile;
                    Ccino::IVec2 offset = id % tile;
                    int k = offset.x * tile + offset.y;
                    float angle = 6.28318530718f * (float(k) + 0.5f) / float(tile * tile);
                    Ccino::Vec2 dir(Ccino::Cos(angle), Ccino::Sin(angle));
                    Ccino::Vec2 uv = (Ccino::Vec2(probe) + 0.5f) / Ccino::Vec2(grid);
                    Ccino::Vec2 origin = uv * Ccino::Vec2(size);
                    Ccino::Vec4 ray = Tracing::TraceInterval(distances, materials, size, origin, dir, start, end);
                    if (hasFar && ray.w > 0.0f && Tracing::InBounds(Tracing::RayCell(origin + end * dir, dir), size)) {
                        Ccino::Vec4 farRay = Tracing::GatherCone(farAtlas, uv, farGrid, farTile, 4 * k);
                        ray = Ccino::Vec4(Ccino::Vec3(ray) + ray.w * Ccino::Vec3(farRay), ray.w * farRay.w);
                    }
                    outAtlas.Store(id, ray);
                }, Ccino::WorkGroupSize{uint32_t(extent.x + 7) / 8, uint32_t(extent.y + 7) / 8, 1});
            });
        }

        const Ccino::IVec2 baseGrid = (size + 1) / 2;
        rgBuilder.AddPass<"BlendingPass">([=, &frameCount](Ccino::RGBuilder& builder, RID& pass) mutable {
            auto c0 = builder.LoadUAV<Ccino::ViewType::Float>(atlasRIDs[0], pass);
            auto scene = builder.LoadUAV<Ccino::ViewType::Float>(sceneRIDs[frameCount % 2], pass);
            auto target = builder.StoreUAV<Ccino::ViewType::Float>(renderTargetRID, pass);
            builder.AddCS<{8, 8, 1}>([=]() {
                Ccino::IVec2 pixel(Ccino::ComputeGlobalID.x, Ccino::ComputeGlobalID.y);
                if (!Tracing::InBounds(pixel, size)) return;
                Ccino::Vec2 uv = (Ccino::Vec2(pixel) + 0.5f) / Ccino::Vec2(size);
                Ccino::Vec3 light(Tracing::GatherCone(c0, uv, baseGrid, 2, 0));
                Ccino::Vec4 base = scene.Load(pixel);
                target.Store(pixel, Ccino::Vec4(Ccino::Vec3(base) + light, base.w));
            }, Ccino::WorkGroupSize{uint32_t(size.x + 7) / 8, uint32_t(size.y + 7) / 8, 1});
        });
        return renderTargetRID;
    }

    void Scene::Destroy() {
        for (auto& scene : m_scenes) {
            scene.Reset();
        }
        for (auto& d : m_distances) {
            d.Reset();
        }
        for (auto& c : m_colors) {
            c.Reset();
        }
    }
}
