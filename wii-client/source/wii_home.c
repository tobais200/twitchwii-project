/*
 * wii_home.c - datos de guardado y menu HOME al estilo de la Wii (ver wii_home.h).
 * Medidas y colores tomados de las capturas del manual de la Wii; las formas se dibujan por codigo y la fuente, el mando
 * y la mano salen de tools/gen_home_art.py. No usa archivos de Nintendo.
 */
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
#include <wiiuse/wpad.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "tv.h"
#include "wii_fx.h"
#include "wii_home.h"
#include "home_art.h"
#include "guard.h"
#include "dlog.h"
#include "wad_save.h"
#include <ogc/es.h>

void tp_service(void) __attribute__((weak));      /* solo TwitchWii: vigilante del video con capas abiertas */

#define SAVE_FILE "save.dat"
#define FX_FILE   "efectos.txt"
#define CYAN   0x34BEED      /* resaltado */
#define NAVY   0x212F64      /* texto de los botones */
#define LINE_C 0xA9A6A7      /* lineas de las barras y del recuadro */

/* ------------------------------------------------------------------ textos */
enum { S_TITLE, S_CLOSE, S_WIIMENU, S_HBC, S_RESET, S_ASK_MENU, S_ASK_HBC, S_ASK_RESET, S_YES, S_NO, S_REMOTE, S_CLOSE_REM, S_VOLUME, S_RUMBLE,
       S_ON, S_OFF, S_CONN, S_RECON, S_RECON_MSG, S_SAVING, S_SAVE_ERR, S_OK, S_BCANCEL, S_CANCELLED, S_N };
