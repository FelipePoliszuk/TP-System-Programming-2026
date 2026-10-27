; ** por compatibilidad se omiten tildes **
; ==============================================================================
; TALLER System Programming - Arquitectura y Organizacion de Computadoras - FCEN
; ==============================================================================

%include "print.mac"

global start

; Definiciones locales 
%define C_BG_GREEN      (0x2 << 4)
%define GDT_IDX_CODE_0 1
%define GDT_IDX_DATA_0 3
%define CR0_PE_BIT          0x00000001              ; Bit de habilitación de modo protegido en CR0
%define CR0_PG_BIT          0x80000000              ; Bit de habilitación de paginación en CR0

; Agreguen declaraciones extern según vayan necesitando
extern GDT_DESC
extern IDT_DESC
extern idt_init
extern screen_draw_layout
extern pic_reset
extern pic_enable   
extern mmu_init_kernel_dir
extern mmu_init_task_dir

; Definan correctamente estas constantes cuando las necesiten
; Selectores segun indices de la GDT (code_0=1, data_0=3)
%define CS_RING_0_SEL ((GDT_IDX_CODE_0 << 3) | TI_GDT | RPL_KERNEL)
%define DS_RING_0_SEL ((GDT_IDX_DATA_0 << 3) | TI_GDT | RPL_KERNEL)

%define TI_GDT 0
%define TI_LDT (1 << 2) 

%define RPL_KERNEL 0
%define RPL_USER 3

BITS 16
;; Saltear seccion de datos
jmp start

;;
;; Seccion de datos.
;; -------------------------------------------------------------------------- ;;
start_rm_msg db     'Iniciando kernel en Modo Real'
start_rm_len equ    $ - start_rm_msg

start_pm_msg db     'Iniciando kernel en Modo Protegido'
start_pm_len equ    $ - start_pm_msg

;;
;; Seccion de código.
;; -------------------------------------------------------------------------- ;;

;; Punto de entrada del kernel.
BITS 16
start:
    ; ==============================
    ; ||  Salto a modo protegido  ||
    ; ==============================

    ; Deshabilitar interrupciones (Parte 1: Pasaje a modo protegido)

    cli

    ; Cambiar modo de video a 80 X 50
    mov ax, 0003h
    int 10h ; set mode 03h
    xor bx, bx
    mov ax, 1112h
    int 10h ; load 8x8 font

    ; Imprimir mensaje de bienvenida - MODO REAL (Parte 1: Pasaje a modo protegido)
    print_text_rm start_rm_msg, start_rm_len, C_BG_GREEN, 10, 10

    ; Habilitar A20 (Parte 1: Pasaje a modo protegido)

    call A20_enable

    ; Cargar la GDT (Parte 1: Pasaje a modo protegido)

    lgdt [GDT_DESC]

    ; Setear el bit PE del registro CR0 (Parte 1: Pasaje a modo protegido)

    mov eax, cr0
    or eax, CR0_PE_BIT
    mov cr0, eax

    ; Saltar a modo protegido (far jump) (Parte 1: Pasaje a modo protegido)

    jmp CS_RING_0_SEL:modo_protegido

BITS 32
modo_protegido:
    ; (Parte 1: Pasaje a modo protegido) - A partir de aca, todo el codigo se va a ejectutar en modo protegido
    ; Establecer selectores de segmentos DS, ES, GS, FS y SS en el segmento de datos de nivel 0
    ; Pueden usar la constante DS_RING_0_SEL definida en este archivo

    mov di, DS_RING_0_SEL
    mov ds, di
    mov es, di
    mov gs, di
    mov fs, di
    mov ss, di

    ; Establecer el tope y la base de la pila (Parte 1: Pasaje a modo protegido)

    mov ebp, 0x25000
    mov esp, 0x25000

    ; Imprimir mensaje de bienvenida - MODO PROTEGIDO (Parte 1: Pasaje a modo protegido)

    print_text_pm start_pm_msg, start_pm_len, C_BG_GREEN, 10, 10

    ; Inicializar pantalla (Parte 1: Pasaje a modo protegido)

    call screen_draw_layout
    
    ; ===================================
    ; ||     (Parte 3: Paginación)     ||
    ; ===================================

    ; reemplazar la implementacion de la interrupcion 88 (ver comentarios en isr.asm)
    
    ; Inicializar el directorio de paginas

    call mmu_init_kernel_dir

    ; Cargar directorio de paginas 

    mov cr3, eax

    ; Habilitar paginacion 

    mov eax, cr0
    or eax, CR0_PG_BIT
    mov cr0, eax 

    ; ========================
    ; ||  (Parte 4: Tareas) ||
    ; ========================

    ; COMPLETAR - reemplazar la implementacion de la interrupcion 88 (ver comentarios en isr.asm)
    ; COMPLETAR - las funciones en tss.c
    ; COMPLETAR - Inicializar tss

    ; COMPLETAR - Inicializar el scheduler

    ; COMPLETAR - Inicializar las tareas


    ; ===================================
    ; ||   (Parte 2: Interrupciones)   ||
    ; ===================================

    ; Inicializar y cargar la IDT

    call idt_init
    lidt [IDT_DESC]


    ; Reiniciar y habilitar el controlador de interrupciones (ver pic.c)

    call pic_reset      ; remapear PIC
    call pic_enable     ; habilitar PIC


    ; COMPLETAR (Parte 4: Tareas)- Cargar tarea inicial

    ; Habilitar interrupciones (!! en etapas posteriores, evaluar si se debe comentar este código !!)

    sti                 ; habilitar interrupciones

        
    ; Tests para Parte 3 Paginación

    ; mov ebx, cr3

    ; push 0x18000
    ; call mmu_init_task_dir
    ; add esp, 4

    ; mov cr3, eax

    ; mov dword [0x07000000], 0x1234   ; -> #PF, imprime "Atendiendo page fault..."
    ; mov dword [0x07000004], 0x5678   ; -> ya mapeada, sin mensaje

    ; mov cr3, ebx

    
    ; NOTA: Pueden chequear que las interrupciones funcionen forzando a que se
    ;       dispare alguna excepción (lo más sencillo es usar la instrucción
    ;       `int3`)


    ; Probar Sys_call (para etapas posteriores, comentar este código)

    ; int 88
    ; int 98

    ; Probar generar una excepción (para etapas posteriores, comentar este código)

    ; int3
    
    ; ========================
    ; ||  (Parte 4: Tareas)  ||
    ; ========================
    
    ; COMPLETAR - Inicializar el directorio de paginas de la tarea de prueba

    ; COMPLETAR - Cargar directorio de paginas de la tarea

    ; COMPLETAR - Restaurar directorio de paginas del kernel

    ; COMPLETAR - Saltar a la primera tarea: Idle

    ; Ciclar infinitamente 
    mov eax, 0xFFFF
    mov ebx, 0xFFFF
    mov ecx, 0xFFFF
    mov edx, 0xFFFF
    jmp $

;; -------------------------------------------------------------------------- ;;

%include "a20.asm"