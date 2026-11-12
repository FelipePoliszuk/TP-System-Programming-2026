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

// Cada tarea guarda en su task_t con qué tarea quiere intercambiar registros (su "intención de swap").
// Cuando una tarea llama a swap o a swap_now con un id destino, el kernel se fija si el destino tiene
// registrada la intención de intercambiar con ella:
//   - Si la tiene (coincidencia): se intercambian los registros, se borran las dos intenciones, se despierta
//     al destino y la tarea llamadora sigue ejecutando, ya con los registros del otro.
//   - Si no la tiene: la llamadora registra su intención y deja de ejecutar. Con swap queda bloqueada hasta
//     que alguien concrete el intercambio; con swap_now solo cede el turno y vuelve en la próxima ronda.

// Como el contexto de cada tarea vive en tasks[], intercambiar los registros es cruzar los campos eax, ebx,
// ecx, edx, esi y edi de tasks[a] y tasks[b]. Por eso las dos rutinas arrancan con save_current_task_context:
// así los registros de la llamadora quedan en tasks[current_task], el handler los cruza ahí y después
// switch_to_usermode carga lo que haya quedado. Con pushad / popad el intercambio se perdería, porque popad
// restauraría los registros viejos desde la pila.

// Las dos syscalls funcionan en conjunto porque comparten el mismo campo de intención: al buscar la
// coincidencia no importa si el destino la registró con swap o con swap_now. Lo único que las diferencia
// es si la tarea queda pausada o no, y cuánto dura la intención.

// La intención de swap_now dura una sola ronda. Para eso modifico sched_next_task: cada vez que el
// scheduler elige una tarea para ejecutar, le borra la intención. Una tarea que hizo swap_now sigue
// RUNNABLE, así que el scheduler la vuelve a elegir justo cuando pasó una ronda, y ahí su intención se
// borra sola. Una tarea bloqueada en swap está pausada, el scheduler nunca la elige y por eso su intención
// se mantiene hasta que alguien la concrete.

// Asunciones:
//   - La tarea 0 es la Idle y nunca intercambia registros, por eso el id 0 sirve como "sin intención".
//   - Los parámetros se pasan por registro: swap y swap_now reciben el id destino en EDI. No devuelven
//     nada (EAX es uno de los registros que se intercambian, así que no lo uso para devolver un resultado).
//   - Si el id destino es inválido (fuera de rango, la Idle, la propia tarea o un slot libre) la syscall
//     se ignora: no se registra nada y la tarea sigue ejecutando.
//   - Una tarea tiene una sola intención a la vez. No hace falta más: mientras tiene una intención
//     registrada no ejecuta (está pausada o cedió el turno), así que no puede pedir otra.
//   - Si dos tareas quedan bloqueadas en swap esperando a tareas que nunca las eligen, quedan bloqueadas
//     para siempre. Es responsabilidad de las tareas.
//   - Las entradas de la IDT son interrupt gates, así que los handlers corren con interrupciones
//     deshabilitadas y no hay que preocuparse por un tick del reloj en el medio de un intercambio.
//   - Si no hay otra tarea para correr, sched_next_task pasa a la Idle.
//   - Ej. 2: la variable de 0xC001C0DE ocupa 1 byte (uint8_t) y cada tarea tiene la suya, en una página
//     física propia que se mapea al crear la tarea. Ver el detalle en el ejercicio 2.

typedef int8_t task_id;

#define SWAP_SIN_DESTINO   0             // la tarea no tiene ninguna intención de swap registrada
#define SWAP_ESTADO_VIRT   0xC001C0DE    // variable que informa si se realizó el intercambio (ej. 2)

// Funciones auxiliares que ya tengo definidas en funciones_auxiliares.c
paddr_t garantizar_y_limpiar_pagina(uint32_t cr3, vaddr_t virt);            // si virt no está mapeada, le mapea una física nueva y limpia
void*   traducir_puntero_tarea(vaddr_t virt_tarea, int8_t task_id_tarea);   // puntero usable por el kernel a una virtual de otra tarea (NULL si no está mapeada)
void    liberar_puntero_tarea(void);                                        // deshace el mapeo temporal de traducir_puntero_tarea