/* en, es, fr, de, it, nl, pt, ja, zh-Hans, zh-Hant, ko (orden de LANG_*); %s = nombre de la app */
static const char *const txt[S_N][LANG_COUNT] = {
    [S_TITLE] = { "HOME Menu", "Men\303\272 HOME", "Menu HOME", "HOME-Men\303\274", "Menu HOME", "HOME-menu", "Menu HOME", "HOME\343\203\234\343\202\277\343\203\263\343\203\241\343\203\213\343\203\245\343\203\274", "HOME\350\217\234\345\215\225", "HOME\351\201\270\345\226\256", "HOME \353\251\224\353\211\264" },
    [S_CLOSE] = { "Close", "Cerrar", "Fermer", "Schlie\303\237en", "Chiudi", "Sluiten", "Fechar", "\343\201\250\343\201\230\343\202\213", "\345\205\263\351\227\255", "\351\227\234\351\226\211", "\353\213\253\352\270\260" },
    [S_WIIMENU] = { "Wii Menu", "Men\303\272 de Wii", "Menu Wii", "Wii-Men\303\274", "Menu Wii", "Wii-menu", "Menu do Wii", "Wii\343\203\241\343\203\213\343\203\245\343\203\274", "Wii\350\217\234\345\215\225", "Wii\351\201\270\345\226\256", "Wii \353\251\224\353\211\264" },
    [S_HBC] = { "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel", "Homebrew Channel" },
    [S_RESET] = { "Reset", "Reiniciar", "R\303\251initialiser", "Neustart", "Riavvia", "Resetten", "Reiniciar", "\343\203\252\343\202\273\343\203\203\343\203\210", "\351\207\215\345\220\257", "\351\207\215\346\226\260\345\225\237\345\213\225", "\353\246\254\354\205\213" },
    [S_ASK_MENU] = { "Return to the Wii Menu?\n(Anything not saved will be lost.)", "\302\277Volver al Men\303\272 de Wii?\n(Se perder\303\241 todo lo que no se haya guardado.)", "Retourner au menu Wii ?\n(Ce qui n'est pas sauvegard\303\251 sera perdu.)", "Zum Wii-Men\303\274 zur\303\274ckkehren?\n(Nicht Gespeichertes geht verloren.)", "Tornare al menu Wii?\n(I dati non salvati andranno persi.)", "Terug naar het Wii-menu?\n(Wat niet is opgeslagen, gaat verloren.)", "Voltar ao Menu do Wii?\n(O que n\303\243o foi salvo ser\303\241 perdido.)", "Wii\343\203\241\343\203\213\343\203\245\343\203\274\343\201\253\343\202\202\343\201\251\343\202\212\343\201\276\343\201\231\343\201\213\357\274\237\n\357\274\210\344\277\235\345\255\230\343\201\227\343\201\246\343\201\204\343\201\252\343\201\204\343\203\207\343\203\274\343\202\277\343\201\257\345\244\261\343\202\217\343\202\214\343\201\276\343\201\231\357\274\211", "\350\246\201\350\277\224\345\233\236Wii\350\217\234\345\215\225\345\220\227\357\274\237\n\357\274\210\346\234\252\344\277\235\345\255\230\347\232\204\345\206\205\345\256\271\345\260\206\344\274\232\344\270\242\345\244\261\357\274\211", "\350\246\201\350\277\224\345\233\236Wii\351\201\270\345\226\256\345\227\216\357\274\237\n\357\274\210\346\234\252\345\204\262\345\255\230\347\232\204\345\205\247\345\256\271\345\260\207\346\234\203\351\201\272\345\244\261\357\274\211", "Wii \353\251\224\353\211\264\353\241\234 \353\217\214\354\225\204\352\260\200\354\213\234\352\262\240\354\212\265\353\213\210\352\271\214?\n(\354\240\200\354\236\245\355\225\230\354\247\200 \354\225\212\354\235\200 \353\202\264\354\232\251\354\235\200 \354\202\254\353\235\274\354\247\221\353\213\210\353\213\244.)" },
    [S_ASK_HBC] = { "Return to the Homebrew Channel?\n(Anything not saved will be lost.)", "\302\277Volver al Homebrew Channel?\n(Se perder\303\241 todo lo que no se haya guardado.)", "Retourner au Homebrew Channel ?\n(Ce qui n'est pas sauvegard\303\251 sera perdu.)", "Zum Homebrew Channel zur\303\274ckkehren?\n(Nicht Gespeichertes geht verloren.)", "Tornare al Homebrew Channel?\n(I dati non salvati andranno persi.)", "Terug naar het Homebrew Channel?\n(Wat niet is opgeslagen, gaat verloren.)", "Voltar ao Homebrew Channel?\n(O que n\303\243o foi salvo ser\303\241 perdido.)", "Homebrew Channel\343\201\253\343\202\202\343\201\251\343\202\212\343\201\276\343\201\231\343\201\213\357\274\237\n\357\274\210\344\277\235\345\255\230\343\201\227\343\201\246\343\201\204\343\201\252\343\201\204\343\203\207\343\203\274\343\202\277\343\201\257\345\244\261\343\202\217\343\202\214\343\201\276\343\201\231\357\274\211", "\350\246\201\350\277\224\345\233\236Homebrew Channel\345\220\227\357\274\237\n\357\274\210\346\234\252\344\277\235\345\255\230\347\232\204\345\206\205\345\256\271\345\260\206\344\274\232\344\270\242\345\244\261\357\274\211", "\350\246\201\350\277\224\345\233\236Homebrew Channel\345\227\216\357\274\237\n\357\274\210\346\234\252\345\204\262\345\255\230\347\232\204\345\205\247\345\256\271\345\260\207\346\234\203\351\201\272\345\244\261\357\274\211", "Homebrew Channel\353\241\234 \353\217\214\354\225\204\352\260\200\354\213\234\352\262\240\354\212\265\353\213\210\352\271\214?\n(\354\240\200\354\236\245\355\225\230\354\247\200 \354\225\212\354\235\200 \353\202\264\354\232\251\354\235\200 \354\202\254\353\235\274\354\247\221\353\213\210\353\213\244.)" },
    [S_ASK_RESET] = { "Reset the software?\n(Anything not saved will be lost.)", "\302\277Reiniciar el programa?\n(Se perder\303\241 todo lo que no se haya guardado.)", "R\303\251initialiser le logiciel ?\n(Ce qui n'est pas sauvegard\303\251 sera perdu.)", "Software neu starten?\n(Nicht Gespeichertes geht verloren.)", "Riavviare il software?\n(I dati non salvati andranno persi.)", "De software resetten?\n(Wat niet is opgeslagen, gaat verloren.)", "Reiniciar o programa?\n(O que n\303\243o foi salvo ser\303\241 perdido.)", "\343\203\252\343\202\273\343\203\203\343\203\210\343\201\227\343\201\276\343\201\231\343\201\213\357\274\237\n\357\274\210\344\277\235\345\255\230\343\201\227\343\201\246\343\201\204\343\201\252\343\201\204\343\203\207\343\203\274\343\202\277\343\201\257\345\244\261\343\202\217\343\202\214\343\201\276\343\201\231\357\274\211", "\350\246\201\351\207\215\345\220\257\350\275\257\344\273\266\345\220\227\357\274\237\n\357\274\210\346\234\252\344\277\235\345\255\230\347\232\204\345\206\205\345\256\271\345\260\206\344\274\232\344\270\242\345\244\261\357\274\211", "\350\246\201\351\207\215\346\226\260\345\225\237\345\213\225\350\273\237\351\253\224\345\227\216\357\274\237\n\357\274\210\346\234\252\345\204\262\345\255\230\347\232\204\345\205\247\345\256\271\345\260\207\346\234\203\351\201\272\345\244\261\357\274\211", "\354\206\214\355\224\204\355\212\270\354\233\250\354\226\264\353\245\274 \353\246\254\354\205\213\355\225\230\354\213\234\352\262\240\354\212\265\353\213\210\352\271\214?\n(\354\240\200\354\236\245\355\225\230\354\247\200 \354\225\212\354\235\200 \353\202\264\354\232\251\354\235\200 \354\202\254\353\235\274\354\247\221\353\213\210\353\213\244.)" },
    [S_YES] = { "Yes", "S\303\255", "Oui", "Ja", "S\303\254", "Ja", "Sim", "\343\201\257\343\201\204", "\346\230\257", "\346\230\257", "\354\230\210" },
    [S_NO] = { "No", "No", "Non", "Nein", "No", "Nee", "N\303\243o", "\343\201\204\343\201\204\343\201\210", "\345\220\246", "\345\220\246", "\354\225\204\353\213\210\354\232\224" },
    [S_REMOTE] = { "Wii Remote Settings", "Configuraci\303\263n del mando de Wii", "Param\303\250tres de la t\303\251l\303\251commande Wii", "Wii-Fernbedienung", "Impostazioni telecomando Wii", "Wii-afstandsbediening", "Configura\303\247\303\265es do Wii Remote", "Wii\343\203\252\343\203\242\343\202\263\343\203\263\350\250\255\345\256\232", "Wii\351\201\245\346\216\247\345\231\250\350\256\276\347\275\256", "Wii\351\201\231\346\216\247\345\231\250\350\250\255\345\256\232", "Wii \353\246\254\353\252\250\354\273\250 \354\204\244\354\240\225" },
    [S_CLOSE_REM] = { "Close Wii Remote Settings", "Cerrar configuraci\303\263n", "Fermer les param\303\250tres", "Einstellungen schlie\303\237en", "Chiudi impostazioni telecomando", "Instellingen sluiten", "Fechar configura\303\247\303\265es do Wii Remote", "Wii\343\203\252\343\203\242\343\202\263\343\203\263\350\250\255\345\256\232\343\202\222\343\201\250\343\201\230\343\202\213", "\345\205\263\351\227\255Wii\351\201\245\346\216\247\345\231\250\350\256\276\347\275\256", "\351\227\234\351\226\211Wii\351\201\231\346\216\247\345\231\250\350\250\255\345\256\232", "Wii \353\246\254\353\252\250\354\273\250 \354\204\244\354\240\225 \353\213\253\352\270\260" },
    [S_VOLUME] = { "Volume", "Volumen", "Volume", "Lautst\303\244rke", "Volume", "Volume", "Volume", "\351\237\263\351\207\217", "\351\237\263\351\207\217", "\351\237\263\351\207\217", "\354\235\214\353\237\211" },
    [S_RUMBLE] = { "Rumble", "Vibraci\303\263n", "Vibration", "Vibration", "Vibrazione", "Trillen", "Vibra\303\247\303\243o", "\346\214\257\345\213\225", "\346\214\257\345\212\250", "\351\234\207\345\213\225", "\354\247\204\353\217\231" },
    [S_ON] = { "On", "S\303\255", "Oui", "An", "S\303\254", "Aan", "Sim", "\343\202\252\343\203\263", "\345\274\200", "\351\226\213", "\354\274\254" },
    [S_OFF] = { "Off", "No", "Non", "Aus", "No", "Uit", "N\303\243o", "\343\202\252\343\203\225", "\345\205\263", "\351\227\234", "\353\201\224" },
    [S_CONN] = { "Connection", "Conexi\303\263n", "Connexion", "Verbindung", "Connessione", "Verbinding", "Conex\303\243o", "\346\216\245\347\266\232", "\350\277\236\346\216\245", "\351\200\243\346\216\245", "\354\227\260\352\262\260" },
    [S_RECON] = { "Reconnect", "Reconectar", "Reconnecter", "Neu verbinden", "Riconnetti", "Opnieuw verbinden", "Reconectar", "\343\201\244\343\201\252\343\201\216\343\201\252\343\201\212\343\201\231", "\351\207\215\346\226\260\350\277\236\346\216\245", "\351\207\215\346\226\260\351\200\243\346\216\245", "\353\213\244\354\213\234 \354\227\260\352\262\260" },
    [S_RECON_MSG] = { "Simultaneously press 1 and 2\non each controller in the\ndesired order.", "Puls\303\241 1 y 2 a la vez en cada\nmando, en el orden que quieras.", "Appuyez en m\303\252me temps sur 1 et 2\nsur chaque manette, dans\nl'ordre souhait\303\251.", "Dr\303\274cke 1 und 2 gleichzeitig auf\njeder Fernbedienung in der\ngew\303\274nschten Reihenfolge.", "Premi 1 e 2 insieme su ogni\ntelecomando, nell'ordine\ndesiderato.", "Druk tegelijk op 1 en 2 op elke\nafstandsbediening, in de\ngewenste volgorde.", "Pressione 1 e 2 ao mesmo tempo\nem cada controle, na ordem\ndesejada.", "\343\201\244\343\201\252\343\201\216\343\201\237\343\201\204\351\240\206\347\225\252\343\201\253\343\200\201\343\203\252\343\203\242\343\202\263\343\203\263\343\201\256\n1\343\201\2502\343\202\222\345\220\214\346\231\202\343\201\253\343\201\212\343\201\227\343\201\246\343\201\217\343\201\240\343\201\225\343\201\204\343\200\202", "\350\257\267\346\214\211\346\203\263\350\246\201\347\232\204\351\241\272\345\272\217\357\274\214\n\345\220\214\346\227\266\346\214\211\344\270\213\345\220\204\351\201\245\346\216\247\345\231\250\347\232\2041\345\222\2142\343\200\202", "\350\253\213\344\276\235\346\203\263\350\246\201\347\232\204\351\240\206\345\272\217\357\274\214\n\345\220\214\346\231\202\346\214\211\344\270\213\345\220\204\351\201\231\346\216\247\345\231\250\347\232\2041\345\222\2142\343\200\202", "\354\227\260\352\262\260\355\225\240 \354\210\234\354\204\234\353\214\200\353\241\234 \352\260\201 \353\246\254\353\252\250\354\273\250\354\235\230\n1\352\263\274 2\353\245\274 \353\217\231\354\213\234\354\227\220 \353\210\214\353\237\254 \354\243\274\354\213\255\354\213\234\354\230\244." },
    [S_SAVING] = { "Creating a save file\nfor %s...", "Creando un archivo de guardado\npara %s...", "Cr\303\251ation d'un fichier de sauvegarde\npour %s...", "Speicherdatei f\303\274r %s\nwird erstellt...", "Creazione di un file di salvataggio\nper %s...", "Opslagbestand voor %s\nwordt gemaakt...", "Criando um arquivo de salvamento\npara %s...", "%s\343\201\256\343\202\273\343\203\274\343\203\226\343\203\225\343\202\241\343\202\244\343\203\253\343\202\222\n\344\275\234\346\210\220\343\201\227\343\201\246\343\201\204\343\201\276\343\201\231...", "\346\255\243\345\234\250\344\270\272%s\n\345\210\233\345\273\272\345\255\230\346\241\243\346\226\207\344\273\266...", "\346\255\243\345\234\250\347\202\272%s\n\345\273\272\347\253\213\345\255\230\346\252\224\346\252\224\346\241\210...", "%s \354\240\200\354\236\245 \355\214\214\354\235\274\354\235\204\n\353\247\214\353\223\244\352\263\240 \354\236\210\354\212\265\353\213\210\353\213\244..." },
    [S_SAVE_ERR] = { "Save data for %s could not be created.\nYou can keep using %s, but settings won't be saved.", "No se pudieron crear los datos de guardado de %s.\nPod\303\251s seguir usando %s, pero los ajustes no se van a guardar.", "Impossible de cr\303\251er les donn\303\251es de sauvegarde de %s.\nVous pouvez utiliser %s, mais les r\303\251glages ne seront pas sauvegard\303\251s.", "Die Speicherdaten f\303\274r %s konnten nicht erstellt werden.\n%s kann genutzt werden, aber Einstellungen werden nicht gespeichert.", "Impossibile creare i dati di salvataggio di %s.\nPuoi usare %s, ma le impostazioni non verranno salvate.", "Het opslagbestand voor %s kon niet worden gemaakt.\nJe kunt %s gebruiken, maar instellingen worden niet opgeslagen.", "N\303\243o foi poss\303\255vel criar os dados salvos de %s.\nVoc\303\252 pode usar o %s, mas os ajustes n\303\243o ser\303\243o salvos.", "%s\343\201\256\343\202\273\343\203\274\343\203\226\343\203\207\343\203\274\343\202\277\343\202\222\n\344\275\234\346\210\220\343\201\247\343\201\215\343\201\276\343\201\233\343\202\223\343\201\247\343\201\227\343\201\237\343\200\202\n%s\343\201\257\344\275\277\343\201\210\343\201\276\343\201\231\343\201\214\343\200\201\n\350\250\255\345\256\232\343\201\257\344\277\235\345\255\230\343\201\225\343\202\214\343\201\276\343\201\233\343\202\223\343\200\202", "\346\227\240\346\263\225\345\210\233\345\273\272%s\347\232\204\345\255\230\346\241\243\346\225\260\346\215\256\343\200\202\n\344\273\215\345\217\257\344\275\277\347\224\250%s\357\274\214\344\275\206\350\256\276\347\275\256\344\270\215\344\274\232\344\277\235\345\255\230\343\200\202", "\347\204\241\346\263\225\345\273\272\347\253\213%s\347\232\204\345\255\230\346\252\224\350\263\207\346\226\231\343\200\202\n\344\273\215\345\217\257\344\275\277\347\224\250%s\357\274\214\344\275\206\350\250\255\345\256\232\344\270\215\346\234\203\345\204\262\345\255\230\343\200\202", "%s \354\240\200\354\236\245 \353\215\260\354\235\264\355\204\260\353\245\274 \353\247\214\353\223\244 \354\210\230 \354\227\206\354\212\265\353\213\210\353\213\244.\n%s \354\202\254\354\232\251\354\235\200 \352\260\200\353\212\245\355\225\230\354\247\200\353\247\214 \354\204\244\354\240\225\354\235\200 \354\240\200\354\236\245\353\220\230\354\247\200 \354\225\212\354\212\265\353\213\210\353\213\244." },
    [S_OK] = { "OK", "Aceptar", "OK", "OK", "OK", "OK", "OK", "OK", "\347\241\256\345\256\232", "\347\242\272\345\256\232", "\355\231\225\354\235\270" },
    [S_BCANCEL] = { "B = cancel", "B = cancelar", "B = annuler", "B = abbrechen", "B = annulla", "B = annuleren", "B = cancelar", "B = \343\202\255\343\203\243\343\203\263\343\202\273\343\203\253", "B = \345\217\226\346\266\210", "B = \345\217\226\346\266\210", "B = \354\267\250\354\206\214" },
    [S_CANCELLED] = { "Cancelled.", "Cancelado.", "Annul\303\251.", "Abgebrochen.", "Annullato.", "Geannuleerd.", "Cancelado.", "\343\202\255\343\203\243\343\203\263\343\202\273\343\203\253\343\201\227\343\201\276\343\201\227\343\201\237\343\200\202", "\345\267\262\345\217\226\346\266\210\343\200\202", "\345\267\262\345\217\226\346\266\210\343\200\202", "\354\267\250\354\206\214\353\220\230\354\227\210\354\212\265\353\213\210\353\213\244." },
};
static const char *S(int id) { int l = ui_lang >= 0 && ui_lang < LANG_COUNT ? ui_lang : LANG_EN; return txt[id][l]; }
const char *home_txt_cancel_hint(void) { return S(S_BCANCEL); }
const char *home_txt_cancelled(void) { return S(S_CANCELLED); }

