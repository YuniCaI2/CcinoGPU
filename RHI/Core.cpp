#include "RHI/Core.h"
#include "SDL3/SDL_stdinc.h"
#include "SDL3/SDL_video.h"
#include <algorithm>
#include <cstddef>
#include <vector>
#include <iostream>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vulkan/vulkan_core.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_vulkan.h>

namespace Ccino::RHI {
    void Core::Init(const RHISettings& settings) {
        if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0) {
            if (!SDL_Init(SDL_INIT_VIDEO)) {
                throw std::runtime_error(std::string("Failed to initialize SDL video: ") + SDL_GetError());
            }
            m_sdlInitialized = true;
        }

        std::vector<const char*> instanceExtensions = {};
        if (settings.bUseSwapChain) {
            Uint32 sdlExtensionCounts = 0;
            const char* const* rawSDLextensions = SDL_Vulkan_GetInstanceExtensions(&sdlExtensionCounts);
            if (rawSDLextensions != nullptr) {
                for (Uint32 i = 0; i < sdlExtensionCounts; i++) {
                    instanceExtensions.push_back(rawSDLextensions[i]);
                }
            }
        }

        //配置Vulkan Device Features
        VkPhysicalDeviceFeatures deviceFeatures{};
        deviceFeatures.samplerAnisotropy = VK_TRUE;
        deviceFeatures.fillModeNonSolid = VK_TRUE; //VK_POLYGON_MODE_LINE 线框模式, ShaderObject 的 PolygonMode 才能运行期切换
        deviceFeatures.shaderInt64 = VK_TRUE;  // Shader 里使用uint64_t 参数 (GL_EXT_shader_explicit_arithmetic_types_int64)
        deviceFeatures.vertexPipelineStoresAndAtomics = VK_TRUE; // Vertex 等图形管线阶段使用 Storage / atomicAdd
        deviceFeatures.fragmentStoresAndAtomics = VK_TRUE;       // Fragment Shader 使用 Storage / atomicAdd

        //Texutre在GLSL不需要处理format ，简化模板参数导致的组合
        deviceFeatures.shaderStorageImageReadWithoutFormat = VK_TRUE;
        deviceFeatures.shaderStorageImageWriteWithoutFormat = VK_TRUE;

        VkPhysicalDeviceVulkan11Features features11{};
        features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        features11.shaderDrawParameters = VK_TRUE;

        VkPhysicalDeviceVulkan12Features features12{};
        features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        features12.timelineSemaphore = VK_TRUE;
        features12.bufferDeviceAddress = VK_TRUE; //Buffer 全部通过BDA 访问
        features12.scalarBlockLayout = VK_TRUE;
        features12.shaderBufferInt64Atomics = VK_TRUE; // 64位整数 Buffer / BDA atomicAdd
        features12.shaderSharedInt64Atomics = VK_TRUE; // 64位整数 Shared atomicAdd
        //descriptor_indexing: 全局DescriptorSet 中的Sampler / SampledImage / StorageImage 数组
        features12.runtimeDescriptorArray = VK_TRUE;
        features12.descriptorBindingPartiallyBound = VK_TRUE;
        features12.descriptorBindingVariableDescriptorCount = VK_TRUE;
        features12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE; //Sampler 也由这一项控制
        features12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
        features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        features12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;

        VkPhysicalDeviceVulkan13Features features13{};
        features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        features13.synchronization2 = VK_TRUE;
        features13.dynamicRendering = VK_TRUE;

        VkPhysicalDeviceVulkan14Features features14{};
        features14.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES;
        features14.maintenance5 = VK_TRUE;

        VkPhysicalDeviceShaderObjectFeaturesEXT shaderObjectFeatures{};
        shaderObjectFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_FEATURES_EXT;
        shaderObjectFeatures.shaderObject = VK_TRUE;

        VkPhysicalDeviceShaderAtomicFloatFeaturesEXT atomicFloatFeatures{};
        atomicFloatFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT;
        atomicFloatFeatures.shaderBufferFloat32Atomics = VK_TRUE;
        atomicFloatFeatures.shaderBufferFloat32AtomicAdd = VK_TRUE;

