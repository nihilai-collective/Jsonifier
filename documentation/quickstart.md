# Quick Start

## The Setup

First, you want to include our top-level `<jsonifier>` include, then you want to instantiate a single instance of `jsonifier_core<>`, and reuse this across parses/serializations, in order to avoid superfluous allocations.

```cpp
#include <jsonifier>

jsonifier::jsonifier_core<> parser;
```

## Define Your Types

Let's model a small event catalog with nested structs, optionals, containers, and one field whose JSON name doesn't match its C++ name:

```cpp
struct event {
    int64_t id{};
    std::string name{};
    std::optional<std::string> logo{};
    std::vector<int64_t> topicIds{};
};

struct catalog {
    std::unordered_map<std::string, event> events{};
    std::string schema_version{};
};
```

## Register the Types

For each struct you want to serialize or parse, specialize `jsonifier::core`, then run each of its members through our `createValue<>()` function, where you pass each of the members as pointer-to-struct-member non-type-template-parameters.

```cpp
template<> struct jsonifier::core<event> {
    using value_type = event;
    static constexpr auto parseValue = createValue<
        &value_type::id,
        &value_type::name,
        &value_type::logo,
        &value_type::topicIds>();
};

template<> struct jsonifier::core<catalog> {
    using value_type = catalog;
    static constexpr auto parseValue = createValue<
        &value_type::events,
        makeJsonEntity<&value_type::schema_version, "schema-version">()>();
};
```

Also, if you require a member to be named something that is not what the member is called, use our `makeJsonEntity<>()` function, where you first pass the pointer-to-struct-member non-type-template-parameter, and then a string-literal representing the desired name.

## Parse

```cpp
std::string json = R"({
    "events": {
        "42": {"id": 42, "name": "Concert", "logo": null, "topicIds": [1, 2, 3]}
    },
    "schema-version": "1.0"
})";

catalog data;
parser.parseJson(data, json);
```

`parseJson` will have converted your string of bytes into C++ data structures, containing the parsed JSON data.

This library has comprehensive error reporting, where the source location, error-type (parsing, validation, minification, prettification), as well as the string-bytes from the error index are reported via our `error` class. The first error is reported and the process is aborted at that point. See [Error Handling](errors.md).

## Serialize

```cpp
std::string output;
parser.serializeJson(data, output);
```

`prettify`, `indentSize` (3 by default) and `indentChar` (a space by default) are template parameters:

```cpp
parser.serializeJson<jsonifier::serialize_options{ .prettify = true }>(data, output);
```

## Full Example

Everything together:

```cpp
#include <jsonifier>
#include <iostream>

struct event {
    int64_t id{};
    std::string name{};
    std::optional<std::string> logo{};
    std::vector<int64_t> topicIds{};
};

struct catalog {
    std::unordered_map<std::string, event> events{};
    std::string schema_version{};
};

template<> struct jsonifier::core<event> {
    using value_type = event;
    static constexpr auto parseValue = createValue<
        &value_type::id,
        &value_type::name,
        &value_type::logo,
        &value_type::topicIds>();
};

template<> struct jsonifier::core<catalog> {
    using value_type = catalog;
    static constexpr auto parseValue = createValue<
        &value_type::events,
        makeJsonEntity<&value_type::schema_version, "schema-version">()>();
};

int32_t main() {
    jsonifier::jsonifier_core<> parser;

    std::string json = R"({"events":{"42":{"id":42,"name":"Concert","logo":null,"topicIds":[1,2,3]}},"schema-version":"1.0"})";
    catalog data;
    if (!parser.parseJson(data, json)) {
        std::cout << "Parse error: " << parser.getError() << std::endl;
        return 1;
    }

    std::string output;
    parser.serializeJson(data, output);
    std::cout << output << std::endl;

    return 0;
}
```

Compile with a C++23 compiler and Jsonifier linked (`Jsonifier::Jsonifier` if you're using CMake) and it runs.

## What's Next

- [Reflection](reflection.md)
- [Serializing & Parsing](usage_serializing_parsing.md)
- [Known Order Parsing](known_order.md): use `knownOrder` if you know that your JSON data will be ordered in its documents in the order in which you declared the core structs.
- [Partial Reading](partial_reading.md)
- [Error Handling](errors.md)
- [Optimizing For Minified JSON](optimizing_for_minified_json.md)
- [CPU Architecture Selection](cpu_architecture_selection.md)
