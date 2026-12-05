int linearLoop(int n) {
    int total = 0;
    for (int i = 0; i < n; ++i)
        total += i;
    return total;
}

int nestedLoops(int n) {
    int total = 0;

    for (int i = 0; i < n; ++i) {
        int j = 0;
        while (j < n) {
            total += i + j;
            ++j;
        }
    }

    return total;
}

int rangeLoop() {
    int values[] = {1, 2, 3};
    int total = 0;

    for (int value : values)
        total += value;

    return total;
}

int branching(int n) {
    if (n > 10)
        n -= 10;

    switch (n) {
        case 1:
            return 1;
        case 2:
            return 2;
        default:
            return n > 0 ? n : 0;
    }
}

int main() {
    return linearLoop(5) + nestedLoops(3) +
           rangeLoop() + branching(2);
}
