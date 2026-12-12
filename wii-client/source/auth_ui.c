#define WII_TWITCH_AUTH
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gccore.h>
#include <wiiuse/wpad.h>
#include "tv.h"
#include "mem2.h"
#include "emote_text.h"
#include "auth.h"
#include "qrcodegen.h"
#define OX ((SCR_W-640)/2)
static void wrap(int x,int y,const char*s,int w,u32 color){char**lines;int n=ui_wrap(&font_body,s,w,&lines);for(int i=0;i<n;i++){gfx_text(&font_body,x,y+i*20,lines[i],color);free(lines[i]);}free(lines);}
void qr_draw(const char*url){uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(20)],tmp[sizeof(qr)];if(!url[0]||!qrcodegen_encodeText(url,tmp,qr,qrcodegen_Ecc_LOW,1,20,qrcodegen_Mask_AUTO,true))return;int n=qrcodegen_getSize(qr),scale=220/(n+8),x=42+OX+(220-(n+8)*scale)/2,y=100;gfx_rect(x,y,(n+8)*scale,(n+8)*scale,0xffffff);for(int j=0;j<n;j++)for(int i=0;i<n;i++)if(qrcodegen_getModule(qr,i,j))gfx_rect(x+(i+4)*scale,y+(j+4)*scale,scale,scale,0);}
/* v1.7: foco con la cruceta (izq/arriba = anterior, der/abajo = siguiente, A = pulsar) ademas del puntero IR.
 * El foco solo cuenta si se uso la cruceta o si no hay puntero; mover el puntero lo apaga. */
typedef struct{int foc,dp,px,py;}nav_t;
static int nav_step(nav_t*n,u32 d,const int*ids,int cnt){
 if(n->px==-9999){n->px=in_ptr.x;n->py=in_ptr.y;}
 else if(abs(in_ptr.x-n->px)>16||abs(in_ptr.y-n->py)>16){n->dp=0;n->px=in_ptr.x;n->py=in_ptr.y;}
 d&=~in_dir_repeat();   /* la cruceta mantenida no se repite: cada pulsacion mueve el foco una sola vez */
 if(n->foc>=cnt){n->foc=cnt-1;}
 if(n->foc<0){n->foc=0;}
 if(d&(WPAD_BUTTON_LEFT|WPAD_BUTTON_UP)){n->foc=(n->foc+cnt-1)%cnt;n->dp=1;}
 if(d&(WPAD_BUTTON_RIGHT|WPAD_BUTTON_DOWN)){n->foc=(n->foc+1)%cnt;n->dp=1;}
 return(n->dp||!in_ptr.valid)?ids[n->foc]:-1;
}
/* v1.7: dos metodos. QR de TV (cliente de Twitch para TV): chat, Seguidos y video con los beneficios de la cuenta.
 * Login de la app (app TwitchWii de desarrollador, la de v1.6): chat y Seguidos; el video sigue anonimo.
 * Los dos se autorizan en twitch.tv/activate desde cualquier navegador. */
