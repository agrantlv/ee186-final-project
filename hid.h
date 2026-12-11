#ifndef HID_H
#define HID_H

#include "main.h"

// Emulates the Wii Remote's HID protocol: answers output reports from the Wii
// and periodically sends input reports (buttons, accelerometer, IR).

void hid_handle_packet(uint16_t handle, uint16_t remote_cid, const uint8_t *data, uint16_t len);

void hid_poll(void);
void hid_reset(void);

#endif
