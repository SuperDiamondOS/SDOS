.section .rodata.font,"a"
.global rpi_font
rpi_font:
.incbin "src/static_files/SDOS/FONTS/TEXT.FNT"
.section .note.GNU-stack,"",%progbits
