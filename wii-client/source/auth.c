#define WII_TWITCH_AUTH
/* Public QR login: Twitch Public Device Grant / publisher Kick OAuth relay.
 * No Wii client secret or manual PKCE callback. Private tokens live on SD.
 * AUTH_MOCK is compile-only; never an INI-configurable HTTP endpoint. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <curl/curl.h>
#include <mbedtls/sha256.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>
#ifdef AUTH_HOST_TEST
#include <pthread.h>
#include "auth_test_shim.h"
#else
#include <ogc/lwp.h>
#include "tv.h"
#include "guard.h"
#endif
#include "auth.h"
#include "oauth_config.h"
#ifndef AUTH_HOST_TEST
#include <ogc/lwp_watchdog.h>
#endif
#ifdef WII_TWITCH_AUTH
#define SITE "Twitch"
#define SCOPES "user:read:chat user:write:chat chat:read chat:edit user:read:follows user_read user_subscriptions"
/* v1.7: second method, the TwitchWii developer app (public client, the one v1.6 used): chat and Seguidos only */
#define APP_SCOPES "user:read:chat user:write:chat chat:read chat:edit user:read:follows"
#define TOKEN_URL "https://id.twitch.tv/oauth2/token"
#define USER_URL "https://api.twitch.tv/helix/users"
#else
#define SITE "Kick"
#define SCOPES "chat:write user:read"
#define TOKEN_URL "https://id.kick.com/oauth/token"
#define USER_URL "https://api.kick.com/public/v1/users"
#endif
#ifdef AUTH_MOCK
#undef TOKEN_URL
#undef USER_URL
#define TOKEN_URL "http://127.0.0.1:8989/token"
#define USER_URL "http://127.0.0.1:8989/users"
#endif
#define TOKEN_MAX 2048
static int follow_scope,chat_scope,no_expiry,want_app,flow_app,verify_pending;static char flow_cid[129];static char user_id[32],chan_cache[64],chan_id[32];
static char cid[129],relay[384],token[TOKEN_MAX],refresh[TOKEN_MAX],name[64];
static char info[192]="Sin sesión",link[2048],ucode[80],device[512];
static time_t expires,checked,pending_until,next_poll,retry_after,last_send;static int storage_failed;static int ready,interval=5;
#ifdef AUTH_MOCK
int auth_test_stage;
#endif
/* Local flow age uses monotonic ticks, never RTC while this process runs. */
static uint64_t flow_started_ms, poll_at_ms;
static unsigned flow_lifetime;
static int flow_active;
static uint64_t flow_millis(void) {
#ifdef AUTH_HOST_TEST
    extern uint64_t auth_test_millis(void);
    return auth_test_millis();
#else
    return ticks_to_millisecs(gettime());
#endif
}
static void flow_arm(unsigned life){flow_started_ms=flow_millis();flow_lifetime=life;flow_active=1;}
static int flow_expired(void){uint64_t now=flow_millis();return flow_active&&now>=flow_started_ms&&now-flow_started_ms>=(uint64_t)flow_lifetime*1000;}
static void field(const char *json,const char *key,char *out,int sz){const char *p=json?jget(json,key):NULL;out[0]=0;if(p&&!jis_null(p))jstr(p,out,sz);}
static long numeric_field(const char*json,const char*key){const char*p=jget(json,key);if(!p)return 0;p=jws(p);if(*p!='"')return (long)jnum(p);char b[32],*end;field(json,key,b,sizeof(b));errno=0;long v=strtol(b,&end,10);return errno||end==b||*end?0:v;}
static int safe_value(const char *s,size_t max){size_t n=strlen(s);if(!n||n>=max)return 0;for(size_t i=0;i<n;i++)if((unsigned char)s[i]<33||(unsigned char)s[i]>126)return 0;return 1;}
static int identifier(const char*s){size_t n=strlen(s);if(n<4||n>128||strstr(s,"TODO")||strstr(s,"PLACEHOLDER"))return 0;for(size_t i=0;i<n;i++)if(!isalnum((unsigned char)s[i])&&s[i]!='-'&&s[i]!='_')return 0;return 1;}
/* la sesion se guarda en el dispositivo montado (SD primero, si no USB).
 * Antes era siempre sd:/: sin SD (solo USB) el guardado fallaba y la cuenta
 * quedaba solo en RAM, asi que al salir y volver a entrar se perdia. */
