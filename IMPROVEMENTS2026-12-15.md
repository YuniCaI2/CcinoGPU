# CcinoGPU 改进清单（基于 RTX 5070 Ti 基准测试分析）

本文档汇总 `Demo/ThesisBenchmark` 对照测试（CcinoGPU vs 原生 Vulkan 1.4/GLSL 460）暴露出的性能短板、编译器缺口及工程问题，按模块与优先级整理，供后续迭代参考。

---

## 一、GPU 侧执行性能短板（同算法差距 4%–11%）

**实测现象**（关闭验证层，RTX 5070 Ti）：
- MatMul 16×16 Tiled：1024² 为 `0.628 ms` vs `0.565 ms`（`+11.2%`）；2048² 为 `4.766 ms` vs `4.312 ms`（`+10.5%`，差值随 $O(N^3)$ 线性放大，确认 96%+ 为 GPU 侧开销）。
- Path Tracing Opt（32 SPP）：`1.666 ms` vs `1.594 ms`（`+4.5%`）。
- Stencil 9×9 Halo（4096²）：`0.606 ms` vs `0.570 ms`（`+6.3%`）。

### 1. BDA `buffer_reference` 缺少 `readonly` / `writeonly` / `restrict`
- **位置**：`CodeGenerator/ASTGenerator_Decl.cpp`、`CodeGenerator/GLSLAST.cpp`
- **现状**：无论 C++ 侧声明 `rg.Read<T>` 还是 `rg.Write<T>`，统一生成无限定符的可写指针块 `layout(buffer_reference, scalar, ...) buffer T_Ref`。
- **影响**：驱动编译器必须保守假设任意两个 BDA 指针存在内存别名（Pointer Aliasing），无法走只读数据缓存（L1 RO），且阻碍循环不变量提拉（LICM）。
- **改法**：按 `BufferAccessFlagBits` 拆分为 `readonly restrict`、`writeonly restrict`、`restrict` 三种引用声明（或给只读访问器单独生成 `T_ReadRef`）。

### 2. 热循环内通过 `pc.uniformData.*` 反复二级指针解引用
- **位置**：`CodeGenerator/ASTGenerator_Expr.cpp`、`CodeGenerator/CppParser.cpp`
- **现状**：Lambda 捕获的所有标量、结构体与 `Accessor` 指针全部存放在显存 UniformBuffer 中，Shader 内每次使用均生成 `pc.uniformData.xxx`。
- **影响**：配合上述别名限制，热循环中反复访问 `pc.uniformData.dim`、`pc.uniformData.matA` 会增加多余访存与寄存器压力；而原生 GLSL 将小常量直接放在 Push Constant 硬件寄存器并在函数开头读入局部变量。
- **改法**：
  1. 在生成的 `void main()` 入口将捕获的标量与 BDA 指针一次性加载到局部变量；
  2. 总字节数 ≤ 128B 的标量/小常量直接内联至 Push Constant，仅大块/数组走 UniformBuffer BDA。

### 3. SPIR-V 后处理与无用声明冗余
- **位置**：`GLSLCompiler/GLSLCompiler.cpp`、`CodeGenerator/CppParser.cpp`
- **现状**：`GlslangToSpv` 后未接入 `spirv-opt`；每个 Shader 头部无条件注入全部 16 条 `#extension` 和 7 个全局 Bindless 纹理/图像数组声明（实测同算法 SPV 体积较手写 GLSL 大约 60%–70%）。
- **改法**：按 Shader 实际使用的特性按需输出 `#extension` 与纹理数组声明；在 `GLSLCompiler::CompileToSpv` 接入已链接的 `SPIRV-Tools-opt`（`RegisterPerformancePasses`）。

---

## 二、CPU 侧与运行时开销（短内核固定多出 10–20 µs）

**实测现象**：3D 光栅化 `0.049 ms` vs `0.030 ms`（`+19 µs`）；Prefix Sum 5-Pass `0.392 ms` vs `0.378 ms`（`+14 µs`）；Reduction `0.356 ms` vs `0.350 ms`（`+6 µs`）。

### 1. `RGBuilder::Run()` 重复构图与重复绑定
- **位置**：`RG/RenderGraph.cpp`（`Run` / `GenerateCommands`）
- **现状**：每次 `Run()` 都重跑 `BuildGraph()`（Kahn 拓扑排序 + 屏障推导），每次录制都同时绑定 Compute 和 Graphics 两个描述符集，且每轮重新执行 `bindUniforms` 与 `vmaFlushAllocation`。
- **改法**：为 `RGBuilder` 增加 `m_dirty` 脏标记，静态图结构未变化时复用拓扑与屏障缓存；仅绑定当前图实际包含的管线绑定点。

### 2. `VkImageView` 每轮重建与回收
- **位置**：`RG/RenderGraph.cpp`（`CreateRenderTargetView`）、`RHI/DescriptorSlot.cpp`（`BindTexture2DUAV` / `BindTexture2DSRV`）
- **现状**：每次执行图形 Pass 或重绑纹理都会新建 `VkImageView` 并将旧 View 推入延迟回收队列。
- **改法**：按 `(textureRID, ViewRange)` 在纹理对象或 RHI 层缓存 `VkImageView`，仅当资源销毁或 ViewRange 变化时重建。

### 3. 集成 `VkPipelineCache` 磁盘持久化
- **位置**：`RHI/Core.{h,cpp}`、`RHI/ComputePipeline.cpp`
- **现状**：`vkCreateComputePipelines` 传入 `VK_NULL_HANDLE`。独立基准实测 11 个 CcinoGPU Compute SPV 持久化后热启动重建由 `112.16 ms` 降至 `0.399 ms`（**281× 加速**）。
- **改法**：在 `RHI::Core` 维护全局 `VkPipelineCache`，启动时校验 `pipelineCacheUUID` / VendorID / DeviceID 并从磁盘加载，退出时 `vkGetPipelineCacheData` 落盘；`ComputePipeline::Init` 传入该缓存。

