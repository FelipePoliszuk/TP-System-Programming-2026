#include "../../types.h"
#include "../../mmu.h"
#include "../../mmu.c"
#include "../../defines.h"
#include "../../colors.h"
#include "../../i386.h"
#include "../../kassert.h"
#include "../../gdt.h"
#include "../../idt.h"
#include "../../isr.h"
#include "../../pic.h"
#include "../../tss.h"
#include "../../sched.h"
#include "../../tasks.h"
#include "../../task_defines.h"
#include "../../shared.h"
#include "../../screen.h"
#include "../../keyboard_input.h"
#include "../../tasks.c"


typedef uint8_t task_id; 

// Primer ejercicio

// a) 

// Primero para implementar la syscall swap debemos agregar la entrada en la idt. Esta será de nivel 3 debido a que
// queremos que sea llamada por tareas de nivel 3. 

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // swap
  // ...

}

// Luego debemos implementar la rutina de atención en el archivo isr.asm. Esta será de tipo bloqueante por lo que
// plantea la consigna, es decir, luego de su llamado, si la tarea no realiza el intercambio, se pausa.

  // ;; Rutina de atención de swap
  // ;; -------------------------------------------------------------------------- ;;
  // global _isr_90
  // _isr_90:

  //     call save_current_task_context    ; Guardo el contexto de la tarea que la llamó

  // ;Asumo que el parametro llega por ebx
  //     push ebx                          ; ebx = id

  //     call swap_handler                 ; llamo al handler de swap en C

  //     add esp, 4                        ; saco el parametro de la pila

  //     test al, al
  //     jz .salto

  //     jmp switch_to_usermode           ; Vuelvo a la misma tarea

  //  .salto:
  //     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
  //     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá

// Para implementar este ejercicio necesito agregar dentro del struct task_t
// un campo para llevar registro de con quien quiere swapear cada tarea.

// typedef struct {
//   // ...

//   // Agrego campo para el parcial swap
// 	task_id quiere_swapear_con;             // -1 si no quiere swapear con nadie
// 	bool pedido_now;                        // true = la intención vino de swap_now (dura una ronda)
//   // ...

// } task_t;

#define SIN_PEDIDO 0xFF

bool swap_handler(task_id id_a_swapear){

  task_t* tarea_actual    = &tasks[current_task];
  task_t* tarea_a_swapear = &tasks[id_a_swapear];

  // Si quiere swapear conmigo, hago el swap
  if (tarea_a_swapear->quiere_swapear_con == current_task){
    intercambiar_registros(current_task, id_a_swapear);
    sched_enable_task(id_a_swapear);          // Habilito la otra tarea

    // Reestablezco estado
    tarea_actual->quiere_swapear_con = SIN_PEDIDO;
    tarea_a_swapear->quiere_swapear_con = SIN_PEDIDO;
    
    return true;      // Retorno true y continuo con la ejecución
  } else{ 

    // Marco que quiero swapear con la tarea
    tarea_actual->quiere_swapear_con = id_a_swapear;
    sched_disable_task(current_task);   // Me pauso y sigue la proxima tarea
    return false;
  }
}

// b) 

// Al igual que en el inciso a, agregamos la entrada para esta syscall en la idt.

void idt_init() {
  // ...
  IDT_ENTRY3(91);     // swap_now
  // ...

}

// Luego debemos implementar la rutina de atención en el archivo isr.asm. Esta será de tipo NO bloqueante 
// por lo que plantea la consigna, es decir, luego de su llamado, la tarea NO se pausa. Aún asi, entiendo 
// que sí se realiza el cambio de tarea, debido a que dice que debe continuar su ejecución en la próxima 
// ronda del scheduler

// ;; Rutina de atención de swap_now
// ;; -------------------------------------------------------------------------- ;;
// global _isr_91
// _isr_91:

//     call save_current_task_context    ; Guardo el contexto de la tarea que la llamó

// ;Asumo que el parametro llega por ebx
//     push ebx                          ; ebx = id

//     call swap_now_handler             ; llamo al handler de swap_now en C

//     add esp, 4                        ; saco el parametro de la pila

//     call sched_next_task              ; realizo el cambio de tarea

//     jmp switch_to_usermode            ; Cargo el nuevo contexto desde tasks[]


