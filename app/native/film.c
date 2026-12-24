// film.h over FFmpeg. What it reads is whatever somebody sent.
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
#ifndef FILM_POSTERS_ONLY
#include <libswresample/swresample.h>
#endif
#include <math.h>
#include <stdlib.h>
#ifdef __linux__
#define FILM_API __attribute__((visibility("default")))
#endif
#include "film.h"

#define SIDE_MAX 8192 // a wider or taller picture is not drawn
struct Film {
    FilmFile file; int64_t at;
    AVFormatContext *in; AVIOContext *io; AVPacket *pkt; AVFrame *pic, *snd;
    AVCodecContext *vc, *ac; int v, a; // the streams, -1 none
    struct SwsContext *sws; void *swr; uint8_t *turned; size_t turned_n; int16_t *pcm; int pcm_max, pcm_n, fmt, hz; AVChannelLayout from_ch;
    int turn, drained; // clockwise; the file is over and the decoders give the rest
    double from; // after a jump: sound before it is dropped
};

static int read_some(void *o, uint8_t *to, int n) {
    Film *f = o;
    int k = f->at >= f->file.size && f->file.size > 0 ? 0 : f->file.read(f->file.ctx, f->at, to, n);
    if (k <= 0) return k ? AVERROR(EIO) : AVERROR_EOF;
    f->at += k;
    return k;
}
static int64_t jump(void *o, int64_t to, int how) {
    Film *f = o;
    if (how & AVSEEK_SIZE) return f->file.size > 0 ? f->file.size : AVERROR(ENOSYS);
    how &= ~AVSEEK_FORCE;
    if (how == SEEK_CUR) to += f->at; else if (how == SEEK_END) to += f->file.size;
    return to < 0 ? AVERROR(EINVAL) : (f->at = to);
}
static AVCodecContext *decoder(const AVStream *s, int threads) {
    const AVCodec *c = avcodec_find_decoder(s->codecpar->codec_id); AVCodecContext *d = c ? avcodec_alloc_context3(c) : NULL;
    if (d && avcodec_parameters_to_context(d, s->codecpar) >= 0) {
        d->pkt_timebase = s->time_base; d->thread_count = threads; d->max_pixels = (int64_t)SIDE_MAX * SIDE_MAX;
        if (avcodec_open2(d, c, NULL) >= 0) return d;
    }
    avcodec_free_context(&d);
    return NULL;
}
static int best(AVFormatContext *in, enum AVMediaType t) {
    for (unsigned i = 0; i < in->nb_streams; i++) {
        const AVStream *s = in->streams[i];
        if (s->codecpar->codec_type == t && !(s->disposition & (AV_DISPOSITION_ATTACHED_PIC | AV_DISPOSITION_TIMED_THUMBNAILS)) && avcodec_find_decoder(s->codecpar->codec_id)) return (int)i;
    }
    return -1;
}
static Film *open_film(const FilmFile *file, int poster) {
    Film *f = calloc(1, sizeof *f); uint8_t *buf = av_malloc(32768);
    if (!f || !buf) { free(f); av_free(buf); return NULL; }
    av_log_set_level(AV_LOG_QUIET);
    f->file = *file; f->v = f->a = -1; f->from = -1;
    f->pkt = av_packet_alloc(); f->pic = av_frame_alloc(); f->snd = av_frame_alloc(); f->in = avformat_alloc_context();
    f->io = avio_alloc_context(buf, 32768, 0, f, read_some, NULL, jump);
    if (!f->io) av_free(buf);
    if (!f->pkt || !f->pic || !f->snd || !f->in || !f->io) { film_close(f); return NULL; }
    f->in->pb = f->io; f->in->flags |= AVFMT_FLAG_CUSTOM_IO;
    f->in->probesize = 2 << 20; f->in->max_analyze_duration = 3 * AV_TIME_BASE;
    if (avformat_open_input(&f->in, NULL, NULL, NULL) < 0) { film_close(f); return NULL; } // it frees `in` itself
    // MP4 and Matroska say it all in their heads; the others are listened to for a moment.
    int known = f->in->nb_streams > 0;
    for (unsigned i = 0; i < f->in->nb_streams; i++) { const AVCodecParameters *p = f->in->streams[i]->codecpar; known &= p->codec_type == AVMEDIA_TYPE_VIDEO ? p->width > 0 : p->codec_type != AVMEDIA_TYPE_AUDIO || (p->sample_rate > 0 && p->ch_layout.nb_channels > 0); }
    if (!known && avformat_find_stream_info(f->in, NULL) < 0) { film_close(f); return NULL; }
    f->v = best(f->in, AVMEDIA_TYPE_VIDEO);
    if (f->v >= 0 && !(f->vc = decoder(f->in->streams[f->v], poster ? 1 : 0))) f->v = -1;
#ifndef FILM_POSTERS_ONLY
    f->a = poster ? -1 : best(f->in, AVMEDIA_TYPE_AUDIO);
    if (f->a >= 0 && !(f->ac = decoder(f->in->streams[f->a], 1))) f->a = -1;
#endif
    if (f->v < 0 && f->a < 0) { film_close(f); return NULL; }
    for (unsigned i = 0; i < f->in->nb_streams; i++) if ((int)i != f->v && (int)i != f->a) f->in->streams[i]->discard = AVDISCARD_ALL;
    if (f->v >= 0) {
        const AVCodecParameters *p = f->in->streams[f->v]->codecpar;
        const AVPacketSideData *m = av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        double r = m && m->size >= 36 ? av_display_rotation_get((const int32_t *)m->data) : 0; // the other way round
        if (r == r) f->turn = (((int)lround(-r / 90) % 4) + 4) % 4 * 90;
    }
    return f;
}
FILM_API Film *film_open(const FilmFile *f) { return open_film(f, 0); }
FILM_API void film_close(Film *f) {
    if (!f) return;
    avcodec_free_context(&f->vc); avcodec_free_context(&f->ac);
    avformat_close_input(&f->in);
    if (f->io) { av_freep(&f->io->buffer); avio_context_free(&f->io); }
    av_packet_free(&f->pkt); av_frame_free(&f->pic); av_frame_free(&f->snd);
    sws_freeContext(f->sws);
#ifndef FILM_POSTERS_ONLY
    swr_free((SwrContext **)&f->swr); av_channel_layout_uninit(&f->from_ch);
#endif
    free(f->turned); free(f->pcm); free(f);
}
static double stream_start(const Film *f, int i) { const AVStream *s = f->in->streams[i]; return s->start_time == AV_NOPTS_VALUE ? 0 : s->start_time * av_q2d(s->time_base); }
static double origin(const Film *f) { return f->in->start_time != AV_NOPTS_VALUE ? f->in->start_time / (double)AV_TIME_BASE : stream_start(f, f->v >= 0 ? f->v : f->a); }
static double length_of(const Film *f) {
    double s = f->in->duration != AV_NOPTS_VALUE ? f->in->duration / (double)AV_TIME_BASE : 0;
    for (int k = 0; k < 2 && s <= 0; k++) { int i = k ? f->a : f->v; if (i >= 0 && f->in->streams[i]->duration != AV_NOPTS_VALUE) s = f->in->streams[i]->duration * av_q2d(f->in->streams[i]->time_base); }
    return s > 0 && s < 1e9 ? s : 0;
}
FILM_API void film_about(Film *f, int *w, int *h, int *sound, double *secs) {
    *w = *h = 0; *sound = f->a >= 0; *secs = length_of(f);
    if (f->v < 0) return;
    const AVCodecParameters *p = f->in->streams[f->v]->codecpar; AVRational r = f->in->streams[f->v]->sample_aspect_ratio;
    if (r.num <= 0 || r.den <= 0) r = p->sample_aspect_ratio;
    double wide = p->width, high = p->height;
    if (r.num > 0 && r.den > 0 && r.num < r.den * 8 && r.den < r.num * 8) wide = wide * r.num / r.den;
    *w = (int)lround(f->turn % 180 ? high : wide); *h = (int)lround(f->turn % 180 ? wide : high);
}