        //RayQuery: accelerationStructure 依赖已开启的 bufferDeviceAddress; rayQuery 必须同时打开 accelerationStructure
        VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructureFeatures{};
        accelerationStructureFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        accelerationStructureFeatures.accelerationStructure = VK_TRUE;

        VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures{};
        rayQueryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        rayQueryFeatures.rayQuery = VK_TRUE;

        features11.pNext = &features12;
        features12.pNext = &features13;
        features13.pNext = &features14;
        features14.pNext = &shaderObjectFeatures;
        shaderObjectFeatures.pNext = &atomicFloatFeatures;
        atomicFloatFeatures.pNext = &accelerationStructureFeatures;
        accelerationStructureFeatures.pNext = &rayQueryFeatures;

        //Bindless 只依赖Vulkan 1.2 核心的bufferDeviceAddress 和descriptor_indexing, 浮点原子加依赖 VK_EXT_shader_atomic_float
        //RayQuery 依赖 deferred host operations + acceleration structure, 不需要 ray tracing pipeline
        std::vector<const char*> deviceExtensions = {
            VK_EXT_SHADER_OBJECT_EXTENSION_NAME,
            VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME,
            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
            VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
            VK_KHR_RAY_QUERY_EXTENSION_NAME,
        };
        if (settings.bUseSwapChain) {
            deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }

        CreateInstance(instanceExtensions);
        CreateDevice(m_instance, deviceFeatures, deviceExtensions, &features11);

        if (settings.bUseSwapChain) {
            m_window = SDL_CreateWindow("CcinoGPU", settings.windowWidth, settings.windowHeight, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
            auto result = SDL_Vulkan_CreateSurface(m_window, m_instance, nullptr, &m_surface);
            if(!result) {
                throw std::runtime_error("Can't Create Window Surface!"); 
            }
        }   
    }

    std::tuple<int, int> Core::GetWindowExtent() const {
        int width = 0;
        int height = 0;
        if (m_window != nullptr) {
            SDL_GetWindowSizeInPixels(m_window, &width, &height);
        }
        return {width, height};
    }

    void Core::Destroy() {
        DestroyVmaAllocator();
        DestroyDevice();
        DestroySurface(); //Surface 必须在窗口之前销毁
        if (m_window != nullptr) {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        DestroyDebugCallback(m_instance);
        DestroyInstance();
        if (m_sdlInitialized) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            m_sdlInitialized = false;
        }
    }

#if USE_VALIDATION_LAYERS
    //Debug
    VKAPI_ATTR VkBool32 VKAPI_CALL DebugUtilsMessageCallback(VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity, VkDebugUtilsMessageTypeFlagsEXT messageType, const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData, void* pUserData) {
        //全部发送
        std::cerr << "Validation Layer: " << pCallbackData->pMessage << std::endl;
        return VK_FALSE;
    }


    void SetupDebuggingMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT &debug) {
        debug.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        //接受消息的类型是，一般类型的消息和验证层消息
        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug.pfnUserCallback = DebugUtilsMessageCallback;
    }
#endif


    void Core::CreateInstance(const std::vector<const char*>& requiredExtensions) {
        VkApplicationInfo appInfo = {};
        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "CcinoGPU";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 4, 1);
        appInfo.pEngineName = "CcinoGPU";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_4;

        uint32_t extensionCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> supportedExtensionsProperties(extensionCount);
        vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, supportedExtensionsProperties.data());
        auto extensionSupported = [&](const char* extensionName) {
            for (const VkExtensionProperties& properties : supportedExtensionsProperties) {
                if (strcmp(properties.extensionName, extensionName) == 0) {
                    return true;
                }
            }
            return false;
        };


        auto instanceExtensions = requiredExtensions;


        VkInstanceCreateInfo createInfo = {};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;


