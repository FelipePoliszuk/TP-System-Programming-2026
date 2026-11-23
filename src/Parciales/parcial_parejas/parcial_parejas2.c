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

#define MEM_VIR_DIR  0xC0C00000       // (64KiB) (16 páginas)

// Parte 1: implementación de las syscalls (80 pts)

// (50 pts) Syscalls crear_pareja, juntarse_con y abandonar_pareja

// Funciones auxiliares:
task_id pareja_de_actual(); // si la tarea actual está en pareja devuelve el task_id de su pareja, o devuelve 0 si la tarea actual no está en pareja.
bool es_lider(task_id tarea); // indica si la tarea pasada por parámetro es lider o no.
bool aceptando_pareja(task_id tarea); // si la tarea pasada por parámetro está en un estado que le permita formar pareja devuelve 1, si no devuelve 0.
void conformar_pareja(task_id tarea); // informa al sistema que la tarea actual y la pasada por parámetro deben ser emparejadas. Al pasar 0 por parámetro, se indica al sistema que la tarea actual está disponible para ser emparejada.
void romper_pareja(); // indica al sistema que la tarea actual ya no pertenece a su pareja actual. Si la tarea actual no estaba en pareja, no tiene efecto.


// Para empezar, debemos agregar las entradas para las tres syscalls en la idt. Estas serán de nivel 3 debido a que queremos
// que las tareas puedan utilizarlas.

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // crear_pareja()
  IDT_ENTRY3(91);     // juntarse_con(id_tarea)
  IDT_ENTRY3(92);     // abandonar_pareja()
  // ...

}

// Tambien vamos a necesitar agregar algunos campos al struct task_t para ir guardando infromación sobre las tareas


// Los nuevos campos se inicializan en 0 dentro de create_task
typedef struct {
  // ...
  bool es_lider;
  task_id en_pareja_con; // -1 si no tiene
  bool acceso_4MB;  
  bool aceptando_pareja;  // empieza siendo false

  // ...
} task_t;

// Luego debemos implementar las rutinas de atención correspondientes y sus handlers en c

// La rutina de atención de crear_pareja() es de tipo bloqueante solo si hay que esperar, es decir, 
// el handler devuelve bool; true = esperar y ceder el turno o false = vuelve a la misma tarea

// ;; Rutina de atención de syscall crear_pareja()
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

//     call crear_pareja_handler        ; llamo al handler en C (devuelve bool)

//     test al, al
//     jz .misma_tarea

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)

//  .misma_tarea:
//     jmp switch_to_usermode           ; carga tasks[current_task] y hace iret; no vuelve acá


bool crear_pareja_handler(){

  if (pareja_de_actual() != 0){
    // Ignoro la solicitud porque ya tiene pareja
    return false;
  }

  conformar_pareja(0);

  task_t* tarea = &tasks[current_task];

  tarea->es_lider = true;

  sched_disable_task(current_task);
  return true;
}

// Ahora nos vamos a encargar de juntarse_con(id_tarea)

// En este caso la syscall es de tipo no bloqueante, es decir, volvemos a la misma tarea
// en el caso de que se haya conformado la pareja o no

// ;; Rutina de atención de syscall juntarse_con
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     pushad                           ; guarda el contexto de la tarea que llamó

// ;Asumo que el parametro llega por ebx
//     push ebx                         ; ebx = id_tarea

//     call juntarse_con_handler        ; llama al handler en C

//     add esp, 4                       ; saco el parametro de la pila

//     mov [esp + 28], eax              ; Devuelvo el valor (1 o 0) (posición de EAX en el pushad)

//     popad                            ; restaura el contexto de la tarea
//     iret                             ; vuelve a la misma tarea


int juntarse_con_handler(task_id id_tarea){

  if (pareja_de_actual() != 0){
    // Ignoro la solicitud porque ya tiene pareja
    return 1;
  }

  if (aceptando_pareja(id_tarea)){ // Si estaba aceptando pareja
    
    conformar_pareja(id_tarea);

    task_t* tarea = &tasks[current_task];
    task_t* pareja = &tasks[tarea->en_pareja_con];

    tarea->aceptando_pareja = false;
    pareja->aceptando_pareja = false;

    // Acceso a ambas tareas a 4MB a partir de 0xC0C00000
    tarea->acceso_4MB = true;
    pareja->acceso_4MB = true;
    
    sched_enable_task(id_tarea);    // Habilito a mi pareja

    return 0;
  }
  
  return 1;
}

