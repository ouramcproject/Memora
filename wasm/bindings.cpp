
#include <emscripten/bind.h>

#include "memora/memory_layout.hpp"
#include "memora/engine.hpp"

#include <stdexcept>
#include <string>
#include <vector>

using namespace emscripten;
using namespace memora::memory;

namespace {

FieldType parse_field_type(const std::string& type) {
    if (type == "char")    return FieldType::Char;
    if (type == "int32")  return FieldType::Int32;
    if (type == "uint32") return FieldType::UInt32;
    if (type == "float32") return FieldType::Float32;
    if (type == "int64")  return FieldType::Int64;
    if (type == "float64") return FieldType::Float64;

    throw std::invalid_argument("Unsupported field type: " + type);
}

std::string field_type_name(FieldType type) {
    switch (type) {
        case FieldType::Char:   return "char";
        case FieldType::Int32:  return "int32";
        case FieldType::UInt32: return "uint32";
        case FieldType::Float32: return "float32";
        case FieldType::Int64:  return "int64";
        case FieldType::Float64: return "float64";
    }

    return "unknown";
}

std::vector<FieldDeclaration> read_fields(val input) {
    std::vector<FieldDeclaration> declarations;

    const unsigned int length = input["length"].as<unsigned int>();

    for (unsigned int i = 0; i < length; ++i) {
        val item = input[i];

        FieldDeclaration field;
        field.name = item["name"].as<std::string>();
        field.type = parse_field_type(
            item["type"].as<std::string>()
        );

        declarations.push_back(field);
    }

    return declarations;
}

val layout_to_js(const LayoutResult& result) {
    val output = val::object();
    val fields = val::array();

    for (unsigned int i = 0; i < result.fields.size(); ++i) {
        const FieldLayout& field = result.fields[i];

        val item = val::object();
        item.set("name", field.name);
        item.set("type", field_type_name(field.type));
        item.set("size", field.size);
        item.set("alignment", field.alignment);
        item.set("offset", field.offset);
        item.set("padding_before", field.padding_before);

        fields.call<void>("push", item);
    }

    output.set("fields", fields);
    output.set("total_size", result.total_size);
    output.set("structure_alignment", result.structure_alignment);
    output.set("tail_padding", result.tail_padding);

    return output;
}

val analyze_layout_js(val input) {
    const auto declarations = read_fields(input);
    const LayoutResult result = calculate_layout(declarations);

    return layout_to_js(result);
}

val compare_layout_js(val input) {
    const auto declarations = read_fields(input);
    const LayoutComparison comparison =
        compare_field_order(declarations);

    val output = val::object();

    output.set("original", layout_to_js(comparison.original));
    output.set("optimized", layout_to_js(comparison.optimized));
    output.set("bytes_saved", comparison.bytes_saved);
    output.set("percentage_saved", comparison.percentage_saved);

    return output;
}

} // namespace

EMSCRIPTEN_BINDINGS(memora_module) {
    function("getEngineName", &memora::get_engine_name);
    function("getEngineVersion", &memora::get_engine_version);

    function("analyzeLayout", &analyze_layout_js);
    function("compareLayout", &compare_layout_js);
}
