/* Mozilla root CA trust store: DER blob (kernel/roots.bin) + index.
   Generated from the system + curl.se Mozilla bundles (deduped). */
#pragma once
#include <stdint.h>
extern const uint8_t mozilla_roots_blob[];
extern const uint32_t mozilla_root_offsets[];
extern const uint32_t mozilla_root_lengths[];
#define MOZILLA_ROOT_COUNT 113
