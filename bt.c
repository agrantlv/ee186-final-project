#include "bt.h"

extern UART_HandleTypeDef huart2;

// Single byte the UART interrupt receives into before it is copied to the ring buffer
static uint8_t rx_byte;

// Ring buffer: the ISR writes at rx_head, the main loop reads at rx_tail.
// One slot is always left empty so that head == tail means "empty".
static uint8_t rx_buffer[BT_RX_BUFFER_SIZE];

static volatile uint32_t rx_head = 0;
static volatile uint32_t rx_tail = 0;

// Debug counters
static volatile uint32_t rx_dropped = 0;
static volatile uint32_t rx_errors = 0;

void bt_init(void)
{
    rx_head = 0;
    rx_tail = 0;
    rx_dropped = 0;
    rx_errors = 0;

    // Start interrupt-driven reception, one byte at a time
    HAL_UART_Receive_IT(&huart2, &rx_byte, 1);
}

// Number of bytes waiting in the ring buffer
int bt_available(void)
{
    return (rx_head + BT_RX_BUFFER_SIZE - rx_tail) % BT_RX_BUFFER_SIZE;
}

// Returns the next received byte, or -1 if the buffer is empty
int bt_read_byte(void)
{
    if (rx_head == rx_tail)
        return -1;

    uint8_t byte = rx_buffer[rx_tail];

    rx_tail = (rx_tail + 1) % BT_RX_BUFFER_SIZE;

    return byte;
}

HAL_StatusTypeDef bt_send(const uint8_t *data, uint16_t len)
{
    return HAL_UART_Transmit(&huart2, data, len, 1000);
}

// Called by the HAL from the UART interrupt each time a byte arrives
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance != USART2)
        return;

    uint32_t next = (rx_head + 1) % BT_RX_BUFFER_SIZE;

    // Store the byte unless the buffer is full
    if (next != rx_tail)
    {
        rx_buffer[rx_head] = rx_byte;
        rx_head = next;
    }
    else
    {
        rx_dropped++;
    }

    // Re-arm reception for the next byte
    HAL_UART_Receive_IT(&huart2, &rx_byte, 1);
}

// Called by the HAL on UART errors (overrun, framing, ...), which abort reception
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance != USART2)
        return;

    rx_errors++;

    // Restart reception if the error left the receiver idle
    if (huart->RxState == HAL_UART_STATE_READY)
    {
        HAL_UART_Receive_IT(&huart2, &rx_byte, 1);
    }
}
