#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t frames_ok;
    uint32_t frames_lost; /* from seq gaps; a transmitter restart adds a bogus count of up to 255 */
    uint32_t crc_errors;
    uint32_t symbol_errors;       /* invalid symbol inside a frame */
    uint32_t uart_frame_errors;   /* bad stop bit or break: signal-level problem */
    uint32_t uart_overflows;      /* RX FIFO or ring buffer overflowed: line bytes were dropped */
    uint32_t rx_buffer_overflows; /* frames dropped because the application did not read in time */
    uint32_t link_losses;         /* up -> down transitions */
} toslink_rx_stats_t;

#ifdef __cplusplus
}
#endif
