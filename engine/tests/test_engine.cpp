
#include <cassert>
#include <iostream>
#include <stdexcept>

#include "memora/engine.hpp"
#include "memora/memory_layout.hpp"

int main() {
    // Existing engine smoke tests
    assert(memora::get_engine_name() == "Memora");
    assert(memora::get_engine_version() == "0.1.0");

    // Memory layout test
    using namespace memora::memory;

    const std::vector<FieldDeclaration> declarations = {
        {"a", FieldType::Char},
        {"b", FieldType::Int32},
        {"c", FieldType::Char}
    };

    const LayoutResult result = calculate_layout(declarations);

    assert(result.fields.size() == 3);

    assert(result.fields[0].offset == 0);
    assert(result.fields[1].offset == 4);
    assert(result.fields[2].offset == 8);

    assert(result.fields[1].padding_before == 3);

    assert(result.total_size == 12);
    assert(result.structure_alignment == 4);
    assert(result.tail_padding == 3);

    // Duplicate field names must be rejected
    bool duplicate_rejected = false;

    try {
        calculate_layout({
            {"x", FieldType::Int32},
            {"x", FieldType::Char}
        });
    } catch (const std::invalid_argument&) {
        duplicate_rejected = true;
    }

    assert(duplicate_rejected);

    std::cout << "All Memora engine tests passed.\n";
    std::cout << "Memory layout test passed.\n";

    return 0;
}

