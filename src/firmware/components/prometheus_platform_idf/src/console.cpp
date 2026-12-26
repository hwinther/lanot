#include "prometheus_idf/console.hpp"

#include <unistd.h>

#include <cstdio>
#include <cstring>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus/args.hpp"
#include "prometheus/reply.hpp"
#include "sdkconfig.h"

// ESP8266 builds this file as well, see prometheus_platform_esp8266
#if CONFIG_IDF_TARGET_ESP8266
#include "driver/uart.h"
#include "esp_vfs_dev.h"
#elif CONFIG_ESP_CONSOLE_UART
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#endif

namespace prometheus {

namespace {

#ifndef LANOT_CONSOLE_STACK
#define LANOT_CONSOLE_STACK 6144
#endif
constexpr uint32_t kStack = LANOT_CONSOLE_STACK;
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY + 1;

// Without a driver, reading from stdin does not wait for input. Line endings are left alone, input() handles them.
esp_err_t install_driver() {
#if CONFIG_IDF_TARGET_ESP8266
  constexpr auto kPort = static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM);
  const esp_err_t error = uart_driver_install(kPort, kMaxFrame, 0, 0, nullptr, 0);
  if (error == ESP_OK) esp_vfs_dev_uart_use_driver(kPort);
  return error;
#elif CONFIG_ESP_CONSOLE_UART
  constexpr auto kPort = static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM);
  constexpr int kReceiveBuffer = 1024;  // two frames
  const esp_err_t error = uart_driver_install(kPort, kReceiveBuffer, 0, 0, nullptr, 0);
  if (error != ESP_OK) return error;
  uart_vfs_dev_use_driver(kPort);
  uart_vfs_dev_port_set_rx_line_endings(kPort, ESP_LINE_ENDINGS_LF);
  return ESP_OK;
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
  usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
  const esp_err_t error = usb_serial_jtag_driver_install(&config);
  if (error != ESP_OK) return error;
  usb_serial_jtag_vfs_use_driver();
  usb_serial_jtag_vfs_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
  return ESP_OK;
#else
  return ESP_ERR_NOT_SUPPORTED;
#endif
}

// A byte after the first one of a character in UTF-8, such as the second one of æ.
bool continues_character(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// Waits for input.
ssize_t read_input(char* data, size_t size) {
#if CONFIG_IDF_TARGET_ESP8266
  // read() on stdin waits until the buffer is full or a \n comes. Terminals send \r, and there would be no echo either.
  (void)size;
  return uart_read_bytes(static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM), reinterpret_cast<uint8_t*>(data), 1,
                         portMAX_DELAY);
#else
  return read(STDIN_FILENO, data, size);
#endif
}

}  // namespace

esp_err_t SerialConsole::start() {
  const esp_err_t error = install_driver();
  if (error != ESP_OK) return error;
  return xTaskCreate(task, "console", kStack, this, kPriority, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void SerialConsole::task(void* self) { static_cast<SerialConsole*>(self)->run(); }

void SerialConsole::run() {
  for (;;) {
    char data[64];
    const ssize_t count = read_input(data, sizeof data);
    if (count <= 0) {
      vTaskDelay(pdMS_TO_TICKS(100));  // should not happen, and must not become a busy loop if it does
      continue;
    }
    for (ssize_t i = 0; i < count; ++i) input(data[i]);
    fflush(stdout);
  }
}

// A minimal line editor: echo and backspace.
void SerialConsole::input(char c) {
  const char previous = last_;
  last_ = c;
  if (c == '\n' && previous == '\r') return;  // the second half of a \r\n
  if (c == '\r' || c == '\n') {
    putchar('\n');
    if (too_long_) {
      puts("the line is too long");
    } else if (length_ > 0) {
      run_line();
    }
    length_ = 0;
    too_long_ = false;
    memset(line_, 0, sizeof line_);  // it may have been a password
    return;
  }
  if (c == '\b' || c == 0x7f) {
    if (length_ > 0) {
      while (length_ > 1 && continues_character(line_[length_ - 1])) --length_;
      --length_;
      fputs("\b \b", stdout);
    }
    return;
  }
  if (static_cast<unsigned char>(c) < ' ') return;
  if (c == ' ' && length_ == 0) return;
  if (length_ + 2 > kMaxFrame) {  // the \r counts as part of the frame
    too_long_ = true;
    return;
  }
  const bool hidden =
      hides_key_input(line_, length_) || (hooks_.hides_input != nullptr && hooks_.hides_input(line_, length_));
  line_[length_++] = c;
  if (!hidden) {
    putchar(c);
  } else if (!continues_character(c)) {
    putchar('*');
  }
}

bool SerialConsole::is_tree_command(const char* word, size_t length) {
  LockGuard guard(dispatcher_.platform());
  return dispatcher_.table().find_key(word, length) != nullptr;
}

void SerialConsole::run_line() {
  if (hooks_.run != nullptr) {
    line_[length_] = '\0';
    BufferSink sink(reply_, sizeof reply_);
    Reply reply(sink, ReplyFormat::kText);
    if (hooks_.run(line_, &reply)) {
      print_reply(sink);
      return;
    }
  }

  char* space = static_cast<char*>(memchr(line_, ' ', length_));
  if (space != nullptr && is_tree_command(line_, static_cast<size_t>(space - line_))) {
    *space = '\r';
  } else {
    line_[length_++] = '\r';
  }
  line_[length_++] = '\n';

  const char* data = line_;
  size_t length = length_;
  Frame frame;
  while (parser_.next(data, length, frame)) run_frame(frame);
}

void SerialConsole::run_frame(const Frame& frame) {
  Args args;
  if (!args.parse(frame.args, frame.args_length)) {
    puts("too many arguments");
    return;
  }
  BufferSink sink(reply_, sizeof reply_);
  Reply reply(sink, ReplyFormat::kText);
  const DispatchResult result = dispatcher_.handle(frame.command, frame.command_length, args, reply, Origin::kConsole);
  if (result == DispatchResult::kUnknown) {
    puts("unknown command");
    return;
  }
  print_reply(sink);
}

void SerialConsole::print_reply(const BufferSink& sink) {
  // Replies end in \r\n. The console adds the \r to each \n by itself.
  size_t length = sink.length();
  while (length > 0 && (reply_[length - 1] == '\r' || reply_[length - 1] == '\n')) --length;
  if (sink.length() > 0) {
    fwrite(reply_, 1, length, stdout);
    putchar('\n');
  }
  if (sink.overflowed()) puts("the answer was too long and is not complete");
}

}  // namespace prometheus