/* ------------------------------------------------------------------ dibujo (todo respeta gfx_clip) */
/* rectangulo redondeado con degradado vertical y bordes suavizados; t > 0 = solo el contorno, de ese grosor */
static void rbox(int x, int y, int w, int h, int r, int t, u32 top, u32 bot, int a) {
    int cx0, cy0, cx1, cy1;
    if (w <= 0 || h <= 0 || a <= 0) return;
    if (a > 255) a = 255;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    int e = t > r ? t : r;                                /* ancho de los costados que se calculan pixel a pixel */
    for (int j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        u32 c = top == bot ? top : gfx_mix(top, bot, h > 1 ? j * 255 / (h - 1) : 0), *row = canvas + yy * SCR_W;
        float dy = j < r ? r - j - 0.5f : j >= h - r ? j - (h - r) + 0.5f : 0.f;
        int edge = dy > 0.f, mid = !t || j < t || j >= h - t;
        for (int i = 0; i < w; i++) {
            if (i == e && w > 2 * e) {                    /* tramo del medio, parejo */
                int m0 = x + e, m1 = x + w - e;
                if (mid) {
                    if (m0 < cx0) m0 = cx0;
                    if (m1 > cx1) m1 = cx1;
                    if (a == 255) for (int k = m0; k < m1; k++) row[k] = c;
                    else for (int k = m0; k < m1; k++) row[k] = gfx_mix(row[k], c, a);
                }
                i = w - e;
                if (i >= w) break;
            }
            int xx = x + i, aa = a;
            if (xx < cx0 || xx >= cx1) continue;
            float dx = i < r ? r - i - 0.5f : i >= w - r ? i - (w - r) + 0.5f : 0.f;
            if (edge && dx > 0.f) {
                float d = r - sqrtf(dx * dx + dy * dy) + 0.5f;      /* > 0 adentro */
                float k = d <= 0.f ? 0.f : d < 1.f ? d : 1.f;
                if (t && d > t) { float q = 1.f - (d - t); k = q > 0.f ? k * q : 0.f; }
                aa = (int)(a * k);
            } else if (t && !(mid || i < t || i >= w - t)) aa = 0;
            if (aa >= 255) row[xx] = c; else if (aa > 0) row[xx] = gfx_mix(row[xx], c, aa);
        }
    }
}
static void rr(int x, int y, int w, int h, int r, u32 top, u32 bot, int a) { rbox(x, y, w, h, r, 0, top, bot, a); }
static void sprite(const HomeSprite *s, int x, int y) {
    int cx0, cy0, cx1, cy1;
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    for (int j = 0; j < s->h; j++) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        for (int i = 0; i < s->w; i++) {
            int xx = x + i; u32 c = s->pal[s->idx[j * s->w + i]], a = c >> 24, *p = canvas + yy * SCR_W + xx;
            if (!a || xx < cx0 || xx >= cx1) continue;
            *p = a == 255 ? c & 0xFFFFFF : gfx_mix(*p, c & 0xFFFFFF, a);
        }
    }
}
/* texto con la fuente del menu: sz 0 = 36, 1 = 27, 2 = 20, 3 = 24 px */
static const int fpx[4] = { 36, 27, 20, 24 };
static const HomeGlyph *hglyph(int cp, int sz, const u8 **bits) {
    int l = ui_lang == LANG_ZH ? 1 : ui_lang == LANG_ZT ? 2 : ui_lang == LANG_KO ? 3 : 0;
    for (int k = l; ; k = 0) {
        const HomeFont *f = &home_font[k][sz]; int lo = 0, hi = f->n - 1;
        while (lo <= hi) {
            int m = (lo + hi) / 2;
            if (f->g[m].cp == cp) { *bits = f->bits + f->g[m].off; return &f->g[m]; }
            if (f->g[m].cp < cp) lo = m + 1; else hi = m - 1;
        }
        if (!k) return cp == '?' ? NULL : hglyph('?', sz, bits);
    }
}
static int tw(int sz, const char *s) { int w = 0, cp; const u8 *b; while ((cp = utf8_next(&s))) { const HomeGlyph *g = hglyph(cp, sz, &b); if (g) w += g->adv; } return w; }
/* cy = medio de las mayusculas; si no entra en maxw se angosta, como en el menu original. al: -1 izquierda, 0 centro, 1 derecha */
static void text(int x, int cy, const char *s, int sz, int maxw, int al, u32 c) {
    int w = tw(sz, s), base = cy + fpx[sz] * 37 / 100, cx0, cy0, cx1, cy1, cp;
    float k = maxw > 0 && w > maxw ? (float)maxw / w : 1.f, pen = al < 0 ? x : al ? x - w * k : (int)(x - w * k / 2);
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    while ((cp = utf8_next(&s))) {
        const u8 *b; const HomeGlyph *g = hglyph(cp, sz, &b);
        if (!g) continue;
#define PX(i, j) ({ int n_ = (j) * g->w + (i); (b[n_ >> 1] >> ((n_ & 1) ? 0 : 4)) & 15; })
        float gx = pen + g->xo * k; int ix = (int)floorf(gx), dw = (int)ceilf(gx + g->w * k) - ix;
        for (int j = 0; j < g->h; j++) {
            int yy = base + g->yo + j;
            if (yy < cy0 || yy >= cy1) continue;
            for (int i = 0; i < (k == 1.f ? g->w : dw); i++) {
                int xx = ix + i, a;
                if (xx < cx0 || xx >= cx1) continue;
                if (k == 1.f) a = PX(i, j) * 17;
                else {                                        /* promedio de lo que cubre este pixel */
                    float s0 = (xx - gx) / k, s1 = s0 + 1.f / k, sum = 0.f;
                    for (int q = s0 > 0.f ? (int)s0 : 0; q < g->w && q < s1; q++) {
                        float o = (q + 1 < s1 ? q + 1 : s1) - (q > s0 ? q : s0);
                        if (o > 0.f) sum += o * PX(q, j);
                    }
                    a = (int)(sum * k * 17.f);
                }
                if (a > 0) { u32 *p = canvas + yy * SCR_W + xx; *p = gfx_mix(*p, c, a > 255 ? 255 : a); }
            }
        }
#undef PX
        pen += g->adv * k;
    }
}
/* parrafo centrado en (cx, cy): corta en \n y, si hace falta, en los espacios; baja de letra si pasa de maxh */
static int wrap(const char *s, int sz, int maxw, char out[8][200]) {
    int n = 0;
    while (*s && n < 8) {
        int k = 0, last = 0; char *ln = out[n];
        while (s[k] && s[k] != '\n' && k < 198) {
            ln[k] = s[k]; k++;
            if (s[k] && s[k] != ' ' && s[k] != '\n') continue;
            ln[k] = 0;
            if (tw(sz, ln) > maxw && last) break;
            last = k;
        }
        if (!last) last = k;
        memcpy(ln, s, last); ln[last] = 0; n++;
        s += last;
        if (*s == '\n' || *s == ' ') s++;
    }
    return n;
}
static void para(int cx, int cy, const char *s, int maxw, int maxh, u32 c) {
    static char ln[8][200];
    int sz = 1, lh = 36, n = wrap(s, sz, maxw, ln);
    if (n * lh > maxh) { sz = 2; lh = 28; n = wrap(s, sz, maxw, ln); }
    for (int i = 0; i < n; i++) text(cx, cy + (2 * i - n + 1) * lh / 2, ln[i], sz, maxw, 0, c);
}
/* boton ovalado celeste ("Menu de Wii", "Reiniciar"): con el puntero encima crece y se aclara */
static void pill(int x, int y, int w, int h, int hot, int down, const char *s) {
    int g = down ? 2 : hot * 7 / 255;
    x -= g; y -= g; w += 2 * g; h += 2 * g;
    int r = h * 47 / 100;
    for (int i = 4; i >= 1; i--) rr(x + 3 - i, y + 5 - i, w + 2 * i, h + 2 * i, r + i, 0, 0, 26);
    if (hot) for (int i = 3; i >= 1; i--) rbox(x - i, y - i, w + 2 * i, h + 2 * i, r + i, i + 1, CYAN, CYAN, hot / (i + 1));
    rr(x, y, w, h, r, gfx_mix(0x7F93C8, 0x4FB6E8, hot), gfx_mix(0x7386BC, 0x2FA3DE, hot), 255);
    rr(x + 2, y + 2, w - 4, h - 4, r - 2, gfx_mix(0xCFDCF1, 0xDDF3FF, hot), gfx_mix(0xA9BBE2, 0xB4DDF6, hot), 255);
    rr(x + 4, y + 3, w - 8, h - 10, r - 4, gfx_mix(0xD9E7F7, 0xE8F7FF, hot), gfx_mix(0xD4E2F4, 0xDCF1FD, hot), 255);
    rr(x + 9, y + 5, w - 18, h * 46 / 100, r * 2 / 3, gfx_mix(0xEFF6FC, 0xFFFFFF, hot), gfx_mix(0xE1EDF8, 0xEFFAFF, hot), 255);
    text(x + w / 2, y + h / 2, s, 1, w - 40, 0, NAVY);
}
/* boton rectangular biselado de los ajustes del mando; on = elegido (celeste) */
static void slab(int x, int y, int w, int h, int on, int hot, int down, const char *s) {
    if (hot) for (int i = 3; i >= 1; i--) rbox(x - 1 - i, y - 1 - i, w + 2 + 2 * i, h + 2 + 2 * i, 6 + i, 2, CYAN, CYAN, hot * (4 - i) / 4);
    rr(x, y, w, h, 6, on ? 0x4E93AE : 0xCFCBCA, on ? 0x2D6687 : 0x827D7A, 255);
    rr(x + 1, y + 1, w - 3, h - 5, 6, on ? 0x86D2E6 : 0xFFFFFF, on ? 0x3F8FB0 : 0xB8B2AE, 255);
    if (down) rr(x + 5, y + 5, w - 10, h - 12, 5, on ? 0x57A4C0 : 0xCFCBCB, on ? 0x63AFC9 : 0xDDDADA, 255);
    else {
        rr(x + 5, y + 5, w - 11, h - 14, 5, on ? 0x66B6D0 : 0xEAE5E6, on ? 0x62B2CD : 0xE7E5E5, 255);
        rr(x + 5, y + 4, w - 11, h * 34 / 100, 5, on ? 0x7CCBE2 : 0xFFFFFF, on ? 0x6FC0DA : 0xF6F2F3, 255);
    }
    if (s) text(x + w / 2, y + h / 2 - 1, s, 1, w - 24, 0, NAVY);
}

