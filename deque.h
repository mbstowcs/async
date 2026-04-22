/**
 * @file deque.h
 * @brief Thread-safe double-ended queue with optional IOCP notification.
 *
 * This module provides a generic double-ended queue (deque) protected by a
 * critical section. When the queue transitions from empty to non‑empty, an
 * optional completion packet can be posted to an I/O completion port. This
 * allows an event loop sleeping on GetQueuedCompletionStatus() to be woken
 * up when new work arrives.
 */

#pragma once

#include <Windows.h>
#include <stdlib.h>

/* -------------------------------------------------------------------------
 * Deque node structure
 * ------------------------------------------------------------------------- */

/**
 * @struct _DEQUE_NODE
 * @brief  A single node in the double‑ended queue.
 *
 * The queue is implemented as a doubly linked list. The head pointer references
 * the front (oldest) element, and the tail pointer references the back (newest)
 * element. The prev pointer of a node points toward the back of the queue; the
 * next pointer points toward the front.
 */
typedef struct _DEQUE_NODE {
    void *element;              /**< Pointer to the stored element. */
    struct _DEQUE_NODE *prev;   /**< Previous node (closer to the back). */
    struct _DEQUE_NODE *next;   /**< Next node (closer to the front). */
} DEQUE_NODE, *PDEQUE_NODE;

/* -------------------------------------------------------------------------
 * Deque structure
 * ------------------------------------------------------------------------- */

/**
 * @struct DEQUE
 * @brief  A thread‑safe double‑ended queue.
 *
 * All operations are protected by a critical section. An optional I/O
 * completion port can be associated; when the queue transitions from empty
 * to non‑empty and the notify parameter is TRUE, a completion packet with
 * key 0 is posted to wake an event loop.
 */
typedef struct DEQUE {
    PDEQUE_NODE tail;           /**< Back of the queue (last element). */
    PDEQUE_NODE head;           /**< Front of the queue (first element). */
    CRITICAL_SECTION lock_cs;   /**< Critical section protecting all accesses. */
    HANDLE completion_port;     /**< Optional IOCP handle for wake‑up notifications. */
} DEQUE, *PDEQUE;

/* -------------------------------------------------------------------------
 * Core operations
 * ------------------------------------------------------------------------- */

/**
 * @brief Creates a new double‑ended queue.
 *
 * @param completion_port Optional handle to an I/O completion port. If non‑NULL,
 *                        PostQueuedCompletionStatus() will be called when the
 *                        queue becomes non‑empty and the notify parameter is TRUE.
 * @return                Pointer to the newly allocated DEQUE.
 */
PDEQUE deque_create(HANDLE completion_port)
{
    PDEQUE result = calloc(1, sizeof(DEQUE));

    result->completion_port = completion_port;
    InitializeCriticalSection(&(result->lock_cs));

    return result;
}

/**
 * @brief Inserts an element at the front of the deque.
 *
 * @param deque   Target deque.
 * @param element Pointer to the element to insert.
 * @param notify  If TRUE and the queue was empty before insertion, a completion
 *                packet (key = 0) is posted to the associated IOCP.
 * @return        Pointer to the newly created node. Can be used later with
 *                deque_remove_element().
 */
PDEQUE_NODE deque_push_front(PDEQUE deque, void *element, BOOL notify)
{
    EnterCriticalSection(&(deque->lock_cs));

    PDEQUE_NODE new_node = malloc(sizeof(DEQUE_NODE));

    new_node->element = element;
    new_node->prev = deque->head;
    new_node->next = NULL;

    if (deque->head)
        deque->head->next = new_node;
    if (deque->tail == NULL)
    {
        if (notify)
            PostQueuedCompletionStatus(deque->completion_port, 0, 0, NULL);
        deque->tail = new_node;
    }

    deque->head = new_node;

    LeaveCriticalSection(&(deque->lock_cs));

    return new_node;
}

