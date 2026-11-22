#include "../types.h"
#include "../mmu.h"
#include "../mmu.c"
#include "../defines.h"
#include "../colors.h"
#include "../i386.h"
#include "../kassert.h"
#include "../gdt.h"
#include "../idt.h"
#include "../isr.h"
#include "../pic.h"
#include "../tss.h"
#include "../sched.h"
#include "../tasks.h"
#include "../task_defines.h"
#include "../shared.h"
#include "../screen.h"
#include "../keyboard_input.h"
#include "../tasks.c"

// Funciones auxiliares 

// ---------------------------- Paginas ----------------------------
extern paddr_t     virt_to_phy(uint32_t cr3, vaddr_t virt);                             // Traduce dirección virtual a física 
extern bool        mmu_is_page_mapped(uint32_t cr3, vaddr_t virt);                      // Verifica si una dirección virtual está mapeada en un cr3 dado
extern void        desmapear_rango(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam);    // Desmapea un rango de paginas
extern uint32_t    contar_paginas_mapeadas(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam);  // Cuenta las paginas mapeadas de un rango
extern pt_entry_t* mmu_get_pte(uint32_t cr3, vaddr_t virt);                             // Devuelve un puntero a la Page Table Entry (PTE) de una dirección virtual
extern bool        page_fault_handler(vaddr_t virt);                                    // Modificación del page_fault_handler
extern paddr_t     garantizar_y_limpiar_pagina(uint32_t cr3, vaddr_t virt);             // Devuelve pagina fisica a la cual mapea virt

// Realiza la copia de una pagina virtual a otra virtual entre dos tareas 
extern void        copiar_pagina_entre_tareas(uint32_t cr3_src, vaddr_t va_src, uint32_t cr3_dst, vaddr_t va_dst);  
// Memoria compartida entre dos tareas: pide una física nueva, la limpia y la mapea en las dos tareas, cada una con sus propios permisos
extern paddr_t     mapear_compartida(uint32_t cr3_a, vaddr_t va_a, uint32_t attrs_a, uint32_t cr3_b, vaddr_t va_b, uint32_t attrs_b);
// ------------------------------------------------------------------
// ---------------------------- Tareas ----------------------------
extern int8_t      create_kernel_task(void (*funcion)(void));                           // Crea una tarea de nivel 0 que ejecuta función y devuelve su id
extern void        reiniciar_contexto_tarea(int8_t task_id);                            // Deja los registros de la tarea como al crearla
extern void        intercambiar_registros(int8_t a, int8_t b);                          // Intercambia los registros de propósito general de dos tareas
extern void*       traducir_puntero_tarea(vaddr_t virt_tarea, int8_t task_id_tarea);    // Devuelve un puntero usable por el kernel a una virtual de otra tarea (NULL si no está mapeada)
extern void        liberar_puntero_tarea(void);                                         // Deshace el mapeo temporal de traducir_puntero_tarea
// ------------------------------------------------------------------
// ---------------------------- Cola ----------------------------
extern void        cola_init(cola_t* c);                // Inicializa la cola vacía
extern bool        cola_vacia(cola_t* c);               // Verifica si la cola no tiene elementos
extern bool        encolar(cola_t* c, int8_t id);       // Agrega un id al final (false si está llena)
extern int8_t      desencolar(cola_t* c);               // Saca y devuelve el primer id (-1 si está vacía)
// ------------------------------------------------------------------

// Bit Accessed de una PTE (no está en defines.h)
#define MMU_A (1 << 5)

// Virtual temporal para que el kernel vea una física ajena desde el CR3 activo.
// copy_page ya usa 0xA00000 y 0xB00000, así que uso otra para no pisarlas.
// Está fuera del identity mapping (> 0x3FFFFF) y no la usa ninguna tarea.
#define TEMP_KERNEL_PAGE_VIRT 0xC00000

// =========================== Paginas ===========================

/**
 * Obtiene la dirección física (base de la página) a partir de una dirección
 * virtual y un cr3. Devuelve 0 si la página no está mapeada.
 */
