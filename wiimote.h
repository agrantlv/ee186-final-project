#ifndef WIIMOTE_H
#define WIIMOTE_H

#include "main.h"

// Configures the Bluetooth controller to look like a Wii Remote and handles
// HCI events for connection setup, pairing and encryption.

void wiimote_init(void);
void wiimote_handle_event(uint8_t *packet, uint16_t len);

#endif
