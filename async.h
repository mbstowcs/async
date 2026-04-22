/**
 * @file async.h
 * @brief Minimal asynchronous event loop using Windows Fibers and IOCP.
 *
 * This module provides cooperative multitasking via fibers, a work-stealing
 * deque for ready tasks, and integration with the Windows I/O completion port
 * for async I/O and timers. The API is inspired by Python's asyncio but
 * implemented in plain C with Win32 fibers.
 */

#pragma once

#include <Windows.h>
#include "deque.h"

/* -------------------------------------------------------------------------
 * Constants
 * ------------------------------------------------------------------------- */

/** Special completion key posted to the IOCP when the ready queue is non‑empty. */
#define LOOP_TASK_READY ((ULONG_PTR)0)

/** Completion key used to signal the event loop to shut down. */
#define LOOP_SHUTDOWN ((ULONG_PTR)-1)

/* -------------------------------------------------------------------------
 * Generator (fiber wrapper) structure
 * ------------------------------------------------------------------------- */

/**
 * @struct GENERATOR
 * @brief  Wrapper around a Win32 fiber that can yield values to its caller.
 *
 * Each fiber runs a user‑provided routine and may suspend itself with yield().
 * The generator stores the caller's fiber, the last yielded value, and user data.
 */
typedef struct {
    LPVOID routine;         /**< Handle of the fiber executing the coroutine. */
    LPVOID caller;          /**< Fiber that invoked next() on this generator. */
    void *yield_value;      /**< Value last passed to yield(). */
    void *data;             /**< User‑defined context passed at creation. */
    BOOL finished;          /**< Cancellation flag. If TRUE, the coroutine must
                                 immediately release resources and return without
                                 further processing when resumed. */
} GENERATOR;

/* -------------------------------------------------------------------------
 * Coroutine status codes (returned by yield_status)
 * ------------------------------------------------------------------------- */

/**
 * @enum CORO_STATUS_CODE
 * @brief  Signals from a coroutine to the event loop about its state.
 *
 * - CORO_RETURNED_DATA:   coroutine has finished and produced a result.
 * - CORO_CONTINUE_LATER:  coroutine voluntarily yields, should be re‑queued.
 * - CORO_PAUSE:           coroutine is waiting for an external event (I/O, timer).
 */
typedef enum {
    CORO_RETURNED_DATA   = (BYTE)1,
    CORO_CONTINUE_LATER  = (BYTE)2,
    CORO_PAUSE           = (BYTE)4
} CORO_STATUS_CODE;

/* -------------------------------------------------------------------------
 * Event loop (scheduler) structure
 * ------------------------------------------------------------------------- */

/**
 * @struct LOOP
 * @brief  Event loop holding the IOCP, ready queue, and global coroutine list.
 */
typedef struct {
    PDEQUE ready;           /**< Double‑ended queue of coroutines ready to run. */
    PDEQUE coroutines;      /**< List of all alive coroutines (for cancellation). */
    HANDLE completion_port; /**< I/O completion port for async operations. */
    BOOL running;           /**< TRUE while the loop is allowed to iterate.
                                 @warning Do NOT modify this field manually.
                                 It is managed exclusively by loop_run() and
                                 loop_destroy(). Setting it to FALSE externally
                                 will cause the loop to exit abruptly without
                                 cleaning up active coroutines, leading to
                                 resource leaks and undefined behavior. */
} LOOP, *PLOOP;

/* -------------------------------------------------------------------------
 * Coroutine status packet (passed via yield)
 * ------------------------------------------------------------------------- */

/**
 * @struct CORO_STATUS
 * @brief  Packet yielded by a coroutine to communicate its status and optional data.
 */
typedef struct {
    void *data;                  /**< Associated data (e.g., result for CORO_RETURNED_DATA). */
    CORO_STATUS_CODE status_code;/**< The status code. */
} CORO_STATUS, *PCORO_STATUS;

/* -------------------------------------------------------------------------
 * Coroutine object
 * ------------------------------------------------------------------------- */

/**
 * @struct COROUTINE
 * @brief  Represents a single asynchronous task.
 *
 * Contains the fiber (generator), a link in the global coroutine list,
 * a reference to the owning event loop, and the final result.
 */