#if USE_VALIDATION_LAYERS
        VkDebugUtilsMessengerCreateInfoEXT debugInfo = {};
        SetupDebuggingMessengerCreateInfo(debugInfo);
        createInfo.pNext = &debugInfo;

        //增加Debug的扩展
        instanceExtensions.emplace_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif

        //检测外部的扩展是否可用
        for (const char* extension : requiredExtensions) {
            if (!extensionSupported(extension)) {
                throw std::runtime_error("Extension " + std::string(extension) + " is not supported");
            }
        }

        if (instanceExtensions.size() > 0) {
            createInfo.enabledExtensionCount = static_cast<uint32_t>(instanceExtensions.size());
            createInfo.ppEnabledExtensionNames = instanceExtensions.data();
        } 

#if USE_VALIDATION_LAYERS
        const char* validationLayerName = "VK_LAYER_KHRONOS_validation";
        bool validationLayerFound = false;
        uint32_t layoutCount = 0;
        vkEnumerateInstanceLayerProperties(&layoutCount, nullptr);
        std::vector<VkLayerProperties> layoutProperties(layoutCount);
        vkEnumerateInstanceLayerProperties(&layoutCount, layoutProperties.data());
        for (uint32_t i = 0; i < layoutCount; i++) {
            if (strcmp(layoutProperties[i].layerName, validationLayerName) == 0) {
                createInfo.enabledLayerCount = 1;
                createInfo.ppEnabledLayerNames = &validationLayerName;
                validationLayerFound = true;
                break;
            }
        }
        if (!validationLayerFound) {
            throw std::runtime_error("Validation layer " + std::string(validationLayerName) + " is not supported");
        }
