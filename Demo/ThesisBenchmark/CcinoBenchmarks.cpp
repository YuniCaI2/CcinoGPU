#include "CcinoBenchmarks.h"
#include "RG/RenderGraph.h"
#include "RHI/Core.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <numeric>

namespace ThesisBench {

    namespace {
        TimingStats ComputeStats(std::vector<double>& samples) {
            TimingStats st{};
            if (samples.empty()) return st;
            std::sort(samples.begin(), samples.end());
            st.minMs = samples.front();
            st.medianMs = samples[samples.size() / 2];
            st.meanMs = std::accumulate(samples.begin(), samples.end(), 0.0) / static_cast<double>(samples.size());
            return st;
        }

        // Helper to push a quad (2 triangles) into SceneMeshData
        void AddQuad(
            SceneMeshData& scene,
            const Ccino::Vec3& p0,
            const Ccino::Vec3& p1,
            const Ccino::Vec3& p2,
            const Ccino::Vec3& p3,
            const Ccino::Vec3& normal,
            const Ccino::Vec3& albedo,
            const Ccino::Vec3& emissive,
            float roughness = 0.6f)
        {
            uint32_t base = static_cast<uint32_t>(scene.vertices.size());
            Vertex3D v0{Ccino::Vec4(p0, 1.0f), Ccino::Vec4(normal, 0.0f), Ccino::Vec4(albedo, roughness)};
            Vertex3D v1{Ccino::Vec4(p1, 1.0f), Ccino::Vec4(normal, 0.0f), Ccino::Vec4(albedo, roughness)};
            Vertex3D v2{Ccino::Vec4(p2, 1.0f), Ccino::Vec4(normal, 0.0f), Ccino::Vec4(albedo, roughness)};
            Vertex3D v3{Ccino::Vec4(p3, 1.0f), Ccino::Vec4(normal, 0.0f), Ccino::Vec4(albedo, roughness)};
            scene.vertices.push_back(v0);
            scene.vertices.push_back(v1);
            scene.vertices.push_back(v2);
            scene.vertices.push_back(v3);

            scene.indices.push_back(base + 0);
            scene.indices.push_back(base + 1);
            scene.indices.push_back(base + 2);
            scene.indices.push_back(base + 0);
            scene.indices.push_back(base + 2);
            scene.indices.push_back(base + 3);

            TriMaterial mat{Ccino::Vec4(albedo, 0.0f), Ccino::Vec4(emissive, roughness)};
            scene.triMaterials.push_back(mat);
            scene.triMaterials.push_back(mat);

            scene.rasterVerts.push_back(v0);
            scene.rasterVerts.push_back(v1);
            scene.rasterVerts.push_back(v2);
            scene.rasterVerts.push_back(v0);
            scene.rasterVerts.push_back(v2);
            scene.rasterVerts.push_back(v3);
        }

        void AddOrientedBox(
            SceneMeshData& scene,
            const Ccino::Vec3& center,
            const Ccino::Vec3& halfExtents,
            float yawRad,
            const Ccino::Vec3& albedo,
            float roughness)
        {
            const float c = std::cos(yawRad);
            const float s = std::sin(yawRad);
            auto xformPt = [&](float x, float y, float z) {
                return center + Ccino::Vec3(c * x + s * z, y, -s * x + c * z);
            };
            auto xformDir = [&](float x, float y, float z) {
                return Ccino::Normalize(Ccino::Vec3(c * x + s * z, y, -s * x + c * z));
            };
            const float hx = halfExtents.x, hy = halfExtents.y, hz = halfExtents.z;
            const Ccino::Vec3 zeroE(0.0f);
            // +Z front
            AddQuad(scene, xformPt(-hx,-hy, hz), xformPt( hx,-hy, hz), xformPt( hx, hy, hz), xformPt(-hx, hy, hz), xformDir(0,0,1), albedo, zeroE, roughness);
            // -Z back
            AddQuad(scene, xformPt( hx,-hy,-hz), xformPt(-hx,-hy,-hz), xformPt(-hx, hy,-hz), xformPt( hx, hy,-hz), xformDir(0,0,-1), albedo, zeroE, roughness);
            // +X right
            AddQuad(scene, xformPt( hx,-hy, hz), xformPt( hx,-hy,-hz), xformPt( hx, hy,-hz), xformPt( hx, hy, hz), xformDir(1,0,0), albedo, zeroE, roughness);
            // -X left
            AddQuad(scene, xformPt(-hx,-hy,-hz), xformPt(-hx,-hy, hz), xformPt(-hx, hy, hz), xformPt(-hx, hy,-hz), xformDir(-1,0,0), albedo, zeroE, roughness);
            // +Y top
            AddQuad(scene, xformPt(-hx, hy, hz), xformPt( hx, hy, hz), xformPt( hx, hy,-hz), xformPt(-hx, hy,-hz), xformDir(0,1,0), albedo, zeroE, roughness);
            // -Y bottom
            AddQuad(scene, xformPt(-hx,-hy,-hz), xformPt( hx,-hy,-hz), xformPt( hx,-hy, hz), xformPt(-hx,-hy, hz), xformDir(0,-1,0), albedo, zeroE, roughness);
        }

        // Inline helper used in Stencil shader
        inline uint32_t ClampCoord(int32_t v, int32_t maxVal) {
            if (v < 0) return 0u;
            if (v >= maxVal) return uint32_t(maxVal - 1);
            return uint32_t(v);
        }

        inline uint32_t ComputeIndirectIndex(uint32_t baseOffset, uint32_t idx, uint32_t stride, uint32_t subOffset) {
            return baseOffset + idx * stride + subOffset;
        }
    } // namespace

