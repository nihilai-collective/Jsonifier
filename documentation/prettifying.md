# Prettifying

Prettifying reformats a JSON document with indentation and newlines, making it easy to read. It's the inverse of [minifying](minifying.md): same input, human-readable output.

## The Basics

```cpp
jsonifier::jsonifier_core<> parser;

std::string minified = R"({"name":"Concert","id":42})";

std::string pretty;
parser.prettifyJson(minified, pretty);
```

The result:

```json
{
   "name": "Concert",
   "id": 42
}
```

`prettifyJson(input, output)` returns `bool`. Both arguments must be string types; `output` is resized to fit.

Like [minifying](minifying.md), prettifying operates on JSON strings directly. No `jsonifier::core<T>` involved, no typed objects. Just JSON string in, JSON string out.

## Prettify Options

Indentation is controlled by `jsonifier::prettify_options`, passed as a template argument:

```cpp
parser.prettifyJson<jsonifier::prettify_options{
    .indentSize = 2,
    .indentChar = ' '
}>(input, output);
```

The full set:

| Option | Default | Purpose |
|--------|---------|---------|
| `indentSize` | `3` | Number of `indentChar` characters per indent level. |
| `indentChar` | `' '` | Character used for indentation. Set to `'\t'` for tab-based indenting. |
| `minified` | `false` | Promise that the input has no whitespace between tokens, which skips whitespace handling and runs faster. |

By default the input may contain any whitespace between tokens, so already-prettified documents can be re-indented. Only set `minified = true` when you know the input is minified: input that breaks the promise is rejected or keeps stray whitespace in its output.

The template argument is evaluated at compile time; different option sets produce different specialized code paths.

Example with tab indentation:

```cpp
parser.prettifyJson<jsonifier::prettify_options{
    .indentSize = 1,
    .indentChar = '\t'
}>(input, output);
```

## How It Works

Prettifying uses the same stage-1 structural scanner that powers [Partial Reading](partial_reading.md) and [Minifying](minifying.md). Stage-1 scans the input once and builds a tape of offsets to structural characters and values. Stage-2 then walks the tape, emitting each token with appropriate whitespace:

- **Structural characters** (`{`, `}`, `[`, `]`) get newlines and indentation around them
- **Commas** are followed by a newline and the current indent
- **Colons** are followed by a single indent character (usually a space): `"key": value`
- **Strings, numbers, booleans, and nulls** are emitted verbatim

Empty objects (`{}`) and empty arrays (`[]`) are kept on a single line rather than being split across three lines.

## Error Handling

Prettifying reports errors through `parser.getError()`:

```cpp
if (!parser.prettifyJson(input, output)) {
    std::cout << "Prettify error: " << parser.getError() << std::endl;
}
```

Prettifier-specific error statuses live in a `prettify_statuses` enum, covering cases like empty input, imbalanced braces, unexpected structural characters, and unclosed objects or arrays. See [Error Handling](errors.md) for the full breakdown.

## What Stays the Same

Prettifying preserves everything semantically meaningful:

- **All keys and values**: nothing is dropped
- **Key order**: fields stay in the order they appear in the input
- **String contents**: including all internal whitespace, escapes, and Unicode
- **Number precision**: the number token is copied verbatim

## Round-Tripping With Minifying

Prettifying and minifying are inverses. You can freely round-trip:

```cpp
std::string pretty;
parser.prettifyJson(minified_input, pretty);

std::string minified_again;
parser.minifyJson(pretty, minified_again);
```

`minified_again` will be byte-identical to `minified_input` (for valid JSON input).

## Full Example

```cpp
#include <jsonifier>
#include <iostream>

int32_t main() {
    jsonifier::jsonifier_core<> parser;

    std::string minified = R"({"events":{"42":{"id":42,"name":"Concert","topicIds":[1,2,3]}},"schema-version":"1.0"})";

    std::string pretty;
    if (!parser.prettifyJson<jsonifier::prettify_options{ .indentSize = 2 }>(minified, pretty)) {
        std::cout << "Prettify error: " << parser.getError() << std::endl;
        return 1;
    }

    std::cout << pretty << std::endl;
    return 0;
}
```

Output:

```json
{
  "events": {
    "42": {
      "id": 42,
      "name": "Concert",
      "topicIds": [
        1,
        2,
        3
      ]
    }
  },
  "schema-version": "1.0"
}
```

## Prettifying vs. `serializeJson` With `prettify = true`

Both produce pretty-printed output, but they operate on different inputs and use different option types.

- **`prettifyJson`**: takes a JSON string and produces a pretty-printed JSON string. Uses `jsonifier::prettify_options`. No typed object involved.
- **`serializeJson<serialize_options{ .prettify = true }>`**: takes a typed C++ object (via your registered `jsonifier::core<T>`) and produces pretty-printed JSON. Uses `jsonifier::serialize_options`.

If you have a typed object and want pretty output, use `serializeJson`; going through `prettifyJson` afterward would be an unnecessary round-trip.

Note that `prettify_options` and `serialize_options` are separate types with overlapping fields. Both have `indentSize` and `indentChar`, but only `serialize_options` has `prettify` (the toggle) and `indent` (starting depth). Standalone prettifying always prettifies from indent depth zero.

## What's Next

- **[Minifying](minifying.md)**: the inverse operation, stripping whitespace
- **[Serializing & Parsing](usage_serializing_parsing.md)**: for producing pretty JSON directly from typed C++ objects
- **[Error Handling](errors.md)**: full breakdown of error reporting including prettifier errors

---