typedef struct {
    GENERATOR generator;        /**< Fiber wrapper. */
    PDEQUE_NODE position;       /**< Node in loop->coroutines, if any. */
    PLOOP loop;                 /**< Owning event loop. */
    void *result;               /**< Final return value (from CORO_RETURNED_DATA). */
} COROUTINE, *PCOROUTINE;

/* -------------------------------------------------------------------------
 * Initialisation
 * ------------------------------------------------------------------------- */

/**
 * @brief Initialises the fiber environment for the calling thread.
 *
 * Must be called once per thread before any other fiber API is used.
 * Converts the current thread to a fiber.
 */
void async_init_environment()
{
    ConvertThreadToFiber(NULL);
}

/* -------------------------------------------------------------------------
 * Coroutine management
 * ------------------------------------------------------------------------- */

/**
 * @brief Creates a new coroutine.
 *
 * @param routine Fiber entry point (LPFIBER_START_ROUTINE).
 * @param data    User data passed to the routine (accessible via get_data()).
 * @return        Pointer to the newly allocated COROUTINE.
 *
 * The fiber is created suspended. It will start executing when next() is called.
 */
PCOROUTINE create_coroutine(LPFIBER_START_ROUTINE routine, void *data)
{
    PCOROUTINE result = malloc(sizeof(COROUTINE));

    result->generator.caller = GetCurrentFiber();
    result->generator.yield_value = NULL;
    result->generator.data = data;
    result->generator.finished = FALSE;
    result->generator.routine = CreateFiber(0, routine, result);

    result->position = NULL;
    result->result = NULL;
    result->loop = NULL;

    return result;
}

/**
 * @brief Destroys a coroutine and releases its resources.
 *
 * If the coroutine is still in the global list, it is removed.
 * The fiber is deleted.
 *
 * @warning This function must **NOT** be called on a coroutine that is
 *          currently executing (i.e., its fiber is active). It should
 *          only be invoked after the coroutine has returned
 *          (CORO_RETURNED_DATA) or from cancellation logic that ensures
 *          the fiber is no longer running (e.g., after resuming it with
 *          next() inside cancel_coroutine).
 *
 * @warning The coroutine must **NOT** have any outstanding asynchronous
 *          I/O operations (e.g., OVERLAPPED structures still pending in
 *          the IOCP). Destroying a coroutine with active I/O may cause:
 *          - Memory leaks (OVERLAPPED and associated buffers are never freed).
 *          - Undefined behavior when the operation later completes and
 *            attempts to access freed memory.
 *          Always cancel I/O (e.g., with CancelIoEx) and wait for the
 *          completion packet before destroying the coroutine.
 *
 * @param coroutine Coroutine to destroy.
 */
void destroy_coroutine(PCOROUTINE coroutine)
{
    if (coroutine->position)
        deque_remove_element(coroutine->loop->coroutines, coroutine->position);

    DeleteFiber(coroutine->generator.routine);

    free(coroutine);
}

/**
 * @brief Returns the COROUTINE pointer of the currently executing fiber.
 *
 * @return Pointer to the current coroutine.
 */
PCOROUTINE get_current_coroutine()
{
    return GetFiberData();
}

/**
 * @brief Returns the user data associated with the current coroutine.
 *
 * @return The data pointer passed to create_coroutine().
 */
void *get_data()
{
    PCOROUTINE current_routine = get_current_coroutine();

    return current_routine->generator.data;
}

/* -------------------------------------------------------------------------
 * Fiber switching primitives
 * ------------------------------------------------------------------------- */

/**
 * @brief Suspends the current coroutine and passes a value back to its caller.
 *
 * The caller is the fiber that invoked next() on this coroutine.
 *
 * @param value Value to return as the result of the corresponding next() call.
 */
void yield(void *value)
{
    PCOROUTINE coroutine = get_current_coroutine();
    coroutine->generator.yield_value = value;

    SwitchToFiber(coroutine->generator.caller);
}

