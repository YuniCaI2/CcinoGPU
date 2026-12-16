# 杭州电子科技大学毕业设计（论文）开题报告

- **题　　目**：面向 Vulkan 的 C++ 单源计算与渲染统一编程框架设计与实现
- **学　　院**：数媒文法学院
- **专　　业**：数字媒体技术
- **姓　　名**：邵锐
- **班　　级**：23330111
- **学　　号**：23081036
- **指导教师**：曹伟娟

---

## 一、综述本课题国内外研究动态，说明选题的依据和意义

### 1.1 国内外研究动态

随着实时光线追踪、基于物理的渲染（PBR）、动态全局光照以及大规模物理仿真等数字媒体与图形计算负载的复杂度持续攀升，现代 GPU 硬件已全面演化为集通用并行计算与可编程光栅化、硬件光追于一体的异构算力平台。Vulkan 作为 Khronos Group 推出的新一代低开销、显式控制跨平台图形与计算 API，通过显式内存管理、管线屏障同步（Synchronization2）、缓冲设备地址（Buffer Device Address, BDA）、无绑定描述符索引（Bindless Descriptor Indexing）、动态渲染（VK_KHR_dynamic_rendering）、着色器对象（VK_EXT_shader_object）以及硬件光线查询（VK_KHR_ray_query）等现代特性，为开发者释放 GPU 极限性能提供了底层保障<sup>[1]</sup>。然而，Vulkan 极其繁琐的工程样板与“宿主语言—着色语言分离”的双语言开发范式，正在成为制约图形与异构计算研发效率的核心瓶颈。

在传统 Vulkan 渲染与计算引擎开发中，开发者通常使用 C++ 编写主机侧（Host）资源管理、命令缓冲录制与渲染管线调度代码，同时使用 GLSL 或 HLSL 编写设备侧（Device）计算着色器与顶点/片元着色器，并借助官方参考前端 glslang 将着色器源码编译为 SPIR-V 中间表示<sup>[2]</sup>。这种双语言分离范式带来了三大结构性痛点：其一，主机侧与设备侧之间无法直接共享结构体定义、数学工具库与着色算法，开发者必须在 C++ 与 GLSL 两端重复维护数据结构并手动对齐 std140/std430 内存布局，极易因对齐偏差引入难以定位的运行时错误；其二，每一次 Pass 调度均需手工编写冗长的 VkDescriptorSetLayout、VkDescriptorPool、VkPipelineLayout 配置与 VkDescriptorSet 描述符更新代码，以及 VkImageMemoryBarrier2/VkBufferMemoryBarrier2 同步屏障，代码冗余度极高；其三，当计算与渲染逻辑需要在同一场景中深度耦合（例如 GPU 粒子模拟、软体物理仿真、动态漫反射全局光照 DDGI 或实时路径追踪）时，跨语言的算法调试与 CPU/GPU 一致性验证成本居高不下。

围绕“消除宿主与设备语言割裂、提升 GPU 编程抽象层次与可维护性”，国内外学术界与工业界主要沿着三条技术路线展开了深入探索。

第一条路线是通用异构单源计算模型（CUDA、SYCL 与 OpenMP-on-Vulkan）。NVIDIA 提出的 CUDA 通过在 C++ 中引入执行空间限定符与线程层次抽象，开创了主机代码与设备内核共存于同一 C++ 源码文件的单源异构编程先河，在科学计算与人工智能领域取得了巨大成功<sup>[3]</sup>；但其底层强绑定 NVIDIA 私有硬件与驱动生态，且原生并不直接产出 Vulkan 图形光栅化管线。为打破厂商锁定，Khronos Group 推出了基于纯标准现代 C++ 的跨平台异构编程标准 SYCL，利用 C++ 模板与 Lambda 表达式实现单源并行内核表达，并可经由 SPIR-V 后端映射至多厂商加速器<sup>[4]</sup>。国内学者亦在高性能数值模拟中验证了 SYCL 单源异构架构的跨平台潜力，例如丁越等基于 SYCL 实现了多相流格子玻尔兹曼方法（LBM）的跨平台异构并行计算，证明了单源 C++ 在保持跨架构可移植性的同时可获得接近原生底层的计算吞吐<sup>[5]</sup>。此外，Kasmeridis 与 Dimakopoulos 在 2026 年提出将 OpenMP 制导语句编译至 Vulkan GPU 计算管线的高层编程方案，进一步降低了通用计算任务迁移至 Vulkan 生态的门槛<sup>[6]</sup>。然而，上述通用计算框架均以 Compute 负载为核心目标，缺乏对顶点/片元光栅化管线、动态渲染附件、硬件光线查询与渲染图（RenderGraph）资源状态自动转换的一体化支持，难以直接胜任现代实时图形渲染引擎的统一开发需求。

