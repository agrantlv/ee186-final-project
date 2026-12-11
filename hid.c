#include "hid.h"
#include "hci.h"
#include <stdio.h>
#include <string.h>
#include "accel.h"

// Button bit masks as they appear in the 16-bit "core buttons" field of every
// input report (first byte = high byte, second byte = low byte)
#define BTN_LEFT 0x0100
#define BTN_RIGHT 0x0200
#define BTN_DOWN 0x0400
#define BTN_UP 0x0800
#define BTN_PLUS 0x1000

#define BTN_TWO 0x0001
#define BTN_ONE 0x0002
#define BTN_B 0x0004
#define BTN_A 0x0008
#define BTN_MINUS 0x0010
#define BTN_HOME 0x0080

// Cursor emulation: tilt moves a virtual cursor in the IR camera's
// 1024x768 coordinate space
#define CURSOR_SPEED 10.0f
#define CURSOR_DEADZONE 0.10f
#define IR_POINT_SPACING 200

// Start the cursor in the middle of the screen
static float cursor_x = 512.0f;
static float cursor_y = 384.0f;

// Wii Remote state
static uint16_t buttons = 0x0000;
static uint8_t led_state = 0x10;
static uint8_t rumble_enabled = 0;
static uint8_t ir_enabled = 0;
static uint8_t report_mode = 0x30;
static uint8_t continuous = 0;
static uint8_t speaker_enabled = 0;
static uint8_t speaker_muted = 0;

// HID connection state
static uint16_t hid_handle = 0;
static uint16_t hid_remote_cid = 0;
static uint8_t reporting_enabled = 0;
static uint32_t last_report_time = 0;

// Simulated EEPROM. The Wii reads the calibration data at the start of the
// remote's memory; everything after it reads back as zero.
static const uint8_t fake_eeprom[0x1800] = {
    // IR calibration block 1
    0xA1, 0xAA, 0x8B, 0x99, 0xAE, 0x9E,
    0x78, 0x30, 0xA7, 0x74, 0xD3,

    // IR calibration block 2
    0xA1, 0xAA, 0x8B, 0x99, 0xAE, 0x9E,
    0x78, 0x30, 0xA7, 0x74, 0xD3,

    // Accelerometer calibration block 1
    0x82, 0x82, 0x82, 0x15, 0x9C,
    0x9C, 0x9E, 0x38, 0x40, 0x3E,

    // Accelerometer calibration block 2
    0x82, 0x82, 0x82, 0x15, 0x9C,
    0x9C, 0x9E, 0x38, 0x40, 0x3E
};

// Encode button state
static void put_buttons(uint8_t *data)
{
    data[0] = (buttons >> 8) & 0xFF;
    data[1] = buttons & 0xFF;
}

// Move the virtual cursor based on tilt (accelerometer readings in g)
static void update_cursor(float x, float y)
{
    // Horizontal movement uses Y
    if (y > CURSOR_DEADZONE || y < -CURSOR_DEADZONE)
    {
        cursor_x += y * CURSOR_SPEED;
    }

    // Vertical movement uses X
    if (x > CURSOR_DEADZONE || x < -CURSOR_DEADZONE)
    {
        cursor_y -= x * CURSOR_SPEED;
    }

    // Horizontal boundaries, keeping both IR points on screen
    float min_x = IR_POINT_SPACING / 2.0f;
    float max_x = 1023.0f - IR_POINT_SPACING / 2.0f;

    if (cursor_x < min_x)
        cursor_x = min_x;

    if (cursor_x > max_x)
        cursor_x = max_x;

    // Vertical boundaries
    if (cursor_y < 0.0f)
        cursor_y = 0.0f;

    if (cursor_y > 767.0f)
        cursor_y = 767.0f;
}

// Encode one IR point in the 3-byte "extended" format:
// byte 0 = X[7:0], byte 1 = Y[7:0],
// byte 2 = Y[9:8] in bits 7-6, X[9:8] in bits 5-4, point size in bits 3-0
static void encode_ir_point(uint8_t *data, uint16_t x, uint16_t y)
{
    data[0] = x & 0xFF;

    data[1] = y & 0xFF;

    data[2] = ((x >> 8) & 0x03) << 4;
    data[2] |= ((y >> 8) & 0x03) << 6;

    // Simulated IR point size
    data[2] |= 0x05;
}

