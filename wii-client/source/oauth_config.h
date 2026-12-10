/* Publisher configuration. Public IDs only; NEVER put client secrets here.
 * One Client ID is compiled in for every user. No per-user developer app
 * and no oauth.ini override. */
#ifndef OAUTH_CONFIG_H
#define OAUTH_CONFIG_H
/* v1.7: logins use the client id of Twitch's own TV app. Its tokens are the only
 * device-code tokens that gql.twitch.tv accepts for playback, so Turbo and channel
 * subs apply (no ads, sub-only VODs). It can't refresh tokens (no public secret);
 * Twitch issues them without an expiry and they last until the user removes
 * "Twitch for TV" under Settings > Connections. */
#define OAUTH_TWITCH_CLIENT_ID "ue6666qo983tsx6so1t0vnawi233wa"
/* Sessions saved by v1.6 and older (WiiStream app). Still loaded so chat keeps
 * working after the update; playback stays anonymous until the user logs in again. */
#define OAUTH_TWITCH_LEGACY_CLIENT_ID "ug846nnimduejogw2rjnp6edg5eu6l"
#define OAUTH_KICK_CLIENT_ID ""   /* unused in TwitchWii */
#define OAUTH_KICK_RELAY_URL ""   /* unused in TwitchWii */
#define DEFAULT_TWITCH_CLIENT_ID OAUTH_TWITCH_CLIENT_ID
#define DEFAULT_KICK_RELAY_URL OAUTH_KICK_RELAY_URL
#endif
