// -----------------------------------------------------------------------------
// sleep_example.c
//
// Minimal example demonstrating the async fiber library with timers.
// Creates three coroutines, each sleeps 5 seconds asynchronously, then exits.
// The event loop runs until all coroutines finish and then cleans up.
//
// Expected output:
//   task 1 started
//   task 2 started
//   task 3 started
//   (5 second pause)
//   task 1 exited  (order may vary)
//   task 2 exited
//   task 3 exited
// -----------------------------------------------------------------------------

#include <Windows.h>
#include <stdio.h>
#include "async.h"

// Coroutine entry point.
// The parameter is unused; user data is retrieved via get_data().
void task(void *_)
{
    ULONG64 data = (ULONG64)get_data();

    printf("task %llu started\n", data);

    // Non‑blocking sleep; the event loop can run other coroutines.
    async_sleep(5000);

    printf("task %llu exited\n", data);

    // Signal that the coroutine has finished.
    coroutine_return(NULL);
}

int main()
{
    // Convert the main thread to a fiber (required before any coroutine work).
    async_init_environment();

    // Create three coroutines with IDs 1, 2, and 3.
    PCOROUTINE task1 = create_coroutine(task, (void*)1);
    PCOROUTINE task2 = create_coroutine(task, (void*)2);
    PCOROUTINE task3 = create_coroutine(task, (void*)3);

    // Create the event loop and schedule the coroutines.
    PLOOP loop = loop_create();
    loop_add_task(loop, task1);
    loop_add_task(loop, task2);
    loop_add_task(loop, task3);

    // Run the loop until all coroutines have finished.
    loop_run(loop, TRUE);

    // Clean up.
    loop_destroy(loop);

    return 0;
}