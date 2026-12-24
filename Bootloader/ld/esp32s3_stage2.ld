/* Gearbox6 OS - ESP32-S3 Stage-2 Bare-Metal Bootloader Linker Script
 *
 * Non-overlapping physical DIRAM regions reserved exclusively for Stage-2:
 *   DRAM: 0x3FCD8000 .. 0x3FCDA000 ( 8 KB, stack top 0x3FCDA000)
 *   IRAM: 0x403CA000 .. 0x403DC000 (72 KB, phys alias 0x3FCDA000 .. 0x3FCEC000)
 * Total Flash image budget: < 64 KB (0x10000) in partition `bootloader` (0x000000).
 */

INCLUDE "esp32s3_rom_symbols.ld"

ENTRY(call_start_cpu0)

MEMORY
{
  iram0_seg (RX) : org = 0x403CA000, len = 0x012000
  dram0_seg (RW) : org = 0x3FCD8000, len = 0x002000
}

SECTIONS
{
  .iram0.text :
  {
    _iram_start = ABSOLUTE(.);
    *(.entry.text)
    *(.iram1 .iram1.*)
    *(.iram0.literal .iram0.text .iram0.text.*)
    *(.literal .literal.* .text .text.*)
    *(.stub .gnu.warning .gnu.linkonce.literal.* .gnu.linkonce.t.*)
    . = ALIGN(16);
    _iram_end = ABSOLUTE(.);
  } > iram0_seg

  .dram0.data :
  {
    _data_start = ABSOLUTE(.);
    *(.data .data.* .gnu.linkonce.d.*)
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    *(.sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(4);
    _init_array_start = ABSOLUTE(.);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
    KEEP(*(.init_array .ctors))
    _init_array_end = ABSOLUTE(.);
    . = ALIGN(16);
    _data_end = ABSOLUTE(.);
  } > dram0_seg

  .dram0.bss (NOLOAD) :
  {
    . = ALIGN(8);
    _bss_start = ABSOLUTE(.);
    *(.bss .bss.* .gnu.linkonce.b.* COMMON)
    *(.sbss .sbss.*)
    . = ALIGN(8);
    _bss_end = ABSOLUTE(.);
  } > dram0_seg

  _stack_top = 0x3FCDA000;

  /DISCARD/ :
  {
    *(.eh_frame .eh_frame_hdr)
    *(.comment)
    *(.note.*)
  }
}

ASSERT((_iram_end - _iram_start) <= 0x012000, "Stage-2 IRAM overflow (> 72 KB)")
ASSERT((_bss_end - _data_start) <= 0x002000, "Stage-2 DRAM overflow (> 8 KB)")
ASSERT(_bss_end <= 0x3FCDA000, "Stage-2 DRAM overlaps IRAM physical DIRAM")