// The sound just decoded as FILM_HZ pairs; false when it is all before the place jumped to.
static int sound_ready(Film *f, double at) {
#ifndef FILM_POSTERS_ONLY
    const AVFrame *s = f->snd; const AVChannelLayout two = AV_CHANNEL_LAYOUT_STEREO;
    if (!f->swr || f->fmt != s->format || f->hz != s->sample_rate || av_channel_layout_compare(&f->from_ch, &s->ch_layout)) {
        swr_free((SwrContext **)&f->swr); f->fmt = s->format; f->hz = s->sample_rate;
        if (av_channel_layout_copy(&f->from_ch, &s->ch_layout) < 0 || swr_alloc_set_opts2((SwrContext **)&f->swr, &two, AV_SAMPLE_FMT_S16, FILM_HZ, &s->ch_layout, s->format, s->sample_rate, 0, NULL) < 0 || swr_init(f->swr) < 0) { swr_free((SwrContext **)&f->swr); return 0; }
    }
    int most = swr_get_out_samples(f->swr, s->nb_samples);
    if (most <= 0 || most > FILM_HZ * 10) return 0;
    if (most > f->pcm_max) { int16_t *p = realloc(f->pcm, (size_t)most * 4); if (!p) return 0; f->pcm = p; f->pcm_max = most; }
    uint8_t *to[1] = { (uint8_t *)f->pcm };
    f->pcm_n = swr_convert(f->swr, to, most, (const uint8_t **)s->extended_data, s->nb_samples);
    return f->pcm_n > 0 && at + (double)f->pcm_n / FILM_HZ > f->from;
#else
    (void)f; (void)at;
    return 0;
#endif
}
static double time_of(const Film *f, const AVFrame *p, int i) {
    int64_t t = p->best_effort_timestamp;
    return t == AV_NOPTS_VALUE ? 0 : t * av_q2d(f->in->streams[i]->time_base) - origin(f);
}
FILM_API int film_next(Film *f, double *at) {
    for (int bad = 0;;) {
        // What the decoders have ready goes first.
        if (f->vc && avcodec_receive_frame(f->vc, f->pic) >= 0) { *at = time_of(f, f->pic, f->v); return 1; }
        if (f->ac && avcodec_receive_frame(f->ac, f->snd) >= 0) { *at = time_of(f, f->snd, f->a); if (sound_ready(f, *at)) return 2; continue; }
        if (f->drained) return 0;
        int r = av_read_frame(f->in, f->pkt);
        if (r < 0) {
            if (f->io->error && f->io->error != AVERROR_EOF) return -1; // the file did not come
            f->drained = 1;
            if (f->vc) avcodec_send_packet(f->vc, NULL);
            if (f->ac) avcodec_send_packet(f->ac, NULL);
            continue;
        }
        AVCodecContext *d = f->pkt->stream_index == f->v ? f->vc : f->pkt->stream_index == f->a ? f->ac : NULL;
        if (d && avcodec_send_packet(d, f->pkt) < 0 && ++bad > 200) { av_packet_unref(f->pkt); return -1; } // a broken piece now and then is skipped
        av_packet_unref(f->pkt);
    }
}
FILM_API int film_sound(Film *f, const int16_t **p) { *p = f->pcm; return f->pcm_n; }
FILM_API int film_seek(Film *f, double secs) {
    int i = f->v >= 0 ? f->v : f->a; int64_t t = (int64_t)((secs + origin(f)) / av_q2d(f->in->streams[i]->time_base));
    f->io->error = 0; f->io->eof_reached = 0;
    if (av_seek_frame(f->in, i, t, AVSEEK_FLAG_BACKWARD) < 0 && av_seek_frame(f->in, i, t, 0) < 0) return 0;
    if (f->vc) avcodec_flush_buffers(f->vc);
    if (f->ac) avcodec_flush_buffers(f->ac);
#ifndef FILM_POSTERS_ONLY
    swr_free((SwrContext **)&f->swr);
#endif
    f->drained = 0; f->from = secs;
    return 1;
}

