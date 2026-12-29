#include <stddef.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

void *memset(void *dst, int c, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t val = (uint8_t)c;
    while (n > 0U)
    {
        *d++ = val;
        n--;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n > 0U)
    {
        *d++ = *s++;
        n--;
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;

    if (d == s || n == 0U)
    {
        return dst;
    }

    if (d < s)
    {
        while (n > 0U)
        {
            *d++ = *s++;
            n--;
        }
    }
    else
    {
        d += n;
        s += n;
        while (n > 0U)
        {
            *--d = *--s;
            n--;
        }
    }
    return dst;
}

size_t strlen(const char *s)
{
    size_t len = 0U;
    while (s[len] != '\0')
    {
        len++;
    }
    return len;
}

#if ( configCHECK_FOR_STACK_OVERFLOW > 0 )
__attribute__((weak)) void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    (void)pcTaskName;

    taskDISABLE_INTERRUPTS();
    for (;;)
    {
    }
}
#endif

#if ( configUSE_MALLOC_FAILED_HOOK == 1 )
__attribute__((weak)) void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    for (;;)
    {
    }
}
#endif
