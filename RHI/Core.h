#pragma once
//这里实现Vulkan的基础功能
#include <vulkan/vulkan.h>
#include <tuple>
#include <vector>
#include <vk_mem_alloc.h>
#include <vulkan/vulkan_core.h>

#include "RHI/RHIStruct.h"

#ifndef USE_VALIDATION_LAYERS
    #ifdef NDEBUG
        #define USE_VALIDATION_LAYERS 1
    #else
        #define USE_VALIDATION_LAYERS 1
    #endif
#endif

#define VULKAN_CHECK(expr) do { \
    auto result = (expr); \
    if (result != VK_SUCCESS) { \
        throw std::runtime_error("Vulkan error: " #expr); \
    } \
} while (0)

struct SDL_Window;

namespace Ccino::RHI {
    class Core {
    public:
        Core() = default;
        ~Core() = default;

        void Init(const RHISettings& settings);
        void Destroy();

        VkDevice GetVkDevice() const { return m_device; }
        VkPhysicalDevice GetVkPhysicalDevice() const { return m_physicalDevice; }
        VkInstance GetVkInstance() const { return m_instance; }
        VkSurfaceKHR GetSurface() const {return m_surface;};
        VmaAllocator GetVmaAllocator() const { return m_vmaAllocator; }
        //Present的队列和Graphics的队列是一致的，现在在Vulkan Spec中记录的
        uint32_t GetGraphicsQueueFamilyIndex() const { return m_queueFamilyIndices.graphics; }
        uint32_t GetComputeQueueFamilyIndex() const { return m_queueFamilyIndices.compute; }
        uint32_t GetTransferQueueFamilyIndex() const { return m_queueFamilyIndices.transfer; }
        uint32_t GetQueueFamilyCount() const { return m_queueFamilyCount; }
        uint32_t GetQueueFamilyIndex(CommandQueueType queueType) const {
            switch (queueType) {
                case CommandQueueType::COMPUTE:
                    return m_queueFamilyIndices.compute;
                case CommandQueueType::GRAPHICS:
                    return m_queueFamilyIndices.graphics;
                case CommandQueueType::TRANSFER:
                    return m_queueFamilyIndices.transfer;
            }
            return m_queueFamilyIndices.graphics;
        }
        VkQueue GetVkQueue(CommandQueueType queueType) const {
            switch (queueType) {
                case CommandQueueType::COMPUTE:
                    return m_computeQueue;
                case CommandQueueType::GRAPHICS:
                    return m_graphicsQueue;
                case CommandQueueType::TRANSFER:
                    return m_transferQueue;
            }
            return VK_NULL_HANDLE;
        }
        const VkPhysicalDeviceProperties& GetPhysicalDeviceProperties() const { return m_properties; }
        const VkPhysicalDeviceAccelerationStructurePropertiesKHR& GetAccelerationStructureProperties() const { return m_asProperties; }

        std::tuple<int, int> GetWindowExtent() const;
        SDL_Window* GetWindow() const {return m_window;}

        // VK_EXT_shader_object & Dynamic State 扩展函数指针
        PFN_vkCreateShadersEXT              vkCreateShadersEXT              = nullptr;
        PFN_vkDestroyShaderEXT              vkDestroyShaderEXT              = nullptr;
        PFN_vkCmdBindShadersEXT             vkCmdBindShadersEXT             = nullptr;
        PFN_vkCmdSetVertexInputEXT          vkCmdSetVertexInputEXT          = nullptr;
        PFN_vkCmdSetPolygonModeEXT          vkCmdSetPolygonModeEXT          = nullptr;
        PFN_vkCmdSetRasterizationSamplesEXT vkCmdSetRasterizationSamplesEXT = nullptr;
        PFN_vkCmdSetSampleMaskEXT           vkCmdSetSampleMaskEXT           = nullptr;
        PFN_vkCmdSetAlphaToCoverageEnableEXT vkCmdSetAlphaToCoverageEnableEXT = nullptr;
        PFN_vkCmdSetColorBlendEnableEXT     vkCmdSetColorBlendEnableEXT     = nullptr;
        PFN_vkCmdSetColorWriteMaskEXT       vkCmdSetColorWriteMaskEXT       = nullptr;
        PFN_vkCmdSetColorBlendEquationEXT   vkCmdSetColorBlendEquationEXT   = nullptr;

        // VK_KHR_acceleration_structure 扩展函数指针
        PFN_vkCreateAccelerationStructureKHR           vkCreateAccelerationStructureKHR           = nullptr;
        PFN_vkDestroyAccelerationStructureKHR          vkDestroyAccelerationStructureKHR          = nullptr;
        PFN_vkGetAccelerationStructureBuildSizesKHR    vkGetAccelerationStructureBuildSizesKHR    = nullptr;
        PFN_vkCmdBuildAccelerationStructuresKHR        vkCmdBuildAccelerationStructuresKHR        = nullptr;
        PFN_vkGetAccelerationStructureDeviceAddressKHR vkGetAccelerationStructureDeviceAddressKHR = nullptr;

#if USE_VALIDATION_LAYERS
        // VK_EXT_debug_utils 扩展函数指针
        PFN_vkCmdBeginDebugUtilsLabelEXT vkCmdBeginDebugUtilsLabelEXT = nullptr;
        PFN_vkCmdEndDebugUtilsLabelEXT   vkCmdEndDebugUtilsLabelEXT   = nullptr;
#endif

    private:
        VkInstance m_instance = VK_NULL_HANDLE;
        VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
        VkDevice m_device = VK_NULL_HANDLE;
        VkSurfaceKHR m_surface = VK_NULL_HANDLE;

        struct {
            uint32_t graphics;
            uint32_t compute;
            uint32_t transfer;
        } m_queueFamilyIndices{};

        VkQueue m_graphicsQueue = VK_NULL_HANDLE;
        VkQueue m_computeQueue = VK_NULL_HANDLE;
        VkQueue m_transferQueue = VK_NULL_HANDLE;
        uint32_t m_queueFamilyCount = 0;

        VmaAllocator m_vmaAllocator = VK_NULL_HANDLE;

        VkPhysicalDeviceFeatures2 m_enabledFeatures{};
        VkPhysicalDeviceProperties2 m_properties2{};
        VkPhysicalDeviceProperties m_properties{};
        VkPhysicalDeviceAccelerationStructurePropertiesKHR m_asProperties{};

        //Window 作为Core的一部分
        SDL_Window* m_window = nullptr;
        bool m_sdlInitialized = false;

#if USE_VALIDATION_LAYERS
        PFN_vkCreateDebugUtilsMessengerEXT vkCreateDebugUtilsMessengerEXT = nullptr;
        PFN_vkDestroyDebugUtilsMessengerEXT vkDestroyDebugUtilsMessengerEXT = nullptr;
        VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
#endif

    private:
        void CreateInstance(const std::vector<const char*>& requiredExtensions);
        void DestroyInstance();

        void CreateDevice(VkInstance instance, VkPhysicalDeviceFeatures features, const std::vector<const char*>& extensions, void* pNext);
        void DestroyDevice();

        void DestroySurface();

        //Dynamic Function Pointers
        void InitDynamicFunctions();

        void CreateVmaAllocator();
        void DestroyVmaAllocator();

        //Debug
        void SetDebugging(VkInstance instance);
        void DestroyDebugCallback(VkInstance instance);

    };
}