    SceneMeshData BuildCornellScene() {
        SceneMeshData scene{};
        const Ccino::Vec3 white(0.75f, 0.74f, 0.72f);
        const Ccino::Vec3 red(0.72f, 0.14f, 0.12f);
        const Ccino::Vec3 green(0.14f, 0.62f, 0.18f);
        const Ccino::Vec3 blueBox(0.24f, 0.48f, 0.80f);
        const Ccino::Vec3 goldBox(0.84f, 0.64f, 0.26f);
        const Ccino::Vec3 zeroE(0.0f);
        const Ccino::Vec3 lightE(14.0f, 12.6f, 10.5f);

        // Floor (y = 0)
        AddQuad(scene, {-1.0f, 0.0f,  1.0f}, { 1.0f, 0.0f,  1.0f}, { 1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, -1.0f}, {0, 1, 0}, white, zeroE, 0.75f);
        // Ceiling (y = 2)
        AddQuad(scene, {-1.0f, 2.0f, -1.0f}, { 1.0f, 2.0f, -1.0f}, { 1.0f, 2.0f,  1.0f}, {-1.0f, 2.0f,  1.0f}, {0,-1, 0}, white, zeroE, 0.75f);
        // Back wall (z = -1)
        AddQuad(scene, {-1.0f, 0.0f, -1.0f}, { 1.0f, 0.0f, -1.0f}, { 1.0f, 2.0f, -1.0f}, {-1.0f, 2.0f, -1.0f}, {0, 0, 1}, white, zeroE, 0.75f);
        // Left red wall (x = -1)
        AddQuad(scene, {-1.0f, 0.0f,  1.0f}, {-1.0f, 0.0f, -1.0f}, {-1.0f, 2.0f, -1.0f}, {-1.0f, 2.0f,  1.0f}, {1, 0, 0}, red, zeroE, 0.75f);
        // Right green wall (x = +1)
        AddQuad(scene, { 1.0f, 0.0f, -1.0f}, { 1.0f, 0.0f,  1.0f}, { 1.0f, 2.0f,  1.0f}, { 1.0f, 2.0f, -1.0f}, {-1,0, 0}, green, zeroE, 0.75f);
        // Area light panel slightly below ceiling (y = 1.985)
        AddQuad(scene, {-0.38f, 1.985f, -0.38f}, {0.38f, 1.985f, -0.38f}, {0.38f, 1.985f, 0.38f}, {-0.38f, 1.985f, 0.38f}, {0,-1, 0}, {1.0f, 1.0f, 1.0f}, lightE, 0.2f);

        // Tall box & short box inside Cornell Box
        AddOrientedBox(scene, {-0.36f, 0.60f, -0.24f}, {0.28f, 0.60f, 0.28f},  0.32f, blueBox, 0.35f);
        AddOrientedBox(scene, { 0.36f, 0.34f,  0.22f}, {0.28f, 0.34f, 0.28f}, -0.38f, goldBox, 0.25f);
        return scene;
    }

