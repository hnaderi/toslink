/*
 * Link test. The transmitter writes a few text lines, then saturates the link
 * with numbered test lines for a burst (or forever in soak mode). The
 * receiver splits the stream into lines, prints the text lines, verifies the
 * test lines, drops any line cut by a gap, and prints running totals once per
 * second while data arrives.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "toslink.h"

/* Test line: 'T', 8 hex digits of a counter, filler derived from the counter, '\n'. */
#define TEST_LINE_LEN 32
#define FILLER_LEN    (TEST_LINE_LEN - 10)

#ifdef CONFIG_TOSLINK_TEST_INVERT
#define TEST_INVERT true
#else
#define TEST_INVERT false
#endif

static const char *TAG = "link_test";

static void filler(uint32_t counter, char *out)
{
    static const char sentence[] = "The quick brown fox jumps over the lazy dog. ";
    for (int i = 0; i < FILLER_LEN; i++) {
        out[i] = sentence[(counter + i) % (sizeof(sentence) - 1)];
    }
}

#if CONFIG_TOSLINK_TEST_ROLE_TX

static void write_all(toslink_tx_handle_t tx, const void *data, size_t len)
{
    if (toslink_tx_write(tx, data, len, portMAX_DELAY) != (int)len) {
        ESP_LOGE(TAG, "short write");
    }
}

/* Saturates the link with test lines for duration_us (forever if negative). */
static void send_test_lines(toslink_tx_handle_t tx, int64_t duration_us)
{
    static uint32_t counter;
    uint64_t bytes = 0, reported = 0;
    const int64_t t0 = esp_timer_get_time();
    int64_t t_report = t0;
    for (;;) {
        const int64_t now = esp_timer_get_time();
        if (duration_us >= 0 && now - t0 >= duration_us) {
            break;
        }
        if (now - t_report >= 5000000) {
            ESP_LOGI(TAG, "%.1f kB/s written", (bytes - reported) / ((now - t_report) / 1e6) / 1000.0);
            reported = bytes;
            t_report = now;
        }
        char line[TEST_LINE_LEN + 1];
        snprintf(line, sizeof(line), "T%08" PRIx32, counter);
        filler(counter, &line[9]);
        line[TEST_LINE_LEN - 1] = '\n';
        write_all(tx, line, TEST_LINE_LEN);
        bytes += TEST_LINE_LEN;
        counter++;
    }
}

