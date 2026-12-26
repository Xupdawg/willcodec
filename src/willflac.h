#ifndef WILLFLAC_H
#define WILLFLAC_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* 0 success; 1 unsupported WAV; 2 input I/O; 3 output I/O;
 * 4 encoder failure; 5 invalid FLAC or decoder failure.
 * Destination must not exist. The input is never modified.
 * Supports nonempty 16-bit PCM WAV, mono/stereo, bounded RIFF prefix.
 */
enum willflac_result {
    WILLFLAC_OK=0, WILLFLAC_UNSUPPORTED_WAV=1, WILLFLAC_INPUT_IO=2,
    WILLFLAC_OUTPUT_IO=3, WILLFLAC_ENCODER_ERROR=4,
    WILLFLAC_DECODER_ERROR=5
};
__attribute__((visibility("default"))) int willflac_encode(const char *input, const char *output);
__attribute__((visibility("default"))) int willflac_decode(const char *input, const char *output);
__attribute__((visibility("default"))) int willflac_decode_bounded(const char *input, const char *output, uint64_t expectedbytes);
#ifdef __cplusplus
}
#endif
#endif
