# toslink

[![CI](https://github.com/hnaderi/toslink/actions/workflows/ci.yml/badge.svg)](https://github.com/hnaderi/toslink/actions/workflows/ci.yml)

One-way, UART-like byte stream between ESP32 chips over Toslink optical modules (TOTX/TORX), for ESP-IDF 5.5+.

- Continuous, DC-balanced 1 Mbaud line, as the modules require
- `write()` / `read()` of any size, carried in CRC-checked frames
- Received data is never corrupted; lost data shows up as a gap at its exact position
- Link up/down detection on the receiver

## Install

```
idf.py add-dependency "hnaderi/toslink"
```

## Usage

```c
#include "toslink.h"

/* Transmitter */
toslink_tx_config_t tx_cfg = TOSLINK_TX_DEFAULT_CONFIG(GPIO_NUM_4);
toslink_tx_handle_t tx;
ESP_ERROR_CHECK(toslink_tx_new(&tx_cfg, &tx));

toslink_tx_write(tx, "hello\n", 6, portMAX_DELAY);

/* Receiver */
toslink_rx_config_t rx_cfg = TOSLINK_RX_DEFAULT_CONFIG(GPIO_NUM_5);
toslink_rx_handle_t rx;
ESP_ERROR_CHECK(toslink_rx_new(&rx_cfg, &rx));

uint8_t buf[128];
int n = toslink_rx_read(rx, buf, sizeof(buf), pdMS_TO_TICKS(100));
if (n == TOSLINK_RX_GAP) {
    /* data is missing here: drop any partial message and resynchronise */
} else {
    /* n bytes in buf */
}
```

Each end uses one HP UART (`uart_port`, default UART1) and one task. `toslink_tx_write()` and `toslink_rx_read()` behave like `uart_write_bytes()` and `uart_read_bytes()`. `toslink_tx_wait_done()` waits until written data is on its way, and `toslink_rx_available()` tells how much can be read now.

## Delivery is best effort
1. There are no acknowledgements or retransmissions on a simplex link. A frame lost to a disturbance removes its bytes from the stream.  
2. `toslink_rx_read()` stops right before the missing data and returns `TOSLINK_RX_GAP` on the next call.  
3. Received bytes are never corrupted.  
4. Like over a UART, give messages their own framing (a delimiter or length prefix, and a checksum if needed) so the reader can resynchronise after a gap.  
5. `toslink_rx_get_stats()` counts lost frames and errors.  
6. **Don't rely on delivery for critical commands.** This kind of link is useful for receiving regular updates or idempotent commands.

The transmitter packs whatever is waiting into a frame, up to `max_frame_payload` bytes (default 64). Small writes go out at once in small frames; a saturated link sends full frames. A lost frame costs at most `max_frame_payload` bytes.

The link is up after 32 consecutive valid symbols. It goes down after `link_timeout_ms` (default 20 ms) without them; for instance: fibre unplugged, transmitter off or reset, or a noisy signal. `toslink_rx_link_up()` returns the current state, and the optional `on_link` callback reports changes from the receiver task. A gap is reported after every link loss.

## Configuration

| Field | Default | |
|---|---|---|
| TX `buffer_size` | 1024 | Bytes that can wait to be sent. |
| TX `max_frame_payload` | 64 | 1-255. Larger is more efficient; smaller loses less per dropped frame. |
| RX `buffer_size` | 1024 | Bytes waiting for `toslink_rx_read()`; about 16 ms at full rate. At least 255. Frames that don't fit are dropped and reported as a gap. |
| RX `link_timeout_ms` | 20 | See above. |

The receiver accepts any frame size, so the two ends don't need matching settings.

Saturated throughput: 64 kB/s with 64-byte frames, 72 kB/s with 255-byte frames.

## Wire format

8N1 UART at 1 Mbaud. Every byte on the wire is a symbol with an even number of 1-bits, so a single bit error always yields an invalid symbol. Each byte is 30-70 % high (about 50 % on average), and data pulses last at most 3 µs.

```
..IDLE IDLE [PRE x8] [SOF] [LEN SEQ PAYLOAD.. CRC16] IDLE..
```

- `IDLE` (0x55) fills the line between frames.
- `PRE` (0xF0) has one falling edge per byte. It forces a misaligned receiving UART back onto the byte boundaries.
- `SOF` (0x2B) starts a frame. `SEQ` increments per frame; the receiver detects lost frames from gaps in it.
- The frame bytes are sent as a bit stream, 6 bits per data symbol. The CRC is CRC-16/CCITT-FALSE.

## Constraints

- **TX task deadline: about 100 µs.** `uart_write_bytes()` without a TX ring buffer waits for the FIFO to drop to 10 bytes. If the task isn't scheduled within about 100 µs after that, the line pauses. Keep `task_priority` high, and pin the task away from busy cores.
- **Flash writes pause the stream.** Erasing or writing flash on the transmitter (NVS, OTA) stops the line for milliseconds. Written data waits in the TX buffer, but the frame being sent when the line stopped can be lost. The receiver reports link down and a gap, then resynchronises at the next preamble.
- **Keep reading.** Received data waits in the RX buffer (`buffer_size`); `on_link` runs in the receiver task, so keep it short.

## Example

[`examples/link_test`](examples/link_test): flash one board as transmitter and one as receiver (menuconfig -> *Toslink link test*). The transmitter writes numbered text lines; the receiver splits the stream into lines, drops lines cut by a gap, verifies the rest, and prints throughput, error counters and link changes. Enable *Soak test* on the transmitter for long error-rate runs.

Wiring: TX GPIO -> TOTX input, TORX output -> RX GPIO, both modules on 3.3 V.

On a healthy link, `bad`, `lost`, `gaps`, `crc`, `sym`, `uart-fe`, `ovf` and `buf-ovf` stay at 0 after start-up. Rising `uart-fe` points to the signal: wiring, level shifting or pulse distortion. Rising `ovf` points to CPU load on the receiver.

## Upgrading from 0.1

0.2 replaces messages with a byte stream, and its wire format is incompatible with 0.1: update both ends.

- `toslink_tx_send(tx, cmd, data, len, wait)` -> `toslink_tx_write(tx, data, len, wait)`. Put any command byte in your own framing.
- `on_message` -> `toslink_rx_read()`. `TOSLINK_RX_DEFAULT_CONFIG()` takes only the GPIO.
- `TOSLINK_MAX_PAYLOAD` and the *Toslink* menuconfig are gone; TX `queue_len` is replaced by `buffer_size` and `max_frame_payload`.

## License

MIT
