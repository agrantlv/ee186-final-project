#include "wiimote.h"
#include "hci.h"
#include "hid.h"
#include <stdio.h>
#include <string.h>

// Connection state
static uint8_t wii_addr[6];
static uint16_t connection_handle = 0;
static uint8_t connected = 0;

static uint8_t authenticated = 0;
static uint8_t link_encrypted = 0;

// Link key from the last pairing, kept in RAM so the Wii can reconnect
// without pairing again (lost on reset)
static uint8_t link_key[16];
static uint8_t link_key_addr[6];
static uint8_t link_key_valid = 0;

// Handle incoming HCI traffic for a fixed amount of time
static void process_events(uint32_t duration_ms)
{
    uint32_t start = HAL_GetTick();

    while (HAL_GetTick() - start < duration_ms)
    {
        hci_poll();
    }
}

// Send an HCI command, then give the controller time to respond
static void send_command(uint16_t opcode, const uint8_t *params, uint8_t len)
{
    printf("Sending command: 0x%04X\r\n", opcode);

    HAL_StatusTypeDef status = hci_send_command(opcode, params, len);

    printf("TX status: %d\r\n", status);

    process_events(500);
}

void wiimote_init(void)
{
    // Reset Bluetooth controller
    send_command(HCI_RESET, NULL, 0);

    // Read Bluetooth address
    send_command(HCI_READ_BD_ADDR, NULL, 0);

    // Set Bluetooth device name (the command always takes a 248-byte,
    // zero-padded name field)
    uint8_t name[248] = "Nintendo RVL-CNT-01";

    send_command(HCI_WRITE_LOCAL_NAME, name, sizeof(name));

    // Set Class of Device to 0x002504 (peripheral / joystick), little-endian
    uint8_t device_class[] = {0x04, 0x25, 0x00};

    send_command(HCI_WRITE_CLASS_OF_DEVICE, device_class, sizeof(device_class));

    // Set Limited Inquiry Access Code: 1 IAC, LAP 0x9E8B00 (little-endian)
    uint8_t iac[] = {0x01, 0x00, 0x8B, 0x9E};

    send_command(HCI_WRITE_CURRENT_IAC_LAP, iac, sizeof(iac));

    // Enable interlaced inquiry scan
    uint8_t scan_type = 0x01;

    send_command(HCI_WRITE_INQUIRY_SCAN_TYPE, &scan_type, 1);

    // Enable interlaced page scan
    send_command(HCI_WRITE_PAGE_SCAN_TYPE, &scan_type, 1);

    // Enable inquiry and page scanning (discoverable and connectable)
    uint8_t scan_enable = 0x03;

    send_command(HCI_WRITE_SCAN_ENABLE, &scan_enable, 1);

    printf("Wii Remote configuration finished\r\n");
}

static void pin_code_reply(const uint8_t *addr)
{
    // 6 byte address + 1 byte PIN length + 16 byte PIN field
    uint8_t params[23] = {0};

    // Bluetooth address
    memcpy(params, addr, 6);

    // PIN length
    params[6] = 6;

    // PIN is the Wii's address in little-endian order
    memcpy(params + 7, addr, 6);

    HAL_StatusTypeDef status = hci_send_command(HCI_PIN_CODE_REQUEST_REPLY, params, sizeof(params));

    printf("PIN code reply sent\r\n");
    printf("TX status: %d\r\n", status);
}

// Reply with the stored link key if it belongs to this device, otherwise
// send a negative reply so the controller falls back to PIN pairing
static void handle_link_key_request(const uint8_t *addr)
{
    if (link_key_valid && memcmp(addr, link_key_addr, 6) == 0)
    {
        // 6 byte address + 16 byte link key
        uint8_t params[22];

        memcpy(params, addr, 6);
        memcpy(params + 6, link_key, 16);

        hci_send_command(HCI_LINK_KEY_REQUEST_REPLY, params, sizeof(params));

        printf("Stored link key sent\r\n");
    }
    else
    {
        hci_send_command(HCI_LINK_KEY_NEG_REPLY, addr, 6);

        printf("No stored link key; requesting pairing\r\n");
    }
}

