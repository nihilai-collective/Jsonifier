# Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, December 2026*  

---

## Abstract

Since Langdale and Lemire's 2019 paper *Parsing Gigabytes of JSON per Second*, the two-stage SIMD parsing model, a vectorized structural-indexing pass (stage 1) followed by a tape-driven materialization pass (stage 2), has been treated as the canonical architecture for high-performance JSON processing. simdjson, the reference implementation, routes every document through stage 1 unconditionally.

Jsonifier takes a different position: **two-stage parsing is a specialized tool, not a mandatory front door.** When parsing a full document into concrete, reflection-registered C++ types, every structural fact the tape would record is rediscovered anyway during value materialization, so building the tape means touching every byte twice for information used once. Jsonifier therefore parses documents in a single fused pass by default, and keeps its stage-1 + stage-2 machinery for prettifying, minifying, and partial reads that ask for it. Measured with both paths compiled into one binary across the 240 full-parse corpus tests of five AVX2 and NEON builds, skipping the tape wins 113 of the 120 minified documents, with 4 ties, and 103 of the 120 prettified ones, with 3 ties. Partial reading is closer: the fused path skips unwanted members with SIMD, and it wins 138 of 144 sparse tests on AVX2 and 61 of 96 on NEON. On six AVX-512 builds, three on AMD and three on Intel, the fused path wins 239 of 288 full parses and 186 of 288 sparse reads, and the tape keeps 87 of the sparse ones.

This paper describes both halves of that architecture: the single-pass primary path, and Jsonifier's stage-1 implementation, including its per-compiler-tuned step geometry, its fold-expression drain architecture for bitmask-to-index extraction, and its distributed UTF-8 validation strategy. Throughout, it compares both directly with simdjson's current design.

---

## 1. Background: the canonical two-stage model

simdjson's pipeline [1, 2] is well documented. Stage 1 sweeps the input in 64-byte blocks, computing per-block bitmasks: backslashes, odd-length escape terminations, quotes, an in-string range mask derived via carry-less multiplication (prefix XOR), structural characters (`{ } [ ] : ,`), whitespace, and pseudo-structural scalar starts. The surviving bits are converted to byte offsets, the *structural tape*, via a tzcnt/blsr extraction loop. Stage 2 then walks the tape to build a DOM or, in the On Demand API, lazily materializes only the values the caller touches.

The model's strength is that stage 1 is branch-free and data-parallel; its cost is that it is unconditional. Every byte of every document is classified and indexed before a single value is parsed, regardless of whether the caller's access pattern needs the index at all.

## 2. The Jsonifier position: pay for the tape only when the tape pays for you

Jsonifier's primary API parses JSON directly into user-defined structs registered through compile-time reflection (`jsonifier::core<T>`). In that setting the parser already knows, at compile time, the expected shape of the document: which keys exist, their serialized order, their types. The parse loop is a schema-directed walk, not a blind tree construction.

Consider what the structural tape provides: the positions of every brace, bracket, colon, comma, quote, and scalar start. Now consider what a schema-directed single-pass parser does at each of those same positions: it is *already there*, with its iterator parked on that exact byte, consuming it as part of matching a known key literal or delimiting a value. The tape's information is a strict subset of what the fused pass discovers for free in program order. Building it first means that, for a full-document parse in which every value is materialized:

- every byte of the input is loaded twice (once in stage 1, once in stage 2),
- the tape itself is written and re-read (cache traffic proportional to structural density), and
- stage 2's control flow is driven by indirect loads through the index array rather than by a pointer walking linearly through memory the prefetcher already understands.

(We scope the double-load claim deliberately: a two-stage consumer that *skips* content, such as simdjson's On Demand API skipping unrequested fields, does not reload the skipped bytes in its second pass. That is exactly the workload where the tape earns its keep, and why Jsonifier retains a two-stage option for partial reading, measured in §2.6. The accounting above describes the full-materialization case, where nothing is skipped and the tape's information is fully redundant with the walk.)

For full-document parsing into known types, the tape is overhead in principle, and in practice skipping it is faster on nearly every document measured, indented or not, with the exceptions §2.4 names. §2.1 through §2.6 measure both paths in one binary on five AVX2 and NEON builds, and §2.8 on six AVX-512 builds.

**The routing rule is simple: parsing takes the single-pass path unless the caller sets `partialRead`, and prettifying and minifying, which are pure structural transformations, always use stage 1.** §2.4 and §2.6 show where setting `partialRead` pays.

One objection is that Jsonifier's requirement of ahead-of-time registration (`jsonifier::core<T>`) concedes generality that simdjson retains, since simdjson parses arbitrary documents with no such declaration. For truly dynamic workloads (schemas unknown until runtime, exploratory traversal, structural transformation of unknown documents), this is correct, and simdjson's DOM and On Demand models are the appropriate tools; Jsonifier's registration model simply does not address that problem. But for the workload this paper concerns, parsing documents into concrete types the caller has defined, the objection dissolves on inspection, because the schema knowledge exists at compile time in both programs. A simdjson caller materializing a struct writes the schema into their source as a sequence of field accesses in a fixed order chosen at authoring time; that traversal code is a schema declaration in imperative clothing. The difference is legibility: as hand-written traversal the knowledge is opaque to the library, while as a reflection registration it becomes architecture (fused member headers, adaptive order recovery, and the routing rule above). It is the same schema, declared once where the compiler can consume it versus restated per call site where it cannot.

### 2.1 Method: both paths in one binary

