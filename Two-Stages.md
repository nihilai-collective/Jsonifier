# Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier

**Nihilai Collective Corp: Engineering Papers**  
*Nihilai Collective Corp*  
*Jsonifier, November 2026*  

---

## Abstract

Since Langdale and Lemire's 2019 paper *Parsing Gigabytes of JSON per Second*, the two-stage SIMD parsing model, a vectorized structural-indexing pass (stage 1) followed by a tape-driven materialization pass (stage 2), has been treated as the canonical architecture for high-performance JSON processing. simdjson, the reference implementation, routes every document through stage 1 unconditionally.

Jsonifier takes a different position: **two-stage parsing is a specialized tool, not a mandatory front door.** When parsing a full document into concrete, reflection-registered C++ types, every structural fact the tape would record is rediscovered anyway during value materialization, so building the tape means touching every byte twice for information used once. Jsonifier therefore parses full documents in a single fused pass, and reserves its stage-1 + stage-2 machinery for the workloads where a structural index genuinely pays for itself: partial/unordered reading, prettifying, and minifying. Measured with both paths compiled into one binary across the 220 corpus tests of five builds, skipping the tape wins 107 of the 110 minified documents, with 2 ties, and 79 of the 110 prettified ones, with 7 ties; the tape's 25 wins come mostly from the float- and number-heavy Marine IK, Canada and CitmCatalog documents on x86 and from prettified documents on the M2 Pro. Three AVX-512 builds show the same shape: the fused path wins all 66 of their minified documents and 43 of their 66 prettified ones, with 3 ties.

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

(We scope the double-load claim deliberately: a two-stage consumer that *skips* content, such as simdjson's On Demand API skipping unrequested fields, does not reload the skipped bytes in its second pass. That is exactly the workload where the tape earns its keep, and exactly why Jsonifier retains the two-stage machinery for partial reading. The accounting above describes the full-materialization case, where nothing is skipped and the tape's information is fully redundant with the walk.)

For full-document parsing into known types, the tape is overhead in principle, and in practice skipping it is faster on nearly every document measured, indented or not, with the float-heavy exceptions §2.4 names. §2.1 through §2.4 measure both paths in one binary on five platform/compiler builds.

**The routing rule is simple: the two-stage machinery is engaged for partial reading, prettifying, and minifying: workloads where the caller does *not* want every value, or wants pure structural transformation. Full-document parsing takes the single-pass path.** §2.4 shows where the measurements say that rule should be refined.

One objection is that Jsonifier's requirement of ahead-of-time registration (`jsonifier::core<T>`) concedes generality that simdjson retains, since simdjson parses arbitrary documents with no such declaration. For truly dynamic workloads (schemas unknown until runtime, exploratory traversal, structural transformation of unknown documents), this is correct, and simdjson's DOM and On Demand models are the appropriate tools; Jsonifier's registration model simply does not address that problem. But for the workload this paper concerns, parsing documents into concrete types the caller has defined, the objection dissolves on inspection, because the schema knowledge exists at compile time in both programs. A simdjson caller materializing a struct writes the schema into their source as a sequence of field accesses in a fixed order chosen at authoring time; that traversal code is a schema declaration in imperative clothing. The difference is legibility: as hand-written traversal the knowledge is opaque to the library, while as a reflection registration it becomes architecture (fused member headers, adaptive order recovery, and the routing rule above). It is the same schema, declared once where the compiler can consume it versus restated per call site where it cannot.

### 2.1 Method: both paths in one binary

Every comparison in this section comes from the [Json-Performance](https://github.com/nihilai-collective/Json-Performance) sweep [5] published November 30, 2026, with Jsonifier [b2e57bf](https://github.com/nihilai-collective/jsonifier/commit/b2e57bf), Glaze [283c966](https://github.com/stephenberry/glaze/commit/283c9664), simdjson [6584ccc](https://github.com/simdjson/simdjson/commit/6584ccc9c) and BenchmarkSuite [23af44c](https://github.com/nihilai-collective/benchmarksuite/commit/23af44c) on every build. The harness registers both Jsonifier paths in the same binary. "jsonifier" is the default fused single-pass path, which the harness calls scalar structural iteration. "jsonifier (two-stage)" makes exactly the same `parseJson` call with `partialRead` set, which routes it through stage 1 and then stage 2. The sweep registers the two-stage path on the 44 corpus tests of each build but not on the five POD-type tests, so the fused-against-two-stage comparisons below cover corpus documents only. "simdjson (ondemand)" is the reference for §2.2 to §2.4. Glaze runs in the same sweep and appears here only in the validation test of §2.7, and `simdjson (reflection)`, simdjson 5's C++26 static-reflection reader, gets its own comparison in §2.5. Because the two Jsonifier paths are compiled together, run back to back on each test, and ranked against each other by the same statistics, the only thing that differs between them is the path.

All libraries parse fully into the target data structures and perform UTF-8 validation. Every test runs twice. In the freshly allocated run, every iteration constructs a new object to parse into and destroys it again inside the timed region, so allocation and deallocation are part of each measurement. In the reused run, labelled "(Reused)" in the sweep, the object is created once and held across iterations; it is cleared, keeping its capacity, outside the timed region before each iteration, so only the parse itself is measured. Parser instances are reused in both. §2.2, §2.3, §2.5 and §2.6 give both runs; the discussion in §2.4 quotes the freshly allocated run unless it says otherwise. Each build runs 49 full-parse tests: five POD-type tests (arrays of a single value type: Bool, Double, Int64, String, Uint64), eleven corpus documents in minified and prettified form, and "Small" cut-down copies of the same eleven documents (at most 5 KiB minified) in both forms, which weigh per-call overhead more heavily than the full-size documents. Two of the documents, "Marine IK Reverse" and its Small copy, request every key in the reverse of its document order; in every other test, all libraries receive keys in document order. The sweep also runs a partial-reading test on the Twitter document and its Small copy, which §2.6 covers, and a validation-only test, which §2.7 covers.

Sampling is adaptive. Iterations start at 100 and double each epoch, and sampling does not stop early: epochs continue until 5 seconds have elapsed or the iteration cap of 100,000 is reached. Every epoch after the first is scored by its relative standard error plus its epoch-over-epoch mean shift, and the lowest-scoring epoch is kept as the result. A result counts as converged only if that epoch has RSE below 5% and mean shift below 2.5% on the three x86 builds (10% and 5% on the virtualized M2 Pro), and non-converged results stay in the rankings and tallies, marked n/c in the tables. Six freshly allocated full-parse rows contain non-converged results, four on macOS/GCC and two on macOS/Clang, as do three reused rows, two on macOS/GCC and one on macOS/Clang; every Windows and Linux row converged. Ties are declared by Welch's t-test on the kept epoch (two-sided, p < 0.05), and every verdict in this paper is a pairwise test between the two libraries or paths named in its column. Keeping the quietest epoch raises absolute throughput somewhat, identically for every library, and resolves small differences as wins or losses more often than a first-to-converge rule would, which is why ties are rare.

### 2.2 Fused against two-stage

Ranked head to head on the 220 corpus tests, the fused path wins 186, 9 are statistical ties, and the two-stage path wins 25:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 36 | 0 | 8 | 44 of 44 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 39 | 0 | 5 | 44 of 44 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 39 | 0 | 5 | 44 of 44 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 35 | 5 | 4 | 41 of 44 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 37 | 4 | 3 | 42 of 44 |
| **Aggregate** | **186** | **9** | **25** | **215 of 220** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 11 / 0 / 0 | 22 / 0 / 0 | 20 / 2 / 0 |
| Prettified corpus documents | 8 / 0 / 3 | 18 / 0 / 4 | 15 / 5 / 2 |
| Small minified documents | 11 / 0 / 0 | 22 / 0 / 0 | 21 / 0 / 1 |
| Small prettified documents | 6 / 0 / 5 | 16 / 0 / 6 | 16 / 2 / 4 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 49 / 0 / 0 | 48 / 1 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 49 / 0 / 0 | 49 / 0 / 0 |
| **Aggregate** | **245 / 0 / 0** | **244 / 1 / 0** |

**Reused objects.** With the target object held across iterations:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 38 | 1 | 5 | 44 of 44 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 39 | 0 | 5 | 44 of 44 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 39 | 0 | 5 | 44 of 44 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 34 | 3 | 7 | 42 of 44 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 39 | 1 | 4 | 43 of 44 |
| **Aggregate** | **189** | **5** | **26** | **217 of 220** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 11 / 0 / 0 | 22 / 0 / 0 | 22 / 0 / 0 |
| Prettified corpus documents | 7 / 1 / 3 | 18 / 0 / 4 | 16 / 3 / 3 |
| Small minified documents | 11 / 0 / 0 | 22 / 0 / 0 | 21 / 1 / 0 |
| Small prettified documents | 9 / 0 / 2 | 16 / 0 / 6 | 14 / 0 / 8 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 48 / 0 / 1 | 48 / 0 / 1 |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 49 / 0 / 0 | 49 / 0 / 0 |
| **Aggregate** | **244 / 0 / 1** | **244 / 0 / 1** |

With objects reused, across the 220 corpus tests the fused path wins 189, ties 5 and loses 26 to the two-stage path. On x86 the fused path wins all 66 minified documents and 50 of the 66 prettified ones, with 1 tie (prettified Canada under MSVC); the tape's 15 wins are the four Marine IK documents on each build plus prettified CitmCatalog under MSVC and Canada Small on both Linux builds. On the M2 Pro the fused path wins 43 of the 44 minified documents, with 1 tie (Canada Small on macOS/GCC), and 30 of the 44 prettified ones, with 3 ties and 11 tape wins. Against simdjson, the faster Jsonifier path and the fused path alone each win 244 of the 245 and lose 1, prettified Canada on macOS/GCC (1,191 against simdjson's 1,273 MiB/s, 0.94×).

### 2.3 Per-test results

Throughput is in MiB/s. "Faster Jsonifier path" is the Welch's t-test verdict between the two Jsonifier paths, "Best Jsonifier path vs simdjson" is the verdict for whichever of the two has the higher throughput. Ratios here and in §2.4 are computed from unrounded throughput, so one recomputed from the rounded columns can differ in the last digit.

#### Freshly allocated objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 664 | n/a | 177 | n/a | n/a | Win |
| Double (POD) | 897 | n/a | 336 | n/a | n/a | Win |
| Int64 (POD) | 995 | n/a | 321 | n/a | n/a | Win |
| String (POD) | 677 | n/a | 473 | n/a | n/a | Win |
| Uint64 (POD) | 1,002 | n/a | 299 | n/a | n/a | Win |
| Apache Builds (minified) | 911 | 826 | 755 | 1.10× | Fused | Win |
| Canada (minified) | 698 | 645 | 436 | 1.08× | Fused | Win |
| Apache Builds (prettified) | 1,173 | 1,038 | 971 | 1.13× | Fused | Win |
| Canada (prettified) | 1,488 | 1,460 | 1,006 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,655 | 1,294 | 631 | 1.28× | Fused | Win |
| CitmCatalog (prettified) | 2,660 | 2,698 | 1,366 | 0.99× | Two-stage | Win |
| Discord (minified) | 1,404 | 1,048 | 772 | 1.34× | Fused | Win |
| Discord (prettified) | 1,581 | 1,498 | 1,118 | 1.06× | Fused | Win |
| Github Events (minified) | 1,084 | 943 | 750 | 1.15× | Fused | Win |
| Google Maps Response (minified) | 1,343 | 1,108 | 603 | 1.21× | Fused | Win |
| Github Events (prettified) | 1,168 | 1,112 | 889 | 1.05× | Fused | Win |
| Google Maps Response (prettified) | 2,333 | 2,152 | 1,237 | 1.08× | Fused | Win |
| Instruments (minified) | 2,189 | 1,442 | 924 | 1.52× | Fused | Win |
| Instruments (prettified) | 2,548 | 2,329 | 1,502 | 1.09× | Fused | Win |
| Marine IK Reverse (minified) | 698 | 605 | 204 | 1.15× | Fused | Win |
| Marine IK Reverse (prettified) | 2,060 | 2,196 | 707 | 0.94× | Two-stage | Win |
| Marine IK (minified) | 734 | 630 | 361 | 1.16× | Fused | Win |
| Marine IK (prettified) | 2,163 | 2,256 | 1,314 | 0.96× | Two-stage | Win |
| Random (minified) | 948 | 759 | 592 | 1.25× | Fused | Win |
| Random (prettified) | 1,291 | 1,126 | 900 | 1.15× | Fused | Win |
| Twitter (minified) | 1,459 | 1,130 | 961 | 1.29× | Fused | Win |
| Twitter (prettified) | 1,582 | 1,434 | 1,246 | 1.10× | Fused | Win |
| Apache Builds Small (minified) | 1,470 | 1,241 | 864 | 1.18× | Fused | Win |
| Canada Small (minified) | 623 | 575 | 355 | 1.08× | Fused | Win |
| Apache Builds Small (prettified) | 1,621 | 1,504 | 1,064 | 1.08× | Fused | Win |
| Canada Small (prettified) | 1,354 | 1,384 | 856 | 0.98× | Two-stage | Win |
| CitmCatalog Small (minified) | 836 | 697 | 539 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 1,204 | 1,212 | 950 | 0.99× | Two-stage | Win |
| Discord Small (minified) | 1,371 | 1,029 | 759 | 1.33× | Fused | Win |
| Discord Small (prettified) | 1,431 | 1,385 | 1,024 | 1.03× | Fused | Win |
| Github Events Small (minified) | 1,212 | 988 | 786 | 1.23× | Fused | Win |
| Google Maps Response Small (minified) | 1,178 | 971 | 615 | 1.21× | Fused | Win |
| Github Events Small (prettified) | 1,218 | 1,247 | 985 | 0.98× | Two-stage | Win |
| Google Maps Response Small (prettified) | 2,056 | 1,929 | 1,244 | 1.07× | Fused | Win |
| Instruments Small (minified) | 2,223 | 1,405 | 908 | 1.58× | Fused | Win |
| Instruments Small (prettified) | 2,504 | 2,300 | 1,470 | 1.09× | Fused | Win |
| Marine IK Reverse Small (minified) | 490 | 441 | 163 | 1.11× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,374 | 1,645 | 617 | 0.84× | Two-stage | Win |
| Marine IK Small (minified) | 558 | 484 | 317 | 1.15× | Fused | Win |
| Marine IK Small (prettified) | 1,551 | 1,767 | 1,176 | 0.88× | Two-stage | Win |
| Random Small (minified) | 1,071 | 842 | 563 | 1.27× | Fused | Win |
| Random Small (prettified) | 1,429 | 1,263 | 869 | 1.13× | Fused | Win |
| Twitter Small (minified) | 1,803 | 1,367 | 1,417 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 1,819 | 1,714 | 1,809 | 1.06× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,921 | n/a | 481 | n/a | n/a | Win |
| Double (POD) | 1,175 | n/a | 417 | n/a | n/a | Win |
| Int64 (POD) | 1,565 | n/a | 362 | n/a | n/a | Win |
| String (POD) | 1,294 | n/a | 918 | n/a | n/a | Win |
| Uint64 (POD) | 1,528 | n/a | 346 | n/a | n/a | Win |
| Apache Builds (minified) | 1,778 | 1,420 | 1,213 | 1.25× | Fused | Win |
| Canada (minified) | 938 | 836 | 787 | 1.12× | Fused | Win |
| Apache Builds (prettified) | 2,069 | 1,728 | 1,561 | 1.20× | Fused | Win |
| Canada (prettified) | 1,866 | 1,843 | 1,762 | 1.01× | Fused | Win |
| CitmCatalog (minified) | 2,370 | 1,722 | 1,087 | 1.38× | Fused | Win |
| CitmCatalog (prettified) | 3,847 | 3,467 | 2,310 | 1.11× | Fused | Win |
| Discord (minified) | 2,395 | 1,779 | 917 | 1.35× | Fused | Win |
| Discord (prettified) | 2,951 | 2,437 | 1,341 | 1.21× | Fused | Win |
| Github Events (minified) | 1,755 | 1,442 | 946 | 1.22× | Fused | Win |
| Google Maps Response (minified) | 2,550 | 1,720 | 1,053 | 1.48× | Fused | Win |
| Github Events (prettified) | 2,048 | 1,684 | 1,158 | 1.22× | Fused | Win |
| Google Maps Response (prettified) | 3,629 | 3,159 | 2,175 | 1.15× | Fused | Win |
| Instruments (minified) | 2,396 | 1,954 | 706 | 1.23× | Fused | Win |
| Instruments (prettified) | 3,557 | 2,928 | 1,167 | 1.21× | Fused | Win |
| Marine IK Reverse (minified) | 815 | 726 | 585 | 1.12× | Fused | Win |
| Marine IK Reverse (prettified) | 2,334 | 2,585 | 2,132 | 0.90× | Two-stage | Win |
| Marine IK (minified) | 827 | 723 | 585 | 1.14× | Fused | Win |
| Marine IK (prettified) | 2,376 | 2,563 | 2,130 | 0.93× | Two-stage | Win |
| Random (minified) | 1,275 | 1,128 | 808 | 1.13× | Fused | Win |
| Random (prettified) | 2,186 | 1,646 | 1,223 | 1.33× | Fused | Win |
| Twitter (minified) | 1,966 | 1,550 | 920 | 1.27× | Fused | Win |
| Twitter (prettified) | 2,483 | 2,015 | 1,221 | 1.23× | Fused | Win |
| Apache Builds Small (minified) | 2,971 | 2,090 | 1,382 | 1.42× | Fused | Win |
| Canada Small (minified) | 863 | 794 | 751 | 1.09× | Fused | Win |
| Apache Builds Small (prettified) | 3,032 | 2,464 | 1,712 | 1.23× | Fused | Win |
| Canada Small (prettified) | 1,781 | 1,830 | 1,782 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,674 | 1,359 | 968 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 2,403 | 2,237 | 1,688 | 1.07× | Fused | Win |
| Discord Small (minified) | 2,181 | 1,626 | 781 | 1.34× | Fused | Win |
| Discord Small (prettified) | 2,561 | 2,129 | 1,049 | 1.20× | Fused | Win |
| Github Events Small (minified) | 2,291 | 1,753 | 1,348 | 1.31× | Fused | Win |
| Google Maps Response Small (minified) | 2,422 | 1,613 | 1,060 | 1.50× | Fused | Win |
| Github Events Small (prettified) | 2,458 | 2,116 | 1,652 | 1.16× | Fused | Win |
| Google Maps Response Small (prettified) | 3,540 | 2,947 | 2,125 | 1.20× | Fused | Win |
| Instruments Small (minified) | 2,463 | 1,916 | 644 | 1.29× | Fused | Win |
| Instruments Small (prettified) | 3,541 | 2,891 | 1,058 | 1.22× | Fused | Win |
| Marine IK Reverse Small (minified) | 803 | 671 | 504 | 1.20× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,051 | 2,393 | 1,828 | 0.86× | Two-stage | Win |
| Marine IK Small (minified) | 856 | 701 | 500 | 1.22× | Fused | Win |
| Marine IK Small (prettified) | 2,192 | 2,531 | 1,868 | 0.87× | Two-stage | Win |
| Random Small (minified) | 1,564 | 1,427 | 838 | 1.10× | Fused | Win |
| Random Small (prettified) | 2,684 | 2,113 | 1,288 | 1.27× | Fused | Win |
| Twitter Small (minified) | 2,589 | 2,114 | 1,021 | 1.22× | Fused | Win |
| Twitter Small (prettified) | 3,180 | 2,733 | 1,337 | 1.16× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,374 | n/a | 469 | n/a | n/a | Win |
| Double (POD) | 1,116 | n/a | 427 | n/a | n/a | Win |
| Int64 (POD) | 1,750 | n/a | 390 | n/a | n/a | Win |
| String (POD) | 1,350 | n/a | 912 | n/a | n/a | Win |
| Uint64 (POD) | 1,760 | n/a | 361 | n/a | n/a | Win |
| Apache Builds (minified) | 1,847 | 1,379 | 1,383 | 1.34× | Fused | Win |
| Canada (minified) | 928 | 786 | 755 | 1.18× | Fused | Win |
| Apache Builds (prettified) | 2,117 | 1,721 | 1,760 | 1.23× | Fused | Win |
| Canada (prettified) | 1,918 | 1,850 | 1,718 | 1.04× | Fused | Win |
| CitmCatalog (minified) | 2,577 | 1,902 | 1,445 | 1.35× | Fused | Win |
| CitmCatalog (prettified) | 4,006 | 3,703 | 2,971 | 1.08× | Fused | Win |
| Discord (minified) | 2,664 | 1,848 | 1,343 | 1.44× | Fused | Win |
| Discord (prettified) | 3,110 | 2,544 | 1,882 | 1.22× | Fused | Win |
| Github Events (minified) | 2,161 | 1,461 | 1,478 | 1.48× | Fused | Win |
| Google Maps Response (minified) | 2,731 | 1,727 | 1,201 | 1.58× | Fused | Win |
| Github Events (prettified) | 2,324 | 1,938 | 1,814 | 1.20× | Fused | Win |
| Google Maps Response (prettified) | 4,039 | 3,194 | 2,417 | 1.26× | Fused | Win |
| Instruments (minified) | 2,672 | 1,997 | 1,490 | 1.34× | Fused | Win |
| Instruments (prettified) | 3,635 | 3,097 | 2,391 | 1.17× | Fused | Win |
| Marine IK Reverse (minified) | 781 | 670 | 549 | 1.17× | Fused | Win |
| Marine IK Reverse (prettified) | 2,272 | 2,468 | 2,006 | 0.92× | Two-stage | Win |
| Marine IK (minified) | 785 | 666 | 564 | 1.18× | Fused | Win |
| Marine IK (prettified) | 2,318 | 2,437 | 2,044 | 0.95× | Two-stage | Win |
| Random (minified) | 1,617 | 1,128 | 979 | 1.43× | Fused | Win |
| Random (prettified) | 2,161 | 1,681 | 1,481 | 1.29× | Fused | Win |
| Twitter (minified) | 2,019 | 1,553 | 1,175 | 1.30× | Fused | Win |
| Twitter (prettified) | 2,457 | 1,978 | 1,529 | 1.24× | Fused | Win |
| Apache Builds Small (minified) | 2,968 | 2,030 | 1,712 | 1.46× | Fused | Win |
| Canada Small (minified) | 898 | 801 | 671 | 1.12× | Fused | Win |
| Apache Builds Small (prettified) | 3,027 | 2,394 | 2,120 | 1.26× | Fused | Win |
| Canada Small (prettified) | 1,884 | 1,920 | 1,622 | 0.98× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,907 | 1,441 | 1,249 | 1.32× | Fused | Win |
| CitmCatalog Small (prettified) | 2,558 | 2,375 | 2,127 | 1.08× | Fused | Win |
| Discord Small (minified) | 2,382 | 1,689 | 1,287 | 1.41× | Fused | Win |
| Discord Small (prettified) | 2,655 | 2,190 | 1,728 | 1.21× | Fused | Win |
| Github Events Small (minified) | 2,319 | 1,767 | 1,534 | 1.31× | Fused | Win |
| Google Maps Response Small (minified) | 2,500 | 1,643 | 1,182 | 1.52× | Fused | Win |
| Github Events Small (prettified) | 2,595 | 2,113 | 1,988 | 1.23× | Fused | Win |
| Google Maps Response Small (prettified) | 3,788 | 2,983 | 2,375 | 1.27× | Fused | Win |
| Instruments Small (minified) | 2,832 | 1,972 | 1,347 | 1.44× | Fused | Win |
| Instruments Small (prettified) | 3,641 | 3,089 | 2,159 | 1.18× | Fused | Win |
| Marine IK Reverse Small (minified) | 769 | 677 | 505 | 1.14× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,122 | 2,456 | 1,861 | 0.86× | Two-stage | Win |
| Marine IK Small (minified) | 837 | 694 | 525 | 1.21× | Fused | Win |
| Marine IK Small (prettified) | 2,298 | 2,529 | 1,941 | 0.91× | Two-stage | Win |
| Random Small (minified) | 2,153 | 1,470 | 1,049 | 1.46× | Fused | Win |
| Random Small (prettified) | 2,698 | 2,135 | 1,594 | 1.26× | Fused | Win |
| Twitter Small (minified) | 2,790 | 2,111 | 1,389 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 3,056 | 2,541 | 1,772 | 1.20× | Fused | Win |

