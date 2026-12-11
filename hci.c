#include "hci.h"
#include "bt.h"
#include "wiimote.h"
#include "l2cap.h"
#include <stdio.h>
#include <string.h>

// Buffer that incoming bytes are assembled into until a full packet is received
static uint8_t packet[HCI_MAX_PACKET_SIZE];

static uint16_t packet_pos = 0;
static uint16_t expected_len = 0;

// Drain the UART buffer and reassemble the byte stream into HCI packets.
//
// Event packet: [0x04] [event code] [param length] [params...]
// ACL packet:   [0x02] [handle+flags (2)] [data length (2)] [data...]
void hci_poll(void)
{
    int byte;

    while ((byte = bt_read_byte()) >= 0)
    {
        // Identify the packet type; skip bytes until a valid start is seen
        if (packet_pos == 0)
        {
            if (byte != HCI_EVENT && byte != HCI_ACL)
                continue;

            expected_len = 0;
        }

        packet[packet_pos++] = (uint8_t)byte;

        // Event packet header received
        if (packet[0] == HCI_EVENT && packet_pos == 3)
        {
            expected_len = 3 + packet[2];
        }

        // ACL packet header received
        if (packet[0] == HCI_ACL && packet_pos == 5)
        {
            uint32_t payload_len = packet[3] | (packet[4] << 8);

            // Drop packets that would not fit in the buffer
            if (payload_len > HCI_MAX_PACKET_SIZE - 5)
            {
                packet_pos = 0;
                expected_len = 0;
                continue;
            }

            expected_len = 5 + payload_len;
        }

        // Complete packet received
        if (expected_len > 0 && packet_pos == expected_len)
        {
            hci_handle_packet(packet, packet_pos);

            packet_pos = 0;
            expected_len = 0;
        }

        // Prevent buffer overflow
        if (packet_pos >= HCI_MAX_PACKET_SIZE)
        {
            packet_pos = 0;
            expected_len = 0;
        }
    }
}

void hci_handle_packet(uint8_t *packet, uint16_t len)
{
    // Ignore Number Of Completed Packets events (0x13); they arrive after
    // every ACL packet we send and would flood the debug output
    if (len >= 3 && packet[0] == HCI_EVENT && packet[1] == 0x13)
    {
        return;
    }

    if (packet[0] == HCI_EVENT)
    {
        printf("HCI Event: 0x%02X\r\n", packet[1]);
    }
    else if (packet[0] == HCI_ACL)
    {
        printf("HCI ACL Packet\r\n");
    }
    // temporary, needed to
    if (packet[0] == HCI_EVENT && packet[1] == 0x13)
    {
        return;
    }

    printf("Length: %u\r\n", len);

    for (int i = 0; i < len; i++)
    {
        printf("%02X ", packet[i]);
    }

    printf("\r\n");

    // Command Complete event: [0x04] [0x0E] [len] [num packets] [opcode (2)] [return params...]
    if (packet[0] == HCI_EVENT && packet[1] == 0x0E && len >= 6)
    {
        uint16_t opcode = packet[4] | (packet[5] << 8);

        printf("Command Complete: 0x%04X\r\n", opcode);

        if (len >= 7)
        {
            printf("Return byte: 0x%02X\r\n", packet[6]);
        }
    }

    // Command Status event: [0x04] [0x0F] [len] [status] [num packets] [opcode (2)]
    if (packet[0] == HCI_EVENT && packet[1] == HCI_EVT_COMMAND_STATUS && len >= 7)
    {
        uint16_t opcode = packet[5] | (packet[6] << 8);

        printf("Command Status: 0x%04X\r\n", opcode);
        printf("Status: 0x%02X\r\n", packet[3]);
    }

    if (packet[0] == HCI_EVENT)
    {
        wiimote_handle_event(packet, len);
    }

    if (packet[0] == HCI_ACL)
    {
        l2cap_handle_packet(packet, len);
    }
}

HAL_StatusTypeDef hci_send_command(uint16_t opcode, const uint8_t *params, uint8_t param_len)
{
    // 1 byte packet type + 2 byte opcode + 1 byte length + up to 255 bytes of params
    uint8_t cmd[259];

    cmd[0] = HCI_COMMAND;
    cmd[1] = opcode & 0xFF;
    cmd[2] = (opcode >> 8) & 0xFF;
    cmd[3] = param_len;

    if (param_len > 0)
    {
        memcpy(&cmd[4], params, param_len);
    }

    return bt_send(cmd, 4 + param_len);
}

// Wrap an L2CAP payload in L2CAP and HCI ACL headers and send it
HAL_StatusTypeDef hci_send_acl(uint16_t handle, uint16_t cid, const uint8_t *data, uint16_t len)
{
    uint8_t packet[1024];

    // 9 header bytes: 1 type + 4 HCI ACL header + 4 L2CAP header
    if (len > sizeof(packet) - 9)
        return HAL_ERROR;

    // Upper bits of the handle field are flags; 0x2000 = first
    // automatically-flushable fragment
    uint16_t handle_flags = (handle & 0x0FFF) | 0x2000;

    uint16_t acl_len = len + 4;

    // HCI ACL header
    packet[0] = HCI_ACL;

    packet[1] = handle_flags & 0xFF;
    packet[2] = handle_flags >> 8;

    packet[3] = acl_len & 0xFF;
    packet[4] = acl_len >> 8;

    // L2CAP header
    packet[5] = len & 0xFF;
    packet[6] = len >> 8;

    packet[7] = cid & 0xFF;
    packet[8] = cid >> 8;

    // L2CAP payload
    if (len > 0)
        memcpy(&packet[9], data, len);

    return bt_send(packet, len + 9);
}
