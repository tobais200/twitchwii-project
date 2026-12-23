/* aud_conv.c - ver aud_conv.h */
#include <string.h>
#include <libavutil/error.h>
#include <libavutil/samplefmt.h>
#include "aud_conv.h"

void aconv_free(aconv_t *c) {
    swr_free(&c->swr);
    av_channel_layout_uninit(&c->in);
    c->fmt = AV_SAMPLE_FMT_NONE; c->rate = 0; c->pos = 0;
}

static int aconv_open(aconv_t *c, const AVChannelLayout *in, int fmt, int rate) {
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    int r;
    aconv_free(c);
    r = swr_alloc_set_opts2(&c->swr, &stereo, AV_SAMPLE_FMT_S16, AC_RATE, in, fmt, rate, 0, NULL);
    if (r >= 0) r = swr_init(c->swr);
    if (r >= 0) r = av_channel_layout_copy(&c->in, in);
    if (r < 0) { aconv_free(c); return r; }
    c->fmt = fmt; c->rate = rate;
    return 0;
}

int aconv_begin(aconv_t *c, const AVFrame *f) {
    int nch = f->ch_layout.nb_channels, bps = av_get_bytes_per_sample(f->format), planar, i, r;
    AVChannelLayout def = { 0 };
    const AVChannelLayout *in = &f->ch_layout;

    c->pos = 0; c->rebuilt = 0;
    /* el cuadro tiene que traer de verdad todo lo que se va a leer */
    if (f->nb_samples <= 0 || bps <= 0 || nch < 1 || nch > AC_MAXCH || f->sample_rate < 4000 || f->sample_rate > 192000 || !f->extended_data)
        return AVERROR_INVALIDDATA;
    planar = av_sample_fmt_is_planar(f->format);
    for (i = 0; i < (planar ? nch : 1); i++) if (!f->extended_data[i]) return AVERROR_INVALIDDATA;
    if ((int64_t)f->nb_samples * bps * (planar ? 1 : nch) > f->linesize[0]) return AVERROR_INVALIDDATA;

    av_channel_layout_default(&def, nch);
    if (in->order == AV_CHANNEL_ORDER_UNSPEC || !av_channel_layout_check(in)) in = &def;
    if (c->swr && c->fmt == f->format && c->rate == f->sample_rate && av_channel_layout_compare(&c->in, in) == 0) return 0;

    r = aconv_open(c, in, f->format, f->sample_rate);
    if (r < 0 && in != &def) r = aconv_open(c, &def, f->format, f->sample_rate);   /* disposicion rara: la normal para esa cantidad de canales */
    c->rebuilt = r >= 0;
    return r;
}

int aconv_next(aconv_t *c, const AVFrame *f, short *out, int cap) {
    int nch = f->ch_layout.nb_channels, planar = av_sample_fmt_is_planar(f->format);
    int step = av_get_bytes_per_sample(f->format) * (planar ? 1 : nch);
    int most = (int)((int64_t)(cap - 64) * c->rate / AC_RATE);   /* entrada cuya salida entra segura en out */

    if (!c->swr || most < 1) return AVERROR(EINVAL);
    while (c->pos < f->nb_samples) {
        const uint8_t *in[AC_MAXCH] = { 0 };
        uint8_t *o[1] = { (uint8_t *)out };
        int i, n, take = f->nb_samples - c->pos;
        if (take > most) take = most;
        for (i = 0; i < (planar ? nch : 1); i++) in[i] = f->extended_data[i] + (size_t)c->pos * step;
        n = swr_convert(c->swr, o, cap, in, take);
        if (n < 0) { aconv_free(c); return n; }   /* el proximo cuadro lo arma de nuevo */
        c->pos += take;
        if (n > 0) return n;
    }
    return 0;
}