// -----------------------------------------------------------------------------------------------------------------

// Ejercicio 1:

// a) Programar una syscall swap que permita intercambiar sus registros con la tarea destino de forma bloqueante.
// b) Programar una syscall swap_now que permita intercambiar sus registros con la tarea destino de forma
//    no bloqueante.


// Modificaciones a las estructuras del kernel

// Dentro del archivo task_defines.h agrego un campo en el struct task_t con la intención de swap de la tarea.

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

	// Agrego campos para el parcial swap
	task_id swap_destino;    // id de la tarea con la que quiere intercambiar registros (0 si no tiene intención)
} task_t;

// El tamaño de task_t pasa de 48 a 52 bytes (el int8_t queda alineado a 4), como lo usamos en assembly
// para indexar tasks[] (imul eax, 12 * 4 en save_current_task_context y switch_to_usermode) hay que
// actualizarlo a 13 * 4. El campo nuevo va al final para no mover los offsets de los registros.

// En create_task el campo nuevo se inicializa en:
//    .swap_destino = SWAP_SIN_DESTINO

// No hace falta un estado nuevo en task_state_t: para bloquear una tarea alcanza con sched_disable_task
// (TASK_PAUSED) y para desbloquearla con sched_enable_task (TASK_RUNNABLE).


// Modificación al scheduler: duración de la intención de swap_now

// En sched.c, cuando sched_next_task elige una tarea para ejecutar le borra la intención de swap. Es la
// única línea que agrego. Con esto vale siempre que una tarea que está ejecutando no tiene intención
// registrada, y la intención de swap_now dura exactamente una ronda:
//   - La tarea hace swap_now sin coincidencia, registra la intención y cede el turno (sigue RUNNABLE).
//   - Mientras corren las demás tareas la intención sigue registrada, así que cualquiera de ellas puede
//     concretar el intercambio llamando a swap o swap_now con su id.
//   - Cuando el scheduler vuelve a elegirla pasó una ronda: se le borra la intención y retoma. Si nadie
//     concretó el intercambio, no se va a concretar salvo que vuelva a llamar a swap_now.
// A la tarea bloqueada en swap no la afecta: está pausada y el scheduler no la elige, entonces su
// intención persiste hasta que otra tarea concrete el intercambio (y ahí se borra en el handler).
// Tampoco afecta a los cambios de tarea por reloj: una tarea que no pidió nada ya tenía el campo en 0.

uint32_t sched_next_task(void) {
  // Buscamos la próxima tarea viva (comenzando en la actual)
  int8_t i;
  for (i = (current_task + 1); (i % MAX_TASKS) != current_task; i++) {
    // Si esta tarea está disponible la ejecutamos
    if (tasks[i % MAX_TASKS].sched_state == TASK_RUNNABLE) {
      break;
    }
  }

  // Ajustamos i para que esté entre 0 y MAX_TASKS-1
  i = i % MAX_TASKS;

  // Si la tarea que encontramos es ejecutable entonces vamos a correrla.
  if (tasks[i].sched_state == TASK_RUNNABLE) {
    tasks[i].swap_destino = SWAP_SIN_DESTINO;    // Agregado: al retomar, su intención de swap_now caduca
    current_task = i;
    return i;
  }

  // En el peor de los casos no hay ninguna tarea viva. Usemos la idle.
  return 0;
}

// Si la tarea que hizo swap_now es la única RUNNABLE, el for no encuentra otra, i vuelve a ser ella misma
// y se le borra la intención igual: la ronda "pasó" sin que nadie pudiera concretar el intercambio.


// Syscalls

// Hay que agregar las entradas en la idt en el archivo idt.c. Son de nivel 3 porque deben poder ser
// llamadas por las tareas de usuario.

  // Syscalls
  IDT_ENTRY3(90);    // swap
  IDT_ENTRY3(91);    // swap_now

// Luego hay que implementar las definiciones de las rutinas de atención en el archivo isr.asm

