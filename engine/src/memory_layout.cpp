
#include "memora/memory_layout.hpp"

#include <algorithm>
#include <stdexcept>
#include <unordered_set>

namespace memora::memory {

TypeInfo get_type_info(FieldType type) {
    switch (type) {
        case FieldType::Char:
            return {1, 1};

        case FieldType::Int32:
        case FieldType::UInt32:
        case FieldType::Float32:
            return {4, 4};

        case FieldType::Int64:
        case FieldType::Float64:
            return {8, 8};
    }

    throw std::invalid_argument("Unsupported field type");
}

namespace {

std::size_t align_up(
    std::size_t offset,
    std::size_t alignment
) {
    const std::size_t remainder = offset % alignment;

    if (remainder == 0) {
        return offset;
    }

    return offset + alignment - remainder;
}

} // anonymous namespace

LayoutResult calculate_layout(
    const std::vector<FieldDeclaration>& declarations
) {
    if (declarations.empty()) {
        throw std::invalid_argument(
            "Structure must contain at least one field"
        );
    }

    LayoutResult result;

    std::unordered_set<std::string> field_names;
    std::size_t current_offset = 0;

    for (const FieldDeclaration& declaration : declarations) {
        if (declaration.name.empty()) {
            throw std::invalid_argument(
                "Field name cannot be empty"
            );
        }

        if (!field_names.insert(declaration.name).second) {
            throw std::invalid_argument(
                "Duplicate field name: " + declaration.name
            );
        }

        const TypeInfo info = get_type_info(declaration.type);

        const std::size_t aligned_offset =
            align_up(current_offset, info.alignment);

        const std::size_t padding =
            aligned_offset - current_offset;

        FieldLayout field{
            declaration.name,
            declaration.type,
            info.size,
            info.alignment,
            aligned_offset,
            padding
        };

        result.fields.push_back(field);

        current_offset = aligned_offset + info.size;

        result.structure_alignment = std::max(
            result.structure_alignment,
            info.alignment
        );
    }

    const std::size_t final_size = align_up(
        current_offset,
        result.structure_alignment
    );

    result.tail_padding = final_size - current_offset;
    result.total_size = final_size;

    return result;
}

LayoutComparison compare_field_order(
    const std::vector<FieldDeclaration>& declarations
) {
    LayoutComparison comparison;

    comparison.original = calculate_layout(declarations);

    comparison.optimized_declarations = declarations;

    std::stable_sort(
        comparison.optimized_declarations.begin(),
        comparison.optimized_declarations.end(),
        [](const FieldDeclaration& left,
           const FieldDeclaration& right) {

            const TypeInfo left_info = get_type_info(left.type);
            const TypeInfo right_info = get_type_info(right.type);

            if (left_info.alignment != right_info.alignment) {
                return left_info.alignment > right_info.alignment;
            }

            return left_info.size > right_info.size;
        }
    );

    comparison.optimized = calculate_layout(
        comparison.optimized_declarations
    );

    if (comparison.original.total_size >
        comparison.optimized.total_size) {

        comparison.bytes_saved =
            comparison.original.total_size -
            comparison.optimized.total_size;
    }

    if (comparison.original.total_size > 0) {
        comparison.percentage_saved =
            static_cast<double>(comparison.bytes_saved) /
            static_cast<double>(comparison.original.total_size) *
            100.0;
    }

    return comparison;
}

} // namespace memora::memory