paddr_t virt_to_phy(uint32_t cr3, vaddr_t virt) {

  if (!mmu_is_page_mapped(cr3, virt)) {
      return 0;
  }

  pt_entry_t *pte = mmu_get_pte(cr3, virt);
  return MMU_ENTRY_PADDR(pte->page);
}

/**
 * Verifica si una dirección virtual está actualmente mapeada (presente)
 * en un mapa de memoria (cr3) dado.
 */
bool mmu_is_page_mapped(uint32_t cr3, vaddr_t virt) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pd_index = VIRT_PAGE_DIR(virt);

  // 1. ¿Está presente la Tabla de Páginas (Page Table)?
  if ((pd[pd_index].attrs & MMU_P) == 0) { // MMU_P = bit "Presente"
      return false;
  }

  // 2. Obtener la Page Table
  pt_entry_t *pt = (pt_entry_t *)MMU_ENTRY_PADDR(pd[pd_index].pt);
  uint32_t pt_index = VIRT_PAGE_TABLE(virt);

  // 3. ¿Está presente la Página (Page) en sí?
  if ((pt[pt_index].attrs & MMU_P) == 0) {
      return false;
  }

  return true; // ¡La página está mapeada!
}

// Mapea [virt_inicio, virt_inicio+tam) a [fis_inicio, fis_inicio+tam) en cr3.
// virt_inicio y fis_inicio alineadas a página; tam múltiplo de 4 KiB.
void mapear_rango(uint32_t cr3, vaddr_t virt_inicio, paddr_t fis_inicio, uint32_t tam, uint32_t attr) {
    for (uint32_t off = 0; off < tam; off += PAGE_SIZE) {
        mmu_map_page(cr3, virt_inicio + off, fis_inicio + off, attr);
    }
}

/**
 * Desmapea todas las páginas mapeadas del rango [virt_inicio, virt_inicio + tam)
 * en el cr3 dado. Las que nunca se mapearon se saltean (patrón de Malloco:
 * free de una reserva con lazy allocation, donde solo se mapearon las páginas
 * que la tarea llegó a tocar).
 * mmu_unmap_page ya hace tlbflush. La física no se libera (el TP no tiene free
 * de páginas físicas).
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

/**
 * Cuenta las páginas mapeadas del rango [virt_inicio, virt_inicio + tam) en el
 * cr3 dado (patrón de Parejas: cuánta memoria usa una región asignada bajo
 * demanda). Mismo recorrido que desmapear_rango, pero cuenta en vez de desmapear.
 * Devuelve cantidad de páginas: multiplicar por PAGE_SIZE para obtener bytes.
 * Corre en nivel 0 y no hace falta cambiar de CR3: las tablas están en el kernel.
 */
uint32_t contar_paginas_mapeadas(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam) {

    uint32_t cantidad = 0;
    vaddr_t inicio = virt_inicio & ~0xFFF;                  // primera página del rango
    vaddr_t fin    = virt_inicio + tam;                     // primer byte fuera del rango

    for (vaddr_t pagina = inicio; pagina < fin; pagina += PAGE_SIZE) {
        if (mmu_is_page_mapped(cr3, pagina)) {
            cantidad++;
        }
    }
    return cantidad;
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

/**
 * Verifica si una dirección virtual está mapeada en el cr3 dado.
 * Si NO lo está: pide una página física, la mapea y la limpia (ceros).
 * Devuelve la física de la página (nueva o la que ya estaba).
 *
 * La limpia a través de una virtual temporal en el CR3 activo: zero_page recibe
 * una VIRTUAL del CR3 activo, y la física de usuario (>= 0x400000) no está en el
 * identity mapping.
 * Funciona aunque cr3 no sea el CR3 activo (página de otra tarea).
 */
paddr_t garantizar_y_limpiar_pagina(uint32_t cr3, vaddr_t virt) {

    if (mmu_is_page_mapped(cr3, virt)) {
        return virt_to_phy(cr3, virt);
    }

    // 1. Pedir página física nueva
    paddr_t nueva_pag = mmu_next_free_user_page();

    // 2. Mapearla en el CR3 de la tarea correspondiente (Usuario, Presente, RW)
    mmu_map_page(cr3, virt, nueva_pag, MMU_P | MMU_U | MMU_W);

    // 3. Limpiarla a través de una virtual temporal en el CR3 activo
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, nueva_pag, MMU_P | MMU_W);
    zero_page(TEMP_KERNEL_PAGE_VIRT);
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);

    return nueva_pag;
}

