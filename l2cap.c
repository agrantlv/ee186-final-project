#include "l2cap.h"
#include "hci.h"
#include "sdp.h"
#include "hid.h"
#include <stdio.h>

// Channel IDs the Wii assigned on its side of each connection (0 = not open).
// Data we send on a channel must be addressed to the remote CID.
static uint16_t sdp_remote_cid = 0;
static uint16_t hid_ctrl_remote_cid = 0;
static uint16_t hid_intr_remote_cid = 0;

// Identifier for signaling requests we originate
static uint8_t next_identifier = 1;

static uint16_t read_le16(const uint8_t *data)
{
    return data[0] | (data[1] << 8);
}

static void l2cap_connection_response(uint16_t handle, uint8_t identifier, uint16_t local_cid, uint16_t remote_cid)
{
    uint8_t response[] = {
        L2CAP_CONN_RSP,
        identifier,

        0x08, 0x00,  // Data length

        // Destination CID (ours)
        local_cid & 0xFF,
        local_cid >> 8,

        // Source CID (the Wii's)
        remote_cid & 0xFF,
        remote_cid >> 8,

        0x00, 0x00,  // Result: success
        0x00, 0x00   // Status: no further information
    };

    hci_send_acl(handle, L2CAP_CID_SIGNALING, response, sizeof(response));

    printf("L2CAP connection accepted\r\n");
}

// Send our own configuration request with no options (use the defaults)
static void l2cap_config_request(uint16_t handle, uint16_t remote_cid)
{
    uint8_t request[] = {
        L2CAP_CONFIG_REQ,
        next_identifier++,

        0x04, 0x00,  // Data length

        remote_cid & 0xFF,
        remote_cid >> 8,

        0x00, 0x00  // Flags
    };

    hci_send_acl(handle, L2CAP_CID_SIGNALING, request, sizeof(request));

    printf("L2CAP configuration requested\r\n");
}

// Connection request data: PSM (2), source CID (2)
static void l2cap_handle_connection_request(uint16_t handle, uint8_t identifier, const uint8_t *data)
{
    uint16_t psm = read_le16(data);
    uint16_t remote_cid = read_le16(data + 2);
    uint16_t local_cid;

    printf("L2CAP connection request\r\n");
    printf("PSM: 0x%04X\r\n", psm);
    printf("Remote CID: 0x%04X\r\n", remote_cid);

    switch (psm)
    {
        case L2CAP_PSM_SDP:
            local_cid = L2CAP_CID_SDP;
            sdp_remote_cid = remote_cid;
            printf("SDP channel\r\n");
            break;

        case L2CAP_PSM_HID_CTRL:
            local_cid = L2CAP_CID_HID_CTRL;
            hid_ctrl_remote_cid = remote_cid;
            printf("HID Control channel\r\n");
            break;

        case L2CAP_PSM_HID_INTR:
            local_cid = L2CAP_CID_HID_INTR;
            hid_intr_remote_cid = remote_cid;
            printf("HID Interrupt channel\r\n");
            break;

        default:
            printf("Unsupported PSM\r\n");
            return;
    }

    l2cap_connection_response(handle, identifier, local_cid, remote_cid);

    // Both sides must configure a channel before it can carry data
    l2cap_config_request(handle, remote_cid);
}

// Accept whatever configuration the Wii requests.
// Config request data: destination CID (2), flags (2), options...
static void l2cap_handle_config_request(uint16_t handle, uint8_t identifier, const uint8_t *data, uint16_t len)
{
    if (len < 4)
        return;

    uint16_t local_cid = read_le16(data);
    uint16_t remote_cid;

    switch (local_cid)
    {
        case L2CAP_CID_SDP:
            remote_cid = sdp_remote_cid;
            break;

        case L2CAP_CID_HID_CTRL:
            remote_cid = hid_ctrl_remote_cid;
            break;

        case L2CAP_CID_HID_INTR:
            remote_cid = hid_intr_remote_cid;
            break;

        default:
            return;
    }

    if (remote_cid == 0)
        return;

    uint8_t response[] = {
        L2CAP_CONFIG_RSP,
        identifier,

        0x06, 0x00,  // Parameter length

        remote_cid & 0xFF,
        remote_cid >> 8,

        0x00, 0x00,  // Flags
        0x00, 0x00   // Result: success
    };

    HAL_StatusTypeDef status = hci_send_acl(handle, L2CAP_CID_SIGNALING, response, sizeof(response));

    printf("L2CAP configuration response sent\r\n");
    printf("Local CID: 0x%04X\r\n", local_cid);
    printf("Remote CID: 0x%04X\r\n", remote_cid);
    printf("TX status: %d\r\n", status);
}

// The Wii's answer to our configuration request.
// Config response data: source CID (2), flags (2), result (2), options...
static void l2cap_handle_config_response(const uint8_t *data, uint16_t len)
{
    if (len < 6)
        return;

    uint16_t cid = read_le16(data);
    uint16_t result = read_le16(data + 4);

    printf("L2CAP configuration response\r\n");
    printf("CID: 0x%04X\r\n", cid);
    printf("Result: 0x%04X\r\n", result);

    if (result == 0x0000)
    {
        printf("Our configuration accepted!\r\n");
    }
}

