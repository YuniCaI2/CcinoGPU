# ThesisBenchmark

面向 CcinoGPU 毕业设计的独立对照评测套件，用于对比 **CcinoGPU 单源 C++23** 与 **原生 Vulkan 1.4 + GLSL 460** 在功能完备性、计算性能、渲染性能/像素一致性、编译/管线缓存开销及代码生产力五个维度的实测表现。

独立于主工程 `Demo/CMakeLists.txt` 构建，直接复用 `build/release/` 预编译静态库，不污染 `.CcinoGPU/Shaders`。

---

## 目录结构

```text
Demo/ThesisBenchmark/
├── CMakeLists.txt           # 独立 CMake 工程，链接 build/release/*.a
├── SharedKernels.h          # CPU/GPU 单源共享结构体、函数与模板库
├── CcinoBenchmarks.{h,cpp}  # CcinoGPU 单源 Compute / Graphics Pass 实现
├── NativeVulkanRunner.{h,cpp} # 原生 Vulkan 1.4 + GLSL 对照与 VkPipelineCache 基准
├── GlslShaders/             # 13 个手写 GLSL 460 参考着色器
├── BenchmarkShaderGen.cpp   # 独立前端编译计时（C++->GLSL->SPV）与 AST 特性探针
├── main.cpp                 # 主评测入口、数值/像素校核、SLOC 统计与 JSON 导出
└── Proposal/                # 杭电毕业设计开题报告（.md / .docx / 生成脚本）
```

---

## 构建与运行

前置条件：主仓库已完成 Release 构建（`build/release/` 中存在 `libContext.a`、`libRG.a`、`libCore.a`、`libRHI.a`、`libUtils.a`、`libCodeGenerator.a`、`libGLSLCompiler.a`）。

```bash
# 1. 进入 Nix 开发环境
nix develop

# 2. 配置并编译独立基准工程
cmake -S Demo/ThesisBenchmark -B build/thesis_benchmark -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/thesis_benchmark --parallel

# 3. 生成 CcinoGPU 着色器 IR/SPV 并记录前端编译指标与 AST 探针
./build/thesis_benchmark/BenchmarkShaderGen

# 4. 运行完整基准测试（关闭驱动全局磁盘缓存，确保 VkPipelineCache 冷/热对比准确）
__GL_SHADER_DISK_CACHE=0 ./build/thesis_benchmark/ThesisBenchmark
```

若修改了主工程 `RHI/`、`RG/`、`Core/`、`Context/` 或 `CodeGenerator/` 源码，需先同步增量编译主工程静态库再重新链接：

```bash
cmake --build build/release --target RHI Core RG Context Utils CodeGenerator GLSLCompiler --parallel
cmake --build build/thesis_benchmark --parallel
```

---

## 评测内容与输出产物

| 套件 | 覆盖指标 | 验证与输出 |
| :--- | :--- | :--- |
| **Suite 1 & 5B** | BDA 指针算术、函数/类模板、单实例 Compute→Graphics、CPU/GPU 共享一致 | 4,096 组 CPU/GPU 误差校核；`unified_pipeline.bmp` |
| **Suite 2** | MatMul (1024²/2048²)、Stencil 9×9 (4096²)、Reduction (67M)、Prefix Sum (16.7M) | 预热 5 轮、采样 10–25 轮取中位数（`vkQueueWaitIdle`）与全量数值校核 |
| **Suite 3** | RayQuery 路径追踪 (512², 32 SPP, 5 Bounces)、3D 光照光栅化 (512²) | 帧时间 + 逐像素 `maxAbsDiff`/`MAE`/`PSNR`；`pt_*.bmp`、`raster_*.bmp` |
| **Suite 4** | C++→GLSL→SPV 前端耗时、AST 探针、`VkPipelineCache` 磁盘冷/热重建 | 独立 `VkDevice` 测冷/热管线创建；`compile_metrics.json`、`ccino_pipeline_cache.bin` |
| **Suite 5A** | CcinoGPU vs 原生 Vulkan/GLSL 代码行数（SLOC） | 自动去空行/去注释统计，输出至控制台与 JSON |

全部运行产物位于 `build/thesis_benchmark/`（已在 `.gitignore` 中忽略）：
- 生成着色器与编译指标：`build/thesis_benchmark/generated_shaders/`（含 `*.glsl`、`*.spv`、`*.json`、`compile_metrics.json`）
- 汇总基准数据与对比图像：`build/thesis_benchmark/results/`（含 `benchmark_results.json` 与 `*.bmp`）

---

## 扩展新基准与更新开题报告

1. **新增算子**：在 `CcinoBenchmarks.cpp` 添加 `AddPass<"...">` 与对照方法，在 `GlslShaders/` 添加对应 GLSL，并在 `NativeVulkanRunner.cpp` / `main.cpp` 中接入即可（重新执行 `BenchmarkShaderGen` → `ThesisBenchmark`）。
2. **重生成开题报告 `.docx`**：编辑 `Proposal/开题报告_*.md` 后执行：
   ```bash
   python3 Demo/ThesisBenchmark/Proposal/generate_docx.py
   ```
