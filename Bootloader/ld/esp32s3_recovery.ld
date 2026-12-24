/* Gearbox6 OS - ESP32-S3 Standalone Recovery & Fastboot Linker Script
 *
 * Flash Partition `recovery`: offset 0x420000, size 1 MB (0x100000).
 * Non-overlapping DIRAM & MMU entries (separate from Stage-2 0x403CA000 / 0x3FCD8000):
 *   IROM (XIP Flash): 0x42000020, len 512 KB (MMU entries 0..7)
 *   DROM (XIP Flash): 0x3C080020, len 256 KB (MMU entries 8..11)
 *   IRAM (.iram1):    0x40378000, len  32 KB (phys alias 0x3FC88000..0x3FC90000)
 *   DRAM (.data/.bss):0x3FC90000, len 320 KB (stack top 0x3FCE0000)
 */

INCLUDE "esp32s3_rom_symbols.ld"

ENTRY(call_start_cpu0)

MEMORY
{
  drom0_0_seg (R)  : org = 0x3C080020, len = 0x040000
  irom0_0_seg (RX) : org = 0x42000020, len = 0x080000
  iram0_0_seg (RX) : org = 0x40378000, len = 0x008000
  dram0_0_seg (RW) : org = 0x3FC90000, len = 0x050000
}

SECTIONS
{
  .flash.rodata : ALIGN(16)
  {
    _rodata_start = ABSOLUTE(.);
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    *(.srodata .srodata.*)
    . = ALIGN(4);
    _init_array_start = ABSOLUTE(.);
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
    KEEP(*(.init_array .ctors))
    _init_array_end = ABSOLUTE(.);
    . = ALIGN(16);
    _rodata_end = ABSOLUTE(.);
  } > drom0_0_seg

  .flash.text : ALIGN(16)
  {
    _irom_start = ABSOLUTE(.);
    *(.literal .literal.* .text .text.* .stub .gnu.warning .gnu.linkonce.literal.* .gnu.linkonce.t.*)
    . = ALIGN(16);
    _irom_end = ABSOLUTE(.);
  } > irom0_0_seg

  .iram0.text : ALIGN(16)
  {
    _iram_start = ABSOLUTE(.);
    *(.entry.text)
    *(.iram1 .iram1.*)
    *(.iram0.literal .iram0.text .iram0.text.*)
    . = ALIGN(16);
    _iram_end = ABSOLUTE(.);
  } > iram0_0_seg

  .dram0.data : ALIGN(16)
  {
    _data_start = ABSOLUTE(.);
    *(.data .data.* .gnu.linkonce.d.*)
    *(.sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(16);
    _data_end = ABSOLUTE(.);
  } > dram0_0_seg

  .dram0.bss (NOLOAD) : ALIGN(8)
  {
    _bss_start = ABSOLUTE(.);
    *(.bss .bss.* .gnu.linkonce.b.* COMMON)
    *(.sbss .sbss.*)
    . = ALIGN(8);
    _bss_end = ABSOLUTE(.);
  } > dram0_0_seg

  _stack_top = 0x3FCE0000;

  /DISCARD/ :
  {
    *(.eh_frame .eh_frame_hdr)
    *(.comment)
    *(.note.*)
  }
}

ASSERT((_rodata_end - _rodata_start) <= 0x040000, "Recovery DROM overflow (> 256 KB)")
ASSERT((_irom_end - _irom_start) <= 0x080000, "Recovery IROM overflow (> 512 KB)")
ASSERT((_iram_end - _iram_start) <= 0x008000, "Recovery IRAM overflow (> 32 KB)")
ASSERT((_bss_end - _data_start) <= 0x050000, "Recovery DRAM overflow (> 320 KB)")
