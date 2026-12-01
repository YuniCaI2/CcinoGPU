#pragma once
#include "AccelerationStructure.h"
#include "Buffer.h"
#include "CcinoContext.h"
#include "Demo/Common/Camera.h"
#include "Demo/RayQueryDemo/LoadModel.h"
#include "RenderGraph.h"
#include "Texture2D.h"
#include "Utils/CcinoType.h"
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace DDGI {
    inline constexpr uint32_t kMaxSceneTextures = 16u;

    enum class LightType : uint32_t {
        Directional = 0u,
        Point = 1u,
    };

    // GPU/CPU 通用光源结构 (scalar 布局无填充)
    struct Light {
        Ccino::Vec3 positionOrDir{0.55f, 0.72f, -0.42f}; // Directional: 指向光源方向; Point: 世界坐标
        uint32_t type{static_cast<uint32_t>(LightType::Directional)};
        Ccino::Vec3 radiance{3.2f, 2.9f, 2.5f};          // 辐射亮度 (颜色 * 强度)
        float range{100.0f};                             // Directional: 最大阴影距离; Point: 衰减范围
    };

    // 场景中的模型实例 (复用 LoadModel.h 中的 Model)
    struct ModelInstance {
        const Model* model = nullptr;
        Ccino::Mat4 transform{1.0f};
    };

    // 场景描述: Models + TLAS + Lights
    struct Scene {
        std::vector<ModelInstance> models;
        Ccino::Ref<Ccino::TLAS> tlas; // 若为空, DDGIContext 会根据 models 自动构建 TLAS
        std::vector<Light> lights;
    };

    // 展平后的场景统一顶点 (32B, scalar 布局无填充)
    struct SceneVertex {
        Ccino::Vec3 position{};
        float u{};
        Ccino::Vec3 normal{};
        float v{};
    };

    struct IndexElem {
        uint32_t value{};
    };

    // 每个 TLAS Instance (customIndex) 对应的网格与材质元数据
    struct MeshInstanceGPU {
        Ccino::Mat4 worldMat{1.0f};
        Ccino::Mat4 normalMat{1.0f};
        uint32_t vertexOffset{};
        uint32_t indexOffset{};
        uint32_t hasNormal{};
        uint32_t hasTexcoord{};
        Ccino::Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
        Ccino::Vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
        float roughnessFactor{1.0f};
        float metallicFactor{1.0f};
        int32_t baseColorTexSlot{-1};
        int32_t normalTexSlot{-1};
        int32_t mrTexSlot{-1};
        int32_t emissiveTexSlot{-1};
    };

    struct DDGIContextCreateInfo {
        Scene scene{};
        uint32_t gbufferWidth{960};
        uint32_t gbufferHeight{600};
        uint32_t sampleCount{}; //每个Probe Sample 的数量
        Ccino::Vec3 volumeSize{}; //x, y, z
        float stride{}; //Probe 之间的距离
        float radius{}; //Probe 的尺寸
    };

    struct ProbeRadiance {
        float r;
        float g;
        float b;
        float distance;
        float distanceSqure;
    };

    struct GBufferParams {
        Ccino::Mat4 viewProj;
        Ccino::Mat4 invViewProj;
        Ccino::Vec3 camPos;
        uint32_t width;
        uint32_t height;
        uint32_t meshCount;
        uint32_t lightCount;
    };

    struct GBuffer {
        uint32_t width{};
        uint32_t height{};

        // xyz: WorldNormal (已归一化), w: roughness (RGBA16_Float)
        Ccino::Ref<Ccino::Texture2D> normal;
        // rgb: 线性 BaseColor (Albedo), a: metallic (RGBA8_UNorm)
        Ccino::Ref<Ccino::Texture2D> albedo;
        // rgb: 直接光照 + 自发光 (未命中时为天空颜色), a: 1.0 命中几何体 / 0.0 天空 (RGBA16_Float)
        Ccino::Ref<Ccino::Texture2D> directLight;
        // r: NDC Depth [0, 1] (未命中为 1.0f), 配合 invViewProj 重建 WorldPosition (R32_Float)
        Ccino::Ref<Ccino::Texture2D> depth;
    };

    class DDGIContext {
    public:
        DDGIContext(Ccino::Context& context, const DDGIContextCreateInfo& createInfo);

        //后续会注入到Loop回调
        void Update(const std::function<void(DDGIContext&)>& callbackFunc);
        void ResizeGBuffer(Ccino::Context& context, Ccino::RGBuilder& builder, uint32_t width, uint32_t height);
        void UpdateLights(const std::vector<Light>& lights);

        //GBuffer: 每像素发射一条主光线获取几何属性 + 对场景 Lights 计算直接光照
        void AddGBufferPass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera);
        //Probe 捕获
        void AddAtlasCapturePass(Ccino::Context& context, Ccino::RGBuilder& builder);

        void AddBlendOctPass(Ccino::Context& context, Ccino::RGBuilder& builder);
        //Irradiance 获得
        void AddBlendIrradiancePass(Ccino::Context& context, Ccino::RGBuilder& builder);

        const GBuffer& GetGBuffer() const { return m_gbuffer; }
        RID GetGBufferNormalRID() const { return m_gbufferNormalRID; }
        RID GetGBufferAlbedoRID() const { return m_gbufferAlbedoRID; }
        RID GetGBufferDirectLightRID() const { return m_gbufferDirectLightRID; }
        RID GetGBufferDepthRID() const { return m_gbufferDepthRID; }

    private:
        void BuildSceneGPUResources(Ccino::Context& context, const Scene& scene);
        void CreateGBufferTextures(Ccino::Context& context, uint32_t width, uint32_t height);
        void RegisterExternalResources(Ccino::RGBuilder& builder);

        Ccino::Vec3 m_cameraPos{};
        Ccino::Vec3 m_volumeSize{}; //x, y, z
        float m_stride{}; //Probe 之间的距离
        float m_radius{}; //Probe 的尺寸

        //Scene (Models 展平后的 GPU 数据 + TLAS + Lights)
        Ccino::Ref<Ccino::TLAS> m_tlas;
        std::vector<Ccino::Ref<Ccino::BLAS>> m_ownedBLASes; // 仅当自动构建 TLAS 时持有 BLAS 生命周期
        Ccino::Ref<Ccino::Buffer> m_sceneVertexBuffer;
        Ccino::Ref<Ccino::Buffer> m_sceneIndexBuffer;
        Ccino::Ref<Ccino::Buffer> m_sceneMeshBuffer;
        Ccino::Ref<Ccino::Buffer> m_lightBuffer;
        uint32_t m_meshCount{};
        uint32_t m_lightCount{};
        uint32_t m_lightCapacity{};
        uint32_t m_sceneTextureCount{};
        std::array<Ccino::Ref<Ccino::Texture2D>, kMaxSceneTextures> m_sceneTextures;

        //GBuffer
        GBuffer m_gbuffer{};

        //Probe
        std::array<Ccino::Ref<Ccino::Buffer>, 2> m_atlas; //ping-pong
        uint32_t m_sampleCount{}; //每个Probe Sample 的数量

        Ccino::Ref<Ccino::Texture2D> m_octMap;
        uint32_t m_octSize {8};

        //RenderGraph 外部资源句柄 (在首次绑定到 builder 时注册)
        Ccino::RGBuilder* m_registeredBuilder = nullptr;
        RID m_tlasRID = RID::Invalid();
        RID m_sceneVBRID = RID::Invalid();
        RID m_sceneIBRID = RID::Invalid();
        RID m_sceneMeshRID = RID::Invalid();
        RID m_lightRID = RID::Invalid();
        std::array<RID, kMaxSceneTextures> m_sceneTexRIDs{};

        RID m_gbufferNormalRID = RID::Invalid();
        RID m_gbufferAlbedoRID = RID::Invalid();
        RID m_gbufferDirectLightRID = RID::Invalid();
        RID m_gbufferDepthRID = RID::Invalid();

        std::array<RID, 2> m_atlasRIDs{RID::Invalid(), RID::Invalid()};
        RID m_octMapRID = RID::Invalid();
    };
}
