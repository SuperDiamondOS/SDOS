.syntax unified
.arm
.section .text.header,"ax"
.global _start
_start:
.ascii "KLIB"
.short 2,3
.macro export id,name,func
.short \id,0
.word \func-_start
1: .asciz "\name"
.space 24-(.-1b)
.endm
export 1,textdisp_api,textdisp_api
export 2,textdisp_probe,textdisp_probe
export 3,textdisp_present,textdisp_present
