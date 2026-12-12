#ifndef WII_AUTH_H
#define WII_AUTH_H
#include <stddef.h>
void auth_init(void);
int auth_configured(void);
const char *auth_client_id(void);
int auth_ready(void);
const char *auth_access_token(void);
int auth_has_session(void);
const char *auth_login(void);
const char *auth_status(void);
const char *auth_url(void);
const char *auth_code(void);
int auth_begin(void);
int auth_begin_app(void);   /* v1.7: login of the TwitchWii app (chat and Seguidos) */
int auth_flow_app(void);    /* 1 = the screen shows the TwitchWii app login */
int auth_poll(void);        /* blocking; the UI uses auth_begin_bg / auth_tick instead */
int auth_begin_bg(int app); /* v1.7: start a QR flow on a worker thread (app=1: TwitchWii app login); keeps the current session */
int auth_tick(void);        /* v1.7: non-blocking; collects the worker result and polls. 1 = account ready, -1 = failed/expired */
int auth_busy(void);        /* 1 while the QR is being requested */
int auth_verifying(void);   /* 1 while the new account is being checked */
void auth_cancel(void);     /* cut any request in flight (leaving the screen) */
int auth_import_callback(const char *url);
int auth_import_file(void);
int auth_ensure(void);
int auth_due(void);
int auth_refresh_now(void);
void auth_logout(void);
int auth_irc_snapshot(char *token,int ts,char *login,int ls);
int auth_kick_send(unsigned long broadcaster,const char *text);
int auth_message_valid(const char *text);
int auth_follows_allowed(void);
const char *auth_user_id(void);
int auth_session_legacy(void);
const char *auth_playback_token(void);
void auth_playback_rejected(void);
int auth_chat_irc(void);
int auth_gql_chat_send(const char *channel,const char *text);
long auth_follow_read(int endpoint,const char *query,char *out,size_t cap);
void auth_screen(void);
void auth_compose(const char *channel,unsigned long broadcaster);
int chat_send_text(const char *text);
int chat_send_text_e(const char *text, const char *tag);
void chat_local_echo_e(const char *name,const char *text,const char *tag);
int kb_emote_tag(const char *text, char *tag, int cap);

void chat_local_echo(const char *name,const char *text);
#ifdef AUTH_MOCK
extern int auth_test_stage;
int auth_mock_complete(void);
int auth_mock_prepare(void);
#endif
#endif
