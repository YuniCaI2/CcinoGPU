#include "Context/CcinoContext.h"
#include "Core/Buffer.h"
#include "RG/RenderGraph.h"
#include "RHI/Core.h"
#include "Utils/CcinoType.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

//这个代码用来测试不同方法的SumArray的时间差距是多少？
//这里会随机生成等长到多个数组，使用不同的方法来进行求和，然后测试最后的值是多少
static constexpr size_t ARRARY_SIZE = 100000000;

std::vector<uint32_t> GenerateRandomArray(size_t size) {
    std::vector<uint32_t> arr(size);

    std::random_device rd;
    std::mt19937 gen(rd()); //rd()会返回一个非确定性的种子，就行srand填入time()类似
    std::uniform_int_distribution<> dis(1, 10); //均匀生成1-100的随机整数

    for (size_t i = 0; i < size; ++i) {
        arr[i] = dis(gen);
    }
    return arr;
}

void SumArray1(Ccino::Context& context, Ccino::RGBuilder& builder, RID& input, RID& output) {
    uint32_t currentCount = ARRARY_SIZE;
    bool flag = true;

    do {
        uint32_t numGroups = (currentCount + 255u) / 256u;
        RID readRID  = flag ? input : output;
        RID writeRID = flag ? output : input;

        builder.AddPass<"SumArray1Pass1">([readRID, writeRID, currentCount, numGroups](Ccino::RGBuilder& rg, RID& passRID) mutable {
            auto inputAccessor  = rg.Read<uint32_t>(readRID, passRID);
            auto outputAccessor = rg.Write<uint32_t>(writeRID, passRID);

            rg.AddCS<{256, 1, 1}>([=]() {
                CCINO_SHARED std::array<uint32_t, 256> localArray;

                uint32_t gid = Ccino::ComputeGlobalID.x;
                uint32_t lid = Ccino::ComputeLocalID.x;

                // 1. 不提前 return，越界线程填 0u
                localArray[lid] = (gid < currentCount) ? inputAccessor[gid] : 0u;
                Ccino::Barrier(); // 2. 进循环前必须同步一次！

                // 3. s 用 uint32_t，避免 GLSL uint/int 混用报错
                for (uint32_t s = 128u; s > 0u; s >>= 1u) {
                    if (lid < s) {
                        localArray[lid] += localArray[lid + s];
                    }
                    Ccino::Barrier();
                }

                if (lid == 0u) {
                    outputAccessor[Ccino::ComputeWorkGroupID.x] = localArray[0];
                }
            }, {numGroups, 1, 1});
        });

        currentCount = numGroups;
        flag = !flag;
    } while (currentCount > 1u);
}

void SumArray2(Ccino::Context& context, Ccino::RGBuilder& builder, RID& input, RID& output) {
    uint32_t currentCount = ARRARY_SIZE;
    bool flag = true;

    uint32_t numGroups = (currentCount + 255u) / 256u;
    RID readRID  = flag ? input : output;
    RID writeRID = flag ? output : input;

    builder.AddPass<"SumArray1Pass2">([readRID, writeRID](Ccino::RGBuilder& rg, RID& passRID) mutable {
        auto inputAccessor  = rg.Read<uint32_t>(readRID, passRID);
        auto outputAccessor = rg.Write<uint32_t>(writeRID, passRID);

        uint32_t count = static_cast<uint32_t>(ARRARY_SIZE);
        uint32_t numGroups = 2048u;

        rg.AddCS<{256, 1, 1}>([=]() {
            CCINO_SHARED std::array<uint32_t, 32> localArray;

            uint32_t gid    = Ccino::ComputeGlobalID.x;
            uint32_t lid    = Ccino::ComputeLocalID.x;
            uint32_t stride = 256u * numGroups;

            uint32_t sum = 0u;
            for (uint32_t i = gid; i < count; i += stride) {
                sum += inputAccessor[i];
            }

            sum = Ccino::SubgroupAdd(sum);
            if (Ccino::SubgroupElect()) {
                localArray[Ccino::SubgroupID] = sum;
            }
            Ccino::Barrier();

            if (Ccino::SubgroupID == 0u) {
                uint32_t partial = (Ccino::SubgroupInvocationID < Ccino::NumSubgroups)
                                 ? localArray[Ccino::SubgroupInvocationID]
                                 : 0u;
                uint32_t wgSum = Ccino::SubgroupAdd(partial);
                if (Ccino::SubgroupElect()) {
                    Ccino::AtomicAdd(outputAccessor[0], wgSum);
                }
            }
        }, {numGroups, 1, 1});
    });
}