void auth_screen(void){int out=0;nav_t nv={0,0,-9999,0};   /* tras Cerrar sesion se muestra el estado, no el aviso de red */
 thumbs_pause(1);ui_set_backdrop(NULL);ui_overlay_enter();
 if(auth_due())auth_ensure();
 if(auth_configured()&&!auth_ready()&&!auth_has_session()&&!auth_url()[0])auth_begin_bg(auth_flow_app());   /* en segundo plano: la pantalla se dibuja y responde mientras tanto */
 while(SYS_MainLoop()&&!ui_quit){u32 d=in_poll();ui_begin(d);if(d&(WPAD_BUTTON_B|WPAD_BUTTON_HOME))break;auth_tick();
 int app=auth_flow_app();
 enum{NB_NEW,NB_OUT,NB_ALT,NB_REN,NB_BACK,NB_N};int ids[NB_N],nid=0,hit[NB_N]={0},any=0;
 if(auth_configured()){ids[nid++]=NB_NEW;ids[nid++]=NB_OUT;ids[nid++]=NB_ALT;}
 if(auth_has_session())ids[nid++]=NB_REN;
 ids[nid++]=NB_BACK;
 int fc=nav_step(&nv,d,ids,nid);
#ifdef AUTH_PUBLIC_MOCK
 auth_test_stage=auth_ready()?15:14;
#endif
 gfx_clear(C_BG);ui_panel(20+OX,20,600,440,T("Iniciar sesión - escaneá y autorizá"));
#ifdef AUTH_MOCK
 gfx_text_c(&font_bold,SCR_W/2,72,T("SIMULACIÓN LOCAL - CUENTA Y SERVIDORES FALSOS"),C_WARN);
#else
 gfx_text_c(&font_small,SCR_W/2,72,T("No se piden Client IDs ni contraseñas de cuenta en la Wii."),C_DIM);
#endif
 if(!auth_configured()){
  gfx_icon(IC_USER,150+OX,180,64,C_ACCENT);gfx_text_fit(&font_title,270+OX,105,T("Sin configurar"),C_WARN,326);
  wrap(270+OX,150,T("Versión sin configurar por el desarrollador. El desarrollador debe completar la configuración de login y recompilar. No tenes que crear una app ni ingresar IDs."),315,C_TEXT);
  wrap(44+OX,290,T("Este paquete de prueba tiene las constantes de publicación vacías. No se puede inventar un QR de autorización válido."),550,C_DIM);
 }else if(auth_url()[0]){
  qr_draw(auth_url());gfx_text_fit(&font_title,282+OX,104,auth_code(),C_ACCENT,310);
  if(app){
   wrap(282+OX,150,T("Login de la app TwitchWii: escaneá el QR o abrí twitch.tv/activate en cualquier navegador y escribí este código."),300,C_TEXT);
   wrap(282+OX,236,T("Sirve para chat y Seguidos. Para que el video use los beneficios de tu cuenta, usá QR de TV."),300,C_DIM);
  }else{
   wrap(282+OX,150,T("Escaneá el QR, iniciá sesión en Twitch y autorizá. También podés abrir twitch.tv/activate y escribir este código."),300,C_TEXT);
   wrap(282+OX,226,T("Una sola sesión para chat, Seguidos y video, con los beneficios de tu cuenta (Turbo, suscripciones)."),300,C_DIM);
  }
  gfx_text_fit(&font_small,42+OX,310,auth_url(),C_DIM,556);   /* v1.7: un QR nuevo se ve aunque ya haya una sesion (sigue activa hasta autorizar) */
 }else if(auth_busy()){ui_spinner(SCR_W/2,180,24);gfx_text_c(&font_bold,SCR_W/2,240,T("Preparando QR de autorización..."),C_TEXT);
 }else if(auth_verifying()){ui_spinner(SCR_W/2,180,24);gfx_text_c(&font_bold,SCR_W/2,240,T("Token recibido; verificando cuenta..."),C_TEXT);
 }else if(auth_ready()){
  gfx_icon(IC_USER,150+OX,180,64,C_ACCENT);gfx_text_c(&font_small,150+OX,240,T("Cuenta conectada"),C_DIM);gfx_text_fit(&font_title,282+OX,104,auth_login(),C_ACCENT,310);
  wrap(282+OX,150,T("Listo. Volvé al directo y pulsá Escribir. Corazón y Suscribirse abren la web oficial del canal en el teléfono."),300,C_TEXT);
  if(auth_session_legacy())wrap(282+OX,240,T("Login de la app TwitchWii: chat y Seguidos. Para que el video use los beneficios de tu cuenta, pulsá QR de TV."),300,C_WARN);
  else wrap(282+OX,240,T("Los videos se piden con tu cuenta: la app usa los beneficios de tu cuenta, como Turbo, suscripciones y VODs para suscriptores."),300,C_DIM);
 }else if(out){gfx_icon(IC_USER,150+OX,180,64,C_ACCENT);wrap(282+OX,145,T("Sesión cerrada. Pulsá Nuevo QR para volver a iniciar sesión."),300,C_TEXT);
 }else{gfx_icon(IC_USER,150+OX,180,64,C_ACCENT);wrap(282+OX,145,T("No se obtuvo un QR. Revisá Internet y pulsá Nuevo QR. Si sigue fallando, contactá al desarrollador."),300,C_TEXT);}
 gfx_rrect(34+OX,332,572,30,8,C_PANEL2,255);gfx_text_fit(&font_small,44+OX,340,auth_status(),C_TEXT,552);
 if(auth_configured()){
  hit[NB_NEW]=ui_button(42+OX,382,168,32,T("Nuevo QR"),IC_NEXT,BS_ACCENT,fc==NB_NEW);
  hit[NB_OUT]=ui_button(220+OX,382,190,32,T("Cerrar sesión"),IC_STOP,BS_NORMAL,fc==NB_OUT);
  hit[NB_ALT]=ui_button(420+OX,382,178,32,app?T("QR de TV"):T("Login de la app"),IC_USER,BS_NORMAL,fc==NB_ALT);
 }
 if(auth_has_session())hit[NB_REN]=ui_button(42+OX,420,270,30,T("Renovar sesión"),IC_NEXT,BS_NORMAL,fc==NB_REN);
 hit[NB_BACK]=ui_button(436+OX,416,162,30,T("Volver"),IC_BACK,BS_NORMAL,fc==NB_BACK);
 for(int i=0;i<NB_N;i++)any|=hit[i];
 if(!any&&(d&WPAD_BUTTON_A)&&fc>=0)hit[fc]=1;   /* A sobre el boton con foco (cruceta) */
 ui_present();
 if(hit[NB_NEW]){out=0;auth_begin_bg(app);}
 if(hit[NB_OUT]){auth_logout();out=1;}
 if(hit[NB_ALT]){out=0;auth_begin_bg(!app);}
 if(hit[NB_REN])auth_refresh_now();
 if(hit[NB_BACK])break;
 }
 auth_cancel();   /* al salir se corta el pedido en curso (el codigo ya pedido sigue valiendo hasta que venza) */
ui_overlay_leave();}
/* ---- selector de emotes del teclado del chat ----
 * Con sesion: Helix chat/emotes/global + chat/emotes?broadcaster_id (sin permisos nuevos;
 * los T("solo suscriptores") del canal se marcan con candado porque sin user:read:emotes no se
 * sabe si estas suscrito). Sin Helix: GQL publico de la web. Mas los vistos en el chat.
 * Se inserta el nombre como texto, separado por espacios. */
