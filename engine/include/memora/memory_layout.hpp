
#ifndef MEMORA_MEMORY_LAYOUT_HPP
#define MEMORA_MEMORY_LAYOUT_HPP

#include <cstddef>
#include <string>
#include <vector>

namespace memora::memory {

enum class FieldType {
    Char, Int32, UInt32, Float32, Int64, Float64
};

enum class TargetABI {
    Native, X86_64SysV, X86_32SysV, Wasm32
};

struct FieldDeclaration {
    std::string name;
    FieldType type;
};

struct TypeInfo {
    std::size_t size;
    std::size_t alignment;
};

struct FieldLayout {
    std::string name;
    FieldType type;

    std::size_t size;
    std::size_t alignment;
    std::size_t offset;
    std::size_t padding_before;
};

struct LayoutResult {
    std::vector<FieldLayout> fields;

    std::size_t total_size = 0;
    std::size_t structure_alignment = 1;
    std::size_t tail_padding = 0;
    std::string target_abi = "native";
};

struct LayoutComparison {
    LayoutResult original;
    LayoutResult optimized;

    std::vector<FieldDeclaration> optimized_declarations;

    std::size_t bytes_saved = 0;
    double percentage_saved = 0.0;
};

TargetABI parse_target_abi(const std::string& name);
std::string target_abi_name(TargetABI abi);
TypeInfo get_type_info(FieldType type);
TypeInfo get_type_info(FieldType type, TargetABI abi);

LayoutResult calculate_layout(
    const std::vector<FieldDeclaration>& declarations
);
LayoutResult calculate_layout(
    const std::vector<FieldDeclaration>& declarations,
    TargetABI abi
);

LayoutComparison compare_field_order(
    const std::vector<FieldDeclaration>& declarations
);
LayoutComparison compare_field_order(
    const std::vector<FieldDeclaration>& declarations,
    TargetABI abi
);

} // namespace memora::memory

#endif

