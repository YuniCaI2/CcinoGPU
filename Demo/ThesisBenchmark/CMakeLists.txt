cmake_minimum_required(VERSION 3.20)
project(CcinoThesisBenchmark LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(CCINO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(CCINO_RELEASE_BUILD "${CCINO_ROOT}/build/release" CACHE PATH "Path to prebuilt CcinoGPU release build directory")
set(BENCH_SHADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders")

find_package(Vulkan REQUIRED)
find_package(Threads REQUIRED)

# Common include paths matching CcinoGPU root build
set(CCINO_COMMON_INCLUDES
    "${CCINO_ROOT}"
    "${CCINO_ROOT}/RG"
    "${CCINO_ROOT}/Core"
    "${CCINO_ROOT}/ThirdPart/glm"
    "${CCINO_ROOT}/ThirdPart/json/include"
    "${CCINO_ROOT}/ThirdPart/VulkanMemoryAllocator/include"
    "${CCINO_ROOT}/ThirdPart/SDL/include"
    "${CCINO_ROOT}/ThirdPart/imgui"
    "${CCINO_ROOT}/ThirdPart/glslang"
)

set(CCINO_LLVM_INCLUDES
    "${CCINO_ROOT}/ThirdPart/llvm-project/llvm/include"
    "${CCINO_RELEASE_BUILD}/ThirdPart/llvm-project/llvm/include"
    "${CCINO_ROOT}/ThirdPart/llvm-project/clang/include"
    "${CCINO_RELEASE_BUILD}/ThirdPart/llvm-project/llvm/tools/clang/include"
)

# Prebuilt CcinoGPU runtime static libraries
set(CCINO_RUNTIME_LIBS
    "${CCINO_RELEASE_BUILD}/Context/libContext.a"
    "${CCINO_RELEASE_BUILD}/RG/libRG.a"
    "${CCINO_RELEASE_BUILD}/Core/libCore.a"
    "${CCINO_RELEASE_BUILD}/RHI/libRHI.a"
    "${CCINO_RELEASE_BUILD}/Utils/libUtils.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/libimgui.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/SDL/libSDL3.a"
    "${CCINO_RELEASE_BUILD}/GLSLCompiler/libGLSLCompiler.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/glslang/libglslang-default-resource-limits.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/SPIRV/libSPIRV.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/glslang/libglslang.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/External/spirv-tools/source/opt/libSPIRV-Tools-opt.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/External/spirv-tools/source/libSPIRV-Tools.a"
    Vulkan::Vulkan
    Threads::Threads
    dl
    m
    rt
)

# Prebuilt Clang/LLVM static libraries for BenchmarkShaderGen
set(CCINO_LLVM_LIB_DIR "${CCINO_RELEASE_BUILD}/ThirdPart/llvm-project/llvm/lib")
set(CCINO_CODEGEN_LIBS
    "${CCINO_RELEASE_BUILD}/CodeGenerator/libCodeGenerator.a"
    "${CCINO_RELEASE_BUILD}/GLSLCompiler/libGLSLCompiler.a"
    "${CCINO_RELEASE_BUILD}/Utils/libUtils.a"
    "${CCINO_LLVM_LIB_DIR}/libclangTooling.a"
    "${CCINO_LLVM_LIB_DIR}/libclangFormat.a"
    "${CCINO_LLVM_LIB_DIR}/libclangToolingInclusions.a"
    "${CCINO_LLVM_LIB_DIR}/libclangDriver.a"
    "${CCINO_LLVM_LIB_DIR}/libclangDependencyScanning.a"
    "${CCINO_LLVM_LIB_DIR}/libclangScalableStaticAnalysisFrontend.a"
    "${CCINO_LLVM_LIB_DIR}/libclangFrontend.a"
    "${CCINO_LLVM_LIB_DIR}/libclangOptions.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMPlugins.a"
    "${CCINO_LLVM_LIB_DIR}/libclangScalableStaticAnalysisAnalyses.a"
    "${CCINO_LLVM_LIB_DIR}/libclangScalableStaticAnalysisSourceTransformation.a"
    "${CCINO_LLVM_LIB_DIR}/libclangToolingCore.a"
    "${CCINO_LLVM_LIB_DIR}/libclangScalableStaticAnalysisCore.a"
    "${CCINO_LLVM_LIB_DIR}/libclangUnifiedSymbolResolution.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMWindowsDriver.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMOption.a"
    "${CCINO_LLVM_LIB_DIR}/libclangParse.a"
    "${CCINO_LLVM_LIB_DIR}/libclangSerialization.a"
    "${CCINO_LLVM_LIB_DIR}/libclangSema.a"
    "${CCINO_LLVM_LIB_DIR}/libclangAPINotes.a"
    "${CCINO_LLVM_LIB_DIR}/libclangAnalysisLifetimeSafety.a"
    "${CCINO_LLVM_LIB_DIR}/libclangSupport.a"
    "${CCINO_LLVM_LIB_DIR}/libclangEdit.a"
    "${CCINO_LLVM_LIB_DIR}/libclangRewrite.a"
    "${CCINO_LLVM_LIB_DIR}/libclangAnalysis.a"
    "${CCINO_LLVM_LIB_DIR}/libclangASTMatchers.a"
    "${CCINO_LLVM_LIB_DIR}/libclangAST.a"
    "${CCINO_LLVM_LIB_DIR}/libclangLex.a"
    "${CCINO_LLVM_LIB_DIR}/libclangBasic.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMFrontendOpenMP.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMScalarOpts.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMAggressiveInstCombine.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMInstCombine.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMFrontendOffloading.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMTransformUtils.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMObjectYAML.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMFrontendAtomic.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMAnalysis.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMProfileData.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMSymbolize.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoGSYM.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoPDB.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoCodeView.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoMSF.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoBTF.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoDWARF.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMFrontendHLSL.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMObject.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMMCParser.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMMC.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDebugInfoDWARFLowLevel.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMIRReader.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMBitReader.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMAsmParser.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMCore.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMRemarks.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMBitstreamReader.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMTextAPI.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMBinaryFormat.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMTargetParser.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMFrontendDirective.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMSupport.a"
    "${CCINO_LLVM_LIB_DIR}/libLLVMDemangle.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/glslang/libglslang-default-resource-limits.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/SPIRV/libSPIRV.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/glslang/libglslang.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/External/spirv-tools/source/opt/libSPIRV-Tools-opt.a"
    "${CCINO_RELEASE_BUILD}/ThirdPart/glslang/External/spirv-tools/source/libSPIRV-Tools.a"
    Threads::Threads
    dl
    m
    rt
)

# 1. Standalone Shader Generator & Frontend Compiler Benchmark
add_executable(BenchmarkShaderGen BenchmarkShaderGen.cpp)
target_include_directories(BenchmarkShaderGen PRIVATE ${CCINO_COMMON_INCLUDES} ${CCINO_LLVM_INCLUDES})
target_compile_definitions(BenchmarkShaderGen PRIVATE
    CCINO_PROJECT_DIR="${CCINO_ROOT}"
    BENCH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    BENCH_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    BENCH_SHADER_DIR="${BENCH_SHADER_DIR}"
    BENCH_COMPILE_COMMANDS="${CMAKE_CURRENT_BINARY_DIR}/compile_commands.json"
    CCINO_CLANG_RESOURCE_DIR="${CCINO_RELEASE_BUILD}/ThirdPart/llvm-project/llvm/lib/clang/23"
)
target_link_libraries(BenchmarkShaderGen PRIVATE ${CCINO_CODEGEN_LIBS})

# 2. Main Thesis Benchmark Executable (CcinoGPU vs Native Vulkan/GLSL)
add_executable(ThesisBenchmark
    main.cpp
    CcinoBenchmarks.cpp
    NativeVulkanRunner.cpp
)
target_include_directories(ThesisBenchmark PRIVATE ${CCINO_COMMON_INCLUDES} "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(ThesisBenchmark PRIVATE
    CCINO_PROJECT_DIR="${CCINO_ROOT}"
    CCINO_SHADER_DIR="${CCINO_ROOT}/.CcinoGPU/Shaders"
    BENCH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    BENCH_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}"
    BENCH_SHADER_DIR="${BENCH_SHADER_DIR}"
)
target_link_libraries(ThesisBenchmark PRIVATE ${CCINO_RUNTIME_LIBS})
