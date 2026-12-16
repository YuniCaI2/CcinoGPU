#include "NativeVulkanRunner.h"
#include "GLSLCompiler/GLSLCompiler.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <numeric>
#include <stdexcept>

namespace ThesisBench {

    namespace {
        TimingStats CalcStats(std::vector<double>& samples) {
            TimingStats st{};
            if (samples.empty()) return st;
            std::sort(samples.begin(), samples.end());
            st.minMs = samples.front();
            st.medianMs = samples[samples.size() / 2];
            st.meanMs = std::accumulate(samples.begin(), samples.end(), 0.0) / static_cast<double>(samples.size());
            return st;
        }

        std::string ReadFileStr(const std::string& path) {
            std::ifstream ifs(path, std::ios::binary);
            if (!ifs) throw std::runtime_error("Failed to open shader file: " + path);
            return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        }

        std::vector<uint32_t> ReadSpvFile(const std::string& path) {
            std::ifstream ifs(path, std::ios::binary | std::ios::ate);
            if (!ifs) throw std::runtime_error("Failed to open SPV file: " + path);
            const std::streamsize sz = ifs.tellg();
            ifs.seekg(0, std::ios::beg);
            std::vector<uint32_t> words(static_cast<size_t>(sz) / 4u);
            ifs.read(reinterpret_cast<char*>(words.data()), sz);
            return words;
        }

        void InsertComputeBarrier(VkCommandBuffer cmd) {
            VkMemoryBarrier2 barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            VkDependencyInfo dep{};
            dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.memoryBarrierCount = 1;
            dep.pMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(cmd, &dep);
        }

        void TransitionImage(
            VkCommandBuffer cmd,
            VkImage image,
            VkImageAspectFlags aspect,
            VkImageLayout oldLayout,
            VkImageLayout newLayout,
            VkPipelineStageFlags2 srcStage,
            VkAccessFlags2 srcAccess,
            VkPipelineStageFlags2 dstStage,
            VkAccessFlags2 dstAccess)
        {
            VkImageMemoryBarrier2 b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            b.srcStageMask = srcStage;
            b.srcAccessMask = srcAccess;
            b.dstStageMask = dstStage;
            b.dstAccessMask = dstAccess;
            b.oldLayout = oldLayout;
            b.newLayout = newLayout;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = {aspect, 0, 1, 0, 1};
            VkDependencyInfo dep{};
            dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.imageMemoryBarrierCount = 1;
            dep.pImageMemoryBarriers = &b;
            vkCmdPipelineBarrier2(cmd, &dep);
        }
    } // namespace

