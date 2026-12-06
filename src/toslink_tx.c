/*
 * The UART owns the pin permanently and never goes quiet: the task keeps the
 * FIFO topped up with IDLE symbols, or with a frame of whatever bytes are
 * waiting (up to max_frame_payload). There is no switching between signal
 * sources, so no runt pulses.
 *
 * Gotcha: with no TX ring buffer, uart_write_bytes() re-arms the FIFO-empty
 * interrupt at a fixed 10-byte threshold every time it waits (overriding
 * uart_set_tx_empty_threshold()), so the task must be scheduled within
 * ~100 us of that interrupt or the line pauses.
 */
#include <stdlib.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "toslink.h"
#include "toslink_proto.h"
#include "toslink_uart.h"

static const char *TAG = "toslink_tx";

#define TX_IDLE_CHUNK 32 /* idle bytes per write: bounds the latency of queued data */
#define TX_STACK      3072

struct toslink_tx {
    uart_port_t port;
    uint8_t max_frame_payload;
    StreamBufferHandle_t data;
    SemaphoreHandle_t write_lock; /* stream buffers allow one writer at a time */
    SemaphoreHandle_t sent;       /* given after each frame */
    SemaphoreHandle_t done;       /* given when the task exits */
    volatile bool sending;        /* bytes taken from the buffer but not yet handed to the UART */
    volatile bool stop;
};

static void tx_task(void *arg)
{
    toslink_tx_handle_t tx = arg;
    uint8_t idle[TX_IDLE_CHUNK];
    memset(idle, TOSLINK_SYM_IDLE, sizeof(idle));
    uint8_t payload[TOSLINK_FRAME_MAX];
    uint8_t frame[TOSLINK_MAX_WIRE];
    uint8_t seq = 0;

    while (!tx->stop) {
        if (xStreamBufferIsEmpty(tx->data)) {
            uart_write_bytes(tx->port, idle, sizeof(idle));
            continue;
        }
        tx->sending = true; /* before taking bytes, so wait_done() never sees an empty buffer and no frame */
        const size_t n = xStreamBufferReceive(tx->data, payload, tx->max_frame_payload, 0);
        uart_write_bytes(tx->port, frame, toslink_encode(seq++, payload, n, frame));
        tx->sending = false;
        xSemaphoreGive(tx->sent);
    }
    xSemaphoreGive(tx->done);
    vTaskDelete(NULL);
}

static void tx_free(toslink_tx_handle_t tx)
{
    if (tx->data) {
        vStreamBufferDelete(tx->data);
    }
    SemaphoreHandle_t sems[] = {tx->write_lock, tx->sent, tx->done};
    for (size_t i = 0; i < sizeof(sems) / sizeof(sems[0]); i++) {
        if (sems[i]) {
            vSemaphoreDelete(sems[i]);
        }
    }
    free(tx);
}

esp_err_t toslink_tx_new(const toslink_tx_config_t *cfg, toslink_tx_handle_t *ret_tx)
{
    ESP_RETURN_ON_FALSE(cfg && ret_tx && cfg->buffer_size > 0 && cfg->max_frame_payload > 0 &&
                            cfg->max_frame_payload <= TOSLINK_FRAME_MAX,
                        ESP_ERR_INVALID_ARG, TAG, "bad config");

    toslink_tx_handle_t tx = calloc(1, sizeof(*tx));
    ESP_RETURN_ON_FALSE(tx, ESP_ERR_NO_MEM, TAG, "no mem");
    tx->port = cfg->uart_port;
    tx->max_frame_payload = (uint8_t)cfg->max_frame_payload;
    tx->data = xStreamBufferCreate((size_t)cfg->buffer_size, 1);
    tx->write_lock = xSemaphoreCreateMutex();
    tx->sent = xSemaphoreCreateBinary();
    tx->done = xSemaphoreCreateBinary();

    esp_err_t ret;
    ESP_GOTO_ON_FALSE(tx->data && tx->write_lock && tx->sent && tx->done, ESP_ERR_NO_MEM, err, TAG, "no mem");
    ESP_GOTO_ON_ERROR(toslink_uart_open(TOSLINK_DIR_TX, cfg->uart_port, cfg->pin, cfg->invert, 256, NULL), err, TAG,
                      "uart");
    ESP_GOTO_ON_ERROR(toslink_task_create(tx_task, "toslink_tx", TX_STACK, tx, cfg->task_priority, cfg->task_core),
                      err_uart, TAG, "task");

    ESP_LOGI(TAG, "UART%d on GPIO%d%s", cfg->uart_port, cfg->pin, cfg->invert ? ", inverted" : "");
    *ret_tx = tx;
    return ESP_OK;

err_uart:
    uart_driver_delete(cfg->uart_port);
err:
    tx_free(tx);
    return ret;
}

esp_err_t toslink_tx_del(toslink_tx_handle_t tx)
{
    ESP_RETURN_ON_FALSE(tx, ESP_ERR_INVALID_ARG, TAG, "null handle");
    tx->stop = true;
    xSemaphoreTake(tx->done, portMAX_DELAY);
    uart_driver_delete(tx->port);
    tx_free(tx);
    return ESP_OK;
}

int toslink_tx_write(toslink_tx_handle_t tx, const void *data, size_t len, TickType_t wait)
{
    if (!tx || (!data && len > 0)) {
        return -1;
    }
    const TickType_t start = xTaskGetTickCount();
    if (xSemaphoreTake(tx->write_lock, wait) != pdTRUE) {
        return 0;
    }
    /* A send larger than the free space writes what fits once the wait expires, so loop until done. */
    size_t sent = 0;
    while (sent < len) {
        sent += xStreamBufferSend(tx->data, (const uint8_t *)data + sent, len - sent, toslink_ticks_left(start, wait));
        if (toslink_ticks_left(start, wait) == 0) {
            break;
        }
    }
    xSemaphoreGive(tx->write_lock);
    return (int)sent;
}

esp_err_t toslink_tx_wait_done(toslink_tx_handle_t tx, TickType_t wait)
{
    ESP_RETURN_ON_FALSE(tx, ESP_ERR_INVALID_ARG, TAG, "null handle");
    const TickType_t start = xTaskGetTickCount();
    while (!xStreamBufferIsEmpty(tx->data) || tx->sending) {
        const TickType_t left = toslink_ticks_left(start, wait);
        if (left == 0) {
            return ESP_ERR_TIMEOUT;
        }
        xSemaphoreTake(tx->sent, left);
    }
    return ESP_OK;
}