// Para implementar el acceso bajo demanda debemos modificar el page_fault del TP. 
// Debemos tener en cuenta los casos en los que
bool page_fault_handler(vaddr_t virt) {
  print("Atendiendo page fault...", 0, 0, C_FG_WHITE | C_BG_BLACK);

  // Chequeemos si el acceso fue dentro del area on-demand
  if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
      virt <= ON_DEMAND_MEM_END_VIRTUAL) {
    mmu_map_page(rcr3(), virt, ON_DEMAND_MEM_START_PHYSICAL,
                 MMU_P | MMU_U | MMU_W);
    return true;
  }

  // Agrego caso para acceso bajo demanda de las parejas
  if (virt >= MEM_VIR_DIR && virt < MEM_VIR_DIR + (4 * 1024 * 1024)) {

    task_t* tarea_actual = &tasks[current_task];
    vaddr_t pagina = virt & ~0xFFF;

    // Si no tiene acceso a la region, es un acceso invalido
    if (!tarea_actual->acceso_4MB){
      return false;
    }

    // Si la pagina ya estaba mapeada, el fault es por permisos (ej: la no lider escribiendo)
    if (mmu_is_page_mapped(rcr3(), pagina)){
      return false;
    }

    // Si soy lider y mi pareja ya me dejo, mapeo solo en mi
    if (pareja_de_actual() == 0){
      garantizar_y_limpiar_pagina(rcr3(), pagina);
      return true;
    }

    // Si estoy en pareja, mapeo la misma fisica en las dos tareas (solo la lider escribe)
    task_t* tarea_pareja = &tasks[tarea_actual->en_pareja_con];

    if (tarea_actual->es_lider){
      mapear_compartida(rcr3(), pagina, MMU_P | MMU_U | MMU_W, tarea_pareja->cr3, pagina, MMU_P | MMU_U);
    } else{
      mapear_compartida(rcr3(), pagina, MMU_P | MMU_U, tarea_pareja->cr3, pagina, MMU_P | MMU_U | MMU_W);
    }
    return true;
  }

  return false;
}

/**
 * Memoria compartida entre dos tareas (patrón de Parejas).
 * Pide una física nueva, la limpia y la mapea en las dos tareas, cada una
 * con sus propios permisos (por ejemplo, W solo para quien escribe).
 * Devuelve la física compartida (guardala si después hay que desmapear).
 * Uso: mapear_compartida(tasks[a].cr3, va, MMU_P|MMU_U|MMU_W,
 *                        tasks[b].cr3, va, MMU_P|MMU_U);   // b solo lee
 */
paddr_t mapear_compartida(uint32_t cr3_a, vaddr_t va_a, uint32_t attrs_a,
                          uint32_t cr3_b, vaddr_t va_b, uint32_t attrs_b) {

    // 1. Física nueva para compartir
    paddr_t phy = mmu_next_free_user_page();

    // 2. Limpiarla a través de la virtual temporal en el CR3 activo
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, phy, MMU_P | MMU_W);
    zero_page(TEMP_KERNEL_PAGE_VIRT);
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);

    // 3. Mapear la MISMA física en las dos tareas
    mmu_map_page(cr3_a, va_a, phy, attrs_a);
    mmu_map_page(cr3_b, va_b, phy, attrs_b);

    return phy;
}


// Por ultimo implementamos la syscall abandonar_pareja()

// La rutina de atención de abandonar_pareja() tiene una lógica parecida a crear_pareja();
// pausandose y cediendo el turno si era lider, y sino simplemente abandonando la pareja 
// pero continuando con su ejecución.

// ;; Rutina de atención de syscall abandonar_pareja()
// ;; -------------------------------------------------------------------------- ;;
// global _isr92
// _isr92:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

//     call abandonar_pareja_handler    ; llamo al handler en C (devuelve bool)

//     test al, al
//     jz .misma_tarea

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)

//  .misma_tarea:
//     jmp switch_to_usermode           ; carga tasks[current_task] y hace iret; no vuelve acá


// abandonar pareja tiene los siguientes casos (más alla del caso de no tener pareja):
// sos la lider y dejaste a alguien pero ese todavia no te dejo
// sos la lider y dejaste a alguien y ya te habia dejado

// no sos la lider y dejaste a alguien pero ese todavia no te dejo
// no sos la lider y dejaste a alguien y ya te habia dejado

