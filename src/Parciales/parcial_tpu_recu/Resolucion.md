### Estudiante: Felipe Poliszuk
### LU: 364_24

# Resolución

```c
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

```
## Ejercicio 1 (10 puntos)

Esta función debe correr en codigo de nivel 0 debido a que debe modificar la variable task_id idx_TPU_owner, que solo puede ser accedida por el kernel.

Dado un identificador de tarea/NPC, elige a esta tarea como nueva dueña de la TPU y le conceda acceso exclusivo al buffer de entrada.

```c
void make_task_TPU_owner(task_id new_owner){
    
    task_t* tarea = &tasks[new_owner];
    // No tengo que tener en cuenta el caso donde la TPU ya tiene dueño previo 

    idx_TPU_owner = new_owner;

    // Le doy acceso exclusivo a la tarea mapeando las 16 pags del buffer de entrada en ella
    mapear_rango(tarea->cr3, DIR_VIR_BUFF_ENTRADA, DIR_PYH_BUFF_ENTRADA, MMU_P | MMU_U | MMU_W, 64kb); // La mapeo con "MMU_W" para que pueda escribirlo
}
```

Defino una función como mmu_map_page pero para copiar directamente los 64 KiB (16 páginas)

```c
void mapear_rango(uint32_t cr3, vaddr_t virt_inicio, paddr_t física, uint32_t attrs, uint32_t tam) {

    vaddr_t inicio = virt_inicio & ~0xFFF;                  // primera página del rango
    vaddr_t fin    = virt_inicio + tam;                     // primer byte fuera del rango

    for (vaddr_t pagina = inicio; pagina < fin; pagina += PAGE_SIZE) {
        mmu_map_page(cr3, pagina, física, attrs);
    }
}
```
Un valor adecuado para char* virt_buf_entrada puede ser alguna direccion que no sea de kernel para tener exclusividad. Elijo 0x05500000.


## Ejercicio 2 (20 puntos)

Se llama a make_task_TPU_owner por primera vez al iniciar el sistema, cuando se carga la primera tarea, convirtiendola en lider. Esto es asi ya que es el momento en el que la TPU no tiene dueño.

Además se llama en la rutina de reloj, cada vez que se cambia de tarea, convirtiendo en lider a la siguiente tarea.

```asm
 ;; Rutina de atención del RELOJ
 ;; -------------------------------------------------------------------------- ;;
 global _isr32
 _isr32:

     call save_current_task_context
    
     pushad
     ; 1. Le decimos al PIC que vamos a atender la interrupción

     call pic_finish1
    
     ; 2. Imprimimos el reloj que gira en pantalla
    
     call next_clock
    
     call sched_next_task

     .fin:
     call tasks_tick ; DESCOMENTAR (Parte 4: Tareas)

     call tasks_screen_update ; DESCOMENTAR (Parte 4: Tareas)

     jmp switch_to_usermode 

```

Luego dentro de la función sched_next_task agregaríamos la función make_task_TPU_owner al momento de elegir la nueva tarea.
De esta forma, todas las tareas pueden hacer uso de la TPU. 

```c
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
    current_task = i;
    make_task_TPU_owner(i);                 // Convierto en lider a la tarea nueva
    return i;
  }

  // En el peor de los casos no hay ninguna tarea viva. Usemos la idle.
  return 0;
}
```

El llamado de la rutina lo realiza el pic a una frecuencia predeterminada.

## Ejercicio 3 (20 puntos)

Para implementar la syscall debemos agregar una nueva entrada en la IDT. Esta debe ser de nivel 3 debido a que queremos que sea llamada por las tareas (NPCs). A esta syscall la voy a llamar "stop" y la entrada será la número 90.

```c
void idt_init() {
    // ...
  IDT_ENTRY3(90);       // stop
    // ...
}
```
Además debemos implementar la rutina de atención dentro del archivo isr.asm.

En este caso la syscall stop es bloqueante, es decir, una vez que la tarea la llama queda a la espera de que la TPU termine de procesar los datos.

```asm
 ;; -------------------------------------------------------------------------- ;;
 global _isr_90
 _isr_90:

     call save_current_task_context       ; Guardo el contexto de la tarea que la llamo

     call aviso_TPU                       ; aviso para que la TPU comience el procesamiento de los valores del buffer de entrada

     call sched_next_task                 ; realizo el cambio de tarea

     jmp switch_to_usermode               ; Cargo el nuevo contexto desde tasks[]             
```

