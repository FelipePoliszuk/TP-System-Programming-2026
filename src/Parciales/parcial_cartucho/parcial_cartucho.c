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

void buffer_dma(pd_entry_t* pd);
void buffer_copy(pd_entry_t* pd, paddr_t phys, vaddr_t virt);

// Ejercicio 1:

// a. Programar la rutina que atenderá la interrupción que el lector de cartuchos generará al terminar de llenar el buffer.
// Consejo: programar una función deviceready y llamarla desde esta rutina.

// Primero para la implementación de la rutina IRQ40 hay que agregar en el archivo idt.c la entrada para esta interrupción. 
// Debe ser de nivel 0 ya que queremos que solo el lector pueda disparar esta rutina. Ademas el handler "deviceready" corre 
// en nivel 0 porque necesita privilegios para modificar las distintas tareas, leer y escribir tasks[], copiar el buffer y 
// mandar el EOI al PIC, todas cosas que una tarea de usuario no puede hacer.

  IDT_ENTRY0(40);   // IRQ_40

// Luego hay que implementar la definición de la rutina en el archivo isr.asm

// ;; Rutina de atención del IRQ 40
// ;; -------------------------------------------------------------------------- ;;
// global _isr_40
// _isr_40:

//     pushad                   ; Guardo el contexto de la tarea que fue interrumpida

//     call pic_finish2         ; Le decimos al PIC que vamos a atender la interrupción

//     call deviceready         ; llamo al handler deviceready en C
    
//     .fin:

//     popad            ; Cargo el contexto de la tarea que fue interrumpida

//     iret             ; Vuelvo a la tarea que fue interrumpida

// Dentro del archivo task_defines.h agrego un campo "acceso" al struct task_t. De esta puedo recorrer el array
// tasks[] obteniendo el valor de acceso de cada tarea.

// Finalmente defino la función deviceready en C.

void deviceready(){

    for (size_t i = 0; i < MAX_TASKS; i++){         // Chequeo cada tarea

        task_t* tarea = &tasks[i];

        if (tarea->acceso == 0){  // No accede al buffer
            continue;
        }   

        paddr_t cr3    = tarea->cr3;
        uint8_t acceso = tarea->acceso;
        vaddr_t copiar_vir = tarea->copia_virt;
        int8_t id_task = i;

        if (tasks[id_task].sched_state == TASK_BLOCKED){      // Está solicitando acceso

            if (acceso == 1){  // Accede al buffer mediante DMA
                buffer_dma(CR3_TO_PAGE_DIR(cr3));
            }
            
            if (acceso == 2){  // Accede al buffer por Copia
                if (tarea->copia_phys == 0){        // Primer pedido
                    tarea->copia_phys = mmu_next_free_user_page();
                }
                
                buffer_copy(CR3_TO_PAGE_DIR(cr3), tarea->copia_phys, copiar_vir);
                
            }    

            sched_enable_task(id_task);     // Pongo la tarea en modo RUNNABLE

        }  else {                                               // Ya tiene acceso
            
            if (acceso == 2){  // Actualiza la copia

                copy_page(tarea->copia_phys, (paddr_t)0xF151C000);
                
            }    
        }
        
    }
}

// b. Programar las syscalls opendevice y closedevice.

// Al igual que la interrupcion externa de hardware debemos agregar las entradas en idt.c. En este caso
// son de nivel 3 ya que son syscalls y queremos que las tareas las puedan llamar para pedir o retirar 
// el acceso al buffer.

  // Syscalls
  IDT_ENTRY3(90);    // opendevice
  IDT_ENTRY3(91);    // closedevice

// Luego hay que implementar las definiciones de ambas rutinas en el archivo isr.asm

// En este caso la syscall opendevice es bloqueante, es decir, una vez que la tarea la llama queda bloqueada.

// ;; Rutina de atención de opendevice
// ;; -------------------------------------------------------------------------- ;;
// global _isr_90
// _isr_90:

