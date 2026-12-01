// RayQuery Demo: 实时 DDGI (Dynamic Diffuse Global Illumination) + 渐进式 Path Tracing 对照
//   1. 加载 DamagedHelmet.glb 与内置 Cornell Box (三组材质子网格: 白墙/红左墙/绿右墙), 统一构建 DDGI 场景与光源
//   2. DDGI 管线: GBuffer -> AtlasCapture (旋转 Fibonacci 球面 + 多反弹) -> BlendOct (Irradiance + Depth Chebyshev)
//      -> BlendIrradiance (三线性 + Chebyshev 可见性合成) -> ToneMap -> ProbeDebug (3D 探针球体与体积线框)
//   3. 保留纯 Path Tracing 渐进累积管线, 可在 ImGui 中实时切换 DDGI / Path Tracing 对比, 并按 P 键快速开关探针布局
// 用法: RayQueryDemo [帧数], 不传或传 0 时一直运行到关闭窗口或按 Esc
#include "Context/CcinoContext.h"
#include "Core/AccelerationStructure.h"
#include "Core/Buffer.h"
#include "Core/Texture2D.h"
#include "Demo/Common/Camera.h"
#include "Demo/RayQueryDemo/DDGI.h"
#include "Demo/RayQueryDemo/LoadModel.h"
#include "Demo/RayQueryDemo/Material.h"
#include "Demo/RayQueryDemo/PathTracing.h"
#include "RG/BasicPasses/FullScreenPass.h"
#include "RG/RenderGraph.h"
#include "Utils/CcinoType.h"

