# 参与 GEMU 开发

[English](CONTRIBUTING.md) · [快速开始](README.zh-CN.md) · [文档索引](docs/README.zh-CN.md) · [AI 贡献指南](AGENTS.zh-CN.md)

## 复现问题

尽量提供能分享的最小输入。附上主机架构、编译器、CMake 选项、完整命令、预期与实际输出，以及退出码。QPU 故障还需入口名、输入摘要、派发参数、首个故障 PC 和原始指令字。一段[简短跟踪](docs/debugging.zh-CN.md)通常就足够。

说明使用了哪条执行路径。独立回放能复现结果差异。[客体中断故障](ports/qemu/timing.zh-CN.md)还需要机器配置、镜像标识、提交令牌和完整事件顺序。分享证据前请移除凭据和私有数据。

## 控制改动范围

- 通过[源码导航](docs/README.zh-CN.md#源码导航)找到相关模块。保持各指令集的解码独立。在 [V1](tests/unit.cpp)、[V3D](tests/v3d.cpp) 或[多架构计算](tests/compute.cpp)测试中增加最小程序、已知结果和非法输入或边界用例。覆盖通道数前后各一个输入的边界。更改 PTX 或 AMDGPU 样本时按[复验说明](docs/compute.zh-CN.md#复验)核对摘要。
- 在命令行工具或测试中独立推导参考结果。遇到不支持的编码时给出可定位的错误。真机比较应匹配镜像、输入和派发形状，记录比对标准以及被拒绝的样本。
- 修改接口时检查 [C11](tests/c_smoke.c)、[C++20](examples/v3d/pair_add.cpp) 和[旧版客户端](tests/api_compat.cpp)。更新命令时同步修改帮助、[帮助测试](tests/check_help.cmake)与[命令行参考](docs/cli.zh-CN.md)。
- 样本与源码放在一起。样本有改动时记录生成工具、复现步骤和[文件摘要](docs/validation.zh-CN.md#样本标识)。生成的报告写入构建目录，外部镜像不随提交分发。

## 文档语言

每份文档都提供同目录的完整英文版 `<name>.md` 和简体中文版 `<name>.zh-CN.md`，包括 README 和贡献指南。两版在页首互链。站内链接指向同语言页面，锚点对应译文标题。同步更新两版索引、示例、预期输出和限制。调整结构时保留已有深链。

在干净构建中按原样运行命令，比较两种语言的代码块，并在渲染后的 Markdown 中核对相对路径和锚点。

## AI 贡献

使用 AI 编码助手时，先查阅 [AI 贡献指南](AGENTS.zh-CN.md)，按改动选择测试并核对执行约束。审阅生成的差异，用实际输入和输出核实结论。交付时写明缺少的依赖和未测路径。

## 验证改动

先按[快速开始](README.zh-CN.md#快速开始)完成干净的 Release 构建。开发中可按需筛选，提交前运行当前配置的全套测试。第一组覆盖 ABI、V1 单元测试和命令行，第二组覆盖 V3D。

```sh
ctest --test-dir build-release -R '^(abi|unit|cli)\.' --output-on-failure
ctest --test-dir build-release -R '^v3d\.' --output-on-failure
ctest --test-dir build-release --output-on-failure
git diff --check
git diff --cached --check
git diff --cached --stat
```

修改解释器、内存或解析器时，另跑 [ASan/UBSan](docs/validation.zh-CN.md#复现)。审阅差异，排除无关文件。概述行为变化与验证依据，列出实际测试数量、失败项和跳过项。可选镜像测试、QEMU 与真机各自报告。
