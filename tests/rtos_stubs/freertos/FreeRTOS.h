/*
 * SPDX-FileCopyrightText: 2026 static-vfs contributors
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Minimal FreeRTOS stub used ONLY to type-check os/freertos/vfs_os_freertos.c
 * on machines without a real FreeRTOS kernel. Not installed, never shipped.
 */
#ifndef STUB_FREERTOS_H
#define STUB_FREERTOS_H

#include <stdint.h>
#include <stddef.h>

typedef int32_t BaseType_t;
typedef uint32_t TickType_t;
typedef uint32_t UBaseType_t;

#define pdTRUE       ((BaseType_t) 1)
#define pdFALSE      ((BaseType_t) 0)
#define portMAX_DELAY ((TickType_t) 0xffffffffUL)
#define portTICK_PERIOD_MS 1u

#define configSUPPORT_STATIC_ALLOCATION 1

typedef struct { void *dummy[8]; } StaticSemaphore_t;

typedef struct { void *dummy[8]; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED { 0 }

typedef void *SemaphoreHandle_t;

/* Kernel API used by vfs_os_freertos.c */
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *pxSemaphoreBuffer);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t *pxSemaphoreBuffer);
BaseType_t xSemaphoreTake(SemaphoreHandle_t xSemaphore, TickType_t xTicksToWait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t xSemaphore);
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t xSemaphore, BaseType_t *pxHigherPriorityTaskWoken);
void vSemaphoreDelete(SemaphoreHandle_t xSemaphore);

#define taskENTER_CRITICAL(mux)  stub_port_enter_critical(mux)
#define taskEXIT_CRITICAL(mux)   stub_port_exit_critical(mux)
void stub_port_enter_critical(portMUX_TYPE *mux);
void stub_port_exit_critical(portMUX_TYPE *mux);

BaseType_t xPortCanYield(void);

#define portYIELD_FROM_ISR(x) stub_port_yield_from_isr(x)
void stub_port_yield_from_isr(BaseType_t x);

#endif /* STUB_FREERTOS_H */