第二条路线是现代模块化着色语言与嵌入式领域特定语言（Slang、SLANG.D 与 LuisaCompute）。为弥补 GLSL/HLSL 在模块化复用、泛型抽象与可微编程上的先天缺陷，He 等设计了 Slang 着色语言，通过接口（Interface）、泛型与关联类型在保持低开销特化的同时大幅提升了大型实时渲染系统的可扩展性<sup>[7]</sup>；Bangaru 等进一步提出 SLANG.D，将自动微分与模块化着色能力深度结合，在高性能可微渲染与逆向图形学中展现出显著优势<sup>[8]</sup>。针对 C++ 嵌入式着色语言路线，清华大学研究团队提出 LuisaRender 及其底层统一计算框架 LuisaCompute，通过在 C++ 中嵌入领域特定语言（EDSL）并在运行期追踪 AST 生成统一中间表示，将同一套 C++ 代码无缝编译至 CUDA、DirectX 12、Metal 与 Vulkan 后端<sup>[9]</sup>；Zhu 等在 2025 年针对嵌入式着色语言中的异构控制流与多态分发问题，提出拓扑感知多态（Topology-Aware Polymorphism）机制，有效降低了嵌入式着色代码在 GPU 上的分支发散开销<sup>[10]</sup>。尽管 EDSL 方案能够以纯 C++ 语法书写内核，但其往往要求开发者使用框架自定义控制流宏与代理类型，与标准 C++ 语法语义仍存在一定隔阂，且多数框架仍偏重离线/路径追踪计算内核，对 Vulkan 原生现代光栅化与计算协同管线的轻量化统一集成关注较少。

第三条路线是基于 Clang/LLVM 编译工具链的原生 C++ 至 Vulkan 着色器编译框架（Vcc 与 Shady）。Devillers 等人在 Vulkanised 2024、High-Performance Graphics 2025 及 Shading Languages Symposium 2026 上先后发表了 Vcc（Vulkan Clang Compiler）与 Shady 编译框架<sup>[11-13]</sup>。该路线摒弃独立着色语言与 EDSL 宏封装，直接利用 Clang 前端解析标准 C++ 源码，经由统一中间表示与控制流结构化（CFG Structurization）算法将任意包含函数调用、物理指针算术、模板实例化与非结构化控制流（goto/switch）的 C++ 代码编译为合法的 Vulkan SPIR-V 着色器，并同时支持 Compute 与 Vertex/Fragment 管线阶段<sup>[12-13]</sup>。与此同时，学术界亦持续关注着色器架构演化与编译器可靠性问题：Park 等人在 2025 年提出灵活的 Uber Fetch Shader 架构以降低图形管线状态切换带来的帧率抖动<sup>[14]</sup>；Xiao 等人在 ICSE 2023 提出蜕变着色器融合（Metamorphic Shader Fusion）技术，用于系统性检测图形着色器编译器在复杂表达式与控制流降级中的潜在语义缺陷<sup>[15]</sup>。不过，Vcc/Shady 类通用编译器仍聚焦于底层语言编译本身，上层仍需开发者自行构建 Vulkan 描述符绑定、资源生命周期管理与管线屏障调度体系，尚未将“单源 C++ 编译”与“现代 Bindless/BDA 反射及声明式 RenderGraph”整合为端到端零样板的统一编程框架。

### 1.2 选题的依据和意义

综上所述，当前 Vulkan 异构计算与实时渲染领域存在明显的“双层鸿沟”：一方面，通用单源计算框架（CUDA/SYCL/OpenMP）难以原生覆盖图形光栅化与实时渲染管线；另一方面，传统图形着色语言及现有纯编译型前端尚未将单源 C++ 代码生成与零样板 Bindless/BDA 绑定反射、声明式 RenderGraph 自动同步及管线缓存持久化打通。

基于上述背景，本课题拟设计并实现面向 Vulkan 1.4 的 C++23 单源计算与渲染统一编程框架（原型命名为 CcinoGPU）。本选题具有重要的理论价值与工程意义：

