#include "uart_cmd.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "usart.h"

#define LINE_MAX_LEN 32

// The HAL writes each received byte here.
static uint8_t rx_byte;

// Filled in the interrupt, read in the main loop. While line_ready is true the buffer belongs to
// the main loop, and the interrupt must not touch it.
static char line[LINE_MAX_LEN];
static uint32_t line_len;
static volatile bool line_ready;

static void start_receive(void) {
  HAL_UART_Receive_IT(&huart1, &rx_byte, 1);
  // TODO(learn): ask the HAL to receive ONE byte into rx_byte without blocking the CPU.
  // Docs: stm32f4xx_hal_uart.c, top comment "How to use this driver", "Interrupt mode IO operation"
  // Hint: compare the HAL_UART_Receive* variants. Which one returns immediately and needs no DMA?
}

// Runs in interrupt context: adds one byte to the current line.
static void push_byte(uint8_t byte) {
  if (line_ready) {
    return;  // previous command not processed yet, drop the byte
  }

  // TODO(learn): UART delivers bytes, not messages. Detect the end of the command here: turn `line`
  // into a valid C string, hand it to the main loop, and return. Also skip '\r', since many
  // terminals send "\r\n".
  // Docs: an ASCII table (`man ascii`) for the values of '\r' and '\n'
  // Hint: what does strcmp() need at the end of a string? Set line_ready last. Why last?

  if (byte == '\r') {
    return;  // ignore carriage return, many terminals send "\r\n"
  // ignore it: leave the function
  }

  if (byte == '\n') {
    line[line_len] = '\0';
    line_ready = true;
    return;
    // 1. put the "end of string" character after the last letter
    // 2. tell the main loop the line is ready
    // 3. leave the function
  }
  if (line_len < LINE_MAX_LEN - 1) {
    line[line_len++] = (char)byte;
  } else {
    line_len = 0;  // line too long, start over
  }
}

// The HAL calls this from USART1_IRQHandler when the requested number of bytes has arrived.
void HAL_UART_RxCpltCallback(UART_HandleTypeDef* huart) {
  if (huart->Instance != USART1) {
    return;
  }

  push_byte(rx_byte);
  HAL_UART_Receive_IT(&huart1, &rx_byte, 1);
  // TODO(learn): handle the received byte, then make sure the NEXT byte is received too.
  // Docs: stm32f4xx_hal_uart.c, UART_Receive_IT(): see what happens to RXNEIE when RxXferCount
  // reaches 0
  // Hint: is one receive request good for one byte, or forever?
}

// On an error such as an overrun, the HAL can stop reception, so start it again.
void HAL_UART_ErrorCallback(UART_HandleTypeDef* huart) {
  if (huart->Instance == USART1) {
    start_receive();
  }
}

void uart_cmd_init(void) {
  start_receive();
}

void uart_cmd_process(void) {
  if (!line_ready) {
    return;
  }

  // TODO(learn): if the command is "PING", send "PONG\r\n". Ignore anything else for now.
  // Docs: stm32f4xx_hal_uart.c, HAL_UART_Transmit() (parameters and the meaning of Timeout)
  // Hint: how many bytes go on the wire: sizeof or strlen? At 115200 8N1, how long does that take?
  if (strcmp(line, "PING") == 0) {
    static const char reply[] = "PONG\r\n";
    HAL_UART_Transmit(&huart1, (const uint8_t*)reply, 6, 100);
  } else if (strcmp(line, "TOGGLE") == 0) {
    // Sent by the ESP32 on each button press. The reply tells it the command arrived.
    HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
    static const char reply[] = "OK\r\n";
    HAL_UART_Transmit(&huart1, (const uint8_t*)reply, sizeof(reply) - 1, 100);
  }
  // Give the buffer back to the interrupt.
  line_len = 0;
  line_ready = false;
}
