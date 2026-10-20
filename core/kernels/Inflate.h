#ifndef Inflate_h
#define Inflate_h
#include <stddef.h>
#include <stdint.h>

// A minimal zlib/deflate decoder, for the ZIP-compressed channels inside a PSD.
//
// It handles stored, fixed-Huffman and dynamic-Huffman blocks — everything Photoshop writes —
// and refuses preset dictionaries rather than guessing. No external library, so the algorithm
// layer keeps depending on Qt Gui and the standard library only.
//
// `source` starts with a zlib header ("0x78 0x9C" and friends) unless `rawDeflate` is set.
// Returns 1 on success, 0 when the stream is malformed, -1 when `output` is too small.

#ifdef __cplusplus
extern "C" {
#endif

int inflate_bytes(const uint8_t *source, size_t sourceLength, uint8_t *output, size_t outputLength,
                  int rawDeflate);

/// The decompressed size a zlib header and stream promise, or -1 when the trailer is missing.
long inflate_size_hint(const uint8_t *source, size_t sourceLength);

#ifdef __cplusplus
}
#endif

#endif
