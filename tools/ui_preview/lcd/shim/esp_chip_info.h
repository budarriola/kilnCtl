#pragma once
#include <stdint.h>
typedef struct { int model; uint32_t features; uint16_t revision; uint8_t cores; } esp_chip_info_t;
#define CHIP_ESP32S3 9
static inline void esp_chip_info(esp_chip_info_t *i) { i->model = CHIP_ESP32S3; i->features = 0; i->revision = 2; i->cores = 2; }
