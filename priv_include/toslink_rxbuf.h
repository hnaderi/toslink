/*
 * Receive byte ring that remembers where data went missing, so reads can stop
 * exactly at a gap. Pure C and not thread-safe; the caller serialises access.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TOSLINK_RXBUF_GAPS 16 /* unread gap positions kept; more gaps drop data until the reader catches up */

#define TOSLINK_RXBUF_GAP (-2) /* returned by toslink_rxbuf_read() */

typedef struct {
    uint8_t *buf;
    uint32_t size;
    uint32_t head;   /* bytes ever written; only differences are used, so wrapping is fine */
    uint32_t tail;   /* bytes ever read */
    uint32_t wr, rd; /* offsets into buf */
    uint32_t gaps[TOSLINK_RXBUF_GAPS];
    uint8_t gap_head, gap_count;
    bool pending_gap; /* data was lost and the gap is not recorded yet */
} toslink_rxbuf_t;

void toslink_rxbuf_init(toslink_rxbuf_t *b, uint8_t *storage, uint32_t size);

/* Appends a frame's payload, preceded by a gap if gap_before. Returns false, and drops it, if it does not fit. */
bool toslink_rxbuf_push(toslink_rxbuf_t *b, const uint8_t *data, size_t len, bool gap_before);

/* Records that data may be missing before whatever is pushed next. */
void toslink_rxbuf_mark_gap(toslink_rxbuf_t *b);

/*
 * Copies up to len bytes, stopping before the next gap. Returns the number of
 * bytes copied, or TOSLINK_RXBUF_GAP (consuming the gap) if a gap is next.
 */
int toslink_rxbuf_read(toslink_rxbuf_t *b, uint8_t *out, size_t len);

/* Bytes readable before the next gap. */
size_t toslink_rxbuf_readable(const toslink_rxbuf_t *b);

/* True if the next read would return TOSLINK_RXBUF_GAP. */
bool toslink_rxbuf_at_gap(const toslink_rxbuf_t *b);

#ifdef __cplusplus
}
#endif
