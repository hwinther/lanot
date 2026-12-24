/* The "sim" board of QEMU: a CPU, memory, and simcalls to the host. It starts at 0x50000000, and memory with -m 8M is at
 * 0x60000000. Exception vectors are where the ESP8266 has them. */
ENTRY(_reset)
MEMORY
{
  rom (rx) : ORIGIN = 0x50000000, LENGTH = 0x1000
  vectors (rx) : ORIGIN = 0x40000000, LENGTH = 0x100
  ram (rwx) : ORIGIN = 0x60000000, LENGTH = 0x7e0000 /* the stack is above */
}
SECTIONS
{
  .reset : { KEEP(*(.reset)) } > rom
  .vectors :
  {
    . = 0x30; KEEP(*(.vector.kernel))
    . = 0x50; KEEP(*(.vector.user))
    . = 0x70; KEEP(*(.vector.double))
  } > vectors
  .text : { *(.literal .literal.* .text .text.* .gnu.linkonce.t* .gnu.linkonce.literal*) } > ram
  .rodata :
  {
    *(.rodata .rodata.* .gnu.linkonce.r*)
    *(.eh_frame .gcc_except_table*)
    . = ALIGN(4);
    constructors_start = .;
    KEEP(*(.init_array .init_array.*))
    KEEP(*(EXCLUDE_FILE(*crtbegin.o *crtend.o) .ctors SORT(.ctors.*)))
    constructors_end = .;
  } > ram
  .data : { *(.data .data.* .gnu.linkonce.d*) } > ram
  .bss : { *(.bss .bss.* COMMON .gnu.linkonce.b*) } > ram
}
