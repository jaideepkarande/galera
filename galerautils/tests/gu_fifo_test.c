// Copyright (C) 2007-2024 Codership Oy <info@codership.com>

// $Id$

#include <check.h>
#include "gu_fifo_test.h"
#include "../src/galerautils.h"

#define FIFO_LENGTH 10000L

START_TEST (gu_fifo_test)
{
    gu_fifo_t* fifo;
    long i;
    long* item;
    long used;

    fifo = gu_fifo_create (0, 1);
    ck_assert(fifo == NULL);

    fifo = gu_fifo_create (1, 0);
    ck_assert(fifo == NULL);

    fifo = gu_fifo_create (1, 1);
    ck_assert(fifo != NULL);
    gu_fifo_close   (fifo);
    mark_point();
    gu_fifo_destroy (fifo);
    mark_point();

    fifo = gu_fifo_create (FIFO_LENGTH, sizeof(i));
    ck_assert(fifo != NULL);
    ck_assert_msg(gu_fifo_length(fifo) == 0,
                  "fifo->used is %ld for an empty FIFO",
                  gu_fifo_length(fifo));

#ifdef PXC
    fail_if (gu_fifo_max_length(fifo) < FIFO_LENGTH);
#endif /* PXC */

    mark_point();
    gu_fifo_clear(fifo); // clear empty fifo
    ck_assert_msg(gu_fifo_length(fifo) == 0,
                  "fifo->used is %ld for a cleared FIFO",
                  gu_fifo_length(fifo));

    // fill FIFO
    for (i = 0; i < FIFO_LENGTH; i++) {
        item = gu_fifo_get_tail (fifo);
        ck_assert_msg(item != NULL, "could not get item %ld", i);
        *item = i;
        gu_fifo_push_tail (fifo);
    }

    used = i;
    ck_assert_msg(gu_fifo_length(fifo) == used, "used is %ld, expected %ld",
                  used, gu_fifo_length(fifo));

    mark_point();
    gu_fifo_clear(fifo); // clear filled fifo
    ck_assert_msg(gu_fifo_length(fifo) == 0,
                  "fifo->used is %ld for a cleared FIFO",
                  gu_fifo_length(fifo));

    // fill FIFO again
    for (i = 0; i < FIFO_LENGTH; i++) {
        item = gu_fifo_get_tail (fifo);
        ck_assert_msg(item != NULL, "could not get item %ld", i);
        *item = i;
        gu_fifo_push_tail (fifo);
    }

    used = i;
    ck_assert_msg(gu_fifo_length(fifo) == used, "used is %ld, expected %zu",
                  used, gu_fifo_length(fifo));

    // test pop
    for (i = 0; i < used; i++) {
        int err;
        item = gu_fifo_get_head (fifo, &err);
        ck_assert_msg(item != NULL, "could not get item %ld", i);
        ck_assert_msg(*item == i, "got %ld, expected %ld", *item, i);
        gu_fifo_pop_head (fifo);
    }

    ck_assert_msg(gu_fifo_length(fifo) == 0,
                  "gu_fifo_length() for empty queue is %ld",
                  gu_fifo_length(fifo));

    gu_fifo_close (fifo);

    int err;
    item = gu_fifo_get_head (fifo, &err);
    ck_assert(item == NULL);
    ck_assert(err  == -ENODATA);

    gu_fifo_destroy (fifo);
}
END_TEST

static gu_mutex_t
sync_mtx = GU_MUTEX_INITIALIZER;

static gu_cond_t
sync_cond = GU_COND_INITIALIZER;

#define ITEM 12345