#define TW_NEM 400
static const char *kb_chan_tw="";
static emo_item_t tw_em[TW_NEM] TW_MEM2_BSS("kb_emotes");   /* ~46 KB: en MEM2 */static int tw_n;static char tw_chan[64];
static int tw_has(const char*id){for(int i=0;i<tw_n;i++)if(!strcmp(tw_em[i].id,id))return 1;return 0;}
static void tw_add(const char*id,const char*name,int group,int locked,const char*note){
 if(tw_n>=TW_NEM||!id[0]||!name[0]||strlen(name)>=sizeof(tw_em[0].name)||strlen(id)>=sizeof(tw_em[0].id)||tw_has(id))return;
 for(const char*p=name;*p;p++)if((unsigned char)*p<33)return;
 emo_item_t*e=&tw_em[tw_n++];memset(e,0,sizeof(*e));snprintf(e->id,sizeof(e->id),"%s",id);snprintf(e->name,sizeof(e->name),"%s",name);e->group=group;e->locked=locked;snprintf(e->note,sizeof(e->note),"%s",note?note:"");}
static void tw_seen_cb(const char *id,const char *name){tw_add(id,name,2,0,T("visto en el chat"));}
/* v1.9: recorre el anillo del chat bajo su candado, sin copiar los 24 mensajes (cada uno pesa ~2,3 KB desde que caben 64 emotes) */
static void tw_seen(void){chat_each_emote(tw_seen_cb);}
static int tw_helix_list(const char*json,int group,int chan){int n=0;const char*arr=json?jget(json,"data"):NULL;
 for(const char*e=arr?jarr_first(arr):NULL;e;e=jarr_next(e)){char id[48]="",nm[40]="",ty[24]="";const char*v;
  if((v=jget(e,"id")))jstr(v,id,sizeof(id));if((v=jget(e,"name")))jstr(v,nm,sizeof(nm));if((v=jget(e,"emote_type"))&&!jis_null(v))jstr(v,ty,sizeof(ty));
  int sub=chan&&!strcmp(ty,"subscriptions");tw_add(id,nm,group,sub,chan&&!strcmp(ty,"follower")?"seguidores":chan&&!strcmp(ty,"bitstier")?"bits":"");n++;}
 return n;}
