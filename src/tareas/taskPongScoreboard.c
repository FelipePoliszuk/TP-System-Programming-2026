#include "task_lib.h"

#define WIDTH TASK_VIEWPORT_WIDTH
#define HEIGHT TASK_VIEWPORT_HEIGHT

#define SHARED_SCORE_BASE_VADDR (PAGE_ON_DEMAND_BASE_VADDR + 0xF00)
#define CANT_PONGS 3


void task(void) {
	screen pantalla;
	while (true)
	{
		// Limpiamos la pantalla
		task_draw_box(pantalla, 0, 0, WIDTH, HEIGHT, ' ', C_BG_BLACK);
		task_print(pantalla, "PONG SCOREBOARD", 11, 1, C_FG_WHITE);

		// Cada Pong guarda 2 uint32_t (P1, P2) en
		// SHARED_SCORE_BASE_VADDR + task_id * 8. Los Pong son las tareas 1, 2 y 3.
		for (uint32_t i = 1; i <= CANT_PONGS; i++) {
			uint32_t* record = (uint32_t*) (SHARED_SCORE_BASE_VADDR + i * sizeof(uint32_t) * 2);
			uint32_t y = 3 + i * 3;

			task_print(pantalla, "Pong", 4, y, C_FG_LIGHT_GREY);
			task_print_dec(pantalla, i, 1, 9, y, C_FG_LIGHT_GREY);
			task_print_dec(pantalla, record[0], 2, 16, y, C_FG_CYAN);
			task_print(pantalla, "-", 19, y, C_FG_WHITE);
			task_print_dec(pantalla, record[1], 2, 21, y, C_FG_MAGENTA);
		}

		syscall_draw(pantalla);
	}
}
