/*
 * hwcompat.h - Wii / vWii (modo Wii de la Wii U) / Wii mini: deteccion y ajustes por consola.
 */
#ifndef HWCOMPAT_H
#define HWCOMPAT_H
#include <gccore.h>

enum { HW_WII = 0, HW_VWII = 1, HW_MINI = 2 };

void hw_init(void);              /* llamar despues de VIDEO_Init (detecta, y en vWii prepara el mando de la Wii U) */
int  hw_console(void);           /* HW_WII / HW_VWII / HW_MINI */
const char *hw_console_name(void);
int  hw_ahbprot(void);           /* 1 si la app corre con AHBPROT (meta.xml <ahb_access/>) */
void hw_set_wide(int wide);      /* vWii: salida de video de la Wii U en 16:9 (si no, la Wii U la muestra 4:3) */
void hw_shutdown(void);          /* deja los registros de video de la Wii U como estaban (antes de salir) */
void hw_drc_scan(void);          /* Wii U GamePad (solo en un inyectado de Wii VC con libwiidrc) */
u32  hw_drc_btn(int held);       /* botones del GamePad en bits WPAD_BUTTON_* */
void hw_drc_stick(int *sx, int *sy); /* stick izquierdo del GamePad como el del mando GC (si se mueve) */
int  hw_drc_active(void);
void hw_log_info(void (*logf)(const char *fmt, ...));
#endif
