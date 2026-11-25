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


// Ejercicio 1:

// Primero para implementar la rutina de atención de la interrupción IRQ_40 debemos agregar la entrada en la idt para la misma.
// Esta es de nivel 0 debido a que es una interrupción externa de hardware y no queremos que sea llamada por tareas de nivel 3.

void idt_init() {
  // ...
  IDT_ENTRY0(40);     // IRQ_40
  // ...
}

// Luego debemos implementar la rutina de atención en el archivo isr.asm. Esta rutina será no bloqueante, es decir,
// una vez que termina, vuelve a la tarea que se estaba ejecutando.

// ;; Rutina de atención de IRQ_40
// ;; -------------------------------------------------------------------------- ;;
// global _isr40
// _isr40:

//     pushad                           ; guarda el contexto de la tarea interrumpida

//     call pic_finish2                 ; Le decimos al PIC que vamos a atender

//     call deviceready                 ; llama al handler en C

//     popad                            ; restaura el contexto de la tarea interrumpida
//     iret                             ; vuelve a la tarea interrumpida


// Agrego campos el struct task_t para poder almacenar información como el tipo de acceso 
// y la direccion virtual de la copia
typedef struct {
    task_state_t sched_state;   // TASK_SLOT_FREE / TASK_RUNNABLE / TASK_PAUSED
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint32_t esp, ebp, eip, eflags;
    uint32_t cr3, cs;
    
    // campos nuevos para cartucho //
    uint8_t acceso; // 0 no accederá al buffer, 1 DMA, 2 COPIA
    vaddr_t copia_virtual;
    paddr_t copia_fisica;
    bool primer_acceso      // Se inicializa en true
} task_t;


void deviceready(){

    for (size_t i = 0; i < MAX_TASKS; i++){
        
        task_t* tarea = &tasks[i];        
        
        if (tarea->acceso == 1){        // Acceso por DMA
            buffer_dma(CR3_TO_PAGE_DIR(tarea->cr3));
            sched_enable_task(i);       // Habilito la tarea
        }
        if (tarea->acceso == 2){        // Acceso por copia

            buffer_copy(CR3_TO_PAGE_DIR(tarea->cr3), tarea->copia_fisica, tarea->copia_virtual);
            sched_enable_task(i);       // Habilito la tarea
        }        

    }
}

// b) Programar las syscalls opendevice y closedevice.

// Para implementar estas syscalls debemos también agregar las entradas en la idt. En este caso son ambas de nivel
// 3 debido a que van a ser llamadas por tareas de nivel 3.

void idt_init() {
  // ...
  IDT_ENTRY3(90);     // opendevice
  IDT_ENTRY3(91);     // closedevice
  // ...
}

// Luego implementamos las rutinas de atención. Para empezar, la rutina de opendevice es de tipo
// bloqueante, esto quiere decir que la tarea que hizo la llamada se pausa inmediatamente y se 
// salta a la siguiente tarea en el scheduler.

// ;; Rutina de atención de opendevice
// ;; -------------------------------------------------------------------------- ;;
// global _isr90
// _isr90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que la llamó

//     push ECX                         ; ecx = dir_vir_copia

//     call opendevice_handler          ; llamo al handler en C

//     add esp, 4                       ; saco el parametro de la pila

//     call sched_next_task             ; elige la próxima tarea (actualiza current_task)
//     jmp switch_to_usermode           ; carga su CR3 y contexto y hace iret; no vuelve acá

void opendevice_handler(vaddr_t dirección_copia){

    task_t* tarea = &tasks[current_task];        

    //Le asigno el acceso correspondiente
    tarea->acceso = *(uint8_t*)0xACCE5000;

    if (tarea->acceso == 2){
        tarea->copia_virtual = dirección_copia;

        // Si ademas es el primer acceso, pido una fisica nueva, sino se usa la pedida anteriormente
        if (tarea->primer_acceso){
            tarea->copia_fisica = mmu_next_free_user_page();
            tarea->primer_acceso = false;
        }
    }

    if (tarea->acceso != 0){
        // Se deshabilita la tarea hasta la interrupción
        sched_disable_task(current_task);
    }
}

// Despues nos encargamos de la rutina de atención de closedevice la cual es de tipo no bloqueante

// ;; Rutina de atención de closedevice
// ;; -------------------------------------------------------------------------- ;;
// global _isr91
// _isr91:

//     pushad                           ; guarda el contexto de la tarea que llamó

//     call closedevice_handler         ; llama al handler en C

//     popad                            ; restaura el contexto de la tarea
//     iret                             ; vuelve a la misma tarea

void closedevice_handler(){

    task_t* tarea = &tasks[current_task];        

    // Desmapeo el buffer
    if (tarea->acceso == 1){
        mmu_unmap_page(rcr3(), 0xBABAB000);
    } 

    // Le quito el acceso al buffer de video
    tarea->acceso = 0;
}

