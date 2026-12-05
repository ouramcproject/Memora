int calculate(int value) {
    return value * 2;
}

int transform(int value) {
    return calculate(value) + 1;
}

int main() {
    int result = transform(20);
    return calculate(result);
}
