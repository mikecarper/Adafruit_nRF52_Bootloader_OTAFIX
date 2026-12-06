/* Packed startup masks these peripheral interrupts until the RAM code has
 * been expanded and CRC-checked. Move their implementations with their
 * callees. Faults and the SVC used by the running application stay in flash.
 */
#ifndef OTAFIX_PACKED_RUNTIME_IRQS_H
#define OTAFIX_PACKED_RUNTIME_IRQS_H
#ifndef __ASSEMBLER__
#define OTAFIX_RUNTIME_IRQ(name) \
  void name(void) __attribute__((section(".text.otafix_runtime_" #name "_entry")))
OTAFIX_RUNTIME_IRQ(USBD_IRQHandler);
OTAFIX_RUNTIME_IRQ(POWER_CLOCK_IRQHandler);
OTAFIX_RUNTIME_IRQ(SysTick_Handler);
OTAFIX_RUNTIME_IRQ(SWI0_EGU0_IRQHandler);
OTAFIX_RUNTIME_IRQ(SWI2_EGU2_IRQHandler);
OTAFIX_RUNTIME_IRQ(RTC1_IRQHandler);
#undef OTAFIX_RUNTIME_IRQ

// This runs only after CRC verification. Keep it out of the flash decompressor.
void SystemInit(void) __attribute__((noinline));
#endif
#endif