### 4. 增加 GPU 硬件时间戳查询
- **位置**：`RHI/Context.{h,cpp}`、`RG/RenderGraph.cpp`
- **现状**：仅能通过 CPU `steady_clock` + `vkQueueWaitIdle` 测端到端耗时，无法直接分离 CPU 录制与纯 GPU 执行时间。
- **改法**：封装 `VK_QUERY_TYPE_TIMESTAMP` 查询池，按 Pass 自动插桩输出纯 GPU 耗时（ms）。

---

## 三、CodeGenerator 前端完备性与编译速度

### 1. 缺失语言特性（直接影响任务书底线指标）
- **`switch` / `case` / `default`**（`CodeGenerator/ASTGenerator_Stmt.cpp`）：在 `GLSLAST` 新增 `SwitchStmt`/`CaseStmt`/`DefaultStmt` 节点，直接 1:1 降级为 GLSL 460 原生 `switch`。
- **`goto` / `label`**（`CodeGenerator/ASTGenerator_Stmt.cpp`）：对含 `GotoStmt` 的函数体构建局部基本块 CFG，执行状态机结构化变换（`int _pc = 0; while (true) { switch (_pc) { ... } }`）。
- **非类型模板参数值表达式**（`CodeGenerator/ASTGenerator_Expr.cpp`）：处理 `clang::SubstNonTypeTemplateParmExpr`，直接递归 `ProcessClangExpr(expr->getReplacement())`，使 `template<int N>` 可在函数体内直接作为常量使用。
- **有界物理指针算术封装**（`RG/Accessor.h`）：在 `Accessor<T, Flags>` 基础上封装轻量 `DevicePtr<T>`，显式支持 `ptr + offset`、`++ptr`、解引用等语义并映射至 BDA 偏移。

### 2. 编译器边界 Bug（基准编写过程中实际触发）
- **GLSL 保留字碰撞**（`CodeGenerator/ASTGenerator_Expr.cpp` / `ASTGenerator_Decl.cpp` / `SignatureFlattener.cpp`）：C++ 合法变量/形参名（如 `input`、`output`、`in`、`out`、`sample`、`flat`、`smooth`、`filter`）直接透传会导致 `glslang` 报语法错误。需建立 GLSL 保留字表，自动加前缀转义（如 `_cc_input`）。
- **`std::array` 初始化列表嵌套大括号**（`CodeGenerator/ASTGenerator_Expr.cpp:ProcessInitList`）：`std::array<float, 9> w = { ... };` 因内部聚合数组多一层 `InitListExpr`，被生成为非法的 `float[9]({...})`。遇到 `std::array` 时剥离内层唯一 `InitListExpr` 即可。

### 3. 前端冷编译耗时优化
- **位置**：`CodeGenerator/CppParser.cpp`、`CodeGenerator/GloabalShaderTable.cpp`
- **现状**：增量缓存命中极快（全仓库 53 Shader 热检仅 `36.94 ms`，对比冷编译 `7,432.6 ms` 加速 `201×`），但单 TU 冷解析仍需 ~`2.2 s`，97% 耗时在 Clang 重复解析 `CcinoContext.h` / `glm` / `vulkan.h` 头文件。
- **改法**：
  1. 为公共引擎头生成 Clang 预编译头（PCH）并在 `ClangTool` 参数调整器中注入 `-include-pch`；
  2. 配置 `FrontendOptions::SkipFunctionBodies` 跳过与 Shader 无关的宿主函数体解析；
  3. `GlobalShaderTableManager::GetSkipCppSourceAbsolutePaths()` 不应硬编码检查 `CCINO_SHADER_DIR`，改为以 `tablePath` 所在目录推导输出目录，便于独立目标复用。

---

## 四、杂项清理

- **拼写修正**：`RHI::GeometryFlagBits::QPAQUE` → `OPAQUE`（`RHI/RHIStruct.h`）；`CodeGenerator/GloabalShaderTable.{h,cpp}` → `GlobalShaderTable.{h,cpp}`。
- **既有单测排查**：`ctest` 中 `RadianceCascadesTest.ThinFilterInnerEmitterAndSingleFrameComposite`（`Tests/test_radiance_cascades.cpp:88`）存在一处浮点断言差异，后续迭代时可顺手核查。

---

## 五、建议推进顺序

| 优先级 | 改进项 | 预期收益 |
| :---: | :--- | :--- |
| **P0** | `Accessor` 生成 `readonly`/`writeonly` + `restrict`，并在 `main()` 头部缓存 `pc.uniformData` | 消除 MatMul / Stencil / Path Tracing 4%–11% GPU 同算法差距 |
| **P0** | `ASTGenerator` 支持 `SwitchStmt`、`GotoStmt` 状态机、`SubstNonTypeTemplateParmExpr`、保留字转义与 `std::array` 初始化修复 | 补齐任务书底线功能完备性，消除常见编译踩坑 |
| **P1** | `RHI::Core` 集成 `VkPipelineCache` 磁盘持久化 | 热启动管线重建提速两个数量级（~280×） |
| **P1** | `RGBuilder` 静态图缓存 + `VkImageView` 缓存 + `VK_QUERY_TYPE_TIMESTAMP` | 压平短内核 10–20 µs CPU 固定开销，提供纯 GPU 计时能力 |
| **P2** | Clang PCH 冷编译提速、`spirv-opt` 接入、按需输出扩展/Bindless 声明 | 缩短冷编译时间、减小 SPV 体积 |
