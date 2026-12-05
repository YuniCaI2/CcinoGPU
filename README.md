# CcinoGPU

**CcinoGPU** 是一个基于 **Vulkan 1.4** 与 **C++23** 的 GPU 渲染与计算框架。

写 Vulkan 最繁琐的地方往往不是渲染算法本身，而是无休止的 Descriptor Set 样板代码、手算 `VkImageMemoryBarrier2` 状态转换，以及在 C++ 与 GLSL 两套代码之间来回同步结构体布局。CcinoGPU 的目标很简单：**让你留在 C++ 里写完全部渲染和计算逻辑**——直接在 RenderGraph 的 Pass 中用 C++ Lambda 编写着色器，自然地捕获 C++ 变量，剩下的 AST 转译、SPIR-V 编译、Bindless/BDA 绑定和管线屏障全部交给框架处理。

<p align="center">
  <img src="Docs/Images/ParticleGalaxy.jpg" alt="ParticleGalaxy - Lorenz Attractor" width="680" />
  <br />
  <em>内置示例 <code>Demo/ParticleGalaxy</code>：纯 C++ 编写的 4-Pass 管线，实时模拟并渲染 26 万个粒子在奇异吸引子中的流动轨迹（图为 Lorenz 吸引子）</em>
</p>

---

## 核心特性

- **用 C++ Lambda 直接写 Shader（Clang LibTooling 驱动）**
  无需手写和维护独立的 `.glsl` 文件。构建期 `CodeGenerator` 会通过 Clang LibTooling 解析 C++ 语法树，将 Pass 中的 Compute (`AddCS`)、Vertex / Fragment (`AddVSAndFS`) Lambda 以及调用的自由函数、自定义结构体自动降级为 Vulkan GLSL 460，并由 `glslang` 编译为 SPIR-V 1.6；支持通过模板参数声明 **Shader 变体（Variant）**（如 `AddVSAndFS<"PBR">` / `AddCS<..., "GBuffer">`），在同一 Pass 内按需切换不同着色器管线。
- **零样板代码的自动反射与绑定（`scalar` 布局）**
  着色器 Lambda 按值捕获的 C++ 变量——包括标量、向量、矩阵、**自定义 C++ 结构体**、**定长数组（含 `std::array<Viewer<...>, N>` 纹理视图数组）**以及 Buffer 访问器/加速结构视图——会在编译期自动反射出基于 `GL_EXT_scalar_block_layout` 的内存布局，运行时自动打包上传，不再需要手动声明 `VkDescriptorSetLayout` 或逐字段对齐 `std140`。
- **全 Bindless 与 BDA（Buffer Device Address）底座**
  - **Buffer & 加速结构（TLAS）**：全部走 64 位设备地址（`bufferDeviceAddress` / `vkGetAccelerationStructureDeviceAddressKHR`），着色器直接通过指针读写内存或构造 `accelerationStructureEXT` 进行硬件光线查询，不占任何 Descriptor 槽位。
  - **Texture & Sampler**：统一收纳在全局 `UPDATE_AFTER_BIND` 描述符数组中，以 32 位索引访问，支持在着色器中按动态槽位索引采样纹理数组。
  - **8 字节 Push Constant**：每次派发/绘制仅推送当前飞行帧 Uniform Buffer 的 8 字节设备地址。
- **声明式 RenderGraph**
  通过 `Read` / `Write` / `ReadWrite`（Buffer）、`Sample` / `LoadUAV` / `StoreUAV` / `LoadStoreUAV` / `RTView`（Texture）以及 `ReadAS`（只读 `TLAS`）声明资源读写意图，RenderGraph 自动完成资源版本追踪、Pass 拓扑排序，并生成精确的 `Synchronization2` 内存与布局转换屏障。同时支持 `Custom Pass`（`AddCustom`）、多资源批量注册、内置全屏绘制工具（`RG/BasicPasses/FullScreenPass.h`）以及 `VK_EXT_debug_utils` 自动 Pass 调试标签注入。
