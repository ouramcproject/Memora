int directRecursive(int value) {
    if (value <= 0)
        return 0;
    return directRecursive(value - 1);
}

int mutualFirst(int value);

int mutualSecond(int value) {
    if (value <= 0)
        return 0;
    return mutualFirst(value - 1);
}

int mutualFirst(int value) {
    if (value <= 0)
        return 0;
    return mutualSecond(value - 1);
}

int main() {
    return directRecursive(3) +
           mutualFirst(4);
}