/* ------------------------------------------------------------------ configuracion y estado */
static int exit_mode = HOME_EXIT_NONE, menu_on = 0, closed_flag = 0;

int  home_exit_mode(void) { return exit_mode; }
void home_exit_clear(void) { exit_mode = HOME_EXIT_NONE; }
int  home_take_closed(void) { int c = closed_flag; closed_flag = 0; return c; }

void home_cfg_load(void) {
    char b[64]; int v = 1, vol = -1;
    if (sh_cfg_read(FX_FILE, b, sizeof b) && sscanf(b, "vibracion=%d volumen=%d", &v, &vol) == 2) { wii_fx_set_rumble(v != 0); wii_fx_set_volume(vol); }
}
static int cfg_store(void) {
    char b[64];
    snprintf(b, sizeof b, "vibracion=%d volumen=%d", wii_fx_rumble_enabled(), wii_fx_volume());
    return sh_cfg_write(FX_FILE, b);
}
static int hit(int x, int y, int w, int h) { return in_ptr.valid && in_ptr.x >= x && in_ptr.x < x + w && in_ptr.y >= y && in_ptr.y < y + h; }
static void ease(float *t, int on) { *t += on ? 0.22f : -0.18f; if (*t > 1.f) *t = 1.f; if (*t < 0.f) *t = 0.f; }
static int keys(u32 d) { int k; while ((k = in_key()) != 0) { if (k == 13) d |= WPAD_BUTTON_A; else if (k == 27) d |= WPAD_BUTTON_B; } return d; }
static void cursor(void) { if (in_ptr.valid) sprite(&home_hand, in_ptr.x - 15, in_ptr.y - 4); }

/* ------------------------------------------------------------------ datos de guardado */
/* Como la pantalla "Creating a save file for YouTube..." del canal YouTube de la Wii: fondo y cuadro azul grisaceo oscuro,
 * borde y zocalo grises, renglones finos arriba y abajo. Medidas y colores tomados de una captura de esa pantalla. */
