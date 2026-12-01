#include "Demo/RayQueryDemo/DDGI.h"
#include "Demo/RayQueryDemo/Material.h"
#include "Demo/RayQueryDemo/PathTracing.h"
#include "Buffer.h"
#include "CcinoContext.h"
#include "Demo/Common/Camera.h"
#include "RHI/Context.h"
#include "RenderGraph.h"
#include "Texture2D.h"

#include <algorithm>
#include <cstring>
#include <glm/gtc/matrix_inverse.hpp>
#include <iostream>
#include <unordered_map>

namespace {
    void ReadVec3FromBytes(const std::vector<uint8_t>& bytes, size_t offset, Ccino::Vec3& out) {
        if (offset + sizeof(float) * 3u <= bytes.size()) {
            std::memcpy(&out.x, bytes.data() + offset, sizeof(float) * 3u);
        }
    }

    void ReadVec2FromBytes(const std::vector<uint8_t>& bytes, size_t offset, float& outX, float& outY) {
        if (offset + sizeof(float) * 2u <= bytes.size()) {
            float tmp[2]{};
            std::memcpy(tmp, bytes.data() + offset, sizeof(float) * 2u);
            outX = tmp[0];
            outY = tmp[1];
        }
    }
}

namespace DDGI {
    DDGIContext::DDGIContext(Ccino::Context& context, const DDGIContextCreateInfo& createInfo) {
        m_sampleCount = createInfo.sampleCount;
        m_volumeSize = createInfo.volumeSize;
        m_stride = createInfo.stride;
        m_radius = createInfo.radius;
        m_sceneTexRIDs.fill(RID::Invalid());

        // 构建场景 GPU 数据 (Models 展平几何与材质 + TLAS + Lights)
        BuildSceneGPUResources(context, createInfo.scene);

        // CreateAtlas
        Ccino::Buffer::CreateArgs altasCreateInfo;
        altasCreateInfo.hostAccess = Ccino::RHI::HostAccess::None;
        altasCreateInfo.size = static_cast<uint32_t>(
            createInfo.volumeSize.r * createInfo.volumeSize.g * createInfo.volumeSize.b *
            createInfo.sampleCount * sizeof(ProbeRadiance));
        altasCreateInfo.usage = Ccino::BufferUsage::Storage;
        for (auto& buffer : m_atlas) {
            buffer = context.CreateBuffer(altasCreateInfo);
        }

        // Create OctMap
        Ccino::Texture2D::CreateArgs octMapCreateInfo {};
        octMapCreateInfo.format = Ccino::TextureFormat::RGBA16_Float;
        octMapCreateInfo.mipLevels = 1;
        octMapCreateInfo.usage = Ccino::TextureUsage::Sampled | Ccino::TextureUsage::Storage;
        octMapCreateInfo.width = static_cast<uint32_t>(m_octSize * m_volumeSize.x * m_volumeSize.y);
        octMapCreateInfo.height = static_cast<uint32_t>(m_octSize * m_volumeSize.z);

        m_octMap = context.CreateTexture2D(octMapCreateInfo);

        // Create GBuffer
        const uint32_t gbWidth = std::max(createInfo.gbufferWidth, 1u);
        const uint32_t gbHeight = std::max(createInfo.gbufferHeight, 1u);
        CreateGBufferTextures(context, gbWidth, gbHeight);
    }

