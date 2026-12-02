#ifndef TRANSMIT_H
#define TRANSMIT_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_attr.h"

void build_ir_burst(void);
void configure_rmt(void);
void receiver_gpio_isr(void *arg);
bool transmit_ir_burst(void);
/* Bit N set = stair N's receiver saw IR during the last burst. */
uint32_t ir_detected_mask(void);
uint32_t get_rmt_timeout_count(void);

#endif /* TRANSMIT_H */