// Las dos rutinas pueden cambiar de tarea, así que usan save_current_task_context / switch_to_usermode
// y nunca pushad / popad / iret. Además lo necesitan aunque no cambien de tarea: cuando hay coincidencia
// la llamadora sigue ejecutando, pero con los registros intercambiados, y eso sale de cargar
// tasks[current_task] con switch_to_usermode.

// El id destino viene en EDI. save_current_task_context solo pisa EAX y ECX, así que EDI sigue teniendo
// el valor de la tarea y lo puedo pasar al handler por la pila.

// ;; Rutina de atención de swap
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que llamó en tasks[]

//     push edi                         ; edi = id de la tarea destino
//     call swap_handler                ; llamo al handler en C (al = 1 si la tarea quedó bloqueada)
//     add esp, 4                       ; saco el parámetro de la pila

//     test al, al
//     jz .retomar                      ; no se bloqueó -> sigue la misma tarea (con los registros intercambiados)

//     call sched_next_task             ; se bloqueó -> realizo el cambio de tarea

//     .retomar:
//     jmp switch_to_usermode           ; Cargo el contexto de tasks[current_task] y hace iret

// ;; Rutina de atención de swap_now
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     call save_current_task_context   ; Guardo el contexto de la tarea que llamó en tasks[]

//     push edi                         ; edi = id de la tarea destino
//     call swap_now_handler            ; llamo al handler en C (al = 1 si la tarea tiene que ceder el turno)
//     add esp, 4                       ; saco el parámetro de la pila

//     test al, al
//     jz .retomar                      ; hubo intercambio -> sigue la misma tarea (con los registros intercambiados)

//     call sched_next_task             ; no hubo -> cede el turno (la tarea sigue RUNNABLE, vuelve en la próxima ronda)

//     .retomar:
//     jmp switch_to_usermode           ; Cargo el contexto de tasks[current_task] y hace iret

// Las dos rutinas son iguales: la diferencia entre bloquearse y ceder el turno está en el handler. En
// swap el handler pausa a la tarea antes de volver, entonces sched_next_task no la vuelve a elegir hasta
// que la despierten. En swap_now no la pausa, entonces sched_next_task la saca ahora pero la vuelve a
// elegir en la ronda siguiente.


// Funciones auxiliares de las syscalls

// Indica si se puede intercambiar registros con esa tarea
bool destino_valido(int32_t destino){
  return destino > 0 && destino < MAX_TASKS &&         // dentro de tasks[] y distinta de la Idle
         destino != (int32_t) current_task &&          // no tiene sentido intercambiar con una misma
         tasks[destino].sched_state != TASK_SLOT_FREE; // la tarea existe
}

// Indica si la tarea destino ya pidió intercambiar registros con la tarea actual. Sirve tanto si lo
// pidió con swap (está bloqueada esperando) como con swap_now en esta misma ronda (todavía no retomó).
bool hay_coincidencia(task_id destino){
  return tasks[destino].swap_destino == (task_id) current_task;
}

// Cruza los registros de propósito general de dos tareas. Se hace sobre el contexto guardado en tasks[],
// que es lo que switch_to_usermode va a cargar cuando cada una retome. No se tocan ebp, esp ni eip
// (tampoco eflags ni cr3): cada tarea sigue en su código, con su pila y su memoria.
void intercambiar_registros(task_id a, task_id b){

  task_t* ta = &tasks[a];
  task_t* tb = &tasks[b];
  uint32_t tmp;

  tmp = ta->eax;  ta->eax = tb->eax;  tb->eax = tmp;
  tmp = ta->ebx;  ta->ebx = tb->ebx;  tb->ebx = tmp;
  tmp = ta->ecx;  ta->ecx = tb->ecx;  tb->ecx = tmp;
  tmp = ta->edx;  ta->edx = tb->edx;  tb->edx = tmp;
  tmp = ta->esi;  ta->esi = tb->esi;  tb->esi = tmp;
  tmp = ta->edi;  ta->edi = tb->edi;  tb->edi = tmp;
}

