#include <cstdlib>

void processMemory() {
    int* value = new int(42);
    int* buffer = new int[8];

    delete value;
    delete[] buffer;

    void* memory = std::malloc(128);
    std::free(memory);
}

void runAnalysis() {
    processMemory();
}

int main() {
    runAnalysis();
    return 0;
}
