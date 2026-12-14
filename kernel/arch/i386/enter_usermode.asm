global enter_usermode            ; void enter_usermode(uint32_t eip, uint32_t user_esp)
enter_usermode:
  cli
  mov eax, [esp + 4]
  mov ecx, [esp + 8]
  mov dx, 0x23
  mov ds, dx
  mov es, dx
  mov fs, dx
  mov gs, dx
  push 0x23                    ; ss
  push ecx                     ; esp
  pushf
  pop edx
  or edx, 0x200                ; IF=1
  push edx                     ; eflags
  push 0x1B                    ; cs
  push eax                     ; eip
  iret