#define LC(v) (16 + (v) * 219 / 255)      /* la salida de video estira 16..235: asi en la tele quedan los tonos medidos */
#define LV(c) ((u32)(LC(((c) >> 16) & 255) << 16 | LC(((c) >> 8) & 255) << 8 | LC((c) & 255)))
#define EDGE LV(0x51525B)
typedef struct { short at; u32 c; } stop_t;                      /* at: milesimas del alto */
static u32 ramp(const stop_t *s, int n, int at) {
    int i = 1;
    while (i < n - 1 && s[i].at < at) i++;
    int d = s[i].at - s[i - 1].at, k = (at - s[i - 1].at) * 255 / (d ? d : 1);
    return gfx_mix(s[i - 1].c, s[i].c, k < 0 ? 0 : k > 255 ? 255 : k);
}
static void save_bg(void) {
    static const stop_t bg[] = { { 0, LV(0x14161F) }, { 570, LV(0x151720) }, { 690, LV(0x1B1D26) }, { 800, LV(0x25262F) }, { 900, LV(0x2E2F38) }, { 1000, LV(0x393B44) } };
    for (int y = 0; y < SCR_H; y++) { u32 c = ramp(bg, 6, y * 1000 / SCR_H), *p = canvas + y * SCR_W; for (int x = 0; x < SCR_W; x++) p[x] = c; }
}
static void save_box(int x, int y, int w, int h) {
    static const stop_t in[] = { { 0, LV(0x151720) }, { 90, LV(0x181922) }, { 250, LV(0x1C1E27) }, { 735, LV(0x1C1E27) }, { 820, LV(0x25262F) }, { 900, LV(0x2E2F38) }, { 1000, LV(0x3D3E47) } };
    static const u32 hi[6] = { LV(0x2D2E37), LV(0x2F303A), LV(0x30323B), LV(0x2E2F38), LV(0x25262F), LV(0x1D1F28) };    /* renglones de arriba */
    static const u8 wave[5] = { 0, 90, 255, 215, 60 };
    int bar = 19, ih = h - 4 - bar;                              /* alto de adentro, sin el borde de arriba ni el zocalo */
    rr(x - 1, y - 1, w + 2, h + 2, 15, LV(0x10111A), LV(0x20222B), 150);
    rr(x, y, w, h, 14, EDGE, EDGE, 255);
    for (int j = 0; j < ih; j++) {
        u32 c = ramp(in, 7, j * 1000 / ih);
        if (j >= 2 && j < 32) { int k = (j - 2) / 5; c = gfx_mix(gfx_mix(LV(0x11121B), c, k * 45), hi[k], wave[(j - 2) % 5]); }
        else if (j >= ih - 30) c = gfx_mix(c, wave[(j - ih + 30) % 5] > 128 ? LV(0x484952) : LV(0x2A2B34), 45);
        gfx_clip(x, y + 4 + j, w, 1);
        rr(x + 3, y + 4, w - 6, ih + 20, 11, c, c, 255);
    }
    gfx_noclip();
    gfx_rect_a(x + 3, y + 4 + ih, w - 6, 1, LV(0x686972), 255);   /* filo claro del zocalo */
}
/* renglones centrados; los cortados con \n no se vuelven a cortar: si hace falta se angostan */
static void save_text(int cx, int cy, const char *s, int maxw, int rewrap) {
    static char ln[8][200];
    int n = wrap(s, 3, rewrap ? maxw : 4000, ln);
    for (int i = 0; i < n; i++) text(cx, cy + (2 * i - n + 1) * 31 / 2, ln[i], 3, maxw, 0, LV(0xFAFAFC));
}
#define NO_NAND "sin nand"       /* marca en save.dat: la NAND fallo, no volver a mostrar la pantalla cada vez */
/* v1.8.5: solo se llega aca desde el canal WAD: banner.bin en la NAND (se ve en Gestion de datos); si la NAND falla: save.dat en SD/USB */
static int save_create(void) {
    char line[96], back[96]; int nand = nandfs_dir()[0] != 0;
    if (nand) {
        if (nandfs_banner_save(save_banner_bin, SAVE_BANNER_SIZE)) { dlog("guardado: creado %s/banner.bin", nandfs_dir()); return 1; }
        dlog("guardado: no se pudo crear banner.bin en la NAND; se prueba con " SAVE_FILE);
    }
    snprintf(line, sizeof line, "%s save 1 (v%s)%s", TV_APP_NAME, TV_VERSION, nand ? " " NO_NAND : "");
    if (sh_cfg_write(SAVE_FILE, line) == 0 && sh_cfg_read(SAVE_FILE, back, sizeof back)) { dlog("guardado: creado " SAVE_FILE); return 1; }
    dlog("guardado: no se pudo escribir (sin SD/USB o protegida); se sigue igual");
    return 0;
}
static int wad_cached = -1;   /* v1.8.5: resultado guardado de running_as_wad() (-1 = todavia no se consulto) */
/* v1.8.5: 1 solo si la app corre como su canal WAD instalado (sin stub del Homebrew Channel y Title ID propio) */
static int running_as_wad(void) {
    if (wad_cached >= 0) return wad_cached;
    const volatile u32 *stub = (const volatile u32 *)0x80001800;
    u64 tid = 0;
    s32 e;
#ifdef TV_TITLE_ID
    e = ES_GetTitleID(&tid);
    wad_cached = save_screen_for_wad(hbc_stub_words(stub[1], stub[2], stub[3]), e, tid, TV_TITLE_ID);
#else
    (void)stub; (void)tid; (void)e;
    wad_cached = 0;
#endif
    return wad_cached;
}
/* v1.8.5: el menu HOME solo existe en el canal WAD (TTVW). Desde el zip (Homebrew Channel o .dol suelto) HOME vuelve a
 * hacer lo de antes del menu HOME: se le pasa a la pantalla actual, que sale de la app (o cancela / vuelve). */
int home_menu_enabled(void) { return running_as_wad(); }
void home_first_run(void) {
    char msg[320], line[160];
    if (!running_as_wad()) {                     /* v1.8.5: desde el Homebrew Channel o un .dol suelto no hay pantalla de guardado */
        dlog("guardado: no es el canal WAD, sin pantalla de datos de guardado");
        return;
    }
    int nand = nandfs_dir()[0] != 0, old = sh_cfg_read(SAVE_FILE, line, sizeof line) != 0;
    if (nand ? nandfs_banner_ok(SAVE_BANNER_SIZE) : old) return; /* ya hay datos: directo a la app */
    if (nand && old && strstr(line, NO_NAND)) { save_create(); return; }
    guard_where("datos de guardado");
    dlog("guardado: primera vez");
    u64 t0 = gettime(), t_err = 0, t_out = 0;
    int res = 0;                                                 /* 0 sin intentar, 1 creado, -1 no se pudo */
    int dw = SCR_W * 617 / 1000, dh = 336, dx = (SCR_W - dw) / 2, dy = (SCR_H - dh) / 2;
    while (SYS_MainLoop()) {
        u64 now = gettime(); int ms = (int)ticks_to_millisecs(now - t0);
        u32 d = keys(in_poll_raw());
        if (!res && ms > 200) { res = save_create() ? 1 : -1; if (res > 0) cfg_store(); }      /* con el aviso ya a la vista */
        if (!t_out && res > 0 && ms > 2150) t_out = now;          /* unos 2 s a la vista y sigue solo */
        if (res < 0 && !t_err && ms > 1200) t_err = now;
        if (t_err && !t_out && ticks_to_millisecs(now - t_err) > 400 && (d & WPAD_BUTTON_A)) { t_out = now; wii_fx_play(WII_SFX_CLICK); wii_fx_rumble(45); }
        int out = t_out ? (int)ticks_to_millisecs(now - t_out) : 0;
        if (out >= 400) break;

        gfx_noclip();
        save_bg();
        save_box(dx, dy, dw, dh);
        snprintf(msg, sizeof msg, S(t_err ? S_SAVE_ERR : S_SAVING), TV_APP_NAME, TV_APP_NAME);
        save_text(SCR_W / 2, dy + (t_err ? 128 : 131), msg, dw - 44, t_err != 0);
        if (t_err) {                                             /* solo si fallo: boton para seguir */
            int bw = 150, bh = 44, bx = (SCR_W - bw) / 2, by = dy + dh - 82;
            rr(bx, by, bw, bh, 22, LV(0x8A8C96), LV(0x6A6C76), 255);
            rr(bx + 2, by + 2, bw - 4, bh - 4, 20, LV(0x3A3C46), LV(0x23252E), 255);
            text(SCR_W / 2, by + bh / 2, S(S_OK), 3, bw - 24, 0, LV(0xFAFAFC));
        }
        int bk = out ? out * 255 / 380 : ms < 150 ? 255 - ms * 255 / 150 : 0;      /* desde y hacia negro */
        if (bk > 0) gfx_rect_a(0, 0, SCR_W, SCR_H, 0x000000, bk > 255 ? 255 : bk);
        gfx_present();
    }
    gfx_clear(0x000000); gfx_present();
    wii_fx_rumble_stop();
    in_flush();
}