Se salta a otra tarea y luego eventualmente se volverá a la misma para procesar los datos por la salida.

```c
#define ES_PORT    0x1E0

void aviso_TPU(){
    // Escribiendo 0xAA en este puerto le avisamos a la TPU para que comience con el procesamiento
    outb(ES_PORT, 0xAA);      
}
```


## Ejercicio 4 (15 puntos)

La siguiente función va a ser llamada dentro de la rutina de interrupcion IRQ3, con el CR3 de la tarea que se está ejecutando en ese momento. Por este motivo no puedo usar la función rcr3() y debemos acceder al CR3 de la tarea que entrego los datos.
```c
void free_TPU(){

    task_t* tarea = &tasks[idx_TPU_owner];

    desmapear_rango(tarea->cr3, DIR_PYH_BUFF_ENTRADA, 64kb);
}
```
Implemento funcion para desmapear en un rango determinado
```c
void desmapear_rango(uint32_t cr3, vaddr_t virt_inicio, uint32_t tam) {

    vaddr_t inicio = virt_inicio & ~0xFFF;                  // primera página del rango
    vaddr_t fin    = virt_inicio + tam;                     // primer byte fuera del rango

    for (vaddr_t pagina = inicio; pagina < fin; pagina += PAGE_SIZE) {
        if (mmu_is_page_mapped(cr3, pagina)) {
            mmu_unmap_page(cr3, pagina);
        }
    }
}
```

Está función verifica si una dirección virtual está actualmente mapeada en un mapa de memoria (CR3) dado.

```c
bool mmu_is_page_mapped(uint32_t cr3, vaddr_t virt) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pd_index = VIRT_PAGE_DIR(virt);

  if ((pd[pd_index].attrs & MMU_P) == 0) { // MMU_P = bit "Presente"
      return false;
  }

  pt_entry_t *pt = (pt_entry_t *)MMU_ENTRY_PADDR(pd[pd_index].pt);
  uint32_t pt_index = VIRT_PAGE_TABLE(virt);

  if ((pt[pt_index].attrs & MMU_P) == 0) {
      return false;
  }

  return true;
}
```

## Ejercicio 5 (10 puntos)

Primero para la implementación de la rutina IRQ3 hay que agregar en el archivo idt.c la entrada para esta interrupción. Debe ser de nivel 0 ya que queremos que solo la TPU pueda disparar esta rutina. 


```c
void idt_init() {
    // ...
  IDT_ENTRY0(3);   // IRQ_3
    // ...
}
```
Luego hay que implementar la definición de la rutina en el archivo isr.asm

```asm
 ;; Rutina de atención del IRQ 3
 ;; -------------------------------------------------------------------------- ;;
 global _isr_3
 _isr_3:

     pushad                   ; Guardo el contexto de la tarea que fue interrumpida

     call pic_finish2         ; Le decimos al PIC que vamos a atender la interrupción

     call free_TPU            ; llamo a free_TPU

     call mapear_salida       ; llamo a mapear_salida
    
     .fin:

     popad                    ; Cargo el contexto de la tarea
     iret                     ; Vuelvo a la tarea
```

```c
void mapear_salida(){
    task_t* tarea = &tasks[idx_TPU_owner];
    mmu_map_page(tarea->cr3, DIR_PYH_BUFF_SALIDA, new_page_user(), MMU_U | MMU_P);
}
```


Dentro de la rutina se llama a free_TPU (que corre en nivel 0) para liberar el buffer de entrada debido a que la TPU ya finalizó de procesar los valores de entrada actuales.

El rol principal de esta interrupción en mi solución es liberar el buffer de entrada y volver a la tarea que habia entregado los datos en el buffer de entrada así busca el resultado de la operación en el buffer de salida de la TPU.

## Ejercicio 6 (15 puntos)
Si una tarea no dueña intenta escribir en el buffer de entrada generaría un Page Fault debido a no tener acceso a esa página en ese momento.

El traspaso de la TPU entre tareas esta a cargo del reloj, pero habría que modificar la rutina de atención para tener en cuenta el caso en el que la TPU ya está en uso.

Podríamos implementar una cola circular para que las tareas se vayan encolando y se haga un uso ordenado y exclusivo de la TPU.

Tendría la siguiente pinta:

