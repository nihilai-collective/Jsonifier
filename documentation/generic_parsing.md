# Generic (Schema-Free) Parsing

`jsonifier::generic` is a lazy, schema-free parser for documents whose shape you don't know at compile time. Its API is shaped like simdjson's On Demand: stage 1 builds a tape of structural offsets, and your code walks that tape with a cursor, parsing only the values it asks for. Unlike On Demand, a value handle can be read more than once and object fields can be read in any order.

Use it when you want to pull a handful of values out of arbitrary JSON without describing a schema and without building a heap-allocated tree. For the design and benchmark results, see the [Generic Parsing paper](../Generic-Parsing.md).

## The Basics

```cpp
#include <jsonifier>
#include <iostream>

int main() {
    jsonifier::jsonifier_core<> parser;

    std::string json = R"({"name":"Concert","count":42,"tags":["music","live"]})";

    jsonifier::generic::generic_document<false> doc = parser.iterate(json);

    std::string_view name{};
    uint64_t count{};
    if (doc["name"].get(name) == jsonifier::generic::parse_statuses::success &&
        doc["count"].get(count) == jsonifier::generic::parse_statuses::success) {
        std::cout << name << " x" << count << std::endl;
    }

    for (jsonifier::generic::generic_value<false> tag : doc["tags"].getArray()) {
        std::string_view text{};
        if (tag.get(text) == jsonifier::generic::parse_statuses::success) {
            std::cout << text << std::endl;
        }
    }
}
```