1. **学术与技术探索意义**。本课题深入研究基于 Clang LibTooling 的 C++23 抽象语法树（AST）向 Vulkan GLSL 460/SPIR-V 1.6 的四层源到源语义降级方法、符号展平与 Kahn 拓扑排序依赖解析机制、Lambda 闭包捕获字段的编译期 scalar 布局反射，以及面向非结构化控制流（switch/goto）与物理设备地址指针算术的合法化转换策略，探索单源 C++ 在计算与渲染双管线统一表达上的技术边界。

2. **工程应用与生产力意义**。通过在 RenderGraph Pass 中直接以标准 C++ Lambda 编写 Compute、Vertex 与 Fragment 着色器，彻底消除主机与设备之间的结构体重复声明与手动内存对齐错误；结合全 BDA Buffer 直访、全局 Bindless 纹理数组、VK_EXT_shader_object 无管线组合爆炸架构与自动 Synchronization2 屏障推导，大幅削减 Vulkan 样板代码量，并支持同一份 C++ 算法模板在 CPU 与 GPU 上直接交叉验证。

3. **数字媒体技术专业实践意义**。将框架直接落地于通用 GPU 计算算子（MatMul、Stencil、Reduction、Prefix Sum）以及复杂数字媒体渲染管线（硬件 RayQuery 路径追踪、3D 光栅化渲染、实时全局光照等），通过与原生 Vulkan/GLSL 实现的系统化定量对比，验证单源统一框架在性能无损甚至优化前提下的工程可行性。

---

## 二、研究的基本内容，拟解决的主要问题：

### 2.1 研究的基本内容

紧扣毕业设计任务书的技术指标要求，本课题将围绕“编译器前端转译—零样板绑定反射—声明式 RenderGraph 调度—现代 Vulkan 1.4 RHI 底座—多维度对比评测”五个层次展开系统设计与实现，具体研究内容如下：

（1）**面向单源 C++23 的设备代码转译与功能完备性实现**。构建基于 Clang LibTooling 的四层源到源转译器（CodeGenerator），从 C++23 源码中自动提取 RenderGraph Pass 内的 Compute（AddCS）与 Graphics（AddVSAndFS）Lambda 及其递归依赖图，经由 GLSLAST 中间表示降级为 Vulkan GLSL 460，并由内嵌 glslang 前端编译为 SPIR-V 1.6 二进制模块<sup>[2]</sup>。具体包括：第一，函数与模板机制，支持设备端普通自由函数、结构体成员函数、运算符重载、非平凡构造函数的临时变量拆解以及函数模板与类模板特化实例化，利用 SignatureFlattener 完成命名空间、类作用域、重载签名与模板实参的唯一化展平，借助 DeclGraph 与 Kahn 算法保证结构体与函数声明的严格拓扑序输出，并补充支持非类型模板参数值表达式（SubstNonTypeTemplateParmExpr）与 GLSL 保留字标识符自动转义；第二，物理指针与有限指针算术，基于 Vulkan 1.2 核心特性 bufferDeviceAddress 与 GL_EXT_buffer_reference2，通过强类型 Accessor<T, Flags> 抽象实现 64 位 GPU 物理设备地址访问与有界跨步/间接指针算术，并自动推导满足 sizeof(T) 步长约束的 buffer_reference_align；第三，结构化与非结构化控制流，在已支持的 if/for/while/break/continue/return 基础上，扩展 GLSLAST 与语句降级器以原生降级 switch/case/default 语句，并研究针对 goto/标签语句的状态机控制流结构化转换机制，满足任务书底线功能完备性要求；第四，计算与图形管线统一协同，确保同一套 C++ 代码基与同一 Vulkan 实例（Ccino::Context）中同时产出 Compute Pipeline 与 Vertex/Fragment Shader Object，并通过 RenderGraph 自动插入跨阶段 VkBufferMemoryBarrier2/VkImageMemoryBarrier2 协同运行。

（2）**零样板自动反射绑定与声明式 RenderGraph 调度框架**。在底层绑定方面，所有 Buffer 与光追顶层加速结构（TLAS）均通过 64 位设备地址直接访问，不占用描述符槽位；全局维护单个 UPDATE_AFTER_BIND 描述符集收纳采样器与 2D 纹理（SRV/UAV）数组，以 32 位动态索引寻址；每次 Dispatch/Draw 仅通过 8 字节 Push Constant 推送当前飞行帧 Uniform Buffer 的 BDA 指针。在编译期反射方面，通过 Clang ASTRecordLayout 提取 Lambda 闭包中各捕获字段的字节偏移与 GL_EXT_scalar_block_layout 紧凑对齐布局，运行时直接按反射偏移表将 Accessor/Viewer/ASViewer、标量、向量、矩阵、自定义结构体及定长数组自动打包上传至 GPU，彻底消除手写 VkDescriptorSetLayout 与布局同步代码。在调度与图形渲染方面，通过声明式 RenderGraph（RGBuilder）自动完成资源版本追踪、Pass 拓扑排序、Synchronization2 内存/布局屏障注入及瞬态资源池生命周期复用；图形阶段采用 VK_KHR_dynamic_rendering 与 VK_EXT_shader_object，消除传统 VkRenderPass/VkFramebuffer 及管线状态组合爆炸问题。

