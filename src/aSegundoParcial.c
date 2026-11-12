#include "types.h"
#include "mmu.h"
#include "mmu.c"
#include "defines.h"
#include "colors.h"
#include "i386.h"
#include "kassert.h"
#include "gdt.h"
#include "idt.h"
#include "isr.h"
#include "pic.h"
#include "tss.h"
#include "sched.h"
#include "tasks.h"
#include "task_defines.h"
#include "shared.h"
#include "screen.h"
#include "keyboard_input.h"
#include "tasks.c"

typedef uint8_t task_id;

#define DIRECCION     0xBE0BE000
    
// Ejercicio 1 