#ifdef AUTH_HOST_TEST
static int cfg_dirs(char d[3][96],int create){(void)create;snprintf(d[0],96,"%s",TV_CFG_DIR);mkdir(TV_CFG_DIR,0777);return 1;}
#else
static int cfg_dirs(char d[3][96],int create){return fs_cfg_dirs(TV_APP_NAME,d,create);}
#endif
static int atom(const char *fn,const void *bytes,size_t n){
 char d[3][96];if(cfg_dirs(d,1)<1)return 0;
 char path[192],tmp[256],bak[256];snprintf(path,sizeof(path),"%s%s",d[0],fn);snprintf(tmp,sizeof(tmp),"%s.tmp",path);snprintf(bak,sizeof(bak),"%s.bak",path);
 FILE*f=fopen(tmp,"wb");if(!f)return 0;int ok=fwrite(bytes,1,n,f)==n;ok=fflush(f)==0&&ok;ok=fclose(f)==0&&ok;if(!ok){remove(tmp);return 0;}
 remove(bak);int had=rename(path,bak)==0;if(rename(tmp,path)){if(had)rename(bak,path);remove(tmp);return 0;}remove(bak);return 1;
}
static int readfile(const char *fn,char *buf,int cap){char d[3][96];int nd=cfg_dirs(d,0);for(int i=0;i<nd;i++)for(int b=0;b<2;b++){char path[256];snprintf(path,sizeof(path),"%s%s%s",d[i],fn,b?".bak":"");FILE*f=fopen(path,"rb");if(!f)continue;size_t n=fread(buf,1,cap-1,f);int extra=fgetc(f);fclose(f);buf[n]=0;if(extra==EOF&&n)return (int)n;}buf[0]=0;return 0;}
static void erasefile(const char*fn){char d[3][96];int nd=cfg_dirs(d,0);const char *suffix[]={"",".bak",".tmp"};for(int i=0;i<nd;i++)for(int k=0;k<3;k++){char p[256];snprintf(p,sizeof(p),"%s%s%s",d[i],fn,suffix[k]);remove(p);}}
static char saved_login[64];
static int relay_ok(const char*s){
 if(!s||strlen(s)<9||strlen(s)>350||strstr(s,"TODO")||strstr(s,"PLACEHOLDER")||strpbrk(s,"?#@ \r\n\t"))return 0;
#ifdef AUTH_MOCK
 if(!strcmp(s,"http://127.0.0.1:8789"))return 1;
#endif
 return !strncmp(s,"https://",8)&&s[8]&&strchr(s+8,'.')!=NULL;
}
#ifdef WII_TWITCH_AUTH
/* client id del QR de TV (el de publicacion); no toca la sesion activa */
static void default_cid(char*out,size_t n){
 out[0]=0;if(identifier(DEFAULT_TWITCH_CLIENT_ID))snprintf(out,n,"%s",DEFAULT_TWITCH_CLIENT_ID);
#if defined(AUTH_MOCK)&&!defined(AUTH_MOCK_REAL_CID)   /* los tests de host usan el id real */
 snprintf(out,n,"personal-fixture-app");
#endif
}
#endif
static void config(void){
 cid[0]=relay[0]=0;
#ifdef WII_TWITCH_AUTH
 default_cid(cid,sizeof(cid));
#else
 if(identifier(OAUTH_KICK_CLIENT_ID))snprintf(cid,sizeof(cid),"%s",OAUTH_KICK_CLIENT_ID);
 if(relay_ok(DEFAULT_KICK_RELAY_URL))snprintf(relay,sizeof(relay),"%s",DEFAULT_KICK_RELAY_URL);
#ifdef AUTH_MOCK
 snprintf(relay,sizeof(relay),"http://127.0.0.1:8789");snprintf(cid,sizeof(cid),"personal-fixture-app");
#endif
#endif
 size_t n=strlen(relay);while(n&&relay[n-1]=='/')relay[--n]=0;
}
int auth_configured(void){
#ifdef WII_TWITCH_AUTH
 return cid[0]!=0;
#else
 return relay[0]!=0&&cid[0]!=0;
#endif
}
const char *auth_client_id(void){return cid;}
static const char*kick_endpoint(const char*part){static char out[448];snprintf(out,sizeof(out),"%s/%s",relay,part);return out;}
#ifdef SEND_DRYRUN
int auth_ready(void){return 1;}   /* sin cuenta real; nada se envia */
#else
int auth_ready(void){return ready;}
#endif
const char *auth_access_token(void){return ready&&token[0]?token:"";}
int auth_has_session(void){return token[0]!=0;}
const char *auth_login(void){return name;}
const char *auth_status(void){return T(info);}
const char *auth_url(void){return link;}
const char *auth_code(void){return ucode;}
typedef struct{char data[16384];size_t n;} reply;
static size_t write_reply(char*p,size_t s,size_t n,void*u){reply*r=u;size_t k=s*n;if(k>=sizeof(r->data)-r->n)return 0;memcpy(r->data+r->n,p,k);r->n+=k;r->data[r->n]=0;return k;}
/* v1.7: reloj monotono propio para el limite duro de cada pedido (en los tests de host el reloj de flow_millis es simulado) */
static uint64_t req_millis(void){
#ifdef AUTH_HOST_TEST
 struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+(uint64_t)(t.tv_nsec/1000000);
#else
 return ticks_to_millisecs(gettime());
#endif
}
#define REQ_LIMIT_MS 10000   /* igual que CURLOPT_TIMEOUT: ningun pedido de login dura mas */
/* Progreso de curl: *cancel (si no es NULL) corta el pedido en curso y, ademas, el limite duro monotono lo corta
 * aunque el temporizador interno de curl no salte. Mantiene el latido del vigilante si corre en el hilo principal. */
typedef struct{const volatile int*cancel;uint64_t deadline;}req_ctl;
static int progress_cb(void*u,curl_off_t a,curl_off_t b,curl_off_t c,curl_off_t d){(void)a;(void)b;(void)c;(void)d;const req_ctl*k=u;
#ifndef AUTH_HOST_TEST
 guard_beat();
#endif
 if(k->cancel&&*k->cancel)return 1;
 return req_millis()>=k->deadline?1:0;}
static long request_c(const char *url,const char *body,int bearer,reply*r,const volatile int*cancel){
 memset(r,0,sizeof(*r));if(!sh_net_ready())return 0;CURL*c=curl_easy_init();if(!c)return 0;char err[CURL_ERROR_SIZE],authorization[TOKEN_MAX+32],client[160];sh_curl_common(c,err);
 curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,0L);
#ifdef AUTH_MOCK
 curl_easy_setopt(c,CURLOPT_PROTOCOLS_STR,"HTTP");
#else
 curl_easy_setopt(c,CURLOPT_PROTOCOLS_STR,"HTTPS");
#endif
 curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,5L);curl_easy_setopt(c,CURLOPT_TIMEOUT,10L);curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
 curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,write_reply);curl_easy_setopt(c,CURLOPT_WRITEDATA,r);
 req_ctl ctl;ctl.cancel=cancel;ctl.deadline=req_millis()+REQ_LIMIT_MS;
 curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,progress_cb);curl_easy_setopt(c,CURLOPT_XFERINFODATA,&ctl);
 struct curl_slist*h=NULL;h=curl_slist_append(h,"Accept: application/json");
 if(body){curl_easy_setopt(c,CURLOPT_POSTFIELDS,body);h=curl_slist_append(h,"Content-Type: application/x-www-form-urlencoded");}
 if(bearer){snprintf(authorization,sizeof(authorization),"Authorization: %s %s",bearer==2?"OAuth":"Bearer",token);h=curl_slist_append(h,authorization);
#ifdef WII_TWITCH_AUTH
 snprintf(client,sizeof(client),"Client-Id: %s",cid);h=curl_slist_append(h,client);
#endif
}
 curl_easy_setopt(c,CURLOPT_HTTPHEADER,h);CURLcode rc=curl_easy_perform(c);long code=0;curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&code);curl_slist_free_all(h);curl_easy_cleanup(c);memset(authorization,0,sizeof(authorization));return rc==CURLE_OK?code:0;
}
static long request(const char *url,const char *body,int bearer,reply*r){return request_c(url,body,bearer,r,NULL);}
/* ---- v1.7: los pedidos de la pantalla de login van en un hilo propio ----
 * La UI llama auth_begin_bg / auth_tick y nunca espera a la red (antes: ~12 s congelada al abrir y ~1,5 s cada 5 s,
 * con botones perdidos). jb_gen sube cada vez que el pedido en vuelo deja de valer (nuevo QR, cerrar sesion, salir):
 * el hilo se corta (jb_cancel, curl lo mira en cada paso) y su resultado se descarta sin esperarlo. */
