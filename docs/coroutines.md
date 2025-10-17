# Coroutine Support

NODES supports the use of Coroutines provided that a compiler with C++20 support is used.
To compile with Coroutine support, the `-fcoroutines` flag must be passed, as shown in the example below:

```
clang++ -std=c++20 -fcoroutines -o test-coroutines.bin test-coroutines.cpp
```

For more detailed examples on the usage of Coroutines, check our correctness tests in the `tests/correctness/coroutine` subdirectory.
