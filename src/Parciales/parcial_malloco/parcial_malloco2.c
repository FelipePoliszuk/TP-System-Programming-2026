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

#define RES_DIR_VIR     0xA10C0000      // El área de memoria virtual reservable empieza en la dirección 0xA10C0000
typedef uint8_t task_id; 

// Ejercicio 1: (50 puntos)

// Funciones auxiliares:
void* malloco(size_t size);
uint8_t esMemoriaReservada(vaddr_t virt)
void chau(vaddr_t virt);
reservas_por_tarea* dameReservas(int task_id);
void garbage_collector();

// Principalmente debemos modificar la rutina de atención del page fault del TP y su handler

// ;; Rutina de atención de Page Fault
// ;; -------------------------------------------------------------------------- ;;
// global _isr14

// _isr14:
//     ; Estamos en un page fault.
//       pushad

//       mov eax, cr2              ; dirección virtual que causó el fault
//       push eax
//       call page_fault_handler2   ; bool page_fault_handler2(vaddr_t virt)
//       add esp, 4

//       test al, al
//       jnz .fin                    ; true -> era el área on-demand o memoriaReservada, ya se mapeó

//       popad
//       add esp, 4                  ; error code

//      save_current_task_context (no hace falta)
  
//       call sched_next_task        ; elige la próxima tarea (actualiza current_task)
//       jmp switch_to_usermode      ; carga tasks[current_task] y hace iret; no vuelve acá

//     .fin:
//       popad
//       add esp, 4                ; error code
//       iret


bool page_fault_handler2(vaddr_t virt) {
  print("Atendiendo page fault...", 0, 0, C_FG_WHITE | C_BG_BLACK);

  // Chequeemos si el acceso fue dentro del area on-demand
  // En caso de que si, mapear la pagina
  if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
      virt <= ON_DEMAND_MEM_END_VIRTUAL) {
    mmu_map_page(rcr3(), virt, ON_DEMAND_MEM_START_PHYSICAL,
                 MMU_P | MMU_U | MMU_W);
    return true;
  }

  // Agrego caso para parcial malloco
  if (esMemoriaReservada(virt)){
    paddr_t nueva_fisica = mmu_next_free_user_page();
    mmu_map_page(rcr3(), virt, nueva_fisica, MMU_P | MMU_U | MMU_W);
    zero_page(virt & ~0xFFF);
    return true;
  } else {
    
    sched_disable_task(current_task);
    reservas_por_tarea *reservas_tarea = dameReservas(current_task);

    for (size_t i = 0; i < reservas_tarea->reservas_size; i++){

      if (reservas_tarea->array_reservas[i].estado == 1){
        reservas_tarea->array_reservas[i].estado = 2;
      }
    }

    return false;
  }
  }


// Ejercicio 2: (25 puntos)

// Tiene que ser de nivel 0 porque accede a estructuras del kernel (las reservas de todas las tareas)
// y desmapea páginas en el CR3 de otras tareas (tasks[i].cr3), cosa que una tarea de nivel 3 no puede.

// Crearla con create_kernel_task: su cr3 es KERNEL_PAGE_DIR, usa selectores de código y datos de nivel 0, y tiene su propia pila de kernel. 
// No hace falta un directorio propio, porque el kernel ve sus estructuras en el identity mapping y las tablas de las tareas a través de tasks[i].cr3.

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
        .eip = (uint32_t)funcion,        // función del kernel
        .eflags = EFLAGS_IF,             // con interrupciones, para que el reloj la desaloje
        .cr3 = KERNEL_PAGE_DIR,          // usa el directorio del kernel
        .cs = GDT_CODE_0_SEL,            // RPL 0: switch_to_usermode toma la rama de nivel 0
        .sched_state = TASK_RUNNABLE,    // siempre habilitada: el scheduler la elige en su turno
    };

    return task_id;
}

// Agregar en task_t el campo cs (o el nivel), y una rama de nivel 0 en save_current_task_context / switch_to_usermode, 
// porque el iret a nivel 0 no desapila SS ni ESP.

// MAX_TASKS + 1 para hacerle lugar en tasks[]

// Un contador global de ticks, que se incrementa en _isr32 con call add_tick.

uint32_t ticks_gc = 0;          // global, en el kernel (ej.: sched.c)

// Suma un tick. La llama _isr32 en cada interrupción del reloj.
void add_tick(){
  ticks_gc++;
}

// ;; Rutina de atención del RELOJ
// ;; -------------------------------------------------------------------------- ;;
// global _isr32
// _isr32:

//     call save_current_task_context
    
//     call pic_finish1

//     call add_tick    // AGREGO

//     call next_clock
    
//     call sched_next_task