// Fake what the IR camera would see when pointed at the sensor bar: two
// points either side of the cursor
static void put_virtual_ir(uint8_t *data)
{
    uint16_t x = (uint16_t)cursor_x;
    uint16_t y = (uint16_t)cursor_y;

    // Mark all four IR points as undetected
    memset(data, 0xFF, 12);

    // Simulate two sensor bar points
    encode_ir_point(data, x - IR_POINT_SPACING / 2, y);
    encode_ir_point(data + 3, x + IR_POINT_SPACING / 2, y);
}

// Send an HID input report to the Wii
static void hid_send_input(uint16_t handle, uint16_t remote_cid, uint8_t report_id, const uint8_t *payload, uint16_t len)
{
    uint8_t packet[32];

    if (len > sizeof(packet) - 2 || remote_cid == 0)
        return;

    // 0xA1 = HID DATA transaction, input report
    packet[0] = 0xA1;
    packet[1] = report_id;

    memcpy(packet + 2, payload, len);

    HAL_StatusTypeDef status = hci_send_acl(handle, remote_cid, packet, len + 2);

    // Avoid printing continuous input reports
    if (report_id != 0x30 && report_id != 0x31 && report_id != 0x33)
    {
        printf("HID input report: 0x%02X\r\n", report_id);

        printf("TX status: %d\r\n", status);
    }

    if (status != HAL_OK)
    {
        printf("HID transmission failed\r\n");
    }
}

// Report 0x30: Buttons only
static void send_report_30(void)
{
    uint8_t payload[2];

    put_buttons(payload);

    hid_send_input(hid_handle, hid_remote_cid, 0x30, payload, sizeof(payload));
}

// Convert acceleration in g to the 8-bit value a real Wii Remote reports,
// where `zero` is the reading at 0 g and `scale` is counts per g
static uint8_t encode_accel(float acceleration, int zero, int scale)
{
    int value = (int)(zero + acceleration * scale);

    if (value < 0)
        value = 0;

    if (value > 255)
        value = 255;

    return (uint8_t)value;
}

// Read the accelerometer and encode it into 3 report bytes. The last good
// reading is kept (static) so a failed read repeats the previous value.
static void put_accel(uint8_t *data)
{
    static float x = 0.0f;
    static float y = 0.0f;
    static float z = 1.0f;

    if (accel_read(&x, &y, &z) == HAL_OK)
    {
        update_cursor(x, y);
    }

    data[0] = encode_accel(x, 0x82, 26);
    data[1] = encode_accel(y, 0x82, 26);
    data[2] = encode_accel(z, 0x82, 28);
}

// Report 0x31: Buttons and accelerometer
static void send_report_31(void)
{
    uint8_t payload[5];

    put_buttons(payload);
    put_accel(payload + 2);

    hid_send_input(hid_handle, hid_remote_cid, 0x31, payload, sizeof(payload));
}

// Report 0x33: Buttons, accelerometer and IR
static void send_report_33(void)
{
    uint8_t payload[17];

    put_buttons(payload);

    put_accel(payload + 2);

    put_virtual_ir(payload + 5);

    hid_send_input(hid_handle, hid_remote_cid, 0x33, payload, sizeof(payload));
}

// Report 0x21: Memory read response
static void send_read_data_chunk(uint16_t handle, uint16_t remote_cid, uint32_t addr, uint8_t size, const uint8_t *data)
{
    if (size == 0 || size > 16)
        return;

    // Buttons (2), size/error (1), address (2), data (16)
    uint8_t payload[21] = {0};

    put_buttons(payload);

    // Upper nibble: size - 1
    // Lower nibble: error code
    payload[2] = (size - 1) << 4;

    // Only the low 16 bits of the address are echoed back
    payload[3] = (addr >> 8) & 0xFF;
    payload[4] = addr & 0xFF;

    memcpy(payload + 5, data, size);

    hid_send_input(handle, remote_cid, 0x21, payload, sizeof(payload));
}

