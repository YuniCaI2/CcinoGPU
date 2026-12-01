#include "Demo/RayQueryDemo/DDGI.h"
#include "Utils/CcinoType.h"
#include "Demo/RayQueryDemo/Material.h"
#include "Demo/RayQueryDemo/PathTracing.h"
#include "Buffer.h"
#include "CcinoContext.h"
#include "Demo/Common/Camera.h"
#include "RHI/Context.h"
#include "RG/BasicPasses/FullScreenPass.h"
#include "RenderGraph.h"
#include "ShaderStruct/ShaderCommon.h"
#include "Texture2D.h"
#include "Viewer.h"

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

    Ccino::Mat3 FibonacciSphereRotation(uint32_t seed) {
        static constexpr float TWO_PI = 6.283185307f;
        uint32_t rngState = PBR::PCGHash(seed);
        float u1 = PBR::NextRand(rngState);
        float u2 = PBR::NextRand(rngState);
        float u3 = PBR::NextRand(rngState);

        // Shoemake (1992) 均匀随机四元数 -> SO(3) 旋转矩阵
        float s1 = Ccino::Sqrt(Ccino::Max(0.0f, 1.0f - u1));
        float s2 = Ccino::Sqrt(Ccino::Max(0.0f, u1));
        float theta1 = TWO_PI * u2;
        float theta2 = TWO_PI * u3;

        float x = s1 * Ccino::Sin(theta1);
        float y = s1 * Ccino::Cos(theta1);
        float z = s2 * Ccino::Sin(theta2);
        float w = s2 * Ccino::Cos(theta2);

        float xx = x * x;
        float yy = y * y;
        float zz = z * z;
        float xy = x * y;
        float xz = x * z;
        float yz = y * z;
        float wx = w * x;
        float wy = w * y;
        float wz = w * z;

        return Ccino::Mat3(
            Ccino::Vec3(1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz),        2.0f * (xz - wy)),
            Ccino::Vec3(2.0f * (xy - wz),        1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx)),
            Ccino::Vec3(2.0f * (xz + wy),        2.0f * (yz - wx),        1.0f - 2.0f * (xx + yy))
        );
    }

    //单位球
    Ccino::Vec3 FibonacciSphere(uint32_t i, uint32_t n) {
        static constexpr float GOLDEN_ANGLE = 2.399963229f;
        float z = 1.0f - (2.0f * float(i) + 1.0f) / float(n);
        float r = Ccino::Sqrt(Ccino::Max(0.0f, 1.0f - z * z));
        float phi = GOLDEN_ANGLE * float(i);
        return Ccino::Vec3(r * Ccino::Cos(phi), r * Ccino::Sin(phi), z);
    }

    Ccino::Vec3 FibonacciSphere(uint32_t i, uint32_t n, uint32_t seed) {
        return FibonacciSphereRotation(seed) * FibonacciSphere(i, n);
    }

    uint32_t FibonacciSphereInverse(Ccino::Vec3 vec, uint32_t n) {
        static constexpr float GOLDEN_ANGLE = 2.399963229f; // 2 * PI * (1 - 1 / PHI)
        static constexpr float PI           = 3.141592654f;
        static constexpr float TWO_PI       = 6.283185307f;
        static constexpr float PHI          = 1.618033989f;
        static constexpr float INV_PHI      = 0.618033989f; // PHI - 1
        static constexpr float SQRT5        = 2.236067978f;
        static constexpr float LOG2_PHI2    = 1.388483827f; // log2(PHI + 1)

        if (n <= 1u) {
            return 0u;
        }

        Ccino::Vec3 p = Ccino::Normalize(vec);
        float fn = float(n);
        float m = 1.0f - 1.0f / fn;

        // 正向使用 GOLDEN_ANGLE = 2*PI*(1 - 1/PHI) ≡ -2*PI/PHI (mod 2*PI), 与标准 Keinert 论文旋向相反, 故对 y 取负
        float phi = Ccino::Min(Ccino::Atan(-p.y, p.x), PI);
        float cosTheta = p.z;

        float k = Ccino::Max(
            2.0f,
            Ccino::Floor(Ccino::Log2(fn * PI * SQRT5 * Ccino::Max(1.0f - cosTheta * cosTheta, 1e-6f)) / LOG2_PHI2)
        );
        float Fk = Ccino::Pow(PHI, k) / SQRT5;
        Ccino::Vec2 F(Ccino::Round(Fk), Ccino::Round(Fk * PHI));

        Ccino::Vec2 ka = (2.0f / fn) * F;
        Ccino::Vec2 kb = TWO_PI * (Ccino::Fract((F + Ccino::Vec2(1.0f)) * INV_PHI) - Ccino::Vec2(INV_PHI));

        float invDet = 1.0f / (ka.y * kb.x - ka.x * kb.y);
        Ccino::Mat2 invB(ka.y * invDet, -ka.x * invDet, kb.y * invDet, -kb.x * invDet);
        Ccino::Vec2 c = Ccino::Floor(invB * Ccino::Vec2(phi, cosTheta - m));

        float bestDot = -2.0f;
        uint32_t bestIdx = 0u;

        for (int s = 0; s < 4; ++s) {
            Ccino::Vec2 uv(float(s % 2), float(s / 2));
            float j = Ccino::Clamp(Ccino::Round(Ccino::Dot(F, c + uv)), 0.0f, fn - 1.0f);

            float cz = 1.0f - (2.0f * j + 1.0f) / fn;
            float cr = Ccino::Sqrt(Ccino::Max(0.0f, 1.0f - cz * cz));
            float cphi = GOLDEN_ANGLE * j;
            Ccino::Vec3 cand(cr * Ccino::Cos(cphi), cr * Ccino::Sin(cphi), cz);

            float d = Ccino::Dot(cand, p);
            if (d > bestDot) {
                bestDot = d;
                bestIdx = uint32_t(j);
            }
        }

        return bestIdx;
    }

    uint32_t FibonacciSphereInverse(Ccino::Vec3 vec, uint32_t n, uint32_t seed) {
        Ccino::Mat3 rot = FibonacciSphereRotation(seed);
        return FibonacciSphereInverse(Ccino::Transpose(rot) * vec, n);
    }

    // 八面体方向编码: 单位法线 -> [0, 1]^2
    Ccino::Vec2 OctEncode(Ccino::Vec3 n) {
        float l1 = Ccino::Abs(n.x) + Ccino::Abs(n.y) + Ccino::Abs(n.z);
        n = n / Ccino::Max(l1, 1e-6f);
        if (n.z < 0.0f) {
            float sx = n.x >= 0.0f ? 1.0f : -1.0f;
            float sy = n.y >= 0.0f ? 1.0f : -1.0f;
            float ox = (1.0f - Ccino::Abs(n.y)) * sx;
            float oy = (1.0f - Ccino::Abs(n.x)) * sy;
            n.x = ox;
            n.y = oy;
        }
        return Ccino::Vec2(n.x, n.y) * 0.5f + Ccino::Vec2(0.5f, 0.5f);
    }

    // 八面体方向解码: [0, 1]^2 -> 单位法线
    Ccino::Vec3 OctDecode(Ccino::Vec2 uv) {
        Ccino::Vec2 f = uv * 2.0f - Ccino::Vec2(1.0f, 1.0f);
        Ccino::Vec3 n(f.x, f.y, 1.0f - Ccino::Abs(f.x) - Ccino::Abs(f.y));
        float t = Ccino::Max(-n.z, 0.0f);
        n.x = n.x + (n.x >= 0.0f ? -t : t);
        n.y = n.y + (n.y >= 0.0f ? -t : t);
        return Ccino::Normalize(n);
    }

    // 八面体瓦片边缘无缝折叠 (无需 1 像素 border gutter 即可在边缘/角点精确双线性采样)
    Ccino::IVec2 WrapOctTexel(Ccino::IVec2 coord, int octSize) {
        int last = octSize - 1;
        bool outX = (coord.x < 0 || coord.x >= octSize);
        bool outY = (coord.y < 0 || coord.y >= octSize);
        if (outX && outY) {
            int rx = coord.x < 0 ? last : 0;
            int ry = coord.y < 0 ? last : 0;
            return Ccino::IVec2(rx, ry);
        }
        if (outX) {
            int rx = coord.x < 0 ? 0 : last;
            int ry = Ccino::Clamp(last - coord.y, 0, last);
            return Ccino::IVec2(rx, ry);
        }
        if (outY) {
            int rx = Ccino::Clamp(last - coord.x, 0, last);
            int ry = coord.y < 0 ? 0 : last;
            return Ccino::IVec2(rx, ry);
        }
        return coord;
    }

    // 计算单个 Probe 的 DDGI 综合权重 (平滑背面权重 * Chebyshev 可见性 * 平滑有效标志 * 压缩阈值 * 三线性权重)
    float ComputeDDGIProbeWeight(
        Ccino::Vec3 worldPos,
        Ccino::Vec3 biasedPos,
        Ccino::Vec3 normal,
        Ccino::Vec3 probePos,
        float meanDist,
        float meanDistSq,
        float irrValid,
        float trilinear)
    {
        // 1. 平滑背面权重 (基于未偏置世界坐标, 抑制墙体背面 Probe 漏光)
        Ccino::Vec3 toProbeUnbiased = probePos - worldPos;
        float toProbeUnbiasedLen = Ccino::Length(toProbeUnbiased);
        Ccino::Vec3 dirToProbeUnbiased = toProbeUnbiasedLen > 1e-5f ? (toProbeUnbiased / toProbeUnbiasedLen) : normal;
        float backfaceTerm = Ccino::Max(0.0001f, (Ccino::Dot(dirToProbeUnbiased, normal) + 1.0f) * 0.5f);
        float weight = backfaceTerm * backfaceTerm + 0.2f;

        // 2. Chebyshev 可见性测试 (比较偏置点到 Probe 的距离与深度矩 E[d], E[d^2])
        float distToBiased = Ccino::Length(biasedPos - probePos);
        if (distToBiased > meanDist) {
            // 保留最小方差下界, 避免平面掠射或深度矩微抖引起 Chebyshev 硬阶跃方块
            float variance = Ccino::Max(Ccino::Abs(meanDistSq - meanDist * meanDist), 0.0004f);
            float diff = distToBiased - meanDist;
            float chebyshev = variance / (variance + diff * diff);
            chebyshev = Ccino::Max(chebyshev * chebyshev * chebyshev, 0.0f);
            weight = weight * Ccino::Max(chebyshev, 0.001f);
        }

        // 3. 平滑 Probe 有效性 (irrValid 已经过时域平滑, 避免二值跳变闪烁)
        float validSmooth = Ccino::Clamp(irrValid, 0.0f, 1.0f);
        weight = weight * Ccino::Mix(0.001f, 1.0f, validSmooth * validSmooth);

        // 4. 低权重压缩 (Majercik 2019 crush threshold) + 三线性权重
        weight = Ccino::Max(0.000001f, weight);
        float crushThreshold = 0.2f;
        if (weight < crushThreshold) {
            weight = weight * (weight * weight) * (1.0f / (crushThreshold * crushThreshold));
        }
        return weight * trilinear;
    }

    // Irradiance 感知伽马编解码 (Majercik 2019 / RTXGI: OctMap 中以 gamma=5 存储以抑制萤火虫和明暗块状接缝)
    Ccino::Vec3 EncodeIrradianceGamma(Ccino::Vec3 linearIrr) {
        Ccino::Vec3 c = Ccino::Max(linearIrr, Ccino::Vec3(0.0f, 0.0f, 0.0f));
        return Ccino::Vec3(
            Ccino::Pow(c.x, 0.2f),
            Ccino::Pow(c.y, 0.2f),
            Ccino::Pow(c.z, 0.2f));
    }

    Ccino::Vec3 DecodeIrradianceHalfGamma(Ccino::Vec3 encodedIrr) {
        // 从 gamma=5 解码到 sqrt(linear) 空间 (pow 2.5), 供 8 探针三线性插值后再平方回线性空间
        Ccino::Vec3 c = Ccino::Max(encodedIrr, Ccino::Vec3(0.0f, 0.0f, 0.0f));
        return Ccino::Vec3(
            Ccino::Pow(c.x, 2.5f),
            Ccino::Pow(c.y, 2.5f),
            Ccino::Pow(c.z, 2.5f));
    }

    Ccino::Vec3 DecodeIrradianceLinear(Ccino::Vec3 encodedIrr) {
        Ccino::Vec3 c = Ccino::Max(encodedIrr, Ccino::Vec3(0.0f, 0.0f, 0.0f));
        Ccino::Vec3 c2 = c * c;
        return c2 * c2 * c; // c^5
    }
}