static void*
cancel_thread (void* arg)
{
    gu_fifo_t* q = arg;

    /* sync with parent */
    gu_mutex_lock (&sync_mtx);
    gu_cond_signal (&sync_cond);
    gu_mutex_unlock (&sync_mtx);

    size_t* item;
    int     err;

    /* try to get from non-empty queue */
    item = gu_fifo_get_head (q, &err);
    ck_assert_msg(NULL == item, "Got item %p: %zu", item, item ? *item : 0);
    ck_assert(-ECANCELED == err);

    /* signal end of the first gu_fifo_get_head() */
    gu_mutex_lock (&sync_mtx);
    gu_cond_signal (&sync_cond);
    /* wait until gets are resumed */
    gu_cond_wait (&sync_cond, &sync_mtx);

    item = gu_fifo_get_head (q, &err);
    ck_assert(NULL != item);
    ck_assert(ITEM == *item);
    gu_fifo_pop_head (q);

    /* signal end of the 2nd gu_fifo_get_head() */
    gu_cond_signal (&sync_cond);
    gu_mutex_unlock (&sync_mtx);

    /* try to get from empty queue (should block) */
    item = gu_fifo_get_head (q, &err);
    ck_assert(NULL == item);
    ck_assert(-ECANCELED == err);

    /* signal end of the 3rd gu_fifo_get_head() */
    gu_mutex_lock (&sync_mtx);
    gu_cond_signal (&sync_cond);
    /* wait until fifo is closed */
    gu_cond_wait (&sync_cond, &sync_mtx);

    item = gu_fifo_get_head (q, &err);
    ck_assert(NULL == item);
    ck_assert(-ECANCELED == err);

    /* signal end of the 4th gu_fifo_get_head() */
    gu_cond_signal (&sync_cond);
    /* wait until fifo is resumed */
    gu_cond_wait (&sync_cond, &sync_mtx);
    gu_mutex_unlock (&sync_mtx);

    item = gu_fifo_get_head (q, &err);
    ck_assert(NULL == item);
    ck_assert(-ENODATA == err);

    return NULL;
}

START_TEST(gu_fifo_cancel_test)
{
    gu_fifo_t* q = gu_fifo_create (FIFO_LENGTH, sizeof(size_t));

    size_t* item = gu_fifo_get_tail (q);
    ck_assert(item != NULL);
    *item = ITEM;
    gu_fifo_push_tail (q);

    gu_mutex_lock (&sync_mtx);

    gu_thread_t thread;
    gu_thread_create (&thread, NULL, cancel_thread, q);

    /* sync with child thread */
    gu_fifo_lock (q);
    gu_cond_wait (&sync_cond, &sync_mtx);

    int err;
    err = gu_fifo_cancel_gets (q);
    ck_assert(0 == err);
    err = gu_fifo_cancel_gets (q);
    ck_assert(-EBADFD == err);

    /* allow the first gu_fifo_get_head() */
    gu_fifo_release (q);
    mark_point();

    /* wait for the first gu_fifo_get_head() to complete */
    gu_cond_wait (&sync_cond, &sync_mtx);
    mark_point();

    err = gu_fifo_resume_gets (q);
    ck_assert(0 == err);
    err = gu_fifo_resume_gets (q);
    ck_assert(-EBADFD == err);

    /* signal that now gets are resumed */
    gu_cond_signal (&sync_cond);
    /* wait for the 2nd gu_fifo_get_head() to complete */
    gu_cond_wait (&sync_cond, &sync_mtx);

    /* wait a bit to make sure 3rd gu_fifo_get_head() is blocked
     * (even if it is not - still should work)*/
    usleep (100000 /* 0.1s */);
    gu_fifo_lock(q);
    err = gu_fifo_cancel_gets (q);
    gu_fifo_release(q);
    ck_assert(0 == err);

    /* wait for the 3rd gu_fifo_get_head() to complete */
    gu_cond_wait (&sync_cond, &sync_mtx);

    gu_fifo_close (q); // closes for puts, but the q still must be canceled

    gu_cond_signal (&sync_cond);
    /* wait for the 4th gu_fifo_get_head() to complete */
    gu_cond_wait (&sync_cond, &sync_mtx);

    gu_fifo_resume_gets (q); // resumes gets

    gu_cond_signal (&sync_cond);
    gu_mutex_unlock (&sync_mtx);

    mark_point();

    gu_thread_join(thread, NULL);

    gu_fifo_destroy(q);
}
END_TEST