（3）**通用 GPU 计算基准测试与设备时间优化**。以原生 Vulkan 1.4 与手写 GLSL 460 Compute 管线为基线，面向四类典型并行计算模式开展算法设计与性能对比优化：针对矩阵乘法（MatMul, SGEMM），在 1024×1024 与 2048×2048 FP32 规模下，基于 CCINO_SHARED 共享内存分块与 32×32 线程粗化寄存器微块（每线程计算 2×2 子块）提升算术强度，优化设备执行时间；针对二维模板计算（Stencil），面向 4096×4096 规模的 9×9（81 点）高斯平滑模板，采用 16×16 线程块配合两侧各 4 像素 Halo 的 24×24 共享内存分块，并引入行步长填充（24×25 步长）消除 32-Bank 访存冲突；针对并行归约（Reduction）与前缀和（Prefix Sum / Scan），分别针对 6,711 万元素（256 MB）并行求和与 1,678 万元素（64 MB）多级前缀和，结合网格跨步循环与 Vulkan 1.1 Subgroup 硬件原语（SubgroupAdd、SubgroupInclusiveAdd、SubgroupExclusiveAdd、SubgroupElect）及原子加减少多轮 Dispatch 与同步屏障开销。

（4）**实时渲染性能对比与像素级一致性验证**。针对硬件光线查询路径追踪（Path Tracing），基于 VK_KHR_acceleration_structure 与 VK_KHR_ray_query 构建包含 Cornell Box 与多面体几何的统一场景，在 CcinoGPU 与原生 Vulkan/GLSL 中分别实现基线路径追踪（均匀半球采样、无俄罗斯轮盘赌）与优化路径追踪（余弦加权重要性采样 + 俄罗斯轮盘赌早期终止），对比帧时间与渲染质量（PSNR/MAE）。针对 3D 光照光栅化像素一致性，在同一 3D 场景与相机投影参数下，对比 CcinoGPU AddVSAndFS（VK_EXT_shader_object + BDA 顶点拉取 + 深度缓冲）与原生 Vulkan VkPipeline（手写顶点与片元着色器）渲染结果的逐像素误差（最大绝对通道差 maxAbsDiff、平均绝对误差 MAE、峰值信噪比 PSNR 及容差内一致像素比例）。

（5）**编译/运行时开销优化与单源生产力定量评估**。剖析 C++ AST 解析、GLSL 降级与 SPIR-V 编译三阶段耗时，验证基于文件修改时间戳与头文件依赖图的增量编译表（GlobalShaderTableManager）以及预编译头（PCH）加速策略；集成 VkPipelineCache 磁盘持久化机制，对比无缓存、冷启动构建与热启动从磁盘恢复管线的重建耗时；定量统计 6 类核心计算与渲染任务在“CcinoGPU 单源 C++”与“原生 Vulkan Host + GLSL 分离”模式下的设备端有效代码行数（SLOC）及端到端总代码行数，并通过共享 C++ 头文件验证 CPU 与 GPU 执行同一函数及模板的结果一致性。

### 2.2 拟解决的主要问题

1. **C++23 复杂语言特性向 Vulkan GLSL/SPIR-V 的无损语义降级问题**。GLSL 缺乏命名空间、类成员方法、模板特化、复合表达式前置构造以及 goto 非结构化跳转，且存在与 C++ 冲突的保留关键字。如何设计完备的符号展平、表达式前置/下沉排布规则（LoweringStmt）、switch 原生降级及 goto 结构化状态机变换，是实现功能完备性的首要技术难点。

2. **CPU/GPU 跨端零样板反射与严格内存对齐一致性问题**。C++ 编译器对 Lambda 闭包与自定义结构体的默认排布规则与 GPU 侧 scalar 块布局、BDA buffer_reference_align 步长以及 bool（C++ 1 字节 vs GLSL 4 字节）存在差异。如何保证编译期自动反射偏移、运行时打包上传与 GPU 物理指针步长零偏差，是框架稳定性的核心关键。

