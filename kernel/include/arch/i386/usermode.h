#ifndef _ARCH_I386_USERMODE_H
#define _ARCH_I386_USERMODE_H

#include <stdint.h>

extern void enter_usermode(uint32_t eip, uint32_t user_esp);

#endif