/**
 * @brief Yields a CORO_STATUS packet to the event loop.
 *
 * This is the low‑level primitive used to implement coroutine_return(),
 * coroutine_pause(), and coroutine_continue_later().
 *
 * @param data        Optional data (e.g., result value).
 * @param status_code One of CORO_RETURNED_DATA, CORO_CONTINUE_LATER, CORO_PAUSE.
 */
void yield_status(void *data, CORO_STATUS_CODE status_code)
{
    PCORO_STATUS result = malloc(sizeof(CORO_STATUS));

    result->data = data;
    result->status_code = status_code;

    yield(result);

    free(result);
}

/**
 * @brief Signals that the coroutine has finished and returns a result.
 *
 * This will cause the event loop to destroy the coroutine.
 *
 * @param data Result value to be stored in coroutine->result.
 */
void coroutine_return(void *data)
{
    yield_status(data, CORO_RETURNED_DATA);
}

/**
 * @brief Suspends the coroutine until an external event (I/O, timer) resumes it.
 *
 * The coroutine is removed from the ready queue and must be re‑queued
 * by a completion packet (e.g., from TimerCallback or IOCP).
 */
void coroutine_pause()
{
    yield_status(NULL, CORO_PAUSE);
}

/**
 * @brief Voluntarily yields the CPU, putting the coroutine at the back of the ready queue.
 */
void coroutine_continue_later()
{
    yield_status(NULL, CORO_CONTINUE_LATER);
}

/**
 * @brief Resumes a coroutine and returns the value it yielded.
 *
 * @param coroutine Coroutine to resume.
 * @return          The value passed to yield() inside the coroutine.
 */
void *next(PCOROUTINE coroutine)
{
    SwitchToFiber(coroutine->generator.routine);

    return coroutine->generator.yield_value;
}

/* -------------------------------------------------------------------------
 * Cancellation
 * ------------------------------------------------------------------------- */

/**
 * @brief Cancels a coroutine and destroys it.
 *
 * If the coroutine is currently suspended (has a position in loop->coroutines),
 * it is resumed with next() so that it can run its cleanup path (if any) before
 * destruction.
 *
 * @param coroutine Coroutine to cancel.
 * @return          Always NULL.
 */
PCOROUTINE cancel_coroutine(PCOROUTINE coroutine)
{
    if (coroutine->position)
    {
        coroutine->generator.finished = TRUE;
        next(coroutine);
    }

    destroy_coroutine(coroutine);
}

/**
 * @brief Checks whether a coroutine has been marked as cancelled.
 *
 * @param coroutine Coroutine to check.
 * @return          TRUE if the coroutine has been cancelled (finished == TRUE).
 *
 * @note A coroutine that sees finished == TRUE after a yield should perform
 *       cleanup and return promptly.
 */
inline BOOL is_coroutine_finished(PCOROUTINE coroutine)
{
    return coroutine->generator.finished;
}

/* -------------------------------------------------------------------------
 * Event loop management
 * ------------------------------------------------------------------------- */

/**
 * @brief Creates a new event loop.
 *
 * @return Pointer to the newly allocated LOOP structure.
 */
PLOOP loop_create()
{
    PLOOP loop = malloc(sizeof(LOOP));

    loop->completion_port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    loop->ready = deque_create(loop->completion_port);
    loop->coroutines = deque_create(NULL);
    loop->running = FALSE;

    return loop;
}

/**
 * @brief Destroys an event loop and all associated resources.
 *
 * If the loop is still running, it is gracefully shut down:
 * - Posts a LOOP_SHUTDOWN message to the IOCP.
 * - Cancels and destroys all remaining coroutines.
 * - Closes the completion port and deques.
 *
 * @param loop Loop to destroy.
 */
void loop_destroy(PLOOP loop)
{
    if (loop->running)
    {
        PostQueuedCompletionStatus(loop->completion_port, 0, LOOP_SHUTDOWN, NULL);

        while (!deque_is_empty(loop->coroutines))
        {
            PCOROUTINE coroutine = deque_pop_front(loop->coroutines);
            cancel_coroutine(coroutine);
        }
    }

    CloseHandle(loop->completion_port);
    deque_destroy(loop->coroutines);
    deque_destroy(loop->ready);
}