3. **计算与渲染混合管线的自动化同步与低运行时开销问题**。在单一 RenderGraph 中混排 Compute、RayQuery 与 Dynamic Rendering Graphics Pass 时，既需自动推导出精确的 VkBufferMemoryBarrier2/VkImageMemoryBarrier2 与图像布局转换防止读写冒险，又需通过解耦 Release 验证层与优化静态图缓存压低 CPU 侧提交延迟，避免亚毫秒级内核受主机录制开销拖累。

4. **单源前端编译延迟与驱动管线冷启动瓶颈问题**。Clang LibTooling 全量解析包含 Vulkan/GLM/C++23 标准头文件的翻译单元耗时显著高于直接编译精简 GLSL 文件，同时驱动层首次从 SPIR-V 编译至硬件 ISA 管线会造成冷启动卡顿。需要通过依赖级增量缓存、PCH 预处理加速与 VkPipelineCache 磁盘持久化协同缓解编译与启动开销。

---

## 三、研究步骤、方法及措施：

### 3.1 系统总体架构与技术路线

本课题采用分层解耦的现代图形引擎架构，自底向上划分为四个层次、八大核心模块，协同实现单源 C++23 计算与渲染统一编程闭环。

1. **基础类型与工具层（Utils / ShaderStruct）**：封装与 GLM 兼容的向量/矩阵类型（Vec2–Vec4、Mat3–Mat4）、着色器内建变量与原语占位声明（ComputeGlobalID、SubgroupAdd、RayQueryEXT、CCINO_SHARED）、侵入式引用计数指针与线程池，以及编译期和运行期共享的 ShaderIR 序列化结构。

2. **源到源转译与 SPIR-V 编译层（CodeGenerator / GLSLCompiler）**：采用“Clang LibTooling AST 匹配 → SignatureFlattener 符号展平 → ASTGenerator 语义降级与 DeclGraph Kahn 拓扑排序 → GLSLAST 目标代码发射 → glslang SPIR-V 1.6 编译”四层流水线，并配合 GlobalShaderTableManager 实现翻译单元与头文件依赖级增量跳过。

3. **现代 Vulkan 1.4 硬件抽象层（RHI / Core）**：封装 VkDevice、VMA 显存分配、Timeline Semaphore 同步、全 Bindless/BDA DescriptorSlot、Compute Pipeline、VK_EXT_shader_object 图形着色器对象以及 BLAS/TLAS 光追加速结构。

4. **声明式 RenderGraph 与顶层上下文层（RG / Context）**：通过 RGBuilder 统一编排计算、图形与自定义 Pass，执行资源版本依赖建图、自动 Synchronization2 屏障生成与瞬态资源池管理；通过 Ccino::Context 统一承载单 Vulkan 实例下的管线运行与预编译 ShaderIR 注册。

### 3.2 关键技术方法与改进措施

1. **非结构化控制流与模板表达式补全方法**。在现有语句降级模块（ASTGenerator_Stmt）基础上，扩展 GLSL::SwitchStmt/CaseStmt/DefaultStmt 节点直接映射至 GLSL 460 原生 switch 语句；针对含 GotoStmt/LabelStmt 的函数体，构建局部基本块控制流图（CFG），采用状态变量驱动的 while(true) { switch(_state) { ... } } 状态机结构化变换将其合法降级为 SPIR-V 结构化控制流；在表达式降级模块（ASTGenerator_Expr）中新增 SubstNonTypeTemplateParmExpr 常量求值降级、std::array 嵌套初始化列表解包与 GLSL 保留字词表自动转义，消除语法与保留字碰撞隐患。

2. **管线缓存持久化与前端编译提速措施**。在 RHI 核心层引入统一 VkPipelineCache 生命周期管理，初始化时校验 pipelineCacheUUID、VendorID 与 DeviceID 头部并从磁盘加载缓存文件，所有 vkCreateComputePipelines 调用均绑定该缓存，退出前调用 vkGetPipelineCacheData 落盘持久化；前端编译方面，在已实现的 GlobalShaderTableManager 增量缓存基础上，结合 Clang 预编译头（PCH）缓存公共引擎与第三方头文件以压缩冷编译解析时间。

3. **精准性能剖析与运行时减负措施**。在 RHI 配置中解耦验证层开关与调试编译宏（Release 构建默认关闭验证层，Debug 构建默认开启），消除发布运行期不必要的驱动校验开销；后续进一步在 RGBuilder 中引入静态图脏标记缓存与 RHI 层 VK_QUERY_TYPE_TIMESTAMP 硬件时间戳查询，实现纯 GPU 执行时间与 CPU 录制耗时的分离剖析。

