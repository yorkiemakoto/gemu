# GEMU on GitHub Pages

[简体中文](README.zh-CN.md) · [Live playground](https://yorkiemakoto.github.io/gemu/?lang=en#playground) · [Compute backends](../docs/compute.md) · [Repository](../README.md)

## Read a dispatch

Set the vector length to 1,003 and choose `pair_add`. In the last group, thread 1,002 writes `-3`. The next thread skips the store. Change backends to see the same writer move between waves. The brackets mark a warp or wave, and the numbers start at zero.

| Program | Threads per wave | Group | Warp or wave | Lane |
| --- | ---: | ---: | ---: | ---: |
| [NVIDIA PTX](../examples/compute/shared.ptx) | 32 | 7 | 3 | 10 |
| [AMD GCN](../examples/compute/shared-gfx900.elf) | 64 | 7 | 1 | 42 |
| [AMD RDNA 2](../examples/compute/shared-gfx1030.elf) | 32 | 7 | 3 | 10 |
| [Broadcom V3D](../examples/v3d/kernels.v3d) | 16 | 7 | 6 | 10 |

Select a cell by touch, mouse or arrow key. **View trace** shows its wave and highlights its memory accesses. The download includes **all** groups. **Quickstart** copies a native build and run command for the current selection. Add `--trace --json` to the run command to reproduce the trace on standard error and the summary on standard output.

## Compare targets and replay a capture

In the [architecture explorer](https://yorkiemakoto.github.io/gemu/?lang=en#explore), drag from thread 1,002 to 1,003. All four targets switch from a write to a skip. The explorer launches each program with 1,003 elements independently of the playground. Select `pair_mul` to compare the product.

The [replay panel](https://yorkiemakoto.github.io/gemu/?lang=en#hardware) runs `gemu diff` on a [Pi 5 recording](../examples/p2/pi.gemutrace) in the browser. **Flip one bit** changes only the low bit of expected word 997 in a temporary copy. Check the last writer at wave 6, lane 5. **Restore original** reruns the untouched capture and should match all 1,024 words.

The adjacent chart uses a separate [Q6_K interval experiment](../docs/v3d-p42.md). Select an added wait to compare median call duration and return interval. The synchronous call includes IPC and waiting. These values cannot isolate GPU time.

## Read the docs

[English](https://yorkiemakoto.github.io/gemu/docs/) and [Chinese](https://yorkiemakoto.github.io/gemu/docs/zh/) pages are static HTML. Use `/`, `Ctrl K` or `⌘ K` to search this language, arrow keys and Enter to open a section, and Esc to close. The browser loads the index on demand. Queries stay in the tab.

[The renderer](render-docs.mjs) builds both editions from the same Markdown files used on GitHub. Register a new pair once in `sections`, with a stable slug, two menu labels and a source path. Keep translated headings in the same order so section links survive language switches. The build checks page links, fragments, local assets and both versions of the timing table.

## How it works

[build.py](build.py) compiles the repository’s CLI and library to WebAssembly and embeds four compiled programs and a capture. A [worker](public/worker.mjs) runs [vector addition or multiplication](../examples/v3d/kernels.cu) on the local CPU. The page accepts 1–1,024 elements and uses groups of 128. No input is sent to a server.

[programs.mjs](public/programs.mjs) reads the CLI trace and checks the dispatch summary. **CPU match** requires two loads and one store per element, agreement with the independent CPU reference and 21 intact guard words. The map counts writes within the selected group. The totals below cover the entire dispatch. Color transitions illustrate grouping and carry no timing information. See [instruction coverage](../docs/compute.md#instruction-coverage) for the limits of the emulator.

## Build and test

From the repository root, use Python 3, Node.js 22+, CMake 3.20+, Ninja, Clang with C11/C++20 support and an activated Emscripten 7.0.5 SDK. The [Pages workflow](../.github/workflows/pages.yml) pins the SDK installer. Choose a fresh output directory for the website.

```sh
CC=clang CXX=clang++ cmake -S . -B build-native -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-native --parallel 4
npm ci --prefix site --ignore-scripts --no-audit --no-fund
python3 -B site/build.py build-pages
node site/check.mjs build-pages/public build-native/gemu
python3 -m http.server 8000 --bind 127.0.0.1 --directory build-pages/public
```

The playground's copyable command also selects Clang. On Ubuntu 24.04 x86-64 with GCC 13.3 and `-O3`, the native CLI rejected the bundled V3D image during validation. The same image loaded with Clang and in the browser.

Open `http://127.0.0.1:8000/` in a browser with module workers and WebAssembly. Use `?lang=zh` or `?lang=en` to override the browser language. [check.mjs](check.mjs) compares each result with a separate calculation and checks native JSON and trace bytes for 120 launches, including 16-, 32-, 64- and 128-thread boundaries.

## Publish

GitHub Pages uses **GitHub Actions**. Changes to Markdown, documentation figures, the website, workflow, emulator sources or bundled programs and capture on `main` trigger a build and comparison before publishing only `build-pages/public/`. Run **GEMU Pages** manually on `main` to redeploy. Generated executables, SDK files and build trees stay out of Git.

The [chip illustration](public/assets/gemu-chip.webp) was created with OpenAI’s built-in ImageGen using [this prompt](hero-prompt.txt) and encoded as WebP. The [mark](public/assets/mark.svg) and architecture icons are SVG. The wordmark also appears in the [repository banner](../docs/compute.svg). Geist and Geist Mono are served locally with their [SIL Open Font License](public/assets/Geist-OFL.txt).
