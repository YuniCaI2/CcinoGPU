#pragma once
#include <cstdint>
#include "RHI/Context.h"
#include "Core/Texture.h"
#include "Utils/Hash.h"
#include "Utils/RefCounted.hpp"

namespace Ccino {

    //和 RHI 创建时传入的 VK_IMAGE_TYPE_2D 对齐
    //仿照 Buffer: 只作为存储媒介, Format/Usage 都是运行期 CreateArgs, 不合法组合运行期抛异常
    class Texture2D : public RefCounted {
    public:
        virtual ~Texture2D() {
            Delete();
        }

        struct CreateArgs {
            uint32_t width = 1;
            uint32_t height = 1;
            uint32_t mipLevels = 1;
            TextureFormat format = TextureFormat::RGBA8_sRGB;
            TextureUsage usage = TextureUsage::Sampled | TextureUsage::TransferDst;

            bool operator==(const CreateArgs&) const = default;
        };

        static Ref<Texture2D> Create(RHI::Context& context, const CreateArgs& createArgs) {
            auto texture = Ref<Texture2D>::Make();
            texture->CreateImpl(context, createArgs);
            return texture;
        }

        void Delete();
        //整张纹理按紧密排列读回到 data, 纹理需要 TransferSrc usage
        bool Readback(void* data);

        RID GetRHI() const { return m_rhiTexture; }
        CreateArgs GetCreateArgs() const { return m_createArgs; }

    private:
        friend class Ref<Texture2D>;
        Texture2D() = default;

        void CreateImpl(RHI::Context& context, const CreateArgs& createArgs);

        RID m_rhiTexture = RID::Invalid();
        RHI::Context* m_context = nullptr;
        CreateArgs m_createArgs{};
    };
}

//处理CreateArgs Hash
namespace std {
    template<>
    struct hash<Ccino::Texture2D::CreateArgs>
        : Ccino::Detail::MemberHash<
            &Ccino::Texture2D::CreateArgs::width,
            &Ccino::Texture2D::CreateArgs::height,
            &Ccino::Texture2D::CreateArgs::mipLevels,
            &Ccino::Texture2D::CreateArgs::format,
            &Ccino::Texture2D::CreateArgs::usage> {};
}
