OUTPUT_ARCH("riscv")
ENTRY(start)

PHDRS
{
  text    PT_LOAD    FLAGS(5);  /* R + X */
  data    PT_LOAD    FLAGS(6);  /* R + W */
  dynamic PT_DYNAMIC FLAGS(6);  /* R + W (or R) */
  /* interp PT_INTERP FLAGS(4); */  /* R only: 必要なら */
}

SECTIONS
{
  . = 0x0;

  .text : {
    *(.text .text.*)
  } :text

  .rodata : {
    . = ALIGN(16);
    *(.srodata .srodata.*)
    . = ALIGN(16);
    *(.rodata .rodata.*)
  } :text

  .eh_frame : {
    *(.eh_frame)
    *(.eh_frame.*)
  } :text

  . = ALIGN(0x1000);
  .data : {
    . = ALIGN(16);
    *(.sdata .sdata.*)
    . = ALIGN(16);
    *(.data .data.*)
  } :data

  /* ★ここが重要：.dynamic を :data と :dynamic の両方に紐付ける */
  .dynamic : {
    *(.dynamic)
  } :data :dynamic

  .got : { *(.got .got.*) } :data
  .got.plt : { *(.got.plt) } :data

  .bss : {
    . = ALIGN(16);
    *(.sbss .sbss.*)
    . = ALIGN(16);
    *(.bss .bss.*)
    *(COMMON)
  } :data

  PROVIDE(end = .);

  /DISCARD/ : {
    *(.comment)
    *(.riscv.attributes)
    *(.note .note.*)
  }
}