- **硬件光线查询（RayQuery）支持**
  在 `Core` 层提供 `BLAS` / `TLAS` 引用封装，在着色器 Lambda 中可直接使用 `Ccino::RayQueryEXT`、`RayQueryInitializeEXT`、`RayQueryProceedEXT` 等内建接口编写 `GL_EXT_ray_query` 光线查询逻辑，已用于实现实时 DDGI 全局光照、渐进式 PBR 路径追踪与 GPU MeshCard 生成。
- **拥抱现代 Vulkan 扩展**
  图形管线基于 `VK_KHR_dynamic_rendering` 与 `VK_EXT_shader_object` 构建，告别臃肿的 `VkRenderPass`、`VkFramebuffer` 和管线状态组合爆炸；光追查询基于 `VK_KHR_acceleration_structure` 与 `VK_KHR_ray_query`；启用验证层时自动结合 `VK_EXT_debug_utils` 在 RenderDoc / Nsight 中呈现各 Pass 调试标签。

---

## 代码长什么样？

在 CcinoGPU 中，CPU 侧的 Pass 编排和 GPU 侧的 Shader 逻辑写在同一个文件、同一个上下文里。

下面是一段完整的离屏渲染示例（摘自 `Demo/OfflineTriangle`）：无需顶点缓冲，直接在 C++ Lambda 中定义顶点与片元着色器，渲染到纹理并读回内存：

```cpp
Ccino::RGBuilder* builder = ctx.CreateRGBuilder("OfflineTriangle");
RID targetRID = builder->CreateExternalTexture2D(target);

builder->AddPass<"OfflineTrianglePass">([&](Ccino::RGBuilder& rg, RID& passRID) {
    Ccino::Vec4 red(1.0f, 0.0f, 0.0f, 1.0f);
    Ccino::Vec4 green(0.0f, 1.0f, 0.0f, 1.0f);
    Ccino::Vec4 blue(0.0f, 0.0f, 1.0f, 1.0f);

    // VS：按引用传参表示输出 (out)，按值捕获的 red/green/blue 自动打包进 Uniform
    auto vs = [=](Ccino::Vec4& color) {
        Ccino::Position = Ccino::Vec4(0.0f, -0.5f, 0.0f, 1.0f);
        color = red;
        if (Ccino::VertexIndex == 1) {
            Ccino::Position = Ccino::Vec4(0.5f, 0.5f, 0.0f, 1.0f);
            color = green;
        }
        if (Ccino::VertexIndex == 2) {
            Ccino::Position = Ccino::Vec4(-0.5f, 0.5f, 0.0f, 1.0f);
            color = blue;
        }
    };

    // FS：const 引用/传值表示输入 (in)，非 const 引用对应 RenderTarget 输出
    auto fs = [=](const Ccino::Vec4& color, Ccino::Vec4& outColor) {
        outColor = color;
    };

    auto renderTarget = rg.RTView(targetRID, passRID, Ccino::LoadOp::Clear, kClearColor);
    // 模板参数 "Triangle" 为可选的 Shader 变体名
    rg.AddVSAndFS<"Triangle">(vs, fs, Ccino::GraphicsSetting{.drawCounts = 3}, {renderTarget});
});

ctx.Run("OfflineTriangle");
target->Readback(pixels.data());
```

---

## 内置示例（Demos）

`Demo/` 目录下包含七个示例程序。如果想先看一个只用 Compute Pass 实现的光照算法，可以从[二维 Radiance Cascades 笔刷](Demo/RadianceCascades/README.md)开始：在画布上写下发光的字，再用笔画出墙或滤光层，观察同一光源在遮挡前后的变化。

### 1. `Demo/RayQueryDemo` —— 实时 DDGI 全局光照 + 渐进式 PBR Path Tracing 对照

基于 `VK_KHR_acceleration_structure` 与 `VK_KHR_ray_query` 构建的实时全局光照与路径追踪对照演示（`Demo/RayQueryDemo/`，含 `DDGI.h` / `DDGI.cpp`、`PathTracing.h`、`Material.h`、`LoadModel.h`）：通过集成 `tinygltf` 加载 `DamagedHelmet.glb`（含 BaseColor / Normal / MetallicRoughness / Emissive PBR 贴图）并与内置 Cornell Box（白/红/绿三组材质分区）统一组装场景、加速结构与动态光源。