void app_main(void)
{
    toslink_tx_config_t cfg = TOSLINK_TX_DEFAULT_CONFIG(CONFIG_TOSLINK_TEST_GPIO);
    cfg.invert = TEST_INVERT;
    toslink_tx_handle_t tx;
    ESP_ERROR_CHECK(toslink_tx_new(&cfg, &tx));

#if CONFIG_TOSLINK_TEST_SOAK
    send_test_lines(tx, -1);
#else
    for (uint32_t cycle = 1;; cycle++) {
        char line[96];
        for (int i = 1; i <= 3; i++) {
            const int n = snprintf(line, sizeof(line), "Cycle %" PRIu32 ", line %d: hello over Toslink!\n", cycle, i);
            write_all(tx, line, (size_t)n);
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        send_test_lines(tx, (int64_t)CONFIG_TOSLINK_TEST_BURST_MS * 1000);
        ESP_ERROR_CHECK(toslink_tx_wait_done(tx, portMAX_DELAY));
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
#endif
}

#else

static struct {
    char line[128];
    size_t len;
    bool skip; /* a gap cut the current line */
    bool have_counter;
    uint32_t next_counter;
    uint32_t ok, bad, gaps, lines_lost;
} s_rx;

static void on_link(bool up, void *ctx)
{
    (void)ctx;
    ESP_LOGW(TAG, "link %s", up ? "up" : "down");
}

/* Exactly 8 lowercase hex digits; strtoul() would run on into filler that starts with a-f. */
static bool parse_counter(const char *s, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 8; i++) {
        const char c = s[i];
        const int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
        if (d < 0) {
            return false;
        }
        v = (v << 4) | (uint32_t)d;
    }
    *out = v;
    return true;
}

static void check_test_line(const char *line, size_t len)
{
    char expect[FILLER_LEN];
    uint32_t counter;
    if (len != TEST_LINE_LEN - 1 || !parse_counter(&line[1], &counter)) {
        s_rx.bad++;
        return;
    }
    filler(counter, expect);
    if (memcmp(&line[9], expect, FILLER_LEN) != 0) {
        s_rx.bad++;
        return;
    }
    if (s_rx.have_counter && counter >= s_rx.next_counter) { /* smaller: the transmitter restarted */
        s_rx.lines_lost += counter - s_rx.next_counter;
    }
    s_rx.have_counter = true;
    s_rx.next_counter = counter + 1;
    s_rx.ok++;
}

static void on_line(const char *line, size_t len)
{
    if (len > 0 && line[0] == 'T') {
        check_test_line(line, len);
    } else {
        ESP_LOGI(TAG, "text: %.*s", (int)len, line);
    }
}

static void consume(const uint8_t *data, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const char c = (char)data[i];
        if (c == '\n') {
            if (!s_rx.skip) {
                on_line(s_rx.line, s_rx.len);
            }
            s_rx.len = 0;
            s_rx.skip = false;
        } else if (s_rx.len < sizeof(s_rx.line)) {
            s_rx.line[s_rx.len++] = c;
        } else {
            s_rx.bad++; /* too long for any line the transmitter sends */
            s_rx.skip = true;
        }
    }
}

void app_main(void)
{
    toslink_rx_config_t cfg = TOSLINK_RX_DEFAULT_CONFIG(CONFIG_TOSLINK_TEST_GPIO);
    cfg.invert = TEST_INVERT;
    cfg.on_link = on_link;
    cfg.buffer_size = 8192; /* ~130 ms at full rate, covers the console logging below */
    toslink_rx_handle_t rx;
    ESP_ERROR_CHECK(toslink_rx_new(&cfg, &rx));
    s_rx.skip = true; /* reception may start in the middle of a line */

    uint8_t buf[256];
    uint64_t bytes = 0, last_bytes = 0;
    int64_t last_t = esp_timer_get_time();
    for (;;) {
        const int n = toslink_rx_read(rx, buf, sizeof(buf), pdMS_TO_TICKS(100));
        if (n == TOSLINK_RX_GAP) {
            s_rx.gaps++;
            s_rx.skip = true; /* the line in progress is incomplete */
            s_rx.len = 0;
        } else if (n > 0) {
            consume(buf, (size_t)n);
            bytes += (size_t)n;
        }

        const int64_t now = esp_timer_get_time();
        if (now - last_t < 1000000) {
            continue;
        }
        const double rate = (bytes - last_bytes) / ((now - last_t) / 1e6) / 1000.0;
        last_bytes = bytes;
        last_t = now;
        if (rate == 0.0) {
            continue;
        }

        toslink_rx_stats_t st;
        ESP_ERROR_CHECK(toslink_rx_get_stats(rx, &st));
        ESP_LOGI(TAG,
                 "%.1f kB/s | lines ok %" PRIu32 " bad %" PRIu32 " lost %" PRIu32 " gaps %" PRIu32
                 " | frames ok %" PRIu32 " lost %" PRIu32 " crc %" PRIu32 " sym %" PRIu32 " uart-fe %" PRIu32
                 " ovf %" PRIu32 " buf-ovf %" PRIu32 " link-losses %" PRIu32,
                 rate, s_rx.ok, s_rx.bad, s_rx.lines_lost, s_rx.gaps, st.frames_ok, st.frames_lost, st.crc_errors,
                 st.symbol_errors, st.uart_frame_errors, st.uart_overflows, st.rx_buffer_overflows, st.link_losses);
    }
}

#endif