enum{JK_BEGIN=1,JK_POLL};
typedef struct{int kind,gen;char url[128],body[2048];}jreq_t;
static jreq_t nq;static int nq_set;   /* siguiente pedido, si todavia corre un hilo viejo */
static struct{int kind,gen;long http;char url[128],body[2048];reply r;}job;
static volatile int jb_done=1,jb_cancel;static int jb_gen,live_kind,th_have,jb_nothread;
#ifdef AUTH_HOST_TEST
static pthread_t jb_th;
#else
static lwp_t jb_th=LWP_THREAD_NULL;
#endif
/* Prioridad del hilo: 60, por encima del decodificador de video (tvplayer pr_vid 52) y por debajo del bucle principal (64).
 * Con 48 (R33) el decodificador, que con el directo detras del login usa toda la CPU que le deja el hilo principal, no lo
 * dejaba correr: el pedido quedaba parado sin ejecutarse (ni CURLOPT_TIMEOUT ni el cancel se miran si el hilo no corre)
 * y el login se trababa con el spinner hasta reiniciar. El hilo casi siempre espera a IOS, asi que no le quita CPU a la UI. */
#define JB_PRIO 60
#define JB_STUCK_MS (REQ_LIMIT_MS+3000)   /* ultimo recurso: si el hilo sigue mas que esto, se cortan sus sockets */
static uint64_t jb_started;static int jb_killed;
static void *jb_main(void*a){(void)a;job.http=request_c(job.url,job.body,0,&job.r,&jb_cancel);jb_done=1;return NULL;}
/* corta los sockets del hilo de login (un recv/connect de IOS trabado vuelve con error y curl termina) */
static void jb_kill(void){
#ifndef AUTH_HOST_TEST
 if(th_have&&!jb_done&&!jb_nothread&&jb_th!=LWP_THREAD_NULL)guard_kill_socks(jb_th);
#endif
 jb_killed=1;}
static int th_create(void){
#ifdef AUTH_HOST_TEST
 return pthread_create(&jb_th,NULL,jb_main,NULL)==0;
#else
 return LWP_CreateThread(&jb_th,jb_main,NULL,NULL,128*1024,JB_PRIO)>=0;
#endif
}
static void job_reap(void){   /* solo con el hilo ya terminado: no espera */
 if(!th_have)return;
#ifdef AUTH_HOST_TEST
 if(!jb_nothread)pthread_join(jb_th,NULL);
#else
 if(!jb_nothread){LWP_JoinThread(jb_th,NULL);jb_th=LWP_THREAD_NULL;}
#endif
 jb_nothread=0;th_have=0;
}
static void job_abort(void){jb_gen++;jb_cancel=1;nq_set=0;live_kind=0;if(th_have&&jb_done){job_reap();job.kind=0;}else if(th_have)jb_kill();}
static void job_pump(void){   /* lanza el pedido en cola cuando no queda hilo */
 if(th_have||!nq_set)return;
 nq_set=0;job.kind=nq.kind;job.gen=nq.gen;job.http=0;snprintf(job.url,sizeof(job.url),"%s",nq.url);snprintf(job.body,sizeof(job.body),"%s",nq.body);memset(&job.r,0,sizeof(job.r));
 memset(nq.body,0,sizeof(nq.body));jb_cancel=0;jb_done=0;th_have=1;jb_nothread=0;jb_started=req_millis();jb_killed=0;
 if(!th_create()){jb_nothread=1;job.http=request_c(job.url,job.body,0,&job.r,NULL);jb_done=1;}   /* sin hilo: se hace aca mismo */
}
static void job_submit(int kind,const char*url,const char*body){
 job_abort();nq.kind=kind;nq.gen=jb_gen;snprintf(nq.url,sizeof(nq.url),"%s",url);snprintf(nq.body,sizeof(nq.body),"%s",body);nq_set=1;live_kind=kind;job_pump();
}
/* Form builder refuses truncation, and percent-encodes every value. */
static int pair(char *b,size_t cap,const char*k,const char*v){char*e=curl_easy_escape(NULL,v,0);if(!e)return 0;size_t need=strlen(b)+strlen(k)+strlen(e)+3;if(need>cap){curl_free(e);return 0;}strcat(b,b[0]?"&":"");strcat(b,k);strcat(b,"=");strcat(b,e);curl_free(e);return 1;}
static int has_scope(const char *json,const char*key,const char*want){
 const char*p=jget(json,key);if(!p)return 0;p=jws(p);
 if(*p=='['){for(const char*e=jarr_first(p);e;e=jarr_next(e)){char scope[128];jstr(e,scope,sizeof(scope));if(!strcmp(scope,want))return 1;}return 0;}
 char buf[512];jstr(p,buf,sizeof(buf));char*save,*word=strtok_r(buf," ",&save);while(word){if(!strcmp(word,want))return 1;word=strtok_r(NULL," ",&save);}return 0;
}
static int scopes_ok(const char*json,const char*key){
#ifdef WII_TWITCH_AUTH
 (void)json;(void)key;return 1;   /* v1.7: chat scopes are optional (see chat_scope) */
#else
 return has_scope(json,key,"chat:write")&&has_scope(json,key,"user:read");
#endif
}
static int persist_tokens(void){size_t cap=1024+2*TOKEN_MAX;char*b=malloc(cap);if(!b)return 0;int n=snprintf(b,cap,"client_id=%s\nissuer=%s\naccess_token=%s\nrefresh_token=%s\nexpires=%lld\nlogin=%s\nuser_id=%s\nno_expiry=%d\n",cid,relay,token,refresh,(long long)expires,name,user_id,no_expiry);int ok=n>0&&(size_t)n<cap&&atom("oauth-tokens.txt",b,n);if(ok)snprintf(saved_login,sizeof(saved_login),"%s",name);memset(b,0,cap);free(b);return ok;}
void auth_logout(void){job_abort();verify_pending=0;follow_scope=chat_scope=no_expiry=0;chan_cache[0]=chan_id[0]=0;user_id[0]=0;flow_active=0;poll_at_ms=0;ready=0;memset(token,0,sizeof(token));memset(refresh,0,sizeof(refresh));memset(device,0,sizeof(device));name[0]=link[0]=ucode[0]=0;expires=checked=pending_until=next_poll=retry_after=last_send=0;saved_login[0]=0;erasefile("oauth-tokens.txt");erasefile("oauth-pending.txt");erasefile("oauth-callback.txt");erasefile("oauth-url.txt");snprintf(info,sizeof(info),T("Sesión cerrada en esta SD"));
#ifdef WII_TWITCH_AUTH
 config();   /* sin sesion el client id vuelve al del QR de TV */
#endif
}
static int tokens(const char *json,int is_refresh){
 char nt[TOKEN_MAX],nr[TOKEN_MAX];field(json,"access_token",nt,sizeof(nt));field(json,"refresh_token",nr,sizeof(nr));long life=numeric_field(json,"expires_in");
 /* al renovar, si el proveedor no repite refresh_token/scope se conservan los anteriores. */
 if(is_refresh&&!nr[0]&&refresh[0])snprintf(nr,sizeof(nr),"%s",refresh);int keep_scope=is_refresh&&!jget(json,"scope");
 int open_ended=0;
#ifdef WII_TWITCH_AUTH
 /* el cliente de TV de Twitch entrega tokens sin vencimiento (expires_in 0) y a veces sin refresh_token */
 if(life==0){life=31536000;open_ended=1;}
 if(!nr[0])snprintf(nr,sizeof(nr),"-");
#endif
 if(!safe_value(nt,sizeof(nt))||!safe_value(nr,sizeof(nr))||life<30||life>31536000){snprintf(info,sizeof(info),T("Respuesta OAuth incompleta; iniciá sesión otra vez"));return 0;}
 if(!keep_scope&&!scopes_ok(json,"scope")){snprintf(info,sizeof(info),T("Faltan permisos de chat; volvé a autorizar"));return 0;}
 snprintf(token,sizeof(token),"%s",nt);snprintf(refresh,sizeof(refresh),"%s",strcmp(nr,"-")?nr:"");expires=sh_clock_now()+life;no_expiry=open_ended;ready=0;checked=retry_after=0;
 memset(nt,0,sizeof(nt));memset(nr,0,sizeof(nr));int saved=persist_tokens();storage_failed=!saved;snprintf(info,sizeof(info),saved?T("Token recibido; verificando cuenta..."):T("Token recibido. ERROR al guardar SD: sesión solo temporal"));return 1;
}
static int renew(void){char b[8192]="";reply*r=calloc(1,sizeof(*r));if(!r)return 0;if(!refresh[0]||no_expiry){free(r);return 0;}
 int ok=pair(b,sizeof(b),"refresh_token",refresh);
#ifdef WII_TWITCH_AUTH
 ok=ok&&pair(b,sizeof(b),"client_id",cid)&&pair(b,sizeof(b),"grant_type","refresh_token");const char*url=TOKEN_URL;
#else
 const char*url=kick_endpoint("refresh");
#endif
 long c=ok?request(url,b,0,r):0;memset(b,0,sizeof(b));ok=c==200&&tokens(r->data,1);
 char why[96]="";if(c==400)field(r->data,"message",why,sizeof(why));
 if(c==400&&strstr(why,"client secret")){refresh[0]=0;no_expiry=1;persist_tokens();snprintf(info,sizeof(info),T("Twitch no renueva esta sesión; se usa hasta que la revoques"));}
 else if(c==400||c==401){auth_logout();snprintf(info,sizeof(info),T("Sesión vencida/revocada: autorizá otra vez"));}else if(!ok)snprintf(info,sizeof(info),T("No se pudo renovar OAuth (HTTP %ld)"),c);
 memset(r,0,sizeof(*r));free(r);return ok;
}
int auth_refresh_now(void){if(!auth_has_session())return 0;ready=0;checked=retry_after=0;if(no_expiry)return auth_ensure();   /* sin refresh: solo se vuelve a validar */
 return renew()&&auth_ensure();}