1. **实时 DDGI（Dynamic Diffuse Global Illumination）管线**：
   - **`DDGIGBufferPass` (Compute)**：通过 RayQuery 生成场景 GBuffer（法线、反照率、直接光与深度），借助纹理视图数组（`std::array<Viewer, 16>`）按材质槽位采样多张 PBR 贴图。
   - **`AtlasCapturePass` (Compute)**：为三维探针网格（默认 `16×12×16`）发射旋转 Fibonacci 球面光线，采样上一帧八面体辐照度实现多反弹间接光。
   - **`DDGIBlendOctPass` & `DDGIBlendDepthOctPass` (Compute)**：将球面采样结果按时域滞后系数（Hysteresis）融合至 Ping-Pong 八面体辐照度图与 Chebyshev 深度矩图（$E[d], E[d^2]$）。
   - **`DDGIBlendIrradiancePass` & `RayQueryToneMapPass`**：结合法线/视线偏置、三线性插值与 Chebyshev 可见性权重防漏光合成直接光与间接漫反射，再经 ACES 色调映射输出至窗口。
   - **3D Probe 布局调试视图**：内置 `DDGIDebugDepthSeedPass` / `DDGIProbeDebugPass` / `DDGIProbeBoundsPass`，可实时渲染 3D 探针球体（支持 Irradiance / Depth Moments / Valid-Backface 状态着色）与体积边界线框，并支持场景深度遮挡或 X-Ray 透视。
2. **渐进式 PBR Path Tracing 对照（`RayQueryPathTracePass`）**：
   - 基于单源 C++ PBR 采样库实现 GGX 微表面与余弦半球重要性采样、多弹射俄罗斯轮盘赌与多帧累加，可在 ImGui 面板中一键在 DDGI 与 Path Tracing 之间实时切换对比效果。

**交互与面板操作：**
| 操作 | 功能 |
| :--- | :--- |
| **`W` / `A` / `S` / `D` + 鼠标右键拖动** | 自由相机移动与视角旋转（移动时自动重置 Path Tracing 累积） |
| **`P`（或启动参数 `--probes`）** | 快速开关 3D Probe 探针球体与体积边界线框 |
| **ImGui `DDGI / RayQuery Controls` 面板** | 切换 DDGI / Path Tracing 模式、切换渲染调试视图（Full / Indirect Only / Direct Only / Raw Irradiance）、调节探针参数（`Indirect Intensity` / `Hysteresis` / `Normal Bias` / `View Bias` / 探针着色模式与半径）及动态光源位置、强度与动画 |
| **`Esc`** | 退出程序 |

### 2. `Demo/MeshCardGen` —— GPU MeshCard 生成与可视化（参考 UE Lumen）

参考 Unreal Engine `MeshCardRepresentationUtilities` 实现的全 GPU MeshCard 生成器与 3D 实时可视化工具（`Demo/MeshCardGen/`，`MeshCard.h` / `MeshCard.cpp` / `main.cpp`）：

1. **`MeshCardGenSurfelsPass` (Compute + RayQuery)**：沿 `±X / ±Y / ±Z` 六个轴向体素网格发射多步硬件光线求交，并对命中点执行分层均匀半球可见性测试过滤物体内部体素，生成带覆盖率与可见性权重的 Surfel 集合。
2. **`MeshCardClusterPass` & `MeshCardTopKPass` (Compute)**：按 6 个方向并行迭代搜索最佳 NearPlane 聚类生成候选 OBB MeshCard，再按 `WeightedCoverage` 排序筛选 Top-K 卡片。
3. **实时 3D 可视化与性能剖析**：通过 `MeshCardSpherePass` / `MeshCardSurfelPass` / `MeshCardBoxPass` / `MeshCardWirePass` 叠加渲染原始网格、Surfel 方向/覆盖率/卡片归属方片及 OBB 卡片填充与线框，支持在 ImGui 面板实时调整体素分辨率、Top-K 数量、光线数、法线阈值并执行 10 次 Benchmark 计时。