bool abandonar_pareja_handler(){

  if (pareja_de_actual() == 0){
    // Ignoro la solicitud porque no tiene pareja
    return false; // Vuelvo a la misma tarea
  }

  task_t* tarea = &tasks[current_task];
  task_id ex_id = tarea->en_pareja_con;

  task_t* ex_tarea = &tasks[ex_id];

  romper_pareja();    // Me desligo de mi pareja (solo yo)

  // Caso no líder
  if (tarea->es_lider == false){

    if (ex_tarea->en_pareja_con != current_task){     // Si mi ex ya me había dejado y estaba esperando que lo deje
      quitar_acceso_a_4MB(ex_id);                 // Le saco el acceso a los 4mb a mi ex
      ex_tarea->acceso_4MB = false;
      sched_enable_task(ex_id);    // Habilito a mi ex
      ex_tarea->es_lider = false;
    }
    // Si mi ex todavía no me dejo solamente me saco el acceso a mi y no hace falta habilitarla porque ya esta corriendo
      quitar_acceso_a_4MB(current_task);  
      tarea->acceso_4MB = false;
      return false; // Vuelvo a la misma tarea
  }
  // Caso lider
  if (ex_tarea->en_pareja_con != current_task){     // Si mi ex ya me había dejado y estaba esperando que lo deje
      quitar_acceso_a_4MB(current_task);                 // Me saco el acceso a los 4mb
      tarea->acceso_4MB = false;
      tarea->es_lider = false;
      return false; // Vuelvo a la misma tarea sin pausarme
  } 
  // Si mi ex todavía no me dejo solamente me pauso y cedo el turno
  sched_disable_task(current_task);   // Me pauso (el enunciado dice bloquear pero a efectos prácticos es lo mismo)
  return true;
}

// Función auxiliar que se encarga de quitar acceso a los 4MB a partir de 0xC0C00000 a una tarea 
void quitar_acceso_a_4MB(task_id id){

  task_t* tarea = &tasks[id];
  desmapear_rango(tarea->cr3, MEM_VIR_DIR, 4 * 1024 * 1024);
};


/**
 * Desmapea todas las páginas mapeadas del rango [virt_inicio, virt_inicio + tam)
 * en el cr3 dado. Las que nunca se mapearon se saltean (patrón de Malloco:
 * free de una reserva con lazy allocation, donde solo se mapearon las páginas
 * que la tarea llegó a tocar).
 * mmu_unmap_page ya hace tlbflush. La física no se libera (el TP no tiene free
 * de páginas físicas).
 */
void desmapear_rango(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam) {

    vaddr_t inicio = virt_inicio & ~0xFFF;                  // primera página del rango
    vaddr_t fin    = virt_inicio + tam;                     // primer byte fuera del rango

    for (vaddr_t pagina = inicio; pagina < fin; pagina += PAGE_SIZE) {
        if (mmu_is_page_mapped(cr3, pagina)) {
            mmu_unmap_page(cr3, pagina);
        }
    }
}

// (20 pts) Implementar conformar_pareja(task_id tarea) y romper_pareja()

void conformar_pareja(task_id tarea){

  task_t* tarea_actual = &tasks[current_task];

  if (tarea == 0){
    tarea_actual->aceptando_pareja = true;
    return;
  }
  task_t* pareja = &tasks[tarea];

  tarea_actual->en_pareja_con = tarea;
  pareja->en_pareja_con = current_task;
}

void romper_pareja(){

  if (pareja_de_actual() == 0){
    return;
  }

  task_t* tarea_actual = &tasks[current_task];

  tarea_actual->en_pareja_con = -1;
}


// (10 pts) Implementar pareja_de_actual(), es_lider(task_id tarea) y aceptando_pareja(task_id tarea)

task_id pareja_de_actual(){

  task_t* tarea_actual = &tasks[current_task];

  if (tarea_actual->en_pareja_con != -1){
    return tarea_actual->en_pareja_con;
  }
  return 0;
}

bool es_lider(task_id tarea){

  task_t* task = &tasks[tarea];

  return task->es_lider;
}

bool aceptando_pareja(task_id tarea){

  task_t* task = &tasks[tarea];

  return task->aceptando_pareja;
}

// Parte 2: monitoreo de la memoria de las parejas (20 pts)

uint32_t uso_de_memoria_de_las_parejas(){

  uint32_t total = 0;
  for (size_t i = 0; i < MAX_TASKS; i++){
    task_t* tarea = &tasks[i];

    if (tarea->es_lider){
      total += contar_paginas_mapeadas(tarea->cr3, MEM_VIR_DIR, 4 * 1024 * 1024);
    }
  }

  return total * PAGE_SIZE;
}

/**
 * Cuenta las páginas mapeadas del rango [virt_inicio, virt_inicio + tam) en el
 * cr3 dado (patrón de Parejas: cuánta memoria usa una región asignada bajo
 * demanda). Mismo recorrido que desmapear_rango, pero cuenta en vez de desmapear.
 * Devuelve cantidad de páginas: multiplicar por PAGE_SIZE para obtener bytes.
 * Corre en nivel 0 y no hace falta cambiar de CR3: las tablas están en el kernel.
 */
uint32_t contar_paginas_mapeadas(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam) {

    uint32_t cantidad = 0;
    vaddr_t inicio = virt_inicio & ~0xFFF;                  // primera página del rango
    vaddr_t fin    = virt_inicio + tam;                     // primer byte fuera del rango

    for (vaddr_t pagina = inicio; pagina < fin; pagina += PAGE_SIZE) {
        if (mmu_is_page_mapped(cr3, pagina)) {
            cantidad++;
        }
    }
    return cantidad;
}