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

// Idea general de la solución:

// Cada tarea guarda en su task_t en qué situación está respecto del sistema de parejas (sin pareja, creando
// una, en pareja o líder solitaria), quién es su pareja y si es líder. Las tres syscalls solo cambian ese
// estado y bloquean / desbloquean tareas con el scheduler.

// La memoria compartida NO se mapea en las syscalls: se asigna bajo demanda en el page fault. Cuando una
// tarea en pareja accede por primera vez a una página de la región salta un #PF, y el handler pide una
// física nueva y la mapea directamente en LAS DOS tareas (la líder con escritura, la otra solo lectura).
// Así cada página de la región produce un único page fault por pareja, y no hace falta guardar las físicas
// en ninguna estructura ni mirar las tablas de la otra tarea.

// Cuando una tarea abandona la pareja se le desmapea toda la región de su CR3, y así pierde el acceso.

// Asunciones:
//   - La tarea 0 es la Idle y nunca usa el sistema de parejas, por eso el task_id 0 sirve como "sin pareja".
//   - La física no se libera (el TP no tiene free de páginas físicas), solo se desmapea. Una pareja nueva
//     siempre recibe páginas nuevas y limpias porque la región queda desmapeada al abandonar.
//   - Si la no líder abandona primero, la líder queda como "líder solitaria": sigue teniendo acceso a la
//     región hasta que ella misma abandone (en ese caso no se bloquea porque ya no hay nadie a quien esperar).
//   - Una tarea que hace un acceso inválido (fuera de la región, sin pareja o la no líder escribiendo)
//     es desalojada y no vuelve a ejecutarse.
//   - Los parámetros de las syscalls se pasan por registro: juntarse_con recibe id_tarea en EDI y devuelve
//     el resultado en EAX. crear_pareja y abandonar_pareja no reciben ni devuelven nada.
//   - Si no hay otra tarea para correr, sched_next_task pasa a la Idle.

typedef int8_t task_id;

#define PAREJA_MEM_START_VIRTUAL  0xC0C00000                  // inicio de la región compartida
#define PAREJA_MEM_SIZE           0x400000                    // 4 MB = 2^22 bytes
#define PAREJA_MEM_END_VIRTUAL    0xC0FFFFFF                  // último byte de la región
#define PAREJA_CANT_PAGINAS       (PAREJA_MEM_SIZE / PAGE_SIZE)   // 1024 páginas

// Dato que simplifica todo: 0xC0C00000 está alineada a 4 MB (0xC0C00000 = 0x303 << 22), así que la región
// es exactamente la entrada 0x303 del directorio, o sea una sola tabla de páginas (1024 PTEs) por tarea.

// Funciones auxiliares que ya tengo definidas en funciones_auxiliares.c
bool    mmu_is_page_mapped(uint32_t cr3, vaddr_t virt);                     // true si virt está mapeada (presente) en ese cr3
void    desmapear_rango(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam);   // desmapea las páginas mapeadas del rango
// Pide una física nueva, la limpia y la mapea en las dos tareas, cada una con sus propios permisos
paddr_t mapear_compartida(uint32_t cr3_a, vaddr_t va_a, uint32_t attrs_a, uint32_t cr3_b, vaddr_t va_b, uint32_t attrs_b);

// Funciones del sistema de parejas (ej. 2 y 3)
task_id pareja_de_actual();
bool    es_lider(task_id tarea);
bool    aceptando_pareja(task_id tarea);
void    conformar_pareja(task_id tarea);
void    romper_pareja();


// -----------------------------------------------------------------------------------------------------------------

// Parte 1: implementación de las syscalls (80 pts)

// Ejercicio 1: (50 puntos)

// Definir el mecanismo por el cual las syscall crear_pareja, juntarse_con y abandonar_pareja recibirán sus
// parámetros y retornarán sus resultados según corresponda. Dar una implementación para cada una de las syscalls.
// Explicitar las modificaciones al kernel que sea necesario realizar, como pueden ser estructuras o funciones auxiliares.


// Modificaciones a las estructuras del kernel

// Dentro del archivo task_defines.h agrego un enum con los estados posibles de una tarea en el sistema de
// parejas (son los del diagrama de estados del enunciado) y los campos nuevos en el struct task_t.