```c
typedef struct {
    int8_t  ids[MAX_TASKS];
    uint8_t inicio;      // posición del primero
    uint8_t cantidad;    // cuántos hay encolados
} cola_t;

void cola_init(cola_t* c);
bool cola_vacia(cola_t* c);
bool encolar(cola_t* c, int8_t id);
int8_t desencolar(cola_t* c);
```

Si había una tarea esperando que se liberara la TPU y se vuelve dueña de la TPU no comienza a escribir en el buffer de entrada inmediatamente, debe esperar a que el buffer se libere. Este aviso llega a traves de la interrupción IRQ3, el cual llama a free_TPU.

## Ejercicio 7 (10 puntos)

El acceso al buffer de entrada es exclusivo debido a que vive en DIR_VIR_BUFF_ENTRADA, que es una dirección virtual del CR3 de cada tarea. Cada una de ellas puede hacer uso del buffer de entrada y nunca hay dos o más tareas usandolo, por lo que garantiza la exclusividad. Esto es debido a que cuando se termina de usar "free_TPU" desmapea la entrada del buffer.

Las tareas pueden acceder al buffer de salida debido a que cuando la TPU dispara la interrupción, esta mapea la salida del buffer a la tarea que lo necesita. También se podría haber mapeado la salida cuando se hace dueño, debido a que no hay restricciones de exclusividad. Tampoco habría que desmapear esta salida.

Para lograr esto, debemos mapear para cada tarea, una página (debido a que son 4kb) a la dirección virtual 0x0C0FE000, donde cada tarea verá su propio mapa de decisiones distinto.  Este mapeo NO tiene que tener permisos de de escritura, de esta forma pueden leer el contenido pero no cambiarlo.

Se logra que los mapas de decisiones sean independientes entre sí debido a que para traducir esa dirección virtual a una física, se usa el CR3 de cada tarea, el cual si es distinto. De esta forma para todas las tareas el mapa lo tienen en 0x0C0FE000, pero eso se traduce a distintas páginas físicas.


## Funciones

Las funciones que implementé estan definidas arriba, y luego use las siguientes del TP sin modificar:

```c
/**
 * mmu_map_page agrega las entradas necesarias a las estructuras de paginación de modo de que
 * la dirección virtual virt se traduzca en la dirección física phy con los atributos definidos en attrs
 * @param cr3 el contenido que se ha de cargar en un registro CR3 al realizar la traducción
 * @param virt la dirección virtual que se ha de traducir en phy
 * @param phy la dirección física que debe ser accedida (dirección de destino)
 * @param attrs los atributos a asignar en la entrada de la tabla de páginas
 */
void mmu_map_page(uint32_t cr3, vaddr_t virt, paddr_t phy, uint32_t attrs) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);

  uint32_t pdi = VIRT_PAGE_DIR(virt);
  uint32_t pti = VIRT_PAGE_TABLE(virt);

  // Verificamos si la tabla de páginas no existe (bit de Presente = 0)
  if ((pd[pdi].attrs & MMU_P) == 0) {
    paddr_t addr = mmu_next_free_kernel_page();
    zero_page(addr);
    pd[pdi].pt = (addr >> 12);
  }

  pt_entry_t *ptb = (pt_entry_t *)(pd[pdi].pt << 12);

  pd[pdi].attrs = pd[pdi].attrs | attrs | MMU_P;
  ptb[pti].attrs = attrs | MMU_P;

  ptb[pti].page = (phy >> 12);

  tlbflush();
}

/**
 * mmu_unmap_page elimina la entrada vinculada a la dirección virt en la tabla de páginas correspondiente
 * @param virt la dirección virtual que se ha de desvincular
 * @return la dirección física de la página desvinculada
 */
paddr_t mmu_unmap_page(uint32_t cr3, vaddr_t virt) {

  pd_entry_t *pd = (pd_entry_t *)CR3_TO_PAGE_DIR(cr3);
  uint32_t pdi = VIRT_PAGE_DIR(virt);
  uint32_t pti = VIRT_PAGE_TABLE(virt);

  // Me fijo que la Tabla de Páginas exista
  if ((pd[pdi].attrs & MMU_P) != 0) {
      
      pt_entry_t *pt = (pt_entry_t *)(pd[pdi].pt << 12);
      paddr_t phy_addr = (pt[pti].page << 12);

      pt[pti].attrs = 0; 
      pt[pti].page = 0;

      tlbflush();

      return phy_addr;
  }

  // Si la tabla no existía, la página ya estaba desmapeada
  return 0; 
}
```