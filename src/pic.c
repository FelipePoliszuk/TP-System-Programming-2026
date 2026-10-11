/* ** por compatibilidad se omiten tildes **
================================================================================
 TALLER System Programming - ORGANIZACION DE COMPUTADOR II - FCEN
================================================================================

  Rutinas del controlador de interrupciones.
*/
#include "pic.h"

#define PIC1_PORT 0x20
#define PIC2_PORT 0xA0

static __inline __attribute__((always_inline)) void outb(uint32_t port,
                                                         uint8_t data) {
  __asm __volatile("outb %0,%w1" : : "a"(data), "d"(port));
}
void pic_finish1(void) { outb(PIC1_PORT, 0x20); }
void pic_finish2(void) {
  outb(PIC1_PORT, 0x20);
  outb(PIC2_PORT, 0x20);
}

// Implementar pic_reset()
void pic_reset() {
  outb(PIC1_PORT, 0x11);          // ICW1 - Inicialización
  outb(PIC1_PORT + 1, 0x20);      // ICW2 - Remapeo  
  outb(PIC1_PORT + 1, 0x04);      // ICW3 - Cascada
  outb(PIC1_PORT + 1, 0x01);      // ICW4 - Entorno
  outb(PIC1_PORT + 1, 0xFF);      // OCW1 - Deshabilitar temporalmente todas las interrupciones

  outb(PIC2_PORT, 0x11);          // ICW1 - Inicialización
  outb(PIC2_PORT + 1, 0x28);      // ICW2 - Remapeo 
  outb(PIC2_PORT + 1, 0x02);      // ICW3 - Cascada
  outb(PIC2_PORT + 1, 0x01);      // ICW4 - Entorno
  outb(PIC2_PORT + 1, 0xFF);      // OCW1 - Deshabilitar temporalmente todas las interrupciones
}

// outb(PIC1_PORT, 0x11): (ICW1) Se envía al puerto de comandos (0x20). El valor 0x11 le indica al PIC que inicie su secuencia de reseteo, 
// que va a trabajar en modo cascada (conectado a otro PIC) y que espere una cuarta palabra de configuración (ICW4).   

// outb(PIC1_PORT + 1, 0x20);: (ICW2) Se envía al puerto de datos (0x21). Le indica al PIC1 que su interrupción base será la 32 (0x20). 
// Así, sus interrupciones de hardware irán de la 32 a la 39.   

// outb(PIC1_PORT + 1, 0x04);: (ICW3) Le avisa al PIC1 (Master) que tiene un PIC esclavo conectado en su línea IRQ2 (el valor 0x04 en binario es 00000100, 
// indicando el bit 2).   

// outb(PIC1_PORT + 1, 0x01);: (ICW4) Le dice al PIC que estamos trabajando en arquitectura de procesador x86 (modo 8086) y establece el fin de interrupción normal 

// outb(PIC1_PORT + 1, 0xFF);: (OCW1) Como la inicialización terminó, el puerto de datos ahora escribe en el registro de máscaras (IMR). 
// Enviar 0xFF (todos unos en binario) "enmascara" o silencia todas las líneas de interrupción del PIC1 para que no molesten hasta que 
// las actives explícitamente a mano.   

void pic_enable() {
  outb(PIC1_PORT + 1, 0x00);
  outb(PIC2_PORT + 1, 0x00);
}

void pic_disable() {
  outb(PIC1_PORT + 1, 0xFF);
  outb(PIC2_PORT + 1, 0xFF);
}