/**
 * Copia una página (4 KB) de una tarea a otra (patrón de la Fábrica).
 * Si alguna de las dos páginas no está mapeada, la crea limpia antes.
 * Funciona aunque ninguno de los dos cr3 sea el activo: copy_page recibe
 * físicas y las mapea temporalmente en el CR3 actual.
 * Uso: copiar_pagina_entre_tareas(tasks[prod].cr3, 0x0AAAA000, tasks[sol].cr3, 0x0BBBB000);
 */
void copiar_pagina_entre_tareas(uint32_t cr3_src, vaddr_t va_src,
                                uint32_t cr3_dst, vaddr_t va_dst) {

    // 1. Asegurar que las dos páginas existan y obtener sus físicas
    paddr_t phy_src = garantizar_y_limpiar_pagina(cr3_src, va_src);
    paddr_t phy_dst = garantizar_y_limpiar_pagina(cr3_dst, va_dst);

    // 2. Copiar (copy_page(dst, src), las dos físicas)
    copy_page(phy_dst, phy_src);
}

/**
 * Memoria compartida entre dos tareas (patrón de Parejas).
 * Pide una física nueva, la limpia y la mapea en las dos tareas, cada una
 * con sus propios permisos (por ejemplo, W solo para quien escribe).
 * Devuelve la física compartida (guardala si después hay que desmapear).
 * Uso: mapear_compartida(tasks[a].cr3, va, MMU_P|MMU_U|MMU_W,
 *                        tasks[b].cr3, va, MMU_P|MMU_U);   // b solo lee
 */
paddr_t mapear_compartida(uint32_t cr3_a, vaddr_t va_a, uint32_t attrs_a,
                          uint32_t cr3_b, vaddr_t va_b, uint32_t attrs_b) {

    // 1. Física nueva para compartir
    paddr_t phy = mmu_next_free_user_page();

    // 2. Limpiarla a través de la virtual temporal en el CR3 activo
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, phy, MMU_P | MMU_W);
    zero_page(TEMP_KERNEL_PAGE_VIRT);
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);

    // 3. Mapear la MISMA física en las dos tareas
    mmu_map_page(cr3_a, va_a, phy, attrs_a);
    mmu_map_page(cr3_b, va_b, phy, attrs_b);

    return phy;
}

/**
 * TEMPLATE de page_fault_handler para parciales: reemplaza al de mmu.c
 * (no pueden convivir los dos con el mismo nombre).
 * Corre con el CR3 de la tarea que produjo el fault, así que rcr3() es el suyo.
 *
 * Caso A: on-demand del TP, mapea la física fija compartida.
 * Caso B: lazy allocation, mapea una física nueva en la página que falló y
 * después la limpia por su virtual (primero mapear, después zero_page).
 * Devuelve false si el acceso es inválido.
 */
bool page_fault_handler(vaddr_t virt) {

    vaddr_t pagina = virt & ~0xFFF;   // base de la página que falló

    // --- CASO A: BAJO DEMANDA (TP) ---
    // Todas las tareas ven la misma física fija.
    if (virt >= ON_DEMAND_MEM_START_VIRTUAL &&
        virt <= ON_DEMAND_MEM_END_VIRTUAL) {

        mmu_map_page(rcr3(), pagina, ON_DEMAND_MEM_START_PHYSICAL, MMU_P | MMU_U | MMU_W);
        return true;
    }

    // --- CASO B: LAZY ALLOCATION (Malloco) ---
    // esMemoriaReservada depende del parcial: tiene que validar que la dirección
    // esté reservada por current_task y que la reserva siga activa.
    if (esMemoriaReservada(virt)) {

        // Física nueva: cada página es única para esta tarea.
        mmu_map_page(rcr3(), pagina, mmu_next_free_user_page(), MMU_P | MMU_U | MMU_W);
        zero_page(pagina);   // ya está mapeada en el CR3 activo: se limpia por su virtual
        return true;
    }

    return false; // Acceso inválido
}

