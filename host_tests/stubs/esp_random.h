#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Deterministic in host tests (fake_platform.c)
uint32_t esp_random(void);

#ifdef __cplusplus
}
#endif