//     call save_current_task_context   ; Guardo el contexto de la tarea que fue interrumpida

//     call opendevice_handler      ; llamo al handler de opendevice en C

//     call sched_next_task         ; realizo el cambio de tarea

//     jmp switch_to_usermode       ; Cargo el nuevo contexto desde tasks[]             

// Dentro del archivo task_defines.h agrego un campo "virt" al struct task_t para guardar la dirección 
// donde la tarea quiere realizar la copia

// El tamaño de task_t pasa de 48 a 60 bytes, como lo usamos en assembly para indexar tasks[]
// hay que actualizarlo.

// Además en el struct task_state_t  agrego un campo TASK_BLOCKED para indicar que la tarea está bloqueada.

void opendevice_handler(){
    task_t* tarea = &tasks[current_task];

    tarea->acceso = *(uint8_t*)0xACCE5000;  // Guardo el tipo de acceso en el struct de la tarea
    tarea->copia_virt = tarea->ecx;         // ECX del int 90, ya guardado en el contexto
    if (tarea->acceso != 0)
        tarea->sched_state = TASK_BLOCKED;
}

// ;; Rutina de atención de closedevice
// ;; -------------------------------------------------------------------------- ;;
// global _isr_91
// _isr_91:

//     pushad                   ; Guardo el contexto de la tarea que fue interrumpida

//     call closedevice_handler      ; llamo al handler de closedevice en C
    
//     popad            ; Cargo el contexto de la tarea que fue interrumpida

//     iret             ; Vuelvo a la tarea que fue interrumpida

void closedevice_handler(){
    task_t* tarea = &tasks[current_task];

    // En el caso DMA, la dir virtual de la pagina es siempre la misma
    if (tarea->acceso == 1){
        mmu_unmap_page(rcr3(), (vaddr_t)0xBABAB000);  
    }
    // En el caso por copia, alcanza con dejar de actualizarla: la pagina
    // sigue siendo de la tarea y se reutiliza en el proximo opendevice

    tarea->acceso = 0;     // Le saco el acceso al buffer a la tarea
}


// Ejercicio 2:

// a. Programar la función void buffer_dma(pd_entry_t* pd)
void buffer_dma(pd_entry_t* pd){

    paddr_t cr3 = (paddr_t)pd;

    mmu_map_page(cr3, 0xBABAB000, 0xF151C000, MMU_P | MMU_U); // Realizo el mapeo de 0xF151C000 a 0xBABAB000
}

// b. Programar la función void buffer_copy(pd_entry_t* pd, paddr_t phys, vaddr_t virt)
void buffer_copy(pd_entry_t* pd, paddr_t phys, vaddr_t virt){

    paddr_t cr3 = (paddr_t)pd;

    copy_page(phys, 0xF151C000);    // Copio de 0xF151C000 a una pagina física específica.
    
    // Realizo el mapeo de la página fisica de la tarea (copia de 0xF151C000) a virt con permisos para escribir ya que es propia
    mmu_map_page(cr3, virt, phys, MMU_P | MMU_U | MMU_W);   

}

// EXTRA

// task_killer es una tarea de nivel 0 encargada de deshabilitar cualquier tarea de nivel 3 que haya
// desperdiciado recursos por mucho tiempo. 

#define MMU_A (1 << 5) // Bit Accessed de la PTE

void killer_main_loop(void) {
  while (true) {
    for (int i = 0; i < MAX_TASKS; i++) {
      task_t* tarea = &tasks[i];

      if (tarea->sched_state == TASK_RUNNABLE &&  // No está bloqueada ni deshabilitada
          tarea->acceso != 0 &&             // Tiene acceso activo al buffer
          contador_de_ticks[i] > 100) {          // Lleva más de 100 ticks

        vaddr_t vaddr = (tarea->acceso == 1) ? (vaddr_t)0xBABAB000 : tarea->copia_virt;
        pt_entry_t* pte = mmu_get_pte(tarea->cr3, vaddr);

        if ((pte->attrs & MMU_A) == 0) {         // No leyó el buffer: la deshabilitamos
          tarea->acceso = 0;                     // deviceready deja de actualizarla
          tarea->sched_state = TASK_KILLED;       // sched_next_task no la vuelve a elegir

        } else {                                 // Lo leyó: empezamos una nueva ventana
          pte->attrs &= ~MMU_A;
          contador_de_ticks[i] = 0;
        }
      }
    }
  }
}

