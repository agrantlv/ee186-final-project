#ifndef BT_H
#define BT_H

#include "main.h"

// Raw UART link (USART2) to the Bluetooth controller. Incoming bytes are
// collected by an interrupt into a ring buffer and drained with bt_read_byte().

#define BT_RX_BUFFER_SIZE 4096

void bt_init(void);
int bt_available(void);
int bt_read_byte(void);

HAL_StatusTypeDef bt_send(const uint8_t *data, uint16_t len);

#endif
