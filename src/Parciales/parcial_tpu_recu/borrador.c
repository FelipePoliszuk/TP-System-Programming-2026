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

#define BUF_ENT_FIS     0xFAC000
#define BUF_SAL_FIS     0xFAC10000

#define BUF_ENT_VIR     0x50000000
#define BUF_SAL_VIR     0x60000000



    
// Ejercicio 1 (10 puntos):

task_id idx_TPU_owner;

void make_task_TPU_owner(task_id new_owner){

    idx_TPU_owner = new_owner;  


    mmu_map_page(rcr3(), BUF_SAL_VIR, BUF_SAL_FIS, MMU_P | MMU_U);        // Mapeo el buffer de salida para solo lectura
    

    mapear_rango(rcr3(), BUF_ENT_VIR, BUF_ENT_FIS, 64 * 1024, MMU_P | MMU_U | MMU_W);      // Mapeo como write tambien para que pueda escribir
}

void mapear_rango(uint32_t cr3, vaddr_t virt_inicio, paddr_t fis_inicio, uint32_t tam, uint32_t attr) {
    for (uint32_t off = 0; off < tam; off += PAGE_SIZE) {
        mmu_map_page(cr3, virt_inicio + off, fis_inicio + off, attr);
    }
}

// Un valor adecuado para "char* virt_buf_entrada" puede ser un valor afuera de los primeros 4mb por el identity mapping
// del kernel. Este valor puede ser 0x60000000

// Ejercicio 2 (20 puntos)

// 1) make_task_TPU_owner se llama por primera vez en el momento en el que la primera tarea intenta escribir en el buffer. En
// ese momento ocurre un Page Fault. Dentro de la rutina de atención del PF se llamará a la función make_task_TPU_owner.


// ;; Rutina de atención de Page Fault
// ;; -------------------------------------------------------------------------- ;;
// global _isr14

// _isr14:
//     ; Estamos en un page fault.
//       pushad

//       mov eax, cr2              ; dirección virtual que causó el fault
//       push eax
//       call page_fault_handler   ; bool page_fault_handler(vaddr_t virt)
//       add esp, 4

//       test al, al
//       jnz .fin                  ; true -> era el área on-demand o buff entrada, ya se mapeó

//     .ring0_exception:
//     ; Acá solo deberíamos llegar si ocurrió un page fault fuera del area compartida.
//       call kernel_exception
//       jmp $

//     .fin:
//       popad
//       add esp, 4                ; error code
//       iret


bool page_fault_handler(vaddr_t virt) {
  print("Atendiendo page fault...", 0, 0, C_FG_WHITE | C_BG_BLACK);

  // Chequeemos si el acceso fue dentro del area on-demand
  // En caso de que si, mapear la pagina
  if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
      virt <= ON_DEMAND_MEM_END_VIRTUAL) {
    mmu_map_page(rcr3(), virt, ON_DEMAND_MEM_START_PHYSICAL,
                 MMU_P | MMU_U | MMU_W);
    return true;
  }

  // Agrego caso para TPU
  if (virt >= BUF_ENT_VIR &&
      virt < BUF_ENT_VIR + (64 * 1024)){

        if (idx_TPU_owner == 0){        // Si la TPU no esta en uso entonces te doy acceso.
            make_task_TPU_owner(current_task);
            return true;
        }
        }
  
  return false;
}

// 2) Este llamado lo realiza el cpu al generarse el page fault.


// Ejercicio 3 (20 puntos)

// Para implementar esta syscall debemos primero agregar la entrada en la idt.
// Es de nivel 3 debido a que queremos que sea llamada por los nps (tareas de nivel 3).

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // syscall "stop"
  // ...

}

// Luego implementamos la rutina de atención en el archivo isr.asm. Esta syscall es
// de tipo bloqueante. Es decir la tarea que la llamo queda pausada y se continua 
// con la proxima tarea.

// ;; Rutina de atención de syscall stop
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

//     call stop_handler                ; llamo al handler en C

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá


void stop_handler(){
    
    // Aviso a TPU que comience a procesar
    outb(0x1E0, 0xAA);

    // La tarea queda a la espera
    sched_disable_task(current_task);
}


// Ejercicio 4 (15 puntos)

void free_TPU(){

    // Libero el buffer de entrada

    task_id dueño = idx_TPU_owner;
    task_t* tarea_dueño = &tasks[dueño];

    // Desmapeo el buffer de entrada al dueño
    mmu_unmap_page(tarea_dueño->cr3, BUF_ENT_VIR);   

    // Libero el uso de la TPU
    idx_TPU_owner = 0;
}


// Ejercicio 5 (10 puntos)

// Para implementar la interrupción agregamos la entrada idt de nivel 0 ya que es una 
// interrupción externa. En este caso el vector de IRQ3 del PIC2 es el 43 (PIC2 = 40 + n).


void idt_init() {
  // ...
  IDT_ENTRY0(43);     // _isr43
  // ...

}

// Luego implementamos la rutina de atención en el archivo isr.asm también. En este caso 
// la rutina es no bloqueante, es decir, una vez terminada la rutina se vuelve a la 
// tarea interrumpida.

// ;; Rutina de atención de IRQ3
// ;; -------------------------------------------------------------------------- ;;
// global _isr43
// _isr43:

//     pushad                           ; guarda el contexto de la tarea interrumpida

//     call pic_finish2                 ; Le decimos al PIC que vamos a atender

//     call int_handler                 ; llama al handler en C

//     popad                            ; restaura el contexto de la tarea interrumpida
//     iret                             ; vuelve a la tarea interrumpida


void int_handler(){

    // Libero el uso de la TPU y el buffer de entrada
    free_TPU();

    task_id dueño = idx_TPU_owner;

    // Habilito la tarea que estaba pausada
    sched_enable_task(dueño);
}

// El rol principal de esta rutina ademas de liberar el uso de la tpu y el buffer de entrada
// es habilitar la tarea dueña que estaba pausada. Si no la habilitasemos en esta interrupción
// quedaría pasuada por siempre.


// Ejercicio 6 (15 puntos)




// Ejercicio 7 (10 puntos)

// El acceso al buffer de entrada es exclusivo gracias a que:


// Las tareas tienen acceso al buffer de salida gracias a que se lo mapea en la función make_task_TPU_owner

// Para que todas las tareas tengan su mapa de decisiones en la direccion virtual 0x0C0FE000 hay que mapearlo en 
// cada tarea a una fisica distinta. Para que lo lean y no lo escriban debe ser sin permisos de escritura. 