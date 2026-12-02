#include "RHI/Debug.h"

namespace Ccino::RHI {
#if USE_VALIDATION_LAYERS
    void Debug::Init(Core* core) {
        m_core = core;
    }

    void Debug::Destroy() {
        m_core = nullptr;
    }

    void Debug::Begin(VkCommandBuffer commandBuffer, const char* name, const DebugLabelColor& color) const {
        if (m_core == nullptr || commandBuffer == VK_NULL_HANDLE ||
            m_core->vkCmdBeginDebugUtilsLabelEXT == nullptr || m_core->vkCmdEndDebugUtilsLabelEXT == nullptr) {
            return;
        }
        VkDebugUtilsLabelEXT label{};
        label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        label.pLabelName = (name != nullptr) ? name : "Unnamed";
        label.color[0] = color[0];
        label.color[1] = color[1];
        label.color[2] = color[2];
        label.color[3] = color[3];
        m_core->vkCmdBeginDebugUtilsLabelEXT(commandBuffer, &label);
    }

    void Debug::End(VkCommandBuffer commandBuffer) const {
        if (m_core == nullptr || commandBuffer == VK_NULL_HANDLE ||
            m_core->vkCmdBeginDebugUtilsLabelEXT == nullptr || m_core->vkCmdEndDebugUtilsLabelEXT == nullptr) {
            return;
        }
        m_core->vkCmdEndDebugUtilsLabelEXT(commandBuffer);
    }

    ScopedDebugLabel::ScopedDebugLabel(const Debug& debug, VkCommandBuffer commandBuffer, const char* name,
        const DebugLabelColor& color)
        : m_debug(&debug)
        , m_commandBuffer(commandBuffer) {
        m_debug->Begin(m_commandBuffer, name, color);
    }

    ScopedDebugLabel::~ScopedDebugLabel() {
        if (m_debug != nullptr) {
            m_debug->End(m_commandBuffer);
        }
    }
#endif
}