// Concreta el intercambio entre la tarea actual y la destino (que ya tenía registrada la intención)
void concretar_swap(task_id destino){

  // El contexto de la actual está en tasks[] porque la rutina ya llamó a save_current_task_context, y el
  // de la destino quedó guardado cuando ella hizo su syscall y dejó de ejecutar
  intercambiar_registros(current_task, destino);

  // El pedido de las dos quedó cumplido
  tasks[destino].swap_destino = SWAP_SIN_DESTINO;
  tasks[current_task].swap_destino = SWAP_SIN_DESTINO;

  // Si la destino estaba bloqueada en swap vuelve a ser RUNNABLE. Si había hecho swap_now ya lo era y
  // esto no cambia nada. En los dos casos retoma en la próxima ronda con los registros de la actual.
  sched_enable_task(destino);
}


// Handlers

// Devuelve true si la tarea quedó bloqueada (hay que cambiar de tarea) y false si sigue ejecutando
bool swap_handler(int32_t destino){

  // Destino inválido: se ignora la syscall
  if (!destino_valido(destino)){
    return false;
  }

  // La destino ya había pedido intercambiar conmigo: se intercambia ahora y sigo ejecutando
  if (hay_coincidencia(destino)){
    concretar_swap(destino);
    return false;
  }

  // Todavía no: registro mi intención y me bloqueo. Solo voy a retomar cuando la destino llame a swap o
  // swap_now con mi id, y para ese momento los registros ya van a estar intercambiados.
  tasks[current_task].swap_destino = destino;
  sched_disable_task(current_task);
  return true;
}

// Devuelve true si la tarea tiene que ceder el turno y false si sigue ejecutando
bool swap_now_handler(int32_t destino){

  // Destino inválido: se ignora la syscall
  if (!destino_valido(destino)){
    return false;
  }

  // La destino ya había pedido intercambiar conmigo (con swap, o con swap_now en esta ronda): se
  // intercambia ahora y sigo ejecutando
  if (hay_coincidencia(destino)){
    concretar_swap(destino);
    return false;
  }

  // Todavía no: registro mi intención y cedo el turno, pero NO me pauso. Sigo RUNNABLE, así que retomo en
  // la próxima ronda pase lo que pase. Si en el medio la destino llama a swap o swap_now con mi id, retomo
  // con los registros intercambiados; si no, sched_next_task me borra la intención al volver a elegirme.
  tasks[current_task].swap_destino = destino;
  return true;
}

// Ejemplo del enunciado:
//   - La tarea 3 llama a swap(2): no hay coincidencia, registra swap_destino = 2 y queda pausada.
//   - Varias rondas después la tarea 2 llama a swap_now(3): tasks[3].swap_destino == 2, hay coincidencia.
//     Se cruzan los registros de tasks[2] y tasks[3], se borran las intenciones y se habilita a la 3.
//     La rutina no cambia de tarea: switch_to_usermode carga tasks[2], que ya tiene los registros de la 3.
//   - En la siguiente ronda el scheduler elige a la 3, que retoma con los registros que tenía la 2.


// -----------------------------------------------------------------------------------------------------------------

// Ejercicio 2:

// Modificar las syscalls para que informen a las tareas si se realizó el intercambio, escribiendo en la
// dirección virtual 0xC001C0DE de cada tarea un 1 si se realizó y un 0 en caso contrario.

// Idea: cada vez que una syscall resuelve algo, escribe la variable de las tareas a las que les cambió
// la situación, en el mismo handler (de inmediato, sin esperar a que la tarea retome):
//   - Hubo coincidencia: se escribe 1 en la tarea actual Y en la destino. La destino no está ejecutando
//     (está bloqueada o cedió el turno), pero como el kernel revisa la variable periódicamente no puedo
//     esperar a que retome para avisarle.
//   - No hubo coincidencia: se escribe 0 en la tarea actual. Si más adelante otra tarea concreta el
//     intercambio, es esa otra tarea la que le escribe el 1.
//   - Syscall ignorada (destino inválido): se escribe 0 en la tarea actual, no hubo intercambio.