static void tw_load(const char*channel){
 tw_n=0;snprintf(tw_chan,sizeof(tw_chan),"%s",channel?channel:"");
 sui_busy(T("Emotes"),T("Cargando emotes del canal..."));
 sh_resp_t r;char q[200];int got=0;
 snprintf(q,sizeof(q),"users?login=%s",tw_chan);
 if(auth_helix_get(q,&r)==200&&r.data){char bid[32]="";const char*a=jget(r.data,"data"),*u=a?jarr_first(a):NULL,*v=u?jget(u,"id"):NULL;if(v)jstr(v,bid,sizeof(bid));sh_resp_free(&r);
  if(bid[0]){snprintf(q,sizeof(q),"chat/emotes?broadcaster_id=%s",bid);if(auth_helix_get(q,&r)==200)got+=tw_helix_list(r.data,0,1);sh_resp_free(&r);}
  if(auth_helix_get("chat/emotes/global",&r)==200)got+=tw_helix_list(r.data,1,0);sh_resp_free(&r);
 }else sh_resp_free(&r);
 if(!got){   /* sin sesion valida para Helix: API publica de la web */
  char body[400],h0[80];snprintf(body,sizeof(body),"{\"query\":\"{emoteSet(id:\\\"0\\\"){emotes{id token}} user(login:\\\"%s\\\"){subscriptionProducts{emotes{id token}}}}\"}",tw_chan);
  snprintf(h0,sizeof(h0),"Client-Id: kimne78kx3ncx6brgo4mv6wki5h1ko");const char*h[]={h0,"Content-Type: application/json",NULL};
  sh_request("POST","https://gql.twitch.tv/gql",h,body,NULL,&r);
  if(sh_ok(&r)&&r.data){const char*p=jpath(r.data,"data.user.subscriptionProducts");
   for(const char*sp=p?jarr_first(p):NULL;sp;sp=jarr_next(sp)){const char*ea=jget(sp,"emotes");for(const char*e=ea?jarr_first(ea):NULL;e;e=jarr_next(e)){char id[48]="",nm[40]="";const char*v;if((v=jget(e,"id")))jstr(v,id,sizeof(id));if((v=jget(e,"token")))jstr(v,nm,sizeof(nm));tw_add(id,nm,0,1,"");}}
   p=jpath(r.data,"data.emoteSet.emotes");
   for(const char*e=p?jarr_first(p):NULL;e;e=jarr_next(e)){char id[48]="",nm[40]="";const char*v;if((v=jget(e,"id")))jstr(v,id,sizeof(id));if((v=jget(e,"token")))jstr(v,nm,sizeof(nm));tw_add(id,nm,1,0,"");}}
  sh_resp_free(&r);
 }
 sui_busy_end();
}
static int kb_emote(char*out,int cap){
 thumbs_emote_burst(1);   /* v1.6: abre ya las conexiones de descarga mientras baja el catalogo de emotes */
 if(!tw_n||strcmp(tw_chan,kb_chan_tw))tw_load(kb_chan_tw);
 tw_seen();
 if(!tw_n){thumbs_emote_burst(0);sui_message(T("Emotes"),T("No se pudieron cargar emotes y todavía no apareció ninguno en el chat."));return 0;}
 /* bloqueados al final de su grupo */
 static emo_item_t sorted[TW_NEM] TW_MEM2_BSS("kb_sorted");int n=0;for(int pass=0;pass<2;pass++)for(int i=0;i<tw_n;i++)if(tw_em[i].locked==pass)sorted[n++]=tw_em[i];
 const char*const groups[3]={T("Canal"),T("Globales"),T("Vistos")};static int sel=0;char title[96];snprintf(title,sizeof(title),T("Emotes - #%s"),tw_chan);
 int k=emote_grid(title,sorted,n,groups,3,&sel);thumbs_emote_burst(0);if(k<0)return 0;
 snprintf(out,cap,"%s",sorted[k].name);
 return 1;}
