global context_switch ;context_switch(uint32_t **old->esp, uint32_t *new->esp)

context_switch: 
  mov eax, [esp + 4] ; &old->esp
  mov edx, [esp + 8] ; new->esp
  push ebp
  push ebx
  push esi
  push edi
  mov [eax], esp ; put the new stack address (after these pushs) into old->esp
  mov esp, ebx
  pop edi
  pop esi
  pop ebx
  pop ebp
  ret

