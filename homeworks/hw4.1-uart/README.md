# HW4.1: Toggling an STM32 LED from an ESP32 over UART

A button on the ESP32-S3 sends `TOGGLE` over UART, and the STM32F411 toggles its LED and replies `OK`. At boot the ESP32 sends `PING` and expects `PONG`.

## Wiring

| ESP32-S3    | STM32F411        |
| ----------- | ---------------- |
| GPIO17 (TX) | PA10 (USART1_RX) |
| GPIO16 (RX) | PA9 (USART1_TX)  |
| GND         | GND              |

Button: ESP32 GPIO7 to GND. LED: STM32 PB0. Link: 115200 8N1.

## Setup

![setup](esp-to-stm/docs/setup.jpg)

## Demo

https://github.com/user-attachments/assets/b2d41517-594f-40a5-b482-f4c7bfc98936