int auth_due(void){return token[0]&&sh_clock_now()>=retry_after&&(!checked||sh_clock_now()-checked>=3500||sh_clock_now()>=expires-90);}
int auth_ensure(void){
 if(!token[0])return 0;if(!auth_due()&&ready)return 1;if(sh_clock_now()<retry_after)return 0;retry_after=sh_clock_now()+60;ready=0;
 /* si renew falla por red la sesion queda guardada y se reintenta pronto; solo 400/401 del proveedor la borran. */
 if(!no_expiry&&sh_clock_now()>=expires-90&&!renew()){if(token[0])retry_after=sh_clock_now()+15;return 0;}retry_after=sh_clock_now()+60;
 int renewed=0;
 reply*r=calloc(1,sizeof(*r));if(!r)return 0;long c;
again:
#ifdef WII_TWITCH_AUTH
 #ifdef AUTH_MOCK
 const char *validate="http://127.0.0.1:8989/validate";
 #else
 const char *validate="https://id.twitch.tv/oauth2/validate";
 #endif
 c=request(validate,NULL,2,r);char gotid[129];field(r->data,"client_id",gotid,sizeof(gotid));if(c==401){/* el reloj de la Wii (hora local) puede hacer creer que el token sigue vigente: renovar antes de borrar. */if(!renewed&&refresh[0]){renewed=1;if(renew())goto again;free(r);if(token[0])retry_after=sh_clock_now()+15;return 0;}auth_logout();snprintf(info,sizeof(info),T("Twitch revocó la sesión. Volvé a autorizar."));free(r);return 0;}
 if(c!=200||strcmp(gotid,cid)||!scopes_ok(r->data,"scopes")){snprintf(info,sizeof(info),T("No se pudo validar cliente/permisos Twitch (HTTP %ld)"),c);free(r);return 0;}
 follow_scope=has_scope(r->data,"scopes","user:read:follows");
 chat_scope=has_scope(r->data,"scopes","chat:read")&&has_scope(r->data,"scopes","chat:edit");
 long remaining=(long)jnum(jget(r->data,"expires_in"));
 if(remaining<=0&&!strcmp(cid,OAUTH_TWITCH_CLIENT_ID)){no_expiry=1;remaining=31536000;}
 if(remaining<=0){free(r);return 0;}expires=sh_clock_now()+remaining;
#endif
 c=request(USER_URL,NULL,1,r);if(c==401){if(!renewed&&refresh[0]){renewed=1;if(renew())goto again;free(r);if(token[0])retry_after=sh_clock_now()+15;return 0;}auth_logout();snprintf(info,sizeof(info),T("Token rechazado; iniciá sesión otra vez"));free(r);return 0;}
 const char*arr=jget(r->data,"data"),*u=arr?jarr_first(arr):NULL;
#ifdef WII_TWITCH_AUTH
 field(u,"login",name,sizeof(name));field(u,"id",user_id,sizeof(user_id));for(const char*p=user_id;*p;p++)if(!isdigit((unsigned char)*p)){user_id[0]=0;break;}
#else
 field(u,"name",name,sizeof(name));
#endif
 if(c==0){if(saved_login[0])snprintf(name,sizeof(name),"%s",saved_login);retry_after=sh_clock_now()+15;snprintf(info,sizeof(info),T("Sesión guardada; esperando red para verificar"));free(r);return 0;}
 if(c!=200||!auth_message_valid(name)){name[0]=0;if(saved_login[0])snprintf(name,sizeof(name),"%s",saved_login);snprintf(info,sizeof(info),T("No se pudo identificar la cuenta (HTTP %ld)"),c);free(r);return 0;}
 ready=1;retry_after=0;checked=sh_clock_now();if(strcmp(saved_login,name)&&!persist_tokens())storage_failed=1;snprintf(info,sizeof(info),storage_failed?T("Cuenta %s: ERROR SD, tokens solo en RAM"):T("Sesión: %s"),name);free(r);return 1;
}
/* ---- login por codigo de dispositivo ----
 * begin_prepare / begin_apply y poll_prepare / poll_apply se comparten entre la version bloqueante (auth_begin, auth_poll:
 * pruebas de host y usos fuera de la UI) y la de segundo plano (auth_begin_bg + auth_tick: la UI nunca espera a la red).
 * El hilo solo hace el pedido HTTP sobre 'job'; todo el estado de la sesion lo toca unicamente el hilo que llama.
 * v1.7: pedir un QR NUNCA cierra la sesion activa: el flujo nuevo tiene su propio client id (flow_cid) y solo
 * reemplaza la sesion cuando Twitch entrega el token (poll_apply). */
