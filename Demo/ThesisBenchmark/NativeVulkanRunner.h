#pragma once
#include "CcinoBenchmarks.h"
#include "RHI/Core.h"

#include <string>
#include <vector>

namespace ThesisBench {

    struct PipelineCacheMetrics {
        size_t shaderCount = 0;
        size_t cacheBlobBytes = 0;
        double noCacheColdMs = 0.0;
        double cacheColdBuildMs = 0.0;
        double cacheWarmRebuildMs = 0.0;
        double speedupWarmVsCold = 1.0;
    };

    class NativeVulkanRunner {
    public:
        explicit NativeVulkanRunner(Ccino::RHI::Core& core, const std::string& glslDir);
        ~NativeVulkanRunner();

        TimingStats RunMatMul(
            const std::vector<float>& A,
            const std::vector<float>& B,
            uint32_t N,
            bool useTiled,
            int warmup,
            int iters,
            std::vector<float>& outC);

        TimingStats RunStencil(
            const std::vector<float>& src,
            uint32_t width,
            uint32_t height,
            bool useTiled,
            int warmup,
            int iters,
            std::vector<float>& outDst);

        TimingStats RunReduceTree(
            const std::vector<uint32_t>& input,
            int warmup,
            int iters,
            uint32_t& outSum);

        TimingStats RunReduceSubgroup(
            const std::vector<uint32_t>& input,
            int warmup,
            int iters,
            uint32_t& outSum);

        TimingStats RunPrefixSum(
            const std::vector<uint32_t>& input,
            bool useSubgroup,
            int warmup,
            int iters,
            std::vector<uint32_t>& outScan);

        TimingStats RunPathTrace(
            const SceneMeshData& scene,
            const PathTraceParams& params,
            bool useOptimized,
            int warmup,
            int iters,
            std::vector<uint8_t>& outRGBA);

        TimingStats RunRaster(
            const SceneMeshData& scene,
            const RasterUniforms& uniforms,
            uint32_t width,
            uint32_t height,
            int warmup,
            int iters,
            std::vector<uint8_t>& outRGBA);

        PipelineCacheMetrics RunPipelineCacheBenchmark(
            const std::vector<std::string>& spvPaths,
            const std::string& cacheFilePath);

    private:
        struct RawBuffer {
            VkBuffer buffer = VK_NULL_HANDLE;
            VmaAllocation alloc = VK_NULL_HANDLE;
            VkDeviceSize size = 0;
        };

        struct RawImage {
            VkImage image = VK_NULL_HANDLE;
            VkImageView view = VK_NULL_HANDLE;
            VmaAllocation alloc = VK_NULL_HANDLE;
            uint32_t width = 0;
            uint32_t height = 0;
            VkFormat format = VK_FORMAT_UNDEFINED;
        };

        RawBuffer CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible = false);
        void DestroyBuffer(RawBuffer& buf);
        void UploadBuffer(const void* src, RawBuffer& dst, VkDeviceSize size);
        void ReadbackBuffer(const RawBuffer& src, void* dst, VkDeviceSize size);
        uint64_t GetBufferAddress(VkBuffer buf) const;

        RawImage CreateImage2D(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect);
        void DestroyImage2D(RawImage& img);
        void ReadbackImageRGBA8(const RawImage& img, VkImageLayout currentLayout, std::vector<uint8_t>& outRGBA);

        VkShaderModule LoadGlslShaderModule(const std::string& fileName, Ccino::ShaderType stage);
        void SubmitImmediate(const std::function<void(VkCommandBuffer)>& recordFn);

        Ccino::RHI::Core& m_core;
        VkDevice m_device = VK_NULL_HANDLE;
        VmaAllocator m_allocator = VK_NULL_HANDLE;
        VkQueue m_queue = VK_NULL_HANDLE;
        uint32_t m_queueFamily = 0;
        VkCommandPool m_cmdPool = VK_NULL_HANDLE;
        VkCommandBuffer m_cmdBuf = VK_NULL_HANDLE;
        std::string m_glslDir;
    };

} // namespace ThesisBench
