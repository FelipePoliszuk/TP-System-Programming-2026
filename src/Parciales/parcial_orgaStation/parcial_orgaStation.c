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

#define BACK_BUFFER_DIR     0xBE0BE000
#define FRONT_BUFFER_DIR    0xB8000
#define BUFFER_SIZE         65536   // 64 KiB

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
// dibujar en pantalla. Si en el momento en el que se esta dibujando, se despacha la interrupcion 
// vblank, entonces se debe incrementar el contador droppedFrames. 

// c) Una vez que la syscall tiene IF = 1, la puede interrumpir cualquier interrupción externa como 
// el vblank, el reloj o el teclado. 


// Ejercicio 2 (25 puntos)

// El sistema debe permitir que el kernel tenga acceso al back buffer en todo momento, mientras que 
// el código de usuario no debe poder escribir de manera directa en el back buffer. 

// ¿Cómo se debe modificar el sistema para lograr esto? 

// Para lograr que el kernel tenga acceso al back buffer y el usuario no, el mecanismo a utilizar
// es la Paginación administrando los niveles de privilegio.
// Las modificaciones necesarias son:

//   Mapeo de memoria: se deben mapear 16 páginas (64 KiB / 4 KiB por página = 16 páginas)
//   apuntando a la dirección física base 0xBE0BE000. Este mapeo debe hacerse en el directorio
//   de páginas del kernel (mmu_init_kernel_dir) y también en el de cada tarea (mmu_init_task_dir),
//   porque las syscalls se ejecutan con el CR3 de la tarea que las llamó:
//
//     for (uint32_t i = 0; i < 16; i++) {
//       mmu_map_page(cr3, 0xBE0BE000 + i * PAGE_SIZE, 0xBE0BE000 + i * PAGE_SIZE, MMU_P | MMU_W);
//     }
//
//   Gestión de privilegios: en las entradas del Page Directory (PDE) y de la Page Table (PTE)
//   se deja el bit U/S (User/Supervisor) en 0 (Supervisor), es decir, sin MMU_U.
//
//   Efecto: la memoria queda exclusiva del kernel. Si el código de usuario intenta acceder a
//   esa dirección virtual, el hardware lo impide lanzando una excepción de Page Fault (#PF).
//   Como las syscalls corren con nivel de privilegio 0, pueden escribir en el buffer sin
//   restricciones.
//
//   Estas 16 páginas no deben formar parte del pool de páginas libres del kernel ni del usuario,
//   porque es memoria fija de dispositivo.


// En base a las modificaciones propuestas, 
// ¿cuál es la dirección virtual del back buffer? Recordar que el back buffer ocupa 64KiB.

// Se elige mapearla con identity mapping (dirección virtual = dirección física), por lo que la
// dirección virtual del back buffer es 0xBE0BE000 (el rango va de 0xBE0BE000 a 0xBE0CDFFF).
// Esta zona queda fuera del identity mapping inicial del kernel (que cubre solo los primeros
// 4 MB), por eso hay que mapearla explícitamente.


// Ejercicio 3 (15 puntos)

void draw_primitive_to(vaddr_t dest, uint32_t type, uint32_t point, uint32_t data);

// devuelve el task_id de la tarea que tiene el control de la pantalla actualmente, o -1 si la pantalla no tiene dueño.
task_id dueño_pantalla(); 

// Para implementar la syscall draw_primitive primero debemos implementar la rutina de atención 
// en el archivo isr.asm. (La entrada en la idt ya fue definida anteriormente en el ej 1)

// La syscall no es bloqueante y la tarea retoma al volver de la interrupción. Es decir, no se libera el control
// automaticamente al volver de la rutina, sino que hace falta llamar a la syscall draw_end() para hacerlo.

// global _isr91
// _isr91:
//     pushad                       ; guarda el contexto de la tarea que llamó

//     sti                          ; activo interrupciones para que la syscall pueda ser interrumpida

//     ;parámetros para el handler en orden inverso

//     push edi                     ; edi = data
//     push esi                     ; esi = point
//     push edx                     ; edx = type

//     call draw_primitive          ; llamo al handler en C

//     add esp, 12                  ; saca los parámetros de la pila

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea


void draw_primitive(uint32_t type, uint32_t point, uint32_t data){
  
  // Si la tarea que invoca la syscall no tiene el control actual de la pantalla ignora la solicitud
  if (dueño_pantalla() != current_task){ 
    return;
  }

  draw_primitive_to(BACK_BUFFER_DIR, type, point, data);
}


// Ejercicio 4 (20 puntos)

// Explicar todas las modificaciones al sistema necesarias para implementar la interrupción de hardware asociada al vblank. Esta interrupción debe:

    // Revisar si el back buffer está listo para ser copiado.
    // Si lo está, realizar la copia del back buffer al front buffer.
    // Si no lo está, aumentar el contador droppedFrames . Comentar cómo se inicializa esta variable y dónde se declara.

// Se puede asumir resuelta la siguiente función, que de usarse debe ser implementada en un ejercicio posterior. Su uso no es obligatorio pero es fuertemente recomendado:

    // bool está_pantalla_lista() que indica si el back buffer está listo para ser copiado al front buffer o no (es decir: si ninguna tarea controla la pantalla).