// ---------------------------------------------------------------- drawing

static int coefficients(const AVFrame *p) {
    switch (p->colorspace) {
        case AVCOL_SPC_BT709: return SWS_CS_ITU709;
        case AVCOL_SPC_BT2020_NCL: case AVCOL_SPC_BT2020_CL: return SWS_CS_BT2020;
        case AVCOL_SPC_SMPTE240M: return SWS_CS_SMPTE240M;
        case AVCOL_SPC_BT470BG: case AVCOL_SPC_SMPTE170M: case AVCOL_SPC_FCC: return SWS_CS_ITU601;
        default: return p->width >= 1280 || p->height > 576 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    }
}
// ponytail: an HDR picture (a phone's HLG) is shown as it is, a little pale; tone mapping if anyone minds.
FILM_API int film_draw(Film *f, uint8_t *to, int w, int h, int blue_first) {
    const AVFrame *p = f->pic; const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(p->format);
    if (!d || !p->data[0] || w <= 0 || h <= 0 || w > SIDE_MAX || h > SIDE_MAX || p->width <= 0 || p->height <= 0) return 0;
    int side = f->turn % 180 != 0, dw = side ? h : w, dh = side ? w : h, fw, fh, any; double secs;
    film_about(f, &fw, &fh, &any, &secs);
    if (side) { int t = fw; fw = fh; fh = t; }
    if (fw <= 0 || fh <= 0) { fw = p->width; fh = p->height; }
    // What of the picture is seen, in its own pixels, its edges where the colours' coarser grid allows.
    double k = fmax((double)dw / fw, (double)dh / fh), sw = fmin(1, dw / (fw * k)) * p->width, sh = fmin(1, dh / (fh * k)) * p->height;
    int gx = 1 << d->log2_chroma_w, gy = 1 << d->log2_chroma_h, x = (int)((p->width - sw) / 2) / gx * gx, y = (int)((p->height - sh) / 2) / gy * gy, cw = p->width - 2 * x, ch = p->height - 2 * y;
    const uint8_t *from[4] = { 0 };
    for (int i = 0; i < 4 && p->data[i]; i++) {
        int c = 0; while (c < d->nb_components && d->comp[c].plane != i) c++;
        int step = c < d->nb_components ? d->comp[c].step : 1, chroma = i && i < 3 && !(d->flags & AV_PIX_FMT_FLAG_RGB);
        from[i] = p->data[i] + (y >> (chroma ? d->log2_chroma_h : 0)) * (ptrdiff_t)p->linesize[i] + (x >> (chroma ? d->log2_chroma_w : 0)) * step;
    }
    f->sws = sws_getCachedContext(f->sws, cw, ch, p->format, dw, dh, blue_first ? AV_PIX_FMT_BGR0 : AV_PIX_FMT_RGB0, dw < cw / 2 ? SWS_AREA : SWS_BILINEAR, NULL, NULL, NULL);
    if (!f->sws) return 0;
    int one = 1 << 16; sws_setColorspaceDetails(f->sws, sws_getCoefficients(coefficients(p)), p->color_range == AVCOL_RANGE_JPEG, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, one, one);
    size_t need = (size_t)dw * (size_t)dh * 4;
    if (f->turn && need > f->turned_n) { free(f->turned); f->turned_n = (f->turned = malloc(need)) ? need : 0; }
    if (f->turn && !f->turned) return 0;
    uint8_t *out[4] = { f->turn ? f->turned : to }; int row[4] = { dw * 4 };
    if (sws_scale(f->sws, from, p->linesize, 0, ch, out, row) <= 0) return 0;
    uint32_t *t = (uint32_t *)(void *)to; const uint32_t *s = (const uint32_t *)(const void *)out[0]; const uint8_t solid[4] = { 0, 0, 0, 255 }; uint32_t a; memcpy(&a, solid, 4);
    if (!f->turn) for (size_t i = 0; i < (size_t)w * (size_t)h; i++) t[i] |= a;
    else for (int ty = 0; ty < h; ty++) for (int tx = 0; tx < w; tx++) {
        int sx = f->turn == 90 ? ty : f->turn == 180 ? w - 1 - tx : h - 1 - ty, sy = f->turn == 90 ? w - 1 - tx : f->turn == 180 ? h - 1 - ty : tx;
        t[(size_t)ty * (size_t)w + (size_t)tx] = s[(size_t)sy * (size_t)dw + (size_t)sx] | a;
    }
    return 1;
}

