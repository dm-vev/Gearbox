/* Gearbox6 OS - ESP32-S3 Kernel Slot A/B Image Linker Script
 *
 * Flash Partitions `kernel_a` (0x020000) / `kernel_b` (0x220000), 2 MB each.
 * Non-overlapping DIRAM & MMU entries (separate from Stage-2 0x403CA000 / 0x3FCD8000):
 *   IROM (XIP Flash): 0x42000020, len 1.5 MB (MMU entries 0..23)
 *   DROM (XIP Flash): 0x3C180020, len 512 KB (MMU entries 24..31)
 *   IRAM (.iram1):    0x40378000, len  64 KB (phys alias 0x3FC88000..0x3FC97FFF)
 *   DRAM (.data/.bss):0x3FC98000, len 256 KB (stack top 0x3FCD8000)
 */

INCLUDE "esp32s3_rom_symbols.ld"
INCLUDE "esp32s3_rom_wifi_phy.ld"

ENTRY(call_start_cpu0)
PROVIDE(gbx_image_version = 1);
EXTERN(gbx_xtensa_vector_table)

MEMORY
{
  drom0_0_seg (R)  : org = 0x3C180020, len = 0x080000
  irom0_0_seg (RX) : org = 0x42000020, len = 0x180000
  iram0_0_seg (RX) : org = 0x40378000, len = 0x010000
  dram0_0_seg (RW) : org = 0x3FC98000, len = 0x040000
}

SECTIONS
{
  .flash.rodata : ALIGN(16)
  {
    _rodata_start = ABSOLUTE(.);
    /* GBXV + release code, covered by the firmware payload digest. */
    LONG(0x56584247)
    LONG(gbx_image_version)
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    *(.srodata .srodata.*)
    *(.rodata_wlog_error .rodata_wlog_error.*)
    *(.rodata_wlog_warning .rodata_wlog_warning.*)
    *(.rodata_wlog_info .rodata_wlog_info.*)
    *(.rodata_wlog_debug .rodata_wlog_debug.*)
    *(.rodata_wlog_verbose .rodata_wlog_verbose.*)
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
    *(.wifirxiram .wifirxiram.* .wifislpiram .wifislpiram.* .wifislprxiram .wifislprxiram.* .wifiorslpiram .wifiorslpiram.* .wifiextrairam .wifiextrairam.*)
    . = ALIGN(16);
    _irom_end = ABSOLUTE(.);
  } > irom0_0_seg

  .iram0.text : ALIGN(1024)
  {
    _iram_start = ABSOLUTE(.);
    KEEP(*(.iram0.vectors .iram0.vectors.*))
    *(.entry.text)
    *(.iram1 .iram1.*)
    *(.iram0.literal .iram0.text .iram0.text.*)
    *(.wifi0iram .wifi0iram.*)
    *(.coexiram .coexiram.*)
    . = ALIGN(16);
    _iram_end = ABSOLUTE(.);
  } > iram0_0_seg

  .dram0.data : ALIGN(16)
  {
    _data_start = ABSOLUTE(.);
    *(.data .data.* .gnu.linkonce.d.*)
    *(.sdata .sdata.* .sdata2 .sdata2.*)
    *(.dram1 .dram1.*)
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

  /* Lower 16 KiB of the 32 KiB reservation backs four ISR-preemptible tasks. */
  _worker_stack_bottom = 0x3FCD0000;
  _core0_stack_bottom = _worker_stack_bottom + 0x4000;
  _stack_top = 0x3FCD8000;
  _psram_sys_start = 0x3C800000;
  _psram_app_start = 0x3C900000;
  _psram_end = 0x3D000000;

  /DISCARD/ :
  {
    *(.eh_frame .eh_frame_hdr)
    *(.comment)
    *(.note.*)
  }
}

ASSERT((_rodata_end - _rodata_start) <= 0x080000, "Kernel DROM overflow (> 512 KB)")
ASSERT((_irom_end - _irom_start) <= 0x180000, "Kernel IROM overflow (> 1.5 MB)")
ASSERT((_iram_end - _iram_start) <= 0x010000, "Kernel IRAM overflow (> 64 KB)")
ASSERT((_bss_end - _data_start) <= 0x040000, "Kernel DRAM overflow (> 256 KB)")
ASSERT(SIZEOF(.dram0.data) + SIZEOF(.dram0.bss) <= 163840, "Static DRAM exceeds 160 KiB")
ASSERT(_bss_end <= _worker_stack_bottom, "Kernel DRAM overlaps worker stacks")