Generic parsing lives on `jsonifier_core<initialBufferSize>` itself, so the same core that parses, serializes and validates also exposes `iterate` and `iterateMany`, and it runs on the same [configured backend](cpu_architecture_selection.md#one-tier-per-build) as every other call: stage 1 uses the single SIMD tier chosen at configure time.

## Minified Input

If you know the input has no whitespace between tokens, say so:

```cpp
jsonifier::generic::generic_document<true> doc = parser.iterate<jsonifier::parse_options{ .minified = true }>(json);
```

This skips the whitespace handling in stage 1 and in key matching. The option is part of the handle types, so spell them `generic_document<true>`, `generic_object<true>`, `generic_array<true>` and `generic_value<true>`, or use `auto`. `iterateMany` accepts it for comma-separated streams. Leave it off for newline-separated ones, because the newlines between documents are whitespace too.

`minified = true` is a promise, not a hint: don't set it for input that may contain whitespace between tokens. See [Optimizing for Minified JSON](optimizing_for_minified_json.md).

## Lifetimes

- The input buffer must outlive the `document` and every handle derived from it. Strings are returned zero-copy as views into it when they contain no escapes.
- A `document` points into its parser's tape and generic-parsing state. Calling `iterate`, `parseJson` or `validateJson` again on the same parser, or moving the parser, invalidates every handle from the previous document.
- A parser is not copyable. Use one per thread.

## Errors

Accessors don't throw and don't return `result<T>`. Each one returns a `[[nodiscard]] jsonifier::generic::parse_statuses` and writes through an out-parameter. Navigation (`operator[]`, `findField`, `at`, `atPointer`, ...) returns a handle that carries any error forward, so you can chain lookups and check once at the end:

```cpp
double lat{};
auto err = doc["venue"]["location"]["lat"].get(lat);
```

| `parse_statuses` | Meaning |
|--------------|---------|
| `success` | No error |
| `no_input` | No JSON in the input |
| `unfinished_input` | Data after a root string, number, boolean or `null`, or a trailing comma at the end of a comma-separated stream |
| `unexpected_end_of_input` | The input ended inside an object or array |
| `unexpected_token` | A missing or misplaced comma, colon, key or bracket |
| `missing_object_end` | A field lookup reached the end of the input before the object closed |
| `missing_array_end` / `missing_comma` | `getArray` into a `std::vector` of numbers found an unclosed array or a missing comma |
| `incorrect_type` | The value is not the requested type |
| `no_such_field` | Object has no such key |
| `index_out_of_bounds` | Array index past the end |
| `invalid_number_value` | Malformed or out-of-range number |
| `invalid_string_characters` | Malformed string or invalid UTF-8 |
| `invalid_bool_value` | Malformed `true` or `false` |
| `invalid_json_pointer` | Malformed JSON Pointer |
| `capacity` | A document in a stream is larger than `batchSize` |

A malformed `null` has no status of its own: `isNull()` returns `false`.

`document::atEnd()` reports whether the whole document was consumed without error. Data after a root object or array is only caught there: reading `[1] 2` succeeds, but `atEnd()` returns `false`.

## `value`

| Method | Description |
|--------|-------------|
| `type()` | `jsonifier::json_types` of the value |
| `get(out)` | Dispatches on `out`'s type: `double`, `int64_t`, `uint64_t`, `bool`, `std::string_view`, any string buffer, `object`, `array` or `value` |
| `getDouble` / `getInt64` / `getUint64` / `getBool` | Typed scalar reads |
| `getString(std::string_view&)` | Zero-copy when unescaped, otherwise unescaped into parser-owned storage |
| `getString(string_type&)` | Copies (and unescapes) into your own `std::string` / `jsonifier::string` |
| `isNull()` | Whether the value is `null` |
| `rawJson(string_view&)` | The value's exact source text |
| `getObject()` / `getArray()` | Container handles |
| `operator[](key)` / `findField(key)` / `findFieldUnordered(key)` | Object member lookup |
| `operator[](index)` | Array element |
| `atPointer(pointer)` | RFC 6901 JSON Pointer lookup, e.g. `"/tags/0"` |
| `error()` | The error carried by this handle |

Integer reads truncate toward zero, like a `static_cast` from `double`: `2.5` reads as `2`, `-0.5` as `0` and `1e5` as `100000`. A value that does not fit the integer type fails with `invalid_number_value`. Use `rawJson` if you need to know whether the source text was an integer.

## `object`

| Method | Description |
|--------|-------------|
| `begin()` / `end()` | Iterate `field`s in document order |
| `findField(key)` / `operator[](key)` | Look up a key, optimized for reading fields in document order |
| `findFieldUnordered(key)` | Look up a key when you read fields out of order |
| `countFields(uint64_t&)` | Number of members |
| `rawJson(string_view&)` / `atPointer(pointer)` / `error()` | As on `value` |

A `field` has `key()` (raw, escaped key text), `unescapedKey(std::string_view&)`, `unescapedKey(buffer&)` (copies the unescaped key straight into any resizable string or buffer), `keyEquals(key)` and `value()`.

In-order lookups cost a cursor step and a key compare. Out-of-order lookups rewind to the object, and an object that keeps being read out of order gets a SIMD-hashed field index built on demand, so their cost stays close to linear regardless of the order you ask for keys in.

## `array`

| Method | Description |
|--------|-------------|
| `begin()` / `end()` | Iterate elements as `value`s |
| `at(index)` / `operator[](index)` | Element by index |
| `countElements(uint64_t&)` | Number of elements |
| `rawJson(string_view&)` / `atPointer(pointer)` / `error()` | As on `value` |

## Streams: `iterateMany`

`iterateMany` reads a buffer holding many documents, such as NDJSON, the counterpart of simdjson's `iterate_many`:

```cpp
jsonifier::jsonifier_core<> parser;
std::string input = "{\"id\":1}\n{\"id\":2}\n{\"id\":3}\n";

auto stream = parser.iterateMany(input);
for (auto iter = stream.begin(); iter != stream.end(); ++iter) {
    jsonifier::generic::generic_document<false> doc = *iter;
    int64_t id{};
    if (doc["id"].get(id) == jsonifier::generic::parse_statuses::success) {
        std::cout << iter.currentIndex() << ": " << iter.source() << " -> " << id << std::endl;
    }
}
```

- By default documents are separated by whitespace (`parse_options{ .newLineDelimited = true }`). Pass `iterateMany<jsonifier::parse_options{}>(input)` to accept comma-separated documents instead.
- Documents are indexed in windows of `batchSize` bytes (default `parse_options::defaultBatchSize`, 1 MiB), so the batch size must be at least as large as the largest single document.
- `iter.currentIndex()` is the byte offset of the current document and `iter.source()` its source text.
- `stream.truncatedBytes()` reports trailing bytes that did not form a complete document, and `stream.error()` the stream-level error.
- Each document is invalidated when the iterator advances.

## `generic` vs. `raw_json_data` vs. Registered Types

| | `jsonifier_core::iterate` | [`raw_json_data`](parsing_arbitrary_data.md) | Registered struct |
|---|---|---|---|
| Schema needed | No | No | Yes |
| Allocates a tree | No | Yes | No |
| Values outlive the parser | No | Yes | Yes |
| Editable / serializable | No | Yes | Yes |
| Best for | Pulling a few values out of arbitrary JSON, fast | Holding or forwarding unknown JSON | Known shapes |

## What's Next

- **[CPU Architecture Selection](cpu_architecture_selection.md)**: how the SIMD tier for stage 1 is chosen at configure time
- **[Parsing Arbitrary Data](parsing_arbitrary_data.md)**: `raw_json_data`, the owning dynamic tree
- **[Generic Parsing paper](../Generic-Parsing.md)**: design and benchmarks against simdjson On Demand

---