// ---------------------------------------------------------------- a poster

#define AT 0.1  // Mattermost's POSTER_SEEK_SECONDS
#define DARK 40 // a fade or a black screen
#define FLAT 12 // one flat colour
// The key picture at or before `secs`, on its own: nothing after it is read.
static int key_picture(Film *f, double secs, int64_t *which) {
    if (!film_seek(f, secs)) return 0;
    for (int i = 0; i < 400 && av_read_frame(f->in, f->pkt) >= 0; i++) {
        if (f->pkt->stream_index != f->v || !(f->pkt->flags & AV_PKT_FLAG_KEY)) { av_packet_unref(f->pkt); continue; }
        *which = f->pkt->pts != AV_NOPTS_VALUE ? f->pkt->pts : f->pkt->dts;
        int ok = avcodec_send_packet(f->vc, f->pkt) >= 0; av_packet_unref(f->pkt);
        ok = ok && avcodec_send_packet(f->vc, NULL) >= 0 && avcodec_receive_frame(f->vc, f->pic) >= 0;
        avcodec_flush_buffers(f->vc);
        return ok;
    }
    return 0;
}
// The key picture at 0.1 s, or, when that is dark or flat (a fade-in), the first further on that looks like something.
FILM_API uint8_t *film_poster(const FilmFile *file, int w, int h, int blue_first, double *secs) {
    Film *f = open_film(file, 1); uint8_t *best = NULL; double spread = 0; int fine = 0, n = 0; int64_t seen[4], k = 0;
    if (!f) return NULL;
    *secs = length_of(f);
    double all = *secs, tries[] = { AT, all > 0 ? all * 0.1 : 1, all > 0 ? all * 0.25 : 3, all * 0.5 };
    for (int i = 0; i < 4 && !fine; i++) {
        if (i && (all > 0 ? tries[i] <= AT + 0.4 : tries[i] <= 0)) continue;
        if (!key_picture(f, tries[i], &k)) { if (i) break; continue; } // out of time or of the file: the best so far will do
        int again = 0; for (int j = 0; j < n; j++) again |= seen[j] == k;
        if (again) continue;
        seen[n++] = k;
        uint8_t *p = malloc((size_t)w * (size_t)h * 4);
        if (!p || !film_draw(f, p, w, h, blue_first)) { free(p); break; }
        double sum = 0, squares = 0, count = 0;
        for (size_t j = 0; j < (size_t)w * (size_t)h; j += 7) { const uint8_t *q = p + j * 4; double l = 0.299 * q[blue_first ? 2 : 0] + 0.587 * q[1] + 0.114 * q[blue_first ? 0 : 2]; sum += l; squares += l * l; count++; }
        double mean = sum / count, v = sqrt(fmax(0, squares / count - mean * mean));
        fine = mean >= DARK && v >= FLAT;
        if (!best || fine || v > spread) { free(best); best = p; spread = v; } else free(p);
    }
    film_close(f);
    return best;
}
FILM_API void film_free(void *p) { free(p); }