### 3.3 前期原型基准摸底实验与对比分析

为验证本课题技术路线的工程可行性并精准定位后续主体开发阶段的优化重点，在开题调研阶段已完成核心计算与基础渲染路径的最小可行原型（MVP）搭建，并于独立基准测试套件中开展“CcinoGPU 单源 C++23 vs 原生 Vulkan 1.4 / GLSL 460”五维指标（功能完备性、计算性能、渲染性能与像素一致性、编译与管线缓存开销、代码生产力）的前期摸底对照测试。需要说明的是，本阶段实验旨在验证单源转译与 Bindless/BDA 架构的基础可行性；任务书要求的完整非结构化控制流（switch/goto）降级、非类型模板参数与保留字完备支持、PCH 加速、RenderGraph 静态图缓存与时间戳剖析以及复杂综合渲染场景扩展等主体工作，将在后续“课题设计、开发实施”（2027.1–2027.3）阶段系统推进。

实验运行于真实桌面异构平台：CPU 为 AMD Ryzen 7 9700X 8-Core；GPU 为 NVIDIA GeForce RTX 5070 Ti 16 GB（Vulkan 1.4.357 / Driver 620.85.02）；操作系统为 Linux / NixOS，采用宿主编译器 Clang 21.1.8 与内嵌子模块 LLVM 23.1.4 LibTooling，Release 构建并关闭 Vulkan 验证层。每项内核均执行预热 5 轮、正式采样 10–25 轮取中位数，通过 CPU 侧同步等待 vkQueueWaitIdle 统计端到端设备执行时间；针对 VkPipelineCache 的冷热启动对比实验关闭了驱动全局磁盘缓存，并使用独立 VkDevice 排除进程内缓存干扰。摸底实测结果汇总如表 1 至表 3 所示。

#### 表 1  功能完备性与 CPU/GPU 单源一致性前期摸底验证结果

| 验证项目 | 测试规模与覆盖特性 | 实测结果 | 后续开发计划 |
| :--- | :--- | :--- | :--- |
| 设备端函数调用与模板实例化 | 自由函数、成员函数、函数模板与类模板样例 | PASS（自动展平并拓扑排序编译通过） | 补充 NTTP 值表达式降级与 GLSL 保留字转义 |
| 物理指针与有限指针算术 | 基于 BDA Accessor 的跨步/间接索引算术（4,096 元素） | PASS（最大绝对误差 0.000000） | 封装轻量级有界指针算术视图（DevicePtr） |
| 控制流降级探针 | 结构化状态机（while/if/break/continue）+ switch/goto 探针 | 结构化 PASS；switch/goto 暂未支持 | 2027.1–2027.3 实施 SwitchStmt 与 GotoStmt 降级 |
| Compute + Graphics 同实例协同 | 单 Ccino::Context 下 Compute 产出 BDA 顶点 → 自动屏障 → VS/FS 光栅化 | PASS（26,524 有效着色像素，零错误） | 扩展顶点/索引缓冲与 Indirect Draw 支持 |
| CPU/GPU 共享代码一致性 | 4,096 组样本在 Ryzen 7 9700X 与 RTX 5070 Ti 执行同一 C++ 函数与模板 | PASS（浮点误差 0.000000，哈希失配 0/4096） | 持续纳入自动化回归测试套件 |

#### 表 2  计算性能前期摸底对比（CcinoGPU 单源 C++ vs 原生 Vulkan/GLSL Compute，无验证层 Release）

| 计算任务与数据规模 | 原生 GLSL 基线（中位数） | 原生 GLSL 同算法优化（中位数） | CcinoGPU 单源 C++（中位数） | 相对基线加速比 | 数值正确性 |
| :--- | :--- | :--- | :--- | :---: | :---: |
| MatMul 1024×1024 FP32 | 0.757 ms (2,839 GFLOPS) | 0.565 ms (3,800 GFLOPS, 16×16) | 0.354 ms (6,059 GFLOPS, 32×32 2×2) | 2.14× | maxErr = 0.000 |
| MatMul 2048×2048 FP32 | 5.719 ms (3,004 GFLOPS) | 4.312 ms (3,985 GFLOPS, 16×16) | 2.510 ms (6,845 GFLOPS, 32×32 2×2) | 2.28× | maxErr = 0.000 |
| Stencil 9×9（81 点）4096×4096 | 0.656 ms (204.6 GB/s) | 0.570 ms (235.6 GB/s, 24×25 Halo) | 0.606 ms (221.5 GB/s, 24×25 Halo) | 1.08× | maxErr = 0.000 |
| Reduction 6,711 万 uint32 (256 MB) | 0.718 ms (374.0 GB/s, Tree) | 0.350 ms (766.9 GB/s, Subgroup) | 0.356 ms (754.4 GB/s, Subgroup) | 2.02× | 精确一致 (PASS) |
| Prefix Sum 1,678 万 uint32 (64 MB) | 0.406 ms (Hillis-Steele) | 0.378 ms (Subgroup Scan) | 0.392 ms (Subgroup Scan) | 1.04× | 失配 0 / 16.7M |