#ifdef PXC
/* Test the functionality when a row gets deleted if the head
   reaches the end of a row (we have to ensure that the tail is
   in the same row).
*/
START_TEST(gu_fifo_wrap_around_test)
{
    gu_fifo_t* fifo;
    long i;
    size_t* item;
    long used;

    #define FIFO_WRAP_LENGTH 2048

    fifo = gu_fifo_create (FIFO_WRAP_LENGTH, sizeof(i));
    fail_if (fifo == NULL);
    fail_if (gu_fifo_length(fifo) != 0, "fifo->used is %lu for an empty FIFO",
             gu_fifo_length(fifo));

    /* fill FIFO */
    for (i = 0; i < FIFO_WRAP_LENGTH; i++) {
        item = gu_fifo_get_tail (fifo);
        fail_if (item == NULL, "could not get item %ld", i);
        *item = 0xCCCC;
        gu_fifo_push_tail (fifo);
    }

    used = i;
    fail_if (gu_fifo_length(fifo) != used, "used is %zu, expected %zu", 
             used, gu_fifo_length(fifo));

    /* run through the queue (ensure that we do gu_fifo_pop_head() at the
     * end of a row) */
    for (i = 0; i < FIFO_WRAP_LENGTH*2; i++) {
        int err;
        item = gu_fifo_get_head (fifo, &err);
        fail_if (item == NULL, "could not get item %ld", i);
        fail_if (*item != (ulong)0xCCCC, "got %ld, expected %lx", *item, 0xCCCC);
        gu_fifo_pop_head (fifo);

        item = gu_fifo_get_tail (fifo);
        fail_if (item == NULL, "could not get item %ld", i);
        *item = 0xCCCC;
        gu_fifo_push_tail (fifo);
    }

    /* drain the queue */
    used = gu_fifo_length(fifo);
    for (i = 0; i < used; i++) {
        int err;
        item = gu_fifo_get_head (fifo, &err);
        fail_if (item == NULL, "could not get item %ld", i);
        fail_if (*item != (ulong)0xCCCC, "got %ld, expected %lx", *item, 0xCCCC);
        gu_fifo_pop_head (fifo);
    }

    fail_if (gu_fifo_length(fifo) != 0,
             "gu_fifo_length() for empty queue is %lx",
             gu_fifo_length(fifo));

    gu_fifo_close (fifo);

    int err;
    item = gu_fifo_get_head (fifo, &err);
    fail_if (item != NULL);
    fail_if (err  != -ENODATA);

    gu_fifo_destroy (fifo);

}
END_TEST
/* Helpers for gu_fifo_stats_hold_test */
static void fifo_stats_push (gu_fifo_t* q, size_t val)
{
    size_t* item = gu_fifo_get_tail (q);
    ck_assert(item != NULL);
    *item = val;
    gu_fifo_push_tail (q);
}

/* Takes the head item. With hold == true the item stays counted in the
 * statistics until gu_fifo_held_release(), as gcs_recv() does for a
 * write set. */
static void fifo_stats_pop (gu_fifo_t* q, bool hold)
{
    int err = 0;
    size_t* item = gu_fifo_get_head (q, &err);
    ck_assert(item != NULL);
    ck_assert(0 == err);
    if (hold) gu_fifo_hold_head (q);
    gu_fifo_pop_head (q);
}

static void fifo_stats_check (gu_fifo_t* q, long length, int len, int max,
                              int min, double avg, const char* step)
{
    int    q_len     = -1;
    int    q_len_max = -1;
    int    q_len_min = -1;
    double q_len_avg = -1.0;

    gu_fifo_stats_get (q, &q_len, &q_len_max, &q_len_min, &q_len_avg);

    ck_assert_msg(gu_fifo_length(q) == length,
                  "%s: gu_fifo_length() is %ld, expected %ld",
                  step, gu_fifo_length(q), length);
    ck_assert_msg(q_len == len, "%s: q_len is %d, expected %d",
                  step, q_len, len);
    ck_assert_msg(q_len_max == max, "%s: q_len_max is %d, expected %d",
                  step, q_len_max, max);
    ck_assert_msg(q_len_min == min, "%s: q_len_min is %d, expected %d",
                  step, q_len_min, min);
    ck_assert_msg(q_len_avg == avg, "%s: q_len_avg is %f, expected %f",
                  step, q_len_avg, avg);
}

