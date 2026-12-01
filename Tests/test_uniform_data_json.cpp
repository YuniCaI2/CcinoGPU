#include "ShaderStruct/UniformData.h"
#include "RHI/DescriptorSlot.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
    using Ccino::DescriptorSlotLayout;
    using Ccino::GetUniformTypeInfo;
    using Ccino::UniformData;
    using Ccino::UniformDataType;
    using Ccino::UniformOffset;
    using Ccino::UniformTypeInfo;
    using nlohmann::json;

    const std::pair<UniformDataType, const char*> kAllUniformDataTypes[] = {
        // Resource
        {UniformDataType::Buffer,                "Buffer"},
        {UniformDataType::SampledImage,          "SampledImage"},
        {UniformDataType::StorageImage,          "StorageImage"},
        {UniformDataType::Sampler,               "Sampler"},
        {UniformDataType::AccelerationStructure, "AccelerationStructure"},

        // Param
        {UniformDataType::Bool,  "Bool"},
        {UniformDataType::Param, "Param"},
    };
}

TEST(UniformDataJson, AllUniformDataTypesRoundTrip) {
    for (const auto& [type, expectedName] : kAllUniformDataTypes) {
        const json j = type;
        ASSERT_TRUE(j.is_string()) << expectedName;
        EXPECT_EQ(j.get<std::string>(), expectedName);

        const json reparsed = json::parse(j.dump());
        EXPECT_EQ(reparsed.get<UniformDataType>(), type) << expectedName;
    }

    EXPECT_THROW(json("InvalidType").get<UniformDataType>(), json::out_of_range);
    EXPECT_THROW(json(static_cast<UniformDataType>(999)), json::out_of_range);
}

TEST(UniformDataJson, UniformDataRoundTrip) {
    const UniformData original = UniformData::Param<glm::mat4>("uViewProj");
    const json j = original;

    ASSERT_TRUE(j.is_object());
    EXPECT_EQ(j.at("name"), "uViewProj");
    EXPECT_EQ(j.at("dataType"), "Param");
    EXPECT_EQ(j.at("dimension"), 1u);
    EXPECT_EQ(j.at("uniformTypeInfo").at("size"), 64u);
    EXPECT_EQ(j.at("uniformTypeInfo").at("alignment"), 4u);

    const UniformData deserialized = json::parse(j.dump()).get<UniformData>();
    EXPECT_EQ(deserialized, original);

    const UniformData customStruct{"uCustom", UniformDataType::Param, 2u, UniformTypeInfo{12u, 8u}};
    EXPECT_EQ(json::parse(json(customStruct).dump()).get<UniformData>(), customStruct);

    const json missingField = {{"name", "onlyName"}};
    EXPECT_THROW(missingField.get<UniformData>(), json::out_of_range);
}

TEST(UniformDataJson, DescriptorSlotLayoutRoundTripAndScalarConsistency) {
    const DescriptorSlotLayout emptyLayout{};
    EXPECT_EQ(json::parse(json(emptyLayout).dump()).get<DescriptorSlotLayout>(), emptyLayout);

    const DescriptorSlotLayout layout = {
        {"result",   UniformDataType::Buffer},
        {"albedo",   UniformDataType::SampledImage},
        {"outImage", UniformDataType::StorageImage},
        {"linear",   UniformDataType::Sampler},
        {"tlas",     UniformDataType::AccelerationStructure},
        {"custom",   UniformDataType::Param, 2u, UniformTypeInfo{12u, 8u}},
        UniformData::Param<bool>("flag"),
        UniformData::Param<glm::bvec3>("flags"),
        UniformData::Param<float>("exposure"),
        UniformData::Param<glm::vec3>("lightDir"),
        UniformData::Param<glm::mat4>("viewProj"),
        UniformData::Param<glm::dmat3x2>("dmat"),
    };

    const std::string dumped = json(layout).dump(2);
    const DescriptorSlotLayout restored = json::parse(dumped).get<DescriptorSlotLayout>();
    EXPECT_EQ(restored, layout);

    uint32_t originalSize = 0;
    uint32_t restoredSize = 0;
    const auto originalOffsets = Ccino::RHI::DescriptorSlotBinding::GetOffsetsTable(layout, originalSize);
    const auto restoredOffsets = Ccino::RHI::DescriptorSlotBinding::GetOffsetsTable(restored, restoredSize);
    EXPECT_EQ(restoredSize, originalSize);
    EXPECT_EQ(restoredOffsets, originalOffsets);
}

TEST(UniformDataJson, UniformOffsetAndUniformTypeInfoRoundTrip) {
    std::unordered_map<std::string, UniformOffset> offsets = {
        {"result", {0u, UniformDataType::Buffer, 1u, UniformTypeInfo{8u, 8u}}},
        {"f",      {8u, UniformDataType::Param, 1u, UniformTypeInfo{4u, 4u}}},
        {"b3",     {12u, UniformDataType::Bool, 1u, UniformTypeInfo{12u, 4u}}},
        {"custom", {24u, UniformDataType::Param, 2u, UniformTypeInfo{12u, 8u}}},
    };

    const auto restoredOffsets = json::parse(json(offsets).dump()).get<std::unordered_map<std::string, UniformOffset>>();
    EXPECT_EQ(restoredOffsets, offsets);

    for (const auto& [type, name] : kAllUniformDataTypes) {
        if (type == UniformDataType::Bool || type == UniformDataType::Param) {
            EXPECT_THROW((void)GetUniformTypeInfo(type), std::invalid_argument) << name;
            continue;
        }
        const UniformTypeInfo info = GetUniformTypeInfo(type);
        const json j = info;

        EXPECT_EQ(j.at("size"), info.size) << name;
        EXPECT_EQ(j.at("alignment"), info.alignment) << name;

        const UniformTypeInfo restoredInfo = json::parse(j.dump()).get<UniformTypeInfo>();
        EXPECT_EQ(restoredInfo, info) << name;
    }
}
