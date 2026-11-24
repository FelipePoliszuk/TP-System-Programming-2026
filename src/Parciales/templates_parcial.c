// =====================================================================================
//                         TEMPLATES PARA EL PARCIAL (TP nuevo)
// =====================================================================================

#define BACK_VIR_DIR  0xBE0BE000       // (64KiB) (16 páginas)
typedef uint8_t task_id; 

// -------------------------------------------------------------------------------------
// Struct de tarea (task_defines.h). Campos nuevos SIEMPRE al final (no mover offsets).
// Si se agregan campos, actualizar el tamaño usado en asm para indexar tasks[]
// (save_current_task_context / switch_to_usermode: imul eax, 12*4 -> 13*4, etc.)
// -------------------------------------------------------------------------------------
typedef struct {
    task_state_t sched_state;   // TASK_SLOT_FREE / TASK_RUNNABLE / TASK_PAUSED
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint32_t esp, ebp, eip, eflags;
    uint32_t cr3;
    // --- campos nuevos del parcial acá ---
} task_t;

// Inicializarlos en create_task (ej.: .campo = VALOR_INICIAL).

// -------------------------------------------------------------------------------------
// Accesos de siempre (en C)
// -------------------------------------------------------------------------------------
task_t* tarea = &tasks[current_task];        // la que llamó / fue interrumpida
task_t* otra  = &tasks[id];                  // otra tarea
uint32_t cr3_otra = tasks[id].cr3;           // su CR3 (para mapear en ella)
uint32_t cr3_actual = rcr3();                // CR3 activo (= el de current_task)

sched_disable_task(current_task);            // pausar (sale del scheduler)
sched_enable_task(id);                       // despertar (vuelve al scheduler)

// Devolver un valor a la tarea:
//   - syscall NO bloqueante: el handler devuelve en eax y la rutina hace mov [esp+28], eax
//   - syscall BLOQUEANTE:    tasks[id].eax = valor;  (switch_to_usermode lo carga)
// -------------------------------------------------------------------------------------
// IDT (idt.c)
// -------------------------------------------------------------------------------------

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // syscall
  // ...

}

// IDT_ENTRY3(90);   // syscall: DPL 3, la llama la tarea con int 90
// IDT_ENTRY0(n);    // excepción / IRQ: DPL 0, la dispara el procesador o el PIC
// Vectores: excepciones 0-31 · PIC1: 32 + n (reloj 32, teclado 33) · PIC2: 40 + n
// EOI: pic_finish1 (vectores 32-39) · pic_finish2 (vectores 40-47)


// =====================================================================================
//                                  RUTINAS DE ATENCIÓN
// Parámetros: tarea -> rutina por REGISTROS; rutina -> C por PILA (derecha a izquierda)
// save_current_task_context pisa EAX y ECX: esos leerlos de tasks[current_task] en C
// =====================================================================================


// 1) SYSCALL NO BLOQUEANTE: vuelve siempre a la misma tarea

// ;; Rutina de atención de syscall no bloqueante
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     pushad                           ; guarda el contexto de la tarea que llamó

//     sti                              ; SOLO si es lenta y debe ser interrumpible

// ;Asumo que los parametros llegan por ebx, ecx y edx
//     push edx                         ; edx = 3er parámetro
//     push ecx                         ; ecx = 2do parámetro
//     push ebx                         ; ebx = 1er parámetro (el último que se pushea)

//     call handler                     ; llama al handler en C

//     add esp, 12                      ; saco los parámetros de la pila

//     mov [esp + 28], eax              ; SOLO si devuelve valor (posición de EAX en el pushad)

//     popad                            ; restaura el contexto de la tarea
//     iret                             ; vuelve a la misma tarea


// 2) SYSCALL BLOQUEANTE: siempre cambia de tarea

// ;; Rutina de atención de syscall bloqueante
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

// ;Asumo que el parametro llega por edi
//     push edi                         ; edi = parámetro

//     call handler                     ; llamo al handler en C (hace sched_disable_task si espera)

//     add esp, 4                       ; saco el parametro de la pila

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá


// 3) SYSCALL BLOQUEANTE SOLO SI HAY QUE ESPERAR: el handler devuelve bool
//    true = esperar / ceder el turno · false = vuelve a la misma tarea

// ;; Rutina de atención de syscall bloqueante condicional
// ;; -------------------------------------------------------------------------- ;;
// global _isr92
// _isr92:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

// ;Asumo que el parametro llega por edi
//     push edi                         ; edi = parámetro

//     call handler                     ; llamo al handler en C (devuelve bool)

//     add esp, 4                       ; saco el parametro de la pila

//     test al, al
//     jz .misma_tarea

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)

//  .misma_tarea:
//     jmp switch_to_usermode           ; carga tasks[current_task] y hace iret; no vuelve acá


// 4) INTERRUPCIÓN EXTERNA (IRQ) QUE NO CAMBIA DE TAREA
//    El iret vuelve a la tarea INTERRUMPIDA (no necesariamente la que pidió algo)

// ;; Rutina de atención de IRQ
// ;; -------------------------------------------------------------------------- ;;
// global _isr43
// _isr43:

//     pushad                           ; guarda el contexto de la tarea interrumpida

//     call pic_finish2                 ; Le decimos al PIC que vamos a atender (pic_finish1 si es 32-39)

//     call handler                     ; llama al handler en C (ej.: liberar recurso, despertar dueño)

//     popad                            ; restaura el contexto de la tarea interrumpida
//     iret                             ; vuelve a la tarea interrumpida


// 5) INTERRUPCIÓN EXTERNA QUE CAMBIA DE TAREA (estilo reloj)

// ;; Rutina de atención del reloj
// ;; -------------------------------------------------------------------------- ;;
// global _isr32
// _isr32:

//     call save_current_task_context   ; Guardo el contexto de la tarea interrumpida

//     call pic_finish1                 ; Le decimos al PIC que vamos a atender la interrupción

//     call handler                     ; llama al handler en C (ej.: add_tick)

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá





// 6) PAGE FAULT con rama false que NO cuelga el sistema
//    El procesador pushea un ERROR CODE: hay que sacarlo antes del iret.
//    El EIP guardado apunta a la instrucción que falló: con true se reejecuta.

// ;; Rutina de atención de Page Fault
// ;; -------------------------------------------------------------------------- ;;
// global _isr14
// _isr14:

//     pushad                           ; guarda el contexto de la tarea

//     mov eax, cr2                     ; dirección virtual que causó el fault
//     push eax

//     call page_fault_handler          ; llamo al handler en C (devuelve bool)

//     add esp, 4                       ; saco el parametro de la pila

//     test al, al
//     jz .cambiar_tarea

//     popad                            ; true: resuelto, restaura el contexto
//     add esp, 4                       ; saco el error code
//     iret                             ; reejecuta la instrucción que falló

//  .cambiar_tarea:                     ; false: esperar recurso o acceso inválido
//     popad                            ; restaura los registros de la tarea
//     add esp, 4                       ; saco el error code (pila igual que en una syscall)

//     call save_current_task_context   ; Guardo el contexto (EIP = instrucción que falló)

//     call deshabilitar_actual         ; void deshabilitar_actual(){ sched_disable_task(current_task); }

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá

// Si la tarea quedó en una cola, alguien la habilita después (sched_enable_task);
// si no está en ninguna cola, queda muerta (acceso inválido).
