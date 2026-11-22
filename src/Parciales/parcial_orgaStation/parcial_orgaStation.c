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

#define BACK_PHY_DIR  0xBE0BE000       // (64KiB) (16 páginas)
#define BACK_VIR_DIR  0xBE0BE000       // (64KiB) (16 páginas)

#define FRONT_PHY_DIR 0xB8000          // (64KiB) (16 páginas)

typedef uint8_t task_id; 

// Ejercicio 1 (15 puntos) 

// Describir los cambios necesarios para registrar las syscalls en el sistema.
// Las rutinas de atención se implementarán en puntos posteriores.

// Además, responder:

//    a) ¿Cómo se puede lograr que las syscalls “lentas”¹ puedan ser interrumpidas?
//    b) ¿Cuáles de las nuevas syscalls deben ser interrumpibles?
//    c) ¿Qué eventos pueden causar esas interrupciones?


// Para implementar estas syscalls en el sistema hay que agregar las entradas para
// cada una de ellas en la idt en el archivo idt.c

  // Syscalls
  IDT_ENTRY3(90);   // draw_start();
  IDT_ENTRY3(91);   // draw_primitive(type, point, data);
  IDT_ENTRY3(92);   // draw_end();

// Las tres son de nivel 3 porque deben poder ser llamadas por tareas de nivel 3. 
// Cada entrada tiene su rutina de atención (_isr90, _isr91 y _isr92) 
// que se implementará en puntos posteriores.

// a) Las syscalls lentas pueden ser interrumpidas siempre que IF = 1 en ese momento.
// De esta forma habría que activar las interrupciones dentro de esta syscall, 
// con sti por ejemplo, para que vblank pueda interrumpir. Esto es así porque todas las 
// interrupciones en el TP las definimos como interrupt gate (IDT_ENTRY3), que al entrar 
// se pone IF = 0 desactivando las interrupciones

// IDT_ENTRY0 e IDT_ENTRY3 son las dos interrupt gates y la unica diferencia entre ellas es solo el DPL.
// También esta la alternativa de registrar la syscall con una trap gate, que no baja IF al entrar.


// b) La syscall que debe ser interrumpible es draw_primitive(type, point, data) al ser la 
// syscall lenta y tardar varios ciclos de clock. Esta syscall es la que se utiliza para 
// dibujar en pantalla. Si llega el vblank mientras una tarea controla la pantalla 
// (por ejemplo, a mitad de un draw_primitive), no se copia y se incrementa droppedFrames

// c) Una vez que la syscall tiene IF = 1, la puede interrumpir cualquier interrupción externa como 
// el vblank, el reloj o el teclado. 


// Ejercicio 2 (25 puntos)

// El back buffer (física 0xBE0BE000) está fuera del identity mapping (primeros 4 MiB),
// así que el kernel no lo ve si no lo mapeamos.
// Como el kernel solo ve el CR3 activo, mapeo sus 16 páginas en el CR3 de CADA tarea
// (en mmu_init_task_dir, al crearla) y en el del kernel(mmu_init_kernel_dir), siempre en la misma virtual.
// Atributos: MMU_P | MMU_W, SIN MMU_U → supervisor: el kernel lee y escribe, las tareas no
// pueden acceder. Solo escriben con la syscall draw_primitive.
// Virtual del back buffer: 0xBE0BE000 (virtual = física; zona libre en todas las tareas).
mapear_rango(cr3, BACK_VIR_DIR, BACK_PHY_DIR, 64 * 1024, MMU_P | MMU_W);


// Ejercicio 3 (15 puntos)

// Funciones auxiliares:
void draw_primitive_to(vaddr_t dest, uint32_t type, uint32_t point, uint32_t data);

// devuelve el task_id de la tarea que tiene el control de la pantalla actualmente, 
// o -1 si la pantalla no tiene dueño.
task_id dueño_pantalla();

// La entrada en la idt la agregamos en el punto 1, ahora debemos encargarnos de implementar la rutina 
// de atención en el archivo isr.asm y posteriormente el handler en c.
// Esta syscall no es de tipo bloqueante, una vez que termina de escribir el, control vuelve a la misma tarea.

// // draw_primitive
// global _isr91
// _isr91:
//     pushad                           ; guarda el contexto de la tarea que se estaba ejecutando

//     sti                               ; Activo interrupciones 

//   ; Asumo que los parametros llegan por los siguientes registros y los pusheo en orden inverso 
//     push ebx                         ; ebx = data
//     push ecx                         ; ecx = point
//     push edx                         ; edx = type

