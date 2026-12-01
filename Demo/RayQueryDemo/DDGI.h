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
        uint32_t sampleCount{128};                  // 每个 Probe 每帧发射的球面光线数
        Ccino::Vec3 volumeSize{8.0f, 8.0f, 8.0f};   // 三维 Probe 网格数量 (nx, ny, nz)
        float stride{0.5f};                         // Probe 之间的世界空间间距
        float radius{0.05f};                        // Probe 尺寸
        Ccino::Vec3 volumeCenter{0.0f, 0.0f, 0.0f}; // Probe 体积中心 (followCamera == false 时生效)
        uint32_t irradianceOctSize{8};              // 辐照度八面体单 Probe 分辨率
        uint32_t depthOctSize{16};                  // 深度矩(Chebyshev)八面体单 Probe 分辨率
        float hysteresis{0.96f};                    // 时域融合历史权重 [0, 1)
        float normalBias{0.10f};                    // 采样位置沿法线偏置系数 (* stride)
        float viewBias{0.25f};                      // 采样位置沿视线偏置系数 (* stride)
        float depthSharpness{32.0f};                // 深度八面体余弦幂次锐度
        float indirectIntensity{1.0f};              // 间接漫反射强度缩放
        bool followCamera{false};                   // 是否跟随相机按 stride 步进移动 Probe 体积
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

    struct AtlasCaptureParams {
        Ccino::Vec3 volumeOrigin;
        float stride;
        Ccino::Vec3 prevVolumeOrigin;
        float maxRayDist;
        uint32_t probeCountX;
        uint32_t probeCountY;
        uint32_t probeCountZ;
        uint32_t probeCount;
        uint32_t sampleCount;
        uint32_t octSize;
        uint32_t depthOctSize;
        uint32_t meshCount;
        uint32_t lightCount;
        uint32_t seed;
        uint32_t hasPrevOct;
        float normalBias;
        float viewBias;
        float indirectIntensity;
    };

    struct BlendOctParams {
        uint32_t probeCountX;
        uint32_t probeCountY;
        uint32_t probeCountZ;
        uint32_t probeCount;
        uint32_t sampleCount;
        uint32_t octSize;
        uint32_t seed;
        uint32_t hasHistory;
        int32_t scrollDeltaX;
        int32_t scrollDeltaY;
        int32_t scrollDeltaZ;
        float hysteresis;
        float maxDistance;
        float depthSharpness;
    };

    struct BlendIrradianceParams {
        Ccino::Mat4 invViewProj;
        Ccino::Vec3 camPos;
        uint32_t width;
        Ccino::Vec3 volumeOrigin;
        uint32_t height;
        float stride;
        uint32_t probeCountX;
        uint32_t probeCountY;
        uint32_t probeCountZ;
        uint32_t octSize;
        uint32_t depthOctSize;
        float normalBias;
        float viewBias;
        float indirectIntensity;
        uint32_t debugMode; // 0: Direct+Indirect, 1: 仅间接漫反射, 2: 仅直接光, 3: 仅原始辐照度
    };

    struct DebugSphereVertex {
        Ccino::Vec3 normal;
        float pad;
    };

    struct DebugDepthSeedParams {
        uint32_t width;
        uint32_t height;
        uint32_t xray;
        uint32_t pad;
    };

    struct ProbeDebugParams {
        Ccino::Mat4 viewProj;
        Ccino::Vec3 volumeOrigin;
        float stride;
        uint32_t probeCountX;
        uint32_t probeCountY;
        uint32_t probeCountZ;
        uint32_t probeCount;
        uint32_t octSize;
        uint32_t depthOctSize;
        uint32_t sphereIndexCount;
        float probeRadius;
        float maxDistance;
        float intensity;
        uint32_t probeColorMode;   // 0: Irradiance(E/pi), 1: Depth Moments(E[d]), 2: Probe 状态(绿有效/红内部)
        uint32_t highlightInvalid; // 1: 在 Irradiance 模式下用红色高亮内部无效 Probe
    };

    struct ProbeBoundsParams {
        Ccino::Mat4 viewProj;
        Ccino::Vec3 minCorner;
        float pad0;
        Ccino::Vec3 maxCorner;
        float pad1;
        Ccino::Vec4 lineColor;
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

        // 后续会注入到 Loop 回调
        void Update(const std::function<void(DDGIContext&)>& callbackFunc);
        void ResizeGBuffer(Ccino::Context& context, Ccino::RGBuilder& builder, uint32_t width, uint32_t height);
        void UpdateLights(const std::vector<Light>& lights);

        // 1. GBuffer: 每像素发射一条主光线获取几何属性 + 对场景 Lights 计算直接光照
        void AddGBufferPass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera);
        // 2. Probe 捕获: 每个 Probe 发射旋转后的 Fibonacci 球面光线 + 多反弹间接光采样
        void AddAtlasCapturePass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, const uint64_t& frameCount);
        // 3. 八面体融合: 将 Atlas 采样融合到 Irradiance OctMap 和 Depth(Chebyshev) OctMap 并执行时域滤波
        void AddBlendOctPass(Ccino::Context& context, Ccino::RGBuilder& builder);
        // 4. 全屏 Irradiance 采样与合成: Chebyshev 可见性 + 三线性插值采样间接漫反射并合成最终 HDR 图像
        void AddBlendIrradiancePass(Ccino::Context& context, Ccino::RGBuilder& builder);
        // 5. Probe Debug 可视化: 将 GBuffer 深度写入 D32 并在 colorTarget 上绘制 3D Probe 球体与体积边界线框
        void AddProbeDebugPass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, RID colorTargetRID);
        // 便捷入口: 按顺序注册完整 DDGI 4 个计算 Pass
        void AddAllPasses(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, const uint64_t& frameCount);

        // 运行时调参与状态控制
        void ResetHistory() { m_historyResetRequested = true; }
        void SetVolumeCenter(const Ccino::Vec3& center) { m_volumeCenter = center; m_historyResetRequested = true; }
        void SetFollowCamera(bool follow) { if (m_followCamera != follow) { m_followCamera = follow; m_historyResetRequested = true; } }
        void SetHysteresis(float h) { m_hysteresis = h; }
        void SetNormalBias(float bias) { m_normalBias = bias; }
        void SetViewBias(float bias) { m_viewBias = bias; }
        void SetDepthSharpness(float sharpness) { m_depthSharpness = sharpness; }
        void SetIndirectIntensity(float intensity) { m_indirectIntensity = intensity; }
        void SetDebugMode(uint32_t mode) { m_debugMode = mode; }

        void SetShowProbes(bool show) { m_showProbes = show; }
        void SetShowProbeBounds(bool show) { m_showProbeBounds = show; }
        void SetProbeDebugXRay(bool xray) { m_probeDebugXRay = xray; }
        void SetProbeColorMode(uint32_t mode) { m_probeColorMode = mode; }
        void SetHighlightInvalidProbes(bool highlight) { m_highlightInvalidProbes = highlight; }
        void SetProbeRadius(float radius) { m_radius = radius; }

        const Ccino::Vec3& GetVolumeCenter() const { return m_volumeCenter; }
        const Ccino::Vec3& GetVolumeOrigin() const { return m_volumeOrigin; }
        Ccino::UVec3 GetProbeCounts() const { return Ccino::UVec3(m_probeCountX, m_probeCountY, m_probeCountZ); }
        uint32_t GetProbeCount() const { return m_probeCount; }
        uint32_t GetSampleCount() const { return m_sampleCount; }
        float GetStride() const { return m_stride; }
        float GetProbeRadius() const { return m_radius; }
        float GetHysteresis() const { return m_hysteresis; }
        float GetNormalBias() const { return m_normalBias; }
        float GetViewBias() const { return m_viewBias; }
        float GetDepthSharpness() const { return m_depthSharpness; }
        float GetIndirectIntensity() const { return m_indirectIntensity; }
        uint32_t GetDebugMode() const { return m_debugMode; }
        bool GetFollowCamera() const { return m_followCamera; }
        bool GetShowProbes() const { return m_showProbes; }
        bool GetShowProbeBounds() const { return m_showProbeBounds; }
        bool GetProbeDebugXRay() const { return m_probeDebugXRay; }
        uint32_t GetProbeColorMode() const { return m_probeColorMode; }
        bool GetHighlightInvalidProbes() const { return m_highlightInvalidProbes; }

        const GBuffer& GetGBuffer() const { return m_gbuffer; }
        RID GetGBufferNormalRID() const { return m_gbufferNormalRID; }
        RID GetGBufferAlbedoRID() const { return m_gbufferAlbedoRID; }
        RID GetGBufferDirectLightRID() const { return m_gbufferDirectLightRID; }
        RID GetGBufferDepthRID() const { return m_gbufferDepthRID; }

        const Ccino::Ref<Ccino::Texture2D>& GetIrradianceOutput() const { return m_irradianceOutput; }
        const Ccino::Ref<Ccino::Texture2D>& GetLitOutput() const { return m_litOutput; }
        RID GetIrradianceOutputRID() const { return m_irradianceOutputRID; }
        RID GetLitOutputRID() const { return m_litOutputRID; }
        RID GetCurrentOctMapRID() const { return m_octMapRID[m_currentFrameCount % 2u]; }
        RID GetCurrentDepthOctMapRID() const { return m_depthOctMapRID[m_currentFrameCount % 2u]; }

    private:
        void BuildSceneGPUResources(Ccino::Context& context, const Scene& scene);
        void CreateGBufferTextures(Ccino::Context& context, uint32_t width, uint32_t height);
        void CreateOutputTextures(Ccino::Context& context, uint32_t width, uint32_t height);
        void CreateDebugSphereMesh(Ccino::Context& context);
        void RegisterExternalResources(Ccino::RGBuilder& builder);
        void UpdateVolumeState(const Ccino::Vec3& camPos, uint64_t frameCount);

        Ccino::Vec3 m_cameraPos{};
        Ccino::Mat4 m_invViewProj{1.0f};
        Ccino::Vec3 m_volumeSize{};   // 三维 Probe 数量 (nx, ny, nz)
        Ccino::Vec3 m_volumeCenter{}; // 静态模式下的体积中心
        Ccino::Vec3 m_volumeOrigin{};
        Ccino::Vec3 m_prevVolumeOrigin{};
        Ccino::IVec3 m_prevGridCell{};
        Ccino::IVec3 m_scrollDelta{};
        uint32_t m_probeCountX{1u};
        uint32_t m_probeCountY{1u};
        uint32_t m_probeCountZ{1u};
        uint32_t m_probeCount{1u};
        float m_stride{0.5f};   // Probe 之间的距离
        float m_radius{0.05f};  // Probe 的尺寸

        // 运行时参数与帧状态
        float m_hysteresis{0.96f};
        float m_normalBias{0.10f};
        float m_viewBias{0.25f};
        float m_depthSharpness{32.0f};
        float m_indirectIntensity{1.0f};
        uint32_t m_debugMode{0u};
        bool m_showProbes{false};
        bool m_showProbeBounds{false};
        bool m_probeDebugXRay{false};
        uint32_t m_probeColorMode{0u};
        bool m_highlightInvalidProbes{true};
        bool m_followCamera{false};
        bool m_hasVolumeState{false};
        bool m_hasHistory{true};
        bool m_historyResetRequested{false};
        uint64_t m_lastUpdatedFrame{0u};
        uint64_t m_currentFrameCount{0u};

        // Scene (Models 展平后的 GPU 数据 + TLAS + Lights)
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

        // GBuffer & 输出纹理
        GBuffer m_gbuffer{};
        Ccino::Ref<Ccino::Texture2D> m_irradianceOutput; // 间接漫反射 GI 输出 (RGBA16_Float)
        Ccino::Ref<Ccino::Texture2D> m_litOutput;        // 直接光 + 间接光完整线性 HDR 输出 (RGBA16_Float)
        Ccino::Ref<Ccino::Texture2D> m_debugDepth;       // Probe Debug 深度缓冲 (D32_Float)

        // Probe Debug 单位球体网格
        Ccino::Ref<Ccino::Buffer> m_debugSphereVB;
        Ccino::Ref<Ccino::Buffer> m_debugSphereIB;
        uint32_t m_debugSphereIndexCount{0u};

        // Probe
        std::array<Ccino::Ref<Ccino::Buffer>, 2> m_atlas; // ping-pong
        uint32_t m_sampleCount{128u};                     // 每个 Probe Sample 的数量

        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_octMaps;      // 辐照度八面体图 (ping-pong)
        std::array<Ccino::Ref<Ccino::Texture2D>, 2> m_depthOctMaps; // 深度矩八面体图 (ping-pong, r=mean(d), g=mean(d^2))
        uint32_t m_octSize{8u};
        uint32_t m_depthOctSize{16u};

        // RenderGraph 外部资源句柄 (在首次绑定到 builder 时注册)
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

        RID m_irradianceOutputRID = RID::Invalid();
        RID m_litOutputRID = RID::Invalid();
        RID m_debugDepthRID = RID::Invalid();
        RID m_debugSphereVBRID = RID::Invalid();
        RID m_debugSphereIBRID = RID::Invalid();

        std::array<RID, 2> m_atlasRIDs{RID::Invalid(), RID::Invalid()};
        std::array<RID, 2> m_octMapRID{RID::Invalid(), RID::Invalid()};
        std::array<RID, 2> m_depthOctMapRID{RID::Invalid(), RID::Invalid()};
    };
}