**交互与面板操作：**
| 操作 | 功能 |
| :--- | :--- |
| **鼠标左键 / 右键拖动** | 旋转轨道相机视角 |
| **鼠标滚轮** | 缩放相机视距 |
| **ImGui `MeshCard GPU Gen` 面板** | 实时调节体素数 / Top-K / 光线与阈值参数、切换 Surfel 着色模式与方向过滤、点击高亮单个 Top-K 卡片或执行 `Benchmark x10` |
| **`Esc`** | 退出程序 |

### 3. `Demo/CubeScene` —— GPU 图染色 XPBD 软体模拟

基于 `Demo/CubeScene`（`main.cpp`、`XPBD.h`、`XPBD.cpp`）实现的纯 GPU 软体立方体下落与碰撞模拟，将一个 `8×8×8`（512 质点）立方体拆分为距离弹簧约束（结构边 + 面对角剪切边）与 8 顶点六面体体积约束：

1. **图染色并发求解（Graph Coloring）**：预处理阶段使用 64 位位掩码对 `BounceConstraint` 与 `VolumeConstraint` 自动贪心染色排序；同色批次内绝对无写冲突，无需浮点原子加即可在 Shader 内直接写回位置更新。
2. **完整 XPBD 流水线**：每帧通过 RenderGraph 自动串联 `PredictParticles`（外力/重力预测）→ 8 轮 `BounceConstraint` / `VolumeConstraint` 迭代（含柔度 $\alpha$、瑞利阻尼 $\beta$ 与每约束持久化 $\lambda$）→ `TerraConstraint`（地面碰撞）→ `UpdateVelocity`（速度反推与地面摩擦），最后由 `CubeScenePass` 通过 BDA 直接拉取物理质点位置与 `GroundPlanePass` 共同渲染（含深度缓冲与 ImGui 实时调参面板）。

**交互与面板操作：**
| 操作 | 功能 |
| :--- | :--- |
| **`W` / `A` / `S` / `D`** | 自由相机前后左右移动 |
| **鼠标右键（按住拖动）** | 自由视角旋转 |
| **ImGui `XPBD` 面板** | 实时调节柔度 `Alpha`、瑞利阻尼 `Beta`、重置高度 `Height`，点击 `Reset` 重新下落 |
| **`Esc`** | 退出程序 |

### 4. `Demo/ParticleGalaxy` —— 奇异吸引子粒子星系（封面图来源）

单文件（`Demo/ParticleGalaxy/main.cpp`）实现的实时交互粒子系统。**262,144（`1 << 18`）个粒子**在四种经典混沌奇异吸引子（**Aizawa**、**Lorenz**、**Thomas**、**Halvorsen**）之间平滑流动与变形。每帧由 RenderGraph 串联四个 Pass 完成：

1. **`ParticleSimulatePass` (Compute)**：通过 BDA 原地读写粒子 Buffer，计算吸引子速度场插值、鼠标黑洞引力漩涡、径向冲击波以及粒子寿命重生。
2. **`ParticleFadePass` (Graphics)**：在跨帧保留的 `RGBA16_Float` HDR 纹理上用 Alpha 混合叠加时间衰减层，留下与帧率无关的丝滑拖尾。
3. **`ParticleDrawPass` (Graphics)**：不使用顶点缓冲，Vertex Shader 直接拉取粒子 Buffer 数据并在裁剪空间展开为广告牌面片（Billboard），根据粒子速率与外力热量进行余弦调色板着色，以加法混合写入 HDR 缓冲。
4. **`ParticleCompositePass` (Graphics)**：对 HDR 纹理进行 24 采样点的黄金角螺旋大半径 Bloom 柔光，叠加暗角与曝光控制后经 ACES 色调映射输出至 `RGBA8_sRGB`，最后 Blit 到窗口交换链。

**交互操作：**
| 按键 / 鼠标 | 功能 |
| :--- | :--- |
| **鼠标左键（按住）** | 在光标所在世界平面生成黑洞漩涡，卷吸周围粒子 |
| **鼠标右键** | 在光标位置释放径向冲击波 |
| **鼠标滚轮** | 缩放相机视距 |
| **`1` ~ `4` / `Tab`** | 在 Aizawa / Lorenz / Thomas / Halvorsen 四种吸引子之间平滑切换 |
| **`Space`** | 在中心触发一次爆发冲击波 |
| **`↑` / `↓`** | 调节画面曝光度（Exposure） |
| **`R` / `Esc`** | 重置所有粒子 / 退出程序 |

