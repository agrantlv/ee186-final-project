#ifndef HCI_H
#define HCI_H

#include "main.h"

// HCI UART packet type indicators (first byte of every packet on the wire)
#define HCI_COMMAND 0x01
#define HCI_ACL 0x02
#define HCI_EVENT 0x04

#define HCI_MAX_PACKET_SIZE 2048

// HCI command opcodes (OGF << 10 | OCF)
#define HCI_RESET 0x0C03
#define HCI_READ_BD_ADDR 0x1009
#define HCI_WRITE_LOCAL_NAME 0x0C13
#define HCI_WRITE_CLASS_OF_DEVICE 0x0C24
#define HCI_WRITE_CURRENT_IAC_LAP 0x0C3A
#define HCI_WRITE_SCAN_ENABLE 0x0C1A
#define HCI_WRITE_INQUIRY_SCAN_TYPE 0x0C43
#define HCI_WRITE_PAGE_SCAN_TYPE 0x0C47

#define HCI_ACCEPT_CONNECTION_REQUEST 0x0409

// HCI event codes
#define HCI_EVT_CONNECTION_REQUEST 0x04
#define HCI_EVT_CONNECTION_COMPLETE 0x03
#define HCI_EVT_DISCONNECTION_COMPLETE 0x05
#define HCI_EVT_COMMAND_STATUS 0x0F

// Pairing commands
#define HCI_LINK_KEY_REQUEST_REPLY 0x040B
#define HCI_LINK_KEY_NEG_REPLY 0x040C
#define HCI_PIN_CODE_REQUEST_REPLY 0x040D
#define HCI_AUTHENTICATION_REQUESTED 0x0411
#define HCI_SET_CONNECTION_ENCRYPTION 0x0413

// Pairing events
#define HCI_EVT_AUTHENTICATION_COMPLETE 0x06
#define HCI_EVT_ENCRYPTION_CHANGE 0x08
#define HCI_EVT_PIN_CODE_REQUEST 0x16
#define HCI_EVT_LINK_KEY_REQUEST 0x17
#define HCI_EVT_LINK_KEY_NOTIFICATION 0x18

void hci_poll(void);
void hci_handle_packet(uint8_t *packet, uint16_t len);

HAL_StatusTypeDef hci_send_command(uint16_t opcode, const uint8_t *params, uint8_t param_len);
HAL_StatusTypeDef hci_send_acl(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t len);

#endif
