// hardfault_k4_low.c -- L-3: the default pico-sdk HardFault handler spins with GPIO6 (K4 gate)
// wherever it was. Override it (the SDK's isr_hardfault is a weak symbol) to drive GPIO6 low first
// via a raw SIO GPIO_OUT_CLR write (SIO_BASE 0xd0000000 + 0x18), then spin; the hardware watchdog
// resets the part. Raw register write on purpose: no SDK/FreeRTOS call is safe in a fault handler.
// Checked by test/check_saftyfw_k4_low_on_fault.ps1.
#include <stdint.h>

void isr_hardfault(void)
{
    *(volatile uint32_t *)0xd0000018u = (1u << 6);
    for (;;) {
    }
}
