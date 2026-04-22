# Minimal C asynchronous runtime based on fibers and IOCP.

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

Single‑threaded concurrency for Windows, which uses [fibers](https://learn.microsoft.com/en-us/windows/win32/procthread/fibers) to switch context and an [I/O completion port](https://learn.microsoft.com/en-us/windows/win32/fileio/i-o-completion-ports).

## Example

```c
#include <Windows.h>
#include <stdio.h>
#include "async.h"

// Coroutine procedure
void task(void *_)
{
    ULONG64 data = (ULONG64)get_data();

    printf("task %llu started\n", data);
    async_sleep(5000);
    printf("task %llu exited\n", data);

    coroutine_return(NULL);
}

int main()
{
    // Initialize the environment.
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
```