/**
 * @brief Runs the event loop.
 *
 * The loop processes ready coroutines and waits for I/O completion events.
 *
 * @param loop               Event loop to run.
 * @param run_until_complete If FALSE, the loop runs indefinitely until
 *                           loop_destroy() is called (which sets loop->running
 *                           to FALSE and performs graceful shutdown). If TRUE,
 *                           the loop automatically terminates when there are no
 *                           remaining coroutines (i.e., loop->coroutines
 *                           becomes empty).
 *
 * @warning Do not attempt to stop the loop by manually setting loop->running
 *          to FALSE. Always use loop_destroy() to ensure all coroutines are
 *          properly cancelled and resources are freed.
 */
void loop_run(PLOOP loop, BOOL run_until_complete)
{
    loop->running = TRUE;

    while (loop->running && (!run_until_complete || !deque_is_empty(loop->coroutines)))
    {
        LPOVERLAPPED result;
        DWORD bytes_transfered;
        ULONG_PTR completion_key;

        GetQueuedCompletionStatus(loop->completion_port, &bytes_transfered, &completion_key, &result, INFINITE);

        if (completion_key == LOOP_TASK_READY)
        {
            /* Process all coroutines that are currently ready. */
            while (loop->ready->tail != NULL)
            {
                PCOROUTINE coroutine = deque_pop_front(loop->ready);

                PCORO_STATUS coro_status = next(coroutine);

                switch (coro_status->status_code) {
                    case CORO_CONTINUE_LATER:
                        deque_push_back(loop->ready, coroutine, TRUE);
                        break;

                    case CORO_RETURNED_DATA:
                        destroy_coroutine(coroutine);
                        break;

                    case CORO_PAUSE:
                        /* Coroutine is waiting for an external event; do not re-queue. */
                        break;
                }
            }
        }
        else if (completion_key == LOOP_SHUTDOWN)
            break;
        else
        {
            /* A custom completion key carries the coroutine to wake up. */
            PCOROUTINE coroutine = (PCOROUTINE)completion_key;

            deque_push_back(loop->ready, coroutine, TRUE);
        }
    }

    loop->running = FALSE;
}

/**
 * @brief Adds a task (coroutine) to the event loop.
 *
 * The coroutine is placed in the global list and the ready queue.
 *
 * @param loop      Event loop.
 * @param coroutine Coroutine to schedule.
 * @return          TRUE on success.
 */
BOOL loop_add_task(PLOOP loop, PCOROUTINE coroutine)
{
    coroutine->loop = loop;
    coroutine->position = deque_push_front(loop->coroutines, coroutine, FALSE);
    deque_push_back(loop->ready, coroutine, TRUE);

    return TRUE;
}

/* -------------------------------------------------------------------------
 * Timer support (via thread pool)
 * ------------------------------------------------------------------------- */

/**
 * @brief Callback for thread‑pool timers.
 *
 * Posts a completion packet to the IOCP of the coroutine's owning loop.
 * The completion key is the coroutine itself.
 *
 * @param instance Callback instance (unused).
 * @param param    The PCOROUTINE that scheduled the timer.
 * @param timer    The timer object (unused).
 */
void CALLBACK _TimerCallback (PTP_CALLBACK_INSTANCE instance, PVOID param, PTP_TIMER timer)
{
    PostQueuedCompletionStatus(((PCOROUTINE)param)->loop->completion_port, 0, (ULONG_PTR)param, NULL);
}

/**
 * @brief Asynchronously sleeps for the specified number of milliseconds.
 *
 * The current coroutine is paused and will be resumed after the delay
 * via a thread‑pool timer.
 *
 * @param milliseconds Duration to sleep (positive).
 */
void async_sleep(INT64 milliseconds)
{
    INT64 nanoseconds100 = -milliseconds*10000;
    FILETIME filetime = *((FILETIME*)(&nanoseconds100));

    PCOROUTINE current_coroutine = get_current_coroutine();
    PTP_TIMER timer = CreateThreadpoolTimer(_TimerCallback, current_coroutine, NULL);
    SetThreadpoolTimer(timer, &filetime, 0, 0);

    coroutine_pause();

    CloseThreadpoolTimer(timer);
}