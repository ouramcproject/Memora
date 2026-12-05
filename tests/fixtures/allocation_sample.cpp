#include <cstdlib>

int main() {
    int* value = new int(42);
    int* array = new int[10];

    delete value;
    delete[] array;

    void* memory = std::malloc(128);
    memory = std::realloc(memory, 256);
    std::free(memory);

    void* zeroed = std::calloc(10, sizeof(int));
    std::free(zeroed);

    return 0;
}