#endif

        if (vkCreateInstance(&createInfo, nullptr, &m_instance) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create instance");
        }
    }
    template<class ScoreFunc>
    requires std::is_invocable_v<ScoreFunc, VkPhysicalDevice> && std::is_integral_v<std::invoke_result_t<ScoreFunc, VkPhysicalDevice>> //这里概念是规定函数类型
    VkPhysicalDevice PickPhysicalDevices(VkInstance instance, ScoreFunc scoreFunc) {
        uint32_t deviceCount = 0;
        vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
        if (deviceCount == 0) {
            std::cerr << "Failed to find GPUs with Vulkan support!" << std::endl;
            return {};
        }

        std::vector<VkPhysicalDevice> devices(deviceCount);
        vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());
        std::sort(devices.begin(), devices.end(), [&scoreFunc](VkPhysicalDevice a, VkPhysicalDevice b) {
            return scoreFunc(a) > scoreFunc(b);
        });
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[0], &properties);
        std::cout << "Selected GPU: " << properties.deviceName << " (score: " << scoreFunc(devices[0]) << ")" << std::endl;
        return devices[0];
    }


    void Core::CreateDevice(VkInstance instance, VkPhysicalDeviceFeatures features, const std::vector<const char*>& extensions, void* pNext) {
        m_instance = instance;
        auto scoreDevice = [](VkPhysicalDevice device) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(device, &properties);
            int score = 0;
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                score += 1000;
            }else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                score += 500;
            }else {
                score += 200;
            }
            return score;
        };
        m_physicalDevice = PickPhysicalDevices(instance, scoreDevice);

        const float defaultQueuePriority = 1.0f;

        //得到队列家族
        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilyProperties(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(m_physicalDevice, &queueFamilyCount, queueFamilyProperties.data());

        //获取对应队列Index
        auto GetQueueFamilyIndex = [&](VkQueueFlagBits flags){
            if ((flags & VK_QUEUE_COMPUTE_BIT) == flags) {
                for (uint32_t i = 0; i < queueFamilyProperties.size(); i++) {
                    if ((queueFamilyProperties[i].queueFlags & VK_QUEUE_COMPUTE_BIT) && (
                            queueFamilyProperties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                        return i;
                    }
                }
            }

            //找到一个仅传输队列
            if ((flags & VK_QUEUE_TRANSFER_BIT) == flags) {
                for (uint32_t i = 0; i < queueFamilyProperties.size(); i++) {
                    if ((queueFamilyProperties[i].queueFlags & VK_QUEUE_TRANSFER_BIT) && (
                            queueFamilyProperties[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                        return i;
                    }
                }
            }

            for (uint32_t i = 0; i < static_cast<uint32_t>(queueFamilyProperties.size()); i++) {
                if ((queueFamilyProperties[i].queueFlags & flags) == flags) {
                    return i;
                }
            }

            throw std::runtime_error("failed to find a queue family that supports the requested queue flags!");
        };

        //Queue
        m_queueFamilyIndices.graphics = GetQueueFamilyIndex(VK_QUEUE_GRAPHICS_BIT);
        m_queueFamilyIndices.compute = GetQueueFamilyIndex(VK_QUEUE_COMPUTE_BIT);
        m_queueFamilyIndices.transfer = GetQueueFamilyIndex(VK_QUEUE_TRANSFER_BIT);

        std::vector<VkDeviceQueueCreateInfo> queueCreateInfos{};

        auto requestQueueType = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;
        //图形队列
        if (requestQueueType & VK_QUEUE_GRAPHICS_BIT) {
            VkDeviceQueueCreateInfo queueCreateInfo{};
            queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            queueCreateInfo.queueFamilyIndex = m_queueFamilyIndices.graphics;
            queueCreateInfo.queueCount = 1;
            queueCreateInfo.pQueuePriorities = &defaultQueuePriority;
            queueCreateInfos.push_back(queueCreateInfo);
        } else {
            m_queueFamilyIndices.graphics = 0;
        }

        //专用计管线
        if (requestQueueType & VK_QUEUE_COMPUTE_BIT) {
            //防止重复创建
            if (m_queueFamilyIndices.compute != m_queueFamilyIndices.graphics) {
                VkDeviceQueueCreateInfo queueCreateInfo{};
                queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                queueCreateInfo.queueFamilyIndex = m_queueFamilyIndices.compute;
                queueCreateInfo.queueCount = 1;
                queueCreateInfo.pQueuePriorities = &defaultQueuePriority;
                queueCreateInfos.push_back(queueCreateInfo);
            }
        } else {
            m_queueFamilyIndices.compute = m_queueFamilyIndices.graphics;
            //和图形管线一致
        }

        //专有的传输队列
        if (requestQueueType & VK_QUEUE_TRANSFER_BIT) {
            //防止重复创建
            if ((m_queueFamilyIndices.transfer != m_queueFamilyIndices.graphics) && (
                    m_queueFamilyIndices.transfer != m_queueFamilyIndices.compute)) {
                VkDeviceQueueCreateInfo queueCreateInfo{};
                queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                queueCreateInfo.queueFamilyIndex = m_queueFamilyIndices.transfer;
                queueCreateInfo.queueCount = 1;
                queueCreateInfo.pQueuePriorities = &defaultQueuePriority;
                queueCreateInfos.push_back(queueCreateInfo);
            }
        } else {
            m_queueFamilyIndices.transfer = m_queueFamilyIndices.graphics;
        }

        std::vector<const char*> deviceExtensions(extensions);

        VkPhysicalDeviceFeatures supportedFeatures{};
        vkGetPhysicalDeviceFeatures(m_physicalDevice, &supportedFeatures);

        const VkBool32* featurePtr = reinterpret_cast<const VkBool32*>(&features);
        const VkBool32* supportedFeaturePtr = reinterpret_cast<const VkBool32*>(&supportedFeatures);

        //保证所有请求的feature都被支持
        constexpr size_t featureCount = sizeof(VkPhysicalDeviceFeatures) / sizeof(VkBool32);
        for (size_t i = 0; i < featureCount; i++) {
            if (featurePtr[i] == VK_TRUE) {
                if (supportedFeaturePtr[i] == VK_FALSE) {
                    std::cout << "Some feature can't be supported" << std::endl;
                    reinterpret_cast<VkBool32*>(&features)[i] = VK_FALSE;
                    continue;
                }
                reinterpret_cast<VkBool32*>(&features)[i] = VK_TRUE;
            }
        }

        uint32_t extensionCount = 0;
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> availableExtensionProperties(extensionCount);
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extensionCount, availableExtensionProperties.data());
        auto extensionsSupported = [&](const char* extensionName) {
            for (const auto& extension : availableExtensionProperties) {
                if (strcmp(extension.extensionName, extensionName) == 0) {
                    return true;
                }
            }
            return false;
        };

        VkDeviceCreateInfo deviceCreateInfo = {};
        deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        deviceCreateInfo.pQueueCreateInfos = queueCreateInfos.data();
        deviceCreateInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
        deviceCreateInfo.pEnabledFeatures = &features;

        if (!deviceExtensions.empty()) {
            for (const char* enableExtension : deviceExtensions) {
                if (!extensionsSupported(enableExtension)) {
                    throw std::runtime_error(std::string("failed to find required extension: ") + enableExtension);
                }
            }
            deviceCreateInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
            deviceCreateInfo.ppEnabledExtensionNames = deviceExtensions.data();
        }

        if (pNext) {
            m_enabledFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            m_enabledFeatures.pNext = pNext;
            m_enabledFeatures.features = features;
            deviceCreateInfo.pNext = &m_enabledFeatures;
            deviceCreateInfo.pEnabledFeatures = nullptr;
        }

        if (vkCreateDevice(m_physicalDevice, &deviceCreateInfo, nullptr, &m_device) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create device");
        }

        m_queueFamilyCount = queueFamilyCount;
        vkGetDeviceQueue(m_device, m_queueFamilyIndices.graphics, 0, &m_graphicsQueue);
        vkGetDeviceQueue(m_device, m_queueFamilyIndices.compute, 0, &m_computeQueue);
        vkGetDeviceQueue(m_device, m_queueFamilyIndices.transfer, 0, &m_transferQueue);

        m_asProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
        m_properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        m_properties2.pNext = &m_asProperties;
        vkGetPhysicalDeviceProperties2(m_physicalDevice, &m_properties2);
        m_properties = m_properties2.properties;

        InitDynamicFunctions();
        CreateVmaAllocator();
    }

    void Core::DestroyDevice() {
        m_graphicsQueue = VK_NULL_HANDLE;
        m_computeQueue = VK_NULL_HANDLE;
        m_transferQueue = VK_NULL_HANDLE;
        if (m_device != VK_NULL_HANDLE) {
            vkDestroyDevice(m_device, nullptr);
            m_device = VK_NULL_HANDLE;
        }
    }

    void Core::DestroyInstance() {
#if USE_VALIDATION_LAYERS
        vkCmdBeginDebugUtilsLabelEXT = nullptr;
        vkCmdEndDebugUtilsLabelEXT = nullptr;
        vkCreateDebugUtilsMessengerEXT = nullptr;
        vkDestroyDebugUtilsMessengerEXT = nullptr;
#endif
        if (m_instance != VK_NULL_HANDLE) {
            vkDestroyInstance(m_instance, nullptr);
            m_instance = VK_NULL_HANDLE;
        }
    }

    void Core::DestroySurface() {
        if (m_surface != VK_NULL_HANDLE) {
            SDL_Vulkan_DestroySurface(m_instance, m_surface, nullptr);
            m_surface = VK_NULL_HANDLE;
        }
    }

    void Core::CreateVmaAllocator() {
        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.physicalDevice = m_physicalDevice;
        allocatorInfo.device = m_device;
        allocatorInfo.instance = m_instance;
        allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT |
            VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT |
            VMA_ALLOCATOR_CREATE_KHR_MAINTENANCE5_BIT;
        allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_4;
        if (vmaCreateAllocator(&allocatorInfo, &m_vmaAllocator) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create VMA allocator");
        }
    }

    void Core::DestroyVmaAllocator() {
        if (m_vmaAllocator != VK_NULL_HANDLE) {
            vmaDestroyAllocator(m_vmaAllocator);
            m_vmaAllocator = VK_NULL_HANDLE;
        }
    }

    void Core::InitDynamicFunctions() {
        auto loadDeviceFunc = [this](auto& fnPtr, const char* name) {
            fnPtr = reinterpret_cast<std::remove_reference_t<decltype(fnPtr)>>(vkGetDeviceProcAddr(m_device, name));
            if (fnPtr == nullptr) {
                throw std::runtime_error(std::string("Failed to load device function: ") + name);
            }
        };

        // 1. Shader Object 生命周期 (3 个)
        loadDeviceFunc(vkCreateShadersEXT,               "vkCreateShadersEXT");
        loadDeviceFunc(vkDestroyShaderEXT,               "vkDestroyShaderEXT");
        loadDeviceFunc(vkCmdBindShadersEXT,              "vkCmdBindShadersEXT");

        // 2. 动态状态 (7 个必调 + 1 个 Blend 方程)
        loadDeviceFunc(vkCmdSetVertexInputEXT,           "vkCmdSetVertexInputEXT");
        loadDeviceFunc(vkCmdSetPolygonModeEXT,           "vkCmdSetPolygonModeEXT");
        loadDeviceFunc(vkCmdSetRasterizationSamplesEXT,  "vkCmdSetRasterizationSamplesEXT");
        loadDeviceFunc(vkCmdSetSampleMaskEXT,            "vkCmdSetSampleMaskEXT");
        loadDeviceFunc(vkCmdSetAlphaToCoverageEnableEXT, "vkCmdSetAlphaToCoverageEnableEXT");
        loadDeviceFunc(vkCmdSetColorBlendEnableEXT,      "vkCmdSetColorBlendEnableEXT");
        loadDeviceFunc(vkCmdSetColorWriteMaskEXT,        "vkCmdSetColorWriteMaskEXT");
        loadDeviceFunc(vkCmdSetColorBlendEquationEXT,    "vkCmdSetColorBlendEquationEXT");

        // 3. Acceleration Structure (VK_KHR_acceleration_structure)
        loadDeviceFunc(vkCreateAccelerationStructureKHR,           "vkCreateAccelerationStructureKHR");
        loadDeviceFunc(vkDestroyAccelerationStructureKHR,          "vkDestroyAccelerationStructureKHR");
        loadDeviceFunc(vkGetAccelerationStructureBuildSizesKHR,    "vkGetAccelerationStructureBuildSizesKHR");
        loadDeviceFunc(vkCmdBuildAccelerationStructuresKHR,        "vkCmdBuildAccelerationStructuresKHR");
        loadDeviceFunc(vkGetAccelerationStructureDeviceAddressKHR, "vkGetAccelerationStructureDeviceAddressKHR");

#if USE_VALIDATION_LAYERS
        // 4. Debug Utils (VK_EXT_debug_utils, Instance 扩展)
        auto loadInstanceFunc = [this](auto& fnPtr, const char* name) {
            fnPtr = reinterpret_cast<std::remove_reference_t<decltype(fnPtr)>>(vkGetInstanceProcAddr(m_instance, name));
            if (fnPtr == nullptr) {
                throw std::runtime_error(std::string("Failed to load instance function: ") + name);
            }
        };
        loadInstanceFunc(vkCmdBeginDebugUtilsLabelEXT, "vkCmdBeginDebugUtilsLabelEXT");
        loadInstanceFunc(vkCmdEndDebugUtilsLabelEXT,   "vkCmdEndDebugUtilsLabelEXT");
#endif
    }

    void Core::SetDebugging(VkInstance instance) {
#if USE_VALIDATION_LAYERS
        vkCreateDebugUtilsMessengerEXT = (PFN_vkCreateDebugUtilsMessengerEXT) vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
        vkDestroyDebugUtilsMessengerEXT = (PFN_vkDestroyDebugUtilsMessengerEXT) vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");

        if (vkCreateDebugUtilsMessengerEXT == nullptr || vkDestroyDebugUtilsMessengerEXT == nullptr) {
            throw std::runtime_error("Failed to create debug utils messenger");
        }

        VkDebugUtilsMessengerCreateInfoEXT debugInfo = {};
        SetupDebuggingMessengerCreateInfo(debugInfo);
        if (vkCreateDebugUtilsMessengerEXT(instance, &debugInfo, nullptr, &m_debugMessenger) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create debug utils messenger");
        }
#else
        (void)instance;
#endif
    }

    void Core::DestroyDebugCallback(VkInstance instance) {
#if USE_VALIDATION_LAYERS
        if (m_debugMessenger != VK_NULL_HANDLE && vkDestroyDebugUtilsMessengerEXT != nullptr) {
            vkDestroyDebugUtilsMessengerEXT(instance, m_debugMessenger, nullptr);
            m_debugMessenger = VK_NULL_HANDLE;
        }
#else
        (void)instance;
#endif
    }
}