#ifndef L2CAP_H
#define L2CAP_H

#include "main.h"

// Fixed channel used for L2CAP signaling commands (connect, configure, ...)
#define L2CAP_CID_SIGNALING 0x0001

// Protocol/Service Multiplexers the Wii connects to
#define L2CAP_PSM_SDP 0x0001
#define L2CAP_PSM_HID_CTRL 0x0011
#define L2CAP_PSM_HID_INTR 0x0013

// Local channel IDs we assign to each of those services
#define L2CAP_CID_SDP 0x0040
#define L2CAP_CID_HID_CTRL 0x0041
#define L2CAP_CID_HID_INTR 0x0042

// Signaling command codes
#define L2CAP_CONN_REQ 0x02
#define L2CAP_CONN_RSP 0x03
#define L2CAP_CONFIG_REQ 0x04
#define L2CAP_CONFIG_RSP 0x05
#define L2CAP_DISCONN_REQ 0x06
#define L2CAP_DISCONN_RSP 0x07

void l2cap_handle_packet(uint8_t *packet, uint16_t len);

#endif