// Sobre la dirección 0xC001C0DE:
//   - No está alineada a página: pertenece a la página 0xC001C000 con offset 0x0DE. Como la variable ocupa
//     1 byte (asunción) entra entera en esa página, no hay que mapear dos.
//   - El mapa de memoria de las tareas del TP no incluye esa página, así que no asumo que está mapeada:
//     la mapeo yo al crear la tarea. En mmu_init_task_dir (mmu.c) agrego, antes del return:
//
//         garantizar_y_limpiar_pagina(cr3, SWAP_ESTADO_VIRT);
//
//     que pide una física nueva de usuario, la mapea en el cr3 de la tarea con MMU_P | MMU_U | MMU_W y
//     la limpia. Así cada tarea tiene su propia variable (una física distinta por tarea), arranca en 0
//     y está mapeada desde siempre: ni las syscalls ni la verificación periódica del kernel pueden
//     producir un page fault al accederla.
//   - Queda con MMU_U para que la tarea la pueda leer. También queda con MMU_W, así que la tarea podría
//     pisarla: asumo que las tareas solo la leen.

// Para escribirla hay dos casos, porque la misma virtual apunta a una física distinta en cada tarea:
//   - Tarea actual: dentro de la syscall el CR3 activo es el suyo, así que la virtual 0xC001C0DE ya es
//     su variable y se escribe con un acceso directo.
//   - Otra tarea: su página no está en el CR3 activo, y tampoco puedo usar la física como puntero porque
//     está fuera del identity mapping. Uso traducir_puntero_tarea, que busca la física en tasks[id].cr3,
//     la mapea temporalmente en el CR3 activo y devuelve el puntero ya con el offset 0x0DE sumado.

// Escribe valor (1 o 0) en la variable de estado de swap de la tarea indicada
void informar_swap(task_id tarea, uint8_t valor){

  // Tarea actual: acceso directo con su propio CR3
  if (tarea == (task_id) current_task){
    *(uint8_t*) SWAP_ESTADO_VIRT = valor;
    return;
  }

  // Otra tarea: a través de un mapeo temporal en el CR3 activo
  uint8_t* variable = traducir_puntero_tarea(SWAP_ESTADO_VIRT, tarea);

  if (variable != NULL){          // siempre está mapeada (se mapea al crear la tarea), lo chequeo por las dudas
    *variable = valor;
    liberar_puntero_tarea();      // deshago el mapeo temporal
  }
}

// Las rutinas de atención en isr.asm no cambian. Los handlers quedan igual que en el ejercicio 1 más
// las llamadas a informar_swap:

bool swap_handler(int32_t destino){

  if (!destino_valido(destino)){
    informar_swap(current_task, 0);      // Ej. 2: syscall ignorada, no hubo intercambio
    return false;
  }

  if (hay_coincidencia(destino)){
    concretar_swap(destino);
    informar_swap(current_task, 1);      // Ej. 2: las dos tareas se enteran de inmediato,
    informar_swap(destino, 1);           //        aunque la destino todavía no haya retomado
    return false;
  }

  tasks[current_task].swap_destino = destino;
  informar_swap(current_task, 0);        // Ej. 2: todavía no hubo intercambio
  sched_disable_task(current_task);
  return true;
}

bool swap_now_handler(int32_t destino){

  if (!destino_valido(destino)){
    informar_swap(current_task, 0);      // Ej. 2: syscall ignorada, no hubo intercambio
    return false;
  }

  if (hay_coincidencia(destino)){
    concretar_swap(destino);
    informar_swap(current_task, 1);      // Ej. 2: las dos tareas se enteran de inmediato,
    informar_swap(destino, 1);           //        aunque la destino todavía no haya retomado
    return false;
  }

  tasks[current_task].swap_destino = destino;
  informar_swap(current_task, 0);        // Ej. 2: todavía no hubo intercambio
  return true;
}

// Con esto, una tarea que retoma después de swap siempre lee 1 (solo retoma con el intercambio hecho), y
// una que retoma después de swap_now lee 1 si alguien concretó el intercambio durante la ronda y 0 si no.
// El 1 queda escrito hasta que la tarea vuelva a llamar a swap o swap_now sin coincidencia.