/* ------------------------------------------------------------------ menu HOME */
enum { F_CLOSE = 0, F_MENU, F_RESET, F_HBC, F_REMOTE,  F_MINUS, F_PLUS, F_ON, F_OFF, F_RECON, F_BACK,  F_YES, F_NO, F_N };
enum { M_MAIN = 0, M_SET, M_ASK, M_RECON };          /* que se esta mostrando */
#define TOP_Y 80         /* linea de arriba */
#define BOT_Y 383        /* linea de abajo */
#define REM_Y 368        /* el mando asoma desde abajo; en los ajustes sube a SET_Y */
#define SET_Y 38
typedef struct { short x, y, w, h; } box_t;
/* las medidas son las de la pantalla 4:3 de 640; en 16:9 las posiciones se estiran y los botones no */
static int X(int x) { return x * SCR_W / 640; }
static int remx(void) { return SCR_W > 700 ? 44 : 32; }
static int setx(int x) { int a = remx() + 78; return a + (x - 110) * (SCR_W - 30 - a) / 500; }     /* adentro del recuadro de ajustes */
static void layout(box_t *b) {
    b[F_CLOSE] = (box_t){ SCR_W - 16 - 188, 27, 188, 50 };
    b[F_MENU]  = (box_t){ X(175) - 139, 177, 278, 110 };
    b[F_RESET] = (box_t){ X(465) - 139, 177, 278, 110 };
    /* v1.8.5: "Homebrew Channel" debajo de los dos botones, centrado entre ellos y la barra de abajo (383).
     * "Homebrew Channel" mide 253 px con la letra de 27 px; con 340 de ancho no se angosta. */
    b[F_HBC]   = (box_t){ SCR_W / 2 - 170, 303, 340, 66 };
    b[F_REMOTE] = b[F_BACK] = (box_t){ 0, BOT_Y + 1, SCR_W, SCR_H - BOT_Y - 1 };
    int l = setx(248), r = setx(597), sw = (r - l) * 43 / 100;
    b[F_MINUS] = (box_t){ l, 58, setx(332) - l, 64 };  b[F_PLUS] = (box_t){ setx(513), 58, r - setx(513), 64 };
    b[F_ON]    = (box_t){ l, 162, sw, 64 };            b[F_OFF]  = (box_t){ r - sw, 162, sw, 64 };
    b[F_RECON] = (box_t){ l, 263, r - l, 64 };
    b[F_YES] = (box_t){ SCR_W / 2 - 142 - 128, 307, 256, 66 };
    b[F_NO]  = (box_t){ SCR_W / 2 + 142 - 128, 307, 256, 66 };
}
/* bat: -1 desconectado, 0..4 barras */
static void battery(int x, int y, int bat) {
    u32 c = bat < 0 ? 0x4C4A4B : bat <= 1 ? 0xF05A4A : 0xFFFFFF;
    rbox(x, y - 8, 31, 16, 2, 2, c, c, 255); rr(x + 31, y - 4, 4, 8, 1, c, c, 255);
    for (int i = 0; i < bat && i < 4; i++) rr(x + 5 + i * 6, y - 4, 4, 8, 0, c, c, 255);
}
static void read_bats(int *b) {
    for (int i = 0; i < 4; i++) {
        u32 type; b[i] = -1;
        if (WPAD_Probe(i, &type) != WPAD_ERR_NONE) continue;
        int l = WPAD_BatteryLevel(i);
        b[i] = l > 75 ? 4 : l > 50 ? 3 : l > 25 ? 2 : 1;
    }
}
typedef struct { const u32 *src; float t, st, lift; int mode, ask, down; const float *hot; const int *bats; } view_t;
#define HB(f) ((int)(v->hot[f] * 255))
static void draw_settings(const view_t *v, const box_t *b) {
    int x0 = remx() + 60, x1 = setx(610), lx = (remx() + 78 + b[F_MINUS].x) / 2, lw = b[F_MINUS].x - remx() - 78 - 12;
    rbox(x0, 37, x1 - x0, 314, 10, 2, LINE_C, LINE_C, 255);
    if (v->mode == M_RECON) { para((remx() + 78 + x1) / 2, 194, S(S_RECON_MSG), x1 - remx() - 78 - 30, 270, 0xFFFFFF); return; }
    gfx_rect(x0, 141, x1 - x0, 2, LINE_C); gfx_rect(x0, 247, x1 - x0, 2, LINE_C);
    text(lx, 90, S(S_VOLUME), 1, lw, 0, 0xFFFFFF);
    text(lx, 194, S(S_RUMBLE), 1, lw, 0, 0xFFFFFF);
    text(lx, 295, S(S_CONN), 1, lw, 0, 0xFFFFFF);
    slab(b[F_MINUS].x, 58, b[F_MINUS].w, 64, 0, HB(F_MINUS), v->down == F_MINUS, NULL);
    slab(b[F_PLUS].x, 58, b[F_PLUS].w, 64, 0, HB(F_PLUS), v->down == F_PLUS, NULL);
    int mx = b[F_MINUS].x + b[F_MINUS].w / 2, px = b[F_PLUS].x + b[F_PLUS].w / 2;
    gfx_rect(mx - 13, 87, 26, 4, NAVY); gfx_rect(px - 13, 87, 26, 4, NAVY); gfx_rect(px - 2, 76, 4, 26, NAVY);
    int v0 = b[F_MINUS].x + b[F_MINUS].w + 14, vw = b[F_PLUS].x - 14 - v0;
    for (int i = 0; i < 10; i++) {
        int bh = 11 + i * 4, on = i < wii_fx_volume();
        gfx_rect(v0 + i * vw / 10 + 2, 117 - bh, vw / 10 - 6, bh, on ? 0x34BEED : 0x5C5A5B);
    }
    int r = wii_fx_rumble_enabled();
    slab(b[F_ON].x, b[F_ON].y, b[F_ON].w, b[F_ON].h, r, HB(F_ON), v->down == F_ON, S(S_ON));
    slab(b[F_OFF].x, b[F_OFF].y, b[F_OFF].w, b[F_OFF].h, !r, HB(F_OFF), v->down == F_OFF, S(S_OFF));
    slab(b[F_RECON].x, b[F_RECON].y, b[F_RECON].w, b[F_RECON].h, 0, HB(F_RECON), v->down == F_RECON, S(S_RECON));
}
static void draw_menu(const view_t *v) {
    box_t b[F_N]; layout(b);
    int n = SCR_W * SCR_H, off = (int)((1.f - v->t) * 110), set = v->st > 0.f;
    int top = -off, bot = off, sy = BOT_Y - (int)(v->st * BOT_Y);      /* los ajustes tapan de abajo hacia arriba */
    gfx_noclip();
    if (v->st < 1.f) {
        /* la pantalla de la app, oscurecida; las franjas de arriba y abajo casi negras */
        unsigned kc = 256 - (int)(v->t * 128);
        if (v->src) for (int i = 0; i < n; i++) { u32 p = v->src[i]; canvas[i] = ((((p & 0xFF00FF) * kc) >> 8) & 0xFF00FF) | ((((p & 0xFF00) * kc) >> 8) & 0xFF00); }
        else gfx_clear(0x101010);
        if (TOP_Y + top > 0) { gfx_rect_a(0, 0, SCR_W, TOP_Y + top, 0x000000, 232); rr(0, top, SCR_W, TOP_Y / 2, 0, 0x2A2A2C, 0x000000, 150); }
        gfx_rect(0, TOP_Y + top, SCR_W, 2, LINE_C);
        text(X(32) > 40 ? 40 : 32, 53 + top, S(S_TITLE), 0, b[F_CLOSE].x - 60, -1, 0xFFFFFF);
        const box_t *c = &b[F_CLOSE]; int h = HB(F_CLOSE), g = v->down == F_CLOSE ? 0 : h * 3 / 255, cy = c->y + top;
        if (h) for (int i = 3; i >= 1; i--) rbox(c->x - g - i, cy - g - i, c->w + 2 * g + 2 * i, c->h + 2 * g + 2 * i, 28 + i, 2, CYAN, CYAN, h * (4 - i) / 5);
        rr(c->x - g, cy - g, c->w + 2 * g, c->h + 2 * g, 28, 0xD9D9E4, 0x9FA3B8, 255);
        rr(c->x + 1 - g, cy + 1 - g, c->w - 2 + 2 * g, c->h - 4 + 2 * g, 26, 0xFFFFFF, gfx_mix(0xCDD6EA, 0xE2F4FE, h), 255);
        rr(c->x + 24, cy + 3 - g, c->w - 34, 20, 10, 0xFFFFFF, 0xFAFBFE, 255);
        sprite(&home_house, c->x + 2, cy + 2);
        text(c->x + 50 + (c->w - 62) / 2, cy + c->h / 2, S(S_CLOSE), 1, c->w - 68, 0, 0x55525A);
        /* los dos botones entran desde los costados */
        int sl = (int)((1.f - v->t) * SCR_W / 2);
        pill(b[F_MENU].x - sl, b[F_MENU].y, b[F_MENU].w, b[F_MENU].h, HB(F_MENU), v->down == F_MENU, S(S_WIIMENU));
        pill(b[F_RESET].x + sl, b[F_RESET].y, b[F_RESET].w, b[F_RESET].h, HB(F_RESET), v->down == F_RESET, S(S_RESET));
        pill(b[F_HBC].x, b[F_HBC].y + bot, b[F_HBC].w, b[F_HBC].h, HB(F_HBC), v->down == F_HBC, S(S_HBC));   /* v1.8.5: entra desde abajo */
        gfx_rect_a(0, BOT_Y + bot, SCR_W, SCR_H, 0x000000, 232);
    } else gfx_clear(0x000000);
    if (set && v->st < 1.f) gfx_rect(0, sy, SCR_W, BOT_Y - sy, 0x000000);
    /* franja de abajo: mando, baterias de los cuatro mandos y el texto */
    int cx = X(144), cw = X(586) - cx, y = BOT_Y + bot, rx = remx();
    gfx_rect(0, y, cx, 2, LINE_C); gfx_rect(cx + cw, y, SCR_W - cx - cw, 2, LINE_C);
    rr(cx, y - 14, cw, 30, 14, 0x000000, 0x000000, 255);
    rbox(cx, y - 14, cw, 30, 14, 2, LINE_C, LINE_C, 255);
    for (int i = 0; i < 4; i++) {
        int px = cx + i * cw / 4, bt = v->bats[i], m = px + cw / 8; char p[3] = { 'P', (char)('1' + i), 0 };
        if (i) gfx_rect(px, y - 13, 2, 28, LINE_C);
        text(m - 40, y + 1, p, 2, 0, -1, bt < 0 ? 0x4C4A4B : 0xFFFFFF);
        battery(m + 1, y + 1, bt);
    }
    int hb = HB(F_REMOTE) > HB(F_BACK) ? HB(F_REMOTE) : HB(F_BACK);
    text(X(341), 425 + bot, S(v->st > 0.5f ? S_CLOSE_REM : S_REMOTE), 1, SCR_W - 2 * (rx + 90) + 40, 0, v->mode == M_RECON ? 0x6A6A6A : gfx_mix(0xE8E8E8, 0x7FE0FF, hb));
    if (set) {
        gfx_clip(0, sy, SCR_W, SCR_H - sy);
        draw_settings(v, b);
        gfx_noclip();
    }
    sprite(&home_remote, rx, REM_Y + bot - (int)(v->lift * 12 * (1.f - v->st)) - (int)(v->st * (REM_Y - SET_Y)));
    if (v->mode == M_ASK) {
        int px = SCR_W > 700 ? 64 : 24, pw = SCR_W - 2 * px;
        gfx_rect_a(0, 0, SCR_W, SCR_H, 0x000000, 170);
        gfx_rect(px, 64, pw, 341, 0xC0DFED);
        for (int j = 78; j < 391; j++) { static const u32 st[9] = { 0xE3EFF4, 0xECF2F5, 0xEDF3F5, 0xEDF3F5, 0xEDF3F5, 0xECF2F5, 0xE5EFF4, 0xDDEEF4, 0xDEEEF4 }; gfx_rect(px, j, pw, 1, st[(j - 78) % 9]); }
        para(SCR_W / 2, 190, S(v->ask == F_MENU ? S_ASK_MENU : v->ask == F_HBC ? S_ASK_HBC : S_ASK_RESET), pw - 40, 200, 0x3A3A3E);
        for (int k = F_YES; k <= F_NO; k++) {
            int h = HB(k), g = v->down == k ? 0 : h * 5 / 255, x = b[k].x - g, yy = b[k].y - g, w = b[k].w + 2 * g, hh = b[k].h + 2 * g;
            rr(x, yy, w, hh, hh / 2, 0x8E8736, 0x6F6A2A, 255);
            rr(x + 2, yy + 2, w - 4, hh - 4, hh / 2 - 2, gfx_mix(0xE7DE20, 0xF6F060, h), gfx_mix(0xC4B821, 0xDCD23C, h), 255);
            rr(x + 5, yy + 3, w - 10, hh - 11, hh / 2 - 5, gfx_mix(0xE7DE20, 0xF8F26A, h), gfx_mix(0xDDD320, 0xEFE64A, h), 255);
            rr(x + 10, yy + 5, w - 20, hh * 40 / 100, hh / 4, gfx_mix(0xEEE640, 0xFFFA9A, h), gfx_mix(0xE8DF24, 0xF8F26A, h), 255);
            text(b[k].x + b[k].w / 2, b[k].y + b[k].h / 2, S(k == F_YES ? S_YES : S_NO), 1, w - 40, 0, 0x45442A);
        }
    }
}
#undef HB
static int nav(int f, u32 d) {
    static const signed char to[F_N][4] = {      /* arriba, abajo, izquierda, derecha */
        [F_CLOSE] = { F_CLOSE, F_RESET, F_CLOSE, F_CLOSE }, [F_MENU] = { F_CLOSE, F_HBC, F_MENU, F_RESET },
        [F_RESET] = { F_CLOSE, F_HBC, F_MENU, F_RESET },    [F_HBC] = { F_MENU, F_REMOTE, F_HBC, F_HBC },
        [F_REMOTE] = { F_HBC, F_REMOTE, F_REMOTE, F_REMOTE },
        [F_MINUS] = { F_MINUS, F_ON, F_MINUS, F_PLUS },     [F_PLUS] = { F_PLUS, F_OFF, F_MINUS, F_PLUS },
        [F_ON] = { F_MINUS, F_RECON, F_ON, F_OFF },         [F_OFF] = { F_PLUS, F_RECON, F_ON, F_OFF },
        [F_RECON] = { F_ON, F_BACK, F_RECON, F_RECON },     [F_BACK] = { F_RECON, F_BACK, F_BACK, F_BACK },
        [F_YES] = { F_YES, F_YES, F_YES, F_NO },            [F_NO] = { F_NO, F_NO, F_YES, F_NO } };
    if (f < 0 || f >= F_N) return F_MENU;   /* sin boton con el foco (p. ej. -1): se arranca desde "Menu de Wii" */
    return to[f][d & WPAD_BUTTON_UP ? 0 : d & WPAD_BUTTON_DOWN ? 1 : d & WPAD_BUTTON_LEFT ? 2 : 3];
}
/* v1.8.5: Arriba desde "Homebrew Channel" vuelve al boton de arriba que tenia el foco antes ("Menu de Wii" o "Reiniciar").
 * top = el ultimo de esos dos que tuvo el foco; al abrir el menu, o al subir desde la barra de abajo, es "Menu de Wii". */
