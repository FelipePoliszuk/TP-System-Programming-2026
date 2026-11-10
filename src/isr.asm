; ** por compatibilidad se omiten tildes **
; ==============================================================================
; System Programming - ORGANIZACION DE COMPUTADOR II - FCEN
; ==============================================================================
;
; Definicion de rutinas de atencion de interrupciones

%include "print.mac"
%define CS_RING_0_SEL    (1 << 3)

%define SHARED_TICK_COUNT 0x1D000
BITS 32

sched_task_offset:     dd 0xFFFFFFFF
sched_task_selector:   dw 0xFFFF

;; PIC
extern pic_finish1

;; Sched
extern sched_next_task
extern kernel_exception
extern page_fault_handler

;; Tasks
extern tasks_tick
extern tasks_screen_update
extern tasks_syscall_draw
extern tasks_input_process
extern tasks
extern current_task

;; Keyboard
extern process_scancode

;; Definición de MACROS
;; -------------------------------------------------------------------------- ;;

%macro ISRc 1
    push DWORD %1
    ; Stack State:
    ; [ INTERRUPT #] esp
    ; [ ERROR CODE ] esp + 0x04
    ; [ EIP        ] esp + 0x08
    ; [ CS         ] esp + 0x0c
    ; [ EFLAGS     ] esp + 0x10
    ; [ ESP        ] esp + 0x14 (if DPL(cs) == 3)
    ; [ SS         ] esp + 0x18 (if DPL(cs) == 3)

    ; GREGS
    pushad
    ; Check for privilege change before anything else.
    mov edx, [esp + (8*4 + 3*4)]

    ; SREGS
    xor eax, eax
    mov ax, ss
    push eax
    mov ax, gs
    push eax
    mov ax, fs
    push eax
    mov ax, es
    push eax
    mov ax, ds
    push eax
    mov ax, cs
    push eax

    ; CREGS
    mov eax, cr4
    push eax
    mov eax, cr3
    push eax
    mov eax, cr2
    push eax
    mov eax, cr0
    push eax

    cmp edx, CS_RING_0_SEL
    je .ring0_exception

    ; COMPLETAR (opcional) (Parte 4: Tareas):
    ;   Si caemos acá es porque una tarea causó una excepción
    ;   En lugar de frenar el sistema podríamos matar la tarea (o reiniciarla)
    ;   ¿Cómo harían eso?
    call kernel_exception
    add esp, 10*4
    popad

    xchg bx, bx
    jmp $


.ring0_exception:
    call kernel_exception
    add esp, 10*4
    popad

    xchg bx, bx
    jmp $

%endmacro

; ISR that pushes an exception code.
%macro ISRE 1
global _isr%1

_isr%1:
  ISRc %1
%endmacro

; ISR That doesn't push an exception code.
%macro ISRNE 1
global _isr%1

_isr%1:
  push DWORD 0x0
  ISRc %1
%endmacro

;; Rutina de atención de las EXCEPCIONES
;; -------------------------------------------------------------------------- ;;
ISRNE 0
ISRNE 1
ISRNE 2
ISRNE 3
ISRNE 4
ISRNE 5
ISRNE 6
ISRNE 7
ISRE 8
ISRNE 9
ISRE 10
ISRE 11
ISRE 12
ISRE 13
; ; ISRE 14 ; comentar esta línea en la parte 3 (paginación)
ISRNE 15
ISRNE 16
ISRE 17
ISRNE 18
ISRNE 19
ISRNE 20



;; Rutina de atención de Page Fault
;; -------------------------------------------------------------------------- ;;
global _isr14

_isr14:
    ; Estamos en un page fault.
      pushad

      mov eax, cr2              ; dirección virtual que causó el fault
      push eax
      call page_fault_handler   ; bool page_fault_handler(vaddr_t virt)
      add esp, 4

      test al, al
      jnz .fin                  ; true -> era el área on-demand, ya se mapeó

    .ring0_exception:
    ; Acá solo deberíamos llegar si ocurrió un page fault fuera del area compartida.
      call kernel_exception
      jmp $

    .fin:
      popad
      add esp, 4                ; error code
      iret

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
    
    ; 3. (Parte 4: Tareas) Realizamos el cambio de tareas en caso de ser necesario
    call sched_next_task


    .fin:
    ; 3. Actualizamos las estructuras compartidas ante el tick del reloj
    call tasks_tick ; DESCOMENTAR (Parte 4: Tareas)

    ; 4. Actualizamos la "interfaz" del sistema en pantalla
    call tasks_screen_update ; DESCOMENTAR (Parte 4: Tareas)

    jmp switch_to_usermode 


;; Rutina de atención del TECLADO
;; -------------------------------------------------------------------------- ;;
global _isr33
_isr33:
    pushad
    ; 1. Le decimos al PIC que vamos a atender la interrupción

    call pic_finish1
    
    ; 2. Leemos la tecla desde el teclado y la procesamos
    
    in al, 0x60    
    push eax       
    call tasks_input_process
    add esp, 4     

    popad
    iret

;; Rutinas de atención de las SYSCALLS
;; -------------------------------------------------------------------------- ;;

global _isr88
; Implementar la rutina
; Para la seccion de interrupciones: que modifique el valor de eax por 0x58
; Para las secciones de paginación y tareas: que llame a la funcion task_syscall_draw
_isr88:

  ; Interrupciones
  ; mov eax, 0x58
  ; iret
  
  ; Paginación y Tareas
  pushad
  push eax
  call tasks_syscall_draw
  add esp, 4
  popad

  iret  

; Implementar la rutina
; La rutina debe modificar el valor de eax por 0x62
global _isr98
_isr98:
  
  mov eax, 0x62

  iret


; PushAD Order
%define offset_EAX 28
%define offset_ECX 24
%define offset_EDX 20
%define offset_EBX 16
%define offset_ESP 12
%define offset_EBP 8
%define offset_ESI 4
%define offset_EDI 0

global switch_to_usermode
switch_to_usermode:
    mov eax, [current_task]
    imul eax, 12 * 4             ; task_t size
    lea eax, [tasks + eax]

    mov ecx, [eax + 4 * 11]
    mov cr3, ecx

    push ((4 << 3) | 3)          ; ss
    push DWORD [eax + 4 * 7]     ; esp
    push DWORD [eax + 4 * 10]    ; eflags
    push ((2 << 3) | 3)          ; cs
    push DWORD [eax + 4 * 9]     ; eip

    mov ebp, [eax + 4 * 8]
    mov edi, [eax + 4 * 6]
    mov esi, [eax + 4 * 5]
    mov edx, [eax + 4 * 4]
    mov ecx, [eax + 4 * 3]
    mov ebx, [eax + 4 * 2]
    mov eax, [eax + 4 * 1]

    iret ; jmp to usermode

global save_current_task_context
save_current_task_context:
    push eax

    mov eax, [current_task]
    imul eax, 12 * 4           ; task_t size
    lea eax, [tasks + eax]

    mov [eax + 4 * 8], ebp
    mov [eax + 4 * 6], edi
    mov [eax + 4 * 5], esi
    mov [eax + 4 * 4], edx
    mov [eax + 4 * 3], ecx
    mov [eax + 4 * 2], ebx

    mov ecx, [esp]             ; eax
    mov [eax + 4 * 1], ecx

    mov ecx, cr3
    mov [eax + 4 * 11], ecx

    mov ecx, [esp + 20]        ; esp
    mov [eax + 4 * 7], ecx

    mov ecx, [esp + 16]        ; eflags
    mov [eax + 4 * 10], ecx

    mov ecx, [esp + 8]         ; eip
    mov [eax + 4 * 9], ecx 

    ; mov ecx, [eax + 4 * 3]     ; restauro ECX desde el struct 
    ; pop eax                    ; restauro EAX (en lugar de add esp, 4)

    add esp, 4
    ret

;; Funciones Auxiliares
;; -------------------------------------------------------------------------- ;;
isrNumber:           dd 0x00000000
isrClock:            db '|/-\'
next_clock:
        pushad
        inc DWORD [isrNumber]
        mov ebx, [isrNumber]
        cmp ebx, 0x4
        jl .ok
                mov DWORD [isrNumber], 0x0
                mov ebx, 0
        .ok:
                add ebx, isrClock
                print_text_pm ebx, 1, 0x0f, 49, 79
                popad
        ret