pt_entry_t* mmu_get_pte(uint32_t cr3, vaddr_t virt) {
    pd_entry_t* pd = (pd_entry_t*)CR3_TO_PAGE_DIR(cr3);
    pt_entry_t* pt = (pt_entry_t*)MMU_ENTRY_PADDR(pd[VIRT_PAGE_DIR(virt)].pt);
    return &pt[VIRT_PAGE_TABLE(virt)];
}


// 1) Contexto de la tarea: 

// ¿Cómo se agrega la nueva tarea al arreglo tasks[]? 

// Se agrega con create_task_kill buscando un slot libre en tasks[] y 
// se habilita con sched_enable_task

// ¿Qué campos de su contexto inicial debe inicializar? 
// (Mencione al menos EIP, ESP, EFLAGS y CR3). 

// Se inicializan EIP (killer_main_loop), ESP/EBP (tope de una página libre del kernel), 
// EFLAGS (con IF) y CR3 (identity mapping del kernel).

// ¿Hace falta agregar información nueva a task_t?

// Sí hace falta información nueva en task_t: el campo cs. 
// También un arreglo de ticks.

#define MAX_TASKS (1 /* Idle */ + 3 /* Tipo A */ + 1 /* Tipo B */ + 1 /* Killer */)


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

	// Agrego campos para el parcial cartucho
	uint8_t acceso;
	vaddr_t copia_virt;
	paddr_t copia_phys;
    
    // Agrego campos para el extra
    uint32_t cs; // selector de codigo de la tarea
} task_t;



// Tenemos una función que nos permite crear una tarea de nivel 3, inicializando su contexto en
// el arreglo tasks[]. Podemos aprovecharnos de este código y, con algunas modificaciones, crear una función
// que cree tareas de nivel 0.

/**
 * Crea una tarea en base a su tipo e indice número de tarea en la GDT
 */
static int8_t create_task(tipo_e tipo) {
  size_t task_id;
  for (task_id = 0; task_id < MAX_TASKS; task_id++) {
    if (tasks[task_id].sched_state == TASK_SLOT_FREE) {
      break;
    }
  }
  kassert(task_id < MAX_TASKS, "No hay entradas disponibles para crear una nueva tarea");

  tasks[task_id] = (task_t) {
    .eax = 0,
    .ebx = 0,
    .ecx = 0,
    .edx = 0,
    .esi = 0,
    .edi = 0,
    .esp = TASK_STACK_BASE,
    .ebp = TASK_STACK_BASE,
    .eip = TASK_CODE_VIRTUAL,
    .eflags = EFLAGS_IF,
    .cr3 = mmu_init_task_dir(task_code_start[tipo]),
    .cs = GDT_CODE_3_SEL,               // Nuevo: tarea de nivel 3
    .sched_state = TASK_PAUSED, 

    // Agrego campos para el parcial cartucho
    .acceso = 0,
    .copia_virt = 0,
    .copia_phys = 0
  };
  return task_id;
}

static int8_t create_task_kill(void) {
	size_t task_id;
	for (task_id = 0; task_id < MAX_TASKS; task_id++)
		if (tasks[task_id].sched_state == TASK_SLOT_FREE)
			break;
	kassert(task_id < MAX_TASKS,
	        "No hay entradas disponibles para crear una nueva tarea");
	vaddr_t stack = mmu_next_free_kernel_page();
	tasks[task_id] = (task_t) {
		.esp = stack + PAGE_SIZE,
		.ebp = stack + PAGE_SIZE,
		.eip = (vaddr_t)&killer_main_loop,
		.eflags = EFLAGS_IF,
        .cr3 = KERNEL_PAGE_DIR,
		.cs = GDT_CODE_0_SEL,
		.sched_state = TASK_PAUSED,
	};
	return task_id;
}

