#include <cstdlib>

void potential_leak() {
    void* leaked = std::malloc(64);
    (void)leaked;
}

void allocator_mismatch() {
    int* value = new int(42);
    std::free(value);
}

void pointer_reassignment() {
    void* memory = std::malloc(64);
    memory = std::malloc(128);
    std::free(memory);
}

void safe_realloc() {
    void* memory = std::malloc(64);
    memory = std::realloc(memory, 128);
    std::free(memory);
}

void malloc_deleted_with_delete() {
    void* memory = std::malloc(64);
    delete static_cast<int*>(memory);
}

void new_array_deleted_with_delete() {
    int* values = new int[10];
    delete values;
}

void free_with_explicit_cast() {
    void* memory = std::malloc(64);
    std::free(static_cast<void*>(memory));
}

void double_free() {
    void* memory = std::malloc(64);
    std::free(memory);
    std::free(memory);
}

// Additional allocator mismatch cases.
void new_deleted_with_delete_array() {
    int* value = new int(10);
    delete[] value;
}

void calloc_deleted_with_delete() {
    void* memory = std::calloc(10, sizeof(int));
    delete static_cast<int*>(memory);
}

void new_array_freed_with_free() {
    int* values = new int[10];
    std::free(values);
}

// Double-release cases for C++ allocation forms.
void double_delete() {
    int* value = new int(10);
    delete value;
    delete value;
}

void double_delete_array() {
    int* values = new int[10];
    delete[] values;
    delete[] values;
}

// Valid allocation/release pairs must remain warning-free.
void safe_new_delete() {
    int* value = new int(10);
    delete value;
}

void safe_new_array_delete() {
    int* values = new int[10];
    delete[] values;
}

void safe_calloc_free() {
    void* memory = std::calloc(10, sizeof(int));
    std::free(memory);
}