namespace DDGI {
    DDGIContext::DDGIContext(Ccino::Context& context, const DDGIContextCreateInfo& createInfo) {
        m_sampleCount = std::max(createInfo.sampleCount, 1u);
        m_probeCountX = std::max(static_cast<uint32_t>(createInfo.volumeSize.x), 1u);
        m_probeCountY = std::max(static_cast<uint32_t>(createInfo.volumeSize.y), 1u);
        m_probeCountZ = std::max(static_cast<uint32_t>(createInfo.volumeSize.z), 1u);
        m_probeCount  = m_probeCountX * m_probeCountY * m_probeCountZ;
        m_volumeSize  = Ccino::Vec3(float(m_probeCountX), float(m_probeCountY), float(m_probeCountZ));
        m_volumeCenter = createInfo.volumeCenter;
        m_stride = std::max(createInfo.stride, 0.001f);
        m_radius = createInfo.radius;
        m_octSize = std::max(createInfo.irradianceOctSize, 2u);
        m_depthOctSize = std::max(createInfo.depthOctSize, 2u);
        m_hysteresis = std::clamp(createInfo.hysteresis, 0.0f, 0.999f);
        m_normalBias = createInfo.normalBias;
        m_viewBias = createInfo.viewBias;
        m_depthSharpness = std::max(createInfo.depthSharpness, 1.0f);
        m_indirectIntensity = std::max(createInfo.indirectIntensity, 0.0f);
        m_followCamera = createInfo.followCamera;
        m_sceneTexRIDs.fill(RID::Invalid());

        // 初始化默认体积原点
        const Ccino::Vec3 halfExtent = 0.5f * Ccino::Vec3(
            float(m_probeCountX - 1u),
            float(m_probeCountY - 1u),
            float(m_probeCountZ - 1u)) * m_stride;
        m_volumeOrigin = m_volumeCenter - halfExtent;
        m_prevVolumeOrigin = m_volumeOrigin;

        // 构建场景 GPU 数据 (Models 展平几何与材质 + TLAS + Lights)
        BuildSceneGPUResources(context, createInfo.scene);

        // Create Atlas (ping-pong)
        Ccino::Buffer::CreateArgs altasCreateInfo{};
        altasCreateInfo.hostAccess = Ccino::RHI::HostAccess::None;
        altasCreateInfo.size = static_cast<uint32_t>(m_probeCount * m_sampleCount * sizeof(ProbeRadiance));
        altasCreateInfo.usage = Ccino::BufferUsage::Storage;
        for (auto& buffer : m_atlas) {
            buffer = context.CreateBuffer(altasCreateInfo);
        }

        // Create Irradiance OctMap (ping-pong)
        Ccino::Texture2D::CreateArgs octMapCreateInfo{};
        octMapCreateInfo.format = Ccino::TextureFormat::RGBA16_Float;
        octMapCreateInfo.mipLevels = 1;
        octMapCreateInfo.usage = Ccino::TextureUsage::Sampled | Ccino::TextureUsage::Storage;
        octMapCreateInfo.width = m_octSize * m_probeCountX * m_probeCountY;
        octMapCreateInfo.height = m_octSize * m_probeCountZ;
        m_octMaps[0] = context.CreateTexture2D(octMapCreateInfo);
        m_octMaps[1] = context.CreateTexture2D(octMapCreateInfo);

        // Create Depth/Visibility Moments OctMap (ping-pong, r=mean(d), g=mean(d^2))
        Ccino::Texture2D::CreateArgs depthOctCreateInfo{};
        depthOctCreateInfo.format = Ccino::TextureFormat::RGBA16_Float;
        depthOctCreateInfo.mipLevels = 1;
        depthOctCreateInfo.usage = Ccino::TextureUsage::Sampled | Ccino::TextureUsage::Storage;
        depthOctCreateInfo.width = m_depthOctSize * m_probeCountX * m_probeCountY;
        depthOctCreateInfo.height = m_depthOctSize * m_probeCountZ;
        m_depthOctMaps[0] = context.CreateTexture2D(depthOctCreateInfo);
        m_depthOctMaps[1] = context.CreateTexture2D(depthOctCreateInfo);

        // Create GBuffer & DDGI Output Textures & Debug Sphere Mesh
        const uint32_t gbWidth = std::max(createInfo.gbufferWidth, 1u);
        const uint32_t gbHeight = std::max(createInfo.gbufferHeight, 1u);
        CreateGBufferTextures(context, gbWidth, gbHeight);
        CreateOutputTextures(context, gbWidth, gbHeight);
        CreateDebugSphereMesh(context);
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

    void DDGIContext::CreateOutputTextures(Ccino::Context& context, uint32_t width, uint32_t height) {
        const Ccino::TextureUsage outputUsage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::Sampled;

        m_irradianceOutput = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA16_Float,
            .usage = outputUsage,
        });

