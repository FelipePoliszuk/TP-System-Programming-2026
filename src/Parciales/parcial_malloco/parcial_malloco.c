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

// -----------------------------------------------------------------------------------------------------------------

// Contamos con la función malloco ya implementada en el kernel que recibe por parámetro la cantidad de memoria
// a reservar en bytes y devuelve la dirección virtual a partir de la cuál se reservó memoria (Pero aún no estará mapeada a direcciones físicas). 
// Devolverá NULL en caso de que no haya memoria suficiente.
void* malloco(size_t size);

// Contamos con la función esMemoriaReservada que recibe una dirección virtual y retorna 
// true si la misma pertenece a un bloque de memoria reservado por malloco, falso si no.
uint8_t esMemoriaReservada(vaddr_t virt)

// Contamos con la función chau que recibe una dirección virtual y, si corresponde al comienzo 
// de un bloque reservado con malloco, marca esa reserva para que sea liberada más adelante por 
// una tarea de nivel 0 (desarrollado más adelante). No nos preocuparemos por reciclar la memoria 
// liberada, bastará con liberarla.
void chau(vaddr_t virt);

// Contamos con la función dameReservas que recibe por parámetro un task_id y devuelve el puntero al elemento del array que corresponde a esa tarea.

reservas_por_tarea* dameReservas(int task_id);

// Para llevar registro de las reservas de memoria, el sistema cuenta con un array alojado estáticamente en la memoria del kernel. Los elementos del array serán structs de la pinta:

// Función que se encarga de recorrer continuamente las reservas de las tareas en busca de reservas marcadas para liberar.
void garbage_collector();

// Nuevos structs

typedef struct {
  uint32_t task_id;
  reserva_t* array_reservas;
  uint32_t reservas_size;
} reservas_por_tarea; 

typedef struct {
  uint32_t virt; //direccion virtual donde comienza el bloque reservado
  uint32_t tamanio; //tamaño del bloque en bytes
  uint8_t estado; //0 si la casilla está libre, 1 si la reserva está activa, 2 si la reserva está marcada para liberar, 3 si la reserva ya fue liberada
} reserva_t; 


// -----------------------------------------------------------------------------------------------------------------

// Ejercicio 1: (50 puntos)

// Detallar todos los cambios que es necesario realizar sobre el kernel para que una tarea de nivel usuario 
// pueda pedir memoria y liberarla, asumiendo como ya implementadas las funciones mencionadas. 
// Para este ejercicio se puede asumir que garbage_collector está implementada y funcionando.


// Para que una tarea pueda pedir memoria va a usar malloco, luego para marcarla como liberada usaría
// la función chau y por ultimo la tarea de nivel 0 liberaría efectivamente este bloque de memoria.

// Como el mecanismo de asignación de memoria es lazy allocation, no debemos asignarle la memoria instantaneamente, 
// sino que debemos reservarla una vez que la tarea intente acceder a ella. 
// Entonces la tarea llama a malloco, pide memoria y luego cuando quiere acceder va a saltar un Page Fault debido a que
// esa memoria no esta reservada todavía. 

// Por lo tanto primero debemos encargarnos de modificar la rutina de atención del Page Fault y su handler en C.

// Debemos poder identificar los casos en el que el Page Fault viene por una tarea que quiere acceder a una dirección
// la cual no esta mapeada, o no tiene los permisos y una tarea que efectivamente había llamado en un principio a 
// malloco y sí debería tener acceso a ese bloque de memoría.


// ;; Rutina de atención de Page Fault
// ;; -------------------------------------------------------------------------- ;;
// global _isr14

// _isr14:
//     ; Estamos en un page fault.
//       pushad

//       mov eax, cr2              ; dirección virtual que causó el fault
//       push eax
//       call page_fault_handler   ; bool page_fault_handler(vaddr_t virt)
//       add esp, 4                ; saca el parametro 

//       test al, al
//       jnz .fin                  ; true -> era el área on-demand o lazy allocation, ya se mapeó

//     .ring0_exception:
//     ; Acá solo deberíamos llegar si ocurrió un page fault fuera del area compartida
//     ; o una tarea intento acceder a una dirección no reservada

//     call sched_next_task         ; realizo el cambio de tarea

//     jmp switch_to_usermode       ; Cargo el nuevo contexto desde tasks[]     

//     .fin:
//       popad
//       add esp, 4                ; error code
//       iret



