# Two Stages, On Demand: The Stage-1 + Stage-2 Architecture in Jsonifier

*[Nihilai Collective](https://nihilai-collective.net)*  
*Jsonifier, January 2027*  

---

## Abstract

This paper is about the divergences between the stage-1 + stage-2 JSON parsing pipeline that was created in 2019 [1] by simdjson, and Jsonifier's "fused" pipeline. Jsonifier treats the stage-1 + stage-2 pipeline as one possibly superior regime, in certain cases, while asserting that the fused, or scalar structural iteration, pipeline is often superior in other contexts.

With both pipelines compiled into one binary, the fused one wins 212 of 240 full parses on five AVX2 and NEON builds, and 241 of 288 on six AVX-512 builds. When only some of the members are read, it wins 137 of 144 tests on AVX2, 61 of 96 on NEON and 186 of 288 on AVX-512. The two-stage pipeline does best on prettified, number-heavy documents on x86. The companion paper *Batched Drain, Fused Scan* [3] covers stage 1 itself.

---

## 1. Background: the canonical two-stage model

In simdjson [1, 2], stage-1 operates on the entire JSON document to identify structural characters, as a collection of offsets into the original string. Stage-2 then walks over these offsets, and where requested, converts the string data into concrete data structures.

The downside is that you wind up touching the memory location of every single byte of the values you parse twice - once when finding the structural characters, and again while validating/parsing into the final data structures.

## 2. The Jsonifier position: pay for the tape only when the tape pays for you

What our parser does when encountering the next key is look for the constexpr-defined pointer-to-data-member, by either checking against the next expected member, when using `knownOrder`, or by running a hashmap search for that member's index. We decided to try parsing this way when we saw that the benchmarks ran faster using this "direct-to-memory" location method, after discovering it in the Glaze library [6] and experimenting with it.

Jsonifier typically defaults to the fused path, unless you specify `partialRead == true` in the `parse_options`, in which case it runs the two-stage path.

It seems to be that running the tape/two-stage method, when parsing in a schema-aware context, is more efficient for parsing some prettified, number-heavy documents, primarily on x86 architectures.

### 2.1 Method: both paths in one binary

We put both paths in one binary so we could get measurements from within the same environment, to maximize consistency. They run back to back on each test, along with simdjson and Glaze, and the only difference between the two calls is `partialRead`.

We wanted to test for both new and reused objects, because we wanted to ensure that we were as performant as possible in as many reasonably realistic parsing contexts as there are. The same goes for the small copies of each document. With new ("freshly allocated") objects, the time includes allocating and freeing the memory. Reused objects are cleared off the clock and keep their capacity, so that only the parsing is timed.

A number of epochs are run, where the number of measured iterations per epoch is doubled until it either hits the maximum number of iterations or the max time duration. The one with the lowest RSE (relative standard error) plus mean shift from the previous epoch is then sampled from this collection of epochs, and it only counts as converged if both RSE and mean convergence hit a desired value. Then Welch's t-test is used to determine whether or not this test was a tie between two or more contenders. Results that did not converge still count in the rankings, and are marked n/c in the tables. Most of those are on the M1.

The setup for §2.2 to §2.7:

- **Sweep:** [Json-Performance](https://github.com/nihilai-collective/Json-Performance) [5], January 1, 2027.
- **Versions:** Jsonifier [951e1d3](https://github.com/nihilai-collective/jsonifier/commit/951e1d3), simdjson [e148475](https://github.com/simdjson/simdjson/commit/e14847559), Glaze [5f35c55](https://github.com/stephenberry/glaze/commit/5f35c55c) and BenchmarkSuite [55f39cf](https://github.com/nihilai-collective/benchmarksuite/commit/55f39cf).
- **Machines:** an i9-14900KF for Windows and Linux, and a virtualized Apple M1 on CI for macOS. §2.8 lists the AVX-512 ones, which also ran on CI.
- **Tests:** twelve JSON documents, minified and prettified, "Small" copies of each (at most 5 KiB minified), and five POD-type tests (arrays of only Bool, Double, Int64, String or Uint64). That makes 53 tests with new objects, and 49 with reused ones, which only keep String of the POD types. The partial-reading (§2.6) and validation (§2.7) tests are separate.
- **Rules:** on full parses, every library parses fully into the target data structures and validates UTF-8. Every library gets the keys in document order, and reuses its parser.
- **Limits:** epochs start at 100 iterations, and stop at 5 seconds or 100,000 iterations. A result converges with an RSE below 5% and a mean shift below 2.5%. A tie is p ≥ 0.05, two-sided, between the two libraries or paths that a column names.
- **Names in the sweep:** "jsonifier" is the fused path, "jsonifier (two-stage)" is the two-stage path, and "simdjson (ondemand)" is what we compare against, unless a section says otherwise. The two-stage path is not registered on the five POD-type tests.

### 2.2 Fused against two-stage

Ranked head to head on the 240 corpus tests, the fused path wins 212, 6 are statistical ties, and the two-stage path wins 22:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 42 | 1 | 5 | 48 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 35 | 3 | 10 | 17 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 45 | 2 | 1 | 26 of 48 |
| **Aggregate** | **212** | **6** | **22** | **187 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 12 / 0 / 0 | 24 / 0 / 0 | 21 / 1 / 2 |
| Prettified corpus documents | 9 / 0 / 3 | 22 / 0 / 2 | 20 / 1 / 3 |
| Small minified documents | 12 / 0 / 0 | 24 / 0 / 0 | 21 / 1 / 2 |
| Small prettified documents | 9 / 1 / 2 | 20 / 0 / 4 | 18 / 2 / 4 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 53 / 0 / 0 | 53 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 53 / 0 / 0 | 50 / 1 / 2 |
| macOS / Clang 23.1 (Apple M1, NEON) | 51 / 1 / 1 | 51 / 1 / 1 |
| **Aggregate** | **263 / 1 / 1** | **260 / 2 / 3** |

**Reused objects.** With the target object held across iterations:

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 41 | 0 | 7 | 47 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 36 | 11 | 1 | 13 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 41 | 7 | 0 | 28 of 48 |
| **Aggregate** | **208** | **18** | **14** | **184 of 240** |

Split by input shape (fused / tie / two-stage):

| Input shape | Windows / MSVC | Linux (Clang + GCC) | macOS (GCC + Clang) |
|---|---|---|---|
| Minified corpus documents | 12 / 0 / 0 | 24 / 0 / 0 | 19 / 5 / 0 |
| Prettified corpus documents | 9 / 0 / 3 | 22 / 0 / 2 | 16 / 8 / 0 |
| Small minified documents | 11 / 0 / 1 | 24 / 0 / 0 | 22 / 2 / 0 |
| Small prettified documents | 9 / 0 / 3 | 20 / 0 / 4 | 20 / 3 / 1 |

Against simdjson, counting a test for Jsonifier by the verdict of whichever of its two paths has the higher throughput against simdjson On Demand:

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 49 / 0 / 0 | 48 / 0 / 1 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 49 / 0 / 0 | 49 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 47 / 2 / 0 | 47 / 2 / 0 |
| macOS / Clang 23.1 (Apple M1, NEON) | 49 / 0 / 0 | 49 / 0 / 0 |
| **Aggregate** | **243 / 2 / 0** | **242 / 2 / 1** |

### 2.3 Per-test results

Throughput is in MiB/s. "Faster Jsonifier path" is the Welch's t-test verdict between the two Jsonifier paths, "Best Jsonifier path vs simdjson" is the verdict for whichever of the two has the higher throughput. Ratios here and in §2.4 are computed from unrounded throughput, so one recomputed from the rounded columns can differ in the last digit.

#### Freshly allocated objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,978 | n/a | 433 | n/a | n/a | Win |
| Double (POD) | 747 | n/a | 401 | n/a | n/a | Win |
| Int64 (POD) | 715 | n/a | 252 | n/a | n/a | Win |
| String (POD) | 1,087 | n/a | 892 | n/a | n/a | Win |
| Uint64 (POD) | 740 | n/a | 255 | n/a | n/a | Win |
| Apache Builds (minified) | 1,073 | 883 | 783 | 1.22× | Fused | Win |
| Apache Builds (prettified) | 1,314 | 1,087 | 1,006 | 1.21× | Fused | Win |
| Canada (minified) | 669 | 651 | 444 | 1.03× | Fused | Win |
| Canada (prettified) | 1,475 | 1,488 | 1,020 | 0.99× | Two-stage | Win |
| CitmCatalog (minified) | 1,607 | 1,199 | 621 | 1.34× | Fused | Win |
| CitmCatalog (prettified) | 2,693 | 2,524 | 1,355 | 1.07× | Fused | Win |
| Discord (minified) | 1,417 | 1,073 | 754 | 1.32× | Fused | Win |
| Discord (prettified) | 1,708 | 1,482 | 1,114 | 1.15× | Fused | Win |
| Github Events (minified) | 1,152 | 991 | 713 | 1.16× | Fused | Win |
| Github Events (prettified) | 1,273 | 1,139 | 859 | 1.12× | Fused | Win |
| Google Maps Response (minified) | 1,648 | 1,168 | 556 | 1.41× | Fused | Win |
| Google Maps Response (prettified) | 2,656 | 2,192 | 1,130 | 1.21× | Fused | Win |
| Instruments (minified) | 2,263 | 1,437 | 867 | 1.57× | Fused | Win |
| Instruments (prettified) | 2,780 | 2,307 | 1,436 | 1.21× | Fused | Win |
| Marine IK (minified) | 687 | 590 | 373 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,868 | 2,065 | 1,334 | 0.90× | Two-stage | Win |
| Mesh (minified) | 1,265 | 1,075 | 894 | 1.18× | Fused | Win |
| Mesh (prettified) | 1,440 | 1,715 | 1,402 | 0.84× | Two-stage | Win |
| Semantic Scholar (minified) | 899 | 758 | 683 | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 979 | 884 | 807 | 1.11× | Fused | Win |
| Twitter (minified) | 1,465 | 1,144 | 930 | 1.28× | Fused | Win |
| Twitter (prettified) | 1,650 | 1,496 | 1,200 | 1.10× | Fused | Win |
| Update Center (minified) | 770 | 656 | 587 | 1.17× | Fused | Win |
| Update Center (prettified) | 956 | 846 | 776 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 1,660 | 1,307 | 900 | 1.27× | Fused | Win |
| Apache Builds Small (prettified) | 1,789 | 1,552 | 1,133 | 1.15× | Fused | Win |
| Canada Small (minified) | 632 | 621 | 380 | 1.02× | Fused | Win |
| Canada Small (prettified) | 1,361 | 1,360 | 868 | 1.00× | Tie | Win |
| CitmCatalog Small (minified) | 916 | 744 | 542 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 1,371 | 1,307 | 954 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,340 | 1,035 | 734 | 1.29× | Fused | Win |
| Discord Small (prettified) | 1,563 | 1,354 | 987 | 1.15× | Fused | Win |
| Github Events Small (minified) | 1,312 | 1,035 | 738 | 1.27× | Fused | Win |
| Github Events Small (prettified) | 1,397 | 1,225 | 942 | 1.14× | Fused | Win |
| Google Maps Response Small (minified) | 1,574 | 1,119 | 583 | 1.41× | Fused | Win |
| Google Maps Response Small (prettified) | 2,581 | 2,104 | 1,150 | 1.23× | Fused | Win |
| Instruments Small (minified) | 2,379 | 1,484 | 908 | 1.60× | Fused | Win |
| Instruments Small (prettified) | 2,831 | 2,347 | 1,442 | 1.21× | Fused | Win |
| Marine IK Small (minified) | 558 | 457 | 324 | 1.22× | Fused | Win |
| Marine IK Small (prettified) | 1,531 | 1,690 | 1,202 | 0.91× | Two-stage | Win |
| Mesh Small (minified) | 710 | 664 | 359 | 1.07× | Fused | Win |
| Mesh Small (prettified) | 1,005 | 1,120 | 627 | 0.90× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,721 | 1,375 | 982 | 1.25× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,831 | 1,540 | 1,199 | 1.19× | Fused | Win |
| Twitter Small (minified) | 1,983 | 1,444 | 1,379 | 1.37× | Fused | Win |
| Twitter Small (prettified) | 1,936 | 1,785 | 1,869 | 1.08× | Fused | Win |
| Update Center Small (minified) | 1,481 | 1,287 | 1,228 | 1.15× | Fused | Win |
| Update Center Small (prettified) | 1,714 | 1,474 | 1,475 | 1.16× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 2,807 | n/a | 583 | n/a | n/a | Win |
| Double (POD) | 884 | n/a | 506 | n/a | n/a | Win |
| Int64 (POD) | 763 | n/a | 298 | n/a | n/a | Win |
| String (POD) | 1,842 | n/a | 1,555 | n/a | n/a | Win |
| Uint64 (POD) | 802 | n/a | 305 | n/a | n/a | Win |
| Apache Builds (minified) | 1,609 | 1,322 | 1,386 | 1.22× | Fused | Win |
| Apache Builds (prettified) | 1,958 | 1,563 | 1,797 | 1.25× | Fused | Win |
| Canada (minified) | 1,057 | 970 | 834 | 1.09× | Fused | Win |
| Canada (prettified) | 2,196 | 2,082 | 1,893 | 1.05× | Fused | Win |
| CitmCatalog (minified) | 2,087 | 1,601 | 1,339 | 1.30× | Fused | Win |
| CitmCatalog (prettified) | 3,624 | 3,263 | 2,811 | 1.11× | Fused | Win |
| Discord (minified) | 2,441 | 1,775 | 1,497 | 1.38× | Fused | Win |
| Discord (prettified) | 3,029 | 2,373 | 2,160 | 1.28× | Fused | Win |
| Github Events (minified) | 1,858 | 1,729 | 1,779 | 1.07× | Fused | Win |
| Github Events (prettified) | 2,426 | 1,998 | 2,105 | 1.21× | Fused | Win |
| Google Maps Response (minified) | 2,729 | 1,698 | 1,340 | 1.61× | Fused | Win |
| Google Maps Response (prettified) | 4,006 | 2,919 | 2,697 | 1.37× | Fused | Win |
| Instruments (minified) | 2,499 | 2,075 | 1,784 | 1.20× | Fused | Win |
| Instruments (prettified) | 3,676 | 3,105 | 2,846 | 1.18× | Fused | Win |
| Marine IK (minified) | 863 | 746 | 640 | 1.16× | Fused | Win |
| Marine IK (prettified) | 2,540 | 2,627 | 2,328 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,645 | 1,368 | 1,196 | 1.20× | Fused | Win |
| Mesh (prettified) | 2,222 | 2,171 | 1,900 | 1.02× | Fused | Win |
| Semantic Scholar (minified) | 1,605 | 1,355 | 1,325 | 1.18× | Fused | Win |
| Semantic Scholar (prettified) | 1,975 | 1,542 | 1,560 | 1.28× | Fused | Win |
| Twitter (minified) | 2,089 | 1,726 | 1,699 | 1.21× | Fused | Win |
| Twitter (prettified) | 2,660 | 2,148 | 2,218 | 1.24× | Fused | Win |
| Update Center (minified) | 1,292 | 948 | 924 | 1.36× | Fused | Win |
| Update Center (prettified) | 1,529 | 1,167 | 1,198 | 1.31× | Fused | Win |
| Apache Builds Small (minified) | 3,077 | 2,048 | 1,848 | 1.50× | Fused | Win |
| Apache Builds Small (prettified) | 3,255 | 2,338 | 2,338 | 1.39× | Fused | Win |
| Canada Small (minified) | 1,055 | 968 | 789 | 1.09× | Fused | Win |
| Canada Small (prettified) | 2,184 | 2,111 | 1,841 | 1.03× | Fused | Win |
| CitmCatalog Small (minified) | 1,595 | 1,368 | 1,204 | 1.17× | Fused | Win |
| CitmCatalog Small (prettified) | 2,545 | 2,250 | 2,104 | 1.13× | Fused | Win |
| Discord Small (minified) | 2,231 | 1,720 | 1,485 | 1.30× | Fused | Win |
| Discord Small (prettified) | 2,677 | 2,191 | 1,991 | 1.22× | Fused | Win |
| Github Events Small (minified) | 2,299 | 1,789 | 1,811 | 1.29× | Fused | Win |
| Github Events Small (prettified) | 2,632 | 2,007 | 2,153 | 1.31× | Fused | Win |
| Google Maps Response Small (minified) | 2,574 | 1,640 | 1,334 | 1.57× | Fused | Win |
| Google Maps Response Small (prettified) | 3,943 | 2,858 | 2,646 | 1.38× | Fused | Win |
| Instruments Small (minified) | 2,553 | 2,041 | 1,610 | 1.25× | Fused | Win |
| Instruments Small (prettified) | 3,704 | 3,094 | 2,609 | 1.20× | Fused | Win |
| Marine IK Small (minified) | 980 | 837 | 597 | 1.17× | Fused | Win |
| Marine IK Small (prettified) | 2,483 | 2,986 | 2,199 | 0.83× | Two-stage | Win |
| Mesh Small (minified) | 1,103 | 1,022 | 770 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 1,639 | 1,689 | 1,323 | 0.97× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,782 | 2,130 | 1,907 | 1.31× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,344 | 2,517 | 2,327 | 1.33× | Fused | Win |
| Twitter Small (minified) | 2,964 | 2,365 | 2,269 | 1.25× | Fused | Win |
| Twitter Small (prettified) | 3,599 | 2,803 | 2,871 | 1.28× | Fused | Win |
| Update Center Small (minified) | 3,806 | 2,489 | 2,771 | 1.53× | Fused | Win |
| Update Center Small (prettified) | 3,957 | 2,626 | 3,206 | 1.51× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,642 | n/a | 563 | n/a | n/a | Win |
| Double (POD) | 869 | n/a | 506 | n/a | n/a | Win |
| Int64 (POD) | 981 | n/a | 311 | n/a | n/a | Win |
| String (POD) | 1,772 | n/a | 1,516 | n/a | n/a | Win |
| Uint64 (POD) | 992 | n/a | 305 | n/a | n/a | Win |
| Apache Builds (minified) | 1,806 | 1,382 | 1,305 | 1.31× | Fused | Win |
| Apache Builds (prettified) | 1,982 | 1,517 | 1,632 | 1.31× | Fused | Win |
| Canada (minified) | 1,084 | 988 | 882 | 1.10× | Fused | Win |
| Canada (prettified) | 2,253 | 2,158 | 1,974 | 1.04× | Fused | Win |
| CitmCatalog (minified) | 2,535 | 1,853 | 1,419 | 1.37× | Fused | Win |
| CitmCatalog (prettified) | 4,277 | 3,717 | 2,979 | 1.15× | Fused | Win |
| Discord (minified) | 2,728 | 1,885 | 1,472 | 1.45× | Fused | Win |
| Discord (prettified) | 3,317 | 2,654 | 2,137 | 1.25× | Fused | Win |
| Github Events (minified) | 2,238 | 1,730 | 1,677 | 1.29× | Fused | Win |
| Github Events (prettified) | 2,428 | 1,948 | 2,023 | 1.25× | Fused | Win |
| Google Maps Response (minified) | 3,118 | 1,818 | 1,285 | 1.72× | Fused | Win |
| Google Maps Response (prettified) | 4,492 | 3,208 | 2,537 | 1.40× | Fused | Win |
| Instruments (minified) | 2,942 | 2,292 | 1,638 | 1.28× | Fused | Win |
| Instruments (prettified) | 4,069 | 3,479 | 2,596 | 1.17× | Fused | Win |
| Marine IK (minified) | 905 | 747 | 633 | 1.21× | Fused | Win |
| Marine IK (prettified) | 2,652 | 2,664 | 2,294 | 1.00× | Two-stage | Win |
| Mesh (minified) | 1,637 | 1,339 | 1,216 | 1.22× | Fused | Win |
| Mesh (prettified) | 2,243 | 2,077 | 1,945 | 1.08× | Fused | Win |
| Semantic Scholar (minified) | 1,753 | 1,354 | 1,295 | 1.29× | Fused | Win |
| Semantic Scholar (prettified) | 1,911 | 1,498 | 1,512 | 1.28× | Fused | Win |
| Twitter (minified) | 2,149 | 1,744 | 1,471 | 1.23× | Fused | Win |
| Twitter (prettified) | 2,537 | 2,166 | 1,928 | 1.17× | Fused | Win |
| Update Center (minified) | 1,273 | 923 | 887 | 1.38× | Fused | Win |
| Update Center (prettified) | 1,475 | 1,127 | 1,163 | 1.31× | Fused | Win |
| Apache Builds Small (minified) | 3,285 | 2,095 | 1,764 | 1.57× | Fused | Win |
| Apache Builds Small (prettified) | 3,361 | 2,424 | 2,237 | 1.39× | Fused | Win |
| Canada Small (minified) | 1,063 | 934 | 824 | 1.14× | Fused | Win |
| Canada Small (prettified) | 2,161 | 2,052 | 1,886 | 1.05× | Fused | Win |
| CitmCatalog Small (minified) | 2,010 | 1,497 | 1,228 | 1.34× | Fused | Win |
| CitmCatalog Small (prettified) | 2,721 | 2,415 | 2,142 | 1.13× | Fused | Win |
| Discord Small (minified) | 2,419 | 1,735 | 1,396 | 1.39× | Fused | Win |
| Discord Small (prettified) | 2,677 | 2,162 | 1,819 | 1.24× | Fused | Win |
| Github Events Small (minified) | 2,376 | 1,692 | 1,793 | 1.40× | Fused | Win |
| Github Events Small (prettified) | 2,662 | 2,048 | 2,113 | 1.30× | Fused | Win |
| Google Maps Response Small (minified) | 2,953 | 1,761 | 1,263 | 1.68× | Fused | Win |
| Google Maps Response Small (prettified) | 4,531 | 3,087 | 2,493 | 1.47× | Fused | Win |
| Instruments Small (minified) | 3,251 | 2,321 | 1,524 | 1.40× | Fused | Win |
| Instruments Small (prettified) | 4,066 | 3,476 | 2,441 | 1.17× | Fused | Win |
| Marine IK Small (minified) | 960 | 828 | 564 | 1.16× | Fused | Win |
| Marine IK Small (prettified) | 2,674 | 2,876 | 2,072 | 0.93× | Two-stage | Win |
| Mesh Small (minified) | 1,183 | 995 | 714 | 1.19× | Fused | Win |
| Mesh Small (prettified) | 1,484 | 1,656 | 1,249 | 0.90× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,068 | 2,134 | 1,823 | 1.44× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,128 | 2,359 | 2,230 | 1.33× | Fused | Win |
| Twitter Small (minified) | 3,189 | 2,323 | 1,956 | 1.37× | Fused | Win |
| Twitter Small (prettified) | 3,268 | 2,696 | 2,457 | 1.21× | Fused | Win |
| Update Center Small (minified) | 3,934 | 2,438 | 2,618 | 1.61× | Fused | Win |
| Update Center Small (prettified) | 3,751 | 2,516 | 3,005 | 1.49× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,017 | n/a | 482 | n/a | n/a | Win |
| Double (POD) | 589 (n/c) | n/a | 280 (n/c) | n/a | n/a | Win |
| Int64 (POD) | 599 (n/c) | n/a | 180 (n/c) | n/a | n/a | Win |
| String (POD) | 967 (n/c) | n/a | 614 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 486 (n/c) | n/a | 188 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 961 | 745 | 669 | 1.29× | Fused | Win |
| Apache Builds (prettified) | 995 | 867 | 652 | 1.15× | Fused | Win |
| Canada (minified) | 453 (n/c) | 538 (n/c) | 382 | 0.84× | Two-stage | Win |
| Canada (prettified) | 1,010 (n/c) | 1,142 (n/c) | 845 (n/c) | 0.88× | Two-stage | Win |
| CitmCatalog (minified) | 1,284 (n/c) | 552 (n/c) | 829 (n/c) | 2.32× | Fused | Win |
| CitmCatalog (prettified) | 2,088 | 1,667 (n/c) | 1,558 | 1.25× | Fused | Win |
| Discord (minified) | 1,460 | 1,213 | 771 | 1.20× | Fused | Win |
| Discord (prettified) | 1,672 (n/c) | 1,504 | 1,116 | 1.11× | Fused | Win |
| Github Events (minified) | 1,181 | 1,214 | 865 (n/c) | 0.97× | Two-stage | Win |
| Github Events (prettified) | 1,491 | 1,059 (n/c) | 1,125 | 1.41× | Fused | Win |
| Google Maps Response (minified) | 1,484 | 1,165 (n/c) | 636 (n/c) | 1.27× | Fused | Win |
| Google Maps Response (prettified) | 2,127 | 1,552 (n/c) | 1,149 | 1.37× | Fused | Win |
| Instruments (minified) | 1,826 | 1,201 | 1,085 (n/c) | 1.52× | Fused | Win |
| Instruments (prettified) | 2,524 | 2,176 | 1,651 | 1.16× | Fused | Win |
| Marine IK (minified) | 456 (n/c) | 410 | 325 | 1.11× | Fused | Win |
| Marine IK (prettified) | 1,377 | 1,212 | 801 (n/c) | 1.14× | Fused | Win |
| Mesh (minified) | 785 | 689 | 586 (n/c) | 1.14× | Fused | Win |
| Mesh (prettified) | 946 (n/c) | 1,094 (n/c) | 876 | 0.86× | Two-stage | Win |
| Semantic Scholar (minified) | 975 (n/c) | 815 (n/c) | 658 (n/c) | 1.20× | Fused | Win |
| Semantic Scholar (prettified) | 1,081 | 925 (n/c) | 831 | 1.17× | Fused | Win |
| Twitter (minified) | 1,446 (n/c) | 878 | 1,099 | 1.65× | Fused | Win |
| Twitter (prettified) | 1,753 (n/c) | 1,662 | 1,092 (n/c) | 1.05× | Tie | Win |
| Update Center (minified) | 847 (n/c) | 614 (n/c) | 628 | 1.38× | Fused | Win |
| Update Center (prettified) | 980 | 803 | 636 (n/c) | 1.22× | Fused | Win |
| Apache Builds Small (minified) | 1,374 | 1,195 | 756 | 1.15× | Fused | Win |
| Apache Builds Small (prettified) | 1,472 | 1,308 (n/c) | 900 | 1.13× | Fused | Win |
| Canada Small (minified) | 594 | 545 | 417 | 1.09× | Fused | Win |
| Canada Small (prettified) | 1,162 (n/c) | 1,257 (n/c) | 966 (n/c) | 0.92× | Two-stage | Win |
| CitmCatalog Small (minified) | 989 | 789 (n/c) | 699 | 1.25× | Fused | Win |
| CitmCatalog Small (prettified) | 1,694 | 1,400 | 926 (n/c) | 1.21× | Fused | Win |
| Discord Small (minified) | 545 | 1,236 | 709 | 0.44× | Two-stage | Win |
| Discord Small (prettified) | 1,769 | 1,605 | 639 | 1.10× | Fused | Win |
| Github Events Small (minified) | 1,122 | 1,107 | 1,002 | 1.01× | Tie | Win |
| Github Events Small (prettified) | 1,540 (n/c) | 754 (n/c) | 1,246 | 2.04× | Fused | Win |
| Google Maps Response Small (minified) | 1,337 | 984 (n/c) | 608 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 1,739 | 1,817 | 1,160 (n/c) | 0.96× | Two-stage | Win |
| Instruments Small (minified) | 2,230 | 1,572 | 1,005 | 1.42× | Fused | Win |
| Instruments Small (prettified) | 2,477 | 2,288 | 1,462 | 1.08× | Fused | Win |
| Marine IK Small (minified) | 572 | 515 | 304 | 1.11× | Fused | Win |
| Marine IK Small (prettified) | 1,532 | 1,718 | 1,026 (n/c) | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 731 | 588 | 401 | 1.24× | Fused | Win |
| Mesh Small (prettified) | 916 | 1,030 | 766 | 0.89× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,448 | 1,278 | 973 (n/c) | 1.13× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,582 (n/c) | 1,601 (n/c) | 1,278 | 0.99× | Tie | Win |
| Twitter Small (minified) | 2,090 | 1,453 | 1,271 | 1.44× | Fused | Win |
| Twitter Small (prettified) | 2,385 | 2,034 | 1,606 | 1.17× | Fused | Win |
| Update Center Small (minified) | 815 (n/c) | 1,594 | 1,477 | 0.51× | Two-stage | Win |
| Update Center Small (prettified) | 1,880 | 1,702 | 1,373 | 1.10× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,003 (n/c) | n/a | 294 | n/a | n/a | Win |
| Double (POD) | 649 | n/a | 263 (n/c) | n/a | n/a | Win |
| Int64 (POD) | 464 | n/a | 183 (n/c) | n/a | n/a | Win |
| String (POD) | 994 (n/c) | n/a | 694 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 372 | n/a | 187 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,012 | 971 | 765 | 1.04× | Fused | Win |
| Apache Builds (prettified) | 759 | 915 | 978 | 0.83× | Two-stage | Loss |
| Canada (minified) | 582 | 462 (n/c) | 359 (n/c) | 1.26× | Fused | Win |
| Canada (prettified) | 1,068 (n/c) | 847 | 647 (n/c) | 1.26× | Fused | Win |
| CitmCatalog (minified) | 1,365 | 1,083 | 699 (n/c) | 1.26× | Fused | Win |
| CitmCatalog (prettified) | 2,816 | 1,346 (n/c) | 1,547 (n/c) | 2.09× | Fused | Win |
| Discord (minified) | 1,918 | 1,197 | 1,091 | 1.60× | Fused | Win |
| Discord (prettified) | 2,380 | 1,447 | 1,401 (n/c) | 1.65× | Fused | Win |
| Github Events (minified) | 1,211 | 1,077 (n/c) | 1,182 | 1.12× | Fused | Tie |
| Github Events (prettified) | 1,556 | 1,287 | 1,177 (n/c) | 1.21× | Fused | Win |
| Google Maps Response (minified) | 1,246 | 861 (n/c) | 831 | 1.45× | Fused | Win |
| Google Maps Response (prettified) | 2,587 | 1,890 | 1,215 (n/c) | 1.37× | Fused | Win |
| Instruments (minified) | 1,996 (n/c) | 1,222 (n/c) | 760 | 1.63× | Fused | Win |
| Instruments (prettified) | 2,367 | 1,579 (n/c) | 1,387 (n/c) | 1.50× | Fused | Win |
| Marine IK (minified) | 411 | 374 (n/c) | 238 (n/c) | 1.10× | Fused | Win |
| Marine IK (prettified) | 1,690 | 1,452 (n/c) | 1,289 | 1.16× | Fused | Win |
| Mesh (minified) | 856 | 779 | 710 (n/c) | 1.10× | Fused | Win |
| Mesh (prettified) | 1,229 | 1,139 (n/c) | 1,001 | 1.08× | Fused | Win |
| Semantic Scholar (minified) | 857 (n/c) | 796 (n/c) | 581 (n/c) | 1.08× | Fused | Win |
| Semantic Scholar (prettified) | 1,152 | 1,018 | 937 (n/c) | 1.13× | Fused | Win |
| Twitter (minified) | 1,804 | 1,541 | 1,265 | 1.17× | Fused | Win |
| Twitter (prettified) | 1,883 | 1,736 | 1,505 | 1.08× | Fused | Win |
| Update Center (minified) | 826 | 819 | 750 | 1.01× | Tie | Win |
| Update Center (prettified) | 1,219 | 980 | 893 | 1.24× | Fused | Win |
| Apache Builds Small (minified) | 1,313 | 1,182 | 936 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 1,589 | 1,363 | 1,273 | 1.17× | Fused | Win |
| Canada Small (minified) | 642 | 592 | 394 | 1.08× | Fused | Win |
| Canada Small (prettified) | 1,407 | 1,276 | 932 | 1.10× | Fused | Win |
| CitmCatalog Small (minified) | 911 | 719 | 559 (n/c) | 1.27× | Fused | Win |
| CitmCatalog Small (prettified) | 1,453 | 1,348 | 979 | 1.08× | Fused | Win |
| Discord Small (minified) | 1,821 | 1,433 | 1,085 | 1.27× | Fused | Win |
| Discord Small (prettified) | 2,219 | 1,765 | 1,431 | 1.26× | Fused | Win |
| Github Events Small (minified) | 1,412 | 1,192 | 1,187 | 1.18× | Fused | Win |
| Github Events Small (prettified) | 1,687 | 1,388 | 1,468 | 1.22× | Fused | Win |
| Google Maps Response Small (minified) | 1,423 | 1,098 | 894 | 1.30× | Fused | Win |
| Google Maps Response Small (prettified) | 2,471 | 1,915 | 1,710 | 1.29× | Fused | Win |
| Instruments Small (minified) | 2,262 | 1,442 | 873 (n/c) | 1.57× | Fused | Win |
| Instruments Small (prettified) | 3,136 | 2,213 | 1,590 | 1.42× | Fused | Win |
| Marine IK Small (minified) | 584 | 440 | 303 | 1.33× | Fused | Win |
| Marine IK Small (prettified) | 1,859 | 1,399 | 687 | 1.33× | Fused | Win |
| Mesh Small (minified) | 712 | 556 (n/c) | 368 | 1.28× | Fused | Win |
| Mesh Small (prettified) | 902 | 923 | 714 | 0.98× | Tie | Win |
| Semantic Scholar Small (minified) | 1,521 | 1,126 | 1,030 | 1.35× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,817 | 1,463 | 1,143 | 1.24× | Fused | Win |
| Twitter Small (minified) | 1,957 | 1,355 (n/c) | 1,447 | 1.44× | Fused | Win |
| Twitter Small (prettified) | 2,418 | 1,930 | 1,632 | 1.25× | Fused | Win |
| Update Center Small (minified) | 1,603 | 1,492 | 1,465 | 1.07× | Fused | Win |
| Update Center Small (prettified) | 1,988 | 1,614 (n/c) | 1,476 | 1.23× | Fused | Win |

#### Reused objects

**Windows / MSVC 19.52 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,935 | n/a | 1,110 | n/a | n/a | Win |
| Apache Builds (minified) | 1,778 | 1,313 | 1,130 | 1.35× | Fused | Win |
| Apache Builds (prettified) | 2,060 | 1,555 | 1,435 | 1.32× | Fused | Win |
| Canada (minified) | 799 | 786 | 496 | 1.02× | Fused | Win |
| Canada (prettified) | 1,709 | 1,756 | 1,138 | 0.97× | Two-stage | Win |
| CitmCatalog (minified) | 1,936 | 1,374 | 696 | 1.41× | Fused | Win |
| CitmCatalog (prettified) | 3,102 | 2,877 | 1,498 | 1.08× | Fused | Win |
| Discord (minified) | 2,290 | 1,511 | 1,032 | 1.52× | Fused | Win |
| Discord (prettified) | 2,543 | 2,012 | 1,489 | 1.26× | Fused | Win |
| Github Events (minified) | 1,849 | 1,459 | 949 | 1.27× | Fused | Win |
| Github Events (prettified) | 1,945 | 1,639 | 1,157 | 1.19× | Fused | Win |
| Google Maps Response (minified) | 1,943 | 1,313 | 605 | 1.48× | Fused | Win |
| Google Maps Response (prettified) | 3,133 | 2,433 | 1,271 | 1.29× | Fused | Win |
| Instruments (minified) | 2,912 | 1,732 | 1,001 | 1.68× | Fused | Win |
| Instruments (prettified) | 3,517 | 2,647 | 1,638 | 1.33× | Fused | Win |
| Marine IK (minified) | 783 | 648 | 405 | 1.21× | Fused | Win |
| Marine IK (prettified) | 1,999 | 2,262 | 1,417 | 0.88× | Two-stage | Win |
| Mesh (minified) | 1,354 | 1,160 | 1,039 | 1.17× | Fused | Win |
| Mesh (prettified) | 1,572 | 1,795 | 1,617 | 0.88× | Two-stage | Win |
| Semantic Scholar (minified) | 1,508 (n/c) | 1,182 | 995 | 1.28× | Fused | Win |
| Semantic Scholar (prettified) | 1,628 | 1,316 | 1,200 | 1.24× | Fused | Win |
| Twitter (minified) | 2,304 | 1,662 | 1,249 | 1.39× | Fused | Win |
| Twitter (prettified) | 2,339 | 2,015 | 1,668 | 1.16× | Fused | Win |
| Update Center (minified) | 990 | 815 | 735 | 1.21× | Fused | Win |
| Update Center (prettified) | 1,202 | 1,020 | 960 | 1.18× | Fused | Win |
| Apache Builds Small (minified) | 2,308 | 1,702 | 1,303 | 1.36× | Fused | Win |
| Apache Builds Small (prettified) | 2,378 | 1,938 | 1,635 | 1.23× | Fused | Win |
| Canada Small (minified) | 752 | 772 | 423 | 0.97× | Two-stage | Win |
| Canada Small (prettified) | 1,632 | 1,690 | 989 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,288 | 974 | 696 | 1.32× | Fused | Win |
| CitmCatalog Small (prettified) | 1,806 | 1,657 | 1,211 | 1.09× | Fused | Win |
| Discord Small (minified) | 2,101 | 1,398 | 1,009 | 1.50× | Fused | Win |
| Discord Small (prettified) | 2,205 | 1,817 | 1,391 | 1.21× | Fused | Win |
| Github Events Small (minified) | 1,950 | 1,365 | 910 | 1.43× | Fused | Win |
| Github Events Small (prettified) | 1,988 | 1,623 | 1,125 | 1.22× | Fused | Win |
| Google Maps Response Small (minified) | 1,925 | 1,270 | 617 | 1.52× | Fused | Win |
| Google Maps Response Small (prettified) | 3,084 | 2,364 | 1,236 | 1.30× | Fused | Win |
| Instruments Small (minified) | 2,849 | 1,682 | 982 | 1.69× | Fused | Win |
| Instruments Small (prettified) | 3,152 | 2,578 | 1,633 | 1.22× | Fused | Win |
| Marine IK Small (minified) | 685 | 575 | 350 | 1.19× | Fused | Win |
| Marine IK Small (prettified) | 1,792 | 2,015 | 1,309 | 0.89× | Two-stage | Win |
| Mesh Small (minified) | 895 | 805 | 672 | 1.11× | Fused | Win |
| Mesh Small (prettified) | 1,193 | 1,381 | 1,170 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,214 | 1,654 | 1,209 | 1.34× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,270 | 1,843 | 1,478 | 1.23× | Fused | Win |
| Twitter Small (minified) | 2,541 | 1,780 | 1,548 | 1.43× | Fused | Win |
| Twitter Small (prettified) | 2,340 | 2,146 | 2,006 | 1.09× | Fused | Win |
| Update Center Small (minified) | 2,123 | 1,735 | 1,457 | 1.22× | Fused | Win |
| Update Center Small (prettified) | 2,189 | 1,825 | 1,727 | 1.20× | Fused | Win |

**Linux / Clang 24.0 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,327 | n/a | 2,163 | n/a | n/a | Win |
| Apache Builds (minified) | 2,973 | 1,969 | 2,065 | 1.51× | Fused | Win |
| Apache Builds (prettified) | 3,144 | 2,177 | 2,642 | 1.44× | Fused | Win |
| Canada (minified) | 1,295 | 1,171 | 1,014 | 1.11× | Fused | Win |
| Canada (prettified) | 2,599 | 2,456 | 2,272 | 1.06× | Fused | Win |
| CitmCatalog (minified) | 2,599 | 1,912 | 1,591 | 1.36× | Fused | Win |
| CitmCatalog (prettified) | 4,257 | 3,783 | 3,299 | 1.13× | Fused | Win |
| Discord (minified) | 3,546 | 2,368 | 1,979 | 1.50× | Fused | Win |
| Discord (prettified) | 4,296 | 3,104 | 2,843 | 1.38× | Fused | Win |
| Github Events (minified) | 2,598 | 2,263 | 1,988 | 1.15× | Fused | Win |
| Github Events (prettified) | 3,308 | 2,572 | 2,347 | 1.29× | Fused | Win |
| Google Maps Response (minified) | 3,162 | 1,829 | 1,438 | 1.73× | Fused | Win |
| Google Maps Response (prettified) | 4,425 | 3,185 | 2,869 | 1.39× | Fused | Win |
| Instruments (minified) | 2,909 | 2,357 | 1,953 | 1.23× | Fused | Win |
| Instruments (prettified) | 4,216 | 3,471 | 3,117 | 1.21× | Fused | Win |
| Marine IK (minified) | 983 | 829 | 713 | 1.19× | Fused | Win |
| Marine IK (prettified) | 2,788 | 2,868 | 2,592 | 0.97× | Two-stage | Win |
| Mesh (minified) | 1,746 | 1,460 | 1,344 | 1.20× | Fused | Win |
| Mesh (prettified) | 2,338 | 2,299 | 2,128 | 1.02× | Fused | Win |
| Semantic Scholar (minified) | 2,325 | 1,887 | 1,892 | 1.23× | Fused | Win |
| Semantic Scholar (prettified) | 2,918 | 2,101 | 2,226 | 1.39× | Fused | Win |
| Twitter (minified) | 2,743 | 2,215 | 2,192 | 1.24× | Fused | Win |
| Twitter (prettified) | 3,451 | 2,694 | 2,848 | 1.28× | Fused | Win |
| Update Center (minified) | 1,916 | 1,257 | 1,308 | 1.52× | Fused | Win |
| Update Center (prettified) | 2,160 | 1,517 | 1,687 | 1.42× | Fused | Win |
| Apache Builds Small (minified) | 3,803 | 2,366 | 2,224 | 1.61× | Fused | Win |
| Apache Builds Small (prettified) | 3,895 | 2,666 | 2,759 | 1.46× | Fused | Win |
| Canada Small (minified) | 1,339 | 1,170 | 927 | 1.14× | Fused | Win |
| Canada Small (prettified) | 2,644 | 2,554 | 2,101 | 1.04× | Fused | Win |
| CitmCatalog Small (minified) | 2,040 | 1,580 | 1,396 | 1.29× | Fused | Win |
| CitmCatalog Small (prettified) | 2,994 | 2,581 | 2,387 | 1.16× | Fused | Win |
| Discord Small (minified) | 2,990 | 2,132 | 1,878 | 1.40× | Fused | Win |
| Discord Small (prettified) | 3,541 | 2,713 | 2,483 | 1.31× | Fused | Win |
| Github Events Small (minified) | 2,889 | 2,128 | 2,137 | 1.36× | Fused | Win |
| Github Events Small (prettified) | 3,315 | 2,464 | 2,688 | 1.35× | Fused | Win |
| Google Maps Response Small (minified) | 3,046 | 1,777 | 1,448 | 1.71× | Fused | Win |
| Google Maps Response Small (prettified) | 4,434 | 3,070 | 2,884 | 1.44× | Fused | Win |
| Instruments Small (minified) | 2,705 | 2,147 | 1,768 | 1.26× | Fused | Win |
| Instruments Small (prettified) | 3,889 | 3,195 | 2,836 | 1.22× | Fused | Win |
| Marine IK Small (minified) | 1,226 | 1,001 | 664 | 1.23× | Fused | Win |
| Marine IK Small (prettified) | 2,823 | 3,377 | 2,451 | 0.84× | Two-stage | Win |
| Mesh Small (minified) | 1,303 | 1,157 | 979 | 1.13× | Fused | Win |
| Mesh Small (prettified) | 1,861 | 1,950 | 1,706 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,446 | 2,409 | 2,357 | 1.43× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,814 | 2,819 | 2,860 | 1.35× | Fused | Win |
| Twitter Small (minified) | 3,392 | 2,631 | 2,521 | 1.29× | Fused | Win |
| Twitter Small (prettified) | 4,084 | 3,080 | 3,179 | 1.33× | Fused | Win |
| Update Center Small (minified) | 5,419 | 3,054 | 3,142 | 1.77× | Fused | Win |
| Update Center Small (prettified) | 5,404 | 3,285 | 3,512 | 1.65× | Fused | Win |

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,254 | n/a | 2,010 | n/a | n/a | Win |
| Apache Builds (minified) | 3,048 | 2,100 | 1,898 | 1.45× | Fused | Win |
| Apache Builds (prettified) | 3,140 | 2,151 | 2,380 | 1.46× | Fused | Win |
| Canada (minified) | 1,332 | 1,197 | 1,073 | 1.11× | Fused | Win |
| Canada (prettified) | 2,694 | 2,542 | 2,371 | 1.06× | Fused | Win |
| CitmCatalog (minified) | 3,299 | 2,254 | 1,732 | 1.46× | Fused | Win |
| CitmCatalog (prettified) | 5,185 | 4,460 | 3,549 | 1.16× | Fused | Win |
| Discord (minified) | 4,191 | 2,575 | 1,916 | 1.63× | Fused | Win |
| Discord (prettified) | 4,580 | 3,464 | 2,618 | 1.32× | Fused | Win |
| Github Events (minified) | 3,156 | 2,238 | 1,934 | 1.41× | Fused | Win |
| Github Events (prettified) | 3,297 | 2,483 | 2,278 | 1.33× | Fused | Win |
| Google Maps Response (minified) | 3,544 | 1,976 | 1,370 | 1.79× | Fused | Win |
| Google Maps Response (prettified) | 4,943 | 3,482 | 2,715 | 1.42× | Fused | Win |
| Instruments (minified) | 3,479 | 2,636 | 1,748 | 1.32× | Fused | Win |
| Instruments (prettified) | 4,648 | 3,856 | 2,754 | 1.21× | Fused | Win |
| Marine IK (minified) | 1,028 | 830 | 706 | 1.24× | Fused | Win |
| Marine IK (prettified) | 2,905 | 2,944 | 2,516 | 0.99× | Two-stage | Win |
| Mesh (minified) | 1,754 | 1,433 | 1,340 | 1.22× | Fused | Win |
| Mesh (prettified) | 2,373 | 2,200 | 2,172 | 1.08× | Fused | Win |
| Semantic Scholar (minified) | 2,644 | 1,856 | 1,816 | 1.42× | Fused | Win |
| Semantic Scholar (prettified) | 2,710 | 2,020 | 2,139 | 1.34× | Fused | Win |
| Twitter (minified) | 2,836 | 2,210 | 1,814 | 1.28× | Fused | Win |
| Twitter (prettified) | 3,220 | 2,710 | 2,362 | 1.19× | Fused | Win |
| Update Center (minified) | 1,899 | 1,216 | 1,240 | 1.56× | Fused | Win |
| Update Center (prettified) | 2,078 | 1,454 | 1,603 | 1.43× | Fused | Win |
| Apache Builds Small (minified) | 4,013 | 2,406 | 1,953 | 1.67× | Fused | Win |
| Apache Builds Small (prettified) | 4,022 | 2,736 | 2,544 | 1.47× | Fused | Win |
| Canada Small (minified) | 1,328 | 1,129 | 977 | 1.18× | Fused | Win |
| Canada Small (prettified) | 2,622 | 2,430 | 2,170 | 1.08× | Fused | Win |
| CitmCatalog Small (minified) | 2,467 | 1,746 | 1,409 | 1.41× | Fused | Win |
| CitmCatalog Small (prettified) | 3,189 | 2,763 | 2,416 | 1.15× | Fused | Win |
| Discord Small (minified) | 3,322 | 2,188 | 1,660 | 1.52× | Fused | Win |
| Discord Small (prettified) | 3,581 | 2,685 | 2,143 | 1.33× | Fused | Win |
| Github Events Small (minified) | 3,248 | 2,066 | 2,224 | 1.57× | Fused | Win |
| Github Events Small (prettified) | 3,434 | 2,385 | 2,681 | 1.44× | Fused | Win |
| Google Maps Response Small (minified) | 3,423 | 1,925 | 1,381 | 1.78× | Fused | Win |
| Google Maps Response Small (prettified) | 5,073 | 3,361 | 2,747 | 1.51× | Fused | Win |
| Instruments Small (minified) | 3,394 | 2,419 | 1,658 | 1.40× | Fused | Win |
| Instruments Small (prettified) | 4,277 | 3,601 | 2,663 | 1.19× | Fused | Win |
| Marine IK Small (minified) | 1,175 | 987 | 613 | 1.19× | Fused | Win |
| Marine IK Small (prettified) | 3,055 | 3,324 | 2,291 | 0.92× | Two-stage | Win |
| Mesh Small (minified) | 1,305 | 1,092 | 943 | 1.19× | Fused | Win |
| Mesh Small (prettified) | 1,736 | 1,818 | 1,614 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,537 | 2,383 | 2,195 | 1.48× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,575 | 2,609 | 2,632 | 1.37× | Fused | Win |
| Twitter Small (minified) | 3,618 | 2,561 | 2,060 | 1.41× | Fused | Win |
| Twitter Small (prettified) | 3,697 | 3,008 | 2,566 | 1.23× | Fused | Win |
| Update Center Small (minified) | 5,519 | 3,012 | 2,925 | 1.83× | Fused | Win |
| Update Center Small (prettified) | 4,991 | 3,102 | 3,328 | 1.61× | Fused | Win |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,770 | n/a | 688 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,408 | 1,232 | 800 (n/c) | 1.14× | Fused | Win |
| Apache Builds (prettified) | 1,593 | 1,252 | 936 | 1.27× | Fused | Win |
| Canada (minified) | 639 (n/c) | 590 (n/c) | 447 (n/c) | 1.08× | Fused | Win |
| Canada (prettified) | 1,386 (n/c) | 1,191 (n/c) | 815 (n/c) | 1.16× | Fused | Win |
| CitmCatalog (minified) | 1,551 | 1,136 (n/c) | 788 (n/c) | 1.37× | Fused | Win |
| CitmCatalog (prettified) | 2,312 | 2,127 (n/c) | 1,584 (n/c) | 1.09× | Tie | Win |
| Discord (minified) | 2,017 (n/c) | 1,585 | 999 | 1.27× | Fused | Win |
| Discord (prettified) | 2,209 | 1,810 | 1,441 | 1.22× | Fused | Win |
| Github Events (minified) | 1,674 | 1,647 | 1,243 | 1.02× | Tie | Win |
| Github Events (prettified) | 1,915 | 1,520 | 1,400 | 1.26× | Fused | Win |
| Google Maps Response (minified) | 1,586 | 1,087 (n/c) | 605 | 1.46× | Fused | Win |
| Google Maps Response (prettified) | 2,629 (n/c) | 1,526 (n/c) | 1,150 | 1.72× | Fused | Win |
| Instruments (minified) | 1,955 | 1,284 (n/c) | 1,067 (n/c) | 1.52× | Fused | Win |
| Instruments (prettified) | 2,797 | 2,373 | 1,793 | 1.18× | Fused | Win |
| Marine IK (minified) | 547 | 438 | 370 | 1.25× | Fused | Win |
| Marine IK (prettified) | 1,473 (n/c) | 1,476 (n/c) | 1,284 | 1.00× | Tie | Win |
| Mesh (minified) | 939 (n/c) | 804 | 711 (n/c) | 1.17× | Tie | Win |
| Mesh (prettified) | 1,190 | 1,129 (n/c) | 997 | 1.05× | Tie | Win |
| Semantic Scholar (minified) | 1,142 (n/c) | 1,082 | 948 | 1.06× | Tie | Win |
| Semantic Scholar (prettified) | 1,541 | 1,195 | 1,014 (n/c) | 1.29× | Fused | Win |
| Twitter (minified) | 1,835 | 1,491 | 1,307 | 1.23× | Fused | Win |
| Twitter (prettified) | 2,523 | 2,179 | 1,168 (n/c) | 1.16× | Fused | Win |
| Update Center (minified) | 1,186 | 906 (n/c) | 797 (n/c) | 1.31× | Fused | Win |
| Update Center (prettified) | 1,250 (n/c) | 1,188 | 935 | 1.05× | Tie | Win |
| Apache Builds Small (minified) | 1,820 (n/c) | 1,514 (n/c) | 1,064 | 1.20× | Fused | Win |
| Apache Builds Small (prettified) | 2,033 | 1,820 | 1,306 (n/c) | 1.12× | Fused | Win |
| Canada Small (minified) | 667 (n/c) | 645 | 397 | 1.03× | Tie | Win |
| Canada Small (prettified) | 1,300 (n/c) | 1,354 | 1,098 | 0.96× | Tie | Win |
| CitmCatalog Small (minified) | 1,715 | 373 (n/c) | 933 | 4.60× | Fused | Win |
| CitmCatalog Small (prettified) | 2,297 | 1,754 | 1,461 (n/c) | 1.31× | Fused | Win |
| Discord Small (minified) | 2,096 (n/c) | 1,671 | 915 | 1.25× | Fused | Win |
| Discord Small (prettified) | 2,459 | 1,309 (n/c) | 881 | 1.88× | Fused | Win |
| Github Events Small (minified) | 1,472 (n/c) | 1,338 | 1,287 (n/c) | 1.10× | Fused | Win |
| Github Events Small (prettified) | 2,022 | 1,688 | 1,504 (n/c) | 1.20× | Fused | Win |
| Google Maps Response Small (minified) | 1,507 | 1,165 | 684 | 1.29× | Fused | Win |
| Google Maps Response Small (prettified) | 2,443 (n/c) | 2,033 | 1,375 | 1.20× | Fused | Win |
| Instruments Small (minified) | 2,586 | 1,707 | 1,115 | 1.52× | Fused | Win |
| Instruments Small (prettified) | 3,212 | 2,131 (n/c) | 1,775 | 1.51× | Fused | Win |
| Marine IK Small (minified) | 675 | 559 | 345 | 1.21× | Fused | Win |
| Marine IK Small (prettified) | 1,850 | 2,158 (n/c) | 1,380 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 797 | 737 (n/c) | 599 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 1,093 | 1,152 | 1,121 | 0.95× | Tie | Tie |
| Semantic Scholar Small (minified) | 1,887 (n/c) | 1,675 | 1,223 (n/c) | 1.13× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,718 | 1,593 | 1,643 | 1.08× | Tie | Tie |
| Twitter Small (minified) | 2,593 | 1,700 (n/c) | 1,212 (n/c) | 1.53× | Fused | Win |
| Twitter Small (prettified) | 2,805 | 1,942 (n/c) | 1,702 | 1.44× | Fused | Win |
| Update Center Small (minified) | 2,600 | 2,034 | 1,642 | 1.28× | Fused | Win |
| Update Center Small (prettified) | 2,650 | 2,183 | 1,015 (n/c) | 1.21× | Fused | Win |

**macOS / Clang 23.1 (Apple M1, NEON)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,967 | n/a | 765 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,521 | 1,269 | 1,045 | 1.20× | Fused | Win |
| Apache Builds (prettified) | 1,330 (n/c) | 1,260 | 1,297 | 1.06× | Tie | Win |
| Canada (minified) | 684 | 625 (n/c) | 440 (n/c) | 1.09× | Fused | Win |
| Canada (prettified) | 1,049 | 1,117 (n/c) | 661 (n/c) | 0.94× | Tie | Win |
| CitmCatalog (minified) | 1,665 | 1,243 | 920 | 1.34× | Fused | Win |
| CitmCatalog (prettified) | 3,269 | 2,151 (n/c) | 1,816 | 1.52× | Fused | Win |
| Discord (minified) | 2,459 | 1,570 | 1,260 | 1.57× | Fused | Win |
| Discord (prettified) | 2,676 | 1,739 | 1,460 | 1.54× | Fused | Win |
| Github Events (minified) | 1,780 | 1,198 | 1,446 | 1.49× | Fused | Win |
| Github Events (prettified) | 1,832 (n/c) | 1,431 | 1,305 (n/c) | 1.28× | Fused | Win |
| Google Maps Response (minified) | 1,299 | 973 | 786 | 1.34× | Fused | Win |
| Google Maps Response (prettified) | 2,789 (n/c) | 1,822 | 1,763 | 1.53× | Fused | Win |
| Instruments (minified) | 2,559 | 1,231 | 968 | 2.08× | Fused | Win |
| Instruments (prettified) | 2,476 (n/c) | 1,430 | 1,571 | 1.73× | Fused | Win |
| Marine IK (minified) | 406 (n/c) | 394 | 255 (n/c) | 1.03× | Tie | Win |
| Marine IK (prettified) | 1,655 | 1,684 | 1,153 (n/c) | 0.98× | Tie | Win |
| Mesh (minified) | 991 | 824 (n/c) | 688 (n/c) | 1.20× | Fused | Win |
| Mesh (prettified) | 1,380 | 1,383 | 1,116 (n/c) | 1.00× | Tie | Win |
| Semantic Scholar (minified) | 1,271 (n/c) | 1,270 (n/c) | 727 (n/c) | 1.00× | Tie | Win |
| Semantic Scholar (prettified) | 1,601 (n/c) | 1,369 | 1,070 | 1.17× | Fused | Win |
| Twitter (minified) | 2,340 (n/c) | 1,551 | 1,428 (n/c) | 1.51× | Fused | Win |
| Twitter (prettified) | 2,931 (n/c) | 2,068 | 1,852 | 1.42× | Fused | Win |
| Update Center (minified) | 1,378 | 1,066 | 855 | 1.29× | Fused | Win |
| Update Center (prettified) | 1,638 | 1,188 (n/c) | 1,161 | 1.38× | Fused | Win |
| Apache Builds Small (minified) | 1,820 | 1,498 | 1,451 | 1.21× | Fused | Win |
| Apache Builds Small (prettified) | 2,063 | 1,695 | 1,771 | 1.22× | Fused | Win |
| Canada Small (minified) | 765 | 708 | 441 | 1.08× | Fused | Win |
| Canada Small (prettified) | 1,669 | 1,563 | 997 | 1.07× | Fused | Win |
| CitmCatalog Small (minified) | 1,326 | 1,163 | 755 | 1.14× | Fused | Win |
| CitmCatalog Small (prettified) | 1,976 (n/c) | 1,518 | 1,327 | 1.30× | Fused | Win |
| Discord Small (minified) | 2,208 | 1,641 | 1,407 | 1.35× | Fused | Win |
| Discord Small (prettified) | 2,598 | 1,977 | 1,856 | 1.31× | Fused | Win |
| Github Events Small (minified) | 1,926 | 1,549 | 1,557 | 1.24× | Fused | Win |
| Github Events Small (prettified) | 2,278 | 1,764 | 1,874 | 1.29× | Fused | Win |
| Google Maps Response Small (minified) | 1,647 | 1,210 | 983 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 2,716 | 2,016 | 1,909 | 1.35× | Fused | Win |
| Instruments Small (minified) | 2,395 | 1,653 | 1,221 | 1.45× | Fused | Win |
| Instruments Small (prettified) | 3,495 (n/c) | 2,396 | 1,928 | 1.46× | Fused | Win |
| Marine IK Small (minified) | 625 | 618 | 372 | 1.01× | Tie | Win |
| Marine IK Small (prettified) | 1,966 | 1,607 | 808 | 1.22× | Fused | Win |
| Mesh Small (minified) | 912 | 755 | 595 | 1.21× | Fused | Win |
| Mesh Small (prettified) | 1,385 | 449 | 1,036 | 3.09× | Fused | Win |
| Semantic Scholar Small (minified) | 2,095 | 1,551 | 1,470 | 1.35× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,250 | 1,684 (n/c) | 1,653 | 1.34× | Fused | Win |
| Twitter Small (minified) | 2,358 (n/c) | 1,471 (n/c) | 1,653 | 1.60× | Fused | Win |
| Twitter Small (prettified) | 2,834 | 2,201 | 2,054 | 1.29× | Fused | Win |
| Update Center Small (minified) | 2,697 | 2,039 | 1,556 | 1.32× | Fused | Win |
| Update Center Small (prettified) | 2,398 | 1,812 | 2,040 | 1.32× | Fused | Win |

### 2.4 What the results show

We were expecting the two-stage path to win on prettified documents. On x86 it only wins on the number-heavy ones: freshly allocated, the fused path wins 60 of the 72 prettified documents, and the tape's 11 wins are Marine IK, Marine IK Small and Mesh Small on all three builds, plus Mesh and Canada under MSVC. Its widest margin is 1.20× (Marine IK Small on Linux/Clang).

On minified documents the fused path wins 114 of 120, ties 2 and loses 4, all on the M1. On the M1's prettified documents it wins 38 of 48, with 3 ties, but many of those rows did not converge.

Against simdjson, the faster Jsonifier path wins 263 of the 265 freshly allocated tests, ties 1 and loses 1, prettified Apache Builds on macOS/Clang.

We leave the choice of path to the caller, through `partialRead`, to allow them to choose for themselves, as well as to support the case where people's configurations diverge from our own measured performance profiles.

### 2.5 Stage 1 + reflection: two-stage Jsonifier against simdjson's reflection reader

simdjson 5 adds a C++26 static-reflection reader (`document.get<T>()`), which, like our two-stage path, builds the structural index first and then lets the reflected type drive the parsing. We were more interested in comparing our two-stage path against our own fused path (§2.2) than against their reflection reader, but the sweep runs both, so here are the results. The reader needs P2996 reflection, so it only runs on GCC. The sweep also runs it on the POD-type tests, but our two-stage path is not registered on those, so they are not compared here. Non-converged results are kept and marked n/c.

#### Freshly allocated objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,382 | 1,259 | 1.10× | Win |
| Apache Builds (prettified) | 1,517 | 1,622 | 0.94× | **Loss** |
| Canada (minified) | 988 | 893 | 1.11× | Win |
| Canada (prettified) | 2,158 | 2,010 | 1.07× | Win |
| CitmCatalog (minified) | 1,853 | 1,588 | 1.17× | Win |
| CitmCatalog (prettified) | 3,717 | 3,298 | 1.13× | Win |
| Discord (minified) | 1,885 | 1,651 | 1.14× | Win |
| Discord (prettified) | 2,654 | 2,356 | 1.13× | Win |
| Github Events (minified) | 1,730 | 1,869 | 0.93× | **Loss** |
| Github Events (prettified) | 1,948 | 2,208 | 0.88× | **Loss** |
| Google Maps Response (minified) | 1,818 | 1,553 | 1.17× | Win |
| Google Maps Response (prettified) | 3,208 | 2,981 | 1.08× | Win |
| Instruments (minified) | 2,292 | 1,754 | 1.31× | Win |
| Instruments (prettified) | 3,479 | 2,769 | 1.26× | Win |
| Marine IK (minified) | 747 | 726 | 1.03× | Win |
| Marine IK (prettified) | 2,664 | 2,570 | 1.04× | Win |
| Mesh (minified) | 1,339 | 1,203 | 1.11× | Win |
| Mesh (prettified) | 2,077 | 1,922 | 1.08× | Win |
| Semantic Scholar (minified) | 1,354 | 1,372 | 0.99× | **Loss** |
| Semantic Scholar (prettified) | 1,498 | 1,607 | 0.93× | **Loss** |
| Twitter (minified) | 1,744 | 1,664 | 1.05× | Win |
| Twitter (prettified) | 2,166 | 2,174 | 1.00× | Tie |
| Update Center (minified) | 923 | 973 | 0.95× | **Loss** |
| Update Center (prettified) | 1,127 | 1,254 | 0.90× | **Loss** |
| Apache Builds Small (minified) | 2,095 | 1,768 | 1.18× | Win |
| Apache Builds Small (prettified) | 2,424 | 2,187 | 1.11× | Win |
| Canada Small (minified) | 934 | 857 | 1.09× | Win |
| Canada Small (prettified) | 2,052 | 1,938 | 1.06× | Win |
| CitmCatalog Small (minified) | 1,497 | 1,241 | 1.21× | Win |
| CitmCatalog Small (prettified) | 2,415 | 2,158 | 1.12× | Win |
| Discord Small (minified) | 1,735 | 1,541 | 1.13× | Win |
| Discord Small (prettified) | 2,162 | 2,058 | 1.05× | Win |
| Github Events Small (minified) | 1,692 | 1,753 | 0.97× | **Loss** |
| Github Events Small (prettified) | 2,048 | 2,197 | 0.93× | **Loss** |
| Google Maps Response Small (minified) | 1,761 | 1,473 | 1.20× | Win |
| Google Maps Response Small (prettified) | 3,087 | 2,905 | 1.06× | Win |
| Instruments Small (minified) | 2,321 | 1,788 | 1.30× | Win |
| Instruments Small (prettified) | 3,476 | 2,834 | 1.23× | Win |
| Marine IK Small (minified) | 828 | 677 | 1.22× | Win |
| Marine IK Small (prettified) | 2,876 | 2,458 | 1.17× | Win |
| Mesh Small (minified) | 995 | 741 | 1.34× | Win |
| Mesh Small (prettified) | 1,656 | 1,261 | 1.31× | Win |
| Semantic Scholar Small (minified) | 2,134 | 1,975 | 1.08× | Win |
| Semantic Scholar Small (prettified) | 2,359 | 2,421 | 0.97× | **Loss** |
| Twitter Small (minified) | 2,323 | 2,004 | 1.16× | Win |
| Twitter Small (prettified) | 2,696 | 2,549 | 1.06× | Win |
| Update Center Small (minified) | 2,438 | 2,550 | 0.96× | **Loss** |
| Update Center Small (prettified) | 2,516 | 2,866 | 0.88× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 745 | 678 | 1.10× | Win |
| Apache Builds (prettified) | 867 | 827 (n/c) | 1.05× | Win |
| Canada (minified) | 538 (n/c) | 479 | 1.12× | Win |
| Canada (prettified) | 1,142 (n/c) | 877 (n/c) | 1.30× | Win |
| CitmCatalog (minified) | 552 (n/c) | 855 (n/c) | 0.65× | **Loss** |
| CitmCatalog (prettified) | 1,667 (n/c) | 2,026 | 0.82× | **Loss** |
| Discord (minified) | 1,213 | 884 (n/c) | 1.37× | Win |
| Discord (prettified) | 1,504 | 1,208 (n/c) | 1.25× | Win |
| Github Events (minified) | 1,214 | 943 | 1.29× | Win |
| Github Events (prettified) | 1,059 (n/c) | 1,119 (n/c) | 0.95× | **Loss** |
| Google Maps Response (minified) | 1,165 (n/c) | 831 (n/c) | 1.40× | Win |
| Google Maps Response (prettified) | 1,552 (n/c) | 1,514 (n/c) | 1.03× | Tie |
| Instruments (minified) | 1,201 | 1,172 | 1.02× | Tie |
| Instruments (prettified) | 2,176 | 1,627 (n/c) | 1.34× | Win |
| Marine IK (minified) | 410 | 473 (n/c) | 0.87× | **Loss** |
| Marine IK (prettified) | 1,212 | 1,321 (n/c) | 0.92× | Tie |
| Mesh (minified) | 689 | 641 | 1.07× | Win |
| Mesh (prettified) | 1,094 (n/c) | 894 | 1.22× | Win |
| Semantic Scholar (minified) | 815 (n/c) | 728 (n/c) | 1.12× | Win |
| Semantic Scholar (prettified) | 925 (n/c) | 856 | 1.08× | Win |
| Twitter (minified) | 878 | 954 | 0.92× | **Loss** |
| Twitter (prettified) | 1,662 | 983 | 1.69× | Win |
| Update Center (minified) | 614 (n/c) | 549 | 1.12× | Tie |
| Update Center (prettified) | 803 | 673 | 1.19× | Win |
| Apache Builds Small (minified) | 1,195 | 844 | 1.42× | Win |
| Apache Builds Small (prettified) | 1,308 (n/c) | 1,074 | 1.22× | Win |
| Canada Small (minified) | 545 | 449 | 1.21× | Win |
| Canada Small (prettified) | 1,257 (n/c) | 1,028 | 1.22× | Win |
| CitmCatalog Small (minified) | 789 (n/c) | 750 (n/c) | 1.05× | Tie |
| CitmCatalog Small (prettified) | 1,400 | 1,303 | 1.08× | Win |
| Discord Small (minified) | 1,236 | 891 (n/c) | 1.39× | Win |
| Discord Small (prettified) | 1,605 | 1,166 | 1.38× | Win |
| Github Events Small (minified) | 1,107 | 986 | 1.12× | Win |
| Github Events Small (prettified) | 754 (n/c) | 1,141 (n/c) | 0.66× | **Loss** |
| Google Maps Response Small (minified) | 984 (n/c) | 886 | 1.11× | Win |
| Google Maps Response Small (prettified) | 1,817 | 1,607 | 1.13× | Win |
| Instruments Small (minified) | 1,572 | 1,098 | 1.43× | Win |
| Instruments Small (prettified) | 2,288 | 1,735 (n/c) | 1.32× | Win |
| Marine IK Small (minified) | 515 | 354 | 1.45× | Win |
| Marine IK Small (prettified) | 1,718 | 1,558 | 1.10× | Win |
| Mesh Small (minified) | 588 | 541 | 1.09× | Win |
| Mesh Small (prettified) | 1,030 | 937 | 1.10× | Win |
| Semantic Scholar Small (minified) | 1,278 | 958 (n/c) | 1.33× | Win |
| Semantic Scholar Small (prettified) | 1,601 (n/c) | 1,341 | 1.19× | Win |
| Twitter Small (minified) | 1,453 | 487 (n/c) | 2.98× | Win |
| Twitter Small (prettified) | 2,034 | 1,262 | 1.61× | Win |
| Update Center Small (minified) | 1,594 | 1,191 | 1.34× | Win |
| Update Center Small (prettified) | 1,702 | 1,383 (n/c) | 1.23× | Win |

#### Reused objects

**Linux / GCC 16.2 (i9-14900KF, AVX2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,100 | 1,695 | 1.24× | Win |
| Apache Builds (prettified) | 2,151 | 2,183 | 0.99× | **Loss** |
| Canada (minified) | 1,197 | 1,074 | 1.11× | Win |
| Canada (prettified) | 2,542 | 2,377 | 1.07× | Win |
| CitmCatalog (minified) | 2,254 | 1,921 | 1.17× | Win |
| CitmCatalog (prettified) | 4,460 | 3,880 | 1.15× | Win |
| Discord (minified) | 2,575 | 1,885 | 1.37× | Win |
| Discord (prettified) | 3,464 | 2,663 | 1.30× | Win |
| Github Events (minified) | 2,238 | 1,991 | 1.12× | Win |
| Github Events (prettified) | 2,483 | 2,350 | 1.06× | Win |
| Google Maps Response (minified) | 1,976 | 1,611 | 1.23× | Win |
| Google Maps Response (prettified) | 3,482 | 3,148 | 1.11× | Win |
| Instruments (minified) | 2,636 | 1,812 | 1.45× | Win |
| Instruments (prettified) | 3,856 | 2,854 | 1.35× | Win |
| Marine IK (minified) | 830 | 820 | 1.01× | Win |
| Marine IK (prettified) | 2,944 | 2,887 | 1.02× | Win |
| Mesh (minified) | 1,433 | 1,288 | 1.11× | Win |
| Mesh (prettified) | 2,200 | 2,048 | 1.07× | Win |
| Semantic Scholar (minified) | 1,856 | 1,748 | 1.06× | Win |
| Semantic Scholar (prettified) | 2,020 | 2,040 | 0.99× | **Loss** |
| Twitter (minified) | 2,210 | 1,929 | 1.15× | Win |
| Twitter (prettified) | 2,710 | 2,533 | 1.07× | Win |
| Update Center (minified) | 1,216 | 1,390 | 0.88× | **Loss** |
| Update Center (prettified) | 1,454 | 1,774 | 0.82× | **Loss** |
| Apache Builds Small (minified) | 2,406 | 1,850 | 1.30× | Win |
| Apache Builds Small (prettified) | 2,736 | 2,391 | 1.14× | Win |
| Canada Small (minified) | 1,129 | 999 | 1.13× | Win |
| Canada Small (prettified) | 2,430 | 2,231 | 1.09× | Win |
| CitmCatalog Small (minified) | 1,746 | 1,357 | 1.29× | Win |
| CitmCatalog Small (prettified) | 2,763 | 2,324 | 1.19× | Win |
| Discord Small (minified) | 2,188 | 1,863 | 1.17× | Win |
| Discord Small (prettified) | 2,685 | 2,486 | 1.08× | Win |
| Github Events Small (minified) | 2,066 | 2,036 | 1.01× | Win |
| Github Events Small (prettified) | 2,385 | 2,491 | 0.96× | **Loss** |
| Google Maps Response Small (minified) | 1,925 | 1,558 | 1.24× | Win |
| Google Maps Response Small (prettified) | 3,361 | 3,056 | 1.10× | Win |
| Instruments Small (minified) | 2,419 | 1,838 | 1.32× | Win |
| Instruments Small (prettified) | 3,601 | 2,932 | 1.23× | Win |
| Marine IK Small (minified) | 987 | 767 | 1.29× | Win |
| Marine IK Small (prettified) | 3,324 | 2,765 | 1.20× | Win |
| Mesh Small (minified) | 1,092 | 846 | 1.29× | Win |
| Mesh Small (prettified) | 1,818 | 1,450 | 1.25× | Win |
| Semantic Scholar Small (minified) | 2,383 | 2,199 | 1.08× | Win |
| Semantic Scholar Small (prettified) | 2,609 | 2,679 | 0.97× | **Loss** |
| Twitter Small (minified) | 2,561 | 2,220 | 1.15× | Win |
| Twitter Small (prettified) | 3,008 | 2,736 | 1.10× | Win |
| Update Center Small (minified) | 3,012 | 3,099 | 0.97× | **Loss** |
| Update Center Small (prettified) | 3,102 | 3,543 | 0.88× | **Loss** |

**macOS / GCC 16.2 (Apple M1, NEON)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,232 | 821 | 1.50× | Win |
| Apache Builds (prettified) | 1,252 | 995 (n/c) | 1.26× | Win |
| Canada (minified) | 590 (n/c) | 487 | 1.21× | Win |
| Canada (prettified) | 1,191 (n/c) | 1,058 | 1.13× | Win |
| CitmCatalog (minified) | 1,136 (n/c) | 879 | 1.29× | Win |
| CitmCatalog (prettified) | 2,127 (n/c) | 2,296 | 0.93× | **Loss** |
| Discord (minified) | 1,585 | 979 | 1.62× | Win |
| Discord (prettified) | 1,810 | 1,379 | 1.31× | Win |
| Github Events (minified) | 1,647 | 1,148 (n/c) | 1.43× | Win |
| Github Events (prettified) | 1,520 | 982 | 1.55× | Win |
| Google Maps Response (minified) | 1,087 (n/c) | 996 (n/c) | 1.09× | Win |
| Google Maps Response (prettified) | 1,526 (n/c) | 1,712 | 0.89× | **Loss** |
| Instruments (minified) | 1,284 (n/c) | 812 | 1.58× | Win |
| Instruments (prettified) | 2,373 | 1,697 | 1.40× | Win |
| Marine IK (minified) | 438 | 450 (n/c) | 0.98× | Tie |
| Marine IK (prettified) | 1,476 (n/c) | 1,413 | 1.04× | Tie |
| Mesh (minified) | 804 | 580 (n/c) | 1.38× | Win |
| Mesh (prettified) | 1,129 (n/c) | 883 | 1.28× | Win |
| Semantic Scholar (minified) | 1,082 | 861 | 1.26× | Win |
| Semantic Scholar (prettified) | 1,195 | 1,051 | 1.14× | Win |
| Twitter (minified) | 1,491 | 1,245 | 1.20× | Win |
| Twitter (prettified) | 2,179 | 1,207 | 1.81× | Win |
| Update Center (minified) | 906 (n/c) | 747 (n/c) | 1.21× | Win |
| Update Center (prettified) | 1,188 | 988 (n/c) | 1.20× | Win |
| Apache Builds Small (minified) | 1,514 (n/c) | 1,134 (n/c) | 1.33× | Win |
| Apache Builds Small (prettified) | 1,820 | 1,322 | 1.38× | Win |
| Canada Small (minified) | 645 | 635 | 1.02× | Tie |
| Canada Small (prettified) | 1,354 | 1,377 | 0.98× | Tie |
| CitmCatalog Small (minified) | 373 (n/c) | 996 | 0.37× | **Loss** |
| CitmCatalog Small (prettified) | 1,754 | 1,362 (n/c) | 1.29× | Win |
| Discord Small (minified) | 1,671 | 1,070 (n/c) | 1.56× | Win |
| Discord Small (prettified) | 1,309 (n/c) | 1,500 (n/c) | 0.87× | **Loss** |
| Github Events Small (minified) | 1,338 | 1,147 | 1.17× | Win |
| Github Events Small (prettified) | 1,688 | 1,524 | 1.11× | Win |
| Google Maps Response Small (minified) | 1,165 | 917 (n/c) | 1.27× | Win |
| Google Maps Response Small (prettified) | 2,033 | 1,733 | 1.17× | Win |
| Instruments Small (minified) | 1,707 | 1,096 | 1.56× | Win |
| Instruments Small (prettified) | 2,131 (n/c) | 1,878 | 1.13× | Win |
| Marine IK Small (minified) | 559 | 497 | 1.13× | Win |
| Marine IK Small (prettified) | 2,158 (n/c) | 1,816 (n/c) | 1.19× | Win |
| Mesh Small (minified) | 737 (n/c) | 554 (n/c) | 1.33× | Win |
| Mesh Small (prettified) | 1,152 | 1,079 | 1.07× | Tie |
| Semantic Scholar Small (minified) | 1,675 | 1,006 | 1.66× | Win |
| Semantic Scholar Small (prettified) | 1,593 | 1,684 | 0.95× | **Loss** |
| Twitter Small (minified) | 1,700 (n/c) | 1,345 | 1.26× | Win |
| Twitter Small (prettified) | 1,942 (n/c) | 1,723 | 1.13× | Win |
| Update Center Small (minified) | 2,034 | 1,737 | 1.17× | Win |
| Update Center Small (prettified) | 2,183 | 1,583 | 1.38× | Win |

With new objects, our two-stage path wins 72 of 96 tests, ties 6 and loses 18. With reused objects, it wins 78, ties 5 and loses 13. Our fused path wins 87, ties 6 and loses 3 with new objects, and wins 90 and ties 6 with reused ones.

### 2.6 Partial reading

`partialRead` is a mode where the skipping of individual members that exist within the JSON document, but not within your intended destinations in C++ structures, is done efficiently, by applying our two-stage architecture. It is meant for when you intend to parse less than the entire document. The sweep has a version of every test document that only reads some of the members, without assuming their order. Both of our paths run it, and simdjson On Demand reads the same members.

We generally don't exclude any potential path when exploring possible "winning paths" when trying to optimize something within a given library, so even though partial reading is the workload that the tape exists for, we also gave the fused path SIMD skipping (§5).

Freshly allocated, the fused path wins 137 of the 144 sparse tests on AVX2. On the M1 it wins 61 of 96, and the tape wins 23. The fused path's largest lead is on minified Marine IK, at 4.1× to 6.0×. §2.8 has the AVX-512 results.

We would say to enable `partialRead` whenever you are parsing documents that appear to run more rapidly with it than with our fused path, in the benchmarks presented here, or when tested on your own hardware.

Against simdjson On Demand, the faster Jsonifier path wins 236 of the 240 freshly allocated tests and ties 4, all on the M1.

In the per-test tables, each cell gives the fused path's throughput divided by the two-stage path's, then the faster Jsonifier path's divided by simdjson On Demand's. Rows marked n/c contain a result that did not converge.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 44 | 2 | 2 | 47 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 0 | 1 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 46 | 0 | 2 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 30 | 8 | 10 | 16 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 31 | 4 | 13 | 28 of 48 |
| **Aggregate** | **198** | **14** | **28** | **187 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 47 / 1 / 0 | 44 / 4 / 0 |
| macOS / Clang 23.1 (Apple M1, NEON) | 45 / 3 / 0 | 39 / 3 / 6 |
| **Aggregate** | **236 / 4 / 0** | **227 / 7 / 6** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.19× / 1.36× | 1.34× / 1.44× | 1.24× / 1.59× | 1.08× / 1.42× (n/c) | 0.96× / 1.12× |
| Apache Builds (prettified) | 1.14× / 1.21× | 1.31× / 1.26× | 1.19× / 1.34× | 0.94× / 1.41× (n/c) | 1.13× / 0.99× (n/c) |
| Canada (minified) | 3.46× / 4.59× | 3.43× / 4.17× | 3.26× / 4.06× | 2.97× / 4.05× (n/c) | 2.87× / 2.44× (n/c) |
| Canada (prettified) | 2.57× / 3.21× | 2.55× / 2.98× | 2.44× / 2.86× | 1.81× / 2.48× (n/c) | 1.54× / 1.31× (n/c) |
| CitmCatalog (minified) | 1.59× / 1.86× | 1.50× / 1.78× | 1.82× / 1.99× | 1.97× / 2.10× (n/c) | 1.59× / 1.76× (n/c) |
| CitmCatalog (prettified) | 1.92× / 2.31× | 1.96× / 2.26× | 1.90× / 2.15× | 1.81× / 1.99× | 1.97× / 2.47× (n/c) |
| Discord (minified) | 1.20× / 1.49× | 1.33× / 1.46× | 1.26× / 1.53× | 1.02× / 1.54× (n/c) | 1.06× / 1.18× (n/c) |
| Discord (prettified) | 1.15× / 1.36× | 1.23× / 1.31× | 1.21× / 1.40× | 1.04× / 1.26× | 0.99× / 0.94× (n/c) |
| Github Events (minified) | 1.27× / 1.83× | 1.43× / 1.69× | 1.35× / 1.73× | 1.07× / 1.92× (n/c) | 1.05× / 1.37× |
| Github Events (prettified) | 1.25× / 1.64× | 1.39× / 1.53× | 1.28× / 1.52× | 1.27× / 1.46× (n/c) | 1.13× / 1.23× |
| Google Maps Response (minified) | 1.15× / 2.19× | 1.17× / 1.34× | 1.02× / 1.31× | 0.83× / 1.44× | 1.08× / 1.23× (n/c) |
| Google Maps Response (prettified) | 0.94× / 1.80× | 1.00× / 1.05× | 0.92× / 1.19× | 0.84× / 1.85× (n/c) | 0.93× / 1.08× |
| Instruments (minified) | 1.62× / 1.86× | 1.51× / 1.51× | 1.44× / 1.57× | 1.46× / 1.53× (n/c) | 1.07× / 1.23× (n/c) |
| Instruments (prettified) | 1.39× / 1.57× | 1.37× / 1.36× | 1.31× / 1.41× | 1.37× / 1.59× | 1.19× / 1.04× (n/c) |
| Marine IK (minified) | 5.99× / 7.02× | 5.67× / 6.98× | 5.61× / 6.68× | 5.27× / 5.12× (n/c) | 4.07× / 5.86× |
| Marine IK (prettified) | 2.70× / 3.21× | 2.43× / 2.70× | 2.51× / 2.88× | 2.69× / 3.23× (n/c) | 2.31× / 2.77× (n/c) |
| Mesh (minified) | 1.29× / 1.61× | 1.40× / 1.67× | 1.48× / 1.63× | 1.57× / 1.82× (n/c) | 1.45× / 1.53× (n/c) |
| Mesh (prettified) | 1.00× / 1.27× | 1.15× / 1.36× | 1.25× / 1.35× | 0.92× / 1.24× (n/c) | 1.20× / 1.37× |
| Semantic Scholar (minified) | 1.24× / 1.44× | 1.31× / 1.43× | 1.29× / 1.43× | 1.14× / 1.42× (n/c) | 1.12× / 1.45× (n/c) |
| Semantic Scholar (prettified) | 1.23× / 1.41× | 1.25× / 1.30× | 1.23× / 1.34× | 1.27× / 1.28× | 1.03× / 1.42× (n/c) |
| Twitter (minified) | 1.36× / 2.30× | 1.38× / 1.69× | 1.33× / 1.70× | 1.19× / 1.43× (n/c) | 0.97× / 1.32× |
| Twitter (prettified) | 1.28× / 2.06× | 1.35× / 1.58× | 1.29× / 1.55× | 1.06× / 1.21× (n/c) | 1.25× / 1.62× (n/c) |
| Update Center (minified) | 1.06× / 1.15× | 1.09× / 1.09× | 1.00× / 1.10× | 0.76× / 1.31× (n/c) | 0.81× / 1.01× (n/c) |
| Update Center (prettified) | 1.10× / 1.10× | 1.06× / 1.05× | 1.03× / 1.08× | 0.85× / 1.10× | 0.78× / 1.14× |
| Apache Builds Small (minified) | 1.12× / 2.02× | 1.58× / 1.78× | 1.45× / 1.81× | 2.83× / 1.75× (n/c) | 0.95× / 1.13× |
| Apache Builds Small (prettified) | 1.03× / 1.61× | 1.27× / 1.34× | 1.25× / 1.43× | 0.92× / 1.43× | 0.95× / 1.09× |
| Canada Small (minified) | 2.12× / 2.80× | 2.69× / 2.89× | 2.41× / 2.92× | 1.75× / 2.16× | 1.99× / 2.25× |
| Canada Small (prettified) | 1.86× / 2.35× | 1.97× / 2.20× | 1.82× / 2.14× | 1.46× / 1.71× | 1.83× / 1.89× |
| CitmCatalog Small (minified) | 1.46× / 1.88× | 1.46× / 1.65× | 1.44× / 1.75× | 1.07× / 1.31× (n/c) | 1.29× / 1.53× (n/c) |
| CitmCatalog Small (prettified) | 1.37× / 1.85× | 1.35× / 1.53× | 1.36× / 1.54× | 1.34× / 2.31× (n/c) | 1.32× / 1.47× |
| Discord Small (minified) | 1.29× / 1.56× | 1.40× / 1.39× | 1.36× / 1.47× | 1.08× / 1.32× (n/c) | 1.05× / 1.15× |
| Discord Small (prettified) | 1.17× / 1.33× (n/c) | 1.28× / 1.20× | 1.25× / 1.28× | 0.99× / 1.14× (n/c) | 1.08× / 1.10× |
| Github Events Small (minified) | 1.13× / 1.46× | 1.43× / 1.51× | 1.30× / 1.58× | 1.03× / 1.22× (n/c) | 0.91× / 1.21× |
| Github Events Small (prettified) | 1.12× / 1.33× | 1.28× / 1.23× | 1.13× / 1.28× | 1.01× / 1.37× | 1.00× / 1.03× |
| Google Maps Response Small (minified) | 1.22× / 2.18× | 1.25× / 1.36× | 1.11× / 1.38× | 1.01× / 1.14× | 0.85× / 1.21× |
| Google Maps Response Small (prettified) | 0.96× / 1.69× | 1.07× / 1.08× | 0.94× / 1.13× | 1.03× / 1.25× | 0.93× / 1.32× (n/c) |
| Instruments Small (minified) | 1.73× / 1.92× | 1.66× / 1.64× | 1.62× / 1.83× | 1.36× / 1.68× (n/c) | 1.40× / 1.63× |
| Instruments Small (prettified) | 1.41× / 1.54× | 1.42× / 1.37× | 1.34× / 1.50× | 1.18× / 1.31× (n/c) | 1.35× / 1.39× |
| Marine IK Small (minified) | 2.38× / 2.88× | 2.84× / 2.92× | 2.76× / 3.00× | 2.84× / 2.70× | 2.62× / 2.98× (n/c) |
| Marine IK Small (prettified) | 1.77× / 2.20× | 2.02× / 2.11× | 1.84× / 2.03× | 1.73× / 1.97× (n/c) | 1.67× / 1.73× |
| Mesh Small (minified) | 1.24× / 2.18× | 1.27× / 1.51× | 1.27× / 1.54× | 0.91× / 1.38× (n/c) | 1.10× / 1.52× |
| Mesh Small (prettified) | 1.00× / 1.67× | 1.13× / 1.32× | 1.16× / 1.32× | 1.07× / 1.38× | 1.11× / 1.48× |
| Semantic Scholar Small (minified) | 1.16× / 1.71× | 1.45× / 1.52× | 1.25× / 1.50× | 2.75× / 1.48× (n/c) | 0.83× / 1.34× |
| Semantic Scholar Small (prettified) | 1.09× / 1.55× | 1.22× / 1.18× | 1.09× / 1.24× | 0.94× / 1.70× | 0.89× / 1.09× |
| Twitter Small (minified) | 1.16× / 1.52× | 1.26× / 1.35× | 1.20× / 1.36× | 0.99× / 1.37× | 2.87× / 1.23× (n/c) |
| Twitter Small (prettified) | 1.13× / 1.36× | 1.20× / 1.20× | 1.09× / 1.22× | 1.31× / 1.44× (n/c) | 1.19× / 1.17× |
| Update Center Small (minified) | 1.14× / 1.30× | 1.34× / 1.30× | 1.12× / 1.26× | 0.93× / 1.04× (n/c) | 0.37× / 1.11× |
| Update Center Small (prettified) | 1.10× / 1.14× | 1.24× / 1.10× | 1.15× / 1.19× | 0.74× / 1.47× (n/c) | 0.86× / 1.01× |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 45 | 0 | 3 | 47 of 48 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 47 | 0 | 1 | 48 of 48 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 45 | 0 | 3 | 48 of 48 |
| macOS / GCC 16.2 (Apple M1, NEON) | 29 | 7 | 12 | 15 of 48 |
| macOS / Clang 23.1 (Apple M1, NEON) | 33 | 3 | 12 | 31 of 48 |
| **Aggregate** | **199** | **10** | **31** | **189 of 240** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 48 / 0 / 0 | 48 / 0 / 0 |
| macOS / GCC 16.2 (Apple M1, NEON) | 48 / 0 / 0 | 43 / 3 / 2 |
| macOS / Clang 23.1 (Apple M1, NEON) | 46 / 1 / 1 | 39 / 2 / 7 |
| **Aggregate** | **238 / 1 / 1** | **226 / 5 / 9** |

| Sparse test | Windows / MSVC | Linux / Clang | Linux / GCC | macOS / GCC | macOS / Clang |
|---|---|---|---|---|---|
| Apache Builds (minified) | 1.29× / 1.48× | 1.44× / 1.46× | 1.35× / 1.68× | 0.81× / 1.82× | 1.05× / 1.16× (n/c) |
| Apache Builds (prettified) | 1.17× / 1.23× | 1.38× / 1.20× | 1.21× / 1.33× | 1.00× / 1.45× (n/c) | 1.05× / 1.10× (n/c) |
| Canada (minified) | 3.30× / 4.30× | 3.42× / 4.21× | 3.22× / 4.06× | 2.80× / 3.25× (n/c) | 2.92× / 4.21× (n/c) |
| Canada (prettified) | 2.64× / 3.32× | 2.58× / 3.01× | 2.45× / 2.87× | 2.51× / 2.08× (n/c) | 1.37× / 1.71× (n/c) |
| CitmCatalog (minified) | 1.63× / 1.89× | 1.53× / 1.79× | 1.83× / 1.99× | 2.00× / 2.26× (n/c) | 1.67× / 1.81× |
| CitmCatalog (prettified) | 1.91× / 2.33× | 1.97× / 2.25× | 1.91× / 2.18× | 1.62× / 2.08× (n/c) | 2.41× / 2.15× (n/c) |
| Discord (minified) | 1.27× / 1.49× | 1.44× / 1.55× | 1.33× / 1.60× | 1.02× / 1.84× (n/c) | 1.24× / 1.20× (n/c) |
| Discord (prettified) | 1.17× / 1.29× | 1.31× / 1.34× | 1.24× / 1.43× | 1.28× / 1.47× | 1.16× / 1.25× (n/c) |
| Github Events (minified) | 1.29× / 1.69× | 1.43× / 1.68× | 1.37× / 1.72× | 0.86× / 1.72× (n/c) | 1.20× / 1.22× (n/c) |
| Github Events (prettified) | 1.29× / 1.52× | 1.41× / 1.51× | 1.29× / 1.50× | 1.02× / 1.23× (n/c) | 1.08× / 1.24× |
| Google Maps Response (minified) | 1.18× / 2.29× | 1.18× / 1.34× | 1.02× / 1.28× | 0.88× / 1.30× (n/c) | 1.12× / 1.30× (n/c) |
| Google Maps Response (prettified) | 0.97× / 1.77× | 0.98× / 1.04× | 0.91× / 1.16× | 1.02× / 1.35× (n/c) | 0.77× / 1.17× |
| Instruments (minified) | 1.71× / 1.87× | 1.54× / 1.52× | 1.46× / 1.57× | 1.49× / 1.53× | 1.75× / 1.56× |
| Instruments (prettified) | 1.43× / 1.55× | 1.38× / 1.33× | 1.32× / 1.44× | 1.36× / 1.67× | 1.43× / 1.07× (n/c) |
| Marine IK (minified) | 6.14× / 7.28× | 5.67× / 7.00× | 5.60× / 6.64× | 6.26× / 5.07× | 5.56× / 7.40× |
| Marine IK (prettified) | 2.78× / 3.19× | 2.41× / 2.67× | 2.51× / 2.87× | 2.26× / 2.58× (n/c) | 2.10× / 2.92× |
| Mesh (minified) | 1.32× / 1.54× | 1.42× / 1.61× | 1.49× / 1.55× | 1.83× / 2.20× | 1.40× / 1.59× |
| Mesh (prettified) | 1.03× / 1.18× | 1.16× / 1.30× | 1.26× / 1.28× | 1.30× / 1.55× (n/c) | 1.16× / 1.37× |
| Semantic Scholar (minified) | 1.27× / 1.50× | 1.33× / 1.41× | 1.33× / 1.43× | 1.33× / 1.56× (n/c) | 1.01× / 1.47× |
| Semantic Scholar (prettified) | 1.24× / 1.44× | 1.26× / 1.28× | 1.25× / 1.34× | 1.23× / 1.18× (n/c) | 1.14× / 1.59× (n/c) |
| Twitter (minified) | 1.39× / 2.34× | 1.41× / 1.74× | 1.33× / 1.72× | 1.27× / 1.54× | 1.11× / 1.49× |
| Twitter (prettified) | 1.34× / 2.09× | 1.37× / 1.61× | 1.29× / 1.57× | 1.35× / 1.26× (n/c) | 1.20× / 1.55× |
| Update Center (minified) | 1.03× / 1.13× | 1.06× / 1.03× | 0.97× / 1.08× | 0.67× / 1.57× (n/c) | 0.69× / 1.24× |
| Update Center (prettified) | 1.07× / 1.10× | 1.06× / 1.00× | 1.00× / 1.07× | 0.66× / 1.29× | 0.78× / 1.19× |
| Apache Builds Small (minified) | 1.17× / 1.41× | 1.59× / 1.49× | 1.47× / 1.70× | 0.70× / 1.74× (n/c) | 0.86× / 1.15× |
| Apache Builds Small (prettified) | 1.03× / 1.10× | 1.24× / 1.15× | 1.26× / 1.31× | 0.86× / 1.33× | 0.93× / 0.94× |
| Canada Small (minified) | 2.61× / 3.35× | 2.75× / 3.02× | 2.45× / 3.01× | 2.02× / 2.19× (n/c) | 1.99× / 2.23× |
| Canada Small (prettified) | 1.96× / 2.43× | 2.00× / 2.24× | 1.82× / 2.17× | 1.94× / 2.24× (n/c) | 1.60× / 1.78× |
| CitmCatalog Small (minified) | 1.49× / 1.76× | 1.47× / 1.61× | 1.43× / 1.70× | 1.38× / 4.95× | 1.22× / 1.38× |
| CitmCatalog Small (prettified) | 1.44× / 1.81× | 1.37× / 1.48× | 1.35× / 1.47× | 1.41× / 1.63× (n/c) | 1.37× / 1.36× |
| Discord Small (minified) | 1.33× / 1.36× | 1.43× / 1.30× | 1.36× / 1.41× | 1.34× / 1.45× (n/c) | 1.00× / 1.09× |
| Discord Small (prettified) | 1.21× / 1.14× | 1.29× / 1.14× | 1.25× / 1.22× | 2.67× / 1.16× (n/c) | 1.06× / 1.00× |
| Github Events Small (minified) | 1.15× / 1.41× | 1.45× / 1.46× | 1.29× / 1.43× | 1.08× / 1.31× (n/c) | 0.95× / 1.09× |
| Github Events Small (prettified) | 1.15× / 1.27× | 1.31× / 1.22× | 1.16× / 1.23× | 0.92× / 1.15× (n/c) | 0.97× / 1.24× (n/c) |
| Google Maps Response Small (minified) | 1.14× / 2.05× | 1.24× / 1.34× | 1.08× / 1.34× | 0.91× / 1.09× (n/c) | 0.87× / 1.28× |
| Google Maps Response Small (prettified) | 0.94× / 1.66× | 1.09× / 1.08× | 0.95× / 1.09× | 1.00× / 1.53× (n/c) | 0.81× / 1.15× (n/c) |
| Instruments Small (minified) | 1.78× / 1.82× | 1.74× / 1.63× | 1.64× / 1.76× | 1.30× / 1.40× | 1.33× / 1.44× |
| Instruments Small (prettified) | 1.32× / 1.40× | 1.42× / 1.30× | 1.33× / 1.41× | 1.49× / 1.45× (n/c) | 1.30× / 1.33× |
| Marine IK Small (minified) | 2.62× / 3.22× | 2.89× / 3.00× | 2.79× / 2.98× | 2.43× / 2.47× (n/c) | 2.75× / 2.67× (n/c) |
| Marine IK Small (prettified) | 1.86× / 2.31× | 2.02× / 2.13× | 1.80× / 1.98× | 5.22× / 5.96× | 1.64× / 1.72× |
| Mesh Small (minified) | 1.21× / 1.20× (n/c) | 1.29× / 1.39× | 1.34× / 1.42× | 1.47× / 1.37× (n/c) | 1.19× / 1.35× |
| Mesh Small (prettified) | 0.97× / 1.06× | 1.13× / 1.15× | 1.18× / 1.17× | 1.05× / 1.11× | 1.16× / 1.20× |
| Semantic Scholar Small (minified) | 1.20× / 1.76× | 1.44× / 1.50× | 1.29× / 1.46× | 0.89× / 1.51× (n/c) | 1.07× / 1.14× |
| Semantic Scholar Small (prettified) | 1.15× / 1.57× | 1.24× / 1.17× | 1.10× / 1.23× | 1.00× / 1.27× | 0.88× / 1.18× (n/c) |
| Twitter Small (minified) | 1.13× / 1.56× | 1.27× / 1.36× | 1.21× / 1.36× | 1.11× / 1.39× (n/c) | 1.19× / 1.36× (n/c) |
| Twitter Small (prettified) | 1.17× / 1.43× | 1.18× / 1.19× | 1.07× / 1.20× | 1.14× / 1.29× (n/c) | 1.08× / 1.13× |
| Update Center Small (minified) | 1.16× / 1.33× | 1.36× / 1.32× | 1.16× / 1.29× | 0.80× / 1.28× | 0.69× / 1.41× (n/c) |
| Update Center Small (prettified) | 1.13× / 1.20× | 1.29× / 1.13× | 1.16× / 1.18× | 0.76× / 1.22× (n/c) | 0.82× / 1.14× |

### 2.7 Validation

The sweep's "Validate" test checks that a 617 KiB document is well-formed, without storing anything, against Glaze's validator. simdjson is not registered for it, and it runs freshly allocated only. Jsonifier uses a separate validator here that builds no tape, unless it has to locate an error. It wins on all five builds, by 1.06× to 2.64×:

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (i9-14900KF, AVX2) | 5,202 | 2,504 | 2.08× | Win |
| Linux / Clang 24.0 (i9-14900KF, AVX2) | 5,108 | 2,636 | 1.94× | Win |
| Linux / GCC 16.2 (i9-14900KF, AVX2) | 5,723 | 2,169 | 2.64× | Win |
| macOS / GCC 16.2 (Apple M1, NEON) | 1,665 (n/c) | 1,567 | 1.06× | Win |
| macOS / Clang 23.1 (Apple M1, NEON) | 2,055 (n/c) | 1,427 | 1.44× | Win |

### 2.8 AVX-512 builds

At one point we performed poorly on Intel CPUs compared to AMD for AVX-512, and we wanted to ensure that we covered our bases across both microarchitectures. So the same tests also ran on six AVX-512 builds, with MSVC, Clang and GCC on each.

On full parses the fused path wins 241 of 288 tests, ties 14 and loses 33, mostly on the same number-heavy documents as before. Against simdjson, the faster Jsonifier path wins 316 of 318, ties 1 and loses 1.

On partial reads the tape does much better than it does on AVX2: it wins 86 of 288, while the fused path wins 186 and ties 16.

Against simdjson's reflection reader, our two-stage path wins 36 of 48 on AMD, with 1 tie, and 35 of 48 on Intel, with 2 ties. All of these are with freshly allocated objects, and the reused results are in the tables below.

- **AMD:** EPYC 9V45 (Zen 5), from the Json-Performance branch `benchmarking-avx512-amd-main`.
- **Intel:** Xeon 6975P-C on Linux and Xeon Platinum 8573C, an older one, on Windows, from `benchmarking-avx512-intel-main`.
- **Versions:** the same compilers and commits as §2.1. The sweep ran on January 1, 2027.
- **Comparing:** these are shared virtual machines with different CPUs, so only compare results within one build, and not against the AVX2 ones.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 38 | 4 | 6 | 45 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 38 | 4 | 6 | 46 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 41 | 1 | 6 | 47 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 39 | 3 | 6 | 46 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 40 | 2 | 6 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 45 | 0 | 3 | 48 of 48 |
| **Aggregate** | **241** | **14** | **33** | **280 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 51 / 1 / 1 | 51 / 1 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 52 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 53 / 0 / 0 | 53 / 0 / 0 |
| **Aggregate** | **316 / 1 / 1** | **315 / 1 / 2** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,768 | n/a | 180 | n/a | n/a | Win |
| Double (POD) | 256 (n/c) | n/a | 130 | n/a | n/a | Win |
| Int64 (POD) | 597 (n/c) | n/a | 70 (n/c) | n/a | n/a | Win |
| String (POD) | 297 | n/a | 245 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 610 | n/a | 83 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 879 | 820 | 737 | 1.07× | Fused | Win |
| Apache Builds (prettified) | 1,071 | 994 | 970 | 1.08× | Fused | Win |
| Canada (minified) | 221 | 223 (n/c) | 188 (n/c) | 0.99× | Tie | Win |
| Canada (prettified) | 494 | 502 | 437 | 0.98× | Tie | Win |
| CitmCatalog (minified) | 1,228 | 973 | 597 | 1.26× | Fused | Win |
| CitmCatalog (prettified) | 2,222 | 2,056 | 1,284 | 1.08× | Fused | Win |
| Discord (minified) | 1,237 | 1,007 | 753 | 1.23× | Fused | Win |
| Discord (prettified) | 1,493 | 1,401 | 1,121 | 1.07× | Fused | Win |
| Github Events (minified) | 1,104 | 956 | 614 | 1.16× | Fused | Win |
| Github Events (prettified) | 1,171 | 1,104 | 770 | 1.06× | Fused | Win |
| Google Maps Response (minified) | 1,286 | 1,085 | 635 | 1.18× | Fused | Win |
| Google Maps Response (prettified) | 2,332 | 2,049 | 1,323 | 1.14× | Fused | Win |
| Instruments (minified) | 1,553 | 1,171 | 785 | 1.33× | Fused | Win |
| Instruments (prettified) | 2,005 | 1,905 | 1,314 | 1.05× | Fused | Win |
| Marine IK (minified) | 624 | 553 | 205 | 1.13× | Fused | Win |
| Marine IK (prettified) | 1,655 | 1,963 | 785 | 0.84× | Two-stage | Win |
| Mesh (minified) | 1,102 | 1,023 | 560 | 1.08× | Fused | Win |
| Mesh (prettified) | 1,312 | 1,620 | 867 | 0.81× | Two-stage | Win |
| Semantic Scholar (minified) | 400 (n/c) | 416 (n/c) | 412 (n/c) | 0.96× | Tie | Tie |
| Semantic Scholar (prettified) | 601 (n/c) | 546 (n/c) | 490 (n/c) | 1.10× | Fused | Win |
| Twitter (minified) | 1,280 | 1,095 | 1,060 | 1.17× | Fused | Win |
| Twitter (prettified) | 1,462 | 1,407 | 1,369 | 1.04× | Fused | Win |
| Update Center (minified) | 674 | 623 | 581 | 1.08× | Fused | Win |
| Update Center (prettified) | 789 | 789 | 756 | 1.00× | Tie | Win |
| Apache Builds Small (minified) | 1,189 | 1,079 | 807 | 1.10× | Fused | Win |
| Apache Builds Small (prettified) | 1,400 | 1,241 | 986 | 1.13× | Fused | Win |
| Canada Small (minified) | 239 | 243 | 184 | 0.99× | Two-stage | Win |
| Canada Small (prettified) | 543 | 559 | 404 | 0.97× | Two-stage | Win |
| CitmCatalog Small (minified) | 628 | 539 | 426 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 992 | 924 | 761 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,129 | 927 | 670 | 1.22× | Fused | Win |
| Discord Small (prettified) | 1,318 | 1,208 | 901 | 1.09× | Fused | Win |
| Github Events Small (minified) | 1,162 | 1,017 | 630 | 1.14× | Fused | Win |
| Github Events Small (prettified) | 1,267 | 1,166 | 797 | 1.09× | Fused | Win |
| Google Maps Response Small (minified) | 1,266 | 1,047 | 620 | 1.21× | Fused | Win |
| Google Maps Response Small (prettified) | 2,108 | 1,909 | 1,273 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,457 | 1,086 | 756 | 1.34× | Fused | Win |
| Instruments Small (prettified) | 1,847 | 1,776 | 1,285 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 231 | 222 | 183 | 1.04× | Fused | Win |
| Marine IK Small (prettified) | 792 | 840 | 721 | 0.94× | Two-stage | Win |
| Mesh Small (minified) | 276 | 270 | 184 | 1.02× | Fused | Win |
| Mesh Small (prettified) | 437 | 480 | 330 | 0.91× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,508 | 1,318 | 1,025 | 1.14× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,582 | 1,555 | 1,223 | 1.02× | Fused | Win |
| Twitter Small (minified) | 1,557 | 1,273 | 1,452 | 1.22× | Fused | Win |
| Twitter Small (prettified) | 1,721 | 1,556 | 1,840 | 1.11× | Fused | Loss |
| Update Center Small (minified) | 1,403 | 1,248 | 1,148 | 1.12× | Fused | Win |
| Update Center Small (prettified) | 1,452 | 1,420 | 1,350 | 1.02× | Fused | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 3,038 | n/a | 492 | n/a | n/a | Win |
| Double (POD) | 798 | n/a | 434 | n/a | n/a | Win |
| Int64 (POD) | 580 | n/a | 242 | n/a | n/a | Win |
| String (POD) | 1,784 | n/a | 1,135 | n/a | n/a | Win |
| Uint64 (POD) | 614 | n/a | 242 | n/a | n/a | Win |
| Apache Builds (minified) | 1,525 | 1,453 | 1,265 | 1.05× | Fused | Win |
| Apache Builds (prettified) | 1,920 | 1,695 | 1,661 | 1.13× | Fused | Win |
| Canada (minified) | 854 | 850 | 726 | 1.00× | Tie | Win |
| Canada (prettified) | 1,848 | 1,820 | 1,733 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,968 | 1,730 | 1,369 | 1.14× | Fused | Win |
| CitmCatalog (prettified) | 3,545 | 3,546 | 2,908 | 1.00× | Tie | Win |
| Discord (minified) | 2,242 | 2,038 | 1,461 | 1.10× | Fused | Win |
| Discord (prettified) | 2,774 | 2,630 | 2,089 | 1.05× | Fused | Win |
| Github Events (minified) | 2,052 | 1,795 | 1,523 | 1.14× | Fused | Win |
| Github Events (prettified) | 2,202 | 2,104 | 1,893 | 1.05× | Fused | Win |
| Google Maps Response (minified) | 2,191 | 1,928 | 1,274 | 1.14× | Fused | Win |
| Google Maps Response (prettified) | 3,524 | 3,141 | 2,516 | 1.12× | Fused | Win |
| Instruments (minified) | 2,665 | 2,494 | 1,640 | 1.07× | Fused | Win |
| Instruments (prettified) | 3,784 | 3,722 | 2,622 | 1.02× | Fused | Win |
| Marine IK (minified) | 871 | 760 | 683 | 1.15× | Fused | Win |
| Marine IK (prettified) | 2,481 | 2,584 | 2,431 | 0.96× | Two-stage | Win |
| Mesh (minified) | 1,415 | 1,383 | 1,175 | 1.02× | Fused | Win |
| Mesh (prettified) | 2,000 | 2,155 | 1,842 | 0.93× | Two-stage | Win |
| Semantic Scholar (minified) | 1,051 (n/c) | 934 | 902 | 1.13× | Fused | Win |
| Semantic Scholar (prettified) | 1,499 | 1,353 (n/c) | 1,200 (n/c) | 1.11× | Fused | Win |
| Twitter (minified) | 1,904 | 1,782 | 1,699 | 1.07× | Fused | Win |
| Twitter (prettified) | 2,360 | 2,409 | 2,213 | 0.98× | Two-stage | Win |
| Update Center (minified) | 1,190 | 1,038 | 923 | 1.15× | Fused | Win |
| Update Center (prettified) | 1,395 | 1,226 | 1,235 | 1.14× | Fused | Win |
| Apache Builds Small (minified) | 3,283 | 2,792 | 2,091 | 1.18× | Fused | Win |
| Apache Builds Small (prettified) | 3,196 | 3,051 | 2,611 | 1.05× | Fused | Win |
| Canada Small (minified) | 955 | 933 | 741 | 1.02× | Fused | Win |
| Canada Small (prettified) | 1,970 | 1,938 | 1,699 | 1.02× | Fused | Win |
| CitmCatalog Small (minified) | 1,909 | 1,579 | 1,316 | 1.21× | Fused | Win |
| CitmCatalog Small (prettified) | 2,638 | 2,618 | 2,309 | 1.01× | Tie | Win |
| Discord Small (minified) | 2,139 | 1,949 | 1,459 | 1.10× | Fused | Win |
| Discord Small (prettified) | 2,488 | 2,470 | 1,922 | 1.01× | Tie | Win |
| Github Events Small (minified) | 2,518 | 2,175 | 1,630 | 1.16× | Fused | Win |
| Github Events Small (prettified) | 2,616 | 2,646 | 1,959 | 0.99× | Two-stage | Win |
| Google Maps Response Small (minified) | 2,381 | 2,009 | 1,308 | 1.19× | Fused | Win |
| Google Maps Response Small (prettified) | 3,698 | 3,219 | 2,626 | 1.15× | Fused | Win |
| Instruments Small (minified) | 2,798 | 2,526 | 1,562 | 1.11× | Fused | Win |
| Instruments Small (prettified) | 3,991 | 3,944 | 2,508 | 1.01× | Fused | Win |
| Marine IK Small (minified) | 1,043 | 906 | 608 | 1.15× | Fused | Win |
| Marine IK Small (prettified) | 2,854 | 3,136 | 2,232 | 0.91× | Two-stage | Win |
| Mesh Small (minified) | 1,230 | 1,136 | 842 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 1,814 | 1,936 | 1,481 | 0.94× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,740 | 2,928 | 2,134 | 1.28× | Fused | Win |
| Semantic Scholar Small (prettified) | 4,078 | 3,642 | 2,543 | 1.12× | Fused | Win |
| Twitter Small (minified) | 2,749 | 2,359 | 2,187 | 1.17× | Fused | Win |
| Twitter Small (prettified) | 3,140 | 2,976 | 2,703 | 1.06× | Fused | Win |
| Update Center Small (minified) | 4,215 | 3,151 | 2,934 | 1.34× | Fused | Win |
| Update Center Small (prettified) | 4,180 | 3,418 | 3,332 | 1.22× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,621 | n/a | 522 | n/a | n/a | Win |
| Double (POD) | 816 | n/a | 450 | n/a | n/a | Win |
| Int64 (POD) | 772 | n/a | 263 | n/a | n/a | Win |
| String (POD) | 1,845 | n/a | 1,130 | n/a | n/a | Win |
| Uint64 (POD) | 753 | n/a | 260 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 1,670 | 1,576 | 1,362 | 1.06× | Fused | Win |
| Apache Builds (prettified) | 2,004 | 1,808 | 1,802 | 1.11× | Fused | Win |
| Canada (minified) | 1,011 | 969 | 797 | 1.04× | Fused | Win |
| Canada (prettified) | 2,069 | 2,075 | 1,791 | 1.00× | Tie | Win |
| CitmCatalog (minified) | 2,429 | 2,119 | 1,585 | 1.15× | Fused | Win |
| CitmCatalog (prettified) | 4,089 | 4,286 | 3,271 | 0.95× | Two-stage | Win |
| Discord (minified) | 2,521 | 2,218 | 1,597 | 1.14× | Fused | Win |
| Discord (prettified) | 3,134 | 2,939 | 2,259 | 1.07× | Fused | Win |
| Github Events (minified) | 2,140 | 1,711 | 1,731 | 1.25× | Fused | Win |
| Github Events (prettified) | 2,466 | 1,895 | 2,107 | 1.30× | Fused | Win |
| Google Maps Response (minified) | 2,242 | 2,091 | 1,337 | 1.07× | Fused | Win |
| Google Maps Response (prettified) | 3,815 | 3,406 | 2,635 | 1.12× | Fused | Win |
| Instruments (minified) | 2,819 | 2,696 | 1,555 | 1.05× | Fused | Win |
| Instruments (prettified) | 3,954 | 3,831 | 2,399 | 1.03× | Fused | Win |
| Marine IK (minified) | 865 (n/c) | 800 | 691 | 1.08× | Fused | Win |
| Marine IK (prettified) | 2,859 | 2,840 | 2,484 | 1.01× | Fused | Win |
| Mesh (minified) | 1,564 | 1,337 | 1,231 | 1.17× | Fused | Win |
| Mesh (prettified) | 2,086 | 2,116 | 1,852 | 0.99× | Two-stage | Win |
| Semantic Scholar (minified) | 1,619 | 1,324 | 1,210 | 1.22× | Fused | Win |
| Semantic Scholar (prettified) | 1,677 | 1,414 | 1,397 | 1.19× | Fused | Win |
| Twitter (minified) | 2,143 | 1,722 | 1,564 | 1.24× | Fused | Win |
| Twitter (prettified) | 2,567 | 2,244 | 2,037 | 1.14× | Fused | Win |
| Update Center (minified) | 1,150 | 960 | 912 | 1.20× | Fused | Win |
| Update Center (prettified) | 1,383 | 1,133 | 1,176 | 1.22× | Fused | Win |
| Apache Builds Small (minified) | 2,797 | 2,626 | 2,105 | 1.07× | Fused | Win |
| Apache Builds Small (prettified) | 3,057 | 2,699 | 2,579 | 1.13× | Fused | Win |
| Canada Small (minified) | 983 | 941 | 770 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,988 | 2,106 | 1,811 | 0.94× | Two-stage | Win |
| CitmCatalog Small (minified) | 2,197 | 1,766 | 1,328 | 1.24× | Fused | Win |
| CitmCatalog Small (prettified) | 3,019 | 2,838 | 2,250 | 1.06× | Fused | Win |
| Discord Small (minified) | 2,228 | 1,870 | 1,388 | 1.19× | Fused | Win |
| Discord Small (prettified) | 2,486 | 2,273 | 1,837 | 1.09× | Fused | Win |
| Github Events Small (minified) | 2,573 | 1,894 | 1,735 | 1.36× | Fused | Win |
| Github Events Small (prettified) | 2,534 | 2,198 | 2,278 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 2,544 | 2,138 | 1,360 | 1.19× | Fused | Win |
| Google Maps Response Small (prettified) | 3,782 | 3,455 | 2,681 | 1.09× | Fused | Win |
| Instruments Small (minified) | 1,897 | 2,493 | 1,304 | 0.76× | Two-stage | Win |
| Instruments Small (prettified) | 3,989 | 3,854 | 2,219 | 1.03× | Fused | Win |
| Marine IK Small (minified) | 1,036 | 898 | 589 | 1.15× | Fused | Win |
| Marine IK Small (prettified) | 2,748 | 2,990 | 2,140 | 0.92× | Two-stage | Win |
| Mesh Small (minified) | 1,324 | 1,218 | 797 | 1.09× | Fused | Win |
| Mesh Small (prettified) | 1,695 | 2,048 | 1,377 | 0.83× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,189 | 2,580 | 2,095 | 1.24× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,326 | 2,729 | 2,626 | 1.22× | Fused | Win |
| Twitter Small (minified) | 2,743 | 2,209 | 1,746 | 1.24× | Fused | Win |
| Twitter Small (prettified) | 3,004 | 2,497 | 2,239 | 1.20× | Fused | Win |
| Update Center Small (minified) | 3,947 | 2,729 | 2,650 | 1.45× | Fused | Win |
| Update Center Small (prettified) | 3,980 | 2,777 | 3,074 | 1.43× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 832 | n/a | 220 | n/a | n/a | Win |
| Double (POD) | 377 | n/a | 224 | n/a | n/a | Win |
| Int64 (POD) | 363 | n/a | 139 | n/a | n/a | Win |
| String (POD) | 543 | n/a | 417 (n/c) | n/a | n/a | Win |
| Uint64 (POD) | 386 | n/a | 142 | n/a | n/a | Win |
| Apache Builds (minified) | 545 | 486 | 401 | 1.12× | Fused | Win |
| Apache Builds (prettified) | 673 | 588 | 509 | 1.14× | Fused | Win |
| Canada (minified) | 360 | 366 | 245 | 0.98× | Two-stage | Win |
| Canada (prettified) | 795 | 803 | 570 | 0.99× | Tie | Win |
| CitmCatalog (minified) | 918 | 725 | 378 | 1.27× | Fused | Win |
| CitmCatalog (prettified) | 1,522 | 1,479 | 763 | 1.03× | Fused | Win |
| Discord (minified) | 746 | 621 | 429 | 1.20× | Fused | Win |
| Discord (prettified) | 883 | 857 | 622 | 1.03× | Fused | Win |
| Github Events (minified) | 633 | 576 | 411 | 1.10× | Fused | Win |
| Github Events (prettified) | 730 | 657 | 493 | 1.11× | Fused | Win |
| Google Maps Response (minified) | 896 | 778 | 346 | 1.15× | Fused | Win |
| Google Maps Response (prettified) | 1,479 | 1,317 | 712 | 1.12× | Fused | Win |
| Instruments (minified) | 1,226 | 886 | 530 | 1.38× | Fused | Win |
| Instruments (prettified) | 1,608 | 1,411 | 836 | 1.14× | Fused | Win |
| Marine IK (minified) | 388 | 349 | 221 | 1.11× | Fused | Win |
| Marine IK (prettified) | 1,051 | 1,282 | 825 | 0.82× | Two-stage | Win |
| Mesh (minified) | 700 | 644 | 516 | 1.09× | Fused | Win |
| Mesh (prettified) | 825 | 1,011 | 812 | 0.82× | Two-stage | Win |
| Semantic Scholar (minified) | 468 | 407 (n/c) | 375 (n/c) | 1.15× | Fused | Win |
| Semantic Scholar (prettified) | 515 (n/c) | 475 (n/c) | 428 | 1.08× | Fused | Win |
| Twitter (minified) | 802 | 673 | 547 | 1.19× | Fused | Win |
| Twitter (prettified) | 916 | 856 | 704 | 1.07× | Fused | Win |
| Update Center (minified) | 435 | 383 | 314 | 1.14× | Fused | Win |
| Update Center (prettified) | 529 | 478 | 416 | 1.11× | Fused | Win |
| Apache Builds Small (minified) | 884 | 803 | 498 | 1.10× | Fused | Win |
| Apache Builds Small (prettified) | 994 | 927 | 630 | 1.07× | Fused | Win |
| Canada Small (minified) | 341 | 344 | 209 | 0.99× | Tie | Win |
| Canada Small (prettified) | 764 | 793 | 473 | 0.96× | Two-stage | Win |
| CitmCatalog Small (minified) | 532 | 445 | 342 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 779 | 767 | 599 | 1.02× | Fused | Win |
| Discord Small (minified) | 745 | 650 | 442 | 1.15× | Fused | Win |
| Discord Small (prettified) | 854 | 853 | 575 | 1.00× | Tie | Win |
| Github Events Small (minified) | 776 | 679 | 431 | 1.14× | Fused | Win |
| Github Events Small (prettified) | 847 | 787 | 544 | 1.08× | Fused | Win |
| Google Maps Response Small (minified) | 883 | 692 | 368 | 1.28× | Fused | Win |
| Google Maps Response Small (prettified) | 1,431 | 1,291 | 740 | 1.11× | Fused | Win |
| Instruments Small (minified) | 1,382 | 958 | 526 | 1.44× | Fused | Win |
| Instruments Small (prettified) | 1,641 | 1,458 | 861 | 1.12× | Fused | Win |
| Marine IK Small (minified) | 306 | 277 | 182 | 1.10× | Fused | Win |
| Marine IK Small (prettified) | 889 | 1,037 | 682 | 0.86× | Two-stage | Win |
| Mesh Small (minified) | 420 | 380 | 188 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 548 | 644 | 334 | 0.85× | Two-stage | Win |
| Semantic Scholar Small (minified) | 900 | 793 | 569 | 1.14× | Fused | Win |
| Semantic Scholar Small (prettified) | 972 | 903 | 705 | 1.08× | Fused | Win |
| Twitter Small (minified) | 1,014 | 810 | 778 | 1.25× | Fused | Win |
| Twitter Small (prettified) | 1,058 | 992 | 1,001 | 1.07× | Fused | Win |
| Update Center Small (minified) | 933 | 829 | 772 | 1.12× | Fused | Win |
| Update Center Small (prettified) | 995 | 935 | 878 | 1.06× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,228 | n/a | 394 | n/a | n/a | Win |
| Double (POD) | 607 | n/a | 327 | n/a | n/a | Win |
| Int64 (POD) | 557 | n/a | 181 | n/a | n/a | Win |
| String (POD) | 1,555 | n/a | 1,118 | n/a | n/a | Win |
| Uint64 (POD) | 578 | n/a | 197 | n/a | n/a | Win |
| Apache Builds (minified) | 1,391 | 1,064 | 1,069 | 1.31× | Fused | Win |
| Apache Builds (prettified) | 1,584 | 1,340 | 1,379 | 1.18× | Fused | Win |
| Canada (minified) | 768 | 739 | 627 | 1.04× | Fused | Win |
| Canada (prettified) | 1,612 | 1,575 | 1,412 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,563 | 1,291 | 1,036 | 1.21× | Fused | Win |
| CitmCatalog (prettified) | 2,625 | 2,496 | 2,135 | 1.05× | Fused | Win |
| Discord (minified) | 1,780 | 1,528 | 1,180 | 1.16× | Fused | Win |
| Discord (prettified) | 2,165 | 2,071 | 1,659 | 1.05× | Fused | Win |
| Github Events (minified) | 1,346 | 1,390 | 1,172 | 0.97× | Two-stage | Win |
| Github Events (prettified) | 1,544 | 1,453 | 1,297 | 1.06× | Fused | Win |
| Google Maps Response (minified) | 1,890 | 1,413 | 1,023 | 1.34× | Fused | Win |
| Google Maps Response (prettified) | 2,665 | 2,451 | 2,061 | 1.09× | Fused | Win |
| Instruments (minified) | 2,038 | 1,909 | 1,470 | 1.07× | Fused | Win |
| Instruments (prettified) | 2,949 | 2,836 | 2,356 | 1.04× | Fused | Win |
| Marine IK (minified) | 643 | 555 | 528 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,804 | 2,047 | 1,928 | 0.88× | Two-stage | Win |
| Mesh (minified) | 1,158 | 1,049 | 944 | 1.10× | Fused | Win |
| Mesh (prettified) | 1,596 | 1,642 | 1,491 | 0.97× | Two-stage | Win |
| Semantic Scholar (minified) | 1,273 | 1,176 | 1,042 | 1.08× | Fused | Win |
| Semantic Scholar (prettified) | 1,445 | 1,338 | 1,248 | 1.08× | Fused | Win |
| Twitter (minified) | 1,639 | 1,493 | 1,311 | 1.10× | Fused | Win |
| Twitter (prettified) | 1,996 | 1,835 | 1,674 | 1.09× | Fused | Win |
| Update Center (minified) | 913 | 770 | 680 | 1.19× | Fused | Win |
| Update Center (prettified) | 1,060 | 939 | 873 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 1,801 | 1,449 | 1,185 | 1.24× | Fused | Win |
| Apache Builds Small (prettified) | 1,876 | 1,752 | 1,467 | 1.07× | Fused | Win |
| Canada Small (minified) | 730 | 705 | 554 | 1.03× | Fused | Win |
| Canada Small (prettified) | 1,574 | 1,543 | 1,336 | 1.02× | Fused | Win |
| CitmCatalog Small (minified) | 1,107 | 975 | 799 | 1.13× | Fused | Win |
| CitmCatalog Small (prettified) | 1,671 | 1,614 | 1,376 | 1.04× | Fused | Win |
| Discord Small (minified) | 1,214 | 1,146 | 930 | 1.06× | Fused | Win |
| Discord Small (prettified) | 1,579 | 1,509 | 1,205 | 1.05× | Fused | Win |
| Github Events Small (minified) | 1,114 | 1,037 | 861 | 1.07× | Fused | Win |
| Github Events Small (prettified) | 1,364 | 1,268 | 1,078 | 1.08× | Fused | Win |
| Google Maps Response Small (minified) | 1,648 | 1,290 | 958 | 1.28× | Fused | Win |
| Google Maps Response Small (prettified) | 2,533 | 2,333 | 1,945 | 1.09× | Fused | Win |
| Instruments Small (minified) | 1,541 | 1,497 | 1,152 | 1.03× | Fused | Win |
| Instruments Small (prettified) | 2,404 | 2,258 | 1,866 | 1.06× | Fused | Win |
| Marine IK Small (minified) | 643 | 591 | 415 | 1.09× | Fused | Win |
| Marine IK Small (prettified) | 1,745 | 2,082 | 1,548 | 0.84× | Two-stage | Win |
| Mesh Small (minified) | 687 | 643 | 509 | 1.07× | Fused | Win |
| Mesh Small (prettified) | 1,022 | 1,101 | 870 | 0.93× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,717 | 1,568 | 1,226 | 1.09× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,947 | 1,940 | 1,542 | 1.00× | Tie | Win |
| Twitter Small (minified) | 1,212 | 1,233 | 1,082 | 0.98× | Two-stage | Win |
| Twitter Small (prettified) | 1,562 | 1,546 | 1,396 | 1.01× | Tie | Win |
| Update Center Small (minified) | 2,069 | 1,707 | 1,493 | 1.21× | Fused | Win |
| Update Center Small (prettified) | 2,289 | 1,992 | 1,651 | 1.15× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 895 | n/a | 390 | n/a | n/a | Win |
| Double (POD) | 576 | n/a | 354 | n/a | n/a | Win |
| Int64 (POD) | 677 | n/a | 210 | n/a | n/a | Win |
| String (POD) | 1,537 | n/a | 1,122 | n/a | n/a | Win |
| Uint64 (POD) | 661 | n/a | 208 | n/a | n/a | Win |
| Apache Builds (minified) | 1,217 | 1,190 | 964 | 1.02× | Fused | Win |
| Apache Builds (prettified) | 1,536 | 1,266 | 1,284 | 1.21× | Fused | Win |
| Canada (minified) | 813 | 746 | 665 | 1.09× | Fused | Win |
| Canada (prettified) | 1,662 | 1,631 | 1,511 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,806 | 1,505 | 1,129 | 1.20× | Fused | Win |
| CitmCatalog (prettified) | 2,874 | 2,784 | 2,251 | 1.03× | Fused | Win |
| Discord (minified) | 1,863 | 1,637 | 1,127 | 1.14× | Fused | Win |
| Discord (prettified) | 2,319 | 2,110 | 1,573 | 1.10× | Fused | Win |
| Github Events (minified) | 1,626 | 1,382 | 1,291 | 1.18× | Fused | Win |
| Github Events (prettified) | 1,772 | 1,554 | 1,528 | 1.14× | Fused | Win |
| Google Maps Response (minified) | 1,765 | 1,428 | 960 | 1.24× | Fused | Win |
| Google Maps Response (prettified) | 2,558 | 2,388 | 1,878 | 1.07× | Fused | Win |
| Instruments (minified) | 2,102 | 1,993 | 1,314 | 1.06× | Fused | Win |
| Instruments (prettified) | 2,951 | 2,934 | 2,109 | 1.01× | Fused | Win |
| Marine IK (minified) | 636 | 546 | 494 | 1.16× | Fused | Win |
| Marine IK (prettified) | 1,919 | 2,053 | 1,824 | 0.93× | Two-stage | Win |
| Mesh (minified) | 1,189 | 978 | 960 | 1.21× | Fused | Win |
| Mesh (prettified) | 1,539 | 1,520 | 1,504 | 1.01× | Fused | Win |
| Semantic Scholar (minified) | 1,261 | 1,159 | 1,037 | 1.09× | Fused | Win |
| Semantic Scholar (prettified) | 1,423 | 1,297 | 1,250 | 1.10× | Fused | Win |
| Twitter (minified) | 1,633 | 1,433 | 1,184 | 1.14× | Fused | Win |
| Twitter (prettified) | 1,919 | 1,714 | 1,523 | 1.12× | Fused | Win |
| Update Center (minified) | 902 | 761 | 677 | 1.18× | Fused | Win |
| Update Center (prettified) | 1,057 | 886 | 868 | 1.19× | Fused | Win |
| Apache Builds Small (minified) | 1,717 | 1,436 | 1,153 | 1.20× | Fused | Win |
| Apache Builds Small (prettified) | 1,781 | 1,688 | 1,417 | 1.05× | Fused | Win |
| Canada Small (minified) | 762 | 694 | 609 | 1.10× | Fused | Win |
| Canada Small (prettified) | 1,579 | 1,550 | 1,394 | 1.02× | Fused | Win |
| CitmCatalog Small (minified) | 1,209 | 1,055 | 836 | 1.15× | Fused | Win |
| CitmCatalog Small (prettified) | 1,751 | 1,641 | 1,453 | 1.07× | Fused | Win |
| Discord Small (minified) | 1,239 | 1,172 | 924 | 1.06× | Fused | Win |
| Discord Small (prettified) | 1,539 | 1,476 | 1,259 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,140 | 1,016 | 926 | 1.12× | Fused | Win |
| Github Events Small (prettified) | 1,347 | 1,169 | 1,145 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 1,668 | 1,273 | 915 | 1.31× | Fused | Win |
| Google Maps Response Small (prettified) | 2,525 | 2,328 | 1,787 | 1.08× | Fused | Win |
| Instruments Small (minified) | 1,713 | 1,541 | 1,081 | 1.11× | Fused | Win |
| Instruments Small (prettified) | 2,406 | 2,314 | 1,711 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 635 | 591 | 403 | 1.07× | Fused | Win |
| Marine IK Small (prettified) | 1,828 | 2,094 | 1,476 | 0.87× | Two-stage | Win |
| Mesh Small (minified) | 699 | 645 | 489 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 945 | 1,093 | 823 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,596 | 1,474 | 1,210 | 1.08× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,824 | 1,598 | 1,448 | 1.14× | Fused | Win |
| Twitter Small (minified) | 1,330 | 1,181 | 1,025 | 1.13× | Fused | Win |
| Twitter Small (prettified) | 1,510 | 1,427 | 1,351 | 1.06× | Fused | Win |
| Update Center Small (minified) | 2,215 | 1,672 | 1,438 | 1.32× | Fused | Win |
| Update Center Small (prettified) | 2,357 | 1,884 | 1,705 | 1.25× | Fused | Win |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 37 | 5 | 6 | 46 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 40 | 2 | 6 | 47 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 41 | 0 | 7 | 48 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 38 | 3 | 7 | 47 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 42 | 2 | 4 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 43 | 2 | 3 | 48 of 48 |
| **Aggregate** | **241** | **14** | **33** | **284 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 47 / 0 / 2 | 46 / 1 / 2 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 49 / 0 / 0 | 49 / 0 / 0 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 49 / 0 / 0 | 47 / 0 / 2 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 49 / 0 / 0 | 48 / 0 / 1 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 47 / 0 / 2 | 47 / 0 / 2 |
| **Aggregate** | **290 / 0 / 4** | **286 / 1 / 7** |

**Windows / MSVC 19.52 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 726 (n/c) | n/a | 279 | n/a | n/a | Win |
| Apache Builds (minified) | 1,351 | 1,177 | 1,084 | 1.15× | Fused | Win |
| Apache Builds (prettified) | 1,563 | 1,370 | 1,393 | 1.14× | Fused | Win |
| Canada (minified) | 243 | 245 | 199 | 0.99× | Tie | Win |
| Canada (prettified) | 561 | 572 | 467 | 0.98× | Tie | Win |
| CitmCatalog (minified) | 1,447 | 1,139 | 585 | 1.27× | Fused | Win |
| CitmCatalog (prettified) | 2,529 | 2,384 | 1,326 | 1.06× | Fused | Win |
| Discord (minified) | 1,739 | 1,299 | 1,025 | 1.34× | Fused | Win |
| Discord (prettified) | 1,972 | 1,826 | 1,439 | 1.08× | Fused | Win |
| Github Events (minified) | 1,708 | 1,372 | 772 | 1.24× | Fused | Win |
| Github Events (prettified) | 1,758 | 1,557 | 973 | 1.13× | Fused | Win |
| Google Maps Response (minified) | 1,394 | 1,247 | 718 | 1.12× | Fused | Win |
| Google Maps Response (prettified) | 2,605 | 2,314 | 1,442 | 1.13× | Fused | Win |
| Instruments (minified) | 1,830 | 1,288 | 889 | 1.42× | Fused | Win |
| Instruments (prettified) | 2,282 | 2,155 | 1,454 | 1.06× | Fused | Win |
| Marine IK (minified) | 703 | 644 | 222 | 1.09× | Fused | Win |
| Marine IK (prettified) | 1,862 | 2,320 | 851 | 0.80× | Two-stage | Win |
| Mesh (minified) | 1,184 | 1,117 | 618 | 1.06× | Fused | Win |
| Mesh (prettified) | 1,375 | 1,741 | 968 | 0.79× | Two-stage | Win |
| Semantic Scholar (minified) | 904 (n/c) | 886 (n/c) | 785 (n/c) | 1.02× | Tie | Win |
| Semantic Scholar (prettified) | 968 (n/c) | 1,063 (n/c) | 996 | 0.91× | Tie | Win |
| Twitter (minified) | 1,759 | 1,429 | 1,432 | 1.23× | Fused | Win |
| Twitter (prettified) | 1,938 | 1,853 | 1,832 | 1.05× | Fused | Win |
| Update Center (minified) | 855 | 755 | 750 | 1.13× | Fused | Win |
| Update Center (prettified) | 965 | 960 | 982 | 1.01× | Tie | Loss |
| Apache Builds Small (minified) | 1,725 | 1,319 | 1,233 | 1.31× | Fused | Win |
| Apache Builds Small (prettified) | 1,736 | 1,511 | 1,570 | 1.15× | Fused | Win |
| Canada Small (minified) | 260 | 265 | 181 | 0.98× | Two-stage | Win |
| Canada Small (prettified) | 579 | 619 | 454 | 0.93× | Two-stage | Win |
| CitmCatalog Small (minified) | 813 | 665 | 495 | 1.22× | Fused | Win |
| CitmCatalog Small (prettified) | 1,245 | 1,150 | 922 | 1.08× | Fused | Win |
| Discord Small (minified) | 1,614 | 1,258 | 947 | 1.28× | Fused | Win |
| Discord Small (prettified) | 1,767 | 1,546 | 1,275 | 1.14× | Fused | Win |
| Github Events Small (minified) | 1,589 | 1,340 | 459 | 1.19× | Fused | Win |
| Github Events Small (prettified) | 1,607 | 1,473 | 958 | 1.09× | Fused | Win |
| Google Maps Response Small (minified) | 1,361 | 1,195 | 692 | 1.14× | Fused | Win |
| Google Maps Response Small (prettified) | 2,446 | 2,298 | 1,402 | 1.06× | Fused | Win |
| Instruments Small (minified) | 1,633 | 1,131 | 838 | 1.44× | Fused | Win |
| Instruments Small (prettified) | 1,996 | 1,977 | 1,423 | 1.01× | Fused | Win |
| Marine IK Small (minified) | 258 | 245 | 201 | 1.05× | Fused | Win |
| Marine IK Small (prettified) | 842 | 922 | 784 | 0.91× | Two-stage | Win |
| Mesh Small (minified) | 356 | 342 | 307 | 1.04× | Fused | Win |
| Mesh Small (prettified) | 556 | 605 | 544 | 0.92× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,841 | 1,616 | 1,130 | 1.14× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,952 | 1,860 | 1,432 | 1.05× | Fused | Win |
| Twitter Small (minified) | 1,857 | 1,434 | 1,677 | 1.30× | Fused | Win |
| Twitter Small (prettified) | 1,925 | 1,787 | 2,077 | 1.08× | Fused | Loss |
| Update Center Small (minified) | 1,835 | 1,563 | 1,332 | 1.17× | Fused | Win |
| Update Center Small (prettified) | 1,787 | 1,673 | 1,530 | 1.07× | Fused | Win |

**Linux / Clang 24.0 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,849 | n/a | 1,487 | n/a | n/a | Win |
| Apache Builds (minified) | 2,315 | 2,241 | 1,753 | 1.03× | Fused | Win |
| Apache Builds (prettified) | 2,722 | 2,358 | 2,279 | 1.15× | Fused | Win |
| Canada (minified) | 1,040 | 1,016 | 892 | 1.02× | Fused | Win |
| Canada (prettified) | 2,219 | 2,118 | 2,099 | 1.05× | Fused | Win |
| CitmCatalog (minified) | 2,435 | 2,073 | 1,638 | 1.17× | Fused | Win |
| CitmCatalog (prettified) | 4,172 | 4,239 | 3,560 | 0.98× | Two-stage | Win |
| Discord (minified) | 3,066 | 2,627 | 1,831 | 1.17× | Fused | Win |
| Discord (prettified) | 3,567 | 3,314 | 2,599 | 1.08× | Fused | Win |
| Github Events (minified) | 2,577 | 2,379 | 1,911 | 1.08× | Fused | Win |
| Github Events (prettified) | 2,838 | 2,727 | 2,283 | 1.04× | Fused | Win |
| Google Maps Response (minified) | 2,420 | 2,080 | 1,321 | 1.16× | Fused | Win |
| Google Maps Response (prettified) | 3,806 | 3,376 | 2,683 | 1.13× | Fused | Win |
| Instruments (minified) | 3,239 | 2,942 | 1,791 | 1.10× | Fused | Win |
| Instruments (prettified) | 4,194 | 4,208 | 2,820 | 1.00× | Tie | Win |
| Marine IK (minified) | 971 | 870 | 784 | 1.12× | Fused | Win |
| Marine IK (prettified) | 2,740 | 2,916 | 2,678 | 0.94× | Two-stage | Win |
| Mesh (minified) | 1,544 | 1,453 | 1,307 | 1.06× | Fused | Win |
| Mesh (prettified) | 2,114 | 2,316 | 2,036 | 0.91× | Two-stage | Win |
| Semantic Scholar (minified) | 1,924 (n/c) | 1,842 | 1,429 | 1.04× | Fused | Win |
| Semantic Scholar (prettified) | 2,537 | 2,197 | 1,933 | 1.15× | Fused | Win |
| Twitter (minified) | 2,432 | 2,231 | 2,108 | 1.09× | Fused | Win |
| Twitter (prettified) | 3,045 | 3,008 | 2,782 | 1.01× | Fused | Win |
| Update Center (minified) | 1,707 | 1,454 | 1,319 | 1.17× | Fused | Win |
| Update Center (prettified) | 1,998 | 1,704 | 1,740 | 1.17× | Fused | Win |
| Apache Builds Small (minified) | 3,602 | 3,296 | 2,480 | 1.09× | Fused | Win |
| Apache Builds Small (prettified) | 3,650 | 3,427 | 3,210 | 1.07× | Fused | Win |
| Canada Small (minified) | 1,148 | 1,099 | 832 | 1.04× | Fused | Win |
| Canada Small (prettified) | 2,335 | 2,273 | 1,876 | 1.03× | Fused | Win |
| CitmCatalog Small (minified) | 2,359 | 1,922 | 1,572 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 3,063 | 3,154 | 2,651 | 0.97× | Two-stage | Win |
| Discord Small (minified) | 2,856 | 2,508 | 1,775 | 1.14× | Fused | Win |
| Discord Small (prettified) | 3,171 | 3,056 | 2,339 | 1.04× | Fused | Win |
| Github Events Small (minified) | 3,352 | 2,829 | 2,083 | 1.18× | Fused | Win |
| Github Events Small (prettified) | 3,414 | 3,425 | 2,408 | 1.00× | Tie | Win |
| Google Maps Response Small (minified) | 2,671 | 2,193 | 1,495 | 1.22× | Fused | Win |
| Google Maps Response Small (prettified) | 4,026 | 3,490 | 2,920 | 1.15× | Fused | Win |
| Instruments Small (minified) | 3,032 | 2,598 | 1,715 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 4,056 | 3,914 | 2,737 | 1.04× | Fused | Win |
| Marine IK Small (minified) | 1,293 | 1,080 | 677 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 3,328 | 3,687 | 2,507 | 0.90× | Two-stage | Win |
| Mesh Small (minified) | 1,418 | 1,292 | 1,147 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 1,988 | 2,312 | 1,847 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 4,480 | 3,391 | 2,554 | 1.32× | Fused | Win |
| Semantic Scholar Small (prettified) | 4,511 | 3,966 | 3,160 | 1.14× | Fused | Win |
| Twitter Small (minified) | 3,045 | 2,664 | 2,341 | 1.14× | Fused | Win |
| Twitter Small (prettified) | 3,639 | 3,410 | 2,896 | 1.07× | Fused | Win |
| Update Center Small (minified) | 6,207 | 4,228 | 3,254 | 1.47× | Fused | Win |
| Update Center Small (prettified) | 5,943 | 4,490 | 3,637 | 1.32× | Fused | Win |

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,718 | n/a | 1,425 | n/a | n/a | Win |
| Apache Builds (minified) | 2,534 | 2,331 | 1,901 | 1.09× | Fused | Win |
| Apache Builds (prettified) | 2,889 | 2,383 | 2,409 | 1.21× | Fused | Win |
| Canada (minified) | 1,215 | 1,139 | 984 | 1.07× | Fused | Win |
| Canada (prettified) | 2,454 | 2,460 | 2,148 | 1.00× | Two-stage | Win |
| CitmCatalog (minified) | 3,096 | 2,593 | 1,895 | 1.19× | Fused | Win |
| CitmCatalog (prettified) | 4,937 | 5,130 | 3,870 | 0.96× | Two-stage | Win |
| Discord (minified) | 3,476 | 2,941 | 1,988 | 1.18× | Fused | Win |
| Discord (prettified) | 3,998 | 3,727 | 2,795 | 1.07× | Fused | Win |
| Github Events (minified) | 2,926 | 2,121 | 2,008 | 1.38× | Fused | Win |
| Github Events (prettified) | 3,200 | 2,334 | 2,382 | 1.37× | Fused | Win |
| Google Maps Response (minified) | 2,591 | 2,210 | 1,434 | 1.17× | Fused | Win |
| Google Maps Response (prettified) | 4,047 | 3,600 | 2,871 | 1.12× | Fused | Win |
| Instruments (minified) | 3,219 | 3,045 | 1,641 | 1.06× | Fused | Win |
| Instruments (prettified) | 4,384 | 4,256 | 2,631 | 1.03× | Fused | Win |
| Marine IK (minified) | 1,015 | 883 | 774 | 1.15× | Fused | Win |
| Marine IK (prettified) | 2,965 | 3,036 | 2,731 | 0.98× | Two-stage | Win |
| Mesh (minified) | 1,670 | 1,415 | 1,338 | 1.18× | Fused | Win |
| Mesh (prettified) | 2,197 | 2,241 | 2,105 | 0.98× | Two-stage | Win |
| Semantic Scholar (minified) | 2,327 | 2,025 | 1,896 | 1.15× | Fused | Win |
| Semantic Scholar (prettified) | 2,448 | 2,126 | 2,174 | 1.15× | Fused | Win |
| Twitter (minified) | 2,662 | 2,060 | 1,832 | 1.29× | Fused | Win |
| Twitter (prettified) | 3,140 | 2,690 | 2,320 | 1.17× | Fused | Win |
| Update Center (minified) | 1,687 | 1,311 | 1,315 | 1.29× | Fused | Win |
| Update Center (prettified) | 1,937 | 1,515 | 1,702 | 1.28× | Fused | Win |
| Apache Builds Small (minified) | 3,139 | 2,888 | 2,212 | 1.09× | Fused | Win |
| Apache Builds Small (prettified) | 3,299 | 2,947 | 2,894 | 1.12× | Fused | Win |
| Canada Small (minified) | 1,168 | 1,128 | 853 | 1.04× | Fused | Win |
| Canada Small (prettified) | 2,451 | 2,441 | 1,965 | 1.00× | Fused | Win |
| CitmCatalog Small (minified) | 2,619 | 2,147 | 1,504 | 1.22× | Fused | Win |
| CitmCatalog Small (prettified) | 3,382 | 3,152 | 2,701 | 1.07× | Fused | Win |
| Discord Small (minified) | 2,862 | 2,257 | 1,652 | 1.27× | Fused | Win |
| Discord Small (prettified) | 3,094 | 2,794 | 2,285 | 1.11× | Fused | Win |
| Github Events Small (minified) | 3,279 | 2,563 | 2,223 | 1.28× | Fused | Win |
| Github Events Small (prettified) | 3,492 | 2,699 | 2,862 | 1.29× | Fused | Win |
| Google Maps Response Small (minified) | 2,834 | 2,317 | 1,493 | 1.22× | Fused | Win |
| Google Maps Response Small (prettified) | 4,239 | 3,691 | 2,923 | 1.15× | Fused | Win |
| Instruments Small (minified) | 3,111 | 2,662 | 1,376 | 1.17× | Fused | Win |
| Instruments Small (prettified) | 3,935 | 3,988 | 2,348 | 0.99× | Two-stage | Win |
| Marine IK Small (minified) | 1,246 | 1,101 | 620 | 1.13× | Fused | Win |
| Marine IK Small (prettified) | 3,125 | 3,480 | 2,240 | 0.90× | Two-stage | Win |
| Mesh Small (minified) | 1,487 | 1,376 | 1,045 | 1.08× | Fused | Win |
| Mesh Small (prettified) | 1,965 | 2,294 | 1,739 | 0.86× | Two-stage | Win |
| Semantic Scholar Small (minified) | 3,597 | 2,877 | 2,554 | 1.25× | Fused | Win |
| Semantic Scholar Small (prettified) | 3,776 | 3,015 | 3,167 | 1.25× | Fused | Win |
| Twitter Small (minified) | 3,016 | 2,348 | 1,868 | 1.28× | Fused | Win |
| Twitter Small (prettified) | 3,327 | 2,752 | 2,361 | 1.21× | Fused | Win |
| Update Center Small (minified) | 5,238 | 3,291 | 2,889 | 1.59× | Fused | Win |
| Update Center Small (prettified) | 5,023 | 3,361 | 3,366 | 1.49× | Fused | Win |

**Windows / MSVC 19.52 (Xeon 8573C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,737 | n/a | 510 (n/c) | n/a | n/a | Win |
| Apache Builds (minified) | 948 | 788 | 607 | 1.20× | Fused | Win |
| Apache Builds (prettified) | 1,134 | 909 | 760 | 1.25× | Fused | Win |
| Canada (minified) | 418 | 436 | 280 | 0.96× | Two-stage | Win |
| Canada (prettified) | 935 | 959 | 640 (n/c) | 0.98× | Two-stage | Win |
| CitmCatalog (minified) | 1,109 | 849 | 406 | 1.31× | Fused | Win |
| CitmCatalog (prettified) | 1,763 | 1,714 | 833 | 1.03× | Fused | Win |
| Discord (minified) | 1,180 | 898 | 570 | 1.31× | Fused | Win |
| Discord (prettified) | 1,257 | 1,203 | 833 | 1.05× | Fused | Win |
| Github Events (minified) | 1,031 | 876 | 531 | 1.18× | Fused | Win |
| Github Events (prettified) | 1,126 | 990 | 638 | 1.14× | Fused | Win |
| Google Maps Response (minified) | 1,068 | 831 | 388 | 1.29× | Fused | Win |
| Google Maps Response (prettified) | 1,694 | 1,481 | 793 | 1.14× | Fused | Win |
| Instruments (minified) | 1,646 | 1,093 | 603 | 1.51× | Fused | Win |
| Instruments (prettified) | 2,018 | 1,713 | 956 | 1.18× | Fused | Win |
| Marine IK (minified) | 442 | 395 | 230 | 1.12× | Fused | Win |
| Marine IK (prettified) | 1,138 | 1,418 | 843 | 0.80× | Two-stage | Win |
| Mesh (minified) | 748 | 685 | 616 | 1.09× | Fused | Win |
| Mesh (prettified) | 874 | 1,077 | 967 | 0.81× | Two-stage | Win |
| Semantic Scholar (minified) | 840 | 681 | 576 | 1.23× | Fused | Win |
| Semantic Scholar (prettified) | 841 | 809 | 690 | 1.04× | Tie | Win |
| Twitter (minified) | 1,318 | 1,041 | 801 | 1.27× | Fused | Win |
| Twitter (prettified) | 1,396 | 1,272 | 1,035 | 1.10× | Fused | Win |
| Update Center (minified) | 563 | 481 | 406 | 1.17× | Fused | Win |
| Update Center (prettified) | 668 | 594 | 525 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 1,217 | 1,024 | 765 | 1.19× | Fused | Win |
| Apache Builds Small (prettified) | 1,327 | 1,231 | 958 | 1.08× | Fused | Win |
| Canada Small (minified) | 409 | 423 | 241 | 0.97× | Two-stage | Win |
| Canada Small (prettified) | 910 | 913 | 551 | 1.00× | Tie | Win |
| CitmCatalog Small (minified) | 780 | 633 | 402 | 1.23× | Fused | Win |
| CitmCatalog Small (prettified) | 1,074 | 1,074 | 698 | 1.00× | Tie | Win |
| Discord Small (minified) | 1,188 | 871 | 602 | 1.36× | Fused | Win |
| Discord Small (prettified) | 1,204 | 1,137 | 781 | 1.06× | Fused | Win |
| Github Events Small (minified) | 1,125 | 886 | 554 | 1.27× | Fused | Win |
| Github Events Small (prettified) | 1,193 | 1,046 | 678 | 1.14× | Fused | Win |
| Google Maps Response Small (minified) | 1,049 | 836 | 399 | 1.25× | Fused | Win |
| Google Maps Response Small (prettified) | 1,712 | 1,552 | 801 | 1.10× | Fused | Win |
| Instruments Small (minified) | 1,666 | 1,040 | 586 | 1.60× | Fused | Win |
| Instruments Small (prettified) | 1,931 | 1,654 | 955 | 1.17× | Fused | Win |
| Marine IK Small (minified) | 394 | 341 | 217 | 1.16× | Fused | Win |
| Marine IK Small (prettified) | 1,016 | 1,233 | 801 | 0.82× | Two-stage | Win |
| Mesh Small (minified) | 528 | 470 | 419 | 1.12× | Fused | Win |
| Mesh Small (prettified) | 664 | 824 | 705 | 0.81× | Two-stage | Win |
| Semantic Scholar Small (minified) | 1,148 | 976 | 781 | 1.18× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,177 | 1,128 | 957 | 1.04× | Fused | Win |
| Twitter Small (minified) | 1,460 | 1,057 | 958 | 1.38× | Fused | Win |
| Twitter Small (prettified) | 1,411 | 1,343 | 1,239 | 1.05× | Fused | Win |
| Update Center Small (minified) | 1,214 | 1,077 | 852 | 1.13× | Fused | Win |
| Update Center Small (prettified) | 1,322 | 1,161 | 998 | 1.14× | Fused | Win |

**Linux / Clang 24.0 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,356 | n/a | 1,486 | n/a | n/a | Win |
| Apache Builds (minified) | 2,258 | 1,738 | 1,592 | 1.30× | Fused | Win |
| Apache Builds (prettified) | 2,408 | 1,893 | 2,014 | 1.27× | Fused | Win |
| Canada (minified) | 951 | 906 | 773 | 1.05× | Fused | Win |
| Canada (prettified) | 1,937 | 1,894 | 1,729 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 1,969 | 1,588 | 1,261 | 1.24× | Fused | Win |
| CitmCatalog (prettified) | 3,123 | 3,035 | 2,569 | 1.03× | Fused | Win |
| Discord (minified) | 2,508 | 2,029 | 1,535 | 1.24× | Fused | Win |
| Discord (prettified) | 2,952 | 2,690 | 2,258 | 1.10× | Fused | Win |
| Github Events (minified) | 1,878 | 1,864 | 1,404 | 1.01× | Fused | Win |
| Github Events (prettified) | 2,094 | 1,925 | 1,659 | 1.09× | Fused | Win |
| Google Maps Response (minified) | 2,187 | 1,582 | 1,099 | 1.38× | Fused | Win |
| Google Maps Response (prettified) | 2,957 | 2,631 | 2,203 | 1.12× | Fused | Win |
| Instruments (minified) | 2,358 | 2,201 | 1,595 | 1.07× | Fused | Win |
| Instruments (prettified) | 3,333 | 3,194 | 2,561 | 1.04× | Fused | Win |
| Marine IK (minified) | 748 | 628 | 612 | 1.19× | Fused | Win |
| Marine IK (prettified) | 1,994 | 2,285 | 2,199 | 0.87× | Two-stage | Win |
| Mesh (minified) | 1,252 | 1,130 | 1,079 | 1.11× | Fused | Win |
| Mesh (prettified) | 1,710 | 1,771 | 1,686 | 0.97× | Two-stage | Win |
| Semantic Scholar (minified) | 1,952 | 1,734 | 1,523 | 1.13× | Fused | Win |
| Semantic Scholar (prettified) | 2,148 | 1,918 | 1,814 | 1.12× | Fused | Win |
| Twitter (minified) | 2,247 | 2,050 | 1,812 | 1.10× | Fused | Win |
| Twitter (prettified) | 2,723 | 2,481 | 2,299 | 1.10× | Fused | Win |
| Update Center (minified) | 1,402 | 1,129 | 1,032 | 1.24× | Fused | Win |
| Update Center (prettified) | 1,566 | 1,326 | 1,320 | 1.18× | Fused | Win |
| Apache Builds Small (minified) | 2,187 | 1,745 | 1,376 | 1.25× | Fused | Win |
| Apache Builds Small (prettified) | 2,304 | 2,086 | 1,759 | 1.10× | Fused | Win |
| Canada Small (minified) | 916 | 881 | 673 | 1.04× | Fused | Win |
| Canada Small (prettified) | 1,913 | 1,886 | 1,531 | 1.01× | Fused | Win |
| CitmCatalog Small (minified) | 1,361 | 1,154 | 906 | 1.18× | Fused | Win |
| CitmCatalog Small (prettified) | 1,942 | 1,879 | 1,591 | 1.03× | Fused | Win |
| Discord Small (minified) | 1,557 | 1,440 | 1,165 | 1.08× | Fused | Win |
| Discord Small (prettified) | 2,030 | 1,933 | 1,537 | 1.05× | Fused | Win |
| Github Events Small (minified) | 1,449 | 1,344 | 1,006 | 1.08× | Fused | Win |
| Github Events Small (prettified) | 1,772 | 1,561 | 1,255 | 1.14× | Fused | Win |
| Google Maps Response Small (minified) | 1,985 | 1,462 | 1,035 | 1.36× | Fused | Win |
| Google Maps Response Small (prettified) | 2,861 | 2,529 | 2,039 | 1.13× | Fused | Win |
| Instruments Small (minified) | 1,683 | 1,610 | 1,256 | 1.05× | Fused | Win |
| Instruments Small (prettified) | 2,541 | 2,407 | 2,026 | 1.06× | Fused | Win |
| Marine IK Small (minified) | 791 | 706 | 459 | 1.12× | Fused | Win |
| Marine IK Small (prettified) | 2,050 | 2,520 | 1,684 | 0.81× | Two-stage | Win |
| Mesh Small (minified) | 844 | 767 | 683 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 1,220 | 1,285 | 1,158 | 0.95× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,019 | 1,845 | 1,475 | 1.09× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,221 | 2,163 | 1,892 | 1.03× | Fused | Win |
| Twitter Small (minified) | 1,362 | 1,373 | 1,148 | 0.99× | Tie | Win |
| Twitter Small (prettified) | 1,754 | 1,749 | 1,478 | 1.00× | Tie | Win |
| Update Center Small (minified) | 2,915 | 2,289 | 1,551 | 1.27× | Fused | Win |
| Update Center Small (prettified) | 3,093 | 2,461 | 1,836 | 1.26× | Fused | Win |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 3,161 | n/a | 1,458 | n/a | n/a | Win |
| Apache Builds (minified) | 2,040 | 1,689 | 1,390 | 1.21× | Fused | Win |
| Apache Builds (prettified) | 2,353 | 1,769 | 1,797 | 1.33× | Fused | Win |
| Canada (minified) | 998 | 899 | 832 | 1.11× | Fused | Win |
| Canada (prettified) | 1,970 | 1,935 | 1,842 | 1.02× | Fused | Win |
| CitmCatalog (minified) | 2,322 | 1,895 | 1,389 | 1.23× | Fused | Win |
| CitmCatalog (prettified) | 3,468 | 3,440 | 2,781 | 1.01× | Fused | Win |
| Discord (minified) | 2,569 | 2,133 | 1,459 | 1.20× | Fused | Win |
| Discord (prettified) | 2,945 | 2,740 | 1,967 | 1.07× | Fused | Win |
| Github Events (minified) | 2,174 | 1,798 | 1,430 | 1.21× | Fused | Win |
| Github Events (prettified) | 2,325 | 1,945 | 1,688 | 1.20× | Fused | Win |
| Google Maps Response (minified) | 2,000 | 1,553 | 1,028 | 1.29× | Fused | Win |
| Google Maps Response (prettified) | 2,773 | 2,553 | 1,975 | 1.09× | Fused | Win |
| Instruments (minified) | 2,356 | 2,218 | 1,404 | 1.06× | Fused | Win |
| Instruments (prettified) | 3,258 | 3,263 | 2,257 | 1.00× | Tie | Win |
| Marine IK (minified) | 726 | 609 | 558 | 1.19× | Fused | Win |
| Marine IK (prettified) | 2,105 | 2,258 | 2,029 | 0.93× | Two-stage | Win |
| Mesh (minified) | 1,277 | 1,046 | 1,099 | 1.22× | Fused | Win |
| Mesh (prettified) | 1,629 | 1,616 | 1,729 | 1.01× | Fused | Loss |
| Semantic Scholar (minified) | 1,847 | 1,660 | 1,466 | 1.11× | Fused | Win |
| Semantic Scholar (prettified) | 2,039 | 1,783 | 1,756 | 1.14× | Fused | Win |
| Twitter (minified) | 2,134 | 1,855 | 1,528 | 1.15× | Fused | Win |
| Twitter (prettified) | 2,476 | 2,185 | 1,933 | 1.13× | Fused | Win |
| Update Center (minified) | 1,327 | 1,075 | 1,005 | 1.23× | Fused | Win |
| Update Center (prettified) | 1,503 | 1,212 | 1,278 | 1.24× | Fused | Win |
| Apache Builds Small (minified) | 2,023 | 1,711 | 1,326 | 1.18× | Fused | Win |
| Apache Builds Small (prettified) | 2,095 | 1,942 | 1,666 | 1.08× | Fused | Win |
| Canada Small (minified) | 938 | 822 | 714 | 1.14× | Fused | Win |
| Canada Small (prettified) | 1,855 | 1,874 | 1,621 | 0.99× | Two-stage | Win |
| CitmCatalog Small (minified) | 1,449 | 1,251 | 949 | 1.16× | Fused | Win |
| CitmCatalog Small (prettified) | 1,967 | 1,951 | 1,617 | 1.01× | Fused | Win |
| Discord Small (minified) | 1,534 | 1,434 | 1,122 | 1.07× | Fused | Win |
| Discord Small (prettified) | 1,912 | 1,842 | 1,490 | 1.04× | Fused | Win |
| Github Events Small (minified) | 1,440 | 1,206 | 1,093 | 1.19× | Fused | Win |
| Github Events Small (prettified) | 1,617 | 1,400 | 1,355 | 1.15× | Fused | Win |
| Google Maps Response Small (minified) | 1,853 | 1,492 | 978 | 1.24× | Fused | Win |
| Google Maps Response Small (prettified) | 2,844 | 2,559 | 1,957 | 1.11× | Fused | Win |
| Instruments Small (minified) | 1,840 | 1,628 | 1,148 | 1.13× | Fused | Win |
| Instruments Small (prettified) | 2,518 | 2,461 | 1,889 | 1.02× | Fused | Win |
| Marine IK Small (minified) | 748 | 697 | 444 | 1.07× | Fused | Win |
| Marine IK Small (prettified) | 2,060 | 2,357 | 1,633 | 0.87× | Two-stage | Win |
| Mesh Small (minified) | 781 | 712 | 633 | 1.10× | Fused | Win |
| Mesh Small (prettified) | 1,086 | 1,093 | 1,144 | 0.99× | Tie | Loss |
| Semantic Scholar Small (minified) | 1,816 | 1,657 | 1,449 | 1.10× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,090 | 1,741 | 1,629 | 1.20× | Fused | Win |
| Twitter Small (minified) | 1,418 | 1,257 | 1,063 | 1.13× | Fused | Win |
| Twitter Small (prettified) | 1,700 | 1,491 | 1,426 | 1.14× | Fused | Win |
| Update Center Small (minified) | 2,906 | 1,969 | 1,547 | 1.48× | Fused | Win |
| Update Center Small (prettified) | 2,981 | 2,217 | 1,842 | 1.34× | Fused | Win |

#### Freshly allocated objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,576 | 1,118 | 1.41× | Win |
| Apache Builds (prettified) | 1,808 | 1,449 | 1.25× | Win |
| Canada (minified) | 969 | 793 | 1.22× | Win |
| Canada (prettified) | 2,075 | 1,789 | 1.16× | Win |
| CitmCatalog (minified) | 2,119 | 1,746 | 1.21× | Win |
| CitmCatalog (prettified) | 4,286 | 3,588 | 1.19× | Win |
| Discord (minified) | 2,218 | 1,741 | 1.27× | Win |
| Discord (prettified) | 2,939 | 2,491 | 1.18× | Win |
| Github Events (minified) | 1,711 | 1,884 | 0.91× | **Loss** |
| Github Events (prettified) | 1,895 | 2,394 | 0.79× | **Loss** |
| Google Maps Response (minified) | 2,091 | 1,575 | 1.33× | Win |
| Google Maps Response (prettified) | 3,406 | 3,094 | 1.10× | Win |
| Instruments (minified) | 2,696 | 1,731 | 1.56× | Win |
| Instruments (prettified) | 3,831 | 2,838 | 1.35× | Win |
| Marine IK (minified) | 800 | 742 | 1.08× | Win |
| Marine IK (prettified) | 2,840 | 2,624 | 1.08× | Win |
| Mesh (minified) | 1,337 | 1,214 | 1.10× | Win |
| Mesh (prettified) | 2,116 | 1,916 | 1.10× | Win |
| Semantic Scholar (minified) | 1,324 | 1,208 | 1.10× | Win |
| Semantic Scholar (prettified) | 1,414 | 1,402 | 1.01× | Tie |
| Twitter (minified) | 1,722 | 1,807 | 0.95× | **Loss** |
| Twitter (prettified) | 2,244 | 2,363 | 0.95× | **Loss** |
| Update Center (minified) | 960 | 963 | 1.00× | **Loss** |
| Update Center (prettified) | 1,133 | 1,275 | 0.89× | **Loss** |
| Apache Builds Small (minified) | 2,626 | 1,755 | 1.50× | Win |
| Apache Builds Small (prettified) | 2,699 | 2,174 | 1.24× | Win |
| Canada Small (minified) | 941 | 748 | 1.26× | Win |
| Canada Small (prettified) | 2,106 | 1,733 | 1.21× | Win |
| CitmCatalog Small (minified) | 1,766 | 1,344 | 1.31× | Win |
| CitmCatalog Small (prettified) | 2,838 | 2,322 | 1.22× | Win |
| Discord Small (minified) | 1,870 | 1,607 | 1.16× | Win |
| Discord Small (prettified) | 2,273 | 2,261 | 1.01× | Win |
| Github Events Small (minified) | 1,894 | 2,020 | 0.94× | **Loss** |
| Github Events Small (prettified) | 2,198 | 2,501 | 0.88× | **Loss** |
| Google Maps Response Small (minified) | 2,138 | 1,547 | 1.38× | Win |
| Google Maps Response Small (prettified) | 3,455 | 3,047 | 1.13× | Win |
| Instruments Small (minified) | 2,493 | 1,623 | 1.54× | Win |
| Instruments Small (prettified) | 3,854 | 2,686 | 1.44× | Win |
| Marine IK Small (minified) | 898 | 682 | 1.32× | Win |
| Marine IK Small (prettified) | 2,990 | 2,435 | 1.23× | Win |
| Mesh Small (minified) | 1,218 | 799 | 1.52× | Win |
| Mesh Small (prettified) | 2,048 | 1,329 | 1.54× | Win |
| Semantic Scholar Small (minified) | 2,580 | 2,306 | 1.12× | Win |
| Semantic Scholar Small (prettified) | 2,729 | 2,793 | 0.98× | **Loss** |
| Twitter Small (minified) | 2,209 | 1,998 | 1.11× | Win |
| Twitter Small (prettified) | 2,497 | 2,549 | 0.98× | **Loss** |
| Update Center Small (minified) | 2,729 | 2,663 | 1.02× | Win |
| Update Center Small (prettified) | 2,777 | 3,013 | 0.92× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,190 | 950 | 1.25× | Win |
| Apache Builds (prettified) | 1,266 | 1,237 | 1.02× | Win |
| Canada (minified) | 746 | 652 | 1.15× | Win |
| Canada (prettified) | 1,631 | 1,461 | 1.12× | Win |
| CitmCatalog (minified) | 1,505 | 1,281 | 1.17× | Win |
| CitmCatalog (prettified) | 2,784 | 2,533 | 1.10× | Win |
| Discord (minified) | 1,637 | 1,283 | 1.28× | Win |
| Discord (prettified) | 2,110 | 1,809 | 1.17× | Win |
| Github Events (minified) | 1,382 | 1,240 | 1.11× | Win |
| Github Events (prettified) | 1,554 | 1,668 | 0.93× | **Loss** |
| Google Maps Response (minified) | 1,428 | 1,107 | 1.29× | Win |
| Google Maps Response (prettified) | 2,388 | 2,117 | 1.13× | Win |
| Instruments (minified) | 1,993 | 1,415 | 1.41× | Win |
| Instruments (prettified) | 2,934 | 2,285 | 1.28× | Win |
| Marine IK (minified) | 546 | 578 | 0.95× | **Loss** |
| Marine IK (prettified) | 2,053 | 2,096 | 0.98× | **Loss** |
| Mesh (minified) | 978 | 930 | 1.05× | Win |
| Mesh (prettified) | 1,520 | 1,458 | 1.04× | Win |
| Semantic Scholar (minified) | 1,159 | 1,133 | 1.02× | Win |
| Semantic Scholar (prettified) | 1,297 | 1,366 | 0.95× | **Loss** |
| Twitter (minified) | 1,433 | 1,289 | 1.11× | Win |
| Twitter (prettified) | 1,714 | 1,652 | 1.04× | Win |
| Update Center (minified) | 761 | 743 | 1.02× | Win |
| Update Center (prettified) | 886 | 950 | 0.93× | **Loss** |
| Apache Builds Small (minified) | 1,436 | 1,167 | 1.23× | Win |
| Apache Builds Small (prettified) | 1,688 | 1,458 | 1.16× | Win |
| Canada Small (minified) | 694 | 618 | 1.12× | Win |
| Canada Small (prettified) | 1,550 | 1,449 | 1.07× | Win |
| CitmCatalog Small (minified) | 1,055 | 850 | 1.24× | Win |
| CitmCatalog Small (prettified) | 1,641 | 1,488 | 1.10× | Win |
| Discord Small (minified) | 1,172 | 1,039 | 1.13× | Win |
| Discord Small (prettified) | 1,476 | 1,400 | 1.05× | Win |
| Github Events Small (minified) | 1,016 | 1,049 | 0.97× | **Loss** |
| Github Events Small (prettified) | 1,169 | 1,231 | 0.95× | **Loss** |
| Google Maps Response Small (minified) | 1,273 | 1,046 | 1.22× | Win |
| Google Maps Response Small (prettified) | 2,328 | 2,056 | 1.13× | Win |
| Instruments Small (minified) | 1,541 | 1,175 | 1.31× | Win |
| Instruments Small (prettified) | 2,314 | 1,913 | 1.21× | Win |
| Marine IK Small (minified) | 591 | 504 | 1.17× | Win |
| Marine IK Small (prettified) | 2,094 | 1,805 | 1.16× | Win |
| Mesh Small (minified) | 645 | 501 | 1.29× | Win |
| Mesh Small (prettified) | 1,093 | 848 | 1.29× | Win |
| Semantic Scholar Small (minified) | 1,474 | 1,483 | 0.99× | Tie |
| Semantic Scholar Small (prettified) | 1,598 | 1,727 | 0.93× | **Loss** |
| Twitter Small (minified) | 1,181 | 1,201 | 0.98× | **Loss** |
| Twitter Small (prettified) | 1,427 | 1,575 | 0.91× | **Loss** |
| Update Center Small (minified) | 1,672 | 1,686 | 0.99× | Tie |
| Update Center Small (prettified) | 1,884 | 2,023 | 0.93× | **Loss** |

#### Reused objects: stage 1 + reflection

**Linux / GCC 16.2 (EPYC 9V45, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 2,331 | 1,411 | 1.65× | Win |
| Apache Builds (prettified) | 2,383 | 1,810 | 1.32× | Win |
| Canada (minified) | 1,139 | 927 | 1.23× | Win |
| Canada (prettified) | 2,460 | 2,063 | 1.19× | Win |
| CitmCatalog (minified) | 2,593 | 2,102 | 1.23× | Win |
| CitmCatalog (prettified) | 5,130 | 4,177 | 1.23× | Win |
| Discord (minified) | 2,941 | 2,010 | 1.46× | Win |
| Discord (prettified) | 3,727 | 2,851 | 1.31× | Win |
| Github Events (minified) | 2,121 | 2,113 | 1.00× | Win |
| Github Events (prettified) | 2,334 | 2,527 | 0.92× | **Loss** |
| Google Maps Response (minified) | 2,210 | 1,628 | 1.36× | Win |
| Google Maps Response (prettified) | 3,600 | 3,260 | 1.10× | Win |
| Instruments (minified) | 3,045 | 1,781 | 1.71× | Win |
| Instruments (prettified) | 4,256 | 2,855 | 1.49× | Win |
| Marine IK (minified) | 883 | 844 | 1.05× | Win |
| Marine IK (prettified) | 3,036 | 2,988 | 1.02× | Win |
| Mesh (minified) | 1,415 | 1,286 | 1.10× | Win |
| Mesh (prettified) | 2,241 | 2,026 | 1.11× | Win |
| Semantic Scholar (minified) | 2,025 | 1,744 | 1.16× | Win |
| Semantic Scholar (prettified) | 2,126 | 2,128 (n/c) | 1.00× | Tie |
| Twitter (minified) | 2,060 | 2,099 | 0.98× | **Loss** |
| Twitter (prettified) | 2,690 | 2,727 | 0.99× | **Loss** |
| Update Center (minified) | 1,311 | 1,440 | 0.91× | **Loss** |
| Update Center (prettified) | 1,515 | 1,839 | 0.82× | **Loss** |
| Apache Builds Small (minified) | 2,888 | 1,801 | 1.60× | Win |
| Apache Builds Small (prettified) | 2,947 | 2,251 | 1.31× | Win |
| Canada Small (minified) | 1,128 | 878 | 1.29× | Win |
| Canada Small (prettified) | 2,441 | 1,889 | 1.29× | Win |
| CitmCatalog Small (minified) | 2,147 | 1,559 | 1.38× | Win |
| CitmCatalog Small (prettified) | 3,152 | 2,569 | 1.23× | Win |
| Discord Small (minified) | 2,257 | 1,881 | 1.20× | Win |
| Discord Small (prettified) | 2,794 | 2,505 | 1.12× | Win |
| Github Events Small (minified) | 2,563 | 2,291 | 1.12× | Win |
| Github Events Small (prettified) | 2,699 | 2,728 | 0.99× | **Loss** |
| Google Maps Response Small (minified) | 2,317 | 1,548 | 1.50× | Win |
| Google Maps Response Small (prettified) | 3,691 | 3,217 | 1.15× | Win |
| Instruments Small (minified) | 2,662 | 1,644 | 1.62× | Win |
| Instruments Small (prettified) | 3,988 | 2,770 | 1.44× | Win |
| Marine IK Small (minified) | 1,101 | 749 | 1.47× | Win |
| Marine IK Small (prettified) | 3,480 | 2,693 | 1.29× | Win |
| Mesh Small (minified) | 1,376 | 921 | 1.49× | Win |
| Mesh Small (prettified) | 2,294 | 1,528 | 1.50× | Win |
| Semantic Scholar Small (minified) | 2,877 | 2,537 | 1.13× | Win |
| Semantic Scholar Small (prettified) | 3,015 | 3,042 | 0.99× | Tie |
| Twitter Small (minified) | 2,348 | 2,081 | 1.13× | Win |
| Twitter Small (prettified) | 2,752 | 2,648 | 1.04× | Win |
| Update Center Small (minified) | 3,291 | 3,122 | 1.05× | Win |
| Update Center Small (prettified) | 3,361 | 3,626 | 0.93× | **Loss** |

**Linux / GCC 16.2 (Xeon 6975P-C, AVX-512)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,689 | 1,289 | 1.31× | Win |
| Apache Builds (prettified) | 1,769 | 1,648 | 1.07× | Win |
| Canada (minified) | 899 | 776 | 1.16× | Win |
| Canada (prettified) | 1,935 | 1,711 | 1.13× | Win |
| CitmCatalog (minified) | 1,895 | 1,573 | 1.20× | Win |
| CitmCatalog (prettified) | 3,440 | 3,129 | 1.10× | Win |
| Discord (minified) | 2,133 | 1,464 | 1.46× | Win |
| Discord (prettified) | 2,740 | 2,066 | 1.33× | Win |
| Github Events (minified) | 1,798 | 1,488 | 1.21× | Win |
| Github Events (prettified) | 1,945 | 1,769 | 1.10× | Win |
| Google Maps Response (minified) | 1,553 | 1,191 | 1.30× | Win |
| Google Maps Response (prettified) | 2,553 | 2,295 | 1.11× | Win |
| Instruments (minified) | 2,218 | 1,453 | 1.53× | Win |
| Instruments (prettified) | 3,263 | 2,303 | 1.42× | Win |
| Marine IK (minified) | 609 | 666 | 0.91× | **Loss** |
| Marine IK (prettified) | 2,258 | 2,333 | 0.97× | **Loss** |
| Mesh (minified) | 1,046 | 992 | 1.05× | Win |
| Mesh (prettified) | 1,616 | 1,567 | 1.03× | Win |
| Semantic Scholar (minified) | 1,660 | 1,482 | 1.12× | Win |
| Semantic Scholar (prettified) | 1,783 | 1,766 | 1.01× | Win |
| Twitter (minified) | 1,855 | 1,525 | 1.22× | Win |
| Twitter (prettified) | 2,185 | 1,943 | 1.12× | Win |
| Update Center (minified) | 1,075 | 1,116 | 0.96× | **Loss** |
| Update Center (prettified) | 1,212 | 1,431 | 0.85× | **Loss** |
| Apache Builds Small (minified) | 1,711 | 1,315 | 1.30× | Win |
| Apache Builds Small (prettified) | 1,942 | 1,594 | 1.22× | Win |
| Canada Small (minified) | 822 | 700 | 1.17× | Win |
| Canada Small (prettified) | 1,874 | 1,626 | 1.15× | Win |
| CitmCatalog Small (minified) | 1,251 | 899 | 1.39× | Win |
| CitmCatalog Small (prettified) | 1,951 | 1,623 | 1.20× | Win |
| Discord Small (minified) | 1,434 | 1,228 | 1.17× | Win |
| Discord Small (prettified) | 1,842 | 1,623 | 1.13× | Win |
| Github Events Small (minified) | 1,206 | 1,172 | 1.03× | Win |
| Github Events Small (prettified) | 1,400 | 1,320 | 1.06× | Win |
| Google Maps Response Small (minified) | 1,492 | 1,131 | 1.32× | Win |
| Google Maps Response Small (prettified) | 2,559 | 2,245 | 1.14× | Win |
| Instruments Small (minified) | 1,628 | 1,240 | 1.31× | Win |
| Instruments Small (prettified) | 2,461 | 1,967 | 1.25× | Win |
| Marine IK Small (minified) | 697 | 575 | 1.21× | Win |
| Marine IK Small (prettified) | 2,357 | 2,027 | 1.16× | Win |
| Mesh Small (minified) | 712 | 582 | 1.22× | Win |
| Mesh Small (prettified) | 1,093 | 1,031 | 1.06× | Win |
| Semantic Scholar Small (minified) | 1,657 | 1,633 | 1.01× | Win |
| Semantic Scholar Small (prettified) | 1,741 | 1,926 | 0.90× | **Loss** |
| Twitter Small (minified) | 1,257 | 1,292 | 0.97× | **Loss** |
| Twitter Small (prettified) | 1,491 | 1,708 | 0.87× | **Loss** |
| Update Center Small (minified) | 1,969 | 2,008 | 0.98× | **Loss** |
| Update Center Small (prettified) | 2,217 | 2,280 | 0.97× | **Loss** |

#### Freshly allocated objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 29 | 3 | 16 | 48 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 27 | 3 | 18 | 48 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 25 | 2 | 21 | 48 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 34 | 5 | 9 | 47 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 40 | 1 | 7 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 31 | 2 | 15 | 48 of 48 |
| **Aggregate** | **186** | **16** | **86** | **287 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 47 / 0 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 43 / 0 / 5 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 41 / 1 / 6 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 48 / 0 / 0 | 48 / 0 / 0 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 48 / 0 / 0 | 44 / 0 / 4 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 48 / 0 / 0 | 43 / 0 / 5 |
| **Aggregate** | **288 / 0 / 0** | **266 / 1 / 21** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.09× / 1.11× | 0.99× / 1.24× | 0.96× / 1.31× | 1.10× / 1.35× | 1.07× / 1.33× | 0.97× / 1.29× |
| Apache Builds (prettified) | 1.01× / 1.02× | 1.03× / 1.05× | 0.99× / 1.10× | 1.13× / 1.23× | 1.01× / 1.11× | 0.95× / 1.07× |
| Canada (minified) | 3.65× / 6.74× | 3.97× / 5.68× | 3.60× / 5.59× | 2.28× / 3.12× | 2.27× / 2.54× | 2.21× / 2.70× |
| Canada (prettified) | 2.63× / 4.46× | 3.18× / 4.21× | 2.81× / 4.08× | 2.11× / 2.50× | 2.04× / 2.27× | 2.12× / 2.36× |
| CitmCatalog (minified) | 1.22× / 1.60× | 1.13× / 1.86× | 1.23× / 1.61× | 1.16× / 1.64× | 1.09× / 1.34× | 1.25× / 1.47× |
| CitmCatalog (prettified) | 1.71× / 2.28× | 1.71× / 2.45× | 1.76× / 2.26× | 1.60× / 2.10× | 1.72× / 1.95× | 1.76× / 1.96× |
| Discord (minified) | 1.03× / 1.19× | 1.00× / 1.19× | 1.05× / 1.20× | 1.05× / 1.28× | 1.05× / 1.30× | 1.03× / 1.20× |
| Discord (prettified) | 1.02× / 1.14× | 1.01× / 1.07× | 1.04× / 1.08× | 1.06× / 1.24× | 1.07× / 1.21× | 1.03× / 1.15× |
| Github Events (minified) | 1.10× / 1.82× | 1.20× / 1.77× | 1.13× / 1.69× | 1.07× / 1.81× | 1.11× / 1.41× | 1.03× / 1.42× |
| Github Events (prettified) | 1.06× / 1.54× | 1.13× / 1.49× | 0.97× / 1.33× | 1.08× / 1.63× | 1.07× / 1.29× | 1.00× / 1.23× |
| Google Maps Response (minified) | 0.90× / 1.89× | 0.82× / 1.21× | 0.77× / 1.30× | 1.11× / 2.10× | 0.93× / 1.22× | 0.78× / 1.26× |
| Google Maps Response (prettified) | 0.84× / 1.86× | 0.78× / 1.12× | 0.78× / 1.19× | 0.88× / 1.79× | 0.79× / 1.12× | 0.71× / 1.14× |
| Instruments (minified) | 1.15× / 1.56× | 1.12× / 1.30× | 1.01× / 1.20× | 1.22× / 1.62× | 1.18× / 1.21× | 1.06× / 1.26× |
| Instruments (prettified) | 1.02× / 1.36× | 0.96× / 1.23× | 0.97× / 1.17× | 1.12× / 1.44× | 1.13× / 1.09× | 0.97× / 1.13× |
| Marine IK (minified) | 5.46× / 7.63× | 5.82× / 8.45× | 5.93× / 7.59× | 4.15× / 3.75× | 5.45× / 5.58× | 5.19× / 4.88× |
| Marine IK (prettified) | 2.42× / 3.40× | 2.52× / 3.45× | 2.56× / 3.51× | 2.22× / 2.73× | 2.14× / 2.39× | 2.23× / 2.51× |
| Mesh (minified) | 1.26× / 1.68× | 1.19× / 1.57× | 1.25× / 1.46× | 1.10× / 1.43× | 1.30× / 1.52× | 1.43× / 1.48× |
| Mesh (prettified) | 0.88× / 1.37× | 1.04× / 1.26× | 1.10× / 1.31× | 0.92× / 1.26× | 1.09× / 1.22× | 1.12× / 1.17× |
| Semantic Scholar (minified) | 1.10× / 1.43× | 1.14× / 1.33× | 1.08× / 1.21× | 1.10× / 1.22× (n/c) | 1.03× / 1.18× | 0.98× / 1.20× |
| Semantic Scholar (prettified) | 0.92× / 1.49× | 1.25× / 1.50× | 1.07× / 1.14× | 1.03× / 1.15× | 0.98× / 1.08× | 0.98× / 1.12× |
| Twitter (minified) | 1.09× / 1.72× | 1.14× / 1.66× | 1.16× / 1.64× | 1.11× / 1.47× | 1.09× / 1.34× | 1.11× / 1.37× |
| Twitter (prettified) | 1.14× / 1.65× | 1.16× / 1.54× | 1.16× / 1.50× | 1.09× / 1.34× | 1.11× / 1.26× | 1.13× / 1.32× |
| Update Center (minified) | 0.89× / 1.15× | 0.90× / 1.22× | 0.81× / 1.19× | 0.87× / 1.21× | 0.77× / 1.21× | 0.71× / 1.25× |
| Update Center (prettified) | 0.92× / 1.13× | 0.92× / 1.10× | 0.88× / 1.13× | 0.91× / 1.13× | 0.86× / 1.03× | 0.82× / 1.10× |
| Apache Builds Small (minified) | 1.02× / 1.54× | 0.93× / 1.34× | 0.84× / 1.48× | 1.01× / 1.66× | 1.33× / 1.64× | 1.04× / 1.41× |
| Apache Builds Small (prettified) | 0.98× / 1.45× | 0.80× / 1.21× | 0.85× / 1.22× | 0.96× / 1.54× | 1.05× / 1.21× | 1.08× / 1.15× |
| Canada Small (minified) | 2.00× / 3.39× | 2.22× / 3.37× | 2.41× / 3.56× | 1.79× / 2.50× | 1.89× / 2.35× | 1.81× / 2.33× |
| Canada Small (prettified) | 1.86× / 2.99× | 2.18× / 3.04× | 1.99× / 3.05× | 1.73× / 2.16× | 1.59× / 1.85× | 1.52× / 1.85× |
| CitmCatalog Small (minified) | 1.05× / 1.55× | 1.00× / 1.41× | 1.07× / 1.32× | 1.05× / 1.57× | 1.09× / 1.27× | 1.16× / 1.47× |
| CitmCatalog Small (prettified) | 1.17× / 1.66× | 1.17× / 1.49× | 1.07× / 1.42× | 1.09× / 1.55× | 1.15× / 1.31× | 1.26× / 1.42× |
| Discord Small (minified) | 1.05× / 1.43× | 1.12× / 1.23× | 0.99× / 1.20× | 1.09× / 1.44× | 1.14× / 1.21× | 1.18× / 1.37× |
| Discord Small (prettified) | 0.55× / 1.36× | 0.99× / 1.04× | 0.99× / 1.01× | 2.05× / 1.23× | 1.07× / 1.11× | 1.19× / 1.23× |
| Github Events Small (minified) | 1.01× / 1.37× | 0.86× / 1.35× | 0.97× / 1.24× | 1.00× / 1.33× | 1.09× / 1.36× | 1.13× / 1.35× |
| Github Events Small (prettified) | 0.97× / 1.31× | 1.03× / 1.15× | 0.89× / 1.22× | 0.90× / 1.25× | 1.03× / 1.24× | 0.94× / 1.24× |
| Google Maps Response Small (minified) | 0.90× / 1.92× | 0.85× / 1.20× | 0.82× / 1.21× | 1.03× / 1.78× | 1.05× / 1.20× | 0.94× / 1.28× |
| Google Maps Response Small (prettified) | 0.87× / 1.71× | 0.76× / 1.16× | 0.76× / 1.22× | 0.86× / 1.69× | 0.87× / 1.08× | 0.78× / 1.19× |
| Instruments Small (minified) | 1.11× / 1.67× | 1.22× / 1.62× | 1.11× / 1.47× | 1.30× / 1.64× | 1.28× / 1.33× | 1.33× / 1.56× |
| Instruments Small (prettified) | 1.05× / 1.55× | 1.11× / 1.47× | 1.08× / 1.31× | 1.14× / 1.46× | 1.22× / 1.26× | 1.14× / 1.32× |
| Marine IK Small (minified) | 1.88× / 2.48× | 2.23× / 2.87× | 2.24× / 2.87× | 1.79× / 4.09× | 1.94× / 2.13× | 1.84× / 2.12× |
| Marine IK Small (prettified) | 1.58× / 2.30× | 1.94× / 2.72× | 1.72× / 2.28× | 1.63× / 2.05× | 1.64× / 1.79× | 1.60× / 1.67× |
| Mesh Small (minified) | 1.08× / 1.79× | 1.00× / 1.29× | 1.08× / 1.39× | 1.09× / 2.09× | 1.05× / 1.29× | 1.14× / 1.34× |
| Mesh Small (prettified) | 0.89× / 1.77× | 0.99× / 1.23× | 1.00× / 1.24× | 0.88× / 1.78× | 0.98× / 1.23× | 0.98× / 1.05× |
| Semantic Scholar Small (minified) | 0.90× / 1.57× | 0.93× / 1.18× | 0.94× / 1.21× | 1.03× / 1.41× | 1.07× / 1.14× | 1.00× / 1.28× |
| Semantic Scholar Small (prettified) | 0.84× / 1.51× | 0.84× / 1.10× | 0.90× / 1.16× | 1.01× / 1.21× | 1.00× / 1.04× | 0.90× / 1.20× |
| Twitter Small (minified) | 1.00× / 1.36× | 1.03× / 1.27× | 0.99× / 1.22× | 1.01× / 1.17× | 1.11× / 1.12× | 1.05× / 1.32× |
| Twitter Small (prettified) | 0.92× / 1.31× | 0.98× / 1.23× | 0.97× / 1.16× | 2.03× / 1.05× | 1.09× / 1.10× | 1.13× / 1.32× |
| Update Center Small (minified) | 1.05× / 1.24× | 0.91× / 1.17× | 0.86× / 1.25× | 1.00× / 1.13× | 1.02× / 1.16× | 1.03× / 1.18× |
| Update Center Small (prettified) | 0.99× / 1.20× | 1.02× / 1.02× | 0.96× / 1.06× | 0.93× / 1.14× | 1.03× / 1.10× | 0.96× / 1.13× |

#### Reused objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 28 | 5 | 15 | 48 of 48 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 27 | 2 | 19 | 47 of 48 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 27 | 1 | 20 | 48 of 48 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 35 | 2 | 11 | 47 of 48 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 39 | 2 | 7 | 48 of 48 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 36 | 0 | 12 | 47 of 48 |
| **Aggregate** | **192** | **12** | **84** | **285 of 288** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 47 / 1 / 0 | 47 / 0 / 1 |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 40 / 1 / 7 |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 48 / 0 / 0 | 39 / 0 / 9 |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 48 / 0 / 0 | 47 / 0 / 1 |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 46 / 0 / 2 | 42 / 0 / 6 |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 47 / 0 / 1 | 41 / 0 / 7 |
| **Aggregate** | **284 / 1 / 3** | **256 / 1 / 31** |

| Sparse test | AMD Windows / MSVC | AMD Linux / Clang | AMD Linux / GCC | Intel Windows / MSVC | Intel Linux / Clang | Intel Linux / GCC |
|---|---|---|---|---|---|---|
| Apache Builds (minified) | 1.13× / 1.14× | 1.00× / 1.28× | 0.94× / 1.28× | 1.14× / 1.49× | 1.09× / 1.34× | 0.99× / 1.22× |
| Apache Builds (prettified) | 0.99× / 1.00× | 1.03× / 1.07× | 1.00× / 1.04× | 1.20× / 1.33× | 1.01× / 0.99× | 0.93× / 1.05× |
| Canada (minified) | 3.46× / 6.63× | 4.09× / 6.11× | 3.62× / 5.63× | 2.30× / 3.14× | 2.25× / 2.58× | 2.21× / 2.69× |
| Canada (prettified) | 2.70× / 4.49× | 3.30× / 4.55× | 2.81× / 4.09× | 2.11× / 2.50× | 2.05× / 2.27× | 2.10× / 2.34× |
| CitmCatalog (minified) | 1.26× / 1.65× | 1.20× / 1.88× | 1.22× / 1.71× | 1.17× / 1.62× | 1.08× / 1.31× | 1.25× / 1.46× |
| CitmCatalog (prettified) | 1.72× / 2.35× | 1.69× / 2.46× | 1.65× / 2.22× | 1.62× / 2.11× | 1.74× / 1.94× | 1.76× / 1.94× |
| Discord (minified) | 1.08× / 1.10× | 1.00× / 1.19× | 1.06× / 1.29× | 1.05× / 1.24× | 1.08× / 1.30× | 1.03× / 1.19× |
| Discord (prettified) | 1.03× / 1.06× | 1.04× / 1.08× | 1.07× / 1.13× | 1.07× / 1.18× | 1.09× / 1.20× | 1.05× / 1.12× |
| Github Events (minified) | 1.13× / 1.64× | 1.20× / 1.68× | 1.12× / 1.58× | 1.16× / 1.71× | 1.12× / 1.39× | 1.05× / 1.39× |
| Github Events (prettified) | 1.01× / 1.39× | 1.17× / 1.47× | 0.97× / 1.25× | 1.10× / 1.45× | 1.11× / 1.24× | 1.02× / 1.21× |
| Google Maps Response (minified) | 0.89× / 1.96× | 0.83× / 1.20× | 0.74× / 1.29× | 1.08× / 2.06× | 0.94× / 1.23× | 0.79× / 1.23× |
| Google Maps Response (prettified) | 0.82× / 1.75× | 0.77× / 1.15× | 0.78× / 1.17× | 0.85× / 1.86× | 0.78× / 1.13× | 0.73× / 1.13× |
| Instruments (minified) | 1.13× / 1.51× | 1.07× / 1.34× | 1.02× / 1.22× | 1.24× / 1.59× | 1.18× / 1.19× | 1.07× / 1.26× |
| Instruments (prettified) | 1.00× / 1.32× | 1.01× / 1.20× | 0.97× / 1.17× | 1.10× / 1.35× | 1.14× / 1.07× | 0.99× / 1.14× |
| Marine IK (minified) | 5.50× / 7.69× | 5.57× / 8.43× | 5.57× / 7.71× | 2.99× / 3.96× | 5.43× / 5.55× | 5.22× / 4.90× |
| Marine IK (prettified) | 2.39× / 3.37× | 2.52× / 3.42× | 2.55× / 3.52× | 2.21× / 2.75× | 2.14× / 2.40× | 2.21× / 2.48× |
| Mesh (minified) | 1.24× / 1.59× | 1.19× / 1.50× | 1.30× / 1.46× | 1.10× / 1.30× | 1.29× / 1.40× | 1.43× / 1.36× |
| Mesh (prettified) | 0.89× / 1.34× | 1.02× / 1.17× | 1.10× / 1.34× | 0.95× / 1.14× | 1.04× / 1.14× | 1.12× / 1.09× |
| Semantic Scholar (minified) | 1.06× / 1.42× | 1.14× / 1.34× | 1.09× / 1.20× | 1.08× / 1.27× | 1.03× / 1.15× | 0.98× / 1.18× |
| Semantic Scholar (prettified) | 1.05× / 1.44× | 1.18× / 1.35× (n/c) | 1.01× / 1.09× | 1.04× / 1.19× | 0.97× / 1.05× | 0.98× / 1.10× |
| Twitter (minified) | 1.06× / 1.68× | 1.14× / 1.62× | 1.17× / 1.58× | 1.11× / 1.45× | 1.10× / 1.35× | 1.11× / 1.39× |
| Twitter (prettified) | 1.13× / 1.64× | 1.32× / 1.66× | 1.16× / 1.59× | 1.17× / 1.42× | 1.12× / 1.28× | 1.14× / 1.32× |
| Update Center (minified) | 0.88× / 1.19× | 0.82× / 1.29× | 0.78× / 1.25× | 0.83× / 1.27× | 0.78× / 1.13× | 0.68× / 1.27× |
| Update Center (prettified) | 0.88× / 1.19× | 0.85× / 1.04× | 0.82× / 1.18× | 0.90× / 1.16× | 0.83× / 1.04× | 0.78× / 1.09× |
| Apache Builds Small (minified) | 1.02× / 1.18× | 0.90× / 1.25× | 0.85× / 1.35× | 1.05× / 1.32× | 1.32× / 1.40× | 1.04× / 1.26× |
| Apache Builds Small (prettified) | 0.93× / 1.09× | 0.81× / 1.07× | 0.82× / 1.11× | 0.97× / 1.14× | 1.13× / 1.14× | 1.07× / 1.05× |
| Canada Small (minified) | 2.29× / 3.85× | 2.27× / 3.49× | 2.46× / 3.76× | 1.90× / 2.57× | 2.02× / 2.64× | 2.01× / 2.65× |
| Canada Small (prettified) | 1.97× / 3.26× | 2.21× / 3.05× | 2.06× / 2.99× | 1.80× / 2.26× | 1.71× / 1.97× | 1.61× / 2.00× |
| CitmCatalog Small (minified) | 0.99× / 1.33× | 1.02× / 1.35× | 1.05× / 1.31× | 1.06× / 1.39× | 1.12× / 1.31× | 1.12× / 1.40× |
| CitmCatalog Small (prettified) | 1.16× / 1.54× | 1.14× / 1.43× | 1.14× / 1.35× | 1.20× / 1.38× | 1.22× / 1.35× | 1.26× / 1.41× |
| Discord Small (minified) | 1.01× / 1.21× | 1.05× / 1.23× | 1.02× / 1.14× | 1.08× / 1.28× | 1.12× / 1.13× | 1.21× / 1.31× |
| Discord Small (prettified) | 1.01× / 1.15× | 0.96× / 1.06× | 1.01× / 1.05× | 0.97× / 1.04× | 1.07× / 1.05× | 1.12× / 1.14× |
| Github Events Small (minified) | 0.91× / 1.36× | 0.94× / 1.23× | 0.93× / 1.26× | 2.10× / 1.23× | 1.09× / 1.29× | 1.21× / 1.68× |
| Github Events Small (prettified) | 1.43× / 1.09× | 0.98× / 1.09× | 0.90× / 1.18× | 0.98× / 1.19× | 1.08× / 1.20× | 1.09× / 1.30× |
| Google Maps Response Small (minified) | 0.83× / 1.91× | 0.82× / 1.17× | 0.78× / 1.25× | 1.05× / 1.80× | 1.01× / 1.20× | 0.94× / 1.26× |
| Google Maps Response Small (prettified) | 0.82× / 1.76× | 0.77× / 1.12× | 0.72× / 1.14× | 0.86× / 1.75× | 0.87× / 1.10× | 0.84× / 1.11× |
| Instruments Small (minified) | 1.15× / 1.66× | 1.17× / 1.44× | 1.15× / 1.46× | 1.37× / 1.53× | 1.31× / 1.27× | 1.35× / 1.48× |
| Instruments Small (prettified) | 1.11× / 1.51× | 1.14× / 1.29× | 1.12× / 1.30× | 1.14× / 1.27× | 1.20× / 1.18× | 1.17× / 1.29× |
| Marine IK Small (minified) | 2.01× / 2.90× | 2.30× / 3.07× | 2.35× / 3.03× | 2.05× / 2.53× | 2.02× / 2.28× | 1.98× / 2.34× |
| Marine IK Small (prettified) | 1.66× / 2.39× | 1.91× / 2.55× | 1.76× / 2.35× | 1.80× / 2.26× | 1.64× / 1.85× | 1.84× / 1.91× |
| Mesh Small (minified) | 1.11× / 1.28× | 0.96× / 1.17× | 1.07× / 1.32× | 1.10× / 1.21× | 1.10× / 1.17× | 1.25× / 1.18× |
| Mesh Small (prettified) | 0.85× / 1.26× | 0.92× / 1.13× | 1.00× / 1.23× | 0.79× / 1.16× | 1.02× / 1.07× | 1.01× / 0.92× |
| Semantic Scholar Small (minified) | 0.93× / 1.50× | 0.92× / 1.20× | 0.91× / 1.26× | 1.05× / 1.33× | 1.07× / 1.11× | 1.02× / 1.21× |
| Semantic Scholar Small (prettified) | 0.85× / 1.46× | 0.84× / 1.10× | 0.90× / 1.09× | 0.98× / 1.21× | 0.98× / 0.99× | 0.92× / 1.12× |
| Twitter Small (minified) | 1.00× / 1.35× | 0.98× / 1.21× | 0.98× / 1.23× | 0.94× / 1.12× | 1.08× / 1.08× | 1.07× / 1.31× |
| Twitter Small (prettified) | 0.90× / 1.37× | 0.94× / 1.16× | 0.95× / 1.18× | 0.97× / 1.09× | 1.08× / 1.06× | 1.07× / 1.16× |
| Update Center Small (minified) | 1.04× / 1.32× | 0.94× / 1.20× | 0.88× / 1.19× | 0.99× / 1.19× (n/c) | 1.01× / 1.19× | 1.03× / 1.25× (n/c) |
| Update Center Small (prettified) | 0.98× / 1.23× | 0.93× / 1.04× | 0.91× / 1.01× | 1.02× / 1.11× | 0.99× / 1.12× | 1.05× / 1.16× |

#### Validation

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Windows / MSVC 19.52 (EPYC 9V45, AVX-512) | 4,240 | 2,420 | 1.75× | Win |
| Linux / Clang 24.0 (EPYC 9V45, AVX-512) | 6,514 | 2,598 | 2.51× | Win |
| Linux / GCC 16.2 (EPYC 9V45, AVX-512) | 5,530 | 2,351 | 2.35× | Win |
| Windows / MSVC 19.52 (Xeon 8573C, AVX-512) | 3,298 | 1,308 | 2.52× | Win |
| Linux / Clang 24.0 (Xeon 6975P-C, AVX-512) | 4,503 | 1,984 | 2.27× | Win |
| Linux / GCC 16.2 (Xeon 6975P-C, AVX-512) | 4,812 | 1,721 | 2.80× | Win |

### 2.9 SVE2 builds

The same tests also ran on two SVE2 builds, on a Pixel 10. They are not part of the totals in the sections above.

The setup:

- **Device:** a Google Pixel 10 (Tensor G5) with Android 16, pinned to its one Cortex-X4 core. Jsonifier runs its 128-bit SVE2 kernel and simdjson its arm64 kernel.
- **Data:** the Json-Performance branch [`benchmarking-sve2-main`](https://github.com/nihilai-collective/Json-Performance/tree/benchmarking-sve2-main), which also lists the build steps. The sweep ran on December 31, 2026.
- **Versions:** Clang 23.1.6 with Android NDK r28c, and GCC 16.2.0. Jsonifier [951e1d3](https://github.com/nihilai-collective/jsonifier/commit/951e1d3), simdjson [e148475](https://github.com/simdjson/simdjson/commit/e14847559), Glaze [5f35c55](https://github.com/stephenberry/glaze/commit/5f35c55c) and BenchmarkSuite [32342cd](https://github.com/nihilai-collective/benchmarksuite/commit/32342cd). The limits are the same.
- **Comparing:** Android's NDK has no GCC, so the GCC build is a static binary with glibc and libstdc++, where the Clang one uses Android's own C library and libc++. Only compare results within one build, since comparing the two also compares those.

#### Freshly allocated objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 38 | 1 | 9 | 48 of 48 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 47 | 0 | 1 | 47 of 48 |
| **Aggregate** | **85** | **1** | **10** | **95 of 96** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 51 / 0 / 2 | 50 / 0 / 3 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 53 / 0 / 0 | 53 / 0 / 0 |
| **Aggregate** | **104 / 0 / 2** | **103 / 0 / 3** |

**Android / Clang 23.1 (Pixel 10, SVE2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,389 | n/a | 349 | n/a | n/a | Win |
| Double (POD) | 665 | n/a | 327 | n/a | n/a | Win |
| Int64 (POD) | 556 | n/a | 212 | n/a | n/a | Win |
| String (POD) | 450 | n/a | 405 | n/a | n/a | Win |
| Uint64 (POD) | 584 | n/a | 213 | n/a | n/a | Win |
| Apache Builds (minified) | 816 | 788 | 642 | 1.04× | Fused | Win |
| Apache Builds (prettified) | 987 | 888 | 847 | 1.11× | Fused | Win |
| Canada (minified) | 371 | 327 | 209 | 1.13× | Fused | Win |
| Canada (prettified) | 774 | 635 | 419 | 1.22× | Fused | Win |
| CitmCatalog (minified) | 1,361 | 1,040 | 615 | 1.31× | Fused | Win |
| CitmCatalog (prettified) | 2,464 | 2,122 | 1,325 | 1.16× | Fused | Win |
| Discord (minified) | 1,811 | 1,379 | 816 | 1.31× | Fused | Win |
| Discord (prettified) | 2,212 | 1,849 | 1,177 | 1.20× | Fused | Win |
| Github Events (minified) | 671 | 651 | 645 | 1.03× | Fused | Win |
| Github Events (prettified) | 737 | 709 | 770 | 1.04× | Fused | Loss |
| Google Maps Response (minified) | 1,436 | 1,218 | 747 | 1.18× | Fused | Win |
| Google Maps Response (prettified) | 2,536 | 1,981 | 1,535 | 1.28× | Fused | Win |
| Instruments (minified) | 1,763 | 1,394 | 948 | 1.26× | Fused | Win |
| Instruments (prettified) | 2,510 | 2,156 | 1,544 | 1.16× | Fused | Win |
| Marine IK (minified) | 417 | 321 | 221 | 1.30× | Fused | Win |
| Marine IK (prettified) | 1,367 | 1,113 | 675 | 1.23× | Fused | Win |
| Mesh (minified) | 819 | 695 | 466 | 1.18× | Fused | Win |
| Mesh (prettified) | 1,184 | 1,117 | 748 | 1.06× | Fused | Win |
| Semantic Scholar (minified) | 376 | 352 | 331 | 1.07× | Fused | Win |
| Semantic Scholar (prettified) | 438 | 412 | 398 | 1.06× | Fused | Win |
| Twitter (minified) | 972 | 899 | 833 | 1.08× | Fused | Win |
| Twitter (prettified) | 1,245 | 1,136 | 1,115 | 1.10× | Fused | Win |
| Update Center (minified) | 752 | 674 | 639 | 1.12× | Fused | Win |
| Update Center (prettified) | 914 | 819 | 822 | 1.12× | Fused | Win |
| Apache Builds Small (minified) | 872 | 883 | 783 | 0.99× | Two-stage | Win |
| Apache Builds Small (prettified) | 1,017 | 1,032 | 900 | 0.99× | Two-stage | Win |
| Canada Small (minified) | 444 | 378 | 241 | 1.17× | Fused | Win |
| Canada Small (prettified) | 870 | 979 | 560 | 0.89× | Two-stage | Win |
| CitmCatalog Small (minified) | 535 | 580 | 373 | 0.92× | Two-stage | Win |
| CitmCatalog Small (prettified) | 1,108 | 1,053 | 762 | 1.05× | Fused | Win |
| Discord Small (minified) | 1,475 | 1,295 | 941 | 1.14× | Fused | Win |
| Discord Small (prettified) | 1,571 | 1,606 | 1,262 | 0.98× | Two-stage | Win |
| Github Events Small (minified) | 983 | 852 | 909 | 1.15× | Fused | Win |
| Github Events Small (prettified) | 1,042 | 1,024 | 1,130 | 1.02× | Fused | Loss |
| Google Maps Response Small (minified) | 1,484 | 1,080 | 644 | 1.37× | Fused | Win |
| Google Maps Response Small (prettified) | 1,848 | 2,023 | 1,486 | 0.91× | Two-stage | Win |
| Instruments Small (minified) | 1,630 | 1,436 | 753 | 1.13× | Fused | Win |
| Instruments Small (prettified) | 2,554 | 2,229 | 1,432 | 1.15× | Fused | Win |
| Marine IK Small (minified) | 381 | 378 | 185 | 1.01× | Fused | Win |
| Marine IK Small (prettified) | 1,345 | 1,273 | 743 | 1.06× | Fused | Win |
| Mesh Small (minified) | 447 | 464 | 221 | 0.96× | Two-stage | Win |
| Mesh Small (prettified) | 821 | 817 | 365 | 1.00× | Tie | Win |
| Semantic Scholar Small (minified) | 982 | 958 | 760 | 1.02× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,123 | 1,114 | 1,024 | 1.01× | Fused | Win |
| Twitter Small (minified) | 1,223 | 1,284 | 1,198 | 0.95× | Two-stage | Win |
| Twitter Small (prettified) | 1,463 | 1,568 | 1,527 | 0.93× | Two-stage | Win |
| Update Center Small (minified) | 1,333 | 1,213 | 1,156 | 1.10× | Fused | Win |
| Update Center Small (prettified) | 1,442 | 1,205 | 1,326 | 1.20× | Fused | Win |

**Android / GCC 16.2 (Pixel 10, SVE2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| Bool (POD) | 1,379 | n/a | 446 | n/a | n/a | Win |
| Double (POD) | 769 | n/a | 348 | n/a | n/a | Win |
| Int64 (POD) | 612 | n/a | 213 | n/a | n/a | Win |
| String (POD) | 1,217 | n/a | 935 | n/a | n/a | Win |
| Uint64 (POD) | 649 | n/a | 224 | n/a | n/a | Win |
| Apache Builds (minified) | 1,181 | 1,132 | 884 | 1.04× | Fused | Win |
| Apache Builds (prettified) | 1,418 | 1,234 | 1,118 | 1.15× | Fused | Win |
| Canada (minified) | 743 | 696 | 540 | 1.07× | Fused | Win |
| Canada (prettified) | 1,505 | 1,398 | 1,121 | 1.08× | Fused | Win |
| CitmCatalog (minified) | 1,875 | 1,292 | 984 | 1.45× | Fused | Win |
| CitmCatalog (prettified) | 3,131 | 2,568 | 1,995 | 1.22× | Fused | Win |
| Discord (minified) | 1,753 | 1,352 | 1,000 | 1.30× | Fused | Win |
| Discord (prettified) | 2,192 | 1,885 | 1,437 | 1.16× | Fused | Win |
| Github Events (minified) | 1,453 | 1,273 | 1,150 | 1.14× | Fused | Win |
| Github Events (prettified) | 1,540 | 1,395 | 1,353 | 1.10× | Fused | Win |
| Google Maps Response (minified) | 1,813 | 1,380 | 714 | 1.31× | Fused | Win |
| Google Maps Response (prettified) | 3,023 | 2,450 | 1,497 | 1.23× | Fused | Win |
| Instruments (minified) | 2,271 | 1,639 | 1,119 | 1.39× | Fused | Win |
| Instruments (prettified) | 3,142 | 2,485 | 1,810 | 1.26× | Fused | Win |
| Marine IK (minified) | 701 | 551 | 461 | 1.27× | Fused | Win |
| Marine IK (prettified) | 1,922 | 1,869 | 1,502 | 1.03× | Fused | Win |
| Mesh (minified) | 1,307 | 983 | 762 | 1.33× | Fused | Win |
| Mesh (prettified) | 1,606 | 1,526 | 1,204 | 1.05× | Fused | Win |
| Semantic Scholar (minified) | 881 | 789 | 707 (n/c) | 1.12× | Fused | Win |
| Semantic Scholar (prettified) | 1,023 | 887 | 833 | 1.15× | Fused | Win |
| Twitter (minified) | 1,709 | 1,424 | 1,128 | 1.20× | Fused | Win |
| Twitter (prettified) | 1,968 | 1,732 | 1,453 | 1.14× | Fused | Win |
| Update Center (minified) | 906 | 804 | 736 | 1.13× | Fused | Win |
| Update Center (prettified) | 1,107 | 981 | 943 | 1.13× | Fused | Win |
| Apache Builds Small (minified) | 1,788 | 1,607 | 1,052 | 1.11× | Fused | Win |
| Apache Builds Small (prettified) | 2,086 | 1,858 | 1,305 | 1.12× | Fused | Win |
| Canada Small (minified) | 797 | 741 | 570 | 1.07× | Fused | Win |
| Canada Small (prettified) | 1,698 | 1,564 | 1,226 | 1.09× | Fused | Win |
| CitmCatalog Small (minified) | 1,181 | 953 | 747 | 1.24× | Fused | Win |
| CitmCatalog Small (prettified) | 1,783 | 1,598 | 1,270 | 1.12× | Fused | Win |
| Discord Small (minified) | 1,737 | 1,422 | 953 | 1.22× | Fused | Win |
| Discord Small (prettified) | 2,042 | 1,777 | 1,285 | 1.15× | Fused | Win |
| Github Events Small (minified) | 1,699 | 1,480 | 1,204 | 1.15× | Fused | Win |
| Github Events Small (prettified) | 1,916 | 1,689 | 1,496 | 1.13× | Fused | Win |
| Google Maps Response Small (minified) | 1,739 | 1,320 | 750 | 1.32× | Fused | Win |
| Google Maps Response Small (prettified) | 2,923 | 2,375 | 1,502 | 1.23× | Fused | Win |
| Instruments Small (minified) | 2,605 | 1,777 | 1,131 | 1.47× | Fused | Win |
| Instruments Small (prettified) | 3,373 | 2,705 | 1,846 | 1.25× | Fused | Win |
| Marine IK Small (minified) | 766 | 633 | 436 | 1.21× | Fused | Win |
| Marine IK Small (prettified) | 2,197 | 2,153 | 1,543 | 1.02× | Fused | Win |
| Mesh Small (minified) | 1,056 | 851 | 552 | 1.24× | Fused | Win |
| Mesh Small (prettified) | 1,257 | 1,425 | 955 | 0.88× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,076 | 1,732 | 1,217 | 1.20× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,269 | 1,946 | 1,551 | 1.17× | Fused | Win |
| Twitter Small (minified) | 2,166 | 1,690 | 1,384 | 1.28× | Fused | Win |
| Twitter Small (prettified) | 2,342 | 1,981 | 1,769 | 1.18× | Fused | Win |
| Update Center Small (minified) | 2,120 | 1,715 | 1,635 | 1.24× | Fused | Win |
| Update Center Small (prettified) | 2,251 | 1,844 | 1,851 | 1.22× | Fused | Win |

#### Reused objects

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 48 | 0 | 0 | 48 of 48 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 47 | 0 | 1 | 48 of 48 |
| **Aggregate** | **95** | **0** | **1** | **96 of 96** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 48 / 0 / 1 | 48 / 0 / 1 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 49 / 0 / 0 | 49 / 0 / 0 |
| **Aggregate** | **97 / 0 / 1** | **97 / 0 / 1** |

**Android / Clang 23.1 (Pixel 10, SVE2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 1,856 | n/a | 741 | n/a | n/a | Win |
| Apache Builds (minified) | 1,263 | 1,129 | 1,158 | 1.12× | Fused | Win |
| Apache Builds (prettified) | 1,452 | 1,305 | 1,468 | 1.11× | Fused | Loss |
| Canada (minified) | 536 | 425 | 248 | 1.26× | Fused | Win |
| Canada (prettified) | 1,089 | 937 | 529 | 1.16× | Fused | Win |
| CitmCatalog (minified) | 1,758 | 1,266 | 699 | 1.39× | Fused | Win |
| CitmCatalog (prettified) | 3,031 | 2,532 | 1,499 | 1.20× | Fused | Win |
| Discord (minified) | 2,383 | 1,703 | 1,247 | 1.40× | Fused | Win |
| Discord (prettified) | 2,764 | 2,217 | 1,781 | 1.25× | Fused | Win |
| Github Events (minified) | 1,563 | 1,463 | 1,420 | 1.07× | Fused | Win |
| Github Events (prettified) | 1,726 | 1,580 | 1,675 | 1.09× | Fused | Win |
| Google Maps Response (minified) | 1,731 | 1,264 | 884 | 1.37× | Fused | Win |
| Google Maps Response (prettified) | 2,646 | 2,194 | 1,759 | 1.21× | Fused | Win |
| Instruments (minified) | 2,236 | 1,667 | 1,076 | 1.34× | Fused | Win |
| Instruments (prettified) | 3,054 | 2,540 | 1,740 | 1.20× | Fused | Win |
| Marine IK (minified) | 547 | 395 | 262 | 1.39× | Fused | Win |
| Marine IK (prettified) | 1,665 | 1,302 | 801 | 1.28× | Fused | Win |
| Mesh (minified) | 1,255 | 1,016 | 664 | 1.23× | Fused | Win |
| Mesh (prettified) | 1,694 | 1,584 | 1,052 | 1.07× | Fused | Win |
| Semantic Scholar (minified) | 615 | 563 | 505 | 1.09× | Fused | Win |
| Semantic Scholar (prettified) | 717 | 638 | 591 | 1.12× | Fused | Win |
| Twitter (minified) | 1,908 | 1,688 | 1,423 | 1.13× | Fused | Win |
| Twitter (prettified) | 2,310 | 2,056 | 1,833 | 1.12× | Fused | Win |
| Update Center (minified) | 1,109 | 995 | 930 | 1.11× | Fused | Win |
| Update Center (prettified) | 1,326 | 1,182 | 1,194 | 1.12× | Fused | Win |
| Apache Builds Small (minified) | 1,459 | 1,300 | 1,201 | 1.12× | Fused | Win |
| Apache Builds Small (prettified) | 1,507 | 1,457 | 1,495 | 1.03× | Fused | Win |
| Canada Small (minified) | 698 | 618 | 340 | 1.13× | Fused | Win |
| Canada Small (prettified) | 1,495 | 1,364 | 779 | 1.10× | Fused | Win |
| CitmCatalog Small (minified) | 1,105 | 918 | 597 | 1.20× | Fused | Win |
| CitmCatalog Small (prettified) | 1,724 | 1,512 | 1,042 | 1.14× | Fused | Win |
| Discord Small (minified) | 1,944 | 1,591 | 1,223 | 1.22× | Fused | Win |
| Discord Small (prettified) | 2,210 | 1,907 | 1,637 | 1.16× | Fused | Win |
| Github Events Small (minified) | 1,488 | 1,395 | 1,272 | 1.07× | Fused | Win |
| Github Events Small (prettified) | 1,706 | 1,594 | 1,582 | 1.07× | Fused | Win |
| Google Maps Response Small (minified) | 1,670 | 1,253 | 871 | 1.33× | Fused | Win |
| Google Maps Response Small (prettified) | 2,539 | 2,163 | 1,733 | 1.17× | Fused | Win |
| Instruments Small (minified) | 2,259 | 1,641 | 1,067 | 1.38× | Fused | Win |
| Instruments Small (prettified) | 3,128 | 2,520 | 1,704 | 1.24× | Fused | Win |
| Marine IK Small (minified) | 674 | 563 | 238 | 1.20× | Fused | Win |
| Marine IK Small (prettified) | 2,087 | 1,944 | 895 | 1.07× | Fused | Win |
| Mesh Small (minified) | 864 | 737 | 442 | 1.17× | Fused | Win |
| Mesh Small (prettified) | 1,271 | 1,236 | 771 | 1.03× | Fused | Win |
| Semantic Scholar Small (minified) | 1,483 | 1,422 | 1,118 | 1.04× | Fused | Win |
| Semantic Scholar Small (prettified) | 1,722 | 1,605 | 1,366 | 1.07× | Fused | Win |
| Twitter Small (minified) | 1,877 | 1,603 | 1,420 | 1.17× | Fused | Win |
| Twitter Small (prettified) | 2,179 | 1,924 | 1,797 | 1.13× | Fused | Win |
| Update Center Small (minified) | 2,005 | 1,801 | 1,531 | 1.11× | Fused | Win |
| Update Center Small (prettified) | 2,110 | 1,871 | 1,750 | 1.13× | Fused | Win |

**Android / GCC 16.2 (Pixel 10, SVE2)**

| Test | Fused (MiB/s) | Two-stage (MiB/s) | simdjson (MiB/s) | Fused ÷ two-stage | Faster Jsonifier path | Best Jsonifier path vs simdjson |
|---|---|---|---|---|---|---|
| String (POD) | 2,273 | n/a | 952 | n/a | n/a | Win |
| Apache Builds (minified) | 1,828 | 1,687 | 1,203 | 1.08× | Fused | Win |
| Apache Builds (prettified) | 2,097 | 1,756 | 1,495 | 1.19× | Fused | Win |
| Canada (minified) | 959 | 887 | 675 | 1.08× | Fused | Win |
| Canada (prettified) | 1,870 | 1,713 | 1,350 | 1.09× | Fused | Win |
| CitmCatalog (minified) | 2,382 | 1,536 | 1,149 | 1.55× | Fused | Win |
| CitmCatalog (prettified) | 3,720 | 2,985 | 2,313 | 1.25× | Fused | Win |
| Discord (minified) | 2,475 | 1,779 | 1,225 | 1.39× | Fused | Win |
| Discord (prettified) | 2,903 | 2,354 | 1,739 | 1.23× | Fused | Win |
| Github Events (minified) | 2,011 | 1,681 | 1,427 | 1.20× | Fused | Win |
| Github Events (prettified) | 2,024 | 1,791 | 1,675 | 1.13× | Fused | Win |
| Google Maps Response (minified) | 2,000 | 1,511 | 712 | 1.32× | Fused | Win |
| Google Maps Response (prettified) | 3,281 | 2,600 | 1,420 | 1.26× | Fused | Win |
| Instruments (minified) | 2,683 | 1,862 | 1,217 | 1.44× | Fused | Win |
| Instruments (prettified) | 3,645 | 2,782 | 1,946 | 1.31× | Fused | Win |
| Marine IK (minified) | 815 | 622 | 520 | 1.31× | Fused | Win |
| Marine IK (prettified) | 2,171 | 2,096 | 1,657 | 1.04× | Fused | Win |
| Mesh (minified) | 1,446 | 1,063 | 835 | 1.36× | Fused | Win |
| Mesh (prettified) | 1,730 | 1,652 | 1,331 | 1.05× | Fused | Win |
| Semantic Scholar (minified) | 1,437 | 1,204 | 1,071 | 1.19× | Fused | Win |
| Semantic Scholar (prettified) | 1,609 | 1,315 | 1,241 | 1.22× | Fused | Win |
| Twitter (minified) | 2,270 | 1,834 | 1,394 | 1.24× | Fused | Win |
| Twitter (prettified) | 2,487 | 2,170 | 1,767 | 1.15× | Fused | Win |
| Update Center (minified) | 1,259 | 1,096 | 1,004 | 1.15× | Fused | Win |
| Update Center (prettified) | 1,500 | 1,296 | 1,262 | 1.16× | Fused | Win |
| Apache Builds Small (minified) | 2,025 | 1,882 | 1,176 | 1.08× | Fused | Win |
| Apache Builds Small (prettified) | 2,186 | 2,047 | 1,478 | 1.07× | Fused | Win |
| Canada Small (minified) | 992 | 913 | 652 | 1.09× | Fused | Win |
| Canada Small (prettified) | 2,065 | 1,869 | 1,389 | 1.10× | Fused | Win |
| CitmCatalog Small (minified) | 1,439 | 1,105 | 851 | 1.30× | Fused | Win |
| CitmCatalog Small (prettified) | 2,104 | 1,831 | 1,453 | 1.15× | Fused | Win |
| Discord Small (minified) | 2,289 | 1,764 | 1,136 | 1.30× | Fused | Win |
| Discord Small (prettified) | 2,507 | 2,166 | 1,495 | 1.16× | Fused | Win |
| Github Events Small (minified) | 2,058 | 1,791 | 1,411 | 1.15× | Fused | Win |
| Github Events Small (prettified) | 2,228 | 1,951 | 1,620 | 1.14× | Fused | Win |
| Google Maps Response Small (minified) | 1,960 | 1,502 | 718 | 1.31× | Fused | Win |
| Google Maps Response Small (prettified) | 3,222 | 2,564 | 1,452 | 1.26× | Fused | Win |
| Instruments Small (minified) | 2,783 | 1,848 | 1,245 | 1.51× | Fused | Win |
| Instruments Small (prettified) | 3,544 | 2,766 | 1,994 | 1.28× | Fused | Win |
| Marine IK Small (minified) | 953 | 762 | 484 | 1.25× | Fused | Win |
| Marine IK Small (prettified) | 2,596 | 2,531 | 1,662 | 1.03× | Fused | Win |
| Mesh Small (minified) | 1,232 | 952 | 718 | 1.29× | Fused | Win |
| Mesh Small (prettified) | 1,485 | 1,601 | 1,234 | 0.93× | Two-stage | Win |
| Semantic Scholar Small (minified) | 2,317 | 1,915 | 1,530 | 1.21× | Fused | Win |
| Semantic Scholar Small (prettified) | 2,552 | 2,045 | 1,821 | 1.25× | Fused | Win |
| Twitter Small (minified) | 2,404 | 1,792 | 1,441 | 1.34× | Fused | Win |
| Twitter Small (prettified) | 2,559 | 2,186 | 1,757 | 1.17× | Fused | Win |
| Update Center Small (minified) | 2,677 | 2,076 | 1,735 | 1.29× | Fused | Win |
| Update Center Small (prettified) | 2,797 | 2,195 | 1,963 | 1.27× | Fused | Win |

#### Freshly allocated objects: stage 1 + reflection

**Android / GCC 16.2 (Pixel 10, SVE2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,132 | 911 | 1.24× | Win |
| Apache Builds (prettified) | 1,234 | 1,152 | 1.07× | Win |
| Canada (minified) | 696 | 549 | 1.27× | Win |
| Canada (prettified) | 1,398 | 1,138 | 1.23× | Win |
| CitmCatalog (minified) | 1,292 | 1,082 | 1.19× | Win |
| CitmCatalog (prettified) | 2,568 | 2,184 | 1.18× | Win |
| Discord (minified) | 1,352 | 902 | 1.50× | Win |
| Discord (prettified) | 1,885 | 1,294 | 1.46× | Win |
| Github Events (minified) | 1,273 | 1,080 | 1.18× | Win |
| Github Events (prettified) | 1,395 | 1,308 | 1.07× | Win |
| Google Maps Response (minified) | 1,380 | 998 | 1.38× | Win |
| Google Maps Response (prettified) | 2,450 | 1,898 | 1.29× | Win |
| Instruments (minified) | 1,639 | 1,107 | 1.48× | Win |
| Instruments (prettified) | 2,485 | 1,781 | 1.40× | Win |
| Marine IK (minified) | 551 | 507 | 1.09× | Win |
| Marine IK (prettified) | 1,869 | 1,672 | 1.12× | Win |
| Mesh (minified) | 983 | 741 | 1.33× | Win |
| Mesh (prettified) | 1,526 | 1,173 | 1.30× | Win |
| Semantic Scholar (minified) | 789 | 682 | 1.16× | Win |
| Semantic Scholar (prettified) | 887 | 795 | 1.12× | Win |
| Twitter (minified) | 1,424 | 1,145 | 1.24× | Win |
| Twitter (prettified) | 1,732 | 1,472 | 1.18× | Win |
| Update Center (minified) | 804 | 695 | 1.16× | Win |
| Update Center (prettified) | 981 | 889 | 1.10× | Win |
| Apache Builds Small (minified) | 1,607 | 1,133 | 1.42× | Win |
| Apache Builds Small (prettified) | 1,858 | 1,457 | 1.28× | Win |
| Canada Small (minified) | 741 | 587 | 1.26× | Win |
| Canada Small (prettified) | 1,564 | 1,255 | 1.25× | Win |
| CitmCatalog Small (minified) | 953 | 737 | 1.29× | Win |
| CitmCatalog Small (prettified) | 1,598 | 1,284 | 1.24× | Win |
| Discord Small (minified) | 1,422 | 900 | 1.58× | Win |
| Discord Small (prettified) | 1,777 | 1,269 | 1.40× | Win |
| Github Events Small (minified) | 1,480 | 1,128 | 1.31× | Win |
| Github Events Small (prettified) | 1,689 | 1,400 | 1.21× | Win |
| Google Maps Response Small (minified) | 1,320 | 978 | 1.35× | Win |
| Google Maps Response Small (prettified) | 2,375 | 1,888 | 1.26× | Win |
| Instruments Small (minified) | 1,777 | 1,129 | 1.57× | Win |
| Instruments Small (prettified) | 2,705 | 1,759 | 1.54× | Win |
| Marine IK Small (minified) | 633 | 534 | 1.19× | Win |
| Marine IK Small (prettified) | 2,153 | 1,817 | 1.18× | Win |
| Mesh Small (minified) | 851 | 615 | 1.38× | Win |
| Mesh Small (prettified) | 1,425 | 1,065 | 1.34× | Win |
| Semantic Scholar Small (minified) | 1,732 | 1,117 | 1.55× | Win |
| Semantic Scholar Small (prettified) | 1,946 | 1,479 | 1.32× | Win |
| Twitter Small (minified) | 1,690 | 1,191 | 1.42× | Win |
| Twitter Small (prettified) | 1,981 | 1,523 | 1.30× | Win |
| Update Center Small (minified) | 1,715 | 1,424 | 1.20× | Win |
| Update Center Small (prettified) | 1,844 | 1,613 | 1.14× | Win |

#### Reused objects: stage 1 + reflection

**Android / GCC 16.2 (Pixel 10, SVE2)**

| Test | Two-stage Jsonifier (MiB/s) | simdjson reflection (MiB/s) | Two-stage ÷ reflection | Verdict |
|---|---|---|---|---|
| Apache Builds (minified) | 1,687 | 1,221 | 1.38× | Win |
| Apache Builds (prettified) | 1,756 | 1,524 | 1.15× | Win |
| Canada (minified) | 887 | 661 | 1.34× | Win |
| Canada (prettified) | 1,713 | 1,338 | 1.28× | Win |
| CitmCatalog (minified) | 1,536 | 1,254 | 1.23× | Win |
| CitmCatalog (prettified) | 2,985 | 2,491 | 1.20× | Win |
| Discord (minified) | 1,779 | 1,018 | 1.75× | Win |
| Discord (prettified) | 2,354 | 1,459 | 1.61× | Win |
| Github Events (minified) | 1,681 | 1,315 | 1.28× | Win |
| Github Events (prettified) | 1,791 | 1,551 | 1.16× | Win |
| Google Maps Response (minified) | 1,511 | 1,037 | 1.46× | Win |
| Google Maps Response (prettified) | 2,600 | 2,010 | 1.29× | Win |
| Instruments (minified) | 1,862 | 1,150 | 1.62× | Win |
| Instruments (prettified) | 2,782 | 1,847 | 1.51× | Win |
| Marine IK (minified) | 622 | 566 | 1.10× | Win |
| Marine IK (prettified) | 2,096 | 1,853 | 1.13× | Win |
| Mesh (minified) | 1,063 | 787 | 1.35× | Win |
| Mesh (prettified) | 1,652 | 1,248 | 1.32× | Win |
| Semantic Scholar (minified) | 1,204 | 838 | 1.44× | Win |
| Semantic Scholar (prettified) | 1,315 | 979 | 1.34× | Win |
| Twitter (minified) | 1,834 | 1,306 | 1.40× | Win |
| Twitter (prettified) | 2,170 | 1,663 | 1.30× | Win |
| Update Center (minified) | 1,096 | 920 | 1.19× | Win |
| Update Center (prettified) | 1,296 | 1,165 | 1.11× | Win |
| Apache Builds Small (minified) | 1,882 | 1,232 | 1.53× | Win |
| Apache Builds Small (prettified) | 2,047 | 1,521 | 1.35× | Win |
| Canada Small (minified) | 913 | 678 | 1.35× | Win |
| Canada Small (prettified) | 1,869 | 1,448 | 1.29× | Win |
| CitmCatalog Small (minified) | 1,105 | 819 | 1.35× | Win |
| CitmCatalog Small (prettified) | 1,831 | 1,403 | 1.31× | Win |
| Discord Small (minified) | 1,764 | 1,077 | 1.64× | Win |
| Discord Small (prettified) | 2,166 | 1,300 | 1.67× | Win |
| Github Events Small (minified) | 1,791 | 1,231 | 1.46× | Win |
| Github Events Small (prettified) | 1,951 | 1,495 | 1.31× | Win |
| Google Maps Response Small (minified) | 1,502 | 899 | 1.67× | Win |
| Google Maps Response Small (prettified) | 2,564 | 1,999 | 1.28× | Win |
| Instruments Small (minified) | 1,848 | 1,208 | 1.53× | Win |
| Instruments Small (prettified) | 2,766 | 1,943 | 1.42× | Win |
| Marine IK Small (minified) | 762 | 608 | 1.25× | Win |
| Marine IK Small (prettified) | 2,531 | 2,049 | 1.24× | Win |
| Mesh Small (minified) | 952 | 710 | 1.34× | Win |
| Mesh Small (prettified) | 1,601 | 1,218 | 1.32× | Win |
| Semantic Scholar Small (minified) | 1,915 | 1,185 | 1.62× | Win |
| Semantic Scholar Small (prettified) | 2,045 | 1,539 | 1.33× | Win |
| Twitter Small (minified) | 1,792 | 1,291 | 1.39× | Win |
| Twitter Small (prettified) | 2,186 | 1,785 | 1.22× | Win |
| Update Center Small (minified) | 2,076 | 1,571 | 1.32× | Win |
| Update Center Small (prettified) | 2,195 | 1,847 | 1.19× | Win |

#### Freshly allocated objects: partial reading

Each cell is fused ÷ two-stage, then the faster Jsonifier path ÷ simdjson.

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 0 | 0 | 48 | 47 of 48 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 0 | 0 | 48 | 48 of 48 |
| **Aggregate** | **0** | **0** | **96** | **95 of 96** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 47 / 0 / 1 | 9 / 0 / 39 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 48 / 0 / 0 | 7 / 0 / 41 |
| **Aggregate** | **95 / 0 / 1** | **16 / 0 / 80** |

| Sparse test | Pixel 10 / Clang | Pixel 10 / GCC |
|---|---|---|
| Apache Builds (minified) | 0.98× / 1.05× | 0.92× / 1.49× |
| Apache Builds (prettified) | 0.96× / 0.94× | 0.93× / 1.39× |
| Canada (minified) | 0.26× / 1.29× | 0.14× / 1.31× |
| Canada (prettified) | 0.24× / 1.28× | 0.18× / 1.41× |
| CitmCatalog (minified) | 0.57× / 1.27× | 0.46× / 1.12× |
| CitmCatalog (prettified) | 0.37× / 1.21× | 0.30× / 1.17× |
| Discord (minified) | 0.77× / 1.11× | 0.76× / 1.24× |
| Discord (prettified) | 0.74× / 1.01× | 0.77× / 1.12× |
| Github Events (minified) | 0.63× / 1.36× | 0.60× / 1.45× |
| Github Events (prettified) | 0.56× / 1.18× | 0.56× / 1.33× |
| Google Maps Response (minified) | 0.70× / 1.74× | 0.75× / 1.33× |
| Google Maps Response (prettified) | 0.58× / 1.40× | 0.66× / 1.27× |
| Instruments (minified) | 0.67× / 1.20× | 0.65× / 1.08× |
| Instruments (prettified) | 0.51× / 1.14× | 0.55× / 1.06× |
| Marine IK (minified) | 0.69× / 1.25× | 0.32× / 1.14× |
| Marine IK (prettified) | 0.32× / 1.20× | 0.31× / 1.24× |
| Mesh (minified) | 0.89× / 1.51× | 0.56× / 1.34× |
| Mesh (prettified) | 0.68× / 1.46× | 0.43× / 1.30× |
| Semantic Scholar (minified) | 0.93× / 1.28× | 0.91× / 1.16× |
| Semantic Scholar (prettified) | 0.90× / 1.20× | 0.93× / 1.10× |
| Twitter (minified) | 0.56× / 1.40× | 0.53× / 1.35× |
| Twitter (prettified) | 0.47× / 1.32× | 0.48× / 1.30× |
| Update Center (minified) | 0.67× / 1.12× | 0.69× / 1.15× |
| Update Center (prettified) | 0.63× / 1.05× | 0.67× / 1.12× |
| Apache Builds Small (minified) | 0.88× / 1.39× | 0.84× / 1.75× |
| Apache Builds Small (prettified) | 0.89× / 1.23× | 0.88× / 1.56× |
| Canada Small (minified) | 0.29× / 1.29× | 0.15× / 1.27× |
| Canada Small (prettified) | 0.26× / 1.25× | 0.18× / 1.39× |
| CitmCatalog Small (minified) | 0.55× / 1.44× | 0.49× / 1.20× |
| CitmCatalog Small (prettified) | 0.41× / 1.24× | 0.35× / 1.14× |
| Discord Small (minified) | 0.66× / 1.24× | 0.62× / 1.27× |
| Discord Small (prettified) | 0.59× / 1.18× | 0.60× / 1.20× |
| Github Events Small (minified) | 0.59× / 1.20× | 0.70× / 1.32× |
| Github Events Small (prettified) | 0.66× / 1.20× | 0.66× / 1.26× |
| Google Maps Response Small (minified) | 0.84× / 1.77× | 0.77× / 1.38× |
| Google Maps Response Small (prettified) | 0.58× / 1.45× | 0.68× / 1.29× |
| Instruments Small (minified) | 0.55× / 1.33× | 0.63× / 1.12× |
| Instruments Small (prettified) | 0.45× / 1.12× | 0.51× / 1.09× |
| Marine IK Small (minified) | 0.68× / 1.20× | 0.47× / 1.12× |
| Marine IK Small (prettified) | 0.31× / 1.21× | 0.40× / 1.24× |
| Mesh Small (minified) | 0.72× / 1.67× | 0.46× / 1.29× |
| Mesh Small (prettified) | 0.58× / 1.69× (n/c) | 0.36× / 1.22× |
| Semantic Scholar Small (minified) | 0.71× / 1.31× | 0.70× / 1.33× |
| Semantic Scholar Small (prettified) | 0.68× / 1.21× | 0.68× / 1.22× |
| Twitter Small (minified) | 0.54× / 1.14× | 0.59× / 1.15× |
| Twitter Small (prettified) | 0.53× / 1.09× | 0.60× / 1.12× |
| Update Center Small (minified) | 0.77× / 1.17× | 0.75× / 1.25× |
| Update Center Small (prettified) | 0.73× / 1.09× | 0.76× / 1.29× |

#### Reused objects: partial reading

| Platform / Compiler | Fused faster | Tie | Two-stage faster | Tests converged |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 0 | 0 | 48 | 48 of 48 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 0 | 0 | 48 | 48 of 48 |
| **Aggregate** | **0** | **0** | **96** | **96 of 96** |

| Platform / Compiler | Best Jsonifier path (W / T / L) | Fused path alone (W / T / L) |
|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 45 / 0 / 3 | 7 / 0 / 41 |
| Android / GCC 16.2 (Pixel 10, SVE2) | 48 / 0 / 0 | 6 / 0 / 42 |
| **Aggregate** | **93 / 0 / 3** | **13 / 0 / 83** |

| Sparse test | Pixel 10 / Clang | Pixel 10 / GCC |
|---|---|---|
| Apache Builds (minified) | 0.97× / 1.08× | 0.91× / 1.50× |
| Apache Builds (prettified) | 0.98× / 0.93× | 0.96× / 1.34× |
| Canada (minified) | 0.26× / 1.31× | 0.14× / 1.31× |
| Canada (prettified) | 0.24× / 1.28× | 0.18× / 1.40× |
| CitmCatalog (minified) | 0.57× / 1.27× | 0.46× / 1.12× |
| CitmCatalog (prettified) | 0.36× / 1.21× | 0.30× / 1.16× |
| Discord (minified) | 0.75× / 1.09× | 0.72× / 1.18× |
| Discord (prettified) | 0.72× / 0.99× | 0.71× / 1.11× |
| Github Events (minified) | 0.63× / 1.27× | 0.58× / 1.42× |
| Github Events (prettified) | 0.55× / 1.17× | 0.55× / 1.30× |
| Google Maps Response (minified) | 0.83× / 1.52× | 0.75× / 1.32× |
| Google Maps Response (prettified) | 0.64× / 1.39× | 0.66× / 1.27× |
| Instruments (minified) | 0.67× / 1.18× | 0.63× / 1.09× |
| Instruments (prettified) | 0.51× / 1.12× | 0.53× / 1.07× |
| Marine IK (minified) | 0.69× / 1.25× | 0.32× / 1.15× |
| Marine IK (prettified) | 0.32× / 1.20× | 0.31× / 1.24× |
| Mesh (minified) | 0.85× / 1.34× | 0.56× / 1.31× |
| Mesh (prettified) | 0.62× / 1.31× | 0.44× / 1.27× |
| Semantic Scholar (minified) | 0.83× / 1.36× | 0.90× / 1.14× |
| Semantic Scholar (prettified) | 0.80× / 1.28× | 0.89× / 1.07× |
| Twitter (minified) | 0.55× / 1.41× | 0.53× / 1.36× |
| Twitter (prettified) | 0.47× / 1.32× | 0.48× / 1.30× |
| Update Center (minified) | 0.63× / 1.15× | 0.64× / 1.15× |
| Update Center (prettified) | 0.59× / 1.07× | 0.63× / 1.13× |
| Apache Builds Small (minified) | 0.92× / 1.13× | 0.81× / 1.50× |
| Apache Builds Small (prettified) | 0.89× / 0.98× | 0.87× / 1.34× |
| Canada Small (minified) | 0.28× / 1.29× | 0.15× / 1.27× |
| Canada Small (prettified) | 0.24× / 1.26× | 0.18× / 1.39× |
| CitmCatalog Small (minified) | 0.67× / 1.26× | 0.48× / 1.13× |
| CitmCatalog Small (prettified) | 0.41× / 1.18× | 0.35× / 1.13× |
| Discord Small (minified) | 0.60× / 1.11× | 0.61× / 1.15× |
| Discord Small (prettified) | 0.52× / 1.01× | 0.59× / 1.09× |
| Github Events Small (minified) | 0.70× / 1.20× | 0.70× / 1.27× |
| Github Events Small (prettified) | 0.58× / 1.13× | 0.66× / 1.22× |
| Google Maps Response Small (minified) | 0.83× / 1.61× | 0.76× / 1.46× |
| Google Maps Response Small (prettified) | 0.66× / 1.41× | 0.62× / 1.28× |
| Instruments Small (minified) | 0.69× / 1.22× | 0.62× / 1.09× |
| Instruments Small (prettified) | 0.47× / 1.14× | 0.51× / 1.06× |
| Marine IK Small (minified) | 0.77× / 1.10× | 0.47× / 1.13× |
| Marine IK Small (prettified) | 0.33× / 1.18× | 0.40× / 1.25× |
| Mesh Small (minified) | 0.63× / 1.31× | 0.45× / 1.16× |
| Mesh Small (prettified) | 0.50× / 1.23× | 0.35× / 1.12× |
| Semantic Scholar Small (minified) | 0.70× / 1.30× | 0.69× / 1.29× |
| Semantic Scholar Small (prettified) | 0.64× / 1.19× | 0.67× / 1.20× |
| Twitter Small (minified) | 0.60× / 1.22× | 0.58× / 1.16× |
| Twitter Small (prettified) | 0.55× / 1.16× | 0.59× / 1.13× |
| Update Center Small (minified) | 0.73× / 1.20× | 0.74× / 1.26× |
| Update Center Small (prettified) | 0.70× / 1.11× | 0.75× / 1.17× |

#### Validation

| Platform / Compiler | Jsonifier (MiB/s) | Glaze (MiB/s) | Jsonifier ÷ Glaze | Verdict |
|---|---|---|---|---|
| Android / Clang 23.1 (Pixel 10, SVE2) | 2,380 | 1,821 | 1.31× | Win |
| Android / GCC 16.2 (Pixel 10, SVE2) | 2,223 | 2,085 | 1.07× | Win |

## 3. The single-pass path: `json_cursor` over raw text

The fused path is implemented as `json_cursor<parseOpts, read_buffer_ptr>`, which walks the raw bytes of the document exactly once.

**Compile-time key fusion.** We remember thinking: "Why would we check this as two separate operations?" Given that you know both the key and the punctuation around it at compile time, and only need to compare them at runtime, we decided that it would make sense to fuse the comparison into a single operation. This is for minified input, with `knownOrder` set:

```cpp
template<uint64_t index, typename literal_type> consteval auto makeMemberLiteralNew(const literal_type& keyLiteral) noexcept {
	if constexpr (index > 0) {
		return string_literal{ "," } + string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	} else {
		return string_literal{ "\"" } + keyLiteral + string_literal{ "\"" } + string_literal{ ":" };
	}
}
```

**Learned key order.** This one was born randomly one day, with the thought: "Whoa, what if we could skip hashing JSON keys, and just test them after assuming that they are in the declared order, only falling back to a hash map if it fails." With `knownOrder` set, that is what the parser does. When the declared member doesn't match, it tries the member that it last found in that position, and only then hashes the key (`hash_map<value_type>::findIndex`) and remembers the result for next time. That memory, `antiHashStatesNew`, is a static array of relaxed atomics for each type, shared between threads.

`knownOrder` is not the way to go if you are parsing partial or varying-order keys. Without it, every key goes straight to the hash map. This sweep has no full-parse test with its keys out of order, so we have not measured what a miss costs.

**Depth-predicted indentation.** We saw Glaze [6] doing something similar, and decided to see how far we could take it in our own code. The parser measures, when starting the document, what the whitespace character is, as well as the width of each indentation level. Then later on, as it parses through the various levels of the document, it uses these values to predict how much whitespace it is likely going to skip. It verifies that this is the case and skips it, or falls back to a simple scalar skip if not. Up to 14 bytes of indentation, plus the newline in front of it, are verified with a single 16-byte load.

## 4. Stage 1: structural indexing, Jsonifier style

When the workload *does* justify a structural index, Jsonifier's stage 1 (`simd_string_reader`) uses the same bitmask algebra as simdjson [1]. The companion paper *Batched Drain, Fused Scan* [3] covers it in full, so this section only covers what the rest of this paper needs.

simdjson goes block by block: it writes out the positions from the previous 64-byte block while it classifies the current one. Jsonifier classifies several blocks first, and then writes out all of their positions together. Jsonifier has done it this way since its first commit, in January 2023.

To pick the number of blocks per step, and the number of positions written per burst (the tape step), we ran cartesian sweeps over the values 1, 2, 4 and 8. On AVX-512 the winner was 8 blocks under Clang, 4 under GCC and 2 under MSVC. Every other target uses 4 blocks, with a tape step of 2, except for NEON under GCC, where it is 4. AVX-512 has no tape step, since it writes the positions with a vector compress instead. These values were tuned on our own benchmark suite, so other workloads may prefer different ones.

On x86, a block with no quotes in it skips the carry-less multiply that works out which bytes are inside of strings, except in AVX-512 builds made on Intel processors. NEON always computes it.

## 5. Stage 2: the tape-driven iterator

Jsonifier started out as more or less a perfect clone of simdjson. Then we learned about Glaze [6], and branched out into adding the compile-time perfect hash maps. Then we discovered that the two-stage pipeline ran faster only for prettified JSON, which by now is down to the number-heavy documents of §2.4.

Both paths share the same parsing code, and only the iterator changes: `json_cursor` walks the raw bytes in the fused path (`read_buffer_ptr`), and the tape entries in the two-stage path (`write_structural_index_ptr`).

When skipping an unwanted object or array with the two-stage method, it is already known where every object boundary is, so it is skipped using these structurals. With the fused method, it is skipped 64 bytes at a time, counting the start and end of every object and array outside of strings, until the end is hit. With both, once an object has every member that you asked for, the parser jumps to its closing brace.

Prettifying always uses the tape, while minifying goes through the document in a single pass, without one.

## 6. Distributed UTF-8 validation

simdjson validates the entire input as UTF-8 during stage 1, 64 bytes at a time, with a fast exit for blocks that are plain ASCII. One day we had the thought: "Wait, do you need to validate all of the bytes as UTF-8, or is that already handled implicitly by the surrounding JSON grammar?" We asked Gemini, who suggested that it would make sense to do it the way that we now do it.

The bytes only need to be validated as valid UTF-8 inside of the strings because, by definition, every other value that gets parsed gets validated as valid UTF-8, whether you are validating that it is a valid number, null, bool, or structural. The catch is that invalid UTF-8 bytes could get through if you skip a value, while simdjson's stage 1 checks those too. Run our `validateJson` function over the document, if you need to validate even skipped values.

The validator uses the same range-based algorithm as simdjson, except on AVX-512, where simdjson now uses a different one. There is no option to turn it off, because we are not interested in maintaining extra code paths that could possibly support security vulnerabilities. The companion paper *Batched Drain, Fused Scan* [3] covers the validator in full in its §6.

## 7. Where the two libraries stand

| | simdjson | Jsonifier |
|---|---|---|
| When stage 1 runs | On every document | When prettifying, or parsing with `partialRead` set |
| Full-document parse | Stage 1, then On Demand traversal | One fused pass over the raw bytes |
| UTF-8 validation | Every byte of the input, in stage 1 | The bytes of each string, when it is read |
| Instruction set | Core and DOM API picked at run time; On Demand mostly fixed at compile time | Picked at build time |

We pick the instruction set at build time because it allows for easier force-inlining of the various functions, given that it allows for easier "header-only" builds without translation unit boundaries. The cost is that a binary for mixed hardware has to be configured for the lowest instruction set that it must support.

Mind you, in our ClickHouse fork, using our [`clickhouse` branch](https://github.com/nihilai-collective/Jsonifier/tree/clickhouse), we managed to work out runtime CPU selection while retaining full force-inlining, if you are willing to accept building the library up to three times. Each instruction set gets its own namespace in that branch, so that the builds can live in one binary. Nothing in this paper was measured on that branch.

## 8. Conclusion

The two-stage design, by Langdale and Lemire [1], is a great algorithm that has a solid place in JSON parsing. You should use it if you find that it performs better than the fused method, where you have measured it to be appropriate, in the case where you care about performance.

If you only remember one thing from this paper, we would like for it to be this: you should never accept the current "status quo" for a given "ceiling" in performance engineering.

---

*Jsonifier is MIT-licensed and available at github.com/nihilai-collective/Jsonifier [4]. Benchmark methodology and full sweep data: github.com/nihilai-collective/Json-Performance [5].*

## References

1. G. Langdale, D. Lemire. "Parsing Gigabytes of JSON per Second." *The VLDB Journal*, 28(6), 2019.
2. simdjson. https://github.com/simdjson/simdjson (commit e14847559).
3. Nihilai Collective Corp. "Batched Drain, Fused Scan: The Architecture of Jsonifier's Stage 1." Nihilai Collective Corp, 2026.
4. Jsonifier repository. https://github.com/nihilai-collective/Jsonifier
5. Json-Performance benchmark suite and sweep data. https://github.com/nihilai-collective/Json-Performance
6. Glaze. https://github.com/stephenberry/glaze
