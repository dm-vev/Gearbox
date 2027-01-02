/* Gearbox6 OS - ESP32-S3 World1 Application (.gbx) XIP Linker Script
 *
 * Non-overlapping XIP & PSRAM arena layout for isolated World1 .gbx binaries.
 * Kernel occupies unified MMU entries 0..23 (IROM 0x42000000) and 24..27 (DROM 0x3C180000).
 * World1 layout (zero collision with Kernel):
 *   IROM (XIP):         0x42400000, len 0x080000 (512 KB, MMU entries  64..71)
 *   DROM (XIP):         0x3C480000, len 0x040000 (256 KB, MMU entries  72..75)
 *   WORLD1_RAM (PSRAM): 0x3C800000, len 0x200000 (  2 MB per-app arena inside
 *                       the linear 8 MB PSRAM window 0x3C800000..0x3CFFFFFF,
 *                       MMU entries 128..255)
 */

ENTRY(gbx_world1_entry)

MEMORY
{
  irom0_0_seg (RX) : org = 0x42400000, len = 0x080000
  drom0_0_seg (R)  : org = 0x3C480000, len = 0x040000
  world1_ram  (RW) : org = 0x3C800000, len = 0x200000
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
    *(.got.loc)
    . = ALIGN(16);
    _gbx_rodata_end = ABSOLUTE(.);
  } > drom0_0_seg

  .hash     : { *(.hash) } > drom0_0_seg
  .dynsym   : { *(.dynsym) } > drom0_0_seg
  .dynstr   : { *(.dynstr) } > drom0_0_seg
  .rela.dyn : { *(.rela.dyn .rela.*) } > drom0_0_seg
  .rela.plt : { *(.rela.plt) } > drom0_0_seg

  .gbx.data : ALIGN(16)
  {
    _gbx_data_start = ABSOLUTE(.);
    *(.data.rel.ro.local* .gnu.linkonce.d.rel.ro.local.*)
    *(.data.rel.ro .data.rel.ro.* .gnu.linkonce.d.rel.ro.*)
    *(.got.plt)
    *(.got)
    *(.data .data.* .gnu.linkonce.d.*)
    *(.sdata .sdata.* .sdata2 .sdata2.*)
    . = ALIGN(16);
    _gbx_data_end = ABSOLUTE(.);
  } > world1_ram

  .dynamic : ALIGN(4)
  {
    *(.dynamic)
  } > world1_ram

  .gbx.bss (NOLOAD) : ALIGN(8)
  {
    _gbx_bss_start = ABSOLUTE(.);
    *(.bss .bss.* .gnu.linkonce.b.* COMMON)
    *(.sbss .sbss.*)
    . = ALIGN(8);
    _gbx_bss_end = ABSOLUTE(.);
  } > world1_ram

  .xt.lit  0 : { *(.xt.lit .xt.lit.* .gnu.linkonce.p.*) }
  .xt.insn 0 : { *(.xt.insn .gnu.linkonce.x.*) }
  .xt.prop 0 : { *(.xt.prop .xt.prop.* .gnu.linkonce.prop.*) }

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