// Ejercicio 2:

// a)

// dado el page directory de una tarea realice el mapeo del buffer en modo DMA.
void buffer_dma(pd_entry_t* pd){
    
    uint32_t cr3 = (uint32_t)pd;

    mmu_map_page(cr3, 0xBABAB000, 0xF151C000, MMU_P | MMU_U);       // Sin escritura para no modificar el buffer
}

// b)

// dado el page directory de una tarea realice la copia del buffer a la dirección física 
// pasada por parámetro y realice el mapeo a la dirección virtual pasada por parámetro.
void buffer_copy(pd_entry_t* pd, paddr_t phys, vaddr_t virt){

    uint32_t cr3 = (uint32_t)pd;

    copy_page(phys,0xF151C000);     // Copio del buffer a la traducción de la virtual a fisica

    mmu_map_page(cr3, virt, phys, MMU_P | MMU_U | MMU_W);       // Puede ser con escritura porque es la copia propia

}



// EXTRA:

// task_killer será una tarea de nivel 0 que se encargará de deshabilitar cualquier
// tarea de nivel 3 que haya desperdiciado recursos por mucho tiempo

// Primero para crear esta tarea debemos crear una función similar a create_task pero que
// cree tareas de nivel 0.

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

// Luego al igual que las otras tarea las inicializamos de la siguiente manera:
//   task_id = create_kernel_task(task_killer);

// También debemos agregar en task_t el campo cs (o el nivel), y una rama de nivel tareas de 0 en save_current_task_context / switch_to_usermode, 
// porque el iret a nivel 0 no desapila SS ni ESP.

// MAX_TASKS + 1 para hacerle lugar en tasks[]

// También necesitamos un contador global de ticks, que se incrementa en _isr32 con call add_tick.

uint32_t ticks_runnable[MAX_TASKS] = {0};      

// Suma un tick. La llama _isr32 en cada interrupción del reloj.
void add_tick(){
  ticks_runnable[current_task]++;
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

//     call tasks_tick ;

//     call tasks_screen_update ;

//     jmp switch_to_usermode 

#define MMU_A (1 << 5)  // bit Accessed de la PTE

void task_killer(){
  while (true){
    for (size_t i = 0; i < MAX_TASKS; i++){
      task_t* tarea = &tasks[i];

      if (tarea->acceso != 0 && tarea->sched_state == TASK_RUNNABLE && ticks_runnable[i] > 100){

        vaddr_t virt = (tarea->acceso == 1) ? 0xBABAB000 : tarea->copia_virtual;
        pt_entry_t* pte = mmu_get_pte(tarea->cr3, virt);

        if ((pte->attrs & MMU_A) == 0){          // no leyó: la deshabilito
          tarea->acceso = 0;                     // deviceready deja de atenderla
          sched_disable_task(i);
        } else {                                 // leyó: nueva ventana
          pte->attrs &= ~MMU_A;
          ticks_runnable[i] = 0;
        }
      }
    }
  }
}

/**
 * Devuelve un puntero a la Page Table Entry (PTE) de una dirección
 * virtual, permitiendo leer o modificar sus bits de atributos
 * (como el bit de Accedido 'A' o Sucio 'D').
 * Devuelve NULL si la Page Table no está presente.
 * Si se modifica una PTE que el procesador pudo cachear, hacer tlbflush().
 */
pt_entry_t* mmu_get_pte(uint32_t cr3, vaddr_t virt) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pd_index = VIRT_PAGE_DIR(virt);

  // 1. ¿Está presente la Tabla de Páginas (Page Table)?
  if ((pd[pd_index].attrs & MMU_P) == 0) {
      return NULL; // No hay Page Table, no podemos obtener la PTE
  }

  // 2. Obtener la Page Table
  pt_entry_t *pt = (pt_entry_t *)MMU_ENTRY_PADDR(pd[pd_index].pt);
  uint32_t pt_index = VIRT_PAGE_TABLE(virt);

  // 3. Devolver el puntero a la entrada
  return &pt[pt_index];
}

// Cambio de contexto (tarea de nivel 0):
// - Al GUARDAR: si la interrumpida es de nivel 0 (RPL del CS apilado = 0), el procesador
//   NO apiló SS ni ESP (no hubo cambio de nivel). Su ESP es la dirección justo arriba de
//   EFLAGS en su propia pila, y se guarda eso como tasks[i].esp. También se guarda su CS.
// - Al RESTAURAR: si tasks[i].cs es de nivel 0, primero se carga esp = tasks[i].esp
//   (su propia pila), se apilan EFLAGS, CS y EIP, y se hace iret, que a nivel 0 desapila
//   solo esos 3. Si es de nivel 3, se apilan además SS y ESP, como siempre.