void swap_now_handler(task_id id_a_swapear){

  task_t* tarea_actual    = &tasks[current_task];
  task_t* tarea_a_swapear = &tasks[id_a_swapear];

  // Si quiere swapear conmigo, hago el swap
  if (tarea_a_swapear->quiere_swapear_con == current_task){
    intercambiar_registros(current_task, id_a_swapear);
    sched_enable_task(id_a_swapear);          // Habilito la otra tarea

    // Reestablezco estado
    tarea_actual->quiere_swapear_con = SIN_PEDIDO;
    tarea_a_swapear->quiere_swapear_con = SIN_PEDIDO;
  } else{ 
    tarea_actual->quiere_swapear_con = id_a_swapear;
    tarea_actual->pedido_now = true;
  }

}
// Luego en sched_next_task agregamos lo siguiente: 
// al elegir la tarea i (vuelve a ejecutar = terminó su ronda):
  // if (tasks[i].pedido_now) {
  //     tasks[i].quiere_swapear_con = SIN_PEDIDO;   // venció: ya no se intercambia
  //     tasks[i].pedido_now = false;
  // }

// Esta función se encarga de realizar el intercambio de registros entre dos tareas,
// solamente los registros de de propósito general (excluyendo a EBP, ESP y EIP)
void intercambiar_registros(task_id id1, task_id id2){

  task_t* tarea1 = &tasks[id1];
  task_t* tarea2 = &tasks[id2];

  uint32_t tempEax = tarea1->eax;
  uint32_t tempEbx = tarea1->ebx;
  uint32_t tempEcx = tarea1->ecx;
  uint32_t tempEdi = tarea1->edi;
  uint32_t tempEdx = tarea1->edx;
  uint32_t tempEsi = tarea1->esi;

  tarea1->eax = tarea2->eax;
  tarea1->ebx = tarea2->ebx;
  tarea1->ecx = tarea2->ecx;
  tarea1->edi = tarea2->edi;
  tarea1->edx = tarea2->edx;
  tarea1->esi = tarea2->esi;  

  tarea2->eax = tempEax;
  tarea2->ebx = tempEbx;
  tarea2->ecx = tempEcx;
  tarea2->edi = tempEdi;
  tarea2->edx = tempEdx;
  tarea2->esi = tempEsi;    
}

// Segundo ejercicio

#define DIR_DIR_AVISO  0xC001C0DE       // 1 si se realizó el intercambio y 0 en caso contrario.

// Basicamente debemos modificar los handlers de las syscalls para que luego de realizar
// el intercambio escriba un 1 en esta dirección 0xC001C0DE (no está en el identity mapping)
// o un 0 si no se pudo realizar.
// El unico problema es que se debe escribir en ambas tareas, tanto en la tarea que esta corriendo
// como en la tarea a la cual se quiso swapear o se swapeó. Entonces hay que tener precaución con el
// mapeo y el cr3 que usamos.

bool swap_handler(task_id id_a_swapear){

  task_t* tarea_actual    = &tasks[current_task];
  task_t* tarea_a_swapear = &tasks[id_a_swapear];

  // Hago el chequeo de si está o no mapeada la dirección para dar aviso 
  garantizar_y_limpiar_pagina(rcr3(), DIR_DIR_AVISO);
  garantizar_y_limpiar_pagina(tarea_a_swapear->cr3, DIR_DIR_AVISO);


  // Si quiere swapear conmigo, hago el swap
  if (tarea_a_swapear->quiere_swapear_con == current_task){
    intercambiar_registros(current_task, id_a_swapear);

    *(uint32_t*)DIR_DIR_AVISO = 1;  // Se realizo el mapeo exitosamente
    
    uint32_t *dirección_a_escribir = traducir_puntero_tarea(DIR_DIR_AVISO, id_a_swapear);

    *dirección_a_escribir = 1;
    liberar_puntero_tarea();

    sched_enable_task(id_a_swapear);          // Habilito la otra tarea

    // Reestablezco estado
    tarea_actual->quiere_swapear_con = SIN_PEDIDO;
    tarea_a_swapear->quiere_swapear_con = SIN_PEDIDO;
    
    return true;      // Retorno true y continuo con la ejecución
  } else{ 
    *(uint32_t*)DIR_DIR_AVISO = 0;  // No se realizo el mapeo

    // Marco que quiero swapear con la tarea
    tarea_actual->quiere_swapear_con = id_a_swapear;
    sched_disable_task(current_task);   // Me pauso y sigue la proxima tarea
    return false;
  }
}