static int begin_prepare(int app,char*url,size_t usz,char*b,size_t bsz){
 job_abort();
#ifdef WII_TWITCH_AUTH
 char dc[129];default_cid(dc,sizeof(dc));if(!dc[0]){snprintf(info,sizeof(info),T("Versión sin configurar por el desarrollador"));return 0;}
 snprintf(flow_cid,sizeof(flow_cid),"%s",app?OAUTH_TWITCH_LEGACY_CLIENT_ID:dc);flow_app=want_app=app?1:0;
#else
 config();if(!auth_configured()){snprintf(info,sizeof(info),T("Versión sin configurar por el desarrollador"));return 0;}
 (void)app;snprintf(flow_cid,sizeof(flow_cid),"%s",cid);
#endif
 device[0]=ucode[0]=link[0]=0;flow_active=0;poll_at_ms=0;b[0]=0;
 snprintf(info,sizeof(info),T("Preparando QR de autorización..."));   /* la barra de estado no sigue diciendo "esperando..." del QR anterior */
#ifdef WII_TWITCH_AUTH
 pair(b,bsz,"client_id",flow_cid);pair(b,bsz,"scopes",app?APP_SCOPES:SCOPES);
#ifdef AUTH_MOCK
 snprintf(url,usz,"%s","http://127.0.0.1:8989/device");
#else
 snprintf(url,usz,"%s","https://id.twitch.tv/oauth2/device");
#endif
#else
 pair(b,bsz,"client_id",flow_cid);snprintf(url,usz,"%s",kick_endpoint("device"));
#endif
 return 1;
}
static int begin_apply(long c,reply*r){
 field(r->data,"device_code",device,sizeof(device));field(r->data,"user_code",ucode,sizeof(ucode));
#ifdef WII_TWITCH_AUTH
 field(r->data,"verification_uri",link,sizeof(link));int trusted=!strcmp(link,"https://www.twitch.tv/activate")||!strncmp(link,"https://www.twitch.tv/activate?",sizeof("https://www.twitch.tv/activate?")-1);
#else
 field(r->data,"verification_url",link,sizeof(link));char prefix[448];snprintf(prefix,sizeof(prefix),"%s/k/",relay);int trusted=!strncmp(link,prefix,strlen(prefix));
#endif
 long life=(long)jnum(jget(r->data,"expires_in"));interval=(int)jnum(jget(r->data,"interval"));if(interval<5)interval=5;if(interval>120)interval=120;
 int ok=c==200&&safe_value(device,sizeof(device))&&safe_value(ucode,sizeof(ucode))&&trusted&&life>0&&life<=3600;
#ifdef WII_TWITCH_AUTH
 if(ok){char*e=curl_easy_escape(NULL,ucode,0);if(e){snprintf(link,sizeof(link),"https://www.twitch.tv/activate?%sdevice-code=%s",strcmp(flow_cid,OAUTH_TWITCH_CLIENT_ID)?"public=true&":"",e);curl_free(e);}else ok=0;}
#endif
 if(!ok){device[0]=ucode[0]=link[0]=0;snprintf(info,sizeof(info),T("No se pudo obtener QR (HTTP %ld). Revisá red/configuración del desarrollador"),c);return 0;}
 flow_arm((unsigned)life);poll_at_ms=flow_millis()+(unsigned)interval*1000;snprintf(info,sizeof(info),T("Escaneá y autorizá con TU cuenta; esperando..."));return 1;
}
static int begin_flow(int app){char url[128],b[1024];if(!begin_prepare(app,url,sizeof(url),b,sizeof(b)))return 0;
 reply*r=calloc(1,sizeof(*r));if(!r){device[0]=ucode[0]=link[0]=0;return 0;}
 long c=request(url,b,0,r);int ok=begin_apply(c,r);memset(r,0,sizeof(*r));free(r);return ok;}