// Devuelve true si se atendió el page fault y puede continuar la ejecución 
// y false si no se pudo atender
bool page_fault_handler(vaddr_t virt) {
  print("Atendiendo page fault...", 0, 0, C_FG_WHITE | C_BG_BLACK);

  // Caso 1: on-demand del TP (rango fijo)
  // Chequeemos si el acceso fue dentro del area on-demand
  // En caso de que si, mapear la pagina
  if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
      virt <= ON_DEMAND_MEM_END_VIRTUAL) {
    mmu_map_page(rcr3(), virt, ON_DEMAND_MEM_START_PHYSICAL,
                 MMU_P | MMU_U | MMU_W);
    return true;
  }

  // Caso 2: lazy allocation de Malloco
  if (esMemoriaReservada(virt)){ // Si tiene la memoria reservada le doy una pagina física nueva y le mapeo la virtual

    mmu_map_page(rcr3(), virt & ~0xFFF, mmu_next_free_user_page(), MMU_P | MMU_U | MMU_W);   
    zero_page(virt & ~0xFFF);
    return true;

  } 
  
  sched_disable_task(current_task);    // Pauso la tarea
  return false;
}      

// Ademas necesitamos implementar las rutinas de atención para las syscalls malloco y chau.
// y agregar en idt.c las entradas de nivel 3 para ambas.

  // Syscalls
  IDT_ENTRY3(90);    // malloco
  IDT_ENTRY3(91);    // chau


// global _isr90
// _isr90:
//     pushad                       ; guarda el contexto de la tarea que llamó

//     push edi                     ; le paso el tamaño
//     call malloco                 ; llama al handler en C
//     add esp, 4                   ; saca los parámetros de la pila

//     ; si devuelve un valor a la tarea, antes del popad:
//      mov [esp + 28], eax        ; EAX guardado por pushad (si no, popad lo pisa)

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea

// global _isr91
// _isr91:
//     pushad                       ; guarda el contexto de la tarea que llamó

//     push edi                     ; le paso la dir vir
//     call chau                 ; llama al handler en C
//     add esp, 4                   ; saca los parámetros de la pila

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea

// Ejercicio 2: (25 puntos)
// Detallar todos los cambios que es necesario realizar sobre el kernel para incorporar la tarea garbage_collector 
// si queremos que se ejecute una vez cada 100 ticks del reloj. Incluir una posible implementación del código de la tarea.

// Primero para la creación de esta tarea usamos la función create_kernel_task para crear tareas de nivel 0.

  // Cambios necesarios:
   // 1. task_t: nuevo campo cs (GDT_CODE_3_SEL en tareas de usuario, GDT_CODE_0_SEL en la gc)
   // 2. MAX_TASKS + 1 (lugar para la gc)
   // 3. tasks_init: id = create_kernel_task(garbage_collector); sched_enable_task(id);
   // 4. save_current_task_context / switch_to_usermode: si RPL(cs) == 0, el iret
   //    saca solo EIP, CS, EFLAGS (sin SS/ESP, no hay cambio de pila)
   // 5. _isr32: call add_tick (contador global de ticks del reloj)

int8_t create_kernel_task(void (*funcion)(void)) {

    // 1. Buscar un slot libre (igual que create_task)
    size_t task_id;
    for (task_id = 0; task_id < MAX_TASKS; task_id++) {
        if (tasks[task_id].sched_state == TASK_SLOT_FREE) {
            break;
        }
    }
    kassert(task_id < MAX_TASKS, "No hay entradas disponibles para crear una nueva tarea");

    // 2. Pila propia en una página libre del kernel (ya visible por identity mapping)
    paddr_t stack = mmu_next_free_kernel_page();
    uint32_t esp = stack + PAGE_SIZE;   // la pila crece hacia abajo

    // 3. Cargar el contexto inicial en tasks[]
    tasks[task_id] = (task_t) {
        .eax = 0, .ebx = 0, .ecx = 0, .edx = 0, .esi = 0, .edi = 0,
        .esp = esp,
        .ebp = esp,
        .eip = (uint32_t)garbage_collector,        // garbage_collector
        .eflags = EFLAGS_IF,                       // con interrupciones, para que el reloj la desaloje
        .cr3 = KERNEL_PAGE_DIR,                    // usa el directorio del kernel
        .cs = GDT_CODE_0_SEL,                      // RPL 0: switch_to_usermode toma la rama de nivel 0
        .sched_state = TASK_PAUSED,                // la habilita tasks_init 
    };

    return task_id;
}

