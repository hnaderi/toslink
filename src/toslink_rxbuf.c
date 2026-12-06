#include <string.h>
#include "toslink_rxbuf.h"

void toslink_rxbuf_init(toslink_rxbuf_t *b, uint8_t *storage, uint32_t size)
{
    memset(b, 0, sizeof(*b));
    b->buf = storage;
    b->size = size;
}

static bool add_gap(toslink_rxbuf_t *b)
{
    if (b->gap_count > 0 && b->gaps[(b->gap_head + b->gap_count - 1) % TOSLINK_RXBUF_GAPS] == b->head) {
        return true; /* already marked at this position */
    }
    if (b->gap_count == TOSLINK_RXBUF_GAPS) {
        return false;
    }
    b->gaps[(b->gap_head + b->gap_count) % TOSLINK_RXBUF_GAPS] = b->head;
    b->gap_count++;
    return true;
}

bool toslink_rxbuf_push(toslink_rxbuf_t *b, const uint8_t *data, size_t len, bool gap_before)
{
    if (len > b->size - (b->head - b->tail) || ((gap_before || b->pending_gap) && !add_gap(b))) {
        b->pending_gap = true;
        return false;
    }
    b->pending_gap = false;

    const size_t first = (len < b->size - b->wr) ? len : b->size - b->wr;
    memcpy(&b->buf[b->wr], data, first);
    memcpy(b->buf, data + first, len - first);
    b->wr = (uint32_t)((b->wr + len) % b->size);
    b->head += (uint32_t)len;
    return true;
}

void toslink_rxbuf_mark_gap(toslink_rxbuf_t *b)
{
    b->pending_gap = true;
}

bool toslink_rxbuf_at_gap(const toslink_rxbuf_t *b)
{
    return b->gap_count > 0 && b->gaps[b->gap_head] == b->tail;
}

size_t toslink_rxbuf_readable(const toslink_rxbuf_t *b)
{
    return b->gap_count > 0 ? b->gaps[b->gap_head] - b->tail : b->head - b->tail;
}

int toslink_rxbuf_read(toslink_rxbuf_t *b, uint8_t *out, size_t len)
{
    if (toslink_rxbuf_at_gap(b)) {
        b->gap_head = (uint8_t)((b->gap_head + 1) % TOSLINK_RXBUF_GAPS);
        b->gap_count--;
        return TOSLINK_RXBUF_GAP;
    }

    const size_t avail = toslink_rxbuf_readable(b);
    const size_t n = len < avail ? len : avail;
    const size_t first = (n < b->size - b->rd) ? n : b->size - b->rd;
    memcpy(out, &b->buf[b->rd], first);
    memcpy(out + first, b->buf, n - first);
    b->rd = (uint32_t)((b->rd + n) % b->size);
    b->tail += (uint32_t)n;
    return (int)n;
}