        m_litOutput = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA16_Float,
            .usage = outputUsage,
        });

        m_debugDepth = context.CreateTexture2D({
            .width = width,
            .height = height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::D32_Float,
            .usage = Ccino::TextureUsage::DepthAttachment,
        });
    }

    void DDGIContext::CreateDebugSphereMesh(Ccino::Context& context) {
        constexpr uint32_t kSlices = 14u;
        constexpr uint32_t kStacks = 10u;
        constexpr float kPi = 3.14159265359f;

        std::vector<DebugSphereVertex> vertices;
        vertices.reserve((kStacks + 1u) * (kSlices + 1u));
        for (uint32_t st = 0u; st <= kStacks; ++st) {
            const float phi = kPi * static_cast<float>(st) / static_cast<float>(kStacks);
            const float sinPhi = std::sin(phi);
            const float cosPhi = std::cos(phi);
            for (uint32_t sl = 0u; sl <= kSlices; ++sl) {
                const float theta = 2.0f * kPi * static_cast<float>(sl) / static_cast<float>(kSlices);
                Ccino::Vec3 n(sinPhi * std::cos(theta), cosPhi, sinPhi * std::sin(theta));
                vertices.push_back(DebugSphereVertex{.normal = glm::normalize(n), .pad = 0.0f});
            }
        }

        std::vector<IndexElem> indices;
        indices.reserve(kStacks * kSlices * 6u);
        auto pushTriOutward = [&](uint32_t i0, uint32_t i1, uint32_t i2) {
            const Ccino::Vec3 p0 = vertices[i0].normal;
            const Ccino::Vec3 p1 = vertices[i1].normal;
            const Ccino::Vec3 p2 = vertices[i2].normal;
            const Ccino::Vec3 triN = glm::cross(p1 - p0, p2 - p0);
            if (glm::dot(triN, p0 + p1 + p2) < 0.0f) {
                std::swap(i1, i2);
            }
            indices.push_back(IndexElem{i0});
            indices.push_back(IndexElem{i1});
            indices.push_back(IndexElem{i2});
        };

        const uint32_t ring = kSlices + 1u;
        for (uint32_t st = 0u; st < kStacks; ++st) {
            for (uint32_t sl = 0u; sl < kSlices; ++sl) {
                const uint32_t a = st * ring + sl;
                const uint32_t b = (st + 1u) * ring + sl;
                const uint32_t c = (st + 1u) * ring + (sl + 1u);
                const uint32_t d = st * ring + (sl + 1u);
                if (st > 0u) {
                    pushTriOutward(a, b, d);
                }
                if (st + 1u < kStacks) {
                    pushTriOutward(d, b, c);
                }
            }
        }

        m_debugSphereIndexCount = static_cast<uint32_t>(indices.size());
        m_debugSphereVB = context.CreateBuffer({
            .size = static_cast<uint32_t>(vertices.size() * sizeof(DebugSphereVertex)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        m_debugSphereVB->Copy(vertices.data());
        m_debugSphereVB->Flush();

        m_debugSphereIB = context.CreateBuffer({
            .size = static_cast<uint32_t>(indices.size() * sizeof(IndexElem)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        m_debugSphereIB->Copy(indices.data());
        m_debugSphereIB->Flush();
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

        m_irradianceOutputRID = builder.CreateExternalTexture2D(m_irradianceOutput);
        m_litOutputRID = builder.CreateExternalTexture2D(m_litOutput);
        m_debugDepthRID = builder.CreateExternalTexture2D(m_debugDepth);
        m_debugSphereVBRID = builder.CreateExternalBuffer(m_debugSphereVB);
        m_debugSphereIBRID = builder.CreateExternalBuffer(m_debugSphereIB);

        m_atlasRIDs[0] = builder.CreateExternalBuffer(m_atlas[0]);
        m_atlasRIDs[1] = builder.CreateExternalBuffer(m_atlas[1]);
        m_octMapRID[0] = builder.CreateExternalTexture2D(m_octMaps[0]);
        m_octMapRID[1] = builder.CreateExternalTexture2D(m_octMaps[1]);
        m_depthOctMapRID[0] = builder.CreateExternalTexture2D(m_depthOctMaps[0]);
        m_depthOctMapRID[1] = builder.CreateExternalTexture2D(m_depthOctMaps[1]);
    }

    void DDGIContext::ResizeGBuffer(Ccino::Context& context, Ccino::RGBuilder& builder, uint32_t width, uint32_t height) {
        if (width == 0 || height == 0 || (width == m_gbuffer.width && height == m_gbuffer.height)) {
            return;
        }
        CreateGBufferTextures(context, width, height);
        CreateOutputTextures(context, width, height);
        if (m_registeredBuilder == &builder) {
            builder.UpdateExternalTexture2D(m_gbufferNormalRID, m_gbuffer.normal);
            builder.UpdateExternalTexture2D(m_gbufferAlbedoRID, m_gbuffer.albedo);
            builder.UpdateExternalTexture2D(m_gbufferDirectLightRID, m_gbuffer.directLight);
            builder.UpdateExternalTexture2D(m_gbufferDepthRID, m_gbuffer.depth);
            builder.UpdateExternalTexture2D(m_irradianceOutputRID, m_irradianceOutput);
            builder.UpdateExternalTexture2D(m_litOutputRID, m_litOutput);
            builder.UpdateExternalTexture2D(m_debugDepthRID, m_debugDepth);
        }
    }

    void DDGIContext::UpdateVolumeState(const Ccino::Vec3& camPos, uint64_t frameCount) {
        const Ccino::Vec3 halfExtent = 0.5f * Ccino::Vec3(
            float(m_probeCountX - 1u),
            float(m_probeCountY - 1u),
            float(m_probeCountZ - 1u)) * m_stride;

        Ccino::IVec3 gridCell(0, 0, 0);
        Ccino::Vec3 center = m_volumeCenter;
        if (m_followCamera) {
            Ccino::Vec3 cellF = Ccino::Floor(camPos / m_stride);
            gridCell = Ccino::IVec3(int(cellF.x), int(cellF.y), int(cellF.z));
            center = cellF * m_stride;
        }
        const Ccino::Vec3 newOrigin = center - halfExtent;

        if (!m_hasVolumeState) {
            m_volumeOrigin = newOrigin;
            m_prevVolumeOrigin = newOrigin;
            m_prevGridCell = gridCell;
            m_scrollDelta = Ccino::IVec3(0, 0, 0);
            m_hasHistory = false;
            m_historyResetRequested = false;
            m_hasVolumeState = true;
            m_lastUpdatedFrame = frameCount;
        } else if (frameCount != m_lastUpdatedFrame) {
            m_prevVolumeOrigin = m_volumeOrigin;
            m_volumeOrigin = newOrigin;
            m_scrollDelta = m_followCamera ? (gridCell - m_prevGridCell) : Ccino::IVec3(0, 0, 0);
            m_prevGridCell = gridCell;
            m_hasHistory = !m_historyResetRequested;
            m_historyResetRequested = false;
            m_lastUpdatedFrame = frameCount;
        }

        m_currentFrameCount = frameCount;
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
            m_invViewProj = params.invViewProj;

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

    void DDGIContext::AddAtlasCapturePass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, const uint64_t& frameCount) {
        (void)context;
        RegisterExternalResources(builder);

        builder.AddPass<"AtlasCapturePass">([this, &camera, &frameCount](Ccino::RGBuilder& rg, RID& pass) {
            m_cameraPos = camera.Position();
            UpdateVolumeState(m_cameraPos, frameCount);

            const uint32_t currSlot = static_cast<uint32_t>(m_currentFrameCount % 2u);
            const uint32_t prevSlot = 1u - currSlot;

            const AtlasCaptureParams params{
                .volumeOrigin      = m_volumeOrigin,
                .stride            = m_stride,
                .prevVolumeOrigin  = m_prevVolumeOrigin,
                .maxRayDist        = 100.0f,
                .probeCountX       = m_probeCountX,
                .probeCountY       = m_probeCountY,
                .probeCountZ       = m_probeCountZ,
                .probeCount        = m_probeCount,
                .sampleCount       = m_sampleCount,
                .octSize           = m_octSize,
                .depthOctSize      = m_depthOctSize,
                .meshCount         = m_meshCount,
                .lightCount        = m_lightCount,
                .seed              = static_cast<uint32_t>(m_currentFrameCount),
                .hasPrevOct        = m_hasHistory ? 1u : 0u,
                .normalBias        = m_normalBias,
                .viewBias          = m_viewBias,
                .indirectIntensity = m_indirectIntensity,
            };

            // 计算工作组: x 为 sampleIdx, y 为展平后的 probeIdx
            const Ccino::WorkGroupSize workGroupSize{
                (params.sampleCount + 7u) / 8u,
                (params.probeCount + 7u) / 8u,
                1u
            };

            auto atlasBuffer     = rg.Write<ProbeRadiance>(m_atlasRIDs[currSlot], pass);
            auto lastOctMap      = rg.LoadUAV<Ccino::ViewType::Float>(m_octMapRID[prevSlot], pass);
            auto lastDepthOctMap = rg.LoadUAV<Ccino::ViewType::Float>(m_depthOctMapRID[prevSlot], pass);
            auto sceneAS         = rg.ReadAS(m_tlasRID, pass);
            auto vb              = rg.Read<SceneVertex>(m_sceneVBRID, pass);
            auto ib              = rg.Read<IndexElem>(m_sceneIBRID, pass);
            auto meshes          = rg.Read<MeshInstanceGPU>(m_sceneMeshRID, pass);
            auto lights          = rg.Read<Light>(m_lightRID, pass);

            std::array<Ccino::Viewer<TextureAccessFlagBits::Sampled, Ccino::ViewType::Float>, kMaxSceneTextures> sceneTextures{};
            for (uint32_t i = 0; i < m_sceneTextureCount; ++i) {
                if (m_sceneTexRIDs[i]) {
                    sceneTextures[i] = rg.Sample<Ccino::ViewType::Float>(m_sceneTexRIDs[i], pass);
                }
            }

            rg.AddCS<Ccino::ThreadGroupSize{8, 8, 1}, "AtlasRayTracing">(
                [atlasBuffer, lastOctMap, lastDepthOctMap, sceneAS, vb, ib, meshes, lights, sceneTextures, params]() {
                uint32_t sampleIdx = Ccino::ComputeGlobalID.x;
                uint32_t probeIdx  = Ccino::ComputeGlobalID.y;
                if (sampleIdx >= params.sampleCount || probeIdx >= params.probeCount) {
                    return;
                }

                // 1. 计算当前 Probe 世界坐标与带随机旋转的球面采样方向
                uint32_t px = probeIdx % params.probeCountX;
                uint32_t py = (probeIdx / params.probeCountX) % params.probeCountY;
                uint32_t pz = probeIdx / (params.probeCountX * params.probeCountY);
                Ccino::Vec3 rayOrigin = params.volumeOrigin
                    + Ccino::Vec3(float(px), float(py), float(pz)) * params.stride;

                uint32_t currentSeed = PBR::PCGHash(params.seed * 26699u + probeIdx + 17u);
                Ccino::Vec3 sampleVec = FibonacciSphere(sampleIdx, params.sampleCount, currentSeed);

                uint32_t atlasIdx = probeIdx * params.sampleCount + sampleIdx;

                // 2. 从 Probe 中心发射球面采样光线
                Ccino::RayQueryEXT rq;
                Ccino::RayQueryInitializeEXT(
                    rq, sceneAS,
                    Ccino::RayFlagsOpaqueEXT, 0xFFu,
                    rayOrigin, 0.001f, sampleVec, params.maxRayDist);
                while (Ccino::RayQueryProceedEXT(rq)) {
                }

                // 未命中几何体: 记录天空环境光与最大距离
                if (Ccino::RayQueryGetIntersectionTypeEXT(rq, true) != Ccino::RayQueryCommittedIntersectionTriangleEXT) {
                    Ccino::Vec3 skyCol = PBR::EvalPathTracingSky(sampleVec);
                    ProbeRadiance outMiss;
                    outMiss.r = skyCol.x;
                    outMiss.g = skyCol.y;
                    outMiss.b = skyCol.z;
                    outMiss.distance = params.maxRayDist;
                    outMiss.distanceSqure = params.maxRayDist * params.maxRayDist;
                    atlasBuffer[atlasIdx] = outMiss;
                    return;
                }

                float hitT = Ccino::RayQueryGetIntersectionTEXT(rq, true);
                Ccino::Vec2 bary = Ccino::RayQueryGetIntersectionBarycentricsEXT(rq, true);
                uint32_t instId = static_cast<uint32_t>(Ccino::RayQueryGetIntersectionInstanceCustomIndexEXT(rq, true));
                uint32_t primId = static_cast<uint32_t>(Ccino::RayQueryGetIntersectionPrimitiveIndexEXT(rq, true));

                Ccino::Vec3 hitPos = rayOrigin + sampleVec * hitT;
                Ccino::Vec3 V = Ccino::Normalize(-sampleVec);

                // 3. 解析交点几何与 PBR 材质 (同时检测背面命中)
                PBR::Surface surface;
                surface.normal    = V;
                surface.albedo    = Ccino::Vec3(0.5f, 0.5f, 0.5f);
                surface.roughness = 0.65f;
                surface.metallic  = 0.0f;
                surface.ao        = 1.0f;
                surface.emissive  = Ccino::Vec3(0.0f, 0.0f, 0.0f);
                bool hitBackface = false;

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
                    Ccino::Vec3 Ngeom = Ccino::Normalize(Ccino::Cross(e1World, e2World));

                    // 若几何法线与光线同向, 说明 Probe 位于封闭几何内部并击中背面
                    if (Ccino::Dot(Ngeom, sampleVec) > 0.0f) {
                        hitBackface = true;
                    }

                    Ccino::Vec2 t0(v0.u, v0.v);
                    Ccino::Vec2 t1(v1.u, v1.v);
                    Ccino::Vec2 t2(v2.u, v2.v);
                    Ccino::Vec2 texUV = t0 * b0 + t1 * b1 + t2 * b2;

                    Ccino::Vec3 Ninterp = Ngeom;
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

                // DDGI 背面命中: 辐射亮度清零, 写入负距离 (-0.2 * hitT) 供后续融合阶段抑制内部泄漏
                if (hitBackface) {
                    float backDist = -0.2f * hitT;
                    ProbeRadiance outBack;
                    outBack.r = 0.0f;
                    outBack.g = 0.0f;
                    outBack.b = 0.0f;
                    outBack.distance = backDist;
                    outBack.distanceSqure = backDist * backDist;
                    atlasBuffer[atlasIdx] = outBack;
                    return;
                }

                // 4. 计算交点直接光照 (自发光 + 场景 Lights 阴影光线)
                Ccino::Vec3 radiance = surface.emissive;
                for (uint32_t li = 0u; li < params.lightCount; ++li) {
                    Light light = lights[li];
                    Ccino::Vec3 L(0.0f, 1.0f, 0.0f);
                    Ccino::Vec3 rad = light.radiance;
                    float maxDist = light.range;

                    if (light.type == 0u) {
                        L = Ccino::Normalize(light.positionOrDir);
                    } else {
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
                        radiance = radiance + PBR::EvalDirectCookTorrance(surface, V, L, rad);
                    }
                }

                // 5. 多反弹间接漫反射: 使用上一帧 Irradiance + Depth OctMap (含 Chebyshev 可见性)
                if (params.hasPrevOct != 0u) {
                    Ccino::Vec3 biasedPos = hitPos + (surface.normal * params.normalBias + V * params.viewBias) * params.stride;
                    Ccino::Vec3 gridPos = (biasedPos - params.prevVolumeOrigin) / params.stride;
                    Ccino::Vec3 baseF = Ccino::Floor(gridPos);
                    Ccino::Vec3 alpha = Ccino::Clamp(gridPos - baseF, Ccino::Vec3(0.0f, 0.0f, 0.0f), Ccino::Vec3(1.0f, 1.0f, 1.0f));

                    // 法线对应的 Irradiance 八面体双线性坐标 (对 8 个角点复用)
                    int irrOctN = int(params.octSize);
                    Ccino::Vec2 irrTexCoord = OctEncode(surface.normal) * float(params.octSize) - Ccino::Vec2(0.5f, 0.5f);
                    Ccino::IVec2 irrBase = Ccino::IVec2(int(Ccino::Floor(irrTexCoord.x)), int(Ccino::Floor(irrTexCoord.y)));
                    Ccino::Vec2 irrFrac = irrTexCoord - Ccino::Vec2(float(irrBase.x), float(irrBase.y));
                    Ccino::IVec2 irrC00 = WrapOctTexel(irrBase + Ccino::IVec2(0, 0), irrOctN);
                    Ccino::IVec2 irrC10 = WrapOctTexel(irrBase + Ccino::IVec2(1, 0), irrOctN);
                    Ccino::IVec2 irrC01 = WrapOctTexel(irrBase + Ccino::IVec2(0, 1), irrOctN);
                    Ccino::IVec2 irrC11 = WrapOctTexel(irrBase + Ccino::IVec2(1, 1), irrOctN);

                    int depthOctN = int(params.depthOctSize);
                    Ccino::Vec3 sumIrradiance(0.0f, 0.0f, 0.0f);
                    float sumWeight = 0.0f;

                    for (uint32_t corner = 0u; corner < 8u; ++corner) {
                        uint32_t ox = corner & 1u;
                        uint32_t oy = (corner >> 1u) & 1u;
                        uint32_t oz = (corner >> 2u) & 1u;

                        int ix = Ccino::Clamp(int(baseF.x) + int(ox), 0, int(params.probeCountX) - 1);
                        int iy = Ccino::Clamp(int(baseF.y) + int(oy), 0, int(params.probeCountY) - 1);
                        int iz = Ccino::Clamp(int(baseF.z) + int(oz), 0, int(params.probeCountZ) - 1);

                        float wx = ox != 0u ? alpha.x : (1.0f - alpha.x);
                        float wy = oy != 0u ? alpha.y : (1.0f - alpha.y);
                        float wz = oz != 0u ? alpha.z : (1.0f - alpha.z);
                        float trilinear = wx * wy * wz;

                        Ccino::Vec3 probePos = params.prevVolumeOrigin + Ccino::Vec3(float(ix), float(iy), float(iz)) * params.stride;
                        Ccino::Vec3 probeToBiased = biasedPos - probePos;
                        float distToBiased = Ccino::Length(probeToBiased);
                        Ccino::Vec3 dirFromProbe = distToBiased > 1e-5f ? (probeToBiased / distToBiased) : -surface.normal;

                        // 采样 Depth Moments 八面体瓦片 (r=E[d], g=E[d^2])
                        Ccino::Vec2 depTexCoord = OctEncode(dirFromProbe) * float(params.depthOctSize) - Ccino::Vec2(0.5f, 0.5f);
                        Ccino::IVec2 depBase = Ccino::IVec2(int(Ccino::Floor(depTexCoord.x)), int(Ccino::Floor(depTexCoord.y)));
                        Ccino::Vec2 depFrac = depTexCoord - Ccino::Vec2(float(depBase.x), float(depBase.y));
                        Ccino::IVec2 depC00 = WrapOctTexel(depBase + Ccino::IVec2(0, 0), depthOctN);
                        Ccino::IVec2 depC10 = WrapOctTexel(depBase + Ccino::IVec2(1, 0), depthOctN);
                        Ccino::IVec2 depC01 = WrapOctTexel(depBase + Ccino::IVec2(0, 1), depthOctN);
                        Ccino::IVec2 depC11 = WrapOctTexel(depBase + Ccino::IVec2(1, 1), depthOctN);

                        int depTileX = (ix + iy * int(params.probeCountX)) * depthOctN;
                        int depTileY = iz * depthOctN;
                        Ccino::Vec4 d00 = lastDepthOctMap.Load(Ccino::IVec2(depTileX + depC00.x, depTileY + depC00.y));
                        Ccino::Vec4 d10 = lastDepthOctMap.Load(Ccino::IVec2(depTileX + depC10.x, depTileY + depC10.y));
                        Ccino::Vec4 d01 = lastDepthOctMap.Load(Ccino::IVec2(depTileX + depC01.x, depTileY + depC01.y));
                        Ccino::Vec4 d11 = lastDepthOctMap.Load(Ccino::IVec2(depTileX + depC11.x, depTileY + depC11.y));
                        Ccino::Vec4 moments = Ccino::Mix(Ccino::Mix(d00, d10, depFrac.x), Ccino::Mix(d01, d11, depFrac.x), depFrac.y);

                        // 采样 Irradiance 八面体瓦片
                        int irrTileX = (ix + iy * int(params.probeCountX)) * irrOctN;
                        int irrTileY = iz * irrOctN;
                        Ccino::Vec4 s00 = lastOctMap.Load(Ccino::IVec2(irrTileX + irrC00.x, irrTileY + irrC00.y));
                        Ccino::Vec4 s10 = lastOctMap.Load(Ccino::IVec2(irrTileX + irrC10.x, irrTileY + irrC10.y));
                        Ccino::Vec4 s01 = lastOctMap.Load(Ccino::IVec2(irrTileX + irrC01.x, irrTileY + irrC01.y));
                        Ccino::Vec4 s11 = lastOctMap.Load(Ccino::IVec2(irrTileX + irrC11.x, irrTileY + irrC11.y));
                        Ccino::Vec4 irrSample = Ccino::Mix(Ccino::Mix(s00, s10, irrFrac.x), Ccino::Mix(s01, s11, irrFrac.x), irrFrac.y);

                        float weight = ComputeDDGIProbeWeight(
                            hitPos, biasedPos, surface.normal, probePos,
                            moments.x, moments.y, irrSample.w, trilinear);
                        Ccino::Vec3 irrSqrt = DecodeIrradianceHalfGamma(Ccino::Vec3(irrSample.x, irrSample.y, irrSample.z));
                        sumIrradiance = sumIrradiance + irrSqrt * weight;
                        sumWeight += weight;
                    }

                    Ccino::Vec3 indirectIrrSqrt = sumWeight > 1e-6f
                        ? (sumIrradiance / sumWeight)
                        : Ccino::Vec3(0.0f, 0.0f, 0.0f);
                    Ccino::Vec3 indirectIrr = indirectIrrSqrt * indirectIrrSqrt;

                    float NdotV = Ccino::Max(Ccino::Dot(surface.normal, V), 0.0001f);
                    Ccino::Vec3 F0 = Ccino::Mix(Ccino::Vec3(0.04f, 0.04f, 0.04f), surface.albedo, surface.metallic);
                    Ccino::Vec3 F = PBR::FresnelSchlickRoughness(NdotV, F0, surface.roughness);
                    Ccino::Vec3 kD = (Ccino::Vec3(1.0f, 1.0f, 1.0f) - F) * (1.0f - surface.metallic);
                    radiance = radiance + kD * surface.albedo * indirectIrr * params.indirectIntensity;
                }

                // NaN 防护与温和萤火虫抑制
                if (Ccino::IsNan(radiance.x) || Ccino::IsNan(radiance.y) || Ccino::IsNan(radiance.z)) {
                    radiance = Ccino::Vec3(0.0f, 0.0f, 0.0f);
                }
                radiance = Ccino::Min(radiance, Ccino::Vec3(32.0f, 32.0f, 32.0f));

                // 6. 写入当前帧 Atlas 缓冲 (radiance + hitDistance + hitDistance^2)
                ProbeRadiance outHit;
                outHit.r = radiance.x;
                outHit.g = radiance.y;
                outHit.b = radiance.z;
                outHit.distance = hitT;
                outHit.distanceSqure = hitT * hitT;
                atlasBuffer[atlasIdx] = outHit;
            }, workGroupSize);
        });
    }

    void DDGIContext::AddBlendOctPass(Ccino::Context& context, Ccino::RGBuilder& builder) {
        (void)context;
        RegisterExternalResources(builder);

        // Pass 3a: 融合本帧 Probe 射线结果到 Irradiance OctMap (余弦加权平均 E(N)/pi + 时域自适应滤波)
        builder.AddPass<"DDGIBlendOctPass">([this](Ccino::RGBuilder& rg, RID& pass) {
            const uint32_t currSlot = static_cast<uint32_t>(m_currentFrameCount % 2u);
            const uint32_t prevSlot = 1u - currSlot;

            const BlendOctParams params{
                .probeCountX    = m_probeCountX,
                .probeCountY    = m_probeCountY,
                .probeCountZ    = m_probeCountZ,
                .probeCount     = m_probeCount,
                .sampleCount    = m_sampleCount,
                .octSize        = m_octSize,
                .seed           = static_cast<uint32_t>(m_currentFrameCount),
                .hasHistory     = m_hasHistory ? 1u : 0u,
                .scrollDeltaX   = m_scrollDelta.x,
                .scrollDeltaY   = m_scrollDelta.y,
                .scrollDeltaZ   = m_scrollDelta.z,
                .hysteresis     = m_hysteresis,
                .maxDistance    = m_stride * 2.6f,
                .depthSharpness = m_depthSharpness,
            };

            const uint32_t texWidth  = params.octSize * params.probeCountX * params.probeCountY;
            const uint32_t texHeight = params.octSize * params.probeCountZ;
            const Ccino::WorkGroupSize workGroupSize{
                (texWidth + 7u) / 8u,
                (texHeight + 7u) / 8u,
                1u
            };

            auto atlasBuffer = rg.Read<ProbeRadiance>(m_atlasRIDs[currSlot], pass);
            auto prevOctMap  = rg.LoadUAV<Ccino::ViewType::Float>(m_octMapRID[prevSlot], pass);
            auto currOctMap  = rg.StoreUAV<Ccino::ViewType::Float>(m_octMapRID[currSlot], pass);

            rg.AddCS<Ccino::ThreadGroupSize{8, 8, 1}, "BlendIrradianceOct">(
                [atlasBuffer, prevOctMap, currOctMap, params]() {
                uint32_t gx = Ccino::ComputeGlobalID.x;
                uint32_t gy = Ccino::ComputeGlobalID.y;
                uint32_t texW = params.octSize * params.probeCountX * params.probeCountY;
                uint32_t texH = params.octSize * params.probeCountZ;
                if (gx >= texW || gy >= texH) {
                    return;
                }

                uint32_t tx = gx % params.octSize;
                uint32_t ty = gy % params.octSize;
                uint32_t xyIdx = gx / params.octSize;
                uint32_t px = xyIdx % params.probeCountX;
                uint32_t py = xyIdx / params.probeCountX;
                uint32_t pz = gy / params.octSize;
                uint32_t probeIdx = px + py * params.probeCountX + pz * params.probeCountX * params.probeCountY;

                Ccino::Vec2 uv(
                    (float(tx) + 0.5f) / float(params.octSize),
                    (float(ty) + 0.5f) / float(params.octSize));
                Ccino::Vec3 texelDir = OctDecode(uv);

                // 与 AtlasCapturePass 使用完全一致的旋转矩阵 (每个纹素只算一次 Mat3)
                uint32_t currentSeed = PBR::PCGHash(params.seed * 26699u + probeIdx + 17u);
                Ccino::Mat3 rot = FibonacciSphereRotation(currentSeed);

                Ccino::Vec3 sumRadiance(0.0f, 0.0f, 0.0f);
                float sumWeight = 0.0f;
                uint32_t backfaceCount = 0u;
                uint32_t baseOffset = probeIdx * params.sampleCount;

                for (uint32_t i = 0u; i < params.sampleCount; ++i) {
                    ProbeRadiance raySample = atlasBuffer[baseOffset + i];
                    if (raySample.distance < 0.0f) {
                        ++backfaceCount;
                        continue;
                    }
                    Ccino::Vec3 rayDir = rot * FibonacciSphere(i, params.sampleCount);
                    float w = Ccino::Max(0.0f, Ccino::Dot(texelDir, rayDir));
                    if (w > 1e-5f) {
                        sumRadiance = sumRadiance + Ccino::Vec3(raySample.r, raySample.g, raySample.b) * w;
                        sumWeight += w;
                    }
                }

                // 平滑有效性标志 (背面占比 15%~35% 线性过渡, 后续再做时域 EMA 避免边界二值跳变闪烁)
                float backfaceRatio = float(backfaceCount) / float(Ccino::Max(params.sampleCount, 1u));
                float currValid = Ccino::Clamp((0.35f - backfaceRatio) / 0.20f, 0.0f, 1.0f);
                Ccino::Vec3 currIrr = sumWeight > 1e-5f
                    ? (sumRadiance / sumWeight)
                    : Ccino::Vec3(0.0f, 0.0f, 0.0f);

                // 转入 gamma=5 感知空间做时域融合 (抑制萤火虫跳变与明暗交界块状接缝)
                Ccino::Vec3 currEnc = EncodeIrradianceGamma(currIrr);
                Ccino::Vec3 prevEnc = currEnc;
                float prevValid = currValid;
                float h = params.hysteresis;
                if (params.hasHistory == 0u) {
                    h = 0.0f;
                } else {
                    int prevPx = int(px) + params.scrollDeltaX;
                    int prevPy = int(py) + params.scrollDeltaY;
                    int prevPz = int(pz) + params.scrollDeltaZ;
                    if (prevPx < 0 || prevPx >= int(params.probeCountX) ||
                        prevPy < 0 || prevPy >= int(params.probeCountY) ||
                        prevPz < 0 || prevPz >= int(params.probeCountZ)) {
                        h = 0.0f;
                    } else {
                        int prevTileX = (prevPx + prevPy * int(params.probeCountX)) * int(params.octSize);
                        int prevTileY = prevPz * int(params.octSize);
                        Ccino::Vec4 prevSample = prevOctMap.Load(Ccino::IVec2(prevTileX + int(tx), prevTileY + int(ty)));
                        prevEnc = Ccino::Vec3(prevSample.x, prevSample.y, prevSample.z);
                        prevValid = prevSample.w;

                        // 在感知空间比较变化幅度 (RTXGI changeThreshold / brightnessThreshold)
                        Ccino::Vec3 diff = currEnc - prevEnc;
                        Ccino::Vec3 absDiff = Ccino::Abs(diff);
                        float maxDiff = Ccino::Max(absDiff.x, Ccino::Max(absDiff.y, absDiff.z));
                        if (maxDiff > 0.25f) {
                            // 真正的动态光照剧变 (感知空间 >0.25 约对应线性 >3x 变化), 适度降低滞后加快响应
                            h = Ccino::Max(0.0f, h - 0.15f);
                        } else if (maxDiff > 0.12f) {
                            // 静态/缓变场景下的单帧蒙特卡洛尖峰限幅, 防止萤火虫引起闪烁
                            float scale = 0.12f / maxDiff;
                            currEnc = prevEnc + diff * scale;
                        }
                    }
                }

                Ccino::Vec3 blendedEnc = Ccino::Mix(currEnc, prevEnc, h);
                float blendedValid = Ccino::Mix(currValid, prevValid, h);
                if (Ccino::IsNan(blendedEnc.x) || Ccino::IsNan(blendedEnc.y) || Ccino::IsNan(blendedEnc.z)) {
                    blendedEnc = Ccino::Vec3(0.0f, 0.0f, 0.0f);
                }

                currOctMap.Store(Ccino::IVec2(int(gx), int(gy)), Ccino::Vec4(blendedEnc, blendedValid));
            }, workGroupSize);
        });

        // Pass 3b: 融合本帧 Probe 射线距离到 Depth Moments OctMap (r=E[d], g=E[d^2], 供 Chebyshev 可见性测试)
        builder.AddPass<"DDGIBlendDepthOctPass">([this](Ccino::RGBuilder& rg, RID& pass) {
            const uint32_t currSlot = static_cast<uint32_t>(m_currentFrameCount % 2u);
            const uint32_t prevSlot = 1u - currSlot;

            const BlendOctParams params{
                .probeCountX    = m_probeCountX,
                .probeCountY    = m_probeCountY,
                .probeCountZ    = m_probeCountZ,
                .probeCount     = m_probeCount,
                .sampleCount    = m_sampleCount,
                .octSize        = m_depthOctSize,
                .seed           = static_cast<uint32_t>(m_currentFrameCount),
                .hasHistory     = m_hasHistory ? 1u : 0u,
                .scrollDeltaX   = m_scrollDelta.x,
                .scrollDeltaY   = m_scrollDelta.y,
                .scrollDeltaZ   = m_scrollDelta.z,
                .hysteresis     = m_hysteresis,
                .maxDistance    = m_stride * 2.6f,
                .depthSharpness = m_depthSharpness,
            };

            const uint32_t texWidth  = params.octSize * params.probeCountX * params.probeCountY;
            const uint32_t texHeight = params.octSize * params.probeCountZ;
            const Ccino::WorkGroupSize workGroupSize{
                (texWidth + 7u) / 8u,
                (texHeight + 7u) / 8u,
                1u
            };

            auto atlasBuffer     = rg.Read<ProbeRadiance>(m_atlasRIDs[currSlot], pass);
            auto prevDepthOctMap = rg.LoadUAV<Ccino::ViewType::Float>(m_depthOctMapRID[prevSlot], pass);
            auto currDepthOctMap = rg.StoreUAV<Ccino::ViewType::Float>(m_depthOctMapRID[currSlot], pass);

            rg.AddCS<Ccino::ThreadGroupSize{8, 8, 1}, "BlendDepthOct">(
                [atlasBuffer, prevDepthOctMap, currDepthOctMap, params]() {
                uint32_t gx = Ccino::ComputeGlobalID.x;
                uint32_t gy = Ccino::ComputeGlobalID.y;
                uint32_t texW = params.octSize * params.probeCountX * params.probeCountY;
                uint32_t texH = params.octSize * params.probeCountZ;
                if (gx >= texW || gy >= texH) {
                    return;
                }

                uint32_t tx = gx % params.octSize;
                uint32_t ty = gy % params.octSize;
                uint32_t xyIdx = gx / params.octSize;
                uint32_t px = xyIdx % params.probeCountX;
                uint32_t py = xyIdx / params.probeCountX;
                uint32_t pz = gy / params.octSize;
                uint32_t probeIdx = px + py * params.probeCountX + pz * params.probeCountX * params.probeCountY;

                Ccino::Vec2 uv(
                    (float(tx) + 0.5f) / float(params.octSize),
                    (float(ty) + 0.5f) / float(params.octSize));
                Ccino::Vec3 texelDir = OctDecode(uv);

                uint32_t currentSeed = PBR::PCGHash(params.seed * 26699u + probeIdx + 17u);
                Ccino::Mat3 rot = FibonacciSphereRotation(currentSeed);

                float sumDist = 0.0f;
                float sumDistSq = 0.0f;
                float sumWeight = 0.0f;
                float fallbackDist = params.maxDistance;
                float bestDot = -2.0f;
                uint32_t baseOffset = probeIdx * params.sampleCount;

                for (uint32_t i = 0u; i < params.sampleCount; ++i) {
                    ProbeRadiance raySample = atlasBuffer[baseOffset + i];
                    Ccino::Vec3 rayDir = rot * FibonacciSphere(i, params.sampleCount);
                    float d = Ccino::Min(Ccino::Abs(raySample.distance), params.maxDistance);

                    float cosAng = Ccino::Dot(texelDir, rayDir);
                    if (cosAng > bestDot) {
                        bestDot = cosAng;
                        fallbackDist = d;
                    }
                    if (cosAng > 0.0f) {
                        float w = Ccino::Pow(cosAng, params.depthSharpness);
                        sumDist += d * w;
                        sumDistSq += (d * d) * w;
                        sumWeight += w;
                    }
                }

                float currDist = sumWeight > 1e-6f ? (sumDist / sumWeight) : fallbackDist;
                float currDistSq = sumWeight > 1e-6f ? (sumDistSq / sumWeight) : (fallbackDist * fallbackDist);

                float prevDist = currDist;
                float prevDistSq = currDistSq;
                float h = params.hysteresis;
                if (params.hasHistory == 0u) {
                    h = 0.0f;
                } else {
                    int prevPx = int(px) + params.scrollDeltaX;
                    int prevPy = int(py) + params.scrollDeltaY;
                    int prevPz = int(pz) + params.scrollDeltaZ;
                    if (prevPx < 0 || prevPx >= int(params.probeCountX) ||
                        prevPy < 0 || prevPy >= int(params.probeCountY) ||
                        prevPz < 0 || prevPz >= int(params.probeCountZ)) {
                        h = 0.0f;
                    } else {
                        int prevTileX = (prevPx + prevPy * int(params.probeCountX)) * int(params.octSize);
                        int prevTileY = prevPz * int(params.octSize);
                        Ccino::Vec4 prevSample = prevDepthOctMap.Load(Ccino::IVec2(prevTileX + int(tx), prevTileY + int(ty)));
                        prevDist = prevSample.x;
                        prevDistSq = prevSample.y;
                    }
                }

                float blendedDist = Ccino::Mix(currDist, prevDist, h);
                float blendedDistSq = Ccino::Mix(currDistSq, prevDistSq, h);
                if (Ccino::IsNan(blendedDist) || Ccino::IsNan(blendedDistSq)) {
                    blendedDist = params.maxDistance;
                    blendedDistSq = params.maxDistance * params.maxDistance;
                }
                blendedDistSq = Ccino::Max(blendedDistSq, blendedDist * blendedDist);

                currDepthOctMap.Store(Ccino::IVec2(int(gx), int(gy)), Ccino::Vec4(blendedDist, blendedDistSq, 0.0f, 1.0f));
            }, workGroupSize);
        });
    }

    void DDGIContext::AddBlendIrradiancePass(Ccino::Context& context, Ccino::RGBuilder& builder) {
        (void)context;
        RegisterExternalResources(builder);

        builder.AddPass<"DDGIBlendIrradiancePass">([this](Ccino::RGBuilder& rg, RID& pass) {
            const uint32_t currSlot = static_cast<uint32_t>(m_currentFrameCount % 2u);

            const BlendIrradianceParams params{
                .invViewProj       = m_invViewProj,
                .camPos            = m_cameraPos,
                .width             = m_gbuffer.width,
                .volumeOrigin      = m_volumeOrigin,
                .height            = m_gbuffer.height,
                .stride            = m_stride,
                .probeCountX       = m_probeCountX,
                .probeCountY       = m_probeCountY,
                .probeCountZ       = m_probeCountZ,
                .octSize           = m_octSize,
                .depthOctSize      = m_depthOctSize,
                .normalBias        = m_normalBias,
                .viewBias          = m_viewBias,
                .indirectIntensity = m_indirectIntensity,
                .debugMode         = m_debugMode,
            };

            const Ccino::WorkGroupSize workGroupSize{
                (params.width + 7u) / 8u,
                (params.height + 7u) / 8u,
                1u
            };

            auto inNormal        = rg.LoadUAV<Ccino::ViewType::Float>(m_gbufferNormalRID, pass);
            auto inAlbedo        = rg.LoadUAV<Ccino::ViewType::Float>(m_gbufferAlbedoRID, pass);
            auto inDirectLight   = rg.LoadUAV<Ccino::ViewType::Float>(m_gbufferDirectLightRID, pass);
            auto inDepth         = rg.LoadUAV<Ccino::ViewType::Float>(m_gbufferDepthRID, pass);
            auto currOctMap      = rg.LoadUAV<Ccino::ViewType::Float>(m_octMapRID[currSlot], pass);
            auto currDepthOctMap = rg.LoadUAV<Ccino::ViewType::Float>(m_depthOctMapRID[currSlot], pass);
            auto outIrradiance   = rg.StoreUAV<Ccino::ViewType::Float>(m_irradianceOutputRID, pass);
            auto outLit          = rg.StoreUAV<Ccino::ViewType::Float>(m_litOutputRID, pass);

            rg.AddCS<Ccino::ThreadGroupSize{8, 8, 1}, "BlendIrradiance">(
                [inNormal, inAlbedo, inDirectLight, inDepth, currOctMap, currDepthOctMap, outIrradiance, outLit, params]() {
                uint32_t px = Ccino::ComputeGlobalID.x;
                uint32_t py = Ccino::ComputeGlobalID.y;
                if (px >= params.width || py >= params.height) {
                    return;
                }

                Ccino::IVec2 coord = Ccino::IVec2(int(px), int(py));
                Ccino::Vec4 normalRough = inNormal.Load(coord);
                Ccino::Vec4 albedoMetal = inAlbedo.Load(coord);
                Ccino::Vec4 directData  = inDirectLight.Load(coord);

                // 天空像素 (a < 0.5): 间接光为 0, 直接输出天空颜色
                if (directData.w < 0.5f) {
                    outIrradiance.Store(coord, Ccino::Vec4(0.0f, 0.0f, 0.0f, 0.0f));
                    outLit.Store(coord, Ccino::Vec4(directData.x, directData.y, directData.z, 1.0f));
                    return;
                }

                // 1. 由 GBuffer NDC 深度与 invViewProj 重建世界空间交点
                Ccino::Vec2 uv(
                    (float(px) + 0.5f) / float(params.width),
                    (float(py) + 0.5f) / float(params.height));
                Ccino::Vec2 ndc(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f);
                float ndcDepth = inDepth.Load(coord).x;
                Ccino::Vec4 worldH = params.invViewProj * Ccino::Vec4(ndc.x, ndc.y, ndcDepth, 1.0f);
                Ccino::Vec3 worldPos = Ccino::Vec3(worldH.x, worldH.y, worldH.z) / worldH.w;

                Ccino::Vec3 N = Ccino::Normalize(Ccino::Vec3(normalRough.x, normalRough.y, normalRough.z));
                float roughness = normalRough.w;
                Ccino::Vec3 albedo(albedoMetal.x, albedoMetal.y, albedoMetal.z);
                float metallic = albedoMetal.w;
                Ccino::Vec3 directLight(directData.x, directData.y, directData.z);

                Ccino::Vec3 V = Ccino::Normalize(params.camPos - worldPos);
                float NdotV = Ccino::Max(Ccino::Dot(N, V), 0.0001f);

                // 2. 使用 Chebyshev 可见性 + 平滑背面权重 + 三线性插值查询 DDGI 间接辐照度 E(N)/pi
                Ccino::Vec3 biasedPos = worldPos + (N * params.normalBias + V * params.viewBias) * params.stride;
                Ccino::Vec3 gridPos = (biasedPos - params.volumeOrigin) / params.stride;
                Ccino::Vec3 baseF = Ccino::Floor(gridPos);
                Ccino::Vec3 alpha = Ccino::Clamp(gridPos - baseF, Ccino::Vec3(0.0f, 0.0f, 0.0f), Ccino::Vec3(1.0f, 1.0f, 1.0f));

                int irrOctN = int(params.octSize);
                Ccino::Vec2 irrTexCoord = OctEncode(N) * float(params.octSize) - Ccino::Vec2(0.5f, 0.5f);
                Ccino::IVec2 irrBase = Ccino::IVec2(int(Ccino::Floor(irrTexCoord.x)), int(Ccino::Floor(irrTexCoord.y)));
                Ccino::Vec2 irrFrac = irrTexCoord - Ccino::Vec2(float(irrBase.x), float(irrBase.y));
                Ccino::IVec2 irrC00 = WrapOctTexel(irrBase + Ccino::IVec2(0, 0), irrOctN);
                Ccino::IVec2 irrC10 = WrapOctTexel(irrBase + Ccino::IVec2(1, 0), irrOctN);
                Ccino::IVec2 irrC01 = WrapOctTexel(irrBase + Ccino::IVec2(0, 1), irrOctN);
                Ccino::IVec2 irrC11 = WrapOctTexel(irrBase + Ccino::IVec2(1, 1), irrOctN);

                int depthOctN = int(params.depthOctSize);
                Ccino::Vec3 sumIrradiance(0.0f, 0.0f, 0.0f);
                float sumWeight = 0.0f;

                for (uint32_t corner = 0u; corner < 8u; ++corner) {
                    uint32_t ox = corner & 1u;
                    uint32_t oy = (corner >> 1u) & 1u;
                    uint32_t oz = (corner >> 2u) & 1u;

                    int ix = Ccino::Clamp(int(baseF.x) + int(ox), 0, int(params.probeCountX) - 1);
                    int iy = Ccino::Clamp(int(baseF.y) + int(oy), 0, int(params.probeCountY) - 1);
                    int iz = Ccino::Clamp(int(baseF.z) + int(oz), 0, int(params.probeCountZ) - 1);

                    float wx = ox != 0u ? alpha.x : (1.0f - alpha.x);
                    float wy = oy != 0u ? alpha.y : (1.0f - alpha.y);
                    float wz = oz != 0u ? alpha.z : (1.0f - alpha.z);
                    float trilinear = wx * wy * wz;

                    Ccino::Vec3 probePos = params.volumeOrigin + Ccino::Vec3(float(ix), float(iy), float(iz)) * params.stride;
                    Ccino::Vec3 probeToBiased = biasedPos - probePos;
                    float distToBiased = Ccino::Length(probeToBiased);
                    Ccino::Vec3 dirFromProbe = distToBiased > 1e-5f ? (probeToBiased / distToBiased) : -N;

                    Ccino::Vec2 depTexCoord = OctEncode(dirFromProbe) * float(params.depthOctSize) - Ccino::Vec2(0.5f, 0.5f);
                    Ccino::IVec2 depBase = Ccino::IVec2(int(Ccino::Floor(depTexCoord.x)), int(Ccino::Floor(depTexCoord.y)));
                    Ccino::Vec2 depFrac = depTexCoord - Ccino::Vec2(float(depBase.x), float(depBase.y));
                    Ccino::IVec2 depC00 = WrapOctTexel(depBase + Ccino::IVec2(0, 0), depthOctN);
                    Ccino::IVec2 depC10 = WrapOctTexel(depBase + Ccino::IVec2(1, 0), depthOctN);
                    Ccino::IVec2 depC01 = WrapOctTexel(depBase + Ccino::IVec2(0, 1), depthOctN);
                    Ccino::IVec2 depC11 = WrapOctTexel(depBase + Ccino::IVec2(1, 1), depthOctN);

                    int depTileX = (ix + iy * int(params.probeCountX)) * depthOctN;
                    int depTileY = iz * depthOctN;
                    Ccino::Vec4 d00 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC00.x, depTileY + depC00.y));
                    Ccino::Vec4 d10 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC10.x, depTileY + depC10.y));
                    Ccino::Vec4 d01 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC01.x, depTileY + depC01.y));
                    Ccino::Vec4 d11 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC11.x, depTileY + depC11.y));
                    Ccino::Vec4 moments = Ccino::Mix(Ccino::Mix(d00, d10, depFrac.x), Ccino::Mix(d01, d11, depFrac.x), depFrac.y);

                    int irrTileX = (ix + iy * int(params.probeCountX)) * irrOctN;
                    int irrTileY = iz * irrOctN;
                    Ccino::Vec4 s00 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC00.x, irrTileY + irrC00.y));
                    Ccino::Vec4 s10 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC10.x, irrTileY + irrC10.y));
                    Ccino::Vec4 s01 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC01.x, irrTileY + irrC01.y));
                    Ccino::Vec4 s11 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC11.x, irrTileY + irrC11.y));
                    Ccino::Vec4 irrSample = Ccino::Mix(Ccino::Mix(s00, s10, irrFrac.x), Ccino::Mix(s01, s11, irrFrac.x), irrFrac.y);

                    float weight = ComputeDDGIProbeWeight(
                        worldPos, biasedPos, N, probePos,
                        moments.x, moments.y, irrSample.w, trilinear);
                    Ccino::Vec3 irrSqrt = DecodeIrradianceHalfGamma(Ccino::Vec3(irrSample.x, irrSample.y, irrSample.z));
                    sumIrradiance = sumIrradiance + irrSqrt * weight;
                    sumWeight += weight;
                }

                Ccino::Vec3 irradianceSqrt = sumWeight > 1e-6f
                    ? (sumIrradiance / sumWeight)
                    : Ccino::Vec3(0.0f, 0.0f, 0.0f);
                Ccino::Vec3 irradiance = irradianceSqrt * irradianceSqrt;

                // 3. PBR 能量守恒漫反射系数 kD = (1 - F) * (1 - metallic)
                Ccino::Vec3 F0 = Ccino::Mix(Ccino::Vec3(0.04f, 0.04f, 0.04f), albedo, metallic);
                Ccino::Vec3 F = PBR::FresnelSchlickRoughness(NdotV, F0, roughness);
                Ccino::Vec3 kD = (Ccino::Vec3(1.0f, 1.0f, 1.0f) - F) * (1.0f - metallic);

                Ccino::Vec3 indirectDiffuse = kD * albedo * irradiance * params.indirectIntensity;
                Ccino::Vec3 finalColor = directLight + indirectDiffuse;

                if (params.debugMode == 1u) {
                    finalColor = indirectDiffuse;
                } else if (params.debugMode == 2u) {
                    finalColor = directLight;
                } else if (params.debugMode == 3u) {
                    finalColor = irradiance * params.indirectIntensity;
                }

                if (Ccino::IsNan(indirectDiffuse.x) || Ccino::IsNan(indirectDiffuse.y) || Ccino::IsNan(indirectDiffuse.z)) {
                    indirectDiffuse = Ccino::Vec3(0.0f, 0.0f, 0.0f);
                }
                if (Ccino::IsNan(finalColor.x) || Ccino::IsNan(finalColor.y) || Ccino::IsNan(finalColor.z)) {
                    finalColor = directLight;
                }

                outIrradiance.Store(coord, Ccino::Vec4(indirectDiffuse, 1.0f));
                outLit.Store(coord, Ccino::Vec4(finalColor, 1.0f));
            }, workGroupSize);
        });
    }

    void DDGIContext::AddProbeDebugPass(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, RID colorTargetRID) {
        (void)context;
        RegisterExternalResources(builder);

        // Pass 5a: 将 GBuffer NDC 深度写入 D32 深度缓冲 (X-Ray 模式下写 1.0 让探针始终可见)
        builder.AddPass<"DDGIDebugDepthSeedPass">([this, colorTargetRID](Ccino::RGBuilder& rg, RID& pass) {
            auto gbufferDepth = rg.LoadUAV<Ccino::ViewType::Float>(m_gbufferDepthRID, pass);
            const DebugDepthSeedParams params{
                .width  = m_gbuffer.width,
                .height = m_gbuffer.height,
                .xray   = m_probeDebugXRay ? 1u : 0u,
                .pad    = 0u,
            };

            auto fs = [gbufferDepth, params](const Ccino::Vec2& uv, Ccino::Vec4& outColor) {
                if (params.xray != 0u) {
                    Ccino::FragDepth = 1.0f;
                } else {
                    int px = Ccino::Clamp(int(Ccino::FragCoord.x), 0, int(params.width) - 1);
                    int py = Ccino::Clamp(int(Ccino::FragCoord.y), 0, int(params.height) - 1);
                    Ccino::FragDepth = Ccino::Clamp(gbufferDepth.Load(Ccino::IVec2(px, py)).x, 0.0f, 1.0f);
                }
                outColor = Ccino::Vec4(0.0f, 0.0f, 0.0f, 0.0f);
            };

            RID targetCopy = colorTargetRID;
            auto rt = rg.RTView(targetCopy, pass, Ccino::LoadOp::Load);
            auto dt = rg.RTView(m_debugDepthRID, pass, Ccino::LoadOp::Clear, Ccino::ClearDepthStencil{1.0f, 0});
            Ccino::GraphicsSetting setting{};
            setting.drawCounts = (m_showProbes || m_showProbeBounds) ? 3u : 0u;
            setting.depthTestEnable = true;
            setting.depthWriteEnable = true;
            setting.depthCompareOp = Ccino::CompareOp::Always;
            setting.colorWriteMask = Ccino::ColorWriteFlags{};
            rg.AddVSAndFS<"DepthSeed">(Ccino::Pass::FullSreenVS, fs, setting, {rt}, &dt);
        });

        // Pass 5b: 绘制 3D Probe 布局球体 (支持查看每个探针的 Irradiance / Depth Moments / 有效状态)
        builder.AddPass<"DDGIProbeDebugPass">([this, &camera, colorTargetRID](Ccino::RGBuilder& rg, RID& pass) {
            const uint32_t currSlot = static_cast<uint32_t>(m_currentFrameCount % 2u);
            auto sphereVB        = rg.Read<DebugSphereVertex>(m_debugSphereVBRID, pass);
            auto sphereIB        = rg.Read<IndexElem>(m_debugSphereIBRID, pass);
            auto currOctMap      = rg.LoadUAV<Ccino::ViewType::Float>(m_octMapRID[currSlot], pass);
            auto currDepthOctMap = rg.LoadUAV<Ccino::ViewType::Float>(m_depthOctMapRID[currSlot], pass);

            const ProbeDebugParams params{
                .viewProj         = camera.ViewProj(),
                .volumeOrigin     = m_volumeOrigin,
                .stride           = m_stride,
                .probeCountX      = m_probeCountX,
                .probeCountY      = m_probeCountY,
                .probeCountZ      = m_probeCountZ,
                .probeCount       = m_probeCount,
                .octSize          = m_octSize,
                .depthOctSize     = m_depthOctSize,
                .sphereIndexCount = m_debugSphereIndexCount,
                .probeRadius      = std::max(m_radius, 0.005f),
                .maxDistance      = m_stride * 2.6f,
                .intensity        = m_indirectIntensity,
                .probeColorMode   = m_probeColorMode,
                .highlightInvalid = m_highlightInvalidProbes ? 1u : 0u,
            };

            auto vs = [sphereVB, sphereIB, params](Ccino::Vec3& vNormal, Ccino::Vec3& vProbeCoord) {
                uint32_t probeIdx = uint32_t(Ccino::VertexIndex) / params.sphereIndexCount;
                uint32_t localIdx = uint32_t(Ccino::VertexIndex) % params.sphereIndexCount;
                uint32_t vertIdx = sphereIB[localIdx].value;
                Ccino::Vec3 unitN = sphereVB[vertIdx].normal;

                uint32_t px = probeIdx % params.probeCountX;
                uint32_t py = (probeIdx / params.probeCountX) % params.probeCountY;
                uint32_t pz = probeIdx / (params.probeCountX * params.probeCountY);

                Ccino::Vec3 probePos = params.volumeOrigin
                    + Ccino::Vec3(float(px), float(py), float(pz)) * params.stride;
                Ccino::Vec3 worldPos = probePos + unitN * params.probeRadius;

                vNormal = unitN;
                vProbeCoord = Ccino::Vec3(float(px), float(py), float(pz));
                Ccino::Position = params.viewProj * Ccino::Vec4(worldPos, 1.0f);
            };

            auto fs = [currOctMap, currDepthOctMap, params](const Ccino::Vec3& vNormal, const Ccino::Vec3& vProbeCoord, Ccino::Vec4& outColor) {
                Ccino::Vec3 N = Ccino::Normalize(vNormal);
                int ix = Ccino::Clamp(int(Ccino::Round(vProbeCoord.x)), 0, int(params.probeCountX) - 1);
                int iy = Ccino::Clamp(int(Ccino::Round(vProbeCoord.y)), 0, int(params.probeCountY) - 1);
                int iz = Ccino::Clamp(int(Ccino::Round(vProbeCoord.z)), 0, int(params.probeCountZ) - 1);

                // 采样 Irradiance OctMap 瓦片
                int irrOctN = int(params.octSize);
                Ccino::Vec2 irrTexCoord = OctEncode(N) * float(params.octSize) - Ccino::Vec2(0.5f, 0.5f);
                Ccino::IVec2 irrBase = Ccino::IVec2(int(Ccino::Floor(irrTexCoord.x)), int(Ccino::Floor(irrTexCoord.y)));
                Ccino::Vec2 irrFrac = irrTexCoord - Ccino::Vec2(float(irrBase.x), float(irrBase.y));
                Ccino::IVec2 irrC00 = WrapOctTexel(irrBase + Ccino::IVec2(0, 0), irrOctN);
                Ccino::IVec2 irrC10 = WrapOctTexel(irrBase + Ccino::IVec2(1, 0), irrOctN);
                Ccino::IVec2 irrC01 = WrapOctTexel(irrBase + Ccino::IVec2(0, 1), irrOctN);
                Ccino::IVec2 irrC11 = WrapOctTexel(irrBase + Ccino::IVec2(1, 1), irrOctN);

                int irrTileX = (ix + iy * int(params.probeCountX)) * irrOctN;
                int irrTileY = iz * irrOctN;
                Ccino::Vec4 s00 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC00.x, irrTileY + irrC00.y));
                Ccino::Vec4 s10 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC10.x, irrTileY + irrC10.y));
                Ccino::Vec4 s01 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC01.x, irrTileY + irrC01.y));
                Ccino::Vec4 s11 = currOctMap.Load(Ccino::IVec2(irrTileX + irrC11.x, irrTileY + irrC11.y));
                Ccino::Vec4 irrSample = Ccino::Mix(Ccino::Mix(s00, s10, irrFrac.x), Ccino::Mix(s01, s11, irrFrac.x), irrFrac.y);

                Ccino::Vec3 col(0.0f, 0.0f, 0.0f);
                if (params.probeColorMode == 0u) {
                    // 模式 0: Irradiance 可视化 (从 gamma=5 解码回线性后做 ACES 色调映射)
                    Ccino::Vec3 hdr = DecodeIrradianceLinear(Ccino::Vec3(irrSample.x, irrSample.y, irrSample.z)) * params.intensity;
                    col = PBR::ToneMapACES(hdr);
                    if (params.highlightInvalid != 0u && irrSample.w < 0.5f) {
                        float shade = 0.4f + 0.6f * Ccino::Max(Ccino::Dot(N, Ccino::Normalize(Ccino::Vec3(0.4f, 0.8f, -0.4f))), 0.0f);
                        col = Ccino::Vec3(0.95f, 0.12f, 0.12f) * shade;
                    }
                } else if (params.probeColorMode == 1u) {
                    // 模式 1: Depth Moments (平均距离 E[d] 热力图)
                    int depOctN = int(params.depthOctSize);
                    Ccino::Vec2 depTexCoord = OctEncode(N) * float(params.depthOctSize) - Ccino::Vec2(0.5f, 0.5f);
                    Ccino::IVec2 depBase = Ccino::IVec2(int(Ccino::Floor(depTexCoord.x)), int(Ccino::Floor(depTexCoord.y)));
                    Ccino::Vec2 depFrac = depTexCoord - Ccino::Vec2(float(depBase.x), float(depBase.y));
                    Ccino::IVec2 depC00 = WrapOctTexel(depBase + Ccino::IVec2(0, 0), depOctN);
                    Ccino::IVec2 depC10 = WrapOctTexel(depBase + Ccino::IVec2(1, 0), depOctN);
                    Ccino::IVec2 depC01 = WrapOctTexel(depBase + Ccino::IVec2(0, 1), depOctN);
                    Ccino::IVec2 depC11 = WrapOctTexel(depBase + Ccino::IVec2(1, 1), depOctN);

                    int depTileX = (ix + iy * int(params.probeCountX)) * depOctN;
                    int depTileY = iz * depOctN;
                    Ccino::Vec4 d00 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC00.x, depTileY + depC00.y));
                    Ccino::Vec4 d10 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC10.x, depTileY + depC10.y));
                    Ccino::Vec4 d01 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC01.x, depTileY + depC01.y));
                    Ccino::Vec4 d11 = currDepthOctMap.Load(Ccino::IVec2(depTileX + depC11.x, depTileY + depC11.y));
                    Ccino::Vec4 moments = Ccino::Mix(Ccino::Mix(d00, d10, depFrac.x), Ccino::Mix(d01, d11, depFrac.x), depFrac.y);

                    float t = Ccino::Clamp(moments.x / Ccino::Max(params.maxDistance, 0.001f), 0.0f, 1.0f);
                    Ccino::Vec3 nearCol(0.08f, 0.22f, 0.85f);
                    Ccino::Vec3 midCol(0.15f, 0.85f, 0.55f);
                    Ccino::Vec3 farCol(0.95f, 0.92f, 0.80f);
                    col = t < 0.5f ? Ccino::Mix(nearCol, midCol, t * 2.0f) : Ccino::Mix(midCol, farCol, (t - 0.5f) * 2.0f);
                } else {
                    // 模式 2: Probe 有效状态 (绿色=外部有效, 红色=几何体内部背面探针)
                    Ccino::Vec3 lightDir = Ccino::Normalize(Ccino::Vec3(0.45f, 0.82f, -0.35f));
                    float shade = 0.35f + 0.65f * Ccino::Max(Ccino::Dot(N, lightDir), 0.0f);
                    Ccino::Vec3 baseCol = irrSample.w >= 0.5f
                        ? Ccino::Vec3(0.14f, 0.82f, 0.42f)
                        : Ccino::Vec3(0.95f, 0.16f, 0.14f);
                    col = baseCol * shade;
                }

                outColor = Ccino::Vec4(col, 1.0f);
            };

            RID targetCopy = colorTargetRID;
            auto rt = rg.RTView(targetCopy, pass, Ccino::LoadOp::Load);
            auto dt = rg.RTView(m_debugDepthRID, pass, Ccino::LoadOp::Load);
            rg.AddVSAndFS<"ProbeSpheres">(vs, fs, Ccino::GraphicsSetting{
                .drawCounts = m_showProbes ? (m_probeCount * m_debugSphereIndexCount) : 0u,
                .cullMode = Ccino::CullMode::Back,
                .depthTestEnable = true,
                .depthWriteEnable = true,
                .depthCompareOp = Ccino::CompareOp::LessOrEqual,
            }, {rt}, &dt);
        });

        // Pass 5c: 绘制 Probe 体积外框线框 (12 条边 = 24 顶点)
        builder.AddPass<"DDGIProbeBoundsPass">([this, &camera, colorTargetRID](Ccino::RGBuilder& rg, RID& pass) {
            const Ccino::Vec3 maxCorner = m_volumeOrigin + Ccino::Vec3(
                float(m_probeCountX - 1u),
                float(m_probeCountY - 1u),
                float(m_probeCountZ - 1u)) * m_stride;

            const ProbeBoundsParams params{
                .viewProj  = camera.ViewProj(),
                .minCorner = m_volumeOrigin,
                .pad0      = 0.0f,
                .maxCorner = maxCorner,
                .pad1      = 0.0f,
                .lineColor = Ccino::Vec4(0.95f, 0.78f, 0.20f, 1.0f),
            };

            auto vs = [params](Ccino::Vec3& vLineColor) {
                uint32_t v = uint32_t(Ccino::VertexIndex);
                uint32_t edge = v / 2u;
                uint32_t end = v % 2u;

                // 0..3: 沿 X 轴的 4 条边; 4..7: 沿 Y 轴的 4 条边; 8..11: 沿 Z 轴的 4 条边
                uint32_t bx = 0u;
                uint32_t by = 0u;
                uint32_t bz = 0u;
                if (edge < 4u) {
                    bx = end;
                    by = edge & 1u;
                    bz = (edge >> 1u) & 1u;
                } else if (edge < 8u) {
                    uint32_t e = edge - 4u;
                    bx = e & 1u;
                    by = end;
                    bz = (e >> 1u) & 1u;
                } else {
                    uint32_t e = edge - 8u;
                    bx = e & 1u;
                    by = (e >> 1u) & 1u;
                    bz = end;
                }

                Ccino::Vec3 pos(
                    bx != 0u ? params.maxCorner.x : params.minCorner.x,
                    by != 0u ? params.maxCorner.y : params.minCorner.y,
                    bz != 0u ? params.maxCorner.z : params.minCorner.z);
                vLineColor = Ccino::Vec3(params.lineColor.x, params.lineColor.y, params.lineColor.z);
                Ccino::Position = params.viewProj * Ccino::Vec4(pos, 1.0f);
            };

            auto fs = [](const Ccino::Vec3& vLineColor, Ccino::Vec4& outColor) {
                outColor = Ccino::Vec4(vLineColor, 1.0f);
            };

            RID targetCopy = colorTargetRID;
            auto rt = rg.RTView(targetCopy, pass, Ccino::LoadOp::Load);
            auto dt = rg.RTView(m_debugDepthRID, pass, Ccino::LoadOp::Load);
            rg.AddVSAndFS<"ProbeBounds">(vs, fs, Ccino::GraphicsSetting{
                .drawCounts = m_showProbeBounds ? 24u : 0u,
                .topology = Ccino::PrimitiveTopology::LineList,
                .cullMode = Ccino::CullMode::None,
                .depthTestEnable = true,
                .depthWriteEnable = false,
                .depthCompareOp = Ccino::CompareOp::LessOrEqual,
            }, {rt}, &dt);
        });
    }

    void DDGIContext::AddAllPasses(Ccino::Context& context, Ccino::RGBuilder& builder, const Camera& camera, const uint64_t& frameCount) {
        AddGBufferPass(context, builder, camera);
        AddAtlasCapturePass(context, builder, camera, frameCount);
        AddBlendOctPass(context, builder);
        AddBlendIrradiancePass(context, builder);
    }
}