static void enable_encryption(uint16_t handle)
{
    // Connection handle (little-endian), then 0x01 = encryption on
    uint8_t params[] = {handle & 0xFF, handle >> 8, 0x01};

    hci_send_command(HCI_SET_CONNECTION_ENCRYPTION, params, sizeof(params));

    printf("Requesting encryption\r\n");
}

// packet[0] is the HCI packet type, packet[1] the event code, packet[2] the
// parameter length, and event parameters start at packet[3]
void wiimote_handle_event(uint8_t *packet, uint16_t len)
{
    if (len < 3)
        return;

    switch (packet[1])
    {
        case HCI_EVT_CONNECTION_REQUEST:
        {
            // Params: address (6), class of device (3), link type (1)
            if (len < 13)
                break;

            printf("Connection request received!\r\n");

            // Store Wii Bluetooth address
            memcpy(wii_addr, &packet[3], 6);

            printf("Remote address: ");

            // Addresses are stored little-endian, so print in reverse
            for (int i = 5; i >= 0; i--)
            {
                printf("%02X", wii_addr[i]);

                if (i != 0)
                    printf(":");
            }

            printf("\r\n");

            // Accept ACL connections only
            if (packet[12] != 0x01)
                break;

            uint8_t params[7];

            memcpy(params, wii_addr, 6);

            // Remain Bluetooth peripheral
            params[6] = 0x01;

            printf("Accepting connection...\r\n");

            hci_send_command(HCI_ACCEPT_CONNECTION_REQUEST, params, sizeof(params));

            break;
        }

        case HCI_EVT_CONNECTION_COMPLETE:
        {
            if (len < 14)
                break;

            uint8_t status = packet[3];

            printf("Connection status: 0x%02X\r\n", status);

            if (status == 0x00)
            {
                // Handle is 12 bits, little-endian
                connection_handle = (packet[4] | (packet[5] << 8)) & 0x0FFF;

                connected = 1;

                printf("Bluetooth connected!\r\n");

                printf("Connection handle: 0x%04X\r\n", connection_handle);
            }

            break;
        }

        case HCI_EVT_DISCONNECTION_COMPLETE:
        {
            if (len < 7)
                break;

            connected = 0;
            connection_handle = 0;

            authenticated = 0;
            link_encrypted = 0;

            hid_reset();

            printf("Bluetooth disconnected\r\n");

            printf("Reason: 0x%02X\r\n", packet[6]);

            break;
        }

        case HCI_EVT_PIN_CODE_REQUEST:
        {
            if (len < 9)
                break;

            printf("PIN code requested\r\n");

            pin_code_reply(packet + 3);

            break;
        }

        case HCI_EVT_LINK_KEY_REQUEST:
        {
            if (len < 9)
                break;

            printf("Link key requested\r\n");

            handle_link_key_request(packet + 3);

            break;
        }

        case HCI_EVT_LINK_KEY_NOTIFICATION:
        {
            // Params: address (6), link key (16), key type (1)
            if (len < 26)
                break;

            memcpy(link_key_addr, packet + 3, 6);
            memcpy(link_key, packet + 9, 16);

            link_key_valid = 1;

            printf("Link key received and stored\r\n");

            break;
        }

        case HCI_EVT_AUTHENTICATION_COMPLETE:
        {
            if (len < 6)
                break;

            uint8_t status = packet[3];

            uint16_t handle = packet[4] | (packet[5] << 8);

            printf("Authentication status: 0x%02X\r\n", status);

            if (status == 0x00)
            {
                authenticated = 1;

                printf("Authentication successful!\r\n");

                enable_encryption(handle);
            }

            break;
        }

        case HCI_EVT_ENCRYPTION_CHANGE:
        {
            // Params: status (1), handle (2), encryption enabled (1)
            if (len < 7)
                break;

            printf("Encryption status: 0x%02X\r\n", packet[3]);

            if (packet[3] == 0x00)
            {
                link_encrypted = packet[6] != 0;

                printf("Encryption enabled: %d\r\n", link_encrypted);
            }

            break;
        }

        default:
            break;
    }
}