int auth_begin(void){return begin_flow(0);}
#ifdef WII_TWITCH_AUTH
/* v1.7: Twitch for TV QR = auth_begin (video uses the account); TwitchWii app login = auth_begin_app (chat and Seguidos) */
int auth_begin_app(void){return begin_flow(1);}
int auth_flow_app(void){if(device[0]||live_kind==JK_BEGIN)return flow_app;return token[0]?auth_session_legacy():want_app;}
#endif
static void poll_prepare(char*b,size_t bsz,char*url,size_t usz){
 b[0]=0;pair(b,bsz,"device_code",device);
#ifdef WII_TWITCH_AUTH
 pair(b,bsz,"client_id",flow_cid);pair(b,bsz,"grant_type","urn:ietf:params:oauth:grant-type:device_code");pair(b,bsz,"scopes",flow_app?APP_SCOPES:SCOPES);snprintf(url,usz,"%s",TOKEN_URL);
#else
 snprintf(url,usz,"%s",kick_endpoint("token"));
#endif
}
/* 1 = sesion nueva guardada (falta verificar la cuenta: verify_pending), 0 = seguir esperando, -1 = fallo */
static int poll_apply(long c,reply*r){
 char msg[128],error[128];field(r->data,"message",msg,sizeof(msg));field(r->data,"error",error,sizeof(error));
 if(c==200){
  /* la sesion anterior sigue intacta hasta aca: se reemplaza solo ahora que Twitch entrego el token */
  char oc[sizeof(cid)],on[sizeof(name)],ou[sizeof(user_id)],ol[sizeof(saved_login)],och[sizeof(chan_cache)],oci[sizeof(chan_id)];int ofs=follow_scope,ocs=chat_scope;
  snprintf(oc,sizeof(oc),"%s",cid);snprintf(on,sizeof(on),"%s",name);snprintf(ou,sizeof(ou),"%s",user_id);snprintf(ol,sizeof(ol),"%s",saved_login);snprintf(och,sizeof(och),"%s",chan_cache);snprintf(oci,sizeof(oci),"%s",chan_id);
  snprintf(cid,sizeof(cid),"%s",flow_cid);follow_scope=chat_scope=0;name[0]=user_id[0]=saved_login[0]=chan_cache[0]=chan_id[0]=0;
  int ok=tokens(r->data,0);device[0]=link[0]=ucode[0]=0;flow_active=0;
  if(!ok){snprintf(cid,sizeof(cid),"%s",oc);snprintf(name,sizeof(name),"%s",on);snprintf(user_id,sizeof(user_id),"%s",ou);snprintf(saved_login,sizeof(saved_login),"%s",ol);snprintf(chan_cache,sizeof(chan_cache),"%s",och);snprintf(chan_id,sizeof(chan_id),"%s",oci);follow_scope=ofs;chat_scope=ocs;return -1;}
  want_app=flow_app;verify_pending=1;return 1;
 }
 if(!strcmp(msg,"authorization_pending")||!strcmp(error,"authorization_pending"))return 0;
 if(!strcmp(msg,"slow_down")||!strcmp(error,"slow_down")){interval+=5;poll_at_ms=flow_millis()+(unsigned)interval*1000;return 0;}
 if(c==0||c>=500||c==429){poll_at_ms=flow_millis()+15000;snprintf(info,sizeof(info),T("Esperando conexión con Twitch; reintentando..."));return 0;}
 device[0]=link[0]=ucode[0]=0;flow_active=0;snprintf(info,sizeof(info),T("Autorización denegada/vencida (HTTP %ld). Nuevo QR."),c);return -1;
}
/* codigo vencido: -1 y se borra el flujo */
static int poll_expired(void){if(!flow_expired())return 0;device[0]=link[0]=ucode[0]=0;flow_active=0;snprintf(info,sizeof(info),T("Código vencido: pulsá Nuevo QR"));return 1;}
int auth_poll(void){if(!device[0])return 0;if(poll_expired())return -1;if(flow_millis()<poll_at_ms)return 0;poll_at_ms=flow_millis()+(unsigned)interval*1000;
 char b[2048],url[128];poll_prepare(b,sizeof(b),url,sizeof(url));
 reply*r=calloc(1,sizeof(*r));if(!r)return -1;long c=request(url,b,0,r);memset(b,0,sizeof(b));
 int rc=poll_apply(c,r);memset(r,0,sizeof(*r));free(r);
 if(rc==1){verify_pending=0;return auth_ensure()?1:-1;}
 return rc;
}
int auth_begin_bg(int app){char url[128],b[1024];
#ifndef WII_TWITCH_AUTH
 app=0;
#endif
 if(!begin_prepare(app,url,sizeof(url),b,sizeof(b)))return 0;
 job_submit(JK_BEGIN,url,b);
 memset(b,0,sizeof(b));
 return 1;}
int auth_busy(void){return live_kind==JK_BEGIN;}
int auth_verifying(void){return verify_pending;}
void auth_cancel(void){job_abort();verify_pending=0;}
/* Una vuelta del bucle de la UI: recoge el resultado del hilo y lanza el pedido siguiente. Nunca espera a la red.
 * Devuelve 1 = cuenta lista, -1 = fallo / codigo vencido, 0 = nada nuevo. */
