#include <cstdlib>

int recursiveWorker(int n) {
    if (n <= 0)
        return 0;
    return recursiveWorker(n - 1);
}

int memoryWorker(int n) {
    int* values = new int[n > 0 ? n : 1];

    for (int i = 0; i < n; ++i)
        values[i] = i;

    int result = n > 0 ? values[n - 1] : 0;
    delete[] values;
    return result;
}

int nestedWorker(int n) {
    int result = 0;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j)
            result += i + j;
    }
    return result;
}

int main() {
    return recursiveWorker(3) +
           memoryWorker(4) +
           nestedWorker(2);
}
