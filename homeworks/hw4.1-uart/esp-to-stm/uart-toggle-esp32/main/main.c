/*
 * hw4.1: ESP32-S3 side of the UART link to the STM32F411.
 *
 * Press the button -> ESP32 sends "TOGGLE\n" -> STM32 toggles its LED.
 * At startup the ESP32 sends "PING\n" once to check the link.
 *
 * Wiring:
 *   ESP32 GPIO17 (TX) --> STM32 PA10 (USART1_RX)
 *   ESP32 GPIO16 (RX) <-- STM32 PA9  (USART1_TX)
 *   ESP32 GND         --- STM32 GND
 *   Button: GPIO7 to GND (internal pull-up, pressed = 0)
 *
 * Link: 115200 baud, 8 data bits, no parity, 1 stop bit, no flow control.
 * Every command is one text line ending with '\n'.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "hw4.1";

#define LINK_UART UART_NUM_1  // UART0 is the console, so use another one
#define LINK_TX_GPIO GPIO_NUM_17
#define LINK_RX_GPIO GPIO_NUM_16
#define LINK_BAUD 115200
#define LINK_RX_BUF_SIZE 1024  // driver ring buffer, must be larger than the 128-byte HW FIFO

#define BTN_GPIO GPIO_NUM_7  // same button as hw2.4; the DevKit BOOT button (GPIO0) also works
#define DEBOUNCE_MS 40

#define LINE_MAX_LEN 64
#define REPLY_TIMEOUT_MS 200

static inline uint32_t millis(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- UART link ---------------------------------------------------------- */

static void link_init(void) {
  // Frame format: must match huart1.Init on the STM32 (115200 8N1, no flow control).
  const uart_config_t cfg = {
      .baud_rate = LINK_BAUD,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };

  // RX ring buffer filled by the driver's ISR. TX buffer 0: uart_write_bytes() blocks until the
  // bytes are in the HW FIFO. No event queue, no special interrupt flags.
  ESP_ERROR_CHECK(uart_driver_install(LINK_UART, LINK_RX_BUF_SIZE, 0, 0, NULL, 0));
  ESP_ERROR_CHECK(uart_param_config(LINK_UART, &cfg));
  // GPIO matrix: any GPIO can carry any UART signal. RTS/CTS are not used.
  ESP_ERROR_CHECK(
      uart_set_pin(LINK_UART, LINK_TX_GPIO, LINK_RX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

// Sends one command line, with the '\n' terminator the STM32 waits for.
static void link_send(const char* cmd) {
  uart_write_bytes(LINK_UART, cmd, strlen(cmd));
  uart_write_bytes(LINK_UART, "\n", 1);
}

// Reads one line from the STM32. Drops '\r' and empty lines.
// Returns the line length, or -1 if nothing complete arrived within timeout_ms.
static int link_read_line(char* out, size_t cap, int timeout_ms) {
  const int64_t deadline_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
  size_t len = 0;

  while (true) {
    const int64_t left_us = deadline_us - esp_timer_get_time();
    if (left_us <= 0) {
      return -1;
    }

    uint8_t ch;
    if (uart_read_bytes(LINK_UART, &ch, 1, pdMS_TO_TICKS(left_us / 1000) + 1) != 1) {
      return -1;
    }
    if (ch == '\r') {
      continue;
    }
    if (ch == '\n') {
      if (len == 0) {
        continue;
      }
      out[len] = '\0';
      return (int)len;
    }
    if (len < cap - 1) {
      out[len++] = (char)ch;
    }
  }
}

// Sends a command and logs the reply, or a timeout.
static void link_command(const char* cmd) {
  char reply[LINE_MAX_LEN];

  // Drop stale bytes (e.g. noise from the STM32 resetting) so the reply matches this command.
  uart_flush_input(LINK_UART);
  link_send(cmd);

  if (link_read_line(reply, sizeof(reply), REPLY_TIMEOUT_MS) < 0) {
    ESP_LOGW(TAG, "%s -> no reply within %d ms", cmd, REPLY_TIMEOUT_MS);
  } else {
    ESP_LOGI(TAG, "%s -> %s", cmd, reply);
  }
}

/* --- Button (from hw2.4, MODE 5: poll + millis debounce) ----------------- */

static bool btn_poll_pending = false;
static uint32_t pending_time = 0;
static int last_level = 1;

static void button_init(void) {
  gpio_reset_pin(BTN_GPIO);
  gpio_set_direction(BTN_GPIO, GPIO_MODE_INPUT);
  gpio_set_pull_mode(BTN_GPIO, GPIO_PULLUP_ONLY);
}

// Detects the released -> pressed (1 -> 0) edge.
static void poll_button(void) {
  int level = gpio_get_level(BTN_GPIO);
  if (last_level == 1 && level == 0) {
    btn_poll_pending = true;
  }
  last_level = level;
}

// Starts (or restarts, on a bounce) the debounce window.
static void handle_button(uint32_t now) {
  if (!btn_poll_pending) {
    return;
  }

  pending_time = now;
  btn_poll_pending = false;
}

// After DEBOUNCE_MS, a press counts only if the button is still held down.
static void request_toggle(uint32_t now) {
  if (pending_time == 0) {
    return;
  }

  if (now - pending_time >= DEBOUNCE_MS) {
    if (gpio_get_level(BTN_GPIO) == 0) {
      link_command("TOGGLE");
    }
    pending_time = 0;
  }
}

/* --- Main --------------------------------------------------------------- */

void app_main(void) {
  link_init();
  button_init();
  ESP_LOGI(TAG, "UART%d: TX=GPIO%d RX=GPIO%d %d 8N1, button on GPIO%d", LINK_UART, LINK_TX_GPIO,
           LINK_RX_GPIO, LINK_BAUD, BTN_GPIO);

  link_command("PING");  // the STM32 answers "PONG" if the wiring and settings are right

  uint32_t now;
  while (true) {
    now = millis();
    poll_button();
    handle_button(now);
    request_toggle(now);
    vTaskDelay(1);
  }
}
