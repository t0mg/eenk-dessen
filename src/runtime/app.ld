/* Flat memory layout for eenk on the dessen RV32IM sandbox.
 *
 * Guest memory [0 .. APP_MEM):
 *   0x00000000: 16-byte DSN1 image header (.header)
 *               .text, .rodata, .init_array, .data  (loaded from app.bin)
 *               .bss                                (zeroed by host dvm_load)
 *   __heap_start .. __heap_end:                     dynamic heap (_sbrk)
 *   __heap_end   .. __mem_size:                     stack (grows down from sp)
 *
 * Desktop runner (dessen host/Session.cpp) allocates 1 MiB (1048576).
 * CrossPoint PSRAM devices allow up to 4 MiB (4194304).
 */
MEMORY {
  ram (rwx) : ORIGIN = 0, LENGTH = DEFINED(APP_MEM) ? APP_MEM : 1M
}

ENTRY(_start)

SECTIONS {
  .text : {
    KEEP(*(.header))
    *(.text._start)
    *(.text .text.*)
    . = ALIGN(4);
  } > ram

  .rodata : {
    *(.rodata .rodata.* .srodata .srodata.*)
    . = ALIGN(4);
    __preinit_array_start = .;
    KEEP(*(.preinit_array*))
    __preinit_array_end = .;
    __init_array_start = .;
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    __init_array_end = .;
    . = ALIGN(4);
  } > ram

  .data : {
    *(.data .data.* .sdata .sdata.*)
    . = ALIGN(4);
  } > ram

  .bss (NOLOAD) : {
    __bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(16);
    __bss_end = .;
  } > ram

  __mem_size = LENGTH(ram);
  __stack_size = DEFINED(APP_STACK) ? APP_STACK : 32K;
  __heap_start = __bss_end;
  __heap_end = __mem_size - __stack_size;

  ASSERT(__heap_start + 64K <= __heap_end, "Not enough heap room inside APP_MEM")

  /DISCARD/ : {
    *(.eh_frame*)
    *(.gcc_except_table*)
    *(.comment)
    *(.riscv.attributes)
    *(.note.*)
  }
}