void swap_now_handler(task_id id_a_swapear){

  task_t* tarea_actual    = &tasks[current_task];
  task_t* tarea_a_swapear = &tasks[id_a_swapear];

  // Hago el chequeo de si está o no mapeada la dirección para dar aviso 
  garantizar_y_limpiar_pagina(rcr3(), DIR_DIR_AVISO);
  garantizar_y_limpiar_pagina(tarea_a_swapear->cr3, DIR_DIR_AVISO);


  // Si quiere swapear conmigo, hago el swap
  if (tarea_a_swapear->quiere_swapear_con == current_task){
    intercambiar_registros(current_task, id_a_swapear);
    
    uint32_t *dirección_a_escribir = traducir_puntero_tarea(DIR_DIR_AVISO, id_a_swapear);

    *(uint32_t*)DIR_DIR_AVISO = 1;  // Se realizo el mapeo exitosamente
    
    *dirección_a_escribir = 1;
    liberar_puntero_tarea();

    sched_enable_task(id_a_swapear);          // Habilito la otra tarea

    // Reestablezco estado
    tarea_actual->quiere_swapear_con = SIN_PEDIDO;
    tarea_a_swapear->quiere_swapear_con = SIN_PEDIDO;
  } else{ 
    *(uint32_t*)DIR_DIR_AVISO = 0;  // No se realizo el mapeo
    tarea_actual->quiere_swapear_con = id_a_swapear;
    tarea_actual->pedido_now = true;
  }
}


// Funciones auxiliares:
#define TEMP_KERNEL_PAGE_VIRT 0xC00000

/**
 * Verifica si una dirección virtual está mapeada en el cr3 dado.
 * Si NO lo está: pide una página física, la mapea y la limpia (ceros).
 * Devuelve la física de la página (nueva o la que ya estaba).
 *
 * La limpia a través de una virtual temporal en el CR3 activo: zero_page recibe
 * una VIRTUAL del CR3 activo, y la física de usuario (>= 0x400000) no está en el
 * identity mapping.
 * Funciona aunque cr3 no sea el CR3 activo (página de otra tarea).
 */
paddr_t garantizar_y_limpiar_pagina(uint32_t cr3, vaddr_t virt) {

    if (mmu_is_page_mapped(cr3, virt)) {
        return virt_to_phy(cr3, virt);
    }

    // 1. Pedir página física nueva
    paddr_t nueva_pag = mmu_next_free_user_page();

    // 2. Mapearla en el CR3 de la tarea correspondiente (Usuario, Presente, RW)
    mmu_map_page(cr3, virt, nueva_pag, MMU_P | MMU_U | MMU_W);

    // 3. Limpiarla a través de una virtual temporal en el CR3 activo
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, nueva_pag, MMU_P | MMU_W);
    zero_page(TEMP_KERNEL_PAGE_VIRT);
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);

    return nueva_pag;
}

/**
 * Verifica si una dirección virtual está actualmente mapeada (presente)
 * en un mapa de memoria (cr3) dado.
 */
bool mmu_is_page_mapped(uint32_t cr3, vaddr_t virt) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pd_index = VIRT_PAGE_DIR(virt);

  // 1. ¿Está presente la Tabla de Páginas (Page Table)?
  if ((pd[pd_index].attrs & MMU_P) == 0) { // MMU_P = bit "Presente"
      return false;
  }

  // 2. Obtener la Page Table
  pt_entry_t *pt = (pt_entry_t *)MMU_ENTRY_PADDR(pd[pd_index].pt);
  uint32_t pt_index = VIRT_PAGE_TABLE(virt);

  // 3. ¿Está presente la Página (Page) en sí?
  if ((pt[pt_index].attrs & MMU_P) == 0) {
      return false;
  }

  return true; // ¡La página está mapeada!
}

/**
 * Devuelve un puntero usable por el kernel a una dirección virtual de OTRA tarea
 * (su CR3 no es el activo), para leer o escribir un dato puntual en su memoria.
 * Mapea temporalmente la página de la tarea en el CR3 activo y devuelve un
 * puntero válido mientras dure el mapeo. Devuelve NULL si no está mapeada.
 * No se puede usar la física directo como puntero: solo 0x000000-0x3FFFFF está
 * en el identity mapping, y la memoria de tareas empieza en 0x400000.
 * IMPORTANTE: llamar a liberar_puntero_tarea() al terminar de usarlo, y no
 * usar dos punteros a la vez (comparten TEMP_KERNEL_PAGE_VIRT).
 */
void* traducir_puntero_tarea(vaddr_t virt_tarea, int8_t task_id_tarea) {

    // 1. Física de la página de la tarea (0 si no está mapeada)
    paddr_t phy_pagina = virt_to_phy(tasks[task_id_tarea].cr3, virt_tarea);
    if (phy_pagina == 0) return NULL;

    // 2. Mapeo temporal en el CR3 activo (sin MMU_U: accede el kernel)
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, phy_pagina, MMU_P | MMU_W);

    // 3. Puntero = virtual temporal + offset dentro de la página
    return (void*)(TEMP_KERNEL_PAGE_VIRT + VIRT_PAGE_OFFSET(virt_tarea));
}

/**
 * Deshace el mapeo temporal que hizo traducir_puntero_tarea.
 */
void liberar_puntero_tarea(void) {
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);
}