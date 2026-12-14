.global _start

_start:
  xorl %ebp, %ebp
  andl $-16, %esp
  subl $8, %esp
  pushl $0
  pushl $0
  call main
  pushl %eax
  call exit
1: 
  jmp 1b