void PrintTime(uint32_t inputBytes, uint32_t cpuSum, uint32_t gpuSum, float cpuMs, float gpuMs) {
    std::cout << std::fixed << std::setprecision(3);
    std::cout << "Array size : " << ARRARY_SIZE << " (" << (inputBytes / (1024.0 * 1024.0)) << " MB)\n";
    std::cout << "CPU sum    : " << cpuSum << " | time: " << cpuMs << " ms\n";
    std::cout << "GPU sum    : " << gpuSum << " | time: " << gpuMs << " ms (Run + vkQueueWaitIdle)\n";
    std::cout << "Match      : " << (static_cast<uint64_t>(gpuSum) == cpuSum ? "PASS" : "FAIL") << "\n";
}



int main() {
    auto arr = GenerateRandomArray(ARRARY_SIZE);

    // CPU 参考求和与计时
    const auto cpuStart = std::chrono::steady_clock::now();
    uint64_t cpuSum = 0;
    for (uint32_t v : arr) {
        cpuSum += v;
    }
    const auto cpuEnd = std::chrono::steady_clock::now();
    const double cpuMs = std::chrono::duration<double, std::milli>(cpuEnd - cpuStart).count();

    Ccino::Context ctx;
    RHISettings settings{};
    settings.bUseSwapChain = false;
    settings.flightFrameCount = 1;
    if (!ctx.Init(settings)) {
        std::cerr << "Failed to initialize Ccino context\n";
        return 1;
    }

    const uint32_t inputBytes  = static_cast<uint32_t>(ARRARY_SIZE * sizeof(uint32_t));
    const uint32_t outCount    = static_cast<uint32_t>((ARRARY_SIZE + 255u) / 256u);
    const uint32_t outputBytes = static_cast<uint32_t>(outCount * sizeof(uint32_t));

    Ccino::Ref<Ccino::Buffer> inputBuf = ctx.CreateBuffer(Ccino::Buffer::CreateArgs{
        .size = inputBytes,
        .usage = Ccino::BufferUsage::Storage,
        .hostAccess = Ccino::RHI::HostAccess::None,
    });
    Ccino::Ref<Ccino::Buffer> outputBuf = ctx.CreateBuffer(Ccino::Buffer::CreateArgs{
        .size = outputBytes,
        .usage = Ccino::BufferUsage::Storage,
        .hostAccess = Ccino::RHI::HostAccess::None,
    });

    inputBuf->Copy(arr.data());
    inputBuf->Flush();

    Ccino::RGBuilder* builder = ctx.CreateRGBuilder("SumArray");
    RID inputRID  = builder->CreateExternalBuffer(inputBuf);
    RID outputRID = builder->CreateExternalBuffer(outputBuf);

    SumArray2(ctx, *builder, inputRID, outputRID);

    VkQueue graphicsQueue = ctx.GetRHIContext().GetCore().GetVkQueue(CommandQueueType::GRAPHICS);
    vkQueueWaitIdle(graphicsQueue);

    const auto gpuStart = std::chrono::steady_clock::now();
    if (!ctx.Run("SumArray")) {
        std::cerr << "Failed to run SumArray render graph\n";
        return 1;
    }
    vkQueueWaitIdle(graphicsQueue);
    const auto gpuEnd = std::chrono::steady_clock::now();
    const double gpuMs = std::chrono::duration<double, std::milli>(gpuEnd - gpuStart).count();

    std::vector<uint32_t> gpuOut(outCount, 0u);
    outputBuf->Readback(gpuOut.data());
    const uint32_t gpuSum = gpuOut[0];

    PrintTime(inputBytes, cpuSum, gpuSum, cpuMs, gpuMs);

    inputBuf.Reset();
    outputBuf.Reset();
    ctx.DestroyRGBuilder("SumArray");
    ctx.Destroy();

    return (static_cast<uint64_t>(gpuSum) == cpuSum) ? 0 : 1;
}