bool está_pantalla_lista();

// Para implementar la interrupción de hardware vblank primero debemos definir la entrada en la idt 
// como entrada de nivel 0.

  IDT_ENTRY0(41);   // vblank();


// Luego debemos implementar la rutina de atención en el archivo isr.asm.

// global _isr41
// _isr41:
//     pushad                       ; guarda el contexto de la tarea que se estaba ejecutando

//     call pic_finish2             ; Le decimos al PIC que vamos a atender la interrupción
//     call vblank_handler          ; llamo al handler en C

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea

// Inicializamos la variable droppedFrames en 0 al principio de un archivo en c como screen.c
uint32_t droppedFrames = 0;

void vblank_handler(){

  // Si el back buffer está listo para ser copiado realizar la copia al front buffer.
  if (está_pantalla_lista()){ 
    
    copiar_back_a_front();

  } else {  // Si no esta listo aumento droppedFrames
    droppedFrames ++;
  }
}

// Como el back buffer ya está mapeado en todos los directorios (ej. 2) y el front buffer
// está dentro del identity mapping del kernel, no hace falta mapear nada. Por eso, en lugar
// de modificar copy_page, definimos una función que copia directamente los 64 KiB
// (16 páginas) del back buffer al front buffer. Corre con el CR3 de la tarea interrumpida.
void copiar_back_a_front(void) {
  uint32_t *src = (uint32_t *)BACK_BUFFER_DIR;
  uint32_t *dst = (uint32_t *)FRONT_BUFFER_DIR;
  for (uint32_t i = 0; i < BUFFER_SIZE / 4; i++) {
    dst[i] = src[i];
  }
}


// Ejercicio 5 (20 puntos)

// Le da control de la pantalla a la tarea actual (si ninguna tarea la controla). 
// Si logra su cometido devuelve true, si no false (otra tarea ya tenía el control).
bool tomar_control_pantalla();  

// Libera la pantalla si quién la llama es la tarea que tiene control de la pantalla actualmente. 
// Si logra su cometido devuelve true, si no false (la tarea actual no tenía el control).
bool liberar_pantalla();       

// Devuelve el task_id de la tarea que tiene el control de la pantalla actualmente, o -1 si la pantalla no tiene dueño. 
task_id dueño_pantalla();       


// Para implementar estas syscalls debemos implementar la rutina de atención de ambas
// en el archivo isr.asm. (La entrada en la idt de ambas ya fue definida anteriormente en el ej 1).

//   global _isr90
// _isr90:
//     call save_current_task_context   ; Guarda el contexto de la tarea

//     call draw_start_handler          ; llama al handler en c

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá


// global _isr92
// _isr92:
//     pushad                       ; guarda el contexto de la tarea que llamó

//     call draw_end_handler        ; llama al handler en C

//     popad                        ; restaura el contexto de la tarea
//     iret                         ; vuelve a la misma tarea

// Habria que agregar un array que simularía una cola de espera donde las tareas esperan hasta 
// tener el control de la pantalla

// Cola de espera (circular) para las tareas que esperan la pantalla
task_id cola[MAX_TASKS];
uint8_t cola_inicio = 0;   // índice de la primera tarea de la cola
uint8_t cola_cant = 0;     // cuántas tareas están esperando

void agregar_a_cola(task_id task) {
  cola[(cola_inicio + cola_cant) % MAX_TASKS] = task;
  cola_cant++;
}

// Devuelve la tarea que lleva más tiempo esperando, o -1 si no hay ninguna
task_id sacar_de_cola() {
  if (cola_cant == 0) {
    return -1;
  }

  task_id task = cola[cola_inicio];
  cola_inicio = (cola_inicio + 1) % MAX_TASKS;
  cola_cant--;

  return task;
}

// Asumimo que una tarea no llama a draw_start si ya tiene el control, sino se agregaria varias veces a la cola
void draw_start_handler() {
  // Si la pantalla ya tiene dueño, la tarea se pausa y espera en la cola
  if (!tomar_control_pantalla()) {
    sched_disable_task(current_task);
    agregar_a_cola(current_task);
  }
}

void draw_end_handler() {
  // Si la tarea no tenía el control, se ignora la solicitud
  if (!liberar_pantalla()){
    return;
  }

  // Si alguien esperaba, se le da el control y se la vuelve a habilitar
  task_id siguiente = sacar_de_cola();
  if (siguiente != -1) {
    pantalla_dueño = siguiente;       
    sched_enable_task(siguiente);
  }
}


// Ejercicio 6 (5 puntos)

task_id pantalla_dueño = -1;

bool está_pantalla_lista(){

  if (dueño_pantalla() == -1){
    return true;
  }
  return false;
}

bool tomar_control_pantalla(){

  if (dueño_pantalla() == -1){
    pantalla_dueño = current_task;
    return true;
  }

  return false;
}

bool liberar_pantalla(){
  
  if (dueño_pantalla() == current_task){
    pantalla_dueño = -1;
    return true;
  }

  return false;
}

task_id dueño_pantalla(){
  return pantalla_dueño; 
}