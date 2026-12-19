# Local embedding measurements

Recovered from the interrupted December 18 benchmark on the M4 Pro. Use a helper on demand with a ten-minute idle timeout. Even the smallest CPU-only configuration exceeded the 200 ms fresh-process p95 target. The two initial choices are Granite and EmbeddingGemma 2. Scores are from synthetic examples.

### 1. Method

- **Scratch folder:** `~/Library/Caches/BrainSpike/embeddings/`. Benchmark source in `bench/`, inputs in `data/`, raw results (JSON and logs) in `results/`.
- **Timing inside the process:** `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)`. "Start to main" is the wall-clock time at the first line of `main` minus the kernel's process start time (`sysctl KERN_PROC_PID`, `p_starttime`).
- **Total:** process start to the L2-normalised vector in memory. The process then calls `_exit(0)` without freeing anything (freeing is measured separately, table K).
- **Wall seen by parent:** the Python harness times `subprocess.run` around each run. Spawning `/usr/bin/true` the same way costs 2.2 ms (p50) and 2.5 ms (p95), so that much of the parent's figure is the harness itself.
- **Three configurations:**
  - `metal`: Metal and CPU backends linked, all layers on the GPU (`n_gpu_layers = 99`).
  - `cpu-metal-linked`: the same binary with `n_gpu_layers = 0` and an empty device list.
  - `cpu-only-build`: a second build of llama.cpp with `-DGGML_METAL=OFF`.
