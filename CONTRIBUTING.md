# Contributing to GEMU

[简体中文](CONTRIBUTING.zh-CN.md) · [Quickstart](README.md) · [Documentation](docs/README.md) · [AI contributions](AGENTS.md)

## Reproduce a problem

Start with the smallest shareable input. Include the host architecture, compiler, CMake options, exact command, expected and actual output, and exit code. For a QPU fault, include the entry, input digest, launch arguments, first failing PC and raw word. A [short trace](docs/debugging.md) often suffices.

Identify the path you ran. A standalone replay can reproduce a wrong word. A [guest interrupt failure](ports/qemu/timing.md) also needs the machine settings, image identity, submission token and intact event order. Remove credentials and private payloads before sharing any evidence.

## Make a focused change

- Use the [source map](docs/README.md#source-map) to locate the responsible layer. Keep ISA decoders separate. Add a small program, known result and invalid or boundary case to the [V1](tests/unit.cpp), [V3D](tests/v3d.cpp) or [compute](tests/compute.cpp) tests. Exercise one below, at and one above the lane width. [Verify fixture hashes](docs/compute.md#reproduce) when changing PTX or AMDGPU samples.
- Derive expected results independently in the CLI or tests. Unsupported encodings should fail with a useful diagnostic. For hardware comparisons, match the image, inputs and geometry. Record the comparison rule and any rejected samples.
- Check [C11](tests/c_smoke.c), [C++20](examples/v3d/pair_add.cpp) and [legacy clients](tests/api_compat.cpp) for API changes. Update CLI help, [help tests](tests/check_help.cmake) and the [command reference](docs/cli.md) together.
- Keep fixtures beside their sources. Record the producer, regeneration steps and [digest](docs/validation.md#fixture-identity) for changed fixtures. Keep generated reports in a build directory and external images out of the commit.

## Documentation languages

Write the full English page at `<name>.md` and its Simplified Chinese version at `<name>.zh-CN.md` in the same directory, including READMEs and contributor guides. Link the two versions near the top. Use same-language local links and translated heading anchors. Update both indexes, examples, expected output and limits together. Preserve existing deep links when reorganizing content.

Run the commands as printed from a clean build, compare both languages' code blocks and verify relative paths and anchors in rendered Markdown.

## AI contributions

If you use an AI coding assistant, start with [AGENTS.md](AGENTS.md) for change-specific test filters and execution constraints. Review generated diffs and verify claims against the actual inputs and outputs. Include missing dependencies and untested paths in the handoff.

## Verify

Start with a fresh [Release build](README.md#quickstart). Use either filter while iterating, then run the full configured suite. The first filter includes ABI, V1 unit and CLI checks. The second covers V3D.

```sh
ctest --test-dir build-release -R '^(abi|unit|cli)\.' --output-on-failure
ctest --test-dir build-release -R '^v3d\.' --output-on-failure
ctest --test-dir build-release --output-on-failure
git diff --check
git diff --cached --check
git diff --cached --stat
```

For interpreter, memory or parser changes, also run [ASan/UBSan](docs/validation.md#reproduce). Review the diff for unintended files. Summarize the behavior change and evidence, including the actual test count, failures and skips. Report optional image suites, QEMU and live hardware separately.
