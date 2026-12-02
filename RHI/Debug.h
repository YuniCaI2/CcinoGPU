#pragma once
//Debug 模块: 封装 VK_EXT_debug_utils 的命令缓冲标签, 让 Pass 名字在 RenderDoc / Nsight 等工具的事件树中可见
//与验证层共用 USE_VALIDATION_LAYERS 宏控制, 动态函数指针由 Core 统一加载
#include "RHI/Core.h"
#include <array>
#include <vulkan/vulkan_core.h>

namespace Ccino::RHI {
    using DebugLabelColor = std::array<float, 4>;

    class Debug {
    public:
        static constexpr DebugLabelColor kDefaultLabelColor = {1.0f, 1.0f, 1.0f, 1.0f};

        Debug() = default;
        ~Debug() = default;

#if USE_VALIDATION_LAYERS
        void Init(Core* core);
        void Destroy();

        //Begin / End 必须在同一个命令缓冲中成对调用
        void Begin(VkCommandBuffer commandBuffer, const char* name, const DebugLabelColor& color = kDefaultLabelColor) const;
        void End(VkCommandBuffer commandBuffer) const;

    private:
        Core* m_core = nullptr;
#else
        void Init(Core*) {}
        void Destroy() {}
        void Begin(VkCommandBuffer, const char*, const DebugLabelColor& = kDefaultLabelColor) const {}
        void End(VkCommandBuffer) const {}
#endif
    };

    //RAII 包装: 作用域结束时自动调用 End, 避免中途 continue / return 导致标签不成对
    class ScopedDebugLabel {
    public:
#if USE_VALIDATION_LAYERS
        ScopedDebugLabel(const Debug& debug, VkCommandBuffer commandBuffer, const char* name,
            const DebugLabelColor& color = Debug::kDefaultLabelColor);
        ~ScopedDebugLabel();
#else
        ScopedDebugLabel(const Debug&, VkCommandBuffer, const char*,
            const DebugLabelColor& = Debug::kDefaultLabelColor) {}
        ~ScopedDebugLabel() = default;
#endif

        ScopedDebugLabel(const ScopedDebugLabel&) = delete;
        ScopedDebugLabel& operator=(const ScopedDebugLabel&) = delete;
        ScopedDebugLabel(ScopedDebugLabel&&) = delete;
        ScopedDebugLabel& operator=(ScopedDebugLabel&&) = delete;

    private:
#if USE_VALIDATION_LAYERS
        const Debug* m_debug = nullptr;
        VkCommandBuffer m_commandBuffer = VK_NULL_HANDLE;
#endif
    };
}