#ifdef HOME_DEMO
extern int demo_emote_auto;
int demo_emote_grid(const char *chan){char out[64];kb_chan_tw=chan;demo_emote_auto=1;return kb_emote(out,sizeof out);}   /* solo pruebas: abre el selector de emotes */
#endif
/* busca una palabra entre los emotes conocidos (canal, globales, vistos en el chat) */
static const char *tw_find(const char*w,int n,void*ctx){(void)ctx;for(int k=0;k<tw_n;k++)if(tw_em[k].name[0]==w[0]&&(int)strlen(tw_em[k].name)==n&&!strncmp(tw_em[k].name,w,n))return tw_em[k].id;return NULL;}
/* vista previa: las palabras que son emotes conocidos se dibujan como imagen (v1.9: todo el campo, hasta CHAT_EMO_MAX emotes;
 * los que no entren se ven con su nombre, nunca con un codigo) */
static int kb_preview(const char*buf,int x,int y,int w){
 static tchat_t m TW_MEM2_BSS("kb_prev");emote_preview_fill(&m,buf,tw_find,NULL);
 if(!m.ne)return -1;
 return emote_preview_draw(&m,x,y,w);}
/* arma el tag "emotes" (indices en caracteres, como IRC) para el propio mensaje,
 * buscando cada palabra en los emotes conocidos (canal, globales, vistos en el chat). Solo es para el eco local: lo que se
 * manda a Twitch es el texto con los nombres. */
int kb_emote_tag(const char *text, char *tag, int cap){
 tw_seen();
 return emote_tag_build(text,tag,cap,tw_find,NULL);}
#ifdef AUTOTEST_OWNEMOTE
/* el mismo camino que un envio real (tag calculado + eco local), sin mandar nada a Twitch */
void auth_test_own_echo(const char*channel,const char*text){
 static char etag[2048] TW_MEM2_BSS("kb_etag1");kb_chan_tw=channel;if(!tw_n||strcmp(tw_chan,kb_chan_tw))tw_load(kb_chan_tw);
 int ne=kb_emote_tag(text,etag,sizeof(etag));
 chat_local_echo("rc10_antes",text);            /* como quedaba antes: sin tag -> solo texto */
 chat_local_echo_e("rc11_ahora",text,etag);     /* ahora: con los rangos de los emotes */
 FILE*f=fopen("sd:/twitchwii-test/autotest.log","a");if(f){fprintf(f,"OWNEMOTE: %d emotes conocidos, texto='%s' tag='%s' (%d)\n",tw_n,text,etag,ne);fclose(f);}
}
#endif
#ifdef AUTOTEST_KBEMO
/* v1.9 (prueba en Dolphin, sin cuenta): campo del teclado con 30 emotes ya insertados (los mismos que insertaria el selector), vista
 * previa con imagenes, y al aceptar el eco local con el tag. Escribe en sd:/twitchwii-test/kbemo.log el texto que SALDRIA a Twitch. */
