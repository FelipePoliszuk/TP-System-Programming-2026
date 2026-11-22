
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
#include "pic.c"
#include "pic.h"

typedef uint8_t task_id;

#define DIR_PYH_BUFF_ENTRADA    0xFAC000       // Ocupa  (64 KiB) (16 páginas)
#define DIR_PYH_BUFF_SALIDA     0xFAC10000     // Ocupa   32 bits
#define DIR_VIR_BUFF_ENTRADA    0x05500000     // Ejercicio a

#define DIR_VIR_MAPA            0x0C0FE000     // Ocupa  (4KiB)   (1 página)
 
task_id idx_TPU_owner;      // Indica el dueño actual de la TPU (0 si nadie)


// Ejercicio 1 (10 puntos)

void make_task_TPU_owner(task_id new_owner){
    
    task_t* tarea = &tasks[new_owner];

    idx_TPU_owner = new_owner;

    mapear_rango(tarea->cr3, DIR_VIR_BUFF_ENTRADA, DIR_PYH_BUFF_ENTRADA, 64 * 1024, MMU_P | MMU_W | MMU_U);
}

// Mapea [virt_inicio, virt_inicio+tam) a [fis_inicio, fis_inicio+tam) en cr3.
// virt_inicio y fis_inicio alineadas a página; tam múltiplo de 4 KiB.
void mapear_rango(uint32_t cr3, vaddr_t virt_inicio, paddr_t fis_inicio, uint32_t tam, uint32_t attr) {
    for (uint32_t off = 0; off < tam; off += PAGE_SIZE) {
        mmu_map_page(cr3, virt_inicio + off, fis_inicio + off, attr);
    }
}

// virt_buf_entrada = 0x05500000.

// - Fuera de los primeros 4 MiB: esa tabla de páginas (identity mapping del
//   kernel) la comparten todas las tareas y es de supervisor.
// - Alineada a página; sus 16 páginas (0x05500000–0x0550FFFF) no se pisan con
//   el código, la pila ni el mapa de decisiones.
// - Es la misma para todas las tareas; la exclusividad la da que solo el
//   dueño la tiene mapeada.


// Ejercicio 2 (20 puntos)

// Se llama a make_task_TPU_owner por primera vez cuando la primera tarea intenta escribir en el buffer.
// En el momento que intenta escribir, salta el page fault.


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
//       jnz .fin                  ; true -> era el área on-demand, ya se mapeó

//     .ring0_exception:
//     ; Acá solo deberíamos llegar si ocurrió un page fault fuera del area compartida.
//       call kernel_exception
//       jmp $

//     .fin:
//       popad
//       add esp, 4                ; error code
//       iret

// Devuelve true si se atendió el page fault y puede continuar la ejecución 
// y false si no se pudo atender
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

//   Agrego caso para acceso buffer de la TPU
  if (virt >= DIR_VIR_BUFF_ENTRADA &&
      virt < DIR_VIR_BUFF_ENTRADA + (64 * 1024)) {
        // Hago dueño a la tarea que intento escribir y ademas le mapeo el buffer de entrada
        make_task_TPU_owner(current_task);
        return true;

      }
  

  return false;
}

// Este llamado lo realiza el procesador, al ver que la dirección en la que está intentando escribir la tarea
// no está mapeado en ese cr3, salta la excepcion _isr14.


// Ejercicio 3 (20 puntos)

// Primero debemos agregar una entrada en la idt para esta syscall, va a ser la entrada 90 
// y la voy a llamar "stop". Debe ser de nivel 3 ya que los NPCs deben poder llamar a 
// esta syscall

void idt_init() {
    // ...
    IDT_ENTRY3(90);     // Syscall stop
    // ...
}

// Luego debemos implementar en el archivo isr.asm la rutina de atención de esta syscall. La misma es
// de tipo bloqueante, debido a que en el momento en el que llama a la rutina, la tarea queda en pausa.
// Esto debido a que dice que no se debe devolver el control a la tarea, recién cuando la TPU termine de 
// procesar y haga la interrupción, se volverá a habilitar

// ;; Rutina de atención de stop
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamo

//     call stop_handler                ; llamo al handler en C

//     call sched_next_task             ; realizo el cambio de tarea

//     jmp switch_to_usermode           ; Cargo el nuevo contexto desde tasks[]        
    

void stop_handler(){
    
    if (current_task != idx_TPU_owner){
        return;   // ignoro: no es la dueña
    } 

    // Aviso a la TPU que comience a procesar
    outb(0x1E0, 0xAA);

    // Pauso a la tarea que me llamo
    sched_disable_task(current_task);
}

// Ejercicio 4 (15 puntos)

void free_TPU(){

    task_t* tarea_dueño = &tasks[idx_TPU_owner];

    desmapear_rango(tarea_dueño->cr3, DIR_VIR_BUFF_ENTRADA, 64 * 1024);

    sched_enable_task(idx_TPU_owner);

    // Libero la TPU asignando como 0 al dueño
    idx_TPU_owner = 0;     
}