#include <SDL3/SDL_events.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
    constexpr uint32_t kWidth = 960;
    constexpr uint32_t kHeight = 600;
    constexpr uint32_t kMaxSpp = 2048 * 4;
    constexpr int kMaxBounce = 12;
    constexpr Ccino::ClearColor kClearBlack{{0.0f, 0.0f, 0.0f, 0.0f}};

    struct PositionVertex {
        float x, y, z;
    };

    struct PosNormVertex {
        Ccino::Vec3 pos;
        Ccino::Vec3 normal;
    };

    struct FloatElem {
        float value;
    };

    struct IndexElem {
        uint32_t value;
    };

    struct PathTraceParams {
        Ccino::Vec3 camPos;
        float aspect;
        Ccino::Vec3 camForward;
        uint32_t frameSampleIdx;
        Ccino::Vec3 camRight;
        uint32_t maxSppCount;
        Ccino::Vec3 camUp;
        int maxBounce;
        Ccino::Vec2 invResolution;
    };

    struct HelmetMeshParams {
        Ccino::Mat3 normalMat;
        uint32_t posBaseFloats;
        uint32_t posStrideFloats;
        uint32_t normBaseFloats;
        uint32_t normStrideFloats;
        uint32_t uvBaseFloats;
        uint32_t uvStrideFloats;
        Ccino::Vec3 baseColorFactor;
        float roughnessFactor;
        Ccino::Vec3 emissiveFactor;
        float metallicFactor;
    };

    struct ToneMapParams {
        uint32_t useDDGI;
    };

    // 构建带法线与材质分区的 Cornell Box Model (法线全部朝盒内, 供 DDGIContext 统一展平并自动构建 TLAS)
    std::unique_ptr<Model> BuildCornellBoxModel(Ccino::Context& ctx) {
        constexpr float kMinX = -1.8f;
        constexpr float kMaxX =  1.8f;
        constexpr float kMinY = -0.5f;
        constexpr float kMaxY =  2.5f;
        constexpr float kMinZ = -1.6f;
        constexpr float kMaxZ =  1.6f;

        auto model = std::make_unique<Model>();

        auto appendQuad = [](std::vector<PosNormVertex>& verts,
                             std::vector<uint32_t>& inds,
                             const Ccino::Vec3& v0,
                             const Ccino::Vec3& v1,
                             const Ccino::Vec3& v2,
                             const Ccino::Vec3& v3,
                             const Ccino::Vec3& n) {
            const uint32_t base = static_cast<uint32_t>(verts.size());
            verts.push_back({v0, n});
            verts.push_back({v1, n});
            verts.push_back({v2, n});
            verts.push_back({v3, n});
            inds.push_back(base + 0u);
            inds.push_back(base + 1u);
            inds.push_back(base + 2u);
            inds.push_back(base + 0u);
            inds.push_back(base + 2u);
            inds.push_back(base + 3u);
        };

        auto addSubMesh = [&](const std::vector<PosNormVertex>& verts,
                              const std::vector<uint32_t>& inds,
                              const glm::vec4& baseColor) {
            auto vb = ctx.CreateBuffer({
                .size = static_cast<uint32_t>(verts.size() * sizeof(PosNormVertex)),
                .usage = Ccino::BufferUsage::Storage,
            });
            vb->Copy(verts.data());
            vb->Flush();

            auto ib = ctx.CreateBuffer({
                .size = static_cast<uint32_t>(inds.size() * sizeof(uint32_t)),
                .usage = Ccino::BufferUsage::Storage,
            });
            ib->Copy(inds.data());
            ib->Flush();

            const int vbIdx = static_cast<int>(model->vertexBuffers.size());
            model->vertexBuffers.push_back(std::move(vb));
            model->meshBuffers.push_back(std::move(ib));

            Mesh mesh{};
            mesh.trans = glm::mat4(1.0f);
            mesh.vertexTypeFlags = static_cast<uint32_t>(VertexTypeFlagBits::POSITION)
                                 | static_cast<uint32_t>(VertexTypeFlagBits::NORMAL);
            mesh.bufferViews[0] = glm::ivec4(vbIdx, static_cast<int>(sizeof(PosNormVertex)), 0, static_cast<int>(verts.size()));
            mesh.bufferViews[1] = glm::ivec4(vbIdx, static_cast<int>(sizeof(PosNormVertex)), static_cast<int>(sizeof(Ccino::Vec3)), static_cast<int>(verts.size()));
            mesh.bufferViews[2] = glm::ivec4(-1, 0, 0, 0);
            mesh.baseColorFactor = baseColor;
            mesh.roughnessFactor = 0.92f;
            mesh.metallicFactor = 0.0f;
            mesh.emissiveFactor = glm::vec3(0.0f);
            model->meshs.push_back(mesh);
        };

        // 1. 哑光白: 地板 (+Y) / 天花板 (-Y) / 后墙 (-Z)
        {
            std::vector<PosNormVertex> verts;
            std::vector<uint32_t> inds;
            appendQuad(verts, inds,
                {kMinX, kMinY, kMinZ}, {kMinX, kMinY, kMaxZ}, {kMaxX, kMinY, kMaxZ}, {kMaxX, kMinY, kMinZ},
                {0.0f, 1.0f, 0.0f});
            appendQuad(verts, inds,
                {kMinX, kMaxY, kMinZ}, {kMaxX, kMaxY, kMinZ}, {kMaxX, kMaxY, kMaxZ}, {kMinX, kMaxY, kMaxZ},
                {0.0f, -1.0f, 0.0f});
            appendQuad(verts, inds,
                {kMinX, kMinY, kMaxZ}, {kMinX, kMaxY, kMaxZ}, {kMaxX, kMaxY, kMaxZ}, {kMaxX, kMinY, kMaxZ},
                {0.0f, 0.0f, -1.0f});
            addSubMesh(verts, inds, glm::vec4(0.73f, 0.73f, 0.73f, 1.0f));
        }

        // 2. 哑光红: 左墙 (屏幕左侧 = +X, 朝内法线 -X)
        {
            std::vector<PosNormVertex> verts;
            std::vector<uint32_t> inds;
            appendQuad(verts, inds,
                {kMaxX, kMinY, kMinZ}, {kMaxX, kMinY, kMaxZ}, {kMaxX, kMaxY, kMaxZ}, {kMaxX, kMaxY, kMinZ},
                {-1.0f, 0.0f, 0.0f});
            addSubMesh(verts, inds, glm::vec4(0.68f, 0.06f, 0.06f, 1.0f));
        }

        // 3. 哑光绿: 右墙 (屏幕右侧 = -X, 朝内法线 +X)
        {
            std::vector<PosNormVertex> verts;
            std::vector<uint32_t> inds;
            appendQuad(verts, inds,
                {kMinX, kMinY, kMinZ}, {kMinX, kMaxY, kMinZ}, {kMinX, kMaxY, kMaxZ}, {kMinX, kMinY, kMaxZ},
                {1.0f, 0.0f, 0.0f});
            addSubMesh(verts, inds, glm::vec4(0.12f, 0.48f, 0.15f, 1.0f));
        }

        return model;
    }

    int RunDemo(uint64_t maxFrames, bool startWithProbes) {
        Ccino::Context ctx;
        Camera camera({0.0f, 0.85f, -3.55f}, 60.0f, kWidth * 1.0f / kHeight);
        RHISettings settings{};
        settings.bUseSwapChain = true;
        settings.flightFrameCount = 2;
        settings.windowWidth = kWidth;
        settings.windowHeight = kHeight;
        settings.bUseImgui = true;
        if (!ctx.Init(settings)) {
            std::cerr << "Failed to initialize Ccino context\n";
            return 1;
        }

        // 1. 加载 DamagedHelmet.glb 模型 (顶点缓冲 + 索引缓冲 + PBR 贴图)
        const std::string helmetPath = std::string(CCINO_PROJECT_DIR) + "/Demo/RayQueryDemo/Assets/DamagedHelmet.glb";
        auto helmetModel = LoadModel(
            ctx,
            helmetPath,
            VertexTypeFlags(VertexTypeFlagBits::POSITION) | VertexTypeFlagBits::NORMAL | VertexTypeFlagBits::TEXCOORD);
        if (!helmetModel || helmetModel->meshs.empty()) {
            std::cerr << "Failed to load DamagedHelmet model: " << helmetPath << "\n";
            ctx.Destroy();
            return 1;
        }

        // 旋转 180° 让头盔面罩朝向 -Z (面向相机), 居中嵌入康奈尔盒
        const Ccino::Mat4 helmetModelTransform =
            glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.42f, -0.18f)) *
            glm::rotate(glm::mat4(1.0f), glm::radians(180.0f), glm::vec3(0.0f, 1.0f, 0.0f));

        // 2. 构建 Cornell Box 模型与 DDGI 场景 (Models + Lights)
        auto cornellModel = BuildCornellBoxModel(ctx);

        Ccino::Vec3 pointLightPos(0.0f, 2.22f, -0.15f);
        Ccino::Vec3 pointLightColor(1.0f, 0.90f, 0.76f);
        float pointLightIntensity = 7.5f;
        float pointLightRange = 8.5f;
        bool animatePointLight = false;
        float lightAnimTime = 0.0f;

        Ccino::Vec3 sunDir = glm::normalize(Ccino::Vec3(0.45f, 0.58f, -0.68f));
        float sunIntensity = 2.2f;

        auto buildLights = [&]() -> std::vector<DDGI::Light> {
            return {
                DDGI::Light{
                    .positionOrDir = pointLightPos,
                    .type = static_cast<uint32_t>(DDGI::LightType::Point),
                    .radiance = pointLightColor * pointLightIntensity,
                    .range = pointLightRange,
                },
                DDGI::Light{
                    .positionOrDir = sunDir,
                    .type = static_cast<uint32_t>(DDGI::LightType::Directional),
                    .radiance = Ccino::Vec3(1.0f, 0.92f, 0.80f) * sunIntensity,
                    .range = 100.0f,
                },
            };
        };

        DDGI::Scene ddgiScene{};
        ddgiScene.models.push_back(DDGI::ModelInstance{.model = cornellModel.get(), .transform = glm::mat4(1.0f)});
        ddgiScene.models.push_back(DDGI::ModelInstance{.model = helmetModel.get(), .transform = helmetModelTransform});
        ddgiScene.lights = buildLights();

        DDGI::DDGIContextCreateInfo ddgiCreateInfo{};
        ddgiCreateInfo.scene = ddgiScene;
        ddgiCreateInfo.gbufferWidth = kWidth;
        ddgiCreateInfo.gbufferHeight = kHeight;
        ddgiCreateInfo.sampleCount = 128u;
        ddgiCreateInfo.volumeSize = Ccino::Vec3(16.0f, 12.0f, 16.0f);
        ddgiCreateInfo.volumeCenter = Ccino::Vec3(0.0f, 1.0f, 0.0f);
        ddgiCreateInfo.stride = 0.52f;
        ddgiCreateInfo.radius = 0.055f;
        ddgiCreateInfo.irradianceOctSize = 8u;
        ddgiCreateInfo.depthOctSize = 16u;
        ddgiCreateInfo.hysteresis = 0.97f;
        ddgiCreateInfo.normalBias = 0.06f;
        ddgiCreateInfo.viewBias = 0.18f;
        ddgiCreateInfo.depthSharpness = 16.0f;
        ddgiCreateInfo.indirectIntensity = 1.0f;
        ddgiCreateInfo.followCamera = false;

        auto ddgi = std::make_unique<DDGI::DDGIContext>(ctx, ddgiCreateInfo);
        if (startWithProbes) {
            ddgi->SetShowProbes(true);
            ddgi->SetShowProbeBounds(true);
        }

        // 3. 保留原有 Path Tracing 场景资源 (用于实时切换参考对比)
        const Mesh& helmetMesh = helmetModel->meshs[0];
        const glm::ivec4& posView = helmetMesh.bufferViews[0];
        const glm::ivec4& normView = helmetMesh.bufferViews[1];
        const glm::ivec4& uvView = helmetMesh.bufferViews[2];
        const auto& helmetVB = helmetModel->vertexBuffers[posView[0]];
        const auto& helmetIB = helmetModel->meshBuffers[0];
        const Ccino::Mat4 helmetWorldMat = helmetModelTransform * helmetMesh.trans;
        const Ccino::Mat3 helmetNormalMat = glm::transpose(glm::inverse(glm::mat3(helmetWorldMat)));

        auto helmetBLAS = ctx.CreateBLAS({
            .vertexBuffer  = helmetVB,
            .vertexOffset  = static_cast<uint32_t>(posView[2]),
            .vertexStride  = static_cast<uint32_t>(posView[1]),
            .vertexCount   = static_cast<uint32_t>(posView[3]),
            .indexType     = Ccino::RHI::IndexType::e32,
            .indexBuffer   = helmetIB,
            .indexOffset   = 0,
            .indexCount    = static_cast<uint32_t>(helmetIB->GetSize() / sizeof(uint32_t)),
            .geometryFlags = Ccino::RHI::GeometryFlagBits::QPAQUE,
        });

        auto resolveTex = [&](TextureType slot, std::array<uint8_t, 4> fallbackRgba, Ccino::TextureFormat fmt) {
            const int idx = helmetMesh.textureIndices[static_cast<size_t>(slot)];
            if (idx >= 0 && static_cast<size_t>(idx) < helmetModel->textures.size() && helmetModel->textures[idx]) {
                return helmetModel->textures[idx];
            }
            return PBR::CreateSolidTexture2D(ctx, fallbackRgba, fmt);
        };
        auto baseColorTexture = resolveTex(TextureType::BASE_COLOR, {255, 255, 255, 255}, Ccino::TextureFormat::RGBA8_sRGB);
        auto normalTexture    = resolveTex(TextureType::NORMAL,     {128, 128, 255, 255}, Ccino::TextureFormat::RGBA8_UNorm);
        auto mrTexture        = resolveTex(TextureType::ROUGHNESS,  {255, 255, 255, 255}, Ccino::TextureFormat::RGBA8_UNorm);
        auto aoTexture        = resolveTex(TextureType::AO,         {255, 255, 255, 255}, Ccino::TextureFormat::RGBA8_UNorm);
        auto emissiveTexture  = resolveTex(TextureType::EMISSIVE,   {0,   0,   0,   255}, Ccino::TextureFormat::RGBA8_sRGB);

        constexpr float kBoxMinX = -1.8f;
        constexpr float kBoxMaxX =  1.8f;
        constexpr float kBoxMinY = -0.5f;
        constexpr float kBoxMaxY =  2.5f;
        constexpr float kBoxMinZ = -1.6f;
        constexpr float kBoxMaxZ =  1.6f;
        const std::vector<PositionVertex> cornellVertices = {
            {kBoxMinX, kBoxMinY, kBoxMinZ}, {kBoxMaxX, kBoxMinY, kBoxMinZ}, {kBoxMaxX, kBoxMinY, kBoxMaxZ}, {kBoxMinX, kBoxMinY, kBoxMaxZ},
            {kBoxMinX, kBoxMaxY, kBoxMinZ}, {kBoxMaxX, kBoxMaxY, kBoxMinZ}, {kBoxMaxX, kBoxMaxY, kBoxMaxZ}, {kBoxMinX, kBoxMaxY, kBoxMaxZ},
            {kBoxMinX, kBoxMinY, kBoxMaxZ}, {kBoxMaxX, kBoxMinY, kBoxMaxZ}, {kBoxMaxX, kBoxMaxY, kBoxMaxZ}, {kBoxMinX, kBoxMaxY, kBoxMaxZ},
            {kBoxMaxX, kBoxMinY, kBoxMinZ}, {kBoxMaxX, kBoxMinY, kBoxMaxZ}, {kBoxMaxX, kBoxMaxY, kBoxMaxZ}, {kBoxMaxX, kBoxMaxY, kBoxMinZ},
            {kBoxMinX, kBoxMinY, kBoxMinZ}, {kBoxMinX, kBoxMinY, kBoxMaxZ}, {kBoxMinX, kBoxMaxY, kBoxMaxZ}, {kBoxMinX, kBoxMaxY, kBoxMinZ},
        };
        const std::vector<uint32_t> cornellIndices = {
             0,  2,  1,   0,  3,  2,
             4,  5,  6,   4,  6,  7,
             8, 10,  9,   8, 11, 10,
            12, 13, 14,  12, 14, 15,
            16, 18, 17,  16, 19, 18,
        };
        auto cornellVB = ctx.CreateBuffer({.size = static_cast<uint32_t>(sizeof(PositionVertex) * cornellVertices.size())});
        auto cornellIB = ctx.CreateBuffer({.size = static_cast<uint32_t>(sizeof(uint32_t) * cornellIndices.size())});
        cornellVB->Copy(cornellVertices.data());
        cornellIB->Copy(cornellIndices.data());
        cornellVB->Flush();
        cornellIB->Flush();

        auto cornellBoxBLAS = ctx.CreateBLAS({
            .vertexBuffer  = cornellVB,
            .vertexStride  = sizeof(PositionVertex),
            .vertexCount   = static_cast<uint32_t>(cornellVertices.size()),
            .indexType     = Ccino::RHI::IndexType::e32,
            .indexBuffer   = cornellIB,
            .indexCount    = static_cast<uint32_t>(cornellIndices.size()),
            .geometryFlags = Ccino::RHI::GeometryFlagBits::QPAQUE,
        });

        auto tlas = ctx.CreateTLAS({
            .instances = {
                {.transform = glm::mat4(1.0f), .blas = cornellBoxBLAS, .customIndex = 0, .bCulling = false},
                {.transform = helmetWorldMat, .blas = helmetBLAS, .customIndex = 1, .bCulling = false},
            }
        });

        // 4. 渲染目标与状态
        uint32_t curWidth = kWidth;
        uint32_t curHeight = kHeight;
        int renderMode = 0; // 0: DDGI (实时), 1: Path Tracing (参考)
        bool needResetAccum = true;
        bool clearAccumThisFrame = true;
        uint32_t sampleIndex = 0;
        uint64_t ddgiFrameCount = 0;

        auto createAccumTarget = [&](uint32_t w, uint32_t h) {
            return ctx.CreateTexture2D(Ccino::Texture2D::CreateArgs{
                .width = w,
                .height = h,
                .mipLevels = 1,
                .format = Ccino::TextureFormat::RGBA16_Float,
                .usage = Ccino::TextureUsage::ColorAttachment | Ccino::TextureUsage::Sampled,
            });
        };
        auto createTarget = [&](uint32_t w, uint32_t h) {
            return ctx.CreateTexture2D(Ccino::Texture2D::CreateArgs{
                .width = w,
                .height = h,
                .mipLevels = 1,
                .format = Ccino::TextureFormat::RGBA8_sRGB,
                .usage = Ccino::TextureUsage::ColorAttachment | Ccino::TextureUsage::TransferSrc,
            });
        };
        Ccino::Ref<Ccino::Texture2D> accumTarget = createAccumTarget(curWidth, curHeight);
        Ccino::Ref<Ccino::Texture2D> target = createTarget(curWidth, curHeight);

        Ccino::RGBuilder* builder = ctx.CreateRGBuilder("RayQueryDemo");
        RID accumRID        = builder->CreateExternalTexture2D(accumTarget);
        RID targetRID       = builder->CreateExternalTexture2D(target);
        RID tlasRID         = builder->CreateExternalTLAS(tlas);
        RID helmetVBRid     = builder->CreateExternalBuffer(helmetVB);
        RID helmetIBRid     = builder->CreateExternalBuffer(helmetIB);
        RID baseColorTexRID = builder->CreateExternalTexture2D(baseColorTexture);
        RID normalTexRID    = builder->CreateExternalTexture2D(normalTexture);
        RID mrTexRID        = builder->CreateExternalTexture2D(mrTexture);
        RID emissiveTexRID  = builder->CreateExternalTexture2D(emissiveTexture);

        const HelmetMeshParams helmetParams{
            .normalMat = helmetNormalMat,
            .posBaseFloats = static_cast<uint32_t>(posView[2]) / 4u,
            .posStrideFloats = static_cast<uint32_t>(posView[1]) / 4u,
            .normBaseFloats = static_cast<uint32_t>(normView[2]) / 4u,
            .normStrideFloats = static_cast<uint32_t>(normView[1]) / 4u,
            .uvBaseFloats = static_cast<uint32_t>(uvView[2]) / 4u,
            .uvStrideFloats = static_cast<uint32_t>(uvView[1]) / 4u,
            .baseColorFactor = Ccino::Vec3(helmetMesh.baseColorFactor),
            .roughnessFactor = helmetMesh.roughnessFactor,
            .emissiveFactor = helmetMesh.emissiveFactor,
            .metallicFactor = helmetMesh.metallicFactor,
        };

        const auto start = std::chrono::steady_clock::now();

        // 5. 注册完整 DDGI 计算管线 (GBuffer -> AtlasCapture -> BlendOct(Irradiance+Depth) -> BlendIrradiance)
        ddgi->AddAllPasses(ctx, *builder, camera, ddgiFrameCount);

        // 6. 注册参考 Path Tracing Pass (仅在 renderMode == 1 时发射光线)
        builder->AddPass<"RayQueryPathTracePass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto sceneAS      = rg.ReadAS(tlasRID, passRID);
            auto vb           = rg.Read<FloatElem>(helmetVBRid, passRID);
            auto ib           = rg.Read<IndexElem>(helmetIBRid, passRID);
            auto baseColorTex = rg.Sample<Ccino::ViewType::Float>(baseColorTexRID, passRID);
            auto normalTex    = rg.Sample<Ccino::ViewType::Float>(normalTexRID, passRID);
            auto mrTex        = rg.Sample<Ccino::ViewType::Float>(mrTexRID, passRID);
            auto emissiveTex  = rg.Sample<Ccino::ViewType::Float>(emissiveTexRID, passRID);

            const Ccino::Vec3 camForward = camera.LookAt();
            const Ccino::Vec3 worldUp(0.0f, 1.0f, 0.0f);
            const Ccino::Vec3 camRight = glm::normalize(glm::cross(camForward, worldUp));
            const Ccino::Vec3 camUp = glm::normalize(glm::cross(camRight, camForward));
            const PathTraceParams ptParams{
                .camPos = camera.Position(),
                .aspect = curHeight > 0 ? static_cast<float>(curWidth) / static_cast<float>(curHeight) : 1.0f,
                .camForward = camForward,
                .frameSampleIdx = (renderMode == 1) ? sampleIndex : 0u,
                .camRight = camRight,
                .maxSppCount = kMaxSpp,
                .camUp = camUp,
                .maxBounce = kMaxBounce,
                .invResolution = Ccino::Vec2(
                    curWidth > 0 ? 1.0f / static_cast<float>(curWidth) : 0.0f,
                    curHeight > 0 ? 1.0f / static_cast<float>(curHeight) : 0.0f),
            };

            auto fs = [sceneAS, vb, ib, baseColorTex, normalTex, mrTex, emissiveTex, ptParams, helmetParams](const Ccino::Vec2& uv, Ccino::Vec4& outColor) {
                if (ptParams.frameSampleIdx == 0u || ptParams.frameSampleIdx > ptParams.maxSppCount) {
                    outColor = Ccino::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
                    return;
                }

                uint32_t px = uint32_t(Ccino::FragCoord.x);
                uint32_t py = uint32_t(Ccino::FragCoord.y);
                uint32_t rngState = PBR::PCGHash(px * 1973u + py * 9277u + ptParams.frameSampleIdx * 26699u + 17u);

                float jx = PBR::NextRand(rngState) - 0.5f;
                float jy = PBR::NextRand(rngState) - 0.5f;
                Ccino::Vec2 jitteredUv = uv + Ccino::Vec2(jx, jy) * ptParams.invResolution;
                Ccino::Vec2 ndc(jitteredUv.x * 2.0f - 1.0f, 1.0f - jitteredUv.y * 2.0f);
                float tanHalfFov = 0.57735027f; // tan(60 deg / 2)

                Ccino::Vec3 rayOrigin = ptParams.camPos;
                Ccino::Vec3 rayDir = Ccino::Normalize(
                    ptParams.camForward +
                    ptParams.camRight * (ndc.x * ptParams.aspect * tanHalfFov) +
                    ptParams.camUp * (ndc.y * tanHalfFov));

                Ccino::Vec3 radiance(0.0f, 0.0f, 0.0f);
                Ccino::Vec3 throughput(1.0f, 1.0f, 1.0f);

                for (int bounce = 0; bounce < ptParams.maxBounce; ++bounce) {
                    Ccino::RayQueryEXT rq;
                    Ccino::RayQueryInitializeEXT(
                        rq, sceneAS,
                        Ccino::RayFlagsOpaqueEXT, 0xFFu,
                        rayOrigin, 0.001f, rayDir, 100.0f);
                    while (Ccino::RayQueryProceedEXT(rq)) {
                    }

                    if (Ccino::RayQueryGetIntersectionTypeEXT(rq, true) != Ccino::RayQueryCommittedIntersectionTriangleEXT) {
                        radiance = radiance + throughput * PBR::EvalPathTracingSky(rayDir);
                        break;
                    }

                    float hitT = Ccino::RayQueryGetIntersectionTEXT(rq, true);
                    Ccino::Vec2 bary = Ccino::RayQueryGetIntersectionBarycentricsEXT(rq, true);
                    int32_t instId = Ccino::RayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
                    int32_t primId = Ccino::RayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
                    Ccino::Vec3 hitPos = rayOrigin + rayDir * hitT;
                    Ccino::Vec3 V = Ccino::Normalize(-rayDir);

                    PBR::Surface surface;
                    surface.normal    = Ccino::Vec3(0.0f, 1.0f, 0.0f);
                    surface.albedo    = Ccino::Vec3(0.5f, 0.5f, 0.5f);
                    surface.roughness = 0.65f;
                    surface.metallic  = 0.0f;
                    surface.ao        = 1.0f;
                    surface.emissive  = Ccino::Vec3(0.0f, 0.0f, 0.0f);

                    if (instId == 0) {
                        surface.albedo    = Ccino::Vec3(0.73f, 0.73f, 0.73f);
                        surface.roughness = 0.92f;
                        surface.metallic  = 0.0f;
                        if (primId < 2) {
                            surface.normal = Ccino::Vec3(0.0f, 1.0f, 0.0f);
                        } else if (primId < 4) {
                            surface.normal = Ccino::Vec3(0.0f, -1.0f, 0.0f);
                        } else if (primId < 6) {
                            surface.normal = Ccino::Vec3(0.0f, 0.0f, -1.0f);
                        } else if (primId < 8) {
                            surface.normal = Ccino::Vec3(-1.0f, 0.0f, 0.0f);
                            surface.albedo = Ccino::Vec3(0.68f, 0.06f, 0.06f);
                        } else {
                            surface.normal = Ccino::Vec3(1.0f, 0.0f, 0.0f);
                            surface.albedo = Ccino::Vec3(0.12f, 0.48f, 0.15f);
                        }
                        if (Ccino::Dot(surface.normal, V) < 0.0f) {
                            surface.normal = -surface.normal;
                        }
                    } else {
                        float b0 = 1.0f - bary.x - bary.y;
                        float b1 = bary.x;
                        float b2 = bary.y;

                        uint32_t triBase = static_cast<uint32_t>(primId) * 3u;
                        uint32_t i0 = ib[triBase + 0u].value;
                        uint32_t i1 = ib[triBase + 1u].value;
                        uint32_t i2 = ib[triBase + 2u].value;

                        uint32_t p0Off = helmetParams.posBaseFloats + i0 * helmetParams.posStrideFloats;
                        uint32_t p1Off = helmetParams.posBaseFloats + i1 * helmetParams.posStrideFloats;
                        uint32_t p2Off = helmetParams.posBaseFloats + i2 * helmetParams.posStrideFloats;
                        Ccino::Vec3 p0(vb[p0Off].value, vb[p0Off + 1u].value, vb[p0Off + 2u].value);
                        Ccino::Vec3 p1(vb[p1Off].value, vb[p1Off + 1u].value, vb[p1Off + 2u].value);
                        Ccino::Vec3 p2(vb[p2Off].value, vb[p2Off + 1u].value, vb[p2Off + 2u].value);

                        uint32_t n0Off = helmetParams.normBaseFloats + i0 * helmetParams.normStrideFloats;
                        uint32_t n1Off = helmetParams.normBaseFloats + i1 * helmetParams.normStrideFloats;
                        uint32_t n2Off = helmetParams.normBaseFloats + i2 * helmetParams.normStrideFloats;
                        Ccino::Vec3 n0(vb[n0Off].value, vb[n0Off + 1u].value, vb[n0Off + 2u].value);
                        Ccino::Vec3 n1(vb[n1Off].value, vb[n1Off + 1u].value, vb[n1Off + 2u].value);
                        Ccino::Vec3 n2(vb[n2Off].value, vb[n2Off + 1u].value, vb[n2Off + 2u].value);

                        uint32_t uv0Off = helmetParams.uvBaseFloats + i0 * helmetParams.uvStrideFloats;
                        uint32_t uv1Off = helmetParams.uvBaseFloats + i1 * helmetParams.uvStrideFloats;
                        uint32_t uv2Off = helmetParams.uvBaseFloats + i2 * helmetParams.uvStrideFloats;
                        Ccino::Vec2 t0(vb[uv0Off].value, vb[uv0Off + 1u].value);
                        Ccino::Vec2 t1(vb[uv1Off].value, vb[uv1Off + 1u].value);
                        Ccino::Vec2 t2(vb[uv2Off].value, vb[uv2Off + 1u].value);

                        Ccino::Vec2 texUV = t0 * b0 + t1 * b1 + t2 * b2;
                        Ccino::Vec3 Ninterp = Ccino::Normalize(helmetParams.normalMat * (n0 * b0 + n1 * b1 + n2 * b2));
                        Ccino::Vec3 mapSample = Ccino::Vec3(normalTex.Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f));
                        surface.normal = PBR::ApplyTangentNormalMap(
                            Ninterp, V,
                            helmetParams.normalMat * (p1 - p0), helmetParams.normalMat * (p2 - p0),
                            t1 - t0, t2 - t0, mapSample);

                        Ccino::Vec4 mrSample = mrTex.Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f);
                        surface.albedo    = Ccino::Vec3(baseColorTex.Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f)) * helmetParams.baseColorFactor;
                        surface.roughness = Ccino::Clamp(mrSample.y * helmetParams.roughnessFactor, 0.04f, 1.0f);
                        surface.metallic  = Ccino::Clamp(mrSample.z * helmetParams.metallicFactor, 0.0f, 1.0f);
                        surface.emissive  = Ccino::Vec3(emissiveTex.Sample(texUV, Ccino::SamplerType::LINEAR_REPEAT, 0.0f)) * helmetParams.emissiveFactor;
                    }

                    radiance = radiance + throughput * surface.emissive * 1.4f;

                    PBR::BSDFSample bsdfSample = PBR::SamplePBRBSDF(surface, V, rngState);
                    if (bsdfSample.valid == 0) {
                        break;
                    }
                    throughput = throughput * bsdfSample.weight;

                    if (bounce >= 2) {
                        float maxComp = Ccino::Max(throughput.x, Ccino::Max(throughput.y, throughput.z));
                        float q = Ccino::Clamp(maxComp, 0.05f, 0.95f);
                        if (PBR::NextRand(rngState) > q) {
                            break;
                        }
                        throughput = throughput / q;
                    }

                    rayOrigin = hitPos + surface.normal * 0.002f;
                    rayDir = bsdfSample.dir;
                }

                if (Ccino::IsNan(radiance.x) || Ccino::IsNan(radiance.y) || Ccino::IsNan(radiance.z)) {
                    radiance = Ccino::Vec3(0.0f, 0.0f, 0.0f);
                }
                radiance = Ccino::Min(radiance, Ccino::Vec3(20.0f, 20.0f, 20.0f));

                float blendWeight = 1.0f / float(ptParams.frameSampleIdx);
                outColor = Ccino::Vec4(radiance, blendWeight);
            };

            auto accumView = rg.RTView(
                accumRID, passRID,
                clearAccumThisFrame ? Ccino::LoadOp::Clear : Ccino::LoadOp::Load,
                kClearBlack);
            Ccino::GraphicsSetting ptSetting = Ccino::Pass::FullScreenSetting(Ccino::BlendMode::Alpha);
            if (renderMode != 1) {
                ptSetting.drawCounts = 0u;
            }
            rg.AddVSAndFS<"PBR">(Ccino::Pass::FullSreenVS, fs, ptSetting, {accumView});
        }).AddPass<"RayQueryToneMapPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            // 7. ToneMap Pass: 按当前模式采样 DDGI 线性 HDR 输出或 PathTracing 累积缓冲, ACES 映射到 RGBA8_sRGB
            RID ddgiLitRID = ddgi->GetLitOutputRID();
            auto ddgiLitTex = rg.Sample<Ccino::ViewType::Float>(ddgiLitRID, passRID);
            auto accumTex   = rg.Sample<Ccino::ViewType::Float>(accumRID, passRID);
            const ToneMapParams tmParams{.useDDGI = (renderMode == 0) ? 1u : 0u};

            auto fs = [ddgiLitTex, accumTex, tmParams](const Ccino::Vec2& uv, Ccino::Vec4& outColor) {
                Ccino::Vec4 hdrSample = tmParams.useDDGI != 0u
                    ? ddgiLitTex.Sample(uv, Ccino::SamplerType::NEAREST_CLAMP_TO_EDGE, 0.0f)
                    : accumTex.Sample(uv, Ccino::SamplerType::NEAREST_CLAMP_TO_EDGE, 0.0f);
                Ccino::Vec3 hdrColor(hdrSample.x, hdrSample.y, hdrSample.z);
                outColor = Ccino::Vec4(PBR::ToneMapACES(hdrColor), 1.0f);
            };

            auto presentView = rg.RTView(targetRID, passRID, Ccino::LoadOp::DontCare);
            rg.AddVSAndFS<"ACES">(Ccino::Pass::FullSreenVS, fs, Ccino::Pass::FullScreenSetting(), {presentView});
        });

        // 8. DDGI Probe 布局 Debug 可视化 (3D 探针球体 + 体积边界线框, 自动深度遮挡/支持 X-Ray)
        ddgi->AddProbeDebugPass(ctx, *builder, camera, targetRID);

        uint64_t frameCount = 0;
        builder->LoopRun(targetRID, Ccino::LoopHooks{
            .onEvent = [&](SDL_Event& event) {
                const bool isMouseEvent = (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                                           event.type == SDL_EVENT_MOUSE_BUTTON_UP ||
                                           event.type == SDL_EVENT_MOUSE_MOTION);
                const bool isKeyEvent = (event.type == SDL_EVENT_KEY_DOWN ||
                                         event.type == SDL_EVENT_KEY_UP);
                if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_P && !ImGui::GetIO().WantCaptureKeyboard) {
                    const bool nextShow = !ddgi->GetShowProbes();
                    ddgi->SetShowProbes(nextShow);
                    ddgi->SetShowProbeBounds(nextShow);
                }
                const bool allowCameraEvent =
                    (isMouseEvent && !ImGui::GetIO().WantCaptureMouse) ||
                    (isKeyEvent && !ImGui::GetIO().WantCaptureKeyboard) ||
                    (!isMouseEvent && !isKeyEvent);
                if (allowCameraEvent && camera.Update(event)) {
                    needResetAccum = true;
                }
                return event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE;
            },
            .onResize = [&](uint32_t w, uint32_t h) {
                if (w > 0 && h > 0 && (w != curWidth || h != curHeight)) {
                    curWidth = w;
                    curHeight = h;
                    camera.SetAspect(static_cast<float>(curWidth) / static_cast<float>(curHeight));
                    accumTarget = createAccumTarget(curWidth, curHeight);
                    target = createTarget(curWidth, curHeight);
                    builder->UpdateExternalTexture2D(accumRID, accumTarget);
                    builder->UpdateExternalTexture2D(targetRID, target);
                    ddgi->ResizeGBuffer(ctx, *builder, curWidth, curHeight);
                }
                needResetAccum = true;
            },
            .onUpdate = [&](Ccino::FrameContext& frame) {
                if (camera.UpdateMovement(frame.dt)) {
                    needResetAccum = true;
                }

                if (animatePointLight) {
                    lightAnimTime += frame.dt;
                    pointLightPos.x = std::sin(lightAnimTime * 1.1f) * 1.05f;
                    pointLightPos.z = -0.15f + std::cos(lightAnimTime * 0.85f) * 0.85f;
                    ddgi->UpdateLights(buildLights());
                }

                ddgiFrameCount = frame.frameIndex;

                clearAccumThisFrame = needResetAccum;
                if (needResetAccum) {
                    sampleIndex = 0;
                    needResetAccum = false;
                }
                if (renderMode == 1 && sampleIndex <= kMaxSpp) {
                    ++sampleIndex;
                }
                if (maxFrames != 0 && frame.frameIndex >= maxFrames) {
                    frame.shouldExit = true;
                }
            },
            .onGUI = [&](Ccino::FrameContext& frame) {
                ImGui::Begin("DDGI / RayQuery Controls");
                ImGui::Text("FPS: %.1f (Frame %llu)", ImGui::GetIO().Framerate, static_cast<unsigned long long>(frame.frameIndex));

                int prevMode = renderMode;
                ImGui::RadioButton("DDGI (Real-Time)", &renderMode, 0);
                ImGui::SameLine();
                ImGui::RadioButton("Path Tracing (Ref)", &renderMode, 1);
                if (renderMode != prevMode && renderMode == 1) {
                    needResetAccum = true;
                }
                if (renderMode == 1) {
                    ImGui::Text("Path Tracing SPP: %u", sampleIndex);
                }

                ImGui::Separator();
                if (ImGui::CollapsingHeader("Probe Debug Layout (Hotkey: P)", ImGuiTreeNodeFlags_DefaultOpen)) {
                    bool showProbes = ddgi->GetShowProbes();
                    if (ImGui::Checkbox("Show Probes", &showProbes)) {
                        ddgi->SetShowProbes(showProbes);
                    }
                    ImGui::SameLine();
                    bool showBounds = ddgi->GetShowProbeBounds();
                    if (ImGui::Checkbox("Show Volume Bounds", &showBounds)) {
                        ddgi->SetShowProbeBounds(showBounds);
                    }

                    bool xray = ddgi->GetProbeDebugXRay();
                    if (ImGui::Checkbox("X-Ray (Ignore Scene Depth)", &xray)) {
                        ddgi->SetProbeDebugXRay(xray);
                    }

                    int probeColorMode = static_cast<int>(ddgi->GetProbeColorMode());
                    const char* probeColorItems[] = {"Irradiance (E/pi)", "Depth Moments (E[d])", "Probe State (Valid/Backface)"};
                    if (ImGui::Combo("Probe Color", &probeColorMode, probeColorItems, 3)) {
                        ddgi->SetProbeColorMode(static_cast<uint32_t>(probeColorMode));
                    }

                    if (probeColorMode == 0) {
                        bool highlightInvalid = ddgi->GetHighlightInvalidProbes();
                        if (ImGui::Checkbox("Highlight Inside-Geo Probes", &highlightInvalid)) {
                            ddgi->SetHighlightInvalidProbes(highlightInvalid);
                        }
                    }

                    float probeRadius = ddgi->GetProbeRadius();
                    if (ImGui::SliderFloat("Probe Radius", &probeRadius, 0.015f, 0.16f, "%.3f")) {
                        ddgi->SetProbeRadius(probeRadius);
                    }

                    const Ccino::UVec3 counts = ddgi->GetProbeCounts();
                    ImGui::Text("Grid: %ux%ux%u (%u probes) | Stride: %.2f | Rays: %u",
                        counts.x, counts.y, counts.z, ddgi->GetProbeCount(),
                        ddgi->GetStride(), ddgi->GetSampleCount());
                }

                if (ImGui::CollapsingHeader("DDGI Shading & Tuning", ImGuiTreeNodeFlags_DefaultOpen)) {
                    int debugMode = static_cast<int>(ddgi->GetDebugMode());
                    const char* shadingModes[] = {
                        "Full (Direct + Indirect GI)",
                        "Indirect Diffuse GI Only",
                        "Direct Light Only",
                        "Raw Irradiance (No Albedo)"
                    };
                    if (ImGui::Combo("View Mode", &debugMode, shadingModes, 4)) {
                        ddgi->SetDebugMode(static_cast<uint32_t>(debugMode));
                    }

                    float indirectIntensity = ddgi->GetIndirectIntensity();
                    if (ImGui::SliderFloat("Indirect Intensity", &indirectIntensity, 0.0f, 3.0f, "%.2f")) {
                        ddgi->SetIndirectIntensity(indirectIntensity);
                    }

                    float hysteresis = ddgi->GetHysteresis();
                    if (ImGui::SliderFloat("Hysteresis", &hysteresis, 0.0f, 0.99f, "%.2f")) {
                        ddgi->SetHysteresis(hysteresis);
                    }

                    float normalBias = ddgi->GetNormalBias();
                    if (ImGui::SliderFloat("Normal Bias", &normalBias, 0.0f, 0.5f, "%.2f")) {
                        ddgi->SetNormalBias(normalBias);
                    }

                    float viewBias = ddgi->GetViewBias();
                    if (ImGui::SliderFloat("View Bias", &viewBias, 0.0f, 0.5f, "%.2f")) {
                        ddgi->SetViewBias(viewBias);
                    }

                    bool followCam = ddgi->GetFollowCamera();
                    if (ImGui::Checkbox("Follow Camera Volume", &followCam)) {
                        ddgi->SetFollowCamera(followCam);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Reset History")) {
                        ddgi->ResetHistory();
                    }
                }

                if (ImGui::CollapsingHeader("Dynamic Lights")) {
                    bool lightsChanged = false;
                    ImGui::Checkbox("Animate Point Light", &animatePointLight);
                    lightsChanged |= ImGui::SliderFloat3("Point Pos", &pointLightPos.x, -1.5f, 2.3f, "%.2f");
                    lightsChanged |= ImGui::SliderFloat("Point Intensity", &pointLightIntensity, 0.0f, 20.0f, "%.2f");
                    lightsChanged |= ImGui::ColorEdit3("Point Color", &pointLightColor.x);
                    lightsChanged |= ImGui::SliderFloat("Sun Intensity", &sunIntensity, 0.0f, 8.0f, "%.2f");
                    if (lightsChanged) {
                        ddgi->UpdateLights(buildLights());
                    }
                }

                ImGui::End();
            },
            .onPostFrame = [&](Ccino::FrameContext& frame) {
                frameCount = frame.frameIndex;
            },
        });

        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::cout << "Rendered " << frameCount << " frames in " << seconds << " s";
        if (seconds > 0.0) {
            std::cout << " (" << frameCount / seconds << " FPS)";
        }
        std::cout << std::endl;

        ddgi.reset();
        accumTarget.Reset();
        target.Reset();
        tlas.Reset();
        helmetBLAS.Reset();
        baseColorTexture.Reset();
        normalTexture.Reset();
        mrTexture.Reset();
        aoTexture.Reset();
        emissiveTexture.Reset();
        helmetModel.reset();
        cornellModel.reset();
        cornellBoxBLAS.Reset();
        cornellVB.Reset();
        cornellIB.Reset();
        ctx.DestroyRGBuilder("RayQueryDemo");
        ctx.Destroy();
        return 0;
    }
}

int main(int argc, char** argv) {
    uint64_t maxFrames = 0;
    bool startWithProbes = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--probes") {
            startWithProbes = true;
        } else {
            maxFrames = std::strtoull(arg.c_str(), nullptr, 10);
        }
    }
    try {
        return RunDemo(maxFrames, startWithProbes);
    } catch (const std::exception& e) {
        std::cerr << "RayQueryDemo failed: " << e.what() << "\n";
        return 1;
    }
}
