#pragma once
#include <stdint.h>
#include "esp_err.h"
static inline esp_err_t esp_flash_get_size(void *chip, uint32_t *out) { (void)chip; *out = 16u * 1024u * 1024u; return ESP_OK; }
