/* The allocator that the SDK gives to mbedTLS, which counts here. */
#include <stdlib.h>

/* What each block costs in the SDK's heap on top of its size */
enum { OVERHEAD = 8 };

static size_t used, peak;

void *esp_mbedtls_mem_calloc(size_t count, size_t size)
{
    size_t *block = calloc(1, count * size + 8);
    if (block == NULL) {
        return NULL;
    }
    block[0] = ((count * size + 3) & ~(size_t)3) + OVERHEAD;
    used += block[0];
    peak = used > peak ? used : peak;
    return block + 2;
}

void esp_mbedtls_mem_free(void *data)
{
    if (data != NULL) {
        size_t *block = (size_t *)data - 2;
        used -= block[0];
        free(block);
    }
}

void test_heap_reset(void)
{
    peak = used;
}

size_t test_heap_peak(void)
{
    return peak;
}
