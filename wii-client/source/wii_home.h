/*
 * wii_home.h - pantallas de sistema al estilo de la Wii (v1.8.3), iguales en KickWii y TwitchWii:
 *   - "datos de guardado": solo en el canal WAD (v1.8.5), la primera vez que se abre crea los datos de guardado (banner.bin en la NAND;
 *     save.dat en SD/USB si la NAND falla) y lo avisa. Desde el Homebrew Channel o un .dol suelto no se muestra;
 *   - menu HOME: se abre con el boton HOME en cualquier pantalla (tambien mirando un directo, un VOD o un clip).
 *
 * El menu corre dentro de in_poll(), que es por donde pasan los botones de TODAS las pantallas: al cerrarse, la
 * pantalla de abajo sigue como estaba. Si se elige "Menu de Wii" o "Reiniciar", in_poll() devuelve HOME de ahi en mas
 * y ui_quit queda en 1: cada capa se cierra por su camino de siempre y main() hace la salida ordenada o el reinicio.
 * v1.8.5: tambien "Homebrew Channel" (HOME_EXIT_HBC), con la misma salida ordenada que "Menu de Wii".
 */
#ifndef WII_HOME_H
#define WII_HOME_H

#include <gctypes.h>

enum { HOME_EXIT_NONE = 0, HOME_EXIT_MENU, HOME_EXIT_RESET, HOME_EXIT_HBC };

void home_cfg_load(void);        /* vibracion / sonido guardados (efectos.txt) */
void home_first_run(void);       /* canal WAD: datos de guardado (banner.bin en la NAND o save.dat en SD/USB), solo si todavia no existen */
u32  home_menu_open(void);       /* la llama in_poll(): 0 = se cerro y se sigue; WPAD_BUTTON_HOME = salir / reiniciar */
int  home_exit_mode(void);       /* HOME_EXIT_* elegido en el menu */
void home_exit_clear(void);      /* el reinicio ya empezo: HOME vuelve a abrir el menu */
int  home_take_closed(void);
int  home_menu_enabled(void);     /* v1.8.5: 1 solo en el canal WAD (TTVW); 0 desde el zip (HBC / .dol): HOME como antes del menu HOME */     /* 1 una sola vez despues de cerrar el menu: main redibuja todo */
const char *home_txt_cancel_hint(void);   /* "B = cancelar" (cartel de espera) */
const char *home_txt_cancelled(void);     /* "Cancelado." */

u32  in_poll_raw(void);          /* input.c: in_poll() sin el menu HOME */
void intro_music_pause(int on);  /* intro.c */
int  gfx_grab_screen(u32 *dst);  /* gfx.c: lo que se ve en la tele ahora -> lienzo (SCR_W x SCR_H) */

/* save_banner.c (tools/gen_save_banner.py): el banner.bin que muestra Gestion de datos */
#define SAVE_BANNER_SIZE 0x72A0
extern const unsigned char save_banner_bin[SAVE_BANNER_SIZE];
#endif