//     call tasks_tick ; DESCOMENTAR (Parte 4: Tareas)

//     call tasks_screen_update ; DESCOMENTAR (Parte 4: Tareas)

//     jmp switch_to_usermode 

void garbage_collector(){
  while (true){
    if (ticks_gc >= 100){
      ticks_gc = 0;
      for (size_t i = 0; i < MAX_TASKS; i++){
        
        reservas_por_tarea *reservas_tarea = dameReservas(i);
        task_t* tarea = &tasks[i];      

        for (size_t j = 0; j < reservas_tarea->reservas_size; j++){
          
          if (reservas_tarea->array_reservas[j].estado == 2){
            
            desmapear_rango(tarea->cr3, array_reservas[j].virt, array_reservas[j].tamanio);
            reservas_tarea->array_reservas[j].estado = 3;
          }
        }  
      }      
    }
  }
}


// Ejercicio 3: (25 puntos)

// a) Podría estar definida en el archivo tasks.c

// Contamos con un array alojado estáticamente en la memoria del kernel con elementos de tipo reservas_por_tarea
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

reservas_por_tarea array_reservas_por_tarea[MAX_TASKS];

// b) (10 puntos)

// Para implementar la syscall malloco debemos agregar la entrada en la idt. En este caso será de nivel 3 debido a que
// queremos que pueda ser llamada por tareas de nivel 3. 

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // malloco
  // ...

}

// Luego implementamos la rutina de atención en el archivo isr.asm. En este caso es no bloqueante 
// la syscall, es decir, volvemos a la tarea luego de hacer el pedido de la memoria.

// ;; Rutina de atención de malloco
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     pushad                           ; guarda el contexto de la tarea que llamó

// ;Asumo que el parametro llega por ebx
//     push ebx                         ; ebx = size

//     call malloco_handler             ; llama al handler en C

//     add esp, 4                       ; saco el parámetro de la pila

//     mov [esp + 28], eax              ; Devuelvo valor en EAX

//     popad                            ; restaura el contexto de la tarea
//     iret                             ; vuelve a la misma tarea


void* malloco_handler(size_t size){

  reservas_por_tarea *reservas_tarea = dameReservas(current_task);

  uint32_t memoria_total = memoriaTotal(current_task);
  if (memoria_total + size > 4 * 1024 * 1024){
    return NULL;
  }

  uint32_t direccion;
  // Si es primera reserva empiezo en RES_DIR_VIR
  if (reservas_tarea->reservas_size == 0){
    uint32_t direccion = RES_DIR_VIR;
    reservas_tarea->array_reservas[reservas_tarea->reservas_size].virt = direccion;
  } else {
  // Si no es primera la reserva 
    uint32_t direccion = RES_DIR_VIR + memoria_total;
    reservas_tarea->array_reservas[reservas_tarea->reservas_size].virt = direccion;
  }
  reservas_tarea->array_reservas[reservas_tarea->reservas_size].tamanio = size;
  reservas_tarea->array_reservas[reservas_tarea->reservas_size].estado = 1;
  reservas_tarea->reservas_size ++;

  return direccion; 
}

uint32_t memoriaTotal(task_id tarea_id){

  reservas_por_tarea *reservas_tarea = dameReservas(current_task);

  uint32_t total = 0;
  for (size_t i = 0; i < reservas_tarea->reservas_size; i++){

    uint8_t estado = reservas_tarea->array_reservas[i].estado;
    if (estado == 1 || estado == 2 || estado == 3){
      total += reservas_tarea->array_reservas[i].tamaño;
    }
  }

  return total;
}

// c) chau

// Al igual que en la syscall anterior, agregamos la entrada en la idt e implementamos 
// la rutina de atención correspondiente

void idt_init() {
  // ...
  IDT_ENTRY3(91);     // chau
  // ...

}

// En este caso tampoco es bloqueante 

// ;; Rutina de atención de chau
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     pushad                           ; guarda el contexto de la tarea que llamó

// ;Asumo que el parametro llega por ebx
//     push ebx                         ; ebx = virt

//     call chau_handler                ; llama al handler en C

//     add esp, 4                       ; saco el parámetro de la pila

//     popad                            ; restaura el contexto de la tarea
//     iret                             ; vuelve a la misma tarea


void chau_handler(vaddr_t virt){

  reservas_por_tarea *reservas_tarea = dameReservas(current_task);

  for (size_t i = 0; i < reservas_tarea->reservas_size; i++){

    if (reservas_tarea->array_reservas[i].virt == virt){
      
      if (reservas_tarea->array_reservas[i].estado != 3){
        reservas_tarea->array_reservas[i].estado = 2;
      }
    }
  }  

}