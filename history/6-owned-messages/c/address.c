#include <stddef.h>
#include <stdint.h>
// Where a buffer is in memory, to show whether it was copied.
uint64_t buffer_address(const uint8_t *p, size_t n) { (void)n; return (uint64_t)p; }