/* PXC-4752: items taken with gu_fifo_hold_head() stay counted in the
 * statistics (length, max, min, average) until gu_fifo_held_release(),
 * but not in gu_fifo_length(). */
START_TEST(gu_fifo_stats_hold_test)
{
    gu_fifo_t* q = gu_fifo_create (FIFO_LENGTH, sizeof(size_t));
    ck_assert(q != NULL);

    /* 3 items in the queue, none being applied. The average is the queue
     * length seen by each push: (0 + 1 + 2) / 3. */
    fifo_stats_push (q, 1);
    fifo_stats_push (q, 2);
    fifo_stats_push (q, 3);
    fifo_stats_check (q, 3, 3, 3, 0, 1.0, "3 pushed");

    /* Flush with nothing being applied: max and min start from the
     * current length, the average starts again. */
    gu_fifo_stats_flush (q);
    fifo_stats_check (q, 3, 3, 3, 3, 0.0, "flush, 3 queued");

    /* Two items taken and still being applied: they leave
     * gu_fifo_length() but not the statistics, and min does not drop. */
    fifo_stats_pop (q, true);
    fifo_stats_check (q, 2, 3, 3, 3, 0.0, "1 being applied");
    fifo_stats_pop (q, true);
    fifo_stats_check (q, 1, 3, 3, 3, 0.0, "2 being applied");

    /* A push samples queued + being applied (1 + 2 = 3) for the average
     * and raises max to 4. */
    fifo_stats_push (q, 4);
    fifo_stats_check (q, 2, 4, 4, 3, 3.0, "push while 2 being applied");

    /* Each release lowers the length and min. max keeps the highest
     * value. */
    gu_fifo_held_release (q);
    fifo_stats_check (q, 2, 3, 4, 3, 3.0, "1 released");
    gu_fifo_held_release (q);
    fifo_stats_check (q, 2, 2, 4, 2, 3.0, "2 released");

    /* An item taken without a hold (not a write set) leaves the
     * statistics at once. */
    fifo_stats_pop (q, false);
    fifo_stats_check (q, 1, 1, 4, 1, 3.0, "popped without hold");

    /* The last item is being applied when the statistics are flushed:
     * max and min start from 1, not from the empty queue. */
    fifo_stats_pop (q, true);
    fifo_stats_check (q, 0, 1, 4, 1, 3.0, "last item being applied");
    gu_fifo_stats_flush (q);
    fifo_stats_check (q, 0, 1, 1, 1, 0.0, "flush, 1 being applied");

    /* All applied: length and min are 0, max keeps the value it had
     * while the item was being applied. */
    gu_fifo_held_release (q);
    fifo_stats_check (q, 0, 0, 1, 0, 0.0, "all applied");

    /* Flush with nothing left resets max too. */
    gu_fifo_stats_flush (q);
    fifo_stats_check (q, 0, 0, 0, 0, 0.0, "flush, empty");

    gu_fifo_close (q);
    gu_fifo_destroy (q);
}
END_TEST
#endif /* PXC */

Suite *gu_fifo_suite(void)
{
    Suite *s  = suite_create("Galera FIFO functions");
    TCase *tc = tcase_create("gu_fifo");

    suite_add_tcase (s, tc);
    tcase_add_test  (tc, gu_fifo_test);
    tcase_add_test  (tc, gu_fifo_cancel_test);
#ifdef PXC
    tcase_add_test  (tc, gu_fifo_wrap_around_test);
    tcase_add_test  (tc, gu_fifo_stats_hold_test);
#endif /* PXC */
    tcase_set_timeout(tc, 60);

    return s;
}