/**
 * Desmapea todas las páginas mapeadas del rango [virt_inicio, virt_inicio + tam)
 * en el cr3 dado. Las que nunca se mapearon se saltean. Hace free de una reserva 
 * con lazy allocation, donde solo se mapearon las páginas que la tarea llegó a tocar.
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

// Función que se encarga de recorrer continuamente las reservas de las tareas cada
// 100 ticks en busca de reservas marcadas para liberar.

// ---------- Ej 2: garbage_collector cada 100 ticks ----------

// Contador global de ticks del reloj (no por tarea)
uint32_t ticks_reloj = 0;

void add_tick(void) {          // se llama desde _isr32
    ticks_reloj++;
}

// Tarea de nivel 0: loop infinito
void garbage_collector(void) {
    while (true) {
        if (ticks_reloj >= 100) {
            ticks_reloj = 0;

            for (int i = 0; i < MAX_TASKS; i++) {
                reservas_por_tarea* r = dameReservas(i);

                for (uint32_t j = 0; j < r->reservas_size; j++) {
                    reserva_t* x = &r->array_reservas[j];

                    if (x->estado == 2) {                       // marcada para liberar
                        desmapear_rango(tasks[i].cr3, x->virt, x->tamanio);
                        x->estado = 3;                          // liberada
                    }
                }
            }
        }
    }
}

// Para que esta tarea recorra cada 100 ticks, debemos agregarla a la rutina de atención del reloj agregando 
// además una función que cuente la cantidad de ticks

// extern add_tick
// global _isr32
// _isr32:
//     call save_current_task_context

//     call pic_finish1
//     call next_clock

//     call add_tick

//     call sched_next_task

//     ; ...

//     jmp switch_to_usermode

// Ejercicio 3:

// a)Indicar dónde podría estár definida la estructura que lleva registro de las reservas (5 puntos)

// La estructura que lleva el registro de las reservas de las tareas podría estar en el kernel 
// dentro de los primeros 4mb (identity mapping).


// b)Dar una implementación para malloco (10 puntos)

// Considerando:

//     Como máximo, una tarea puede tener asignados hasta 4 MB de memoria total. Si intenta reservar más memoria, la syscall deberá devolver NULL.
//     El área de memoria virtual reservable empieza en la dirección 0xA10C0000
//     Cada tarea puede pedir varias veces memoria, pero no puede reservar más de 4 MB en total.
//     No hace falta contemplar los casos en que las reservas tienen tamaños que no son múltiplos de 4KB. Es decir, las reservas siempre van a ocupar una cantidad de páginas, y dos reservas distintas nunca comparten una misma página.

void* malloco(size_t size){
  reservas_por_tarea* r = dameReservas(current_task);
  uint32_t activo = 0, usado = 0; int slot = -1;

  for (uint32_t j = 0; j < r->reservas_size; j++) {
    reserva_t* x = &r->array_reservas[j];
    if (x->estado == 0) { if (slot < 0) slot = j; continue; }
    usado += x->tamanio;                       // virt ya consumida (no se recicla)
    if (x->estado == 1 || x->estado == 2) activo += x->tamanio;
  }

  if (slot < 0 || activo + size > 4*1024*1024) return NULL;
  
  vaddr_t virt = 0xA10C0000 + usado;           // por tarea, no global
  r->array_reservas[slot] = (reserva_t){ .virt = virt, .tamanio = size, .estado = 1 };
  return (void*)virt;
}

// c)Dar una implementación para chau (10 puntos)

// Considerando:

//     Si se pasa un puntero que no fue asignado por la syscall malloco, el comportamiento de la syscall chau es indefinido.
//     Si se pasa un puntero que ya fue liberado, la syscall chau no hará nada.
//     Si se pasa un puntero que pertenece a un bloque reservado pero no es la dirección más baja, el comportamiento de la syscall chau es indefinido.
//     Si la tarea continúa usando la memoria una vez liberada, el comportamiento del sistema es indefinido.
//     No nos preocuparemos por reciclar la memoria liberada, bastará con liberarla


void chau(vaddr_t virt){

  reservas_por_tarea* r = dameReservas(current_task);
  for (uint32_t j = 0; j < r->reservas_size; j++) {
    reserva_t* x = &r->array_reservas[j];
    if (x->virt == virt) {
      if (x->estado == 1) x->estado = 2;   // si ya es 2 o 3, no hace nada
      return;
    }
  }
}

