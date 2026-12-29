/* Augment the normal nRF52840 layout for the two-protocol BLE bootloader.
 * The application owns all of SRAM when running. Its peer-data SVC, faults
 * and their callees must therefore remain executable directly from flash.
 */
INCLUDE nrf52840_layout.ld
/* Hybrid staging adds two working pages on QSPI profiles. Keep the
 * expanded code above BSS and below the stack on all profiles. */
MEMORY { RAM_CODE (rx) : ORIGIN = 0x20019000, LENGTH = 0x10000 }

SECTIONS {
  .flash_entry ORIGIN(FLASH) : {
    KEEP(*(.isr_vector))
    *(.text.otafix_reset .text.*Handler .text.*Handler.*)
    *(.text.dfu_ble_peer_data_set* .text.crc16_compute*)
    *(.text.packed_boot_* .text.otafix_watchdog_feed* .text.otafix_crc32_update*)
    *(.text.mem* .text.__aeabi*)
    *libg_nano.a:*(.text*)
    *libc_nano.a:*(.text*)
    *libgcc.a:*(.text*)
    *(.text)
  } > FLASH

  .ram_code : {
    __ram_code_start = .;
    /* The tracker snapshot inflater runs only after Upkr has expanded and
     * verified this code, so it can be packed with the other functions. */
    *(.text.*)
    /* Display glyphs and status labels are only used after unpacking. */
    *(.rodata.font8* .rodata.dfu_wait_labels* .rodata.dfu_status_labels*)
    /* USB tables and GhostFAT metadata are used only after startup. */
    *(.rodata._usbd_driver* .rodata.string_desc_arr*)
    *(.rodata.BootBlock* .rodata.compactFiles* .rodata.infoUf2File* .rodata.indexFile*)
    . = ALIGN(4);
    __ram_code_end = .;
  } > RAM_CODE
}
INCLUDE nrf_common.ld

SECTIONS {
  /* Keep a real ELF load segment for the packed bytes. The packer replaces
   * its contents without moving the other flash records. */
  .packed_image ALIGN(LOADADDR(.data) + SIZEOF(.data), 4) : {
    __packed_start = .;
    FILL(0xFFFFFFFF)
    BYTE(0xFF)
    . = ABSOLUTE(ORIGIN(FLASH) + LENGTH(FLASH));
  } > FLASH
  __packed_limit = ORIGIN(FLASH) + LENGTH(FLASH);
  ASSERT(__HeapLimit <= __ram_code_start && __ram_code_end <= __StackLimit,
         "packed code overlaps bootloader working RAM or stack")
}
