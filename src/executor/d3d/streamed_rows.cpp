#include "executor/d3d/streamed_rows.hpp"

#if defined(__x86_64__)
#include "core/trace/function_scope.hpp"

#include <immintrin.h>

namespace av {

StreamedRows::StreamedRows() : mapping_(nullptr)
{
    AV_SCOPE("StreamedRows::StreamedRows");
}

void StreamedRows::open(const uint8_t *mapping)
{
    AV_SCOPE("StreamedRows::open");
    // MOVNTDQA loads are weakly ordered, and ordinary loads from write-combined memory may run speculatively. The
    // Intel SDM asks for a fence before them, so that no byte of the mapping is read ahead of the Map that waited for
    // the GPU's copy. One fence per mapping covers every row read after it.
    _mm_lfence();
    mapping_ = mapping;
}

__attribute__((target("sse4.1"))) void StreamedRows::copy(uint8_t *to, uint64_t offset, uint64_t size) const
{
    AV_SCOPE("StreamedRows::copy");
    const uint8_t *const from = mapping_ + offset;
    uint64_t at = (16u - (reinterpret_cast<uintptr_t>(from) & 15u)) & 15u;
    if (at > size) at = size;
    __builtin_memcpy(to, from, at);
    for (; at + 16u <= size && (reinterpret_cast<uintptr_t>(from + at) & 63u) != 0u; at += 16u)
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at), _mm_stream_load_si128(from + at));
    for (; at + 64u <= size; at += 64u) {
        const __m128i first = _mm_stream_load_si128(from + at);
        const __m128i second = _mm_stream_load_si128(from + at + 16u);
        const __m128i third = _mm_stream_load_si128(from + at + 32u);
        const __m128i fourth = _mm_stream_load_si128(from + at + 48u);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at), first);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at + 16u), second);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at + 32u), third);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at + 48u), fourth);
    }
    for (; at + 16u <= size; at += 16u)
        _mm_storeu_si128(reinterpret_cast<__m128i *>(to + at), _mm_stream_load_si128(from + at));
    __builtin_memcpy(to + at, from + at, size - at);
}

}
#endif
