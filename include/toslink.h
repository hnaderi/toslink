#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "toslink_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct toslink_tx *toslink_tx_handle_t;
typedef struct toslink_rx *toslink_rx_handle_t;

typedef struct {
    gpio_num_t pin;        /* GPIO wired to the TOTX input */
    uart_port_t uart_port; /* any HP UART not used elsewhere */
    bool invert;           /* drive the pin active-low, e.g. for an inverting level shifter */
    int task_priority;     /* must refill the UART FIFO within ~100 us, see README */
    int task_core;         /* -1 = no affinity */
    int buffer_size;       /* bytes that can wait to be sent */
    int max_frame_payload; /* 1..255; smaller loses less per dropped frame, larger is more efficient */
} toslink_tx_config_t;

#define TOSLINK_TX_DEFAULT_CONFIG(gpio)                                                                                \
    {                                                                                                                  \
        .pin = (gpio),                                                                                                 \
        .uart_port = UART_NUM_1,                                                                                       \
        .invert = false,                                                                                               \
        .task_priority = 15,                                                                                           \
        .task_core = -1,                                                                                               \
        .buffer_size = 1024,                                                                                           \
        .max_frame_payload = 64,                                                                                       \
    }

/* Runs in the receiver task; a slow callback stalls reception (the UART ring buffer holds ~40 ms). */
typedef void (*toslink_rx_link_cb_t)(bool up, void *user_ctx);

typedef struct {
    gpio_num_t pin;        /* GPIO wired to the TORX output */
    uart_port_t uart_port; /* any HP UART not used elsewhere */
    bool invert;           /* signal arrives inverted */
    int task_priority;
    int task_core;                /* -1 = no affinity */
    int task_stack;               /* bytes; on_link runs on this stack */
    int buffer_size;              /* received bytes waiting for toslink_rx_read(); at least 255 (one full frame) */
    int link_timeout_ms;          /* down after this long without a valid stream; resolution is one RTOS tick */
    toslink_rx_link_cb_t on_link; /* optional */
    void *user_ctx;
} toslink_rx_config_t;

#define TOSLINK_RX_DEFAULT_CONFIG(gpio)                                                                                \
    {                                                                                                                  \
        .pin = (gpio),                                                                                                 \
        .uart_port = UART_NUM_1,                                                                                       \
        .invert = false,                                                                                               \
        .task_priority = 10,                                                                                           \
        .task_core = -1,                                                                                               \
        .task_stack = 3072,                                                                                            \
        .buffer_size = 1024,                                                                                           \
        .link_timeout_ms = 20,                                                                                         \
        .on_link = NULL,                                                                                               \
        .user_ctx = NULL,                                                                                              \
    }

/* Installs the UART driver and starts the task that keeps the line toggling. */
esp_err_t toslink_tx_new(const toslink_tx_config_t *cfg, toslink_tx_handle_t *ret_tx);

/*
 * Stops the task and releases the UART; the pin is left at the UART idle level. Unsent data is discarded
 * (see toslink_tx_wait_done()). No write may be in progress.
 */
esp_err_t toslink_tx_del(toslink_tx_handle_t tx);

/*
 * Like uart_write_bytes(): queues len bytes, blocking up to `wait` ticks while the buffer is full.
 * Returns the number of bytes queued, or -1 on invalid arguments. One write's bytes stay contiguous
 * when several tasks write.
 */
int toslink_tx_write(toslink_tx_handle_t tx, const void *data, size_t len, TickType_t wait);

/* Waits until every queued byte is handed to the UART; it is on the wire ~1.3 ms later. ESP_ERR_TIMEOUT if not. */
esp_err_t toslink_tx_wait_done(toslink_tx_handle_t tx, TickType_t wait);

esp_err_t toslink_rx_new(const toslink_rx_config_t *cfg, toslink_rx_handle_t *ret_rx);

/* Must not be called from on_link, nor while a read is in progress. Returns within ~link_timeout_ms / 2. */
esp_err_t toslink_rx_del(toslink_rx_handle_t rx);

#define TOSLINK_RX_GAP (-2) /* data may be missing at this point in the stream */

/*
 * Like uart_read_bytes(): waits up to `wait` ticks for len bytes and returns how many were read.
 * Stops early before a gap; the next call then returns TOSLINK_RX_GAP once. Returns -1 on invalid
 * arguments. Use from one task at a time.
 */
int toslink_rx_read(toslink_rx_handle_t rx, void *buf, size_t len, TickType_t wait);

/* Bytes that toslink_rx_read() can return now, before the next gap. */
size_t toslink_rx_available(toslink_rx_handle_t rx);

esp_err_t toslink_rx_get_stats(toslink_rx_handle_t rx, toslink_rx_stats_t *out);

/* Whether a valid stream is being received. The link starts down. */
bool toslink_rx_link_up(toslink_rx_handle_t rx);

#ifdef __cplusplus
}
#endif