    void DDGIContext::BuildSceneGPUResources(Ccino::Context& context, const Scene& scene) {
        m_tlas = scene.tlas;

        std::vector<SceneVertex> allVertices;
        std::vector<IndexElem> allIndices;
        std::vector<MeshInstanceGPU> allMeshes;
        std::vector<Ccino::TLAS::InstanceInfo> tlasInstances;

        std::unordered_map<const Ccino::Texture2D*, int32_t> textureToSlot;
        uint32_t usedTexSlots = 0u;

        auto registerTexture = [&](const Ccino::Ref<Ccino::Texture2D>& tex) -> int32_t {
            if (!tex) {
                return -1;
            }
            const Ccino::Texture2D* ptr = tex.Get();
            if (auto it = textureToSlot.find(ptr); it != textureToSlot.end()) {
                return it->second;
            }
            if (usedTexSlots >= kMaxSceneTextures) {
                std::cerr << "DDGIContext: scene texture count exceeds kMaxSceneTextures (" << kMaxSceneTextures << ")\n";
                return -1;
            }
            const int32_t slot = static_cast<int32_t>(usedTexSlots++);
            m_sceneTextures[static_cast<size_t>(slot)] = tex;
            textureToSlot.emplace(ptr, slot);
            return slot;
        };

        // 缓存每个 Buffer 的回读数据, 避免同一 Model 内多个 Mesh 重复回读同一个 VertexBuffer
        std::unordered_map<const Ccino::Buffer*, std::vector<uint8_t>> vbCache;
        auto getBufferBytes = [&](const Ccino::Ref<Ccino::Buffer>& buf) -> const std::vector<uint8_t>* {
            if (!buf || buf->GetSize() == 0u) {
                return nullptr;
            }
            const Ccino::Buffer* ptr = buf.Get();
            if (auto it = vbCache.find(ptr); it != vbCache.end()) {
                return &it->second;
            }
            std::vector<uint8_t> bytes(buf->GetSize());
            buf->Readback(bytes.data());
            auto [it, _] = vbCache.emplace(ptr, std::move(bytes));
            return &it->second;
        };

        const bool autoBuildTLAS = !m_tlas;

        for (const ModelInstance& modelInst : scene.models) {
            if (modelInst.model == nullptr) {
                continue;
            }
            const Model& model = *modelInst.model;

            for (size_t mi = 0; mi < model.meshs.size(); ++mi) {
                const Mesh& mesh = model.meshs[mi];
                const glm::ivec4& posView  = mesh.bufferViews[0];
                const glm::ivec4& normView = mesh.bufferViews[1];
                const glm::ivec4& uvView   = mesh.bufferViews[2];

                const uint32_t vertexOffset = static_cast<uint32_t>(allVertices.size());
                const uint32_t indexOffset  = static_cast<uint32_t>(allIndices.size());

                const bool hasPos = posView[0] >= 0
                    && static_cast<size_t>(posView[0]) < model.vertexBuffers.size()
                    && posView[3] > 0;
                const bool hasNormal = (mesh.vertexTypeFlags & static_cast<uint32_t>(VertexTypeFlagBits::NORMAL)) != 0u
                    && normView[0] >= 0
                    && static_cast<size_t>(normView[0]) < model.vertexBuffers.size();
                const bool hasUV = (mesh.vertexTypeFlags & static_cast<uint32_t>(VertexTypeFlagBits::TEXCOORD)) != 0u
                    && uvView[0] >= 0
                    && static_cast<size_t>(uvView[0]) < model.vertexBuffers.size();

                if (hasPos) {
                    const uint32_t vCount = static_cast<uint32_t>(posView[3]);
                    const auto* posBytes  = getBufferBytes(model.vertexBuffers[static_cast<size_t>(posView[0])]);
                    const auto* normBytes = hasNormal ? getBufferBytes(model.vertexBuffers[static_cast<size_t>(normView[0])]) : nullptr;
                    const auto* uvBytes   = hasUV ? getBufferBytes(model.vertexBuffers[static_cast<size_t>(uvView[0])]) : nullptr;

                    allVertices.reserve(allVertices.size() + vCount);
                    for (uint32_t vi = 0; vi < vCount; ++vi) {
                        SceneVertex v{};
                        if (posBytes != nullptr) {
                            ReadVec3FromBytes(*posBytes,
                                static_cast<size_t>(posView[2]) + static_cast<size_t>(vi) * static_cast<size_t>(posView[1]),
                                v.position);
                        }
                        if (normBytes != nullptr) {
                            ReadVec3FromBytes(*normBytes,
                                static_cast<size_t>(normView[2]) + static_cast<size_t>(vi) * static_cast<size_t>(normView[1]),
                                v.normal);
                        }
                        if (uvBytes != nullptr) {
                            ReadVec2FromBytes(*uvBytes,
                                static_cast<size_t>(uvView[2]) + static_cast<size_t>(vi) * static_cast<size_t>(uvView[1]),
                                v.u, v.v);
                        }
                        allVertices.push_back(v);
                    }
                }

                uint32_t indexCount = 0u;
                if (mi < model.meshBuffers.size() && model.meshBuffers[mi] && model.meshBuffers[mi]->GetSize() > 0u) {
                    const auto& ib = model.meshBuffers[mi];
                    indexCount = ib->GetSize() / static_cast<uint32_t>(sizeof(uint32_t));
                    std::vector<uint32_t> rawIndices(indexCount);
                    ib->Readback(rawIndices.data());
                    allIndices.reserve(allIndices.size() + indexCount);
                    for (uint32_t idx : rawIndices) {
                        allIndices.push_back(IndexElem{idx});
                    }
                }

                auto resolveModelTex = [&](TextureType slot) -> int32_t {
                    const int idx = mesh.textureIndices[static_cast<size_t>(slot)];
                    if (idx >= 0 && static_cast<size_t>(idx) < model.textures.size()) {
                        return registerTexture(model.textures[static_cast<size_t>(idx)]);
                    }
                    return -1;
                };

                const Ccino::Mat4 worldMat = modelInst.transform * mesh.trans;
                const Ccino::Mat3 normalMat3 = glm::transpose(glm::inverse(glm::mat3(worldMat)));

                MeshInstanceGPU instGpu{};
                instGpu.worldMat         = worldMat;
                instGpu.normalMat        = Ccino::Mat4(normalMat3);
                instGpu.vertexOffset     = vertexOffset;
                instGpu.indexOffset      = indexOffset;
                instGpu.hasNormal        = hasNormal ? 1u : 0u;
                instGpu.hasTexcoord      = hasUV ? 1u : 0u;
                instGpu.baseColorFactor  = mesh.baseColorFactor;
                instGpu.emissiveFactor   = mesh.emissiveFactor;
                instGpu.roughnessFactor  = mesh.roughnessFactor;
                instGpu.metallicFactor   = mesh.metallicFactor;
                instGpu.baseColorTexSlot = resolveModelTex(TextureType::BASE_COLOR);
                instGpu.normalTexSlot    = resolveModelTex(TextureType::NORMAL);
                instGpu.mrTexSlot        = resolveModelTex(TextureType::ROUGHNESS);
                instGpu.emissiveTexSlot  = resolveModelTex(TextureType::EMISSIVE);

                const uint32_t customIndex = static_cast<uint32_t>(allMeshes.size());
                allMeshes.push_back(instGpu);

                if (autoBuildTLAS && hasPos && indexCount > 0u) {
                    auto blas = context.CreateBLAS({
                        .vertexBuffer  = model.vertexBuffers[static_cast<size_t>(posView[0])],
                        .vertexOffset  = static_cast<uint32_t>(posView[2]),
                        .vertexStride  = static_cast<uint32_t>(posView[1]),
                        .vertexCount   = static_cast<uint32_t>(posView[3]),
                        .indexType     = Ccino::RHI::IndexType::e32,
                        .indexBuffer   = model.meshBuffers[mi],
                        .indexOffset   = 0u,
                        .indexCount    = indexCount,
                        .geometryFlags = Ccino::RHI::GeometryFlagBits::QPAQUE,
                    });
                    tlasInstances.push_back(Ccino::TLAS::InstanceInfo{
                        .transform   = worldMat,
                        .blas        = blas,
                        .customIndex = customIndex,
                        .bCulling    = false,
                    });
                    m_ownedBLASes.push_back(std::move(blas));
                }
            }
        }

        if (autoBuildTLAS && !tlasInstances.empty()) {
            m_tlas = context.CreateTLAS({.instances = std::move(tlasInstances)});
        }

        // 只记录模型实际用到的纹理数量, 未使用的槽位保持空(无需创建占位纹理)
        m_sceneTextureCount = usedTexSlots;

        // 上传展平后的顶点、索引、网格元数据缓冲 (若为空则留 1 个占位元素)
        if (allVertices.empty()) {
            allVertices.push_back(SceneVertex{});
        }
        if (allIndices.empty()) {
            allIndices.push_back(IndexElem{0u});
        }
        m_meshCount = static_cast<uint32_t>(allMeshes.size());
        if (allMeshes.empty()) {
            allMeshes.push_back(MeshInstanceGPU{});
        }

        m_sceneVertexBuffer = context.CreateBuffer({
            .size = static_cast<uint32_t>(allVertices.size() * sizeof(SceneVertex)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        m_sceneVertexBuffer->Copy(allVertices.data());
        m_sceneVertexBuffer->Flush();

        m_sceneIndexBuffer = context.CreateBuffer({
            .size = static_cast<uint32_t>(allIndices.size() * sizeof(IndexElem)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        m_sceneIndexBuffer->Copy(allIndices.data());
        m_sceneIndexBuffer->Flush();

        m_sceneMeshBuffer = context.CreateBuffer({
            .size = static_cast<uint32_t>(allMeshes.size() * sizeof(MeshInstanceGPU)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        m_sceneMeshBuffer->Copy(allMeshes.data());
        m_sceneMeshBuffer->Flush();

        // 光源缓冲采用 HostAccess::Write, 便于后续每帧动态更新光源
        m_lightCount = static_cast<uint32_t>(scene.lights.size());
        m_lightCapacity = std::max(m_lightCount, 16u);
        std::vector<Light> lightUpload(m_lightCapacity);
        for (uint32_t i = 0; i < m_lightCount; ++i) {
            lightUpload[i] = scene.lights[i];
        }
        m_lightBuffer = context.CreateBuffer({
            .size = static_cast<uint32_t>(m_lightCapacity * sizeof(Light)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::Write,
        });
        m_lightBuffer->Copy(lightUpload.data());
    }

    void DDGIContext::UpdateLights(const std::vector<Light>& lights) {
        if (!m_lightBuffer || m_lightCapacity == 0u) {
            return;
        }
        m_lightCount = std::min(static_cast<uint32_t>(lights.size()), m_lightCapacity);
        std::vector<Light> lightUpload(m_lightCapacity);
        for (uint32_t i = 0; i < m_lightCount; ++i) {
            lightUpload[i] = lights[i];
        }
        m_lightBuffer->Copy(lightUpload.data());
    }

    void DDGIContext::CreateGBufferTextures(Ccino::Context& context, uint32_t width, uint32_t height) {
        m_gbuffer.width = width;
        m_gbuffer.height = height;

        const Ccino::TextureUsage gbufferUsage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;

        m_gbuffer.normal = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA16_Float,
            .usage = gbufferUsage,
        });

        m_gbuffer.albedo = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA8_UNorm,
            .usage = gbufferUsage,
        });

        m_gbuffer.directLight = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA16_Float,
            .usage = gbufferUsage,
        });

        m_gbuffer.depth = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::R32_Float,
            .usage = gbufferUsage,
        });
    }

    void DDGIContext::RegisterExternalResources(Ccino::RGBuilder& builder) {
        if (m_registeredBuilder == &builder) {
            return;
        }
        m_registeredBuilder = &builder;

        m_tlasRID = builder.CreateExternalTLAS(m_tlas);
        m_sceneVBRID = builder.CreateExternalBuffer(m_sceneVertexBuffer);
        m_sceneIBRID = builder.CreateExternalBuffer(m_sceneIndexBuffer);
        m_sceneMeshRID = builder.CreateExternalBuffer(m_sceneMeshBuffer);
        m_lightRID = builder.CreateExternalBuffer(m_lightBuffer);
        for (uint32_t i = 0; i < m_sceneTextureCount; ++i) {
            m_sceneTexRIDs[i] = builder.CreateExternalTexture2D(m_sceneTextures[i]);
        }

        m_gbufferNormalRID = builder.CreateExternalTexture2D(m_gbuffer.normal);
        m_gbufferAlbedoRID = builder.CreateExternalTexture2D(m_gbuffer.albedo);
        m_gbufferDirectLightRID = builder.CreateExternalTexture2D(m_gbuffer.directLight);
        m_gbufferDepthRID = builder.CreateExternalTexture2D(m_gbuffer.depth);

        m_atlasRIDs[0] = builder.CreateExternalBuffer(m_atlas[0]);
        m_atlasRIDs[1] = builder.CreateExternalBuffer(m_atlas[1]);
        m_octMapRID = builder.CreateExternalTexture2D(m_octMap);
    }

    void DDGIContext::ResizeGBuffer(Ccino::Context& context, Ccino::RGBuilder& builder, uint32_t width, uint32_t height) {
        if (width == 0 || height == 0 || (width == m_gbuffer.width && height == m_gbuffer.height)) {
            return;
        }
        CreateGBufferTextures(context, width, height);
        if (m_registeredBuilder == &builder) {
            builder.UpdateExternalTexture2D(m_gbufferNormalRID, m_gbuffer.normal);
            builder.UpdateExternalTexture2D(m_gbufferAlbedoRID, m_gbuffer.albedo);
            builder.UpdateExternalTexture2D(m_gbufferDirectLightRID, m_gbuffer.directLight);
            builder.UpdateExternalTexture2D(m_gbufferDepthRID, m_gbuffer.depth);
        }
    }

    void DDGIContext::Update(const std::function<void(DDGIContext&)>& callbackFunc) {
        callbackFunc(*this);
    }

    void DDGIContext::AddGBufferPass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera) {
        (void)context;
        RegisterExternalResources(builder);

        builder.AddPass<"DDGIGBufferPass">([this, &camera](Ccino::RGBuilder& rg, RID& passRID) {
            auto sceneAS = rg.ReadAS(m_tlasRID, passRID);
            auto vb      = rg.Read<SceneVertex>(m_sceneVBRID, passRID);
            auto ib      = rg.Read<IndexElem>(m_sceneIBRID, passRID);
            auto meshes  = rg.Read<MeshInstanceGPU>(m_sceneMeshRID, passRID);
            auto lights  = rg.Read<Light>(m_lightRID, passRID);

            std::array<Ccino::Viewer<TextureAccessFlagBits::Sampled, Ccino::ViewType::Float>, kMaxSceneTextures> sceneTextures{};
            for (uint32_t i = 0; i < m_sceneTextureCount; ++i) {
                if (m_sceneTexRIDs[i]) {
                    sceneTextures[i] = rg.Sample<Ccino::ViewType::Float>(m_sceneTexRIDs[i], passRID);
                }
            }

            auto outNormal      = rg.StoreUAV<Ccino::ViewType::Float>(m_gbufferNormalRID, passRID);
            auto outAlbedo      = rg.StoreUAV<Ccino::ViewType::Float>(m_gbufferAlbedoRID, passRID);
            auto outDirectLight = rg.StoreUAV<Ccino::ViewType::Float>(m_gbufferDirectLightRID, passRID);
            auto outDepth       = rg.StoreUAV<Ccino::ViewType::Float>(m_gbufferDepthRID, passRID);

            const Ccino::Mat4 viewProj = camera.ViewProj();
            const GBufferParams params{
                .viewProj    = viewProj,
                .invViewProj = glm::inverse(viewProj),
                .camPos      = camera.Position(),
                .width       = m_gbuffer.width,
                .height      = m_gbuffer.height,
                .meshCount   = m_meshCount,
                .lightCount  = m_lightCount,
            };

            m_cameraPos = params.camPos;

            const Ccino::WorkGroupSize workGroupSize{
                (params.width + 7u) / 8u,
                (params.height + 7u) / 8u,
                1u
            };

            rg.AddCS<Ccino::ThreadGroupSize{8, 8, 1}, "GBuffer">([sceneAS, vb, ib, meshes, lights, sceneTextures, outNormal, outAlbedo, outDirectLight, outDepth, params]() {
                uint32_t px = Ccino::ComputeGlobalID.x;
                uint32_t py = Ccino::ComputeGlobalID.y;
                if (px >= params.width || py >= params.height) {
                    return;
                }

                Ccino::IVec2 coord = Ccino::IVec2(int(px), int(py));

                // 像素中心 -> Vulkan NDC (y 向下, z in [0, 1]) -> 世界空间主光线
                Ccino::Vec2 uv((float(px) + 0.5f) / float(params.width), (float(py) + 0.5f) / float(params.height));
                Ccino::Vec2 ndc(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f);
                Ccino::Vec4 farWorldH = params.invViewProj * Ccino::Vec4(ndc.x, ndc.y, 1.0f, 1.0f);
                Ccino::Vec3 farWorld = Ccino::Vec3(farWorldH.x, farWorldH.y, farWorldH.z) / farWorldH.w;

                Ccino::Vec3 rayOrigin = params.camPos;
                Ccino::Vec3 rayDir = Ccino::Normalize(farWorld - params.camPos);

                // 1. 每像素发射一条主光线求交
                Ccino::RayQueryEXT rq;
                Ccino::RayQueryInitializeEXT(
                    rq, sceneAS,
                    Ccino::RayFlagsOpaqueEXT, 0xFFu,
                    rayOrigin, 0.001f, rayDir, 100.0f);
                while (Ccino::RayQueryProceedEXT(rq)) {
                }

                // 未命中几何体: 写入天空颜色与远平面深度 1.0
                if (Ccino::RayQueryGetIntersectionTypeEXT(rq, true) != Ccino::RayQueryCommittedIntersectionTriangleEXT) {
                    Ccino::Vec3 skyColor = PBR::EvalPathTracingSky(rayDir);
                    outNormal.Store(coord, Ccino::Vec4(0.0f, 0.0f, 0.0f, 1.0f));
                    outAlbedo.Store(coord, Ccino::Vec4(0.0f, 0.0f, 0.0f, 0.0f));
                    outDirectLight.Store(coord, Ccino::Vec4(skyColor, 0.0f));
                    outDepth.Store(coord, Ccino::Vec4(1.0f, 0.0f, 0.0f, 0.0f));
                    return;
                }

                float hitT = Ccino::RayQueryGetIntersectionTEXT(rq, true);
                Ccino::Vec2 bary = Ccino::RayQueryGetIntersectionBarycentricsEXT(rq, true);
                uint32_t instId = static_cast<uint32_t>(Ccino::RayQueryGetIntersectionInstanceCustomIndexEXT(rq, true));
                uint32_t primId = static_cast<uint32_t>(Ccino::RayQueryGetIntersectionPrimitiveIndexEXT(rq, true));

                Ccino::Vec3 hitPos = rayOrigin + rayDir * hitT;
                Ccino::Vec3 V = Ccino::Normalize(-rayDir);

                // 计算与相机 ViewProj 一致的 NDC 深度, 后续 Pass 可用 invViewProj 重建 hitPos
                Ccino::Vec4 clipPos = params.viewProj * Ccino::Vec4(hitPos, 1.0f);
                float ndcDepth = Ccino::Clamp(clipPos.z / clipPos.w, 0.0f, 1.0f);

                // 2. 通过 instId 查场景 MeshInstanceGPU 表解析几何与 PBR 材质
                PBR::Surface surface;
                surface.normal    = Ccino::Vec3(0.0f, 1.0f, 0.0f);
                surface.albedo    = Ccino::Vec3(0.5f, 0.5f, 0.5f);
                surface.roughness = 0.65f;
                surface.metallic  = 0.0f;
                surface.ao        = 1.0f;
                surface.emissive  = Ccino::Vec3(0.0f, 0.0f, 0.0f);

                if (instId < params.meshCount) {
                    MeshInstanceGPU mesh = meshes[instId];

                    float b0 = 1.0f - bary.x - bary.y;
                    float b1 = bary.x;
                    float b2 = bary.y;

                    uint32_t triBase = mesh.indexOffset + primId * 3u;
                    uint32_t i0 = mesh.vertexOffset + ib[triBase + 0u].value;
                    uint32_t i1 = mesh.vertexOffset + ib[triBase + 1u].value;
                    uint32_t i2 = mesh.vertexOffset + ib[triBase + 2u].value;

                    SceneVertex v0 = vb[i0];
                    SceneVertex v1 = vb[i1];
                    SceneVertex v2 = vb[i2];

                    Ccino::Vec3 e1World = Ccino::Vec3(mesh.worldMat * Ccino::Vec4(v1.position - v0.position, 0.0f));
                    Ccino::Vec3 e2World = Ccino::Vec3(mesh.worldMat * Ccino::Vec4(v2.position - v0.position, 0.0f));
                    Ccino::Vec2 t0(v0.u, v0.v);
                    Ccino::Vec2 t1(v1.u, v1.v);
                    Ccino::Vec2 t2(v2.u, v2.v);
                    Ccino::Vec2 texUV = t0 * b0 + t1 * b1 + t2 * b2;

                    Ccino::Vec3 Ninterp = Ccino::Normalize(Ccino::Cross(e1World, e2World));
                    if (mesh.hasNormal != 0u) {
                        Ccino::Vec3 nLocal = v0.normal * b0 + v1.normal * b1 + v2.normal * b2;
                        Ninterp = Ccino::Normalize(Ccino::Vec3(mesh.normalMat * Ccino::Vec4(nLocal, 0.0f)));
                    }

                    if (mesh.normalTexSlot >= 0 && mesh.hasTexcoord != 0u) {
                        Ccino::Vec4 normalSample = sceneTextures[mesh.normalTexSlot].Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f);
                        surface.normal = PBR::ApplyTangentNormalMap(
                            Ninterp, V, e1World, e2World,
                            t1 - t0, t2 - t0,
                            Ccino::Vec3(normalSample.x, normalSample.y, normalSample.z));
                    } else {
                        surface.normal = Ccino::Dot(Ninterp, V) < 0.0f ? -Ninterp : Ninterp;
                    }

                    Ccino::Vec4 baseSample(1.0f, 1.0f, 1.0f, 1.0f);
                    if (mesh.baseColorTexSlot >= 0 && mesh.hasTexcoord != 0u) {
                        baseSample = sceneTextures[mesh.baseColorTexSlot].Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f);
                    }
                    surface.albedo = Ccino::Vec3(baseSample.x, baseSample.y, baseSample.z)
                                   * Ccino::Vec3(mesh.baseColorFactor.x, mesh.baseColorFactor.y, mesh.baseColorFactor.z);

                    Ccino::Vec4 mrSample(1.0f, 1.0f, 1.0f, 1.0f);
                    if (mesh.mrTexSlot >= 0 && mesh.hasTexcoord != 0u) {
                        mrSample = sceneTextures[mesh.mrTexSlot].Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f);
                    }
                    surface.roughness = Ccino::Clamp(mrSample.y * mesh.roughnessFactor, 0.04f, 1.0f);
                    surface.metallic  = Ccino::Clamp(mrSample.z * mesh.metallicFactor, 0.0f, 1.0f);

                    Ccino::Vec4 emissiveSample(1.0f, 1.0f, 1.0f, 1.0f);
                    if (mesh.emissiveTexSlot >= 0 && mesh.hasTexcoord != 0u) {
                        emissiveSample = sceneTextures[mesh.emissiveTexSlot].Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f);
                    }
                    surface.emissive = Ccino::Vec3(emissiveSample.x, emissiveSample.y, emissiveSample.z) * mesh.emissiveFactor;
                }

                // 3. 遍历场景所有 Lights 计算直接光照 (每盏灯 1 条阴影光线 + Cook-Torrance BRDF)
                Ccino::Vec3 directColor = surface.emissive;
                for (uint32_t li = 0u; li < params.lightCount; ++li) {
                    Light light = lights[li];
                    Ccino::Vec3 L(0.0f, 1.0f, 0.0f);
                    Ccino::Vec3 rad = light.radiance;
                    float maxDist = light.range;

                    if (light.type == 0u) {
                        // Directional Light
                        L = Ccino::Normalize(light.positionOrDir);
                    } else {
                        // Point Light
                        Ccino::Vec3 toLight = light.positionOrDir - hitPos;
                        float dist2 = Ccino::Dot(toLight, toLight);
                        float dist = Ccino::Sqrt(dist2);
                        if (dist <= 0.001f || dist >= light.range) {
                            continue;
                        }
                        L = toLight / dist;
                        maxDist = dist - 0.002f;
                        float ratio = dist / Ccino::Max(light.range, 0.001f);
                        float window = Ccino::Clamp(1.0f - ratio * ratio * ratio * ratio, 0.0f, 1.0f);
                        rad = light.radiance * (window * window / Ccino::Max(dist2, 0.01f));
                    }

                    float NdotL = Ccino::Dot(surface.normal, L);
                    if (NdotL <= 0.0f) {
                        continue;
                    }

                    Ccino::RayQueryEXT shadowRq;
                    Ccino::RayQueryInitializeEXT(
                        shadowRq, sceneAS,
                        Ccino::RayFlagsOpaqueEXT | Ccino::RayFlagsTerminateOnFirstHitEXT, 0xFFu,
                        hitPos + surface.normal * 0.002f, 0.001f, L, maxDist);
                    while (Ccino::RayQueryProceedEXT(shadowRq)) {
                    }

                    if (Ccino::RayQueryGetIntersectionTypeEXT(shadowRq, true) == Ccino::RayQueryCommittedIntersectionNoneEXT) {
                        directColor = directColor + PBR::EvalDirectCookTorrance(surface, V, L, rad);
                    }
                }

                // 4. 写出 GBuffer
                outNormal.Store(coord, Ccino::Vec4(surface.normal, surface.roughness));
                outAlbedo.Store(coord, Ccino::Vec4(surface.albedo, surface.metallic));
                outDirectLight.Store(coord, Ccino::Vec4(directColor, 1.0f));
                outDepth.Store(coord, Ccino::Vec4(ndcDepth, 0.0f, 0.0f, 0.0f));
            }, workGroupSize);
        });
    }

    void DDGIContext::AddAtlasCapturePass(Ccino::Context& context, Ccino::RGBuilder& builder) {
        builder.AddPass<"AtlasCapturePass">([&](Ccino::RGBuilder& builder, RID pass){

        });
    }

    void DDGIContext::AddBlendOctPass(Ccino::Context& context, Ccino::RGBuilder& builder) {

    }

    void DDGIContext::AddBlendIrradiancePass(Ccino::Context& context, Ccino::RGBuilder& builder) {

    }
}