static int nav_top(int f, u32 d, int top) {
    if (f < 0 || f >= F_N) return F_MENU;
    if (f == F_HBC && (d & WPAD_BUTTON_UP) && (top == F_MENU || top == F_RESET)) return top;
    return nav(f, d);
}
static int remember_top(int top, int prev, int now) {
    if (now == F_MENU || now == F_RESET) return now;          /* cruceta izquierda/derecha o puntero sobre uno de los dos */
    if (now == F_HBC && prev == F_REMOTE) return F_MENU;      /* se subio desde la barra de abajo */
    if (now < 0 || now >= F_N) return top == F_RESET ? F_RESET : F_MENU;   /* ningun boton con el foco: se conserva */
    return top == F_RESET ? F_RESET : F_MENU;
}
#define ANIM_MS 230
#define RECON_MAX_MS 30000
u32 home_menu_open(void) {
    if (menu_on || exit_mode) return exit_mode ? WPAD_BUTTON_HOME : 0;
    const char *where = guard_get_where();
    menu_on = 1;
    guard_where("menu HOME");
    /* el menu se dibuja en su propio lienzo: el de la pantalla de abajo queda intacto */
    u32 *own = canvas, *mine = memalign(32, SCR_W * SCR_H * 4), *src = mine ? memalign(32, SCR_W * SCR_H * 4) : NULL;
    if (src && !gfx_grab_screen(src)) { free(src); src = NULL; }
    if (src && in_ptr.valid) ui_cursor_erase(src);
    if (mine) canvas = mine;
    else dlog("menu HOME: sin memoria para el lienzo propio; se redibuja la pantalla al cerrar");
    dlog("menu HOME: abierto (desde '%s', video %d%s)", where, tp_state(), tp_paused() ? ", ya en pausa" : "");
    int we_paused = 0, watch = wii_fx_set_menu(1), mode = M_MAIN, ask = 0, focus = F_MENU, last = -2, closing = 0, dirty = 1, down = -1, ret = 0, bats[4], top_back = F_MENU;
    int px = -1, py = -1, pv = -1, pick = HOME_EXIT_NONE, unsaved = 0, nconn = 0;
    float hot[F_N] = { 0 }, st = 0.f, lift = 0.f;
    u64 t0 = gettime(), tc = 0, tb = 0, tdown = 0, trec = 0, tconn = 0;
    box_t b[F_N]; layout(b);
    read_bats(bats);
    intro_music_pause(1);
    if (tp_state() == TP_PLAYING && !tp_paused()) { tp_pause(1); we_paused = 1; }
    wii_fx_play(WII_SFX_OPEN);
    while (SYS_MainLoop()) {
        u64 now = gettime();
        u32 d = keys(in_poll_raw());
        /* si el video estaba cargando y arranca con el menu abierto, tambien queda en pausa */
        if (!we_paused && tp_state() == TP_PLAYING && !tp_paused()) { tp_pause(1); we_paused = 1; }
        if (tp_service) tp_service();
        dlog_flush(0);
        if (!tb || ticks_to_millisecs(now - tb) >= (mode == M_RECON ? 200 : 1000)) { int nb[4]; tb = now; read_bats(nb); if (memcmp(nb, bats, sizeof nb)) { memcpy(bats, nb, sizeof nb); dirty = 1; } }
        int act = -1;
        if (mode == M_RECON) {
            /* los mandos se desconectaron: se espera a que vuelvan. Termina 3 s despues del ultimo, con A o B, o a los 30 s */
            int c = 0;
            for (int i = 0; i < 4; i++) c += bats[i] >= 0;
            if (c != nconn) { nconn = c; tconn = now; if (c) { WPAD_SetDataFormat(WPAD_CHAN_ALL, WPAD_FMT_BTNS_ACC_IR); WPAD_SetVRes(WPAD_CHAN_ALL, 640, 480); wii_fx_play(WII_SFX_CLICK); } }
            int since = (int)ticks_to_millisecs(now - trec);
            if ((nconn && ticks_to_millisecs(now - tconn) > 3000) || (since > 1000 && (d & (WPAD_BUTTON_A | WPAD_BUTTON_B | WPAD_BUTTON_HOME))) || since > RECON_MAX_MS) {
                dlog("menu HOME: reconexion: %d mando(s) a los %d ms", nconn, since);
                mode = M_SET; focus = F_RECON; last = -2; dirty = 1;
                in_flush();
            }
        } else if (!closing && !tdown) {
            static const signed char lo[3] = { F_CLOSE, F_MINUS, F_YES }, hi[3] = { F_REMOTE, F_BACK, F_NO };
            int cur;
            int prev = focus;
            if ((d & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) && (focus < 0 || focus >= F_N)) focus = F_MENU;   /* al pulsar la cruceta sin boton con el foco: se arranca desde "Menu de Wii" */
            if (d & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT)) focus = nav_top(focus, d, top_back);
            cur = focus;
            if (in_ptr.valid) { cur = -1; for (int k = lo[mode]; k <= hi[mode]; k++) if (hit(b[k].x, b[k].y, b[k].w, b[k].h)) cur = focus = k; }
            if (mode == M_MAIN) top_back = remember_top(top_back, prev, focus);
            if (cur != last) { if (cur >= 0 && last != -2) { wii_fx_play(WII_SFX_HOVER); if (in_ptr.valid) wii_fx_rumble(25); } last = cur; dirty = 1; }
            if (d & WPAD_BUTTON_HOME) act = F_CLOSE;
            else if (d & WPAD_BUTTON_B) act = mode == M_ASK ? F_NO : mode == M_SET ? F_BACK : F_CLOSE;
            else if (mode == M_SET && (d & WPAD_BUTTON_PLUS)) act = F_PLUS;
            else if (mode == M_SET && (d & WPAD_BUTTON_MINUS)) act = F_MINUS;
            else if ((d & WPAD_BUTTON_A) && cur >= 0) act = cur;
        }
        if (act >= 0) {
            dirty = 1; down = act; tdown = now;
            if (act == F_MINUS || act == F_PLUS) { wii_fx_set_volume(wii_fx_volume() + (act == F_PLUS ? 1 : -1)); unsaved = 1; }
            if (act == F_ON || act == F_OFF) { wii_fx_set_rumble(act == F_ON); unsaved = 1; }
            wii_fx_play(act == F_CLOSE ? WII_SFX_CLOSE : act == F_NO || act == F_BACK ? WII_SFX_BACK : WII_SFX_CLICK);
            wii_fx_rumble(act == F_ON ? 80 : 45);
            if (act == F_CLOSE) { closing = 1; tc = now; if (mode == M_ASK) mode = M_MAIN; }
            else if (act == F_REMOTE) { mode = M_SET; focus = F_MINUS; last = -2; tdown = 0; down = -1; }
            else if (act == F_BACK) { mode = M_MAIN; focus = F_REMOTE; last = -2; tdown = 0; down = -1; }
        }
        if (tdown && !closing && ticks_to_millisecs(now - tdown) > 130) {   /* el boton se ve apretado un instante y despues actua */
            tdown = 0; dirty = 1;
            if (down == F_MENU || down == F_RESET || down == F_HBC) { ask = down; mode = M_ASK; focus = F_NO; last = -2; memset(hot, 0, sizeof hot); }
            else if (down == F_NO) { focus = ask; mode = M_MAIN; last = -2; memset(hot, 0, sizeof hot); }
            else if (down == F_YES) { pick = ask == F_MENU ? HOME_EXIT_MENU : ask == F_HBC ? HOME_EXIT_HBC : HOME_EXIT_RESET; closing = 1; tc = now; }
            else if (down == F_RECON) {
                mode = M_RECON; nconn = 0; memset(hot, 0, sizeof hot);
                wii_fx_rumble_stop();
                for (int i = 0; i < 4; i++) if (bats[i] >= 0) WPAD_Disconnect(i);
                for (int i = 0; i < 4; i++) bats[i] = -1;
                trec = tb = gettime();
                dlog("menu HOME: reconectar los mandos");
            }
            down = -1;
        }
        int ms = (int)ticks_to_millisecs(now - (closing ? tc : t0));
        float t = ms >= ANIM_MS ? 1.f : (float)ms / ANIM_MS;
        if (ms < ANIM_MS + 60) dirty = 1;
        if (!closing || pick) {                                             /* los ajustes suben o bajan */
            float o = st; st += mode == M_SET || mode == M_RECON ? 0.09f : -0.09f; st = st > 1.f ? 1.f : st < 0.f ? 0.f : st;
            if (st != o) dirty = 1;
        }
        { float o = lift; ease(&lift, last == F_REMOTE && !closing); if (o != lift) dirty = 1; }
        for (int k = 0; k < F_N; k++) { float o = hot[k]; ease(&hot[k], k == last && !closing); if (o != hot[k]) dirty = 1; }
        if (in_ptr.valid != pv || (in_ptr.valid && (in_ptr.x != px || in_ptr.y != py))) { pv = in_ptr.valid; px = in_ptr.x; py = in_ptr.y; dirty = 1; }
        if (closing && ms >= ANIM_MS + (pick ? 60 : 0)) break;
        if (!dirty) { VIDEO_WaitVSync(); continue; }
        dirty = 0;
        t = 1.f - (1.f - t) * (1.f - t);
        view_t v = { .src = src, .t = closing && !pick ? 1.f - t : closing ? 1.f : t, .st = st * st * (3.f - 2.f * st), .lift = lift, .mode = mode, .ask = ask, .down = down, .hot = hot, .bats = bats };
        if (closing && !pick) v.st *= 1.f - t;
        draw_menu(&v);
        if (mode != M_RECON) cursor();
        if (pick) gfx_rect_a(0, 0, SCR_W, SCR_H, 0x000000, (int)(t * 255));   /* salir / reiniciar: fundido a negro */
        gfx_present();
    }
    wii_fx_rumble_stop();
    if (unsaved) { int e = cfg_store(); dlog("menu HOME: vibracion %d volumen %d%s", wii_fx_rumble_enabled(), wii_fx_volume(), e ? " (no se pudo guardar)" : ""); }
    if (pick) {
        exit_mode = pick; ui_quit = 1; ret = WPAD_BUTTON_HOME;
        dlog("menu HOME: %s", pick == HOME_EXIT_MENU ? "volver al menu de la Wii" : pick == HOME_EXIT_HBC ? "volver al Homebrew Channel" : "reiniciar");
    } else {
        /* mirando un video se deja el ultimo cuadro (el reproductor compone el siguiente); si no, la pantalla tal cual estaba */
        if (mine && watch && src) memcpy(mine, src, SCR_W * SCR_H * 4);
        else canvas = own;
        gfx_present();
        intro_music_pause(0);
        if (we_paused) tp_pause(0);
        dlog("menu HOME: cerrado a los %u ms", (unsigned)ticks_to_millisecs(gettime() - t0));
    }
    canvas = own;
    free(src); free(mine);
    gfx_noclip();
    gfx_ui_cache_invalidate();
    wii_fx_set_menu(0);
    closed_flag = 1; menu_on = 0;
    in_flush();
    guard_where(where);
    return ret;
}
