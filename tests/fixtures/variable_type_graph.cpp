struct Widget {
    int value;
};

int main() {
    Widget* widget = new Widget;
    delete widget;

    return 0;
}