/**
 * Desmapea todas las páginas mapeadas del rango [virt_inicio, virt_inicio + tam)
 * en el cr3 dado. Las que nunca se mapearon se saltean 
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

// Ejercicio 5 (10 puntos)

// Para implementar esta rutina de atención primero debemos agregar la entrada correspondiente
// en la IDT. Esta es de nivel 0 debido a que es una interrupción externa. El vector será el 43, 
// debido al remapeo del PIC. PIC2 = 40 + n. (40 + 3 = 43)

void idt_init() {
    // ...
    IDT_ENTRY0(43);     // IRQ 3
    // ...
}

// Luego implementamos la rutina de atención correspondiente en el archivo isr.asm

// ;; Rutina de atención del IRQ 3
// ;; -------------------------------------------------------------------------- ;;
// global _isr43
// _isr43:

//     pushad                   ; Guardo el contexto de la tarea que fue interrumpida

//     call pic_finish2         ; Le decimos al PIC que vamos a atender la interrupción

//     call free_TPU            ; llamo al handler en C
    
//     popad                    ; Cargo el contexto de la tarea que fue interrumpida
 
//     iret                     ; Vuelvo a la tarea que fue interrumpida

// El rol que cumple dentro de mi solución esta rutina es avisar que la TPU terminó de procesar 
// los datos del buffer de entrada:
    // LLama a la función que implementamos en el ejercicio 4, liberando la TPU, desmapeando la
    // dirección virtual de entrada del buffer en el cr3 del dueño y habilitando la tarea para 
    // que cuando le toque en el scheduler, pueda leer el resultado en el buffer de salida

// Ejercicio 6 (15 puntos)

// Si una tarea no dueña de la TPU intenta escribir en el buffer de entrada, genera un Page Fault. Con el codigo 
// actual, esta tarea se convierte automaticamente en dueña de la TPU. Habría que modificar la rutina de atención
// del page fault para que maneje el caso en el que una tarea escribe y la TPU la estaba usando otra tarea.

// Podríamos modificar el handler del page fault de la siguiente manera:

int8_t cola_espera[MAX_TASKS];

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

//   Agrego caso para acceso buffer de la TPU
  if (virt >= DIR_VIR_BUFF_ENTRADA &&
      virt < DIR_VIR_BUFF_ENTRADA + (64 * 1024)) {
        
        if (idx_TPU_owner == 0){
            make_task_TPU_owner(current_task);
            return true;
        } else {
            encolar(&cola_espera, current_task);
            sched_disable_task(current_task);
            return false;
        }
      }

  sched_disable_task(current_task);
  return false;
}

// Luego también habría que modificar la rutina de atención en isr.asm: en la rama false de _isr14 reemplazo 
// kernel_exception + jmp $ por: popad, descartar el error code, save_current_task_context, sched_next_task 
// y jmp switch_to_usermode. Así una tarea que espera la TPU queda pausada con su EIP en la instrucción que 
// falló, y una inválida queda deshabilitada para siempre.

// Una tarea no dueña mientras espera que se libere la TPU se pausa y espera hasta que sea activada por 
// la interrupción IRQ3 y luego sea elegida por el scheduler. 

// Por lo tanto deberiamos modificar la función free_TPU para que habilite a la primera de la cola para que el
// scheduler la pueda seleccionar

void free_TPU(){

    task_t* tarea_dueño = &tasks[idx_TPU_owner];

    desmapear_rango(tarea_dueño->cr3, DIR_VIR_BUFF_ENTRADA, 64 * 1024);

    sched_enable_task(idx_TPU_owner);

    // Libero la TPU asignando como 0 al dueño
    idx_TPU_owner = 0;        

    if (!cola_vacia(cola_espera)){
        int8_t proximo = desencolar(cola_espera);
        make_task_TPU_owner(proximo);
        sched_enable_task(proximo);    
    }
}

// La tarea no comienza a escribir automaticamente en el buffer.
// Al volverse dueña queda habilitada y con el buffer mapeado, pero no está ejecutándose: 
// la que corre es la tarea que fue interrumpida por la IRQ de la TPU. Recién comienza a escribir 
// cuando el scheduler la selecciona. En ese momento se restaura su contexto, cuyo EIP apunta a la 
// instrucción que había causado el page fault, así que la reejecuta y ahora la escritura funciona 
// sin un nuevo fault.

// Ejercicio 7 (10 puntos)

// El acceso al buffer de entrada es exclusivo debido a que el unico momento en el que se mapea es cuando
// se hace dueño de la TPU a una tarea, y solamente hay un dueño al mismo tiempo. En el momento en el que salta
// la interrupcion IRQ3, esta se encarga de desmapear el buffer y continuar con la proxima tarea, de esta forma
// se mapea la entrada en la nueva tarea y sigue siendo completamente exclusivo.

// Para que las tareas tengan acceso al buffer de salida habría que mapearles como lectura la dirección
// física DIR_PYH_BUFF_SALIDA a una virtual a cada tarea. Esto podemos hacerlo en mmu_init_task_dir al 
// inicializar la tarea:  

#define VIRT_BUF_SALIDA 0x05600000

// En mmu_init_task_dir, al crear cada tarea:

// Mapa de decisiones: una física NUEVA por tarea → independientes entre sí.
paddr_t fis_mapa = mmu_next_free_user_page();
mmu_map_page(cr3, DIR_VIR_MAPA, fis_mapa, MMU_P | MMU_U);   // sin MMU_W → solo lectura

// Buffer de salida: la MISMA física para todas, solo lectura.
mmu_map_page(cr3, VIRT_BUF_SALIDA, DIR_PYH_BUFF_SALIDA, MMU_P | MMU_U);


// Para garantizar que todas las tareas tengan su propio mapa de decisiones en la dirección virtual  
// 0x0C0FE000, hay que mapear esa dirección a una dirección física distinta en cada tarea. De esta forma, 
// gracias a que cada tarea tiene un CR3 distinto, y una página física distinta, eso se traduce en mapas 
// de decisiones independientes entre sí. 
// Para que las tareas puedan leerlo pero no escribirlo hay que mapearlo con permisos de usuario y no de escritura 