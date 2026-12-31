# Minifying

Minifying strips all non-essential whitespace from a JSON document, producing the smallest valid representation. It's useful for reducing payload size before transmission or storage.

## The Basics

```cpp
jsonifier::jsonifier_core<> parser;

std::string pretty = R"({
    "name": "Concert",
    "id": 42
})";

std::string minified;
parser.minifyJson(pretty, minified);
```

The result: `{"name":"Concert","id":42}`. Same JSON, no wasted bytes.

`minifyJson(input, output)` returns `bool`. Both arguments must be string types (`std::string`, `jsonifier::string`, and so on); `output` is resized to fit.

Unlike `parseJson` and `serializeJson`, minifying doesn't involve your registered types at all. It's a pure JSON string-to-JSON string transformation. You can minify any valid JSON document without touching `jsonifier::core<T>`.

## How It Works

Minifying makes one pass over the input, a SIMD block at a time. For each block it works out which bytes are inside strings, marks the whitespace outside them, and compresses the remaining bytes straight into the output buffer. Everything that isn't whitespace is copied byte for byte.

## Error Handling

Minifying reports errors through the same `parser.getError()` mechanism as parsing:

```cpp
if (!parser.minifyJson(input, output)) {
    std::cout << "Minify error: " << parser.getError() << std::endl;
}
```

Minifier-specific error statuses live in a `minify_statuses` enum. `minifyJson` reports empty input and unterminated strings. It does not check the rest of the grammar, so an unclosed object or array passes through; call `validateJson` first if you need that. See [Error Handling](errors.md) for the full breakdown.

## What Stays the Same

Minifying preserves everything semantically meaningful:

- **All keys and values**: nothing is dropped
- **Key order**: fields stay in the order they appear in the input
- **String contents**: including all internal whitespace, escapes, and Unicode
- **Number precision**: the number token is copied verbatim, so `1.0`, `1`, and `1e0` stay distinct

## What Gets Stripped

- **Whitespace between structural characters**: spaces, tabs, newlines, carriage returns
- **Indentation**: regardless of style or depth
- **Trailing whitespace**: inside numbers and after values

## Round-Tripping With Prettifying

Minifying is the inverse of prettifying. You can freely round-trip:

```cpp
std::string pretty_output;
parser.prettifyJson(minified_input, pretty_output);

std::string minified_output;
parser.minifyJson(pretty_output, minified_output);
```

The final `minified_output` will be byte-identical to `minified_input` (assuming valid JSON in).

## Full Example

```cpp
#include <jsonifier>
#include <iostream>

int32_t main() {
    jsonifier::jsonifier_core<> parser;

    std::string pretty = R"({
        "events": {
            "42": {
                "id": 42,
                "name": "Concert",
                "topicIds": [1, 2, 3]
            }
        },
        "schema-version": "1.0"
    })";

    std::string minified;
    if (!parser.minifyJson(pretty, minified)) {
        std::cout << "Minify error: " << parser.getError() << std::endl;
        return 1;
    }

    std::cout << minified << std::endl;
    return 0;
}
```

## When to Use Minifying vs. `serializeJson` With Defaults

Both produce minified output, but they operate on different inputs:

- **`minifyJson`**: takes a JSON string and produces a minified JSON string. No typed object involved. Use when you're passing JSON through your system without needing to interpret it.
- **`serializeJson`**: takes a typed C++ object (via your registered `jsonifier::core<T>`) and produces JSON. Use when you're producing JSON from your own data.

If you have a typed object and want minified output, use `serializeJson`; going through `minifyJson` afterward would just be a round-trip through the parser for no reason.

## What's Next

- **[Prettifying](prettifying.md)**: the inverse operation, adding indentation and newlines for human readability
- **[Serializing & Parsing](usage_serializing_parsing.md)**: for producing JSON directly from typed C++ objects
- **[Error Handling](errors.md)**: full breakdown of error reporting including minifier errors