// =========================== Tareas ============================

/**
 * Crea una tarea de nivel 0 que ejecuta `funcion` y devuelve su id (patrón del
 * cartucho: task_killer, y de Malloco: garbage_collector).
 * Carga una entrada de tasks[] como create_task, pero de nivel 0: cs de nivel 0,
 * directorio del kernel y pila en una página del kernel. Queda en TASK_PAUSED.
 *
 * REQUISITOS para que funcione (ver sección "Tarea de nivel 0" del doc):
 *  - Agregar el campo `uint32_t cs;` al final de task_t (pasa a 64 bytes,
 *    TASK_CS = 60, imul 16*4 en isr.asm) y poner .cs = GDT_CODE_3_SEL en create_task.
 *  - Sumar 1 a MAX_TASKS para el slot de esta tarea.
 *  - save_current_task_context y switch_to_usermode con la rama de nivel 0
 *    (test ecx, 3: sin cambio de pila, iret de 3 valores).
 *  - La GDT y la TSS del sistema no se tocan.
 */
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
        .eip = (uint32_t)funcion,        // función del kernel (ej.: killer_main_loop)
        .eflags = EFLAGS_IF,             // con interrupciones, para que el reloj la desaloje
        .cr3 = KERNEL_PAGE_DIR,          // usa el directorio del kernel
        .cs = GDT_CODE_0_SEL,            // RPL 0: switch_to_usermode toma la rama de nivel 0
        .sched_state = TASK_PAUSED,      // la habilita tasks_init o el parcial con sched_enable_task
    };

    return task_id;
}

/**
 * Deja los registros de tasks[id] como los carga create_task, para que la
 * tarea arranque desde el principio la próxima vez que se la elija
 * (patrón de la Fábrica: "restaurar la tarea a su estado inicial").
 *
 * NO toca cr3 ni sched_state: pausarla o habilitarla lo decide quien llama.
 * NO desmapea páginas: si la tarea usó páginas nuevas, desmapearlas aparte
 * con mmu_unmap_page(tasks[id].cr3, ...) o desmapear_rango.
 *
 * CUÁNDO: si se llama sobre current_task dentro de una syscall, tiene que ir
 * DESPUÉS de save_current_task_context (si no, el save pisa lo reiniciado)
 * y ANTES de sched_next_task / switch_to_usermode.
 * Para una tarea de nivel 0, cambiar eip/esp por los de create_kernel_task.
 */
void reiniciar_contexto_tarea(int8_t task_id) {
    task_t* t = &tasks[task_id];

    t->eax = 0;
    t->ebx = 0;
    t->ecx = 0;
    t->edx = 0;
    t->esi = 0;
    t->edi = 0;
    t->esp = TASK_STACK_BASE;
    t->ebp = TASK_STACK_BASE;
    t->eip = TASK_CODE_VIRTUAL;
    t->eflags = EFLAGS_IF;
}

/**
 * Intercambia los registros de propósito general (eax, ebx, ecx, edx, esi, edi)
 * entre dos tareas (patrón de Swap). No toca ebp, esp ni eip.
 * Trabaja sobre el contexto guardado en tasks[]: la rutina tiene que haber
 * llamado a save_current_task_context y terminar con switch_to_usermode.
 * Con pushad/popad NO sirve: el popad pisaría el intercambio.
 */