// Handle EEPROM and register reads.
// Request payload: flags (1), address (3, big-endian), size (2, big-endian)
static void handle_read_memory(uint16_t handle, uint16_t remote_cid, const uint8_t *data, uint16_t len)
{
    if (len < 6)
        return;

    uint8_t flags = data[0];

    uint32_t addr = ((uint32_t)data[1] << 16) | ((uint32_t)data[2] << 8) | data[3];

    uint16_t size = (data[4] << 8) | data[5];

    printf("Memory read address: 0x%06lX\r\n", (unsigned long)addr);

    printf("Memory read size: %u\r\n", size);

    if (size > 64)
        size = 64;

    uint16_t offset = 0;

    // Responses carry at most 16 bytes each, so split the read into chunks
    while (offset < size)
    {
        uint8_t chunk_size = (size - offset > 16) ? 16 : size - offset;

        uint8_t chunk[16] = {0};

        // Flag bit 2 selects control registers instead of EEPROM; register
        // reads just return zeros
        if ((flags & 0x04) == 0)
        {
            for (int i = 0; i < chunk_size; i++)
            {
                uint32_t index = addr + offset + i;

                if (index < sizeof(fake_eeprom))
                {
                    chunk[i] = fake_eeprom[index];
                }
            }
        }

        send_read_data_chunk(handle, remote_cid, addr + offset, chunk_size, chunk);

        offset += chunk_size;

        HAL_Delay(5);
    }
}

// Report 0x20: Status report
static void send_status_report(uint16_t handle, uint16_t remote_cid)
{
    uint8_t payload[6] = {0};

    put_buttons(payload);

    // Byte 2: LEDs in the upper nibble, plus status flags below
    payload[2] = led_state;

    if (ir_enabled)
    {
        payload[2] |= 0x08;
    }

    if (speaker_enabled)
    {
        payload[2] |= 0x04;
    }

    payload[5] = 0xFF; // Battery level

    hid_send_input(handle, remote_cid, 0x20, payload, sizeof(payload));
}

// Report 0x22: Acknowledgment
static void send_ack(uint16_t handle, uint16_t remote_cid, uint8_t report_id, uint8_t error)
{
    uint8_t payload[4];

    put_buttons(payload);

    payload[2] = report_id;
    payload[3] = error;

    hid_send_input(handle, remote_cid, 0x22, payload, sizeof(payload));
}

