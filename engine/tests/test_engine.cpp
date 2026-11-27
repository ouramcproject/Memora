#include <cassert>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "memora/engine.hpp"
#include "memora/memory_layout.hpp"

int main() {
    using namespace memora::memory;

    // Test 1: Engine identity
    assert(memora::get_engine_name() == "Memora");
    assert(memora::get_engine_version() == "0.1.0");

    // Test 2: Original structure layout
    const std::vector<FieldDeclaration> declarations = {
        {"a", FieldType::Char},
        {"b", FieldType::Int32},
        {"c", FieldType::Char}
    };

    const LayoutResult layout =
        calculate_layout(declarations);

    assert(layout.fields.size() == 3);

    assert(layout.fields[0].offset == 0);
    assert(layout.fields[1].offset == 4);
    assert(layout.fields[2].offset == 8);

    assert(layout.fields[1].padding_before == 3);

    assert(layout.total_size == 12);
    assert(layout.structure_alignment == 4);
    assert(layout.tail_padding == 3);

    // Test 3: Field-order optimization
    const LayoutComparison comparison =
        compare_field_order(declarations);

    assert(comparison.original.total_size == 12);
    assert(comparison.optimized.total_size == 8);

    assert(comparison.bytes_saved == 4);

    assert(comparison.percentage_saved > 33.3);
    assert(comparison.percentage_saved < 33.4);

    assert(
        comparison.optimized_declarations[0].name == "b"
    );

    // Test 4: Duplicate field names are rejected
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

    // Test 5: Empty structures are rejected
    bool empty_rejected = false;

    try {
        calculate_layout({});
    } catch (const std::invalid_argument&) {
        empty_rejected = true;
    }

    assert(empty_rejected);

    std::cout << "Engine identity test passed.\n";
    std::cout << "Memory layout test passed.\n";
    std::cout << "Field-order optimization test passed.\n";
    std::cout << "Validation tests passed.\n";
    std::cout << "All Memora engine tests passed.\n";

    return 0;
}

