// =====================================================================================
//          TEMPLATE: TAREAS DE NIVEL 0 (cambio de contexto genérico, TP nuevo)
//
//   [NO TOCAR]  = igual en cualquier parcial
//   [ADAPTAR]   = depende del parcial (marcado con qué cambiar)
// =====================================================================================


// -------------------------------------------------------------------------------------
// 1) task_t  (task_defines.h)
// -------------------------------------------------------------------------------------
typedef struct {
    // [NO TOCAR] campos del TP (offsets fijos que usa isr.asm)
    task_state_t sched_state;            // 0
    uint32_t eax, ebx, ecx, edx;         // 4, 8, 12, 16
    uint32_t esi, edi, esp, ebp;         // 20, 24, 28, 32
    uint32_t eip, eflags, cr3;           // 36, 40, 44

    // [NO TOCAR] SIEMPRE primero de los nuevos -> queda en offset 48
    uint32_t cs;                         // 48: nivel de la tarea (RPL = cs & 3)

    // [ADAPTAR] campos propios del parcial, DESPUÉS de cs
    //   (cada uno ocupa 4 bytes aunque sea uint8_t / bool, por alineación)
    // uint8_t  campo_1;                 // 52
    // vaddr_t  campo_2;                 // 56
    // ...
} task_t;

// [ADAPTAR] TASK_SIZE = 52 + 4 * (cantidad de campos propios del parcial)
//   ej.: Cartucho (4 campos) -> 52 + 16 = 68 · sin campos extra -> 52


// -------------------------------------------------------------------------------------
// 2) Crear tareas (tasks.c)
// -------------------------------------------------------------------------------------
// [ADAPTAR] MAX_TASKS: sumar 1 por cada tarea de nivel 0 nueva
//
// [NO TOCAR] en create_task (nivel 3) agregar:   .cs = GDT_CODE_3_SEL,
//
// [NO TOCAR] tarea de nivel 0:
int8_t create_kernel_task(void (*funcion)(void)) {
    size_t task_id;
    for (task_id = 0; task_id < MAX_TASKS; task_id++) {
        if (tasks[task_id].sched_state == TASK_SLOT_FREE) break;
    }
    kassert(task_id < MAX_TASKS, "No hay entradas disponibles para crear una nueva tarea");

    paddr_t stack = mmu_next_free_kernel_page();   // pila propia (identity mapping)
    uint32_t esp  = stack + PAGE_SIZE;             // la pila crece hacia abajo

    tasks[task_id] = (task_t) {
        .esp = esp, .ebp = esp,
        .eip = (uint32_t)funcion,        // código del kernel
        .eflags = EFLAGS_IF,             // el reloj la puede desalojar
        .cr3 = KERNEL_PAGE_DIR,          // ve la memoria del kernel; otras tareas vía tasks[i].cr3
        .cs = GDT_CODE_0_SEL,            // nivel 0
        .sched_state = TASK_RUNNABLE,    // [ADAPTAR] RUNNABLE si corre siempre (while que mira ticks)
                                         //           PAUSED si la despierta el reloj cada N ticks
        // [ADAPTAR] inicializar acá los campos propios del parcial
    };
    return task_id;
}
// [ADAPTAR] en tasks_init:  int8_t id = create_kernel_task(nombre_de_la_funcion);


// -------------------------------------------------------------------------------------
// 3) Offsets en isr.asm
// -------------------------------------------------------------------------------------
// %define TASK_SIZE    52      ; [ADAPTAR] 52 + 4 * campos propios del parcial
// %define TASK_EAX      4      ; [NO TOCAR] todos los de abajo
// %define TASK_EBX      8
// %define TASK_ECX     12
// %define TASK_EDX     16
// %define TASK_ESI     20
// %define TASK_EDI     24
// %define TASK_ESP     28
// %define TASK_EBP     32
// %define TASK_EIP     36
// %define TASK_EFLAGS  40
// %define TASK_CR3     44
// %define TASK_CS      48


