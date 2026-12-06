/*
 * hwcompat.c - Wii / vWii / Wii mini.
 *
 * - vWii: el registro LT_CHIPREVID (0x0d8005a0) tiene 0xCAFE en los 16 bits altos (solo se lee con AHBPROT;
 *   sin AHBPROT se usa la revision de IOS58: 6432 = vWii). En la Wii U la salida en 16:9 de una app de Wii
 *   necesita escribir 0x0d8006a0 / 0x0d8006a8 (como USB Loader GX, WiiFlow, Nintendont, libgui); si no, la
 *   Wii U muestra la imagen anamorfica con barras 4:3. Se restauran los valores al salir.
 * - Wii U GamePad: libwiidrc (FIX94, MIT) solo funciona en un inyectado de Wii VC con fw.img parcheado;
 *   en vWii normal (Homebrew Channel) el GamePad no entrega botones. WiiDRC_Init falla solo si no esta.
 * - Wii mini: IOS58 v32032/v32033 (las de la Wii son <= 6432). Sin SD ni Wi-Fi ni puertos GC: el
 *   almacenamiento cae a usb:/ (fsguard/dlog/http ya lo hacen) y la red solo existe con un adaptador LAN USB
 *   (RVL-015 / AX88772) despues de correr "Ethernet Enabler" una vez.
 * Pruebas en Dolphin: -DHW_FORCE_VWII / -DHW_FORCE_MINI fuerzan la deteccion (solo builds de prueba).
 */
#include <gccore.h>
#include <ogc/machine/processor.h>
#include <wiiuse/wpad.h>
#include <string.h>
#include "hwcompat.h"
#include "wiidrc/wiidrc.h"

static int hw_kind = HW_WII, hw_ahb = 0, hw_drc = 0, hw_wide_set = 0, hw_det_reg = 0;
static u32 hw_v6a0 = 0, hw_v6a8 = 0, hw_chiprev = 0;

int hw_ahbprot(void) { return hw_ahb; }
int hw_console(void) { return hw_kind; }
const char *hw_console_name(void) { return hw_kind == HW_VWII ? "vWii (Wii U)" : hw_kind == HW_MINI ? "Wii mini" : "Wii"; }
int hw_drc_active(void) { return hw_drc; }

void hw_init(void) {
    static int done = 0;
    if (done) return;
    done = 1;
    hw_ahb = read32(0x0d800064) == 0xFFFFFFFF;
    int ios = IOS_GetVersion(), rev = IOS_GetRevision();
    if (hw_ahb) {
        hw_chiprev = read32(0x0d8005a0);
        if ((hw_chiprev >> 16) == 0xCAFE) { hw_kind = HW_VWII; hw_det_reg = 1; }
    }
    /* (IOS58 v6432 no alcanza: tambien viene en Wii RVL-101 nuevas; sin AHBPROT queda como Wii) */
    if (hw_kind == HW_WII && ios == 58 && rev >= 32000) hw_kind = HW_MINI;
#if defined(HW_FORCE_VWII)
    hw_kind = HW_VWII;
#elif defined(HW_FORCE_MINI)
    hw_kind = HW_MINI;
#endif
    if (hw_kind == HW_VWII && hw_ahb) {
        hw_v6a0 = read32(0x0d8006a0); hw_v6a8 = read32(0x0d8006a8);
        hw_drc = WiiDRC_Init() && WiiDRC_Inited();
    }
}

void hw_set_wide(int wide) {
    if (hw_kind != HW_VWII || !hw_ahb) return;
    if (wide) { write32(0x0d8006a0, 0x30000004); mask32(0x0d8006a8, 0, 2); hw_wide_set = 1; }
    else if (hw_wide_set) { write32(0x0d8006a0, hw_v6a0); write32(0x0d8006a8, hw_v6a8); hw_wide_set = 0; }
}

void hw_shutdown(void) { hw_set_wide(0); }

static u32 drc_held = 0, drc_down = 0;
void hw_drc_scan(void) {
    if (!hw_drc || !WiiDRC_ScanPads() || !WiiDRC_Connected()) { drc_held = drc_down = 0; return; }
    static const u32 map[][2] = {
        { WIIDRC_BUTTON_A, WPAD_BUTTON_A }, { WIIDRC_BUTTON_B, WPAD_BUTTON_B },
        { WIIDRC_BUTTON_X, WPAD_BUTTON_1 }, { WIIDRC_BUTTON_Y, WPAD_BUTTON_2 },
        { WIIDRC_BUTTON_UP, WPAD_BUTTON_UP }, { WIIDRC_BUTTON_DOWN, WPAD_BUTTON_DOWN },
        { WIIDRC_BUTTON_LEFT, WPAD_BUTTON_LEFT }, { WIIDRC_BUTTON_RIGHT, WPAD_BUTTON_RIGHT },
        { WIIDRC_BUTTON_PLUS, WPAD_BUTTON_PLUS }, { WIIDRC_BUTTON_MINUS, WPAD_BUTTON_MINUS },
        { WIIDRC_BUTTON_HOME, WPAD_BUTTON_HOME },
    };
    u32 h = WiiDRC_ButtonsHeld(), d = WiiDRC_ButtonsDown(), i;
    drc_held = drc_down = 0;
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (h & map[i][0]) drc_held |= map[i][1];
        if (d & map[i][0]) drc_down |= map[i][1];
    }
}
u32 hw_drc_btn(int held) { return held ? drc_held : drc_down; }
void hw_drc_stick(int *sx, int *sy) {
    if (!hw_drc) return;
    int x = WiiDRC_lStickX() * 128 / 75, y = WiiDRC_lStickY() * 128 / 75;
    if (x * x + y * y > (*sx) * (*sx) + (*sy) * (*sy)) { *sx = x; *sy = y; }
}

void hw_log_info(void (*logf)(const char *fmt, ...)) {
    logf("consola: %s (IOS %d v%d, AHBPROT %s, chiprev %08lx%s%s)", hw_console_name(), IOS_GetVersion(), IOS_GetRevision(),
         hw_ahb ? "si" : "no", (unsigned long)hw_chiprev, hw_det_reg ? ", por registro" : "",
         hw_kind == HW_VWII ? (hw_drc ? ", GamePad: libwiidrc" : ", GamePad: no disponible (solo inyectado VC)") : "");
}