- **Settings for all runs:** 6 threads (table I), `n_ctx = n_batch = n_ubatch = 512` (clamped to the model's limit), pooling from the GGUF, query prefix applied where the model wants one.
- **Prompts** (`data/prompts.py`), mixed English and Spanish: 10 words (49 characters), 50 words (289), 199 words (1,131). Token counts per model are in table A.
- **Warm:** 3 discarded runs, then 25 measured runs per cell.
- **Cold:** `sudo purge` needs a password, so each cold trial runs against a fresh copy of the model written with `F_NOCACHE` on both file descriptors and `F_FULLFSYNC`. `mincore()` on the copy reported 0.000 of its pages resident before every one of the 90 cold runs, and 1.00 after. Only the model file is cold. The benchmark binary, dyld's shared cache and the Metal frameworks stay warm, so this understates a start after a reboot.

### 2. llama.cpp build

```
git clone --depth 1 --branch v1.2.0 https://github.com/ggml-org/llama.cpp
cmake -S llama.cpp -B build-static -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DGGML_METAL=ON -DGGML_METAL_EMBED_LIBRARY=ON -DLLAMA_BUILD_COMMON=OFF -DLLAMA_BUILD_TOOLS=OFF \
  -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_APP=OFF \
  -DLLAMA_OPENSSL=OFF
cmake --build build-static --config Release -j 12
```

- Latest tag: `v1.2.0`, checked with `git ls-remote --tags` and the `releases/latest` redirect. Commit `7b923e60af99239b876f33c192b736623ab573cf`, dated 2026-12-16.
- Configure 5.3 s. Build 24.5 s wall (152 s of CPU time across 12 jobs). The CPU-only build took 24.0 s.
- The shallow clone is 252 MB and the build folder 59 MB.
- OpenMP was not found, so ggml uses its own thread pool. The Accelerate BLAS backend was included.

| Library | Bytes |
|---|---:|
| `src/libllama.a` | 7,485,496 |
| `ggml/src/ggml-metal/libggml-metal.a` | 6,899,272 |
| `ggml/src/libggml-cpu.a` | 1,283,592 |
| `ggml/src/libggml-base.a` | 1,131,488 |
| `vendor/wuffs/libvendor-wuffs.a` | 518,800 |
| `vendor/hash/libvendor-hash.a` | 58,016 |
| `ggml/src/libggml.a` | 41,392 |
| `ggml/src/ggml-blas/libggml-blas.a` | 21,168 |
| Total | 17,439,224 |

Link line used (`bench/build.sh`). The CPU-only variant drops `libggml-metal.a` and the two Metal frameworks, and it also linked without the two `vendor` libraries.

```
clang++ -std=c++17 -O2 -I llama.cpp/include -I llama.cpp/ggml/include embed_bench.cpp -o embed_bench \
  libllama.a libggml.a libggml-metal.a libggml-blas.a libggml-cpu.a libggml-base.a \
  libvendor-hash.a libvendor-wuffs.a \
  -framework Foundation -framework Metal -framework MetalKit -framework Accelerate
```

**Linked binary size** (the same benchmark program; an empty C++ program is 16,840 bytes):

| Variant | Plain | `-Wl,-dead_strip` | dead-strip + `strip -x` |
|---|---:|---:|---:|
| CPU-only build | 5,893,112 | 5,155,504 | 4,500,408 |
| With Metal | 12,649,624 | 11,911,280 | 11,233,096 |

The `__DATA` segment of the Metal binary is 7.0 MB. This build embeds the Metal shader sources and compiles them at run time (see section 4).

The five measured files. Every SHA-256 was computed locally with `shasum -a 256` and equals the LFS hash the Hugging Face API reports. All five are Q8_0.

| Key used below | Download URL (revision pinned) | Bytes | SHA-256 |
|---|---|---:|---|
| granite-97m-r2 | `https://huggingface.co/mykor/granite-embedding-97m-multilingual-r2-GGUF/resolve/45ce642d3fab2033d167ec09641a159010f7d9d9/granite-embedding-97M-multilingual-r2-Q8_0.gguf` | 115,061,088 | `25155b89638e501ac33495fa278d551d7545e1e2f62722a499bba1f064c080f2` |
| e5-small | `https://huggingface.co/TwinSunsLLC/multilingual-e5-small-gguf/resolve/b6cac9615d4ecce28d7f22539b7322d695fc2886/multilingual-e5-small-q8_0.gguf` | 132,439,008 | `e011debc1208e31bf7b6aebee2d9fc8bd2ca11694a77ed66ac9d0c9d0a877c93` |
| embeddinggemma-2 | `https://huggingface.co/ggml-org/embeddinggemma-2-GGUF/resolve/6ea3e3a309d12a4779cfda98b8c19800d2d5da71/embeddinggemma-2-Q8_0.gguf` | 309,855,456 | `2188ac1deca4b77dffefd603c2776a9d76d9d74ec01841392982ebb840b09135` |
| bge-m3 | `https://huggingface.co/ggml-org/bge-m3-Q8_0-GGUF/resolve/9eba04c5d75ba5a1595e45de734d36bef4e5cb98/bge-m3-q8_0.gguf` | 634,553,760 | `aa473d51f451a22f0fcf39ba3330c14bed38a385712b1113440f69df4047a173` |
| qwen3-0.6b | `https://huggingface.co/Qwen/Qwen3-Embedding-0.6B-GGUF/resolve/370f27d7550e0def9b39c1f16d3fbaa13aa67728/Qwen3-Embedding-0.6B-Q8_0.gguf` | 639,150,592 | `06507c7b42688469c4e7298b0a1e16deff06caf291cf0a5b278c308249c3e439` |

Properties. Architecture, dimension, context, pooling, vocabulary and parameter count were read from the GGUF metadata that llama.cpp printed at load. Licence and prefixes were read from the model cards.

| Key | Licence | Architecture | Parameters | Dimension | Max tokens | Pooling (GGUF) | Vocabulary | Prefix for a query | Prefix for a stored note |
|---|---|---|---:|---:|---|---|---:|---|---|
| granite-97m-r2 | Apache-2.0 | modern-bert, 12 layers | 97 M | 384 | 32,768 | CLS | 180,000 | none | none |
| e5-small | MIT | bert, 12 layers | 118 M | 384 | 511 in this GGUF (card: 512) | mean | 250,037 | `query: ` | `passage: ` |
| embeddinggemma-2 | Apache-2.0 | gemma-embedding2, 24 layers | 271 M | 768 (also 512, 256, 128 by truncating and re-normalising) | card: 8K (GGUF says 262,144) | mean | 262,144 | `task: search result \| query: ` | `title: none \| text: ` |
| bge-m3 | MIT | bert, 24 layers | 567 M | 1024 | 8,192 | CLS | 250,002 | none | none |
| qwen3-0.6b | Apache-2.0 | qwen3, 28 layers, causal | 596 M | 1024 | 32,768 | last token | 151,669 | `Instruct: <task>\nQuery: ` | none |

### A. Warm fresh process, total (process start to normalised vector), p50 / p95 ms, n=25

| Model | Prompt | Tokens | Metal | CPU, Metal linked | CPU-only build |
|---|---|---:|---:|---:|---:|
| granite-97m-r2 | 10w | 14 | 246 / 250 | 248 / 259 | 191 / 208 |
| granite-97m-r2 | 50w | 62 | 252 / 268 | 274 / 282 | 198 / 212 |
| granite-97m-r2 | 200w | 236 | 259 / 276 | 277 / 288 | 211 / 225 |
| e5-small | 10w | 19 | 289 / 296 | 280 / 290 | 222 / 227 |
| e5-small | 50w | 72 | 290 / 296 | 285 / 309 | 228 / 248 |
| e5-small | 200w | 267 | 295 / 312 | 303 / 328 | 243 / 251 |
| embeddinggemma-2 | 10w | 21 | 357 / 391 | 387 / 411 | 348 / 365 |
| embeddinggemma-2 | 50w | 69 | 369 / 480 | 400 / 431 | 337 / 354 |
| embeddinggemma-2 | 200w | 247 | 389 / 444 | 478 / 485 | 420 / 841 |
| bge-m3 | 10w | 16 | 337 / 370 | 448 / 457 | 386 / 391 |
| bge-m3 | 50w | 69 | 342 / 354 | 478 / 494 | 417 / 430 |
| bge-m3 | 200w | 264 | 372 / 380 | 605 / 622 | 559 / 581 |
| qwen3-0.6b | 10w | 32 | 228 / 236 | 417 / 437 | 358 / 364 |
| qwen3-0.6b | 50w | 87 | 243 / 249 | 468 / 475 | 418 / 440 |
| qwen3-0.6b | 200w | 276 | 274 / 289 | 664 / 674 | 603 / 615 |

### B. Split, p50 / p95 ms (same runs)

| Model | Prompt | Config | start to main | backend init | model load | context | tokenise + inference | total | wall seen by parent |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|
| granite-97m-r2 | 10w | metal | 7.4 / 7.9 | 59.9 / 63.1 | 166.1 / 171.6 | 2.5 / 2.6 | 9.9 / 10.1 | 246.0 / 250.2 | 250.9 / 254.7 |
| granite-97m-r2 | 10w | cpu-only-build | 6.6 / 7.2 | 0.3 / 0.3 | 179.4 / 196.0 | 1.3 / 1.5 | 3.1 / 3.8 | 190.8 / 207.9 | 193.5 / 210.6 |
| granite-97m-r2 | 50w | metal | 7.5 / 8.1 | 59.5 / 64.0 | 167.8 / 179.3 | 2.5 / 2.7 | 14.9 / 15.4 | 252.5 / 268.2 | 257.5 / 272.5 |
| granite-97m-r2 | 50w | cpu-only-build | 6.7 / 7.0 | 0.3 / 0.3 | 182.2 / 196.3 | 1.3 / 1.4 | 7.5 / 8.9 | 197.8 / 212.4 | 200.4 / 215.2 |
| granite-97m-r2 | 200w | metal | 7.2 / 7.7 | 59.0 / 63.1 | 166.9 / 179.3 | 2.5 / 2.8 | 24.5 / 26.9 | 259.4 / 275.9 | 264.7 / 280.5 |
| granite-97m-r2 | 200w | cpu-only-build | 6.5 / 6.9 | 0.3 / 0.4 | 180.6 / 194.3 | 1.3 / 1.3 | 21.4 / 23.0 | 210.6 / 224.7 | 213.3 / 227.4 |
| e5-small | 10w | metal | 7.5 / 8.0 | 60.5 / 66.3 | 201.9 / 208.3 | 3.5 / 3.7 | 15.0 / 15.4 | 288.9 / 296.3 | 293.8 / 301.7 |
| e5-small | 10w | cpu-only-build | 6.5 / 7.0 | 0.3 / 0.3 | 210.2 / 215.6 | 1.3 / 1.3 | 3.3 / 4.0 | 221.7 / 227.4 | 224.6 / 230.0 |
| e5-small | 50w | metal | 7.4 / 8.0 | 59.6 / 64.1 | 202.6 / 207.2 | 3.6 / 3.7 | 16.5 / 17.6 | 290.4 / 296.2 | 295.6 / 302.1 |
| e5-small | 50w | cpu-only-build | 6.7 / 7.2 | 0.3 / 0.4 | 213.6 / 232.8 | 1.3 / 1.5 | 6.5 / 6.9 | 228.1 / 248.0 | 230.9 / 251.1 |
| e5-small | 200w | metal | 7.2 / 7.9 | 58.4 / 64.9 | 202.4 / 216.4 | 3.6 / 3.8 | 24.2 / 28.0 | 295.3 / 312.2 | 300.3 / 316.9 |
| e5-small | 200w | cpu-only-build | 6.5 / 7.1 | 0.3 / 0.3 | 210.9 / 219.8 | 1.3 / 1.4 | 22.7 / 23.6 | 243.4 / 250.6 | 246.0 / 253.4 |
| embeddinggemma-2 | 10w | metal | 7.2 / 7.8 | 59.7 / 71.8 | 253.9 / 277.1 | 10.4 / 11.4 | 28.7 / 33.4 | 357.1 / 391.4 | 364.5 / 399.2 |
| embeddinggemma-2 | 10w | cpu-only-build | 6.6 / 6.9 | 0.3 / 0.3 | 309.6 / 326.3 | 3.0 / 3.1 | 26.3 / 31.9 | 347.6 / 365.0 | 353.1 / 371.5 |
| embeddinggemma-2 | 50w | metal | 7.3 / 8.6 | 61.7 / 75.3 | 253.7 / 343.7 | 10.5 / 13.1 | 35.9 / 42.1 | 369.3 / 479.9 | 375.3 / 487.6 |
| embeddinggemma-2 | 50w | cpu-only-build | 6.5 / 6.9 | 0.3 / 0.3 | 290.4 / 297.4 | 3.1 / 3.2 | 36.7 / 39.1 | 336.7 / 354.3 | 342.5 / 359.4 |
| embeddinggemma-2 | 200w | metal | 7.4 / 8.6 | 62.0 / 81.0 | 257.1 / 310.3 | 10.5 / 12.2 | 48.5 / 57.9 | 388.7 / 444.0 | 395.6 / 451.5 |
| embeddinggemma-2 | 200w | cpu-only-build | 6.8 / 9.8 | 0.3 / 0.5 | 295.1 / 489.5 | 3.1 / 4.2 | 114.9 / 412.5 | 420.0 / 841.0 | 425.1 / 848.9 |
| bge-m3 | 10w | metal | 7.2 / 7.7 | 59.9 / 63.3 | 233.4 / 260.2 | 7.0 / 7.2 | 29.3 / 33.8 | 337.2 / 369.8 | 345.2 / 377.1 |
| bge-m3 | 10w | cpu-only-build | 6.6 / 6.9 | 0.3 / 0.4 | 360.7 / 364.9 | 2.4 / 2.5 | 15.6 / 17.2 | 385.5 / 391.1 | 393.9 / 399.9 |
| bge-m3 | 50w | metal | 7.2 / 7.3 | 59.3 / 63.5 | 231.9 / 235.8 | 6.9 / 7.2 | 34.9 / 43.2 | 342.3 / 354.5 | 348.9 / 361.5 |
| bge-m3 | 50w | cpu-only-build | 6.7 / 7.2 | 0.3 / 0.3 | 358.5 / 373.0 | 2.4 / 2.5 | 48.7 / 52.4 | 417.2 / 430.5 | 425.6 / 438.8 |
| bge-m3 | 200w | metal | 7.2 / 7.5 | 59.1 / 66.3 | 227.4 / 234.6 | 6.8 / 7.0 | 69.9 / 74.8 | 371.7 / 380.2 | 379.0 / 387.7 |
| bge-m3 | 200w | cpu-only-build | 6.8 / 7.3 | 0.3 / 0.3 | 364.4 / 376.4 | 2.3 / 2.5 | 185.6 / 198.4 | 559.1 / 581.3 | 569.6 / 591.4 |
| qwen3-0.6b | 10w | metal | 7.0 / 7.4 | 59.1 / 64.0 | 122.1 / 125.0 | 12.0 / 12.3 | 28.4 / 35.3 | 228.5 / 235.9 | 235.7 / 243.1 |
| qwen3-0.6b | 10w | cpu-only-build | 6.6 / 6.9 | 0.3 / 0.3 | 306.5 / 311.5 | 7.3 / 8.0 | 36.0 / 39.2 | 357.7 / 364.0 | 367.0 / 374.2 |
| qwen3-0.6b | 50w | metal | 6.9 / 7.0 | 57.1 / 60.1 | 122.7 / 126.7 | 11.8 / 12.0 | 43.7 / 47.2 | 243.1 / 249.1 | 249.7 / 255.8 |
| qwen3-0.6b | 50w | cpu-only-build | 6.9 / 7.7 | 0.3 / 0.4 | 313.5 / 331.5 | 7.7 / 8.2 | 90.2 / 97.3 | 418.0 / 439.7 | 428.7 / 451.1 |
| qwen3-0.6b | 200w | metal | 7.3 / 7.9 | 60.7 / 67.9 | 128.5 / 134.6 | 11.9 / 12.4 | 65.7 / 69.3 | 274.1 / 289.0 | 280.8 / 295.9 |
| qwen3-0.6b | 200w | cpu-only-build | 6.5 / 6.9 | 0.3 / 0.3 | 308.8 / 311.0 | 7.5 / 8.3 | 280.0 / 292.5 | 603.4 / 615.2 | 613.5 / 624.7 |

### C. Cold fresh process (model file not in the page cache), 3 trials, median / max ms

| Model | Prompt | Metal total | Metal model load | CPU-only total | CPU-only model load |
|---|---|---:|---:|---:|---:|
| granite-97m-r2 | 10w | 291 / 818 | 213 / 215 | 239 / 239 | 228 / 228 |
| granite-97m-r2 | 50w | 310 / 392 | 220 / 306 | 248 / 252 | 233 / 234 |
| granite-97m-r2 | 200w | 320 / 322 | 223 / 225 | 267 / 268 | 235 / 235 |
| e5-small | 10w | 341 / 344 | 255 / 257 | 285 / 289 | 273 / 278 |
| e5-small | 50w | 364 / 435 | 266 / 348 | 287 / 294 | 272 / 279 |
| e5-small | 200w | 352 / 360 | 253 / 258 | 298 / 351 | 266 / 319 |
| embeddinggemma-2 | 10w | 459 / 460 | 350 / 351 | 462 / 469 | 422 / 433 |
| embeddinggemma-2 | 50w | 484 / 487 | 362 / 363 | 466 / 476 | 418 / 425 |
| embeddinggemma-2 | 200w | 486 / 502 | 354 / 363 | 547 / 548 | 419 / 420 |
| bge-m3 | 10w | 574 / 583 | 468 / 471 | 629 / 638 | 598 / 605 |
| bge-m3 | 50w | 593 / 620 | 479 / 496 | 756 / 854 | 681 / 769 |
| bge-m3 | 200w | 685 / 935 | 535 / 766 | 801 / 830 | 602 / 631 |
| qwen3-0.6b | 10w | 479 / 500 | 367 / 369 | 619 / 629 | 562 / 567 |
| qwen3-0.6b | 50w | 500 / 507 | 372 / 379 | 668 / 705 | 555 / 559 |
| qwen3-0.6b | 200w | 528 / 573 | 366 / 399 | 838 / 862 | 535 / 548 |

### D. Model kept loaded, calls back to back, per-prompt p50 / p95 ms (60 calls per cell)

| Model | Config | 10 words | 50 words | 200 words | 25 short queries | RSS MB | phys footprint MB |
|---|---|---:|---:|---:|---:|---:|---:|
| granite-97m-r2 | metal | 3.4 / 3.9 | 3.9 / 5.5 | 7.3 / 8.5 | 2.5 / 3.2 | 295 | 216 |
| granite-97m-r2 | cpu-only-build | 1.8 / 1.9 | 6.5 / 6.6 | 19.7 / 19.8 | 1.6 / 1.9 | 239 | 135 |
| e5-small | metal | 4.0 / 4.3 | 4.2 / 4.6 | 8.0 / 8.5 | 3.6 / 4.2 | 320 | 221 |
| e5-small | cpu-only-build | 2.1 / 2.3 | 5.3 / 5.4 | 20.5 / 21.2 | 1.9 / 2.3 | 256 | 130 |
| embeddinggemma-2 | metal | 10.7 / 11.3 | 14.1 / 14.7 | 30.4 / 38.1 | 10.5 / 11.3 | 506 | 247 |
| embeddinggemma-2 | cpu-only-build | 23.8 / 23.9 | 31.2 / 32.0 | 107.2 / 128.1 | 22.2 / 24.2 | 600 | 315 |
| bge-m3 | metal | 10.2 / 10.5 | 20.9 / 26.4 | 65.8 / 71.8 | 11.0 / 14.5 | 806 | 229 |
| bge-m3 | cpu-only-build | 12.1 / 12.2 | 54.0 / 57.0 | 217.7 / 229.8 | 12.0 / 15.3 | 1029 | 425 |
| qwen3-0.6b | metal | 13.3 / 15.0 | 29.3 / 33.3 | 84.5 / 93.3 | 15.5 / 21.1 | 816 | 237 |
| qwen3-0.6b | cpu-only-build | 38.8 / 41.4 | 101.0 / 107.3 | 336.6 / 350.4 | 34.8 / 41.5 | 1182 | 576 |

### F. Helper over a Unix socket: fresh client process per prompt, wall time seen by the parent, p50 / p95 ms (30 calls)

| Model | Config | 10 words | 50 words | 200 words | helper ready after (ms) | helper RSS / footprint MB |
|---|---|---:|---:|---:|---:|---:|
| granite-97m-r2 | metal | 7.3 / 11.2 | 7.1 / 7.4 | 10.1 / 10.7 | 250 | 295 / 216 |
| granite-97m-r2 | cpu-only-build | 4.8 / 5.3 | 9.7 / 9.9 | 25.1 / 26.8 | 188 | 239 / 136 |
| e5-small | metal | 7.5 / 8.1 | 7.6 / 7.9 | 11.4 / 12.1 | 354 | 322 / 222 |
| e5-small | cpu-only-build | 5.2 / 5.4 | 8.5 / 8.9 | 24.4 / 24.7 | 220 | 256 / 130 |
| embeddinggemma-2 | metal | 13.9 / 14.7 | 17.3 / 17.8 | 29.0 / 29.7 | 474 | 507 / 247 |
| embeddinggemma-2 | cpu-only-build | 27.4 / 28.0 | 34.8 / 35.7 | 110.5 / 114.0 | 303 | 599 / 313 |
| bge-m3 | metal | 13.4 / 13.9 | 24.5 / 29.4 | 68.3 / 81.6 | 330 | 808 / 231 |
| bge-m3 | cpu-only-build | 15.8 / 16.6 | 50.3 / 60.5 | 219.7 / 231.3 | 362 | 1030 / 425 |
| qwen3-0.6b | metal | 15.3 / 15.9 | 35.2 / 38.0 | 86.1 / 91.4 | 220 | 816 / 236 |
| qwen3-0.6b | cpu-only-build | 35.2 / 39.2 | 105.3 / 111.3 | 334.5 / 368.5 | 327 | 1182 / 576 |

### G. Bulk: 300 short notes (about 16 words, 22 to 29 tokens each), notes per second

| Model | Config | 1 note per call | 8 per call | 32 per call | time for 300 (best) | est. 3,000 notes |
|---|---|---:|---:|---:|---:|---:|
| granite-97m-r2 | metal | 289 | 1236 | 1521 | 0.2 s | 2 s |
| granite-97m-r2 | cpu-only-build | 395 | 580 | 586 | 0.5 s | 5 s |
| e5-small | metal | 261 | 1280 | 1618 | 0.2 s | 2 s |
| e5-small | cpu-only-build | 377 | 595 | 612 | 0.5 s | 5 s |
| embeddinggemma-2 | metal | 93 | 328 | 315 | 0.9 s | 9 s |
| embeddinggemma-2 | cpu-only-build | 35 | 86 | 82 | 3.5 s | 35 s |
| bge-m3 | metal | 67 | 188 | 198 | 1.5 s | 15 s |
| bge-m3 | cpu-only-build | 48 | 58 | 58 | 5.2 s | 52 s |
| qwen3-0.6b | metal | 69 | 139 | 144 | 2.1 s | 21 s |
| qwen3-0.6b | cpu-only-build | 34 | 37 | 38 | 7.9 s | 79 s |

### H. Quality sanity check (25 pairs), cosine similarity

| Model | match, Spanish note / English query (10) min-median-max | match, paraphrase (5) min-max | unrelated (7) min-max | same-topic near miss (3) min-max | match min minus unrelated max | match min minus near-miss max | right note ranked first (of 15) | Metal vs CPU vector, min cosine |
|---|---|---|---|---|---:|---:|---:|---:|
| granite-97m-r2 | 0.86 - 0.89 - 0.95 | 0.89 - 0.94 | 0.64 - 0.72 | 0.77 - 0.85 | +0.145 | +0.015 | 15 | 0.9998 |
| e5-small | 0.79 - 0.84 - 0.85 | 0.84 - 0.89 | 0.70 - 0.77 | 0.77 - 0.82 | +0.020 | -0.033 | 15 | 0.9999 |
| embeddinggemma-2 | 0.69 - 0.80 - 0.88 | 0.84 - 0.88 | 0.43 - 0.60 | 0.59 - 0.77 | +0.089 | -0.084 | 15 | 0.9999 |
| bge-m3 | 0.62 - 0.72 - 0.78 | 0.72 - 0.79 | 0.29 - 0.36 | 0.35 - 0.61 | +0.254 | +0.005 | 15 | 0.9991 |
| qwen3-0.6b | 0.49 - 0.70 - 0.79 | 0.63 - 0.77 | 0.04 - 0.18 | 0.24 - 0.57 | +0.304 | -0.078 | 15 | 0.9995 |

Top hit over all 25 notes for the 10 queries that should retrieve nothing (min - max), against the lowest true match:

| Model | top hit of a no-answer query | lowest true match |
|---|---|---:|
| granite-97m-r2 | 0.76 - 0.85 | 0.86 |
| e5-small | 0.77 - 0.83 | 0.79 |
| embeddinggemma-2 | 0.61 - 0.77 | 0.69 |
| bge-m3 | 0.45 - 0.61 | 0.62 |
| qwen3-0.6b | 0.25 - 0.57 | 0.49 |

### I. Threads (CPU-only build, model kept loaded, 200-word prompt), p50 ms

| Model | 1 thr | 2 thr | 4 thr | 6 thr | 8 thr | 12 thr |
|---|---:|---:|---:|---:|---:|---:|
| granite-97m-r2 | 100 | 54 | 31 | 22 | 22 | 39 |
| e5-small | 111 | 56 | 30 | 23 | 17 | 25 |
| embeddinggemma-2 | 542 | 284 | 151 | 111 | 112 | 188 |
| bge-m3 | 1018 | 513 | 261 | 183 | 193 | 264 |
| qwen3-0.6b | 1538 | 767 | 390 | 278 | 363 | 612 |

### J. n_ctx (50-word prompt, fresh process), context creation p50 ms and physical footprint MB

| Model | Config | n_ctx 512 | n_ctx 2048 | n_ctx 8192 |
|---|---|---:|---:|---:|
| granite-97m-r2 | metal | 2.5 ms, 214 MB | 4.7 ms, 214 MB | 17.6 ms, 214 MB |
| granite-97m-r2 | cpu-only-build | 1.3 ms, 131 MB | 1.3 ms, 131 MB | 1.3 ms, 132 MB |
| e5-small | metal | 3.6 ms, 219 MB | 3.7 ms, 219 MB | 3.7 ms, 219 MB |
| e5-small | cpu-only-build | 1.3 ms, 126 MB | 1.3 ms, 126 MB | 1.3 ms, 126 MB |
| embeddinggemma-2 | metal | 10.5 ms, 245 MB | 17.9 ms, 245 MB | 58.2 ms, 246 MB |
| embeddinggemma-2 | cpu-only-build | 3.1 ms, 296 MB | 3.1 ms, 297 MB | 3.1 ms, 299 MB |
| bge-m3 | metal | 7.0 ms, 228 MB | 8.4 ms, 227 MB | 18.8 ms, 227 MB |
| bge-m3 | cpu-only-build | 2.4 ms, 417 MB | 2.3 ms, 417 MB | 2.3 ms, 418 MB |
| qwen3-0.6b | metal | 11.7 ms, 236 MB | 28.4 ms, 404 MB | 94.8 ms, 1076 MB |
| qwen3-0.6b | cpu-only-build | 7.1 ms, 564 MB | 18.5 ms, 733 MB | 66.9 ms, 1406 MB |

### K. Freeing before exit (50-word prompt), p50 ms

| Model | Config | time inside the free calls | parent wall with free | parent wall with _exit(0) |
|---|---|---:|---:|---:|
| granite-97m-r2 | metal | 20.0 | 286 | 266 |
| granite-97m-r2 | cpu-only-build | 18.6 | 224 | 207 |
| e5-small | metal | 60.1 | 374 | 306 |
| e5-small | cpu-only-build | 47.0 | 289 | 242 |
| embeddinggemma-2 | metal | 26.0 | 398 | 365 |
| embeddinggemma-2 | cpu-only-build | 26.8 | 383 | 363 |
| bge-m3 | metal | 48.5 | 407 | 343 |
| bge-m3 | cpu-only-build | 46.8 | 461 | 416 |
| qwen3-0.6b | metal | 9.8 | 267 | 249 |
| qwen3-0.6b | cpu-only-build | 14.8 | 426 | 418 |

### L. Where model load goes: vocabulary-only load, and CPU weight repacking (p50 ms)

| Model | vocabulary-only load | full load, Metal | full load, CPU-only | full load, CPU-only, use_extra_bufts=false | CPU fresh total 10w / 200w, default | same, use_extra_bufts=false | CPU footprint MB default / false |
|---|---:|---:|---:|---:|---:|---:|---:|
| granite-97m-r2 | 172 | 182 | 191 | 176 | 203 / 218 | 189 / 212 | 130 / 101 |
| e5-small | 205 | 212 | 220 | 210 | 232 / 251 | 223 / 254 | 125 / 104 |
| embeddinggemma-2 | 240 | 250 | 310 | 250 | 346 / 431 | 295 / 396 | 263 / 131 |
| bge-m3 | 220 | 229 | 365 | 228 | 392 / 559 | 262 / 422 | 416 / 109 |
| qwen3-0.6b | 93 | 124 | 310 | 117 | 361 / 606 | 218 / 391 | 560 / 138 |

Load mode (50-word prompt, fresh process, p50 ms): model load with `LLAMA_LOAD_MODE_AUTO` / `MMAP` / `NONE` (read into memory) / `DIRECT_IO`, and physical footprint for AUTO vs NONE.

| Model | CPU-only load auto / mmap / none / dio | Metal load auto / mmap / none / dio | Metal footprint MB auto vs none |
|---|---|---|---|
| granite-97m-r2 | 188 / 219 / 205 / 227 | 182 / 178 / 187 / 190 | 214 vs 312 |
| e5-small | 225 / 223 / 234 / 238 | 212 / 212 / 224 / 226 | 220 vs 342 |
| embeddinggemma-2 | 311 / 313 / 330 / 327 | 250 / 249 / 272 / 262 | 247 vs 528 |
| bge-m3 | 375 / 395 / 401 / 415 | 229 / 226 / 326 / 318 | 228 vs 824 |
| qwen3-0.6b | 312 / 307 / 334 / 335 | 124 / 125 / 224 / 226 | 232 vs 999 |