### 5. `Demo/SwapchainTriangle` —— 交换链实时渲染
演示带窗口与交换链的帧循环（`RGBuilder::LoopRun`）。每帧重跑 Pass 录制闭包以刷新 Uniform 中的旋转角度 `angle`，将旋转三角形绘制到离屏 `RGBA8_sRGB` 纹理后自动 Blit 到交换链显示，支持窗口大小动态调整与交换链重建。

### 6. `Demo/OfflineTriangle` —— 无窗口离屏渲染
不创建窗口和交换链（`bUseSwapChain = false`），执行单次 RenderGraph 将彩色三角形绘制到 `Texture2D`，通过 `Readback` 读回像素后直接写出为 `triangle.bmp`，适合做无头测试（Headless CI）与管线验证。

### 7. `Demo/RadianceCascades` —— 二维级联光照笔刷

<p align="center">
  <a href="Docs/Images/RadianceCascades.png"><img src="Docs/Images/RadianceCascades.png" alt="灰色画布上用暖黄色发光笔刷写出的 Ccino，光照从笔迹向周围扩散" width="680" /></a>
  <br />
  <em>用光源笔刷写出的「Ccino」。笔迹周围的亮度来自级联探针采集的直射光，不是屏幕空间 Bloom。</em>
</p>

在 `640 × 480` 画布上，**左键**画暖色光源，**右键**画不透明黑墙，**中键**画 50% 遮挡的黑色滤光笔迹，**Esc** 退出。可以先画一道光，再在它旁边画一道墙：黑墙本身不发光，但穿过它的方向不再收到后方的光。这个示例追踪二维纹理，不构建 BLAS/TLAS，也不计算表面反弹。

每帧执行 **8 次 Compute 派发**：`UpdateSDF → RayMarchingPass（C5 → C0，共 6 次）→ BlendingPass`。

1. **更新画布**：`UpdateSDF` 将圆形笔刷并入 `R32_Float` 距离场；只有笔刷覆盖的像素才更新 `RGBA8_UNorm` 材质图。材质是否写入不取决于哪一笔距离更小，所以画在半透明大圆内部的不透明小圆仍能挡光。
2. **追踪并合并级联**：远层探针较稀，但每个探针采更多方向。射线在空白处用 SDF 跳步，接近笔迹后按网格逐像素检查。当前层先得到本段的辐亮度 `L` 和透射率 `T`，再读取远层已合并的结果：同一扇区的 **4 个方向取平均**，邻近 **4 个探针按位置做双线性插值**。近段只放行 `T` 比例的远处光；合并后的结果才写入当前 atlas。
3. **只合成一次**：`BlendingPass` 取 C0 的方向平均光照，加到原始场景 RGB 上并保留场景 alpha。合成结果写入独立纹理，不会因下一帧重复叠加而越来越亮。

[笔刷操作、纹理布局与合并公式](Demo/RadianceCascades/README.md) · [Pass 编排](Demo/RadianceCascades/RC.cpp) · [射线步进与探针插值](Demo/RadianceCascades/Tracing.h) · [GPU 回读测试](Tests/test_radiance_cascades.cpp)

---

## 目录结构与设计文档

