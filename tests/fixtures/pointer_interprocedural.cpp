int global_value = 10;

void modify_value(int* value) {
    if (value)
        *value = 20;
}

void modify_reference(int& value) {
    value = 30;
}

int* return_parameter(int* value) {
    return value;
}

int* return_global() {
    return &global_value;
}

int* invalid_local_return() {
    int local = 42;
    return &local;
}

int main() {
    int value = 5;
    int* pointer = &value;

    modify_value(pointer);
    modify_reference(value);

    int* returned = return_parameter(pointer);
    int* global_pointer = return_global();

    if (returned)
        *returned = 50;

    return *global_pointer;
}