*注：关闭 Release 验证层后，四类计算内核的 CcinoGPU 实测时间均优于原生 GLSL 基线，其中 Reduction 距同算法原生 GLSL 仅差 0.006 ms（1.7%），Prefix Sum 由原先开启验证层时的 0.436 ms 降至 0.392 ms（反超 GLSL 基线 0.406 ms），光栅化由 0.092 ms 降至 0.049 ms（提速 46.7%），初步验证了单源抽象的低运行时开销与关闭 Release 验证层的工程收益。*

#### 表 3  渲染性能、像素级一致性、编译/管线缓存及代码生产力前期摸底结果

| 评测维度 | 指标项 | 原生 Vulkan/GLSL 对照 | CcinoGPU 单源方案 | 对比结论 |
| :---: | :--- | :--- | :--- | :--- |
| 路径追踪性能 | Cornell Box 512×512, 32 SPP, 5 Bounces | 基线 2.447 ms (408.6 FPS) / 优化 1.594 ms (627.2 FPS) | 1.666 ms (600.4 FPS) | 较基线加速 1.47×；与同算法 GLSL 差距仅 4.5%，PSNR = 108.34 dB，100.0% 像素误差 ≤ 1/255 |
| 光栅化一致性 | 3D 光照 Cornell Box 512×512 RGBA8+D32F | 0.030 ms (VkPipeline) | 0.049 ms (ShaderObject) | 100.000% 逐像素比特精确一致（maxAbsDiff = 0/255，MAE = 0.000） |
| 前端编译开销 | 13 基准 Pass 冷编译 / 全仓库 53 Pass 增量热检 | 13 个 GLSL→SPV：6.62 ms | 基准 13 Pass 冷编译：2,252.4 ms；全仓库 53 Pass 冷编译 7,432.6 ms → 增量热检 36.94 ms | 增量缓存提速 201.2×（耗时下降 99.5%）；单 Pass GLSL→SPV 稳定在 0.36–1.28 ms |
| 管线缓存重建 | 11 个 CcinoGPU Compute SPV（缓存 147.5 KB） | 无缓存冷建：107.16 ms / 冷缓存建库：112.16 ms | 磁盘热启动重建：0.399 ms | 热启动管线重建加速 281.2×（耗时下降 99.6%） |
| 代码生产力 | 6 类核心任务设备端 SLOC / 端到端总 SLOC | 设备端 358 行 / 端到端 1,034 行 | 设备端 251 行 / 端到端 558 行 | 设备端代码减少 29.9%（路径追踪降 41.5%、光栅化降 50.8%）；端到端总代码减少 46.0%，消除全部跨端重复声明 |

### 3.4 风险分析与应对措施

1. **复杂 C++ 语法导致 AST 降级失败的风险**。采用“渐进式白名单 + GoogleTest 单元测试驱动”策略，针对 switch、goto、模板特化、数组初始化列表与保留字转义建立覆盖全面的 CodeGenerator 单测集，并借鉴蜕变测试思想<sup>[15]</sup>对生成着色器实施语义一致性校验。

2. **驱动差异导致 VkPipelineCache 失效或跨平台编译异常的风险**。严格校验 VkPipelineCacheHeaderVersionOne 中的厂商与设备 UUID，缓存不兼容时平滑回退至冷创建并重写缓存；依托 Nix Flake 与固定版本 LLVM 23.1.4 子模块保证 Linux/Windows 双平台工具链与头文件一致性。

3. **复杂多 Pass 图调度带来的主机侧录制开销风险**。在正式开发阶段引入 RGBuilder 静态拓扑缓存与多线程命令缓冲录制，并集成 VK_QUERY_TYPE_TIMESTAMP 硬件时间戳查询实现纯 GPU 设备时间与 CPU 录制时间的精确分离评估。

---

## 四、研究工作进度：