// Process incoming Wii Remote commands
void hid_handle_packet(uint16_t handle, uint16_t remote_cid, const uint8_t *data, uint16_t len)
{
    if (len < 2)
        return;

    uint8_t hid_type = data[0];
    uint8_t report_id = data[1];

    // 0xA2 = DATA output report, 0x52 = SET_REPORT output report
    if (hid_type != 0xA2 && hid_type != 0x52)
        return;

    const uint8_t *payload = data + 2;
    uint16_t payload_len = len - 2;

    if (payload_len == 0)
        return;

    // Save the active HID connection
    hid_handle = handle;
    hid_remote_cid = remote_cid;

    // In every output report, bit 0 of the first byte is rumble and bit 1
    // requests an acknowledgment (report 0x22)
    uint8_t flags = payload[0];

    rumble_enabled = flags & 0x01;

    uint8_t ack = flags & 0x02;

    // Avoid printing incoming speaker audio packets
    if (report_id != 0x18)
    {
        printf("HID output report: 0x%02X\r\n", report_id);
    }

    if (report_id == 0x10)
    {
        // Rumble control
        printf("Rumble: %d\r\n", rumble_enabled);
    }
    else if (report_id == 0x11)
    {
        // Player LEDs
        led_state = flags & 0xF0;

        printf("LED state: 0x%02X\r\n", led_state);
    }
    else if (report_id == 0x12)
    {
        // Set data reporting mode
        if (payload_len < 2)
            return;

        continuous = (flags & 0x04) != 0;
        report_mode = payload[1];

        reporting_enabled = 1;

        printf("Report mode: 0x%02X\r\n", report_mode);

        printf("Continuous: %d\r\n", continuous);
    }
    else if (report_id == 0x13 || report_id == 0x1A)
    {
        // IR camera enable
        ir_enabled = (flags & 0x04) != 0;

        printf("IR enabled: %d\r\n", ir_enabled);
    }
    else if (report_id == 0x14)
    {
        // Speaker enable
        speaker_enabled = (flags & 0x04) != 0;

        printf("Speaker enabled: %d\r\n", speaker_enabled);
    }
    else if (report_id == 0x15)
    {
        // Status request
        send_status_report(handle, remote_cid);
    }
    else if (report_id == 0x16)
    {
        // Memory write: flags (1), address (3), size (1), data (16).
        // Reject sizes that are zero, too large, or longer than the data sent.
        if (payload_len < 6 || payload[4] == 0 || payload[4] > 16 || payload[4] > payload_len - 5)
            return;

        printf("Memory write requested\r\n");

        // Temporarily simulate successful writes
        send_ack(handle, remote_cid, 0x16, 0x00);

        // Already acknowledged above
        ack = 0;
    }
    else if (report_id == 0x17)
    {
        // Memory read
        handle_read_memory(handle, remote_cid, payload, payload_len);
    }
    else if (report_id == 0x18)
    {
        // Ignore speaker audio data for now
    }
    else if (report_id == 0x19)
    {
        // Speaker mute
        speaker_muted = (flags & 0x04) != 0;

        printf("Speaker muted: %d\r\n", speaker_muted);
    }
    else
    {
        printf("Unhandled HID report\r\n");
        return;
    }

    if (ack)
    {
        send_ack(handle, remote_cid, report_id, 0x00);
    }
}

// Read the physical buttons (active low: pressed = GPIO_PIN_RESET)
static void update_buttons(void)
{
    buttons = 0;

    if (HAL_GPIO_ReadPin(SW_UP_GPIO_Port, SW_UP_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_UP;

    if (HAL_GPIO_ReadPin(SW_DOWN_GPIO_Port, SW_DOWN_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_DOWN;

    if (HAL_GPIO_ReadPin(SW_LEFT_GPIO_Port, SW_LEFT_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_LEFT;

    if (HAL_GPIO_ReadPin(SW_RIGHT_GPIO_Port, SW_RIGHT_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_RIGHT;

    if (HAL_GPIO_ReadPin(SW_A_GPIO_Port, SW_A_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_A;

    if (HAL_GPIO_ReadPin(SW_B_GPIO_Port, SW_B_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_B;

    if (HAL_GPIO_ReadPin(SW_HOME_GPIO_Port, SW_HOME_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_HOME;

    if (HAL_GPIO_ReadPin(SW_ONE_GPIO_Port, SW_ONE_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_ONE;

    if (HAL_GPIO_ReadPin(SW_TWO_GPIO_Port, SW_TWO_Pin) == GPIO_PIN_RESET)
        buttons |= BTN_TWO;
}

// Periodically send input reports to the Wii
void hid_poll(void)
{
    if (!reporting_enabled || hid_remote_cid == 0)
        return;

    uint32_t now = HAL_GetTick();

    // Send a report every 40 ms (25 Hz)
    if (now - last_report_time < 40)
        return;

    last_report_time = now;

    // Simulate button input
    update_buttons();

    if (report_mode == 0x30)
    {
        send_report_30();
    }
    else if (report_mode == 0x31)
    {
        send_report_31();
    }
    else if (report_mode == 0x33)
    {
        send_report_33();
    }
}

// Reset HID state when disconnected
void hid_reset(void)
{
    reporting_enabled = 0;

    hid_handle = 0;
    hid_remote_cid = 0;

    buttons = 0;
    last_report_time = 0;

    report_mode = 0x30;
    continuous = 0;

    led_state = 0x10;
    rumble_enabled = 0;
    ir_enabled = 0;
    speaker_enabled = 0;
    speaker_muted = 0;
}