Every comparison in §2.2 to §2.7 comes from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) sweep [5] of December 26 and 27, 2026, with Jsonifier [0dbf0aa](https://github.com/nihilai-collective/jsonifier/commit/0dbf0aa), Glaze [ee58258](https://github.com/stephenberry/glaze/commit/ee58258b) and simdjson [7507039](https://github.com/simdjson/simdjson/commit/75070390e) on every build. BenchmarkSuite is at [e9bab72](https://github.com/nihilai-collective/benchmarksuite/commit/e9bab72) on Linux and macOS/Clang and at [0f2e7b7](https://github.com/nihilai-collective/benchmarksuite/commit/0f2e7b7) on Windows and macOS/GCC. The three x86 builds run on an i9-14900KF and the two macOS builds on a virtualized Apple M1. The harness registers both Jsonifier paths in the same binary. "jsonifier" is the default fused single-pass path, which the harness calls scalar structural iteration. "jsonifier (two-stage)" makes exactly the same `parseJson` call with `partialRead` set, which routes it through stage 1 and then stage 2. The sweep registers the two-stage path on the corpus tests of each build but not on the five POD-type tests, so the fused-against-two-stage comparisons below cover corpus documents only. "simdjson (ondemand)" is the reference for §2.2 to §2.4 and §2.6. Glaze runs in the same sweep and appears here only in the validation test of §2.7, and `simdjson (reflection)`, simdjson 5's C++26 static-reflection reader, gets its own comparison in §2.5. Because the two Jsonifier paths are compiled together, run back to back on each test, and ranked against each other by the same statistics, the only thing that differs between them is the path.

All libraries parse fully into the target data structures and perform UTF-8 validation. Every test runs twice. In the freshly allocated run, every iteration constructs a new object to parse into and destroys it again inside the timed region, so allocation and deallocation are part of each measurement. In the reused run, labelled "(Reused)" in the sweep, the object is created once and held across iterations; it is cleared, keeping its capacity, outside the timed region before each iteration, so only the parse itself is measured. Parser instances are reused in both. §2.2, §2.3, §2.5 and §2.6 give both runs; the discussion in §2.4 quotes the freshly allocated run unless it says otherwise. Each build runs 53 freshly allocated full-parse tests: five POD-type tests (arrays of a single value type: Bool, Double, Int64, String, Uint64), twelve corpus documents in minified and prettified form, and "Small" cut-down copies of the same twelve documents (at most 5 KiB minified) in both forms, which weigh per-call overhead more heavily than the full-size documents. The reused run keeps only String of the POD-type tests, for 49. All libraries receive keys in document order. The sweep also runs a sparse, partial-reading version of all 48 corpus tests, which §2.6 covers, and a validation-only test, which §2.7 covers.

Sampling is adaptive. Iterations start at 100 and double each epoch, and sampling does not stop early: epochs continue until 5 seconds have elapsed or the iteration cap of 100,000 is reached. Every epoch after the first is scored by its relative standard error plus its epoch-over-epoch mean shift, and the lowest-scoring epoch is kept as the result. A result counts as converged only if that epoch has RSE below 5% and mean shift below 2.5%, and non-converged results stay in the rankings and tallies, marked n/c in the tables. Most of them are on the virtualized M1: of the 265 freshly allocated full-parse rows, 30 on macOS/GCC, 18 on macOS/Clang, 2 on Windows/MSVC and 1 on Linux/GCC contain a non-converged result, and of the 245 reused rows, 31 on macOS/GCC and 14 on macOS/Clang. Ties are declared by Welch's t-test on the kept epoch (two-sided, p < 0.05), and every verdict in this paper is a pairwise test between the two libraries or paths named in its column. Keeping the quietest epoch raises absolute throughput somewhat, identically for every library, and resolves small differences as wins or losses more often than a first-to-converge rule would, which is why ties are rare.

The macOS builds and the AVX-512 builds of §2.8 come from a CI workflow.

### 2.2 Fused against two-stage

Ranked head to head on the 240 corpus tests, the fused path wins 216, 7 are statistical ties, and the two-stage path wins 17:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 41 | 2 | 5 | 46 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 47 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 41 | 4 | 3 | 20 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 44 | 1 | 3 | 31 of 48 |
| **Aggregate** | **216** | **7** | **17** | **192 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 11 / 1 / 0 | 24 / 0 / 0 | 22 / 1 / 1 |
| Prettified corpus documents | 9 / 1 / 2 | 22 / 0 / 2 | 23 / 1 / 0 |
| Small minified documents | 12 / 0 / 0 | 24 / 0 / 0 | 20 / 2 / 2 |
| Small prettified documents | 9 / 0 / 3 | 20 / 0 / 4 | 20 / 1 / 3 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 52 / 1 / 0 | 52 / 1 / 0 |
| macOS / Clang 23.1 (Apple M1, NEON) | 53 / 0 / 0 | 52 / 0 / 1 |
| **Aggregate** | **264 / 1 / 0** | **263 / 1 / 1** |

**Reused objects.** With the target object held across iterations:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 42 | 2 | 4 | 48 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 39 | 4 | 5 | 17 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 43 | 3 | 2 | 35 of 48 |
| **Aggregate** | **214** | **9** | **17** | **196 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 12 / 0 / 0 | 24 / 0 / 0 | 20 / 3 / 1 |
| Prettified corpus documents | 9 / 1 / 2 | 22 / 0 / 2 | 21 / 1 / 2 |
| Small minified documents | 12 / 0 / 0 | 24 / 0 / 0 | 21 / 2 / 1 |
| Small prettified documents | 9 / 1 / 2 | 20 / 0 / 4 | 20 / 1 / 3 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 48 / 1 / 0 | 47 / 1 / 1 |
| macOS / Clang 23.1 (Apple M1, NEON) | 47 / 2 / 0 | 47 / 2 / 0 |
| **Aggregate** | **242 / 3 / 0** | **241 / 3 / 1** |

With objects reused, across the 240 corpus tests the fused path wins 214, ties 9 and loses 17 to the two-stage path. On x86 it wins all 72 minified documents and 60 of the 72 prettified ones, with 2 ties. On the M1 it wins 41 of 48 minified and 41 of 48 prettified. Against simdjson, the faster Jsonifier path wins 242 of 245 and ties 3; the fused path alone wins 241, ties 3 and loses 1, prettified Apache Builds Small on macOS/GCC.

### 2.3 Per-test results

Throughput is in MiB/s. "Faster Jsonifier path" is the Welch's t-test verdict between the two Jsonifier paths, "Best Jsonifier path vs simdjson" is the verdict for whichever of the two has the higher throughput. Ratios here and in §2.4 are computed from unrounded throughput, so one recomputed from the rounded columns can differ in the last digit.

#### Freshly allocated objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,578 | n/a | 454 | n/a | n/a | Win |
| Double (POD) | 1,073 | n/a | 359 | n/a | n/a | Win |
| Int64 (POD) | 1,789 | n/a | 398 | n/a | n/a | Win |
| String (POD) | 904 | n/a | 582 | n/a | n/a | Win |
| Uint64 (POD) | 1,766 | n/a | 359 | n/a | n/a | Win |
| Apache Builds (minified) | 980 | 831 (n/c) | 750 | 1.18× | Fused | Win |
| Apache Builds (prettified) | 1,273 | 1,063 | 986 | 1.20× | Fused | Win |
| Canada (minified) | 653 | 650 | 436 | 1.00× | Tie | Win |
| Canada (prettified) | 1,415 | 1,425 | 966 | 0.99× | Tie | Win |
| CitmCatalog (minified) | 1,619 | 1,196 | 639 | 1.35× | Fused | Win |
| CitmCatalog (prettified) | 2,732 | 2,506 | 1,352 | 1.09× | Fused | Win |
| Discord (minified) | 1,408 | 1,072 | 762 | 1.31× | Fused | Win |
| Discord (prettified) | 1,664 | 1,470 | 1,116 | 1.13× | Fused | Win |
| Github Events (minified) | 1,161 | 996 | 709 | 1.17× | Fused | Win |
| Github Events (prettified) | 1,305 | 1,106 | 841 | 1.18× | Fused | Win |
| Google Maps Response (minified) | 1,625 | 1,174 | 592 | 1.38× | Fused | Win |
| Google Maps Response (prettified) | 2,697 | 2,280 | 1,206 | 1.18× | Fused | Win |
| Instruments (minified) | 2,193 | 1,467 | 885 | 1.49× | Fused | Win |
| Instruments (prettified) | 2,846 | 2,299 | 1,467 | 1.24× | Fused | Win |
| Marine IK (minified) | 696 | 607 | 369 | 1.15× | Fused | Win |
| Marine IK (prettified) | 1,859 | 2,138 | 1,326 | 0.87× | Two-stage | Win |
| Mesh (minified) | 1,262 | 1,091 | 857 | 1.16× | Fused | Win |
| Mesh (prettified) | 1,518 | 1,723 | 1,340 | 0.88× | Two-stage | Win |
| Semantic Scholar (minified) | 906 (n/c) | 774 | 701 | 1.17× | Fused | Win |
| Semantic Scholar (prettified) | 1,025 | 888 | 822 | 1.15× | Fused | Win |
| Twitter (minified) | 1,512 | 1,178 | 949 | 1.28× | Fused | Win |
| Twitter (prettified) | 1,712 | 1,505 | 1,228 | 1.14× | Fused | Win |
| Update Center (minified) | 806 | 672 | 583 | 1.20× | Fused | Win |
| Update Center (prettified) | 972 | 848 | 778 | 1.15× | Fused | Win |
| Apache Builds Small (minified) | 1,508 | 1,202 | 816 | 1.25× | Fused | Win |
| Apache Builds Small (prettified) | 1,617 | 1,435 | 1,044 | 1.13× | Fused | Win |
| Canada Small (minified) | 621 | 593 | 369 | 1.05× | Fused | Win |
| Canada Small (prettified) | 1,328 | 1,394 | 841 | 0.95× | Two-stage | Win |
| CitmCatalog Small (minified) | 879 | 717 | 534 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 1,311 | 1,228 | 921 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,332 | 1,006 | 708 | 1.32× | Fused | Win |
| Discord Small (prettified) | 1,521 | 1,344 | 938 | 1.13× | Fused | Win |
| Github Events Small (minified) | 1,120 | 895 | 663 | 1.25× | Fused | Win |
| Github Events Small (prettified) | 1,250 | 1,103 | 850 | 1.13× | Fused | Win |
| Google Maps Response Small (minified) | 1,439 | 1,046 | 607 | 1.38× | Fused | Win |
| Google Maps Response Small (prettified) | 2,465 | 2,011 | 1,232 | 1.23× | Fused | Win |
| Instruments Small (minified) | 2,222 | 1,379 | 829 | 1.61× | Fused | Win |
| Instruments Small (prettified) | 2,650 | 2,214 | 1,355 | 1.20× | Fused | Win |
| Marine IK Small (minified) | 543 | 455 | 307 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 1,502 | 1,686 | 1,154 | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 736 | 645 | 282 | 1.14× | Fused | Win |
| Mesh Small (prettified) | 999 | 1,108 | 485 | 0.90× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,546 | 1,289 | 946 | 1.20× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,719 | 1,472 | 1,137 | 1.17× | Fused | Win |
| Twitter Small (minified) | 1,733 | 1,330 | 1,268 | 1.30× | Fused | Win |
| Twitter Small (prettified) | 1,790 | 1,622 | 1,657 | 1.10× | Fused | Win |
| Update Center Small (minified) | 1,534 | 1,285 | 1,221 | 1.19× | Fused | Win |
| Update Center Small (prettified) | 1,544 | 1,400 | 1,409 | 1.10× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 4,100 | n/a | 628 | n/a | n/a | Win |
| Double (POD) | 1,390 | n/a | 457 | n/a | n/a | Win |
| Int64 (POD) | 2,051 | n/a | 403 | n/a | n/a | Win |
| String (POD) | 1,497 | n/a | 1,073 | n/a | n/a | Win |
| Uint64 (POD) | 2,225 | n/a | 398 | n/a | n/a | Win |
| Apache Builds (minified) | 1,878 | 1,359 | 1,431 | 1.38× | Fused | Win |
| Apache Builds (prettified) | 2,218 | 1,594 | 1,853 | 1.39× | Fused | Win |
| Canada (minified) | 1,058 | 985 | 824 | 1.07× | Fused | Win |
| Canada (prettified) | 2,178 | 2,087 | 1,786 | 1.04× | Fused | Win |
| CitmCatalog (minified) | 2,184 | 1,628 | 1,353 | 1.34× | Fused | Win |
| CitmCatalog (prettified) | 3,710 | 3,227 | 2,867 | 1.15× | Fused | Win |
| Discord (minified) | 2,410 | 1,790 | 1,496 | 1.35× | Fused | Win |
| Discord (prettified) | 3,014 | 2,436 | 2,137 | 1.24× | Fused | Win |
| Github Events (minified) | 2,129 | 1,712 | 1,738 | 1.24× | Fused | Win |
| Github Events (prettified) | 2,374 | 1,993 | 2,055 | 1.19× | Fused | Win |
| Google Maps Response (minified) | 2,741 | 1,681 | 1,355 | 1.63× | Fused | Win |
| Google Maps Response (prettified) | 4,014 | 3,014 | 2,694 | 1.33× | Fused | Win |
| Instruments (minified) | 2,488 | 2,032 | 1,787 | 1.22× | Fused | Win |
| Instruments (prettified) | 3,738 | 3,146 | 2,875 | 1.19× | Fused | Win |
| Marine IK (minified) | 886 | 769 | 609 | 1.15× | Fused | Win |
| Marine IK (prettified) | 2,570 | 2,657 | 2,237 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,626 | 1,376 | 1,125 | 1.18× | Fused | Win |
| Mesh (prettified) | 2,209 | 2,175 | 1,851 | 1.02× | Fused | Win |
| Semantic Scholar (minified) | 1,707 | 1,360 | 1,323 | 1.25× | Fused | Win |
| Semantic Scholar (prettified) | 1,926 | 1,505 | 1,539 | 1.28× | Fused | Win |
| Twitter (minified) | 2,080 | 1,743 | 1,683 | 1.19× | Fused | Win |
| Twitter (prettified) | 2,614 | 2,165 | 2,202 | 1.21× | Fused | Win |
| Update Center (minified) | 1,278 | 946 | 920 | 1.35× | Fused | Win |
| Update Center (prettified) | 1,491 | 1,166 | 1,205 | 1.28× | Fused | Win |
| Apache Builds Small (minified) | 3,107 | 2,023 | 1,808 | 1.54× | Fused | Win |
| Apache Builds Small (prettified) | 3,248 | 2,369 | 2,306 | 1.37× | Fused | Win |
| Canada Small (minified) | 1,072 | 972 | 792 | 1.10× | Fused | Win |
| Canada Small (prettified) | 2,223 | 2,116 | 1,790 | 1.05× | Fused | Win |
| CitmCatalog Small (minified) | 1,709 | 1,328 | 1,204 | 1.29× | Fused | Win |
| CitmCatalog Small (prettified) | 2,472 | 2,213 | 2,066 | 1.12× | Fused | Win |
| Discord Small (minified) | 2,302 | 1,753 | 1,476 | 1.31× | Fused | Win |
| Discord Small (prettified) | 2,743 | 2,290 | 1,963 | 1.20× | Fused | Win |
| Github Events Small (minified) | 2,271 | 1,727 | 1,808 | 1.32× | Fused | Win |
| Github Events Small (prettified) | 2,692 | 2,113 | 2,241 | 1.27× | Fused | Win |
| Google Maps Response Small (minified) | 2,611 | 1,608 | 1,383 | 1.62× | Fused | Win |
| Google Maps Response Small (prettified) | 3,996 | 2,879 | 2,655 | 1.39× | Fused | Win |
| Instruments Small (minified) | 2,586 | 2,040 | 1,638 | 1.27× | Fused | Win |
| Instruments Small (prettified) | 3,872 | 3,136 | 2,652 | 1.23× | Fused | Win |
| Marine IK Small (minified) | 1,000 | 823 | 598 | 1.22× | Fused | Win |
| Marine IK Small (prettified) | 2,506 | 2,928 | 2,192 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 1,113 | 1,016 | 755 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 1,650 | 1,682 | 1,296 | 0.98× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,832 | 2,128 | 1,928 | 1.33× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,123 | 2,480 | 2,357 | 1.26× | Fused | Win |
| Twitter Small (minified) | 2,817 | 2,253 | 2,248 | 1.25× | Fused | Win |
| Twitter Small (prettified) | 3,450 | 2,750 | 2,835 | 1.25× | Fused | Win |
| Update Center Small (minified) | 3,700 | 2,416 | 2,718 | 1.53× | Fused | Win |
| Update Center Small (prettified) | 3,775 | 2,716 | 3,180 | 1.39× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 4,618 | n/a | 552 | n/a | n/a | Win |
| Double (POD) | 1,238 | n/a | 472 | n/a | n/a | Win |
| Int64 (POD) | 2,243 | n/a | 415 | n/a | n/a | Win |
| String (POD) | 1,464 | n/a | 898 | n/a | n/a | Win |
| Uint64 (POD) | 2,691 | n/a | 391 | n/a | n/a | Win |
| Apache Builds (minified) | 1,917 | 1,447 | 1,375 | 1.33× | Fused | Win |
| Apache Builds (prettified) | 2,328 | 1,724 | 1,761 | 1.35× | Fused | Win |
| Canada (minified) | 1,117 | 1,016 | 848 | 1.10× | Fused | Win |
| Canada (prettified) | 2,342 | 2,197 | 1,901 | 1.07× | Fused | Win |
| CitmCatalog (minified) | 2,630 | 1,889 | 1,445 | 1.39× | Fused | Win |
| CitmCatalog (prettified) | 4,186 | 3,789 | 2,995 | 1.10× | Fused | Win |
| Discord (minified) | 2,791 | 1,914 | 1,470 | 1.46× | Fused | Win |
| Discord (prettified) | 3,371 | 2,669 | 2,161 | 1.26× | Fused | Win |
| Github Events (minified) | 2,221 | 1,730 | 1,683 | 1.28× | Fused | Win |
| Github Events (prettified) | 2,441 | 1,885 | 1,966 | 1.29× | Fused | Win |
| Google Maps Response (minified) | 3,017 | 1,788 | 1,275 | 1.69× | Fused | Win |
| Google Maps Response (prettified) | 4,576 | 3,209 | 2,541 | 1.43× | Fused | Win |
| Instruments (minified) | 2,921 | 2,290 | 1,562 | 1.28× | Fused | Win |
| Instruments (prettified) | 4,054 | 3,481 | 2,577 | 1.16× | Fused | Win |
| Marine IK (minified) | 903 | 758 | 608 | 1.19× | Fused | Win |
| Marine IK (prettified) | 2,659 | 2,679 | 2,220 | 0.99× | Two-stage | Win |
| Mesh (minified) | 1,629 | 1,326 | 1,145 | 1.23× | Fused | Win |
| Mesh (prettified) | 2,253 | 2,084 | 1,827 | 1.08× | Fused | Win |
| Semantic Scholar (minified) | 1,763 | 1,339 | 1,299 | 1.32× | Fused | Win |
| Semantic Scholar (prettified) | 1,914 | 1,508 (n/c) | 1,514 | 1.27× | Fused | Win |
| Twitter (minified) | 2,154 | 1,720 | 1,472 | 1.25× | Fused | Win |
| Twitter (prettified) | 2,533 | 2,160 | 1,921 | 1.17× | Fused | Win |
| Update Center (minified) | 1,266 | 921 | 897 | 1.37× | Fused | Win |
| Update Center (prettified) | 1,466 | 1,126 | 1,167 | 1.30× | Fused | Win |
| Apache Builds Small (minified) | 3,337 | 2,141 | 1,752 | 1.56× | Fused | Win |
| Apache Builds Small (prettified) | 3,382 | 2,375 | 2,261 | 1.42× | Fused | Win |
| Canada Small (minified) | 1,098 | 955 | 814 | 1.15× | Fused | Win |
| Canada Small (prettified) | 2,209 | 2,089 | 1,841 | 1.06× | Fused | Win |
| CitmCatalog Small (minified) | 2,019 | 1,507 | 1,237 | 1.34× | Fused | Win |
| CitmCatalog Small (prettified) | 2,728 | 2,441 | 2,125 | 1.12× | Fused | Win |
| Discord Small (minified) | 2,568 | 1,808 | 1,364 | 1.42× | Fused | Win |
| Discord Small (prettified) | 2,793 | 2,225 | 1,862 | 1.26× | Fused | Win |
| Github Events Small (minified) | 2,515 | 1,819 | 1,868 | 1.38× | Fused | Win |
| Github Events Small (prettified) | 2,790 | 2,106 | 2,276 | 1.32× | Fused | Win |
| Google Maps Response Small (minified) | 2,887 | 1,697 | 1,240 | 1.70× | Fused | Win |
| Google Maps Response Small (prettified) | 4,377 | 3,021 | 2,508 | 1.45× | Fused | Win |
| Instruments Small (minified) | 3,182 | 2,308 | 1,518 | 1.38× | Fused | Win |
| Instruments Small (prettified) | 4,088 | 3,477 | 2,484 | 1.18× | Fused | Win |
| Marine IK Small (minified) | 949 | 829 | 592 | 1.14× | Fused | Win |
| Marine IK Small (prettified) | 2,713 | 2,842 | 2,103 | 0.95× | Two-stage | Win |
| Mesh Small (minified) | 1,186 | 989 | 717 | 1.20× | Fused | Win |
| Mesh Small (prettified) | 1,556 | 1,639 | 1,246 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,065 | 2,092 | 1,831 | 1.47× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,149 | 2,342 | 2,223 | 1.34× | Fused | Win |
| Twitter Small (minified) | 3,169 | 2,270 | 1,948 | 1.40× | Fused | Win |
| Twitter Small (prettified) | 3,232 | 2,643 | 2,541 | 1.22× | Fused | Win |
| Update Center Small (minified) | 3,854 | 2,463 | 2,633 | 1.56× | Fused | Win |
| Update Center Small (prettified) | 3,861 | 2,563 | 2,925 | 1.51× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,270 (n/c) | n/a | 437 (n/c) | n/a | n/a | Win |
| Double (POD) | 772 (n/c) | n/a | 270 | n/a | n/a | Win |
| Int64 (POD) | 1,425 | n/a | 274 | n/a | n/a | Win |
| String (POD) | 1,060 | n/a | 506 | n/a | n/a | Win |
| Uint64 (POD) | 1,619 | n/a | 261 | n/a | n/a | Win |
| Apache Builds (minified) | 963 | 808 | 669 | 1.19× | Fused | Win |
| Apache Builds (prettified) | 1,123 | 1,028 | 811 | 1.09× | Fused | Win |
| Canada (minified) | 512 | 480 (n/c) | 378 | 1.07× | Fused | Win |
| Canada (prettified) | 1,135 | 1,063 | 902 | 1.07× | Fused | Win |
| CitmCatalog (minified) | 1,444 (n/c) | 1,005 | 854 | 1.44× | Fused | Win |
| CitmCatalog (prettified) | 2,398 | 1,964 | 1,587 | 1.22× | Fused | Win |
| Discord (minified) | 1,211 | 874 | 807 | 1.39× | Fused | Win |
| Discord (prettified) | 1,791 (n/c) | 1,550 (n/c) | 1,077 (n/c) | 1.16× | Fused | Win |
| Github Events (minified) | 1,125 | 1,064 | 968 | 1.06× | Fused | Win |
| Github Events (prettified) | 994 (n/c) | 1,036 (n/c) | 907 (n/c) | 0.96× | Tie | Tie |
| Google Maps Response (minified) | 984 | 703 | 529 (n/c) | 1.40× | Fused | Win |
| Google Maps Response (prettified) | 1,879 | 1,750 | 808 | 1.07× | Fused | Win |
| Instruments (minified) | 1,729 | 1,325 (n/c) | 934 | 1.30× | Fused | Win |
| Instruments (prettified) | 2,442 | 2,001 | 1,352 | 1.22× | Fused | Win |
| Marine IK (minified) | 602 | 510 | 413 | 1.18× | Fused | Win |
| Marine IK (prettified) | 1,897 | 1,738 | 1,415 | 1.09× | Fused | Win |
| Mesh (minified) | 945 (n/c) | 762 (n/c) | 655 | 1.24× | Fused | Win |
| Mesh (prettified) | 1,413 | 1,266 | 976 | 1.12× | Fused | Win |
| Semantic Scholar (minified) | 957 (n/c) | 834 (n/c) | 696 | 1.15× | Fused | Win |
| Semantic Scholar (prettified) | 1,042 (n/c) | 866 | 816 (n/c) | 1.20× | Fused | Win |
| Twitter (minified) | 1,499 | 1,278 | 954 (n/c) | 1.17× | Fused | Win |
| Twitter (prettified) | 1,853 | 1,541 | 1,158 (n/c) | 1.20× | Fused | Win |
| Update Center (minified) | 878 (n/c) | 712 (n/c) | 502 (n/c) | 1.23× | Fused | Win |
| Update Center (prettified) | 1,126 | 910 | 750 | 1.24× | Fused | Win |
| Apache Builds Small (minified) | 1,399 | 1,104 (n/c) | 866 | 1.27× | Fused | Win |
| Apache Builds Small (prettified) | 1,531 | 1,375 (n/c) | 907 | 1.11× | Fused | Win |
| Canada Small (minified) | 576 | 592 | 415 | 0.97× | Two-stage | Win |
| Canada Small (prettified) | 1,248 (n/c) | 1,180 (n/c) | 935 | 1.06× | Fused | Win |
| CitmCatalog Small (minified) | 1,043 | 917 | 681 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 1,297 (n/c) | 1,493 | 1,108 (n/c) | 0.87× | Two-stage | Win |
| Discord Small (minified) | 1,376 (n/c) | 745 (n/c) | 707 | 1.85× | Fused | Win |
| Discord Small (prettified) | 1,856 | 1,052 (n/c) | 893 | 1.76× | Fused | Win |
| Github Events Small (minified) | 1,044 (n/c) | 1,105 | 944 | 0.95× | Tie | Win |
| Github Events Small (prettified) | 1,509 | 1,289 | 1,166 | 1.17× | Fused | Win |
| Google Maps Response Small (minified) | 1,008 | 918 | 652 (n/c) | 1.10× | Fused | Win |
| Google Maps Response Small (prettified) | 2,209 (n/c) | 1,904 | 1,177 | 1.16× | Fused | Win |
| Instruments Small (minified) | 1,900 (n/c) | 1,348 (n/c) | 873 (n/c) | 1.41× | Fused | Win |
| Instruments Small (prettified) | 2,821 (n/c) | 725 (n/c) | 1,544 | 3.89× | Fused | Win |
| Marine IK Small (minified) | 552 | 466 (n/c) | 330 | 1.19× | Fused | Win |
| Marine IK Small (prettified) | 1,512 | 1,403 | 973 | 1.08× | Fused | Win |
| Mesh Small (minified) | 720 | 573 | 419 | 1.26× | Fused | Win |
| Mesh Small (prettified) | 1,005 | 1,030 | 647 | 0.98× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,587 | 1,378 (n/c) | 1,111 | 1.15× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,640 | 1,548 | 1,221 | 1.06× | Tie | Win |
| Twitter Small (minified) | 1,743 (n/c) | 1,672 | 1,113 | 1.04× | Tie | Win |
| Twitter Small (prettified) | 2,545 | 2,017 | 1,587 | 1.26× | Fused | Win |
| Update Center Small (minified) | 1,909 | 1,566 (n/c) | 1,418 | 1.22× | Fused | Win |
| Update Center Small (prettified) | 1,871 | 1,669 (n/c) | 1,540 (n/c) | 1.12× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 978 | n/a | 301 | n/a | n/a | Win |
| Double (POD) | 931 | n/a | 230 (n/c) | n/a | n/a | Win |
| Int64 (POD) | 1,464 | n/a | 319 | n/a | n/a | Win |
| String (POD) | 1,018 | n/a | 555 | n/a | n/a | Win |
| Uint64 (POD) | 1,364 | n/a | 267 | n/a | n/a | Win |
| Apache Builds (minified) | 1,116 | 1,011 | 904 | 1.10× | Fused | Win |
| Apache Builds (prettified) | 1,444 | 924 | 974 (n/c) | 1.56× | Fused | Win |
| Canada (minified) | 526 (n/c) | 563 (n/c) | 368 | 0.93× | Tie | Win |
| Canada (prettified) | 1,301 | 1,114 (n/c) | 827 | 1.17× | Fused | Win |
| CitmCatalog (minified) | 1,457 | 1,151 | 589 (n/c) | 1.27× | Fused | Win |
| CitmCatalog (prettified) | 2,613 | 1,874 (n/c) | 1,178 (n/c) | 1.39× | Fused | Win |
| Discord (minified) | 2,132 (n/c) | 1,426 | 1,127 | 1.50× | Fused | Win |
| Discord (prettified) | 2,359 (n/c) | 1,868 | 1,339 | 1.26× | Fused | Win |
| Github Events (minified) | 1,637 | 1,331 (n/c) | 1,278 | 1.23× | Fused | Win |
| Github Events (prettified) | 1,590 | 1,498 | 1,531 | 1.06× | Fused | Win |
| Google Maps Response (minified) | 1,534 | 1,094 (n/c) | 904 | 1.40× | Fused | Win |
| Google Maps Response (prettified) | 2,537 | 1,818 | 1,741 | 1.40× | Fused | Win |
| Instruments (minified) | 2,104 | 1,340 | 1,122 | 1.57× | Fused | Win |
| Instruments (prettified) | 3,020 | 1,817 | 1,577 | 1.66× | Fused | Win |
| Marine IK (minified) | 610 | 477 | 362 (n/c) | 1.28× | Fused | Win |
| Marine IK (prettified) | 1,772 (n/c) | 1,680 (n/c) | 1,173 | 1.05× | Fused | Win |
| Mesh (minified) | 1,029 | 875 | 699 | 1.18× | Fused | Win |
| Mesh (prettified) | 1,484 | 1,394 | 958 (n/c) | 1.06× | Fused | Win |
| Semantic Scholar (minified) | 985 (n/c) | 1,052 (n/c) | 735 (n/c) | 0.94× | Two-stage | Win |
| Semantic Scholar (prettified) | 1,255 (n/c) | 1,042 | 956 (n/c) | 1.21× | Fused | Win |
| Twitter (minified) | 1,863 | 1,601 | 1,361 | 1.16× | Fused | Win |
| Twitter (prettified) | 2,330 | 1,767 | 1,609 | 1.32× | Fused | Win |
| Update Center (minified) | 877 (n/c) | 669 (n/c) | 702 | 1.31× | Fused | Win |
| Update Center (prettified) | 1,228 (n/c) | 1,060 | 1,001 (n/c) | 1.16× | Fused | Win |
| Apache Builds Small (minified) | 1,388 | 1,259 | 1,116 | 1.10× | Fused | Win |
| Apache Builds Small (prettified) | 1,738 | 1,465 | 1,393 | 1.19× | Fused | Win |
| Canada Small (minified) | 617 | 645 | 401 | 0.96× | Two-stage | Win |
| Canada Small (prettified) | 1,462 | 1,376 | 964 | 1.06× | Fused | Win |
| CitmCatalog Small (minified) | 910 | 744 | 571 | 1.22× | Fused | Win |
| CitmCatalog Small (prettified) | 1,365 | 1,231 | 1,260 | 1.11× | Fused | Win |
| Discord Small (minified) | 1,628 | 1,534 | 956 | 1.06× | Fused | Win |
| Discord Small (prettified) | 2,388 | 1,883 | 1,425 | 1.27× | Fused | Win |
| Github Events Small (minified) | 1,400 | 1,160 | 1,081 (n/c) | 1.21× | Fused | Win |
| Github Events Small (prettified) | 1,756 | 1,442 | 1,452 | 1.22× | Fused | Win |
| Google Maps Response Small (minified) | 1,575 | 1,176 | 886 | 1.34× | Fused | Win |
| Google Maps Response Small (prettified) | 2,226 | 1,708 | 1,531 | 1.30× | Fused | Win |
| Instruments Small (minified) | 2,397 | 1,611 | 1,027 | 1.49× | Fused | Win |
| Instruments Small (prettified) | 3,119 | 2,201 | 1,673 | 1.42× | Fused | Win |
| Marine IK Small (minified) | 673 | 551 | 329 | 1.22× | Fused | Win |
| Marine IK Small (prettified) | 1,995 | 1,907 | 1,203 | 1.05× | Fused | Win |
| Mesh Small (minified) | 712 | 676 | 447 | 1.05× | Fused | Win |
| Mesh Small (prettified) | 1,100 | 1,047 | 724 | 1.05× | Fused | Win |
| Semantic Scholar Small (minified) | 1,608 | 1,303 | 1,173 | 1.23× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,861 | 1,613 | 1,482 | 1.15× | Fused | Win |
| Twitter Small (minified) | 2,131 | 1,615 | 1,465 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 2,481 | 1,911 | 1,685 | 1.30× | Fused | Win |
| Update Center Small (minified) | 1,906 | 1,564 | 1,456 | 1.22× | Fused | Win |
| Update Center Small (prettified) | 1,135 | 1,608 | 1,507 | 0.71× | Two-stage | Win |

#### Reused objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,346 | n/a | 673 | n/a | n/a | Win |
| Apache Builds (minified) | 1,708 | 1,271 | 1,103 | 1.34× | Fused | Win |
| Apache Builds (prettified) | 2,036 | 1,534 | 1,430 | 1.33× | Fused | Win |
| Canada (minified) | 782 | 769 | 485 | 1.02× | Fused | Win |
| Canada (prettified) | 1,639 | 1,669 | 1,088 | 0.98× | Tie | Win |
| CitmCatalog (minified) | 1,934 | 1,376 | 707 | 1.41× | Fused | Win |
| CitmCatalog (prettified) | 3,141 | 2,877 | 1,486 | 1.09× | Fused | Win |
| Discord (minified) | 2,247 | 1,504 | 1,016 | 1.49× | Fused | Win |
| Discord (prettified) | 2,363 | 2,028 | 1,464 | 1.17× | Fused | Win |
| Github Events (minified) | 1,875 | 1,452 | 951 | 1.29× | Fused | Win |
| Github Events (prettified) | 1,894 | 1,675 | 1,114 | 1.13× | Fused | Win |
| Google Maps Response (minified) | 1,996 | 1,313 | 610 | 1.52× | Fused | Win |
| Google Maps Response (prettified) | 3,070 | 2,472 | 1,357 | 1.24× | Fused | Win |
| Instruments (minified) | 2,957 | 1,747 | 1,007 | 1.69× | Fused | Win |
| Instruments (prettified) | 3,455 | 2,713 | 1,639 | 1.27× | Fused | Win |
| Marine IK (minified) | 786 | 664 | 386 | 1.18× | Fused | Win |
| Marine IK (prettified) | 2,001 | 2,360 | 1,432 | 0.85× | Two-stage | Win |
| Mesh (minified) | 1,360 | 1,156 | 996 | 1.18× | Fused | Win |
| Mesh (prettified) | 1,599 | 1,796 | 1,560 | 0.89× | Two-stage | Win |
| Semantic Scholar (minified) | 1,489 | 1,176 | 1,014 | 1.27× | Fused | Win |
| Semantic Scholar (prettified) | 1,635 | 1,332 | 1,203 | 1.23× | Fused | Win |
| Twitter (minified) | 2,354 | 1,669 | 1,280 | 1.41× | Fused | Win |
| Twitter (prettified) | 2,440 | 2,077 | 1,625 | 1.17× | Fused | Win |
| Update Center (minified) | 1,009 | 813 | 725 | 1.24× | Fused | Win |
| Update Center (prettified) | 1,211 | 1,026 | 953 | 1.18× | Fused | Win |
| Apache Builds Small (minified) | 2,198 | 1,660 | 1,301 | 1.32× | Fused | Win |
| Apache Builds Small (prettified) | 2,421 | 1,916 | 1,608 | 1.26× | Fused | Win |
| Canada Small (minified) | 792 | 771 | 407 | 1.03× | Fused | Win |
| Canada Small (prettified) | 1,670 | 1,664 | 948 | 1.00× | Tie | Win |
| CitmCatalog Small (minified) | 1,208 | 921 | 680 | 1.31× | Fused | Win |
| CitmCatalog Small (prettified) | 1,728 | 1,605 | 1,208 | 1.08× | Fused | Win |
| Discord Small (minified) | 2,096 | 1,432 | 1,030 | 1.46× | Fused | Win |
| Discord Small (prettified) | 2,149 | 1,752 | 1,352 | 1.23× | Fused | Win |
| Github Events Small (minified) | 1,620 | 1,235 | 895 | 1.31× | Fused | Win |
| Github Events Small (prettified) | 1,792 | 1,423 | 1,113 | 1.26× | Fused | Win |
| Google Maps Response Small (minified) | 1,838 | 1,221 | 685 | 1.51× | Fused | Win |
| Google Maps Response Small (prettified) | 2,860 | 2,316 | 1,376 | 1.23× | Fused | Win |
| Instruments Small (minified) | 2,679 | 1,552 | 986 | 1.73× | Fused | Win |
| Instruments Small (prettified) | 2,954 | 2,478 | 1,579 | 1.19× | Fused | Win |
| Marine IK Small (minified) | 696 | 557 | 344 | 1.25× | Fused | Win |
| Marine IK Small (prettified) | 1,771 | 2,024 | 1,308 | 0.88× | Two-stage | Win |
| Mesh Small (minified) | 921 | 817 | 676 | 1.13× | Fused | Win |
| Mesh Small (prettified) | 1,227 | 1,358 | 1,159 | 0.90× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,989 | 1,492 | 1,211 | 1.33× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,091 | 1,757 | 1,472 | 1.19× | Fused | Win |
| Twitter Small (minified) | 2,503 | 1,766 | 1,537 | 1.42× | Fused | Win |
| Twitter Small (prettified) | 2,357 | 2,056 | 1,995 | 1.15× | Fused | Win |
| Update Center Small (minified) | 2,168 | 1,708 | 1,504 | 1.27× | Fused | Win |
| Update Center Small (prettified) | 2,135 | 1,870 | 1,729 | 1.14× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,555 | n/a | 1,275 | n/a | n/a | Win |
| Apache Builds (minified) | 3,256 | 1,982 | 2,084 | 1.64× | Fused | Win |
| Apache Builds (prettified) | 3,584 | 2,242 | 2,645 | 1.60× | Fused | Win |
| Canada (minified) | 1,327 | 1,188 | 978 | 1.12× | Fused | Win |
| Canada (prettified) | 2,602 | 2,436 | 2,141 | 1.07× | Fused | Win |
| CitmCatalog (minified) | 2,695 | 1,950 | 1,627 | 1.38× | Fused | Win |
| CitmCatalog (prettified) | 4,331 | 3,819 | 3,413 | 1.13× | Fused | Win |
| Discord (minified) | 3,610 | 2,365 | 1,927 | 1.53× | Fused | Win |
| Discord (prettified) | 4,220 | 3,249 | 2,706 | 1.30× | Fused | Win |
| Github Events (minified) | 2,956 | 2,261 | 1,965 | 1.31× | Fused | Win |
| Github Events (prettified) | 3,248 | 2,569 | 2,345 | 1.26× | Fused | Win |
| Google Maps Response (minified) | 3,090 | 1,808 | 1,473 | 1.71× | Fused | Win |
| Google Maps Response (prettified) | 4,390 | 3,196 | 2,936 | 1.37× | Fused | Win |
| Instruments (minified) | 2,910 | 2,317 | 1,973 | 1.26× | Fused | Win |
| Instruments (prettified) | 4,302 | 3,542 | 3,116 | 1.21× | Fused | Win |
| Marine IK (minified) | 1,001 | 859 | 672 | 1.17× | Fused | Win |
| Marine IK (prettified) | 2,893 | 2,913 | 2,446 | 0.99× | Two-stage | Win |
| Mesh (minified) | 1,753 | 1,458 | 1,254 | 1.20× | Fused | Win |
| Mesh (prettified) | 2,349 | 2,325 | 2,041 | 1.01× | Fused | Win |
| Semantic Scholar (minified) | 2,591 | 1,877 | 1,898 | 1.38× | Fused | Win |
| Semantic Scholar (prettified) | 2,851 | 2,121 | 2,220 | 1.34× | Fused | Win |
| Twitter (minified) | 2,740 | 2,184 | 2,152 | 1.25× | Fused | Win |
| Twitter (prettified) | 3,380 | 2,698 | 2,793 | 1.25× | Fused | Win |
| Update Center (minified) | 1,899 | 1,250 | 1,306 | 1.52× | Fused | Win |
| Update Center (prettified) | 2,094 | 1,520 | 1,699 | 1.38× | Fused | Win |
| Apache Builds Small (minified) | 3,715 | 2,287 | 2,213 | 1.62× | Fused | Win |
| Apache Builds Small (prettified) | 3,755 | 2,659 | 2,728 | 1.41× | Fused | Win |
| Canada Small (minified) | 1,358 | 1,177 | 901 | 1.15× | Fused | Win |
| Canada Small (prettified) | 2,692 | 2,534 | 2,018 | 1.06× | Fused | Win |
| CitmCatalog Small (minified) | 2,117 | 1,576 | 1,387 | 1.34× | Fused | Win |
| CitmCatalog Small (prettified) | 2,999 | 2,583 | 2,402 | 1.16× | Fused | Win |
| Discord Small (minified) | 3,144 | 2,178 | 1,892 | 1.44× | Fused | Win |
| Discord Small (prettified) | 3,549 | 2,764 | 2,530 | 1.28× | Fused | Win |
| Github Events Small (minified) | 2,857 | 2,065 | 2,202 | 1.38× | Fused | Win |
| Github Events Small (prettified) | 3,316 | 2,489 | 2,710 | 1.33× | Fused | Win |
| Google Maps Response Small (minified) | 3,041 | 1,766 | 1,461 | 1.72× | Fused | Win |
| Google Maps Response Small (prettified) | 4,419 | 3,079 | 2,840 | 1.44× | Fused | Win |
| Instruments Small (minified) | 2,729 | 2,136 | 1,787 | 1.28× | Fused | Win |
| Instruments Small (prettified) | 4,044 | 3,274 | 2,863 | 1.24× | Fused | Win |
| Marine IK Small (minified) | 1,226 | 985 | 660 | 1.24× | Fused | Win |
| Marine IK Small (prettified) | 2,893 | 3,413 | 2,393 | 0.85× | Two-stage | Win |
| Mesh Small (minified) | 1,281 | 1,163 | 990 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 1,891 | 1,951 | 1,690 | 0.97× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,362 | 2,378 | 2,414 | 1.41× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,627 | 2,810 | 2,924 | 1.29× | Fused | Win |
| Twitter Small (minified) | 3,229 | 2,454 | 2,429 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 3,822 | 2,954 | 3,061 | 1.29× | Fused | Win |
| Update Center Small (minified) | 5,212 | 3,013 | 3,071 | 1.73× | Fused | Win |
| Update Center Small (prettified) | 5,183 | 3,329 | 3,501 | 1.56× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,519 | n/a | 1,095 | n/a | n/a | Win |
| Apache Builds (minified) | 3,376 | 2,153 | 1,921 | 1.57× | Fused | Win |
| Apache Builds (prettified) | 3,702 | 2,425 | 2,491 | 1.53× | Fused | Win |
| Canada (minified) | 1,368 | 1,230 | 1,018 | 1.11× | Fused | Win |
| Canada (prettified) | 2,796 | 2,618 | 2,259 | 1.07× | Fused | Win |
| CitmCatalog (minified) | 3,412 | 2,319 | 1,747 | 1.47× | Fused | Win |
| CitmCatalog (prettified) | 5,040 | 4,532 | 3,558 | 1.11× | Fused | Win |
| Discord (minified) | 4,254 | 2,585 | 1,866 | 1.65× | Fused | Win |
| Discord (prettified) | 4,747 | 3,486 | 2,713 | 1.36× | Fused | Win |
| Github Events (minified) | 3,150 | 2,253 | 1,092 | 1.40× | Fused | Win |
| Github Events (prettified) | 3,226 | 2,441 | 2,263 | 1.32× | Fused | Win |
| Google Maps Response (minified) | 3,517 | 1,943 | 1,390 | 1.81× | Fused | Win |
| Google Maps Response (prettified) | 5,054 | 3,410 | 2,742 | 1.48× | Fused | Win |
| Instruments (minified) | 3,391 | 2,493 | 1,688 | 1.36× | Fused | Win |
| Instruments (prettified) | 4,613 | 3,860 | 2,773 | 1.19× | Fused | Win |
| Marine IK (minified) | 1,030 | 835 | 681 | 1.23× | Fused | Win |
| Marine IK (prettified) | 2,915 | 2,981 | 2,433 | 0.98× | Two-stage | Win |
| Mesh (minified) | 1,747 | 1,413 | 1,267 | 1.24× | Fused | Win |
| Mesh (prettified) | 2,386 | 2,198 | 2,038 | 1.09× | Fused | Win |
| Semantic Scholar (minified) | 2,634 | 1,841 | 1,807 | 1.43× | Fused | Win |
| Semantic Scholar (prettified) | 2,716 | 2,020 | 2,133 | 1.34× | Fused | Win |
| Twitter (minified) | 2,835 | 2,295 | 1,817 | 1.24× | Fused | Win |
| Twitter (prettified) | 3,474 | 2,700 | 2,367 | 1.29× | Fused | Win |
| Update Center (minified) | 1,886 | 1,215 | 1,261 | 1.55× | Fused | Win |
| Update Center (prettified) | 2,080 | 1,450 | 1,632 | 1.43× | Fused | Win |
| Apache Builds Small (minified) | 4,040 | 2,435 | 2,092 | 1.66× | Fused | Win |
| Apache Builds Small (prettified) | 3,990 | 2,707 | 2,682 | 1.47× | Fused | Win |
| Canada Small (minified) | 1,368 | 1,166 | 930 | 1.17× | Fused | Win |
| Canada Small (prettified) | 2,641 | 2,505 | 2,103 | 1.05× | Fused | Win |
| CitmCatalog Small (minified) | 2,482 | 1,752 | 1,409 | 1.42× | Fused | Win |
| CitmCatalog Small (prettified) | 3,176 | 2,786 | 2,436 | 1.14× | Fused | Win |
| Discord Small (minified) | 3,502 | 2,263 | 1,611 | 1.55× | Fused | Win |
| Discord Small (prettified) | 3,665 | 2,688 | 2,174 | 1.36× | Fused | Win |
| Github Events Small (minified) | 3,211 | 2,101 | 2,216 | 1.53× | Fused | Win |
| Github Events Small (prettified) | 3,464 | 2,435 | 2,694 | 1.42× | Fused | Win |
| Google Maps Response Small (minified) | 3,402 | 1,863 | 1,341 | 1.83× | Fused | Win |
| Google Maps Response Small (prettified) | 4,974 | 3,246 | 2,677 | 1.53× | Fused | Win |
| Instruments Small (minified) | 3,359 | 2,423 | 1,637 | 1.39× | Fused | Win |
| Instruments Small (prettified) | 4,268 | 3,599 | 2,650 | 1.19× | Fused | Win |
| Marine IK Small (minified) | 1,158 | 989 | 623 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 3,107 | 3,306 | 2,249 | 0.94× | Two-stage | Win |
| Mesh Small (minified) | 1,339 | 1,091 | 941 | 1.23× | Fused | Win |
| Mesh Small (prettified) | 1,779 | 1,818 | 1,622 | 0.98× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,567 | 2,330 | 2,202 | 1.53× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,596 | 2,598 | 2,655 | 1.38× | Fused | Win |
| Twitter Small (minified) | 3,617 | 2,484 | 2,076 | 1.46× | Fused | Win |
| Twitter Small (prettified) | 3,647 | 2,904 | 2,637 | 1.26× | Fused | Win |
| Update Center Small (minified) | 5,380 | 3,070 | 2,909 | 1.75× | Fused | Win |
| Update Center Small (prettified) | 5,095 | 3,097 | 3,306 | 1.65× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,039 | n/a | 481 | n/a | n/a | Win |
| Apache Builds (minified) | 1,508 | 1,320 | 954 | 1.14× | Fused | Win |
| Apache Builds (prettified) | 1,807 | 1,489 | 1,004 | 1.21× | Fused | Win |
| Canada (minified) | 637 (n/c) | 582 | 452 | 1.09× | Fused | Win |
| Canada (prettified) | 1,396 | 1,262 | 1,037 (n/c) | 1.11× | Fused | Win |
| CitmCatalog (minified) | 1,814 | 1,066 (n/c) | 979 | 1.70× | Fused | Win |
| CitmCatalog (prettified) | 2,827 | 2,088 | 1,742 | 1.35× | Fused | Win |
| Discord (minified) | 1,554 | 1,506 | 953 | 1.03× | Tie | Win |
| Discord (prettified) | 1,619 | 1,766 | 941 (n/c) | 0.92× | Two-stage | Win |
| Github Events (minified) | 1,606 (n/c) | 1,438 | 1,174 | 1.12× | Fused | Win |
| Github Events (prettified) | 1,603 | 1,366 (n/c) | 1,552 | 1.17× | Fused | Tie |
| Google Maps Response (minified) | 1,337 | 1,039 (n/c) | 592 (n/c) | 1.29× | Fused | Win |
| Google Maps Response (prettified) | 2,436 | 1,798 | 1,156 (n/c) | 1.35× | Fused | Win |
| Instruments (minified) | 2,328 | 1,331 | 715 (n/c) | 1.75× | Fused | Win |
| Instruments (prettified) | 2,618 (n/c) | 2,146 | 1,539 | 1.22× | Fused | Win |
| Marine IK (minified) | 695 | 570 | 456 | 1.22× | Fused | Win |
| Marine IK (prettified) | 2,139 | 1,906 | 1,220 | 1.12× | Fused | Win |
| Mesh (minified) | 960 (n/c) | 815 | 730 | 1.18× | Fused | Win |
| Mesh (prettified) | 1,222 | 1,329 | 1,114 | 0.92× | Two-stage | Win |
| Semantic Scholar (minified) | 1,184 (n/c) | 1,193 (n/c) | 948 (n/c) | 0.99× | Tie | Win |
| Semantic Scholar (prettified) | 1,461 (n/c) | 1,205 | 1,133 | 1.21× | Fused | Win |
| Twitter (minified) | 2,163 | 1,852 | 1,365 (n/c) | 1.17× | Fused | Win |
| Twitter (prettified) | 2,527 | 1,966 | 1,330 (n/c) | 1.29× | Fused | Win |
| Update Center (minified) | 1,196 | 890 | 747 (n/c) | 1.34× | Fused | Win |
| Update Center (prettified) | 1,401 | 878 (n/c) | 850 (n/c) | 1.60× | Fused | Win |
| Apache Builds Small (minified) | 1,873 | 1,517 | 1,184 | 1.23× | Fused | Win |
| Apache Builds Small (prettified) | 757 (n/c) | 1,599 | 1,017 | 0.47× | Two-stage | Win |
| Canada Small (minified) | 759 (n/c) | 681 (n/c) | 466 (n/c) | 1.11× | Fused | Win |
| Canada Small (prettified) | 1,370 | 1,412 | 986 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,474 (n/c) | 1,113 | 847 (n/c) | 1.32× | Fused | Win |
| CitmCatalog Small (prettified) | 2,100 | 1,692 (n/c) | 1,371 (n/c) | 1.24× | Fused | Win |
| Discord Small (minified) | 1,967 | 1,539 | 991 | 1.28× | Fused | Win |
| Discord Small (prettified) | 2,472 | 1,774 | 1,401 | 1.39× | Fused | Win |
| Github Events Small (minified) | 1,575 (n/c) | 1,536 | 1,253 (n/c) | 1.02× | Tie | Win |
| Github Events Small (prettified) | 2,091 | 1,783 | 1,606 | 1.17× | Fused | Win |
| Google Maps Response Small (minified) | 1,582 | 1,208 (n/c) | 734 (n/c) | 1.31× | Fused | Win |
| Google Maps Response Small (prettified) | 2,234 | 2,039 | 1,282 | 1.10× | Fused | Win |
| Instruments Small (minified) | 2,483 | 1,631 | 1,102 | 1.52× | Fused | Win |
| Instruments Small (prettified) | 2,762 | 2,507 | 1,690 (n/c) | 1.10× | Fused | Win |
| Marine IK Small (minified) | 649 | 640 | 392 | 1.01× | Tie | Win |
| Marine IK Small (prettified) | 1,737 | 905 (n/c) | 1,161 (n/c) | 1.92× | Fused | Win |
| Mesh Small (minified) | 911 | 710 | 572 | 1.28× | Fused | Win |
| Mesh Small (prettified) | 1,211 | 1,049 (n/c) | 1,063 | 1.15× | Fused | Win |
| Semantic Scholar Small (minified) | 2,034 | 1,740 | 1,393 (n/c) | 1.17× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,283 (n/c) | 1,916 | 1,662 | 1.19× | Fused | Win |
| Twitter Small (minified) | 1,847 | 2,009 | 1,368 | 0.92× | Two-stage | Win |
| Twitter Small (prettified) | 2,932 (n/c) | 2,275 (n/c) | 1,726 | 1.29× | Fused | Win |
| Update Center Small (minified) | 2,607 | 2,010 | 1,542 (n/c) | 1.30× | Fused | Win |
| Update Center Small (prettified) | 2,437 | 2,236 | 1,660 (n/c) | 1.09× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,628 | n/a | 638 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,631 | 1,223 | 1,140 | 1.33× | Fused | Win |
| Apache Builds (prettified) | 1,675 | 1,230 (n/c) | 1,568 | 1.36× | Fused | Win |
| Canada (minified) | 784 (n/c) | 702 | 477 | 1.12× | Fused | Win |
| Canada (prettified) | 1,295 | 1,339 | 987 | 0.97× | Tie | Win |
| CitmCatalog (minified) | 2,042 | 1,200 (n/c) | 873 (n/c) | 1.70× | Fused | Win |
| CitmCatalog (prettified) | 2,930 (n/c) | 2,209 (n/c) | 1,641 | 1.33× | Fused | Win |
| Discord (minified) | 2,388 | 1,376 (n/c) | 1,393 | 1.74× | Fused | Win |
| Discord (prettified) | 3,091 | 1,505 (n/c) | 1,612 | 2.05× | Fused | Win |
| Github Events (minified) | 1,864 (n/c) | 1,895 | 1,693 | 0.98× | Two-stage | Win |
| Github Events (prettified) | 1,999 | 1,881 | 1,972 | 1.06× | Fused | Tie |
| Google Maps Response (minified) | 1,631 | 1,191 | 919 | 1.37× | Fused | Win |
| Google Maps Response (prettified) | 2,696 | 1,943 | 1,820 | 1.39× | Fused | Win |
| Instruments (minified) | 2,450 | 1,511 | 1,220 | 1.62× | Fused | Win |
| Instruments (prettified) | 3,455 | 2,122 | 1,897 | 1.63× | Fused | Win |
| Marine IK (minified) | 713 | 536 | 395 | 1.33× | Fused | Win |
| Marine IK (prettified) | 2,038 | 1,756 (n/c) | 1,286 (n/c) | 1.16× | Fused | Win |
| Mesh (minified) | 1,074 | 921 | 777 | 1.17× | Fused | Win |
| Mesh (prettified) | 1,589 | 1,471 | 1,238 | 1.08× | Fused | Win |
| Semantic Scholar (minified) | 1,587 (n/c) | 1,168 (n/c) | 1,197 | 1.36× | Fused | Win |
| Semantic Scholar (prettified) | 1,661 (n/c) | 1,361 | 1,340 (n/c) | 1.22× | Fused | Win |
| Twitter (minified) | 2,219 (n/c) | 1,705 (n/c) | 1,565 | 1.30× | Fused | Win |
| Twitter (prettified) | 2,715 | 1,882 | 2,007 | 1.44× | Fused | Win |
| Update Center (minified) | 998 | 1,014 (n/c) | 899 | 0.98× | Tie | Win |
| Update Center (prettified) | 1,744 | 1,195 | 1,025 (n/c) | 1.46× | Fused | Win |
| Apache Builds Small (minified) | 1,971 | 1,613 | 1,576 | 1.22× | Fused | Win |
| Apache Builds Small (prettified) | 2,214 | 1,819 | 1,930 | 1.22× | Fused | Win |
| Canada Small (minified) | 846 | 730 | 483 | 1.16× | Fused | Win |
| Canada Small (prettified) | 1,631 | 1,616 | 1,070 | 1.01× | Tie | Win |
| CitmCatalog Small (minified) | 1,322 | 1,006 | 794 | 1.31× | Fused | Win |
| CitmCatalog Small (prettified) | 2,420 | 1,456 | 1,539 | 1.66× | Fused | Win |
| Discord Small (minified) | 2,374 | 1,724 | 1,186 | 1.38× | Fused | Win |
| Discord Small (prettified) | 2,545 | 2,064 | 1,809 | 1.23× | Fused | Win |
| Github Events Small (minified) | 1,781 | 1,565 | 1,342 | 1.14× | Fused | Win |
| Github Events Small (prettified) | 2,374 | 1,891 | 1,892 | 1.26× | Fused | Win |
| Google Maps Response Small (minified) | 1,555 | 1,145 | 1,014 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 2,405 | 1,826 | 1,818 | 1.32× | Fused | Win |
| Instruments Small (minified) | 2,787 | 1,722 | 1,214 | 1.62× | Fused | Win |
| Instruments Small (prettified) | 3,555 | 2,388 | 1,894 | 1.49× | Fused | Win |
| Marine IK Small (minified) | 865 | 693 | 377 | 1.25× | Fused | Win |
| Marine IK Small (prettified) | 2,065 | 2,308 | 1,358 | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 982 | 841 | 647 | 1.17× | Fused | Win |
| Mesh Small (prettified) | 1,362 | 1,229 | 1,075 | 1.11× | Fused | Win |
| Semantic Scholar Small (minified) | 2,045 | 1,644 | 1,379 | 1.24× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,458 | 1,969 | 1,909 | 1.25× | Fused | Win |
| Twitter Small (minified) | 2,224 | 1,950 | 1,649 | 1.14× | Fused | Win |
| Twitter Small (prettified) | 2,812 | 2,194 | 2,140 | 1.28× | Fused | Win |
| Update Center Small (minified) | 2,714 | 2,037 | 1,888 | 1.33× | Fused | Win |
| Update Center Small (prettified) | 2,192 | 701 | 2,133 | 3.12× | Fused | Tie |

### 2.4 What the results show

**POD-type tests: outside the comparison.** The sweep does not register the two-stage path on the POD-type tests, so they have no fused-against-tape verdict. Against simdjson On Demand the fused path wins all of them. These documents are the case §2 argues from: nothing to skip, every value materialized, so the tape would be pure overhead.

**Minified documents: the fused path's.** Freshly allocated, the fused path wins 113 of the 120 minified documents, ties 4 and loses 3. The three tape wins are all on the M1: Canada Small on both compilers and Semantic Scholar on macOS/Clang. On x86 it wins 71 of 72, with a tie on Canada under MSVC, and its margins reach 1.69× (Google Maps Response on Linux/GCC) on the full-size documents and 1.70× (Google Maps Response Small on Linux/GCC) on the Small ones. With objects reused it wins 113, ties 5 and loses 2. This is the workload the fused key literals of §3 were built for: machine-generated JSON in declared order.

**Prettified documents on x86: the fused path wins 60 of 72, the tape keeps the number-heavy ones.** The tape's 11 wins are Marine IK, Marine IK Small and Mesh Small on all three builds, plus Mesh and Canada Small under MSVC; Canada under MSVC is a tie. Its widest margins are 1.17× on Linux/Clang (Marine IK Small) and 1.15× under MSVC (Marine IK). These documents are almost entirely numeric arrays, so their lines are short and numerous, which is where the fused path's per-line work (the newline test, the depth multiplication, the span check and the branch on its result) weighs most against stage 1's layout-independent vector classification. We have not isolated this, and state it as a hypothesis. Everywhere else the fused path leads, by up to 1.43× (Google Maps Response on Linux/GCC) on the full-size documents and 1.51× (Update Center Small on Linux/GCC) on the Small ones. With objects reused the split is nearly the same: 60 wins, 2 ties and 10 to the tape.

**Prettified documents on the M1.** The fused path wins 43 of 48, with 2 ties and 3 to the tape: CitmCatalog Small and Mesh Small on macOS/GCC and Update Center Small on macOS/Clang. Reused it wins 41, ties 2 and loses 5. Many of these rows did not converge, so the individual margins there deserve less weight than the x86 ones.

**Against simdjson.** Freshly allocated, the faster Jsonifier path wins 264 of the 265 tests and ties 1, prettified Github Events on macOS/GCC. The fused path alone wins 263: it also loses prettified Update Center Small on macOS/Clang, which the tape wins. Reused, the faster path wins 242 of 245 and ties 3: prettified Github Events on both macOS builds and prettified Update Center Small on macOS/Clang.

**MSVC costs simdjson the most.** All libraries run slower under MSVC than under Linux/Clang on the same i9-14900KF. Across the 12 full-size minified documents, freshly allocated, the two-stage path keeps a median 69% of its Linux/Clang throughput, the fused path 62% and simdjson 53%. We have not profiled why.

The routing implication supports §2's rule: for full parses the fused path is the right default on every build, and the exceptions are prettified, number-heavy documents, where the tape is ahead by at most 17% on x86. The router does not take the document's shape into account.

### 2.5 Stage 1 + reflection: two-stage Jsonifier against simdjson's reflection reader

simdjson 5 adds a C++26 static-reflection reader (`document.get<T>()`): stage 1 builds the structural index, then the reflected type drives materialization. That is the same shape as Jsonifier's two-stage path, a tape plus a compile-time schema, so ranking those two head to head compares the two stage-1 + reflection designs directly. The reader needs P2996 reflection, so it only runs on GCC, and the harness registers it for corpus documents and their Small copies, not the POD-type tests. Non-converged results are kept and marked n/c.

#### Freshly allocated objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,447 | 1,335 | 1.08× | Win |
| Apache Builds (prettified) | 1,724 | 1,780 | 0.97× | **Loss** |
| Canada (minified) | 1,016 | 852 | 1.19× | Win |
| Canada (prettified) | 2,197 | 1,909 | 1.15× | Win |
| CitmCatalog (minified) | 1,889 | 1,556 | 1.21× | Win |
| CitmCatalog (prettified) | 3,789 | 3,317 | 1.14× | Win |
| Discord (minified) | 1,914 | 1,620 | 1.18× | Win |
| Discord (prettified) | 2,669 | 2,307 | 1.16× | Win |
| Github Events (minified) | 1,730 | 1,834 | 0.94× | **Loss** |
| Github Events (prettified) | 1,885 | 2,205 | 0.85× | **Loss** |
| Google Maps Response (minified) | 1,788 | 1,516 | 1.18× | Win |
| Google Maps Response (prettified) | 3,209 | 3,004 | 1.07× | Win |
| Instruments (minified) | 2,290 | 1,795 | 1.28× | Win |
| Instruments (prettified) | 3,481 | 2,874 | 1.21× | Win |
| Marine IK (minified) | 758 | 675 | 1.12× | Win |
| Marine IK (prettified) | 2,679 | 2,432 | 1.10× | Win |
| Mesh (minified) | 1,326 | 1,063 | 1.25× | Win |
| Mesh (prettified) | 2,084 | 1,719 | 1.21× | Win |
| Semantic Scholar (minified) | 1,339 | 1,396 | 0.96× | **Loss** |
| Semantic Scholar (prettified) | 1,508 (n/c) | 1,612 | 0.94× | **Loss** |
| Twitter (minified) | 1,720 | 1,640 | 1.05× | Win |
| Twitter (prettified) | 2,160 | 2,138 | 1.01× | Win |
| Update Center (minified) | 921 | 974 | 0.95× | **Loss** |
| Update Center (prettified) | 1,126 | 1,261 | 0.89× | **Loss** |
| Apache Builds Small (minified) | 2,141 | 1,715 | 1.25× | Win |
| Apache Builds Small (prettified) | 2,375 | 2,204 | 1.08× | Win |
| Canada Small (minified) | 955 | 824 | 1.16× | Win |
| Canada Small (prettified) | 2,089 | 1,866 | 1.12× | Win |
| CitmCatalog Small (minified) | 1,507 | 1,263 | 1.19× | Win |
| CitmCatalog Small (prettified) | 2,441 | 2,175 | 1.12× | Win |
| Discord Small (minified) | 1,808 | 1,512 | 1.20× | Win |
| Discord Small (prettified) | 2,225 | 2,011 | 1.11× | Win |
| Github Events Small (minified) | 1,819 | 1,792 | 1.02× | Win |
| Github Events Small (prettified) | 2,106 | 2,232 | 0.94× | **Loss** |
| Google Maps Response Small (minified) | 1,697 | 1,456 | 1.17× | Win |
| Google Maps Response Small (prettified) | 3,021 | 2,882 | 1.05× | Win |
| Instruments Small (minified) | 2,308 | 1,795 | 1.29× | Win |
| Instruments Small (prettified) | 3,477 | 2,865 | 1.21× | Win |
| Marine IK Small (minified) | 829 | 666 | 1.25× | Win |
| Marine IK Small (prettified) | 2,842 | 2,373 | 1.20× | Win |
| Mesh Small (minified) | 989 | 715 | 1.38× | Win |
| Mesh Small (prettified) | 1,639 | 1,239 | 1.32× | Win |
| Semantic Scholar Small (minified) | 2,092 | 2,025 | 1.03× | Win |
| Semantic Scholar Small (prettified) | 2,342 | 2,428 | 0.96× | **Loss** |
| Twitter Small (minified) | 2,270 | 1,937 | 1.17× | Win |
| Twitter Small (prettified) | 2,643 | 2,481 | 1.07× | Win |
| Update Center Small (minified) | 2,463 | 2,489 | 0.99× | **Loss** |
| Update Center Small (prettified) | 2,563 | 2,836 | 0.90× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 808 | 766 (n/c) | 1.05× | Win |
| Apache Builds (prettified) | 1,028 | 886 | 1.16× | Win |
| Canada (minified) | 480 (n/c) | 454 | 1.06× | Win |
| Canada (prettified) | 1,063 | 1,016 (n/c) | 1.05× | Win |
| CitmCatalog (minified) | 1,005 | 930 | 1.08× | Win |
| CitmCatalog (prettified) | 1,964 | 1,831 | 1.07× | Win |
| Discord (minified) | 874 | 917 | 0.95× | **Loss** |
| Discord (prettified) | 1,550 (n/c) | 1,354 | 1.15× | Win |
| Github Events (minified) | 1,064 | 972 (n/c) | 1.09× | Win |
| Github Events (prettified) | 1,036 (n/c) | 1,068 | 0.97× | Tie |
| Google Maps Response (minified) | 703 | 944 (n/c) | 0.74× | **Loss** |
| Google Maps Response (prettified) | 1,750 | 1,673 (n/c) | 1.05× | Tie |
| Instruments (minified) | 1,325 (n/c) | 976 | 1.36× | Win |
| Instruments (prettified) | 2,001 | 1,630 | 1.23× | Win |
| Marine IK (minified) | 510 | 492 | 1.04× | Win |
| Marine IK (prettified) | 1,738 | 1,638 | 1.06× | Win |
| Mesh (minified) | 762 (n/c) | 623 | 1.22× | Win |
| Mesh (prettified) | 1,266 | 967 | 1.31× | Win |
| Semantic Scholar (minified) | 834 (n/c) | 698 | 1.19× | Win |
| Semantic Scholar (prettified) | 866 | 785 (n/c) | 1.10× | Win |
| Twitter (minified) | 1,278 | 923 | 1.38× | Win |
| Twitter (prettified) | 1,541 | 1,245 | 1.24× | Win |
| Update Center (minified) | 712 (n/c) | 668 | 1.07× | Win |
| Update Center (prettified) | 910 | 697 | 1.30× | Win |
| Apache Builds Small (minified) | 1,104 (n/c) | 989 | 1.12× | Win |
| Apache Builds Small (prettified) | 1,375 (n/c) | 532 (n/c) | 2.59× | Win |
| Canada Small (minified) | 592 | 447 | 1.32× | Win |
| Canada Small (prettified) | 1,180 (n/c) | 1,178 | 1.00× | Tie |
| CitmCatalog Small (minified) | 917 | 674 (n/c) | 1.36× | Win |
| CitmCatalog Small (prettified) | 1,493 | 1,225 | 1.22× | Win |
| Discord Small (minified) | 745 (n/c) | 866 (n/c) | 0.86× | **Loss** |
| Discord Small (prettified) | 1,052 (n/c) | 1,176 (n/c) | 0.89× | **Loss** |
| Github Events Small (minified) | 1,105 | 894 | 1.24× | Win |
| Github Events Small (prettified) | 1,289 | 1,223 | 1.05× | Win |
| Google Maps Response Small (minified) | 918 | 782 | 1.17× | Win |
| Google Maps Response Small (prettified) | 1,904 | 1,365 (n/c) | 1.39× | Win |
| Instruments Small (minified) | 1,348 (n/c) | 1,125 (n/c) | 1.20× | Win |
| Instruments Small (prettified) | 725 (n/c) | 1,599 | 0.45× | **Loss** |
| Marine IK Small (minified) | 466 (n/c) | 429 (n/c) | 1.08× | Tie |
| Marine IK Small (prettified) | 1,403 | 1,336 | 1.05× | Tie |
| Mesh Small (minified) | 573 | 486 (n/c) | 1.18× | Win |
| Mesh Small (prettified) | 1,030 | 876 | 1.18× | Win |
| Semantic Scholar Small (minified) | 1,378 (n/c) | 1,066 | 1.29× | Win |
| Semantic Scholar Small (prettified) | 1,548 | 1,404 | 1.10× | Win |
| Twitter Small (minified) | 1,672 | 425 | 3.93× | Win |
| Twitter Small (prettified) | 2,017 | 1,517 (n/c) | 1.33× | Win |
| Update Center Small (minified) | 1,566 (n/c) | 1,307 | 1.20× | Win |
| Update Center Small (prettified) | 1,669 (n/c) | 1,372 (n/c) | 1.22× | Win |

#### Reused objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,153 | 1,732 | 1.24× | Win |
| Apache Builds (prettified) | 2,425 | 2,250 | 1.08× | Win |
| Canada (minified) | 1,230 | 1,016 | 1.21× | Win |
| Canada (prettified) | 2,618 | 2,240 | 1.17× | Win |
| CitmCatalog (minified) | 2,319 | 1,876 | 1.24× | Win |
| CitmCatalog (prettified) | 4,532 | 3,945 | 1.15× | Win |
| Discord (minified) | 2,585 | 1,863 | 1.39× | Win |
| Discord (prettified) | 3,486 | 2,635 | 1.32× | Win |
| Github Events (minified) | 2,253 | 1,964 | 1.15× | Win |
| Github Events (prettified) | 2,441 | 2,326 | 1.05× | Win |
| Google Maps Response (minified) | 1,943 | 1,601 | 1.21× | Win |
| Google Maps Response (prettified) | 3,410 | 3,154 | 1.08× | Win |
| Instruments (minified) | 2,493 | 1,840 | 1.35× | Win |
| Instruments (prettified) | 3,860 | 2,900 | 1.33× | Win |
| Marine IK (minified) | 835 | 765 | 1.09× | Win |
| Marine IK (prettified) | 2,981 | 2,706 | 1.10× | Win |
| Mesh (minified) | 1,413 | 1,113 | 1.27× | Win |
| Mesh (prettified) | 2,198 | 1,781 | 1.23× | Win |
| Semantic Scholar (minified) | 1,841 | 1,755 | 1.05× | Win |
| Semantic Scholar (prettified) | 2,020 | 2,052 | 0.98× | **Loss** |
| Twitter (minified) | 2,295 | 1,922 | 1.19× | Win |
| Twitter (prettified) | 2,700 | 2,471 | 1.09× | Win |
| Update Center (minified) | 1,215 | 1,405 | 0.86× | **Loss** |
| Update Center (prettified) | 1,450 | 1,803 | 0.80× | **Loss** |
| Apache Builds Small (minified) | 2,435 | 1,938 | 1.26× | Win |
| Apache Builds Small (prettified) | 2,707 | 2,463 | 1.10× | Win |
| Canada Small (minified) | 1,166 | 955 | 1.22× | Win |
| Canada Small (prettified) | 2,505 | 2,142 | 1.17× | Win |
| CitmCatalog Small (minified) | 1,752 | 1,408 | 1.24× | Win |
| CitmCatalog Small (prettified) | 2,786 | 2,371 | 1.18× | Win |
| Discord Small (minified) | 2,263 | 1,827 | 1.24× | Win |
| Discord Small (prettified) | 2,688 | 2,467 | 1.09× | Win |
| Github Events Small (minified) | 2,101 | 1,992 | 1.05× | Win |
| Github Events Small (prettified) | 2,435 | 2,464 | 0.99× | **Loss** |
| Google Maps Response Small (minified) | 1,863 | 1,593 | 1.17× | Win |
| Google Maps Response Small (prettified) | 3,246 | 3,153 | 1.03× | Win |
| Instruments Small (minified) | 2,423 | 1,835 | 1.32× | Win |
| Instruments Small (prettified) | 3,599 | 2,951 | 1.22× | Win |
| Marine IK Small (minified) | 989 | 757 | 1.31× | Win |
| Marine IK Small (prettified) | 3,306 | 2,697 | 1.23× | Win |
| Mesh Small (minified) | 1,091 | 805 | 1.36× | Win |
| Mesh Small (prettified) | 1,818 | 1,405 | 1.29× | Win |
| Semantic Scholar Small (minified) | 2,330 | 2,239 | 1.04× | Win |
| Semantic Scholar Small (prettified) | 2,598 | 2,667 | 0.97× | **Loss** |
| Twitter Small (minified) | 2,484 | 2,144 | 1.16× | Win |
| Twitter Small (prettified) | 2,904 | 2,755 | 1.05× | Win |
| Update Center Small (minified) | 3,070 | 3,018 | 1.02× | Win |
| Update Center Small (prettified) | 3,097 | 3,460 | 0.90× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,320 | 848 | 1.56× | Win |
| Apache Builds (prettified) | 1,489 | 1,106 (n/c) | 1.35× | Win |
| Canada (minified) | 582 | 560 (n/c) | 1.04× | Win |
| Canada (prettified) | 1,262 | 1,164 | 1.08× | Win |
| CitmCatalog (minified) | 1,066 (n/c) | 1,127 | 0.95× | **Loss** |
| CitmCatalog (prettified) | 2,088 | 2,043 | 1.02× | Tie |
| Discord (minified) | 1,506 | 698 (n/c) | 2.16× | Win |
| Discord (prettified) | 1,766 | 1,283 | 1.38× | Win |
| Github Events (minified) | 1,438 | 1,109 (n/c) | 1.30× | Win |
| Github Events (prettified) | 1,366 (n/c) | 1,253 | 1.09× | Tie |
| Google Maps Response (minified) | 1,039 (n/c) | 829 (n/c) | 1.25× | Win |
| Google Maps Response (prettified) | 1,798 | 1,718 | 1.05× | Win |
| Instruments (minified) | 1,331 | 1,175 (n/c) | 1.13× | Win |
| Instruments (prettified) | 2,146 | 1,683 | 1.28× | Win |
| Marine IK (minified) | 570 | 553 | 1.03× | Win |
| Marine IK (prettified) | 1,906 | 1,775 | 1.07× | Win |
| Mesh (minified) | 815 | 657 | 1.24× | Win |
| Mesh (prettified) | 1,329 | 1,014 | 1.31× | Win |
| Semantic Scholar (minified) | 1,193 (n/c) | 895 (n/c) | 1.33× | Win |
| Semantic Scholar (prettified) | 1,205 | 1,053 | 1.14× | Win |
| Twitter (minified) | 1,852 | 989 | 1.87× | Win |
| Twitter (prettified) | 1,966 | 1,342 (n/c) | 1.46× | Win |
| Update Center (minified) | 890 | 748 (n/c) | 1.19× | Win |
| Update Center (prettified) | 878 (n/c) | 829 | 1.06× | Tie |
| Apache Builds Small (minified) | 1,517 | 1,252 | 1.21× | Win |
| Apache Builds Small (prettified) | 1,599 | 546 | 2.93× | Win |
| Canada Small (minified) | 681 (n/c) | 619 | 1.10× | Win |
| Canada Small (prettified) | 1,412 | 1,349 | 1.05× | Win |
| CitmCatalog Small (minified) | 1,113 | 932 | 1.19× | Win |
| CitmCatalog Small (prettified) | 1,692 (n/c) | 1,230 (n/c) | 1.38× | Win |
| Discord Small (minified) | 1,539 | 991 (n/c) | 1.55× | Win |
| Discord Small (prettified) | 1,774 | 1,482 | 1.20× | Win |
| Github Events Small (minified) | 1,536 | 1,172 | 1.31× | Win |
| Github Events Small (prettified) | 1,783 | 1,362 | 1.31× | Win |
| Google Maps Response Small (minified) | 1,208 (n/c) | 928 | 1.30× | Win |
| Google Maps Response Small (prettified) | 2,039 | 1,669 | 1.22× | Win |
| Instruments Small (minified) | 1,631 | 1,135 (n/c) | 1.44× | Win |
| Instruments Small (prettified) | 2,507 | 1,874 | 1.34× | Win |
| Marine IK Small (minified) | 640 | 510 | 1.25× | Win |
| Marine IK Small (prettified) | 905 (n/c) | 1,587 | 0.57× | **Loss** |
| Mesh Small (minified) | 710 | 526 | 1.35× | Win |
| Mesh Small (prettified) | 1,049 (n/c) | 944 | 1.11× | Win |
| Semantic Scholar Small (minified) | 1,740 | 1,360 | 1.28× | Win |
| Semantic Scholar Small (prettified) | 1,916 | 560 | 3.42× | Win |
| Twitter Small (minified) | 2,009 | 1,374 | 1.46× | Win |
| Twitter Small (prettified) | 2,275 (n/c) | 1,702 (n/c) | 1.34× | Win |
| Update Center Small (minified) | 2,010 | 1,758 | 1.14× | Win |
| Update Center Small (prettified) | 2,236 | 2,024 | 1.10× | Win |

In the freshly allocated run, two-stage Jsonifier wins 75 of these 96 tests, ties 5 and loses 16. Eleven of the losses are on Linux/GCC: both forms of Github Events, Semantic Scholar, Update Center and Update Center Small, and prettified Apache Builds, Github Events Small and Semantic Scholar Small. The widest there is prettified Github Events (1,885 against 2,205 MiB/s, 0.85×). The other five are on macOS/GCC: minified Discord, both forms of Discord Small, minified Google Maps Response and prettified Instruments Small. With the fused path instead, Jsonifier beats the reflection reader on 94, ties 1 and loses 1. With objects reused, two-stage Jsonifier wins 85, ties 3 and loses 8, six on Linux/GCC and two on macOS/GCC, and the fused path wins 95 and ties 1. We have not profiled these losses.

### 2.6 Partial reading

The harness has a sparse version of every corpus test. Each one parses the document into a type that registers only some of its members and skips the rest, and the harness reads the keys without assuming their order. Both Jsonifier paths run it, and simdjson On Demand reads the same members.

This is the workload the tape exists for, since a skipped subtree costs one step per structural character instead of one per byte. The fused path answers with SIMD skipping: on AVX2 and AVX-512 it keeps the quote mask of the current 64-byte block and hops over unwanted keys and strings with it, and on AVX and NEON it skips a whole object or array 64 bytes at a time by counting brackets outside strings (§5).

On AVX2 that is enough. The fused path wins 138 of the 144 sparse tests freshly allocated and 135 reused; the tape's 6 and 7 wins are narrow, at most 1.11×, and mostly prettified Google Maps Response and its Small copy. On the M1 the two paths are closer: the fused path wins 61 of 96 freshly allocated and 60 reused, and the tape takes 25 and 26, most often Update Center, Apache Builds, Semantic Scholar Small and Google Maps Response. The fused path's largest leads, 5× to 6× on minified Marine IK, come from documents whose skipped content is mostly long numeric arrays, where the tape still has to visit every comma.

Against simdjson On Demand, the faster Jsonifier path wins 236 of the 240 freshly allocated, ties 1 and loses 3, and wins 232 reused, ties 6 and loses 2. All of those ties and losses are on the M1; on the three AVX2 builds Jsonifier wins all 144 in both runs, by up to 7.24×.

In the per-test tables, each cell gives the fused path's throughput divided by the two-stage path's, then the faster Jsonifier path's divided by simdjson On Demand's. Rows marked n/c contain a result that did not converge.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 0 | 1 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 46 | 0 | 2 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 32 | 7 | 9 | 23 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 29 | 3 | 16 | 36 of 48 |
| **Aggregate** | **199** | **10** | **31** | **203 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 47 / 1 / 0 | 43 / 1 / 4 |
| macOS / Clang 23.1 (Apple M1, NEON) | 45 / 0 / 3 | 38 / 1 / 9 |
| **Aggregate** | **236 / 1 / 3** | **225 / 2 / 13** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.18× / 1.37× | 1.36× / 1.39× | 1.23× / 1.54× | 1.01× / 1.49× (n/c) | 0.81× / 1.07× |
| Apache Builds (prettified) | 1.11× / 1.20× | 1.29× / 1.20× | 1.18× / 1.33× | 1.01× / 1.29× | 0.97× / 1.03× (n/c) |
| Canada (minified) | 3.28× / 4.27× | 3.60× / 4.39× | 3.20× / 4.02× | 2.90× / 3.04× (n/c) | 2.84× / 3.70× (n/c) |
| Canada (prettified) | 2.69× / 3.32× | 2.46× / 2.95× | 2.51× / 2.94× | 1.88× / 2.24× | 1.76× / 2.01× (n/c) |
| CitmCatalog (minified) | 1.52× / 1.81× | 1.51× / 1.68× | 1.82× / 1.98× | 1.82× / 2.48× (n/c) | 1.78× / 1.69× |
| CitmCatalog (prettified) | 1.94× / 2.34× | 2.03× / 2.11× | 1.91× / 2.18× | 1.68× / 2.06× (n/c) | 1.96× / 2.01× |
| Discord (minified) | 1.21× / 1.43× | 1.32× / 1.36× | 1.29× / 1.52× | 1.22× / 1.58× | 1.03× / 1.13× (n/c) |
| Discord (prettified) | 1.17× / 1.33× | 1.27× / 1.25× | 1.20× / 1.39× | 0.66× / 1.41× (n/c) | 1.35× / 1.21× (n/c) |
| Github Events (minified) | 1.27× / 1.84× | 1.41× / 1.70× | 1.32× / 1.71× | 0.99× / 1.65× (n/c) | 1.01× / 1.28× |
| Github Events (prettified) | 1.23× / 1.60× | 1.39× / 1.56× | 1.36× / 1.54× | 1.07× / 1.21× (n/c) | 1.43× / 1.38× (n/c) |
| Google Maps Response (minified) | 1.20× / 2.57× | 1.22× / 1.34× | 1.02× / 1.29× | 1.11× / 1.96× (n/c) | 0.89× / 1.22× |
| Google Maps Response (prettified) | 0.94× / 2.02× | 0.99× / 1.05× | 0.90× / 1.20× | 1.02× / 1.24× (n/c) | 0.94× / 0.94× |
| Instruments (minified) | 1.61× / 1.81× | 1.56× / 1.61× | 1.45× / 1.56× | 1.35× / 1.44× | 1.47× / 1.43× |
| Instruments (prettified) | 1.39× / 1.52× | 1.39× / 1.38× | 1.31× / 1.42× | 1.21× / 1.75× | 1.45× / 1.23× |
| Marine IK (minified) | 6.17× / 7.24× | 5.84× / 6.97× | 5.59× / 6.68× | 5.15× / 5.92× (n/c) | 4.83× / 5.67× |
| Marine IK (prettified) | 2.64× / 3.12× | 2.44× / 2.76× | 2.56× / 2.96× | 3.21× / 2.91× (n/c) | 2.21× / 2.51× |
| Mesh (minified) | 1.35× / 1.79× | 1.44× / 1.76× | 1.49× / 1.71× | 1.32× / 1.59× (n/c) | 1.52× / 1.88× (n/c) |
| Mesh (prettified) | 1.03× / 1.30× | 1.17× / 1.40× | 1.29× / 1.45× | 1.27× / 1.51× | 1.30× / 1.55× |
| Semantic Scholar (minified) | 1.24× / 1.43× | 1.29× / 1.40× | 1.30× / 1.44× | 1.18× / 1.34× | 1.15× / 1.70× |
| Semantic Scholar (prettified) | 1.23× / 1.38× | 1.23× / 1.28× | 1.22× / 1.31× | 1.33× / 1.30× (n/c) | 1.07× / 1.44× (n/c) |
| Twitter (minified) | 1.35× / 2.34× | 1.40× / 1.70× | 1.33× / 1.70× | 1.12× / 1.82× | 1.34× / 1.43× |
| Twitter (prettified) | 1.35× / 2.13× | 1.36× / 1.58× | 1.28× / 1.54× | 1.35× / 1.36× | 1.73× / 1.85× (n/c) |
| Update Center (minified) | 1.05× / 1.20× | 1.07× / 1.10× | 1.00× / 1.15× | 0.82× / 1.20× | 0.76× / 1.23× (n/c) |
| Update Center (prettified) | 1.04× / 1.17× | 1.07× / 1.06× | 1.04× / 1.11× | 1.05× / 1.12× | 0.81× / 1.16× |
| Apache Builds Small (minified) | 1.19× / 1.86× | 1.55× / 1.79× | 1.48× / 1.82× | 0.73× / 1.70× (n/c) | 0.89× / 1.20× |
| Apache Builds Small (prettified) | 1.04× / 1.49× | 1.25× / 1.30× | 1.27× / 1.43× | 0.90× / 1.55× | 0.86× / 1.18× |
| Canada Small (minified) | 2.19× / 3.11× | 2.63× / 2.93× | 2.44× / 2.93× | 2.12× / 2.68× (n/c) | 2.02× / 2.24× |
| Canada Small (prettified) | 1.83× / 2.51× | 1.86× / 2.09× | 1.79× / 2.13× | 1.56× / 1.98× | 1.59× / 1.77× |
| CitmCatalog Small (minified) | 1.41× / 1.93× | 1.45× / 1.63× | 1.45× / 1.77× | 1.28× / 1.72× | 1.20× / 1.43× |
| CitmCatalog Small (prettified) | 1.42× / 1.89× | 1.39× / 1.48× | 1.34× / 1.51× | 1.33× / 1.53× | 1.33× / 1.47× |
| Discord Small (minified) | 1.27× / 1.40× | 1.44× / 1.40× | 1.35× / 1.47× | 1.32× / 1.35× (n/c) | 1.03× / 1.35× |
| Discord Small (prettified) | 1.13× / 1.23× | 1.25× / 1.17× | 1.23× / 1.27× | 1.16× / 1.18× | 1.01× / 1.06× |
| Github Events Small (minified) | 1.14× / 1.39× | 1.57× / 1.58× | 1.34× / 1.63× | 1.00× / 1.12× (n/c) | 1.01× / 1.20× |
| Github Events Small (prettified) | 1.06× / 1.22× | 1.29× / 1.26× | 1.20× / 1.30× | 1.52× / 1.48× (n/c) | 0.94× / 1.04× |
| Google Maps Response Small (minified) | 1.19× / 2.45× | 1.25× / 1.34× | 1.17× / 1.51× | 0.99× / 1.18× | 0.97× / 0.97× |
| Google Maps Response Small (prettified) | 0.98× / 1.94× | 1.08× / 1.11× | 0.96× / 1.14× | 1.03× / 1.28× | 0.98× / 1.06× |
| Instruments Small (minified) | 1.67× / 2.10× | 1.69× / 1.79× | 1.62× / 1.83× | 0.69× / 1.28× (n/c) | 1.41× / 1.61× |
| Instruments Small (prettified) | 1.29× / 1.60× | 1.42× / 1.45× | 1.37× / 1.44× | 1.35× / 1.57× (n/c) | 1.27× / 1.43× |
| Marine IK Small (minified) | 2.03× / 2.16× | 2.85× / 2.96× | 2.77× / 3.58× | 2.93× / 2.49× | 2.62× / 2.84× |
| Marine IK Small (prettified) | 1.72× / 1.95× | 2.02× / 2.11× | 1.82× / 2.25× | 1.75× / 1.93× | 1.65× / 5.90× |
| Mesh Small (minified) | 1.27× / 3.06× | 1.32× / 1.55× | 1.29× / 1.49× | 3.53× / 1.80× (n/c) | 1.15× / 1.69× |
| Mesh Small (prettified) | 0.99× / 2.30× | 1.12× / 1.30× | 1.18× / 1.26× | 2.27× / 3.02× (n/c) | 1.20× / 1.71× |
| Semantic Scholar Small (minified) | 1.19× / 1.78× | 1.45× / 1.49× | 1.31× / 1.54× | 0.87× / 1.31× (n/c) | 0.86× / 1.24× |
| Semantic Scholar Small (prettified) | 1.12× / 1.56× | 1.24× / 1.20× | 1.08× / 1.23× | 0.93× / 3.65× | 0.79× / 1.17× |
| Twitter Small (minified) | 1.20× / 1.56× | 1.36× / 1.38× | 1.20× / 1.38× | 0.99× / 1.20× (n/c) | 0.96× / 1.18× |
| Twitter Small (prettified) | 1.15× / 1.41× | 1.17× / 1.16× | 1.10× / 1.19× | 1.06× / 1.17× | 1.00× / 1.15× |
| Update Center Small (minified) | 1.14× / 1.31× | 1.35× / 1.27× | 1.15× / 1.30× | 0.77× / 1.19× | 0.77× / 1.20× (n/c) |
| Update Center Small (prettified) | 1.09× / 1.19× | 1.24× / 1.11× | 1.16× / 1.20× | 0.89× / 1.22× (n/c) | 0.92× / 0.97× (n/c) |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 44 | 1 | 3 | 48 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 1 | 0 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 44 | 0 | 4 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 27 | 7 | 14 | 18 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 33 | 3 | 12 | 40 of 48 |
| **Aggregate** | **195** | **12** | **33** | **202 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 44 / 4 / 0 | 41 / 0 / 7 |
| macOS / Clang 23.1 (Apple M1, NEON) | 44 / 2 / 2 | 38 / 0 / 10 |
| **Aggregate** | **232 / 6 / 2** | **223 / 0 / 17** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.27× / 1.51× | 1.46× / 1.48× | 1.32× / 1.66× | 0.91× / 1.69× | 0.98× / 0.96× (n/c) |
| Apache Builds (prettified) | 1.20× / 1.26× | 1.36× / 1.20× | 1.22× / 1.35× | 0.92× / 1.52× (n/c) | 1.09× / 1.08× (n/c) |
| Canada (minified) | 3.29× / 4.31× | 3.55× / 4.24× | 3.22× / 3.97× | 2.32× / 2.86× | 2.82× / 3.29× (n/c) |
| Canada (prettified) | 2.67× / 3.32× | 2.46× / 2.92× | 2.47× / 2.90× | 1.92× / 2.25× (n/c) | 2.08× / 1.84× |
| CitmCatalog (minified) | 1.59× / 1.85× | 1.51× / 1.70× | 1.82× / 1.98× | 1.79× / 2.90× (n/c) | 1.70× / 1.69× |
| CitmCatalog (prettified) | 1.96× / 2.34× | 2.10× / 2.19× | 1.92× / 2.17× | 1.70× / 2.09× | 1.89× / 1.89× |
| Discord (minified) | 1.30× / 1.43× | 1.41× / 1.41× | 1.34× / 1.65× | 1.32× / 1.62× (n/c) | 1.24× / 1.34× (n/c) |
| Discord (prettified) | 1.21× / 1.31× | 1.31× / 1.25× | 1.24× / 1.45× | 1.00× / 1.44× (n/c) | 1.22× / 1.12× (n/c) |
| Github Events (minified) | 1.28× / 1.66× | 1.48× / 1.71× | 1.31× / 1.71× | 1.06× / 1.77× (n/c) | 1.03× / 1.26× |
| Github Events (prettified) | 1.27× / 1.47× | 1.41× / 1.52× | 1.34× / 1.53× | 1.16× / 2.98× (n/c) | 1.28× / 1.31× |
| Google Maps Response (minified) | 1.19× / 2.58× | 1.19× / 1.34× | 1.03× / 1.32× | 1.01× / 1.39× (n/c) | 0.91× / 1.12× |
| Google Maps Response (prettified) | 0.99× / 1.93× | 1.00× / 1.05× | 0.90× / 1.18× | 1.08× / 1.58× | 1.01× / 1.08× |
| Instruments (minified) | 1.69× / 1.79× | 1.59× / 1.63× | 1.46× / 1.58× | 1.22× / 1.44× (n/c) | 1.57× / 1.39× |
| Instruments (prettified) | 1.44× / 1.49× | 1.39× / 1.38× | 1.34× / 1.44× | 1.09× / 1.19× (n/c) | 1.40× / 1.21× |
| Marine IK (minified) | 6.13× / 7.16× | 5.92× / 7.11× | 5.60× / 6.65× | 6.21× / 6.20× (n/c) | 4.69× / 5.67× |
| Marine IK (prettified) | 2.66× / 3.17× | 2.45× / 2.76× | 2.55× / 3.00× | 2.04× / 2.49× | 2.09× / 2.55× |
| Mesh (minified) | 1.37× / 1.67× | 1.44× / 1.67× | 1.49× / 1.64× | 1.17× / 1.37× (n/c) | 1.74× / 2.18× (n/c) |
| Mesh (prettified) | 1.02× / 1.20× | 1.15× / 1.32× | 1.30× / 1.39× | 1.31× / 1.49× (n/c) | 1.14× / 1.27× |
| Semantic Scholar (minified) | 1.26× / 1.50× | 1.33× / 1.41× | 1.32× / 1.45× | 1.19× / 1.33× | 1.04× / 1.58× |
| Semantic Scholar (prettified) | 1.25× / 1.40× | 1.26× / 1.27× | 1.24× / 1.32× | 1.23× / 1.32× (n/c) | 1.17× / 1.50× (n/c) |
| Twitter (minified) | 1.38× / 2.41× | 1.40× / 1.72× | 1.34× / 1.73× | 1.01× / 1.49× (n/c) | 1.20× / 1.71× |
| Twitter (prettified) | 1.39× / 2.10× | 1.36× / 1.58× | 1.30× / 1.55× | 1.24× / 1.96× (n/c) | 1.22× / 1.75× |
| Update Center (minified) | 1.00× / 1.17× | 1.06× / 1.02× | 0.98× / 1.11× | 0.70× / 1.08× | 0.61× / 1.25× |
| Update Center (prettified) | 1.02× / 1.15× | 1.07× / 1.03× | 0.98× / 1.12× | 1.03× / 1.11× (n/c) | 0.75× / 1.28× |
| Apache Builds Small (minified) | 1.20× / 1.28× | 1.55× / 1.50× | 1.46× / 1.63× | 0.76× / 1.46× (n/c) | 0.84× / 1.02× |
| Apache Builds Small (prettified) | 1.03× / 1.22× | 1.23× / 1.08× | 1.27× / 1.30× | 0.76× / 1.66× (n/c) | 0.89× / 1.00× |
| Canada Small (minified) | 2.34× / 3.47× | 2.72× / 3.09× | 2.55× / 3.06× | 2.59× / 2.47× | 1.91× / 2.32× |
| Canada Small (prettified) | 1.93× / 2.68× | 1.94× / 2.18× | 1.80× / 2.14× | 1.53× / 1.74× (n/c) | 1.60× / 1.78× |
| CitmCatalog Small (minified) | 1.42× / 1.83× | 1.51× / 1.61× | 1.46× / 1.71× | 1.43× / 1.37× | 1.24× / 1.44× |
| CitmCatalog Small (prettified) | 1.40× / 1.80× | 1.43× / 1.43× | 1.37× / 1.47× | 1.11× / 1.49× (n/c) | 1.48× / 1.36× |
| Discord Small (minified) | 1.35× / 1.20× | 1.43× / 1.29× | 1.38× / 1.42× | 1.14× / 1.30× | 1.08× / 1.21× |
| Discord Small (prettified) | 1.17× / 1.04× | 1.27× / 1.09× | 1.24× / 1.25× | 0.97× / 1.18× (n/c) | 1.03× / 1.02× |
| Github Events Small (minified) | 1.14× / 1.05× | 1.57× / 1.47× | 1.33× / 1.52× | 0.46× / 1.45× (n/c) | 1.04× / 1.09× |
| Github Events Small (prettified) | 1.14× / 1.24× | 1.32× / 1.20× | 1.20× / 1.25× | 0.54× / 0.95× (n/c) | 0.96× / 0.98× |
| Google Maps Response Small (minified) | 1.18× / 2.44× | 1.25× / 1.36× | 1.16× / 1.44× | 0.85× / 1.34× (n/c) | 0.77× / 1.18× |
| Google Maps Response Small (prettified) | 0.98× / 1.94× | 1.07× / 1.06× | 0.96× / 1.08× | 0.96× / 1.27× | 1.00× / 1.00× |
| Instruments Small (minified) | 1.76× / 1.49× | 1.70× / 1.71× | 1.62× / 1.68× | 1.42× / 1.54× | 1.44× / 1.51× |
| Instruments Small (prettified) | 1.34× / 1.20× | 1.42× / 1.39× | 1.38× / 1.38× | 0.49× / 1.02× (n/c) | 1.29× / 1.39× |
| Marine IK Small (minified) | 2.27× / 2.22× | 2.94× / 3.01× | 2.83× / 3.65× | 2.37× / 2.82× | 2.59× / 3.04× |
| Marine IK Small (prettified) | 1.74× / 1.85× | 1.99× / 2.10× | 1.81× / 2.26× | 1.74× / 1.91× | 1.64× / 1.71× |
| Mesh Small (minified) | 1.36× / 1.50× | 1.32× / 1.39× | 1.36× / 1.38× | 1.35× / 1.42× (n/c) | 1.23× / 1.47× |
| Mesh Small (prettified) | 0.96× / 1.10× | 1.13× / 1.21× | 1.17× / 1.09× | 0.81× / 0.96× (n/c) | 1.19× / 1.20× |
| Semantic Scholar Small (minified) | 1.19× / 1.71× | 1.48× / 1.46× | 1.29× / 1.49× | 0.97× / 1.17× | 0.87× / 1.19× |
| Semantic Scholar Small (prettified) | 1.14× / 1.55× | 1.21× / 1.16× | 1.06× / 1.18× | 0.73× / 1.05× (n/c) | 0.88× / 1.26× |
| Twitter Small (minified) | 1.23× / 1.61× | 1.37× / 1.37× | 1.26× / 1.41× | 1.03× / 1.26× | 0.90× / 1.19× |
| Twitter Small (prettified) | 1.19× / 1.42× | 1.19× / 1.20× | 1.10× / 1.15× | 1.15× / 1.29× | 1.12× / 1.38× |
| Update Center Small (minified) | 1.17× / 1.33× | 1.36× / 1.29× | 1.13× / 1.28× | 0.84× / 1.10× (n/c) | 0.74× / 1.25× |
| Update Center Small (prettified) | 1.07× / 1.18× | 1.26× / 1.09× | 1.15× / 1.20× | 0.81× / 1.44× | 0.76× / 1.22× (n/c) |

### 2.7 Validation

The sweep's "Validate" test checks a 617 KiB document for well-formedness without materializing anything, against Glaze's validator; simdjson is not registered for it, and it runs freshly allocated only. Jsonifier answers it with a dedicated bit-mask scanner that builds no tape; the tape-based validator runs only when that scanner rejects a document, to locate the error. Jsonifier wins on four of the five builds, by 1.31× to 2.66×, and loses on macOS/GCC (0.96×), where its result did not converge:

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 5,244 | 2,429 | 2.16× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 5,047 | 2,655 | 1.90× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 5,703 | 2,144 | 2.66× | Win |
| macOS / GCC 16.2 (Apple M1, NEON) | 1,496 (n/c) | 1,561 | 0.96× | Loss |
| macOS / Clang 23.1 (Apple M1, NEON) | 2,094 | 1,599 | 1.31× | Win |

### 2.8 AVX-512 builds

Every result above comes from AVX2 and NEON builds. The same tests also ran on six AVX-512 builds on cloud-hosted CI runners on December 26, 2026: Windows / MSVC 19.52, Linux / Clang 24.0 and Linux / GCC 16.2 on an AMD EPYC 9V45 (Zen 5), from the Json-Performance branch `benchmarking-avx512-amd-main`, and the same three compilers on Intel Xeons, from `benchmarking-avx512-intel-main`. The two Linux Intel builds ran on a Xeon 6975P-C and the Windows one on a Xeon Platinum 8573C, an older processor. The library commits are those of §2.1 except Jsonifier, at [7a2065d](https://github.com/nihilai-collective/jsonifier/commit/7a2065d), whose library code is identical to 0dbf0aa. Both Jsonifier paths run their AVX-512 kernels, and simdjson runs its `icelake` kernel. Sampling, convergence limits and verdicts are as in §2.1. The runners are shared virtual machines that differ from the AVX2 machine in CPU and operating system, so a result here cannot be set against the matching AVX2 result to isolate the instruction set, and the two Intel systems should not be compared with each other; every comparison below is within one build.

- **Full parses: the same split.** Freshly allocated, across the 288 corpus tests the fused path wins 239, 12 are ties and the tape wins 37; reused, 242, 8 and 38. On minified documents the fused path wins 133 of 144, with 5 ties, and on prettified ones 106 of 144, with 7 ties. The tape's wins sit in the same number-heavy documents as on AVX2: prettified Marine IK, Mesh and Canada and their Small copies account for 28 of the 37. AMD gives the tape 22 of them and Intel 15.
- **Against simdjson, the faster Jsonifier path wins 316 of 318 tests freshly allocated and 292 of 294 reused.** Freshly allocated it loses minified Semantic Scholar (0.95×, neither side converged) and ties prettified Twitter Small, both on AMD Windows / MSVC. Reused it ties prettified Update Center on that build and loses prettified Mesh on Intel Linux / GCC (0.99×). The fused path alone wins 314 and 288.
- **Stage 1 + reflection on Linux / GCC.** Against simdjson's reflection reader, two-stage Jsonifier wins 37 of the 48 corpus tests on each processor freshly allocated, ties 1 and loses 10, mostly forms of Github Events, Update Center and Semantic Scholar, down to 0.76× (prettified Github Events on AMD). Reused it wins 39 on each, with 1 tie and 8 losses on AMD and 4 ties and 5 losses on Intel. The fused path beats the reflection reader on 47 of 48 on AMD and 46 on Intel freshly allocated, and on all 48 on both reused.
- **Partial reading: the tape earns its keep here.** The fused path wins 186 of the 288 sparse tests freshly allocated, 15 are ties and the tape wins 87; reused, 190, 14 and 84. The tape takes 51 of its 87 on AMD and 36 on Intel. It wins prettified Google Maps Response, both forms of Update Center, and the prettified Small copies of Google Maps Response, Mesh and Semantic Scholar on all six builds, by up to 1.42× (prettified Google Maps Response on Intel Linux / GCC). The fused path keeps the documents whose skipped content is mostly numbers, by up to 6.09× (minified Marine IK on AMD Linux / Clang). Against simdjson, the faster path wins 285, ties 2 and loses 1 freshly allocated, and wins 282, ties 4 and loses 2 reused; the fused path alone wins 265 and 252.
- **Validation.** Jsonifier wins on all six builds, by 1.77× to 2.44× on AMD and 2.25× to 2.79× on Intel.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 37 | 3 | 8 | 44 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 37 | 3 | 8 | 46 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 41 | 1 | 6 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 37 | 4 | 7 | 42 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 42 | 1 | 5 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 45 | 0 | 3 | 48 of 48 |
| **Aggregate** | **239** | **12** | **37** | **275 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 51 / 1 / 1 | 51 / 1 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 53 / 0 / 0 | 52 / 0 / 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 52 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| **Aggregate** | **316 / 1 / 1** | **314 / 1 / 3** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,833 | n/a | 378 | n/a | n/a | Win |
| Double (POD) | 917 | n/a | 358 | n/a | n/a | Win |
| Int64 (POD) | 1,502 | n/a | 287 | n/a | n/a | Win |
| String (POD) | 709 | n/a | 466 | n/a | n/a | Win |
| Uint64 (POD) | 1,409 | n/a | 299 | n/a | n/a | Win |
| Apache Builds (minified) | 878 | 787 | 705 | 1.12× | Fused | Win |
| Apache Builds (prettified) | 987 | 871 | 908 | 1.13× | Fused | Win |
| Canada (minified) | 216 | 214 (n/c) | 170 | 1.01× | Tie | Win |
| Canada (prettified) | 491 | 512 | 406 | 0.96× | Two-stage | Win |
| CitmCatalog (minified) | 1,139 | 955 | 560 | 1.19× | Fused | Win |
| CitmCatalog (prettified) | 2,075 | 1,897 | 1,193 | 1.09× | Fused | Win |
| Discord (minified) | 1,074 | 912 | 687 | 1.18× | Fused | Win |
| Discord (prettified) | 1,367 | 1,315 | 1,060 | 1.04× | Fused | Win |
| Github Events (minified) | 1,012 | 968 | 615 | 1.05× | Fused | Win |
| Github Events (prettified) | 1,153 | 1,076 | 741 | 1.07× | Fused | Win |
| Google Maps Response (minified) | 1,261 | 988 | 599 | 1.28× | Fused | Win |
| Google Maps Response (prettified) | 2,070 | 1,853 | 1,197 | 1.12× | Fused | Win |
| Instruments (minified) | 1,432 | 1,040 | 753 | 1.38× | Fused | Win |
| Instruments (prettified) | 1,780 | 1,687 | 1,254 | 1.05× | Fused | Win |
| Marine IK (minified) | 575 | 483 (n/c) | 190 (n/c) | 1.19× | Fused | Win |
| Marine IK (prettified) | 1,456 | 1,833 | 712 | 0.79× | Two-stage | Win |
| Mesh (minified) | 1,024 | 977 | 511 | 1.05× | Fused | Win |
| Mesh (prettified) | 1,223 | 1,492 | 796 | 0.82× | Two-stage | Win |
| Semantic Scholar (minified) | 505 (n/c) | 482 | 529 (n/c) | 1.05× | Tie | Loss |
| Semantic Scholar (prettified) | 676 (n/c) | 603 | 586 | 1.12× | Fused | Win |
| Twitter (minified) | 1,247 | 1,067 | 966 | 1.17× | Fused | Win |
| Twitter (prettified) | 1,386 | 1,312 | 1,269 | 1.06× | Fused | Win |
| Update Center (minified) | 625 | 581 | 550 | 1.07× | Fused | Win |
| Update Center (prettified) | 730 | 761 | 710 | 0.96× | Two-stage | Win |
| Apache Builds Small (minified) | 1,107 | 996 | 729 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 1,211 | 1,153 | 906 | 1.05× | Fused | Win |
| Canada Small (minified) | 210 | 219 | 165 | 0.96× | Two-stage | Win |
| Canada Small (prettified) | 491 | 519 | 403 | 0.95× | Two-stage | Win |
| CitmCatalog Small (minified) | 591 | 521 | 424 | 1.13× | Fused | Win |
| CitmCatalog Small (prettified) | 936 | 871 | 735 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,046 | 881 | 659 | 1.19× | Fused | Win |
| Discord Small (prettified) | 1,211 | 1,100 | 869 | 1.10× | Fused | Win |
| Github Events Small (minified) | 1,090 | 894 | 581 | 1.22× | Fused | Win |
| Github Events Small (prettified) | 1,139 | 1,055 | 733 | 1.08× | Fused | Win |
| Google Maps Response Small (minified) | 1,188 | 920 | 552 | 1.29× | Fused | Win |
| Google Maps Response Small (prettified) | 1,965 | 1,780 | 1,185 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,347 | 1,002 | 736 | 1.34× | Fused | Win |
| Instruments Small (prettified) | 1,859 | 1,692 | 1,220 | 1.10× | Fused | Win |
| Marine IK Small (minified) | 233 | 216 | 175 | 1.08× | Fused | Win |
| Marine IK Small (prettified) | 757 | 814 | 673 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 271 | 267 | 179 | 1.01× | Fused | Win |
| Mesh Small (prettified) | 432 | 490 | 320 | 0.88× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,340 | 1,162 | 888 | 1.15× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,453 | 1,331 | 1,060 | 1.09× | Fused | Win |
| Twitter Small (minified) | 1,329 | 1,076 | 1,176 | 1.23× | Fused | Win |
| Twitter Small (prettified) | 1,454 | 1,369 | 1,458 | 1.06× | Fused | Tie |
| Update Center Small (minified) | 1,303 | 1,184 | 1,065 | 1.10× | Fused | Win |
| Update Center Small (prettified) | 1,330 | 1,333 | 1,272 | 1.00× | Tie | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,856 | n/a | 496 | n/a | n/a | Win |
| Double (POD) | 1,350 | n/a | 438 | n/a | n/a | Win |
| Int64 (POD) | 1,951 | n/a | 366 | n/a | n/a | Win |
| String (POD) | 1,803 | n/a | 849 | n/a | n/a | Win |
| Uint64 (POD) | 2,009 | n/a | 347 | n/a | n/a | Win |
| Apache Builds (minified) | 1,733 | 1,629 | 1,363 | 1.06× | Fused | Win |
| Apache Builds (prettified) | 2,011 | 1,752 | 1,699 | 1.15× | Fused | Win |
| Canada (minified) | 844 | 870 | 761 | 0.97× | Two-stage | Win |
| Canada (prettified) | 1,834 | 1,854 | 1,590 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 1,962 | 1,768 | 1,341 | 1.11× | Fused | Win |
| CitmCatalog (prettified) | 3,542 | 3,529 | 2,814 | 1.00× | Tie | Win |
| Discord (minified) | 2,208 | 1,982 | 1,449 | 1.11× | Fused | Win |
| Discord (prettified) | 2,787 | 2,626 | 2,142 | 1.06× | Fused | Win |
| Github Events (minified) | 2,083 | 1,791 | 1,614 | 1.16× | Fused | Win |
| Github Events (prettified) | 2,151 | 1,980 | 1,953 | 1.09× | Fused | Win |
| Google Maps Response (minified) | 2,148 | 1,845 | 1,247 | 1.16× | Fused | Win |
| Google Maps Response (prettified) | 3,520 | 3,150 | 2,565 | 1.12× | Fused | Win |
| Instruments (minified) | 2,739 | 2,434 | 1,637 | 1.12× | Fused | Win |
| Instruments (prettified) | 3,794 | 3,718 | 2,642 | 1.02× | Fused | Win |
| Marine IK (minified) | 851 | 782 | 613 | 1.09× | Fused | Win |
| Marine IK (prettified) | 2,488 | 2,617 | 2,273 | 0.95× | Two-stage | Win |
| Mesh (minified) | 1,383 | 1,323 | 1,116 | 1.05× | Fused | Win |
| Mesh (prettified) | 1,983 | 2,202 | 1,731 | 0.90× | Two-stage | Win |
| Semantic Scholar (minified) | 1,223 | 1,097 (n/c) | 964 | 1.11× | Fused | Win |
| Semantic Scholar (prettified) | 1,402 (n/c) | 1,099 | 1,097 (n/c) | 1.28× | Fused | Win |
| Twitter (minified) | 1,921 | 1,820 | 1,640 | 1.06× | Fused | Win |
| Twitter (prettified) | 2,425 | 2,340 | 2,180 | 1.04× | Fused | Win |
| Update Center (minified) | 1,132 | 1,016 | 882 | 1.11× | Fused | Win |
| Update Center (prettified) | 1,339 | 1,240 | 1,141 | 1.08× | Fused | Win |
| Apache Builds Small (minified) | 3,045 | 2,591 | 2,026 | 1.18× | Fused | Win |
| Apache Builds Small (prettified) | 3,176 | 2,983 | 2,521 | 1.06× | Fused | Win |
| Canada Small (minified) | 912 | 912 | 695 | 1.00× | Tie | Win |
| Canada Small (prettified) | 1,922 | 1,989 | 1,602 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,843 | 1,614 | 1,244 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 2,513 | 2,574 | 2,158 | 0.98× | Two-stage | Win |
| Discord Small (minified) | 2,100 | 1,830 | 1,417 | 1.15× | Fused | Win |
| Discord Small (prettified) | 2,452 | 2,435 | 1,904 | 1.01× | Fused | Win |
| Github Events Small (minified) | 2,486 | 2,038 | 1,668 | 1.22× | Fused | Win |
| Github Events Small (prettified) | 2,745 | 2,594 | 2,002 | 1.06× | Fused | Win |
| Google Maps Response Small (minified) | 2,343 | 2,057 | 1,402 | 1.14× | Fused | Win |
| Google Maps Response Small (prettified) | 3,484 | 3,206 | 2,701 | 1.09× | Fused | Win |
| Instruments Small (minified) | 2,830 | 2,412 | 1,566 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 3,787 | 3,756 | 2,549 | 1.01× | Tie | Win |
| Marine IK Small (minified) | 1,018 | 868 | 581 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 2,678 | 3,095 | 2,193 | 0.87× | Two-stage | Win |
| Mesh Small (minified) | 1,202 | 1,136 | 826 | 1.06× | Fused | Win |
| Mesh Small (prettified) | 1,776 | 1,919 | 1,434 | 0.93× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,400 | 3,027 | 2,250 | 1.12× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,823 | 3,449 | 2,703 | 1.11× | Fused | Win |
| Twitter Small (minified) | 2,646 | 2,352 | 2,000 | 1.13× | Fused | Win |
| Twitter Small (prettified) | 3,079 | 2,849 | 2,576 | 1.08× | Fused | Win |
| Update Center Small (minified) | 4,356 | 2,770 | 2,683 | 1.57× | Fused | Win |
| Update Center Small (prettified) | 3,975 | 3,427 | 3,119 | 1.16× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 5,595 | n/a | 548 | n/a | n/a | Win |
| Double (POD) | 1,643 | n/a | 438 | n/a | n/a | Win |
| Int64 (POD) | 2,334 | n/a | 353 | n/a | n/a | Win |
| String (POD) | 1,895 | n/a | 704 | n/a | n/a | Win |
| Uint64 (POD) | 2,395 | n/a | 343 | n/a | n/a | Win |
| Apache Builds (minified) | 1,815 | 1,663 | 1,403 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 2,017 | 1,778 | 1,744 | 1.13× | Fused | Win |
| Canada (minified) | 921 | 870 | 724 | 1.06× | Fused | Win |
| Canada (prettified) | 1,896 | 1,914 | 1,652 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 2,324 | 2,031 | 1,500 | 1.14× | Fused | Win |
| CitmCatalog (prettified) | 4,037 | 3,971 | 3,040 | 1.02× | Fused | Win |
| Discord (minified) | 2,344 | 2,081 | 1,453 | 1.13× | Fused | Win |
| Discord (prettified) | 2,935 | 2,702 | 2,152 | 1.09× | Fused | Win |
| Github Events (minified) | 2,049 | 1,643 | 1,694 | 1.25× | Fused | Win |
| Github Events (prettified) | 2,320 | 1,716 | 1,940 | 1.35× | Fused | Win |
| Google Maps Response (minified) | 2,189 | 1,860 | 1,278 | 1.18× | Fused | Win |
| Google Maps Response (prettified) | 3,324 | 3,193 | 2,533 | 1.04× | Fused | Win |
| Instruments (minified) | 2,828 | 2,626 | 1,508 | 1.08× | Fused | Win |
| Instruments (prettified) | 3,786 | 3,829 | 2,367 | 0.99× | Two-stage | Win |
| Marine IK (minified) | 824 | 760 | 642 | 1.08× | Fused | Win |
| Marine IK (prettified) | 2,751 | 2,689 | 2,219 | 1.02× | Fused | Win |
| Mesh (minified) | 1,467 | 1,258 | 1,170 | 1.17× | Fused | Win |
| Mesh (prettified) | 1,959 | 1,935 | 1,708 | 1.01× | Fused | Win |
| Semantic Scholar (minified) | 950 (n/c) | 976 (n/c) | 844 (n/c) | 0.97× | Two-stage | Win |
| Semantic Scholar (prettified) | 1,288 | 1,052 | 1,125 | 1.22× | Fused | Win |
| Twitter (minified) | 1,971 | 1,666 | 1,403 | 1.18× | Fused | Win |
| Twitter (prettified) | 2,322 | 2,019 | 1,869 | 1.15× | Fused | Win |
| Update Center (minified) | 1,111 | 940 | 873 | 1.18× | Fused | Win |
| Update Center (prettified) | 1,408 | 1,085 | 1,130 | 1.30× | Fused | Win |
| Apache Builds Small (minified) | 2,426 | 2,423 | 1,984 | 1.00× | Tie | Win |
| Apache Builds Small (prettified) | 3,048 | 2,548 | 2,451 | 1.20× | Fused | Win |
| Canada Small (minified) | 982 | 920 | 738 | 1.07× | Fused | Win |
| Canada Small (prettified) | 1,992 | 2,014 | 1,632 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,139 | 1,679 | 1,297 | 1.27× | Fused | Win |
| CitmCatalog Small (prettified) | 2,913 | 2,651 | 2,227 | 1.10× | Fused | Win |
| Discord Small (minified) | 2,161 | 1,825 | 1,321 | 1.18× | Fused | Win |
| Discord Small (prettified) | 2,449 | 2,204 | 1,712 | 1.11× | Fused | Win |
| Github Events Small (minified) | 2,476 | 1,797 | 1,651 | 1.38× | Fused | Win |
| Github Events Small (prettified) | 2,554 | 1,990 | 2,157 | 1.28× | Fused | Win |
| Google Maps Response Small (minified) | 2,356 | 1,935 | 1,338 | 1.22× | Fused | Win |
| Google Maps Response Small (prettified) | 3,313 | 3,190 | 2,516 | 1.04× | Fused | Win |
| Instruments Small (minified) | 2,921 | 2,424 | 1,258 | 1.21× | Fused | Win |
| Instruments Small (prettified) | 3,788 | 3,658 | 2,066 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 971 | 864 | 580 | 1.12× | Fused | Win |
| Marine IK Small (prettified) | 2,783 | 2,952 | 2,100 | 0.94× | Two-stage | Win |
| Mesh Small (minified) | 1,335 | 1,179 | 782 | 1.13× | Fused | Win |
| Mesh Small (prettified) | 1,694 | 2,022 | 1,372 | 0.84× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,007 | 2,369 | 2,125 | 1.27× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,239 | 2,584 | 2,525 | 1.25× | Fused | Win |
| Twitter Small (minified) | 2,690 | 2,041 | 1,696 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 2,935 | 2,496 | 2,186 | 1.18× | Fused | Win |
| Update Center Small (minified) | 3,979 | 2,591 | 2,657 | 1.54× | Fused | Win |
| Update Center Small (prettified) | 3,563 | 2,620 | 3,006 | 1.36× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,483 | n/a | 305 | n/a | n/a | Win |
| Double (POD) | 717 | n/a | 194 | n/a | n/a | Win |
| Int64 (POD) | 1,187 | n/a | 247 | n/a | n/a | Win |
| String (POD) | 664 | n/a | 458 | n/a | n/a | Win |
| Uint64 (POD) | 1,221 | n/a | 242 | n/a | n/a | Win |
| Apache Builds (minified) | 558 | 513 | 460 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 776 | 688 | 597 | 1.13× | Fused | Win |
| Canada (minified) | 421 | 421 | 288 | 1.00× | Tie | Win |
| Canada (prettified) | 947 (n/c) | 957 | 642 | 0.99× | Tie | Win |
| CitmCatalog (minified) | 1,106 | 871 | 452 | 1.27× | Fused | Win |
| CitmCatalog (prettified) | 1,780 | 1,763 | 926 | 1.01× | Tie | Win |
| Discord (minified) | 841 | 699 | 502 | 1.20× | Fused | Win |
| Discord (prettified) | 1,037 | 972 | 735 | 1.07× | Fused | Win |
| Github Events (minified) | 743 | 661 | 493 | 1.12× | Fused | Win |
| Github Events (prettified) | 856 | 774 | 578 | 1.11× | Fused | Win |
| Google Maps Response (minified) | 1,025 | 848 | 404 | 1.21× | Fused | Win |
| Google Maps Response (prettified) | 1,748 (n/c) | 1,545 | 838 | 1.13× | Fused | Win |
| Instruments (minified) | 1,413 | 1,038 | 619 | 1.36× | Fused | Win |
| Instruments (prettified) | 1,771 | 1,632 | 990 (n/c) | 1.09× | Fused | Win |
| Marine IK (minified) | 455 | 397 | 247 | 1.15× | Fused | Win |
| Marine IK (prettified) | 1,191 | 1,409 | 936 | 0.85× | Two-stage | Win |
| Mesh (minified) | 816 | 719 (n/c) | 573 | 1.14× | Fused | Win |
| Mesh (prettified) | 1,006 | 1,174 | 921 | 0.86× | Two-stage | Win |
| Semantic Scholar (minified) | 579 (n/c) | 510 | 446 (n/c) | 1.13× | Fused | Win |
| Semantic Scholar (prettified) | 655 (n/c) | 587 | 551 (n/c) | 1.12× | Fused | Win |
| Twitter (minified) | 904 | 778 | 636 | 1.16× | Fused | Win |
| Twitter (prettified) | 1,093 | 966 | 771 | 1.13× | Fused | Win |
| Update Center (minified) | 513 | 446 | 368 | 1.15× | Fused | Win |
| Update Center (prettified) | 592 | 534 | 494 | 1.11× | Fused | Win |
| Apache Builds Small (minified) | 873 | 780 | 489 | 1.12× | Fused | Win |
| Apache Builds Small (prettified) | 996 | 921 | 625 | 1.08× | Fused | Win |
| Canada Small (minified) | 339 | 342 | 204 | 0.99× | Two-stage | Win |
| Canada Small (prettified) | 746 | 771 | 459 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 295 | 428 | 329 | 0.69× | Two-stage | Win |
| CitmCatalog Small (prettified) | 786 | 769 | 587 | 1.02× | Tie | Win |
| Discord Small (minified) | 742 | 626 | 424 | 1.18× | Fused | Win |
| Discord Small (prettified) | 846 | 816 | 555 | 1.04× | Fused | Win |
| Github Events Small (minified) | 756 | 634 | 418 | 1.19× | Fused | Win |
| Github Events Small (prettified) | 838 | 772 | 530 | 1.08× | Fused | Win |
| Google Maps Response Small (minified) | 872 | 689 | 357 | 1.27× | Fused | Win |
| Google Maps Response Small (prettified) | 1,430 | 1,271 | 721 | 1.13× | Fused | Win |
| Instruments Small (minified) | 1,386 | 957 | 528 | 1.45× | Fused | Win |
| Instruments Small (prettified) | 1,645 | 1,482 | 875 | 1.11× | Fused | Win |
| Marine IK Small (minified) | 307 | 279 | 180 | 1.10× | Fused | Win |
| Marine IK Small (prettified) | 859 | 1,051 | 676 | 0.82× | Two-stage | Win |
| Mesh Small (minified) | 393 | 367 | 186 | 1.07× | Fused | Win |
| Mesh Small (prettified) | 559 | 627 | 336 | 0.89× | Two-stage | Win |
| Semantic Scholar Small (minified) | 882 | 763 | 566 | 1.16× | Fused | Win |
| Semantic Scholar Small (prettified) | 940 | 896 | 694 | 1.05× | Fused | Win |
| Twitter Small (minified) | 990 | 787 | 749 | 1.26× | Fused | Win |
| Twitter Small (prettified) | 1,046 | 1,008 | 988 | 1.04× | Fused | Win |
| Update Center Small (minified) | 916 | 834 | 743 | 1.10× | Fused | Win |
| Update Center Small (prettified) | 982 | 917 | 859 | 1.07× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,911 | n/a | 438 | n/a | n/a | Win |
| Double (POD) | 985 | n/a | 340 | n/a | n/a | Win |
| Int64 (POD) | 1,188 | n/a | 262 | n/a | n/a | Win |
| String (POD) | 1,045 | n/a | 675 | n/a | n/a | Win |
| Uint64 (POD) | 1,230 | n/a | 250 | n/a | n/a | Win |
| Apache Builds (minified) | 1,446 | 1,204 | 1,142 | 1.20× | Fused | Win |
| Apache Builds (prettified) | 1,647 | 1,381 | 1,459 | 1.19× | Fused | Win |
| Canada (minified) | 779 | 746 | 618 | 1.04× | Fused | Win |
| Canada (prettified) | 1,629 | 1,611 | 1,391 | 1.01× | Fused | Win |
| CitmCatalog (minified) | 1,602 | 1,345 | 1,064 | 1.19× | Fused | Win |
| CitmCatalog (prettified) | 2,727 | 2,595 | 2,180 | 1.05× | Fused | Win |
| Discord (minified) | 1,751 | 1,533 | 1,132 | 1.14× | Fused | Win |
| Discord (prettified) | 2,217 | 1,988 | 1,675 | 1.12× | Fused | Win |
| Github Events (minified) | 1,343 | 1,243 | 1,059 | 1.08× | Fused | Win |
| Github Events (prettified) | 1,607 | 1,481 | 1,313 | 1.09× | Fused | Win |
| Google Maps Response (minified) | 1,817 | 1,357 | 991 | 1.34× | Fused | Win |
| Google Maps Response (prettified) | 2,528 | 2,334 | 2,005 | 1.08× | Fused | Win |
| Instruments (minified) | 2,008 | 1,893 | 1,487 | 1.06× | Fused | Win |
| Instruments (prettified) | 2,936 | 2,816 | 2,380 | 1.04× | Fused | Win |
| Marine IK (minified) | 616 | 564 | 515 | 1.09× | Fused | Win |
| Marine IK (prettified) | 1,834 | 2,043 | 1,871 | 0.90× | Two-stage | Win |
| Mesh (minified) | 1,176 | 1,052 | 924 | 1.12× | Fused | Win |
| Mesh (prettified) | 1,605 | 1,632 | 1,454 | 0.98× | Two-stage | Win |
| Semantic Scholar (minified) | 1,253 | 1,165 | 1,034 | 1.07× | Fused | Win |
| Semantic Scholar (prettified) | 1,447 | 1,313 | 1,204 | 1.10× | Fused | Win |
| Twitter (minified) | 1,620 | 1,499 | 1,323 | 1.08× | Fused | Win |
| Twitter (prettified) | 1,957 | 1,851 | 1,685 | 1.06× | Fused | Win |
| Update Center (minified) | 912 | 777 | 683 | 1.17× | Fused | Win |
| Update Center (prettified) | 1,084 | 937 | 872 | 1.16× | Fused | Win |
| Apache Builds Small (minified) | 1,781 | 1,405 | 1,177 | 1.27× | Fused | Win |
| Apache Builds Small (prettified) | 1,944 | 1,725 | 1,469 | 1.13× | Fused | Win |
| Canada Small (minified) | 710 | 683 | 540 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,557 | 1,504 | 1,271 | 1.04× | Fused | Win |
| CitmCatalog Small (minified) | 1,046 | 945 | 805 | 1.11× | Fused | Win |
| CitmCatalog Small (prettified) | 1,670 | 1,602 | 1,353 | 1.04× | Fused | Win |
| Discord Small (minified) | 1,213 | 1,104 | 928 | 1.10× | Fused | Win |
| Discord Small (prettified) | 1,551 | 1,478 | 1,236 | 1.05× | Fused | Win |
| Github Events Small (minified) | 1,098 | 1,051 | 835 | 1.04× | Fused | Win |
| Github Events Small (prettified) | 1,305 | 1,243 | 1,041 | 1.05× | Fused | Win |
| Google Maps Response Small (minified) | 1,709 | 1,275 | 964 | 1.34× | Fused | Win |
| Google Maps Response Small (prettified) | 2,481 | 2,214 | 1,920 | 1.12× | Fused | Win |
| Instruments Small (minified) | 1,519 | 1,402 | 1,107 | 1.08× | Fused | Win |
| Instruments Small (prettified) | 2,351 | 2,206 | 1,796 | 1.07× | Fused | Win |
| Marine IK Small (minified) | 633 | 579 | 405 | 1.09× | Fused | Win |
| Marine IK Small (prettified) | 1,679 | 2,112 | 1,501 | 0.80× | Two-stage | Win |
| Mesh Small (minified) | 654 | 634 | 496 | 1.03× | Fused | Win |
| Mesh Small (prettified) | 1,020 | 1,058 | 817 | 0.96× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,667 | 1,494 | 1,255 | 1.12× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,977 | 1,836 | 1,502 | 1.08× | Fused | Win |
| Twitter Small (minified) | 1,213 | 1,239 | 1,070 | 0.98× | Two-stage | Win |
| Twitter Small (prettified) | 1,528 | 1,532 | 1,397 | 1.00× | Tie | Win |
| Update Center Small (minified) | 2,077 | 1,562 | 1,462 | 1.33× | Fused | Win |
| Update Center Small (prettified) | 2,242 | 1,778 | 1,715 | 1.26× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,693 | n/a | 451 | n/a | n/a | Win |
| Double (POD) | 955 | n/a | 328 | n/a | n/a | Win |
| Int64 (POD) | 1,442 | n/a | 280 | n/a | n/a | Win |
| String (POD) | 1,103 | n/a | 511 | n/a | n/a | Win |
| Uint64 (POD) | 1,941 | n/a | 260 | n/a | n/a | Win |
| Apache Builds (minified) | 1,436 | 1,274 | 1,080 | 1.13× | Fused | Win |
| Apache Builds (prettified) | 1,727 | 1,418 | 1,381 | 1.22× | Fused | Win |
| Canada (minified) | 810 | 750 | 645 | 1.08× | Fused | Win |
| Canada (prettified) | 1,672 | 1,623 | 1,449 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 1,827 | 1,529 | 1,136 | 1.19× | Fused | Win |
| CitmCatalog (prettified) | 2,867 | 2,811 | 2,296 | 1.02× | Fused | Win |
| Discord (minified) | 1,852 | 1,564 | 1,155 | 1.18× | Fused | Win |
| Discord (prettified) | 2,288 | 2,166 | 1,625 | 1.06× | Fused | Win |
| Github Events (minified) | 1,419 | 1,287 | 1,140 | 1.10× | Fused | Win |
| Github Events (prettified) | 1,797 | 1,528 | 1,405 | 1.18× | Fused | Win |
| Google Maps Response (minified) | 1,792 | 1,421 | 949 | 1.26× | Fused | Win |
| Google Maps Response (prettified) | 2,625 | 2,434 | 1,876 | 1.08× | Fused | Win |
| Instruments (minified) | 2,104 | 1,993 | 1,328 | 1.06× | Fused | Win |
| Instruments (prettified) | 2,969 | 2,921 | 2,111 | 1.02× | Fused | Win |
| Marine IK (minified) | 635 | 546 | 462 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,930 | 1,995 | 1,696 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,184 | 978 | 907 | 1.21× | Fused | Win |
| Mesh (prettified) | 1,538 | 1,509 | 1,428 | 1.02× | Fused | Win |
| Semantic Scholar (minified) | 1,253 | 1,159 | 1,042 | 1.08× | Fused | Win |
| Semantic Scholar (prettified) | 1,363 | 1,266 | 1,226 | 1.08× | Fused | Win |
| Twitter (minified) | 1,625 | 1,412 | 1,164 | 1.15× | Fused | Win |
| Twitter (prettified) | 1,902 | 1,665 | 1,512 | 1.14× | Fused | Win |
| Update Center (minified) | 890 | 747 | 676 | 1.19× | Fused | Win |
| Update Center (prettified) | 1,040 | 869 | 858 | 1.20× | Fused | Win |
| Apache Builds Small (minified) | 1,588 | 1,356 | 1,087 | 1.17× | Fused | Win |
| Apache Builds Small (prettified) | 1,706 | 1,595 | 1,351 | 1.07× | Fused | Win |
| Canada Small (minified) | 761 | 685 | 575 | 1.11× | Fused | Win |
| Canada Small (prettified) | 1,545 | 1,527 | 1,307 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 1,220 | 1,048 | 825 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 1,690 | 1,667 | 1,404 | 1.01× | Fused | Win |
| Discord Small (minified) | 1,189 | 1,095 | 880 | 1.09× | Fused | Win |
| Discord Small (prettified) | 1,449 | 1,369 | 1,221 | 1.06× | Fused | Win |
| Github Events Small (minified) | 1,099 | 942 | 838 | 1.17× | Fused | Win |
| Github Events Small (prettified) | 1,247 | 1,099 | 1,110 | 1.13× | Fused | Win |
| Google Maps Response Small (minified) | 1,594 | 1,222 | 893 | 1.31× | Fused | Win |
| Google Maps Response Small (prettified) | 2,576 | 2,221 | 1,745 | 1.16× | Fused | Win |
| Instruments Small (minified) | 1,651 | 1,536 | 1,071 | 1.07× | Fused | Win |
| Instruments Small (prettified) | 2,323 | 2,229 | 1,709 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 626 | 571 | 392 | 1.10× | Fused | Win |
| Marine IK Small (prettified) | 1,793 | 1,984 | 1,466 | 0.90× | Two-stage | Win |
| Mesh Small (minified) | 705 | 639 | 486 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 910 | 1,067 | 845 | 0.85× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,559 | 1,444 | 1,182 | 1.08× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,824 | 1,663 | 1,392 | 1.10× | Fused | Win |
| Twitter Small (minified) | 1,249 | 1,098 | 978 | 1.14× | Fused | Win |
| Twitter Small (prettified) | 1,557 | 1,429 | 1,359 | 1.09× | Fused | Win |
| Update Center Small (minified) | 2,127 | 1,724 | 1,419 | 1.23× | Fused | Win |
| Update Center Small (prettified) | 2,221 | 1,735 | 1,643 | 1.28× | Fused | Win |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 38 | 0 | 10 | 44 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 36 | 3 | 9 | 46 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 43 | 2 | 3 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 40 | 1 | 7 | 44 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 41 | 1 | 6 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 44 | 1 | 3 | 47 of 48 |
| **Aggregate** | **242** | **8** | **38** | **276 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 1 / 0 | 48 / 0 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 49 / 0 / 0 | 47 / 0 / 2 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 49 / 0 / 0 | 48 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 48 / 0 / 1 | 47 / 0 / 2 |
| **Aggregate** | **292 / 1 / 1** | **288 / 0 / 6** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,594 | n/a | 522 | n/a | n/a | Win |
| Apache Builds (minified) | 1,356 | 1,190 | 1,045 | 1.14× | Fused | Win |
| Apache Builds (prettified) | 1,518 | 1,353 | 1,351 | 1.12× | Fused | Win |
| Canada (minified) | 219 | 229 | 180 | 0.96× | Two-stage | Win |
| Canada (prettified) | 529 (n/c) | 568 | 432 | 0.93× | Two-stage | Win |
| CitmCatalog (minified) | 1,383 | 1,028 | 536 (n/c) | 1.35× | Fused | Win |
| CitmCatalog (prettified) | 2,308 | 2,237 | 1,207 | 1.03× | Fused | Win |
| Discord (minified) | 1,511 | 1,242 | 922 | 1.22× | Fused | Win |
| Discord (prettified) | 1,851 | 1,646 | 1,300 | 1.12× | Fused | Win |
| Github Events (minified) | 1,695 | 1,366 | 746 | 1.24× | Fused | Win |
| Github Events (prettified) | 1,682 | 1,578 | 883 | 1.07× | Fused | Win |
| Google Maps Response (minified) | 1,433 | 1,095 | 667 | 1.31× | Fused | Win |
| Google Maps Response (prettified) | 2,308 | 1,962 | 1,353 | 1.18× | Fused | Win |
| Instruments (minified) | 1,694 | 1,180 | 848 | 1.44× | Fused | Win |
| Instruments (prettified) | 1,989 | 1,924 | 1,399 | 1.03× | Fused | Win |
| Marine IK (minified) | 645 | 592 | 208 | 1.09× | Fused | Win |
| Marine IK (prettified) | 1,734 | 2,254 | 778 | 0.77× | Two-stage | Win |
| Mesh (minified) | 1,092 | 1,037 | 565 | 1.05× | Fused | Win |
| Mesh (prettified) | 1,263 | 1,642 | 852 | 0.77× | Two-stage | Win |
| Semantic Scholar (minified) | 1,022 | 909 (n/c) | 849 | 1.12× | Fused | Win |
| Semantic Scholar (prettified) | 1,300 (n/c) | 1,149 (n/c) | 1,047 | 1.13× | Fused | Win |
| Twitter (minified) | 1,700 | 1,332 | 1,311 | 1.28× | Fused | Win |
| Twitter (prettified) | 1,862 | 1,711 | 1,660 | 1.09× | Fused | Win |
| Update Center (minified) | 788 | 727 | 701 | 1.08× | Fused | Win |
| Update Center (prettified) | 884 | 912 | 903 | 0.97× | Two-stage | Tie |
| Apache Builds Small (minified) | 1,541 | 1,330 | 1,195 | 1.16× | Fused | Win |
| Apache Builds Small (prettified) | 1,677 | 1,408 | 1,430 | 1.19× | Fused | Win |
| Canada Small (minified) | 228 | 239 | 167 | 0.95× | Two-stage | Win |
| Canada Small (prettified) | 545 | 578 | 409 | 0.94× | Two-stage | Win |
| CitmCatalog Small (minified) | 758 | 654 | 487 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 1,201 | 1,129 | 845 | 1.06× | Fused | Win |
| Discord Small (minified) | 1,497 | 1,148 | 902 | 1.30× | Fused | Win |
| Discord Small (prettified) | 1,660 | 1,514 | 1,207 | 1.10× | Fused | Win |
| Github Events Small (minified) | 1,422 | 1,124 | 691 | 1.27× | Fused | Win |
| Github Events Small (prettified) | 1,484 | 1,407 | 853 | 1.05× | Fused | Win |
| Google Maps Response Small (minified) | 1,335 | 1,060 | 613 | 1.26× | Fused | Win |
| Google Maps Response Small (prettified) | 2,199 | 2,045 | 1,286 | 1.08× | Fused | Win |
| Instruments Small (minified) | 1,452 | 1,101 | 794 | 1.32× | Fused | Win |
| Instruments Small (prettified) | 2,001 | 1,677 | 1,283 | 1.19× | Fused | Win |
| Marine IK Small (minified) | 248 | 238 | 197 | 1.04× | Fused | Win |
| Marine IK Small (prettified) | 806 | 922 | 754 | 0.87× | Two-stage | Win |
| Mesh Small (minified) | 322 | 331 | 290 | 0.97× | Two-stage | Win |
| Mesh Small (prettified) | 555 | 592 | 538 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,681 | 1,454 | 1,206 | 1.16× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,723 | 1,586 | 1,482 | 1.09× | Fused | Win |
| Twitter Small (minified) | 1,791 | 1,376 | 1,540 | 1.30× | Fused | Win |
| Twitter Small (prettified) | 1,872 | 1,634 | 1,853 | 1.15× | Fused | Win |
| Update Center Small (minified) | 1,672 | 1,469 | 1,247 | 1.14× | Fused | Win |
| Update Center Small (prettified) | 1,679 | 1,634 | 1,324 | 1.03× | Fused | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,243 | n/a | 983 | n/a | n/a | Win |
| Apache Builds (minified) | 2,576 | 2,417 | 1,839 | 1.07× | Fused | Win |
| Apache Builds (prettified) | 2,882 | 2,440 | 2,255 | 1.18× | Fused | Win |
| Canada (minified) | 1,023 | 1,107 | 900 | 0.92× | Two-stage | Win |
| Canada (prettified) | 2,158 | 2,190 | 1,935 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 2,505 | 2,046 | 1,655 | 1.22× | Fused | Win |
| CitmCatalog (prettified) | 4,176 | 4,221 | 3,383 | 0.99× | Two-stage | Win |
| Discord (minified) | 3,090 | 2,634 | 1,828 | 1.17× | Fused | Win |
| Discord (prettified) | 3,796 | 3,442 | 2,681 | 1.10× | Fused | Win |
| Github Events (minified) | 2,851 | 2,356 | 1,888 | 1.21× | Fused | Win |
| Github Events (prettified) | 2,812 | 2,620 | 2,239 | 1.07× | Fused | Win |
| Google Maps Response (minified) | 2,320 | 2,030 | 1,347 | 1.14× | Fused | Win |
| Google Maps Response (prettified) | 3,866 | 3,421 | 2,720 | 1.13× | Fused | Win |
| Instruments (minified) | 3,118 | 2,754 | 1,757 | 1.13× | Fused | Win |
| Instruments (prettified) | 4,212 | 4,340 | 2,807 | 0.97× | Two-stage | Win |
| Marine IK (minified) | 963 | 832 | 713 | 1.16× | Fused | Win |
| Marine IK (prettified) | 2,686 | 2,999 | 2,508 | 0.90× | Two-stage | Win |
| Mesh (minified) | 1,471 | 1,447 | 1,247 | 1.02× | Fused | Win |
| Mesh (prettified) | 2,150 | 2,273 | 1,962 | 0.95× | Two-stage | Win |
| Semantic Scholar (minified) | 2,185 | 1,991 (n/c) | 1,678 (n/c) | 1.10× | Fused | Win |
| Semantic Scholar (prettified) | 2,401 (n/c) | 2,105 (n/c) | 1,997 | 1.14× | Fused | Win |
| Twitter (minified) | 2,424 | 2,299 | 2,046 | 1.05× | Fused | Win |
| Twitter (prettified) | 3,015 | 2,909 | 2,691 | 1.04× | Fused | Win |
| Update Center (minified) | 1,680 | 1,447 | 1,286 | 1.16× | Fused | Win |
| Update Center (prettified) | 1,904 | 1,643 | 1,626 | 1.16× | Fused | Win |
| Apache Builds Small (minified) | 3,583 | 3,125 | 2,233 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 3,573 | 3,320 | 2,619 | 1.08× | Fused | Win |
| Canada Small (minified) | 1,066 | 1,068 | 813 | 1.00× | Tie | Win |
| Canada Small (prettified) | 2,273 | 2,366 | 1,808 | 0.96× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,274 | 1,893 | 1,449 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 3,029 | 3,030 | 2,572 | 1.00× | Tie | Win |
| Discord Small (minified) | 2,764 | 2,318 | 1,699 | 1.19× | Fused | Win |
| Discord Small (prettified) | 3,110 | 2,923 | 2,297 | 1.06× | Fused | Win |
| Github Events Small (minified) | 3,403 | 2,647 | 2,101 | 1.29× | Fused | Win |
| Github Events Small (prettified) | 3,624 | 3,345 | 2,522 | 1.08× | Fused | Win |
| Google Maps Response Small (minified) | 2,684 | 2,260 | 1,494 | 1.19× | Fused | Win |
| Google Maps Response Small (prettified) | 3,827 | 3,528 | 2,889 | 1.08× | Fused | Win |
| Instruments Small (minified) | 3,136 | 2,630 | 1,686 | 1.19× | Fused | Win |
| Instruments Small (prettified) | 4,070 | 4,047 | 2,855 | 1.01× | Tie | Win |
| Marine IK Small (minified) | 1,250 | 1,043 | 685 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 3,142 | 3,648 | 2,404 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 1,395 | 1,383 | 1,092 | 1.01× | Fused | Win |
| Mesh Small (prettified) | 2,085 | 2,200 | 1,828 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 4,038 | 3,524 | 2,757 | 1.15× | Fused | Win |
| Semantic Scholar Small (prettified) | 4,200 | 3,973 | 3,124 | 1.06× | Fused | Win |
| Twitter Small (minified) | 2,930 | 2,602 | 2,160 | 1.13× | Fused | Win |
| Twitter Small (prettified) | 3,417 | 3,157 | 2,768 | 1.08× | Fused | Win |
| Update Center Small (minified) | 5,849 | 3,632 | 3,055 | 1.61× | Fused | Win |
| Update Center Small (prettified) | 5,349 | 4,413 | 3,496 | 1.21× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,135 | n/a | 887 | n/a | n/a | Win |
| Apache Builds (minified) | 2,588 | 2,354 | 1,850 | 1.10× | Fused | Win |
| Apache Builds (prettified) | 2,935 | 2,414 | 2,334 | 1.22× | Fused | Win |
| Canada (minified) | 1,117 | 1,050 | 861 | 1.06× | Fused | Win |
| Canada (prettified) | 2,237 | 2,242 | 1,926 | 1.00× | Tie | Win |
| CitmCatalog (minified) | 3,004 | 2,499 | 1,800 | 1.20× | Fused | Win |
| CitmCatalog (prettified) | 4,607 | 4,739 | 3,615 | 0.97× | Two-stage | Win |
| Discord (minified) | 3,214 | 2,702 | 1,773 | 1.19× | Fused | Win |
| Discord (prettified) | 3,695 | 3,428 | 2,502 | 1.08× | Fused | Win |
| Github Events (minified) | 2,952 | 2,026 | 1,969 | 1.46× | Fused | Win |
| Github Events (prettified) | 3,083 | 2,166 | 2,218 | 1.42× | Fused | Win |
| Google Maps Response (minified) | 2,390 | 2,050 | 1,344 | 1.17× | Fused | Win |
| Google Maps Response (prettified) | 3,566 | 3,359 | 2,710 | 1.06× | Fused | Win |
| Instruments (minified) | 3,059 | 2,868 | 1,580 | 1.07× | Fused | Win |
| Instruments (prettified) | 4,138 | 4,087 | 2,471 | 1.01× | Fused | Win |
| Marine IK (minified) | 936 | 855 (n/c) | 728 | 1.09× | Fused | Win |
| Marine IK (prettified) | 2,966 | 2,933 | 2,443 | 1.01× | Fused | Win |
| Mesh (minified) | 1,573 | 1,332 | 1,215 | 1.18× | Fused | Win |
| Mesh (prettified) | 2,078 | 2,069 | 1,905 | 1.00× | Fused | Win |
| Semantic Scholar (minified) | 1,971 | 1,686 | 1,622 | 1.17× | Fused | Win |
| Semantic Scholar (prettified) | 2,279 | 1,826 | 1,882 | 1.25× | Fused | Win |
| Twitter (minified) | 2,486 | 2,004 | 1,691 | 1.24× | Fused | Win |
| Twitter (prettified) | 2,855 | 2,545 | 2,217 | 1.12× | Fused | Win |
| Update Center (minified) | 1,623 | 1,298 | 1,262 | 1.25× | Fused | Win |
| Update Center (prettified) | 1,834 | 1,438 | 1,667 | 1.28× | Fused | Win |
| Apache Builds Small (minified) | 2,752 | 2,754 | 2,157 | 1.00× | Tie | Win |
| Apache Builds Small (prettified) | 3,423 | 2,820 | 2,568 | 1.21× | Fused | Win |
| Canada Small (minified) | 1,160 | 1,114 | 822 | 1.04× | Fused | Win |
| Canada Small (prettified) | 2,362 | 2,333 | 1,841 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 2,646 | 1,968 | 1,482 | 1.34× | Fused | Win |
| CitmCatalog Small (prettified) | 3,352 | 3,008 | 2,590 | 1.11× | Fused | Win |
| Discord Small (minified) | 2,802 | 2,266 | 1,574 | 1.24× | Fused | Win |
| Discord Small (prettified) | 2,909 | 2,594 | 2,074 | 1.12× | Fused | Win |
| Github Events Small (minified) | 3,199 | 2,291 | 2,186 | 1.40× | Fused | Win |
| Github Events Small (prettified) | 3,375 | 2,542 | 2,795 | 1.33× | Fused | Win |
| Google Maps Response Small (minified) | 2,609 | 2,168 | 1,359 | 1.20× | Fused | Win |
| Google Maps Response Small (prettified) | 3,690 | 3,476 | 2,706 | 1.06× | Fused | Win |
| Instruments Small (minified) | 2,990 | 2,618 | 1,404 | 1.14× | Fused | Win |
| Instruments Small (prettified) | 3,903 | 3,775 | 2,263 | 1.03× | Fused | Win |
| Marine IK Small (minified) | 1,164 | 1,019 | 643 | 1.14× | Fused | Win |
| Marine IK Small (prettified) | 3,202 | 3,378 | 2,186 | 0.95× | Two-stage | Win |
| Mesh Small (minified) | 1,456 | 1,342 | 996 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 1,923 | 2,250 | 1,718 | 0.85× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,443 | 2,823 | 2,517 | 1.22× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,595 | 2,953 | 3,194 | 1.22× | Fused | Win |
| Twitter Small (minified) | 3,063 | 2,385 | 1,819 | 1.28× | Fused | Win |
| Twitter Small (prettified) | 3,177 | 2,588 | 2,261 | 1.23× | Fused | Win |
| Update Center Small (minified) | 5,229 | 3,297 | 3,023 | 1.59× | Fused | Win |
| Update Center Small (prettified) | 4,595 | 3,206 | 3,364 | 1.43× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,608 | n/a | 519 | n/a | n/a | Win |
| Apache Builds (minified) | 1,100 | 916 | 725 | 1.20× | Fused | Win |
| Apache Builds (prettified) | 1,322 | 1,028 | 958 | 1.29× | Fused | Win |
| Canada (minified) | 501 | 506 | 327 | 0.99× | Tie | Win |
| Canada (prettified) | 1,086 | 1,126 | 638 | 0.96× | Two-stage | Win |
| CitmCatalog (minified) | 1,345 | 1,014 | 477 | 1.33× | Fused | Win |
| CitmCatalog (prettified) | 2,120 | 1,985 | 996 | 1.07× | Fused | Win |
| Discord (minified) | 1,396 | 1,034 | 645 | 1.35× | Fused | Win |
| Discord (prettified) | 1,493 | 1,390 | 995 | 1.07× | Fused | Win |
| Github Events (minified) | 1,203 | 1,010 | 630 | 1.19× | Fused | Win |
| Github Events (prettified) | 1,327 | 1,130 | 756 | 1.17× | Fused | Win |
| Google Maps Response (minified) | 1,306 | 961 | 464 | 1.36× | Fused | Win |
| Google Maps Response (prettified) | 1,924 | 1,709 | 911 | 1.13× | Fused | Win |
| Instruments (minified) | 1,881 | 1,231 | 656 | 1.53× | Fused | Win |
| Instruments (prettified) | 2,154 (n/c) | 2,076 | 1,164 | 1.04× | Fused | Win |
| Marine IK (minified) | 516 | 455 | 258 | 1.13× | Fused | Win |
| Marine IK (prettified) | 1,331 | 1,634 (n/c) | 1,001 | 0.81× | Two-stage | Win |
| Mesh (minified) | 881 | 785 | 707 | 1.12× | Fused | Win |
| Mesh (prettified) | 1,063 | 1,269 | 1,081 | 0.84× | Two-stage | Win |
| Semantic Scholar (minified) | 991 | 829 | 692 | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 1,111 | 920 | 840 | 1.21× | Fused | Win |
| Twitter (minified) | 1,513 | 1,133 (n/c) | 905 | 1.33× | Fused | Win |
| Twitter (prettified) | 1,590 | 1,422 | 1,247 | 1.12× | Fused | Win |
| Update Center (minified) | 637 (n/c) | 533 | 446 | 1.20× | Fused | Win |
| Update Center (prettified) | 770 | 656 | 601 | 1.17× | Fused | Win |
| Apache Builds Small (minified) | 1,227 | 980 | 759 | 1.25× | Fused | Win |
| Apache Builds Small (prettified) | 1,313 | 1,153 | 936 | 1.14× | Fused | Win |
| Canada Small (minified) | 411 | 417 | 239 | 0.99× | Two-stage | Win |
| Canada Small (prettified) | 866 | 979 | 533 | 0.88× | Two-stage | Win |
| CitmCatalog Small (minified) | 767 | 640 | 386 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 1,106 | 1,085 | 672 | 1.02× | Fused | Win |
| Discord Small (minified) | 1,123 | 871 | 577 | 1.29× | Fused | Win |
| Discord Small (prettified) | 1,206 | 1,117 | 781 | 1.08× | Fused | Win |
| Github Events Small (minified) | 1,093 | 856 | 526 | 1.28× | Fused | Win |
| Github Events Small (prettified) | 1,168 | 1,020 | 674 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 1,111 | 817 | 388 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 1,700 | 1,503 | 798 | 1.13× | Fused | Win |
| Instruments Small (minified) | 1,597 | 1,056 | 587 | 1.51× | Fused | Win |
| Instruments Small (prettified) | 1,851 | 1,670 | 947 | 1.11× | Fused | Win |
| Marine IK Small (minified) | 407 | 355 | 215 | 1.15× | Fused | Win |
| Marine IK Small (prettified) | 1,012 | 1,248 | 774 | 0.81× | Two-stage | Win |
| Mesh Small (minified) | 509 | 483 | 411 | 1.06× | Fused | Win |
| Mesh Small (prettified) | 667 | 789 | 700 | 0.85× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,179 | 941 | 768 | 1.25× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,212 | 1,074 | 952 | 1.13× | Fused | Win |
| Twitter Small (minified) | 1,437 | 1,074 | 969 | 1.34× | Fused | Win |
| Twitter Small (prettified) | 1,387 | 1,283 | 1,227 | 1.08× | Fused | Win |
| Update Center Small (minified) | 1,253 | 1,043 | 847 | 1.20× | Fused | Win |
| Update Center Small (prettified) | 1,279 | 1,142 | 943 | 1.12× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,955 | n/a | 787 | n/a | n/a | Win |
| Apache Builds (minified) | 2,392 | 1,844 | 1,646 | 1.30× | Fused | Win |
| Apache Builds (prettified) | 2,562 | 2,027 | 2,084 | 1.26× | Fused | Win |
| Canada (minified) | 968 | 919 | 749 | 1.05× | Fused | Win |
| Canada (prettified) | 1,955 | 1,931 | 1,680 | 1.01× | Fused | Win |
| CitmCatalog (minified) | 1,988 | 1,644 | 1,314 | 1.21× | Fused | Win |
| CitmCatalog (prettified) | 3,233 | 3,111 | 2,670 | 1.04× | Fused | Win |
| Discord (minified) | 2,455 | 2,035 | 1,480 | 1.21× | Fused | Win |
| Discord (prettified) | 2,948 | 2,583 | 2,119 | 1.14× | Fused | Win |
| Github Events (minified) | 1,850 | 1,684 | 1,387 | 1.10× | Fused | Win |
| Github Events (prettified) | 2,182 | 1,928 | 1,670 | 1.13× | Fused | Win |
| Google Maps Response (minified) | 2,107 | 1,513 | 1,078 | 1.39× | Fused | Win |
| Google Maps Response (prettified) | 2,771 | 2,534 | 2,173 | 1.09× | Fused | Win |
| Instruments (minified) | 2,319 | 2,158 | 1,620 | 1.07× | Fused | Win |
| Instruments (prettified) | 3,308 | 3,136 | 2,573 | 1.05× | Fused | Win |
| Marine IK (minified) | 713 | 642 | 584 | 1.11× | Fused | Win |
| Marine IK (prettified) | 1,978 | 2,279 | 2,080 | 0.87× | Two-stage | Win |
| Mesh (minified) | 1,268 | 1,130 | 1,047 | 1.12× | Fused | Win |
| Mesh (prettified) | 1,711 | 1,752 | 1,645 | 0.98× | Two-stage | Win |
| Semantic Scholar (minified) | 1,939 | 1,720 | 1,529 | 1.13× | Fused | Win |
| Semantic Scholar (prettified) | 2,140 | 1,913 | 1,818 | 1.12× | Fused | Win |
| Twitter (minified) | 2,231 | 2,051 | 1,808 | 1.09× | Fused | Win |
| Twitter (prettified) | 2,613 | 2,499 | 2,309 | 1.05× | Fused | Win |
| Update Center (minified) | 1,389 | 1,126 | 1,030 | 1.23× | Fused | Win |
| Update Center (prettified) | 1,594 | 1,330 | 1,308 | 1.20× | Fused | Win |
| Apache Builds Small (minified) | 2,179 | 1,689 | 1,427 | 1.29× | Fused | Win |
| Apache Builds Small (prettified) | 2,217 | 1,992 | 1,756 | 1.11× | Fused | Win |
| Canada Small (minified) | 893 | 850 | 615 | 1.05× | Fused | Win |
| Canada Small (prettified) | 1,865 | 1,858 | 1,448 | 1.00× | Tie | Win |
| CitmCatalog Small (minified) | 1,298 | 1,132 | 920 | 1.15× | Fused | Win |
| CitmCatalog Small (prettified) | 1,958 | 1,865 | 1,573 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,557 | 1,448 | 1,141 | 1.08× | Fused | Win |
| Discord Small (prettified) | 2,006 | 1,901 | 1,548 | 1.05× | Fused | Win |
| Github Events Small (minified) | 1,447 | 1,334 | 1,014 | 1.08× | Fused | Win |
| Github Events Small (prettified) | 1,686 | 1,535 | 1,246 | 1.10× | Fused | Win |
| Google Maps Response Small (minified) | 2,079 | 1,438 | 1,029 | 1.45× | Fused | Win |
| Google Maps Response Small (prettified) | 2,772 | 2,518 | 2,073 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,610 | 1,536 | 1,219 | 1.05× | Fused | Win |
| Instruments Small (prettified) | 2,531 | 2,364 | 1,986 | 1.07× | Fused | Win |
| Marine IK Small (minified) | 790 | 700 | 468 | 1.13× | Fused | Win |
| Marine IK Small (prettified) | 1,989 | 2,473 | 1,643 | 0.80× | Two-stage | Win |
| Mesh Small (minified) | 793 | 784 | 649 | 1.01× | Fused | Win |
| Mesh Small (prettified) | 1,212 | 1,277 | 1,106 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,959 | 1,725 | 1,480 | 1.14× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,244 | 2,085 | 1,833 | 1.08× | Fused | Win |
| Twitter Small (minified) | 1,337 | 1,367 | 1,161 | 0.98× | Two-stage | Win |
| Twitter Small (prettified) | 1,676 | 1,714 | 1,496 | 0.98× | Two-stage | Win |
| Update Center Small (minified) | 2,982 | 2,090 | 1,580 | 1.43× | Fused | Win |
| Update Center Small (prettified) | 2,941 | 2,242 | 1,856 | 1.31× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,145 | n/a | 605 | n/a | n/a | Win |
| Apache Builds (minified) | 2,235 | 1,826 | 1,465 | 1.22× | Fused | Win |
| Apache Builds (prettified) | 2,480 | 1,980 | 1,856 | 1.25× | Fused | Win |
| Canada (minified) | 1,003 | 909 | 778 | 1.10× | Fused | Win |
| Canada (prettified) | 1,987 | 1,921 | 1,722 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 2,312 | 1,910 | 1,427 | 1.21× | Fused | Win |
| CitmCatalog (prettified) | 3,497 | 3,426 | 2,856 | 1.02× | Fused | Win |
| Discord (minified) | 2,549 | 2,073 | 1,441 | 1.23× | Fused | Win |
| Discord (prettified) | 2,918 | 2,739 | 1,959 | 1.07× | Fused | Win |
| Github Events (minified) | 1,923 | 1,694 | 1,425 | 1.14× | Fused | Win |
| Github Events (prettified) | 2,337 | 1,926 | 1,709 | 1.21× | Fused | Win |
| Google Maps Response (minified) | 2,013 | 1,575 | 1,009 | 1.28× | Fused | Win |
| Google Maps Response (prettified) | 2,917 | 2,614 | 1,976 | 1.12× | Fused | Win |
| Instruments (minified) | 2,389 | 2,235 | 1,417 | 1.07× | Fused | Win |
| Instruments (prettified) | 3,284 | 3,229 | 2,238 | 1.02× | Fused | Win |
| Marine IK (minified) | 727 | 614 | 523 | 1.18× | Fused | Win |
| Marine IK (prettified) | 2,135 | 2,201 | 1,883 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,258 | 1,041 | 1,020 | 1.21× | Fused | Win |
| Mesh (prettified) | 1,606 | 1,603 | 1,625 | 1.00× | Tie | Loss |
| Semantic Scholar (minified) | 1,842 | 1,651 | 1,466 | 1.12× | Fused | Win |
| Semantic Scholar (prettified) | 1,980 | 1,748 | 1,735 | 1.13× | Fused | Win |
| Twitter (minified) | 2,135 | 1,844 | 1,494 | 1.16× | Fused | Win |
| Twitter (prettified) | 2,450 | 2,137 | 1,939 | 1.15× | Fused | Win |
| Update Center (minified) | 1,311 | 1,065 | 993 | 1.23× | Fused | Win |
| Update Center (prettified) | 1,472 | 1,193 | 1,265 | 1.23× | Fused | Win |
| Apache Builds Small (minified) | 1,824 | 1,579 | 1,313 | 1.16× | Fused | Win |
| Apache Builds Small (prettified) | 2,018 | 1,846 | 1,514 | 1.09× | Fused | Win |
| Canada Small (minified) | 929 | 821 | 643 | 1.13× | Fused | Win |
| Canada Small (prettified) | 1,874 | 1,787 | 1,493 | 1.05× | Fused | Win |
| CitmCatalog Small (minified) | 1,449 | 1,196 | 961 | 1.21× | Fused | Win |
| CitmCatalog Small (prettified) | 1,966 | 1,844 | 1,603 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,511 | 1,380 | 1,042 | 1.10× | Fused | Win |
| Discord Small (prettified) | 1,831 | 1,754 | 1,415 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,323 | 1,126 | 1,018 | 1.17× | Fused | Win |
| Github Events Small (prettified) | 1,518 | 1,338 | 1,287 | 1.13× | Fused | Win |
| Google Maps Response Small (minified) | 1,896 | 1,438 | 967 | 1.32× | Fused | Win |
| Google Maps Response Small (prettified) | 2,857 | 2,543 | 1,864 | 1.12× | Fused | Win |
| Instruments Small (minified) | 1,792 | 1,669 | 1,146 | 1.07× | Fused | Win |
| Instruments Small (prettified) | 2,472 | 2,356 | 1,800 | 1.05× | Fused | Win |
| Marine IK Small (minified) | 749 | 678 | 429 | 1.11× | Fused | Win |
| Marine IK Small (prettified) | 2,082 | 2,254 | 1,599 | 0.92× | Two-stage | Win |
| Mesh Small (minified) | 795 | 678 | 645 | 1.17× | Fused | Win |
| Mesh Small (prettified) | 1,095 | 1,169 | 1,109 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,744 | 1,614 | 1,351 (n/c) | 1.08× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,031 | 1,838 | 1,702 | 1.11× | Fused | Win |
| Twitter Small (minified) | 1,326 | 1,218 | 1,030 | 1.09× | Fused | Win |
| Twitter Small (prettified) | 1,739 | 1,541 | 1,412 | 1.13× | Fused | Win |
| Update Center Small (minified) | 2,797 | 1,941 | 1,501 | 1.44× | Fused | Win |
| Update Center Small (prettified) | 2,727 | 2,025 | 1,774 | 1.35× | Fused | Win |

#### Freshly allocated objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,663 | 1,174 | 1.42× | Win |
| Apache Builds (prettified) | 1,778 | 1,743 | 1.02× | Win |
| Canada (minified) | 870 | 690 | 1.26× | Win |
| Canada (prettified) | 1,914 | 1,514 | 1.26× | Win |
| CitmCatalog (minified) | 2,031 | 1,654 | 1.23× | Win |
| CitmCatalog (prettified) | 3,971 | 3,383 | 1.17× | Win |
| Discord (minified) | 2,081 | 1,574 | 1.32× | Win |
| Discord (prettified) | 2,702 | 2,236 | 1.21× | Win |
| Github Events (minified) | 1,643 | 1,826 | 0.90× | **Loss** |
| Github Events (prettified) | 1,716 | 2,250 | 0.76× | **Loss** |
| Google Maps Response (minified) | 1,860 | 1,470 | 1.26× | Win |
| Google Maps Response (prettified) | 3,193 | 2,913 | 1.10× | Win |
| Instruments (minified) | 2,626 | 1,653 | 1.59× | Win |
| Instruments (prettified) | 3,829 | 2,700 | 1.42× | Win |
| Marine IK (minified) | 760 | 676 | 1.13× | Win |
| Marine IK (prettified) | 2,689 | 2,399 | 1.12× | Win |
| Mesh (minified) | 1,258 | 1,027 | 1.23× | Win |
| Mesh (prettified) | 1,935 | 1,610 | 1.20× | Win |
| Semantic Scholar (minified) | 976 (n/c) | 1,032 (n/c) | 0.95× | **Loss** |
| Semantic Scholar (prettified) | 1,052 | 1,131 | 0.93× | **Loss** |
| Twitter (minified) | 1,666 | 1,638 | 1.02× | Win |
| Twitter (prettified) | 2,019 | 2,165 | 0.93× | **Loss** |
| Update Center (minified) | 940 | 932 | 1.01× | Win |
| Update Center (prettified) | 1,085 | 1,195 | 0.91× | **Loss** |
| Apache Builds Small (minified) | 2,423 | 1,949 | 1.24× | Win |
| Apache Builds Small (prettified) | 2,548 | 2,376 | 1.07× | Win |
| Canada Small (minified) | 920 | 708 | 1.30× | Win |
| Canada Small (prettified) | 2,014 | 1,594 | 1.26× | Win |
| CitmCatalog Small (minified) | 1,679 | 1,297 | 1.29× | Win |
| CitmCatalog Small (prettified) | 2,651 | 2,234 | 1.19× | Win |
| Discord Small (minified) | 1,825 | 1,557 | 1.17× | Win |
| Discord Small (prettified) | 2,204 | 2,057 | 1.07× | Win |
| Github Events Small (minified) | 1,797 | 1,870 | 0.96× | **Loss** |
| Github Events Small (prettified) | 1,990 | 2,343 | 0.85× | **Loss** |
| Google Maps Response Small (minified) | 1,935 | 1,393 | 1.39× | Win |
| Google Maps Response Small (prettified) | 3,190 | 2,754 | 1.16× | Win |
| Instruments Small (minified) | 2,424 | 1,593 | 1.52× | Win |
| Instruments Small (prettified) | 3,658 | 2,519 | 1.45× | Win |
| Marine IK Small (minified) | 864 | 650 | 1.33× | Win |
| Marine IK Small (prettified) | 2,952 | 2,310 | 1.28× | Win |
| Mesh Small (minified) | 1,179 | 740 | 1.59× | Win |
| Mesh Small (prettified) | 2,022 | 1,290 | 1.57× | Win |
| Semantic Scholar Small (minified) | 2,369 | 2,283 | 1.04× | Win |
| Semantic Scholar Small (prettified) | 2,584 | 2,765 | 0.93× | **Loss** |
| Twitter Small (minified) | 2,041 | 2,022 | 1.01× | Win |
| Twitter Small (prettified) | 2,496 | 2,455 | 1.02× | Win |
| Update Center Small (minified) | 2,591 | 2,590 | 1.00× | Tie |
| Update Center Small (prettified) | 2,620 | 3,016 | 0.87× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,274 | 1,057 | 1.21× | Win |
| Apache Builds (prettified) | 1,418 | 1,356 | 1.05× | Win |
| Canada (minified) | 750 | 606 | 1.24× | Win |
| Canada (prettified) | 1,623 | 1,365 | 1.19× | Win |
| CitmCatalog (minified) | 1,529 | 1,280 | 1.19× | Win |
| CitmCatalog (prettified) | 2,811 | 2,534 | 1.11× | Win |
| Discord (minified) | 1,564 | 1,243 | 1.26× | Win |
| Discord (prettified) | 2,166 | 1,828 | 1.18× | Win |
| Github Events (minified) | 1,287 | 1,374 | 0.94× | **Loss** |
| Github Events (prettified) | 1,528 | 1,540 | 0.99× | **Loss** |
| Google Maps Response (minified) | 1,421 | 1,110 | 1.28× | Win |
| Google Maps Response (prettified) | 2,434 | 2,152 | 1.13× | Win |
| Instruments (minified) | 1,993 | 1,424 | 1.40× | Win |
| Instruments (prettified) | 2,921 | 2,257 | 1.29× | Win |
| Marine IK (minified) | 546 | 519 | 1.05× | Win |
| Marine IK (prettified) | 1,995 | 1,870 | 1.07× | Win |
| Mesh (minified) | 978 | 831 | 1.18× | Win |
| Mesh (prettified) | 1,509 | 1,311 | 1.15× | Win |
| Semantic Scholar (minified) | 1,159 | 1,112 | 1.04× | Win |
| Semantic Scholar (prettified) | 1,266 | 1,316 | 0.96× | **Loss** |
| Twitter (minified) | 1,412 | 1,248 | 1.13× | Win |
| Twitter (prettified) | 1,665 | 1,607 | 1.04× | Win |
| Update Center (minified) | 747 | 735 | 1.02× | Win |
| Update Center (prettified) | 869 | 941 | 0.92× | **Loss** |
| Apache Builds Small (minified) | 1,356 | 1,112 | 1.22× | Win |
| Apache Builds Small (prettified) | 1,595 | 1,317 | 1.21× | Win |
| Canada Small (minified) | 685 | 573 | 1.20× | Win |
| Canada Small (prettified) | 1,527 | 1,335 | 1.14× | Win |
| CitmCatalog Small (minified) | 1,048 | 833 | 1.26× | Win |
| CitmCatalog Small (prettified) | 1,667 | 1,495 | 1.12× | Win |
| Discord Small (minified) | 1,095 | 1,036 | 1.06× | Win |
| Discord Small (prettified) | 1,369 | 1,391 | 0.98× | **Loss** |
| Github Events Small (minified) | 942 | 1,000 | 0.94× | **Loss** |
| Github Events Small (prettified) | 1,099 | 1,284 | 0.86× | **Loss** |
| Google Maps Response Small (minified) | 1,222 | 1,043 | 1.17× | Win |
| Google Maps Response Small (prettified) | 2,221 | 2,063 | 1.08× | Win |
| Instruments Small (minified) | 1,536 | 1,186 | 1.30× | Win |
| Instruments Small (prettified) | 2,229 | 1,837 | 1.21× | Win |
| Marine IK Small (minified) | 571 | 485 | 1.18× | Win |
| Marine IK Small (prettified) | 1,984 | 1,788 | 1.11× | Win |
| Mesh Small (minified) | 639 | 463 | 1.38× | Win |
| Mesh Small (prettified) | 1,067 | 848 | 1.26× | Win |
| Semantic Scholar Small (minified) | 1,444 | 1,354 | 1.07× | Win |
| Semantic Scholar Small (prettified) | 1,663 | 1,740 | 0.96× | **Loss** |
| Twitter Small (minified) | 1,098 | 1,100 | 1.00× | Tie |
| Twitter Small (prettified) | 1,429 | 1,481 | 0.97× | **Loss** |
| Update Center Small (minified) | 1,724 | 1,635 | 1.05× | Win |
| Update Center Small (prettified) | 1,735 | 1,918 | 0.90× | **Loss** |

#### Reused objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,354 | 1,787 | 1.32× | Win |
| Apache Builds (prettified) | 2,414 | 2,216 | 1.09× | Win |
| Canada (minified) | 1,050 | 798 | 1.32× | Win |
| Canada (prettified) | 2,242 | 1,786 | 1.26× | Win |
| CitmCatalog (minified) | 2,499 | 1,950 | 1.28× | Win |
| CitmCatalog (prettified) | 4,739 | 3,903 | 1.21× | Win |
| Discord (minified) | 2,702 | 1,825 | 1.48× | Win |
| Discord (prettified) | 3,428 | 2,609 | 1.31× | Win |
| Github Events (minified) | 2,026 | 2,028 | 1.00× | Tie |
| Github Events (prettified) | 2,166 | 2,467 | 0.88× | **Loss** |
| Google Maps Response (minified) | 2,050 | 1,532 | 1.34× | Win |
| Google Maps Response (prettified) | 3,359 | 2,983 | 1.13× | Win |
| Instruments (minified) | 2,868 | 1,685 | 1.70× | Win |
| Instruments (prettified) | 4,087 | 2,678 | 1.53× | Win |
| Marine IK (minified) | 855 (n/c) | 758 | 1.13× | Win |
| Marine IK (prettified) | 2,933 | 2,596 | 1.13× | Win |
| Mesh (minified) | 1,332 | 1,099 | 1.21× | Win |
| Mesh (prettified) | 2,069 | 1,701 | 1.22× | Win |
| Semantic Scholar (minified) | 1,686 | 1,616 | 1.04× | Win |
| Semantic Scholar (prettified) | 1,826 | 1,889 | 0.97× | **Loss** |
| Twitter (minified) | 2,004 | 1,906 | 1.05× | Win |
| Twitter (prettified) | 2,545 | 2,503 | 1.02× | Win |
| Update Center (minified) | 1,298 | 1,349 | 0.96× | **Loss** |
| Update Center (prettified) | 1,438 | 1,760 | 0.82× | **Loss** |
| Apache Builds Small (minified) | 2,754 | 1,922 | 1.43× | Win |
| Apache Builds Small (prettified) | 2,820 | 2,506 | 1.13× | Win |
| Canada Small (minified) | 1,114 | 771 | 1.44× | Win |
| Canada Small (prettified) | 2,333 | 1,766 | 1.32× | Win |
| CitmCatalog Small (minified) | 1,968 | 1,480 | 1.33× | Win |
| CitmCatalog Small (prettified) | 3,008 | 2,544 | 1.18× | Win |
| Discord Small (minified) | 2,266 | 1,821 | 1.24× | Win |
| Discord Small (prettified) | 2,594 | 2,419 | 1.07× | Win |
| Github Events Small (minified) | 2,291 | 2,092 | 1.10× | Win |
| Github Events Small (prettified) | 2,542 | 2,668 | 0.95× | **Loss** |
| Google Maps Response Small (minified) | 2,168 | 1,497 | 1.45× | Win |
| Google Maps Response Small (prettified) | 3,476 | 2,966 | 1.17× | Win |
| Instruments Small (minified) | 2,618 | 1,639 | 1.60× | Win |
| Instruments Small (prettified) | 3,775 | 2,559 | 1.48× | Win |
| Marine IK Small (minified) | 1,019 | 694 | 1.47× | Win |
| Marine IK Small (prettified) | 3,378 | 2,422 | 1.39× | Win |
| Mesh Small (minified) | 1,342 | 846 | 1.59× | Win |
| Mesh Small (prettified) | 2,250 | 1,508 | 1.49× | Win |
| Semantic Scholar Small (minified) | 2,823 | 2,582 | 1.09× | Win |
| Semantic Scholar Small (prettified) | 2,953 | 3,110 | 0.95× | **Loss** |
| Twitter Small (minified) | 2,385 | 2,098 | 1.14× | Win |
| Twitter Small (prettified) | 2,588 | 2,607 | 0.99× | **Loss** |
| Update Center Small (minified) | 3,297 | 3,150 | 1.05× | Win |
| Update Center Small (prettified) | 3,206 | 3,476 | 0.92× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,826 | 1,328 | 1.38× | Win |
| Apache Builds (prettified) | 1,980 | 1,724 | 1.15× | Win |
| Canada (minified) | 909 | 711 | 1.28× | Win |
| Canada (prettified) | 1,921 | 1,574 | 1.22× | Win |
| CitmCatalog (minified) | 1,910 | 1,579 | 1.21× | Win |
| CitmCatalog (prettified) | 3,426 | 3,142 | 1.09× | Win |
| Discord (minified) | 2,073 | 1,424 | 1.46× | Win |
| Discord (prettified) | 2,739 | 2,061 | 1.33× | Win |
| Github Events (minified) | 1,694 | 1,445 | 1.17× | Win |
| Github Events (prettified) | 1,926 | 1,776 | 1.08× | Win |
| Google Maps Response (minified) | 1,575 | 1,188 | 1.33× | Win |
| Google Maps Response (prettified) | 2,614 | 2,274 | 1.15× | Win |
| Instruments (minified) | 2,235 | 1,461 | 1.53× | Win |
| Instruments (prettified) | 3,229 | 2,322 | 1.39× | Win |
| Marine IK (minified) | 614 | 588 | 1.04× | Win |
| Marine IK (prettified) | 2,201 | 2,074 | 1.06× | Win |
| Mesh (minified) | 1,041 | 884 | 1.18× | Win |
| Mesh (prettified) | 1,603 | 1,405 | 1.14× | Win |
| Semantic Scholar (minified) | 1,651 | 1,426 | 1.16× | Win |
| Semantic Scholar (prettified) | 1,748 | 1,726 | 1.01× | Win |
| Twitter (minified) | 1,844 | 1,473 | 1.25× | Win |
| Twitter (prettified) | 2,137 | 1,884 | 1.13× | Win |
| Update Center (minified) | 1,065 | 1,123 | 0.95× | **Loss** |
| Update Center (prettified) | 1,193 | 1,435 | 0.83× | **Loss** |
| Apache Builds Small (minified) | 1,579 | 1,195 | 1.32× | Win |
| Apache Builds Small (prettified) | 1,846 | 1,461 | 1.26× | Win |
| Canada Small (minified) | 821 | 660 | 1.24× | Win |
| Canada Small (prettified) | 1,787 | 1,485 | 1.20× | Win |
| CitmCatalog Small (minified) | 1,196 | 962 | 1.24× | Win |
| CitmCatalog Small (prettified) | 1,844 | 1,701 | 1.08× | Win |
| Discord Small (minified) | 1,380 | 1,274 | 1.08× | Win |
| Discord Small (prettified) | 1,754 | 1,654 | 1.06× | Win |
| Github Events Small (minified) | 1,126 | 1,100 | 1.02× | Tie |
| Github Events Small (prettified) | 1,338 | 1,443 | 0.93× | **Loss** |
| Google Maps Response Small (minified) | 1,438 | 1,126 | 1.28× | Win |
| Google Maps Response Small (prettified) | 2,543 | 2,260 | 1.13× | Win |
| Instruments Small (minified) | 1,669 | 1,188 | 1.41× | Win |
| Instruments Small (prettified) | 2,356 | 1,887 | 1.25× | Win |
| Marine IK Small (minified) | 678 | 545 | 1.24× | Win |
| Marine IK Small (prettified) | 2,254 | 1,997 | 1.13× | Win |
| Mesh Small (minified) | 678 | 543 | 1.25× | Win |
| Mesh Small (prettified) | 1,169 | 943 | 1.24× | Win |
| Semantic Scholar Small (minified) | 1,614 | 1,611 | 1.00× | Tie |
| Semantic Scholar Small (prettified) | 1,838 | 1,845 | 1.00× | Tie |
| Twitter Small (minified) | 1,218 | 1,239 | 0.98× | **Loss** |
| Twitter Small (prettified) | 1,541 | 1,556 | 0.99× | Tie |
| Update Center Small (minified) | 1,941 | 1,769 | 1.10× | Win |
| Update Center Small (prettified) | 2,025 | 2,180 | 0.93× | **Loss** |

#### Freshly allocated objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 27 | 5 | 16 | 48 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 27 | 3 | 18 | 48 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 31 | 0 | 17 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 32 | 2 | 14 | 47 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 36 | 4 | 8 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 33 | 1 | 14 | 46 of 48 |
| **Aggregate** | **186** | **15** | **87** | **284 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 47 / 1 / 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 43 / 0 / 5 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 47 / 1 / 0 | 43 / 1 / 4 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 46 / 1 / 1 | 42 / 1 / 5 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 48 / 0 / 0 | 42 / 1 / 5 |
| **Aggregate** | **285 / 2 / 1** | **265 / 4 / 19** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.09× / 1.19× | 1.01× / 1.29× | 0.97× / 1.21× | 1.12× / 1.34× | 1.09× / 1.22× | 0.91× / 1.33× |
| Apache Builds (prettified) | 0.96× / 1.04× | 1.03× / 1.04× | 0.96× / 1.06× | 1.13× / 1.17× | 1.06× / 1.02× | 0.94× / 1.14× |
| Canada (minified) | 3.36× / 7.01× | 3.98× / 5.93× | 3.56× / 5.56× | 2.22× / 3.18× | 2.35× / 2.71× | 2.33× / 2.83× |
| Canada (prettified) | 2.85× / 5.29× | 2.88× / 4.01× | 2.77× / 4.02× | 2.00× / 2.31× | 2.08× / 2.31× | 2.12× / 2.36× |
| CitmCatalog (minified) | 1.21× / 1.73× | 1.23× / 1.85× | 1.16× / 1.55× | 1.16× / 1.57× | 1.29× / 1.49× | 1.28× / 1.50× |
| CitmCatalog (prettified) | 1.65× / 2.41× | 1.78× / 2.55× | 1.80× / 2.32× | 1.64× / 1.94× | 1.72× / 1.97× | 1.77× / 1.97× |
| Discord (minified) | 1.01× / 1.19× | 1.04× / 1.20× | 1.05× / 1.28× | 1.05× / 1.24× | 1.07× / 1.17× | 1.01× / 1.24× |
| Discord (prettified) | 0.99× / 1.08× | 1.01× / 1.08× | 1.04× / 1.04× | 1.05× / 1.21× | 1.05× / 1.11× | 1.03× / 1.16× |
| Github Events (minified) | 1.13× / 1.72× | 1.19× / 1.75× | 1.09× / 1.62× | 1.06× / 1.73× | 1.13× / 1.39× | 1.04× / 1.42× |
| Github Events (prettified) | 1.09× / 1.55× | 1.16× / 1.54× | 1.02× / 1.32× | 0.97× / 1.49× | 1.10× / 1.23× | 0.97× / 1.19× |
| Google Maps Response (minified) | 0.91× / 1.94× | 0.84× / 1.19× | 0.74× / 1.37× | 1.03× / 1.87× | 0.95× / 1.20× | 0.76× / 1.24× |
| Google Maps Response (prettified) | 0.81× / 1.77× | 0.78× / 1.14× | 0.77× / 1.17× | 0.87× / 1.71× | 0.86× / 1.08× | 0.70× / 1.17× |
| Instruments (minified) | 1.17× / 1.53× | 1.06× / 1.26× | 1.02× / 1.24× | 1.17× / 1.65× | 1.16× / 1.20× | 1.04× / 1.23× |
| Instruments (prettified) | 1.08× / 1.35× | 0.98× / 1.14× | 0.95× / 1.21× | 1.14× / 1.39× | 1.11× / 1.09× | 1.00× / 1.13× |
| Marine IK (minified) | 5.97× / 8.81× | 6.09× / 8.84× | 5.76× / 8.06× | 4.39× / 7.26× | 5.55× / 5.70× | 5.38× / 5.61× |
| Marine IK (prettified) | 2.46× / 3.49× | 2.30× / 3.12× | 2.59× / 3.58× | 2.28× / 2.94× (n/c) | 2.21× / 2.49× | 2.31× / 2.57× |
| Mesh (minified) | 1.30× / 1.86× | 1.14× / 1.56× | 1.32× / 1.63× | 1.23× / 1.64× | 1.30× / 1.57× | 1.40× / 1.54× |
| Mesh (prettified) | 0.94× / 1.38× | 1.06× / 1.43× | 1.12× / 1.40× | 0.91× / 1.47× | 1.04× / 1.24× | 1.13× / 1.25× |
| Semantic Scholar (minified) | 1.10× / 1.41× | 1.20× / 1.29× | 1.10× / 1.27× | 1.06× / 1.27× | 1.02× / 1.18× | 0.97× / 1.21× |
| Semantic Scholar (prettified) | 1.01× / 1.34× | 0.94× / 1.34× | 1.04× / 1.18× | 1.01× / 1.15× | 0.99× / 1.06× | 0.97× / 1.14× |
| Twitter (minified) | 1.09× / 1.64× | 1.12× / 1.47× | 1.16× / 1.59× | 1.10× / 1.52× | 1.14× / 1.40× | 1.14× / 1.43× |
| Twitter (prettified) | 1.24× / 1.70× | 1.17× / 1.47× | 1.23× / 1.55× | 1.83× / 1.34× | 1.14× / 1.32× | 1.15× / 1.31× |
| Update Center (minified) | 0.91× / 1.21× | 0.85× / 1.25× | 0.82× / 1.18× | 0.88× / 1.25× | 0.81× / 1.15× | 0.75× / 1.19× |
| Update Center (prettified) | 0.95× / 1.09× | 0.91× / 1.14× | 0.85× / 1.15× | 0.89× / 1.15× | 0.87× / 1.03× | 0.79× / 1.10× |
| Apache Builds Small (minified) | 1.06× / 1.65× | 0.94× / 1.28× | 0.84× / 1.41× | 1.06× / 1.79× | 1.23× / 1.61× | 1.09× / 1.34× |
| Apache Builds Small (prettified) | 0.96× / 1.47× | 0.92× / 1.10× | 0.90× / 1.20× | 0.93× / 1.59× | 1.03× / 1.20× | 1.03× / 1.20× |
| Canada Small (minified) | 1.96× / 3.34× | 2.38× / 3.56× | 2.43× / 3.60× | 1.78× / 2.48× | 1.76× / 2.18× | 1.83× / 2.54× |
| Canada Small (prettified) | 1.88× / 3.17× | 2.22× / 3.03× | 2.09× / 3.09× | 1.82× / 2.12× | 1.57× / 1.75× | 1.48× / 1.69× |
| CitmCatalog Small (minified) | 1.07× / 1.53× | 1.00× / 1.40× | 1.04× / 1.26× | 1.08× / 1.49× | 1.10× / 1.30× | 1.16× / 1.44× |
| CitmCatalog Small (prettified) | 1.10× / 1.49× | 1.11× / 1.54× | 1.16× / 1.36× | 1.21× / 1.57× | 1.16× / 1.28× | 1.26× / 1.36× |
| Discord Small (minified) | 0.99× / 1.44× | 1.02× / 1.16× | 1.03× / 1.19× | 1.09× / 1.40× | 1.09× / 1.20× | 1.23× / 1.29× |
| Discord Small (prettified) | 0.94× / 1.35× | 0.98× / 1.09× | 1.03× / 1.10× | 0.97× / 1.25× | 1.06× / 1.13× | 1.20× / 1.31× |
| Github Events Small (minified) | 1.03× / 1.37× | 0.96× / 1.34× | 0.97× / 1.28× | 1.01× / 1.36× | 1.11× / 1.31× | 1.15× / 1.47× (n/c) |
| Github Events Small (prettified) | 0.95× / 1.37× | 0.96× / 1.22× | 0.93× / 1.15× | 0.98× / 1.23× | 1.05× / 1.15× | 1.12× / 1.29× |
| Google Maps Response Small (minified) | 0.83× / 1.91× | 0.82× / 1.20× | 0.79× / 1.33× | 1.05× / 1.84× | 1.02× / 1.20× | 0.93× / 1.18× |
| Google Maps Response Small (prettified) | 0.81× / 1.74× | 0.75× / 1.20× | 0.77× / 1.18× | 0.91× / 1.68× | 0.93× / 1.05× | 0.80× / 1.07× |
| Instruments Small (minified) | 1.30× / 1.93× | 1.25× / 1.53× | 1.21× / 1.57× | 1.31× / 1.72× | 1.21× / 1.26× | 1.33× / 1.60× |
| Instruments Small (prettified) | 1.06× / 1.54× | 1.07× / 1.21× | 1.09× / 1.35× | 1.12× / 1.47× | 1.17× / 1.20× | 1.05× / 1.25× |
| Marine IK Small (minified) | 1.98× / 2.45× | 2.28× / 2.91× | 2.33× / 2.86× | 1.93× / 2.72× | 1.98× / 2.09× | 2.18× / 2.50× |
| Marine IK Small (prettified) | 1.64× / 2.13× | 1.80× / 2.33× | 1.37× / 1.82× (n/c) | 1.75× / 2.30× | 1.53× / 1.75× | 1.76× / 1.86× |
| Mesh Small (minified) | 0.99× / 1.71× | 1.08× / 1.41× | 1.09× / 1.42× | 1.05× / 1.95× | 1.04× / 1.31× | 1.13× / 1.21× |
| Mesh Small (prettified) | 0.91× / 1.77× | 0.99× / 1.26× | 0.99× / 1.29× | 0.84× / 1.79× | 0.93× / 1.23× | 0.98× / 1.05× |
| Semantic Scholar Small (minified) | 0.94× / 1.50× | 0.97× / 1.21× | 0.98× / 1.12× | 1.01× / 1.39× | 1.09× / 1.19× | 1.12× / 1.31× |
| Semantic Scholar Small (prettified) | 0.88× / 1.46× | 0.88× / 1.09× | 0.92× / 1.09× | 0.95× / 1.32× | 0.98× / 1.01× | 0.94× / 1.30× |
| Twitter Small (minified) | 1.00× / 2.40× | 1.07× / 1.20× | 1.06× / 1.23× | 0.92× / 1.17× | 1.07× / 1.06× | 1.08× / 1.16× |
| Twitter Small (prettified) | 1.01× / 1.27× | 1.00× / 1.10× | 1.04× / 1.19× | 0.99× / 1.13× | 0.98× / 0.97× | 1.30× / 1.32× (n/c) |
| Update Center Small (minified) | 1.14× / 1.20× | 0.95× / 1.19× | 0.93× / 1.14× | 1.04× / 1.23× | 1.01× / 1.14× | 1.03× / 1.16× |
| Update Center Small (prettified) | 0.94× / 1.23× | 0.95× / 1.03× | 1.01× / 1.00× | 0.98× / 1.09× | 1.03× / 1.10× | 0.93× / 1.09× |

#### Reused objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 28 | 4 | 16 | 48 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 31 | 1 | 16 | 47 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 31 | 1 | 16 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 31 | 4 | 13 | 45 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 38 | 2 | 8 | 47 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 31 | 2 | 15 | 47 of 48 |
| **Aggregate** | **190** | **14** | **84** | **281 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 47 / 1 / 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 38 / 2 / 8 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 47 / 1 / 0 | 40 / 1 / 7 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 48 / 0 / 0 | 45 / 1 / 2 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 44 / 3 / 1 | 40 / 2 / 6 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 47 / 0 / 1 | 42 / 0 / 6 |
| **Aggregate** | **282 / 4 / 2** | **252 / 7 / 29** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.04× / 1.19× | 1.06× / 1.33× | 0.97× / 1.25× | 1.25× / 1.53× | 1.12× / 1.27× | 0.90× / 1.30× |
| Apache Builds (prettified) | 0.96× / 1.03× | 1.02× / 1.05× | 1.00× / 1.03× | 1.10× / 1.16× | 1.07× / 0.98× | 0.92× / 1.10× |
| Canada (minified) | 3.31× / 6.86× | 3.95× / 5.91× | 3.57× / 5.50× | 2.25× / 3.01× | 2.35× / 2.66× | 2.31× / 2.81× |
| Canada (prettified) | 3.04× / 5.42× | 2.85× / 3.85× | 2.81× / 4.10× | 2.07× / 2.42× | 2.10× / 2.34× | 2.13× / 2.37× |
| CitmCatalog (minified) | 1.30× / 1.73× | 1.22× / 1.86× | 1.17× / 1.54× | 1.17× / 1.57× | 1.32× / 1.53× | 1.27× / 1.52× |
| CitmCatalog (prettified) | 1.67× / 2.36× | 1.76× / 2.56× | 1.79× / 2.30× | 1.61× / 1.95× | 1.73× / 1.98× | 1.76× / 1.95× |
| Discord (minified) | 0.98× / 1.13× | 1.03× / 1.23× | 1.07× / 1.21× | 1.09× / 1.27× | 1.08× / 1.19× | 1.06× / 1.26× |
| Discord (prettified) | 1.00× / 1.11× | 1.02× / 1.05× | 1.04× / 1.06× | 1.09× / 1.22× | 1.05× / 1.07× | 1.05× / 1.16× |
| Github Events (minified) | 1.16× / 1.60× | 1.18× / 1.70× | 1.14× / 1.61× | 1.11× / 1.59× | 1.13× / 1.37× | 1.05× / 1.39× |
| Github Events (prettified) | 1.12× / 1.45× | 1.17× / 1.51× | 1.01× / 1.27× | 1.10× / 1.39× (n/c) | 1.11× / 1.24× | 0.96× / 1.19× |
| Google Maps Response (minified) | 0.88× / 1.98× | 0.84× / 1.20× | 0.76× / 1.30× | 1.06× / 1.96× | 0.97× / 1.23× | 0.73× / 1.29× |
| Google Maps Response (prettified) | 0.85× / 1.77× | 0.77× / 1.14× | 0.77× / 1.17× | 0.89× / 1.80× | 0.85× / 1.08× | 0.72× / 1.16× |
| Instruments (minified) | 1.14× / 1.47× | 1.09× / 1.27× | 1.04× / 1.25× | 1.22× / 1.69× | 1.18× / 1.19× | 1.04× / 1.21× |
| Instruments (prettified) | 1.03× / 1.24× | 1.02× / 1.17× | 0.98× / 1.18× | 1.14× / 1.45× | 1.12× / 1.08× | 1.02× / 1.14× |
| Marine IK (minified) | 6.30× / 9.01× | 5.97× / 8.77× | 5.74× / 8.03× | 4.15× / 7.15× | 5.69× / 5.86× | 5.38× / 5.63× |
| Marine IK (prettified) | 2.36× / 3.65× | 2.36× / 3.34× | 2.61× / 3.57× | 2.18× / 2.73× | 2.19× / 2.45× | 2.30× / 2.56× |
| Mesh (minified) | 1.29× / 1.72× | 1.22× / 1.57× (n/c) | 1.31× / 1.57× | 1.20× / 1.53× | 1.30× / 1.45× | 1.40× / 1.41× |
| Mesh (prettified) | 0.84× / 1.40× | 1.04× / 1.22× | 1.12× / 1.35× | 0.94× / 1.22× (n/c) | 1.04× / 1.13× | 1.15× / 1.15× |
| Semantic Scholar (minified) | 1.09× / 1.46× | 1.16× / 1.28× | 1.12× / 1.20× (n/c) | 1.07× / 1.21× | 1.01× / 1.14× | 0.97× / 1.19× |
| Semantic Scholar (prettified) | 1.01× / 1.37× | 0.96× / 1.18× | 1.05× / 1.14× | 1.02× / 1.18× | 0.99× / 1.04× | 0.97× / 1.13× |
| Twitter (minified) | 1.11× / 1.66× | 1.11× / 1.47× | 1.16× / 1.58× | 1.16× / 1.61× | 1.14× / 1.40× | 1.14× / 1.42× |
| Twitter (prettified) | 1.22× / 1.61× | 1.21× / 1.51× | 1.21× / 1.56× | 0.68× / 1.22× (n/c) | 1.14× / 1.30× | 1.14× / 1.31× |
| Update Center (minified) | 0.85× / 1.25× | 0.82× / 1.20× | 0.76× / 1.32× | 0.85× / 1.28× | 0.74× / 1.17× | 0.70× / 1.23× |
| Update Center (prettified) | 0.94× / 1.12× | 0.88× / 1.10× | 0.81× / 1.19× | 0.90× / 1.17× | 0.85× / 1.00× | 0.75× / 1.12× |
| Apache Builds Small (minified) | 1.03× / 1.23× | 0.89× / 1.27× | 0.83× / 1.32× | 1.04× / 1.36× | 1.22× / 1.46× | 1.13× / 1.29× |
| Apache Builds Small (prettified) | 0.95× / 1.10× | 0.87× / 1.07× | 0.87× / 1.09× | 0.94× / 1.16× | 1.04× / 1.10× | 0.95× / 1.15× |
| Canada Small (minified) | 2.12× / 3.75× | 2.44× / 3.63× | 2.47× / 3.65× | 0.73× / 1.41× | 1.99× / 2.51× | 2.11× / 2.80× |
| Canada Small (prettified) | 1.96× / 3.48× | 2.15× / 2.98× | 3.22× / 3.14× | 1.83× / 2.33× | 1.64× / 1.84× | 1.58× / 1.80× |
| CitmCatalog Small (minified) | 1.09× / 1.50× | 1.01× / 1.31× | 1.05× / 1.22× | 1.10× / 1.43× | 1.15× / 1.34× | 1.23× / 1.43× |
| CitmCatalog Small (prettified) | 1.19× / 1.56× | 1.14× / 1.47× | 1.15× / 1.33× | 1.25× / 1.55× | 1.14× / 1.29× | 1.39× / 1.42× |
| Discord Small (minified) | 1.00× / 1.19× | 1.05× / 1.16× | 1.07× / 1.20× | 1.09× / 1.19× | 1.11× / 1.10× | 1.31× / 1.24× |
| Discord Small (prettified) | 0.93× / 1.18× | 0.96× / 1.03× | 1.05× / 1.04× | 0.99× / 1.11× | 1.01× / 1.02× | 1.06× / 1.17× |
| Github Events Small (minified) | 1.03× / 1.29× | 0.99× / 1.30× | 0.94× / 1.28× | 0.99× / 1.25× | 1.09× / 1.26× | 1.38× / 1.60× |
| Github Events Small (prettified) | 0.93× / 1.24× | 0.99× / 1.13× | 0.94× / 1.13× | 1.02× / 1.17× | 1.13× / 1.16× | 0.89× / 1.28× |
| Google Maps Response Small (minified) | 0.83× / 1.83× | 0.85× / 1.18× | 0.83× / 1.26× | 1.05× / 1.87× | 1.04× / 1.23× | 0.92× / 1.20× |
| Google Maps Response Small (prettified) | 0.83× / 1.70× | 0.75× / 1.15× | 0.78× / 1.14× | 0.87× / 1.67× | 0.89× / 1.07× | 0.79× / 1.10× |
| Instruments Small (minified) | 1.33× / 1.76× | 1.18× / 1.40× | 1.19× / 1.47× | 1.32× / 1.61× | 1.25× / 1.24× | 1.27× / 1.59× (n/c) |
| Instruments Small (prettified) | 1.11× / 1.41× | 1.07× / 1.19× | 1.08× / 1.30× | 1.14× / 1.37× | 1.13× / 1.23× | 1.31× / 1.22× |
| Marine IK Small (minified) | 2.14× / 2.73× | 2.37× / 3.05× | 2.39× / 2.87× | 2.02× / 2.94× | 2.02× / 2.23× | 2.11× / 2.54× |
| Marine IK Small (prettified) | 1.68× / 2.31× | 1.88× / 2.47× | 1.81× / 2.38× | 1.83× / 2.47× | 1.55× / 1.69× | 1.74× / 1.82× |
| Mesh Small (minified) | 1.02× / 1.26× | 1.05× / 1.24× | 1.09× / 1.31× | 1.14× / 1.17× | 1.07× / 1.21× | 1.24× / 1.26× |
| Mesh Small (prettified) | 0.84× / 1.26× | 0.94× / 1.15× | 1.01× / 1.22× | 0.85× / 1.14× | 0.93× / 1.10× | 0.96× / 0.93× |
| Semantic Scholar Small (minified) | 0.95× / 1.46× | 1.00× / 1.11× | 0.95× / 1.13× | 1.06× / 1.37× | 1.16× / 1.17× | 1.00× / 1.17× |
| Semantic Scholar Small (prettified) | 0.93× / 1.37× | 0.83× / 1.10× | 0.93× / 1.06× | 0.97× / 1.22× | 0.95× / 1.00× | 1.12× / 1.20× |
| Twitter Small (minified) | 1.00× / 1.30× | 1.05× / 1.22× | 1.03× / 1.23× | 0.96× / 1.17× | 1.07× / 1.13× | 1.07× / 1.16× |
| Twitter Small (prettified) | 0.95× / 1.27× | 1.06× / 1.11× | 1.05× / 1.16× | 0.99× / 1.09× | 1.02× / 1.21× (n/c) | 1.23× / 1.25× |
| Update Center Small (minified) | 1.31× / 1.47× | 0.96× / 1.13× | 0.95× / 1.11× | 0.98× / 1.26× | 1.06× / 1.18× | 1.01× / 1.08× |
| Update Center Small (prettified) | 1.00× / 1.29× | 0.94× / 1.03× | 0.97× / 1.00× | 0.99× / 1.09× | 1.01× / 1.07× | 0.93× / 1.13× |

#### Validation

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 3,923 | 2,217 | 1.77× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 6,075 | 2,492 | 2.44× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 5,440 | 2,276 | 2.39× | Win |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 3,362 | 1,395 | 2.41× | Win |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 4,537 | 2,021 | 2.25× | Win |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 4,748 | 1,703 | 2.79× | Win |

## 3. The single-pass path: `json_cursor` over raw text

The fused path is implemented as `json_cursor<parseOpts, read_buffer_ptr>`: a set of static navigation primitives over a raw `read_buffer_ptr` cursor, with the end pointer, the detected indentation and the string buffer held in a `parse_context` and the nesting depth passed down the call chain, walking the document exactly once. Several design decisions distinguish it:

**Compile-time key fusion.** For each reflected member, the expected token is baked into the binary at compile time as a fused literal. In minified known-order mode, an entire member header (leading comma, quoted key, and colon) collapses into a single constant:

```cpp
template<uint64_t index, typename literal_type> static consteval auto makeMemberLiteralNew(const literal_type& keyLiteral) noexcept {
	if constexpr (index > 0) {
		return string_literal{ "," } + string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	} else {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	}
}
```

When the document arrives in the expected order, the overwhelmingly common case for machine-generated JSON, matching `,"name":` is one constant-length comparison, and the cursor jumps the entire header in a single add. No tokenizer, no tape, no per-character state machine.

**Adaptive out-of-order recovery.** When the known-order guess misses, the parser falls back to a compile-time hash map over the type's keys (`hash_map<value_type>::findIndex`), dispatches through a generated table, and, crucially, *learns*: a thread-local `antiHashStatesNew` array records which index actually matched at each slot, so a document stream with a consistently permuted key order pays the hash cost once and then rides the corrected fast path.

This is worth dwelling on, because key order is where iterative traversal models pay their hidden tax. simdjson's On Demand API resolves a field lookup by scanning forward through the object from the current cursor position; the project's own documentation (doc/basics.md, field-access guidance) instructs callers to request fields in the order they appear in the document for best performance. When a requested key is *not* next, the cursor scans and skips every intervening key/value pair to find it, and a subsequent request for a key that lies *behind* the cursor forces a wrap-around rescan of the object. The degenerate case is a caller requesting fields in an order that consistently mismatches the document: each lookup can traverse a large fraction of the object's raw bytes, so in the worst case an O(members) parse becomes an O(members²) crawl over structural positions, per object, per document. That is a bound, not a measurement: this sweep has no test with permuted keys. The model has no memory; the millionth permuted document costs exactly what the first one did.

Jsonifier's failure mode for the same situation is: one hash lookup, one dispatch-table indirection, and a learned correction. The mismatch cost is paid once per key slot per thread, not once per object instance. A feed of a billion documents with keys in reversed order parses at effectively the same throughput as a feed in declared order, because after the first document the "expected order" *is* the observed order. The schema-directed model converts key order from a per-document runtime tax into a per-stream calibration.

**Depth-predicted indentation.** The non-minified specialization exploits the fact that pretty-printed JSON indents each line by a fixed unit times its nesting depth. At the root, `collectIndentSize` measures that unit once: the indent character (`wsChar`) and how many of it make one level (`indentSize`). After every `{`, `[` and `,`, `skipWhitespacePredicted` steps over the newline and predicts the next line's indentation as `context.indentSize * depth`. It then verifies the whole predicted span in one call to `spanIsIndent`, which takes one of two routes. A span of up to 16 bytes, with at least 16 bytes of input left, is one 16-byte compare against the broadcast indent character, masked to the span's length. Anything else goes through tiers: a 16-byte vector loop while more than 16 bytes remain, an 8-byte SWAR step (one XOR against the broadcast character in a `uint64_t`) while more than 8 remain, and a size-class switch with overlapping scalar loads for the rest, so no span length needs a byte loop. Before a closing `}` or `]`, `skipWhitespacePredictedClose` makes the same prediction one level shallower, and after each key `collectObjectColon` matches `": "` as a single two-byte constant. If the span matches and the next byte is not whitespace, the cursor jumps the entire indentation at once. If the prediction misses, the parser falls back to `skipWhitespaceScalar`, a `whitespaceTable` lookup loop that advances one byte per iteration.

The result is a parser whose inner loop is dominated by wide constant comparisons and direct value materialization, with SIMD engaged surgically where it wins (string parsing and its UTF-8 validation, covered in §6, and member skipping, covered in §5) rather than as a mandatory preprocessing pass.

## 4. Stage 1: structural indexing, Jsonifier style

When the workload *does* justify a structural index, Jsonifier's stage 1 (`simd_string_reader`) implements the Langdale–Lemire bitmask algebra [1] with several architectural departures.

### 4.1 Step geometry as a per-compiler compile-time constant

simdjson classifies input per 64-byte block, and its generic indexer steps through the buffer 128 bytes per iteration: two 64-byte blocks, software-pipelined one block deep, a geometry it retains even on its widest kernel (the Icelake implementation invokes `index<128>`). Jsonifier generalizes the unit of work to a *step* of `simdBlocksPerStep` 64-byte blocks, with the constant chosen per ISA **and per compiler**:

```cpp
#if JSONIFIER_AVX512 && JSONIFIER_COMPILER_GCC
	inline constexpr uint64_t simdBlocksPerStep{ 4 };
#elif JSONIFIER_AVX512 && JSONIFIER_COMPILER_MSVC
	inline constexpr uint64_t simdBlocksPerStep{ 2 };
#elif JSONIFIER_AVX512 && JSONIFIER_COMPILER_CLANG
	inline constexpr uint64_t simdBlocksPerStep{ 8 };
#elif JSONIFIER_NEON && JSONIFIER_COMPILER_GCC
	inline constexpr uint64_t simdBlocksPerStep{ 4 };
	inline constexpr uint64_t simdTapeStep{ 4 };
#else
	inline constexpr uint64_t simdBlocksPerStep{ 4 };
	inline constexpr uint64_t simdTapeStep{ 2 };
#endif
```

`simd/simd_config.hpp` defines `simdBlocksPerStep` and `simdTapeStep` directly in one `#if` chain keyed on ISA and compiler together. On AVX-512 the step is 8 blocks under Clang, 4 under GCC and 2 under MSVC; NEON under GCC takes 4 blocks with a tape step of 4; every other target, AVX2 and NEON under Clang and MSVC included, shares the final branch at 4 blocks and a tape step of 2. The AVX-512 cells define no `simdTapeStep`, since their compress drain has no stepped scalar writer.

These values were selected by parameter sweeps across the CI targets. That Clang and GCC want *different* geometry on the identical ISA reflects how each compiler schedules the unrolled block bodies. It is only expressible because the entire pipeline is specialized at compile time. A runtime-dispatched kernel gets one shape per ISA; a Cathedral-Architecture kernel gets one shape per (ISA × compiler) cell.

Processing 2 to 8 blocks (128 to 512 bytes) per step before draining amortizes the loop-carried state updates and gives the out-of-order core a window of independent block computations up to 4x wider than simdjson's fixed 128-byte step, and never narrower. Past the last full step the reader halves the batch (8, 4, 2, then 1 block) rather than dropping to a block-at-a-time loop.

### 4.2 The classification core: `rope_detector` and the collectors

The per-block bitmask algebra lives in small, composable functor structs. `cmp_eq_op` fans a broadcast comparison across the registers of a block and fuses the per-register movemasks into one `uint64_t` with compile-time shift amounts. The escape/quote/string state machine is `rope_detector`, a CRTP mixin over a plain `rope_block` of three masks. In outline:

```cpp
JSONIFIER_INLINE void next(const simd_array_t in01, const jsonifier_simd_int_t bsRegister, const jsonifier_simd_int_t quoteRegister) noexcept {
	const uint64_t escaped{ nextEscapeAndTerminalCode(cmp_eq_op::impl(in01, bsRegister)) };
	const uint64_t quotes{ cmp_eq_op::impl(in01, quoteRegister) & ~escaped };
	rope_block::escaped = escaped;
	rope_block::quotes	= quotes;
	return quotes ? finishNext() : finishNextNoQuotes();
}
```

The escape logic is the classic odd-length-backslash-run computation with the standard fast exit: a block containing zero backslashes skips the arithmetic and just consumes the carried `nextIsEscaped` bit, the same short-circuit simdjson's `json_escape_scanner` ships by default. On x86 Jsonifier extends the principle one level up: the prefix-XOR (`clmul`) that turns the quote mask into a mask of the bytes outside strings is itself conditional. `next` branches on the quote mask, and a quoteless block bypasses the multiply entirely, inheriting `prevOutsideString` directly via `finishNextNoQuotes`. Since long stretches of numeric data contain no quotes at all, entire regions of such documents never touch the carry-less multiplier. Two targets always compute it instead: AVX-512 builds made on Intel processors, and NEON.

Whitespace and operator classification use the same `shuffle`-against-lookup-table trick simdjson pioneered, expressed as `ws_collector` and `op_collector` over the block's register array. On NEON, where `movemask` doesn't exist, the collectors use the `vshrn_n_u16`-based 4-bit-per-lane narrowing (with `tzcnt >> 2` index correction in `postCmpTzcnt`) and, in the tuned NEON `op_collector`, a `vqtbl1q_u8` nibble-shuffle keyed on `(byte + 3) >> 4`; the reverse-bits/RBIT strategy is available as a compile-time switch where it profiles faster.

### 4.3 Pseudo-structural promotion

Scalar starts are promoted to structurals as in the original algorithm: a byte that follows an operator, whitespace or a quote, and is not itself whitespace, starts a value. `followsScalarEnd` shifts that mask by one and carries the last bit across blocks, so the tape marks the first byte of every number, `true`/`false`/`null`, and string, giving stage 2 direct seek points to every value. On x86:

```cpp
JSONIFIER_INLINE uint64_t getStructurals(const simd_array_t in01, const jsonifier_simd_int_t opTable, const jsonifier_simd_int_t spaceMask,
	const jsonifier_simd_int_t whitespaceTableLocal) noexcept {
	const uint64_t whitespace{ simd::ws_collector::impl(in01, whitespaceTableLocal) };
	const uint64_t op{ simd::op_collector::impl(in01, opTable, spaceMask) };
	const uint64_t follows{ simd::rope_detector<rope_block>::followsScalarEnd(op | whitespace | simd::rope_detector<rope_block>::quotes) };
	return op | (follows & ~whitespace);
}
```

The caller masks the result with `notStringTail()`, which drops every bit inside a string. Note the overload pair: the minified variant omits the whitespace collector entirely: an entire classification lane deleted at compile time when the caller declares the input minified. This is the same philosophy as the compiler-specific step constants: every fact known before runtime is burned into the instruction stream.

### 4.4 The drain architecture: bits → indices

Extraction, converting each 64-bit structural mask into byte offsets on the tape, is where naive implementations serialize hard, because the classic loop (`tzcnt`, store, `blsr`, repeat) is a loop-carried dependency chain of length popcount.

Jsonifier's answer differs by ISA.

**AVX-512: fully vectorized drain.** With `VBMI2` available, the bitmask never enters a scalar loop at all. `_mm512_maskz_compress_epi8` compresses a constant 0..63 byte ramp under the structural mask, producing the set-bit positions as packed bytes; up to four byte-to-dword widenings plus a broadcast base-add stream up to 64 indices to the tape in a handful of instructions:

```cpp
const __m512i indexes{ _mm512_maskz_compress_epi8(bits, compressionMask) };
const __m512i startIndexLocal{ _mm512_add_epi32(strIdxVec, _mm512_set1_epi32(bitTotal)) };
__m512i t0{ _mm512_cvtepu8_epi32(_mm512_castsi512_si128(indexes)) };
_mm512_storeu_si512(tape, _mm512_add_epi32(t0, startIndexLocal));
```

The widening cascade is guarded by the lane's precomputed popcount (`count > 16`, `> 32`, `> 48`), so sparse blocks pay for one store, not four. simdjson employs the same family of trick: its generic indexer exposes a `CUSTOM_BIT_INDEXER` hook, and the Icelake kernel fills it with its own `VBMI2` compress-based extractor. On this ISA the two libraries again share the inner mechanism, and the performance separation comes from the surrounding step architecture (§4.1, §4.4 drain scheduling below) rather than the extraction primitive.

**AVX2/AVX/NEON: the folded stepped drain.** Without byte-compress, extraction must use the tzcnt chain, but the chain's *structure* is still a compile-time decision. `write_indices_functor` emits one extract-advance pair per index; `write_indices_stepped_functor` groups them into bursts of `simdTapeStep` writes and tests the count only at every fourth index:

```cpp
template<bool gateQuotes> struct write_indices_functor<gateQuotes> {
	using size_type = uint64_t;

	template<uint64_t index> JSONIFIER_INLINE static void impl(size_type base, size_type& __restrict bits, write_structural_index_ptr tape) noexcept {
		tape[static_cast<uint64_t>(tag<index>{})] = index_extractor<gateQuotes>::impl(base, bits);
		bits									  = simd::tape_writer_op::advance(bits);
	}
};

template<uint64_t step, bool gateQuotes> struct write_indices_stepped_functor {
	using size_type = uint64_t;

	template<uint64_t index> JSONIFIER_INLINE static bool impl(size_type base, size_type& __restrict bits, write_structural_index_ptr tape, uint64_t cnt) noexcept {
		if constexpr (index % 4 != 0) {
			functor_runner<write_indices_functor, make_integer_sequence<step>, gateQuotes>::impl(base, bits, tape + index);
			return true;
		} else if constexpr (index > 0) {
			if ((index < cnt)) [[unlikely]] {
				functor_runner<write_indices_functor, make_integer_sequence<step>, gateQuotes>::impl(base, bits, tape + index);
				return true;
			} else {
				return false;
			}
		} else {
			functor_runner<write_indices_functor, make_integer_sequence<step>, gateQuotes>::impl(base, bits, tape + index);
			return true;
		}
	}
};
```

The `functor_runner`'s `implAnd` expands a stepped range sequence `<0, 64, simdTapeStep>` through an `&&`-fold: each group writes `simdTapeStep` indices *unconditionally* (over-writing garbage past the true count is harmless, since the tape cursor only advances by the real popcount), and the fold short-circuits at the first tested index that reaches the count. One predictable branch per four extractions instead of one per extraction.

Credit where due: simdjson's current generic `bit_indexer` implements the same stepped-burst pattern (`write_indexes_stepped<START, END, STEP>` via recursive template expansion, unconditional bursts, `simdjson_unlikely` short-circuit checks at each group boundary), with the burst size exposed as a build macro (`SIMDJSON_STRUCTURAL_INDEXER_STEP`, default 4). The two libraries have converged on the extraction inner loop itself. The divergences are in everything around it:

- **Coverage.** simdjson's stepped expansion runs to a fixed `STEP_UNTIL` of 24 set bits and falls back to a plain scalar loop for denser blocks; Jsonifier's fold covers the full 0..64 range at the same stride.
- **Tuning axis.** simdjson's STEP is one global knob; Jsonifier's `simdTapeStep` is swept and pinned per (ISA × compiler) cell, jointly with `simdBlocksPerStep`, because the two constants interact. (§4.1).
- **Drain scheduling.** This is the structural difference. simdjson pipelines at a depth of one block: each `next()` call drains the *previous* block's structurals while the current block is being classified. Jsonifier defers draining for an entire step: up to eight masks and their popcounts are materialized in `bitsArr`/`cntsArr` before `add_tape_values` drains them back-to-back, each lane's tape destination precomputed from the popcount prefix. One independent tzcnt chain per block (four or eight, per §4.1) with no interleaved classification dependencies, handed to the out-of-order core as one batch.

Above the per-lane drain sits the same fold pattern at block scope. `add_tape_values` drains all blocks of a step, after `laneOffsets` has turned the popcounts into every lane's starting position with a small tree of adds. The AVX2 and NEON form:

```cpp
template<bool gateQuotes = true> JSONIFIER_INLINE static void impl(const array<uint64_t, blocksPerStep>& __restrict bitsArr,
	const array<uint64_t, blocksPerStep>& __restrict cnts, write_structural_index_ptr tape, size_type strIdx) noexcept {
	const array<uint64_t, blocksPerStep> offsets{ laneOffsets(cnts) };
	(drainLane<indices, gateQuotes>(bitsArr, cnts, tape + offsets[tag<indices>{}], strIdx), ...);
}
```

Because the popcounts are known before the drain starts, the drains of successive blocks have no data dependence on each other's tzcnt chains; each lane knows its destination offset up front. The classification of the step's later blocks and the drain of block *N* are independent instruction streams the scheduler is free to interleave.

## 5. Stage 2: the tape-driven iterator

Stage 2 is not a separate parser; it is a *specialization* of the same `json_cursor` interface over `write_structural_index_ptr` instead of `read_buffer_ptr`. The reflection-driven parse machinery (`parse_impl`, the dispatch tables, the anti-hash learning) is written once against the cursor interface: `cursor_t<options, context_type>` picks the specialization from the context's `iterator_type`, and the `json_cursor<parseOpts, write_structural_index_ptr>` specialization supplies the token-navigation primitives:

```cpp
template<typename context_type> JSONIFIER_INLINE static bool skipValue(write_structural_index_ptr& iter, context_type& context) noexcept {
	if (iter >= context.endIter) [[unlikely]] {
		return reject<parse_statuses::unexpected_end_of_input>(iter, context);
	}
	const char first = static_cast<char>(*valuePtr(iter, context));
	if (first == '{' || first == '[') {
		return skipToDepthZero(iter, 0, context);
	}
	++iter;
	return true;
}
```

`nestingDeltaTable` maps `{` and `[` to +1, `}` and `]` to −1 and every other byte to 0. `skipToDepthZero` adds four entries per iteration and tests the four running depths with a single branch, so a skip needs one table load and one add per tape entry.

This is what the tape offers partial reading: skipping an unwanted value is `++iter`. Skipping an entire unwanted subtree touches only its structural characters, one indexed byte load per structural entry, and never the bytes in between. `skipString` is a single increment, because stage 1 already resolved every escape sequence's effect on string extent.

The raw-pointer cursor has no index to follow, so it skips with SIMD instead. `container_skipper` runs the escape and quote logic of §4.2 over 64-byte blocks, counts the opening and closing brackets outside strings with two popcounts per block, and only looks at individual brackets in the block where the depth can reach zero. On AVX builds `member_skipper` also keeps the quote mask of the current block, so hopping over an unwanted key or string value is a bit scan. NEON builds have the container skipper but not the member skipper. And once an object has every member the type asks for, `skipRemainingObject` jumps to its closing brace, on both cursors.

So the tape's cost per skipped subtree follows its structural characters, plus the cost of building the tape, and the fused path's follows its bytes, 64 at a time. §2.6 and §2.8 measure where each wins: long numeric arrays, dense in commas, favor the fused path everywhere, and on NEON and AVX-512 the tape takes a good share of the rest. For prettify and minify, where the transformation is literally "copy bytes, adjusting whitespace at structural positions", the structural index is the work itself.

The same routing logic appears in stage 1's own entry point: `reset<minified>` selects between the whitespace-aware and whitespace-free classification pipelines, and the tail-block handling pads with `0x20`, indexes the pad, then retroactively pops any tape entries pointing past the true document length: branchless main loop, exact tape.

## 6. Distributed UTF-8 validation

Let's be precise about what simdjson does, because it is also an in-register scheme: `json_structural_indexer::next` feeds every 64-byte block into `utf8_checker::check_next_input` using the very registers the classifier just loaded. Validation is fused into stage 1, costs no extra pass over memory, and covers the entire input. (The standalone `generic_validate_utf8` exists too, for the buffer-validation API.) On Demand then additionally defers some string-level checks to traversal.

So the distinction is not "in-register versus dedicated pass" over the document; neither library makes one. The distinction is **scope and location**:

- **simdjson** validates *all input bytes*, in *stage 1*. Elegant and total, but it means the range checker runs over structural characters, whitespace, numbers, and literals, bytes that a JSON parser's own grammar already constrains to ASCII. For a document that is 70% non-string content, 70% of the validation work confirms what token matching would prove for free.
- **Jsonifier** validates *string bytes only*, when it *parses a string*. Everything outside strings is implicitly ASCII-constrained: structural characters are matched literally, numbers pass through a digit-table parser, `true`/`false`/`null` are compared as packed integer constants; any non-ASCII byte in those positions is a parse error by construction, no range checker required. The only place arbitrary bytes can legally appear is inside strings, and that is exactly, and only, where `utf8_register_validator` runs.

One qualifier bounds the claim: simdjson's checker has an ASCII fast path, so on ASCII-heavy input its whole-buffer cost is roughly one reduction and one test per block. The scope distinction survives it, since Jsonifier runs no validation instructions at all over non-string bytes.

Jsonifier ships the same range-based algorithm simdjson uses (the `byte1High`/`byte1Low`/`byte2High` nibble-lookup classifier with the `carry`/`tooShort`/`tooLong`/`surrogate` error-bit algebra) in two deployments. The first, the standalone `validateUtf8` built on `utf8_checker`, is the conventional block validator, with the same ASCII fast path (`orAll` the block's registers, one test, skip the multibyte machinery). The second is the distributed one, in `string_cascade.hpp`. On AVX-512 it is part of the loop that copies and unescapes the string:

```cpp
const simd_register_t<width> values{ lane::load(src) };
validator.checkRegister(values);
simd::storeU(values, dst);
const uint64_t stopMask{ lane::stops(values, quotes, slashes, spaces) };
```

On AVX2 and NEON the string's bytes are validated first, in their own loop over 32 or 16-byte registers, and copied and unescaped after. The fused path has a cheaper case in front of both: the scan that finds the closing quote also notes whether any byte was non-ASCII or a backslash, and a plain ASCII string is copied with no range check at all.

The validator carries `prevInput`/`incompleteRegister` across registers exactly as the block checker carries them across blocks, and the last partial register is padded with `0x20` (an innocuous ASCII byte), so multi-byte sequences spanning register boundaries are still caught, and a string ending mid-sequence trips the incomplete carry. Where a scan steps down through narrower SIMD widths, the carry crosses each step in a compact `utf8_validation_state` holding the last three bytes. The companion paper *Batched Drain, Fused Scan* [3] covers this mechanism in full in its §6.1.

The consequence differs by path. On simdjson's architecture, validation work is proportional to *input bytes*: every block, string or not, at minimum passes through the checker's ASCII test, and any block containing non-ASCII runs the full multibyte carry chain. On Jsonifier's, validation work is proportional to *string bytes*, and it never touches non-string content at all. A document that is mostly numbers, structure, and whitespace validates nearly for free; the grammar itself is the validator for everything the range checker skips. There is also a timing difference: simdjson's stage-1 fusion produces its verdict at `check_eof`, after the whole input is scanned; Jsonifier's distributed scheme delivers a strict per-string verdict at each string's closing quote, so an invalid byte fails the parse at the value that contains it. It is always on: there is no option to disable it, because its cost is already confined to string bytes.

## 7. Where the two libraries stand

| Dimension | simdjson | Jsonifier |
|---|---|---|
| Stage-1 usage | Unconditional, all documents | Prettify, minify, and reads with `partialRead` set |
| Full-document parse | Stage 1 + On Demand traversal | Single fused pass, schema-directed; faster than its own two-stage path, freshly allocated, on 113 of 120 minified documents and 103 of 120 prettified ones (60 of 72 on x86, 43 of 48 on the M1); the tape keeps prettified Marine IK on x86 (see §2.2) |
| Target of stage 2 | DOM / lazy generic values | Reflected concrete types via shared cursor interface |
| Out-of-order keys | Forward scan + wrap-around rescan per lookup, per object; no memory across documents | One hash fallback, then learned per-slot order correction (thread-local, per stream) |
| Schema knowledge (known-type workloads) | Exists in caller's traversal code, invisible to the library | Declared once via reflection, consumed by the architecture |
| Step size | 128 bytes (two 64-byte blocks), pipelined one block deep | 256–512 bytes, per-(ISA × compiler) constant |
| Bit extraction | Stepped tzcnt bursts (global STEP macro, scalar tail past 24 bits); VBMI2 compress on Icelake | Same primitives, but full-range folded bursts with per-toolchain-swept stride |
| Drain scheduling | Previous block drained during current block's classification | Whole-step deferred batch drain, lane offsets precomputed from popcounts |
| Escape short-circuit | Yes (zero-backslash fast exit) | Yes (same) |
| In-string prefix-XOR | Computed every block | Skipped for quoteless blocks on x86, except AVX-512 builds made on Intel processors |
| UTF-8 validation | In-register, fused into stage 1, over all input bytes (ASCII fast path per block); verdict at EOF | In string parsing, over string bytes only; verdict per string |
| Specialization axis | Runtime CPU dispatch through virtual functions (core/DOM API); On Demand mostly fixed at compile time | One ISA tier per build, chosen at configure time; no virtual calls and no runtime dispatch, so everything is compile-time (Cathedral Architecture) |

The last row is the root of every other difference. simdjson's core API can ship one x86 binary that picks its instruction set at run time; Jsonifier deliberately does not. Its founding constraint is that apart from the data, nothing is decided at run time. The schema, the compiler, the parse options and the instruction-set tier are all known at build time, so every routing decision in this paper (tape or no tape, whitespace lane or not, 2, 4 or 8 blocks, tape step of 2 or 4) is still resolved before the first byte is read.

The tier is chosen when CMake configures the project, by a detector run on the build machine or from `JSONIFIER_CPU_INSTRUCTIONS` (and capped with `JSONIFIER_SIMD_TIER`), and the whole library is compiled once for it, so every call is a direct, inlinable call with no per-call check. simdjson dispatches its core and DOM API through virtual functions per ISA, while its On Demand front end is mostly fixed at compile time. Jsonifier keeps one tier per build because per-function target attributes do not reach force-inlined callables passed into standard-library templates such as `resize_and_overwrite`, which GCC and Clang then reject. The cost is portability: a binary for mixed hardware is configured for the lowest tier it must support.

## 8. Conclusion

The two-stage model is a genuinely great algorithm. Jsonifier's stage 1 is an unapologetic descendant of Langdale and Lemire's design, and credits it in source. The contribution here is architectural discipline about *when* to run it. A structural tape is an index, and indexes are worth building exactly when you will not read the whole book. Jsonifier builds it for structural transforms and for partial reads that ask for it, skips it for everything else, validates UTF-8 only where strings are, and lets the compiler specialize every remaining decision down to per-toolchain loop geometry. With both paths in one binary, the fused path wins 216 of the 240 freshly allocated full-parse tests on five AVX2 and NEON builds: 113 of 120 minified documents and 103 of 120 prettified ones, with 7 ties. Partial reading is where the choice depends on the machine: with SIMD member skipping the fused path wins 138 of 144 sparse tests on AVX2, while the tape takes 25 of 96 on the M1 and 87 of 288 on AVX-512. Against simdjson On Demand, the faster path wins 264 of 265 full parses and 236 of 240 sparse reads freshly allocated on AVX2 and NEON, and 316 of 318 and 285 of 288 on AVX-512. The stage-1 + reflection path beats simdjson's reflection reader on 75 of 96 freshly allocated and 85 of 96 reused on the two AVX2 and NEON GCC builds, and on 74 and 78 of 96 on the two AVX-512 ones. The benchmarks are the receipts.

---

*Jsonifier is MIT-licensed and available at github.com/nihilai-collective/Jsonifier [4]. Benchmark methodology and full sweep data: github.com/nihilai-collective/Json-Performance [5].*

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson. https://github.com/simdjson/simdjson (commit 75070390e).
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