    NativeVulkanRunner::NativeVulkanRunner(Ccino::RHI::Core& core, const std::string& glslDir)
        : m_core(core),
          m_device(core.GetVkDevice()),
          m_allocator(core.GetVmaAllocator()),
          m_queue(core.GetVkQueue(CommandQueueType::GRAPHICS)),
          m_queueFamily(core.GetGraphicsQueueFamilyIndex()),
          m_glslDir(glslDir)
    {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_queueFamily;
        VULKAN_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_cmdPool));

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = m_cmdPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        VULKAN_CHECK(vkAllocateCommandBuffers(m_device, &allocInfo, &m_cmdBuf));
    }

    NativeVulkanRunner::~NativeVulkanRunner() {
        if (m_cmdPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, m_cmdPool, nullptr);
        }
    }

    NativeVulkanRunner::RawBuffer NativeVulkanRunner::CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) {
        RawBuffer out{};
        out.size = size;
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = std::max<VkDeviceSize>(size, 16u);
        bi.usage = usage;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo ai{};
        if (hostVisible) {
            ai.usage = VMA_MEMORY_USAGE_AUTO;
            ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        } else {
            ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        }
        VULKAN_CHECK(vmaCreateBuffer(m_allocator, &bi, &ai, &out.buffer, &out.alloc, nullptr));
        return out;
    }

    void NativeVulkanRunner::DestroyBuffer(RawBuffer& buf) {
        if (buf.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, buf.buffer, buf.alloc);
            buf.buffer = VK_NULL_HANDLE;
            buf.alloc = VK_NULL_HANDLE;
        }
    }

    void NativeVulkanRunner::UploadBuffer(const void* src, RawBuffer& dst, VkDeviceSize size) {
        RawBuffer staging = CreateBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        void* mapped = nullptr;
        VULKAN_CHECK(vmaMapMemory(m_allocator, staging.alloc, &mapped));
        std::memcpy(mapped, src, size);
        vmaUnmapMemory(m_allocator, staging.alloc);
        vmaFlushAllocation(m_allocator, staging.alloc, 0, size);

        SubmitImmediate([&](VkCommandBuffer cmd) {
            VkBufferCopy region{0, 0, size};
            vkCmdCopyBuffer(cmd, staging.buffer, dst.buffer, 1, &region);
        });
        DestroyBuffer(staging);
    }

    void NativeVulkanRunner::ReadbackBuffer(const RawBuffer& src, void* dst, VkDeviceSize size) {
        RawBuffer staging = CreateBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        SubmitImmediate([&](VkCommandBuffer cmd) {
            VkBufferCopy region{0, 0, size};
            vkCmdCopyBuffer(cmd, src.buffer, staging.buffer, 1, &region);
        });
        void* mapped = nullptr;
        vmaInvalidateAllocation(m_allocator, staging.alloc, 0, size);
        VULKAN_CHECK(vmaMapMemory(m_allocator, staging.alloc, &mapped));
        std::memcpy(dst, mapped, size);
        vmaUnmapMemory(m_allocator, staging.alloc);
        DestroyBuffer(staging);
    }

    uint64_t NativeVulkanRunner::GetBufferAddress(VkBuffer buf) const {
        VkBufferDeviceAddressInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        info.buffer = buf;
        return vkGetBufferDeviceAddress(m_device, &info);
    }

    NativeVulkanRunner::RawImage NativeVulkanRunner::CreateImage2D(
        uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect)
    {
        RawImage img{};
        img.width = w; img.height = h; img.format = fmt;
        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = fmt;
        ci.extent = {w, h, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = usage;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VULKAN_CHECK(vmaCreateImage(m_allocator, &ci, &ai, &img.image, &img.alloc, nullptr));

        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        VULKAN_CHECK(vkCreateImageView(m_device, &vi, nullptr, &img.view));
        return img;
    }

    void NativeVulkanRunner::DestroyImage2D(RawImage& img) {
        if (img.view != VK_NULL_HANDLE) vkDestroyImageView(m_device, img.view, nullptr);
        if (img.image != VK_NULL_HANDLE) vmaDestroyImage(m_allocator, img.image, img.alloc);
        img.view = VK_NULL_HANDLE;
        img.image = VK_NULL_HANDLE;
    }

    void NativeVulkanRunner::ReadbackImageRGBA8(const RawImage& img, VkImageLayout currentLayout, std::vector<uint8_t>& outRGBA) {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(img.width) * img.height * 4u;
        RawBuffer staging = CreateBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        SubmitImmediate([&](VkCommandBuffer cmd) {
            TransitionImage(cmd, img.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            currentLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {img.width, img.height, 1};
            vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);
        });
        outRGBA.resize(bytes);
        void* mapped = nullptr;
        vmaInvalidateAllocation(m_allocator, staging.alloc, 0, bytes);
        VULKAN_CHECK(vmaMapMemory(m_allocator, staging.alloc, &mapped));
        std::memcpy(outRGBA.data(), mapped, bytes);
        vmaUnmapMemory(m_allocator, staging.alloc);
        DestroyBuffer(staging);
    }

    VkShaderModule NativeVulkanRunner::LoadGlslShaderModule(const std::string& fileName, Ccino::ShaderType stage) {
        std::string src = ReadFileStr(m_glslDir + "/" + fileName);
        std::vector<uint32_t> spv = Ccino::GLSLCompiler::CompileToSpv(fileName, src, stage);
        VkShaderModuleCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        ci.codeSize = spv.size() * sizeof(uint32_t);
        ci.pCode = spv.data();
        VkShaderModule mod = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateShaderModule(m_device, &ci, nullptr, &mod));
        return mod;
    }

    void NativeVulkanRunner::SubmitImmediate(const std::function<void(VkCommandBuffer)>& recordFn) {
        VULKAN_CHECK(vkResetCommandBuffer(m_cmdBuf, 0));
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VULKAN_CHECK(vkBeginCommandBuffer(m_cmdBuf, &bi));
        recordFn(m_cmdBuf);
        VULKAN_CHECK(vkEndCommandBuffer(m_cmdBuf));

        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &m_cmdBuf;
        VULKAN_CHECK(vkQueueSubmit(m_queue, 1, &si, VK_NULL_HANDLE));
        VULKAN_CHECK(vkQueueWaitIdle(m_queue));
    }

    // =========================================================================
    // Native MatMul (Naive or Tiled)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunMatMul(
        const std::vector<float>& A, const std::vector<float>& B,
        uint32_t N, bool useTiled, int warmup, int iters, std::vector<float>& outC)
    {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(N) * N * sizeof(float);
        RawBuffer bufA = CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer bufB = CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer bufC = CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        UploadBuffer(A.data(), bufA, bytes);
        UploadBuffer(B.data(), bufB, bytes);

        std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
        for (uint32_t i = 0; i < 3; ++i) {
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        }
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 1, &pcRange};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule mod = LoadGlslShaderModule(useTiled ? "matmul_tiled.comp" : "matmul_naive.comp", Ccino::ShaderType::Compute);
        VkComputePipelineCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipe));

        VkDescriptorPoolSize poolSz{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3};
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &poolSz};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));

        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &dsl};
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, &ds));

        std::array<VkDescriptorBufferInfo, 3> bInfos = {
            VkDescriptorBufferInfo{bufA.buffer, 0, bytes},
            VkDescriptorBufferInfo{bufB.buffer, 0, bytes},
            VkDescriptorBufferInfo{bufC.buffer, 0, bytes},
        };
        std::array<VkWriteDescriptorSet, 3> writes{};
        for (uint32_t i = 0; i < 3; ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bInfos[i], nullptr};
        }
        vkUpdateDescriptorSets(m_device, 3, writes.data(), 0, nullptr);

        const uint32_t groups = (N + 15u) / 16u;
        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
                vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t), &N);
                vkCmdDispatch(cmd, groups, groups, 1);
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outC.resize(static_cast<size_t>(N) * N);
        ReadbackBuffer(bufC, outC.data(), bytes);

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, mod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyBuffer(bufA); DestroyBuffer(bufB); DestroyBuffer(bufC);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native 2D Stencil (Naive or Tiled)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunStencil(
        const std::vector<float>& src, uint32_t width, uint32_t height,
        bool useTiled, int warmup, int iters, std::vector<float>& outDst)
    {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * sizeof(float);
        RawBuffer bufIn = CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer bufOut = CreateBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        UploadBuffer(src.data(), bufIn, bytes);

        std::array<VkDescriptorSetLayoutBinding, 2> bindings = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        struct PushDims { uint32_t w, h; } pushDims{width, height};
        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushDims)};
        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 1, &pcRange};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule mod = LoadGlslShaderModule(useTiled ? "stencil_tiled.comp" : "stencil_naive.comp", Ccino::ShaderType::Compute);
        VkComputePipelineCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipe));

        VkDescriptorPoolSize poolSz{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &poolSz};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &dsl};
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, &ds));

        std::array<VkDescriptorBufferInfo, 2> bInfos = {
            VkDescriptorBufferInfo{bufIn.buffer, 0, bytes},
            VkDescriptorBufferInfo{bufOut.buffer, 0, bytes},
        };
        std::array<VkWriteDescriptorSet, 2> writes{};
        for (uint32_t i = 0; i < 2; ++i) {
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bInfos[i], nullptr};
        }
        vkUpdateDescriptorSets(m_device, 2, writes.data(), 0, nullptr);

        const uint32_t gx = (width + 15u) / 16u;
        const uint32_t gy = (height + 15u) / 16u;
        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
                vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushDims), &pushDims);
                vkCmdDispatch(cmd, gx, gy, 1);
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outDst.resize(static_cast<size_t>(width) * height);
        ReadbackBuffer(bufOut, outDst.data(), bytes);

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, mod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyBuffer(bufIn); DestroyBuffer(bufOut);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native Reduction: Multi-Pass Shared-Memory Tree Baseline
    // =========================================================================
    TimingStats NativeVulkanRunner::RunReduceTree(
        const std::vector<uint32_t>& input, int warmup, int iters, uint32_t& outSum)
    {
        const uint32_t count = static_cast<uint32_t>(input.size());
        const VkDeviceSize inBytes = static_cast<VkDeviceSize>(count) * 4u;
        const uint32_t pingCount = (count + 255u) / 256u;
        const VkDeviceSize pingBytes = std::max<VkDeviceSize>(pingCount * 4u, 16u);

        RawBuffer bufIn = CreateBuffer(inBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer bufA  = CreateBuffer(pingBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        RawBuffer bufB  = CreateBuffer(pingBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        UploadBuffer(input.data(), bufIn, inBytes);

        std::array<VkDescriptorSetLayoutBinding, 2> bindings = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 1, &pcRange};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule mod = LoadGlslShaderModule("reduce_tree.comp", Ccino::ShaderType::Compute);
        VkComputePipelineCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipe));

        VkDescriptorPoolSize poolSz{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6};
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 3, 1, &poolSz};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));

        std::array<VkDescriptorSetLayout, 3> layouts = {dsl, dsl, dsl};
        std::array<VkDescriptorSet, 3> sets{};
        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 3, layouts.data()};
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, sets.data()));

        auto bindPair = [&](VkDescriptorSet ds, const RawBuffer& r, const RawBuffer& w) {
            VkDescriptorBufferInfo bi0{r.buffer, 0, r.size};
            VkDescriptorBufferInfo bi1{w.buffer, 0, w.size};
            std::array<VkWriteDescriptorSet, 2> ws = {
                VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi0, nullptr},
                VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi1, nullptr},
            };
            vkUpdateDescriptorSets(m_device, 2, ws.data(), 0, nullptr);
        };
        bindPair(sets[0], bufIn, bufA);
        bindPair(sets[1], bufA, bufB);
        bindPair(sets[2], bufB, bufA);

        int finalInA = 1;
        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                uint32_t cur = count;
                int step = 0;
                while (cur > 1u) {
                    uint32_t groups = (cur + 255u) / 256u;
                    VkDescriptorSet ds = (step == 0) ? sets[0] : ((step % 2 == 1) ? sets[1] : sets[2]);
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
                    vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t), &cur);
                    vkCmdDispatch(cmd, groups, 1, 1);
                    if (groups > 1u) InsertComputeBarrier(cmd);
                    finalInA = (step == 0 || step % 2 == 0) ? 1 : 0;
                    cur = groups;
                    ++step;
                }
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        uint32_t res = 0;
        ReadbackBuffer(finalInA ? bufA : bufB, &res, sizeof(uint32_t));
        outSum = res;

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, mod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyBuffer(bufIn); DestroyBuffer(bufA); DestroyBuffer(bufB);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native Reduction: Single-Pass Grid-Stride Subgroup + AtomicAdd (Parity)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunReduceSubgroup(
        const std::vector<uint32_t>& input, int warmup, int iters, uint32_t& outSum)
    {
        const uint32_t count = static_cast<uint32_t>(input.size());
        const VkDeviceSize inBytes = static_cast<VkDeviceSize>(count) * 4u;
        RawBuffer bufIn  = CreateBuffer(inBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer bufOut = CreateBuffer(16u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        UploadBuffer(input.data(), bufIn, inBytes);

        std::array<VkDescriptorSetLayoutBinding, 2> bindings = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        struct PushReduce { uint32_t count, numGroups; } push{count, 2048u};
        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushReduce)};
        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 1, &pcRange};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule mod = LoadGlslShaderModule("reduce_subgroup.comp", Ccino::ShaderType::Compute);
        VkComputePipelineCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipe));

        VkDescriptorPoolSize poolSz{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 1, &poolSz};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &dsl};
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, &ds));

        VkDescriptorBufferInfo bi0{bufIn.buffer, 0, inBytes};
        VkDescriptorBufferInfo bi1{bufOut.buffer, 0, 16u};
        std::array<VkWriteDescriptorSet, 2> ws = {
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi0, nullptr},
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi1, nullptr},
        };
        vkUpdateDescriptorSets(m_device, 2, ws.data(), 0, nullptr);

        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdFillBuffer(cmd, bufOut.buffer, 0, 16u, 0u);
                VkMemoryBarrier2 tb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr,
                                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
                VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, 0, 1, &tb, 0, nullptr, 0, nullptr};
                vkCmdPipelineBarrier2(cmd, &dep);

                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
                vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushReduce), &push);
                vkCmdDispatch(cmd, push.numGroups, 1, 1);
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        uint32_t res = 0;
        ReadbackBuffer(bufOut, &res, sizeof(uint32_t));
        outSum = res;

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, mod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyBuffer(bufIn); DestroyBuffer(bufOut);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native Prefix Sum (Naive Hillis-Steele OR Subgroup Hierarchical Scan)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunPrefixSum(
        const std::vector<uint32_t>& input, bool useSubgroup, int warmup, int iters, std::vector<uint32_t>& outScan)
    {
        const uint32_t n0 = static_cast<uint32_t>(input.size());
        const uint32_t n1 = (n0 + 255u) / 256u;
        const uint32_t n2 = (n1 + 255u) / 256u;

        RawBuffer inBuf    = CreateBuffer(n0 * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer outBuf   = CreateBuffer(n0 * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        RawBuffer sum1Buf  = CreateBuffer(std::max(n1, 1u) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        RawBuffer scan1Buf = CreateBuffer(std::max(n1, 1u) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        RawBuffer sum2Buf  = CreateBuffer(std::max(n2, 1u) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        RawBuffer scan2Buf = CreateBuffer(std::max(n2, 1u) * 4u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        RawBuffer dummyBuf = CreateBuffer(16u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        UploadBuffer(input.data(), inBuf, n0 * 4u);

        std::array<VkDescriptorSetLayoutBinding, 3> b3 = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        std::array<VkDescriptorSetLayoutBinding, 2> b2 = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayout dslScan = VK_NULL_HANDLE, dslAdd = VK_NULL_HANDLE;
        VkDescriptorSetLayoutCreateInfo dslInfo3{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, b3.data()};
        VkDescriptorSetLayoutCreateInfo dslInfo2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, b2.data()};
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo3, nullptr, &dslScan));
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo2, nullptr, &dslAdd));

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayout plScan = VK_NULL_HANDLE, plAdd = VK_NULL_HANDLE;
        VkPipelineLayoutCreateInfo plInfoScan{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dslScan, 1, &pcRange};
        VkPipelineLayoutCreateInfo plInfoAdd{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dslAdd, 1, &pcRange};
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfoScan, nullptr, &plScan));
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfoAdd, nullptr, &plAdd));

        VkShaderModule modScan = LoadGlslShaderModule(useSubgroup ? "scan_block_subgroup.comp" : "scan_block_naive.comp", Ccino::ShaderType::Compute);
        VkShaderModule modAdd  = LoadGlslShaderModule("scan_add_offset.comp", Ccino::ShaderType::Compute);

        VkComputePipelineCreateInfo cpScan{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, nullptr, 0,
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, modScan, "main", nullptr}, plScan, VK_NULL_HANDLE, 0};
        VkComputePipelineCreateInfo cpAdd{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, nullptr, 0,
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, modAdd, "main", nullptr}, plAdd, VK_NULL_HANDLE, 0};
        VkPipeline pipeScan = VK_NULL_HANDLE, pipeAdd = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpScan, nullptr, &pipeScan));
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpAdd, nullptr, &pipeAdd));

        VkDescriptorPoolSize poolSz{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16};
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 5, 1, &poolSz};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));

        auto allocSet = [&](VkDescriptorSetLayout layout) {
            VkDescriptorSet ds = VK_NULL_HANDLE;
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &layout};
            VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &ai, &ds));
            return ds;
        };
        auto bind3 = [&](VkDescriptorSet ds, const RawBuffer& a, const RawBuffer& b, const RawBuffer& c) {
            VkDescriptorBufferInfo bi[3] = {{a.buffer,0,a.size},{b.buffer,0,b.size},{c.buffer,0,c.size}};
            VkWriteDescriptorSet ws[3]{};
            for (uint32_t i = 0; i < 3; ++i) ws[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[i], nullptr};
            vkUpdateDescriptorSets(m_device, 3, ws, 0, nullptr);
        };
        auto bind2 = [&](VkDescriptorSet ds, const RawBuffer& a, const RawBuffer& b) {
            VkDescriptorBufferInfo bi[2] = {{a.buffer,0,a.size},{b.buffer,0,b.size}};
            VkWriteDescriptorSet ws[2]{};
            for (uint32_t i = 0; i < 2; ++i) ws[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[i], nullptr};
            vkUpdateDescriptorSets(m_device, 2, ws, 0, nullptr);
        };

        VkDescriptorSet dsS0 = allocSet(dslScan); bind3(dsS0, inBuf, outBuf, sum1Buf);
        VkDescriptorSet dsS1 = allocSet(dslScan); bind3(dsS1, sum1Buf, scan1Buf, sum2Buf);
        VkDescriptorSet dsS2 = allocSet(dslScan); bind3(dsS2, sum2Buf, scan2Buf, dummyBuf);
        VkDescriptorSet dsA1 = allocSet(dslAdd);  bind2(dsA1, scan1Buf, scan2Buf);
        VkDescriptorSet dsA0 = allocSet(dslAdd);  bind2(dsA0, outBuf, scan1Buf);

        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeScan);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plScan, 0, 1, &dsS0, 0, nullptr);
                vkCmdPushConstants(cmd, plScan, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n0);
                vkCmdDispatch(cmd, n1, 1, 1);

                if (n1 > 1u) {
                    InsertComputeBarrier(cmd);
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plScan, 0, 1, &dsS1, 0, nullptr);
                    vkCmdPushConstants(cmd, plScan, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n1);
                    vkCmdDispatch(cmd, n2, 1, 1);

                    if (n2 > 1u) {
                        InsertComputeBarrier(cmd);
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plScan, 0, 1, &dsS2, 0, nullptr);
                        vkCmdPushConstants(cmd, plScan, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n2);
                        vkCmdDispatch(cmd, (n2 + 255u) / 256u, 1, 1);

                        InsertComputeBarrier(cmd);
                        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeAdd);
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plAdd, 0, 1, &dsA1, 0, nullptr);
                        vkCmdPushConstants(cmd, plAdd, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n1);
                        vkCmdDispatch(cmd, n2, 1, 1);
                    }
                    InsertComputeBarrier(cmd);
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeAdd);
                    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, plAdd, 0, 1, &dsA0, 0, nullptr);
                    vkCmdPushConstants(cmd, plAdd, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &n0);
                    vkCmdDispatch(cmd, n1, 1, 1);
                }
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        outScan.resize(n0);
        ReadbackBuffer(outBuf, outScan.data(), n0 * 4u);

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipeScan, nullptr);
        vkDestroyPipeline(m_device, pipeAdd, nullptr);
        vkDestroyShaderModule(m_device, modScan, nullptr);
        vkDestroyShaderModule(m_device, modAdd, nullptr);
        vkDestroyPipelineLayout(m_device, plScan, nullptr);
        vkDestroyPipelineLayout(m_device, plAdd, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dslScan, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dslAdd, nullptr);
        DestroyBuffer(inBuf); DestroyBuffer(outBuf); DestroyBuffer(sum1Buf);
        DestroyBuffer(scan1Buf); DestroyBuffer(sum2Buf); DestroyBuffer(scan2Buf); DestroyBuffer(dummyBuf);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native Hardware RayQuery Path Tracing (Baseline OR Optimized)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunPathTrace(
        const SceneMeshData& scene, const PathTraceParams& params, bool useOptimized,
        int warmup, int iters, std::vector<uint8_t>& outRGBA)
    {
        const VkBufferUsageFlags asInputUsage =
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_TRANSFER_DST_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

        const VkDeviceSize vBytes = scene.vertices.size() * sizeof(Vertex3D);
        const VkDeviceSize iBytes = scene.indices.size() * sizeof(uint32_t);
        const VkDeviceSize mBytes = scene.triMaterials.size() * sizeof(TriMaterial);

        RawBuffer vBuf = CreateBuffer(vBytes, asInputUsage);
        RawBuffer iBuf = CreateBuffer(iBytes, asInputUsage);
        RawBuffer mBuf = CreateBuffer(mBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        UploadBuffer(scene.vertices.data(), vBuf, vBytes);
        UploadBuffer(scene.indices.data(), iBuf, iBytes);
        UploadBuffer(scene.triMaterials.data(), mBuf, mBytes);

        // Build native BLAS
        VkAccelerationStructureGeometryTrianglesDataKHR triData{};
        triData.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        triData.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        triData.vertexData.deviceAddress = GetBufferAddress(vBuf.buffer);
        triData.vertexStride = sizeof(Vertex3D);
        triData.maxVertex = static_cast<uint32_t>(scene.vertices.size() - 1u);
        triData.indexType = VK_INDEX_TYPE_UINT32;
        triData.indexData.deviceAddress = GetBufferAddress(iBuf.buffer);

        VkAccelerationStructureGeometryKHR blasGeom{};
        blasGeom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        blasGeom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        blasGeom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        blasGeom.geometry.triangles = triData;

        const uint32_t primCount = static_cast<uint32_t>(scene.indices.size() / 3u);
        VkAccelerationStructureBuildGeometryInfoKHR blasBuildInfo{};
        blasBuildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        blasBuildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        blasBuildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        blasBuildInfo.geometryCount = 1;
        blasBuildInfo.pGeometries = &blasGeom;

        VkAccelerationStructureBuildSizesInfoKHR blasSizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        m_core.vkGetAccelerationStructureBuildSizesKHR(
            m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &blasBuildInfo, &primCount, &blasSizes);

        RawBuffer blasBuf = CreateBuffer(blasSizes.accelerationStructureSize,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        RawBuffer blasScratch = CreateBuffer(blasSizes.buildScratchSize + 256u,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);

        VkAccelerationStructureCreateInfoKHR blasCI{};
        blasCI.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        blasCI.buffer = blasBuf.buffer;
        blasCI.size = blasSizes.accelerationStructureSize;
        blasCI.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
        VULKAN_CHECK(m_core.vkCreateAccelerationStructureKHR(m_device, &blasCI, nullptr, &blas));

        const uint64_t scratchAlign = std::max<uint64_t>(256u, m_core.GetAccelerationStructureProperties().minAccelerationStructureScratchOffsetAlignment);
        auto alignAddr = [&](uint64_t addr) { return (addr + scratchAlign - 1u) & ~(scratchAlign - 1u); };

        blasBuildInfo.dstAccelerationStructure = blas;
        blasBuildInfo.scratchData.deviceAddress = alignAddr(GetBufferAddress(blasScratch.buffer));
        VkAccelerationStructureBuildRangeInfoKHR blasRange{primCount, 0, 0, 0};
        const VkAccelerationStructureBuildRangeInfoKHR* pBlasRange = &blasRange;
        SubmitImmediate([&](VkCommandBuffer cmd) {
            m_core.vkCmdBuildAccelerationStructuresKHR(cmd, 1, &blasBuildInfo, &pBlasRange);
        });
        DestroyBuffer(blasScratch);

        VkAccelerationStructureDeviceAddressInfoKHR blasAddrInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, blas};
        uint64_t blasAddr = m_core.vkGetAccelerationStructureDeviceAddressKHR(m_device, &blasAddrInfo);

        // Build native TLAS
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform.matrix[0][0] = 1.0f;
        inst.transform.matrix[1][1] = 1.0f;
        inst.transform.matrix[2][2] = 1.0f;
        inst.mask = 0xFF;
        inst.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        inst.accelerationStructureReference = blasAddr;

        RawBuffer instBuf = CreateBuffer(sizeof(inst),
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        UploadBuffer(&inst, instBuf, sizeof(inst));

        VkAccelerationStructureGeometryKHR tlasGeom{};
        tlasGeom.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        tlasGeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        tlasGeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        tlasGeom.geometry.instances.data.deviceAddress = GetBufferAddress(instBuf.buffer);

        uint32_t instCount = 1u;
        VkAccelerationStructureBuildGeometryInfoKHR tlasBuildInfo{};
        tlasBuildInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        tlasBuildInfo.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        tlasBuildInfo.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        tlasBuildInfo.geometryCount = 1;
        tlasBuildInfo.pGeometries = &tlasGeom;

        VkAccelerationStructureBuildSizesInfoKHR tlasSizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        m_core.vkGetAccelerationStructureBuildSizesKHR(
            m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlasBuildInfo, &instCount, &tlasSizes);

        RawBuffer tlasBuf = CreateBuffer(tlasSizes.accelerationStructureSize,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
        RawBuffer tlasScratch = CreateBuffer(tlasSizes.buildScratchSize + 256u,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);

        VkAccelerationStructureCreateInfoKHR tlasCI{};
        tlasCI.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        tlasCI.buffer = tlasBuf.buffer;
        tlasCI.size = tlasSizes.accelerationStructureSize;
        tlasCI.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
        VULKAN_CHECK(m_core.vkCreateAccelerationStructureKHR(m_device, &tlasCI, nullptr, &tlas));

        tlasBuildInfo.dstAccelerationStructure = tlas;
        tlasBuildInfo.scratchData.deviceAddress = alignAddr(GetBufferAddress(tlasScratch.buffer));
        VkAccelerationStructureBuildRangeInfoKHR tlasRange{1u, 0, 0, 0};
        const VkAccelerationStructureBuildRangeInfoKHR* pTlasRange = &tlasRange;
        SubmitImmediate([&](VkCommandBuffer cmd) {
            m_core.vkCmdBuildAccelerationStructuresKHR(cmd, 1, &tlasBuildInfo, &pTlasRange);
        });
        DestroyBuffer(tlasScratch);
        DestroyBuffer(instBuf);

        RawImage outImg = CreateImage2D(params.width, params.height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        SubmitImmediate([&](VkCommandBuffer cmd) {
            TransitionImage(cmd, outImg.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_ACCESS_2_NONE,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        });

        std::array<VkDescriptorSetLayoutBinding, 5> bindings = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            VkDescriptorSetLayoutBinding{4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 5, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PathTraceParams)};
        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 1, &pcRange};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule mod = LoadGlslShaderModule(useOptimized ? "pathtrace_opt.comp" : "pathtrace_baseline.comp", Ccino::ShaderType::Compute);
        VkComputePipelineCreateInfo cpInfo{};
        cpInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &cpInfo, nullptr, &pipe));

        std::array<VkDescriptorPoolSize, 3> poolSizes = {
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1},
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3},
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
        };
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 3, poolSizes.data()};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &dsl};
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, &ds));

        VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
        asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        asWrite.accelerationStructureCount = 1;
        asWrite.pAccelerationStructures = &tlas;

        VkDescriptorBufferInfo biV{vBuf.buffer, 0, vBytes};
        VkDescriptorBufferInfo biI{iBuf.buffer, 0, iBytes};
        VkDescriptorBufferInfo biM{mBuf.buffer, 0, mBytes};
        VkDescriptorImageInfo imgInfo{VK_NULL_HANDLE, outImg.view, VK_IMAGE_LAYOUT_GENERAL};

        std::array<VkWriteDescriptorSet, 5> ws{};
        ws[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &asWrite, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, nullptr, nullptr};
        ws[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &biV, nullptr};
        ws[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &biI, nullptr};
        ws[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 3, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &biM, nullptr};
        ws[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 4, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &imgInfo, nullptr, nullptr};
        vkUpdateDescriptorSets(m_device, 5, ws.data(), 0, nullptr);

        const uint32_t gx = (params.width + 7u) / 8u;
        const uint32_t gy = (params.height + 7u) / 8u;
        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, nullptr);
                vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PathTraceParams), &params);
                vkCmdDispatch(cmd, gx, gy, 1);
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        ReadbackImageRGBA8(outImg, VK_IMAGE_LAYOUT_GENERAL, outRGBA);

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, mod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyImage2D(outImg);
        m_core.vkDestroyAccelerationStructureKHR(m_device, tlas, nullptr);
        m_core.vkDestroyAccelerationStructureKHR(m_device, blas, nullptr);
        DestroyBuffer(tlasBuf); DestroyBuffer(blasBuf);
        DestroyBuffer(vBuf); DestroyBuffer(iBuf); DestroyBuffer(mBuf);
        return CalcStats(samples);
    }

    // =========================================================================
    // Native 3D Lit Rasterizer (Dynamic Rendering + VkPipeline Graphics)
    // =========================================================================
    TimingStats NativeVulkanRunner::RunRaster(
        const SceneMeshData& scene, const RasterUniforms& uniforms,
        uint32_t width, uint32_t height, int warmup, int iters, std::vector<uint8_t>& outRGBA)
    {
        const VkDeviceSize vBytes = scene.rasterVerts.size() * sizeof(Vertex3D);
        RawBuffer vBuf = CreateBuffer(vBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        RawBuffer uBuf = CreateBuffer(sizeof(RasterUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        UploadBuffer(scene.rasterVerts.data(), vBuf, vBytes);
        UploadBuffer(&uniforms, uBuf, sizeof(RasterUniforms));

        RawImage colorImg = CreateImage2D(width, height, VK_FORMAT_R8G8B8A8_UNORM,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        RawImage depthImg = CreateImage2D(width, height, VK_FORMAT_D32_SFLOAT,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);

        std::array<VkDescriptorSetLayoutBinding, 2> bindings = {
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        VkDescriptorSetLayoutCreateInfo dslInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings.data()};
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorSetLayout(m_device, &dslInfo, nullptr, &dsl));

        VkPipelineLayoutCreateInfo plInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dsl, 0, nullptr};
        VkPipelineLayout pl = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreatePipelineLayout(m_device, &plInfo, nullptr, &pl));

        VkShaderModule vsMod = LoadGlslShaderModule("raster.vert", Ccino::ShaderType::Vertex);
        VkShaderModule fsMod = LoadGlslShaderModule("raster.frag", Ccino::ShaderType::Fragment);

        std::array<VkPipelineShaderStageCreateInfo, 2> stages = {
            VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vsMod, "main", nullptr},
            VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fsMod, "main", nullptr},
        };
        VkPipelineVertexInputStateCreateInfo viState{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo iaState{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
        VkViewport vp{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
        VkRect2D sc{{0, 0}, {width, height}};
        VkPipelineViewportStateCreateInfo vpState{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &vp, 1, &sc};
        VkPipelineRasterizationStateCreateInfo rsState{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_FALSE,
            VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f};
        VkPipelineMultisampleStateCreateInfo msState{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo dsState{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, nullptr, 0, VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL};
        VkPipelineColorBlendAttachmentState cbAtt{};
        cbAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cbState{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_LOGIC_OP_COPY, 1, &cbAtt};

        VkFormat colorFmt = VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo rendInfo{};
        rendInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendInfo.colorAttachmentCount = 1;
        rendInfo.pColorAttachmentFormats = &colorFmt;
        rendInfo.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

        VkGraphicsPipelineCreateInfo gpInfo{};
        gpInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpInfo.pNext = &rendInfo;
        gpInfo.stageCount = 2;
        gpInfo.pStages = stages.data();
        gpInfo.pVertexInputState = &viState;
        gpInfo.pInputAssemblyState = &iaState;
        gpInfo.pViewportState = &vpState;
        gpInfo.pRasterizationState = &rsState;
        gpInfo.pMultisampleState = &msState;
        gpInfo.pDepthStencilState = &dsState;
        gpInfo.pColorBlendState = &cbState;
        gpInfo.layout = pl;
        VkPipeline pipe = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &gpInfo, nullptr, &pipe));

        std::array<VkDescriptorPoolSize, 2> poolSizes = {
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        };
        VkDescriptorPoolCreateInfo dpInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 2, poolSizes.data()};
        VkDescriptorPool dp = VK_NULL_HANDLE;
        VULKAN_CHECK(vkCreateDescriptorPool(m_device, &dpInfo, nullptr, &dp));
        VkDescriptorSet ds = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo dsAlloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &dsl};
        VULKAN_CHECK(vkAllocateDescriptorSets(m_device, &dsAlloc, &ds));

        VkDescriptorBufferInfo biV{vBuf.buffer, 0, vBytes};
        VkDescriptorBufferInfo biU{uBuf.buffer, 0, sizeof(RasterUniforms)};
        std::array<VkWriteDescriptorSet, 2> ws = {
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &biV, nullptr},
            VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &biU, nullptr},
        };
        vkUpdateDescriptorSets(m_device, 2, ws.data(), 0, nullptr);

        VkImageLayout colorLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageLayout depthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        auto runOnce = [&]() {
            SubmitImmediate([&](VkCommandBuffer cmd) {
                TransitionImage(cmd, colorImg.image, VK_IMAGE_ASPECT_COLOR_BIT, colorLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_ACCESS_2_NONE,
                                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                TransitionImage(cmd, depthImg.image, VK_IMAGE_ASPECT_DEPTH_BIT, depthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_ACCESS_2_NONE,
                                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                colorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                depthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

                VkRenderingAttachmentInfo colAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                colAtt.imageView = colorImg.view;
                colAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                colAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                colAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                colAtt.clearValue.color = {{0.04f, 0.05f, 0.07f, 1.0f}};

                VkRenderingAttachmentInfo depAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
                depAtt.imageView = depthImg.view;
                depAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                depAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
                depAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
                depAtt.clearValue.depthStencil = {1.0f, 0u};

                VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
                ri.renderArea = {{0, 0}, {width, height}};
                ri.layerCount = 1;
                ri.colorAttachmentCount = 1;
                ri.pColorAttachments = &colAtt;
                ri.pDepthAttachment = &depAtt;

                vkCmdBeginRendering(cmd, &ri);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, nullptr);
                vkCmdDraw(cmd, static_cast<uint32_t>(scene.rasterVerts.size()), 1, 0, 0);
                vkCmdEndRendering(cmd);
            });
        };

        for (int i = 0; i < warmup; ++i) runOnce();
        std::vector<double> samples;
        samples.reserve(iters);
        for (int i = 0; i < iters; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            runOnce();
            auto t1 = std::chrono::steady_clock::now();
            samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        ReadbackImageRGBA8(colorImg, colorLayout, outRGBA);

        vkDestroyDescriptorPool(m_device, dp, nullptr);
        vkDestroyPipeline(m_device, pipe, nullptr);
        vkDestroyShaderModule(m_device, vsMod, nullptr);
        vkDestroyShaderModule(m_device, fsMod, nullptr);
        vkDestroyPipelineLayout(m_device, pl, nullptr);
        vkDestroyDescriptorSetLayout(m_device, dsl, nullptr);
        DestroyImage2D(colorImg); DestroyImage2D(depthImg);
        DestroyBuffer(vBuf); DestroyBuffer(uBuf);
        return CalcStats(samples);
    }

    // =========================================================================
    // Suite 4B: VkPipelineCache Disk-Persisted Cold vs Warm Rebuild Benchmark
    // Uses isolated VkDevice instances so driver in-device cache cannot mask cold cost.
    // =========================================================================
    PipelineCacheMetrics NativeVulkanRunner::RunPipelineCacheBenchmark(
        const std::vector<std::string>& spvPaths, const std::string& cacheFilePath)
    {
        PipelineCacheMetrics metrics{};
        metrics.shaderCount = spvPaths.size();
        std::vector<std::vector<uint32_t>> spvList;
        for (const auto& p : spvPaths) {
            spvList.push_back(ReadSpvFile(p));
        }

        auto createIsolatedDevice = [&]() -> VkDevice {
            float prio = 1.0f;
            VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, m_queueFamily, 1, &prio};

            VkPhysicalDeviceFeatures feats{};
            feats.shaderInt64 = VK_TRUE;
            feats.shaderStorageImageReadWithoutFormat = VK_TRUE;
            feats.shaderStorageImageWriteWithoutFormat = VK_TRUE;

            VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            f12.bufferDeviceAddress = VK_TRUE;
            f12.scalarBlockLayout = VK_TRUE;
            f12.shaderBufferInt64Atomics = VK_TRUE;
            f12.shaderSharedInt64Atomics = VK_TRUE;
            f12.runtimeDescriptorArray = VK_TRUE;
            f12.descriptorBindingPartiallyBound = VK_TRUE;
            f12.descriptorBindingVariableDescriptorCount = VK_TRUE;
            f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
            f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
            f12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
            f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
            f12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;

            VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            f13.synchronization2 = VK_TRUE;
            f13.dynamicRendering = VK_TRUE;

            VkPhysicalDeviceShaderAtomicFloatFeaturesEXT fAtom{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
            fAtom.shaderBufferFloat32Atomics = VK_TRUE;
            fAtom.shaderBufferFloat32AtomicAdd = VK_TRUE;

            VkPhysicalDeviceAccelerationStructureFeaturesKHR fAS{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
            fAS.accelerationStructure = VK_TRUE;

            VkPhysicalDeviceRayQueryFeaturesKHR fRQ{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
            fRQ.rayQuery = VK_TRUE;

            f12.pNext = &f13; f13.pNext = &fAtom; fAtom.pNext = &fAS; fAS.pNext = &fRQ;

            const char* exts[] = {
                VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME,
                VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                VK_KHR_RAY_QUERY_EXTENSION_NAME,
            };
            VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f12, 0, 1, &qci, 0, nullptr, 4, exts, &feats};
            VkDevice dev = VK_NULL_HANDLE;
            VULKAN_CHECK(vkCreateDevice(m_core.GetVkPhysicalDevice(), &dci, nullptr, &dev));
            return dev;
        };

        auto createCcinoCompatiblePipelineLayout = [](VkDevice dev, VkDescriptorSetLayout& dslOut, VkPipelineLayout& plOut) {
            std::array<VkDescriptorSetLayoutBinding, 3> bindings = {
                VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_SAMPLER, 16, VK_SHADER_STAGE_ALL, nullptr},
                VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1024, VK_SHADER_STAGE_ALL, nullptr},
                VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024, VK_SHADER_STAGE_ALL, nullptr},
            };
            std::array<VkDescriptorBindingFlags, 3> flags = {
                VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT,
                VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT,
                VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT,
            };
            VkDescriptorSetLayoutBindingFlagsCreateInfo bf{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, nullptr, 3, flags.data()};
            VkDescriptorSetLayoutCreateInfo dslCI{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bf, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, 3, bindings.data()};
            VULKAN_CHECK(vkCreateDescriptorSetLayout(dev, &dslCI, nullptr, &dslOut));

            VkPushConstantRange pcr{VK_SHADER_STAGE_ALL, 0, 8};
            VkPipelineLayoutCreateInfo plCI{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &dslOut, 1, &pcr};
            VULKAN_CHECK(vkCreatePipelineLayout(dev, &plCI, nullptr, &plOut));
        };

        auto buildAllPipelines = [&](VkDevice dev, VkPipelineLayout pl, VkPipelineCache cache) -> double {
            std::vector<VkShaderModule> mods;
            std::vector<VkPipeline> pipes;
            mods.reserve(spvList.size());
            pipes.reserve(spvList.size());

            auto t0 = std::chrono::steady_clock::now();
            for (const auto& words : spvList) {
                VkShaderModuleCreateInfo smCI{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, words.size() * 4u, words.data()};
                VkShaderModule mod = VK_NULL_HANDLE;
                VULKAN_CHECK(vkCreateShaderModule(dev, &smCI, nullptr, &mod));
                mods.push_back(mod);

                VkComputePipelineCreateInfo cpCI{};
                cpCI.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
                cpCI.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
                cpCI.layout = pl;
                VkPipeline pipe = VK_NULL_HANDLE;
                VULKAN_CHECK(vkCreateComputePipelines(dev, cache, 1, &cpCI, nullptr, &pipe));
                pipes.push_back(pipe);
            }
            auto t1 = std::chrono::steady_clock::now();

            for (auto p : pipes) vkDestroyPipeline(dev, p, nullptr);
            for (auto m : mods) vkDestroyShaderModule(dev, m, nullptr);
            return std::chrono::duration<double, std::milli>(t1 - t0).count();
        };

        // 1. No PipelineCache (VK_NULL_HANDLE — current CcinoGPU behavior)
        {
            VkDevice dev = createIsolatedDevice();
            VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
            VkPipelineLayout pl = VK_NULL_HANDLE;
            createCcinoCompatiblePipelineLayout(dev, dsl, pl);
            metrics.noCacheColdMs = buildAllPipelines(dev, pl, VK_NULL_HANDLE);
            vkDestroyPipelineLayout(dev, pl, nullptr);
            vkDestroyDescriptorSetLayout(dev, dsl, nullptr);
            vkDestroyDevice(dev, nullptr);
        }

        // 2. Cold VkPipelineCache + persist to disk
        {
            VkDevice dev = createIsolatedDevice();
            VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
            VkPipelineLayout pl = VK_NULL_HANDLE;
            createCcinoCompatiblePipelineLayout(dev, dsl, pl);

            VkPipelineCacheCreateInfo cacheCI{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            VkPipelineCache cache = VK_NULL_HANDLE;
            VULKAN_CHECK(vkCreatePipelineCache(dev, &cacheCI, nullptr, &cache));
            metrics.cacheColdBuildMs = buildAllPipelines(dev, pl, cache);

            size_t blobSize = 0;
            VULKAN_CHECK(vkGetPipelineCacheData(dev, cache, &blobSize, nullptr));
            std::vector<char> blob(blobSize);
            VULKAN_CHECK(vkGetPipelineCacheData(dev, cache, &blobSize, blob.data()));
            metrics.cacheBlobBytes = blobSize;

            std::ofstream ofs(cacheFilePath, std::ios::binary | std::ios::trunc);
            ofs.write(blob.data(), static_cast<std::streamsize>(blob.size()));

            vkDestroyPipelineCache(dev, cache, nullptr);
            vkDestroyPipelineLayout(dev, pl, nullptr);
            vkDestroyDescriptorSetLayout(dev, dsl, nullptr);
            vkDestroyDevice(dev, nullptr);
        }

        // 3. Warm VkPipelineCache loaded from disk on a brand-new VkDevice
        {
            std::ifstream ifs(cacheFilePath, std::ios::binary | std::ios::ate);
            const std::streamsize sz = ifs.tellg();
            ifs.seekg(0, std::ios::beg);
            std::vector<char> blob(static_cast<size_t>(sz));
            ifs.read(blob.data(), sz);

            VkDevice dev = createIsolatedDevice();
            VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
            VkPipelineLayout pl = VK_NULL_HANDLE;
            createCcinoCompatiblePipelineLayout(dev, dsl, pl);

            VkPipelineCacheCreateInfo cacheCI{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            cacheCI.initialDataSize = blob.size();
            cacheCI.pInitialData = blob.data();
            VkPipelineCache cache = VK_NULL_HANDLE;
            VULKAN_CHECK(vkCreatePipelineCache(dev, &cacheCI, nullptr, &cache));

            metrics.cacheWarmRebuildMs = buildAllPipelines(dev, pl, cache);

            vkDestroyPipelineCache(dev, cache, nullptr);
            vkDestroyPipelineLayout(dev, pl, nullptr);
            vkDestroyDescriptorSetLayout(dev, dsl, nullptr);
            vkDestroyDevice(dev, nullptr);
        }

        if (metrics.cacheWarmRebuildMs > 0.0) {
            metrics.speedupWarmVsCold = metrics.cacheColdBuildMs / metrics.cacheWarmRebuildMs;
        }
        return metrics;
    }

} // namespace ThesisBench