typedef enum {
  SIN_PAREJA,        // No pertenece a ninguna pareja
  CREANDO_PAREJA,    // Llamó a crear_pareja y está bloqueada esperando que alguien se una
  EN_PAREJA,         // Pertenece a una pareja con las dos tareas
  LIDER_SOLITARIA    // Es líder de una pareja que la otra tarea ya abandonó (todavía no se disolvió)
} estado_pareja_t;

typedef struct {
	task_state_t sched_state;
	uint32_t eax;
	uint32_t ebx;
	uint32_t ecx;
	uint32_t edx;
	uint32_t esi;
	uint32_t edi;
	uint32_t esp;
	uint32_t ebp;
	uint32_t eip;
	uint32_t eflags;
	uint32_t cr3;

	// Agrego campos para el parcial parejas
	estado_pareja_t estado_pareja;   // situación de la tarea en el sistema de parejas
	task_id pareja;                  // id de la otra tarea de la pareja (0 si no tiene)
	bool lider;                      // true si es la líder (la que creó la pareja)
	bool abandono_pendiente;         // true si es líder y está bloqueada en abandonar_pareja
} task_t;

// El tamaño de task_t pasa de 48 a 56 bytes, como lo usamos en assembly para indexar tasks[]
// (imul eax, 12 * 4 en save_current_task_context y switch_to_usermode) hay que actualizarlo a 14 * 4.

// En create_task los campos nuevos se inicializan en:
//    .estado_pareja = SIN_PAREJA,
//    .pareja = 0,
//    .lider = false,
//    .abandono_pendiente = false

// No hace falta un estado nuevo en task_state_t: para bloquear una tarea alcanza con sched_disable_task
// (TASK_PAUSED) y para desbloquearla con sched_enable_task (TASK_RUNNABLE).


// Syscalls

// Hay que agregar las entradas en la idt en el archivo idt.c. Son de nivel 3 porque deben poder ser
// llamadas por las tareas de usuario.

  // Syscalls
  IDT_ENTRY3(90);    // crear_pareja
  IDT_ENTRY3(91);    // juntarse_con
  IDT_ENTRY3(92);    // abandonar_pareja

// Luego hay que implementar las definiciones de las rutinas de atención en el archivo isr.asm

// La syscall crear_pareja es bloqueante: la tarea no vuelve a ejecutarse hasta que otra se una. Por eso
// guardo el contexto en tasks[] y hago el cambio de tarea. Si la solicitud se ignora (ya pertenecía a una
// pareja) el handler devuelve false y se retoma la misma tarea de inmediato, sin pasar por el scheduler.

// ;; Rutina de atención de crear_pareja
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que llamó

//     call crear_pareja_handler        ; llamo al handler en C (al = 1 si la tarea quedó bloqueada)

//     test al, al
//     jz .retomar                      ; no se bloqueó -> vuelve la misma tarea de inmediato

//     call sched_next_task             ; se bloqueó -> realizo el cambio de tarea

//     .retomar:
//     jmp switch_to_usermode           ; Cargo el contexto de tasks[current_task] y hace iret

// Devuelve true si la tarea quedó bloqueada y false si se ignoró la solicitud
bool crear_pareja_handler(){

  // Si ya pertenece a una pareja se ignora la solicitud. pareja_de_actual() cubre a las tareas que tienen
  // pareja y es_lider cubre a la líder solitaria (su pareja todavía no se disolvió)
  if (pareja_de_actual() != 0 || es_lider(current_task)){
    return false;
  }

  conformar_pareja(0);                 // La tarea actual queda disponible para ser emparejada (y es la líder)

  sched_disable_task(current_task);    // No vuelve a ejecutarse hasta que otra tarea se una
  return true;
}

// La syscall juntarse_con no es bloqueante: la tarea retoma al volver de la interrupción. Recibe id_tarea
// en EDI y devuelve el resultado en EAX.

// ;; Rutina de atención de juntarse_con
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     pushad                       ; Guardo el contexto de la tarea que llamó

//     push edi                     ; edi = id_tarea (líder de la pareja)
//     call juntarse_con_handler    ; llamo al handler en C
//     add esp, 4                   ; saco el parámetro de la pila

