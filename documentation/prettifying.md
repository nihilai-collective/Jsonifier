# Prettifying

What prettifying a JSON document does is it adds a collection of pre-defined whitespace (indentation and newlines) in between structurals/tokens. \
It is the inverse of minifying JSON data and it can be used to make the JSON more "human readable".

## How To Use it in Jsonifier

```cpp
jsonifier::jsonifier_core<> parser;

std::string minified = R"({"name":"Concert","id":42})";

std::string prettified;
parser.prettifyJson(minified, prettified);
```

## Return Value

This function returns a boolean - set to `true` if the process completed successfully, `false` otherwise.

## Error Handling

Prettifying can report errors through the same `parser.getError()` method as parsing:

```cpp
if (!parser.prettifyJson(input, output)) {
    std::cout << "Prettify error: " << parser.getError() << std::endl;
}
```

There are some possible `prettify_statuses` that can be reported using this mechanism, they are:
- `no_input`
- `incorrect_structural_index`
- `unclosed_object`
- `unclosed_array`
- `imbalanced_braces`

## What's Next

- **[Minifying](minifying.md)**: the inverse operation, stripping whitespace
- **[Serializing & Parsing](usage_serializing_parsing.md)**: for producing pretty JSON directly from typed C++ objects
- **[Error Handling](errors.md)**: full breakdown of error reporting including prettifier errors

---