// modificar save_current_task_context en isr.asm

// ; Offsets de los campos de task_t (4 bytes c/u)
// %define TASK_ESP     28
// %define TASK_EIP     36
// %define TASK_EFLAGS  40
// %define TASK_CR3     44
// %define TASK_CS      60

// save_current_task_context:
//     push eax                    ; resguardamos eax
//     ; ... eax = &tasks[current_task]
//     ; ... guardamos los registros (incluido ecx)

//     mov ecx, [esp + 12]         ; CS de la tarea interrumpida
//     mov [eax + TASK_CS], ecx

//     test ecx, 3                 ; RPL del CS: nivel 0 o 3
//     jz .nivel_0
//     mov ecx, [esp + 20]         ; nivel 3: ESP apilado por el CPU
//     jmp .guardar_esp
// .nivel_0:
//     lea ecx, [esp + 20]         ; nivel 0: ESP justo arriba de EFLAGS
// .guardar_esp:
//     mov [eax + TASK_ESP], ecx
//     ; ...

// También debemos modificar switch_to_usermode en isr.asm


// switch_to_usermode:         // Tambien retoma tareas de nivel 0 (el nombre deja de ser preciso)
//     ; eax = &tasks[current_task]  (mismos TASK_*)
//     mov ecx, [eax + TASK_CR3]
//     mov cr3, ecx

//     test dword [eax + TASK_CS], 3
//     jz .nivel_0
//     push GDT_DATA_3_SEL             ; ss
//     push dword [eax + TASK_ESP]     ; esp
//     jmp .frame_comun
// .nivel_0:
//     mov esp, [eax + TASK_ESP]       ; pila de la tarea
// .frame_comun:
//     push dword [eax + TASK_EFLAGS]
//     push dword [eax + TASK_CS]
//     push dword [eax + TASK_EIP]

//     ; ... restauramos los registros
//     iret

// Modificamos la rutina del reloj

// extern add_tick_to_tasks
// global _isr32
// _isr32:
//     call save_current_task_context

//     call pic_finish1
//     call next_clock

//     call add_tick_to_tasks

//     call sched_next_task

//     ; ...

//     jmp switch_to_usermode


// Ticks que cada tarea lleva
// en estado TASK_RUNNABLE
uint8_t contador_de_ticks[MAX_TASKS] = {0};

void add_tick_to_tasks(void) {
  contador_de_ticks[current_task]++;
}


// 2. Cambio de contexto: save_current_task_context y switch_to_usermode suponen
// que la tarea interrumpida es de nivel 3. 
// ¿Qué cambia al guardar y al restaurar el contexto de una tarea de nivel 0?

// Al guardar: se mira el CS apilado. Si es de nivel 0, no hay SS/ESP en la pila, y el ESP 
// de la tarea es la dirección justo arriba de EFLAGS.

// Al restaurar: el CS sale del contexto y el iret a nivel 0 solo desapila EIP, CS y EFLAGS. 
// Hay que cargar antes el ESP de la tarea y apilar el frame sobre su pila.


// 3. GDT y TSS: ¿Hace falta agregar entradas en la GDT o modificar la TSS? ¿Qué pila
// usa el procesador al atender una interrupción mientras se ejecuta task_killer?

// La tarea ocupa un lugar más en tasks[].
// No hace falta entrada nueva en la GDT porque usa los segmentos de nivel 0 que ya existen. 
// Tampoco otra TSS, porque SS0:ESP0 solo se usa al cambiar de nivel de privilegio.

// Al interrumpir al killer, el procesador ya está en nivel 0, así que usa la pila de nivel 0 
// de la propia tarea (no cambia de pila).