// GDT y TSS:
// - No hace falta agregar entradas en la GDT: usa los segmentos de código y datos de
//   nivel 0 que ya existen.
// - No hace falta modificar la TSS: SS0:ESP0 solo se usa cuando una interrupción CAMBIA
//   de nivel (3 -> 0). Si interrumpen a task_killer ya está en nivel 0, así que el
//   procesador sigue usando SU PROPIA pila (la de kernel que le asignamos al crearla).




// // Cambio de contexto, funciones nuevas:

// typedef struct {
//     task_state_t sched_state;            // 0
//     uint32_t eax, ebx, ecx, edx;         // 4, 8, 12, 16
//     uint32_t esi, edi, esp, ebp;         // 20, 24, 28, 32
//     uint32_t eip, eflags, cr3;           // 36, 40, 44
//     uint32_t cs;                         // 48  <- NUEVO: nivel de la tarea (RPL)
//     // campos de cartucho
//     uint8_t acceso;                      // 52
//     vaddr_t copia_virtual;               // 56
//     paddr_t copia_fisica;                // 60
//     bool primer_acceso;                  // 64
// } task_t;                                // 68 bytes

// // create_task (nivel 3):        .cs = GDT_CODE_3_SEL
// // create_kernel_task (nivel 0): .cs = GDT_CODE_0_SEL



// %define TASK_SIZE    68
// %define TASK_EAX      4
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



// save_current_task_context:
//     push eax                          ; resguardo eax de la tarea
//     push ecx                          ; resguardo ecx de la tarea
//     ; Pila ahora:
//     ;   esp+0  ecx    esp+4  eax    esp+8  dir. de retorno
//     ;   esp+12 EIP    esp+16 CS     esp+20 EFLAGS
//     ;   esp+24 ESP    esp+28 SS     (estos dos solo si venía de nivel 3)

//     movzx eax, byte [current_task]    ; eax = &tasks[current_task]
//     imul eax, eax, TASK_SIZE
//     add eax, tasks

//     mov [eax + TASK_EBX], ebx         ; registros que no toqué
//     mov [eax + TASK_EDX], edx
//     mov [eax + TASK_ESI], esi
//     mov [eax + TASK_EDI], edi
//     mov [eax + TASK_EBP], ebp

//     mov ecx, [esp + 4]                ; eax original de la tarea
//     mov [eax + TASK_EAX], ecx
//     mov ecx, [esp]                    ; ecx original de la tarea
//     mov [eax + TASK_ECX], ecx

//     mov ecx, [esp + 12]               ; EIP apilado por el CPU
//     mov [eax + TASK_EIP], ecx
//     mov ecx, [esp + 20]               ; EFLAGS apilado por el CPU
//     mov [eax + TASK_EFLAGS], ecx

//     mov ecx, [esp + 16]               ; NUEVO: CS de la tarea interrumpida
//     mov [eax + TASK_CS], ecx
//     test ecx, 3                       ; RPL: 0 = nivel 0, 3 = nivel 3
//     jz .nivel_0
//     mov ecx, [esp + 24]               ; nivel 3: ESP que apiló el CPU
//     jmp .guardar_esp
// .nivel_0:
//     lea ecx, [esp + 24]               ; nivel 0: no hay ESP apilado; su tope era justo arriba de EFLAGS
// .guardar_esp:
//     mov [eax + TASK_ESP], ecx

//     pop ecx                           ; dejo eax y ecx como estaban
//     pop eax
//     ret



// switch_to_usermode:
//     movzx eax, byte [current_task]    ; eax = &tasks[current_task]
//     imul eax, eax, TASK_SIZE
//     add eax, tasks

//     mov ecx, [eax + TASK_CR3]         ; mapa de memoria de la tarea (invalida la TLB)
//     mov cr3, ecx

//     test dword [eax + TASK_CS], 3     ; NUEVO: ¿nivel 0 o 3?
//     jz .nivel_0
//     push GDT_DATA_3_SEL               ; nivel 3: SS
//     push dword [eax + TASK_ESP]       ;          ESP
//     jmp .frame_comun
// .nivel_0:
//     mov esp, [eax + TASK_ESP]         ; nivel 0: paso a su propia pila (no hay SS/ESP en el iret)
// .frame_comun:
//     push dword [eax + TASK_EFLAGS]
//     push dword [eax + TASK_CS]        ; NUEVO: su CS (antes era fijo de nivel 3)
//     push dword [eax + TASK_EIP]

//     mov ebx, [eax + TASK_EBX]         ; restauro registros
//     mov ecx, [eax + TASK_ECX]
//     mov edx, [eax + TASK_EDX]
//     mov esi, [eax + TASK_ESI]
//     mov edi, [eax + TASK_EDI]
//     mov ebp, [eax + TASK_EBP]
//     mov eax, [eax + TASK_EAX]         ; último: pisa el puntero a tasks[]
//     iret                              ; nivel 3: desapila 5 · nivel 0: desapila 3