int auth_tick(void){
 if(verify_pending){verify_pending=0;return auth_ensure()?1:-1;}   /* un cuadro despues de recibir el token */
 int ret=0;
 if(th_have&&!jb_done&&!jb_killed&&req_millis()-jb_started>=JB_STUCK_MS){jb_cancel=1;jb_kill();}   /* nunca queda un hilo colgado reteniendo la cola */
 if(th_have&&jb_done){
  int live=job.gen==jb_gen&&live_kind,kind=job.kind;long c=job.http;job_reap();
  if(live){live_kind=0;if(kind==JK_BEGIN)begin_apply(c,&job.r);else{ret=poll_apply(c,&job.r);if(ret==1)ret=0;}}   /* 1: token guardado, la cuenta se verifica en la proxima vuelta (verify_pending) */
  memset(&job.r,0,sizeof(job.r));job.kind=0;
 }
 job_pump();
 if(ret)return ret;
 if(live_kind||nq_set||!device[0])return 0;
 if(poll_expired())return -1;
 if(flow_millis()<poll_at_ms)return 0;
 poll_at_ms=flow_millis()+(unsigned)interval*1000;
 {char b[2048],url[128];poll_prepare(b,sizeof(b),url,sizeof(url));job_submit(JK_POLL,url,b);memset(b,0,sizeof(b));}
 return 0;
}
int auth_import_callback(const char*u){(void)u;snprintf(info,sizeof(info),T("Esta versión usa QR público; no importa PKCE/códigos manuales"));return 0;}
int auth_import_file(void){return auth_import_callback(NULL);}
void auth_init(void){saved_login[0]=0;job_abort();verify_pending=0;follow_scope=chat_scope=no_expiry=want_app=flow_app=0;flow_cid[0]=0;chan_cache[0]=chan_id[0]=0;user_id[0]=0;flow_active=0;poll_at_ms=0;ready=0;token[0]=refresh[0]=name[0]=device[0]=link[0]=ucode[0]=0;expires=checked=pending_until=next_poll=retry_after=last_send=0;storage_failed=0;config();
 /* PKCE state is not valid for public relay login. Do not read old RTCs. */
 erasefile("oauth-pending.txt");erasefile("oauth-callback.txt");erasefile("oauth-url.txt");char b[1024+2*TOKEN_MAX];
 if(readfile("oauth-tokens.txt",b,sizeof(b))){char stored[129]="",issuer[384]="",*save,*ln=strtok_r(b,"\r\n",&save);while(ln){char*eq=strchr(ln,'=');if(eq){*eq++=0;if(!strcmp(ln,"client_id"))snprintf(stored,sizeof(stored),"%s",eq);if(!strcmp(ln,"issuer"))snprintf(issuer,sizeof(issuer),"%s",eq);if(!strcmp(ln,"access_token")&&safe_value(eq,sizeof(token)))snprintf(token,sizeof(token),"%s",eq);if(!strcmp(ln,"refresh_token")&&safe_value(eq,sizeof(refresh)))snprintf(refresh,sizeof(refresh),"%s",eq);if(!strcmp(ln,"expires"))expires=(time_t)strtoll(eq,NULL,10);if(!strcmp(ln,"no_expiry"))no_expiry=atoi(eq)==1;if(!strcmp(ln,"login")&&strlen(eq)<sizeof(name)&&auth_message_valid(eq))snprintf(name,sizeof(name),"%s",eq);if(!strcmp(ln,"user_id")&&strlen(eq)<sizeof(user_id)&&strspn(eq,"0123456789")==strlen(eq))snprintf(user_id,sizeof(user_id),"%s",eq);}ln=strtok_r(NULL,"\r\n",&save);}
#ifdef WII_TWITCH_AUTH
 int match=auth_configured()&&!strcmp(cid,stored);
 /* sesion de v1.6 (WiiStream): se sigue usando para el chat con su propio client id */
 if(!match&&auth_configured()&&!strcmp(stored,OAUTH_TWITCH_LEGACY_CLIENT_ID)){snprintf(cid,sizeof(cid),"%s",stored);match=1;want_app=1;}
#else
 int match=auth_configured()&&!strcmp(relay,issuer)&&!strcmp(cid,stored);
#endif
 if(!match){token[0]=refresh[0]=0;expires=0;name[0]=user_id[0]=0;}if(!token[0])name[0]=0;snprintf(saved_login,sizeof(saved_login),"%s",name);memset(b,0,sizeof(b));}
 snprintf(info,sizeof(info),!auth_configured()?T("Versión sin configurar por el desarrollador"):token[0]?T("Sesión guardada; verificando en red..."):T("Abrí Iniciar sesión: escaneá el QR y autorizá"));
}
int auth_irc_snapshot(char *out,int ts,char *who,int ns){if(!ready||!token[0]||!chat_scope||!name[0]||strlen(token)>=(size_t)ts)return 0;for(const char*p=name;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='_')return 0;snprintf(out,ts,"%s",token);snprintf(who,ns,"%s",name);return 1;}
/* Conservative 350-byte limit also keeps a complete IRC line under 512 bytes. */
int auth_message_valid(const char *text){if(!text)return 0;size_t n=strlen(text);if(!n||n>350)return 0;int nonspace=0;for(size_t i=0;i<n;){unsigned char c=text[i];if(c<32||c==127)return 0;if(c!=' ')nonspace=1;if(c<128){i++;continue;}int k=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;if(!k||i+k>n)return 0;unsigned cp=c&((1<<(7-k))-1);for(int j=1;j<k;j++){unsigned char d=text[i+j];if((d&0xc0)!=0x80)return 0;cp=(cp<<6)|(d&63);}if((k==3&&cp<0x800)||(k==4&&cp<0x10000)||(cp>=0xd800&&cp<=0xdfff)||cp>0x10ffff)return 0;i+=k;}return nonspace;}
int auth_kick_send(unsigned long broadcaster,const char *text){
#ifdef WII_TWITCH_AUTH
 (void)broadcaster;(void)text;return 0;
#else
 if(!ready||!broadcaster||!auth_message_valid(text))return 0;if(last_send&&sh_clock_now()-last_send<2){snprintf(info,sizeof(info),T("Esperá dos segundos entre mensajes"));return 0;}last_send=sh_clock_now();char body[2300],escaped[2200];size_t j=0;for(size_t i=0;text[i];i++){if(text[i]=='"'||text[i]=='\\')escaped[j++]='\\';escaped[j++]=text[i];}escaped[j]=0;snprintf(body,sizeof(body),"{\"broadcaster_user_id\":%lu,\"content\":\"%s\",\"type\":\"user\"}",broadcaster,escaped);
 #ifdef AUTH_MOCK
 const char*url="http://127.0.0.1:8989/chat";
 #else
 const char*url="https://api.kick.com/public/v1/chat";
 #endif
 reply*r=calloc(1,sizeof(*r));if(!r)return 0;CURL*c=curl_easy_init();if(!c){free(r);return 0;}char eb[CURL_ERROR_SIZE],h[TOKEN_MAX+32];sh_curl_common(c,eb);curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(c,CURLOPT_TIMEOUT,10L);curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,5L);curl_easy_setopt(c,CURLOPT_POSTFIELDS,body);curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,write_reply);curl_easy_setopt(c,CURLOPT_WRITEDATA,r);snprintf(h,sizeof(h),"Authorization: Bearer %s",token);struct curl_slist*headers=NULL;headers=curl_slist_append(headers,h);headers=curl_slist_append(headers,"Content-Type: application/json");curl_easy_setopt(c,CURLOPT_HTTPHEADER,headers);CURLcode rc=curl_easy_perform(c);long code=0;curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&code);curl_slist_free_all(headers);curl_easy_cleanup(c);memset(h,0,sizeof(h));
 const char*sent=jpath(r->data,"data.is_sent");int ok=rc==CURLE_OK&&code==200&&sent&&!strncmp(jws(sent),"true",4);if(code==401){if(auth_refresh_now())snprintf(info,sizeof(info),T("Sesión renovada: volvé a enviar (no se reenvió)."));else snprintf(info,sizeof(info),T("Sesión rechazada: autorizá de nuevo. No se reenvió."));}else if(ok)snprintf(info,sizeof(info),T("Mensaje aceptado por Twitch"));else snprintf(info,sizeof(info),T("Envío no confirmado (HTTP %ld). Sin reintento automático."),code);free(r);return ok;
#endif
}

#ifdef AUTH_MOCK
int auth_mock_prepare(void){return 0;}
int auth_mock_complete(void){
#ifdef WII_TWITCH_AUTH
 return 0;
#else
 char b[2300]="";pair(b,sizeof(b),"url",link);reply*r=calloc(1,sizeof(*r));if(!r)return 0;long c=request("http://127.0.0.1:8789/__test/approve",b,0,r);free(r);return c==200;
#endif
}
#endif
#ifdef WII_TWITCH_AUTH
int auth_follows_allowed(void){return ready&&follow_scope&&user_id[0];}
/* v1.7: la sesion sirve para pedir tokens de video solo si salio del cliente de TV de Twitch.
 * Una sesion vieja (WiiStream) queda para el chat y el video sigue anonimo. */