**macOS / GCC 16.2 (Apple M2 Pro, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,417 | n/a | 411 | n/a | n/a | Win |
| Double (POD) | 830 | n/a | 284 | n/a | n/a | Win |
| Int64 (POD) | 1,135 | n/a | 257 | n/a | n/a | Win |
| String (POD) | 927 | n/a | 442 | n/a | n/a | Win |
| Uint64 (POD) | 1,098 (n/c) | n/a | 249 | n/a | n/a | Win |
| Apache Builds (minified) | 1,174 | 945 | 786 | 1.24× | Fused | Win |
| Canada (minified) | 556 | 474 | 529 | 1.17× | Fused | Win |
| Apache Builds (prettified) | 1,166 | 1,171 | 979 | 1.00× | Tie | Win |
| Canada (prettified) | 1,258 | 1,026 | 1,070 | 1.23× | Fused | Win |
| CitmCatalog (minified) | 1,812 | 1,308 | 1,050 | 1.39× | Fused | Win |
| CitmCatalog (prettified) | 2,770 | 2,251 | 1,761 | 1.23× | Fused | Win |
| Discord (minified) | 1,697 | 1,148 | 853 | 1.48× | Fused | Win |
| Discord (prettified) | 1,868 | 1,764 | 1,235 | 1.06× | Fused | Win |
| Github Events (minified) | 1,578 | 1,231 | 1,055 | 1.28× | Fused | Win |
| Google Maps Response (minified) | 1,637 | 1,293 | 705 | 1.27× | Fused | Win |
| Github Events (prettified) | 1,632 | 1,567 | 1,307 | 1.04× | Fused | Win |
| Google Maps Response (prettified) | 2,567 | 2,114 | 1,340 | 1.21× | Fused | Win |
| Instruments (minified) | 2,334 | 1,389 | 1,047 | 1.68× | Fused | Win |
| Instruments (prettified) | 2,590 | 2,132 | 1,669 | 1.21× | Fused | Win |
| Marine IK Reverse (minified) | 492 | 502 | 437 | 0.98× | Tie | Win |
| Marine IK Reverse (prettified) | 1,913 | 1,800 | 1,640 | 1.06× | Fused | Win |
| Marine IK (minified) | 514 | 493 | 439 | 1.04× | Fused | Win |
| Marine IK (prettified) | 1,934 | 1,897 | 1,367 | 1.02× | Tie | Win |
| Random (minified) | 1,017 | 853 | 720 | 1.19× | Fused | Win |
| Random (prettified) | 1,354 | 1,307 | 1,034 | 1.04× | Fused | Win |
| Twitter (minified) | 1,958 (n/c) | 1,758 | 1,053 | 1.11× | Fused | Win |
| Twitter (prettified) | 2,074 | 2,129 | 1,361 | 0.97× | Two-stage | Win |
| Apache Builds Small (minified) | 1,429 | 1,076 | 925 | 1.33× | Fused | Win |
| Canada Small (minified) | 615 | 510 | 385 (n/c) | 1.21× | Fused | Win |
| Apache Builds Small (prettified) | 1,589 | 1,527 | 1,174 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,400 | 1,340 | 1,122 | 1.04× | Fused | Win |
| CitmCatalog Small (minified) | 1,119 | 915 | 756 | 1.22× | Fused | Win |
| CitmCatalog Small (prettified) | 1,729 | 1,616 | 1,392 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,630 | 1,325 | 968 | 1.23× | Fused | Win |
| Discord Small (prettified) | 1,771 | 1,546 | 1,128 | 1.15× | Fused | Win |
| Github Events Small (minified) | 1,352 | 1,030 | 1,010 | 1.31× | Fused | Win |
| Google Maps Response Small (minified) | 1,484 | 1,288 | 692 | 1.15× | Fused | Win |
| Github Events Small (prettified) | 1,651 | 1,317 | 1,256 (n/c) | 1.25× | Fused | Win |
| Google Maps Response Small (prettified) | 2,184 | 2,078 | 1,348 | 1.05× | Fused | Win |
| Instruments Small (minified) | 2,174 | 1,464 | 971 | 1.48× | Fused | Win |
| Instruments Small (prettified) | 2,570 | 2,531 | 1,468 | 1.02× | Tie | Win |
| Marine IK Reverse Small (minified) | 503 | 465 | 357 | 1.08× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,708 | 1,808 | 1,265 | 0.94× | Two-stage | Win |
| Marine IK Small (minified) | 619 | 499 | 303 | 1.24× | Fused | Win |
| Marine IK Small (prettified) | 1,807 | 1,955 | 1,238 | 0.92× | Two-stage | Win |
| Random Small (minified) | 1,149 | 1,045 | 607 | 1.10× | Fused | Win |
| Random Small (prettified) | 1,389 | 1,375 | 877 | 1.01× | Tie | Win |
| Twitter Small (minified) | 1,869 | 1,928 | 1,061 | 0.97× | Two-stage | Win |
| Twitter Small (prettified) | 2,294 | 2,136 | 1,351 | 1.07× | Fused | Win |

**macOS / Clang 23.1 (Apple M2 Pro, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 982 | n/a | 267 | n/a | n/a | Win |
| Double (POD) | 858 | n/a | 261 | n/a | n/a | Win |
| Int64 (POD) | 1,065 | n/a | 283 | n/a | n/a | Win |
| String (POD) | 1,002 | n/a | 580 | n/a | n/a | Win |
| Uint64 (POD) | 1,023 | n/a | 253 | n/a | n/a | Win |
| Apache Builds (minified) | 1,244 | 1,176 | 774 | 1.06× | Fused | Win |
| Canada (minified) | 633 | 531 | 409 | 1.19× | Fused | Win |
| Apache Builds (prettified) | 1,267 | 1,170 | 922 | 1.08× | Fused | Win |
| Canada (prettified) | 1,206 | 1,191 | 923 | 1.01× | Tie | Win |
| CitmCatalog (minified) | 1,756 | 1,152 | 691 | 1.52× | Fused | Win |
| CitmCatalog (prettified) | 2,870 | 2,408 | 1,496 | 1.19× | Fused | Win |
| Discord (minified) | 1,916 | 1,323 | 586 | 1.45× | Fused | Win |
| Discord (prettified) | 1,869 | 1,600 | 860 | 1.17× | Fused | Win |
| Github Events (minified) | 1,662 | 1,437 | 761 | 1.16× | Fused | Win |
| Google Maps Response (minified) | 1,586 | 1,361 | 755 | 1.17× | Fused | Win |
| Github Events (prettified) | 1,869 | 1,586 | 866 | 1.18× | Fused | Win |
| Google Maps Response (prettified) | 2,444 | 2,322 | 1,561 | 1.05× | Fused | Win |
| Instruments (minified) | 2,215 | 1,553 | 602 | 1.43× | Fused | Win |
| Instruments (prettified) | 2,519 | 2,484 | 909 | 1.01× | Tie | Win |
| Marine IK Reverse (minified) | 567 | 552 | 344 | 1.03× | Fused | Win |
| Marine IK Reverse (prettified) | 1,563 | 1,687 | 1,190 | 0.93× | Two-stage | Win |
| Marine IK (minified) | 503 | 507 | 322 | 0.99× | Tie | Win |
| Marine IK (prettified) | 1,634 | 1,594 (n/c) | 1,183 | 1.02× | Tie | Win |
| Random (minified) | 1,193 | 954 | 521 | 1.25× | Fused | Win |
| Random (prettified) | 1,423 | 1,229 | 984 | 1.16× | Fused | Win |
| Twitter (minified) | 2,359 | 1,935 | 853 | 1.22× | Fused | Win |
| Twitter (prettified) | 2,550 | 2,289 | 1,121 | 1.11× | Fused | Win |
| Apache Builds Small (minified) | 1,594 | 1,427 | 871 | 1.12× | Fused | Win |
| Canada Small (minified) | 702 | 627 | 454 | 1.12× | Fused | Win |
| Apache Builds Small (prettified) | 1,702 | 1,674 | 1,155 | 1.02× | Fused | Win |
| Canada Small (prettified) | 1,435 | 1,386 | 1,064 | 1.04× | Fused | Win |
| CitmCatalog Small (minified) | 1,257 | 916 | 699 | 1.37× | Fused | Win |
| CitmCatalog Small (prettified) | 1,804 | 1,588 | 1,183 | 1.14× | Fused | Win |
| Discord Small (minified) | 2,164 | 1,591 | 641 | 1.36× | Fused | Win |
| Discord Small (prettified) | 2,062 (n/c) | 1,992 | 738 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,600 | 1,387 | 976 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 1,774 | 1,374 | 822 | 1.29× | Fused | Win |
| Github Events Small (prettified) | 1,721 | 1,624 | 1,300 | 1.06× | Fused | Win |
| Google Maps Response Small (prettified) | 2,500 | 1,804 | 1,453 | 1.39× | Fused | Win |
| Instruments Small (minified) | 2,292 | 1,579 | 530 | 1.45× | Fused | Win |
| Instruments Small (prettified) | 3,044 | 2,673 | 983 | 1.14× | Fused | Win |
| Marine IK Reverse Small (minified) | 669 | 566 | 330 | 1.18× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,826 | 1,936 | 1,212 | 0.94× | Two-stage | Win |
| Marine IK Small (minified) | 682 | 578 | 298 | 1.18× | Fused | Win |
| Marine IK Small (prettified) | 1,861 | 2,022 | 1,213 | 0.92× | Two-stage | Win |
| Random Small (minified) | 1,507 | 1,205 | 612 | 1.25× | Fused | Win |
| Random Small (prettified) | 1,914 | 1,725 | 1,004 | 1.11× | Fused | Win |
| Twitter Small (minified) | 2,393 | 1,931 | 841 | 1.24× | Fused | Win |
| Twitter Small (prettified) | 2,554 | 2,330 | 1,093 | 1.10× | Fused | Win |

#### Reused objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 766 | n/a | 182 | n/a | n/a | Win |
| Double (POD) | 1,106 | n/a | 362 | n/a | n/a | Win |
| Int64 (POD) | 1,481 | n/a | 367 | n/a | n/a | Win |
| String (POD) | 1,210 | n/a | 708 | n/a | n/a | Win |
| Uint64 (POD) | 1,423 | n/a | 340 | n/a | n/a | Win |
| Apache Builds (minified) | 1,472 | 1,241 | 1,097 | 1.19× | Fused | Win |
| Canada (minified) | 835 | 767 | 490 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 1,817 | 1,522 | 1,419 | 1.19× | Fused | Win |
| Canada (prettified) | 1,744 | 1,739 | 1,114 | 1.00× | Tie | Win |
| CitmCatalog (minified) | 1,970 | 1,490 | 741 | 1.32× | Fused | Win |
| CitmCatalog (prettified) | 3,019 | 3,076 | 1,579 | 0.98× | Two-stage | Win |
| Discord (minified) | 2,278 | 1,502 | 1,030 | 1.52× | Fused | Win |
| Discord (prettified) | 2,267 | 2,078 | 1,469 | 1.09× | Fused | Win |
| Github Events (minified) | 1,717 | 1,368 | 982 | 1.25× | Fused | Win |
| Google Maps Response (minified) | 1,511 | 1,263 | 660 | 1.20× | Fused | Win |
| Github Events (prettified) | 1,736 | 1,618 | 1,185 | 1.07× | Fused | Win |
| Google Maps Response (prettified) | 2,594 | 2,375 | 1,362 | 1.09× | Fused | Win |
| Instruments (minified) | 2,870 | 1,701 | 1,040 | 1.69× | Fused | Win |
| Instruments (prettified) | 3,061 | 2,736 | 1,675 | 1.12× | Fused | Win |
| Marine IK Reverse (minified) | 794 | 675 | 213 | 1.18× | Fused | Win |
| Marine IK Reverse (prettified) | 2,232 | 2,430 | 716 | 0.92× | Two-stage | Win |
| Marine IK (minified) | 831 | 699 | 371 | 1.19× | Fused | Win |
| Marine IK (prettified) | 2,357 | 2,466 | 1,415 | 0.96× | Two-stage | Win |
| Random (minified) | 1,412 | 1,036 | 751 | 1.36× | Fused | Win |
| Random (prettified) | 1,812 | 1,513 | 1,127 | 1.20× | Fused | Win |
| Twitter (minified) | 2,286 | 1,599 | 1,273 | 1.43× | Fused | Win |
| Twitter (prettified) | 2,238 | 1,971 | 1,636 | 1.14× | Fused | Win |
| Apache Builds Small (minified) | 1,974 | 1,596 | 1,175 | 1.24× | Fused | Win |
| Canada Small (minified) | 782 | 707 | 392 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 2,078 | 1,890 | 1,510 | 1.10× | Fused | Win |
| Canada Small (prettified) | 1,654 | 1,645 | 944 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 1,156 | 894 | 714 | 1.29× | Fused | Win |
| CitmCatalog Small (prettified) | 1,556 | 1,547 | 1,249 | 1.01× | Fused | Win |
| Discord Small (minified) | 2,125 | 1,390 | 1,091 | 1.53× | Fused | Win |
| Discord Small (prettified) | 1,988 | 1,849 | 1,459 | 1.08× | Fused | Win |
| Github Events Small (minified) | 1,731 | 1,351 | 878 | 1.28× | Fused | Win |
| Google Maps Response Small (minified) | 1,404 | 1,126 | 724 | 1.25× | Fused | Win |
| Github Events Small (prettified) | 1,756 | 1,602 | 1,103 | 1.10× | Fused | Win |
| Google Maps Response Small (prettified) | 2,395 | 2,199 | 1,456 | 1.09× | Fused | Win |
| Instruments Small (minified) | 2,586 | 1,574 | 985 | 1.64× | Fused | Win |
| Instruments Small (prettified) | 2,713 | 2,512 | 1,590 | 1.08× | Fused | Win |
| Marine IK Reverse Small (minified) | 610 | 538 | 171 | 1.13× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,611 | 1,974 | 648 | 0.82× | Two-stage | Win |
| Marine IK Small (minified) | 719 | 601 | 360 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 1,832 | 2,170 | 1,323 | 0.84× | Two-stage | Win |
| Random Small (minified) | 1,370 | 1,028 | 724 | 1.33× | Fused | Win |
| Random Small (prettified) | 1,762 | 1,509 | 1,110 | 1.17× | Fused | Win |
| Twitter Small (minified) | 2,297 | 1,679 | 1,589 | 1.37× | Fused | Win |
| Twitter Small (prettified) | 2,141 | 2,033 | 2,041 | 1.05× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,102 | n/a | 475 | n/a | n/a | Win |
| Double (POD) | 1,288 | n/a | 438 | n/a | n/a | Win |
| Int64 (POD) | 1,865 | n/a | 375 | n/a | n/a | Win |
| String (POD) | 1,931 | n/a | 1,182 | n/a | n/a | Win |
| Uint64 (POD) | 1,783 | n/a | 366 | n/a | n/a | Win |
| Apache Builds (minified) | 2,968 | 2,094 | 1,645 | 1.42× | Fused | Win |
| Canada (minified) | 1,123 | 979 | 938 | 1.15× | Fused | Win |
| Apache Builds (prettified) | 3,272 | 2,500 | 2,120 | 1.31× | Fused | Win |
| Canada (prettified) | 2,165 | 2,139 | 2,109 | 1.01× | Fused | Win |
| CitmCatalog (minified) | 2,945 | 2,037 | 1,246 | 1.45× | Fused | Win |
| CitmCatalog (prettified) | 4,455 | 4,002 | 2,624 | 1.11× | Fused | Win |
| Discord (minified) | 3,580 | 2,362 | 1,093 | 1.52× | Fused | Win |
| Discord (prettified) | 4,135 | 3,204 | 1,594 | 1.29× | Fused | Win |
| Github Events (minified) | 2,452 | 1,914 | 1,119 | 1.28× | Fused | Win |
| Google Maps Response (minified) | 3,032 | 1,917 | 1,133 | 1.58× | Fused | Win |
| Github Events (prettified) | 2,832 | 2,196 | 1,345 | 1.29× | Fused | Win |
| Google Maps Response (prettified) | 3,957 | 3,409 | 2,307 | 1.16× | Fused | Win |
| Instruments (minified) | 2,771 | 2,184 | 738 | 1.27× | Fused | Win |
| Instruments (prettified) | 4,071 | 3,270 | 1,220 | 1.24× | Fused | Win |
| Marine IK Reverse (minified) | 894 | 796 | 645 | 1.12× | Fused | Win |
| Marine IK Reverse (prettified) | 2,509 | 2,812 | 2,327 | 0.89× | Two-stage | Win |
| Marine IK (minified) | 924 | 811 | 646 | 1.14× | Fused | Win |
| Marine IK (prettified) | 2,565 | 2,856 | 2,329 | 0.90× | Two-stage | Win |
| Random (minified) | 1,818 | 1,544 | 1,017 | 1.18× | Fused | Win |
| Random (prettified) | 3,190 | 2,207 | 1,535 | 1.45× | Fused | Win |
| Twitter (minified) | 2,536 | 1,928 | 1,037 | 1.32× | Fused | Win |
| Twitter (prettified) | 3,175 | 2,469 | 1,369 | 1.29× | Fused | Win |
| Apache Builds Small (minified) | 3,621 | 2,393 | 1,654 | 1.51× | Fused | Win |
| Canada Small (minified) | 1,046 | 943 | 865 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 3,466 | 2,819 | 2,070 | 1.23× | Fused | Win |
| Canada Small (prettified) | 2,063 | 2,148 | 2,039 | 0.96× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,164 | 1,586 | 1,091 | 1.36× | Fused | Win |
| CitmCatalog Small (prettified) | 2,783 | 2,644 | 1,894 | 1.05× | Fused | Win |
| Discord Small (minified) | 3,025 | 2,053 | 891 | 1.47× | Fused | Win |
| Discord Small (prettified) | 3,486 | 2,741 | 1,197 | 1.27× | Fused | Win |
| Github Events Small (minified) | 2,926 | 2,131 | 1,546 | 1.37× | Fused | Win |
| Google Maps Response Small (minified) | 2,876 | 1,782 | 1,168 | 1.61× | Fused | Win |
| Github Events Small (prettified) | 3,091 | 2,518 | 1,888 | 1.23× | Fused | Win |
| Google Maps Response Small (prettified) | 3,939 | 3,224 | 2,322 | 1.22× | Fused | Win |
| Instruments Small (minified) | 2,696 | 2,039 | 673 | 1.32× | Fused | Win |
| Instruments Small (prettified) | 3,705 | 3,074 | 1,109 | 1.21× | Fused | Win |
| Marine IK Reverse Small (minified) | 963 | 783 | 551 | 1.23× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,340 | 2,774 | 2,013 | 0.84× | Two-stage | Win |
| Marine IK Small (minified) | 1,056 | 851 | 546 | 1.24× | Fused | Win |
| Marine IK Small (prettified) | 2,552 | 2,986 | 2,005 | 0.85× | Two-stage | Win |
| Random Small (minified) | 1,904 | 1,744 | 980 | 1.09× | Fused | Win |
| Random Small (prettified) | 3,342 | 2,547 | 1,463 | 1.31× | Fused | Win |
| Twitter Small (minified) | 2,908 | 2,304 | 1,058 | 1.26× | Fused | Win |
| Twitter Small (prettified) | 3,553 | 2,929 | 1,363 | 1.21× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,578 | n/a | 472 | n/a | n/a | Win |
| Double (POD) | 1,197 | n/a | 438 | n/a | n/a | Win |
| Int64 (POD) | 2,110 | n/a | 406 | n/a | n/a | Win |
| String (POD) | 1,924 | n/a | 1,166 | n/a | n/a | Win |
| Uint64 (POD) | 2,110 | n/a | 378 | n/a | n/a | Win |
| Apache Builds (minified) | 3,071 | 1,995 | 1,962 | 1.54× | Fused | Win |
| Canada (minified) | 1,113 | 915 | 901 | 1.22× | Fused | Win |
| Apache Builds (prettified) | 3,288 | 2,438 | 2,493 | 1.35× | Fused | Win |
| Canada (prettified) | 2,241 | 2,136 | 1,987 | 1.05× | Fused | Win |
| CitmCatalog (minified) | 3,283 | 2,269 | 1,721 | 1.45× | Fused | Win |
| CitmCatalog (prettified) | 4,716 | 4,369 | 3,517 | 1.08× | Fused | Win |
| Discord (minified) | 3,906 | 2,394 | 1,638 | 1.63× | Fused | Win |
| Discord (prettified) | 4,121 | 3,274 | 2,343 | 1.26× | Fused | Win |
| Github Events (minified) | 3,027 | 1,925 | 1,656 | 1.57× | Fused | Win |
| Google Maps Response (minified) | 3,202 | 1,903 | 1,273 | 1.68× | Fused | Win |
| Github Events (prettified) | 2,836 | 2,459 | 1,992 | 1.15× | Fused | Win |
| Google Maps Response (prettified) | 4,388 | 3,506 | 2,539 | 1.25× | Fused | Win |
| Instruments (minified) | 3,107 | 2,242 | 1,576 | 1.39× | Fused | Win |
| Instruments (prettified) | 4,097 | 3,418 | 2,506 | 1.20× | Fused | Win |
| Marine IK Reverse (minified) | 861 | 728 | 599 | 1.18× | Fused | Win |
| Marine IK Reverse (prettified) | 2,454 | 2,660 | 2,168 | 0.92× | Two-stage | Win |
| Marine IK (minified) | 882 | 729 | 622 | 1.21× | Fused | Win |
| Marine IK (prettified) | 2,502 | 2,658 | 2,231 | 0.94× | Two-stage | Win |
| Random (minified) | 2,504 | 1,503 | 1,292 | 1.67× | Fused | Win |
| Random (prettified) | 3,144 | 2,205 | 1,930 | 1.43× | Fused | Win |
| Twitter (minified) | 2,596 | 1,986 | 1,348 | 1.31× | Fused | Win |
| Twitter (prettified) | 3,260 | 2,415 | 1,777 | 1.35× | Fused | Win |
| Apache Builds Small (minified) | 3,645 | 2,337 | 1,998 | 1.56× | Fused | Win |
| Canada Small (minified) | 1,098 | 957 | 761 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 3,549 | 2,730 | 2,491 | 1.30× | Fused | Win |
| Canada Small (prettified) | 2,225 | 2,243 | 1,770 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,346 | 1,697 | 1,416 | 1.38× | Fused | Win |
| CitmCatalog Small (prettified) | 3,005 | 2,748 | 2,433 | 1.09× | Fused | Win |
| Discord Small (minified) | 3,249 | 2,081 | 1,555 | 1.56× | Fused | Win |
| Discord Small (prettified) | 3,347 | 2,749 | 2,127 | 1.22× | Fused | Win |
| Github Events Small (minified) | 3,030 | 2,080 | 1,815 | 1.46× | Fused | Win |
| Google Maps Response Small (minified) | 2,961 | 1,820 | 1,294 | 1.63× | Fused | Win |
| Github Events Small (prettified) | 3,335 | 2,565 | 2,278 | 1.30× | Fused | Win |
| Google Maps Response Small (prettified) | 4,233 | 3,281 | 2,602 | 1.29× | Fused | Win |
| Instruments Small (minified) | 3,116 | 2,101 | 1,475 | 1.48× | Fused | Win |
| Instruments Small (prettified) | 3,955 | 3,243 | 2,401 | 1.22× | Fused | Win |
| Marine IK Reverse Small (minified) | 943 | 784 | 555 | 1.20× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,443 | 2,764 | 2,029 | 0.88× | Two-stage | Win |
| Marine IK Small (minified) | 1,011 | 812 | 570 | 1.24× | Fused | Win |
| Marine IK Small (prettified) | 2,583 | 2,931 | 2,089 | 0.88× | Two-stage | Win |
| Random Small (minified) | 2,844 | 1,788 | 1,299 | 1.59× | Fused | Win |
| Random Small (prettified) | 3,379 | 2,570 | 1,935 | 1.31× | Fused | Win |
| Twitter Small (minified) | 3,078 | 2,318 | 1,458 | 1.33× | Fused | Win |
| Twitter Small (prettified) | 3,391 | 2,822 | 1,857 | 1.20× | Fused | Win |

**macOS / GCC 16.2 (Apple M2 Pro, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,942 | n/a | 422 | n/a | n/a | Win |
| Double (POD) | 923 | n/a | 299 | n/a | n/a | Win |
| Int64 (POD) | 1,318 | n/a | 269 | n/a | n/a | Win |
| String (POD) | 1,727 | n/a | 669 | n/a | n/a | Win |
| Uint64 (POD) | 1,587 | n/a | 287 | n/a | n/a | Win |
| Apache Builds (minified) | 1,920 | 1,568 | 1,014 | 1.22× | Fused | Win |
| Canada (minified) | 718 (n/c) | 567 | 551 | 1.27× | Fused | Win |
| Apache Builds (prettified) | 1,766 | 1,712 | 1,279 | 1.03× | Fused | Win |
| Canada (prettified) | 1,191 | 1,181 | 1,273 | 1.01× | Tie | Loss |
| CitmCatalog (minified) | 2,388 | 1,513 | 1,164 | 1.58× | Fused | Win |
| CitmCatalog (prettified) | 3,193 | 2,539 | 2,051 | 1.26× | Fused | Win |
| Discord (minified) | 2,308 | 1,457 | 964 | 1.58× | Fused | Win |
| Discord (prettified) | 2,532 | 2,004 | 1,549 | 1.26× | Fused | Win |
| Github Events (minified) | 2,039 | 1,870 | 1,422 | 1.09× | Fused | Win |
| Google Maps Response (minified) | 1,880 | 1,462 | 761 | 1.29× | Fused | Win |
| Github Events (prettified) | 2,209 | 2,020 | 1,632 | 1.09× | Fused | Win |
| Google Maps Response (prettified) | 2,384 | 2,474 | 1,259 | 0.96× | Two-stage | Win |
| Instruments (minified) | 2,463 | 1,617 | 1,094 | 1.52× | Fused | Win |
| Instruments (prettified) | 2,698 (n/c) | 2,311 | 1,689 | 1.17× | Fused | Win |
| Marine IK Reverse (minified) | 685 | 598 | 515 | 1.15× | Fused | Win |
| Marine IK Reverse (prettified) | 2,106 | 2,052 | 1,777 | 1.03× | Tie | Win |
| Marine IK (minified) | 630 | 542 | 501 | 1.16× | Fused | Win |
| Marine IK (prettified) | 2,166 | 2,030 | 1,697 | 1.07× | Fused | Win |
| Random (minified) | 1,533 | 1,345 | 851 | 1.14× | Fused | Win |
| Random (prettified) | 1,502 | 1,931 | 1,302 | 0.78× | Two-stage | Win |
| Twitter (minified) | 2,540 | 2,294 | 1,058 | 1.11× | Fused | Win |
| Twitter (prettified) | 3,089 | 2,610 | 1,375 | 1.18× | Fused | Win |
| Apache Builds Small (minified) | 1,845 | 1,486 | 1,215 | 1.24× | Fused | Win |
| Canada Small (minified) | 676 | 669 | 439 | 1.01× | Tie | Win |
| Apache Builds Small (prettified) | 1,725 | 2,007 | 1,604 | 0.86× | Two-stage | Win |
| Canada Small (prettified) | 1,613 | 1,275 | 1,160 | 1.26× | Fused | Win |
| CitmCatalog Small (minified) | 1,479 | 1,179 | 983 | 1.25× | Fused | Win |
| CitmCatalog Small (prettified) | 2,253 | 2,049 | 1,645 | 1.10× | Fused | Win |
| Discord Small (minified) | 2,209 | 1,732 | 1,137 | 1.28× | Fused | Win |
| Discord Small (prettified) | 2,434 | 2,094 | 1,485 | 1.16× | Fused | Win |
| Github Events Small (minified) | 1,731 | 1,439 | 1,294 | 1.20× | Fused | Win |
| Google Maps Response Small (minified) | 1,717 | 1,386 | 716 | 1.24× | Fused | Win |
| Github Events Small (prettified) | 2,061 | 1,997 | 1,666 | 1.03× | Fused | Win |
| Google Maps Response Small (prettified) | 2,197 | 2,395 | 1,539 | 0.92× | Two-stage | Win |
| Instruments Small (minified) | 2,400 | 1,836 | 968 | 1.31× | Fused | Win |
| Instruments Small (prettified) | 2,844 | 2,464 | 1,840 | 1.15× | Fused | Win |
| Marine IK Reverse Small (minified) | 726 | 579 | 428 | 1.25× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,018 | 2,143 | 1,392 | 0.94× | Two-stage | Win |
| Marine IK Small (minified) | 807 | 613 | 411 | 1.32× | Fused | Win |
| Marine IK Small (prettified) | 2,087 | 2,221 | 1,446 | 0.94× | Two-stage | Win |
| Random Small (minified) | 1,660 | 1,393 | 762 | 1.19× | Fused | Win |
| Random Small (prettified) | 1,568 | 1,707 | 1,064 | 0.92× | Two-stage | Win |
| Twitter Small (minified) | 2,725 | 2,313 | 1,129 | 1.18× | Fused | Win |
| Twitter Small (prettified) | 2,665 | 2,513 | 1,411 | 1.06× | Fused | Win |

**macOS / Clang 23.1 (Apple M2 Pro, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,138 | n/a | 271 | n/a | n/a | Win |
| Double (POD) | 1,055 | n/a | 297 | n/a | n/a | Win |
| Int64 (POD) | 1,370 | n/a | 314 | n/a | n/a | Win |
| String (POD) | 1,509 | n/a | 774 | n/a | n/a | Win |
| Uint64 (POD) | 1,416 | n/a | 267 | n/a | n/a | Win |
| Apache Builds (minified) | 1,717 | 1,501 | 982 | 1.14× | Fused | Win |
| Canada (minified) | 738 | 647 | 506 | 1.14× | Fused | Win |
| Apache Builds (prettified) | 1,612 | 1,586 | 1,066 | 1.02× | Fused | Win |
| Canada (prettified) | 1,460 | 1,315 | 1,107 | 1.11× | Fused | Win |
| CitmCatalog (minified) | 2,110 | 1,298 | 770 | 1.62× | Fused | Win |
| CitmCatalog (prettified) | 3,127 | 2,700 | 1,573 | 1.16× | Fused | Win |
| Discord (minified) | 2,718 | 1,547 | 692 | 1.76× | Fused | Win |
| Discord (prettified) | 2,368 | 1,956 | 1,002 | 1.21× | Fused | Win |
| Github Events (minified) | 2,268 | 1,909 | 944 | 1.19× | Fused | Win |
| Google Maps Response (minified) | 2,014 | 1,373 | 829 | 1.47× | Fused | Win |
| Github Events (prettified) | 2,139 | 2,049 | 1,120 | 1.04× | Fused | Win |
| Google Maps Response (prettified) | 2,628 | 2,396 | 1,729 | 1.10× | Fused | Win |
| Instruments (minified) | 2,803 | 1,683 | 639 | 1.67× | Fused | Win |
| Instruments (prettified) | 2,715 | 2,522 | 981 | 1.08× | Fused | Win |
| Marine IK Reverse (minified) | 651 | 606 | 388 | 1.07× | Fused | Win |
| Marine IK Reverse (prettified) | 1,787 | 1,901 | 1,299 | 0.94× | Two-stage | Win |
| Marine IK (minified) | 594 | 548 | 358 | 1.08× | Fused | Win |
| Marine IK (prettified) | 1,843 | 1,780 (n/c) | 1,220 | 1.04× | Tie | Win |
| Random (minified) | 1,531 | 1,232 | 667 | 1.24× | Fused | Win |
| Random (prettified) | 1,968 | 1,717 | 1,128 | 1.15× | Fused | Win |
| Twitter (minified) | 2,992 | 2,361 | 763 | 1.27× | Fused | Win |
| Twitter (prettified) | 3,124 | 2,763 | 1,207 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 2,099 | 1,791 | 1,244 | 1.17× | Fused | Win |
| Canada Small (minified) | 852 | 745 | 511 | 1.14× | Fused | Win |
| Apache Builds Small (prettified) | 2,120 | 2,087 | 1,508 | 1.02× | Fused | Win |
| Canada Small (prettified) | 1,743 | 1,603 | 1,192 | 1.09× | Fused | Win |
| CitmCatalog Small (minified) | 1,779 | 1,314 | 887 | 1.35× | Fused | Win |
| CitmCatalog Small (prettified) | 2,502 | 2,237 | 1,497 | 1.12× | Fused | Win |
| Discord Small (minified) | 2,665 | 1,990 | 728 | 1.34× | Fused | Win |
| Discord Small (prettified) | 2,651 | 2,481 | 821 | 1.07× | Fused | Win |
| Github Events Small (minified) | 2,146 | 1,813 | 1,194 | 1.18× | Fused | Win |
| Google Maps Response Small (minified) | 2,040 | 1,476 | 902 | 1.38× | Fused | Win |
| Github Events Small (prettified) | 2,293 | 2,131 | 1,597 | 1.08× | Fused | Win |
| Google Maps Response Small (prettified) | 2,136 | 2,549 | 1,706 | 0.84× | Two-stage | Win |
| Instruments Small (minified) | 2,894 | 1,601 | 669 | 1.81× | Fused | Win |
| Instruments Small (prettified) | 3,348 | 2,893 | 1,105 | 1.16× | Fused | Win |
| Marine IK Reverse Small (minified) | 870 | 700 | 375 | 1.24× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,086 | 2,340 | 1,366 | 0.89× | Two-stage | Win |
| Marine IK Small (minified) | 949 | 727 | 338 | 1.31× | Fused | Win |
| Marine IK Small (prettified) | 2,444 | 2,480 | 1,362 | 0.99× | Two-stage | Win |
| Random Small (minified) | 1,942 | 1,462 | 672 | 1.33× | Fused | Win |
| Random Small (prettified) | 2,333 | 1,979 | 1,182 | 1.18× | Fused | Win |
| Twitter Small (minified) | 2,954 | 2,266 | 894 | 1.30× | Fused | Win |
| Twitter Small (prettified) | 3,040 | 2,741 | 1,030 | 1.11× | Fused | Win |

### 2.4 What the results show

Which Jsonifier path is faster depends mostly on the document on x86, and more on the machine on the M2 Pro. On the three x86 builds the fused path wins all 66 minified documents, full-size and Small, and 48 of the 66 prettified ones; the tape's 18 wins are the four prettified Marine IK documents (Marine IK and Marine IK Reverse, full-size and Small) on each build, plus Canada Small on all three and CitmCatalog, CitmCatalog Small and Github Events Small under MSVC. On the M2 Pro the fused path wins 41 of the 44 minified documents, with 2 ties and 1 to the tape (Twitter Small on macOS/GCC), and 31 of the 44 prettified ones, with 7 ties and 6 to the tape. §2.8 repeats the comparison on AVX-512.

**POD-type tests: outside the comparison.** The sweep does not register the two-stage path on the five POD-type tests, so they have no fused-against-tape verdict. Against simdjson On Demand the fused path wins all 25 in both runs. These documents are the case §2 argues from: nothing to skip, every value materialized, so the tape would be pure overhead.

**Minified documents: the fused path's.** Freshly allocated, the fused path wins 107 of the 110 minified documents and ties 2, Marine IK Reverse on macOS/GCC and Marine IK on macOS/Clang; the tape takes Twitter Small on macOS/GCC (0.97×, 1,869 against 1,928 MiB/s). The fused path's margins run from 3% (Marine IK Reverse on macOS/Clang, 567 against 552 MiB/s) to 1.68× (Instruments on macOS/GCC, 2,334 against 1,389 MiB/s) on the full-size documents and from 8% (Marine IK Reverse Small on macOS/GCC, 503 against 465) to 1.58× (Instruments Small under MSVC, 2,223 against 1,405) on the Small ones. With objects reused it wins 109 and ties 1, Canada Small on macOS/GCC. This is the workload the fused key literals of §3 were built for: machine-generated JSON in declared order.

**Prettified documents on x86: the fused path wins 48 of 66, the tape keeps the Marine IK family.** The fused path wins all nine full-size documents outside the Marine IK family on both Linux builds and eight under MSVC, where the tape also takes prettified CitmCatalog; on the Small copies it wins eight of those nine on both Linux builds (the tape takes Canada Small) and six under MSVC (the tape takes Canada Small, CitmCatalog Small and Github Events Small). Its margins reach 1.33× (Random on Linux/Clang, 2,186 against 1,646 MiB/s) on the full-size documents and 1.27× (Random Small on Linux/Clang, 2,684 against 2,113) on the Small ones. The tape's 18 wins are narrow: from 1% (CitmCatalog under MSVC, 2,698 against 2,660 MiB/s) to 11% (Marine IK Reverse on Linux/Clang, 2,585 against 2,334 MiB/s) on the full-size documents and from under 1% (CitmCatalog Small under MSVC, 1,212 against 1,204) to 20% (Marine IK Reverse Small under MSVC, 1,645 against 1,374) on the Small ones. Marine IK is almost entirely floating-point arrays, so its lines are short and numerous, which is where the fused path's per-line work (the newline test, the depth multiplication, the span check and the branch on its result) weighs most against stage 1's layout-independent vector classification. We have not isolated this, and state it as a hypothesis. With objects reused the fused path wins 50, ties 1 and the tape takes 15: Canada Small, CitmCatalog Small and Github Events Small under MSVC move to the fused path, prettified Canada under MSVC becomes a tie, and the tape's widest margin is 1.23× (Marine IK Reverse Small under MSVC).

**Prettified documents on the M2 Pro: mostly the fused path's, with more ties and tape wins than on x86.** Of the 44 prettified documents, the fused path wins 31, the tape wins 6 and 7 are ties. The tape takes Twitter (0.97×), Marine IK Small (0.92×) and Marine IK Reverse Small (0.94×) on macOS/GCC, and Marine IK Reverse (0.93×), Marine IK Small (0.92×) and Marine IK Reverse Small (0.94×) on macOS/Clang; the ties are Apache Builds, Marine IK, Instruments Small and Random Small on macOS/GCC and Canada, Instruments and Marine IK on macOS/Clang. The fused path's margins reach 1.23× (CitmCatalog on macOS/GCC) and 1.19× (CitmCatalog on macOS/Clang) on the full-size documents. Reused, the fused path wins 30, the tape 11 and 3 are ties: on macOS/GCC the tape takes Google Maps Response (0.96×), Random (0.78×) and five Small documents, Apache Builds Small (0.86×), Google Maps Response Small, Marine IK Small, Marine IK Reverse Small and Random Small; on macOS/Clang it takes Marine IK Reverse and the Small copies of Google Maps Response (0.84×), Marine IK and Marine IK Reverse. Reusing objects moves the M2 Pro toward the tape, the opposite of x86.

**One tie against simdjson for the fused path alone freshly allocated, one loss reused.** Against simdjson On Demand the fused path alone wins 244 of the 245 tests freshly allocated and ties 1: prettified Canada Small on Linux/Clang, a tie for the fused path (1,781 against simdjson's 1,782 MiB/s) and a win for the tape (1,830), so taking the faster Jsonifier path changes exactly that one verdict. Reused, the fused path and the faster path both win 244 and lose prettified Canada on macOS/GCC, where simdjson runs 1,273 MiB/s against the fused path's 1,191 and the tape's 1,181 (0.94×).

**MSVC slows all three by about the same median.** All libraries run slower under MSVC than under Linux/Clang on the same i9-14900KF. Across the 10 full-size minified documents in declared key order, the fused path reaches a median 72% of its Linux/Clang throughput, the two-stage path 70% and simdjson 68%. The spread between documents is narrowest for the two-stage path (from 58% on Apache Builds to 87% on Marine IK), wider for the fused path (from 51% on Apache Builds to 91% on Instruments) and widest for simdjson, which keeps 55% of its Linux/Clang throughput on Canada and more than all of it (131%) on Instruments. We have not profiled why.

**Against simdjson, Jsonifier wins all 245 tests freshly allocated with whichever path is faster and 244 reused, and 244 in both runs with the fused path alone.**

**Reverse key order.** Requesting every key in reverse order is meant to force simdjson's On Demand API into the rescanning behavior described in §3, and under MSVC it still shows: simdjson parses minified Marine IK Reverse at 204 MiB/s, against 361 MiB/s for the same document in declared order, so the faster Jsonifier path is 3.42× faster than simdjson freshly allocated (3.72× reused). The prettified form shows the same gap, at 707 MiB/s against 1,314, and the faster Jsonifier path is 3.11× faster (3.40× reused). The Small copies show it too, at 163 MiB/s minified and 617 MiB/s prettified under MSVC. On the other builds simdjson parses the full-size reversed document no more than 3% slower than the declared one, and sometimes faster (by up to 20%, prettified on macOS/GCC), and the faster Jsonifier path is 1.15× to 1.65× faster than simdjson on it, freshly allocated, and 1.19× to 1.68× reused. Why the rescan cost shows up mostly under MSVC has not been profiled; §2.8 shows it again, wider, on the AVX-512 MSVC build.

The routing implication supports §2's rule of thumb: on every build, minified input belongs to the fused path, and so does prettified input on x86 except the float- and number-heavy Marine IK family, Canada Small and, under MSVC, CitmCatalog, where the tape is ahead by at most 20%. The M2 Pro is less settled: freshly allocated the tape takes six prettified documents and ties seven, and reused it takes eleven. Routing each test to its faster path would change one verdict against simdjson, prettified Canada Small on Linux/Clang freshly allocated, from a tie to a win. The router does not take the document's shape into account.

### 2.5 Stage 1 + reflection: two-stage Jsonifier against simdjson's reflection reader

simdjson 5 adds a C++26 static-reflection reader (`document.get<T>()`): stage 1 builds the structural index, then the reflected type drives materialization. That is the same shape as Jsonifier's two-stage path, a tape plus a compile-time schema, so ranking those two head to head compares the two stage-1 + reflection designs directly. The reader needs P2996 reflection, so it only runs on GCC, and the harness registers it for corpus documents and their Small copies, not the POD-type tests. Non-converged results are kept and marked n/c.

#### Freshly allocated objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,379 | 1,400 | 0.99× | **Loss** |
| Canada (minified) | 786 | 834 | 0.94× | **Loss** |
| Apache Builds (prettified) | 1,721 | 1,797 | 0.96× | **Loss** |
| Canada (prettified) | 1,850 | 1,872 | 0.99× | **Loss** |
| CitmCatalog (minified) | 1,902 | 1,480 | 1.29× | Win |
| CitmCatalog (prettified) | 3,703 | 3,035 | 1.22× | Win |
| Discord (minified) | 1,848 | 1,598 | 1.16× | Win |
| Discord (prettified) | 2,544 | 2,275 | 1.12× | Win |
| Github Events (minified) | 1,461 | 1,757 | 0.83× | **Loss** |
| Google Maps Response (minified) | 1,727 | 1,575 | 1.10× | Win |
| Github Events (prettified) | 1,938 | 2,147 | 0.90× | **Loss** |
| Google Maps Response (prettified) | 3,194 | 3,084 | 1.04× | Win |
| Instruments (minified) | 1,997 | 1,743 | 1.15× | Win |
| Instruments (prettified) | 3,097 | 2,781 | 1.11× | Win |
| Marine IK Reverse (minified) | 670 | 673 | 0.99× | **Loss** |
| Marine IK Reverse (prettified) | 2,468 | 2,393 | 1.03× | Win |
| Marine IK (minified) | 666 | 660 | 1.01× | Win |
| Marine IK (prettified) | 2,437 | 2,372 | 1.03× | Win |
| Random (minified) | 1,128 | 1,196 | 0.94× | **Loss** |
| Random (prettified) | 1,681 | 1,776 | 0.95× | **Loss** |
| Twitter (minified) | 1,553 | 1,579 | 0.98× | **Loss** |
| Twitter (prettified) | 1,978 | 2,081 | 0.95× | **Loss** |
| Apache Builds Small (minified) | 2,030 | 1,783 | 1.14× | Win |
| Canada Small (minified) | 801 | 747 | 1.07× | Win |
| Apache Builds Small (prettified) | 2,394 | 2,250 | 1.06× | Win |
| Canada Small (prettified) | 1,920 | 1,796 | 1.07× | Win |
| CitmCatalog Small (minified) | 1,441 | 1,247 | 1.16× | Win |
| CitmCatalog Small (prettified) | 2,375 | 2,134 | 1.11× | Win |
| Discord Small (minified) | 1,689 | 1,579 | 1.07× | Win |
| Discord Small (prettified) | 2,190 | 2,074 | 1.06× | Win |
| Github Events Small (minified) | 1,767 | 1,821 | 0.97× | **Loss** |
| Google Maps Response Small (minified) | 1,643 | 1,525 | 1.08× | Win |
| Github Events Small (prettified) | 2,113 | 2,226 | 0.95× | **Loss** |
| Google Maps Response Small (prettified) | 2,983 | 3,018 | 0.99× | **Loss** |
| Instruments Small (minified) | 1,972 | 1,699 | 1.16× | Win |
| Instruments Small (prettified) | 3,089 | 2,740 | 1.13× | Win |
| Marine IK Reverse Small (minified) | 677 | 672 | 1.01× | Win |
| Marine IK Reverse Small (prettified) | 2,456 | 2,392 | 1.03× | Win |
| Marine IK Small (minified) | 694 | 666 | 1.04× | Win |
| Marine IK Small (prettified) | 2,529 | 2,386 | 1.06× | Win |
| Random Small (minified) | 1,470 | 1,259 | 1.17× | Win |
| Random Small (prettified) | 2,135 | 1,964 | 1.09× | Win |
| Twitter Small (minified) | 2,111 | 1,984 | 1.06× | Win |
| Twitter Small (prettified) | 2,541 | 2,542 | 1.00× | Tie |

**macOS / GCC 16.2 (Apple M2 Pro, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 945 | 834 | 1.13× | Win |
| Canada (minified) | 474 | 538 | 0.88× | **Loss** |
| Apache Builds (prettified) | 1,171 | 1,043 | 1.12× | Win |
| Canada (prettified) | 1,026 | 1,135 (n/c) | 0.90× | **Loss** |
| CitmCatalog (minified) | 1,308 | 1,022 | 1.28× | Win |
| CitmCatalog (prettified) | 2,251 | 1,809 | 1.24× | Win |
| Discord (minified) | 1,148 | 1,061 | 1.08× | Win |
| Discord (prettified) | 1,764 | 1,465 | 1.20× | Win |
| Github Events (minified) | 1,231 | 1,203 | 1.02× | Win |
| Google Maps Response (minified) | 1,293 | 1,102 | 1.17× | Win |
| Github Events (prettified) | 1,567 | 1,354 | 1.16× | Win |
| Google Maps Response (prettified) | 2,114 | 1,696 | 1.25× | Win |
| Instruments (minified) | 1,389 | 1,146 | 1.21× | Win |
| Instruments (prettified) | 2,132 | 1,767 | 1.21× | Win |
| Marine IK Reverse (minified) | 502 | 507 | 0.99× | Tie |
| Marine IK Reverse (prettified) | 1,800 | 1,872 | 0.96× | **Loss** |
| Marine IK (minified) | 493 | 559 | 0.88× | **Loss** |
| Marine IK (prettified) | 1,897 | 1,907 | 0.99× | Tie |
| Random (minified) | 853 | 666 | 1.28× | Win |
| Random (prettified) | 1,307 | 1,224 | 1.07× | Win |
| Twitter (minified) | 1,758 | 1,363 | 1.29× | Win |
| Twitter (prettified) | 2,129 | 1,704 | 1.25× | Win |
| Apache Builds Small (minified) | 1,076 | 990 | 1.09× | Win |
| Canada Small (minified) | 510 | 455 | 1.12× | Win |
| Apache Builds Small (prettified) | 1,527 | 1,342 | 1.14× | Win |
| Canada Small (prettified) | 1,340 | 1,269 | 1.06× | Win |
| CitmCatalog Small (minified) | 915 | 668 | 1.37× | Win |
| CitmCatalog Small (prettified) | 1,616 | 1,316 | 1.23× | Win |
| Discord Small (minified) | 1,325 | 1,035 | 1.28× | Win |
| Discord Small (prettified) | 1,546 | 1,197 | 1.29× | Win |
| Github Events Small (minified) | 1,030 | 1,031 | 1.00× | Tie |
| Google Maps Response Small (minified) | 1,288 | 1,055 | 1.22× | Win |
| Github Events Small (prettified) | 1,317 | 1,211 | 1.09× | Win |
| Google Maps Response Small (prettified) | 2,078 | 1,820 | 1.14× | Win |
| Instruments Small (minified) | 1,464 | 1,178 | 1.24× | Win |
| Instruments Small (prettified) | 2,531 | 1,890 | 1.34× | Win |
| Marine IK Reverse Small (minified) | 465 | 534 | 0.87× | **Loss** |
| Marine IK Reverse Small (prettified) | 1,808 | 1,711 | 1.06× | Win |
| Marine IK Small (minified) | 499 | 503 | 0.99× | Tie |
| Marine IK Small (prettified) | 1,955 | 1,816 | 1.08× | Win |
| Random Small (minified) | 1,045 | 798 | 1.31× | Win |
| Random Small (prettified) | 1,375 | 1,233 | 1.12× | Win |
| Twitter Small (minified) | 1,928 | 1,300 | 1.48× | Win |
| Twitter Small (prettified) | 2,136 | 1,657 | 1.29× | Win |

#### Reused objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,995 | 1,797 | 1.11× | Win |
| Canada (minified) | 915 | 987 | 0.93× | **Loss** |
| Apache Builds (prettified) | 2,438 | 2,277 | 1.07× | Win |
| Canada (prettified) | 2,136 | 2,204 | 0.97× | **Loss** |
| CitmCatalog (minified) | 2,269 | 1,726 | 1.31× | Win |
| CitmCatalog (prettified) | 4,369 | 3,548 | 1.23× | Win |
| Discord (minified) | 2,394 | 1,821 | 1.31× | Win |
| Discord (prettified) | 3,274 | 2,599 | 1.26× | Win |
| Github Events (minified) | 1,925 | 1,920 | 1.00× | Tie |
| Google Maps Response (minified) | 1,903 | 1,658 | 1.15× | Win |
| Github Events (prettified) | 2,459 | 2,293 | 1.07× | Win |
| Google Maps Response (prettified) | 3,506 | 3,275 | 1.07× | Win |
| Instruments (minified) | 2,242 | 1,791 | 1.25× | Win |
| Instruments (prettified) | 3,418 | 2,810 | 1.22× | Win |
| Marine IK Reverse (minified) | 728 | 753 | 0.97× | **Loss** |
| Marine IK Reverse (prettified) | 2,660 | 2,647 | 1.00× | Win |
| Marine IK (minified) | 729 | 742 | 0.98× | **Loss** |
| Marine IK (prettified) | 2,658 | 2,630 | 1.01× | Win |
| Random (minified) | 1,503 | 1,556 | 0.97× | **Loss** |
| Random (prettified) | 2,205 | 2,305 | 0.96× | **Loss** |
| Twitter (minified) | 1,986 | 1,847 | 1.08× | Win |
| Twitter (prettified) | 2,415 | 2,391 | 1.01× | Win |
| Apache Builds Small (minified) | 2,337 | 1,951 | 1.20× | Win |
| Canada Small (minified) | 957 | 867 | 1.10× | Win |
| Apache Builds Small (prettified) | 2,730 | 2,424 | 1.13× | Win |
| Canada Small (prettified) | 2,243 | 2,036 | 1.10× | Win |
| CitmCatalog Small (minified) | 1,697 | 1,370 | 1.24× | Win |
| CitmCatalog Small (prettified) | 2,748 | 2,370 | 1.16× | Win |
| Discord Small (minified) | 2,081 | 1,827 | 1.14× | Win |
| Discord Small (prettified) | 2,749 | 2,422 | 1.14× | Win |
| Github Events Small (minified) | 2,080 | 2,012 | 1.03× | Win |
| Google Maps Response Small (minified) | 1,820 | 1,685 | 1.08× | Win |
| Github Events Small (prettified) | 2,565 | 2,554 | 1.00× | Win |
| Google Maps Response Small (prettified) | 3,281 | 3,322 | 0.99× | **Loss** |
| Instruments Small (minified) | 2,101 | 1,757 | 1.20× | Win |
| Instruments Small (prettified) | 3,243 | 2,802 | 1.16× | Win |
| Marine IK Reverse Small (minified) | 784 | 744 | 1.05× | Win |
| Marine IK Reverse Small (prettified) | 2,764 | 2,673 | 1.03× | Win |
| Marine IK Small (minified) | 812 | 746 | 1.09× | Win |
| Marine IK Small (prettified) | 2,931 | 2,674 | 1.10× | Win |
| Random Small (minified) | 1,788 | 1,474 | 1.21× | Win |
| Random Small (prettified) | 2,570 | 2,215 | 1.16× | Win |
| Twitter Small (minified) | 2,318 | 2,183 | 1.06× | Win |
| Twitter Small (prettified) | 2,822 | 2,762 | 1.02× | Win |

**macOS / GCC 16.2 (Apple M2 Pro, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,568 | 1,037 | 1.51× | Win |
| Canada (minified) | 567 | 668 | 0.85× | **Loss** |
| Apache Builds (prettified) | 1,712 | 1,340 | 1.28× | Win |
| Canada (prettified) | 1,181 | 1,525 | 0.77× | **Loss** |
| CitmCatalog (minified) | 1,513 | 1,147 | 1.32× | Win |
| CitmCatalog (prettified) | 2,539 | 2,248 | 1.13× | Win |
| Discord (minified) | 1,457 | 1,190 | 1.22× | Win |
| Discord (prettified) | 2,004 | 1,621 | 1.24× | Win |
| Github Events (minified) | 1,870 | 1,261 | 1.48× | Win |
| Google Maps Response (minified) | 1,462 | 1,246 | 1.17× | Win |
| Github Events (prettified) | 2,020 | 1,559 | 1.30× | Win |
| Google Maps Response (prettified) | 2,474 | 1,855 | 1.33× | Win |
| Instruments (minified) | 1,617 | 1,135 | 1.43× | Win |
| Instruments (prettified) | 2,311 | 1,760 | 1.31× | Win |
| Marine IK Reverse (minified) | 598 | 618 | 0.97× | **Loss** |
| Marine IK Reverse (prettified) | 2,052 | 1,845 | 1.11× | Win |
| Marine IK (minified) | 542 | 639 | 0.85× | **Loss** |
| Marine IK (prettified) | 2,030 | 1,950 | 1.04× | Tie |
| Random (minified) | 1,345 | 948 | 1.42× | Win |
| Random (prettified) | 1,931 | 1,412 | 1.37× | Win |
| Twitter (minified) | 2,294 | 1,512 | 1.52× | Win |
| Twitter (prettified) | 2,610 | 1,636 | 1.60× | Win |
| Apache Builds Small (minified) | 1,486 | 1,233 | 1.21× | Win |
| Canada Small (minified) | 669 | 633 | 1.06× | Win |
| Apache Builds Small (prettified) | 2,007 | 1,574 | 1.27× | Win |
| Canada Small (prettified) | 1,275 | 1,533 | 0.83× | **Loss** |
| CitmCatalog Small (minified) | 1,179 | 968 | 1.22× | Win |
| CitmCatalog Small (prettified) | 2,049 | 1,756 | 1.17× | Win |
| Discord Small (minified) | 1,732 | 1,207 | 1.43× | Win |
| Discord Small (prettified) | 2,094 | 1,463 | 1.43× | Win |
| Github Events Small (minified) | 1,439 | 1,320 | 1.09× | Win |
| Google Maps Response Small (minified) | 1,386 | 1,100 | 1.26× | Win |
| Github Events Small (prettified) | 1,997 | 1,455 | 1.37× | Win |
| Google Maps Response Small (prettified) | 2,395 | 2,036 | 1.18× | Win |
| Instruments Small (minified) | 1,836 | 1,304 | 1.41× | Win |
| Instruments Small (prettified) | 2,464 | 1,636 | 1.51× | Win |
| Marine IK Reverse Small (minified) | 579 | 640 | 0.91× | **Loss** |
| Marine IK Reverse Small (prettified) | 2,143 | 1,865 | 1.15× | Win |
| Marine IK Small (minified) | 613 | 596 | 1.03× | Win |
| Marine IK Small (prettified) | 2,221 | 1,887 | 1.18× | Win |
| Random Small (minified) | 1,393 | 995 | 1.40× | Win |
| Random Small (prettified) | 1,707 | 1,248 | 1.37× | Win |
| Twitter Small (minified) | 2,313 | 1,410 | 1.64× | Win |
| Twitter Small (prettified) | 2,513 | 1,799 | 1.40× | Win |

In the freshly allocated run, two-stage Jsonifier wins 64 of these 88 tests, ties 5 and loses 19, by up to 17% (minified Github Events on Linux/GCC, 1,461 against 1,757 MiB/s). Fourteen of the losses are on Linux/GCC: both forms of Apache Builds, Canada, Github Events, Random and Twitter, minified Marine IK Reverse, both forms of Github Events Small and prettified Google Maps Response Small. The other five are on macOS/GCC: both forms of Canada, minified Marine IK, prettified Marine IK Reverse and minified Marine IK Reverse Small (0.87× to 0.96×). The ties are prettified Twitter Small on Linux/GCC and prettified Marine IK, minified Marine IK Reverse, minified Github Events Small and minified Marine IK Small on macOS/GCC. With the fused path instead, Jsonifier beats the reflection reader on 77, ties 5 and loses 6. With objects reused, two-stage Jsonifier wins 73, ties 2 and loses 13, seven on Linux/GCC and six on macOS/GCC, by up to 23% (prettified Canada on macOS/GCC, 1,181 against 1,525 MiB/s); the ties are minified Github Events on Linux/GCC and prettified Marine IK on macOS/GCC. The fused path beats the reflection reader on 82 and loses 6. We have not profiled these losses. Verdicts are Welch's t-tests, not ratio thresholds, so a row near 1.00× can go either way: freshly allocated minified Apache Builds on Linux/GCC (1,379 against 1,400 MiB/s, 0.99×) is a loss, while prettified Twitter Small on the same build (2,541 against 2,542) is a tie.

### 2.6 Partial reading: where the tape earns its keep

The harness has one test built for the workload the tape exists for. "Twitter Partial" parses the Twitter document, and its Small copy, into a type that holds three fields per status (`text`, `user.screen_name` and `retweet_count`) and skips everything else. The harness reads the keys without assuming their order, and simdjson On Demand reads the same three fields. The harness requires stage 1 and stage 2 for this test, so both Jsonifier rows run the two-stage path; the table uses the "jsonifier (two-stage)" row. The two rows agree within 4% on 33 of the 40 results; the widest gap is freshly allocated prettified Twitter on macOS/Clang, where the two-stage row runs at 5,726 MiB/s against the "jsonifier" row's 4,744. Results that did not converge are marked n/c.

#### Freshly allocated objects

| Platform / Compiler | Document | Jsonifier stage 1 + 2 (MiB/s) | simdjson On Demand (MiB/s) | Jsonifier ÷ simdjson | Verdict |
|---|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter (minified) | 7,099 | 4,309 | 1.65× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter (prettified) | 8,186 | 5,261 | 1.56× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter Small (minified) | 5,018 | 3,943 | 1.27× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter Small (prettified) | 5,883 | 4,939 | 1.19× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter (minified) | 8,257 | 6,889 | 1.20× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter (prettified) | 9,351 | 8,199 | 1.14× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter Small (minified) | 5,719 | 5,547 | 1.03× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter Small (prettified) | 6,612 | 6,415 | 1.03× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter (minified) | 8,374 | 7,001 | 1.20× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter (prettified) | 9,495 | 8,340 | 1.14× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter Small (minified) | 5,943 | 5,578 | 1.07× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter Small (prettified) | 6,682 | 6,631 | 1.01× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter (minified) | 5,339 | 3,838 | 1.39× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter (prettified) | 5,598 | 4,671 | 1.20× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter Small (minified) | 3,394 | 2,856 | 1.19× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter Small (prettified) | 4,297 | 3,719 | 1.16× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter (minified) | 5,329 | 3,768 | 1.41× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter (prettified) | 5,726 | 4,862 | 1.18× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter Small (minified) | 4,028 | 3,447 | 1.17× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter Small (prettified) | 3,816 | 3,680 | 1.04× | Win |

#### Reused objects

| Platform / Compiler | Document | Jsonifier stage 1 + 2 (MiB/s) | simdjson On Demand (MiB/s) | Jsonifier ÷ simdjson | Verdict |
|---|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter (minified) | 7,386 | 4,465 | 1.65× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter (prettified) | 8,541 | 5,428 | 1.57× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter Small (minified) | 5,629 | 4,410 | 1.28× | Win |
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | Twitter Small (prettified) | 6,459 | 5,346 | 1.21× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter (minified) | 8,438 | 7,047 | 1.20× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter (prettified) | 9,576 | 8,373 | 1.14× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter Small (minified) | 6,064 | 5,706 | 1.06× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | Twitter Small (prettified) | 6,829 | 6,889 | 0.99× | Loss |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter (minified) | 8,589 | 7,132 | 1.20× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter (prettified) | 9,607 | 8,442 | 1.14× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter Small (minified) | 6,270 | 5,885 | 1.07× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | Twitter Small (prettified) | 6,973 | 6,844 | 1.02× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter (minified) | 4,762 | 4,142 | 1.15× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter (prettified) | 5,550 | 4,772 | 1.16× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter Small (minified) | 3,928 | 3,065 | 1.28× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | Twitter Small (prettified) | 4,082 | 4,062 | 1.00× | Tie |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter (minified) | 5,458 | 4,177 | 1.31× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter (prettified) | 5,811 | 4,926 | 1.18× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter Small (minified) | 4,372 | 3,780 | 1.16× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | Twitter Small (prettified) | 4,636 | 4,080 | 1.14× | Win |

Jsonifier wins 38 of the 40 results, ties 1 and loses 1, and wins by up to 1.65× (minified Twitter under MSVC, in both runs). Freshly allocated it wins all 20. Reused it wins 18, ties prettified Twitter Small on macOS/GCC (1.00×) and loses prettified Twitter Small on Linux/Clang (0.99×). Every full-size result is a win, by 1.14× to 1.65× on the three x86 builds and 1.15× to 1.41× on the M2 Pro. Throughput is counted over the whole document, so these figures run well above the full-parse ones: unrequested bytes are skipped through the tape instead of being walked. On the full-size document this is the one test in the sweep where the index is unambiguously the right tool, and it is the reason the two-stage machinery stays in Jsonifier even though full-document parsing does not route through it.

### 2.7 Validation

The sweep's "Validate" test checks a 617 KiB document for well-formedness without materializing anything, against Glaze's validator; simdjson is not registered for it, and it runs freshly allocated only. Jsonifier wins on all five builds, by 1.07× to 1.27×:

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 3,035 | 2,402 | 1.26× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 3,179 | 2,673 | 1.19× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 2,770 | 2,179 | 1.27× | Win |
| macOS / GCC 16.2 (Apple M2 Pro, NEON) | 2,235 | 2,080 | 1.07× | Win |
| macOS / Clang 23.1 (Apple M2 Pro, NEON) | 2,511 | 1,984 | 1.27× | Win |

The narrowest win is on macOS/GCC, 1.07× (2,235 against 2,080 MiB/s), and the widest on Linux/GCC, 1.27× (2,770 against 2,179 MiB/s).

### 2.8 AVX-512 builds

Every result above comes from AVX2 and NEON builds. The same tests also ran on three AVX-512 builds, Linux / Clang 24.0, Linux / GCC 16.2 and Windows / MSVC 19.52, on cloud-hosted CI runners with an AMD EPYC 9V45 (Zen 5) processor, from the Json-Performance branch `benchmarking-avx512-main` at the same commits as §2.1, on November 30, 2026. Jsonifier and both of its paths run their AVX-512 kernels, and simdjson runs its `icelake` kernel. Sampling, convergence limits (RSE under 5%, mean shift under 2.5%) and verdicts are as in §2.1. The Linux / GCC build also runs the reflection reader of §2.5. The runners are shared virtual machines, and the CPU and operating-system images differ from the AVX2 builds, so a result here cannot be set against the matching AVX2 result to isolate the instruction set; every comparison below is within one build.

- **The routing split holds.** Freshly allocated, across the 132 corpus tests the fused path wins 109, 3 are ties and the tape wins 20; reused, 108, 4 and 20. Freshly allocated, the fused path wins all 66 minified documents. On prettified input it wins 43 of 66, with 3 ties (Github Events and Instruments Small under MSVC, Marine IK Reverse on Linux / GCC), by up to 1.23× (Github Events on Linux / Clang) on the full-size documents and 1.18× (Apache Builds Small on Linux / Clang) on the Small ones. The tape's 20 prettified wins sit in the Marine IK family and the number-heavy Canada and CitmCatalog documents, plus Google Maps Response and its Small copy on Linux / GCC and Github Events Small under MSVC, by up to 1.09× full-size (CitmCatalog on Linux / GCC) and 1.22× Small (CitmCatalog Small on Linux / GCC). Reused, the tape also takes two minified documents under MSVC, Github Events Small by a wide 1.41× (1,081 against 767 MiB/s) and Random Small by 1.34× (844 against 631).
- **Against simdjson, Jsonifier wins 145 of 147 tests freshly allocated and 146 reused, with no losses.** The faster Jsonifier path ties prettified Twitter Small under MSVC in both runs and prettified Apache Builds on Linux / GCC freshly allocated. The fused path alone also loses prettified CitmCatalog Small on Linux / GCC in both runs (2,085 against simdjson's 2,213 MiB/s freshly allocated), which the tape wins (2,540), so the fused path alone wins 144, ties 2 and loses 1 freshly allocated, and wins 145, ties 1 and loses 1 reused.
- **Stage 1 + reflection on Linux / GCC.** Against simdjson's reflection reader, two-stage Jsonifier wins 35 of the 44 corpus tests freshly allocated and loses 9, all of them forms of Apache Builds, Github Events and Twitter, by up to 14% (prettified Github Events, 0.86×). Reused it wins 35, ties 1 (prettified Apache Builds) and loses 8, by up to 9% (prettified Twitter, 0.91×). With the fused path instead, Jsonifier beats the reflection reader on 40 freshly allocated, with 1 tie and 3 losses, and on 43 reused, with 1 loss.
- **Reverse key order costs simdjson most under MSVC.** On this build simdjson parses minified Marine IK Reverse at 114 MiB/s against 205 MiB/s in declared order, and the faster Jsonifier path is 5.33× faster freshly allocated (6.02× reused); on the prettified form it is 4.46× faster (4.59× reused). On both Linux builds simdjson reads the full-size reversed document within 1% of the declared one in minified form, and faster in prettified form, and the faster Jsonifier path is 1.43× (Linux / Clang) and 1.47× (Linux / GCC) faster on the minified form, and 1.17× and 1.32× on the prettified form.
- **Partial reading.** Freshly allocated, Jsonifier wins all four Twitter Partial results under MSVC (2.05× to 2.25× full-size, 1.63× to 1.81× Small) and all four on Linux / Clang (1.19× to 1.26× full-size, 1.10× to 1.16× Small); on Linux / GCC it wins both full-size results (1.17× and 1.22×) and minified Twitter Small (1.04×) and loses prettified Twitter Small (0.98×), for 11 wins and 1 loss. Reused it wins every result except prettified Twitter Small on Linux / GCC, a tie (1.00×): 2.19× to 2.36× full-size under MSVC, 1.22× to 1.30× on Linux / Clang and 1.16× to 1.22× on Linux / GCC, for 11 wins and 1 tie.
- **Validation.** Jsonifier wins on all three builds, by 1.19× under MSVC, 1.52× on Linux / Clang and 1.23× on Linux / GCC.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 36 | 2 | 6 | 40 of 44 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 37 | 0 | 7 | 43 of 44 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 36 | 1 | 7 | 43 of 44 |
| **Aggregate** | **109** | **3** | **20** | **126 of 132** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 1 / 0 | 48 / 1 / 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 48 / 1 / 0 | 47 / 1 / 1 |
| **Aggregate** | **145 / 2 / 0** | **144 / 2 / 1** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 608 | n/a | 163 | n/a | n/a | Win |
| Double (POD) | 790 | n/a | 298 | n/a | n/a | Win |
| Int64 (POD) | 927 | n/a | 294 | n/a | n/a | Win |
| String (POD) | 687 | n/a | 418 | n/a | n/a | Win |
| Uint64 (POD) | 836 | n/a | 268 | n/a | n/a | Win |
| Apache Builds (minified) | 867 | 743 | 815 | 1.17× | Fused | Win |
| Canada (minified) | 588 (n/c) | 560 | 192 | 1.05× | Fused | Win |
| Apache Builds (prettified) | 1,057 | 960 | 1,017 | 1.10× | Fused | Win |
| Canada (prettified) | 1,206 (n/c) | 1,168 | 427 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 1,347 | 1,092 | 561 | 1.23× | Fused | Win |
| CitmCatalog (prettified) | 2,365 | 2,266 | 1,275 | 1.04× | Fused | Win |
| Discord (minified) | 1,238 | 918 | 721 | 1.35× | Fused | Win |
| Discord (prettified) | 1,374 | 1,326 | 1,060 | 1.04× | Fused | Win |
| Github Events (minified) | 1,011 | 906 | 631 | 1.12× | Fused | Win |
| Google Maps Response (minified) | 1,116 | 948 | 560 | 1.18× | Fused | Win |
| Github Events (prettified) | 1,070 | 1,054 | 738 | 1.01× | Tie | Win |
| Google Maps Response (prettified) | 1,907 | 1,815 | 1,158 | 1.05× | Fused | Win |
| Instruments (minified) | 1,435 | 1,055 | 763 | 1.36× | Fused | Win |
| Instruments (prettified) | 1,802 | 1,751 | 1,247 | 1.03× | Fused | Win |
| Marine IK Reverse (minified) | 609 (n/c) | 573 | 114 | 1.06× | Fused | Win |
| Marine IK Reverse (prettified) | 1,883 | 2,018 | 453 | 0.93× | Two-stage | Win |
| Marine IK (minified) | 595 | 556 | 205 | 1.07× | Fused | Win |
| Marine IK (prettified) | 2,085 | 2,001 | 737 | 1.04× | Fused | Win |
| Random (minified) | 774 | 650 | 453 | 1.19× | Fused | Win |
| Random (prettified) | 1,082 | 953 | 716 | 1.14× | Fused | Win |
| Twitter (minified) | 1,332 | 1,062 | 950 | 1.25× | Fused | Win |
| Twitter (prettified) | 1,555 (n/c) | 1,292 | 1,228 | 1.20× | Fused | Win |
| Apache Builds Small (minified) | 1,059 | 968 | 731 | 1.09× | Fused | Win |
| Canada Small (minified) | 500 | 480 | 163 | 1.04× | Fused | Win |
| Apache Builds Small (prettified) | 1,272 | 1,224 | 906 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,045 | 1,073 | 397 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 655 | 576 | 379 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 1,004 | 1,017 | 686 | 0.99× | Two-stage | Win |
| Discord Small (minified) | 1,102 | 871 | 603 | 1.27× | Fused | Win |
| Discord Small (prettified) | 1,185 | 1,129 | 846 | 1.05× | Fused | Win |
| Github Events Small (minified) | 991 | 829 | 608 | 1.19× | Fused | Win |
| Google Maps Response Small (minified) | 1,045 | 913 | 536 | 1.14× | Fused | Win |
| Github Events Small (prettified) | 1,063 | 1,083 | 800 | 0.98× | Two-stage | Win |
| Google Maps Response Small (prettified) | 1,758 | 1,654 | 1,008 | 1.06× | Fused | Win |
| Instruments Small (minified) | 1,326 | 950 | 685 | 1.39× | Fused | Win |
| Instruments Small (prettified) | 1,607 | 1,602 | 1,227 | 1.00× | Tie | Win |
| Marine IK Reverse Small (minified) | 406 | 353 | 88 | 1.15× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,224 | 1,428 | 338 | 0.86× | Two-stage | Win |
| Marine IK Small (minified) | 475 | 418 | 172 | 1.14× | Fused | Win |
| Marine IK Small (prettified) | 1,422 | 1,565 | 660 | 0.91× | Two-stage | Win |
| Random Small (minified) | 846 | 696 | 474 | 1.21× | Fused | Win |
| Random Small (prettified) | 1,225 | 1,107 | 705 | 1.11× | Fused | Win |
| Twitter Small (minified) | 1,401 | 1,079 | 1,081 | 1.30× | Fused | Win |
| Twitter Small (prettified) | 1,442 | 1,366 | 1,449 | 1.06× | Fused | Tie |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,575 | n/a | 369 | n/a | n/a | Win |
| Double (POD) | 1,210 | n/a | 430 | n/a | n/a | Win |
| Int64 (POD) | 1,488 | n/a | 319 | n/a | n/a | Win |
| String (POD) | 1,294 | n/a | 766 | n/a | n/a | Win |
| Uint64 (POD) | 1,529 | n/a | 292 | n/a | n/a | Win |
| Apache Builds (minified) | 1,653 | 1,397 | 1,038 | 1.18× | Fused | Win |
| Canada (minified) | 815 | 760 | 723 | 1.07× | Fused | Win |
| Apache Builds (prettified) | 1,951 | 1,737 | 1,355 | 1.12× | Fused | Win |
| Canada (prettified) | 1,655 | 1,733 | 1,635 | 0.95× | Two-stage | Win |
| CitmCatalog (minified) | 2,194 | 1,805 | 1,014 | 1.22× | Fused | Win |
| CitmCatalog (prettified) | 3,523 | 3,757 | 2,195 | 0.94× | Two-stage | Win |
| Discord (minified) | 2,305 | 1,830 | 790 | 1.26× | Fused | Win |
| Discord (prettified) | 2,637 | 2,581 | 1,162 | 1.02× | Fused | Win |
| Github Events (minified) | 1,782 | 1,436 | 917 | 1.24× | Fused | Win |
| Google Maps Response (minified) | 2,122 | 1,717 | 907 | 1.24× | Fused | Win |
| Github Events (prettified) | 2,197 | 1,793 | 1,097 | 1.23× | Fused | Win |
| Google Maps Response (prettified) | 3,303 | 3,171 | 1,870 | 1.04× | Fused | Win |
| Instruments (minified) | 2,570 | 2,276 | 607 | 1.13× | Fused | Win |
| Instruments (prettified) | 3,456 | 3,388 | 994 | 1.02× | Fused | Win |
| Marine IK Reverse (minified) | 738 | 665 | 516 | 1.11× | Fused | Win |
| Marine IK Reverse (prettified) | 2,171 | 2,144 | 1,858 | 1.01× | Fused | Win |
| Marine IK (minified) | 730 | 713 | 520 | 1.02× | Fused | Win |
| Marine IK (prettified) | 2,227 | 2,338 | 1,711 (n/c) | 0.95× | Two-stage | Win |
| Random (minified) | 1,381 | 1,148 | 741 | 1.20× | Fused | Win |
| Random (prettified) | 1,900 | 1,687 | 1,139 | 1.13× | Fused | Win |
| Twitter (minified) | 1,816 | 1,542 | 872 | 1.18× | Fused | Win |
| Twitter (prettified) | 2,263 | 1,995 | 1,140 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 2,750 | 2,228 | 1,403 | 1.23× | Fused | Win |
| Canada Small (minified) | 857 | 753 | 698 | 1.14× | Fused | Win |
| Apache Builds Small (prettified) | 3,003 | 2,535 | 1,762 | 1.18× | Fused | Win |
| Canada Small (prettified) | 1,740 | 1,866 | 1,666 | 0.93× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,754 | 1,480 | 981 | 1.18× | Fused | Win |
| CitmCatalog Small (prettified) | 2,322 | 2,453 | 1,739 | 0.95× | Two-stage | Win |
| Discord Small (minified) | 2,104 | 1,646 | 753 | 1.28× | Fused | Win |
| Discord Small (prettified) | 2,427 | 2,165 | 1,023 | 1.12× | Fused | Win |
| Github Events Small (minified) | 2,361 | 1,797 | 1,386 | 1.31× | Fused | Win |
| Google Maps Response Small (minified) | 2,170 | 1,676 | 967 | 1.29× | Fused | Win |
| Github Events Small (prettified) | 2,557 | 2,166 | 1,721 | 1.18× | Fused | Win |
| Google Maps Response Small (prettified) | 3,341 | 3,216 | 1,961 | 1.04× | Fused | Win |
| Instruments Small (minified) | 2,570 | 2,194 | 574 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 3,532 | 3,259 | 966 | 1.08× | Fused | Win |
| Marine IK Reverse Small (minified) | 840 | 696 | 504 | 1.21× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,175 | 2,381 | 1,822 | 0.91× | Two-stage | Win |
| Marine IK Small (minified) | 903 | 775 | 496 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 2,429 | 2,758 | 1,839 | 0.88× | Two-stage | Win |
| Random Small (minified) | 2,104 | 1,601 | 833 | 1.31× | Fused | Win |
| Random Small (prettified) | 2,635 | 2,237 | 1,281 | 1.18× | Fused | Win |
| Twitter Small (minified) | 2,430 | 1,848 | 1,027 | 1.32× | Fused | Win |
| Twitter Small (prettified) | 2,808 | 2,453 | 1,278 | 1.14× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,630 | n/a | 478 | n/a | n/a | Win |
| Double (POD) | 1,254 | n/a | 383 | n/a | n/a | Win |
| Int64 (POD) | 1,726 | n/a | 352 | n/a | n/a | Win |
| String (POD) | 1,364 | n/a | 752 | n/a | n/a | Win |
| Uint64 (POD) | 1,733 | n/a | 307 | n/a | n/a | Win |
| Apache Builds (minified) | 1,606 | 1,410 | 1,301 | 1.14× | Fused | Win |
| Canada (minified) | 824 | 748 | 689 | 1.10× | Fused | Win |
| Apache Builds (prettified) | 1,725 | 1,672 | 1,739 | 1.03× | Fused | Tie |
| Canada (prettified) | 1,635 (n/c) | 1,685 | 1,532 | 0.97× | Two-stage | Win |
| CitmCatalog (minified) | 2,325 | 1,998 | 1,544 | 1.16× | Fused | Win |
| CitmCatalog (prettified) | 3,592 | 3,915 | 3,107 | 0.92× | Two-stage | Win |
| Discord (minified) | 2,279 | 1,861 | 1,497 | 1.22× | Fused | Win |
| Discord (prettified) | 2,777 | 2,664 | 2,133 | 1.04× | Fused | Win |
| Github Events (minified) | 1,889 | 1,463 | 1,242 | 1.29× | Fused | Win |
| Google Maps Response (minified) | 1,841 | 1,690 | 1,187 | 1.09× | Fused | Win |
| Github Events (prettified) | 2,003 | 1,693 | 1,485 | 1.18× | Fused | Win |
| Google Maps Response (prettified) | 2,981 | 3,067 | 2,337 | 0.97× | Two-stage | Win |
| Instruments (minified) | 2,467 | 2,057 | 1,206 | 1.20× | Fused | Win |
| Instruments (prettified) | 3,178 | 3,065 | 1,942 | 1.04× | Fused | Win |
| Marine IK Reverse (minified) | 789 | 739 | 539 | 1.07× | Fused | Win |
| Marine IK Reverse (prettified) | 2,505 | 2,489 | 1,891 | 1.01× | Tie | Win |
| Marine IK (minified) | 828 | 739 | 540 | 1.12× | Fused | Win |
| Marine IK (prettified) | 2,539 | 2,452 | 1,789 | 1.04× | Fused | Win |
| Random (minified) | 1,322 | 1,144 | 1,011 | 1.16× | Fused | Win |
| Random (prettified) | 1,792 | 1,685 | 1,558 | 1.06× | Fused | Win |
| Twitter (minified) | 1,866 | 1,499 | 1,030 | 1.24× | Fused | Win |
| Twitter (prettified) | 2,093 | 1,823 | 1,294 | 1.15× | Fused | Win |
| Apache Builds Small (minified) | 2,299 | 2,077 | 1,705 | 1.11× | Fused | Win |
| Canada Small (minified) | 895 | 789 | 651 | 1.13× | Fused | Win |
| Apache Builds Small (prettified) | 2,622 | 2,489 | 2,108 | 1.05× | Fused | Win |
| Canada Small (prettified) | 1,856 | 1,873 | 1,590 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,842 | 1,578 | 1,305 | 1.17× | Fused | Win |
| CitmCatalog Small (prettified) | 2,085 | 2,540 | 2,213 | 0.82× | Two-stage | Win |
| Discord Small (minified) | 2,014 | 1,632 | 1,304 | 1.23× | Fused | Win |
| Discord Small (prettified) | 2,293 | 2,101 | 1,745 | 1.09× | Fused | Win |
| Github Events Small (minified) | 2,099 | 1,535 | 1,229 | 1.37× | Fused | Win |
| Google Maps Response Small (minified) | 1,805 | 1,669 | 1,199 | 1.08× | Fused | Win |
| Github Events Small (prettified) | 2,288 | 1,975 | 1,590 | 1.16× | Fused | Win |
| Google Maps Response Small (prettified) | 3,035 | 3,076 | 2,345 | 0.99× | Two-stage | Win |
| Instruments Small (minified) | 2,463 | 1,952 | 1,030 | 1.26× | Fused | Win |
| Instruments Small (prettified) | 3,034 | 2,912 | 1,697 | 1.04× | Fused | Win |
| Marine IK Reverse Small (minified) | 765 | 719 | 491 | 1.06× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,136 | 2,450 | 1,759 | 0.87× | Two-stage | Win |
| Marine IK Small (minified) | 846 | 750 | 501 | 1.13× | Fused | Win |
| Marine IK Small (prettified) | 2,532 | 2,450 | 1,838 | 1.03× | Fused | Win |
| Random Small (minified) | 1,841 | 1,569 | 1,186 | 1.17× | Fused | Win |
| Random Small (prettified) | 2,480 | 2,311 | 1,806 | 1.07× | Fused | Win |
| Twitter Small (minified) | 2,344 | 1,737 | 1,123 | 1.35× | Fused | Win |
| Twitter Small (prettified) | 2,537 | 2,173 | 1,423 | 1.17× | Fused | Win |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 36 | 1 | 7 | 43 of 44 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 36 | 0 | 8 | 44 of 44 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 36 | 3 | 5 | 43 of 44 |
| **Aggregate** | **108** | **4** | **20** | **130 of 132** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 1 / 0 | 48 / 1 / 0 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 48 / 0 / 1 |
| **Aggregate** | **146 / 1 / 0** | **145 / 1 / 1** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 749 | n/a | 171 | n/a | n/a | Win |
| Double (POD) | 1,100 | n/a | 336 | n/a | n/a | Win |
| Int64 (POD) | 1,545 | n/a | 331 | n/a | n/a | Win |
| String (POD) | 1,071 | n/a | 542 | n/a | n/a | Win |
| Uint64 (POD) | 1,391 | n/a | 310 | n/a | n/a | Win |
| Apache Builds (minified) | 1,306 | 1,042 | 1,208 | 1.25× | Fused | Win |
| Canada (minified) | 714 | 669 | 212 | 1.07× | Fused | Win |
| Apache Builds (prettified) | 1,512 | 1,325 | 1,470 | 1.14× | Fused | Win |
| Canada (prettified) | 1,477 | 1,365 | 454 | 1.08× | Fused | Win |
| CitmCatalog (minified) | 1,514 | 1,227 | 544 (n/c) | 1.23× | Fused | Win |
| CitmCatalog (prettified) | 2,654 | 2,559 | 1,204 | 1.04× | Fused | Win |
| Discord (minified) | 1,792 | 1,246 | 950 | 1.44× | Fused | Win |
| Discord (prettified) | 1,861 | 1,736 | 1,359 | 1.07× | Fused | Win |
| Github Events (minified) | 1,604 | 1,239 | 777 | 1.29× | Fused | Win |
| Google Maps Response (minified) | 1,268 | 1,015 | 632 | 1.25× | Fused | Win |
| Github Events (prettified) | 1,564 | 1,410 | 907 | 1.11× | Fused | Win |
| Google Maps Response (prettified) | 2,141 | 2,020 | 1,325 | 1.06× | Fused | Win |
| Instruments (minified) | 1,717 | 1,198 | 833 | 1.43× | Fused | Win |
| Instruments (prettified) | 2,013 | 1,889 | 1,405 | 1.07× | Fused | Win |
| Marine IK Reverse (minified) | 705 | 639 | 117 | 1.10× | Fused | Win |
| Marine IK Reverse (prettified) | 2,187 | 2,166 | 476 | 1.01× | Fused | Win |
| Marine IK (minified) | 733 | 652 | 222 | 1.12× | Fused | Win |
| Marine IK (prettified) | 2,222 | 2,303 | 843 | 0.96× | Two-stage | Win |
| Random (minified) | 1,013 | 791 | 578 | 1.28× | Fused | Win |
| Random (prettified) | 1,469 | 1,231 | 829 | 1.19× | Fused | Win |
| Twitter (minified) | 2,124 | 1,515 | 1,294 | 1.40× | Fused | Win |
| Twitter (prettified) | 2,047 | 1,685 | 1,516 | 1.22× | Fused | Win |
| Apache Builds Small (minified) | 1,412 | 1,274 | 1,018 | 1.11× | Fused | Win |
| Canada Small (minified) | 655 | 593 | 173 | 1.10× | Fused | Win |
| Apache Builds Small (prettified) | 1,619 | 1,570 | 1,286 | 1.03× | Fused | Win |
| Canada Small (prettified) | 1,285 | 1,346 | 407 | 0.95× | Two-stage | Win |
| CitmCatalog Small (minified) | 934 | 776 | 437 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 1,305 | 1,358 | 813 | 0.96× | Two-stage | Win |
| Discord Small (minified) | 1,614 | 1,121 | 871 | 1.44× | Fused | Win |
| Discord Small (prettified) | 1,628 | 1,455 | 1,158 | 1.12× | Fused | Win |
| Github Events Small (minified) | 767 | 1,081 | 725 | 0.71× | Two-stage | Win |
| Google Maps Response Small (minified) | 1,210 | 966 | 592 | 1.25× | Fused | Win |
| Github Events Small (prettified) | 1,372 | 1,367 | 922 | 1.00× | Tie | Win |
| Google Maps Response Small (prettified) | 1,965 | 1,871 | 1,136 | 1.05× | Fused | Win |
| Instruments Small (minified) | 1,453 | 1,024 | 742 | 1.42× | Fused | Win |
| Instruments Small (prettified) | 1,764 | 1,702 | 1,400 | 1.04× | Fused | Win |
| Marine IK Reverse Small (minified) | 499 | 444 | 98 | 1.12× | Fused | Win |
| Marine IK Reverse Small (prettified) | 1,424 | 1,659 | 372 | 0.86× | Two-stage | Win |
| Marine IK Small (minified) | 606 | 530 | 185 | 1.14× | Fused | Win |
| Marine IK Small (prettified) | 1,689 | 1,995 | 721 | 0.85× | Two-stage | Win |
| Random Small (minified) | 631 | 844 | 557 | 0.75× | Two-stage | Win |
| Random Small (prettified) | 1,434 | 1,282 | 840 | 1.12× | Fused | Win |
| Twitter Small (minified) | 1,961 | 1,392 | 1,331 | 1.41× | Fused | Win |
| Twitter Small (prettified) | 1,796 | 1,737 | 1,807 | 1.03× | Fused | Tie |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,834 | n/a | 401 | n/a | n/a | Win |
| Double (POD) | 1,310 | n/a | 431 | n/a | n/a | Win |
| Int64 (POD) | 1,604 | n/a | 349 | n/a | n/a | Win |
| String (POD) | 1,866 | n/a | 927 | n/a | n/a | Win |
| Uint64 (POD) | 1,648 | n/a | 295 | n/a | n/a | Win |
| Apache Builds (minified) | 2,546 | 1,912 | 1,332 | 1.33× | Fused | Win |
| Canada (minified) | 986 | 907 | 831 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 2,677 | 2,350 | 1,709 | 1.14× | Fused | Win |
| Canada (prettified) | 1,986 | 2,031 | 1,896 | 0.98× | Two-stage | Win |
| CitmCatalog (minified) | 2,604 | 2,162 | 1,129 | 1.20× | Fused | Win |
| CitmCatalog (prettified) | 3,992 | 4,368 | 2,451 | 0.91× | Two-stage | Win |
| Discord (minified) | 3,055 | 2,416 | 886 | 1.26× | Fused | Win |
| Discord (prettified) | 3,441 | 3,246 | 1,300 | 1.06× | Fused | Win |
| Github Events (minified) | 2,393 | 1,909 | 1,063 | 1.25× | Fused | Win |
| Google Maps Response (minified) | 2,371 | 1,844 | 956 | 1.29× | Fused | Win |
| Github Events (prettified) | 2,874 | 2,278 | 1,266 | 1.26× | Fused | Win |
| Google Maps Response (prettified) | 3,504 | 3,436 | 1,960 | 1.02× | Fused | Win |
| Instruments (minified) | 2,941 | 2,559 | 622 | 1.15× | Fused | Win |
| Instruments (prettified) | 3,906 | 3,743 | 1,024 | 1.04× | Fused | Win |
| Marine IK Reverse (minified) | 824 | 767 | 607 | 1.07× | Fused | Win |
| Marine IK Reverse (prettified) | 2,569 | 2,651 | 2,161 | 0.97× | Two-stage | Win |
| Marine IK (minified) | 866 | 785 | 621 | 1.10× | Fused | Win |
| Marine IK (prettified) | 2,550 | 2,670 | 2,175 | 0.96× | Two-stage | Win |
| Random (minified) | 1,986 | 1,535 | 912 | 1.29× | Fused | Win |
| Random (prettified) | 2,562 | 2,267 | 1,468 | 1.13× | Fused | Win |
| Twitter (minified) | 2,216 | 1,893 | 952 | 1.17× | Fused | Win |
| Twitter (prettified) | 2,778 | 2,398 | 1,238 | 1.16× | Fused | Win |
| Apache Builds Small (minified) | 3,177 | 2,405 | 1,596 | 1.32× | Fused | Win |
| Canada Small (minified) | 1,015 | 887 | 778 | 1.14× | Fused | Win |
| Apache Builds Small (prettified) | 3,371 | 2,848 | 2,044 | 1.18× | Fused | Win |
| Canada Small (prettified) | 2,067 | 2,156 | 1,821 | 0.96× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,263 | 1,793 | 1,146 | 1.26× | Fused | Win |
| CitmCatalog Small (prettified) | 2,846 | 2,883 | 1,901 | 0.99× | Two-stage | Win |
| Discord Small (minified) | 2,874 | 2,131 | 806 | 1.35× | Fused | Win |
| Discord Small (prettified) | 3,193 | 2,670 | 1,104 | 1.20× | Fused | Win |
| Github Events Small (minified) | 2,854 | 2,440 | 1,643 | 1.17× | Fused | Win |
| Google Maps Response Small (minified) | 2,451 | 1,891 | 1,055 | 1.30× | Fused | Win |
| Github Events Small (prettified) | 3,237 | 2,896 | 2,017 | 1.12× | Fused | Win |
| Google Maps Response Small (prettified) | 3,681 | 3,383 | 2,061 | 1.09× | Fused | Win |
| Instruments Small (minified) | 2,856 | 2,400 | 614 | 1.19× | Fused | Win |
| Instruments Small (prettified) | 3,728 | 3,437 | 996 | 1.08× | Fused | Win |
| Marine IK Reverse Small (minified) | 1,012 | 824 | 559 | 1.23× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,545 | 2,776 | 1,994 | 0.92× | Two-stage | Win |
| Marine IK Small (minified) | 1,132 | 940 | 557 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 2,785 | 2,938 | 1,922 | 0.95× | Two-stage | Win |
| Random Small (minified) | 2,594 | 1,766 | 965 | 1.47× | Fused | Win |
| Random Small (prettified) | 3,194 | 2,717 | 1,457 | 1.18× | Fused | Win |
| Twitter Small (minified) | 2,719 | 2,003 | 1,041 | 1.36× | Fused | Win |
| Twitter Small (prettified) | 3,134 | 2,669 | 1,298 | 1.17× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,387 | n/a | 477 | n/a | n/a | Win |
| Double (POD) | 1,312 | n/a | 393 | n/a | n/a | Win |
| Int64 (POD) | 1,990 | n/a | 340 | n/a | n/a | Win |
| String (POD) | 1,821 | n/a | 805 | n/a | n/a | Win |
| Uint64 (POD) | 1,817 | n/a | 333 | n/a | n/a | Win |
| Apache Builds (minified) | 2,192 | 1,843 | 1,675 | 1.19× | Fused | Win |
| Canada (minified) | 982 | 848 | 807 | 1.16× | Fused | Win |
| Apache Builds (prettified) | 2,353 | 2,209 | 2,164 | 1.07× | Fused | Win |
| Canada (prettified) | 1,929 | 1,870 | 1,803 | 1.03× | Fused | Win |
| CitmCatalog (minified) | 2,859 | 2,371 | 1,854 | 1.21× | Fused | Win |
| CitmCatalog (prettified) | 3,996 | 4,564 | 3,658 | 0.88× | Two-stage | Win |
| Discord (minified) | 3,044 | 2,395 | 1,792 | 1.27× | Fused | Win |
| Discord (prettified) | 3,452 | 3,399 | 2,481 | 1.02× | Fused | Win |
| Github Events (minified) | 2,498 | 1,837 | 1,372 | 1.36× | Fused | Win |
| Google Maps Response (minified) | 2,007 | 1,794 | 1,249 | 1.12× | Fused | Win |
| Github Events (prettified) | 2,603 | 2,149 | 1,636 | 1.21× | Fused | Win |
| Google Maps Response (prettified) | 3,189 | 3,281 | 2,429 | 0.97× | Two-stage | Win |
| Instruments (minified) | 2,703 | 2,216 | 1,354 | 1.22× | Fused | Win |
| Instruments (prettified) | 3,414 | 3,322 | 2,056 | 1.03× | Fused | Win |
| Marine IK Reverse (minified) | 888 | 827 | 585 | 1.07× | Fused | Win |
| Marine IK Reverse (prettified) | 2,759 | 2,742 | 2,053 | 1.01× | Tie | Win |
| Marine IK (minified) | 931 | 818 | 608 | 1.14× | Fused | Win |
| Marine IK (prettified) | 2,800 (n/c) | 2,709 | 2,099 | 1.03× | Fused | Win |
| Random (minified) | 1,749 | 1,490 | 1,314 | 1.17× | Fused | Win |
| Random (prettified) | 2,338 | 2,125 | 1,930 | 1.10× | Fused | Win |
| Twitter (minified) | 2,292 | 1,755 | 1,114 | 1.31× | Fused | Win |
| Twitter (prettified) | 2,462 | 2,207 | 1,431 | 1.12× | Fused | Win |
| Apache Builds Small (minified) | 2,572 | 2,320 | 1,995 | 1.11× | Fused | Win |
| Canada Small (minified) | 1,061 | 881 | 752 | 1.20× | Fused | Win |
| Apache Builds Small (prettified) | 2,975 | 2,755 | 2,479 | 1.08× | Fused | Win |
| Canada Small (prettified) | 2,162 | 2,191 | 1,752 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,250 | 1,811 | 1,489 | 1.24× | Fused | Win |
| CitmCatalog Small (prettified) | 2,321 | 2,891 | 2,526 | 0.80× | Two-stage | Win |
| Discord Small (minified) | 2,687 | 2,011 | 1,546 | 1.34× | Fused | Win |
| Discord Small (prettified) | 2,833 | 2,592 | 1,962 | 1.09× | Fused | Win |
| Github Events Small (minified) | 2,638 | 1,985 | 1,442 | 1.33× | Fused | Win |
| Google Maps Response Small (minified) | 2,047 | 1,805 | 1,285 | 1.13× | Fused | Win |
| Github Events Small (prettified) | 2,866 | 2,515 | 1,799 | 1.14× | Fused | Win |
| Google Maps Response Small (prettified) | 3,258 | 3,251 | 2,410 | 1.00× | Tie | Win |
| Instruments Small (minified) | 2,568 | 2,097 | 1,123 | 1.22× | Fused | Win |
| Instruments Small (prettified) | 3,263 | 3,127 | 1,796 | 1.04× | Fused | Win |
| Marine IK Reverse Small (minified) | 908 | 835 | 512 | 1.09× | Fused | Win |
| Marine IK Reverse Small (prettified) | 2,607 | 2,810 | 1,851 | 0.93× | Two-stage | Win |
| Marine IK Small (minified) | 1,028 | 888 | 544 | 1.16× | Fused | Win |
| Marine IK Small (prettified) | 2,937 | 2,929 | 1,913 | 1.00× | Tie | Win |
| Random Small (minified) | 2,249 | 1,888 | 1,506 | 1.19× | Fused | Win |
| Random Small (prettified) | 2,832 | 2,667 | 2,223 | 1.06× | Fused | Win |
| Twitter Small (minified) | 2,631 | 1,899 | 1,150 | 1.39× | Fused | Win |
| Twitter Small (prettified) | 2,791 | 2,362 | 1,462 | 1.18× | Fused | Win |

#### Freshly allocated objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,410 | 1,370 | 1.03× | Win |
| Canada (minified) | 748 | 703 | 1.06× | Win |
| Apache Builds (prettified) | 1,672 | 1,760 | 0.95× | **Loss** |
| Canada (prettified) | 1,685 | 1,494 | 1.13× | Win |
| CitmCatalog (minified) | 1,998 | 1,518 | 1.32× | Win |
| CitmCatalog (prettified) | 3,915 | 3,153 | 1.24× | Win |
| Discord (minified) | 1,861 | 1,688 | 1.10× | Win |
| Discord (prettified) | 2,664 | 2,395 | 1.11× | Win |
| Github Events (minified) | 1,463 | 1,666 | 0.88× | **Loss** |
| Google Maps Response (minified) | 1,690 | 1,454 | 1.16× | Win |
| Github Events (prettified) | 1,693 | 1,975 | 0.86× | **Loss** |
| Google Maps Response (prettified) | 3,067 | 2,817 | 1.09× | Win |
| Instruments (minified) | 2,057 | 1,586 | 1.30× | Win |
| Instruments (prettified) | 3,065 | 2,489 | 1.23× | Win |
| Marine IK Reverse (minified) | 739 | 647 | 1.14× | Win |
| Marine IK Reverse (prettified) | 2,489 | 2,261 | 1.10× | Win |
| Marine IK (minified) | 739 | 651 | 1.14× | Win |
| Marine IK (prettified) | 2,452 | 2,248 | 1.09× | Win |
| Random (minified) | 1,144 | 1,033 | 1.11× | Win |
| Random (prettified) | 1,685 | 1,568 | 1.07× | Win |
| Twitter (minified) | 1,499 | 1,658 | 0.90× | **Loss** |
| Twitter (prettified) | 1,823 | 2,068 | 0.88× | **Loss** |
| Apache Builds Small (minified) | 2,077 | 1,801 | 1.15× | Win |
| Canada Small (minified) | 789 | 676 | 1.17× | Win |
| Apache Builds Small (prettified) | 2,489 | 2,226 | 1.12× | Win |
| Canada Small (prettified) | 1,873 | 1,623 | 1.15× | Win |
| CitmCatalog Small (minified) | 1,578 | 1,300 | 1.21× | Win |
| CitmCatalog Small (prettified) | 2,540 | 2,206 | 1.15× | Win |
| Discord Small (minified) | 1,632 | 1,557 | 1.05× | Win |
| Discord Small (prettified) | 2,101 | 2,063 | 1.02× | Win |
| Github Events Small (minified) | 1,535 | 1,745 | 0.88× | **Loss** |
| Google Maps Response Small (minified) | 1,669 | 1,384 | 1.21× | Win |
| Github Events Small (prettified) | 1,975 | 2,282 | 0.87× | **Loss** |
| Google Maps Response Small (prettified) | 3,076 | 2,782 | 1.11× | Win |
| Instruments Small (minified) | 1,952 | 1,525 | 1.28× | Win |
| Instruments Small (prettified) | 2,912 | 2,419 | 1.20× | Win |
| Marine IK Reverse Small (minified) | 719 | 650 | 1.11× | Win |
| Marine IK Reverse Small (prettified) | 2,450 | 2,241 | 1.09× | Win |
| Marine IK Small (minified) | 750 | 626 | 1.20× | Win |
| Marine IK Small (prettified) | 2,450 | 2,207 | 1.11× | Win |
| Random Small (minified) | 1,569 | 1,305 | 1.20× | Win |
| Random Small (prettified) | 2,311 | 2,005 | 1.15× | Win |
| Twitter Small (minified) | 1,737 | 1,950 | 0.89× | **Loss** |
| Twitter Small (prettified) | 2,173 | 2,374 | 0.92× | **Loss** |

#### Reused objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,843 | 1,635 | 1.13× | Win |
| Canada (minified) | 848 | 810 | 1.05× | Win |
| Apache Builds (prettified) | 2,209 | 2,190 | 1.01× | Tie |
| Canada (prettified) | 1,870 | 1,712 | 1.09× | Win |
| CitmCatalog (minified) | 2,371 | 1,801 | 1.32× | Win |
| CitmCatalog (prettified) | 4,564 | 3,602 | 1.27× | Win |
| Discord (minified) | 2,395 | 1,951 | 1.23× | Win |
| Discord (prettified) | 3,399 | 2,631 | 1.29× | Win |
| Github Events (minified) | 1,837 | 1,931 | 0.95× | **Loss** |
| Google Maps Response (minified) | 1,794 | 1,593 | 1.13× | Win |
| Github Events (prettified) | 2,149 | 2,291 | 0.94× | **Loss** |
| Google Maps Response (prettified) | 3,281 | 2,925 | 1.12× | Win |
| Instruments (minified) | 2,216 | 1,595 | 1.39× | Win |
| Instruments (prettified) | 3,322 | 2,591 | 1.28× | Win |
| Marine IK Reverse (minified) | 827 | 720 | 1.15× | Win |
| Marine IK Reverse (prettified) | 2,742 | 2,566 | 1.07× | Win |
| Marine IK (minified) | 818 | 714 | 1.15× | Win |
| Marine IK (prettified) | 2,709 | 2,474 | 1.10× | Win |
| Random (minified) | 1,490 | 1,448 | 1.03× | Win |
| Random (prettified) | 2,125 | 2,159 | 0.98× | **Loss** |
| Twitter (minified) | 1,755 | 1,911 | 0.92× | **Loss** |
| Twitter (prettified) | 2,207 | 2,418 | 0.91× | **Loss** |
| Apache Builds Small (minified) | 2,320 | 1,931 | 1.20× | Win |
| Canada Small (minified) | 881 | 762 | 1.16× | Win |
| Apache Builds Small (prettified) | 2,755 | 2,352 | 1.17× | Win |
| Canada Small (prettified) | 2,191 | 1,818 | 1.21× | Win |
| CitmCatalog Small (minified) | 1,811 | 1,372 | 1.32× | Win |
| CitmCatalog Small (prettified) | 2,891 | 2,338 | 1.24× | Win |
| Discord Small (minified) | 2,011 | 1,773 | 1.13× | Win |
| Discord Small (prettified) | 2,592 | 2,372 | 1.09× | Win |
| Github Events Small (minified) | 1,985 | 1,925 | 1.03× | Win |
| Google Maps Response Small (minified) | 1,805 | 1,479 | 1.22× | Win |
| Github Events Small (prettified) | 2,515 | 2,543 | 0.99× | **Loss** |
| Google Maps Response Small (prettified) | 3,251 | 2,910 | 1.12× | Win |
| Instruments Small (minified) | 2,097 | 1,590 | 1.32× | Win |
| Instruments Small (prettified) | 3,127 | 2,477 | 1.26× | Win |
| Marine IK Reverse Small (minified) | 835 | 695 | 1.20× | Win |
| Marine IK Reverse Small (prettified) | 2,810 | 2,479 | 1.13× | Win |
| Marine IK Small (minified) | 888 | 699 | 1.27× | Win |
| Marine IK Small (prettified) | 2,929 | 2,389 | 1.23× | Win |
| Random Small (minified) | 1,888 | 1,471 | 1.28× | Win |
| Random Small (prettified) | 2,667 | 2,273 | 1.17× | Win |
| Twitter Small (minified) | 1,899 | 2,042 | 0.93× | **Loss** |
| Twitter Small (prettified) | 2,362 | 2,546 | 0.93× | **Loss** |

#### Freshly allocated objects: partial reading and validation

| Platform / Compiler | Document | Jsonifier stage 1 + 2 (MiB/s) | simdjson On Demand (MiB/s) | Jsonifier ÷ simdjson | Verdict |
|---|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter (minified) | 7,159 | 3,178 | 2.25× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter (prettified) | 8,057 | 3,921 | 2.05× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 5,402 | 2,987 | 1.81× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 6,134 | 3,758 | 1.63× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter (minified) | 9,627 | 7,620 | 1.26× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter (prettified) | 10,335 | 8,653 | 1.19× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 7,093 | 6,119 | 1.16× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 8,040 | 7,322 | 1.10× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter (minified) | 9,244 | 7,602 | 1.22× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter (prettified) | 9,974 | 8,549 | 1.17× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 6,765 | 6,478 | 1.04× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 7,387 | 7,560 | 0.98× | Loss |

**Reused objects.**

| Platform / Compiler | Document | Jsonifier stage 1 + 2 (MiB/s) | simdjson On Demand (MiB/s) | Jsonifier ÷ simdjson | Verdict |
|---|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter (minified) | 7,689 | 3,258 | 2.36× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter (prettified) | 8,905 | 4,063 | 2.19× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 5,825 | 3,145 | 1.85× | Win |
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 6,591 | 3,983 | 1.65× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter (minified) | 9,961 | 7,684 | 1.30× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter (prettified) | 10,544 | 8,636 | 1.22× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 7,428 | 6,268 | 1.19× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 8,148 | 7,210 | 1.13× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter (minified) | 9,696 | 7,924 | 1.22× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter (prettified) | 9,978 | 8,594 | 1.16× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter Small (minified) | 7,115 | 6,560 | 1.08× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | Twitter Small (prettified) | 7,579 | 7,562 | 1.00× | Tie |

**Validation.**

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 2,858 | 2,403 | 1.19× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 3,786 | 2,487 | 1.52× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 2,846 | 2,311 | 1.23× | Win |

## 3. The single-pass path: `json_cursor` over raw text

The fused path is implemented as `json_cursor<parseOpts, read_buffer_ptr>`: a set of static navigation primitives over a raw `read_buffer_ptr` cursor, with the end pointer, the detected indentation and the string buffer held in a `parse_context` and the nesting depth passed down the call chain, walking the document exactly once. Several design decisions distinguish it:

**Compile-time key fusion.** For each reflected member, the expected token is baked into the binary at compile time as a fused literal. In minified known-order mode, an entire member header (leading comma, quoted key, and colon) collapses into a single constant:

```cpp
template<uint64_t index, typename literal_type> JSONIFIER_INLINE static constexpr auto makeMemberLiteralNew(const literal_type& keyLiteral) noexcept {
	if constexpr (index > 0) {
		return string_literal{ "," } + string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	} else {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	}
}
```

When the document arrives in the expected order, the overwhelmingly common case for machine-generated JSON, matching `,"name":` is one constant-length comparison, and the cursor jumps the entire header in a single add. No tokenizer, no tape, no per-character state machine.

**Adaptive out-of-order recovery.** When the known-order guess misses, the parser falls back to a compile-time hash map over the type's keys (`hash_map<value_type>::findIndex`), dispatches through a generated table, and, crucially, *learns*: a thread-local `antiHashStatesNew` array records which index actually matched at each slot, so a document stream with a consistently permuted key order pays the hash cost once and then rides the corrected fast path.

This is worth dwelling on, because key order is where iterative traversal models pay their hidden tax. simdjson's On Demand API resolves a field lookup by scanning forward through the object from the current cursor position; the project's own documentation (doc/basics.md, field-access guidance) instructs callers to request fields in the order they appear in the document for best performance. When a requested key is *not* next, the cursor scans and skips every intervening key/value pair to find it, and a subsequent request for a key that lies *behind* the cursor forces a wrap-around rescan of the object. The degenerate case is a caller requesting fields in an order that consistently mismatches the document: each lookup can traverse a large fraction of the object's raw bytes, so in the worst case an O(members) parse becomes an O(members²) crawl over structural positions, per object, per document. That is a bound, not a measurement: in this sweep reversed key order costs simdjson 43% of its throughput on minified Marine IK Reverse under MSVC (44% on the AVX-512 MSVC build of §2.8), but on the other four AVX2 and NEON builds it costs at most 3% and is sometimes faster than declared order (§2.4). The model has no memory; the millionth permuted document costs exactly what the first one did.

Jsonifier's failure mode for the same situation is: one hash lookup, one dispatch-table indirection, and a learned correction. The mismatch cost is paid once per key slot per thread, not once per object instance. A feed of a billion documents with keys in reversed order parses at effectively the same throughput as a feed in declared order, because after the first document the "expected order" *is* the observed order. The schema-directed model converts key order from a per-document runtime tax into a per-stream calibration.

**Depth-predicted indentation.** The non-minified specialization exploits the fact that pretty-printed JSON indents each line by a fixed unit times its nesting depth. At the root, `collectIndentSize` measures that unit once: the indent character (`wsChar`) and how many of it make one level (`indentSize`). After every `{`, `[` and `,`, `skipWhitespacePredicted` steps over the newline and predicts the next line's indentation as `context.indentSize * depth`. It then verifies the whole predicted span in one call to `spanIsIndent`, which works in three tiers on every architecture: a 16-byte vector loop compares the span against the broadcast indent character while more than 16 bytes remain, a single 8-byte SWAR step (one XOR against the broadcast character in a `uint64_t`) handles 9 to 16 remaining bytes, and a size-class switch with overlapping scalar loads resolves the last 8 or fewer, so no span length needs a byte loop. The tiers were chosen by A/B testing across compilers: a wider 32-byte loop and a remainder case that assembled a 128-bit vector from two 8-byte copies both cost MSVC and GCC measurably, while a pure 8-byte SWAR loop halved prettified Canada's throughput under MSVC because its long spans need the vector tier. Before a closing `}` or `]`, `skipWhitespacePredictedClose` makes the same prediction one level shallower, and after each key `collectObjectColon` matches `": "` as a single two-byte constant. If the span matches and the next byte is not whitespace, the cursor jumps the entire indentation at once. If the prediction misses, the parser falls back to `skipWhitespaceScalar`, a `whitespaceTable` lookup loop that advances one byte per iteration.

The result is a parser whose inner loop is dominated by wide constant comparisons and direct value materialization, with SIMD engaged surgically where it wins (the string parse loop, whose in-register UTF-8 validation §6 covers) rather than as a mandatory preprocessing pass.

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

The per-block bitmask algebra lives in small, composable functor structs. `cmp_eq_op` fans a broadcast comparison across the registers of a block and fuses the per-register movemasks into one `uint64_t` with compile-time shift amounts. The escape/quote/in-string state machine is `rope_detector`, a CRTP mixin over a plain `rope_block` of three masks:

```cpp
JSONIFIER_INLINE void next(const simd_array_t in01, const jsonifier_simd_int_t bsRegister, const jsonifier_simd_int_t quoteRegister) noexcept {
	const uint64_t escaped = nextEscapeAndTerminalCode(simd::cmp_eq_op::impl(in01, bsRegister));
	const uint64_t quotes  = (simd::cmp_eq_op::impl(in01, quoteRegister) & ~escaped);
	rope_block::escaped	   = escaped;
	rope_block::quotes	   = quotes;
	return quotes ? finishNext() : finishNextNoInString();
}
```

The escape logic is the classic odd-length-backslash-run computation with the standard fast exit: a block containing zero backslashes skips the arithmetic and just consumes the carried `nextIsEscaped` bit, the same short-circuit simdjson's `json_escape_scanner` ships by default. Jsonifier extends the principle one level up: the prefix-XOR (`clmul` on x86, a shift-XOR ladder on NEON) that turns the quote mask into an in-string range mask is itself conditional: `next` branches on the quote mask, and a quoteless block bypasses the multiply entirely, inheriting `prevInString` directly via `finishNextNoInString` (the NEON variant names the multiplying branch `finishNext`; on AVX it is `finishNext`). Since long stretches of numeric or minified structural data contain no quotes at all, entire regions of such documents never touch the carry-less multiplier.

Whitespace and operator classification use the same `shuffle`-against-lookup-table trick simdjson pioneered, expressed as `ws_collector` and `op_collector` over the block's register array. On NEON, where `movemask` doesn't exist, the collectors use the `vshrn_n_u16`-based 4-bit-per-lane narrowing (with `tzcnt >> 2` index correction in `postCmpTzcnt`) and, in the tuned NEON `op_collector`, a `vqtbl1q_u8` nibble-shuffle keyed on `(byte + 3) >> 4`; the reverse-bits/RBIT strategy is available as a compile-time switch where it profiles faster.

### 4.3 Pseudo-structural promotion

Scalar starts are promoted to structurals exactly as in the original algorithm (`followsNonquoteScalar` carries the cross-block bit), so the tape marks the first byte of every number, `true`/`false`/`null`, and string, giving stage 2 direct seek points to every value:

```cpp
JSONIFIER_INLINE uint64_t getStructurals(const simd_array_t in01, const jsonifier_simd_int_t opTable, const jsonifier_simd_int_t spaceMask,
	const jsonifier_simd_int_t whitespaceTableLocal) noexcept {
	const uint64_t whitespace  = simd::ws_collector::impl(in01, whitespaceTableLocal);
	const uint64_t op		   = simd::op_collector::impl(in01, opTable, spaceMask);
	const uint64_t scalar	   = ~(op | whitespace | simd::rope_detector<rope_block>::quotes);
	const uint64_t follows	   = simd::rope_detector<rope_block>::followsNonquoteScalar(scalar);
	const uint64_t scalarStart = scalar & ~follows;
	return op | simd::rope_detector<rope_block>::quotes | scalarStart;
}
```

Note the overload pair: the minified variant omits the whitespace collector entirely: an entire classification lane deleted at compile time when the caller declares the input minified. This is the same philosophy as the compiler-specific step constants: every fact known before runtime is burned into the instruction stream.

### 4.4 The drain architecture: bits → indices

Extraction, converting each 64-bit structural mask into byte offsets on the tape, is where naive implementations serialize hard, because the classic loop (`tzcnt`, store, `blsr`, repeat) is a loop-carried dependency chain of length popcount.

Jsonifier's answer differs by ISA.

**AVX-512: fully vectorized drain.** With `VBMI2` available, the bitmask never enters a scalar loop at all. `_mm512_maskz_compress_epi8` compresses a constant 0..63 byte ramp under the structural mask, producing the set-bit positions as packed bytes; four `cvtepu8_epi32` widenings plus a broadcast base-add stream up to 64 indices to the tape in a handful of instructions:

```cpp
const __m512i indexes			= _mm512_maskz_compress_epi8(bits,
			  _mm512_set_epi32(0x3f3e3d3c, 0x3b3a3938, 0x37363534, 0x33323130, 0x2f2e2d2c, 0x2b2a2928, 0x27262524, 0x23222120, 0x1f1e1d1c, 0x1b1a1918, 0x17161514, 0x13121110,
				  0x0f0e0d0c, 0x0b0a0908, 0x07060504, 0x03020100));
const __m512i startIndexLocal = _mm512_set1_epi32(base);
__m512i t0					  = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(indexes));
_mm512_storeu_si512(tape, _mm512_add_epi32(t0, startIndexLocal));
```

The widening cascade is guarded by the lane's precomputed popcount (`count > 16`, `> 32`, `> 48`), so sparse blocks pay for one store, not four. simdjson employs the same family of trick: its generic indexer exposes a `CUSTOM_BIT_INDEXER` hook, and the Icelake kernel fills it with its own `VBMI2` compress-based extractor. On this ISA the two libraries again share the inner mechanism, and the performance separation comes from the surrounding step architecture (§4.1, §4.4 drain scheduling below) rather than the extraction primitive.

**AVX2/AVX/NEON: the folded stepped drain.** Without byte-compress, extraction must use the tzcnt chain, but the chain's *structure* is still a compile-time decision. `write_indices_functor` emits one extract-advance pair per index; `write_indices_stepped_functor` groups them into unconditional bursts of `simdTapeStep` writes:

```cpp
template<auto...> struct write_indices_functor {
	using size_type = uint64_t;

	template<uint64_t index> JSONIFIER_INLINE static void impl(size_type base, size_type& bits, write_structural_index_ptr tape) noexcept {
		tape[static_cast<uint64_t>(tag<index>{})] = simd::tape_writer_op::extractIndex(base, bits);
		bits									  = simd::tape_writer_op::advance(bits);
	}
};

template<uint64_t step> struct write_indices_stepped_functor {
	using size_type = uint64_t;
	template<uint64_t index> JSONIFIER_INLINE static bool impl(size_type base, size_type& bits, write_structural_index_ptr tape, uint64_t cnt) noexcept {
		if constexpr (index > 0) {
			if ((index < cnt)) [[unlikely]] {
				functor_runner<write_indices_functor, make_integer_sequence<step>>::impl(base, bits, tape + index);
				return true;
			} else {
				return false;
			}
		} else {
			functor_runner<write_indices_functor, make_integer_sequence<step>>::impl(base, bits, tape + index);
			return true;
		}
	}
};
```

The `functor_runner`'s `implAnd` expands a stepped range sequence `<0, 64, simdTapeStep>` through an `&&`-fold: each group writes `simdTapeStep` indices *unconditionally* (over-writing garbage past the true count is harmless, since the tape cursor only advances by the real popcount), and the fold short-circuits the moment a group's start index reaches the count. One predictable branch per `simdTapeStep` extractions instead of one per extraction.

Credit where due: simdjson's current generic `bit_indexer` implements the same stepped-burst pattern (`write_indexes_stepped<START, END, STEP>` via recursive template expansion, unconditional bursts, `simdjson_unlikely` short-circuit checks at each group boundary), with the burst size exposed as a build macro (`SIMDJSON_STRUCTURAL_INDEXER_STEP`, default 4). The two libraries have converged on the extraction inner loop itself. The divergences are in everything around it:

- **Coverage.** simdjson's stepped expansion runs to a fixed `STEP_UNTIL` of 24 set bits and falls back to a plain scalar loop for denser blocks; Jsonifier's fold covers the full 0..64 range at the same stride.
- **Tuning axis.** simdjson's STEP is one global knob; Jsonifier's `simdTapeStep` is swept and pinned per (ISA × compiler) cell, jointly with `simdBlocksPerStep`, because the two constants interact. (§4.1).
- **Drain scheduling.** This is the structural difference. simdjson pipelines at a depth of one block: each `next()` call drains the *previous* block's structurals while the current block is being classified. Jsonifier defers draining for an entire step: up to eight masks and their popcounts are materialized in `bitsArr`/`cntsArr` before `add_tape_values` drains them back-to-back, each lane's tape destination precomputed from the popcount prefix. One independent tzcnt chain per block (four or eight, per §4.1) with no interleaved classification dependencies, handed to the out-of-order core as one batch.

Above the per-lane drain sits the same fold pattern at block scope. `add_tape_values` drains all blocks of a step, threading the running tape offset through a fold over the lane indices:

```cpp
JSONIFIER_INLINE static void impl(const array<uint64_t, blocksPerStep>& bitsArr, const array<uint64_t, blocksPerStep>& cnts, write_structural_index_ptr tape,
	size_type strIdx) noexcept {
	uint64_t offset = 0;
	(((drainLane<indices>(bitsArr, cnts, tape + offset, strIdx)), offset += cnts[tag<indices>{}]), ...);
}
```

Because per-block popcounts were captured during classification (`cntsArr[I]`), the drains of successive blocks have no data dependence on each other's tzcnt chains; each lane knows its destination offset up front. The classification of the step's later blocks and the drain of block *N* are independent instruction streams the scheduler is free to interleave.

## 5. Stage 2: the tape-driven iterator

Stage 2 is not a separate parser; it is a *specialization* of the same `json_cursor` interface over `write_structural_index_ptr` instead of `read_buffer_ptr`. The reflection-driven parse machinery (`parse_impl`, the dispatch tables, the anti-hash learning) is written once against the cursor interface: `cursor_t<options, context_type>` picks the specialization from the context's `iterator_type`, and the `json_cursor<parseOpts, write_structural_index_ptr>` specialization supplies the token-navigation primitives:

```cpp
template<typename context_type> JSONIFIER_INLINE static bool skipValue(write_structural_index_ptr& iter, context_type& context) noexcept {
	if (iter >= context.endIter) [[unlikely]] {
		return reject<parse_statuses::unexpected_end_of_input>(iter, context);
	}
	const char first = static_cast<char>(*valuePtr(iter, context));
	if (first == '{' || first == '[') {
		int64_t depth{};
		while (iter < context.endIter) {
			depth += nestingDeltaTable[static_cast<uint64_t>(context.stringRoot[*iter])];
			++iter;
			if (depth == 0) {
				return true;
			}
		}
		return reject<parse_statuses::unexpected_string_end>(iter, context);
	}
	++iter;
	return true;
}
```

`nestingDeltaTable` maps `{` and `[` to +1, `}` and `]` to −1 and every other byte to 0, so the loop needs one table load and one add per tape entry and a single branch on the running depth.

This is the payoff that justifies the tape for partial reading: skipping an unwanted value is `++iter`. Skipping an entire unwanted subtree touches only its structural characters, one indexed byte load per structural entry, and never the bytes in between. `skipString` is a single increment, because stage 1 already resolved every escape sequence's effect on string extent. In the raw-pointer cursor, by contrast, skipping a string means re-scanning it for an unescaped closing quote (`skipStringImpl`'s memchr-and-check-backslash-parity loop), and skipping a container means walking every byte.

The asymmetry defines the routing rule. When the caller wants *every* value (full-document parse into a reflected type), skips are rare and the tape is overhead. When the caller wants a *few* values from a large document (partial reading), or wants only the structure itself (prettify/minify, where the transformation is literally "copy bytes, adjusting whitespace at structural positions"), skips dominate and the tape converts O(bytes) navigation into O(structurals).

The same routing logic appears in stage 1's own entry point: `reset<minified>` selects between the whitespace-aware and whitespace-free classification pipelines, and the tail-block handling pads with `0x20`, indexes the pad, then retroactively pops any tape entries pointing past the true document length: branchless main loop, exact tape.

## 6. Distributed UTF-8 validation

Let's be precise about what simdjson does, because it is also an in-register scheme: `json_structural_indexer::next` feeds every 64-byte block into `utf8_checker::check_next_input` using the very registers the classifier just loaded. Validation is fused into stage 1, costs no extra pass over memory, and covers the entire input. (The standalone `generic_validate_utf8` exists too, for the buffer-validation API.) On Demand then additionally defers some string-level checks to traversal.

So the distinction is not "in-register versus dedicated pass"; both libraries validate in registers already in flight. The distinction is **scope and location**:

- **simdjson** validates *all input bytes*, in *stage 1*. Elegant and total, but it means the range checker runs over structural characters, whitespace, numbers, and literals, bytes that a JSON parser's own grammar already constrains to ASCII. For a document that is 70% non-string content, 70% of the validation work confirms what token matching would prove for free.
- **Jsonifier** validates *string bytes only*, in the *string parse loop*. Everything outside strings is implicitly ASCII-constrained: structural characters are matched literally, numbers pass through a digit-table parser, `true`/`false`/`null` are compared as packed integer constants; any non-ASCII byte in those positions is a parse error by construction, no range checker required. The only place arbitrary bytes can legally appear is inside strings, and that is exactly, and only, where `utf8_register_validator` runs.

One qualifier bounds the claim: simdjson's checker has an ASCII fast path, so on ASCII-heavy input its whole-buffer cost is roughly one reduction and one test per block. The scope distinction survives it, since Jsonifier runs no validation instructions at all over non-string bytes.

Jsonifier ships the same range-based algorithm simdjson uses (the `byte1High`/`byte1Low`/`byte2High` nibble-lookup classifier with the `carry`/`tooShort`/`tooLong`/`surrogate` error-bit algebra) in two deployments. The first, the standalone `validateUtf8` built on `utf8_checker`, is the conventional block validator, with the same ASCII fast path (`orAll` the block's registers, one test, skip the multibyte machinery). The second is the distributed one:

```cpp
if (delimiters == static_cast<integer_type>(0)) {
	validator.checkRegister(simdValue);
	string1Start += bytesProcessed;
	string2 += bytesProcessed;
	continue;
}
```

The validator carries `prevInput`/`incompleteRegister` across registers exactly as the block checker carries them across blocks, and `checkPartial` handles the sub-register tail at each quote or backslash boundary by padding with `0x20` (an innocuous ASCII byte), so multi-byte sequences spanning register boundaries are still caught, and a string ending mid-sequence trips the incomplete carry. Because the string parse loop cascades through progressively narrower SIMD widths, the carry additionally survives width transitions through a compact three-byte `utf8_validation_state` flushed at each width's loop exit and reseeded into the next width's validator. The position-dependent thresholds (last byte ≥ 0xC0, second-to-last ≥ 0xE0, third-to-last ≥ 0xF0) reconstruct exactly the incomplete carry the register-resident validator would have held. The companion paper *Batched Drain, Fused Scan* [3] covers this mechanism in full in its §6.1.

The consequence differs by path. On simdjson's architecture, validation work is proportional to *input bytes*: every block, string or not, at minimum passes through the checker's ASCII test, and any block containing non-ASCII runs the full multibyte carry chain. On Jsonifier's, validation work is proportional to *string bytes*, and on the single-pass full-document path it rides registers the unescaper already loaded, so it never adds a memory pass and never touches non-string content at all. A document that is mostly numbers, structure, and whitespace validates nearly for free; the grammar itself is the validator for everything the range checker skips. There is also a timing difference: simdjson's stage-1 fusion produces its verdict at `check_eof`, after the whole input is scanned; Jsonifier's distributed scheme delivers a strict per-string verdict at each string's closing quote, so an invalid byte fails the parse at the value that contains it. It is always on: there is no option to disable it, because its cost is already confined to string bytes the parser was loading anyway.

## 7. Where the two libraries stand

| Dimension | simdjson | Jsonifier |
|---|---|---|
| Stage-1 usage | Unconditional, all documents | Partial reading, prettify, minify only (benchmarks may force it for comparability; see §2.1) |
| Full-document parse | Stage 1 + On Demand traversal | Single fused pass, schema-directed; faster than its own two-stage path, freshly allocated, on 109 of 110 minified documents and 84 of 110 prettified ones (50 of 66 on x86, 34 of 44 on the M2 Pro); the tape keeps the Marine IK family on x86 (see §2.2) |
| Target of stage 2 | DOM / lazy generic values | Reflected concrete types via shared cursor interface |
| Out-of-order keys | Forward scan + wrap-around rescan per lookup, per object; no memory across documents | One hash fallback, then learned per-slot order correction (thread-local, per stream) |
| Schema knowledge (known-type workloads) | Exists in caller's traversal code, invisible to the library | Declared once via reflection, consumed by the architecture |
| Step size | 128 bytes (two 64-byte blocks), pipelined one block deep | 256–512 bytes, per-(ISA × compiler) constant |
| Bit extraction | Stepped tzcnt bursts (global STEP macro, scalar tail past 24 bits); VBMI2 compress on Icelake | Same primitives, but full-range folded bursts with per-toolchain-swept stride |
| Drain scheduling | Previous block drained during current block's classification | Whole-step deferred batch drain, lane offsets precomputed from popcounts |
| Escape short-circuit | Yes (zero-backslash fast exit) | Yes (same) |
| In-string prefix-XOR | Computed every block | Skipped for quoteless blocks |
| UTF-8 validation | In-register, fused into stage 1, over all input bytes (ASCII fast path per block); verdict at EOF | In-register, fused into string parsing, over string bytes only, carried across the width cascade; verdict per string |
| Specialization axis | Runtime CPU dispatch through virtual functions (core/DOM API); On Demand mostly fixed at compile time | One ISA tier per build, chosen at configure time; no virtual calls and no runtime dispatch, so everything is compile-time (Cathedral Architecture) |

The last row is the root of every other difference. simdjson's core API can ship one x86 binary that picks its instruction set at run time; Jsonifier deliberately does not. Its founding constraint is that apart from the data, nothing is decided at run time. The schema, the compiler, the parse options and the instruction-set tier are all known at build time, so every routing decision in this paper (tape or no tape, whitespace lane or not, 2, 4 or 8 blocks, tape step of 2 or 4) is still resolved before the first byte is read.

The tier is chosen when CMake configures the project, by a detector run on the build machine or from `JSONIFIER_CPU_INSTRUCTIONS` (and capped with `JSONIFIER_SIMD_TIER`), and the whole library is compiled once for it, so every call is a direct, inlinable call with no per-call check. simdjson dispatches its core and DOM API through virtual functions per ISA, while its On Demand front end is mostly fixed at compile time. Jsonifier keeps one tier per build because per-function target attributes do not reach force-inlined callables passed into standard-library templates such as `resize_and_overwrite`, which GCC and Clang then reject. The cost is portability: a binary for mixed hardware is configured for the lowest tier it must support.

## 8. Conclusion

The two-stage model is a genuinely great algorithm. Jsonifier's stage 1 is an unapologetic descendant of Langdale and Lemire's design, and credits it in source. The contribution here is architectural discipline about *when* to run it. A structural tape is an index, and indexes are worth building exactly when you will not read the whole book. Jsonifier builds it for partial reads and structural transforms, skips it for full parses, validates UTF-8 in the registers it was already holding, and lets the compiler specialize every remaining decision down to per-toolchain loop geometry. With both paths in one binary, the fused path wins 186 of the 220 freshly allocated corpus tests: 107 of 110 minified documents and 79 of 110 prettified ones, with 9 ties, while the two-stage path's 25 wins sit mostly in the float- and number-heavy Marine IK, Canada and CitmCatalog documents on x86 and in prettified documents on the M2 Pro. The fused path alone beats simdjson On Demand on 244 of 245 tests in both runs (the other is a tie freshly allocated and a loss reused), the stage-1 + reflection path beats simdjson's reflection reader on 64 of 88 freshly allocated and 73 of 88 reused, and on partial reading Jsonifier wins 38 of 40 and loses 1. On the three AVX-512 builds the faster path beats simdjson On Demand on 145 of 147 tests freshly allocated and 146 reused, with no losses, and its stage-1 + reflection path beats simdjson's reflection reader on 35 of 44 in both runs. The benchmarks are the receipts.

---

*Jsonifier is MIT-licensed and available at github.com/nihilai-collective/Jsonifier [4]. Benchmark methodology and full sweep data: github.com/nihilai-collective/Json-Performance [5].*

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson. https://github.com/simdjson/simdjson (commit 6584ccc9c).
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