//     mov [esp + 28], eax          ; piso el EAX guardado por pushad con el resultado (si no, popad lo pisa)

//     popad                        ; Cargo el contexto de la tarea que llamó
//     iret                         ; Vuelvo a la misma tarea

// Devuelve 0 si se conformó la pareja y 1 si se ignoró la solicitud
int juntarse_con_handler(int id_tarea){

  // Si ya pertenece a una pareja se ignora la solicitud
  if (pareja_de_actual() != 0 || es_lider(current_task)){
    return 1;
  }

  // Si id_tarea no es una tarea válida o no estaba creando una pareja se ignora la solicitud
  if (id_tarea <= 0 || id_tarea >= MAX_TASKS || !aceptando_pareja(id_tarea)){
    return 1;
  }

  conformar_pareja(id_tarea);      // Se conforma la pareja: id_tarea es la líder

  sched_enable_task(id_tarea);     // La líder estaba bloqueada en crear_pareja: vuelve a ser RUNNABLE

  // No mapeo nada: cada página se mapea en las dos tareas cuando alguna la accede por primera vez (page fault)
  return 0;
}

// La syscall abandonar_pareja es bloqueante solo en el caso de la líder que todavía tiene pareja. Uso el
// mismo mecanismo que en crear_pareja: el handler devuelve true si la tarea quedó bloqueada.

// ;; Rutina de atención de abandonar_pareja
// ;; -------------------------------------------------------------------------- ;;
// global _isr92
// _isr92:

//     call save_current_task_context   ; Guardo el contexto de la tarea que llamó

//     call abandonar_pareja_handler    ; llamo al handler en C (al = 1 si la tarea quedó bloqueada)

//     test al, al
//     jz .retomar                      ; no se bloqueó -> vuelve la misma tarea de inmediato

//     call sched_next_task             ; se bloqueó -> realizo el cambio de tarea

//     .retomar:
//     jmp switch_to_usermode           ; Cargo el contexto de tasks[current_task] y hace iret

// Le saca a una tarea el acceso a los 4MB compartidos, desmapeando de su cr3 las páginas que tenía mapeadas.
// mmu_unmap_page ya hace tlbflush.
void quitar_acceso_region(uint32_t cr3){
  desmapear_rango(cr3, PAREJA_MEM_START_VIRTUAL, PAREJA_MEM_SIZE);
}

// Devuelve true si la tarea quedó bloqueada y false si no
bool abandonar_pareja_handler(){

  task_id pareja = pareja_de_actual();

  // Caso 1: no pertenece a ninguna pareja -> no pasa nada
  if (pareja == 0 && !es_lider(current_task)){
    return false;
  }

  // Caso 2: pertenece a una pareja y no es su líder -> abandona y pierde el acceso a la región
  if (!es_lider(current_task)){

    romper_pareja();                 // La actual queda sin pareja y la líder queda como líder solitaria
    quitar_acceso_region(rcr3());

    // Si la líder estaba bloqueada esperando que yo abandone, ahora termina su abandono: 
    // pierde el acceso a la región, queda sin pareja y vuelve a ejecutarse
    if (tasks[pareja].abandono_pendiente){
      tasks[pareja].abandono_pendiente = false;
      tasks[pareja].estado_pareja = SIN_PAREJA;
      tasks[pareja].lider = false;
      quitar_acceso_region(tasks[pareja].cr3);
      sched_enable_task(pareja);
    }

    return false;
  }

  // Caso 3: es la líder y la otra tarea todavía no abandonó -> queda bloqueada hasta que abandone.
  // Todavía NO pierde el acceso ni se rompe la pareja: eso lo hace la otra tarea cuando abandona (caso 2)
  if (pareja != 0){
    tasks[current_task].abandono_pendiente = true;
    sched_disable_task(current_task);
    return true;
  }

  // Caso 4: es líder solitaria (la otra tarea ya abandonó) -> no hay a quien esperar, la pareja se 
  // queda sin participantes y la líder pierde el acceso a la región
  romper_pareja();
  quitar_acceso_region(rcr3());
  return false;
}


// Memoria compartida bajo demanda: Page Fault

