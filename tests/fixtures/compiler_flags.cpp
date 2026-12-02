#ifdef MEMORA_CONFIGURED_FLAG

int configured_build() {
    return 1;
}

#else

int default_build() {
    return 0;
}

#endif
