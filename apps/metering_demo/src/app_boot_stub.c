/*******************************************************************************
  Boot Stub

  File Name:
    app_boot_stub.c

  Summary:
    Placeholder for the bootloader block (0x01000000 - 0x01007FFF).

  Description:
    Core0 is linked at 0x01008000, but the device always resets from the start
    of flash. Until a real bootloader is programmed there, this minimal vector
    table (initial SP, reset handler) starts Core0 directly; Reset_Handler then
    moves VTOR to the Core0 vector table.

    The linker script places section ".boot_stub" at the bootloader block, or
    discards it when linking with -DBOOTLOADER_PRESENT.
 *******************************************************************************/

#include <stdint.h>

extern uint32_t _stack;
extern void Reset_Handler(void);

const void * const g_boot_stub[2] __attribute__((section(".boot_stub"), used)) =
{
    &_stack,
    (const void *)Reset_Handler
};