// -------------------------------------------------------------------------------------
// 4) save_current_task_context   [NO TOCAR]
//    Cambio respecto del TP: guarda CS y, si es nivel 0, CALCULA el ESP (no está apilado)
// -------------------------------------------------------------------------------------
// save_current_task_context:
//     push eax                          ; resguardo eax de la tarea
//     push ecx                          ; resguardo ecx de la tarea
//     ; esp+0 ecx | +4 eax | +8 ret | +12 EIP | +16 CS | +20 EFLAGS | +24 ESP | +28 SS (estos 2 solo nivel 3)
//
//     movzx eax, byte [current_task]    ; eax = &tasks[current_task]
//     imul eax, eax, TASK_SIZE
//     add eax, tasks
//
//     mov [eax + TASK_EBX], ebx
//     mov [eax + TASK_EDX], edx
//     mov [eax + TASK_ESI], esi
//     mov [eax + TASK_EDI], edi
//     mov [eax + TASK_EBP], ebp
//     mov ecx, [esp + 4]                ; eax original
//     mov [eax + TASK_EAX], ecx
//     mov ecx, [esp]                    ; ecx original
//     mov [eax + TASK_ECX], ecx
//     mov ecx, [esp + 12]               ; EIP
//     mov [eax + TASK_EIP], ecx
//     mov ecx, [esp + 20]               ; EFLAGS
//     mov [eax + TASK_EFLAGS], ecx
//
//     mov ecx, [esp + 16]               ; NUEVO: CS de la tarea interrumpida
//     mov [eax + TASK_CS], ecx
//     test ecx, 3                       ; RPL: 0 = nivel 0, 3 = nivel 3
//     jz .nivel_0
//     mov ecx, [esp + 24]               ; nivel 3: ESP apilado por el CPU
//     jmp .guardar_esp
// .nivel_0:
//     lea ecx, [esp + 24]               ; nivel 0: su ESP era justo arriba de EFLAGS
// .guardar_esp:
//     mov [eax + TASK_ESP], ecx
//
//     pop ecx                           ; eax y ecx vuelven con el valor de la tarea
//     pop eax
//     ret


// -------------------------------------------------------------------------------------
// 5) switch_to_usermode   [NO TOCAR]
//    Cambio respecto del TP: mira el CS; nivel 0 -> usa SU pila y no apila SS/ESP
// -------------------------------------------------------------------------------------
// switch_to_usermode:
//     movzx eax, byte [current_task]    ; eax = &tasks[current_task]
//     imul eax, eax, TASK_SIZE
//     add eax, tasks
//
//     mov ecx, [eax + TASK_CR3]         ; mapa de la tarea (invalida la TLB)
//     mov cr3, ecx
//
//     test dword [eax + TASK_CS], 3     ; NUEVO: ¿nivel 0 o 3?
//     jz .nivel_0
//     push GDT_DATA_3_SEL               ; nivel 3: SS
//     push dword [eax + TASK_ESP]       ;          ESP
//     jmp .frame_comun
// .nivel_0:
//     mov esp, [eax + TASK_ESP]         ; nivel 0: su propia pila
// .frame_comun:
//     push dword [eax + TASK_EFLAGS]
//     push dword [eax + TASK_CS]        ; NUEVO: su CS (antes fijo de nivel 3)
//     push dword [eax + TASK_EIP]
//
//     mov ebx, [eax + TASK_EBX]
//     mov ecx, [eax + TASK_ECX]
//     mov edx, [eax + TASK_EDX]
//     mov esi, [eax + TASK_ESI]
//     mov edi, [eax + TASK_EDI]
//     mov ebp, [eax + TASK_EBP]
//     mov eax, [eax + TASK_EAX]         ; último: pisa el puntero
//     iret                              ; nivel 3: desapila 5 · nivel 0: desapila 3


// -------------------------------------------------------------------------------------
// 6) Reloj + tarea periódica   [ADAPTAR] según qué cuente el parcial
// -------------------------------------------------------------------------------------
// [ADAPTAR] contador global (cada N ticks) o por tarea (ticks de cada una):
uint32_t ticks = 0;                       // ó: uint32_t ticks_tarea[MAX_TASKS] = {0};

void add_tick(){                          // la llama _isr32
    ticks++;                              // ó: ticks_tarea[current_task]++;
}

// _isr32:
//     call save_current_task_context
//     call pic_finish1
//     call add_tick                     ; [ADAPTAR] agregar esta línea
//     call next_clock
//     call sched_next_task
//     call tasks_tick
//     call tasks_screen_update
//     jmp switch_to_usermode

// [ADAPTAR] cuerpo de la tarea: nunca llega a su "}" (no hay a quién volver)
void tarea_nivel_0(){
    while (true){
        if (ticks >= 100){                // [ADAPTAR] cada cuántos ticks
            ticks = 0;
            // [ADAPTAR] trabajo: recorrer tasks[i], usar tasks[i].cr3, mmu_get_pte, desmapear...
        }
    }
}

// -------------------------------------------------------------------------------------
// 7) Respuestas típicas (para escribir con palabras)
// -------------------------------------------------------------------------------------
// - Por qué nivel 0: accede a estructuras del kernel (tasks[], reservas, tablas de páginas
//   de otras tareas vía tasks[i].cr3), cosa que una tarea de nivel 3 no puede.
// - GDT: no hace falta agregar entradas; usa los segmentos de nivel 0 que ya existen.
// - TSS: no se modifica. SS0:ESP0 solo se usa al pasar de nivel 3 a 0. Si interrumpen a la
//   tarea de nivel 0, el CPU sigue en SU propia pila (SS no cambia, no se apilan SS/ESP).
// - CR3: KERNEL_PAGE_DIR; varias tareas de nivel 0 pueden compartirlo (solo cambia la pila).
// - TLB: modificar la PTE de OTRA tarea no requiere tlbflush (no está en la TLB; al volver
//   se recarga su CR3). Modificar el CR3 activo sí.