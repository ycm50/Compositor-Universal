#include "Inflate.h"
#include <string.h>

// Huffman tables are built as the usual two-level lookup: a fast table indexed by nine bits, and
// a slow path that walks the canonical codes.

typedef struct {
    int count[16];   // how many codes of each length
    int symbol[288]; // symbols ordered by code
} Huffman;

typedef struct {
    const uint8_t *in;
    size_t length;
    size_t at;
    uint32_t bitBuffer;
    int bitCount;
    uint8_t *out;
    size_t outLength;
    size_t outAt;
    int failed;
} State;

static int read_bits(State *state, int need) {
    while (state->bitCount < need) {
        if (state->at >= state->length) {
            state->failed = 1;
            return 0;
        }
        state->bitBuffer |= (uint32_t)(state->in[state->at++]) << state->bitCount;
        state->bitCount += 8;
    }
    const int value = (int)(state->bitBuffer & ((1u << need) - 1u));
    state->bitBuffer >>= need;
    state->bitCount -= need;
    return value;
}

static void put_byte(State *state, uint8_t byte) {
    if (state->outAt >= state->outLength) {
        state->failed = 2; // output too small
        return;
    }
    state->out[state->outAt++] = byte;
}

/// Canonical Huffman: count the code lengths, then assign codes in order.
static int build(Huffman *table, const uint8_t *lengths, int count) {
    int offsets[16];
    for (int i = 0; i < 16; ++i)
        table->count[i] = 0;
    for (int symbol = 0; symbol < count; ++symbol)
        table->count[lengths[symbol]]++;
    if (table->count[0] == count)
        return 0; // no codes at all: fine, but nothing decodes
    int left = 1;
    for (int length = 1; length < 16; ++length) {
        left <<= 1;
        left -= table->count[length];
        if (left < 0)
            return -1; // over-subscribed
    }
    offsets[1] = 0;
    for (int length = 1; length < 15; ++length)
        offsets[length + 1] = offsets[length] + table->count[length];
    for (int symbol = 0; symbol < count; ++symbol) {
        if (lengths[symbol] != 0)
            table->symbol[offsets[lengths[symbol]]++] = symbol;
    }
    return left;
}