    bool WriteBmpRGBA(const std::string& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& rgba) {
        const uint32_t rowSize = (width * 3u + 3u) & ~3u;
        const uint32_t pixelDataSize = rowSize * height;
        constexpr uint32_t kHeaderSize = 54u;

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        auto write16 = [&](uint16_t v) {
            file.put(static_cast<char>(v & 0xFF));
            file.put(static_cast<char>(v >> 8));
        };
        auto write32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) file.put(static_cast<char>((v >> (8 * i)) & 0xFF));
        };
        file.put('B'); file.put('M');
        write32(kHeaderSize + pixelDataSize);
        write16(0); write16(0);
        write32(kHeaderSize);
        write32(40); write32(width); write32(height);
        write16(1); write16(24); write32(0); write32(pixelDataSize);
        write32(2835); write32(2835); write32(0); write32(0);

        std::vector<char> row(rowSize, 0);
        for (uint32_t y = 0; y < height; ++y) {
            const uint32_t srcY = height - 1 - y;
            for (uint32_t x = 0; x < width; ++x) {
                const uint8_t* p = &rgba[(static_cast<size_t>(srcY) * width + x) * 4u];
                row[x * 3 + 0] = static_cast<char>(p[2]);
                row[x * 3 + 1] = static_cast<char>(p[1]);
                row[x * 3 + 2] = static_cast<char>(p[0]);
            }
            file.write(row.data(), rowSize);
        }
        return static_cast<bool>(file);
    }

    // =========================================================================
    // Suite 1 & 5: Functional Completeness + CPU/GPU Shared Parity
    // =========================================================================
    FunctionalReport RunCcinoFunctionalAndParity(Ccino::Context& ctx, const std::string& unifiedBmpPath) {
        FunctionalReport report{};
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);

        // --- Part A: BDA Physical Pointer & Bounded Pointer Arithmetic + State-Machine Control Flow ---
        {
            constexpr uint32_t kCount = 4096u;
            constexpr uint32_t kBaseOffset = 16u;
            constexpr uint32_t kStride = 3u;
            constexpr uint32_t kSubOffset = 1u;
            constexpr uint32_t kTotalSrc = kBaseOffset + kCount * kStride + 4u;

            std::vector<float> srcData(kTotalSrc);
            std::vector<uint32_t> indexMap(kCount);
            for (uint32_t i = 0; i < kTotalSrc; ++i) {
                srcData[i] = std::sin(static_cast<float>(i) * 0.013f) * 2.0f + 0.5f;
            }
            for (uint32_t i = 0; i < kCount; ++i) {
                indexMap[i] = (i * 17u + 5u) % kCount;
            }

            auto srcBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(srcData.size() * sizeof(float)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            auto idxBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(indexMap.size() * sizeof(uint32_t)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            auto dstBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(kCount * sizeof(float)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            srcBuf->Copy(srcData.data()); srcBuf->Flush();
            idxBuf->Copy(indexMap.data()); idxBuf->Flush();

            Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchPtrArithRG");
            RID srcRID = rgBuilder->CreateExternalBuffer(srcBuf);
            RID idxRID = rgBuilder->CreateExternalBuffer(idxBuf);
            RID dstRID = rgBuilder->CreateExternalBuffer(dstBuf);

            rgBuilder->AddPass<"BenchPointerArithPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
                auto src = rg.Read<float>(srcRID, passRID);
                auto idx = rg.Read<uint32_t>(idxRID, passRID);
                auto dst = rg.Write<float>(dstRID, passRID);
                uint32_t count = kCount;
                uint32_t baseOff = kBaseOffset;
                uint32_t stride = kStride;
                uint32_t subOff = kSubOffset;

                rg.AddCS<{256, 1, 1}>([=]() {
                    uint32_t gid = Ccino::ComputeGlobalID.x;
                    if (gid >= count) return;

                    // Indirect BDA physical pointer arithmetic via Accessor
                    uint32_t mapped = idx[gid];
                    uint32_t p0 = ComputeIndirectIndex(baseOff, mapped, stride, 0u);
                    uint32_t p1 = ComputeIndirectIndex(baseOff, mapped, stride, subOff);
                    uint32_t p2 = ComputeIndirectIndex(baseOff, mapped, stride, 2u);

                    // Structured state-machine loop (emulating multi-stage branch dispatch)
                    float acc = 0.0f;
                    uint32_t state = 0u;
                    uint32_t step = 0u;
                    while (step < 8u) {
                        step = step + 1u;
                        if (state == 0u) {
                            acc = acc + src[p0] * 0.5f;
                            state = 1u;
                            continue;
                        }
                        if (state == 1u) {
                            acc = acc + src[p1] * 1.25f;
                            state = 2u;
                            continue;
                        }
                        if (state == 2u) {
                            acc = acc - src[p2] * 0.25f;
                            break;
                        }
                    }
                    dst[gid] = acc;
                }, {(kCount + 255u) / 256u, 1u, 1u});
            });

            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();

            std::vector<float> gpuOut(kCount, 0.0f);
            dstBuf->Readback(gpuOut.data());

            float maxErr = 0.0f;
            for (uint32_t i = 0; i < kCount; ++i) {
                uint32_t m = indexMap[i];
                uint32_t p0 = ComputeIndirectIndex(kBaseOffset, m, kStride, 0u);
                uint32_t p1 = ComputeIndirectIndex(kBaseOffset, m, kStride, kSubOffset);
                uint32_t p2 = ComputeIndirectIndex(kBaseOffset, m, kStride, 2u);
                float cpuVal = srcData[p0] * 0.5f + srcData[p1] * 1.25f - srcData[p2] * 0.25f;
                maxErr = std::max(maxErr, std::abs(cpuVal - gpuOut[i]));
            }
            report.pointerArithMaxErr = maxErr;
            report.pointerArithPass = (maxErr < 1e-5f);
            ctx.DestroyRGBuilder("BenchPtrArithRG");
        }

        // --- Part B: CPU/GPU Shared C++ Functions, Function Templates & Class Templates Parity ---
        {
            constexpr uint32_t kCount = 4096u;
            constexpr uint32_t kSeedBase = 1337u;
            std::vector<SharedParityInput> inputs(kCount);
            std::vector<SharedParityOutput> cpuOutputs(kCount);

            for (uint32_t i = 0; i < kCount; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(kCount);
                inputs[i].normal   = Ccino::Vec4(std::sin(t * 9.0f), 1.0f + std::cos(t * 5.0f) * 0.4f, std::cos(t * 7.0f), t);
                inputs[i].viewDir  = Ccino::Vec4(0.3f, 0.8f, 0.5f + t * 0.2f, 0.15f + 0.75f * t);
                inputs[i].lightDir = Ccino::Vec4(0.6f, 0.7f, 0.3f, 0.8f + 0.5f * t);
                inputs[i].albedo   = Ccino::Vec4(0.15f + 0.7f * t, 0.8f - 0.5f * t, 0.35f + 0.4f * std::sin(t * 6.0f), 0.0f);
                // Execute EXACT SAME C++23 function & templates on CPU
                cpuOutputs[i] = EvaluateSharedPipeline(inputs[i], kSeedBase + i);
            }

            auto inBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(kCount * sizeof(SharedParityInput)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            auto outBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(kCount * sizeof(SharedParityOutput)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            inBuf->Copy(inputs.data()); inBuf->Flush();

            Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchSharedParityRG");
            RID inRID = rgBuilder->CreateExternalBuffer(inBuf);
            RID outRID = rgBuilder->CreateExternalBuffer(outBuf);

            rgBuilder->AddPass<"BenchSharedParityPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
                auto inp = rg.Read<SharedParityInput>(inRID, passRID);
                auto dstOut = rg.Write<SharedParityOutput>(outRID, passRID);
                uint32_t count = kCount;
                uint32_t seedBase = kSeedBase;
                rg.AddCS<{256, 1, 1}>([=]() {
                    uint32_t gid = Ccino::ComputeGlobalID.x;
                    if (gid >= count) return;
                    // Execute EXACT SAME C++23 function & templates on GPU
                    dstOut[gid] = EvaluateSharedPipeline(inp[gid], seedBase + gid);
                }, {(kCount + 255u) / 256u, 1u, 1u});
            });

            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();

            std::vector<SharedParityOutput> gpuOutputs(kCount);
            outBuf->Readback(gpuOutputs.data());

            float maxErr = 0.0f;
            uint32_t hashMismatches = 0u;
            for (uint32_t i = 0; i < kCount; ++i) {
                for (int c = 0; c < 4; ++c) {
                    maxErr = std::max(maxErr, std::abs(cpuOutputs[i].shadedColor[c] - gpuOutputs[i].shadedColor[c]));
                    maxErr = std::max(maxErr, std::abs(cpuOutputs[i].auxStats[c] - gpuOutputs[i].auxStats[c]));
                }
                if (cpuOutputs[i].hashedSeed != gpuOutputs[i].hashedSeed) {
                    ++hashMismatches;
                }
            }
            report.sharedParityMaxErr = maxErr;
            report.sharedParityHashMismatches = hashMismatches;
            report.sharedParityPass = (maxErr < 1e-4f && hashMismatches == 0u);
            ctx.DestroyRGBuilder("BenchSharedParityRG");
        }

        // --- Part C: Unified Compute + Vertex/Fragment Pipeline in Single Vulkan Instance ---
        {
            constexpr uint32_t kW = 256u;
            constexpr uint32_t kH = 256u;
            constexpr uint32_t kSegments = 32u;
            constexpr uint32_t kVertCount = kSegments * 3u; // Triangle fan generated by Compute shader

            auto vertBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(kVertCount * sizeof(Vertex3D)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
            auto colorTex = ctx.CreateTexture2D({
                .width = kW, .height = kH, .mipLevels = 1,
                .format = Ccino::TextureFormat::RGBA8_UNorm,
                .usage = Ccino::TextureUsage::ColorAttachment | Ccino::TextureUsage::TransferSrc,
            });

            Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchUnifiedRG");
            RID vertRID = rgBuilder->CreateExternalBuffer(vertBuf);
            RID colorRID = rgBuilder->CreateExternalTexture2D(colorTex);

            // Pass 1 (Compute): Procedurally generate lit ring vertices into BDA Buffer
            rgBuilder->AddPass<"BenchUnifiedGenPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
                auto verts = rg.Write<Vertex3D>(vertRID, passRID);
                uint32_t segments = kSegments;
                rg.AddCS<{64, 1, 1}>([=]() {
                    uint32_t seg = Ccino::ComputeGlobalID.x;
                    if (seg >= segments) return;
                    float a0 = (float(seg) / float(segments)) * 6.2831853f;
                    float a1 = (float(seg + 1u) / float(segments)) * 6.2831853f;
                    float r = 0.72f;

                    DualScale<float> colorRamp;
                    colorRamp.gain = 0.45f;
                    colorRamp.bias = 0.50f;
                    Ccino::Vec3 c0(colorRamp.Apply(Ccino::Cos(a0)), colorRamp.Apply(Ccino::Sin(a0)), 0.75f);
                    Ccino::Vec3 c1(colorRamp.Apply(Ccino::Cos(a1)), colorRamp.Apply(Ccino::Sin(a1)), 0.75f);

                    Vertex3D vCenter;
                    vCenter.pos = Ccino::Vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    vCenter.normal = Ccino::Vec4(0.0f, 0.0f, 1.0f, 0.0f);
                    vCenter.color = Ccino::Vec4(0.95f, 0.90f, 0.65f, 0.3f);

                    Vertex3D vA;
                    vA.pos = Ccino::Vec4(Ccino::Cos(a0) * r, Ccino::Sin(a0) * r, 0.0f, 1.0f);
                    vA.normal = Ccino::Vec4(Ccino::Cos(a0) * 0.4f, Ccino::Sin(a0) * 0.4f, 0.9165f, 0.0f);
                    vA.color = Ccino::Vec4(c0.x, c0.y, c0.z, 0.4f);

                    Vertex3D vB;
                    vB.pos = Ccino::Vec4(Ccino::Cos(a1) * r, Ccino::Sin(a1) * r, 0.0f, 1.0f);
                    vB.normal = Ccino::Vec4(Ccino::Cos(a1) * 0.4f, Ccino::Sin(a1) * 0.4f, 0.9165f, 0.0f);
                    vB.color = Ccino::Vec4(c1.x, c1.y, c1.z, 0.4f);

                    verts[seg * 3u + 0u] = vCenter;
                    verts[seg * 3u + 1u] = vA;
                    verts[seg * 3u + 2u] = vB;
                }, {1u, 1u, 1u});
            });

            // Pass 2 (Graphics): Pull Compute-generated vertices via BDA and rasterize in same Vulkan instance
            rgBuilder->AddPass<"BenchUnifiedDrawPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
                auto verts = rg.Read<Vertex3D>(vertRID, passRID);
                auto rt = rg.RTView(colorRID, passRID, Ccino::LoadOp::Clear, Ccino::ClearColor{{0.05f, 0.05f, 0.08f, 1.0f}});

                auto vs = [=](Ccino::Vec3& vNormal, Ccino::Vec4& vColor) {
                    Vertex3D v = verts[uint32_t(Ccino::VertexIndex)];
                    Ccino::Position = v.pos;
                    vNormal = Ccino::Vec3(v.normal.x, v.normal.y, v.normal.z);
                    vColor = v.color;
                };
                auto fs = [=](const Ccino::Vec3& vNormal, const Ccino::Vec4& vColor, Ccino::Vec4& outColor) {
                    Ccino::Vec3 lit = EvalBlinnPhong(
                        Ccino::Normalize(vNormal),
                        Ccino::Vec3(0.0f, 0.0f, 1.0f),
                        Ccino::Normalize(Ccino::Vec3(0.4f, 0.6f, 0.8f)),
                        Ccino::Vec3(vColor.x, vColor.y, vColor.z),
                        Ccino::Vec3(1.2f, 1.15f, 1.1f),
                        Ccino::Vec3(0.15f, 0.15f, 0.18f),
                        vColor.w);
                    Ccino::Vec3 mapped = ToneMapACES(lit);
                    outColor = Ccino::Vec4(mapped.x, mapped.y, mapped.z, 1.0f);
                };

                Ccino::GraphicsSetting setting{};
                setting.drawCounts = kVertCount;
                rg.AddVSAndFS<"Unified">(vs, fs, setting, {rt});
            });

            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();

            std::vector<uint8_t> pixels(kW * kH * 4u, 0u);
            colorTex->Readback(pixels.data());
            WriteBmpRGBA(unifiedBmpPath, kW, kH, pixels);

            uint32_t nonBg = 0u;
            for (uint32_t i = 0; i < kW * kH; ++i) {
                if (pixels[i * 4 + 0] > 30u || pixels[i * 4 + 1] > 30u || pixels[i * 4 + 2] > 40u) {
                    ++nonBg;
                }
            }
            report.unifiedNonBgPixels = nonBg;
            report.unifiedPipelinePass = (nonBg > 10000u);
            ctx.DestroyRGBuilder("BenchUnifiedRG");
        }

        return report;
    }

    // =========================================================================
    // Suite 2A: MatMul Tiled (16x16 shared-memory parity)
    // =========================================================================
    TimingStats RunCcinoMatMulTiled(
        Ccino::Context& ctx,
        const std::vector<float>& A,
        const std::vector<float>& B,
        uint32_t N,
        int warmup,
        int iters,
        std::vector<float>& outC)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
        const uint32_t bytes = static_cast<uint32_t>(static_cast<size_t>(N) * N * sizeof(float));
        auto bufA = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto bufB = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto bufC = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        bufA->Copy(A.data()); bufA->Flush();
        bufB->Copy(B.data()); bufB->Flush();

        const std::string rgName = "BenchMatMulTiledRG_" + std::to_string(N);
        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder(rgName);
        RID aRID = rgBuilder->CreateExternalBuffer(bufA);
        RID bRID = rgBuilder->CreateExternalBuffer(bufB);
        RID cRID = rgBuilder->CreateExternalBuffer(bufC);
        const uint32_t groups = (N + 15u) / 16u;

        rgBuilder->AddPass<"BenchMatMulTiledPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto matA = rg.Read<float>(aRID, passRID);
            auto matB = rg.Read<float>(bRID, passRID);
            auto matC = rg.Write<float>(cRID, passRID);
            uint32_t dim = N;

            rg.AddCS<{16, 16, 1}>([=]() {
                CCINO_SHARED std::array<float, 256> tileA;
                CCINO_SHARED std::array<float, 256> tileB;

                uint32_t col = Ccino::ComputeGlobalID.x;
                uint32_t row = Ccino::ComputeGlobalID.y;
                uint32_t lx  = Ccino::ComputeLocalID.x;
                uint32_t ly  = Ccino::ComputeLocalID.y;

                float acc = 0.0f;
                uint32_t numTiles = (dim + 15u) / 16u;
                for (uint32_t t = 0u; t < numTiles; ++t) {
                    uint32_t aCol = t * 16u + lx;
                    uint32_t bRow = t * 16u + ly;
                    tileA[ly * 16u + lx] = (row < dim && aCol < dim) ? matA[row * dim + aCol] : 0.0f;
                    tileB[ly * 16u + lx] = (bRow < dim && col < dim) ? matB[bRow * dim + col] : 0.0f;
                    Ccino::Barrier();

                    for (uint32_t k = 0u; k < 16u; ++k) {
                        acc = acc + tileA[ly * 16u + k] * tileB[k * 16u + lx];
                    }
                    Ccino::Barrier();
                }
                if (row < dim && col < dim) {
                    matC[row * dim + col] = acc;
                }
            }, {groups, groups, 1u});
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outC.resize(static_cast<size_t>(N) * N);
        bufC->Readback(outC.data());
        ctx.DestroyRGBuilder(rgName);
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 2B: MatMul Register-Blocked Tiled (32x32 tile per 16x16 WG, 2x2 micro-tile)
    // =========================================================================
    TimingStats RunCcinoMatMulOpt(
        Ccino::Context& ctx,
        const std::vector<float>& A,
        const std::vector<float>& B,
        uint32_t N,
        int warmup,
        int iters,
        std::vector<float>& outC)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
        const uint32_t bytes = static_cast<uint32_t>(static_cast<size_t>(N) * N * sizeof(float));
        auto bufA = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto bufB = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto bufC = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        bufA->Copy(A.data()); bufA->Flush();
        bufB->Copy(B.data()); bufB->Flush();

        const std::string rgName = "BenchMatMulOptRG_" + std::to_string(N);
        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder(rgName);
        RID aRID = rgBuilder->CreateExternalBuffer(bufA);
        RID bRID = rgBuilder->CreateExternalBuffer(bufB);
        RID cRID = rgBuilder->CreateExternalBuffer(bufC);
        const uint32_t groups = (N + 31u) / 32u;

        rgBuilder->AddPass<"BenchMatMulOptPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto matA = rg.Read<float>(aRID, passRID);
            auto matB = rg.Read<float>(bRID, passRID);
            auto matC = rg.Write<float>(cRID, passRID);
            uint32_t dim = N;

            rg.AddCS<{16, 16, 1}>([=]() {
                CCINO_SHARED std::array<float, 512> tileA; // 32 x 16
                CCINO_SHARED std::array<float, 512> tileB; // 16 x 32

                uint32_t lx = Ccino::ComputeLocalID.x;
                uint32_t ly = Ccino::ComputeLocalID.y;
                uint32_t baseRow = Ccino::ComputeWorkGroupID.y * 32u;
                uint32_t baseCol = Ccino::ComputeWorkGroupID.x * 32u;
                uint32_t row0 = baseRow + ly;
                uint32_t row1 = baseRow + ly + 16u;
                uint32_t col0 = baseCol + lx;
                uint32_t col1 = baseCol + lx + 16u;

                float c00 = 0.0f;
                float c01 = 0.0f;
                float c10 = 0.0f;
                float c11 = 0.0f;

                uint32_t numTiles = (dim + 15u) / 16u;
                for (uint32_t t = 0u; t < numTiles; ++t) {
                    uint32_t aCol = t * 16u + lx;
                    uint32_t bRow = t * 16u + ly;

                    tileA[ly * 16u + lx]         = (row0 < dim && aCol < dim) ? matA[row0 * dim + aCol] : 0.0f;
                    tileA[(ly + 16u) * 16u + lx] = (row1 < dim && aCol < dim) ? matA[row1 * dim + aCol] : 0.0f;
                    tileB[ly * 32u + lx]         = (bRow < dim && col0 < dim) ? matB[bRow * dim + col0] : 0.0f;
                    tileB[ly * 32u + lx + 16u]   = (bRow < dim && col1 < dim) ? matB[bRow * dim + col1] : 0.0f;
                    Ccino::Barrier();

                    for (uint32_t k = 0u; k < 16u; ++k) {
                        float a0 = tileA[ly * 16u + k];
                        float a1 = tileA[(ly + 16u) * 16u + k];
                        float b0 = tileB[k * 32u + lx];
                        float b1 = tileB[k * 32u + lx + 16u];
                        c00 = c00 + a0 * b0;
                        c01 = c01 + a0 * b1;
                        c10 = c10 + a1 * b0;
                        c11 = c11 + a1 * b1;
                    }
                    Ccino::Barrier();
                }

                if (row0 < dim && col0 < dim) matC[row0 * dim + col0] = c00;
                if (row0 < dim && col1 < dim) matC[row0 * dim + col1] = c01;
                if (row1 < dim && col0 < dim) matC[row1 * dim + col0] = c10;
                if (row1 < dim && col1 < dim) matC[row1 * dim + col1] = c11;
            }, {groups, groups, 1u});
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outC.resize(static_cast<size_t>(N) * N);
        bufC->Readback(outC.data());
        ctx.DestroyRGBuilder(rgName);
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 2C: 2D 9-Point Stencil with Halo Shared-Memory Tile (18x18)
    // =========================================================================
    TimingStats RunCcinoStencilTiled(
        Ccino::Context& ctx,
        const std::vector<float>& src,
        uint32_t width,
        uint32_t height,
        int warmup,
        int iters,
        std::vector<float>& outDst)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
        const uint32_t bytes = static_cast<uint32_t>(static_cast<size_t>(width) * height * sizeof(float));
        auto srcBuf = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto dstBuf = ctx.CreateBuffer({.size = bytes, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        srcBuf->Copy(src.data()); srcBuf->Flush();

        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchStencilRG");
        RID srcRID = rgBuilder->CreateExternalBuffer(srcBuf);
        RID dstRID = rgBuilder->CreateExternalBuffer(dstBuf);
        const uint32_t gx = (width + 15u) / 16u;
        const uint32_t gy = (height + 15u) / 16u;

        rgBuilder->AddPass<"BenchStencilTiledPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto gridIn = rg.Read<float>(srcRID, passRID);
            auto gridOut = rg.Write<float>(dstRID, passRID);
            uint32_t W = width;
            uint32_t H = height;

            rg.AddCS<{16, 16, 1}>([=]() {
                CCINO_SHARED std::array<float, 600> tile; // 24 x 25 padded halo tile (radius 4)

                int32_t baseX = int32_t(Ccino::ComputeWorkGroupID.x * 16u) - 4;
                int32_t baseY = int32_t(Ccino::ComputeWorkGroupID.y * 16u) - 4;
                uint32_t lx = Ccino::ComputeLocalID.x;
                uint32_t ly = Ccino::ComputeLocalID.y;
                uint32_t lid = ly * 16u + lx;

                for (uint32_t idx = lid; idx < 576u; idx = idx + 256u) {
                    uint32_t ty = idx / 24u;
                    uint32_t tx = idx - ty * 24u;
                    uint32_t sx = ClampCoord(baseX + int32_t(tx), int32_t(W));
                    uint32_t sy = ClampCoord(baseY + int32_t(ty), int32_t(H));
                    tile[ty * 25u + tx] = gridIn[sy * W + sx];
                }
                Ccino::Barrier();

                uint32_t x = Ccino::ComputeGlobalID.x;
                uint32_t y = Ccino::ComputeGlobalID.y;
                if (x >= W || y >= H) return;

                float w[9] = {0.02f, 0.06f, 0.12f, 0.19f, 0.22f, 0.19f, 0.12f, 0.06f, 0.02f};
                uint32_t cx = lx + 4u;
                uint32_t cy = ly + 4u;
                float acc = 0.0f;
                for (int32_t dy = -4; dy <= 4; ++dy) {
                    uint32_t rowOff = uint32_t(int32_t(cy) + dy) * 25u + (cx - 4u);
                    float rowSum = tile[rowOff + 0u] * w[0]
                                 + tile[rowOff + 1u] * w[1]
                                 + tile[rowOff + 2u] * w[2]
                                 + tile[rowOff + 3u] * w[3]
                                 + tile[rowOff + 4u] * w[4]
                                 + tile[rowOff + 5u] * w[5]
                                 + tile[rowOff + 6u] * w[6]
                                 + tile[rowOff + 7u] * w[7]
                                 + tile[rowOff + 8u] * w[8];
                    acc = acc + rowSum * w[dy + 4];
                }
                gridOut[y * W + x] = acc;
            }, {gx, gy, 1u});
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outDst.resize(static_cast<size_t>(width) * height);
        dstBuf->Readback(outDst.data());
        ctx.DestroyRGBuilder("BenchStencilRG");
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 2D: Parallel Reduction (Grid-Stride + SubgroupAdd + AtomicAdd)
    // =========================================================================
    TimingStats RunCcinoReduceSubgroup(
        Ccino::Context& ctx,
        const std::vector<uint32_t>& input,
        int warmup,
        int iters,
        uint32_t& outSum)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
        const uint32_t count = static_cast<uint32_t>(input.size());
        auto inBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(count * sizeof(uint32_t)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto outBuf = ctx.CreateBuffer({.size = 16u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        inBuf->Copy(input.data()); inBuf->Flush();

        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchReduceRG");
        RID inRID = rgBuilder->CreateExternalBuffer(inBuf);
        RID outRID = rgBuilder->CreateExternalBuffer(outBuf);

        // Pass 0: Zero output accumulator on GPU
        rgBuilder->AddPass<"BenchZeroOutPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto dstOut = rg.Write<uint32_t>(outRID, passRID);
            rg.AddCS<{1, 1, 1}>([=]() {
                dstOut[0u] = 0u;
            }, {1u, 1u, 1u});
        });

        // Pass 1: Grid-stride Subgroup reduction + AtomicAdd
        rgBuilder->AddPass<"BenchReduceSubgroupPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto dataIn = rg.Read<uint32_t>(inRID, passRID);
            auto dataOut = rg.ReadWrite<uint32_t>(outRID, passRID);
            uint32_t n = count;
            uint32_t numGroups = 2048u;

            rg.AddCS<{256, 1, 1}>([=]() {
                CCINO_SHARED std::array<uint32_t, 32> sdata;
                uint32_t gid = Ccino::ComputeGlobalID.x;
                uint32_t stride = 256u * numGroups;

                uint32_t sum = 0u;
                for (uint32_t i = gid; i < n; i = i + stride) {
                    sum = sum + dataIn[i];
                }

                sum = Ccino::SubgroupAdd(sum);
                if (Ccino::SubgroupElect()) {
                    sdata[Ccino::SubgroupID] = sum;
                }
                Ccino::Barrier();

                if (Ccino::SubgroupID == 0u) {
                    uint32_t partial = (Ccino::SubgroupInvocationID < Ccino::NumSubgroups)
                                     ? sdata[Ccino::SubgroupInvocationID] : 0u;
                    uint32_t wgSum = Ccino::SubgroupAdd(partial);
                    if (Ccino::SubgroupElect()) {
                        Ccino::AtomicAdd(dataOut[0u], wgSum);
                    }
                }
            }, {numGroups, 1u, 1u});
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        std::array<uint32_t, 4> res{};
        outBuf->Readback(res.data());
        outSum = res[0];
        ctx.DestroyRGBuilder("BenchReduceRG");
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 2E: Hierarchical Subgroup Prefix Sum (Inclusive Scan)
    // Supports up to 256^3 = 16,777,216 elements in 5 automatic RG passes
    // =========================================================================
    TimingStats RunCcinoPrefixSumSubgroup(
        Ccino::Context& ctx,
        const std::vector<uint32_t>& input,
        int warmup,
        int iters,
        std::vector<uint32_t>& outScan)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
        const uint32_t n0 = static_cast<uint32_t>(input.size());
        const uint32_t n1 = (n0 + 255u) / 256u;
        const uint32_t n2 = (n1 + 255u) / 256u;

        auto inBuf = ctx.CreateBuffer({.size = n0 * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto outBuf = ctx.CreateBuffer({.size = n0 * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto sum1Buf = ctx.CreateBuffer({.size = std::max(n1, 1u) * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto scan1Buf = ctx.CreateBuffer({.size = std::max(n1, 1u) * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto sum2Buf = ctx.CreateBuffer({.size = std::max(n2, 1u) * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto scan2Buf = ctx.CreateBuffer({.size = std::max(n2, 1u) * 4u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto dummyBuf = ctx.CreateBuffer({.size = 16u, .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        inBuf->Copy(input.data()); inBuf->Flush();

        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchScanRG");
        RID inRID = rgBuilder->CreateExternalBuffer(inBuf);
        RID outRID = rgBuilder->CreateExternalBuffer(outBuf);
        RID sum1RID = rgBuilder->CreateExternalBuffer(sum1Buf);
        RID scan1RID = rgBuilder->CreateExternalBuffer(scan1Buf);
        RID sum2RID = rgBuilder->CreateExternalBuffer(sum2Buf);
        RID scan2RID = rgBuilder->CreateExternalBuffer(scan2Buf);
        RID dummyRID = rgBuilder->CreateExternalBuffer(dummyBuf);

        auto addBlockScanPass = [&](RID srcR, RID dstR, RID blkR, uint32_t elemCount) {
            uint32_t groups = (elemCount + 255u) / 256u;
            rgBuilder->AddPass<"BenchScanBlockPass">([srcR, dstR, blkR, elemCount, groups](Ccino::RGBuilder& rg, RID& passRID) mutable {
                auto dataIn = rg.Read<uint32_t>(srcR, passRID);
                auto dataOut = rg.Write<uint32_t>(dstR, passRID);
                auto blockSums = rg.Write<uint32_t>(blkR, passRID);
                uint32_t count = elemCount;

                rg.AddCS<{256, 1, 1}>([=]() {
                    CCINO_SHARED std::array<uint32_t, 32> sgTotals;
                    uint32_t gid = Ccino::ComputeGlobalID.x;
                    uint32_t lid = Ccino::ComputeLocalID.x;
                    uint32_t val = (gid < count) ? dataIn[gid] : 0u;

                    uint32_t sgInc = Ccino::SubgroupInclusiveAdd(val);
                    if (Ccino::SubgroupInvocationID == Ccino::SubgroupSize - 1u) {
                        sgTotals[Ccino::SubgroupID] = sgInc;
                    }
                    Ccino::Barrier();

                    if (Ccino::SubgroupID == 0u) {
                        uint32_t total = (Ccino::SubgroupInvocationID < Ccino::NumSubgroups)
                                       ? sgTotals[Ccino::SubgroupInvocationID] : 0u;
                        uint32_t scanned = Ccino::SubgroupExclusiveAdd(total);
                        if (Ccino::SubgroupInvocationID < Ccino::NumSubgroups) {
                            sgTotals[Ccino::SubgroupInvocationID] = scanned;
                        }
                    }
                    Ccino::Barrier();

                    uint32_t blockInc = sgInc + sgTotals[Ccino::SubgroupID];
                    if (gid < count) {
                        dataOut[gid] = blockInc;
                    }
                    if (lid == 255u) {
                        blockSums[Ccino::ComputeWorkGroupID.x] = blockInc;
                    }
                }, {groups, 1u, 1u});
            });
        };

        auto addOffsetPass = [&](RID dataR, RID offR, uint32_t elemCount) {
            uint32_t groups = (elemCount + 255u) / 256u;
            rgBuilder->AddPass<"BenchScanAddOffsetPass">([dataR, offR, elemCount, groups](Ccino::RGBuilder& rg, RID& passRID) mutable {
                auto data = rg.ReadWrite<uint32_t>(dataR, passRID);
                auto offsets = rg.Read<uint32_t>(offR, passRID);
                uint32_t count = elemCount;

                rg.AddCS<{256, 1, 1}>([=]() {
                    uint32_t gid = Ccino::ComputeGlobalID.x;
                    uint32_t wg = Ccino::ComputeWorkGroupID.x;
                    if (gid < count && wg > 0u) {
                        data[gid] = data[gid] + offsets[wg - 1u];
                    }
                }, {groups, 1u, 1u});
            });
        };

        addBlockScanPass(inRID, outRID, sum1RID, n0);
        if (n1 > 1u) {
            addBlockScanPass(sum1RID, scan1RID, sum2RID, n1);
            if (n2 > 1u) {
                addBlockScanPass(sum2RID, scan2RID, dummyRID, n2);
                addOffsetPass(scan1RID, scan2RID, n1);
            }
            addOffsetPass(outRID, scan1RID, n0);
        }

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outScan.resize(n0);
        outBuf->Readback(outScan.data());
        ctx.DestroyRGBuilder("BenchScanRG");
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 3A: Hardware RayQuery Path Tracing (Single-Source C++23)
    // =========================================================================
    TimingStats RunCcinoPathTrace(
        Ccino::Context& ctx,
        const SceneMeshData& scene,
        const PathTraceParams& params,
        int warmup,
        int iters,
        std::vector<uint8_t>& outRGBA)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);

        auto vertBuf = ctx.CreateBuffer({.size = static_cast<uint32_t>(scene.vertices.size() * sizeof(Vertex3D)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto idxBuf  = ctx.CreateBuffer({.size = static_cast<uint32_t>(scene.indices.size() * sizeof(uint32_t)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        auto matBuf  = ctx.CreateBuffer({.size = static_cast<uint32_t>(scene.triMaterials.size() * sizeof(TriMaterial)), .usage = Ccino::BufferUsage::Storage, .hostAccess = Ccino::RHI::HostAccess::None});
        vertBuf->Copy(scene.vertices.data()); vertBuf->Flush();
        idxBuf->Copy(scene.indices.data()); idxBuf->Flush();
        matBuf->Copy(scene.triMaterials.data()); matBuf->Flush();

        auto blas = ctx.CreateBLAS({
            .vertexBuffer  = vertBuf,
            .vertexOffset  = 0u,
            .vertexStride  = sizeof(Vertex3D),
            .vertexCount   = static_cast<uint32_t>(scene.vertices.size()),
            .indexType     = Ccino::RHI::IndexType::e32,
            .indexBuffer   = idxBuf,
            .indexCount    = static_cast<uint32_t>(scene.indices.size()),
            .geometryFlags = Ccino::RHI::GeometryFlagBits::QPAQUE,
        });
        auto tlas = ctx.CreateTLAS({
            .instances = {
                {.transform = Ccino::Mat4(1.0f), .blas = blas, .customIndex = 0u, .bCulling = false},
            }
        });

        auto outTex = ctx.CreateTexture2D({
            .width = params.width,
            .height = params.height,
            .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA8_UNorm,
            .usage = Ccino::TextureUsage::Storage | Ccino::TextureUsage::TransferSrc,
        });

        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchPathTraceRG");
        RID tlasRID = rgBuilder->CreateExternalTLAS(tlas);
        RID vertRID = rgBuilder->CreateExternalBuffer(vertBuf);
        RID idxRID  = rgBuilder->CreateExternalBuffer(idxBuf);
        RID matRID  = rgBuilder->CreateExternalBuffer(matBuf);
        RID outRID  = rgBuilder->CreateExternalTexture2D(outTex);

        const uint32_t gx = (params.width + 7u) / 8u;
        const uint32_t gy = (params.height + 7u) / 8u;

        rgBuilder->AddPass<"BenchPathTracePass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto sceneAS = rg.ReadAS(tlasRID, passRID);
            auto verts   = rg.Read<Vertex3D>(vertRID, passRID);
            auto indices = rg.Read<uint32_t>(idxRID, passRID);
            auto mats    = rg.Read<TriMaterial>(matRID, passRID);
            auto outImg  = rg.StoreUAV<Ccino::ViewType::Float>(outRID, passRID);
            PathTraceParams pt = params;

            rg.AddCS<{8, 8, 1}>([=]() {
                uint32_t px = Ccino::ComputeGlobalID.x;
                uint32_t py = Ccino::ComputeGlobalID.y;
                if (px >= pt.width || py >= pt.height) return;

                uint32_t rng = PCGHash(px + py * pt.width + pt.frameSeed * 9781u + 1u);
                Ccino::Vec3 accum(0.0f, 0.0f, 0.0f);

                for (uint32_t s = 0u; s < pt.spp; ++s) {
                    float jx = NextRand(rng);
                    float jy = NextRand(rng);
                    float ndcX = ((float(px) + jx) / float(pt.width)) * 2.0f - 1.0f;
                    float ndcY = 1.0f - ((float(py) + jy) / float(pt.height)) * 2.0f;

                    Ccino::Vec3 rayOrigin(pt.camPos.x, pt.camPos.y, pt.camPos.z);
                    Ccino::Vec3 rayDir = Ccino::Normalize(
                        Ccino::Vec3(pt.camForward.x, pt.camForward.y, pt.camForward.z)
                        + Ccino::Vec3(pt.camRight.x, pt.camRight.y, pt.camRight.z) * (ndcX * pt.camForward.w * pt.camPos.w)
                        + Ccino::Vec3(pt.camUp.x, pt.camUp.y, pt.camUp.z) * (ndcY * pt.camPos.w));

                    Ccino::Vec3 radiance(0.0f, 0.0f, 0.0f);
                    Ccino::Vec3 throughput(1.0f, 1.0f, 1.0f);

                    for (uint32_t b = 0u; b < pt.maxBounces; ++b) {
                        Ccino::RayQueryEXT rq;
                        Ccino::RayQueryInitializeEXT(rq, sceneAS, Ccino::RayFlagsOpaqueEXT, 0xFFu, rayOrigin, 0.001f, rayDir, 100.0f);
                        while (Ccino::RayQueryProceedEXT(rq)) {}

                        if (Ccino::RayQueryGetIntersectionTypeEXT(rq, true) == Ccino::RayQueryCommittedIntersectionNoneEXT) {
                            radiance = radiance + throughput * EvalSky(rayDir);
                            break;
                        }

                        uint32_t primId = uint32_t(Ccino::RayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
                        float tHit = Ccino::RayQueryGetIntersectionTEXT(rq, true);
                        Ccino::Vec2 bary = Ccino::RayQueryGetIntersectionBarycentricsEXT(rq, true);
                        float w0 = 1.0f - bary.x - bary.y;

                        uint32_t i0 = indices[primId * 3u + 0u];
                        uint32_t i1 = indices[primId * 3u + 1u];
                        uint32_t i2 = indices[primId * 3u + 2u];
                        Ccino::Vec3 n0(verts[i0].normal.x, verts[i0].normal.y, verts[i0].normal.z);
                        Ccino::Vec3 n1(verts[i1].normal.x, verts[i1].normal.y, verts[i1].normal.z);
                        Ccino::Vec3 n2(verts[i2].normal.x, verts[i2].normal.y, verts[i2].normal.z);
                        Ccino::Vec3 N = Ccino::Normalize(n0 * w0 + n1 * bary.x + n2 * bary.y);
                        if (Ccino::Dot(N, rayDir) > 0.0f) {
                            N = -N;
                        }

                        TriMaterial mat = mats[primId];
                        Ccino::Vec3 emis(mat.emissive.x, mat.emissive.y, mat.emissive.z);
                        Ccino::Vec3 alb(mat.albedo.x, mat.albedo.y, mat.albedo.z);
                        radiance = radiance + throughput * emis;
                        if (Ccino::Dot(emis, Ccino::Vec3(1.0f, 1.0f, 1.0f)) > 0.01f) {
                            break;
                        }

                        Ccino::Vec3 hitPos = rayOrigin + rayDir * tHit;
                        float u1 = NextRand(rng);
                        float u2 = NextRand(rng);
                        Ccino::Vec3 localDir = SampleCosineHemisphere(u1, u2);
                        Ccino::Vec3 nextDir = LocalToWorld(localDir, N);
                        throughput = throughput * alb;

                        if (b >= 1u) {
                            float pSurvive = Ccino::Clamp(Ccino::Max(throughput.x, Ccino::Max(throughput.y, throughput.z)), 0.05f, 0.95f);
                            if (NextRand(rng) > pSurvive) {
                                break;
                            }
                            throughput = throughput / pSurvive;
                        }

                        rayOrigin = hitPos + N * 0.0015f;
                        rayDir = nextDir;
                    }
                    accum = accum + radiance;
                }

                Ccino::Vec3 color = ToneMapACES(accum / float(pt.spp));
                color = Ccino::Pow(color, Ccino::Vec3(1.0f / 2.2f, 1.0f / 2.2f, 1.0f / 2.2f));
                outImg.Store(Ccino::IVec2(int32_t(px), int32_t(py)), Ccino::Vec4(color.x, color.y, color.z, 1.0f));
            }, {gx, gy, 1u});
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outRGBA.resize(static_cast<size_t>(params.width) * params.height * 4u);
        outTex->Readback(outRGBA.data());
        ctx.DestroyRGBuilder("BenchPathTraceRG");
        return ComputeStats(samples);
    }

    // =========================================================================
    // Suite 3B: 3D Lit Mesh Rasterization (Pixel Parity vs Native Vulkan GLSL)
    // =========================================================================
    TimingStats RunCcinoRaster(
        Ccino::Context& ctx,
        const SceneMeshData& scene,
        const RasterUniforms& uniforms,
        uint32_t width,
        uint32_t height,
        int warmup,
        int iters,
        std::vector<uint8_t>& outRGBA)
    {
        VkQueue queue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);

        auto vertBuf = ctx.CreateBuffer({
            .size = static_cast<uint32_t>(scene.rasterVerts.size() * sizeof(Vertex3D)),
            .usage = Ccino::BufferUsage::Storage,
            .hostAccess = Ccino::RHI::HostAccess::None,
        });
        vertBuf->Copy(scene.rasterVerts.data()); vertBuf->Flush();

        auto colorTex = ctx.CreateTexture2D({
            .width = width, .height = height, .mipLevels = 1,
            .format = Ccino::TextureFormat::RGBA8_UNorm,
            .usage = Ccino::TextureUsage::ColorAttachment | Ccino::TextureUsage::TransferSrc,
        });
        auto depthTex = ctx.CreateTexture2D({
            .width = width, .height = height, .mipLevels = 1,
            .format = Ccino::TextureFormat::D32_Float,
            .usage = Ccino::TextureUsage::DepthAttachment,
        });

        Ccino::RGBuilder* rgBuilder = ctx.CreateRGBuilder("BenchRasterRG");
        RID vertRID = rgBuilder->CreateExternalBuffer(vertBuf);
        RID colorRID = rgBuilder->CreateExternalTexture2D(colorTex);
        RID depthRID = rgBuilder->CreateExternalTexture2D(depthTex);

        rgBuilder->AddPass<"BenchRasterPass">([&](Ccino::RGBuilder& rg, RID& passRID) {
            auto verts = rg.Read<Vertex3D>(vertRID, passRID);
            RasterUniforms ubo = uniforms;
            auto colorRT = rg.RTView(colorRID, passRID, Ccino::LoadOp::Clear, Ccino::ClearColor{{0.04f, 0.05f, 0.07f, 1.0f}});
            auto depthRT = rg.RTView(depthRID, passRID, Ccino::LoadOp::Clear, Ccino::ClearDepthStencil{1.0f, 0u});

            auto vs = [=](Ccino::Vec3& vWorldPos, Ccino::Vec3& vNormal, Ccino::Vec4& vColor) {
                Vertex3D v = verts[uint32_t(Ccino::VertexIndex)];
                Ccino::Position = ubo.mvp * v.pos;
                vWorldPos = Ccino::Vec3(v.pos.x, v.pos.y, v.pos.z);
                vNormal = Ccino::Vec3(v.normal.x, v.normal.y, v.normal.z);
                vColor = v.color;
            };
            auto fs = [=](const Ccino::Vec3& vWorldPos, const Ccino::Vec3& vNormal, const Ccino::Vec4& vColor, Ccino::Vec4& outColor) {
                Ccino::Vec3 N = Ccino::Normalize(vNormal);
                Ccino::Vec3 V = Ccino::Normalize(Ccino::Vec3(ubo.viewPos.x, ubo.viewPos.y, ubo.viewPos.z) - vWorldPos);
                Ccino::Vec3 L = Ccino::Normalize(Ccino::Vec3(ubo.lightDir.x, ubo.lightDir.y, ubo.lightDir.z));
                Ccino::Vec3 lit = EvalBlinnPhong(
                    N, V, L,
                    Ccino::Vec3(vColor.x, vColor.y, vColor.z),
                    Ccino::Vec3(ubo.lightColor.x, ubo.lightColor.y, ubo.lightColor.z),
                    Ccino::Vec3(ubo.ambientColor.x, ubo.ambientColor.y, ubo.ambientColor.z),
                    vColor.w);
                Ccino::Vec3 mapped = ToneMapACES(lit);
                outColor = Ccino::Vec4(mapped.x, mapped.y, mapped.z, 1.0f);
            };

            Ccino::GraphicsSetting setting{};
            setting.drawCounts = static_cast<uint32_t>(scene.rasterVerts.size());
            setting.depthTestEnable = true;
            setting.depthWriteEnable = true;
            setting.depthCompareOp = Ccino::CompareOp::LessOrEqual;
            setting.cullMode = Ccino::CullMode::None;
            rg.AddVSAndFS<"Raster3D">(vs, fs, setting, {colorRT}, &depthRT);
        });

        for (int i = 0; i < warmup; ++i) {
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            ctx.GetRHIContext().Tick();
        }
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            rgBuilder->Run();
            vkQueueWaitIdle(queue);
            auto t1 = std::chrono::steady_clock::now();
            ctx.GetRHIContext().Tick();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outRGBA.resize(static_cast<size_t>(width) * height * 4u);
        colorTex->Readback(outRGBA.data());
        ctx.DestroyRGBuilder("BenchRasterRG");
        return ComputeStats(samples);
    }

} // namespace ThesisBench