// Answer SDP queries with the canned responses from sdp.h.
// SDP header (big-endian): PDU ID (1), transaction ID (2), parameter length (2)
static void handle_sdp_packet(uint16_t handle, const uint8_t *data, uint16_t len)
{
    if (len < 5 || sdp_remote_cid == 0)
        return;

    uint8_t pdu_id = data[0];

    uint16_t tid = (data[1] << 8) | data[2];
    uint16_t param_len = (data[3] << 8) | data[4];

    if (param_len + 5 != len)
        return;

    printf("SDP PDU: 0x%02X\r\n", pdu_id);
    printf("SDP transaction: 0x%04X\r\n", tid);

    const uint8_t *response = NULL;
    uint16_t response_len = 0;

    // The Wii always sends the same sequence: one ServiceSearchRequest (0x02)
    // followed by ServiceAttributeRequests (0x04), so the transaction ID tells
    // us which canned response to send back
    if (tid == 0 && pdu_id == 0x02)
    {
        response = sdp_resp0;
        response_len = sizeof(sdp_resp0);
    }
    else if (tid == 1 && pdu_id == 0x04)
    {
        response = sdp_resp1;
        response_len = sizeof(sdp_resp1);
    }
    else if (tid == 2 && pdu_id == 0x04)
    {
        response = sdp_resp2;
        response_len = sizeof(sdp_resp2);
    }
    else if (tid == 3 && pdu_id == 0x04)
    {
        response = sdp_resp3;
        response_len = sizeof(sdp_resp3);
    }
    else if (tid == 4 && pdu_id == 0x04)
    {
        response = sdp_resp4;
        response_len = sizeof(sdp_resp4);
    }
    else
    {
        printf("Unknown SDP request\r\n");
        return;
    }

    HAL_StatusTypeDef status = hci_send_acl(handle, sdp_remote_cid, response, response_len);

    printf("SDP response sent\r\n");
    printf("Response length: %u\r\n", response_len);
    printf("TX status: %d\r\n", status);
}

// Disconnection request data: destination CID (2), source CID (2)
static void l2cap_handle_disconnection_request(uint16_t handle, uint8_t identifier, const uint8_t *data, uint16_t len)
{
    if (len != 4)
        return;

    uint16_t local_cid = read_le16(data);
    uint16_t remote_cid = read_le16(data + 2);

    // The response echoes both CIDs back
    uint8_t response[] = {
        L2CAP_DISCONN_RSP,
        identifier,
        0x04, 0x00,

        local_cid & 0xFF,
        local_cid >> 8,

        remote_cid & 0xFF,
        remote_cid >> 8
    };

    HAL_StatusTypeDef status = hci_send_acl(handle, L2CAP_CID_SIGNALING, response, sizeof(response));

    if (status != HAL_OK)
        return;

    if (local_cid == L2CAP_CID_SDP)
    {
        sdp_remote_cid = 0;
    }
    else if (local_cid == L2CAP_CID_HID_CTRL)
    {
        hid_ctrl_remote_cid = 0;
    }
    else if (local_cid == L2CAP_CID_HID_INTR)
    {
        hid_intr_remote_cid = 0;
        hid_reset();
    }
    printf("L2CAP channel closed: 0x%04X\r\n", local_cid);
}

// Entry point for HCI ACL packets:
// [0x02] [handle+flags (2)] [ACL length (2)] [L2CAP length (2)] [CID (2)] [payload...]
void l2cap_handle_packet(uint8_t *packet, uint16_t len)
{
    if (len < 9)
        return;

    uint16_t handle_flags = read_le16(packet + 1);
    uint16_t handle = handle_flags & 0x0FFF;
    uint16_t acl_len = read_le16(packet + 3);

    // Only handle complete starting fragments for now
    // (packet-boundary flag 0b01 = continuation fragment)
    if ((handle_flags & 0x3000) == 0x1000)
        return;

    if (acl_len + 5 != len)
        return;

    uint16_t l2cap_len = read_le16(packet + 5);
    uint16_t cid = read_le16(packet + 7);

    if (l2cap_len + 9 != len)
        return;

    uint8_t *data = packet + 9;

    printf("L2CAP CID: 0x%04X\r\n", cid);
    printf("L2CAP length: %u\r\n", l2cap_len);

    if (cid == L2CAP_CID_SIGNALING)
    {
        // A signaling packet can hold several commands, each laid out as:
        // code (1), identifier (1), length (2), data...
        uint16_t offset = 0;

        while (offset + 4 <= l2cap_len)
        {
            uint8_t code = data[offset];
            uint8_t identifier = data[offset + 1];

            uint16_t cmd_len = read_le16(data + offset + 2);

            if (offset + 4 + cmd_len > l2cap_len)
                return;

            printf("L2CAP signaling code: 0x%02X\r\n", code);

            if (code == L2CAP_CONN_REQ)
            {
                if (cmd_len == 4)
                {
                    l2cap_handle_connection_request(handle, identifier, data + offset + 4);
                }
            }
            else if (code == L2CAP_CONFIG_REQ)
            {
                l2cap_handle_config_request(handle, identifier, data + offset + 4, cmd_len);
            }
            else if (code == L2CAP_CONFIG_RSP)
            {
                l2cap_handle_config_response(data + offset + 4, cmd_len);
            }
            else if (code == L2CAP_DISCONN_REQ)
            {
                l2cap_handle_disconnection_request(handle, identifier, data + offset + 4, cmd_len);
            }
            else
            {
                printf("Unhandled signaling code: 0x%02X\r\n", code);
            }

            offset += 4 + cmd_len;
        }
    }
    else if (cid == L2CAP_CID_SDP)
    {
        printf("SDP data received\r\n");

        handle_sdp_packet(handle, data, l2cap_len);
    }
    else if (cid == L2CAP_CID_HID_CTRL)
    {
        printf("HID Control data received\r\n");

        // Note: replies to control-channel reports are also sent on the
        // interrupt channel
        hid_handle_packet(handle, hid_intr_remote_cid, data, l2cap_len);
    }
    else if (cid == L2CAP_CID_HID_INTR)
    {
        printf("HID Interrupt data received\r\n");

        hid_handle_packet(handle, hid_intr_remote_cid, data, l2cap_len);
    }
}