static int decode(State *state, const Huffman *table) {
    int code = 0, first = 0, index = 0;
    for (int length = 1; length < 16; ++length) {
        code |= read_bits(state, 1);
        if (state->failed)
            return -1;
        const int count = table->count[length];
        if (code - first < count)
            return table->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const int lengthBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                   35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int lengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                    4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int distanceBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                     257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                     8193, 12289, 16385, 24577};
static const int distanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                      9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int codes(State *state, const Huffman *lengths, const Huffman *distances) {
    for (;;) {
        int symbol = decode(state, lengths);
        if (symbol < 0)
            return -1;
        if (symbol < 256) {
            put_byte(state, (uint8_t)(symbol));
            if (state->failed)
                return -1;
            continue;
        }
        if (symbol == 256)
            return 0; // end of block
        symbol -= 257;
        if (symbol >= 29)
            return -1;
        const int length = lengthBase[symbol] + read_bits(state, lengthExtra[symbol]);
        const int distanceSymbol = decode(state, distances);
        if (distanceSymbol < 0 || distanceSymbol >= 30)
            return -1;
        const int distance = distanceBase[distanceSymbol] + read_bits(state, distanceExtra[distanceSymbol]);
        if (state->failed || distance <= 0 || (size_t)(distance) > state->outAt)
            return -1;
        for (int copy = 0; copy < length; ++copy) {
            put_byte(state, state->out[state->outAt - (size_t)(distance)]);
            if (state->failed)
                return -1;
        }
    }
}

static int stored(State *state) {
    state->bitBuffer = 0;
    state->bitCount = 0;
    if (state->at + 4 > state->length)
        return -1;
    const unsigned length = (unsigned)(state->in[state->at]) | ((unsigned)(state->in[state->at + 1]) << 8);
    const unsigned complement = (unsigned)(state->in[state->at + 2]) | ((unsigned)(state->in[state->at + 3]) << 8);
    if ((length ^ 0xFFFFu) != complement)
        return -1;
    state->at += 4;
    if (state->at + length > state->length)
        return -1;
    for (unsigned index = 0; index < length; ++index)
        put_byte(state, state->in[state->at + index]);
    state->at += length;
    return state->failed ? -1 : 0;
}

static int fixed_blocks(State *state) {
    static Huffman literal, distance;
    static int ready = 0;
    if (!ready) {
        uint8_t lengths[288];
        for (int index = 0; index < 144; ++index) lengths[index] = 8;
        for (int index = 144; index < 256; ++index) lengths[index] = 9;
        for (int index = 256; index < 280; ++index) lengths[index] = 7;
        for (int index = 280; index < 288; ++index) lengths[index] = 8;
        if (build(&literal, lengths, 288) < 0)
            return -1;
        uint8_t distanceLengths[30];
        for (int index = 0; index < 30; ++index) distanceLengths[index] = 5;
        if (build(&distance, distanceLengths, 30) < 0)
            return -1;
        ready = 1;
    }
    return codes(state, &literal, &distance);
}

static int dynamic_blocks(State *state) {
    static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int literalCount = read_bits(state, 5) + 257;
    const int distanceCount = read_bits(state, 5) + 1;
    const int codeCount = read_bits(state, 4) + 4;
    if (state->failed || literalCount > 286 || distanceCount > 30)
        return -1;

    uint8_t codeLengths[19];
    memset(codeLengths, 0, sizeof codeLengths);
    for (int index = 0; index < codeCount; ++index)
        codeLengths[order[index]] = (uint8_t)(read_bits(state, 3));
    Huffman codeTable;
    if (build(&codeTable, codeLengths, 19) < 0)
        return -1;

    uint8_t lengths[288 + 30];
    memset(lengths, 0, sizeof lengths);
    int index = 0;
    while (index < literalCount + distanceCount) {
        const int symbol = decode(state, &codeTable);
        if (symbol < 0)
            return -1;
        if (symbol < 16) {
            lengths[index++] = (uint8_t)(symbol);
            continue;
        }
        int repeat = 0;
        uint8_t value = 0;
        if (symbol == 16) {
            if (index == 0)
                return -1;
            value = lengths[index - 1];
            repeat = 3 + read_bits(state, 2);
        } else if (symbol == 17) {
            repeat = 3 + read_bits(state, 3);
        } else {
            repeat = 11 + read_bits(state, 7);
        }
        if (state->failed || index + repeat > literalCount + distanceCount)
            return -1;
        while (repeat-- > 0)
            lengths[index++] = value;
    }

    Huffman literal, distance;
    if (build(&literal, lengths, literalCount) < 0)
        return -1;
    if (build(&distance, lengths + literalCount, distanceCount) < 0)
        return -1;
    return codes(state, &literal, &distance);
}

int inflate_bytes(const uint8_t *source, size_t sourceLength, uint8_t *output, size_t outputLength, int rawDeflate) {
    if (!source || !output)
        return 0;
    State state;
    memset(&state, 0, sizeof state);
    state.in = source;
    state.length = sourceLength;
    state.out = output;
    state.outLength = outputLength;

    if (!rawDeflate) {
        if (sourceLength < 6)
            return 0;
        const unsigned header = ((unsigned)(source[0]) << 8) | (unsigned)(source[1]);
        // CMF is the first byte: its low four bits are the compression method, 8 for deflate.
        if (((header >> 8) & 0x0Fu) != 0x08u)
            return 0; // not deflate
        if ((header % 31) != 0)
            return 0; // bad check bits
        if (header & 0x0020u)
            return 0; // preset dictionary: not written by Photoshop
        state.at = 2;
    }

    int last = 0;
    while (!last) {
        last = read_bits(&state, 1);
        const int type = read_bits(&state, 2);
        if (state.failed)
            return 0;
        int result = 0;
        if (type == 0)
            result = stored(&state);
        else if (type == 1)
            result = fixed_blocks(&state);
        else if (type == 2)
            result = dynamic_blocks(&state);
        else
            return 0;
        if (result != 0)
            return state.failed == 2 ? -1 : 0;
    }
    if (state.failed)
        return state.failed == 2 ? -1 : 0;
    return 1;
}

long inflate_size_hint(const uint8_t *source, size_t sourceLength) {
    // The last four bytes of a zlib stream are the Adler-32 of the output, which says nothing
    // about its size; PSD stores the size instead, so this returns -1 and the caller decides.
    (void)source;
    (void)sourceLength;
    return -1;
}