```text
CcinoGPU/
├── Utils/           # 底层纯基础组件：数学类型与着色器内建声明 (CcinoType)、Flags、Hash 工具、侵入式智能指针 (RefCounted) 与线程池
├── RHI/             # Vulkan 底层封装：Context、Swapchain、BDA Buffer、AS 构建、Bindless DescriptorSlot、Debug 标签 (VK_EXT_debug_utils)、Timeline 同步
├── Core/            # 面向用户的核心资源封装：Buffer、Texture2D、BLAS/TLAS
├── RG/              # RenderGraph：Pass 注册（Compute / Graphics / Custom）、Shader 变体、Accessor/Viewer/ASViewer、内置全屏 Pass、依赖建图与自动 Barrier 生成
├── CodeGenerator/   # 基于 Clang LibTooling 的 C++ AST -> GLSL 460 源到源转译器、Shader 变体提取与 scalar 捕获布局反射
├── GLSLCompiler/    # 基于 glslang 的 GLSL -> SPIR-V 编译器
├── ShaderStruct/    # CodeGenerator 与运行时共享的 ShaderIR、UniformData（含自定义结构体与定长数组元数据）定义
├── Context/         # 顶层入口 Ccino::Context，统筹 RHI、ShaderIR 注册表与 RGBuilder 生命周期
├── Demo/            # 示例程序（RayQueryDemo / MeshCardGen / CubeScene / ParticleGalaxy / SwapchainTriangle / OfflineTriangle / RadianceCascades）与共享工具 (Camera / tinygltf)
├── Tests/           # GoogleTest 单元测试与集成测试套件
└── Docs/            # 核心模块架构文档
```

如果你想深入了解内部实现细节，可以阅读 `Docs/` 下的设计文档：
- [CodeGenerator 架构设计（Clang AST -> GLSL AST 转译器）](Docs/CodeGenerator/CodeGenerator.md)
- [DescriptorSlot Bindless 与 BDA 绑定层设计](Docs/RHI/DescriptorSlot.md)

---

## 环境准备与构建指南

### 1. 拉取子模块

项目通过 Clang LibTooling 在构建期解析 C++ 源码，`ThirdPart/llvm-project` 固定在官方 `llvmorg-23.1.4` 版本。克隆仓库后请按父仓库记录的提交初始化子模块（**不要**加 `--remote` 随意升级）：

```bash
git submodule update --init --recursive
```

### 2. Linux 构建（Nix Flake / CMake + Ninja）

仓库根目录提供了开箱即用的 `flake.nix`，已配好 Clang、CMake、Ninja、Vulkan Loader / Validation Layers 以及 Wayland 相关依赖：

```bash
# 进入 Nix 开发环境（若使用 direnv 会自动加载）
nix develop

# 配置与编译
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release --parallel

# 运行实时 DDGI + Path Tracing 对照 Demo（可选 --probes 启动时直接显示探针布局）
./build/release/Demo/RayQueryDemo/RayQueryDemo

# 运行 GPU MeshCard 生成与可视化 Demo
./build/release/Demo/MeshCardGen/MeshCardGen

# 运行 CubeScene XPBD 软体模拟 Demo
./build/release/Demo/CubeScene/CubeScene

# 运行 ParticleGalaxy 粒子星系 Demo
./build/release/Demo/ParticleGalaxy/ParticleGalaxy

# 运行二维 Radiance Cascades 光照笔刷
./build/release/Demo/RadianceCascades/RadianceCascades

# 运行测试套件
ctest --test-dir build/release --output-on-failure
```

### 3. Windows 构建（llvm-mingw + Ninja + Vulkan SDK）

在 Windows 下需要准备 **CMake 3.24+**、**Ninja**、**Python 3**、**Vulkan SDK**，以及与子模块版本匹配的 **llvm-mingw 23.1.4**（确保内嵌 LibTooling 与编译器的标准库头文件一致）。请根据本机安装路径调整以下命令：

```powershell
$env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.0'

cmake -S . -B build/release -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=C:/Tools/llvm-mingw/bin/cc.exe `
  -DCMAKE_CXX_COMPILER=C:/Tools/llvm-mingw/bin/c++.exe `
  -DCMAKE_MAKE_PROGRAM=C:/Tools/ninja/ninja.exe `
  -DLLVM_PARALLEL_COMPILE_JOBS=4 `
  -DLLVM_PARALLEL_LINK_JOBS=1 `
  -DLLVM_PARALLEL_TABLEGEN_JOBS=2

cmake --build build/release --parallel 4
ctest --test-dir build/release --output-on-failure
```

编译并运行单个示例：

```powershell
# 运行实时 DDGI + Path Tracing 对照 Demo（支持传入 --probes 与最大帧数）
cmake --build build/release --target RayQueryDemo
./build/release/Demo/RayQueryDemo/RayQueryDemo.exe