// Como la región se asigna bajo demanda, hay que modificar la rutina de atención del Page Fault y su handler
// en C. La rutina es la misma que la del TP, pero si el handler devuelve false (acceso inválido) en vez de
// colgar el sistema se desaloja a la tarea.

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
//       jnz .fin                  ; true -> era el área on-demand o la región de parejas, ya se mapeó

//     ; Acá solo llegamos si el acceso fue inválido: el handler ya pausó la tarea

//     call sched_next_task         ; realizo el cambio de tarea

//     jmp switch_to_usermode       ; Cargo el nuevo contexto desde tasks[]     

//     .fin:
//       popad
//       add esp, 4                ; error code
//       iret                      ; reintenta la instrucción que falló

bool page_fault_pareja(vaddr_t virt);

// Devuelve true si se atendió el page fault y puede continuar la ejecución 
// y false si no se pudo atender
bool page_fault_handler(vaddr_t virt) {
  print("Atendiendo page fault...", 0, 0, C_FG_WHITE | C_BG_BLACK);

  // Caso 1: on-demand del TP (rango fijo)
  if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
      virt <= ON_DEMAND_MEM_END_VIRTUAL) {
    mmu_map_page(rcr3(), virt, ON_DEMAND_MEM_START_PHYSICAL,
                 MMU_P | MMU_U | MMU_W);
    return true;
  }

  // Caso 2: región compartida de las parejas
  if (virt >= PAREJA_MEM_START_VIRTUAL &&
      virt <= PAREJA_MEM_END_VIRTUAL) {
    if (page_fault_pareja(virt)){
      return true;
    }
  }

  sched_disable_task(current_task);    // Acceso inválido: pauso la tarea
  return false;
}

// Atiende un page fault dentro de la región compartida. Corre con el CR3 de la tarea que produjo el
// fault, así que rcr3() es el suyo.
bool page_fault_pareja(vaddr_t virt){

  vaddr_t  pagina = virt & ~0xFFF;     // base de la página que falló
  uint32_t cr3    = rcr3();
  task_id  pareja = pareja_de_actual();

  // Si la tarea no pertenece a ninguna pareja no tiene acceso a la región
  if (pareja == 0 && !es_lider(current_task)){
    return false;
  }

  // Si la página YA está mapeada en el CR3 de quien falló, no es un fault por falta de página sino una
  // violación de permisos: es la no líder intentando escribir en una página que tiene como solo lectura
  // (da igual si la mapeó su propio page fault o el de la líder). No hay nada que resolver.
  if (mmu_is_page_mapped(cr3, pagina)){
    return false;
  }

  // Caso líder solitaria: la otra tarea ya abandonó, así que no hay con quién compartir. La página es
  // solo para ella: pido una física nueva, la mapeo con escritura y la limpio (zero_page recibe una
  // dirección VIRTUAL, por eso primero mapeo y después limpio).
  if (pareja == 0){
    mmu_map_page(cr3, pagina, mmu_next_free_user_page(), MMU_P | MMU_U | MMU_W);
    zero_page(pagina);
    return true;
  }

  // Caso en pareja: es el primer acceso de la pareja a esa página (si alguna de las dos ya la hubiera
  // tocado, estaría mapeada en ambas y no habría fault por falta de página). Se mapea de una en las DOS
  // tareas, sin importar cuál falló: la líder con escritura y la otra solo lectura.
  // mapear_compartida pide la física nueva, la limpia y la mapea en los dos CR3.
  uint32_t cr3_lider = es_lider(current_task) ? cr3 : tasks[pareja].cr3;
  uint32_t cr3_otra  = es_lider(current_task) ? tasks[pareja].cr3 : cr3;

  mapear_compartida(cr3_lider, pagina, MMU_P | MMU_U | MMU_W,
                    cr3_otra,  pagina, MMU_P | MMU_U);

  return true;
}


// Ejercicio 2: (20 puntos)

// Implementar conformar_pareja(task_id tarea) y romper_pareja()

