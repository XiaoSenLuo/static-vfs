/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal ThreadX stub used ONLY to type-check os/threadx/vfs_os_threadx.c
 * on machines without a real ThreadX kernel. Not installed, never shipped.
 */
#ifndef STUB_TX_API_H
#define STUB_TX_API_H

#include <stdint.h>
#include <stddef.h>

typedef long TX_THREAD;
typedef long TX_TIMER;
typedef struct { void *dummy[8]; } TX_MUTEX;
typedef struct { void *dummy[8]; } TX_SEMAPHORE;

typedef unsigned int UINT;
typedef unsigned long ULONG;
typedef unsigned char UCHAR;
typedef unsigned short USHORT;
typedef char CHAR;
typedef void VOID;

#ifndef TX_NULL
#define TX_NULL ((void *) 0)
#endif
#define TX_SUCCESS 0u
#define TX_WAIT_FOREVER 0xffffffffUL
#define TX_INHERIT 1u
#define TX_INT_DISABLE 1u
#define TX_INT_ENABLE 0u

UINT tx_mutex_create(TX_MUTEX *mutex_ptr, CHAR *name_ptr, UINT inherit);
UINT tx_mutex_get(TX_MUTEX *mutex_ptr, ULONG wait_option);
UINT tx_mutex_put(TX_MUTEX *mutex_ptr);
UINT tx_mutex_delete(TX_MUTEX *mutex_ptr);
UINT tx_semaphore_create(TX_SEMAPHORE *semaphore_ptr, CHAR *name_ptr, ULONG initial_count);
UINT tx_semaphore_get(TX_SEMAPHORE *semaphore_ptr, ULONG wait_option);
UINT tx_semaphore_put(TX_SEMAPHORE *semaphore_ptr);
UINT tx_semaphore_delete(TX_SEMAPHORE *semaphore_ptr);
UINT tx_interrupt_control(UINT interrupt_status);
TX_THREAD *tx_thread_identify(void);

#endif /* STUB_TX_API_H */