void auth_test_kbd(const char *channel){
 static const char *nm[]={"Kappa","LUL","PogChamp","Kreygasm","4Head","BibleThump","SwiftRage","DansGame","FailFish","ResidentSleeper","TriHard","SeemsGood"};
 static const char *id[]={"25","425618","305954156","41","354","86","34","33","360","245","120232","64138"};
 tw_n=0;snprintf(tw_chan,sizeof(tw_chan),"%s",channel);kb_chan_tw=channel;
 for(int i=0;i<12;i++)tw_add(id[i],nm[i],1,0,"");
 char text[351]="mira ";int len=5,n=0;
 for(int i=0;i<200;i++){if(!emote_kb_insert(text,350,&len,nm[(i*5)%12]))break;n++;}
 sui_kb_preview=kb_preview;
 int ok=sui_text_input_ex("Escribir en el chat","prueba v1.9: emotes en el campo",text,350,"Enviar","");
 sui_kb_preview=NULL;
 static char etag[2048] TW_MEM2_BSS("kb_etag2");size_t L=strlen(text);while(L&&text[L-1]==' ')text[--L]=0;
 int ne=kb_emote_tag(text,etag,sizeof(etag));
 FILE*f=fopen("sd:/twitchwii-test/kbemo.log","a");if(f){fprintf(f,"insertados=%d ok=%d bytes=%d emotes_en_tag=%d valido=%d\nWIRE: PRIVMSG #%s :%s\nTAG(solo eco local): %s\n",n,ok,(int)L,ne,auth_message_valid(text),channel,text,etag);fclose(f);}
 if(ok)chat_local_echo_e("Yo (prueba)",text,etag);
}
#endif
void auth_compose(const char *channel,unsigned long broadcaster){
 if(!auth_ready()){ui_toast(T("Primero iniciá sesión en Ajustes"));return;}
 ui_overlay_enter();
 char text[351]="",hint[192];snprintf(hint,sizeof(hint),T("Cuenta: %s / #%s. Enviar publica el mensaje. Máx. 350 bytes."),auth_login(),channel);
#ifdef AUTH_MOCK
 auth_test_stage=4;
#endif
 kb_chan_tw=channel?channel:"";sui_kb_emote_hook=kb_emote;sui_kb_preview=kb_preview;
 int ok=sui_text_input_ex(T("Escribir en el chat"),hint,text,350,T("Enviar"),T("Escrib\xc3\xad tu mensaje"));
 sui_kb_emote_hook=NULL;sui_kb_preview=NULL;
#ifdef AUTH_MOCK
 auth_test_stage=5;
#endif
 if(!ok){ui_overlay_leave();return;}{size_t n=strlen(text);while(n&&text[n-1]==' ')text[--n]=0;}   /* sin el espacio final del selector */
 if(!auth_message_valid(text)){ui_toast(T("Mensaje vacío, muy largo o con caracteres de control. No enviado."));ui_overlay_leave();return;}
#ifdef WII_TWITCH_AUTH
 static char etag[2048] TW_MEM2_BSS("kb_etag3");if(!tw_n||strcmp(tw_chan,kb_chan_tw))tw_load(kb_chan_tw);kb_emote_tag(text,etag,sizeof(etag));
 if(!auth_chat_irc()){   /* v1.7: sesion sin chat:edit -> GraphQL */
  if(auth_gql_chat_send(kb_chan_tw,text)){chat_local_echo_e(auth_login(),text,etag);ui_toast(T("Twitch acepto el mensaje"));}else ui_toast(auth_status());
 }else if(!chat_send_text_e(text,etag))ui_toast(T("No enviado: chat conectando, ocupado o límite de frecuencia."));else ui_toast(T("En cola IRC. Un aviso del servidor puede rechazarlo."));
#else
 if(auth_kick_send(broadcaster,text)){chat_local_echo(auth_login(),text);ui_toast(T("Twitch acepto el mensaje"));}else ui_toast(auth_status());
#endif
 memset(text,0,sizeof(text));
 ui_overlay_leave();
}
