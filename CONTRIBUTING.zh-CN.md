# 参与 GEMU 开发

[English](CONTRIBUTING.md) · [构建说明](README.zh-CN.md) · [文档索引](docs/README.zh-CN.md)

## 复现问题

请提供主机架构、编译器、CMake 配置、完整命令、预期输出和实际退出码。QPU 故障还应包含入口名、输入摘要、派发参数、首个故障 PC 和原始指令字。通常一段[简短跟踪](docs/debugging.zh-CN.md)或可分享的最小程序就足够。

## 控制改动范围

- 保持 V1 与 V3D 的解码路径独立。在 [V1 测试](tests/unit.cpp)或 [V3D 测试](tests/v3d.cpp)中加入最小程序、已知结果以及非法输入或边界用例。调整通道行为时覆盖 15、16、17 个输入的尾组。
- 独立推导预期结果，将参考计算放在 CLI 或测试中。遇到未支持的编码时给出可定位的错误。
- 调整接口时检查 [C11](tests/c_smoke.c) 和 [C++20](examples/v3d/pair_add.cpp) 调用示例。调整 CLI 时同步更新帮助、[帮助测试](tests/check_help.cmake)和受影响的中英文指南。
- 示例源码与样本放在一起。更新样本时记录生成工具、复现步骤与[文件摘要](docs/validation.zh-CN.md)。中间文件写入构建目录，外部镜像保留在仓库之外。

## 文档语言

默认文件 `<name>.md` 使用完整英文，简体中文译文放在同目录的 `<name>.zh-CN.md`。此规则适用于 README、本指南和所有技术文档。在两版页首互相链接。站内链接指向当前语言的页面，标题锚点也要对应译文。两版索引、命令、预期输出和支持范围须同步更新。

## 验证改动

在仓库根目录按[构建说明](README.zh-CN.md)完成一次干净的 Release 构建。第一个筛选条件包含 C ABI、V1 单元测试和 CLI 测试，其中包含 V3D 错误处理。第二个筛选条件选取 V3D 测试组。提交前运行全套测试。

```sh
ctest --test-dir build-release -R '^(abi|unit|cli)\.' --output-on-failure
ctest --test-dir build-release -R '^v3d\.' --output-on-failure
ctest --test-dir build-release --output-on-failure
git diff --check
```

修改解释器、内存或解析器时，请加跑 [ASan/UBSan](docs/validation.zh-CN.md)。可选的 EwokOS 测试需要本地镜像。说明实际运行的配置和跳过的项目。

修改文档时，逐条执行示例，比较中英文输出并检查相对链接。区分主机测试与真机证据。描述行为变化和验证依据，让审阅者可以复现结果。
