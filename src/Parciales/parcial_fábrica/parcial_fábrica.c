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

typedef int8_t task_id_t;

// Ejercicio 1 (50 puntos)

// Para implementar las syscalls solicitar y recurso_listo debemos definir las entradas dentro 
// del archivo idt.c.

  // Syscalls
  IDT_ENTRY3(90);     // solicitar
  IDT_ENTRY3(91);     // recurso_listo

// Ambas son de nivel 3 debido a que queremos que puedan ser llamadas desde tareas de nivel 3.


// Luego debemos implementar las rutinas de atención dentro del archivo isr.asm

// Ambas syscalls son bloqueantes, es decir, no se retomaran las tareas que han llamado a la syscall.
// Por un lado solicitar, pausa la tarea hasta que el recurso este listo y recurso_listo desaloja y 
// restaura la tarea. En ambos casos se continua con la siguiente tarea (sched_next_task).

// Asumo que la tarea llamadora pasa el recurso por ebx

// // solicitar
// global _isr90
// _isr90:
//     call save_current_task_context   ; guarda el contexto de la tarea llamadora

//     push ebx                         ; paso recurso por ebx

//     call solicitar_handler           ; llama al handler en C

//     add esp, 4                       ; saca el parámetro de la pila

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá


// // recurso_listo
// global _isr91
// _isr91:
//     call save_current_task_context   ; como la tarea va a ser restaurada no se si hace falta esto.. fijarme..

//     call recurso_listo_handler       ; llama al handler en C

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá

// Debería modificar el struct task_t de la siguiente forma:

	recurso_t recurso_solicitado;
	recurso_t recurso_producido;
	task_id_t tarea_solicitadora;
	bool disponible;


// Ademas cuando creamos la tarea habría que iniciar los campos anteriores.

void solicitar_handler(recurso_t recurso){

  task_t* tarea = &tasks[current_task];

  tarea->recurso_solicitado = recurso;   // guardo el recurso solicitado

  task_id_t tarea_productora_id = hay_tarea_disponible_para_recurso(recurso);
  task_t* tarea_productora = &tasks[tarea_productora_id];

  if (tarea_productora_id != 0){
    tarea_productora->disponible = false;                 
    tarea_productora->tarea_solicitadora = current_task;
    sched_enable_task(tarea_productora_id);
  } else {
    tarea->esperando = true;                               // queda en la lista de espera
  }

  sched_disable_task(current_task);      // Pauso la tarea
}

#define DIR_VIR_A     0x0AAAA000    // recurso_listo deja información en los 4KB desde DIR_VIR_A
#define DIR_VIR_B     0x0BBBB000    // recurso_listo copia información en los 4KB a DIR_VIR_B

void recurso_listo_handler(){

  task_t* tarea = &tasks[current_task];

  task_id_t tarea_solicitadora_id = para_quien_produce(current_task);
  task_t* tarea_solicitadora = &tasks[tarea_solicitadora_id];

  // task_id_t tarea_consumidora_id = hay_consumidora_esperando(tarea->recurso_producido);
  // task_t* tarea_consumidora = &tasks[tarea_consumidora_id];

  if (tarea_solicitadora_id == 0){    // Si fue arranque manual no hay que hacer nada
    return;
  }

  sched_enable_task(tarea_solicitadora_id);    // Despierto a la tarea que solicito el recurso.


  // Si no fue arranque manual, entonces realizo la copia a la tarea que lo solicitó

  // Primero me fijo si las direcciones no estaban mapeadas y las limpio y mapeo en ese caso  
// A: está en el espacio de la productora, que es el CR3 activo
  if (!mmu_is_page_mapped(rcr3(), DIR_VIR_A)){
    mmu_map_page(rcr3(), DIR_VIR_A, mmu_next_free_user_page(), MMU_P | MMU_U | MMU_W);
    zero_page(DIR_VIR_A);                 // mapeada en el CR3 activo: se puede limpiar
  }

  // B: está en el espacio de la solicitante, que NO es el CR3 activo
  if (!mmu_is_page_mapped(sol->cr3, DIR_VIR_B)){
    paddr_t phy = mmu_next_free_user_page();
    mmu_map_page(sol->cr3, DIR_VIR_B, phy, MMU_P | MMU_U | MMU_W);   // la solicitante la ve
    mmu_map_page(rcr3(), DIR_TEMP, phy, MMU_P | MMU_W);              // el kernel la ve acá, con el CR3 activo
    zero_page(DIR_TEMP);                                             // limpio la misma física
    mmu_unmap_page(rcr3(), DIR_TEMP);
  }
    
  paddr_t DIR_PHY_A_ = virt_to_phy(rcr3(), DIR_VIR_A);
  paddr_t DIR_PHY_B_ = virt_to_phy(tarea_solicitadora->cr3, DIR_VIR_B);

  copy_page(DIR_PHY_B_, DIR_PHY_A_);   // copy_page copia una página (4KB)

  sched_disable_task(current_task);     // Pauso la tarea
  restaurar_tarea(parametro tarea);                    // Restauro la tarea
  
  if (hay_consumidora_esperando(tarea->recurso_producido)){
    sched_enable_task(current_task);
  }
}

