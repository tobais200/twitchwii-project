/*
 * aud_conv.h - audio decodificado (cualquier formato) -> PCM s16 estereo a 48000 Hz.
 * El conversor (swresample) queda armado para un formato de entrada fijo. En los empalmes de los anuncios el audio puede cambiar de
 * canales o de frecuencia sin que se reabra nada: aca se revisa cada cuadro y, si cambio, se arma de nuevo antes de convertir.
 */
#ifndef AUD_CONV_H
#define AUD_CONV_H
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>

#define AC_RATE   48000
#define AC_MAXCH  8

typedef struct {
    SwrContext *swr;
    AVChannelLayout in;   /* formato de entrada con el que se armo swr */
    int fmt, rate;
    int pos;              /* muestras del cuadro actual ya convertidas */
    int rebuilt;          /* 1 si el ultimo aconv_begin tuvo que armar el conversor */
} aconv_t;

int  aconv_begin(aconv_t *c, const AVFrame *f);                       /* 0 = listo, <0 = cuadro invalido o formato no soportado */
int  aconv_next(aconv_t *c, const AVFrame *f, short *out, int cap);   /* cuadros escritos (nunca mas de cap), 0 = fin, <0 = error */
void aconv_free(aconv_t *c);
#endif