int auth_session_legacy(void){return token[0]&&strcmp(cid,OAUTH_TWITCH_CLIENT_ID)!=0;}
const char *auth_playback_token(void){
 if(auth_due())auth_ensure();
 return ready&&token[0]&&!auth_session_legacy()?token:NULL;
}
/* gql respondio 401 con nuestro token: se vuelve a validar la proxima vez (y si Twitch lo
 * revoco de verdad, auth_ensure cierra la sesion). Mientras tanto el video va anonimo. */
void auth_playback_rejected(void){checked=0;ready=0;retry_after=0;}
int auth_chat_irc(void){return ready&&chat_scope;}
static int gql_session(const char *body,sh_resp_t *r){
 char a[TOKEN_MAX+32],c[160];snprintf(a,sizeof(a),"Authorization: OAuth %s",token);snprintf(c,sizeof(c),"Client-Id: %s",cid);
 const char *h[]={a,c,"Content-Type: text/plain;charset=UTF-8",NULL};
#ifdef AUTH_MOCK
 sh_request("POST","http://127.0.0.1:8989/gql",h,body,NULL,r);
#else
 sh_request("POST","https://gql.twitch.tv/gql",h,body,NULL,r);
#endif
 memset(a,0,sizeof(a));return (int)r->code;
}
/* Sin chat:edit (el cliente de TV puede no darlo) el mensaje sale por la mutacion sendChatMessage
 * de GraphQL, la misma que usan las apps oficiales. */
int auth_gql_chat_send(const char *channel,const char *text){
 if(!ready||!token[0]||!channel||!channel[0]||strlen(channel)>=sizeof(chan_cache)||!auth_message_valid(text))return 0;
 if(last_send&&sh_clock_now()-last_send<2){snprintf(info,sizeof(info),T("Esperá dos segundos entre mensajes"));return 0;}
 for(const char*p=channel;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='_')return 0;
 sh_resp_t r;char body[1200];
 if(strcmp(chan_cache,channel)||!chan_id[0]){
  chan_id[0]=0;snprintf(body,sizeof(body),"{\"query\":\"query{user(login:\\\"%s\\\"){id}}\"}",channel);
  long code=gql_session(body,&r);const char*id=code==200?jpath(r.data,"data.user.id"):NULL;if(id)jstr(id,chan_id,sizeof(chan_id));sh_resp_free(&r);
  for(const char*p=chan_id;*p;p++)if(!isdigit((unsigned char)*p)){chan_id[0]=0;break;}
  if(code==401){auth_playback_rejected();snprintf(info,sizeof(info),T("Sesión rechazada: autorizá de nuevo. No se reenvió."));return 0;}
  if(!chan_id[0]){snprintf(info,sizeof(info),T("No se encontró el canal (HTTP %ld)"),code);return 0;}
  snprintf(chan_cache,sizeof(chan_cache),"%s",channel);
 }
 char esc[760];size_t j=0;for(size_t i=0;text[i]&&j<sizeof(esc)-3;i++){if(text[i]=='"'||text[i]=='\\')esc[j++]='\\';esc[j++]=text[i];}esc[j]=0;
 unsigned nonce=(unsigned)rand()^(unsigned)sh_clock_now();
 snprintf(body,sizeof(body),"{\"query\":\"mutation($i:SendChatMessageInput!){sendChatMessage(input:$i){dropReason message{id}}}\",\"variables\":{\"i\":{\"channelID\":\"%s\",\"message\":\"%s\",\"nonce\":\"%08x%08x\"}}}",chan_id,esc,nonce,(unsigned)rand());
 last_send=sh_clock_now();
 long code=gql_session(body,&r);char drop[64]="";const char*d=code==200?jpath(r.data,"data.sendChatMessage.dropReason"):NULL;if(d&&!jis_null(d))jstr(d,drop,sizeof(drop));
 const char*mid=code==200?jpath(r.data,"data.sendChatMessage.message.id"):NULL;int ok=code==200&&!drop[0]&&mid&&!jis_null(mid);sh_resp_free(&r);
 if(code==401){auth_playback_rejected();snprintf(info,sizeof(info),T("Sesión rechazada: autorizá de nuevo. No se reenvió."));}
 else if(drop[0])snprintf(info,sizeof(info),T("Twitch no publicó el mensaje: %s"),drop);
 else if(!ok)snprintf(info,sizeof(info),T("Envío no confirmado (HTTP %ld). Sin reintento automático."),code);
 else snprintf(info,sizeof(info),T("Mensaje aceptado por Twitch"));
 memset(esc,0,sizeof(esc));return ok;
}
const char *auth_user_id(void){return user_id;}
/* GET a Helix con la sesion actual (emotes del chat: no piden permisos extra). */
long auth_helix_get(const char *pathq,sh_resp_t *r){
 memset(r,0,sizeof(*r));if(!pathq||strlen(pathq)>400)return 0;
 if(auth_due())auth_ensure();
 if(!ready||!token[0])return 0;
 char url[480],a[TOKEN_MAX+32],c[160];
#ifdef AUTH_MOCK
 snprintf(url,sizeof(url),"http://127.0.0.1:8989/helix/%s",pathq);
#else
 snprintf(url,sizeof(url),"https://api.twitch.tv/helix/%s",pathq);
#endif
 for(int t=0;t<2;t++){
  snprintf(a,sizeof(a),"Authorization: Bearer %s",token);snprintf(c,sizeof(c),"Client-Id: %s",cid);
  const char*h[]={a,c,"Accept: application/json",NULL};
  sh_request("GET",url,h,NULL,NULL,r);memset(a,0,sizeof(a));
  if(r->code!=401||t||!auth_refresh_now())break;
  sh_resp_free(r);memset(r,0,sizeof(*r));
 }
 return r->code;
}
long auth_follow_read(int endpoint,const char *query,char *out,size_t cap){
 if(!out||!cap)return 0;out[0]=0;if(auth_due()&&!auth_ensure())return 0;if(!auth_ready())return 401;if(!auth_follows_allowed())return 403;
 static const char *paths[]={"users","channels/followed","streams/followed"};if(endpoint<0||endpoint>2||!query||strlen(query)>2048)return 0;
 char url[2300];
#ifdef AUTH_MOCK
 snprintf(url,sizeof(url),"http://127.0.0.1:8989/helix/%s?%s",paths[endpoint],query);
#else
 snprintf(url,sizeof(url),"https://api.twitch.tv/helix/%s?%s",paths[endpoint],query);
#endif
 reply*r=calloc(1,sizeof(*r));if(!r)return 0;long code=request(url,NULL,1,r);
 if(code==401&&auth_refresh_now())code=request(url,NULL,1,r);
 if(code==200&&r->n<cap)memcpy(out,r->data,r->n+1);else if(code==200)code=0;
memset(r,0,sizeof(*r));free(r);return code;
}

#endif
