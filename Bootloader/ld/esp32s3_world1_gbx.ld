/* Gearbox6 OS - ESP32-S3 World1 Application (.gbx) XIP Linker Script
 *
 * Non-overlapping XIP & PSRAM arena layout for isolated World1 .gbx binaries:
 *   IROM (XIP Flash):   0x42180000, len 0x080000 (512 KB, MMU pages 24..31)
 *   DROM (XIP Flash):   0x3C1C0000, len 0x040000 (256 KB, MMU pages 28..31)
 *   WORLD1_RAM (PSRAM): 0x3C200000, len 0x200000 (  2 MB per-app arena)
 */

ENTRY(gbx_app_main)

MEMORY
{
  irom0_0_seg (RX) : org = 0x42180000, len = 0x080000
  drom0_0_seg (R)  : org = 0x3C1C0000, len = 0x040000
  world1_ram  (RW) : org = 0x3C200000, len = 0x200000
}

SECTIONS
{
  .gbx.text : ALIGN(16)
  {
    _gbx_text_start = ABSOLUTE(.);
    *(.literal .literal.* .text .text.* .stub .gnu.warning .gnu.linkonce.literal.* .gnu.linkonce.t.*)
    . = ALIGN(16);
    _gbx_text_end = ABSOLUTE(.);
  } > irom0_0_seg

  .gbx.rodata : ALIGN(16)
  {
    _gbx_rodata_start = ABSOLUTE(.);
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    *(.srodata .srodata.*)
    . = ALIGN(16);
    _gbx_rodata_end = ABSOLUTE(.);
  } > drom0_0_seg

  .gbx.data : ALIGN(16)
  {
    _gbx_data_start = ABSOLUTE(.);
    *(.data .data.* .gnu.linkonce.d.*)
    *(.sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(16);
    _gbx_data_end = ABSOLUTE(.);
  } > world1_ram

  .gbx.bss (NOLOAD) : ALIGN(8)
  {
    _gbx_bss_start = ABSOLUTE(.);
    *(.bss .bss.* .gnu.linkonce.b.* COMMON)
    *(.sbss .sbss.*)
    . = ALIGN(8);
    _gbx_bss_end = ABSOLUTE(.);
  } > world1_ram

  /DISCARD/ :
  {
    *(.eh_frame .eh_frame_hdr)
    *(.comment)
    *(.note.*)
  }
}

ASSERT((_gbx_text_end - _gbx_text_start) <= 0x080000, "World1 IROM overflow (> 512 KB)")
ASSERT((_gbx_rodata_end - _gbx_rodata_start) <= 0x040000, "World1 DROM overflow (> 256 KB)")
ASSERT((_gbx_bss_end - _gbx_data_start) <= 0x200000, "World1 PSRAM arena overflow (> 2 MB)")
