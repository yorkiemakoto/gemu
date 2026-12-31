# Contributing to GEMU

[简体中文](CONTRIBUTING.zh-CN.md) · [Build instructions](README.md) · [Documentation](docs/README.md)

## Reproduce a problem

Include the host architecture, compiler, CMake configuration, exact command, expected output and actual exit status. For a QPU fault, include the entry, input digest, launch arguments, first failing PC and raw word. A [short trace](docs/debugging.md) or a minimal shareable program is usually enough.

## Make a focused change

- Keep V1 and V3D decoding separate. Extend [V1 tests](tests/unit.cpp) or [V3D tests](tests/v3d.cpp) with a small program, a known result and an invalid or boundary case. Exercise tails at 15, 16 and 17 inputs when changing lane handling.
- Derive expected results independently. Keep reference calculations in the CLI or tests. Unsupported encodings should fail with a useful diagnostic.
- For API changes, check the [C11](tests/c_smoke.c) and [C++20](examples/v3d/pair_add.cpp) clients. For CLI changes, update help, [help tests](tests/check_help.cmake) and both language versions of the affected guides.
- Keep example sources and fixtures together. If a fixture changes, record its producer, regeneration steps and [digest](docs/validation.md). Use a build directory for generated files and keep external images outside the repository.

## Documentation languages

Write the full English page at `<name>.md` and its Simplified Chinese translation at `<name>.zh-CN.md` in the same directory. This applies to the README, this guide and every technical document. Link the two versions near the top of each page. Point local links to the reader's language, including translated heading anchors. Update both indexes, commands, expected output and support limits together.

## Verify

Start with a fresh [Release build](README.md) from the repository root. The first filter covers the C ABI, V1 units and CLI tests, including V3D error handling. The second selects the V3D suite. Run the full suite before submitting.

```sh
ctest --test-dir build-release -R '^(abi|unit|cli)\.' --output-on-failure
ctest --test-dir build-release -R '^v3d\.' --output-on-failure
ctest --test-dir build-release --output-on-failure
git diff --check
```

For interpreter, memory or parser changes, also run [ASan/UBSan](docs/validation.md). The optional EwokOS tests require local images. Report which configurations ran and any skips.

For documentation changes, run the examples as printed, compare English and Chinese outputs and check relative links. Keep claims about real hardware separate from host tests. Describe the behavior change and its evidence so reviewers can reproduce it.