void asegurar_pagina(uint32_t cr3, vaddr_t virt) {
    if (mmu_is_page_mapped(cr3, virt)) return;
    paddr_t phy = mmu_next_free_user_page();
    mmu_map_page(cr3, virt, phy, MMU_P | MMU_W | MMU_U);   // la tarea la ve
    mmu_map_page(rcr3(), TMP_VIRT, phy, MMU_P | MMU_W);    // el kernel la limpia
    zero_page(TMP_VIRT);
    mmu_unmap_page(rcr3(), TMP_VIRT);
}

// Necesitariamos implementar las siguientes dos funciones auxiliares 

/**
 * Obtiene la dirección física de una página a partir de su dirección virtual y su cr3
 */
paddr_t virt_to_phy(uint32_t cr3, vaddr_t virt) {
  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pd_index = VIRT_PAGE_DIR(virt);
  uint32_t pt_index = VIRT_PAGE_TABLE(virt);

  // Reconstruyo el puntero a la tabla de páginas del directorio
  pt_entry_t *pt = (pt_entry_t *)((pd[pd_index].pt) << 12);

  // Devuelvo la dirección física de la página correspondiente
  return (paddr_t)(pt[pt_index].page << 12);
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

// Ejercicio 2 (25 puntos):

// Implementar restaurar_tarea. La tarea debe quedar en condiciones para que cuando retome su ejecución, 
// lo haga como si no se hubiese ejecutado antes. Pueden asumir que en su ejecución anterior no utilizó páginas nuevas aparte de 0x0AAAA000 y 0x0BBBB000.

// Considerar con detenimiento y detallar en qué punto de la ejecución del sistema se ejecuta esta función.

// Esta función se ejecuta al final de la syscall recurso_listo, restaurando por completo a la tarea
// llamadora a su estado inicial.

// restaurar_tarea no toma ningún parametro ya que solamente necesitamos el current_task que no hace falta pasarlo 
// por parametro ya que justamente es el id actual de la tarea que queremos restaurar (la que tiene el recurso listo).

void restaurar_tarea(parametro tarea){

  task_t* tarea = &tasks[current_task];

  tarea->eax = 0;
  tarea->ebx = 0;
  tarea->ecx = 0;
  tarea->edx = 0;
  tarea->esi = 0;
  tarea->edi = 0;

  
  tarea->recurso_solicitado = 0;
	// El recurso_producido sigue siendo el mismo 
	tarea->tarea_solicitadora = 0;
  tarea->disponible = true;


  tarea->esp = TASK_STACK_BASE;
  tarea->ebp = TASK_STACK_BASE;
  tarea->eip = TASK_CODE_VIRTUAL;
  tarea->eflags = EFLAGS_IF;
  // No restauro el cr3, sigue siendo el mismo ya que es el estado inicial
  tarea->sched_state = TASK_PAUSED;         

  // Desmapeo las paginas que quizás se usaron
  mmu_unmap_page(tasks[id].cr3, DIR_VIR_A);
  mmu_unmap_page(tasks[id].cr3, DIR_VIR_B);
}


// Ejercicio 3 (15 puntos):

// Detallar todas las modificaciones necesarias para que el kernel provea el arranque manual mediante interrupción externa.

// Se pueden asumir implementadas las funciones dadas en el ejercicio 1.

// Primero debemos agregar en la idt la entrada de nivel 0

  IDT_ENTRY0(41);   // arranque_manual

// Luego debemos implementar la rutina de atención en isr.asm. Esta rutina no es bloqueante, es decir,
// luego de que termine, se vuelve a la tarea que se estaba ejecutando en un primer momento.

// // arranque_manual
// global _isr41
// _isr41:
//     pushad                           ; guarda el contexto de la tarea que se estaba ejecutando

//     call pic_finish2                 ; Le decimos al PIC que vamos a atender la interrupción

//     call arranque_manual_handler     ; llama al handler en C

//     popad                            ; restaura el contexto de la tarea que se estaba ejecutando
//     iret                             ; vuelve a la misma tarea

#define DIR_KERNEL_RECURSO_INT     *(recurso_t*)0xFAFAFA    // valor del recurso solicitado por la interrupción externa
// Asumo que 0xFAFAFA está mapeada en el espacio del kernel y en el CR3 con el que corre la rutina.
// 0xFAFAFA NO está dentro del identity mapping de los primeros 4 MB, (son 16MB aprox)  .

void arranque_manual_handler(){

  task_id_t tarea_productora_id = hay_tarea_disponible_para_recurso(DIR_KERNEL_RECURSO_INT);

  task_t* tarea_productora = &tasks[tarea_productora_id];

  if (tarea_productora_id != 0){
    sched_enable_task(tarea_productora_id);        // Si hay una tarea productora la activa 
    tarea_productora->tarea_solicitadora = 0;      // Le asigno 0 porque fue por arranque manual
    
  }
  
  // Si no hay tarea disponible para recurso entonces se agrega a la cola de espera..

  // logica nueva


}

// Ejercicio 4 (10 puntos):

// Suponiendo que conocen de antemano qué recurso produce cada tarea, asumiendo que hay a lo sumo 10 tareas, y que cada una 
// produce un único recurso, pero puede haber más de una que lo produzca. Considerar:

  // a) ¿Cómo modificarían el sistema para almacenar qué recurso produce cada tarea?
  // b) ¿Cómo modificarían el sistema para llevar registro de qué tareas están esperando a que se liberen productoras de su recurso solicitado?


// a) Para almacenar que recurso produce cada tarea podríamos agregar dentro del struct task_t de la tarea el siguiente campo:
// recurso_t recurso_producido;

// b) Para llevar registro de qué tareas están esperando a que se liberen productoras de su recurso solicitado
// podríamos crear un array de tuplas <task_id_t, recurso_t> que lleve el registro de las distintas tareas que 
// están esperando su recurso. Si cuando lo solicitaron no habia un productor disponible, se agrega al array.



// Dado un tipo de recurso, retorna el id de la tarea disponible para producir el recurso si es que hay, 
// 0 si todas las tareas que producen el recurso indicado están ocupadas.
task_id_t hay_tarea_disponible_para_recurso(recurso_t recurso){

  // Recorro todas las tareas y me fijo hay alguna disponible para producir el recurso
  for (size_t i = 0; i < MAX_TASKS; i++){   
      task_t* tarea = &tasks[i];
  
      if (tarea->disponible == true && tarea->recurso_producido == recurso){
        return i; // Devuelvo el id
      }
      
  }

  return 0;   // Devuelvo 0 si no hay nadie disponible para producir el recurso
}

// Dado un id de tarea productora, devuelve el id de la tarea que solicitó la producción. 
// Si la producción se solicitó mediante el arranque manual, devuelve 0. 
// Si id_tarea corresponde a una tarea que no está produciendo, el comportamiento de la función es indefinido.
task_id_t para_quien_produce(task_id_t id_tarea){

  task_t* tarea = &tasks[id_tarea];

  return tarea->tarea_solicitadora;
}

// Dado un tipo de recurso, retorna el id de una tarea que esté esperando que se disponibilice una productora 
// del mismo. De no haber, retorna 0.
task_id_t hay_consumidora_esperando(recurso_t recurso){

  // Recorro todas las tareas (desde 1, el 0 significa "nadie") buscando una que
  // haya pedido este recurso, no tenga productora asignada y siga esperando.
  for (size_t i = 1; i < MAX_TASKS; i++){
    task_t* tarea = &tasks[i];

    if (tarea->esperando == true && tarea->recurso_solicitado == recurso){
      return i;   // Devuelvo el id de la consumidora que espera
    }
  }

  return 0;   // No hay nadie esperando este recurso
}