| 序号 | 时间 | 内容 |
| :---: | :---: | :--- |
| 1 | 2026.9.11-2026.10.14 | 毕业设计选题 |
| 2 | 2026.10.15-2026.10.25 | 任务书 |
| 3 | 2026.10.26-2027.1.5 | 课题调研和文献查阅、开题准备 |
| 4 | 2027.1.6 | 开题答辩 |
| 5 | 2027.1.7-2027.3.10 | 课题设计、开发实施 |
| 6 | 2027.3.11-2027.3.20 | 中期检查 |
| 7 | 2027.3.21-2027.5.3 | 问题协调与解决、撰写毕业论文 |
| 8 | 2027.5.4-2027.5.12 | 论文评审及查重 |
| 9 | 2027.5.13-2027.5.19 | 答辩报告会 |
| 10 | 2027.5.31 前 | 毕业设计作品展、文档整理 |

---

## 五、主要参考文献：

[1] 卡斯托瑞纳, 萨松. Vulkan 图形编程：构建渲染引擎的技术、实现和算法优化[M]. 王锐, 等译. 北京: 机械工业出版社, 2025.

[2] KHRONOS GROUP. Glslang: Khronos reference front end for GLSL/ESSL and SPIR-V[EB/OL]. [2026-12-16]. https://github.com/KhronosGroup/glslang.

[3] NICKOLLS J, BUCK I, GARLAND M, et al. Scalable parallel programming with CUDA[J]. ACM Queue, 2008, 6(2): 40-53.

[4] REINDERS J, ASHBAUGH B, BRODMAN J, et al. Data parallel C++: programming accelerated systems using C++ and SYCL[M]. 2nd ed. Berkeley: Apress, 2023.

[5] 丁越, 徐传福, 邱昊中, 等. 基于 SYCL 的多相流 LBM 模拟跨平台异构并行计算研究[J]. 计算机科学, 2023, 50(11): 32-40.

[6] KASMERIDIS I K, DIMAKOPOULOS V V. High-level programming of Vulkan-based GPUs through OpenMP[J]. International Journal of Parallel Programming, 2026, 54(1-2): 3.

[7] HE Y, FATAHALIAN K, FOLEY T. Slang: language mechanisms for extensible real-time shading systems[J]. ACM Transactions on Graphics, 2018, 37(4): 1-13.

[8] BANGARU S P, WU L, LI T M, et al. SLANG.D: fast, modular and differentiable shader programming[J]. ACM Transactions on Graphics, 2023, 42(6): 262:1-262:28.

[9] ZHENG S, ZHOU Z, CHEN X, et al. LuisaRender: a high-performance rendering framework with layered and unified interfaces on stream architectures[J]. ACM Transactions on Graphics, 2022, 41(6): 232:1-232:19.

[10] ZHU L, ZOU L, ZHENG S, et al. Topology-aware polymorphism for embedded shading languages[C]//SIGGRAPH Asia 2025 Posters. New York: ACM, 2025: 66:1-66:2.

[11] DEVILLERS H. Vcc: extending standard C/C++ for writing Vulkan shaders[C]//Vulkanised 2024. Sunnyvale: Khronos Group, 2024.

[12] DEVILLERS H, KURTENACKER M, MEMBARTH R, et al. No more shading languages: compiling C++ to Vulkan shaders[C]//High-Performance Graphics 2025 - Symposium Papers. Aire-la-Ville: The Eurographics Association, 2025: 1-10.

[13] DEVILLERS H. Shady: a SPIR-V compiler framework[C]//Shading Languages Symposium 2026. San Diego: Khronos Group, 2026.

[14] PARK J, LIU Z, PARK S, et al. Flexible uber fetch shader architecture for fluid gaming experience[C]//2025 IEEE International Conference on Consumer Electronics (ICCE). Las Vegas: IEEE, 2025: 1-2.

[15] XIAO D, LIU Z, WANG S. Metamorphic shader fusion for testing graphics shader compilers[C]//2023 IEEE/ACM 45th International Conference on Software Engineering (ICSE). Piscataway: IEEE, 2023: 2400-2412.

---

## 六、开题答辩小组评审意见：

| 考核点 | 背景及意义阐述情况 | 研究内容与任务书的匹配程度 | 研究方案合理性 | 进度安排情况 | 答辩情况 | 总分 |
| :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **满分** | 20 | 30 | 30 | 10 | 10 | 100 |
| **评分** | | | | | | |

开题答辩小组负责人签字：_______________

2027 年 1 月 6 日