void intercambiar_registros(int8_t a, int8_t b) {
    task_t* ta = &tasks[a];
    task_t* tb = &tasks[b];
    uint32_t tmp;

    tmp = ta->eax; ta->eax = tb->eax; tb->eax = tmp;
    tmp = ta->ebx; ta->ebx = tb->ebx; tb->ebx = tmp;
    tmp = ta->ecx; ta->ecx = tb->ecx; tb->ecx = tmp;
    tmp = ta->edx; ta->edx = tb->edx; tb->edx = tmp;
    tmp = ta->esi; ta->esi = tb->esi; tb->esi = tmp;
    tmp = ta->edi; ta->edi = tb->edi; tb->edi = tmp;
}

/**
 * Devuelve un puntero usable por el kernel a una dirección virtual de OTRA tarea
 * (su CR3 no es el activo), para leer o escribir un dato puntual en su memoria.
 * Mapea temporalmente la página de la tarea en el CR3 activo y devuelve un
 * puntero válido mientras dure el mapeo. Devuelve NULL si no está mapeada.
 * No se puede usar la física directo como puntero: solo 0x000000-0x3FFFFF está
 * en el identity mapping, y la memoria de tareas empieza en 0x400000.
 * IMPORTANTE: llamar a liberar_puntero_tarea() al terminar de usarlo, y no
 * usar dos punteros a la vez (comparten TEMP_KERNEL_PAGE_VIRT).
 */
void* traducir_puntero_tarea(vaddr_t virt_tarea, int8_t task_id_tarea) {

    // 1. Física de la página de la tarea (0 si no está mapeada)
    paddr_t phy_pagina = virt_to_phy(tasks[task_id_tarea].cr3, virt_tarea);
    if (phy_pagina == 0) return NULL;

    // 2. Mapeo temporal en el CR3 activo (sin MMU_U: accede el kernel)
    mmu_map_page(rcr3(), TEMP_KERNEL_PAGE_VIRT, phy_pagina, MMU_P | MMU_W);

    // 3. Puntero = virtual temporal + offset dentro de la página
    return (void*)(TEMP_KERNEL_PAGE_VIRT + VIRT_PAGE_OFFSET(virt_tarea));
}

/**
 * Deshace el mapeo temporal que hizo traducir_puntero_tarea.
 */
void liberar_puntero_tarea(void) {
    mmu_unmap_page(rcr3(), TEMP_KERNEL_PAGE_VIRT);
}

// ============================ Cola =============================

/**
 * Cola circular de ids de tarea (patrón de OrgaStation y Fábrica):
 * tareas que esperan un recurso. Se declara global, por ejemplo:
 *     cola_t cola_espera;          // y cola_init(&cola_espera) al iniciar
 * Al bloquear:   encolar(&cola_espera, current_task); sched_disable_task(current_task);
 * Al liberar:    int8_t id = desencolar(&cola_espera);
 *                if (id != -1) { asignar el recurso a id; sched_enable_task(id); }
 * Capacidad MAX_TASKS: cada tarea puede estar a lo sumo una vez.
 */
typedef struct {
    int8_t  ids[MAX_TASKS];
    uint8_t inicio;      // posición del primero
    uint8_t cantidad;    // cuántos hay encolados
} cola_t;

void cola_init(cola_t* c) {
    c->inicio = 0;
    c->cantidad = 0;
}

bool cola_vacia(cola_t* c) {
    return c->cantidad == 0;
}

// Devuelve false si la cola está llena
bool encolar(cola_t* c, int8_t id) {
    if (c->cantidad == MAX_TASKS) return false;
    uint8_t fin = (c->inicio + c->cantidad) % MAX_TASKS;
    c->ids[fin] = id;
    c->cantidad++;
    return true;
}

// Devuelve -1 si la cola está vacía
int8_t desencolar(cola_t* c) {
    if (cola_vacia(c)) return -1;
    int8_t id = c->ids[c->inicio];
    c->inicio = (c->inicio + 1) % MAX_TASKS;
    c->cantidad--;
    return id;
}

// 0x400000 = 4 MB: el identity mapping cubre 0x000000 a 0x3FFFFF.
