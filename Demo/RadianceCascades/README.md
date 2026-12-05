# Radiance Cascades：二维光照笔刷

用鼠标在画布上写字，每一道暖色笔迹就是光源。再画一笔不发光的材质，同一束光可以被挡住，也可以部分透过。这里计算的是**发光笔迹到探针的直射光**；跨越多个 cascade 只是把不同距离的光拼起来，不代表光在表面反弹了多次。

![在灰色画布上用发光笔刷写出的 Ccino，字母周围可见暖黄色照明](../../Docs/Images/RadianceCascades.png)

## 运行与操作

先按[项目构建指南](../../README.md)准备子模块、Vulkan 环境并配置 `build/release`。在仓库根目录执行：

```bash
cmake --build build/release --target RadianceCascades
./build/release/Demo/RadianceCascades/RadianceCascades
```

Windows 的 Ninja 构建使用同一目标，运行 `./build/release/Demo/RadianceCascades/RadianceCascades.exe`。示例的着色逻辑不调用硬件 RayQuery，但使用的仍是项目自己的 Vulkan RHI。

| 操作 | 画布上的效果 |
| --- | --- |
| 左键点击或拖动 | 画暖色光源。它发光，同时挡住后方的光。 |
| 右键点击或拖动 | 画不透明黑墙。墙不发光，射线命中后停止。 |
| 中键点击或拖动 | 画黑色薄滤光层。单次盖印的遮挡率为 50%，不改变光线方向。 |
| `Esc` | 退出。 |

**试一试：** 先用左键画一条光带，再在旁边用中键点一个滤光圆，最后用右键在两者之间画一道墙。观察墙背向光源的一侧：滤光层只削弱穿过它的方向，墙则完全截断这些方向。滤光不意味着屏幕像素亮度恰好减半，因为像素还接收其他方向的光，并保留灰色底图。

[交互入口 `main.cpp`](main.cpp) 使用 `640 × 480` 画布和半径 `8` 像素的圆形笔刷。按住鼠标不动不会逐帧重复盖印；移动或换键会落下新的一笔，重叠的半透明盖印会累积遮挡率。

## 一帧如何变成图像

[场景与 Pass 编排 `RC.cpp`](RC.cpp) 把一帧拆成 **8 次 Compute 派发**：

```text
UpdateSDF → C5 → C4 → C3 → C2 → C1 → C0 → BlendingPass
            └──── 每层一次 RayMarchingPass ────┘
```

### 1. 更新距离和材质：不是所有纹理的 alpha 都表示遮挡

| 资源 | 格式与内容 | 读写时机 |
| --- | --- | --- |
| 距离场 | `R32_Float`：到圆形笔刷边界的有符号距离，圆内为负 | 跨帧保留；`UpdateSDF` 读上一槽、写当前槽 |
| 材质图 | `RGBA8_UNorm`：预乘后的发光 RGB，以及遮挡率 `A`（`1` 为不透明） | 同样跨帧保留，只在本笔覆盖的位置叠色 |
| 级联 atlas | `RGBA16_Float`：区间辐亮度 `L`，以及剩余透射率 `T`（`1` 为完全透过） | **同一帧内**按层交替读写两张瞬态图，不用上一帧的光照 |
| 合成输出 | `RGBA16_Float`：底图 RGB 加光照，保留底图 alpha | `AddAllPass` 返回此纹理的 RID，供 `LoopRun` 呈现 |

对像素 `p`，本笔的距离为 `d = length(p - center) - radius`，并集用 `sdf = min(旧距离, d)` 更新。框架用 `ViewType::Float` 访问 `R32_Float` 时读 `Load(p).x`，写 `Store(p, Vec4(sdf, 0, 0, 0))`，只有第一分量会存入纹理。

距离决定**空白处能跳多远**，并不决定**当前位置是什么材质**。只要 `d <= 0`，材质就按“新笔在前”叠加：`新材质 = (RGB × A, A) + 旧材质 × (1 - A)`。[`BrushInfo`](RC.h) 接收的是未预乘 RGB，所以不要在调用处再乘一次 `A`。例如，在半透明大圆内部再画一个不透明小圆：两圆同心处的最小距离仍来自大圆，但材质图上的遮挡率已经变成 `1`。

### 2. 段内由近到远走，层间由远到近合并

每个探针是一个在画布上采光的位置。近层探针密、每个探针的方向少；远层探针稀、方向多。第 `i` 层用边长 `tile = 2 << i` 的 atlas 块存一个探针的 `tile²` 个方向，所以 C0 有 4 个方向，C1 有 16 个。距离也分段：C0 走 `[0, l0)`，C1 走 `[l0, 2·l0)`，直到 C5 的 `[16·l0, 32·l0)`；`l0` 约为 2.55 像素。

[`TraceInterval`](Tracing.h) 只走当前区间。空白处按 SDF 跳步并给像素边缘留余量；靠近笔迹或进入材质后，用网格 DDA 访问射线实际穿过的 texel，避免跳过半透明区域内的小障碍。每段从 `L = 0, T = 1` 开始，遇到新的材质表面时：

```text
L += T × 材质的预乘 RGB     # 先收下表面自身的发光
T *= 1 - 材质的遮挡率 A     # 再衰减后方的光；T 为 0 即停止
```

连续且 RGBA 相同的半透明区域视为一层薄片：射线在里面走过多个像素，不会每个像素都扣一次光。材质图不保留笔刷 ID，也不模拟折射或随厚度变化的体吸收。

[`GatherCone`](Tracing.h) 解决的是另一个问题：**如何把远层更多的方向交给近层？** 对近层的方向 `k`，先在远层每个邻近探针里平均 `4k` 到 `4k+3` 四个方向，它们覆盖同一个角扇区；再按当前探针的位置，对四个远层探针的结果做双线性插值。不能直接对打包后的 atlas UV 线性采样，因为相邻 texel 可能是不同方向，而不是相邻探针。

若近段仍透光，且射线在段末仍位于画布内，就把重采样后的远段接到近段后面：`L = L近 + T近 × L远`，`T = T近 × T远`。这就是先算 C5、最后算 C0 的原因：C0 读到的 C1 已包含更远各层的贡献。最远层之外不注入环境光。

### 3. 只在最后把光加到底图

层间合并已经在各层的 `RayMarchingPass` 内完成。循环外的 `BlendingPass` 只执行一次：从 C0 平均四个方向，在探针之间插值得到像素处的光照，再输出 `scene.rgb + light`。只保留笔刷历史，不把这张合成图反馈回下一帧，因此不画新笔迹时画面不会越积越亮。

## 如何验证

在仓库根目录运行针对本示例的 [GPU 回读测试](../../Tests/test_radiance_cascades.cpp)：

```bash
cmake --build build/release --target Tests
ctest --test-dir build/release -R '^RadianceCascadesTest\.' --output-on-failure
```

- `DirectionAverageAndSpatialInterpolation`：用已知数值填充 atlas，核对四方向均值、空间双线性权重和边缘探针钳制。
- `ThinFilterInnerEmitterAndSingleFrameComposite`：用 `51 × 39` 的非整块画布验证半透明区不重复衰减、内部不透明光源与远层光照可见、无新笔迹时输出不变，以及不透明黑墙能完全遮光。
