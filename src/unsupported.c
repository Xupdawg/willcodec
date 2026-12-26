#include <stdint.h>
#ifdef _WIN32
#define WILL_EXPORT __declspec(dllexport)
#else
#define WILL_EXPORT __attribute__((visibility("default")))
#endif
WILL_EXPORT int willflac_encode(const char *input, const char *output) {
    (void)input; (void)output; return 6;
}
WILL_EXPORT int willflac_decode(const char *input, const char *output) {
    (void)input; (void)output; return 6;
}

WILL_EXPORT int willflac_decode_bounded(const char *input, const char *output, uint64_t size) {
    (void)input; (void)output; (void)size; return 6;
}