// Informa al sistema que la tarea actual y la pasada por parámetro deben ser emparejadas. 
// Al pasar 0 por parámetro, se indica al sistema que la tarea actual está disponible para ser emparejada.
void conformar_pareja(task_id tarea){

  task_t* actual = &tasks[current_task];

  // La tarea actual queda disponible para ser emparejada: es la que crea la pareja, o sea la líder
  if (tarea == 0){
    actual->estado_pareja = CREANDO_PAREJA;
    actual->pareja = 0;
    actual->lider = true;
    return;
  }

  // La tarea actual se une a la pareja que estaba creando "tarea"
  task_t* lider = &tasks[tarea];

  actual->estado_pareja = EN_PAREJA;
  actual->pareja = tarea;
  actual->lider = false;

  lider->estado_pareja = EN_PAREJA;
  lider->pareja = current_task;        // lider->lider ya estaba en true desde que creó la pareja
}

// Indica al sistema que la tarea actual ya no pertenece a su pareja actual. 
// Si la tarea actual no estaba en pareja, no tiene efecto.
void romper_pareja(){

  task_t* actual = &tasks[current_task];

  if (actual->estado_pareja == SIN_PAREJA){
    return;
  }

  // Si la otra tarea sigue en la pareja, se queda sola. Como la líder solo sale de la pareja después de
  // la otra (abandonar_pareja la bloquea), la que queda sola siempre es la líder.
  if (actual->estado_pareja == EN_PAREJA){
    task_t* otra = &tasks[actual->pareja];
    otra->estado_pareja = LIDER_SOLITARIA;
    otra->pareja = 0;
  }

  actual->estado_pareja = SIN_PAREJA;
  actual->pareja = 0;
  actual->lider = false;
  actual->abandono_pendiente = false;
}


// Ejercicio 3: (10 puntos)

// Implementar pareja_de_actual(), es_lider(task_id tarea) y aceptando_pareja(task_id tarea)

// Si la tarea actual está en pareja devuelve el task_id de su pareja, o devuelve 0 si la tarea actual 
// no está en pareja.
task_id pareja_de_actual(){

  if (tasks[current_task].estado_pareja == EN_PAREJA){
    return tasks[current_task].pareja;
  }

  return 0;      // Sin pareja, creando una o líder solitaria: no tiene a la otra tarea
}

// Indica si la tarea pasada por parámetro es lider o no.
bool es_lider(task_id tarea){
  return tasks[tarea].lider;
}

// Si la tarea pasada por parámetro está en un estado que le permita formar pareja devuelve 1, si no devuelve 0.
bool aceptando_pareja(task_id tarea){
  return tasks[tarea].estado_pareja == CREANDO_PAREJA;
}


// -----------------------------------------------------------------------------------------------------------------

// Parte 2: monitoreo de la memoria de las parejas (20 pts)

// Ejercicio 4:

// Escribir la función uso_de_memoria_de_las_parejas, la cual permite averiguar cuánta memoria está siendo
// utilizada por el sistema de parejas.

// Recorro tasks[] y por cada pareja recorro las 1024 páginas de la región mirando las tablas de páginas de
// su LÍDER: sumo 4 KiB por cada página mapeada. Alcanza con mirar a la líder porque cada página se mapea
// en las dos tareas a la vez (misma virtual, misma física), entonces la no líder nunca tiene una página
// que la líder no tenga. Así tampoco se cuenta dos veces el mismo espacio de memoria.

// Toda pareja tiene exactamente una líder, incluidas las líderes solitarias (que además conservan las
// páginas que mapearon solas). Las parejas que quedaron sin participantes no se cuentan porque ninguna
// tarea quedó como líder y la región ya se desmapeó.

// Corre en nivel 0 porque lee tasks[] y las tablas de páginas de todas las tareas. No hace falta cambiar
// de CR3: los directorios y tablas están en páginas del kernel (identity mapping).

// Devuelve la cantidad de bytes en uso
uint32_t uso_de_memoria_de_las_parejas(){

  uint32_t uso = 0;

  for (int i = 0; i < MAX_TASKS; i++){

    if (!es_lider(i)){       // Solo las líderes, así cada pareja se cuenta una sola vez
      continue;
    }

    for (uint32_t p = 0; p < PAREJA_CANT_PAGINAS; p++){

      vaddr_t pagina = PAREJA_MEM_START_VIRTUAL + p * PAGE_SIZE;

      if (mmu_is_page_mapped(tasks[i].cr3, pagina)){
        uso += PAGE_SIZE;
      }
    }
  }

  return uso;
}