/**
 * @brief Inserts an element at the back of the deque.
 *
 * @param deque   Target deque.
 * @param element Pointer to the element to insert.
 * @param notify  If TRUE and the queue was empty before insertion, a completion
 *                packet (key = 0) is posted to the associated IOCP.
 * @return        Pointer to the newly created node. Can be used later with
 *                deque_remove_element().
 */
PDEQUE_NODE deque_push_back(PDEQUE deque, void *element, BOOL notify)
{
    EnterCriticalSection(&(deque->lock_cs));

    PDEQUE_NODE new_node = malloc(sizeof(DEQUE_NODE));

    new_node->element = element;
    new_node->prev = NULL;
    new_node->next = deque->tail;

    if (deque->tail)
        deque->tail->prev = new_node;
    if (deque->head == NULL)
    {
        if (notify)
            PostQueuedCompletionStatus(deque->completion_port, 0, 0, NULL);
        deque->head = new_node;
    }

    deque->tail = new_node;

    LeaveCriticalSection(&(deque->lock_cs));

    return new_node;
}

/**
 * @brief Removes and returns the element at the front of the deque.
 *
 * @param deque Target deque.
 * @return      Pointer to the element, or NULL if the deque is empty.
 *
 * @note The caller is responsible for freeing the element data if necessary.
 */
void *deque_pop_front(PDEQUE deque)
{
    EnterCriticalSection(&(deque->lock_cs));

    if (deque->head == NULL) {
        LeaveCriticalSection(&(deque->lock_cs));
        return NULL;
    }

    PDEQUE_NODE head = deque->head;
    void *result = head->element;

    deque->head = head->prev;
    if (deque->head == NULL)
        deque->tail = NULL;
    free(head);

    LeaveCriticalSection(&(deque->lock_cs));

    return result;
}

/**
 * @brief Removes and returns the element at the back of the deque.
 *
 * @param deque Target deque.
 * @return      Pointer to the element, or NULL if the deque is empty.
 *
 * @note The caller is responsible for freeing the element data if necessary.
 */
void *deque_pop_back(PDEQUE deque)
{
    EnterCriticalSection(&(deque->lock_cs));

    if (deque->tail == NULL) {
        LeaveCriticalSection(&(deque->lock_cs));
        return NULL;
    }

    PDEQUE_NODE tail = deque->tail;
    void *result = tail->element;

    deque->tail = tail->next;
    if (deque->tail == NULL)
        deque->head = NULL;
    free(tail);

    LeaveCriticalSection(&(deque->lock_cs));

    return result;
}

/**
 * @brief Removes a specific node from the deque.
 *
 * The node must currently be present in the deque. After removal the node is
 * freed; the element data is not freed.
 *
 * @param deque   Deque from which to remove.
 * @param element Node pointer returned by deque_push_front() or deque_push_back().
 *
 * @warning The behaviour is undefined if @p element is not a node in @p deque.
 */
void deque_remove_element(PDEQUE deque, PDEQUE_NODE element)
{
    EnterCriticalSection(&(deque->lock_cs));

    if (element->next)
        element->next->prev = element->prev;
    else
        deque->head = element->prev;
    if (element->prev)
        element->prev->next = element->next;
    else
        deque->tail = element->next;

    free(element);

    LeaveCriticalSection(&(deque->lock_cs));
}

/**
 * @brief Checks whether the deque is empty.
 *
 * @param deque Deque to check.
 * @return      TRUE if the deque contains no elements, FALSE otherwise.
 */
BOOL deque_is_empty(PDEQUE deque)
{
    return deque->head == NULL;
}

/**
 * @brief Destroys the deque and frees all remaining nodes.
 *
 * The critical section is deleted. All elements still in the queue are removed,
 * but the element data itself is not freed; the caller is responsible for
 * managing element lifetimes.
 *
 * @param deque Deque to destroy.
 */
void deque_destroy(PDEQUE deque)
{
    EnterCriticalSection(&(deque->lock_cs));
    DeleteCriticalSection(&(deque->lock_cs));

    while (deque->head)
        deque_pop_front(deque);

    free(deque);
}