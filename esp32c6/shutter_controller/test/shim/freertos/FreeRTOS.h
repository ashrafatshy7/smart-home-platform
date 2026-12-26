#pragma once
// Only the names: the host tests use JobGate, not the queue around it.
typedef void* QueueHandle_t;
typedef void* SemaphoreHandle_t;
inline void vSemaphoreDelete(SemaphoreHandle_t) {}
