/* Yuna rev 4.3 — STM32H743ZIT6: 2 MB flash, DTCM 128K, AXI SRAM 512K (D1), SRAM1-3 288K (D2), SRAM4 64K (D3).
   .data/.bss go to AXI SRAM: every DMA on this board (SDMMC1 IDMA, SAI DMA1, SPI) can reach it,
   and SDMMC1's IDMA cannot reach D2 (spike lesson). Stack and .noinit live in DTCM (CPU-only). */
ENTRY(Reset_Handler)
MEMORY {
  FLASH  (rx)  : ORIGIN = 0x08000000, LENGTH = 896K   /* v0.9.0: sectors 0-6 of a bank; sector 7 = settings, bank 2 = the update slot */
  DTCM   (xrw) : ORIGIN = 0x20000000, LENGTH = 128K
  AXI    (xrw) : ORIGIN = 0x24000000, LENGTH = 512K
  SRAMD2 (xrw) : ORIGIN = 0x30000000, LENGTH = 288K
  SRAMD3 (xrw) : ORIGIN = 0x38000000, LENGTH = 64K
}
_estack = ORIGIN(DTCM) + LENGTH(DTCM);
_Min_Heap_Size = 0x2000;
_Min_Stack_Size = 0x4000;
SECTIONS {
  .isr_vector : { . = ALIGN(4); KEEP(*(.isr_vector)) . = ALIGN(4); } > FLASH
  .text : { . = ALIGN(4); *(.text) *(.text*) *(.glue_7) *(.glue_7t) *(.eh_frame) KEEP(*(.init)) KEEP(*(.fini)) . = ALIGN(4); _etext = .; } > FLASH
  .rodata : { . = ALIGN(4); *(.rodata) *(.rodata*) . = ALIGN(4); } > FLASH
  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > FLASH
  .ARM : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } > FLASH
  .preinit_array : { PROVIDE_HIDDEN(__preinit_array_start = .); KEEP(*(.preinit_array*)) PROVIDE_HIDDEN(__preinit_array_end = .); } > FLASH
  .init_array : { PROVIDE_HIDDEN(__init_array_start = .); KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array*)) PROVIDE_HIDDEN(__init_array_end = .); } > FLASH
  .fini_array : { PROVIDE_HIDDEN(__fini_array_start = .); KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array*)) PROVIDE_HIDDEN(__fini_array_end = .); } > FLASH
  _sidata = LOADADDR(.data);
  .data : { . = ALIGN(4); _sdata = .; *(.data) *(.data*) . = ALIGN(4); _edata = .; } > AXI AT> FLASH
  .bss (NOLOAD) : { . = ALIGN(4); _sbss = .; __bss_start__ = _sbss; *(.bss) *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; __bss_end__ = _ebss; } > AXI
  ._user_heap (NOLOAD) : { . = ALIGN(8); PROVIDE(end = .); PROVIDE(_end = .); . = . + _Min_Heap_Size; . = ALIGN(8); } > AXI
  .noinit (NOLOAD) : { . = ALIGN(4); *(.noinit) *(.noinit*) . = ALIGN(4); } > DTCM
  ._user_stack (NOLOAD) : { . = ALIGN(8); . = . + _Min_Stack_Size; . = ALIGN(8); } > DTCM
  .sram_d2 (NOLOAD) : { . = ALIGN(32); *(.sram_d2) *(.sram_d2*) . = ALIGN(32); } > SRAMD2
  /DISCARD/ : { libc.a(*) libm.a(*) libgcc.a(*) }
  .ARM.attributes 0 : { *(.ARM.attributes) }
}
