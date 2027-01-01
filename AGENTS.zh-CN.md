# AI 助手参与 GEMU 开发

[English](AGENTS.md) · [快速开始](README.zh-CN.md) · [贡献指南](CONTRIBUTING.zh-CN.md) · [源码导航](docs/README.zh-CN.md#源码导航)

## 确定改动范围

编辑前先运行 `git status --short --branch`，检查已暂存和未暂存的改动，保留无关工作。用能触发相关行为的最小程序复现问题。

- `include/gemu/` 提供公开接口，`include/gpuemu/` 保留原有类型。`cli/` 负责参数解析、输入生成和 CPU 校验。
- `src/` 包含 GPUEMU-V1、C 接口和带边界检查的内存实现。`src/v3d/` 负责镜像、解码、执行、队列、回放、统计、MMIO、MMU 和时序。`src/compute/` 提供统一派发、PTX 和 AMDGPU 解释器。保持各指令集的解码独立。
- `ports/kuda/` 适配宿主运行时。`ports/qemu/` 包含可选设备、客体补丁和验收工具。`examples/` 提供输入与参考工具。核心测试由 [CTest](tests/CMakeLists.txt) 注册。

## 构建与选择测试

在小端主机的仓库根目录执行，需要 CMake 3.20+、Ninja 和 C11/C++20 编译器。使用新目录以免沿用缓存中的外部输入。Python 3.8+ 可启用参考校验和额外的命令行测试。

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release -R '^(abi|unit)\.' --output-on-failure
```

针对具体改动替换上面的 `-R` 表达式，确认 CTest 实际选中了测试。行为变更应补回归用例以及边界或失败用例。修改通道逻辑时，按目标的通道数 N（16、32 或 64）覆盖 N−1、N、N+1 个输入。

| 改动 | 优先使用的 `-R` 表达式 |
| --- | --- |
| ABI、V1 或命令行 | `'^(abi\.|unit\.|cli\.)'` |
| PTX、AMDGPU 或统一派发 | `'^(compute\.|cli\.compute$)'` |
| QPU、镜像、屏障 | `'^v3d\.|^cli\.(error\.v3d|barriers|atomic|grid|waves_reference)'` |
| 队列、捕获和统计 | `'device|trace|replay|diff|reference|profile|batch'` |
| MMU、DMA、中断或时序 | `'mmio|timing|packets'` |
| 外部镜像或宿主 KUDA | [配置可选依赖](docs/validation.zh-CN.md#复现)后用 `'^(ewokos|legacy|kuda)\.'` |

改动内存、解析器或解释器时加跑 [ASan/UBSan](docs/validation.zh-CN.md#复现)。宿主 KUDA 需要[导出的 SDK](docs/v3d-p24.zh-CN.md)，完整测试还需指定镜像与 `waves.v3d`。设备接入用 [QTest](ports/qemu/README.zh-CN.md) 验证，客体行为另需匹配的 EwokOS 镜像。可离线执行 `python3 -B ports/qemu/wake_test.py -v` 测试[唤醒记录解码器](ports/qemu/wake_test.py)。

## 保持接口与执行语义

- 保持 [C11 ABI 和 C++20 兼容性](docs/api.zh-CN.md#兼容性)，保留旧名称、结构布局、状态码和对象生命周期。异常不得穿过 C 接口。改动命令时同步更新受影响的两级帮助与测试。
- 默认执行应可复现。保留步数预算、故障位置、已提交写入和默认调度。跟踪、统计、时序、反向调度及 QEMU 设备均需显式启用。对比开关观测功能前后的输出。
- 执行输入的指令字，明确拒绝不支持的编码与设备。禁止静默切换到 CPU 算子、预期输出或其他后端。独立计算参考值。真机比较须匹配代码、输入、参数和网格。逐位核对保护字和整数，写明浮点容差，检查原子返回值的合法排列。分开标明存档回放和新采集结果。
- 区分[模拟周期](docs/v3d-p4.zh-CN.md)、逻辑统计和含 IPC 的树莓派调用耗时。检查完成前一周期、不同预算、复位、过期令牌与故障。DMA 成功且达到最终期限后才能报告 DONE 与未屏蔽的 IRQ。[客体中断验收](ports/qemu/timing.zh-CN.md)需核实 GIC 应答、ISR 票号、W1C 和阻塞后释放。保留被拒绝的启动样本，分别报告严格判定与诊断结果。

## 交付前

同目录的 `<name>.md` 与 `<name>.zh-CN.md` 均须完整。两版互链，站内优先链接同语言页面，核对锚点并运行文档示例。生成物写入 `build-*/`，不要提交私有日志、客体磁盘、导出的 SDK 或凭据。有意更新样本时记录生成工具、复现命令和摘要。

```sh
ctest --test-dir build-release --output-on-failure
git diff --check
git diff --cached --check
git status --short
```

审阅暂存差异。报告命令、配置、结果、失败项，以及未测路径和原因。区分主机测试、QTest、客体启动和真机各自能验证的行为。