# 运行 GPU MeshCard 生成与可视化 Demo（支持传入最大帧数）
cmake --build build/release --target MeshCardGen
./build/release/Demo/MeshCardGen/MeshCardGen.exe

# 运行 XPBD 软体模拟 Demo
cmake --build build/release --target CubeScene
./build/release/Demo/CubeScene/CubeScene.exe

# 运行奇异吸引子粒子 Demo
cmake --build build/release --target ParticleGalaxy
./build/release/Demo/ParticleGalaxy/ParticleGalaxy.exe

# 运行二维 Radiance Cascades 光照笔刷
cmake --build build/release --target RadianceCascades
./build/release/Demo/RadianceCascades/RadianceCascades.exe

# 运行旋转三角形 Demo（可传入渲染帧数，不传则持续运行至按 Esc）
cmake --build build/release --target SwapchainTriangle
./build/release/Demo/SwapchainTriangle/SwapchainTriangle.exe

# 运行离屏三角形 Demo（输出 triangle.bmp）
cmake --build build/release --target OfflineTriangle
./build/release/Demo/OfflineTriangle/OfflineTriangle.exe triangle.bmp
```

> **提示**：由于着色器由构建目标 `GenerateShaderIR` 扫描源码自动生成，所有 Demo 和测试目标均已声明对该目标的依赖，直接 `--target <DemoName>` 构建即可自动触发 Shader 转译。若升级了工具链或 LLVM 版本，建议使用 `cmake --fresh` 重新配置构建目录。

---

## 当前的问题
1. 当前仅支持单个 `RGBuilder` 运行，尚不支持多个 `RGBuilder` 并发执行（已在 `Context::Run` 中增加运行状态约束以防止资源与命令录制踩踏）。

---

## 当前进展与后续计划（Roadmap）

CcinoGPU 目前正处于活跃迭代阶段，核心的计算、图形与硬件光线查询管线闭环已经跑通：

- [x] **C++ -> GLSL 四层转译器**：支持 Compute / Vertex / Fragment Lambda、Shader 变体、自由函数、自定义结构体（含 `scalar` Uniform 结构体直接上传与定长数组/纹理视图数组）、成员函数及依赖拓扑排序
- [x] **Bindless & BDA 绑定管线**：Buffer 设备地址直访、全局纹理/采样器描述符池、飞行帧延迟回收机制
- [x] **RenderGraph 核心调度**：Buffer 与 2D Texture 读写版本追踪、自动 `VkBufferMemoryBarrier2` / `VkImageMemoryBarrier2` 注入、`Custom Pass`、多资源批量注册与 `VK_EXT_debug_utils` 调试标签
- [x] **图形管线与窗口呈现**：基于 `VK_EXT_shader_object` + Dynamic Rendering、深度缓冲（`DepthAttachment`）、内置全屏工具（`FullScreenPass`）与 ImGui 集成的图形 Pass，支持 SDL3 窗口管理与交换链自适应重建
- [x] **硬件光线查询与全局光照应用**：支持 `BLAS` / `TLAS` 构建、`ASViewer` 只读接入与 `GL_EXT_ray_query` 自动转译，已落地实时 DDGI、渐进式 PBR Path Tracing 与 GPU MeshCard 生成三大光追示例
- [x] **二维 Radiance Cascades**：SDF 笔刷、半透明遮挡、六层辐亮度级联与单次场景合成，配有 GPU 回读回归测试
- [x] **瞬态资源池（Transient Pool）**：实现 RenderGraph 内部瞬态纹理与缓冲区的生命周期复用
- [ ] **图形管线能力扩展**：顶点/索引缓冲绑定、实例化（Instancing）与 Indirect Draw 支持
- [ ] **更细粒度的同步与并行录制**：完善跨队列资源级 Timeline 回写，支持多线程 Command Buffer 并行录制与多 `RGBuilder` 并发执行
- [ ] **纹理特性补全**：支持 `TextureCube`、多 Mipmap / Array Layer 拷贝与视图格式重解释（Format Reinterpretation）

---

## License

本项目基于 [LICENSE](LICENSE) 开源。
