#ifndef UART_CMD_H
#define UART_CMD_H

// Line-based text commands over USART1. Commands end with '\n'.
// Supported: "PING" -> "PONG\r\n", "TOGGLE" -> toggles the LED on PB0, replies "OK\r\n"

// Call once, after MX_USART1_UART_Init().
void uart_cmd_init(void);

// Call often from the main loop. Returns immediately if no full line has arrived.
void uart_cmd_process(void);

#endif  // UART_CMD_H
