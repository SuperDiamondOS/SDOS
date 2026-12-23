/* Programs built on the C library for SDOS (vendor/musl), x86_64.
   Like module64.ld, plus constructors, thread-local data and the bounds of
   the writable memory that fork() saves. postlink.py finishes the file. */
ENTRY(_start)
SECTIONS {
 . = 0;
 .text : { *(.text.entry) *(.text .text.* .gnu.linkonce.t.*) KEEP(*(.init)) KEEP(*(.fini)) }
 .rodata : ALIGN(4096) { *(.rodata .rodata.* .gnu.linkonce.r.*) }
 /* Never empty: posix.c has tls_anchor. */
 .tdata : ALIGN(64) { __tls_start = .; KEEP(*(.tdata .tdata.*)) __tls_data_end = .; }
 .tbss : { *(.tbss .tbss.* .tcommon) . = ALIGN(64); }
 /* In a section, so that the loader relocates it. */
 .tlsend (__tls_start + ((SIZEOF(.tbss) ? ADDR(.tbss) + SIZEOF(.tbss) - ADDR(.tdata) : SIZEOF(.tdata)) + 63 & ~63)) (NOLOAD) : { __tls_end = .; . += 1; }
 .data : ALIGN(4096) {
  __data_start = .;
  *(.data.rel.ro .data.rel.ro.* .data .data.* .gnu.linkonce.d.*)
  . = ALIGN(8);
  PROVIDE_HIDDEN(__preinit_array_start = .); KEEP(*(.preinit_array)) PROVIDE_HIDDEN(__preinit_array_end = .);
  PROVIDE_HIDDEN(__init_array_start = .); KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*))) KEEP(*(.init_array .ctors)) PROVIDE_HIDDEN(__init_array_end = .);
  PROVIDE_HIDDEN(__fini_array_start = .); KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*))) KEEP(*(.fini_array .dtors)) PROVIDE_HIDDEN(__fini_array_end = .);
 }
 .got : { *(.got .got.plt) }
 .bss (NOLOAD) : ALIGN(4096) { __bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(16); __bss_end = .; }
 ASSERT(. < 0x40000000, "program exceeds the 1 GiB loader limit")
 /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) *(.gnu.build.attributes*) }
}