//     call draw_primitive_handler      ; llama al handler en C

//     add esp, 12                      ; saco los parametro de la pila

//     popad                            ; restaura el contexto de la tarea que se estaba ejecutando
//     iret                             ; vuelve a la misma tarea


void draw_primitive_handler(uint32_t type, uint32_t point, uint32_t data){
  
  if (dueño_pantalla() != current_task){
    return;
  }
  
  draw_primitive_to(BACK_VIR_DIR, type, point, data);
}

// Ejercicio 4 (20 puntos)

// indica si el back buffer está listo para ser copiado al front buffer o no 
// (es decir: si ninguna tarea controla la pantalla).
bool está_pantalla_lista();

// Primero para implementar la interrupción de hardware asociada al vblank debemos agregar la entrada en la idt.c
// En este caso es la 41 y debe ser de nivel 0, ya que es una interrupción de hardware que no queremos que accedan 
// las tareas.

void idt_init() {

  // ...
  IDT_ENTRY0(41);       // vblank
  // ...

}

// // vblank
// global _isr41
// _isr41:
//     pushad                           ; guarda el contexto de la tarea que se estaba ejecutando

//     call pic_finish2                 ; Le decimos al PIC que vamos a atender la interrupción

//     call vblank_handler              ; llama al handler en C

//     popad                            ; restaura el contexto de la tarea que se estaba ejecutando
//     iret                             ; vuelve a la misma tarea


// Inicializamos la variable global droppedFrames en 0 en screen.c por ejemplo.
uint32_t droppedFrames = 0;

void vblank_handler(){

  if (está_pantalla_lista()){
    
    for (uint32_t i = 0; i < 16; i++){  // Copio las 16 páginas del back al front
      uint32_t offset = i * PAGE_SIZE;
      copy_page(FRONT_PHY_DIR + offset, BACK_PHY_DIR + offset);
    }
  } else {
    droppedFrames ++;
  }
}

// Ejercicio 5 (20 puntos)

// Nuevamente implementamos las rutinas de atención para ambas syscalls. En este caso la syscall draw_start
// puede ser de tipo bloqueante si es que no puede tomar el control de la pantalla porque ya está
// siendo usada por otra tarea. De esta manera queda en pausa hasta poder obtenerlo. Si puede obtenere el control
// lo hace y continua su ejecución.

// // draw_start
// global _isr90
// _isr90:
//     call save_current_task_context   ; guarda el contexto de la tarea llamadora

//     call draw_start_handler          ; llama al handler en C

//     test al, al
//     jz .salto

//     jmp switch_to_usermode           ; Vuelvo a la misma tarea

//  .salto:
//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá

typedef struct {
    int8_t  ids[MAX_TASKS];
    uint8_t inicio;      // posición del primero
    uint8_t cantidad;    // cuántos hay encolados
} cola_t;

cola_t cola;

bool draw_start_handler(){

  if (tomar_control_pantalla()){
    return true;
  } else{

    encolar(&cola, current_task);
    sched_disable_task(current_task);
    return false;
  }
}

// La syscall draw_end en cambio, es no bloqueante, vuelve a la misma tarea. 
// Esto es más una cuestión de diseño, podríamos hacer también que continue con la proxima tarea

// // draw_end
// global _isr92
// _isr92:
//     pushad                       ; guarda el contexto de la tarea que llamó

//     call draw_end_handler        ; llama al handler en C

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea


void draw_end_handler(){
    if (!liberar_pantalla()){
      return;  // no era dueña: se ignora
    }

    if (!cola_vacia(&cola)) {
        task_id proximo = desencolar(&cola);
        pantalla_dueño = proximo;             // se la reservo: ya es dueña
        sched_enable_task(proximo);           // vuelve de draw_start con la pantalla
    }
}

// Ejercicio 6 (5 puntos)

#define SIN_DUEÑO 0xFF
uint8_t pantalla_dueño = SIN_DUEÑO;

bool está_pantalla_lista(){

  if (dueño_pantalla() == SIN_DUEÑO){
    return true;
  } 
  return false;
}

bool tomar_control_pantalla(){

  if (dueño_pantalla() == SIN_DUEÑO){
    pantalla_dueño = current_task;
    return true;
  }
    return false;
}

bool liberar_pantalla(){

  if (dueño_pantalla() == current_task){
    pantalla_dueño = SIN_DUEÑO;
    return true;
  }
    return false;
}

task_id dueño_pantalla(){
  return pantalla_dueño;
}