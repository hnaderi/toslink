#include <string.h>
#include "toslink_rxbuf.h"
#include "unity.h"

static toslink_rxbuf_t s_b;
static uint8_t s_storage[16];

void setUp(void)
{
    toslink_rxbuf_init(&s_b, s_storage, sizeof(s_storage));
}

void tearDown(void) {}

static void push(const char *s, bool gap)
{
    TEST_ASSERT_TRUE(toslink_rxbuf_push(&s_b, (const uint8_t *)s, strlen(s), gap));
}

/* Reads up to len bytes and checks they equal want. */
static void expect_read(size_t len, const char *want)
{
    uint8_t out[32];
    const int n = toslink_rxbuf_read(&s_b, out, len);
    TEST_ASSERT_EQUAL_INT((int)strlen(want), n);
    if (n > 0) {
        TEST_ASSERT_EQUAL_MEMORY(want, out, (size_t)n);
    }
}

static void expect_gap(void)
{
    uint8_t out[1];
    TEST_ASSERT_TRUE(toslink_rxbuf_at_gap(&s_b));
    TEST_ASSERT_EQUAL_INT(TOSLINK_RXBUF_GAP, toslink_rxbuf_read(&s_b, out, sizeof(out)));
}

static void test_empty_reads_nothing(void)
{
    expect_read(4, "");
    TEST_ASSERT_EQUAL_size_t(0, toslink_rxbuf_readable(&s_b));
}

static void test_reads_concatenate_frames_and_wrap(void)
{
    push("0123456789", false);
    expect_read(6, "012345");
    push("abcdefghij", false); /* wraps around the end of storage */
    TEST_ASSERT_EQUAL_size_t(14, toslink_rxbuf_readable(&s_b));
    expect_read(32, "6789abcdefghij");
}

static void test_read_stops_at_gap_then_reports_it_once(void)
{
    push("abc", false);
    push("de", true);
    TEST_ASSERT_EQUAL_size_t(3, toslink_rxbuf_readable(&s_b));
    expect_read(10, "abc");
    expect_gap();
    expect_read(10, "de");
    expect_read(10, "");
}

static void test_gap_before_any_data(void)
{
    push("x", true);
    TEST_ASSERT_EQUAL_size_t(0, toslink_rxbuf_readable(&s_b));
    expect_gap();
    expect_read(4, "x");
}

static void test_overflow_drops_frame_and_marks_gap_before_next(void)
{
    push("0123456789AB", false);
    TEST_ASSERT_FALSE(toslink_rxbuf_push(&s_b, (const uint8_t *)"lost!", 5, false));
    expect_read(32, "0123456789AB");
    push("ok", false);
    expect_gap();
    expect_read(4, "ok");
}

static void test_mark_gap_applies_to_next_push(void)
{
    push("ab", false);
    toslink_rxbuf_mark_gap(&s_b);
    expect_read(4, "ab");
    TEST_ASSERT_FALSE(toslink_rxbuf_at_gap(&s_b)); /* nothing arrived after the gap yet */
    push("cd", false);
    expect_gap();
    expect_read(4, "cd");
}

static void test_gaps_at_the_same_position_are_one_gap(void)
{
    toslink_rxbuf_mark_gap(&s_b);
    push("a", true);
    expect_gap();
    expect_read(4, "a");
    TEST_ASSERT_FALSE(toslink_rxbuf_at_gap(&s_b));
}

static void test_full_gap_table_drops_data_until_read(void)
{
    for (int i = 0; i < TOSLINK_RXBUF_GAPS; i++) {
        push("g", true);
    }
    TEST_ASSERT_FALSE(toslink_rxbuf_push(&s_b, (const uint8_t *)"h", 1, true));

    for (int i = 0; i < TOSLINK_RXBUF_GAPS; i++) {
        expect_gap();
        expect_read(4, "g");
    }
    push("i", false); /* the dropped frame left a pending gap */
    expect_gap();
    expect_read(4, "i");
}

static void test_partial_reads(void)
{
    push("abcdef", false);
    expect_read(2, "ab");
    expect_read(2, "cd");
    expect_read(9, "ef");
}

static void test_position_counters_wrap(void)
{
    static uint8_t odd[13]; /* not a divisor of 2^32, so offsets must not be derived from the counters */
    toslink_rxbuf_init(&s_b, odd, sizeof(odd));
    s_b.head = s_b.tail = UINT32_MAX - 2;
    push("abcdefghij", false);
    expect_read(4, "abcd");
    push("klmnop", false); /* 12 of 13 bytes unread, spanning the counter wrap */
    push("q", true);
    expect_read(32, "efghijklmnop");
    expect_gap();
    expect_read(32, "q");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_empty_reads_nothing);
    RUN_TEST(test_reads_concatenate_frames_and_wrap);
    RUN_TEST(test_read_stops_at_gap_then_reports_it_once);
    RUN_TEST(test_gap_before_any_data);
    RUN_TEST(test_overflow_drops_frame_and_marks_gap_before_next);
    RUN_TEST(test_mark_gap_applies_to_next_push);
    RUN_TEST(test_gaps_at_the_same_position_are_one_gap);
    RUN_TEST(test_full_gap_table_drops_data_until_read);
    RUN_TEST(test_partial_reads);
    RUN_TEST(test_position_counters_wrap);
    return UNITY_END();
}
